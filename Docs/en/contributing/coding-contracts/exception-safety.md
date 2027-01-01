---
layout: default
title: "Exception Safety & Engine-Invariant Stability"
locale: en
document_id: exception-safety
permalink: /Docs/en/contributing/coding-contracts/exception-safety.html
---

# Exception Safety & Engine-Invariant Stability

How the engine stays in a consistent state when an exception is thrown, and the rules to keep it that way. The concern this doc answers: an exception thrown *partway through* a multi-step state mutation (entity create/register/destroy/invalidate, cross-entity links, persistence) must never leave the running process in a half-mutated state whose only recovery is a restart.

## 1. Out-of-memory is not a recoverable error

Engine memory comes from paths that **terminate the process on exhaustion instead of throwing**:

- `safe_alloc::make_refcounted` / `make_raw` / `make_unique` / `make_shared` / `make_raw_arr` / `make_unique_arr` (`Source/Essentials/MemorySystem.h`): nothrow `new`, then drain a fixed backup pool and retry, then `memory::report_and_exit`. Every entity (`Item`/`Critter`/`Map`/`Location`/`CustomEntity`/…) is allocated this way.
- `safe_allocator<T>` (`MemorySystem.h`) backs **every engine container alias** - `vector`, `small_vector`, `unordered_map`/`unordered_set`, `map`/`set`, `list`, `deque`, `string`/`stringstream` (`Source/Essentials/Containers.h`). Its `allocate()` is nothrow + backup-pool retry + `memory::report_and_exit`. So `emplace`, `emplace_back`, `insert`, `resize`, `reserve`, rehash, complex-property storage growth, and string growth on engine containers **cannot throw `std::bad_alloc` - they terminate at the allocation site.**
- The private model-animation codec installs an engine-owned allocator from `ModelAnimationData.cpp` before any runtime or offline Ozz object is created. Its aligned byte blocks come from `safe_alloc::malloc_aligned_raw`, so Ozz uses the same rpmalloc, backup-pool retry, OOM reporting, and deterministic termination policy as engine containers. The vendored Ozz sources remain identical to the pinned upstream release; each linked host/runtime module installs its own adapter for its own statically linked Ozz state.
- `safe_alloc::malloc_raw` / `calloc_raw` / `realloc_raw` / `free_raw` and `malloc_aligned_raw` / `free_aligned_raw` (`MemorySystem.h`) apply the identical report → backup-pool retry → `memory::report_and_exit` sequence to untyped C-shaped allocation. This tier exists so third-party allocator hooks — which demand `realloc` or a raw byte block and therefore cannot be expressed as a C++ allocator — stay inside the contract instead of silently opting out of it. SDL, Effekseer, spine-cpp, libpng and curl are wired through it; the unpoliced rpmalloc primitives underneath are file-local to `MemorySystem.cpp` precisely so they cannot become a second entry point that returns null.
- `move_only_function` / `copyable_function` (`Source/Essentials/FunctionObjects.h`) keep a small nothrow-movable target inline and send larger targets through nothrow allocation followed by `fatal::report_and_exit` on exhaustion. The module precedes `MemorySystem`, so it cannot use `safe_alloc`, but storing an engine callable still terminates instead of surfacing `std::bad_alloc`.
- `ModelMeshBaker` installs `safe_allocator<uint8_t>` callbacks into its private meshoptimizer dependency once before parallel mesh jobs start. Vertex-cache/fetch passes therefore use the same rpmalloc and fail-fast backup-pool policy for all temporary optimization blocks; the dependency remains baker-only and is not linked into runtime model readers.

**Consequence — do not write rollbacks for allocation.** A code path whose only failure mode is an allocation cannot leave a half-mutated world: it either completes or the process dies deterministically at the failing allocation (which is the fail-fast outcome we want). Treat `std::bad_alloc` as "can't happen"; never add `scope_exit`/`scope_fail` undo logic justified solely by a possible container/string/refcount allocation between two mutations.

(The throwing global `operator new` still exists for a bare `new T` / a `std::allocator`; engine code should not rely on it for OOM behavior - prefer `safe_alloc`/engine containers so OOM terminates rather than propagates.)

The allocator rule does not make every container operation no-throw. Element construction, conversion, comparison, and move/swap can still throw. This matters especially when replacing `vector` with `small_vector`: inline moves relocate elements, and move/swap are conditionally `noexcept` based on the element type. Re-derive the enclosing function's guarantee and audit surviving pointers/iterators; [Essentials.md](../../reference/native/essentials.md#vector-containers-and-inline-storage) owns the adoption rules and exact-type boundaries.

**Where `std::bad_alloc` genuinely remains reachable.** "Can't happen" is a statement about the engine allocation vocabulary, not about every allocation in the process. Some standard types have no allocator parameter at all and therefore always allocate through the throwing global `operator new`: `std::future`/`std::promise`/`std::packaged_task` shared state, `std::thread`, `std::filesystem::path`, and the file streams. In engine code the sole retained `std::function` is the `StackTrace.h` script-provider hook above the engine callable module; the native script SDK also uses it, because script libraries compile that header with the standard library alone. Foreign ABIs may also own their containers — `nlohmann::json`, and the vendored libraries with no hook (LibreSSL, ogg/vorbis/theora). Separately, `BasicCore`, `StackTrace` and `BaseLogging` use `std::` containers by design, because they sit above `MemorySystem` in the `Essentials.h` include order and `memory::report_bad_alloc` calls into them — the OOM reporter must not depend on the allocator that just failed, which is why `logging::safe_write_stack_trace` wraps its resolution in `try`/`catch` with a raw-address fallback. None of this changes §1's rule for engine code; it means a `catch (const std::bad_alloc&)` is not automatically dead code at an interop boundary. The `allocator` audit of `BuildTools/native_source_audit.py` enforces the allocation vocabulary over the Engine `Source/` with the reviewed boundary rows of `BuildTools/audit_baselines/allocator.tsv`, and an embedding project runs it on its native directories with its own baseline ([Audit Native Source Rules in a Game Project](../../how-to/project/native-source-audits.md)).

**The terminate-on-failure guarantee is memory allocation only — it does *not* extend to other resource acquisition.** Only heap allocation through `safe_alloc` / the engine containers is "can't fail" (§1). OS-resource acquisition that can fail by exhaustion is a **genuinely recoverable throw** and must be handled, not assumed away. The canonical case is **thread creation**: constructing a `std::thread` can throw `std::system_error` when the OS is out of thread resources — that is *not* the allocation case, so `Threading.cpp`'s `spawn_pool_worker` is **not** `noexcept`, and `submit_impl` rolls back the just-queued task on that throw (otherwise the orphaned task would keep a dangling capture of an unwinding caller). So: only suppress a guard / avoid `ES: None` when the sole throw is a `safe_alloc` memory allocation; a possible thread-creation, file-open, socket, or other OS-resource failure still needs correct handling.

## 2. What can actually be thrown, and where it is caught

After §1, the exceptions that can propagate through a running server are:

- `VerificationException` from `FO_VERIFY_AND_THROW(cond, …)` / the script `verify(…)` macro.
- Engine exceptions: `EntitySyncException`, `DataBaseException`, `GenericException`, manager exceptions, etc.
- Exceptions raised by native lifecycle code around callback dispatch, including post-event re-validation `FO_VERIFY_AND_THROW` checks.
- `ScriptException` from `ScriptHelpers::CallInitScript` when an entity's `InitScript` cannot be resolved to a function with the expected signature. This is an engine-raised refusal, not a script-raised throw: it fails loudly rather than leaving the entity silently uninitialized. It reaches `CallInit` (and therefore entity creation and world load), while a *throwing* init script does not — `ScriptFunc::Call` is `noexcept`, reports the script's exception via `exceptions::report_and_continue`, and returns `false`.

The server runs all gameplay work as jobs on a `WorkerPool`. `WorkerPool::WorkerEntry` (`Source/Server/WorkerPool.cpp`) wraps each job body in `try { job() } catch (const std::exception&) { exceptions::report_and_continue (log only) } catch (...) { FO_UNKNOWN_EXCEPTION -> terminate }`. So a `std::exception` from a job **does not crash the server** — it is logged, the job's `SyncContext` is released (locks dropped), and the worker proceeds. A job with a key stands for a lasting activity, such as a player or a movement, so the pool runs it again after `WorkerPool::FAILED_RUN_DELAY`; a job without a key is over. The lasting jobs of the main worker do the same through `ServerEngine::WrapPeriodicJobWithSync`. Whatever half-state existed at the throw point stays live in the world. This is exactly why the rules below matter.

Scripted-event fan-out (`Game.OnX.Fire(...)`, `entity->OnX.Fire(...)`) is **noexcept**: `Entity::FireEvent` reports a callback's exception once and carries on; `ServerEngine::FireEvent` and `ServerEntity::FireEvent` delegate to it. Only a callback with an explicit result (it returns `EventResult`) decides the chain: returning `StopChain` or throwing ends it. A callback without one always returns `ContinueChain`, and `FireEvent` reports a `StopChain` from it as a contract violation. The Managed backend reports a handler's fault itself and returns `ContinueChain` for a handler without a result, so the remaining subscribers run and the event result does not change. A faulted handler's edits of mutable collection arguments are not written back, so the next subscriber and the firing code see the collections as that handler received them. The one exception is an event that AngelScript both fires and handles: the handler edits the caller's own collection, so the edits made before the fault stay. An exception that does reach `FireEvent` from such a callback, as AngelScript script exceptions do, is reported, the chain continues and the event ends as `StopChain`. `OnX.Fire` itself never propagates — but a handler's *side effects* (it may destroy or relocate entities) do persist, and the engine re-validates after firing.

A property write of native code breaks off for no callback either. The generated setters of engine properties report what a post-setter throws, among them the save and the send, and the writer goes on ([property writes](../../explanation/entity-and-property-model/index.md)). A send throws only when its message cannot be written. What fails after that does not reach the code that sends: `ServerConnection` reports a batch that it cannot build or a transport that fails, latches the connection as broken, and the job that owns the connection closes it.

The client has the same recovery shape at frame granularity, plus a rendering obligation. `ClientFrame` (`Source/Client/ClientMainLoop.cpp`) catches a `std::exception` from `ClientEngine::MainLoop`, reports it, and returns normally, because the frame function is `noexcept`. With `Render.RecreateClientOnError` it also shuts the client down, and the next frame creates a new one. Two exceptions take another route: `ResourcesOutdatedException` restarts the resource update, and `MetadataNotFoundException` ends the process. `Application::RunMainLoop` then ends the frame, which requires no render target to remain bound, and a failure there ends the process. `ClientEngine::MainLoop` therefore guards the draw block with a `scope_fail` that calls `SpriteManager::AbortScene`: partial draws are dropped and the scissor/render-target stacks are unwound. Any new frame-scoped render-target binding owes the same cleanup.

An exception that leaves a client message handler closes the connection before it reaches `ClientFrame`, because a handler may have stopped halfway through a message. Received property values are the exception: `Net_OnProperty` has already read the whole message and applies the value with `report_callback_errors`, so a throwing property callback is reported and the session continues. See [property callbacks](../../explanation/entity-and-property-model/index.md).

`AbortScene` is `noexcept` because it runs during unwind. Infallible state resets directly; backend release uses `safe_call` to report a lost render context without replacing the original exception. Normal backend operations remain fallible. `EndScene` stays an ordinary call: its checks must throw before releasing `scope_fail`, rather than from a later success callback.

### Nothing outside `std::exception` may be thrown

Every exception raised by Engine or embedding-project native code must derive from `std::exception`. Throwing an integer, bare struct, or third-party non-standard exception bypasses the normal reporting frontiers and is forbidden.

Accordingly, a general `catch (...)` beside `catch (const std::exception& ex)` is not a recoverable error path. It marks a broken invariant and must be:

```cpp
catch (...) {
    FO_UNKNOWN_EXCEPTION();
}
```

Do not log and continue, fabricate an `"Unknown exception"` domain error, or rethrow it as an ordinary failure. The only narrow disposition exemptions are no-throw teardown/unwind boundaries and the logging/reporting machinery itself, where nothing may escape or recursively re-enter the reporter. They do not permit code to throw a non-`std::exception` value in the first place.

## 3. The entity-lifecycle contract (create / destroy)

Entity lifecycle is deliberately **not** "transactional rollback". The contract, encoded by the tests in `Source/Tests/Test_AngelScriptEntityLifecycle.cpp` and `Source/Tests/Test_AngelScriptServerMapOperations.cpp`, is:

**Create (`CritterManager::CreateCritterOnMap`, `ItemManager::CreateItem`, `MapManager::CreateLocation`/`CreateMap`, `ServerEngine::CreateCritter`/`LoadCritter`):**
- The entity is allocated and registered first, then placed, then its init script and entry events run.
- A lifecycle event (or init script) may legitimately **destroy** the new entity, **relocate** it (e.g. an `OnMapCritterIn` handler attaches and transfers the critter to another map), or leave it where created.
- The create function **throws as a signal** that the requested operation did not complete nominally — it does **not** roll the entity back. The entity is left in whatever valid state the events produced:
  - event destroyed it → the entity is gone and the registry is back to baseline (`ItemInitEventMayDestroyItem`, `CritterInitEventMayDestroyCritter`, `LocationInitEventMayDestroyLocation`);
  - event relocated it → the entity **survives** at its new location (`MapAddCritterEventMayMoveCritterAwayThrows`, `MapAddCritterInitEventMayMoveCritterAwayThrows` assert the critter is alive on the destination map after the throw);
  - load event destroyed a loaded critter → `LoadCritter` throws and the critter is gone (`CritterLoadEventMayDestroyLoadedCritterThrows`).

  Because "relocated and surviving" is indistinguishable from "leaked" at the throw site, **a blanket create-time rollback is incorrect** — it would destroy entities the design intends to keep. Do not add one.

**Destroy (`DestroyCritter`/`DestroyItem`/`DestroyLocation`/`DestroyMap`/`DestroyCustomEntity`):**
- `MarkAsDestroying()` latches first; a redundant call early-returns.
- `IsDestroying()` / `IsDestroyed()` are cross-worker lifecycle latches backed by acquire/release atomics. This lets a deferred script context observe teardown without racing the player/entity job that publishes it; the entity lock still protects the mutable entity contents.
- The finish event fires, then the environment tear-off runs inside a `for (size_t prev_deps = std::numeric_limits<size_t>::max(); …) { try { … } catch (exceptions::report_and_continue); /* progress guard */ }` loop so a misbehaving teardown step is retried until the entity is fully detached (or the inline progress guard, §3.1, terminates on non-convergence), and a finish-event handler **cannot take over or block** the destruction (`ItemFinishEventCannotTakeOverItemDestruction`, and the critter/location variants).
- Snapshot iteration sets with `copy_hold_ref(...)` and re-check `IsDestroyed()` after each event before continuing to use a retained reference. The `entity-lifetime` audit rejects a use without that check ([entity lifetime and cover](entity-lifetime.md)).

## 3.1 Destruction-loop convergence (why a teardown can't spin forever)

Each destroy method runs a teardown loop `for (size_t prev_deps = std::numeric_limits<size_t>::max(); <holder still has children/links>;) { try { detach steps } catch { exceptions::report_and_continue } /* inline progress guard, §3.1 */ }`, converging by emptying the holder's child collections / links. Eight such loops exist: `ItemManager::DestroyItem`, `CritterManager::DestroyCritter` + `DestroyInventory`, `MapManager::DestroyMapContent` + `DestroyMapInternal` + the `DestroyLocation` inner-entity loop, and `EntityManager::DestroyInnerEntities` + the `DestroyCustomEntity` inner-entity loop.

Attachment teardown removes the link from both critters before publishing snapshots. `Critter::DetachFromCritter` notifies each endpoint only when it is not being destroyed; a caller that passes `publish = false` owes that notification on every exit path, as `MapManager::Transfer` does through a scope guard; `SendAndBroadcast_Attachments` is marked `FO_LTA_BEFORE_DESTRUCTION`, so the build rejects a caller that may hand it a dying critter. A surviving peer receives its detached state while the dying endpoint is removed through the normal entity-removal path. `CritterAttachmentTeardown` in `Test_ServerEntityLifetime.cpp` checks both destruction directions, ordinary detach, native exception reports and the surviving player's attachment packet.

Client finalization also clears the view's attachment IDs. They are cached identifiers, not owned critters, and a removed view cannot rely on receiving a final attachment snapshot. `CritterView::OnDestroySelf` releases this cache alongside inventory ownership; its destructor checks remain enabled. `ClientCritterFinalizationDropsAttachmentIds` pins cache release without destroying the surviving peer or reporting a native exception.

A loop can fail to converge for three reasons:

1. **Re-entrant re-add (the realistic cause).** The teardown fires Finish events and recursively destroys children (more events) and transfers critters (more events). A script handler reacting to a child's destruction can *add a new child to the holder being destroyed* — e.g. an `OnItemFinish` handler that puts a fresh item back on the same critter/map/container, or an inner-entity-destroy handler that creates a new inner entity. If it re-adds on every child-destroy, the collection refills as fast as it drains.
2. **Persistent-throw detach step.** A detach step throws on every iteration (caught, logged, retried), so the collection never shrinks — a genuine bug in that step.
3. **No-progress logic bug.** A detach step succeeds but does not reduce the loop condition.

### Exit mechanism

**Primary — block re-add during destruction (eliminates cause 1), echeloned across tiers (§5).** A re-entrant re-add originates from a **script** handler (Finish/destroy events run scripts), so the same "you may not add a child to a destroying entity" rule is enforced at two depths — caught as early as possible, and re-checked deeper as a backstop:

- **Top — `throw` (expected script misuse):** every `FO_SCRIPT_API` add-method (`Server_Map_AddItem` / `Server_Map_AddCritter`, `Server_Critter_AddItem` / `Server_Critter_AttachToCritter`, `Server_Item_AddItem`, `Server_Location_AddMap`) rejects an add to an `IsDestroying` entity with a `ScriptException`.
- **Below — `FO_VERIFY_AND_THROW` (invariant re-check):** the internal mutation methods (`Entity::AddInnerEntity`, `CritterManager::AddItemToCritter`, `Map::AddCritter` / `Map::SetItem`, `Item::SetItemToContainer`, `Critter::AttachToCritter`, `MapManager::CreateMap` for a location) re-check the same `IsDestroying` / `IsDestroyed` invariant in case a path slipped past the top guard.

With these, a destroying holder cannot gain new children, so the teardown loop is monotone. Note: only *adding children* is forbidden — **modifying** a destroying entity (writing its properties) stays allowed, because a Finish/destroy handler legitimately mutates the entity it is cleaning up (and the engine passes the destroying entity into its own handlers).

`Map.Regenerate()` runs `MapManager::DestroyMapContent` on a map that stays alive. Such a map still accepts additions, so handlers can refill it as fast as it drains. A pass without progress therefore throws `MapManagerException`: the map is valid, and the caller learns that it was not regenerated. When the map is being destroyed, `DestroyMapInternal` reports that exception, and its own guard terminates the process.

**Reads on a destroying map are allowed under the lock ("option B").** `Map::_hexField` is a `unique_ptr` member destroyed only by `~Map` (there is no pre-destructor reset anywhere in teardown), and the grid of the shared `StaticMap` outlives the instance; so throughout `IsDestroying` the grid *structure* is alive and only its *contents* drain — a hex-keyed read mid-drain returns empty cells, not freed memory. The real protection against the concurrency hazard (the sibling-parallel grid race) is the **lock**: a grid-*mutating* op holds the map exclusively and serializes against readers — not an `IsDestroying` gate, which does not address concurrency and would only return a degraded value or throw at a legitimate under-lock reader such as a deferred map-analysis job.

So map read methods need the lock of the map and a map that is not destroyed, and do **not** gate on `IsDestroying`: script `Server_Map_Get*` / `Server_Item_GetItems`, and engine `Map::Get*` / `Is*` / `Has*` / `Check*`. A consumer that does not want to act on a dying map checks `IsDestroying` / a failed `Sync::Lock` *itself* — that is the consumer's call, not a hard engine gate. The single unified rule: **grow a dying entity → forbidden; read → allowed under the lock; fully dead → never; drain → *is* the destruction (allowed).** `IsDestroyed` (`FO_STRONG_ASSERT`, corrupt) and `IsDestroying` (`FO_VERIFY_AND_THROW`, recoverable) stay distinct tiers in the code that still asks at run time (the add-guards above).

**The state a method needs is proved at build time, not checked at its start.** A server entity method neither declares nor checks that its entity is locked and not destroyed. The [`entity-lifetime` audit](entity-lifetime.md) derives this need from the data the method uses and carries it through the callers to the job, the network handler or the script export that has to meet it. One need does not follow from the data: a method that gives its entity something new says so with `FO_LTA_BEFORE_DESTRUCTION` on its declaration, and the audit wants every caller to know that the destruction has not begun. What only the run can tell is asked in plain code right before the use: `ValidateEntityAccess(entity)` throws `ScriptException` for an entity that is not covered or is destroyed, and `FO_VERIFY_AND_THROW(!entity->IsDestroying(), …)` refuses a dying one. **Neither belongs in a `noexcept` method, and for the second the compiler says so at `/W4`:** `FO_VERIFY_AND_THROW` expands to a **direct inline `throw`** (not a wrapped function call — see `Source/Essentials/ExceptionHandling.h`: `if (!(expr)) [[unlikely]] { throw VerificationException(...); }`), so MSVC **does** emit `C4297` ("function assumed not to throw an exception but does") for any reachable `FO_VERIFY_AND_THROW` / `verify(…)` / bare `throw` in a `noexcept` body (verified in RelWithDebInfo). The Engine builds at `/W4 /WX`, so C4297 fails the build. Review stays the primary guard, because the compiler sees neither a throw inside a called function, such as `ValidateEntityAccess`, nor a throw fully enclosed in the function's own `try`/`catch`, which does not escape.

**Strictness policy (owner directive 2026-06-29, amended by the option-B read rule above): a method that changes its entity refuses a dying one wherever it can — when in doubt, forbid and relax later.** For a **mutation** the refusal is the mark `FO_LTA_BEFORE_DESTRUCTION`. It costs nothing at run time, and the audit names every caller that cannot know whether the destruction has begun: add the question to that caller, or take the mark off when the caller is a legitimate teardown path. A **read/query** gets no mark: it does not grow the entity, the grid and the collections it touches are valid throughout the drain, and the lock makes it safe against other threads (option B). The hard part is the **exclusions** — *mutation* methods that a refusal would break because a legitimate teardown/destroy path reaches them. The audit finds them for a mark; for a check at run time the **gameplay-test sweep + engine unit tests are the authoritative net**. The exclusion classes:

1. **`noexcept` methods never throw the refusal** (`C4297` *does* fire and fails the build — see above). One that has to tolerate teardown hand-writes `FO_VERIFY_AND_RETURN_VALUE(!IsDestroying(), …)`; one whose callers can always know carries `FO_LTA_BEFORE_DESTRUCTION`, which costs nothing at run time.
2. **Accessors that the drain reaches.** Reading an owned collection (inventory, inner items/entities, visibility, `Location` maps) during `IsDestroying` is safe (valid until the destructor) and the destruction drain loops *call exactly those accessors* (`HasItems`, `HasInnerItems`, `GetInvItems`, `GetAllInnerItems`, … — the loop conditions in the convergence backstop below) to empty the entity; guarding `Item::HasInnerItems` with `IsDestroying` makes it report "nothing left" mid-drain and the loop abandons an un-drained entity. Also here: a property push fired *during* the drain (`Critter::Broadcast_Property`). Same at the **script frontier** — the `Server_Location_Get*` map readers must not reject `IsDestroying`, because `OnLocationFinish` reads the location's still-alive maps to detach guard data.
3. **Methods that the destroy/transfer cascade reaches.** `DestroyCritter` → `MapManager::Transfer`/`TransferOffMap` unhooks a **destroying** critter off the map, and the path's guards check `IsDestroyed` *only* — so an `IsDestroying` critter flows through and the cascade calls `StopMoving`, `GetOffMapGroup`, `MoveAttachedCritters`, `ChangeDir` on it. These must tolerate `IsDestroying`: the cascade *is* the destroy, so an `IsDestroying` guard there would abort teardown, not protect it. Detachment publishes only live endpoints, which is why `SendAndBroadcast_Attachments` can carry the mark.
4. **Checks after an event that may have destroyed the entity.** A few methods run on an *already-`IsDestroyed`* (but still ref-held) self after an event destroyed it: a `scope_exit{ cr->UnlockMapTransfers() }` that must rebalance the counter the destructor asserts is zero, and the post-event re-validation `Map::IsMapItemContextChanged`, whose first body statement is `if (IsDestroyed() || item->IsDestroyed()) return true`. They carry `FO_LTA_ACCEPTS_DESTROYED`, which tells the audit that the method itself asks. `Critter::CanSeeItemOnMap` starts with the same early-out for loops driven by events.

The **genuine positive ground** for a refusal is an expansion/add-to-holder method (`AddItem`, `AddCritter`, `AddMap`, `SetItemToContainer`, …), enforcing the "can't add a child to a dying holder" invariant (§3). Everything else that changes the entity is strict by default minus the four exclusion classes.

**Backstop — terminate on genuine non-convergence (causes 2 and 3).** Each teardown loop carries a local `size_t prev_deps` (seeded to `std::numeric_limits<size_t>::max()`) and, at the end of every pass, recomputes the entity's *current* remaining-dependency count (e.g. `cr->GetInvItems().size() + cr->GetInnerEntitiesCount() + …`) and asserts a **strict monotonic decrease**:

```cpp
for (size_t prev_deps = std::numeric_limits<size_t>::max(); cr->HasItems() || cr->HasInnerEntities() || …;) {
    try { /* tear off one layer */ } catch (const std::exception& ex) { exceptions::report_and_continue(ex); }

    const size_t remaining_deps = cr->GetInvItems().size() + cr->GetInnerEntitiesCount() + …;
    FO_STRONG_ASSERT(remaining_deps < prev_deps, "Critter destruction made no progress", cr->GetId(), remaining_deps, prev_deps);
    prev_deps = remaining_deps;
}
```

If a pass does not reduce the count (the loop stalled, or a re-add grew it), `FO_STRONG_ASSERT` terminates. The loop's boolean condition is exactly equivalent to `remaining_deps != 0`, so a real drain ends the loop *before* the next check — a slow-but-progressing teardown is never falsely killed; only a stall is. This is written inline at each destruction loop (no shared helper class) so the dependency count is defined right next to the loop it guards. The earlier `throw`-on-overflow escaped to the WorkerPool catch and left a half-destroyed, un-finalized "undead" entity in the registry until restart; terminating surfaces the underlying bug deterministically. (Every such progress-guarded loop is a destruction loop, where non-progress is always corruption. Clearing a live map, described above, is the only exception.)

The reaction is `FO_STRONG_ASSERT` (terminate), not stop-and-throw (`SetDestroying(false)` + throw): by the time the loop spins, the entity's `Finish` event has already fired, so a "recovered" entity would be alive-but-finalized — a worse corruption than a deterministic crash on the real bug.

Net guarantee: a destruction either completes, or the process terminates deterministically on a real bug — it never silently leaves an undead entity.

## 4. Post-mutation invariants → `FO_STRONG_ASSERT`

This is the **unexpected-and-unhandled** tier (§5). A verify placed **after** an irreversible mutation that checks an invariant which "can only be false if the world is already corrupt" is `FO_STRONG_ASSERT` (deterministic `exceptions::report_and_exit`), **not** a throwable verify: there is nothing left to handle, and a throwable verify would just be caught by the WorkerPool and keep running on corrupt state. (The same invariant may still be re-checked *earlier*, where it is recoverable, as a `throw` or `FO_VERIFY_AND_THROW` — that is the echeloned model in §5, not a contradiction.)

Such invariants must abort in **every** build. `FO_STRONG_ASSERT` (`Source/Essentials/ExceptionHandling.h`) is **unconditional** — it always evaluates its condition and calls `exceptions::report_and_exit` on failure, regardless of build profile — so it is the correct tool for load-bearing post-mutation invariants.

The condition of every `FO_VERIFY_*` and `FO_STRONG_ASSERT` variant is a predicate, never the operation being checked. Perform a write, flush, read, insertion, filesystem mutation, or out-parameter call first, bind its result to a named local, and check that local. For example, write `bool written = file.write(data) && file.flush(); FO_VERIFY_AND_THROW(written, "Resource footer was not committed");`, not the write and flush inside `FO_VERIFY_AND_THROW(...)`. The macros do evaluate their conditions in all builds; this rule keeps an action from being hidden inside what reads as an assertion.

Examples converted to `FO_STRONG_ASSERT` (all post-mutation, can't-happen-with-correct-code):
- `EntityManager` typed-registry duplicate checks and `Unregister*`/global lookup checks (forward registration implies the typed/global maps agree).
- `Critter` visibility-graph symmetry (`AddVisibleCritter` reverse insert, `RemoveVisibleCritter`/`ClearVisibleEnitites` reverse lookups: a forward link implies its reverse).
- `EntitySync` post-grant lock invariants (`EntityLock::Acquire`: a non-aborted waiter must wake `GRANTED` and own the lock).
- `AngelScriptContextManager::ResumeSpecificContext` pre-resume invariants (a suspended context must have its extended data / scheduler).

The legitimate **non**-invariant throws are left as `FO_VERIFY_AND_THROW`: e.g. `EntityManager::RegisterEntity`'s global-registry insert (a duplicate id from a corrupt persisted record is handled gracefully on the load path via `is_error`), and `EntityLock::Acquire`'s `EntityLockWaitAbortedException` (the legitimate shutdown-abort path).

## 5. Error tiers & choosing the disposition

Three tiers, classified by whether an error is *expected* and whether it is *handled*. **All three stay active in every build, including release** — we accept that our own bugs can surface only under real, loaded production conditions, beyond what development and testing catch, so we never compile out the lower tiers.

| Tier | When | Mechanism |
|------|------|-----------|
| **Expected error** | A condition we anticipate and design around — bad script arguments, malformed/untrusted input, a target legitimately full/absent/forbidden. *Not* an invariant violation. | **`throw`** a domain exception (`ScriptException`, `DataBaseException`, …). Caught upstream and turned into a normal failure result; no side effect when it fires before any mutation. |
| **Unexpected but handled** | An **invariant violation** — "can't happen if the code is correct" — that we nonetheless re-check and catch rather than trust blindly. **Assert semantics, not expectation.** | The **`FO_VERIFY_*` family** (`FO_VERIFY_AND_THROW`, `FO_VERIFY_AND_CONTINUE`, `FO_VERIFY_AND_RETURN`, `FO_VERIFY_AND_RETURN_VALUE`). All **report** the violation (log + stack trace) and are **never compiled out**; the variant only chooses the post-report control flow — see "Picking the variant" below. |
| **Unexpected and unhandled** | An invariant violation reached where it is **too late to recover** — continuing would run on already-corrupt state and no caller can sensibly handle it. | **`FO_STRONG_ASSERT`** — deterministic `exceptions::report_and_exit` (terminate). Also always-on. |

**Picking the `FO_VERIFY_*` variant.** The tier is the same for all of them — an invariant violation, always reported — only the *continuation after the report* differs, and it is dictated by the **control-flow context**, not preference. In every case you get the report; what matters is how execution proceeds:

- **`FO_VERIFY_AND_THROW`** — throws `VerificationException`. Use **only where an exception may legally propagate** and be caught by some upper layer (a normal exception-permitting flow: a WorkerPool job, a script-call boundary, a destroy loop's `try`). The current unit of work unwinds.
- **`FO_VERIFY_AND_CONTINUE`** — reports and **keeps executing** at the same point. Use in a **`noexcept` context** (a destructor, a `scope_exit`/`scope_fail` body, a `noexcept` callback, any function on a `noexcept` path — throwing there would `std::terminate`), or in a loop where you want to skip a bad element and keep iterating.
- **`FO_VERIFY_AND_RETURN`** — reports and **returns from a `void` function**. Use in a `noexcept`/no-throw `void` function that must bail out cleanly.
- **`FO_VERIFY_AND_RETURN_VALUE(expr, fallback, …)`** — reports and **returns a safe fallback**. Use in a `noexcept`/no-throw value-returning function (e.g. a getter that must yield *something* defined).

Rule of thumb: if you are (or might be) inside a `noexcept` region you **cannot** use `FO_VERIFY_AND_THROW` — pick `CONTINUE` / `RETURN` / `RETURN_VALUE` so the report is emitted *and* the caller is left in a defined state. (`FO_STRONG_ASSERT` is also valid from a `noexcept` region, when the right response is to terminate rather than continue.)

**Echeloned (defense-in-depth) detection.** The *same* underlying error may be caught by more than one tier, at different depths — and that is **intentional**: the path from a high-level entry point to the low-level mutation varies, so we catch it as early as possible *without* removing the deeper backstops. Catching an error earlier is always better than later, and there can never be "too much" error protection — so the tiers are **additive, not either/or**. Canonical example, "a script adds a child to an entity that is being destroyed":

1. **`throw` at the top** — the `FO_SCRIPT_API` add-method rejects with `ScriptException` (expected script misuse, caught early).
2. **`FO_VERIFY_AND_THROW` below** — the internal mutation method (`CritterManager::AddItemToCritter`, `Map::AddCritter`, `Entity::AddInnerEntity`, …) re-checks the same `IsDestroying` invariant, in case a call slipped past the top guard.
3. **`FO_STRONG_ASSERT` at the bottom** — if a re-add nonetheless stalled a teardown loop (a pass that removes no dependency), the loop's inline strict-monotonic-decrease check (§3.1) terminates (too late to undo).

Per-situation guidance:

- **Expected runtime failure** (bad args/input, target full, forbidden call) → **`throw`** the domain exception (e.g. `DbStorage.Insert`'s empty-document guard, the `NetOutBuffer` outgoing-message verifies, the `FO_SCRIPT_API` argument and `IsDestroying` checks). Never `FO_STRONG_ASSERT` — it has no side effect yet and crashing all players for a recoverable mistake (or one connection) is wrong.
- **Validate top-level (script / RPC / client-writable-property) arguments at the boundary, before the value can reach a deep `numeric_cast` or a low-level `FO_VERIFY_*`.** A `FO_SCRIPT_API` method's args and a `///@ RemoteCall` payload are *script/client-controlled* (a tampered client can send anything an `int`/`ipos`/`mpos` can hold). Range-check them in the export method and `throw ScriptException` (range, bounds, non-negative) so the failure surfaces at the right altitude with a clear message — rather than a deep `numeric_cast<unsigned/smaller>` throwing an opaque `OverflowException`, or a `std::string::resize`/container op throwing `length_error`, far from the call site. The deep cast/verify stays as the echeloned backstop. (Audited 2026-06-16: no script-reachable `FO_STRONG_ASSERT` exists — the engine never *terminates* on bad script input — but several args reached deep wrong-tier throws; those boundary guards were added. The property get/set boundary was confirmed fully guarded.)
- **Invariant re-check you can still reject** → **`FO_VERIFY_AND_THROW`** (the internal add-to-destroying guards; any "this should already hold" check *before* a mutation that a caller can abort).
- **Invariant reached too late to recover** → **`FO_STRONG_ASSERT`** (post-mutation registry/graph/lock corruption; non-convergent teardown).
- **Throw-as-signal (no rollback)** — the operation may legitimately not complete because an event/script changed the world; throw to inform the caller and leave the entity in the valid state the events produced (the lifecycle contract, §3).
- **Commit-or-rollback (`scope_fail`/`scope_exit`)** — only when a step that genuinely can fail at runtime would otherwise leave **two representations out of sync** with no design intent to keep the partial state, and there is no allocation-only excuse (§1). The rollback body must be `noexcept` (`safe_call`). Confirm with a failing test first.
- **Reorder (validate-first, mutate-last)** — do all fallible/validating work before the first irreversible mutation; insert into the authoritative store (with its duplicate guard) before populating any derived cache. (Example: `ProtoManager::AddProto`.)

Persistence note: DB writes (`DbStorage.Insert/Update/Delete`) are **enqueue-only** and never perform synchronous backend I/O; a backend failure is handled asynchronously (recovery op-log + reconnect + panic-shutdown with replay on restart). So a DB write cannot throw a backend error mid-mutation — no write-through rollback is needed. See `Source/Server/DataBase.cpp`.

## 6. Primitives

- `scope_exit` / `scope_fail` (`Source/Essentials/BasicCore.h`): RAII cleanup, statically `noexcept`; `scope_fail` runs on unwind only.
- `scope_success`: runs on successful scope exit, skips unwind. Its destructor is conditionally `noexcept` on callback invocation/destruction, so a fallible success callback can propagate.
- `safe_call(callable, …)` (`Source/Essentials/CommonHelpers.h`): invoke a callable, report a `std::exception` and continue — use to make a rollback/teardown body `noexcept`. Any other thrown value ends the process through `FO_UNKNOWN_EXCEPTION`.
- `copy_hold_ref(container)`: snapshot a server-entity collection by ref-count so elements survive a loop that fires re-entrant events.
- Inline teardown-progress guard (no shared class): seed `size_t prev_deps = std::numeric_limits<size_t>::max()`, and at the end of each destruction-loop pass `FO_STRONG_ASSERT(remaining_deps < prev_deps, …)` then `prev_deps = remaining_deps`. Detects non-convergence by *progress*, not by an iteration cap, so a slow-but-progressing teardown is never falsely killed (§3.1).

## 7. Tests

Backend-independent lifecycle and retained-owner invariants are pinned by `Source/Tests/Test_EntityLifecycle.cpp`, `Source/Tests/Test_ServerEntityLifetime.cpp` and `Source/Tests/Test_ServerMapOperations.cpp`. AngelScript init/finish events, registry collections and the map critter in/out/init destruction/movement matrix are covered separately by `Source/Tests/Test_AngelScriptEntityLifecycle.cpp` and `Source/Tests/Test_AngelScriptServerMapOperations.cpp`. Extend the relevant suites and run the embedding native unit target; keep assertions strict.

## 8. Per-function exception-safety classification (ES levels)

For audit purposes, each function/method definition in `Source/**/*.cpp` (excluding `Source/Tests/` and the codegen `*.template.cpp` inputs) can be assigned an exception-safety level stating what its body **currently guarantees** - documentation of fact, not aspiration.

| Level | Guarantee |
|-------|-----------|
| `NoThrow` | No exception propagates to the caller: `noexcept` signature, a catch-all that swallows, or a body that provably cannot throw. Remember the engine model: `safe_alloc`/engine-container allocation **terminates** on OOM (§1), `FO_STRONG_ASSERT`/`exceptions::report_and_exit` **terminate**, event `Fire()` is noexcept, and `FO_VERIFY_AND_CONTINUE`/`RETURN`/`RETURN_VALUE` report without throwing — none of those demote a method from NoThrow. |
| `Strong` | May throw, but on throw the observable engine state is exactly as before the call — validate-first bodies (all throws precede the first observable mutation), read-only queries, or genuinely rolled-back mutations (`scope_fail`). |
| `Basic` | May throw after an observable mutation, but every invariant holds and every touched entity/object stays valid and usable. The §3 entity-lifecycle throw-as-signal contract is *by design* this level: the throw reports "did not complete nominally" while the world remains valid. |
| `None (<reason>)` | A throw can escape with a broken invariant / half-mutated state (two representations out of sync, a partially rebuilt structure, an orphaned link). Always carries a short reason naming the broken invariant. Per the §5 policy this is a **defect candidate to triage**, not an accepted level. |

The engine ships the per-function baseline `BuildTools/audit_baselines/exception-safety.tsv` for Engine `Source/`: every row records the level, the review status, a body hash, and a written reason. `BuildTools/native_safety_audit.py exception-safety` fails when a function is added, changed, or removed without a matching row, when a row has no reason, and when a row is unclassified. A markerless function without a row is reported when its body can throw, and `--require-classified`, which the Engine CI uses, turns that report into a failure; [Audit Entity Cover, Locks and Exception Safety in a Game Project](../../how-to/project/native-safety-audits.md) owns the commands and the baseline workflow. This section is the contract an auditor - human or agent - uses to **derive** a level. When a change alters what a body guarantees, re-derive its level and reason and update its baseline row in the same change. Project extension code follows the same rules in the project's own baseline.

Derivation, in order: a `noexcept` definition, a catch-all-swallowing body, or a body with no real throw points is `NoThrow`; when throw points exist but all fire before the first observable mutation (or the mutations are rolled back), it is `Strong`; when a throw can escape after a mutation with every invariant intact — including the §3 throw-as-signal lifecycle paths — it is `Basic`; only when a concrete broken invariant can be named is it `None`. Judge each function by its own body given its callees' behavior: a throwing callee is a throw point at the call site. Lambdas, `= default`/`= delete`, declarations, header-inline bodies, and test code are not classified.

**Entity checks count for ES classification like any other code.** `ValidateEntityAccess(entity)`, `FO_VERIFY_AND_THROW(!IsDestroying())`, the duplicate verify of `vec_add_unique_value` and an explicit `throw` are throw points; `FO_STRONG_ASSERT(!IsDestroyed())` terminates and is none. The `FO_LTA_` marks are empty in every ordinary build and change no level: a method that needs a locked entity by the proof of the [`entity-lifetime` audit](entity-lifetime.md) is `NoThrow` when nothing in its body throws.

**`noexcept` is a semantic contract, never a record of the current classification (owner decision 2026-07-12).** A `NoThrow` ES level states a *fact about the current body* and can be re-derived when the body changes; the baseline enforces that with a body-hash gate. The `noexcept` keyword states an *interface promise* with a terminate sanction, and it ossifies: a later, perfectly legitimate validating throw (say, an argument `FO_VERIFY_AND_THROW` added to a mutation) would have to fight the specifier, and a reader cannot tell a deliberate promise from a snapshot of "didn't throw on the day of analysis". So: **never add `noexcept` merely because a function is classified `NoThrow`**. Write `noexcept` only where it expresses a contract someone relies on:

- **move operations and swap** (container/`std::move_if_noexcept` semantics),
- **teardown/unwind-path callables** — `scope_exit`/`scope_fail` bodies (statically enforced), `safe_call` targets, rollback commit-tails a `Strong` function depends on,
- **C/OS-ABI callbacks** whose contract is no-unwind across the boundary,
- **Essentials primitives documented as no-throw** (e.g. the terminate-on-OOM allocation layer, §1).

Removing an incidental `noexcept` from an ordinary method when it gains a legitimate throwing check is normal evolution, not a contract break; reclassify the function in its baseline row in the same change. A large mechanical `NoThrow`-to-`noexcept` annotation sweep was deliberately reverted for exactly this reason (2026-07-12).

Do not repeat an implicit destructor `noexcept` with a redundant explicit specifier.
Use `noexcept(false)` when throwing destruction is the deliberate contract; keep
trait-based checks where they independently verify the required no-throw behavior.

For the cases where `noexcept` *is* warranted, three engine-specific hazards still apply:

1. **Inline throw ⇒ `C4297`.** A body containing a reachable inlined throw — `FO_VERIFY_AND_THROW` / `verify(…)`, a bare `throw` — trips `C4297` when declared `noexcept`, and `/WX` makes it a build error (§3.1); a `noexcept` function that needs such a guard uses `FO_VERIFY_AND_RETURN*` instead (§5).
2. **AngelScript-bound functions.** Since C++17 `noexcept` is part of the function *type*; `RegisterGlobalFunction` / `RegisterObjectMethod` calling-convention detection rejects a `noexcept` pointer at **registration time** with `asWRONG_CALLING_CONV` — a runtime `ScriptSystemException`, not a compile error. No function that `Source/Scripting/AngelScript/*.cpp` registers is `noexcept`; its internal helpers may be (codegen `FO_SCRIPT_API` exports already don't).
3. **Dual-implementation classes.** A class declared once with two build-selected implementations (e.g. `Application` in `Application.cpp` vs `ApplicationHeadless.cpp`) needs the specifier on the declaration and on **every** implementation together, or the build fails with `C2382: different exception specifications`.
