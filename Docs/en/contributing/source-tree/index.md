---
layout: default
title: Source Tree Guide
locale: en
document_id: source-tree
permalink: /Docs/en/contributing/source-tree/
---

# Source Tree Guide

This guide explains where to start when navigating `Source/`. It complements the shorter [Source README](../../../../Source/README.md).

## Quick routing

- Changing executable startup or target entry points: `Source/Applications/` and [Applications](../../reference/applications.md).
- Changing low-level platform/utilities: `Source/Essentials/`.
- Changing shared entity/property/map/config/network primitives: `Source/Common/`.
- Changing client-side runtime or views: `Source/Client/`.
- Changing authoritative world/server behavior: `Source/Server/`.
- Changing scripting integration or script-visible native methods: `Source/Scripting/`.
- Changing developer tools, baking, Mapper, or viewers: `Source/Tools/`.
- Changing application/window/rendering abstraction: `Source/Frontend/`.
- Looking for behavior examples or regression coverage: `Source/Tests/`.

Route to the owning directory first. Before naming a concrete file, helper, or
target, verify its exact spelling in the current source inventory; adjacent
backend names and project-generated executable names are not safe templates.

For developer tools, distinguish a baker implementation in `Source/Tools/`
from its build orchestration. Missing generated files and codegen dependency
repair belong to `BuildTools/cmake/stages/Codegen.cmake` and
`BuildTools/cmake/helpers/EnsureCodegenOutputs.cmake.in`, not the baker or Mapper
runtime. Follow the [BuildTools pipeline](../../reference/cmake-and-buildtools/pipeline.md)
for that boundary; change the native tool owner when its baked behavior changes.

## Native module layout

Use an adjacent `Name.h` + `Name.cpp` pair for a public native module whose header
is consumed by other units. Register both in the owning source lists in
[`EngineSources.cmake`](../../../../BuildTools/cmake/stages/EngineSources.cmake),
[`CoreLibs.cmake`](../../../../BuildTools/cmake/stages/CoreLibs.cmake), or the actual
application target in [`Applications.cmake`](../../../../BuildTools/cmake/stages/Applications.cmake).
Shared passive data and constants still have a `.cpp` anchor, as in
`ResourceDefaults.h` + `ResourceDefaults.cpp`. Supporting template/constexpr and
umbrella headers may use reviewed header-only exceptions.

Implementation-only units need no header. Remove headers included only by their
own `.cpp`; do not create empty anchors, shared-header wrappers or duplicated
generated script declarations solely to form a pair. Renderer, transport,
script-binding and entry-point implementations may therefore be `.cpp` only.
Keep source inventories unconditional within their owning target and use numeric
feature guards inside optional modules.

Run `python3 BuildTools/check_native_modules.py` after adding or moving modules.
It checks case-sensitive header pairs and registration in the source-inventory
owners, including the AngelScript directory alias and application library targets.
A `.cpp` without a header must still be registered. Comments and diagnostic strings
do not register sources. Reviewed header-only and special entry-point/generator
exceptions use exact paths and nonempty reasons in
[`NativeModuleExceptions.json`](../../../../BuildTools/NativeModuleExceptions.json),
schema `Version = 1`. Stale entries, wildcards, duplicate keys and complete-pair
exceptions fail. The two `Source/Common/*.template.cpp` files are generator inputs,
not compiled modules. Platform builds validate the effective CMake configuration.

The first include in a header is `#include "Common.h"`. A `.cpp` starts with its
case-exact same-directory same-stem header if present, otherwise `Common.h`.
Separate this include from following content by a blank line. If it is the sole
include at EOF, no extra empty line is added. License comments and `#pragma once`
may precede it; conditions do not change lexical include order.
Bootstrap headers cannot include `Common.h`: `Source/Common/Common.h` itself,
headers directly in `Source/Essentials/` and `Source/Common/ImGuiExt/ImGuiConfig.h`
preserve their dependency order. ImGui consumes its config through
`IMGUI_USER_CONFIG`; absence of a literal local include does not make it unused.

Native files end with exactly one newline: `text\n` or `text\r\n`. Missing EOL,
trailing spaces and additional empty lines at EOF are rejected. The formatter,
layout validator and ordinary Git whitespace checks agree on this convention.

Run `python3 BuildTools/check_native_source_layout.py` alongside the module check.
It checks owned `.h/.cpp` recursively in `Source/`, excluding the two generator
templates, and ignores fake directives in comments and string literals. Invalid
or empty scopes return nonzero. Embedding-project extensions use
`--root <project> --source-dir SourceExt --shallow` to avoid imported nested
libraries. Generated build output and `ThirdParty/` are outside authored scope.
Both validators and their regressions are required in CI. Also check
`--source-dir Examples` and `--source-dir BuildTools/validation-project`.

The sample `Examples/NativeExtensionSample/SourceExt/NativeExtensionCore.h` belongs
to a standalone C++ library built without Engine includes; it keeps its standard
library dependency and must not include `Common.h`. Its independent
`Tests/NativeExtensionCoreTest.cpp` starts with `NativeExtensionCore.h`. These exact
boundaries are validated from the Engine root and from the example's own repository
root (`--root Examples/NativeExtensionSample --source-dir SourceExt --shallow`); its
server extension follows the regular cpp-only rule.

## Native comment check

`check_native_source_layout.py --comments` adds the comment rules from the
[Engine agent instructions](../../../../AGENTS.md) to the layout check. Without
`--comments` the output and exit code are unchanged, so existing runs keep working.

| Rule | Reports |
| --- | --- |
| `comment-length` | A comment with more than two lines of prose. Adjacent whole-line `//` comments form one comment; a `///@` tag, code or a blank line ends it. Separator lines and `// field: ...` labels that match the next `///@ ExportValueType` layout do not count. |
| `comment-bookkeeping` | A tracker ID (`#1234`, `issue 42`, `PROJ-1234`), a date, a version or release marker (`since v1.2`, `added in 2026.1.4`), an author line, a history note (`the old implementation`) or a benchmark result (`2x faster`, `benchmarked at 3 ms`). Standard names such as `UTF-8`, `SHA-256` and `ECMA-335` are not tracker IDs. |
| `comment-period` | A concluding sentence that ends with a period, including trailing comments. Earlier sentences keep their punctuation, and an ellipsis is not a period. |

License banners, commented-out code, `clang-format`, `NOLINT` and `ReSharper`
directives and inline `/*name*/` annotations are exempt. Whether a comment explains
intent instead of narrating the code remains a review decision.

Engine CI runs the rules against a baseline that records the remaining Engine
findings with a reason per row; counts may only go down:

```bash
python3 BuildTools/check_native_source_layout.py --comments --comment-baseline BuildTools/audit_baselines/native_comments.tsv
```

A project checks its own extensions with its own baseline, because baseline paths
are relative to the checked root:

```bash
python3 Engine/BuildTools/check_native_source_layout.py --root . --source-dir SourceExt --shallow --comments --comment-baseline Tools/QualityBaselines/native_comments.tsv
```

`--write-comment-baseline <file>` writes the current counts with empty reasons,
which must be filled before the file loads; `--comments-report-only` prints the
findings and fails only on layout issues. The baseline format is shared with the
script checks and described in
[Check Script Bindings and AngelScript Hygiene](../../how-to/project/script-and-binding-checks.md#baselines-and-the-ratchet).

## `Source/Applications/`

Contains app and library entry points. Examples include client, server variants, Mapper, animation/particle/geometry viewers, baker, AngelScript compiler, Managed script baker, and testing app wrappers. `NativeScriptLinkedLibrary.cpp` is the entry of a statically linked native script library. Build target wiring is in `BuildTools/cmake/stages/Applications.cmake`.

See [Applications](../../reference/applications.md).

## `Source/Essentials/`

Low-level reusable primitives. Current files include logging, core helpers, compression, containers, serialization, filesystem, exception handling, memory system, sockets, platform helpers, stack traces, string utilities, strong types, time helpers, and worker threads.

This layer should not grow game-specific rules. It should remain usable by every runtime side.

## `Source/Common/`

Shared runtime code used by client/server/tools/scripts. Key areas include:

- Engine base and shared setup: `EngineBase.*`, `Common.*`.
- Entities/properties/prototypes: `Entity.*`, `EntityProperties.*`, `EntityProtos.*`, `Properties.*`, `ProtoManager.*`.
- Maps and movement: `MapLoader.*`, `Geometry.*`, `Movement.*`, `PathFinding.*`, `LineTracer.*`.
- Networking primitives: `NetBuffer.*`, `NetworkUdp.*`, `RemoteCall.*`, and the shared updater file-list parser `UpdateDescriptor.*`.
- Channel security: `SecureChannel.*` over `NoiseProtocol.*`; see [Authority and Networking](../../explanation/authority-and-networking/).
- Agent interface host shared by applications: `AgentHost.*`; see [Agent Protocol](../../how-to/agent-protocol.md).
- Config/data access: `ConfigFile.*`, `DataSource.*`, `ResourcePack.*`, `ResourceIndex.*`, `FileSystem.*`, `CacheStorage.*`.
- Shared presentation metadata and resources: `AnimationInfo.*`, `ModelBounds.*`, `ResourceDefaults.*`, `SpriteResource.*`.
- Script bridge: `ScriptSystem.*`.

If a change is reusable and shared by both client and server, it likely starts here.

## `Source/Client/`

Client-side runtime and presentation-facing state. It includes client startup/composition, connection handling, resource management, views for critters/items/maps/locations/player state, sprite/model/effect/font managers, render targets, and network-client transport variants. Polygonal sprite submission is owned by `DefaultSprites.*`; automatic model frame/view projection is isolated in `ModelSpriteLayout.*`. TrueType face binding, the default font, glyph sheets, measurement, wrapping, and glyph drawing are routed through `FontManager.*` and `FontRasterizer.*`, and [Font Format](../../how-to/content/font-format.md).

Pure sprite-cycle accumulation, projection, phase transfer, frame selection and visual compensation live in `AnimationMovement.*`; `CritterHexView.*` owns the active sheet, movement context and anchor lifecycle.

Keep authoritative game-state decisions out of the client unless the server contract and validation are documented.

## `Source/Server/`

Authoritative runtime. It includes server startup/composition, players, critters, items, maps, locations, entity managers, data validation, database backends, network-server transport variants, server connections, the worker pool (`WorkerPool.*`), entity locking (`EntitySync.*`), visibility hooks (`ServerHooks.*`), and updater backend support.

Server behavior is usually where persistence, validation, and authoritative entity lifecycle questions start.

Three modules own what a node of a [server network](../../explanation/runtime/server-network.md) holds. `NodeProtocol.*` decides which request to the database comes next and what its answer means; it uses neither a database nor threads. `ServerNode.*` runs these requests, answers the engine and gives parts and roles back in the background; on a single server it makes no requests. `NodeDirectory.*` owns the lock file and the token file in the directory of the node.

## `Source/Scripting/`

Script integration and script-visible native method registration. `AngelScript/`, `Managed/`, and `Native/` hold the three backends. `Managed/` also owns C# CoreScripts, analyzers, runtime hosting, and backend tests. `Native/` owns the C boundary, the module SDK, the role manifest, and the library host of the optional C++20-module backend. Registration files are grouped by runtime side and entity type, such as common/client/server global methods and critter/item/map/player methods. Start with [Scripting](../../explanation/scripting-runtime/) and use [Managed C# Scripting](../../how-to/scripting/managed-csharp.md), [Native C++ Scripting](../../how-to/scripting/native-cpp.md), or [AngelScript Style and Refactoring](../../how-to/scripting/style-and-refactoring.md) for the selected backend.

Use [Nullability](../../../Nullability.md) when changing nullable script/native signatures.

## `Source/Tools/`

Developer and build-time tools. Current tool files include baker classes,
audio/config/effect/image/map/metadata/model/particle/proto/script/text bakers, Mapper, AnimationViewer,
ParticleViewer, GeometryViewer, and the Mapper-hosted SPARK particle editor. The current tree
has no generic Editor or AssetExplorer implementation.

Cross-baker reporting is owned by `BakingReport.*`. Polygonal 2D geometry is
isolated in `SpriteMeshing.*`, while model animation bounds are calculated by
`ModelBoundsCalculator.*`; their container integration remains in the owning
image/model bakers.

Build/resource pipeline docs should cite these files and the CMake stage that invokes them rather than guessing from app names.
Particle authoring has a dedicated `ParticleBaker`: route `.spark`/`.spk`, `.efkproj`/`.efk`, backend options, SPARK registry/editor, Effekseer compilation, measured bounds, runtime framing, and client integration work through [Particle Format](../../how-to/content/particle-format.md).
Focused critter-animation and baked-particle inspection routes through
[Viewer Tools](../../how-to/tools/animation-particle-viewers.md).
TrueType faces likewise have no dedicated baker: route raw-copy settings through `RawCopyBaker`, and face binding plus text layout through [Font Format](../../how-to/content/font-format.md). Bitmap fonts are authoring sources kept outside the Engine and every resource pack (the originals of the shipped faces live in the `fonline-historical-stuff` repository), converted to faces by `BuildTools/bitmap_font_to_ttf.py`.

## `Source/Frontend/`

Application and rendering abstraction. It contains `Application*.cpp` variants and the Direct3D, OpenGL, Vulkan, SDL_GPU, and null rendering backends, and shared rendering interfaces.

This layer is relevant for native client startup, headless modes, testing, Web, and Android platform notes.

## `Source/Tests/`

The tests are the executable knowledge base for many engine subsystems. File names are grouped by subsystem (`Test_Geometry.cpp`, `Test_NetBuffer.cpp`, `Test_DataBase.cpp`, `Test_AngelScript*.cpp`, `Test_ManagedScript*.cpp`, `Test_NativeScripting.cpp`, etc.). Expand the [Source/Tests README](../../../../Source/Tests/README.md) when adding new test categories, and reconcile [Testing](../../../Testing.md) against the current runner and generated targets.

## Navigation anti-patterns

- Do not infer target names from one embedding project and document them as universal engine names.
- Do not put game-specific behavior into engine docs unless clearly labelled as an example.
- Do not document generated output as hand-authored source.
- Do not change source-tree READMEs into large manuals; use focused `Docs/` pages and link to them.

## Adjacent optional modules

`Common/DataSource-*`, `Server/DataBase-*`, `Tools/ImageBaker-*` and `Tools/AudioBaker-*` are adjacent `.h/.cpp` pairs with internal numeric guards and unconditional registration/includes. Coordinators retain dispatch; `ImageImport` owns frames/context, `DataBaseSerialization` owns JSON/CBOR, and Mongo owns BSON. `Server/DataBase` owns the commit queue and the storage contract, `Server/DataBaseRecoveryLog` the recovery files, and `Server/IdSequence` the blocks of entity ids taken from the storage. [Component selection](../../how-to/build/project-configuration.md#optional-native-components) lists modules, roles and dependencies.
