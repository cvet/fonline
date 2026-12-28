// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "AgentHost.h"
#include "Critter.h"
#include "CritterManager.h"
#include "DataBase.h"
#include "EngineBase.h"
#include "EntityManager.h"
#include "Geometry.h"
#include "IdSequence.h"
#include "ImGuiStuff.h"
#include "Item.h"
#include "ItemManager.h"
#include "Location.h"
#include "Map.h"
#include "MapManager.h"
#include "NetworkServer.h"
#include "NodeDirectory.h"
#include "OutboundHashes.h"
#include "Player.h"
#include "ProtoManager.h"
#include "ScriptSystem.h"
#include "ServerConnection.h"
#include "ServerHooks.h"
#include "ServerImage.h"
#include "ServerNode.h"
#include "Settings.h"
#include "UpdaterBackend.h"
#include "WorkerPool.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(ServerInitException);
FO_DECLARE_EXCEPTION(ServerQuiescenceException);
FO_DECLARE_EXCEPTION(ServerSnapshotException);

// The network has moved on to a newer build, so whoever started this server must not repeat it
inline constexpr int32_t SERVER_BUILD_OUTDATED_EXIT_CODE {78};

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
    UnloadedLocations,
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

// Answer of a request to load a part of the world or to claim a role
///@ ExportEnum
enum class OwnershipResult : int32_t
{
    None = 0, // No answer yet
    Granted = 1, // The part is loaded by this call, or the role belongs to this node
    AlreadyLoaded = 2, // The entity is already in the memory of this node
    OtherNode = 3, // Another node of the network holds the part or the role
    NotFound = 4, // No such entity is stored, the id belongs to something of another kind, or scripts destroyed the entity while it was loading
    Rejected = 5, // The stored entity can't be restored, a script refused it, or it belongs to a location
    Busy = 6, // Another job of this node is loading, unloading or claiming it right now
    Unavailable = 7, // The database gave no usable answer, the log has the reason; nothing has changed in memory, and a later try may succeed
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

    explicit ServerEngine(ptr<GlobalSettings> settings, FileSystem&& resources, optional<ServerSnapshotRestore> restore_snapshot = std::nullopt);

    ServerEngine(const ServerEngine&) = delete;
    ServerEngine(ServerEngine&&) noexcept = delete;
    auto operator=(const ServerEngine&) = delete;
    auto operator=(ServerEngine&&) noexcept = delete;
    ~ServerEngine() override;

    [[nodiscard]] auto GetEngine() noexcept -> ptr<ServerEngine> { return this; }
    [[nodiscard]] auto IsStarted() const noexcept -> bool { return _started; }
    [[nodiscard]] auto IsStartingError() const noexcept -> bool { return _startingError; }
    [[nodiscard]] auto IsShutdownInProgress() const noexcept -> bool { return _shutdownInProgress.load(); }
    [[nodiscard]] auto IsBuildOutdated() const noexcept -> bool { return _buildOutdated; }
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
    [[nodiscard]] auto GetEntityLock() const noexcept -> ptr<EntityLock> { return _entityLock; }
    [[nodiscard]] auto GetCompletedServerJobsCount() const -> uint64_t;
    [[nodiscard]] auto IsConnectionAdmissionOpen() const -> bool;
    [[nodiscard]] auto GetWorkerThreadCount() const -> int32_t;
    [[nodiscard]] auto HasRole(string_view role) const -> bool;
    // The names that scripts may use, those of the engine are not among them
    static auto IsValidRoleName(string_view role) noexcept -> bool;

    void Shutdown() FO_TSA_EXCLUDES(_quiescenceLocker) override;
    void FlushExactSyncTime();

    void LockForPropertyAccess() override;
    void UnlockForPropertyAccess() noexcept override;
    void LockForPropertyAccessShared() override;
    void UnlockForPropertyAccessShared() noexcept override;

    void ScheduleDelayedCallback(timespan delay, function<void()> body) override;
    // Returns false when no other thread is going to take the block
    auto RequestIdBlock(ptr<IdSequence> ids) -> bool;
    auto RunScriptContext(const function<void()>& callback) -> timespan override;

    auto CreateCustomInnerEntity(ptr<Entity> holder, hstring entry, hstring pid) -> nptr<Entity> override { return EntityMngr.CreateCustomInnerEntity(holder, entry, pid); }
    auto CreateCustomEntity(hstring type_name, hstring pid) -> nptr<Entity> override { return EntityMngr.CreateCustomEntity(type_name, pid); }
    auto GetCustomEntity(hstring type_name, ident_t id) -> refcount_nptr<Entity> override;
    void DestroyEntity(ptr<Entity> entity) override { EntityMngr.DestroyEntity(entity); }

    auto Lock(optional<timespan> max_wait_time) -> bool;
    void Unlock();
    bool RunInQuiescence(optional<timespan> max_wait_time, const QuiescenceCallback& callback) FO_TSA_EXCLUDES(_quiescenceLocker);
    auto CreateSnapshot(optional<timespan> max_wait_time) -> ServerSnapshotCaptureResult;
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
    auto LoginPlayerToNewRecord(ptr<Player> not_logged_in_player) -> ptr<Player>;
    auto LoginPlayerToExistentRecord(ptr<Player> not_logged_in_player, ident_t player_id) -> ptr<Player>;
    auto LoginPlayerToTempSession(ptr<Player> not_logged_in_player) -> ptr<Player>;

    auto CreateCritter(hstring pid, bool for_player, nptr<const Properties> props = nullptr) -> ptr<Critter>;
    // Null unless `result` is `Granted`, which comes with the initialized critter under the cover of the caller's context
    auto TryLoadCritter(ident_t cr_id, bool for_player, OwnershipResult& result) -> refcount_nptr<Critter>;
    // Throws the reason of a refusal. With a map the critter goes back to its stored place there
    auto LoadCritter(ident_t cr_id, bool for_player, nptr<Map> map = nullptr) -> ptr<Critter>;
    void UnloadCritter(ptr<Critter> cr);
    void SwitchPlayerCritter(ptr<Player> player, nptr<Critter> cr);
    void ReturnPlayerFromViewMap(ptr<Player> player);
    void DestroyUnloadedCritter(ident_t cr_id);

    // Null unless `result` is `Granted`, which comes with the initialized location under the cover of the caller's context
    auto TryLoadLocation(ident_t loc_id, OwnershipResult& result) -> refcount_nptr<Location>;
    void UnloadLocation(ptr<Location> loc);

    // A role that gives its name to `Game` values is claimed before `OnInit` ends and kept until the server stops, because
    // the values come with it
    auto ClaimRole(string_view role) -> OwnershipResult;
    void ReleaseRole(string_view role);

    void StartCritterMoving(ptr<Critter> cr, refcount_ptr<MovingContext> moving, nptr<const Player> initiator, uint32_t plan_seq = 0, float32_t plan_distance_shift = 0.0f);
    void StartCritterMoving(ptr<Critter> cr, uint16_t speed, const vector<mdir>& steps, const vector<uint16_t>& control_steps, ipos16 end_hex_offset, nptr<const Player> initiator, timespan offset_time = {});
    void StopCritterMoving(ptr<Critter> cr, MovingState reason = MovingState::Stopped, function<void()> customSend = nullptr);
    void ChangeCritterMovingSpeed(ptr<Critter> cr, uint16_t speed);
    // For a critter that leaves the memory: nobody hears about the end of its movement
    void CancelCritterMovementJob(ptr<Critter> cr);
    // Writes one server-side MOVESYNC line. Call sites test Network.MoveSyncTrace first, so a disabled trace
    // formats nothing on the movement hot path
    void TraceMoveSync(string_view event, string_view details);

    // Runs after script modules initialize and before the world is generated or restored; `StopChain` aborts server initialization
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnInit);
    // Runs once per database to create the initial world, in a network on one node only; `StopChain` aborts server initialization
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnGenerateWorld);
    // Runs after world generation or restoration and before normal server work; `StopChain` aborts startup
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnStart);
    // Runs during server shutdown before script modules are finalized
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnFinish);
    // Runs when this node starts to hold a role, so at every start again; for a role claimed during the start it runs after `OnStart`
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnRoleClaim, string /*role*/);
    // Runs before this node gives a role back; changes made here are still saved
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnRoleRelease, string /*role*/);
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
    // Asks at server start about each stored location before it is loaded; a handler clears `load` to leave it in the database, and `StopChain` aborts server initialization
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnLocationStartupLoad, ident_t /*locId*/, hstring /*locPid*/, bool& /*load*/);
    // Runs once before a location's own initialization script; `firstTime` distinguishes creation from restore
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnLocationInit, ptr<Location> /*location*/, bool /*firstTime*/);
    // Runs while a location is being finished, before its maps are destroyed
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnLocationFinish, ptr<Location> /*location*/);
    // Runs after a location was loaded and initialized at run time; a location restored at server start reports only `OnLocationInit`
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnLocationLoad, ptr<Location> /*location*/);
    // Runs before a persistent location leaves server memory without being destroyed; nothing can enter it any more, and changes made here are still saved
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnLocationUnload, ptr<Location> /*location*/);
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
    // Runs after an item enters, leaves, or changes slot in a critter inventory; `fromSlot` reports its previous slot
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterItemMoved, ptr<Critter> /*cr*/, ptr<Item> /*item*/, CritterItemSlot /*fromSlot*/);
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
    std::atomic_bool _storageRestored {false}; // Nothing that an earlier process has logged is missing in the database
    std::atomic_bool _commitsStarted {false};
    std::atomic_bool _shutdownInProgress {false};
    std::atomic_bool _shutdownCompleted {false};
    std::atomic_bool _buildOutdated {false};
    std::atomic<int32_t> _liveEntityCount {};
    optional<NodeDirectory> _nodeDirectory {}; // Of a node only, locked as long as this process may touch the database

public:
    EntityManager EntityMngr;
    MapManager MapMngr;
    CritterManager CrMngr;
    ItemManager ItemMngr;
    ServerHooks Hooks {};

    DataBase DbStorage {};
    const hstring GameCollectionName {Hashes.to_hashed_string("Game")};
    const hstring HistoryCollectionName {Hashes.to_hashed_string("History")};
    const hstring PlayersCollectionName {Hashes.to_hashed_string("Players")};
    const hstring CrittersCollectionName {Hashes.to_hashed_string("Critters")};
    const hstring CountersCollectionName {Hashes.to_hashed_string("NetworkCounters")};
    // Reserved on a single server too, but only a node creates them
    const hstring NetworkCollectionName {Hashes.to_hashed_string(NETWORK_COLLECTION)};
    const hstring PartsCollectionName {Hashes.to_hashed_string(PARTS_COLLECTION)};
    const hstring RolesCollectionName {Hashes.to_hashed_string(ROLES_COLLECTION)};
    const hstring NodeValuesCollectionName {Hashes.to_hashed_string("NetworkNodeValues")};
    const hstring RoleValuesCollectionName {Hashes.to_hashed_string("NetworkRoleValues")};
    IdSequence EntityIds {make_ptr(this), "EntityIds", GetPropertyLastEntityId()};
    IdSequence HistoryIds {make_ptr(this), "HistoryIds", GetPropertyHistoryRecordsId()};
    ServerNode Node;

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

    void SyncPoint();
    void SyncWholeWorld(SyncContext& ctx, span<const refcount_ptr<Player>> additional_players = {});
    void SuspendSimulationWork() FO_TSA_REQUIRES(_quiescenceLocker);
    void RestoreSimulationWork() FO_TSA_REQUIRES(_quiescenceLocker);
    // Until _started is published the starter thread owns the pause state alone, and taking _quiescenceLocker there
    // would deadlock with a shutdown that joins the starter under it
    void AssertStarterSimulationControl() const FO_TSA_ASSERT_CAPABILITY(_quiescenceLocker);
    void RestoreSnapshotTimeEvents(bool entity_owners);
    void RestoreSnapshotCritterMovements();
    auto CaptureCritterMovements() -> vector<SerializableCritterMovement>;
    auto CanRestoreSnapshotEntity(ptr<const ServerEntity> entity) const -> bool;
    auto CollectSnapshotBlockers() -> vector<ServerSnapshotBlocker>;

    // Refuses the start of a node while a Game value does not say whether every node or one role owns it
    void ValidateNetworkScopes() const;
    void ValidateNodeSettings() const;
    // Returns false when the server has to stop
    auto WaitDuringStart(timespan time) const -> bool;
    auto OpenNodeRun(bool log_has_changes) -> bool;
    void FinishNodeStart();

    void RefuseNetworkDatabase(const AnyData::Document& globals_doc) const;
    // Both return false for a database without a world, which this start has to generate
    auto LoadGlobals() -> bool;
    auto LoadNodeGlobals() -> bool;
    void LoadRoleValues(string_view role);
    // Restores the values of one scope from their record. The storage still has to take over the result
    auto RestoreGlobalValues(AnyData::Document& doc, string_view role) -> AnyData::Document;
    // The record of the values with this scope role, empty for those of the node itself
    auto GetGlobalsRecord(string_view role) const -> pair<hstring, DataBaseKey>;
    void SaveGlobalValue(ptr<const Property> prop, const AnyData::Value& value);
    void ReportUnusedEntityLists(const AnyData::Document& world_doc) const;

    void CollectSharedRoles();
    auto IsSharedRole(string_view role) const -> bool;
    void EndSharedRoleClaims();
    void AnnounceStartRoles();
    void FireRoleClaim(string_view role);
    void FreeRole(const string& role) noexcept;

    // What follows the restore: the critter enters the game and gets its events
    void EnterLoadedCritter(ptr<Critter> cr, nptr<Map> map);

    void StartConnectionServer(string_view what, const function<unique_ptr<NetworkServer>()>& start);
    void OnNewConnection(shared_ptr<NetworkServerConnection> net_connection);
    void SyncPlayerInput(ptr<Player> player);
    void ProcessNotLoggedInPlayer(ptr<Player> not_logged_in_player, ptr<ServerConnection> connection);
    void ProcessPlayer(ptr<Player> player, ptr<ServerConnection> connection);
    void ProcessConnection(ptr<Player> player, ptr<ServerConnection> connection);
    void HandleOutboundRemoteCall(hstring name, ptr<Entity> caller, const_span<uint8_t> data, RemoteCallAudience audience) override;
    void ReportRemoteCallHandlerFault(hstring name, nptr<Entity> caller, const std::exception& ex) const noexcept override;

    void RegisterClientReportedHash(ptr<ServerConnection> connection, hstring::hash_t hash);
    void ProcessPendingUnresolvedHash(ptr<ServerConnection> connection);

    auto FireEvent(const vector<EventCallbackData>& callbacks, FuncCallData& call) noexcept -> EventResult override;

    void Process_Handshake(ptr<Player> player);
    void Process_Ping(ptr<Player> player);
    void Process_UnresolvedHash(ptr<ServerConnection> connection);
    void Process_SendLanguage(ptr<ServerConnection> connection);
    void ApplyLanguageChange(ptr<ServerConnection> connection, nanotime time);
    void Process_Move(ptr<Player> player);
    void Process_MoveLease(ptr<Player> player);
    void Process_StopMove(ptr<Player> player);
    void Process_MoveFinished(ptr<Player> player);
    void Process_Dir(ptr<Player> player);
    void Process_Property(ptr<Player> player);
    void Process_RemoteCall(ptr<Player> player);

    void OnSaveEntityValue(ptr<Entity> entity, ptr<const Property> prop);
    void OnSaveSynchronizedTime(ptr<Entity> entity, ptr<const Property> prop);

    void OnSendGlobalValue(ptr<Entity> entity, ptr<const Property> prop);
    void OnSendPlayerValue(ptr<Entity> entity, ptr<const Property> prop);
    void OnSendItemValue(ptr<Entity> entity, ptr<const Property> prop);
    void OnSendCritterValue(ptr<Entity> entity, ptr<const Property> prop);
    void OnSendMapValue(ptr<Entity> entity, ptr<const Property> prop);
    void OnSendLocationValue(ptr<Entity> entity, ptr<const Property> prop);
    void OnSendCustomEntityValue(ptr<Entity> entity, ptr<const Property> prop);

    void OnSetCritterLookDistance(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetItemHidden(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetItemRecacheHex(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetItemFootprint(ptr<Entity> entity, ptr<const Property> prop);

    static auto MakePlayerMovementAuthority(ptr<Player> player, ptr<Critter> cr, ptr<Map> map) -> PlayerMovementAuthority;
    static auto IsPlayerMovementAuthorityCurrent(PlayerMovementAuthority& authority) -> bool;
    auto CheckPlayerMovementAuthority(PlayerMovementAuthority& authority) -> bool;
    void ProcessCritterMovingBySteps(ptr<Critter> cr, ptr<Map> map, const function<bool()>& validate_authority = {});
    auto ReconcileCritterStopPosition(string_view request_name, ptr<Player> player, ptr<Critter> cr, ptr<Map> map, ptr<MovingContext> moving, mpos client_hex, ipos16 client_hex_offset, mdir client_dir, const function<bool()>& validate_authority) -> bool;
    auto MoveCritterAlongStopCorrectionPath(string_view request_name, ptr<Player> player, ptr<Critter> cr, ptr<Map> map, mpos target_hex, int32_t max_hex_distance, const function<bool()>& validate_authority) -> bool;
    auto MoveCritterToStopHex(ptr<Critter> cr, ptr<Map> map, mpos target_hex, const function<bool()>& validate_authority) -> bool;
    void SendCritterInitialInfo(ptr<Critter> cr, nptr<Critter> prev_cr);

    auto InitHealthFileJob() -> std::optional<timespan>;
    auto HealthFileJob() -> std::optional<timespan>;
    auto RpcWatchdogJob() -> std::optional<timespan>;
    auto HealthFileWriteJob(const string& health_info) -> std::optional<timespan>;
    auto WriteHealthFile(string_view text) -> bool;
    auto DescribeNode() const -> vector<pair<string, string>>;
    auto InitScriptSystemJob() -> std::optional<timespan>;
    auto InitNetworkingJob() -> std::optional<timespan>;
    auto InitStorageJob() -> std::optional<timespan>;
    auto InitMetadataJob() -> std::optional<timespan>;
    auto InitLanguageJob() -> std::optional<timespan>;
    auto InitMapsJob() -> std::optional<timespan>;
    auto InitClientPacksJob() -> std::optional<timespan>;
    auto InitGameLogicJob() -> std::optional<timespan>;
    auto InitDoneJob() -> std::optional<timespan>;
#if FO_HAVE_AGENT_SERVER
    void CreateAgentHost();
    void StartAgentHost();
    void StopAgentHost();
    void UpdateAgentStatus(nanotime cur_time);
    void PublishAgentScriptOverrun(const ScriptOverrunRecord& overrun);
    auto AgentDispatchJob() -> std::optional<timespan>;
#endif
    auto SyncPointJob() -> std::optional<timespan>;
    auto FrameTimeJob() -> std::optional<timespan>;
    void ReportScriptOverruns();
    void UpdateJobStats(nanotime cur_time);
    void UpdateCpuStats(nanotime cur_time);
    auto CalculateBusyCpuLoad(uint64_t previous_idle, uint64_t current_idle, uint64_t previous_total, uint64_t current_total) noexcept -> float32_t;

    void OnTimeEventSchedule(refcount_ptr<Entity> entity, uint32_t event_id, timespan delay);
    auto TimeEventJob(ptr<Entity> entity, uint32_t event_id) -> std::optional<timespan>;
    void OnTimeEventCancel(uint32_t event_id);
    void OnPlayerConnected(ptr<Player> not_logged_in_player);
    void RequirePlayerPreLogin(ptr<Player> not_logged_in_player);
    // Throws the reason of a refusal
    void ClaimStoredPlayer(ident_t player_id);
    // A map and a critter know their player without holding him, so every end of a session takes it off them
    static void EndPlayerSession(ptr<Player> player) noexcept;
    auto NotLoggedInPlayerJob(ptr<Player> not_logged_in_player) -> std::optional<timespan>;
    void OnPlayerLoggedIn(ptr<Player> player, nptr<Player> not_logged_in_player);
    auto PlayerJob(ptr<Player> player) -> std::optional<timespan>;
    void RejectMalformedInput(ptr<ServerConnection> connection, const NetBufferException& ex);
    auto CritterMovingJob(ptr<Critter> cr) -> std::optional<timespan>;
    auto WrapJobWithSync(work_thread::job body) -> work_thread::job;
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

    vector<string> _sharedRoles {}; // Named by the scopes of `Game` values, unchanged after the start of the scripts
    std::atomic_bool _sharedRolesClosed {}; // `OnInit` is over, and values that are still closed stay so
    mutex _rolesLocker {};
    // One job at a time claims or releases a role. True while the scripts hear about a claim that is done
    unordered_map<string, bool> _busyRoles FO_TSA_GUARDED_BY(_rolesLocker) {};
    vector<string> _startRoles FO_TSA_GUARDED_BY(_rolesLocker) {}; // Claimed during the start, scripts have to hear about them yet
    bool _startRolesAnnounced FO_TSA_GUARDED_BY(_rolesLocker) {};

    synctime _persistedSyncTimeMark {};
    static constexpr auto SyncTimePersistLead {std::chrono::seconds {10}};

    EntityLock _ownedLock {};
    mutable ptr<EntityLock> _entityLock {&_ownedLock};

    mutex _syncLocker {};
    std::condition_variable_any _syncWaitSignal {};
    std::condition_variable_any _syncRunSignal {};
    int32_t _syncRequest FO_TSA_GUARDED_BY(_syncLocker) {};
    bool _syncPointReady FO_TSA_GUARDED_BY(_syncLocker) {};

    std::atomic<size_t> _rejectedConnections {};
    std::atomic<size_t> _rejectedByRate {};
    ServerStats _stats {};
    optional<UpdaterBackend> _updaterBackend {};
    TextPack _defaultLang {make_ptr(&Hashes)};
    // The collections the server keeps to itself, in every bake language; loaded before any listener starts and unchanged after
    vector<pair<string, shared_ptr<const TextPack>>> _serverTexts {};
    vector<string> _serverTextCollections {};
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
