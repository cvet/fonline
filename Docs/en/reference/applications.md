---
layout: default
title: Applications and Entry Points
locale: en
document_id: applications-entry-points
permalink: /Docs/en/reference/applications.html
---

# Applications and Entry Points

This document maps the app entry points in `Source/Applications/` and how they
are wired by BuildTools.

## Build target ownership

Application source files are engine-owned, but target names and enablement are
often project-dependent. `BuildTools/cmake/stages/Applications.cmake` creates
targets from these entry points using project variables such as `FO_DEV_NAME`,
platform options, and feature toggles like client/server/library/headless modes.

Because of that, this doc names source entry points and roles, not universal
final target names.

## Source paths inspected

- `Source/Applications/ASCompilerApp.cpp`
- `Source/Applications/AnimationViewerApp.cpp`
- `Source/Applications/BakerApp.cpp`
- `Source/Applications/BakerLib.cpp`
- `Source/Applications/ClientApp.cpp`
- `Source/Applications/ClientLib.cpp`
- `Source/Applications/FuzzingApp.cpp`
- `Source/Applications/GeometryViewerApp.cpp`
- `Source/Applications/MapperApp.cpp`
- `Source/Applications/ManagedScriptBakerApp.cpp`
- `Source/Applications/NativeScriptLinkedLibrary.cpp`
- `Source/Applications/ParticleViewerApp.cpp`
- `Source/Applications/ServerApp.cpp`
- `Source/Applications/ServerDaemonApp.cpp`
- `Source/Applications/ServerHeadlessApp.cpp`
- `Source/Applications/ServerServiceApp.cpp`
- `Source/Applications/TestingApp.cpp`
- `Source/Client/ClientMainLoop.cpp`
- `BuildTools/cmake/stages/Applications.cmake`
- `BuildTools/cmake/helpers/Build.cmake`

## Entry-point files

- `Source/Applications/ClientApp.cpp` - client executable host entry point.
- `Source/Applications/ClientLib.cpp` - client runtime library entry point used
  by host/runtime split workflows. It shares the frame and the cleanup of the
  client with `ClientApp.cpp` through `Source/Client/ClientMainLoop.cpp`.
- `Source/Applications/ServerApp.cpp` - standard server application entry
  point.
- `Source/Applications/ServerDaemonApp.cpp` - daemon-style server variant.
- `Source/Applications/ServerHeadlessApp.cpp` - headless server variant.
- `Source/Applications/ServerServiceApp.cpp` - service-style server variant.
- `Source/Applications/MapperApp.cpp` - mapper tool entry point.
- `Source/Applications/AnimationViewerApp.cpp` - standalone critter-animation
  preview host.
- `Source/Applications/ParticleViewerApp.cpp` - standalone baked-particle
  preview host.
- `Source/Applications/GeometryViewerApp.cpp` - standalone sprite-geometry
  preview host.
- `Source/Applications/BakerApp.cpp` - build/resource baking entry point.
- `Source/Applications/BakerLib.cpp` - baking library entry point when baking
  is composed as a library.
- `Source/Applications/ASCompilerApp.cpp` - AngelScript compiler entry point.
- `Source/Applications/ManagedScriptBakerApp.cpp` - standalone Managed C# API generation and compilation entry point used by `CompileManagedScripts`.
- `Source/Applications/TestingApp.cpp` - test runner application entry point.
- `Source/Applications/FuzzingApp.cpp` - libFuzzer entry point for the parsers of
  external data; see [Testing](../contributing/testing/index.md).

`Source/Applications/NativeScriptLinkedLibrary.cpp` is not an entry point. Every
application compiles it, and it returns the native script library that the build
linked into that executable; see
[Link a library statically](../how-to/scripting/native-cpp.md#link-a-library-statically).

## CMake wiring

`BuildTools/cmake/stages/Applications.cmake` is the primary source for
application target creation. It uses helpers such as
`AddExecutableApplication` and `AddSharedApplication` to create executable or
shared-library outputs and to attach platform-specific properties.

Observed wiring patterns include:

- The client executable is created when client builds are enabled. Windows,
  Linux, and macOS builds also create the client runtime library, the headless
  client, and its runtime library. A library client build (`FO_BUILD_LIBRARY`)
  creates one shared library from `ClientApp.cpp` instead.
- Headless variants use headless frontend libraries where applicable.
- `FO_BUILD_SERVER` creates the GUI server, the headless server, and one
  background variant: the service on Windows or the daemon on other platforms.
- Mapper, AnimationViewer, ParticleViewer, and GeometryViewer are created
  together when `FO_BUILD_MAPPER` is enabled. The viewers reuse client and baker services but
  do not run Mapper or the networked client loop.
- Test applications are marked as testing apps so they can be treated
  differently from product runtime apps.
- The AngelScript compiler is created by `FO_BUILD_ASCOMPILER`. The Managed script baker is created when `FO_MANAGED_SCRIPTING` is enabled and the baker library is built. The targets that run them, `CompileAngelScript` and `CompileManagedScripts`, exist only when the corresponding backend is enabled.
- Native C++ scripts have no compiler application. The `NativeScript` baker inside `BakerApp.cpp` and `BakerLib.cpp` builds their libraries.
- `FO_FUZZING` creates the fuzzing application and the `RunFuzzing` target.

Read the CMake stage before documenting a target as available. Availability can
depend on platform and project options.

## Client Startup Settings Hook

Applications that construct a `ClientEngine` call the project-provided
`ClientStartupSettingsHook(GlobalSettings&, int32_t clientIndex, bool embedded)`
immediately before client construction:

- `ClientFrame()` in `Source/Client/ClientMainLoop.cpp`, the frame of both the
  embedded client runtime (`ClientApp.cpp`) and the loadable client runtime
  library (`ClientLib.cpp`), calls it for the standalone client with
  `clientIndex = 1` and `embedded = false`.
- `ServerApp.cpp` calls it for each GUI embedded client after copying app
  settings into a client-owned `GlobalSettings` and setting its
  `Agent.EmbeddedIndex`.
- `ServerHeadlessApp.cpp` calls it for each headless embedded client after
  copying app settings into a client-owned `GlobalSettings` and setting its
  `Agent.EmbeddedIndex`.

Server-hosted embedded clients keep separate settings objects alive for the
lifetime of their `ClientEngine`. This lets an embedding project adjust
per-client settings such as auth identity, diagnostics, or transport toggles without mutating the server's `App->Settings` or other
already-created clients. The hook is for startup-time configuration only;
after `ClientEngine` construction, normal client/server authority and
script-visible settings rules still apply.

The standalone animation, particle, and geometry viewers also construct `ClientEngine`,
but they intentionally use their application settings directly and do not call
the gameplay startup hook: they have no account, network session, or embedded
client index.

## Agent host per application

Applications built with their role in `FO_AGENT_INTERFACE_ROLES` and started with
`Agent.Enabled` run an [agent host](../how-to/project/agent-host.md):

- `ClientApp.cpp` and `ClientLib.cpp`: the client host, created before the client
  modules initialize and started after them; main-loop calls run once per frame
  before `OnLoop`.
- `ServerApp.cpp`, `ServerHeadlessApp.cpp`, `ServerDaemonApp.cpp` and
  `ServerServiceApp.cpp`: the server host, created by `ServerEngine` and started in
  its last start-up job; main-loop calls run in a worker pool job that keeps running
  while the simulation is paused.
- Embedded clients of `ServerApp.cpp` and `ServerHeadlessApp.cpp`: a client host per
  client. The server sets the one-based `Agent.EmbeddedIndex` before
  `ClientStartupSettingsHook`, and a fixed `Agent.Port` is offset by
  `Agent.EmbeddedIndex * Agent.PortStride`.
- `MapperApp.cpp`: a host with the `Mapper` role; main-loop calls run once per frame
  before `OnLoop`.
- `AnimationViewerApp.cpp`, `ParticleViewerApp.cpp` and `GeometryViewerApp.cpp`: a host
  with the `Viewers` role, started through `ClientEngine::StartViewerAgentHost` after the
  viewer registers `viewer.state` and `viewer.select`; main-loop calls run once per frame
  before drawing. Without that role they throw
  `AgentInterfaceException` (`Agent.Enabled is set, but this build does not compile the agent interface into the viewers role`)
  before creating their `ClientEngine` when `Agent.Enabled` is set.
- `BakerApp.cpp`: a host with the `Baker` role when `Agent.Enabled` is set, with
  `baker.status`, `baker.cancel` and `baker.progress` events; it and the script
  compilers `ASCompilerApp.cpp` and `ManagedScriptBakerApp.cpp` write a run report to
  `Agent.ReportFile`. See [batch applications](../how-to/project/agent-host.md#batch-applications).

## Which entry point should I inspect?

- Client startup or host/runtime behavior: `ClientApp.cpp`, `ClientLib.cpp`,
  `ClientMainLoop.cpp`,
  [Client Updater](../explanation/runtime/client-updater.md).
- Server lifecycle: `ServerApp.cpp` and server variants,
  [Server Runtime](../explanation/runtime/server.md).
- Resource generation: `BakerApp.cpp`, `BakerLib.cpp`,
  [Baking Pipeline](../explanation/content-pipeline/baking.md).
- Script compilation: `ASCompilerApp.cpp` for AngelScript, `ManagedScriptBakerApp.cpp` for Managed C#, and `Source/Tools/NativeScriptBaker.cpp` for Native C++; see [Scripting](../explanation/scripting-runtime/), [Managed C# Scripting](../how-to/scripting/managed-csharp.md), [Native C++ Scripting](../how-to/scripting/native-cpp.md), and [Generated API and Metadata](metadata/index.md).
- Mapper automation: `MapperApp.cpp`, [Mapper Tools](../how-to/tools/mapper.md).
- Animation inspection: `AnimationViewerApp.cpp`,
  `Source/Tools/AnimationViewer.*`, [Viewer Tools](../how-to/tools/animation-particle-viewers.md).
- Particle inspection: `ParticleViewerApp.cpp`,
  `Source/Tools/ParticleViewer.*`, [Viewer Tools](../how-to/tools/animation-particle-viewers.md), and
  [Particle Format](../how-to/content/particle-format.md).
- Sprite-geometry inspection: `GeometryViewerApp.cpp`,
  `Source/Tools/GeometryViewer.*`, [Viewer Tools](../how-to/tools/animation-particle-viewers.md#geometry-review-workflow), and
  [Image Format](../how-to/content/image-format.md#object-geometry-and-angles).
- Tests: `TestingApp.cpp`, `FuzzingApp.cpp`, [Source/Tests README](../../../Source/Tests/README.md),
  and [Testing](../../Testing.md).

## Documentation rule

When adding or changing an application entry point:

1. Update `BuildTools/cmake/stages/Applications.cmake` or its helpers if target
   creation changes.
2. Update this file with the entry point's role.
3. Update a focused subsystem doc if runtime behavior changes.
4. Update `BuildTools/PackageInterface.json` when package roles or compatibility
   change.
5. Validate through the embedding project's relevant preset/target instead of
   assuming one universal target name.
