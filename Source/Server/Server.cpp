// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Server.h"

#include "AngelScriptBackend.h"
#include "AngelScriptScripting.h"
#include "AnyData.h"
#include "Application.h"
#include "ClientDataValidation.h"
#include "EntitySync.h"
#include "ImGuiStuff.h"
#include "ManagedScriptBackend.h"
#include "ManagedScripting.h"
#include "MetadataRegistration.h"
#include "Movement.h"
#include "NativeScriptBackend.h"
#include "NativeScripting.h"
#include "PropertiesSerializer.h"
#include "ResourceDefaults.h"

FO_BEGIN_NAMESPACE

void ServerInitHook(ptr<ServerEngine>);

static auto TakeInnerCustomEntities(ptr<Entity> holder) -> vector<refcount_ptr<CustomEntity>>;
static void CollectEndingItems(const vector<ptr<Item>>& items, vector<refcount_ptr<Item>>& ending_items);
static void EnsureItemTreeSynced(const vector<ptr<Item>>& items);
static auto RequireCritterMapAccess(ptr<Critter> cr) -> refcount_nptr<Map>;
#if FO_NATIVE_SCRIPTING
static void InstallNativeScriptHooks(ptr<ServerEngine> server);
#endif

class FO_TSA_SCOPED_CAPABILITY ServerQuiescenceGuard final
{
public:
    ServerQuiescenceGuard(mutex& target, bool try_only) FO_TSA_ACQUIRE(target) :
        _target {&target}
    {
        if (try_only) {
            if (!_target->try_lock()) {
                throw VerificationException("Simulation control is busy; retry after releasing the external lock");
            }
        }
        else {
            _target->lock();
        }
    }

    ServerQuiescenceGuard(const ServerQuiescenceGuard&) = delete;
    ServerQuiescenceGuard(ServerQuiescenceGuard&&) noexcept = delete;
    auto operator=(const ServerQuiescenceGuard&) -> ServerQuiescenceGuard& = delete;
    auto operator=(ServerQuiescenceGuard&&) noexcept -> ServerQuiescenceGuard& = delete;
    ~ServerQuiescenceGuard() FO_TSA_RELEASE() { _target->unlock(); }

private:
    ptr<mutex> _target;
};

static constexpr timespan JOB_STATS_SAMPLE_INTERVAL {std::chrono::seconds {1}};
static constexpr timespan JOB_STATS_ROLLING_WINDOW {std::chrono::minutes {1}};
static constexpr timespan PLAYER_LOCK_WAIT_REPORT_TIME {std::chrono::milliseconds {200}};

thread_local nptr<ServerEngine> ExternalLockOwner {};
thread_local bool ExternalLockQuiescenceCallback {};

static auto MakeCritterMovementJobKey(ident_t cr_id) -> WorkerJobKey
{
    return WorkerJobKey {.Type = WorkerJobType::CritterMovement, .Id = numeric_cast<size_t>(cr_id.underlying_value())};
}

auto GetServerResources(GlobalSettings& settings) -> FileSystem
{
    FileSystem resources {};
    resources.AddPacksSource(settings.Common.Packaged, settings.Common.Packaged ? settings.Common.ResourcesPath : settings.Baking.BakeOutput, settings.GetServerResourcePacks());
    return resources;
}

ServerEngine::ServerEngine(ptr<GlobalSettings> settings, FileSystem&& resources, optional<ServerSnapshotRestore> restore_snapshot, function<void(ServerHooks&)> configure_hooks) :
    BaseEngine(settings, std::move(resources),
        [&] {
            ptr<EngineMetadata> metadata {this};
            RegisterServerMetadata(metadata, &resources);
        }),
    EntityMngr(make_ptr(this)),
    MapMngr(make_ptr(this)),
    CrMngr(make_ptr(this)),
    ItemMngr(make_ptr(this)),
    _restoreSnapshot {std::move(restore_snapshot)}
{
    logging::write("Start server");
    logging::write("Updater version: {}", FO_UPDATER_VERSION);
    logging::write("Compatibility version: {}", Settings->Network.CompatibilityVersion);
    logging::write("Metadata version: {}", GetMetadataVersion());

    if (_restoreSnapshot) {
        ValidateServerSnapshotState(_restoreSnapshot->State);

        if (_restoreSnapshot->Payload.empty()) {
            throw ServerSnapshotException("Snapshot restore requires a database payload");
        }
        if (_restoreSnapshot->State.CompatibilityVersion != Settings->Network.CompatibilityVersion) {
            throw ServerSnapshotException("Snapshot compatibility version mismatch", _restoreSnapshot->State.CompatibilityVersion, Settings->Network.CompatibilityVersion);
        }
        if (_restoreSnapshot->State.MetadataVersion != GetMetadataVersion()) {
            throw ServerSnapshotException("Snapshot metadata version mismatch", _restoreSnapshot->State.MetadataVersion, GetMetadataVersion());
        }

        try {
            RestoreRandomState(_restoreSnapshot->State.RandomState);
        }
        catch (const std::exception& ex) {
            throw ServerSnapshotException("Snapshot random state is invalid", ex.what());
        }
    }

    if (configure_hooks) {
        configure_hooks(Hooks);
    }

    // Scripts and native hooks register their agent tools while the starter initializes them
#if FO_HAVE_AGENT_SERVER
    CreateAgentHost();
#else
    // Not an error here: the setting may target the agent hosts of embedded clients
    if (Settings->Agent.Enabled) {
        logging::write("Agent.Enabled is set, but this build does not compile the agent interface into the server role");
    }
#endif

    _starter.set_exception_handler([this](const std::exception& ex) FO_DEFERRED {
        exceptions::report_and_continue(ex);

        _startingError = true;

        // Clear jobs
        return true;
    });

    // Publish every startup stage before the worker can clear the queue on failure
    _starter.pause();
    auto clear_pending_startup {scope_exit([this]() noexcept { _starter.clear(); })};

    _starter.add_job(WrapJobWithSync([this]() FO_DEFERRED { return InitHealthFileJob(); }));
    _starter.add_job(WrapJobWithSync([this]() FO_DEFERRED { return InitScriptSystemJob(); }));
    _starter.add_job(WrapJobWithSync([this]() FO_DEFERRED { return InitNetworkingJob(); }));
    _starter.add_job(WrapJobWithSync([this]() FO_DEFERRED { return InitStorageJob(); }));
    _starter.add_job(WrapJobWithSync([this]() FO_DEFERRED { return InitMetadataJob(); }));
    _starter.add_job(WrapJobWithSync([this]() FO_DEFERRED { return InitLanguageJob(); }));
    _starter.add_job(WrapJobWithSync([this]() FO_DEFERRED { return InitMapsJob(); }));
    _starter.add_job(WrapJobWithSync([this]() FO_DEFERRED { return InitClientPacksJob(); }));
    _starter.add_job(WrapJobWithSync([this]() FO_DEFERRED { return InitGameLogicJob(); }));
    _starter.add_job(WrapJobWithSync([this]() FO_DEFERRED { return InitDoneJob(); }));

    _starter.resume();
    clear_pending_startup.release();
}

ServerEngine::~ServerEngine()
{
    // Engine-owned content whose billets are entities: released here, before the count below is taken, so that
    // data belonging to the engine does not read as a reference that escaped it
    MapMngr.ClearStaticMaps();

    // Every server entity borrows this engine (property registrars, protos, hashes, managers), so one that outlives it dangles; the
    // script references and the world registry are gone by now, so a non-zero count is a native reference that was never given back
    int32_t live_entities {_liveEntityCount.load(std::memory_order_acquire)};
    FO_VERIFY_AND_CONTINUE(live_entities == 0, "Server entities outlived the server engine", live_entities);
}

auto ServerEngine::RequireCurrentSyncContext() const -> ptr<SyncContext>
{
    auto ctx {GetCurrentSyncContext()};
    FO_VERIFY_AND_THROW(ctx, "Missing script execution context");
    return ctx;
}

FO_LTA_TRUSTED(ScriptLocksAreScoped, "f3604590") auto ServerEngine::RunScriptContext(const function<void()>& callback) -> timespan
{
    ScopedSyncContext nested {};

    callback();
    return nested.GetContext().GetLockWaitDuration();
}

auto ServerEngine::GetCustomEntity(hstring type_name, ident_t id) -> refcount_nptr<Entity>
{
    auto custom_entity {EntityMngr.GetCustomEntity(type_name, id)};

    if (!custom_entity) {
        return nullptr;
    }

    auto custom_entity_holder {std::move(custom_entity).take_not_null()};
    refcount_ptr<Entity> entity {std::move(custom_entity_holder)};
    return entity;
}

void ServerEngine::DestroyEntity(ptr<Entity> entity)
{
    auto server_entity {entity.dyn_cast<ServerEntity>()};
    FO_VERIFY_AND_THROW(server_entity, "Only an entity of the server can be destroyed here", entity->GetTypeName());

    // A script names the entity, and nothing tells whether it has locked the entity and its holder
    ValidateEntityAccess(server_entity);
    ValidateEntityAccess(server_entity->GetParentRaw());

    EntityMngr.DestroyEntity(server_entity);
}

auto ServerEngine::FireEvent(const vector<EventCallbackData>& callbacks, FuncCallData& call) noexcept -> EventResult
{
    if (callbacks.empty()) {
        return EventResult::ContinueChain;
    }

    // Engine-wide invariant: a primary SyncContext is always active when an event fires
    FO_STRONG_ASSERT(GetCurrentSyncContext(), "Server event fired without active sync context");

    return Entity::FireEvent(callbacks, call);
}

auto ServerEngine::WrapJobWithSync(work_thread::job body) -> work_thread::job
{
    return [body_ = std::move(body)]() FO_DEFERRED -> std::optional<timespan> {
        ScopedSyncContext sync_ctx {};

        return body_();
    };
}

// The main worker drops a job that throws, while without the next run no sync point is served or the game time stands still
auto ServerEngine::WrapPeriodicJobWithSync(work_thread::job body) -> work_thread::job
{
    return WrapJobWithSync([this, body_ = std::move(body)]() FO_DEFERRED -> std::optional<timespan> {
        try {
            return body_();
        }
        catch (const std::exception& ex) {
            // A shutdown aborts the waits that are in its way
            if (!IsShutdownInProgress()) {
                exceptions::report_and_continue(ex);
            }

            return WorkerPool::FAILED_RUN_DELAY;
        }
    });
}

void ServerEngine::CountServerStatsJob() noexcept
{
    _completedServerStatsJobs.fetch_add(1, std::memory_order_relaxed);
}

// The engine is no ServerEntity: its own lock protects its properties and the entities it holds
FO_LTA_TRUSTED(AccessIsChecked, "c2318f78") void ServerEngine::ValidateAccess() const
{
    if (Settings->Server.SingleThreadedLogic || _ownedLock.IsHeldByCurrentThread()) {
        return;
    }

    throw ScriptException("Game data access without the Game lock");
}

FO_LTA_TRUSTED(PropertyHoldsGame, "a1bd7990") void ServerEngine::LockForPropertyAccess()
{
    _ownedLock.Acquire(NextSyncTicket());
}

FO_LTA_TRUSTED(PropertyHoldsGame, "a96d941d") void ServerEngine::UnlockForPropertyAccess() noexcept
{
    _ownedLock.Release();
}

FO_LTA_TRUSTED(PropertyHoldsGame, "c179489f") void ServerEngine::LockForPropertyAccessShared()
{
    _ownedLock.AcquireShared(NextSyncTicket());
}

FO_LTA_TRUSTED(PropertyHoldsGame, "f0c47267") void ServerEngine::UnlockForPropertyAccessShared() noexcept
{
    _ownedLock.ReleaseShared();
}

void ServerEngine::FlushExactSyncTime()
{
    FO_VERIFY_AND_THROW(GameTime.IsTimeSynchronized(), "Game time is not synchronized");

    // The handler of the time property uses the mark under the same lock
    LockForPropertyAccess();
    auto unlock {scope_exit([this]() noexcept { UnlockForPropertyAccess(); })};

    _persistedSyncTimeMark = GameTime.GetSynchronizedTime();
    ptr<const Property> prop {GetPropertySynchronizedTime()};
    auto value {AnyData::Value {numeric_cast<int64_t>(_persistedSyncTimeMark.milliseconds())}};
    DbStorage.Update(GameCollectionName, ident_t {1}, prop->GetName(), value);
}

void ServerEngine::ScheduleDelayedCallback(timespan delay, function<void()> body)
{
    _workerPool->Submit(delay, [this, body = std::move(body)]() FO_DEFERRED -> std::optional<timespan> {
        auto complete_stats_job {scope_exit([this]() noexcept { CountServerStatsJob(); })};

        body();
        return std::nullopt;
    });
}

auto ServerEngine::InitHealthFileJob() -> std::optional<timespan>
{
    FO_TRACE_ZONE(Engine);

    if (!Settings->Server.WriteHealthFile) {
        return std::nullopt;
    }

    auto exe_path {platform::get_exe_path()};
    string health_file_name {strex("{}_Health.txt", exe_path ? strvex(exe_path.value()).extract_file_name().erase_file_extension() : string_view(FO_DEV_NAME)).str()};
    _healthFileName = fs::make_writable_path(Settings->Common.UserWritablePath, health_file_name);

    if (WriteHealthFile("Starting...")) {
        _mainWorker.add_job(WrapPeriodicJobWithSync([this]() FO_DEFERRED { return HealthFileJob(); }));
    }
    else {
        logging::write(logging::type::warning, "Can't write health file '{}'", _healthFileName);
    }

    return std::nullopt;
}

auto ServerEngine::HealthFileJob() -> std::optional<timespan>
{
    FO_TRACE_ZONE(Engine);

    if (_started && _healthWriter.get_jobs_count() == 0) {
        _healthWriter.add_job([this, health_info = GetHealthInfo()]() FO_DEFERRED { return HealthFileWriteJob(health_info); });
    }

    return std::chrono::milliseconds {Settings->Server.HealthFilePeriodMs};
}

auto ServerEngine::RpcWatchdogJob() -> std::optional<timespan>
{
    FO_TRACE_ZONE(Network);

    if (IsShutdownInProgress()) {
        return std::nullopt;
    }

    vector<shared_ptr<ServerConnection::RuntimeState>> states {};

    {
        scoped_lock locker {_rpcStatesLocker};

        std::erase_if(_rpcStates, [](const auto& weak_state) {
            auto state {weak_state.lock()};
            return !state || !ServerConnection::IsRuntimeStateActive(state);
        });

        states.reserve(_rpcStates.size());

        for (const auto& weak_state : _rpcStates) {
            if (auto state {weak_state.lock()}) {
                states.emplace_back(std::move(state));
            }
        }
    }

    nanotime now {nanotime::now()};

    for (auto& state : states) {
        safe_call([&] { ServerConnection::CheckRuntimeState(state, now); });
    }

    return std::chrono::milliseconds {100};
}

auto ServerEngine::HealthFileWriteJob(const string& health_info) -> std::optional<timespan>
{
    FO_TRACE_ZONE(FileSystem);

    string buf {};
    buf.reserve(health_info.size() + 128);
    buf += strex("{} v{}\n\n", Settings->Common.GameName, Settings->Common.GameVersion);
    buf += health_info;
    WriteHealthFile(buf);

    return std::nullopt;
}

auto ServerEngine::WriteHealthFile(string_view text) -> bool
{
    std::ofstream health_file {std::filesystem::path {fs::make_path(_healthFileName)}, std::ios::binary | std::ios::trunc};

    if (!health_file) {
        return false;
    }

    if (!text.empty()) {
        health_file.write(text.data(), static_cast<std::streamsize>(text.size()));
    }

    health_file.flush();
    return !!health_file;
}

auto ServerEngine::InitScriptSystemJob() -> std::optional<timespan>
{
    FO_TRACE_ZONE(Engine);

    logging::write("Initialize script system");

    MapScriptTypes(this);
    MapEngineType<Player>(GetBaseType(Player::ENTITY_TYPE_NAME));
    MapEngineType<Item>(GetBaseType(Item::ENTITY_TYPE_NAME));
    MapEngineType<StaticItem>(GetBaseType("StaticItem"));
    MapEngineType<Critter>(GetBaseType(Critter::ENTITY_TYPE_NAME));
    MapEngineType<Map>(GetBaseType(Map::ENTITY_TYPE_NAME));
    MapEngineType<Location>(GetBaseType(Location::ENTITY_TYPE_NAME));

#if FO_ANGELSCRIPT_SCRIPTING
    InitAngelScriptScripting(this, *Settings, Resources);
#endif
#if FO_MANAGED_SCRIPTING
    InitManagedScripting(this, &Resources, fs::make_writable_path(Settings->Common.UserWritablePath, Settings->Common.CachePath));
#endif
#if FO_NATIVE_SCRIPTING
    InitNativeScripting(this, Settings, Resources, fs::make_writable_path(Settings->Common.UserWritablePath, Settings->Common.CachePath), "Server", GetLinkedNativeScriptLibrary("Server"));
    InstallNativeScriptHooks(this);
#endif

    // Every backend binds only the migrators it defines, so completeness is known after the last one
    VerifyDocumentMigrators();

    return std::nullopt;
}

#if FO_NATIVE_SCRIPTING
static void InstallNativeScriptHooks(ptr<ServerEngine> server)
{
    FO_TRACE_ZONE(Engine);

    nptr<NativeScriptBackend> backend {server->GetBackend<NativeScriptBackend>(ScriptSystemBackend::NATIVE_BACKEND_INDEX)};

    if (!backend) {
        return;
    }

    const string& owner {backend->GetOrigin()};
    const vector<shared_ptr<NativeScriptHook>>& hooks {backend->GetHost()->GetHooks()};

    auto find_hook {[&hooks](int32_t hook_id) -> shared_ptr<NativeScriptHook> { return hooks.at(numeric_cast<size_t>(hook_id)); }};
    auto to_visibility_mode {[](int64_t result) -> CritterVisibilityMode { return static_cast<CritterVisibilityMode>(numeric_cast<std::underlying_type_t<CritterVisibilityMode>>(result)); }};

    if (auto hook {find_hook(FO_NATIVE_HOOK_SERVER_CRITTER_VISIBILITY)}) {
        server->Hooks.SetCritterVisibility(owner, [hook, to_visibility_mode](ptr<const Map> map, ptr<const Critter> observer, ptr<const Critter> target) -> CritterVisibilityMode {
            FONativeHookArgs args {};
            args.Entities[0] = MakeNativeScriptEntityHandle(map);
            args.Entities[1] = MakeNativeScriptEntityHandle(observer);
            args.Entities[2] = MakeNativeScriptEntityHandle(target);

            return to_visibility_mode(hook->Invoke(args));
        });
    }
    if (auto hook {find_hook(FO_NATIVE_HOOK_SERVER_ITEM_VISIBILITY)}) {
        server->Hooks.SetItemVisibility(owner, [hook](ptr<const Map> map, ptr<const Critter> observer, ptr<const Item> item) -> bool {
            FONativeHookArgs args {};
            args.Entities[0] = MakeNativeScriptEntityHandle(map);
            args.Entities[1] = MakeNativeScriptEntityHandle(observer);
            args.Entities[2] = MakeNativeScriptEntityHandle(item);

            return hook->Invoke(args) != 0;
        });
    }
    if (auto hook {find_hook(FO_NATIVE_HOOK_SERVER_VIEW_MAP_CRITTER_VISIBILITY)}) {
        server->Hooks.SetViewMapCritterVisibility(owner, [hook, to_visibility_mode](ptr<const Map> map, nptr<const Entity> context, mpos hex, ptr<const Critter> target) -> CritterVisibilityMode {
            FONativeHookArgs args {};
            args.Entities[0] = MakeNativeScriptEntityHandle(map);
            args.Entities[1] = MakeNativeScriptEntityHandle(context);
            args.Entities[2] = MakeNativeScriptEntityHandle(target);
            args.Values[0] = numeric_cast<int32_t>(hex.x);
            args.Values[1] = numeric_cast<int32_t>(hex.y);

            return to_visibility_mode(hook->Invoke(args));
        });
    }
    if (auto hook {find_hook(FO_NATIVE_HOOK_SERVER_VIEW_MAP_ITEM_VISIBILITY)}) {
        server->Hooks.SetViewMapItemVisibility(owner, [hook](ptr<const Map> map, nptr<const Entity> context, mpos hex, ptr<const Item> item) -> bool {
            FONativeHookArgs args {};
            args.Entities[0] = MakeNativeScriptEntityHandle(map);
            args.Entities[1] = MakeNativeScriptEntityHandle(context);
            args.Entities[2] = MakeNativeScriptEntityHandle(item);
            args.Values[0] = numeric_cast<int32_t>(hex.x);
            args.Values[1] = numeric_cast<int32_t>(hex.y);

            return hook->Invoke(args) != 0;
        });
    }
    if (auto hook {find_hook(FO_NATIVE_HOOK_SERVER_INVENTORY_ITEM_VISIBILITY)}) {
        server->Hooks.SetInventoryItemVisibility(owner, [hook](ptr<const Item> item) -> bool {
            FONativeHookArgs args {};
            args.Entities[0] = MakeNativeScriptEntityHandle(item);

            return hook->Invoke(args) != 0;
        });
    }
}
#endif

auto ServerEngine::InitNetworkingJob() -> std::optional<timespan>
{
    FO_TRACE_ZONE(Engine);

    logging::write("Start networking");

    FO_VERIFY_AND_THROW(Settings->ServerNetwork.MaxMessageSize >= 0, "ServerNetwork.MaxMessageSize must not be negative", Settings->ServerNetwork.MaxMessageSize);
    FO_VERIFY_AND_THROW(Settings->ServerNetwork.MaxBufferedInputSize >= 0, "ServerNetwork.MaxBufferedInputSize must not be negative", Settings->ServerNetwork.MaxBufferedInputSize);
    FO_VERIFY_AND_THROW(Settings->ServerNetwork.MaxRemoteCallPayloadSize >= 0, "ServerNetwork.MaxRemoteCallPayloadSize must not be negative", Settings->ServerNetwork.MaxRemoteCallPayloadSize);
    FO_VERIFY_AND_THROW(Settings->ServerNetwork.MaxPropertyDataSize >= 0, "ServerNetwork.MaxPropertyDataSize must not be negative", Settings->ServerNetwork.MaxPropertyDataSize);
    FO_VERIFY_AND_THROW(Settings->ServerNetwork.MaxMessagesPerProcessPass >= 0, "ServerNetwork.MaxMessagesPerProcessPass must not be negative", Settings->ServerNetwork.MaxMessagesPerProcessPass);
    FO_VERIFY_AND_THROW(Settings->ServerNetwork.PingPeriodMs > 0, "ServerNetwork.PingPeriodMs must be above 0", Settings->ServerNetwork.PingPeriodMs);
    FO_VERIFY_AND_THROW(Settings->ServerNetwork.RemoteCallWarningTimeMs >= 0, "ServerNetwork.RemoteCallWarningTimeMs must not be negative");
    FO_VERIFY_AND_THROW(Settings->ServerNetwork.RemoteCallTimeoutMs >= 0, "ServerNetwork.RemoteCallTimeoutMs must not be negative");
    FO_VERIFY_AND_THROW(Settings->ServerNetwork.RemoteCallWarningPeriodMs >= 0, "ServerNetwork.RemoteCallWarningPeriodMs must not be negative");
    FO_VERIFY_AND_THROW(Settings->ServerNetwork.MaxPendingRemoteCalls >= 0, "ServerNetwork.MaxPendingRemoteCalls must not be negative");
    FO_VERIFY_AND_THROW(Settings->ServerNetwork.MaxBufferedInputSize == 0 || Settings->ServerNetwork.MaxMessageSize == 0 || Settings->ServerNetwork.MaxBufferedInputSize >= Settings->ServerNetwork.MaxMessageSize, "ServerNetwork.MaxBufferedInputSize must be zero or at least ServerNetwork.MaxMessageSize", Settings->ServerNetwork.MaxBufferedInputSize, Settings->ServerNetwork.MaxMessageSize);
    VerifyInboundRemoteCallLimits();

    // Every connection runs the secure channel, so a server without its key must not accept anyone
    _channelIdentity.emplace(ParseSecureChannelKey(Settings->ServerNetwork.ChannelSecretKey, SettingNames::ServerNetwork_ChannelSecretKey));
    logging::write("Secure channel public key {}", crypto::format_key(_channelIdentity->GetPublicKey()));

    if (!Settings->ServerNetwork.DisableInterthreadTransport) {
        unique_ptr<NetworkServer> interthread_server {NetworkServer::StartInterthreadServer(Settings, [this](shared_ptr<NetworkServerConnection> net_connection) FO_DEFERRED { OnNewConnection(std::move(net_connection)); })};
        _connectionServers.emplace_back(std::move(interthread_server));
    }

    if (Settings->ServerNetwork.DisableNetworking) {
        logging::write("Skip remote networking startup");
        return std::nullopt;
    }

    auto on_connection {[this](shared_ptr<NetworkServerConnection> net_connection) FO_DEFERRED { OnNewConnection(std::move(net_connection)); }};

    if (Settings->ServerNetwork.EnableUdp) {
        StartConnectionServer("UDP", [&] { return NetworkServer::StartUdpSocketsServer(Settings, on_connection); });
    }

#if FO_HAVE_ASIO
    StartConnectionServer("TCP", [&] { return NetworkServer::StartAsioServer(Settings, on_connection); });
#endif
#if FO_HAVE_WEB_SOCKETS
    StartConnectionServer("WebSockets", [&] { return NetworkServer::StartWebSocketsServer(Settings, on_connection); });
#endif

    return std::nullopt;
}

auto ServerEngine::InitStorageJob() -> std::optional<timespan>
{
    FO_TRACE_ZONE(Engine);

    const auto& entity_types {GetEntityTypes()};

    DataBaseCollectionSchemas collection_schemas {};
    collection_schemas.reserve(1 + entity_types.size() + Settings->DataBase.CustomCollections.size());

    unordered_map<hstring, DataBaseKeyType> registered_collection_types {};
    registered_collection_types.reserve(1 + entity_types.size() + Settings->DataBase.CustomCollections.size());

    auto register_collection {[&collection_schemas, &registered_collection_types](hstring collection_name, DataBaseKeyType key_type) {
        FO_VERIFY_AND_THROW(!collection_name.as_str().empty(), "Database collection registration received an empty collection name", key_type, registered_collection_types.size());

        if (registered_collection_types.contains(collection_name)) {
            throw DataBaseException("Duplicate database collection name", collection_name.as_str());
        }

        registered_collection_types.emplace(collection_name, key_type);
        collection_schemas.emplace_back(collection_name, key_type);
        return true;
    }};

    auto register_custom_collection {[&](string_view entry) {
        auto separator {entry.find(':')};

        if (separator == string_view::npos || separator == 0 || separator + 1 >= entry.size() || entry.find(':', separator + 1) != string_view::npos) {
            throw DataBaseException("Invalid database collection setting", entry);
        }

        string collection_name {strex(entry.substr(0, separator)).trim().str()};
        string key_type_name {strex(entry.substr(separator + 1)).trim().str()};

        if (collection_name.empty() || key_type_name.empty()) {
            throw DataBaseException("Invalid database collection setting", entry);
        }

        DataBaseKeyType key_type {};

        if (strex(key_type_name).lower().trim().str() == "int") {
            key_type = DataBaseKeyType::IntId;
        }
        else if (strex(key_type_name).lower().trim().str() == "str") {
            key_type = DataBaseKeyType::String;
        }
        else {
            throw DataBaseException("Unknown database key type", key_type_name);
        }

        register_collection(Hashes.to_hashed_string(collection_name), key_type);
    }};

    register_collection(GameCollectionName, DataBaseKeyType::IntId);

    for (const auto& type_desc : entity_types | std::views::values) {
        register_collection(type_desc.PropRegistrar->GetTypeNamePlural(), DataBaseKeyType::IntId);
    }
    for (const auto& entry : Settings->DataBase.CustomCollections) {
        register_custom_collection(entry);
    }

    DbStorage = ConnectToDataBase(Settings, Settings->DataBase.Storage, collection_schemas, [] {
        FO_VERIFY_AND_THROW(IsAppInitialized(), "App is not initialized");
        GetApp()->RequestQuit(false);
    });

    if (_restoreSnapshot) {
        // The world is replaced before anything reads it, and the payload is released right after so a
        // long-lived server does not keep a second copy of the whole database in memory
        DbStorage.RestoreSnapshot(_restoreSnapshot->Payload);
        _restoreSnapshot->Payload = {};
    }

    return std::nullopt;
}

static auto GetSyncedProperties(nptr<const PropertyRegistrar> registrar) -> vector<ptr<const Property>>
{
    FO_VERIFY_AND_THROW(registrar, "Missing property registrar");

    vector<ptr<const Property>> props {};

    for (size_t i {1}; i < registrar->GetPropertiesCount(); i++) {
        auto prop {registrar->GetPropertyByIndex(numeric_cast<int32_t>(i))};
        FO_VERIFY_AND_THROW(prop, "Property not found by index");

        if (!prop->IsDisabled() && prop->IsSynced()) {
            props.emplace_back(prop);
        }
    }

    return props;
}

auto ServerEngine::InitMetadataJob() -> std::optional<timespan>
{
    FO_TRACE_ZONE(Engine);

    logging::write("Setup engine");

    // Every handler is named in place, because the lifetime audit does not see through a member pointer.
    // Those that run no scripts are registered as quiet ones

    // Properties that sending to clients
    for (ptr<const Property> prop : GetSyncedProperties(GetPropertyRegistrar(GameProperties::ENTITY_TYPE_NAME))) {
        prop->AddQuietPostSetter([this](nptr<Entity> entity, ptr<const Property> changed_prop) FO_DEFERRED {
            FO_VERIFY_AND_THROW(entity, "Missing entity in property post-setter");
            OnSendGlobalValue(entity, changed_prop);
        });
    }
    for (ptr<const Property> prop : GetSyncedProperties(GetPropertyRegistrar(PlayerProperties::ENTITY_TYPE_NAME))) {
        prop->AddQuietPostSetter([this](nptr<Entity> entity, ptr<const Property> changed_prop) FO_DEFERRED {
            FO_VERIFY_AND_THROW(entity, "Missing entity in property post-setter");
            OnSendPlayerValue(entity, changed_prop);
        });
    }
    for (ptr<const Property> prop : GetSyncedProperties(GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME))) {
        prop->AddPostSetter(
            [this](nptr<Entity> entity, ptr<const Property> changed_prop) FO_DEFERRED {
                FO_VERIFY_AND_THROW(entity, "Missing entity in property post-setter");
                OnSendItemValue(entity, changed_prop);
            },
            true);
    }
    for (ptr<const Property> prop : GetSyncedProperties(GetPropertyRegistrar(CritterProperties::ENTITY_TYPE_NAME))) {
        prop->AddQuietPostSetter([this](nptr<Entity> entity, ptr<const Property> changed_prop) FO_DEFERRED {
            FO_VERIFY_AND_THROW(entity, "Missing entity in property post-setter");
            OnSendCritterValue(entity, changed_prop);
        });
    }
    for (ptr<const Property> prop : GetSyncedProperties(GetPropertyRegistrar(MapProperties::ENTITY_TYPE_NAME))) {
        prop->AddQuietPostSetter([this](nptr<Entity> entity, ptr<const Property> changed_prop) FO_DEFERRED {
            FO_VERIFY_AND_THROW(entity, "Missing entity in property post-setter");
            OnSendMapValue(entity, changed_prop);
        });
    }
    for (ptr<const Property> prop : GetSyncedProperties(GetPropertyRegistrar(LocationProperties::ENTITY_TYPE_NAME))) {
        prop->AddQuietPostSetter([this](nptr<Entity> entity, ptr<const Property> changed_prop) FO_DEFERRED {
            FO_VERIFY_AND_THROW(entity, "Missing entity in property post-setter");
            OnSendLocationValue(entity, changed_prop);
        });
    }

    for (const auto& type_desc : GetEntityTypes() | std::views::values) {
        if (type_desc.Exported) {
            continue;
        }

        for (ptr<const Property> prop : GetSyncedProperties(type_desc.PropRegistrar)) {
            prop->AddQuietPostSetter([this](nptr<Entity> entity, ptr<const Property> changed_prop) FO_DEFERRED {
                FO_VERIFY_AND_THROW(entity, "Missing entity in property post-setter");
                OnSendCustomEntityValue(entity, changed_prop);
            });
        }
    }

    // Properties with custom behaviours
    auto get_property {[](nptr<const PropertyRegistrar> registrar, int32_t prop_index) -> ptr<const Property> {
        FO_VERIFY_AND_THROW(registrar, "Missing property registrar");
        auto prop {registrar->GetPropertyByIndex(prop_index)};
        FO_VERIFY_AND_THROW(prop, "Property not found by index");
        return prop;
    }};

    auto item_registrar {GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME)};

    get_property(item_registrar, Item::Hidden_RegIndex)->AddPostSetter([this](nptr<Entity> entity, ptr<const Property> changed_prop) FO_DEFERRED {
        FO_VERIFY_AND_THROW(entity, "Missing entity in property post-setter");
        OnSetItemHidden(entity, changed_prop);
    });

    for (auto prop_index : {Item::NoBlock_RegIndex, Item::ShootThru_RegIndex, Item::IsGag_RegIndex, Item::IsTrigger_RegIndex}) {
        get_property(item_registrar, prop_index)->AddQuietPostSetter([this](nptr<Entity> entity, ptr<const Property> changed_prop) FO_DEFERRED {
            FO_VERIFY_AND_THROW(entity, "Missing entity in property post-setter");
            OnSetItemRecacheHex(entity, changed_prop);
        });
    }
    for (auto prop_index : {Item::PicMap_RegIndex, Item::MultihexLines_RegIndex}) {
        get_property(item_registrar, prop_index)->AddQuietPostSetter([this](nptr<Entity> entity, ptr<const Property> changed_prop) FO_DEFERRED {
            FO_VERIFY_AND_THROW(entity, "Missing entity in property post-setter");
            OnSetItemFootprint(entity, changed_prop);
        });
    }

    // Properties that saving to database. The newest quiet handler runs first, so these are registered last: no other one
    // that fails, such as a send, can keep a stored value from being saved
    ptr<const Property> sync_time_prop {GetPropertySynchronizedTime()};

    sync_time_prop->AddQuietPostSetter([this](nptr<Entity> entity, ptr<const Property> changed_prop) FO_DEFERRED {
        FO_VERIFY_AND_THROW(entity, "Missing entity in property post-setter");
        OnSaveSynchronizedTime(entity, changed_prop);
    });

    for (const auto& type_desc : GetEntityTypes() | std::views::values) {
        ptr<const PropertyRegistrar> registrar {type_desc.PropRegistrar};

        for (size_t i {1}; i < registrar->GetPropertiesCount(); i++) {
            auto prop {registrar->GetPropertyByIndex(numeric_cast<int32_t>(i))};
            FO_VERIFY_AND_THROW(prop, "Property not found by index");

            if (prop->IsDisabled()) {
                continue;
            }
            if (!prop->IsDataBaseStored()) {
                continue;
            }
            if (prop == sync_time_prop) {
                continue;
            }

            prop->AddQuietPostSetter([this](nptr<Entity> entity, ptr<const Property> changed_prop) FO_DEFERRED {
                FO_VERIFY_AND_THROW(entity, "Missing entity in property post-setter");
                OnSaveEntityValue(entity, changed_prop);
            });
        }
    }

    return std::nullopt;
}

static auto FindServerTextCollections(FileSystem& resources) -> vector<string>
{
    FO_TRACE_ZONE(Engine);

    vector<string> collections {};

    for (const auto& text_file_header : resources.FilterFiles(ResourceExtensions::FotxtBinServer)) {
        auto name_triplet {strvex(text_file_header.GetNameNoExt()).split('.')};
        FO_VERIFY_AND_THROW(name_triplet.size() == 3, "Baked text filename must contain pack prefix, text pack name and language suffix", text_file_header.GetPath(), name_triplet.size());

        if (std::ranges::find(collections, name_triplet[1]) == collections.end()) {
            collections.emplace_back(name_triplet[1]);
        }
    }

    return collections;
}

auto ServerEngine::InitLanguageJob() -> std::optional<timespan>
{
    FO_TRACE_ZONE(Engine);

    logging::write("Load language data");

    _defaultLang = TextPack {&Hashes};
    _defaultLang.LoadFromResources(Resources, Settings->Client.Language);
    SetCurLangName(Settings->Client.Language);

    // Server-only collections exist in every bake language and in the default pack, so scripts see every key;
    // the baked server packs name them, so the server needs no list
    _serverTextCollections = FindServerTextCollections(Resources);

    if (!_serverTextCollections.empty()) {
        BakeLanguageConfig bake_languages {TextPack::ParseBakeLanguages(Settings->Common.Languages)};

        for (const string& lang_name : bake_languages.Languages) {
            auto texts {safe_alloc::make_shared<TextPack>(&Hashes)};
            texts->LoadFromResources(Resources, lang_name, ResourceExtensions::FotxtBinServer);
            _serverTexts.emplace_back(lang_name, std::move(texts));
        }

        auto default_texts {FindServerTexts(Settings->Client.Language)};
        FO_VERIFY_AND_THROW(default_texts, "Default language is not a bake language, so it has no server texts", Settings->Client.Language);
        _defaultLang.Merge(*default_texts);
    }

    return std::nullopt;
}

auto ServerEngine::InitMapsJob() -> std::optional<timespan>
{
    FO_TRACE_ZONE(Engine);

    logging::write("Load maps data");

    MapMngr.LoadFromResources();

    return std::nullopt;
}

auto ServerEngine::InitClientPacksJob() -> std::optional<timespan>
{
    FO_TRACE_ZONE(Engine);

    if (Settings->Common.Packaged) {
        logging::write("Initialize updater backend with client resources using {} storage", Settings->ServerNetwork.UpdateFilesInMemory ? "memory" : "disk");

        _updaterBackend.emplace();
        _updaterBackend->LoadFromClientResources(*Settings, GetMetadataVersion());

        if (Settings->Network.FastUpdateEnabled && Settings->ServerNetwork.FastUpdateServerEnabled && _updaterBackend->IsFastUpdateEnabled() && Settings->ServerNetwork.FastUpdateBindPort > 0) {
            _fastUpdateServer.emplace(*Settings, *_updaterBackend);

            if (!_fastUpdateServer->Start()) {
                _fastUpdateServer.reset();
                logging::write(logging::type::warning, "Fast updater UDP mirror is disabled because bind failed on {}:{}", Settings->ServerNetwork.FastUpdateBindHost, Settings->ServerNetwork.FastUpdateBindPort);
            }
        }
        else if (Settings->Network.FastUpdateEnabled && Settings->ServerNetwork.FastUpdateServerEnabled && !_updaterBackend->IsFastUpdateEnabled()) {
            logging::write(logging::type::warning, "Fast updater UDP mirror is disabled because no valid endpoints are advertised");
        }
        else if (Settings->Network.FastUpdateEnabled && Settings->ServerNetwork.FastUpdateServerEnabled) {
            logging::write(logging::type::warning, "Fast updater UDP mirror is disabled because bind port is not configured");
        }
    }
    else {
        logging::write("Skip updater backend initialization in unpackaged mode");
    }

    return std::nullopt;
}

auto ServerEngine::InitGameLogicJob() -> std::optional<timespan>
{
    FO_TRACE_ZONE(Engine);

    logging::write("Start game logic");

    // The frame-time job repeats itself after this period, so a zero one would never let the main worker rest
    FO_VERIFY_AND_THROW(Settings->Server.FrameTimePeriodUs > 0, "Server.FrameTimePeriodUs must be above 0", Settings->Server.FrameTimePeriodUs);

    try {
        // Globals
        auto globals_doc {DbStorage.Get(GameCollectionName, ident_t {1})};

        {
            LockForPropertyAccess();
            auto unlock_globals {scope_exit([this]() noexcept { UnlockForPropertyAccess(); })};

            if (globals_doc.Empty()) {
                AnyData::Document doc {};
                doc.Emplace(PropertiesSerializer::NAME_DOCUMENT_KEY, string("Globals"));
                DbStorage.Insert(GameCollectionName, ident_t {1}, doc);
                SetSynchronizedTime(synctime(std::chrono::milliseconds {1}));
            }
            else {
                AnyData::Document updates {};
                (void)PropertiesSerializer::MigrateDocument(GetProperties()->GetRegistrar(), globals_doc, &updates);

                if (!updates.Empty()) {
                    DbStorage.UpdateFields(GameCollectionName, ident_t {1}, updates);
                }

                if (!PropertiesSerializer::LoadFromDocument(GetPropertiesForEdit(), globals_doc, Hashes, *this)) {
                    throw ServerInitException("Failed to load globals document");
                }
            }

            if (_restoreSnapshot) {
                if (globals_doc.Empty()) {
                    throw ServerInitException("Snapshot restore requires a stored global state");
                }
                if (GetSynchronizedTime() != _restoreSnapshot->State.SynchronizedTime) {
                    throw ServerInitException("Snapshot synchronized time does not match its database payload", GetSynchronizedTime(), _restoreSnapshot->State.SynchronizedTime);
                }
                if (GetLastEntityId() != _restoreSnapshot->State.LastEntityId) {
                    throw ServerInitException("Snapshot entity id boundary does not match its database payload", GetLastEntityId(), _restoreSnapshot->State.LastEntityId);
                }
            }
        }

        // Before any script can create an entity: a generated world, like a restored one, must never hand out
        // an id a baked map file already uses for its static items, which share the client's item index
        EntityMngr.InitEntityIdBoundary();

        // Worker pool
        int32_t worker_threads {Settings->Server.SingleThreadedLogic ? 1 : Settings->Server.WorkerThreads};
        _workerPool.emplace("ServerPool", worker_threads, &_shutdownInProgress, /*start_paused*/ true);

        AssertStarterSimulationControl();
        FrameAdvance(false);

        {
            LockForPropertyAccessShared();
            auto unlock_globals {scope_exit([this]() noexcept { UnlockForPropertyAccessShared(); })};

            GameTime.SetSynchronizedTime(GetSynchronizedTime());
        }

        SuspendSimulationWork();
        _startupSimulationPause = true;

        if (_restoreSnapshot) {
            TimeEventMngr.ReserveTimeEventIds(_restoreSnapshot->State.LastTimeEventId);
        }

        TimeEventManager::DispatcherHooks hooks {};
        hooks.Schedule = [this](refcount_ptr<Entity> entity, uint32_t event_id, timespan delay) { OnTimeEventSchedule(std::move(entity), event_id, delay); };
        hooks.Cancel = [this](uint32_t event_id) { OnTimeEventCancel(event_id); };
        TimeEventMngr.SetDispatcherHooks(std::move(hooks));

        // Scripting
        logging::write("Init script modules");

        ServerInitHook(this);
        // A native script library claimed its hooks at startup and a native extension in ServerInitHook
        Hooks.Seal();
        InitModules();

        // Snapshot timers exist before every init event, so a handler that re-arms behind CountTimeEvent finds the
        // restored timer instead of adding a second one; entity-owned ones wait for their owners to load
        RestoreSnapshotTimeEvents(/*entity_owners*/ false);
        if (_updaterBackend) {
            const uint64_t catalog_generation = _updaterBackend->GetContentUpdateCatalogGeneration();
            FO_STRONG_ASSERT(catalog_generation != 0, "Packaged server updater catalog has no generation");
            (void)OnContentUpdateCatalogReady.Fire(catalog_generation);
        }

        if (OnInit.Fire() == EventResult::StopChain) {
            throw ServerInitException("Initialization script failed");
        }

        // Prototypes and metadata are final here and no connection is accepted before the server starts
        _outboundHashes = safe_alloc::make_unique<OutboundHashCollector>(*this, _serverTextCollections);

        // Init world
        if (globals_doc.Empty()) {
            logging::write("Generate world");

            if (OnGenerateWorld.Fire() == EventResult::StopChain) {
                throw ServerInitException("Generate world script failed");
            }

            RestoreSnapshotTimeEvents(/*entity_owners*/ true);
        }
        else {
            logging::write("Restore world");

            size_t errors {0};

            try {
                EntityMngr.LoadEntities();
            }
            catch (const std::exception& ex) {
                exceptions::report_and_continue(ex);
                errors++;
            }

            if (errors != 0) {
                throw ServerInitException("Something went wrong during world restoring");
            }

            // Restored timers exist before their owner's init event, as the global ones do
            RestoreSnapshotTimeEvents(/*entity_owners*/ true);

            try {
                EntityMngr.InitLoadedEntities();
            }
            catch (const std::exception& ex) {
                exceptions::report_and_continue(ex);
                throw ServerInitException("Something went wrong during world restoring");
            }
        }

        if (_restoreSnapshot) {
            SyncWholeWorld(*RequireCurrentSyncContext());
            RestoreSnapshotCritterMovements();
        }

        logging::write("Start world");

        // Start script
        if (OnStart.Fire() == EventResult::StopChain) {
            throw ServerInitException("Start script failed");
        }
    }
    catch (...) {
        // Don't change database
        DbStorage.ClearChanges();

        throw;
    }

    // Start automatic committing only after successful initialization
    DbStorage.StartCommitChanges();
    DbStorage.WaitCommitChanges();

    // Advance time after initialization
    FrameAdvance(false);

    return std::nullopt;
}

auto ServerEngine::InitDoneJob() -> std::optional<timespan>
{
    FO_TRACE_ZONE(Engine);

    FO_VERIFY_AND_THROW(!_started, "Started is already set");
    FO_VERIFY_AND_THROW(_workerPool, "Missing required worker pool");

    logging::write("Start server complete!");

    nanotime stats_begin {nanotime::now()};
    uint64_t completed_jobs {GetCompletedServerJobsCount()};

    _stats.ServerStartTime = stats_begin;
    _stats.JobCounterBegin = stats_begin;
    _stats.JobCounterBeginTotal = completed_jobs;
    _stats.JobsTotal = completed_jobs;
    _stats.JobTimeStamps.clear();
    _stats.JobTimeStamps.emplace_back(stats_begin, completed_jobs);

    _mainWorker.add_job(WrapPeriodicJobWithSync([this]() FO_DEFERRED { return SyncPointJob(); }));
    _mainWorker.add_job(WrapPeriodicJobWithSync([this]() FO_DEFERRED { return FrameTimeJob(); }));

    if (_fastUpdateServer) {
        _mainWorker.add_job([this]() FO_DEFERRED { return FastUpdaterJob(); });
    }

    AssertStarterSimulationControl();
    _startupSimulationPause = false;

    if (!_manualSimulationPause && _simulationHolds.empty()) {
        RestoreSimulationWork();
    }

#if FO_ANGELSCRIPT_SCRIPTING
    if (auto backend {GetBackend<AngelScriptBackend>(ScriptSystemBackend::ANGELSCRIPT_BACKEND_INDEX)}) {
        backend->DeferGarbageSearch();
    }
#endif

    _workerPool->Resume();

#if FO_HAVE_AGENT_SERVER
    StartAgentHost();
#endif

    // Set started flag AFTER workerPool is resumed and mainWorker has jobs queued so
    // external observers (tests, network OnNewConnection) only see a fully-running server
    FinishStartingUp();
    _started = true;
    _rpcWatchdog.add_job([this]() FO_DEFERRED { return RpcWatchdogJob(); });

    return std::nullopt;
}

void ServerEngine::OnTimeEventSchedule(refcount_ptr<Entity> entity, uint32_t event_id, timespan delay)
{
    auto key {WorkerJobKey {.Type = WorkerJobType::TimeEvent, .Id = static_cast<size_t>(event_id)}};

    _workerPool->Submit(key, delay, [this, entity_hold = std::move(entity), event_id]() mutable FO_DEFERRED -> std::optional<timespan> { return TimeEventJob(entity_hold, event_id); });
}

auto ServerEngine::TimeEventJob(ptr<Entity> entity, uint32_t event_id) -> std::optional<timespan>
{
    FO_TRACE_ZONE(Engine);

    if (!entity->IsGlobal()) {
        auto ctx {RequireCurrentSyncContext()};
        auto server_entity {entity.dyn_cast<ServerEntity>()};
        FO_VERIFY_AND_THROW(server_entity, "Time event entity is not a server entity");
        ctx->SyncEntity(server_entity);
    }

    return TimeEventMngr.FireAndAdvance(entity, event_id);
}

void ServerEngine::OnTimeEventCancel(uint32_t event_id)
{
    auto key {WorkerJobKey {.Type = WorkerJobType::TimeEvent, .Id = static_cast<size_t>(event_id)}};
    _workerPool->Cancel(key);
}

auto ServerEngine::SyncPointJob() -> std::optional<timespan>
{
    FO_TRACE_ZONE(Engine);

    SyncPoint();

#if FO_ANGELSCRIPT_SCRIPTING
    SearchScriptGarbage();
#endif

    // Sample server stats at the sync tick: online counts, uptime, job throughput and CPU load
    {
        scoped_lock locker {_notLoggedInPlayersLocker};

        _stats.CurOnline = _notLoggedInPlayers.size() + EntityMngr.GetPlayersCount();
        _stats.MaxOnline = std::max(_stats.MaxOnline, _stats.CurOnline);
    }

    _stats.RejectedConnections = _rejectedConnections.load(std::memory_order_relaxed);
    _stats.RejectedByRate = _rejectedByRate.load(std::memory_order_relaxed);

    nanotime cur_time {nanotime::now()};
    _stats.Uptime = cur_time - _stats.ServerStartTime;
    UpdateJobStats(cur_time);
    UpdateCpuStats(cur_time);
    ReportScriptOverruns();

#if FO_HAVE_AGENT_SERVER
    UpdateAgentStatus(cur_time);
#endif

#if FO_TRACE_ENABLED
    TracyPlot("Server jobs per second", numeric_cast<int64_t>(_stats.JobsPerSecond));
#endif

    return std::chrono::milliseconds {Settings->Server.SyncPointPeriodMs};
}

#if FO_ANGELSCRIPT_SCRIPTING
// The search for cyclic garbage reads what every script may change, so no worker runs one meanwhile
void ServerEngine::SearchScriptGarbage()
{
    FO_TRACE_ZONE(Script);

    auto backend {GetBackend<AngelScriptBackend>(ScriptSystemBackend::ANGELSCRIPT_BACKEND_INDEX)};

    if (!backend || !backend->IsGarbageSearchDue()) {
        return;
    }

    _workerPool->Pause();
    auto resume_workers {scope_exit([this]() noexcept { safe_call([this] { _workerPool->Resume(); }); })};

    backend->SearchGarbage();
}
#endif

auto ServerEngine::FrameTimeJob() -> std::optional<timespan>
{
    try {
        FrameAdvance(!IsSimulationPaused());
    }
    catch (const EntityLockWaitAbortedException&) {
        if (IsShutdownInProgress()) {
            return std::nullopt;
        }

        throw;
    }

    return std::chrono::microseconds {Settings->Server.FrameTimePeriodUs};
}

auto ServerEngine::FastUpdaterJob() -> std::optional<timespan>
{
    FO_TRACE_ZONE(Core);

    _fastUpdateServer->Poll();

    return std::chrono::milliseconds {1};
}

// The engine already logs overruns with repeat summaries; the server drains the records so that an agent watching the
// event stream sees them, since nothing else drains them on the server
void ServerEngine::ReportScriptOverruns()
{
    vector<ScriptOverrunRecord> overruns {TakeScriptOverruns()};

#if FO_HAVE_AGENT_SERVER
    for (const ScriptOverrunRecord& overrun : overruns) {
        PublishAgentScriptOverrun(overrun);
    }
#endif
}

void ServerEngine::OnPlayerConnected(ptr<Player> not_logged_in_player)
{
    auto key {WorkerJobKey {.Type = WorkerJobType::NotLoggedInPlayer, .Id = static_cast<size_t>(not_logged_in_player.as_uintptr())}};
    ScopedSyncContext ctx {};

    // Nobody covers a new session on the network thread, so its own lock is captured before the list, the
    // connection callback and the worker job can lead to it
    ctx.GetContext().EnsureFreshEntitySynced(not_logged_in_player);

    {
        scoped_lock locker {_notLoggedInPlayersLocker};

        _notLoggedInPlayers.emplace_back(not_logged_in_player.hold_ref());
    }

    scope_fail rollback_publication {[&]() noexcept {
        safe_call([&] {
            scoped_lock locker {_notLoggedInPlayersLocker};

            vec_remove_unique_value(_notLoggedInPlayers, not_logged_in_player.hold_ref());
        });

        safe_call([&] { not_logged_in_player->GetConnection()->HardDisconnect(DisconnectReason::ProtocolError); });
        DestroyPlayer(not_logged_in_player);
    }};

    not_logged_in_player->GetConnection()->SetDataArrivedCallback([this, key]() FO_DEFERRED { _workerPool->Wake(key); });
    _workerPool->Submit(key, [this, not_logged_in_player_ = not_logged_in_player.hold_ref()]() mutable FO_DEFERRED -> std::optional<timespan> { return NotLoggedInPlayerJob(not_logged_in_player_); });
    rollback_publication.release();
}

auto ServerEngine::NotLoggedInPlayerJob(ptr<Player> not_logged_in_player) -> std::optional<timespan>
{
    FO_TRACE_ZONE(Engine);

    auto complete_stats_job {scope_exit([this]() noexcept { CountServerStatsJob(); })};

    SyncPlayerInput(not_logged_in_player);

    if (not_logged_in_player->IsDestroyed()) {
        return std::nullopt;
    }

    auto connection {not_logged_in_player->HoldConnection()};

    try {
        ProcessConnection(not_logged_in_player, connection);
        ProcessNotLoggedInPlayer(not_logged_in_player, connection);
    }
    catch (const UnknownMessageException&) {
        logging::write(logging::type::warning, "Invalid network data from host {}:{}", connection->GetHost(), connection->GetPort());
        connection->HardDisconnect(DisconnectReason::ProtocolError);
    }
    catch (const NetBufferException& ex) {
        RejectMalformedInput(connection, ex);
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
    }

    // FO_LTA_KEEP: Nothing below uses the player, but the job would run once more for one that is gone
    if (not_logged_in_player->IsDestroyed()) {
        return std::nullopt;
    }

    KeepConnectionTurn(WorkerJobKey {.Type = WorkerJobType::NotLoggedInPlayer, .Id = static_cast<size_t>(not_logged_in_player.as_uintptr())}, connection);

    return std::chrono::milliseconds {Settings->ServerNetwork.ConnectionProcessPeriodMs};
}

void ServerEngine::OnPlayerLoggedIn(ptr<Player> player, nptr<Player> not_logged_in_player)
{
    if (not_logged_in_player) {
        auto not_logged_in_key {WorkerJobKey {.Type = WorkerJobType::NotLoggedInPlayer, .Id = static_cast<size_t>(not_logged_in_player.as_uintptr())}};
        _workerPool->Cancel(not_logged_in_key);
    }

    if (!not_logged_in_player || !(player == not_logged_in_player)) {
        auto same_addr_key {WorkerJobKey {.Type = WorkerJobType::NotLoggedInPlayer, .Id = static_cast<size_t>(player.as_uintptr())}};
        _workerPool->Cancel(same_addr_key);
    }

    auto key {WorkerJobKey {.Type = WorkerJobType::Player, .Id = static_cast<size_t>(player->GetId().underlying_value())}};

    player->GetConnection()->SetDataArrivedCallback([this, key]() FO_DEFERRED { _workerPool->Wake(key); });

    _workerPool->Submit(key, [this, player_ = player.hold_ref()]() mutable FO_DEFERRED -> std::optional<timespan> { return PlayerJob(player_); });
    // The idle run of a player who has come back may be queued already, and it takes this one's place
    _workerPool->Wake(key);
}

auto ServerEngine::PlayerJob(ptr<Player> player) -> std::optional<timespan>
{
    FO_TRACE_ZONE(Engine);

    auto complete_stats_job {scope_exit([this]() noexcept { CountServerStatsJob(); })};

    SyncPlayerInput(player);

    if (player->IsDestroyed()) {
        return std::nullopt;
    }

    auto connection {player->HoldConnection()};

    try {
        ProcessConnection(player, connection);
        ProcessPlayer(player, connection);
    }
    catch (const NetBufferException& ex) {
        RejectMalformedInput(connection, ex);
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
    }

    // FO_LTA_KEEP: Nothing below uses the player, but its job would wait in the queue, and a new login under the same id
    // would get none of its own
    if (player->IsDestroyed()) {
        return std::nullopt;
    }

    KeepConnectionTurn(WorkerJobKey {.Type = WorkerJobType::Player, .Id = static_cast<size_t>(player->GetId().underlying_value())}, connection);

    return std::chrono::milliseconds {Settings->ServerNetwork.ConnectionProcessPeriodMs};
}

// Nothing new has to arrive for the messages a pass leaves unread, nor for the leave of a connection the server has closed
// itself, so the next run is due them as much as this one was
void ServerEngine::KeepConnectionTurn(WorkerJobKey key, ptr<ServerConnection> connection)
{
    bool work_left {connection->IsHardDisconnected()};

    if (!work_left) {
        ServerConnection::InBufAccessor in_buf {connection};

        work_left = in_buf->GetBufferedUnreadSize() != 0;
    }
    if (work_left) {
        _workerPool->MarkInputLeft(key);
    }
}

// A peer's broken framing is dropped with its connection, not reported: headless reports end the whole application
void ServerEngine::RejectMalformedInput(ptr<ServerConnection> connection, const NetBufferException& ex)
{
    string_view stage {connection->IsHandshakeComplete() ? "network" : "handshake"};

    logging::write(logging::type::warning, "Invalid {} data from host {}:{}: {} ({})", stage, connection->GetHost(), connection->GetPort(), ex.message(), strex(", ").join(ex.params()).str());

    connection->HardDisconnect(DisconnectReason::ProtocolError);
}

void ServerEngine::UpdateJobStats(nanotime cur_time)
{
    uint64_t completed_jobs {GetCompletedServerJobsCount()};

    _stats.JobsTotal = completed_jobs;

    if (!_stats.JobCounterBegin || _stats.JobTimeStamps.empty()) {
        _stats.JobCounterBegin = cur_time;
        _stats.JobCounterBeginTotal = completed_jobs;
        _stats.JobTimeStamps.clear();
        _stats.JobTimeStamps.emplace_back(cur_time, completed_jobs);
        return;
    }

    if (cur_time - _stats.JobCounterBegin < JOB_STATS_SAMPLE_INTERVAL) {
        return;
    }

    // Sample once per second so the rolling-minute window stays small (the counters are
    // monotonic except for a one-time drop when the worker pool is destroyed at shutdown,
    // which the underflow guards absorb)
    _stats.JobsPerSecond = completed_jobs >= _stats.JobCounterBeginTotal ? completed_jobs - _stats.JobCounterBeginTotal : 0;
    _stats.JobCounterBegin = cur_time;
    _stats.JobCounterBeginTotal = completed_jobs;

    _stats.JobTimeStamps.emplace_back(cur_time, completed_jobs);

    while (_stats.JobTimeStamps.size() > 1 && cur_time - _stats.JobTimeStamps.front().first > JOB_STATS_ROLLING_WINDOW) {
        _stats.JobTimeStamps.pop_front();
    }

    uint64_t minute_begin_jobs {_stats.JobTimeStamps.front().second};
    _stats.JobsPerMinute = completed_jobs >= minute_begin_jobs ? completed_jobs - minute_begin_jobs : 0;
}

void ServerEngine::UpdateCpuStats(nanotime cur_time)
{
    constexpr timespan CPU_SAMPLE_INTERVAL {std::chrono::seconds {1}};

    if (_stats.LastCpuUsageSampleTime && cur_time - _stats.LastCpuUsageSampleTime < CPU_SAMPLE_INTERVAL) {
        return;
    }

    platform::cpu_usage_snapshot current_snapshot {platform::get_cpu_usage_snapshot()};

    if (_stats.LastCpuUsageSnapshot.has_value()) {
        auto previous_snapshot {make_ptr(&*_stats.LastCpuUsageSnapshot)};
        size_t core_count {std::min(previous_snapshot->cores.size(), current_snapshot.cores.size())};
        size_t logical_core_count {std::max<size_t>(numeric_cast<size_t>(current_snapshot.logical_core_count), 1)};

        _stats.CpuCoreLoads.clear();
        _stats.CpuCoreLoads.reserve(core_count);
        _stats.CpuUsageAvailable = core_count != 0;

        uint64_t previous_idle {0};
        uint64_t current_idle {0};
        uint64_t previous_total {0};
        uint64_t current_total {0};

        for (size_t i {0}; i < core_count; i++) {
            const platform::cpu_usage_core_snapshot& previous_core {previous_snapshot->cores[i]};
            const platform::cpu_usage_core_snapshot& current_core {current_snapshot.cores[i]};

            _stats.CpuCoreLoads.emplace_back(CalculateBusyCpuLoad(previous_core.idle_time, current_core.idle_time, previous_core.total_time, current_core.total_time));

            previous_idle += previous_core.idle_time;
            current_idle += current_core.idle_time;
            previous_total += previous_core.total_time;
            current_total += current_core.total_time;
        }

        _stats.CpuSystemLoad = CalculateBusyCpuLoad(previous_idle, current_idle, previous_total, current_total);

        if (_stats.LastCpuUsageSampleTime && current_snapshot.process_time_ns >= previous_snapshot->process_time_ns) {
            timespan sample_duration {cur_time - _stats.LastCpuUsageSampleTime};
            int64_t sample_duration_ns {sample_duration.nanoseconds()};

            if (sample_duration_ns > 0) {
                uint64_t process_delta_ns {current_snapshot.process_time_ns - previous_snapshot->process_time_ns};
                float64_t process_core_load {std::min(numeric_cast<float64_t>(process_delta_ns) * 100.0 / numeric_cast<float64_t>(sample_duration_ns), numeric_cast<float64_t>(logical_core_count) * 100.0)};

                _stats.CpuProcessCoreLoad = numeric_cast<float32_t>(process_core_load);
                _stats.CpuProcessLoad = numeric_cast<float32_t>(process_core_load / numeric_cast<float64_t>(logical_core_count));
            }
        }
    }

    _stats.LastCpuUsageSnapshot = std::move(current_snapshot);
    _stats.LastCpuUsageSampleTime = cur_time;
}

auto ServerEngine::CalculateBusyCpuLoad(uint64_t previous_idle, uint64_t current_idle, uint64_t previous_total, uint64_t current_total) noexcept -> float32_t
{
    if (current_total <= previous_total) {
        return 0.0f;
    }

    uint64_t total_delta {current_total - previous_total};
    uint64_t idle_delta {current_idle >= previous_idle ? current_idle - previous_idle : 0};
    uint64_t capped_idle_delta {std::min(idle_delta, total_delta)};
    uint64_t busy_delta {total_delta - capped_idle_delta};

    return numeric_cast<float32_t>(numeric_cast<float64_t>(busy_delta) * 100.0 / numeric_cast<float64_t>(total_delta));
}

auto ServerEngine::GetCompletedServerJobsCount() const -> uint64_t
{
    return _completedServerStatsJobs.load(std::memory_order_relaxed);
}

auto ServerEngine::GetContentUpdateCatalogGeneration() const noexcept -> uint64_t
{
    FO_TRACE_ZONE(Core);

    return _updaterBackend ? _updaterBackend->GetContentUpdateCatalogGeneration() : 0;
}

auto ServerEngine::GetContentUpdateCatalog() const -> vector<refcount_ptr<ContentUpdateArtifact>>
{
    FO_TRACE_ZONE(Core);

    return _updaterBackend ? _updaterBackend->GetContentUpdateCatalog() : vector<refcount_ptr<ContentUpdateArtifact>> {};
}

auto ServerEngine::AcquireContentUpdateArtifact(uint64_t generation, uint32_t file_id, const Sha256Digest& expected_sha256) const -> shared_ptr<ContentUpdateArtifactLease>
{
    FO_TRACE_ZONE(Core);

    return _updaterBackend ? _updaterBackend->AcquireContentUpdateArtifact(generation, file_id, expected_sha256) : shared_ptr<ContentUpdateArtifactLease> {};
}

auto ServerEngine::UpsertContentUpdateSource(uint64_t generation, uint32_t file_id, const Sha256Digest& expected_sha256, ContentUpdateSource source) -> bool
{
    FO_TRACE_ZONE(Core);

    return _updaterBackend && _updaterBackend->UpsertContentUpdateSource(generation, file_id, expected_sha256, std::move(source));
}

auto ServerEngine::RemoveContentUpdateSource(uint64_t generation, uint32_t file_id, const Sha256Digest& expected_sha256, string_view provider, string_view source_key) -> bool
{
    FO_TRACE_ZONE(Core);

    return _updaterBackend && _updaterBackend->RemoveContentUpdateSource(generation, file_id, expected_sha256, provider, source_key);
}

auto ServerEngine::ClearContentUpdateSources(uint64_t generation, string_view provider) -> bool
{
    FO_TRACE_ZONE(Core);

    return _updaterBackend && _updaterBackend->ClearContentUpdateSources(generation, provider);
}

auto ServerEngine::GetContentUpdateSource(uint64_t generation, uint32_t file_id, string_view provider, string_view source_key) -> refcount_nptr<ContentUpdateSourceState>
{
    FO_TRACE_ZONE(Core);

    if (!_updaterBackend) {
        return nullptr;
    }

    return _updaterBackend->GetContentUpdateSource(generation, file_id, provider, source_key, GameTime.GetSynchronizedTime().milliseconds(), UpdaterBackend::GetFeedbackWindowMilliseconds(*Settings));
}

auto ServerEngine::IsConnectionAdmissionOpen() const -> bool
{
    scoped_lock locker {_connectionAdmissionLocker};

    return _connectionAdmissionOpen && _started && !IsShutdownInProgress();
}

// Zero until the pool is created in InitGameLogicJob, so an aborted startup reports no workers rather than faulting
auto ServerEngine::GetWorkerThreadCount() const -> int32_t
{
    return _workerPool ? _workerPool->GetThreadCount() : 0;
}

void ServerEngine::Shutdown()
{
    FO_TRACE_ZONE(Engine);

    FO_VERIFY_AND_THROW(!GetCurrentSyncContext(), "Server shutdown must be requested outside a server execution context");

    scoped_lock quiescence_locker {_quiescenceLocker};

    logging::write("Stop server");

    _shutdownInProgress.store(true, std::memory_order_release);
    _rpcWatchdog.clear();

    // Shutdown runs on a caller thread with no SyncContext, so one is stood up here to satisfy the invariant
    // that any entity touch happens under a primary context
    ScopedSyncContext shutdown_ctx {};

    logging::write("Shutdown stage: willFinishDispatcher");
    _willFinishDispatcher();
    logging::write("Shutdown stage: starter.Clear");
    _starter.clear();

    // The first recorded reason stays, so the sessions get theirs before the listeners close the connections
    vector<refcount_ptr<Player>> sessions {EntityMngr.GetPlayers()};

    {
        scoped_lock locker {_notLoggedInPlayersLocker};

        sessions.insert(sessions.end(), _notLoggedInPlayers.begin(), _notLoggedInPlayers.end());
    }

    logging::write("Shutdown stage: tell the sessions (count={})", sessions.size());

    for (ptr<Player> session : sessions) {
        safe_call([&] { session->HoldConnection()->HardDisconnect(DisconnectReason::ServerShutdown); });
    }

    sessions.clear();

    // Network IO joins before the worker pool is torn down, because its callbacks reach the pool and would
    // otherwise dereference freed storage
    logging::write("Shutdown stage: connection servers (count={})", _connectionServers.size());

    for (auto& conn_server : _connectionServers) {
        // A listener that fails to close must not keep the world from being saved
        safe_call([&] { conn_server->Shutdown(); });
    }

    // The agent host is network IO as well, and its wakeups reach the pool
#if FO_HAVE_AGENT_SERVER
    logging::write("Shutdown stage: agent host");
    StopAgentHost();
#endif

    // Pending time events are cancelled before the drain, because a periodic event keeps re-scheduling itself
    // and would never let the pool go idle
    logging::write("Shutdown stage: TimeEventMngr.ClearTimeEvents (entityCount={})", EntityMngr.GetEntitiesCount());
    TimeEventMngr.ClearTimeEvents();

    // The pool's presence marks that startup reached a running state, so a Shutdown after a failed start must
    // skip the drain and the database flushes below rather than assume either exists
    bool reached_running_state {_workerPool.has_value()};

    if (reached_running_state) {
        // The dispatcher is cut off before the drain, or an in-flight script starting a repeating time event
        // would enqueue a job Clear never cancel-marked and WaitIdle would never return
        logging::write("Shutdown stage: TimeEventMngr.PauseDispatcherHooks");
        TimeEventMngr.PauseDispatcherHooks();

        // The main worker is torn down last, because only it drives the sync handshake that releases a parked
        // pool job; stopping it first would strand that job and hang WaitIdle
        logging::write("Shutdown stage: workerPool.Clear");
        _workerPool->Clear();

        // A job parked in EntityLock::Acquire still counts as active, so past the grace window every waiter is
        // aborted and the resulting throw is what unwinds the job
        logging::write("Shutdown stage: workerPool.WaitIdle (graceMs={})", Settings->Server.ShutdownGraceMs);

        if (!_workerPool->WaitIdle(std::chrono::milliseconds {Settings->Server.ShutdownGraceMs})) {
            logging::write("Shutdown stage: drain exceeded grace, AbortPendingWaiters on entity locks");

            vector<refcount_ptr<ServerEntity>> entities {EntityMngr.GetEntities()};

            // The Game lock belongs to no registered entity, so only engine-held custom entities would reach it
            _ownedLock.AbortPendingWaiters();
            size_t aborted_locks {1};

            for (const auto& entity : entities) {
                if (auto lock {entity->GetEntityLock()}) {
                    lock->AbortPendingWaiters();
                    aborted_locks++;
                }
            }

            logging::write("Shutdown stage: AbortPendingWaiters complete (locks={})", aborted_locks);

            logging::write("Shutdown stage: workerPool.WaitIdle (post-abort)");
            _workerPool->WaitIdle();
        }
    }

    logging::write("Shutdown stage: mainWorker.clear");
    _mainWorker.clear();

    // Script handlers of the stages below still move critters and cancel jobs, so the pool only stops here
    if (_workerPool) {
        logging::write("Shutdown stage: workerPool.Stop");
        _workerPool->Stop();
        _workerPool->Clear();
    }

    // Cleared only once both workers are gone, because the notify paths read these functions lock-free; they
    // are already inert, so this just releases the captured state
    logging::write("Shutdown stage: TimeEventMngr.ClearDispatcherHooks");
    TimeEventMngr.ClearDispatcherHooks();

    vector<refcount_ptr<Player>> not_logged_in_players {};

    {
        scoped_lock locker {_notLoggedInPlayersLocker};

        not_logged_in_players = _notLoggedInPlayers;
    }

#if FO_MANAGED_SCRIPTING
    // Finish any in-flight entity release before taking the world cover. OnFinish can still acquire wrappers
    if (auto backend {GetBackend<ManagedScriptBackend>(ScriptSystemBackend::MANAGED_BACKEND_INDEX)}) {
        backend->StopEntityFinalizerReleases();
    }
#endif

    // Teardown is single-threaded from here, so the whole world is taken into the shutdown context and every
    // remaining stage runs covered
    logging::write("Shutdown stage: lock whole world (count={})", EntityMngr.GetEntitiesCount());
    SyncWholeWorld(shutdown_ctx.GetContext(), not_logged_in_players);

    logging::write("Shutdown stage: healthWriter.Clear");
    _healthWriter.clear();

    if (_fastUpdateServer) {
        logging::write("Shutdown stage: fastUpdateServer.Stop");
        _fastUpdateServer->Stop();
        _fastUpdateServer.reset();
    }

    logging::write("Shutdown stage: OnFinish.Fire");
    OnFinish.Fire();

    // Script tool handlers hold script functions, so the host goes before the script teardown
#if FO_HAVE_AGENT_SERVER
    _agentHost.reset();
#endif

    logging::write("Shutdown stage: UnsubscribeAllEvents");
    UnsubscribeAllEvents();

    logging::write("Shutdown stage: per-entity unsubscribe (count={})", EntityMngr.GetEntitiesCount());
    vector<refcount_ptr<ServerEntity>> entities {EntityMngr.GetEntities()};

    for (size_t i {0}; i < entities.size(); i++) {
        auto entity {entities[i].as_ptr()};

        entity->UnsubscribeAllEvents();
    }

    logging::write("Shutdown stage: TimeEventMngr.ClearTimeEvents (late, events that the drained jobs and OnFinish left)");
    TimeEventMngr.ClearTimeEvents();

    logging::write("Shutdown stage: disconnect logged-in players (count={})", EntityMngr.GetPlayersCount());

    for (ptr<Player> player : EntityMngr.GetPlayers()) {
        player->GetConnection()->HardDisconnect(DisconnectReason::ServerShutdown);
    }

    logging::write("Shutdown stage: disconnect not-logged-in players (count={})", not_logged_in_players.size());

    for (auto& player : not_logged_in_players) {
        if (!player->IsDestroyed()) {
            player->GetConnection()->HardDisconnect(DisconnectReason::ServerShutdown);
        }
    }

    logging::write("Shutdown stage: DestroyAllEntities (count={})", EntityMngr.GetEntitiesCount());
    EntityMngr.DestroyAllEntities(not_logged_in_players);

    {
        scoped_lock locker {_notLoggedInPlayersLocker};

        _notLoggedInPlayers.clear();
    }

    logging::write("Shutdown stage: ShutdownBackends");
    ShutdownBackends();

    if (_workerPool) {
        logging::write("Shutdown stage: workerPool.reset");
        scoped_lock sync_locker {_syncLocker};

        _workerPool.reset();
    }

    // These flushes need a connected database and synchronized time, which exist only after startup reached
    // the running state; a failed start has nothing to persist anyway
    if (reached_running_state) {
        logging::write("Shutdown stage: FlushExactEntityId");
        EntityMngr.FlushExactEntityId();
        logging::write("Shutdown stage: FlushExactSyncTime");
        FlushExactSyncTime();

        logging::write("Shutdown stage: DbStorage.WaitCommitChanges");
        DbStorage.WaitCommitChanges();
    }

    // Done
    logging::write("Server stopped!");
    {
        scoped_lock locker {_snapshotEligibilityLocker};
        _snapshotEligibilityChecks.clear();
    }
    _started = false;
    _didFinishDispatcher();

    FO_VERIFY_AND_THROW(GetRefCount() == 1, "Server engine still has external references after shutdown", GetRefCount());
    _shutdownCompleted = true;
}

auto ServerEngine::Lock(optional<timespan> max_wait_time) -> bool
{
    FO_TRACE_ZONE(Threading);

    while (!_started) {
        std::this_thread::yield();
    }

    // Hoisted above any counter mutation so a re-entrant Lock throws with the counter still balanced instead
    // of deadlocking the main worker on a SyncPoint
    FO_VERIFY_AND_THROW(!ThreadSyncScope::IsOpen(), "External lock sync ctx is already set");

    if (std::this_thread::get_id() != _mainWorker.get_thread_id()) {
        unique_lock locker {_syncLocker};

        _syncRequest++;

        while (!_syncPointReady) {
            if (max_wait_time.has_value()) {
                // The time may run out while the main worker stops the pool under the mutex, and then it already waits for the unlock
                if (_syncWaitSignal.wait_for(locker, max_wait_time.value().value()) == std::cv_status::timeout && !_syncPointReady) {
                    _syncRequest--;
                    return false;
                }
            }
            else {
                _syncWaitSignal.wait(locker);
            }
        }
    }

    // The external lock owns only the engine sync point and pre-locks no entity, so the holder still needs an
    // active context for its own Sync/Ensure calls
    ThreadSyncScope::Open();
    ExternalLockOwner = this;

    return true;
}

FO_LTA_TRUSTED(WorldLockIsComplete, "3b21a7f7") void ServerEngine::SyncWholeWorld(SyncContext& ctx, span<const refcount_ptr<Player>> additional_players)
{
    FO_TRACE_ZONE(Threading);

    vector<refcount_ptr<ServerEntity>> entities {EntityMngr.GetEntities()};

    vector<ptr<ServerEntity>> sync_entities {};
    sync_entities.reserve(entities.size() + additional_players.size());

    for (auto& entity : entities) {
        sync_entities.emplace_back(entity);
    }

    for (const auto& player : additional_players) {
        sync_entities.emplace_back(player.get_no_const());
    }

    // Entities cannot be locked under the Game lock, which an earlier call for the same context has taken
    ctx.Release();
    ctx.SyncEntities(sync_entities);
    ctx.LockSingleton(GetEntityLock());
}

void ServerEngine::Unlock()
{
    FO_VERIFY_AND_THROW(ThreadSyncScope::IsOpen(), "Missing required external lock sync context");
    FO_VERIFY_AND_THROW(ExternalLockOwner == this, "External lock belongs to another server");
    ThreadSyncScope::Close();
    ExternalLockOwner = nullptr;

    if (std::this_thread::get_id() != _mainWorker.get_thread_id()) {
        unique_lock locker {_syncLocker};

        FO_VERIFY_AND_THROW(_syncRequest > 0, "Sync request must be positive");

        _syncRequest--;

        locker.unlock();
        _syncRunSignal.notify_one();
    }
}

auto ServerEngine::RunInQuiescence(optional<timespan> max_wait_time, const QuiescenceCallback& callback) -> bool
{
    FO_TRACE_ZONE(Engine);

    if (!callback) {
        throw ServerQuiescenceException("Server quiescence requires a callback");
    }
    if (GetCurrentSyncContext()) {
        throw ServerQuiescenceException("Server quiescence must be requested outside a server execution context");
    }

    scoped_lock quiescence_locker {_quiescenceLocker};

    if (!_started || IsShutdownInProgress()) {
        throw ServerQuiescenceException("Server quiescence requires a running server");
    }

    bool admission_was_open {};
    {
        scoped_lock admission_locker {_connectionAdmissionLocker};

        admission_was_open = _connectionAdmissionOpen;
        _connectionAdmissionOpen = false;
    }

    auto restore_admission {scope_exit([this, admission_was_open]() noexcept {
        safe_call([this, admission_was_open] {
            scoped_lock admission_locker {_connectionAdmissionLocker};

            _connectionAdmissionOpen = admission_was_open;
        });
    })};

    if (!Lock(max_wait_time)) {
        return false;
    }

    auto unlock {scope_exit([this]() noexcept { safe_call([this] { Unlock(); }); })};

    bool owns_time_pause {!GameTime.IsPaused()};

    if (owns_time_pause) {
        GameTime.Pause();
    }

    auto resume_time {scope_exit([this, owns_time_pause]() noexcept {
        if (owns_time_pause) {
            safe_call([this] { GameTime.Resume(); });
        }
    })};

    _workerPool->FreezeSchedulingTime();
    auto resume_scheduling_time {scope_exit([this]() noexcept { safe_call([this] { _workerPool->ResumeSchedulingTime(); }); })};

    vector<refcount_ptr<Player>> not_logged_in_players {};
    {
        scoped_lock locker {_notLoggedInPlayersLocker};

        not_logged_in_players = _notLoggedInPlayers;
    }

    SyncWholeWorld(*RequireCurrentSyncContext(), not_logged_in_players);

    ServerQuiescenceState state {};
    state.SynchronizedTime = GameTime.GetSynchronizedTime();
    state.RandomState = CaptureRandomState();

    ExternalLockQuiescenceCallback = true;
    auto clear_callback {scope_exit([]() noexcept { ExternalLockQuiescenceCallback = false; })};
    callback(state);
    return true;
}

auto ServerEngine::CollectSnapshotBlockers() -> vector<ServerSnapshotBlocker>
{
    FO_TRACE_ZONE(Engine);

    FO_VERIFY_AND_THROW(GameTime.IsPaused(), "Snapshot eligibility requires a paused game timer");
    FO_VERIFY_AND_THROW(_workerPool, "Snapshot eligibility requires an initialized worker pool");

    vector<ServerSnapshotBlocker> blockers {};

#if FO_ANGELSCRIPT_SCRIPTING
    if (auto backend {GetBackend<AngelScriptBackend>(ScriptSystemBackend::ANGELSCRIPT_BACKEND_INDEX)}; backend) {
        if (auto context_mngr {backend->GetContextMngr()}; context_mngr) {
            auto diagnostics {context_mngr->GetDiagnostics()};

            if (diagnostics.SuspendedContexts != 0) {
                blockers.emplace_back(ServerSnapshotBlocker {.Kind = ServerSnapshotBlockerKind::SuspendedScriptContexts, .Count = diagnostics.SuspendedContexts});
            }
            if (diagnostics.ActiveContexts != 0) {
                blockers.emplace_back(ServerSnapshotBlocker {.Kind = ServerSnapshotBlockerKind::ActiveScriptContexts, .Count = diagnostics.ActiveContexts});
            }
            if (diagnostics.OtherBusyContexts != 0) {
                blockers.emplace_back(ServerSnapshotBlocker {.Kind = ServerSnapshotBlockerKind::RetainedScriptContexts, .Count = diagnostics.OtherBusyContexts});
            }
        }
    }
#endif

    auto worker_diagnostics {_workerPool->GetDiagnostics()};

    if (worker_diagnostics.AnonymousScheduledJobs != 0) {
        blockers.emplace_back(ServerSnapshotBlocker {.Kind = ServerSnapshotBlockerKind::DelayedCallbacks, .Count = worker_diagnostics.AnonymousScheduledJobs});
    }

    // Delegate-bound time events cannot cross a process boundary
    TimeEventManager::TimeEventCapture time_event_capture {TimeEventMngr.CaptureSerializableTimeEvents()};

    if (time_event_capture.DelegateBoundCount != 0) {
        blockers.emplace_back(ServerSnapshotBlocker {.Kind = ServerSnapshotBlockerKind::DelegateBoundTimeEvents, .Count = time_event_capture.DelegateBoundCount});
    }

    size_t unsupported_events {time_event_capture.UnresolvedFunctionCount + time_event_capture.ExecutingCount};

    for (const auto& event : time_event_capture.Events) {
        if (event.EntityId) {
            auto owner {EntityMngr.GetEntity(event.EntityId)};
            if (!owner || !CanRestoreSnapshotEntity(owner)) {
                unsupported_events++;
            }
        }
    }

    if (unsupported_events != 0) {
        blockers.emplace_back(ServerSnapshotBlocker {.Kind = ServerSnapshotBlockerKind::TimeEvents, .Count = unsupported_events});
    }

    size_t unsupported_movements {0};

    for (const auto& critter : EntityMngr.GetCritters()) {
        if (!critter->IsDestroyed() && critter->IsMoving() && (!CanRestoreSnapshotEntity(critter) || !critter->GetMapId() || critter->GetIsAttached())) {
            unsupported_movements++;
        }
    }

    if (unsupported_movements != 0) {
        blockers.emplace_back(ServerSnapshotBlocker {.Kind = ServerSnapshotBlockerKind::CritterMovements, .Count = unsupported_movements});
    }

#if FO_MANAGED_SCRIPTING
    if (auto backend {GetBackend<ManagedScriptBackend>(ScriptSystemBackend::MANAGED_BACKEND_INDEX)}; backend) {
        uint64_t pending {backend->GetSnapshotWorkCount()};
        if (pending != 0) {
            blockers.emplace_back(ServerSnapshotBlocker {.Kind = ServerSnapshotBlockerKind::ManagedScriptWork, .Count = numeric_cast<size_t>(pending)});
        }
    }
#endif

    vector<SnapshotEligibilityCheck> embedding_checks {};
    {
        scoped_lock locker {_snapshotEligibilityLocker};

        embedding_checks = _snapshotEligibilityChecks;
    }

    for (const auto& check : embedding_checks) {
        vector<ServerSnapshotEligibilityIssue> issues {check(this)};

        for (ServerSnapshotEligibilityIssue& issue : issues) {
            if (issue.Identifier.empty() || issue.Identifier.size() > 128 || issue.Identifier.find('\0') != string::npos) {
                throw ServerSnapshotException("Invalid embedding snapshot blocker identifier", issue.Identifier.size());
            }
            if (issue.Count == 0) {
                throw ServerSnapshotException("Invalid embedding snapshot blocker count", issue.Identifier);
            }

            auto existing {std::ranges::find_if(blockers, [&issue](const ServerSnapshotBlocker& blocker) { return blocker.Kind == ServerSnapshotBlockerKind::EmbeddingState && blocker.Identifier == issue.Identifier; })};

            if (existing == blockers.end()) {
                blockers.emplace_back(ServerSnapshotBlocker {.Kind = ServerSnapshotBlockerKind::EmbeddingState, .Count = issue.Count, .Identifier = std::move(issue.Identifier)});
            }
            else {
                if (issue.Count > std::numeric_limits<size_t>::max() - existing->Count) {
                    throw ServerSnapshotException("Embedding snapshot blocker count overflow", issue.Identifier);
                }

                existing->Count += issue.Count;
            }
        }
    }

    return blockers;
}

void ServerEngine::RegisterSnapshotEligibilityCheck(SnapshotEligibilityCheck check)
{
    if (!check) {
        throw ServerSnapshotException("Snapshot eligibility check is empty");
    }

    scoped_lock locker {_snapshotEligibilityLocker};

    if (_shutdownInProgress.load(std::memory_order_acquire)) {
        throw ServerSnapshotException("Snapshot eligibility check cannot be registered during shutdown");
    }

    _snapshotEligibilityChecks.emplace_back(std::move(check));
}

auto ServerSessionStateName(ServerSessionState state) noexcept -> string_view
{
    switch (state) {
    case ServerSessionState::Starting:
        return "Starting";
    case ServerSessionState::Running:
        return "Running";
    case ServerSessionState::Paused:
        return "Paused";
    case ServerSessionState::Stopping:
        return "Stopping";
    case ServerSessionState::Stopped:
        return "Stopped";
    case ServerSessionState::Failed:
        return "Failed";
    }

    return "Unknown";
}

auto ServerEngine::GetSessionState() const noexcept -> ServerSessionState
{
    // A failed startup remains failed during teardown
    if (_startingError) {
        return ServerSessionState::Failed;
    }

    if (_shutdownInProgress) {
        return _shutdownCompleted ? ServerSessionState::Stopped : ServerSessionState::Stopping;
    }

    if (!_started) {
        return ServerSessionState::Starting;
    }

    return _simulationPaused ? ServerSessionState::Paused : ServerSessionState::Running;
}

auto ServerEngine::CaptureCritterMovements() -> vector<SerializableCritterMovement>
{
    vector<SerializableCritterMovement> movements {};

    for (const auto& critter : EntityMngr.GetCritters()) {
        if (critter->IsDestroyed() || !critter->IsMoving()) {
            continue;
        }

        nptr<const MovingContext> moving {critter->GetMoving()};

        if (!moving) {
            continue;
        }

        movements.emplace_back(SerializableCritterMovement {
            .CritterId = critter->GetId(),
            .MapId = critter->GetMapId(),
            .MapSize = moving->GetMapSize(),
            .Speed = moving->GetSpeed(),
            .Steps = vector<mdir>(moving->GetSteps().begin(), moving->GetSteps().end()),
            .ControlSteps = vector<uint16_t>(moving->GetControlSteps().begin(), moving->GetControlSteps().end()),
            .StartHex = moving->GetStartHex(),
            .StartHexOffset = moving->GetStartHexOffset(),
            .EndHexOffset = moving->GetEndHexOffset(),
            .ElapsedTimeMs = moving->GetElapsedTime().to_ms<float32_t>(),
            .WholeTimeMs = moving->GetWholeTime().to_ms<float32_t>(),
            .LeaseTimeMs = moving->GetLeaseTime().to_ms<float32_t>(),
        });
    }

    return movements;
}

void ServerEngine::RestoreSnapshotCritterMovements()
{
    if (!_restoreSnapshot || _restoreSnapshot->State.CritterMovements.empty()) {
        return;
    }

    logging::write("Restore {} critter movements", _restoreSnapshot->State.CritterMovements.size());

    nanotime now {GameTime.GetFrameTime()};

    for (const auto& record : _restoreSnapshot->State.CritterMovements) {
        refcount_nptr<Critter> critter {EntityMngr.GetCritter(record.CritterId)};

        if (!critter || critter->IsDestroying() || critter->GetMapId() != record.MapId || critter->GetIsAttached()) {
            throw ServerInitException("Snapshot movement owner is absent or changed map", record.CritterId, record.MapId);
        }
        auto map {EntityMngr.GetMap(record.MapId)};
        if (!map || map->IsDestroying() || map->GetSize() != record.MapSize) {
            throw ServerInitException("Snapshot movement map is absent or changed size", record.MapId);
        }

        // Rebase elapsed progress on this process's monotonic clock
        refcount_ptr<MovingContext> moving {safe_alloc::make_refcounted<MovingContext>( //
            record.MapSize, record.Speed, record.Steps, record.ControlSteps, now, timespan {std::chrono::nanoseconds {iround<int64_t>(numeric_cast<float64_t>(record.ElapsedTimeMs) * 1000000.0)}}, //
            record.StartHex, record.StartHexOffset, record.EndHexOffset)};

        moving->SetWholeTime(timespan {std::chrono::nanoseconds {iround<int64_t>(numeric_cast<float64_t>(record.WholeTimeMs) * 1000000.0)}});
        moving->SetLeaseTime(timespan {std::chrono::nanoseconds {iround<int64_t>(numeric_cast<float64_t>(record.LeaseTimeMs) * 1000000.0)}}, now);
        // The steps made before the snapshot are not made again. A critter off its route ends the plan at the first run
        (void)moving->SetEnteredHex(critter->GetHex());
        critter->SetMoving(std::move(moving));

        // Restoring a plan does not fire OnCritterStartMoving again, but it must restore its driver
        auto key {MakeCritterMovementJobKey(critter->GetId())};
        _workerPool->Submit(key, [this, owner = critter.take_not_null()]() mutable FO_DEFERRED { return CritterMovingJob(owner); });
    }
}

void ServerEngine::RestoreSnapshotTimeEvents(bool entity_owners)
{
    if (!_restoreSnapshot || _restoreSnapshot->State.TimeEvents.empty()) {
        return;
    }

    // A zero id identifies the global engine entity
    auto owned_as_requested {[entity_owners](const TimeEventManager::SerializableTimeEvent& record) { return static_cast<bool>(record.EntityId) == entity_owners; }};
    size_t restore_count {numeric_cast<size_t>(std::ranges::count_if(_restoreSnapshot->State.TimeEvents, owned_as_requested))};

    if (restore_count == 0) {
        return;
    }

    logging::write("Restore {} {} time events", restore_count, entity_owners ? "entity" : "global");

    SyncWholeWorld(*RequireCurrentSyncContext());

    for (const auto& record : _restoreSnapshot->State.TimeEvents) {
        if (!owned_as_requested(record)) {
            continue;
        }

        ptr<Entity> owner {this};

        if (record.EntityId) {
            refcount_nptr<ServerEntity> entity {EntityMngr.GetEntity(record.EntityId)};

            if (!entity || entity->IsDestroyed()) {
                throw ServerInitException("Snapshot time event owner is absent", record.EntityTypeName, record.EntityId);
            }
            if (entity->GetTypeName().as_str() != record.EntityTypeName) {
                throw ServerInitException("Snapshot time event entity changed type", record.EntityTypeName, entity->GetTypeName(), record.EntityId);
            }

            owner = entity.get();
        }

        if (!record.EntityId && owner->GetTypeName().as_str() != record.EntityTypeName) {
            throw ServerInitException("Snapshot global time event owner changed type", record.EntityTypeName);
        }

        // Re-hash and validate the exact signature against this engine instance
        TimeEventMngr.RestartTimeEvent(owner, Hashes.to_hashed_string(record.FuncName), record.FuncAlternative, record.EventId, record.FireDelay, record.RepeatDuration, record.Data);
    }
}

void ServerEngine::PauseSimulation()
{
    FO_VERIFY_AND_THROW(!GetCurrentSyncContext(), "Simulation control must be requested outside a server execution context");

    scoped_lock quiescence_locker {_quiescenceLocker};

    FO_VERIFY_AND_THROW(_started, "Simulation can only be paused on a started server");
    FO_VERIFY_AND_THROW(!_manualSimulationPause, "Simulation is already manually paused");
    FO_VERIFY_AND_THROW(!_shutdownInProgress, "Simulation cannot be paused during shutdown");

    if (!_simulationPaused) {
        SuspendSimulationWork();
    }

    _manualSimulationPause = true;
}

void ServerEngine::ResumeSimulation()
{
    FO_VERIFY_AND_THROW(!GetCurrentSyncContext(), "Simulation control must be requested outside a server execution context");

    scoped_lock quiescence_locker {_quiescenceLocker};

    FO_VERIFY_AND_THROW(_started && !_shutdownInProgress, "Simulation resume requires a running server");
    FO_VERIFY_AND_THROW(_manualSimulationPause, "Simulation is not manually paused");
    FO_VERIFY_AND_THROW(_simulationHolds.empty(), "Simulation cannot resume while a hold remains");

    if (!_startupSimulationPause) {
        RestoreSimulationWork();
    }

    _manualSimulationPause = false;
}

auto ServerEngine::HoldSimulation(string_view reason) -> bool
{
    bool startup_context {!_started && std::this_thread::get_id() == _starter.get_thread_id()};
    bool drained_context {ExternalLockOwner == this && !ExternalLockQuiescenceCallback && std::this_thread::get_id() != _mainWorker.get_thread_id()};
    FO_VERIFY_AND_THROW(startup_context || !GetCurrentSyncContext() || drained_context, "Simulation control requires an outside, startup or drained external-lock context");

    auto hold_simulation {[&]() FO_TSA_REQUIRES(_quiescenceLocker) {
        FO_VERIFY_AND_THROW(_started || startup_context, "Simulation hold during startup requires the starter thread");
        FO_VERIFY_AND_THROW(!reason.empty(), "Simulation hold requires a reason");
        FO_VERIFY_AND_THROW(_workerPool && !_shutdownInProgress, "Simulation hold requires an initialized server");

        auto [hold, inserted] {_simulationHolds.emplace(reason)};

        if (!inserted) {
            return false;
        }

        auto remove_on_error {scope_fail([this, hold]() FO_TSA_REQUIRES(_quiescenceLocker) noexcept { _simulationHolds.erase(hold); })};

        if (!_simulationPaused) {
            SuspendSimulationWork();
        }

        remove_on_error.release();
        return true;
    }};

    if (startup_context) {
        AssertStarterSimulationControl();
        return hold_simulation();
    }

    // A drained external lock must not wait for a controller that is waiting for that lock
    ServerQuiescenceGuard guard {_quiescenceLocker, drained_context};
    return hold_simulation();
}

auto ServerEngine::ReleaseSimulationHold(string_view reason) -> bool
{
    bool startup_context {!_started && std::this_thread::get_id() == _starter.get_thread_id()};
    bool drained_context {ExternalLockOwner == this && !ExternalLockQuiescenceCallback && std::this_thread::get_id() != _mainWorker.get_thread_id()};
    FO_VERIFY_AND_THROW(startup_context || !GetCurrentSyncContext() || drained_context, "Simulation control requires an outside, startup or drained external-lock context");

    auto release_hold {[&]() FO_TSA_REQUIRES(_quiescenceLocker) {
        FO_VERIFY_AND_THROW(_started || startup_context, "Simulation hold release during startup requires the starter thread");
        FO_VERIFY_AND_THROW(_workerPool && !_shutdownInProgress, "Simulation hold release requires an initialized server");

        auto hold {_simulationHolds.find(string {reason})};

        if (hold == _simulationHolds.end()) {
            return false;
        }

        if (_simulationHolds.size() == 1 && !_manualSimulationPause && !_startupSimulationPause) {
            RestoreSimulationWork();
        }

        _simulationHolds.erase(hold);
        return true;
    }};

    if (startup_context) {
        AssertStarterSimulationControl();
        return release_hold();
    }

    ServerQuiescenceGuard guard {_quiescenceLocker, drained_context};
    return release_hold();
}

void ServerEngine::AssertStarterSimulationControl() const
{
    FO_VERIFY_AND_THROW(!_started && std::this_thread::get_id() == _starter.get_thread_id(), "Simulation control without its lock belongs to the starter thread");
}

void ServerEngine::SuspendSimulationWork()
{
    bool locked {false};
    auto unlock {scope_exit([this, &locked]() noexcept {
        if (locked) {
            safe_call([this] { Unlock(); });
        }
    })};

    if (_started && ExternalLockOwner != this) {
        locked = Lock(std::nullopt);
        FO_VERIFY_AND_THROW(locked, "Failed to drain simulation before pausing");
    }

    GameTime.Pause();
    auto resume_on_error {scope_fail([this]() noexcept { safe_call([this] { GameTime.Resume(); }); })};

    // Player and connection jobs remain responsive
    const WorkerJobType held_types[] {WorkerJobType::CritterMovement, WorkerJobType::TimeEvent};
    _workerPool->HoldJobTypes(held_types);

    _simulationPaused = true;
    resume_on_error.release();
}

void ServerEngine::RestoreSimulationWork()
{
    // Restore job delays before resuming their scheduling clock
    _workerPool->ReleaseHeldJobTypes();
    GameTime.Resume();

    _simulationPaused = false;
}

auto ServerEngine::CreateSnapshot(optional<timespan> max_wait_time) -> ServerSnapshotCaptureResult
{
    FO_TRACE_ZONE(Engine);

    ServerSnapshotCaptureResult result {};
    result.ReachedQuiescence = RunInQuiescence(max_wait_time, [&](const ServerQuiescenceState& quiescence_state) {
        result.Blockers = CollectSnapshotBlockers();

        if (!result.Blockers.empty()) {
            return;
        }

        EntityMngr.FlushExactEntityId();
        FlushExactSyncTime();

        ServerSnapshotState state {};
        state.CompatibilityVersion = Settings->Network.CompatibilityVersion;
        state.MetadataVersion = string {GetMetadataVersion()};
        state.SynchronizedTime = quiescence_state.SynchronizedTime;
        state.LastEntityId = GetLastEntityId();
        state.RandomState = quiescence_state.RandomState;
        auto time_events {TimeEventMngr.CaptureSerializableTimeEvents()};
        state.LastTimeEventId = time_events.LastEventId;
        state.TimeEvents = std::move(time_events.Events);
        state.CritterMovements = CaptureCritterMovements();

        result.Payload = DbStorage.CreateSnapshot();

        if (result.Payload.empty()) {
            throw ServerSnapshotException("Snapshot database payload is empty");
        }

        ValidateServerSnapshotState(state);
        result.State = std::move(state);
    });

    return result;
}

void ServerEngine::SyncPoint()
{
    FO_TRACE_ZONE(Engine);

    unique_lock locker {_syncLocker};

    if (_syncRequest > 0) {
        // Parking the main worker alone would still leave pool jobs mutating entities, so the pool is paused and
        // drained to make Lock a true stop-the-world; late shutdown may already have reset it
        if (_workerPool) {
            _workerPool->Pause();
        }

        _syncPointReady = true;

        locker.unlock();
        _syncWaitSignal.notify_all();
        locker.lock();

        while (_syncRequest > 0) {
            _syncRunSignal.wait(locker);
        }

        _syncPointReady = false;

        if (_workerPool) {
            _workerPool->Resume();
        }
    }
}

void ServerEngine::DrawGui()
{
    FO_TRACE_ZONE(Gui);

    if (!_started) {
        if (!_startingError) {
            ImGui::TextUnformatted("Server is starting...");
        }
        else {
            ImGui::TextUnformatted("Server starting error, see log");
        }

        return;
    }

    if (Settings->ServerWindow.LockTimeoutMs != 0) {
        timespan max_wait_time {timespan {std::chrono::milliseconds {Settings->ServerWindow.LockTimeoutMs}}};

        if (!Lock(max_wait_time)) {
            ImGui::TextUnformatted(strex("Server hanged (no response more than {})", max_wait_time).c_str());
            logging::write(logging::type::warning, "Server hanged (no response more than {})", max_wait_time);
            return;
        }
    }
    else {
        Lock(std::nullopt);
    }

    auto unlocker {scope_exit([this]() noexcept { safe_call([this] { Unlock(); }); })};

    vector<refcount_ptr<Player>> not_logged_in_players {};

    {
        scoped_lock locker {_notLoggedInPlayersLocker};

        not_logged_in_players = _notLoggedInPlayers;
    }

    // The locks of the world are taken and given back here, whatever the thread itself holds
    ScopedSyncContext world_ctx {};
    SyncWholeWorld(world_ctx.GetContext(), not_logged_in_players);

    constexpr ImGuiTableFlags table_flags {ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_SizingStretchProp};

    auto info_row {[](string_view key, string_view value) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGuiTextUnformatted(key);
        ImGui::TableSetColumnIndex(1);
        ImGuiTextUnformatted(value);
    }};

    auto begin_info_table {[](string_view id) -> bool {
        if (ImGui::BeginTable(id.data(), 2, table_flags)) {
            ImGui::TableSetupColumn("Property", ImGuiTableColumnFlags_WidthFixed, 220.0f);
            ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
            return true;
        }

        return false;
    }};

    auto draw_properties_table {[&info_row, &begin_info_table](ptr<const Entity> entity) {
        if (begin_info_table("##PropsTable")) {
            auto props {entity->GetProperties()};
            auto registrar {props->GetRegistrar()};
            size_t props_count {registrar->GetPropertiesCount()};

            for (size_t i {1}; i < props_count; ++i) {
                auto prop {registrar->GetPropertyByIndexUnsafe(i)};

                if (prop->IsDisabled()) {
                    continue;
                }
                if (prop->IsClientOnly()) {
                    continue;
                }
                if (prop->IsComponentItself()) {
                    continue;
                }
                if (prop->IsVirtual()) {
                    continue;
                }

                string value_str {};

                try {
                    value_str = props->SavePropertyToText(prop);
                }
                catch (const std::exception& ex) {
                    value_str = strex("<error: {}>", ex.what()).str();
                }
                catch (...) {
                    FO_UNKNOWN_EXCEPTION();
                }

                info_row(prop->GetName(), value_str);
            }

            ImGui::EndTable();
        }
    }};

    if (ImGui::CollapsingHeader("Info", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (begin_info_table("##InfoTable")) {
            info_row("Version", strex("{}", Settings->Common.GameVersion).str());
            info_row("Compatibility version", strex("{}", Settings->Network.CompatibilityVersion).str());
            info_row("Metadata version", strex("{}", GetMetadataVersion()).str());
            info_row("System time", strex("{}", nanotime::now()).str());
            info_row("Synchronized time", strex("{}", GetSynchronizedTime()).str());
            info_row("Server uptime", strex("{}", _stats.Uptime).str());
            info_row("Connections", strex("{}", _stats.CurOnline).str());
            info_row("Players", strex("{}", EntityMngr.GetPlayersCount()).str());
            info_row("Critters", strex("{}", EntityMngr.GetCrittersCount()).str());
            info_row("Locations", strex("{}", EntityMngr.GetLocationsCount()).str());
            info_row("Maps", strex("{}", EntityMngr.GetMapsCount()).str());
            info_row("Items", strex("{}", EntityMngr.GetItemsCount()).str());
            info_row("Total entities", strex("{}", EntityMngr.GetEntitiesCount()).str());
            info_row("Jobs per second", strex("{}", _stats.JobsPerSecond).str());
            info_row("Jobs per minute", strex("{}", _stats.JobsPerMinute).str());
            info_row("Total jobs", strex("{}", _stats.JobsTotal).str());
            info_row("Rejected connections", strex("{}", _stats.RejectedConnections).str());
            info_row("Rejected by rate", strex("{}", _stats.RejectedByRate).str());
            info_row("CPU load", _stats.CpuUsageAvailable ? strex("{:.1f}% / {:.1f}%", numeric_cast<float64_t>(_stats.CpuProcessLoad), numeric_cast<float64_t>(_stats.CpuSystemLoad)).str() : string("n/a"));
            info_row("DB requests per minute", strex("{}", DbStorage.GetDbRequestsPerMinute()).str());

            ImGui::EndTable();
        }
    }

    if (ImGui::CollapsingHeader("Performance details")) {
        work_thread::diagnostics starter_diagnostics {_starter.get_diagnostics()};
        work_thread::diagnostics main_worker_diagnostics {_mainWorker.get_diagnostics()};
        work_thread::diagnostics health_writer_diagnostics {_healthWriter.get_diagnostics()};
        bool has_worker_pool {!!_workerPool};
        WorkerPool::Diagnostics worker_pool_diagnostics {has_worker_pool ? _workerPool->GetDiagnostics() : WorkerPool::Diagnostics {}};

        if (begin_info_table("##PerformanceDetailsTable")) {
            info_row("Jobs per second", strex("{}", _stats.JobsPerSecond).str());
            info_row("Jobs per minute", strex("{}", _stats.JobsPerMinute).str());
            info_row("Total jobs", strex("{}", _stats.JobsTotal).str());
            info_row("Starter completed jobs", strex("{}", starter_diagnostics.completed_jobs).str());
            info_row("Starter queued jobs", strex("{}", starter_diagnostics.queued_jobs).str());
            info_row("Starter active job", strex("{}", starter_diagnostics.job_active).str());
            info_row("Main worker completed jobs", strex("{}", main_worker_diagnostics.completed_jobs).str());
            info_row("Main worker queued jobs", strex("{}", main_worker_diagnostics.queued_jobs).str());
            info_row("Main worker active job", strex("{}", main_worker_diagnostics.job_active).str());
            info_row("Health writer completed jobs", strex("{}", health_writer_diagnostics.completed_jobs).str());
            info_row("Health writer queued jobs", strex("{}", health_writer_diagnostics.queued_jobs).str());
            info_row("Health writer active job", strex("{}", health_writer_diagnostics.job_active).str());
            info_row("Worker pool threads", has_worker_pool ? strex("{}", worker_pool_diagnostics.ThreadCount).str() : string("n/a"));
            info_row("Worker pool completed jobs", has_worker_pool ? strex("{}", worker_pool_diagnostics.CompletedJobs).str() : string("n/a"));
            info_row("Worker pool scheduled jobs", has_worker_pool ? strex("{}", worker_pool_diagnostics.ScheduledJobs).str() : string("n/a"));
            info_row("Worker pool overdue jobs", has_worker_pool ? strex("{}", worker_pool_diagnostics.OverdueJobs).str() : string("n/a"));
            info_row("Worker pool longest overdue", has_worker_pool ? strex("{}", worker_pool_diagnostics.LongestOverdue).str() : string("n/a"));
            info_row("Worker pool running jobs", has_worker_pool ? strex("{}", worker_pool_diagnostics.RunningJobs).str() : string("n/a"));
            info_row("Worker pool pending reruns", has_worker_pool ? strex("{}", worker_pool_diagnostics.PendingReruns).str() : string("n/a"));
            info_row("Worker pool queued keys", has_worker_pool ? strex("{}", worker_pool_diagnostics.QueuedKeys).str() : string("n/a"));
            info_row("Worker pool active workers", has_worker_pool ? strex("{}", worker_pool_diagnostics.ActiveWorkers).str() : string("n/a"));
            info_row("Worker pool paused", has_worker_pool ? strex("{}", worker_pool_diagnostics.Paused).str() : string("n/a"));
            info_row("Worker pool scheduling time frozen", has_worker_pool ? strex("{}", worker_pool_diagnostics.SchedulingTimeFrozen).str() : string("n/a"));
            info_row("CPU system load", _stats.CpuUsageAvailable ? strex("{:.1f}%", numeric_cast<float64_t>(_stats.CpuSystemLoad)).str() : string("n/a"));
            info_row("CPU process load", _stats.CpuUsageAvailable ? strex("{:.1f}%", numeric_cast<float64_t>(_stats.CpuProcessLoad)).str() : string("n/a"));
            info_row("CPU process core load", _stats.CpuUsageAvailable ? strex("{:.1f}%", numeric_cast<float64_t>(_stats.CpuProcessCoreLoad)).str() : string("n/a"));
            info_row("CPU core count", strex("{}", _stats.CpuCoreLoads.size()).str());

            ImGui::EndTable();
        }

        if (!_stats.CpuCoreLoads.empty() && ImGui::TreeNode("CPU cores")) {
            if (ImGui::BeginTable("##CpuCoresTable", 2, table_flags)) {
                ImGui::TableSetupColumn("Core", ImGuiTableColumnFlags_WidthFixed, 80.0f);
                ImGui::TableSetupColumn("System load", ImGuiTableColumnFlags_WidthStretch);

                for (size_t i {0}; i < _stats.CpuCoreLoads.size(); i++) {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextUnformatted(strex("{}", i).c_str());
                    ImGui::TableSetColumnIndex(1);
                    string load {strex("{:.1f}%", numeric_cast<float64_t>(_stats.CpuCoreLoads[i])).str()};
                    ImGuiTextUnformatted(load);
                }

                ImGui::EndTable();
            }

            ImGui::TreePop();
        }
    }

    function<void(ptr<const Item>)> draw_item {};

    draw_item = [&](ptr<const Item> item) {
        ImGui::PushID(make_nptr(item.get()).void_cast());

        string label {strex("{} ({})", item->GetName(), item->GetId()).str()};

        if (ImGui::TreeNode(label.c_str())) {
            if (begin_info_table("##ItemSummary")) {
                info_row("Id", strex("{}", item->GetId()).str());
                info_row("Proto", strex("{}", item->GetProtoId()).str());
                info_row("Ownership", strex("{}", item->GetOwnership()).str());
                info_row("Critter id", strex("{}", item->GetCritterId()).str());
                info_row("Map id", strex("{}", item->GetMapId()).str());
                info_row("Hex", strex("{}", item->GetHex()).str());
                info_row("Container id", strex("{}", item->GetContainerId()).str());
                info_row("Has inner items", strex("{}", item->HasInnerItems()).str());
                ImGui::EndTable();
            }

            if (ImGui::TreeNode("Properties")) {
                draw_properties_table(item);
                ImGui::TreePop();
            }

            if (item->HasInnerItems()) {
                auto inner_items {item->GetInnerItems()};

                if (ImGui::TreeNode(strex("Inner items ({})", inner_items.size()).c_str())) {
                    for (ptr<const Item> inner : inner_items) {
                        draw_item(inner);
                    }

                    ImGui::TreePop();
                }
            }

            ImGui::TreePop();
        }

        ImGui::PopID();
    };

    auto draw_critter {[&](ptr<const Critter> cr) {
        ImGui::PushID(make_nptr(cr.get()).void_cast());

        string label {strex("{} ({})", cr->GetName(), cr->GetId()).str()};

        if (ImGui::TreeNode(label.c_str())) {
            if (begin_info_table("##CritterSummary")) {
                info_row("Id", strex("{}", cr->GetId()).str());
                info_row("Name", cr->GetName());
                info_row("Proto", strex("{}", cr->GetProtoId()).str());
                info_row("Map id", strex("{}", cr->GetMapId()).str());
                info_row("Hex", strex("{}", cr->GetHex()).str());
                info_row("Direction", strex("{}", cr->GetDir()).str());
                info_row("Controlled by player", strex("{}", cr->GetControlledByPlayer()).str());
                info_row("Has player", strex("{}", cr->HasPlayer()).str());
                info_row("Is moving", strex("{}", cr->IsMoving()).str());
                info_row("Is attached", strex("{}", cr->GetIsAttached()).str());
                info_row("Attach master", strex("{}", cr->GetAttachMaster()).str());
                info_row("Multihex", strex("{}", cr->GetMultihex()).str());
                info_row("Inventory items", strex("{}", cr->GetInvItems().size()).str());
                info_row("Visible items", strex("{}", cr->GetVisibleItems().size()).str());
                info_row("Attached critters", strex("{}", cr->GetAttachedCritters().size()).str());
                ImGui::EndTable();
            }

            if (ImGui::TreeNode("Properties")) {
                draw_properties_table(cr);
                ImGui::TreePop();
            }

            vector<ptr<const Item>> inv_items {cr->GetInvItems()};

            if (!inv_items.empty()) {
                if (ImGui::TreeNode(strex("Inventory ({})", inv_items.size()).c_str())) {
                    for (ptr<const Item> item : inv_items) {
                        draw_item(item);
                    }

                    ImGui::TreePop();
                }
            }

            ImGui::TreePop();
        }

        ImGui::PopID();
    }};

    auto draw_map {[&](ptr<const Map> map) {
        ImGui::PushID(make_nptr(map.get()).void_cast());

        string label {strex("{} ({})", map->GetProtoId(), map->GetId()).str()};

        if (ImGui::TreeNode(label.c_str())) {
            const_span<ptr<Critter>> critters {map->GetCritters()};
            const_span<ptr<Item>> items {map->GetItems()};
            auto static_items {map->GetStaticItems()};
            auto map_size {map->GetSize()};

            if (begin_info_table("##MapSummary")) {
                info_row("Id", strex("{}", map->GetId()).str());
                info_row("Proto", strex("{}", map->GetProtoId()).str());
                info_row("Location id", strex("{}", map->GetLocId()).str());
                info_row("Size", strex("{}x{}", map_size.width, map_size.height).str());
                info_row("Work hex", strex("{}", map->GetWorkHex()).str());
                info_row("Critters", strex("{}", critters.size()).str());
                info_row("Player critters", strex("{}", map->GetPlayerCritters().size()).str());
                info_row("Non-player critters", strex("{}", map->GetNonPlayerCritters().size()).str());
                info_row("Items", strex("{}", items.size()).str());
                info_row("Static items", strex("{}", static_items.size()).str());
                ImGui::EndTable();
            }

            if (ImGui::TreeNode("Properties")) {
                draw_properties_table(map);
                ImGui::TreePop();
            }

            if (!critters.empty()) {
                if (ImGui::TreeNode(strex("Critters ({})", critters.size()).c_str())) {
                    for (ptr<const Critter> cr : critters) {
                        draw_critter(cr);
                    }

                    ImGui::TreePop();
                }
            }

            if (!items.empty()) {
                if (ImGui::TreeNode(strex("Items ({})", items.size()).c_str())) {
                    for (ptr<const Item> item : items) {
                        draw_item(item);
                    }

                    ImGui::TreePop();
                }
            }

            ImGui::TreePop();
        }

        ImGui::PopID();
    }};

    if (ImGui::CollapsingHeader(strex("Players ({})###Players", EntityMngr.GetPlayersCount()).c_str())) {
        vector<refcount_ptr<Player>> players {EntityMngr.GetPlayers()};

        for (size_t i {0}; i < players.size(); i++) {
            auto player {players[i].as_ptr()};
            ImGui::PushID(make_nptr(player.get()).void_cast());

            string label {strex("{} ({})", player->GetName(), player->GetId()).str()};

            if (ImGui::TreeNode(label.c_str())) {
                auto controlled_critter {player->GetControlledCritter()};
                auto connection {player->GetConnection()};

                if (begin_info_table("##PlayerSummary")) {
                    auto connection_diagnostics {connection->GetDiagnostics()};

                    info_row("Id", strex("{}", player->GetId()).str());
                    info_row("Name", player->GetName());
                    info_row("LoggedIn", strex("{}", player->GetLoggedIn()).str());
                    info_row("Host", connection->GetHost());
                    info_row("Port", strex("{}", connection->GetPort()).str());
                    info_row("Hard disconnected", strex("{}", connection->IsHardDisconnected()).str());
                    info_row("Graceful disconnected", strex("{}", connection->IsGracefulDisconnected()).str());
                    info_row("Was handshake", strex("{}", connection_diagnostics.HandshakeComplete).str());
                    info_row("Last activity", strex("{}", connection_diagnostics.LastActivityTime).str());
                    info_row("Ping ok", strex("{}", connection_diagnostics.PingAnswerReceived).str());
                    info_row("Controlled critter id", strex("{}", player->GetControlledCritterId()).str());
                    ImGui::EndTable();
                }

                if (ImGui::TreeNode("Properties")) {
                    draw_properties_table(player);
                    ImGui::TreePop();
                }

                if (controlled_critter) {
                    if (ImGui::TreeNode("Controlled critter")) {
                        draw_critter(controlled_critter);
                        ImGui::TreePop();
                    }
                }

                ImGui::TreePop();
            }

            ImGui::PopID();
        }
    }

    if (ImGui::CollapsingHeader(strex("NotLoggedIn players ({})###NotLoggedInPlayers", not_logged_in_players.size()).c_str())) {
        int32_t index {0};

        for (const auto& player : not_logged_in_players) {
            if (player->IsDestroyed()) {
                continue;
            }

            ImGui::PushID(index++);

            auto connection {player->GetConnection()};
            string label {strex("{}:{}", connection->GetHost(), connection->GetPort()).str()};

            if (ImGui::TreeNode(label.c_str())) {
                if (begin_info_table("##NotLoggedInSummary")) {
                    auto connection_diagnostics {connection->GetDiagnostics()};

                    info_row("Host", connection->GetHost());
                    info_row("Port", strex("{}", connection->GetPort()).str());
                    info_row("Was handshake", strex("{}", connection_diagnostics.HandshakeComplete).str());
                    info_row("Hard disconnected", strex("{}", connection->IsHardDisconnected()).str());
                    info_row("Graceful disconnected", strex("{}", connection->IsGracefulDisconnected()).str());
                    info_row("Last activity", strex("{}", connection_diagnostics.LastActivityTime).str());
                    info_row("Ping ok", strex("{}", connection_diagnostics.PingAnswerReceived).str());
                    ImGui::EndTable();
                }

                ImGui::TreePop();
            }

            ImGui::PopID();
        }
    }

    if (ImGui::CollapsingHeader(strex("Locations ({})###Locations", EntityMngr.GetLocationsCount()).c_str())) {
        vector<refcount_ptr<Location>> locations {EntityMngr.GetLocations()};

        for (size_t i {0}; i < locations.size(); i++) {
            auto loc {locations[i].as_ptr()};
            ImGui::PushID(make_nptr(loc.get()).void_cast());

            string label {strex("{} ({})", loc->GetProtoId(), loc->GetId()).str()};

            if (ImGui::TreeNode(label.c_str())) {
                if (begin_info_table("##LocSummary")) {
                    info_row("Id", strex("{}", loc->GetId()).str());
                    info_row("Proto", strex("{}", loc->GetProtoId()).str());
                    info_row("Name", loc->GetName());
                    info_row("Maps count", strex("{}", loc->GetMapsCount()).str());
                    ImGui::EndTable();
                }

                if (ImGui::TreeNode("Properties")) {
                    draw_properties_table(loc);
                    ImGui::TreePop();
                }

                if (loc->HasMaps()) {
                    if (ImGui::TreeNode(strex("Maps ({})", loc->GetMapsCount()).c_str())) {
                        for (ptr<Map> map : loc->GetMaps()) {
                            draw_map(map);
                        }

                        ImGui::TreePop();
                    }
                }

                ImGui::TreePop();
            }

            ImGui::PopID();
        }
    }

    if (ImGui::CollapsingHeader("Data base")) {
        DbStorage.DrawGui();
    }
}

auto ServerEngine::GetHealthInfo() const -> string
{
    string buf {};
    buf.reserve(2048);

    buf += strex("Version: {}\n", Settings->Common.GameVersion);
    buf += strex("Compatibility version: {}\n", Settings->Network.CompatibilityVersion);
    buf += strex("Metadata version: {}\n", GetMetadataVersion());
    buf += strex("System time: {}\n", nanotime::now());
    buf += strex("Synchronized time: {}\n", GameTime.IsTimeSynchronized() ? GameTime.GetSynchronizedTime() : synctime {});
    buf += strex("Session state: {}\n", ServerSessionStateName(GetSessionState()));
    buf += strex("Server uptime: {}\n", _stats.Uptime);
    buf += strex("Connections: {}\n", _stats.CurOnline);
    buf += strex("Players: {}\n", EntityMngr.GetPlayersCount());
    buf += strex("Critters: {}\n", EntityMngr.GetCrittersCount());
    buf += strex("Locations: {}\n", EntityMngr.GetLocationsCount());
    buf += strex("Maps: {}\n", EntityMngr.GetMapsCount());
    buf += strex("Items: {}\n", EntityMngr.GetItemsCount());
    buf += strex("Total entities: {}\n", EntityMngr.GetEntitiesCount());
    buf += strex("Jobs per second: {}\n", _stats.JobsPerSecond);
    buf += strex("Jobs per minute: {}\n", _stats.JobsPerMinute);
    buf += strex("Total jobs: {}\n", _stats.JobsTotal);

    if (_workerPool) {
        WorkerPool::Diagnostics worker_pool_diagnostics {_workerPool->GetDiagnostics()};
        buf += strex("Worker pool threads: {}\n", worker_pool_diagnostics.ThreadCount);
        buf += strex("Worker pool running jobs: {}\n", worker_pool_diagnostics.RunningJobs);
        buf += strex("Worker pool overdue jobs: {}\n", worker_pool_diagnostics.OverdueJobs);
        buf += strex("Worker pool longest overdue: {}\n", worker_pool_diagnostics.LongestOverdue);
    }

    buf += strex("Rejected connections: {}\n", _stats.RejectedConnections);
    buf += strex("Rejected by rate: {}\n", _stats.RejectedByRate);
    buf += strex("CPU load: {}\n", _stats.CpuUsageAvailable ? strex("system {:.1f}%, process {:.1f}%", numeric_cast<float64_t>(_stats.CpuSystemLoad), numeric_cast<float64_t>(_stats.CpuProcessLoad)).str() : string("n/a"));
    buf += strex("DB requests per minute: {}\n", DbStorage.GetDbRequestsPerMinute());

    return buf;
}

auto ServerEngine::ShouldAcceptConnection(size_t cur_connections, size_t cur_players, size_t cur_pre_login, int32_t max_connections, int32_t max_players, int32_t max_pre_login) noexcept -> bool
{
    if (max_connections > 0 && cur_connections >= numeric_cast<size_t>(max_connections)) {
        return false;
    }
    if (max_players > 0 && cur_players >= numeric_cast<size_t>(max_players)) {
        return false;
    }
    if (max_pre_login > 0 && cur_pre_login >= numeric_cast<size_t>(max_pre_login)) {
        return false;
    }

    return true;
}

auto ServerEngine::EvaluateConnectionRate(ConnRateState& state, int64_t now_sec, int32_t rate_per_sec) noexcept -> bool
{
    if (rate_per_sec <= 0) {
        return true;
    }

    if (state.WindowSec != now_sec) {
        state.WindowSec = now_sec;
        state.Count = 1;
        return true;
    }

    state.Count++;
    return state.Count <= rate_per_sec;
}

void ServerEngine::StartConnectionServer(string_view what, const function<unique_ptr<NetworkServer>()>& start)
{
    FO_TRACE_ZONE(Engine);

    std::chrono::milliseconds retry_delay {std::max(Settings->ServerNetwork.ListenRetryPeriodMs, 1)};
    nanotime deadline {nanotime::now() + std::chrono::milliseconds {std::max(Settings->ServerNetwork.ListenRetryTimeoutMs, 0)}};

    for (int32_t attempt {1};; attempt++) {
        try {
            _connectionServers.emplace_back(start());

            if (attempt != 1) {
                logging::write("Listener {} started on attempt {}", what, attempt);
            }

            break;
        }
        catch (const std::exception& ex) {
            if (nanotime::now() >= deadline) {
                logging::write("Listener {} did not start within {} ms of retries", what, std::max(Settings->ServerNetwork.ListenRetryTimeoutMs, 0));
                throw;
            }

            logging::write("Listener {} did not start on attempt {}, retrying in {} ms: {}", what, attempt, retry_delay.count(), ex.what());
            coarse_sleep(retry_delay);
        }
    }
}

void ServerEngine::OnNewConnection(shared_ptr<NetworkServerConnection> net_connection)
{
    FO_TRACE_ZONE(Network);

    unique_lock admission_locker {_connectionAdmissionLocker};

    if (!_connectionAdmissionOpen || !_started || IsShutdownInProgress()) {
        net_connection->Disconnect();
        return;
    }

    // Anti-flood: drop bursts from a single source before any per-connection allocation
    if (Settings->ServerNetwork.NewConnectionRatePerSec > 0) {
        constexpr size_t MAX_CONN_RATE_ENTRIES {50000};
        int64_t now_sec {nanotime::now().seconds()};
        string source_key {net_connection->GetHost()};
        bool accept_rate {};

        {
            scoped_lock locker {_connRateLocker};

            // Drop expired buckets before refusing new source identities, so the guard itself remains bounded
            if (_connRates.size() >= MAX_CONN_RATE_ENTRIES) {
                std::erase_if(_connRates, [now_sec](const auto& entry) { return entry.second.WindowSec != now_sec; });
            }

            auto source_it {_connRates.find(source_key)};

            if (source_it == _connRates.end() && _connRates.size() >= MAX_CONN_RATE_ENTRIES) {
                accept_rate = false;
            }
            else {
                if (source_it == _connRates.end()) {
                    source_it = _connRates.emplace(std::move(source_key), ConnRateState {}).first;
                }

                accept_rate = EvaluateConnectionRate(source_it->second, now_sec, Settings->ServerNetwork.NewConnectionRatePerSec);
            }
        }

        if (!accept_rate) {
            _rejectedByRate.fetch_add(1, std::memory_order_relaxed);
            net_connection->Disconnect();
            return;
        }
    }

    // Population cap: reject when any connection ceiling is reached, before creating session state
    if (Settings->ServerNetwork.MaxConnections > 0 || Settings->ServerNetwork.MaxPlayers > 0 || Settings->ServerNetwork.MaxPreLoginConnections > 0) {
        size_t cur_connections {};
        size_t cur_players {};
        size_t cur_pre_login {};

        {
            scoped_lock locker {_notLoggedInPlayersLocker};

            cur_players = EntityMngr.GetPlayersCount();
            cur_pre_login = _notLoggedInPlayers.size();
            cur_connections = cur_pre_login + cur_players;
        }

        if (!ShouldAcceptConnection(cur_connections, cur_players, cur_pre_login, Settings->ServerNetwork.MaxConnections, Settings->ServerNetwork.MaxPlayers, Settings->ServerNetwork.MaxPreLoginConnections)) {
            _rejectedConnections.fetch_add(1, std::memory_order_relaxed);
            logging::write("Rejected new connection from {}: population cap reached (connections={}, players={}, pre_login={}, max_connections={}, max_players={}, max_pre_login={})", net_connection->GetHost(), cur_connections, cur_players, cur_pre_login, Settings->ServerNetwork.MaxConnections, Settings->ServerNetwork.MaxPlayers, Settings->ServerNetwork.MaxPreLoginConnections);
            net_connection->Disconnect();
            return;
        }
    }

    CreateNotLoggedInPlayer(std::move(net_connection));
}

auto ServerEngine::GetOutboundHashes() const -> const OutboundHashCollector&
{
    FO_VERIFY_AND_THROW(_outboundHashes, "Outbound hash collector is used before server initialization");
    return *_outboundHashes;
}

auto ServerEngine::CreateNotLoggedInPlayer(shared_ptr<NetworkServerConnection> net_connection) -> ptr<Player>
{
    // A failed admission destroys the player
    WorldChangeBan::VerifyInactive();

    FO_VERIFY_AND_THROW(_channelIdentity.has_value(), "Connection accepted before the secure channel identity was loaded");
    auto connection {safe_alloc::make_shared<ServerConnection>(Settings, std::move(net_connection), _channelIdentity.value())};
    connection->SetHashDelivery(GetOutboundHashes().MakeHashDelivery());

    // Until the client tells its language it is delivered texts in the default one
    if (!_serverTexts.empty()) {
        connection->SetTextDelivery(safe_alloc::make_unique<NetTextDelivery>(FindServerTexts(Settings->Client.Language)));
    }

    {
        scoped_lock state_locker {_rpcStatesLocker};

        _rpcStates.emplace_back(connection->GetRuntimeState());
    }

    auto not_logged_in_player {safe_alloc::make_refcounted<Player>(this, ident_t {}, std::move(connection))};

    // Widened so the caller can use the new session without a separate Sync::Lock; it is a creation boundary,
    // hence the trusted fresh capture, and the network thread has no context to widen
    if (auto outermost {SyncContext::GetOutermostOnThisThread()}) {
        // FO_LTA_KEEP: Without this lock the job of the session could end it before the caller has it
        outermost->EnsureFreshEntitySynced(not_logged_in_player);
    }

    OnPlayerConnected(not_logged_in_player);
    return not_logged_in_player;
}

void ServerEngine::SyncPlayerInput(ptr<Player> player)
{
    auto ctx {RequireCurrentSyncContext()};
    timespan previous_lock_wait {ctx->GetLockWaitDuration()};

    ctx->SyncEntity(player);

    timespan lock_wait {ctx->GetLockWaitDuration() - previous_lock_wait};

    if (lock_wait >= PLAYER_LOCK_WAIT_REPORT_TIME && !player->IsDestroyed()) {
        auto connection {player->GetConnection()};
        logging::write(logging::type::warning, "Player job lock wait: peer={}:{}, player={}, wait_ms={}", connection->GetHost(), connection->GetPort(), player->GetId(), lock_wait.milliseconds());
    }
}

void ServerEngine::ProcessNotLoggedInPlayer(ptr<Player> not_logged_in_player, ptr<ServerConnection> connection)
{
    if (connection->IsHardDisconnected()) {
        ProcessPendingUnresolvedHash(connection);

        bool listed {};

        {
            scoped_lock locker {_notLoggedInPlayersLocker};

            auto it {std::ranges::find(_notLoggedInPlayers, not_logged_in_player.hold_ref())};
            listed = it != _notLoggedInPlayers.end();

            if (listed) {
                _notLoggedInPlayers.erase(it);
            }
        }

        // A login takes the player out of the list and ends it itself
        if (listed) {
            DestroyPlayer(not_logged_in_player);
        }

        return;
    }

    nanotime service_time {nanotime::now()};

    if (connection->IsHandshakeTimedOut(service_time)) {
        logging::write("Connection handshake timeout from host '{}'", connection->GetHost());
        connection->HardDisconnect(DisconnectReason::LoginTimeout);
        return;
    }

    if (connection->IsLoginTimedOut(service_time)) {
        logging::write("Connection login timeout from host '{}'", connection->GetHost());
        connection->HardDisconnect(DisconnectReason::LoginTimeout);
        return;
    }

    ServerConnection::InBufAccessor in_buf {connection};

    if (connection->IsGracefulDisconnected()) {
        in_buf->ResetBuf();
        return;
    }

    if (in_buf->NeedProcess()) {
        auto msg {in_buf->ReadMsg()};

        in_buf.Unlock();
        connection->RegisterMessage(nanotime::now());

        if (!connection->IsHandshakeComplete()) {
            if (msg == NetMessage::Handshake) {
                Process_Handshake(not_logged_in_player);
            }
            else {
                in_buf.Lock();
                in_buf->ResetBuf();
                throw NetBufferException("Expected handshake message", msg);
            }
        }
        else {
            switch (msg) {
            case NetMessage::Ping:
                Process_Ping(not_logged_in_player);
                not_logged_in_player->Send_TimeSync();
                break;
            case NetMessage::GetUpdateFile: {
                if (!_updaterBackend) {
                    logging::write(logging::type::warning, "Wrong update file request, updater backend disabled, client host '{}'", connection->GetHost());
                    connection->HardDisconnect(DisconnectReason::UpdaterError);

                    // The request body stays unread, so the partially consumed frame is dropped instead
                    // of being handed to the next read as if it ended on a message boundary
                    in_buf.Lock();
                    in_buf->ResetBuf();
                    return;
                }

                auto updater_backend {make_ptr(&*_updaterBackend)};
                updater_backend->ProcessUpdateFile(not_logged_in_player, Settings->Network.UpdateFileMaxPortionSize);
                break;
            }
            case NetMessage::ReportUpdateSource: {
                if (!_updaterBackend) {
                    logging::write(logging::type::warning, "Wrong update source report, updater backend disabled, client host '{}'", connection->GetHost());
                    connection->HardDisconnect(DisconnectReason::UpdaterError);
                    break;
                }

                auto updater_backend = make_ptr(&*_updaterBackend);
                const auto outcome = updater_backend->ProcessContentUpdateSourceReport(not_logged_in_player, GameTime.GetSynchronizedTime().milliseconds(), *Settings);

                if (outcome.Decision == ContentUpdateSourceFeedbackDecision::ThresholdReached) {
                    (void)OnContentUpdateSourceDegraded.Fire(outcome.Generation, outcome.FileId, outcome.Provider, outcome.SourceKey, numeric_cast<int32_t>(outcome.FailureCount), numeric_cast<int32_t>(outcome.ReportCount));
                }

                break;
            }
            case NetMessage::RemoteCall:
                Process_RemoteCall(not_logged_in_player);
                break;
            case NetMessage::UnresolvedHash:
                Process_UnresolvedHash(connection);
                break;
            case NetMessage::SendLanguage:
                Process_SendLanguage(connection);
                break;
            default:
                throw UnknownMessageException("Unexpected not-logged-in player message", msg);
            }
        }

        in_buf.Lock();
        in_buf->ShrinkReadBuf();

        connection->RegisterActivity(nanotime::now());
    }
}

void ServerEngine::ProcessPlayer(ptr<Player> player, ptr<ServerConnection> connection)
{
    if (connection->IsHardDisconnected()) {
        ProcessPendingUnresolvedHash(connection);

        // The reason reaches analytics only while it is enabled, so the player's own line carries it with the
        // ids and the address that join it to the connection's `Closed connection` line
        logging::write("Disconnected player {} {} (reason {}, host {}:{})", player->GetName(), player->GetId(), GetDisconnectReasonName(connection->GetDisconnectReason()), connection->GetHost(), connection->GetPort());

        // The handlers below may wait, and the player of a login that came meanwhile would end with this logout
        player->MarkAsLoggingOut();

        auto cr {player->GetControlledCritter()};

        // A held direction ends with the session that held it: its renewals and its release can no longer arrive, so a
        // plan left waiting at its lease would wait there for good and the player would find it still under way on return
        if (cr && cr->IsMoving() && cr->GetMoving()->GetLeaseTime() > timespan::zero) {
            StopCritterMoving(cr);
        }

        OnPlayerLogout.Fire(player);
        FO_VERIFY_AND_THROW(!player->IsDestroyed(), "Player is already destroyed during server operation");

        player->OnLogout.Fire();
        FO_VERIFY_AND_THROW(!player->IsDestroyed(), "Player is already destroyed during server operation");

        DestroyPlayer(player);
        return;
    }

    if (connection->IsGracefulDisconnected()) {
        ServerConnection::InBufAccessor in_buf {connection};

        in_buf->ResetBuf();
        return;
    }

    // Bounded so one flooding connection cannot monopolize a worker thread shared with world jobs; the job
    // reschedules, so leftovers are drained on the next pass
    int32_t max_per_pass {Settings->ServerNetwork.MaxMessagesPerProcessPass};
    int32_t processed_msgs {0};

    while (!player->IsDestroyed() && player->GetConnection() == connection && !connection->IsHardDisconnected() && !connection->IsGracefulDisconnected()) {
        if (max_per_pass != 0 && processed_msgs >= max_per_pass) {
            break;
        }

        ServerConnection::InBufAccessor in_buf {connection};

        if (!in_buf->NeedProcess()) {
            break;
        }

        in_buf.Unlock();
        EventResult pre_process_result {OnPlayerPreProcess.Fire(player)};

        if (player->IsDestroyed() || player->IsDestroying()) {
            return;
        }

        if (player->GetConnection() != connection || connection->IsHardDisconnected() || connection->IsGracefulDisconnected()) {
            return;
        }
        if (pre_process_result == EventResult::StopChain) {
            connection->GracefulDisconnect();
            return;
        }

        in_buf.Lock();

        if (!in_buf->NeedProcess()) {
            break;
        }

        auto msg {in_buf->ReadMsg()};

        in_buf.Unlock();
        connection->RegisterMessage(nanotime::now());

        switch (msg) {
        case NetMessage::Ping:
            Process_Ping(player);
            player->Send_TimeSync();
            break;

        case NetMessage::SendCritterDir:
            Process_Dir(player);
            break;
        case NetMessage::SendCritterMove:
            Process_Move(player);
            break;
        case NetMessage::SendStopCritterMove:
            Process_StopMove(player);
            break;
        case NetMessage::SendCritterMoveLease:
            Process_MoveLease(player);
            break;
        case NetMessage::SendCritterMoveFinished:
            Process_MoveFinished(player);
            break;
        case NetMessage::RemoteCall:
            Process_RemoteCall(player);
            break;
        case NetMessage::SendProperty:
            Process_Property(player);
            break;
        case NetMessage::UnresolvedHash:
            Process_UnresolvedHash(connection);
            break;
        case NetMessage::SendLanguage:
            Process_SendLanguage(connection);
            break;
        default:
            throw UnknownMessageException("Unexpected player message", msg);
        }

        in_buf.Lock();
        in_buf->ShrinkReadBuf();

        connection->RegisterActivity(nanotime::now());

        processed_msgs++;
    }
}

void ServerEngine::ProcessConnection(ptr<Player> player, ptr<ServerConnection> connection)
{
    if (connection->IsHardDisconnected()) {
        return;
    }

    // A broken stream is only latched where it is noticed, under the receive lock of the transport or in the middle of the
    // game logic that sends, so the disconnect belongs to this worker pass
    if (connection->IsInputRejected()) {
        logging::write("Connection stream broken, host '{}'", connection->GetHost());
        connection->HardDisconnect(DisconnectReason::ProtocolError);
        return;
    }

    // Connection deadlines use the service clock even while simulation time is paused
    nanotime service_time {nanotime::now()};

    connection->EnsureActivityTime(service_time);

    if (connection->IsInactive(service_time)) {
        logging::write("Connection activity timeout from host '{}'", connection->GetHost());
        connection->HardDisconnect(DisconnectReason::InactivityTimeout);
        return;
    }

    ApplyLanguageChange(connection, service_time);

    // Every connection is pinged for the round trip movement allowances are clamped by, but only a watchdog transport is
    // dropped for a late answer; the others, and a peer still taking an updater response, wait for it without a re-ping
    if (connection->NeedPing(service_time)) {
        if (connection->HasPendingPing()) {
            if (!connection->NeedsPingWatchdog() || connection->IsUpdateDelivering(service_time)) {
                return;
            }

            if (!is_run_in_debugger()) {
                logging::write("Connection ping timeout from host '{}'", connection->GetHost());
                connection->HardDisconnect(DisconnectReason::PingTimeout);
                return;
            }
        }

        player->Send_Ping(false);

        connection->RegisterPingRequest(service_time);
    }
}

void ServerEngine::HandleOutboundRemoteCall(hstring name, ptr<Entity> caller, const_span<uint8_t> data, RemoteCallAudience audience)
{
    auto cr {caller.dyn_cast<Critter>()};

    if (audience == RemoteCallAudience::Observers) {
        FO_VERIFY_AND_THROW(cr, "Observer remote call requires a critter caller", name);
        ValidateEntityAccess(cr);
        FO_VERIFY_AND_THROW(!cr->IsDestroying(), "Observer remote call requires a critter that is not being destroyed", name, cr->GetId());

        cr->Broadcast_RemoteCall(name, data);
        return;
    }

    // Scripts call an owner without its lock, so the player is held here and only its connection is used
    refcount_nptr<Player> player {};

    if (cr) {
        player = cr->GetPlayerForSend();
    }
    else {
        auto player_caller {caller.dyn_cast<Player>()};
        FO_VERIFY_AND_THROW(player_caller, "Missing player instance");
        player = player_caller.hold_ref();
    }

    if (player) {
        player->Send_RemoteCall(name, data);
    }
}

// A handler faults on whatever payload a peer chooses to send, and a reported exception ends a headless server for
// every other player, so the fault is logged only, with the stack its engine exception carries
void ServerEngine::ReportRemoteCallHandlerFault(hstring name, nptr<Entity> caller, const std::exception& ex) const noexcept
{
    safe_call([&] {
        auto engine_exception {make_nptr(&ex).dyn_cast<const BaseEngineException>()};
        stack_trace::catched_data fault_trace {engine_exception ? optional {engine_exception->stack_trace()} : std::nullopt, stack_trace::get()};
        logging::write_message(logging::type::error, strex(strex::safe_format, "Remote call '{}' handler failed for caller '{}': {}", name, caller ? caller->GetName() : string_view {}, ex.what()), &fault_trace);
    });
}

auto ServerEngine::CreateCritter(hstring pid, bool for_player, nptr<const Properties> props) -> ptr<Critter>
{
    FO_TRACE_ZONE(Entity);

    logging::write(logging::type::info, "Create critter {}", pid);

    auto proto {GetProtoCritter(pid)};

    if (!proto) {
        throw GenericException("Critter proto not found", pid);
    }

    WorldChangeBan::VerifyInactive();

    auto cr {safe_alloc::make_refcounted<Critter>(this, ident_t {}, proto, props)};

    EntityMngr.RegisterCritter(cr);

    if (for_player) {
        cr->MarkIsForPlayer();
    }

    MapMngr.AddCritterToMap(cr, nullptr, {}, hdir {}, {});

    if (!cr->IsDestroyed()) {
        OnOffMapCritterIn.Fire(cr);
    }
    if (!cr->IsDestroyed()) {
        EntityMngr.CallInit(cr, true);
    }

    if (cr->IsDestroyed()) {
        throw GenericException("Critter destroyed during init");
    }

    return cr;
}

auto ServerEngine::LoadCritter(ident_t cr_id, bool for_player, nptr<Map> map) -> ptr<Critter>
{
    FO_TRACE_ZONE(Entity);

    FO_VERIFY_AND_THROW(cr_id, "Missing required critter id");

    logging::write(logging::type::info, "Load critter {}", cr_id);

    FO_VERIFY_AND_THROW(!map || (!map->IsDestroyed() && !map->IsDestroying()), "Cannot restore critter onto destroyed map", cr_id, map->GetId());

    auto map_holder {map.try_hold_ref()};
    ignore_unused(map_holder);
    ident_t target_map_id {map ? map->GetId() : ident_t {}};

    if (EntityMngr.GetCritter(cr_id)) {
        throw GenericException("Critter already in game", cr_id);
    }

    WorldChangeBan::VerifyInactive();

    bool is_error {false};
    ident_t stored_map_id {};
    auto cr {EntityMngr.LoadCritter(cr_id, for_player, map ? &stored_map_id : nullptr, is_error)};
    bool map_destroyed {map && map->IsDestroying()};
    bool invalid_map {!is_error && !map_destroyed && cr && map && (stored_map_id != target_map_id || !map->GetSize().is_valid_pos(cr->GetHex()))};

    if (is_error || map_destroyed || invalid_map) {
        mpos loaded_hex {cr ? cr->GetHex() : mpos {}};
        string_view failure_reason {is_error ? "Critter loading or preload failed" : map_destroyed ? "Preload destroyed the target map" : stored_map_id != target_map_id ? "Stored map differs from target" : "Loaded position is outside target map bounds"};

        // An item that is being destroyed takes its record along, and the next load must not look for it
        if (cr && !cr->IsDestroying()) {
            ReleaseEndingItems(cr);
        }

        // A critter that is already being destroyed ends with its destroyer, and its record with it
        if (cr && !cr->IsDestroying()) {
            cr->MarkAsDestroying();
            UnloadCritterInnerEntities(cr);
            FO_STRONG_ASSERT(!cr->GetParentRaw(), "Critter got a holder before its loading ended", cr_id);
            cr->MarkAsDestroyed();
            EntityMngr.UnregisterCritter(cr, false);
        }

        if (map) {
            throw GenericException("Cannot restore critter on stored map", failure_reason, cr_id, stored_map_id, target_map_id, loaded_hex);
        }

        throw GenericException("Critter data base loading error");
    }

    if (!cr) {
        throw GenericException("Critter removed during loading", cr_id);
    }

    mpos target_hex {cr->GetHex()};
    EntityMngr.MakePersistent(cr, true, true);

    if (map) {
        MapMngr.AddCritterToMap(cr, map, cr->GetHex(), cr->GetDir(), {});
        OnMapCritterIn.Fire(map, cr);
    }
    else {
        MapMngr.AddCritterToMap(cr, nullptr, {}, hdir {}, {});
        OnOffMapCritterIn.Fire(cr);
    }

    if (!cr->IsDestroyed()) {
        EntityMngr.CallInit(cr, false);
    }

    if (map && !map->IsDestroyed() && map->GetCritter(cr_id) == cr) {
        MapMngr.ProcessVisibleEntities(cr);
    }

    if (!cr->IsDestroyed()) {
        OnCritterLoad.Fire(cr);
    }

    if (cr->IsDestroyed()) {
        throw GenericException("Critter destroyed during loading", cr_id);
    }

    if (map) {
        if (map->IsDestroyed()) {
            throw GenericException("Critter load event destroyed the target map", cr_id, target_map_id);
        }
        if (cr->GetMapId() != target_map_id || cr->GetHex() != target_hex || map->GetCritter(cr_id) != cr) {
            throw GenericException("Critter load event moved the restored critter", cr_id, target_map_id, target_hex, cr->GetMapId(), cr->GetHex());
        }
    }

    return cr;
}

FO_LTA_TRUSTED(DyingStaysOnMap, "5af6f5b7") void ServerEngine::UnloadCritter(ptr<Critter> cr)
{
    FO_TRACE_ZONE(Entity);

    FO_VERIFY_AND_THROW(!cr->IsDestroyed(), "Critter is already destroyed");
    EnsureEntitySynced(cr);

    logging::write(logging::type::info, "Unload critter {}", cr->GetName());

    if (cr->IsDestroying()) {
        throw GenericException("Critter in destroying state");
    }
    if (cr->GetPlayer()) {
        throw GenericException("Player critter not detached from player before unloading");
    }

    WorldChangeBan::VerifyInactive();
    SyncContext::VerifyWaitAllowed(cr);
    cr->EnsureAttachmentSynced();
    EnsureItemTreeSynced(cr->GetInvItems());

    // Leaving the map demotes persistence derived from it, so the unloaded critter takes ownership of its record
    if (cr->IsPersistent() && !cr->IsExplicitlyPersistent()) {
        EntityMngr.MakePersistent(cr, true, true);
    }

    cr->MarkAsUnloading();
    OnCritterUnload.Fire(cr);
    FO_VERIFY_AND_THROW(!cr->IsDestroyed(), "Critter is already destroyed");

    ReleaseEndingItems(cr);
    FO_VERIFY_AND_THROW(!cr->IsDestroyed(), "Critter is already destroyed");

    auto saved_ids {GetRestoredIds(cr)};

    // From here the teardown clears the position and links of the critter, and its record must keep them
    cr->MarkAsDestroying();

    {
        cr->LockMapTransfers();
        auto restore_transfers {scope_exit([cr]() mutable noexcept { cr->UnlockMapTransfers(); })};

        // The handlers may have left the critter on a map that the caller does not cover. What it leaves behind there stays covered
        ScopedSyncContext map_context {};
        map_context.SyncHolder(cr);

        // The critter is marked and goes in any case, so a step that fails is reported and the next pass does the rest
        for (size_t prev_links {std::numeric_limits<size_t>::max()}; cr->GetMapId() || cr->GetRawOffMapGroup() || cr->GetIsAttached() || cr->HasAttachedCritters();) {
            try {
                // A pass that fails in a wait gives its own locks up, so every pass takes them anew
                ScopedSyncContext pass_context {};
                pass_context.SyncHolder(cr);

                if (cr->GetMapId()) {
                    auto map {require_refcount_ptr(cr->GetParent<Map>())};
                    MapMngr.RemoveCritterFromMap(cr, map);
                }
                else if (cr->GetRawOffMapGroup()) {
                    MapMngr.RemoveCritterFromMap(cr, nullptr);
                }

                if (cr->GetIsAttached()) {
                    cr->DetachFromCritter();
                }

                if (cr->HasAttachedCritters()) {
                    for (ptr<Critter> attached_cr : copy_hold_ref(cr->GetAttachedCritters())) {
                        ValidateEntityAccess(attached_cr);
                        attached_cr->DetachFromCritter();
                    }
                }
            }
            catch (const std::exception& ex) {
                exceptions::report_and_continue(ex);
            }

            // A pass that has taken nothing off the critter would be repeated forever
            size_t links {(cr->GetMapId() ? 1 : 0) + (cr->GetRawOffMapGroup() ? 1 : 0) + (cr->GetIsAttached() ? 1 : 0) + cr->GetAttachedCritters().size()};
            FO_STRONG_ASSERT(links < prev_links, "Critter unload made no progress", cr->GetId(), links, prev_links);
            prev_links = links;
        }
    }

    // What has left the critter during the waits above must not come back with it, while its values are not saved anymore
    ReleaseEndingItems(cr);

    if (cr->IsPersistent()) {
        auto present_ids {GetRestoredIds(cr)};

        for (size_t i {0}; i < present_ids.size(); i++) {
            const auto& [prop, ids] {present_ids[i]};

            if (ids != saved_ids[i].second) {
                DbStorage.Update(cr->GetTypeNamePlural(), cr->GetId(), prop->GetName(), PropertiesSerializer::SavePropertyToValue(cr->GetProperties(), prop, Hashes, *this));
            }
        }
    }

    UnloadCritterInnerEntities(cr);
    FO_STRONG_ASSERT(!cr->GetParentRaw(), "Unloaded critter still has a holder", cr->GetId());
    cr->MarkAsDestroyed();
    EntityMngr.UnregisterCritter(cr, false);
}

// An item that is being destroyed ends with its destroyer, so it leaves a critter that goes to the data base
void ServerEngine::ReleaseEndingItems(ptr<Critter> cr)
{
    vector<refcount_ptr<Item>> ending_items {};
    CollectEndingItems(cr->GetInvItems(), ending_items);

    for (ptr<Item> item : ending_items) {
        safe_call([&] {
            ValidateEntityAccess(item);
            ItemMngr.ReleaseEndingItem(item);
        });
    }
}

// The lists by which a load finds what the critter holds
auto ServerEngine::GetRestoredIds(ptr<Critter> cr) const -> vector<pair<ptr<const Property>, vector<ident_t>>>
{
    vector<pair<ptr<const Property>, vector<ident_t>>> restored_ids {};
    restored_ids.emplace_back(cr->GetPropertyItemIds(), cr->GetItemIds());

    for (const auto& [entry, desc] : GetEntityType(cr->GetTypeName()).HolderEntries) {
        if (desc.Persistent) {
            auto prop {GetEntityHolderIdsProp(cr, entry)};
            restored_ids.emplace_back(prop, cr->GetProperties()->GetValueFast<vector<ident_t>>(prop));
        }
    }

    return restored_ids;
}

// What an ending item holds ends together with it
static void CollectEndingItems(const vector<ptr<Item>>& items, vector<refcount_ptr<Item>>& ending_items)
{
    for (ptr<Item> item : items) {
        if (item->IsDestroying()) {
            ending_items.emplace_back(item.hold_ref());
        }
        else if (item->HasInnerItems()) {
            CollectEndingItems(item->GetInnerItems(), ending_items);
        }
    }
}

// An item that has left its holder has only its own lock. All of them are taken before the first item leaves, so a lock that
// cannot be taken leaves the tree as it is
static void EnsureItemTreeSynced(const vector<ptr<Item>>& items)
{
    for (ptr<Item> item : items) {
        // FO_LTA_KEEP: Each step below takes its own lock, but one that cannot be taken has to leave the tree as it is
        EnsureEntitySynced(item);

        if (item->HasInnerItems()) {
            EnsureItemTreeSynced(item->GetInnerItems());
        }
    }
}

void ServerEngine::UnloadCritterInnerEntities(ptr<Critter> cr)
{
    // The critter is marked and goes in any case, and another thread holds the lock of such an item only in passing
    for (bool is_synced {false}; !is_synced;) {
        try {
            EnsureItemTreeSynced(cr->GetInvItems());
            is_synced = true;
        }
        catch (const EntitySyncRetriesExhaustedException& ex) {
            exceptions::report_and_continue(ex);
        }
    }

    UnloadInnerEntities(cr);

    // All items leave their holders before the first of them ends
    vector<refcount_ptr<Item>> items {};

    for (ptr<Item> item : copy_hold_ref(cr->GetInvItems())) {
        EnsureEntitySynced(item);
        cr->RemoveItem(item);
        items.emplace_back(item.hold_ref());
    }

    for (size_t i {0}; i < items.size(); i++) {
        // What an ending item holds ends together with it
        if (!items[i]->IsDestroying() && items[i]->HasInnerItems()) {
            for (auto& inner_item : items[i]->TakeAllInnerItems()) {
                items.emplace_back(std::move(inner_item));
            }
        }
    }

    for (ptr<Item> item : items) {
        FO_STRONG_ASSERT(!item->GetParentRaw(), "Unloaded item still has a holder", item->GetId());

        // Its destroyer goes on with an item that has no holder any more
        if (item->IsDestroying()) {
            item->SetOwnership(ItemOwnership::Nowhere);
            continue;
        }

        UnloadInnerEntities(item);
        item->MarkAsDestroyed();
        EntityMngr.UnregisterItem(item, false);
    }
}

// The custom entities of a holder leave the memory together with it, their records stay
void ServerEngine::UnloadInnerEntities(ptr<Entity> holder)
{
    // All of them leave their holders before the first one ends
    vector<refcount_ptr<CustomEntity>> custom_entities {TakeInnerCustomEntities(holder)};

    for (size_t i {0}; i < custom_entities.size(); i++) {
        for (auto& inner_entity : TakeInnerCustomEntities(custom_entities[i])) {
            custom_entities.emplace_back(std::move(inner_entity));
        }
    }

    for (ptr<CustomEntity> custom_entity : custom_entities) {
        FO_STRONG_ASSERT(!custom_entity->GetParentRaw(), "Unloaded custom entity still has a holder", custom_entity->GetId());
        FO_STRONG_ASSERT(!custom_entity->IsDestroying(), "Unloaded custom entity is being destroyed by somebody else", custom_entity->GetId());
        custom_entity->MarkAsDestroyed();
        EntityMngr.UnregisterCustomEntity(custom_entity, false);
    }
}

static auto TakeInnerCustomEntities(ptr<Entity> holder) -> vector<refcount_ptr<CustomEntity>>
{
    vector<refcount_ptr<CustomEntity>> custom_entities {};
    auto inner_entities {holder->GetInnerEntities()};

    if (!inner_entities) {
        return custom_entities;
    }

    for (auto& entities : *inner_entities | std::views::values) {
        for (auto& entity : entities) {
            custom_entities.emplace_back(require_refcount_ptr(entity.dyn_cast<CustomEntity>()));
        }
    }

    // Without a holder an entity has only the lock that it shares with the former one
    EnsureEntitiesSynced(custom_entities);

    holder->ClearInnerEntities();

    for (ptr<CustomEntity> custom_entity : custom_entities) {
        custom_entity->SetParent(nullptr);
    }

    return custom_entities;
}

void ServerEngine::SwitchPlayerCritter(ptr<Player> player, nptr<Critter> cr)
{
    FO_TRACE_ZONE(Entity);

    FO_VERIFY_AND_THROW(!player->IsDestroying(), "Cannot switch the critter of a player that is destroyed or being destroyed", player->GetId());
    EnsureEntitySynced(player);
    WorldChangeBan::VerifyInactive();

    if (cr) {
        // Refused before anything changes
        ignore_unused(RequireCritterMapAccess(cr));
        EnsureEntitySynced(cr);
    }

    auto prev_cr {player->GetControlledCritter()};
    auto prev_cr_holder {prev_cr.try_hold_ref()};
    ignore_unused(prev_cr_holder);
    EnsureEntitySynced(prev_cr);

    if (!cr) {
        if (!prev_cr) {
            return;
        }

        logging::write(logging::type::info, "Detach player {} from critter {}", player->GetName(), prev_cr->GetName());
        // Recreate the old chosen as an ordinary critter view. RemoveCritter clears the client's
        // chosen pointer; after DetachCritter, AddCritter serializes the same critter with is_chosen=false
        player->Send_RemoveCritter(prev_cr);
        player->DetachCritter();
        player->Send_AddCritter(prev_cr);
        return;
    }

    FO_VERIFY_AND_THROW(!cr->IsDestroying(), "Cannot switch a player to a critter that is destroyed or being destroyed", cr->GetId());

    nptr<Critter> target_cr {cr};

    if (prev_cr == target_cr) {
        throw GenericException("Player critter already selected");
    }
    if (!cr->GetControlledByPlayer()) {
        throw GenericException("Critter can't be controlled by player");
    }
    if (cr->GetPlayer()) {
        throw GenericException("Critter already attached to player");
    }

    // A handler of the load may already find the critter, but the load can still refuse and unload it
    FO_VERIFY_AND_THROW(cr->GetMapId() || cr->GetRawOffMapGroup(), "Critter is still being loaded", cr->GetId());

    logging::write(logging::type::info, "Switch player {} to critter {}", player->GetName(), cr->GetName());

    player->ResetViewMap();

    if (prev_cr) {
        prev_cr->DetachPlayer();
    }

    cr->AttachPlayer(player);

    // Whatever walks in sight of the critter has a player watching it from now on
    MarkCritterMovementObserved(cr);

    if (cr->GetMapId()) {
        for (ptr<const Critter> visible_cr : cr->GetCritters(CritterSeeType::WhoISee, CritterFindType::Any)) {
            MarkCritterMovementObserved(visible_cr);
        }
    }

    SendCritterInitialInfo(cr, prev_cr);

    auto controlled_cr {player->GetControlledCritter()};
    nptr<Critter> selected_cr {cr};
    bool player_controls_critter {controlled_cr == selected_cr};
    auto controlling_player {cr->GetPlayer()};
    nptr<Player> selected_player {player};
    bool critter_controls_player {controlling_player == selected_player};
    bool critter_still_attached {player_controls_critter && critter_controls_player};

    // A player or a critter that has ended has no such link any more
    if (!critter_still_attached) {
        return;
    }

    if (prev_cr) {
        OnPlayerCritterSwitched.Fire(player, cr, prev_cr);

        if (player->IsDestroyed()) {
            return;
        }

        player->OnCritterSwitched.Fire(cr, prev_cr);
    }
}

void ServerEngine::DestroyUnloadedCritter(ident_t cr_id)
{
    FO_VERIFY_AND_THROW(cr_id, "Missing required critter id");

    if (EntityMngr.GetCritter(cr_id)) {
        throw GenericException("Critter must be unloaded before destroying");
    }

    if (!DbStorage.Valid(CrittersCollectionName, cr_id)) {
        logging::write(logging::type::info, "Unloaded critter {} has no stored data to destroy", cr_id);
        return;
    }

    logging::write(logging::type::info, "Destroy unloaded critter {}", cr_id);

    DbStorage.Delete(CrittersCollectionName, cr_id);
}

void ServerEngine::ReturnPlayerFromViewMap(ptr<Player> player)
{
    FO_TRACE_ZONE(Entity);
    auto cr {player->GetControlledCritter()};
    FO_VERIFY_AND_THROW(cr, "Map view return requires a controlled critter", player->GetId());
    // Refused before anything changes
    ignore_unused(RequireCritterMapAccess(cr));
    player->ResetViewMap();
    SendCritterInitialInfo(cr, nullptr);
}

// The player of a critter gets the properties of its map and of the location, and only the caller knows that their locks are taken
static auto RequireCritterMapAccess(ptr<Critter> cr) -> refcount_nptr<Map>
{
    if (!cr->GetParent()) {
        return nullptr;
    }

    auto map {require_refcount_ptr(cr->GetParent<Map>())};
    ValidateEntityAccess(map);

    auto loc {map->GetLocation()};
    FO_VERIFY_AND_THROW(loc, "Missing location instance");
    ValidateEntityAccess(loc);

    return map;
}

void ServerEngine::SendCritterInitialInfo(ptr<Critter> cr, nptr<Critter> prev_cr)
{
    FO_TRACE_ZONE(Entity);

    auto cr_holder {cr.hold_ref()};
    auto prev_cr_holder {prev_cr.try_hold_ref()};
    ignore_unused(cr_holder);
    ignore_unused(prev_cr_holder);

    EnsureEntitySynced(cr);

    auto map {RequireCritterMapAccess(cr)};

    ident_t map_id {};

    if (map) {
        map_id = map->GetId();
    }

    ident_t prev_cr_id {};

    if (prev_cr) {
        prev_cr_id = prev_cr->GetId();
    }

    FO_VERIFY_AND_THROW((cr->GetMapId() != ident_t {}) == static_cast<bool>(map), "Critter map id and parent map presence disagree before sending initial info", cr->GetId(), cr->GetMapId(), map_id, prev_cr_id);

    cr->Send_TimeSync();

    bool same_map {prev_cr && prev_cr->GetParent() == cr->GetParent()};

    if (same_map) {
        // Remove entities diff
        cr->Send_RemoveCritter(prev_cr);

        for (ptr<Critter> visible_cr : prev_cr->GetCritters(CritterSeeType::WhoISee, CritterFindType::Any)) {
            if (!cr->IsSeeCritter(visible_cr->GetId())) {
                cr->Send_RemoveCritter(visible_cr);
            }
        }

        for (auto item_id : prev_cr->GetVisibleItems()) {
            if (!cr->IsSeeItem(item_id)) {
                if (auto item {EntityMngr.GetItem(item_id)}) {
                    cr->Send_RemoveItemFromMap(item);
                }
            }
        }
    }
    else {
        if (map) {
            auto loc {map->GetLocation()};
            FO_VERIFY_AND_THROW(loc, "Missing location instance");
        }

        cr->Send_LoadMap(map);
    }

    cr->Send_AddCritter(cr);

    if (map) {
        // Send current critters
        for (auto visible_cr : cr->GetCrittersOnMap(CritterSeeType::WhoISee, CritterFindType::Any)) {
            if (same_map) {
                if (prev_cr->IsSeeCritter(visible_cr->GetId())) {
                    continue;
                }
            }

            cr->Send_AddCritter(visible_cr);
        }

        // Send current items on map
        for (auto item_id : cr->GetVisibleItems()) {
            if (same_map) {
                if (prev_cr->IsSeeItem(item_id)) {
                    continue;
                }
            }

            if (auto item {map->GetItem(item_id)}) {
                cr->Send_AddItemOnMap(item);
            }
        }
    }

    OnCritterSendInitialInfo.Fire(cr);

    if (map) {
        if (map->IsDestroyed() || map->GetCritter(cr->GetId()) != cr) {
            return;
        }
    }
    else {
        if (cr->GetParent()) {
            return;
        }
    }

    if (auto player {cr->GetPlayer()}) {
        if (player->GetViewMap()) {
            player->Send_ViewMap();
        }
    }

    cr->Send_PlaceToGameComplete();
    cr->Send_TimeSync();
}

void ServerEngine::Process_Handshake(ptr<Player> player)
{
    FO_TRACE_ZONE(Network);

    auto connection {player->HoldConnection()};
    string comp_version {};
    string metadata_version {};
    uint32_t updater_version {};
    string requested_binary_target {};

    // Net protocol
    {
        ServerConnection::InBufAccessor in_buf {connection};

        comp_version = in_buf->Read<string>();
        metadata_version = in_buf->Read<string>();
        updater_version = in_buf->Read<uint32_t>();
        requested_binary_target = in_buf->Read<string>();
    }

    bool compatibility_outdated {comp_version != Settings->Network.CompatibilityVersion};
    bool updater_outdated {updater_version != FO_UPDATER_VERSION};

    // The updater connects before it has any resources of its own, so an empty version means "nothing to
    // compare yet" - it still receives our version in the answer and verifies it once the sync is done
    bool metadata_outdated {!metadata_version.empty() && metadata_version != GetMetadataVersion()};

    player->Send_HandshakeAnswer(compatibility_outdated, updater_outdated, metadata_outdated, GetMetadataVersion());

    if (updater_outdated) {
        logging::write("Connected client {} has outdated updater version {}", connection->GetHost(), updater_version);
        connection->GracefulDisconnect();
        return;
    }

    // Script handlers and the log receive this name, so it has to be text like every other client string
    if (requested_binary_target.size() > ContentUpdateMaxBinaryTargetLength || requested_binary_target.find('\0') != string::npos || !strvex(requested_binary_target).is_valid_utf8()) {
        throw NetBufferException("Invalid binary target name in handshake", requested_binary_target.size());
    }

    shared_ptr<const vector<uint8_t>> update_desc_owner {};

    if (_updaterBackend) {
        auto updater_backend {make_ptr(&*_updaterBackend)};
        const uint64_t feedback_session_id {updater_backend->BeginContentUpdateFeedbackSession()};
        connection->SetContentUpdateFeedbackSessionId(feedback_session_id);
        const int64_t current_time {GameTime.GetSynchronizedTime().milliseconds()};
        vector<string> providers {updater_backend->GetContentUpdateProviders(requested_binary_target, current_time)};

        if (!providers.empty()) {
            (void)OnContentUpdateSourceSelect.Fire(player, requested_binary_target, providers);

            // A handler may end the player that connects
            if (player->IsDestroying()) {
                return;
            }
        }

        update_desc_owner = updater_backend->GetUpdateDescriptor(requested_binary_target, current_time, feedback_session_id, &providers);
    }

    const_span<uint8_t> update_desc = update_desc_owner ? const_span<uint8_t> {*update_desc_owner} : const_span<uint8_t> {};
    player->Send_InitData(update_desc);

    connection->MarkHandshakeComplete();
    connection->RegisterLoginProgress(nanotime::now());

    if (compatibility_outdated) {
        logging::write(logging::type::warning, "Connected client {} has outdated compatibility version {} for binary target {}", connection->GetHost(), comp_version, requested_binary_target);
    }
    else if (metadata_outdated) {
        logging::write(logging::type::warning, "Connected client {} runs metadata version {} while the server runs {} - its synced resources do not match this server", connection->GetHost(), metadata_version, GetMetadataVersion());
    }
    else {
        logging::write("Connected client {} for binary target {}", connection->GetHost(), requested_binary_target);
    }
}

void ServerEngine::Process_UnresolvedHash(ptr<ServerConnection> connection)
{
    ServerConnection::InBufAccessor in_buf {connection};

    auto hash {in_buf->Read<hstring::hash_t>()};

    in_buf.Unlock();

    RegisterClientReportedHash(connection, hash);
}

auto ServerEngine::FindServerTexts(string_view lang_name) const -> shared_ptr<const TextPack>
{
    for (const auto& [texts_lang_name, texts] : _serverTexts) {
        if (texts_lang_name == lang_name) {
            return texts;
        }
    }

    return nullptr;
}

// A client tells its language right after the handshake and on every change; what it was delivered comes again in
// that language once the connection's budget allows it
void ServerEngine::Process_SendLanguage(ptr<ServerConnection> connection)
{
    ServerConnection::InBufAccessor in_buf {connection};

    string lang_name {in_buf->Read<string>()};

    in_buf.Unlock();

    constexpr size_t max_lang_name_length {32};
    bool valid_lang_name {!lang_name.empty() && lang_name.length() <= max_lang_name_length && std::ranges::all_of(lang_name, [](char ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-'; })};

    if (!valid_lang_name) {
        throw ClientDataValidationException("Language name is empty, too long or has characters outside letters, digits, '_' and '-'", lang_name.length());
    }

    if (_serverTexts.empty()) {
        return;
    }

    connection->RequestLanguage(lang_name);
    ApplyLanguageChange(connection, nanotime::now());
}

// A change the budget holds back lands from ProcessConnection when its window allows. A language the server has no
// texts for reads the default one
void ServerEngine::ApplyLanguageChange(ptr<ServerConnection> connection, nanotime time)
{
    optional<string> lang_name {connection->TakeLanguageChange(time)};

    if (!lang_name.has_value()) {
        return;
    }

    shared_ptr<const TextPack> texts {FindServerTexts(*lang_name)};

    if (!texts) {
        logging::write(logging::type::warning, "Client {} reads language '{}' the server has no texts for, delivering '{}'", connection->GetHost(), *lang_name, Settings->Client.Language);
        texts = FindServerTexts(Settings->Client.Language);
    }

    ServerConnection::OutBufAccessor out_buf {connection, std::nullopt};
    out_buf->ChangeTexts(std::move(texts));
}

void ServerEngine::ProcessPendingUnresolvedHash(ptr<ServerConnection> connection)
{
    ServerConnection::InBufAccessor in_buf {connection};

    if (!in_buf->NeedProcess()) {
        return;
    }

    auto msg {in_buf->ReadMsg()};

    if (msg != NetMessage::UnresolvedHash) {
        return;
    }

    auto hash {in_buf->Read<hstring::hash_t>()};

    in_buf.Unlock();

    RegisterClientReportedHash(connection, hash);
}

// A client reports a hash it could not resolve. Only a hash this connection was sent is answered, so a peer cannot
// probe the server's strings; a report means a delivery missed its message, and the first few of a connection are logged
void ServerEngine::RegisterClientReportedHash(ptr<ServerConnection> connection, hstring::hash_t hash)
{
    FO_TRACE_ZONE(Network);

    if (hash == hstring::hash_t {}) {
        return;
    }

    // A peer chooses what it reports, so one connection may write only a few report warnings
    bool log_allowed {connection->TryRegisterHashReportLog()};

    if (!connection->IsHashKnownByPeer(hash)) {
        constexpr size_t max_logged_hashes {1000};
        bool log_report {};

        if (log_allowed) {
            scoped_lock locker {_reportedHashesLocker};

            log_report = _loggedUnsentHashes.size() < max_logged_hashes && _loggedUnsentHashes.emplace(hash).second;
        }

        if (log_report) {
            logging::write(logging::type::warning, "Client {} reported hash {} that the server never sent to it", connection->GetHost(), hash);
        }

        return;
    }

    hstring hstr {Hashes.resolve_hash(hash)};

    if (log_allowed) {
        logging::write(logging::type::warning, "Client {} could not resolve delivered hash {}: '{}'", connection->GetHost(), hash, hstr);
    }

    if (connection->IsHardDisconnected()) {
        return;
    }

    ServerConnection::OutBufAccessor out_buf {connection, NetMessage::HashList};
    out_buf->Write(numeric_cast<uint32_t>(1));
    out_buf->Write(string(hstr.as_str()));
}

void ServerEngine::Process_Ping(ptr<Player> player)
{
    auto connection {player->GetConnection()};
    ServerConnection::InBufAccessor in_buf {connection};

    bool answer {in_buf->Read<bool>()};
    auto sender_ms {in_buf->Read<int64_t>()};

    in_buf.Unlock();

    // Pings keep the link's usual transit current while the player stands still, so the first move after a stall
    // is measured against the link as it was, not against nothing
    connection->RegisterSenderTime(sender_ms, nanotime::now());

    if (answer) {
        connection->RegisterPingAnswer(nanotime::now());
    }
    else {
        player->Send_Ping(true);
    }
}

auto ServerEngine::LoginPlayerToNewRecord(ptr<Player> not_logged_in_player) -> ptr<Player>
{
    FO_TRACE_ZONE(Entity);

    FO_VERIFY_AND_THROW(!not_logged_in_player->GetLoggedIn(), "Unlogged player is already marked as logged in");

    RequirePlayerPreLogin(not_logged_in_player);

    auto player_holder {not_logged_in_player.hold_ref()};

    {
        scoped_lock locker {_notLoggedInPlayersLocker};

        vec_remove_unique_value(_notLoggedInPlayers, player_holder);
    }

    auto player {not_logged_in_player};
    bool inserted_player_record {false};

    scope_fail disconnect_on_error {[&]() noexcept {
        if (inserted_player_record) {
            safe_call([&] { DbStorage.Delete(PlayersCollectionName, player->GetId()); });
        }

        // A nested login that destroyed the player has already disconnected and unregistered it
        if (player->IsDestroyed()) {
            return;
        }

        safe_call([&] { player->SetLoggedIn(false); });
        safe_call([&] { player->GetConnection()->HardDisconnect(DisconnectReason::LoginFailed); });
        DestroyPlayer(player);
    }};

    EntityMngr.RegisterPlayer(player, ident_t {});

    // The name keeps the record non-empty when no persistent property differs from its default
    auto player_doc {PropertiesSerializer::SaveToDocument(player->GetProperties(), nullptr, Hashes, *this)};
    player_doc.Emplace(PropertiesSerializer::NAME_DOCUMENT_KEY, string(player->GetName()));
    DbStorage.Insert(PlayersCollectionName, player->GetId(), player_doc);
    inserted_player_record = true;

    player->SetLoggedIn(true);
    player->Send_LoginSuccess();

    EventResult login_result {OnPlayerLogin.Fire(player, nullptr)};
    FO_VERIFY_AND_THROW(!player->IsDestroyed(), "Player was destroyed during its login");

    if (login_result == Entity::EventResult::StopChain) {
        auto connection {player->HoldConnection()};
        player->Send_InfoMessage(EngineInfoMessage::NetLoginScriptFail);
        DbStorage.Delete(PlayersCollectionName, player->GetId());
        inserted_player_record = false;
        player->SetLoggedIn(false);
        DestroyPlayer(player);
        connection->GracefulDisconnect();
        disconnect_on_error.release();
        throw GenericException("New player login rejected by OnPlayerLogin");
    }

    OnPlayerLoggedIn(player, not_logged_in_player);

    return player;
}

auto ServerEngine::LoginPlayerToExistentRecord(ptr<Player> not_logged_in_player, ident_t player_id) -> ptr<Player>
{
    FO_TRACE_ZONE(Entity);

    FO_VERIFY_AND_THROW(!not_logged_in_player->GetLoggedIn(), "Unlogged player is already marked as logged in");
    FO_VERIFY_AND_THROW(player_id, "Missing required player id");

    RequirePlayerPreLogin(not_logged_in_player);

    auto player_holder {not_logged_in_player.hold_ref()};

    {
        scoped_lock locker {_notLoggedInPlayersLocker};

        vec_remove_unique_value(_notLoggedInPlayers, player_holder);
    }

    refcount_nptr<Player> player_ref {};
    nptr<Player> player {};
    bool reconnect_swapped {false};
    bool destroy_not_logged_in_after_login {false};

    scope_fail disconnect_on_error {[&]() noexcept {
        // A nested login that destroyed the unlogged player has already disconnected and unregistered it
        if (not_logged_in_player->IsDestroyed()) {
            return;
        }

        if (reconnect_swapped && player && !player->IsDestroyed()) {
            safe_call([&] { player->SwapConnection(not_logged_in_player); });
        }

        safe_call([&] { not_logged_in_player->SetLoggedIn(false); });
        safe_call([&] { not_logged_in_player->GetConnection()->HardDisconnect(DisconnectReason::LoginFailed); });
        DestroyPlayer(not_logged_in_player);
    }};

    // The guard above works with the player, so it gets to know the player only under the player's lock
    player_ref = EntityMngr.GetPlayer(player_id);
    ValidateEntityAccess(player_ref);
    EnsureEntitySynced(player_ref);
    player = player_ref;

    if (!player) {
        player = not_logged_in_player;
        FO_VERIFY_AND_THROW(player, "Player must resolve to the not-logged-in player when the stored record is absent");

        auto player_doc {DbStorage.Get(PlayersCollectionName, player_id)};

        if (player_doc.Empty()) {
            throw GenericException("Player data not found");
        }

        AnyData::Document updates {};
        (void)PropertiesSerializer::MigrateDocument(player->GetProperties()->GetRegistrar(), player_doc, &updates);

        if (!updates.Empty()) {
            DbStorage.UpdateFields(PlayersCollectionName, player_id, updates);
        }

        if (!PropertiesSerializer::LoadFromDocument(player->GetPropertiesForEdit(), player_doc, Hashes, *this)) {
            throw GenericException("Invalid player data");
        }

        // Restored before registration makes the player persistent, so reading the name back does not rewrite it
        if (player_doc.Contains(PropertiesSerializer::NAME_DOCUMENT_KEY)) {
            player->SetName(AnyData::ValueToString(player_doc[PropertiesSerializer::NAME_DOCUMENT_KEY]));
        }

        EntityMngr.RegisterPlayer(player, player_id);

        player->SetLoggedIn(true);
        player->Send_LoginSuccess();

        // The stored record restores into the same player object
        EventResult login_result {OnPlayerLogin.Fire(player, nullptr)};
        FO_VERIFY_AND_THROW(!not_logged_in_player->IsDestroyed(), "Player was destroyed during its login");

        if (login_result == Entity::EventResult::StopChain) {
            auto connection {player->HoldConnection()};
            player->Send_InfoMessage(EngineInfoMessage::NetLoginScriptFail);
            player->SetLoggedIn(false);
            DestroyPlayer(player);
            connection->GracefulDisconnect();
            disconnect_on_error.release();
            throw GenericException("Existing player login rejected by OnPlayerLogin");
        }
    }
    else {
        // The caller's cover is kept whole: login and initial-info delivery may need the controlled critter,
        // map, and location beyond both player entities

        // The logout of the player ends with its destruction, so the login has to be repeated after it
        if (player->IsDestroying() || player->IsLoggingOut()) {
            throw GenericException("Existing player is logging out and cannot reconnect", player_id);
        }

        FO_VERIFY_AND_THROW(!not_logged_in_player->IsDestroyed(), "NotLoggedIn player was destroyed before reconnect");

        // Kick previous
        player->SwapConnection(not_logged_in_player);
        reconnect_swapped = true;
        not_logged_in_player->GetConnection()->HardDisconnect(DisconnectReason::ReplacedByReconnect);
        player->Send_LoginSuccess();

        EventResult login_result {OnPlayerLogin.Fire(player, not_logged_in_player)};
        FO_VERIFY_AND_THROW(!player->IsDestroyed() && !not_logged_in_player->IsDestroyed(), "Player was destroyed during its reconnect");

        if (login_result == Entity::EventResult::StopChain) {
            auto connection {player->HoldConnection()};
            player->Send_InfoMessage(EngineInfoMessage::NetLoginScriptFail);
            player->SetLoggedIn(false);
            not_logged_in_player->SetLoggedIn(false);
            DestroyPlayer(not_logged_in_player);
            connection->GracefulDisconnect();
            disconnect_on_error.release();
            throw GenericException("Player reconnect rejected by OnPlayerLogin");
        }

        auto cr {player->GetControlledCritter()};

        if (cr) {
            ignore_unused(RequireCritterMapAccess(cr));
            SendCritterInitialInfo(cr, nullptr);
            FO_VERIFY_AND_THROW(!player->IsDestroyed() && !not_logged_in_player->IsDestroyed(), "Player was destroyed while its critter was being sent");
        }

        destroy_not_logged_in_after_login = true;
    }

    OnPlayerLoggedIn(player, not_logged_in_player);

    if (destroy_not_logged_in_after_login) {
        // Keep the displaced player alive until scheduling succeeds so scope_fail can still swap
        // the connection back if OnPlayerLoggedIn throws
        DestroyPlayer(not_logged_in_player);
        FO_VERIFY_AND_THROW(!player->IsDestroyed(), "Player was destroyed together with the login that it replaced");
    }

    disconnect_on_error.release();
    return player;
}

auto ServerEngine::LoginPlayerToTempSession(ptr<Player> not_logged_in_player) -> ptr<Player>
{
    FO_TRACE_ZONE(Entity);

    FO_VERIFY_AND_THROW(!not_logged_in_player->GetLoggedIn(), "Unlogged player is already marked as logged in");

    RequirePlayerPreLogin(not_logged_in_player);

    auto player_holder {not_logged_in_player.hold_ref()};

    {
        scoped_lock locker {_notLoggedInPlayersLocker};

        vec_remove_unique_value(_notLoggedInPlayers, player_holder);
    }

    ptr<Player> player {not_logged_in_player};

    scope_fail disconnect_on_error {[&]() noexcept {
        // A nested login that destroyed the player has already disconnected and unregistered it
        if (player->IsDestroyed()) {
            return;
        }

        safe_call([&] { player->SetLoggedIn(false); });
        safe_call([&] { player->GetConnection()->HardDisconnect(DisconnectReason::LoginFailed); });
        DestroyPlayer(player);
    }};

    EntityMngr.RegisterPlayer(player, ident_t {}, false);

    player->SetLoggedIn(true);
    player->Send_LoginSuccess();

    EventResult login_result {OnPlayerLogin.Fire(player, nullptr)};
    FO_VERIFY_AND_THROW(!player->IsDestroyed(), "Player was destroyed during its login");

    if (login_result == Entity::EventResult::StopChain) {
        auto connection {player->HoldConnection()};
        player->Send_InfoMessage(EngineInfoMessage::NetLoginScriptFail);
        player->SetLoggedIn(false);
        DestroyPlayer(player);
        connection->GracefulDisconnect();
        disconnect_on_error.release();
        throw GenericException("Temporary player login rejected by OnPlayerLogin");
    }

    OnPlayerLoggedIn(player, not_logged_in_player);

    return player;
}

// The only way for a player to end while the server runs, whether the player has logged in or not
void ServerEngine::DestroyPlayer(ptr<Player> player) noexcept
{
    FO_TRACE_ZONE(Entity);

    auto player_holder {player.hold_ref()};
    ignore_unused(player_holder);

    // Redundant calls
    if (player->IsDestroying() || player->IsDestroyed()) {
        return;
    }

    player->MarkAsDestroying();

    // A detachment that fails is reported here; a link that is still there stops the server in MarkAsDestroyed
    safe_call([&] { player->DetachCritter(); });
    player->ResetViewMap();
    safe_call([&] { UnloadInnerEntities(player); });
    player->MarkAsDestroyed();

    // A player gets an id when it is registered
    if (player->GetId()) {
        safe_call([&] { EntityMngr.UnregisterPlayer(player); });
    }
}

void ServerEngine::RequirePlayerPreLogin(ptr<Player> not_logged_in_player)
{
    FO_VERIFY_AND_THROW(!not_logged_in_player->IsDestroyed() && !not_logged_in_player->IsDestroying(), "Cannot admit a destroyed player");
    // A refused login destroys the player
    WorldChangeBan::VerifyInactive();

    auto player_holder {not_logged_in_player.hold_ref()};
    ignore_unused(player_holder);

    auto connection {not_logged_in_player->GetConnection()};
    FO_VERIFY_AND_THROW(!connection->IsHardDisconnected() && !connection->IsGracefulDisconnected(), "Cannot admit a disconnected player");
    EventResult pre_login_result {OnPlayerPreLogin.Fire(not_logged_in_player)};

    if (not_logged_in_player->IsDestroying()) {
        // Whoever ends the player does not know the list, and the job of the player stops as soon as it has ended
        {
            scoped_lock locker {_notLoggedInPlayersLocker};

            auto it {std::ranges::find(_notLoggedInPlayers, player_holder)};

            if (it != _notLoggedInPlayers.end()) {
                _notLoggedInPlayers.erase(it);
            }
        }

        if (not_logged_in_player->IsDestroyed()) {
            throw GenericException("Player destroyed during pre-login");
        }

        not_logged_in_player->GetConnection()->HardDisconnect(DisconnectReason::ScriptRequest);
        throw GenericException("Player is being destroyed during pre-login");
    }

    FO_VERIFY_AND_THROW(!not_logged_in_player->GetLoggedIn(), "Player logged in during pre-login");
    connection = not_logged_in_player->GetConnection();

    if (pre_login_result == EventResult::StopChain) {
        if (!connection->IsHardDisconnected() && !connection->IsGracefulDisconnected()) {
            not_logged_in_player->Send_InfoMessage(EngineInfoMessage::NetLoginScriptFail);
            connection->GracefulDisconnect();
        }

        throw GenericException("Player login rejected by OnPlayerPreLogin");
    }

    FO_VERIFY_AND_THROW(!connection->IsHardDisconnected() && !connection->IsGracefulDisconnected(), "Player disconnected during pre-login");
}

void ServerEngine::Process_Move(ptr<Player> player)
{
    FO_TRACE_ZONE(Map);

    auto connection {player->HoldConnection()};
    ServerConnection::InBufAccessor in_buf {connection};

    auto map_id {in_buf->Read<ident_t>()};
    auto cr_id {in_buf->Read<ident_t>()};
    auto speed {in_buf->Read<uint16_t>()};
    auto start_hex {in_buf->Read<mpos>()};

    auto steps_count {in_buf->Read<uint16_t>()};
    vector<mdir> steps {};
    steps.resize(steps_count);

    for (uint16_t i {0}; i < steps_count; i++) {
        steps[i] = mdir(in_buf->Read<hdir>());
    }

    auto control_steps_count {in_buf->Read<uint16_t>()};
    vector<uint16_t> control_steps {};
    control_steps.resize(control_steps_count);

    for (uint16_t i {0}; i < control_steps_count; i++) {
        control_steps[i] = in_buf->Read<uint16_t>();
    }

    auto end_hex_offset {in_buf->Read<ipos16>()};
    auto order_seq {in_buf->Read<uint32_t>()};
    auto known_refusals {in_buf->Read<uint32_t>()};
    float32_t lease_distance {in_buf->Read<float32_t>()};
    auto sender_ms {in_buf->Read<int64_t>()};

    in_buf.Unlock();

    timespan round_trip {connection->GetRoundTrip()};

    timespan late_time {connection->RegisterSenderTime(sender_ms, nanotime::now())};
    mpos client_start_hex {start_hex};
    ValidateInboundMoveLease(lease_distance, true);
    // The lease names progress in the player's path; a bridged or joined copy starts at a different distance
    vector<mdir> client_steps {lease_distance > 0.0f ? steps : vector<mdir> {}};
    vector<uint16_t> client_control_steps {lease_distance > 0.0f ? control_steps : vector<uint16_t> {}};
    auto map {EntityMngr.GetMap(map_id)};

    if (!map) {
        player->SetLastMoveOrder(order_seq);
        logging::write("Process_Move: map not found, player '{}', map_id {}, cr_id {}", player->GetName(), map_id, cr_id);
        return;
    }

    auto cr {EntityMngr.GetCritter(cr_id)};
    auto ctx {RequireCurrentSyncContext()};

    small_vector<ptr<ServerEntity>, 3> sync_entities {player, map};

    optional<PlayerMovementAuthority> authority {};

    if (cr) {
        sync_entities.emplace_back(cr);
        authority.emplace(MakePlayerMovementAuthority(player, cr, map));
    }

    ctx->SyncEntities(sync_entities);
    uint32_t previous_order_seq {player->GetLastMoveOrder()};
    player->SetLastMoveOrder(order_seq);

    // FO_LTA_KEEP: The checks below refuse this as well, but they would write a wrong reason into the log
    if (player->IsDestroyed() || map->IsDestroyed()) {
        return;
    }

    ValidateInboundMovePlan(map->GetSize(), start_hex, steps, control_steps, Settings->Movement.MaxPathFindLength);

    if (!cr) {
        logging::write("Process_Move: critter not found, player '{}', map '{}' ({}), cr_id {}", player->GetName(), map->GetName(), map_id, cr_id);
        return;
    }

    nptr<Critter> expected_cr {cr};

    // FO_LTA_KEEP: The check of the authority below refuses such a critter as well, but writes nothing into the log
    if (cr->IsDestroyed() || map->GetCritter(cr_id) != expected_cr) {
        logging::write("Process_Move: critter not found, player '{}', map '{}' ({}), cr_id {}", player->GetName(), map->GetName(), map_id, cr_id);
        return;
    }

    if (!CheckPlayerMovementAuthority(*authority)) {
        RefuseUnauthorizedOrder(*authority);
        return;
    }

    if (speed == 0) {
        logging::write("Process_Move: zero speed, player '{}', critter '{}' ({}) on map '{}'", player->GetName(), cr->GetName(), cr_id, map->GetName());
        RefusePlayerMovement(player, cr);
        return;
    }

    if (cr->GetIsAttached()) {
        logging::write("Process_Move: critter is attached, player '{}', critter '{}' ({}) on map '{}'", player->GetName(), cr->GetName(), cr_id, map->GetName());
        player->Send_Attachments(cr);
        RefusePlayerMovement(player, cr);
        return;
    }

    // The first order after the game has put the critter elsewhere starts from there; one that starts from another hex
    // was given before the player knew, and would lead the critter back
    if (cr->IsPlacedByGame() && start_hex != cr->GetHex()) {
        RefusePlayerMovement(player, cr);
        return;
    }

    cr->UnmarkPlacedByGame();

    uint64_t policy_moving_revision {cr->GetMovingRevision()};
    int32_t corrected_speed {speed};

    EventResult move_result {OnPlayerMoveCritter.Fire(player, cr, corrected_speed)};

    if (!IsPlayerMovementAuthorityCurrent(*authority)) {
        RefuseUnauthorizedOrder(*authority);
        return;
    }

    // The game has moved, stopped or placed the critter itself, and the player has been told so
    if (cr->GetMovingRevision() != policy_moving_revision || cr->IsPlacedByGame()) {
        return;
    }
    if (move_result == EventResult::StopChain || corrected_speed <= 0) {
        logging::write("Process_Move: move rejected by script, player '{}', critter '{}' ({}) on map '{}', speed {}", player->GetName(), cr->GetName(), cr_id, map->GetName(), speed);
        RefusePlayerMovement(player, cr);
        return;
    }

    // An order a stall held back was given that long ago, and the player has left the old way since
    nanotime current_time {GameTime.GetFrameTime()};
    timespan order_age {TakeOrderAge(connection, cr, late_time, current_time)};
    uint64_t stop_revision {cr->GetStopRevision()};

    // The critter's steps advance once a movement period, so between them its hex lags where its plan has it by then;
    // the plan is brought up to the order first, or a continuation that arrives in that lag bridges a step it need not
    if (cr->IsMoving()) {
        {
            // What comes of the old way here came before the order, and a client that has left that way passes it over
            player->SetLastMoveOrder(previous_order_seq);
            auto count_order {scope_exit([&player, order_seq]() noexcept { player->SetLastMoveOrder(order_seq); })};
            (void)ProcessCritterMovingBySteps(cr, map, current_time - order_age, false, [this, &authority] { return CheckPlayerMovementAuthority(*authority); });
        }

        if (!IsPlayerMovementAuthorityCurrent(*authority)) {
            RefuseUnauthorizedOrder(*authority);
            return;
        }

        // A blocked hex ends only the way the player has left. What the game does to the critter on it voids the order
        if (cr->GetStopRevision() != stop_revision) {
            RefusePlayerMovement(player, cr);
            return;
        }
    }

    auto cr_hex {cr->GetHex()};
    mpos server_hex {cr_hex};

    // The plan sets off from the place the critter had when it was ordered. The job may have walked the old plan past
    // that place, and a critter that came to it later than the order has only the time since then to make up
    auto old_route {cr->GetMovingOrFinished().try_hold_ref()};
    optional<MovingHexPlace> old_place {old_route ? old_route->EvaluateNearestHexPlace(cr_hex, old_route->GetElapsedTimeBefore(current_time, order_age)) : std::nullopt};
    timespan present_time {old_place.has_value() ? old_route->GetUnheldElapsedTime(current_time) - old_place->PlanTime : current_time - cr->GetStandingSince()};
    timespan catch_up_time {std::clamp(present_time, timespan::zero, order_age)};
    ipos16 start_hex_offset {old_place.has_value() && old_place->PlanTime < old_route->GetElapsedTime() ? old_place->HexOffset : cr->GetHexOffset()};
    size_t joined_steps {0};

    // A plan sent from where the client stood often arrives after the server's critter has walked on along the same way.
    // It is joined where the critter stands, unless the critter came there only after the order the player goes by
    if (cr_hex != start_hex && catch_up_time == order_age) {
        joined_steps = FindPathPrefixSteps(start_hex, steps, cr_hex, map->GetSize(), numeric_cast<size_t>(Settings->Movement.PlanJoinMaxSteps));

        if (joined_steps != 0 && joined_steps < steps.size()) {
            DropPathPrefix(steps, control_steps, joined_steps);
            start_hex = cr_hex;
        }
        else {
            joined_steps = 0;
        }
    }

    // The way to the start of the plan is told to nobody while it is walked, so when the order fails after all, the others
    // learn where it has brought the critter. What the game has done to the critter on that way it has told by itself
    uint64_t led_moving_revision {cr->GetMovingRevision()};

    auto leave_led_critter {[&] {
        if (cr->IsDestroying() || !IsEntityAccessValid(cr) || cr->GetMapId() != map_id || cr->GetHex() == server_hex || cr->GetMovingRevision() != led_moving_revision) {
            return;
        }

        if (cr->IsMoving()) {
            StopCritterMoving(cr, MovingState::Stopped, MovingStopNotice::Observers, player);
        }
        else {
            cr->StopMoving();
            cr->SendAndBroadcast(player, [&cr](ptr<Player> p) { p->Send_Moving(cr); });
        }
    }};
    auto refuse_order {[&] {
        leave_led_critter();
        RefuseUnauthorizedOrder(*authority);
    }};

    // The player already walked from where the server holds the critter to where this plan starts. Walked again as part
    // of the plan, that way costs the server its time once more, and it stays behind for the rest of the run
    PlanStartCatchUp start_catch_up {};

    if (cr_hex != start_hex) {
        start_catch_up = CatchUpCritterToPlanStart(cr, map, start_hex, numeric_cast<uint16_t>(corrected_speed), order_age, [this, &authority] { return CheckPlayerMovementAuthority(*authority); });

        if (!IsPlayerMovementAuthorityCurrent(*authority) || cr->GetStopRevision() != stop_revision) {
            refuse_order();
            return;
        }

        cr_hex = cr->GetHex();

        // The way its player had walked by the order brings the critter to where it was then
        if (start_catch_up.WalkedSteps != 0) {
            start_hex_offset = cr->GetHexOffset();
            catch_up_time = order_age;
        }
    }

    // Fix async errors
    size_t bridge_steps {0};
    bool path_corrected {false};

    if (cr_hex != start_hex) {
        auto find_result {MapMngr.FindPath(map, cr, cr_hex, start_hex, cr->GetMultihex(), 0)};

        if (find_result.Result != FindPathOutput::ResultType::Ok) {
            logging::write("Process_Move: async fix pathfinding failed, player '{}', critter '{}' ({}) on map '{}', server_hex ({},{}), client_hex ({},{})", player->GetName(), cr->GetName(), cr_id, map->GetName(), cr_hex.x, cr_hex.y, start_hex.x, start_hex.y);
            refuse_order();
            return;
        }

        // Control steps are 16-bit positions in the plan, so a plan the bridge makes longer than they address is
        // refused like one that cannot be bridged
        if (steps.size() + find_result.Steps.size() > std::numeric_limits<uint16_t>::max()) {
            logging::write("Process_Move: async fix bridge makes the plan too long, player '{}', critter '{}' ({}) on map '{}', steps {}, bridge {}", player->GetName(), cr->GetName(), cr_id, map->GetName(), steps.size(), find_result.Steps.size());
            refuse_order();
            return;
        }

        bridge_steps = find_result.Steps.size();

        // The player sees itself at the start of the plan already, so it is told of a longer way there. A held direction
        // leads round nothing: it starts anew from where the critter is
        constexpr size_t max_untold_bridge_steps {4};

        if (bridge_steps > max_untold_bridge_steps) {
            if (lease_distance > 0.0f) {
                logging::write("Process_Move: held direction starts out of the critter's reach, player '{}', critter '{}' ({}) on map '{}', server_hex ({},{}), client_hex ({},{}), bridge {}, claim_ms {}, late_ms {}, round_trip_ms {}", player->GetName(), cr->GetName(), cr_id, map->GetName(), server_hex.x, server_hex.y, start_hex.x, start_hex.y, bridge_steps, start_catch_up.ClaimTime.milliseconds(), late_time.milliseconds(), round_trip.milliseconds());
                refuse_order();
                return;
            }

            path_corrected = true;
        }

        // Insert part of path to beginning of whole path
        for (auto& control_step : control_steps) {
            control_step += numeric_cast<uint16_t>(find_result.Steps.size());
        }

        control_steps.insert(control_steps.begin(), find_result.ControlSteps.begin(), find_result.ControlSteps.end());
        steps.insert(steps.begin(), find_result.Steps.begin(), find_result.Steps.end());
    }

    // The divergence the client walked while the message travelled, logged past a threshold so the one-hex skew of an
    // ordinary chained move does not drown the live distribution
    int32_t bridge_report_hexes {Settings->ServerMovement.BridgeReportHexes};

    if (bridge_report_hexes > 0 && start_catch_up.WalkedSteps + bridge_steps >= numeric_cast<size_t>(bridge_report_hexes)) {
        logging::write("Process_Move: async fix bridged a client/server divergence, player '{}', critter '{}' ({}) on map '{}', server_hex ({},{}), client_hex ({},{}), bridge {}, caught_up {}, claim_ms {}, held_direction {}, late_ms {}, round_trip_ms {}", player->GetName(), cr->GetName(), cr_id, map->GetName(), server_hex.x, server_hex.y, start_hex.x, start_hex.y, start_catch_up.WalkedSteps + bridge_steps, start_catch_up.WalkedSteps, start_catch_up.ClaimTime.milliseconds(), lease_distance > 0.0f, late_time.milliseconds(), round_trip.milliseconds());
    }

    // Validate path: walk each step and check hex movability
    bool path_truncated {false};
    mpos end_hex {cr_hex};

    {
        int32_t multihex {cr->GetMultihex()};
        size_t valid_step_count {0};

        auto check_hex {[map](mpos h) -> HexBlockResult { return map->IsHexMovable(h) ? HexBlockResult::Passable : HexBlockResult::Blocked; }};

        for (const auto& step : steps) {
            auto next_hex {end_hex};

            if (!GeometryHelper::MoveHexByDir(next_hex, step, map->GetSize())) {
                break;
            }

            auto block {PathFinding::CheckHexWithMultihex(next_hex, step, multihex, map->GetSize(), check_hex)};

            if (block == HexBlockResult::Blocked) {
                break;
            }

            end_hex = next_hex;
            valid_step_count++;
        }

        if (valid_step_count == 0) {
            logging::write("Process_Move: all steps blocked, player '{}', critter '{}' ({}) on map '{}', hex ({},{}), multihex {}, total_steps {}", player->GetName(), cr->GetName(), cr_id, map->GetName(), cr_hex.x, cr_hex.y, multihex, steps.size());
            refuse_order();
            return;
        }

        if (valid_step_count < steps.size()) {
            steps.resize(valid_step_count);

            // Truncate control_steps to match shortened path
            while (!control_steps.empty() && control_steps.back() > valid_step_count) {
                control_steps.pop_back();
            }

            if (control_steps.empty() || control_steps.back() != numeric_cast<uint16_t>(valid_step_count)) {
                control_steps.push_back(numeric_cast<uint16_t>(valid_step_count));
            }

            path_truncated = true;
            path_corrected = true;
        }
    }

    // An end outside the last hex would make the plan shorter than the way the hexes of it are
    ipos16 inner_end_hex_offset {GeometryHelper::ClampHexOffset(end_hex, ipos32(end_hex_offset))};

    if (!path_truncated && inner_end_hex_offset != end_hex_offset) {
        logging::write("Process_Move: end offset leads out of its hex, player '{}', critter '{}' ({}) on map '{}', offset ({},{})", player->GetName(), cr->GetName(), cr_id, map->GetName(), end_hex_offset.x, end_hex_offset.y);
    }

    if (Settings->Movement.SyncTrace) {
        TraceMoveSync("move_req", strex("cr={} player={} client_start={},{} server_hex={},{} steps={} bridge={} caught_up={} claim_ms={} joined={} truncated={} speed={} late_ms={} catchup_ms={} rtt_ms={}", cr_id, player->GetName(), client_start_hex.x, client_start_hex.y, server_hex.x, server_hex.y, steps.size(), bridge_steps, start_catch_up.WalkedSteps, start_catch_up.ClaimTime.milliseconds(), joined_steps, path_truncated ? 1 : 0, corrected_speed, late_time.milliseconds(), catch_up_time.milliseconds(), round_trip.milliseconds()).strv());
    }

    auto server_moving {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), numeric_cast<uint16_t>(corrected_speed), steps, control_steps, current_time, timespan::zero, cr_hex, start_hex_offset, inner_end_hex_offset)};
    float32_t plan_distance_shift {0.0f};

    // A held direction runs on the server only as far as the player has confirmed holding it
    // A corrected path replaces the client's held plan; it must finish without renewals for that retired plan
    if (lease_distance > 0.0f && !client_steps.empty() && !path_truncated) {
        auto client_moving {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), numeric_cast<uint16_t>(corrected_speed), std::move(client_steps), std::move(client_control_steps), current_time, timespan::zero, client_start_hex, ipos16 {}, inner_end_hex_offset)};
        plan_distance_shift = server_moving->GetWholeDist() - client_moving->GetWholeDist();
        server_moving->SetLeaseTime(EvaluateMovementLeaseDuration(lease_distance + plan_distance_shift, numeric_cast<uint16_t>(corrected_speed)), current_time);
    }

    // The server then stands where the player does instead of replaying the way seconds late. The time is owed rather
    // than skipped, so every hex of it is entered with its checks, triggers and visibility
    server_moving->FastForward(catch_up_time);

    nptr<const Player> initiator {player};
    StartCritterMoving(cr, std::move(server_moving), initiator, order_seq, plan_distance_shift);

    // The game has learned of the start of the way and may have ended the critter with it
    if (player->IsDestroyed() || cr->IsDestroyed()) {
        return;
    }

    // A plan carried out as it was ordered needs no answer, unless the refusal of an order before it has made the player's
    // client drop it meanwhile
    if (path_corrected || known_refusals != player->GetMoveRefusals()) {
        player->Send_Moving(cr);
    }
    if (corrected_speed != numeric_cast<int32_t>(speed) && cr->IsMoving()) {
        player->Send_MovingSpeed(cr);
    }
}

// The player confirms holding a direction further: the plan it started under this number may run on to the new lease,
// and so may every other player's copy of it
void ServerEngine::Process_MoveLease(ptr<Player> player)
{
    FO_TRACE_ZONE(Map);

    auto connection {player->HoldConnection()};
    ServerConnection::InBufAccessor in_buf {connection};

    auto map_id {in_buf->Read<ident_t>()};
    auto cr_id {in_buf->Read<ident_t>()};
    auto plan_seq {in_buf->Read<uint32_t>()};
    float32_t lease_distance {in_buf->Read<float32_t>()};
    auto sender_ms {in_buf->Read<int64_t>()};

    in_buf.Unlock();

    timespan late_time {connection->RegisterSenderTime(sender_ms, nanotime::now())};
    ValidateInboundMoveLease(lease_distance, false);

    auto map {EntityMngr.GetMap(map_id)};
    auto cr {EntityMngr.GetCritter(cr_id)};

    if (!map || !cr) {
        return;
    }

    auto ctx {RequireCurrentSyncContext()};
    small_vector<ptr<ServerEntity>, 3> sync_entities {player, map, cr};
    PlayerMovementAuthority authority {MakePlayerMovementAuthority(player, cr, map)};

    ctx->SyncEntities(sync_entities);

    nptr<Critter> expected_cr {cr};
    auto expected_controller {player->GetControlledCritter().try_hold_ref()};

    if (!CheckPlayerMovementAuthority(authority)) {
        if (!cr->IsDestroyed() && cr->GetPlayerPlanMoving(plan_seq)) {
            RefuseUnauthorizedOrder(authority);
        }

        return;
    }

    auto moving {cr->GetPlayerPlanMoving(plan_seq).try_hold_ref()};

    if (!moving || !cr->IsPlayerMovementOwner(player)) {
        return;
    }

    // An attached controller is only a native candidate: scripts retain the same permission and speed authority
    // as for a fresh order. A renewal cannot carry a passenger past a driver-role change or a reentrant transfer
    if (expected_controller != expected_cr) {
        int32_t corrected_speed {moving->GetSpeed()};

        EventResult move_result {OnPlayerMoveCritter.Fire(player, cr, corrected_speed)};

        if (!IsPlayerMovementAuthorityCurrent(authority)) {
            return;
        }
        if (cr->GetPlayerPlanMoving(plan_seq) != moving.get()) {
            return;
        }
        if (move_result == EventResult::StopChain || corrected_speed <= 0) {
            RefusePlayerMovement(player, cr);
            return;
        }
        if (corrected_speed != moving->GetSpeed()) {
            uint16_t checked_speed {numeric_cast<uint16_t>(corrected_speed)};
            ChangeCritterMovingSpeed(cr, checked_speed);

            if (!IsPlayerMovementAuthorityCurrent(authority) || cr->GetPlayerPlanMoving(plan_seq) != moving.get()) {
                return;
            }
        }
    }

    // An authoritative finite correction has retired this plan's lease, including renewals already in transit
    if (moving->GetLeaseTime() == timespan::zero) {
        return;
    }

    timespan server_lease_time {EvaluateMovementLeaseDuration(lease_distance + cr->GetPlayerPlanDistanceShift(), moving->GetSpeed())};

    if (server_lease_time <= moving->GetLeaseTime()) {
        return;
    }

    // A renewal a stall held back finds the critter waiting at the old lease while the player walked on. The way to
    // that lease was walked in time, so the wait is all there is to make up
    timespan waited_time {moving->SetLeaseTime(server_lease_time, GameTime.GetFrameTime())};
    timespan catch_up_time {std::min({waited_time, late_time, timespan {std::chrono::milliseconds {Settings->Movement.LateCatchUpMaxMs}}})};

    if (catch_up_time > timespan::zero) {
        moving->FastForward(catch_up_time);
    }

    if (Settings->Movement.SyncTrace) {
        TraceMoveSync("lease_req", strex("cr={} revision={} seq={} lease_ms={} late_ms={} catchup_ms={} elapsed_ms={}", cr_id, cr->GetMovingRevision(), plan_seq, iround<int32_t>(server_lease_time.to_ms<float64_t>()), late_time.milliseconds(), catch_up_time.milliseconds(), iround<int32_t>(moving->GetElapsedTime().to_ms<float64_t>())).strv());
    }

    nptr<const Player> ignore_player {player};
    cr->SendAndBroadcast(ignore_player, [cr](ptr<Player> p) { p->Send_MovingLease(cr); });
}

void ServerEngine::Process_StopMove(ptr<Player> player)
{
    FO_TRACE_ZONE(Map);

    auto connection {player->HoldConnection()};
    ServerConnection::InBufAccessor in_buf {connection};

    auto map_id {in_buf->Read<ident_t>()};
    auto cr_id {in_buf->Read<ident_t>()};

    auto client_hex {in_buf->Read<mpos>()};
    auto client_hex_offset {in_buf->Read<ipos16>()};
    auto client_dir {in_buf->Read<mdir>()};
    auto order_seq {in_buf->Read<uint32_t>()};
    auto known_refusals {in_buf->Read<uint32_t>()};
    auto sender_ms {in_buf->Read<int64_t>()};

    in_buf.Unlock();

    timespan round_trip {connection->GetRoundTrip()};

    timespan late_time {connection->RegisterSenderTime(sender_ms, nanotime::now())};
    ValidateInboundDir(client_dir);

    auto map {EntityMngr.GetMap(map_id)};

    if (!map) {
        player->SetLastMoveOrder(order_seq);
        logging::write("Process_StopMove: map not found, player '{}', map_id {}, cr_id {}", player->GetName(), map_id, cr_id);
        return;
    }

    auto cr {EntityMngr.GetCritter(cr_id)};
    auto ctx {RequireCurrentSyncContext()};

    small_vector<ptr<ServerEntity>, 3> sync_entities {player, map};

    optional<PlayerMovementAuthority> authority {};

    if (cr) {
        sync_entities.emplace_back(cr);
        authority.emplace(MakePlayerMovementAuthority(player, cr, map));
    }

    ctx->SyncEntities(sync_entities);
    player->SetLastMoveOrder(order_seq);

    // FO_LTA_KEEP: The checks below refuse this as well, but they would write a wrong reason into the log
    if (player->IsDestroyed() || map->IsDestroyed()) {
        return;
    }

    if (!cr) {
        logging::write("Process_StopMove: critter not found, player '{}', map '{}' ({}), cr_id {}", player->GetName(), map->GetName(), map_id, cr_id);
        return;
    }

    auto expected_cr {cr};

    // FO_LTA_KEEP: The check of the authority below refuses such a critter as well, but writes nothing into the log
    if (cr->IsDestroyed() || map->GetCritter(cr_id) != expected_cr) {
        logging::write("Process_StopMove: critter not found, player '{}', map '{}' ({}), cr_id {}", player->GetName(), map->GetName(), map_id, cr_id);
        return;
    }

    if (!CheckPlayerMovementAuthority(*authority) || (cr->GetPlayerMovingPlayerId() != ident_t {} && !cr->IsPlayerMovementOwner(player))) {
        RefuseUnauthorizedOrder(*authority);
        return;
    }

    if (cr->GetIsAttached()) {
        logging::write("Process_StopMove: critter is attached, player '{}', critter '{}' ({}) on map '{}'", player->GetName(), cr->GetName(), cr_id, map->GetName());
        player->Send_Attachments(cr);
        RefusePlayerMovement(player, cr);
        return;
    }

    // A stop received after the player's plan ran out still names a point on that plan. Without either plan there is
    // nothing to stop, and only a difference is told
    if (!cr->IsMoving() && !cr->GetFinishedPlayerMoving()) {
        if (client_hex != cr->GetHex() || client_hex_offset != cr->GetHexOffset()) {
            player->Send_Moving(cr);
        }
        else if (client_dir != cr->GetDir()) {
            player->Send_Dir(cr);
        }

        return;
    }

    uint64_t policy_moving_revision {cr->GetMovingRevision()};
    int32_t zero_speed {0};

    EventResult move_result {OnPlayerMoveCritter.Fire(player, cr, zero_speed)};

    if (!IsPlayerMovementAuthorityCurrent(*authority)) {
        RefuseUnauthorizedOrder(*authority);
        return;
    }

    // The game has moved or stopped the critter itself, and the player has been told so
    if (cr->GetMovingRevision() != policy_moving_revision) {
        return;
    }
    if (move_result == EventResult::StopChain) {
        logging::write("Process_StopMove: stop rejected by script, player '{}', critter '{}' ({}) on map '{}'", player->GetName(), cr->GetName(), cr_id, map->GetName());
        RefusePlayerMovement(player, cr);
        return;
    }

    bool was_moving {cr->IsMoving()};
    refcount_nptr<MovingContext> stop_moving {(was_moving ? cr->GetMoving() : cr->GetFinishedPlayerMoving()).try_hold_ref()};

    if (!stop_moving) {
        player->Send_Moving(cr);
        return;
    }

    uint64_t stop_moving_revision {cr->GetMovingRevision()};
    mpos stop_server_hex {cr->GetHex()};
    nanotime current_time {GameTime.GetFrameTime()};
    timespan stop_age {TakeOrderAge(connection, cr, late_time, current_time)};

    if (!was_moving) {
        cr->StopMoving();
    }

    ReportedMovePlace reported_place {TakeReportedPlace(cr, map, stop_moving, client_hex, client_hex_offset, stop_age, current_time)};
    bool stop_position_reconciled {};

    if (reported_place.Accepted) {
        stop_position_reconciled = ReconcileCritterStopPosition("Process_StopMove", player, cr, map, stop_moving, reported_place, client_dir, [this, &authority] { return CheckPlayerMovementAuthority(*authority); });
    }
    else {
        logging::write("Process_StopMove: stop is out of the critter's reach, player '{}', critter '{}' ({}) on map '{}', server_hex ({},{}), client_hex ({},{}), claim_ms {}, late_ms {}, round_trip_ms {}", player->GetName(), cr->GetName(), cr_id, map->GetName(), stop_server_hex.x, stop_server_hex.y, client_hex.x, client_hex.y, reported_place.ClaimTime.milliseconds(), late_time.milliseconds(), round_trip.milliseconds());
    }

    if (Settings->Movement.SyncTrace && !cr->IsDestroyed()) {
        mpos reconciled_hex {cr->GetHex()};

        TraceMoveSync("stopmove_req", strex("cr={} client_hex={},{} server_hex={},{} reconciled={} final_hex={},{} after_end={} claim_ms={} accepted={} late_ms={} rtt_ms={}", cr_id, client_hex.x, client_hex.y, stop_server_hex.x, stop_server_hex.y, stop_position_reconciled ? 1 : 0, reconciled_hex.x, reconciled_hex.y, was_moving ? 0 : 1, reported_place.ClaimTime.milliseconds(), reported_place.Accepted ? 1 : 0, late_time.milliseconds(), round_trip.milliseconds()).strv());
    }

    if (!IsPlayerMovementAuthorityCurrent(*authority)) {
        // The stop has brought the critter some way already; a plan still under way is stopped by its own job
        if (!cr->IsDestroying() && IsEntityAccessValid(cr) && !cr->IsMoving()) {
            cr->SendAndBroadcast_Moving();
        }

        return;
    }
    if (cr->IsMoving() != was_moving || cr->GetMovingRevision() != stop_moving_revision) {
        player->Send_Moving(cr);
        return;
    }

    // The player already stands where it stopped, unless the refusal of an order before the stop has moved it since
    nptr<const Player> ignore_player {known_refusals != player->GetMoveRefusals() ? nptr<const Player> {} : nptr<const Player> {player}};

    // Nothing is left to stop after a finished plan: the others learn where the critter now stands
    if (!was_moving) {
        if (stop_position_reconciled) {
            cr->SetStandingSince(current_time - std::max(stop_moving->GetUnheldElapsedTime(current_time) - reported_place.PlanTime, timespan::zero));
        }
        else {
            ignore_player = nullptr;
        }

        cr->SendAndBroadcast(ignore_player, [cr](ptr<Player> p) { p->Send_Moving(cr); });
        return;
    }

    if (!stop_position_reconciled) {
        StopCritterMoving(cr);
        return;
    }

    stop_moving->SetElapsedTime(std::min(reported_place.PlanTime, stop_moving->GetWholeTime()));
    StopCritterMoving(cr, MovingState::Stopped, MovingStopNotice::Observers, ignore_player);
}

void ServerEngine::Process_MoveFinished(ptr<Player> player)
{
    FO_TRACE_ZONE(Map);

    auto connection {player->HoldConnection()};
    ServerConnection::InBufAccessor in_buf {connection};

    auto map_id {in_buf->Read<ident_t>()};
    auto cr_id {in_buf->Read<ident_t>()};
    auto reported_end_hex {in_buf->Read<mpos>()};

    auto client_hex {in_buf->Read<mpos>()};
    auto client_hex_offset {in_buf->Read<ipos16>()};
    auto client_dir {in_buf->Read<mdir>()};

    in_buf.Unlock();

    ValidateInboundDir(client_dir);
    timespan round_trip {connection->GetRoundTrip()};

    auto map {EntityMngr.GetMap(map_id)};

    if (!map) {
        return;
    }

    auto cr {EntityMngr.GetCritter(cr_id)};
    auto ctx {RequireCurrentSyncContext()};

    small_vector<ptr<ServerEntity>, 3> sync_entities {player, map};

    optional<PlayerMovementAuthority> authority {};

    if (cr) {
        sync_entities.emplace_back(cr);
        authority.emplace(MakePlayerMovementAuthority(player, cr, map));
    }

    ctx->SyncEntities(sync_entities);

    if (!cr) {
        return;
    }

    nptr<Critter> expected_cr {cr};
    auto expected_controller {player->GetControlledCritter().try_hold_ref()};

    if (!CheckPlayerMovementAuthority(*authority) || !cr->IsPlayerMovementOwner(player)) {
        return;
    }

    int64_t trace_remaining_ms {-1};
    int64_t trace_allowed_ms {-1};
    int64_t trace_claim_ms {-1};

    // Every exit past this point is an outcome the analysis tooling counts, so each one says which it was
    auto trace_finish {[&](string_view outcome) {
        if (!Settings->Movement.SyncTrace || cr->IsDestroyed()) {
            return;
        }

        mpos server_hex {cr->GetHex()};

        TraceMoveSync("finish_req", strex("cr={} reported_end={},{} client_hex={},{} server_hex={},{} remaining_ms={} allowed_ms={} claim_ms={} rtt_ms={} outcome={}", cr_id, reported_end_hex.x, reported_end_hex.y, client_hex.x, client_hex.y, server_hex.x, server_hex.y, trace_remaining_ms, trace_allowed_ms, trace_claim_ms, round_trip.milliseconds(), outcome).strv());
    }};

    // Walking does not turn a player's critter here, so only this report says how it faces at the end of the way it names,
    // even when the server does not take the critter to that end yet
    auto take_facing {[&] {
        if (cr->GetDir() != client_dir) {
            (void)TurnCritterByPlayer("Process_MoveFinished", *authority, client_dir);
        }
    }};

    if (cr->GetIsAttached()) {
        trace_finish("attached");
        return;
    }

    // The server having finished first is the normal outcome rather than a divergence: nothing is left to
    // reconcile, and answering here would snap a client that is already in the right place
    if (!cr->IsMoving()) {
        trace_finish("not_moving");

        auto finished_moving {cr->GetFinishedPlayerMoving()};

        if (finished_moving && finished_moving->GetEndHex() == reported_end_hex && cr->GetHex() == client_hex) {
            take_facing();
        }

        return;
    }

    auto moving {cr->GetMoving().try_hold_ref()};
    FO_VERIFY_AND_THROW(moving, "Missing active movement state");

    // The initiator never receives its own CritterMove and has no movement id to echo, so a report names its plan by
    // the end hex; one naming another plan is dropped and the movement plays out on its own
    if (moving->GetEndHex() != reported_end_hex) {
        trace_finish("stale_plan");
        return;
    }

    nanotime current_time {GameTime.GetFrameTime()};
    timespan remaining_time {moving->GetWholeTime() - moving->GetRuntimeElapsedTime(current_time)};

    // A client may fast-forward only what transport plausibly cost it: half the measured round trip, capped, plus the
    // movement job period by which the server's own arrival can lag; a larger claim is refused
    int64_t allowed_catch_up_ms {std::min<int64_t>(round_trip.milliseconds() / 2, Settings->ServerMovement.FinishCatchUpMaxMs) + Settings->ServerMovement.UpdatePeriodMs};

    trace_remaining_ms = iround<int64_t>(remaining_time.to_ms<float64_t>());
    trace_allowed_ms = allowed_catch_up_ms;

    if (remaining_time > timespan {std::chrono::milliseconds {allowed_catch_up_ms}}) {
        logging::write("Process_MoveFinished: arrival reported too early, player '{}', critter '{}' ({}) on map '{}', remaining_ms {}, allowed_ms {}, round_trip_ms {}", player->GetName(), cr->GetName(), cr_id, map->GetName(), iround<int64_t>(remaining_time.to_ms<float64_t>()), allowed_catch_up_ms, round_trip.milliseconds());
        trace_finish("too_early");
        take_facing();
        return;
    }

    // One early arrival is transit, but a run of them would outrun the critter's speed, so what each is ahead by adds up
    ReportedMovePlace reported_place {TakeReportedPlace(cr, map, moving, client_hex, client_hex_offset, timespan::zero, current_time)};
    trace_claim_ms = reported_place.ClaimTime.milliseconds();

    if (!reported_place.Accepted) {
        logging::write("Process_MoveFinished: arrival is out of the critter's reach, player '{}', critter '{}' ({}) on map '{}', claim_ms {}, remaining_ms {}, round_trip_ms {}", player->GetName(), cr->GetName(), cr_id, map->GetName(), trace_claim_ms, trace_remaining_ms, round_trip.milliseconds());
        trace_finish("over_allowance");
        take_facing();
        return;
    }

    uint64_t reported_moving_revision {cr->GetMovingRevision()};

    if (expected_controller != expected_cr) {
        int32_t stop_speed {0};
        EventResult move_result {OnPlayerMoveCritter.Fire(player, cr, stop_speed)};

        if (!IsPlayerMovementAuthorityCurrent(*authority)) {
            trace_finish("invalidated");
            return;
        }
        if (!cr->IsMoving() || cr->GetMovingRevision() != reported_moving_revision) {
            trace_finish("superseded");
            return;
        }
        if (move_result == EventResult::StopChain) {
            trace_finish("rejected");
            RefusePlayerMovement(player, cr);
            return;
        }
    }

    bool position_reconciled {ReconcileCritterStopPosition("Process_MoveFinished", player, cr, map, moving, reported_place, client_dir, [this, &authority] { return CheckPlayerMovementAuthority(*authority); })};

    if (!IsPlayerMovementAuthorityCurrent(*authority)) {
        trace_finish("invalidated");
        return;
    }
    if (!cr->IsMoving() || cr->GetMovingRevision() != reported_moving_revision) {
        trace_finish("superseded");
        return;
    }

    if (!position_reconciled) {
        trace_finish("reconcile_failed");
        StopCritterMoving(cr);
        return;
    }

    auto reconciled_moving {cr->GetMoving()};
    FO_VERIFY_AND_THROW(reconciled_moving, "Missing active movement state");

    trace_finish("accepted");

    // Observers walk the same plan and reach its end by themselves, so a position broadcast is owed only when
    // the reconciled hex is not the one the plan ends on
    if (cr->GetHex() == reconciled_moving->GetEndHex()) {
        StopCritterMoving(cr, MovingState::Success, MovingStopNotice::None);
    }
    else {
        StopCritterMoving(cr, MovingState::Success);
    }
}

void ServerEngine::Process_Dir(ptr<Player> player)
{
    FO_TRACE_ZONE(Map);

    auto connection {player->HoldConnection()};
    ServerConnection::InBufAccessor in_buf {connection};

    auto map_id {in_buf->Read<ident_t>()};
    auto cr_id {in_buf->Read<ident_t>()};
    auto dir {in_buf->Read<mdir>()};

    in_buf.Unlock();

    ValidateInboundDir(dir);

    auto map {EntityMngr.GetMap(map_id)};

    if (!map) {
        logging::write("Process_Dir: map not found, player '{}', map_id {}, cr_id {}", player->GetName(), map_id, cr_id);
        return;
    }

    auto cr {EntityMngr.GetCritter(cr_id)};
    auto ctx {RequireCurrentSyncContext()};

    small_vector<ptr<ServerEntity>, 3> sync_entities {player, map};

    optional<PlayerMovementAuthority> authority {};

    if (cr) {
        sync_entities.emplace_back(cr);
        authority.emplace(MakePlayerMovementAuthority(player, cr, map));
    }

    ctx->SyncEntities(sync_entities);

    // FO_LTA_KEEP: The checks below refuse this as well, but they would write a wrong reason into the log
    if (player->IsDestroyed() || map->IsDestroyed()) {
        return;
    }

    if (!cr) {
        logging::write("Process_Dir: critter not found, player '{}', map '{}' ({}), cr_id {}", player->GetName(), map->GetName(), map_id, cr_id);
        return;
    }

    auto expected_cr {cr};

    // FO_LTA_KEEP: The check of the authority below refuses such a critter as well, but writes nothing into the log
    if (cr->IsDestroyed() || map->GetCritter(cr_id) != expected_cr) {
        logging::write("Process_Dir: critter not found, player '{}', map '{}' ({}), cr_id {}", player->GetName(), map->GetName(), map_id, cr_id);
        return;
    }

    if (!CheckPlayerMovementAuthority(*authority)) {
        return;
    }

    if (TurnCritterByPlayer("Process_Dir", *authority, dir)) {
        cr->SendAndBroadcast(player, [cr](ptr<Player> p) { p->Send_Dir(cr); });
    }
}

void ServerEngine::Process_Property(ptr<Player> player)
{
    FO_TRACE_ZONE(Entity);

    auto connection {player->HoldConnection()};
    ServerConnection::InBufAccessor in_buf {connection};

    refcount_nptr<Critter> controlled_cr {player->GetControlledCritter().try_hold_ref()};

    auto data_size {in_buf->Read<uint32_t>()};

    if (Settings->ServerNetwork.MaxPropertyDataSize != 0 && data_size > numeric_cast<uint32_t>(Settings->ServerNetwork.MaxPropertyDataSize)) {
        throw ClientDataValidationException("Property data exceeds the configured limit", data_size, Settings->ServerNetwork.MaxPropertyDataSize);
    }

    auto type {in_buf->Read<NetProperty>()};

    ident_t cr_id {};
    ident_t item_id {};

    switch (type) {
    case NetProperty::CritterItem:
        cr_id = in_buf->Read<ident_t>();
        item_id = in_buf->Read<ident_t>();
        break;
    case NetProperty::Critter:
        cr_id = in_buf->Read<ident_t>();
        break;
    case NetProperty::MapItem:
        item_id = in_buf->Read<ident_t>();
        break;
    case NetProperty::ChosenItem:
        item_id = in_buf->Read<ident_t>();
        break;
    default:
        break;
    }

    auto property_index {in_buf->Read<uint16_t>()};

    PropertyRawData prop_data {};
    in_buf->Pop(prop_data.Alloc(data_size), data_size);

    in_buf.Unlock();

    bool is_public {false};
    nptr<const PropertyRegistrar> registrar {};
    nptr<const Property> prop {};
    nptr<Entity> entity {};
    refcount_nptr<Critter> target_cr {};
    refcount_nptr<Item> target_item {};
    refcount_nptr<Map> target_map {};
    refcount_nptr<Location> target_location {};
    auto get_property {[](nptr<const PropertyRegistrar> registrar_, uint16_t property_index_) -> nptr<const Property> {
        FO_VERIFY_AND_THROW(registrar_, "Missing property registrar");
        return registrar_->GetPropertyByIndex(numeric_cast<int32_t>(property_index_));
    }};

    switch (type) {
    case NetProperty::Game:
        is_public = true;
        registrar = GetPropertyRegistrar(GameProperties::ENTITY_TYPE_NAME);
        entity = this;

        break;
    case NetProperty::Player:
        registrar = GetPropertyRegistrar(PlayerProperties::ENTITY_TYPE_NAME);
        entity = player;

        break;
    case NetProperty::Critter:
        is_public = true;
        registrar = GetPropertyRegistrar(CritterProperties::ENTITY_TYPE_NAME);
        target_cr = EntityMngr.GetCritter(cr_id);

        break;
    case NetProperty::Chosen:
        registrar = GetPropertyRegistrar(CritterProperties::ENTITY_TYPE_NAME);
        target_cr = controlled_cr;

        break;
    case NetProperty::MapItem:
        is_public = true;
        registrar = GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME);
        target_item = EntityMngr.GetItem(item_id);

        break;
    case NetProperty::CritterItem:
        is_public = true;
        registrar = GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME);
        target_cr = EntityMngr.GetCritter(cr_id);
        target_item = EntityMngr.GetItem(item_id);

        break;
    case NetProperty::ChosenItem:
        registrar = GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME);
        target_cr = controlled_cr;
        target_item = EntityMngr.GetItem(item_id);

        break;
    case NetProperty::Map:
        is_public = true;
        registrar = GetPropertyRegistrar(MapProperties::ENTITY_TYPE_NAME);
        target_cr = controlled_cr;

        break;
    case NetProperty::Location:
        is_public = true;
        registrar = GetPropertyRegistrar(LocationProperties::ENTITY_TYPE_NAME);
        target_cr = controlled_cr;

        break;
    default:
        break;
    }

    if (registrar) {
        prop = get_property(registrar, property_index);
    }

    if (!prop) {
        throw ClientDataValidationException("Unknown property index", player->GetName(), type, property_index);
    }

    if (prop->IsDisabled()) {
        throw ClientDataValidationException("Property is disabled", prop->GetName(), player->GetName(), type);
    }
    if (prop->IsVirtual()) {
        throw ClientDataValidationException("Property is virtual", prop->GetName(), player->GetName(), type);
    }

    if (is_public && !prop->IsPublicSync()) {
        throw ClientDataValidationException("Property is not public sync", prop->GetName(), player->GetName(), type);
    }
    if (!is_public && !prop->IsSynced()) {
        throw ClientDataValidationException("Property is not synced", prop->GetName(), player->GetName(), type);
    }
    if (!prop->IsModifiableByClient() && !prop->IsModifiableByAnyClient()) {
        throw ClientDataValidationException("Property is not modifiable by client", prop->GetName(), player->GetName(), type);
    }
    if (is_public && !prop->IsModifiableByAnyClient()) {
        throw ClientDataValidationException("Property is public but not modifiable by any client", prop->GetName(), player->GetName(), type);
    }

    auto log_stale_update {[&]() { logging::write(logging::type::info, "Process_Property: stale entity update ignored, player '{}', type {}, property '{}' ({}), cr_id {}, item_id {}", player->GetName(), type, prop->GetName(), property_index, cr_id, item_id); }};
    auto is_unavailable {[](nptr<const ServerEntity> target) noexcept -> bool { return !target || target->IsDestroying(); }};
    auto player_is_unavailable {[&]() noexcept -> bool { return player->IsDestroying(); }};
    auto ctx {RequireCurrentSyncContext()};

    switch (type) {
    case NetProperty::Game:
        break;
    case NetProperty::Player:
        if (player_is_unavailable()) {
            return;
        }

        break;
    case NetProperty::Critter:
    case NetProperty::Chosen: {
        if (!target_cr) {
            log_stale_update();
            return;
        }

        ctx->SyncEntities(small_vector<ptr<ServerEntity>, 4> {player, target_cr.as_ptr()});

        bool chosen {type == NetProperty::Chosen};

        if (player_is_unavailable() || is_unavailable(target_cr) || (!chosen && target_cr->GetId() != cr_id) || (chosen && player->GetControlledCritter() != target_cr.get())) {
            log_stale_update();
            return;
        }

        target_map = target_cr->GetParent<Map>();

        if (target_map) {
            // FO_LTA_KEEP: The new value needs only its entity; the map is for the scripts that react to it
            ctx->SyncEntities(small_vector<ptr<ServerEntity>, 4> {player, target_cr.as_ptr(), target_map.as_ptr()});

            if (player_is_unavailable() || is_unavailable(target_cr) || is_unavailable(target_map) || (!chosen && target_cr->GetId() != cr_id) || (chosen && player->GetControlledCritter() != target_cr.get()) || target_cr->GetParent<Map>() != target_map) {
                log_stale_update();
                return;
            }
        }

        entity = target_cr;
    } break;
    case NetProperty::MapItem:
        if (!target_item) {
            log_stale_update();
            return;
        }

        // FO_LTA_KEEP: The map is read under this lock; the next request has the map too, and everything is checked after it
        ctx->SyncEntities(small_vector<ptr<ServerEntity>, 4> {player, target_item.as_ptr()});

        if (player_is_unavailable() || is_unavailable(target_item) || target_item->GetId() != item_id) {
            log_stale_update();
            return;
        }

        target_map = target_item->GetParent<Map>();

        if (!target_map) {
            log_stale_update();
            return;
        }

        ctx->SyncEntities(small_vector<ptr<ServerEntity>, 4> {player, target_item.as_ptr(), target_map.as_ptr()});

        if (player_is_unavailable() || is_unavailable(target_item) || is_unavailable(target_map) || target_item->GetId() != item_id || target_item->GetHidden() || target_item->GetOwnership() != ItemOwnership::MapHex || target_item->GetMapId() != target_map->GetId() || target_item->GetParent<Map>() != target_map || target_map->GetItem(item_id) != target_item.get()) {
            log_stale_update();
            return;
        }

        entity = target_item;
        break;
    case NetProperty::CritterItem:
    case NetProperty::ChosenItem: {
        if (!target_cr || !target_item) {
            log_stale_update();
            return;
        }

        ctx->SyncEntities(small_vector<ptr<ServerEntity>, 4> {player, target_cr.as_ptr(), target_item.as_ptr()});

        bool chosen {type == NetProperty::ChosenItem};

        if (player_is_unavailable() || is_unavailable(target_cr) || is_unavailable(target_item) || target_item->GetId() != item_id || (!chosen && target_cr->GetId() != cr_id) || (chosen && player->GetControlledCritter() != target_cr.get())) {
            log_stale_update();
            return;
        }

        target_map = target_cr->GetParent<Map>();

        if (target_map) {
            // FO_LTA_KEEP: The item and its critter are locked already; the map is for the scripts that react to the new value
            ctx->SyncEntities(small_vector<ptr<ServerEntity>, 4> {player, target_cr.as_ptr(), target_item.as_ptr(), target_map.as_ptr()});
        }

        if (player_is_unavailable() || is_unavailable(target_cr) || is_unavailable(target_item) || (target_map && is_unavailable(target_map)) || target_item->GetId() != item_id || (!chosen && target_cr->GetId() != cr_id) || (chosen && player->GetControlledCritter() != target_cr.get()) || target_item->GetHidden() || target_item->GetOwnership() != ItemOwnership::CritterInventory || target_item->GetCritterId() != target_cr->GetId() || target_item->GetParent<Critter>() != target_cr || target_cr->GetInvItem(item_id) != target_item.get() || (target_map && target_cr->GetParent<Map>() != target_map)) {
            log_stale_update();
            return;
        }

        entity = target_item;
    } break;
    case NetProperty::Map:
    case NetProperty::Location: {
        if (!target_cr) {
            log_stale_update();
            return;
        }

        // Whoever holds a player holds its critter as well
        target_map = target_cr->GetParent<Map>();

        if (!target_map) {
            log_stale_update();
            return;
        }

        ctx->SyncEntities(small_vector<ptr<ServerEntity>, 4> {player, target_cr.as_ptr(), target_map.as_ptr()});

        if (player_is_unavailable() || is_unavailable(target_cr) || is_unavailable(target_map) || player->GetControlledCritter() != target_cr.get() || target_cr->GetParent<Map>() != target_map) {
            log_stale_update();
            return;
        }

        if (type == NetProperty::Map) {
            entity = target_map;
            break;
        }

        target_location = target_map->GetLocation().try_hold_ref();

        if (!target_location) {
            log_stale_update();
            return;
        }

        ctx->SyncEntities(small_vector<ptr<ServerEntity>, 4> {player, target_cr.as_ptr(), target_map.as_ptr(), target_location.as_ptr()});

        if (player_is_unavailable() || is_unavailable(target_cr) || is_unavailable(target_map) || is_unavailable(target_location) || player->GetControlledCritter() != target_cr.get() || target_cr->GetParent<Map>() != target_map || target_map->GetLocation() != target_location.get() || target_map->GetParent<Location>() != target_location) {
            log_stale_update();
            return;
        }

        entity = target_location;
    } break;
    default:
        FO_UNREACHABLE_PLACE();
    }

    FO_VERIFY_AND_THROW(entity, "Missing synchronized property target");

    try {
        ValidateInboundPropertyData(prop, {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()}, *this);
    }
    catch (const ClientDataValidationException& ex) {
        logging::write("Process_Property: property '{}' validation failed ({}), player '{}', type {}, entity '{}'", prop->GetName(), ex.what(), player->GetName(), type, entity->GetName());
        throw;
    }

    {
        // Server entities are covered by the SyncContext above; this separate lock protects singleton-backed entities
        entity->LockForPropertyAccess();
        auto unlock {scope_exit([entity]() mutable noexcept { entity->UnlockForPropertyAccess(); })};

        // Reset before the unlock, or the player would miss a change that another thread makes right after it
        player->SetIgnoreSendEntityProperty(entity, prop);
        auto revert_send_ignore {scope_exit([player]() mutable noexcept { player->SetIgnoreSendEntityProperty(nullptr, nullptr); })};

        entity->SetValueFromData(prop, prop_data);
    }
}

void ServerEngine::OnSaveEntityValue(ptr<Entity> entity, ptr<const Property> prop)
{
    auto server_entity {entity.dyn_cast<ServerEntity>()};

    ident_t entry_id {};

    if (server_entity) {
        if (!server_entity->IsPersistent()) {
            return;
        }

        // An unloading entity keeps its record, so what scripts change in it is still saved
        if (server_entity->IsDestroying() && !server_entity->IsUnloading()) {
            return;
        }

        entry_id = server_entity->GetId();

        if (!entry_id) {
            return;
        }
    }
    else {
        entry_id = ident_t {1};
    }

    auto value {PropertiesSerializer::SavePropertyToValue(entity->GetProperties(), prop, Hashes, *this)};

    hstring collection_name {};

    if (server_entity) {
        collection_name = server_entity->GetTypeNamePlural();
    }
    else {
        collection_name = entity->GetTypeName();
    }

    DbStorage.Update(collection_name, entry_id, prop->GetName(), value);
}

void ServerEngine::OnSaveSynchronizedTime(ptr<Entity> entity, ptr<const Property> prop)
{
    // Throttles DB writes by persisting `live + lead`, so the stored value carries headroom and the next write
    // waits until live crosses it; init-phase sets and the explicit flush write through
    FO_VERIFY_AND_THROW(entity == this, "Synchronized time post-setter received an entity different from the server engine", string_view {prop->GetName()}, entity->GetTypeName(), entity->GetId());
    FO_VERIFY_AND_THROW(prop == GetPropertySynchronizedTime(), "Synchronized time post-setter received a different property", string_view {prop->GetName()}, GetPropertySynchronizedTime()->GetName());

    // The writer of the property holds this lock already, and it is recursive
    LockForPropertyAccess();
    auto unlock {scope_exit([this]() noexcept { UnlockForPropertyAccess(); })};

    if (!GameTime.IsTimeSynchronized()) {
        // Init / external pin path: persist the exact property value
        auto value {PropertiesSerializer::SavePropertyToValue(entity->GetProperties(), prop, Hashes, *this)};
        DbStorage.Update(entity->GetTypeName(), ident_t {1}, prop->GetName(), value);
        return;
    }

    synctime time {GameTime.GetSynchronizedTime()};

    if (time < _persistedSyncTimeMark) {
        return;
    }

    _persistedSyncTimeMark = time + SyncTimePersistLead;
    auto ahead_value {AnyData::Value {numeric_cast<int64_t>(_persistedSyncTimeMark.milliseconds())}};
    DbStorage.Update(entity->GetTypeName(), ident_t {1}, prop->GetName(), ahead_value);
}

void ServerEngine::OnSendGlobalValue(ptr<Entity> entity, ptr<const Property> prop)
{
    // The thread that sets a global property holds the Game lock
    if (prop->IsPublicSync()) {
        for (ptr<Player> player : copy_hold_ref(EntityMngr.GetPlayers())) {
            player->Send_Property(NetProperty::Game, prop, entity);
        }
    }
}

void ServerEngine::OnSendPlayerValue(ptr<Entity> entity, ptr<const Property> prop)
{
    auto player {entity.dyn_cast<Player>()};
    FO_VERIFY_AND_THROW(player, "Missing player instance");

    player->Send_Property(NetProperty::Player, prop, player);
}

void ServerEngine::OnSendCritterValue(ptr<Entity> entity, ptr<const Property> prop)
{
    auto cr {entity.dyn_cast<Critter>()};
    FO_VERIFY_AND_THROW(cr, "Missing critter instance");

    if (prop->IsPublicSync() || prop->IsOwnerSync()) {
        cr->Send_Property(NetProperty::Chosen, prop, cr);
    }
    if (prop->IsPublicSync()) {
        cr->Broadcast_Property(NetProperty::Critter, prop, cr);
    }
}

void ServerEngine::OnSendItemValue(ptr<Entity> entity, ptr<const Property> prop)
{
    auto item {entity.dyn_cast<Item>()};
    FO_VERIFY_AND_THROW(item, "Missing item instance");

    if (!item->GetStatic() && item->GetId()) {
        // A setter may be called anywhere, so the lock of the holder is known only at run time. It is asked for only where the
        // holder is used, because the one who writes a property of an item may hold just the item
        switch (item->GetOwnership()) {
        case ItemOwnership::Nowhere: {
        } break;
        case ItemOwnership::CritterInventory: {
            if (prop->IsPublicSync() || prop->IsOwnerSync()) {
                auto cr_ptr {require_refcount_ptr(item->GetParent<Critter>())};

                // Telling the owner needs no lock of the critter: the player is pinned, and only its connection is used
                if (item->CanSendItem(false)) {
                    if (auto player {cr_ptr->GetPlayerForSend()}) {
                        player->Send_Property(NetProperty::ChosenItem, prop, item);
                    }
                }

                if (prop->IsPublicSync() && item->CanSendItem(true)) {
                    ValidateEntityAccess(cr_ptr);
                    cr_ptr->Broadcast_Property(NetProperty::CritterItem, prop, item);
                }
            }
        } break;
        case ItemOwnership::MapHex: {
            if (prop->IsPublicSync() && item->CanSendItem(true)) {
                auto map {require_refcount_ptr(item->GetParent<Map>())};
                ValidateEntityAccess(map);
                map->SendItemProperty(prop, item);
            }
        } break;
        case ItemOwnership::ItemContainer: {
        } break;
        }
    }
}

void ServerEngine::OnSendMapValue(ptr<Entity> entity, ptr<const Property> prop)
{
    if (prop->IsPublicSync()) {
        auto map {entity.dyn_cast<Map>()};
        FO_VERIFY_AND_THROW(map, "Missing map instance");

        map->SendProperty(NetProperty::Map, prop, map);
    }
}

void ServerEngine::OnSendLocationValue(ptr<Entity> entity, ptr<const Property> prop)
{
    if (prop->IsPublicSync()) {
        auto loc {entity.dyn_cast<Location>()};
        FO_VERIFY_AND_THROW(loc, "Missing location instance");

        for (ptr<Map> map : loc->GetMaps()) {
            map->SendProperty(NetProperty::Location, prop, loc);
        }
    }
}

void ServerEngine::OnSendCustomEntityValue(ptr<Entity> entity, ptr<const Property> prop)
{
    auto custom_entity {entity.dyn_cast<CustomEntity>()};
    FO_VERIFY_AND_THROW(custom_entity, "Missing custom entity instance");

    EntityMngr.ForEachCustomEntityView(custom_entity, [&](ptr<Player> player, bool owner) {
        if (owner || prop->IsPublicSync()) {
            player->Send_Property(NetProperty::CustomEntity, prop, custom_entity);
        }
    });
}

void ServerEngine::OnSetItemHidden(ptr<Entity> entity, ptr<const Property> prop)
{
    ignore_unused(prop);

    auto item {entity.dyn_cast<Item>()};
    FO_VERIFY_AND_THROW(item, "Missing item instance");

    if (item->GetOwnership() == ItemOwnership::MapHex) {
        auto map {require_refcount_ptr(item->GetParent<Map>())};
        ValidateEntityAccess(map);
        map->ChangeViewItem(item);
    }
    else if (item->GetOwnership() == ItemOwnership::CritterInventory) {
        auto cr {require_refcount_ptr(item->GetParent<Critter>())};

        // As in OnSendItemValue, the owner is told without the lock of the critter
        if (auto player {cr->GetPlayerForSend()}) {
            if (item->GetHidden()) {
                player->Send_ChosenRemoveItem(item);
            }
            else {
                player->Send_ChosenAddItem(item);
            }
        }

        // Nobody else knows what lies in a private inventory, so only a public item is refreshed for the others
        if (Hooks.CheckInventoryItemVisibility(item)) {
            ValidateEntityAccess(cr);
            cr->Broadcast_Inventory();
        }
    }
}

void ServerEngine::OnSetItemRecacheHex(ptr<Entity> entity, ptr<const Property> prop)
{
    ignore_unused(prop);

    // NoBlock, ShootThru, IsGag, IsTrigger
    auto item {entity.dyn_cast<Item>()};
    FO_VERIFY_AND_THROW(item, "Missing item instance");

    if (item->GetOwnership() == ItemOwnership::MapHex) {
        auto map {require_refcount_ptr(item->GetParent<Map>())};
        ValidateEntityAccess(map);
        map->RecacheHexFlags(item->GetHex());

        // The item contributes flags at every registered footprint cell, not
        // only its sprite origin. Opening a mesh door must clear them all
        if (auto entries {item->GetMultihexEntries()}) {
            for (auto hex : *entries) {
                map->RecacheHexFlags(hex);
            }
        }
    }
}

void ServerEngine::OnSetItemFootprint(ptr<Entity> entity, ptr<const Property> prop)
{
    // PicMap, MultihexLines
    ignore_unused(prop);

    auto item {entity.dyn_cast<Item>()};
    FO_VERIFY_AND_THROW(item, "Missing item instance");

    if (item->GetOwnership() == ItemOwnership::MapHex) {
        auto map {require_refcount_ptr(item->GetParent<Map>())};
        ValidateEntityAccess(map);

        // Map teardown removes its items together with their footprint, so there is nothing to register again
        if (!map->IsDestroying()) {
            map->RefreshItemFootprint(item);
        }
    }
}

auto ServerEngine::MakePlayerMovementAuthority(ptr<Player> player, ptr<Critter> cr, ptr<Map> map) -> PlayerMovementAuthority
{
    refcount_nptr<Critter> actor {player->GetControlledCritter().try_hold_ref()};
    uint64_t attachment_revision {};

    if (actor) {
        ptr<Critter> present_actor {actor};
        attachment_revision = present_actor->GetAttachmentRevision();
    }

    return PlayerMovementAuthority {
        .Initiator = player.hold_ref(),
        .Cr = cr.hold_ref(),
        .CrMap = map.hold_ref(),
        .Actor = std::move(actor),
        .ControlRevision = player->GetMovementControlRevision(),
        .AttachmentRevision = attachment_revision,
    };
}

auto ServerEngine::IsPlayerMovementAuthorityCurrent(PlayerMovementAuthority& authority) -> bool
{
    auto& player {authority.Initiator};
    auto& cr {authority.Cr};
    auto& map {authority.CrMap};
    auto& actor {authority.Actor};

    if (player->IsDestroyed() || player->IsDestroying() || cr->IsDestroyed() || cr->IsDestroying() || map->IsDestroyed() || map->IsDestroying() || !actor || actor->IsDestroyed() || actor->IsDestroying()) {
        return false;
    }
    if (player->GetControlledCritter() != actor.get() || player->GetMovementControlRevision() != authority.ControlRevision || actor->GetAttachmentRevision() != authority.AttachmentRevision) {
        return false;
    }

    auto connection {player->GetConnection()};

    if (connection->IsHardDisconnected() || connection->IsGracefulDisconnected()) {
        return false;
    }

    return cr->GetMapId() == map->GetId() && actor->GetMapId() == map->GetId() && map->GetCritter(cr->GetId()) == cr.get() && map->GetCritter(actor->GetId()) == actor.get();
}

auto ServerEngine::CheckPlayerMovementAuthority(PlayerMovementAuthority& authority) -> bool
{
    if (!IsPlayerMovementAuthorityCurrent(authority)) {
        return false;
    }

    uint64_t moving_revision {authority.Cr->GetMovingRevision()};
    bool allowed {authority.Actor == authority.Cr};

    Entity::EventResult result {OnPlayerMovementAuthority.Fire(authority.Initiator, authority.Cr, allowed)};

    return result != Entity::EventResult::StopChain && allowed && IsPlayerMovementAuthorityCurrent(authority) && authority.Cr->GetMovingRevision() == moving_revision;
}

// The game may end a way on a step already made. Whoever rides the critter has made that step too
static void BringRidersAfterStep(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr, FO_LTA_ACCEPTS_DESTROYED ptr<Map> map)
{
    // FO_LTA_KEEP: A critter whose end has begun lets go of its riders itself, and they stay where they are
    if (cr->IsDestroying() || map->IsDestroying() || !IsEntityAccessValid(cr) || !IsEntityAccessValid(map)) {
        return;
    }

    if (map->GetCritter(cr->GetId()) == cr && cr->HasAttachedCritters()) {
        cr->MoveAttachedCritters();
    }
}

auto ServerEngine::ProcessCritterMovingBySteps(ptr<Critter> cr, ptr<Map> map, nanotime until_time, bool single_step, const function<bool()>& validate_authority) -> bool
{
    FO_VERIFY_AND_THROW(cr->IsMoving(), "Critter is not moving");

    // The reactions of a step may start other movements, and with the second of them the critter lets go of this plan
    auto moving {cr->GetMoving().try_hold_ref()};
    FO_VERIFY_AND_THROW(moving, "Missing active movement state");
    moving->ValidateRuntimeState();

    // Step callbacks may stop, replace or relocate this plan; a plan that is still ours but went stale stops here
    auto continue_moving {[this, &cr, &map, expected_revision = cr->GetMovingRevision()](mpos expected_hex, bool authorized) -> bool {
        bool owned {!cr->IsDestroying() && IsEntityAccessValid(cr) && cr->GetMovingRevision() == expected_revision};

        if (owned && authorized && !map->IsDestroying() && IsEntityAccessValid(map) && cr->GetHex() == expected_hex && map->GetCritter(cr->GetId()) == cr) {
            return true;
        }

        if (owned) {
            StopCritterMoving(cr, MovingState::Stopped);
        }

        BringRidersAfterStep(cr, map);
        return false;
    }};

    // A stop that came to nothing on its way may have led the critter off the plan, which then ends here
    mpos start_hex {moving->GetEnteredHex()};
    bool authorized {!validate_authority || validate_authority()};

    if (!continue_moving(start_hex, authorized)) {
        return false;
    }

    // Walked further already, which a late order alone can ask for
    if (moving->GetRuntimeElapsedTime(until_time) < moving->GetElapsedTime()) {
        return false;
    }

    optional<mpos> next_hex {};
    MovingProgress progress {};

    // The way may end only after every step due by then
    do {
        // A teardown of the critter or of its map takes the critter off the map itself, so its movement ends when either has started
        if (cr->IsDestroying() || map->IsDestroying()) {
            return false;
        }

        mpos old_hex {cr->GetHex()};
        next_hex = moving->EnterNextHex(until_time);
        mpos target_hex {next_hex.value_or(old_hex)};
        progress = moving->EvaluateProgress(target_hex);

        if (next_hex.has_value()) {
            mdir dir {mdir(iround<int32_t>(GeometryHelper::GetDirAngle(old_hex, target_hex)))};
            int32_t multihex {cr->GetMultihex()};

            auto check_hex {[map](mpos h) -> HexBlockResult { return map->IsHexMovable(h) ? HexBlockResult::Passable : HexBlockResult::Blocked; }};

            if (PathFinding::CheckHexWithMultihex(target_hex, dir, multihex, map->GetSize(), check_hex) != HexBlockResult::Blocked) {
                map->MoveCritterOnField(cr, target_hex);
                // What the step sets off may end the way here, and the offset of the hex left behind means another place now
                cr->SetHexOffset(progress.HexOffset);

                // The game reviews the committed step once more before its triggers and visibility run
                bool step_authorized {!validate_authority || validate_authority()};

                if (!continue_moving(target_hex, step_authorized)) {
                    return false;
                }

                if (Settings->Movement.SyncTrace) {
                    TraceMoveSync("step", strex("cr={} revision={} hex={},{} elapsed_ms={} runtime_ms={} observed={}", cr->GetId(), cr->GetMovingRevision(), target_hex.x, target_hex.y, iround<int32_t>(moving->GetElapsedTime().to_ms<float64_t>()), iround<int32_t>(moving->GetRuntimeElapsedTime(until_time).to_ms<float64_t>()), cr->HasMovementObservers() ? 1 : 0).strv());
                }

                map->VerifyTrigger(cr, old_hex, target_hex, dir);

                if (!continue_moving(target_hex, true)) {
                    return false;
                }

                MapMngr.ProcessVisibleEntities(cr);

                if (!continue_moving(target_hex, true)) {
                    return false;
                }
            }
            else {
                moving->SetBlockHexes(old_hex, target_hex);
                StopCritterMoving(cr, MovingState::HexBusy);
                return false;
            }

            OnCritterMoved.Fire(cr, old_hex);

            if (!continue_moving(target_hex, true)) {
                return false;
            }

            MapMngr.ProcessVisibleEntities(cr);

            if (!continue_moving(target_hex, true)) {
                return false;
            }
        }

        if (next_hex.has_value() || cr->GetHexOffset() != progress.HexOffset) {
            cr->SetHexOffset(progress.HexOffset);

            if (!continue_moving(target_hex, true)) {
                return false;
            }
        }

        if (!cr->GetControlledByPlayer()) {
            cr->SetDir(progress.Dir);

            if (!continue_moving(target_hex, true)) {
                return false;
            }
        }

        if (cr->HasAttachedCritters()) {
            cr->MoveAttachedCritters();
        }

        if (!continue_moving(target_hex, true)) {
            return false;
        }

        if (single_step && next_hex.has_value()) {
            return true;
        }
    } while (next_hex.has_value());

    if (progress.Completed) {
        bool incorrect_final_position {cr->GetHex() != moving->GetEndHex() || !map->IsHexOffsetSettled(cr->GetHex(), cr->GetHexOffset(), cr->GetMultihex())};

        if (incorrect_final_position) {
            // Send final position update to client to correct it
            StopCritterMoving(cr, MovingState::Success);
        }
        else {
            // Normal completion, skip sending of final position update
            StopCritterMoving(cr, MovingState::Success, MovingStopNotice::None);
        }
    }

    return false;
}

// The player gets what the server has instead of what it asked for. The direction it held until then goes no further: the
// player has left it with this order, and no renewal of it will come
void ServerEngine::RefusePlayerMovement(ptr<Player> player, ptr<Critter> cr)
{
    auto moving {cr->GetMoving()};

    if (moving && moving->GetLeaseTime() > timespan::zero && cr->IsPlayerMovementOwner(player) && EndCritterMoving(cr, MovingState::Stopped, MovingStopNotice::Observers)) {
        cr->SendAndBroadcast(player, [cr](ptr<Player> p) { p->Send_Moving(cr); });

        if (!player->IsDestroyed()) {
            player->Send_MovingRefusal(cr);
        }

        OnCritterStopMoving.Fire(cr);
        return;
    }

    if (!player->IsDestroyed()) {
        player->Send_MovingRefusal(cr);
    }
}

// The player's client carries its order out by itself, so one the game does not allow has to be answered as well. What
// a critter the player does not see is doing is not given away
void ServerEngine::RefuseUnauthorizedOrder(PlayerMovementAuthority& authority)
{
    auto& player {authority.Initiator};
    auto& cr {authority.Cr};
    auto& map {authority.CrMap};
    auto& actor {authority.Actor};

    if (player->IsDestroying() || cr->IsDestroying() || !actor || actor->IsDestroying()) {
        return;
    }
    if (!IsEntityAccessValid(player) || !IsEntityAccessValid(cr) || !IsEntityAccessValid(actor)) {
        return;
    }

    // Another session, another critter under control and another map all begin with states of their own
    if (player->GetControlledCritter() != actor.get() || player->GetMovementControlRevision() != authority.ControlRevision || cr->GetMapId() != map->GetId()) {
        return;
    }

    if (actor == cr || actor->IsSeeCritter(cr->GetId())) {
        RefusePlayerMovement(player, cr);
    }
}

// The game has a say in how a player turns its critter. The player is told only when it is refused
auto ServerEngine::TurnCritterByPlayer(string_view request_name, PlayerMovementAuthority& authority, mdir dir) -> bool
{
    ptr<Player> player {authority.Initiator};
    ptr<Critter> cr {authority.Cr};
    ptr<Map> map {authority.CrMap};
    uint64_t policy_moving_revision {cr->GetMovingRevision()};
    mdir checked_dir {dir};

    EventResult dir_result {OnPlayerDirCritter.Fire(player, cr, checked_dir)};

    if (!IsPlayerMovementAuthorityCurrent(authority) || cr->GetMovingRevision() != policy_moving_revision) {
        return false;
    }
    if (dir_result == EventResult::StopChain) {
        logging::write("{}: dir rejected by script, player '{}', critter '{}' ({}) on map '{}', angle {}", request_name, player->GetName(), cr->GetName(), cr->GetId(), map->GetName(), dir.angle());
        player->Send_Dir(cr);
        return false;
    }

    cr->ChangeDir(checked_dir);
    return true;
}

// How long ago a player gave the order that has just arrived: nothing for what an ordinary link delays, and never more
// than the critter's own movement accounts for, so no order can start before the critter came to where it is
auto ServerEngine::TakeOrderAge(ptr<ServerConnection> connection, ptr<Critter> cr, timespan late_time, nanotime current_time) const -> timespan
{
    timespan order_age {EvaluateLateCatchUp(late_time, std::chrono::milliseconds {Settings->Network.LinkDelayLateMs}, std::chrono::milliseconds {Settings->Movement.LateCatchUpMaxMs})};
    auto route {cr->GetMovingOrFinished()};
    timespan known_time {route ? route->GetRecordedTime(current_time) : current_time - cr->GetStandingSince()};
    order_age = std::clamp(known_time, timespan::zero, order_age);

    // An order that takes back what the critter has walked since came with a later part of the burst a silence ends with.
    // One silence accounts for a few, and any more count as given when the critter came to where it is
    if (route) {
        timespan retold_time {std::min(route->GetElapsedTime(), route->GetWholeTime()) - route->GetElapsedTimeBefore(current_time, order_age)};

        if (retold_time > timespan::zero && !connection->TakeBurstPart(retold_time)) {
            order_age = std::max(order_age - retold_time, timespan::zero);
        }
    }

    return order_age;
}

// A reported place is taken for what the player could have walked, not for what it says: the walking time between it and
// the place the critter had then comes out of the one allowance that every claim of a client draws on
auto ServerEngine::TakeReportedPlace(ptr<Critter> cr, ptr<Map> map, ptr<const MovingContext> moving, mpos hex, ipos16 hex_offset, timespan report_age, nanotime current_time) const -> ReportedMovePlace
{
    mpos on_map_hex {hex};
    ipos16 on_map_hex_offset {hex_offset};

    // The guarded normalization below cannot report which of its two rules declined, so the off-map one is taken first
    if (!map->GetSize().is_valid_pos(hex) || !GeometryHelper::NormalizeHexOffset(on_map_hex, on_map_hex_offset, map->GetSize())) {
        return {};
    }

    // The critter is led to the hex named here, so the hex and the offset have to be one place before it is charged for.
    // A place in a hex the critter cannot enter belongs to the named one, by the rule the client settles its own by
    auto is_movable {[map](mpos check_hex) { return map->IsHexMovable(check_hex); }};
    (void)PathFinding::NormalizeStandingPlace(hex, hex_offset, cr->GetMultihex(), map->GetSize(), is_movable);
    hex_offset.x = std::clamp(hex_offset.x, numeric_cast<int16_t>(-GameSettings::MAP_HEX_WIDTH / 2), numeric_cast<int16_t>(GameSettings::MAP_HEX_WIDTH / 2));
    hex_offset.y = std::clamp(hex_offset.y, numeric_cast<int16_t>(-GameSettings::MAP_HEX_HEIGHT / 2), numeric_cast<int16_t>(GameSettings::MAP_HEX_HEIGHT / 2));

    timespan route_time {moving->GetElapsedTimeBefore(current_time, report_age)};
    MovingNearestPlace nearest_place {moving->EvaluateNearestPlace(hex, hex_offset, route_time)};
    timespan along_time {std::max(nearest_place.PlanTime, route_time) - std::min(nearest_place.PlanTime, route_time)};
    timespan claim_time {along_time + nearest_place.AwayTime};
    bool accepted {cr->TakeMoveCatchUp(claim_time, std::chrono::milliseconds {Settings->ServerMovement.BridgeCatchUpMaxMs}, current_time)};

    return ReportedMovePlace {.Hex = hex, .HexOffset = hex_offset, .PlanTime = nearest_place.PlanTime, .ClaimTime = claim_time, .Accepted = accepted};
}

auto ServerEngine::ReconcileCritterStopPosition(string_view request_name, ptr<Player> player, ptr<Critter> cr, ptr<Map> map, ptr<MovingContext> moving, const ReportedMovePlace& place, mdir client_dir, const function<bool()>& validate_authority) -> bool
{
    uint64_t expected_moving_revision {cr->GetMovingRevision()};
    mpos client_hex {place.Hex};

    moving->ValidateRuntimeState();

    constexpr int32_t max_path_hex_distance {2};
    constexpr size_t max_path_way {3};
    constexpr int32_t max_stop_correction_hex_distance {4};

    // The nearest path hex to the given one, no further along the way from near_index than max_way. A route can come by a
    // place more than once, so of equally near hexes the one nearest along the way is meant
    vector<mpos> path_hexes {moving->EvaluatePathHexes(moving->GetStartHex())};
    auto find_path_index {[&path_hexes](mpos hex, size_t near_index, size_t max_way) -> pair<size_t, int32_t> {
        pair<size_t, int32_t> best {near_index, std::numeric_limits<int32_t>::max()};
        size_t best_way {0};

        for (size_t i {0}; i < path_hexes.size(); i++) {
            int32_t distance {GeometryHelper::GetDistance(path_hexes[i], hex)};
            size_t way {std::max(i, near_index) - std::min(i, near_index)};

            if (way <= max_way && (distance < best.second || (distance == best.second && way < best_way))) {
                best = {i, distance};
                best_way = way;
            }
        }

        return best;
    }};

    // The critter keeps the steps it has already taken here, so its riders follow them even if the rest is refused
    auto refuse {[&cr, &map]() -> bool {
        BringRidersAfterStep(cr, map);
        return false;
    }};

    // The place has been charged for at its own time on the route, and another pass of the route beside it may be far off
    auto [client_hex_index, client_hex_distance] {find_path_index(client_hex, moving->EvaluateProgressAt(place.PlanTime).WalkedSteps, max_path_way)};

    if (client_hex_distance <= max_path_hex_distance) {
        auto [current_hex_index, current_hex_distance] {find_path_index(cr->GetHex(), moving->EvaluateProgress().WalkedSteps, path_hexes.size())};

        if (current_hex_distance == 0) {
            if (current_hex_index < client_hex_index) {
                for (size_t i {current_hex_index + 1}; i <= client_hex_index; i++) {
                    if (!MoveCritterToStopHex(cr, map, path_hexes[i], validate_authority)) {
                        return refuse();
                    }
                    if (player->IsDestroyed() || cr->IsDestroyed() || map->IsDestroyed()) {
                        return refuse();
                    }
                }
            }
            else {
                for (size_t i {current_hex_index}; i > client_hex_index; i--) {
                    if (!MoveCritterToStopHex(cr, map, path_hexes[i - 1], validate_authority)) {
                        return refuse();
                    }
                    if (player->IsDestroyed() || cr->IsDestroyed() || map->IsDestroyed()) {
                        return refuse();
                    }
                }
            }
        }
    }

    if (cr->GetHex() != client_hex && !MoveCritterAlongStopCorrectionPath(request_name, player, cr, map, client_hex, max_stop_correction_hex_distance, validate_authority)) {
        return refuse();
    }

    cr->SetHexOffset(place.HexOffset);

    mdir checked_dir {client_dir};

    EventResult dir_result {OnPlayerDirCritter.Fire(player, cr, checked_dir)};

    if (player->IsDestroyed()) {
        return refuse();
    }
    if (player->GetConnection()->IsHardDisconnected() || player->GetConnection()->IsGracefulDisconnected()) {
        return refuse();
    }

    if (cr->IsDestroyed() || cr->GetMovingRevision() != expected_moving_revision || !validate_authority()) {
        return refuse();
    }
    // The authority event runs scripts too
    if (map->IsDestroyed() || map->GetCritter(cr->GetId()) != cr) {
        return refuse();
    }

    if (dir_result != EventResult::StopChain) {
        cr->ChangeDir(checked_dir);
    }
    else {
        player->Send_Dir(cr);
    }

    if (cr->HasAttachedCritters()) {
        cr->MoveAttachedCritters();
    }

    return !cr->IsDestroyed() && !map->IsDestroyed();
}

auto ServerEngine::MoveCritterAlongStopCorrectionPath(string_view request_name, ptr<Player> player, ptr<Critter> cr, ptr<Map> map, mpos target_hex, int32_t max_hex_distance, const function<bool()>& validate_authority) -> bool
{
    int32_t direct_distance {GeometryHelper::GetDistance(cr->GetHex(), target_hex)};

    if (direct_distance > max_hex_distance) {
        logging::write("{}: client stop hex is too far from server hex, player '{}', critter '{}' ({}) on map '{}', server_hex ({},{}), client_hex ({},{}), distance {}, limit {}", request_name, player->GetName(), cr->GetName(), cr->GetId(), map->GetName(), cr->GetHex().x, cr->GetHex().y, target_hex.x, target_hex.y, direct_distance, max_hex_distance);
        return false;
    }

    auto find_result {MapMngr.FindPath(map, cr, cr->GetHex(), target_hex, cr->GetMultihex(), 0)};

    if (find_result.Result == FindPathOutput::ResultType::AlreadyHere) {
        return true;
    }
    if (find_result.Result != FindPathOutput::ResultType::Ok) {
        logging::write("{}: stop correction pathfinding failed, player '{}', critter '{}' ({}) on map '{}', server_hex ({},{}), client_hex ({},{}), distance {}", request_name, player->GetName(), cr->GetName(), cr->GetId(), map->GetName(), cr->GetHex().x, cr->GetHex().y, target_hex.x, target_hex.y, direct_distance);
        return false;
    }
    if (find_result.Steps.size() > numeric_cast<size_t>(max_hex_distance)) {
        logging::write("{}: stop correction path is too long, player '{}', critter '{}' ({}) on map '{}', server_hex ({},{}), client_hex ({},{}), path {}, limit {}", request_name, player->GetName(), cr->GetName(), cr->GetId(), map->GetName(), cr->GetHex().x, cr->GetHex().y, target_hex.x, target_hex.y, find_result.Steps.size(), max_hex_distance);
        return false;
    }

    mpos step_hex {cr->GetHex()};

    for (mdir step : find_result.Steps) {
        if (!GeometryHelper::MoveHexByDir(step_hex, step, map->GetSize())) {
            return false;
        }
        if (!MoveCritterToStopHex(cr, map, step_hex, validate_authority)) {
            return false;
        }
    }

    return cr->GetHex() == target_hex;
}

// Brings the critter to where its player's new plan starts, hex by hex with every blocking check, trigger and
// visibility update. A blocked or unaffordable way leaves the rest to the plan itself
auto ServerEngine::CatchUpCritterToPlanStart(ptr<Critter> cr, ptr<Map> map, mpos start_hex, uint16_t speed, timespan order_age, const function<bool()>& validate_authority) -> PlanStartCatchUp
{
    auto find_result {MapMngr.FindPath(map, cr, cr->GetHex(), start_hex, cr->GetMultihex(), 0)};

    if (find_result.Result != FindPathOutput::ResultType::Ok) {
        return {};
    }

    nanotime current_time {GameTime.GetFrameTime()};
    vector<mdir> steps {find_result.Steps};
    optional<timespan> claim_time {};
    ipos16 start_hex_offset {};

    // On the critter's own route the claim is only what its player is off by from where the route had it at the order. The
    // line of the route may be drawn over a hex it has no step to
    if (auto route {cr->GetMovingOrFinished().try_hold_ref()}) {
        timespan route_time {route->GetElapsedTimeBefore(current_time, order_age)};
        auto route_place {route->EvaluateNearestHexPlace(start_hex, route_time)};

        if (!route_place.has_value()) {
            route_place = route->EvaluateHexPlaceBeside(start_hex, route_time);
        }

        // A way round something that has come up on the route since is another way, with a time of its own
        if (route_place.has_value()) {
            size_t route_steps {route->EvaluateProgress().WalkedSteps};
            size_t steps_between {std::max(route_place->WalkedSteps, route_steps) - std::min(route_place->WalkedSteps, route_steps)};

            if (steps.size() <= steps_between + 1) {
                claim_time = std::max(route_place->PlanTime, route_time) - std::min(route_place->PlanTime, route_time) + route_place->AwayTime;
                start_hex_offset = route_place->HexOffset;
            }
        }
    }

    if (!claim_time.has_value()) {
        auto way {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), speed, std::move(find_result.Steps), std::move(find_result.ControlSteps), current_time, timespan::zero, cr->GetHex(), cr->GetHexOffset(), ipos16 {})};
        claim_time = way->GetWholeTime();
    }

    if (!cr->TakeMoveCatchUp(claim_time.value(), std::chrono::milliseconds {Settings->ServerMovement.BridgeCatchUpMaxMs}, current_time)) {
        return PlanStartCatchUp {.ClaimTime = claim_time.value()};
    }

    size_t walked_steps {0};
    mpos step_hex {cr->GetHex()};

    for (mdir step : steps) {
        if (!GeometryHelper::MoveHexByDir(step_hex, step, map->GetSize())) {
            break;
        }
        if (!MoveCritterToStopHex(cr, map, step_hex, validate_authority)) {
            break;
        }

        walked_steps++;
    }

    if (walked_steps != 0) {
        if (!cr->IsDestroying() && IsEntityAccessValid(cr) && cr->GetMapId() == map->GetId() && cr->GetHex() == start_hex) {
            cr->SetHexOffset(start_hex_offset);
        }

        BringRidersAfterStep(cr, map);
    }

    return PlanStartCatchUp {.WalkedSteps = walked_steps, .ClaimTime = claim_time.value()};
}

auto ServerEngine::MoveCritterToStopHex(ptr<Critter> cr, ptr<Map> map, mpos target_hex, const function<bool()>& validate_authority) -> bool
{
    uint64_t expected_moving_revision {cr->GetMovingRevision()};
    uint64_t expected_stop_revision {cr->GetStopRevision()};

    // Callbacks after the step may destroy, relocate, stop or restart the critter, which ends the way it is led
    auto continue_leading {[cr, &map, expected_moving_revision, expected_stop_revision, target_hex] {
        if (cr->IsDestroying() || map->IsDestroying() || !IsEntityAccessValid(cr) || !IsEntityAccessValid(map)) {
            return false;
        }
        if (cr->GetMovingRevision() == expected_moving_revision && cr->GetStopRevision() == expected_stop_revision && cr->GetHex() == target_hex && map->GetCritter(cr->GetId()) == cr) {
            return true;
        }

        BringRidersAfterStep(cr, map);
        return false;
    }};

    mpos old_hex {cr->GetHex()};

    if (old_hex == target_hex) {
        return true;
    }

    mdir dir {mdir(iround<int32_t>(GeometryHelper::GetDirAngle(old_hex, target_hex)))};
    int32_t multihex {cr->GetMultihex()};
    auto check_hex {[map](mpos h) -> HexBlockResult { return map->IsHexMovable(h) ? HexBlockResult::Passable : HexBlockResult::Blocked; }};

    if (PathFinding::CheckHexWithMultihex(target_hex, dir, multihex, map->GetSize(), check_hex) == HexBlockResult::Blocked) {
        return false;
    }

    auto cr_ref_holder {cr.hold_ref()};
    auto map_ref_holder {map.hold_ref()};

    map->MoveCritterOnField(cr, target_hex);
    // The offset belonged to the hex left behind; whoever leads the critter here says where in the last hex it stands
    cr->SetHexOffset({});

    // The game reviews the committed step once more before its triggers and visibility run
    if (!validate_authority()) {
        BringRidersAfterStep(cr, map);
        return false;
    }
    if (!continue_leading()) {
        return false;
    }

    map->VerifyTrigger(cr, old_hex, target_hex, dir);

    if (!continue_leading()) {
        return false;
    }

    MapMngr.ProcessVisibleEntities(cr);

    if (!continue_leading()) {
        return false;
    }

    OnCritterMoved.Fire(cr, old_hex);

    if (!continue_leading()) {
        return false;
    }

    MapMngr.ProcessVisibleEntities(cr);

    return continue_leading();
}

void ServerEngine::StartCritterMoving(ptr<Critter> cr, refcount_ptr<MovingContext> moving, nptr<const Player> initiator, uint32_t plan_seq, float32_t plan_distance_shift)
{
    FO_TRACE_ZONE(Map);

    auto cr_holder {cr.hold_ref()};
    ignore_unused(cr_holder);
    auto requested_moving {moving};
    auto initiator_holder {initiator.try_hold_ref()};
    refcount_nptr<const Critter> initiating_actor {};
    uint64_t control_revision {0};
    uint64_t attachment_revision {0};

    if (initiator_holder) {
        initiating_actor = initiator_holder->GetControlledCritter().try_hold_ref();
        FO_VERIFY_AND_THROW(initiating_actor, "Movement initiator has no controlled actor");
        control_revision = initiator_holder->GetMovementControlRevision();
        attachment_revision = initiating_actor->GetAttachmentRevision();
    }

    moving->ValidateRuntimeState();

    if (cr->GetIsAttached()) {
        cr->DetachFromCritter();
    }

    bool was_moving {cr->IsMoving()};
    auto movement_key {MakeCritterMovementJobKey(cr->GetId())};

    // A plan ended by a transfer or an attachment leaves its job in the queue, where it would stand in for the new one
    _workerPool->Cancel(movement_key);
    cr->StopMoving(MovingState::Stopped);

    // A plan object is created for one start, so holding it identifies this start without predicting its revision
    auto validate_start {[&] {
        if (cr->IsDestroyed() || cr->IsDestroying() || cr->GetMoving() != requested_moving.get()) {
            return false;
        }
        if (!initiator_holder) {
            return true;
        }

        return initiating_actor && !initiator_holder->IsDestroyed() && !initiator_holder->IsDestroying() && !initiating_actor->IsDestroyed() && !initiating_actor->IsDestroying() && initiator_holder->GetControlledCritter() == initiating_actor.get() && initiator_holder->GetMovementControlRevision() == control_revision && initiating_actor->GetAttachmentRevision() == attachment_revision;
    }};

    scope_fail retire_unstarted {[cr, requested_moving]() mutable noexcept {
        safe_call([&] {
            if (!cr->IsDestroyed() && cr->GetMoving() == requested_moving.get()) {
                cr->StopMoving(MovingState::Stopped);
            }
        });
    }};

    cr->SetMoving(std::move(moving));
    FO_VERIFY_AND_THROW(validate_start(), "Movement owner or target changed while starting movement");

    if (initiator) {
        cr->MarkMovingStartedByPlayer(initiator, plan_seq, plan_distance_shift);
    }

    requested_moving->ValidateRuntimeState();
    cr->SetMovingSpeed(requested_moving->GetSpeed());
    FO_VERIFY_AND_THROW(validate_start(), "Movement owner or target changed while preparing movement");

    bool observed {cr->HasMovementObservers()};

    if (Settings->Movement.SyncTrace) {
        mpos start_hex {requested_moving->GetStartHex()};
        mpos end_hex {requested_moving->GetEndHex()};
        string_view initiator_name {initiator ? initiator->GetName() : string_view {"none"}};
        ipos16 start_off {requested_moving->GetStartHexOffset()};
        ipos16 end_off {requested_moving->GetEndHexOffset()};

        TraceMoveSync("move_start", strex("cr={} revision={} start={},{} end={},{} start_off={},{} end_off={},{} whole_ms={} offset_ms={} lease_ms={} speed={} was_moving={} initiator={} observed={}", cr->GetId(), cr->GetMovingRevision(), start_hex.x, start_hex.y, end_hex.x, end_hex.y, start_off.x, start_off.y, end_off.x, end_off.y, iround<int32_t>(requested_moving->GetWholeTime().to_ms<float64_t>()), iround<int32_t>(requested_moving->GetRuntimeElapsedTime(GameTime.GetFrameTime()).to_ms<float64_t>()), iround<int32_t>(requested_moving->GetLeaseTime().to_ms<float64_t>()), requested_moving->GetSpeed(), was_moving ? 1 : 0, initiator_name, observed ? 1 : 0).strv());
    }

    _workerPool->Submit(movement_key, timespan::zero, [this, cr_ = cr.hold_ref()]() mutable FO_DEFERRED -> std::optional<timespan> { return CritterMovingJob(cr_); }, observed);
    retire_unstarted.release();

    cr->SendAndBroadcast(initiator, [cr](ptr<Player> p) { p->Send_Moving(cr); });

    OnCritterStartMoving.Fire(cr, was_moving);
}

auto ServerEngine::CritterMovingJob(ptr<Critter> cr) -> std::optional<timespan>
{
    FO_TRACE_ZONE(Engine);

    auto complete_stats_job {scope_exit([this]() noexcept { CountServerStatsJob(); })};

    auto ctx {RequireCurrentSyncContext()};

    auto parent {cr->GetParentRaw()};

    if (parent) {
        small_vector<ptr<ServerEntity>, 2> sync_entities {parent, cr};
        ctx->SyncEntities(sync_entities);

        if (cr->GetParentRaw() != parent || parent->IsDestroyed() || cr->IsDestroyed()) {
            return std::nullopt;
        }
    }
    else {
        ctx->SyncEntity(cr);

        // The job may start in the middle of a transfer, which leaves the critter without a map for a moment. Whoever starts a
        // movement on the new map submits a job of its own
        if (cr->IsDestroyed() || cr->GetParentRaw()) {
            return std::nullopt;
        }
    }

    if (!cr->IsMoving()) {
        return std::nullopt;
    }

    auto map {parent.dyn_cast<Map>()};
    FO_STRONG_ASSERT(!parent || map, "Critter is on a non-map parent entity during movement job", cr->GetId(), cr->GetMapId(), map ? map->GetId() : ident_t {});
    FO_STRONG_ASSERT((cr->GetMapId() != ident_t {}) == static_cast<bool>(map), "Critter map id and parent map presence disagree during critter synchronization", cr->GetId(), cr->GetMapId(), map ? map->GetId() : ident_t {});

    optional<PlayerMovementAuthority> authority {};
    refcount_nptr<Player> player {};
    function<bool()> validate_authority {};
    ident_t owner_id {cr->GetPlayerMovingPlayerId()};

    if (map && owner_id != ident_t {}) {
        uint64_t moving_revision {cr->GetMovingRevision()};
        player = EntityMngr.GetPlayer(owner_id);

        if (!player) {
            StopCritterMoving(cr);
            return std::nullopt;
        }

        small_vector<ptr<ServerEntity>, 3> entities {player, map, cr};
        ctx->SyncEntities(entities);

        if (cr->IsDestroyed() || map->IsDestroyed() || cr->GetMapId() != map->GetId() || !cr->IsMoving() || cr->GetMovingRevision() != moving_revision) {
            return std::nullopt;
        }

        if (player->IsDestroyed()) {
            StopCritterMoving(cr);
            return std::nullopt;
        }

        authority.emplace(MakePlayerMovementAuthority(player, cr, map));
        validate_authority = [this, &authority, &player, cr] { return CheckPlayerMovementAuthority(*authority) && cr->IsPlayerMovementOwner(player); };
    }

    bool steps_left {false};

    try {
        if (map && !cr->GetIsAttached()) {
            // A critter far behind its plan keeps the map from everyone else until it has made up every step. One that
            // nobody sees can wait, so it lets the map go after each step
            bool single_step {!cr->HasMovementObservers()};
            steps_left = ProcessCritterMovingBySteps(cr, map, GameTime.GetFrameTime(), single_step, validate_authority);
        }
        else {
            auto reason {cr->GetIsAttached() ? MovingState::Attached : MovingState::GenericError};
            StopCritterMoving(cr, reason);
        }
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
    }

    if (cr->IsDestroyed() || !cr->IsMoving()) {
        return std::nullopt;
    }

    _workerPool->SetObservedMovement(MakeCritterMovementJobKey(cr->GetId()), cr->HasMovementObservers());

    // The steps left take their turn behind the work that has become due meanwhile
    if (steps_left) {
        return timespan::zero;
    }

    return std::chrono::milliseconds {Settings->ServerMovement.UpdatePeriodMs};
}

void ServerEngine::MarkCritterMovementObserved(ptr<const Critter> cr)
{
    _workerPool->SetObservedMovement(MakeCritterMovementJobKey(cr->GetId()), true);
}

void ServerEngine::StartCritterMoving(ptr<Critter> cr, uint16_t speed, const vector<mdir>& steps, const vector<uint16_t>& control_steps, ipos16 end_hex_offset, nptr<const Player> initiator, timespan offset_time)
{
    auto map {require_refcount_ptr(cr->GetParent<Map>())};

    auto start_hex {cr->GetHex()};

    auto moving {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), speed, steps, control_steps, GameTime.GetFrameTime(), timespan::zero, start_hex, cr->GetHexOffset(), end_hex_offset)};
    moving->FastForward(offset_time);

    StartCritterMoving(cr, std::move(moving), initiator);
}

void ServerEngine::StopCritterMoving(ptr<Critter> cr, MovingState reason, MovingStopNotice notice, nptr<const Player> informed_player)
{
    FO_TRACE_ZONE(Map);

    if (!cr->IsMoving()) {
        cr->StopMoving(reason);
        return;
    }

    // Whoever started another movement in a reaction to the stop has told everybody about it already
    if (!EndCritterMoving(cr, reason, notice)) {
        return;
    }

    if (notice == MovingStopNotice::Everyone) {
        cr->SendAndBroadcast_Moving();
    }
    else if (notice == MovingStopNotice::Observers) {
        cr->SendAndBroadcast(informed_player, [cr](ptr<Player> p) { p->Send_Moving(cr); });
    }

    OnCritterStopMoving.Fire(cr);
}

auto ServerEngine::EndCritterMoving(ptr<Critter> cr, MovingState reason, MovingStopNotice notice) -> bool
{
    if (Settings->Movement.SyncTrace) {
        mpos hex {cr->GetHex()};
        ipos16 hex_offset {cr->GetHexOffset()};
        auto moving {cr->GetMoving()};
        FO_STRONG_ASSERT(moving, "Active movement has no plan", cr->GetId());
        timespan elapsed {moving->GetElapsedTime()};
        timespan runtime {moving->GetRuntimeElapsedTime(GameTime.GetFrameTime())};

        TraceMoveSync("stop", strex("cr={} revision={} reason={} hex={},{} off={},{} broadcast={} elapsed_ms={} runtime_ms={}", cr->GetId(), cr->GetMovingRevision(), static_cast<int32_t>(reason), hex.x, hex.y, hex_offset.x, hex_offset.y, notice == MovingStopNotice::Everyone ? "all" : "custom", iround<int64_t>(elapsed.to_ms<float64_t>()), iround<int64_t>(runtime.to_ms<float64_t>())).strv());
    }

    _workerPool->Cancel(MakeCritterMovementJobKey(cr->GetId()));
    cr->StopMoving(reason);

    // The server hex is authoritative, so an offset that outruns it is cut to its edge instead of moving the critter. A stop
    // reached without the map covered, such as a player disconnecting, leaves the offset as it is
    if (!cr->IsMoving() && cr->GetMapId()) {
        auto map {cr->GetParent<Map>()};

        if (map && IsEntityAccessValid(map, false) && !map->IsHexOffsetSettled(cr->GetHex(), cr->GetHexOffset(), cr->GetMultihex())) {
            cr->SetHexOffset(GeometryHelper::ClampHexOffset(cr->GetHex(), ipos32(cr->GetHexOffset())));
        }
    }

    return !cr->IsMoving();
}

void ServerEngine::TraceMoveSync(string_view event, string_view details)
{
    WriteMoveSyncTrace("srv", event, GameTime.GetSynchronizedTime(), details);
}

void ServerEngine::ChangeCritterMovingSpeed(ptr<Critter> cr, uint16_t speed)
{
    if (!cr->IsMoving()) {
        return;
    }

    // A reaction to the new speed may start other movements, and with the second of them the critter lets go of this plan
    auto moving_context {cr->GetMoving().try_hold_ref()};
    FO_VERIFY_AND_THROW(moving_context, "Missing active movement state");

    if (moving_context->GetSpeed() == speed) {
        return;
    }

    if (speed == 0) {
        StopCritterMoving(cr, MovingState::Stopped);
        return;
    }

    nanotime cur_time {GameTime.GetFrameTime()};
    uint64_t moving_revision {cr->GetMovingRevision()};
    uint16_t old_speed {moving_context->GetSpeed()};
    timespan old_elapsed {moving_context->GetElapsedTime()};
    timespan old_runtime {moving_context->GetRuntimeElapsedTime(cur_time)};

    moving_context->ChangeSpeed(speed, cur_time);
    cr->SetMovingSpeed(speed);

    // Whoever stopped or replaced the movement in a reaction to its speed has told everybody about that already
    if (cr->GetMovingRevision() != moving_revision) {
        return;
    }

    // The gap between the stored progress and the live runtime is way the critter still owes; it is kept in the new
    // speed's time. The clients rebase on theirs one delivery later
    if (Settings->Movement.SyncTrace) {
        mpos hex {cr->GetHex()};

        TraceMoveSync("speed_change", strex("cr={} revision={} old_speed={} speed={} hex={},{} elapsed_ms={} runtime_ms={} rebased_ms={} whole_ms={}", cr->GetId(), cr->GetMovingRevision(), old_speed, speed, hex.x, hex.y, iround<int32_t>(old_elapsed.to_ms<float64_t>()), iround<int32_t>(old_runtime.to_ms<float64_t>()), iround<int32_t>(moving_context->GetElapsedTime().to_ms<float64_t>()), iround<int32_t>(moving_context->GetWholeTime().to_ms<float64_t>())).strv());
    }

    cr->SendAndBroadcast(nullptr, [cr](ptr<Player> p) { p->Send_MovingSpeed(cr); });

    OnCritterStartMoving.Fire(cr, true);
}

void ServerEngine::Process_RemoteCall(ptr<Player> player)
{
    FO_TRACE_ZONE(Script);

    auto connection {player->HoldConnection()};
    ServerConnection::InBufAccessor in_buf {connection};

    hstring remote_call_name {in_buf->Read<hstring>(Hashes)};
    auto remote_calls {GetInboundRemoteCalls()};
    auto remote_call_it {remote_calls->find(remote_call_name)};

    if (remote_call_it == remote_calls->end()) {
        throw ClientDataValidationException("Unknown remote call", remote_call_name);
    }

    int32_t remote_call_data_size {in_buf->Read<int32_t>()};

    // The bound the declared arguments add up to and the server-wide ceiling are both checked before allocating;
    // the ceiling may only narrow a declaration, never enlarge it
    if (remote_call_data_size < 0 || numeric_cast<size_t>(remote_call_data_size) > in_buf->GetUnreadSize()) {
        throw ClientDataValidationException("Invalid remote call data size", remote_call_name, remote_call_data_size);
    }

    size_t remote_call_payload_size {numeric_cast<size_t>(remote_call_data_size)};
    optional<size_t> structural_payload_size {RemoteCall::GetMaxPayloadSize(remote_call_it->second, *Settings)};

    if (structural_payload_size.has_value() && remote_call_payload_size > structural_payload_size.value()) {
        throw ClientDataValidationException("Remote call data exceeds structural payload limit", remote_call_name, remote_call_payload_size, structural_payload_size.value());
    }
    if (Settings->ServerNetwork.MaxRemoteCallPayloadSize != 0 && remote_call_payload_size > numeric_cast<size_t>(Settings->ServerNetwork.MaxRemoteCallPayloadSize)) {
        throw ClientDataValidationException("Remote call data exceeds runtime payload limit", remote_call_name, remote_call_payload_size, Settings->ServerNetwork.MaxRemoteCallPayloadSize);
    }

    vector<uint8_t> remote_call_data {};
    remote_call_data.resize(remote_call_payload_size);

    in_buf->Pop(remote_call_data.data(), remote_call_payload_size);

    in_buf.Unlock();

    ServerConnection::InboundCall call {connection->BeginRemoteCall(remote_call_name, player->GetId())};

    if (!call.Accepted) {
        return;
    }

    ValidateInboundRemoteCallData(remote_call_it->second, remote_call_data, *this, *Settings);

    auto ctx {RequireCurrentSyncContext()};
    // FO_LTA_KEEP: The callers hold the player already. The request gives back what earlier messages have locked, so a
    // handler starts with the locks of the player and its critter only
    ctx->SyncEntity(player);

    // Another thread may have disconnected the player while this one waited for the lock
    if (player->IsDestroyed()) {
        return;
    }

    HandleInboundRemoteCall(remote_call_name, player, remote_call_data, std::move(call.Completion));
}

auto ServerEngine::CanRestoreSnapshotEntity(ptr<const ServerEntity> entity) const -> bool
{
    refcount_nptr<const ServerEntity> current {entity.hold_ref()};

    while (current) {
        if (current->IsDestroying() || !current->IsPersistent()) {
            return false;
        }
        if (current.dyn_cast<const Location>()) {
            return true;
        }

        auto parent {current->GetParent()};
        if (auto critter {current.dyn_cast<const Critter>()}; critter) {
            auto map {parent.dyn_cast<const Map>()};
            if (!map) {
                return false;
            }
            // Player critters have durable records but are excluded from the map's automatic restore list
            auto critter_ids {map->GetCritterIds()};
            if (std::ranges::find(critter_ids, critter->GetId()) == critter_ids.end()) {
                return false;
            }
        }
        if (auto custom {current.dyn_cast<const CustomEntity>()}; custom) {
            ptr<const Entity> holder {this};
            if (parent) {
                holder = parent;
            }
            auto entry {GetEntityType(holder->GetTypeName()).HolderEntries.find(custom->GetCustomHolderEntry())};
            if (entry == GetEntityType(holder->GetTypeName()).HolderEntries.end() || !entry->second.Persistent) {
                return false;
            }
            if (!parent) {
                auto children {GetInnerEntities(custom->GetCustomHolderEntry())};
                return children && std::ranges::any_of(*children, [&custom](const refcount_ptr<Entity>& child) { return child == custom; });
            }
        }

        current = std::move(parent);
    }

    return false;
}

void ServerEngine::ValidateServerSnapshotState(const ServerSnapshotState& state)
{
    if (state.FormatVersion != ServerSnapshotState::FORMAT_VERSION) {
        throw ServerSnapshotException("Unsupported server snapshot format version", state.FormatVersion);
    }
    if (state.CompatibilityVersion.empty() || state.CompatibilityVersion.size() > 512) {
        throw ServerSnapshotException("Invalid snapshot compatibility version");
    }
    if (state.MetadataVersion.empty() || state.MetadataVersion.size() > 512) {
        throw ServerSnapshotException("Invalid snapshot metadata version");
    }
    if (state.SynchronizedTime.milliseconds() < 0) {
        throw ServerSnapshotException("Invalid snapshot synchronized time", state.SynchronizedTime);
    }
    if (state.LastEntityId.underlying_value() < 0) {
        throw ServerSnapshotException("Invalid snapshot entity id boundary", state.LastEntityId);
    }
    if (std::ranges::all_of(state.RandomState, [](uint64_t part) { return part == 0; })) {
        throw ServerSnapshotException("Invalid snapshot random state: every generator word is zero");
    }

    unordered_set<uint32_t> time_event_ids {};

    for (const auto& event : state.TimeEvents) {
        if (event.EntityId.underlying_value() < 0 || state.LastEntityId < event.EntityId || event.EntityTypeName.empty() || event.EntityTypeName.size() > 512 || event.EntityTypeName.find('\0') != string::npos || !strvex(event.EntityTypeName).is_valid_utf8()) {
            throw ServerSnapshotException("Invalid snapshot time event owner", event.EntityTypeName, event.EntityId);
        }

        bool unique_id {time_event_ids.emplace(event.EventId).second};

        if (event.EventId == 0 || event.EventId > state.LastTimeEventId || !unique_id) {
            throw ServerSnapshotException("Invalid or duplicate snapshot time event id", event.EventId);
        }
        if (event.FuncName.empty() || event.FuncName.size() > 512 || event.FuncName.find('\0') != string::npos || !strvex(event.FuncName).is_valid_utf8() || event.FuncAlternative >= TimeEventManager::GetTimeEventFuncAlternativeCount()) {
            throw ServerSnapshotException("Invalid snapshot time event function", event.FuncName, event.FuncAlternative);
        }
        if ((!event.EntityId) != (event.FuncAlternative < 4)) {
            throw ServerSnapshotException("Snapshot time event owner does not match its function signature", event.EventId);
        }
        if (event.FireDelay < timespan::zero) {
            throw ServerSnapshotException("Invalid snapshot time event duration", event.EventId);
        }

        int64_t clock_remaining {std::numeric_limits<int64_t>::max() - nanotime::now().nanoseconds()};
        int64_t delay {std::max(event.FireDelay, TimeEventManager::MIN_REPEAT_TIME).nanoseconds()};
        int64_t repeat {std::max(event.RepeatDuration, timespan::zero).nanoseconds()};

        if (delay > clock_remaining || repeat > clock_remaining - delay) {
            throw ServerSnapshotException("Snapshot time event deadline is outside the clock range", event.EventId);
        }
    }

    unordered_set<ident_t> moving_critter_ids {};

    for (const auto& movement : state.CritterMovements) {
        bool unique_id {moving_critter_ids.emplace(movement.CritterId).second};

        if (movement.CritterId.underlying_value() <= 0 || movement.MapId.underlying_value() <= 0 || state.LastEntityId < movement.CritterId || state.LastEntityId < movement.MapId || !unique_id) {
            throw ServerSnapshotException("Invalid or duplicate snapshot movement owner", movement.CritterId);
        }

        float64_t max_duration_ms {numeric_cast<float64_t>(std::numeric_limits<int64_t>::max()) / 1000000.0};

        if (!std::isfinite(movement.ElapsedTimeMs) || movement.ElapsedTimeMs < 0.0f || numeric_cast<float64_t>(movement.ElapsedTimeMs) >= max_duration_ms || !std::isfinite(movement.WholeTimeMs) || movement.WholeTimeMs <= 0.0f || numeric_cast<float64_t>(movement.WholeTimeMs) >= max_duration_ms || !std::isfinite(movement.LeaseTimeMs) || movement.LeaseTimeMs < 0.0f || numeric_cast<float64_t>(movement.LeaseTimeMs) >= max_duration_ms) {
            throw ServerSnapshotException("Invalid snapshot movement timing", movement.CritterId);
        }
        if (movement.MapSize.width <= 0 || movement.MapSize.height <= 0 || !movement.MapSize.is_valid_pos(movement.StartHex) || movement.Steps.empty() || movement.Steps.size() > std::numeric_limits<uint16_t>::max() || movement.ControlSteps.empty() || movement.ControlSteps.back() > movement.Steps.size()) {
            throw ServerSnapshotException("Invalid snapshot movement path", movement.CritterId);
        }

        uint16_t previous {0};

        for (uint16_t control_step : movement.ControlSteps) {
            if (control_step < previous || control_step > movement.Steps.size()) {
                throw ServerSnapshotException("Invalid snapshot movement control step", movement.CritterId, control_step);
            }

            previous = control_step;
        }

        mpos hex {movement.StartHex};

        for (mdir step : const_span<mdir> {movement.Steps}.first(movement.ControlSteps.back())) {
            if (!GeometryHelper::MoveHexByDir(hex, step, movement.MapSize)) {
                throw ServerSnapshotException("Snapshot movement leaves its map", movement.CritterId);
            }
        }
    }
}

FO_END_NAMESPACE
