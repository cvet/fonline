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
- `Source/Server/MapScene.h`
- `Source/Server/MapScene.cpp`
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

Startup runs on `_starter`, so mandatory job failures surface asynchronously: the exception handler reports the fault, sets `IsStartingError()` and clears the remaining startup jobs; `IsStarted()` stays false. Host apps wait for quit or startup error and request a non-success quit on failure. Resources already initialized at the failure point still exist. `Shutdown()` therefore accepts partial startup, joins the starter and gates worker drain and database/time flushing on actual pool presence. The pool is created in `InitGameLogicJob()` after loading globals and reserving the entity-id boundary, before initialization callbacks. `ServerEngineShutdownIsSafeAfterStartupFailure` covers failure before that phase.

The graphical server (`Source/Applications/ServerApp.cpp`) keeps its log buffer
alive through fatal error reporting. Removing logging callbacks can flush pending
repeat summaries into that buffer. A failure while flushing is reported before the
original startup or frame error terminates the process.

`InitGameLogicJob()` calls `EntityManager::InitEntityIdBoundary()` as soon as the globals document is loaded, before `OnInit` and before either world generation or persisted-world restoration. A generated world draws the next id above `max(stored LastEntityId, Server.EntityStartId)`; an explicit snapshot restore retains its exact stored boundary. Keep `Server.EntityStartId` above every map-authored id, because static and runtime items share the client item index and an id collision would replace authored scenery.

[Release Operations](../../how-to/release/operations.md) turns these startup/error/shutdown states, log markers, and optional health-file output into a deployment readiness and rollback procedure. It does not make process existence or an open listener equivalent to readiness.

The public `Lock()` / `Unlock()` pair is used by tests, tooling, and controlled operations that need a consistent view of server state. `Source/Tests/Test_ServerEngine.cpp` repeatedly waits for server startup, locks the server, performs entity/script checks, and unlocks on scope exit.

The frame path stays lock-free: `GameTimer` publishes its pause flag and accumulated offset as atomics, and the mutex only keeps `Pause()` and `Resume()` exclusive with each other. `WorkerPool` counts anonymous scheduled jobs incrementally rather than scanning its queue, because diagnostics run periodically while the health file is enabled.

`RunInQuiescence()` captures authoritative state from outside execution/synchronization contexts. It serializes control, closes admission, drains `WorkerPool` through `SyncPoint()`, freezes `GameTimer` frame/synchronized time and worker scheduling, covers all registered server entities and not-logged-in players, then calls back with synchronized time and four-word `random_generator` state. Existing buffers remain transport state; paused player jobs cannot apply input. Newly accepted connections are disconnected until admission reopens.

Callback return or exception unwinds scheduling time, game time, world context, worker/main sync point and admission in order. Shutdown waits behind quiescence; callback-initiated shutdown refuses before locking. Delayed jobs retain remaining delay, including submissions during the scheduling freeze; `Wake()` makes its keyed job due on resume. Paused `GameTimer::FrameAdvance()` is inert and excludes paused wall time from later frame/synchronized-time projection.

`PauseSimulation()` / `ResumeSimulation()` provide native manual pause from outside execution/synchronization contexts. Named `HoldSimulation(reason)` / `ReleaseSimulationHold(reason)` additionally permit the same server's drained off-main external `Lock()`; startup permits only the starter thread. Duplicate acquisition/missing release return false; empty reasons and manual resume with named owners refuse. Quiescence callbacks, main-worker `Lock()` and ordinary job/script contexts refuse before mutex acquisition. Busy external control throws before mutation: unlock, then retry/reconcile. Successful external control owns its mutex for the entire operation and releases it on return or exception; a failed try-lock leaves the named holds unchanged. One gameplay worker does not drain the frame-clock driver. No automatic game policy, script binding or pause UI is installed.

Unrepresentable time-event deadlines are rejected. A failed dispatcher reschedule or post-fire deadline removes the affected event rather than leaving a record without an execution job; an unsuccessful start can still consume a timer id. Worker jobs with an unrepresentable returned delay finish with an error and release their key.

The first pause drains gameplay, stops game time and holds `TimeEvent`, `CritterMovement` and `MapScene` jobs. Frame-driven backends stop pumping. `BaseEngine::FrameAdvance(false)` publishes frozen time and zero delta (ordinary calls process backends by default). Monotonic login, inactivity and ping deadlines advance. Player, connection and anonymous service jobs remain responsive and may mutate state. Use `RunInQuiescence()` for whole-world capture. It preserves an existing pause even on callback failure. Held-type scheduling freezes keyed delays, including submitted, woken and rearmed jobs. Releasing a full scheduling freeze retains typed holds. `WaitIdle()` excludes held queued jobs from runnable work.

Startup rebases the frame clock, installs the exact stored synchronized time and acquires its own simulation hold before native/module initialization, `OnInit`, world restoration and `OnStart`. Completion releases only that startup ownership; a project can reapply a durable named hold on the starter thread without an intervening clock advance. `IsSimulationPaused()` reports the current pause. `GetSessionState()` reports `Starting`, `Running`, `Paused`, `Stopping`, `Stopped` or `Failed`; startup failure remains failed through teardown. Health output includes the same state.

`ServerEngine::CreateSnapshot()` reaches quiescence, checks eligibility and returns no state/payload when blocked. Eligible captures flush exact entity id/time and return the database bytes plus `ServerSnapshotState` **format 4**: compatibility/metadata versions, synchronized time, entity and issued timer-id boundaries, four RNG words, named time events and active movement. Timer records carry their stable id, owner type/id, function name and exact callback alternative, remaining delay, repeat interval and `any` payload. Restore re-hashes names and resolves the concrete owner signature in the new script system. Reserving the issued-id boundary before initialization prevents reuse of completed timer ids. A restore re-creates the captured timers before the init events that could re-arm them: a global timer before `Game.OnInit`, an entity's timer after its world is loaded and before its own init event. An init handler that re-arms behind a `CountTimeEvent` guard therefore finds the captured timer and does not add a second one (`ServerEngineSnapshotRestoresEntityTimersBeforeInitEvents`). An event executing or suspended in `await`/`Yield` blocks capture through finalization, even after its script has completed: its context changes and next deadline have not yet been committed.

Movement records carry critter/map identities, map size, speed, path/control steps, offsets, elapsed/whole time and the movement lease. Restore rebases progress onto the new monotonic clock, preserves the lease and queues the movement driver without replaying `OnCritterStartMoving`. Capture blocks timers/movements whose owners cannot be reached by ordinary persistent-world restoration: transient entities, detached roots, player critters excluded from the map restore list (and their descendants), and attached movement are unsupported. Durable database records alone do not imply automatic runtime restoration. An absent owner, changed map/type or unresolved timer function fails startup rather than silently dropping captured work. Invalid ids, duplicate records, negative sub-millisecond remaining delays, malformed paths and non-finite timing fail manifest validation before database restore.

Runtime-only AngelScript contexts, delayed closures, delegate-bound time events and unfinished engine-observed Managed tasks or queued continuations block capture. Native embedders register pure `RegisterSnapshotEligibilityCheck()` callbacks for their own runtime-only state. Each issue needs a nonempty identifier of at most 128 bytes without NUL and a positive count; equal identifiers merge with overflow checking. Such callbacks run under quiescence and must not re-enter server control. Detached project background work and arbitrary managed object graphs are not automatically classified or serialized.

The Engine returns plain state and bytes; it does not provide `ReadServerSnapshotState()` or a container parser. Static `ServerEngine::ValidateServerSnapshotState(state)` applies the restore's structural manifest checks without a world, so an embedder can reject a malformed stored state with `ServerSnapshotException` before stopping its live session. The embedder owns strict manifest parsing, storage, integrity, atomic publication, slots, UI authority and reconnect identity. Construct a fresh `ServerEngine` with the paired `ServerSnapshotRestore`; it validates format/compatibility/metadata and RNG synchronously, restores the payload before loading the world and compares exact stored time/id before game hooks. Format 1 and donor formats 2/3 require an explicit project conversion or recapture with matching resources; there is no fallback reader. A failed restore must be discarded rather than reused as a running session.

`ServerEngineSimulationPauseOwners`, `WorkerPoolTypedHolds`, `TimeEventRestartFromRecordedName` and `ServerEngineSnapshotRestoresTimerAndLeasedMovementExecution` cover ownership, held deadlines, concrete timer signatures and actual resumed execution. `Lock()` / `Unlock()` retain their diagnostic semantics and do not freeze clocks.

Script-exported map critter queries (`Map.GetCritters(...)`, "who sees" variants, and property-filtered lookups) rely on the map access validation performed by the script dispatch layer: callers must already hold map coverage, and concurrent map membership mutation under that cover is a bug to surface rather than mask by taking extra critter refs.

**Enumerating independent roots so the caller can cover them.** Three things a native call graph touches are *not* reachable through the map/location ancestry the caller already holds, so the script cannot derive them from the entities it covers — the engine has to let it read them first:

- **Map spectators.** `MapManager::DestroyMapInternal()` ejects each spectator with `ValidateEntityAccess(player)` + `Player::ResetViewMap()`, and a spectator `Player` is a separate root, not a map descendant. `Map.GetSpectatorPlayers()` returns the map's current spectators (the `_spectatorLock`-guarded owning snapshot also used by the broadcast fan-out) so a caller preparing a map/location destroy can cover them and re-read the list to prove the membership did not change while it was acquiring that cover.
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

**Covered-by-design exceptions (intentionally NOT sync-free).** Sends that read the **recipient's own** state stay validated, because that state needs the recipient's cover by construction — they are single-recipient sends issued under that cover, not broadcast distribution: `Send_LoginSuccess` (serializes the recipient itself), `Send_ViewMap` (reads the recipient's own `_viewMap`), `Send_AddCritter` (reads the recipient's controlled-critter visibility mode; sent from the visibility grant / map-load / transfer, which hold the recipient's cover — convertible only by threading the grant-computed vis-mode through its call sites). Every other `Player::Send_*` is **recipient-lock-free** (`this`-marker `FO_VALIDATE_ENTITY(NONE)` — the recipient is never validated): every one that is handed an entity validates that **subject** via `FO_VALIDATE_ENTITY_ACCESS_VALUE`, including the ones that read only the subject's id (`Send_RemoveCritter`/`Send_CritterVisibilityMode`/`Send_RemoveItemFromMap`/`Send_ChosenRemoveItem`/`Send_Teleport`) alongside the ones that serialize it (`Send_Property`/`Send_AddObservedCritter`/`Send_Moving`/`Send_MovingSpeed`/`Send_MovingLease`/`Send_Dir`/`Send_MoveItem`/`Send_Attachments`/`Send_LoadMap`/`Send_AddItemOnMap`/`Send_ChosenAddItem`/`Send_AddCustomEntity` and the `SendItem`/`SendInnerEntities`/`SendCritterMoving` helpers). Only the sends handed **no entity** are pure `FO_VALIDATE_ENTITY(NONE)` with no value check: `Send_RemoveCustomEntity` (a bare `ident_t`), `Send_InfoMessage`, `Send_PlaceToGameComplete`, `Send_TimeSync`, `Send_RemoteCall` (a call name and an already serialized payload), and `Send_SomeItems` (a span — each item is validated in `SendItem`). `Map::SendProperty` for map items, `Map::AddItem` and `Map::RemoveItem` require cover for each critter because they dispatch re-entrant `OnItemOnMap*` events. Their spectator sends are lock-free. The critter destructor's teardown-invariant diagnostics likewise read only raw members (no validating accessor) so a refcount-driven `~Critter` on a worker thread outside the critter's cover cannot fault.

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

`WorkerPool::GetDiagnostics()` also reports the backlog: `OverdueJobs` counts due jobs that still wait for a worker, without the held ones, and `LongestOverdue` is how late the oldest of them is. `Performance details` and the health file show both as `Worker pool overdue jobs` and `Worker pool longest overdue`. A backlog that does not shrink means that `Server.WorkerThreads` is too small for the load or that workers wait on entity locks; compare it with the process CPU load to tell the two apart.

A player job takes the lock of its player before it reads the input. When that wait lasts 200 ms or longer, the server logs `Player job lock wait` with the peer, the player and `wait_ms`. An `RPC runtime warning` with `cause=input-queue` next to this line means that the input waited for a lock, and more worker threads will not help. The same warning without it, while the health file shows overdue jobs, means that no worker was free.

`FrameTimeJob` updates the engine `FrameTime` cache on a dedicated high-frequency `Server.FrameTimePeriodNs` cadence. Server movement uses this cached frame time for `MovingContext` start times, speed changes, step advancement, and outgoing movement snapshots instead of calling `nanotime::now()` in those hot paths.

Every frame writes frame-time properties while holding the `Game` entity lock exclusively, then pumps script continuations. A microsecond-scale period therefore adds contention for every reader of `Game` properties without improving movement; tune this cadence as a lock and worker-load setting, not only a clock precision setting.

Managed `Sync` acquisition/restoration helpers publish an externally returned `false` to `Sync.OnFailure` (`Action<Sync.FailureInfo>`). No subscriber means no snapshot, entity-context read, or stack capture. With subscribers, each receives the same immutable operation, caller file/member/line, terminal reason/helper location, entity IDs and lifecycle snapshots, proto IDs, and managed stack. Subscriptions are synchronous and unsampled; an observer must not acquire cover, mutate gameplay state, or use `async void`. Its exception is reported and counted without suppressing other observers or changing the helper's `false`. Successful calls, recovered internal retries, probes, and best-effort cleanup are silent; native acquisition exceptions still propagate. This event proves a particular call refused cover, not that a gameplay transaction failed or rolled back. Validate with `dotnet run --project Source/Scripting/Managed/SyncTests/FOnline.Sync.Tests.csproj` and the embedding project's subscriber route.

`Sync.OnRetry` records reason and caller/retry sites, including nested helpers. External loops use `Sync.ReportRetry(reason)`. No subscriber means no allocation; frequency distinguishes handoffs from later-frame waits.

CPU percentages come from `platform::get_cpu_usage_snapshot()`: `ServerEngine` samples it about once per second and diffs consecutive snapshots. System load is the busy fraction of the whole machine (and per core); process load is this process's share normalized to one machine's worth of capacity, while `Performance details` also shows the un-normalized "process core load" (which can exceed 100% on multiple cores, like `top`).

The stat fields are updated on `_mainWorker` (inside `SyncPointJob`) and read only on `_mainWorker` itself (`GetHealthInfo()`) and by the visible server app's `DrawGui`, which reads them behind `Lock()` (serialized against the main worker by the sync point). Because nothing reads them from another thread, the fields are plain (no atomics needed).

### Server frame intervals

At shutdown, after the main worker has stopped, the server logs one `Server frame intervals` line. The series measures elapsed time between successive starts of `FrameTimeJob` on the monotonic clock. It includes processing time and scheduling delays. It is independent of the simulation delta cap. Only a running simulation is sampled. A paused frame or an external lock request serviced at a sync point breaks the series. Startup and shutdown do not contribute intervals.

`count` is the number of measured intervals. `max_ns` is exact. The inclusive bounds `p95_low_ns` and `p95_high_ns` enclose the 95th percentile in nanoseconds, using the nearest rank rounded up. The p99 pair uses the same rule. A fixed 112 KiB histogram stores exact values through 511 ns and uses 256 bins for each subsequent doubling. The upper bound never exceeds the observed maximum. Zero intervals yield all zeros and provide no timing evidence.

## Agent host

With `Agent.Enabled`, a server built with the agent host creates it in the `ServerEngine` constructor and starts it in `InitDoneJob()`. Its queued calls run in the keyed `AgentDispatchJob()` of `WorkerPool`, which keeps working while the simulation is paused. Native code reaches the host through `ServerEngine::GetAgentHost()`, scripts through `Game.Agent*`. See [Embed the agent host](../../how-to/project/agent-host.md).

## Per-map scene capture

Native hosts can register one `ServerEngine::StartMapSceneCapture(interval, consume, options)` on the starter thread after the worker pool exists, while startup still holds simulation work. Supply a positive `timespan` and a callable `bool(MapSceneFrame&&)`. The optional `MapSceneOptions` defaults to periodic sampling. The first full pass of the keyed `MapScene` job is due when simulation work is released. Pausing the simulation holds this job and its remaining delay.

When `IncludeBoundaries` is enabled, registration alone does not start periodic capture. While initial map content is still being generated, `TrySample` returns `true` without acquiring cover, requesting a retry or counting a miss. New and restored instances enter periodic sampling immediately after the initial `Create` boundary, before `OnMapInit`. Regenerating a live map or rotating the recording does not reset this state. Periodic-only observers still start at registration.

Each full pass takes fresh references to all registered maps, including those without players. `MapSceneRecorder::TrySample` tries to cover one map at a time with `SyncContext::TrySyncEntity`. If it cannot acquire cover, it returns `false` and the job moves on to the next map. This does not trigger `OnFailure`. A `true` result means the job need not retry. The recorder skips maps being destroyed or already destroyed. A direct call to `CaptureMapScene(map, options)` requires existing cover of the live map.

Each cycle allows up to twelve attempts per map, including the initial attempt during the full pass. The job retries only the original instances that were still busy on the preceding pass. The regular retry delay is 1/7 of the sampling interval. Near the end of the cycle the job uses a shorter delay of 1/35 of the same interval. Both delays are rounded down to whole nanoseconds and have a minimum of 10 ms.

The schedule places regular retries while two regular delays still fit, then shorter retries while two short delays fit. Intervals below 20 ms allow just the initial attempt. When the full pass ends at least 20 ms before the first regular slot, the job first checks the busy maps after 10 ms. This single early retry leaves the regular slots in place. For intervals specified in whole milliseconds, the limit rises to 9, 10, 11 and 12 attempts at 140, 210, 280 and 350 ms respectively.

Each full pass starts a cycle on the worker pool's monotonic clock for `MapScene`. A global scheduling freeze or a hold on that job type stops the clock. Overlapping pauses count only once. Time spent scanning maps and waiting for dispatch reduces the next delay independently of frame updates and the simulation delta cap. A stalled worker skips expired retry slots and retains one last attempt for outstanding maps. A pass that begins within 10 ms of the end is already final. The next full pass waits for the remaining interval, with a minimum of 10 ms or the sampling interval itself if shorter. No backlog of missed cycles is replayed.

At shutdown, `Map scene passes` reports full passes and retries, the longest individual scan and the largest start lag of each kind. Lag measures active time beyond the delay requested at the previous pass end, including job cleanup and rescheduling. The initial scan has no prior deadline. A late start does not imply failed map cover.

With at least two full passes, `Map scene longest cycle` describes the longest monotonic interval between full pass starts. It includes the previous full scan and its retries, all requested delays, the total retry lag and the lag before the next full pass. The active clock excludes scheduling holds. The two clocks are read separately, so a small difference alone does not establish a pause. The final incomplete cycle has no observed end and is excluded.

Enable `MapSceneOptions.TracePassTimings` to retain the last 256 completed cycles. At shutdown, `Map scene cycle trace` reports the number retained and the number overwritten. The following `Map scene cycle` rows run from oldest to newest. In each row, `full_dispatch_ns` measures how late the pool dequeued the next full pass relative to its scheduled time. `retry_dispatch_ns` sums that delay over retries. The pool uses the deadline of the job it dequeues, even when it gives priority to input over an older queued job. These measurements overlap the start lag. Do not add them to the cycle duration. Match monotonic timestamps only within the same process.

Set `MapSceneOptions.SlowCycleThreshold` to a positive duration to keep a separate sample of up to 64 completed cycles whose wall time strictly exceeds the threshold. Zero disables this sample. Negative durations fail recorder construction. The sampling job alone ranks cycles by decreasing wall time, keeping earlier cycles first on ties. The recorder allocates storage before scheduling, even when the rolling trace is off. This option does not enable script exit tracking or change the schedule.

After the pool stops, `Map scene slow summary` reports `threshold_ns`, the total above threshold (`total`), the number retained (`stored`) and the remainder (`omitted`). Each `Map scene slow interval` row uses the timing fields above. Match frames from the same server process against `[start_ns, start_ns + wall_ns)`. A cycle covers all maps. A gap between observations of one map may overlap several cycles. Dispatch lag measures time past the deadline and does not identify a blocking worker or the cause of a missed sample.

At shutdown, `Map scene instances` reports the number of active map instances in the last full pass and the highest number in any full pass. Each map eligible for sampling counts once, including empty and busy maps. A retry never changes these counts.

With tracing enabled, the server also reports `Map scene script exits` at shutdown. The recorder checks successful script returns with exclusive ownership of the map, no held singletons and empty outer contexts. `requests` counts distinct pending periodic requests observed at those returns. `missed` counts the subset that subsequently exhausted their retries. `busy` counts attempts that could not inspect the recorder without waiting. Those attempts may concern the same request or an unrelated map. This diagnostic never captures a frame or completes a request.

When `IncludeBoundaries` is enabled, a failed nonfinal attempt leaves a request for that map. After a successful job body, a pool worker still holding the map's own exclusive lock in its primary context can deliver the pending sample before releasing cover. Holding a child alone does not qualify. This path does not acquire entity locks or run on a paused or shutting down simulation. Workers can copy different maps concurrently. The recorder serializes calls to the frame consumer.

Only the first delivery for that cycle counts. The recorder checks the same request again after copying, under the delivery lock. A final miss or a map boundary closes the old request. A late copy cannot satisfy a new cycle. The next scheduled retry acknowledges a completed request without adding a sample, deferral or miss. The shutdown counter `Map scene samples completed by map owners` counts only accepted frames from completing jobs.

On normal shutdown the server logs the recorder's cumulative counters as `Map scene sampling: deferred={} missed={}`. Each unresolved failure to acquire map cover while another retry is possible increments `deferred`. A successful retry leaves that count unchanged. An unresolved failure on the last attempt increments `missed` once for that map and cycle. With a 350 ms interval, a map that stays busy for all twelve attempts adds eleven to `deferred` and one to `missed`.

An optional `MapSceneOptions::OnMissedSample(ident_t map_id, nanotime stamp)` receives one notification if the final attempt fails to acquire cover, the request remains unfulfilled and the recorder is still active. The worker reads the monotonic clock before waiting for delivery. The callback receives the published map ID and timestamp by value without map cover. A concurrent `Destroy` handoff can arrive first. The notification describes contention, gives no guarantee that the map is still live and produces no frame. Intermediate failures, successful retries and maps found destroyed under cover produce no notification.

The recorder serializes notifications with boundary handoffs and skips pending notifications once stopped. The counters still reflect failed attempts. Only enqueue the detached values. Do not reenter the recorder, acquire entity cover, perform I/O or wait for other work. An exception in this callback stops the recorder and triggers the same failure handling as an exception during frame delivery.

Use each frame's monotonic `nanotime` timestamp for playback. Pass duration, scheduling and contention can produce uneven spacing and gaps. A transfer between captures can put the same critter in two frames or in neither. Short-lived changes between captures can go unseen.

`MapSceneFrame` records the instance and prototype of the map, the location ID, critter positions and presentation fields, dynamic items on the map, runtime static additions and the IDs of removed baked items. Reconstruct the base layer from the matching baked resources. The frame holds no live entities or player names. It includes hidden objects. Keep raw frames on the server and apply audience rules before sharing any projection.

The recorder validates the property owner once for each uninterrupted read of a critter’s or map item’s fixed presentation fields under map cover. The recorder reads the stored `ModelName` and `PicMap` values directly into `MapSceneCritter::ModelNameHash` and `MapSceneItem::PicMapHash`. Both fields hold `hstring::hash_t` values, so copying the scene requires no string lookup for either field. Keep callbacks outside the group. In particular, item visibility uses the captured flags, and the pose selector still runs for blocked dynamic items.

- `IncludePublicEquipment` records the slot and prototype of equipped items for which `Item::CanSendItem(true)` succeeds. The inventory slot, hidden sprites, item contents and items rejected by `AllowViewItem` stay out.
- `SelectItemPose` can select the first or last animation frame for a dynamic map item. An unset callback or `MapSceneItemPose::Default` leaves the pose unspecified. The callback runs under map cover, including for blocked items. It must be read-only and nonblocking. Pose data grants no visibility and is never collected for static items.
- Supply both `AllowViewCritter` and `AllowViewItem` to capture a visibility projection. These read-only predicates run under map cover. When `HasView` is false there is no projection to share. When true, exclude every `Blocked` subject, including on maps without players. Hidden sprites, hidden items, offline characters and subjects rejected by either predicate are blocked.
- Set `MapSceneOptions::IsNonPlayerActor` only for entities that use the player lifecycle but can never be player characters. This optional read-only predicate runs under map cover only when `ControlledByPlayer` is true and `HasPlayer()` is false. Require positive evidence of the entity's role. A missing connection alone never qualifies. A true result clears `ControlledByPlayer` in the frame and skips the offline check for that entity. The live entity stays unchanged. Hidden sprites and `AllowViewCritter` still restrict visibility. The actor has no `Eyes` entry or `MoveDir`.
- To capture seats, supply `MapSceneOptions::SelectMountSeat` and both visibility predicates. The selector reads the carrier and rider under map cover. Return an optional `uint8_t` seat number without waiting, changing the world or retaining either entity. A missing value rejects the group. Without the selector, the recorder skips seat resolution.
- Each entry in `MapSceneFrame::Seating` has a `Carrier` ID and a list of `Riders` sorted by `Seat`. Each rider has an `Actor` ID. The carrier must have `ControlledByPlayer` cleared in the frame. All members must be live, unblocked and on this map, with reciprocal links, one carrier per rider and no nested attachments. Seats must be unique on the carrier and include zero. The project decides which prototypes and roles qualify.
- With seat resolution enabled, `AttachmentInTransit` marks participants during a tracked transfer even while their links are temporarily absent. The recorder marks unresolved participants `Blocked` and lists their IDs in `UnresolvedSeating` before it builds `Eyes`. A resolved seat grants no visibility. Check the entire group against the intended viewer's projection and omit it if any member is missing.
- Separately, a running recorder can report changes through `MapSceneOptions::OnAttachmentChange`. After an attach or detach commits, including a silent detach, the callback receives a `MapSceneAttachmentChange` if at least one endpoint is on a map. It carries a monotonic `Time`, the rider ID `First` and map ID `FirstMap`, and the carrier ID `Second` and map ID `SecondMap`. A zero map ID means that endpoint is off the map. The notification omits the seat and does not distinguish attachment from detachment. Break interpolation across it and take the next placement from a complete frame.
- The callback runs under existing endpoint cover, independently of frame delivery. Calls may overlap or arrive out of timestamp order. Only enqueue detached values. Do not acquire cover, wait, perform I/O or reenter the recorder. An empty optional means the mutation did not commit. Mark the capture invalid. An exception in the callback stops the recorder.
- When reconstructing a projected map, exclude the union of `BlockedStaticItems` and `RemovedStaticItems` from its client base layer. The former can include items already removed from this instance. The recorder caches the blocked IDs per map prototype, so `AllowViewItem` for baked items must depend only on immutable data. Runtime static additions are filtered individually on each capture.
- Each eligible online character has an `Eyes` entry containing its own ID, other allowed critters with cached `Full` visibility and allowed items in its visibility cache. This excludes spectator views. Restrict participant playback to the IDs in that character's entry at each sample. Apply the same restrictions to actions, audio and overlays. The host still determines who may watch.
- For a frame with items, the recorder reads each eligible viewer's visible item set once under map cover. It copies only allowed IDs in frame order. The set stays with the viewer. Later visibility changes affect subsequent samples only.
- `MapSceneCritter::Dir` is the facing direction. For a moving player, optional `MoveDir` is the direction of travel before any adjustment for walking backwards. The recorder evaluates the stored progress without advancing the movement clock. It omits the angle if movement has not advanced, is held by a lease, has finished, or reports a different hex or pixel offset from the captured pose.
- `CritterVisuals` selects plain critter properties from this server's registrar. Choose stored presentation values readable with `GetPlainDataValueAsInt`. Each critter's `Visuals` contains those integers in the requested order. The host owns the selection and its meaning.
- `SelectCritterAppearance` runs under map cover after the equipment filter. It receives the critter and the partial snapshot and returns a `MapSceneAppearance` with owned `Layers` and a `Style` identifier. Select only public appearance data. Do not retain entities, wait, modify the world or call back into game logic. Without a selector both fields stay empty.
- By default a pool worker releases map cover before handing off each `Sample`. With `IncludeBoundaries`, every handoff runs under existing map cover. Concurrent maps can be copied independently. The recorder serializes the handoffs and timestamps frames at that point. The consumer may only enqueue detached values. Acquiring entity cover, performing I/O or waiting for pool work there can stall gameplay or deadlock shutdown.
- If capturing or delivering a frame throws, the recorder reports the exception and stops. The optional `OnFailure` callback can mark the output incomplete. It may run under map cover, so keep it nonblocking. Returning `false` from the consumer requests a normal stop and does not trigger `OnFailure`.

The first 24 integers in each actor's selection fit inside its record. Larger selections grow dynamically without changing property order. Native consumers should use the container's iterators or a read-only span, and rebuild against the current frame layout.

For a recorder with boundaries, `MapSceneFrame::CaptureToHandoff` measures elapsed time from the start of copying a covered map until the frame is stamped for delivery. It includes time waiting to serialize the handoff. It excludes acquiring the map, the consumer callback and downstream processing. Direct captures and samples without boundaries leave this duration at zero.

Set `SampleBeforeScriptRelease` only with boundaries enabled and a synchronous consumer that never reenters the world or waits for world locks. This allows an explicit script `Sync.Release()` to hand off a pending periodic sample while the caller still owns the map. A held singleton or a nonempty outer context disables this path. The recorder checks the request number again after copying. If either attempt to lock delivery fails, the regular retry path keeps the request. This adds work to the releasing script. The default is off.

For extra observations, enable `IncludeBoundaries` and set `MapSceneOptions::SupplementAfter` to at least one sampling interval. Zero disables both operations below. The caller must already hold the live map's own exclusive lock in the current or an enclosing sync context on this thread. Holding a child alone is insufficient. Neither operation acquires map cover or looks up the map in the world registry. The map needs an initial recorded frame and, for a projection, a cached immutable static visibility layer. Use read-only, nonblocking view predicates. Never request an extra observation from a recorder callback.

`ServerEngine::TryCopyStaleMapScene(map_id)` returns an optional detached `Sample` once the last copy is at least `SupplementAfter` old. Committing the copy restarts this interval even if the host discards the frame. The server checks for pause and shutdown again before returning the frame.

When the host knows that the occupants have changed, for example after placing an arriving group, it can call `ServerEngine::TrySubmitMapPopulationChange(map_id, submit)`. The recorder trusts the host and skips only the age check, so a group can be shown immediately after `Create` or another arrival. It offers one detached `Sample` synchronously to `bool submit(MapSceneFrame&&)` on the calling thread under map cover and the delivery lock. The server checks for pause and shutdown before calling `submit`. The callback may only enqueue the frame. Do not wait, perform I/O or reenter the world or recorder.

Return `true` from `submit` to accept the frame and restart the age interval at the frame's monotonic handoff timestamp. Returning `false` declines only this frame and leaves the recorder active. The method returns `true` only on acceptance. It returns `false` on refusal or if it cannot make the offer. A refusal or an exception leaves the last copy timestamp unchanged. Exceptions propagate to the caller.

While the sampler has yet to acknowledge a periodic frame accepted from a map owner, a stale copy remains unavailable. A host-confirmed population change can supply an extra frame only if a critter has entered or left the map since the accepted frame. Each accepted extra frame advances this comparison to the new population revision. A refusal or an exception permits another attempt. A map boundary closes this opportunity.

Both operations can fail if either delivery check finds the lock busy or if map ownership, identity or the pending request changes during copying. Neither operation calls the regular consumer, changes the periodic schedule or satisfies a pending request. A periodic sample can still be missed after an accepted extra frame. Copying traverses the covered scene and may allocate. The host handles exceptions, delivery order, lifetime and rejection after a segment boundary.

With `IncludeBoundaries`, `Create` captures the map after restoring static removals and before `OnMapInit`, including on a restored server. Regeneration produces another `Create` after generating replacement content. `Destroy` captures a map immediately before teardown of its contents. These synchronous calls follow the lifecycle even when periodic sampling is paused. Shutdown clears scheduled jobs and waits for active jobs before `OnFinish`. After that event, `Final` captures each remaining live map under whole-world cover before entity teardown.

In the regular frame consumer, return `true` to continue or `false` to stop all deliveries, including subsequent boundaries. No completion callback is issued. Move the frame into owned storage before returning if it will be used later. The host manages downstream queues.

In the downstream worker, resolve `ModelNameHash` and `PicMapHash` with `Hashes.resolve_hash` on the server that captured the frame. A zero hash resolves to an empty `hstring`. Prototype and appearance style identifiers already use `hstring` values from the same pool. Drain any queues that rely on the pool before destroying it. Copy the strings into owned storage if they must outlive the pool.

This sampling path leaves gameplay running. Use `ServerEngine::CreateSnapshot()` for a restorable world. Scene frames and the capture registration are outside `ServerSnapshotState`. Register the consumer during initialization of each restored server.

## Server events

`ServerEngine` declares script-facing events for lifecycle, players, critters, maps, locations, items, movement, and static-item triggers. Important event groups include:

- lifecycle: `OnInit`, `OnGenerateWorld`, `OnStart`, `OnFinish`;
- player flow: `OnPlayerLogin`, `OnPlayerLogout`, `OnPlayerCritterSwitched`;
- player-controlled motion: `OnPlayerMovementAuthority`, `OnPlayerMoveCritter`, `OnPlayerDirCritter`;
- critter motion/lifecycle: `OnCritterMoved`, `OnCritterStartMoving`, `OnCritterStopMoving`, `OnCritterTransfer`, `OnCritterPreLoad`, `OnCritterInit`, `OnCritterFinish`, `OnCritterLoad`, `OnCritterUnload`, `OnCritterSendInitialInfo`;
- map/location lifecycle: `OnLocationInit`, `OnLocationFinish`, `OnMapInit`, `OnMapFinish`;
- map presence: `OnMapCritterIn`, `OnMapCritterOut`, `OnOffMapCritterIn`, `OnOffMapCritterOut`;
- item lifecycle: `OnItemInit`, `OnItemFinish`, `OnCritterItemMoved`;
- static item trigger: `OnStaticItemWalk`.

`Player` also declares its own `OnLogout` and `OnCritterSwitched` for handlers of one player.

These are engine extension points. The scripts that implement actual game rules belong to the embedding project.

All three login entrypoints (`LoginPlayerToNewRecord`, `LoginPlayerToExistentRecord`, and `LoginPlayerToTempSession`) preserve a client-visible failure boundary specifically for `OnPlayerLogin`: if the event chain stops (including because a subscriber throws), the server queues `EngineInfoMessage::NetLoginScriptFail` on the connection that owns the active attempt before requesting its graceful disconnect. Other exceptions still unwind through the entrypoint's rollback guard and retain the existing hard `DisconnectReason::LoginFailed` path. The embedding client is responsible for turning an unexpected connection failure during an unfinished login attempt into a general localized error; exception text and stack details are never sent to the client.

A player record stores the player's name as `_Name` beside its persistent properties. `LoginPlayerToNewRecord` writes it, `LoginPlayerToExistentRecord` restores it before registering the player, and `Player::SetName` (script `Player.SetName`) updates it whenever the player has a record, so a renamed player keeps the new name at the next login. A temporary-session player has no record; its name lives only in memory.

`OnCritterPreLoad` is the persistence-migration boundary. `EntityManager::LoadCritter()` fires it once after the critter properties, inventory, and inner entities have been restored, while the critter is registered but still detached from any map. The event precedes map or off-map group entry, `OnCritterInit(cr, false)`, visibility processing, and `OnCritterLoad`. New critters do not receive it. Player-bound loads mark the critter `ControlledByPlayer` before the event, so handlers observe the real controllable state. Map transfers are locked for the callback, so handlers can normalize persisted state and inventory without relocating the critter. The critter has no off-map group yet, and during world startup the rest of the world may be only partially restored, so handlers must confine themselves to the critter's own persisted state and inventory — resolving, loading, or relocating other persisted entities is not supported at this boundary. A handler may explicitly destroy the restored critter as a clean migration drop: successful destruction returns null without setting the load-error flag, allowing an owning map to remove the stale id and continue startup; dropping a player-bound critter makes the direct-load wrapper throw, and pruning outside references to the dropped id (rosters, follower links) stays with the embedding project. A handler that may reject the load returns `EventResult`: its `StopChain` or exception stops the event chain, and `EntityManager::LoadCritter()` converts that stopped chain into a load error, so the database load fails instead of exposing partly migrated state; the persisted record itself is kept. A Managed handler without a result cannot reject the load: its fault is reported and the load continues.

`MapManager::Transfer()` emits `OnCritterTransfer` only after the critter transfer, attached-critter transfers, and final visibility refresh finish. Nested event paths may destroy the transferred critter or previous-map argument before that final notification attempt; `ValidateEntityAccess()` accepts that state and event dispatch suppresses script callbacks whose entity arguments are already destroyed. While the transfer lock is held, the critter's target map/global ownership remains an asserted invariant rather than a recoverable branch.

For a transfer between maps, exit events run while the source still owns the critter. After the events, the transfer validates the destination map before searching it for a safe hex, or resolves the destination off-map group: the group of the named group critter, or a new group. If that preparation throws, the source still owns the critter. Earlier movement changes, detachment of attached critters and callback effects can remain.

`Map::FindStartHex()` checks the center first and searches only within the requested radius. `Critter.TransferToMap()` normally searches up to two hexes away, first avoiding triggers and then allowing them. A precise transfer skips the search. `CritterManager::CreateCritterOnMap()` also looks for a movable hex within two steps if the requested hex is blocked. Both paths keep the requested position when the search finds no alternative.

`Critter.LeaveOffMapGroup()` splits an off-map critter into its own group. Cover all members first with `Sync.WidenCritterWithOffMapGroup`. A mapped critter or a locked transfer raises a script exception. A lone member retains its group and revision without an event. Otherwise `OnOffMapCritterOut` sees the original group, both groups get fresh revisions and each side loses visibility of the other. There is no map load or `OnOffMapCritterIn`. The caller owns any project-specific trip registration and movement state. The native `MapManager::RegroupOffMap` uses an empty target ID for this split. A missing nonzero target still leaves the group intact.

When the critter is already off the map, `Critter.TransferToOffMapGroup(groupCr)` regroups it without a transfer. `OnOffMapCritterOut` sees the original group; the target group is resolved only after that event. If the callbacks destroyed the group critter, moved it onto a map or already merged the two groups, the critter keeps its group. Otherwise it leaves its group and joins the group critter's group, and both groups take new revisions. Cover both groups with `Sync.WidenForTransferToOffMapGroup`. After the exit handler the server checks cover for both current member lists before sending any changes. There is no map reload or `OnOffMapCritterIn`. The departing client receives `RemoveCritter` for each former peer before `AddCritter` for each new peer. The former peers lose the departing critter and the new peers gain it. Like a transfer, it rejects a critter whose map transfers are locked. `CritterTransferKeepsSourceWhenDestinationPreparationFails` and `CritterRegroupKeepsGroupWhenExitChangesLeader` cover both paths, and `OffMapGroupRevisionsChangeWithMembershipAndNeverRepeat` covers the revision contract.

Script event handlers may re-enter item movement while an item is already in its committed add state. Native helpers that report a completed move therefore validate the final ownership after firing the event: `AddItemToCritter()` throws if the committed item no longer belongs to the target critter, `CreateItemOnHex()` / script `Map.AddItem()` throw if the created item no longer belongs to the target map hex, and `MoveItem(..., Map*)` returns it only if it still belongs to the target map. `MoveItem()` transfers a whole item. The project owns stack splitting. `ChangeItemSlot()` still attempts the second `OnCritterItemMoved` after a swap, even if the displaced item's handler moves or destroys the original item. Map-item add, visibility and property broadcasts stop if an `OnItemOnMap*` handler moves or destroys the item.

During placement, only a new entry in an observer’s visibility set sends `AddItemOnMap` and fires `OnItemOnMapAppeared`. An earlier callback may already have refreshed that observer. Removal clears the entry, so placing the same item again still announces it. When a map item property changes, each remaining observer must still be alive, on this map and able to see the item.

`Map::RemoveItem()` detaches the item, clears it from every observer's visible set and queues the client removals before the first `OnItemOnMapDisappeared` callback. The callback can destroy the detached item or place it again with `Game.MoveItem()`. Either action stops the remaining callbacks for the old placement. A critter that leaves the map before its turn is skipped.

Walk trigger processing is scoped to the critter's current trigger context. If `OnStaticItemWalk` or an item's `OnCritterWalk` moves, transfers, destroys, or otherwise detaches the critter from that context, `VerifyTrigger()` stops processing the remaining triggers from the old map/hex. Before each static trigger script, `OnStaticItemWalk` and `OnCritterWalk` notification, `VerifyTrigger()` checks that the map still contains the original item. To receive an entry, an item must also still lie under the critter and remain a trigger; an exit is reported wherever the item is now. Removing a trigger in an earlier callback suppresses its remaining notifications even within the same entry or exit phase. A replacement with the same id cannot receive them. A critter crosses triggers with its whole footprint (the hexes that block movement; just its own hex when `Multihex` is 0). A step enters a trigger when any hex of the new footprint lies on it and no hex of the old footprint did, and exits it when no hex of the new footprint remains on it, so sliding along a trigger that spans several hexes fires nothing. Identical triggers that touch each other by a hex of their footprints (same prototype and the same properties apart from the placement properties `Hex`, `Dir` and `MultihexMesh`) count as one trigger, so a step between them fires neither an exit nor an entry; triggers that differ in any other property stay separate. A trigger that covers several footprint hexes fires once per phase. This is the default `GroupBoundary` value of the item property `TriggerPolicy`; `ItemBoundary` fires for each item separately, and `EachStep` repeats the entry on every step inside the trigger (see [movement trigger policy](../../how-to/content/map-format.md#movement-trigger-policy)). A step costs about 2 microseconds with a footprint of 0, wherever the trigger band is and however large it is, and about 20 to 35 microseconds with a footprint of 2, because both footprints are scanned; stepping between touching identical triggers costs about 25 microseconds, and about 120 microseconds when each is a block of 200 hexes, because their properties are compared. `StaticTriggerWalkStepCost` (opt-in `[!benchmark]`, `TRIGGER_STEP_COST` lines) measures these cases.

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

`Source/Server/EntitySync.{h,cpp}` implements the cover model. Every `ServerEntity` owns an `EntityLock`; a thread proves read access by holding that lock or an appropriate ancestor/widen-chain cover. Parentage mutations require the entity's own lock directly.

Native callers can use `SyncContext::TrySyncEntity(entity)` for a single attempt to acquire normal entity cover. The context must be current and empty or the call throws `EntitySyncException`. If a required lock is busy or a change to the dependency chain invalidates the acquired cover, the call releases any partial cover and returns `false` with the context empty. It does not wait for another owner to release the entity. On success, check the entity's lifetime under cover before using it. In single-threaded logic a valid call succeeds without acquiring locks.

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
- entity document storage through `StoreEntityDoc()` and `LoadEntityDoc()` / `LoadEntityDocs()`.

Item trees are restored level by level. `LoadItems()` uses one `DataBase::GetMany()` for every container nesting level, registers that batch, and then loads its children as the next level. A critter inventory or map item tree therefore costs one database request per depth (or one query per 1000 ids of that depth on Mongo), not one sequential request per item. A missing record is logged, marks the load failed, and is pruned from its holder while sibling records from the same batch still restore.

Custom inner entities are batched per holder entry in the same way: `LoadInnerEntitiesEntry()` passes the id list to `LoadCustomEntities()`, and a missing record is pruned without discarding siblings.

Custom entities held directly by the global game object share its singleton `EntityLock`. Managed scripts take that lock through `using GameLock scope = GameLock.Acquire();`; raw `Game.Lock()` / `Game.Unlock()` are reserved for the wrapper. When an engine operation synchronizes one of those entities inside the scope, the current context reuses the singleton acquisition instead of tracking the same physical lock twice, and scope disposal releases it completely.

Fresh entity ids come from a range of `Server.EntityIdReserveBatch` ids whose upper bound is persisted as the Game `LastEntityId` property. Persisting a new range takes the Game singleton lock, and that lock ranks above the registry lock because code inside a `GameLock` scope looks entities up. `ReserveRegistrationId()` therefore reserves the id before a registration takes the registry, and no thread waits for the Game lock while it holds the registry; `FlushExactEntityId()` takes the Game lock first as well. The bound is stored before any id of its range is handed out. `ServerEntityIdReserveWaitsForGameLockOutsideRegistry` pins the order.

The Game lock also ranks above a player's connection lock, because writing a public Game property or calling a client from inside a `GameLock` scope sends to players while the Game lock is held. `Player::Send_LoginSuccess()` and `Player::Send_InitData()` therefore encode the global values with `CaptureGlobalVars()` before they take the connection and write the finished bytes into the message; no thread waits for the Game lock while it holds a connection. `PlayerGlobalVarsAreCapturedBeforeTheConnectionIsTaken` pins this order.

A holder's restore index lists exactly the held entities that have their own records: `Map.ItemIds`, `Critter.ItemIds` and `Item.InnerItemIds` for items, `Map.CritterIds` for critters that are not player-controlled, `Location.MapIds` for maps, and the ID list of a persistent holder entry for custom entities. Temporary entities are never listed, also in a temporary holder; locations, critters in off-map groups and player-controlled critters have no restore index. Attaching a persistent entity lists it; promotion lists an entity when it gets its record and demotion unlinks it before deleting the record. A temporary entity keeps its live holder and remains in the running world. Promotion records children before the holder that lists them and demotion removes a holder's record before its children's, so an interrupted change leaves unreferenced records rather than references to missing ones. Every listing change is strict, and detaching a temporary entity leaves the index untouched. `MakePersistent()` requires the entity and the holder of its restore index to be covered before changing persistence or the index. Missing records on load remain errors.

Entity changes are persisted when relevant properties are saved by `ServerEngine::OnSaveEntityValue()` through `PropertiesSerializer`. The database facade and backends are documented in [Persistence](../persistence/).

A persisted entity whose proto resolves through a `Proto <Type> Remove <Name>` migration rule is **dropped** on load: `CheckMigrationRule()` represents a `Remove` rule as an engaged `optional` containing an empty hash, while `nullopt` continues to mean that no rule exists. `ParseEntityDoc()` detects that empty replacement and returns an empty document **without** flagging a load error, so each loader (`LoadCritter` / `LoadItem` / `LoadLocation` / `LoadMap`) returns null and its owner removes the id from its child list while the rest of the load continues. A custom inner entity with prototypes follows the same path: `RestoreCustomEntity()` skips an empty document without raising a load error, because every genuinely unreadable document has already been flagged by the document loader, so a retired entry in a holder list such as a critter's `Modifier` instances disappears while its siblings and the holder load normally. A genuine failure beside the dropped entry still fails the whole load and leaves the stored holder lists untouched. `OnCritterPreLoad` destruction is the script-controlled equivalent for a fully restored critter and also returns null without a load error after `DestroyCritter()` removes its persistent graph. A proto that is simply absent (covered by no migration rule) still surfaces as a fatal `proto not found` load error, so deliberate deletion and accidental content gaps stay distinct. A dropped critter requested directly through `ServerEngine::LoadCritter()` is not silently returned — the wrapper raises so a player login cannot continue without its character.

Persisted properties whose base type is a proto reference use the same distinction while their owning entity is restored. A rename stores the replacement proto id in memory. An empty replacement produced by a `Remove` rule clears the value only when the property is `Nullable`; a non-nullable property still rejects it because the embedding project must provide a valid replacement. An unknown proto with no migration rule remains an error. This conversion happens before script load events, so a script migration can repair related nullable fields after the entity is structurally loadable.

`ServerEngine::UnloadCritter()` removes the live critter and its inventory graph from the registry while retaining their persistent database documents. This applies equally to player characters and NPCs. An NPC that is persistent only because its map or location is would lose that persistence, and its record, when it leaves the map (`Map::RemoveCritter` demotes an implicitly persistent critter), so `UnloadCritter()` first makes its persistence explicit; the record survives and the critter loaded from it owns it on its own. Registration removal takes an explicit database-deletion choice, as item and custom-entity removal already do; being an NPC is not a reason to delete a record during unload. Changes that `OnCritterUnload` handlers make to persistent properties are saved; see [persistence during critter unload](../../how-to/scripting/lifecycle-and-concurrency.md#persistence-during-critter-unload). `CritterManager::DestroyCritter()` remains the NPC-only permanent-deletion path and deletes the critter and inventory documents.

If database restoration reports an error to `ServerEngine::LoadCritter()`, that branch releases partially loaded entities without deleting their surviving documents. The loader may prune a missing inventory id from the owner document; a later load can then recover the remaining graph. `ServerUnloadLoadKeepsPersistentNpcAndItemRecordsUntilDestroy` and `ServerFailedNpcLoadKeepsRecoverableRecords` in `Source/Tests/Test_ServerEntityLoading.cpp` cover these boundaries with actual NPCs, storage commits, unload/load operations and final destruction.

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

When the plan starts further on than the critter stands, the player has already walked the way between. `CatchUpCritterToPlanStart()` walks it at once, hex by hex with the blocking checks, triggers and visibility updates of a stop reconciliation, and the plan then runs as the client sent it. Walked as a part of the plan, that way would cost the server its time once more and keep the critter behind until the run ends. `Critter::TakeMoveCatchUp()` bounds the walking time gained this way by `Server.MoveBridgeCatchUpMaxMs` and gives it back at a quarter of real time, so a client that always claims to stand further on gains no lasting speed. When the allowance is spent or the way is blocked, the rest is bridged in front of the plan as before; `0` always bridges. `Server.MoveBridgeReportHexes` sets from how many missing hexes, caught up and bridged together, the divergence is logged.

### An arrival the client predicted is reconciled before the request behind it

`Process_MoveFinished()` reconciles `SendCritterMoveFinished` before the next ordered action: server prediction starts one uplink later. The end hex identifies the plan; catch-up is bounded by `min(round trip / 2, Server.MoveFinishCatchUpMaxMs) + Server.CritterMovingPeriodMs`. Excess/stale reports fail. Controlled-critter completion skips `OnPlayerMoveCritter`; indirect-target completion rechecks it at zero speed so project movement policy can reject an unauthorized driver. Controller, attachment, map and movement ID are revalidated after callbacks and reconciliation.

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
- `Source/Tests/Test_ServerMapOperations.cpp` — native loading of static map entities and independent scene frames across playerless maps, transfers and static layer changes.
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
