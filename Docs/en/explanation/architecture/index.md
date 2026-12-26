---
layout: default
title: Engine Architecture
locale: en
document_id: engine-architecture
permalink: /Docs/en/explanation/architecture/
---

# Engine Architecture

This document gives a source-grounded map of the FOnline engine layers. Use it when deciding where a behavior belongs before opening subsystem-specific docs.

## Ownership decision

Consider a door that only a guard can open. The answer depends on which
part of that behavior you want to change.

| Question | Owner | Follow the change |
|---|---|---|
| Which doors need a key? | The game declares data on its prototypes and places instances on maps. | [Data representation](../entity-and-property-model/choosing-a-representation.md) → [map authoring](../../how-to/content/map-format.md) |
| May this player open this door now? | Game code on the server checks the request against the live world. | [Validated action](../../how-to/mechanics/validated-action.md) → [authority and networking](../authority-and-networking/) |
| Can a path pass through a blocked cell? | The engine implements the grid and movement rules. The game supplies the door's current state. | [Maps and movement](../maps-and-movement.md) → [server simulation](../runtime/server.md) |
| How can a script use a project library? | A game extension links the dependency to the relevant role. Engine codegen exposes the declared method. | [Native extensions](../../how-to/native-extensions.md) → [metadata](../../reference/metadata/index.md) |

Use the [source tree](../../contributing/source-tree/) to find implementations.
When several games need the same mechanism, keep its reusable behavior and
tests in the Engine and document product choices in the game repository.

## Big picture

FOnline is organized around a reusable engine embedded by a game project. The game project owns content, scripts, product configuration, and release policy; the engine owns reusable runtime systems, tools, generated API infrastructure, platform frontends, and build composition.

<figure class="docs-diagram">
<picture>
<source media="(max-width: 700px)" srcset="../../../assets/diagrams/engine-game-boundary-mobile.svg">
<img src="../../../assets/diagrams/engine-game-boundary.svg" alt="Diagram showing the reusable FOnline engine on the left and an embedding game project on the right. The engine provides runtime systems, tools, code generation, and platform applications. The game provides project configuration, scripts, content, tests, and release policy. Generated contracts and extension hooks connect the two sides." loading="lazy">
</picture>
<figcaption>Engine owns reusable runtime and tooling; the embedding project owns game rules, content, product configuration, validation, and release policy. Dependencies cross only through declared configuration, generated contracts, and extension hooks.</figcaption>
</figure>

The main layers are:

- **Applications** — executable and library entry points in `Source/Applications/`.
- **Essentials** — low-level platform, memory, filesystem, logging, serialization, sockets, and utilities in `Source/Essentials/`.
- **Common runtime** — shared engine model in `Source/Common/`: entities, properties, prototypes, maps, networking primitives, config, scripts, and engine base services.
- **Client runtime** — presentation/resource/network-client side in `Source/Client/`.
- **Server runtime** — authoritative world, managers, database backends, network-server side, and updater backend in `Source/Server/`.
- **Frontend** — application/window/rendering abstraction in `Source/Frontend/`.
- **Scripting** — the AngelScript, Managed C#, and optional Native C++ backends, and script method registration in `Source/Scripting/`.
- **Tools** — baker, Mapper-centered editing, asset processors, and related developer tooling in `Source/Tools/`.
- **BuildTools** — CMake stages, helpers, toolchains, platform project generation, package layout, and validation support in `BuildTools/`.

## Application layer

`Source/Applications/` is the practical entry-point directory. It contains app wrappers such as:

- `ClientApp.cpp` and `ClientLib.cpp` for client host/runtime flows; both run the frame from `Source/Client/ClientMainLoop.cpp`.
- `ServerApp.cpp`, `ServerDaemonApp.cpp`, `ServerHeadlessApp.cpp`, and `ServerServiceApp.cpp` for server variants.
- `MapperApp.cpp` for the central interactive editing tool.
- `AnimationViewerApp.cpp`, `ParticleViewerApp.cpp`, and `GeometryViewerApp.cpp` for focused visual inspection.
- `BakerApp.cpp`, `BakerLib.cpp`, `ASCompilerApp.cpp`, and `ManagedScriptBakerApp.cpp` for generation/build support.
- `TestingApp.cpp` for test execution.

`BuildTools/cmake/stages/Applications.cmake` wires these files into project-specific targets based on build options such as client/server/tool/platform/library modes. Avoid hard-coding target names in engine docs: target names are often derived from the embedding project's `FO_DEV_NAME` and presets.

See [Applications](../../reference/applications.md) for the application map.

## Source paths inspected

- `Source/Applications/`
- `Source/Common/EngineBase.h`
- `Source/Common/EngineBase.cpp`
- `Source/Common/Entity.h`
- `Source/Common/Entity.cpp`
- `Source/Common/ScriptSystem.h`
- `Source/Common/ScriptSystem.cpp`
- `Source/Client/Client.h`
- `Source/Server/Server.h`
- `Source/Server/Server.cpp`
- `Source/Client/ClientMainLoop.cpp`
- `Source/Client/Client.cpp`
- `Source/Frontend/Application.h`
- `Source/Frontend/ApplicationInit.cpp`
- `BuildTools/cmake/stages/Applications.cmake`

## Common runtime layer

`Source/Common/` holds shared concepts used by client, server, tools, and scripts. Important entry points include:

- `EngineBase.h` / `EngineBase.cpp` — base engine services and shared runtime state.
- `Entity.h` / `Entity.cpp` — exported entity concepts shared across runtime sides.
- `Properties.h`, `EntityProperties.h`, `EntityProtos.h`, `ProtoManager.h` — property/prototype model.
- `ScriptSystem.h` / `ScriptSystem.cpp` — script engine abstraction used by runtime sides and tools.
- `Geometry.h`, `Movement.h`, `PathFinding.h`, `MapLoader.h` — reusable map and movement primitives.
- `NetBuffer.h`, `NetworkUdp.h` — common networking primitives.
- `ConfigFile.h`, `DataSource.h`, `FileSystem.h`, `CacheStorage.h` — config and data access support.
- `ImageWriter.h` — PNG encoders for screenshots, render-target and atlas dumps. `WritePng` writes RGBA to disk; `EncodeCompactPng` produces filtered opaque RGB bytes for transport. `Game.CaptureScreenshot(maxSide)` reads the last complete frame, applies integer-factor downscaling when requested (`0` keeps full size), and refuses a render-callback capture of a partial frame.

This layer should stay reusable. Game rules should generally be expressed through content/scripts or project-native extensions, not by embedding one project's policy into common engine code.

### Runtime random state

`random_generator` owns its own state: `capture_state()` returns the four 64-bit words that define the sequence, and `restore_state()` puts them back, rejecting the all-zero state because xoshiro256++ sits at a fixed point there. `BaseEngine::CaptureRandomState()` and `RestoreRandomState()` delegate to the generator under the mutex it shares with random draws. There is no engine-level serialization format; a caller that needs to store the state serializes the four words itself.

This API is a persistence primitive, not a complete snapshot boundary. An authoritative server must still stop gameplay mutation before it captures the generator together with the corresponding world, time, event, and storage state. Client presentation, transport, and subsystem-specific generators are independent and are not included in this state.

`RunInQuiescence()` closes admission, drains gameplay work and freezes simulation time while a callback examines the world. `ServerEngine::CreateSnapshot()` uses this boundary to capture a matching pair of database bytes and server state, including the generator, supported named timers and active movement. Unsupported work such as delegate-bound timers can block capture. Keep both parts together and check eligibility before offering a save. [Server Runtime](../runtime/server.md) explains what can be captured and restored. See [Persistence](../persistence/) for storage and the game's responsibilities for publishing and recovering saves.

## Client and server layers

`Source/Client/Client.h` includes the client-side composition points: application integration, resource/cache access, views for critters/items/locations/maps, effects, rendering-facing structures, and client connection code.

`Source/Server/Server.h` includes authoritative runtime pieces: entities, managers, database, geometry, scripting-facing server objects, client validation, networking, and updater backend support.

Treat client and server docs as separate because their ownership differs:

- The **client** presents local views, resources, UI-facing objects, and network-client behavior.
- The **server** owns authoritative world state, persistence, entity managers, validation, and network-server behavior.

## Frontend layer

`Source/Frontend/Application.h` and the related `Application*.cpp` / `Rendering*.cpp` files abstract platform app startup and rendering backends. This layer is where headless/stub/native frontend differences belong, not in game docs.

Platform workflow docs:

- [Web build, packaging, and browser debugging](../../how-to/platforms/web-debugging.md)
- [Android build, packaging, and device debugging](../../how-to/platforms/android-debugging.md)
- [Native, AngelScript, and Managed C# Debugging](../../troubleshooting/debugging.md)

## Scripting layer

`Source/Common/ScriptSystem.*` defines the common script-system abstraction. `Source/Scripting/` provides runtime-specific method registration and integration folders:

- `Source/Scripting/AngelScript/`
- `Source/Scripting/Managed/` — Managed C# backend, CoreScripts bridge, analyzers, load-context host, and tests
- `Source/Scripting/Native/` — optional Native C++ backend: the C boundary and SDK headers, the role manifest, and the library host
- `Source/Scripting/*ScriptMethods.cpp`

The backends are compiled in independently and can run together. [Choose a Script Backend](../scripting-runtime/choosing-a-backend.md) compares them; [Managed C# Scripting](../../how-to/scripting/managed-csharp.md) and [Native C++ Scripting](../../how-to/scripting/native-cpp.md) own their contracts.

The engine owns the reusable script/native bridge. A game project owns concrete game script modules and gameplay logic.

## Build and generation layer

The [ten CMake stages](../../reference/cmake/stages.md) run once each, in order.
Register dependencies and extension files before `RegisterEngineSources()`.
`SetupCodeGeneration()` sees that inventory before `BuildCoreLibraries()`
and `BuildApplications()` assemble the targets. Script, bake and package targets
are declared afterwards. Declaring a target does not run it. Follow the
[build workflow](../../how-to/build/) to choose the targets to invoke.

## Typical runtime flow

The build and a play session have different dependencies. Configure the **game**
to select applications and script backends. Code generation feeds native targets.
`BakeResources` itself needs the baker executable and produces data for the
runtimes. Building a client alone does not demonstrate that it can read the
current game data. Follow the [generation order](../../how-to/build/generated-content.md)
for the selected targets.

| Boundary | What becomes available | What to wait for next |
|---|---|---|
| [Server](../runtime/server.md) loads modules | `ServerInitHook` can register gameplay hooks. The engine seals them, initializes modules, then fires `OnInit`. | The world still needs to be generated or restored. Register handlers before their events. |
| World startup | With an empty globals document the server fires `OnGenerateWorld`. Otherwise it loads and initializes stored entities. Both paths lead to `OnStart`. | Initialization changes must commit and workers resume. Check `IsStarted()` and `IsStartingError()`. The log line `Start server complete!` precedes the ready flag. |
| [Client](../runtime/client.md) starts | The packaged client resolves updates before constructing the engine. Client `OnStart` runs after module initialization. | Wait for the connection and the game's login flow. Client startup alone says nothing about a particular server or map. |
| World entry | The server sends a view. Client `OnMapLoaded` can also complete an off-map transition. | Verify the expected map, controlled critter and target view before enabling a local action. |
| Player acts | Game scripts request an action. The server validates and applies it. | Check the response, the [replicated state](../authority-and-networking/) and [persistence](../persistence/) separately. A reply is no evidence of a durable write. |

The two `OnStart` events belong to separate engine instances. For a concrete
walk through the boundary, follow the [first client](../../tutorials/first-client.md)
and [look up the same ID on each side](../scripting-runtime/).

## Where to document changes

- Architecture-wide behavior: this file.
- Source navigation: [Source Tree Guide](../../contributing/source-tree/).
- App entry points: [Applications](../../reference/applications.md).
- Build workflow: [Build Workflow](../../how-to/build/) and [BuildTools Pipeline](../../reference/cmake-and-buildtools/pipeline.md).
- Script/native boundary: [Nullability](../../contributing/coding-contracts/nullability.md) and [Scripting](../scripting-runtime/).
- Platform debugging: [Web](../../how-to/platforms/web-debugging.md), [Android](../../how-to/platforms/android-debugging.md), and [native debugging](../../troubleshooting/debugging.md).
