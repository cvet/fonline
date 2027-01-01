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

Visibility policy lives in the gameplay hooks of the server, `ServerEngine::Hooks` (`ServerHooks`). `CheckCritterVisibility(map, observer, target)` and `CheckItemVisibility(map, observer, item)` decide what a critter on a map sees; `CheckViewMapCritterVisibility(map, context, hex, target)` and `CheckViewMapItemVisibility(map, context, hex, item)` decide admission to a map view after Engine's lifetime and radius checks. The critter queries return `CritterVisibilityMode`, including project-defined nonzero modes; the item queries return bool. Each of these four map hooks defaults to full visibility. Projects that own every visibility rule, including the inventory rule below, can check `server->Hooks.HasAllVisibilityHooks()` in `ServerInitHook` after the native library registers its hooks and before the table is sealed. Each hook has at most one owner, set while the server initializes: a native script library of the Server role from its module initializers (`ctx.Set<Name>Hook(fn)`, see [Native C++ Scripting](../../how-to/scripting/native-cpp.md#own-a-gameplay-hook)) or a native extension from `ServerInitHook` (`server->Hooks.SetCritterVisibility(owner, fn)`). A second owner fails the start, and the table is sealed before the modules initialize, so no hook changes while the server runs. The project defines what null and other context types mean. A destroyed or destroying retained context admits nothing and is never converted into null. Baked static map content is outside these dynamic-subject hooks.

The Engine asks the critter and item rules again on movement and map entry, but it does not know which values they read. After changing such a value, call `Critter.RefreshVisibility()` or `Item.RefreshVisibility()`. The critter call updates both what the critter sees and which critters see it.

Inventory items use the `CheckInventoryItemVisibility(item)` rule, which gives one answer for every observer. While the rule has no owner, inventories stay private. A native script library claims it with `ctx.SetInventoryItemVisibilityHook(fn)` and a native extension with [`SetInventoryItemVisibility`](../../how-to/native-extensions.md). The server reports an exception from the rule and treats the item as private, so removal and destruction still finish. `Item.IsPublic()` applies the rule to inventory items and always excludes hidden items, detached items and container contents.

Observers receive the current answers for all items of a critter when a visible item enters or leaves its inventory, when an item's `Hidden` changes and on `Item.RefreshVisibility()`. After changing any value that the rule reads, including a property of the item, call `RefreshVisibility()` on one item of that inventory. One call covers several changed items.

Native tests set hooks through `configure_hooks`, the fourth argument of `ServerEngine`. The constructor calls this function with `ServerHooks&` and then starts the server on another thread, so a test has no later moment to set them. A game does not need this argument.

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
- [Backup and Recovery](../../how-to/release/backup-and-recovery.md) for durable backup sets, oplog limits, isolated restore, and disaster-recovery evidence.
- [Client Runtime](client.md) for the client-side view of server messages.
- [Client Updater](client-updater.md) for the updater backend that is hosted by `ServerEngine`.

## Source paths inspected

- `Source/Server/Server.h`
- `Source/Server/Server.cpp`
- `Source/Server/EntityManager.h`
- `Source/Server/EntityManager.cpp`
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
- host `UpdaterBackend` for client resource/runtime updates;
- publish health information and optional health-file output.

`ServerEngine` is intentionally authoritative: client views can request movement, commands, property changes, and remote calls, but the server validates and applies the state that matters.

## Server map field storage

The server selects storage independently for the shared `StaticMap` of each
prototype and the mutable fields of each `Map` instance. The selection happens
when the grid is constructed; ordinary reads and writes keep the existing grid
interface. The string settings `Server.ProtoMapGridType` and
`Server.MapInstanceGridType` select their respective grids. An empty value means
`Dynamic`. Values are case-sensitive:

| Value | Implementation | Storage |
| --- | --- | --- |
| `Static` | `StaticTwoDimensionalGrid` | Dense array of optional cells |
| `Chunked` | `ChunkedTwoDimensionalGrid` | Directly indexed, lazily allocated dense blocks |
| `Dynamic` | `DynamicTwoDimensionalGrid` | Hash table of populated cells |

These are three sibling implementations of `TwoDimensionalGrid`; the chunked
grid does not inherit from the static grid. An unknown value stops server startup
before loading maps; the error names the setting, the supplied value and the
accepted words.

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

Startup runs on `_starter`, so mandatory job failures surface asynchronously: the exception handler reports the fault, sets `IsStartingError()` and clears the remaining startup jobs; `IsStarted()` stays false. Host apps wait for quit or startup error and request a non-success quit on failure. Resources already initialized at the failure point still exist. `Shutdown()` therefore accepts partial startup, joins the starter and gates worker drain and database/time flushing on actual pool presence. The pool is created in `InitGameLogicJob()` after loading globals and reserving the entity-id boundary, before initialization callbacks. `ServerEngineShutdownIsSafeAfterStartupFailure` covers failure before that phase.

The graphical server (`Source/Applications/ServerApp.cpp`) keeps its log buffer
alive through fatal error reporting. Removing logging callbacks can flush pending
repeat summaries into that buffer. A failure while flushing is reported before the
original startup or frame error terminates the process.

`InitGameLogicJob()` calls `EntityManager::InitEntityIdBoundary()` as soon as the globals document is loaded, before `OnInit` and before either world generation or persisted-world restoration. A generated world draws the next id above `max(stored LastEntityId, Server.EntityStartId)`; an explicit snapshot restore retains its exact stored boundary. Keep `Server.EntityStartId` above every map-authored id, because static and runtime items share the client item index and an id collision would replace authored scenery.

[Release Operations](../../how-to/release/operations.md) turns these startup/error/shutdown states, log markers, and optional health-file output into a deployment readiness and rollback procedure. It does not make process existence or an open listener equivalent to readiness.

The public `Lock()` / `Unlock()` pair is used by tests, tooling, and controlled operations that need a consistent view of server state. `Lock()` stops the workers and opens a sync context for the calling thread, but it locks no entity: the caller synchronizes the entities that it uses. `Source/Tests/Test_ServerEngine.cpp` repeatedly waits for server startup, locks the server, performs entity/script checks, and unlocks on scope exit.

The frame path stays lock-free: `GameTimer` publishes its pause flag and accumulated offset as atomics, and the mutex only keeps `Pause()` and `Resume()` exclusive with each other. `WorkerPool` counts anonymous scheduled jobs incrementally rather than scanning its queue, because diagnostics run periodically while the health file is enabled.

`RunInQuiescence()` captures authoritative state from outside execution/synchronization contexts. It serializes control, closes admission, drains `WorkerPool` through `SyncPoint()`, freezes `GameTimer` frame/synchronized time and worker scheduling, covers all registered server entities and not-logged-in players, then calls back with synchronized time and four-word `random_generator` state. Existing buffers remain transport state; paused player jobs cannot apply input. Newly accepted connections are disconnected until admission reopens.

Callback return or exception unwinds scheduling time, game time, world context, worker/main sync point and admission in order. Shutdown waits behind quiescence; callback-initiated shutdown refuses before locking. Delayed jobs retain remaining delay, including submissions during the scheduling freeze; `Wake()` makes its keyed job due on resume. Paused `GameTimer::FrameAdvance()` is inert and excludes paused wall time from later frame/synchronized-time projection.

`PauseSimulation()` / `ResumeSimulation()` provide native manual pause from outside execution/synchronization contexts. Named `HoldSimulation(reason)` / `ReleaseSimulationHold(reason)` additionally permit the same server's drained off-main external `Lock()`; startup permits only the starter thread. Duplicate acquisition/missing release return false; empty reasons and manual resume with named owners refuse. Quiescence callbacks, main-worker `Lock()` and ordinary job/script contexts refuse before mutex acquisition. Busy external control throws before mutation: unlock, then retry/reconcile. Successful external control owns its mutex for the entire operation and releases it on return or exception; a failed try-lock leaves the named holds unchanged. One gameplay worker does not drain the frame-clock driver. No automatic game policy, script binding or pause UI is installed.

Unrepresentable time-event deadlines are rejected. A failed dispatcher reschedule or post-fire deadline removes the affected event rather than leaving a record without an execution job; an unsuccessful start can still consume a timer id. Worker jobs with an unrepresentable returned delay finish with an error and release their key.

The first pause drains gameplay, stops game time and holds `TimeEvent`/`CritterMovement` jobs. Frame-driven backends stop pumping; `BaseEngine::FrameAdvance(false)` publishes frozen time/zero delta (ordinary calls process backends by default). Monotonic login/inactivity/ping deadlines advance. Player/connection/anonymous service jobs remain responsive and may mutate state: only `RunInQuiescence()` gives whole-world capture, preserving an existing pause even on callback failure. Held-type scheduling freezes keyed delays, including submitted/woken/rearmed jobs. Releasing a full scheduling freeze retains typed holds; `WaitIdle()` excludes held queued jobs from runnable work.

Startup rebases the frame clock, installs the exact stored synchronized time and acquires its own simulation hold before native/module initialization, `OnInit`, world restoration and `OnStart`. Completion releases only that startup ownership; a project can reapply a durable named hold on the starter thread without an intervening clock advance. `IsSimulationPaused()` reports the current pause. `GetSessionState()` reports `Starting`, `Running`, `Paused`, `Stopping`, `Stopped` or `Failed`; startup failure remains failed through teardown. Health output includes the same state.

`ServerEngine::CreateSnapshot()` reaches quiescence, checks eligibility and returns no state/payload when blocked. Eligible captures flush exact entity id/time and return the database bytes plus `ServerSnapshotState` **format 4**: compatibility/metadata versions, synchronized time, entity and issued timer-id boundaries, four RNG words, named time events and active movement. Timer records carry their stable id, owner type/id, function name and exact callback alternative, remaining delay, repeat interval and `any` payload. Restore re-hashes names and resolves the concrete owner signature in the new script system. Reserving the issued-id boundary before initialization prevents reuse of completed timer ids. A restore re-creates the captured timers before the init events that could re-arm them: a global timer before `Game.OnInit`, an entity's timer after its world is loaded and before its own init event. An init handler that re-arms behind a `CountTimeEvent` guard therefore finds the captured timer and does not add a second one (`ServerEngineSnapshotRestoresEntityTimersBeforeInitEvents`). An event executing or suspended in `await`/`Yield` blocks capture through finalization, even after its script has completed: its context changes and next deadline have not yet been committed.

Movement records carry critter/map identities, map size, speed, path/control steps, offsets, elapsed/whole time and the movement lease. Restore rebases progress onto the new monotonic clock, preserves the lease and queues the movement driver without replaying `OnCritterStartMoving`. Capture blocks timers/movements whose owners cannot be reached by ordinary persistent-world restoration: transient entities, detached roots, player critters excluded from the map restore list (and their descendants), and attached movement are unsupported. Durable database records alone do not imply automatic runtime restoration. An absent owner, changed map/type or unresolved timer function fails startup rather than silently dropping captured work. Invalid ids, duplicate records, negative sub-millisecond remaining delays, malformed paths and non-finite timing fail manifest validation before database restore.

Runtime-only AngelScript contexts, delayed closures, delegate-bound time events and unfinished engine-observed Managed tasks or queued continuations block capture. Native embedders register pure `RegisterSnapshotEligibilityCheck()` callbacks for their own runtime-only state. Each issue needs a nonempty identifier of at most 128 bytes without NUL and a positive count; equal identifiers merge with overflow checking. Such callbacks run under quiescence and must not re-enter server control. Detached project background work and arbitrary managed object graphs are not automatically classified or serialized.

The Engine returns plain state and bytes; it does not provide `ReadServerSnapshotState()` or a container parser. Static `ServerEngine::ValidateServerSnapshotState(state)` applies the restore's structural manifest checks without a world, so an embedder can reject a malformed stored state with `ServerSnapshotException` before stopping its live session. The embedder owns strict manifest parsing, storage, integrity, atomic publication, slots, UI authority and reconnect identity. Construct a fresh `ServerEngine` with the paired `ServerSnapshotRestore`; it validates format/compatibility/metadata and RNG synchronously, restores the payload before loading the world and compares exact stored time/id before game hooks. Format 1 and donor formats 2/3 require an explicit project conversion or recapture with matching resources; there is no fallback reader. A failed restore must be discarded rather than reused as a running session.

`ServerEngineSimulationPauseOwners`, `WorkerPoolTypedHolds`, `TimeEventRestartFromRecordedName` and `ServerEngineSnapshotRestoresTimerAndLeasedMovementExecution` cover ownership, held deadlines, concrete timer signatures and actual resumed execution. `Lock()` / `Unlock()` retain their diagnostic semantics and do not freeze clocks.

Script-exported map critter queries (`Map.GetCritters(...)`, its hex, radius and path variants, and property-filtered lookups) rely on the map access validation performed by the script dispatch layer: callers must already hold map coverage, and concurrent map membership mutation under that cover is a bug to surface rather than mask by taking extra critter refs.

**Enumerating independent roots so the caller can cover them.** Three things a native call graph touches are *not* reachable through the map/location ancestry the caller already holds, so the script cannot derive them from the entities it covers — the engine has to let it read them first:

- **Map spectators.** A spectator `Player` is a separate root, not a map descendant. `Map.GetSpectatorPlayers()` returns the map's current spectators (the `_spectatorLock`-guarded owning snapshot also used by the broadcast fan-out) so a script that works with them can cover them and re-read the list to prove the membership did not change while it was acquiring that cover. Destroying a map or a location needs no such preparation: `MapManager::DestroyMapInternal()` locks the spectators itself, one after another, and ends each view with `Player::ResetViewMap()` and a `LoadMap` message without a map. It skips a player that has left the view meanwhile.
- **Off-map group members.** A critter off the map belongs to an off-map group whose other members are independent `Critter` roots that its own cover does not include, and each `Send_AddCritter(member)` needs the cover of the **member**. `ServerEngine::SendCritterInitialInfo()` therefore does **not** fan the group out: it sends only the critter itself, and the group fan-out is the separate script-driven `Critter.SendOffMapGroupInfo()` export, which validates every member of `Critter::GetOffMapGroup()` before its first send (so an incomplete cover throws instead of half-delivering the group) and throws `Critter is on a map` for a mapped critter. This split exists because the critter to attach is commonly chosen *inside* the login/attach callback, after the caller's cover was prepared — the caller could not have covered a group it did not yet know about. `Critter.GetOffMapGroupIds(uint64& revision)` returns the member ids plus the group's membership revision (empty with revision `0` for a critter without a group). Membership lives in a shared `OffMapGroup` object — one instance per group, held by every member — whose `shared_mutex` makes a read taken under one member's cover safe against a join/leave performed under another member's cover. `MapManager` draws every revision from one per-engine monotonic counter, so a group's revision changes on every membership change and never equals a revision reported earlier for this or any other group. A caller resolves the reported ids, covers them, then re-reads ids and revision; an unchanged pair proves the cover it acquired is the current membership of the same group, because a critter that moved to another group reports a different revision. There is no separate trip identifier. `Critter::GetOffMapGroup()` correspondingly returns an owning copy taken under that lock rather than a live span. Critters attached to each other off the map have no common holder either: whoever destroys or unloads one of them there covers the critter that it rides on or its own riders too. `CritterManager::DestroyCritter()` and `ServerEngine::UnloadCritter()` check this and lock them before they change anything.
- **Spectated map.** A spectating `Player` holds no parent link to the map it views, so `Player.GetControlledCritter()` does not reach it and the player's own cover does not include it. `Player.GetViewMapTarget()` returns the map the player currently spectates (null when it spectates none), so a caller rebuilding a player's dependency graph — reconnect above all — covers that map and re-reads the handle to prove the view did not change while it was acquiring that cover.

None of these exports changes cover on the script's behalf: all three are ordinary reads under the receiver's cover, which the script dispatch layer validates before the export body runs.

Property serialization through `Properties::StoreData()` returns pointers into the entity's live property storage and the list of their sizes. The size list is cached until a property changes; the pointers are collected anew on every call, because a change of the data can leave old ones dangling. Callers copy those chunks immediately into network or persistence buffers and must already hold the entity cover that protects property reads. ThreadSanitizer builds annotate the engine's custom `EntityLock` so this external cover is visible to the sanitizer without adding per-property snapshot copies.

**Sync-free server→client broadcasts (the "rassylka").** A broadcast to observers/spectators cannot hold the recipient's cover — the fan-out runs under the **subject** critter's (or map's) cover only, then must reach every recipient's player. The whole broadcast surface is sync-free: property, movement (`Send_Moving`/`Send_MovingSpeed`/`Send_MovingLease`), facing (`Send_Dir`), inventory refresh (`Send_Inventory`), teleport (`Send_Teleport`), attachments (`Send_Attachments`), and observer remote calls (`Send_RemoteCall` through `Critter::Broadcast_RemoteCall`), plus their serialization helpers `SendItem`/`SendInnerEntities`/`SendCritterMoving`. The pattern:

- **A send answers for the SUBJECT, never for the recipient.** A recipient send writes only the recipient's connection and reads no state of the recipient, so it needs no cover of the player it runs on. It needs the cover of the entity it serializes or reads. The broadcaster holds that cover for the whole fan-out, and the [`entity-lifetime` audit](../../contributing/coding-contracts/entity-lifetime.md) proves this at every call, so the sends check nothing at run time. `StoreData`/`GetRawData` are no exception: the data they read demand the lock from whoever calls them. The recipient connection is guarded by a per-player `_connectionLock` so a concurrent reconnect `SwapConnection`, which takes the connection locks of both players, cannot swap `_connection` mid-write. It is a **plain `mutex`, not a `shared_mutex`**: same-player sends already serialize on the connection's own single output-buffer lock (`ServerConnection::_outBufLocker`, held by the `OutBufAccessor` for the whole `WriteMsg`), so a shared "many concurrent send readers" lock would buy nothing — and `mutex::lock()` is cheaper on the hot path than `shared_mutex::lock_shared()`. Cross-player concurrency (the actual win) comes from each player owning its own lock; sends and `SwapConnection` both take it exclusively, and no send re-enters it (the `SendItem`/`SendInnerEntities`/`SendCritterMoving` helpers take the already-opened buffer as a parameter, so a non-recursive mutex cannot self-deadlock). `is_chosen` is a lock-free atomic identity compare against `Player::_controlledCr` (no deref). `Send_RemoteCall` gets a name and an opaque payload, and its recipient may be uncovered and mid-reconnect: the caller holds a counted reference to the player, and the send pins the live connection under `_connectionLock`. The connection-stage protocol replies (`Send_Ping`/`Send_HandshakeAnswer`/`Send_InitData`/`Send_UpdateFileData`) are isolated in `Player`, so no code outside `Player` writes a player-directed `NetMessage`. The `Critter::Send_*` forwarders (per-critter "send to my own player") read the player from the link of the critter without taking a reference to it, so a forwarder needs the cover of the critter it runs on; code that covers only the subject takes the player with `Critter::GetPlayerForSend()` instead.
- **Fan-outs resolve a refcount-pinned recipient set.** `Critter::Broadcast_*` / `SendAndBroadcast_*` and the generic `SendAndBroadcast(ignore_player, player_callback)` build `Critter::GetBroadcastRecipients(ignore_player)` under the subject cover: each observer's player via `Critter::GetPlayerForSend()` (it takes a counted reference under the mutex of the link and needs no cover of the observer) plus map spectators via `Map::GetSpectatorPlayersForSend()` (a snapshot taken under the map's `_spectatorLock` `shared_mutex`, so the broadcaster needs neither the observer's nor the **map's** cover). The pinned vector of `refcount_ptr<Player>` keeps every recipient alive through the lock-free dispatch (`GetBroadcastRecipients`/`GetMapSpectators`/`GetSpectatorPlayersForSend` return an owning `refcount_ptr` vector; `ref_hold_vector` is reserved for the transient `copy_hold_ref(...)` loop-helper use).
- **Property broadcasts read the subject live.** Every property broadcast trigger fans out the ordinary `Player::Send_Property(type, prop, subject)` to each pinned recipient: it reads the subject's serialized bytes live via `Properties::GetRawData` (safe because the broadcaster holds the subject's cover for the whole fan-out) and writes only the recipient's connection under `_connectionLock`. The triggers: critter/critter-item (`Critter::Broadcast_Property`), global (`OnSendGlobalValue` → all players), map (`Map::SendProperty` Map case → map critters + spectators), location (`OnSendLocationValue` → `Map::SendProperty` Location case for each map in the location → map critters + spectators), and custom entity (`OnSendCustomEntityValue` → viewers resolved by the covered `ForEachCustomEntityView`, then dispatched lock-free). (A byte-snapshot optimization — capturing the payload once under the subject's cover and blitting it lock-free — was prototyped and reverted; the live-read fan-out is the current shape.)
- **TSA-guarded.** Both fine-grained locks are Clang [Thread Safety Analysis](../../../ThreadSafetyAnalysis.md) capabilities (`fo::mutex` / `fo::shared_mutex`), and the state they guard carries `FO_TSA_GUARDED_BY`: `Player::_connection FO_TSA_GUARDED_BY(_connectionLock)` and `Map::_spectatorPlayers FO_TSA_GUARDED_BY(_spectatorLock)` (each lock declared before the field it guards). Every lock-free path holds the lock via `scoped_lock`/`shared_lock`, so TSA statically enforces the guard on exactly the threads that lack the entity cover. Two accessors are `FO_TSA_NO_ANALYSIS` with a comment. `Player::GetConnection` reads the pointer under the **entity cover** alone, which TSA cannot model; that is enough, because the connection changes only under both the cover and the mutex. `Player::SwapConnection` takes the mutexes of both players, but TSA cannot follow the swap with `other->_connection`. Everything else that needs the spectators, the spectator legs of `Map::AddItem` / `RemoveItem` / `SendItemProperty` included, takes a snapshot under the lock and never touches `_spectatorPlayers` directly, so it stays TSA-clean without an escape hatch.

This is why `Critter::_player`, `Player::_controlledCr`, and `Player::_sendIgnoreEntity/_sendIgnoreProperty` are atomics published under their owner's cover — the broadcaster reads them without the recipient's cover. Message ordering survives because recipient resolution stays under the subject cover (the visibility grant `MapManager::ProcessVisibleCritters` inserts an observer into the reverse-visible set and the broadcast reads that set both under the subject cover, so a delta can never be enqueued ahead of its AddCritter; AddCritter ships a full snapshot, so even a reordered client message self-heals — the client decoder drops an unknown-entity message rather than faulting).

**Covered-by-design exceptions (intentionally NOT sync-free).** Sends that read the **recipient's own** state need the recipient's cover by construction — they are single-recipient sends issued under that cover, not broadcast distribution: `Send_LoginSuccess` (serializes the recipient itself), `Send_ViewMap` (reads the recipient's own `_viewMap`), `Send_AddCritter` (reads the recipient's controlled-critter visibility mode; sent from the visibility grant / map-load / transfer, which hold the recipient's cover — convertible only by threading the grant-computed vis-mode through its call sites). Every other `Player::Send_*` is **recipient-lock-free**, and its callers answer for the subject alone. `Map::SendItemProperty` and the `Map::AddItem`/`RemoveItem` item-appearance loops are also covered-by-design: not pure fan-outs but per-critter notify-and-react loops (`AddVisibleItem`/`RemoveVisibleItem` + a re-entrant `OnItemOnMap*` event with an early-return on item-context change), which require each critter covered; their spectator legs are lock-free. The critter destructor's teardown-invariant diagnostics read only raw members, so a refcount-driven `~Critter` on a worker thread outside the critter's cover reports a broken invariant instead of faulting.

**The state of an entity is proved at build time.** Entity methods and property accessors check nothing at run time. The [`entity-lifetime` audit](../../contributing/coding-contracts/entity-lifetime.md) runs in CI and proves on every path of the native server code that a thread uses the data of an entity only under a lock that covers it, that nobody uses an entity after scripts could have ended it, and that an entity gets nothing new once its destruction has begun. Code asks at run time only what the proof cannot know, where an entity comes from outside: from a script, a lookup by id or a way up through its holders.

| Question | Asks whether | Otherwise |
|---|---|---|
| `ValidateEntityAccess(entity)` | the current sync context covers the entity and it is not destroyed; no entity at all passes | recoverable `ScriptException` |
| `entity->ValidateAccess()` | the current sync context covers the entity | recoverable `ScriptException` |
| `EnsureEntitySynced(entity)` | the entity has a lock (the static content of maps has none) and is covered; from then on the current sync context holds that lock and the lock of the critter or player linked to the entity | recoverable `EntitySyncException` |
| `FO_VERIFY_AND_THROW(!entity->IsDestroying(), …)` | the destruction has not begun | recoverable `VerificationException` |
| `WorldChangeBan::VerifyInactive()` | no native code further down the call stack is in the middle of work that scripts must not disturb | recoverable `WorldChangeBanException` |

None of them belongs in a `noexcept` function, where a throw ends the process. `Entity::VerifyDetached()` asks once more at the end of every life: it stops the server when an entity ends while it has a holder, holds others or is linked to one.

After a call that can run scripts, server code asks its entities again before it uses them, and the audit proves that it does. Script exports say with the mark `FO_LTA_REQUIRES_COVER` which arguments a script has to lock, and the C# analyzer holds scripts to it ([entity lifetime and cover](../../contributing/coding-contracts/entity-lifetime.md)).

Two ordering contracts follow from this model. **(1) Script-export functions validate an entity argument before its first use.** Property accessors check nothing, so a read without the lock would be a silent data race. Every `FO_SCRIPT_API` function that uses the data of an entity argument therefore calls `ValidateEntityAccess(arg)` first, converting a caller's sync-scope violation into the recoverable frontier `ScriptException`, and the audit reports an export that does not; the `Server_Game_DestroyCritter(s)` family is the reference pattern. The receiver needs no check of its own, because the bridge has validated it. **(2) Ordinary manager entry points consume caller-owned cover; they do not acquire a missing container/holder.** The script caller covers every existing destination, source holder, map/location, or destroy dependency before crossing the native boundary. Manager code may use `EnsureEntitySynced()` only to retain the own lock of an entity already in that package across a detach or reparent. A genuinely fresh unpublished entity is different: `EntityManager::CaptureFreshEntity()` uses the private `EnsureFreshEntitySynced()` boundary before publication, without granting access to any pre-existing dependency. An omitted existing container or holder is therefore a caller error that fails validation; native create/destroy code must not repair it by replacing or widening the cover. Two dependencies show up only while a destruction runs, so native code locks them itself in a nested sync context: the spectators of the destroyed map, and the map on which a critter stands after its finish or unload handlers.

Script-facing typed destruction is handle-only. `Game.DestroyEntity`, `DestroyItem`, `DestroyCritter`, `DestroyLocation`, `DestroyMap`, and the bulk `DestroyEntities` / `DestroyItems` / `DestroyCritters` variants accept a live handle or handle array, never an id. A project that stores only an id must resolve it with the matching `Game.Get*` lookup, narrow the nullable result, acquire the entity and required parent cover, and pass that handle. `Game.DestroyUnloadedCritter(ident)` is intentionally id-based because an unloaded persistent critter has no live handle; it returns successfully when the `Critters` collection no longer contains that id, making cleanup retries idempotent, and deletes the stored row otherwise.

If one of these questions fails at run time, fix the owning top-level path (job dispatch, script entry, sync widening, entity creation/registration, or holder transfer) so the entity cover is acquired before the code can reach the question at all. Do not treat the method that asks as the synchronization boundary unless that method is itself the top-level entry point.

Connected players are processed by keyed `WorkerPool` jobs. `OnPlayerConnected()` submits a `NotLoggedInPlayerJob()` for the temporary player object, and `OnPlayerLoggedIn()` cancels the not-logged-in job key and submits the logged-in `PlayerJob()`. `Player.HardDisconnect()` and other hard-disconnect paths only mark the underlying connection as disconnected; logged-in player teardown (`OnPlayerLogout`, critter detach, view reset, destroyed mark, and unregister) belongs to the next `PlayerJob()` pass through `ProcessPlayer()`. Code that continues after a script-visible player event should validate possible connection/control changes, but it should not treat hard disconnect as an inline player-destruction path. A `NetBufferException` raised while either job reads its connection's input is the peer's framing fault: the job logs a warning and hard-disconnects only that connection, and every other exception type still reaches the exception reporter (see [Inbound hardening](../authority-and-networking/#inbound-hardening-untrusted-client-server)).

`WorkerPool` normally takes the oldest due job. When work backs up, the earliest due `PlayerJob()` or `NotLoggedInPlayerJob()` with input can go first. A connection has input from the moment its job is submitted or woken by arriving data until the job runs. A run that leaves messages unread, for example because it has already read `MaxMessagesPerProcessPass` of them, keeps the input for the next run, and so does a run after which a closed connection still has to be taken down. The periodic run of an idle connection only sends pings and checks timeouts, so it takes its turn like any other work. If no connection has input, the earliest due movement with an observer can go first instead. After either overtakes an older job, the next worker must take the oldest due job. The pool excludes jobs on hold and jobs scheduled for the future. This rule shortens the wait for a worker. Acquiring entity locks can still take time.

`StartCritterMoving()` marks the job when the critter has a controlling player, a player who sees the critter, or a map spectator who can see it. This includes a controlling player who already predicts the route and needs no echo. Observers come and go on the way: a critter that comes into a player's sight, or into a map view that a player opens, is marked at once (`MarkCritterMovementObserved()`), and every run of the job sets the mark anew for its next one. Delivery still checks current visibility.

A run of the job makes every step that is due when the critter has an observer. Without one it makes a single step, releases its locks and, while steps may be left, runs again at once behind the work that has become due meanwhile. A critter that nobody sees and that is far behind its plan therefore does not keep its map from other critters and players until it has made up the whole way.

`SwitchPlayerCritter()` sends the new critter's initial info before `OnPlayerCritterSwitched`. `OnCritterSendInitialInfo` can re-enter scripts and detach or switch the player again, so the switch notification is emitted only if the player still controls the same critter after initial-info scripts return. Switching to no critter sends `RemoveCritter`, detaches the previous chosen server-side, and sends `AddCritter` for the same entity as an ordinary non-chosen view. An active client therefore clears `HasChosen` immediately without making the still-loaded critter disappear. Initial info for a critter off the map covers only that critter — the script attaching it delivers the rest of its off-map group with `Critter.SendOffMapGroupInfo()` (see the independent-roots section above).

`Critter.IsPlayerOffline` reports that a player-controlled critter has no attached player. It is an ordinary synced property (`Common PublicSync`, not `Mutable`) that the server maintains: `Critter::MarkIsForPlayer()` sets it, `AttachPlayer()` clears it before it publishes the player link and writes `Player.ControlledCritterId`, so the attaching player receives the connected state with its own critter, `DetachPlayer()` sets it after it resets that ID and removes the link, so only observers receive that change, and `UnmarkIsForPlayer()` clears it. Clients read it through `Critter.IsOffline()`, which also requires `ControlledByPlayer`. The Engine sends no other connect or disconnect notification for a critter.

The Engine keeps no history of this link. A project that needs the time without a player or the last controlled critter records it in a [post-set reaction](../../how-to/scripting/lifecycle-and-concurrency.md#property-transformation-versus-post-set-reactions) on `Critter.IsPlayerOffline` or `Player.ControlledCritterId`. `OnPlayerCritterSwitched` does not replace such a reaction: it fires only for a switch from one critter to another, not for a first attachment or a plain detachment.

Typed entity destruction has a single active owner once the target is marked `Destroying`. `OnItemFinish`, `OnCritterFinish`, and `OnLocationFinish` handlers may observe the entity and may issue redundant destroy calls, but they must not complete the same teardown inline; the native owner asserts that the entity still exists after the finish event. Map and location destruction apply the same rule across the owning pair. Once `DestroyMap()` marks a map as destroying, scripted events in that flow may not destroy the owning location to take over the same map; `DestroyLocation()` asserts that none of its maps is already in another destroy-flow before it marks them. `OnMapFinish` and `OnMapRemoved` handlers therefore run while the map still exists, but native continuation asserts that the same map and location were not destroyed behind the current owner. Map content destruction may still detach an already-`Destroying` critter from the map without issuing another finish event; this only completes the map containment edge when the critter's own destroy owner is still active. An item that is already `Destroying` leaves a holder that ends before it in the same way. For the same reason, removing an item from a critter that is already `Destroying` (inventory teardown inside `DestroyCritter`) does not fire `OnItemInvOut`: the item is being destroyed with its owner rather than relocated, and re-entering scripts there would let an item-movement handler attach a new inner entity (for example a modifier `StartEvent`) to the already-destroying critter, which the entity layer rejects. Normal item moves on a live critter still fire the event. An `OnCritterFinish` handler that hands an item over gets no event either, so a project that keeps inventory state on the item clears it in that handler.

An entity that is being destroyed gets no new holder, and nothing can be moved into it: such a call throws before it changes anything. Regenerating a map keeps the map alive, so other threads can bring content in while the handlers of the old content wait for locks. `RegenerateMap()` destroys the old content in passes; when a pass leaves as much content as there was before it, the call throws `Map content destruction made no progress`.

`WorkThread` and `WorkerPool` each expose a raw completed-job counter through a `GetDiagnostics()` snapshot. `ServerEngine` keeps a separate throughput counter for jobs that should be visible in server stats: the `_starter` initialization sequence is excluded, and recurring service jobs that mostly reflect scheduler cadence (`SyncPointJob`, `TimeEventJob`, `FrameTimeJob`, `HealthFileJob`, and `HealthFileWriteJob`) are excluded too. The always-open Info summary reports jobs per second, jobs per minute, total completed visible jobs, and CPU load for the machine and current process. The separate `Performance details` panel is closed by default and expands raw per-executor job counts, worker-pool internals, and per-core system CPU load. Job throughput is the live server cadence metric. `Tracy` shows it as the "Server jobs per second" plot.

`WorkerPool::GetDiagnostics()` also reports the backlog: `OverdueJobs` counts due jobs that still wait for a worker, without the held ones, and `LongestOverdue` is how late the oldest of them is. `Performance details` and the health file show both as `Worker pool overdue jobs` and `Worker pool longest overdue`. A backlog that does not shrink means that `Server.WorkerThreads` is too small for the load or that workers wait on entity locks; compare it with the process CPU load to tell the two apart.

A player job takes the lock of its player before it reads the input. When that wait lasts 200 ms or longer, the server logs `Player job lock wait` with the peer, the player and `wait_ms`. An `RPC runtime warning` with `cause=input-queue` next to this line means that the input waited for a lock, and more worker threads will not help. The same warning without it, while the health file shows overdue jobs, means that no worker was free.

`FrameTimeJob` updates the engine `FrameTime` cache every `Server.FrameTimePeriodUs` microseconds; the server does not start with a value of 0 or below. Server movement uses this cached frame time for `MovingContext` start times, speed changes, step advancement, and outgoing movement snapshots instead of calling `nanotime::now()` in those hot paths.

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
- player flow: `OnPlayerLogin`, `OnPlayerLogout`, `OnPlayerCritterSwitched`;
- player-controlled motion: `OnPlayerMovementAuthority`, `OnPlayerMoveCritter`, `OnPlayerDirCritter`;
- critter motion/lifecycle: `OnCritterMoved`, `OnCritterStartMoving`, `OnCritterStopMoving`, `OnCritterTransfer`, `OnCritterPreLoad`, `OnCritterInit`, `OnCritterFinish`, `OnCritterLoad`, `OnCritterUnload`, `OnCritterSendInitialInfo`;
- map/location lifecycle: `OnLocationInit`, `OnLocationFinish`, `OnMapInit`, `OnMapFinish`, and [`OnMapGenerate`](../maps-and-movement.md#item-selection-during-generation) before a map is filled;
- map presence: `OnMapCritterIn`, `OnMapCritterOut`, `OnOffMapCritterIn`, `OnOffMapCritterOut`;
- item lifecycle: `OnItemInit`, `OnItemFinish`, `OnItemInvIn`, `OnItemInvOut`;
- static item trigger: `OnStaticItemWalk`.

`Player` also declares its own `OnLogout` and `OnCritterSwitched` for handlers of one player.

These are engine extension points. The scripts that implement actual game rules belong to the embedding project.

All three login entrypoints (`LoginPlayerToNewRecord`, `LoginPlayerToExistentRecord`, and `LoginPlayerToTempSession`) preserve a client-visible failure boundary specifically for `OnPlayerLogin`: if the event chain stops (including because a subscriber throws), the server queues `EngineInfoMessage::NetLoginScriptFail` on the connection that owns the active attempt before requesting its graceful disconnect. Other exceptions still unwind through the entrypoint's rollback guard and retain the existing hard `DisconnectReason::LoginFailed` path. The embedding client is responsible for turning an unexpected connection failure during an unfinished login attempt into a general localized error; exception text and stack details are never sent to the client. A logout that has begun wins over a new login of the same player: until the old player object is gone, the login fails with `Existing player is logging out and cannot reconnect`, and the client has to log in again.

A player record stores the player's name as `_Name` beside its persistent properties. `LoginPlayerToNewRecord` writes it, `LoginPlayerToExistentRecord` restores it before registering the player, and `Player::SetName` (script `Player.SetName`) updates it whenever the player has a record, so a renamed player keeps the new name at the next login. A temporary-session player has no record; its name lives only in memory.

`OnCritterPreLoad` is the persistence-migration boundary. `EntityManager::LoadCritter()` fires it once after the critter properties, inventory, and inner entities have been restored, while the critter is registered but still detached from any map. The event precedes map or off-map group entry, `OnCritterInit(cr, false)`, visibility processing, and `OnCritterLoad`. New critters do not receive it. Player-bound loads mark the critter `ControlledByPlayer` before the event, so handlers observe the real controllable state. Map transfers are locked for the callback, so handlers can normalize persisted state and inventory without relocating the critter. The critter has no off-map group yet, and during world startup the rest of the world may be only partially restored, so handlers must confine themselves to the critter's own persisted state and inventory — resolving, loading, or relocating other persisted entities is not supported at this boundary. A handler may explicitly destroy the restored critter as a clean migration drop: successful destruction returns null without setting the load-error flag, allowing an owning map to remove the stale id and continue startup; dropping a player-bound critter makes the direct-load wrapper throw, and pruning outside references to the dropped id (rosters, follower links) stays with the embedding project. A handler that may reject the load returns `EventResult`: its `StopChain` or exception stops the event chain, and `EntityManager::LoadCritter()` converts that stopped chain into a load error, so the database load fails instead of exposing partly migrated state; the persisted record itself is kept. A Managed handler without a result cannot reject the load: its fault is reported and the load continues.

`MapManager::Transfer()` emits `OnCritterTransfer` only after the critter transfer, attached-critter transfers, and final visibility refresh finish. Nested event paths may destroy the transferred critter or previous-map argument before that final notification attempt; event dispatch suppresses script callbacks whose entity arguments are already destroyed, so the notification needs no check of its own. If a handler of an entry event destroys the critter or takes it away from the target, the transfer ends there without an error and does not emit `OnCritterTransfer`.

For a transfer between maps, exit events run while the source still owns the critter. If their handlers have transferred or unloaded the critter or begun to destroy it, the transfer ends without an error. Otherwise it validates the destination map before searching it for a safe hex, or resolves the destination off-map group: the group of the named group critter, or a new group. If that preparation throws, the source still owns the critter. Earlier movement changes, detachment of attached critters and callback effects can remain.

`Map::FindStartHex()` checks the center first and searches only within the requested radius. `Critter.TransferToMap()` normally searches up to two hexes away, first avoiding triggers and then allowing them. A precise transfer skips the search. `CritterManager::CreateCritterOnMap()` also looks for a movable hex within two steps if the requested hex is blocked. Both paths keep the requested position when the search finds no alternative.

`Critter.LeaveOffMapGroup()` splits an off-map critter into its own group. Cover all members first with `Sync.WidenCritterWithOffMapGroup`. A mapped critter or a locked transfer raises a script exception. A lone member retains its group and revision without an event. Otherwise `OnOffMapCritterOut` sees the original group, both groups get fresh revisions and each side loses visibility of the other. There is no map load or `OnOffMapCritterIn`. The caller owns any project-specific trip registration and movement state. The native `MapManager::RegroupOffMap` uses an empty target ID for this split. A missing nonzero target still leaves the group intact.

When the critter is already off the map, `Critter.TransferToOffMapGroup(groupCr)` regroups it without a transfer. `OnOffMapCritterOut` sees the original group; the target group is resolved only after that event. If the callbacks destroyed the group critter, moved it onto a map or already merged the two groups, the critter keeps its group. Otherwise it leaves its group and joins the group critter's group, and both groups take new revisions. Cover both groups with `Sync.WidenForTransferToOffMapGroup`. After the exit handler the server checks cover for both current member lists before sending any changes. There is no map reload or `OnOffMapCritterIn`. The departing client receives `RemoveCritter` for each former peer before `AddCritter` for each new peer. The former peers lose the departing critter and the new peers gain it. Like a transfer, it rejects a critter whose map transfers are locked. `CritterTransferKeepsSourceWhenDestinationPreparationFails` and `CritterRegroupKeepsGroupWhenExitChangesLeader` cover both paths, and `OffMapGroupRevisionsChangeWithMembershipAndNeverRepeat` covers the revision contract.

Script event handlers may re-enter item movement while an item is already in its committed add state. Native helpers that report a completed move therefore validate the final ownership after firing the event: `AddItemToCritter()` throws if the committed item no longer belongs to the target critter, `CreateItemOnHex()` / script `Map.AddItem()` throw if the created item no longer belongs to the target map hex, and `MoveItem(..., Map*)` returns it only if it still belongs to the target map. When the target critter, map, or container is already being destroyed, `MoveItem()` throws before it changes anything, and the item stays with its holder. When handlers of the removal events begin to destroy the item or the target, or place the item somewhere else, the move ends there and returns null. `CreateItem()` throws when the init events begin to destroy the new item. `MoveItem()` transfers a whole item. The project owns stack splitting. Map-item add, visibility, and property broadcasts snapshot the item's map/hex context; if `OnItemOnMapAppeared`, `OnItemOnMapDisappeared`, or `OnItemOnMapChanged` moves, destroys, or otherwise detaches the item from that context, the outer broadcast stops before notifying more observers or spectators. Removing an item from a holder fires events after the item has already been detached, so handlers can destroy that detached item or move it to a holder: `Game.MoveItem` accepts an item without a holder and only places it.

`Game.OnItemInvIn(cr, item)` runs after an inventory addition. `Game.OnItemInvOut(cr, item)` runs after removal, with `Ownership = Nowhere` and `CritterId = 0`. Loading a saved inventory restores the stored properties and membership directly, without these events.

The Engine does not know which project properties describe the place of an item in the inventory and never changes them. Such a value stays on the item when it changes its holder, and a new item can receive one from `Game.CloneItem`, a map or a prototype. Clear it in `OnItemInvOut`, and in `OnItemInit` when `firstTime` is true. For a change within one inventory, the project writes the values, calls `item.RefreshVisibility()` when the answer of the visibility rule may have changed and fires its own event. See [the equipment example](../../how-to/mechanics/equip-slot.md).

During placement, only a new entry in an observer’s visibility set sends `AddItemOnMap` and fires `OnItemOnMapAppeared`. An earlier callback may already have refreshed that observer. Removal clears the entry, so placing the same item again still announces it. When a map item property changes, each remaining observer must still be alive, on this map and able to see the item.

`Map::RemoveItem()` detaches the item, clears it from every observer's visible set and queues the client removals before the first `OnItemOnMapDisappeared` callback. The callback can destroy the detached item or place it again with `Game.MoveItem()`. Either action stops the remaining callbacks for the old placement. A critter that leaves the map before its turn is skipped.

Walk trigger processing is scoped to the critter's current trigger context. If `OnStaticItemWalk` or an item's `OnCritterWalk` moves, transfers, destroys, or otherwise detaches the critter from that context, `VerifyTrigger()` stops processing the remaining triggers from the old map/hex. One step reports the static exits first, then the static entries, then the exits and entries of dynamic items. Before each `OnStaticItemWalk` and `OnCritterWalk` notification, `VerifyTrigger()` checks that the map still contains the original item. To receive an entry, an item must also still lie under the critter and remain a trigger; an exit is reported wherever the item is now. Removing a trigger in an earlier callback suppresses its remaining notifications even within the same entry or exit phase. A replacement with the same id cannot receive them. A critter crosses triggers with its whole footprint (the hexes that block movement; just its own hex when `Multihex` is 0). A step enters a trigger when any hex of the new footprint lies on it and no hex of the old footprint did, and exits it when no hex of the new footprint remains on it, so sliding along a trigger that spans several hexes fires nothing. Identical triggers that touch each other by a hex of their footprints (same prototype and the same properties apart from the placement properties `Hex`, `Dir` and `MultihexMesh`) count as one trigger, so a step between them fires neither an exit nor an entry; triggers that differ in any other property stay separate. A trigger that covers several footprint hexes fires once per phase. This is the default `GroupBoundary` value of the item property `TriggerPolicy`; `ItemBoundary` fires for each item separately, and `EachStep` repeats the entry on every step inside the trigger (see [movement trigger policy](../../how-to/content/map-format.md#movement-trigger-policy)). A step costs about 2 microseconds with a footprint of 0, wherever the trigger band is and however large it is, and about 20 to 35 microseconds with a footprint of 2, because both footprints are scanned; stepping between touching identical triggers costs about 25 microseconds, and about 120 microseconds when each is a block of 200 hexes, because their properties are compared. `StaticTriggerWalkStepCost` (opt-in `[!benchmark]`, `TRIGGER_STEP_COST` lines) measures these cases.

### Restoring a critter on its stored map

`Game.LoadCritter(crId, forPlayer, map)` restores a player-controllable critter or an NPC directly onto its stored map. The two-argument `Game.LoadCritter(crId, forPlayer)` keeps the off-map path: the restored critter joins a new off-map group. The embedding project resolves and covers the target map; the engine does not load a map or choose a campaign location implicitly. Both overloads provide cover for the returned newly registered critter: registration captures it in the current synchronization context before publication.

For a preliminary destination lookup, read the raw `MapId` field of the `Critters` record with the existing `Game.DbGetRecord` API and validate the record and field value. Zero denotes off-map placement. This raw query applies neither entity/prototype migrations nor property defaults. The actual load still follows the ordinary migration/property-loading path and rechecks its resulting stored map id against the supplied map, so a stale or unmigrated preliminary lookup cannot silently place the critter on another map.

The restore rejects an already loaded id, a destroyed target, a different stored map id, or an out-of-bounds loaded position. It restores inventory and inner entities and sets the player-controllable flag according to `forPlayer` before `OnCritterPreLoad` runs while detached. Successful attachment preserves the loaded hex and direction and creates no off-map group. NPCs enter the map's NPC list and persistent critter-id list; player-controllable critters enter its player list. Restoration emits `OnMapCritterIn` after attachment, then runs `OnCritterInit(cr, false)`, visibility processing and `OnCritterLoad`. It does not perform an ordinary map transfer or emit `OnCritterTransfer` or `OnOffMapCritterIn`. A failed detached load unregisters its partial runtime graph without deleting recoverable records. Destruction by a lifecycle callback stops later load phases. A callback that moves the surviving critter away from the requested map/hex or destroys the target makes the restore throw as a signal; its valid world/database effects remain, without rollback.

Native loading uses one `ServerEngine::LoadCritter(cr_id, for_player, nptr<Map> map = nullptr)` implementation. Omitting the map selects off-map loading into a new group; supplying it selects stored-map restoration. The two script overloads keep their existing signatures and cover requirements. Both paths call `MakePersistent(cr, true, true)` after load validation and before attachment to establish explicit persistence and persist child entities. Each path fires its destination entry event before init. Initialization precedes initial visibility processing, so subscriptions established during init observe the first appearances. Item-visibility fan-out retains the critter and map and stops if a callback destroys either or moves the critter to another map.

Native `EntityManager::LoadCritter(cr_id, for_player, stored_map_id, is_error)` accepts an optional output borrow, `nptr<ident_t> stored_map_id`, before the final `bool& is_error`. Pass `nullptr` to omit the output. A supplied output receives the restored map id after registration, before the detached critter's `MapId` is cleared and preload runs. If loading stops before this assignment, the output is unchanged. The caller compares that id with the target map after preload and cleans up a failed detached graph without deleting recoverable records.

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

`Source/Server/EntitySync.{h,cpp}` implements the cover model. Every player, critter, item, map, and location owns an `EntityLock`. A custom entity uses the lock of its holder, and the static content of maps has no lock. A thread proves read access by holding the lock of the entity or an appropriate ancestor/widen-chain cover. Parentage mutations require the entity's own lock directly.

Raw atomic links are used where covered identity checks must stay lock-free:
`ServerEntity::_parent`, `Critter::_player`, and `Player::_controlledCr`. An
uncovered accessor cannot safely perform a bare pointer load followed by
`TryAddRef()`, because replacement could release the link's last reference in
between. The first two links own their target, so they are `atomic_refcount_nptr`:
it counts the target itself and shares one `atomic_mutex` between load-plus-pin
and replacement. The third has such a mutex beside it. The old owner is released
only after the new pointer is published.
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

Waiters are FIFO. A per-waiter atomic state distinguishes waiting, granted, and aborted during shutdown; shared waiters batch until the first exclusive waiter. Multi-lock `Ensure` is all-or-nothing and takes what the context lacks in global order; it never releases a held lock and never waits in a queue. When the shutdown drain exceeds its grace window, shutdown aborts the waiters parked on every registered entity lock and on the Game lock. The abort is not sticky: later acquisitions wait as usual, so the remaining shutdown stages can still take these locks.

Server property lock acquisition can throw `EntityLockWaitAbortedException` if shutdown cancels its wait. Native callers install release guards only after acquisition succeeds. The frame job treats that exception during shutdown as the end of its schedule; any other failure is reported, and the next run starts after `WorkerPool::FAILED_RUN_DELAY`. When the wait of `SyncContext::SyncEntities()` is aborted, the outer contexts of the thread get their locks back before the exception leaves, and the context that waited holds no entity. After an aborted `YieldLocks()` every context of the thread, the calling one included, has its locks back. `ServerFrameAdvanceUnwindsWhenGameLockWaitIsAborted` and `ServerShutdownAbortsGameLockWaiters` cover these paths.

Each active `SyncContext` accumulates only the time its thread is parked in the atomic wait inside `EntityLock::Acquire`, `AcquireShared`, or `RegisterDescendantHold`. The duration is also added to every outer context in the synchronous call chain, because an outer script's wall time includes a nested script callback's wait. Queue insertion, uncontended acquisition, lock bookkeeping, and ordinary native/script execution are not counted as lock wait. `ServerEngine::RunScriptContext()` returns that accumulated duration to the scripting backend so diagnostics can separate contention from execution cost.

Holder counts use an inline linear vector because millions of entity locks usually have only a few concurrent holders and must allocate nothing while idle. Per-sync cover and held-lock lists use `small_vector` sized to measured common paths; owner collections remain `vector` where incomplete `ServerEntity` types prevent inline storage.

The cover of a context is always complete. A context that holds the lock of a critter also holds the lock of the player who controls it, and the other way round. On every other lock above its entities it holds a `DescendantHold` mark. When a nested context gives an entity a new holder or links a player and a critter, the outer contexts of the thread get the missing marks and locks too. So an entity that one context covers is never covered by another thread through a different path.

`SyncContext::SyncEntities()` first tries to take its request without waiting. If it has to wait, it gives away the locks of all contexts of the thread, the outer ones included, and holds nothing meanwhile. Then it takes them back together with the request, with the cover of every context computed anew from the present holders. So a wait in a nested script context may let another thread change, move, or destroy an entity that an outer context holds. After any call that can wait, code reads the state and the links of its entities again.

`SyncContext::YieldLocks()` always gives the locks of the whole thread to the waiters and takes them back in the same way. Scripts use `Game.SyncYield()` via `Sync.Yield()`. A `Sync` helper that locks an entity together with its map, group or attachment retries on a later frame with `ScriptTask.Delay(0)` when one of these is being destroyed or unloaded, because that operation may be waiting for this very handler to end.

`SyncEntities()` and `YieldLocks()` throw `EntitySyncException` when their context holds the `Game` singleton, when a nested context of the same thread is active, and inside a handler of a write to a `Game` property. Below a `WorldChangeBan` nobody waits: `YieldLocks()` throws `WorldChangeBanException`, and so does `SyncEntities()` for an entity that the thread does not cover yet.

### An entity being destroyed

An entity marked `Destroying` remains in the cover held by its destroyer's thread until it is actually `Destroyed`. `SyncContext::WidenEntities()` retains that owner while adding other entities, so a finish handler can still operate on its subject. For every other thread it counts as gone, so managed `Sync` helpers accept a destroying handle only when `Game.IsEntityLocked` confirms current-thread cover; a destroyed handle is always unavailable. Lifecycle races that end in an unavailable handle return false without publishing a failure diagnostic; unrelated synchronization failures still report. `ServerSyncWidenKeepsHeldEntityBeingDestroyed` and the managed Sync harness pin both sides of this boundary.

## Entity ownership and persistence

`EntityManager` (`Source/Server/EntityManager.h`) is the central registry and persistence boundary for server entities.

It owns:

- loading persisted locations, maps, critters, items, custom entities, and inner entities;
- registering/unregistering players, locations, maps, critters, items, and custom entities;
- persistent/non-persistent state through `MakePersistent()` and recursive persistence helpers;
- entity destruction and inner-entity destruction;
- custom entity creation/loading/view enumeration;
- entity document storage through `StoreEntityDoc()` and `LoadEntityDoc()` / `LoadEntityDocs()`.

Item trees are restored level by level. `LoadItems()` uses one `DataBase::GetMany()` for every container nesting level, registers that batch, and then loads its children as the next level. A critter inventory or map item tree therefore costs one database request per depth (or one query per 1000 ids of that depth on Mongo), not one sequential request per item. A missing record is logged, marks the load failed, and is pruned from its holder while sibling records from the same batch still restore.

Custom inner entities are batched per holder entry in the same way: `LoadInnerEntitiesEntry()` passes the id list to `LoadCustomEntities()`, and a missing record is pruned without discarding siblings.

Custom entities held directly by the global game object share its singleton `EntityLock`. Managed scripts take that lock through `using GameLock scope = GameLock.Acquire();`; raw `Game.Lock()` / `Game.Unlock()` are reserved for the wrapper. When an engine operation synchronizes one of those entities inside the scope, the current context reuses the singleton acquisition instead of tracking the same physical lock twice, and scope disposal releases it completely.

Fresh entity ids come from a range of `Server.EntityIdReserveBatch` ids whose upper bound is persisted as the Game `LastEntityId` property. Persisting a new range takes the Game singleton lock, and that lock ranks above the registry lock because code inside a `GameLock` scope looks entities up. `ReserveRegistrationId()` therefore reserves the id before a registration takes the registry, and no thread waits for the Game lock while it holds the registry; `FlushExactEntityId()` takes the Game lock first as well. The bound is stored before any id of its range is handed out. `ServerEntityIdReserveWaitsForGameLockOutsideRegistry` pins the order.

The Game lock also ranks above a player's connection lock, because writing a public Game property or calling a client from inside a `GameLock` scope sends to players while the Game lock is held. `Player::Send_LoginSuccess()` and `Player::Send_InitData()` therefore take the Game lock before the connection and hold it until the message with the global values is written, so a value that changes meanwhile is sent after that message; no thread waits for the Game lock while it holds a connection. `PlayerGlobalVarsAreCapturedBeforeTheConnectionIsTaken` pins this order.

A holder's restore index lists exactly the held entities that have their own records: `Map.ItemIds`, `Critter.ItemIds` and `Item.InnerItemIds` for items, `Map.CritterIds` for critters that are not player-controlled, `Location.MapIds` for maps, and the ID list of a persistent holder entry for custom entities. Temporary entities are never listed, also in a temporary holder; locations, critters in off-map groups and player-controlled critters have no restore index. Attaching a persistent entity lists it; promotion lists an entity when it gets its record and demotion unlinks it before deleting the record. A temporary entity keeps its live holder and remains in the running world. Promotion records children before the holder that lists them and demotion removes a holder's record before its children's, so an interrupted change leaves unreferenced records rather than references to missing ones. Every listing change is strict, and detaching a temporary entity leaves the index untouched. `MakePersistent()` requires the entity and the holder of its restore index to be covered before changing persistence or the index. Missing records on load remain errors.

Entity changes are persisted when relevant properties are saved by `ServerEngine::OnSaveEntityValue()` through `PropertiesSerializer`. The database facade and backends are documented in [Persistence](../persistence/).

A persisted entity whose proto resolves through a `Proto <Type> Remove <Name>` migration rule is **dropped** on load: `CheckMigrationRule()` represents a `Remove` rule as an engaged `optional` containing an empty hash, while `nullopt` continues to mean that no rule exists. `ParseEntityDoc()` detects that empty replacement and returns an empty document **without** flagging a load error, so each loader (`LoadCritter` / `LoadItem` / `LoadLocation` / `LoadMap`) returns null and its owner removes the id from its child list while the rest of the load continues. A custom inner entity with prototypes follows the same path: `RestoreCustomEntity()` skips an empty document without raising a load error, because every genuinely unreadable document has already been flagged by the document loader, so a retired entry in a holder list such as a critter's `Modifier` instances disappears while its siblings and the holder load normally. A genuine failure beside the dropped entry still fails the whole load and leaves the stored holder lists untouched. `OnCritterPreLoad` destruction is the script-controlled equivalent for a fully restored critter and also returns null without a load error after `DestroyCritter()` removes its persistent graph. A proto that is simply absent (covered by no migration rule) still surfaces as a fatal `proto not found` load error, so deliberate deletion and accidental content gaps stay distinct. A dropped critter requested directly through `ServerEngine::LoadCritter()` is not silently returned — the wrapper raises so a player login cannot continue without its character.

Persisted properties whose base type is a proto reference use the same distinction while their owning entity is restored. A rename stores the replacement proto id in memory. An empty replacement produced by a `Remove` rule clears the value only when the property is `Nullable`; a non-nullable property still rejects it because the embedding project must provide a valid replacement. An unknown proto with no migration rule remains an error. This conversion happens before script load events, so a script migration can repair related nullable fields after the entity is structurally loadable.

`ServerEngine::UnloadCritter()` removes the live critter and its inventory graph from the registry while retaining their persistent database documents. This applies equally to player characters and NPCs. An NPC that is persistent only because its map or location is would lose that persistence, and its record, when it leaves the map (`Map::RemoveCritter` demotes an implicitly persistent critter), so `UnloadCritter()` first makes its persistence explicit; the record survives and the critter loaded from it owns it on its own. Registration removal takes an explicit database-deletion choice, as item and custom-entity removal already do; being an NPC is not a reason to delete a record during unload. Changes that `OnCritterUnload` handlers make to persistent properties are saved; see [persistence during critter unload](../../how-to/scripting/lifecycle-and-concurrency.md#persistence-during-critter-unload). An item whose destruction has already begun leaves the critter while changes of the critter are still saved, so the critter comes back without it. The code that began to destroy the item finishes that. `CritterManager::DestroyCritter()` remains the NPC-only permanent-deletion path and deletes the critter and inventory documents.

If database restoration reports an error to `ServerEngine::LoadCritter()`, that branch releases partially loaded entities without deleting their surviving documents. It leaves alone a critter whose destruction a handler has already begun: that destruction ends it together with its record. The loader may prune a missing inventory id from the owner document; a later load can then recover the remaining graph. `ServerUnloadLoadKeepsPersistentNpcAndItemRecordsUntilDestroy` and `ServerFailedNpcLoadKeepsRecoverableRecords` in `Source/Tests/Test_ServerEntityLoading.cpp` cover these boundaries with actual NPCs, storage commits, unload/load operations and final destruction.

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

A handler refuses what a peer sent by raising `ClientDataValidationException` (or `UnknownMessageException` for a message type the session may not send), both `NetBufferException`: `PlayerJob()` and `NotLoggedInPlayerJob()` log one warning and hard-disconnect that connection with `ProtocolError` without reporting, so one forged message cannot end a headless server. This covers an unexpected message type, a `Process_Property()` request the client may not make, a sender clock outside the native clock range, a movement lease that is not finite or positive where required, control steps or steps that do not describe a walk on the map, a plan longer than `Movement.MaxPathFindLength` or not straight between its control steps, and a direction angle outside 0 through 359. A request naming an unknown map or critter is logged and ignored instead. A movement order for a critter the player does not control is answered with a refusal when the player sees that critter, and dropped without a trace otherwise. `Process_Move()` also drops a plan whose bridge from the critter's server hex would make it longer than the 16-bit control steps address, answering with the critter's authoritative movement. See [Networking](../authority-and-networking/) for the full list.

`ProcessPlayer()` drains up to `MaxMessagesPerProcessPass` buffered messages per job pass in a loop, with the player synced once by `PlayerJob()` before the loop. Script reached from a message handler never runs in the job's **primary** SyncContext: every script execution of every backend goes through the engine's virtual `RunScriptContext()` hook, and `ServerEngine::RunScriptContext()` creates the nested `ScopedSyncContext` used by that script context. Event, setter, and remote-call dispatchers do not create additional synchronization scopes. When `SwitchPlayerCritter()` creates a new `Player`/`Critter` sync-widen pair, it recursively retains both locks in every active context that already owns either half before publishing the link. An ancestor that entered with only the player therefore still covers the newly attached critter and its subtree after the temporary script context releases. A script `Sync::Lock(...)` replaces the held lock set of the *current* context with exactly the requested entities, so the primary context covers the player again when the script returns. While such a call waits, though, the locks of the primary context are given away too, and another thread may change or destroy the player. Non-server engine implementations run the callback without synchronization. The engine-side handlers that re-sync the primary themselves (`Process_Move()` / `Process_StopMove()` / `Process_Dir()` / `Process_Property()`) always include the player in the requested set. The drain loop re-checks `player->IsDestroyed()` each iteration because of such waits and because handler script may destroy the player itself. The cover matters because the handler of a later message uses the player at once and checks nothing: without it the handler would read data that another thread is changing. The `entity-lifetime` audit proves that the loop uses the player only under this cover.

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

A transfer inside one map does not reload it on the client, which keeps every critter and item it was told of. The player's client is therefore told to remove what the new place does not show before the visibility sets are built anew. `WatcherSeesTheWalkInAnyOrderOfMessages` checks this on both sides.

### `CritterManager`

`CritterManager` owns critter creation/destruction and inventory-holder operations:

- create a critter on a map;
- destroy a critter;
- destroy a critter inventory;
- add and remove items from a critter.

`Critter` itself owns visibility sets, attached player/critter relationships, moving state, map-transfer locking, visible item checks, broadcasting helpers, and critter-specific script events.

Master destruction preserves/detaches passengers; passenger destruction removes the master’s entry. Under entity lock, `DetachFromCritter()` accepts destroying endpoints and skips their own snapshot; survivors receive updates. `SendAndBroadcast_Attachments()` must not be called for a destroying critter; the audit reports such a call. New attachments to destroying endpoints are forbidden. `CritterAttachmentDestruction` tests both orders over an encrypted connection.

### `ItemManager`

`ItemManager` owns item creation, cloning, destruction, and movement between holders:

- create loose items and map items;
- add items to containers and critters;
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

Client movement requests enter through `Process_Move()`, `Process_StopMove()`, and `Process_Dir()`. The server validates the request, applies script events such as `OnPlayerMoveCritter` and `OnPlayerDirCritter`, then updates the authoritative `Critter` and broadcasts the resulting state. Stop-move packets include the client's current hex and hex offset; the server normalizes that pair to a canonical in-bounds hex/offset, reconciles positions that lie on the critter's current authoritative `MovingContext` path, and allows a small pathfinding-validated correction for rapid start/stop input that stopped between path centers. Client and server name a standing place by one rule, `PathFinding::NormalizeStandingPlace()`: if rounding a sub-hex offset would put the critter into a neighbor it cannot step into with its whole body, the reported logical hex stays and the offset is clamped instead of snapping toward the blocker. This lets client and server converge without accepting arbitrary stop teleports. If the reported stop position cannot be reconciled, the server stops at its authoritative position and sends that final position back to the controlling player; only a successfully reconciled stop may omit the redundant self-update.

When the server has already stopped the critter and retains no finished player plan, `Process_StopMove()` compares the reported hex and offset with the authoritative pair. A mismatch still sends `CritterPos`. Matching coordinates need only `CritterDir` if facing differs, and no response if facing matches. This keeps a delayed acknowledgement from stopping a subsequent move.

`Process_StopMove()` also fires `OnPlayerDirCritter` during stop reconciliation, before it can stop the active `MovingContext`. Scripts may hard-disconnect the connection, detach or switch the player's controlled critter, or move the critter to another map; the native continuation revalidates those possible outcomes before applying the final stop to avoid completing a stale client command.

`ReconcileCritterStopPosition()` sends authoritative `CritterDir` on `OnPlayerDirCritter` `StopChain`, even without a position echo, for active/finished player plans and `Process_MoveFinished()`.

After stalled uplink or a [held-direction lease](client.md#held-direction-movement), `Critter::GetFinishedPlayerMoving()` accepts late stops for the controlling player's naturally completed plan (`StartCritterMoving()` initiator, `Critter::MarkMovingStartedByPlayer()`), with no later start/stop. It restores the reported point and notifies observers. Script-started, stopped or superseded plans return server position. Permission is consumed first; explicit stops/map transfers clear it even while stationary. `ServerCritterMovePositionReconciliation` checks these bounds.

`Process_Move()` first brings a moving critter's current plan up to the moment the order was given (`ProcessCritterMovingBySteps`), since its steps advance only once per `ServerMovement.UpdatePeriodMs`, and then joins the new plan where the critter already stands when that is among the plan's first `Movement.PlanJoinMaxSteps` steps, instead of bridging back to its start. It joins only where the critter was when the order was given. If the critter came there later, the player had already turned off that way: the critter is led back to the start of the plan first and then makes up the whole age of the order from there. An order whose message arrived later than its link's usual transit by at least `Network.LinkDelayLateMs` is that old (`ServerConnection::RegisterSenderTime`, `TakeOrderAge`). The critter then follows the old way only up to that moment, and the new plan starts with the order's age on its clock (`MovingContext::FastForward`). The critter owes those steps. The movement job walks them hex by hex, so no blocking check, trigger or visibility update on the way is skipped, and after a stall the server stands where the player is. An obstacle on the old way ends only that way: the order is still carried out from where the critter came to stand. What the game itself does to the critter on the way, such as a stop, a teleport or a movement of its own, voids the order, and the player gets a refusal. A held direction's plan carries the player's number for it and a lease: `MovingContext::SetLeaseTime` holds the server's copy at the lease with its clock stopped, `Process_MoveLease()` moves the lease on (shifted by the projected path distance the server's copy starts ahead of or behind the player's, then converted to time at its current speed) and passes it to the other players, and `Critter::GetPlayerPlanMoving()` accepts a renewal only for the plan the player started under that number and still walks. A held direction ends with the session that held it: when the player's connection drops, `ProcessPlayer()` stops a leased plan where the critter stands, because neither its renewals nor its release can arrive any more and a plan waiting at its lease would otherwise wait there for good — and the player, logging back in, would receive it still under way. See [ClientRuntime.md](client.md#held-direction-movement).

When the plan starts further on than the critter stands, the player has already walked the way between. `CatchUpCritterToPlanStart()` walks it at once, hex by hex with the blocking checks, triggers and visibility updates of a stop reconciliation, and the plan then runs as the client sent it. Walked as a part of the plan, that way would cost the server its time once more and keep the critter behind until the run ends. When the [allowance](#what-a-player-may-claim) is spent or the way is blocked, the rest is bridged in front of the plan as before; `0` always bridges. `ServerMovement.BridgeReportHexes` sets from how many missing hexes, caught up and bridged together, the divergence is logged.

The player already sees its critter at the start of the plan. A bridge of up to four hexes is therefore not told. A longer one is: the player gets the corrected route, while a held direction is refused, because it leads round nothing and starts anew from where the critter is. If an order fails after the critter has been led part of the way to the start of the plan, its old plan stops there and the other players are told.

### What a player may claim

A player's client walks ahead of the server, so its messages name places the server does not hold the critter at yet. The server judges every such place by one rule (`TakeReportedPlace()`, `CatchUpCritterToPlanStart()`):

1. The critter's own movement is the record of where it was: its current plan, or its player's last plan that ran to its end (`Critter::GetMovingOrFinished()`). The record gives the place at the moment the message was sent.
2. The claim is the walking time between that place and the reported one, along the route and aside from it. The start of a plan may lie in a hex that the drawn line of the route cuts without stepping into it: that hex counts as the nearest place beside the line (`MovingContext::EvaluateHexPlaceBeside()`). A way round something that has come up on the route since is another way and costs its own whole walking time.
3. `Critter::TakeMoveCatchUp()` takes the claim from one allowance per critter. `ServerMovement.BridgeCatchUpMaxMs` is its size, and it comes back at a quarter of real time.

A reported hex and its offset are brought to one place first (`PathFinding::NormalizeStandingPlace()`), and the offset is kept inside its hex. So the critter is led to the very place that the claim was charged for.

While the allowance lasts, a new plan starts where the client says, a stop ends there and an arrival counts. Once it is spent, a new plan gets the missing way put in front of it, a stop is answered with the server's position, and an arrival report is passed over (`over_allowance` in the trace). An honest client's differences are small on a steady link and after ordinary stalls, and time gives them back. A link whose delay swings by several hundred milliseconds every second or two without ever falling silent can still spend the allowance of an honest player who turns all the time: its messages are not late by the rule below, so each of them claims the difference. A modified client gains the allowance once and then at most a quarter of its critter's speed.

The age of an order counts from `Network.LinkDelayLateMs` up to `Movement.LateCatchUpMaxMs`, and only as far as the connection was silent (see [Networking](../authority-and-networking/)). It never exceeds the time since the critter's current or last finished plan began or last changed its speed (`MovingContext::GetRecordedTime()`). For a critter that has no such plan, it never reaches back beyond the last thing the game did to it, such as a stop or a placement (`Critter::GetStandingSince()`). The new plan is then moved ahead by no more than the time since the critter came to its start, so no order takes effect before the critter came to where it is. `ServerWalksWhatThePlayerCouldHaveWalked` covers these bounds.

What a stalled link held back is read in a few portions, and every one after the first takes back steps that the critter has made since. One silence of the connection therefore accounts for four such orders at most (`ServerConnection::TakeBurstPart()`). Any further one counts as given when the critter came to where it is, and the difference falls on the allowance.

### An arrival the client predicted is reconciled before the request behind it

`Process_MoveFinished()` reconciles `SendCritterMoveFinished` before the next ordered action: server prediction starts one uplink later. The end hex identifies the plan; catch-up is bounded by `min(round trip / 2, ServerMovement.FinishCatchUpMaxMs) + ServerMovement.UpdatePeriodMs` and paid for by the [allowance](#what-a-player-may-claim). Excess/stale reports fail. Controlled-critter completion skips `OnPlayerMoveCritter`; indirect-target completion rechecks it at zero speed so project movement policy can reject an unauthorized driver. Controller, attachment, map and movement ID are revalidated after callbacks and reconciliation.

Walking does not turn a player's critter on the server: how it faces is for its player to say. Every report about the current plan sets the facing, even one that comes too early or goes beyond the allowance. The server often reaches the end of a plan first. Such a report has nothing left to reconcile, but it still sets the facing if the critter stands where that plan ended. `OnPlayerDirCritter` may correct or refuse the turn.

### A teleport ends the plan it interrupts

`MapManager::Transfer` stops active movement and lands the critter with zero hex offset. On receiving `CritterTeleport`, the client also stops its old plan and clears the offset before placing the critter; otherwise interpolation could walk it back onto the interrupted route.

### A refused move request ends the route it interrupts

When `Critter.MoveToHex` replaces an active route, a successful new path produces one `CritterMove` without an intermediate stop. If the new request is refused (including zero speed, an already reached goal, or a pathfinding failure), the old route still ends through `StopCritterMoving`: observers receive `CritterPos` and `OnCritterStopMoving` fires. Merely stopping the server-side context left clients animating the previous route. `ServerCritterMovePositionReconciliation` checks both outcomes.

For one server move, pass `excludedHexes` between `speed` and `gagCallback` in the overload with `maxPathLength`. The search treats those hexes as blocked even when a gag could be opened there. The same check applies when straightening segments and checking the footprint of a large critter. A critter may leave a listed starting hex. With a positive `cut`, it can stop on a reachable hex near a listed goal. Repeated entries have no additional effect. An empty list gives the ordinary search. No map flags change and the next request has its own list.

Server scripts can call `Player.RefreshCritterMoving(cr)` to resend the authoritative movement snapshot for a critter on the player's current map. Moving critters are sent as `CritterMove`; stationary critters are sent as `CritterPos`, which lets the client stop prediction and apply the server hex, hex offset, and direction without inventing a project-specific correction packet. A direction the player holds is sent to that player as `CritterPos` too, although the critter walks on. The state answers the orders processed so far, so a newer order of the player stays in force. To keep the critter from moving, refuse the orders in `OnPlayerMoveCritter`.

The Engine has no critter life state: every critter uses the same `MovingContext` processing. Game scripts own gameplay states such as knockout or death together with the movement permissions they imply, and must stop or reject movement when such a state should forbid it. Attached critters still stop their active `MovingContext` because attachment is a transport/ownership relationship rather than a gameplay state.

Server-side movement helpers include:

- `StartCritterMoving()` overloads for an existing `MovingContext` or raw path data;
- `StopCritterMoving()`, which sends no stop and fires no stop event when a reaction to the stop has already started another movement;
- `ChangeCritterMovingSpeed()`, which keeps the steps a critter still owes: they are walked at the new speed;
- `CritterMovingJob()` as the self-rescheduling worker-pool body for active movement;
- `ProcessCritterMovingBySteps()`.

An explicit `StopCritterMoving()` cancels the queued work and stops at the last authoritative hex and offset. A stop can occur inside a step callback. Advancing overdue steps from the stop itself could re-enter that callback or trigger another tile after the game has already interrupted the route. To run an action on arrival, check the completed movement and the destination before starting the action.

A movement step commits the critter's hex and its map-field membership together: `Map::MoveCritterOnField()` relocates the field entry and then stores the new hex. `Hex` is an engine property, and engine properties accept post-setters only, so every script reaction to the step already observes the field and the hex moved together. A post-setter can neither destroy nor relocate the critter, because the write comes from native code, but it may stop the movement or start another one; a re-entrant event may do all of this. The step then ends there, and so does the movement when an authority callback rejects the committed step. Riders of a vehicle or mount that stays on the committed hex are still placed there. The caller revalidates the critter and plan after each callback, so no callback turns a step into a field inconsistency.

Server revisions follow one convention. A revision is a `uint64_t` named `*Revision`, never `0`, and produced only by `ServerEngine::NextRevision()`, one engine-wide sequence, so a value never repeats across entities, sessions or kinds. The player's movement control revision, a critter's attachment revision and a critter's movement revision (`Critter.GetMovingRevision`, which changes when a plan starts or stops) use it. A snapshot proves that state is unchanged by equality only; code never derives a successor such as `revision + 1`. `Critter.GetLastMovingRevision` returns the revision the most recently stopped plan had, which is how a stop handler recognizes the plan that just ended. The client's request number `plan_seq` is a client-owned counter, not a revision.

`Source/Tests/Test_ServerEngine.cpp` includes overdue movement tests that verify route completion, condition-independent movement processing, and blocked-hex stopping behavior. Coordinate/pathfinding mechanics remain documented in [Maps, Movement, and Geometry](../maps-and-movement.md).

## Client update backend

During server construction, `ServerEngine` can create and load `UpdaterBackend` from client resources (`Source/Server/Server.cpp`, `Source/Server/UpdaterBackend.*`). This backend is responsible for describing and serving client resource/runtime update files to connecting clients.

`UpdaterBackend` responsibilities:

- scan client resources and binaries through `LoadFromClientResources(const GlobalSettings&, string_view)`;
- build an update descriptor grouped by update targets;
- serve requested file portions through `ProcessUpdateFile(ptr<Player>, int32_t)`;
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
- `Source/Tests/Test_ServerMapOperations.cpp` — loading of the static content of a map and its sharing between maps, triggers and footprints, path search, and distances to an item on a map.
- `Source/Tests/Test_EntitySync.cpp` — entity locks, sync contexts and the lock of `Game` on their own, without a server.
- `Source/Tests/Test_ServerEntityLifetime.cpp` — entity locks on a running server (moves, waits, shutdown), attachments, the cells of the map grid, and handlers that change what an operation works with.
- `Source/Tests/Test_ServerReentrantDestruction.cpp` — handlers and other threads that destroy or move an entity in the middle of an engine operation, and everything that `WorldChangeBan` refuses.
- `Source/Tests/Test_ServerEntityLoading.cpp` — loading and unloading of critters with their items and custom entities, and what stays in the database when a load fails.
- `Source/Tests/Test_ServerMoveReconciliation.cpp` — movement authority, the position of a stopped critter, visibility, and map triggers.
- `Source/Tests/Test_AngelScriptServerMapOperations.cpp` — script map item/critter/hex/path/location/proto/property-filter operations and reentrant event dispatch.
- `Source/Tests/Test_AngelScriptServerAdvancedOps.cpp` — location creation, entity-manager bulk operations, advanced critter/item operations, utility/database/string/array/dict/math/time/proto script operations.
- `Source/Tests/Test_AngelScriptServerScriptMethods.cpp` — server script method surface for critter inventory/state, game queries, item operations, entity lifecycle, database/text/player ids.
- `Source/Tests/Test_ClientServerIntegration.cpp` — native transport, malformed payload, connection and ownership behavior.
- `Source/Tests/Test_AngelScriptClientServerIntegration.cpp` — script-driven client/server handshake, login and shared map sessions.
- `Source/Tests/Test_DataBase.cpp` — persistence backend behavior used by server entity storage.

Exact test target names are generated by the embedding project's CMake/BuildTools configuration; do not hard-code one project's target names in engine docs.

## Change checklist

When changing server runtime behavior, verify:

- The changed entity type has a clear owner: `EntityManager`, `MapManager`, `CritterManager`, `ItemManager`, `Player`, or `ServerEngine`.
- Persistent state changes go through documented property/entity serialization boundaries from [Persistence](../persistence/).
- Client-originated data is validated before mutating authoritative state.
- New or changed network messages are cross-linked in [Networking](../authority-and-networking/) and [Client Runtime](client.md).
- Movement changes preserve [Maps, Movement, and Geometry](../maps-and-movement.md) invariants and server blocked-hex behavior.
- Script-facing events and methods are covered by server tests and the owning scripting documentation.
- Updater changes preserve the boundary between `UpdaterBackend` hosting here and client host/runtime behavior in [Client Updater](client-updater.md).
- Process-host changes preserve the operational lifecycle and evidence boundary in [Release Operations](../../how-to/release/operations.md).
