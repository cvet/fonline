---
layout: default
title: Server Runtime
locale: en
document_id: server-runtime
permalink: /Docs/en/explanation/runtime/server.html
---

# Server Runtime

## Bounded map views

`Player.ViewMapArea(map, hex, radius, context)` observes an inclusive hex-radius area without placing a critter on that map. The required fourth argument is any nullable `Entity`: Engine retains it as opaque, runtime-only project context until reset, replacement or disconnect. Cover the player, map, location and live context before opening the view. A controlled critter may remain off the map in its off-map group. Detached full-map `ViewMap(map, hex)` uses the same visibility pipeline with null context and no radius limit.

Visibility policy lives in the gameplay hooks of the server, `ServerEngine::Hooks` (`ServerHooks`). `CheckCritterVisibility(map, observer, target)` and `CheckItemVisibility(map, observer, item)` decide what a critter on a map sees; `CheckViewMapCritterVisibility(map, context, hex, target)` and `CheckViewMapItemVisibility(map, context, hex, item)` decide admission to a map view after Engine's lifetime and radius checks. The critter queries return `CritterVisibilityMode`, including project-defined nonzero modes; the item queries return bool. A hook without an owner admits every available subject in full. Projects that require all four rules can check `server->Hooks.HasAllVisibilityHooks()` in `ServerInitHook` after the native library registers its hooks and before the table is sealed. Each hook has at most one owner, set while the server initializes: a native script library of the Server role from its module initializers (`ctx.Set<Name>Hook(fn)`, see [Native C++ Scripting](../../how-to/scripting/native-cpp.md#own-a-gameplay-hook)) or a native extension from `ServerInitHook` (`server->Hooks.SetCritterVisibility(owner, fn)`). A second owner fails the start, and the table is sealed before the modules initialize, so no hook changes while the server runs. The project defines what null and other context types mean. A destroyed or destroying retained context admits nothing and is never converted into null. Baked static map content is outside these dynamic-subject hooks.

Hooks execute synchronously with map, subject and live context cover, outside `_spectatorLock`. They must only read covered state: no mutation, callbacks, yielding or synchronization acquisition. The map stores per-subscription visible IDs and critter modes under `_spectatorLock`. Initial snapshots and subsequent movement/item updates share the hooks; mode changes reach the client. Full-map views also use that membership, with no separate unfiltered broadcast path.

An update whose caller lacks the independent context cover immediately revokes only the changed subject and coalesces a deferred refresh. Its fresh dispatcher acquires player/map/context together, validates lifetime and the exact retained subscription, then recomputes current subjects. A readmitted subject receives its complete current state; other known subjects continue receiving updates while the refresh is pending. An old callback cannot modify a reset or replacement view. Hooks never widen or release a mutating caller's cover. Context ownership and subscription state disappear on reset/disconnect; they are not persisted.

`Player.RefreshViewMapVisibility(map)` recomputes critter and item admission after project policy changes, sending additions, removals and mode changes without LoadMap or a center/radius change. Cover the player, current map and retained live context. Missing/reset or different-map views reject refresh without changing the subscription. No property selector or allowed-ID list is part of this API.

Bounded recipients receive current positions at hex transitions, not future movement paths. Position fan-out also checks the current hex before enqueueing, so a teleport cannot disclose an outside position before removal. `Send_AddObservedCritter` serializes the supplied visibility mode under subject cover without reading recipient visibility state.

`Player.ReturnFromViewMap()` clears the subscription and sends the controlled critter's ordinary initial information. The caller covers the complete initial-info graph before the call and revalidates after yielding callbacks. Projects resend off-map group state under the group cover and own access, cancellation and UI rules. Disconnect and map destruction remove native subscriptions; projects also clear their session state.

> Engine-owned documentation. This page describes reusable server runtime behavior in `Source/Server/`; game rules, world content, concrete balance, quests, and project-specific deployment policy remain in the embedding project.

## Purpose

The server runtime owns authoritative game state. It loads resources, initializes scripts and metadata, accepts network connections, creates and persists entities, validates client input, processes player/critter/map/item state, broadcasts visible changes, and runs the game loop jobs that make the world advance.

For how this state stays internally consistent when an exception is thrown mid-operation — the WorkerPool catch-and-continue model, the entity-lifecycle throw-as-signal contract, and the `throw` / `FO_VERIFY_*` / `FO_STRONG_ASSERT` error tiers — see [ExceptionSafety.md](../../../ExceptionSafety.md).

Read this page together with:

- [Entity Model](../entity-and-property-model/) for entity/property/prototype ownership.
- [Maps, Movement, and Geometry](../maps-and-movement.md) for map positions, blockers, path finding, and movement contexts.
- [Networking](../authority-and-networking/) for command buffers, transports, and client/server message boundaries.
- [Persistence](../persistence/) for database backends and entity serialization.
- [Server Network](server-network.md) for several servers on one database: nodes, owned parts of the world and roles.
- [Backup and Recovery](../../how-to/release/backup-and-recovery.md) for durable backup sets, oplog limits, isolated restore, and disaster-recovery evidence.
- [Client Runtime](client.md) for the client-side view of server messages.
- [Client Updater](client-updater.md) for the updater backend that is hosted by `ServerEngine`.

## Source paths inspected

- `Source/Server/Server.h`
- `Source/Server/Server.cpp`
- `Source/Server/EntityManager.h`
- `Source/Server/EntityManager.cpp`
- `Source/Server/ServerNode.h`
- `Source/Server/ServerNode.cpp`
- `Source/Server/NodeProtocol.h`
- `Source/Server/NodeProtocol.cpp`
- `Source/Server/NodeDirectory.h`
- `Source/Server/NodeDirectory.cpp`
- `Source/Server/IdSequence.h`
- `Source/Server/IdSequence.cpp`
- `Source/Server/MapManager.h`
- `Source/Server/MapManager.cpp`
- `Source/Server/CritterManager.h`
- `Source/Server/CritterManager.cpp`
- `Source/Server/ItemManager.h`
- `Source/Server/ItemManager.cpp`
- `Source/Server/Player.h`
- `Source/Server/Player.cpp`
- `Source/Server/Critter.h`
- `Source/Server/Critter.cpp`
- `Source/Server/Map.h`
- `Source/Server/Map.cpp`
- `Source/Server/StaticMap.h`
- `Source/Server/StaticMap.cpp`
- `Source/Server/Location.h`
- `Source/Server/Location.cpp`
- `Source/Server/Item.h`
- `Source/Server/Item.cpp`
- `Source/Common/ClientDataValidation.h`
- `Source/Common/ClientDataValidation.cpp`
- `Source/Server/UpdaterBackend.h`
- `Source/Server/UpdaterBackend.cpp`
- `Source/Server/WorkerPool.h`
- `Source/Server/WorkerPool.cpp`
- `Source/Essentials/WorkThread.h`
- `Source/Essentials/WorkThread.cpp`
- `Source/Scripting/ServerCritterScriptMethods.cpp`
- `Source/Scripting/ServerGlobalScriptMethods.cpp`
- `Source/Scripting/ServerMapScriptMethods.cpp`
- `Source/Scripting/ServerPlayerScriptMethods.cpp`
- `Source/Tests/Test_ServerEngine.cpp`
- `Source/Tests/Test_Timer.cpp`
- `Source/Tests/Test_WorkerPool.cpp`
- `Source/Tests/Test_EntityLifecycle.cpp`
- `Source/Tests/Test_AngelScriptEntityLifecycle.cpp`
- `Source/Tests/Test_ServerItems.cpp`
- `Source/Tests/Test_ServerMapOperations.cpp`
- `Source/Tests/Test_AngelScriptServerMapOperations.cpp`
- `Source/Tests/Test_AngelScriptServerAdvancedOps.cpp`
- `Source/Tests/Test_AngelScriptServerScriptMethods.cpp`
- `Source/Tests/Test_ClientServerIntegration.cpp`
- `Source/Tests/Test_DataBase.cpp`
- `Source/Tests/Test_ServerEntityLoading.cpp`
- `Source/Tests/Test_ServerLocationLoading.cpp`
- `Source/Tests/Test_NodeProtocol.cpp`
- `Source/Tests/Test_NodeDirectory.cpp`
- `Source/Tests/Test_ServerNetwork*.cpp`

## Runtime owner: `ServerEngine`

`ServerEngine` in `Source/Server/Server.h` is the server-side composition root. It derives from `BaseEngine` and implements `EntityManagerApi`, so scripts and runtime systems can create, load, destroy, and query entities through one authoritative owner.

Major responsibilities:

- load server resources through `GetServerResources(GlobalSettings&)`;
- initialize storage, metadata, language packs, maps, client packs, scripts, networking, and game logic;
- run the server job loop and frame-time synchronization;
- accept network connections and create unlogged players;
- process handshake, ping, command, movement, direction, property, and remote-call messages;
- create, load, unload, destroy, and switch critters;
- move critters by paths and movement contexts;
- dispatch entity lifecycle and gameplay events to scripts;
- persist entity/property changes through `DataBase` and `PropertiesSerializer`;
- claim the parts of the world that it takes into memory, and give them back, through `ServerNode`;
- host `UpdaterBackend` for client resource/runtime updates;
- publish health information and optional health-file output.

`ServerEngine` is intentionally authoritative: client views can request movement, commands, property changes, and remote calls, but the server validates and applies the state that matters.

## Server map field storage

The server selects storage independently for the shared `StaticMap` of each
prototype and the mutable fields of each `Map` instance. The selection happens
when the grid is constructed; ordinary reads and writes keep the existing grid
interface. The read-only string settings `Server.ProtoMapGridType` and
`Server.MapInstanceGridType` select their respective grids and default to
`Dynamic`. Values are case-sensitive:

| Value | Implementation | Storage |
| --- | --- | --- |
| `Static` | `StaticTwoDimensionalGrid` | Dense array of optional cells |
| `Chunked` | `ChunkedTwoDimensionalGrid` | Directly indexed, lazily allocated dense blocks |
| `Dynamic` | `DynamicTwoDimensionalGrid` | Hash table of populated cells |

These are three sibling implementations of `TwoDimensionalGrid`; the chunked
grid does not inherit from the static grid. Unknown or empty values reject
server startup before loading maps, naming the setting and supplied value.

Chunk side is the compile-time `GameSettings::SERVER_MAP_CHUNK_SIDE` constant
(16), supplied as the grid's required template argument. It must be a nonzero
power of two and requires a native rebuild to change. A two-level, directly
indexed owner table (32x32 block slots per lazily allocated slot table)
allocates a dense `ChunkSide * ChunkSide` block on first write; reading an
absent block allocates nothing, so the index follows the touched area even at
the maximum map size. Every grid implements `ClearArea(origin, size)`, which
resets a clipped rectangle; the chunked grid also releases the blocks and slot
tables it empties. Populated cell addresses remain stable when
other blocks are allocated. Chunks can allocate more unused fields than hash
storage on widely scattered content; qualify memory and access cost on the
intended server workload before choosing the mode.

Clearing a field's occupants or manual block does not remove its `Dynamic`
cell or release its `Chunked` block; only `ClearArea` does. Storage therefore reflects write history
as well as current population. The hidden runtime-memory fixtures described
in [testing](../../contributing/testing/) distinguish these stages.

The shared prototype grid remains read-only after loading. Instance grid
selection does not change static-item removal overlays, manual blocking,
critters, items, pathfinding or per-instance isolation. `StaticMap` native
construction takes an explicit `string_view grid_type`. Unknown values throw
`SettingsException`; `Map` construction propagates the error and is not `noexcept`.
`ServerMapGridSelectionPreservesFieldBehavior` exercises the real loader and
runtime maps across all nine independent grid combinations. Invalid-value
fixtures cover both startup selectors, empty values, case sensitivity and
entity-owner cleanup when a runtime map constructor fails.

## Initialization and server jobs

`ServerEngine` startup is organized as scheduled jobs rather than one monolithic constructor. The private job list in `Source/Server/Server.h` shows the runtime phases:

- `InitHealthFileJob()`, `HealthFileJob()` and `HealthFileWriteJob()`
- `RpcWatchdogJob()`
- `InitScriptSystemJob()`
- `InitNetworkingJob()`
- `InitStorageJob()`
- `InitMetadataJob()`
- `InitLanguageJob()`
- `InitMapsJob()`
- `InitClientPacksJob()`
- `InitGameLogicJob()`
- `InitDoneJob()`
- `AgentDispatchJob()` when the build has the agent host
- `SyncPointJob()`
- `FrameTimeJob()`
- `TimeEventJob()`
- `NotLoggedInPlayerJob()`
- `PlayerJob()`
- `CritterMovingJob()`

The starter receives its complete startup queue before it begins executing.
If a startup job fails, its handler records the failure and clears the remaining
stages. If queue construction itself fails, the partial queue is cleared while
the server constructor unwinds.

`InitNetworkingJob()` validates `ServerNetwork.ChannelSecretKey` and constructs the server's static secure-channel identity before accepting any connection. This is required even when external listeners are disabled: interthread and test connections use the same channel. It logs only the public key. The receive path latches an invalid Noise frame under its buffer lock; the owning worker later closes that connection with `ProtocolError`. See [Networking](../authority-and-networking/#secure-channel).

After startup, `SyncPointJob()` and `FrameTimeJob()` recur on the main worker.
With `Server.WriteHealthFile` the main worker also runs `HealthFileJob()`, which
passes the file write to a separate thread. `RpcWatchdogJob()` checks unfinished
inbound remote calls on its own thread. Time events, connection processing, and critter movement use keyed,
self-rescheduling `WorkerPool` jobs; data-arrival callbacks wake the associated
connection key without restoring aggregate per-frame polling.

A periodic time event whose callback throws is not armed again: it is removed
until its owner registers it once more, and the log carries the warning
`Time event <name> stopped due to exception (entity type <type> id <ident>, repeat period <period>)`.
A remote-call handler that throws keeps the server running; the error line
`Remote call '<name>' handler failed for caller '<caller>': <exception>` is followed
by the handler's stack trace and is not passed to the exception callback. When a
player's connection is closed, `Disconnected player <name> <ident> (reason <reason>, host <ip>:<port>)`
names the player, the disconnect reason and the address that joins the connection's own
`Closed connection` line.

Startup runs on `_starter`, so mandatory job failures surface asynchronously: the exception handler reports the fault, sets `IsStartingError()` and clears the remaining startup jobs; `IsStarted()` stays false. Host apps wait for quit or startup error and request a non-success quit on failure. When a node is refused because its [network](server-network.md) runs a newer build, the headless and daemon servers end with exit code 78 (`SERVER_BUILD_OUTDATED_EXIT_CODE`) instead, so a supervisor can tell an outdated build from a failure. A stop during the start is not a startup error: the jobs that are left do nothing. Resources already initialized at the failure point still exist. `Shutdown()` therefore accepts partial startup, joins the starter, drains the workers only when the pool exists, and flushes ids, time and the database only when the commits have started. `ServerEngineShutdownIsSafeAfterStartupFailure` covers failure before that phase.

`InitStorageJob()` works in this order:

1. A node of a [server network](server-network.md) checks that every property and every holder entry of `Game` has a [scope](server-network.md#values-of-game).
2. The collections are registered. A node then checks its settings and takes its directory with the lock file `Node.lock` and the token file `Node-<name>.tokens`.
3. The database is connected, and the recovery logs are opened.
4. When the earlier process has not ended cleanly, the server waits until no late write of it can reach the storage, 36 seconds on MongoDB. A single server sees this by the changes in its recovery log, a node by its token file. Such a single server first makes sure that the database does not belong to a network, because its changes would go over those of the nodes. A node opens its run in the network after the wait, and the network can refuse the start.
5. The changes of the recovery log go into the database. A snapshot, if the server starts from one, then replaces the whole content.

`InitGameLogicJob()` works in this order:

1. The values of `Game` are loaded, and the id sequences get their lower bounds. A node reads these values from its own record.
2. The worker pool is created with its execution paused, and the simulation is held.
3. `ServerInitHook` runs, the table of the gameplay hooks is sealed, and the script modules are initialized.
4. `OnInit` runs. A role that gives its name to values of `Game` can be claimed only until this event ends.
5. A database without a world gets one from `OnGenerateWorld`. Otherwise the stored world is loaded, except for the locations that `OnLocationStartupLoad` leaves in the database, and the init events of the loaded entities follow. A node marks a world that it generates as incomplete until the last change of this start. When it dies in between, the database can hold only a part of the world, and then its next start is refused with `Database has only a part of the generated world`.
6. `OnStart` runs, and after it `OnRoleClaim` for every role that has been claimed during the start.
7. The commits start, and the job waits until the database has taken all changes of the start. An exception before this step drops the queued changes, and a database that does not take them fails the start.
8. A node gives back what is left of its run before a crash: the parts and roles that nobody has claimed again.

At the end of `Shutdown()`, after the last commit, a node closes its run (`Shutdown stage: Node.Stop`). This gives back all its parts and roles with one change. The run stays open when the database has not taken all changes or the end of the run, or when the start has failed before the recovery log was restored. The next start of this node from the same directory goes on from there.

The graphical server (`Source/Applications/ServerApp.cpp`) keeps its log buffer
alive through fatal error reporting. Removing logging callbacks can flush pending
repeat summaries into that buffer. A failure while flushing is reported before the
original startup or frame error terminates the process.

`InitGameLogicJob()` tells `EntityIds` and `HistoryIds` the stored bounds as soon as the globals document is loaded, before `OnInit` and before either world generation or persisted-world restoration. A generated world draws the next id above `max(stored LastEntityId, Server.EntityStartId)`; an explicit snapshot restore goes on right after its exact stored bound. Keep `Server.EntityStartId` above every map-authored id, because static and runtime items share the client item index and an id collision would replace authored scenery.

[Release Operations](../../how-to/release/operations.md) turns these startup/error/shutdown states, log markers, and optional health-file output into a deployment readiness and rollback procedure. It does not make process existence or an open listener equivalent to readiness.

The public `Lock()` / `Unlock()` pair is used by tests, tooling, and controlled operations that need a consistent view of server state. `Source/Tests/Test_ServerEngine.cpp` repeatedly waits for server startup, locks the server, performs entity/script checks, and unlocks on scope exit.

The frame path stays lock-free: `GameTimer` publishes its pause flag and accumulated offset as atomics, and the mutex only keeps `Pause()` and `Resume()` exclusive with each other. `WorkerPool` counts anonymous scheduled jobs incrementally rather than scanning its queue, because diagnostics run periodically while the health file is enabled.

`RunInQuiescence()` captures authoritative state from outside execution/synchronization contexts. It serializes control, closes admission, drains `WorkerPool` through `SyncPoint()`, freezes `GameTimer` frame/synchronized time and worker scheduling, covers all registered server entities and not-logged-in players, then calls back with synchronized time and four-word `random_generator` state. Existing buffers remain transport state; paused player jobs cannot apply input. Newly accepted connections are disconnected until admission reopens.

Callback return or exception unwinds scheduling time, game time, world context, worker/main sync point and admission in order. Shutdown waits behind quiescence; callback-initiated shutdown refuses before locking. Delayed jobs retain remaining delay, including submissions during the scheduling freeze; `Wake()` makes its keyed job due on resume. Paused `GameTimer::FrameAdvance()` is inert and excludes paused wall time from later frame/synchronized-time projection.

`PauseSimulation()` / `ResumeSimulation()` provide native manual pause from outside execution/synchronization contexts. Named `HoldSimulation(reason)` / `ReleaseSimulationHold(reason)` additionally permit the same server's drained off-main external `Lock()`; startup permits only the starter thread. Duplicate acquisition/missing release return false; empty reasons and manual resume with named owners refuse. Quiescence callbacks, main-worker `Lock()` and ordinary job/script contexts refuse before mutex acquisition. Busy external control throws before mutation: unlock, then retry/reconcile. Successful external control owns its mutex for the entire operation and releases it on return or exception; a failed try-lock leaves the named holds unchanged. One gameplay worker does not drain the frame-clock driver. No automatic game policy, script binding or pause UI is installed.

Unrepresentable time-event deadlines are rejected. A failed dispatcher reschedule or post-fire deadline removes the affected event rather than leaving a record without an execution job; an unsuccessful start can still consume a timer id. Worker jobs with an unrepresentable returned delay finish with an error and release their key.

The first pause drains gameplay, stops game time and holds `TimeEvent`/`CritterMovement` jobs. Frame-driven backends stop pumping; `BaseEngine::FrameAdvance(false)` publishes frozen time/zero delta (ordinary calls process backends by default). Monotonic login/inactivity/ping deadlines advance. Player/connection/anonymous service jobs remain responsive and may mutate state: only `RunInQuiescence()` gives whole-world capture, preserving an existing pause even on callback failure. Held-type scheduling freezes keyed delays, including submitted/woken/rearmed jobs. Releasing a full scheduling freeze retains typed holds; `WaitIdle()` excludes held queued jobs from runnable work.

Startup rebases the frame clock, installs the exact stored synchronized time and acquires its own simulation hold before native/module initialization, `OnInit`, world restoration and `OnStart`. Completion releases only that startup ownership; a project can reapply a durable named hold on the starter thread without an intervening clock advance. `IsSimulationPaused()` reports the current pause. `GetSessionState()` reports `Starting`, `Running`, `Paused`, `Stopping`, `Stopped` or `Failed`; startup failure remains failed through teardown. Health output includes the same state.

`ServerEngine::CreateSnapshot()` reaches quiescence, checks eligibility and returns no state/payload when blocked. Eligible captures flush exact entity id/time and return the database bytes plus `ServerSnapshotState` **format 4**: compatibility/metadata versions, synchronized time, entity and issued timer-id boundaries, four RNG words, named time events and active movement. Timer records carry their stable id, owner type/id, function name and exact callback alternative, remaining delay, repeat interval and `any` payload. Restore re-hashes names and resolves the concrete owner signature in the new script system. Reserving the issued-id boundary before initialization prevents reuse of completed timer ids. A restore re-creates the captured timers before the init events that could re-arm them: a global timer before `Game.OnInit`, an entity's timer after its world is loaded and before its own init event. An init handler that re-arms behind a `CountTimeEvent` guard therefore finds the captured timer and does not add a second one (`ServerEngineSnapshotRestoresEntityTimersBeforeInitEvents`). An event executing or suspended in `await`/`Yield` blocks capture through finalization, even after its script has completed: its context changes and next deadline have not yet been committed.

Movement records carry critter/map identities, map size, speed, path/control steps, offsets, elapsed/whole time and the movement lease. Restore rebases progress onto the new monotonic clock, preserves the lease and queues the movement driver without replaying `OnCritterStartMoving`. Capture blocks timers/movements whose owners cannot be reached by ordinary persistent-world restoration: transient entities, detached roots, player critters excluded from the map restore list (and their descendants), and attached movement are unsupported. A stored location that the server has left in the database or unloaded blocks capture too (`UnloadedLocations`): the payload is the whole database, so a restore would bring that location back as well. A node of a server network neither creates nor restores a snapshot. Durable database records alone do not imply automatic runtime restoration. An absent owner, changed map/type or unresolved timer function fails startup rather than silently dropping captured work. Invalid ids, duplicate records, negative sub-millisecond remaining delays, malformed paths and non-finite timing fail manifest validation before database restore.

Runtime-only AngelScript contexts, delayed closures, delegate-bound time events and unfinished engine-observed Managed tasks or queued continuations block capture. Native embedders register pure `RegisterSnapshotEligibilityCheck()` callbacks for their own runtime-only state. Each issue needs a nonempty identifier of at most 128 bytes without NUL and a positive count; equal identifiers merge with overflow checking. Such callbacks run under quiescence and must not re-enter server control. Detached project background work and arbitrary managed object graphs are not automatically classified or serialized.

The Engine returns plain state and bytes; it does not provide `ReadServerSnapshotState()` or a container parser. Static `ServerEngine::ValidateServerSnapshotState(state)` applies the restore's structural manifest checks without a world, so an embedder can reject a malformed stored state with `ServerSnapshotException` before stopping its live session. The embedder owns strict manifest parsing, storage, integrity, atomic publication, slots, UI authority and reconnect identity. Construct a fresh `ServerEngine` with the paired `ServerSnapshotRestore`; it validates format/compatibility/metadata and RNG synchronously, restores the payload before loading the world and compares exact stored time/id before game hooks. Format 1 and donor formats 2/3 require an explicit project conversion or recapture with matching resources; there is no fallback reader. A failed restore must be discarded rather than reused as a running session.

`ServerEngineSimulationPauseOwners`, `WorkerPoolTypedHolds`, `TimeEventRestartFromRecordedName` and `ServerEngineSnapshotRestoresTimerAndLeasedMovementExecution` cover ownership, held deadlines, concrete timer signatures and actual resumed execution. `Lock()` / `Unlock()` retain their diagnostic semantics and do not freeze clocks.

Script-exported map critter queries (`Map.GetCritters(...)`, "who sees" variants, and property-filtered lookups) rely on the map access validation performed by the script dispatch layer: callers must already hold map coverage, and concurrent map membership mutation under that cover is a bug to surface rather than mask by taking extra critter refs.

**Enumerating independent roots so the caller can cover them.** Three things a native call graph touches are *not* reachable through the map/location ancestry the caller already holds, so the script cannot derive them from the entities it covers — the engine has to let it read them first:

- **Map spectators.** Destroying a map and unloading a location eject each spectator (`MapManager::EjectSpectators()`) with `ValidateEntityAccess(player)` + `Player::ResetViewMap()`, and a spectator `Player` is a separate root, not a map descendant. `Map.GetSpectatorPlayers()` returns the map's current spectators (the `_spectatorLock`-guarded owning snapshot also used by the broadcast fan-out) so a caller preparing a map/location destroy or a location unload can cover them and re-read the list to prove the membership did not change while it was acquiring that cover.
- **Off-map group members.** A critter off the map belongs to an off-map group whose other members are independent `Critter` roots that its own cover does not include, and each `Send_AddCritter(member)` validates the **member**. `ServerEngine::SendCritterInitialInfo()` therefore does **not** fan the group out: it sends only the critter itself, and the group fan-out is the separate script-driven `Critter.SendOffMapGroupInfo()` export, which validates every member of `Critter::GetOffMapGroup()` before its first send (so an incomplete cover throws instead of half-delivering the group) and throws `Critter is on a map` for a mapped critter. This split exists because the critter to attach is commonly chosen *inside* the login/attach callback, after the caller's cover was prepared — the caller could not have covered a group it did not yet know about. `Critter.GetOffMapGroupIds(uint64& revision)` returns the member ids plus the group's membership revision (empty with revision `0` for a critter without a group). Membership lives in a shared `OffMapGroup` object — one instance per group, held by every member — whose `shared_mutex` makes a read taken under one member's cover safe against a join/leave performed under another member's cover. `MapManager` draws every revision from one per-engine monotonic counter, so a group's revision changes on every membership change and never equals a revision reported earlier for this or any other group. A caller resolves the reported ids, covers them, then re-reads ids and revision; an unchanged pair proves the cover it acquired is the current membership of the same group, because a critter that moved to another group reports a different revision. There is no separate trip identifier. `Critter::GetOffMapGroup()` correspondingly returns an owning copy taken under that lock rather than a live span.
- **Spectated map.** A spectating `Player` holds no parent link to the map it views, so `Player.GetControlledCritter()` does not reach it and the player's own cover does not include it. `Player.GetViewMapTarget()` returns the map the player currently spectates (null when it spectates none), so a caller rebuilding a player's dependency graph — reconnect above all — covers that map and re-reads the handle to prove the view did not change while it was acquiring that cover.

None of these exports changes cover on the script's behalf: all three are ordinary reads under the receiver's cover, which the script dispatch layer validates before the export body runs.

Property serialization through `Properties::StoreData()` returns pointer/size lists backed by the entity's live property storage plus the per-call send cache. Callers copy those chunks immediately into network or persistence buffers and must already hold the entity cover that protects property reads. ThreadSanitizer builds annotate the engine's custom `EntityLock` so this external cover is visible to the sanitizer without adding per-property snapshot copies.

**Sync-free server→client broadcasts (the "rassylka").** A broadcast to observers/spectators is the one place where a sender legitimately cannot hold the recipient's cover — the fan-out runs under the **subject** critter's (or map's) cover only, then must reach every recipient's player. The whole broadcast surface is sync-free: property, movement (`Send_Moving`/`Send_MovingSpeed`/`Send_MovingLease`), facing (`Send_Dir`), inventory move (`Send_MoveItem`), teleport (`Send_Teleport`), attachments (`Send_Attachments`), and observer remote calls (`Send_RemoteCall` through `Critter::Broadcast_RemoteCall`), plus their serialization helpers `SendItem`/`SendInnerEntities`/`SendCritterMoving`. The pattern:

- **Recipient sends validate the SUBJECT, not the recipient — and `this` always carries its own explicit marker.** Two independent decisions, both stated at the top of every send: (1) the **`this`-marker** declares how the method treats its own entity — a recipient send writes only the recipient's connection and never reads recipient state, so its `this`-marker is `FO_VALIDATE_ENTITY(NONE)`. This marker is **mandatory and is not implied by the value check** — `FO_VALIDATE_ENTITY_ACCESS_VALUE(x)` validates `x`, it is *not* a `this`-decision, so every send pairs the two: `FO_VALIDATE_ENTITY(NONE);` then `FO_VALIDATE_ENTITY_ACCESS_VALUE(subject);`. (2) The **subject validation**: every send is handed an entity it serializes or reads — even just its id — and validates it via `FO_VALIDATE_ENTITY_ACCESS_VALUE(subject)` (= the null-tolerant throwing `ValidateEntityAccess(subject)`). The subject *must* be in sync, and the broadcaster holds its cover for the whole fan-out so the check passes — an uncovered subject is caught (a `ScriptException` reported at the job/script frontier, which continues; escaping a `noexcept` send still terminates the process). This is **intentionally aggressive diagnostic validation**: validate every sent entity to surface every desync immediately (this validation layer is temporary and will be removed after the multithreaded logic system stabilizes; see the TODO below). The recipient connection is guarded by a per-player `_connectionLock` so a concurrent reconnect `SwapConnection` cannot swap `_connection` mid-write. It is a **plain `mutex`, not a `shared_mutex`**: same-player sends already serialize on the connection's own single output-buffer lock (`ServerConnection::_outBufLocker`, held by the `OutBufAccessor` for the whole `WriteMsg`), so a shared "many concurrent send readers" lock would buy nothing — and `mutex::lock()` is cheaper on the hot path than `shared_mutex::lock_shared()`. Cross-player concurrency (the actual win) comes from each player owning its own lock; sends and `SwapConnection` both take it exclusively, and no send re-enters it (the `SendItem`/`SendInnerEntities`/`SendCritterMoving` helpers take the already-opened buffer as a parameter, so a non-recursive mutex cannot self-deadlock). `is_chosen` is a lock-free atomic identity compare against `Player::_controlledCr` (no deref). Only sends that are handed **no entity at all** — `Send_TimeSync`/`Send_InfoMessage`/`Send_PlaceToGameComplete` (no entity), `Send_RemoteCall` (a name + opaque payload; the outbound remote-call channel — the recipient may be uncovered and mid-reconnect, so the send pins the live connection under `_connectionLock`), `Send_Ping`/`Send_HandshakeAnswer`/`Send_InitData`/`Send_UpdateFileData` (connection-stage protocol replies, isolated in `Player` so no code outside `Player` writes a player-directed `NetMessage`), `Send_RemoveCustomEntity` (a bare `ident_t`), and `Send_SomeItems` (a span — each item is validated downstream in `SendItem`) — are pure `FO_VALIDATE_ENTITY(NONE)` with no value check. (The validation gap the subject check closes: `StoreData`/`GetRawData` do **not** validate entity access, so a send serializing a subject through them must validate the subject explicitly.) The `Critter::Send_*` forwarders (per-critter "send to my own player") follow the same two-marker shape: `FO_VALIDATE_ENTITY(NONE)` for the *recipient* critter (`this`) plus `FO_VALIDATE_ENTITY_ACCESS_VALUE(subject)` for the forwarded subject. They must **not** validate the recipient critter (the old `this`-check fired spuriously on an uncovered NPC group member with no player during `DestroyCritter` cleanup — the subject being removed is covered, only the recipient was not), and they read `_player` atomically before forwarding.
- **Fan-outs resolve a refcount-pinned recipient set.** `Critter::Broadcast_*` / `SendAndBroadcast_*` and the generic `SendAndBroadcast(ignore_player, player_callback)` build `Critter::GetBroadcastRecipients(ignore_player)` under the subject cover: each observer's player via `Critter::GetPlayerForSend()` (the no-validate, link-lock-protected `TryAddRef` accessor mirroring `ServerEntity::GetParentRaw`) plus map spectators via `Map::GetSpectatorPlayersForSend()` (a `FO_VALIDATE_ENTITY(NONE)` snapshot guarded by the map's `_spectatorLock` `shared_mutex`, so the broadcaster needs neither the observer's nor the **map's** cover). The pinned vector of `refcount_ptr<Player>` keeps every recipient alive through the lock-free dispatch (`GetBroadcastRecipients`/`GetMapSpectators`/`GetSpectatorPlayersForSend` return an owning `refcount_ptr` vector; `ref_hold_vector` is reserved for the transient `copy_hold_ref(...)` loop-helper use).
- **Property broadcasts read the subject live.** Every property broadcast trigger fans out the ordinary `Player::Send_Property(type, prop, subject)` to each pinned recipient: it validates the **subject** (`FO_VALIDATE_ENTITY_ACCESS_VALUE`), reads the subject's serialized bytes live via `Properties::GetRawData` (safe because the broadcaster holds the subject's cover for the whole fan-out), and writes only the recipient's connection under `_connectionLock`. The triggers: critter/critter-item (`Critter::Broadcast_Property`), global (`OnSendGlobalValue` → all players), map (`Map::SendProperty` Map case → map critters + spectators), location (`OnSendLocationValue` → `Map::SendProperty` Location case for each map in the location → map critters + spectators), and custom entity (`OnSendCustomEntityValue` → viewers resolved by the covered `ForEachCustomEntityView`, then dispatched lock-free). (A byte-snapshot optimization — capturing the payload once under the subject's cover and blitting it lock-free — was prototyped and reverted; the live-read fan-out is the current shape.)
- **TSA-guarded.** Both fine-grained locks are Clang [Thread Safety Analysis](../../../ThreadSafetyAnalysis.md) capabilities (`fo::mutex` / `fo::shared_mutex`), and the state they guard carries `FO_TSA_GUARDED_BY`: `Player::_connection FO_TSA_GUARDED_BY(_connectionLock)` and `Map::_spectatorPlayers FO_TSA_GUARDED_BY(_spectatorLock)` (each lock declared before the field it guards). Every lock-free path holds the lock via `scoped_lock`/`shared_lock`, so TSA statically enforces the guard on exactly the threads that lack the entity cover. The accessors that legitimately reach the guarded state under the **entity cover** instead — the cooperative scheme TSA cannot model, and which also excludes the swap/mutation — are `FO_TSA_NO_ANALYSIS` with a comment: `Player::GetConnection` (hands the pointer to entity-cover callers), `Player::SwapConnection` (cross-object `other->_connection` swap), `Map::HasSpectatorPlayers` / `Map::GetSpectatorPlayers` (leak a span), and the single-threaded `~Map` teardown invariant. The `Map::AddItem` / `RemoveItem` / `SendProperty` (MapItem) spectator legs route through `GetSpectatorPlayersForSend()` (which takes the shared lock) rather than touching `_spectatorPlayers` directly, so they stay TSA-clean without an escape hatch.

This is why `Critter::_player`, `Player::_controlledCr`, and `Player::_sendIgnoreEntity/_sendIgnoreProperty` are atomics published under their owner's cover — the broadcaster reads them without the recipient's cover. Message ordering survives because recipient resolution stays under the subject cover (the visibility grant `MapManager::ProcessVisibleCritters` inserts an observer into the reverse-visible set and the broadcast reads that set both under the subject cover, so a delta can never be enqueued ahead of its AddCritter; AddCritter ships a full snapshot, so even a reordered client message self-heals — the client decoder drops an unknown-entity message rather than faulting).

**Covered-by-design exceptions (intentionally NOT sync-free).** Sends that read the **recipient's own** state stay validated, because that state needs the recipient's cover by construction — they are single-recipient sends issued under that cover, not broadcast distribution: `Send_LoginSuccess` (serializes the recipient itself), `Send_ViewMap` (reads the recipient's own `_viewMap`), `Send_AddCritter` (reads the recipient's controlled-critter visibility mode; sent from the visibility grant / map-load / transfer, which hold the recipient's cover — convertible only by threading the grant-computed vis-mode through its call sites). Every other `Player::Send_*` is **recipient-lock-free** (`this`-marker `FO_VALIDATE_ENTITY(NONE)` — the recipient is never validated): every one that is handed an entity validates that **subject** via `FO_VALIDATE_ENTITY_ACCESS_VALUE`, including the ones that read only the subject's id (`Send_RemoveCritter`/`Send_CritterVisibilityMode`/`Send_RemoveItemFromMap`/`Send_ChosenRemoveItem`/`Send_Teleport`) alongside the ones that serialize it (`Send_Property`/`Send_AddObservedCritter`/`Send_Moving`/`Send_MovingSpeed`/`Send_MovingLease`/`Send_Dir`/`Send_MoveItem`/`Send_Attachments`/`Send_LoadMap`/`Send_AddItemOnMap`/`Send_ChosenAddItem`/`Send_AddCustomEntity` and the `SendItem`/`SendInnerEntities`/`SendCritterMoving` helpers). Only the sends handed **no entity** are pure `FO_VALIDATE_ENTITY(NONE)` with no value check: `Send_RemoveCustomEntity` (a bare `ident_t`), `Send_InfoMessage`, `Send_PlaceToGameComplete`, `Send_TimeSync`, `Send_RemoteCall` (a call name and an already serialized payload), and `Send_SomeItems` (a span — each item is validated in `SendItem`). `Map::SendProperty`'s **MapItem** case and the `Map::AddItem`/`RemoveItem` item-appearance loops are also covered-by-design: not pure fan-outs but per-critter notify-and-react loops (`AddVisibleItem`/`RemoveVisibleItem` + a re-entrant `OnItemOnMap*` event with an early-return on item-context change), which require each critter covered; their spectator legs are lock-free. The critter destructor's teardown-invariant diagnostics likewise read only raw members (no validating accessor) so a refcount-driven `~Critter` on a worker thread outside the critter's cover cannot fault.

`FO_VALIDATE_ENTITY(...)` declares a method's preconditions:

| Flag | Required state | Violation |
|---|---|---|
| `LOCKED` | current sync context covers `this` | recoverable `ScriptException`; a `noexcept` escape still terminates |
| `NOT_DESTROYED` | entity is not destroyed | `FO_STRONG_ASSERT`, because script dispatch already rejects a destroyed receiver |
| `NOT_DESTROYING` | entity is not mid-destruction | `FO_VERIFY_AND_THROW`; a `noexcept` method that must tolerate teardown uses an explicit verify-and-return path |
| `NONE` | no entity-state precondition | no check |

Manual server-side entity methods that read or mutate their own entity state declare the `LOCKED` precondition at method entry. Generated C++ property accessors validate the owning entity through `FO_VALIDATE_ENTITY_ACCESS_VALUE(entity)` before touching storage. Low-level raw `Properties` access remains reserved for serialization, loading, tooling, and paths with their own storage-access contract. Validator, persistence, and lock-mechanism internals use explicit `FO_VALIDATE_ENTITY(NONE)` escape hatches so validation cannot recurse while proving cover or reporting a fault.

Two ordering contracts follow from this model. **(1) Script-export functions validate an entity argument before its first property read.** Property accessors are `noexcept`, so the throwing validator inside one cannot be recovered — an uncovered read there terminates the process. Every `FO_SCRIPT_API` function that reads a property of an entity argument therefore calls `ValidateEntityAccess(arg)` first, converting a caller's sync-scope violation into the recoverable frontier `ScriptException`; the `Server_Game_DestroyCritter(s)` family is the reference pattern. **(2) Ordinary manager entry points consume caller-owned cover; they do not acquire a missing container/holder.** The script caller covers every existing destination, source holder, map/location, or destroy dependency before crossing the native boundary. Manager code may use `EnsureEntitySynced()` only to retain the own lock of an entity already in that package across a detach or reparent. A genuinely fresh unpublished entity is different: `EntityManager::CaptureFreshEntity()` uses the private `EnsureFreshEntitySynced()` boundary before publication, without granting access to any pre-existing dependency. An omitted existing container or holder is therefore a caller error that fails validation; native create/destroy code must not repair it by replacing or widening the cover.

Script-facing typed destruction is handle-only. `Game.DestroyEntity`, `DestroyItem`, `DestroyCritter`, `DestroyLocation`, `DestroyMap`, and the bulk `DestroyEntities` / `DestroyItems` / `DestroyCritters` variants accept a live handle or handle array, never an id. A project that stores only an id must resolve it with the matching `Game.Get*` lookup, narrow the nullable result, acquire the entity and required parent cover, and pass that handle. `Game.DestroyUnloadedCritter(ident)` is intentionally id-based because an unloaded persistent critter has no live handle; it returns successfully when the `Critters` collection no longer contains that id, making cleanup retries idempotent, and deletes the stored row otherwise. `Critter.DestroyItem(hstring|ProtoItem[, count])` selects inventory content by prototype rather than destroying an arbitrary entity by id.

TODO: remove the entire entity-access validation system after multithreaded logic stabilization; it is a high-overhead diagnostic layer, not a permanent runtime safety mechanism. If any `LOCKED` or `FO_VALIDATE_ENTITY_ACCESS_VALUE` check fires, fix the owning top-level path (job dispatch, script entry, sync widening, entity creation/registration, or holder transfer) so the entity cover is acquired before the code can reach the checked access at all. Do not treat the checked method or property accessor as the synchronization boundary unless that method is itself the top-level entry point.

Connected players are processed by keyed `WorkerPool` jobs. `OnPlayerConnected()` submits a `NotLoggedInPlayerJob()` for the temporary player object, and `OnPlayerLoggedIn()` cancels the not-logged-in job key and submits the logged-in `PlayerJob()`. `Player.HardDisconnect()` and other hard-disconnect paths only mark the underlying connection as disconnected; logged-in player teardown (`OnPlayerLogout`, critter detach, view reset, destroyed mark, and unregister) belongs to the next `PlayerJob()` pass through `ProcessPlayer()`. Code that continues after a script-visible player event should validate possible connection/control changes, but it should not treat hard disconnect as an inline player-destruction path. A `NetBufferException` raised while either job reads its connection's input is the peer's framing fault: the job logs a warning and hard-disconnects only that connection, and every other exception type still reaches the exception reporter (see [Inbound hardening](../authority-and-networking/#inbound-hardening-untrusted-client-server)).

`WorkerPool` runs due jobs in the order of their deadlines, with one exception for player input. A woken `PlayerJob()` or `NotLoggedInPlayerJob()` becomes due at the moment of the wake, so in strict deadline order it would wait behind every world job that is already late. A free worker therefore takes the earliest due input job ahead of older due world jobs, but only every other time: the job after an overtaking one is always the oldest due job, so a flood of input cannot stop movement and time events. Input jobs keep their own order, and a held or not yet due input job never overtakes. The rule only shortens the wait for a worker. A job that has started still waits for the entity locks it requests.

`SwitchPlayerCritter()` sends the new critter's initial info before `OnPlayerCritterSwitched`. `OnCritterSendInitialInfo` can re-enter scripts and detach or switch the player again, so the switch notification is emitted only if the player still controls the same critter after initial-info scripts return. Switching to no critter sends `RemoveCritter`, detaches the previous chosen server-side, and sends `AddCritter` for the same entity as an ordinary non-chosen view. An active client therefore clears `HasChosen` immediately without making the still-loaded critter disappear. Initial info for a critter off the map covers only that critter — the script attaching it delivers the rest of its off-map group with `Critter.SendOffMapGroupInfo()` (see the independent-roots section above).

`Critter.IsPlayerOffline` reports that a player-controlled critter has no attached player. It is an ordinary synced property (`Common PublicSync`, not `Mutable`) that the server maintains: `Critter::MarkIsForPlayer()` sets it, `AttachPlayer()` clears it before it publishes the player link, so the attaching player receives the connected state with its own critter, `DetachPlayer()` sets it after unlinking, so only observers receive that change, and `UnmarkIsForPlayer()` clears it. Clients read it through `Critter.IsOffline()`, which also requires `ControlledByPlayer`. The Engine sends no other connect or disconnect notification for a critter.

Typed entity destruction has a single active owner once the target is marked `Destroying`. `OnItemFinish`, `OnCritterFinish`, and `OnLocationFinish` handlers may observe the entity and may issue redundant destroy calls, but they must not complete the same teardown inline; the native owner asserts that the entity still exists after the finish event. Map and location destruction apply the same rule across the owning pair. Once `DestroyMap()` marks a map as destroying, scripted events in that flow may not destroy the owning location to take over the same map; `DestroyLocation()` asserts that none of its maps is already in another destroy-flow before it marks them. `OnMapFinish` and `OnMapRemoved` handlers therefore run while the map still exists, but native continuation asserts that the same map and location were not destroyed behind the current owner. Map content destruction may still detach an already-`Destroying` non-player critter from the map without issuing another finish event; this only completes the map containment edge when the critter's own destroy owner is still active. For the same reason, removing an item from a critter that is already `Destroying` (inventory teardown inside `DestroyCritter`) does not fire `OnCritterItemMoved`: the item is being destroyed with its owner rather than relocated, and re-entering scripts there would let an item-movement handler attach a new inner entity (for example a modifier `StartEvent`) to the already-destroying critter, which the entity layer rejects. Normal item moves on a live critter still fire the event.

`WorkThread` and `WorkerPool` each expose a raw completed-job counter through a `GetDiagnostics()` snapshot. `ServerEngine` keeps a separate throughput counter for jobs that should be visible in server stats: the `_starter` initialization sequence is excluded, and recurring service jobs that mostly reflect scheduler cadence (`SyncPointJob`, `TimeEventJob`, `FrameTimeJob`, `HealthFileJob`, and `HealthFileWriteJob`) are excluded too. The always-open Info summary reports jobs per second, jobs per minute, total completed visible jobs, and CPU load for the machine and current process. The separate `Performance details` panel is closed by default and expands raw per-executor job counts, worker-pool internals, and per-core system CPU load. Job throughput is the live server cadence metric. `Tracy` shows it as the "Server jobs per second" plot.

`WorkerPool::GetDiagnostics()` also reports the backlog: `OverdueJobs` counts due jobs that still wait for a worker, without the held ones, and `LongestOverdue` is how late the oldest of them is. `Performance details` and the health file show both as `Worker pool overdue jobs` and `Worker pool longest overdue`. A backlog that does not shrink means that `Server.WorkerThreads` is too small for the load or that workers wait on entity locks; compare it with the process CPU load to tell the two apart. On a node of a server network the health information ends with [rows about the node](server-network.md#what-an-operator-sees).

A player job takes the lock of its player before it reads the input. When that wait lasts 200 ms or longer, the server logs `Player job lock wait` with the peer, the player and `wait_ms`. An `RPC runtime warning` with `cause=input-queue` next to this line means that the input waited for a lock, and more worker threads will not help. The same warning without it, while the health file shows overdue jobs, means that no worker was free.

`FrameTimeJob` updates the engine `FrameTime` cache on a dedicated high-frequency `Server.FrameTimePeriodNs` cadence. Server movement uses this cached frame time for `MovingContext` start times, speed changes, step advancement, and outgoing movement snapshots instead of calling `nanotime::now()` in those hot paths.

Every frame writes frame-time properties while holding the `Game` entity lock exclusively, then pumps script continuations. A microsecond-scale period therefore adds contention for every reader of `Game` properties without improving movement; tune this cadence as a lock and worker-load setting, not only a clock precision setting.

Managed `Sync` acquisition/restoration helpers publish an externally returned `false` to `Sync.OnFailure` (`Action<Sync.FailureInfo>`). No subscriber means no snapshot, entity-context read, or stack capture. With subscribers, each receives the same immutable operation, caller file/member/line, terminal reason/helper location, entity IDs and lifecycle snapshots, proto IDs, and managed stack. Subscriptions are synchronous and unsampled; an observer must not acquire cover, mutate gameplay state, or use `async void`. Its exception is reported and counted without suppressing other observers or changing the helper's `false`. Successful calls, recovered internal retries, probes, and best-effort cleanup are silent; native acquisition exceptions still propagate. This event proves a particular call refused cover, not that a gameplay transaction failed or rolled back. Validate with `dotnet run --project Source/Scripting/Managed/SyncTests/FOnline.Sync.Tests.csproj` and the embedding project's subscriber route.

`Sync.OnRetry` records reason and caller/retry sites, including nested helpers. External loops use `Sync.ReportRetry(reason)`. No subscriber means no allocation; frequency distinguishes handoffs from later-frame waits.

CPU percentages come from `platform::get_cpu_usage_snapshot()`: `ServerEngine` samples it about once per second and diffs consecutive snapshots. System load is the busy fraction of the whole machine (and per core); process load is this process's share normalized to one machine's worth of capacity, while `Performance details` also shows the un-normalized "process core load" (which can exceed 100% on multiple cores, like `top`).

The stat fields are updated on `_mainWorker` (inside `SyncPointJob`) and read only on `_mainWorker` itself (`GetHealthInfo()`) and by the visible server app's `DrawGui`, which reads them behind `Lock()` (serialized against the main worker by the sync point). Because nothing reads them from another thread, the fields are plain (no atomics needed).

## Agent host

With `Agent.Enabled`, a server built with the agent host creates it in the `ServerEngine` constructor and starts it in `InitDoneJob()`. Its queued calls run in the keyed `AgentDispatchJob()` of `WorkerPool`, which keeps working while the simulation is paused. Native code reaches the host through `ServerEngine::GetAgentHost()`, scripts through `Game.Agent*`. See [Embed the agent host](../../how-to/project/agent-host.md).

## Server events

`ServerEngine` declares script-facing events for lifecycle, players, critters, maps, locations, items, movement, and static-item triggers. Important event groups include:

- lifecycle: `OnInit`, `OnGenerateWorld`, `OnStart`, `OnFinish`;
- roles: `OnRoleClaim`, `OnRoleRelease`;
- player flow: `OnPlayerLogin`, `OnPlayerLogout`, `OnPlayerCritterSwitched`;
- player-controlled motion: `OnPlayerMovementAuthority`, `OnPlayerMoveCritter`, `OnPlayerDirCritter`;
- critter motion/lifecycle: `OnCritterMoved`, `OnCritterStartMoving`, `OnCritterStopMoving`, `OnCritterTransfer`, `OnCritterPreLoad`, `OnCritterInit`, `OnCritterFinish`, `OnCritterLoad`, `OnCritterUnload`, `OnCritterSendInitialInfo`;
- map/location lifecycle: `OnLocationStartupLoad`, `OnLocationInit`, `OnLocationFinish`, `OnLocationLoad`, `OnLocationUnload`, `OnMapInit`, `OnMapFinish`;
- map presence: `OnMapCritterIn`, `OnMapCritterOut`, `OnOffMapCritterIn`, `OnOffMapCritterOut`;
- item lifecycle: `OnItemInit`, `OnItemFinish`, `OnCritterItemMoved`;
- static item trigger: `OnStaticItemWalk`.

`Player` also declares its own `OnLogout` and `OnCritterSwitched` for handlers of one player.

These are engine extension points. The scripts that implement actual game rules belong to the embedding project.

All three login entrypoints (`LoginPlayerToNewRecord`, `LoginPlayerToExistentRecord`, and `LoginPlayerToTempSession`) preserve a client-visible failure boundary specifically for `OnPlayerLogin`: if the event chain stops (including because a subscriber throws), the server queues `EngineInfoMessage::NetLoginScriptFail` on the connection that owns the active attempt before requesting its graceful disconnect. Other exceptions still unwind through the entrypoint's rollback guard and retain the existing hard `DisconnectReason::LoginFailed` path. The embedding client is responsible for turning an unexpected connection failure during an unfinished login attempt into a general localized error; exception text and stack details are never sent to the client.

`LoginPlayerToExistentRecord()` takes a player who is not in memory only after it has claimed the player's record. When the claim is refused, the method throws before it touches the connection, so the project can still answer the client and try the login again. The exception names the reason: another node owns the player, the record does not exist, another job of this server loads or unloads the player, the server is stopping, or the database has not answered. A single server gets every claim without a request, so there an id without a record is found only later and ends in the hard disconnect.

A player record stores the player's name as `_Name` beside its persistent properties. `LoginPlayerToNewRecord` writes it, `LoginPlayerToExistentRecord` restores it before registering the player, and `Player::SetName` (script `Player.SetName`) updates it whenever the player has a record, so a renamed player keeps the new name at the next login. A temporary-session player has no record; its name lives only in memory.

`OnCritterPreLoad` is the persistence-migration boundary. `EntityManager` fires it once after the critter properties, inventory, and inner entities have been restored, while the critter is registered but still detached from any map. The event precedes map or off-map group entry, `OnCritterInit(cr, false)`, visibility processing, and `OnCritterLoad`. New critters do not receive it. Player-bound loads mark the critter `ControlledByPlayer` before the event, so handlers observe the real controllable state. Map transfers are locked for the callback, so handlers can normalize persisted state and inventory without relocating the critter. The critter has no off-map group yet, and while a location is loaded its other critters may still wait for their own event, so handlers must confine themselves to the critter's own persisted state and inventory — resolving, loading, or relocating other persisted entities is not supported at this boundary. Before the critter has its place it can't be attached to another critter, nobody can be attached to it, and no player can take control of it. A location that is being loaded can still be refused, so the Engine keeps it as it is stored until every critter is in its place: a transfer into or out of the location throws, none of its critters can be given to a player, the location and its maps can't be destroyed, and neither they nor the critters can be made temporary. A handler that has to remove the location does it in `OnLocationInit`. A handler may explicitly destroy the restored critter as a clean migration drop: its location loads on without it, while the direct load of that critter ends in `ServerEngine::LoadCritter()` with an exception; pruning outside references to the dropped id (rosters, follower links) stays with the embedding project. A handler that may reject the load returns `EventResult`: its `StopChain` or exception stops the event chain and refuses the critter together with the location that is being loaded, so nothing partly migrated stays in memory; the persisted records are kept. A Managed handler without a result cannot reject the load: its fault is reported and the load continues.

`MapManager::Transfer()` emits `OnCritterTransfer` only after the critter transfer, attached-critter transfers, and final visibility refresh finish. Nested event paths may destroy the transferred critter or previous-map argument before that final notification attempt; `ValidateEntityAccess()` accepts that state and event dispatch suppresses script callbacks whose entity arguments are already destroyed. While the transfer lock is held, the critter's target map/global ownership remains an asserted invariant rather than a recoverable branch.

For a transfer between maps, exit events run while the source still owns the critter. After the events, the transfer validates the destination map before searching it for a safe hex, or resolves the destination off-map group: the group of the named group critter, or a new group. If that preparation throws, the source still owns the critter. Earlier movement changes, detachment of attached critters and callback effects can remain.

`Critter.LeaveOffMapGroup()` splits an off-map critter into its own group. Cover all members first with `Sync.WidenCritterWithOffMapGroup`. A mapped critter or a locked transfer raises a script exception. A lone member retains its group and revision without an event. Otherwise `OnOffMapCritterOut` sees the original group, both groups get fresh revisions and each side loses visibility of the other. There is no map load or `OnOffMapCritterIn`. The caller owns any project-specific trip registration and movement state. The native `MapManager::RegroupOffMap` uses an empty target ID for this split. A missing nonzero target still leaves the group intact.

When the critter is already off the map, `Critter.TransferToOffMapGroup(groupCr)` regroups it without a transfer. `OnOffMapCritterOut` sees the original group; the target group is resolved only after that event. If the callbacks destroyed the group critter, moved it onto a map or already merged the two groups, the critter keeps its group. Otherwise it leaves its group and joins the group critter's group, and both groups take new revisions. As before, it sends group membership updates without firing `OnOffMapCritterIn`. Like a transfer, it rejects a critter whose map transfers are locked. `CritterTransferKeepsSourceWhenDestinationPreparationFails` and `CritterRegroupKeepsGroupWhenExitChangesLeader` cover both paths, and `OffMapGroupRevisionsChangeWithMembershipAndNeverRepeat` covers the revision contract.

Script event handlers may re-enter item movement while an item is already in its committed add state. Native helpers that report a completed move therefore validate the final ownership after firing the event: `AddItemToCritter()` throws if the committed item no longer belongs to the target critter, `CreateItemOnHex()` / script `Map.AddItem()` throw if the created item no longer belongs to the target map hex, and `MoveItem(..., Map*)` returns it only if it still belongs to the target map. A partial-stack `MoveItem()` splits the source before delivery, and the split's init event can re-enter scripts and destroy the destination; if it does, the helper folds the split count back into the surviving source stack and destroys the undeliverable split item, so a failed split move is lossless rather than leaving an orphaned `Nowhere` item. `ChangeItemSlot()` swap notification still attempts the second `OnCritterItemMoved` after the displaced-item event, even if that handler moves or destroys the original moving item; redundant or stale notifications are handled by the event path and final item ownership. Map-item add, visibility, and property broadcasts snapshot the item's map/hex context; if `OnItemOnMapAppeared`, `OnItemOnMapDisappeared`, or `OnItemOnMapChanged` moves, destroys, or otherwise detaches the item from that context, the outer broadcast stops before notifying more observers or spectators. Removing an item from a holder fires events after the item has already been detached, so handlers can destroy that detached item, but ordinary script movement APIs require a current holder and do not move `Nowhere` items.

Walk trigger processing is scoped to the critter's current trigger context. If `OnStaticItemWalk` or an item's `OnCritterWalk` moves, transfers, destroys, or otherwise detaches the critter from that context, `VerifyTrigger()` stops processing the remaining triggers from the old map/hex. A static item the map instance has removed contributes no trigger at all, because `VerifyTrigger()` reads the same per-instance static overlay as the rest of the static queries. A critter crosses triggers with its whole footprint (the hexes that block movement; just its own hex when `Multihex` is 0). A step enters a trigger when any hex of the new footprint lies on it and no hex of the old footprint did, and exits it when no hex of the new footprint remains on it, so sliding along a trigger that spans several hexes fires nothing. Identical triggers that touch each other by a hex of their footprints (same prototype and the same properties apart from the placement properties `Hex`, `Dir` and `MultihexMesh`) count as one trigger, so a step between them fires neither an exit nor an entry; triggers that differ in any other property stay separate. A trigger that covers several footprint hexes fires once per phase. This is the default `GroupBoundary` value of the item property `TriggerPolicy`; `ItemBoundary` fires for each item separately, and `EachStep` repeats the entry on every step inside the trigger (see [movement trigger policy](../../how-to/content/map-format.md#movement-trigger-policy)). A step costs about 2 microseconds with a footprint of 0, wherever the trigger band is and however large it is, and about 20 to 35 microseconds with a footprint of 2, because both footprints are scanned; stepping between touching identical triggers costs about 25 microseconds, and about 120 microseconds when each is a block of 200 hexes, because their properties are compared. `StaticTriggerWalkStepCost` (opt-in `[!benchmark]`, `TRIGGER_STEP_COST` lines) measures these cases.

### Restoring a critter on its stored map

`Game.LoadCritter(crId, forPlayer, map)` restores a player-controllable critter or an NPC directly onto its stored map. The two-argument `Game.LoadCritter(crId, forPlayer)` keeps the off-map path: the restored critter joins a new off-map group. The embedding project resolves and covers the target map; the engine does not load a map or choose a campaign location implicitly. Both overloads provide cover for the returned newly registered critter: registration captures it in the current synchronization context before publication.

For a preliminary destination lookup, read the raw `MapId` field of the `Critters` record with the existing `Game.DbGetRecord` API and validate the record and field value. Zero denotes off-map placement. This raw query applies neither entity/prototype migrations nor property defaults. The actual load still follows the ordinary migration/property-loading path and rechecks its resulting stored map id against the supplied map, so a stale or unmigrated preliminary lookup cannot silently place the critter on another map.

The restore rejects an already loaded id, a destroyed target, a different stored map id, or an out-of-bounds loaded position. It restores inventory and inner entities and sets the player-controllable flag according to `forPlayer` before `OnCritterPreLoad` runs while detached. Successful attachment preserves the loaded hex and direction and creates no off-map group. NPCs enter the map's NPC list and persistent critter-id list; player-controllable critters enter its player list. Restoration emits `OnMapCritterIn` after attachment, then runs `OnCritterInit(cr, false)`, visibility processing and `OnCritterLoad`. It does not perform an ordinary map transfer or emit `OnCritterTransfer` or `OnOffMapCritterIn`. A failed detached load, for example because a handler has destroyed or unloaded the target map, unregisters its partial runtime graph without deleting recoverable records. Destruction by a lifecycle callback stops later load phases. A callback that moves the surviving critter away from the requested map/hex or destroys the target makes the restore throw as a signal; its valid world/database effects remain, without rollback.

A critter that [belongs to a stored location](../persistence/#where-a-critter-comes-back) can't be loaded by its id, because it comes back with that location. In a server network a critter of another node is refused as well.

`ServerEngine::TryLoadCritter(cr_id, for_player, OwnershipResult& result)`, in scripts `Game.LoadCritter(crId, forPlayer, result)`, loads off the map and answers with an [`OwnershipResult`](server-network.md#answers) instead of an exception. When the initialization of the critter throws, the critter leaves memory again, as with `LoadCritter()`, and the answer is `Rejected`.

Native loading uses one `ServerEngine::LoadCritter(cr_id, for_player, nptr<Map> map = nullptr)` implementation. Omitting the map selects off-map loading into a new group; supplying it selects stored-map restoration. The two script overloads keep their existing signatures and cover requirements. Both paths call `MakePersistent(cr, true, true)` after load validation and before attachment to establish explicit persistence. Each path fires its destination entry event before init. Initialization precedes initial visibility processing, so subscriptions established during init observe the first appearances. Item-visibility fan-out retains the critter and map and stops if a callback destroys either or moves the critter to another map.

Native `EntityManager::LoadCritter(cr_id, for_player, details, result)` accepts an optional output borrow, `nptr<EntityLoadDetails> details`, before the final `EntityLoadResult& result`. Pass `nullptr` to omit the output. `StoredMapId` receives the stored map id as soon as all records of the critter have been read, before the critter is registered with an empty `MapId`, and also when the critter is refused as content of a location. `Owner` receives the name of the node that holds a refused critter. The caller compares the map id with the target map after preload and takes a critter that does not fit out of memory with `ForgetEntity()`, which keeps its records.

### Loading and unloading a location

The server restores the stored locations at start. `Game.OnLocationStartupLoad(locId, locPid, load)` asks about each of them first, and a handler that clears `load` leaves the location in the database. `StopChain` aborts the start, and so does an exception, except in a C# handler that returns nothing: its fault is only logged. A start from a snapshot asks nothing, because its runtime state belongs to the whole world. A node skips a location that belongs to another node.

At run time `ServerEngine::TryLoadLocation(loc_id, OwnershipResult& result)`, in scripts `Game.LoadLocation(locId, result)`, brings a stored location back with its maps, critters, items and custom entities. `ServerEngine::UnloadLocation(loc)`, in scripts `Game.UnloadLocation(loc)`, takes a location out of memory and keeps its records. Any answer but `Granted` means that this call has loaded nothing and left nothing in memory. `EntityManager` tells the cases apart with `EntityLoadResult`, and the callers of `ServerEngine` get them as an [`OwnershipResult`](server-network.md#answers):

| `EntityLoadResult` | Meaning | `OwnershipResult` |
| --- | --- | --- |
| `Loaded` | The part is in memory | `Granted` |
| `NotFound` | The part has no record | `NotFound` |
| `Dropped` | A migration rule has removed its prototype, or a script has destroyed it while it was loaded | `NotFound` |
| `Unavailable` | The database has not answered, which says nothing about the part | `Unavailable` |
| `Rejected` | A record inside is missing or damaged, something of the part is in memory already, or a script has refused it | `Rejected` |
| `Contained` | The critter belongs to a stored location and comes back only with it | `Rejected` |
| `AlreadyHeld` | The part is in the memory of this server, or another job loads or unloads it | `AlreadyLoaded` or `Busy` |
| `OtherOwner` | The part belongs to another node | `OtherNode` |
| `Stopping` | The server is stopping | `Unavailable` |

An id that belongs to an entity of another type answers `NotFound` as well. A location whose initialization throws an exception leaves the memory again with its unload events, and the answer is `Rejected`. The answer is the same when a script has unloaded the part while it was loading, because its record is still there.

The events of a load come in this order: `OnCritterPreLoad` for one critter after the other, `OnLocationInit(loc, false)` with the init events of the maps, critters and items inside, then `OnLocationLoad`. Every critter returns to its map right after its own `OnCritterPreLoad`, without `OnMapCritterIn`. The critters see each other only after all init events. A location restored at start does not report `OnLocationLoad`, and `OnCritterLoad` belongs to directly loaded critters alone. The caller keeps the lock of the location. Its content is locked only until it is in place.

`UnloadLocation()` first checks everything and only then changes something. It refuses a temporary location, one that is not initialized yet or is being destroyed, one with content that is being destroyed, and one with a critter of a player, also of a player who is offline: move that critter away or unload it first. From then on nothing can enter the location. `OnLocationUnload` runs, and its handlers may still take out what has to stay in the game. `OnCritterUnload` follows for every critter that is left, and here it is too late: a transfer of such a critter throws. Players who only watch one of its maps stop watching it. The entities then leave memory without `Finish` events, their timers stop, and their records stay. Changes that the handlers make to persistent properties are saved, as described for [critters](../../how-to/scripting/lifecycle-and-concurrency.md#persistence-during-critter-unload). When all changes are stored, the location is free for another node.

`ServerLocationComesBackAsItWas`, `ServerLocationLoadingReportsEventsInOrder` and the other tests in `Source/Tests/Test_ServerLocationLoading.cpp` cover these rules.

### Native admission hooks

`ServerEngine::OnPlayerPreLogin` and `ServerEngine::OnPlayerPreProcess` are native extension hooks, not exported script events. With no subscribers they add no admission policy. `OnPlayerPreLogin(notLoggedInPlayer)` runs for new records, offline records, reconnects and temporary sessions before registration, database work, connection replacement, login success or `OnPlayerLogin`. `StopChain` rejects the login and, while the candidate connection is still active, sends `NetLoginScriptFail` followed by graceful disconnect. A candidate destroyed, marked for destruction, logged in, or disconnected by the callback cannot continue through the outer login path, even if it returned `ContinueChain`. Rejected reconnects leave the original session and connection untouched.

`OnPlayerPreProcess(player)` runs once before reading each complete queued message of a logged-in player, with the input-buffer lock released. It does not fire for an empty queue, connection service work or pre-login messages. `StopChain` gracefully disconnects an active connection and stops dispatch; destruction, disconnection or replacement of the player's connection in the callback also stops the pass. Messages already buffered behind the refused message do not reach their handlers. Admission and per-message authorization remain separate hooks; the embedding extension owns its policy.

## Entity synchronization and locking

`Server.SingleThreadedLogic` is a fixed opt-out from the concurrent entity-cover
contract. When enabled, `ServerEngine` pins its worker pool to one thread and
finishes startup work before resuming that pool, so keyed player, connection,
movement, and time-event jobs run serially. `IsEntityAccessValid()` and
`SyncContext::ValidateAccess()` then accept every entity, while `SyncEntities()`,
`EnsureEntitySynced()`, and `EnsureFreshEntitySynced()` acquire nothing.
`Game.Sync` and `Game.SyncRelease` are inert; `Game.Lock` and `Game.Unlock` still
take the engine singleton bucket, which is uncontended.

The setting removes cover acquisition, not entity lifetime checks. A handle
captured by one job can still refer to an entity destroyed before a later job
runs, so project wrappers that combine synchronization with a destroyed-entity
guard must keep their liveness half. Engine instances read the mode through the
entity they operate on, allowing differently configured servers to coexist in
one process. Disabling the setting restores the complete multithreaded cover
contract without changing scripts that retained their ordinary synchronization
calls. `ServerEngineSingleThreadedLogicRunsWithoutEntityCover` pins the opt-out
path in `Source/Tests/Test_ServerEngine.cpp`.

`Source/Server/EntitySync.{h,cpp}` implements the cover model. Every `ServerEntity` owns an `EntityLock`; a thread proves read access by holding that lock or an appropriate ancestor/widen-chain cover. Parentage mutations require the entity's own lock directly.

Raw atomic links are used where covered identity checks must stay lock-free:
`ServerEntity::_parent`, `Critter::_player`, and `Player::_controlledCr`. An
uncovered accessor cannot safely perform a bare pointer load followed by
`TryAddRef()`, because replacement could release the link's last reference in
between. Each link therefore has an `atomic_mutex` shared by load-plus-pin and
replacement. The old owner is released only after the new pointer is published.
A reader either pins the old target while the link still owns it or observes the
new target; it never tries to resurrect a freed object. `atomic_mutex` is used
because these accessors are `noexcept` and an OS mutex acquisition failure would
have no reporting path.

The controlled-critter link is non-owning. `Critter::DetachPlayer()` clears it
under the same lock before the critter can be destroyed, and `~Critter` verifies
the attachment is already gone. `SyncContext::SyncEntities()` keeps owning
handles for requested and widened entities, acquires the candidate cover, then
re-reads each parent/widen link under that cover. A concurrent reparent or
relink invalidates the candidate and triggers a bounded recomputation rather
than letting the target disappear between discovery and acquisition. Focused
coverage is in `ServerEngineSyncContextWidenAndAncestorCover`,
`ServerEngineSyncContextReparentStress`, and
`ServerEngineEntityLinkPinSurvivesConcurrentDetach`.

| Mode | Purpose | Compatibility |
|---|---|---|
| `Exclusive` | ordinary writer, re-entrant for one thread | excludes every other mode |
| `Shared` | concurrent reads of the Game singleton | compatible with other readers, excluded by `Exclusive` |
| `DescendantHold` | records that this thread holds a separately locked descendant | compatible among sibling holders, but conflicts with a foreign `Exclusive` in both directions |

`DescendantHold` is bookkeeping, not access. It prevents an ancestor writer from cutting underneath active descendant work and prevents taking a descendant below an ancestor owned exclusively by another thread. A pending exclusive writer has priority over new descendant registrations, so sibling traffic cannot starve it.

Waiters are FIFO. A per-waiter atomic state distinguishes waiting, granted, and aborted during shutdown; shared waiters batch until the first exclusive waiter. Multi-lock `Ensure` is all-or-nothing and escalates in global order, restoring any released ancestor recursion and descendant-hold counts exactly. When the shutdown drain exceeds its grace window, shutdown aborts the waiters parked on every registered entity lock and on the Game lock. The abort is not sticky: later acquisitions wait as usual, so the remaining shutdown stages can still take these locks.

Server property lock acquisition can throw `EntityLockWaitAbortedException` if shutdown cancels its wait. Native callers install release guards only after acquisition succeeds. The frame job treats that exception during shutdown as the end of its schedule; other failures still propagate to the work thread. `ServerFrameAdvanceUnwindsWhenGameLockWaitIsAborted` and `ServerShutdownAbortsGameLockWaiters` cover these paths.

Each active `SyncContext` accumulates only the time its thread is parked in the atomic wait inside `EntityLock::Acquire`, `AcquireShared`, or `RegisterDescendantHold`. The duration is also added to every outer context in the synchronous call chain, because an outer script's wall time includes a nested script callback's wait. Queue insertion, uncontended acquisition, lock bookkeeping, and ordinary native/script execution are not counted as lock wait. `ServerEngine::RunScriptContext()` returns that accumulated duration to the scripting backend so diagnostics can separate contention from execution cost.

Holder counts use an inline linear vector because millions of entity locks usually have only a few concurrent holders and must allocate nothing while idle. Per-sync cover and held-lock lists use `small_vector` sized to measured common paths; owner collections remain `vector` where incomplete `ServerEntity` types prevent inline storage.

`SyncContext::YieldLocks()` hands all thread locks, including outer cover, to waiters and reacquires them in address order with recursion restored. Re-prove cover and re-read relations. A held `Game` singleton forbids it. Scripts use `Game.SyncYield()` via `Sync.Yield()`; unavailable entities defer via `ScriptTask.Delay(0)` so teardown can finish.

### An entity being destroyed

An entity marked `Destroying` remains in the cover held by its destroyer's thread until it is actually `Destroyed`. `SyncContext::WidenEntities()` retains that owner while adding other entities, so a finish handler can still operate on its subject. A foreign thread must not acquire it: waiting on the destroyer could close a lock cycle. Managed `Sync` helpers accept a destroying handle only when `Game.IsEntityLocked` confirms current-thread cover; a destroyed handle is always unavailable. Lifecycle races that end in an unavailable handle return false without publishing a failure diagnostic; unrelated synchronization failures still report. `ServerSyncWidenKeepsHeldEntityBeingDestroyed` and the managed Sync harness pin both sides of this boundary.

## Entity ownership and persistence

`EntityManager` (`Source/Server/EntityManager.h`) is the central registry and persistence boundary for server entities.

It owns:

- loading persisted locations, maps, critters, items, custom entities, and inner entities;
- registering/unregistering players, locations, maps, critters, items, and custom entities;
- persistent/non-persistent state through `MakePersistent()` and recursive persistence helpers;
- entity destruction and inner-entity destruction;
- custom entity creation/loading/view enumeration;
- entity document storage through `StoreEntityDoc()` and the reading of stored parts of the world.

Stored entities come back in whole parts: a location with everything in it, or a critter with everything it carries. Nothing loads a map, an item or a custom entity alone. `LoadEntities()` first restores the custom entities that the game object itself holds and then one location after the other.

Every part has an owner, and `ServerNode` keeps the list of what this server owns. The loaders claim a part before they read it, a new part is registered right before its first record is written, and the part is given back when its entity leaves the memory. A single server owns whatever it asks for, without a request to the database. A node of a [server network](server-network.md#parts-of-the-world) keeps its claims in the shared database, so no part is ever in the memory of two servers. The record of a player is owned in the same way.

All records of a part are read before its first entity is registered. The reading goes level by level, and a level costs one `DataBase::GetMany()` per entity type (one query per 1000 ids on Mongo), however many entities it has. A record that is missing or damaged refuses the part, and so do an id that is listed twice and a record that names another holder than the one that lists it. The other records are still examined, so the log names all that is wrong, and the database stays as it is.

The entities are then registered and attached, holders before their content. The corrections that the reading has found necessary are queued only when every entity is in place, one change per record: renamed prototypes and properties, a list that loses an entity of a removed prototype, the place of a map in its location, the map of a critter, an item position outside its map. A failure before that takes the whole part out of memory again and leaves the database untouched. `ServerWorldLoadsAfterACrashAtAnyMoment` covers the writing side: whatever prefix of the queued changes reaches the database, the world can be loaded from it.

Custom entities held directly by the global game object share its singleton `EntityLock`. Managed scripts take that lock through `using GameLock scope = GameLock.Acquire();`; raw `Game.Lock()` / `Game.Unlock()` are reserved for the wrapper. When an engine operation synchronizes one of those entities inside the scope, the current context reuses the singleton acquisition instead of tracking the same physical lock twice, and scope disposal releases it completely.

Fresh entity ids come from [blocks of a counter in the database](../persistence/#entity-id-blocks): `IdSequence` takes `Server.EntityIdReserveBatch` ids at once, so several servers of one database never hand out the same id. The upper bound of the taken ids is saved as the Game `LastEntityId` property before any id of a block is handed out. Saving it takes the Game singleton lock, and that lock ranks above the registry lock because code inside a `GameLock` scope looks entities up. `ReserveRegistrationId()` therefore takes the id before a registration takes the registry, and no thread waits for the Game lock while it holds the registry. A job of the worker pool takes the next block when less than half of one is left. Threads that find no ids at all take blocks of their own instead of waiting for each other, because one of them may hold the Game lock. `ServerEntityIdReserveWaitsForGameLockOutsideRegistry` pins the order.

The Game lock also ranks above a player's connection lock, because writing a public Game property or calling a client from inside a `GameLock` scope sends to players while the Game lock is held. `Player::Send_LoginSuccess()` and `Player::Send_InitData()` therefore encode the global values with `CaptureGlobalVars()` before they take the connection and write the finished bytes into the message; no thread waits for the Game lock while it holds a connection. `PlayerGlobalVarsAreCapturedBeforeTheConnectionIsTaken` pins this order.

A holder's restore index lists exactly the held entities that have their own records: `Map.ItemIds`, `Critter.ItemIds` and `Item.InnerItemIds` for items, `Map.CritterIds` for critters that are not player-controlled, `Location.MapIds` for maps, and the ID list of a persistent holder entry for custom entities. Temporary entities are never listed, also in a temporary holder; locations, critters in off-map groups and player-controlled critters have no restore index. Attaching a persistent entity lists it; promotion lists an entity when it gets its record and demotion unlinks it before deleting the record. A temporary entity keeps its live holder and remains in the running world. Promotion records children before the holder that lists them and demotion removes a holder's record before its children's, so an interrupted change leaves unreferenced records rather than references to missing ones. Every listing change is strict, and detaching a temporary entity leaves the index untouched. `MakePersistent()` requires the entity and the holder of its restore index to be covered before changing persistence or the index. Missing records on load remain errors.

Entity changes are persisted when relevant properties are saved by `ServerEngine::OnSaveEntityValue()` through `PropertiesSerializer`. The database facade and backends are documented in [Persistence](../persistence/).

A persisted entity whose proto resolves through a `Proto <Type> Remove <Name>` migration rule is **dropped** on load: `CheckMigrationRule()` represents a `Remove` rule as an engaged `optional` containing an empty hash, while `nullopt` continues to mean that no rule exists. `ResolveStoredProto()` answers that empty replacement with `EntityLoadResult::Dropped`: the id leaves the list of its holder, whatever the entity held is not read, and the rest of the part loads on. The critters of a dropped map or location keep their records and [can be loaded by their ids](../persistence/#where-a-critter-comes-back). A custom inner entity with prototypes follows the same path, so a retired entry in a holder list such as a critter's `Modifier` instances disappears while its siblings and the holder load normally. A genuine failure beside the dropped entry still refuses the whole part and leaves the stored holder lists untouched. `OnCritterPreLoad` destruction is the script-controlled equivalent for a fully restored critter, and `DestroyCritter()` then removes its records too. A proto that is simply absent (covered by no migration rule) refuses the part with a `proto ... not found` line in the log, so deliberate deletion and accidental content gaps stay distinct. A dropped critter requested directly through `ServerEngine::LoadCritter()` is not silently returned — the wrapper raises so a player login cannot continue without its character.

Persisted properties whose base type is a proto reference use the same distinction while their owning entity is restored. A rename stores the replacement proto id in memory. An empty replacement produced by a `Remove` rule clears the value only when the property is `Nullable`; a non-nullable property still rejects it because the embedding project must provide a valid replacement. An unknown proto with no migration rule remains an error. This conversion happens before script load events, so a script migration can repair related nullable fields after the entity is structurally loadable.

`ServerEngine::UnloadCritter()` removes the live critter and its inventory graph from the registry while retaining their persistent database documents. This applies equally to player characters and NPCs. An NPC that is persistent only because its map or location is would lose that persistence, and its record, when it leaves the map (`Map::RemoveCritter` demotes an implicitly persistent critter), so `UnloadCritter()` first makes its persistence explicit; the record survives and the critter loaded from it owns it on its own. Taking an entity out of memory never touches its record: unloads and failed loads go through `ForgetEntity()`, and only a destruction calls `DeleteEntityRecord()`, which takes the id off the list of the holder before the record goes. Changes that `OnCritterUnload` handlers make to persistent properties are saved; see [persistence during critter unload](../../how-to/scripting/lifecycle-and-concurrency.md#persistence-during-critter-unload). They may send the critter off its map, but not to another map: the caller covers only the place that the critter leaves. What handlers change while the critter then leaves its map is not saved, except for the lists of what the critter holds: an item that is moved or destroyed there also leaves the stored list, which `ServerUnloadedCritterKeepsNothingThatItGivesAway` in `Source/Tests/Test_ServerLocationLoading.cpp` pins. `CritterManager::DestroyCritter()` remains the NPC-only permanent-deletion path and deletes the critter and inventory documents.

If a stored critter cannot be restored, or its initialization throws, `ServerEngine::LoadCritter()` throws and leaves nothing of it in memory. Its records stay as they are, the item list with the missing id included, so the same load succeeds once the missing record is back. `ServerUnloadLoadKeepsPersistentNpcAndItemRecordsUntilDestroy` and `ServerFailedNpcLoadKeepsRecoverableRecords` in `Source/Tests/Test_ServerEntityLoading.cpp` cover these boundaries with actual NPCs, storage commits, unload/load operations and final destruction.

## Player and connection flow

A newly accepted `NetworkServerConnection` enters the runtime through `ServerEngine::OnNewConnection()` and becomes a not-logged-in `Player` through `CreateNotLoggedInPlayer()`.

The server then processes the player in two broad states:

1. **Not-logged-in player** — `ProcessNotLoggedInPlayer()` reads initial protocol messages and runs handshake/login logic.
2. **Logged player** — `ProcessPlayer()` handles normal game messages for an attached player/critter session.

`Player` in `Source/Server/Player.h` owns the server-side per-client send surface:

- login success;
- movement/direction/speed;
- map load and view-map messages;
- property updates;
- add/remove critters and items;
- chosen inventory updates;
- teleport, time sync, info messages;
- critter actions and item moves;
- place-to-game-complete;
- custom entity add/remove;
- selected item batches through `Send_SomeItems()`.

`Player` also tracks its controlled critter, connection, ignored property-send pair, and optional view-map context.

## Network validation and inbound messages

The server receives client messages through `ServerConnection` and dispatches them from `ServerEngine` methods such as:

- `Process_Handshake()`
- `Process_Ping()`
- `Process_Move()`
- `Process_MoveLease()`
- `Process_MoveFinished()`
- `Process_StopMove()`
- `Process_Dir()`
- `Process_Property()`
- `Process_RemoteCall()`
- `Process_SendLanguage()`
- `Process_UnresolvedHash()`

Inbound remote-call and property payload validation is centralized in `Source/Common/ClientDataValidation.h`:

- `ValidateInboundRemoteCallData()`
- `ValidateInboundPropertyData()`
- `ValidateInboundSenderStamp()`, `ValidateInboundMoveLease()`, `ValidateInboundMovePlan()` and `ValidateInboundDir()` for the values of the movement messages

`Source/Tests/Test_ClientDataValidation.cpp` exercises invalid UTF-8, invalid enum values, non-finite floats, unknown hashed strings, invalid bools, truncated payloads, ref-type payload validation and the movement values.

A handler refuses what a peer sent by raising `ClientDataValidationException` (or `UnknownMessageException` for a message type the session may not send), both `NetBufferException`: `PlayerJob()` and `NotLoggedInPlayerJob()` log one warning and hard-disconnect that connection with `ProtocolError` without reporting, so one forged message cannot end a headless server. This covers an unexpected message type, a `Process_Property()` request the client may not make, a sender clock outside the native clock range, a movement lease that is not finite or positive where required, control steps or steps that do not describe a walk on the map, and a direction angle outside 0 through 359. A request naming an unknown map or critter, or a critter the player does not control, is logged and ignored instead. `Process_Move()` also drops a plan whose bridge from the critter's server hex would make it longer than the 16-bit control steps address, answering with the critter's authoritative movement. See [Networking](../authority-and-networking/) for the full list.

`ProcessPlayer()` drains up to `MaxMessagesPerProcessPass` buffered messages per job pass in a loop, with the player synced once by `PlayerJob()` before the loop. Script reached from a message handler never runs in the job's **primary** SyncContext: every script execution of every backend goes through the engine's virtual `RunScriptContext()` hook, and `ServerEngine::RunScriptContext()` creates the nested `ScopedSyncContext` used by that script context. Event, setter, and remote-call dispatchers do not create additional synchronization scopes. When `SwitchPlayerCritter()` creates a new `Player`/`Critter` sync-widen pair, it recursively retains both locks in every active context that already owns either half before publishing the link. An ancestor that entered with only the player therefore keeps continuous physical cover of the newly attached critter and its subtree after the temporary script context releases. A script `Sync::Lock(...)` replaces the held lock set of the *current* context with exactly the requested entities, so under the universal script layer it cannot drop the primary's player cover — the player stays locked across every buffered message. Non-server engine implementations run the callback without synchronization. The engine-side handlers that re-sync the primary themselves (`Process_Move()` / `Process_StopMove()` / `Process_Dir()` / `Process_Property()`) always include the player in the requested set. The drain loop still re-checks `player->IsDestroyed()` each iteration because handler script may legitimately destroy the player. The invariant matters because a later message's first player access goes through a `noexcept` accessor (e.g. `Player::GetConnection()` in `Process_RemoteCall()`): an uncovered access there would trip the access-without-sync invariant and terminate the process, since a throw cannot escape the `noexcept` frontier to be recovered at the job boundary.

Immediately before invoking an inbound server remote call, `Process_RemoteCall()` syncs its `Player` argument in the job's **primary** SyncContext: the remote-call dispatcher creates no scope of its own, and `RunScriptContext()`'s nested context only opens once the script itself executes. Because `SyncContext::SyncEntities()` replaces the current context's held lock set, this re-establishes the primary's cover as exactly {player + widened critter} for the remainder of the drain loop. That sync follows `Player::GetSyncWidenEntity()`, so the cover includes the player's current controlled `Critter`; the reverse `Critter` → `Player` link is symmetric. A server RPC may therefore read `player.GetControlledCritter()` and use that critter without another script-side lock or widen operation. Only independently resolved entities outside the linked pair need an explicit wider set. Repeating `Sync::Lock(cr)` or `Sync::Widen(cr)` for the same controlled critter is redundant and obscures the boundary contract.

For the wire-level model, see [Networking](../authority-and-networking/). For client behavior, see [Client Runtime](client.md).

## Managers

### `MapManager`

`MapManager` owns map/location creation, destruction, transfer, visibility, and map content generation:

- load map data from resources;
- create/destroy locations and maps;
- regenerate maps;
- add/remove critters to/from maps;
- transfer critters between maps or into off-map groups;
- process visible critters and items;
- create temporary map views for players;
- calculate critter visibility modes;
- generate and destroy map content.

The reusable geometry, path finding, blockers, line tracing, and map-loading concepts are documented in [Maps, Movement, and Geometry](../maps-and-movement.md). `MapManager` applies those concepts to authoritative server state.

### `CritterManager`

`CritterManager` owns critter creation/destruction and inventory-holder operations:

- create a critter on a map;
- destroy a critter;
- destroy a critter inventory;
- add and remove items from a critter.

`Critter` itself owns visibility sets, attached player/critter relationships, moving state, map-transfer locking, visible item checks, broadcasting helpers, and critter-specific script events.

Master destruction preserves/detaches passengers; passenger destruction removes the master’s entry. Under entity lock, `DetachFromCritter()` accepts destroying endpoints and skips their own snapshot; survivors receive updates. `SendAndBroadcast_Attachments()` itself refuses a destroying critter. New attachments to destroying endpoints are forbidden. `CritterAttachmentDestruction` tests both orders over an encrypted connection.

### `ItemManager`

`ItemManager` owns item creation, splitting, destruction, and movement between holders:

- create loose items and map items;
- add items to containers and critters;
- subtract/set critter item counts;
- split stacks;
- move items between critters, maps, and containers;
- remove item-holder relationships.

`Item` owns container membership and multihex entries. `StaticItem` is the static-map specialization used by map content. A proto map's baked static items are read once, on first use, into its shared `StaticMap` (`Source/Server/StaticMap.h`, `MapManager::GetStaticMap()`), carry the `ident_t` their map file authored, and are never registered, persisted, or destroyed as runtime entities. A map instance drops individual baked static items through its own `RemovedStaticItemIds` list rather than by mutating that shared data; the model, the accessors it filters, and the client half are described in [Maps and Movement](../maps-and-movement.md#static-item-removal). A map instance can also take in another proto map's static items as runtime static items: scripts load and unload these copies, with ids shifted by a chosen offset, into a per-instance `StaticMap`, and they are not persisted either ([Runtime map content](../maps-and-movement.md#runtime-map-content)).

## Map, location, item, and critter entities

Server entity classes combine Common-layer property/prototype behavior with server-only ownership rules:

- `Location` groups maps and raises `OnMapAdded` / `OnMapRemoved`.
- `Map` owns map fields, critter/item presence, spectators, item visibility, manual blocks, and trigger verification.
- `Critter` owns visibility, current map/location or off-map group state, inventory, moving state, player attachment, and broadcast helpers.
- `Item` owns holder/container relationships, stack/multihex behavior, and `OnCritterWalk`.
- `Player` owns connection/session state and the send surface to one client.

Do not duplicate the Common entity taxonomy here; [Entity Model](../entity-and-property-model/) owns the base entity/property/prototype explanation.

## Movement and authoritative state

Client movement requests enter through `Process_Move()`, `Process_StopMove()`, and `Process_Dir()`. The server validates the request, applies script events such as `OnPlayerMoveCritter` and `OnPlayerDirCritter`, then updates the authoritative `Critter` and broadcasts the resulting state. Stop-move packets include the client's current hex and hex offset; the server normalizes that pair to a canonical in-bounds hex/offset, reconciles positions that lie on the critter's current authoritative `MovingContext` path, and allows a small pathfinding-validated correction for rapid start/stop input that stopped between path centers. Normalization uses the same passability predicate as client movement: if rounding a sub-hex offset would cross into a blocked neighbor, it retains the reported logical hex and clamps the offset instead of snapping toward the blocker. This lets client and server converge without accepting arbitrary stop teleports. If the reported stop position cannot be reconciled, the server stops at its authoritative position and sends that final position back to the controlling player; only a successfully reconciled stop may omit the redundant self-update.

`Process_StopMove()` also fires `OnPlayerDirCritter` during stop reconciliation, before it can stop the active `MovingContext`. Scripts may hard-disconnect the connection, detach or switch the player's controlled critter, or move the critter to another map; the native continuation revalidates those possible outcomes before applying the final stop to avoid completing a stale client command.

`ReconcileCritterStopPosition()` sends authoritative `CritterDir` on `OnPlayerDirCritter` `StopChain`, even without a position echo, for active/finished player plans and `Process_MoveFinished()`.

After stalled uplink or a [held-direction lease](client.md#held-direction-movement), `Critter::GetFinishedPlayerMoving()` accepts late stops for the controlling player's naturally completed plan (`StartCritterMoving()` initiator, `Critter::MarkMovingStartedByPlayer()`), with no later start/stop. It restores the reported point and notifies observers. Script-started, stopped or superseded plans return server position. Permission is consumed first; explicit stops/map transfers clear it even while stationary. `ServerCritterMovePositionReconciliation` checks these bounds.

`Process_Move()` first brings a moving critter's current plan up to the present (`ProcessCritterMovingBySteps`), since its steps advance only once per `Server.CritterMovingPeriodMs`, and then joins the new plan where the critter already stands when that is among the plan's first `Network.MovePlanJoinMaxSteps` steps, instead of bridging back to its start. A plan whose message arrived later than its link's usual transit by at least `Network.MoveLateCatchUpMinMs` is started that far in (`ServerConnection::RegisterSenderTime`, `EvaluateLateCatchUp`), so after a stall the server stands where the player is instead of replaying the way. A held direction's plan carries the player's number for it and a lease: `MovingContext::SetLeaseTime` holds the server's copy at the lease with its clock stopped, `Process_MoveLease()` moves the lease on (shifted by the projected path distance the server's copy starts ahead of or behind the player's, then converted to time at its current speed) and passes it to the other players, and `Critter::GetPlayerPlanMoving()` accepts a renewal only for the plan the player started under that number and still walks. A held direction ends with the session that held it: when the player's connection drops, `ProcessPlayer()` stops a leased plan where the critter stands, because neither its renewals nor its release can arrive any more and a plan waiting at its lease would otherwise wait there for good — and the player, logging back in, would receive it still under way. See [ClientRuntime.md](client.md#held-direction-movement).

### An arrival the client predicted is reconciled before the request behind it

`Process_MoveFinished()` reconciles `SendCritterMoveFinished` before the next ordered action: server prediction starts one uplink later. The end hex identifies the plan; catch-up is bounded by `min(round trip / 2, Server.MoveFinishCatchUpMaxMs) + Server.CritterMovingPeriodMs`. Excess/stale reports fail. Controlled-critter completion skips `OnPlayerMoveCritter`; indirect-target completion rechecks it at zero speed so project movement policy can reject an unauthorized driver. Controller, attachment, map and movement ID are revalidated after callbacks and reconciliation. `Server.MoveBridgeReportHexes` sets new-request async-bridge logging.

### A teleport ends the plan it interrupts

`MapManager::Transfer` stops active movement and lands the critter with zero hex offset. On receiving `CritterTeleport`, the client also stops its old plan and clears the offset before placing the critter; otherwise interpolation could walk it back onto the interrupted route.

### A refused move request ends the route it interrupts

When `Critter.MoveToHex` replaces an active route, a successful new path produces one `CritterMove` without an intermediate stop. If the new request is refused (including zero speed, an already reached goal, or a pathfinding failure), the old route still ends through `StopCritterMoving`: observers receive `CritterPos` and `OnCritterStopMoving` fires. Merely stopping the server-side context left clients animating the previous route. `ServerCritterMovePositionReconciliation` checks both outcomes.

Server scripts can call `Player.RefreshCritterMoving(cr)` to resend the authoritative movement snapshot for a critter on the player's current map. Moving critters are sent as `CritterMove`; stationary critters are sent as `CritterPos`, which lets the client stop prediction and apply the server hex, hex offset, and direction without inventing a project-specific correction packet.

The Engine has no critter life state: every critter uses the same `MovingContext` processing. Game scripts own gameplay states such as knockout or death together with the movement permissions they imply, and must stop or reject movement when such a state should forbid it. Attached critters still stop their active `MovingContext` because attachment is a transport/ownership relationship rather than a gameplay state.

Server-side movement helpers include:

- `StartCritterMoving()` overloads for an existing `MovingContext` or raw path data;
- `StopCritterMoving()`;
- `ChangeCritterMovingSpeed()`;
- `CritterMovingJob()` as the self-rescheduling worker-pool body for active movement;
- `ProcessCritterMovingBySteps()`.

A movement step commits the critter's hex and its map-field membership together: `Map::MoveCritterOnField()` relocates the field entry and then stores the new hex. `Hex` is an engine property, and engine properties accept post-setters only, so every script reaction to the step already observes the field and the hex moved together. A post-setter or re-entrant event that destroys or relocates the critter, or an authority callback that rejects the committed step, stops the movement. The caller revalidates the critter and plan after each callback, so callbacks keep their existing destroy/relocate rights without turning a step into a field inconsistency.

Server revisions follow one convention. A revision is a `uint64_t` named `*Revision`, never `0`, and produced only by `ServerEngine::NextRevision()`, one engine-wide sequence, so a value never repeats across entities, sessions or kinds. The player's movement control revision, a critter's attachment revision and a critter's movement revision (`Critter.GetMovingRevision`, which changes when a plan starts or stops) use it. A snapshot proves that state is unchanged by equality only; code never derives a successor such as `revision + 1`. `Critter.GetLastMovingRevision` returns the revision the most recently stopped plan had, which is how a stop handler recognizes the plan that just ended. The client's request number `plan_seq` is a client-owned counter, not a revision.

`Source/Tests/Test_ServerEngine.cpp` includes overdue movement tests that verify route completion, condition-independent movement processing, and blocked-hex stopping behavior. Coordinate/pathfinding mechanics remain documented in [Maps, Movement, and Geometry](../maps-and-movement.md).

## Client update backend

During server construction, `ServerEngine` can create and load `UpdaterBackend` from client resources (`Source/Server/Server.cpp`, `Source/Server/UpdaterBackend.*`). This backend is responsible for describing and serving client resource/runtime update files to connecting clients.

`UpdaterBackend` responsibilities:

- scan client resources and binaries through `LoadFromClientResources(const GlobalSettings&)`;
- build an update descriptor grouped by update targets;
- serve requested file portions through `ProcessUpdateFile(ServerConnection*, int32_t)`;
- respond with `NetMessage::UpdateFileData` chunks;
- expose target-specific descriptors selected by binary target name.

The client host/runtime updater flow is documented in [Client Updater](client-updater.md). Keep protocol-level details there and runtime hosting/ownership details here.

## Tests and validation map

Use the smallest relevant test scope when changing server behavior:

- `Source/Tests/Test_ServerEngine.cpp` — native server startup, critter creation, player-controlled critter unload, snapshots, configuration precedence and overdue movement.
- `Source/Tests/Test_AngelScriptServerEngine.cpp` — AngelScript module init/events, admin remote-call allowlist, script marshalling and suspended-script snapshot rejection.
- `Source/Tests/Test_ManagedScriptRuntime.cpp` — real managed assembly loading, module init, critter events, call marshalling, exception reporting and per-engine isolation.
- `Source/Tests/Test_NativeScripting.cpp` — native script library loading, remote-call ownership, gameplay hooks, events, properties and values, in builds with `FO_NATIVE_SCRIPTING`.
- `Source/Tests/Test_EntityLifecycle.cpp` — C++ entity/manager APIs, player registration and reconnect cover, and (`IndependentRootCoverEnumeration`) off-map group / map spectator enumeration plus the cover it lets a caller acquire, including that initial info leaves the group fan-out to `Critter.SendOffMapGroupInfo()` and that the export refuses to send without the members covered.
- `Source/Tests/Test_AngelScriptEntityLifecycle.cpp` — script-driven entity init/finish events and function calls.
- `Source/Tests/Test_ServerItems.cpp` — native detached item moves and entity-manager queries.
- `Source/Tests/Test_AngelScriptServerItems.cpp` — script-driven item creation/destruction, critter inventory and lifecycle.
- `Source/Tests/Test_ServerMapOperations.cpp` — native loading of static map entities.
- `Source/Tests/Test_AngelScriptServerMapOperations.cpp` — script map item/critter/hex/path/location/proto/property-filter operations and reentrant event dispatch.
- `Source/Tests/Test_AngelScriptServerAdvancedOps.cpp` — location creation, entity-manager bulk operations, advanced critter/item operations, utility/database/string/array/dict/math/time/proto script operations.
- `Source/Tests/Test_AngelScriptServerScriptMethods.cpp` — server script method surface for critter inventory/state, game queries, item operations, entity lifecycle, database/text/player ids.
- `Source/Tests/Test_ClientServerIntegration.cpp` — native transport, malformed payload, connection and ownership behavior.
- `Source/Tests/Test_AngelScriptClientServerIntegration.cpp` — script-driven client/server handshake, login and shared map sessions.
- `Source/Tests/Test_DataBase.cpp` — persistence backend behavior used by server entity storage.
- `Source/Tests/Test_ServerEntityLoading.cpp` and `Source/Tests/Test_ServerLocationLoading.cpp` — loading and unloading of single critters and of whole locations: results, events, refused cases, corrected records.
- `Source/Tests/Test_NodeProtocol.cpp` and `Source/Tests/Test_NodeDirectory.cpp` — decisions of a node about claims, runs and builds without a server, and its directory with the lock and the token file.
- `Source/Tests/Test_ServerNetwork*.cpp` — several complete servers on one database: starts, loading, critters, players, roles, and `Game` values with a scope.

Exact test target names are generated by the embedding project's CMake/BuildTools configuration; do not hard-code one project's target names in engine docs.

## Change checklist

When changing server runtime behavior, verify:

- The changed entity type has a clear owner: `EntityManager`, `MapManager`, `CritterManager`, `ItemManager`, `Player`, or `ServerEngine`.
- Persistent state changes go through documented property/entity serialization boundaries from [Persistence](../persistence/).
- A new way of a stored entity into or out of the memory claims its part first and gives it back last, as [Server Network](server-network.md#parts-of-the-world) describes.
- Client-originated data is validated before mutating authoritative state.
- New or changed network messages are cross-linked in [Networking](../authority-and-networking/) and [Client Runtime](client.md).
- Movement changes preserve [Maps, Movement, and Geometry](../maps-and-movement.md) invariants and server blocked-hex behavior.
- Script-facing events and methods are covered by server tests and the owning scripting documentation.
- Updater changes preserve the boundary between `UpdaterBackend` hosting here and client host/runtime behavior in [Client Updater](client-updater.md).
- Process-host changes preserve the operational lifecycle and evidence boundary in [Release Operations](../../how-to/release/operations.md).
