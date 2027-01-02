---
layout: default
title: Managed C# Scripting
locale: en
document_id: managed-csharp-scripting
permalink: /Docs/en/how-to/scripting/managed-csharp.html
---

# Managed C# Scripting

> Engine-owned Managed C# guide; game modules and policy belong to the embedding project.

## Contract status

Managed C# embeds Mono and compiles scripts with the configured .NET SDK for server, client, Mapper, bakers and tests. It shares backend-neutral metadata with AngelScript and with the optional [Native C++ Scripting](native-cpp.md) backend, which can add C++20 modules beside the C# scripts.

An embedding project selects its scripting backend at configure time. Enable `FO_MANAGED_SCRIPTING` and disable `FO_ANGELSCRIPT_SCRIPTING` when the project is fully managed. Do not enable a backend merely because its source directory exists; the project configuration, resource packs, generated metadata, script sources, packages, and tests must agree.

Use this guide beside:

- [Scripting Runtime](../../explanation/scripting-runtime/) for the backend-neutral facade and the AngelScript comparison;
- [Script Lifecycle and Concurrency](lifecycle-and-concurrency.md) for lifecycle rules shared by every backend;
- [Remote Calls](../../reference/scripting/remote-calls.md) for the wire contract;
- [Generated API and Metadata](../../reference/metadata/) for the source-to-generated dependency graph;
- [Packaging](../release/packaging.md) and [Client Updater](../../explanation/runtime/client-updater.md) for delivery.

## Ownership and source layout

The Engine owns:

- `Source/Scripting/Managed/ManagedRuntime.*`: process-wide Mono startup and native-thread attachment;
- `ManagedScriptBackend.*`: one backend instance, assembly load context, marshalling, callbacks, events, remote calls, exceptions, and shutdown;
- `ManagedPInvokeTable.*` plus `BuildTools/generate_pinvoke_table.py`: native interop shim registration;
- `CoreScripts/*.cs`: the reusable `FOnline` namespace, attributes, synchronization helpers, async scheduler, invocation bridge, remote-call bridge, verification, and value-type helpers;
- `ManagedHost/ManagedLoadContextHost.cs`: per-backend assembly isolation;
- `Analyzers/FOnline.Analyzers.csproj`: compile-time entity-cover analysis;
- `Source/Tools/ManagedScriptBaker.*`: generated project/API and assembly production.

Projects own game scripts/namespaces, custom attributes/registrars, high-level libraries (including GUI), pack selection, analyzers, tests and release qualification. The former AngelScript high-level CoreScripts library is project-owned; do not reintroduce it into Engine as C#.

## Configure the backend

`FO_MANAGED_SCRIPTING` enables the runtime, backend, baker, CoreScripts tests and application wiring. It is independent of `FO_NATIVE_SCRIPTING` and `FO_ANGELSCRIPT_SCRIPTING`. A project normally ships one language backend and may add native modules beside it; a gradual port or cross-backend tests enable both language backends.

The settings of the `ManagedScript` group define the generated project. The `Script` group holds the switches of the running scripts:

| Setting | Contract |
| --- | --- |
| `ManagedScript.ProjectName` | Base name for the generated solution and project. |
| `ManagedScript.MsBuild` | Command used to build the generated project. |
| `ManagedScript.Dirs` | Source roots scanned for top-level `.cs` files; normally Engine CoreScripts plus project scripts. |
| `ManagedScript.GeneratedDir` | Optional generated-project directory; empty selects the build tree's `GeneratedSource/Managed`. |
| `ManagedScript.ExtraSources` | Additional `target,path` inputs. The target is `Server`, `Client`, `Mapper`, or `*` for all three; an entry of another form stops the bake. |
| `ManagedScript.ExtraReferences` | Additional `target,reference` inputs with the same targets. |
| `ManagedScript.Analyzers` | Roslyn analyzer projects included in the generated build. |
| `ManagedScript.AnalyzerPackages` | Roslyn analyzer NuGet packages as exact `name,version` pairs. |
| `ManagedScript.AdditionalFiles` | Analyzer configuration files exposed through MSBuild `AdditionalFiles`. |
| `ManagedScript.AnalysisLevel` / `AnalysisMode` | Optional SDK analysis-level and analysis-mode overrides. |
| `ManagedScript.DisableAnalyzers` | `False` by default. `True` emits `RunAnalyzers=false` into the script project, so no Roslyn analyzer runs and diagnostics are not gated; it trades that gate for build time and never reaches the managed host. Flipping it regenerates the project and recompiles the scripts. |
| `ManagedScript.DataSectionStringLength` | `0` by default, which keeps every string literal in the user string heap. A positive value moves literals longer than that many characters to the data section; see [string literals and the heap limit](#string-literals-and-the-heap-limit). Changing it regenerates the project and recompiles the scripts. |
| `ManagedScript.PatchPointWeaver` | Optional path to the Engine patch-point weaver project. When set, server/client script methods are woven during compilation; Mapper methods are not. |
| `Script.ManagedServerPatchesEnabled` / `Script.ManagedClientPatchesEnabled` | Per-side runtime permission to apply patches; both default to `false`. Each client reads its own switch. Weaving cost is independent of these switches. |
| `Script.ManagedDeepTrackEntityWrappers` | Opt-in shutdown diagnostics that name still-live entity wrappers; ordinary live-wrapper counting is always enabled. |

`Managed` packs include Engine `CoreScripts`, game sources and their `///@` metadata. Assembly, target, pack and metadata selections form one contract; a loose project with different inputs cannot validate it.

## Generated project and assemblies

`ManagedScriptBaker` writes target APIs, one SDK-style project and a solution under the configured generated directory. Files carry `.gen`, a generated banner and a nullable directive; stale files are removed. Do not edit/commit outputs unless the project explicitly treats them as authored inputs.

The generated project enables nullable analysis, warnings as errors, Engine code style, configured analyzers, and the sources/references selected for each assembly and runtime target. API generation covers:

- Engine settings that reach the target, enums, value types, entities, prototypes, fixed types, and dynamic ref types;
- scalar, array, list, dictionary, and supported dict-of-list property forms;
- methods, overload identities, mutable arguments, callback delegates, and events;
- remote-call sender facades and inbound handler registration;
- native ref-type wrappers with explicit reference management where a borrow outlives the call.

Unsupported types/members fail baking with `ManagedScriptBakerException`, before gameplay.

`Domain.Name` generates `Settings.Domain.Name`; keys such as `Android.GradleDependency.Sample` add nested classes with read-only leaves. Runtime keys stay unchanged. Empty segments or escaped C# name collisions fail baking; identical keys emit once.

### Compiler checks

Generated script projects always set `Nullable=enable`, `CheckForOverflowUnderflow=true`,
`TreatWarningsAsErrors=true` and `EnforceCodeStyleInBuild=true`. The managed host and Engine-owned
C# projects also enable overflow checking. Optional analysis-level, analysis-mode, analyzer and
additional-file settings extend the script project's baseline.

Integer arithmetic and numeric narrowing outside the destination range throw `OverflowException`.
The runtime compiler uses the same checked default for fragments and live patches. Keep `unchecked`
local to expressions whose intended contract is wrapping or bit truncation, such as a hash or a
packed RGBA bit pattern. The `ucolor` constructor packs masked bytes directly in unsigned arithmetic,
preserving the low byte of each component. Floating-point arithmetic still follows IEEE 754 and may
produce NaN or infinity; validate finiteness at the relevant invariant boundary.

Each role has one assembly: `<Pack>.Server.dll`, `<Pack>.Client.dll` and `<Pack>.Mapper.dll`. All of them target `net10.0`, the framework of the bundled runtime. MSBuild intermediates live in `Assemblies/<Target>Assemblies/`; published entries and sibling dependencies are pack resources under `Assemblies/Assemblies-<target>/` (`server`, `client`, `mapper`). Runtime/packaging read those resources; outdated-output cleanup removes intermediates.

Each target compiles with `TRACE` and its role symbol, `SERVER`, `CLIENT` or `MAPPER`, so `#if SERVER` keeps server code out of the client assembly. `ManagedScript.DefineConstants` lists project symbols that every target defines in addition. A shipping sub-config can clear such a symbol, for example one that guards development tools, to leave the guarded code out of all three assemblies. An entry must be a C# identifier and must not repeat `TRACE` or a role symbol; the managed host never receives these symbols.

Every target embeds its portable PDB, so script frames carry file and line. The client assembly is handed to players, so its target never carries SourceLink repository links, embedded untracked sources or the source revision in its informational version. `ManagedScript.ClientDebugSymbols = False` additionally builds it with a separate portable PDB that no resource pack carries, leaving no source paths, local names or line numbers in a shipped client; server and mapper keep theirs. Its frames then read `<pack>.Client!0x<token>+IL_0x<offset>`, and the assembly MVID appears in the trace's `Modules:` table. The bake writes the PDB and a copy of the assembly to `Assemblies/ClientSymbols-server/`, the server package keeps them in `ClientSymbols/Managed/`, and [`symbolize_stack.py`](../../reference/helper-cli/commands.md#entry-helper-cli-symbolize-stack-3fc5a73901) resolves the frames to method, file and line.

`ManagedScript.PatchPointWeaver` runs the Engine Mono.Cecil tool on intermediate server/client assemblies after compilation and before copy/packaging. Weaver sources and inputs trigger recompilation and reweaving; already woven assemblies are skipped. The tool is not shipped as a script dependency.

Property components also generate Has/qualified-field accessors for entities and their prototypes; see the [component authoring and migration contract](../content/prototype-format.md#property-components). They are not restricted to items.

### String literals and the heap limit

The user string heap of a .NET assembly holds at most 16 MB. Literals are stored there as UTF-16, and a script assembly that needs more fails to compile with `CS8103`. Paths that the compiler substitutes for `[CallerFilePath]` arguments count too, so the same scripts can fit in a checkout with a short path and fail in one with a long path. `ManagedScript.DataSectionStringLength` turns on the compiler feature `experimental-data-section-string-literals` for every script target, which stores literals longer than the given number of characters as UTF-8 in the data section.

The compiler gives each moved literal its own nested type inside `<PrivateImplementationDetails>` and decodes the string when code first reads it. A low threshold therefore adds many types to the assembly. Choose the highest one that leaves enough room in the heap, and leave the setting at `0` in a build that does not need it. Moved literals are not interned, so compare strings by value.

CoreScripts enumerates script types through `ScriptTypes.GetAll`, which leaves this storage out. Startup does not decode the literals, and the static cleanup does not report them. Project code that walks `Assembly.GetTypes()` sees the storage types and has to expect them.

## Authoring shape

Use the project namespace and import `FOnline` for generated types. CoreScripts use file-scoped `namespace FOnline;`; game domain types belong outside it.

Generated reference/entity APIs distinguish nullable values as part of the script/native contract. Branch on expected absence; use `Invariant.Verify` or `Invariant.VerifyNotNull` for invariant violations. Managed entity references own neither persistence nor lifetime.

Hand-written managed members use PascalCase at every access level, including
private fields (`Continuations`, not `_continuations`). Underscores may separate
segments starting with a capital letter or digit; they never lead or trail a name.
A field required beside a property gets its own meaningful name, such as
`RecordedGlobally` behind `GlobalCount`, rather than an access marker. Locals and
parameters keep their established camelCase conventions.

Two Engine-owned surfaces retain different spellings: script-visible value types
mirror the native API (`ipos.x`, `hstr()`, `timespan.milliseconds`), and
`ManagedScriptBaker` emits reserved `_`-prefixed interop internals (`_entityPtr`,
`__event_OnStart`) to avoid collisions with properties declared by an embedding
project. Do not apply the handwritten member rule to those generated names.

Use `TimePlace.Nanoseconds`, `TimePlace.Microseconds`, `TimePlace.Milliseconds`
or `TimePlace.Seconds` for the `place` constructor argument of `timespan` and
`synctime`, for example `new timespan(100, TimePlace.Milliseconds)`. The constants
retain the native unit codes `0`, `1`, `2` and `3`; raw one-argument constructors
continue to accept nanoseconds for `timespan` and milliseconds for `synctime`.

Methods resolved by the native backend through `[CallableByEngine]` are
`internal`, even though Mono lookup can find non-public methods. They are dispatch
entry points, not ordinary direct-call helpers; a change must respect the owning
dispatcher, synchronization and callback-lifetime contract. `FOENTRY002` of the
Engine analyzers reports such a method, and any other engine-dispatched or
attribute-registered method, that is not `internal`; `FOENTRY001` separately
reports direct calls of dispatcher-bound entry points such as `[Event]` handlers.
See [Engine-Contract Analyzers for Managed C# Projects](../project/engine-contract-analyzers.md).

Each backend has an isolated load context, but gameplay state requires an explicit per-engine owner: `Game`, entity, property or ref type. Static constants and immutable type metadata are valid; mutable caches, registries, timer gates and collections do not gain ownership from C# static fields.

Use fixed messages and dynamic context in Engine verification helpers. Localize any player-visible exception or log text in the project.

## Initialization and attributes

Before module initialization, `Initializator.InitializeEarly` rejects declared `async void`, registers Engine attributed functions and remote calls, then runs project `[ScriptFuncRegistrar]` methods. Registrars are static, parameterless and return `void`; their project attributes must resolve through bake-time reflection.

`ScriptFuncRegistration.RegisterAttributedScriptFuncs(attributeType, attributeName)` returns the functions it has registered with their `Type::Method` names. A project that runs such functions itself, for example those named by item properties, can keep the delegates and call `ScriptFunc.InvokeEntry(func, args)`. The call needs no lookup by name. It runs the function as a script entry of its own, as the Engine does: on a server the locks that the function takes or releases do not change the cover of the caller. A `Task<T>` is waited for and its value returned. A `Task` goes on by itself after its first incomplete `await`. The exception of the function reaches the caller unchanged.

`Initializator.Initialize` runs static constructors, then static parameterless `[ModuleInit(priority)]` methods in ascending priority. They return `void` or `Task`; tasks are awaited in a private synchronous continuation context. A null task is an error.

Managed marker attributes mirror the Engine dispatch roles rather than ordinary direct calls:

- `[Event]` for event handlers;
- `[TimeEvent]` for time-event callbacks;
- `[PropertyGetter]` and `[PropertySetter]`;
- `[ServerRemoteCall]`, `[ClientRemoteCall]`, and `[AdminRemoteCall]`;
- `[ItemInit]`, `[CritterInit]`, `[MapInit]`, and `[LocationInit]`;
- project-registered marker attributes;
- `[CallableByName]` for functions intentionally exposed to named invocation.

Use standard C# extension methods to expose static helpers with instance-call syntax; no engine marker is required. The sync-cover analyzer applies the cover attributes of the declaration, including those on its `this` parameter and return value, to the `receiver.Method()` form as well ([the two attributes](https://github.com/cvet/fonline/blob/master/Docs/SyncCoverAnalysis.md#the-two-attributes)).

Generated event wrappers reject a handler without `[Event]` before creating the native subscription. Named calls are likewise deny-by-default: `Game.Invoke` and administrative dispatch accept only explicitly marked functions and the applicable allowlist.

Component callbacks restore dotted metadata names; flat names retain underscores.
Phases follow the [lifecycle contract](lifecycle-and-concurrency.md).

## Events, callbacks, timers, and named calls

Only the Engine raises an `ExportEvent` such as `Game.OnStart`. The generated C# wrapper exposes subscription methods only. Both indexed and boxed dispatch reject attempts to fire it from scripts. A project can declare its own event with `///@ Event`. The [test harness](../project/script-test-harness.md) subscribes with `Game.OnStart.Subscribe(StartTesting)`, declares `///@ Event Server Game OnTestingInit()` and calls `Game.OnTestingInit.Fire()` when suites can register.

The native entity holds each subscription. Subscribing an equal delegate twice has the same effect as subscribing it once. Any wrapper for the same entity can call `Unsubscribe(handler)`. Use that form to remove one module's handler. `UnsubscribeAll()` removes **all** handlers of this Managed backend for that event on that entity, including those from other C# modules. AngelScript, native C++ scripts and Engine observers keep their subscriptions. Each dispatch takes a snapshot, so changes during a handler affect the next dispatch. Entity destruction drops all subscriptions.

Generated event wrappers support handlers returning `void`, `Task`, `EventResult`, or `Task<EventResult>`. Dispatch observes an incomplete `Task` for faults and continues to the next subscriber. It waits for `Task<EventResult>` before deciding whether to continue. Use `Task<EventResult>` when an awaited handler may consume or destroy an argument that later subscribers must not receive.

Synchronous mutable list and dictionary handlers follow the [collection writeback contract](#mutable-event-collections).

Time-event APIs accept synchronous delegates and generated async delegates returning `Task`. The delegate identity is part of registration: stopping a time event with a separately constructed delegate does not identify the existing callback. An incomplete callback task keeps that event registered and paused until its final completion, so it cannot overlap its own next firing. The repeat interval starts at completion; changes to the interval or payload remain available during the await. TimeEventContext changes made after the await are applied at completion. Repetition or cancellation changes future scheduling and does not cancel a task that has already started.

Entity-only post-set reactions may return `Task`; value-transforming setters with `ref` arguments and property getters remain synchronous because the native caller needs their result before the call returns.

Inbound remote-call handlers may return `void`, `Task`, or `Task<T>`. Remote calls have no wire result, so incomplete tasks are observed without blocking the network/client pump; a `Task<T>` value is ignored. A named script function returning non-generic `Task` follows the same asynchronous boundary. A `Task<T>` named function remains synchronous when native code requires `T`.

RPC dispatch and awaited time events use the same `FuncCallData::Completion` ownership and backend registry. Direct Task-returning RPC delegates expose the actual Task; `Task<T>` is registered with a declared Task return because RPC has no wire result. Async delegates bypass Action adapters even when no monitor owns the call. Synchronous delegates retain the typed path. The default completion runs in script context. Only a callback holding detached state may set `CompletionOnAnyThread`; RPC accounting uses this permission so a completed Task is not held pending by a blocked script pump. A backend-local gate closes this off-thread entry at `BeginBackendTeardown` before native backend state is released. Time events keep context completion and their own Stop/Repeat/count policy.

Server inbound RPC monitoring retains a completion owner through the actual returned task, including success, fault and cancellation. Incomplete tasks do not block dispatch. Backend teardown releases outstanding owners explicitly; racing or late task completion releases each owner at most once. The [remote-call runtime policy](../../reference/scripting/remote-calls.md#runtime-monitoring-and-disconnection) defines the age/count settings and transport disconnection; it does not cancel the task or roll back its effects.

Callback and remote-call arguments keep their metadata shape: native `any[]` arrives as `List<any>` and `string=>any` as `Dictionary<string, any>`. The bridge does not adapt these into `List<object>` or string dictionaries; declare the exact generated types.

`[CallableFromNative]` methods register under `TypeName::MethodName`. `[TimeEvent]` handlers register under the same name for native named-timer lookup and snapshot restore. `List<T>` and `Dictionary<K,V>` parameters and results use Engine array and dictionary descriptors when their element/key/value types are supported simple Engine types. The native registration resolves `K=>V` before array syntax; dictionaries with collection values remain outside this callback bridge. By-reference registration currently supports the built-in `(Critter, Critter, ref string)` delegates. `Test_ManagedScriptRuntime.cpp` checks these calls through real compiled assemblies, including dictionary arguments and returned values.

## Async and continuation scheduling

`ScriptTask.Delay(milliseconds)` (or `ScriptTask.Delay(timespan)`) from `CoreScripts/ScriptTask.cs` is the managed equivalent of a script suspension. It completes from an Engine time event and resumes through the backend-owned `ScriptSynchronizationContext`. Do not use `async void`; return `Task` or `Task<T>` so the Engine can observe completion and faults.

Each backend owns a separate continuation queue. `BaseEngine::FrameAdvance` pumps only its backends after releasing the frame-property lock. Every resumed continuation re-enters the owning Engine through `RunScriptContext`; on the server this creates a fresh synchronization context. A newly posted continuation waits for a later frame, so a yielding loop cannot monopolize one frame.

`Post` raises an atomic backend-ready flag while the scheduler is open; an idle frame does not enter managed code just to find an empty queue. A partly failed pump signals remaining work for the next frame. Shutdown closes the scheduler before unbinding the backend, so a late post cannot signal released native state. `Native.GetAndResetContinuationPumps` exposes pump counts to interop tests.

Synchronous native-result callbacks and module initialization use a private continuation queue and drain only their own awaited continuations. `ScriptTask.Delay` is rejected in that context because the blocked caller cannot advance the timer pump. Completed tasks remain valid.

`ScriptTask.Delay(timespan)` retains nanoseconds; `Delay(int)` adapts milliseconds.
Both reject synchronous callbacks. Unit scaling uses checked arithmetic.

`ConfigureAwait(false)`, `Task.Run`, `Task.Factory`, `Parallel`, and manually dispatched ThreadPool work deliberately bypass the Engine synchronization context. They may perform isolated computation, but they must not call Engine APIs. The entry assembly's backend binding can still identify an Engine from such a thread, so this misuse is not guaranteed to fail at every native call; only synchronization-sensitive routes such as server entity access reliably reject it. Embedding projects should ban these escape APIs statically and return to the captured Engine context before touching Engine state.

## Server entity synchronization

The server cover contract is backend-neutral: script callers must cover every existing entity the native call graph can read or mutate. An `await` ends the old cover; re-resolve or revalidate retained entities and reacquire cover before reuse.

The native bridge validates a managed entity receiver before invoking an exported instance method or firing an event through either ABI; event subscription validates its target too. An uncovered receiver therefore reports a fault at the script boundary, because the native body behind it relies on the cover and checks nothing. This validation does not acquire cover: callers still need to satisfy the declared requirements.

`Game.IsEntityLocked` accepts retained destroyed handles through the bridge, preserving raced `Sync.IsUnavailable` without acquiring cover. Ordinary native calls reject destroyed scalar entities.

Managed scripts declare and prove this contract with:

- `[RequiresCover]` on a parameter or method receiver;
- `[ProvidesCover]` on a parameter or return value that establishes cover;
- `[PreservesCover]` on an awaitable helper that restores the caller's cover;
- `CoverReach.Parent`, `Ancestors`, and `DestroyGraph` for transitive requirements;
- the `Sync` CoreScript helpers as the only normal wrappers around raw `Game.Sync`, `SyncRelease`, `Lock`, and `Unlock`.

The Roslyn analyzer reports invalid annotations (`FOSYNC001`), unsatisfied transitive cover (`FOSYNC002`), missing entry-point declarations (`FOSYNC003`), cover probing instead of acquisition (`FOSYNC004`), raw synchronization calls outside the helper (`FOSYNC005`), and cover use not re-proved after `await` (`FOSYNC009`). `FOSYNC006` and `FOSYNC007` are retired: use `using GameLock scope = GameLock.Acquire();`, whose `ref struct` scope releases on every path and cannot survive an `await`. Configure the analyzer through `ManagedScript.Analyzers` or `ManagedScript.AnalyzerPackages` and treat its warnings as build failures.

Provider inference first proves that a candidate call executes on every returning
path and only then traverses its callees. A call hidden in a conditional branch
cannot establish cover; this order also prevents dense conditional call cycles
from expanding exponentially. Analyzer self-tests time-bound that graph and still
require `FOSYNC009` for an uncovered use after `await`.

`Sync.Widen` widens the cover through `Game.SyncWiden`, which requests the already-held owners together with the new entities and follows `[SyncWiden]` relationships. An entity that is already covered through its own parent chain is retained in place and the native cover stays continuous. Any other entity makes the engine release the held locks and acquire the enlarged set in one ordered step, so other threads can change the previously held entities in that gap: revalidate everything read before a widening that adds an entity.

`FOSYNC010` rejects discarding a boolean acquisition answer, including a bare call or assignment to `_`: failure must influence control flow. `FOSYNC011` requires a `Sync` helper that changes held cover, directly or through another effectful helper, to declare its own `[CoverEffect]`. The analyzer treats these as build verdicts, not advisory warnings; the proposed redundancy diagnostics `FOSYNC012`–`FOSYNC014` were withdrawn.

`FOSYNC015` rejects `[CoversOnlyArguments]` widening when its `[ProvidesCover]` arguments remain covered and no later `Sync.Snapshot` needs an own lock. Such suspension can break synchronous handlers; see [Sync-Cover Analysis](https://github.com/cvet/fonline/blob/master/Docs/SyncCoverAnalysis.md).

For changed relations, `Sync.Yield()` hands off thread locks via `Game.SyncYield()`; re-read afterward. Unavailable entities defer to the next frame for teardown. `Sync.OnRetry` and `Sync.ReportRetry(reason)` report attempts, not failures.

Attributes state a proof; they do not lock anything. Entry points annotate the entity the Engine already synchronized. Ordinary helpers either acquire the required cover or propagate `[RequiresCover]` to their callers.

Custom dispatchers can declare their marker attribute with `EntryPointMarker`, so the analyzer treats their handlers as entry points. `FOSYNC009` requires a current cover after `await`: locking an earlier `map = cr.GetMap()` does not re-prove `cr`; use the current direct alias, a whole covered collection, or an explicit `PassesCover`/`RestoreCallerCover` relationship. The withdrawn redundancy rules `FOSYNC012`–`FOSYNC014` are not part of the active contract. Failed `Sync` acquisitions may be observed through `Sync.OnFailure`; subscribers receive immutable caller, reason, entity, and stack snapshots without changing the helper's `false` result. With no subscribers, the diagnostic snapshot is not allocated.

## Values, collections, properties, and lifetime

The bridge converts supported primitives, enums, strings, `hstring`, value types, entities, ref types, lists, dictionaries, delegates, mutable arguments, and return values through Engine metadata. A registered value type is plain packed data: every field is a primitive, enum, `hstring`, or single-field value type; every offset is aligned to the field size; the total size has no tail padding; and a native twin is trivially copyable with the same size. Metadata registration rejects every other shape. Generated C# structs use sequential layout, and the backend checks the Mono value size before copying their bytes.

Managed `FOnline.any` is a value type holding the Engine's textual `any_t`, not `object` or `string`. Conversion into it is implicit for supported primitives, strings, enums, and generated value structs; conversion out is explicit and rejects invalid or out-of-range data. Empty text reads as zero/false/empty text, numeric enum reads validate the underlying range, and lowercase float suffixes are accepted for numeric reads. `ToEnum<T>()` accepts a qualified member, bare member, or numeric value. Equality compares the stored text; `IsEmpty` tests empty text. Use the explicit operators, not `System.Convert`/`IConvertible`. Collections use `List<any>` and `Dictionary<K, any>`, and generated `GetAsAny`/`SetAsAny` bridge properties. The managed ABI and baked assemblies must move together when this representation changes.

Every write of a property by a managed script goes through the same steps. The bridge converts the value and then, on the server, checks that the thread covers the entity. The Engine validates and clamps the value and stops here when it equals the stored one. A changed value runs the transforming setters and is stored. Then the Engine saves and sends it as the flags of the property ask, and the post-set reactions of scripts run; [property transformation versus post-set reactions](lifecycle-and-concurrency.md#property-transformation-versus-post-set-reactions) describes their order. A virtual property has no stored value, so every write runs its setters. `SetValueFromData` is for applying received network data, never a script assignment.

Converting a value or describing an exception may run script code, for example a collection class or `ToString`. On the server this code [cannot change the world](lifecycle-and-concurrency.md#property-callbacks-that-cannot-change-the-world): it cannot create, move or destroy entities or wait for their locks.

Typed getter/setter callbacks map `ItemProperty.Weapon_UseMode` to `Weapon.UseMode`, preserving flat underscores, enum values and stored IDs. Do not replace underscores in `ToString()` to derive names.

Generated entity properties are native-backed. Dynamic ref types are managed DTOs whose values are materialized from or assigned to native property storage. A getter returns detached structured state; persist a mutation with read-modify-reassign unless the generated member itself is a live wrapper.

Zero-argument factory-backed native RefTypes expose `new MapSpriteHolder()`. Types without factories (`VideoPlayback`, `TimeEventContext`, `MovingContext`) come from creating APIs; dynamic RefTypes remain DTOs.

Refcounted wrappers implement `IDisposable` and own one reference. Factory/`PassOwnership` results adopt it; other results, callbacks and collection elements acquire it. Each wrapper has a lease; aliases share it. Constructors share the temporary lease without reacquiring it. Use constructors, creating APIs, `using`/`Dispose`; public `__Factory`/`__AddRef`/`__Release` are hidden.

`Dispose` closes the wrapper on an allowed script thread and suppresses finalization; repetition/after-shutdown disposal is harmless. Disposed pointer access, including boxed/packed arguments and collection elements, throws; do not race calls with disposal. Native zero-argument cleanup runs before release: a `Dispose()` that the native type exports is called first. Failed cleanup keeps ownership for retry; completed cleanup runs once. Non-refcounted wrappers/DTOs lack this interface.

Unreachable leases queue cleanup and wake the backend; its next `Process` cleans on the Engine thread before continuations. Finalizers never run native destructors; GC timing is unspecified. Calls keep receivers/packed RefTypes alive. `Map.DrawMapSprite` borrows holder fields through rendering: retain the owner through its last frame, then `StopDraw` and `Dispose`; a `using` scope must cover that use.

The entry-assembly registry retains ownership records rather than wrappers. Shutdown closes it and
cleans queued and live leases before final entity collection/unbind; late finalizers do nothing.

`hstring` is an eight-byte blittable native intern-entry pointer. Frames/value types copy it unchanged; property/RPC storage converts it to/from 64-bit hashes. Interning and text lookup use the entry assembly’s exact Engine metadata, never a process-wide hash table. Static fields initialize per load context.

Stored arrays of primitives, enums, `hstring` and registered value types cross as raw bytes through `GetPropertyList<T>`. A read larger than the stack buffer retries directly into the final list under the same entity cover. For a virtual array, the generated getter uses `GetPropertyCollection` to evaluate the callback exactly once per read, even if its length changes on each call. The result is a detached list. Keep it in a local when checking the count and reading elements of the same snapshot. Writes of these fixed-size elements still use `SetPropertyList<T>`.

The converting bridge selects properties by registrar index. It handles strings, dictionaries, dynamic ref types, nullable proto/fixed-type values and other structured forms. The generated accessor turns a null collection result into an empty list or dictionary. Reading a nonempty stored list of `string` or `any` enters managed code once. This also applies to stored dictionaries with fixed-size keys whose values are fixed-size elements, lists of those elements, `List<string>` or `List<any>`. Prototype and fixed-type entries and lists of dynamic ref types still require individual conversions.

When C# passes a dictionary to the Engine as a method or event argument, a callback result or a property write, `Native.GetDictionaryEntries` captures the keys and values together in enumeration order. Each traversal takes one pass over the dictionary. The backend roots the snapshot and looks up each slot again through that root because key conversion can trigger a moving GC. Converting individual values, including nested lists in properties, may still require further managed calls. A new traversal reads fresh entries.

Ordinary native/managed `List<T>` arguments and results use a single raw-byte block for `byte`, `sbyte`, `short`, `ushort`, `int`, `uint`, `long`, `ulong`, `float`, and `double`. A list of one concrete entity, prototype or fixed type crosses as one block of native pointers, in event arguments too, so its length does not multiply the calls between the Engine and scripts; an abstract element type is still wrapped item by item, because each item takes the wrapper of its own type. Other element types retain the element-wise conversion path. A collection an Engine method returns is built once and handed over as it is. The receiver rejects a byte count that is not a multiple of the element size; this optimization changes neither the list order nor the declared method signature.

The raw-byte writer requires a rooted destination list and roots its temporary byte array.
Native pointers are retrieved from those roots after allocating the byte array,
before invoking the managed copy helper. A caller's GC handle preserves ownership
but does not keep a previously borrowed pointer current across a moving collection.
Proxy writeback retains the new list's root through ownership transfer; the old list
remains attached to the bridge until the replacement is fully populated.

### Ref-type factories and item creation

Native ref-type wrappers with `HasFactory` expose a public empty constructor that calls their native factory; wrappers without a factory expose only internal pointer construction. `new MapSpriteHolder()` therefore returns a valid native holder before field access. Keep that holder alive through the last rendered frame, then call `StopDraw()` and `Dispose()` on the client thread. The current Managed lifetime lease also permits garbage collection to release ownership, but its timing is unspecified; deterministic drawing cleanup uses `Dispose()` or a correctly scoped `using`. Its `Elevation` is applied when the sprite is attached, independently of `Offset`.

`Game.CreateItem(protoId, properties)` accepts `Dictionary<ItemProperty, any>` and applies overrides to a prototype copy through `Properties::SetValueAsAnyProps` before `OnItemInit` and `InitScript`. Each key must identify an enabled, stored, Mutable property; immutable, disabled and virtual properties are rejected before item registration. Values use the existing property text parser, including complex values such as `Offset`. Creation resets native placement/ownership fields; place the resulting item with `MoveItem`. Existing integer-property overloads retain their semantics. Give the dictionary an explicit value type when selecting an overload.

Initial item snapshots obey the ordinary declared synchronization filter. `PicMap` and `Offset` are Mutable PublicSync and arrive before sprite setup. Immutable Common values, Common NoSync values and server-only values are not transferred; OwnerSync remains owner-only. `CreateItem` does not change those rules: initialize synchronized instance values there, and define shared unsynchronized structure in the item prototype.

### Mutable event collections

A synchronous `[Event]` handler may edit or replace a `ref List<T>` or `ref Dictionary<K, V>` argument whose element, key and value types are supported by the bridge. After the handler returns, the backend converts and checks every mutable argument of the call before it clears the first of the caller's collections, then writes through the caller's `DataAccessor`. The edits of one handler therefore apply together or not at all: a handler that throws or leaves null in place of a collection changes nothing. A null entry of an entity list crosses as it is, and the code that fired the event decides what to do with it. Empty results clear the collection. The next subscriber sees the resulting entries; list order and the native dictionary's insertion and iteration rules are preserved.

Native collection proxies borrow the caller's container, never a conversion temporary. Array access follows the current vector storage after growth. Dictionary size access refreshes the entry view from the current container before traversal; proxy additions and clears invalidate that view. A const container rejects either operation without changing its view. Collection conversion does not change the scalar event frame ABI or acquire missing entity cover.

### Document property migrations

The shared rules also support [AngelScript document migrations](style-and-refactoring.md#document-migrations); its callback and context syntax differ.

Declare a property value migrator with `///@ MigrationRule Property Critter Transform MyProp GameMigrations.RewriteMyProp`. The target must exist and be `Persistent`; the Managed backend binds one static, synchronous `[PropertyMigrator]` method with the exact signature `bool RewriteMyProp(ref T value, DatabaseDocument document)`. `T` is the generated property type. Binding rejects ambiguous, generic, asynchronous, unattributed, and mismatched methods before database loading. Binding is cached; calls do not perform reflection. A missing method stops server startup, unless AngelScript is enabled too and defines the function; see [Data Migrations](../project/data-migrations.md).

The migrator runs while the stored document is loaded: it edits a detached value before the document is decoded into the entity's properties and before any event or script sees the restored entity. Return `true` to serialize the result, or `false` to retain the original encoded value exactly. `DatabaseDocument.EntityType`, `Read<T>(property)`, and `ReadEncoded(field)` expose the original document. Typed reads decode declared properties and use prototype defaults when a stored value is absent; encoded reads expose arbitrary fields without assuming their semantic type. The context expires on return and must not be retained. Every callback for that document reads the same original context, including when another callback rewrites a sibling property. Decoded collections are detached copies.

All results are staged before the document changes. An exception leaves the document and the database update queue untouched. Successful changes enqueue only changed canonical fields through the normal database commit path. Game globals, player documents, ordinary entities, batched item loading, and custom persistent entities use this boundary before property loading. This is atomic preparation of one document, not a database-wide transaction. The project owns identity types, conditional transformations, collisions, and idempotency; the Engine does not infer a prototype type from an arbitrary `hstring` or `any`.

Stored property-name migrations use `///@ MigrationRule Property Critter Rename MyPropOld MyPropNew`. The new name must exist. Point historical sources to the live name; its `Transform`, if present, also processes a value stored under an old name. An existing canonical key wins over obsolete keys. Obsolete top-level keys may remain in storage because database commits update individual fields. Besides `Property` and `Proto`, the runtime consults only `///@ MigrationRule Enum <EnumName> <OldValueName> <NewValueName>`, which renames a stored enum value name while persisted data is decoded; the four-part `Version` rule in `Source/Common/Common.h` is the Engine's manual compatibility marker and is never consulted as a rename. No other rule kind has a runtime consumer. Dynamic server-only owners and their rules are omitted from other metadata roles. `Transform` callbacks are automatically bound by both implemented backends; an unbound function refuses document migration instead of silently skipping it. Use `///@ MigrationRule Property Critter Remove MyPropOld` without a replacement to retire a deleted property. Metadata finalization and baking reject a property still declared under that name on the same owner, including RefType fields. Document and property-text loading skip its old value; historical top-level database keys may remain. Keep the rule as a permanent name tombstone. Property and Proto share the action grammar: Rename/Transform have five parts and Remove has four; an extra Remove argument is rejected.

Use an owned `DatabaseDocument(entityType, originalValues)` and `Migrate<T>(property, ref value)` for isolated property fixtures. This invokes the registered typed callback without creating an entity; it does not commit a document or emulate database writes. Qualify persistence separately through a real database reload and process restart.

Prototype rules use `///@ MigrationRule Proto Item Rename Old New`, `Proto Item Remove Old`, or `Proto Item Transform Old GameMigrations.RewriteProto`. `Remove` has no replacement argument and replaces the old `__remove__` token. A legacy source identifier with whitespace must be double-quoted, as in `Proto Modifier Rename "Local knowledge" LocalKnowledge`; quoted sources also work for `Transform` and `Remove`. Bare multiword sources and replacements containing whitespace are rejected. A static synchronous `[ProtoMigrator]` method has the signature `bool RewriteProto(ref hstring value, DatabaseDocument document)`. The source may be retired; its owner must support prototypes. A document-only function runs before proto lookup and property migration. All callbacks read the same original document, including its original `_Proto`; a changed `_Proto` joins the staged property updates. Returning false retains the name; returning true with an empty name deliberately drops that entity without invoking its property callbacks. Rename/function chains are resolved with cycle detection; only one action is allowed per source. Context-dependent functions are never called by ordinary proto lookup or the content baker, so projects must author separate conditional paths for nested references. `DatabaseDocument.MigrateProto(ref value)` invokes the registered function in an owned fixture; it does not emulate the native chain or commit.

### Indexed native interop ABI

Rebuild matching native components and rebake every managed role with ABI generator identity `11`. Runtime compatibility follows the central `MigrationRule Version` marker in [`Common.h`](../../../../Source/Common/Common.h).

`ManagedScriptBaker` and the native backend share `ManagedInteropAbi`, a manifest with a content hash and dense ids for methods, events, settings and inner entities. Generated bindings in `*Abi.gen.cs` call `Native.BindAbi` during `Initializator.InitializeEarly`. A hash or count mismatch stops loading before scripts run. The incremental bake includes the generated ABI files as inputs so a change to the bindings also rebuilds the assembly.

The hash covers the declared method and event signatures, including boxed arguments, collection and callback types, argument order, mutability and nullability. It also covers method return types, return nullability and ownership transfer, and whether an event is global or exported by the Engine. Changing an event parameter from `List<int>` to `ref List<int>` changes the hash even though both use the boxed path.

The indexed path covers primitives, enums, `hstring`, registered value types, and by-value entity/proto/fixed/ref-type handles. Methods use `CallMethodIndexed`, or `CallMethodTexts` when the signature has up to two by-value `string` arguments or returns a `string`: the strings stay beside the frame, because a packed frame cannot hold a reference the collector tracks. Eligible events use `FireEventIndexed`, numeric/bool settings use `GetSettingValue<T>`, and inner entities are collected by one `FillInnerEntities` snapshot instead of `Count` plus repeated indexed lookups. Complex signatures use the corresponding boxed path with the same dense id. Nullability belongs to the manifest: a non-nullable handle slot rejects zero, nullable handles may carry zero, and dynamic ref types, by-ref handles, and abstract/base entity results remain boxed where their runtime type is required.

Managed frames are compact packed buffers, but native code never dereferences an unaligned slot. `BuildManagedAbiNativeFrame` copies inputs and result slots into aligned stack storage, native dispatch works on that storage, and `CopyBackManagedAbiNativeFrame` returns only mutable arguments and the result. Event adapters return `EventResult` through a trailing `ref int`, copy by-ref arguments back after invocation, and avoid boxing the result.

Native-to-managed callbacks whose signatures contain only fixed values and entity/ref-type handles use generated `CallbackAdapters.Adapt_<key>` methods. One `ManagedCallbackPlan` resolves the adapter during registration. ABI binding registers wrapper factories and caches native wrapper classes, so dispatch avoids repeated reflection and constructor lookup. Other callback shapes use the boxed `MonoArray`/`DynamicInvoke` path.

Each generated entity-wrapper type belongs to one backend load context. Its native pointer is sufficient for equality and hashing within that type. Wrappers from different Engine instances are different runtime types. The backend counts the wrappers of each entity on the entity itself, without keeping the managed objects alive, and holds one native reference for all of them. Building or finalizing a wrapper of an entity that other wrappers already hold costs one atomic update of that count and leaves the entity's shared reference count alone; only the first wrapper and the last finalization of an entity take the backend's lock and that one native reference. Generated calls keep their entity arguments alive through the last use of their native pointers. Once shutdown unbinds the entry assembly, pointer access throws `ObjectDisposedException`. A late wrapper finalizer only updates diagnostics because the backend returns its native reference during shutdown.

Client scripts read the same few entities many times a frame, so on the client a fixed number of recently used wrappers per wrapper type stays cached and an access to one of those entities builds nothing. A cached wrapper keeps its native reference, so memory of a destroyed entity may be returned only when another entity takes the slot; entity state and `IsDestroyed` stay current because the wrapper holds no copy of them. The cache is emptied before shutdown counts live wrappers. The server builds a wrapper per access, since its workers would contend for the slots. Component wrappers have generated factories like every other wrapper, so a component access does not go through reflection. Do not rely on either side for wrapper identity: compare entities with `==`, not with `ReferenceEquals`.

A client or mapper script that reads a virtual property of a scalar, `hstring` or value type calls the getter registered with `Game.SetPropertyGetter` directly: the generated accessor keeps that delegate, and native code still receives the same registration for its own reads. An exception of the getter therefore reaches the reading script as it was thrown. Nullable, list, dictionary, string and entity properties, properties of abstract entity types and of `Game`, and every read on the server go through the native getter, which on the server also takes the property lock and checks the entity cover.

Backend-owned caches are built before hot-path use: managed helper methods, metadata-named classes, dynamic ref-type accessors, wrapper constructors, callback adapters, list factories, and per-event adapters. Typed custom settings keep a parsed cell behind `GlobalSettings::GetCustomSettingsGeneration()`; every custom-setting writer advances the generation, while a warmed read is a generation comparison plus a value copy. `ScriptSynchronizationContext` likewise allocates its continuation queue only on the first post.

## Runtime loading, isolation, and shutdown

Mono is initialized once for the process. The first managed entry on a native Engine worker attaches that thread to the root domain and caches the attachment for the thread's lifetime. Later entries only switch the attachment GC-unsafe around managed execution and park it GC-safe while native work or locks run; reentrant entries inherit the attachment. The thread that initializes Mono is the exception because `mono_jit_init_version` attaches it implicitly and the initialization scope releases that adopted attachment. A backend then creates its own non-collectible `AssemblyLoadContext`; this is the per-engine isolation boundary because the embedded runtime does not provide usable classic AppDomain unload.

Attaching once avoids repeated managed `Thread` allocation, but detaching a worker
would not remove its native registration from Mono's preemptive stop-the-world.
On Windows, the prepared Mono source retries a refused `SuspendThread` or
`GetThreadContext` while the worker is alive. After a failed context read,
Mono releases its suspension, yields and suspends the worker again before
retrying the read. The worker can leave the unreadable point before the
collector scans any stacks. These retries share the context read's original
five-second budget. Mono can skip a thread only once it exits. If a live
thread keeps refusing for five seconds, Mono reports its ID, name and Windows
error to stderr and aborts to protect the managed heap. It also reports
successful retries.
The source-patch marker invalidates older Windows runtime caches. A prebuilt
runtime must already include the patch.

Before any code or type initializer runs from an entry assembly, the backend calls `Native.BindBackend` with its own pointer. Every internal call that needs Engine state passes that bound pointer explicitly, so static constructors, marshalling constructors, callbacks, and continuations identify the correct Engine without thread-local caller state. Binding identifies ownership only; it does not create a script synchronization context or server entity cover.

At startup, baked assemblies are restored into content-hashed subdirectories under the writable `Cache/ManagedAssemblies/` root. Existing byte-identical files are reused, so concurrent in-process engine instances do not rewrite an assembly Mono already loaded. Missing managed assemblies are a supported empty-backend state for tests/tools that do not bake scripts; a configured gameplay project should treat that as a packaging or resource-selection failure.

Complete files in the published `ManagedAssemblies` cache use `fs::write_file`, so another engine opening the same content-keyed cache cannot observe a partial assembly. `ManagedRuntime` files use the same atomic helper inside their unpublished staged directory; the directory is validated and renamed before readers select it.

`DynamicAssemblies.Load(image, symbols)` loads a post-bake PE image into this backend's non-collectible load context. Its assembly name must be a fresh `FOnline.Dynamic.*` name; loaded code shares the backend's script types and statics and remains loaded for the process lifetime. `RunEntryAsync(MethodInfo)` accepts a static parameterless method returning a value, `Task`, or `Task<T>` and runs it as its own script entry and server synchronization context; it rejects `async void` and unwraps invocation exceptions. `ScriptsVersionId` is the entry assembly MVID. On a server, `ReadClientScriptsImage()` returns the client entry image used by the updater (or local bake), allowing a fragment compiler to target the matching client version. Dynamic assemblies participate in script-static cleanup.

The optional engine-owned `FOnline.ScriptCompiler` library compiles live fragments with Roslyn. Projects add its `.csproj` through `ManagedScript.ExtraReferences` only for targets that compile fragments; it and its dependencies are then packed alongside those entry assemblies. `DynamicScriptCompiler.CompileAsync` works off the Engine thread, uses a unique `FOnline.Dynamic.*` name, accepts a statement body or expression plus usings/symbols, and maps compile diagnostics to fragment line/column. It can compile against the running scripts or a supplied other-target image. Compilation has access to private/internal script members, so authorization to submit code is entirely an embedding-project responsibility. The compiler emits a portable PDB in `DynamicCompileResult.Symbols` alongside the image; load both streams to retain source locations in runtime frames. Roslyn requires cryptography even to bind strong-named references. On Linux the linked `System.Security.Cryptography.Native.OpenSsl` shim opens the system OpenSSL library at runtime, so fragment compilation requires that library on the host. The Engine excludes its static LibreSSL from the executable's dynamic symbol table to prevent the system library from binding to incompatible symbols. These assemblies are not hot-unloadable.

### Live script patches

A fragment runs as a new entry; it cannot replace a method already called by scripts. With patch-point weaving enabled, `DynamicScriptCompiler` can instead compile a C# compilation unit with `Kind = DynamicCompileKind.Patch`. Its static methods marked `[ReplacesMethod(typeof(TargetType), "MethodName")]` replace eligible script methods. The replacement returns the same type and takes the same parameters and `ref`/`out` kinds; for an instance method, its first parameter is the target object (`ref` for a value type). Private replacements and private target members are supported. Source usings become global usings, the server/client compilation symbols and access to script members remain available, and diagnostics refer to `patch(line,column)`.

The weaver gives a point to script methods with bodies outside Engine's `FOnline` namespace. It excludes constructors, generic methods or generic declaring types, varargs, compiler-generated bodies (including lambdas, local functions and state-machine `MoveNext`), and `[NoPatchPoint]` methods. Patch the method creating a lambda or async/iterator state machine instead; an invocation already running or suspended keeps its original body. Reserve `[NoPatchPoint]` for a measured hot method and patch its callers if needed. The compiler rejects a patch with no replacements (`FOPATCH001`) or an invalid, ambiguous, foreign, unweaved or signature-incompatible target (`FOPATCH002`) before application. A patch may define its own helpers and static state, but changing existing type layout, method signatures, or generated metadata requires a normal deploy.

`ScriptPatches.Apply(assembly)` validates every replacement and publishes one table for the whole patch, so new calls see all of its replacements or none. A later patch of a method takes precedence; `Revert(set)` restores an earlier patch or the original body, and `RevertAll()` clears all sets. `IsAvailable`, `PatchPointCount`, `HasPatchPoint(method)` and `Applied` expose availability and state. Applying is refused when that side's `Script.ManagedServerPatchesEnabled` or `Script.ManagedClientPatchesEnabled` switch is off; Mapper has no patch application. Every published table remains allocated until process exit because concurrent callers can still hold it; loaded patch assemblies are non-collectible too. The woven fast path tests a static active flag, then consults a per-method slot only while patches are active. It remains present even if application is disabled. The Engine exposes the mechanism, not remote authorization, persistence, delivery, audit, or deployment policy; the embedding project must own those boundaries.

The weaver writes a `FOnline.PatchPoints.Table` manifest into each woven assembly. The compiler uses that manifest, including when compiling against an image for the other side, to verify target eligibility. The replacement manifest records each method and its function pointer. The redirect is shared per erased signature; on JIT runtimes it calls native code, while the Web interpreter uses its method handle. A concurrent revert can leave a redirect with an empty slot; it falls back to the original method rather than calling a stale replacement. Desktop JIT cost and memory measurements depend on the embedding project and workload; Web and Android performance need separate measurement.

The engine stops native entity releases from finalizers and waits for any release already in flight. The server does this after its network and script workers stop, before taking the world cover. Finish callbacks can still acquire entity wrappers. Hosts embedding an engine must stop their own calls before shutting it down.

Backend teardown invokes `Native.BeginBackendTeardown` in each entry assembly while it is still bound. This marks the teardown phase for thread-affine finalizers and closes detached continuations' access to the native backend. The backend shuts down the continuation schedulers, clears script statics and persistent callback roots, and drains RefType ownership on the engine thread. It then runs bounded collection passes and reports managed wrappers that remain alive. Deep tracking adds their managed type, entity name, and id. On native platforms the finalizer wait runs on a pool task with a five-second budget.

The backend unbinds every entry assembly and then returns the native reference it holds for each entity that still has wrappers before releasing the load scope. This returns the native references even if Mono still holds the managed wrappers through conservative roots. A collection timeout or live wrapper report is diagnostic. The native entity and engine reference checks remain mandatory. Rebuild the managed assemblies with the matching baker to install the reference calls and teardown methods.

In the single-threaded browser runtime, `GC.WaitForPendingFinalizers()` returns immediately and Mono queues finalizers as main-thread jobs. Native shutdown alternates one managed collection with `mono_background_exec()` after the managed call returns. It reads the wrapper count after pumping and stops at zero or eight passes. The pass limit does not preempt a running finalizer. The browser uses the same registry drain and native lifetime checks.

Managed exceptions are counted and logged through the common script exception path. Deferred task faults are observed once. Managed frames and nested managed causes are spliced into the common native stack trace. Native exceptions crossing managed code keep identity through GC handles.

## Build and bake workflow

`FO_DOTNET_DIR` selects the runtime toolchain workspace: a nonempty CMake value takes precedence over the environment, then the default is the build tree's `dotnet` directory. On Windows, CMake normalizes environment path separators before deriving runtime, payload and stamp paths; spaces and directory selection are preserved. Other hosts retain their path characters. Changing the workspace does not change the runtime contract.

The generated CMake target `CompileManagedScripts` runs the standalone `<ProjectDevName>_ManagedScriptBaker`. It depends on `CodeGeneration`, loads the project configuration, prepares metadata, generates the managed API/project including `*Abi.gen.cs`, and compiles target assemblies without a full resource bake. The generated API files are part of the assembly stamp.

Standalone compilation and the full baker share the exclusive lock on `Baking.BakeOutput`. Compiling scripts writes only part of the tree and invalidates the package manifest and success marker. Run the desired bake profile again before packaging.

The assembly timestamp includes files beside referenced projects. It covers sibling `.cs` sources of helper and analyzer projects and the patch-point weaver, plus `AnalyzerReleases.*.md` for analyzer projects. The weaver affects Server and Client only. MSBuild still builds analyzer project references when `RunAnalyzers=false`. The timestamp does not traverse subdirectories such as `bin`, `obj` or separate test projects. Force a bake after changes to external or nested inputs outside this convention.

A `.csproj` in `ManagedScript.ExtraReferences` is built as a project reference and its package dependencies are copied for that target. Every packed helper assembly is claimed as a bake output, including on an up-to-date target; freshness checks use the pack output, not a temporary MSBuild output directory that the outdated sweep may remove.

`BakeResources` and `ForceBakeResources` run the `Managed` baker as part of the selected resource pack. Use the compile target for a fast source/API check and the bake target for the real resource, assembly, runtime-payload, and metadata contract. After a force bake, run an ordinary incremental bake and require it to settle cleanly.

`SetupManagedRuntime` prepares the toolchain; `PrepareManagedRuntimePayload` publishes the subset and `runtime.manifest`. Setup isolates `DOTNET_*`, NuGet and SDK state. POSIX source builds set child `LC_ALL=C` for consistent `sort`/`comm` ordering, preserving parent locale. Source builds disable live NuGet audit, retaining pinned dependencies. BuildTools removes dotnet's target-dependent repo-local tasks semaphore before every runtime build, preventing incomplete task reuse across desktop/Android targets. Workspace caching stores verified published trees under target/toolchain keys, excludes source checkouts, rebuilds incomplete hits and removes SDK bootstraps missing their matching shared runtime before retrying. Build code changes invalidate workspace cache keys.

Setup verifies nonempty headers included by the managed backend, `System.Private.CoreLib.dll` and `System.Runtime.dll`, and every target archive listed by CMake, including component stubs, `minipal`, platform shims and Web interpreter archives. Windows archives use `.lib`; other targets use `lib*.a`, independently of the runner OS. Browser trees additionally require nonempty `lib/es6/dotnet.es6.*.js` glue. This establishes input completeness; compilation, linking and baking validate those inputs in use.

An existing READY marker is reused only with a complete tree. Missing or empty required files remove that marker and enter normal cache restoration or source republication; without a configured cache, valid source/object markers retain the already built Mono outputs. Cache candidates are checked before installation, and prebuilt inputs before copying or writing READY. Fresh output is checked before cache publication; an incomplete result fails setup and loses READY. Complete trees keep their existing cache identity and marker names.

## Packaging and updating

`FO_DOTNET_DIR` precedence: nonempty CMake cache, environment, `<build>/dotnet`.
Normalize environment Windows paths to CMake syntax; equivalent separators
select the same root. Short Windows roots avoid source-build path limits.

The prepared runtime contains only managed class libraries actually referenced by the target assemblies, including `System.Private.CoreLib.dll`; native runtime libraries, JIT binaries, headers, import libraries, and symbols are excluded from the resource payload. Mono and the generated native interop table remain linked into the application. Target-specific class libraries are resolved from that target's published runtime rather than copied from the host SDK.

The Managed baker places the prepared runtime under `ManagedRuntime/` in the same resource pack as the game assemblies. Client packaging rebuilds that pack from the runtime payload belonging to the exact application target. Server packaging stages one target-specific copy for every distributed client target under `PlatformBinaries/<target>/`; the updater substitutes that copy for the common pack when serving that target. Several native variants may share this updater target while their independently built equivalent CoreLib payloads differ byte-for-byte, so packaging deterministically chooses the least-qualified matching binary entry, normally the default Release build, instead of requiring those payloads to be identical.

Runtime startup restores the selected payload atomically to `<CacheDir>/ManagedRuntime/<content-hash>/`, adds its class-library directory to Mono's search path, and uses the cached payload as the source of truth. Unpackaged native development binaries also receive the prepared payload beside the executable; packaged native, Web, and Android applications use the resource-pack copy.

The embedded payload defaults to invariant globalization because `System.Globalization.Native` is not shipped. A project that supplies and qualifies its own globalization native library may override the environment before runtime startup.

## Platforms and sanitizers

Managed scripting is wired for Windows, Linux, Android, WebAssembly, macOS, and iOS build paths, but an Engine source-capable path is not a project release claim. Qualify every shipped target with the exact project resource pack, assemblies, runtime payload, startup, callbacks, async work, shutdown, packaging, and update route.

Web uses the Mono interpreter plus Engine JavaScript scheduling/entropy glue; keep its interpreter thread attached until teardown. Because the interpreter compiles no native entry points, managed callbacks use `mono_runtime_invoke`; thunk and `UnmanagedCallersOnly` probe modes are skipped when `RuntimeFeature.IsDynamicCodeCompiled` is false. Script PDB resources are loaded there when present so managed stack traces retain source information. Android and Apple targets use target-specific runtime archives and class libraries. Never reuse one target's prepared payload for another target or architecture.

MemorySanitizer and ThreadSanitizer configurations are rejected with `FO_MANAGED_SCRIPTING`: embedded Mono and generated/JIT code cannot satisfy those instruments and otherwise report false failures. AddressSanitizer and the supported undefined/data-flow combinations still require the project's actual managed build and runtime checks.

## Diagnostics and debugging

No C++ exception may unwind through a Mono internal-call frame: doing so bypasses managed `catch`/`finally` and can leave a nested script entry active after an awaited continuation. `RegisterInternalCalls` therefore accepts only `noexcept` function pointers. Fallible calls capture the native failure in `CaptureNativeError`, return an error payload to `CoreScripts/Native.cs`, and throw `NativeCallException` only after control is back in managed code. The native error remains catchable at the C# call site, including after `await`; genuinely non-failing calls remain `noexcept` and terminate deterministically if that contract is broken.

The managed backend reports fixed native context plus managed exception text and stack information through the common script error path. `ScriptExceptions.GlobalCount` is process-wide; a harness can call `ScriptExceptions.OpenScope()` and inspect the disposed scope's `Count` for faults recorded in its logical async flow, including continuations on another OS thread. Nested scopes also charge their parents. Deferred task faults count globally when observed, not as synchronous faults in a scope. A build that merely produces assemblies does not prove startup or callback dispatch. Set `Script.ManagedInteropProbeOnStart = True` for a client/device/browser qualification run that cannot host the native test suite; startup logs one `INTEROP-TRANSPORT` line per condition and a final summary.

A managed event handler that throws is reported once by `Native.InvokeEvent` or the generated `AdaptInvoke`, and its [edits of collection arguments](#mutable-event-collections) are dropped. A handler that returns `EventResult` then stops the chain with `StopChain`. A handler without a result returns `ContinueChain`, so every lower-priority subscriber still runs and the fault does not change the event result; a handler that must be able to refuse an event returns `EventResult`.

`ScriptExceptions.OpenCaptureScope()` lets a harness exercise deliberately reported failures without native error notification or unattended application shutdown. Reports still log their exception text and increment every enclosing scope and `GlobalCount`; the harness must assert and acknowledge the exact observed failures. Capture follows only its logical async flow, ends on disposal even for a retained child flow, and never captures deferred Task faults. Ordinary `OpenScope()` and uncaptured reporting keep their behavior.

Both script backends retain at most 32 distinct overrun entry names per Engine, counting repeats while preserving independent maximum execution and lock-wait times. `TakeScriptOverruns()` drains that buffer. The client drains before `OnLoop` and dispatches `OnScriptOverrun(entry, execution, lockWait, count)` outside the buffer lock; the server drains it on every synchronization tick and, with an agent host, publishes each record as the `server.script_overrun` agent event (see [agent host](../project/agent-host.md)) instead of a script event; the mapper does not drain. An overrun caused by a subscriber waits for the next drain. Nothing is reported below `Script.OverrunReportMs`, the one threshold of all backends, or under a debugger. The log reports an overrun the same way: the first overrun of an entry is written at once and its repeats become one summary line per window.

The Managed backend resolves the entry name through Mono only when execution or lock wait reaches the reporting threshold.

`InteropProbe` compares runtime invoke, classic thunk, and `UnmanagedCallersOnly` transports where the runtime supplies them, then measures production dispatch and its synchronization, attachment, and overrun-report components. Each series verifies delivery and arguments and reports GC handles, metadata lookups, managed objects, wrapper construction, and—under Tracy—native allocations per call. Counters are thread-local and disabled outside a measured stretch. Latency is evidence for a quiet-host comparison, not a shared-CI threshold; allocation and delivery counts are hard assertions.

Both `UnmanagedCallersOnly` entries initialize together; the probe reports their cost after a benchmark.

When `FO_TRACE_ENABLED` and the `Script` category are enabled, the backend installs a Mono profiler immediately after runtime initialization and before any entry assembly executes. Method-call instrumentation is restricted to registered game assembly images and methods with metadata tokens; runtime plumbing and generated wrappers stay out of the call tree. JIT zones are not image-filtered because a handler's first invocation pays for every method it reaches. The hook requests `ENTER | LEAVE | EXCEPTION_LEAVE`, deliberately not `TAIL_CALL`: Mono can eliminate a self tail call without a matching enter event, so treating that notification as an ordinary leave would close the caller's zone. An exceptional or inlined leave closes the per-thread zone stack down to the method Mono names.

Method names and source locations are resolved once into a process-wide table shared by all managed backends and then read under a shared lock. Zone names omit parameter lists and commas because Tracy's CSV hotspot exporter does not quote that field. Mono profiler callbacks are `noexcept` C-ABI boundaries and must never unwind through JIT-generated code. See [Profiling](../quality/profiling.md#managed-script-zones) for how to read these zones beneath a `Script execution overrun` entry.

`Script.ManagedInterpreterOnly = True` makes a desktop application run its scripts through the Mono interpreter, the only execution mode the browser has. Profile the same scene with and without it to see which script and glue code an interpreter-only target pays for, using the usual native tools. The first script backend of the process fixes the mode, the baker ignores the setting, and the absolute times are not browser times: WebAssembly runs the interpreter itself slower than a native build does.

Use the generated solution/project for IDE navigation and Roslyn diagnostics. `buildtools.py managed-project-path <main>.fomain --build-dir <build-dir>` prints where `ManagedScriptBaker` wrote them, and `--open` opens the solution; see [Locate the generated managed project](../project/content-and-diagnostics-tools.md#locate-the-generated-managed-project). Debug native startup and P/Invoke at the host process boundary; debug managed behavior with runtime logs and focused callbacks unless the embedding project provides a qualified managed debugger attachment workflow. The AngelScript UDP debugger does not debug C# and its settings should not be presented as a managed debugger.

First diagnosis routes:

| Symptom | Inspect first |
| --- | --- |
| Generated type or member is missing | Metadata input, target selection, and `ManagedScriptBaker` diagnostic. |
| Build sees stale API | Generated directory selection and `CompileManagedScripts` dependency. |
| Assembly builds but runtime loads none | Baked pack selection and published `Assemblies/Assemblies-<target>/` resources. |
| Works natively but not on Web/Android | Target-specific runtime payload and platform build, not the host SDK output. |
| Continuation never resumes | Captured `ScriptSynchronizationContext`, frame pump, and forbidden ThreadPool escape. |
| Native API fails after `await` | Entity liveness and reacquired synchronization cover. |
| Callback cannot be registered | Required marker attribute and exact generated delegate signature. |
| Package starts with missing framework type | `ManagedRuntime/runtime.manifest` and target-specific pack replacement. |
| `CS8103` stops the script compilation | String literals exceed the 16 MB heap; set or lower `ManagedScript.DataSectionStringLength`. |
| ABI bind fails before module initialization | Stale generated `*Abi.gen.cs`, native manifest/hash mismatch, or a skipped managed rebuild. |
| A wrapper unsubscribe leaves the callback active | Subscription ownership on the native entity and delegate equality; do not keep wrapper-local event state. |
| `FOENTRY*`, `FOVERIFY*` or `FOSTATIC001` fails the build | The rule's contract and the `.editorconfig` severity in [Engine-Contract Analyzers](../project/engine-contract-analyzers.md). |

## Session snapshots

A native server snapshot blocks while engine-dispatched Managed `Task` work or script continuations remain pending. Completion, fault and cancellation release task accounting; queued continuations remain blockers until processed. A simulation pause keeps frame-driven continuations queued while publishing frozen frame/synchronized time. It does not serialize C# statics, object graphs or detached background work: the embedding controller must persist or reject that state through its own eligibility checks. See [server pause and snapshots](../../explanation/runtime/server.md).

## Validation matrix

| Change | Required evidence |
| --- | --- |
| Managed CoreScripts or backend | C# style from `Source/.clang-format` (fixtures too), CoreScripts tests, generated project build, native unit tests. |
| Dynamic assemblies or live compiler | `test_managed_dynamic_assemblies.py`, `test_managed_script_compiler.py`, target package/closure check, and an embedding-project runtime authorization and execution test. |
| Patch-point weaving or live patches | `test_managed_patch_points.py`, managed baker/incremental inputs, exact target bake, and embedding-project application/revert/authorization tests on each enabled side; profile the target runtime separately. |
| Synchronization failures | `FOnline.Sync.Tests.csproj`, analyzer tests, and the embedding-project subscriber/log behavior. |
| Generated API shape or native export | Codegen, managed baker, generated diff, API contract diff and tests for each backend that shares the contract. |
| Attribute, event, callback, timer, or named call | Managed reflection/registration test plus the owning native/runtime dispatch. |
| Mutable collection event arguments | `test_managed_event_collections.py` with real native inputs, native collection-proxy unit tests, and the affected tool/game event. |
| Async scheduler | `test_managed_async_callbacks.py`, backend-isolation/frame-pump tests, and an embedding-project awaited gameplay path. |
| Entity-cover contract | Roslyn analyzer tests, warning-free managed build, and the owning synchronized server behavior. |
| Runtime/cache/thread attachment | Managed baker/backend native tests plus repeated multi-instance startup/shutdown. |
| Native RefType ownership or finalization | `test_managed_ref_type_lifetime.py`, generated constructor/reference adapters in `Test_ManagedScriptBaker`, exact-role compilation, and native holder/runtime shutdown acceptance. |
| Indexed ABI, callback adapters, or wrapper caches | `Test_ManagedScriptBaker`, aligned-frame/native backend tests, `InteropProbe.VerifyTransports`, allocation counters, and the exact target runtime. |
| Package or updater | Runtime-payload and packaging tests, exact target package inspection, startup from the packaged artifact, and update replacement. |
| Platform claim | Configure/build, target payload, process/device/browser smoke, and project acceptance for that platform. |

The optional `test_managed_event_collections.py` probe builds both entry and host assemblies from Engine sources and compiles the complete production backend with an existing GCC/Clang Ninja unit build. Set `FO_MANAGED_EVENT_BUILD` to that Managed-enabled build and `FO_MANAGED_EVENT_RUNTIME` to its prepared host runtime, including `runtime.manifest`; `FO_MANAGED_EVENT_CONFIG` selects a multi-config build configuration and defaults to `RelWithDebInfo`. Run `python -m pytest -q BuildTools/tests/test_managed_event_collections.py` from the Engine root. With no build selected, the native tests are skipped; a configured incomplete build/runtime fails qualification. The same behavioral test exercises list and dictionary replacement, a subsequent subscriber, clearing, native order, const rejection, forced GC, the outer `BaseEngine` context, and clean shutdown. A temporary backend copy without collection writeback must fail. This probe covers integer lists and string/integer dictionaries; entity payloads, server synchronization, and other platform toolchains still require their owning runtime tests.

At minimum, run the focused Python managed suites under `BuildTools/tests/test_managed_*.py`, the analyzer test project, CoreScripts tests, `Test_ManagedScriptBaker.cpp`, the generated embedding-project unit-test target, `CompileManagedScripts`, and the affected bake/package/runtime path. A dry-run baker marker, a successful `dotnet build`, and a native process-start smoke prove different layers and must be reported separately.

## Migration from AngelScript

A source port is complete only when declarations, generated API use, lifecycle, callbacks, named calls, synchronization, tests, resource inputs, packages, and runtime evidence have all moved. Deleting `.fos` files without removing the AngelScript baker or adding the Managed pack leaves a project with no active gameplay scripts.

Preserve public metadata names, remote-call wire declarations, property layouts, persisted identifiers, and behavior unless the migration deliberately changes them. Backend-neutral metadata should not change merely because syntax changed. Run both sides during a controlled comparison only when the project has explicitly designed that lane; do not ship two handlers for the same event or remote call accidentally.

Replace AngelScript `[[ModuleInit]]`, `[[Event]]`, `[[Async]]`/`Yield`, and dynamic synchronization comments with the managed `[ModuleInit]`, `[Event]`, `Task`/`ScriptTask.Delay`, and cover-attribute/analyzer contracts. Port Engine-provided helpers by semantics, not by transliterating syntax or retaining no-op compatibility shims.

## Project documentation boundary

Every managed embedding project should document:

- selected backend options, SDK/runtime pin, configured source roots, extra references, analyzers, and generated directory;
- project namespace and source layout, generated inputs, formatter/style gates, and how to open the generated project;
- module catalog, authority boundaries, project attributes, higher-level libraries, and mutable-state owners;
- exact compile, bake, test, package, launch, browser/device, and update commands;
- migration status, intentionally unsupported shapes, platform qualification, and operational rollback.

The Engine guide defines reusable behavior; a project's documentation must say how that behavior is configured and proven in that repository.

## Maintenance triggers

Reconcile this page and its Russian mirror when any of these change:

- `FO_MANAGED_SCRIPTING`, managed CMake targets, toolchain setup, or generated project structure;
- `ManagedScript.*` and `Script.Managed*` settings or `ManagedScriptBaker` discovery/output;
- CoreScript attributes, marshalling shapes, generated wrappers, events, remote calls, or named invocation;
- continuation scheduling, thread attachment, load-context isolation, exception accounting, or shutdown;
- synchronization-cover attributes or analyzer diagnostics;
- runtime payload composition, cache restoration, packaging, updater substitution, or platform support.

Also regenerate affected CMake, helper-CLI, package, API, public-contract, translation, site, search, and agent-delivery artifacts in their documented dependency order.

## Source paths inspected

- `Source/Common/ScriptSystem.*`
- `Source/Common/Settings.inc`
- `Source/Scripting/Managed/`
- `Source/Scripting/Managed/CoreScripts/NativeRefTypeLifetime.cs`
- `Source/Tools/ManagedScriptBaker.*`
- `Source/Applications/ManagedScriptBakerApp.cpp`
- `BuildTools/cmake/stages/Init.cmake`
- `BuildTools/cmake/stages/Applications.cmake`
- `BuildTools/cmake/stages/ScriptsAndBaking.cmake`
- `BuildTools/cmake/stages/ThirdParty.cmake`
- `BuildTools/cmake/stages/Packages.cmake`
- `BuildTools/managed_runtime_payload.py`
- `BuildTools/package.py`
- `BuildTools/tests/test_managed_*.py`
- `Source/Tests/Test_ManagedScriptBaker.cpp`
