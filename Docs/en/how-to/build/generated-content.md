---
layout: default
title: Generated Content Workflow
locale: en
document_id: generated-content-workflow
permalink: /Docs/en/how-to/build/generated-content.html
---

# Generated Content Workflow

Regenerate from authoritative sources after Engine/game changes; review outputs without hand-editing them.

## Source paths inspected

- `BuildTools/Init.cmake`
- `BuildTools/cmake/ProjectInterface.json`
- `BuildTools/cmake/stages/Codegen.cmake`
- `BuildTools/cmake/stages/ScriptsAndBaking.cmake`
- `BuildTools/codegen.py`
- `BuildTools/docs_metadata.py`
- `BuildTools/docs_contract_diff.py`
- `BuildTools/docs_validate.py`
- `Source/Tools/MetadataBaker.cpp`
- `Examples/MinimalProject/CMakeLists.txt`
- `Examples/MinimalMultiplayer/CMakeLists.txt`
- `Source/Tools/NativeScriptBaker.cpp`

## Classify the output first

Start by deciding what you changed and which tool reads it. From the
**game root**, use the configured build directory for the chosen preset.
In commands below replace `<build-dir>` with that path, and use your
project's configuration (the tutorials use Release).

| Change | First output to inspect | What must follow |
|---|---|---|
| CMake option, registered C++ source or `ExportMethod` | `GeneratedSource/` in the CMake binary directory, including `EngineConfig.gen.h` and role bindings | Rebuild affected native targets and script consumers. [MinimalProject](../../tutorials/first-project.md) exercises the server export end to end |
| A script property or remote call | Role-specific metadata from `MetadataBaker` | Recompile enabled script backends, rebake both sides together, check migration and run the interaction |
| Prototype, map or localized string | Output of the responsible baker under `Baking.BakeOutput` | Check the consumer. [Changing a name](../../tutorials/first-content.md) touches the text pack even when the item identity is unchanged |
| Package profile or distributed runtime | Selected configuration, resource packs and platform binaries in the [package](../release/packaging.md) | Run the packaged client/server pair on the target platform |
| Engine documentation | Source-derived models and reference pages, then navigation, search and delivery artifacts | Run [documentation validation](../../contributing/documentation/) from the **Engine root** |

The build and output directories can differ. The standard script and bake
targets run in `FO_OUTPUT_PATH`. A relative `Baking.BakeOutput` starts
there, while pack input paths start at the owning config file.
`MinimalMultiplayer` sets `FO_OUTPUT_PATH` to the CMake binary directory,
so its Linux bake is in `Build/linux/Baking`. A runtime cache belongs to
the running application and cannot substitute for these build outputs.

<figure class="docs-diagram">
<picture>
<source media="(max-width: 700px)" srcset="../../../assets/diagrams/generated-content-pipeline-mobile.svg">
<img src="../../../assets/diagrams/generated-content-pipeline.svg" alt="Pipeline diagram with four columns. Authoritative engine and game inputs feed CMake configuration and code generation, then native and script compilation plus resource baking, then runtime and contract validation, and finally generated documentation, search, AI delivery, and the reviewed release diff." loading="lazy">
</picture>
<figcaption>Regenerate from left to right. Delivery artifacts consume earlier generated models and hashes, so a green final gate is meaningful only when configure, compile, bake, and focused validation have already succeeded.</figcaption>
</figure>

## Configure and generate native sources

The complete example configurations in `Examples/MinimalMultiplayer`,
`Examples/MechanicsSandbox`, `Examples/ContentShowcase` and
`Examples/PackagingMatrix` are generated from
`Source/Common/Settings.inc`. After changing Engine settings, run
`python generate_config.py` in each directory and include the resulting
`.fomain` changes. Verify each with `python generate_config.py --check` and run
`python BuildTools/tests/test_docs_examples.py` from the Engine root before
packaging or staging those examples.

The embedding project calls the staged BuildTools pipeline:

```cmake
StartProjectGeneration()
RegisterProjectOptions()
AddThirdPartyLibraries()
RegisterEngineSources()
SetupCodeGeneration()
BuildCoreLibraries()
BuildApplications()
SetupScriptsAndBaking()
BuildPackages()
FinalizeProjectGeneration()
```

`SetupCodeGeneration()` registers native sources, templates, options and generator inputs.
Native targets, script compilation and resource baking share `CodeGeneration`.
When its inputs are current, the build checks for missing files and skips regenerating the C++ API.
`ForceBakeResources` forces resource conversion. To regenerate native files explicitly,
run `cmake --build <build-dir> --config RelWithDebInfo --target ForceCodeGeneration`
before building consumers.

Reconfigure after changing CMake options, source registration, stage hooks, generated templates, or the Engine pin. Build the smallest target that compiles the affected generated source.

`VERSION` invalidates configure/codegen and supplies CalVer `FO_ENGINE_VERSION` plus exact `FO_ENGINE_REVISION` in `EngineConfig.gen.h`, separately from the project hash. See [versioning](../release/versioning.md) and [changelog](../../reference/changelog.md).

Project HEAD/ref dependencies cover packed refs and worktrees independently of Engine. The next build updates `FO_BUILD_HASH`; Baker markers use that compiled identity, never a later source hash. Source archives retain the random-hash fallback.

## Compile scripts

For AngelScript projects:

```bash
cmake --build <build-dir> --config RelWithDebInfo --target CompileAngelScript
```

Format authored scripts through the wrapper described in [AngelScript Style and Refactoring](../scripting/style-and-refactoring.md) before compilation. A generated `.fos` failure is fixed in its owning metadata, generator, or authored source and then regenerated; the derived file is not a manual edit target.

BuildTools invokes the generated ASCompiler with:

```text
-ApplyConfig <project .fomain> -ApplySubConfig NONE
```

This validates the master project contract instead of a convenient development overlay. A project may add focused script/test targets, but should keep the master compile route green.

For Managed C# projects:

```bash
cmake --build <build-dir> --config RelWithDebInfo --target CompileManagedScripts
```

`ManagedScriptBaker` follows `CodeGeneration`, generates target API/`.gen.csproj`/`.gen.sln` and compiles assemblies without full baking. Delivery still requires `BakeResources`/`ForceBakeResources`: the `Managed` baker packs target assemblies and `ManagedRuntime/`. Fix generated C# at its native metadata, config, CoreScripts, analyzer or baker owner, then regenerate; see [Managed C#](../scripting/managed-csharp.md).

For Native C++ projects there is no separate compile target. The `NativeScript` baker runs during `BakeResources`, writes a CMake project into `NativeScript.GeneratedDir`, and builds one library per role. An executable that links such a library statically must be rebuilt after the bake; see [Native C++ Scripting](../scripting/native-cpp.md).

## Bake resources

Run the normal incremental route first:

```bash
cmake --build <build-dir> --config RelWithDebInfo --target BakeResources
```

Use the forced route when the input graph changed:

```bash
cmake --build <build-dir> --config RelWithDebInfo --target ForceBakeResources
```

A forced bake is appropriate after changing:

- resource-pack directories, explicit files, include/exclude patterns, recipients, or baker lists;
- baker behavior or a baked binary schema;
- language set/order or text fallback policy;
- prototype/map migrations or identity rules;
- generated metadata tags, entity/property layouts, remotes, enums, fixed/value/ref types;
- output paths or platform binary composition;
- an incremental-cache bug or missing dependency.

Do not routinely delete the whole workspace. Preserve logs and failed outputs long enough to diagnose ownership, then remove only documented disposable directories.

## Understand metadata outputs

`MetadataBaker` parses project script tags and emits side-specific metadata such as:

```text
Baking/Metadata/Metadata.fometa-server
Baking/Metadata/Metadata.fometa-client
Baking/Metadata/Metadata.fometa-mapper
```

After a successful [Minimal Multiplayer](../../tutorials/first-client.md)
bake on Linux, run this from the example root to document the paired calls.

```bash
python3 Engine/BuildTools/docs_metadata.py \
  --metadata Build/linux/Baking/Metadata/Metadata.fometa-server \
  --metadata Build/linux/Baking/Metadata/Metadata.fometa-client \
  --write
```

Expect six calls for the unchanged tutorial. The project owns the resulting
`Docs/generated/project-remote-calls.json` and `Docs/generated/project-remote-calls.md`.
Repeat the command with `--check` in place of `--write` to detect drift.
In another project, substitute the actual bake paths from one build.

Both sides must agree on each [remote call](../../reference/scripting/remote-calls.md),
including argument limits. Each argument record ends with the number of
limits followed by one selector/value pair per limit (for example
`Item.MaxBytes 4096`). A value may be a literal or a setting name.
Read the baked contracts directly. A second parser over `.fos` or `.cs`
would also have to reproduce preprocessing and role selection.

Review [migration requirements](../migration/engine-upgrade.md) and run
the affected gameplay path. Compilation alone cannot show whether a save
can be restored or whether the peer receives the intended values.

## Regenerate documentation contracts

Each checked interface owns its generator. Run the affected generator with `--write`, then verify all outputs:

```bash
python BuildTools/docs_diagrams.py --write
python BuildTools/docs_reference.py --write
python BuildTools/docs_prepare.py --external
python BuildTools/docs_validate.py
```

Preparation writes public root endpoints and Ruby dependency/domain files into ignored `Workspace/Documentation/`. Use `python BuildTools/docs_site_build.py` for rendering and endpoint export to `Workspace/DocumentationSite/`; the authored Jekyll config is `Docs/Site/_config.yml`. Contract models and reviewed images still require their owning generators.

Focused format/CLI/CMake generators are listed in [Generated API and Metadata](../../reference/metadata/index.md). `docs_validate.py` checks byte-for-byte freshness; it is not a replacement for the focused semantic test.

For a source/API change, compare against the base revision:

```bash
python BuildTools/docs_contract_diff.py \
  --baseline-git-ref <base> \
  --current-dir Docs/generated \
  --dispositions Docs/contract-change-dispositions.json \
  --write \
  --enforce
```

Complete the required owner, migration, release-note, and compatibility dispositions. Never edit generated JSON merely to silence the comparator.

## Dependency order

Use this order when a change crosses layers:

1. update source contracts, project configuration, authored content, and tests;
2. reconfigure and regenerate native sources;
3. compile native targets and scripts;
4. bake resources and side-specific metadata;
5. run focused native/content/runtime tests;
6. regenerate canonical documentation models, source-owned diagrams and
   screenshot catalogs, and Markdown projections;
7. regenerate example and snippet inventories, localization status, then route,
   site, search, AI-evaluation, and AI-delivery artifacts;
8. run aggregate documentation validation and contract diff;
9. inspect the final diff for unexpected generated churn.

Later steps may consume hashes or inventories from earlier ones. Running site/AI generation before canonical pages are current can produce internally consistent but stale delivery artifacts.

## Review generated changes

Review the input and output together:

- generated symbols should trace to a source tag/template;
- generated settings/options should trace to their runtime-consumed interface;
- baked files should trace to exactly one resource pack and baker;
- side-specific metadata should agree where a contract is paired;
- removed IDs need migration and compatibility review;
- unrelated mass churn usually indicates a path, ordering, line-ending, toolchain, or non-determinism problem.

Generated artifacts should be deterministic for the same inputs. Run the generator twice or use its `--check` mode to prove this before committing.

## Recovery

| Failure | Recovery |
|---|---|
| Generated source does not compile | Fix the source tag/template or project registration, reconfigure, then rebuild |
| Script compiler and runtime disagree | Ensure every enabled backend uses the same config, Engine revision, and fresh generated metadata; for Managed also inspect the target assembly and `ManagedRuntime/` payload |
| Formatter changes `T?`, a cast/template form, or a named argument | Use the Engine-aware wrapper from [AngelScript Style and Refactoring](../scripting/style-and-refactoring.md), not raw clang-format |
| Metadata sides disagree | Fix paired declarations and rebake both sides |
| Incremental resources stay stale | Run `ForceBakeResources`; inspect pack selection and baker dependency tracking |
| Documentation `--check` fails | Run the named generator with `--write`, then inspect why source changed |
| Contract diff reports a break | Restore compatibility or add the exact reviewed disposition; do not hide the model delta |
| Site/search/AI output changes unexpectedly | Regenerate canonical pages first, then delivery artifacts in dependency order |

## Update discipline

Every Engine or embedding-project update is a generation-bearing change. Record old/new revisions, audit the complete range, identify affected generated layers, regenerate in dependency order, and update owning docs/tests in the same work. A green native build alone is not evidence that scripts, resources, metadata, documentation, or compatibility outputs are current.
