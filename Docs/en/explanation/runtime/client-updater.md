---
layout: default
title: Client Runtime Split and Updater
locale: en
document_id: client-updater
permalink: /Docs/en/explanation/runtime/client-updater.html
---

# Client Runtime Split and Updater

> Engine-owned documentation for the reusable client host/runtime ABI, update protocol, packaging contract, and recovery behavior. Binary names shown below are illustrative; config overrides, package profiles, and distribution channels belong in the embedding project.

The native client ships as two artifacts:

- `<client-host>.exe` - thin host application built from [ClientApp.cpp](../../../../Source/Applications/ClientApp.cpp). It stays compatible across runtime versions.
- sibling runtime library (`<client-host>.dll` in a Windows build tree, `.so` / `.dylib` on Linux / macOS) - loadable runtime built by the generated `<ProjectDevName>_ClientLib` CMake target from [ClientLib.cpp](../../../../Source/Applications/ClientLib.cpp). It contains the gameplay client engine.

The host loads the runtime through a stable C ABI ([ClientRuntimeApi.h](../../../../Source/Client/ClientRuntimeApi.h)) and falls back to the embedded client linked into `<client-host>.exe` if loading fails.

On native host/runtime platforms the generated `<ProjectDevName>_Client` target depends on
`<ProjectDevName>_ClientLib`, and the runtime target's post-build step copies its output to
the host-derived sibling name. Building the generated host target therefore refreshes both
artifacts; the generated runtime target remains independently buildable when only the runtime
module is needed. The headless host/runtime targets use the same dependency.

**Platform support.** The host + runtime split is built only on Windows, Linux and macOS - that is the set of platforms where `CanSelfUpdateNativeModules()` returns `true` and where the `static_assert` at the top of `ClientLib.cpp` accepts the build. Web, iOS and Android ship a single self-contained generated client binary instead: the engine code is statically linked into the executable and the runtime-loading branch in `RunEmbeddedOrLoadedClient()` is never taken. The CMake gate that enforces this lives in [Applications.cmake](../../../../BuildTools/cmake/stages/Applications.cmake) (`if(FO_WINDOWS OR FO_LINUX OR FO_MAC)`), and Android additionally takes the `FO_BUILD_LIBRARY` branch required by the SDL Android Java loader.

The updater protocol is the same machinery used to deliver gameplay resources, but versioned independently from gameplay compatibility so a host released today can ingest tomorrow's runtime module without a host-side rebuild.

## Contract status

This page is a source-backed explanation of the current reusable host/runtime and
updater behavior. The C ABI version, the updater protocol generation, and the
content-update manifest, signed-descriptor, and datagram versions are explicit
compatibility contracts. Settings, generated package metadata, and documented
command-line switches keep the stability assigned by their owning references.
Native classes, helper functions, cache-key layout, and staging implementation are
engine internals unless the [Public Contract Index](../../reference/public-contract/index.md) labels them
otherwise. A project must pin an exact Engine revision and revalidate its packaged
payloads whenever any of those internals change.


## Server-side updater backend

The client updater is served by the authoritative server runtime. A packaged `ServerEngine` wires an `UpdaterBackend` from `Source/Server/UpdaterBackend.*` during server startup when client packs/resources are prepared. The backend scans client resources and native runtime artifacts, builds target-specific update descriptors (signed when configured), answers file-portion requests with `NetMessage::UpdateFileData`, serves chunks to the optional self-hosted UDP mirror (`UpdaterFastServer`), and keeps the external sources that server scripts publish for catalog artifacts.

Runtime ownership is split deliberately:

- [Server Runtime](server.md) documents where `UpdaterBackend` is hosted and how it fits into server startup/connection processing.
- This page documents the client host/runtime ABI, staging/promotion/restart flow, compatibility checks, and updater protocol behavior visible to the client.

Keep long protocol and host-runtime details here; keep server lifecycle and manager ownership in [Server Runtime](server.md).

## Source paths inspected

- `Source/Applications/ClientApp.cpp`
- `Source/Applications/ClientLib.cpp`
- `Source/Client/ClientMainLoop.h`
- `Source/Client/ClientMainLoop.cpp`
- `Source/Client/ClientRuntimeApi.h`
- `Source/Client/ClientRuntimeApi.cpp`
- `Source/Client/ClientSessionMarker.h`
- `Source/Client/Updater.h`
- `Source/Client/Updater.cpp`
- `Source/Client/UpdaterFastClient.h`
- `Source/Client/UpdaterFastClient.cpp`
- `Source/Client/ContentUpdateTransport.h`
- `Source/Client/ContentUpdateTransport.cpp`
- `Source/Client/Client.cpp`
- `Source/Frontend/ApplicationInit.cpp`
- `Source/Server/UpdaterBackend.h`
- `Source/Server/UpdaterBackend.cpp`
- `Source/Server/UpdaterFastServer.h`
- `Source/Server/UpdaterFastServer.cpp`
- `Source/Server/Server.cpp`
- `Source/Server/Player.h`
- `Source/Server/Player.cpp`
- `Source/Server/ServerConnection.h`
- `Source/Server/ServerConnection.cpp`
- `Source/Common/Common.h`
- `Source/Common/ContentUpdater.cpp`
- `Source/Common/ContentUpdater.h`
- `Source/Common/FileSystem.cpp`
- `Source/Common/Settings.inc`
- `Source/Common/UpdateDescriptor.cpp`
- `Source/Essentials/BaseLogging.cpp`
- `Source/Scripting/ServerGlobalScriptMethods.cpp`
- `Source/Essentials/DiskFileSystem.h`
- `Source/Essentials/DiskFileSystem.cpp`
- `Source/Essentials/Platform.h`
- `Source/Essentials/Platform.cpp`
- `BuildTools/cmake/stages/Applications.cmake`
- `BuildTools/cmake/helpers/Build.cmake`
- `BuildTools/codegen.py`
- `BuildTools/package.py`
- `BuildTools/msicreator/createmsi.py`
- `BuildTools/tests/test_package_resource_pack.py`
- `BuildTools/tests/test_package_zip_helpers.py`
- `Source/Tests/Test_ClientRuntimeApi.cpp`
- `Source/Tests/Test_ClientUpdater.cpp`
- `Source/Tests/Test_ContentUpdateTransport.cpp`
- `Source/Tests/Test_ContentUpdater.cpp`
- `Source/Tests/Test_DiskFileSystem.cpp`
- `Source/Tests/Test_Platform.cpp`
- `Source/Tests/Test_Settings.cpp`
- `Source/Tests/Test_UpdaterBackend.cpp`
- `ThirdParty/rpmalloc/rpmalloc/rpmalloc.c`

## Managed runtime resource ownership

Mono and the native interop shim are part of each managed application, while the
target-specific Managed class libraries are resource data under
`ManagedRuntime/`. Before Mono starts, the backend restores that payload to the
writable content-addressed cache and prefers it over a sibling fallback used by
unpackaged tools. Consequently an unpackaged client must use a resource bake for
its own target and pointer width: pairing an x86 client with an x64 bake can make
CoreLib interpret reflection data with the wrong stride. Packaging rebuilds each
client pack with the matching target runtime, so packaged artifacts already
enforce this pairing; native Mono/shim changes still follow native compatibility
and restart rules, while class-library changes travel with resources.

## Two-layer client startup

The host tries to load the bundled runtime DLL first on self-update platforms; the **embedded** engine
(statically linked into the host) is the fallback when no sibling DLL is present or it fails to load.
This is uniform across the regular and headless clients — a standalone headless client with no sibling
DLL simply lands on the embedded fallback. Setting `Client.ForceEmbeddedRuntime` (read from the command
line at host startup) forces the embedded path and skips the implicit bundled-DLL load; an explicit
`--ClientLibPath` still loads a DLL. Whichever module ends up running the game (loaded DLL or embedded
host) drives a uniform two-stage updater UI:

Before opening the new run's log, the host renames the existing `<client>.log` to `<client>.prev.log` under the writable root. A crash or hang in the previous run therefore remains available to diagnostics; if another process holds the old file open and the rename fails, the host records a warning and continues with the new log. The retained file is one previous run, not a log archive.

```text
<client-host> (host)
    │
    │  1. Resolve runtime path (`GetClientRuntimeLivePath()` from current exe name; a client with a
    │     writable root may select a persisted runtime bootstrap; --ClientLibPath overrides both)
    │  2. ApplyStagedBinaryUpdate(<runtime>) — promote pending `<runtime>-staging` over `<runtime>`
    │     (also recovers a crashed-mid-update install on first boot)
    │  3. platform::load_pinned_module(<runtime>) → FO_QueryClientRuntimeExports(...)
    │  4. Validate ClientRuntimeExports.Metadata (ABI; compatibility only when explicitly requested)
    │
    ▼
<live runtime module>                 ─── the running module (loaded DLL by default; host module on fallback / ForceEmbeddedRuntime)
    │
    │  RunClientRuntime: InitApp → resource Updater (UI) → ClientEngine → MainLoop
    │  If resource updater reports compat outdated and platform supports self-update:
    │     stage 2: binary Updater (UI) writes or verifies the module at `<runtime>-staging` / `<runtime>`
    │     return ClientRuntimeResult { ReloadRequested, RequestedRuntimePath = <runtime> }
    │
    └─► returns ClientRuntimeResult (Shutdown / ReloadRequested / FatalError)

No sibling DLL / it fails to load, or ForceEmbeddedRuntime is set:    ─── embedded fallback
    RunEmbeddedClient runs the same frame (ClientFrame) in the host module. After it
    signals ReloadRequested, the host tears down its own Application instance and goes
    to the restart step below.

Restart step (taken on either Case after ReloadRequested) — PromoteStagedReloadForRestart:
    The runtime has already published the update and started a new process, or asked the user to restart.
    The host repeats the publication: it runs ApplyStagedBinaryUpdate(RequestedRuntimePath), renaming `<runtime>-staging` over `<runtime>`
    when a staged file exists (rollback through `<runtime>.fobackup`). With a writable root it then persists
    that absolute runtime path in the bootstrap selector and EXITS. The update is applied on the
    next launch, which resolves the selector before settings and loads the promoted runtime as its
    single InitApp. The update is not applied in-process. See "Self-update applies in a new process"
    below for why.
```

`ApplyStagedBinaryUpdate` is idempotent: if no `<live>-staging` file exists it returns
`true` and does nothing. That makes startup-time recovery (host crash mid-update) and the
exit-time promotion use the same code.

The embedded client (host module hosts the game and the updater itself) runs when:
- the bundled runtime DLL could not be loaded (cold install / missing or invalid DLL); if
  `--ClientLibCompatibilityVersion` was explicitly passed, embedded fallback is allowed only when that
  requested compatibility version equals the host's built-in `FO_COMPATIBILITY_VERSION`, **or**
- `Client.ForceEmbeddedRuntime` is set and no explicit `--ClientLibPath` was given - the host skips the
  implicit bundled-DLL load and goes straight to embedded.

Once the DLL has run, there is no fallback. An invalid result from it counts as `FatalError`, and the host
exits: the engine copies that the DLL started stay live in the process, and a second set beside them is unsafe.

`RunEmbeddedOrLoadedClient` gates the bundled-DLL-first path on `requested_runtime.ExplicitPath ||
(!ForceEmbedded && CanSelfUpdateNativeModules(GetCurrentUpdatePlatform()))`, identically for the regular
and headless clients. The implicit bundled path beside the executable is resolved
under that same capability guard: Android and iOS have no usable executable path
for a loadable sibling module. `Client.ForceEmbeddedRuntime` is honored from the command line
(`--Client.ForceEmbeddedRuntime`) because the host picks the runtime before settings are otherwise resolved;
a SubConfig/config-only value does not reach this pre-init decision, so launch profiles that must force
embedded on a standalone client pass it on the command line.

Because the regular client loads the `<live>` DLL into its own process, it cannot safely reload that
same path after staging a new module. The file is promoted and the process exits, so the next one performs
the only post-update load.

The implicit bundled-DLL load intentionally does **not** require the DLL's gameplay compatibility string
to match the host executable's built-in string. The executable is frozen in deployed installs, while the
runtime DLL is the self-updated module; tying the bundled DLL to the old host compatibility would reject
the freshly downloaded runtime and incorrectly start the embedded updater.
`--ClientLibCompatibilityVersion <version>` is the opt-in strict mode for tests and explicit host/runtime probes: when it is passed and
differs from the host's compatibility, embedded fallback is refused rather than silently downgrading to
host code.

Startup/runtime handoff diagnostics go to the normal `<host>.log` through the regular `logging::write` path.
The host brings up engine global data (`global_data::create()` in `main`) and opens that log fresh up front
(`logging::to_file(log_path, false)`) — the host runs first, so it truncates. It then keeps its handle
open across the loaded-DLL call instead of closing before the handoff: `logging::to_file` opens the file without
an exclusive lock (the platform default —
MSVC `std::ofstream` is deny-none, POSIX has no mandatory open lock), and every log write seeks to end of
file first (`write_sync`). The host EXE and the runtime DLL are two engine
modules in one process, each carrying its own copy of the engine global data, so they cannot share one
`std::ofstream`, but with shared access both can hold the same file open and the seek-to-end keeps each
module's writes after whatever the other appended — so the host's post-handoff lines land *after* the
DLL's whole session rather than overwriting it. Client runtimes pass `AppInitFlags::AppendLogFile` into
`InitApp` (which resolves the same `GetExeLogFileName()`), so each DLL/embedded `InitApp` appends to the
shared file instead of truncating the host's lines. The DLL's
`FO_QueryClientRuntimeExports` and the first pre-`InitApp` line of its `RunClientRuntime` run before the
DLL has its own global data, so those few lines go to stdout only; the host already records the full
load/accept/enter handoff to the file, and once the DLL's `InitApp` runs, its `logging::write` appends to the
shared file too.

After a successful Case 1 binary update + restart request, the embedded host's `Application` instance
is destroyed (`ResetApp()` in `RunEmbeddedClient`) before the host promotes the staged runtime and exits.
The game window is gone by then; the next process loads the promoted DLL and creates its own.

When the client runtime is running from a loaded DLL, `RunClientRuntime` also resets `App`
before returning to the host, so SDL windows, renderers, and other frontend resources are
released by the module that created them. Both embedded and DLL-backed runtime exits call
`ApplicationShutdownHook()` before handing control back to the host; embedding projects use
that hook to stop process-global integrations such as in-process crash handlers. The DLL then
tears down its own global data, so none of its threads still runs when the host exits. The host never
unloads the DLL, not even one it rejects: `platform::load_pinned_module` keeps it mapped, because its static
initialization has already registered process-wide callbacks into it.

The DLL-backed run writes its shutdown stage to a session marker in the writable root. The next launch reads
it and reports a previous client that did not finish its exit or is still running. See
[Log files](../../reference/runtime/log-files.md) for the marker and the log names.

### Self-update applies in a new process

A native self-update is **not** applied in the running process. Once the updater has staged the native
binaries, `SyncClientResources` in [Client/ClientMainLoop.cpp](../../../../Source/Client/ClientMainLoop.cpp)
publishes them (`PublishStagedClientRuntime`: `ApplyStagedBinaryUpdate` plus the bootstrap selector of a client
with a writable root), starts the same executable again with the same command line (`RelaunchClient` in
[Client/ClientRelaunch.cpp](../../../../Source/Client/ClientRelaunch.cpp)) and quits. The runtime then returns
`ReloadRequested`, and the host (`PromoteStagedReloadForRestart` in
[Applications/ClientApp.cpp](../../../../Source/Applications/ClientApp.cpp)) repeats the idempotent publication
and **exits**. The new process loads the promoted module as its single, clean `InitApp`. A changed engine
configuration (`SettingsRestartRequired`) restarts the same way without a publication.

- **The runtime does it, not the host.** Installed hosts are frozen, so a restart that lived in the host would never
  reach them. The first update downloaded by a runtime that has this code restarts by itself.
- **Handover.** The new process gets the `FO_CLIENT_RELAUNCH` environment variable with the id and start time of
  the old one, and `WaitForRelaunchingClient` waits up to 15 seconds for it to exit before opening the shared
  files. The host waits before it opens the log. The runtime waits again before `InitApp`, for frozen hosts that do
  not. Such a host opens its log while the old process still holds it, so the previous log may not be kept.
- **Limit.** The variable also counts restarts in a row, and a client that reached the game resets the count.
  After three the client stops, because the update evidently does not take.
- **Prompt.** When the limit is reached, the publication fails or the platform cannot start the process,
  `Updater::ShowRestartPrompt` keeps the update screen with a request to restart until the user closes the client.
  A system message box shows the text instead when the embedded font lacks its letters.

A headless client has no user waiting for it, so it neither restarts nor holds a prompt: it finishes, and the host
promotes and exits. This is a **runtime** check of `App->IsHeadless()`, since `FO_HEADLESS_APP` is an app-target
define that is not set when compiling `ClientLib` where the updater lives.

An in-process reload is avoided because it is unsafe for two independent reasons:

1. **Stale module.** The loaded runtime stays mapped until the process ends. Loading the **same** `<live>`
   path again after the swap returns the **still-resident previous module** instead of the new file, so the
   runtime would never actually update.
2. **Second `InitApp`.** `InitApp`
   ([Frontend/ApplicationInit.cpp](../../../../Source/Frontend/ApplicationInit.cpp)) is guarded by a
   module-static `std::once_flag` + `FO_STRONG_ASSERT(first_call)` and brings up SDL (video device,
   window, audio device + thread). Even if a fresh *module* is mapped (e.g. via a renamed copy),
   running `InitApp` a **second time in the same process** crashes during SDL re-initialization —
   `CreateInternalWindow` fails (`EXCEPTION_ACCESS_VIOLATION`, "window creation failed") and the prior
   App's audio thread faults touching torn-down state.

A fresh launch sidesteps both: the new process loads the promoted runtime as its first and only
`InitApp` in a clean address space, and its compatibility now matches the server, so it syncs resources
and enters the game without staging another update.

> **Installed (writable-root) clients.** After promotion, the host records the writable live DLL in a
> small selector, `<writable root>/<runtime><ext>.path`. On the next launch a host that resolves the same
> writable root reads and validates that selector before `InitApp`, then loads the writable DLL directly. The frozen install-dir DLL remains the fallback when the selector is absent, malformed,
> names a different runtime, or points to neither a live nor staged file. Portable clients never consult
> this selector.

> **Deployed hosts are frozen.** The host `.exe` is never delivered by the updater (only the runtime
> DLL is), so no server or DLL update can repair a defect in it: such a client needs a manual reinstall of the
> full package. Two version checks form the hard safety boundary. The server rejects a client of another
> updater generation before any native module transfer, and a host cannot load a runtime of another
> host/runtime ABI.

## Host CLI surface

```text
<client-host>                                                           # bundled runtime, default compatibility
<client-host> --ClientLibPath <path>                                    # explicit runtime, default compatibility
<client-host> --ClientLibPath <path> --ClientLibCompatibilityVersion <ver>  # explicit runtime, no embedded fallback if ver != built-in
```

The bundled runtime library name is **derived from the host executable name** at startup via `GetCurrentClientRuntimeLibraryName()` (returns the exe basename without extension; falls back to `FO_DEV_NAME` when `platform::get_exe_path()` cannot resolve). The resolved live path is `GetClientRuntimeLivePath() = <exe_dir>/<library_name><ext>`, with the extension from `GetClientRuntimeLibraryExtension()`. Renamed/multi-instance hosts therefore each load their own sibling module (`MyAlt.exe` ↔ `MyAlt.dll`) instead of sharing one — no settings or packaging-time config patching needed. In the build tree, the generated `<ProjectDevName>_ClientLib` target writes its canonical artifact and also copies a host-derived alias (`<client-host>.dll` / `.so` / `.dylib`) so an unpackaged client host can exercise the same loading path as a packaged client.

## Runtime ABI

[Client/ClientRuntimeApi.h](../../../../Source/Client/ClientRuntimeApi.h) is the only contract between host and runtime. Both sides agree on:

- `FO_CLIENT_RUNTIME_HOST_ABI_VERSION = 3` — bumped when the structs change shape or the required host
  lifecycle behavior changes. ABI 3 requires the promote-and-exit policy and rejects ABI-2 hosts that
  may attempt an in-process runtime reload.
- `ClientRuntimeMetadata` — runtime name, build hash, gameplay compatibility version.
- `ClientRuntimeExports` — entry table returned by `FO_QueryClientRuntimeExports(host_abi_version, *exports)`.
- `ClientRuntimeResult` — how the runtime communicates back to the host (`Shutdown`, `ReloadRequested`, `FatalError`).

A runtime that has staged a self-update sets `ResultKind = ReloadRequested` and fills
`RequestedRuntimePath`. Despite the ABI name, the host does not load that module again in the running
process: it promotes the staged file, exits, and lets the next user launch load the updated runtime as
its only `InitApp`.

The runtime stages a new module as `<live>-staging` next to the live module, where `<live>` is the updater's binary output path `Updater::GetRuntimeLivePath()` = `<Updater::_binaryDir>/<runtime_name><ext>` (the full live path including the platform runtime extension, e.g. `<exe_dir>/<runtime-name>.dll` for a portable client, or `<UserWritablePath>/<runtime-name>.dll` for an installed one). After each binary payload is fully downloaded and hash-validated, the updater also makes a best-effort attempt to promote that staged file to the live path immediately; if the live file is locked, the `-staging` file is left in place for the host's startup/exit-time promotion pass. The host promotes via `MakeClientRuntimeStagingPath(runtime_live_path)` → `runtime_live_path` rename: at startup this is the path selected from the exe-dir default, installed-client bootstrap, or explicit CLI; after `ReloadRequested` it is the runtime-supplied `RequestedRuntimePath`. `RequestedRuntimePath` is the post-swap path (`<live>`), not the staging path. The host promotes it and exits; the module is loaded only in the next process.

**Staged-runtime authorization.** When `Network.UpdateManifestSignatureRequired` is set and the staged file is the runtime itself, the updater writes the exact verified [signed descriptor](#signed-descriptor-envelope) beside it as `<live>-staging.auth` (`MakeClientRuntimeAuthorizationPath`) before attempting promotion. If that write fails, the staged file is removed and the update fails; a successful immediate replacement removes the sidecar. A promotion deferred to the host is guarded by the host's compile-time trust root. A host built with `FO_UPDATE_MANIFEST_SIGNATURE_REQUIRED=1` reads the sidecar and trusts the comma-separated `key-id:public-key-hex` entries of `FO_UPDATE_MANIFEST_TRUSTED_PUBLIC_KEYS` (at least one, no repeated id) with the floor `FO_UPDATE_MANIFEST_MIN_RELEASE_SEQUENCE`. It adds `FO_UPDATE_MANIFEST_DEVELOPMENT_PUBLIC_KEYS` only when it is not packaged or was built with `FO_UPDATE_MANIFEST_ALLOW_PACKAGED_DEVELOPMENT_KEYS=1`; that gate exists for a public test key in credential-free packaged tests and must stay off in release builds. `VerifyContentUpdateStagedBinaryAuthorization` then requires the envelope to name the host's exact binary target and to list a `ClientBinaries` entry whose name is the local or packaged runtime file name and whose size and SHA-256 equal the staged file.

A rejected authorization logs `Client runtime: staged DLL authorization rejected for <path>`. The host deletes the staged DLL, its `.auth` sidecar, and staged `.pdb` companions, then continues with the trusted live runtime; only a failed deletion counts as a failed promotion. The host removes `.auth` after a successful promotion or when nothing is staged. It checks the compiled minimum, not the persisted rollback state, because it runs before replaceable settings and runtime code. Engine CMake leaves these macros undefined (the check is off and the key lists are empty). Keep the host macro and the runtime setting aligned: a host that requires authorization discards every staged runtime written without a sidecar, so the next launch downloads it again. The runtime makes the same check with its own compiled macros when it publishes an update before the automatic restart. A frozen host cannot learn new keys, so compile it with every key its settings will trust.

**Linux module isolation.** The runtime `.so` must stay loadable with `dlopen` from an engine host executable that exports its own engine symbols (`-rdynamic`). Two build rules keep that true. First, engine runtime modules link with `-Wl,-Bsymbolic` (`AddSharedApplication` in [cmake/helpers/Build.cmake](../../../../BuildTools/cmake/helpers/Build.cmake)), so the module binds global references — the global-data registry, allocator, logging — to its own definitions instead of interposing on the host executable's exported copies; each module keeps private engine state, mirroring the Windows DLL model (without this, the module's `global_data::create()` resolves to the host's already-fired copy and the module crashes on its first global-data access). Second, vendored rpmalloc does not force initial-exec TLS on Linux (`(FOnline Patch)` in `ThirdParty/rpmalloc/rpmalloc/rpmalloc.c`): an IE-model TLS relocation makes glibc place the module's entire TLS segment into the limited static TLS surplus at `dlopen`, which fails with `cannot allocate memory in static TLS block`. The same macro links modules with `-Wl,-z,defs` in every configuration without a sanitizer, so a symbol that the module lacks fails the link instead of binding to the copy of the host. The host/runtime C ABI keeps allocation ownership module-local (all strings are copied at the boundary), so per-module allocator state is safe.

**Native updates carry no symbols.** The client-side filter runs only in binaries mode, when the runtime is actually being updated, and accepts a `UpdateFileTarget::ClientBinaries` file whose basename is `<runtime_name>` or starts with `<runtime_name>.`. A server payload holds the stripped runtime library alone, so the update stages nothing beside it, and a client whose runtime is current receives no native file. The unstripped binaries and PDBs of every distributed client build stay in the server package's `ClientSymbols/` directory (see [packaging](#packaging) below); a stripped client reports module offsets, which [`symbolize_stack.py`](../../reference/helper-cli/commands.md#entry-helper-cli-symbolize-stack-3fc5a73901) resolves against that directory.

## Updater protocol

Versioned by `FO_UPDATER_VERSION = 6` ([Common/Common.h](../../../../Source/Common/Common.h)). Bump it when
the wire format changes or an older updater/host lifecycle is unsafe to continue. This generation
requires the secure channel before any updater message; a pre-channel client cannot self-update. The server rejects its plaintext stream without an answer, so the player has to install the latest full client. Every message between the updater and the game server travels inside the secure channel. Two optional accelerators fetch file bytes outside it: the [fast UDP mirror](#fast-udp-transfer) and [external distribution transports](#external-distribution-transports). Neither is trusted: the client accepts their bytes only after checking them against the hashes of the descriptor it received over the channel.
Gameplay compatibility (`Settings.CompatibilityVersion`) is separate. It is a digest of the parsed codegen declarations (`FO_COMPATIBILITY_VERSION`), so it changes when those declarations change, not with every build.

The descriptor formats carry their own versions in [Common/ContentUpdater.h](../../../../Source/Common/ContentUpdater.h): the manifest is `ContentUpdateManifestVersion = 6` (`FUPD`), the signed envelope `ContentUpdateSignedDescriptorVersion = 1` (`FUSG`), and the UDP datagram `ContentUpdateDatagramVersion = 2` (`UUPD`). A client rejects any other version as an invalid descriptor or datagram, so change them together with the updater generation; an older client then receives `updater_outdated` instead of a descriptor it cannot parse.

### Handshake

| Direction | Field | Type | Purpose |
|-----------|-------|------|---------|
| client → server | `CompatibilityVersion` | `string` | gameplay compatibility |
| client → server | `MetadataVersion` | `string` | baked metadata version; empty while the updater has no resources of its own |
| client → server | `updater_version` | `uint32` | `FO_UPDATER_VERSION` |
| client → server | `binary_target` | `string` | e.g. `Windows-win64`, `Android-arm64` (from `GetCurrentBinaryUpdateTargetName()`) |
| server → client | `compatibility_outdated` | `bool` | gameplay version mismatch |
| server → client | `updater_outdated` | `bool` | `FO_UPDATER_VERSION` mismatch — protocol is unusable |
| server → client | `metadata_outdated` | `bool` | client resources were baked from another revision |
| server → client | `MetadataVersion` | `string` | metadata version currently used by the server |

The entire handshake and updater exchange runs inside the authenticated [secure channel](../authority-and-networking/#secure-channel). Generation 6 carries the version-6 manifest, optionally inside the signed envelope, with per-file SHA-256 digests, external sources and their report tickets, and fast-transfer segment tables, alongside the `.fores` pack headers and bounded resource-range requests introduced by generation 5. A client of another generation needs a current full client package. Once the channel stands, `updater_outdated == true` is fatal to the connection. `compatibility_outdated == true` only blocks gameplay; the updater can still deliver resources or native modules.

`metadata_outdated == true` means the binaries match but the baked data does not. The server and client must run metadata from one bake because entity payloads address properties by that metadata's registration order. A mismatch is a build or deployment defect, not a supported compatibility mode; see [Metadata version](../../reference/metadata/#metadata-version).

The updater prevents a mismatched client engine from starting:

1. It connects first, reports the version carried by its current packs (empty on a fresh install), and synchronizes every announced file.
2. It re-reads the version from the local packs. Unless it matches the server, the updater returns `UpdaterResult::MetadataMismatch` and no `ClientEngine` is created. An unpackaged development server that distributes no resources has nothing to verify and is skipped.
3. Only after that check is the client constructed and allowed to send its own handshake.

If the server is redeployed between synchronization and the client handshake, the server reports the new mismatch, the client throws `ResourcesOutdatedException`, and the host synchronizes again. An unpackaged client has no updater and therefore reports the mismatch through the normal exception path.

Malformed pre-handshake payloads that fail buffer decoding are treated as invalid handshake data: the server logs a warning with the remote endpoint and hard-disconnects without reporting an exception stack trace. Post-handshake decode failures still go through the normal exception reporting path.

### Init data

`InitData` is sent once after a non-outdated handshake: a `uint32` descriptor length, the descriptor bytes, global properties, and synchronized time. Both readers, `Updater::Net_OnInitData` and the game client's freshness check `ClientEngine::Net_OnInitData`, reject a declared length above `ContentUpdateMaxDescriptorSize` (64 MiB + 256 bytes) or beyond the received message before allocating a buffer for it. An empty descriptor means the server distributes nothing, as an unpackaged development server does: the resource pass finishes, and a binaries pass reports `ServerMissingNativeUpdate`.

With `Network.UpdateManifestSignatureRequired = True` the descriptor is a [signed envelope](#signed-descriptor-envelope) around the [manifest](#manifest-format); with the Engine default `False` it is the raw manifest. The updater parses and verifies the whole descriptor before it acts on any entry, so a malformed or untrusted descriptor changes nothing on disk. A failure logs `Invalid content update descriptor: <reason>` and ends the updater with `Failed`. The game client repeats the verification and, when packaged, checks every advertised resource pack against its local packs, throwing `ResourcesOutdatedException` for a stale one.

Common (gameplay-resource) entries are emitted for every binary target. Per-target binary entries (`UpdateFileTarget::ClientBinaries`) are emitted only for the matching `binary_target` from the handshake; a per-target entry replaces a common entry with the same target and path, so a platform can ship its own build of a resource pack. The client then filters binary entries by the current host-derived runtime basename, so `<client-host>.exe` downloads `<client-host>.dll` while `<alternate-host>.exe` downloads `<alternate-host>.dll` even when both report the same CPU/OS target. A resource entry whose pack header contradicts its size or hash, or any entry whose name cannot be placed under the output directory, fails the update.

### Signed descriptor envelope

The envelope (`SignContentUpdateManifestDescriptor` / `VerifyContentUpdateManifestDescriptor`) is laid out as:

| Field | Type | Notes |
|-------|------|-------|
| `signature` / `version` | `uint32` / `uint16` | `ContentUpdateSignedDescriptorSignature` (`FUSG`) / `ContentUpdateSignedDescriptorVersion = 1` |
| `key_id` | `uint32` | non-zero id that selects one trusted public key |
| `release_sequence` | `uint64` | non-zero release identity, checked against the configured minimum and the highest release accepted locally |
| `binary_target` | `uint16` length + bytes | handshake target such as `Windows-win64`, at most 64 bytes; empty only for a resource-only descriptor |
| `manifest_size`, `manifest` | `uint32` + bytes | 1 byte to 64 MiB of exact manifest bytes |
| `ed25519_signature` | 64 bytes | Ed25519 signature over every preceding byte |

Verification checks, in order, the size bounds and header, a release sequence of zero or below the minimum, an unknown key id, the signature, and then the manifest itself. The envelope target must equal the client's `GetCurrentBinaryUpdateTargetName()`. The only exception is an empty target over a manifest without any `ClientBinaries` entry: the server signs its common, resource-only descriptor that way and serves it to targets without a native payload. A manifest that carries native code therefore never matches a wildcard, and neither does a staged-runtime authorization.

The server reads `ServerNetwork.UpdateManifestSigningKey` as `key-id:public-key-hex:private-seed-hex`; clients read each `Network.UpdateManifestTrustedPublicKeys` entry as `key-id:public-key-hex`. The key id is a non-zero decimal `uint32`, and the Ed25519 public key and private seed are 64 hexadecimal characters each, in either case. With signing required, catalog loading fails with `UpdaterException` when the signing key is missing or malformed, `ServerNetwork.UpdateManifestReleaseSequence` is not positive, a trusted entry is malformed or repeats an id, or the signing key's id and public key are not in the trusted set. A client treats a malformed or repeated trusted entry and a non-positive `Network.UpdateManifestMinimumReleaseSequence` as a descriptor error.

After verification, the updater and the game client record the release in anti-rollback trust state with `AcceptContentUpdateReleaseSequence`. The state lives in `UpdaterTrust/` under `Common.UserWritablePath` as `release-<N>.accepted` markers whose content is `FONLINE_CONTENT_UPDATE_TRUST_V1` and the number. Under `acceptance.lock` (an exclusive open on Windows, `flock` on POSIX) the function finds the highest valid marker:

- a release equal to it is accepted without writing;
- a lower release is rejected (`Content update release sequence was rolled back or could not be persisted`);
- a higher release is published through a unique pending file, a flush, an atomic rename, and on POSIX a directory sync.

A marker whose name parses but whose content does not is renamed aside as `.release-<N>.accepted.corrupt-<pid>-<n>` and ignored, and unrecognized names are ignored. A lock, read, or write failure rejects the descriptor, so unreadable trust state fails closed. A portable client keeps `UpdaterTrust/` relative to its working directory; a fresh directory starts again from the configured minimum.

### Manifest format

The manifest (`SerializeContentUpdateManifest` / `DeserializeContentUpdateManifest`) begins with:

| Field | Type | Notes |
|-------|------|-------|
| `signature` / `version` | `uint32` / `uint16` | `ContentUpdateManifestSignature` (`FUPD`) / `ContentUpdateManifestVersion = 6` |
| `catalog_generation` | `uint64` | server catalog generation, echoed by source reports |
| `fast_update_enabled` | `uint8` | `0` or `1`; the server permits fast UDP transfer for this descriptor |
| `self_hosted_server_enabled` | `uint8` | `0` or `1`; informational, set when the server runs the in-process mirror; clients use only the endpoint list |
| `session_id` | `uint32` | non-zero fast-transfer session id of the catalog; it separates catalogs and is not a secret |
| `chunk_size` | `uint32` | fast-transfer chunk size; 1 to 61,440 bytes when fast transfer is enabled |
| `segment_size` | `uint32` | bytes covered by one segment hash; a whole number of chunks, at most 4 MiB, when fast transfer is enabled |
| `endpoints` | `uint32` count + `{ uint16 length + host, uint16 port, int32 priority }` | at most 64 UDP mirrors; host at most 255 bytes, non-zero port |
| `files` | `uint32` count + entries | at most 65,536 |

Each file entry is:

| Field | Type | Notes |
|-------|------|-------|
| `file_index` | `uint32` | server-assigned index, unique in the manifest; used by `GetUpdateFile`, UDP requests, and source reports |
| `name` | `uint16` length + bytes | client-relative path, 1 to 1024 bytes |
| `size` | `uint64` | full file size |
| `hash` | `uint64` | `.fores` base header `PackHash` for resource packs; whole-file FNV-1a for native files |
| `sha256` | 32 bytes | SHA-256 of the complete file, the final acceptance check |
| `target` | `UpdateFileTarget` (`uint8`) | `ClientResources` or `ClientBinaries` |
| `pack_header` | seven `uint64`, two `uint32`, two `uint16` | `.fores` base header: `PackHash`, `ContentHash`, index and data ranges, codec, entry count, and version; zero for native files |
| `segment_hashes` | `uint32` count + `uint64` values | FNV-1a of each fast-transfer segment; exactly one per segment when fast transfer is enabled, otherwise none; at most 1,048,576 |
| `sources` | `uint32` count + entries | at most 16 [external sources](#external-distribution-transports) |

Each source holds `provider`, `source_key`, `transport`, and `locator` as `uint16` length + bytes, then an `int32` priority, an `int64` expiry, and a 16-byte report token. The identifiers are 1 to 64 characters from `[A-Za-z0-9._-]` and start with a letter or digit. The locator is an opaque string of 1 byte to 8 KiB without control characters. Expiry is non-negative `Game.SynchronizedTime` milliseconds, and zero means no expiry. `(provider, source_key)` is unique within a file, and one file's serialized sources take at most 64 KiB. The provider `fonline`, in any case and with any `fonline.` suffix, is reserved for engine delivery. Sources are stored in canonical order: descending priority, then provider, key, transport, locator, and expiry.

Strings must be non-empty, flags must be `0` or `1`, and targets must be known. File names must be relative normalized paths: no leading separator, no backslash or colon, and no empty, `.`, or `..` component. Trailing bytes are rejected. The server applies the same checks when it serializes the manifest, so a violation fails catalog construction. The server takes the largest whole number of chunks that fits 1 MiB as the segment size, so segment tables cost about 8 bytes per MiB of files: a 600 MB pack adds under 5 KB to every handshake. The tables do not depend on `Network.FastUpdateChunkSize` beyond that rounding.

### External distribution transports

External delivery is an acceleration layer, never a replacement for the game channel. Server scripts attach a ready source to an artifact of the current catalog (see [the backend](#server-side-updaterbackend)); until they do, manifests carry no source and clients use the existing routes. Registering, refreshing, removing, or expiring a source never removes the artifact from `GetUpdateFile`, and neither does a provider failure.

For each file the updater tries, in order:

1. the manifest's external sources in priority order;
2. the [fast UDP path](#fast-udp-transfer), when it is usable and no reliable partial exists;
3. the game channel: the `.fores` catalog and range route when a local base is readable, otherwise the whole file through `GetUpdateFile`.

An external or fast route fetches the complete artifact even when the range route would transfer less.

Client gameplay scripts cannot implement a transport: the updater runs before `ClientEngine` and before the resources holding those scripts are current. A project implements the native `SetupContentUpdateTransportsHook(ContentUpdateTransportRegistry&, GlobalSettings&)` engine hook instead; without a `///@ EngineHook` declaration, codegen emits an empty stub. Each `Updater` instance owns its registry and calls the hook from its constructor, so embedded clients and parallel engine instances stay isolated. A hook that throws leaves the session without external transports (`External updater transports are unavailable for this session: setup failure`).

`ContentUpdateTransportRegistry::Register` rejects an empty name, an empty factory, and a duplicate name. A factory receives a `ContentUpdateTransportRequest` with the source, the file description, and the candidate path. It returns a `ContentUpdateTransportDownload` that the updater drives with `Process`, polls through `GetStatus` (`InProgress`, `Succeeded`, `Failed`) and `GetDownloadedBytes`, and stops with `Cancel`. Protocol details such as HTTPS ranges, redirects, or a torrent implementation belong to the transport; the engine keeps source order, final integrity, promotion, and fallback.

The updater skips a source when its provider or transport already failed in this session, or when its expiry is non-zero and not later than the synchronized time. A transport name without a registered factory is skipped for the rest of the session (`External updater skipped unsupported transport ...`). A factory that throws disables its provider for the session, while a factory that returns null declines only that source. The transport writes only to the engine-chosen candidate `~<name>.__external.<source_index>` beside the reliable temp file `~<name>`, and it cannot promote the file.

On `Succeeded` the updater checks the exact size and SHA-256, moves the candidate over `~<name>` (replacing any reliable partial), and finalizes through the normal path without hashing SHA-256 again: FNV or `PackHash`, then resource replacement or native staging. A failure at that point aborts the update. On `Failed`, an exception from `Process`, or a size or SHA-256 mismatch, the updater deletes the candidate and opens a session circuit for the provider, so its remaining sources are skipped immediately for this and later files. Selection then continues with the next candidate. Logs (`External updater started/completed/failed for '<file>' from provider '<p>' source '<k>'`) never include the locator, which may hold signed query data.

After a verified success or a terminal failure the client sends `NetMessage::ReportUpdateSource`: `catalog_generation` (`uint64`), the file index (`int32`), the source's 16-byte report token, and a `uint8` result (`Success`, `TransportFailure`, or `IntegrityFailure`). No locator, provider text, error text, or local path is sent, and nothing is sent when the generation is zero or the token is empty. The server personalizes tokens per connection. Every updater handshake starts a non-zero feedback session, and each token is an HMAC-SHA-256, truncated to 16 bytes, of the session id, catalog generation, file id, and every source field under a process-random secret. An invalid result value hard-disconnects the connection with `UpdaterError`. A token already consumed on the connection, or past the 256 tokens a connection remembers, is ignored. The backend then requires the current generation, a matching recomputed token, and an unexpired source.

Feedback is **advisory only**. With `ServerNetwork.UpdateSourceFeedbackEnabled`, the server keeps a window per source with the latest result of up to 256 distinct reporters, keyed by remote host so reconnects from one address count once. When at least `UpdateSourceFeedbackMinReports` hosts reported and the failure share reaches `UpdateSourceFeedbackFailurePercent`, it logs one warning per window (`Content update source '<provider>'/'<key>' file <id> reached <failures>/<total> distinct-client failures; ...`) and fires `Game.OnContentUpdateSourceDegraded(generation, fileId, provider, sourceKey, failureCount, reportCount)`, also once per window. The engine itself never changes catalog sources, filters descriptors, or suppresses a provider because of reports: each client has already fallen back locally, and future clients keep receiving the source until the publisher removes or refreshes it or its expiry prunes it. A handler should treat the event as a reason to check the source from the server side, because the reports come from clients.

### Resumable file transfer

The client drives a single transfer at a time:

```text
client → server: GetUpdateFile  { file_index: uint32, start_offset: uint64, requested_size: uint64, expected_hash: uint64 }
server → client: UpdateFileData { update_portion: int32, raw bytes[update_portion] }
```

The server caps each portion by `Network.UpdateFileMaxPortionSize` (default 1,000,000 bytes). It rejects invalid bounds, a mismatched advertised artifact hash, and failed reads. The client requests the remainder of a bounded range, so complete-file downloads resume from the temporary file on reconnect without server-side state. Resource ranges select catalogs or complete encoded resources rather than binary deltas within a resource.

Within that cap the server sizes each response from the delivery of the previous one, `ServerConnection::TakeUpdatePortionSize()`. A server ping shares the queue with updater responses and must be answered before the next ping is due (see the [ping watchdog](../authority-and-networking/index.md#server-connection-abstraction)), so a response is sized to drain within a quarter of `ServerNetwork.PingPeriodMs` at the measured rate. The client asks for the next portion only after the previous one has arrived, which makes the time from queuing a response to the next request an upper bound of its delivery. The first response of a connection probes the link with `ServerConnection::UPDATE_PORTION_PROBE_SIZE` (16 KiB), and the size limit never drops below it. A full-size response adjusts the size in either direction; a shorter tail only shrinks it, and only when it arrived late. One step at most doubles the size of the response that has really arrived: a small response fits into the buffers of the link and arrives within one round trip, so its time alone would promise far more than the link carries. A connection keeps its size across files. A client that requested more simply asks for the rest, so this needs no protocol change.

A link that slows down while a response is on its way can still hold the ping answer back for longer than `ServerNetwork.PingPeriodMs`. The transport therefore reports when the peer last took queued output, `NetworkServerConnection::GetLastDeliveryTime()`: ordered UDP from its acknowledgements, TCP from the parts of a batch that the system accepted. While an updater response has been served and that progress is younger than one ping interval, `ServerConnection::IsUpdateDelivering()` holds back the ping and inactivity watchdogs. `ServerNetwork.LoginTimeoutMs` still bounds the delivery of one response, so slow acknowledgements cannot occupy a slot for ever. The WebSocket transport reports no partial progress and relies on the response size alone. The allowance ends with a successful login.

When the first `UpdateFileData` is queued, the server freezes that pre-login connection's plaintext output ceiling at the bytes already waiting plus one maximum response and a small reserve (`ServerConnection::UPDATE_OUTPUT_CONTROL_RESERVE`, 1024 bytes) for the ping answers and time syncs that share the queue. The transport may retain one sealed batch while that bounded plaintext queue waits, but another updater response that does not fit closes the connection with `UpdaterError`. A successful login removes the updater-only ceiling before normal player state is sent.

The updater connection also participates in the shared connection-stage protocol. After `InitData`, a
server may send `NetMessage::HashList` (message id 122) to teach clients strings that were previously
reported as unresolved runtime hashes. The updater consumes that message and records the strings in its
private hash storage before continuing resource or binary transfer; `HashList` is not an update-file
payload and does not change the `GetUpdateFile` / `UpdateFileData` state machine.

Server-side validation (in [Server/UpdaterBackend.cpp](../../../../Source/Server/UpdaterBackend.cpp)):

- `file_index` out of range, or no catalog → warning + `HardDisconnect`.
- `update_file_max_portion_size <= 0` (misconfiguration) → warning + `HardDisconnect`.
- `start_offset` or `requested_size` outside the file, or an `expected_hash` other than the announced one → warning + `HardDisconnect`.
- Disk-mode read failure → log line + `HardDisconnect`. Disk mode reads the private snapshot copy of the catalog, so a pack replaced under a live server cannot reach a client under the hash announced for the previous one.
- An `UpdateFileData` that would exceed the frozen pre-login output ceiling → warning + `HardDisconnect`.

Every one of these disconnects carries the reason `UpdaterError`.

Whole-file downloads, which cover native files and full resource-pack replacements, go to the temporary file `~<name>` in the output directory. Once complete, the updater verifies the advertised hash (whole-file FNV-1a, or a pack's physical `PackHash`) and SHA-256 before promotion. A completed game-channel download that fails either check is deleted and requested once more from offset zero; a second mismatch aborts the update instead of looping. Before choosing a route for a file, the updater deletes stale `~<name>.__external.*` and `~<name>.__fastupd.*` sidecars and older digest-qualified `~<name>.__sha256.*` partials. A complete temp file that passes both checks is promoted without a download, and a partial `.fores` temp whose prefix does not match the advertised base header is discarded rather than resumed.

For `.fores`, the updater compares the selected base/patch pair's logical `ContentHash` with the descriptor, fetches the current catalog, reuses local decoded content by hash and size, and requests only missing encoded resources. An append publishes a complete catalog and footer after verified payloads; interrupted tails can resume their already verified payloads. If the resulting patch would reach or exceed the advertised full pack's size, or if the base is missing or unusable, it downloads and verifies a full replacement base instead. See [Resource Pack Format](../../../ResourcePackFormat.md) for binding, byte layout, and crash recovery.

Before connecting, the updater verifies each local resource pair not already proved at its current file identity: the base's physical `PackHash` and committed patch payload hashes. The bounded `ResourcePairVerifier` keeps the screen responsive. Its cache records path, size, modification time, and base/patch identity; a changed file is checked again. Damaged bases are replaced by full downloads, while damaged patch payloads are fetched again. Native whole-file hash results retain their separate `(size, mtime, hash)` cache, keyed `<basename>-<path-hash>.hash`. A successful resource synchronization rebuilds the disposable `Resources.foindex`; a failed cache build does not invalidate authoritative pairs. Web skips this persistent cache and verification stage.

There are no backward-compatible fallback paths: clients and servers must agree on `FO_UPDATER_VERSION`.

The updater holds the writable resource directory lock for its whole run. A second client sharing that directory waits and retries rather than racing its writes. Under the lock, interrupted `.fobackup` replacements are recovered before local selection; complete bases are promoted only after physical-hash and catalog verification, and a selected patch is removed only after promotion succeeds. A patch append flushes verified payloads and its complete catalog before publishing the footer, so a failed append leaves the prior commit readable. Every advertised resource is checked again before `ResourcesReady`, then metadata compatibility is checked. Packs commit independently; a partial set cannot enter gameplay, and there is no atomic global release switch or rollback of all packs. The updater rebuilds `Resources.foindex` after a successful sync, but a cache failure leaves authoritative pairs usable. See [Resource Pack Format](../../../ResourcePackFormat.md) and the client/server integration tests.

A handler failure during update processing is `Failed`, not `ConnectionFailed`, even when that handler's exception causes the transport to disconnect. A genuinely silent server is bounded by `ClientNetwork.PingTimeoutMs` through the ordinary disconnect route.

A transport failure after the server answered the handshake, such as a UDP send error in the middle of a download, takes the same route. `ClientConnection` does not reopen the session by itself, because a new connection is a new server session with an update list of its own.

The updater reopens it. A disconnect after the handshake with the list or files outstanding closes the writers, drops the received list and connects again, UDP first as on a normal start. The new session sends its list, and the bytes on disk continue under the same resume checks as after a restart of the client. The run keeps the directory lock in between. It gives up with `ConnectionFailed` after five attempts in a row that saved nothing new. The pause before an attempt grows by one second each time, and any saved bytes start the count again. A first connection that never succeeds still ends the run at once, and so does a failure of this client, such as a full disk. After `ConnectionFailed` the saved bytes stay on disk for the next launch.

The connection may also end while a file arrives without it. An external source and the UDP mirror bypass the connection, and the server closes a connection that makes no login progress for `ServerNetwork.LoginTimeoutMs`. The updater then finishes that file (`Client updater: connection was lost while '<file>' is delivered without it, continuing`) and goes on to further files whose route needs no server. It connects again only for the next step that does, or when an accelerated transfer fails. The new handshake brings a new update list, which replaces the plan: files already completed in this run are skipped, failed providers and failed fast transfers stay disabled, and a partial file resumes from its temporary file. When no files remain, the run ends successfully without reconnecting. Source reports are dropped while the connection is down, because their tokens belong to it.

### Fast UDP transfer

The fast updater is an opt-in accelerator for whole files. The client uses it for a file only when all of these hold:

- `Network.FastUpdateEnabled` is true on the client;
- the manifest sets `fast_update_enabled`, lists at least one endpoint, has a chunk size from 1 to 61,440 bytes, and carries segment hashes for the file;
- no reliable partial of the file exists.

The server advertises fast transfer when `Network.FastUpdateEnabled` is true, `Network.FastUpdateChunkSize` is in that range, and `ServerNetwork.FastUpdateEndpoints` yields at least one valid `host:port[:priority]` entry. An out-of-range chunk size logs `Fast updater is disabled because chunk size ...`, and an invalid endpoint entry logs `Skip invalid fast updater endpoint` and is skipped. Endpoints are ordered by descending priority. The endpoint list is advertised as configured, whether or not a mirror answers on it; clients facing a silent endpoint time out and fall back, so keep the list empty unless a mirror serves it.

`UpdaterFastClient` opens as many UDP sockets as `Network.FastUpdateMaxSockets` allows (clamped to 1..64), but no more than the file has chunks, and gives each socket a random non-zero client nonce from LibreSSL `RAND_bytes`. A chunk's first request goes to the highest-priority endpoint. After a timeout (`Network.FastUpdateRequestTimeoutMs`, at least 1 ms) or a send failure, retries rotate through the endpoint list. A chunk may be attempted `(Network.FastUpdateMaxRetries + 1) × endpoint count` times, saturated at `INT32_MAX`, before the transfer fails. A file with more than 4,194,304 chunks does not use the fast path. Each tick drains received datagrams before it applies timeouts, so a reply that arrived in time is not discarded because the tick ran late.

The datagram types are chunk request, cookie challenge, and chunk data. A request carries the session id, file index, chunk index, client nonce, and a cookie with its expiry. The first request on a socket has no valid cookie, so the mirror answers with a `CookieChallenge` of the same layout. It echoes those fields and adds a 16-byte cookie: a truncated HMAC-SHA-256 of the remote host and port, session id, nonce, and expiry under a process-random server secret. The client checks the echoed fields, caches the cookie for that socket, and requests the chunk again. The first challenge of an attempt is free; another one for the same chunk spends the attempt, so an endpoint that only sends challenges loses the chunk to the next endpoint and finally to the game channel. The mirror serves data only for a cookie that passes a constant-time comparison and is neither expired nor further ahead than its lifetime.

A data datagram must match the session, file, and chunk index and the manifest's chunk size, and its payload must hash to the value in its header. That value only detects transport damage: the datagram itself carries it. The client also ignores a datagram for a chunk it has not requested and one from an address it has not asked for that chunk since the segment was last rejected; a late reply from an asked endpoint still counts. Endpoint names are resolved once per file. The segment hash of the descriptor finds a mirror with other content before the whole file arrives. The client gathers a segment in memory and writes it to one partial file, `<temporary file>.__fastupd.part`, only after its hash matches, in file order. Requests never run more than two segments past the written prefix, which bounds memory. A segment whose hash does not match is requested again as a whole from the next endpoint and spends an attempt of all its chunks; when the attempts run out, the transfer fails with `Fast updater segment hash mismatch`. A segment costs one write without a disk flush, so the client tick keeps answering server pings during a large transfer. When all segments are written, the partial file is flushed and closed. `AssembleFile` checks its size and its FNV-1a hash or `PackHash`, renames it to the temporary file, and hands it to normal finalization, which also checks SHA-256. Segment hashes are FNV-1a and do not stop a deliberate forgery, so SHA-256 has the last word. When it rejects the file, the updater discards the download and requests the file from the server from offset zero. A filesystem failure aborts the update. `UpdaterFastClient` can continue a partial file from its verified prefix, but the updater deletes partial files before choosing a route, so each run starts the fast path from the first segment.

If sending, a timeout, receiving, writing, assembly, or validation fails, the updater logs `Fast updater failed for '<file>': <reason>`. It rechecks the partial file segment by segment, copies the verified prefix into the temporary file, deletes the partial file, and requests the rest through `GetUpdateFile`. A setup failure logs `Fast updater failed to start for ...` and moves on to the game channel. Client logs include `Fast updater started for ...` and `Fast updater completed for ...`, so tests can tell the UDP path from the fallback.

`UpdaterFastServer`, the in-process mirror, starts when `Network.FastUpdateEnabled` and `ServerNetwork.FastUpdateServerEnabled` are true, the backend advertises fast transfer, and `ServerNetwork.FastUpdateBindPort` is positive. It binds `FastUpdateBindHost:FastUpdateBindPort` and logs `Fast updater UDP mirror started on ...`. A bind failure, the lack of a valid endpoint, or an unset bind port logs `Fast updater UDP mirror is disabled because ...`. `ServerEngine` polls the mirror from a main-worker job every millisecond, up to 64 datagrams per poll. Chunks are read through `UpdaterBackend::ReadFastUpdateChunk`, so both storage modes serve the same bytes, hashes, and file indices as the game channel.

The mirror drops requests for another session. A request without a valid cookie receives only a challenge, limited globally by `ServerNetwork.FastUpdateChallengeRateLimit` per second, clamped to 1..1,000,000. A strong assert keeps a challenge no larger than its request, so unauthenticated traffic is never amplified. An authenticated request consumes `FastUpdateChunkSize + 64` bytes from the per-address and then the global token bucket before any file read (`FastUpdatePerAddressRateLimit`/`FastUpdatePerAddressBurst`, `FastUpdateGlobalRateLimit`/`FastUpdateGlobalBurst`, each clamped to 1..`INT32_MAX`). At most 4096 address buckets exist; when the table is full, buckets idle for five minutes are reclaimed, and a request that still finds no room is dropped. `FastUpdateCookieLifetimeSeconds` is clamped to 5..300 seconds. The mirror is off by default, and public operation still needs firewall and traffic monitoring.

## Server-side: `UpdaterBackend`

[Server/UpdaterBackend.h](../../../../Source/Server/UpdaterBackend.h) is owned by `ServerEngine` as an `optional`, and the self-hosted UDP mirror separately as `optional<UpdaterFastServer>`. Only a packaged server creates the backend, and it loads the catalog once, in the startup client-packs job. When `_updaterBackend` is empty (unpackaged dev server) the server rejects `GetUpdateFile` and `ReportUpdateSource` with `HardDisconnect` — there is nothing to serve.

Current native interface (an internal engine surface, not a stable public API):

```cpp
auto GetUpdateDescriptor(string_view binary_target_name, int64_t current_synchronized_time_ms, uint64_t feedback_session_id = 0, nptr<const vector<string>> offered_providers = nullptr) -> shared_ptr<const vector<uint8_t>>;
auto GetContentUpdateProviders(string_view binary_target_name, int64_t current_synchronized_time_ms) -> vector<string>;
auto BeginContentUpdateFeedbackSession() -> uint64_t;
auto GetFastUpdateSessionId() const noexcept -> uint32_t;
auto IsFastUpdateEnabled() const noexcept -> bool;
auto GetContentUpdateCatalogGeneration() const noexcept -> uint64_t;
auto GetContentUpdateCatalog() const -> vector<refcount_ptr<ContentUpdateArtifact>>;
auto AcquireContentUpdateArtifact(uint64_t generation, uint32_t file_id, const Sha256Digest& expected_sha256) const -> shared_ptr<ContentUpdateArtifactLease>;
auto UpsertContentUpdateSource(uint64_t generation, uint32_t file_id, const Sha256Digest& expected_sha256, ContentUpdateSource source) -> bool;
auto RemoveContentUpdateSource(uint64_t generation, uint32_t file_id, const Sha256Digest& expected_sha256, string_view provider, string_view source_key) -> bool;
auto ClearContentUpdateSources(uint64_t generation, string_view provider) -> bool;
auto GetContentUpdateSource(uint64_t generation, uint32_t file_id, string_view provider, string_view source_key, int64_t current_synchronized_time_ms, int64_t feedback_window_ms) -> refcount_nptr<ContentUpdateSourceState>;
auto ReportContentUpdateSourceResult(uint64_t generation, uint32_t file_id, const ContentUpdateSourceReportToken& report_token, uint64_t feedback_session_id, ContentUpdateSourceResult result, uint64_t reporter_id, int64_t current_synchronized_time_ms, const ContentUpdateSourceFeedbackPolicy& policy) -> ContentUpdateSourceFeedbackOutcome;
void LoadFromClientResources(const GlobalSettings& settings, string_view server_metadata_version);
void ProcessUpdateFile(ptr<Player> player, int32_t update_file_max_portion_size);
auto ProcessContentUpdateSourceReport(ptr<Player> player, int64_t current_synchronized_time_ms, const ServerSettings& settings) -> ContentUpdateSourceFeedbackOutcome;
auto ReadFastUpdateChunk(uint32_t file_index, uint32_t chunk_index, vector<uint8_t>& data, uint64_t& chunk_hash) const -> bool;
```

`GetUpdateDescriptor` returns a shared immutable snapshot. The handshake keeps that owner alive while `Player::Send_InitData` writes a borrowed `const_span<uint8_t>` view of it, so a concurrent source change cannot invalidate the bytes or mix two descriptor versions. Callers must not retain the view beyond its owner.

- `LoadFromClientResources` opens `<Common.ResourcesPath>/Client/<pack>.fores` for every pack in `GetClientResourcePacks()` except `Embedded`, then enumerates `<Common.PlatformBinariesPath>/<target>/` for per-target files (default `PlatformBinaries/`, sibling of `Resources/` in the package layout). There a file named like a client pack is offered as `ClientResources` and replaces the common pack for that target; every other file is offered as `ClientBinaries`. A per-target file is published under its file name.
- Each entry records the size, the FNV-1a or `PackHash` hash, SHA-256, the resource header, and with fast transfer the segment hashes. Memory mode keeps the bytes for the server's lifetime. Disk mode copies each file into a private snapshot under `<temp>/fonline-content-update-snapshots/catalog-<id>-<attempt>/` while building the catalog, hashes that copy, and serves every portion, chunk, and lease from it. Both modes parse the resource header from the stored bytes rather than reopening the source path. Writes to the source path or replacements of it therefore cannot change the bytes behind an advertised hash or pair one pack's `PackHash` with another pack's payload. Disk mode needs temporary disk space for one full catalog instead of pack-sized RAM.
- The snapshot root holds a versioned `owner.lock` under an exclusive OS lock until the last storage object or lease releases the owner; the root is then removed. Before a disk-mode load, a bounded scavenger inspects marker-bearing roots. A lock it can acquire proves that the owner is gone, so it removes that root (`Removed orphaned content update snapshot`); locked roots and unrecognized directories are kept. This reclaims crash leftovers without touching snapshots that another process still serves.
- Each load receives a non-zero, increasing generation, counted per backend instance and therefore restarted with the server. Artifact ids are opaque within a generation. A publisher binds its work to the generation, file id, and expected SHA-256; a stale generation, an unknown id, or a digest mismatch returns `false` instead of attaching a source to other bytes.
- `AcquireContentUpdateArtifact` returns a `ContentUpdateArtifactLease`, the native publisher boundary. It retains the memory bytes or the snapshot storage and offers bounds-checked `Read(offset, span)` calls, so extensions never need server paths and use the same API in both modes.
- External sources are provider-neutral. Upsert identity is `(provider, sourceKey)`; remove is also digest-bound, and provider-wide clear is generation-bound. The shared validator applies the [manifest limits](#manifest-format) before publication and throws on a violation. An identical upsert succeeds without changes. A material change rebuilds and validates the affected descriptors before it commits the catalog and resets that source's feedback, so a failed rebuild keeps the published source and its health state. A provider must serialize its changes to one `(provider, sourceKey)`.
- Source changes copy the catalog state. A per-target file change rebuilds only its targets' descriptors, while a common file change rebuilds all of them because common files appear in every target. Unknown targets receive the common-only descriptor, signed with an empty target.
- Every updater handshake starts a non-zero feedback session on its connection. Without external sources, `GetUpdateDescriptor` returns the cached raw or signed descriptor and does no per-connection work. With sources, it captures the catalog under `_catalogLocker`, then outside the lock clones the manifest, inserts the connection's report tokens, keeps only the sources of the offered providers in the offered order, and signs the result.
- When a descriptor would offer sources, the handshake first fires `Game.OnContentUpdateSourceSelect(notLoggedInPlayer, binaryTarget, providers)` with the distinct provider names, the highest source priority first and equal priorities in name order. Handlers edit the list by reference: only sources of the providers left in it reach this client, and the client tries them in the order of the list. For that the descriptor of this client carries new source priorities, while the published ones stay unchanged. A name without sources has no effect. The player is not logged in yet, so a handler has only connection data such as `GetHost()`. `binaryTarget` is whatever the client sent; the server guarantees only that it is valid UTF-8 without NUL and at most 64 bytes long, and drops the connection otherwise. The event selects routes, not files: with an empty list the client receives the same files from the UDP mirror or the game channel. It runs on every connection, including a game client that is already up to date, so handlers must be cheap.
- `expiresAt` is expressed in `Game.SynchronizedTime` milliseconds, and zero means no declared expiry. A handshake passes the current synchronized time, and expired sources are pruned before its descriptor is built. A report about an expired source is ignored even before the next pruning.
- Server scripts use `Game.GetContentUpdateCatalog()`, which returns immutable `ContentUpdateArtifact` objects (generation, file id, name, target, size, hash, lowercase hexadecimal SHA-256, and binary targets), together with `Game.UpsertContentUpdateSource(generation, fileId, expectedSha256, provider, sourceKey, transport, locator, priority, expiresAt)`, `Game.RemoveContentUpdateSource(generation, fileId, expectedSha256, provider, sourceKey)`, and `Game.ClearContentUpdateSources(generation, provider)`; see [script methods](../../reference/script-api/methods.md). `Game.GetContentUpdateSource(generation, fileId, provider, sourceKey)` returns an immutable `ContentUpdateSourceState` snapshot of one published source: its digest, transport, locator, priority, expiry, and the report and failure counts of the current feedback window. It returns null for a stale generation, an unknown source, or an expired one, so a publisher needs no copy of the registry. A malformed SHA-256 string raises a script exception. `Game.OnContentUpdateCatalogReady(generation)` ([script events](../../reference/script-api/events.md)) fires for a packaged server after module initialization and before `OnInit`, so a handler can queue background publication. Its result is ignored and does not gate server readiness.
- Source registration changes only the advertised acceleration routes. `GetUpdateFile` stays available while publishers prepare data and after any external failure.
- `VerifyClientResourcesMetadata` mounts the client packs and compares their metadata version with the version loaded by the server. The server runs the packs in `Common.ResourcesPath` but distributes the ones in its `Client/` subdirectory, so deploying only one side fails startup with an `UpdaterException` that names both versions.

## Settings

| Setting | Where | Purpose |
|---------|-------|---------|
| `Network.UpdateFileMaxPortionSize` | top-level | Maximum bytes per `UpdateFileData` response; a slower link receives smaller responses, sized to `ServerNetwork.PingPeriodMs`. Drives both transfer throughput and per-message memory pressure. Engine default: 1,000,000 bytes. |
| `ServerNetwork.UpdateFilesInMemory` | top-level + `[SubConfig]` | `True` keeps every packaged update file in RAM (low CPU under load). `False` serves from disk on demand (low RAM, more I/O). Engine default: `False`; each project chooses overrides for its deployment profiles. |
| `ClientNetwork.ForceMetadataVersion` | top-level | Testing only: overrides the metadata version reported by the client, allowing a mismatch to be simulated without a second bake. Keep empty in shipped configurations. |
| `Common.PlatformBinariesPath` | top-level | Directory the server reads per-target client runtime libraries from, and the packager writes them to. Default `PlatformBinaries`, resolved relative to the server's working directory / package root. |
| `Common.UserWritablePath` | common | **Read-only** writable data root for every runtime write: logs, cache, resource overlay, self-updated binaries, updater trust state, and server database. It is resolved before any config is read and is not authorable: `--Common.UserWritablePath <path>` names it; otherwise an `INSTALLED` marker beside the executable selects the per-OS user-data directory plus the project name; with neither, it stays empty and paths remain relative to the working directory. |
| `Network.UpdateManifestSignatureRequired` | top-level | Requires the `InitData` descriptor to be a signed envelope. The server then needs a valid signing key and release sequence, and clients reject a raw manifest. Engine default: `False`. |
| `Network.UpdateManifestTrustedPublicKeys` | top-level | Trusted `key-id:public-key-hex` entries with unique ids. Several ids allow key rotation; the server's signing key must match one entry. Engine default: empty. |
| `Network.UpdateManifestMinimumReleaseSequence` | top-level | Positive floor for signed releases. Clients also persist the highest accepted release in `UpdaterTrust/` and reject anything lower. Engine default: 1. |
| `ServerNetwork.UpdateManifestSigningKey` | top-level | Active Ed25519 key as `key-id:public-key-hex:private-seed-hex`. It is a deployment secret: resolve it from secret storage, never from a distributed config. Engine default: empty. |
| `ServerNetwork.UpdateManifestReleaseSequence` | top-level | Positive release sequence written into every signed descriptor; raise it for every published client release. Engine default: 1. |
| `Network.FastUpdateEnabled` | top-level | Enables advertising (server) and using (client) the fast UDP path. Engine default: `False`. |
| `Network.FastUpdateChunkSize` | top-level | UDP chunk payload in bytes, 1..61,440; a value outside the range disables advertisement. Engine default: 1024. |
| `Network.FastUpdateRequestTimeoutMs` | top-level | Client wait in milliseconds before retrying a chunk request. Engine default: 750. |
| `Network.FastUpdateMaxRetries` | top-level | Additional attempts per endpoint before the client falls back to the game channel. Engine default: 2. |
| `Network.FastUpdateMaxSockets` | top-level | Concurrent client UDP sockets, clamped to 1..64 and to the file's chunk count. Engine default: 4. |
| `ServerNetwork.FastUpdateServerEnabled` | top-level | Starts the in-process UDP mirror on a packaged server. Engine default: `False`. |
| `ServerNetwork.FastUpdateBindHost` / `ServerNetwork.FastUpdateBindPort` | top-level | Mirror bind address. A non-positive port keeps the mirror stopped, and a port outside 1..65535 leaves the manifest `self_hosted_server_enabled` flag false. Engine defaults: `0.0.0.0` / 0. |
| `ServerNetwork.FastUpdateEndpoints` | top-level | Advertised UDP endpoints as `host:port[:priority]`, higher priority first. Engine default: empty. |
| `ServerNetwork.FastUpdateCookieLifetimeSeconds` | top-level | Mirror cookie lifetime, clamped to 5..300 seconds. Engine default: 60. |
| `ServerNetwork.FastUpdateChallengeRateLimit` | top-level | Global cookie challenges per second, clamped to 1..1,000,000. Engine default: 1024. |
| `ServerNetwork.FastUpdateGlobalRateLimit` / `ServerNetwork.FastUpdateGlobalBurst` | top-level | Global authenticated response budget: bytes per second and burst bytes. Engine defaults: 67,108,864 / 67,108,864. |
| `ServerNetwork.FastUpdatePerAddressRateLimit` / `ServerNetwork.FastUpdatePerAddressBurst` | top-level | Per-host authenticated response budget: bytes per second and burst bytes. Engine defaults: 8,388,608 / 8,388,608. |
| `ServerNetwork.UpdateSourceFeedbackEnabled` | top-level | Aggregates one-shot client source reports for the advisory warning; never suppresses a source or affects client fallback. Engine default: `True`. |
| `ServerNetwork.UpdateSourceFeedbackMinReports` | top-level | Distinct client hosts required before the advisory warning, clamped to 2..64. Engine default: 5. |
| `ServerNetwork.UpdateSourceFeedbackFailurePercent` | top-level | Failure share required for the advisory warning, clamped to 1..100. Engine default: 60. |
| `ServerNetwork.UpdateSourceFeedbackWindowSeconds` | top-level | Aggregation window, clamped to 1..86,400 seconds. Engine default: 300. |

There is no auto-detection of memory vs disk mode in C++. Choose explicitly per environment.

The host checks a staged runtime before it reads any settings, so its trust root comes from compile-time definitions in `Common.h` instead: `FO_UPDATE_MANIFEST_SIGNATURE_REQUIRED` (default `0`), `FO_UPDATE_MANIFEST_TRUSTED_PUBLIC_KEYS` (default empty), `FO_UPDATE_MANIFEST_MIN_RELEASE_SEQUENCE` (default `1`), `FO_UPDATE_MANIFEST_DEVELOPMENT_PUBLIC_KEYS` (default empty), and `FO_UPDATE_MANIFEST_ALLOW_PACKAGED_DEVELOPMENT_KEYS` (default `0`). See [staged-runtime authorization](#runtime-abi).

## Installed vs portable writable data

A **portable** build writes cache, logs, and self-update files relative to the working directory — suitable for a zip unpacked into a writable location. The Windows MSI defaults to `%LOCALAPPDATA%`, but an **installed** build may still sit in a read-only directory after an explicit `Program Files` choice (or under `/usr/...`), so its writes need a separate per-user root.

`ResolveWritableRoot(args)` in `Source/Frontend/ApplicationInit.cpp` decides that root and is deliberately independent of settings: the log, cache, and local-config cache can themselves live below it, so no file read from disk may decide where it is. Resolution happens before the config is located and before the log is opened. In priority order:

1. **`--Common.UserWritablePath <path>` on the command line**. The arguments are scanned directly before the settings parser runs. This is how Android supplies platform internal storage and how a test isolates a run. A config file cannot set the path. The special value `*` asks for the same per-user directory as the marker.
2. **An `INSTALLED` marker beside the executable** selects the per-OS base from `platform::get_user_data_base()` — Windows `%LOCALAPPDATA%` with `%APPDATA%` fallback, macOS/iOS `~/Library/Application Support`, Linux `$XDG_DATA_HOME` or `~/.local/share` — plus `FO_NICE_NAME`. The compile-time project name is used because `Common.GameName` is a config value and is unknown this early.
3. **Otherwise portable**: the root stays empty and writable paths remain relative to the working directory, the same anchor used to locate the main config and relative resource/cache directories.

Resolution is idempotent and creates the selected root. Failure to find or create the root logs a warning and falls back to the working directory, so an unusable installed layout does not brick startup. Once setting names are known, `LoadAppSettings` also creates the cache and client-resource-overlay subdirectories inside the root. Startup stops with `SettingsException` when that cache directory cannot be created. The resolved value is exposed as read-only `Common.UserWritablePath` to every application, including servers.

What moves to the writable root (via the free path helper `fs::make_writable_path(UserWritablePath, relative)`
in `DiskFileSystem.cpp`): the **cache** (`CacheStorage` in `ApplicationInit`/`Client`/`Updater` — login keys, native
secure storage, local config), the **log** file (opened there from the start), the updater's anti-rollback trust state (`UpdaterTrust/`), **self-update resource
patches** — the updater writes a `Pack.patch.fores` beside a writable full `Pack.fores`, or binds it to the
read-only installed/APK base. `GetClientResources()` selects one effective base/patch pair per logical pack,
preserving configured pack order, and is shared by gameplay and the updater's metadata check. The splash
pack uses the same writable-first selection. An unusable splash is logged and omitted while the updater
continues repairing resources; it must not prevent the repair itself. The updater's packaged-mode gates and
resource-root choices read the already loaded `Common.Packaged` snapshot, as does the explicit mode passed
to filesystem pack mounts. Direct executable-marker checks remain only in application bootstrap.
`Updater.SplashLayout` controls the splash in the first frame and every progress frame.
`Fit` (the default) centers the entire image and preserves its proportions. `Stretch` fills both
viewport dimensions independently. `Fill` preserves proportions and covers the viewport, clipping
the overflow. `Center` keeps the source dimensions, centered and clipped at the viewport.
`Updater.InfoPosition` places the progress text: `Top` and `Bottom` center it in that half of the
viewport, `Center` (the default) in the whole viewport. The text appears `Updater.InfoDelayMs`
milliseconds after the start. The words of both settings are case-sensitive, and the bake refuses any
other word. A client that still meets an unknown word logs a warning and uses the default.

This precedence is also the recovery path after `METADATA_FILE_VERSION` changes: a new runtime treats an
unreadable old install pack as having no local metadata version, downloads the current pack into the writable
overlay, re-reads that overlay successfully, and only then constructs `ClientEngine`. The strict old-layout
rejection is not relaxed. If the updater cannot complete that repair, the client exits with `Client update
failed. Please install the latest full client package.` instead of surfacing `MetadataOutdatedException` from
gameplay startup or misreporting a resource failure as a native-module failure.

**Native binary self-update for installed builds writes the runtime into the writable root**
(`Updater.cpp`). The updater's binary output dir (`Updater::_binaryDir`) is `<root>` for an installed client
and the exe dir for a portable one, so a self-updated runtime lands at `<root>/<runtime_name><ext>` (mirroring
the install-dir layout, `<exe_dir>/<runtime_name><ext>`) alongside its `-staging` sibling. It
is **not** gated off — both portable and installed clients self-update on every platform where
`CanSelfUpdateNativeModules()` is true.

Because the host resolves and loads the runtime DLL *before* settings, the runtime returns the writable live path through
`ClientRuntimeResult::RequestedRuntimePath`. The host promotes that path, validates that it is absolute and
has the current executable-derived runtime filename, writes it to the installed-client bootstrap selector,
whose path is produced by `MakeClientRuntimeBootstrapPath()` and persisted by
`WriteClientRuntimeBootstrapTarget()`, and exits; it never loads it again in the same process. On the next launch the `INSTALLED` host reads the
selector from `<writable root>/<runtime><ext>.path` before
settings, accepts it only when the live file or its `-staging` sibling exists, and loads that runtime directly.
Missing, oversized, relative, newline-containing, wrong-basename, and stale selectors fall back to the frozen
install-dir runtime. `--ClientLibPath` remains the final explicit override. A root from
`--Common.UserWritablePath` selects the same layout and selector as the marker. Portable clients update their
exe-dir sibling runtime and neither write nor read the installed selector.

Bootstrap selectors publish their complete validated path with `fs::write_file`; they do not use a shared fixed `.tmp` filename. An invalid target or failed publication leaves the previous selection intact. New readers see the complete new selector, while an already-open reader retains the old selector.

**Trigger:** the installer drops an `INSTALLED` file next to the exe; its presence alone selects the
per-user layout unless the command line supplies another root. The portable zip has no marker. Android
does not need one because its launcher passes the platform directory on the command line. The MSI packager adds the marker to the MSI payload only (`package.py::make_wix_installer`, added
then removed around `createmsi` so the sibling Raw/Zip portable artifacts stay portable).

## Packaging

[package.py](../../../../BuildTools/package.py) does both halves:

- **Client packages** include the host executable and the matching runtime library renamed to the same basename next to it (for example, `<client-host>.exe` and `<client-host>.dll`). The host derives the library name from its own executable basename at startup, so no config patching is required to point one at the other.
- **Sibling client variants are not dependency companions.** Regular and headless hosts/runtimes share a build-output directory, so the generic DLL/DSO companion scan excludes every Engine-owned `Client`/`ClientLib` and `ClientHeadless`/`ClientLibHeadless` input and alias. The packager then copies only the variants explicitly requested by the package under their packaged basenames. A stale headless build output therefore cannot leak into an ordinary portable, ZIP, or MSI client payload, while a package with the `Headless` token still receives its explicit headless host/runtime pair.
- **Server packages** also stage every available client runtime library under `<Common.PlatformBinariesPath>/<binary_target>/<output_name><runtime_ext>` (default `PlatformBinaries/`, sibling of the client-resources dir in the package layout) so a different-platform client connecting to this server can self-update its native modules.
- **Managed resource payloads** are rebuilt per distributed client target and staged below `PlatformBinaries/<target>/`. When several native binary variants share one updater target, the least-qualified matching entry, normally default Release, supplies the one target-wide pack; independently built equivalent CoreLib payloads need not be byte-identical.
- **Windows Client packages with the `Wix` pack** build a required MSI from the already-staged Raw client payload. `package.py::make_wix_installer` writes a temporary WiX JSON config and adds the `INSTALLED` marker only while the MSI payload is generated; `createmsi.py` defaults `INSTALLDIR` to `%LOCALAPPDATA%\<FO_NICE_NAME>`, the same directory the marker selects as the writable root, and registers the selected path plus the product URI scheme through HKCU registry entries. A remembered path or an explicit command-line/UI choice still overrides that default. Windows `light` retries once with `-sval` only for the exact Windows Installer service-unavailable diagnostic; other linker/ICE failures and a failed fallback remain fatal. A missing WiX/wixl toolset or a generator failure fails the package instead of silently publishing only the Raw/Zip siblings.
- **Client binaries ship without symbols.** A client package and every server-staged `PlatformBinaries/<target>/` payload carry no PDB, and every ELF client binary is stripped with `llvm-strip` or `strip`, or with the tool named by `FO_STRIP`; packaging fails when no strip tool is found. The renamed runtime DLL and host exe keep a patched CodeView (`RSDS`) record naming `<runtime_dll>.pdb` and `<host_name>.pdb` without the build-machine path, so a developer who places the matching PDB beside them still gets DbgHelp symbols. A failed RSDS patch asserts during packaging.
- **The server package keeps client symbols.** `package_client_symbols` copies the unstripped binaries and PDBs of each client build entry the server stages into `ClientSymbols/<entry>/`. `package_managed_client_symbols` copies the client assembly and its portable PDB, which the managed baker writes to `Assemblies/ClientSymbols-server/` and packaging leaves out of every resource pack, into `ClientSymbols/Managed/`. `package_native_client_symbols` copies the unstripped native script client libraries and the PDBs the native script baker writes to `NativeScripts/ClientSymbols-server/` into `ClientSymbols/NativeScripts/`, while every `PlatformBinaries/<target>/` payload of the script pack carries only the stripped library of its target. No process loads that directory and no update channel serves it. Keep it with the server package of the same build: a stripped client reports `<module>+0x<offset>` frames and a `Modules:` table of build ids, which only these files resolve.

Both the bundled runtime library in client packages and the runtime libraries staged for server-side binary updates go through the same package-time patching as ordinary executables: embedded resources, internal config, and packaged mark are written by `package.py`. Every variant of a client receives the same internal config. The embedded-resource zip is produced with pinned entry timestamps and permissions (`make_embedded_pack`), so the bundled-client copy of a runtime and the matching `<Common.PlatformBinariesPath>/<target>/<output_name><ext>` payload remain byte-identical across separate Server/Client package runs.

Client `.fores` bases are written from sorted normalized paths with no serialized timestamps. The packager validates the catalog and streams every decoded payload through exact-length and content-hash checks before accepting a resource archive. `Embedded` remains an in-memory ZIP with deterministic metadata and a CRC/readback check before it is patched into the executable. A corrupt artifact therefore fails packaging before it becomes an updater source. [test_package_resource_pack.py](../../../../BuildTools/tests/test_package_resource_pack.py) and [test_package_zip_helpers.py](../../../../BuildTools/tests/test_package_zip_helpers.py) cover the two formats.

Packaging may delegate deterministic resource-archive reuse to the project-owned helper named by `FO_RESOURCE_ARCHIVE_CACHE_HELPER`. The helper receives `restore`, `store`, and `release` operations under a content-and-compression key; a miss or explicitly unavailable optional cache falls back to local creation. A restored `.fores` still passes payload validation, so caching cannot weaken updater integrity checks.

The internal config patch area has a fixed Engine-owned capacity of 40000 bytes;
embedding projects cannot resize it. `package.py` discovers the reserved size
from the generated binary markers before writing bootstrap config data.

Naming convention from `build_runtime_update_target_name` in `BuildTools/package.py`:
- `Windows-win64`, `Linux-x64`, `Linux-arm64`, `macOS-arm64`, `Android-arm64`, etc.
- Profiling variants get the `_Profiling` suffix in the staged file name.
- Binary outputs tagged by `FO_BINARY_OUTPUT_POSTFIX` (e.g. `Client-Linux-x64-Steam`, `Client-Windows-win64-Steam`) are staged under the same `PlatformBinaries/<target>/` directory as the default variant, but `package_all_client_runtime_update_payloads` appends `_<postfix>` to every staged payload name (`<runtime-name>_Steam.so`, `<runtime-name>_Headless_Steam.so`, etc.) so variants do not clobber each other. `extract_binary_entry_postfix` strips either the packager order (`-Profiling_X-Debug`) or the actual CMake multi-config name (`-Debug_Profiling_X`), as well as the named release and sanitizer configurations, before reading an optional postfix. Unrelated or malformed `Client-*` directories are skipped instead of aborting an otherwise valid package. The matching package declaration must put the same value on that `BINARY` entry with `POSTFIX <value>`; there is no package-wide fallback from `FO_BINARY_OUTPUT_POSTFIX`. The client-side packager mirrors the suffix in `bin_out_name`, so the patched `PACKAGED_BUILD_NAME` lines up with the server-side payload name used by `Updater.cpp::remap_runtime_name` (`runtime_server_prefix = _settings->GetPackagedRuntimeName()`). `win32-win7` and `win64-win7` normalize to updater targets `Windows-win32` and `Windows-win64`; an explicit postfix is what keeps a legacy payload distinct from the regular build.

## Embedding-project practices

Treat updater configuration as a measured release decision, not a set of values
to copy from another game. Keep `Network.UpdateFileMaxPortionSize` and
`ServerNetwork.UpdateFilesInMemory` explicit in each deployment profile. Measure
transfer throughput, peak resident memory, concurrent update load, disk latency,
and reconnect behavior before changing either value. A production profile may
choose an in-memory payload while development and staging remain disk-backed, but
the release record must state which path was exercised.

Keep portable and installed clients as separate acceptance lanes. An installed
lane must cover the first native update, selector persistence, next-launch loading,
corrupt and stale selector fallback, and a second update while the current runtime
is locked. A portable lane must prove that no selector is read or written and that
the sibling runtime remains self-contained. Settings present in a project config
are not evidence that these paths work; executable package and updater tests are.

Variant identity must remain aligned across the package declaration, generated
binary name, `POSTFIX`, `PACKAGED_BUILD_NAME`, server payload name, and client-side
runtime remapping. Exercise every distributed postfix independently and verify
that packaging one variant cannot overwrite another. Keep Web, Android, and iOS
store or manual replacement workflows separate from the Windows, Linux, and
macOS native-module self-update lane.

Project-owned release tests should cover at least:

- an outdated runtime reaching promotion, exit, and a new process that enters the game by itself;
- resource and native-binary corruption, a missing resource pack, and a server missing the requested platform payload;
- interrupted transfer resume, stale staging recovery, repeated outdated launches, and an invalid installed selector;
- distinct postfix variants, and client symbols resolving a stripped client's report when the server package keeps them;
- with descriptor signing enabled, a valid release, a rollback below the persisted release, a wrong key or target, and host rejection of a tampered staged runtime;
- with external sources or fast UDP enabled, a failing source or mirror falling back to the game channel;
- the exact package profiles and server payload directories used for release, not only a development build tree.

The [internal external-project evidence ledger](https://github.com/cvet/fonline/blob/master/Docs/generated/external-project-evidence/index.md)
records which of these practices are observed in maintained embedding projects.
That evidence is comparative and non-normative: this page and Engine source remain
the reusable contract.

### Signing and trust boundary

A downloaded native runtime is executable code. Transport encryption, descriptor
hashes, and atomic promotion detect transfer damage and support recovery; they do
not establish publisher identity. With `Network.UpdateManifestSignatureRequired`,
the Engine also authenticates the update catalog: the Ed25519 envelope binds every
advertised file's size, hashes, and SHA-256 to a trusted key, the persisted release
floor rejects older releases, and a host built with the matching trust root applies
the same check before it promotes a staged runtime. That proves the catalog's origin
to the client, not the binaries' publisher to the operating system. The embedding
project owns authenticated distribution, code signing, timestamping, key protection
(including the descriptor signing key), revocation, and incident response. Follow [Security and Secrets](../../how-to/release/security-and-secrets.md)
and [Packaging and Release](../../how-to/release/packaging.md) for that boundary.

Sign the final patched host and runtime artifacts before archive or installer
creation. Verify signatures and timestamps after signing, then bind descriptor
hashes to those exact bytes. Acceptance must start a packaged server and prove
that its `PlatformBinaries/<target>/` payload is byte-for-byte the artifact that
was approved. Never sign one file and serve a later repackaged or config-patched
copy under the same release identity.

Rotate descriptor keys in stages. First ship settings, and a host compiled with
pins, that trust both the old and the new key id. Sign with the new key only after
no base client that trusts only the old key remains in use. Host pins change only
with a full client package, because the updater never replaces the host. Raise
`ServerNetwork.UpdateManifestReleaseSequence` for every published release.

### Release acceptance matrix

| Lane | Required evidence |
|------|-------------------|
| Native portable client | sibling runtime load, resource update, native update, restart, next-launch execution, resume, rollback/staging recovery |
| Native installed client | read-only install, writable resource overlay, selector validation and persistence, native update, corrupt-selector fallback, second update |
| Variant/postfix | unique packaged and server-staged names, matching runtime remap, no cross-variant clobber |
| Client symbols | no PDB or ELF symbol table in client packages and server payloads, `ClientSymbols/` matching each shipped binary and the client assembly, a report from a stripped client resolved by `symbolize_stack.py`, signature verification after final patching |
| Web / Android / iOS | resource update where supported, explicit unsupported-native-update result, store/manual replacement instructions |
| Packaged server | exact release profile, complete resource list, every supported target payload, memory/disk mode, missing-payload failure |
| Signed descriptors | valid release accepted, rollback below the persisted release rejected, unknown key and wrong target rejected, tampered staged runtime discarded by the host, trust state kept in the writable root |
| External sources / fast UDP | verified external download, provider failure falling back without repeated timeouts, advisory feedback warning, completed fast transfer, fast fallback resuming over the game channel, a lost connection during an external or UDP transfer, mirror-disabled warnings |
| Compatibility break | updater generation and runtime ABI rejection text, full-client reinstall path, rollback and support instructions |

## Lifecycle

```text
<client-host> main
    ├── ResolveRequestedClientRuntime(args)              # Path + CompatibilityVersion + ExplicitPath
    │
    ├── RunClientFromLibrary(args, requested, marker)    # CASE 2: bundled runtime exists
    │     ├── ApplyStagedBinaryUpdate(requested.Path)    # promote <requested>-staging (no-op when missing)
    │     │     (a host built with FO_UPDATE_MANIFEST_SIGNATURE_REQUIRED verifies `.auth` first)
    │     ├── platform::load_pinned_module + FO_QueryClientRuntimeExports
    │     ├── Validate exports + metadata
    │     ├── exports.Run(argc, argv, &result)           # DLL drives RunClientRuntime:
    │     │     ├── single Updater (UI) connects to the server. The connect result picks the mode:
    │     │     │     ├── Success         → resources mode → sync ClientResources, finish ResourcesReady
    │     │     │     └── CompatibilityOutdated:
    │     │     │             ├── if !CanSelfUpdate    → finish PlatformUnsupported, caller shows store msg
    │     │     │             └── else                  → binaries mode → write ClientBinaries to
    │     │     │                                          `<live>-staging` (+ `.auth` when signed), try immediate promote, or verify `<live>`,
    │     │     │                                          finish BinariesStaged
    │     │     ├── Both modes verify the InitData descriptor first; an invalid one finishes Failed
    │     │     ├── On BinariesStaged: publish the runtime, start a new process (or hold the restart prompt),
    │     │     │     set ResultKind = ReloadRequested, RequestedRuntimePath
    │     │     ├── On SettingsRestartRequired: start a new process (or hold the prompt), no reload request
    │     │     ├── On any other non-success result: ShowUpdaterFailure(result, shortage) and quit
    │     │     └── DLL tears down its App and global data; the module stays loaded
    │     └── If ResultKind == ReloadRequested: PromoteStagedReloadForRestart
    │           └── ApplyStagedBinaryUpdate(requested path), then exit
    │
    └── If the DLL is missing or was rejected (CASE 1):
          if the requested compatibility version is not the host's: return false
          RunEmbeddedClient(args)                        # the same run in the host module
          (same single-Updater flow as the DLL; host module's App.reset() runs after
           ReloadRequested before the host promotes the runtime and exits)
          if ResultKind == ReloadRequested → promote staged runtime, then exit
```

A single `Updater` instance handles both gameplay-resources and native-binaries syncs.
It picks the mode internally based on the server's compatibility verdict on connect — no
per-stage construction, no caller-side mode parameter, no separate "BinaryUpdater" type or
headless variant. The splash UI (`Application::MainWindow`) is shared throughout, so the
user always sees indication of what is happening. The terminal state is exposed via
`Updater::GetResult()` returning `UpdaterResult` (see header).

`UpdaterResult::ConnectionFailed` distinguishes an unreachable or restarting server from a client self-update defect. An initial connect failure ends in this state, and so does a disconnect while files remain in flight once the reconnect attempts are used up. A disconnect during an external or UDP transfer does not stop that transfer. `ShowUpdaterFailure` always logs the terminal result and gives the player offline/restart guidance, while `IsUpdaterFailureReportable()` suppresses a crash report so a routine server outage does not generate one report per client. Other updater failures remain reportable; `MetadataMismatch`, for example, indicates a deployment defect even though its player guidance also says to retry later.

`UpdaterResult::NotEnoughDiskSpace` means that the volume cannot hold the update while the installed client is sound. The updater ends with it when the space check before a patch append or a whole-file download fails, and when a directory, temporary file, patch or promotion fails and either the system reports a full volume or less than the needed amount plus 1 MiB is free. A write that fails for another reason stays `Failed`. `Updater::GetDiskShortage()` carries the directory, the required bytes and the available bytes. The required amount covers every file still to come: whole packs bound the files whose patches are not planned yet, so the player frees space once. The message box asks for space and never for a reinstall, and `IsUpdaterFailureReportable()` keeps the result out of the crash reporter. Confirmed bytes stay on disk for the next launch.

Before starting the first transfer, the client checks how many bytes must fit together. A local base, patch, partial download or replaceable file can change the eventual cost. The client keeps the per-write checks and uses whole packs as an upper bound only when reporting how much room to make for unplanned patches. With a reliable measurement it subtracts the available bytes first, then rounds the missing amount up to whole MiB. Without one it asks for the total required space.

To translate the updater before the normal packs are available, bake an `Updater` text collection into `Embedded` with the `Text` baker and include `Updater` in `Baking.ClientTextCollections`. The keys are:

| Where | Keys |
|-------|------|
| Update screen | `CheckLocalFiles`, `CheckUpdates`, `ConnectToServer`, `ConnectionEstablished`, `ConnectionFailure`, `CantConnectToServer`, `Reconnecting` (`{attempt}`, `{total}`), `WaitingForAnotherClient`, `FilesystemError`, `UpdateDescriptorError`, `MirrorDownload`, `MirrorFallback`, `FastDownload`, `FastFallback`, `MegabytesUnit`, `RestartRequired` |
| Final message box | `UpdateFailed`, `UpdaterOutdated`, `ServerMissingNativeUpdate` (`{target}`), `UpdateFromStore`, `ReloadPage` (Web), `MetadataMismatch`, `ServerUnavailable`, `NotEnoughDiskSpace` |
| Disk space message box | `FreeDiskSpace` (additional space), `RequiredDiskSpace` (total space), both with `{mb}` and `{volume}` |

The address of a full client package belongs to the project, so put it into its texts. The update screen draws with the embedded font alone: a line whose letters it lacks appears in English there, while message boxes use system fonts and always show the translation. The runtime reads `Embedded.Updater.<Client.Language>.fotxt-bin` from the executable. If the language or key is absent, or the host has no client settings yet, the built-in English message remains available.

The same message covers a full volume outside the updater. `ClientFrame` catches `DiskSpaceException`, which restoring the managed runtime, the managed assemblies or the native script library throws while the client is created, and quits without a crash report. The runtime host shows it when promoting the staged runtime or writing the bootstrap file fails for lack of space.

`CanSelfUpdateNativeModules(GetCurrentUpdatePlatform())` decides whether the binary
self-update step is even attempted: Windows / Linux / macOS are eligible; Web / iOS / Android
currently require manual client updates because the platform either bundles the runtime
inside an APK (Android), forbids dlopen of arbitrary code (iOS), or has no comparable
mechanism (Web). On those platforms the resource updater detects compat outdated and the
host shows a "Client outdated, please update via your app store" message, or "Client outdated,
please reload the page" on Web, before quitting, instead of looping back to the game which
would only reject the connection again. A client with a statically linked native script
library also counts as compat outdated when the library comes from another bake than the
server metadata version in the handshake answer.

## Validation

| Symptom | First signal |
|---------|--------------|
| Host can't find runtime, no fallback possible, or resource repair cannot complete | client message box `Client update failed. Please install the latest full client package.` |
| Server is down, restarting, or unreachable | message box `Can't connect to the server. It may be offline or restarting, please try again later.`, log `Client updater: connection failed` followed by terminal result `ConnectionFailed`; deliberately no crash report |
| Connection drops in the middle of an update | update screen `Connection lost, reconnecting (attempt N of 5)`, log `Client updater: connection lost, reconnecting in N ms`; the run continues by itself or ends with `ConnectionFailed` |
| The volume has no room for the update or for the unpacked script runtime | message box `Not enough disk space (C:). Free up another N MB and start the game again.`, log `Client updater: not enough disk space` followed by terminal result `NotEnoughDiskSpace`, or `Client runtime: can't start, DiskSpaceException`; deliberately no crash report |
| Updater protocol mismatch | server log `Connected client X has outdated updater version Y`; client message box `Client updater is incompatible with this server. Please install the latest full client package.` |
| Gameplay version mismatch on a self-update platform | the connect answer is `CompatibilityOutdated`; the updater switches to native binary mode, stages and publishes the current module, starts a new process, and returns `ReloadRequested`; the host exits |
| Gameplay version mismatch on Web / iOS / Android | message box `Client outdated, please update via your app store` (Web: `Client outdated, please reload the page`), then quit (no in-process self-update on these platforms); a static native script library from another bake logs `Linked native script library comes from another bake than the server metadata` first |
| Wrong file index / offset / hash | server log `Wrong file index N, from host '...'` / `Wrong update file offset O, file index N, client host '...'` (both warnings; the second also covers a hash or range mismatch), client gets disconnected |
| Client data does not match server data | server log `Connected client X runs metadata version A while the server runs B`; updater log names the local version, server version, and resource directory. Find which directory came from a different bake |
| Server distributes resources it does not run | server startup fails with `Distributed client resources were baked apart from the server resources`, naming both resource directories and versions |
| Resources predate the current metadata format | metadata-header startup failure: `does not start with the metadata file marker`, `file version does not match the engine`, or `carries no version`; run a full rebake |
| Server has no native update for this target | message box `Server doesn't provide a native client update for binary target <target>` |
| Descriptor length rejected | client log `Rejected invalid content update descriptor length: ...`: the declared descriptor exceeds 64 MiB + 256 bytes or the received message; the updater ends with `Failed` |
| Signed descriptor invalid, untrusted, or for another target | client log `Invalid content update descriptor: <reason>`, for example `Unknown content update descriptor signing key`, `Invalid content update descriptor signature`, or `Content update descriptor binary target mismatch`; the updater ends with `Failed` before using any entry. Compare the client's trusted keys with the server signing key |
| Signed release below the trust floor | `Content update descriptor release sequence is below the trusted minimum`, or `Content update release sequence was rolled back or could not be persisted` for the persisted floor or an unwritable `UpdaterTrust/`; raise `ServerNetwork.UpdateManifestReleaseSequence` or repair the writable root |
| Packaged server fails to start with signing enabled | `UpdaterException` while loading the catalog: the signing key is missing or malformed, the release sequence is not positive, a trusted entry is invalid, or the signing key is absent from `Network.UpdateManifestTrustedPublicKeys` |
| Host discards a staged runtime | host log `Client runtime: staged DLL authorization rejected for <path>`, then `discarded unauthorized staged DLL ...`; check `<live>-staging.auth`, the host's compiled key ids and minimum, the descriptor target, and the staged DLL's name, size, and SHA-256. A host compiled with the check facing a runtime that writes no sidecar repeats the download on every launch |
| External source fails | client log `External updater failed for '<file>' from provider '<p>' source '<k>': <reason>`; that provider's remaining sources are skipped for the session and the file continues over UDP or the game channel. Server log `Content update source ... reached <n>/<m> distinct-client failures` is advisory; `Game.OnContentUpdateSourceDegraded` reports the same fact to scripts |
| Fast UDP falls back or never starts | client log `Fast updater failed for ...` or `Fast updater failed to start for ...`, then a `GetUpdateFile` transfer; server log `Fast updater UDP mirror is disabled because ...` or `Fast updater is disabled because chunk size ...` |
| Stale staging file | `<live>-staging` survived a previous failed swap; the next client-host startup promotes it via `ApplyStagedBinaryUpdate` before loading the runtime |
| Linux host logs `LoadModule failed for <path>` for a present, valid runtime `.so`, then `trying embedded fallback` on every launch | `dlopen` rejected the module. Two engine build rules must hold (see "Linux module isolation" above): the module is linked with `-Wl,-Bsymbolic` (`AddSharedApplication`), and no vendored code forces initial-exec TLS on Linux — an IE-model TLS relocation fails `dlopen` with `cannot allocate memory in static TLS block` (diagnose with a standalone `dlopen` of the `.so`, e.g. via `python3 -c "import ctypes; ctypes.CDLL('./<runtime>.so')"`). A silently-engaged embedded fallback makes a native self-update loop: the downloaded `.so` is promoted on disk but never executed |
| Self-update downloads and then waits on the update screen | The client could not restart itself; `Client relaunch:` or `Client runtime: failed to ...` in its log names the reason. Close it and start it again. A runtime older than the automatic restart always waits here. A host of another runtime ABI cannot load the new module and requires the latest full client package |
| Client stack trace shows `<module>+0x<offset>` and `Assembly!0x<token>+IL_0x<offset>` frames followed by a `Modules:` table | Expected for a stripped client: it carries no symbols, and its message box shows the error alone. Resolve the report with the server package of the same build: `python BuildTools/symbolize_stack.py <log> --symbols <server-package>/ClientSymbols`. An Engine module the tool reports without symbols belongs to another build; system libraries stay unresolved |

Local validation steps:

1. Build the embedding project's generated unit-test target and run it. [Tests/Test_ClientRuntimeApi.cpp](../../../../Source/Tests/Test_ClientRuntimeApi.cpp) exercises the ABI surface, the restart ticket and limit, runtime publication, plus installed-runtime selector round-trip, validation, live selection, staged recovery, and fallback; [Tests/Test_ClientUpdater.cpp](../../../../Source/Tests/Test_ClientUpdater.cpp) covers splash layout, an offline or silent server, the directory lock, backup recovery, and selector publication; [Tests/Test_ClientServerIntegration.cpp](../../../../Source/Tests/Test_ClientServerIntegration.cpp) runs updates against a live server; [Tests/Test_UpdaterBackend.cpp](../../../../Source/Tests/Test_UpdaterBackend.cpp) covers the descriptor format and platform-specific packs; [Tests/Test_ContentUpdater.cpp](../../../../Source/Tests/Test_ContentUpdater.cpp) covers SHA-256, manifest round trips and malformed input, signed descriptors and rollback state, staged authorization, report tickets, source limits, datagrams, the fast client and mirror, and backend storage, snapshots, leases, sources, and feedback; [Tests/Test_ContentUpdateTransport.cpp](../../../../Source/Tests/Test_ContentUpdateTransport.cpp) covers the transport registry, download lifecycle, declined and unknown transports, and exception containment; [Tests/Test_DiskFileSystem.cpp](../../../../Source/Tests/Test_DiskFileSystem.cpp) covers `fs::hash_file` parity with `fs::hash_data` and `fs::make_writable_path`; [Tests/Test_Platform.cpp](../../../../Source/Tests/Test_Platform.cpp) covers `platform::get_user_data_base`; [Tests/Test_Settings.cpp](../../../../Source/Tests/Test_Settings.cpp) covers `UpdateFilesInMemory` sub-config inheritance and the read-only `Common.UserWritablePath`; application-config tests cover CLI/marker resolution, early log/config placement, and fail-safe directory creation.
2. Build the generated client-host target; on native host/runtime platforms its dependency also builds the generated client-runtime target. Confirm the client output directory contains the host plus the host-derived runtime alias (`<client-host>.exe` + `<client-host>.dll` on Windows, `<client-host>` + `<client-host>.so` on Linux). Build the runtime target explicitly when validating it in isolation.
3. Launch `<client-host>` with the bundled runtime present → normal startup (Case 2 happy path: load DLL, resource updater finishes, game starts).
4. Launch `<client-host> --ClientLibPath <path>` with a valid alternate runtime → host routes through the loaded library.
5. Launch `<client-host> --ClientLibPath <path> --ClientLibCompatibilityVersion <other>` and remove the runtime → host fails (no fallback).
6. Point `--ClientLibPath` to an invalid path, no `--ClientLibCompatibilityVersion` → host falls back to embedded client (Case 1).
7. Build one project-owned packaged-server profile and confirm `<Common.PlatformBinariesPath>/<target>/<name><ext>` (default `PlatformBinaries/`, sibling of the resources dir in the package layout) contains the per-target runtime libraries and that `<Common.ResourcesPath>/Client/` contains the `.fores` bases.
8. Interrupt a client mid-download (kill the network) and restore the network within the reconnect attempts — the same run connects again and the next `GetUpdateFile` resumes from the temp-file size, no full re-download. A partial `.fores` whose prefix no longer matches the advertised base header restarts from zero instead.
9. Force a Case 2 → restart: package a client against an older `FO_COMPATIBILITY_VERSION`, point it at a server with a newer one, run. The update screen should show the native download. The client renames `<live>-staging` over `<live>`, exits without loading it, and a fresh process must load the promoted runtime and reach the game without the user. With `--Network.ForceCompatibilityVersion <other>` the update never takes: the client must stop at the restart prompt after three restarts.
10. Crash recovery: kill the host while the binary updater UI is mid-download. Restart `<client-host>`. `ApplyStagedBinaryUpdate` runs at the start of `RunClientFromLibrary`; if `<live>-staging` is fully written it gets promoted, otherwise the runtime's resume logic completes the download in a normal updater session.
11. Installed-layout smoke: place an `INSTALLED` marker next to the client executable (or build the Windows `Wix` package) and launch without a writable-path CLI override. The resolved writable root should be the per-OS user-data directory plus `FO_NICE_NAME`; cache/log/resource-overlay writes should go there, while install-dir resources remain read-only inputs. Force both a resource-pack update and a native update and let the client restart: the host should log `selected runtime ... from bootstrap ...`, load the writable-root runtime directly, and gameplay must read the updated writable pack rather than its frozen install-dir counterpart. Delete or corrupt the selector and confirm the host safely falls back to the install-dir runtime.
12. Fast UDP: set `Network.FastUpdateEnabled = True`, `ServerNetwork.FastUpdateServerEnabled = True`, a positive `ServerNetwork.FastUpdateBindPort`, and a matching `ServerNetwork.FastUpdateEndpoints` entry. The server logs `Fast updater UDP mirror started on ...`, and the client logs `Fast updater started for ...` and `Fast updater completed for ...`. Block the port mid-transfer and confirm `Fast updater failed for ...`, followed by a `GetUpdateFile` transfer that finishes with valid hashes.
13. Staged-runtime authorization: build the host with `FO_UPDATE_MANIFEST_SIGNATURE_REQUIRED=1` and a trust root matching the settings, enable `Network.UpdateManifestSignatureRequired`, and keep the live runtime locked so that the host performs the promotion. Confirm that `<live>-staging.auth` holds the signed descriptor and that promotion consumes it. In isolated copies, alter the descriptor, target, key id, release floor, or staged DLL bytes and confirm that the host logs `staged DLL authorization rejected` and keeps the live runtime.
14. External transport: register a test transport through `SetupContentUpdateTransportsHook`, publish a source from `Game.OnContentUpdateCatalogReady`, and confirm `External updater completed for ...`. Make the transport fail or deliver corrupt bytes and confirm that the provider is skipped for the rest of the session while the file arrives over another route.

## Complete configuration updates

Before initialization, a packaged client reads its selected `.fomain-client`
from `Metadata`. Package `--config` selects the matching engine/bootstrap-only `.fomain-embedded-client` for native embedding.
Each archive retains target metadata/sidecars and one config. Server packages
separate `.fomain-server` startup resources from `.fomain-client` distribution.
[Configuration and data sources](../../reference/settings/configuration-and-data-sources.md#downloaded-client-configuration)
owns the file, precedence and validation contract.

After resource/metadata verification, `Updater::FinishResourcesUpdate` compares
the downloaded file with the retained resource text. Unchanged text proceeds
without parsing it again. A changed profile is applied once to a clean candidate;
`ApplyAppSettingsOverrides` restores local preferences, captured CLI operations
and auto settings in the normal startup order. A saved option that the new profile
does not accept and a retired or read-only name on the command line are
[skipped with a warning](../../reference/settings/configuration-and-data-sources.md#read-only-and-retired-names)
and do not fail the update. If the profile selects another
cache location without preferences, the current ones stay in effect and
`PreserveLocalConfig` copies them there.

`GlobalSettings::HasEngineSettingsChanges` compares typed Engine fields and
resource-pack declarations. A difference returns `UpdaterResult::SettingsRestartRequired`:
the client starts a new process or holds the restart prompt, and headless clients exit. Persistent writes
are flushed before that exit. Native modules are not promoted and this successful
configuration transition is not a crash.

With equal Engine settings, `ApplyGameSettings` replaces only custom/game values,
removes absent values, advances the custom-settings generation and retains the
new resource text. Existing native settings storage stays untouched. The updater
returns `ResourcesReady`; persistent writes are flushed and Web waits for that
flush before ClientEngine constructs against refreshed game settings in the same process. Comments, line order and equivalent native literals
do not force a restart. CLI values retain priority over preferences and resources.

Captured replay arguments own their strings, preserve repeated/append operations
and survive original argv lifetime. Explicit native startup overrides are retained
without invoking project initialization hooks again. Services already initialized
by those hooks keep their current instances; game settings used by the later
engine see the refreshed snapshot. Rebuild and repackage matching native clients
and runtime libraries, then qualify game-only and native-change paths on every
shipped platform. No new wire, metadata or resource format is introduced.

Only the live updater transition knows the previous cache path; a manual offline
resource replacement still needs an explicit preference move. Absolute installed
resource paths keep writable overlays under `<UserWritablePath>/Resources`.

A profile carries the native compatibility version of its bake in the first line.
Rebuild all native roles and rebake together, and deploy the new native runtime with
these resources; platforms without native self-update need a replacement bundle.

The optional standalone-client bootstrap checks the profile's native compatibility
comment before parsing settings. A native-first update can therefore restart on
its embedded fallback while older resource settings await synchronization. Server
bootstrap reads its base packs and cannot select a client writable replacement.

Embedded game clients use the common client distribution for interthread connections, including its managed runtime pack. Their handshake requests the common update descriptor; ordinary network game clients and every updater connection retain the platform-specific descriptor. Resource hashes are checked against the selected descriptor in both cases.

## See Also

- [Packaging and Release](../../how-to/release/packaging.md) for release payload, signing, compatibility, rollout, and rollback gates.
- [Build Workflow](../../how-to/build/) for reusable build and package entry points.
- [Engine Architecture](../architecture/) for engine, application, and build ownership.
- [Native, AngelScript, and Managed Debugging](../../troubleshooting/debugging.md) for debugger setup; the host vs runtime split affects which binary the debugger should attach to.
- The embedding project's release documentation for product-specific package profiles and alternative distribution channels.
