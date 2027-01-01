---
layout: default
title: FOnline Engine Build Tools
permalink: /BuildTools/README.html
locale: en
document_id: buildtools-readme
---

# FOnline Engine build tools

## Build scripts

Builds normally start in an embedding project. Use [Build Workflow](../Docs/en/how-to/build/) for the supported workflow and this file for BuildTools-specific commands and environment inputs.

The exact main `buildtools.py` command surface is generated from its executable parser. Browse the [BuildTools CLI reference](../Docs/en/reference/buildtools/index.md) or the [canonical JSON model](../Docs/generated/cli.json) instead of maintaining a separate command inventory.

`buildtools.py` requires Python 3.12 or newer (`MIN_PYTHON_VERSION`; it passes `onexc=` to `shutil.rmtree`). Every command, `host-check` included, first compares the running interpreter with that floor and stops with `BuildTools requires Python 3.12 or newer, but <path> is Python <version>`; a Python 2 interpreter cannot parse the file and stops with a `SyntaxError`. The wrappers choose an interpreter that meets the floor: the `.sh` scripts source `find-python.sh`, which tries `python3`, then the newest `python3.N` on `PATH`, then `python`; the `.cmd` scripts call `find-python.cmd` and `prepare-win-workspace.ps1` probes the same way, trying `py -3` and then `python`. When no candidate qualifies, the wrapper exits with `Python 3.12 or newer not found`.

Engine-owned helper scripts use a separate manifest-backed surface. Browse the [helper CLI reference](../Docs/en/reference/helper-cli/index.md) or [canonical JSON model](../Docs/generated/helper-cli.json) for codegen, Mono compilation, coverage, gameplay-test orchestration, Windows 7 import validation, Android-device, local-web-server, and MSI commands. The executable parsers own syntax; `HelperCliInterface.json` owns purpose, audience, invocation owner, and the explicit boundary from the main CLI and packager.

`gameplay_test_runner.py` executes checked multi-process smoke manifests with readiness, required/forbidden markers, one scenario deadline, cleanup, and a compact JSON report. Its reusable testing contract and real headless server/client proof are documented in [Gameplay and Integration Testing](../Docs/en/how-to/testing/gameplay-and-integration.md).

`agent_client.py` is the standard-library reference client for the experimental Engine agent protocol: it discovers hosts through their endpoint files and calls tools, operations, resources, and events. It reads tokens from an environment variable, refuses remote endpoints without explicit opt-in, and is exercised by [Agent Protocol](../Docs/en/how-to/agent-protocol.md) plus the runnable [protocol sample](../Examples/AgentSample/README.md). The `agent_mcp` package serves agent hosts to MCP clients over stdio and launches application roles with the host enabled; see the [agent MCP gateway](../Docs/en/how-to/project/agent-mcp.md).

Package declarations and payload capabilities implemented by `package.py` are modeled in `PackageInterface.json`, checked against the implementation, and rendered in the [package interface reference](../Docs/en/reference/packages/index.md). An embedding project's concrete `DefinePackage(...)` matrix remains project-owned.

Native-extension roles and hooks are modeled in `NativeExtensionInterface.json`, checked against current CMake/codegen behavior, and rendered in the [native-extension reference](../Docs/en/reference/native-extension/index.md). Authoring and compatibility guidance lives in [Native Extensions](../Docs/en/how-to/native-extensions.md).

Prototype grammar and validation rules are versioned in `PrototypeFormatInterface.json`; `docs_prototype_format.py` validates live parser/baker anchors, derives the built-in metadata property catalog, and renders the [prototype-format reference](../Docs/en/reference/prototype-format/index.md). Authoring and migration guidance lives in [Prototype Format](../Docs/en/how-to/content/prototype-format.md).

Map grammar, placement ownership, mapper normalization, and side-specific bake rules are versioned in `MapFormatInterface.json`; `docs_map_format.py` validates live loader/baker/mapper anchors, derives the built-in Map/Critter/Item property catalog, and renders the [map-format reference](../Docs/en/reference/map-format/index.md). Authoring guidance lives in [Map Format](../Docs/en/how-to/content/map-format.md).

Model-description grammar, mesh inputs, composition rules, and compile-time limits are versioned in `ModelFormatInterface.json`; `docs_model_format.py` compares all accepted spellings with `ModelDescriptionParser::ParseToken` and renders the [model-format reference](../Docs/en/reference/model-format/index.md). Authoring guidance lives in [Model Format](../Docs/en/how-to/content/model-format.md).

Text-pack syntax, language normalization, prototype `$Text`, runtime lookup, and renderer color tags are versioned in `TextFormatInterface.json`; `docs_text_format.py` validates live source anchors, derives language defaults and generated prototype pack names, and renders the [text-format reference](../Docs/en/reference/text-format/index.md). Authoring guidance lives in [Text and Localization](../Docs/en/how-to/content/text-and-localization.md).

Effect sections, pass/render state, built-in shader resources, backend outputs, runtime caching, and script control are versioned in `EffectFormatInterface.json`; `docs_effect_format.py` validates live baker/renderer/runtime anchors, derives compile-limit defaults, and renders the [effect-format reference](../Docs/en/reference/effect-format/index.md). Authoring guidance lives in [Effect Format](../Docs/en/how-to/content/effect-format.md).

Image source formats, FOFRM composition, legacy filename selectors, baked sprite records, stock runtime factories, atlases, caches, and validation are versioned in `ImageFormatInterface.json`; `docs_image_format.py` validates live baker/client/test anchors, derives both extension registries, and renders the [image-format reference](../Docs/en/reference/image-format/index.md). Authoring guidance lives in [Image And Sprite Formats](../Docs/en/how-to/content/image-format.md).

Particle XML, registered SPARK objects, `SparkQuadRenderer`, editor behavior, raw-copy delivery, runtime caches/render paths, and integrations are versioned in `ParticleFormatInterface.json`; `docs_particle_format.py` derives the live registry, descriptors, editor coverage, extensions, and settings and renders the [particle-format reference](../Docs/en/reference/particle-format/index.md). Authoring guidance lives in [Particle Format And Runtime](../Docs/en/how-to/content/particle-format.md).

TrueType face binding, the default font, colored faces, the bitmap-font converter, text layout, rendering flags, inline colors, and validation are versioned in `FontFormatInterface.json`; `docs_font_format.py` validates binding, resource, enum, atlas, cache, converter, and shipped-face anchors and renders the [font-format reference](../Docs/en/reference/font-format/index.md). Authoring guidance lives in [Font Format And Text Layout](../Docs/en/how-to/content/font-format.md).

WAV/Ogg baking, Vorbis runtime decoding, playback handles and spatial updates, exact-path identity, mixing, and silent/headless behavior are versioned in `AudioInterface.json`; `docs_audio.py` derives live baker, resource, decoder, frontend, setting, and test evidence and renders the [audio reference](../Docs/en/reference/audio/index.md). Authoring guidance lives in [Audio Resources and Playback](../Docs/en/how-to/content/audio.md).

Ogg/Theora delivery, whole-resource decoding, fullscreen queue/input/music
behavior, embedded playback, rendering, and validation gaps are versioned in
`VideoInterface.json`; `docs_video.py` derives live decoder, client, script,
rendering, raw-copy, dependency, and test evidence and renders the
[video reference](../Docs/en/reference/video/index.md). Integration guidance lives in
[Video Resources and Playback](../Docs/en/how-to/content/video.md).

The Engine owns no high-level GUI library and generates no GUI runtime
reference. The ownership and validation route lives in
[GUI Integration Boundary](../Docs/en/how-to/runtime/gui.md); high-level GUI
libraries and declarative formats belong to embedding projects.

Public example ownership, ordering, exact Engine pins, compatibility lanes, governance files, source-staging exclusions, and release gates are versioned in `Examples/PublicRepositories.json`; `docs_examples.py` validates the shared overlay, materializes a clean review candidate only when the exact Engine checkout is clean and remote-reachable, emits the [public-example registry](../Docs/en/reference/public-examples/index.md), and verifies candidate external repositories before publication.

Validation scenarios can be run one at a time or batched in a single command:

```bash
Engine/BuildTools/validate.sh unit-tests
Engine/BuildTools/validate.sh android-arm64-client linux-client linux-server
```

The ordinary `unit-tests` validation target selects the native host toolchain: MSVC on Windows,
Xcode on macOS, and Clang on Linux. Sanitizer validators remain explicitly platform-specific.

BuildTools Python regression tests live under `Engine/BuildTools/tests/` and can be run directly:

```bash
pytest -q Engine/BuildTools/tests
```

Tests that run CMake configure, build or script steps share one subprocess timeout, `CMAKE_TIMEOUT_SECONDS` in `Engine/BuildTools/tests/_timeouts.py`: 600 seconds unless the `FO_TEST_CMAKE_TIMEOUT` environment variable sets another positive number of seconds. Raise it on a loaded host instead of editing individual tests.

## CMake layout

All internal CMake modules live under `Engine/BuildTools/cmake`.
The public entry point kept at the `Engine/BuildTools` root is `Init.cmake`; staged CMake implementation lives under `Engine/BuildTools/cmake/stages/` and helpers under `Engine/BuildTools/cmake/helpers/`.
`cmake/ProjectInterface.json` is the versioned documentation model for project options, stage order, entrypoints, hooks, and the selected helper surface. Configure-time authority remains in `Init.cmake` and the stage/helper files; the structural test rejects drift between them and the model. Browse the generated [CMake project-interface reference](../Docs/en/reference/cmake/index.md) or its [canonical JSON model](../Docs/generated/cmake.json) instead of copying declarations from stage implementation files. For project-owned targets and SDKs, use [Project-Local Dependencies](../Docs/en/how-to/native-extensions/project-dependencies.md); the current revision has no declared project-library helper and uses revision-pinned `FO_*_LIBS` integration state.
The executable opt-in starter project lives under `Engine/Examples/MinimalProject` and provides its own local validator. It is not a target in the current required Engine workflow.

## Documentation generators

- `docs_api.py` runs the existing `codegen.py` metadata parser in read-only mode, applies source-owned `///@ ApiContract` classifications, and writes/checks `Docs/generated/api.json`.
- `docs_api_diff.py` provides the native-symbol comparison layer, including overload families and source-owned stability.
- `docs_contract_diff.py` compares the native API, CMake, main CLI, package, helper CLI, native-extension, prototype-format, map-format, model-format, text-format, effect-format, image-format, particle-format, font-format, audio, video, and agent protocol models in one revision-pair report and enforces exact shared-ledger dispositions for baseline-public or model-contract breaks.
- `docs_public_api.py` writes/checks the canonical EN/RU contract indexes plus the root `PUBLIC_API.md` legacy route from all seventeen machine models and their generated human references; native inventory counts and default stability are never maintained by hand.
- `docs_external_evidence.py` validates the pinned Last Frontier/TLA discovery inventory, owner review policy, dispositions, priorities, Engine/planned targets, and deterministic internal report. With both exact checkouts it also proves every recorded path exists in the pinned commit through `git cat-file`.
- `docs_cmake.py` validates `cmake/ProjectInterface.json` and writes/checks `Docs/generated/cmake.json`, the English Markdown reference under `Docs/en/reference/cmake/`, and durable route pointers under `Docs/generated/cmake/`.
- `docs_cli.py` loads the executable `buildtools.py` `argparse` parser and writes/checks `Docs/generated/cli.json`, exact help-backed English Markdown under `Docs/en/reference/buildtools/`, and durable route pointers under `Docs/generated/cli/`.
- `docs_helper_cli.py` validates `HelperCliInterface.json`, proves complete `create_parser()` inventory coverage, and writes/checks `Docs/generated/helper-cli.json`, exact help-backed English Markdown under `Docs/en/reference/helper-cli/`, and durable route pointers under `Docs/generated/helper-cli/`.
- `docs_native_extension.py` validates the native role/hook documentation model against current CMake/codegen evidence and writes/checks `Docs/generated/native-extension.json` plus role, hook, and binding pages.
- `docs_prototype_format.py` validates `PrototypeFormatInterface.json` against live parser/baker sources, derives built-in entity/property applicability from metadata, and writes/checks `Docs/generated/prototype-format.json` plus syntax, property, and validation pages.
- `docs_map_format.py` validates `MapFormatInterface.json` against live loader/baker/mapper/runtime sources, derives Map/Critter/Item property and ItemOwnership data from metadata, and writes/checks `Docs/generated/map-format.json` plus syntax, property, baking, and validation pages.
- `docs_model_format.py` validates `ModelFormatInterface.json` against the live model parser, mesh baker, client runtime, limits, and tests, then writes/checks `Docs/generated/model-format.json` plus syntax, token, composition, asset, animation, and validation pages.
- `docs_text_format.py` validates `TextFormatInterface.json` against text-pack, baker, runtime, script API, settings, renderer, and test sources, then writes/checks `Docs/generated/text-format.json` plus syntax, language, prototype-text, runtime, and validation pages.
- `docs_effect_format.py` validates `EffectFormatInterface.json` against the effect baker, render-effect/runtime/cache/script API, backend conventions, project limits, and tests, then writes/checks `Docs/generated/effect-format.json` plus syntax, render-state, resource, baking, runtime, and validation pages.
- `docs_image_format.py` validates `ImageFormatInterface.json` against ImageBaker, FOFRM/import sources, stock client factory/sheet/atlas/cache behavior, and tests, then writes/checks `Docs/generated/image-format.json`, canonical English pages under `Docs/en/reference/image-format/`, and compatibility routes under `Docs/generated/image-format/`.
- `docs_particle_format.py` validates `ParticleFormatInterface.json` against raw-copy settings, SPARK XML/registry/descriptors, the Engine renderer, ParticleEditor, client runtime, script/model integrations, and tests, then writes/checks `Docs/generated/particle-format.json` plus XML, object, renderer, tooling, runtime, integration, and validation pages.
- `docs_audio.py` validates `AudioInterface.json` against AudioBaker conversion/passthrough, AudioManager indexing and Vorbis decoding, script playback handles and spatial updates, frontend conversion/mixing, headless behavior, and native-test inventory, then writes/checks `Docs/generated/audio.json` plus format, delivery, decoding, playback, and validation pages.
- `docs_video.py` validates `VideoInterface.json` against raw-copy settings, Ogg/Theora decoding, fullscreen queue/input/music/drawing, embedded script playback, renderer behavior, dependencies, and native-test inventory, then writes/checks `Docs/generated/video.json` plus format, delivery, decoding, fullscreen, embedded, and validation pages.
- `docs_agent_protocol.py` validates `AgentProtocol.json` against the reference client and the native agent host constants, then writes/checks `Docs/generated/agent-protocol.json` plus wire, method, scope/event, security, and integration/validation pages.
- `docs_package.py` validates the package documentation model and executable `package.py` parser, then writes/checks `Docs/generated/package.json` plus package reference pages.
- `docs_examples.py` validates `Examples/PublicRepositories.json` and the governance overlay, writes/checks `Docs/generated/public-examples.json` plus its registry page, materializes a source-ready example into a new clean candidate directory, and verifies external repository metadata, exact gitlink pins, required files, and provenance file bytes.
- `docs_reference.py` renders the canonical API model into GitHub Pages-compatible Markdown under `Docs/en/reference/script-api/` and `Docs/ru/reference/script-api/`, with durable route pointers under `Docs/generated/api/`.
- `docs_metadata.py` strictly decodes project-baked `Metadata.fometa-server/client`, verifies both sides agree, and writes/checks a project-owned remote-call JSON/Markdown catalog.
- `docs_inventory.py` writes/checks the independent export-method, native-test, and setting declaration inventory.
- `docs_localization.py` enforces complete bilingual coverage, the glossary, stable locale targets, normalized English hashes, exact translated fences, and language-preserving links, then writes/checks `docs-manifest.json#/translation_status`.
- `docs_description_translations.py` inventories reader-facing prose in 19 generated contract models, applies the reviewed stable-ID Russian overlay, rejects duplicate/unknown/stale/type-changing/code-changing records, and writes/checks `Docs/generated/description-translation-status.json`. The committed catalog enforces `complete`: every inventoried entry needs a current translation, otherwise the check fails.
- `docs_ai_delivery.py` projects `Docs/documentation-manifest.json` and canonical Markdown into root `llms.txt`, bounded `llms-full.txt`, and public `docs-manifest.json`; it normalizes content hashes and rejects stale, oversized, or non-deterministic output.
- `docs_site.py` resolves manifest-owned stable document IDs into checked localized Jekyll navigation data, bounded English and Russian static search indexes, and the public version/locale/legacy-route catalog; it rejects unknown/duplicate/omitted top-level pages, route collisions, ambiguous canonical targets, missing locale pairs, cross-locale search ownership, and oversized or stale output.
- `docs_ai_eval.py` validates the versioned standalone task set in `Docs/ai-evaluation.json` against the manifest and the same compact search model used by the browser, then writes/checks `Docs/generated/ai-evaluation-report.json` with ranks, evidence checks, success rate, and MRR.
- `docs_ai_model_eval.py` optionally runs isolated tasks through a local Ollama model, retaining exact input/prompt/model hashes, streamed raw attempts, evidence observations, and resumable task state under ignored `Workspace/ai-evaluation/`. It repeats bounded verbatim decision and query-relevant sections from retrieved candidate documents near the answer instruction while keeping the answer rubric hidden; it is a reviewed local evidence tool, not a CI dependency.
- `docs_ai_model_review.py` creates, finalizes, and validates compact semantic reviews for raw model-family runs; `--require-run` additionally proves the retained raw SHA-256 and embedded run metadata.
- `docs_snippets.py` inventories every fence in public/current/human documents, applies the language/harness contract from `SnippetPolicy.json`, writes/checks `Docs/generated/snippets.json`, and optionally requires the real Bash and PowerShell parsers without executing commands.
- `docs_diagrams.py` validates `DocumentationDiagrams.json`, owning-document alt/caption markup, source provenance, canvas bounds, node overlap, and local-only SVG safety; it writes/checks desktop/mobile SVG variants for three teaching diagrams plus `Docs/generated/diagrams.json` with exact hashes.
- `docs_screenshots.py` validates `DocumentationScreenshots.json`, exact PNG
  bytes/dimensions, owning-document alt/caption markup, capture environment,
  source provenance, and recapture triggers; it writes/checks
  `Docs/generated/screenshots.json` with exact image, manifest, and source
  hashes.
- `docs_site_artifact.py` validates the completed Jekyll `_site` tree against the route catalog and source artifacts. It rejects missing current/available-locale routes, altered or absent static endpoints, wrong canonical URLs/languages, missing accessibility landmarks/names, duplicate IDs, and broken links to publishable local resources; CI retains its JSON report.
- `docs-browser/audit.mjs` serves that completed `_site` tree locally and uses the lock-file-pinned Playwright Chromium plus axe-core to audit every route at desktop and mobile widths. It rejects WCAG 2.2 A/AA violations, runtime/resource errors, page-level horizontal scrolling, broken responsive layout, and keyboard failures in skip navigation, search, theme, copy, and the mobile focus-trapped drawer; CI retains JSON and screenshots.
- `docs_validate.py` validates the documentation manifest, local links/anchors, source ownership, Pages contract, and freshness of every generated artifact.

Run their focused tests and checks from the engine root. Public contract models, their generated Markdown references, reviewed SVG/PNG images and translations stay versioned and change only through their owning generators. `docs-manifest.json`, the `llms` endpoints, navigation/search indexes and validation catalogs are ignored build outputs: `docs_prepare.py` rebuilds them, with the public root endpoints under `Workspace/Documentation/`, as described in [Documentation](../Docs/en/contributing/documentation/index.md). Never edit generated output manually.

Materialize a review candidate only from a clean, remotely fetchable exact
Engine commit:

```bash
python BuildTools/docs_examples.py --stage-repository minimal-multiplayer --engine-revision "$(git rev-parse HEAD)" --output Workspace/fonline-minimal-multiplayer
```

```bash
python -m unittest discover -s BuildTools/tests -p "test_docs*.py"
cmake -P BuildTools/tests/validate_project_interface.cmake
cmake -P BuildTools/tests/validate_native_extension_interface.cmake
cmake -P BuildTools/tests/validate_package_interface.cmake
python BuildTools/docs_cmake.py --check
python BuildTools/docs_cli.py --check
python BuildTools/docs_helper_cli.py --check
python BuildTools/docs_native_extension.py --check
python BuildTools/docs_prototype_format.py --check
python BuildTools/docs_map_format.py --check
python BuildTools/docs_model_format.py --check
python BuildTools/docs_text_format.py --check
python BuildTools/docs_effect_format.py --check
python BuildTools/docs_image_format.py --check
python BuildTools/docs_particle_format.py --check
python BuildTools/docs_font_format.py --check
python BuildTools/docs_audio.py --check
python BuildTools/docs_video.py --check
python BuildTools/docs_agent_protocol.py --check
python BuildTools/docs_package.py --check
python BuildTools/docs_examples.py --check
python BuildTools/docs_public_api.py --check
python BuildTools/docs_external_evidence.py --check
python BuildTools/docs_inventory.py --check
python BuildTools/docs_localization.py --check --enforce-complete
python BuildTools/docs_description_translations.py --check
python BuildTools/docs_diagrams.py --check
python BuildTools/docs_screenshots.py --check
python BuildTools/docs_snippets.py --check --external
python BuildTools/docs_site.py --check
python BuildTools/docs_ai_eval.py --check
python BuildTools/docs_site_artifact.py --site-dir _site
npm ci --prefix BuildTools/docs-browser
npx --prefix BuildTools/docs-browser playwright install chromium
npm --prefix BuildTools/docs-browser run audit
python BuildTools/docs_ai_delivery.py --check
python BuildTools/docs_validate.py
```

### Effekseer project compiler

`Source/Tools/EffekseerCompiler.h/.cpp` is a native C++ module compiled into
`BakerLib`. For each fixed Editor-1.80.5 / project-version-3 `.efkproj`, it
validates the XML profile and returns raw `SKFE` bytes plus the referenced
textures, models, sounds, and curves. `ParticleBaker` calls the module directly
and validates every result with the vendored Effekseer Core before publishing.

`ParticleBaker` resolves dependency paths inside the project's physical
directory resource source and stores a per-effect path/size/write-time snapshot
below `<BakeOutput>/.baker-cache/Effekseer/`. The source project and dependency
snapshot independently invalidate the derived `.efk`; after compiler code
changes, use `ForceBakeResources`. A changed effect recompiles on demand without
invalidating unrelated effects in Mapper's focus-triggered resource reindex.

The compiler is not linked into or packaged with runtime clients. Native Baker
and Mapper hosts use it when derived resources are stale; Web clients consume
host-prebaked `.efk` resources.

### Effekseer Editor developer bundle

The pinned upstream Effekseer Editor is built as a standalone Windows win64
developer tool. It is independent of `FO_EFFEKSEER_PARTICLES` and is not
represented by an engine CMake option, application target, or universal
`buildtools.py build` target. Runtime builds therefore never acquire the
Editor toolchain or its Viewer/UI libraries.

Build and stage it through the shared auxiliary-tool entry point:

```powershell
$env:FO_OUTPUT = (Get-Location).Path
python Engine\BuildTools\buildtools.py build-auxiliary effekseer-editor Release
```

The script builds the managed .NET 10 UI and native Viewer/material tools in
isolated output directories, then stages a self-contained payload. Languages,
fonts, icons, meshes, `LICENSE_TOOL`, the material editor, and Direct3D
11/OpenGL material compilers are part of that payload. GIF recording is
disabled in this FOnline bundle, avoiding the otherwise unused libgd
dependency; ordinary editing and the interactive Editor preview remain
available.

The FOnline adaptation is source-first. Editor **Save** and **Save As** accept
only `.efkproj` and atomically write normalized UTF-8 XML without a BOM. The
Editor's stock preview is for authoring iteration; the embedding project's
Mapper preview remains the final validation path through FOnline's renderer
and capability gate.

The reusable package schema has no Effekseer-specific binary role. An embedding
project ships a separately staged tool through the generic package declaration
`INCLUDE <source-path-glob> <target-path-in-pack>`. Source globs are relative to
`FO_OUTPUT_PATH`; the packager replaces the owned target tree and updates an
existing `SingleZip` without duplicate or stale entries.

## Build environment variables

Build scripts (sh/cmd) can be called both from the `BuildTools` directory (e.g. `./build.sh`) or from the repository root (e.g. `BuildTools/build.sh`).

Following environment variables may be set before starting build scripts:

BuildTools consumes only project-specific overrides with the `FO_` prefix. Any declared project-interface option can be overridden from an environment variable with the same name; the exact list and precedence are in the [generated options reference](../Docs/en/reference/cmake/options.md). Standard tool variables such as `ANDROID_HOME`, `ANDROID_SDK_ROOT`, and `ANDROID_NDK_ROOT` are reserved for spawned external tools and are not read as BuildTools inputs.

#### FO_ENGINE_ROOT

Path to root directory of FOnline repository.  
If not specified, the path is taken one level above the running script file (outside `BuildTools`, at the repository root).

*Default: `$(dirname ./script.sh)/../`*  
*Example: `export FO_ENGINE_ROOT=/mnt/d/fonline`*

#### FO_WORKSPACE

Path to directory where all intermediate build files will be stored.  
Default behaviour is build in current directory plus `Workspace`.  

*Default: `$PWD/Workspace`*  
*Example: `export FO_WORKSPACE=/mnt/d/fonline-workspace`*

#### FO_ANDROID_HOME / FO_ANDROID_SDK_ROOT / FO_ANDROID_NDK_ROOT

Optional explicit Android SDK and NDK overrides for BuildTools. If not set, BuildTools uses prepared workspace locations and then the system `/usr/lib/android-sdk` fallback on Linux when available.

#### FO_CLANG_FORMAT

Optional explicit path to the `clang-format` binary used by `buildtools.py format-source`. The binary must still satisfy the version-20 gate. When unset, BuildTools searches the system `PATH` for `clang-format-20` then `clang-format`. An embedding project can use this to point the Engine formatter at its own pinned or bundled binary.

## Shared workspace preparation

Shared workspace parts are prepared through `buildtools.py` and wrapped by the platform-specific scripts.

- Linux: `Engine/BuildTools/prepare-workspace.sh`
- macOS: `Engine/BuildTools/prepare-mac-workspace.sh`
- Windows: `Engine/BuildTools/prepare-win-workspace.ps1`

The shared flow covers:

- `toolset`
- `emscripten`
- `android-sdk`
- `android-ndk`
- `dotnet`
- `xwin`
- `wix`
- `msan-libcxx`

Linux system package installation is explicit and separate from workspace preparation:

- `common-packages`
- `linux-packages`
- `web-packages`
- `android-packages`
- `windows-cross-packages`
- `msi-packages`
- `newest-clang-packages`
- `all-packages`

Workspace features such as `web`, `android-arm64`, and `windows-cross` do not install apt packages. On a fresh host, pass the matching `*-packages` feature first. `all-packages` installs every group above (including `php-cli` and `msi-packages`, the `wixl` MSI-installer toolset) except `newest-clang-packages`, the compiler that only the `linux-newest-clang` validator uses. Because apt lives only on the host-provisioning path, no `prepare-workspace` part installs system packages, and parallel CI jobs never contend for the apt lock.

Host prerequisite checks are also available through the main tool:

- `buildtools.py host-check linux`
- `buildtools.py host-check macos`
- `buildtools.py host-check windows`

Apple builds use Xcode: `buildtools.py build mac client Release` builds the
embedding project's macOS client, and `buildtools.py build ios client Release`
selects the `SIMULATOR64` iOS toolchain. That toolchain defaults to `x86_64`;
Mono's `iossimulator` architecture follows the normalized native target processor
(`x64`), independently of the build host. The `OS64` device target uses
`ios/arm64`. Simulator builds do not validate device signing or execution.

For the managed backend, run `buildtools.py validate managed-mac-client`,
`managed-ios-simulator-client`, or `managed-ios-device-client` on an Apple host.
These explicit Release scenarios enable managed scripting and disable AngelScript
in the engine-owned validation scaffold. The device scenario selects `OS64` and
disables code signing; the simulator scenario retains `SIMULATOR64`/x64. They
build the pinned Mono runtime and link the native client, but do not install or
execute an application. The manual `validate` workflow's `managed-apple` selection
covers macOS x64/arm64 and both iOS scenarios without embedding-project inputs.

`tests/test_apple_managed_architecture.py` configures the real Init stage with
managed scripting enabled and checks both simulator and device runtime identities
without requiring an Apple SDK. Native linking and managed execution still need
the corresponding Apple host build and runtime checks.

For the Native C++ backend, run `buildtools.py validate native-scripting-server` or
`native-scripting-client` on a Linux host. They compile the server or the client with
`FO_NATIVE_SCRIPTING` enabled in the engine-owned validation scaffold. The
`native-scripting` job of the `validate` workflow runs both.

Host wrapper scripts delegate to the unified workspace preparation command:

- `buildtools.py prepare-host-workspace linux ...`
- `buildtools.py prepare-host-workspace windows ...`
- `buildtools.py prepare-host-workspace macos ...`

Each host accepts only the features that prepare something on it: Linux accepts the package groups above plus `toolset`, `web`, `android-arm32`, `android-arm64`, `android-x86`, `dotnet`, `windows-cross`, `msan-libcxx` and `all`; Windows accepts `toolset`, `web`, `wix` and `all`; macOS accepts none, so `prepare-host-workspace macos` only runs the host check. Any other name fails with exit code 2 and a message that lists the names the host accepts. The wrappers turn the word `check` into `--check` and forward every other argument unchanged, so `buildtools.py` is the only owner of this vocabulary and a misspelled feature fails instead of being dropped.

Emscripten version is pinned by `Engine/ThirdParty/emscripten` and installed into `Workspace/emsdk`.
On Windows, BuildTools runs `emsdk.py` with its own `sys.executable`; a different legacy `python` earlier
on `PATH` must not decide whether the pinned SDK can be prepared.

Examples:

```bash
python3 Engine/BuildTools/buildtools.py prepare-workspace toolset
python3 Engine/BuildTools/buildtools.py prepare-workspace emscripten
python3 Engine/BuildTools/buildtools.py prepare-workspace android-ndk dotnet
python3 Engine/BuildTools/buildtools.py prepare-workspace wix
python3 Engine/BuildTools/buildtools.py prepare-workspace msan-libcxx
python3 Engine/BuildTools/buildtools.py prepare-workspace toolset emscripten android-ndk dotnet --check
python3 Engine/BuildTools/buildtools.py prepare-host-workspace linux web-packages web dotnet
```

The `toolset` workspace always enables the baker and disables runtime applications and tests. It leaves
`FO_BUILD_ASCOMPILER` to the embedding project's `SetOptionValues` default, so AngelScript projects can
prepare their compiler while managed-only projects do not receive an incompatible forced override.

`wix` is Windows-only and prepares the portable WiX v3 release pinned by
`Engine/ThirdParty/wix` under `Workspace/wix3`. Downloads use
`FO_DOWNLOAD_MIRROR` like other workspace archives, and the SHA-256 is checked
before extraction. `package.py` discovers this directory from its output input,
so no global installation or persistent `PATH` mutation is required. POSIX
package hosts continue to use the provisioned `wixl` command.

`msan-libcxx` is Linux-only and intentionally excluded from the default `all`
workspace feature because it downloads matching LLVM sources and builds
`libc++`, `libc++abi`, and `libunwind` with MemorySanitizer instrumentation. The
runtime build also passes `BuildTools/sanitizers/msan-runtime-ignorelist.txt` so
libunwind does not self-report on ABI register snapshots during C++ exception or
sanitizer-report unwinding. The `unit-tests-san-memory` validator prepares it
automatically before configuring `San_Memory`; use the explicit workspace command
only when pre-warming a CI host or debugging the runtime build. Linux Mono source setup
also initializes each POSIX signal-action object and publishes its bytes through MSan's
weak runtime hook for bounded diagnostics. This does not make the uninstrumented runtime
or generated JIT code compatible with MSan, so managed-script builds reject `San_Memory*`.
Managed-script builds reject `San_Thread` too: Mono's signal-based stop-the-world protocol
does not create happens-before edges in the host TSan runtime, so valid nursery collection
reports false races even when SGen's concurrent sweeper is disabled. The managed-disabled
unit validators retain blocking native MSan and TSan coverage.
The Linux source marker invalidates already prepared runtimes when that patch changes.

Linux hosts can prepare the Windows cross-compilation SDK/CRT through the same wrapper:

```bash
bash Engine/BuildTools/prepare-workspace.sh windows-cross-packages windows-cross
bash Engine/BuildTools/prepare-workspace.sh windows-cross
python3 Engine/BuildTools/buildtools.py prepare-workspace xwin
python3 Engine/BuildTools/buildtools.py build win64 client Release
python3 Engine/BuildTools/buildtools.py build win32 client Release
```

The `windows-cross-packages` feature installs/checks Linux prerequisites. The `windows-cross` wrapper feature and direct `prepare-workspace xwin` command are workspace-only: they use the xwin version pinned in `Engine/ThirdParty/xwin`, prepare both `x86` and `x86_64` SDK/CRT trees into `Workspace/xwin`, and intentionally skip system package installation for pre-provisioned CI hosts. `buildtools.py` splats the primary architecture first, then merges secondary architecture library directories from isolated splats to avoid the xwin shared-symlink race in one multi-arch invocation. Each splat passes `--http-retry 5` so transient Microsoft CDN body-read failures are retried before failing the workspace preparation.

For `win32`, `buildtools.py` passes `CMAKE_SYSTEM_PROCESSOR=x86`; the toolchain keeps the xwin `x86` library paths and forces `clang-cl --target=i686-pc-windows-msvc` so CMake compiler probes do not emit x64 objects for an x86 link.

## Checkout case repair

```bash
python3 Engine/BuildTools/buildtools.py repair-checkout-case
python3 Engine/BuildTools/buildtools.py repair-checkout-case --check
```

Renames working-tree entries whose on-disk spelling differs from the name git tracks, recursing into
submodules. A case-only rename is recorded correctly in the index, but on a case-insensitive
filesystem git only rewrites file names — an existing directory keeps its old spelling forever — so a
reused checkout keeps serving the stale name while resource and include lookups stay case-sensitive.
The symptom appears far from the cause: a file that plainly sits on disk is reported as missing while
baking. Long-lived checkouts on self-hosted Windows runners are the usual victim; a fresh clone never
reproduces it, which is why CI jobs on such runners should run this right after checkout.

`--check` reports the drift and exits non-zero without touching the working tree. If the index holds
the same path under two spellings at once, the command names both and refuses to repair anything —
that is a repository defect (the two paths are distinct on Linux and one entry on Windows) and only a
commit can decide which spelling is correct.

## Windows web debug workflow

The local Windows web debug flow uses these shared commands:

- `buildtools.py build web client RelWithDebInfo`
- `buildtools.py package-web-debug`

For an optimized browser build use:

- `buildtools.py build web client Release`

The packaged browser build is emitted into `Workspace/web-debug/<ProjectDevName>-Client-<Config>-Web` and can be served by the generated `web-server.py` helper.

## Android debug workflow

The local Android debug flow uses these shared commands:

Supported Android platform identifiers are `android-arm32`, `android-arm64`, and `android-x86`.

Device deployment is built around ADB over Wi-Fi. The target device must have wireless debugging enabled and be paired with this host if Android requests pairing.

- `buildtools.py build android-arm64 client RelWithDebInfo`
- `buildtools.py package-android-debug <ProjectDevName> android-arm64 <Config>`
- `android_device.py --workspace-root Workspace connect`

The Android SDK and NDK workspace parts must be prepared first. Use `android-packages` only on a fresh Linux host that still needs system packages:

- `bash Engine/BuildTools/prepare-workspace.sh android-arm64`
- `bash Engine/BuildTools/prepare-workspace.sh android-packages android-arm64`

The packaged Android build is emitted into `Workspace/android-debug/<ProjectDevName>-Client-<Config>-Android` as a ready-to-build Gradle project. Build and deploy:

```bash
python3 Engine/BuildTools/android_device.py --workspace-root Workspace connect
cd Workspace/android-debug/<ProjectDevName>-Client-<Config>-Android
./gradlew assembleDebug
python3 Engine/BuildTools/android_device.py --workspace-root Workspace install --apk Workspace/android-debug/<ProjectDevName>-Client-<Config>-Android/app/build/outputs/apk/debug/app-debug.apk
python3 Engine/BuildTools/android_device.py --workspace-root Workspace launch --activity com.example.game/.FOnlineActivity

# Pass the host address for a project config that expects a remote server.
python3 Engine/BuildTools/android_device.py --workspace-root Workspace launch-game --activity com.example.game/.FOnlineActivity
```

`launch-game` auto-detects the host LAN IP that reaches the selected Wi-Fi Android device and passes it as a runtime `ClientNetwork.ServerHost` override, which makes the packaged `RemoteSceneLaunch` client connect back to the host server without editing baked config files.

Android opens stored APK resource packs directly. The generated activity supplies
the APK asset URI as `Common.ResourcesPath`, plus `Common.UserWritablePath` and
`Common.CachePath`.

Android SDK command-line tools version is pinned by `Engine/ThirdParty/android-sdk` and installed into `Workspace/android-sdk`.
BuildTools uses the package's `android sdk install` interface with metrics
disabled; the deprecated `sdkmanager` path is not used.

Android NDK version is pinned by `Engine/ThirdParty/android-ndk` and installed into `Workspace/android-ndk`.

The Gradle project template lives in `Engine/BuildTools/android-project/`, pins
Android Gradle Plugin 9.3.0 with Gradle 9.5.0, compiles Java sources at language
level 17, and uses `$PLACEHOLDER$` tokens patched by `package.py` during
packaging. Android configuration values come from the baked effective config of
the selected `SubConfig`, so sub-config overrides affect APK metadata. The bake
resolves build-host `$ENV`/`$FILE` directives; `package.py` does not resolve
`$TARGET_ENV`/`$TARGET_FILE`. Android SDKs that require application manifest
metadata can use `Android.ManifestMetaData.<android:name> = <android:value>`
settings; the packager emits them as `<meta-data>` entries inside
`<application>`. SDK Gradle setup can use
`Android.GradleMavenRepository.<name> = <url>` and
`Android.GradleDependency.<name> = <Gradle dependency statement>` to add
package-config-specific Maven repositories and `dependencies { ... }` entries.
Package-specific Java sources can use
`Android.JavaSource.<name> = <path/to/File.java>`; the packager copies each
non-empty source into the generated app package namespace and patches
`$PACKAGE$` / `$CONFIG$`.

Android release APK packaging signs the artifact. Configure signing through `Android.Keystore`, `Android.KeystorePassword`, `Android.KeyAlias`, and `Android.KeyPassword` in the project main config or sub-config. `package.py` reads them from the baked config and does not resolve `$TARGET_ENV{...}` or `$TARGET_FILE{...}`, so a real password would enter the baked config. Leave these settings empty and sign a production APK in a protected project-owned stage. `package.py` passes `Android.KeystorePassword` and `Android.KeyPassword` to Gradle through `FO_ANDROID_RELEASE_STORE_PASSWORD` and `FO_ANDROID_RELEASE_KEY_PASSWORD` environment variables instead of writing them into the generated Gradle project. If you build the generated Gradle project manually, set those variables before `./gradlew assembleRelease`; if the signing settings are empty, packaging falls back to the Gradle debug signing key so generated package APKs remain installable on development devices. See [Security and Secrets](../Docs/en/how-to/release/security-and-secrets.md) for the complete boundary.

APK packaging runs Gradle with `GRADLE_USER_HOME` under the current workspace output tree instead of the shared `~/.gradle`, so parallel CI package jobs do not contend for global Gradle caches.

`android_device.py` first tries `adb mdns services`, shows any discovered Android Wi-Fi endpoints as a numbered list, caches the selected endpoint in `Workspace/android-debug/device-endpoint.txt`, and falls back to manual `IP[:port]` entry when discovery returns nothing.

Every client/server resource pack is reopened after it is built: the `.fores` packs written to disk and the in-memory ZIP pack embedded into the executable alike. Packaging verifies the exact entry list and reads every payload. It checks the header, pack, content, and file hashes of a `.fores` pack and the CRC of every embedded ZIP entry, so a damaged resource archive stops the package before it reaches either the downloadable client or the server updater source.

MSI compiler/linker failures leave their native file, ICE, or Windows Installer diagnostic in the build log
before packaging exits. Windows `candle` and `light` promote warnings to errors. The generator suppresses
ICE91 only: every emitted MSI is explicitly per-user under `LocalAppDataFolder`, which is the exact package
shape for which that mixed-scope warning is inapplicable. On Windows, the first `light` run keeps its output
buffered while ICE validation is classified. A successful validated link or a terminal failure then emits that
output. If and only if the first attempt reports the exact Windows Installer service-unavailable diagnostic,
the creator retries the same link with `-sval`; a successful retry suppresses the superseded `error` lines so
MSBuild does not classify the otherwise successful custom target as failed. Any authoring, linker, or ordinary
ICE error still fails immediately, and failure of the fallback link is also fatal.

An embedding build may set `FO_RESOURCE_ARCHIVE_CACHE_HELPER` to a Python helper implementing
`restore|store|release --key <sha256> --archive <path>`. Before compression, `package.py` hashes the stable entry
names and contents plus the compression level and minimum gain. Exit code 0 from `restore` supplies a ready archive, while 2 is a
miss; after a miss the validated archive is passed to `store`, and an interrupted write calls `release`. Exit
code 3 reports an unavailable optional cache and disables later helper calls in the same package process.
Regardless of origin, the normal entry-list, checksum and decoded-payload validation remains mandatory. Identical archives needed
twice by one package process are copied from its first validated result without another helper call.
`-resource-pack-jobs N` (or `FO_RESOURCE_PACK_JOBS`, default 1) bounds independent resource archives to `N`
spawned processes. Each worker runs the full writer, cache protocol and integrity checks. One pack name or
physical destination stays on one worker, preserving order and local reuse between server/client outputs.
The parent adopts validated archive identities and waits for
workers before runtime-specific resource rewriting or failure cleanup.
Worker batches are balanced by source bytes, largest groups first. Each batch retains the unavailable-cache
state between its archives, bounding failed optional-cache probes by the worker limit for the invocation.

## Native script libraries of other targets

A bake builds the native script libraries of its own host target only. A
package that also loads them on another target, such as a Linux server packed
from a Windows bake, builds that target from the generated project of the same
bake, because a library from another bake does not match its metadata:

```bash
# On the bake host: copy the generated sources, without the build tree in them
python Engine/BuildTools/buildtools.py native-scripts-export --output NativeScriptsProject
# On a host of the target, in a checkout of the same sources
python Engine/BuildTools/buildtools.py native-scripts-build linux --project NativeScriptsProject --output NativeScripts/Linux-x64
# Where the package is made, before MakePackage-<Name>
python Engine/BuildTools/buildtools.py native-scripts-install --libraries NativeScripts/Linux-x64 --baking Workspace/output/Baking
```

`native-scripts-export` reads the project the baker writes: `NativeScript.GeneratedDir` of
the main config, or the toolset build's `GeneratedSource/NativeScripts` when it is empty, unless
`--project` names another one. `native-scripts-build` takes `linux`, `win64`, `win32`, `win64-win7` or
`win32-win7`, builds the runtime role libraries the project defines with the
toolchain of that platform (Ninja and Clang 20 on Linux, the Visual Studio
generator with the platform and toolset of `build` on Windows), checks the
imports of a `-win7` library like the Windows 7 client, and lays the libraries
and the PDB of a Windows client library out as `<Pack>/NativeScripts/` of the
bake. `native-scripts-install` copies them into the baked output and lists them in
`Resources.usage.json`, so packaging selects them as baked ones; it refuses a
file outside that layout or of a pack the bake did not produce before it copies
anything. Web, Android and iOS clients link the client library statically and
need neither step.

`--sanitizer address` or `--sanitizer undefined` instruments the libraries for a
server built with that sanitizer, in a build tree of their own (Windows takes
`address` only), so a sanitizer run covers module code instead of loading the
uninstrumented libraries of the bake. Each staged library has its `<library>.inputs`
beside it, the inputs key of its role in the exported project, which
`native-scripts-install` leaves out of the baked output. A baker whose
`NativeScript.PrebuiltDir` names such a directory takes a library whose key
matches its own sources instead of building it, so a host without the C++
toolchain bakes with libraries built elsewhere from the same sources. `--baker`
also builds the Baker library for such a baker; `native-scripts-install` leaves
it out, as no package carries one.

## Packaging: post-build binary patching

Use [Packaging and Release](../Docs/en/how-to/release/packaging.md) for the complete declaration, build/bake/package, platform, signing, provenance, acceptance, and recovery workflow. This section documents BuildTools implementation details.

`package.py` injects a few values into the already-linked binaries instead of recompiling per package. Each
target is a fixed-capacity placeholder reserved at compile time with `FO_KEEP_DATA_SYMBOL` (so the linker keeps
the array), and `patch_data(file, marker, data, max_size)` overwrites it in place: it locates the marker, writes
`data` followed by `#` padding up to `max_size`, and asserts the file size is unchanged. Nothing is relocated,
compressed, encrypted, or generated - the file layout is identical before and after, only reserved data bytes
change. Patched regions, all transparent identity/config **text** (never code):

- `PACKAGED_BUILD_NAME` - marker `###NotPackaged###`, a 128-byte array. The package/build identity string;
  each runtime variant patches its own; ApplicationInit reads it into the settings snapshot,
  which supplies `Common.Packaged` and `GetPackagedRuntimeName()` to runtime consumers.
- `INTERNAL_CONFIG` — markers `###InternalConfig###…` / `###InternalConfigEnd###`, capacity
  fixed by the engine at 40000 bytes. The baked bootstrap config blob; embedding projects cannot resize it.
- Embedded resources — capacity `FO_EMBEDDED_DATA_CAPACITY` (400000). The Embedded pack carries the engine default
  font `Fonts/FOnline-Regular.ttf` (about 290 KB compressed); a project that sets its own capacity must keep the
  compressed pack within it.

`package.py` also rewrites the PE PDB path (`patch_pe_pdb_path`) and the Android Gradle `$PLACEHOLDER$` tokens.

> **Antivirus note:** "a large placeholder region overwritten after the build" superficially resembles a
> packer/dropper stub, but here it is only transparent config/identity text written into reserved data arrays -
> no code is produced, decrypted, or executed. This is documented so a release engineer or AV reviewer can
> confirm it is benign; keep the capacities no larger than needed and whitelist the packaging step. Record any
> product-specific antivirus exception in the embedding project's release documentation.

## Packaging: Windows code signing

Packaged Windows binaries can be code-signed at release time so antivirus/SmartScreen trust the client (the
self-update flow downloads and executes a runtime DLL, so an unsigned client is the main heuristic trigger).
Signing is **off by default** (current behavior: unsigned) and tool-agnostic:

- Set `Packaging.CodeSigningHook` in the project main config to an **executable script** on the packaging host.
- During `finalize_output`, before any Zip/Tar/Wix/Raw step, `package.py` calls `<hook> <absolute-pe-path>`
  once for **every `*.exe`/`*.dll`** staged under the package tree - launcher exes (incl. the OpenGL variant),
  the runtime DLLs, and the client-runtime **update payloads** (the downloaded-and-executed DLL). Signing last
  means the signature covers the final patched bytes; covering the whole tree means archives, the MSI, and the
  updater payloads are all signed.
- The hook must exit `0`; a non-zero exit **fails the package** so a release that asked to be signed never
  ships unsigned. The hook must be directly executable on the host (shebang + `chmod +x` on Linux; a
  `.cmd`/`.bat`/`.exe` on Windows).
- The hook owns the tool, certificate, timestamp URL, and **secrets** - keep passwords/tokens in environment
  variables, never in the repo or main config. Always **timestamp** (RFC-3161) so signatures outlive the cert.

For publicly trusted signatures, follow the current CA and provider key-storage requirements; do not assume a
plain on-disk `.pfx` is acceptable. The hook remains provider-neutral. Representative integration shapes are:

```bash
# 1) Azure Trusted Signing on a Windows host through signtool and the provider dlib.
#    Azure credentials come from environment variables (AZURE_* / managed identity).
#    sign_windows.cmd  (args: %1 = file)
#    signtool sign /v /fd SHA256 /tr http://timestamp.acs.microsoft.com /td SHA256 ^
#      /dlib "%TRUSTED_SIGNING_DLIB%" /dmdf "%TRUSTED_SIGNING_METADATA_JSON%" "%~1"

# 2) SSL.com eSigner CodeSignTool on a Linux packaging host (Java). Credentials/TOTP come from env.
#    sign_windows.sh  (args: $1 = file)
#    CodeSignTool sign -username="$ESIGNER_USER" -password="$ESIGNER_PASS" \
#      -totp_secret="$ESIGNER_TOTP" -input_file_path="$1" -override

# 3) osslsigncode on Linux with a PKCS#11 cloud-HSM certificate or hardware token.
#    sign_windows.sh  (args: $1 = file)
#    tmp="$(mktemp)"; osslsigncode sign -pkcs11module "$PKCS11_MODULE" -key "$PKCS11_KEY_ID" \
#      -certs "$CERT_PEM" -h sha256 -n "Example Game" -i https://example.com \
#      -ts http://timestamp.digicert.com -in "$1" -out "$tmp" && mv -f "$tmp" "$1"
```

For Android, signing stays in Gradle (see the Android workflow above); this hook is Windows-only.

## Secure channel keys

The server's static key for the [network channel](../Docs/en/explanation/authority-and-networking/#secure-channel) is issued on the
host that keeps it:

```bash
python3 BuildTools/secure_channel_key.py generate /path/to/channel.key
python3 BuildTools/secure_channel_key.py public /path/to/channel.key
```

`generate` writes 64 hex digits readable by the owner only, refuses to overwrite an existing file, and prints the public
key that clients pin; `public` prints it again later. The script needs nothing beyond the Python standard library.

Local and test runs that need a stable throwaway identity use `ensure-pair`:

```bash
python3 BuildTools/secure_channel_key.py ensure-pair Workspace/Channel.key Workspace/Channel.pub
```

It keeps an existing secret or creates a new one like `generate`, then writes the public key to the second file and prints
it. The runnable examples call it before each bake and keep both files in their ignored `Workspace/`; such a pair is never a
production identity.

## Source formatting

`buildtools.py format-source` formats the `.cpp`, `.h` and `.cs` files of the Engine `Source/` tree with clang-format; that tree contains no `.fos` files. A project formats its own AngelScript by calling the importable `format_files(clang_format, root, patterns)` with a `*.fos` pattern, which applies the `fix_fos_nullable_suffix` repair to every `.fos` file it formats. The binary is resolved by `discover_clang_format()`: the `FO_CLANG_FORMAT` override first (when set), then `clang-format-20`/`clang-format` on `PATH`; the resolved binary must report major version 20. BuildTools then repairs AngelScript nullable and named-argument forms that clang-format parses as C++. The complete contract and embedding-project boundary are in [AngelScript Style and Refactoring](../Docs/en/how-to/scripting/style-and-refactoring.md). `buildtools.py format-content` formats the Engine-owned content formats of a project, its `.fomain` and prototype files, and with `--fos <glob>` its AngelScript through the same wrapper; see [Format Game Content Files](../Docs/en/how-to/project/format-content.md).

## Temporary compatibility dates

Native/managed old-build handling and temporary CMake refusals/exclusions share a dated marker; see
[temporary compatibility](../Docs/en/reference/native/essentials.md#temporary-compatibility) for all three spellings.
`temporary_compat.py` fails once a date has passed and lists every place of that id:

```bash
python3 BuildTools/temporary_compat.py # engine Source and BuildTools/cmake, including inactive branches
python3 Engine/BuildTools/temporary_compat.py Engine/Source Engine/BuildTools/cmake CMakeLists.txt SourceExt Scripts
python3 BuildTools/temporary_compat.py --report # every marker and the days it has left
```

`--today YYYY-MM-DD` pins the date. It needs nothing beyond the Python standard library; its tests are
`tests/test_temporary_compat.py`, and the `validate` workflow runs both.

## Test font fixtures

`generate_test_fonts.py` builds the three TrueType fonts the engine unit tests rasterize (`Test_FontRasterizer`,
`Test_FontManager`) and writes them into `Source/Tests/Test_FontFixtures.h`. The glyphs are rectangles drawn by
the script, so the fixture carries no third-party font data and every metric a test asserts follows from the
script's numbers. One fixture shifts a glyph up by a pixel in native TrueType bytecode to prove that forced
automatic hinting ignores native instructions. The output is byte-identical between runs. It needs `fontTools`:

```bash
python3 BuildTools/generate_test_fonts.py
```

## Bitmap font converter

The engine draws text only from TrueType faces. `bitmap_font_to_ttf.py` converts an authored bitmap font (a `.fofnt`
text descriptor with its image, or a binary BMFont v3 `.fnt` with one page) into a face:

- one bitmap pixel is 100 font units, and the native size is the font's line step (`LineHeight + YAdvance`), so a face
  bound at that size reproduces the bitmap's layout; a native size outside 1..255 is rejected;
- a single-color font embeds the bitmap as an 8-bit `EBDT`/`EBLC` strike at the native size, drawn pixel for pixel by
  FreeType, and carries outlines traced from the glyph coverage (potrace) for every other size;
- `--strike SOURCE`, repeatable, adds a bitmap font drawn for another size as one more strike, named by its line step; it
  may omit glyphs of the main source, and a glyph the main source lacks, a repeated size or a color font is rejected;
- `--outlines FACE` takes the outlines from another TrueType or OpenType face, scaled to the units of this one, and
  traces only the glyphs that face lacks;
- a multi-color font becomes `COLR` v0 layers over a `CPAL` palette, one layer per distinct pixel color;
- a no-op `prep` program keeps FreeType from auto-hinting the face, and the output is byte-identical between runs.

```bash
python3 BuildTools/bitmap_font_to_ttf.py SOURCE.fofnt OUTPUT.ttf --family "Name" [--style Regular]
    [--strike OTHER_SIZE.fofnt ...] [--outlines FACE.ttf] [--check]
```

`--check` converts in memory and fails when `OUTPUT` is missing or differs from a fresh conversion. The original
bitmap sources of the faces the Engine ships are not part of the Engine: they are kept in the `fonline-historical-stuff`
repository, folder `FontSources`. The converter needs `fontTools`, Pillow, `numpy` and `potracer`; the committed faces
were produced with fontTools 4.68.0, Pillow 12.3.0, numpy 2.5.1 and potracer 0.0.4, the versions the `validate` workflow
installs for `tests/test_bitmap_font_to_ttf.py`.

## Pipeline documentation

For the maintained staged CMake pipeline guide, see [BuildTools Pipeline](../Docs/en/reference/cmake-and-buildtools/pipeline.md).

Packaged profiles are complete against zero. `ConfigBaker` omits typed zeros and
retains every declared nonzero value. `Common.ResourcesPath` is the single runtime resource directory. Server client-distribution packs live in its `Client`
child. Native roles and baked resources must come from one matching build and bake.
