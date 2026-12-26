---
layout: default
title: FOnline Engine
locale: en
document_id: repository-home
permalink: /
---

# FOnline Engine

[Engine versioning](Docs/en/how-to/release/versioning.md) · [Changelog](Docs/en/reference/changelog.md)

**FOnline** is an MIT-licensed C++20 engine for isometric multiplayer RPGs.
Your game supplies the rules, scripts, maps and art. Its CMake project selects
applications from this repository and builds them under the game's name.
[Last Frontier](https://lastfrontier.ru/) is one game built this way.

**First visit?** [Run the starter server](Docs/en/tutorials/first-project.md)
from this checkout. For a map and a client use the separate
[playable example](Docs/en/tutorials/first-client.md).
[Browse the documentation](Docs/en/index.md)

## Why FOnline?

The server controls the shared world. A connected client gets a view of it,
and Mapper lets authors edit the source maps. The same prototype and property
declarations tie those applications together. Try following
[one item name](Docs/en/tutorials/first-content.md) from its definition to the client.

## Feature highlights

### Multiplayer core

- [Server authority](Docs/en/explanation/authority-and-networking/) with property synchronization, remote calls and separate client views. Game scripts decide whether a requested action is legal.
- TCP, WebSockets, ordered UDP and an in-process transport. [Storage](Docs/en/explanation/persistence/) options include memory, JSON files, SQLite and MongoDB.
- [Client updates](Docs/en/explanation/runtime/client-updater.md) for packaged games. The available update paths depend on the target and package layout.

### Scripting

[Choose a backend](Docs/en/explanation/scripting-runtime/choosing-a-backend.md)
for game logic. AngelScript, [Managed C#](Docs/en/how-to/scripting/managed-csharp.md) and [native C++ script modules](Docs/en/how-to/scripting/native-cpp.md) share
engine metadata. Each has its own build and delivery requirements.
[Native extensions](Docs/en/how-to/native-extensions.md) compile into selected
engine targets and can expose new methods to scripts.

### Rendering and presentation

Renderers include OpenGL, Direct3D, Vulkan and SDL_GPU depending on the target.
The client combines sprites, animated models, effects, text, video and audio.
Check the [support matrix](Docs/en/reference/platforms/support-matrix.md)
before choosing a platform. Separate CI jobs run the multiplayer examples on Windows x64 and Ubuntu x64.
The mobile and Web build checks cover client targets. Test rendering, sound
and installation on the devices you ship to. The [packager](Docs/en/how-to/release/packaging.md)
accepts macOS and iOS as platform names but has no payload implementation for them.

### World and maps

[Hex and square grids](Docs/en/explanation/maps-and-movement.md) share
distance and direction helpers. Server pathfinding, blocking and movement
determine where a character can go. The client presents that movement.

### Content pipeline and tools

[Baking](Docs/en/explanation/content-pipeline/baking.md) converts source
files into data for each application. Edit layouts in [Mapper](Docs/en/how-to/tools/mapper-interactive.md),
[automate Mapper](Docs/en/how-to/tools/mapper.md), inspect assets in the [Animation and Particle Viewers](Docs/en/how-to/tools/animation-particle-viewers.md),
or explore the [content gallery](Examples/ContentShowcase/README.md).

### Engineering quality

Use [native tests](Docs/en/contributing/testing/index.md) for engine behavior,
[gameplay tests](Docs/en/how-to/testing/gameplay-and-integration.md) for a
running game and [Profiling](Docs/en/how-to/quality/profiling.md) for timing.
The optional [agent interface](Docs/en/how-to/agent-protocol.md) exposes scoped
operations on a running application.

## Architecture at a glance

```text
Your game repository                      FOnline engine (this repo, embedded as Engine/)
────────────────────                      ────────────────────────────────────────────────
content: protos, maps,            ┌──►    Applications — client/server/tool entry points
dialogs, texts, GUI               │       Client & Server runtimes — views vs. authority
game scripts (AS, C#, C++) embeds │       Common model — entities, properties, protos,
.fomain configuration      ───────┤                      maps, networking, config
native extensions                 │       Frontend — windows, input, audio, renderers
CMake presets, CI,                │       Scripting — AngelScript, Managed C#, Native C++ + generated API
release policy                    └──►    Tools & BuildTools — bakers, mapper, viewers,
                                                     CMake stages, codegen, packaging
```

A game adds the engine as an `Engine/` submodule, supplies its own CMake
configuration and gets project-named targets for the selected applications.
See [Engine Architecture](Docs/en/explanation/architecture/) for the layers
and [Embedding FOnline](Docs/en/how-to/build/embedding-project.md) for the repository layout.

```text
GameProject/
├── Engine/                 # this repository as a git submodule
├── CMakeLists.txt          # project entry point that includes engine build logic
├── CMakePresets.json       # project presets and platform variants
├── GameName.fomain         # master project configuration
├── Scripts/                # game AngelScript, Managed C#, or Native C++ modules
├── SourceExt/              # optional project-native C++ extensions
├── Critters/ Items/ Maps/  # game content and prototypes
└── Dialogs/ Texts/         # dialogs and localization
```

## Getting started

| Goal | Start with | Then check |
|---|---|---|
| Start a game | [Prepare a workstation](Docs/en/how-to/project/workstation-setup.md) and [run the headless project](Docs/en/tutorials/first-project.md) | [Create your repository](Docs/en/how-to/project/create-repository.md) and pin Engine |
| Build a mechanic | [Choose a data representation](Docs/en/explanation/entity-and-property-model/choosing-a-representation.md) and [try a recipe](Docs/en/how-to/mechanics/index.md) | [Look up methods by role](Docs/en/reference/script-api/index.md) and [test a failure](Docs/en/tutorials/first-test.md) |
| Author content | [Change an item](Docs/en/tutorials/first-content.md) and [place it on a map](Docs/en/how-to/content/map-format.md) | [Inspect the baked resources](Docs/en/explanation/content-pipeline/baking.md) and the [package](Docs/en/how-to/release/packaging.md) |
| Maintain a game | [Review the upgrade](Docs/en/how-to/migration/engine-upgrade.md) and [data migrations](Docs/en/how-to/project/data-migrations.md) | [Regenerate outputs](Docs/en/how-to/build/generated-content.md) and [test the game](Docs/en/how-to/project/project-tests.md) |
| Change the engine | [Find the source owner](Docs/en/contributing/source-tree/) and [trace the metadata](Docs/en/reference/metadata/index.md) | [Compare contracts](Docs/en/contributing/contract-change-management.md) and [refresh documentation](Docs/en/contributing/documentation/) |

## Repository layout

- [`Source/`](Source/) — engine source: `Applications/` entry points, `Client/` and `Server/` runtimes, `Common/` shared model, `Frontend/` platform/render layer, `Scripting/` backends and bridge, `Tools/` bakers, Mapper and viewers, `Essentials/` low-level core, `Tests/` unit tests.
- [`BuildTools/`](BuildTools/) — staged CMake pipeline, code generation, platform toolchains, workspace and package preparation.
- [`Resources/`](Resources/) — engine-owned runtime and build resources.
- [`ThirdParty/`](ThirdParty/) — vendored dependencies (SDL, AngelScript, Asio, ImGui, glslang, SPIRV-Cross, Tracy, and more); maintenance workflow in [ThirdParty Maintenance](Docs/en/contributing/third-party/).
- [`Docs/`](Docs/) — maintained engine documentation.

## Documentation

The [documentation index](Docs/en/index.md) groups tutorials, task guides,
architecture explanations and references. Look up exact [CMake options](Docs/en/reference/cmake/index.md),
[BuildTools arguments](Docs/en/reference/buildtools/index.md) and
[public contracts](Docs/en/reference/public-contract/index.md) for the revision you build.
For checkout instructions see [AGENTS.md](AGENTS.md).

## Project and community

- Site: <https://fonline.ru>
- GitHub: <https://github.com/cvet/fonline>
- License: [MIT](LICENSE)
