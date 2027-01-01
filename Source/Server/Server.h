// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "AgentHost.h"
#include "ContentUpdater.h"
#include "Critter.h"
#include "CritterManager.h"
#include "DataBase.h"
#include "EngineBase.h"
#include "EntityManager.h"
#include "Geometry.h"
#include "ImGuiStuff.h"
#include "Item.h"
#include "ItemManager.h"
#include "Location.h"
#include "Map.h"
#include "MapManager.h"
#include "NetworkServer.h"
#include "OutboundHashes.h"
#include "Player.h"
#include "ProtoManager.h"
#include "ScriptSystem.h"
#include "ServerConnection.h"
#include "ServerHooks.h"
#include "ServerImage.h"
#include "Settings.h"
#include "UpdaterBackend.h"
#include "UpdaterFastServer.h"
#include "WorkerPool.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(ServerInitException);
FO_DECLARE_EXCEPTION(ServerQuiescenceException);
FO_DECLARE_EXCEPTION(ServerSnapshotException);

auto GetServerResources(GlobalSettings& settings) -> FileSystem;

enum class ServerSnapshotBlockerKind : uint8_t
{
    SuspendedScriptContexts,
    ActiveScriptContexts,
    RetainedScriptContexts,
    DelayedCallbacks,
    TimeEvents,
    CritterMovements,
    DelegateBoundTimeEvents,
    EmbeddingState,
    ManagedScriptWork,
};

struct ServerSnapshotBlocker
{
    ServerSnapshotBlockerKind Kind {};
    size_t Count {};
    string Identifier {};
};

struct ServerSnapshotEligibilityIssue
{
    string Identifier {};
    size_t Count {};
};

// Who is told where a stopped critter stands
enum class MovingStopNotice : uint8_t
{
    Everyone,
    Observers, // The player who stopped it already stands there
    None, // Everyone reaches the end of the plan without help
};

// Exhaustive public lifecycle state for an authoritative server session
enum class ServerSessionState : uint8_t
{
    Starting = 0, // Constructed, startup jobs not finished
    Running = 1, // Started, simulation advancing
    Paused = 2, // Started, simulation held by PauseSimulation
    Stopping = 3, // Shutdown requested, world not yet torn down
    Stopped = 4, // Shutdown finished
    Failed = 5, // Startup did not complete
};

auto ServerSessionStateName(ServerSessionState state) noexcept -> string_view;

// Process-independent movement state; elapsed time replaces the monotonic start timestamp
struct SerializableCritterMovement
{
    ident_t CritterId {};
    ident_t MapId {};
    msize MapSize {};
    uint16_t Speed {};
    vector<mdir> Steps {};
    vector<uint16_t> ControlSteps {};
    mpos StartHex {};
    ipos16 StartHexOffset {};
    ipos16 EndHexOffset {};
    float32_t ElapsedTimeMs {};
    float32_t WholeTimeMs {};
    float32_t LeaseTimeMs {};
};

struct ServerSnapshotState
{
    static constexpr uint32_t FORMAT_VERSION {4};

    uint32_t FormatVersion {FORMAT_VERSION};
    string CompatibilityVersion {};
    string MetadataVersion {};
    synctime SynchronizedTime {};
    ident_t LastEntityId {};
    random_generator::state_data RandomState {};
    uint32_t LastTimeEventId {};
    vector<TimeEventManager::SerializableTimeEvent> TimeEvents {};
    vector<SerializableCritterMovement> CritterMovements {};
};

// The captured world as plain bytes plus the state that describes them. Storing the pair, naming it,
// versioning the container and publishing it atomically are the embedder's business, not the Engine's
struct ServerSnapshotCaptureResult
{
    bool ReachedQuiescence {};
    vector<ServerSnapshotBlocker> Blockers {};
    optional<ServerSnapshotState> State {};
    vector<uint8_t> Payload {};
};

struct ServerSnapshotRestore
{
    ServerSnapshotState State {};
    vector<uint8_t> Payload {};
};

struct ServerQuiescenceState
{
    synctime SynchronizedTime {};
    random_generator::state_data RandomState {};
};

class ServerEngine final : public BaseEngine, public EntityManagerApi
{
    friend class ServerScriptSystem;
    friend class ServerEntity;

public:
    using SnapshotEligibilityCheck = copyable_function<vector<ServerSnapshotEligibilityIssue>(ptr<const ServerEngine>)>;
    using QuiescenceCallback = function<void(const ServerQuiescenceState&)>;

    // Tests set hooks through `configure_hooks`, because the constructor already starts the server
    explicit ServerEngine(ptr<GlobalSettings> settings, FileSystem&& resources, optional<ServerSnapshotRestore> restore_snapshot = std::nullopt, FO_LTA_NO_SCRIPTS function<void(ServerHooks&)> configure_hooks = {});

    ServerEngine(const ServerEngine&) = delete;
    ServerEngine(ServerEngine&&) noexcept = delete;
    auto operator=(const ServerEngine&) = delete;
    auto operator=(ServerEngine&&) noexcept = delete;
    ~ServerEngine() override;

    [[nodiscard]] auto GetEngine() noexcept -> ptr<ServerEngine> { return this; }
    [[nodiscard]] auto IsStarted() const noexcept -> bool { return _started; }
    [[nodiscard]] auto IsStartingError() const noexcept -> bool { return _startingError; }
    [[nodiscard]] auto IsShutdownInProgress() const noexcept -> bool { return _shutdownInProgress.load(); }
    [[nodiscard]] auto IsRestoredFromSnapshot() const noexcept -> bool { return _restoreSnapshot.has_value(); }
    [[nodiscard]] auto IsSimulationPaused() const noexcept -> bool { return _simulationPaused.load(std::memory_order_acquire); }
    [[nodiscard]] auto GetSessionState() const noexcept -> ServerSessionState;
    [[nodiscard]] auto GetHealthInfo() const -> string;
#if FO_HAVE_AGENT_SERVER
    [[nodiscard]] auto GetAgentHost() noexcept -> nptr<AgentHost> { return _agentHost; }
#endif
    [[nodiscard]] auto GetLangPack() const -> const TextPack& { return _defaultLang; }
    [[nodiscard]] auto FindServerTexts(string_view lang_name) const -> shared_ptr<const TextPack>;
    [[nodiscard]] auto GetOutboundHashes() const -> const OutboundHashCollector&;
    [[nodiscard]] auto GetCurrentSyncContext() const noexcept -> nptr<SyncContext> { return SyncContext::GetCurrentOnThisThread(); }
    [[nodiscard]] auto RequireCurrentSyncContext() const -> ptr<SyncContext>;
    [[nodiscard]] auto GetEntityLock() const noexcept -> ptr<EntityLock> { return &_ownedLock; }
    [[nodiscard]] auto GetCompletedServerJobsCount() const -> uint64_t;
    [[nodiscard]] auto IsConnectionAdmissionOpen() const -> bool;
    [[nodiscard]] auto GetWorkerThreadCount() const -> int32_t;
    [[nodiscard]] auto GetContentUpdateCatalogGeneration() const noexcept -> uint64_t;
    [[nodiscard]] auto GetContentUpdateCatalog() const -> vector<refcount_ptr<ContentUpdateArtifact>>;
    [[nodiscard]] auto GetContentUpdateSource(uint64_t generation, uint32_t file_id, string_view provider, string_view source_key) -> refcount_nptr<ContentUpdateSourceState>;

    void Shutdown() FO_TSA_EXCLUDES(_quiescenceLocker) override;
    void FlushExactSyncTime();

    void ValidateAccess() const override;
    void LockForPropertyAccess() override;
    void UnlockForPropertyAccess() noexcept override;
    void LockForPropertyAccessShared() override;
    void UnlockForPropertyAccessShared() noexcept override;

    void ScheduleDelayedCallback(timespan delay, function<void()> body) override;
    auto RunScriptContext(const function<void()>& callback) -> timespan override;

    auto CreateCustomInnerEntity(ptr<Entity> holder, hstring entry, hstring pid) -> nptr<Entity> override { return EntityMngr.CreateCustomInnerEntity(holder, entry, pid); }
    auto GetCustomEntity(hstring type_name, ident_t id) -> refcount_nptr<Entity> override;
    void DestroyEntity(FO_LTA_ACCEPTS_DESTROYED ptr<Entity> entity) override;

    auto AcquireContentUpdateArtifact(uint64_t generation, uint32_t file_id, const Sha256Digest& expected_sha256) const -> shared_ptr<ContentUpdateArtifactLease>;
    auto UpsertContentUpdateSource(uint64_t generation, uint32_t file_id, const Sha256Digest& expected_sha256, ContentUpdateSource source) -> bool;
    auto RemoveContentUpdateSource(uint64_t generation, uint32_t file_id, const Sha256Digest& expected_sha256, string_view provider, string_view source_key) -> bool;
    auto ClearContentUpdateSources(uint64_t generation, string_view provider) -> bool;

    auto Lock(optional<timespan> max_wait_time) -> bool;
    void Unlock();
    FO_LTA_RUNS_SCRIPTS bool RunInQuiescence(optional<timespan> max_wait_time, FO_LTA_WORLD_LOCKED const QuiescenceCallback& callback) FO_TSA_EXCLUDES(_quiescenceLocker);
    FO_LTA_RUNS_SCRIPTS auto CreateSnapshot(optional<timespan> max_wait_time) -> ServerSnapshotCaptureResult;
    // Structural restore preflight without a world; compatibility and content identity remain the caller's checks
    static void ValidateServerSnapshotState(const ServerSnapshotState& state);
    void RegisterSnapshotEligibilityCheck(SnapshotEligibilityCheck check);
    void PauseSimulation() FO_TSA_EXCLUDES(_quiescenceLocker);
    void ResumeSimulation() FO_TSA_EXCLUDES(_quiescenceLocker);
    bool HoldSimulation(string_view reason) FO_TSA_EXCLUDES(_quiescenceLocker);
    bool ReleaseSimulationHold(string_view reason) FO_TSA_EXCLUDES(_quiescenceLocker);
    void DrawGui();

    // The one source of server revisions: a revision is a uint64 that is never 0 and never repeats across entities,
    // sessions or kinds, so a snapshot of it proves the state it was taken from is still current
    auto NextRevision() noexcept -> uint64_t { return _revisionCounter.fetch_add(1, std::memory_order_relaxed) + 1; }

    auto CreateNotLoggedInPlayer(shared_ptr<NetworkServerConnection> net_connection) -> ptr<Player>;
    FO_LTA_RUNS_SCRIPTS auto LoginPlayerToNewRecord(ptr<Player> not_logged_in_player) -> ptr<Player>;
    FO_LTA_RUNS_SCRIPTS auto LoginPlayerToExistentRecord(ptr<Player> not_logged_in_player, ident_t player_id) -> ptr<Player>;
    FO_LTA_RUNS_SCRIPTS auto LoginPlayerToTempSession(ptr<Player> not_logged_in_player) -> ptr<Player>;

    FO_LTA_RUNS_SCRIPTS FO_LTA_PROVIDES_COVER auto CreateCritter(hstring pid, bool for_player, nptr<const Properties> props = nullptr) -> ptr<Critter>;
    FO_LTA_RUNS_SCRIPTS FO_LTA_PROVIDES_COVER auto LoadCritter(ident_t cr_id, bool for_player, nptr<Map> map = nullptr) -> ptr<Critter>;
    FO_LTA_RUNS_SCRIPTS void UnloadCritter(ptr<Critter> cr);
    void UnloadCritterInnerEntities(ptr<Critter> cr);
    void UnloadInnerEntities(ptr<Entity> holder);
    FO_LTA_RUNS_SCRIPTS void SwitchPlayerCritter(ptr<Player> player, nptr<Critter> cr);
    FO_LTA_RUNS_SCRIPTS void ReturnPlayerFromViewMap(ptr<Player> player);
    void DestroyUnloadedCritter(ident_t cr_id);

    FO_LTA_RUNS_SCRIPTS void StartCritterMoving(ptr<Critter> cr, refcount_ptr<MovingContext> moving, nptr<const Player> initiator, uint32_t plan_seq = 0, float32_t plan_distance_shift = 0.0f);
    FO_LTA_RUNS_SCRIPTS void StartCritterMoving(ptr<Critter> cr, uint16_t speed, const vector<mdir>& steps, const vector<uint16_t>& control_steps, ipos16 end_hex_offset, nptr<const Player> initiator, timespan offset_time = {});
    FO_LTA_RUNS_SCRIPTS void StopCritterMoving(ptr<Critter> cr, MovingState reason = MovingState::Stopped, MovingStopNotice notice = MovingStopNotice::Everyone, FO_LTA_ACCEPTS_DESTROYED nptr<const Player> informed_player = {});
    FO_LTA_RUNS_SCRIPTS void ChangeCritterMovingSpeed(ptr<Critter> cr, uint16_t speed);
    // A player has come to see the critter, so what is left of its walk goes ahead of unseen work
    void MarkCritterMovementObserved(FO_LTA_ACCEPTS_DESTROYED ptr<const Critter> cr);
    // Writes one server-side MOVESYNC line. Call sites test Movement.SyncTrace first, so a disabled trace
    // formats nothing on the movement hot path
    void TraceMoveSync(string_view event, string_view details);

    // Runs after the packaged server content update catalog is ready
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnContentUpdateCatalogReady, uint64_t /*generation*/);
    // Runs once per feedback window when client reports bring an external update source to the failure threshold; reports are hints and the source stays published until a script removes it
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnContentUpdateSourceDegraded, uint64_t /*generation*/, uint32_t /*fileId*/, string /*provider*/, string /*sourceKey*/, int32_t /*failureCount*/, int32_t /*reportCount*/);
    // Runs during the handshake of a client whose update list offers external sources; the client tries `providers` in list order, handlers may reorder or remove names, and direct delivery always remains
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnContentUpdateSourceSelect, ptr<Player> /*notLoggedInPlayer*/, string /*binaryTarget*/, vector<string>& /*providers*/);
    // Runs after script modules initialize and before the world is generated or restored; `StopChain` aborts server initialization
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnInit);
    // Runs only for an empty database to create the initial world; `StopChain` aborts server initialization
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnGenerateWorld);
    // Runs after world generation or restoration and before normal server work; `StopChain` aborts startup
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnStart);
    // Runs during server shutdown before script modules are finalized
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnFinish);
    // Native admission gate before registration, storage or reconnect replacement; StopChain rejects the candidate
    FO_ENTITY_EVENT(OnPlayerPreLogin, ptr<Player> /*notLoggedInPlayer*/);
    // Native gate before each complete logged-in message; StopChain disconnects and stops dispatch
    FO_ENTITY_EVENT(OnPlayerPreProcess, ptr<Player> /*player*/);
    // Runs after login success is sent and before post-login setup; `notLoggedInPlayer` is present only during reconnect, and `StopChain` rejects the login
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnPlayerLogin, ptr<Player> /*player*/, nptr<Player> /*notLoggedInPlayer*/);
    // Runs after a hard disconnect is observed and before the player is detached and unregistered
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnPlayerLogout, ptr<Player> /*player*/);
    // Runs after a player switches from `prevCr` to `cr` and initial critter information is sent
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnPlayerCritterSwitched, ptr<Player> /*player*/, ptr<Critter> /*cr*/, ptr<Critter> /*prevCr*/);
    // Grants movement authority; `allowed` starts true only for the selected actor, and `StopChain` denies it
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnPlayerMovementAuthority, ptr<Player> /*player*/, ptr<Critter> /*cr*/, bool& /*allowed*/);
    // Validates a player movement request; handlers may replace `speed`, and `StopChain` rejects the request
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnPlayerMoveCritter, ptr<Player> /*player*/, ptr<Critter> /*cr*/, int32_t& /*speed*/);
    // Validates a player direction request; handlers may replace `dir`, and `StopChain` rejects the request
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnPlayerDirCritter, ptr<Player> /*player*/, ptr<Critter> /*cr*/, mdir& /*dir*/);
    // Runs after a critter changes map hex and reports the previous hex in `oldHex`
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterMoved, ptr<Critter> /*cr*/, mpos /*oldHex*/);
    // Runs after a movement context is activated and broadcast; `wasMoving` reports whether it replaced active movement
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterStartMoving, ptr<Critter> /*cr*/, bool /*wasMoving*/);
    // Runs after active critter movement is stopped and the resulting state is broadcast
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterStopMoving, ptr<Critter> /*cr*/);
    // Runs after a critter transfer completes; `prevMap` is absent when the critter did not come from a local map
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterTransfer, ptr<Critter> /*cr*/, nptr<Map> /*prevMap*/);
    // Runs after a critter joins an off-map group, whether transferred, created or restored there
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnOffMapCritterIn, ptr<Critter> /*cr*/);
    // Runs before a critter leaves its off-map group
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnOffMapCritterOut, ptr<Critter> /*cr*/);
    // Runs once before a location's own initialization script; `firstTime` distinguishes creation from restore
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnLocationInit, ptr<Location> /*location*/, bool /*firstTime*/);
    // Runs while a location is being finished, before its maps are destroyed
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnLocationFinish, ptr<Location> /*location*/);
    // Choose the static and dynamic placements of a new or regenerated map; critters and items that a handler itself puts on the map go with the old content
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnMapGenerate, ptr<Map> /*map*/, vector<ptr<StaticItem>>& /*staticItems*/, vector<ptr<StaticItem>>& /*dynamicItems*/);
    // Runs once before a map's own initialization script; `firstTime` distinguishes creation from restore
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnMapInit, ptr<Map> /*map*/, bool /*firstTime*/);
    // Runs while a map is being finished and before it is unregistered
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnMapFinish, ptr<Map> /*map*/);
    // Runs after a critter is attached to a local map
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnMapCritterIn, ptr<Map> /*map*/, ptr<Critter> /*cr*/);
    // Runs before a critter is detached from a local map
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnMapCritterOut, ptr<Map> /*map*/, ptr<Critter> /*cr*/);
    // Runs after a persistent critter and its owned entities are restored but before world entry; `StopChain` rejects the load
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterPreLoad, ptr<Critter> /*cr*/);
    // Runs once before a critter's own initialization script; `firstTime` distinguishes creation from restore
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterInit, ptr<Critter> /*cr*/, bool /*firstTime*/);
    // Runs while a critter is being finished and before it is unregistered
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterFinish, ptr<Critter> /*cr*/);
    // Runs after a persistent critter is loaded and enters server ownership
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterLoad, ptr<Critter> /*cr*/);
    // Runs before a persistent critter leaves server ownership without being destroyed
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterUnload, ptr<Critter> /*cr*/);
    // Runs while the server prepares initial controlled-critter state for its player
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterSendInitialInfo, ptr<Critter> /*cr*/);
    // Runs after the item is attached to the inventory
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnItemInvIn, ptr<Critter> /*cr*/, ptr<Item> /*item*/);
    // Runs after the item is detached from the inventory of a critter that is not being destroyed
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnItemInvOut, ptr<Critter> /*cr*/, ptr<Item> /*item*/);
    // Runs once before an item's own initialization script; `firstTime` distinguishes creation from restore
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnItemInit, ptr<Item> /*item*/, bool /*firstTime*/);
    // Runs while an item is being finished and before it is unregistered
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnItemFinish, ptr<Item> /*item*/);
    // Runs when a critter crosses a static item's trigger footprint; `isIn` distinguishes entry from exit
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnStaticItemWalk, ptr<StaticItem> /*item*/, ptr<Critter> /*cr*/, bool /*isIn*/, mdir /*dir*/);

private:
    std::atomic_bool _started {false};
    std::atomic_bool _startingError {false};
    std::atomic_bool _shutdownInProgress {false};
    std::atomic_bool _shutdownCompleted {false};
    std::atomic<int32_t> _liveEntityCount {};

public:
    EntityManager EntityMngr;
    MapManager MapMngr;
    CritterManager CrMngr;
    ItemManager ItemMngr;
    ServerHooks Hooks {};

    DataBase DbStorage {};
    const hstring GameCollectionName {Hashes.to_hashed_string("Game")};
    const hstring PlayersCollectionName {Hashes.to_hashed_string("Players")};
    const hstring CrittersCollectionName {Hashes.to_hashed_string("Critters")};

    EventObserver<> OnWillFinish {};
    EventObserver<> OnDidFinish {};

    struct ConnRateState
    {
        int64_t WindowSec {};
        int32_t Count {};
    };

    static auto ShouldAcceptConnection(size_t cur_connections, size_t cur_players, size_t cur_pre_login, int32_t max_connections, int32_t max_players, int32_t max_pre_login) noexcept -> bool;
    static auto EvaluateConnectionRate(ConnRateState& state, int64_t now_sec, int32_t rate_per_sec) noexcept -> bool;

private:
    struct ServerStats
    {
        nanotime ServerStartTime {};
        timespan Uptime {};

        size_t MaxOnline {};
        size_t CurOnline {};
        size_t RejectedConnections {};
        size_t RejectedByRate {};

        uint64_t JobsTotal {};
        uint64_t JobsPerSecond {};
        uint64_t JobsPerMinute {};
        nanotime JobCounterBegin {};
        uint64_t JobCounterBeginTotal {};
        deque<pair<nanotime, uint64_t>> JobTimeStamps {};

        optional<platform::cpu_usage_snapshot> LastCpuUsageSnapshot {};
        nanotime LastCpuUsageSampleTime {};
        bool CpuUsageAvailable {};
        float32_t CpuSystemLoad {};
        float32_t CpuProcessLoad {};
        float32_t CpuProcessCoreLoad {};
        vector<float32_t> CpuCoreLoads {};
    };

    struct PlayerMovementAuthority
    {
        refcount_ptr<Player> Initiator;
        refcount_ptr<Critter> Cr;
        refcount_ptr<Map> CrMap;
        refcount_nptr<Critter> Actor {};
        uint64_t ControlRevision {};
        uint64_t AttachmentRevision {};
    };

    // Where a player says its critter was, against where the critter's own movement had it at that moment
    struct ReportedMovePlace
    {
        mpos Hex {}; // The hex the reported place lies in, or the reported one when the critter cannot enter that
        ipos16 HexOffset {};
        timespan PlanTime {}; // Plan time of the place on the route nearest to the reported one
        timespan ClaimTime {}; // Walking time between the two places
        bool Accepted {}; // The allowance has covered it
    };

    struct PlanStartCatchUp
    {
        size_t WalkedSteps {};
        timespan ClaimTime {}; // Walking time between the place the critter had and the one the plan starts from
    };

    void SyncPoint();
    void SyncWholeWorld(SyncContext& ctx, span<const refcount_ptr<Player>> additional_players = {});
    void SuspendSimulationWork() FO_TSA_REQUIRES(_quiescenceLocker);
    void RestoreSimulationWork() FO_TSA_REQUIRES(_quiescenceLocker);
    // Until _started is published the starter thread owns the pause state alone, and taking _quiescenceLocker there
    // would deadlock with a shutdown that joins the starter under it
    void AssertStarterSimulationControl() const FO_TSA_ASSERT_CAPABILITY(_quiescenceLocker);
    void RestoreSnapshotTimeEvents(bool entity_owners);
    FO_LTA_WORLD_LOCKED void RestoreSnapshotCritterMovements();
    FO_LTA_WORLD_LOCKED auto CaptureCritterMovements() -> vector<SerializableCritterMovement>;
    FO_LTA_WORLD_LOCKED auto CanRestoreSnapshotEntity(FO_LTA_ACCEPTS_DESTROYED ptr<const ServerEntity> entity) const -> bool;
    FO_LTA_RUNS_SCRIPTS FO_LTA_WORLD_LOCKED auto CollectSnapshotBlockers() -> vector<ServerSnapshotBlocker>;

    void StartConnectionServer(string_view what, FO_LTA_NO_SCRIPTS const function<unique_ptr<NetworkServer>()>& start);
    void OnNewConnection(shared_ptr<NetworkServerConnection> net_connection);
    void SyncPlayerInput(FO_LTA_ACCEPTS_DESTROYED ptr<Player> player);
    FO_LTA_RUNS_SCRIPTS void ProcessNotLoggedInPlayer(ptr<Player> not_logged_in_player, ptr<ServerConnection> connection);
    FO_LTA_RUNS_SCRIPTS void ProcessPlayer(ptr<Player> player, ptr<ServerConnection> connection);
    void ProcessConnection(ptr<Player> player, ptr<ServerConnection> connection);
    void HandleOutboundRemoteCall(hstring name, FO_LTA_ACCEPTS_DESTROYED ptr<Entity> caller, const_span<uint8_t> data, RemoteCallAudience audience) override;
    void ReportRemoteCallHandlerFault(hstring name, FO_LTA_ACCEPTS_DESTROYED nptr<Entity> caller, const std::exception& ex) const noexcept override;

    void RegisterClientReportedHash(ptr<ServerConnection> connection, hstring::hash_t hash);
    void ProcessPendingUnresolvedHash(ptr<ServerConnection> connection);

    auto FireEvent(const vector<EventCallbackData>& callbacks, FuncCallData& call) noexcept -> EventResult override;

    FO_LTA_RUNS_SCRIPTS void Process_Handshake(ptr<Player> player);
    void Process_Ping(ptr<Player> player);
    void Process_UnresolvedHash(ptr<ServerConnection> connection);
    void Process_SendLanguage(ptr<ServerConnection> connection);
    void ApplyLanguageChange(ptr<ServerConnection> connection, nanotime time);
    FO_LTA_RUNS_SCRIPTS void Process_Move(ptr<Player> player);
    FO_LTA_RUNS_SCRIPTS void Process_MoveLease(ptr<Player> player);
    FO_LTA_RUNS_SCRIPTS void Process_StopMove(ptr<Player> player);
    FO_LTA_RUNS_SCRIPTS void Process_MoveFinished(ptr<Player> player);
    FO_LTA_RUNS_SCRIPTS void Process_Dir(ptr<Player> player);
    FO_LTA_RUNS_SCRIPTS void Process_Property(ptr<Player> player);
    FO_LTA_RUNS_SCRIPTS void Process_RemoteCall(ptr<Player> player);

    void OnSaveEntityValue(ptr<Entity> entity, ptr<const Property> prop);
    void OnSaveSynchronizedTime(ptr<Entity> entity, ptr<const Property> prop);

    void OnSendGlobalValue(ptr<Entity> entity, ptr<const Property> prop);
    void OnSendPlayerValue(ptr<Entity> entity, ptr<const Property> prop);
    FO_LTA_RUNS_SCRIPTS void OnSendItemValue(ptr<Entity> entity, ptr<const Property> prop);
    void OnSendCritterValue(ptr<Entity> entity, ptr<const Property> prop);
    void OnSendMapValue(ptr<Entity> entity, ptr<const Property> prop);
    void OnSendLocationValue(ptr<Entity> entity, ptr<const Property> prop);
    void OnSendCustomEntityValue(ptr<Entity> entity, ptr<const Property> prop);

    FO_LTA_RUNS_SCRIPTS void OnSetItemHidden(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetItemRecacheHex(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetItemFootprint(ptr<Entity> entity, ptr<const Property> prop);

    static auto MakePlayerMovementAuthority(ptr<Player> player, FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr, FO_LTA_ACCEPTS_DESTROYED ptr<Map> map) -> PlayerMovementAuthority;
    static auto IsPlayerMovementAuthorityCurrent(PlayerMovementAuthority& authority) -> bool;
    FO_LTA_RUNS_SCRIPTS auto CheckPlayerMovementAuthority(PlayerMovementAuthority& authority) -> bool;
    // Makes every step due by then, or a single one of them. Returns whether the critter has gone on and steps may be left
    FO_LTA_RUNS_SCRIPTS auto ProcessCritterMovingBySteps(ptr<Critter> cr, ptr<Map> map, nanotime until_time, bool single_step, const function<bool()>& validate_authority) -> bool;
    // Tells whether the critter stands now: a reaction to the stop may have started another movement
    auto EndCritterMoving(ptr<Critter> cr, MovingState reason, MovingStopNotice notice) -> bool;
    FO_LTA_RUNS_SCRIPTS void RefusePlayerMovement(ptr<Player> player, ptr<Critter> cr);
    FO_LTA_RUNS_SCRIPTS void RefuseUnauthorizedOrder(PlayerMovementAuthority& authority);
    FO_LTA_RUNS_SCRIPTS auto TurnCritterByPlayer(string_view request_name, PlayerMovementAuthority& authority, mdir dir) -> bool;
    auto TakeOrderAge(ptr<ServerConnection> connection, ptr<Critter> cr, timespan late_time, nanotime current_time) const -> timespan;
    auto TakeReportedPlace(ptr<Critter> cr, ptr<Map> map, ptr<const MovingContext> moving, mpos hex, ipos16 hex_offset, timespan report_age, nanotime current_time) const -> ReportedMovePlace;
    FO_LTA_RUNS_SCRIPTS auto ReconcileCritterStopPosition(string_view request_name, ptr<Player> player, ptr<Critter> cr, ptr<Map> map, ptr<MovingContext> moving, const ReportedMovePlace& place, mdir client_dir, const function<bool()>& validate_authority) -> bool;
    FO_LTA_RUNS_SCRIPTS auto MoveCritterAlongStopCorrectionPath(string_view request_name, ptr<Player> player, ptr<Critter> cr, ptr<Map> map, mpos target_hex, int32_t max_hex_distance, const function<bool()>& validate_authority) -> bool;
    FO_LTA_RUNS_SCRIPTS auto CatchUpCritterToPlanStart(ptr<Critter> cr, ptr<Map> map, mpos start_hex, uint16_t speed, timespan order_age, const function<bool()>& validate_authority) -> PlanStartCatchUp;
    FO_LTA_RUNS_SCRIPTS auto MoveCritterToStopHex(ptr<Critter> cr, ptr<Map> map, mpos target_hex, const function<bool()>& validate_authority) -> bool;
    FO_LTA_RUNS_SCRIPTS void SendCritterInitialInfo(ptr<Critter> cr, nptr<Critter> prev_cr);

    auto InitHealthFileJob() -> std::optional<timespan>;
    auto HealthFileJob() -> std::optional<timespan>;
    auto RpcWatchdogJob() -> std::optional<timespan>;
    auto HealthFileWriteJob(const string& health_info) -> std::optional<timespan>;
    auto WriteHealthFile(string_view text) -> bool;
    FO_LTA_RUNS_SCRIPTS auto InitScriptSystemJob() -> std::optional<timespan>;
    auto InitNetworkingJob() -> std::optional<timespan>;
    auto InitStorageJob() -> std::optional<timespan>;
    auto InitMetadataJob() -> std::optional<timespan>;
    auto InitLanguageJob() -> std::optional<timespan>;
    auto InitMapsJob() -> std::optional<timespan>;
    auto InitClientPacksJob() -> std::optional<timespan>;
    FO_LTA_RUNS_SCRIPTS auto InitGameLogicJob() -> std::optional<timespan>;
    auto InitDoneJob() -> std::optional<timespan>;
#if FO_HAVE_AGENT_SERVER
    void CreateAgentHost();
    void StartAgentHost();
    void StopAgentHost();
    void UpdateAgentStatus(nanotime cur_time);
    void PublishAgentScriptOverrun(const ScriptOverrunRecord& overrun);
    FO_LTA_RUNS_SCRIPTS auto AgentDispatchJob() -> std::optional<timespan>;
#endif
    auto SyncPointJob() -> std::optional<timespan>;
#if FO_ANGELSCRIPT_SCRIPTING
    void SearchScriptGarbage();
#endif
    FO_LTA_RUNS_SCRIPTS auto FrameTimeJob() -> std::optional<timespan>;
    auto FastUpdaterJob() -> std::optional<timespan>;
    void ReportScriptOverruns();
    void UpdateJobStats(nanotime cur_time);
    void UpdateCpuStats(nanotime cur_time);
    auto CalculateBusyCpuLoad(uint64_t previous_idle, uint64_t current_idle, uint64_t previous_total, uint64_t current_total) noexcept -> float32_t;

    void OnTimeEventSchedule(FO_LTA_ACCEPTS_DESTROYED refcount_ptr<Entity> entity, uint32_t event_id, timespan delay);
    FO_LTA_RUNS_SCRIPTS auto TimeEventJob(FO_LTA_ACCEPTS_DESTROYED ptr<Entity> entity, uint32_t event_id) -> std::optional<timespan>;
    void OnTimeEventCancel(uint32_t event_id);
    void OnPlayerConnected(ptr<Player> not_logged_in_player);
    FO_LTA_RUNS_SCRIPTS void RequirePlayerPreLogin(ptr<Player> not_logged_in_player);
    void DestroyPlayer(ptr<Player> player) noexcept;
    FO_LTA_RUNS_SCRIPTS auto NotLoggedInPlayerJob(FO_LTA_ACCEPTS_DESTROYED ptr<Player> not_logged_in_player) -> std::optional<timespan>;
    void OnPlayerLoggedIn(ptr<Player> player, nptr<Player> not_logged_in_player);
    FO_LTA_RUNS_SCRIPTS auto PlayerJob(FO_LTA_ACCEPTS_DESTROYED ptr<Player> player) -> std::optional<timespan>;
    void KeepConnectionTurn(WorkerJobKey key, ptr<ServerConnection> connection);
    void RejectMalformedInput(ptr<ServerConnection> connection, const NetBufferException& ex);
    FO_LTA_RUNS_SCRIPTS auto CritterMovingJob(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr) -> std::optional<timespan>;
    FO_LTA_RUNS_SCRIPTS void ReleaseEndingItems(ptr<Critter> cr);
    auto GetRestoredIds(ptr<Critter> cr) const -> vector<pair<ptr<const Property>, vector<ident_t>>>;
    auto WrapJobWithSync(work_thread::job body) -> work_thread::job;
    auto WrapPeriodicJobWithSync(work_thread::job body) -> work_thread::job;
    void CountServerStatsJob() noexcept;

    work_thread _starter {"ServerStarter"};
    work_thread _mainWorker {"ServerWorker"};
    work_thread _healthWriter {"ServerHealthWriter"};
    work_thread _rpcWatchdog {"ServerRpcWatchdog"};
    mutex _rpcStatesLocker {};
    vector<weak_ptr<ServerConnection::RuntimeState>> _rpcStates FO_TSA_GUARDED_BY(_rpcStatesLocker) {};
    string _healthFileName {};
    optional<WorkerPool> _workerPool {};
    std::atomic<uint64_t> _completedServerStatsJobs {};
    std::atomic<uint64_t> _revisionCounter {};

    FO_LTA_ENTITY_STORAGE synctime _persistedSyncTimeMark {};
    static constexpr auto SyncTimePersistLead {std::chrono::seconds {10}};

    mutable EntityLock _ownedLock {};

    mutex _syncLocker {};
    std::condition_variable_any _syncWaitSignal {};
    std::condition_variable_any _syncRunSignal {};
    int32_t _syncRequest FO_TSA_GUARDED_BY(_syncLocker) {};
    bool _syncPointReady FO_TSA_GUARDED_BY(_syncLocker) {};

    std::atomic<size_t> _rejectedConnections {};
    std::atomic<size_t> _rejectedByRate {};
    ServerStats _stats {};
    optional<UpdaterBackend> _updaterBackend {};
    optional<UpdaterFastServer> _fastUpdateServer {};
    TextPack _defaultLang {make_ptr(&Hashes)};
    // The collections the server keeps to itself, in every bake language; loaded before any listener starts and unchanged after
    vector<pair<string, shared_ptr<const TextPack>>> _serverTexts {};
    vector<string> _serverTextCollections {};
    // Stopped at shutdown but released only with the engine, because the last players still own sockets of their io contexts
    vector<unique_ptr<NetworkServer>> _connectionServers {};
    // Loaded before any listener starts and unchanged after, which is what lets their threads read it unlocked
    optional<SecureChannelIdentity> _channelIdentity {};
    mutable mutex _notLoggedInPlayersLocker {};
    vector<refcount_ptr<Player>> _notLoggedInPlayers FO_TSA_GUARDED_BY(_notLoggedInPlayersLocker) {};
    mutable mutex _connectionAdmissionLocker {};
    bool _connectionAdmissionOpen FO_TSA_GUARDED_BY(_connectionAdmissionLocker) {true};
    mutex _quiescenceLocker FO_TSA_ACQUIRED_BEFORE(_connectionAdmissionLocker) {};
    optional<ServerSnapshotRestore> _restoreSnapshot {};
    std::atomic<bool> _simulationPaused {};
    bool _manualSimulationPause FO_TSA_GUARDED_BY(_quiescenceLocker) {};
    bool _startupSimulationPause FO_TSA_GUARDED_BY(_quiescenceLocker) {};
    unordered_set<string> _simulationHolds FO_TSA_GUARDED_BY(_quiescenceLocker) {};
    mutable mutex _snapshotEligibilityLocker {};
    vector<SnapshotEligibilityCheck> _snapshotEligibilityChecks FO_TSA_GUARDED_BY(_snapshotEligibilityLocker) {};
    mutable mutex _connRateLocker {};
    unordered_map<string, ConnRateState> _connRates FO_TSA_GUARDED_BY(_connRateLocker) {};

    unique_nptr<OutboundHashCollector> _outboundHashes {};
    mutable mutex _reportedHashesLocker {};
    unordered_set<hstring::hash_t> _loggedUnsentHashes FO_TSA_GUARDED_BY(_reportedHashesLocker) {};

#if FO_HAVE_AGENT_SERVER
    // Exists only when Agent.Enabled; stopped with the network listeners and released after OnFinish
    unique_nptr<AgentHost> _agentHost {};
    // Built by the main worker with the sync point stats, read by server.status on host threads
    mutable mutex _agentStatusLocker {};
    string _agentStatusJson FO_TSA_GUARDED_BY(_agentStatusLocker) {};
    // Latest drained script overruns as JSON objects, oldest first, for server.status
    deque<string> _agentRecentOverruns FO_TSA_GUARDED_BY(_agentStatusLocker) {};
    nanotime _agentStatusTime {};
#endif

    EventDispatcher<> _willFinishDispatcher {&OnWillFinish};
    EventDispatcher<> _didFinishDispatcher {&OnDidFinish};
};

FO_END_NAMESPACE
