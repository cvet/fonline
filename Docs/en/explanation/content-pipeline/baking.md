---
layout: default
title: Baking Pipeline
document_id: baking-pipeline
locale: en
permalink: /Docs/en/explanation/content-pipeline/baking.html
---

# Baking Pipeline

Start with the configured `BakeOutput` for the profile you built. A file can be present in development and absent from the installed game. Follow one resource from its source to the target.

| Symptom | Where to check |
| --- | --- |
| Missing from the loose output tree | Check the pack's input directories, `Bakers`, file extensions and `Baking.ExcludeContent`. Look for the converted output name. For a [map](../../how-to/content/map-format.md), check its prototype name and placements. |
| Present on disk, missing from `Resources.usage.json` | Check `Packs` for the exact pack-relative path. With [filtering](#resource-usage-manifest) enabled, follow a selected asset's `Reasons` and check for a typed root or dependency. A path composed in a script needs an explicit reference. |
| Listed but absent from the installed game | Check the pack's role and file suffix against the application being [packaged](../../how-to/release/packaging.md). Test the installed build without development resource mounts. |
| The log says `Baking complete!` but the command failed | This line precedes publication of the manifest, markers and [reports](#master-bake-report). Read the remaining diagnostics and check the exit code before using this tree. |

See [Tools](../../../Tools.md) for the other engine tools.

## Contract status

The baking pipeline is a revision-pinned `experimental` contract. The Engine owns the resource-pack schema, built-in baker names and ordering, incremental/full-rebuild behavior, private runtime payloads, report schema, and the extension hook. An embedding project owns its pack names, input layout, custom bakers, side assignment, content policy, generated project sources, and release acceptance.

Treat the current Engine source and generated contract models as authoritative. A project configuration demonstrates one composition of the pipeline; it does not redefine the reusable baker contract.

Baking writes loose target-specific outputs. Packaging then selects each logical pack's files from the bake's `Resources.usage.json`, applies its target filter, and writes a deterministic `.fores` base; the executable's `Embedded` pack remains ZIP. A client update may pair a full `.fores` with one append-only writable `.patch.fores`, and a disposable `Resources.foindex` accelerates merged lookup. The byte-level format, hash identities, validation, and recovery rules belong to [Resource Pack Format](../../../ResourcePackFormat.md), while client synchronization belongs to [Client Runtime Split and Updater](../runtime/client-updater.md). `BuildTools/measure_resource_packs.py` compares real baked-tree formats with optional readback verification; `analyze_resource_corpus.py` estimates source distribution and index cost without writing packs.

## Source paths inspected

- `BuildTools/cmake/stages/ScriptsAndBaking.cmake`
- `BuildTools/cmake/helpers/Build.cmake`
- `BuildTools/cmake/helpers/WriteBuildHash.cmake`
- `Source/Common/Settings.h`
- `Source/Common/Settings.cpp`
- `Source/Applications/BakerApp.cpp`
- `Source/Applications/BakerLib.cpp`
- `Source/Tools/Baker.h`
- `Source/Tools/Baker.cpp`
- `Source/Tools/BakingContext.h`
- `Source/Tools/BakingContext.cpp`
- `Source/Tools/BakingReport.h`
- `Source/Tools/BakingReport.cpp`
- `Source/Tools/ResourceUsage.h`
- `Source/Tools/ResourceUsage.cpp`
- `BuildTools/resource_usage.py`
- `Source/Tools/MetadataBaker.h`
- `Source/Tools/MetadataBaker.cpp`
- `Source/Tools/ConfigBaker.h`
- `Source/Tools/ConfigBaker.cpp`
- `Source/Tools/RawCopyBaker.h`
- `Source/Tools/RawCopyBaker.cpp`
- `Source/Tools/AudioBaker.h`
- `Source/Tools/AudioBaker.cpp`
- `Source/Tools/ImageBaker.h`
- `Source/Tools/ImageBaker.cpp`
- `Source/Tools/SpriteGeometryBaker.h`
- `Source/Tools/SpriteGeometryBaker.cpp`
- `Source/Common/SpriteGeometry.h`
- `Source/Common/SpriteGeometry.cpp`
- `Source/Tools/SpriteMeshing.h`
- `Source/Tools/SpriteMeshing.cpp`
- `Source/Common/SpriteResource.h`
- `Source/Common/SpriteResource.cpp`
- `Source/Tools/EffectBaker.h`
- `Source/Tools/EffectBaker.cpp`
- `Source/Tools/ProtoBaker.h`
- `Source/Tools/ProtoBaker.cpp`
- `Source/Tools/MapBaker.h`
- `Source/Tools/MapBaker.cpp`
- `Source/Tools/TextBaker.h`
- `Source/Tools/TextBaker.cpp`
- `Source/Tools/ProtoTextBaker.h`
- `Source/Tools/ProtoTextBaker.cpp`
- `Source/Tools/ModelMeshBaker.h`
- `Source/Tools/ModelMeshBaker.cpp`
- `Source/Common/ModelMeshData.h`
- `Source/Common/ModelMeshData.cpp`
- `Source/Tools/ModelInfoBaker.h`
- `Source/Tools/ModelInfoBaker.cpp`
- `Source/Tools/ParticleBaker.h`
- `Source/Tools/ParticleBaker.cpp`
- `Source/Common/AnimationInfo.h`
- `Source/Common/AnimationInfo.cpp`
- `Source/Common/ModelBounds.cpp`
- `Source/Common/ModelBounds.h`
- `Source/Tools/ModelBoundsCalculator.h`
- `Source/Tools/ModelBoundsCalculator.cpp`
- `Source/Tools/ModelSourceLoader.h`
- `Source/Tools/ModelSourceLoader.cpp`
- `Source/Tools/ModelAnimationConverter.h`
- `Source/Tools/ModelAnimationConverter.cpp`
- `Source/Common/ModelAnimationData.h`
- `Source/Common/ModelAnimationData.cpp`
- `Source/Tools/AngelScriptBaker.h`
- `Source/Tools/AngelScriptBaker.cpp`
- `Source/Tools/ManagedScriptBaker.h`
- `Source/Tools/ManagedScriptBaker.cpp`
- `Source/Tools/NativeScriptBaker.h`
- `Source/Tools/NativeScriptBaker.cpp`
- `Source/Tests/Test_BakerSetup.cpp`
- `Source/Tests/Test_MetadataBaker.cpp`
- `Source/Tests/Test_ConfigBaker.cpp`
- `Source/Tests/Test_RawCopyBaker.cpp`
- `Source/Tests/Test_AudioBaker.cpp`
- `Source/Tests/Test_ImageBaker.cpp`
- `Source/Tests/Test_EffectBaker.cpp`
- `Source/Tests/Test_ProtoBaker.cpp`
- `Source/Tests/Test_ProtoTextBaker.cpp`
- `Source/Tests/Test_MapBaker.cpp`
- `Source/Tests/Test_TextBaker.cpp`
- `Source/Tests/Test_ModelBaker.cpp`
- `Source/Tests/Test_ParticleBaker.cpp`
- `Source/Tests/Test_ModelMeshData.cpp`
- `Source/Tests/Test_ModelAnimationData.cpp`
- `Source/Tests/Test_ModelAnimationConverter.cpp`
- `Source/Tests/Test_ModelSkeletonCompatibility.cpp`
- `Source/Tests/Test_ModelSourceLoader.cpp`
- `Source/Tests/Test_OzzAnimation.cpp`
- `Source/Tests/Test_AngelScriptBaker.cpp`
- `Source/Tests/Test_ManagedScriptBaker.cpp`
- `Source/Tests/Test_NativeScripting.cpp`

## What baking does

Baking turns project resources and configuration into runtime-ready output. The build pipeline creates `BakeResources` and `ForceBakeResources` command targets in `BuildTools/cmake/stages/ScriptsAndBaking.cmake`. Those targets run the project baker application with the embedding project's main config applied.

At runtime/source level, baking is owned by:

- `Source/Applications/BakerApp.cpp` — executable app wrapper that constructs `MasterBaker` and calls `BakeAll()`.
- `Source/Applications/BakerLib.cpp` — exported library entry point `FO_BakeResources()` for library-based baking flows. An unpackaged application normally pre-bakes resources on startup. `Baking.PrebakeOnStartup = False` skips that pass when a launcher has already baked the output for several processes. On Linux a linker export map makes this the shared library's only public symbol, and a post-build symbol check enforces that ABI. All allocator and engine implementation symbols bind locally, so loading a release baker into a sanitizer host cannot interpose on host allocation or global runtime state.
- `Source/Tools/Baker.h` / `Source/Tools/Baker.cpp` — shared baking context, baker setup, data source, output writing, and `MasterBaker`.
- `Source/Tools/BakingReport.h` / `Source/Tools/BakingReport.cpp` — report data contracts, thread-safe aggregation, JSON serialization, and report-path construction.

### Output names are reconciled with the names bakers addressed

`MasterBaker::BakeAllInternal()` reconciles the output tree with the names the bakers actually addressed, in two steps around the outdated-output sweep:

1. `ReconcileStaleCasedOutputDirs()` walks the expected output directories shallowest first and renames any that differ from the expected spelling by letter case only, logging `Rename stale-cased dir <from> to <to>`. Directories go first because renaming a file into a differently-cased parent resolves straight back to the existing directory and leaves its name untouched, and shallowest-first means every rename lands inside a parent whose own name is already correct.
2. After the sweep, the same comparison is applied to files, logging `Rename stale-cased file <from> to <to>`.

This exists because a case-only rename of an input is otherwise invisible on a case-insensitive filesystem. The output stream or directory creation reuses the old directory entry, the outdated sweep compares case-folded paths, and incremental baking may then skip the apparently current artifact. Runtime lookup remains exact, so the stale spelling becomes an unresolvable resource.

The expected names come from `BakeChecker`, so a baker whose output differs from its source registers the output path. `ImageBaker` registers Fallout critter `.frm` frames in lowercase and a `.fr0`..`.fr5` direction set as one `.fofrm` for critters or `.frm` elsewhere. This keeps reconciliation from restoring the source spelling over the name runtime lookup expects. `ScanModeRegistersTheResourceEachSourceBakesTo` checks registered names against the written resources.

Reconciliation runs once per bake over the outputs the bakers already produced. It neither adds per-write work nor deletes and recreates content, and it also repairs outputs skipped as up to date. On a case-sensitive filesystem the ordinary outdated sweep removes the old name and reconciliation has nothing to do. `BakerMasterRenamesStaleCasedOutputAfterCaseOnlyInputRename`, `BakerMasterRenamesStaleCasedOutputDirAfterCaseOnlyInputDirRename`, and `DiskFileSystemNameCase` pin both the pipeline and filesystem contracts.

## Output ownership and competing processes

`MasterBaker::BakeAll` acquires an exclusive `<output-directory>.lock` before
creating a report or deleting the previous report, success marker or outputs.
Existing path components are canonicalized, so relative, trailing-separator and
directory-alias paths share the same lock. The output must name a directory
below a filesystem root. The owner retains the lock through error handling and
both report writes; RAII releases it on return, including failed baking.

The sibling file survives a forced output rebuild. Leave it in place: its
existence does not mean a bake is running. Removing a held POSIX lock file can
let another process lock a new inode at the same name. A competing or otherwise
unavailable lock fails immediately with `Resource baking output lock is
unavailable` and leaves the previous reports, hash and resources unchanged,
including a repeat call on a previously used `MasterBaker`. Check the running
owner and directory permissions, then retry after it exits. Parent directories
and the empty sibling lock may be created even when acquisition fails.

The standalone Managed script compiler uses the same lock. When a Metadata or Managed pack is requested it invalidates `Resources.build-hash` and `Resources.usage.json` before processing the first pack. Both a partial failure and a successful compilation require another bake before packaging. The previous report describes the last full pipeline run.

The native baker alone writes `Resources.build-hash`, using its compiled
`FO_BUILD_HASH`, before releasing the output lock. `AddBakingTarget` has no
post-process resource-marker writer; an unlocked CMake write could otherwise
mark another process's incomplete rebuild as successful. Native binary markers
still use the configured hash helper. Reconfigure and rebuild for a new revision.

In builds with `AS_DEBUG`, an AngelScript pack also requires the working
directory's `AS_DEBUG.lock` before output mutation. Baker processes using that
same directory refuse concurrent debug compilation even for different resource
outputs. AngelScript role compilers and packs at their script-baking order run
sequentially because bytecode diagnostic filenames are shared. Other pack
orders retain their configured mode. Release builds retain ordinary pack and
role parallelism and do not acquire the diagnostic lock. Use separate working
directories for independent debug bakes; this lock does not govern arbitrary
external AngelScript compilers. Both lock files are process-owned handles and
are released by the OS on process exit; they are not PID sentinels.

`DiskFileSystem` lock/move/Unicode tests, `BakerMasterRawCopy`, its failure and
forced-rebuild cases, and `BakerMasterAngelScriptMultiplePacks` cover these
boundaries. Process integration must additionally verify a refused second
owner, byte-identical protected outputs, and successful reuse after normal or
abrupt owner exit. A lock protects cooperating bakers; it is not a transaction
over the produced resource set.

## Resource usage manifest

`Baking.FilterResources` defaults to `False`: export every available output registered by current bakers. `True` enables typed-root/runtime-dependency filtering. `MasterBaker::BakeAllInternal()` registers each pack in `ResourceUsage` (`Source/Tools/ResourceUsage.h` / `.cpp`) and publishes `Resources.usage.json` after baking. In both modes, `BuildTools/resource_usage.py` validates it and `package.py` packages its lists, subject to pack roles and target suffix restrictions.

The manifest carries integer `Version = 2`, `BuildHash` and `BakingConfigHash`. `Packs` maps every configured pack to sorted, exact pack-relative paths, retaining empty arrays. `OnDemand` lists, for the packs that have any, the part of those paths a client installs without; see [on-demand resources](#on-demand-resources). Diagnostic `Reasons` maps `<pack>/<path>` to inclusion reasons; packaging ignores it.

### Manifest lifecycle

`BakeAll()` acquires the exclusive output lock before deleting the previous manifest or mutating outputs. A refused lock preserves resources, reports, manifest and markers. Success writes `Resources.usage.json.tmp`, renames it into place, then writes `Resources.baking-config-hash`, `Resources.content-selection` and `Resources.build-hash` in order. The baker uses content selection when deciding whether to rebuild. Packaging checks the configuration and build hashes.

Both incremental and forced bakes produce the complete loose tree. Disabled filtering includes unreferenced assets and standalone image outputs without root/dependency traversal. Unrelated files and private caches are not outputs; the sweep removes outputs no baker addressed. Required outputs must exist in both modes. Rebuild/rebake after changing the setting for coherent manifests and markers.

### Root references

With `Baking.FilterResources = True`, `ResourceUsage::CollectReferences()` re-reads root references from the baked output on every run, including cache hits; a previous manifest is never reused as a source. Roots are:

- the `Render.ImGuiDefaultEffect`, `Render.CritterStubSpriteName` and `Render.ItemStubSpriteName` settings, from the applied config and the baked client config;
- every resource-typed property of every typed baked prototype — server and client metadata, including `FixedType` rows from authored prototype containers — through `ResourceUsage::AddProperties()`;
- the same resource-typed properties of placed map entities (critters on the server side, items on both sides), restored from the baked map blobs.

`AddProperties` is a typed property read, not a scan of arbitrary strings: it visits only properties whose base type is resource, and only a nonempty scalar `hstring` or a nonempty `hstring[]` array; any other resource-typed shape is a baking error. Each root must name an actual baked output path — a reference with no baked provider fails the selection with `Referenced resource has no baked output`, so root paths always map to the names bakers actually wrote.

Each metadata pass skips properties disabled for its role. A server-only or client-only `Resource` field is collected by its active role and contributes to the shared selection.

### Output kinds and registration

Every baker output is registered as `Required` or `Resource`:

- `BakingContext::CheckOutput()` registers paths even on cache hits; `WriteData()` registers writes. A second baker claiming the same path fails; `Required` upgrades `Resource`.
- Per-baker context copies default custom outputs to `Required`; `Embedded` forces that kind. Built-in image, audio, effect, particle, model and raw-copy outputs are `Resource` unless `KeepOutput()` marks them `Required`. This preserves structural `SpriteInfo`/`ModelAnimationInfo` indexes, default effects and embedded content.

### Selection and dependency closure

With filtering enabled, `ResourceUsage::Select()` first checks `Required` outputs, failing with `Required baked output is missing` when absent. Roots select every available provider of their path, preserving pack identity. Selected outputs contribute their owner's `CollectResourceDependencies()` transitively to a fixed point.

That dependency edge is the runtime closure: what the output loads at runtime beyond itself. The default implementation returns no dependencies, so a custom baker that owns runtime companions must override it; the built-in closure covers effect current-pass companions, the render effect named by a FOFRM, model meshes, attachments, textures and effects, and the textures, effects and external files of particles. FOFRM composition inputs are bake-time dependencies only: after flattening, the composed `.fofrm` output is the export edge, and a source image a flattened sprite consumed does not become an export edge merely by having been read.

In this opt-in mode, a complete local cache therefore does not imply export. An output that stays baked and up to date is dropped from the manifest as soon as nothing requires it: removing the last reference removes the file from packaging on the next bake even though the cached asset remains in the local tree, and flattening an FOFRM never ships its input PNG merely because the image cache consumed it. The reverse also holds — a standalone consumed source is exported when an independent `Resource` reference or a model-texture dependency names its path, while unreferenced source copies in the cache are absent from package lists.

Model and particle descriptors are read from their own physical pack. A
`ResourceProviderCallback` exposes every current, available provider of a dependency
path; model collectors combine their meshes and child descriptions, including
relative texture overrides. The resulting shared allowlist is a conservative union.
Unclaimed stale files cannot become resolver candidates. Map inclusion reasons read
`Map <baked map> <entity type> <prototype> property <property>`: grouped by source map,
entity type, prototype and property rather than repeated for placement IDs, so a tool can
derive each map's closure and tell which placed prototype selected an output.

### Forced inclusion for opaque runtime names

With filtering enabled, opaque JSON/INI, Spine and script-composed names need explicit roots. The registry has no wildcards, recursion, arbitrary-string scanning, constructor interception or silent full-export fallback. Declare an ordinary `FixedType`, such as `ResourceSet` with an `hstring[] Resource` `Files` property, and populate its rows: the same collector reads their typed resource properties. No type name has special parsing and no constructors execute. With the default `False`, these catalogs are unnecessary. Pack roles and target suffix filters still apply.

Declare:

```text
///@ FixedType Common ResourceSet
///@ Property ResourceSet Common hstring[] Files Resource
```

Then author:

```ini
[ResourceSet]
$Name = Startup
Files = "Interface/Example With Space.png" \
 "Music/Example.ogg"
```

These rows are ordinary prototype sections. The `Proto` baker reads them only in a pack whose `Bakers` include `Proto`, and only from files whose extension is listed in `Baking.ProtoFileExtensions` (default `fopro`). Rows in a `.foinfo` file therefore need `foinfo` added to that list, such as `Baking.ProtoFileExtensions = fopro foinfo` in `BuildTools/tests/check_resource_usage_pipeline.py` (keep the extensions the project already lists, such as `fomap`); otherwise author them in a `.fopro` file. The `.foinfo` files that Engine bakers write, `SpriteInfo/<PackName>.foinfo` and `ModelAnimationInfo.foinfo`, are baked sprite and model-animation indexes, not authored catalogs.

### On-demand resources

A project can leave part of the selected resources out of the client installation, so that the server hands them over while the player moves through the world. The bake decides which resources qualify; packaging splits them off. Nothing is left out by default. [Resource Delivery on Demand](../runtime/resource-delivery.md) describes how the resources reach a running client, and which kinds a client can use before they arrive.

Three settings describe the choice, and they need `Baking.FilterResources = True`:

- `Baking.OnDemandPacks` lists the packs whose resources may be left out. A pack that clients do not install is an error.
- `Baking.OnDemandReferences` lists the references that do not require installation. Any other reference keeps its resource installed.
- `Baking.OnDemandOwners` lists the owner types the project will ask content for, `Map` by default.

| Reference rule | Meaning |
| --- | --- |
| `Item.PicMap` | The property of any `Item` prototype and of any `Item` placed on a map. |
| `Item:Barrel.PicMap` | The same property of one prototype and of its placements. |
| `Map` | The baked client data of every map. |
| `Map:Harbor` | The baked client data of one map. |
| `!Item:Barrel.PicMap` | An exception: this reference requires installation whatever the other rules say. |
| `!Map:Harbor` | An exception: the map data, what the map prototype names and everything placed on that map stay installed. |

A resource is left out only when all of these hold:

- its pack is listed and no other pack provides the same path;
- every reference to it is allowed, and nothing installed depends on it;
- it is client content, not a path of one side such as `-server`;
- an owner of a listed type needs it, directly or through a dependency.

The last condition keeps installed what only a prototype names: nobody would ask for it. An item that a map places out of sight, `Hidden` or inside a container, does not make the map an owner either, since the list of a map must not reveal it. A rule that matches nothing fails the bake, as does a malformed one.

The bake cannot see a name composed in a script. When a script and a map use the same resource, declare it in a [forced inclusion](#forced-inclusion-for-opaque-runtime-names) row, which then keeps it installed.

`MasterBaker` writes two files beside the packs before it publishes the manifest, and removes both at the start of a bake (`Source/Common/OnDemandResources.h`):

- `Resources.ondemand` describes each resource left out: its pack, path, size, content hash and dependencies, and the owners that need it. It names every such resource and map, so it goes to the server only.
- `Resources.ondemand-digests` is a sorted list of 8-byte digests, each made from the path, size and content of one resource. A client can tell by it whether a resource it already holds belongs to this build. It contains no names.

The [packaging guide](../../how-to/release/packaging.md#resource-selection) describes where both files and the resources go.

## CMake entry points

`BuildTools/cmake/stages/ScriptsAndBaking.cmake` defines `AddBakingTarget` as a validated project-interface helper and uses it to create the standard baking commands after application targets are available.

Current target responsibilities:

- `BakeResources` is created through `AddBakingTarget(BakeResources)` and runs the project baker with `-Baking.ForceBaking False`.
- `ForceBakeResources` is created through `AddBakingTarget(ForceBakeResources FORCE)` and runs it with `-Baking.ForceBaking True`.
- Both standard targets apply the embedding project's main config through `-ApplyConfig <FO_MAIN_CONFIG>` and use the default subconfig `NONE`.
- Every target created by `AddBakingTarget` works from `FO_OUTPUT_PATH`, depends on `CodeGeneration`, and lets the native baker write `Baking/Resources.build-hash` while holding its output lock. The marker uses the same configured `FO_BUILD_HASH` as the native baker and applications; a later Git HEAD change cannot relabel the completed bake. Reconfigure, rebuild and rebake when the source revision changes.
- `CompileAngelScript` and `CompileManagedScripts` depend on `CodeGeneration`, so metadata and generated code cannot lag behind these compile targets or a bake invocation. The native C++ backend has no compile target: the bake itself builds its libraries.

After `SetupScriptsAndBaking()` has run, an embedding project can add a target for a project-owned subconfig without copying the baker command:

```cmake
AddBakingTarget(Game_PublicResources
    SUB_CONFIG PublicGame
    COMMENT "Bake public resources")
```

The full signature is `AddBakingTarget(<target> [SUB_CONFIG <name>] [FORCE] [COMMENT <text>])`. `SUB_CONFIG` defaults to `NONE`, `COMMENT` defaults to `Bake resources`, and `FORCE` changes `-Baking.ForceBaking` from `False` to `True`. Unknown arguments and keywords without values fail at configure time. The embedding project owns the additional target name and the referenced subconfig.

The actual final target names that depend on these commands are project/preset-dependent. Do not document one embedding project's target names as universal engine behavior.

## Runtime classes

### `BakingContext`

`Source/Tools/BakingContext.h/.cpp` encapsulates state initialized from passive
`BakingContextOptions`. Settings/files stay borrowed; report and const graph stay
shared. Use `Get*` accessors and `GetAsyncMode()`; configure modes/graph before tasks.

`CheckOutput()` calls the checker once if present, applies `required` (including
`false`), then reports the result once. `HasBakeChecker()` detects absence.
`WriteData()` returns the writer result and reports only successful submissions.

`IsImageOutputOwned(path)` recognizes consumed sources and this pack's image roots;
without a graph it returns `false`. Report methods are no-ops without a collector.

Changed outputs use `fs::write_file`: an exclusively created temporary file
beside the destination is written, flushed and closed before `fs::replace_file`
publishes it. Existing readers retain the previous bytes; new opens receive the
complete replacement. A failed write or publication preserves the destination and
removes the temporary file. Unchanged outputs keep their existing comparison and
timestamp behavior.

Both `MasterBaker` outputs and `BakerDataSource::WriteData` use this publication path. Baking reports, the successful `Resources.build-hash` marker and Effekseer dependency-cache snapshots also publish complete files atomically; their contents, successful-bake ordering and unchanged-resource timestamp rules are preserved.

Windows attempts an OS/filesystem-specific POSIX rename path when ordinary replacement fails. This does not guarantee replacement of every loaded image or CRT-held file: an open consumer may still refuse publication, and the Baker must report failure while retaining the previous output. Engine disk readers permit delete sharing and retain their old bytes after successful replacement. Validate managed assembly publication through the actual backend/bake route; a shared reader test alone does not prove every mapping mode. The helper flushes the stage without adding directory synchronization or promising power-loss durability for the rename.

`Source/Tests/Test_DiskFileSystem.cpp` covers replacement with an existing reader,
exclusive creation without truncation, destination preservation and temporary-file
cleanup after publication failure. The low-level contract is owned by
[Essentials](../../reference/native/essentials.md#filesystem-compression-sockets-and-work-threads).

### `BaseBaker`

The abstract base for individual baker implementations. Each baker provides:

- `GetName()` — stable baker name used by setup/config selection.
- `GetOrder()` — ordering key for deterministic bake ordering.
- `BakeFiles()` — the actual file transformation step.

Cross-pack dependencies use distinct stages: `ParticleBaker` runs before
`ModelInfoBaker`, which runs before `ProtoBaker`, which runs before `MapBaker`.
Model descriptions may reference baked particle resources, prototypes may
reference the baked model descriptions, and maps consume baked prototypes;
none of those validation steps may race publication by its dependency during a
clean or forced rebuild.

`BaseBaker::SetupBakers()` in `Source/Tools/Baker.cpp` creates requested bakers and then calls `SetupBakersHook()` so external/project code can extend the baker list.

Each baker receives its own named copy of `BakingContext`, sharing the collector
and read-only image graph while retaining its own baker identity. Context methods
handle output attribution directly, including asynchronous work, without wrapping
callbacks on each copy. The protected `BaseBaker` helpers forward to those methods
so existing subclasses can keep using them.

### `MasterBaker`

`MasterBaker` coordinates a configured bake pass through `BakeAll()`. It is the app-facing type used by both `BakerApp.cpp` and `BakerLib.cpp`.

`MasterBaker` also owns the one report collector for that bake attempt and
finalizes the report after either success or failure.

Before parallel pack preparation, `MountSharedInputDirs()` mounts each distinct configured `InputDirs` path once. Every pack context borrows the resulting read-only source through `DataSourceRef`, and the owning registry lives for exactly that `BakeAllInternal()` pass. Packs still apply their own include/exclude filters and preserve configured output semantics, but packs sharing a large authored tree no longer walk and cache that directory independently. Source-local name filtering preserves first-seen order while using a set of already-added names, so duplicate suppression is linear rather than repeatedly scanning the accumulated result.

Before preparing packs, the master checks `Resources.baking-config-hash` against `FO_BAKING_CONFIG_HASH`. Missing/changed baking-impact options clear the output tree and force a complete rebuild; unchanged options permit incremental reuse. The [configuration fingerprint](../../how-to/build/project-configuration.md#baking-configuration-fingerprint) owns option registration and scope.

### `BakingReport`

`BakingReport` is defined in its own `Source/Tools/BakingReport.h` / `.cpp`
module. The header owns the common report DTOs and write-result contract; the
implementation owns aggregation, sprite-mesh analysis, JSON construction, and
the output report path. `Baker.cpp` only drives its lifecycle and forwards bake
events to it.

### `BakerDataSource`

`BakerDataSource` adapts resource inputs/outputs to the engine `DataSource` interface. It tracks input resource packs, output resources, cache checks, and output path construction. `Reindex()` reconstructs its input mounts, baker instances, file collections, and output index, returning whether the indexed paths or source write times changed. Long-running tools can therefore discover and on-demand bake added or changed resources without replacing cached directory lookup with repeated disk scans. Output-discovery dry runs and later lazy, per-file baking do not attach the master-bake report collector and are therefore deliberately absent from the report.

An output whose baker reports `ALWAYS_STALE_INPUT_WRITE_TIME` instead of a source write time, such as a `ConfigBaker` config, has no timestamp to compare. The first lazy lookup after an index pass rebakes it and records the fresh output's write time, so later lookups reuse that output until the next `Reindex()` without repeating the bake.

## Master bake report

Once `MasterBaker::BakeAll()` holds the required locks, it starts a report for this pass. A lock refusal leaves earlier reports untouched. A successful full rebuild writes a second copy for analysis of the entire content set.

```text
BakeOutput = Baking
runtime resource directory = Baking/
report = Baking/Baking.report.json
last complete-corpus report = Baking/Baking.full.report.json
```

The previous report is removed before baking starts. After the bake finishes,
`MasterBaker` marks the new report `success` or `failed`, serializes all data
collected up to that point, and writes it even when resource preparation or a
baker failed. `failureMessage` carries the caught exception text, and baker
entries that were registered but never reached remain `not_run`. Failure to
write the report is itself a failed `BakeAll()` result, so every successful
bake pass has its matching report.

An incremental pass leaves `Baking.full.report.json` alone. A forced rebuild that clears the output directory removes the old snapshot even if baking subsequently fails. Archive it elsewhere before a comparison. If writing the full report fails, the ordinary report may already say `success` despite the failed command.

Outdated runtime-resource cleanup skips any `*.report.json` file directly in
the `BakeOutput` root (`REPORT_FILE_SUFFIX` in `Baker.h`). The suffix covers the
two standard reports and project-provided diagnostic artifacts written beside
them. Runtime resources always live below a pack directory, so the root-only
rule cannot preserve a genuinely stale baked resource.

The report is written directly into the `BakeOutput` root after runtime-resource
cleanup finishes. It is never mounted in the baked `FileSystem`, registered as
a baked output, or consumed as a runtime resource. It is removed before the next
bake attempt starts, so analysis data does not change the resource set delivered
to a client or server.

The top-level lifecycle fields are:

- `schemaVersion`, currently `1`;
- `status` and `failureMessage`;
- `buildHash`, `bakingConfigHash`, `bakeOutput`, and total `durationMs`;
- `mode.forceRequested`, `mode.fullRebuild`, `mode.rebuildReason`, and
  `mode.singleThread`. Rebuild reasons are `incremental`, `requested`,
  `build_hash_changed`, `baking_config_changed`, `content_selection_changed`, or
  `missing_build_hash`. A missing build hash forces all checks even if the remaining markers permit keeping the cache.

`Resources.content-selection` is a private, versioned record. A missing record or a change to the pack definitions, sides, bakers, resolved inputs, filters or conversion settings triggers a full rebuild. These settings include the ordered language fallback declarations, prototype routing and parent policy, client text collections, audio quality, shader level and model bounds. A profile switch can change them even when the complete set of baked configuration files stays identical. Archive compression and scheduling alone do not invalidate conversions.

For aggregate script, metadata, prototype, map and text inputs the record also tracks each pack's sorted source names and providers. A membership change rechecks that pack even when the newest timestamp has not advanced. Text filters also depend on excluded names across packs. A changed output or removal of the final metadata or prototype aggregate invalidates later orders. The output sweep distinguishes text collections and languages and removes obsolete files before scanning map and prototype references for export. Editing a file in place while preserving its timestamp may still require a forced bake.

`measurementScope` prevents incremental samples from being mistaken for corpus
statistics. Input counts always describe the complete configured input
collection. Output activity and baker-specific details describe work performed
in the current pass. In particular, `Image.details.spriteMesh` measures only
frames rebuilt in this pass. `completeCorpusDetails` is true only when
`mode.fullRebuild` is true; run a force bake before using form percentages as a
distribution over the complete art corpus.

`totals` summarizes packs, distinct baker types, invocations, pack input files
and bytes, output checks, scheduled and up-to-date artifacts, submitted files
and bytes, changed and unchanged files, and removed outdated files. The same
data is available in two analysis views:

- `bakers` aggregates every baker name across all resource packs;
- `packs` contains input/output statistics, duration, and a nested baker entry
  for each individual resource pack.

Every baker entry has its order, `success`/`failed`/`not_run` state, invocation
counts, elapsed time, failure messages, and
`availableInputFiles`/`availableInputBytes`. The latter
describe the complete input collection visible to that baker, not only files
that match its own extension filter. Output statistics distinguish:

- `checked`: unique artifact paths passed to the incremental checker;
- `scheduled`: checked paths selected for rebuilding;
- `upToDate`: checked paths satisfied by the existing output;
- `cacheHitPercent`: up-to-date check calls divided by all check calls;
- `submitted`: unique paths produced by the baker;
- `changed`: submitted content written because its bytes changed;
- `unchanged`: byte-identical submitted content whose timestamp was refreshed.

Raw `checkCalls`, `scheduledCheckCalls`, `upToDateCheckCalls`, `submitCalls`, and
`submittedBytesAcrossCalls` remain available because some bakers intentionally
check or submit a path more than once. File
and byte groups include distributions by extension and the 25 largest paths.
The `details.counters` and `details.histograms` objects hold optional
baker-specific measurements while preserving the same common schema for every
built-in or externally registered baker.

### Image and sprite-mesh statistics

`ImageBaker` adds collection, direction, frame-slot, unique-frame, and shared
frame-reference counters plus a source-format histogram. Its detailed geometry
analysis is stored under `details.spriteMesh` in both the aggregate `Image`
baker entry and each per-pack `Image` entry.

The `settings` object records the effective `Enabled`, `AlphaThreshold`,
`MaxTriangles`, and `AreaSavingsWeight` values together with the internal
base-dilation and maximum-padding policies used by that bake. Per-frame
diagnostics separately record the actual dilation and simplification tolerance
of the selected candidate, so expanded detailed candidates are not reported as
if they used only the base dilation.

`frames` separates unique serialized frames from shared animation references.
The `mesh`, `quad`, and `empty` percentages use **unique, non-shared frames** as
their denominator; shared references are reported in `slots` and
`sharedReferences` but never inflate form percentages. The
`triangleHistogram` likewise reports both `percentOfMeshes` and
`percentOfUniqueFrames`. The vertex histogram uses mesh frames as its
denominator. Source-alpha connected components are counted for every unique
frame; dilated components have their own histogram and measured denominator.
Selected-candidate tolerance and actual-dilation histograms make fallback usage
visible without inspecting individual resources.

`selectionOrigins` explains which winning candidate family produced each mesh:

- `greedy_whole`, `greedy_components`, and `clustered_components`;
- `enclosing_triangle` and `enclosing_quad`;
- `detailed_constrained`, `detailed_simplified`, and `detailed_expanded`.

`quadReasons` explains why a unique non-empty frame retained quad geometry:

- `disabled` or `zero_dimensions`;
- `dilation_fills_frame`;
- `contour_extraction_failed` or `no_valid_candidate`;
- `score_preferred_quad`, when valid candidates existed but did not beat the
  quad score.

For `score_preferred_quad`, `bestRejectedCandidates` summarizes the best valid
candidate that lost to the quad: origin, triangle count, score, tolerance, and
actual-dilation distributions. The same candidate's vertices and area are
included in the affected top-list row. This is the direct diagnostic for
checking whether `AreaSavingsWeight` exchanges alpha area for triangles as
intended. Aggregate `geometry` and `area` blocks quantify the candidate
triangles, additional triangles over quads, recoverable frame area, and saved
pixels per additional triangle. Individual candidates also report the
`breakEvenAreaSavingsWeight` at which their area saving balances their triangle
cost.

`geometry` compares the actual submitted vertex and triangle counts (mesh
geometry plus four vertices/two triangles for every retained quad) with
all-quad baselines of four vertices and two triangles per unique frame. Empty
geometry submits no triangles, while the baseline intentionally represents how
the same frame slot behaved before
polygonal sprites. It also reports mesh-only vertices and triangles, the
triangle delta, and averages per mesh.

`area` keeps exact integer doubled areas as the canonical values, then adds
pixel-area and percentage views. It compares original unpadded quad area,
submitted geometry area, and visible pixels, and reports both total frame-area
savings and reduction of transparent overdraw. `cropping` reports how many
mesh frames serialize a smaller canvas than their source plus the saved RGBA
pixels and bytes. `padding` separately reports the serialized texture canvas,
frames that still expand beyond their source, added RGBA pixels and bytes,
padded-frame count, maximum padding, and the padding histogram. Expansion and
cropping are accumulated independently, so savings in one frame cannot hide
padding overhead in another.

The section also contains selection-score minimum/average/maximum values and
the fixed quad score, plus a per-resource classification (`mesh_only`,
`quad_only`, `empty_only`, or `mixed`). Five deterministic top-25 lists retain
the frame identity and all relevant geometry fields for direct investigation:

- `largestMissedSavings`: retained quads ranked by the absolute number of
  source-frame pixels that are not visible; this is a diagnostic opportunity
  estimate, not a claim that all of those pixels can be removed safely;
- `largestRejectedCandidateSavings`: score-rejected candidates ranked by the
  frame area they would actually save if selected;
- `mostComplexMeshes`: meshes ranked by triangle count, then vertex count;
- `largestCroppingSavings`: mesh frames ranked by serialized texture pixels
  removed by their exact geometry bounds;
- `largestPaddingOverhead`: frames ranked by added serialized canvas pixels.

Each top-list row includes separate source and actual baked-output paths,
direction, frame index, form, selection origin or quad reason, triangles,
vertices, source and dilated components, padding, chosen tolerance/dilation,
source and baked canvas pixels, visible pixels, submitted doubled area,
potential transparent pixels, padding overhead, cropping savings, and selection
score where one exists. Full tie-breaking includes both paths, direction, and
frame index, so the top lists remain deterministic under parallel baking.

During output discovery it visits resource packs in configured order so a later baker can read outputs declared by an earlier dependency (for example, model baking can load client metadata). When packs declare the same logical output path, the later registration replaces the earlier one; file resolution also searches packs from last to first, preserving the normal resource-overlay rule that later packs shadow earlier packs.

Model-info discovery registers output paths without validating cached model payloads:
linked descriptions from the same baker may not have entered the index yet. Normal
incremental and lazy baking still validate cached texture dependencies and reject
missing linked descriptions or animated model textures.

## Embedding-project pack design

`Source/Common/Settings.h` and `Settings.cpp` define the reusable `[ResourcePack]` state: authored `Name`, `InputDirs`, `InputFiles`, `IncludePatterns`, `ExcludePatterns`, `ServerOnly`, `ClientOnly`, `MapperOnly`, and `Bakers`, plus the derived `ConfigDir` of the declaring file. A name is mandatory, at most one side-only flag may be true, relative inputs resolve from `ConfigDir`, and the configured section order is preserved.

Mature projects and the independent TLA codebase converge on a few useful practices. They are recommendations, not extra Engine syntax:

- give each pack one clear responsibility and a stable name, such as metadata, scripts, text, prototypes, maps, visual resources, or sounds;
- list only the bakers that can transform that pack, instead of applying every baker to one broad input tree;
- place producer packs before consumers and use distinct baker orders for hard dependencies; bakers at the same order may run concurrently and must not consume one another's outputs;
- use `IncludePatterns` and `ExcludePatterns` to keep templates, editor-only inputs, and intentionally private sources out of runtime output;
- use one side-only flag when a pack truly belongs only to server, client, or mapper; an unflagged pack is delivered to server and client;
- prefer authored directories for normal source and `InputFiles` for mounted archives or data packs; do not edit baked output as source;
- run a force bake after an Engine revision, baker contract, global metadata, or dependency-graph change that invalidates more than timestamp-based incremental detection can prove.

`Baking.IgnoreInputDirs` (`string[]`, empty by default) removes input directories from baking. `Settings.inc` defines it as "Resource pack input directories left out of every pack, relative to the config declaring the pack; each must be an input of some pack". Each entry resolves against every pack's `ConfigDir` and removes an identical `InputDirs` entry; it does not filter a subdirectory of another listed input, because input directories are mounted recursively. Set it in a shipping sub-config to keep a separate directory, for example test scripts, out of shipping packs. An entry that is no pack's input fails settings application with a `SettingsException`, so a misspelled entry cannot ship the directory silently. `Source/Tests/Test_Settings.cpp` pins both behaviors; [Project Tests](../../how-to/project/project-tests.md#keep-test-sources-out-of-shipping-packs) shows the setup.

`Baking.ExcludeContent` (`string[]`, empty by default) selects content per profile at file granularity. Each entry is a resource glob (`*`, `**`, `?`) matched against an input file's path relative to the declaring pack's `ConfigDir`, such as `Maps/Dev/**` or `Quests/Test_*.foinfo`. A matched file is left out of every pack and every side before any baker runs, so neither server nor client receives an output of it, and `Baking.FilterResources` drops the resources only it referenced. An entry that matches no input file fails the bake with `Excluded content pattern matches no resource pack input file`. After the bakers finish, `MasterBaker` checks that the remaining content does not depend on what was excluded: it names every excluded file by its stem and every prototype section of an excluded prototype file by its `$Name`, splits each string of the baked server proto and map packs at characters other than letters, digits, `_`, `.`, `-` and `/`, and fails with `Included content references content the profile excludes`, logging each referencing pack and the excluded source, when a token equals such a name. The server packs carry every authored string of the bake, server-only values included, so typed references and composite ids alike are seen. Strings composed by scripts are not, and stay the responsibility of the profile's gameplay tests. `BakerMasterExcludedContent` in `Source/Tests/Test_BakerSetup.cpp` pins exclusion, the unmatched-pattern failure and the closure failure. The text bakers read the same excluded content: a raw entry that the project's text rules bind to an excluded prototype is left out of every text pack without a bake error, and the project's text filters receive the excluded content with every written pack; see [Text and Localization](../../how-to/content/text-and-localization.md#excluded-content-and-text-filters).

For the exact project-configuration grammar and precedence rules, see [Configure a Game Project](../../how-to/build/project-configuration.md). For generated-source ownership and recovery order, see [Generated Content Workflow](../../how-to/build/generated-content.md).

## Built-in baker types

`Source/Tools/Baker.cpp` registers built-in bakers when requested and enabled:

| Config name | Class | Order | Availability |
| --- | --- | ---: | --- |
| `Metadata` | `MetadataBaker` | 1 | always |
| `Config` | `ConfigBaker` | 2 | always |
| `ClientConfig` | `ClientConfigBaker` | 2 | complete client configuration outputs |
| `RawCopy` | `RawCopyBaker` | 4 | always |
| `Audio` | `AudioBaker` | 4 | always |
| `Image` | `ImageBaker` | 4 | always |
| `SpriteGeometry` | `SpriteGeometryBaker` | 4 | always |
| `Effect` | `EffectBaker` | 4 | always |
| `Text` | `TextBaker` | 4 | always |
| `ModelMesh` | `ModelMeshBaker` | 4 | `FO_ENABLE_3D` |
| `Managed` | `ManagedScriptBaker` | 3 | `FO_MANAGED_SCRIPTING` |
| `NativeScript` | `NativeScriptBaker` | 3 | `FO_NATIVE_SCRIPTING` |
| `AngelScript` | `AngelScriptBaker` | 4 | `FO_ANGELSCRIPT_SCRIPTING` |
| `Particle` | `ParticleBaker` | 5 | always; selected backend still depends on build options |
| `ProtoText` | `ProtoTextBaker` | 6 | always |
| `ModelInfo` | `ModelInfoBaker` | 6 | `FO_ENABLE_3D` |
| `Proto` | `ProtoBaker` | 7 | always |
| `Map` | `MapBaker` | 8 | always |

The particle/model/prototype/map stages intentionally form a strict dependency chain: particle outputs at order `5` are visible to model-info validation at order `6`, model descriptions are visible to prototype validation at order `7`, and baked prototypes are visible to map baking at order `8`. Bakers at the same order may run concurrently across resource packs and therefore must not consume one another's outputs.

When documenting a specific asset type, inspect the relevant baker class and its tests rather than inferring behavior from file extensions alone.

`ClientConfigBaker` inherits the configuration baking algorithm and order from
`ConfigBaker`; both classes live in the `ConfigBaker.h/.cpp` module.
It owns the `ClientConfig` name and writes complete client configuration files.
When both bakers are declared in the same pack, `ConfigBaker` leaves client files
to `ClientConfigBaker`, retaining the existing output names without duplicate
compact profiles. Ordinary `Bakers=Config` keeps its server/client outputs.
Packaging selects the existing sub-config once for native embedding and resources.
Use `Bakers=Metadata Config ClientConfig` in `Metadata`. Archives retain target
metadata/sidecars and one selected config; all profiles remain in bake output.
Server/client archives stay separate for startup and distribution.

### Image conversion failures

When an image conversion fails, the diagnostic names its source resource path
alongside the underlying error. All scheduled conversions are still awaited;
any conversion failure fails the pack rather than accepting incomplete output.

### Sprite geometry index

`SpriteGeometryBaker` (config name `SpriteGeometry`, order 4) turns the object
boxes declared by `.fofrm` descriptors into placement data, so the server, the
client and the Mapper derive the same map footprint without decoding pixels. Any
pack can select it; behavior never branches on `PackName`. It parses every
`.fofrm` in its pack and skips descriptors without `GeometryBox`; the box yaw, when given, is
added to the angle of every section. For each `[DirAngle N]`
section it searches shifts of the box base inside the origin cell, relative to
the main hex: the cell centre, the cell vertices, the midpoints of the edges the
cell shares with a neighbour, and a grid with a step of one eighth of
`GameSettings::MAP_HEX_WIDTH`. For one shift it measures the fraction of each
nearby cell that the base covers. The origin hex is always claimed, whatever its
coverage; any other cell is claimed when at least `Baking.FootprintCoverage`
percent of it is covered (default `50`, valid `1..100`, anything else fails the
bake). A shift qualifies only when the claimed cells are connected. Among
qualifying shifts the winner has the highest intersection over union of the base
and the claimed cells, then the largest margin from the coverage threshold of
the most contested cell the base touches, then the shortest shift, and finally
the earliest candidate. Each criterion keeps every shift within its tolerance of
the best value, `0.0001` for the two ratios and `0.001` ground units for the
shift length, so near-equal shifts fall through to the next criterion and the
choice does not depend on the order of comparison. A descriptor with no
qualifying shift fails the bake.

The result is one `SpriteGeometry/<PackName>.foinfo` index per pack, with one
section per boxed descriptor named by its resource path, sorted by that path.
Each section stores `SourcePath`, `GeometryVersion` (currently `1`),
`FootprintCoverage`, `GeometryBox` and parallel per-angle arrays in ascending angle
order. `GeometryBox` is `Width Depth Height`, followed by the normalized `Yaw` only when it
is not `0`, so an index of unyawed boxes is identical to one written before the yaw
existed and the reader accepts either form. The base of every angle is turned by
the angle plus the box yaw. `DirAngles`, `GroundShifts` and `ScreenShifts` give each angle and the
placement of the box relative to the main hex, as ground units and as a sprite
pixel shift. `LineCounts` and `Lines` carry the angle's `MultihexLines`, the
footprint relative to the main hex. `StripCounts`, `StripCuts` and `StripHexes`
describe the vertical screen strips and the footprint hex each strip belongs to.
`StripCuts` are ascending screen X offsets from the main hex centre, and
`StripHexes` index the first-visit walk of `Lines` from the main hex, which is
index `0`. The client reads them through `ItemFootprint::GetStrips` to draw a
standing item as clipped strips, as
[the rendering guide](../rendering/index.md#strips-of-items-with-sprite-geometry)
describes. A pack without boxed descriptors publishes an empty index. The writer
and the reader reject a `Lines` direction that is not below
`GameSettings::MAP_DIR_COUNT` and a `StripHexes` value that is not below the
length of that walk: the number of distinct hexes the lines visit, counting the
main hex and the hexes that a placement leaves outside the map.

The incremental rule rewrites the index when any `.fofrm` of the pack is newer
than it. It also rewrites it when the previous index was written for another
`GeometryVersion` or `Baking.FootprintCoverage`, or when its set of boxed
descriptors differs from the current one, so a changed setting or a removed
`GeometryBox` never leaves stale geometry beside the sprite. The baking report counts
`spriteGeometries` and `spriteGeometryAngles`.

`EngineMetadata` reads every mounted `SpriteGeometry/*.foinfo` at startup and
keys the records by resource name, like the animation indexes. When several
packs carry the same resource, the most recently mounted (highest-priority) pack
wins, as for `SpriteInfo`. The geometry only describes a sprite, so put the pack
that runs the baker on every runtime side that needs it: the server for
footprints, blocking and distances, the client for angle selection and the same
footprint, and the Mapper. The index may come from a separate pack over the same
inputs, like `ModelInfo`, but every side that loads a boxed `.fofrm` must have
it: without an index the loader reads the sprite whole, so an angle count other
than `1` or `GameSettings::MAP_DIR_COUNT` fails at load with
`Sprite file direction count is unsupported` and exactly
`GameSettings::MAP_DIR_COUNT` angles load silently as hex directions. All sides
must load indexes from the same bake, because a footprint computed from
different data desyncs blocking between server and client. Loading rejects an
index written for an unsupported `GeometryVersion`, so a layout change needs
matching binaries and a full rebake. See
[maps and movement](../../explanation/maps-and-movement.md#item-direction-and-footprint)
for how the footprint is resolved and
[the rendering guide](../rendering/index.md#single-angle-sprite-loading) for the
client side.

### Shared animation metadata

Shared animation metadata uses `AnimationInfo` as the aggregate record. The generic
record contains a `SpriteInfo` payload for 2D frame count, duration, directions,
and resolved per-frame bounds, plus a `ModelAnimationInfo` payload in
`FO_ENABLE_3D` builds for model and animation AABBs and typed animation
durations. `ReadSpriteResource` fills the sprite payload from the baked sprite
header and frame table. For metadata queries that must not load pixel payloads,
`ImageBaker` also writes one compact version 2
`SpriteInfo/<PackName>.foinfo` index per resource pack. The index is an
aggregate over published roots, with independent direction counts and per-frame
durations. Packs without roots publish an empty index before dependent bakers,
preventing stale metadata after last-root removal. An empty index is registered under `NO_SOURCES_INPUT_WRITE_TIME`, the earliest valid write time, because `BakerDataSource` rejects `0` as an unavailable write time. Successful snapshots retain entries: full/lazy baking
can restore a missing index without decoding unchanged pixels. Consumed inputs and
intermediate FOFRM are absent. Pack-local outputs remain distinct from cross-pack
resource winners. Sprite schema changes require matching binaries and a full rebake. The
common `ReadAnimationInfo` path reads those 2D indexes in every
build, reads `ModelAnimationInfo.foinfo` when 3D is enabled, and merges both payloads
by resource name in `EngineMetadata`. Baker-local statistics follow the same
ownership names (`SpriteInfoBakingStats` and
`ModelAnimationInfoBakingStats`) instead of using the aggregate `AnimationInfo` name.

When `FO_ENABLE_3D` is active, `ModelInfoBaker` emits the regular baked model
descriptions together with a model-specific `ModelAnimationInfo.foinfo` companion. Bounds
schema version 2 adds three
required root-space contracts to every model section:

- `ModelBoundsMin*` / `ModelBoundsMax*` store the aggregate of all emitted
  animation envelopes, with exact static geometry used only when the model has
  no animation mappings;
- `ViewBoundsMin*` / `ViewBoundsMax*` store a deterministic reference envelope:
  the configured `Animation.PreviewStateAnim` / `Animation.PreviewActionAnim`
  pair first, then the first valid animation or the static fallback;
- `BoundsStateAnimations` / `BoundsActionAnimations` and the parallel `BoundsMin*` /
  `BoundsMax*` arrays store the individual animation AABBs used by the runtime
  tight-crop predictor.

The baker samples every animation key, the midpoint between neighbouring keys,
and a 60 Hz grid. That common timeline prevents a fast arc from being missed
and keeps deterministic envelopes independent of camera angle, projection
factor, model-sprite resolution, and renderer backend.

`Baking.PreciseModelBounds` selects the geometry measurement at each sample:

- `true` uses `ModelBoundsMeasurement::PerVertex` and transforms every skinned
  vertex. `PublicGame` enables this exact mode for shipped resources;
- `false` (the default) uses `PerBoneEnvelope` and transforms one prepared
  envelope box per bone slot. Because blended vertices are convex combinations
  of their transformed bone positions, the union can over-size an envelope but
  cannot clip the exact geometry. This is the conservative fast path for local
  working bakes.

`ModelBoundsSampler` prepares a model hierarchy, mesh selection, and per-bone
envelopes once, then answers every clip from that immutable plan. Attachment
bounds reuse one sampled bone track per clip and bone instead of re-walking the
parent hierarchy for every attachment. Model-description sections are produced
independently and concatenated in sorted source order.

Each binary description link also writes an explicit geometry discriminator:
non-particle child links carry a required aggregate root-space AABB followed by
the `(state, action, AABB)` bounds of every mapped parent clip; the default link
and particle links carry no geometry payload. Multiple state/action pairs that
reuse one sampled clip all reference that clip's box. Invalid flags, missing
child bounds, unknown animation pairs, and degenerate AABBs are rejected.
Missing or invalid aggregate or animation bounds are baking errors in the
version 2 contract. In
`FO_ENABLE_3D` builds, the common `EngineMetadata` loader reads the companion
once at startup and strictly
validates its version, required bounds, and every parallel duration/bounds
array before publishing the parsed model records. Duration and animation-bounds
groups are optional and validated independently: durations use the alias-expanded
animation key domain, while bounds use the raw animation key domain, so either
group can legitimately appear without the other. A static section can carry
neither group; a present companion with no model sections is malformed.
Enabled animation bounds size
the logical scratch frame, the dedicated view bound seeds the stable body/name
rectangle, and aggregate bounds seed the horizontal-lighting reference. Runtime
layer/child-model bounds extend both contracts. For a direct child, the client
selects link boxes matching the active clips of the parent rig and uses the
aggregate link envelope when no matching clip is active. Nested links retain
their own aggregate envelope because their clip indexes belong to another rig.
The client projects those corners instead of walking or skinning combined-mesh
vertices; live particle bounds can still expand and rerender the scratch frame.

`Source/Common/ModelBounds.h/.cpp`, guarded by `FO_ENABLE_3D`, owns the shared
root-space AABB contract used by the baker and client: finite/ordered validation, non-point extent checks,
point and bounds accumulation, eight-corner transformed accumulation, and the
common `max(0.01, maxAbs * 0.001)` guard. `ModelBoundsCalculator` is limited to
reading baked model data and sampling geometry; it does not maintain a parallel
bounds type or bounds-manipulation implementation. If the default link disables
every base mesh, the baker retries against the unfiltered source model as a
conservative layout envelope; genuinely empty or invalid geometry remains a
baking error.

`DrawSize` and `ViewSize` are no longer `.fo3d` grammar. `ModelInfoBaker`
rejects those removed tokens instead of serializing authored dimensions; frame
and view layout are runtime projections of the baked bounds. Because the
companion output is global, its incremental timestamp covers every input in the
pack, including animation FBX files referenced by `.fo3d` data. The `ModelInfo`
baking report records model sections, aggregate model bounds, duration entries,
animation bounds, view-bound idle/fallback selection, calculator/cache counts,
and a maximum-axis-extent histogram (`<1`, `1-2`, `2-3`, `3-5`, `5-10`, `10+`
model world units) for coverage and density analysis. Individual model
descriptions are validated and baked before the aggregate companion, so a
broken `.fo3d` is reported through the normal per-file diagnostic path and
cannot leave a newly written companion beside rejected model descriptions.

The companion also contains each model's effective `(state, action)` cycle
durations after authored `AnimSpeed` is applied. The duration arrays materialize
the same one-step `StateAnimEqual` / `ActionAnimEqual` resolution used by the
client model runtime, including alias priority over an exact entry with the
alias source key. Any pack can select `ModelInfo`; behavior never branches on
`PackName`. Put that pack on every runtime side that needs model metadata.
In `FO_ENABLE_3D` builds, `EngineMetadata` registers the complete parsed
model-animation records alongside prototypes at startup, including aggregate/view bounds, the alias-resolved
duration table, the raw-animation bounds table, and model names in hash storage.
The duration and bounds key sets intentionally remain separate because aliases
can produce duration-only keys while raw `.fo3d` entries can be bounds-only.
Client model code requests the parsed record instead of reopening the config;
common scripts query its duration table through
`Game.GetModelAnimDuration(modelName, stateAnim, actionAnim)`. The script method
returns a `timespan`, or zero when the resource, model, or resolved tuple is
absent. The config representation is an internal baker/runtime contract and
should not be parsed by embedding-project code.

## 3D model baking architecture

The model pipeline is split into source extraction, compatibility analysis,
conversion, native wire contracts, and the two final bakers. These are engine
responsibilities, not interchangeable animation-backend interfaces. The
animation-specific production code groups them into one same-named `.h`/`.cpp`
pair per owner: `ModelSourceLoader`, `ModelAnimationConverter`, and
`ModelAnimationData`.

| Module | Layer | Responsibility |
| --- | --- | --- |
| `ModelSourceLoader` | Tools | Backend-neutral source skeleton/clip/TRS data, `ufbx` import, complete source validation, and the per-bake single-flight `ModelSourceAssetCache`. |
| `ModelAnimationConverter` | Tools | Deterministic canonical hierarchy construction, compatibility diagnostics, contributed-joint/root-alias and parent analysis, and conversion into runtime rig artifacts using the pinned Ozz offline implementation internally. |
| `ModelAnimationData` | Common | Versioned little-endian LF animation envelopes and the native rig manifest: identity and signatures, canonical skeleton, base/clip remaps, clip payloads, presence/nearest data, and state/action bindings. |
| `ModelMeshData` | Common | Passive mesh-wire DTOs plus the versioned `LFMODMSH` reader, writer, and shared structural validation. It contains no runtime animation implementation. |
| `ModelMeshBaker` | Tools | Validates and writes mesh-only hierarchy, bind, vertex, index, influence, and drawable data. |
| `ModelInfoBaker` | Tools | Resolves `.fo3d` descriptions and dependencies, invokes source loading/compatibility/conversion, then writes `LFMODINF`, the required rig payload, and `ModelAnimationInfo.foinfo`. Compatibility failures remain bake errors; successful per-description compatibility reports are not emitted to the routine bake log. |

The main data flow is:

`FBX/.obj + .fo3d` -> `ModelSourceLoader` ->
`ModelAnimationConverter` -> `ModelAnimationData` -> `ModelInfoBaker` ->
`ModelInformation` / `ModelAnimation`.

Mesh data follows the parallel
`FBX/.obj` -> `ModelMeshBaker` -> `ModelMeshData` -> `ModelManager` /
`ModelHierarchy` path. The two streams meet in `ModelInformation`; clips and
mutable poses are never serialized into the shared mesh hierarchy.

The model-specific bounds and duration contract is described immediately above; the Ozz conversion changes its source representation, not the common `AnimationInfo` query surface.

For `ProtoBaker` section resolution, identity, inheritance, side-specific property applicability, strict values, references, and migrations, use [Prototype Format](../../how-to/content/prototype-format.md) and the generated [prototype-format reference](../../reference/prototype-format/index.md). Concrete project extensions, entity metadata, IDs, and semantic field combinations remain project-owned.

For `.fomap` section order, placement IDs, ownership references, static/dynamic handling, mapper round-trip, and the coupled server/client payloads produced by `MapBaker`, use [Map Format](../../how-to/content/map-format.md) and the generated [map-format reference](../../reference/map-format/index.md). Project map catalogs, composition rules, quests, encounters, and gameplay validation remain project-owned.

`ModelMeshBaker` imports current `.fbx` / `.obj` inputs before `ModelInfoBaker` validates and emits concrete `.fo3d` descriptions. For lexical syntax, includes, layers, attachments, transforms, materials, cuts, runtime composition, and validation, use [Model Format](../../how-to/content/model-format.md) and its generated reference. For animation tuples, `AnimSpeed`, one-step `StateAnimEqual` / `ActionAnimEqual` semantics, `ModelAnimationInfo.foinfo`, runtime distribution, and missing-data behavior, use [Model Animation](../../how-to/content/model-animation.md). Baked mesh/description/config layouts are private baker/runtime contracts and must not be parsed by embedding-project scripts.

`TextBaker` parses `<TextPack>.<Language>.fotxt`, completes changed pack language sets, and normalizes them against the first `Baking.BakeLanguages` entry. `ProtoTextBaker` merges inherited `$Text` fields with the entries of every raw `<Pack>.<Language>.fotxt` file that the project's raw text binder (`TextBakingRules`) binds to prototypes and with the other entries of the packs `Baking.ProtoTextPacks` names, and emits those packs; when a resource pack requests both bakers, `TextBaker` leaves those raw packs and every bound entry to it. Both write through `BakingContext::WriteTextPack`, which runs the project's text filters. Use [Text and Localization](../../how-to/content/text-and-localization.md) and the generated [text-format reference](../../reference/text-format/index.md) for exact syntax, fallback, runtime lookup, color-tag, and project-formatting boundaries.

`ImageBaker` imports PNG/TGA and ten legacy/descriptor extensions, composes FOFRM sequences/directions/options, and writes the private RGBA sprite container consumed by the stock client. Use [Image And Sprite Formats](../../how-to/content/image-format.md) and its generated [image-format reference](../../reference/image-format/index.md) for exact source support, FOFRM grammar, legacy selectors, output naming, runtime factory coverage, atlas/cache behavior, and validation. Signed per-frame `Motion` then enters the narrower movement-driven presentation contract in [Sprite Root Motion](../../how-to/content/sprite-root-motion.md).

`ParticleBaker` owns both optional particle backends. It validates authored SPARK `.spark` XML and serializes deterministic `.spk` data; it compiles Effekseer `.efkproj` sources and dependencies into `.efk`. Both outputs include mandatory measured bounds, and authored `.spk`/`.efk` inputs are rejected. Use [Particle Format And Runtime](../../how-to/content/particle-format.md) and its generated [particle-format reference](../../reference/particle-format/index.md) for backend options, source/runtime formats, supported objects and render capabilities, incremental baking, runtime framing, integration routes, and the mandatory visible validation boundary.

TrueType faces also have no dedicated baker. `RawCopyBaker` copies `.ttf` files (the default `Baking.RawCopyFileExtensions` are `ttf ogv json ini`) and resolves no font-image dependency, because the client loads no bitmap-font descriptor; the engine default font lives in the Embedded pack. Bitmap fonts are authoring sources converted to faces by `BuildTools/bitmap_font_to_ttf.py` outside the bake. `FontManager` binds the faces at client startup or from a script. Use [Font Formats And Text Layout](../../how-to/content/font-format.md) and its generated [font-format reference](../../reference/font-format/index.md) for exact binding, resource relationships, layout/rendering semantics, diagnostics, and visible validation.

Audio has a dedicated baker. Authored PCM/IEEE-float `.wav` is normalized to
signed 16-bit PCM and encoded as Vorbis, while authored `.ogg` is verified and
passed through without changing its logical path. Runtime playback therefore
uses one Vorbis decoder and does not accept legacy ACM. Use
[Audio](../../how-to/content/audio.md) and the generated
[audio reference](../../reference/audio/index.md) for accepted profiles,
playback handles, spatial updates, mixing, diagnostics, and audible validation.

Video also has no dedicated baker or transcoder. Runtime `.ogv` bytes are copied
unchanged and loaded by exact client resource path into the experimental
Ogg/Theora decoder. Use [Video](../../how-to/content/video.md) and the generated
[video reference](../../reference/video/index.md) for whole-resource memory ownership,
fullscreen/embedded behavior, separate audio, diagnostics, and the mandatory
visible-client gate.

`EffectBaker` compiles each `.fofx` pass once with glslang (Vulkan 1.0 client, SPIR-V 1.0) and emits, per stage, the native `-spv` (consumed by `Rendering-Vulkan`, and cross-compiled by SPIRV-Cross to `-glsl` / `-glsl_es` and to intermediate HLSL that becomes `-dxbc`) plus, for the opt-in SDL_GPU backend, a `-spv_sdl` flavor and SDL-remapped `-msl_mac`/`-msl_ios`. The native SPIR-V follows the engine's 2-set descriptor convention (set 0 = uniform buffers, set 1 = combined image samplers, shared by both stages); `-spv_sdl` is that same SPIR-V with its descriptor decorations rewritten in place to SDL_GPU's per-stage convention (vertex samplers = set 0 / UBOs = set 1, fragment samplers = set 2 / UBOs = set 3, dense 0..N-1 slots). The per-pass `-info` artifact carries two sections: `[EffectInfo]` (program-wide bindings the GL/D3D/Vulkan backends consume, plus a `CHECK_BUF` size validation against the `RenderEffect` uniform structs) and `[EffectInfoSdl]` (per-stage SDL slot per resource plus the sampler/UBO counts `SDL_CreateGPUShader` needs). The baker hard-fails an effect that exceeds SDL_GPU per-stage limits (4 uniform buffers, 16 samplers), declares storage buffers/images, uses duplicate/missing explicit bindings, or declares a resource it never uses. Use [Effect Format](../../how-to/content/effect-format.md) and the generated [effect-format reference](../../reference/effect-format/index.md) for the owning authoring, resource, runtime-cache, script-value, and validation contract.

Direct3D consumes baked `-dxbc`, produced from SPIRV-Cross HLSL by vendored
vkd3d-shader, not runtime HLSL compilation. Optional
`Baking.Direct3DLevel9Shaders` invokes `Direct3DLevel9.cpp` to add an `Aon9`
level-9.3 chunk to non-model effects only. Unsupported 9.3 constructs fail
the bake. A 3D-enabled renderer cannot use a 9.3 device, and 9.1/9.2 are not
supported; see [Effect Format](../../how-to/content/effect-format.md#baking-outputs).

`ImageBaker` can also bake an indexed silhouette mesh for every unique RGBA
frame. The controls live in the dedicated `SpriteMesh.*` setting group inherited
by `BakingSettings`:

- `Enabled` opts the embedding project into mesh generation;
- `AlphaThreshold` defines the binary source mask (`alpha > threshold`);
- `MaxTriangles` is the search and retention budget for enclosing and detailed
  candidates;
- `AreaSavingsWeight` converts the fraction of original quad area removed into
  selection-score points; one point compensates one submitted triangle.

Declare all four values in an embedding project's `.fomain`, including when
`Enabled = False`. Image baking resolves and validates the complete group before
processing frames: `AlphaThreshold` must be in `0..254`, `MaxTriangles` must be
positive, and `AreaSavingsWeight` must be finite and non-negative. The canonical
minimal project records the Engine defaults explicitly so a standalone bake does
not depend on an embedding project's generated or inherited settings state.

The polygonization algorithm is isolated in `SpriteMeshing`. It accepts an
RGBA frame, its dimensions, and the resolved mesh settings, then owns mask
construction, component and contour analysis, candidate generation,
triangulation, validation, scoring, and the diagnostic result. `ImageBaker`
owns image-format decoding, frame sequences and shared frames, adaptive
per-frame padding and cropping, mesh serialization, and baking-report
integration. This
keeps polygonization independent of `ImageImport::FrameShot` and allows the
geometry builder to be exercised without an image-resource container.

Geometric safety is internal policy rather than project tuning. The baker uses
a one-pixel mask guard band and may probe up to 20 pixels of temporary padding
when a candidate needs room beyond the source bounds. After selecting a mesh,
it takes the exact bounds of the final vertices, crops the RGBA payload to those
bounds, and translates the vertices to the cropped frame origin. The serialized
per-frame offset is adjusted on both axes so the logical root remains at the
same screen position even when different animation frames have different
bounds. At runtime `AtlasSprite` reverses that storage adjustment for its public
logical size and offset, maps mesh positions through the stored source origin,
and keeps UVs local to the cropped atlas allocation. A quad or empty result is
not cropped or padded. Candidate profitability
is always compared against the original unpadded frame, so increasing the
search area cannot manufacture an artificial saving. Each unique frame is
searched on the maximum temporary canvas, then the retained mesh is translated
into its minimum required canvas without repeating candidate generation. A
maximum-canvas quad is re-evaluated on the unpadded frame, because the bounded
contour search can produce a useful border-sensitive candidate there.

Mesh generation builds enclosing candidates for every reachable triangle count
from one through `MaxTriangles`. It starts with exact convex-hull support lines.
A greedy removal path quickly reaches the configured range, then a deterministic
bounded beam explores alternate support-line removals and retains the smallest
area found for every triangle count. The exhaustive minimum-area triangle and
parallelogram candidates remain additional optimized cases. Candidates that do
not contain the complete hull are rejected before triangulation.

If the mask has multiple disconnected outer contours, the same candidate ladder
is built for every component. Nearby components are also merged into a
deterministic hierarchy. Every partition that can fit the triangle budget is
evaluated, so the search compares one global primitive, all-independent
primitives, and intermediate groupings such as two close door details plus a
separate leaf. A bounded dynamic program keeps several low-area alternatives per
triangle count while distributing the budget. The final validator rejects local
primitives that overlap each other or miss any guarded visible pixel. Selection
scores each valid candidate as
`savedFrameAreaRatio * AreaSavingsWeight - triangleCount` and compares it with
the ordinary quad score of `-2`. Equal scores prefer the smaller covered area.
This lets projects explicitly trade submission complexity for fill-rate savings:
for example, a weight of 64 makes each additional 1.5625% frame-area saving worth
one extra triangle. A closed double door can still use one common primitive,
while sufficiently separated leaves use independent primitives without covering
the gap.

The baker also traces exact pixel-cell boundaries, preserves disconnected opaque
islands and transparent holes, and automatically tries a deterministic ladder
of closed-contour simplification tolerances. Clipper2 normalizes touching paths,
offsets simplified geometry by the internal guard band, unions it with the exact
source polygon so no visible area can be clipped, and intersects it with the
exact raster-dilated region so simplification cannot bridge arbitrary
transparent pockets. A second constrained cleanup removes long pixel
staircases. Every simplified outer-ring edge is moved to the supporting line
that encloses its complete replaced source chain before adjacent lines are
intersected; hole rings retain ordinary inward simplification. This keeps the
cleanup from cutting across visible stair-step corners. Earcut only triangulates
the resulting outer rings and holes.

Every valid detailed result up to `MaxTriangles` competes directly with the
enclosing and per-component candidates under the same score. At every tolerance,
the constrained offset, guard-band simplified, and tolerance-expanded cover
families are generated independently; finding a merely valid candidate in one
family never suppresses another family. The tolerance ladder likewise runs to
its deterministic bound instead of stopping after several early valid results.

The simplified families use a bounded removal beam rather than probing only one
vertex. Each step tries replacing an exterior corner with a supporting chord
through that corner; adjacent edge intersections preserve coverage. The beam
keeps the lowest-area distinct states and records the best result for every
reachable triangle count. Tolerance-expanded covers convert the
Douglas-Peucker error bound into an enclosure instead of clipping thin visible
features. They still undergo exact pixel-cell coverage and topology validation,
but their transparent overdraw competes through `AreaSavingsWeight` rather than
a separate tolerance mask.

Generated triangles must cover the complete unit-square area of every original
visible pixel; the validator clips triangles against pixel cells and compares
their accumulated area instead of relying on a finite set of sample points.
For the constrained detailed-contour path, additional transparent coverage is
limited to the internal one-pixel guard band plus one pixel for final staircase
cleanup and integer vertex rounding. Expanded-cover and enclosing candidates are
not controlled by a separate overdraw gate: their actual covered area is
accounted for directly by the score.
Failure reasons remain distinct internally
(contour extraction/offset, vertex limit, triangulation, area, coverage, and
tolerance-mask failures), so retry policy does not conflate complexity with
geometric invalidity. An empty
mask is recorded explicitly as empty geometry; a fully opaque, unprofitable,
oversized, or otherwise unsafe result is recorded as the ordinary quad. The
optional Earcut Delaunay refinement pass is deliberately not used: it changes
neither triangle count nor covered area and does not promise bit-identical
output across compilers.

Baked sprite records store each direction's count/total and each logical frame's
duration, int32 placement and int16 movement. Shared records reference pixels and
geometry only; concrete records carry RGBA and mesh kind. `SpriteResource` owns this contract, mesh data
type, and strict whole-resource decoder used by the client, particle editor,
and project-side server image loader. Its public entry point accepts the exact
resource byte span and creates its own reader, so decoding is independent of
any caller-owned stream position while footer and trailing-data checks remain
scoped to that resource slice. The decoder returns animation timing,
directions, per-frame offsets, shared-frame references, RGBA pixels, and
optional mesh geometry. Mesh records use fixed-width cropped-frame coordinates
and indices plus the original logical source size and the cropped-frame origin
within that source. The origin may be negative when selected geometry uses the
internal safety border. The decoder requires mesh vertices to occupy the exact
serialized frame bounds. Shared animation frames continue to refer to the
original frame and do not duplicate its offset, pixels, or geometry. The
runtime rejects legacy or malformed blobs rather than guessing their layout.
Drawable atlas sprites retain the original logical size, anchor, scaling, and
hit-test coordinate space while using the cropped pixels and mesh for texture
storage and rendering. Thus transparent-canvas cropping is an internal storage
optimization rather than a change to the authored sprite contract.
Consumers that sample the image as a plain rectangular texture rather than a
sprite (`FontManager`, `ParticleEditor`, and project-side server image sampling)
restore the cropped payload into the original logical canvas so their size and
pixel-coordinate contracts do not change. In particular, font glyph positions
are authored against the original sheet dimensions; `ResourceManager::LoadSpriteAsQuad`
must be used for font sheets so mesh padding/cropping cannot shift glyph UVs.
After this format changes, or when `SpriteMesh.*` values change without a new
build hash, run `ForceBakeResources`; source-file timestamps alone cannot prove
that an existing image output was baked with the same mesh settings.

`MapBaker` writes separate server and client map blobs. The client blob serializes visible static items, and its hash dictionary holds only their client property strings. Hidden static items, critters, dynamic items and `Server` values stay in the server blob with their strings; a value that reaches a client in synced data brings its string along ([hashed string delivery](../authority-and-networking/index.md#hashed-string-delivery)).

`ProtoBaker` bakes each side from its own metadata: `fopro-bin-client` holds the strings of client-side property values only, and a stale client pack is rebaked without parsing the server side. The native `ClientPackLeavesOutStringsOfServerOnlyProperties` section and `MapBaker`'s `BakesCrittersAndStaticItems` checks bind these boundaries to real output tables. Regenerate affected prototype/map outputs after updating the baker; unchanged source timestamps do not establish that old outputs drop the server strings.

Both blobs start with `BAKED_MAP_FILE_MAGIC` and
`BAKED_MAP_FILE_VERSION` from `Source/Common/MapLoader.h`.
`MapLoader::ReadBakedFileHeader` validates this header before
`MapManager::LoadStaticMaps` or `MapView::StartStaticDataLoading` reads the payload.
The hash table uses the paired `data_writer::write_string` and
`data_reader::read_string` contract, and every remaining count or byte size is
preflighted with `data_reader::verify_payload_count` before it drives an
allocation or loop. Missing, stale, truncated, or damaged data therefore raises
`DataReadingException` instead of being interpreted as element counts. When
the layout changes, bump `BAKED_MAP_FILE_VERSION` and run
`ForceBakeResources` in the same change; source timestamps do not prove that
an existing output uses the current layout.

`ParticleBaker` exposes only the formats whose backend is enabled at build time.
`FO_SPARK_PARTICLES` enables text `.spark` input and generated `.spk` output;
`FO_EFFEKSEER_PARTICLES` enables text `.efkproj` input and generated `.efk`
output. Both options default to `OFF`, in which case the registered baker has no
particle formats to process.

For SPARK, `ParticleBaker` loads native `.spark` XML with the engine's registered
`SparkQuadRenderer` type and writes deterministic SPARK binary to `.spk` with
the same path stem. Renderer texture paths are resolved relative to the
`.spark` resource; absolute paths and paths which escape the resource source
are hard errors. Unknown object types, malformed XML, authored `.spk`, and
binary-save failures are also hard errors; publishing a graph after silently
omitting an object is forbidden.
The client and baker use the same `SparkExtension.cpp` implementation through
`ClientLib`; do not compile a layout-changing headless copy into `BakerLib`.
The binary loader enforces exact memory payload length, bounded object/attribute
counts, bounds-checked reads, descriptor signatures, and valid typed object
references, so changing a custom serialized descriptor requires rebaking its
resources.

For Effekseer, `.efkproj` must be an on-disk XML project normalized by Editor
1.80.5 with project version 3. `ParticleBaker` calls the native C++
`EffekseerCompiler` module directly. The fixed-profile exporter produces raw
`SKFE` bytes and a dependency list; the baker validates each result with the
pinned C++ Effekseer Core and publishes it under the same path stem with the
`.efk` extension. The compiler is part of `BakerLib` and is never linked into
production clients. Native Mapper's on-demand baker uses the same path when a
tracked source edit is detected. Web targets consume `.efk` resources baked
before packaging.

The compiler also exposes the referenced resource paths for each project.
`ParticleBaker` resolves them relative to that project, rejects paths which
escape the project's physical directory resource source, and stores a
per-output snapshot containing the project path, size, and write time plus each
dependency's path, size, and write time under
`<BakeOutput>/.baker-cache/Effekseer/<pack>/<output>.deps`. On the next
incremental check it stats those same physical files which the native compiler
reads. This remains correct when a resource pack has multiple overlaid input
directories: the snapshot follows the selected project's disk source rather
than a same-named virtual file from another source.
A changed, deleted, or renamed dependency dirties every effect that references
it, while an unrelated file does not trigger a corpus-wide recompile. A missing
or stale snapshot makes the compiler inspect the project's dependency list
before the normal single `BakeChecker` call. `ParticleBaker` then removes only
that effect's stale physical `.efk` output, so the ordinary missing-output path
schedules the compile without a special timestamp or a callback in the common
baker infrastructure.

An `.efkmodel` is not an effect container: it is a binary runtime
dependency requested by Model nodes and remains subject to the embedding
project's ordinary resource-pack/raw-copy policy.

Authored `.efk` files are hard errors rather than copy-through inputs. Project
resource sources retain reproducible `.efkproj` XML, while runtime code accepts
only the generated `.efk`. Baking proves the compiler/Core parser boundary
only: it does not load FOnline atlas textures or enforce the capability policy
of the client/Mapper CPU renderers for Sprite, Ring, Ribbon, Track and Model nodes. A compiler implementation change
requires a forced bake so all generated `.efk` files are refreshed.
`ModelMeshBaker` builds the passive `ModelMeshData` tree and its common codec
writes a versioned mesh-only payload. Every baked model mesh
starts with `LFMODMSH`, schema `1`, and flags `0` or `1`, followed by the recursive
bone, bind, and drawable-mesh data. With flag `1`, two counted arrays of reduced
indices per drawable follow the root bone in preorder, and an empty array falls
back to the next finer level. The writer does not serialize clips or a TRS
tail. `ModelInfoBaker` traverses the decoded DTO for metadata, while the client
adapts it into hashed runtime hierarchy and render types; neither owns a second
byte parser. Both require this header, consume the mesh payload exactly, and
reject old headerless files, unknown schemas or flags,
truncation, and trailing data. There is no legacy mesh-format fallback.
Runtime readers preflight every serialized length/count against the unread byte
span before allocation. Mesh vertices are limited by `vindex_t`
addressability, each index must address a serialized vertex, skin palettes may
not exceed `MODEL_MAX_BONES`, and offset counts must match. Every serialized
blend weight/index must be finite, weights stay in `[0, 1]`, indices are integral
and address that palette, and each vertex's weights sum to one. The hierarchy
has at most 1024 joints and at most 128 nodes on one parent chain; the mesh
baker, `ModelInfoBaker`, source loader, and client all enforce the applicable
limits. Malformed resources therefore fail with contextual
`DataReadingException` instead of allocation, out-of-bounds palette access, or
recursive-stack failure.

`ModelMeshBaker` rejects a mesh node whose `geometry_to_world` determinant is
negative. Such a node was exported with a negative scale: the reflection flips
surface orientation, leaving normals and triangle winding inconsistent with
lighting and back-face culling. The baker does not hide the source defect by
flipping normals and winding; freeze the mirrored object back to a positive
scale in the authoring tool.

`ModelInfoBaker` also checks model scale against
`Baking.ModelAttachmentMinExtent` .. `Baking.ModelAttachmentMaxExtent`. A
direct `Attach` link to a bare `.fbx` is checked from its static maximum-axis
extent. Each `.fo3d` section is checked from its aggregate `ModelBounds`: the
union of animation envelopes, or static geometry when the model has no
mappings. A full bake checks the envelope while writing
`ModelAnimationInfo.foinfo`; a targeted `.fo3d` bake runs the same check before
writing the description. A `.fo3d` `Scale` token does not change the baked
envelope, so a centimetre-space root model is not exempt. Failures name the
file, measured extent, and limit.

Baker code does not use the build host's `AppRender::MAX_ATLAS_WIDTH` /
`HEIGHT` as a device contract. Portable layout math uses
`AppRender::MIN_ATLAS_SIZE / FRAME_SCALE`. Runtime preview zoom can still push
a valid envelope beyond `Render.ModelSpriteMaxTextureWidth` / `Height`;
`RefreshFrameLayout` clamps that scratch texture and draws cropped instead of
terminating.

Schema 1 keeps the existing `data_writer` native-endian mesh payload; all current
engine targets are little-endian. Unlike the explicitly little-endian Ozz
envelopes below, a future big-endian mesh consumer requires a converted wire
format and a new schema rather than interpreting schema 1 in place.

Before writing the mesh payload, `ModelMeshBaker` validates node matrices,
vertex attributes, normalized colors, skin weights, skin offsets, the 1024-node
total limit, and the same 128-node safe hierarchy-depth limit. Values must be
finite and representable as `float32`. Every skinned vertex must retain at least
one positive influence; cluster indices must resolve, weights must be
non-negative, and the retained top four are normalized and rechecked to sum to
one. The final serialized vertex is checked again after UV flipping and
skin-weight normalization.
Diagnostics name the source asset, node, field, element, and component. Invalid
values are never clamped or replaced with identity.

After `ufbx_generate_indices` has removed byte-identical duplicate vertices,
the baker runs the pinned `meshoptimizer` v1.3 release (tag commit
`9e1f07b159d3cb777f1c67ed31fc11fd117986f4`) on each drawable mesh. Vertex-cache
optimization first reorders whole triangles to improve transformed-vertex
reuse; vertex-fetch optimization then reorders the interleaved `Vertex3D`
buffer to first-use order and rewrites its 32-bit working indices. Both passes
write temporary buffers. The baker verifies triangle-list shape and index ranges
before the library call, requires fetch optimization to retain every vertex
produced by `ufbx`, validates the resulting indices again, and only then commits
the buffers and narrows indices to `vindex_t`. The library's temporary allocator
is installed once before parallel mesh jobs and uses `SafeAllocator`, preserving
the engine rpmalloc, backup-pool retry, and fail-fast OOM policy.

These two passes reorder the base stream without loss. For a drawable of at least
64 triangles the baker then simplifies the same indices into two extra streams.
They aim at 55% and 25% of the triangles with error limits of `0.015` and `0.035`,
keep open borders locked and address the unchanged vertex buffer. A stream that
does not get smaller than the previous one stays empty. The streams are stored in
schema `1` under flag `1`, and [map character quality](../../how-to/content/model-format.md#map-character-quality)
describes when the client draws them.

Runtime readers need no meshoptimizer dependency. Overdraw reordering is not
enabled because the same assets target desktop and tiled mobile GPUs, where its
benefit is workload-dependent. Quantization, mesh codecs, meshlets, and a
packed vertex layout remain a separate measured schema-2 design rather than an
implicit extension of this wire format.

Animation extraction is owned by `ModelSourceLoader`, not by the baked mesh
format. For each source FBX selected through a resolved `.fo3d`, the loader uses
`ufbx` to extract the source skeleton and every clip, validates the complete
source asset, and returns immutable source data to `ModelInfoBaker`. Clip names
must be unique case-insensitively. Source/clip identity, positive finite
duration, hierarchy/output pairing, every S/R/T time and value, joint/clip/key
limits, the shared 128-node source-hierarchy depth, and quaternion normalization
are validated before Ozz conversion.
Individual S/R/T channels must be non-empty and key times must be finite,
strictly ascending, and have finite intervals. The `ModelSourceAssetCache` is
created once per `ModelInfoBaker::BakeFiles()` call and implements single-flight
loading with one shared future per source path: parallel descriptions share one
successful parse or the same exception, while FBX parsing occurs outside the
cache mutex.

`ModelInfoBaker` audits the base skeleton and every selected external animation
clip before writing a `.fo3d` description. `ModelAnimationConverter` builds a
deterministic, parent-first canonical joint map as part of its compatibility
analysis, and the baker emits
per-description reports in path order. Animation-only joints are permitted and
reported as contributions. An FBX's unique technical scene root may have an
empty name; empty non-root joint names remain invalid. Duplicate joint names or
full hierarchies and incompatible parents fail baking because they cannot be
remapped to an index-based runtime skeleton without ambiguity. Different
source-root names are normalized to the base root and reported explicitly.

Rest-pose divergence between the base model and external clip FBXs is
report-only: selected clip outputs are authored absolute local TRS, so existing
assets do not require one shared rest pose. Reports retain every divergent
clip/joint mapping and log deterministic counts, the maximum matrix-component
delta, and its source. The canonical converter keeps base-model local rest
transforms and gives animation-only hierarchy nodes identity rest; a clip's
different rest pose does not replace either fallback.

Source key times are deliberately not constrained to `[0, duration]`: ufbx
playback ranges and key ranges are independent, and `trim_start_time` shifts
shared curves without cropping them. `ModelAnimationConverter` evaluates the source
curve at `0` and `duration`, keeps only keys strictly inside that playback
window, and preserves the original duration. It never stretches the take,
rescales all key times, or clamps each out-of-window key. Smooth quaternion
segments are adaptively subdivided at SLERP values with a `0.05`-degree
conversion budget, leaving room for Ozz runtime quantization under the tested
`0.1`-degree parity limit. Descriptions with disabled interpolation must use one
shared cropped S/R/T timeline per clip and contain exact keys at playback times
`0` and `duration` in every authored track. This preserves nearest-key midpoint
thresholds when source tracks also contain keys outside the playback window.
The converter serializes the shared timeline so the runtime sampler can select
the exact nearest key before sampling. Smooth multi-key tracks may start at or
before time `0`, or wholly after the playback window; a first key inside
`(0, duration]` is rejected because the required discontinuity cannot be
represented by continuous Ozz interpolation.

Direct FBX attachments are validated as rest-only resources. If an
`Attach ...fbx` target contains embedded animation clips, baking fails and
requires an `Attach ...fo3d` description with explicit animation mappings; the
direct runtime path has neither a controller nor a clip-binding table. This
check reads the attachment's validated source asset through the same per-call
single-flight loader.

External animation FBXs should contain transform hierarchy and animation only.
Baking rejects drawable geometry in an external `Anim` source unless the
resolved model description names that exact selected file with one
validation-only `AllowAnimationGeometry <file>` token. Duplicate resolved
exceptions, exceptions for non-selected sources, and exceptions whose target no
longer contains geometry are hard errors, preventing broad or stale allowlists.
When duplicate drawable geometry shares transforms with linked child models,
source repair must preserve the helper names, parents, and tracks as
geometry-free helper/bone nodes; it must not prune the complete branches.
Remove each exception with its repaired export. The embedding project's content
workflow owns the exact temporary allowlist and source-repair inventory;
reusable engine documentation deliberately does not enumerate project assets.

Incremental `.fo3d` invalidation includes the maximum write time of the resolved
description/include graph and every replacement-expanded `Model`, external
`Anim`, `Attach`, and `CutVolume` source dependency. A missing `Model`, external
`Anim`, or directly attached mesh source is a hard error at this stage; a child
`.fo3d` and a cut-volume file are validated when the description is baked. The
timestamps are required because an animation-only FBX change does not
change the mesh-only `LFMODMSH` output by itself but must still rebuild the
canonical Ozz rig and `ModelAnimationInfo` data.

The native model-animation format is implemented with the `ozz-animation`
0.16.0 release tag, whose exact tagged commit is
`6cbdc790123aa4731d82e255df187b3a8a808256`.
`ModelAnimationData` defines the versioned LF envelope for generated skeleton,
animation, and joint-remap payloads together with the containing rig manifest.
The envelope writes its magic,
schema, payload kind/flags, rig/source/cache signatures, exact pinned ozz
revision, source/object identity, payload length, and FNV-1a payload hash
field-by-field in little-endian order. Schema 1 reserves all flag bits and
requires zero. Source and object identities are non-empty valid UTF-8. The
envelope stores, but does not derive, three caller-owned deterministic content
signatures: canonical rig data, the exact cropped payload source, and converter
policy/settings. `ModelAnimationConverter` hashes fields in explicit little-endian
order and includes retained hierarchy/rest/fallback data, cropped TRS plus
presence/remap data, the interpolation policy/error threshold, optimizer state,
and pinned ozz revision. These signatures are deterministic invalidation inputs,
not security identities. The production payload stores them, but a persisted or
shared conversion cache additionally requires canonical signed-zero/quaternion
handling (or source-bit signatures) and Windows/Linux golden-signature tests
before these derived floating-point hashes can be treated as cross-platform
cache keys.

Before any runtime or offline codec object is constructed,
`InitializeModelAnimationMemory()` installs a private engine allocator for the
statically linked Ozz state in that module. It provides arbitrary power-of-two
alignment over `SafeAllocator<uint8_t>`, so codec allocations use the same
rpmalloc backend, backup-memory retry, OOM diagnostics, and fail-fast policy as
engine containers. No Ozz allocator type is exposed through a public model API,
and the vendored allocator source remains byte-identical to upstream 0.16.0.

The reader requires the caller's expected identity and rejects mismatches,
unknown kinds, reserved flags, truncation, trailing bytes, and payload hash
mismatches before the animation codec reads the opaque payload. FNV-1a detects
accidental corruption only; it is non-cryptographic and does not authenticate
the archive. Ozz's binary deserializer is therefore used only after LF framing
validation and only for trusted baked resources. A deployment that accepts
attacker-rewritable resource packs must authenticate the pack before model
loading; recomputing the non-cryptographic LF hash is not a security boundary.

After resolving a `.fo3d`, `ModelInfoBaker` now builds the complete canonical
runtime skeleton, every unique selected runtime animation, the base/clip remaps,
canonical presence masks, and nearest timelines in memory. Runtime ozz objects
are serialized with explicit little-endian `OArchive`, wrapped in the LF
envelope, read back, and checked for exact type/tag/length plus canonical
name/parent/count/rest/identity invariants. Signed TRS decomposition supports
mirrored rest matrices by placing reflection in X scale and requires `T*R*S` matrix
round-trip within a relative `1e-4` tolerance; shear, non-affine/zero-scale
transforms, non-unit quaternions, animation translation/scale outside ozz FP16
range, non-positive durations or durations whose reciprocal is not finite,
effective `(state, action)` cycle durations that round below one millisecond,
collapsed or non-finite normalized runtime timepoints, more than 1024 joints,
more than 65535
time points, and animated aliased roots fail baking.
Absent base tracks are explicitly filled from canonical rest; absent
animation-only tracks are identity, while a separate presence byte remains
zero.

The baked `.fo3d` contract is explicitly versioned. Every description starts
with `LFMODINF`, schema `6`, and zero flags, followed by the positional
description and one required length-prefixed `LFOZZRIG` schema-2 payload. Every
geometry link carries the union AABB and the counted,
`(StateAnim, ActionAnim)`-keyed per-animation boxes described above, so the client
uses the active clip's envelope instead of the union for every pose. The
description also stores IK chains, seats and their IK targets, steer bones, cut
primitives, and sever bones. Any change of the `LFMODINF` layout is incompatible: it
bumps `MODEL_DESCRIPTION_SCHEMA_VERSION` in the same change, and a new runtime and
a full resource bake travel together. The rig
payload stores the canonical rig/cache signatures, canonical skeleton, base
remap, each unique resolved animation/remap pair with its authored clip events, and a sorted
`(StateAnim, ActionAnim) -> (clip index, reversed)` table. Clip identities are
the actual baker-resolved source/name, so `Base`, case-insensitive authored
names, relative paths, and multiple animation pairs sharing one clip do not need
to be resolved again by the client.

Each rig archive manifest repeats the caller-owned source signature and
source/object identity before its nested `LFOZZARC`. The reader constructs its
expected metadata from that outer manifest and strictly compares the inner
archive instead of trusting metadata read from the same envelope. Counts,
lengths, ordering, duplicates, binding references, remap semantics, exact
consumption, type tags, skeleton topology/rest transforms, track counts, and
durations are validated before the immutable rig is published to
`ModelInformation`. Old unversioned descriptions are rejected; there is no
runtime fallback.

The generated Ozz rig is the only production clip/pose payload. The client does
not load a parallel TRS representation, and `ModelAnimationController` stores
only LF timeline/event state plus direct Ozz clip index, duration, reverse, and
bound-joint metadata. Sampling, per-joint body blending, movement replacement,
procedural pre-rotations, and local-to-model evaluation are per-instance Ozz
runtime work. Cross-model clip sharing or a persisted conversion cache remains
an optional optimization that must be justified by measured pack and runtime
memory results.

## Script compilation relationship

`ScriptsAndBaking.cmake` also creates script compilation commands:

- `CompileAngelScript` runs the project AS compiler target when `FO_ANGELSCRIPT_SCRIPTING` is enabled.
- `CompileManagedScripts` runs the standalone project `ManagedScriptBaker` after `CodeGeneration` when `FO_MANAGED_SCRIPTING` is enabled. It compiles configured `.cs` inputs into resource-pack/target assemblies and generates the `.gen.cs` surface (including the target `*Abi.gen.cs` binding manifest), `.gen.csproj`, and `.gen.sln`. The generated API files are included in the assembly freshness stamp after generation, so generator-only changes cannot leave a previously compiled DLL current; runtime payload preparation remains a separate packaging stage.

Every packed managed assembly, including copied package/project-reference DLLs, is claimed as an output of the bake. An up-to-date target reclaims the assemblies it previously shipped from the pack output; the temporary MSBuild output directory inside that pack may be removed by the outdated sweep and is not a freshness source. Dependency closure reads assembly identity and references through `Source/Scripting/Managed/ManagedAssemblyReferences.*`.

These are separate command targets from resource baking, but they share the same stage because generated/baked runtime inputs are part of the same build preparation workflow.

Native C++ scripts have no such target. With `FO_NATIVE_SCRIPTING` enabled, `NativeScriptBaker` builds them inside the bake:

1. It collects the `.cppm` and `.ixx` modules of its pack and sorts them by role. A pack without modules writes nothing.
2. It generates the `NativeApi` module, an entry unit and the inputs key of every role, together with one CMake project, in `NativeScript.GeneratedDir`.
3. It builds the libraries of the stale roles only. A role takes the library from `NativeScript.PrebuiltDir` instead when that library has the same inputs key.
4. It writes each library under `NativeScripts/` in the bake output.

The libraries are built only on Windows, Linux and macOS hosts. See [Native C++ Scripting](../../how-to/scripting/native-cpp.md) for modules, settings, toolchains and packaging.

## Tests to inspect

Baker behavior is covered by focused tests in `Source/Tests/`:

- `Test_BakerSetup.cpp`
- `Test_ConfigBaker.cpp`
- `Test_MetadataBaker.cpp`
- `Test_RawCopyBaker.cpp`
- `Test_AudioBaker.cpp`
- `Test_ImageBaker.cpp`
- `Test_EffectBaker.cpp`
- `Test_ProtoBaker.cpp`
- `Test_ProtoTextBaker.cpp`
- `Test_MapBaker.cpp`
- `Test_TextBaker.cpp`
- `Test_ModelBaker.cpp`
- `Test_ParticleBaker.cpp`
- `Test_ModelMeshData.cpp`
- `Test_ModelAnimationData.cpp`
- `Test_ModelAnimationConverter.cpp`
- `Test_ModelSkeletonCompatibility.cpp`
- `Test_ModelSourceLoader.cpp`
- `Test_OzzAnimation.cpp`
- `Test_AngelScriptBaker.cpp`
- `Test_ManagedScriptBaker.cpp`
- `Test_NativeScripting.cpp`

Use the smallest test that matches the baker you changed. If CMake target names are generated by the embedding project, discover them from that project's presets/build files instead of hard-coding them here.

## Change routing

- New baker type: add/modify `Source/Tools/*Baker.*`, register it in `BaseBaker::SetupBakers()` or through `SetupBakersHook()`, and add focused tests.
- Baking command arguments: update `BuildTools/cmake/stages/ScriptsAndBaking.cmake`.
- Resource build hash behavior: update `MasterBaker::BakeAllInternal` in `Source/Tools/Baker.cpp` and related tests/build validation; the marker must remain inside the output lock.
- Metadata baking: update `Source/Tools/MetadataBaker.*` and [Generated API and Metadata](../../reference/metadata/index.md).
- Prototype format/property loading: update `BuildTools/PrototypeFormatInterface.json`, [Prototype Format](../../how-to/content/prototype-format.md), regenerate its model/reference, run `test_docs_prototype_format.py`, and include it in the aggregate contract diff.
- Map parsing/baking/materialization: update `BuildTools/MapFormatInterface.json`, [Map Format](../../how-to/content/map-format.md), regenerate its model/reference, run `test_docs_map_format.py`, include it in the aggregate contract diff, run the affected map unit tests, and rebake an embedding project.
- Image import, FOFRM composition, baked sprite records, or stock client loading/atlas/cache behavior: update `BuildTools/ImageFormatInterface.json`, [Image And Sprite Formats](../../how-to/content/image-format.md), regenerate its model/reference, run `test_docs_image_format.py`, include it in the aggregate contract diff, run focused image/atlas tests, and rebake plus visibly inspect an affected embedding project.
- Font face delivery, `Baking.RawCopyFileExtensions`, the default font, the bitmap-font converter, binding, layout, or rendering: update `BuildTools/FontFormatInterface.json`, [Font Formats And Text Layout](../../how-to/content/font-format.md), regenerate its model/reference, run `test_docs_font_format.py`, include it in the aggregate contract diff, run native tests, and rebake plus visibly inspect an affected embedding project.
- Audio baking, WAV/Ogg validation and conversion, `AudioManager`, sound-name indexing, playback handles, spatial updates, settings, or frontend mixing: update `BuildTools/AudioInterface.json`, [Audio](../../how-to/content/audio.md), regenerate its model/reference, run `test_docs_audio.py`, include it in the aggregate contract diff, run native tests, and rebake plus audibly inspect an affected embedding project on every claimed platform.
- Video raw-copy delivery, Ogg/Theora decoding, `VideoClip`, fullscreen queue/input/music/drawing, or script-owned playback: update `BuildTools/VideoInterface.json`, [Video](../../how-to/content/video.md), regenerate its model/reference, run `test_docs_video.py`, include it in the aggregate contract diff, run native tests, and rebake plus visibly inspect an affected embedding project on every claimed platform.
- Effect parsing/baking/resources/runtime selection: update `BuildTools/EffectFormatInterface.json`, [Effect Format](../../how-to/content/effect-format.md), regenerate its model/reference, run `test_docs_effect_format.py`, include it in the aggregate contract diff, run focused effect-baker tests, and validate affected backends in a visible embedding-project scene.
- AngelScript bake behavior: update `Source/Tools/AngelScriptBaker.*`, the AngelScript tests, and [Scripting](../scripting-runtime/).
- Managed C# bake, generated-project, assembly, or runtime-payload behavior: update `Source/Tools/ManagedScriptBaker.*`, [Managed C# Scripting](../../how-to/scripting/managed-csharp.md), the native/Python managed tests, and the affected package/platform route.
- Native C++ module collection, generated API or project, library build, or library resources: update `Source/Tools/NativeScriptBaker.*`, [Native C++ Scripting](../../how-to/scripting/native-cpp.md), `Test_NativeScripting.cpp`, and the affected package/platform route.

## Validation checklist

1. Configure from an embedding project root.
2. Build the project baker application/library target if the changed path affects app/library code.
3. Run the relevant baker test(s) under `Source/Tests/`.
4. Run `BakeResources` for incremental behavior when cache/build-hash logic matters.
5. Run `ForceBakeResources` after model-source or Ozz conversion changes. This
   is the positive integration gate that parses and extracts animations from the
   project's real FBX files instead of only synthetic unit-test assets.
6. Inspect generated output only as output, not as hand-authored source.
7. Update this document and [BuildTools Pipeline](../../reference/cmake-and-buildtools/pipeline.md) if stage responsibilities change.

## Configuration profiles

`Common.ResourcesPath` owns application placement (default `Resources`). A Server
package separates its own packs at this root from client distribution in `Client`.
The config bakers omit typed zeros after author completeness checks. Metadata
Setting stores name/type only. Rebuild the native roles and rebake once with the
matching baker before distributing these profiles.

The Config baker writes two profiles per role and sub-config: `.fomain-server/client` contains the full resource configuration; `.fomain-embedded-server/client` contains only Engine settings and the explicitly listed `Baking.BootstrapGameSettings`. Both carry resource-pack declarations and omit typed zeros. The packager embeds the smaller profile into executables and runtime libraries, while keeping the full selected profile in Metadata. Package-time settings are resolved from the full profile. Missing embedded profiles fail packaging; they do not fall back to embedding gameplay settings. Startup still applies exactly one selected main profile.
