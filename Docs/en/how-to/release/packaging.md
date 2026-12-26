---
layout: default
title: Packaging and Release
locale: en
document_id: packaging-and-release
permalink: /Docs/en/how-to/release/packaging.html
---

# Packaging and Release

This guide turns an embedding project's compiled FOnline applications and baked resources into reviewable release artifacts. It owns the reusable Engine procedure and its evidence boundaries. A game repository still owns its package matrix, product configuration, credentials, deployment topology, databases, stores, rollout, and rollback decision.

Use the generated [package interface](../../reference/packages/index.md) for the exact current grammar, target/platform compatibility, pack tokens, payloads, and command-line arguments. Use the [Support Matrix](../../reference/platforms/support-matrix.md) before calling any resulting artifact supported.

## Resource selection

`package.py` requires a valid `Resources.usage.json` from the successful full
bake. It validates version 2, exact build/configuration hashes against the success
markers, canonical case-sensitive paths, duplicate keys/entries and the existence
of every listed file. Missing or invalid selection fails packaging; there is no
implicit full-content fallback. The exact allowlist is intersected with existing
target suffix restrictions at the shared collection hook, including Client,
server-served client resources and Embedded. Platform-specific managed runtime
replacement remains mandatory after resource collection. A pack with no selected
art files is a valid empty `.fores` archive.

When the bake leaves [on-demand resources](../../explanation/content-pipeline/baking.md#on-demand-resources)
out of the installation, the server [sends them](../../explanation/runtime/resource-delivery.md) while the game runs. Client packs keep their names and lose those entries. A
server package then also gets:

- `OnDemand/<Pack>.fores` in its resource directory with the entries themselves;
- `OnDemand/Resources.ondemand`, the index of these entries.

The updater does not offer this directory for download. The client `Metadata` pack
gets `Resources.ondemand-digests`, which holds no names.

Use the full loose bake tree for development and Mapper workflows. Resource-free
tool payloads retain their existing `NoRes` behavior; this manifest does not add a
new full-content package mode. Embedding projects must declare direct and computed
runtime paths through Resource properties or ordinary forced-inclusion tables.
The [baking guide](../../explanation/content-pipeline/baking.md#resource-usage-manifest)
owns roots, runtime closure, output ownership and manifest publication.

## Package decision

For each declared application variant, build the exact target, run
`ForceBakeResources` for its release configuration, then invoke the generated
`MakePackage` target and inspect the isolated artifact. The current
output-producing packs are `Raw`, `Zip`, `SingleZip`, `Tar`, `TarGz`, `Root`,
`Wix`, `Apk`, and `AppImage`; valid packs still depend on target and platform. An
implemented payload or pack is capability, not a support claim. The embedding project owns its package
matrix, release policy, signing credentials, distribution, acceptance, rollout,
and rollback. Engine package capability proves none of those project decisions.
In particular, `Apk` copies the selected signed **or debug** APK; the pack token
does not prove release signing. Describe a tested capability and its evidence,
not an Engine guarantee for every host or project.
Do not say the output packs can be combined with any target/platform: use only
an implemented compatible row from the generated matrix. `Debug+Apk` selects
Gradle `assembleDebug`, whose development artifact is signed with the Gradle
debug key; it is debug-signed, not unsigned and not production release-signed.

The current accepted targets are `Server`, `Client`, `Mapper`, `Baker`,
`AnimationViewer`, `ParticleViewer`, and `GeometryViewer`. Payload packaging is implemented for
`Windows`, `Linux`, `Android`, and `Web`; `macOS` and `iOS` are accepted parser
dimensions whose package implementations are `unsupported`. The implemented
payloads are native PE plus companion files, native ELF plus companion files,
an Android Gradle client project with ABI libraries and assets, and a browser
JavaScript/Wasm client with preloaded resources.

Name the artifact produced by the chosen compatible output pack: `Raw` retains
the staged directory; `Zip` emits a ZIP; `SingleZip` appends to one package-wide
ZIP; `Tar` emits a tar archive; `TarGz` emits a gzip-compressed tar archive;
`Root` merges the staged directory into the package output root; `Wix` emits an
MSI; `Apk` copies the selected signed or debug APK; and `AppImage` emits a
portable Linux image. These are tested
packager capabilities, not universal Engine guarantees or project release
evidence.

## Know what the Engine proves

Keep four claims separate:

1. **Build capability**: an application target can compile for a host/target profile.
2. **Package capability**: `BuildTools/package.py` can assemble that target/platform/payload combination.
3. **Project qualification**: the embedding game repeatedly installs, starts, exercises, and diagnoses the artifact in its release environment.
4. **Published release**: an identified artifact passed project approval, signing, distribution, rollout, and recovery gates.

The current packager implements Windows, Linux, Android, and Web payloads. It rejects macOS and iOS packaging. The required workflow nevertheless build-gates narrower macOS and iOS client inputs. A successful Apple build is therefore not an Engine-produced application bundle, signed archive, notarized package, device pass, or store submission.

The packager can emit a Windows service binary or Linux daemon beside the ordinary server. It does not install the service, create an operating-system account, provision a database, write a systemd or recovery policy, open firewall ports, rotate logs, or prove long-running operation.

## Prepare a release-owned package matrix

Record one row for every artifact the game intends to ship. Do not infer rows from all parser choices.

| Field | Example | Required evidence |
|---|---|---|
| Package ID | `ReleaseWindows` | Stable `DefinePackage` name |
| Engine revision | full commit SHA | Clean, recursively initialized checkout |
| Game revision | full commit SHA or signed tag | Source used for the artifact |
| Package config | `PublicRelease` | Baked client/server config exists |
| Target | `Client`, `Server`, or tool | Application binary was built |
| Platform and architecture | `Windows win64` | Compatible package capability |
| Pack tokens | `Raw+Zip+Wix` | Valid generated-interface combination |
| Build host/toolchain | pinned runner image and versions | Reproducible environment record |
| Acceptance lane | named CI job or reviewed procedure | Install/start/runtime result |
| Distribution | archive, installer, store, container, depot | Project-owned publication route |
| Signing identity | certificate/key alias without secret data | Signature verification result |
| Rollback unit | previous immutable artifact/config/data set | Rehearsed restore route |

Treat the exact game and Engine revisions, package declaration, package config, dependency pins, SDK/tool versions, and build image as one input set. Changing any member creates a different release candidate.

Record the Engine CalVer from `VERSION` with the exact Engine revision in the release evidence and review the [changelog](../../reference/changelog.md). [Engine versioning](versioning.md) keeps these identities separate from the game version and package/updater build hash; it does not overwrite project Android or installer versions.

## Declare packages

Call `DefinePackage(...)` after project sources are registered and before `BuildPackages()`. Keep separate package IDs when their build hosts, credentials, acceptance lanes, or publication destinations differ.

```cmake
DefinePackage(ReleaseWindows
    CONFIG PublicRelease
    BINARY Client Windows win64 Raw+Zip+Wix
    BINARY Server Windows win64 Headless+Service+Raw+Zip)

DefinePackage(ReleaseLinux
    CONFIG PublicRelease
    BINARY Server Linux x64 Headless+Daemon+Raw+TarGz)

DefinePackage(ReleaseWeb
    CONFIG PublicRelease
    BINARY Client Web wasm Raw+Zip+WebServer)

DefinePackage(ReleaseAndroidArm64
    CONFIG PublicRelease
    BINARY Client Android arm64 Raw+Apk)
```

This is a grammar example, not a support claim or a universal production matrix. Remove every row that the game does not build and qualify.

Each `BINARY` clause has this shape:

```text
BINARY <target> <platform> <architecture> <pack+tokens> [POSTFIX <variant>]
```

`CONFIG` selects a baked sub-config. For example, with `CONFIG PackageSmoke`,
check the following pairs in the `Metadata` directory under `Baking.BakeOutput`
before packaging. The `Config` baker writes both server profiles. If the same pack
lists `ClientConfig`, that baker writes both client profiles. Otherwise `Config`
also writes the client pair.

| Role | Full profile for resources | Profile patched into binaries |
|---|---|---|
| Client | `PackageSmoke.fomain-client` | `PackageSmoke.fomain-embedded-client` |
| Server | `PackageSmoke.fomain-server` | `PackageSmoke.fomain-embedded-server` |

The package log names both files under `Config` and `Embedded config`.
If a game setting is missing early in startup, check when it is first read
and whether it belongs in `Baking.BootstrapGameSettings`. If a file is missing
from the delivered game, inspect resource selection and target suffixes.
[Configuration and Data Sources](../../reference/settings/configuration-and-data-sources.md)
explains when each profile becomes available.

Use `POSTFIX` when a separately built binary variant has `FO_BINARY_OUTPUT_POSTFIX`. The declaration value must match the build output. This keeps package input selection, packaged runtime identity, and server-staged updater payload names aligned. Do not use a package name as an implicit variant selector.

Use `INCLUDE <source-glob> <target-path>` only for reviewed, distributable files already present under the build output. The packager rejects escaping paths and updates the package root plus `SingleZip` when present. License notices, attribution, and third-party payload approval remain project responsibilities.

## Build, bake, then package

Run the stages explicitly and stop on the first failure:

1. Start from a clean, recursively initialized game checkout at the release revision and verify the exact Engine SHA.
2. Prepare the host using the pinned Engine workspace command and the embedding project's preset or CI image.
3. Configure the project with release-owned cache values. Do not reuse an unexplained developer cache.
4. Build every application variant named by the package declaration.
5. Force-bake the release resources and configs when the candidate must not depend on incremental state.
6. Invoke `MakePackage-<package-id>` only after its binary and baking inputs exist.
7. Preserve the complete package log and fail on assertions, warnings treated as errors, signing failures, missing symbols, missing configs, or missing resource packs.

After a caught packaging exception, the packager removes the staged target directory and its dedicated
`Zip` output, including an incomplete ZIP or a ZIP completed before a later installer failure. ZIP removal
is best effort: a filesystem error is reported while the original packaging exception is preserved.
`SingleZip`-only rows do not clean their shared aggregate. Check a failed candidate's complete outputs
before publication; storage capacity and retry decisions remain the embedding project's responsibility.

The project chooses concrete target names. A typical multi-config sequence is:

```bash
cmake --preset release-host
cmake --build Build/release-host --config Release --target <application-targets>
cmake --build Build/release-host --config Release --target ForceBakeResources
cmake --build Build/release-host --config Release --target MakePackage-ReleaseWindows
```

Do not run several platform entries from one package ID unless all of their compiled inputs are available in the same `FO_OUTPUT_PATH`. Separate package IDs make cross-build ownership and failures easier to audit.

The packager patches reserved data regions after linking. It embeds resources and the selected baked config, writes the packaged build name, and points PE images at a sibling PDB by name, without the build-machine path. It does not generate or execute code in those reserved regions. Signing, when configured, happens after patching and before archives or installers are emitted.

Each embedded-data or configuration patch locates the first matching marker, checks the payload size and reservation bounds, and writes only that fixed-size region in place. The binary length and surrounding bytes stay unchanged; missing markers, oversized payloads and truncated reservations fail before that field is modified. This is a per-field guard, not an atomic transaction across all package patches. The packaged-name field uses its own fixed-size write and NUL padding. `BuildTools/tests/test_package_internal_config.py` checks the combined three-field result, variant configuration, first-marker selection and invalid fields that leave the input intact.

## Run the Engine packaging fixture

`Examples/PackagingMatrix` is the executable Engine-owned baseline for native package mechanics. It is intentionally separate from the readable starter and multiplayer tutorials because `ConfigBaker` requires every server/client runtime setting to be initialized. Its checked-in `FOnlinePackagingMatrix.fomain` is deterministically generated from `Source/Common/Settings.inc`; `generate_config.py --check` fails when settings and the fixture diverge.

Example generators exclude runtime-owned `SettingNames` keys. Regenerate and `--check` after schema changes.

On Linux x64, start at the Engine root with the [build prerequisites](../build/)
and Ninja installed. The fixture has no preset. Create the link once in a
clean checkout. If `Engine` already exists, first check it points to the
revision you intend to test. The final target is opt-in and runs a real local
server and client.

```bash
cd Examples/PackagingMatrix
ln -s ../.. Engine
python3 generate_config.py --check
cmake -S . -B Build -G "Ninja Multi-Config" -DFO_BUILD_CLIENT=ON -DFO_BUILD_SERVER=ON -DFO_BUILD_BAKER=ON
cmake --build Build --config Release --target RunPackagingChecks
```

Look for `Packaging matrix passed` and a fresh `Build/FOPKG-PackageSmoke/packaging-manifest.json`. The fixture adds the binary and bake dependencies to `MakePackage-PackageSmoke` explicitly. Check your game’s target dependencies before relying on the same build order.

The fixture builds the client, server, both headless variants, the host service
or daemon and the baker. It forces a bake, creates the raw packages and ZIP
or TAR.GZ archives, then checks the file lists.
It runs the packaged headless client against the packaged server through the
updater handshake.

Both processes must see `Common.Packaged` and `PackageSmoke.Automation` enabled,
emit success markers and exit with code zero. The fixture leaves
`Baking.BootstrapGameSettings` empty, so the embedded profiles omit the game
setting `PackageSmoke.Automation`. Seeing it enabled in `Scripts/PackageSmoke.fos`
checks that the full profile was loaded.

Read `packaging-manifest.json` in two parts. The `artifacts` entries give
the sizes and SHA-256 hashes of the archives. The `payloads` lists describe the
staged directories **after** the runtime check. They can include logs,
session files and cache entries. On Linux the [client updater](../../explanation/runtime/client-updater.md)
also built `Resources/Resources.foindex` on this first run. To determine what
players receive, inspect the client archive itself. The verifier compares
archive member names with the staged files **before** starting either process.

Keep the manifest and archives together when you need release evidence. The
manifest also records the Engine revision, binary roles and runtime results.
The Engine workflow does not publish these artifacts.

The package never contains the server's secure-channel secret. Before every bake, the fixture's `ProvisionPackageSmokeChannelKey` target runs `BuildTools/secure_channel_key.py ensure-pair` and keeps a throwaway local pair in the fixture's ignored `Workspace/`. The bake embeds only the public pin from `ClientNetwork.ChannelServerKeys = $FILE{Workspace/PackageSmokeChannel.pub}` in the client config, while the server config keeps the `ServerNetwork.ChannelSecretKey = $TARGET_FILE{Workspace/PackageSmokeChannel.key}` directive, which the packaged server resolves from the directory of its executable, the server package root. For the runtime check, the verifier copies the local secret to that path inside the raw server payload, as an operator would on the server host, and removes it before taking the inventory, so payload inventories and archives never include it. A real deployment generates its own secret on the server host, places it where that directive points, and bakes clients with the matching public pin; see [Security and Secrets](security-and-secrets.md).

This fixture provides opt-in evidence for the Windows x64 or Ubuntu/Linux x64 Engine package path on the host where it is run. It does not qualify another game's package declaration, signing, installer, store, deployment host, database, renderer, or rollback. Copy the evidence pattern into the embedding project's required release lane and keep its concrete acceptance there.

### Public multiplayer package acceptance

Follow [MinimalMultiplayer](../../../../Examples/MinimalMultiplayer/README.md)
for a package with a playable map. `ForceBakeResources` runs the baker with
`-ApplySubConfig NONE`. The configuration bakers emit profiles for the sub-configs.
The `Tutorial` package selects `CONFIG TutorialSmoke` when it reads those files.
If the packaged client enters the automated scenario, check the selected
profile before changing the gameplay code.

The verifier compares archive member names with the staged files, records
SHA-256 hashes for archives and individual files, and runs the **staged**
headless server and client through the map and item interaction. To verify
an extracted archive, unpack it separately and exercise that copy.
`ProvisionTutorialChannelKey` and the verifier handle the local key as in
the packaging fixture.

The checked-in `.fomain` is generated from current `Settings.inc` defaults plus
reviewed tutorial overrides and sections. `CheckTutorialConfig` runs before
baking, so a new or changed saved setting fails on stale source instead of
appearing later as an incomplete packaged config.

The `windows-package` and `linux-package` presets in `Examples/MinimalMultiplayer`
build the fixture-owned `RunTutorialPackageChecks` target on demand. Preserve
the archives, package manifest, and runtime report in a project workflow when
they are required; the current Engine workflow does not run these presets.
The checks use unsigned archives and headless processes with audio disabled.
Test installers, store delivery, public deployment, persistent storage, upgrades
and rollback separately for the game.

The Windows x64 lane passed locally on Engine `fac978a67`: two archive member lists matched
their staged file lists, the 28-file client and 37-file server inventories were
hashed, and the packaged interaction scenario passed. This is local host
evidence only. Linux support and immutable example-release evidence require a
green landed job and a reviewed external repository commit/tag.

## Select artifacts by platform

### Windows client

- `Raw` retains the staged portable directory.
- `Zip` emits a portable archive from that directory.
- `Wix` emits a per-user MSI. On Windows, prepare the Engine-pinned portable WiX v3 toolset with `buildtools.py prepare-workspace wix`; `package.py` finds `FO_WIX_ROOT`, a sibling `wix3` workspace, or finally `candle`/`light` on `PATH`. It passes the selected directory to `createmsi.py --wix-dir`; direct invocations accept the same option, including paths with spaces as one argument. Omitting it uses the tools on `PATH`. `light` runs ICE validation first and retries once with `-sval` only when the Windows Installer service is unavailable; every other linker/ICE failure and a failed fallback remain fatal. POSIX package hosts require `wixl` 0.102 or newer.
- `Lib` selects the library form where the target supports it.
- `POSTFIX` keeps independently built variants, such as a depot-specific client, from colliding.

The generated MSI uses `InstallScope="perUser"`. Its Start Menu and Desktop shortcut components use separate `HKCU` key paths, PATH registration is per-user (`System="no"`), and generated directory components carry uninstall cleanup. These choices make the same installer description buildable with pinned WiX on Windows or `wixl` on Linux without requiring machine-wide registration. An MSI is not proof that the client is signed, trusted by endpoint protection, upgrade-compatible, or accepted by a distribution channel. Verify those properties on the final emitted artifact.

The installation-directory and folder-browser dialogs list a push button
before text or path controls. WiX and `wixl` derive different tab loops from
control order; a loop that omits `Control_First` makes `msiexec` abort before
the first screen with internal error 2834. The generated XML is checked for a
closed tab loop under both linker rules. On `wixl`, path controls remain
editable with the mouse and through the folder browser even though they are
outside its tab loop. Validate an actual installer on each supported host.

The installation-directory dialog must run after `CostFinalize`, when Windows Installer has resolved `INSTALLDIR`. `wixl` can otherwise place a dialog constrained only to run before `ProgressDlg` ahead of costing, depending on dependency iteration order; `msiexec` then aborts with internal error 2343 because the path is empty. The generator anchors it `After="CostFinalize"` for both WiX and `wixl`. The [MSI creator guide](https://github.com/cvet/fonline/blob/master/BuildTools/msicreator/readme.md) and regression tests describe the linker-specific sequencing checks. A successfully linked MSI does not replace a visible install test on the supported host.

### Linux client or server

- `Raw`, `Zip`, `Tar`, and `TarGz` are available output forms.
- `Headless` includes the headless variant in addition to the ordinary target.
- `Daemon` includes the Linux daemon server variant.
- `TotalProfiling` and `OnDemandProfiling` add separately compiled profiling variants where valid.

### Portable Linux runtime

`Portable` prepares one relocatable `.AppDir` per architecture, role and profiling variant. Select an artifact such as `Portable+Raw+TarGz`. `AppImage` implies portable preparation and emits one type-2 image plus a SHA-256 sidecar per variant. Other artifact tokens operate on the staged AppDirs; sibling AppImages remain separate outputs, like MSI/APK artifacts in their own lanes. Per-entry `POSTFIX` also isolates the portable target directory.

Build and bake normally. Packaging runs in the matching Linux build/runtime environment and needs `readelf` and a C compiler with its static C library development archive. Application link flags remain unchanged; neither a musl application build nor disabling client/mapper is required. Only the small independent `AppRun` launcher is linked statically. Its source and compressed relocatable object are included for relinking.

`PortableTools.json` pins versioned deployment, image creation and type-2 runtime release assets by SHA-256 for x64, arm64, arm and x86. `-linux-portable-tools` or `FO_LINUX_PORTABLE_TOOLS` selects their content-addressed cache; otherwise the user cache is used. Replaced upstream assets fail verification instead of selecting a newer version. The deployment tool's shell launcher is replaced by `AppRun`. Resource/updater data is copied after runtime collection, so an inert update for another architecture is not treated as an active library.

The bundle carries a private ELF loader, GLIBC, C++ libraries and transitive dependencies, including versioned `.so` companions. Managed inputs carrying `ManagedRuntime/` also add OpenSSL 3 for Mono's dynamically loaded crypto backend; existing application LibreSSL linkage is unchanged. Add other dlopen modules with repeatable `-linux-extra-library <path-or-soname>`. Validation rejects missing filenames/interpreters, escaping links, mixed architectures, ambiguous providers and missing symbol versions. This proves the declared ELF closure, not every possible plugin or gameplay path.

Compiled SDL backend SONAMEs are collected from exact strings in active application ELF files, including their transitive libraries; other custom plugins must be declared with `-linux-extra-library`. Optional ALSA plugins and library data come from the packaging environment. Device configuration and audio services remain host-owned.

Application ELF bytes are restored after deployment, preserving the ordinary packager's patched host/runtime identities and updater hashes. `AppRun` uses the private loader's `--library-path` and clears inherited loader injection variables without exporting private library paths to external helpers. Executable identity follows the main program-header mapping through `/proc/self/map_files`, including executable renames. Where that interface is restricted, an explicitly invoked loader uses absolute `AT_EXECFN`; ordinary dynamic launches retain `/proc/self/exe`. Lazy native symbolization uses the same main-image identity and retains its filename for the symbol engine lifetime. Unsafe old `DT_RPATH` entries are rejected; origin-relative RPATH must remain inside the bundle. Provider names must be unambiguous even for dlopen-only modules. The launcher transfers foreground terminal ownership and preserves stop/continue behavior. No-resource tools retain the caller's working directory; resource-bearing applications use `usr/share/fonline`.

AppImage defaults to external storage through `Common.UserWritablePath = *`. Writable Portable directories default to `<AppDir>/data`; read-only ones fall back to external storage. Explicit `--Common.UserWritablePath <path>` wins, including values such as `0`. Give servers a stable explicit directory for logs, cache, updates and file databases across package replacements. MongoDB remains external. The launcher stays in the foreground while application descendants, including daemons, live: supervise it as a foreground service. Extract-and-run watches a verified outer AppImage process so terminating that process also stops its descendants; the outer runtime may retain its signal exit status.

A CA bundle is included. `-linux-ca-bundle` or `FO_LINUX_CA_BUNDLE` overrides the packaging environment's system trust bundle. The launcher sets `SSL_CERT_FILE` unless explicitly supplied. For native TLS consumers requiring an application setting, `-linux-ca-setting` or `FO_LINUX_CA_SETTING` names that setting; the launcher supplies its CA path unless explicitly passed. Qualify trusted and untrusted chains separately.

`portable-manifest.json` records final file hashes/modes, source application hashes, identity, ELF dependencies/versions and pinned tools. Image creation checks the complete logical file set, hashes and modes before and after the image tool runs. Internal aliases may be materialized by archive formats; their logical bytes and modes remain authoritative. Retain final outer hashes and run the acceptance matrix: relocation/spaces, read-only operation, FUSE and `APPIMAGE_EXTRACT_AND_RUN=1`, daemon shutdown, managed crypto, TLS, persistence and an ordinary GUI/client update route. Kernel/CPU requirements, device/GPU drivers, machine/network configuration, external services and developer-tool inputs remain outside this native library bundle. A client module needing a newer private runtime requires full package/AppImage replacement; module/resource updates do not upgrade GLIBC.

The packager assigns logical `0755` modes to target executables independently of the packaging host and writes those modes into ZIP and TAR metadata. Raw or Root output also produces the package-root `.lf-package-modes.json` handoff: a versioned map of normalized POSIX-relative payload paths to the only accepted logical modes, `0644` and `0755`. A publisher that copies or repacks raw trees must validate and apply that handoff, then omit it from the public payload; unsafe, escaping, drive-qualified, or backslash paths are rejected. Qualify the actual Linux distribution, runtime libraries, filesystem paths, process account, signals, logs, and service manager used by the game.

### Managed C# payload

When `FO_MANAGED_SCRIPTING` is enabled, the `Managed` baker puts target-specific assemblies and a prepared `ManagedRuntime/` class-library payload into the selected resource pack. Native client packages consume the payload built for that exact application target; Web and Android carry it in their resource assets. A server package preparing client updates stages one target-specific pack under `PlatformBinaries/<target>/` and `-expect-client-runtime Platform:arch[:postfix]` makes a missing requested payload fail packaging. If several native variants share that updater target, the least-qualified matching binary entry, normally default Release, supplies the pack; equivalent independently built CoreLib payloads need not be byte-identical. Inspect the assembly target, `runtime.manifest`, content hash, and packaged startup separately; see [Managed C# Scripting](../scripting/managed-csharp.md).

### Web client

The Web client payload contains JavaScript, patched Wasm, an HTML shell, preloaded `Resources-<index>.data` bundles with their `Resources.js` loader, target-specific Managed assemblies/runtime resources when enabled, and optionally the local `WebServer` helper. The Engine-owned Content Showcase command `python validate.py --web-runtime` can provide opt-in evidence for native-host baking, exact raw/ZIP package inventory, localhost HTTP delivery, a native server connection, required lifecycle markers, a real WebGL 2 context, and compositor pixels for one deterministic fixture under pinned Chromium. It is not a required Engine workflow lane and does not prove an embedding game's public browser deployment.

Follow [Web Build, Packaging, and Browser Debugging](../platforms/web-debugging.md) for local staging. A release lane must additionally verify HTTPS hosting, MIME types, cache policy, cross-origin isolation or other required headers, WebSocket reachability, browser compatibility, storage persistence, audio activation, loading failure UX, and at least one visible representative scene.

### Android client

The Android payload is a generated Gradle project with one `libmain.so` per selected ABI and baked resources under application assets; a Managed build keeps its target assemblies and prepared runtime in those assets. `Apk` runs the Gradle assembly and copies the resulting APK beside the staged project.

Follow [Android Build, Packaging, and Device Debugging](../platforms/android-debugging.md) for the pinned SDK/NDK workspace, ABI mapping, device connection, resource staging, and configuration fields. Android ARM32 and ARM64 are build-gated; Android x86 remains source-capable. A game must own emulator/device gates, GPU/input/audio/network/background behavior, signing identity, versioning, store policy, and rollout.

An APK produced without release keystore settings uses the Gradle development key and is not a production release artifact.

### macOS and iOS

`package.py` currently aborts for both `macOS` and `iOS`. Do not add `DefinePackage` rows for them. The support matrix build-gates client inputs at narrower scopes, but the embedding project must supply and maintain application-bundle assembly, resources, entitlements, provisioning, signing, notarization where applicable, device/simulator checks, store metadata, and delivery. Until that route exists and is repeatable, describe Apple targets as build-gated inputs rather than packaged or release-supported products.

### Client runtime variants

A client package copies its selected host/runtime pairs explicitly. The generic
companion-library pass excludes the regular and headless Engine client runtime
input and alias names on Windows and Linux, because all of those files can
coexist in one build-output directory. Consequently an ordinary package cannot
inherit a stale headless runtime merely because another job built it; requesting
the `Headless` pack token still adds the headless host/runtime under their
packaged names. Inspect Raw and archive inventories for both the required pair
and absence of unrequested sibling names before signing or publishing.

### Server, service, and daemon

A server package includes server resources and client update resource packs. When matching client runtime libraries are available, it also stages platform runtime payloads used by the updater. Review [Client Runtime Split and Updater](../../explanation/runtime/client-updater.md) before publishing a server whose clients self-update.

Client packages and the staged payloads carry no symbols: the packager leaves PDBs out and strips ELF client binaries with `llvm-strip`, `strip` or the tool named by `FO_STRIP`. The server package keeps the unstripped client binaries, their PDBs and the client script symbols in `ClientSymbols/`, which no process loads.

A resource pack keeps only the native script library of its package target, `<Platform>-<Arch>` as the binary entry names it, and packaging fails when a role with baked libraries has none for that target; Web, Android and iOS packages take none, since their client links the library. A bake builds the libraries of its own target, and `buildtools.py native-scripts-build` builds another target from the generated project of the same bake and adds it to the baked output before packaging ([BuildTools](../../../../BuildTools/README.md#native-script-libraries-of-other-targets)). The generic client packs of a server package leave the libraries out: each client receives the library of its own target in the `PlatformBinaries/<target>/` payload of the pack, and `-expect-client-runtime` fails a declared target without that payload. A client library is stripped like the client binaries, and a Windows one names its PDB without the build-machine path and goes through `Packaging.CodeSigningHook` before the pack seals its bytes. `ClientSymbols/NativeScripts/` of the server package keeps the unstripped client libraries and the PDBs the baker filed away. Archive that directory with the package: a player's report resolves only against the symbols of the same build, through [`symbolize_stack.py`](../../reference/helper-cli/commands.md#entry-helper-cli-symbolize-stack-3fc5a73901).

`Service` and `Daemon` are binary variants, not deployment systems. The game must version and test:

- process arguments and environment;
- least-privilege account and filesystem permissions;
- service-manager definition and restart limits;
- network exposure and TLS termination;
- database schema, credentials, migration, backup, and restore;
- logs, metrics, crash reports, health checks, and alerting;
- graceful drain/shutdown and rollback to a compatible binary/config/data set.

Keep those product and infrastructure details in the embedding project. [Release Operations](operations.md) supplies the reusable process, readiness, rollout, shutdown, and rollback runbook without claiming that infrastructure as Engine-owned.

## Reproducibility and provenance

Native host builds provide the optional `FOnlineResourcePackHash` library under
an input root's `Binaries/BuildTools-<host>-<arch>/`. The packager discovers it in
input order; `-resource-pack-hash-library <path>` explicitly selects one. Without
a discovered library, Python hashes remain the fallback. A present but unloadable
library or a failed known-vector/streaming-seed check is an error, not a fallback.
On Windows, loading temporarily enables `SEM_FAILCRITICALERRORS` on the calling
thread, preserving its other flags and restoring the previous mode after either
success or failure. An invalid DLL raises `OSError` without an interactive loader
dialog; the process error mode is unchanged. Failure to set or restore the thread
mode is also an error.
Each packager loads its own backend, including spawned workers. Both backends use
the same streaming FNV-1a 64 and retain header, physical, decoded-payload and logical
content validation, including cache hits. Archive bytes, compression settings and
cache keys do not depend on this accelerator. It is host tooling, not game payload.
`test_resource_pack_hash.py` builds the real library, compares Python/native and
serial/parallel Raw results, and rejects corrupt payloads.
Valid and invalid native loads run in subprocesses with bounded timeouts; Windows
checks also verify thread-flag restoration and preservation of the process mode.

Resource archives are sequential by default. `package.py -resource-pack-jobs N` overrides `FO_RESOURCE_PACK_JOBS` (default `1`); both accept only positive integers. Independent `.fores` work runs in at most `N` spawned processes on every host. Tasks sharing a pack name or physical destination stay ordered on one worker, preserving local reuse and preventing concurrent writes. Groups are balanced by source bytes, largest first. Every worker retains the complete writer, cache protocol and payload validation; optional-cache unavailability persists within its batch, bounding failed probes by the worker count. The parent adopts validated archive identities and waits for workers before runtime-specific pack rewriting or failure cleanup. Embedded resources and final distribution bundles are outside this worker lane. Choose the limit for available CPU and memory; it is not a format change or a measured speedup guarantee.

FOnline writes each non-Embedded resource pack as a deterministic `.fores` base from sorted normalized paths, without serialized timestamps. The [Resource Pack Format](../../../ResourcePackFormat.md) specifies the version-2 header, content and physical hashes, complete catalog, optional writable patch, and validation rules. `Baking.ResourcePackCompressLevel` and `Baking.ResourcePackMinCompressGain` govern per-blob deflate; `Baking.BundleCompressLevel` governs outer distribution bundles and the executable's Embedded ZIP. `package.py` accepts separate `-resource-pack-compress-level` and `-bundle-compress-level` overrides. It verifies every produced resource payload, including decoded length and content hash, before packaging succeeds. Embedded ZIP remains sorted with fixed timestamps and permissions and is CRC-checked from its in-memory bytes before binary patching. Outer ZIP and TAR packages use the target's logical file modes rather than the host filesystem's modes, so a Windows packaging host still emits executable Linux targets. Raw package parts merge their mode records into one package-root `.lf-package-modes.json` handoff instead of losing earlier parts. These are package-construction gates, not proof that the installer, delivery channel, publication step, or installed filesystem preserved the result. The package declaration parser and generated contract are deterministic and checked in CI.

`FO_RESOURCE_ARCHIVE_CACHE_HELPER` may name a project-owned Python helper implementing `restore|store|release --key <sha256> --archive <path>`. The key covers the deterministic entry names and contents plus resource compression level and minimum gain. A hit still passes full `.fores` payload validation; a miss or explicitly unavailable optional cache falls back to local construction, while malformed hits and unexpected helper failures stop packaging. The helper's storage, credentials, claims, retention, and service availability remain project-owned.

That does not make every complete release bit-for-bit reproducible. Linked binaries, debug symbols, top-level archives, MSI/APK toolchains, signing timestamps, included files, and external SDKs may carry host- or time-dependent data. State the narrower guarantee you have actually tested.

For every candidate, emit or retain an artifact manifest containing at least:

- game and Engine full SHAs;
- dirty-tree status;
- submodule revisions;
- host image, compiler/linker, Python, CMake, SDK/NDK/Gradle/WiX versions;
- package ID, config, target, platform, architecture, and pack tokens;
- ordered artifact paths, sizes, and SHA-256 hashes;
- signing subject/key alias, signature verification result, and timestamp status without credentials;
- test job/run identifiers and acceptance result;
- third-party license/provenance inventory;
- updater generation/runtime ABI when the artifact participates in native updates.

Generate hashes from the files that will actually be published, after signing and final packaging. `BuildTools/artifact_checksums.py` writes them as `<name>.sha256` sidecars and an optional `sha256sum`-format manifest once the last package writer has stopped, and `--verify` rechecks them; `package.py` does not write them ([Release Tooling for a Game Project](../project/release-tooling.md#write-package-checksums)). Store immutable manifests beside immutable artifacts. Comparing two hashes is meaningful only when their declared input and signing policies match.

## Signing and secret boundaries

Windows signing is optional and off by default. `Packaging.CodeSigningHook` points to a project-owned executable through a directly usable non-secret path in project config; the packager does not resolve target directives for it. The packager invokes the hook once per staged `.exe` and `.dll` after binary patching and before archive/MSI creation, including each Windows client native script library before its resource pack is written. A nonzero hook exit fails packaging. The hook owns the signing provider, certificate, timestamp service, retry policy, credential environment, and verification.

Android release fields come from `Android.Keystore`, `Android.KeystorePassword`, `Android.KeyAlias`, and `Android.KeyPassword` in the baked effective target config. Password strings are passed to Gradle through dedicated environment variables rather than written into the generated project, but they have already traversed baked config and target directives are not resolved. The current Engine therefore has no host-only Android signing-secret handoff; keep production credentials out of Engine config and use a protected project-owned signing stage.

Never commit a private key, token, password, keystore password, signing session, production endpoint secret, or decrypted credential to a `.fomain`, package include, log, test fixture, documentation page, artifact manifest, or CI artifact. Use the project's secret manager, limit credentials to the packaging job, redact command output, and verify that fork/untrusted jobs cannot request them. Record identities and verification results, not secret values.

[Security and Secrets](security-and-secrets.md) owns substitution timing, the narrow `Common.SecretSettingTokens` masking boundary, the current package-secret limitations, CI isolation, rotation/revocation, incident routing, and secret-free artifact verification.

Signing proves artifact integrity and publisher identity. It does not prove gameplay correctness, malware absence, store acceptance, updater compatibility, or safe rollback.

## Acceptance matrix

Run the narrow Engine checks first, then the game-owned release checks. A green build alone is insufficient.

| Layer | Minimum release evidence |
|---|---|
| Contract | Package model/check tests and no undeclared grammar drift |
| Clean inputs | Exact clean game/Engine revisions and initialized submodules |
| Build | Clean release configure and all declared binary variants |
| Bake | Fresh resources, scripts, metadata, and selected client/server config |
| Package | Expected payload tree and every requested artifact emitted |
| Contents | Allowlist/denylist, symbols policy, licenses, no secrets, no stale files |
| Integrity | Final SHA-256 manifest and signature verification where required |
| Install/start | Real archive/installer/APK/site/service route on representative target |
| Runtime | Login/connect, representative map/content/UI, save/persistence, clean shutdown |
| Platform | Renderer, input, audio, networking, lifecycle, permissions, update behavior |
| Server operations | Service/daemon lifecycle, database migration, backup/restore, observability |
| Compatibility | Network, save/schema, updater generation/runtime ABI, old-client policy |
| Recovery | Previous artifact/config/data restoration under a rehearsed time objective |

Promote a package row to project-qualified only when the named lane is versioned, repeatable, and required for release. Record a failure as a failed candidate; do not overwrite an earlier immutable artifact under the same version.

## Release checklist

1. Freeze the game revision, exact Engine revision, dependency graph, package declarations, and release config.
2. Confirm the target rows are package-capable and their support labels are current.
3. Start from a clean workspace and record toolchain/SDK versions.
4. Build every declared application variant with zero warnings.
5. Force-bake and validate the exact release configs and content.
6. Package each host-owned package ID separately and retain complete logs.
7. Audit payload contents, license/provenance records, writable-path behavior, symbols, and secret absence.
8. Sign where required, verify signatures, then hash final artifacts and write the manifest.
9. Install or deploy the emitted artifact through the real distribution path and run the declared acceptance lane.
10. Validate updater, network, save/database, and rollback compatibility against the versions the game still supports.
11. Rehearse or verify [backup/restore](backup-and-recovery.md) and previous-release rollback before broad rollout.
12. Publish immutable artifacts and manifests, monitor the staged rollout, and retain the previous compatible release until acceptance completes.

## Failure routing

| Symptom | Inspect first |
|---|---|
| `Config file not found` | `Config` baker, package `CONFIG`, `Baking/Metadata`, and fresh bake output |
| Missing binary input | built target/variant, platform architecture key, `POSTFIX`, and shared `FO_OUTPUT_PATH` |
| Unknown or invalid pack token | generated package matrix rather than remembered combinations |
| Package succeeds but requested artifact is absent | output-producing pack token and final package output path |
| Signing was skipped | project config resolution and `Packaging.CodeSigningHook` or Android keystore fields |
| Signing fails | isolated signing hook/Gradle job, credentials, timestamp service, and final-byte order |
| Web files load but the game does not connect | HTTP/browser diagnostics, WebSocket endpoint, and embedded release config |
| APK installs but resources are missing | generated assets, runtime staging, app update/version behavior, and storage logs |
| Service or daemon exits immediately | package payload first, then project-owned account/config/database/network/log policy |
| Update loops or loads the wrong runtime | package `POSTFIX`, staged runtime name, updater generation/ABI, and server payload inventory |
| Same sources produce different hashes | compare the full input/tool/signing manifest before calling the packager nondeterministic |

## Source paths inspected

- `BuildTools/PackageInterface.json`
- `BuildTools/package.py`
- `BuildTools/linux_portable.py`
- `BuildTools/linux_elf.py`
- `BuildTools/linux_apprun.c`
- `BuildTools/PortableTools.json`
- `BuildTools/cmake/helpers/Build.cmake`
- `BuildTools/cmake/stages/Packages.cmake`
- `BuildTools/tests/test_docs_package.py`
- `BuildTools/tests/validate_package_interface.cmake`
- `BuildTools/tests/test_package_include.py`
- `BuildTools/tests/test_package_security.py`
- `BuildTools/tests/test_package_resource_pack.py`
- `BuildTools/tests/test_package_zip_helpers.py`
- `BuildTools/tests/test_packaging_matrix.py`
- `BuildTools/tests/test_minimal_multiplayer_package.py`
- `BuildTools/msicreator/createmsi.py`
- `BuildTools/check_windows7_imports.py`
- `BuildTools/SupportMatrix.json`
- `.github/workflows/validate.yml`
- `Examples/PackagingMatrix/`
- `Examples/MinimalProject/`
- `Examples/MinimalMultiplayer/`

## Configuration profiles

`Common.ResourcesPath` owns application placement (default `Resources`). A Server
package separates its own packs at this root from client distribution in `Client`.
The config bakers omit typed zeros after author completeness checks. Metadata
Setting stores name/type only. Native roles and baked resources must come from
one matching build and bake before these profiles are distributed.

Each role and sub-config has two profiles. `.fomain-server/client` contains the full resource configuration; `.fomain-embedded-server/client` contains only Engine settings and the explicitly listed `Baking.BootstrapGameSettings`. Both carry resource-pack declarations and omit typed zeros. The packager embeds the smaller profile into executables and runtime libraries, while keeping the full selected profile in Metadata. Package-time settings are resolved from the full profile. Missing embedded profiles fail packaging; they do not fall back to embedding gameplay settings. Startup still applies exactly one selected main profile.

The packager moves the main-section `Common.ResourcesPath` line to the first line of each embedded profile so bootstrap finds it immediately. Its value and all other line ordering are preserved; full resource profiles and baked source files are unchanged.

## See also

- [Generated Package Interface](../../reference/packages/index.md)
- [Build Workflow](../build/)
- [Project-Local Dependencies](../../../ProjectDependencies.md)
- [Support Matrix](../../reference/platforms/support-matrix.md)
- [Project Configuration](../build/project-configuration.md)
- [Generated Content Workflow](../build/generated-content.md)
- [Web Build, Packaging, and Browser Debugging](../platforms/web-debugging.md)
- [Android Build, Packaging, and Device Debugging](../platforms/android-debugging.md)
- [Client Runtime Split and Updater](../../explanation/runtime/client-updater.md)
- [Release Operations](operations.md)
- [Engine Upgrade Guide](../migration/engine-upgrade.md)
