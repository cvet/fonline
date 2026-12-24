// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Application.h"
#include "Client.h"
#include "ClientRuntimeApi.h"
#include "ClientSessionMarker.h"
#include "MetadataRegistration.h"
#include "Settings.h"
#include "Updater.h"
#include "WebRelated.h"

#if !FO_TESTING_APP && !FO_HEADLESS_APP
#include "SDL3/SDL_main.h"
#endif

FO_USING_NAMESPACE();

FO_BEGIN_NAMESPACE
void ApplicationShutdownHook();
void ClientStartupSettingsHook(GlobalSettings& settings, int32_t client_index, bool embedded);
FO_END_NAMESPACE

struct ClientAppData
{
    refcount_nptr<ClientEngine> Client {};
    bool ResourcesSynced {};
    bool ReloadRequested {};
    string StagedRuntimePath {};
    string WritableRoot {};
    optional<Updater> ResourceUpdater {};
    vector<string> StartupArguments {};
};
FO_GLOBAL_DATA(ClientAppData, Data);

struct RequestedClientRuntime
{
    string Path {};
    string CompatibilityVersion {};
    bool CheckCompatibilityVersion {};
    bool ExplicitPath {};
    bool ForceEmbedded {}; // ForceEmbeddedRuntime setting (command-line form): skip the implicit bundled-DLL load
};

static auto RunEmbeddedOrLoadedClient(CommandLineArgs args) -> bool;
static auto RunClientFromLibrary(CommandLineArgs args, const RequestedClientRuntime& requested_runtime, string_view session_marker) -> optional<ClientRuntimeHostResult>;
static auto PromoteStagedReloadForRestart(string_view runtime_path) -> bool;
static auto RunEmbeddedClient(CommandLineArgs args) -> ClientRuntimeHostResult;
static auto RunClientRuntime(CommandLineArgs args) noexcept -> ClientRuntimeResult;
static void InitClientApp(CommandLineArgs args);
static void MainEntry(void* data);
static void CleanupClientApp() noexcept;
static auto TryLoadRuntime(const RequestedClientRuntime& requested_runtime, ClientRuntimeExports& exports) -> nptr<void>;
static auto ApplyStagedBinaryUpdate(string_view runtime_live_path) -> bool;
static auto VerifyStagedBinaryAuthorization(string_view runtime_live_path, string_view staged_path) -> bool;
static auto ResolveRequestedClientRuntime(CommandLineArgs args) -> RequestedClientRuntime;
static auto ResolveBundledRuntimePath() -> string;
static auto GetCurrentClientRuntimeFileName() -> string;

#if !FO_TESTING_APP
int main(int argc, char** argv) // Handled by SDL
#else
[[maybe_unused]] static auto ClientApp(CommandLineArgs args) -> int
#endif
{
    (void)global_data::create();

#if !FO_TESTING_APP
    ProgramArgs program_args {numeric_cast<int32_t>(argc), argv};
    CommandLineArgs args {program_args.GetArgs()};
#endif
    bool run_result {RunEmbeddedOrLoadedClient(args)};

    exit_app(run_result);
}

static auto RunEmbeddedOrLoadedClient(CommandLineArgs args) -> bool
{
    // The same rule the runtime applies, and it needs no settings, so both halves of the client agree on
    // one writable root without the runtime having to hand it back
    Data->WritableRoot = ResolveWritableRoot(args);

    // The host opens the file for the whole launch and the runtime appends to it, so the two halves of
    // one run read as one log
    string log_path {fs::make_writable_path(Data->WritableRoot, GetExeLogFileName())};

    // A crash or a hang is diagnosed from the log the next launch would otherwise truncate
    string previous_log_path {fs::make_writable_path(Data->WritableRoot, GetExePreviousLogFileName())};
    bool previous_log_kept {!fs::exists(log_path) || fs::rename(log_path, previous_log_path)};
    logging::to_file(log_path, false);

    // Another process holding the previous file open makes the rename fail, and that run's log is then lost
    if (!previous_log_kept) {
        logging::write(logging::type::warning, "Client runtime host: previous log could not be kept as {}", previous_log_path);
    }

    string session_marker {MakeClientSessionMarkerPath(Data->WritableRoot)};
    auto requested_runtime {ResolveRequestedClientRuntime(args)};
    bool can_self_update {CanSelfUpdateNativeModules(GetCurrentUpdatePlatform())};

    logging::write("Client runtime host: bundled DLL {}, compatibility check {}, explicit path {}, force embedded {}, native self-update {} for {}, embedded build {}, embedded compatibility {}", requested_runtime.Path, requested_runtime.CheckCompatibilityVersion ? "enabled" : "disabled", requested_runtime.ExplicitPath ? "yes" : "no", requested_runtime.ForceEmbedded ? "yes" : "no", can_self_update ? "enabled" : "disabled", GetCurrentBinaryUpdateTargetName(), FO_BUILD_HASH, FO_COMPATIBILITY_VERSION);

    // The bundled DLL is the authoritative runtime, so it wins wherever self-update exists;
    // RunClientFromLibrary falls back to the embedded engine when it is absent or fails to load
    bool can_load_bundled_runtime {requested_runtime.ExplicitPath || (!requested_runtime.ForceEmbedded && can_self_update)};

    if (can_load_bundled_runtime) {
        auto loaded_runtime_result {RunClientFromLibrary(args, requested_runtime, session_marker)};
        auto loaded_result {RunClientRuntimeHostPass(loaded_runtime_result, PromoteStagedReloadForRestart)};

        if (loaded_result.has_value()) {
            // Recorded rather than cleared: the process teardown that follows can hang too, and the next run tells
            // an exit that finished from one stuck in it by whether this process is still alive
            SetClientShutdownStage(session_marker, ClientShutdownStage::ExitRequested);
            return loaded_result.value();
        }

        logging::write(logging::type::warning, "Client runtime host: bundled DLL did not start, trying embedded fallback");
    }
    else {
        logging::write("Client runtime host: bundled DLL load skipped");
    }

    if (requested_runtime.CheckCompatibilityVersion && requested_runtime.CompatibilityVersion != FO_COMPATIBILITY_VERSION) {
        logging::write(logging::type::warning, "Client runtime host: embedded fallback rejected, requested compatibility {}, embedded compatibility {}", requested_runtime.CompatibilityVersion, FO_COMPATIBILITY_VERSION);
        return false;
    }

    auto embedded_runtime_result {RunEmbeddedClient(args)};
    auto embedded_result {RunClientRuntimeHostPass(embedded_runtime_result, PromoteStagedReloadForRestart)};

    FO_VERIFY_AND_THROW(embedded_result.has_value(), "Embedded client runtime pass did not return a result");
    SetClientShutdownStage(session_marker, ClientShutdownStage::ExitRequested);
    return embedded_result.value();
}

static auto RunClientFromLibrary(CommandLineArgs args, const RequestedClientRuntime& requested_runtime, string_view session_marker) -> optional<ClientRuntimeHostResult>
{
    logging::write("Client runtime host: preparing DLL {}, compatibility check {}", requested_runtime.Path, requested_runtime.CheckCompatibilityVersion ? "enabled" : "disabled");

    if (!ApplyStagedBinaryUpdate(requested_runtime.Path)) {
        logging::write(logging::type::warning, "Client runtime host: failed to apply staged binary update before loading {}", requested_runtime.Path);
        return std::nullopt;
    }

    if (!fs::exists(requested_runtime.Path)) {
        logging::write("Client runtime host: no bundled runtime DLL at {}, using embedded runtime", requested_runtime.Path);
        return std::nullopt;
    }

    ClientRuntimeExports exports {};
    auto runtime_module {TryLoadRuntime(requested_runtime, exports)};

    if (!runtime_module) {
        logging::write(logging::type::warning, "Client runtime host: failed to load DLL {}", requested_runtime.Path);
        return std::nullopt;
    }

    string loaded_runtime_name {exports.Metadata.RuntimeName != nullptr ? string(exports.Metadata.RuntimeName) : string()};
    string loaded_build_hash {exports.Metadata.BuildHash != nullptr ? string(exports.Metadata.BuildHash) : string()};
    string loaded_compat {exports.Metadata.CompatibilityVersion != nullptr ? string(exports.Metadata.CompatibilityVersion) : string()};

    logging::write("Client runtime host: loaded DLL {}, runtime {}, build {}, compatibility {}, ABI {}", requested_runtime.Path, loaded_runtime_name, loaded_build_hash, loaded_compat, exports.Metadata.HostAbiVersion);

    ClientRuntimeHostResult runtime_result {};
    runtime_result.Result.StructSize = numeric_cast<uint32_t>(sizeof(ClientRuntimeResult));
    runtime_result.LoadedBuildHash = loaded_build_hash;

    vector<char*> runtime_args {vector<char*>(args.size())};

    for (size_t index {0}; index < args.size(); ++index) {
        runtime_args[index] = args[index].get();
    }

    logging::write("Client runtime host: entering DLL {}, runtime {}, build {}", requested_runtime.Path, loaded_runtime_name, loaded_build_hash);
    exports.Run(numeric_cast<int32_t>(args.size()), runtime_args.data(), &runtime_result.Result);
    SetClientShutdownStage(session_marker, ClientShutdownStage::RuntimeReturned);
    CaptureClientRuntimeResultStrings(runtime_result.Result, runtime_result.RequestedRuntimePath, runtime_result.RequestedCompatibilityVersion);
    logging::write("Client runtime host: DLL {} returned {}, success {}, requested path {}, requested compatibility {}", requested_runtime.Path, ClientRuntimeResultKindToString(runtime_result.Result.ResultKind), runtime_result.Result.Success ? "yes" : "no", runtime_result.RequestedRuntimePath, runtime_result.RequestedCompatibilityVersion);

    // Not a reason to fall back to the embedded runtime: the library has run, so its own copies of the
    // statically linked runtimes are live in this process, and starting a second set beside them is unsafe
    if (!IsValidClientRuntimeResult(runtime_result.Result)) {
        logging::write(logging::type::warning, "Client runtime host: DLL {} returned invalid result {}, success {}, requested path {}", requested_runtime.Path, ClientRuntimeResultKindToString(runtime_result.Result.ResultKind), runtime_result.Result.Success ? "yes" : "no", runtime_result.RequestedRuntimePath);
        runtime_result.Result.ResultKind = ClientRuntimeResultKind::FatalError;
        runtime_result.Result.Success = false;
    }

    return runtime_result;
}

static auto PromoteStagedReloadForRestart(string_view runtime_path) -> bool
{
    FO_VERIFY_AND_THROW(!runtime_path.empty(), "Client runtime host received a reload result without a requested runtime path");

    if (!ApplyStagedBinaryUpdate(runtime_path)) {
        logging::write(logging::type::warning, "Client runtime host: failed to promote staged runtime at {}", runtime_path);
        return false;
    }

    auto bootstrap_path {MakeClientRuntimeBootstrapPath(Data->WritableRoot)};

    if (bootstrap_path.has_value()) {
        string runtime_file_name {GetCurrentClientRuntimeFileName()};

        if (!WriteClientRuntimeBootstrapTarget(bootstrap_path.value(), runtime_path, runtime_file_name)) {
            logging::write(logging::type::warning, "Client runtime host: failed to persist runtime bootstrap {} -> {}", bootstrap_path.value(), runtime_path);
            return false;
        }

        logging::write("Client runtime host: persisted runtime bootstrap {} -> {}", bootstrap_path.value(), runtime_path);
    }

    logging::write("Client runtime host: staged self-update promoted at {}, exiting for user restart", runtime_path);
    return true;
}

static auto RunEmbeddedClient(CommandLineArgs args) -> ClientRuntimeHostResult
{
    logging::write("Client runtime host: entering embedded client build {}, compatibility {}", FO_BUILD_HASH, FO_COMPATIBILITY_VERSION);

    ClientRuntimeHostResult runtime_result {};
    runtime_result.LoadedBuildHash = FO_BUILD_HASH;
    runtime_result.Result = RunClientRuntime(args);
    CaptureClientRuntimeResultStrings(runtime_result.Result, runtime_result.RequestedRuntimePath, runtime_result.RequestedCompatibilityVersion);
    logging::write("Client runtime host: embedded client returned {}, success {}, requested path {}, requested compatibility {}", ClientRuntimeResultKindToString(runtime_result.Result.ResultKind), runtime_result.Result.Success ? "yes" : "no", runtime_result.RequestedRuntimePath, runtime_result.RequestedCompatibilityVersion);
    return runtime_result;
}

static auto RunClientRuntime(CommandLineArgs args) noexcept -> ClientRuntimeResult
{
    ClientRuntimeResult runtime_result {};
    runtime_result.StructSize = numeric_cast<uint32_t>(sizeof(ClientRuntimeResult));
    runtime_result.ResultKind = ClientRuntimeResultKind::Shutdown;

    try {
#if FO_WEB
        for (size_t i {0}; i < args.size(); i++) {
            Data->StartupArguments.emplace_back(args.Get(i));
        }

        WebRelated::InitializePersistentData();
        WebRelated::StartMainLoop(MainEntry, nullptr);
#else
        InitClientApp(args);

#if FO_IOS
        MainEntry(nullptr);
        GetApp()->SetMainLoopCallback(MainEntry);

#elif FO_ANDROID
        while (!GetApp()->IsQuitRequested()) {
            MainEntry(nullptr);
        }

#else
        auto balancer {FrameBalancer(!GetApp()->Settings.Render.VSync, GetApp()->Settings.Render.Sleep, GetApp()->Settings.Render.FixedFPS)};

        while (!GetApp()->IsQuitRequested()) {
            balancer.StartLoop();
            MainEntry(nullptr);
            balancer.EndLoop();
        }
#endif
#endif

        logging::write("Exit from game");
        logging::write("Client runtime embedded: main loop exited");

        bool quit_success {GetApp()->GetRequestedQuitSuccess()};
        CleanupClientApp();

        if (Data->ReloadRequested) {
            logging::write("Client runtime embedded: requesting reload from {}", Data->StagedRuntimePath);
            runtime_result.ResultKind = ClientRuntimeResultKind::ReloadRequested;
            runtime_result.RequestedRuntimePath = Data->StagedRuntimePath.c_str();
            runtime_result.Success = true;
        }
        else {
            logging::write("Client runtime embedded: returning shutdown, success {}", quit_success ? "yes" : "no");
            runtime_result.Success = quit_success;
        }

        if (Data->ReloadRequested) {
            logging::write("Client runtime embedded: resetting application before reload");
            ResetApp();
        }
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Client runtime embedded: exception {}", ex.what());
        CleanupClientApp();
        exceptions::report_and_continue(ex);

        runtime_result.ResultKind = ClientRuntimeResultKind::FatalError;
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }

    logging::write("Client runtime embedded: calling application shutdown hook");
    safe_call([] { ApplicationShutdownHook(); });
    logging::write("Client runtime embedded: finished with {}, success {}", ClientRuntimeResultKindToString(runtime_result.ResultKind), runtime_result.Success ? "yes" : "no");

    return runtime_result;
}

static void InitClientApp(CommandLineArgs args)
{
    FO_TRACE_ZONE(App);

    logging::write("Client runtime embedded: starting InitApp, build {}, compatibility {}", FO_BUILD_HASH, FO_COMPATIBILITY_VERSION);
    InitApp(args, combine_enum(AppInitFlags::StandaloneClient, AppInitFlags::ShowMessageOnException, AppInitFlags::PrebakeResources, AppInitFlags::AppendLogFile));
    logging::write("Compatibility version: {}", GetApp()->Settings.Network.CompatibilityVersion);
    logging::write("Client runtime: embedded client build {}, compatibility {}", FO_BUILD_HASH, FO_COMPATIBILITY_VERSION);
}

static auto GetClient() -> ptr<ClientEngine>
{
    FO_VERIFY_AND_THROW(Data->Client, "Client engine is not created");
    return Data->Client;
}

static void MainEntry([[maybe_unused]] void* data)
{
    FO_TRACE_ZONE(App);

    if (!WebRelated::IsPersistentDataReady()) {
        return;
    }

#if FO_WEB
    if (!IsAppInitialized()) {
        vector<CommandLineArg> arguments;

        for (string& argument : Data->StartupArguments) {
            arguments.emplace_back(argument.data());
        }

        try {
            InitClientApp(CommandLineArgs {arguments});
        }
        catch (const std::exception& ex) {
            exceptions::report_and_exit(ex);
        }
    }
#endif

    if (GetApp()->IsQuitRequested()) {
#if FO_WEB
        // The simulated infinite loop never returns to RunClientRuntime, so an explicit quit finishes
        // the client here instead of leaving its shutdown work undone
        CleanupClientApp();
        WebRelated::StopMainLoop();
#endif
        return;
    }

    try {
        try {
            GetApp()->BeginFrame();
        }
        catch (const std::exception& ex) {
            exceptions::report_and_exit(ex);
        }

        auto end_frame {scope_success([&]() {
            try {
                GetApp()->EndFrame();
            }
            catch (const std::exception& ex) {
                exceptions::report_and_exit(ex);
            }
        })};

        if (!Data->Client) {
            try {
                if (!Data->ResourcesSynced) {
                    if (!GetApp()->Settings.Common.Packaged) {
                        Data->ResourcesSynced = true;
                        return;
                    }

                    if (!Data->ResourceUpdater) {
                        logging::write("Client runtime embedded: creating updater");
                        Data->ResourceUpdater.emplace(&GetApp()->Settings, &GetApp()->MainWindow);
                    }

                    if (!Data->ResourceUpdater->Process()) {
                        return;
                    }

                    auto result {Data->ResourceUpdater->GetResult()};
                    // The updater stages the new runtime under its own binary dir (the writable root
                    // for an installed client, the exe dir for a portable one); reload that exact path
                    string staged_runtime_path {Data->ResourceUpdater->GetRuntimeLivePath()};
                    Data->ResourceUpdater.reset();

                    switch (result) {
                    case UpdaterResult::ResourcesReady:
                        logging::write("Client runtime embedded: updater finished, resources ready");
                        Data->ResourcesSynced = true;
                        break;
                    case UpdaterResult::SettingsRestartRequired:
                        logging::write("Client runtime embedded: exiting for configuration restart");
                        GetApp()->RequestQuit();
                        return;
                    case UpdaterResult::BinariesStaged:
                        Data->StagedRuntimePath = staged_runtime_path;
                        Data->ReloadRequested = true;
                        logging::write("Client runtime embedded: updater staged binaries at {}", Data->StagedRuntimePath);
                        GetApp()->RequestQuit();
                        return;
                    default:
                        logging::write(logging::type::warning, "Client runtime embedded: updater failed");
                        ShowUpdaterFailure(result);
                        GetApp()->RequestQuit();
                        return;
                    }
                }

                if (!WebRelated::IsPersistentDataReady()) {
                    return;
                }

                ClientStartupSettingsHook(GetApp()->Settings, 1, false);
                auto settings {make_ptr(&GetApp()->Settings)};
                Data->Client = safe_alloc::make_refcounted<ClientEngine>(settings, GetClientResources(*settings), &GetApp()->MainWindow);
#if FO_HEADLESS_APP
                auto client {GetClient()};
                client->Connect();
#endif
            }
            catch (const std::exception& ex) {
                exceptions::report_and_exit(ex);
            }
        }

        try {
            auto client {GetClient()};
            client->MainLoop();
        }
        catch (const ResourcesOutdatedException&) {
            Data->ResourcesSynced = false;
            auto client {GetClient()};
            client->Shutdown();
            Data->Client.reset();
        }
        catch (const MetadataNotFoundException& ex) {
            exceptions::report_and_exit(ex);
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);

            if (GetApp()->Settings.Render.RecreateClientOnError) {
                auto client {GetClient()};
                client->Shutdown();
                Data->Client.reset();
            }
        }
    }
    catch (const std::exception& ex) {
        exceptions::report_and_exit(ex);
    }
}

static void CleanupClientApp() noexcept
{
    FO_TRACE_ZONE(App);

    Data->ResourceUpdater.reset();

    if (Data->Client) {
        safe_call([]() {
            auto client {GetClient()};
            client->Shutdown();
        });

        Data->Client.reset();
    }
}

static auto TryLoadRuntime(const RequestedClientRuntime& requested_runtime, ClientRuntimeExports& exports) -> nptr<void>
{
    FO_TRACE_ZONE(App);

    // Pinned from the first moment and never unloaded, even when rejected below: the library's static
    // initialization already registered process-wide callbacks into it (the allocator's per-thread cleanup)
    logging::write("Client runtime host: loading DLL {}", requested_runtime.Path);
    auto runtime_module {platform::load_pinned_module(requested_runtime.Path)};

    if (!runtime_module) {
        string load_error {platform::get_last_module_error()};
        logging::write(logging::type::warning, "Client runtime host: LoadModule failed for {}: {}", requested_runtime.Path, load_error);
        return nullptr;
    }

    auto query_exports {platform::get_func_addr<QueryClientRuntimeExportsFunc>(runtime_module, "FO_QueryClientRuntimeExports")};

    if (query_exports == nullptr) {
        string lookup_error {platform::get_last_module_error()};
        logging::write(logging::type::warning, "Client runtime host: DLL {} does not export FO_QueryClientRuntimeExports: {}", requested_runtime.Path, lookup_error);
        return nullptr;
    }

    exports = {};
    exports.StructSize = numeric_cast<uint32_t>(sizeof(ClientRuntimeExports));

    bool query_ok {query_exports(FO_CLIENT_RUNTIME_HOST_ABI_VERSION, &exports)};
    bool exports_valid {query_ok && IsValidClientRuntimeExports(exports)};
    bool abi_supported {exports_valid && IsSupportedClientRuntimeAbi(exports.Metadata.HostAbiVersion)};

    if (!query_ok || !exports_valid || !abi_supported) {
        logging::write(logging::type::warning, "Client runtime host: DLL {} rejected, export query {}, metadata {}, ABI {}, runtime ABI {}, host ABI {}", requested_runtime.Path, query_ok ? "ok" : "failed", exports_valid ? "valid" : "invalid", abi_supported ? "supported" : "unsupported", exports.Metadata.HostAbiVersion, FO_CLIENT_RUNTIME_HOST_ABI_VERSION);
        return nullptr;
    }

    if (requested_runtime.CheckCompatibilityVersion && !IsClientRuntimeCompatibilityMatch(exports.Metadata, requested_runtime.CompatibilityVersion)) {
        string metadata_compat {exports.Metadata.CompatibilityVersion != nullptr ? string(exports.Metadata.CompatibilityVersion) : string()};
        string metadata_build {exports.Metadata.BuildHash != nullptr ? string(exports.Metadata.BuildHash) : string()};
        logging::write(logging::type::warning, "Client runtime host: DLL {} rejected by compatibility check, requested {}, DLL compatibility {}, DLL build {}", requested_runtime.Path, requested_runtime.CompatibilityVersion, metadata_compat, metadata_build);
        return nullptr;
    }

    logging::write("Client runtime host: accepted DLL {}, runtime {}, build {}, compatibility {}, ABI {}", requested_runtime.Path, exports.Metadata.RuntimeName, exports.Metadata.BuildHash, exports.Metadata.CompatibilityVersion, exports.Metadata.HostAbiVersion);
    return runtime_module;
}

static auto ApplyStagedBinaryUpdate(string_view runtime_live_path) -> bool
{
    FO_TRACE_ZONE(App);

    // Staging follows the runtime being loaded: the install-dir base DLL on the initial load, the
    // writable-root DLL on an installed client's reload, and the exe dir for portable clients
    string staged_path {MakeClientRuntimeStagingPath(runtime_live_path)};
    string binary_dir {strex(runtime_live_path).extract_dir().str()};

    if (!fs::exists(staged_path)) {
        logging::write("Client runtime host: no staged DLL at {}", staged_path);
        (void)fs::remove_file(MakeClientRuntimeAuthorizationPath(runtime_live_path));
        PromoteStagedRuntimeCompanions(binary_dir);
        return true;
    }

    if (!VerifyStagedBinaryAuthorization(runtime_live_path, staged_path)) {
        logging::write(logging::type::warning, "Client runtime host: staged DLL authorization rejected for {}", staged_path);
        const string runtime_base_path {strex(runtime_live_path).erase_file_extension().str()};
        (void)fs::remove_file(staged_path);
        (void)fs::remove_file(MakeClientRuntimeAuthorizationPath(runtime_live_path));
        (void)fs::remove_file(MakeClientRuntimeStagingPath(strex("{}.pdb", runtime_live_path).str()));
        (void)fs::remove_file(MakeClientRuntimeStagingPath(strex("{}.pdb", runtime_base_path).str()));

        if (fs::exists(staged_path)) {
            logging::write(logging::type::warning, "Client runtime host: failed to discard unauthorized staged DLL {}", staged_path);
            return false;
        }

        logging::write("Client runtime host: discarded unauthorized staged DLL and will continue with the trusted live runtime");
        return true;
    }

    string final_path {string(runtime_live_path)};
    string backup_path {strex("{}{}", final_path, REPLACED_FILE_BACKUP_SUFFIX).str()};
    bool final_exists {fs::exists(final_path)};

    logging::write("Client runtime host: promoting staged DLL {} to {}, backup {}, live DLL exists {}", staged_path, final_path, backup_path, final_exists ? "yes" : "no");
    (void)fs::remove_file(backup_path);

    if (final_exists && !fs::rename(final_path, backup_path)) {
        logging::write(logging::type::warning, "Client runtime host: failed to move live DLL {} to backup {}", final_path, backup_path);
        return false;
    }

    if (!fs::rename(staged_path, final_path)) {
        logging::write(logging::type::warning, "Client runtime host: failed to promote staged DLL {} to {}", staged_path, final_path);

        if (final_exists) {
            (void)fs::rename(backup_path, final_path);
        }

        return false;
    }

    if (final_exists) {
        (void)fs::remove_file(backup_path);
    }

    (void)fs::remove_file(MakeClientRuntimeAuthorizationPath(runtime_live_path));
    PromoteStagedRuntimeCompanions(binary_dir);
    logging::write("Client runtime host: promoted staged DLL to {}", final_path);

    return true;
}

static auto VerifyStagedBinaryAuthorization(string_view runtime_live_path, string_view staged_path) -> bool
{
    FO_TRACE_ZONE(Core);

#if FO_UPDATE_MANIFEST_SIGNATURE_REQUIRED
    const string authorization_path = MakeClientRuntimeAuthorizationPath(runtime_live_path);
    const auto descriptor = fs::read_file(authorization_path);

    if (!descriptor.has_value() || descriptor->empty() || descriptor->size() > ContentUpdateMaxDescriptorSize) {
        return false;
    }

    vector<ContentUpdateTrustedPublicKey> trusted_keys;
    const auto append_trusted_keys = [&trusted_keys](string_view configured_keys) -> bool {
        if (configured_keys.empty()) {
            return true;
        }

        size_t key_pos = 0;

        while (key_pos <= configured_keys.size()) {
            const size_t separator = configured_keys.find(',', key_pos);
            const string_view key_entry = separator == string_view::npos ? configured_keys.substr(key_pos) : configured_keys.substr(key_pos, separator - key_pos);
            ContentUpdateTrustedPublicKey key;

            if (key_entry.empty() || !TryParseContentUpdateTrustedPublicKey(key_entry, key) || std::ranges::any_of(trusted_keys, [&key](const ContentUpdateTrustedPublicKey& trusted_key) { return trusted_key.KeyId == key.KeyId; })) {
                return false;
            }

            trusted_keys.emplace_back(key);

            if (separator == string_view::npos) {
                break;
            }

            key_pos = separator + 1;
        }

        return true;
    };

    if (!append_trusted_keys(FO_UPDATE_MANIFEST_TRUSTED_PUBLIC_KEYS) || trusted_keys.empty()) {
        return false;
    }

    // The host decides before any settings exist, so it takes the packaged state from the name built into the binary
    const string packaged_runtime_name {GetPackagedRuntimeName()};

    if ((packaged_runtime_name.empty() || FO_UPDATE_MANIFEST_ALLOW_PACKAGED_DEVELOPMENT_KEYS) && !append_trusted_keys(FO_UPDATE_MANIFEST_DEVELOPMENT_PUBLIC_KEYS)) {
        return false;
    }

    try {
        const auto staged_size = fs::file_size(staged_path);
        const auto staged_sha256 = fs::sha256_file(staged_path);

        if (!staged_size.has_value() || !staged_sha256.has_value()) {
            return false;
        }

        const string local_runtime_file_name = strex(runtime_live_path).extract_file_name().str();
        const string packaged_runtime_file_name = packaged_runtime_name.empty() ? string {} : strex("{}{}", packaged_runtime_name, GetClientRuntimeLibraryExtension()).str();
        return VerifyContentUpdateStagedBinaryAuthorization({make_ptr(descriptor->data()).reinterpret_as<const uint8_t>().get(), descriptor->size()}, GetCurrentBinaryUpdateTargetName(), FO_UPDATE_MANIFEST_MIN_RELEASE_SEQUENCE, trusted_keys, local_runtime_file_name, packaged_runtime_file_name, *staged_size, *staged_sha256);
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Client runtime host: invalid staged authorization: {}", ex.what());
    }

    return false;
#else
    ignore_unused(runtime_live_path);
    ignore_unused(staged_path);
    return true;
#endif
}

static auto ResolveRequestedClientRuntime(CommandLineArgs args) -> RequestedClientRuntime
{
    RequestedClientRuntime requested_runtime {};

    // Only a platform that loads native modules has a runtime beside an executable; an Android or iOS app has
    // no executable path at all, so resolving one there aborted every mobile client before its first frame
    if (CanSelfUpdateNativeModules(GetCurrentUpdatePlatform())) {
        requested_runtime.Path = ResolveBundledRuntimePath();
    }

    if (auto explicit_path {args.GetSettingValue(CommandLineSettings::ClientLibPath, std::nullopt)}) {
        requested_runtime.ExplicitPath = true;
        requested_runtime.Path = *explicit_path;
    }

    if (auto compatibility_version {args.GetSettingValue(CommandLineSettings::ClientLibCompatibilityVersion, std::nullopt)}) {
        requested_runtime.CompatibilityVersion = *compatibility_version;
        requested_runtime.CheckCompatibilityVersion = true;
    }

    string_view force_embedded {args.GetSettingValue(SettingNames::Client_ForceEmbeddedRuntime).value_or("0")};
    requested_runtime.ForceEmbedded = force_embedded != "0" && force_embedded != "false" && force_embedded != "False";

    return requested_runtime;
}

static auto ResolveBundledRuntimePath() -> string
{
    string install_runtime_path {GetClientRuntimeLivePath()};
    auto bootstrap_path {MakeClientRuntimeBootstrapPath(Data->WritableRoot)};

    if (!bootstrap_path.has_value()) {
        return install_runtime_path;
    }

    string runtime_file_name {GetCurrentClientRuntimeFileName()};
    string bootstrap_target {ResolveClientRuntimeBootstrapTarget(bootstrap_path.value(), runtime_file_name, install_runtime_path)};

    if (bootstrap_target == install_runtime_path) {
        logging::write("Client runtime host: runtime bootstrap {} selected no alternate runtime, using base runtime {}", bootstrap_path.value(), install_runtime_path);
        return install_runtime_path;
    }

    logging::write("Client runtime host: selected runtime {} from bootstrap {}", bootstrap_target, bootstrap_path.value());
    return bootstrap_target;
}

static auto GetCurrentClientRuntimeFileName() -> string
{
    return strex("{}{}", GetCurrentClientRuntimeLibraryName(), GetClientRuntimeLibraryExtension()).str();
}
