---
layout: default
title: Prototype Format
document_id: prototype-format-guide
locale: en
permalink: /Docs/en/how-to/content/prototype-format.html
---

# Prototype Format

FOnline prototypes are metadata-backed, named property sets baked separately for the server, client, and mapper. They define reusable entity defaults and project fixed definitions; they are not runtime save records, map placement records, or a game-specific content taxonomy.

Use this guide for the authoring model, inheritance, references, migrations, and validation workflow. Use the generated [syntax reference](../../reference/prototype-format/syntax.md), [built-in property catalog](../../reference/prototype-format/properties.md), [validation rules](../../reference/prototype-format/validation.md), and [canonical JSON model](../../../generated/prototype-format.json) for exact declarations at the current engine revision.

**Choose where the change belongs.** To rename an object for players, change its [text](text-and-localization.md) and keep `$Name` stable. To change one object on a [map](map-format.md), check which properties a placement may override. For an optional ability with instance state, follow [the data-driven item recipe](../mechanics/data-driven-item.md) from component declaration to restart.

## Contract status

The prototype-format surface is `experimental` and revision-pinned. The engine owns:

- file selection through `Baking.ProtoFileExtensions`;
- section resolution, identity, inheritance, and side-specific binary output;
- metadata property lookup and strict text-value conversion;
- built-in `HasProtos` entity declarations and properties;
- engine migration lookup and prototype-reference validation.

An embedding project owns:

- additional prototype extensions and content directory layout;
- project entity declarations, `FixedType` declarations, properties, enums, and script callbacks;
- concrete IDs, field combinations, gameplay semantics, balance, and localization;
- migrations for project content and persisted project data;
- semantic validators, tests, release policy, and public examples.

The generated property catalog says whether the engine parser can load a key. It does not say that assigning the key in a prototype is meaningful or safe for a particular game system. Project documentation and tests must define those semantic constraints.

## Source paths inspected

- `BuildTools/PrototypeFormatInterface.json`
- `Source/Common/Settings.inc`
- `Source/Common/ConfigFile.cpp`
- `Source/Common/Properties.h`
- `Source/Common/Properties.cpp`
- `Source/Common/PropertiesSerializer.cpp`
- `Source/Common/EntityProperties.h`
- `Source/Common/ItemFootprint.cpp`
- `Source/Common/Geometry.cpp`
- `Source/Common/EntityProtos.cpp`
- `Source/Client/MapSprite.cpp`
- `Source/Common/ProtoManager.cpp`
- `Source/Common/ScriptSystem.h`
- `Source/Server/EntityManager.cpp`
- `Source/Tools/Baker.cpp`
- `Source/Tools/ProtoBaker.cpp`
- `Source/Tools/ProtoTextBaker.cpp`
- `Source/Scripting/ServerCritterScriptMethods.cpp`
- `Source/Scripting/ServerItemScriptMethods.cpp`
- `Source/Scripting/ServerLocationScriptMethods.cpp`
- `Source/Scripting/ServerMapScriptMethods.cpp`
- `Source/Tests/Test_ConfigFile.cpp`
- `Source/Tests/Test_Properties.cpp`
- `Source/Tests/Test_EntityProtos.cpp`
- `Source/Tests/Test_ProtoManager.cpp`
- `Source/Scripting/Managed/CoreScripts/ScriptFuncRegistration.cs`
- `Source/Tests/Test_ProtoBaker.cpp`
- `Source/Tests/Test_ProtoTextBaker.cpp`
- `Source/Tests/Test_ServerMapOperations.cpp`
- `Source/Tests/Test_AngelScriptServerMapOperations.cpp`

## From source file to baked prototype

`ProtoBaker` receives the complete resource-pack file list and keeps files whose extension occurs in `Baking.ProtoFileExtensions`. The engine default is `fopro`; a project may add `fomap` for top-level map prototypes and other type-oriented authoring suffixes.

The extension does not choose the prototype type. Each section does:

- `[Proto<Type>]` resolves to entity metadata named `<Type>` and requires `HasProtos`;
- `[<FixedType>]` resolves to metadata declared with `///@ FixedType`;
- every top-level `[ProtoMap]` anchor in a map container resolves to `Map`.

Nested `[$Name/Critter]` / `[$Name/Item]` sections do not enter this stage. They belong to the map baker and the separate map-format contract. The legacy `[Header]` / `[Tiles]` / `[Objects]` layout is not an accepted authoring format.

The baker first collects every declaration and registers an empty prototype for every resolved type/ID. It finalizes registration before applying property text, so a property may refer to a prototype declared later or in another file of the same pack input. Source order is not a dependency mechanism.

Finally, the same source set is applied to server, client, and mapper metadata and emitted as `<pack>.fopro-bin-<side>`.

## Configuration syntax

Prototype text uses the shared configuration parser:

```ini
# A configuration comment
[ProtoItem]
$Name = BaseContainer
NoBlock = true

[ProtoItem]
$Name = SecureContainer
$Parent = BaseContainer
NoBlock = false
```

This example demonstrates replacement. To make an item passable, set **both** `NoBlock` and `ShootThru` to `True`. See the [blocking model](../../explanation/maps-and-movement.md#blocking-model).

Use `key = value` for replacement and `key += value` only where appending text is part of the property's documented representation. A final backslash continues a logical line only when the character before it is a space or tab; the parser trims both physical lines and joins them with one space. `#` starts a comment outside quoted/escaped content.

The reusable Engine no longer defines `Item.Count`, `Item.Stackable`, partial-count move/add/destroy overloads, or a built-in stack-change event. A game that needs fungible item stacks must declare its own count/stackability properties and own merge, split, transfer, destruction, synchronization, and notification rules in project scripts. Do not put the retired fields back into `.fopro` as custom-looking keys unless the project has explicitly declared matching metadata.

`ProtoBaker` interprets `$Name` and `$Parent`, and property application skips every `$`-prefixed key. `$Text ...` belongs to the separate `ProtoTextBaker` contract; do not assume that an arbitrary `$` key has meaning merely because property loading ignores it. Keys beginning with `_` are also ignored by property application and should be reserved for project tooling with an explicit project contract. Every other key must resolve to metadata.

## Identity

`$Name = <PrototypeId>` sets the ID. Without it, the source file name without its extension is used.

An ID must not contain `/`, `$`, or whitespace. Slash and dollar are reserved for nested-section addressing; whitespace is forbidden so current identifiers remain single tokens. The baker applies the file-basename fallback, then rejects these characters before migration resolution, hashing, or duplicate detection.

Identity is scoped by resolved type. `Item/Foo` and `Critter/Foo` can coexist, but two `Item/Foo` declarations anywhere in the same pack input fail. IDs are hashed and passed through `Proto` migration rules before duplicate detection.

Prefer one primary prototype per file and keep the file name equal to the ID. This preserves the useful default and makes source search, review, migration diffs, and generated examples predictable. Use explicit `$Name` whenever a file contains multiple sections or the file name is not the intended ID.

Directories and extensions are organization and discovery choices only. Never infer type or gameplay behavior from either one.

## Inheritance

`$Parent = ParentA ParentB` lists space-separated parents of the same resolved type. Parents may live in other files, but they must be present in the current pack input.

Read the parent list from left to right. At each parent, visit its ancestors first and then apply that parent's own fields. Finally apply the child's fields. Each assignment replaces the previous value for that key. When several direct parents explicitly set the same field and the child omits it, the rightmost parent wins. The property merge ignores keys beginning with `$`.

The same ancestor may occur on both branches. With `Baking.AllowRepeatedProtoParents = True` (the default), apply it only on the first visit. With `False`, reject the repeated ancestor.

| In `Source/Tests/Test_ProtoBaker.cpp` | Parents | Own `LightDistance` | Effective value |
| --- | --- | --- | --- |
| `DiamondBase` | None | 1 | 1 |
| `DiamondVariant` | `DiamondBase` | 2 | 2 |
| `DiamondOther` | `DiamondBase` | Unset | 1 |
| `DiamondChild` | `DiamondVariant DiamondOther` | Unset | **2** |

The test `AppliesRepeatedProtoParentOnce` shows why merging the parents' **effective** values would give the wrong answer. The second branch contributes no value of its own. If `DiamondOther` explicitly set `LightDistance = 1`, that assignment would win.

`ProtoTextBaker` visits parents in the same order, but merges [text keys with language fallback](text-and-localization.md#prototype-text-fields). If the two bakers belong to different resource packs, include the parent and child sources in both packs.

Keep inheritance shallow and capability-oriented. Prefer a small base that represents a stable authored concept over long visual or balance chains. Multiple inheritance is useful for orthogonal defaults, but overlapping parent fields make the result order-sensitive and should be made explicit in the child.

Parent graphs must be acyclic. Both prototype bakers track the active parent
path and reject self-cycles, two-node cycles, and longer cycles regardless of
the repeated-parent setting. Keep project-side structural validation for faster
author feedback, but baking is the authoritative rejection boundary.

## Property components

A property component groups one capability's fields on the existing owner. It is not
limited to Item: Critter, Location and other registered entity types use the same
per-type PropertyRegistrar mechanism. A component does not create an entity, holder,
independent identity or sparse storage; field ownership and lifetime remain unchanged.

Declare an unqualified scalar bool marker with Component, for example
`///@ Property Critter Common bool Bulletin Component`, then declare qualified fields
such as `///@ Property Critter Server hstring Bulletin.Region`. A Location declaration
with the same component name belongs to a different registrar. Mutability, persistence
and side/sync flags belong to each property separately; Component does not grant them.
For an authored capability, prefer an immutable marker. Use a standalone property for
an independent value; use a component when an optional role has a shared presence test
and related configuration or state.

Author `Bulletin = True` and `Bulletin.Region = North` on the prototype. Qualified fields
alone do not enable the marker. Ordinary inheritance rules apply to marker and fields;
a child can explicitly disable an inherited role with `Bulletin = False` while retaining
inherited field values. Validators and consumers must test the bool marker rather than
infer presence from a nonempty field. Whether a particular location requires this
capability is an embedding-project policy, not an Engine restriction.

Managed generation provides `entity.HasBulletin` and `entity.Bulletin.Region`, including
on ProtoCritter and ProtoLocation. Accessing Bulletin when HasBulletin is false throws
InvalidOperationException. The component wrapper refers to the same native entity.
The complete metadata/text/storage key is `Bulletin.Region`; the generated property-enum
entry is `CritterProperty.Bulletin_Region`. Moving a persisted flat BulletinRegion into
the component therefore requires an explicit Property Rename to Bulletin.Region plus
save-compatibility validation. Existing new-name values take precedence over retired
keys in database documents. Deploy matching server/client metadata from one bake.

Implementation owners are PropertyRegistrar::RegisterProperty in
Source/Common/Properties.cpp, dynamic property-enum registration in
Source/Common/MetadataRegistration.cpp, AppendComponentAccessors/AppendComponentClasses
in Source/Tools/ManagedScriptBaker.cpp, and persisted-name resolution in
Source/Common/PropertiesSerializer.cpp. No new Engine support is required to use these
components in an embedding project's declarations.

## Property applicability

Property loading is side-aware:

The unknown-property check is unconditional and occurs before side
applicability can be considered. Side-specific skipping applies only after the
metadata property is known; it never turns an unknown property into a valid one.

- an unknown property fails;
- a property disabled on the current side fails, except that a client-only property is skipped in server output and a server-only property is skipped in client/mapper output;
- a virtual property fails;
- a temporary property fails;
- a valid property is parsed through its metadata type.

A property is temporary when it is mutable or core-owned and is not persistent. The generated [property catalog](../../reference/prototype-format/properties.md) applies this exact rule to current built-in metadata and lists the active sides.

Sections follow the same side rule at the type level. A `FixedType` declared for one side, such as
`///@ FixedType Server QuestStage`, keeps its rows in that side's pack only: `ProtoBaker` skips the
section in the other sides' packs, and `ProtoTextBaker` skips it when the server does not declare the
type. A section whose type no side declares still fails with `Invalid proto section name`.

A server-only property is absent from client records together with its strings: the client hash dictionary
holds only the values of properties the client side declares. A server value that later reaches a client in
synced data travels with that data. See [Baking](../../explanation/content-pipeline/baking.md) and
[networking](../../explanation/authority-and-networking/index.md#hashed-string-delivery) for output and delivery boundaries.

Project metadata is not present in the engine-only catalog. A production embedding project should generate a companion catalog from its combined engine/project metadata and publish it in project documentation.

Parser applicability is only the first gate. A project should separately classify fields as:

- authored defaults intended for prototypes;
- runtime state that should be created or mutated by gameplay;
- structural links managed by another authoring tool;
- derived/cache state that must never be authored;
- project-required fields and valid field combinations.

A `Resource` property is also a packaging root. Each nonempty scalar `hstring`
or `hstring[]` element in current baked prototypes and placed map properties
retains that exact baked resource and its runtime dependency closure. The end-of-bake
collector re-reads cached definitions too. An ordinary FixedType table can declare
forced inclusions for script-computed paths; it needs no constructor execution.
See [used-resource selection](../../explanation/content-pipeline/baking.md#resource-usage-manifest).

## Text values and references

`PropertiesSerializer` is the value authority. It rejects malformed collections, integer overflow, invalid enum values, non-finite floating-point values, and unresolved references. Booleans accept their declared text form or numeric `0`/`1`; numeric and enum acceptance must not be inferred from loose configuration parsing.

`FixedType` and prototype-reference properties resolve through metadata and migration rules. A reference must name an existing target unless the property is nullable and the authored value is empty.

Do not document guessed array/dictionary punctuation for a project property. Read its generated type declaration and prove the concrete value with the baker or a focused parser test.

## Item presentation properties

An Item prototype chooses its map picture, facing, footprint and draw order through a few properties. The generated [property catalog](../../reference/prototype-format/properties.md) lists their types and sides; this section gives their meaning and value encodings. [Choose How to Build Map Items](../../explanation/content-pipeline/choosing-item-presentation.md) compares the two routes that use them: items built without sprite geometry and items built with it.

- `PicMap` is the sprite shown on the map, a `Resource` and therefore a packaging root. Point it at a plain image or descriptor for an item without geometry, or at a `.fofrm` with `GeometryBox` and `[DirAngle N]` sections for an item with sprite geometry ([object geometry and angles](image-format.md#object-geometry-and-angles)).
- `Offset` is an `ipos16`, written `x y`, that shifts the picture in pixels from the origin hex. It moves the picture only: the footprint and the hex that decides the draw order stay. On a picture with geometry it adds to the picture's own offset and to the baked angle shift.
- `Dir` is the default facing in degrees, `0` pointing up the screen and growing clockwise, for example `Dir = 90`. It selects an angle only for a `PicMap` with sprite geometry, where the nearest authored angle serves it and a tie goes to the smaller angle. For any other picture it changes neither the picture nor the footprint. Scripts cannot assign it; `Map.AddItem` and `Game.MoveItem` take a direction explicitly.
- `MultihexLines` is the manual footprint described below.
- `MultihexMesh` is a list of absolute map hexes, written as `x y` pairs ([map format](map-format.md#coordinates-and-bounds)), that join the footprint with the same lines expanded around each. Hexes are map coordinates, so the value belongs to a placement and is normally produced by the Mapper when it merges static items. `MultihexGeneration` (`None`, `SameSibling`, `AnyUnique`) is the prototype setting that tells the Mapper whether and how to merge.
- `DrawMultihexLines` and `DrawMultihexMesh` draw the whole sprite again on every footprint hex from the lines or the mesh, each copy sorted by its own hex. They suit a repeating piece, not one large picture.
- `DrawFlatten` lays the item on the ground. A static flat item is drawn whole before the lighting layer, under every depth-sorted sprite and ordered by `DrawOrderSubLayer` and then by hex. A dynamic one is drawn after the lighting layer as [ground bands](../../explanation/rendering/index.md#ground-bands-of-flattened-sprites), each sorted with the standing sprites of the screen row it covers. A flat item takes no part in the transparent egg and is never cut into vertical strips. It suits floor decals and loot, not objects that critters pass in front of.

### The `MultihexLines` value

`MultihexLines` is a `uint8[]` written as space-separated numbers read in pairs, `direction steps`. A direction is a map direction index: `0` to `5` on a hexagonal map (`NorthEast`, `East`, `SouthEast`, `SouthWest`, `West`, `NorthWest`) and `0` to `7` on a square map (`NorthEast`, `East`, `SouthEast`, `South`, `SouthWest`, `West`, `NorthWest`, `North`). A larger value wraps around the direction count. `steps` is the number of single-hex steps, `0` to `255`.

The walk is one path. It starts on the origin hex, which always belongs to the footprint, and each pair continues from where the previous pair stopped, so a second pair is relative to the end of the first, not to the origin. A hex outside the map is skipped while the walk goes on, a hex reached twice and the origin count once, and an unpaired trailing number is ignored. To add a branch, walk to it and back. The lines are not rotated by `Dir`: they are the footprint exactly as written.

```ini
# On a hexagonal map: two steps SouthEast, then one step West.
MultihexLines = 2 2 4 1
```

With the item on hex `5 5` this adds `5 6`, `5 7` and `6 6`, so the footprint is four hexes. The Engine never compares the lines with the picture; review them on a map with **Mark blocked hexes**. A non-empty item value wins over the lines of a baked sprite-geometry angle, and the strips of such an item still follow the box.

### Build a multi-facing item without geometry

An item seen from several facings without sprite geometry is one prototype per facing:

1. Put the shared properties (flags, scripts, `$Text`, a default `Offset`) in a base prototype.
2. Add one child per facing with `$Parent = <Base>`. Each child sets its own `PicMap`, its `Offset` when the pictures differ, and the `MultihexLines` written for that picture; later values replace the parent's.
3. Do not rely on `Dir`: a picture without geometry ignores it.
4. Pick the facing from the Mapper palette. A script that must turn the item replaces it with the prototype of the other facing.

```ini
[ProtoItem]
$Name = Bench_Base
Offset = -30 -38

[ProtoItem]
$Name = Bench_L
$Parent = Bench_Base
PicMap = Furniture/Bench_L.png
MultihexLines = 2 1

[ProtoItem]
$Name = Bench_R
$Parent = Bench_Base
PicMap = Furniture/Bench_R.png
Offset = -34 -40
MultihexLines = 1 1
```

The route with one prototype and one descriptor is documented in the image format guide, and the [comparison page](../../explanation/content-pipeline/choosing-item-presentation.md#switching-between-the-routes) describes switching between them. Renaming or removing the facing prototypes follows [Migrations](#migrations).

## Init scripts

The built-in `Item`, `Critter`, `Map`, and `Location` types expose a server-side, mutable, persistent `InitScript` property. A non-empty authored value names a global function:

```text
void Function(Item item, bool firstTime)
void Function(Critter critter, bool firstTime)
void Function(Map map, bool firstTime)
void Function(Location location, bool firstTime)
```

The property's `ScriptFuncType` flag declares the exact signature as a callback type, for example `callback(void, Item, bool)` for `Item.InitScript`. During server baking, `BaseBaker::ValidateProperties()` looks up every non-empty name in prototypes and map entities and rejects a missing function or a mismatched signature. The result, the number of arguments and every argument type must match, including `&` on a by-reference argument. Nullability is not compared, and the check requires no attribute. The function still needs to be registered under that name. A delegate cannot be stored as the name.

- In AngelScript the [tonic example](../mechanics/data-driven-item.md) declares the global function `DataDrivenItem::InitRemedy` without a marker.
- In [Managed C#](../scripting/managed-csharp.md), mark the `internal static` method with `[ItemInit]`, `[CritterInit]`, `[MapInit]` or `[LocationInit]` to register it during `InitializeEarly`. The built-in registrar uses `TypeName::MethodName`, without the C# namespace. A correctly typed method alone will not register itself.

A project can declare its own function properties with the same flag:

```text
///@ Property Item Server hstring UseScript Mutable Persistent ScriptFuncType = callback(bool, Critter, Item)
```

The value must be a single `hstring`, not an array or a dictionary. A type in the signature that the owning side does not know stops the metadata bake with the file and line of the declaration. The Engine checks the authored names of `Server` and `Common` properties and leaves the calls to project scripts. In Managed C#, register the methods with a project marker attribute from a `[ScriptFuncRegistrar]` method.

A static map item has no initialization step, so its `InitScript` is never called. Use a dynamic placement for an item that needs one.

`CallInit` marks the entity initialized and fires the corresponding `Game.On*Init` event before invoking `InitScript`. A callback that destroys the entity prevents the later steps. A function name that cannot be resolved at runtime is a hard `ScriptException`; the engine does not silently skip it. The initialized flag is already set, so this remains the documented entity-lifecycle `Basic` guarantee rather than a rollback. An exception thrown by the script body itself is reported by `ScriptFunc::Call` and converted to a `false` result instead of propagating from the script body.

`firstTime` is `true` for newly created entities and for the immediate call made by `SetupScript` / `SetupScriptEx`; restored world entities receive `false`. Those runtime methods invoke the callback first and persist its name only after a successful call. The typed overload rejects delegates, and both overloads throw when the function cannot be resolved or the call reports failure.

Initialization ordering is not a project dependency mechanism. A newly created location initializes its child maps before the location; world loading initializes each location first and then recursively initializes its maps, critters, and items. Author callbacks so they depend only on the entity and explicitly established relationships available at that boundary.

The callback starts with the initialized entity covered. It must acquire or widen synchronization before accessing unrelated entities. See [Script Lifecycle and Concurrency](../scripting/lifecycle-and-concurrency.md#entity-initscript-callbacks) for the runtime and concurrency contract.

## Migrations

Prototype IDs can appear in declarations, parent lists, property references, runtime lookups, and persisted entities. Renaming or removing an ID is therefore a compatibility change, not a file move.

Declare:

```cpp
///@ MigrationRule Proto Item Rename OldContainer NewContainer
///@ MigrationRule Proto Item Remove RemovedContainer
///@ MigrationRule Proto Modifier Rename "Local knowledge" LocalKnowledge
```

Double quotes are required for a legacy source containing whitespace and work for `Rename`, `Transform`, and `Remove`. Bare multiword sources and destinations containing whitespace are rejected. New authored prototype IDs must not contain whitespace.

The owning project decides where project metadata declarations live and how long rules are retained. A rename target must exist at the receiving revision. A removal is valid only when loading policy can safely discard the reference or entity; otherwise migrate to a compatible replacement.

When changing a property name or type, follow the property/persistence migration policy of the owning metadata declaration. Prototype migration does not repair an incompatible property payload. Use `///@ MigrationRule Property Critter Remove MyPropOld` without a replacement to retire a deleted property. Metadata finalization and baking reject a property still declared under that name on the same owner, including RefType fields. Document and property-text loading skip its old value; historical top-level database keys may remain. Keep the rule as a permanent name tombstone. Property and Proto share the action grammar: Rename/Transform have five parts and Remove has four; an extra Remove argument is rejected.

AngelScript binds the same rules with `T&inout` and `const DatabaseDocument&inout`; see [its migration contract](../scripting/style-and-refactoring.md#document-migrations).

## Authoring practices

1. Start from the generated section and property references for the pinned engine revision.
2. Add project metadata and content rules in project-owned documentation instead of copying engine internals.
3. Keep IDs descriptive and stable; do not encode temporary folder structure, balance numbers, or release names into them.
4. Keep parent chains shallow, avoid overlapping multiple parents, and run a cycle validator.
5. Author only semantic defaults. Let runtime systems own transient position, ownership, cache, and relationship state unless the project explicitly documents otherwise.
6. Treat side-only behavior deliberately. A key being skipped from one output is not proof that the other side can function without a corresponding project contract.
7. Use prototype references instead of duplicated free-form IDs where metadata supports them, and validate every referenced target.
8. Add migrations in the same change as an ID/property compatibility change.
9. Run the real bake and the consuming subsystem's semantic tests; successful parsing alone does not prove usable content.
10. Keep each project extension focused on one content family for review and tooling, while remembering that the section and metadata, not the extension or directory, select the type.

## Validation workflow

For an engine change:

```bash
python BuildTools/tests/test_docs_prototype_format.py
python BuildTools/docs_prototype_format.py --check
python BuildTools/docs_contract_diff.py --baseline-git-ref origin/master --allow-missing-baseline --write --enforce
```

Also run the focused native tests for the changed parser, metadata, property, or baker boundary.

For a project content change:

1. regenerate any project-owned metadata/property reference;
2. run the project's normal resource bake;
3. run structural validators for duplicate IDs, inheritance cycles, references, migrations, and required fields;
4. run focused tests for the consuming gameplay/editor system;
5. inspect every side that consumes a side-specific property.

## Updating an engine revision

When an embedding project advances its Engine revision:

1. diff the old/new [canonical prototype-format models](../../../generated/prototype-format.json);
2. inspect `ProtoBaker`, `ConfigFile`, property serialization, metadata declarations, settings, and tests changed in the revision range;
3. regenerate the engine and project references;
4. update project format/semantic docs for added, removed, renamed, retyped, or side-changed properties;
5. add migrations and release notes for compatibility changes;
6. rebake all resource packs and run focused runtime/editor tests;
7. do not reuse baked prototype binaries from the previous revision.

## See also

- [Baking Pipeline](../../explanation/content-pipeline/baking.md) - baker orchestration and output ownership.
- [Choose How to Build Map Items](../../explanation/content-pipeline/choosing-item-presentation.md) - building map items without and with sprite geometry.
- [Entity Model](../../explanation/entity-and-property-model/) - entity metadata and runtime identity.
- [Script Lifecycle and Concurrency](../scripting/lifecycle-and-concurrency.md) - callback invocation, synchronization, failure, and teardown rules.
- [GeneratedApiAndMetadata.md](../../reference/metadata/index.md) - source metadata and generated API models.
- [Generated Contract Change Management](../../contributing/contract-change-management.md) - aggregate contract diff and dispositions.
- [Embedding Project](../build/embedding-project.md) - reusable engine/project ownership boundary.
