---
permalink: /Examples/MinimalProject/README.html
locale: en
document_id: minimal-project-readme
---

# FOnline Minimal Project

This is the engine-owned executable starter and opt-in validation project. It is intentionally small enough to explain completely:

- `CMakeLists.txt` composes FOnline through the public stage helpers and routes
  one server-only `INTERFACE` dependency through the current revision-pinned
  `FO_SERVER_LIBS` integration list, and provisions the throwaway local channel key before every bake;
- `CMakePresets.json` provides standalone Windows x64 and Linux GCC configure/smoke presets;
- `FOnlineStarter.fomain` defines one smoke sub-config, the minimum reusable resource packs, and the settings an unpackaged server needs from a zero start (map grid types and the channel key);
- `Scripts/Starter.fos` subscribes to the server start event and declares one remote call in each direction;
- `StarterServerExtension.cpp` demonstrates a server-scoped native script export and an optional engine hook;
- `run_starter_smoke.py` enforces a timeout, native/script lifecycle markers, and paired baked remote-call metadata;
- `validate.py` selects the supported host preset and runs the complete configure/build/smoke route;
- `Engine/` is a submodule in a game-project checkout. Run in place inside the Engine repository, it must be a junction or symlink to the repository root; the example's `.gitignore` excludes it.

The project has no maps, critters, items, dialogs, GUI, authentication, or product policy. Those belong in later tutorials and public showcase repositories.

## Automated smoke

From the example root with `Engine/` initialized (inside the Engine repository, first link it with `New-Item -ItemType Junction -Path Engine -Target (Resolve-Path ..\..)` on Windows or `ln -s ../.. Engine` on Linux):

```bash
cd Examples/MinimalProject
python validate.py
```

The local validator configures/builds the headless server and baker, bakes resources, then runs `RunStarterSmoke`. The current required Engine workflow does not execute this route.

Success requires the server log to reach every marker and exit with code zero:

```text
starter_native_extension_value=42
starter_server_started
starter_smoke_passed
```

The native marker proves that a `SERVER` source was compiled into `ServerLib`, its `ExportMethod` declaration entered codegen, and baked AngelScript called the generated `Game.NativeStarterValue()` binding at runtime. The same translation unit requires `FO_STARTER_PROJECT_DEPENDENCY=1`, so compilation also proves that the server-role `INTERFACE` target propagated through `FO_SERVER_LIBS`. The `ServerInitHook` definition proves that code generation finds an optional engine hook and leaves out its empty stub; the hook registers the critter visibility rule. The self-contained runner also rejects a process that hangs for more than 60 seconds, exits without every marker, or produces inconsistent `Metadata.fometa-server` / `Metadata.fometa-client` contracts. The baked outputs must contain `script.remote-call.server.StarterPing` and `script.remote-call.client.StarterNotice`; this exercises the same `MetadataBaker` format consumed by the richer Engine-side `BuildTools/docs_metadata.py` catalog generator without making the standalone example depend on that documentation tool. The Windows x64 route was run successfully on 2026-07-31. These standalone build routes are opt-in local evidence; the current Engine validation workflow does not execute them.

`FO_SERVER_LIBS` is current revision-pinned integration state, not a helper declared by `BuildTools/cmake/ProjectInterface.json`. Re-audit it whenever the Engine pin changes.

## Settings and local channel key

An unpackaged server starts from zero-valued settings: the defaults declared in `Settings.inc` are not applied, so `FOnlineStarter.fomain` authors what the run needs. `Server.ProtoMapGridType` and `Server.MapInstanceGridType` have no valid zero value. `ServerNetwork.ChannelSecretKey` is required because every connection runs the secure channel, in-process ones included, even in the `StarterSmoke` sub-config with `ServerNetwork.DisableNetworking = True`.

The `ProvisionStarterChannelKey` target, which `BakeResources` depends on, runs `Engine/BuildTools/secure_channel_key.py ensure-pair` and keeps a throwaway pair, `Workspace/StarterChannel.key` and `Workspace/StarterChannel.pub`, in the ignored `Workspace/` directory. The config reads the secret at run time through `$TARGET_FILE{Workspace/StarterChannel.key}`. This is a local test identity, never a production key. `run_starter_smoke.py` stops with an instruction when the key is missing.

## Deliberate limits

The starter does not enable the `Config` baker because distributable configuration requires a complete explicit settings set. It also does not import all engine `CoreScripts`; client-facing core modules depend on project-owned settings, enums, and generated GUI symbols. These are integration contracts for later examples, not hidden starter prerequisites.

## Manual project checkout

To use the scaffold outside the engine validation wrapper, copy this directory as a new repository and add FOnline at `Engine/`. Configure from the project root with the platform/toolchain appropriate for that host, build `BakeResources` and `FOSTART_ServerHeadless`, then run the generated headless server with:

```text
-ApplyConfig <project-root>/FOnlineStarter.fomain -ApplySubConfig StarterSmoke
```

The Engine repository vendors its dependencies and has no `.gitmodules`, so an empty `git submodule status` inside `Engine/` is expected.

With `Engine/` initialized, the standalone preset route is:

```bash
# Debian/Ubuntu host prerequisites (first Linux run only)
Engine/BuildTools/prepare-workspace.sh linux-packages

# Cross-platform wrapper (Windows or Linux)
python validate.py

# Equivalent explicit commands
# Windows
cmake --preset windows
cmake --build --preset windows-smoke

# Linux
cmake --preset linux
cmake --build --preset linux-smoke
```

The repository workflows run the same Engine-owned Linux preparation command before validation, so their system package set stays aligned with the pinned revision rather than being duplicated in example YAML.

The Windows preset deliberately leaves generator selection to CMake, which chooses the newest installed Visual Studio; pinning `Visual Studio 17 2022` would reject otherwise compatible newer installations. The presets build only the headless server and baker required by `RunStarterSmoke`; project-specific client, mapper, editor, packaging, and deployment presets belong in later examples. Do not rename source/config identifiers one at a time. Change `FO_DEV_NAME`, `FO_NICE_NAME`, the `.fomain` filename, and any package/application identity together as one project-bootstrap operation.

The tested first lesson is
[First FOnline Headless Project](../../Docs/en/tutorials/first-project.md).
