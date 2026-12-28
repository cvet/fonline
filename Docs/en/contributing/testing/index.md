---
layout: default
title: Testing
locale: en
document_id: testing
permalink: /Docs/en/contributing/testing/
---

# Testing

> Engine-owned documentation. This page maps the engine test executable, generated test targets, coverage targets, and the ownership groups of the `Source/Tests/Test_*.cpp` suites. The complete list of test files is the generated [source inventory](https://fonline.ru/Docs/generated/source-inventory.json).

## Purpose

Use this page when choosing native validation for an engine change or when adding/removing Catch2 tests. The source-tree README at [Source/Tests/README.md](../../../../Source/Tests/README.md) is a short entry point; this page is the maintained test map. For deterministic script, content, server, and client process tests in an embedding game, continue with [Gameplay and Integration Testing](../../how-to/testing/gameplay-and-integration.md).

## Source paths inspected

- `Source/Applications/TestingApp.cpp`
- `Source/Applications/FuzzingApp.cpp`
- `Source/Tests/README.md`
- all current `Source/Tests/Test_*.cpp` files
- `BuildTools/cmake/stages/EngineSources.cmake`
- `BuildTools/cmake/stages/Applications.cmake`
- `BuildTools/cmake/stages/Init.cmake`
- `BuildTools/cmake/RunTestExecutable.cmake`
- `BuildTools/codecoverage.py`
- `BuildTools/run_fuzzing.py`
- `BuildTools/validate.sh`
- `BuildTools/validate.cmd`

## Test runner model

`Source/Applications/TestingApp.cpp` is the test application entry point. It requires `FO_TESTING_APP`, initializes the application layer with `InitAppForTesting()`, marks `IsTestingInProgress`, and delegates execution to `Catch::Session().run(argc, argv)`.

`BuildTools/cmake/stages/EngineSources.cmake` owns `FO_TESTS_SOURCE`, the explicit list of test source files compiled into test builds. `BuildTools/cmake/stages/Applications.cmake` builds test executables through `SetupTestBuild(name)`:

- `UnitTests` when `FO_UNIT_TESTS` is enabled;
- `CodeCoverage` when `FO_CODE_COVERAGE` is enabled.

`BuildTools/check_windows7_imports.py <binary> [...]` is the standalone PE-level regression check for Windows 7 artifacts. It accepts one or more PE files and fails closed on unreadable or malformed input. It rejects a curated set of Windows 8+ `kernel32`, `user32`, `dxgi`, and `d3d11` exports (including `CreateFile2` and `GetCurrentThreadStackLimits`), libraries absent from Windows 7 (`shcore.dll`, `combase.dll`, `d3d12.dll`, `dcomp.dll`, `d3dcompiler_47.dll`), and API-set contracts except Universal CRT forwarders (`api-ms-win-crt-*`). Add any newly discovered incompatible export to the list with its import fix. Static third-party libraries, including the managed runtime, contribute to the same final PE import table. Embedding-project CI should check every linked Win7 executable and DLL after linking and before packaging; this static gate does not prove runtime behavior on a real Windows 7 SP1 host. See the [Windows 7 compatibility lane](../../how-to/build/#windows-7-compatibility-lane).

The standard generated names use the embedding project's development-name prefix: `<ProjectDevName>_UnitTests`, `RunUnitTests`, `<ProjectDevName>_CodeCoverage`, `RunCodeCoverage`, `GenerateCodeCoverageReport`, and `AnalyzeCodeCoverage`. Treat the prefix as project-generated, not universal.

Feature-specific test bodies use the same compile-time guards as their runtime types. `ModelSpriteHitTestReadsItsMaskFromTheAtlas` requires `FO_ENABLE_3D` and runs with any scripting backend; a 2D-only project still builds and runs the remaining client, atlas and hit-testing suites.

The client/server login fixture sets the controlled critter's `LookDistance` to 20 before entering the world. Its movement and synchronized ground-item probes require that visibility range when an embedding project's visibility hooks use distance checks; a zero default would legitimately hide the probed items after movement.

`Test_SpriteSheet.cpp` uses a native resolver and stub frontend with any scripting
backend. It checks first/cache-hit copies, initial geometry, first/last frame
extraction, directional/shared offsets and copying trimmed sheets.

`FO_TESTS_SOURCE` is unconditional: every engine-owned test translation unit is registered in every configuration. `Test_AngelScript*.cpp`, `Test_ManagedScript*.cpp` and `Test_NativeScripting.cpp` own source-wide guards for their respective backend; disabled suites register no Catch2 cases. Backend-neutral engine, entity, persistence, networking, map, rendering and Mapper checks keep their general filenames and run with any backend. Shared `Test_*Helpers.h` fixtures compile inline `.fos` resources only for AngelScript; their native resources do not require scripts in Managed builds. Cases moved out of mixed suites also receive an `AngelScript` prefix.

`Test_ManagedScriptRuntime.cpp` compiles the engine-owned `Source/Tests/Fixtures/ManagedRuntimeProbe.cs` with the real `ManagedScriptBaker` and .NET SDK, then loads its server/client/mapper assemblies. It checks module initialization, critter events, native-to-managed calls, array arguments/results, dictionaries, UTF-8 and by-reference strings, hashes, nullable entity handles, exception reporting and isolation of two simultaneously live servers. It requires the SDK for `ManagedScript.TargetFramework` and the configured managed runtime payload; dry-run markers are not runtime evidence. This is focused bridge coverage, not exhaustive parity with every AngelScript export scenario.

`Test_RpcRuntimeTracker.cpp` covers warning/disconnect boundaries, independent
zero settings, warning cooldown/episode reset, invocation IDs and completion,
the pending ceiling, bounded arrival history, last-byte readiness and full
64-bit queued call hashes. `Test_NetBuffer.cpp` checks passive framing across
fragments, unread current payloads, shrink and malformed input. Select these
with `[rpc-runtime]`.

`Test_ClientServerIntegration.cpp` uses `[rpc-runtime-transport]` for real secure
interthread connections: warning-only survival, watchdog disconnection while the
only script worker is blocked, deferred completion and all-disabled behavior.
The Managed core harness additionally checks actual adapter completion on success,
fault, cancellation, nesting, foreign-thread completion and teardown races.
Native deferred-handler probes do not by themselves prove any script backend.
`NetworkTransportClosureDoesNotWaitForCallbacks` keeps send/receive callbacks
blocked while requesting closure, then checks full cleanup and single notification;
its nested-close section protects synchronous transport re-entry.
`ManagedScriptRuntime` also dispatches a real Managed RPC through the native
completion bridge and checks off-thread success, fault and cancellation while the
script pump is stopped, completed cancellation, ownerless nested `Task<T>` calls,
two-backend isolation and completion racing the teardown entry gate. Its string
property getter/ref-setter fixture exercises the boxed property callback bridge.
The Python callback suite also blocks inside its substituted native completion
to prove teardown waits for an entered callback and suppresses a late one; a
gate-removal control must fail semantically.

## Native module and resource pipeline checks

`engine-update` checks resource usage, serial/parallel archives, pack format, IsPackaged, native layout and CMake wiring. Formatting runs `python3 BuildTools/check_native_modules.py`; [scope/exceptions](../source-tree/index.md#native-module-layout).

Native RunUnitTests depends on RunResourceUsageIntegrationTests when Baker exists. Validation enables FO_BUILD_BAKER; CMake fixtures prove profile configuration and pipeline-before-unit ordering. The isolated runner bakes metadata/protos/FOFRM/font faces, checks exact selection, packages, then remounts through native DataSource for byte comparison. One Packager must refresh after ResourceSet.Files removal and same-timestamp image edits. Wrong-state controls package all outputs or omit a selected image; unused files stay baked. Cleanup removes fixtures; failures retain Baker diagnostics. Requires standard-library Python and a Baker:

```bash
python3 BuildTools/tests/check_resource_usage_pipeline.py --baker /absolute/path/to/Project_Baker
```

When `FO_ANGELSCRIPT_SCRIPTING` is enabled, CMake passes `--angelscript` to this runner. Its isolated Metadata pack then runs `Metadata AngelScript Proto` and includes a minimal `.fos` module, supplying the bytecode required by Proto baking. Add the same flag when directly testing an AngelScript Baker; the default data-only fixture remains available for other backends.

## Running tests

Tests that configure, build or script a fixture project with CMake (`cmake -S ... -B ...`, `cmake --build`, `cmake -P`) share one subprocess timeout from `BuildTools/tests/_timeouts.py`. It is 600 seconds by default; set the `FO_TEST_CMAKE_TIMEOUT` environment variable to another number of seconds to change it. A value that is not a positive finite number stops test collection instead of falling back to the default. Raise the timeout on a loaded host or a slow CI runner instead of editing a test; a lower value only turns a slow configure into a spurious failure.

The `engine-update` CI job also runs
`python3 -m pytest -q BuildTools/tests/test_codegen_default_args.py BuildTools/tests/test_codegen_value_type_layouts.py BuildTools/tests/test_cmake_map_size_options.py`
with `python3-pytest` and CMake. These source-only regressions check generated configuration,
default arguments, binding metadata, the build-selected value-type layouts and the configure-time map size limits. The macro-only configuration fixture
uses fixed Engine version/revision inputs and checks `FO_ENGINE_VERSION` and
`FO_ENGINE_REVISION` independently of the checkout's current identity.

The same job runs the managed runtime preparation regressions in `test_managed_runtime_ready_validation.py`, `test_managed_runtime_workspace_cache.py`, `test_buildtools_prebuilt_managed_runtime.py` and `test_managed_runtime_byproducts.py`. Filesystem fixtures cover required Windows, Linux, Web, Android and Apple inputs independently of the host; the archive inventory is checked by executing the actual CMake link-selection block. Missing/empty files must cause recovery or explicit refusal, while complete trees keep their cache identity and already built source outputs. The small Ninja producer probes require POSIX CMake, Ninja and a C toolchain; these tests establish setup behavior, not a native runtime build on every target.

The `buildtools-regressions` job runs every `BuildTools/tests/test_*.py` file that the groups above do not name: managed tooling, runtime and platform sources, packaging and build tooling, and documentation tooling. It needs only `python3-pytest`, CMake, Ninja and the .NET SDK; a test skips itself when a tool it needs is absent. Add a new test file to one of its groups, so the workflow keeps covering the whole directory.

`Test_ClientEntityLifetime.cpp` covers repeated map unloads with retained handles, pending item owners, failed construction and atlas cleanup with live/empty pages. `Test_MapSprite.cpp` pins holder detachment and reuse after `Clear()`; `Test_ResourceIndex.cpp` pins decoded-vector ownership transfer. The destroyed-map storage bound requires debug/profiling allocator statistics. Headless ownership checks do not qualify physical GPU memory, working-set trends or a platform's long-session OOM behavior.

`ClientLargeMapFieldsStayWithinMemoryBudget` checks a real 1200x1200 `MapView`
constructor against a 64 MiB process-private-memory growth limit when the
platform counter is available, then checks camera rebuilds, stable field
addresses across block allocations, Mapper resize and destruction.
`ClientLargeMapScrollBoundsStayWithinMemoryBudget` applies an axial scroll
rectangle to the same large-map fixture. These are separate from the retained
destroyed-map allocator check. `Test_TwoDimensionalGrid.cpp` covers chunk
boundaries, partial-edge shrink/growth, zero size and move-only cell ownership,
including explicit template sides of 1, 8, 16 and 32.
The hidden `ClientMapFieldAccessCost` reports seven-sample median access times
for actual client fields in populated, mixed, empty and scattered workloads.
Compare repeated runs from the same optimized binary; timings have no flaky
pass/fail threshold and do not claim rendered frame performance.

`ServerMapGridSelectionPreservesFieldBehavior` starts the real server loader
and constructs runtime maps for all nine independent `Static`, `Chunked` and
`Dynamic` prototype/instance combinations.
It checks shared prototype fields across chunk boundaries, stable field
addresses, manual movement/shooting blocks and isolation between instances,
then adds items and critters through the native managers. The fixture lives in
`Test_ServerEntityLifetime.cpp` and runs with any scripting backend.
`ServerMapGridTypesRejectInvalidSettings` rejects empty, unknown and wrong-case
values for both selectors before any map blobs are loaded.
`ServerMapInvalidGridConstructionUnwindsEntityOwner` checks cleanup after a
constructor rejects a selector. These are functional contract fixtures, not
server performance bounds.

The hidden `ServerMapGridOperationsCost` measures production `MapManager` and
`Map` operations on a deterministic 600x600 fixture with obstacles, sealed
rooms, 256 critters and 1024 items. It compares all nine independent prototype
and instance combinations of dense static, chunked and hash storage.
Each workload is warmed, calibrated once to an approximately 200 ms dense
batch and repeated five times with rotated/reversed mode order. Startup,
population, logging and Catch2 assertions are outside the timed loops.
`SERVER_GRID_CSV` rows contain sample, prototype mode, instance mode, workload,
iterations, operation count, wall milliseconds, process CPU milliseconds and
checksum. Full route results and other outputs must match across modes.

Run the explicitly named hidden case from an optimized test binary on a quiet
host. Compare medians and ranges; CPU counters may have coarse resolution.
The measured workloads include result hashing and normal entity-cover
validation under server quiescence. This measures native operation cost, not
game-script/tick throughput, contention scalability, startup memory or a
particular embedding game's maps. Settings apply only to the fixture servers.

The hidden `ServerMapGridMemoryDynamic` and `ServerMapGridMemoryChunked` cases
compare runtime storage on sixteen 600x600 server maps sharing one empty
prototype with `Dynamic` storage. Each map receives 1024 nonblocking items
and 256 critters at identical spread coordinates. Subsequent stages toggle
and clear 10% and 90% of distinct fields without adding live entities.
Five process-private samples per stage yield a median; the
`SERVER_GRID_MEMORY_CSV` columns are grid type, stage, private bytes and optional
allocator committed active-page bytes (zero means unavailable).
Run each exact case in a fresh optimized process, alternate modes and repeat.
Subtract each process's baseline, keep absolute values and ranges, and separate
destroyed-map/cover-release storage from post-shutdown storage. Assertions check
entity counts and field behavior, without a machine-dependent memory threshold.
This is a controlled native world, not a restored embedding-game database or
a measurement of its full prototype catalog.

The repeated-unload storage comparison warms one complete map load/unload
cycle before reading rpmalloc's committed active-page counter. Twelve destroyed
maps retained by native handles must then stay within the same 8 MiB bound.
Render-target ownership is checked on every cycle, including warm-up; this
separates allocator initialization from repeated retained-map storage, not GPU
memory or process working-set acceptance.

`MapViewItemHitTesting*` and `TransparentEgg*` cover native sprite picking and
egg classification. `Test_MapViewHitTesting.cpp` owns its prototypes, baked
sprites and optional AngelScript fixture, so it runs with any scripting
backend. It checks a faded wall over a floor, both `ignore_transparent_egg`
policies, alpha hit testing, an empty point and clearing the egg. These native
queries do not certify an embedding game's cursor input or tool effects.

Preferred local baseline from a configured build:

```bash
cmake --build . --config RelWithDebInfo --target RunUnitTests
```

With `FO_EFFEKSEER_PARTICLES` enabled, the focused `[particle]` Catch2 cases
invoke the published helper through the production `ParticleBaker` path. They
cover text compilation, dependency invalidation, malformed XML, and rejection
of cooked files presented as authored inputs.

The executable target can also be invoked directly when you need Catch2 arguments. Test binaries are emitted under `Binaries/Tests-*`, for example `Binaries/Tests-Windows-win64/<ProjectDevName>_UnitTests.exe` or `Binaries/Tests-Linux-x64/<ProjectDevName>_UnitTests`.

Normal functional `SECTION` blocks contain the assertions, while sampling benchmarks live in separate opt-in `[!benchmark]` cases, so a measurement is not rerun on every `SECTION` path of a functional case. `ConfigFile` keeps its functional tests, and an explicit `ConfigFilePerformance` selection runs the unchanged `ParseLargeConfig` measurement once per selection instead of once per section path, for example `<ProjectDevName>_UnitTests ConfigFilePerformance`.

Atlas and render-target dump tests use `TexDumpArtifacts` from
`Source/Tests/Test_DumpArtifacts.h`. A test snapshots the existing
`TexDump_*` directories before it invokes production dumping, then removes only
new directories created by that run. This prevents parallel or interrupted
test sessions from deleting pre-existing diagnostic evidence and keeps cleanup
scoped to artifacts the test can prove it owns.

A test that picks its own listening port takes one below 32768. Linux gives outgoing connections ports from 32768 up, Windows and macOS from 49152, so a higher port may already belong to a foreign connection. Start each suite from its own base, away from the bases of the other suites.

Tests that provoke asynchronous exception reporting must capture the expected report and await it before restoring global callbacks or changing log sinks. `NetworkServerAsioRearmsAcceptAfterCallbackException` verifies both accept rearming and its nonfatal report: the detached reporter can outlive listener shutdown.

With every generator, `RunUnitTests` runs the test executable through `BuildTools/cmake/RunTestExecutable.cmake`. The script starts the executable in the project source directory with `XDG_DATA_HOME` pointing at `<build-dir>/Testing/UserData`, so concurrent runs of one user on one host never share the per-user settings stores of the tools, writes its stdout and stderr to `<build-dir>/Testing/<ProjectDevName>_UnitTests-<config>.log`, and passes only when the process exits with code 0 and the output contains a Catch2 summary (`All tests passed (...)` or the `test cases:` totals line). Because the output goes to the log file instead of the build console, expected negative-case diagnostics such as compiler `error` lines are not reclassified as MSBuild errors. When the process exits with a non-zero code, the script echoes the captured output before stopping, so CI logs name the failing test/assertion even when the runner workspace and file log are discarded; on success it prints the summary line and the log path. A positive `FO_TEST_SHARD_COUNT` environment variable splits the run into that many Catch2 shards (`--shard-count`/`--shard-index`) with one shared shuffle seed (`--rng-seed`), each in a process of its own with its own `<ProjectDevName>_UnitTests-<config>-shard<index>.log`; every shard must pass and print a summary, so a runtime whose memory only grows over the process lifetime starts fresh for each shard without dropping a test. The shards run one after another. `FO_TEST_SHARD_JOBS` lets that many of them run at the same time, which shortens the run on a machine with free cores. Each shard has a user-data root of its own, `<build-dir>/Testing/UserData/shard<index>`. On Windows the tools keep their settings in the registry, which parallel shards still share, so leave the variable unset there.

For broad validation scenarios, the BuildTools validators can run selected scenarios:

```bash
Engine/BuildTools/validate.sh unit-tests
Engine/BuildTools/validate.sh android-arm64-client linux-client linux-server
```

The ordinary `unit-tests` validator resolves `native` to the host toolchain:
MSVC/Visual Studio on Windows, Xcode on macOS, and Clang on Linux. It rejects a
cached non-Visual-Studio generator when the Windows configure command requires
`-A`, while accepting any cached Visual Studio version rather than pinning the
generator display name. Sanitizer validators remain explicitly Linux-specific.
`BuildTools/tests/test_native_unit_validation.py` covers platform resolution,
configure forwarding, generator-cache checks, and unsupported hosts.

CI keeps the ordinary `unit-tests` job independent of CMake Unity compilation. The separate `unity` job in `validate.yml` sets `FO_UNITY_BUILD=ON` and `FO_UNITY_BUILD_BATCH_SIZE=32`, runs `BuildTools/tests/test_unity_build.py`, and then repeats the same `unit-tests` validator with first-party sources batched. It runs for `all` and can be selected manually with `job: unity`; bundled third-party targets remain outside Unity compilation.

The `wide-coords` job repeats the `unit-tests` validator with `FO_MAP_WIDE_COORDS=ON`, so the native, AngelScript and test code also builds and passes with 32-bit map coordinates. It runs for `all` and can be selected manually with `job: wide-coords`. Tests that depend on the coordinate width branch on `mcoord_t` instead of assuming 16-bit values.

The `native-scripting` job runs the `native-scripting-server` and `native-scripting-client` validators, which build the Linux server and client in `Debug` with `FO_NATIVE_SCRIPTING=ON`. It runs for `all` and can be selected manually with `job: native-scripting`. It compiles the loader, the manifest reader and the hooks, but runs neither the unit tests nor a script module.

The `newest-clang` job builds every application and the unit tests in `Release` with the newest Clang release that `apt.llvm.org` publishes, and then runs the tests. Shipped Linux binaries keep the Clang of the other jobs; this job shows early which diagnostics and which behavior the next compiler update brings, and it is the only Linux job that knows `-Wthread-safety-pointer` and the [lifetime analysis](../coding-contracts/smart-pointers.md#compiler-lifetime-checks). `CLANG_MAJOR` and `NEWEST_CLANG_MAJOR` in `BuildTools/buildtools.py` select the two compilers. It runs for `all` and can be selected manually with `job: newest-clang`. To repeat it on an Ubuntu host, install the compiler and run the validator:

```bash
Engine/BuildTools/prepare-workspace.sh linux-packages newest-clang-packages
Engine/BuildTools/validate.sh linux-newest-clang
```

The `examples` job runs the runnable examples end to end instead of checking them only statically. On `ubuntu-24.04` and `windows-2025` it links each example to the checkout as the example README describes and runs `Examples/MinimalMultiplayer/validate.py` and `Examples/MechanicsSandbox/validate.py`: the host preset configure, the server, client and baker build, a forced bake and the example smoke scenarios through the gameplay test runner. The Linux legs install Ninja for the `linux` preset and build with two parallel jobs, like the other GitHub-hosted Linux builds. A failed leg uploads the smoke reports (`Workspace/*smoke*`, `Build/*/*smoke*`) as an artifact. It runs for `all` and can be selected manually with `job: examples`.

Keep test-only helper names distinct across translation units and qualify calls to shared fixture namespaces when Unity lookup could admit another owner. Give file-owned test macros distinct names too; do not remove test sources or change assertions to make a Unity batch compile.

Use the smallest focused tests first, then the broader run target when the change crosses subsystem boundaries.

### Unit tests under sanitizers

The unit tests also run under Clang sanitizers via dedicated validators, which select
the matching `San_*` build type and run `RunUnitTests` instrumented:

```bash
Engine/BuildTools/validate.sh unit-tests-san-address    # AddressSanitizer (+LeakSanitizer)
Engine/BuildTools/validate.sh unit-tests-san-memory     # MemorySanitizer (requires Workspace/msan-libcxx)
Engine/BuildTools/validate.sh unit-tests-san-undefined  # UndefinedBehaviorSanitizer
Engine/BuildTools/validate.sh unit-tests-san-thread     # ThreadSanitizer
```

The `validate.yml` workflow runs these as a `unit-tests-sanitizers` matrix job.
ASan/MSan/UBSan/TSan are blocking legs. Every minute each leg prints a `[heartbeat]` line with
the runner's memory and disk use and the newest line of the unit-test log. A hosted runner that
dies under memory or disk pressure reports only `The runner has received a shutdown signal` and
discards the file log, so these lines show the last resource state and how far the tests got, with the
largest process and its resident memory. Under TSan a single unit-test process grows past the hosted
runner's whole memory, and `memory_limit_mb` in `TSAN_OPTIONS` does not bound it, so that leg sets
`FO_TEST_SHARD_COUNT=4`: the run is split into Catch2 shards that each start a fresh process, and no
check is dropped. The `unit-tests-san-memory` validator prepares
`Workspace/msan-libcxx` by building LLVM's `libc++`, `libc++abi`, and `libunwind`
with MSan instrumentation, then configures `San_Memory` with `FO_MSAN_LIBCXX_ROOT`.
The runtime build applies a narrow libunwind ignorelist so C++ exception and
sanitizer-report unwinding do not self-report on ABI register snapshots. Engine
native stack capture and crash handlers are disabled under
MSan and TSan so the sanitizer runtimes own their reports. Bundled LLVM libunwind
and libbacktrace are built without instrumentation because their crash paths read
other frames and debug data. `unit-tests-san-memory-with-origins`
is available locally as the slower diagnostic variant when a future MSan finding
needs origin tracking. `San_DataFlow` remains
intentionally unwired: DataFlowSanitizer is a taint-tracking framework, not a
defect detector.

Applications that load `BakerLib` while running under a sanitizer must use a baker
built with the same `San_*` configuration. Hiding the plugin's ELF exports prevents
direct symbol interposition, but calls implemented inside the shared C++ runtime may
still allocate through the host and return to an inline deallocator in the plugin.
Matching configurations keep the sanitizer runtime and allocator contract identical
on both sides of that module boundary.

On MSVC, the `San_Address`/`Debug_San_Address` configs additionally link executables with
`/STACK:8388608` (`AddExecutableApplication` in `BuildTools/cmake/helpers/Build.cmake`):
ASan's stack-frame inflation overflows the 1 MiB Windows executable default on recursion
depths that fit every production configuration, so sanitizer runs get the same 8 MiB
reserve that Linux runs already have from the default rlimit. Production configs keep the
1 MiB default.

Vendored third-party libraries are excluded from UBSan's `-fsanitize=function` and
`-fsanitize=alignment` checks (the rest of `-fsanitize=undefined` still applies to them).
`DisableLibWarnings` adds `-fno-sanitize=function,alignment` on the
`San_Undefined`/`San_Address_Undefined` configs because several vendored libraries trip
those two checks by design:

- `function`: AngelScript's script-call dispatch invokes registered C functions through
  `bool(*)(void*,void*)` and similar signatures, and C callback APIs do the same.
- `alignment`: AngelScript builds its bytecode in an `asDWORD[]` (4-byte) buffer and packs
  pointer-sized `asPWORD` operands at 4-byte-aligned slots
  (`*(asPWORD*)(bc+1) = ...` in `GenerateFactoryStubForTemplateObjectInstance`), which UBSan
  reports as a misaligned store even though it is correct on every architecture the engine
  targets.

Both are third-party idioms, not undefined behaviour in engine code, so they must not fail
the UBSan leg (which CI runs with `halt_on_error=1`). First-party engine code keeps both
checks fully active.

LeakSanitizer runs as part of the address-sanitizer leg (CI sets `ASAN_OPTIONS=detect_leaks=1`).
It runs with **no suppression list** — every leak it can report is fixed at the source rather than
masked. Notable cases:

- Linux libbacktrace (`Source/Essentials/StackTrace.cpp`) retains debug information
  in its own mapped memory for the life of the process. Its state remains reachable
  through process-lifetime `stack_trace_state`, serialized by `native_resolver_locker`;
  a module is read once and LSan has no allocated orphan to report.
- The AngelScript backend deletes the preprocessor line-number translator during engine userdata
  cleanup, and each SPARK context frees its `IOManager` converters at context shutdown.
- Owning containers free their contents transitively: e.g. `EntityTypeDesc::PropRegistrar` is a
  `unique_ptr` so every `PropertyRegistrar` (and the `Property` objects it holds) is freed when
  `EngineMetadata`'s type maps are destroyed.

### Checks that only test builds carry

`BuildTools/cmake/stages/Init.cmake` and `EnableSourceSanitizers` in `BuildTools/cmake/helpers/Build.cmake` add run-time checks to the configurations that run tests. Production configurations do not carry them.

| Check | Configurations | What it stops |
|---|---|---|
| Standard library preconditions: `_GLIBCXX_ASSERTIONS`, `_LIBCPP_HARDENING_MODE_EXTENSIVE`, `_MSVC_STL_HARDENING` | `Debug*`, every `San_*`, `FO_CODE_COVERAGE` | An index past the end of a `vector`, `span` or `string_view`, `front()` or `back()` of an empty container, an empty `optional` |
| Lock order, `FO_LOCK_ORDER_CHECK` | `Debug*`, every `San_*` except `San_Thread` | Two mutexes taken in opposite orders and a repeated lock of one mutex, even when the threads do not collide ([Thread Safety Analysis](../coding-contracts/thread-safety-analysis.md)) |
| UBSan `float-divide-by-zero` and `local-bounds` | `San_Undefined`, `San_Address_Undefined`, Engine and project sources only | A float division by zero and an out-of-range access to an array whose size the compiler knows |

The macros of the standard libraries do not change the ABI, so a checked application can load a library built without them. In `Debug*` builds Xcode itself selects the mode of libc++, and it takes the stricter `_LIBCPP_HARDENING_MODE_DEBUG`.

## Fuzzing

`Source/Applications/FuzzingApp.cpp` feeds mutated input to the parsers that read data from outside the process: a client, a server, a file. The `FO_FUZZING` option generates it. The option needs Clang on a non-Windows host, because the application links libFuzzer.

| Target | Input reaches |
|---|---|
| `NetBuffer` | `NetInBuffer` message framing and typed reads |
| `UdpPacket` | The UDP packet parser |
| `SecureChannel` | The handshake and the encrypted frames of the secure channel |
| `ConfigFile` | The configuration file parser |
| `AnyData` | The text form of property values |

A target accepts an input or rejects it with an Engine exception. Any other exception, a sanitizer report or a hang is a finding. The routine run uses `San_Address_Undefined`:

```bash
Engine/BuildTools/validate.sh fuzzing
```

The command builds the `RunFuzzing` target, which calls `BuildTools/run_fuzzing.py`. The script runs all targets in parallel, 60 seconds each, and keeps its files under `Fuzzing/` in the build directory: `Corpus/<target>/` holds the inputs that opened new code paths, `Artifacts/` holds the inputs that broke a target, with the target name as the file prefix, and `<target>.log` holds the output. The `fuzzing` job in `validate.yml` restores the corpus of the previous run from the cache, so the coverage grows from run to run, and uploads the artifacts of a failed run.

To reproduce a finding, pass the saved input to the fuzzing application, which the build puts into the tests output directory:

```bash
<dev-name>_Fuzzing --target=NetBuffer <artifact>
```

After the fix, add the input to the unit test of the parser. The corpus is a cache and does not replace a regression test.

To add a target, write a function that takes `const_span<uint8_t>` in `FuzzingApp.cpp` and add it to the target table there; `run_fuzzing.py` reads the list from the application.

## Code coverage

When `FO_CODE_COVERAGE` is enabled, `BuildTools/cmake/stages/Init.cmake` selects the backend from the compiler:

- MSVC / clang-cl: MSVC-style coverage output;
- Clang: LLVM profile/coverage mapping, only for own targets: vendored libraries are not instrumented;
- GCC: GCC/lcov-style coverage flags.

`BuildTools/cmake/stages/Applications.cmake` wires coverage command targets through `BuildTools/codecoverage.py`:

- `CleanCodeCoverageData`
- `RunCodeCoverage`
- `GenerateCodeCoverageReport`
- `AnalyzeCodeCoverage`

Coverage output is rooted under `CodeCoverage/<Toolchain>/<Platform-Config>/`.
The isolated Applications-stage fixtures in
`BuildTools/tests/test_codecoverage_llvm_objects.py` load the real
`BuildTools/cmake/helpers/Commands.cmake` before the stage, including its
`AppendSourceProperty` wrapper. They include the real resource-pack
hash helper sources and prove that native host platforms build the helper without
LLVM coverage flags. They also retain actual instrumented-process collection, core
library reuse and quick-exit flush assertions.
`BuildTools/codecoverage.py` reports first-party production engine sources under
`Engine/Source/`; it excludes `Source/Tests/`, `ThirdParty/`,
`GeneratedSource/`, and `Applications/` from the denominator. See
[Source/Tests/README.md](../../../../Source/Tests/README.md) for current local task
notes.

Coverage is platform- and environment-specific. Sources not compiled in the current build have no mapping and are reported separately as untouched. Sources that compile but cannot execute in a headless test process belong in `ENVIRONMENT_EXCLUDED_SOURCES` with a written reason; currently this covers device-backed audio/video, Mongo/updater infrastructure, and the deliberately process-killing diagnostic self-test. Loopback sockets and the debugger endpoint remain in the headline. The report shows scoped, all-source, and excluded buckets independently. An exclusion is a routing decision: the owning platform, windowed run, or real-endpoint integration lane must cover it.

### Focused harness patterns

- **Binary compatibility:** `ClientBinaryCompatibilityPrecedesPlayerSession` uses real engines with equal metadata: mismatched binary digests refuse outdated resources before a player session; matching digests connect.

- **Shared baker fixtures:** header-only `Test_*Helpers.h` stay outside `FO_TESTS_SOURCE`. `Test_BakerHelpers.h`'s real-baker `TestRig` copies three-role outputs via `AddBakedScriptBytecode` into `BakedFiles` before `MakeContext` clears `Outputs`. Disk AS fixtures include Metadata before Proto.

- **Unattended errors:** run each hidden `ApplicationNonInteractiveErrorMessage`, `ApplicationNonInteractiveException`, `ApplicationHeadlessErrorMessage`, `ApplicationHeadlessException`, `ApplicationReportedErrorKeepsRunningByDefault` and `ApplicationFatalErrorEndsProcessWithoutFatalOnReportedError` case by its exact name in a fresh generated unit-test process. Quit state is irreversible; do not run the shared tag as one suite. The headless cases keep `Common.NonInteractive = False`. The exception cases set `Common.FatalOnReportedError = True` and verify that a reported exception requests a failed exit. The two default cases leave it `False` and verify that a reported non-fatal exception leaves the process running while a fatal report still requests a failed exit. The direct-error case verifies that a later successful quit request retains the failed status. These cases exercise the headless implementation; graphical-frontend and pre-application error paths require separate process smokes with log/trace, exit-status and timeout assertions. Run the hidden `ApplicationMainLoopPairsFramesAndFollowsTheRateCap` the same way: only a requested quit leaves the main loop.

- **Attachment teardown:** `CritterAttachmentTeardown` in `Test_ServerEntityLifetime.cpp` uses a self-contained server with any scripting backend. It covers ordinary detach and destruction of either endpoint, counts native exception reports through the existing exception callback while preserving the previous reporter, and decodes the surviving player's `CritterAttachments` packet. `ClientCritterFinalizationDropsAttachmentIds` in `Test_ClientEntityLifetime.cpp` checks view finalization with cached attachment IDs and a surviving peer. Final entity state alone cannot prove clean teardown: a caught native exception may be followed by a successful retry.

- **ImGui panels:** create a backend-less context, set `ImGuiBackendFlags_RendererHasTextures`, and use `ImGui::LogToBuffer(depth)` to auto-open tree nodes and prove nested text rendered. Collapsing headers opt out and need their IDs seeded in `StateStorage`. Destroy the context at scope exit. To cover widget branches, `ImGuiTestHarness::ActivateItem` needs two frames; address controls under child windows with `ActivateChildItem`, draw only the owning panel so another window's focus request cannot erase activation, and clear stale active IDs between presses.
- **Server diagnostics:** a sync point does not itself cover entities. Snapshot not-logged-in players under the publication lock, release it before entity locks, and then acquire one replacement cover for the snapshot and registered world. Keep a real not-logged-in fixture in the test.
- **Inbound remote calls:** entry covers the calling player and its controlled critter. Any second entity needs explicit `Game.Sync`; do not probe an operation expected to violate cover behind script `try/catch`, because the session is torn down before the next probe arrives.
- **Crash reporting:** test non-terminating crash-stream formatting through a private log file, then restore logging to `NUL` or `/dev/null`. Test terminating reporters out of process with `DiagnosticSelfTest`; `main_basic_strong_assert`, `main_fatal_exit`, and `main_failure_exit` distinguish early fatal reporting from raw status-only exit.
- **Fonts without assets:** provide a TrueType fixture in memory (`BakerTests::MakeDefaultTestFont`, rectangles drawn by `BuildTools/generate_test_fonts.py`), add it as `FontDefaults::Default` with `AddDefaultFont()` so client, Mapper, and updater rigs can bind the default font, and bind other faces through the face-list `Game.BindFont`. `SplitLines` emits rect-sized pages, so use a short rectangle when a test needs multiple outputs.
- **Logged-in client/server:** declare login remote calls in both metadata blobs with opposite directions and the correct subsystem/namespace, add at least one project-owned persistent `Player` property before login insertion, then create/switch a critter and transfer it into a location/map to reach world-entry replication. Both `.fomap-bin-*` blobs start with `BAKED_MAP_FILE_MAGIC` and `BAKED_MAP_FILE_VERSION`; after the header, the client layout ends after the hash-table and static-item counts.
- **World reload:** use file-backed JSON, mark expected entities persistent, shut down one server, and start another on the same directory. Reload reaches critters through their owning map or off-map group membership; a runtime critter outside both is not restored.
- **Several servers on one database:** `TestNetwork` in `Test_ServerNetworkHelpers.h` starts complete servers of one process over one database in memory. Every node has settings and a directory of its own, which outlive its engine; the node without a name is a single server. `Kill()` leaves what a process leaves that ends without a word. The hook of `SetWriteHook()` decides about every write of one node: the database takes it, refuses it, takes it and loses the answer, or drops it while the node believes that it is stored.
- **Headless 3D:** bake a non-degenerate triangle, build the description with `ModelInfoBaker`, provide both source and baked mesh entries plus `Metadata.fometa-client` and `ModelAnimationInfo.foinfo`, then instantiate through the null renderer. Build fixture metadata with `BakerTests::MakeMetadataBlob` or `MakeEmptyMetadataBlob`; registration rejects a blob without the required metadata version.
- **Static maps and mapper disk writes:** write the baked-map format header first, then serialize real `Properties::StoreAllData()` payloads for server map records; zero length is invalid. The server payload continues with hashes, critters, and items, while the shorter client payload contains hashes and static items. Mapper save tests need an actual `InputDirs` Maps root containing a reference `.fomap`; prefer `SaveMapToDir`, because plain `SaveMap` may otherwise write into the process working directory. A per-map static item removal is only observable end to end when the *same* static item id appears in both payloads — the server needs it in its `StaticMap` to remove and the client needs a view built from it to drop — so `Test_ClientServerIntegration` carries one such item in both map blobs.

## Current test inventory

The authoritative test-file count and complete sorted filename list are generated from `Source/Tests/Test_*.cpp` into [source-inventory.json](https://fonline.ru/Docs/generated/source-inventory.json). Do not copy the total or full list into prose.

Regenerate and verify it from the engine root:

```bash
python BuildTools/docs_inventory.py --write
python BuildTools/docs_inventory.py --check
```

Use these ownership groups to choose a starting area; the filenames are representative, while the generated JSON is exhaustive:

### Configuration and data sources

- `Source/Tests/Test_CacheStorage.cpp`
- `Source/Tests/Test_ConfigFile.cpp`
- `Source/Tests/Test_DataSource.cpp`
- `Source/Tests/Test_FileSystem.cpp`
- `Source/Tests/Test_Settings.cpp`
- `Source/Tests/Test_SettingsStorage.cpp`

### Common runtime model

- `Source/Tests/Test_ApplicationHeadless.cpp`
- `Source/Tests/Test_AnyData.cpp`
- `Source/Tests/Test_Common.cpp`
- `Source/Tests/Test_EngineMetadata.cpp`
- `Source/Tests/Test_EntityLifecycle.cpp`
- `Source/Tests/Test_EntityProtos.cpp`
- `Source/Tests/Test_Geometry.cpp`
- `Source/Tests/Test_LineTracer.cpp`
- `Source/Tests/Test_MapLoader.cpp`
- `Source/Tests/Test_Movement.cpp`
- `Source/Tests/Test_PathFinding.cpp`
- `Source/Tests/Test_Properties.cpp`
- `Source/Tests/Test_ProtoManager.cpp`
- `Source/Tests/Test_TextPack.cpp`
- `Source/Tests/Test_Timer.cpp`
- `Source/Tests/Test_TwoDimensionalGrid.cpp`

The hidden `ApplicationConsoleInterrupt` probe is driven by
`BuildTools/tests/test_console_interrupt.py` on Windows. Set
`FONLINE_TEST_EXECUTABLE` to an absolute generated UnitTests executable and run
that pytest module. Each Ctrl+C/Ctrl+Break case uses a private hidden console,
waits for the real initialized application, and requires an ordinary successful
quit plus a completion marker. The default native suite excludes this probe;
the Python module skips explicitly on other platforms or without the executable.

The matrix also drives the hidden `ApplicationConsoleInterruptDeferred` probe
for both events. It waits for a release marker without observing application
quit; Python requires it to stay alive after the event, then releases it to
verify the latched quit request and successful completion. Both probes use
ordinary application initialization without an interrupt-handling opt-in.
The outer watchdog owns its worker tree and forcibly stops that tree on timeout.

### Networking and server/client integration

- `Source/Tests/Test_ClientDataValidation.cpp`
- `Source/Tests/Test_ClientEngine.cpp`
- `Source/Tests/Test_ClientRuntimeApi.cpp`
- `Source/Tests/Test_ClientServerIntegration.cpp`
- `Source/Tests/Test_DataBase.cpp`
- `Source/Tests/Test_DataBaseContract.cpp`
- `Source/Tests/Test_DataBaseCrash.cpp`
- `Source/Tests/Test_DataBaseRecoveryLog.cpp`
- `Source/Tests/Test_EntitySync.cpp`
- `Source/Tests/Test_FogOfWar.cpp`
- `Source/Tests/Test_IdSequence.cpp`
- `Source/Tests/Test_LocationAndEntityMgmt.cpp`
- `Source/Tests/Test_ModelAnimation.cpp`
- `Source/Tests/Test_NetBuffer.cpp`
- `Source/Tests/Test_NoiseProtocol.cpp`
- `Source/Tests/Test_NetworkClient.cpp`
- `Source/Tests/Test_NetworkServer.cpp`
- `Source/Tests/Test_NetworkUdp.cpp`
- `Source/Tests/Test_NodeDirectory.cpp`
- `Source/Tests/Test_NodeProtocol.cpp`
- `Source/Tests/Test_ServerEngine.cpp`
- `Source/Tests/Test_ServerEventContracts.cpp`
- `Source/Tests/Test_ServerItems.cpp`
- `Source/Tests/Test_ServerLocationLoading.cpp`
- `Source/Tests/Test_ServerMapOperations.cpp`
- `Source/Tests/Test_ServerNetwork*.cpp`
- `Source/Tests/Test_SecureChannel.cpp`

`Test_DataBaseContract.cpp` runs one suite against every database backend of the build. Mongo joins when
`FO_TEST_MONGO_URI` names a disposable server; each test then uses a database of its own and drops it.

The hidden `DataBaseCrashProcessProbe` is driven by `BuildTools/tests/test_database_crash.py`. Set
`FO_TEST_UNIT_TEST_BINARY` to a generated UnitTests executable, and `FO_TEST_MONGOD_BINARY` to a `mongod` for the
Mongo part, which starts a server of its own on a free port. The driver kills the writing process, or the server,
at random moments. Every restart checks that the stored records are a beginning of the written history and hold
everything that was acknowledged. The `unit-tests` job of `validate.yml` runs this driver for JSON and SQLite. CI has no
Mongo server, so run the driver and the contract suite with `FO_TEST_MONGOD_BINARY` and `FO_TEST_MONGO_URI` yourself when
you change the Mongo backend or the shared database logic.

The [server network](../../explanation/runtime/server-network.md) has tests on several levels. `Test_NodeProtocol.cpp`
searches all orders of the requests of several nodes, with crashes and lost answers, for a part with two owners. It needs
no database, so a changed step is checked there first, also with the hidden `NodeProtocolOrdersOfEventsWide`.
`Test_ServerNode.cpp` runs the ownership of one process against a database that fails at chosen moments, and
`Test_ServerNetwork*.cpp` start complete servers. In `Test_ServerPartOwnership.cpp` three nodes load, move and unload
parts in a random order and are killed at random changes, in the hidden `PartsHaveOneOwnerInALongRandomLife` for minutes.
The other hidden cases of these files go through more seeds or through every single change, for example
`RandomNodesKeepOneWorldForLong` and `ServerNetworkNodeEndsAtEveryChangeOfItsStart`. The default set leaves them out, so run
them by name after a change of the ownership.
`Test_ServerLocationLoading.cpp` covers the loading of locations. The script methods are tested in AngelScript by
`Test_ServerOwnershipScripts.cpp` and in C# by `Test_ManagedScriptOwnership.cpp`. Both also run the example of the network
page, the C# one from `Source/Tests/Fixtures/NetworkExample`, so change the page and these scripts together.
`BuildTools/tests/test_server_node_crash.py` drives the hidden `ServerNodeCrashProcessProbe`: it kills the processes of a
network, and with `FO_TEST_MONGOD_BINARY` also the database, and takes the same variables as the driver above.

### Scripting and script-visible APIs

- `Source/Tests/Test_AngelScriptAlignment.cpp`
- `Source/Tests/Test_AngelScriptServerAdvancedOps.cpp`
- `Source/Tests/Test_ManagedScriptRuntime.cpp`
- `Source/Tests/Test_AngelScriptServerMapOperations.cpp`
- `Source/Tests/Test_AngelScriptServerItems.cpp`
- `Source/Tests/Test_AngelScriptServerEngine.cpp`
- `Source/Tests/Test_AngelScriptMapper.cpp`
- `Source/Tests/Test_AngelScriptLocationAndEntityMgmt.cpp`
- `Source/Tests/Test_AngelScriptEntityLifecycle.cpp`
- `Source/Tests/Test_AngelScriptClientServerIntegration.cpp`
- `Source/Tests/Test_AngelScriptClientEngine.cpp`
- `Source/Tests/Test_AngelScriptAttributes.cpp`
- `Source/Tests/Test_AngelScriptBytecode.cpp`
- `Source/Tests/Test_AngelScriptCall.cpp`
- `Source/Tests/Test_AngelScriptDocumentMigrations.cpp` — compiled-bytecode document migrations on a real server: signature rejection, typed detached values/context, conditional identity domains, idempotency, atomic exceptions, and prototype chains/defaults.
- `Source/Tests/Test_ManagedScriptBaker.cpp`
- `Source/Tests/Test_NativeScripting.cpp`
- `Source/Tests/Test_AngelScriptCommonScriptMethods.cpp`
- `Source/Tests/Test_AngelScriptBuiltins.cpp`
- `Source/Tests/Test_AngelScriptEntityOps.cpp`
- `Source/Tests/Test_AngelScriptServerScriptMethods.cpp`
- `Source/Tests/Test_AngelScriptAgentTools.cpp` — tools, a resource and events registered from AngelScript on a live server and client agent host and called through the protocol.

The AngelScript suites cover its compiler/runtime, bytecode, call bridge, attributes, builtins, and baker. Managed C# has separate evidence layers: `Test_ManagedScriptBaker.cpp` covers native baker generation; `Test_ManagedScriptRuntime.cpp` covers real compiled assemblies and bridge execution; `BuildTools/tests/test_managed_*.py` covers runtime setup, payloads, platforms, callbacks, GC roots, and packaging; `Source/Scripting/Managed/Analyzers/Tests` exercises the Roslyn analyzers, their acceptance probe and CoreScripts conformance (see [Engine-Contract Analyzers for Managed C# Projects](../../how-to/project/engine-contract-analyzers.md#run-the-self-tests)); and `Source/Scripting/Managed/Tests` exercises CoreScripts and generated API bootstrap. Run `CompileManagedScripts` and then a real Managed resource bake to prove the embedding project's configured sources, target assemblies, and `ManagedRuntime/` payload. These layers complement rather than substitute for the backend-neutral entity/script-method tests.

`Test_NativeScripting.cpp` covers the native C++ backend and needs `FO_NATIVE_SCRIPTING`. It checks the role manifest, the generated API module, library loading and refusal, remote-call ownership, hooks, property callbacks, mutable event arguments, reference types and script functions. `BuildTools/tests/test_native_script_libraries.py` and `test_native_script_packaging.py` cover the library build and packaging scripts. `BuildTools/buildtools.py validate native-scripting-server` and `validate native-scripting-client` build those roles with the backend enabled. Run a real resource bake with the project modules as well, because these tests do not compile them.

### Bakers and tools

- `Source/Tests/Test_AngelScriptBaker.cpp`
- `Source/Tests/Test_BakerSetup.cpp`
- `Source/Tests/Test_ConfigBaker.cpp`
- `Source/Tests/Test_EffectBaker.cpp`
- `Source/Tests/Test_ImageBaker.cpp`
- `Source/Tests/Test_MapBaker.cpp`
- `Source/Tests/Test_Mapper.cpp`
- `Source/Tests/Test_MetadataBaker.cpp`
- `Source/Tests/Test_ModelBaker.cpp`
- `Source/Tests/Test_ModelBounds.cpp`
- `Source/Tests/Test_ModelMeshData.cpp`
- `Source/Tests/Test_ModelAnimationData.cpp`
- `Source/Tests/Test_ModelAnimationConverter.cpp`
- `Source/Tests/Test_ModelAnimationPoseProcedural.cpp`
- `Source/Tests/Test_ModelAnimationRuntime.cpp`
- `Source/Tests/Test_ModelSpriteLayout.cpp`
- `Source/Tests/Test_ModelSkeletonCompatibility.cpp`
- `Source/Tests/Test_ModelSourceLoader.cpp`
- `Source/Tests/Test_OzzAnimation.cpp`
- `Source/Tests/Test_ProtoBaker.cpp`
- `Source/Tests/Test_ProtoTextBaker.cpp`
- `Source/Tests/Test_RawCopyBaker.cpp`
- `Source/Tests/Test_TextBaker.cpp`
- `Source/Tests/Test_TextureAtlas.cpp`

The model-animation tests divide the production contract explicitly.
`Test_ModelMeshData.cpp` exercises the mandatory `LFMODMSH` schema-1 mesh-only
header and complete recursive payload codec. It covers geometry, skin palettes,
children, structural validation, trailing data, every truncated header size,
rejection of old headerless data, and exact byte compatibility with the original
schema-1 writer layout.
`Test_ClientEngine.cpp` also bakes a position-only OBJ through `ModelMeshBaker`
and preloads the resulting bytes through the real `ModelManager` parser. This
crosses the `BakerLib`/`ClientLib` boundary and catches payload-layout drift that
a second test-only parser could reproduce instead of detecting.
`Test_ModelSourceLoader.cpp` covers complete source validation, real minimal
OBJ/ASCII-FBX extraction, per-call cache single-flight behavior, shared results,
exception fan-out, and missing inputs. `Test_ModelAnimationData.cpp` exercises the
little-endian archive, joint-remap, and rig-manifest contracts, including
truncation, count/length bombs, ordering, metadata mismatches, and bindings.
`Test_ModelAnimationConverter.cpp` covers canonical conversion and the per-instance
runtime pose: unaligned/owned loading, body blending, movement replacement,
reverse and nearest sampling, stable storage, canonical resolution, and numeric
limits. `Test_ModelAnimationPoseProcedural.cpp` covers bounded procedural pre-rotations
and exact world-matrix overrides; `Test_ModelAnimationRuntime.cpp` covers the
validated direct-model rest path, canonical contributed-joint lookup, and
cross-model joint-link resolution without physical bones.
`Test_ModelBaker.cpp` covers source-backed model-info generation,
dependency-mtime invalidation, exact animation-geometry exceptions, `Base`,
reverse, case-insensitive lookup, and clip deduplication. `Test_ModelAnimation.cpp`
is the timeline/binding behavior gate: controller copies own mutable event state
while sharing only immutable Ozz clip metadata.

After source-loader, mesh-wire, or converter changes, `ForceBakeResources` is
the positive real-content gate: it must parse the project's actual selected FBX
sources and extract their animations successfully. Run ordinary
`BakeResources` afterward to check that the dependency-mtime contract leaves an
unchanged tree incremental-clean.

### Rendering/frontend smoke tests

- `Source/Tests/Test_ImGui.cpp` — pins the backend-less widget-activation and window-state harness used for diagnostic-panel coverage.

- `Source/Tests/Test_EffekseerParticleRuntime.cpp` — runs cooked legacy and modern Effekseer
  effects through the native runtime's real Sprite/Ring callbacks and validates deterministic
  multi-instance topology, FOnline geometry, atlas UVs, all three Z-sort modes, Ring index-budget
  chunking, and facade-level scale reapplication without respawn or timing reset.
- `Source/Tests/Test_ParticleBaker.cpp` — covers `.efkproj` source discovery,
  `.spark`/`.efkproj` output-key mapping, generated binary validation, and
  rejection of authored `.spk`/`.efk` runtime inputs. The build/integration
  bake path exercises the native fixed-profile exporter on real XML projects.
- `Source/Tests/Test_Rendering.cpp`

### Ownership summary

| Area | Typical coverage and starting points |
|---|---|
| Essentials and low-level utilities | Logging, containers, serialization, filesystem, exceptions, memory, platform, smart pointers, stack traces, strings, time, and worker primitives. |
| Configuration and data sources | Cache storage, config parsing, data sources, filesystems, and `Test_Settings.cpp`. |
| Common runtime model | Metadata, entities/prototypes, geometry, map loading, movement, line tracing, and path finding. |
| Networking and server/client integration | Network buffers, connection flows, ordered UDP, server engine/map operations, client runtime ABI, updater, and database behavior. |
| Scripting and script-visible APIs | AngelScript, Managed C# and native C++ backends, bakers, generated APIs, callbacks/async behavior, entity ops, exports, script methods, synchronization, and value semantics. |
| Bakers and tools | Baker, metadata/resource packers, mapper/editor tools, asset processors, and tool-side regressions. |
| Frontend and rendering | Application init, frontend/rendering smoke cases, headless behavior, and renderer-facing contracts. |

Managed interop changes require both generated-shape and live-runtime evidence.
`Test_ManagedScriptBaker.cpp` pins dense ABI ids, typed settings and scalar/value
property routes, raw-byte fixed-value arrays, `FillInnerEntities`, generated
callback adapters and wrapper factories, and inclusion of `*Abi.gen.cs` in the
bake stamp. The native frame test deliberately passes an unaligned packed buffer
through `ManagedAbiNativeFrame` and verifies aligned arguments, selective
mutable/result copy-back, bounds checks, and value preservation.

`CoreScripts/InteropProbe.cs` is the reusable live probe. It compares runtime
invoke, classic thunk, and `UnmanagedCallersOnly` callback transports where
dynamic code exists; exercises enum/bool/int64/value/`hstring`, exceptions,
collections, nested entries, native threads, instance and virtual targets; and
reports managed bytes plus per-thread native counters for handles, lookups,
objects, and wrappers. Native allocation counts are available only in Tracy
builds. Latency is observational rather than a CI threshold, but allocations,
delivery counts, and transport checks are assertions. On browser and device
clients set `ManagedScript.InteropProbeOnStart=True` and require the closing
`INTEROP-TRANSPORT summary` to report zero failures; interpreter-only Web tests
runtime invoke and skips transports that need compiled code.

## Validation routing by change type

- Essentials utilities: start with [Essentials.md](../../reference/native/essentials.md) and its list of essentials tests.
- Config, file lookup, caches, resource packs: [Configuration and Data Sources](../../reference/settings/configuration-and-data-sources.md), parser/filesystem/cache tests, and affected bake/runtime consumers.
- BuildTools/CMake/generation: [BuildTools Pipeline](../../reference/cmake-and-buildtools/pipeline.md), [GeneratedApiAndMetadata.md](../../reference/metadata/index.md), codegen/property/metadata tests, and at least one generated target.
- Bakers/resources: [Baking Pipeline](../../explanation/content-pipeline/baking.md) and the matching baker tests.
- Runtime entity/map/persistence/networking: [Entity Model](../../explanation/entity-and-property-model/), [Maps and Movement](../../explanation/maps-and-movement.md), [Persistence](../../explanation/persistence/), [Networking](../../explanation/authority-and-networking/), and the focused runtime tests.
- Client/frontend/server: [Client Runtime](../../explanation/runtime/client.md), [Frontend and Rendering](../../explanation/rendering/), [Server Runtime](../../explanation/runtime/server.md), and the matching integration/smoke tests.
- Scripting: [Scripting](../../explanation/scripting-runtime/), [Managed C# Scripting](../../how-to/scripting/managed-csharp.md), [Native C++ Scripting](../../how-to/scripting/native-cpp.md), [Script Lifecycle and Concurrency](../../how-to/scripting/lifecycle-and-concurrency.md), [AngelScript Style and Refactoring](../../how-to/scripting/style-and-refactoring.md), [Script Methods Map](../../reference/script-api/method-ownership.md), [Nullability](../coding-contracts/nullability.md), and the script/baker/method tests. Route AngelScript attributes and mutable globals to its dedicated suites; route Managed generation, indexed ABI/native-frame transport, analyzers, async callbacks, runtime payloads, and packaging to the matching native, Python, and C# suites; route native C++ modules to `Test_NativeScripting` and the `test_native_script_*` library and packaging tests; route shared server cover/lock behavior to `Test_EntitySync` plus the affected script-method/entity tests.

## Adding or removing tests

1. Add the new `Source/Tests/Test_*.cpp` file with deterministic Catch2 tests.
2. Add it to `FO_TESTS_SOURCE` in `BuildTools/cmake/stages/EngineSources.cmake`.
3. Run `python BuildTools/docs_inventory.py --write` so the generated filename list and count stay current.
4. Update this page only when the new test changes an ownership group or validation route.
5. Run the focused test binary and, when practical, `RunUnitTests`.
6. If coverage behavior changed, verify the relevant coverage target.

## Validation checklist

1. `python BuildTools/docs_inventory.py --check` proves the generated filename list and count match `Source/Tests/`.
2. `python BuildTools/docs_validate.py` proves the generated artifact and documentation links are current.
3. Target names are described as generated from `FO_DEV_NAME`, not hard-coded as universal engine names.
4. If `TestingApp.cpp`, `FO_TESTS_SOURCE`, ownership groups, or coverage target wiring changes, update this page in the same change.

## See also

- [Profiling](../../how-to/quality/profiling.md) for Tracy build modes, workload isolation, and
  performance captures.
- [Native, AngelScript, and Managed C# Debugging](../../troubleshooting/debugging.md) for backend-specific diagnosis.
