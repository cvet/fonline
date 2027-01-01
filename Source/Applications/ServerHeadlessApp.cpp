// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Application.h"
#include "Client.h"
#include "Server.h"
#include "Settings.h"

FO_USING_NAMESPACE();

static constexpr std::chrono::milliseconds SERVER_STARTUP_POLL_INTERVAL {10};

FO_BEGIN_NAMESPACE
void ClientStartupSettingsHook(GlobalSettings& settings, int32_t client_index, bool embedded);
FO_END_NAMESPACE

// Used by the main thread alone, in its frames through the pointer below. It is a local object of main, because Windows
// and macOS destroy a thread-local one at every exit, together with a server that still runs
struct ServerHeadlessAppData
{
    refcount_nptr<ServerEngine> Server {};
    vector<unique_ptr<GlobalSettings>> ClientSettings {};
    vector<refcount_ptr<ClientEngine>> Clients {};
};
static thread_local nptr<ServerHeadlessAppData> Data {};

static void ServerWithClientsEntry() noexcept;
static auto GetServer() -> ptr<ServerEngine>;

#if !FO_TESTING_APP
int main(int argc, char** argv)
#else
[[maybe_unused]] static auto ServerHeadlessApp(CommandLineArgs args) -> int
#endif
{
#if !FO_TESTING_APP
    ProgramArgs program_args {numeric_cast<int32_t>(argc), argv};
    CommandLineArgs args {program_args.GetArgs()};
#endif

    ServerHeadlessAppData data {};
    Data = &data;

    try {
        InitApp(args, AppInitFlags::PrebakeResources);

        auto server_settings {make_ptr(&GetApp()->Settings)};
        Data->Server = safe_alloc::make_refcounted<ServerEngine>(server_settings, GetServerResources(*server_settings));
        auto server {GetServer()};

        if (GetApp()->Settings.Server.AutoStartClientOnServer != 0) {
            logging::write("Auto start embedded headless client(s): {}", GetApp()->Settings.Server.AutoStartClientOnServer);
            bool loop_finished {GetApp()->RunMainLoop(ServerWithClientsEntry)};
            FO_VERIFY_AND_THROW(loop_finished, "Server runs only where the application owns its main loop");
        }
        else {
            while (!GetApp()->IsQuitRequested() && !server->IsStartingError()) {
                coarse_sleep(SERVER_STARTUP_POLL_INTERVAL);
            }
        }

        if (server->IsStartingError()) {
            logging::write(logging::type::error, "Server startup failed, shutting down");
            GetApp()->RequestQuit(false);
        }

        for (auto& client : std::exchange(Data->Clients, {})) {
            client->Shutdown();
        }

        Data->ClientSettings.clear();
        server->Shutdown();
        Data->Server.reset();

        exit_app(GetApp()->GetRequestedQuitSuccess());
    }
    catch (const std::exception& ex) {
        exceptions::report_and_exit(ex);
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }
}

static void ServerWithClientsEntry() noexcept
{
    FO_TRACE_ZONE(App);

    try {
        auto server {GetServer()};

        if (server->IsStartingError()) {
            GetApp()->RequestQuit(false);
            return;
        }

        int32_t target_client_count {std::max(GetApp()->Settings.Server.AutoStartClientOnServer, 0)};

        while (server->IsStarted() && Data->Clients.size() < numeric_cast<size_t>(target_client_count)) {
            int32_t client_index {numeric_cast<int32_t>(Data->Clients.size()) + 1};
            auto settings {safe_alloc::make_unique<GlobalSettings>(false)};
            settings->CopyFrom(GetApp()->Settings);

            if (settings->Common.Packaged) {
                settings->SetSettingValue(SettingNames::Common_ResourcesPath, strex(settings->Common.ResourcesPath).combine_path(CLIENT_RESOURCE_PACKS_SUBDIR).str());
            }

            // The agent host of an embedded client reports its index and offsets a fixed port by it
            settings->SetSettingValue(SettingNames::Agent_EmbeddedIndex, strex("{}", client_index).str());
            // Embedded clients of a headless server draw with its null renderer; the setting tells their scripts and captures
            settings->SetSettingValue(SettingNames::Render_NullRenderer, "True");
            ClientStartupSettingsHook(*settings, client_index, true);

            auto client {safe_alloc::make_refcounted<ClientEngine>(settings, GetClientResources(*settings), &GetApp()->MainWindow)};
            client->Connect();
            Data->ClientSettings.emplace_back(std::move(settings));
            Data->Clients.emplace_back(std::move(client));
        }

        for (auto& client : Data->Clients) {
            client->MainLoop();
        }
    }
    catch (const std::exception& ex) {
        exceptions::report_and_exit(ex);
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }
}

static auto GetServer() -> ptr<ServerEngine>
{
    FO_VERIFY_AND_THROW(Data->Server, "Server engine is not created");
    return Data->Server;
}
