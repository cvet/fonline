---
permalink: /Examples/MinimalProject/README.html
locale: en
document_id: minimal-project-readme
---

# FOnline Minimal Project

This example starts a server, calls a native method from AngelScript and
shuts down. It has no client session, map or player. Follow the call through
the project files to see where a problem can arise.

| File | What to check |
|---|---|
| `CMakeLists.txt` | Selects AngelScript, adds the server extension and passes a compile definition through an `INTERFACE` dependency. |
| `CMakePresets.json` | Selects the compiler and output directory for each host. |
| `FOnlineStarter.fomain` | Lists resource packs and overrides the server settings for `StarterSmoke`. |
| `StarterServerExtension.cpp` | Exports `Game.NativeStarterValue()` and installs a visibility rule in `ServerInitHook`. |
| `Scripts/Starter.fos` | Calls the method on startup, logs its return value and requests shutdown. Also declares a remote call in each direction. |
| `validate.py` | Configures and builds the smoke target for this host. |
| `run_starter_smoke.py` | Runs the server and checks its log and both sets of baked metadata. |

## Automated smoke

Run from the **example root** next to `CMakeLists.txt`.
In an Engine checkout, [create the local link](../../Docs/en/tutorials/first-project.md#run-the-starter)
first. A standalone game project needs its `Engine/` submodule initialized.

**Windows x64**

```powershell
py -3 validate.py
```

**Linux x64**

```bash
python3 validate.py
```

The local validator builds the headless server and baker, bakes resources and
runs `RunStarterSmoke`. Run this check locally. The Engine validation workflow skips it.
Require exit code zero, a successful metadata check and all three server markers.

```text
starter_native_extension_value=42
starter_server_started
starter_smoke_passed
```

If a check fails, work through these stages in order.

1. **Compilation.** The `SERVER` source requires `FO_STARTER_PROJECT_DEPENDENCY=1`.
   Check the `INTERFACE` dependency in `FO_SERVER_LIBS` if it is missing. This
   list is specific to the pinned revision. Review it on upgrade because
   `BuildTools/cmake/ProjectInterface.json` does not guarantee it.
2. **Binding and execution.** The `42` in the log comes from AngelScript
   calling the generated binding for the C++ `ExportMethod`. A successful
   build alone cannot confirm the return value. The runner gives the server
   60 seconds to exit and checks its exit code and all three markers.
3. **Remote calls.** The runner compares `Metadata.fometa-server` with
   `Metadata.fometa-client`. Each must contain matching declarations for
   `script.remote-call.server.StarterPing` and `script.remote-call.client.StarterNotice`.
   This checks the baked signatures. To exercise a connection, continue
   with [MinimalMultiplayer](../MinimalMultiplayer/README.md).

## Settings and local channel key

An unpackaged server starts from zero-valued settings: the defaults declared in `Settings.inc` are not applied, so `FOnlineStarter.fomain` authors what the run needs. `Server.FrameTimePeriodUs` and `ServerNetwork.PingPeriodMs` have no valid zero value. `ServerNetwork.ChannelSecretKey` is required because every connection runs the secure channel, in-process ones included, even in the `StarterSmoke` sub-config with `ServerNetwork.DisableNetworking = True`.

The `ProvisionStarterChannelKey` target, which `BakeResources` depends on, runs `Engine/BuildTools/secure_channel_key.py ensure-pair` and keeps a throwaway pair, `Workspace/StarterChannel.key` and `Workspace/StarterChannel.pub`, in the ignored `Workspace/` directory. The config reads the secret at run time through `$TARGET_FILE{Workspace/StarterChannel.key}`. This is a local test identity, never a production key. `run_starter_smoke.py` stops with an instruction when the key is missing.

## Deliberate limits

The starter does not enable the `Config` baker because distributable configuration requires a complete explicit settings set. The script pack takes its input from `Scripts/`. Client modules in `CoreScripts` depend on game settings, enums and generated GUI symbols. You can start the server without them.

## Manual project checkout

For a separate project, copy the example sources and add the pinned
FOnline checkout at `Engine/`. Omit the local link, build outputs and
`Workspace/`. If you add a Git submodule, account for the example's
`/Engine/` ignore rule. The Engine itself vendors its dependencies.

Run `validate.py` as above or use the matching preset pair from the project root.
The Windows preset leaves the Visual Studio version to CMake.

```powershell
cmake --preset windows
cmake --build --preset windows-smoke
```

```bash
cmake --preset linux
cmake --build --preset linux-smoke
```

The build preset runs `RunStarterSmoke` in Release. To debug only the server
after a successful build, use `Build/windows` or `Build/linux` as the working
directory. Pass these arguments to `FOSTART_ServerHeadless`, replacing
`<project-root>` with the absolute path to the example.

```text
-ApplyConfig <project-root>/FOnlineStarter.fomain -ApplySubConfig StarterSmoke
```

When you rename the project, update `FO_DEV_NAME`, `FO_NICE_NAME`,
`FO_MAIN_CONFIG`, the `.fomain` filename and any application or package
identifiers together. See [First FOnline Headless Project](../../Docs/en/tutorials/first-project.md)
for a smaller first change.
