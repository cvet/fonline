---
permalink: /Examples/MinimalMultiplayer/README.html
locale: en
document_id: minimal-multiplayer-readme
---

# FOnline Minimal Multiplayer

A standalone first playable project after
[`MinimalProject`](../MinimalProject/README.md), using only public Engine
interfaces and Engine-owned resources.

The final state demonstrates:

- a native client connected to a headless server;
- one generated location and one baked map;
- a player critter, an NPC, and a map item using Engine fallback sprites;
- a client-to-server item interaction;
- one `PublicSync Persistent` critter property;
- paired client/server remote calls and lifecycle events;
- distance-based critter visibility through one small public server Engine hook;
- English and Russian prototype text;
- a server-side content test and a complete client-visible smoke test;
- native client/server archives with inventory, hashes, and packaged runtime evidence;
- one Engine-owned SPARK source/texture fixture for Mapper, Particle Preview,
  Particle Viewer, and documentation capture.

## Prerequisites

Use the example in `Examples/MinimalMultiplayer` in the Engine checkout.
The [host setup and first launch](../../Docs/en/tutorials/first-client.md#prerequisites)
show how to link this project to that checkout on Windows and Linux.
For a separate copy, initialize its `Engine/` submodule.
In either case, check for `Engine/BuildTools/Init.cmake` from the example root.

Use CMake 3.22 or newer and Python 3 (3.12 or newer for BuildTools).
The Windows x64 preset needs Visual Studio C++ tools with MSVC 14.44
or newer. Linux x64 uses GCC 13 or newer and Ninja Multi-Config.

## Validate everything

From the example root, run the command for your host.

**Windows**

```powershell
py -3 validate.py
```

**Linux**

```bash
python3 validate.py
```

The validator configures and builds the baker, desktop and headless clients
and headless server. It forces a bake, checks paired remote calls and the
presence of `SuppliesCollected` in both metadata files, then runs the server
content test and the headless interaction. The client enters the map,
resolves an item name and receives a count via `SupplyCollected`. See
[First Automated Test](../../Docs/en/tutorials/first-test.md) for what
this proves and how to inspect `Workspace/tutorial-smoke-report.json`.
Package checks and a visible run are separate steps.

## Local channel key

Every server needs a secure-channel secret in `ServerNetwork.ChannelSecretKey`,
and clients pin its public half in `ClientNetwork.ChannelServerKeys`. Before
each bake, the `ProvisionTutorialChannelKey` target runs
`Engine/BuildTools/secure_channel_key.py ensure-pair` and writes a throwaway
pair to the ignored `Workspace/` directory: the secret `TutorialChannel.key`
and the public pin `TutorialChannel.pub`. An existing secret is kept, so later
bakes, `run_tutorial_smoke.py`, and manual launches share one identity. The
config reads the secret at run time through
`$TARGET_FILE{Workspace/TutorialChannel.key}` and the pin through
`$FILE{Workspace/TutorialChannel.pub}`, which the bake embeds into packaged
clients. This pair is a local test identity, never a production key; do not
commit or ship it. After deleting `Workspace/`, bake again before running a
package.

## Validate native packages

After configuring, build the package acceptance target for the current host:

```powershell
cmake --build --preset windows-package
```

```bash
cmake --build --preset linux-package
```

The target runs `ForceBakeResources` on the main configuration. The config
bakers produce the sub-config variants. Packaging selects `TutorialSmoke`
for both roles and creates client and server directories plus ZIP or tar.gz
archives. `verify_tutorial_package.py` compares the file names in each archive
with those in its directory, then runs the headless server and client directly
from the package directories. It hashes the archives and individual files
separately. This check does not exercise extraction. Look under
`Build/<host>/FOMM-Tutorial/` for `tutorial-packaging-manifest.json` and
`tutorial-package-runtime-report.json`.

The packages never contain the channel secret. The packaged server keeps the
`$TARGET_FILE{Workspace/TutorialChannel.key}` directive and resolves it from
the directory of its executable, the server package root, so
`verify_tutorial_package.py` copies the local secret there for the run, as an operator would on the server host, and removes it
afterwards. The packaged client pins the public key of the local pair it was
baked with. To deploy elsewhere, generate a secret on the server host with
`secure_channel_key.py generate`, place it at that path relative to the
server package root, set its public key as the
`ClientNetwork.ChannelServerKeys` override in `generate_config.py`, regenerate
the config, and rebake the clients; see
[Security and Secrets](../../Docs/en/how-to/release/security-and-secrets.md).

This qualifies an unsigned headless tutorial archive fixture only. It does not
claim installer, signing, store, public deployment, persistent database,
visible renderer/audio, upgrade, or rollback acceptance. A host becomes a
maintained package claim only after its required CI job retains the
commit-addressed archives and manifests.

## Run it visibly

After validation follow the [two-terminal instructions for Windows or Linux](../../Docs/en/tutorials/first-client.md#start-the-visible-client).
Start both processes in `Build/windows` or `Build/linux` with
`-Baking.PrebakeOnStartup False` to reuse that bake. Leave `TutorialSmoke`
off. Wait for `Map loaded` and the item name, then press Space. The server grants
a new inventory item and replies with the new count. The original supply
on the map stays in place. Stop both programs before rebaking.

## Source map

| Path | Owns |
|---|---|
| `generate_config.py` | complete Engine-setting defaults plus reviewed tutorial overrides and sections |
| `FOnlineMinimalMultiplayer.fomain` | generated package-ready runtime settings, resource packs, and test subconfigs |
| `Content/StarterContent.fopro` | player, guide, supply, and location prototypes |
| `Maps/TutorialMap.fomap` | the one-map world |
| `Scripts/Tutorial.fos` | lifecycle, login, interaction, rendering, metadata, and content test |
| `SourceExt/ServerExtension.cpp` | `ServerInitHook` that sets the distance-based critter visibility rule of the tutorial server |
| `Particles/Documentation.spark` | minimal looping SPARK authoring fixture |
| `assets/provenance.json` | machine-readable license and exact source hash for the Engine-owned particle texture |
| `package-smoke.json` | packaged server/client runtime scenario and semantic evidence |
| `tutorial-smoke.json` | process order, readiness, markers, deadlines, and failure signatures |
| `run_tutorial_smoke.py` | baked metadata checks plus the shared Engine gameplay runner entry point |
| `verify_tutorial_package.py` | archive parity, SHA-256 inventory, packaged runtime, and evidence manifest |
| `validate.py` | host-aware configure/build entry point |
| `Workspace/` | ignored local output: the throwaway channel key pair and smoke reports |

The repository has no project-owned gameplay image or audio catalog. Engine
embedded fonts and built-in fallback sprites keep the playable route runnable.
The single `ItemStub.png` particle texture is copied from the MIT-licensed
Engine resources and pinned with its origin revision, path, license, and
SHA-256 in `assets/provenance.json`.

The smoke manifest is executed by
`Engine/BuildTools/gameplay_test_runner.py`. The example owns its process
commands and semantic `tutorial_*` markers; the Engine runner owns manifest
validation, ordered launch, output capture, common deadlines, cleanup, and the
JSON report written under `Workspace/`. See
[Gameplay and Integration Testing](../../Docs/en/how-to/testing/gameplay-and-integration.md) for the
reusable contract.

The package verifier uses the same runner after checking payload/archive
parity. Package grammar and the release evidence boundary are documented in
[Packaging and Release](../../Docs/en/how-to/release/packaging.md).

## Capture the Mapper particle workflow

From the example root on Windows, build the resources and tools.

```powershell
cmake --build Build\windows --config Release --target ForceBakeResources FOMM_Mapper FOMM_ParticleViewer
```

From the example root, switch to the build directory once. Run one of
the following two Mapper commands at a time.

```powershell
Set-Location Build\windows

.\Binaries\Mapper-Windows-win64\FOMM_Mapper.exe `
  -ApplyConfig ..\..\FOnlineMinimalMultiplayer.fomain `
  -ApplySubConfig MapperDocumentationCapture

.\Binaries\Mapper-Windows-win64\FOMM_Mapper.exe `
  -ApplyConfig ..\..\FOnlineMinimalMultiplayer.fomain `
  -ApplySubConfig MapperDocumentationSparkEditorCapture
```

Both profiles open `TutorialMap` at `1280x800`. The first selects
`Documentation.spk` with fixed seed, scale and prewarm. The second opens
`Documentation.spark` directly through `Mapper.SparkEditorSource`.

Let the preview settle without changing the layout. Use a platform screenshot
tool to capture the visible application window and save a PNG without cropping,
resizing or color adjustments. Close Mapper after capture. These profiles
do not write a screenshot or quit automatically. The [Mapper screenshot API](../../Docs/en/how-to/tools/mapper-interactive.md#screenshot-and-automation-contract)
omits the editor windows. For the reference images, steps and hashes see
[`BuildTools/DocumentationScreenshots.json`](../../BuildTools/DocumentationScreenshots.json).

This profile is evidence for reusable tool documentation. It is not part of
the multiplayer smoke route and does not make SPARK a required backend for
downstream games.

## Lesson route

Use the source in this order:

1. [First Playable Client](../../Docs/en/tutorials/first-client.md)
2. [First Content Change](../../Docs/en/tutorials/first-content.md)
3. [First Automated Test](../../Docs/en/tutorials/first-test.md)

Ordinary runtime startup does not apply Engine defaults. It applies the project
config to zeroed settings, then the sub-configs, local cache, command-line
overrides, and derived auto settings. The generated `.fomain` therefore lists
every setting that the Engine does not fill itself, and `generate_config.py`
keeps the deliberate project choices. The distribution-oriented `Config` baker
also rejects a config that leaves a server or client setting uninitialized.
