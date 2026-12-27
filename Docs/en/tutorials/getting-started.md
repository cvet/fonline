---
layout: default
title: Getting Started with FOnline Engine
locale: en
document_id: getting-started
permalink: /Docs/en/tutorials/getting-started.html
---

# Getting Started with FOnline Engine

Choose a starting point by what is already on disk. A checkout of the
Engine repository includes runnable examples. A game repository supplies
its own presets, assets and scripts.

## Mental model

A typical game keeps FOnline in an `Engine/` submodule. The game's
`CMakeLists.txt` selects features and application targets. Its `.fomain`
selects settings and resource packs. FOnline generates bindings for
that build, bakes the selected inputs and runs the result in the
appropriate applications.

| You have | Start here | Check before continuing |
|---|---|---|
| An Engine checkout | Follow the lessons below | Each example has its own `CMakeLists.txt` and a local `Engine/` link |
| An existing game | Use its build guide and [trace the generated files](../how-to/build/generated-content.md) | Confirm the Engine revision, preset, script backend and working directory |
| A working build and an idea | [Choose a mechanic](../how-to/mechanics/index.md) or [change content](first-content.md) | Identify the authoritative state, who sees it and how to verify it |
| An Engine change | [Source tree](../contributing/source-tree/) and [contract changes](../contributing/contract-change-management.md) | Find the consuming role, generated surface and focused test |

## First reading path

1. [Run a server without a window](first-project.md). In `MinimalProject`,
   make a script call a native extension and inspect the startup markers.
2. [Connect a desktop client](first-client.md). Switch to `MinimalMultiplayer`
   and trace one request across the client/server boundary.
3. [Rename an item](first-content.md) in that same project and check the
   English and Russian names through the client.
4. [Add an automated check](first-test.md) and deliberately break an
   assertion to learn how to read the failure report.

Keep the examples intact as references for your own project. See the
[repository overview](../../../README.md), [Source guide](../../../Source/README.md)
and [BuildTools guide](../../../BuildTools/README.md) when you need the
implementation or build stages behind a lesson.

## Common tasks

### I want to create or inspect a game project

[Create a repository](../how-to/project/create-repository.md) from a working
example. [Embedding FOnline](../how-to/build/embedding-project.md) explains
how to register game-owned sources and dependencies. For an existing
repository, follow the [Engine upgrade guide](../how-to/migration/engine-upgrade.md)
before changing the submodule revision.

### I want to build or run tests

Start with [Build Workflow](../how-to/build/). Prefer the embedding project's presets and tasks. Engine-only assumptions are easy to get wrong because actual target names, package names, and generated API files are project-dependent.

### I want to work on gameplay scripts

Compare [backend requirements](../explanation/scripting-runtime/choosing-a-backend.md)
and [script lifecycles](../explanation/scripting-runtime/). A project can
enable several backends. Follow the guide for the files you are editing.

- [AngelScript](../how-to/scripting/style-and-refactoring.md) covers `.fos` modules.
- [Managed C#](../how-to/scripting/managed-csharp.md) covers `.cs` assemblies, async access and analyzers.
- [Native C++ scripting](../how-to/scripting/native-cpp.md) compiles
  `.cppm` and `.ixx` modules during baking. `FO_NATIVE_SCRIPTING` defaults to `OFF`.
- [Native extensions](../how-to/native-extensions.md) are C++ sources
  linked into selected Engine targets. This is how the first server exposes
  a method to AngelScript.

### I want to debug native code

Use [Native, AngelScript, and Managed Debugging](../troubleshooting/debugging.md). It covers symbols, mixed stacks, crash diagnostics, native debugger behavior, AngelScript live attach, Managed diagnostics, and validation boundaries.

### I want to work on Web or Android

Use the platform docs:

- [Web Build, Packaging, and Browser Debugging](../how-to/platforms/web-debugging.md)
- [Android Build, Packaging, and Device Debugging](../how-to/platforms/android-debugging.md)

### I want to work on updater/runtime split

Use [Client Runtime Split and Updater](../explanation/runtime/client-updater.md). The client host/runtime ABI and updater protocol are subtle enough that they should not be reconstructed from code alone.

### I want to change script/native nullability

Use [Nullability](../contributing/coding-contracts/nullability.md). Keep C++ annotations, generated AngelScript/Managed types, runtime checks, and analyzers aligned.

## Documentation rule

Keep docs close to ownership:

- Engine-wide reusable behavior -> `Engine/Docs/`.
- Engine source-tree or build-tool entry points -> `Engine/Source/README.md`, `Engine/BuildTools/README.md`, or focused files under `Engine/Docs/`.
- Game-specific behavior -> the embedding project's `Docs/`.

When changing behavior, update the owning doc in the same change. Do not leave a reader to infer new rules from code.
