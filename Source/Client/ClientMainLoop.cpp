// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ClientMainLoop.h"

#include "Application.h"
#include "Client.h"
#include "MetadataRegistration.h"
#include "Settings.h"
#include "Updater.h"

FO_BEGIN_NAMESPACE

void ClientStartupSettingsHook(GlobalSettings& settings, int32_t client_index, bool embedded);

struct ClientMainLoopData
{
    refcount_nptr<ClientEngine> Client {};
    bool ResourcesSynced {};
    optional<Updater> ResourceUpdater {};
    optional<string> ReloadPath {};
};
FO_GLOBAL_DATA(ClientMainLoopData, ClientLoop);

static void SyncClientResources();
static auto GetClient() -> ptr<ClientEngine>;

void ClientFrame() noexcept
{
    FO_TRACE_ZONE(App);

    try {
        if (!ClientLoop->Client) {
            // The client starts in the next frame, which a browser holds back until the updated files are saved
            if (!ClientLoop->ResourcesSynced) {
                SyncClientResources();
                return;
            }

            ClientStartupSettingsHook(GetApp()->Settings, 1, false);
            auto settings {make_ptr(&GetApp()->Settings)};
            ClientLoop->Client = safe_alloc::make_refcounted<ClientEngine>(settings, GetClientResources(*settings), &GetApp()->MainWindow);

            // A headless client has no interface to connect from
            if (GetApp()->IsHeadless()) {
                auto client {GetClient()};
                client->Connect();
            }
        }

        try {
            auto client {GetClient()};
            client->MainLoop();
        }
        catch (const ResourcesOutdatedException&) {
            ClientLoop->ResourcesSynced = false;
            auto client {GetClient()};
            client->Shutdown();
            ClientLoop->Client.reset();
        }
        catch (const MetadataNotFoundException& ex) {
            exceptions::report_and_exit(ex);
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);

            if (GetApp()->Settings.Render.RecreateClientOnError) {
                auto client {GetClient()};
                client->Shutdown();
                ClientLoop->Client.reset();
            }
        }
    }
    catch (const std::exception& ex) {
        exceptions::report_and_exit(ex);
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }
}

void CleanupClient() noexcept
{
    FO_TRACE_ZONE(App);

    ClientLoop->ResourceUpdater.reset();

    if (ClientLoop->Client) {
        safe_call([]() {
            auto client {GetClient()};
            client->Shutdown();
        });

        ClientLoop->Client.reset();
    }
}

auto GetClientReloadPath() noexcept -> const optional<string>&
{
    return ClientLoop->ReloadPath;
}

static void SyncClientResources()
{
    FO_TRACE_ZONE(App);

    if (!GetApp()->Settings.Common.Packaged) {
        ClientLoop->ResourcesSynced = true;
        return;
    }

    if (!ClientLoop->ResourceUpdater) {
        logging::write("Client runtime: creating updater");
        ClientLoop->ResourceUpdater.emplace(&GetApp()->Settings, &GetApp()->MainWindow);
    }

    if (!ClientLoop->ResourceUpdater->Process()) {
        return;
    }

    auto result {ClientLoop->ResourceUpdater->GetResult()};
    // The updater stages the new runtime under its own binary dir (the writable root
    // for an installed client, the exe dir for a portable one); reload that exact path
    string staged_runtime_path {ClientLoop->ResourceUpdater->GetRuntimeLivePath()};
    ClientLoop->ResourceUpdater.reset();

    switch (result) {
    case UpdaterResult::ResourcesReady:
        logging::write("Client runtime: updater finished, resources ready");
        ClientLoop->ResourcesSynced = true;
        break;
    case UpdaterResult::SettingsRestartRequired:
        logging::write("Client runtime: exiting for configuration restart");
        GetApp()->RequestQuit();
        break;
    case UpdaterResult::BinariesStaged:
        logging::write("Client runtime: updater staged binaries at {}", staged_runtime_path);
        ClientLoop->ReloadPath = std::move(staged_runtime_path);
        GetApp()->RequestQuit();
        break;
    default:
        logging::write(logging::type::warning, "Client runtime: updater failed");
        ShowUpdaterFailure(result);
        GetApp()->RequestQuit();
        break;
    }
}

static auto GetClient() -> ptr<ClientEngine>
{
    FO_VERIFY_AND_THROW(ClientLoop->Client, "Client engine is not created");
    return ClientLoop->Client;
}

FO_END_NAMESPACE
