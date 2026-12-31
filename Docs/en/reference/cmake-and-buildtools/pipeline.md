---
layout: default
title: BuildTools Pipeline
locale: en
document_id: buildtools-pipeline
permalink: /Docs/en/reference/cmake-and-buildtools/pipeline.html
---

# BuildTools Pipeline

This document explains the staged CMake pipeline under `BuildTools/cmake/`. It is a source-grounded companion to [Build Workflow](../../how-to/build/): use the workflow guide for how to approach builds as a user, this file for implementation ownership, [ProjectDependencies.md](../../../ProjectDependencies.md) for project-local targets and role linking, the [generated CMake reference](../cmake/index.md) for exact project-facing CMake declarations, the [generated helper CLI reference](../helper-cli/index.md) for executable helper syntax/ownership, the [generated native-extension reference](../../../generated/native-extension/index.md) for source roles and hooks, and the [generated package reference](../packages/index.md) for `DefinePackage` and payload contracts.

## Ownership model

FOnline is normally configured from an embedding game project. The engine supplies CMake stages and helpers; the game project supplies values such as product names, main config, enabled targets, output paths, packages, scripts, and platform choices.

## Interface decision

Use the existing owner instead of inventing a second interface. For a CMake
option, precedence is the matching `FO_` environment variable, then an existing
CMake cache or `-D` value, then project `SetOption` value, then the declared
interface default. The Engine supplies CMake stages and helpers; the game
project supplies values.

For commands, `BuildTools/buildtools.py create_parser()` owns the main CLI,
individual helper-script parsers own their command lines, and `package.py` plus
the package declaration own payload contracts. Helper CLIs are revision-pinned
implementation interfaces: automation must pin an Engine revision and consume
`BuildTools/HelperCliInterface.json` or its generated reference rather than
guessing cross-revision compatibility.


## Source paths inspected

- `BuildTools/Init.cmake`
- `BuildTools/cmake/ProjectInterface.json`
- `BuildTools/cmake/stages/Init.cmake`
- `BuildTools/cmake/stages/ProjectOptions.cmake`
- `BuildTools/cmake/stages/ThirdParty.cmake`
- `BuildTools/cmake/stages/EngineSources.cmake`
- `BuildTools/cmake/stages/Codegen.cmake`
- `BuildTools/cmake/helpers/EnsureCodegenOutputs.cmake.in`
- `BuildTools/cmake/stages/CoreLibs.cmake`
- `BuildTools/cmake/stages/Applications.cmake`
- `BuildTools/cmake/stages/ScriptsAndBaking.cmake`
- `BuildTools/cmake/stages/Packages.cmake`
- `BuildTools/cmake/stages/Finalize.cmake`
- `BuildTools/cmake/helpers/Build.cmake`
- `BuildTools/cmake/helpers/Commands.cmake`
- `BuildTools/cmake/helpers/Options.cmake`
- `BuildTools/cmake/RunTestExecutable.cmake`
- `BuildTools/cmake/helpers/State.cmake`
- `BuildTools/cmake/helpers/WriteBuildHash.cmake`
- `BuildTools/codegen.py`
- `BuildTools/EffekseerEditor/build.ps1`
- `BuildTools/managed_runtime_payload.py`
- `BuildTools/codecoverage.py`
- `BuildTools/android_device.py`
- `BuildTools/web/simple-web-server.py`
- `BuildTools/HelperCliInterface.json`
- `BuildTools/docs_helper_cli.py`
- `BuildTools/docs_cmake.py`
- `BuildTools/PackageInterface.json`
- `BuildTools/docs_package.py`
- `BuildTools/tests/validate_package_interface.cmake`
- `BuildTools/tests/validate_project_interface.cmake`
- `BuildTools/package.py`
- `BuildTools/tests/test_package_include.py`
- `BuildTools/msicreator/createmsi.py`

Important consequences:

- Do not document one game's final target list as universal engine behavior.
- Prefer stage responsibilities and option names over hard-coded generated target names.
- Validate build changes through an embedding project preset whenever possible.

`BuildTools/cmake/helpers/State.cmake` obtains the configuration-variable list
from `cmake --help-variable-list` in memory. Configuration and script-mode
checks must not create a `cmake-vars.txt` snapshot in the source tree.

## Stage files

The staged pipeline lives in `BuildTools/cmake/stages/`. Configure-time stage order, entrypoint names, and hook checks are implemented in `BuildTools/Init.cmake`. `BuildTools/cmake/ProjectInterface.json` mirrors that surface for the generated [stage reference](../cmake/stages.md), and `validate_project_interface.cmake` rejects drift in stage order, entrypoints, hook points, and source paths.

### `Init.cmake`

Establishes baseline configuration. It declares every public project option directly, then checks required values and establishes the build hash and common generation context. `BuildTools/cmake/ProjectInterface.json` records the same required inputs, cache types, defaults, allowed values, categories, and override precedence for the generated [options reference](../cmake/options.md); the structural test verifies that every modeled option is present in this stage. Update the stage and manifest together when a public option changes.

The manifest includes the independent `FO_SPARK_PARTICLES` and `FO_EFFEKSEER_PARTICLES` backends. Both default to `OFF`; an embedding project can enable either or both during a migration. Backend source files remain in stable engine source lists and guard their implementations with the corresponding macro. A disabled backend contributes no third-party target, compiled runtime or Mapper implementation, runtime resource extensions, or baker implementation.

`FO_UNITY_BUILD` opts first-party core libraries and applications into CMake unity compilation and defaults to `OFF`. `FO_UNITY_BUILD_BATCH_SIZE` defaults to `32` and must be a positive decimal integer even when the feature is disabled. `ProjectOptions.cmake` owns that validation; `Build.cmake` applies `BATCH` mode only from `AddCoreStaticLibrary` and `SetupApplicationTarget`, leaving bundled third-party targets outside Unity compilation. See [Unity builds](../../how-to/build/#unity-builds) for adoption and memory trade-offs.

On Linux, the linker excludes the Engine's static LibreSSL archives from the
executable's dynamic symbol table. The managed OpenSSL shim opens system
`libssl` for Roslyn cryptography; without this boundary, that library could
resolve its own internal calls against LibreSSL's unversioned symbols.

### `ProjectOptions.cmake`

Normalizes and validates project-level option combinations. Examples from the current stage include checks around code coverage, build mode combinations, and scripting/tool compatibility such as `FO_BUILD_ASCOMPILER` requiring AngelScript support.

Start here when a combination of options should be rejected or derived before source lists and targets are created.

### `ThirdParty.cmake`

Adds bundled engine third-party libraries. The stage comment notes that it installs a `find_package()` interceptor before third-party `AddSubdirectory()` calls so vendored libraries cannot silently reach into the host system.

Managed-runtime source preparation is target-sensitive. Before each source
build, `buildtools.py` removes the repo-local MSBuild task semaphore so a tree
first built for desktop cannot skip Android-only task projects and fail later
with `MSB4062`. It also passes `NuGetAudit=false`: the runtime revision is pinned
and warnings are errors, so a newly published advisory must not make an unchanged
tag unrestorable. The shipped payload still contains CLR assemblies, not the
native packages named only by the runtime repository's restore graph.

The Windows x86 and Android Mono patches return constant `false` for hardware
intrinsic `IsSupported` properties that their JIT cannot implement. Without the
fallback, CoreLib's recursive property body can overflow the stack before the
first frame. Managed-runtime cache markers include this source-patch contract;
prebuilt runtimes must already contain it.

The nested runtime build drops the parent project's `ArtifactsPath` so that
the SDK keeps separate output directories for each target framework.

Windows Mono retries refused thread suspensions during garbage collection.
If a context read fails, Mono releases its suspension, yields and suspends the
thread again before retrying. Persistent refusals still abort after five seconds.
The `_context_retry` suffix on the Windows ready marker forces a runtime rebuild.
Windows Mono also uses its upstream
`VirtualQuery` stack-bounds path instead of the Windows 8-only
`GetCurrentThreadStackLimits` export. Otherwise that static import prevents a
Windows 7 loader from starting the client before any engine code runs. The
`_win7_stack_bounds` ready-marker suffix forces a rebuilt Windows runtime;
prebuilt runtimes are adopted as given and must already include both patches.
The linked PE import check covers the statically linked runtime too, but does
not replace a live Windows 7 startup test. Linux managed builds link the OpenSSL
cryptography shim in addition to the native and globalization shims. See
[Managed C# scripting](../../how-to/scripting/managed-csharp.md#runtime-loading-isolation-and-shutdown)
for the runtime safety and fragment-compilation contract.

Start here when a bundled dependency is added, removed, or needs build isolation rules.

Nested managed-runtime builds take the lower supplied `CMAKE_BUILD_PARALLEL_LEVEL`
or `DOTNET_PROCESSOR_COUNT` as the processor budget. BuildTools sets the latter
only in the child environment and appends `/maxcpucount:N`, capped at MSBuild's
maximum of 1024 nodes. Windows MSBuild's default node count does not honor the
environment override alone; Mono's `Environment.ProcessorCount` receives the
uncapped processor budget. Every supplied nonempty limit must be a decimal integer
from 1 through 65535. With neither override, existing processor selection remains.
`test_runtime_build_budget.py` exercises actual MSBuild with a larger wrapper
default; an environment-only cap is not sufficient evidence.

### `EngineSources.cmake`

Builds source lists and generated resource files used by later stages. It appends source lists for engine layers such as Essentials, Common, Frontend, Client, Server, Tools, Scripting, and tests. It also prepares app icon/resource data such as the generated Windows `.rc` file.

Start here when a new hand-authored source file must become part of a core engine library.

### `Codegen.cmake`

Constructs the code-generation command and output set. It passes project and engine metadata to `BuildTools/codegen.py`, including main config, build hash, generated output path, project names, embedded data capacity, metadata source files, and added common headers.

`CodeGeneration` tracks the argument file, metadata, templates, generator,
Engine version and Git inputs through the `CodeGenTouch` stamp. Switching
project branches at the same commit updates `FO_GIT_BRANCH`. In an Engine
checkout, `CodeGenerationRevision` checks the tracked worktree on each build
and updates its input file when the revision or its `-dirty` suffix changes.
The generator replaces each changed file atomically. The comparison preserves
line boundaries and treats LF and CRLF as equivalent. Unchanged headers,
includes and C++ files keep their timestamps even after `ForceCodeGeneration`.
Before consumers run, `EnsureCodegenOutputs.cmake` restores missing outputs
using the same generator command, including on Makefiles where byproduct
dependencies alone cannot repair them. Generator failures remain build failures.
Changed arguments or metadata still regenerate outputs and rebuild consumers
when their content changes. `test_codegen_cmake_dependencies.py` exercises
normal/forced generation, invalidation, missing header/source repair and repair
failure with Makefiles and Ninja. These generator-specific checks do not prove
that Visual Studio avoids repeated generation after a no-change reconfigure.

For Managed builds, `ManagedPInvokeTable` waits for `SetupManagedRuntime`.
The generated lookup table depends on the symbol reader, the generator and
the shim archives themselves. Replacing an archive refreshes its table even
when the runtime setup marker is unchanged. The fixed source path
`ManagedPInvokeTable.gen.cpp` includes the Debug or Release table selected
by the same configuration as Mono.

Related doc: [GeneratedApiAndMetadata.md](../metadata/index.md).

### `CoreLibs.cmake`

Creates core static libraries from the source lists prepared by `EngineSources.cmake`. Current responsibilities include libraries such as Essentials, Common, frontend/headless app layers, AngelScript, Managed, and Native scripting libraries, client/server libraries, baker libraries, and testing support depending on enabled options.

`EngineSources.cmake` includes the native `EffekseerCompiler.h/.cpp` module in
`BakerLib`. With Effekseer particles enabled, `ParticleBaker` calls it directly
to compile fixed Editor-1.80.5 `.efkproj` XML and obtain each project's
referenced-resource list for the per-effect path/size/write-time snapshot under
`BakeOutput/.baker-cache`. Runtime libraries and Web clients do not depend on a
compiler target or host process; they consume pre-baked `.efk`. A server-only
build no longer enables BakerLib merely because `FO_BUILD_SERVER` is set.

When `FO_NATIVE_SCRIPTING_STATIC_ROLES` names a role, `Init.cmake` looks for the native script project that a bake generated, and this stage adds it to the build. The applications of that role then link its library; see [Link a library statically](../../how-to/scripting/native-cpp.md#link-a-library-statically).

Start here when source grouping, library dependencies, or runtime layer boundaries change.

### `Applications.cmake`

Creates executable and shared-library applications from `Source/Applications/*.cpp`. It uses helpers such as `AddExecutableApplication` and `AddSharedApplication` and project variables such as `FO_DEV_NAME`, output paths, platform flags, and enabled build modes.

Examples of entry points wired here include client, client runtime library, client headless variants, server variants, mapper, animation, particle, and geometry viewers, baker, baker library, AngelScript compiler, Managed script baker, fuzzing app, and testing app depending on options. There is no generic Editor application or validation target.

When `<FO_DEV_NAME>_BakerLib` is built, the stage also copies it next to every client and server executable that prebakes resources on startup; see [Embedding](../../how-to/build/embedding-project.md#baker-library-next-to-prebaking-applications).

Effekseer Editor is intentionally absent from this stage and from the
application target graph. Its standalone `BuildTools/EffekseerEditor/build.ps1`
entry point configures and builds upstream sources independently of an
embedding project's FOnline CMake configuration.

With every generator, `RunUnitTests` invokes the test executable through the script-mode runner `BuildTools/cmake/RunTestExecutable.cmake`. The runner captures stdout and stderr in `<build-dir>/Testing/<target>-<config>.log` and fails the CMake command when the process exit code is non-zero (echoing the captured output first) or when the output has no Catch2 summary. A positive `FO_TEST_SHARD_COUNT` environment variable makes it run that many Catch2 shards in separate processes, each with a `-shard<index>` log and the same pass conditions. `FO_TEST_SHARD_JOBS` sets how many of them run at the same time, one by default. This preserves expected negative-test diagnostics without letting MSBuild reinterpret lines containing words such as `error` as build failures. The code-coverage run targets call `BuildTools/codecoverage.py` instead.

Native non-cross-compiling Windows, Linux and macOS configurations also build
`FOnlineResourcePackHash` before the baker and CMake package targets. This host-only
C ABI library is independent of Engine allocation, profiling and sanitizer runtimes;
it is not linked into or shipped with game applications. Standalone builds use
`cmake -S BuildTools/resource-pack-hash -B <build>` and `cmake --build <build>`.
See the [packaging hash backend](../../how-to/release/packaging.md#reproducibility-and-provenance).

See [Applications](../applications.md).

### `ScriptsAndBaking.cmake`

Creates custom targets for script compilation and resource baking. Current responsibilities include:

- AngelScript compilation through the project AS compiler target when AngelScript scripting is enabled.
- Managed C# compilation through the standalone project `ManagedScriptBaker` when `FO_MANAGED_SCRIPTING` is enabled. `CompileManagedScripts` follows `CodeGeneration`, uses the configured managed source directories/references/analyzers, and emits per-pack target assemblies plus API/ABI `.gen.cs`, `.gen.csproj`, and `.gen.sln` files. Runtime setup and payload preparation are separate targets.
- Resource baking through the project baker target. This also builds the Native C++ script libraries: the `NativeScript` baker configures and compiles its generated CMake project during the bake, so this stage has no separate native script target.
- Build-hash/write-hash support for baked resources.
- Normal and forced bake targets.
- The public `AddBakingTarget(<target> [SUB_CONFIG <name>] [FORCE] [COMMENT <text>])` helper for project-owned bake variants. Call it after `SetupScriptsAndBaking()` so the project baker exists; every added target reuses the standard codegen dependency, output working directory, config application, and resource build-hash update.

Related docs: [Baking Pipeline](../../explanation/content-pipeline/baking.md), [Scripting](../../explanation/scripting-runtime/), [Managed C# Scripting](../../how-to/scripting/managed-csharp.md), and [Native C++ Scripting](../../how-to/scripting/native-cpp.md).

### `Packages.cmake`

Binary fields are patched in place with payload/reservation bounds checked before each write; the field-local failure boundary and Engine-owned regressions are described in [packaging](../../how-to/release/packaging.md).

Creates package targets from `FO_PACKAGES` and calls `BuildTools/package.py` with project context such as main config, build hash, developer name, nice name, input/output paths, platform/architecture/config data, and the current `BINARY` entry's optional output postfix.

The local `package-web-debug` and `package-android-debug` wrappers pass
`-resource-pack-compress-level 1` for Raw payloads; distribution-bundle
compression remains inherited from project configuration. The wrapper regression
`test_buildtools_debug_packaging.py` checks the generated commands against the
actual packager parser for Web and every supported Android architecture,
multiple debug configurations and paths with spaces.

`DefinePackage` declaration clauses, accepted runtime targets/platforms/architectures, pack tokens, support status, and payload effects are modeled in `BuildTools/PackageInterface.json` and rendered in the [generated package reference](../packages/index.md). The manifest is documentation/validation data; `DefinePackage`, `Packages.cmake`, and `package.py` remain the runtime authorities. Focused and structural tests compare the modeled grammar and dimensions with those implementations. The embedding project still owns which valid combinations it declares.

`POSTFIX <value>` follows a single `BINARY` clause and is never inherited by sibling entries. It must match the `FO_BINARY_OUTPUT_POSTFIX` used when that binary was built, because both sides participate in the input-directory name and packaged runtime identity. The `win32-win7` and `win64-win7` package architecture keys resolve to canonical `win32` and `win64` binary architectures; their legacy toolset choice comes from `buildtools.py`, while an explicit postfix such as `POSTFIX Win7` keeps the produced Raw/Zip/Wix names distinct. Run `BuildTools/check_windows7_imports.py` against every linked Win7 PE before packaging or publication.

`package.py` owns the reusable package payload layout and optional post-processing. It records target-logical `0644`/`0755` file modes independently of the host filesystem, supplies them directly to ZIP/TAR writers, and merges Raw/Root records across package parts in the versioned package-root `.lf-package-modes.json` publication handoff. Manifest paths must be normalized POSIX-relative payload paths; absolute, drive-qualified, escaping, and backslash forms fail validation. A publisher of raw trees must apply the handoff and omit it from the public payload.

For a Windows Client package that includes the `Wix` pack, `package.py` invokes `msicreator/createmsi.py` to build an MSI after the Raw payload is staged: the MSI gets the temporary `INSTALLED` marker used by installed-client writable-path resolution, registers the deep-link URI scheme when the project names one, creates Start Menu + Desktop shortcuts and an Add/Remove Programs icon, and always presents an editable installation-directory dialog. Both supported build hosts use the same inline dialog authoring, so the dialog does not disappear when production runs `wixl` on Linux. The MSI is a **required** artifact when the `Wix` pack is requested. POSIX hosts require `wixl` 0.102 or newer with its bundled `ui` extension. Windows searches `FO_WIX_ROOT`, the prepared sibling `wix3` directory, then `candle`/`light` on `PATH`; `buildtools.py prepare-workspace wix` downloads the WiX v3 release pinned by `ThirdParty/wix` into that workspace with the normal mirror and SHA-256 checks. Windows `light` first runs normal ICE validation and retries once with `-sval` only for the exact diagnostic that the Windows Installer service is unavailable; authoring, linker, ordinary ICE, and fallback failures remain fatal. A missing toolset or generator/build error fails the package. On Debian/Ubuntu, `wixl` ships in its own `wixl` apt package, not in `msitools`; `common-packages` includes `php-cli` for the common runner contract. All installer values are read from the embedding project's config with the selected sub-config applied, so the packager stays game-agnostic:

The generated installation-directory dialog is sequenced after `CostFinalize`; placing it only before `ProgressDlg` can let `wixl` run it while `INSTALLDIR` is still empty (MSI error 2343). The reusable sequencing contract and host-specific checks are in [packaging and release](../../how-to/release/packaging.md).

- product/manufacturer/comments name ← `Common.GameName` (falls back to the package nice name)
- `ProductVersion` ← `Common.GameVersion`, which must be numeric (`x.y.z[.w]`). The packager resolves the references of every setting it reads, files relative to the main config directory, so `$FILE{VERSION}` yields the version itself
- deep-link URI scheme ← `Packaging.MsiUriScheme` (optional; empty registers none). A link of this scheme starts the client with `--DeepLinkUri <link>`
- stable WiX `UpgradeCode` ← `Packaging.MsiUpgradeCode` (required; must never change once an MSI has shipped)
- Add/Remove Programs icon ← `Packaging.MsiIcon` (optional)
- install directory name and MSI base name ← the package nice name; the base name also takes the `POSTFIX` value as `_<postfix>`

The product uses `InstallScope="perUser"`. Start Menu and Desktop shortcut components have distinct `HKCU` key paths, PATH registration sets `System="no"`, and generated directory components include uninstall cleanup. An explicit `INSTALLDIR` passed to `msiexec` has highest priority. Otherwise a first-time interactive install prefers the path remembered by an earlier MSI, then the per-user writable `%LOCALAPPDATA%\<nice-name>` fallback. The selected path is stored under `HKCU\Software\<nice-name>\InstallLocation`, and the directory screen always permits direct editing or browsing, including an explicit `Program Files` choice. The standalone MSI does not inspect or target Steam or another store's installation infrastructure.

An MSI upgrade deliberately keeps a remembered `Program Files` path instead of moving an existing tree. The refreshed `INSTALLED` marker still routes cache, logs, resources, and native runtime updates to the per-user writable overlay described in [Client Updater](../../explanation/runtime/client-updater.md), so the retained executable location does not block later self-updates.

The portable Raw/Zip artifacts are finalized before the MSI step and never carry the `INSTALLED` marker, so they stay portable.

Managed class libraries remain resource payload rather than binary companions. When several binary variants share one updater target, `package.py` validates every prepared `ManagedRuntime` tree and selects the least-qualified matching binary entry, normally the default Release build, to produce the single target-wide resource pack. Independently built equivalent CoreLib payloads are not required to be byte-identical.

`package.py` writes each non-Embedded target pack as `.fores` from the filtered loose bake output; `Embedded` remains ZIP inside the executable. `Packaging.ResourcePackCompressLevel` and `Packaging.ResourcePackMinCompressGain` govern `.fores` blobs, while `Packaging.BundleCompressLevel` governs outer bundles; Embedded always takes zlib's default level, because it must fit the field reserved in the executable. One-run overrides are `-resource-pack-compress-level` and `-bundle-compress-level`. The format and updater selection/recovery contract are in [Resource Pack Format](../../../ResourcePackFormat.md) and [Client Runtime Split and Updater](../../explanation/runtime/client-updater.md).

An embedding build may set `FO_RESOURCE_ARCHIVE_CACHE_HELPER` to a Python helper implementing `restore|store|release --key <sha256> --archive <path>`. The key covers stable entry names and contents plus the compression level and minimum gain. A restored or newly written archive always passes the same check of exact entry names, sizes, and content hashes; misses and an optional-cache-unavailable result fall back to local creation, while other helper failures remain packaging errors. Repeated identical archives in one packaging process reuse the first validated result.

`-resource-pack-jobs N` or `FO_RESOURCE_PACK_JOBS` (default `1`) bounds independent `.fores` archives to positive `N` spawned workers. Pack-name/destination collisions stay ordered within one worker; every archive still passes full payload validation. Workers finish before runtime-pack rewriting or failure cleanup. See [Packaging and Release](../../how-to/release/packaging.md#reproducibility-and-provenance) for batching, cache state, resource limits and the unchanged reproducibility boundary.

When several package parts append to one `SingleZip`, byte-identical files at
the same archive path are coalesced into one entry. Different contents at the
same path are a packaging error; the packager never emits ambiguous duplicate
ZIP names.

The universal package schema has no `EffekseerEditor` binary role. Separately
built tools are declared alongside `BINARY` parts with
`INCLUDE <source-path-glob> <target-path-in-pack>`. The source glob is relative
to `FO_OUTPUT_PATH`. After the ordinary binary parts are assembled, `package.py include`
replaces the included target tree and updates an existing `SingleZip`
without duplicate or stale entries. It takes the package `CONFIG` through the
required `-config` argument and compresses the entries with its
`Packaging.BundleCompressLevel`. This path is covered by
`BuildTools/tests/test_package_include.py`.

Start in `Packages.cmake` when package target wiring changes. Start in `BuildTools/PackageInterface.json` plus `package.py` when declaration vocabulary, supported combinations, payload layout, artifact behavior, packager arguments, or package-time installer metadata changes.

### `Finalize.cmake`

Performs final solution/project organization and late reporting. Current responsibilities include target folder grouping, optional ReSharper settings copy, third-party dummy grouping, and verbose cache-variable reporting when `FO_VERBOSE_BUILD` is enabled.

Start here for final target organization or post-generation diagnostics, not for source ownership or build feature validation.

## Helper files

Reusable helpers live in `BuildTools/cmake/helpers/`:

- `Build.cmake` — build/target creation helpers, including executable-only `/LARGEADDRESSAWARE` for Windows x86; see [address-space limits and validation](../../how-to/build/#windows-x86-address-space).
- `Commands.cmake` — command target helpers.
- `Options.cmake` — option/value helpers.
- `State.cmake` — staged pipeline state/hook support.
- `WriteBuildHash.cmake` — writes the configured `FO_BUILD_HASH` supplied as `BUILD_HASH`
  into native binary markers. The native baker writes the resource marker
  while holding its output lock. It does not reread Git HEAD or choose a new
  random identity when the marker is written. Markers therefore match the build
  identity embedded in the configured native applications, including source
  archives without Git and output paths containing spaces.
  `BuildTools/tests/test_cmake_build_hash.py` verifies actual compiled applications
  and both standard baking targets before and after a Git revision change.
  Its temporary source tree stages the unchanged helpers from the Engine checkout,
  so the fixture also works when Windows stores the checkout and temporary files
  on different drives.

When a stage needs reusable behavior, prefer adding a helper here instead of copy-pasting logic between stages.

Helper location does not make a command public. Only the selected commands declared in `BuildTools/cmake/ProjectInterface.json` and rendered in the [helper reference](../cmake/helpers.md) are the documented embedding-project surface; all other helper commands remain internal implementation details.

## Stage hooks

Stage comments reference the hook convention:

```cmake
AddStageHook(<StageName> Pre|Post <macro-name>)
```

Use hooks when an embedding project or a later refactor needs to extend stage behavior without editing the middle of a stage body. Keep hook behavior documented near the owning stage or in the project docs if it is game-specific.

The generated [stage and hook reference](../cmake/stages.md) is the documented inventory of supported stage names, entrypoints, and hook positions; `BuildTools/Init.cmake` remains configure-time authority.

## Change routing

- New project option: declaration in `Init.cmake`, combination validation in `ProjectOptions.cmake`, and matching documentation data in `BuildTools/cmake/ProjectInterface.json`.
- New vendored dependency: `ThirdParty.cmake`.
- New project-local dependency or role link: [ProjectDependencies.md](../../../ProjectDependencies.md), the pinned revision's consumed `FO_*_LIBS` list, and the embedding-project target/package matrix.
- New engine source file: `EngineSources.cmake` and maybe `CoreLibs.cmake`.
- New generated metadata/API behavior: `Codegen.cmake` and [GeneratedApiAndMetadata.md](../metadata/index.md).
- New helper command or argument: the executable `create_parser()`, `BuildTools/HelperCliInterface.json`, [helper CLI reference](../helper-cli/index.md), and `BuildTools/docs_helper_cli.py`.
- New project-native source role, hook, or binding rule: `BuildTools/NativeExtensionInterface.json`, [NativeExtensions.md](../../../NativeExtensions.md), [generated/native-extension/index.md](../../../generated/native-extension/index.md), and `BuildTools/docs_native_extension.py`.
- New script compile or resource bake behavior: `ScriptsAndBaking.cmake`, [Baking Pipeline](../../explanation/content-pipeline/baking.md), [Scripting](../../explanation/scripting-runtime/), and the backend-specific AngelScript, [Managed C#](../../how-to/scripting/managed-csharp.md), or [Native C++](../../how-to/scripting/native-cpp.md) guide.
- New executable/tool entry point: `Applications.cmake` and [Applications](../applications.md).
- Auxiliary-tool build recipes: `BuildTools/buildtools.py build-auxiliary`,
  `BuildTools/EffekseerEditor/build.ps1`, and [Tools.md](../../../Tools.md).
- New package declaration, support combination, layout, or artifact: `BuildTools/PackageInterface.json`, `Packages.cmake`, `BuildTools/package.py`, [generated package reference](../packages/index.md), `BuildTools/msicreator/createmsi.py` when relevant, plus platform docs.
- Final target organization or verbose diagnostics: `Finalize.cmake`.

## Validation checklist

For BuildTools changes:

1. Run `cmake -P BuildTools/tests/validate_project_interface.cmake` for project-interface changes.
2. Run `python BuildTools/tests/test_docs_cmake.py` and `python BuildTools/docs_cmake.py --check` after regenerating the CMake reference.
3. Configure from a real embedding project root.
4. Use the narrowest preset that exercises the changed stage.
5. For source-list changes, verify the affected target builds.
6. For codegen changes, verify generated files and script API consumers.
7. For baking changes, run normal and forced bake paths when relevant.
8. For Effekseer Editor changes, run `buildtools.py build-auxiliary
   effekseer-editor Release` on Windows win64 and inspect the staged
   managed/native/resources payload; exercise the package `INCLUDE` when the
   developer-package layout changes.
9. For package changes, run the affected package target and inspect output layout; for WiX/MSI changes, also verify the generated installer config/registry values or run the installer build on a host with WiX/wixl.
10. For package-interface changes, run `python BuildTools/tests/test_docs_package.py`, `cmake -P BuildTools/tests/validate_package_interface.cmake`, and `python BuildTools/docs_package.py --check` after regeneration.
11. For native-extension interface changes, run `python BuildTools/tests/test_docs_native_extension.py`, `cmake -P BuildTools/tests/validate_native_extension_interface.cmake`, and `python BuildTools/docs_native_extension.py --check` after regeneration.
12. Compare all regenerated API/CMake/main-CLI/package/helper-CLI/native-extension models with the intended base through `BuildTools/docs_contract_diff.py`; complete any required [contract disposition](../../contributing/contract-change-management.md).
13. Run documentation link checks if docs changed.
14. Run `git diff --check` before reporting completion.
