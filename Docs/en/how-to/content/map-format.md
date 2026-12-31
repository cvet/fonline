---
layout: default
title: FOnline Map Format
document_id: map-format-guide
locale: en
permalink: /Docs/en/how-to/content/map-format.html
---

# FOnline Map Format

Use a map container to define the playable area and place the objects that every new instance should start with. The file extension (usually `.fomap`) must be in `Baking.ProtoFileExtensions`. The Engine default is `fopro` alone. See [Prototype Format](prototype-format.md) for shared defaults and the [interactive Mapper manual](../tools/mapper-interactive.md) to edit the map visually.

Use the generated [map format reference](../../reference/map-format/index.md) for an exhaustive, revision-pinned contract:

- [syntax and directives](../../reference/map-format/syntax.md);
- [Map, Critter, and Item properties](../../reference/map-format/properties.md);
- [ownership, baking, and runtime loading](../../reference/map-format/baking.md);
- [validation rules with stable IDs](../../reference/map-format/validation.md);
- [canonical JSON](../../../generated/map-format.json) for tools and AI agents.

The engine owns this grammar and its load/bake behavior. An embedding project owns its map catalog, custom metadata, prototype IDs, visual kits, encounters, quests, balance, and level-design policy.

## Placement decision

Give every authored Critter and Item placement an explicit positive `$Id`, and
keep those IDs unique across both Critter and Item sections in the whole map.
Every placement also needs `$Proto`; it selects the critter or item prototype
and is independent of placement identity.

Express ownership with explicit links. `CritterInventory` items carry the
owning placement in `CritterId`; `ItemContainer` items carry the parent item
placement in `ContainerId`. Never infer ownership from section order or nearby
coordinates.

## Selecting placements

Give each independently selectable object its own placement. A single
`MultihexMesh` is selected as a whole. In the server event
`OnMapGenerate(map, staticItems, dynamicItems)`, edit the two lists of
immutable `StaticItem` templates. For example, to omit a campfire and its
supplies, remove the scenery from `staticItems` and the supply container
from `dynamicItems`. The server skips the contents of a missing container.
Omitting a baked static item removes it for the life of this map instance.
The templates are shared by all maps of the prototype and are read-only. Adjust
the live items in `OnMapInit`.

To add placements from another map, take static entries from
`Game.GetStaticItemsForProtoMap(proto)` and dynamic entries from
`Game.GetDynamicItemBilletsForProtoMap(proto)`. The latter includes inventory
and container contents. Select each placement at most once in the matching list.
Keep its authored map position within the destination bounds. For a container
with supplies, select both the container and its contents from the same source.

Static additions use the ordinary runtime layer. Give each a positive
placement ID free on the destination, including across all source maps.
Arrange the source so client scripts can reproduce the selection with
`Map.LoadRuntimeStaticItems`. An area load includes every visible static
placement whose origin lies inside that rectangle. For a single placement,
use a hex with no other visible static item or a dedicated source map.
Project scripts must also reload the runtime layer after a server restart.
See [item selection during generation](../../explanation/maps-and-movement.md#item-selection-during-generation).

## Minimal Map

The example assumes the project already defines a `Guard` critter and a `MetalDoor` item. Both `Critter.Dir` and `Item.Dir` take degrees (`mdir`), so `Dir = 3` means three degrees clockwise from screen up. For discrete steps use [map direction indices](../../explanation/maps-and-movement.md#geometry-modes).

```ini
[ProtoMap]
$Name = SmallRoom
Size = 80 80
WorkHex = 40 40

[$Name/Critter]
$Id = 1
$Proto = Guard
Hex = 38 40
Dir = 3

[$Name/Item]
$Id = 2
$Proto = MetalDoor
Hex = 42 40
```

A map container has one or more `[ProtoMap]` anchors. `[$Name/Critter]` and `[$Name/Item]` refer to the preceding anchor and fail before the first one. An explicit address such as `[SmallRoom/Item]` is checked against all declared map names, even those declared later. Keep each map's placements together after its anchor for [Mapper round-trips](#mapper-round-trip).

The current loader rejects bare `[Critter]` and `[Item]` sections, unknown addresses, unknown nested types and old top-level sections such as `[Header]`, `[Tiles]` and `[Objects]`. A pack scan can skip a file with no `[ProtoMap]` altogether. Check for the expected outputs even after a successful bake.

The shared configuration parser provides `key = value`, repeated sections, `#` comments, backslash continuation, and `key += value` append syntax. Property types still determine which textual values and append operations are valid.

### Follow one map through a project

Open [TutorialMap.fomap](../../../../Examples/MinimalMultiplayer/Maps/TutorialMap.fomap) and the [configuration generator](../../../../Examples/MinimalMultiplayer/generate_config.py) in Minimal Multiplayer. Three resource packs read this one file. Their names are project choices. The `Bakers` entries select the operations.

| Pack and baker | Result to check |
| --- | --- |
| `Texts` → `ProtoText` | `$Text` supplies the name under `Maps` / `TutorialMap`. The example ships only the `Items` text collection in the client package. See [text delivery](text-and-localization.md#server-text-collections). |
| `Protos` → `Proto` | `Game.CheckProtoMap(MapPid)` can find the definition. It gives the map its `50 50` size and `25 25` work hex. |
| `Maps` → `Map` | `TutorialMap.fomap-bin-server` and `TutorialMap.fomap-bin-client` carry the placement data. Both files are needed even here, where the source has **no placements**. |

In [Tutorial.fos](../../../../Examples/MinimalMultiplayer/Scripts/Tutorial.fos), follow `RunContentTest` past the prototype checks. `Game.CreateLocation` creates a map instance. Both this test and `EnterWorld` then add the guide and supply by script. That explains why the source map opens empty in Mapper. To give the map responsibility for a spawn, replace **both** scripted spawns of that object with one placement. For the supply use `[$Name/Item]`, an unused positive `$Id`, `$Proto = TutorialSupply` and `Hex = 23 25`. Keep it dynamic. Leave the separate inventory reward in `CollectSupply` alone.

Run the [tutorial checks](../../tutorials/first-test.md) again. The server test expects exactly one dynamic supply on the map. Leaving its `map.AddItem` call in place creates a duplicate. The client's name lookup alone cannot detect that mistake.

## Map Identity

Each `[ProtoMap]` starts a map definition. `$Name` selects its Map prototype ID, the placement-section address, and the basename of both baked resources:

```text
SmallRoom.fomap-bin-server
SmallRoom.fomap-bin-client
```

An anchor without `$Name` takes the source filename without its extension, even in a multi-map file. For example, an unnamed anchor and `$Name = ZoneB` in `Zones.fomap` resolve to `Zones` and `ZoneB` (`AnonymousAnchorResolvesToFileStemNotRequestedName` in `Source/Tests/Test_MapLoader.cpp`). Two unnamed anchors collide. `MapLoader::EnumerateMaps` lists the name once and prototype baking rejects the duplicate.

For authored multi-map containers give every anchor an explicit, unique `$Name`. For one map, keeping the basename and `$Name` equal simplifies source lookup. If they differ, target the declared map name when requesting a baked resource.

`$Parent` uses ordinary Map prototype inheritance during prototype baking. It is not a mapper-safe source construct: mapper source loading does not resolve the parent chain, and mapper save emits its current full map property state without `$Parent`. Prefer explicit `[ProtoMap]` properties for maps that are edited in the mapper. If inheritance is required, validate both the baked runtime result and every mapper round-trip.

`$Text <language>` fields belong to prototype-text baking. The mapper explicitly retains these fields as extra `[ProtoMap]` data. Other unknown `$` directives are not preserved by mapper save.

## Placement Identity

Every addressed Critter and Item placement requires `$Proto`:

```ini
[$Name/Item]
$Id = 20
$Proto = Locker
Hex = 45 42
```

The prototype is resolved first. The remaining keys are applied as per-placement property overrides to a copy of that prototype's properties.

`$Id` is optional at the loader level. Missing, non-positive, and duplicate values are replaced with the next available positive ID. That repair exists to load imperfect content; it is a poor authoring contract because ownership references can silently point at a different entity after repair.

For production maps:

1. assign every placement an explicit positive `$Id`;
2. keep IDs unique across both Critter and Item sections, not only within one section type;
3. keep IDs stable when another placement refers to them or a saved map tracks removed static items;
4. reject accidental duplicates in project validation before relying on the loader.

A saved map can list a removed static item's **placement** ID in `RemovedStaticItemIds`. If a later bake drops the item, the ID stays in the save. Reusing the ID for another static item can hide the replacement on restored maps. Test the change with an old save as well as a fresh location. See [static item removal](../../explanation/maps-and-movement.md#static-item-removal).

Textual interleaving is not an execution-order guarantee. The loader processes every Critter section first and every Item section second. Mapper save also normalizes ordering: critters and their inventory items come before map items and their direct children.

## Property Overrides

Section properties use the receiver selected by the section:

| Section | Receiver | Typical engine properties |
| --- | --- | --- |
| `[ProtoMap]` | `Map` | `Size`, `WorkHex`, `ScrollAxialArea` |
| `[$Name/Critter]` or `[MapId/Critter]` | `Critter` | `Hex`, `Dir`, `PathfindingObstacle`, `InitScript` |
| `[$Name/Item]` or `[MapId/Item]` | `Item` | `Hex`, `Dir`, `Ownership`, `Static`, `Hidden`, `Offset`, `PicMap` |

The generated [property catalog](../../reference/map-format/properties.md) is authoritative for built-in metadata at the pinned revision. It records type, runtime sides, flags, source, and whether text authoring is accepted. Project metadata can add more properties; document those in the project repository instead of extending this engine guide with one game's declarations.

Unknown, virtual, temporary, malformed, or invalid-for-the-current-side properties fail during property loading or validation. Side-specific properties can be skipped from the opposite output. Resource-valued properties are validated by `MapBaker`, so a syntactically valid map can still fail because an image, model, script, sound, or prototype dependency is absent.

For a dynamic map-authored item, a saved `Common` or `Client` value that is outside `PublicSync` or `OwnerSync` must equal its prototype value. This includes read-only project properties without `Persistent`: text serialization excludes temporary properties, rather than requiring persistence. Put permanent configuration and relative `MultihexLines` in a prototype or an inherited variant; keep drawable copies as separate dynamic items. No new replication mode is needed.

The only unsynchronized core exceptions are placement context: `Static`, `Ownership`, `MapId`, `Hex`, `Dir`, `CritterId`, `CritterSlot`, `ContainerId`, and `ContainerStack`. These are supplied by entity placement and message context. `Dir` matters only for an item on a map, where the `AddItemOnMap` message carries it: an authored `Dir` on an item inside a container or an inventory passes this exception, but it is not delivered and has no footprint while the item is there. The value is kept: a later `Game.MoveItem` to a map without a direction argument places the item with it. Server-only authoring remains valid. A redundant value equal to the prototype is accepted; a differing zero, false, or empty value is still an override. Mapper validates loading, creation, text edits, and serialization; MapBaker independently checks both server and client property candidates, including hidden dynamic items, and rejects invalid source before publishing either map output. Changing `Static` to false checks the complete resulting property set.

## Item Ownership

`Ownership` determines where an authored item is materialized:

| Ownership | Reference or position | Supported map use |
| --- | --- | --- |
| `MapHex` | `Hex` | Static fixture or generated non-static map item |
| `CritterInventory` | `CritterId` | Direct inventory child of a placed critter |
| `ItemContainer` | `ContainerId` | Direct child of a placed non-static map item |
| `Nowhere` | none | Not supported for authored map placement |

Example inventory item:

```ini
[$Name/Critter]
$Id = 100
$Proto = Guard
Hex = 30 30

[$Name/Item]
$Id = 101
$Proto = Rifle
Ownership = CritterInventory
CritterId = 100
```

Example container and direct child:

```ini
[$Name/Item]
$Id = 200
$Proto = LootCrate
Hex = 35 30
Static = false

[$Name/Item]
$Id = 201
$Proto = Ammo
Ownership = ItemContainer
ContainerId = 200
```

The server creates critters and non-static map items first, records their authored-to-runtime ID mapping, then attaches child items. A missing mapping skips the child. An ID mapped to the wrong kind of owner fails when the server looks up that owner. Static items and children have no entry in this mapping, so neither can own a child in this pass. Keep authored containment one level deep and test the resulting inventory after creating the location.

## Static And Dynamic Items

A static item must use `MapHex` ownership. During server map loading it becomes an immutable static-grid entry. Its `Hex`, multihex geometry, `NoBlock`, `ShootThru`, trigger flags and static scripts contribute to [collision and interaction](../../explanation/maps-and-movement.md#blocking-model). A hidden static item can still block the server's route even though the client map contains no such item.

A non-static `MapHex` placement serves as a template (a *billet* in the source). The server creates a fresh runtime item for each map instance and remaps its authored ID. Placed critters follow the same per-instance generation model. Inventory and container children are created after those owners.

Choose deliberately:

- use static items for fixed map geometry, scenery, blockers, and triggers that do not need ordinary item lifecycle;
- use non-static items for loot, containers, movable or mutable objects, and ownership roots;
- do not mark an inventory or container child as static;
- do not rely on a static item's authored ID as an `ItemContainer` runtime owner.

### Movement trigger policy

Set `TriggerPolicy` on an item with `IsTrigger = True`. The server compares all hexes occupied by the critter before and after the step. Static and dynamic triggers form separate groups. Touching items with the same prototype and persistent properties form a connected group, ignoring placement (`Hex`, `Dir`, `MultihexMesh`). Different policies keep items separate.

| Value | Arrival (`isIn = true`) | Departure (`isIn = false`) |
| --- | --- | --- |
| `GroupBoundary` (default) | First contact with the group | Last contact with the group ends |
| `ItemBoundary` | First contact with each individual item | Last contact with that item ends |
| `EachStep` | Once per group touched at the end of each step, including an interior step | Last contact with the group ends |

For example, set `TriggerPolicy = EachStep` on a pressure strip that must react again when the critter moves within one mesh. A large critter touching several members still produces one arrival for that group. A step within the strip produces no departure. Checking the same position twice produces no event. For separate pads use `ItemBoundary` and keep each pad as a separate placement.

## Server And Client Outputs

`MapBaker` produces a coupled pair:

- the server binary contains map string hashes, placed critters, and every item;
- the client binary contains string hashes and visible static item records;
- dynamic entities are synchronized through the normal runtime entity path, not embedded in the client static layer.

Hidden static items are omitted from the client binary together with their property strings.

Client static records use the placement's effective server-side `Static` and `Hidden`, after overrides. Thus `Static = True` can make a dynamic prototype static, `Static = False` excludes a static prototype from this layer, and `Hidden` overrides decide visibility. When adopting this fix, rebuild Baker and rebake maps as matched server/client pairs.

The client dictionary holds only the strings of the visible static items it carries. Strings of critters,
dynamic items and server-only values reach a client with the synced data that carries them; see
[networking](../../explanation/authority-and-networking/index.md#hashed-string-delivery).

Always regenerate and package both outputs after changing a map or a referenced prototype. Treat a one-sided stale result as invalid even when only one runtime role appears affected.

## Coordinates And Bounds

A map of `Size = 80 80` has valid coordinates from `0 0` to `79 79` inclusive. `MapManager::ReadStaticMap` checks the size, each critter's `Hex` and each `MapHex` item's origin when the server first reads the baked map. A clean bake or server startup can therefore miss a bad placement. Create a location using the map or request a [synchronous load](../../explanation/maps-and-movement.md#runtime-map-content) to exercise that check.

Some mapper editing operations clamp moved entities and multihex coordinates back into bounds. That editor behavior is a convenience, not permission to commit invalid source. A project validator should parse and reject out-of-bounds authored coordinates before runtime packaging.

`MultihexMesh` is a sequence of x/y coordinate pairs. Mapper save normalizes the property to backslash-continued pairs:

```ini
MultihexMesh = \
 40 40 \
 41 40 \
 42 40
```

An odd number of values fails serialization. Mapper load may also coalesce eligible items into multihex meshes according to prototype `MultihexGeneration`; saving after that operation can substantially rewrite placement layout. Review those diffs as semantic map changes.

`MultihexLines` is prototype-owned directional geometry expanded around the
placement anchor. Server materialization applies those line cells to static and
dynamic map items, and also expands the lines around every valid
`MultihexMesh` cell. All resulting cells point to the same item and participate
in cached blocking/interaction flags. Runtime placement therefore treats the
authored anchor, mesh cells, and their line expansions as one footprint; a
project validator must check the complete expanded footprint, not only the
anchor and explicit mesh pairs.

An item whose own `MultihexLines` is empty takes the lines of the sprite-geometry
angle that serves its `Dir` instead, so the footprint also depends on the
item's direction and picture; see
[item direction and footprint](../../explanation/maps-and-movement.md#item-direction-and-footprint).

## Mapper Round-Trip

Mapper save is deterministic normalization for the selected map, not byte-preserving serialization of that map. It:

- writes `[ProtoMap]` first and records the selected map as `$Name`;
- serializes the mapper's current full Map property state;
- preserves `$Text*` extra fields;
- omits the `$Parent` control directive;
- emits placements as `[$Name/Critter]` and `[$Name/Item]`;
- emits explicit `$Id` and `$Proto` for placements;
- groups all critters before all map items;
- places direct inventory/container children immediately after their owner group;
- normalizes property order and `MultihexMesh` formatting;
- may merge items according to `MultihexGeneration` before save.

Canonical output uses LF line endings, keeps blank lines between sections, and ends with exactly one LF without an empty final line. This applies to standalone files written by `SaveMap` and `SaveMapToDir` (`Game.SaveMapToPath`). A multi-map save supplies the separator before the next retained section when needed. An untouched final sibling keeps its existing EOF bytes; Mapper does not trim the whole container.

When the **destination** declares several maps, `Game.SaveMap` replaces the selected map's sections and preserves every non-selected sibling map block byte-for-byte. A file declaring a single map is rewritten in full. Keep unrelated prototypes in separate files. **`Game.SaveMapToPath` always writes a standalone file**, replacing any existing content at that path. See [Mapper save operations](../tools/mapper.md#map-lifecycle-api).

Before using the mapper on hand-authored or generated maps, commit or otherwise preserve a reviewable source snapshot. After saving, inspect the complete selected-block diff, confirm the emitted `$Name`, verify that sibling map blocks are unchanged, and rebake both outputs.

For generators, prefer producing the canonical normalized form directly. Stable ordering and explicit IDs make later mapper diffs smaller and reduce ambiguity for humans and AI agents.

## Validation Workflow

For an embedding project, the production gate should include:

1. parse the configured container and require one or more `[ProtoMap]` anchors, with a unique explicit `$Name` on every anchor in a multi-map file;
2. accept only `[$Name/Critter]` / `[$Name/Item]` or equivalent explicit-map-ID placement addresses that resolve to a declared anchor;
3. require explicit positive IDs unique across Critter and Item placements within each map;
4. resolve every `$Proto`, ownership value, `CritterId`, and `ContainerId`;
5. validate receiver properties, side availability, resources, and map bounds;
6. bake both server and client map resources for every declared map;
7. load representative maps in the server and client or mapper;
8. round-trip multi-map containers and verify untouched sibling blocks byte-for-byte;
9. run project-specific checks for quests, spawns, collision, visual kits, scripts, and gameplay routes.

The engine unit tests cover parser strictness, ID repair, property application, canonical output naming, side payloads, hidden static items, mapper normalization, and server materialization. A project still needs content-backed validation because engine tests cannot know its metadata or map design rules.

## Best Practices

- Keep filename, `$Name`, and project catalog ID aligned for one-map files; use explicit unique names in multi-map containers.
- Put the first `[ProtoMap]` before content and use only addressed placement sections.
- Use explicit unique positive IDs even though the loader can repair them.
- Keep ownership shallow and references obvious in nearby sections.
- Use static items only for fixed `MapHex` fixtures.
- Keep map-level inheritance out of mapper-edited files unless its round-trip limitations are intentionally handled.
- Generate canonical formatting and review every mapper normalization diff.
- Validate source, both baked sides, and representative runtime loads in CI.
- Document project-specific map conventions next to project content, linking here for reusable engine mechanics.

## Source Authorities

The generated model tracks exact files and stable rule IDs. The primary implementation authorities are:

- `Source/Common/ConfigFile.cpp` for shared text syntax;
- `Source/Common/MapLoader.cpp` for section validation, placement IDs, and prototype resolution;
- `Source/Tools/ProtoBaker.cpp` and `Source/Tools/ProtoTextBaker.cpp` for `[ProtoMap]` prototype and text handling;
- `Source/Tools/MapBaker.cpp` for output identity, property application, validation, and side payloads;
- `Source/Tools/Mapper.cpp` and `Source/Client/MapView.cpp` for mapper load/save normalization;
- `Source/Server/MapManager.cpp` for static loading and per-instance materialization;
- `Source/Client/MapView.cpp` for client static-map loading.

When these files change, regenerate the [canonical model](../../../generated/map-format.json), compare its stable IDs with the previous revision, update this guide where behavior changed, and rerun the engine and embedding-project validation gates in the same change.
