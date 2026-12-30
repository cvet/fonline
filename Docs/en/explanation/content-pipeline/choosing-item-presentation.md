---
layout: default
title: Choose How to Build Map Items
locale: en
document_id: choosing-item-presentation
permalink: /Docs/en/explanation/content-pipeline/choosing-item-presentation.html
---

# Choose How to Build Map Items

A map item such as furniture, a container, a wall, a prop or a parked vehicle needs a picture, a footprint (the hexes it occupies), a draw order against critters and other items, and tool support in the Mapper. The Engine supports two complete ways to provide them. Neither is deprecated and neither is a stepping stone to the other: they suit different items, and one game normally uses both. This page puts the two routes side by side so the choice can be made for a family of items before its first picture is drawn. The linked guides own the syntax and the contracts.

- **Without geometry.** One plain picture per prototype, one prototype per facing, a manual `MultihexLines` or `MultihexMesh` footprint, the prototype `Offset`, and the item drawn as one sprite, with `DrawFlatten`, tiles and drawn footprint copies where they help.
- **With geometry.** A `.fofrm` picture with `GeometryBox = Width Depth Height [Yaw]` and one `[DirAngle N]` section per view. The item `Dir` selects the view, the engine computes the footprint and the draw strips, the Mapper rotates the item and shows geometry layers, and GeometryViewer reviews the result.

The Mapper and GeometryViewer show a manual footprint on a geometry item as `Footprint source`: `Manual MultihexLines`.

## Source paths inspected

- `Source/Common/EntityProperties.h`
- `Source/Common/ItemFootprint.h`
- `Source/Common/ItemFootprint.cpp`
- `Source/Common/Geometry.h`
- `Source/Common/Geometry.cpp`
- `Source/Common/SpriteGeometry.cpp`
- `Source/Client/MapSprite.h`
- `Source/Client/MapSprite.cpp`
- `Source/Client/MapView.cpp`
- `Source/Client/ItemHexView.cpp`
- `Source/Client/ResourceManager.cpp`
- `Source/Client/SpriteGeometryOverlay.cpp`
- `Source/Server/Item.cpp`
- `Source/Server/Map.cpp`
- `Source/Tools/Mapper.cpp`
- `Source/Tools/GeometryViewer.cpp`
- `Source/Tests/Test_Geometry.cpp`
- `Docs/en/how-to/content/image-format.md`
- `Docs/en/how-to/content/prototype-format.md`
- `Docs/en/how-to/content/map-format.md`
- `Docs/en/how-to/tools/mapper-interactive.md`
- `Docs/en/how-to/tools/animation-particle-viewers.md`
- `Docs/en/explanation/maps-and-movement.md`
- `Docs/en/explanation/rendering/index.md`
- `Docs/en/explanation/content-pipeline/baking.md`

## Short answer

Both routes give an item a picture, a footprint, a draw order and a place in the Mapper. They differ in who computes the footprint and the draw order: the author (without geometry) or the engine from a box (with geometry).

| If the item is | Prefer | Why |
| --- | --- | --- |
| A flat or low item, a wall, a tile, a marker, a floor decal | Without geometry | One picture and a hand-written footprint are enough, and `DrawFlatten` and tiles are drawn as whole sprites on either route. |
| Art that has no box and no per-angle pictures, such as a painted or photographed picture | Without geometry | There is nothing to measure a box from. |
| A tall or wide object that critters walk around and must be ordered against exactly | With geometry | The picture is cut into strips that sort by the hex each strip belongs to. |
| One object seen from several facings that should stay one prototype with one set of properties and text | With geometry | The item `Dir` selects the view; nothing is duplicated per facing. |
| An object the level designer must rotate in the Mapper | With geometry | Rotation, the placement direction and the geometry layers exist only for geometry pictures. |
| An object whose footprint must be a shape the box cannot give | Either | A manual footprint wins on either route; on a geometry item the strips still follow the box. |
| An item that is already built one way and works | Keep it | Changing the route for its own sake costs identities, maps and pictures and gains nothing. |

## What each route consists of

| Axis | Without geometry | With geometry |
| --- | --- | --- |
| Picture | A plain `PicMap` image or descriptor per prototype. | One `PicMap = <name>.fofrm` with `GeometryBox` and `[DirAngle N]` sections, each with its own frame, timing and `Offset`. |
| Facing | One prototype per facing. A shared parent holds the common properties; each child sets its own `PicMap`, `Offset` and `MultihexLines`. The item `Dir` does not change the picture or the footprint. | One prototype for the family. The item `Dir` (the prototype default, `Map.AddItem` and `Game.MoveItem` with a `dir`, or the Mapper) selects the nearest angle on the circle, a tie going to the smaller angle. |
| Footprint | Written by hand in `MultihexLines` (and `MultihexMesh`) for each facing prototype. The Engine never compares it with the picture. | Computed by the `SpriteGeometry` baker from the box of every angle and stored in a per-pack index. |
| `Offset` | The prototype or item `Offset` places the picture. It moves the picture only, never the footprint or the sort hex. | The DirAngle sections place the picture, and the baked `ScreenShift` of the angle is added when the item is drawn. A prototype `Offset` still adds on top. |
| Drawing | One sprite, sorted by the one hex the item stands on. | Each vertical strip sorts by its footprint hex. Adjacent strips share the same light at their common edge. |

### Without geometry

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

Each facing is its own prototype with its own picture and footprint. The lines are not rotated by `Dir`, so every facing carries lines written for its own picture. The value encoding is in the [prototype format guide](../../how-to/content/prototype-format.md#item-presentation-properties).

### With geometry

```ini
GeometryBox = 64 28 20
Offset = -32 -40

[DirAngle 30]
Frame = Bench_30.png

[DirAngle 90]
Frame = Bench_90.png
```

```ini
[ProtoItem]
$Name = Bench
PicMap = Furniture/Bench.fofrm
Dir = 90
```

The descriptor is explained in [object geometry and angles](../../how-to/content/image-format.md#object-geometry-and-angles). The pack that bakes the descriptor must list the `SpriteGeometry` baker, and every side that loads the picture (server, client and Mapper) must load the index from the same bake; see the [sprite geometry index](baking.md#sprite-geometry-index).

## Footprint

The footprint is the set of hexes an item occupies. It is the same concept on both routes and only its source differs: `ItemFootprint` resolves the origin hex first, then the lines expanded from it, then every `MultihexMesh` hex with the same lines expanded around it ([maps and movement](../maps-and-movement.md#item-direction-and-footprint)). The server, the client and static map loading use that one resolver.

- **Without geometry** the lines are the item's own `MultihexLines`; a picture without geometry contributes none. `MultihexMesh` adds absolute hexes, normally produced by Mapper merging of static items according to `MultihexGeneration`.
- **With geometry** the lines are those of the baked angle that serves `Dir`. A non-empty item `MultihexLines` wins over them, which makes the item a hybrid: the mechanics follow the manual footprint while the strips still follow the box.

Every footprint hex joins the cached blocking, shooting and light flags of its cell on both routes, and the engine never judges where an item may be placed.

## Sorting and occlusion

This is the largest practical difference.

**Without geometry** a standing sprite sorts by the screen row of the one hex it stands on, then by its draw-order layer, sub-layer and hex column. Everything on a later screen row is drawn over the whole sprite and everything on an earlier row under it, whatever part of the picture it overlaps. A picture whose base reaches several rows south of its hex therefore loses to a critter or wall on those rows even where the critter should stand behind the picture. Four mitigations exist, each limited:

- **Anchor on the base row.** Place the item on the hex row where the picture meets the ground and subtract the shift from `Offset`, which moves the picture and not the sort hex.
- **Split the art by rows.** Cut the picture into several prototypes and place each piece on its own row. Every piece sorts by its own hex.
- **`DrawFlatten`.** The item lies on the ground. A static item leaves the depth-sorted pass: it is drawn whole before the lighting layer, under every depth-sorted sprite, ordered by `DrawOrderSubLayer` and then by hex. A dynamic item is drawn after the lighting layer as horizontal ground bands, one per screen row of its picture, and each band sorts with the standing sprites of the row it covers: a part on a nearer row paints over a wall or statue behind it, a part on a farther row stays under them. A flat item takes no part in the transparent egg and is never cut into vertical strips. It suits floor decals, rugs and loot, not objects that critters pass in front of.
- **`DrawMultihexLines` and `DrawMultihexMesh`.** The whole sprite is drawn again on every hex of the footprint, each copy sorted by its own hex. It suits a repeating piece such as one wall segment along a line. A single large picture would be repeated in every hex, so it does not suit one.

`DrawOrderSubLayer` only breaks ties between sprites of the same row and layer. It does not make a large sprite sort by more than one hex.

**With geometry** the engine automatically cuts a standing item's picture into vertical strips. Each strip uses its footprint hex for sorting and the transparent egg. The light at each shared edge is the average of the two strips' hex lights. A critter beside the far end of a wide object sorts against the strip at that end.

Tiles, `DrawFlatten` items, sprites that cannot draw a region (such as particles drawn directly in the scene), and angles with a single strip get no vertical strips and are drawn at the main hex as without geometry. A dynamic `DrawFlatten` item is still cut into [ground bands](../rendering/index.md#ground-bands-of-flattened-sprites). See [strips of items with sprite geometry](../rendering/index.md#strips-of-items-with-sprite-geometry).

## Distance and interaction

Distances and interaction follow the footprint, not the route. `GetDistance` involving an item measures from the nearest footprint hex, so for an item with `MultihexLines`, `MultihexMesh` or baked geometry the distance is measured to the nearest of its hexes. A plain single-hex item has only its origin in the footprint and measures from it. Scripts read the footprint of either route with `Item.GetFootprintHexes()` and `Map.GetItemFootprintHexes(proto, hex, dir)`; for a prototype without geometry `dir` does not change the result.

The consequence for the route without geometry: the footprint is written by hand, so a large picture whose footprint was left at one hex is measured from its origin only, and range and interaction checks built on `GetDistance` succeed only beside that hex. Check the footprint against the picture. With geometry the footprint follows the box, and the viewer shows the coverage of each hex.

## Mapper and tools

| Capability | Without geometry | With geometry |
| --- | --- | --- |
| Rotate (`R`, `Shift+R`, Rotate button) and the placement direction | Not available; the facing is chosen by picking the prototype | Available; one undo entry `Rotate items` |
| Geometry box, footprint, strips and exploded-strips layers and Inspector angle rows | Not available | Available |
| GeometryViewer | Does not list the picture or the prototype | Lists, draws and compares it, with a try-on of another box |
| **Mark blocked hexes**, merge and break of multihex items | Available | Available |
| Script footprint and distance API | Available | Available |

The [Mapper interactive manual](../../how-to/tools/mapper-interactive.md#sprite-geometry-items) describes the geometry controls and the [viewer guide](../../how-to/tools/animation-particle-viewers.md#geometry-review-workflow) the review workflow.

## Authoring cost

- **Without geometry:** a picture and a prototype per facing, and an `Offset` and footprint worked out by hand for each. Any picture source is accepted and no box measurement or special baker is needed. Mistakes are visible only by looking at the map: the Engine does not check the footprint against the picture. Adding a facing adds a prototype and its text.
- **With geometry:** one descriptor per family with a measured `GeometryBox` and one `[DirAngle N]` section per view, the `SpriteGeometry` baker in the pack, and a coverage threshold (`Baking.FootprintCoverage`) shared by every picture. The prototype, its properties and its text are not duplicated per facing, and a new view adds a section. The baker fails a descriptor whose footprint is not connected, and the viewer shows the footprint, strips and warnings of every angle before a map uses it.

## Switching between the routes

Neither direction is automatic and neither is required.

**Without geometry to geometry.**

1. Author the descriptor with `GeometryBox` and one `[DirAngle N]` section per facing, add the `SpriteGeometry` baker to the pack and rebake.
2. Point one prototype's `PicMap` at the descriptor and give it the default `Dir`.
3. Remove the manual `MultihexLines` from it, unless a hybrid is wanted: a non-empty item value wins over the baked lines. Review merged `MultihexMesh` placements, because the angle's lines are now expanded around every mesh hex.
4. Move the picture placement into the descriptor `Offset` values; a prototype `Offset` adds on top of the angle's own.
5. Replace the placements of the per-facing prototypes with the family prototype and the `Dir` its facing implied, then retire the old prototypes.

**Geometry to without geometry.**

1. Create one prototype per angle under a shared parent, each with `PicMap` set to that angle's image.
2. Copy the footprint of each angle into the prototype `MultihexLines` from the baked index, which stores the lines in the same encoding.
3. Fold the baked `ScreenShift` of the angle into the prototype `Offset`, because the shift is applied only to pictures with geometry. The Mapper Inspector `Shift` row and the viewer angle list show it.
4. Replace the placements of the family prototype with the facing prototype that matches each `Dir`.
5. Accept the loss of strips and the Mapper rotation, and apply a mitigation from the sorting section where a large picture needs it.

**Renaming and migration.** Both directions replace prototype identities or placement data. The Engine side of that is the `MigrationRule Proto` mechanism (`Rename`, `Remove` and `Transform`; see the [prototype format guide](../../how-to/content/prototype-format.md#migrations)): renaming or removing an id is a compatibility change, not a file move. Which rules a game declares, how the `Dir` of existing saved items is set, and how long the rules stay are project decisions covered by [project data migrations](../../how-to/project/data-migrations.md).

## How to choose

1. Does the item need exact ordering against critters from several sides, a rotation in the Mapper or a facing without extra prototypes? Use geometry.
2. Is it flat, low, a wall, a tile or a marker, or does its art not come from a box-measurable source? Stay without geometry.
3. Does the footprint need a shape the box cannot give? Either route works; on geometry the manual footprint wins for the mechanics.
4. Is the family already built and correct? Keep its route.
5. Whichever route is chosen, check the footprint on a map with **Mark blocked hexes** and then in the client with a critter walking around the item.

## Validation checklist

- Each family states its route, and every facing prototype of a route without geometry carries its own `PicMap`, `Offset` and `MultihexLines`.
- A geometry picture is listed in GeometryViewer, and its pack bakes the `SpriteGeometry` index for the server, the client and the Mapper from one bake.
- Large pictures without geometry have a documented sorting mitigation.
- Footprints are reviewed on a map with **Mark blocked hexes**.
- A route change comes with its prototype migration and a rebake.

## See also

- [Image and Sprite Formats](../../how-to/content/image-format.md#object-geometry-and-angles) for the `GeometryBox` and `[DirAngle N]` grammar.
- [Prototype Format](../../how-to/content/prototype-format.md#item-presentation-properties) for the item properties of both routes.
- [Maps and Movement](../maps-and-movement.md#item-direction-and-footprint) for the footprint and distance rules.
- [Frontend and Rendering](../rendering/index.md#strips-of-items-with-sprite-geometry) for strips and the draw order.
- [Mapper Interactive Manual](../../how-to/tools/mapper-interactive.md#sprite-geometry-items) and [Animation and Particle Viewers](../../how-to/tools/animation-particle-viewers.md#geometry-review-workflow) for the tools.
- [Baking Pipeline](baking.md#sprite-geometry-index) for the `SpriteGeometry` baker.
