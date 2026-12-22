---
layout: default
title: Scripting
locale: en
document_id: scripting-runtime
permalink: /Docs/en/explanation/scripting-runtime/
---

# Scripting

> Engine-owned documentation. This page describes reusable scripting runtime behavior in `Source/Common/ScriptSystem.*` and `Source/Scripting/`; concrete game scripts, quests, rules, and content policy belong to the embedding project.

## Purpose

The scripting layer is the contract between the C++ engine runtime and game-authored behavior. It exposes engine entities, global services, events, remote calls, value types, collections, reflection helpers, and tool/frontend helpers to script code while keeping C++ ownership, metadata, nullability, persistence, networking, and validation in the engine.

Read this page together with:

- [Managed C# Scripting](../../how-to/scripting/managed-csharp.md) for the complete managed authoring, generated-project, async, synchronization, runtime, packaging, platform, diagnostics, and migration contract.
- [AngelScript Style and Refactoring](../../how-to/scripting/style-and-refactoring.md) for module construction, source layout, formatter behavior, generated-file discipline, refactoring batches, and validation gates.
- [GeneratedApiAndMetadata.md](../../reference/metadata/index.md) for generated metadata, `///@` annotations, and codegen output.
- [Script Lifecycle and Concurrency](../../how-to/scripting/lifecycle-and-concurrency.md) for module initialization, callback ownership, `[[Async]]`, `Yield`, server synchronization covers, mutable-state ownership, and teardown rules.
- [Remote Calls](../../reference/scripting/remote-calls.md) for remote-call grammar, direction, handlers, authority, project catalog generation, and validation.
- [Nullability.md](../../../Nullability.md) for `T?` (script) and `ptr<T>`·`nptr<T>` (native) contracts across script/native boundaries.
- [Entity Model](../entity-and-property-model/) for entity, prototype, property, and holder concepts exposed to scripts.
- [Server Runtime](../runtime/server.md) and [Client Runtime](../runtime/client.md) for runtime events and script callback ownership.
- [Mapper Tools](../../how-to/tools/mapper.md) for mapper-specific script helpers.
- [Script Methods Map](../../reference/script-api/method-ownership.md) for the native script method file map.
- [Text and Localization](../../how-to/content/text-and-localization.md) for `TextPackKey`, `LanguageName`, `Game.GetText`, language switching, and the boundary from project-owned lexem formatting.

## Source paths inspected

- `Source/Common/ScriptSystem.h`
- `Source/Common/ScriptSystem.cpp`
- `Source/Scripting/AngelScript/AngelScriptScripting.h`
- `Source/Scripting/AngelScript/AngelScriptScripting.cpp`
- `Source/Scripting/AngelScript/AngelScriptBackend.h`
- `Source/Scripting/AngelScript/AngelScriptBackend.cpp`
- `Source/Scripting/AngelScript/AngelScriptAttributes.cpp`
- `Source/Scripting/AngelScript/AngelScriptCall.cpp`
- `Source/Scripting/AngelScript/AngelScriptEntity.cpp`
- `Source/Scripting/AngelScript/AngelScriptGlobals.cpp`
- `Source/Scripting/AngelScript/AngelScriptRemoteCalls.cpp`
- `Source/Scripting/AngelScript/AngelScriptReflection.cpp`
- `ThirdParty/AngelScript/sdk/angelscript/source/as_compiler.cpp`
- `Source/Scripting/*ScriptMethods.cpp`
- `Source/Scripting/Managed/CoreScripts/*.cs`
- `Source/Scripting/Managed/ManagedScripting.*`
- `Source/Scripting/Managed/ManagedScriptBackend.*`
- `Source/Scripting/Managed/ManagedInteropAbi.*`
- `Source/Scripting/Managed/ManagedRuntime.*`
- `Source/Scripting/Managed/ManagedHost/ManagedLoadContextHost.cs`
- `Source/Tools/ManagedScriptBaker.*`
- `Source/Scripting/Native/Sdk/NativeScriptAbi.h`
- `Source/Scripting/Native/Sdk/NativeScriptSdk.h`
- `Source/Scripting/Native/NativeScriptManifest.*`
- `Source/Scripting/Native/NativeScriptHost.*`
- `Source/Scripting/Native/NativeScriptValues.*`
- `Source/Scripting/Native/NativeScriptBackend.*`
- `Source/Scripting/Native/NativeScripting.*`
- `Source/Tools/NativeScriptBaker.*`
- `BuildTools/cmake/stages/ScriptsAndBaking.cmake`
- `Source/Tests/Test_AngelScriptAttributes.cpp`
- `Source/Tests/Test_AngelScriptBaker.cpp`
- `Source/Tests/Test_AngelScriptBytecode.cpp`
- `Source/Tests/Test_AngelScriptCall.cpp`
- `Source/Tests/Test_ManagedScriptBaker.cpp`
- `Source/Tests/Test_ManagedScriptRuntime.cpp`
- `Source/Tests/Test_NativeScripting.cpp`
- `Source/Tests/Test_ClientDataValidation.cpp`
- `Source/Tests/Test_AngelScriptCommonScriptMethods.cpp`
- `Source/Tests/Test_EntityLifecycle.cpp`
- `Source/Tests/Test_AngelScriptEntityLifecycle.cpp`
- `Source/Tests/Test_EntitySync.cpp`
- `Source/Tests/Test_MetadataBaker.cpp`
- `Source/Tests/Test_NetBuffer.cpp`
- `Source/Tests/Test_AngelScriptBuiltins.cpp`
- `Source/Tests/Test_AngelScriptEntityOps.cpp`
- `Source/Tests/Test_AngelScriptServerScriptMethods.cpp`

## Layer map

The scripting subsystem has four layers:

1. **Common runtime facade** — `Source/Common/ScriptSystem.h` / `.cpp` define the backend-agnostic `ScriptSystem`, `ScriptFuncDesc`, `ScriptFunc`, `FuncCallData`, `DataAccessor`, native call adapters, init functions, loop callbacks, and type maps.
2. **Backend implementations** — `Source/Scripting/AngelScript/` provides the AngelScript compiler/runtime and `Source/Scripting/Managed/` provides the Managed C# compiler/runtime bridge hosted on embedded Mono. `Source/Scripting/Native/` implements the optional C++20-module backend. Each backend has an independent build gate and backend index; more than one can be enabled together.
3. **Script-visible native methods** — `Source/Scripting/*ScriptMethods.cpp` files contain `///@ ExportMethod` functions grouped by runtime side and receiver type. Codegen reads these annotations and emits method descriptors/wrappers.
4. **Core library and game scripts** — `Source/Scripting/Managed/CoreScripts/*.cs` provides the reusable managed bridge library. High-level gameplay, GUI, and other project libraries belong to the embedding project for both languages; AngelScript no longer has an Engine-owned `CoreScripts` library. Projects select `.cs` and/or `.fos` sources through configuration and script/resource baking.

The engine owns the reusable bridge. The embedding project owns game scripts and chooses which features are enabled through project configuration, build presets, and `.fomain` inputs.

## `ScriptSystem`: backend-neutral dispatch

`ScriptSystem` is the C++ runtime facade used by client, server, mapper, tests, and script-aware tools. Its main jobs are:

- register one or more `ScriptSystemBackend` instances with `RegisterBackend()`;
- map C++ types to metadata descriptors with `MapScriptTypes()` and `MapEngineType()` / `MapEngineDictType()`;
- initialize modules with `InitModules()`;
- find and invoke global functions through `FindFunc()`, `CheckFunc()`, `CallFunc()`, and `CallAdminFunc()`;
- store `ScriptFuncDesc` entries from backends with `AddGlobalScriptFunc()`;
- run registered init functions and loop callbacks through `AddInitFunc()`, `AddLoopCallback()`, and `ProcessScriptEvents()`.

`ScriptFunc<TRet, Args...>` normalizes native arguments into `FuncCallData` and catches script exceptions so callers can continue after a failed script callback. It retains return-value cleanup state only for non-void return types; void callbacks have no return storage to clean up when delayed callbacks are moved or destroyed during entity teardown. `NativeDataProvider` and `NativeDataCaller` adapt C++ arrays, dictionaries, entities, callbacks, value types, and mutable references to the generic call representation.

This boundary is also where generated nullability checks are inserted. `NativeDataProvider::CheckArgNotNull()` and `CheckReturnNotNull()` are called by codegen-generated `MethodDesc::Call` lambdas, not only by the AngelScript adapter. See [Nullability.md](../../../Nullability.md) for the full contract.

The shared native script methods validate important integer arithmetic before using its result. `Game.DivRem` checks the quotient before computing or writing the remainder: zero divisors raise native `DivisionByZeroException`, and signed `min / -1` raises native `OverflowException`. `Game.RotateDirAngle` computes in 32 bits so the entire signed 16-bit step range normalizes correctly. Integer mouse deltas, sprite anchors, negative text extents, 2D critter bounds and offscreen rectangles use checked arithmetic. Offscreen rectangle checks run before consuming the active surface, so an arithmetic failure leaves it available for a subsequent valid presentation. Each backend retains its normal native-exception reporting path.

## AngelScript runtime path

`InitAngelScriptScripting()` in `Source/Scripting/AngelScript/AngelScriptScripting.cpp` prepares the AngelScript runtime, creates an `AngelScriptBackend`, registers it at `ScriptSystemBackend::ANGELSCRIPT_BACKEND_INDEX`, and loads binary scripts from resources.

`CompileAngelScript()` is the compiler-side entry point used by tools/tests. It creates a standalone `ScriptSystem`, registers metadata, compiles text script files, and returns bytecode.

`AngelScriptBackend` owns the concrete engine instance and module lifecycle:

- `RegisterMetadata()` binds engine metadata and registers C++/script-visible types.
- `BindRequiredStuff()` registers arrays, dictionaries, strings, math/value types, globals, entity wrappers, remote callers, reflection helpers, and backend helpers.
- `CompileTextScripts()` preprocesses script source, adds script sections to a module, resolves includes, builds the module, and serializes bytecode.
- `LoadBinaryScripts()` loads compiled bytecode from resources at runtime.
- `SetMessageCallback()` / `SendMessage()` route compiler/runtime diagnostics to the caller. AngelScript diagnostic locations keep the original script line but format only the source file name, not the full source path, so logs remain stable across local and CI workspaces.
- cleanup callbacks and post-cleanup callbacks release backend-owned resources in a controlled order.

AngelScript is therefore used in two modes: compile-time tooling mode and runtime mode. The same metadata and type registration code must remain compatible with both.

Runtime overrun diagnostics use `AngelScript.OverrunReportTime` as an independent threshold for two measurements. `Script execution overrun` reports wall time after subtracting the server synchronization context's accumulated entity-lock wait, while `Script lock wait overrun` reports the contention component itself. Both messages include execution, lock-wait, and total wall durations, so a compute-heavy function and a wait-heavy function stay separately searchable without losing the full latency picture. Non-server engines return zero lock wait. A value of zero still disables both diagnostics, and an attached debugger still suppresses them.

Managed entries use the matching `ManagedScript.OverrunReportTime` threshold and the same two message shapes. Both backends suppress these diagnostics while `BaseEngine::IsStartingUp()` is true. Every Engine starts in that state and calls `FinishStartingUp()` exactly once when it begins serving: the server at the end of `InitDoneJob`, the client at the end of `ClientEngine` construction, and Mapper at the end of `MapperEngine` construction because it continues initialization after the shared client constructor. There is no setter or transition back to start-up; a second finish is a duplicated start path and throws. One-time shader, font, GUI, model, or similar loading during construction is therefore not reported as a responsiveness failure before anything can be waiting on a frame.

A Managed entry during which the Mono collector stopped the script threads adds `, gc pause: <duration>` to its lines, and a summary carries the longest such pause. The value covers the collections that finished while the entry ran, on any thread. It belongs to the total time, not on top of it, and a collection during the entity-lock wait counts too, so the pause can exceed the execution time.

The first overrun of an entry is logged at once. Its repeats are counted and logged as one `Script overrun repeats: <entry> (repeats: <n> in <window>, execution overruns: <n>, lock wait overruns: <n>, execution: <max>, lock wait: <max>, total: <max>)` line when their window closes; a window starts at one minute and doubles after each summary of an entry that keeps overrunning, up to fifteen minutes, and a window without repeats returns the entry to immediate reporting. A summary carries the maxima of the repeats it counts, so the lines around an entry that overruns every frame stay readable.

The log tracks up to 256 distinct entries per Engine. Each minute it releases entries with no pending repeats. Additional entries are logged individually while the table is full. On normal shutdown the Engine writes pending summaries once, including elapsed whole seconds in each unfinished window. These log windows are independent of the client event buffer.

Profiling builds also expose Managed C# method and JIT zones through Mono. See [Managed C# diagnostics](../../how-to/scripting/managed-csharp.md#diagnostics-and-debugging) for the instrumentation contract and [Profiling](../../how-to/quality/profiling.md#managed-script-zones) for capture interpretation.

AngelScript assigns registered object type IDs lazily. Separate script contexts may request the same fresh type concurrently, so the vendored runtime reads and initializes `asCTypeInfo::typeId` under the engine reader/writer lock and refreshes the value after acquiring exclusive access. `AngelScriptTypeIdsAreLazilyAssignedAcrossThreads` drives 16 native workers over 128 new types through public `asITypeInfo::GetTypeId()` and requires one identical valid ID per type.

Native methods registered through generated `MethodDesc` descriptors are invoked through `ScriptGenericCall()`.
The unified `FuncCallData` slot for a mutable simple argument is the **address of the caller's variable** — the
value itself for primitives/enums/value types (`int32&`, `mpos&`, `string&`), the handle cell for object handles
(`Critter@&`). Every AngelScript-side producer follows this contract: `ScriptGenericCall()` (classifying by the
registration-time `MethodDesc`/`EntityEventDesc` argument descriptors — the same data that emitted the `&`/`@&`
declaration) and the `Invoke` family resolve mutable arguments through `asIScriptGeneric::GetArgAddress()` (the
pointer held on the stack), while ordinary input arguments use `GetAddressOfArg()`. Consumers rely on it
symmetrically:
`NativeDataCaller::ConvertArg`/`ReturnArg` read and write back through the slot, and the AngelScript-to-
AngelScript branch of `ScriptFuncCall()` (script-fired events with by-ref args, `Invoke` targeting a script
function) passes the slot straight to `asIScriptContext::SetArgAddress()`. Regression coverage:
`Test_AngelScriptCommonScriptMethods.cpp` (`TimePackingOperations`, `GameInvokeOperations/ByNameWithRefArgs`) and
`Test_AngelScriptEntityOps.cpp` (`AdvancedServerOperations/CustomEntityEventRefArgs`).

When `asEP_ALLOW_UNSAFE_REFERENCES` is enabled, AngelScript may defer releasing method receivers and
arguments until an expression reaches a safe point. Short-circuit boolean compilation processes the
left operand's deferred parameters after materializing its primitive `bool` result and before merging
the branch bytecode. Otherwise the right operand can reuse a temporary object slot and overwrite the
retained receiver without releasing it. `ScriptBuiltinsDeferredReceiverTemporaryIsReleased` covers
the property-accessor plus method-call form that exposed this during GUI shutdown.

### AngelScript backend shutdown

`~AngelScriptBackend()` tears the runtime down in a fixed order: stop the debugger endpoint, run the registered cleanup callbacks, reset the context manager, then call `asIScriptEngine::ShutDownAndRelease()` while script modules, object types, behaviours, and backend links are still intact. The AngelScript shutdown path calls every module's `CallExit()`, uninitializes global variables, runs repeated full GC passes until the live set is empty or no longer makes progress, discards modules, and reports any object that still cannot be destroyed. There is no fixed pass limit: script destructors may create another finite collectable graph that needs a subsequent pass. After the engine is released, the backend resets `_meta` / `_scriptSys` / `_engine` / `_entityMngr` and runs post-cleanup callbacks.

Global variables, delegates, script object handles, arrays, dictionaries, and GUI object graphs must be cleaned by module shutdown, destructors, `ReleaseAllHandles`, and the AngelScript GC. Embedding-project scripts should not add `Game.OnFinish` / `EngineCallback_Finish` cleanup just to silence shutdown diagnostics; if a graph survives shutdown, fix the owning native release/GC enumeration bug.

Entity deletion/unload clears the entity's own event callbacks and time events from `Entity::MarkAsDestroyed()`, so embedding-project scripts should not keep central per-entity unsubscribe / `StopTimeEvent` registries for ordinary entity lifetime. Entity mutators and event/time-event entry points assert or verify when called after `MarkAsDestroyed()`, making accidental attempts to repopulate a destroyed entity show their stack trace at the offending call. During `ServerEngine::Shutdown` / `ClientEngine::Shutdown`, the engine also runs `UnsubscribeAllEvents()` + `ClearAllTimeEvents()` on the global engine entity and all live entities before `DestroyAllEntities()`. Embedding-project scripts should not hand-maintain unsubscribe / global-clear / `StopTimeEvent` cleanup in their `Game.OnFinish` handler purely to keep the GC quiet — only genuinely functional teardown belongs there.

Destroyed entities are rejected at the script-to-native boundary too. `NativeDataCaller::ConvertArg` validates access first and then rejects a destroyed entity for every ordinary `///@ ExportMethod`. On the server, an uncovered destroyed handle therefore reports the actionable missing-cover fault; a still-covered handle that the caller destroyed and reused reports the destroyed-argument fault. The client has no cover validation and sees only the latter.

The sole opt-out is `///@ ExportMethod ... AllowDestroyedEntityArgs`, emitted as a compile-time call-policy flag. It exists for explicit synchronization primitives such as `Game.Sync`: a concurrent destroy can always happen between a script liveness check and the synchronization call, and these wrappers must return `false` rather than fail at argument conversion. The read-only coverage probe `Game.IsEntityLocked` is the one non-primitive export that carries the flag: it reports whether a retained destroyed handle is still covered, including a destroyer's held cover, so the managed `Sync.IsUnavailable` check can observe a raced destroy; it acquires no cover and changes no validation of other calls. Do not apply the flag to ordinary exports. `ServerEngineDestroyedEntityArgumentReportsMissingCoverFirst` and `SyncAcceptsDestroyedEntity` pin these contracts; the latter also checks the probe on a destroyed handle.

## Attributes, declarations, and metadata

`Source/Scripting/AngelScript/AngelScriptAttributes.cpp` parses engine-specific script attributes and declaration tags. Important contracts include:

- nullable `T?` suffix stripping and propagation into metadata;
- `///@ Event` declarations and matching `[[Event]]` handlers;
- `///@ RemoteCall` declarations, per-argument limits such as `[MaxCount N, Item.MaxBytes N]` whose values may name an integer setting, and matching `[[ServerRemoteCall]]` or `[[ClientRemoteCall]]` implementations;
- the separate `[[AdminRemoteCall]]` command entry point;
- module/init-function priorities;
- callback attribute validation rules;
- `[[InvokeEntry]]` for functions dispatched only by name through the global `Invoke(...)` helper. It blocks ordinary direct calls while still allowing a function reference for `NameOf(...)` registration.

These attributes are source-level contracts. AngelScript sees normalized declarations after preprocessing, while engine metadata and analyzers retain the higher-level FOnline-specific meaning.

The complete authoring and runtime model for `[[ModuleInit]]`, callback-only attributes, transitive `[[Async]]`, `Yield`, server `Game.Sync` / `Game.Lock`, state ownership, and callback teardown is in [Script Lifecycle and Concurrency](../../how-to/scripting/lifecycle-and-concurrency.md). Keep this page focused on subsystem composition and use that guide for lifecycle-sensitive script design.

## Entities and properties in scripts

`Source/Scripting/AngelScript/AngelScriptEntity.cpp` registers script object types for engine entities, singleton-like components, property accessors, entity event types, and method dispatch. It bridges generated metadata with AngelScript registration calls so script code can work with engine entities through script-visible names such as critters, items, maps, locations, players, prototypes, abstracts, statics, holders, and property-backed components.

Entity lifetime is still owned by the engine runtime:

- server scripts work against authoritative entities owned by `ServerEngine` and managers;
- client scripts work against view/client entities owned by `ClientEngine`;
- mapper scripts work against mapper-owned editor state;
- script handles must not be treated as persistence ownership.

Use [Entity Model](../entity-and-property-model/) for entity/property/prototype ownership and [Persistence](../persistence/) for database boundaries.

## Remote calls and event callbacks

`Source/Scripting/AngelScript/AngelScriptRemoteCalls.cpp` registers remote caller object types such as `RemoteCaller` and `CritterRemoteCaller`. Remote-call declarations are metadata-backed, and runtime handling is split by side:

- server-side command processing validates client-originated remote calls before invoking server script handlers;
- client-side runtime receives server-originated remote calls and dispatches client script handlers;
- admin remote calls use the `CallAdminFunc()` path and require the `AdminRemoteCall` attribute.

For an untrusted client-to-server call, author `MaxCount` as the largest legitimate count of each collection and `MaxBytes` as the largest legitimate serialized size of each string or ref-type value, prefixed with `Key.`, `Value.`, `Item.` or `Value.Item.` when it bounds each key, value or item. The server resolves the descriptor before body allocation, and native validation plus AngelScript decoding enforce each count before reserve or construction, including nested dictionary arrays. The server-wide `ServerNetwork.MaxRemoteCallPayloadSize` remains a separate hostile-input ceiling. See [Remote Calls](../../reference/scripting/remote-calls.md) for the declaration, baked-metadata, and compatibility contract.

Events and remote calls are intentionally separate concepts. Events describe engine/runtime lifecycle and gameplay notifications; remote calls describe network-addressable script entry points. Both rely on metadata signatures, nullability contracts, and generated descriptors.

The complete authoring, caller-surface, namespace, security, baked-catalog, and compatibility contract is in [Remote Calls](../../reference/scripting/remote-calls.md).

## Native script method exports

Native script APIs are grouped by file name:

- `Common*ScriptMethods.cpp` — APIs shared by multiple sides, including global helpers and ImGui wrappers.
- `Server*ScriptMethods.cpp` — authoritative server APIs for game creation, persistence, movement, entity mutation, and player/critter/map/item/location operations.
- `Client*ScriptMethods.cpp` — client/view APIs for UI, resources, rendering-facing map operations, visible critters/items, audio/video, input, and local state.
- `Mapper*ScriptMethods.cpp` — mapper/editor APIs for creating, moving, selecting, saving, and organizing map entities.

Each exported function is marked with `///@ ExportMethod` and normally starts with a side/type prefix such as `Server_Map_`, `Client_Game_`, `Common_ImGui_`, or `Mapper_Game_`. Codegen turns these declarations into script-visible method descriptors and backend call wrappers. Trailing C++ default parameters are preserved in metadata and restored in the AngelScript registration declarations, with C++ value-type defaults such as `fpos32 {}` normalized to script expressions such as `fpos()`. Prefer a single exported method with defaults over duplicate overloads that only append optional arguments. See [Script Methods Map](../../reference/script-api/method-ownership.md) for the per-file map and counts.

`///@ ExportMethod ReadOnly` marks a query that changes no state, such as `Critter.IsMoving` or `Map.TraceShootableLine`; codegen sets `MethodDesc::ReadOnly`, and a native script hook, which runs read-only, may call only such methods. The flag joins the compatibility hash like any other method flag.

For entity instance methods, the AngelScript dispatch layer validates the receiver before entering the native method body. `Entity_MethodCall` calls `CheckScriptEntityAccessAndNonDestroyed`, which checks server sync coverage and destroyed state for the `self` entity. Do not add an entry-only `ValidateEntityAccess(self)` or repeat the receiver check before ordinary receiver reads. Later in the body, validate entities only at real access/assert boundaries such as event dispatch or post-reentry continuation. When a covered entity must keep its own lock across a detach or reparent, use the cover-retaining, idempotent `EnsureEntitySynced(...)`; it retains existing caller cover — never releasing or parking on it — and cannot acquire an omitted dependency.

Managed C# dispatch likewise validates the entity receiver's access before either method ABI or event ABI enters native code. Event subscription validates its target as well. This makes an uncovered server receiver fail at the script boundary, before a `noexcept` property accessor could terminate the process; it does not acquire cover for the caller. See [Managed C# server synchronization](../../how-to/scripting/managed-csharp.md#server-entity-synchronization).

When adding a method, route it to the side that owns the state it mutates. For example, authoritative item creation belongs under server methods, while sprite/UI helpers belong under client/common frontend methods.

AngelScript stores a `bool` value in one byte of a four-byte VM stack slot, whose upper bytes may retain earlier data. The patched native-call marshalling paths for x64 GCC, x64 MSVC, and ARM64 zero the destination argument slot and copy only the value type's in-memory bytes. Native callees may therefore rely on an incoming `bool` register being normalized to `0` or `1`; `AngelScriptNativeCallNormalizesBoolArgument` in `Source/Tests/Test_AngelScriptAlignment.cpp` pins this ABI boundary.

`Gui::RegisterScreen` precaches each screen inside a try/catch, so one window that
cannot be built no longer costs the registrations behind it: the failing screen keeps
its creator, the rest register normally, and `Gui::VerifyScreensInitialized()` then
raises a single `verify` naming every window that failed. `Gui::IsScreenRegistered`
answers whether a creator is stored, and the `verify` in `CreateScreen` carries the
screen's enum name as context. Note what an AngelScript `catch` does not give you: it
binds no exception object, so `GetExceptionInfo()` reports the message of the exception
the current catch block is handling, and that context is reset only when the script
context is reprepared.

Text lookup follows the same side ownership. Client/mapper scripts can retrieve
strings and change language; server scripts expose only text presence and
variant counts. The complete behavioral contract and missing-data semantics are
in [Text and Localization](../../how-to/content/text-and-localization.md).

Client render helpers such as `Game.DrawSprite`, `Game.DrawSpritePattern`, and `Game.DrawSpriteRegion` are valid only during render-facing script callbacks (`RenderIface` / GUI draw callbacks). `Game.DrawSpriteRegion(sprId, uv0, uv1, pos, size, color)` draws a normalized `[0, 1]` sub-rectangle of the sprite's original logical image into a destination rectangle; polygon-cropped atlas frames are remapped through their source offset and transparent cropped margins remain transparent in the destination. `Game.DrawSpritePattern` follows the same logical-image contract for every complete or partial tile. Region drawing is intended for reusable GUI composition such as script-side 9-slice panels, and returns `false` when the sprite cannot provide atlas-region drawing.

## Backend parity and ownership

The backend-neutral metadata and native export surface is shared, but language syntax and runtime mechanics are not interchangeable:

| Contract | AngelScript | Managed C# |
|---|---|---|
| Enablement | `FO_ANGELSCRIPT_SCRIPTING` | `FO_MANAGED_SCRIPTING` |
| Document migrations | `Rename`/`Transform`/`Remove`, attributed global `bool` callbacks, `T&inout`, `const DatabaseDocument&inout` | the same shared rules, static attributed `bool` callbacks, `ref T`, `DatabaseDocument` |
| Project source | project-owned `.fos` modules | project-owned `.cs` modules |
| Compile artifact | baked AngelScript bytecode | target assemblies plus generated `.gen.cs`, `.gen.csproj`, and `.gen.sln` |
| Initialization | `[[ModuleInit]] void` | `[ModuleInit]` static `void` or `Task` |
| Suspension | transitive `[[Async]]` and `Game.Yield` | `Task`, `await`, and `ScriptTask.Delay` on the backend synchronization context |
| Synchronization proof | runtime cover operations and AngelScript attribute validation | `[RequiresCover]`, `[ProvidesCover]`, `[PreservesCover]`, `CoverReach`, runtime checks, and Roslyn `FOSYNC` diagnostics |
| Runtime ownership | AngelScript engine, modules, contexts, and GC | one process-wide Mono runtime plus backend-scoped load contexts, scheduler queues, handles, and managed GC roots |
| Native interop | registered AngelScript calls and VM contexts | one generated indexed ABI for scalar/value hot paths plus boxed fallback for complex values |

Managed C# is not a renamed version of the removed experimental `Source/Scripting/Mono/` path. It is a complete backend with its own baker, generated bindings, load-context host, analyzers, runtime payload, and platform wiring. See [Managed C# Scripting](../../how-to/scripting/managed-csharp.md) for its full contract. Native scripting is an optional compile-in C++20-module backend.

The Managed hot path is bound once from a shared `ManagedInteropAbi` manifest.
Methods, events, settings, and inner-entity operations use dense ids and packed
frames; entity-like arguments occupy nullable pointer slots, while plain fixed
values are copied by layout. Callback adapters, wrapper factories, reflection
lookups, and list factories are prepared at bind time. Complex strings and
collections retain the boxed path. Event subscriptions are owned by the native
entity, so an equal subscription is idempotent and can be removed through a
different wrapper for the same entity.

## Core script ownership

The Engine-owned script-side library now lives under `Source/Scripting/Managed/CoreScripts/` and contains the managed native bridge, attributes, initialization, invocation, remote-call, synchronization, async, verification, item-holder, enum, and value-type helpers required by the backend. It is infrastructure, not game policy.

Its `[TemporaryCompat("Id", "YYYY-MM-DD")]` attribute marks managed old-build or old-data handling under the same [dated removal gate](../../reference/native/essentials.md#temporary-compatibility) as native `FO_TEMPORARY_COMPAT`.

The former Engine-owned AngelScript high-level library was removed. An embedding project that uses AngelScript owns its `.fos` helpers, GUI implementation, module order, and gameplay modules. Do not copy project GUI or gameplay contracts back into reusable Engine documentation.

## Build and baking flow

`BuildTools/cmake/stages/ScriptsAndBaking.cmake` wires script compilation into the project build:

- `FO_ANGELSCRIPT_SCRIPTING` enables the `CompileAngelScript` command target.
- The target runs the project AS compiler app (`${FO_DEV_NAME}_ASCompiler`) with the main config arguments.
- `CompileAngelScript` depends on `ForceCodeGeneration`, so script-visible generated metadata is current before compilation.
- `FO_MANAGED_SCRIPTING` creates the standalone `${FO_DEV_NAME}_ManagedScriptBaker`, `CompileManagedScripts`, `SetupManagedRuntime`, and `PrepareManagedRuntimePayload` integration. `CompileManagedScripts` depends on `ForceCodeGeneration` and compiles every configured resource-pack/target assembly from `ManagedScriptSourceDirs`, `ManagedScriptExtraSources`, references, and analyzers.
- `BakeResources` and `ForceBakeResources` also depend on code generation and run the project baker app.

Script compilation and resource baking are adjacent but not identical. Script compilation produces bytecode/runtime inputs; baking packages resources and metadata for runtime consumption. See [Baking Pipeline](../content-pipeline/baking.md) for resource baking.

## Managed and native scripting roots

`Source/Scripting/Managed/` is the implemented C# backend; its complete operational contract is in [Managed C# Scripting](../../how-to/scripting/managed-csharp.md). The obsolete `Source/Scripting/Mono/`, `FO_MONO_SCRIPTING`, `CompileMonoScripts`, and `BuildTools/compile-mono-scripts.py` interfaces no longer exist.

`Source/Scripting/Native/` implements the optional C++20-module backend under `FO_NATIVE_SCRIPTING` on the Managed model: the baker compiles project modules into one library per role, and the engine loads that library instead of containing the scripts.

- **Boundary.** `Sdk/NativeScriptAbi.h` is a standalone C header: the host function table `FONativeScriptHostApi`, the library description `FONativeScriptModuleInfo` and the entry point `FONativeScriptGetModuleInfo`. Values cross it in the remote-call wire format, entities as reference-counted handles. A library never includes an engine header or depends on an engine layout. `FO_NATIVE_SCRIPT_ABI_VERSION` is hashed into `FO_COMPATIBILITY_VERSION`.
- **Values.** Encoded value lists use the remote-call wire format: little-endian primitives, `bool` as one byte, enums as their underlying integer, `hstring` as a `uint64` hash, strings as an `int32` length plus bytes, value types as their fields in declaration order, arrays as an `int32` count plus elements and dictionaries as an `int32` count plus key/value pairs. Entities, prototypes and fixed-type references travel as `uint64` entity handles inside calls and as name hashes inside properties; script functions travel as `uint64` descriptor handles; objects of engine RefTypes travel as `uint64` object handles. An entity or object handle the host writes into a result sink carries a reference the library adopts; one in callback arguments is borrowed for the duration of the callback. A scalar property the manifest marks plain (a number, `bool`, enum, `hstring` or prototype or fixed-type name) skips the encoding: `GetPlainProperty` and `SetPlainProperty` copy its stored bytes into or out of a library variable, and the generated accessors take that path. Inline storage on both sides keeps the values of an ordinary call off the heap: the SDK writers and result sinks hold up to 128 bytes, the host keeps the scalars and entity handles of a call in fixed slots.
- **Manifest.** `BuildNativeScriptManifest(meta, role)` lists in deterministic order the entities, properties, methods, events, remote calls, settings, enums and value types a role library can reach, and hashes their names and signatures. Every member, a remote call included, is named across the boundary by its index in the manifest. Fixed types follow the entity types with read-only properties; their entries and the prototypes of entity types are found through `GetProto` and `GetProtos`. Holder entries name the inner entities an entity holds, which `GetInnerEntities`, `GetInnerEntity` and, on the server, `CreateInnerEntity` reach. A property is writable only when it is mutable, so the identifiers of a holder entry and the holder link of a custom entity stay with the engine. Script-declared and engine settings alike are read-only configuration. The Baker role carries only enums and value types, because the baker has no `BaseEngine`.
- **Library side.** `Sdk/NativeScriptSdk.h` depends only on the standard library and implements value encoding, entity references, events, script functions, remote calls and the module context. `NativeScriptHost` serves the table on the engine side through `NativeScriptValues`. The generated `Settings` class has getters only; a typed getter parses the configuration text of its setting once per engine.
- **Generated API.** `NativeApi` names every member of its manifest, or the bake fails. `NativeApi::Entity` keeps only its identity queries `GetId`, `GetName`, `GetProtoId`, `GetTypeName`, `IsDestroying` and `IsDestroyed`; reference plumbing lives in `Detail::EntityAccess`. Methods and events keep their engine names. A property accessor whose name an identity query, a method or an event of its class already uses takes the `Property` suffix, so `Critter::SetDir()` stays the engine method and `SetDirProperty()` writes the property. A component marker reads as `Has<Component>()`, and the members of a component as `Get<Component>_<Property>()`. The engine vector types `ipos`, `ipos16`, `ipos8`, `isize`, `fpos` and `fsize`, and the time types `timespan`, `nanotime` and `synctime`, carry the arithmetic of their engine counterparts; `ToTimespan()` and `ToDuration()` convert to and from `std::chrono`. `std::hash` covers `HString` and entity wrappers, which hash by the entity as their equality compares them.
- **Property callbacks.** While the library initializes, `ModuleContext::SetPropertyGetter<Prop>(fn)`, `AddPropertySetter<Prop>(fn)` and `AddPropertyPostSetter<Prop>(fn)` add engine property callbacks through the host functions of the same names; the engine keeps these callbacks without synchronization, so the host refuses them later. The generated tag `<Owner>Props::<Property>` names a property of an entity type with its owner, value type and manifest identifier; fixed types and component markers have none. A getter computes a virtual property that has no getter yet on every read, a setter receives the entity and the incoming value by reference and may change it before the store, and a post-setter runs after the store. An engine property accepts post-setters only, as for the other backends. A callback runs inside the property access that triggers it.
- **Mutable event arguments.** A mutable event argument is a non-const reference in the generated event type, such as `GlobalEvent<int32_t, std::string&>`. A library handler changes it in place, and its callback result carries the changed values after the chain result, which the host writes into the variables of the firing code. `FireEvent` writes the mutable arguments back as the handlers of every backend left them, so `Fire` of a library reads them into its referenced variables.
- **RefType objects.** The manifest lists the reference-counted engine RefTypes (`NativeScriptManifestRefType`) and adds their methods to the method list. The generated class of a RefType derives from `NativeApi::RefObject`, which holds a reference through `AddRefObjectRef` and `ReleaseRefObjectRef`, and calls its methods through `CallRefObjectMethod`; a field comes out as `Get<Field>()` and `Set<Field>(value)`, and a RefType with a factory gets `ModuleContext::Create<Type>()` through `CreateRefObject`. An object travels only as a single argument or result: arrays, dictionaries, mutable arguments, properties, remote calls and the result of a library function refuse it, because none of them would own the reference. A `PassOwnership` result hands over the reference the engine created; any other result and every object in callback arguments gets its own reference.
- **Script RefType values.** A script RefType with fields, which the engine keeps in a `DynamicRefTypeInstance`, crosses as a copy: its fields in registrar order, each in the encoding of a property of its type, so a nested RefType is its own fields again, and a null instance goes out with default fields. The manifest lists the script RefTypes whose fields all cross (`NativeScriptManifest::ValueRefTypes`, sorted by name, fields and their types in the hash), and the generated API gets a struct for each, nested types first, with its fields, `==` and the `EncodeValue`/`DecodeValue` pair. Such a value travels alone or in arrays and dictionaries through calls, events, script functions, properties and remote calls; a mutable argument and the result of a library function refuse it, because the copy would have to replace an instance another backend owns. The remote-call wire keeps a RefType as its serialized raw data, so the host re-encodes the arguments of a remote call that carries one on the way out and in, and a call without one passes through unchanged. Shared value code lives in `NativeScriptPropertyCodec`.
- **Callbacks.** Events, script functions, property callbacks and inbound remote calls of a library run as script entries: the engine runs each through `BaseEngine::RunScriptContext()`, which gives it a nested synchronization context on a server, under a `Script` trace zone, and reports an execution or entity-lock wait overrun of `NativeScript.OverrunReportTime` as `native <kind> <name>`, as the other backends report theirs. A failing inbound handler goes to `BaseEngine::ReportRemoteCallHandlerFault()`, so a server logs it and keeps running, and a client reports it. Callbacks run on whichever engine thread fires them; state they share is synchronized by the module.
- **Module state.** One library serves every engine of its process, such as several in-process test engines, so state belongs to an engine rather than to globals: `ModuleContext::GetModuleState<T>()` returns one `T` per engine, created on first use and released at engine shutdown after the script functions. `ModuleContext::Hash()` registers its string with the resolver of that engine, so hashed constants are made through the context of each engine. A function made by `MakeScriptFunc` lives while a `ScriptFunc` copy of it does: the last copy returns it through `ReleaseScriptFunc`, and an engine that keeps it, as a timer or a module initializer does, holds its own share and runs it until it lets go. An invocation holds its own `ScriptFunc` copy through result decoding, so the callback can clear its last stored copy safely. A function made by `MakeGlobalScriptFunc` stays registered until engine shutdown. `ScriptFunc` copies, like entity wrappers, live in locals, captures and module states, never in static storage.
- **Initialization.** A library initializes after the other backends have loaded and before the engine runs the module initializers. While it initializes, `ModuleContext::AddInitFunc(name, priority, fn)` adds `fn` to them in ascending priority; the Managed `Initialize` of each assembly, which runs its `[ModuleInit]` methods, takes priority 0, so a negative priority runs before it and a positive one after. The host refuses an initializer added later, which would never run, and one with arguments or a result.
- **Gameplay hooks.** A Server library may own the gameplay hooks of `ServerEngine::Hooks` that its role lists in the hook catalog (`GetNativeScriptHooks()`, `FO_NATIVE_HOOK_*` in the ABI): critter and item visibility on a map and in a map view. While it initializes, the generated `ModuleContext::Set<Name>Hook(fn)` claims one through `SetHook`; a hook has one owner, a second claim or one of another role fails, and after initialization the server installs the claimed hooks and seals the table before the module initializers run. The engine calls a hook on hot paths with typed arguments (`FONativeHookArgs`: up to four entities it lends for the call without a reference, and plain integers such as a hex) and receives a 64-bit result, so a call encodes nothing. The `fn` receives `const` entity references valid until it returns; a copy keeps its own reference. A hook only reads: inside it the host refuses every write, entity creation, event, remote call and script function, and any method not exported as `ReadOnly`. `NativeApi::Geometry` gives the hex or square distance and direction angles of the engine build, so a rule computes them without host calls, and `NativeApi::ReadProperties<Props...>(entity)` reads several plain properties of one entity in one host call (`GetPlainProperties`, packed in tag order). Reads of the lent entities skip the per-read access check, because the engine covers them for the whole call.
- **Baker.** `NativeScriptBaker` (order 3, after Metadata) collects the `*.cppm` and `*.ixx` files of its pack, which may be the Managed script pack because a build without the backend skips the baker, in whatever folders they lie. From the baked metadata of each role it generates `<Role>/NativeApi.cppm` (module `NativeApi`), `<Role>/NativeScriptEntry.cpp` and one `CMakeLists.txt`, builds the libraries with the toolchain and warning level of the engine build, treating every warning as an error like the Managed build, and writes `NativeScripts/NativeScripts-<role>/<Pack>.<Role>.<Target>.<dll|so|dylib>`, where `<Target>` is the `<Platform>-<Arch>` of the baker build as packages name it, such as `Windows-win64`, `Windows-win32` or `Linux-x64`. Every configuration of the generated project leaves symbols for the library, a PDB with MSVC and a GNU build id elsewhere; the PDB of a Windows client library goes to `NativeScripts/ClientSymbols-server/`, which packaging keeps out of every resource pack and files into the `ClientSymbols` of the server package. The generated project resolves module and SDK paths against `FO_NATIVE_SCRIPT_SOURCE_DIR`, by default the root of the baked project, so a build of the project moved to another host sets it to the checkout of the sources; a shared library is named after `FO_NATIVE_SCRIPT_TARGET`, derived from the compiler target unless given. An engine build whose generator cannot build C++ modules, such as Unix Makefiles or NMake Makefiles, hands the libraries to Ninja with the same compiler. The `NativeScript` settings group overrides the CMake command, configure arguments, configuration and directories. Beside the sources of each role the baker writes its inputs key, `<Role>/NativeScriptInputs.txt`: a hash of the generated API and entry, the module texts by module name and the SDK texts by file name, with line endings normalized and without paths or the toolchain. With `NativeScript.PrebuiltDir` set, a stale role whose library in that directory, laid out as `native-scripts-build` stages it, has the same key in `<library>.inputs` takes that library instead of building, and any other role builds. A module `<Stem>.cppm` exports `void <Stem>Init(NativeApi::ModuleContext&)` on one line, and the library of each role compiles it with the role macro `SERVER`, `CLIENT`, `MAPPER` or `BAKER` defined to 1, as the Managed baker defines its role symbols. A module joins every role for which its initializer line is active: the baker evaluates the enclosing `#if`, `#ifdef`, `#ifndef`, `#elif` and `#else` conditions knowing only the role macros, so an initializer outside any condition joins Server, Client and Mapper, while the Baker library takes only an initializer under a condition that names `BAKER`. An initializer under a condition on any other macro, a module whose initializer is active for no role, a `#define` or `#undef` of a role macro and an unbalanced conditional fail the bake; other macros may still guard the rest of the code. Initializers of a role run in module name order. A runtime role gets a library only for modules active in it, so code of one side never makes another side carry or require a library; the client metadata version hashes each client module with the lines of inactive branches removed and all lines of the enclosing directives retained, so a change in a server branch does not outdate a statically linked client; the metadata of each runtime target records the library of a built role in the `NativeScript` section.
- **Loading.** Server, Client and Mapper call `InitNativeScripting` after the other backends; the baker loads its Baker library once the order-3 pass is done. The loader selects its target and ignores leftover bundled or linked libraries for runtime roles absent from metadata. It checks the descriptor size and ABI before reading any version or role strings. A role whose metadata records a library fails to start without it, so a library lost between the bake and the process never leaves the role silently without its scripts; a role without one runs no native scripts, and a build without the backend refuses resources that need a library. The library is copied into `<cache>/NativeScripts/<content hash>/` so a running process never blocks the next bake, then loaded with `platform::load_module` and never unloaded. An engine recreated in the process with the same library content therefore reuses the loaded module and starts a fresh module state in it, while every distinct content loaded stays mapped until the process exits. `NativeScriptBackend::Start` refuses another ABI version, compatibility version, role, manifest hash or bake, the metadata version the library was generated in, before any module code runs.
- **Statically linked roles.** `FO_NATIVE_SCRIPTING_STATIC_ROLES` lists the roles (`Client`, `Server`, `Mapper`) whose libraries from the generated project link into the executables of that role instead of loading from the resources; Web, iOS and Android load no libraries, so `Client` is forced there. `FO_NATIVE_SCRIPTS_GENERATED_DIR` names that project, by default `GeneratedSource/NativeScripts` of the build; its modules compile from the checkout the build configures, so a project exported from a bake on another host links as well. Bake first, then build the executables; on Linux BuildTools configures such a build with Ninja Multi-Config, because Unix Makefiles cannot build C++ modules. A role library joins only the applications of its role: client hosts, client runtime modules and their headless variants, servers, the mapper. Two `NativeApi` modules cannot share one executable, so every other role a process hosts (the embedded clients of a server, the client of the mapper, unit tests) loads its library from the resources, and the baker always loads its own. Module initializers keep default visibility, and a Linux executable exports those of the role it links, so a Linux library links with `-Bsymbolic` and binds its references to its own definitions. Each application compiles `Source/Applications/NativeScriptLinkedLibrary.cpp`, whose `GetLinkedNativeScriptLibrary` hands the linked entry to `InitNativeScripting`. A generated project without modules for a role defines no library of it, and that role then runs no native scripts. The same compatibility checks apply: an executable without the library its resources need fails to start, and a linked library from another bake fails like a stale baked one, so a rebake needs a rebuild of these executables. Server and Mapper modules stay out of the metadata version, so build a linking server or mapper from the generated project of the same bake. A named `FO_NATIVE_SCRIPTS_GENERATED_DIR` without a generated project fails the configuration. A binary that links a role records it in `<target>.native-scripts` beside itself, and packaging leaves the baked library of that role out of its package and out of the client payloads under `PlatformBinaries`. The text of `Common` and `Client` modules joins the metadata version, so the handshake marks a client whose linked library comes from another bake than the server metadata as outdated (`IsNativeScriptLibraryOutdated`): a desktop client replaces its runtime module through the updater, Web asks the player to reload the page, Android and iOS to update the app.
- **Other targets.** A package that loads libraries on a target other than the bake host builds them from the generated project of that bake: `buildtools.py native-scripts-export` copies its sources, `native-scripts-build <platform>` compiles the runtime role libraries with the toolchain of that platform on its host, and `native-scripts-install` adds them to the baked output and its resource usage manifest before packaging ([BuildTools](../../../../BuildTools/README.md#native-script-libraries-of-other-targets)). A library rebuilt in this way carries the manifest hash and metadata version of the bake, so it loads like the baked one. `native-scripts-build --sanitizer address|undefined` instruments the libraries for a server built with that sanitizer, so a sanitizer run covers module code as well.

Native and language backends share event and global-function registries. A remote handler registered as `Fallback` can be claimed with `BaseEngine::RemoteCallHandlerMode::OverrideFallback`; a second authoritative claim fails. A remote call declared in a native module belongs to the library of the receiving role: `NativeScriptBackend::Start` refuses a Server or Client library that leaves such an inbound call without a handler, and the Managed backend refuses an attributed method for it ([Remote Calls](../../reference/scripting/remote-calls.md#native-module-binding-contract)). Native modules declare metadata with the unqualified script tags, which the Metadata baker reads from `.cppm` and `.ixx` sources like any script source; `Export*` stays reserved for engine sources.

Script libraries need CMake 3.28+ and supported named-module scanning: MSVC with Visual Studio, Clang with Ninja, or GCC 14+ with Ninja. The baker's own configure step checks the toolchain of a shared library; the engine configure checks it for statically linked roles. A Ninja build with MSVC runs the baker in the same developer environment as the build, or names its own arguments in `NativeScript.ConfigureArgs`. Engine-owned `Test_NativeScripting.cpp` covers the manifest, the generator, the SDK against the host in-process and the refusal of incompatible libraries. The embedding project owns gameplay interop acceptance.

## Tests to inspect

Script behavior is covered by focused tests:

- `Source/Tests/Test_AngelScriptAttributes.cpp` — attribute parsing, nullable suffix handling, events, remote calls, and callback rules.
- `Source/Tests/Test_AngelScriptBaker.cpp` — AngelScript bytecode/resource baking path.
- `Source/Tests/Test_AngelScriptBytecode.cpp` — bytecode compilation/loading behavior.
- `Source/Tests/Test_AngelScriptCall.cpp` — native/script call ABI and object-return lifetime.
- `Source/Tests/Test_ManagedScriptBaker.cpp` — generated C# API and indexed ABI, packed frames/adapters, project/assembly construction, attributes, values, properties, remotes, and diagnostics.
- `Source/Scripting/Managed/Tests/` — managed core-library bootstrap and generated-API fixtures.
- `Source/Scripting/Managed/Analyzers/Tests/` — synchronization-cover analyzer diagnostics.
- `Source/Tests/Test_ManagedScriptRuntime.cpp` — real server/client/mapper assemblies, module initialization, events, native call marshalling, exceptions and per-engine isolation.
- `Source/Tests/Test_ClientDataValidation.cpp` and `Test_NetBuffer.cpp` — inbound remote-call payload validation and framing.
- `Source/Tests/Test_AngelScriptCommonScriptMethods.cpp` — common exported methods.
- `Source/Tests/Test_EntityLifecycle.cpp` and `Test_EntitySync.cpp` — lifecycle and server synchronization boundaries.
- `Source/Tests/Test_MetadataBaker.cpp` — baked event and remote-call metadata grammar.
- `Source/Tests/Test_AngelScriptServerScriptMethods.cpp` — server exported methods.
- `Source/Tests/Test_AngelScriptBuiltins.cpp` — built-in script helpers/types.
- `Source/Tests/Test_AngelScriptEntityOps.cpp` — script/entity interactions.

Use these tests as executable documentation when changing script registration, generated wrappers, method signatures, nullability, event declarations, or remote-call dispatch.

## Change routing

- Backend-neutral call ABI: `Source/Common/ScriptSystem.*`.
- AngelScript compiler/runtime lifecycle: `Source/Scripting/AngelScript/AngelScriptScripting.*` and `AngelScriptBackend.*`.
- Managed compiler/runtime/lifecycle: `Source/Tools/ManagedScriptBaker.*`, `Source/Scripting/Managed/`, and [Managed C# Scripting](../../how-to/scripting/managed-csharp.md).
- Script module construction, source conventions, formatting, generated-file ownership, and refactoring gates: [AngelScript Style and Refactoring](../../how-to/scripting/style-and-refactoring.md).
- Attribute syntax and nullable preprocessing: `Source/Scripting/AngelScript/AngelScriptAttributes.*` and [Nullability.md](../../../Nullability.md).
- Script entity/property registration: `Source/Scripting/AngelScript/AngelScriptEntity.*` plus [Entity Model](../entity-and-property-model/).
- Remote caller registration/dispatch support: `Source/Scripting/AngelScript/AngelScriptRemoteCalls.*`, [Remote Calls](../../reference/scripting/remote-calls.md), and [Networking](../authority-and-networking/).
- Reflection helpers: `Source/Scripting/AngelScript/AngelScriptReflection.*`.
- Native exported methods: `Source/Scripting/*ScriptMethods.cpp` and [Script Methods Map](../../reference/script-api/method-ownership.md).
- Build target wiring: `BuildTools/cmake/stages/ScriptsAndBaking.cmake` and [BuildTools Pipeline](../../reference/cmake-and-buildtools/pipeline.md).
- Generated metadata/codegen: [GeneratedApiAndMetadata.md](../../reference/metadata/index.md).

## Validation checklist

1. If signatures or annotations changed, regenerate code and inspect generated metadata/wrapper diffs.
2. Compile every enabled backend: `CompileAngelScript` for AngelScript and `CompileManagedScripts` for Managed C#.
3. Run the smallest affected script tests. For AngelScript start with `Test_AngelScriptAttributes`, `Test_AngelScriptBaker`, and `Test_AngelScriptCall`; for Managed C# start with `Test_ManagedScriptBaker`, managed core/analyzer tests, and affected `BuildTools/tests/test_managed_*.py`. Run shared method/entity tests for backend-neutral changes.
4. For nullable changes, run the nullability analyzers described in [Nullability.md](../../../Nullability.md).
5. For server/client/mapper method changes, validate the owning runtime path; do not rely only on compilation.
6. Update [Script Methods Map](../../reference/script-api/method-ownership.md) when exported method files are added, removed, or materially regrouped.
