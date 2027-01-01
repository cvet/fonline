---
layout: default
title: Native, AngelScript, and Managed C# Debugging
locale: en
document_id: debugging
permalink: /Docs/en/troubleshooting/debugging.html
---

# Native, AngelScript, and Managed C# Debugging

This is the Engine-owned route for diagnosing native failures, mixed native/script stack traces, fatal-process diagnostics, Visual Studio data inspection, live AngelScript execution, Managed C# compile/load/callback failures, and native C++ script libraries. It follows the current build configurations, platform helpers, exception and stack-trace implementation, AngelScript endpoint, managed baker/runtime sources, bundled VS Code adapter source, Engine tests, and checked embedding-project evidence.

An embedding project owns concrete target names, executable paths, working directories, bake prerequisites, sub-configs, credentials, crash-storage policy, editor installation, and the scenario that reproduces its game bug.

## Fast route decision

- Choose a native debugger for crashes, native exceptions, memory, threads, or
  a mixed stack whose owning frame is C++.
- Choose the AngelScript debugger for live script stepping and variables. The
  current Engine contract requires `AngelScript.DebuggerEnabled`, exposes a TCP
  endpoint on a process-selected port in `43000..44999`, and uses UDP port
  `43001` for discovery; the project owns editor wiring and remote-access policy.
- For Managed C#, start with Roslyn/MSBuild diagnostics, the generated `.gen.sln`,
  managed baker/runtime logs, and a focused managed test. The AngelScript `fos`
  adapter does not debug C#; attach a compatible native/managed debugger only
  after matching the generated sources, assemblies, runtime payload, and symbols.
- For native C++ script modules, use the native debugger with the symbols of the
  role library; see [Native C++ script libraries](#native-c-script-libraries).
- Choose a focused Engine or project test when the failure is deterministic and
  the changed contract can be observed without an interactive attach.

An attach is diagnostic evidence. Keep the original reproduction and add a
repeatable regression route after the cause is fixed.

## Contract status

This page describes the current reusable Engine contract. Engine source and Engine-owned tests are normative. Last Frontier and FOnline TLA are pinned workflow evidence only; their launch names, binary prefixes, ports beyond Engine defaults, test suites, and product policy do not extend Engine support.

Debugging has four separate evidence layers:

1. a reproducible failure and complete original log;
2. a matching binary, runtime libraries, and native symbols;
3. live debugger or AngelScript attach evidence from the failing execution;
4. a focused regression test or repeatable project scenario after the diagnosis.

A readable stack is not proof that the executable, symbols, and source came from the same build. A successful attach is not proof that the debugger control being displayed is implemented by the live Engine transport.

## Scope and authority

The Engine owns:

- build-configuration semantics, compiler/linker symbol flags, sanitizer variants, and generated application targets;
- `is_run_in_debugger`, `break_into_debugger`, native stack capture/resolution, exception callbacks, crash handlers, and the diagnostic self-test;
- mixed stack layers of AngelScript, Managed C# and native code, and the current AngelScript debugger endpoint;
- Managed C# baker/runtime diagnostics, generated project ownership, and the boundary between Engine logging and external managed-debugger tooling;
- MSVC Natvis/NatJMC files attached to generated solutions;
- the `BuildTools/angelscript-debugger` adapter source and its declared VS Code configuration schema;
- focused native tests for stack-trace and exception behavior.

The embedding project owns:

- which application, configuration, resource set, database, account, and gameplay route to launch;
- `.vscode/launch.json`, task dependencies, editor-extension installation, and multi-process naming;
- native dump collection, retention, privacy, upload, symbol-store, and incident policy;
- gameplay/script regression suites and release-platform qualification.

Web and Android have additional runtime boundaries. Use [Web Build, Packaging, and Browser Debugging](../how-to/platforms/web-debugging.md) or [Android Build, Packaging, and Device Debugging](../how-to/platforms/android-debugging.md) after proving that the symptom is platform-specific.

## Source paths inspected

The current contract was re-derived from:

- `BuildTools/cmake/stages/Init.cmake`, `EngineSources.cmake`, and `ThirdParty.cmake`;
- `BuildTools/cmake/helpers/Build.cmake` and `BuildTools/cmake/helpers/State.cmake`;
- `BuildTools/natvis/essentials.natvis`, `unordered_dense.natvis`, and `fonline.natjmc`;
- the GLM, ImGui, small-vector, and ufbx visualizers under `ThirdParty/`;
- `Source/Essentials/BasicCore.cpp`, `StackTrace.*`, `BaseLogging.*`, `FatalError.*`, `ExceptionHandling.*`, and `Logging.cpp`;
- `Source/Common/DiagnosticSelfTest.cpp` and `Source/Frontend/ApplicationInit.cpp`;
- `Source/Scripting/AngelScript/AngelScriptBackend.cpp`, `AngelScriptContext.cpp`, `AngelScriptGlobals.cpp`, `AngelScriptHelpers.cpp`, and `AngelScriptDebugger.*`;
- `Source/Scripting/Managed/ManagedScriptBackend.*`, `ManagedRuntime.*`, `ManagedScripting.*`, `ManagedHost/ManagedLoadContextHost.cs`, `CoreScripts/ScriptSynchronizationContext.cs`, and `Analyzers/SyncCoverAnalyzer.cs`;
- `Source/Tools/ManagedScriptBaker.*`, `Source/Applications/ManagedScriptBakerApp.cpp`, and `Source/Tests/Test_ManagedScriptBaker.cpp`;
- `Source/Scripting/Native/NativeScripting.cpp`, `NativeScriptHost.*`, `Sdk/NativeScriptSdk.h`, and `Source/Tools/NativeScriptBaker.cpp`;
- `Source/Common/Settings.inc`;
- `Source/Tests/Test_StackTrace.cpp`, `Test_ExceptionHandling.cpp`, and `Test_AngelScriptBuiltins.cpp`;
- `BuildTools/angelscript-debugger/package.json` and its TypeScript sources;
- exact project snapshots in `BuildTools/ExternalProjectEvidence.json`.

## Evidence layers and support matrix

| Surface | Current Engine capability | Evidence limit |
|---|---|---|
| Windows native | MSVC/clang-cl application targets, PDB emission outside `MinSizeRel`, debugger detection, `DebugBreak`, Engine SEH diagnostics, generated MSVC visualizers | The Engine does not create or retain minidump files or operate a symbol server. |
| Linux native | Debug information outside `MinSizeRel`, `-rdynamic`, `--build-id`, GDB/LLDB-compatible binaries, `/proc/self/status` debugger detection, signal/terminate diagnostics | Core-dump enablement, collection, symbol storage, container permissions, and retention are host/project policy. |
| macOS native | Debug information outside `MinSizeRel`, `-rdynamic`, `sysctl(P_TRACED)` detection, debug trap, Engine signal diagnostics | No checked Engine LLDB launch profile, crash-report archive, or release qualification is supplied. |
| AngelScript runtime | Loopback-by-default TCP endpoint, UDP discovery, line breakpoints, pause/continue/step, script stack, read-only local values, stop/abort/error events | No authentication, encryption, published VSIX, pinned adapter dependency lock, live endpoint CI, global-value inspection, expression evaluation, or state mutation contract. |
| Managed C# runtime | Roslyn/MSBuild compile diagnostics, generated source/project/solution, managed baker and runtime logs, native host frames, load-context and scheduler tests, and standard debugger-compatible assemblies | Engine ships no C# editor adapter, launch profile, symbol server, debugger-driven hot reload, or live managed-debugger acceptance gate. The `fos` adapter is AngelScript-only. |
| Native C++ script libraries | Native frames in the unified trace, symbols in every build configuration of the library, overrun reports, `Test_NativeScripting.cpp` | No script stack layer, editor adapter, or launch profile. An exception that crosses the library boundary keeps its message, not its throw stack. |
| Mixed stack in logs | Script layers plus native frames, origin/catch distinction, safe crash-path output and process-local resolution cache | Native symbol quality depends on the exact binary, libraries, debug data, platform unwinder, and execution mode. MemorySanitizer and ThreadSanitizer disable native stack capture. |

`Source/Tests` validates stack and exception primitives. It does not currently exercise a real TCP/UDP AngelScript attach session. Project static checks and launch profiles prove integration shape, not the live protocol end to end.

## Fast route selection

For a runtime-facing script failure, debugger route selection starts with the owning frame: native C++ needs matching native symbols, AngelScript execution needs its script adapter, and Managed C# failures need the managed diagnostics and assemblies. Use a focused test when the boundary is reproducible without live stepping.

| Symptom family | Start with | Proof boundary |
|---|---|---|
| Native assertion, C++ exception, signal, SEH failure, or lifecycle invariant | Matching native symbols, original log, then the smallest native target under a debugger | Focused `Source/Tests/Test_*.cpp` case when the boundary is reusable. |
| Script compile, binding, remote-call, or nullability failure | [Scripting Runtime](../explanation/scripting-runtime/) and [Testing](../contributing/testing/) before live attach | Minimal compile/bake fixture or owning test; use attach only for execution-state questions. |
| AngelScript breakpoint, stepping, script stack, or local value | Development config with `AngelScript.DebuggerEnabled = True`, then a `fos` attach profile | Verified breakpoint/stop at the intended process and source revision. |
| Managed C# compiler/analyzer failure | First diagnostic in `CompileManagedScripts`, generated `.gen.csproj`/`.gen.sln`, and the configured source/reference/analyzer set | Reproduce with the same `ManagedScript.TargetFramework`, SDK, assemblies, and generated API. |
| Managed C# load, callback, async, or lifetime failure | Managed baker/runtime log plus a focused `Test_ManagedScriptBaker` or `test_managed_*.py` case | Match content-hashed assemblies, runtime payload, backend load scope, target role, and continuation context before interactive attach. |
| Native C++ script compile, load, or callback failure | First compiler diagnostic of the bake, or the `ScriptSystemException` that names the role and library; then the native debugger with the library symbols | `Source/Tests/Test_NativeScripting.cpp`, or the failing module of the same bake. |
| Mixed script/native exception | Engine log's unified trace first, native debugger second | Preserve throw origin and catch site; isolate the reusable boundary in a native test. |
| Memory corruption, race, uninitialized read, or undefined behavior | The narrow supported sanitizer configuration before manual watch-window inspection | Reproducer under the owning sanitizer lane; debugger evidence supplements it. |
| Client host/runtime load failure | [Client Runtime Split and Updater](../explanation/runtime/client-updater.md) | Host/runtime ABI and selector tests before gameplay diagnosis. |
| Browser or Android failure | Platform guide after generic native/script behavior is ruled out | Browser/device evidence for the exact package. |

## Build configurations and symbols

`BuildTools/cmake/stages/Init.cmake` defines the reusable configuration contract. `expr_DebugInfo` is true for every native configuration except `MinSizeRel`:

- MSVC-compatible builds add `/Zi` and link with `/DEBUG:FULL` when debug information is enabled;
- Linux and macOS use `AddNativeOptimizationFlags`, which adds `-g` under the same condition;
- Linux and macOS add `-rdynamic`, which exports executable symbols to the dynamic linker;
- Linux links with `--build-id`, so a module without symbols is still identified by its GNU build id;
- Linux compiles with `-fstack-clash-protection` and, in optimized configurations, with `_FORTIFY_SOURCE=3`; sanitizer configurations use neither. A copy that would overrun an object of a known size stops the process with `*** buffer overflow detected ***` and `SIGABRT`, so read the frame that called the `__*_chk` function;
- Linux links with `-z relro -z now`. The loader resolves every function at start, so a missing library symbol stops the process before `main` or fails `dlopen` instead of failing at the first call;
- MSVC `Debug` and `RelWithDebInfo` also receive `/JMC`;
- MSVC-only `Release_Debugging` derives from `RelWithDebInfo` and adds `/dynamicdeopt` plus `/DYNAMICDEOPT`.

Do not use `MinSizeRel` for a diagnosis that requires source-level native frames. Do not mix a PDB, dSYM/DWARF file, executable, client runtime library, or native extension from different builds, even when names and commit labels look similar.

### Debug symbols are not debug semantics

`FO_DEBUG=1`, `DEBUG`, and `_DEBUG` are emitted only for `Debug`, `Debug_Profiling_Total`, `Debug_Profiling_OnDemand`, and `Debug_San_Address`. Other configurations receive `NDEBUG` and `FO_DEBUG=0`, even though most still carry debug information.

This distinction matters:

- `RelWithDebInfo` is normally the best first reproduction for release-like behavior with symbols;
- `Debug` changes assertions, CRT selection, optimization, and timing and can hide or expose a different failure;
- `Release_Ext` is the full-optimization/LTO route and still has native debug information, but stepping and local inspection may be degraded;
- `Release_Debugging` is an MSVC-specific dynamic-deoptimization route, not a cross-platform configuration name.

### Windows

Use Visual Studio or a `cppvsdbg` profile with the exact generated executable, sibling runtime libraries, native extensions, and PDBs. Keep the working directory at the embedding-project root unless its generated config explicitly says otherwise. Break on thrown C++ exceptions only when the exception itself is unexpected; expected throw-as-signal paths can be diagnosed at their reporter or invariant boundary.

Generated MSVC projects include Engine Natvis and NatJMC inputs automatically. A copied executable without its matching PDB and libraries is not a complete diagnostic artifact.

### Linux

Use GDB or LLDB against the exact executable and shared objects. Preserve the original environment, working directory, config, resource paths, and allocator/sanitizer selection. The Engine adds `-rdynamic`; non-PIE is used for most normal executable routes, while baker/client-library and MemorySanitizer-related targets have relocation requirements that differ.

When a crash occurred outside the debugger, retain the Engine log before attempting a second run. An OS core is additional evidence only when the host was configured to produce and preserve it.

### macOS

Use LLDB with the matching executable, libraries, and debug data. `is_run_in_debugger` checks `P_TRACED` through `sysctl`, and `break_into_debugger` uses `__builtin_debugtrap`. The Engine source is capable of native symbol/stack diagnostics, but the repository does not currently claim a checked macOS editor profile or crash-artifact lane.

### Sanitizer and platform limits

Use [Testing](../contributing/testing/) for the exact sanitizer matrix. The main debugging interactions are:

- MSVC supplies `San_Address` and `Debug_San_Address`;
- native Clang supplies Address, Memory, Memory-with-origins, Undefined, Thread, DataFlow, and Address+Undefined configurations where the toolchain supports them;
- `FO_MANAGED_SCRIPTING` excludes the Memory, Memory-with-origins, and Thread configurations, because the embedded Mono runtime is not instrumented;
- AddressSanitizer, MemorySanitizer, and code-coverage builds switch AngelScript to `AS_MAX_PORTABILITY` so native call trampolines do not defeat instrumentation or terminate while an instrumented frame unwinds a registered-function exception;
- MemorySanitizer and ThreadSanitizer builds compile the stack/exception layer with `HAS_NATIVE_TRACE=0`; expect sanitizer diagnostics, not the normal native mixed-stack contract;
- sanitizer timing, allocation, stack size, and calling-convention behavior differ from a release build, so reproduce the original configuration as well.

## Native debugging

### Launch, attach, and reproduce

1. Record the exact Engine revision, embedding-project revision, target, configuration, config/sub-config, command line, working directory, and resource revision.
2. Preserve the first failing log and any OS diagnostic before adding logging or changing build mode.
3. Reproduce in `RelWithDebInfo` with matching symbols unless debug-only semantics are the subject of the bug.
4. Launch under the native debugger when the Engine's debugger-aware behavior matters. Late attach can observe process state, but it does not refresh the Engine's cached debugger-presence decision.
5. Stop at the narrow invariant, throw site, sanitizer report, or faulting instruction. Inspect the full thread set, not only the selected frame.
6. Reduce the failure to the smallest Engine test or project scenario that preserves it.
7. Re-run the original configuration after the fix; a Debug-only success is not release-like acceptance.

### Exceptions, assertions, and memory failures

`exceptions::report_and_continue` records a non-fatal caught exception and breaks into an attached debugger that was detected at startup. `exceptions::report_and_exit` and `FO_STRONG_ASSERT` record diagnostics, break the same way, and end the process with a failure status. In an unattended process, `Common.FatalOnReportedError = True` makes a non-fatal report request a failed exit too; `Common.ReportedErrorDialog` controls the error dialog of an interactive one. See [Application initialization](../explanation/rendering/#application-initialization). The exception-safety tier model and entity-lifecycle throw-as-signal rules live in [Exception Safety](../contributing/coding-contracts/exception-safety.md).

AngelScript `throw(...)` and `verify(...)` context arguments are formatted by `GetScriptObjectInfo()`. Entity handles include the declared script type, entity name, runtime id, and proto id, or `<none>` when no proto exists, so production exceptions identify the involved objects instead of reporting only a base type such as `Critter` or `AbstractItem`. Primitive, enum, string, and null context values keep their compact representation. `Test_AngelScriptBuiltins.cpp` pins this entity context through the real global `throw` binding.

Use break-on-throw carefully. AngelScript bindings and engine lifecycle code can throw as part of an intentional reporting path. Start from the log's fixed message and context parameters, then place a focused breakpoint at the owning invariant or reporter. For memory corruption, prioritize ASan/MSan/UBSan/TSan evidence and the first invalid access over a later secondary assertion.

### Core and minidump boundary

The Engine writes crash diagnostics to its log. It does not currently create Windows minidumps, configure Linux core limits, collect macOS crash reports, upload dumps, or manage a symbol store.

An embedding project or operator may add those facilities, but must define:

- exact executable/library/symbol provenance;
- dump enablement and storage location;
- retention, access control, encryption, and deletion;
- treatment of credentials, player data, chat, network buffers, and memory-resident secrets;
- upload failure behavior and incident ownership;
- a restore/replay procedure that does not require production credentials.

Do not describe a platform's default crash reporter as an Engine-owned guarantee.

## Debugger detection and debugger breaks

`is_run_in_debugger()` is process-cached on its first call:

- Windows uses `IsDebuggerPresent()`;
- Linux reads `TracerPid` from `/proc/self/status`;
- macOS queries `KERN_PROC_PID` and tests `P_TRACED`.

`break_into_debugger()` emits `DebugBreak`, `__builtin_debugtrap`, or `SIGTRAP` only when that cached result is true. Because exception handling asks this question during early process initialization, launching outside a native debugger and attaching later is not guaranteed to make Engine-triggered breaks active.

When a debugger is detected at startup, the Engine does not install its fatal signal/SEH handlers. This lets the native debugger receive the fault directly, but it also means the normal out-of-debugger fatal crash-to-log path is not the evidence to expect from that run. Preserve one non-debugger crash run when the crash-log contract itself is under test.

The AngelScript debugger is independent of `is_run_in_debugger`; attaching the `fos` adapter does not make the process native-debugger-aware.

## Native C++ script libraries

Projects built with `FO_NATIVE_SCRIPTING` compile their script modules into one library per role. The native debugger steps through these modules like through other C++ code; [Native C++ Scripting](../how-to/scripting/native-cpp.md) owns the backend itself.

- The baker builds the libraries in the configuration that `NativeScript.BuildConfig` names, `RelWithDebInfo` by default. Set `Debug` when optimized code hides locals.
- The generated project is in `NativeScript.GeneratedDir`, or in `GeneratedSource/NativeScripts` of the build directory when the setting is empty. Its `Build/Output/` holds the libraries with their symbols: a PDB on Windows, debug information inside the library elsewhere.
- A process does not load the library from that directory. It restores a copy from the resource pack to `NativeScripts/<content hash>/` in the cache directory (`Common.CachePath`) and loads the copy. Add `Build/Output/` to the debugger symbol path when the debugger does not find the PDB. A role linked statically has no library; its symbols are those of the executable.
- The library is never unloaded or reloaded. Rebake and restart the process to run changed modules.
- Only the C boundary connects the library to the Engine. An exception that leaves a callback, or an Engine error that returns to the library, crosses it as message text. The report shows the stack of the side that raised it again, so break on the C++ throw to see the origin.
- `NativeScript.OverrunReportTime` logs `Script execution overrun` and `Script lock wait overrun` for slow callbacks. A process that started under a native debugger and an Engine built with `FO_DEBUG=1` do not log them.

## Visual Studio Visualizers

Generated MSVC solutions attach these visualizers without a manual Visual Studio install step:

- `BuildTools/natvis/essentials.natvis`: Engine borrow/owner pointers, `propagate_const`, stack data, engine exceptions, hashed strings, colors, positions, and time values;
- `BuildTools/natvis/unordered_dense.natvis`: `ankerl::unordered_dense` tables and segmented vectors;
- `BuildTools/natvis/fonline.natjmc`: Engine Just My Code classification;
- vendored visualizers for GLM, ImGui, `gch::small_vector`, and ufbx.

`BuildTools/cmake/stages/EngineSources.cmake` attaches the Engine visualizers, and `ThirdParty.cmake` attaches supported dependency visualizers only for MSVC-generated projects. Natvis improves inspection; it does not change object lifetime, pointer validity, or optimizer behavior.

## Visual Studio Solution Folders

For MSVC CMake generators, a target should be created while its intended `CMAKE_FOLDER` is active. Repository helpers and the final regrouping pass place application, command, core-library, and third-party targets in generated solution folders. Folder placement is navigation only and has no effect on symbols or linkage.

## Quick Validation

1. Build a narrow native target outside `MinSizeRel` and confirm its matching symbol artifact exists.
2. Launch it under the native debugger from the embedding-project root.
3. Inspect an Engine pointer and `stack_trace::data`; confirm the appropriate visualizer is loaded on MSVC.
4. Trigger or stop at a controlled exception/assertion path and compare the debugger location with the Engine log.
5. Run a second out-of-debugger diagnostic self-test only in an isolated workspace when the crash-log route itself must be proved.

## Stack Trace Architecture

The Engine captures a bounded native return-address array and optional pre-resolved script layers in `stack_trace::data`. Native symbol resolution is deferred until formatting or explicit resolution. Resolved native frames are cached process-wide by instruction address under a bounded cache so repeated reports do not reload the same symbol information unnecessarily.

Native capture uses bundled LLVM libunwind on Linux, system libunwind on macOS, Windows unwind tables on 64-bit and frame pointers on 32-bit; a crash can start from its saved POSIX/SEH register context. Linux symbolization reads only debug information through bundled libbacktrace, so a stripped module stays unresolved even though its dynamic symbol table survives; macOS uses `dladdr`, Windows DbgHelp with executable/module directories in its search path and without its export-table guesses. An unresolved frame retains `module+offset` for offline lookup: an image-relative offset on Windows, an ELF virtual address on Linux. A normal trace starts at its requesting caller; a crash trace starts at the faulting instruction. Managed entry birth stacks are saved as resume points and unwound only if a report needs them, while the opening frame remains active.

On macOS, resume-point storage reserves the system libunwind universal context of
167 64-bit words for both Intel and ARM64 builds. When resume contexts are enabled,
Linux and Windows keep their 72-word storage. The native compile-time assertion checks context size
and alignment against the unwinder headers used by the actual build.

Native call stacks come from platform capture when `stack_trace::get()` runs. `FO_TRACE_ZONE(Category)` is a separate, category-filtered Tracy timing zone, not a manual call-stack entry; see [placing zones](../how-to/quality/profiling.md#placing-zones).

### AngelScript bridge

`AngelScriptContext.cpp` registers a script stack provider without making Essentials depend on AngelScript headers. The provider walks the active context and parent context chain, resolves each function declaration and original `.fos` file/line through the preprocessor translator, and preserves the native birth anchors used to splice nested script re-entry into the native stack.

A call that suspends leaves its parent chain and keeps a text copy of the script frames of its callers, at most the 32 innermost ones. When the call resumes, its trace shows its own frames, then this copy, and the native stack of the thread that resumed it. The copy is made at the first suspension and does not change when the call suspends again.

Script frames are captured eagerly because an AngelScript context can be reused or changed after capture. The captured layers live behind immutable shared storage so copying an Engine exception remains noexcept.

### Managed C# bridge

`ManagedScriptBackend.cpp` registers its own provider under the name `Managed`. Providers are kept by name, so a build with both backends has both, and their layers nest by the depth of the native stack at which each script entry began. A native C++ script library needs no provider: its functions are native frames.

### Unified frame ordering

The formatted trace is most-recent first and can interleave native bridges with nested script layers:

```text
[Native] code below the active script/native bridge
[Script] active child context
[Native] bridge between child and parent contexts
[Script] parent context
[Native] caller and process entry
```

Simple traces with no native birth anchors place script frames before the native tail. `stack_trace::format` marks every frame `[Script]` or `[Native]`; safe crash output falls back to hexadecimal addresses when full resolution is unavailable.

### Traces without symbols

A release client may ship without symbols; packaging then keeps them in the server package, as described in [client updater packaging](../explanation/runtime/client-updater.md#packaging). Such a client reports frames that only those symbols resolve:

```text
Stack trace (most recent call first):
- [Native] Client.exe+0x1a2b30
- [Script] Scripts.Client!0x06000123+IL_0x1C
Modules:
- Client.exe 7A03F254FDCD46249EDAEDD6D92B911BC
- Scripts.Client 8D1E5C2A-0B7F-4E61-9A3C-2F5D7E1B6C40
```

A native frame names its module and offset. A managed frame of an assembly without debug information names its metadata token and IL offset; framework assemblies keep their method names. The `Modules:` table follows the trace and lists each such module once with its build identity: the CodeView GUID and age of a PE image, the GNU build id of an ELF module, the MVID of an assembly, or `?` when the module has none. `stack_trace::has_own_symbols()` reports whether the running binary resolves its own code; when it does not, the error message box shows the message alone, while the log and the exception callback keep the trace.

[`symbolize_stack.py`](../reference/helper-cli/commands.md#entry-helper-cli-symbolize-stack-3fc5a73901) resolves such a report against the symbol directories of the same build and prints function, file and line frames. Native frames need `llvm-symbolizer`; managed frames are read from the portable PDB of the assembly with the same MVID.

### API surface

| Function | Purpose |
|---|---|
| `stack_trace::get()` | Capture native addresses and currently available script layers. |
| `stack_trace::get_from_context(os_context, os_thread)` | Capture the stack of a crash from its saved register context. |
| `stack_trace::get_entry(deep)` | Resolve one unified frame by zero-based depth. |
| `stack_trace::resolve(st)` | Resolve and interleave all captured frames. |
| `stack_trace::format(st)` | Produce the human-readable mixed trace. |
| `logging::safe_write_stack_trace(st)` | Write through the low-allocation crash/log path with address fallback. |
| `stack_trace::clear_resolved_cache()` | Clear process-wide resolved native entries. |
| `stack_trace::get_resolved_cache_size()` | Inspect the current cache size for tests/diagnostics. |
| `stack_trace::has_own_symbols()` | Report whether the running binary resolves its own code; without symbols the error message box omits the trace. |
| `stack_trace::set_script_provider(name, provider)` | Install, replace, or, with an empty provider, remove the script provider of that name. |
| `stack_trace::has_script_provider(name)` | Observe provider registration in tests. |

`BaseEngineException` captures its origin trace at construction. This is why a later catch/report can retain the throw site instead of replacing it with only the reporter's stack.

### Exception reporting and deferred formatting

Both reporters in the `exceptions` namespace build a `stack_trace::catched_data`: an optional origin from `BaseEngineException` plus a fresh catch-site trace. Formatting uses the origin when present and marks the catch location; non-Engine exceptions have only the catch-site trace.

The callback set with `exceptions::set_callback` receives the message, the already-captured `stack_trace::catched_data`, and the fatal flag. Without a callback the report goes to the base log. Integrations that forward diagnostics must resolve/copy the data while its provenance is still known and must preserve script/native frame identity.

### Logging and crash-path primitives

Normal exception callbacks use the structured logging path. Immediate repeated exception messages are collapsed into a later count. Fatal and low-memory paths use synchronous base logging and `logging::safe_write_stack_trace`; if formatting or symbol resolution fails, raw addresses are retained instead of suppressing the report.

`Common.AsyncLogWrite` controls normal asynchronous log delivery. Fatal crash output suspends it and flushes synchronously so a headless process does not depend on `stderr` or an unfinished writer thread.

Explicit low-level fatal exits use `fatal::report_and_exit` or `fatal::report_strong_assert_and_exit` from `FatalError.cpp`; `FO_BASIC_STRONG_ASSERT` calls the latter. This early layer follows `StackTrace` and `BaseLogging`, writes one synchronous native report, and delegates only process termination to `exit_app(false)`, avoiding a reverse dependency on `ExceptionHandling`. Raw `exit_app(false)` remains status-only: controlled compiler/input failures can return a non-zero status without being mislabeled as crashes, while true fatal callers report before exiting.

### Crash-to-log guarantee and self-test

Outside a native debugger, the Engine's own handlers cover supported Windows SEH failures, POSIX fatal signals, and termination. POSIX signals capture from `ucontext_t`, write synchronously, restore the default action, and re-raise the signal. Windows SEH captures the exception `CONTEXT`; a reporter thread writes the report even if the faulting thread exhausted its stack. A second crash cannot recursively emit another report. Long-lived Engine worker threads install a POSIX alternate signal stack with `exceptions::install_crash_handler_stack()` so stack-overflow diagnostics have space to run; third-party-created threads need the same call before deeply recursive Engine work. AddressSanitizer keeps these handlers; MemorySanitizer and ThreadSanitizer builds leave crash reporting to the sanitizer runtime.

`FO_SELFTEST_CRASH` is an environment-only destructive diagnostic hook run during application initialization after logging and exception callbacks are ready. Supported base modes are `main_null_read`, `main_null_write`, `main_wild_write`, `main_bad_call` (a call through a null function pointer), `main_stack_overflow`, `main_fpe`, `main_abort`, `main_noexcept_throw`, `main_throw`, `main_strong_assert`, `main_basic_strong_assert`, `main_fatal_exit`, and `main_failure_exit`; replace `main_` with `thread_` to run the corresponding worker-style thread route.

Run it only against an isolated disposable process and workspace. It intentionally crashes or terminates the process. An unknown mode logs a warning and continues. The Engine repository does not itself provide a subprocess acceptance runner; checked Last Frontier evidence exercises the Linux headless route, but that project test is not normative Engine proof.

### Coverage

`Source/Tests/Test_StackTrace.cpp` covers provider registration, script-layer order, nested native/script interleaving, truncation, formatting, cache reuse/eviction behavior, individual entry lookup, safe writing, and throwing-provider containment. `Test_ExceptionHandling.cpp` covers Engine exception payloads, origin/catch behavior, callback replacement, and fatal/non-fatal reporter inputs.

A recoverable ImGui assertion carries only the stringified expression. `ImGuiExt::Init` therefore installs an error callback that logs `ImGui error in window '<name>': <message>` immediately before the assertion fires. For an unbalanced `Begin`/`End` in a headless client or mapper test, use that line to identify the owning window; ImGui's own debug log is unavailable because `IMGUI_DISABLE_DEBUG_TOOLS` is enabled.

The current Engine suite does not open the AngelScript TCP/UDP endpoint, attach the VS Code adapter, validate Natvis in Visual Studio, or execute every crash mode as a subprocess. Those are explicit integration gaps, not implied by the native unit-test result.

## Network latency emulation

`Network.ArtificalLags` (milliseconds, `0` disables) delays both inbound and outbound client batches in `ClientConnection::ProcessConnection`. Each batch independently samples `ArtificalLags / 2 .. ArtificalLags`; `Network.ArtificalLagsJitter` adds another `0 .. jitter` milliseconds. The emulation delays delivery but does not throttle the network pump.

The client reads both settings when it creates its connection. To change the delay of a live client, for example for one step of a test, call `Game.SimulateLinkDelay(delayMs, jitterMs)` in a client script. The new values stay in force until the next call, through a reconnect too, and zeros remove the delay.

Both directions are required to reproduce authority divergence. Inbound delay makes the client learn server state late; outbound delay makes the server learn client actions late. Because related messages receive independent samples, their delay difference produces divergence even though a truly fixed equal delay would cancel. Use a modest base and larger jitter to model occasional stalls.

Server-to-client movement includes an `offset_time`, allowing the client to fast-forward a late movement. A client's order carries the time it was given. `Process_Move` starts an order that the link's usual transit has delayed from the server's current frame time, so the authoritative critter trails the client by roughly one-way delay while walking. An order later than that by at least `Network.MoveLateCatchUpMinMs` starts with its age on the clock. Settings participate in the generated compatibility hash; adding or renaming one does not require a manual compatibility-marker edit.

## AngelScript debugger

### Enablement and runtime cost

Set `AngelScript.DebuggerEnabled = True` only in a development config or command-line override. The default is `False`. When enabled, `AngelScriptBackend` retains line cues, disables bytecode optimization, creates the endpoint, and installs a line callback on script contexts.

This changes script build/execution characteristics and adds line-processing overhead. Do not enable it in production, benchmarks, or acceptance runs that claim normal script performance. The AngelScript compile-time `AS_DEBUG` define follows native Debug configurations and is separate from the runtime `AngelScript.DebuggerEnabled` setting.

### Endpoint and discovery contract

The runtime:

- binds TCP to `AngelScript.DebuggerBindHost`, whose Engine default is `127.0.0.1`; an empty value also binds loopback, so listening on all interfaces requires an explicit `0.0.0.0`;
- selects one port in `43000..44999`, starting from `process_id % 2000`;
- advertises a newline-delimited JSON protocol version `1`;
- answers UDP probe `fos-debug-discover-v1` on port `43001`;
- advertises process id as `<pid>:<tcp-port>` and target role as `server`, `client`, or `mapper`;
- accepts one active TCP debug session at a time.

The VS Code attach configuration accepts `processId`, a direct `endpoint` such as `tcp://127.0.0.1:43042`, `discoveryPort` (default `43001`), and `discoveryTimeoutMs` (default `800`). Desktop discovery requires Node.js UDP support. The current Engine endpoint is TCP only even though the adapter parser also recognizes pipe and Unix-socket endpoint strings for other transports.

### Attach capability matrix

| VS Code action | Live Engine attach status | Notes |
|---|---|---|
| Discover/select server, client, or mapper | Supported | Use the advertised `<pid>:<port>` when several instances exist. |
| Line breakpoint | Supported | The Engine keys breakpoints by source file basename, so duplicate `.fos` filenames are ambiguous. |
| Pause / continue | Supported | Pause takes effect at the next AngelScript line callback, not while no script line is executing. |
| Step in / over / out | Supported | Operates on script context depth and original preprocessor-resolved lines. In a call that was resumed after a suspension, a step past the end of the call does not stop in its caller: execution continues. |
| Script stack trace | Supported while stopped | The attach response exposes script frames; use the Engine log/native debugger for the unified native stack. |
| Local variables | Read-only, supported while stopped | Values are formatted snapshots per script frame. |
| Script globals | Not implemented | The adapter's Globals scope contains attach metadata, not live AngelScript globals. |
| Hover/evaluate/expression | Not a live Engine contract | Current attach mode can fall back to adapter-local/mock behavior. Do not use it as process evidence. |
| Set variable/expression, memory read/write, data/instruction/function breakpoints, reverse execution | Not implemented by live attach | Some controls are advertised by the shared adapter because its mock launch runtime supports them; attach-mode errors or placeholder behavior do not extend Engine capability. |
| Exception/abort/error stop | Supported as runtime events | Inspect the Engine log for the complete exception and mixed trace. |

The source editor uses normal one-based lines; the adapter and endpoint translate internally to zero-based protocol lines. Breakpoint verification currently confirms accepted line numbers, not that a given source basename is unique or executable in the active module.

### Security boundary

The debugger protocol has no authentication, authorization, confidentiality, or integrity protection. Discovery also reveals a process role and attach endpoint. Keep `AngelScript.DebuggerBindHost = 127.0.0.1` unless an explicit, temporary, trusted-network review permits a different bind.

Never expose TCP `43000..44999` or UDP `43001` to the public Internet, an untrusted LAN, a production pod/service, or a shared CI runner. For remote work, keep the Engine bound to loopback and use an authenticated transport owned by the operator, then configure an explicit local endpoint. Do not pass credentials in debugger config or log evidence.

### Adapter delivery status

`BuildTools/angelscript-debugger` is a working Engine-owned tool delivered as source from BuildTools, with committed `dist/` bundles. A project installs it through the tracked workspace symlink `.vscode/extensions/angelscript-debugger` -> `../../Engine/BuildTools/angelscript-debugger`, so the adapter follows the Engine revision that the project pins:

- `package.json` is private, version `0.1.0`, and supplies typecheck/build/test/package scripts;
- the repository has no adapter dependency lock file, checked VSIX, marketplace publication record, or required adapter build job;
- `npm test` typechecks and rebuilds the package, drives the bundled adapter against its sample/mock runtime, not the live Engine endpoint, and unit-tests attach target selection;
- attach transport requires the desktop Node.js debug-adapter runtime.

Install and confirm the symlink as described in [Set Up a VS Code Workspace for an FOnline Project](../how-to/project/vscode-workspace.md#install-the-extensions). Rebuild `dist/` only when you change the adapter source, following [Maintain the FOnline VS Code Extensions](../contributing/tooling/vscode-extensions.md); because dependencies float without a lock file, review the rebuilt bundles before committing them. No Engine job attaches to a live process, so live attach evidence comes from the [project launch-profile checklist](#project-launch-profile-checklist).

### Multi-process selection

Client, server, and mapper instances share UDP discovery port `43001` and choose different TCP ports from the process-derived range. Prefer a process-specific selection rather than attaching to the first response. For deterministic automation, read the runtime log's `AngelScript debugger TCP endpoint` line and use an explicit endpoint.

Use unique script filenames across debugger-relevant source roots. Because the Engine's breakpoint table uses only the extracted filename, paths such as `Scripts/Admin/State.fos` and `Scripts/Client/State.fos` cannot be independently targeted by the current transport.

### Attach troubleshooting

1. Confirm the selected process actually received `AngelScript.DebuggerEnabled = True`; a compound launch name alone does not enable it.
2. Confirm the log contains both the TCP endpoint and UDP discovery port lines.
3. Verify the bind remains loopback unless remote exposure was explicitly reviewed.
4. When discovery finds nothing, use the logged direct TCP endpoint and check local firewall/extension-host UDP behavior.
5. When several targets appear, select the advertised role and `<pid>:<port>` deliberately.
6. Confirm editor sources match the baked script revision loaded by the process.
7. Rename duplicate `.fos` basenames before trusting line breakpoints.
8. Treat unavailable globals, mutation, memory, hover/evaluate, and advanced DAP controls as current transport limits.
9. If stepping changes behavior, reproduce again with the debugger disabled because line cues and bytecode optimization differ.

## Managed C# diagnostics and debugging

Treat Managed C# failures as four separate layers. Preserve the first failure from the owning layer instead of debugging the final wrapper exception:

1. **Generation** — inspect the generated `.gen.cs`, `.gen.csproj`, and `.gen.sln` in `ManagedScript.GeneratedDir`, or in `GeneratedSource/Managed` of the build directory when the setting is empty. A missing or stale native export is a code-generation problem, not a Mono problem.
2. **Compilation and analysis** — run `CompileManagedScripts` and read the first Roslyn/MSBuild diagnostic. Confirm `ManagedScript.TargetFramework`, `ManagedScript.Dirs`, extra sources/references, analyzers, configured assemblies, and the selected .NET SDK. Synchronization diagnostics use the `FOSYNC` ids documented in [Managed C# Scripting](../how-to/scripting/managed-csharp.md).
3. **Bake and delivery** — verify that each resource pack contains the expected target assembly and ManagedRuntime payload, and that packaging selected the target-specific runtime. Missing assemblies may be tolerated by deliberately minimal Engine fixtures; an embedding project's enabled backend must treat them as a packaging/configuration defect.
4. **Runtime execution** — use the managed backend log to distinguish assembly/load-context failures, indexed-ABI bind/hash/count mismatches, P/Invoke registration, callback signature/invocation, scheduler-context violations, synchronization-cover failures, and GC-root/lifetime defects. Generated hot paths report whether the failure came through `CallMethodIndexed`; complex fallback calls retain `CallMethodBoxed`. Both preserve the originating native exception in the active managed entry instead of letting C++ unwind through Mono. Match the content hash and process role before attaching a debugger.

Fallible internal calls return an error payload and `Native.cs` throws `NativeCallException` after Mono has left the native frame. Native throw-site information is retained in the active managed entry by the identity of its message object, not its text, so equal messages do not conflate failures and moving GC does not invalidate the association. Reporting searches current and enclosing entries; reflection and single-cause aggregate wrappers are transparent, but a semantic managed wrapper keeps its own frames. If the originating entry ended before a delayed report, only the managed exception description remains. Diagnose an `await` failure at that boundary before blaming the later entry-unwind assertion.

For transport diagnosis without a managed debugger, enable
`ManagedScript.InteropProbeOnStart` or call the engine-owned `InteropProbe` from a
controlled test. Its `INTEROP-TRANSPORT` checks separate runtime-invoke/thunk/
`UnmanagedCallersOnly` availability from production dispatch, wrapper creation,
lookup, GC-handle, and allocation costs. Treat failed checks as correctness
defects; compare latency only on the same quiet host and runtime revision.

`AngelScript.DebuggerEnabled` and the `fos` adapter affect only AngelScript. They do not expose C# breakpoints, locals, evaluation, or managed stacks. For live C# stepping, the embedding project must supply and qualify a debugger compatible with the embedded Mono runtime, the exact generated assemblies/symbols, and its target platform. A successful IDE attach is project evidence; it is not an Engine-supported delivery claim until Engine owns a repeatable live acceptance gate.

For deterministic regressions, prefer `Source/Tests/Test_ManagedScriptBaker.cpp`, managed core/analyzer tests, and the focused `BuildTools/tests/test_managed_*.py` suite. Add the native aligned-frame and live `InteropProbe` routes when ABI transport changed. Use [Managed C# Scripting](../how-to/scripting/managed-csharp.md) for the complete validation matrix and platform/sanitizer limits.

## Debugger integration in an embedding project

The project should expose independent routes for:

- native launch under a debugger with the exact generated executable and symbols;
- native attach when process startup cannot be debugger-owned, with the cached-detection limitation documented;
- AngelScript attach to an already running development process;
- Managed C# compile/analyzer inspection through the generated solution and an optional project-qualified live managed attach;
- a native launch with the symbols of the role library when the project uses native C++ scripts;
- a compound native launch plus `fos` attach when both views are needed;
- Web/Android launch only for platform-specific symptoms;
- isolated unit-test launch and destructive crash-diagnostic subprocesses.

Keep binary prefixes, paths, tasks, databases, accounts, ports, and game sub-configs in project-owned files. The reusable requirement is the field/validation contract, not a particular `.vscode` name.

## Project launch-profile checklist

A maintained native profile records:

- target, configuration, executable, runtime libraries, symbol source, and working directory;
- config/sub-config and every command-line override;
- configure/build/bake prerequisites and whether they can create a clean build tree;
- debugger type (`cppvsdbg`, GDB/LLDB through `cppdbg`, or another reviewed frontend);
- environment variables, with secrets excluded from source and reports;
- launch-versus-attach behavior and the late-attach limitation;
- a narrow scenario that proves the profile.

A maintained AngelScript profile additionally records:

- how `AngelScript.DebuggerEnabled = True` is applied to the intended process;
- loopback `AngelScript.DebuggerBindHost` policy;
- discovery port/timeout or explicit endpoint selection;
- multi-instance selection and duplicate-filename policy;
- adapter version, dependency/artifact provenance, and installation route;
- supported attach controls and a live breakpoint/stack/local-value acceptance check.

A maintained Managed C# profile separately records:

- the generated `.gen.sln`, target assembly, symbols, target framework, SDK, and analyzer set;
- the content-hashed assembly/runtime payload loaded by the selected client, server, mapper, or baker;
- whether the debugger supports the embedded Mono/runtime and target platform;
- the distinction between compile/analyzer evidence, runtime logs, native-host frames, and a live managed attach;
- an acceptance scenario for async continuations, callbacks, remotes, or lifetime behavior affected by the change.

Static validation should reject missing task/compound references, stale setting names, a non-loopback default, and profiles that offer `fos` attach without enabling the endpoint.

## Engine test validation

For a reusable native regression:

1. select or add the smallest `Source/Tests/Test_*.cpp` case;
2. build the embedding project's generated unit-test target with matching symbols;
3. run the exact Catch2 case that reproduced the failure;
4. run the broader Engine unit-test target when Essentials, scripting, threading, or shared runtime behavior changed;
5. run the appropriate sanitizer lane for memory/concurrency/undefined-behavior defects;
6. repeat the original application scenario after the test is green.

Game scripts, content, bake commands, process names, and gameplay fixtures remain project-owned. A project test can demonstrate compatibility but cannot be the sole normative proof for Engine behavior. For Managed C#, pair it with the relevant baker, analyzer, runtime, packaging, or load-context Engine test.

## Client host and runtime validation

Native clients can use a small host executable plus a sibling client runtime library. Diagnose host/runtime loading independently from gameplay:

1. build the host and runtime from one revision/configuration;
2. confirm the expected runtime alias and matching symbols are adjacent to the host;
3. launch the bundled pair;
4. test an explicit compatible `--ClientLibPath`;
5. test an incompatible `--ClientLibCompatibilityVersion` and verify failure rather than silent wrong-library loading;
6. test an invalid alternate path and the documented embedded fallback;
7. run `Source/Tests/Test_ClientRuntimeApi.cpp` after ABI or selector changes.

Package layout and updater rollout are owned by [Packaging and Release](../how-to/release/packaging.md) and [Client Runtime Split and Updater](../explanation/runtime/client-updater.md).

## Project evidence and extraction rules

`BuildTools/ExternalProjectEvidence.json` pins both project snapshots. Current evidence shows:

- Last Frontier keeps Windows/Linux native launch profiles, an explicit `fos` attach profile, compounds that launch with `--AngelScript.DebuggerEnabled True`, a loopback base bind, and a checked static workflow validator. Its Linux pipeline also exercises Engine crash self-test modes. These are strong project practices but remain project-owned.
- FOnline TLA independently carries Windows/Linux native profiles and `fos` compounds. At the pinned revision, the compounds do not themselves enable `AngelScript.DebuggerEnabled`, while its base config disables the debugger and binds it to `0.0.0.0`. This is useful negative compatibility evidence, not a template to promote.

Reusable rules were re-derived from Engine source. Never copy Last Frontier target names into Engine docs, never promote TLA's wildcard bind, and never infer live attach coverage from a static launch file. A project revision change requires re-verifying the complete cited files before updating the evidence decision.

## Troubleshooting by layer

| Observation | Likely layer | Next action |
|---|---|---|
| Breakpoints are hollow and no endpoint lines exist | Endpoint not enabled or startup failed | Verify effective `AngelScript.DebuggerEnabled`, then inspect startup logs and port availability. |
| Discovery is empty but TCP endpoint is logged | UDP/firewall/extension-host issue | Attach to the exact logged `tcp://127.0.0.1:<port>` endpoint. |
| Wrong client/server/mapper stops | Multi-instance selection | Select the advertised role and `<pid>:<port>`; avoid first-response automation. |
| Breakpoint stops in another file with the same name | Basename collision | Rename one `.fos` file; current Engine breakpoints are basename-keyed. |
| Globals or hover values look synthetic | Adapter feature exceeds live attach transport | Use read-only locals, logs, or native inspection; do not treat the value as Engine evidence. |
| Native frames are addresses only | Missing/mismatched symbols or resolver limitation | Match binary/libraries/debug data and inspect platform unwinder availability. |
| Frames are `module+0x<offset>` or `Assembly!0x<token>` followed by `Modules:` | Build without symbols | Resolve the report with `symbolize_stack.py` against the symbols kept for the same build. |
| Crash appears in debugger but no `FATAL ERROR!` log | Process started under native debugger | Expected debugger-aware route; reproduce once outside the debugger to test crash logging. |
| Engine-triggered break does not fire after attach | Debugger presence was cached before late attach | Relaunch under the native debugger. |
| MemorySanitizer trace lacks native frames | Intentional `HAS_NATIVE_TRACE=0` configuration | Use MSan report and a matching non-MSan symbolized reproduction. |
| Debug build passes but release-like build fails | Semantic/optimization/timing difference | Reproduce in `RelWithDebInfo`, then sanitizer or `Release_Debugging` where supported. |
| Dump/core is missing | Host/project collection not configured | Configure the OS/operator-owned dump route; Engine only guarantees its documented log path. |

## Maintenance triggers

Re-audit this page in the same change when modifying:

- configuration names, `expr_DebugInfo`, `expr_DebugBuild`, symbol/linker flags, sanitizer wiring, PIE/LTO, or output layout;
- `is_run_in_debugger`, `break_into_debugger`, stack capture/resolution/cache, exception callbacks, crash handlers, logging flush, alternate signal stacks, or `FO_SELFTEST_CRASH` modes;
- Engine or third-party Natvis/NatJMC files and their CMake attachment;
- `AngelScript.DebuggerEnabled`, `AngelScript.DebuggerBindHost`, AngelScript line cues/optimization, context setup, endpoint ports/protocol/commands/events, breakpoint keys, stack/locals, or security boundary;
- the native script baker output layout, `NativeScript.BuildConfig`, the library load route, or the error text that crosses the C boundary;
- Managed baker diagnostics, generated project layout, analyzer ids, assembly/load-context logging, callback scheduler checks, runtime payload identity, or managed-debugger support claims;
- adapter schema, discovery/transport, DAP capability mapping, dependency/toolchain delivery, tests, or publication;
- project launch/evidence files cited by `ExternalProjectEvidence.json`.

Update the canonical English and Russian pages together, refresh the normalized translation source hash, regenerate external evidence, snippets, locale/site/search/routes, and AI delivery, then run the focused debugging gate plus aggregate documentation validation. Runtime changes additionally require the owning native, TypeScript/adapter, process, and project integration tests.

## Validation checklist

1. Run `BuildTools/tests/test_docs_debugging.py` and aggregate documentation tests.
2. Run `Source/Tests/Test_StackTrace.cpp` and `Test_ExceptionHandling.cpp` after native stack/exception changes.
3. Run the relevant sanitizer and `Test_ClientRuntimeApi.cpp` lanes when those boundaries changed.
4. Confirm PDB/DWARF artifacts and MSVC visualizers from a freshly generated project.
5. Prove one native launch under a debugger and one out-of-debugger crash-log route on every platform whose behavior changed.
6. For AngelScript, prove one live attach: endpoint log, deliberate process selection, breakpoint, pause/step, script stack, and read-only locals.
7. For Managed C#, preserve generated-project and `CompileManagedScripts` evidence, verify the packaged assembly/runtime identity, run the focused managed tests, and label any live IDE attach as project-qualified evidence.
8. Verify advanced adapter controls remain described according to the live Engine transport, not the mock runtime.
9. Confirm debugger bind is loopback, no credentials are present, and dump/log evidence follows project privacy policy.
10. Re-run exact checked project evidence and keep project-specific names out of the Engine procedure.

## See also

- [Testing](../contributing/testing/) for unit, sanitizer, coverage, and integration boundaries.
- [Profiling](../how-to/quality/profiling.md) for Tracy capture after the correctness boundary is understood.
- [Scripting Runtime](../explanation/scripting-runtime/) for backend ownership and execution.
- [Managed C# Scripting](../how-to/scripting/managed-csharp.md) for the complete C# backend contract.
- [Native C++ Scripting](../how-to/scripting/native-cpp.md) for the native script backend.
- [Exception Safety](../contributing/coding-contracts/exception-safety.md) for invariant and termination policy.
- [Client Runtime Split and Updater](../explanation/runtime/client-updater.md) for host/runtime diagnostics.
- [Web Build, Packaging, and Browser Debugging](../how-to/platforms/web-debugging.md) and [Android Build, Packaging, and Device Debugging](../how-to/platforms/android-debugging.md) for platform-specific routes.
