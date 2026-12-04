---
layout: default
title: First FOnline Headless Project
locale: en
document_id: legacy-tutorial-entry
permalink: /Docs/en/tutorials/first-project.html
---

# First FOnline Headless Project

This tutorial runs the engine-owned minimal project without another game repository. At the end, FOnline has configured and built a baker and headless server, baked an AngelScript module, started the server with an in-memory database, executed the project start callback, and shut down cleanly.

This is the first supported milestone, not a playable game. The starter deliberately has no client, map, critter, item, dialog, or GUI.

## Prerequisites

Use a standalone FOnline checkout with submodules initialized. The validation wrapper requires:

- Git;
- Python 3;
- CMake 3.22 or newer;
- a C++20 toolchain supported by the host platform;
- the platform prerequisites described in [Build Workflow](../how-to/build/).

The canonical scaffold is [Examples/MinimalProject](../../../Examples/MinimalProject/README.md). Do not use an embedding game's files to complete this tutorial.

## Run the starter

The example is written to live in a game repository that has Engine at `Engine/` beside its `CMakeLists.txt`. Run in place inside the Engine repository, it needs that path to point back at the repository root. Create the link once, then run the validator.

Windows x64, from the engine repository root:

```powershell
cd Examples\MinimalProject
New-Item -ItemType Junction -Path Engine -Target (Resolve-Path ..\..)
python validate.py
```

Linux x64, from the engine repository root:

```bash
cd Examples/MinimalProject
ln -s ../.. Engine
python3 validate.py
```

Without the link, configuration stops with `include could not find requested file: Engine/BuildTools/Init.cmake`, followed by `Unknown CMake command "SetOption"`. The validator selects the host preset, configures the project in `Build/<host>/`, and builds `RunStarterSmoke`. That target depends on the headless server and `BakeResources`, so it builds the server, bakes resources, and runs the `StarterSmoke` sub-config. The smoke runner has a 60-second timeout.

## Confirm success

Near the end of the output, the server must report:

```text
starter_project=FOnline Starter
starter_native_extension_value=42
starter_server_started
starter_smoke_passed
[starter-smoke] required lifecycle markers found
```

The command must exit with code zero. The native value proves that the server-scoped C++ source entered `ServerLib`, codegen generated its script binding, and baked AngelScript called it. The lifecycle markers prove that the module subscribed to `Game.OnStart` and ran after server initialization; a native process that merely started and stopped is not sufficient.

Generated files stay under the ignored `Build/` directory of the example:

- `Examples/MinimalProject/Build/windows/` is the Windows build/output tree;
- `Examples/MinimalProject/Build/linux/` is the Linux build/output tree.

## Read the complete project

The starter is small enough to inspect in one pass:

| File | Responsibility |
|---|---|
| `Examples/MinimalProject/CMakeLists.txt` | Composes the public FOnline CMake stages and defines `RunStarterSmoke` and `ProvisionStarterChannelKey`. |
| `Examples/MinimalProject/FOnlineStarter.fomain` | Declares the minimum runtime settings, resource packs, and deterministic smoke sub-config. |
| `Examples/MinimalProject/Scripts/Starter.fos` | Defines a project setting, subscribes to server start, logs lifecycle markers, and requests a successful smoke shutdown. |
| `Examples/MinimalProject/StarterServerExtension.cpp` | Demonstrates one server-scoped native script export and one optional engine hook. |
| `Examples/MinimalProject/run_starter_smoke.py` | Enforces timeout, process result, native/script lifecycle markers, and baked remote-call metadata. |

Two constraints are intentional:

1. The example does not enable the `Config` baker. That baker is for distributable runtime configuration and requires every engine setting to be initialized explicitly.
2. The example does not import all engine `CoreScripts`. Several client-facing core modules require project enums, settings, and generated GUI symbols. Add them only with the matching project contracts.

## Make and observe a script change

In `Examples/MinimalProject/Scripts/Starter.fos`, change the string returned by `GetProjectName()` while leaving the required smoke markers intact. Run the same validation command again.

The new value must appear in the `starter_project=...` line, followed by both required markers. This second run proves that the changed AngelScript source was copied and rebaked rather than served from stale workspace data.

## Troubleshooting

- `ConfigBakerException: Main config baking error`: a `Config` resource pack was added without a complete project configuration. Remove it for this milestone or initialize the complete settings contract before packaging.
- `Nothing was built in the module`: one generated runtime side became empty after preprocessing. Keep at least one valid common declaration or split the project modules according to their supported sides.
- Missing `WorldTime`, `GuiScreen`, or `GuiScreens` symbols: the full `CoreScripts` directory was imported without its project-owned metadata or generated GUI contracts.
- `[starter-smoke] server timed out`: inspect the preceding startup output. The script callback probably did not request shutdown, or initialization blocked before `Game.OnStart`.
- `[starter-smoke] missing Workspace/StarterChannel.key`: the server needs a secure-channel key even without networking. Run `python validate.py` or build `RunStarterSmoke` so the `ProvisionStarterChannelKey` target creates the throwaway pair.
- Missing lifecycle markers with exit code zero: treat the run as failed; `run_starter_smoke.py` rejects this case.

## Next steps

Continue with [First Playable Client](first-client.md),
[First Content Change](first-content.md), and
[First Automated Test](first-test.md). Use
[Getting Started](getting-started.md) for the wider documentation map,
[Embedding FOnline in a Game Project](../how-to/build/embedding-project.md) before turning
the scaffold into a separate repository, and
[Baking Pipeline](../explanation/content-pipeline/baking.md) before adding resource types.
