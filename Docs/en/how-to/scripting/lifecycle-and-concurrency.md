---
layout: default
title: Script Lifecycle and Concurrency
locale: en
document_id: script-lifecycle-concurrency
permalink: /Docs/en/how-to/scripting/lifecycle-and-concurrency.html
---

# Script Lifecycle And Concurrency

> Engine-owned documentation. This guide describes reusable lifecycle and concurrency behavior shared by the script backends, then names the rules of each one explicitly: AngelScript in the main text, Managed C# and Native C++ in their own sections. Project modules, gameplay policies, and project-specific synchronization helpers belong to the embedding game.

## Purpose

Use this guide when a script needs to initialize a module, subscribe a callback, wait with `Yield`, mutate server entities, own runtime state, or shut down cleanly. It answers four questions that should be explicit before writing the code:

1. Who invokes this function, and during which runtime phase?
2. Can this call chain suspend or resume on another server worker?
3. Which object owns the mutable state and its lifetime?
4. Which entity synchronization cover is valid at this exact point?

Keep examples inside the same contract. When a documented lookup can return no
entity, store it as `T?` and narrow it before use. Call `Yield` only from a
transitively `[[Async]]` chain, then re-resolve, narrow, and reacquire cover
after resumption. If the exact lookup or callback signature is not present in
the owning reference, explain the lifecycle without inventing shorthand code.
Native entry cover is dispatcher-specific: the inbound remote-call rule below
does not prove that another event, setter, callback, or direct script entry
starts empty or carries the same cover. Inspect its owning native dispatcher
before stating an initial cover.

Use this decision for every server entry point that accesses an entity:

`ServerEngine::RunScriptContext()` creates the nested `SyncContext` that can
hold an entity cover; it does not itself cover any entity. The owning native
dispatcher may establish an initial entity cover inside that context.

1. Rely on an initial synchronization cover only when that entry point's
   owning native dispatcher proves the exact covered set.
2. If the required entity is outside that proven set, or the initial set is
   not documented, call `Game.Sync(...)` with the complete required set before
   reading or mutating it. Do not fill the evidence gap by saying an unrelated
   event, setter, callback, or direct entry starts empty.
3. After `Yield`, reacquire the complete cover before entity access; a cover
   from the previous execution does not survive suspension.

Do not paraphrase this as "events, setters, or callbacks create no additional
sync scope." That is the same unsupported cross-dispatcher generalization in a
different form. State only the proven dispatcher cover and the explicit
`Game.Sync(...)` cover used by the script.

Read it together with:

- [Scripting](../../explanation/scripting-runtime/) for the complete scripting subsystem and native binding path.
- [Managed C# Scripting](managed-csharp.md) for managed configuration, generated assemblies, attributes, async scheduling, analyzers, runtime loading, packaging, and platform support.
- [Native C++ Scripting](native-cpp.md) for C++20 script modules, their generated API and library builds.
- [Entity Model](../../explanation/entity-and-property-model/) for entity, property, holder, and destruction ownership.
- [Server Runtime](../../explanation/runtime/server.md) and [Client Runtime](../../explanation/runtime/client.md) for side-specific loops and managers.
- [Remote Calls](../../reference/scripting/remote-calls.md) for network entry points and authority boundaries.
- [Nullability.md](../../../Nullability.md) for handles that can disappear before a continuation resumes.
- [generated API reference](../../../generated/api/index.md) for current method signatures, attributes, settings, and source links.

Document migrations are synchronous dispatcher-owned callbacks, executed before entity property loading. Both language backends pass detached values and the original read-only document; `false` preserves its serialized value. Do not suspend, retain the document context, or mutate entities. AngelScript blocks direct calls to `[[PropertyMigrator]]` and `[[ProtoMigrator]]`. See [AngelScript](style-and-refactoring.md#document-migrations) and [Managed C#](managed-csharp.md#document-property-migrations) for exact signatures and binding.

## Source paths inspected

- `Source/Common/ScriptSystem.h`
- `Source/Common/ScriptSystem.cpp`
- `Source/Common/EntityProperties.h`
- `Source/Common/Entity.h`
- `Source/Common/Entity.cpp`
- `Source/Client/Client.cpp`
- `Source/Server/EntityManager.cpp`
- `Source/Server/Server.cpp`
- `Source/Server/CritterManager.cpp`
- `Source/Server/Critter.h`
- `Source/Server/Map.h`
- `Source/Server/Player.h`
- `Source/Common/TimeEvents.h`
- `Source/Common/TimeEvents.cpp`
- `Source/Tools/ManagedScriptBaker.cpp`
- `Source/Tools/NativeScriptBaker.cpp`
- `BuildTools/codegen.py`
- `Source/Server/WorkerPool.cpp`
- `Source/Tools/Baker.cpp`
- `Source/Server/EntitySync.h`
- `Source/Server/EntitySync.cpp`
- `Source/Scripting/ServerGlobalScriptMethods.cpp`
- `Source/Scripting/ServerCritterScriptMethods.cpp`
- `Source/Scripting/ServerItemScriptMethods.cpp`
- `Source/Scripting/ServerLocationScriptMethods.cpp`
- `Source/Scripting/ServerMapScriptMethods.cpp`
- `Source/Scripting/AngelScript/AngelScriptAttributes.cpp`
- `Source/Scripting/AngelScript/AngelScriptBackend.cpp`
- `Source/Scripting/AngelScript/AngelScriptCall.cpp`
- `Source/Scripting/AngelScript/AngelScriptContext.cpp`
- `Source/Scripting/AngelScript/AngelScriptEntity.cpp`
- `Source/Scripting/AngelScript/AngelScriptGlobals.cpp`
- `Source/Scripting/AngelScript/AngelScriptRemoteCalls.cpp`
- `Source/Scripting/Managed/CoreScripts/Initializator.cs`
- `Source/Scripting/Managed/CoreScripts/Native.cs`
- `Source/Scripting/Managed/CoreScripts/ScriptSynchronizationContext.cs`
- `Source/Scripting/Managed/CoreScripts/Sync.cs`
- `Source/Scripting/Managed/ManagedScriptBackend.cpp`
- `Source/Scripting/Managed/ManagedRuntime.cpp`
- `Source/Scripting/Native/NativeScriptHost.cpp`
- `Source/Scripting/Native/NativeScriptBackend.cpp`
- `Source/Scripting/Native/Sdk/NativeScriptSdk.h`
- `ThirdParty/AngelScript/sdk/angelscript/source/as_compiler.cpp`
- `ThirdParty/AngelScript/sdk/angelscript/source/as_scriptengine.cpp`
- `Source/Tests/Test_AngelScriptCall.cpp`
- `Source/Tests/Test_AngelScriptAttributes.cpp`
- `Source/Tests/Test_AngelScriptBaker.cpp`
- `Source/Tests/Test_ManagedScriptBaker.cpp`
- `Source/Tests/Test_ManagedScriptRuntime.cpp`
- `Source/Tests/Test_EntityLifecycle.cpp`
- `Source/Tests/Test_EntityProtos.cpp`
- `Source/Tests/Test_NativeScripting.cpp`
- `Source/Tests/Test_AngelScriptEntityLifecycle.cpp`
- `Source/Tests/Test_EntitySync.cpp`
- `Source/Tests/Test_ServerMapOperations.cpp`
- `Source/Tests/Test_AngelScriptServerMapOperations.cpp`
- `Source/Tests/Test_AngelScriptEntityOps.cpp`
- `Source/Tests/Test_AngelScriptBuiltins.cpp`

## Runtime mental model

Script execution is a sequence of bounded entries, not one serialized game-wide thread:

| Phase | Owner | Important boundary |
|---|---|---|
| Compile and bake | AngelScript compiler, Managed C# baker/Roslyn, and the native module build | Attributes, callback usage, nullable values, generated bindings, and synchronization contracts are validated before runtime. |
| Module initialization | `ScriptSystem::InitModules()` | Init functions run in ascending priority while global assignment is temporarily enabled. |
| Entity initialization | `EntityManager::CallInit()` | The entity is marked initialized, its `On*Init` event fires, then its optional persisted `InitScript` callback runs. |
| Callback dispatch | Client loop or server worker job | Events, time events, remote calls, and native re-entry invoke attributed functions through their owning API. |
| Suspension | AngelScript context manager or managed synchronization context | `Yield` or `await ScriptTask.Delay(...)` preserves a continuation, but the current native execution scope returns. |
| Resumption | Client scheduled-callback pass or server worker pool | The continuation runs later; on the server it may run on another worker under a fresh synchronization context. |
| Entity destruction | Entity/manager owner | Event callbacks and time-event storage are cleared; server dispatch jobs are cancelled by the owning manager. |
| Runtime shutdown | Client/server and scripting backend | Global events/time events, entities, script globals, contexts, and the backend are drained in owner-defined order. |

This model has two practical consequences:

- a live script handle is not proof that its entity is still valid or synchronized;
- code after any suspension point is a new observation of mutable world state, not a continuation of an atomic transaction.

## Module initialization

Declare a global, no-argument, `void` function with `[[ModuleInit]]`. The attribute accepts an optional signed integer priority:

```angelscript
///@ Event Server Game OnProjectReady()

[[ModuleInit(100)]]
void RegisterStartup()
{
    Game.OnStart.Subscribe(PublishProjectReady);
}
```

This server module declares a project event and subscribes to the engine’s `OnStart` event. The handler below runs after the server generates or restores the world.

The runtime indexes valid init functions, stores their priorities, and uses a stable ascending sort. `[[ModuleInit]]` without an argument has priority `0`. Lower values run first. Equal priorities retain registration order, but cross-module dependencies should still use explicit priorities rather than relying on file or bytecode discovery order.

`ScriptSystem::InitModules()` performs this sequence:

1. unfreeze script globals;
2. invoke every registered init function;
3. abort startup if any invocation fails;
4. freeze globals after all functions complete.

`Game.SetConstGlobalVar(...)` is therefore an initialization-only operation. It throws after the freeze boundary. The baker also rejects mutable module-level globals unless their namespace is explicitly allowed by `AngelScript.MutableGlobalsAllowedNamespaces`.

Prefer module init for registration and immutable lookup construction. Do not start gameplay work that assumes the world, current player, map, or network session already exists. The client fires `Game.OnStart` after module initialization; the server fires its initialization lifecycle events after `InitModules()` in the server startup sequence.

## Events and callback ownership

An AngelScript event handler must carry `[[Event]]` and must be passed through `Subscribe` or `Unsubscribe`. Direct calls to event handlers are blocked by attribute validation. The same ownership rule applies to other callback attributes:

- `[[TimeEvent]]` functions belong to `StartTimeEvent`, `StopTimeEvent`, `CountTimeEvent`, `RepeatTimeEvent`, and `SetTimeEventData` APIs;
- remote-call handlers belong to the remote-call dispatcher described in [Remote Calls](../../reference/scripting/remote-calls.md);
- animation and property callbacks belong to their corresponding registration APIs.

Only the engine can fire an `ExportEvent` such as `Game.OnStart`. Use `///@ Event` for a project action and call `Fire` where that action takes place. Here the handler propagates `StopChain` from the project event to `OnStart`, which aborts server startup. To ignore the project event’s return value, use a `void` handler and call `Fire` without `return`.

```angelscript
[[Event]]
EventResult PublishProjectReady()
{
    return Game.OnProjectReady.Fire();
}
```

AngelScript and Managed C# return `EventResult` from `Fire`. In C++, `game.OnProjectReady().Fire()` returns `true` for `StopChain`. A C++ handler that passes this decision on must return `NativeApi::EventResult`. A handler on an individual entity receives that entity first. A global handler receives only the declared arguments. In both cases the producer passes only the declared arguments to `Fire`.

The entity stores subscriptions by event. Each firing takes a fresh snapshot in descending priority order, preserving registration order at equal priority. A handler can unsubscribe itself or another handler. The current snapshot keeps both callbacks alive and the second can still run unless the chain stops. A nested firing sees the updated subscriptions.

| Backend | Remove one subscription | Scope and lifetime |
| --- | --- | --- |
| AngelScript | `Game.OnStart.Unsubscribe(PublishProjectReady)` | Matches the registered function handle. For a bound method keep the delegate used to subscribe. |
| Managed C# | `Game.OnStart.Unsubscribe(PublishProjectReady)` | Matches an equal delegate, including a fresh conversion of the same method group on the same target. Another wrapper for the same entity sees the same subscriptions. |
| Native C++ | `game.OnStart().Unsubscribe(token)` | Keep the `uint64_t` returned by `Subscribe` with the issuing instance. Retired tokens stay unused for its lifetime. |

In AngelScript and C#, `Game.OnStart.UnsubscribeAll()` removes only this backend instance’s subscriptions to that event, including those from its other modules. Engine observers and other backends remain subscribed, even when their numeric tokens coincide. To stop one feature, remove its own handler. A long-lived event can retain a bound object or a lambda capture until removal. `Entity::MarkAsDestroyed()` first marks the entity destroyed, so that it refuses new subscriptions, and then clears its subscriptions and time-event records. The server also cancels its scheduled time-event jobs.

Write mutable arguments before returning from the handler. Each subsequent handler receives the updated value. Stopping the chain preserves changes made up to that point. An AngelScript call within the same backend passes the caller’s mutable handle slot directly, so a handler can replace the whole array or dictionary. Calls into AngelScript from another backend copy the final collection back on success and release temporary handles even on failure. C# uses `ref` and native C++ uses a non-const lvalue reference. A value returned from a property getter is a separate read. To change a stored collection, assign the edited copy back through the property.

### Time-event completion

A time event stays registered while its callback is executing, including across AngelScript `Yield` and a managed `await`. Its record is paused for dispatch: another firing of the same event cannot overlap that invocation. `CountTimeEvent`, `RepeatTimeEvent`, `SetTimeEventData`, and `StopTimeEvent` can still address it by its existing identity. Both callback and ID overloads of `CountTimeEvent` take `bool excludeExecuting = false`: the default counts all matching registered records; `true` counts only records waiting to start, excluding executing callbacks through suspension and pending finalization. The flag only filters the count; it does not change registration, modification, cancellation, or repeat scheduling.

Completion of the script invocation, rather than the return of its first native execution scope, applies `TimeEventContext` changes and decides whether the event repeats. The next interval starts at the frame where the backend observes final completion on the engine pump and uses the current repeat duration. A Task that schedules its continuations asynchronously can be observed on a later frame; it can never repeat before completion. Server finalization reacquires the event owner and retains that observed completion time. A one-shot remains visible until completion; an invocation that fails without explicitly calling `TimeEventContext.Repeat` is removed. An explicit `Repeat` survives failure, as before; `Stop` takes precedence over either result. Stopping a pending event prevents future firings without aborting the already-started continuation. Entity destruction, explicit clearing, and shutdown prevent a late completion from restoring its record.

### Property transformation versus post-set reactions

A value-transforming property setter runs before storage: it receives the proposed value by reference, while reading the entity still sees the previous property. Use it to validate or transform that value, not to rebuild a UI cache from the entity's new state. Reaction-only callbacks run after storage. In AngelScript, `Game.AddPropertySetter` selects the post-set path for an entity-only handler; the by-reference handler selects the transforming path. In Managed C#, `[PropertySetter]` marks the handler, while generated `Game.AddPropertyDeferredSetter(property, handler)` explicitly selects the entity-only post-set path; the entity-only `AddPropertySetter` overload is equivalent. The `ref T` overload remains pre-set. A later event that happens to refresh a cache is not a substitute for choosing the correct phase.

Engine properties accept post-set reactions only. The engine stores them together with derived engine state, such as a critter's hex and its map field, so registering a transforming setter for one throws `Engine property accepts post-setters only`. A reaction that needs the transition reads the new value in a post-set handler; project-declared properties keep transforming setters.

On the server the engine saves a new value before the script reactions run. It also sends the value to clients before them; only the value of an item property goes out after them. For every entity except an item, a reaction is therefore too late to correct the value or to hide the entity: the first value is already on its way to the clients. Correct the value in a transforming setter, and hide the entity before you write a property with the `PublicSync` flag. On the client the reactions of the engine run first as well, before those that scripts add while their modules are initialized.

The callbacks of one property run from the newest registration to the oldest. When one of them destroys the entity, the later ones do not run. If it was a transforming setter, nothing is stored and the write throws `Property setter destroyed the entity before the value was stored`; the write of a virtual property ends without an error, because it stores nothing. If it was a post-set reaction, the value stays stored and the writer gets no error.

The ID lists that the engine maintains accept no script callbacks at all: `Location.MapIds`, `Map.CritterIds`, `Map.ItemIds`, `Map.RemovedStaticItemIds`, `Critter.ItemIds`, `Item.InnerItemIds` and the `<Entry>Ids` list of a custom holder entry. The engine writes them in the middle of a move, a persistence change or a destruction, where a callback could move or destroy the same entities. A subscription throws `Property does not accept post-setters`. React to an event of the change instead, such as `Game.OnMapCritterIn`, `Game.OnMapCritterOut`, `Game.OnItemInvIn`, `Game.OnItemInvOut`, `Game.OnItemInit` or `Game.OnItemFinish`.

Managed callbacks resolve component enum identifiers to exact dotted metadata names: `ItemProperty.Component_Value` selects `Component.Value`. Getters, transforming setters and sync/async post-set callbacks share this rule. Flat names retain underscores unchanged.

### Property callbacks that cannot change the world

A callback that the engine runs inside its own operation leaves the world alone. Such callbacks are

- setters and post-set reactions of a property that native code writes;
- getters of virtual properties;
- property and prototype migrators;
- the server visibility hooks and the `gag` callbacks of path search and of the search for an item on a hex;
- script code that the engine calls while it converts a value or describes an exception, such as `ToString` or a
  collection class;
- destructors of AngelScript classes, because one runs wherever the last handle of its object goes;
- `opCmp` and `opEquals` of AngelScript classes when an `array` or a `dict` compares its elements;
- destructors of the objects that a native C++ callback has captured and of the module state of a native module.

Such a callback may read and write properties, start and stop movements, call clients and use `Game.Lock()`, but it cannot

- create, load, unload, move or destroy server entities, attach critters or connect a player with a critter;
- add, remove, load or unload static items of a map, or generate map content;
- lock an entity that the calling code has not covered, or give the locks of the thread away with
  `Game.SyncYield()`.

The attempt throws `WorldChangeBanException` into the callback before anything has changed. Do this work from an event, or
start a time event and do it there.

The setters and reactions of a property that a script or a client writes have no such limit, unless that script itself runs
in one of the callbacks above. They may destroy the owner, so the script that wrote the property checks the entity again
before it continues.

While a script writes a property of `Game`, the setters and reactions of that property run under the lock of `Game`. They
cannot wait for entity locks: `Game.Sync`, `Game.SyncWiden` and `Game.SyncYield` throw. For the same reason they cannot
destroy or unload a critter, destroy or regenerate a map or destroy a location. Start a time event and do it there.

An exception from a setter or a reaction reaches the script that writes the property. When a client writes it, the server only
reports the exception: after a failed setter the value is not stored, and after a failed reaction the ones behind it do not
run. When the engine itself writes it, the exception is reported, the value is stored and the operation of the engine goes on.

### Persistence property callbacks

`MakePersistent` changes `ExplicitlyPersistent` through the normal property
setter before recursively updating the entity graph's persistence. The write comes
from native code, so a post-set reaction can neither move nor destroy the entity,
its content or its map.

A request for an entity that is already being destroyed or unloaded, for example
from `Game.OnCritterFinish` or `Game.OnCritterUnload`, is rejected before
`ExplicitlyPersistent` changes. Change persistence before destroying or unloading
the entity.

An exception from such a reaction is reported and does not stop the operation. A
failure of the database leaves it unfinished. This is a `Basic` exception
guarantee: the property keeps its new value, and records that were already
written or deleted stay so. Call `MakePersistent` again with the wanted state;
the work that is already done is not repeated.

### Persistence preload boundary

`Game.OnCritterPreLoad` is the server-side migration hook for an existing persisted critter. It fires once after the critter properties, inventory, and inner entities have been restored and the critter has been registered, but before map or off-map group entry, visibility processing, `OnCritterInit(critter, false)`, and `OnCritterLoad`. Newly created critters do not receive this event.

The callback runs with map transfers locked. Limit it to normalizing the critter's own persisted properties and inventory: the rest of the world may still be only partially restored, and resolving, loading, or relocating other persisted entities is not supported at this phase. A handler may explicitly destroy the critter to drop a stale persisted graph. Throwing or stopping the event chain instead marks the load as failed and leaves the persisted record available for diagnosis. See [Server Runtime](../../explanation/runtime/server.md) for the full load order and player-bound behavior.

### Persistence during critter unload

`ServerEngine::UnloadCritter` requires the critter to be detached from its
player and calls `ServerEntity::MarkAsUnloading()` before
`Game.OnCritterUnload`. Unloading is a lifecycle state of any server entity
that leaves memory and keeps its record: `IsDestroying` is already true, so
every guard against new work on the entity applies, but changes to its own
persistent properties are still written to the database and survive a later
load. `MarkAsDestroying()` ends this state as soon as the event returns, so a
continuation after suspension saves nothing.

Native map removal and the rest of unload teardown do not save their temporary
property changes: the stored map/hex fields remain those from before teardown.
The ordinary load path still clears `MapId` before preload and starts through
global-map entry; preserving the stored fields does not change that policy.
Ordinary destruction and writes after `IsDestroyed` never update or recreate
the record. Actual logout and actual critter unload remain separate events;
the embedding game owns when an offline body is unloaded.

Engine-owned `ServerCritterUnloadPersistsCallbackChanges` and
`ServerCritterFinishDoesNotPersistChangesOrRecreateRecords` in
`Source/Tests/Test_ServerEntityLifetime.cpp` cover the callback/teardown
boundary, a write back to a default value, real reload and ordinary finish.

### Time events after a database reload

Time events are runtime state. Persistent properties are written to the database; time events are not, and an ordinary reload does not restore them:

- the world restore at startup (`EntityManager::LoadEntities()` followed by `EntityManager::InitLoadedEntities()`) and `Game.LoadCritter` rebuild entities from their stored records and run `OnCritterInit(critter, false)` and the matching item, map and location init events, but neither path starts a time event;
- `Game.UnloadCritter` ends with `MarkAsDestroyed()`, which clears the critter's time events, and destroying an entity cancels its scheduled time-event jobs;
- server shutdown clears every time event before it releases the entities.

Only a server snapshot restore, a native embedder feature described in [Server Runtime](../../explanation/runtime/server.md#initialization-and-server-jobs), brings named time events back.

The Engine does not save time events to the database, on purpose: the saved callback name can stop resolving between two launches after a rename or a removal, and the Engine cannot decide what to do with such a timer. The project owns that decision and keeps its own durable timer manager: it stores the deadline and the timer kind as properties, maps each kind to a current callback, re-arms from them on the restore path, and drops or migrates a kind explicitly when its callback goes away.

A gameplay timer that must outlive a restart or an unload therefore needs three parts:

1. A persistent property that stores the absolute deadline, for example a `synctime` compared with `Game.SynchronizedTime`. The server persists synchronized time and resumes it at startup, so downtime does not count against the deadline.
2. A re-arm on the restore path. `Game.OnCritterInit` (or the entity's `InitScript`) with `firstTime == false` runs for both the startup restore and `Game.LoadCritter`; it starts the time event with the remaining delay, or applies the expiry at once when the deadline has already passed.
3. A `CountTimeEvent(callback) == 0` check before every `StartTimeEvent`, so a second start path, such as refreshing the effect or a repeated init, does not schedule a duplicate.

`Game.OnCritterLoad` runs only after `Game.LoadCritter`, not for critters restored with their maps at startup, so it cannot be the only re-arm hook. A snapshot restore restarts its captured time events before the init events that could re-arm them (a global timer before `Game.OnInit`, an entity's timer before its own init event), so the check in step 3 sees the captured timer and the re-arm does not duplicate it.

## Entity `InitScript` callbacks

`Item`, `Critter`, `Map`, and `Location` have a server-side persistent `InitScript` property. It names a global callback with the corresponding entity plus `bool firstTime`; authored values are signature-checked during server baking. The exact signatures and prototype-authoring rules are in [Prototype Format](../content/prototype-format.md#init-scripts).

For normal entity initialization, `EntityManager::CallInit()`:

1. validates the entity and returns if initialization already ran;
2. holds the entity alive and sets its initialized flag;
3. fires the matching `Game.OnItemInit`, `OnCritterInit`, `OnMapInit`, or `OnLocationInit` event;
4. invokes the named `InitScript` only if the event did not destroy the entity;
5. recursively initializes owned children that remain alive.

`firstTime` is `true` for newly created entities and `false` for restored world state. A newly created location initializes its child maps before the location callback, while world loading begins at the location and cascades down through maps, critters, and items. Do not encode cross-entity ordering assumptions in an init callback.

An unresolved name or mismatched signature throws `ScriptException`. Because the initialized flag and event dispatch precede resolution, this is a fail-loud `Basic` lifecycle guarantee, not transactional rollback. A script-body exception follows a different path: `ScriptFunc::Call()` is `noexcept`, reports the exception, and returns `false`. Normal `CallInit()` treats that as already reported; runtime `SetupScript` / `SetupScriptEx` convert it to `ScriptException("Call init failed", ...)`.

`SetupScript(typedFunction)` and `SetupScriptEx(name)` run the callback immediately with `firstTime = true`, then persist the function name only after success. The typed overload rejects delegates because a persisted callback must be globally resolvable. An empty property means no entity-specific callback; projects may use the corresponding global `Game.On*Init` event when one subscriber should own behavior across many prototypes.

The callback enters with its entity covered. Touching another entity requires the normal complete cover or a checked widening operation. The callback is not implicitly async, and no cover survives a `Yield`.

## Async propagation and `Yield`

`Yield(int durationMs)` is registered with the `Async` function attribute. `Async` is a transitive marker: every script function that directly calls an `[[Async]]` function must also carry `[[Async]]`. A callback may carry both its invocation attribute and the marker:

```angelscript
[[TimeEvent]] [[Async]]
void RefreshLater(Critter critter)
{
    Yield(10);
    // This is a later observation. Revalidate before accessing mutable state.
}
```

`[[Async]]` marks a function that can suspend. The entry also has to allow suspension. In particular, `ScriptFuncCall` requires a `void` result and no mutable arguments for a call to yield. An entry that needs its result or writeback immediately rejects `Yield` with `Can't yield current routine`.

`Yield` schedules a resume for the requested game-frame time. On suspension the native execution scope ends while the script stack and local handles stay in the context. Every request from the pool gives that context a new generation. The scheduled job and any retry carry the generation captured at `Yield`. Under the pool lock, `ResumeSpecificContext` checks that the context is still busy in that generation before reserving it. A job that arrives during execution retries later. If a rejected yield has already returned the context to the pool, its queued job cannot resume the next call.

The resumed call has no caller on the stack any more. A stack trace that is taken after the resume still names the callers as they stood at the first `Yield`, at most the 32 innermost script frames. A debugger step out of the resumed function ends with that call and does not return to its former caller.

The two runtime sides resume differently:

- **Client:** delayed callbacks are processed from a snapshot of callbacks that were already due at the start of the current main-loop pass. `Yield(0)` therefore resumes on the next pass, after the loop can process network and input work.
- **Server:** delayed callbacks are submitted to the worker pool. Every worker job has a synchronization context, and every script execution creates a nested synchronization context. A continuation may resume on a different worker thread.

The context manager prevents two workers from executing the same suspended AngelScript context concurrently. This protects the continuation object itself; it does not serialize unrelated callbacks or make project state thread-safe.

### The suspension rule

Treat every `Yield` and every helper that can suspend as a transaction boundary:

1. Finish or abandon the current mutation before suspending.
2. Do not retain a `Game.Lock` expectation across suspension.
3. After resumption, reacquire the required entity cover.
4. Resolve or revalidate entities that may have been destroyed, detached, or reparented.
5. Re-read properties, collections, parent links, and other mutable decisions before writing.

Identifiers are often safer continuation state than an assumed-valid entity snapshot. Resolving an identifier after resumption still requires null/destroyed handling and synchronization before access.

## Server entity synchronization

Server callbacks can run concurrently. The engine validates authoritative entity access against the current thread's `SyncContext`; an uncovered read or write is a contract error, not a benign race to ignore.

`Game.Sync(...)` is the script-visible acquisition boundary:

- it replaces the current entity cover with the supplied non-null entities and engine-defined auto-widen partners;
- overloads accept one, two, three, or an array of entities;
- the array overload rejects null entries;
- every overload drops an entity destroyed since the caller resolved it instead of rejecting the argument, so a request that names only destroyed entities leaves no cover;
- a later `Game.Sync(...)` does not extend the previous cover, so request the complete set needed by the next operation;
- `Game.GetHeldSyncEntities()` reports the current entity-cover owners for diagnostics;
- `Game.IsEntityLocked(entity)` probes coverage without emitting the uncovered-access diagnostic;
- the probe accepts a retained destroyed handle and reports actual coverage,
  including a destroyer's still-held cover, instead of rejecting the argument;
- `Game.SyncRelease()` releases both the entity cover and any singleton lock entries held by the current script execution scope.

`Game.Sync(...)` carries `[[Async]]`, so the marker propagates through its direct script callers even when acquisition completes without suspending the AngelScript context.

A call that has to wait for a lock gives away all locks of the current thread while it waits, including those of the script or engine code that called the handler. `Game.SyncYield()` does this every time. When the call returns, the calling code has its locks again, but meanwhile another thread may have changed, moved or destroyed any of these entities. After `Game.Sync`, `Game.SyncWiden` or `Game.SyncYield`, check again every entity that you knew before. Do the same after an operation that runs handlers, such as an event, a property write or a move: a handler may have waited or changed the world itself.

To write a property of an item in an inventory or a container, it is enough to cover the item. Two cases need more. Cover the critter too when the project shows the item to other players and the property has the `PublicSync` flag or is `Hidden`. Cover the map for an item on a hex when the property has the `PublicSync` flag or is one of `Hidden`, `NoBlock`, `ShootThru`, `IsGag`, `IsTrigger`, `PicMap` and `MultihexLines`. Without that cover the write throws, but the new value is already stored and saved.

`Critter.IsSee`, `Critter.GetVisibilityMode` and `Game.DbHasEntity` need no cover of their argument.

### Registry handles and filtered critter scans

`Game.GetCritters(CritterFindType.Any)` snapshots registered critter handles without
reading their mutable properties or acquiring entity cover. A returned handle is
not permission for later reads or mutations. Acquire the complete required cover,
then recheck lifetime, membership and the properties used by the operation after
any acquisition that may suspend.

The native export returns `vector<refcount_ptr<Critter>>`. Its snapshot owners stay
in the native call frame until every result is inserted into the backend array;
exceptional insertion releases the remaining native owners during unwinding.
This preserves native storage while logical destruction remains possible. A
returned handle may already represent a destroyed critter when acquisition starts.
The backend's references and the caller's entity cover have separate lifetimes.

The same native ownership boundary applies to all registry-backed overloads of
`Game.GetMaps`, `Game.GetLocations`, `Game.GetAllItems` and
`Game.GetOnlinePlayers`: their `vector<refcount_ptr<T>>` results retain each
entity through backend array insertion. This ownership does not add entity cover
or change the existing access requirements of their filters.

Other `Game.GetCritters` filters and all `Game.GetAllNpc` overloads inspect mutable
candidate state. The caller must already cover every critter in the registry
snapshot, including candidates excluded by the player-ownership or prototype
filter. Missing cover raises an ordinary script exception before a protected
native property read; the scan never acquires a missing lock. For selective work,
start with `Any`, acquire the intended entities explicitly, and filter only while
their required cover is held.

### Native entry covers

Every server-side script execution of every backend enters through `ServerEngine::RunScriptContext()` and receives its own nested `SyncContext`; an event, setter, or remote-call dispatcher does not create another script scope around the handler. Native entry points may establish the initial cover inside that active context before dispatch.

For an inbound server remote call, `Process_RemoteCall()` syncs its `Player` argument immediately before invoking the script handler. Entity widening includes the player's currently controlled `Critter` and the reverse critter-to-player link, so the handler may read that linked pair without an additional `Game.Sync(...)`. Independently resolved entities still require an explicit complete cover. A later `Game.Sync(...)` replaces the entry cover, so include the player or controlled critter again when the following operation still needs them.

### Existing-player reconnect

`Game.LoginPlayerToExistentRecord(unloginedPlayer, playerId)` preserves the caller's current cover. For a live reconnect, the caller must acquire the complete graph before calling it:

- the incoming unlogined `Player`;
- the existing live `Player`;
- its controlled `Critter`, when present;
- the current `Map` and `Location` when the critter is mapped;
- every current off-map group member when the critter is off the map.

The Player/Critter auto-widen pair does not cover the critter's parent map or the map's parent location. Likewise, covering the group leader does not cover sibling off-map group members. The complete graph is needed because reconnect dispatches `OnPlayerLogin` and sends critter initial information without narrowing the caller's cover; local-map initial info reads the map/location and off-map initial info serializes the group members.

A typical project flow first resolves the optional live player with `Game.GetPlayer(playerId)`, synchronizes the incoming and live players, discovers the covered controlled critter, then acquires and revalidates the relevant map/location or global-group graph. Because every later `Game.Sync(...)` replaces the previous set, all required entities must be present in the final request. The helper and every direct caller must carry `[[Async]]`.

Offline stored-record login has no existing runtime player to add. It enters with the unlogined player covered and builds the restored character graph through the normal project `OnPlayerLogin` bootstrap.

### Moving a critter to another map

`Critter.TransferToMap(...)` validates the cover of everything the transfer touches: the critter, its current map, the destination map and, when the destination is a different map, the destination map's location (`MapManager::Transfer`). `Game.Sync({critter, source, dest})` is not enough for a cross-map transfer: acquire the location afterwards with `Game.SyncWiden({dest.GetLocation()})`, because a map's location is readable only while that map is covered. Without it the call fails with `Entity access without sync`.

A static-item trigger callback runs synchronously inside the critter's walking step, where the critter and the walking map are covered but the destination's location is not. Do not call `TransferToMap` from the trigger itself: start an `[[Async]]` critter time event from it and transfer there, under a cover built as above.

The transfer runs the leave events before the critter moves and the enter events after it. When a handler destroys or unloads the critter, the call ends without an exception, so check the critter before you continue. A handler cannot transfer the critter again: `Critter.MapTransfersLocked` is true until the call ends, and another transfer throws. Start a time event and transfer there.

### `Game.Lock` is separate

`Game.Lock()` acquires the global `Game` singleton lock in a separate, recursive bucket. Pair it with `Game.Unlock()` and keep the critical section small. The entity cover is unchanged by `Game.Unlock()`.

The lock protects the entities that `Game` itself holds. Take it before a script creates, lists, reads, changes or destroys them; without it the call throws `Game data access without the Game lock`. A property of `Game` needs no lock in the script, because the engine takes it around each single read and write. Take it when two properties have to agree.

Do not call `Game.Sync(...)` while `Game.Lock()` is held. The engine rejects that order to prevent a singleton/entity lock cycle. `Game.SyncRelease()` drains both buckets, including unmatched recursive singleton entries, but that teardown behavior is a safety boundary rather than a recommended substitute for balanced `Lock`/`Unlock` calls.

### Covers do not survive suspension

`ServerEngine::RunScriptContext()` creates a nested `ScopedSyncContext` around each `ctx->Execute()` call. The scoped destructor releases all entity and singleton locks when `ctx->Execute()` returns, including when it returns because of `Yield`. Resumption calls `ctx->Execute()` again under a new nested context.

Therefore this is invalid reasoning:

```text
Game.Sync(entity) -> read state -> Yield(...) -> write using the old cover and decision
```

The correct shape is:

```text
resolve entity -> Game.Sync(entity) -> read/mutate -> Yield(...)
resolve or revalidate entity -> Game.Sync(entity) -> re-read -> decide/mutate
```

### Native retention of covered entities

Before an ordinary server script export, callers cover every existing entity its
native call graph can access, including map/location, holder, controlled-critter
and group dependencies. `ValidateEntityAccess` validates that package;
`EnsureEntitySynced` retains an already-covered entity's own lock idempotently.
Repeated calls, loops, catch handlers and recursion have no call-count limit.

Retention adds the own lock, that of the auto-widen partner and required ancestor marks as one address-ordered,
all-or-nothing state-mutex transaction. It never releases/reacquires the caller's
cover or parks on an entity lock. A transient acquire/release window retries the
whole batch through `BackoffBeforeSyncRetry`, retaining no partial batch across
backoff. The current implementation bounds attempts with `MAX_SYNC_RETRIES`;
exhaustion throws `EntitySyncException`, leaving the caller's cover intact.
Neither a single-attempt description nor an unconditional no-failure promise
describes this implementation.

Ordinary retention cannot discover or acquire an omitted pre-existing dependency.
Fresh parentless entities use a separate private trusted capture before publication;
that boundary does not authorize discovery of existing dependencies. Native callees
must not repair missing cover with `SyncEntity` / `SyncEntities`. The explicit script
primitives `Game.Sync`, `Game.SyncRelease`, `Game.Lock` and `Game.Unlock` are exceptions
because synchronization is their visible purpose. The engine itself locks the
spectators of a map that it destroys, so the caller does not cover them. `Server.SingleThreadedLogic`
bypasses the cover model on its single logic worker. This is a backend-neutral
contract, not a project workaround or an AngelScript-only rule.
`BuildTools/native_safety_audit.py sync-scope` reports a script export whose
native call graph repairs missing cover through `SyncEntity` / `SyncEntities` or
another forbidden acquisition, for the Engine and for project native directories; see [Audit Entity Cover, Locks and Exception Safety in a Game Project](../project/native-safety-audits.md).

## Mutable state ownership

Choose the narrowest owner whose lifetime matches the state:

| State | Preferred owner |
|---|---|
| Per entity, persisted or replicated | A declared entity property with the correct persistence/sync flags. |
| Per entity, runtime-only | A non-persistent entity property or engine/project component owned by that entity. |
| Per engine instance | A manager or component reachable from `ServerEngine`, `ClientEngine`, or another explicit owner. |
| Immutable module data | A `const` global, initialized directly or through `Game.SetConstGlobalVar` during module init. |
| Short continuation state | Local values in an `[[Async]]` function, with mutable world data revalidated after suspension. |

Avoid mutable script-global dictionaries keyed by entity id for ordinary entity state. They separate data from its lifetime, can leak across id reuse or tests, require independent cleanup, and become a shared concurrency boundary. If state belongs to an entity, storing it on that entity lets synchronization, destruction, persistence, and replication rules remain explicit.

An allowlisted mutable-global namespace is an escape hatch for a reviewed subsystem, not the default architecture. Its owner must define synchronization, reset behavior, multi-instance isolation, and shutdown cleanup.

## Managed C# equivalents

Managed C# enters the same backend-neutral `ScriptSystem`, entity, property, event, remote-call, and synchronization contracts, but expresses lifecycle in C# and `Task` terms:

- `[ModuleInit(priority)]` marks a static parameterless `void` or `Task` method. `ScriptSystem::InitModules()` still orders initializers by ascending priority; a returned task is awaited inside the backend-owned synchronization context before initialization advances.
- Event, timer, remote-call, property, and other engine-dispatched handlers use their managed attributes from `CoreScripts/Attributes.cs`. A dispatcher-owned attributed method is entered through its dispatcher, not invoked directly merely because C# can name it.
- `async void` is rejected. Awaitable handlers and named calls return `Task`; use `Task<T>` only where the caller contract consumes a result. Inbound remote-call return values are ignored by the wire even when the managed handler is awaitable.
- An event handler returning `Task` can continue after dispatch advances to the next subscriber. A `Task<EventResult>` handler must finish before the chain can advance. That synchronous wait pumps its own continuations and rejects `ScriptTask.Delay`, which needs a future engine timer.
- `ScriptTask.Delay(milliseconds)` (or `Delay(timespan)`) schedules the continuation on the backend's `ScriptSynchronizationContext`. Each backend has its own queue, pumped by engine frames. Work moved to `ThreadPool` or continued through `ConfigureAwait(false)` is outside that context and must not call Engine APIs.
- Server cover is declared and checked with `[RequiresCover]`, `[ProvidesCover]`, `[PreservesCover]`, and `CoverReach`. Roslyn diagnostics `FOSYNC001` through `FOSYNC005` and `FOSYNC009` through `FOSYNC011` catch invalid targets, missing propagation, entry declarations, probed cover, covered collections, and cover that is not re-proved after `await`; `FOSYNC006` and `FOSYNC007` are retired because a lock scope is a ref struct and the compiler rejects holding it across `await`.
- Cover normally does not survive `await`. Preserve it only through the explicit `[PreservesCover]` contract supported by the called operation; otherwise re-resolve mutable state and reacquire the complete cover after resumption.
- Named invocation requires `[CallableByName]`. Administrative and internal named-call allowlists are separate boundaries; do not widen one to satisfy the other.
- Delegates retained past a call are GC roots owned by the managed backend. Timer unsubscription needs the same delegate identity. Ref-counted native wrappers automatically acquire or adopt a lease at the generated boundary. Retain the wrapper across calls and use `using` / `Dispose()` for deterministic release; `__AddRef` / `__Release` are private implementation details, not script ownership calls.

The full generated-project, value-marshalling, runtime-isolation, packaging, platform, and migration details are in [Managed C# Scripting](managed-csharp.md). This section is intentionally the lifecycle crosswalk, not a second competing C# manual.

## Native C++ equivalents

Native modules enter the same contracts through the generated `NativeApi` module:

- `<Stem>Init(NativeApi::ModuleContext&)` runs while the library initializes, before the module initializers of the engine. `ModuleContext::AddInitFunc(name, priority, fn)` adds work among those initializers under the same ascending priority.
- Registration calls take the place of attributes: `Subscribe` for events, `Bind_<Name>` for remote calls, `SetPropertyGetter` and its siblings for properties, and `MakeScriptFunc` for a callback passed to an engine API such as a time event.
- A native callback runs synchronously. To continue later, start a time event and resolve entities and cover again there.
- A function created by `MakeScriptFunc` stays alive while a copy or the engine holds it. `MakeGlobalScriptFunc` registers it until shutdown. A function obtained by `FindScriptFunc` is borrowed until engine shutdown. A function received as a callback argument is borrowed only for that call.
- Each callback enters through `RunScriptContext()` with its own nested synchronization context. No analyzer proves the cover of native code, so the runtime access check is the only guard.
- An entity wrapper keeps the object in memory, not alive in the game. Check `IsDestroyed()` after any call that may destroy the entity, and do not store wrappers in static variables.
- State belongs to `ModuleContext::GetModuleState<T>()`, one object per engine.

[Native C++ Scripting](native-cpp.md) owns the full contract.

## Destruction and shutdown

Use `Game.OnFinish` for project work that must finish while the runtime is present, such as closing an external session. Complete it synchronously. A future frame or timer is not guaranteed. Unsubscribing removes future entries and cannot cancel work already running or suspended.

The server stops its workers before `OnFinish`, takes the world cover for teardown and clears global and entity subscriptions and timers before destroying the world. Persistent custom-entity documents and holder IDs survive normal shutdown. The client clears its scheduled callbacks and processes deferred removals before backend teardown. Both call `ScriptSystem::ShutdownBackends()`, which clears the type and global function registries and module initializers before releasing the backends. Avoid dependencies on the order in which different backends are released.

- **AngelScript.** The context manager aborts suspended executions and calls `Unprepare()` on prepared pooled contexts. `AngelScriptBackend` then calls `asIScriptEngine::ShutDownAndRelease()` while types and backend links remain available. Module exits release globals. Garbage collection runs until the live set is empty or stable, both before and after modules are discarded. The runtime reports unreclaimable survivors if the live set stabilizes above zero.
- **Managed C#.** `Native.BeginBackendTeardown` closes access for detached completions and scheduler signals. `ScriptSynchronizationContext.Shutdown` clears queued continuations, wakes waiters and drops later posts. The backend releases outstanding completion records, script statics, persistent callback roots and RefType ownership. After bounded collection it unbinds the assemblies, drains remaining native entity references and releases its load scope. The shared Mono runtime stays up.
- **Native C++.** The library instance drops callback and hook captures and module state while the host can still receive released references. Callback records retained by the engine refuse further invocation. The library remains loaded until process exit.

While a server runs, AngelScript searches for cyclic garbage only at one place. The search reads what every script may change, so the synchronization job of the server pauses the workers for it. It does so when the collector tracks twice as many objects as after the last search, at 1000 objects at the earliest, or when a script has called `RunScriptGC()`, which returns before the search. Objects without cycles do not wait for it: they end with their last handle. On a client and during the start the library searches at the end of script calls.

Script expression temporaries, returned object handles, delegates, arrays, and dictionaries are runtime-owned according to their registered AngelScript behaviours. Unsafe-reference expressions may defer receiver and argument cleanup until the expression reaches a safe point; native/script call bridges retain the copied result and release replaced or exceptional-path objects. Project scripts must not add manual reference-count or shutdown registries to compensate for those internals. A surviving object graph indicates a missing owner release or GC enumeration contract in the owning type.

`ScriptFunc` writes handle returns to its nullable slot, separate from normalized arguments. `GetResult()` restores the declared type, constructing non-nullable pointers on read. Results borrow without cover. AngelScript retains the cached reference until replacement/cleanup through that slot; moves transfer cleanup. Managed wrappers retain their existing lifetime without another native reference.

A suspended continuation can outlive the gameplay assumptions under which it started. On resumption, a destroyed handle must be treated as invalid even if the local variable is still non-null at the script-language level; the normal entity access guard is expected to reject destroyed access. Prefer explicit resolution and nullable narrowing where destruction is a normal outcome.

A player's critter outlives its map: destroying the map moves the critter off it. While that critter is being transferred or its view is being updated (`Critter.MapTransfersLocked`), it cannot be moved, so `Game.DestroyMap`, `Game.DestroyLocation` and `Map.Regenerate` throw before they change anything. In a handler such as `OnMapCritterIn` start a time event and destroy the map there.

`Game.MoveItem` throws before it changes anything when the item or its new holder is being destroyed. The move runs handlers, which may destroy the item or the new holder or put the item elsewhere. The call then returns null, but it throws when a handler does so in the `Game.OnItemInvIn` event that reports the arrival at the new critter. If the new holder is destroyed before the item arrives, the item stays without a holder: move it somewhere else or destroy it. A call that creates an item throws `Item destroyed during init` when a handler destroys the item in its init events.

### Client destruction happens between script calls

On the client, an entity that a script can reach is never destroyed while a script call is running. Network messages, map loading and unloading, finished map views, disconnects and shutdown destroy entities only from engine phases of the main loop, between script calls. A client script API that removes an entity detaches it at once and passes the destruction to `ClientEngine::DeferTeardown`; `ClientEngine::ProcessDeferredTeardown` runs it at the start of the next client or mapper frame and during shutdown:

- `Map.UnloadRuntimeStaticItems` releases the ids at once and removes their views from the map in that pass.
- `Game.Disconnect` closes the transport and tears the session down in that pass, so `Game.IsConnected()` stays true until then and `OnDisconnected` fires there.

Code that runs inside a script call follows from this: script bodies, event handlers, property callbacks, and the native client code that invokes them.

- Do not check `IsDestroyed` on an entity obtained earlier in the same call or passed to the callback; an entity that is alive when the call reaches it cannot become destroyed before the call returns.
- Recheck membership, ownership and relevant properties after a client callback that may change them. Destruction remains deferred until the Engine regains control.
- A frame is the lifetime boundary. `Yield`, `await`, time events, delayed callbacks, and entities kept in fields, statics or caches across frames still need destroyed-handle handling.
- The engine can invoke a property callback for an entity it is already tearing down. Such an entity reports `IsDestroying`, other entities of the same teardown may already be destroyed, and a callback that must not act on teardown checks it.
- The Mapper editing API, such as `Game.DeleteEntity` and `Game.UnloadMap`, destroys synchronously. Mapper scripts revalidate the entities they hold after those calls. The client view code shared with the Mapper does not check for destruction, so do not delete a critter or unload its map from inside an animation or pathfinding callback of that critter or map; do it after the callback returns.

A new client script API that removes entities follows the same contract: detach synchronously and destroy through `DeferTeardown`.

## Recommended workflow

When adding or changing a callback:

1. Identify its owning API and apply the required callback attribute.
2. Add `[[Async]]` to the complete direct call chain if it reaches `Yield`, `Game.Sync`, or another async-marked function.
3. List every authoritative entity read or written between suspension points.
4. Acquire one complete cover for that operation and do not hold `Game.Lock` while acquiring it.
5. Put mutable state on its lifecycle owner; document any mutable-global exception.
6. Revalidate and reacquire after suspension or re-entry.
7. Add a focused script/compiler/runtime test and run the embedding project's script bake.

## Validation routes

Choose the narrowest gate that proves the changed contract:

| Change | Minimum validation |
|---|---|
| AngelScript callback attribute or direct-call rule | `Test_AngelScriptAttributes` and project `CompileAngelScript`/bake. |
| Managed callback, named-call, or async signature | `Test_ManagedScriptBaker`, managed core tests, and project `CompileManagedScripts`/bake. |
| Native module callback, binding, or module state | `Test_NativeScripting`, a bake of the project modules, and a start of every affected role. |
| Mutable global/static policy | `Test_AngelScriptBaker` for AngelScript; managed owner/isolation tests plus project compile for C#. |
| `Yield` / `ScriptTask.Delay` or context scheduling | The affected AngelScript context test or managed async/callback-context tests plus the affected client/server runtime test. |
| Server cover, singleton lock, or access validation | `Test_EntitySync`, affected script-method/entity tests, and a project runtime path. |
| Inbound server remote-call cover | Server runtime/remote-call tests plus a handler that reads the caller's controlled critter. |
| Persisted critter preload migration | `Test_EntityLifecycle` plus the embedding project's migration and bake tests. |
| `InitScript` authoring or runtime resolution | `Test_AngelScriptServerMapOperations`, focused baker tests, and an embedding-project bake. |
| Entity callback/time-event lifetime | Entity/time-event tests and a destruction or shutdown smoke path. |
| Client deferred teardown or a client script API that removes entities | `Test_ClientEntityLifetime` deferred-teardown, runtime-static-unload and requested-disconnect cases plus an embedded-client project path. |
| Script object lifetime or shutdown GC | AngelScript: `Test_AngelScriptCall` and an engine shutdown smoke; Managed: callback-GC/load-context tests and a managed runtime shutdown smoke. |
| Project script behavior only | Embedding-project bake plus the narrowest gameplay/scene test. |

For all engine documentation changes, also run the standalone documentation gate from [Documentation maintenance](../../contributing/documentation/).

## Review checklist

- The callback is entered through its owning API, not called directly.
- Every async caller carries `[[Async]]`.
- Every managed async entry returns `Task` (never `async void`), remains on the backend synchronization context while calling Engine APIs, and re-establishes cover after `await` unless the operation explicitly preserves it.
- No entity cover or state snapshot is assumed to survive `Yield`.
- `Game.Lock` is balanced and released before `Game.Sync`.
- One `Game.Sync` call names the complete entity set for the next operation.
- A preload migration touches only the restored critter state supported at that phase.
- Mutable state lives on an explicit lifecycle owner.
- Destruction cleanup is not duplicated in a project-global registry without functional need.
- A timer that must survive a reload keeps its deadline in a persistent property and is re-armed on the restore path.
- A client script API that removes entities defers destruction through `DeferTeardown`, and client code does not recheck destruction within one script call.
- The selected test exercises the actual compile, scheduling, synchronization, or teardown boundary.
