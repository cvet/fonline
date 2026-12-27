---
layout: default
title: First Playable Client
locale: en
document_id: first-client-tutorial
permalink: /Docs/en/tutorials/first-client.html
---

# First Playable Client

Connect a desktop client to a local server, enter a map and trace one key press
through both processes. Switch from the [headless starter](first-project.md) to
[Minimal Multiplayer](../../../Examples/MinimalMultiplayer/README.md).
These are separate projects with independent builds and settings.

## Prerequisites

Use the [same toolchain](first-project.md#prerequisites) and a graphical
desktop for the visible step. Start in the **Engine repository root**.
The example needs its own `Engine/` link next to `CMakeLists.txt`.
Create the link only once. If you already have a separate copy of the
example with `Engine/BuildTools/Init.cmake` in place, run only the last
command from that example's root.

**Windows x64** (PowerShell)

```powershell
Set-Location Examples\MinimalMultiplayer
New-Item -ItemType Junction -Path Engine -Target (Resolve-Path ..\..)
py -3 validate.py
```

**Linux x64**

```bash
cd Examples/MinimalMultiplayer
ln -s ../.. Engine
python3 validate.py
```

The wrapper configures the project and builds `RunTutorialChecks` in Release.
It builds the desktop and headless clients, the headless server and the baker,
forces a fresh bake, checks metadata and runs two scenarios. Expect exit code
zero and `scenarios=2 passed=2 failed=0`. [First Automated Test](first-test.md)
explains those checks. The desktop client is built but stays closed.

## Start the visible client

Open **two terminals**, each in the Minimal Multiplayer project root.
Run the command pair for your host in each indicated terminal.
Both processes need the same working directory because `Baking.BakeOutput = Baking`
is relative. With the successful bake above, `-Baking.PrebakeOnStartup False`
lets both use that output. Omit `-ApplySubConfig TutorialSmoke` to keep
automation off and enable rendering and input.

**Terminal 1 • Server** (Windows x64)

```powershell
Set-Location Build\windows
.\Binaries\Server-Windows-win64\FOMM_ServerHeadless.exe -ApplyConfig ..\..\FOnlineMinimalMultiplayer.fomain -Baking.PrebakeOnStartup False
```

**Terminal 1 • Server** (Linux x64)

```bash
cd Build/linux
./Binaries/Server-Linux-x64/FOMM_ServerHeadless -ApplyConfig ../../FOnlineMinimalMultiplayer.fomain -Baking.PrebakeOnStartup False
```

Wait for `tutorial_server_started` and then `Start server complete!`. The first
line comes from the game’s `OnStart`, before the initial commit. Leave the
server running. If a very early connection was refused, retry once startup finishes.

**Terminal 2 • Client** (Windows x64)

```powershell
Set-Location Build\windows
.\Binaries\Client-Windows-win64\FOMM_Client.exe -ApplyConfig ..\..\FOnlineMinimalMultiplayer.fomain -Baking.PrebakeOnStartup False
```

**Terminal 2 • Client** (Linux x64)

```bash
cd Build/linux
./Binaries/Client-Linux-x64/FOMM_Client -ApplyConfig ../../FOnlineMinimalMultiplayer.fomain -Baking.PrebakeOnStartup False
```

The client connects to `127.0.0.1:4010`. When `TutorialMap` loads, the
top panel shows `Map loaded. Press Space to collect the signal cache.`
There is no terrain art on this map. The area below the panel can be black.
Wait for the localized item name (`Signal cache` in English,
`Сигнальный контейнер` in Russian) and `Count: 0`.
Press Space once. Expect `Count: 1`. Look for these messages across the two logs.
Output from the processes can interleave.

```text
tutorial_client_connected
tutorial_server_world_ready
tutorial_client_map_loaded
tutorial_server_supply_collected=1
tutorial_client_supply_collected=1
```

Close the client and stop the server with Ctrl+C before changing inputs or
rerunning `validate.py`. See [bake ownership](../explanation/content-pipeline/baking.md).

## Read the client/server boundary

Follow [`Scripts/Tutorial.fos`](../../../Examples/MinimalMultiplayer/Scripts/Tutorial.fos)
from each event to its handler.

| Trigger | What the example does |
|---|---|
| Client `Game.OnStart` and `Game.OnConnected` | `Game.Connect()` opens the connection. Once connected, the client requests `EnterWorld()`. |
| Server `EnterWorld` | Creates the location and map, places the player critter, guide and supply, logs the player into a new record, switches control and sends `WorldReady(SupplyPid)`. |
| Client `WorldReady` and `Game.OnMapLoaded` | The first resolves the item name locally. The second enables Space. Automation waits for both. `OnRenderIface` draws the map and panel. |
| Server `CollectSupply` | With a controlled critter, `chosen.AddItem(SupplyPid)` grants a new item, increments `SuppliesCollected` and sends `SupplyCollected(count)`. Without one it replies with `-1`. |
| Client `SupplyCollected` | Copies the reply into `CollectedCount` for the panel. The display alone gives no evidence that the client read a replicated property. |

The item on the map remains in place. Each successful request can grant
another item. For a finite pickup, the game must validate the target,
distance and availability on the server and transfer the existing item.
Continue with [validated actions](../how-to/mechanics/validated-action.md)
and [container transfers](../how-to/mechanics/container-transfer.md).

## Configuration contract

[`generate_config.py`](../../../Examples/MinimalMultiplayer/generate_config.py)
combines Engine setting declarations with `OVERRIDES` and `PROJECT_SECTIONS`.
Change those inputs, run `python3 generate_config.py` (Windows
`py -3 generate_config.py`), then rerun the validator. `CheckTutorialConfig`
runs the generator with `--check` before baking. Editing
[the generated config](../../../Examples/MinimalMultiplayer/FOnlineMinimalMultiplayer.fomain)
alone fails that check.

The example supplies a complete profile for the distribution `Config` baker.
Ordinary startup starts with zero-valued settings. See
[configuration precedence](../how-to/build/project-configuration.md)
for sub-configs, local preferences, command-line overrides and packaged profiles.

`ProvisionTutorialChannelKey` prepares a local test pair in the example's
ignored `Workspace/` and keeps an existing secret. The server reads
`$TARGET_FILE{Workspace/TutorialChannel.key}` at runtime. The client pin
comes from `$FILE{Workspace/TutorialChannel.pub}`. Never ship this test identity.

## Recovery

- **CMake cannot find `Engine/BuildTools/Init.cmake`** — check the link in
  `MinimalMultiplayer` itself. The starter's link only serves the starter.
- **`Config not found` or missing baked data** — start both commands from
  `Build/windows` or `Build/linux` after changing directory as shown.
- **`Connection refused`** — inspect the server log for startup and port
  conflicts on `4010` before retrying.
- **Missing library, key file or stale map** — stop both processes and rerun
  the validator from the example root to rebuild and bake matching outputs.

Continue with [First Content Change](first-content.md).
