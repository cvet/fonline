---
layout: default
title: FOnline Engine Documentation
locale: en
document_id: documentation-home
permalink: /Docs/en/
---

# FOnline Engine Documentation

## Start here

The tutorials use two independent games inside the Engine checkout.
**Start in the directory named by each lesson.** Each game has its own
`CMakeLists.txt`, `.fomain` and build directory.

1. [Prepare your tools](how-to/project/workstation-setup.md), then
   [run the headless server](tutorials/first-project.md). [MinimalProject](../../Examples/MinimalProject/README.md)
   calls a native extension from AngelScript and shuts down. The smoke target launches only the server.
2. Switch to [MinimalMultiplayer](../../Examples/MinimalMultiplayer/README.md).
   [Connect a client](tutorials/first-client.md), [rename the supply item](tutorials/first-content.md)
   and [make a test fail and pass](tutorials/first-test.md) in this same project.
3. [Create a game repository](how-to/project/create-repository.md) when you are ready
   to own the configuration and content. [Getting Started](tutorials/getting-started.md)
   explains what to keep on each side of the game and Engine boundary.

Already working in a project? Follow a row from left to right.

| Task | Understand the mechanism | Make the change | Check the result |
|---|---|---|---|
| Implement a player action | [Authority](explanation/authority-and-networking/) | [Validate the action](how-to/mechanics/validated-action.md) | [Test both roles](how-to/testing/gameplay-and-integration.md) |
| Add a map item | [Choose a presentation](explanation/content-pipeline/choosing-item-presentation.md) | [Define the prototype](how-to/content/prototype-format.md) and [edit the map](how-to/tools/mapper-interactive.md) | [Check the bake](explanation/content-pipeline/baking.md) and [package](how-to/release/packaging.md) |
| Upgrade an existing game | [Review migrations](reference/changelog.md) | [Update the pin](how-to/migration/engine-upgrade.md) | [Check old saves](how-to/project/data-migrations.md) and [client updates](explanation/runtime/client-updater.md) |
| Expose a script method | [Choose an owner](explanation/architecture/) | [Extend the game](how-to/native-extensions.md) or [change Engine metadata](reference/metadata/index.md) | Run the [starter](tutorials/first-project.md) for a game export. For Engine, [check the API](reference/script-api/index.md) and [compare contracts](contributing/contract-change-management.md) |

If a command fails, start with [setup problems](troubleshooting/setup.md),
[log locations](reference/runtime/log-files.md) or [debugging](troubleshooting/debugging.md).

## Build and ship a game

- [Embedding Project](how-to/build/embedding-project.md) defines the repository
  boundary between a game and its pinned Engine revision.
- [Project Configuration](how-to/build/project-configuration.md) covers
  `.fomain`, resource packs, sub-configs, overrides, and validation.
- [Build Workflow](how-to/build/index.md) covers presets, prerequisites, target
  selection, and the normal configure/build loop.
- [Generated Content Workflow](how-to/build/generated-content.md) gives the
  dependency order for codegen, scripts, resources, metadata, docs, and site
  artifacts.
- [Support Matrix](reference/platforms/support-matrix.md) separates build checks,
  process tests, source capabilities and project qualification.
- [Packaging and Release](how-to/release/packaging.md) owns package declarations,
  payloads, provenance, signing boundaries, acceptance, publication, and
  rollback.
- [Security and Secrets](how-to/release/security-and-secrets.md),
  [Release Operations](how-to/release/operations.md), and
  [Backup and Recovery](how-to/release/backup-and-recovery.md) cover the reusable
  operational boundaries around a release.
- [Engine Upgrade Guide](how-to/migration/engine-upgrade.md) defines full-range
  revision reconciliation, compatibility review, regeneration, and rollback.

## Run a game project

- [Project Lifecycle](how-to/project/index.md) routes a game team from
  workstation preparation through repository creation, editor setup, quality
  gates, continuous integration, data migrations, Engine updates and releases.
- [Prepare a Workstation](how-to/project/workstation-setup.md),
  [Create a Game Repository](how-to/project/create-repository.md), and
  [Troubleshoot Project Setup](troubleshooting/setup.md) cover the first day.
- [Choose a Script Backend](explanation/scripting-runtime/choosing-a-backend.md),
  [Choose How to Represent Game Data](explanation/entity-and-property-model/choosing-a-representation.md) and
  [Choose How to Build Map Items](explanation/content-pipeline/choosing-item-presentation.md)
  support the early design decisions.
- [VS Code Workspace](how-to/project/vscode-workspace.md) documents the Engine's
  FOnline Tools and AngelScript debugger extensions and the task graph they read.
- [Quality Gates](how-to/project/quality-gates.md),
  [Project Tests](how-to/project/project-tests.md), and
  [Continuous Integration](how-to/project/continuous-integration.md) keep a
  project healthy; [Data Migrations](how-to/project/data-migrations.md),
  [Versioning and Releases](how-to/project/versioning-and-releases.md), and
  [Runtime and Tool Log Files](reference/runtime/log-files.md) cover change and
  operation.
- [AI-Assisted Maintenance](how-to/project/ai-assisted-maintenance.md) is an
  optional pattern for teams that work with AI coding agents.

## Build game mechanics

[Build Game Mechanics](how-to/mechanics/index.md) covers persistent character
state, validated actions, timers that survive a restart and moving an item
between two locked holders. `Examples/MechanicsSandbox` runs the AngelScript
scenarios. The Managed C# examples are checked for declaration parity separately.

## Author content

- [Prototype Format](how-to/content/prototype-format.md)
- [Map Format](how-to/content/map-format.md)
- [Model Format](how-to/content/model-format.md) and
  [Model Animation](how-to/content/model-animation.md)
- [Image and Sprite Formats](how-to/content/image-format.md) and
  [Sprite Root Motion](how-to/content/sprite-root-motion.md)
- [Choose How to Build Map Items](explanation/content-pipeline/choosing-item-presentation.md)
  compares items built without and with sprite geometry
- [Text and Localization](how-to/content/text-and-localization.md)
- [Effect Format](how-to/content/effect-format.md)
- [Particle Format and Runtime](how-to/content/particle-format.md)
- [Font Formats and Text Layout](how-to/content/font-format.md)
- [Audio](how-to/content/audio.md) and [Video](how-to/content/video.md)

Each guide links to its generated reference when the engine owns a declarative
grammar or machine-readable contract. A game owns its concrete catalogs,
balance, quests, dialog content, visual policy, and localization policy.

## Understand the runtime

- [Engine Architecture](explanation/architecture/index.md) and
  [Source Tree](contributing/source-tree/index.md) explain where behavior belongs.
- [Entity and Property Model](explanation/entity-and-property-model/index.md),
  [Maps, Movement, and Geometry](explanation/maps-and-movement.md),
  [Authority and Networking](explanation/authority-and-networking/index.md), and
  [Persistence](explanation/persistence/index.md) — the database facade, commit
  queue, backend-consistent snapshots, and recovery logs — describe the reusable
  world model.
- [Client Runtime](explanation/runtime/client.md),
  [Server Runtime](explanation/runtime/server.md),
  [Frontend and Rendering](explanation/rendering/index.md),
  [Client Runtime Split and Updater](explanation/runtime/client-updater.md), and
  [Resource Delivery on Demand](explanation/runtime/resource-delivery.md) cover
  the process and presentation layers.
- [Scripting Runtime](explanation/scripting-runtime/index.md),
  [Managed C# Scripting](how-to/scripting/managed-csharp.md),
  [Native C++ Scripting](how-to/scripting/native-cpp.md),
  [Script Lifecycle and Concurrency](how-to/scripting/lifecycle-and-concurrency.md),
  [AngelScript Style and Refactoring](how-to/scripting/style-and-refactoring.md),
  and [Remote Calls](reference/scripting/remote-calls.md) define the reusable
  scripting contract.
- [Frontend and Rendering](explanation/rendering/index.md) covers Engine-native
  rendering and input primitives; high-level GUI libraries are project-owned.

## Use tools and validate changes

- [Mapper Interactive Manual](how-to/tools/mapper-interactive.md) covers daily
  map editing, history, save discipline, and visible review.
- [Mapper Tools](how-to/tools/mapper.md) covers mapper lifecycle, script
  automation, deterministic screenshots, and headless integration.
- [Particle Authoring Tools](how-to/tools/particle-authoring.md) and
  [Animation and Particle Viewers](how-to/tools/animation-particle-viewers.md)
  cover focused visual inspection.
- [Gameplay and Integration Testing](how-to/testing/gameplay-and-integration.md),
  [Testing](contributing/testing/index.md), [Debugging](troubleshooting/debugging.md),
  and [Profiling](how-to/quality/profiling.md) route changes to appropriate
  evidence.
- [Agent Protocol](how-to/agent-protocol.md), the
  [runnable protocol sample](../../Examples/AgentSample/README.md), and the
  [MCP gateway](how-to/project/agent-mcp.md) define the Engine agent interface
  for automation and AI clients and its security boundary.

## Reference

- [Applications](reference/applications.md) lists executable and library entry
  points.
- [CMake Project Interface](reference/cmake/index.md) contains exact options,
  stages, hooks, and project-facing helpers.
- [BuildTools CLI](reference/buildtools/index.md) and
  [Helper CLI](reference/helper-cli/index.md) contain parser-backed commands,
  arguments, defaults, choices, and exact help output.
- [Generated API and Metadata](reference/metadata/index.md) explains the
  source-annotation, code generation, generated-model, and publication pipeline.
- [Essentials](reference/native/essentials.md) defines the native foundation
  layer, its strict include order, allocation vocabulary, and subsystem map.
- [Public Contract Index](reference/public-contract/index.md) routes all generated contract
  domains and their stability labels.
- [Script API Method Ownership](reference/script-api/method-ownership.md) maps
  native script exports by runtime side and receiver family.
- [Native Extension Reference](reference/native-extension/index.md) covers roles,
  hooks, fallbacks, and generated bindings.
- [Platform Support Matrix](reference/platforms/support-matrix.md) records the
  evidence behind support claims.

Canonical machine-readable models live under [`Docs/generated/`](../generated/).
Website AI readers should start with [`llms.txt`](https://fonline.ru/llms.txt), use
[`docs-manifest.json`](https://fonline.ru/docs-manifest.json) for stable document metadata,
and load [`llms-full.txt`](https://fonline.ru/llms-full.txt) only when a bounded standalone
corpus is appropriate.

## Maintain the engine and documentation

- [Documentation Maintenance](contributing/documentation/index.md) defines
  source ownership, revision reconciliation, regeneration order, and review
  evidence.
- [Translation Workflow](contributing/documentation/translation.md) defines the
  English source, Russian mirror, glossary, freshness hashes, and code parity.
- [Site Publication](contributing/documentation/site-publication.md) defines the
  GitHub Pages/Jekyll route, local preview, rendered artifact, and `fonline.ru`
  production checks.
- [Contract Change Management](contributing/contract-change-management.md)
  classifies generated-model changes and breaking-change dispositions.
- [Documentation Snippet Validation](contributing/documentation/snippets.md) and
  [AI Documentation Evaluation](contributing/documentation/ai-evaluation.md)
  define executable examples and retrieval/evidence quality gates.
- [Native class layout](contributing/coding-contracts/class-layout.md) and
  [Third-Party Maintenance](contributing/third-party/) own low-level contributor
  conventions.

The active production roadmap and verification history remain in
[`Docs/ProductionDocumentationPlan.md`](https://github.com/cvet/fonline/blob/master/Docs/ProductionDocumentationPlan.md),
[`Docs/_meta/DocumentationBacklog.md`](https://github.com/cvet/fonline/blob/master/Docs/_meta/DocumentationBacklog.md), and
[`Docs/_meta/DocumentationVerificationReport.md`](https://github.com/cvet/fonline/blob/master/Docs/_meta/DocumentationVerificationReport.md)
until their planned `_meta/` migration has durable redirects.

## Ownership boundary

Engine documentation owns reusable runtime behavior, tools, build and platform
contracts, formats, generated APIs, and native/script conventions. An embedding
project owns concrete game content, product rules, deployment policy, service
credentials, and project-specific commands.

Normative Engine procedures must be executable from an Engine checkout and must
not depend on Last Frontier, TLA, or another project's files. External projects
may provide version-pinned evidence, but reusable helpers and regressions cited
as the source of an Engine guarantee belong in this repository.

Checkout agents start with [AGENTS.md](../../AGENTS.md) and source guides; website retrieval bundles are optional build outputs.
