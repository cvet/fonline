---
layout: default
title: First FOnline Headless Project
locale: en
document_id: legacy-tutorial-entry
permalink: /Docs/en/tutorials/first-project.html
---

# First FOnline Headless Project

Run an AngelScript callback that calls a C++ method, prints the result
and shuts down a server with an in-memory database. This step needs no
other game repository, network listener, client or map.

## Prerequisites

Use the [MinimalProject](../../../Examples/MinimalProject/README.md)
directory in a FOnline checkout. You need Git, CMake 3.22 or newer and
Python 3 (use 3.12 or newer for Engine BuildTools). The validator selects
one of two host presets.

| Host | Compiler and generator | Build preset |
|---|---|---|
| Windows x64 | Visual Studio with C++ tools, MSVC 14.44 or newer | `windows-smoke` |
| Linux x64 | GCC 13 or newer, Ninja Multi-Config | `linux-smoke` |

Check [workstation setup](../how-to/project/workstation-setup.md)
for host packages and version checks. The example uses AngelScript
and a native extension. Neither requires a .NET SDK or the Native C++ scripting backend.

## Run the starter

Begin at the **Engine repository root**. The project includes
`Engine/BuildTools/Init.cmake` relative to its own `CMakeLists.txt`.
Create a link back to the checkout once. Skip the link command if it
already resolves to the intended checkout. For a separate copy with an
initialized `Engine/` submodule, run only the last command from the project root.

**Windows x64** (PowerShell)

```powershell
Set-Location Examples\MinimalProject
New-Item -ItemType Junction -Path Engine -Target (Resolve-Path ..\..)
py -3 validate.py
```

**Linux x64**

```bash
cd Examples/MinimalProject
ln -s ../.. Engine
python3 validate.py
```

If CMake reports `include could not find requested file: Engine/BuildTools/Init.cmake`
then `Unknown CMake command "SetOption"`, check the link first.
`validate.py` configures `Build/windows` or `Build/linux` and builds
`RunStarterSmoke` in Release. The target depends on `BakeResources` and
`FOSTART_ServerHeadless`. The 60-second timeout applies only to the server run.

## Confirm success

Look for the following output and exit code 0.

```text
starter_project=FOnline Starter
starter_native_extension_value=42
starter_server_started
starter_smoke_passed
[starter-smoke] required lifecycle markers found
[starter-smoke] baked remote-call metadata verified
```

The server prints the first four lines. The runner requires the value
42 and both lifecycle markers. It then reads the server and client metadata
under `Build/<host>/Baking/Metadata` and matches the declarations of
`StarterPing` and `StarterNotice`. This last check needs no client process
and sends no network traffic.

## Read the complete project

Follow the value 42 through the example.

1. [`CMakeLists.txt`](../../../Examples/MinimalProject/CMakeLists.txt)
   registers `StarterServerExtension.cpp` for `SERVER`. The native source
   also checks that the `StarterProjectDependency` compile definition reached it.
2. [`StarterServerExtension.cpp`](../../../Examples/MinimalProject/StarterServerExtension.cpp)
   marks `Server_Game_NativeStarterValue` with `ExportMethod`. Code generation
   exposes it to the server script as `Game.NativeStarterValue()`. The same
   file defines the separate `ServerInitHook` visibility rule.
3. [`FOnlineStarter.fomain`](../../../Examples/MinimalProject/FOnlineStarter.fomain)
   feeds `Scripts` to the metadata and AngelScript bakers. The `StarterSmoke`
   sub-config disables networking and sets `Starter.ExitAfterStart = True`.
   The local channel key pair is provisioned in the example's ignored `Workspace/`.
4. [`Scripts/Starter.fos`](../../../Examples/MinimalProject/Scripts/Starter.fos)
   subscribes to `Game.OnStart` during module initialization. The callback
   logs the native result and calls `Game.RequestQuit(true)` in smoke mode.
5. [`run_starter_smoke.py`](../../../Examples/MinimalProject/run_starter_smoke.py)
   selects `StarterSmoke` and checks the process and both metadata files.

The starter omits the distribution `Config` baker, which requires an
explicit server/client settings set. It also leaves out the full
`CoreScripts` directory. Some client modules need project enums, settings
and generated GUI symbols.

## Make and observe a script change

In `Scripts/Starter.fos`, change only the string returned by `GetProjectName()`.
Run the last command again from the example root. Verify the new name
in `starter_project=...` yourself. The runner does not check this line,
so its success alone cannot tell you whether your edit reached the server.
Restore the string when finished.

## Troubleshooting

- `ConfigBakerException: Main config baking error`: a `Config` resource pack was added without a complete project configuration. Remove it for this milestone or initialize the complete settings contract before packaging.
- `Nothing was built in the module`: one generated runtime side became empty after preprocessing. Keep at least one valid common declaration or split the project modules according to their supported sides.
- Missing `WorldTime`, `GuiScreen`, or `GuiScreens` symbols: the full `CoreScripts` directory was imported without its project-owned metadata or generated GUI contracts.
- `[starter-smoke] server timed out`: inspect the preceding startup output. The script callback probably did not request shutdown, or initialization blocked before `Game.OnStart`.
- `[starter-smoke] missing Workspace/StarterChannel.key`: the server needs a secure-channel key even without networking. Run `validate.py` as shown for your OS or build `RunStarterSmoke` so the `ProvisionStarterChannelKey` target creates the throwaway pair.
- Missing lifecycle markers with exit code zero: treat the run as failed; `run_starter_smoke.py` rejects this case.

## Next steps

Continue with [First Playable Client](first-client.md),
[First Content Change](first-content.md), and
[First Automated Test](first-test.md). Use
[Getting Started](getting-started.md) for the wider documentation map,
[Embedding FOnline in a Game Project](../how-to/build/embedding-project.md) before turning
the scaffold into a separate repository, and
[Baking Pipeline](../explanation/content-pipeline/baking.md) before adding resource types.
