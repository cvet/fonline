---
layout: default
title: Mapper Interactive Manual
locale: en
document_id: mapper-interactive-manual
permalink: /Docs/en/how-to/tools/mapper-interactive.html
---

# Mapper Interactive Manual

> Engine-owned manual for the stock interactive Mapper. Project-specific map
> catalogs, prototypes, editor tabs, scripts, validation rules, and release
> acceptance belong in the embedding game.

Use this page when editing maps by hand. Use [Mapper Tools](mapper.md)
for mapper-side scripts, headless map processing, render capture, and
automation APIs. Use [Map Format](../content/map-format.md) for the serialized `.fomap`
contract and [Particle Authoring Tools](particle-authoring.md) for the
particle windows shown below.

## Build and launch

Enable the Mapper in the embedding project's configure preset and build both
resources and the application:

```bash
cmake --build Build/<preset> --config RelWithDebInfo --target BakeResources <DevName>_Mapper
```

Launch the generated Mapper with the project's main config. A startup map is
optional:

```bash
<output>/Binaries/Mapper-<platform>-<arch>/<DevName>_Mapper \
  -ApplyConfig <path-to-project.fomain> \
  -Mapper.StartMap <DeclaredMapName>
```

The executable consumes baked client resources for rendering and the raw input
directories declared by resource packs for map and source-asset editing. If a
prototype, image, effect, particle, or script changed, bake before judging the
editor. A successful executable launch does not prove that its resources are
current.

`Mapper.StartMap` names a declared `[ProtoMap]`, not necessarily a filename.
`Mapper.StartHexX` and `Mapper.StartHexY` can move the initial camera when both
are positive. Project launch tasks should own exact paths and subconfigs rather
than asking every author to reconstruct them.

## Screen orientation

<figure>
<img src="../../../assets/screenshots/mapper-particle-preview.png" alt="FOnline Mapper at 1280 by 800 showing the Workspace and Controls windows, the Particle Preview panel with Documentation.spk selected, deterministic seed and prewarm controls, and the live radiation particle centered on TutorialMap." loading="lazy">
<figcaption>Mapper capture from the minimal multiplayer example. Particle Preview selects the baked Documentation.spk resource, places it at the view center, and exposes deterministic scale, offset, seed, and prewarm controls beside the normal Workspace and Controls windows.</figcaption>
</figure>

The main viewport is the map. The menu bar and floating ImGui windows are tools
over that viewport; they are not serialized into the map. Window positions and
visibility are per-user tool settings. A restored layout may therefore differ
from the first launch. `Windows -> Settings -> Reset layout` returns tool
windows to their first-use positions without changing map data.

The normal work surfaces are:

| Surface | Purpose |
|---|---|
| **Map browser** | Filter every declared map, open it, and distinguish the current (`*`) and already loaded (`+`) entries. |
| **Controls** | Inspect the current map, mouse hex, FPS, tile layer, zoom, visibility, selection policy, roof preview, critter direction, item rotation, and the sprite-geometry layers. |
| **Workspace** | Filter and place item, tile, critter, and project-defined prototypes through tabs and subtabs. |
| **Content** | Inspect container contents, loaded maps, map creation/loading/saving, resize controls, and mapper messages. |
| **Inspector** | Edit the selected entity's typed properties, arrays, and structs; reset values to the prototype and optionally apply an edit to all selected peers. |
| **History** | Inspect and jump through the current map's undo/redo history. |
| **Console** | Run mapper commands and review command history. |

Map browser and Controls start visible in a fresh layout. Workspace remains
available from the **Windows** menu; Content uses `Shift+F7`. `F7` hides or
restores the entire ImGui interface so the map can be inspected or captured
without editor chrome. Because the menu bar is hidden too, `F7` is the only way
back from that mode. The Inspector appears with `F9` when an entity or container
item is selected.

## Menu reference

### File

| Command | Behavior |
|---|---|
| **Save current** (`Ctrl+S`) | Serialize the current map through its resolved source container. |
| **Reset changes** | Reload the current map from its last saved source state. |
| **Exit** | Request normal Mapper shutdown. |

A dirty current map adds a visible `*** Save ***` button at the right edge of
the menu bar. Treat that marker as unsaved authored state. Save intentionally;
do not assume process exit commits it.

### Windows

The menu opens Workspace, Content, Console, Critter animations, Animation
viewer, Particle viewer, Geometry viewer, Script call, Map browser, Controls,
History, particle backend tools, and Settings. Backend entries are conditional:

- **Particle preview** appears when at least one particle runtime backend is
  enabled.
- **SPARK particle editor** appears only with `FO_SPARK_PARTICLES`.
- Effekseer authoring remains in the external pinned Effekseer editor; Mapper
  previews its baked `.efk` output.

The focused standalone viewers are documented in
[Animation and Particle Viewers](animation-particle-viewers.md); its
[geometry review workflow](animation-particle-viewers.md#geometry-review-workflow)
covers the Geometry viewer window.

### Edit

Undo and redo show the current operation label when one exists. Select all,
clear selection, delete, copy, cut, and paste operate on mapper entities and
participate in map history. Copy/paste uses the Mapper's in-process entity
buffer, not an interchange format or the operating-system clipboard.

### View

Visibility toggles cover Items, Scenery, Walls, Critters, Tiles, Roof, and
Fast. Changing one rebuilds the current map so the result is immediate.
With `Axial grid selection` on, dragging selects every cell whose centre lies
inside or on the edges of the screen-aligned rectangle between the two cell
centres. A horizontal drag includes both ends of the row. With the option off,
the rectangle follows the map's X and Y coordinates. `Select entire entity`
controls whether selection expands from a visual component to its owning entity.

The four geometry entries (`Geometry box`, `Geometry footprint`, `Geometry
strips`, `Exploded strips`) switch the debug layers of
[sprite geometry items](#sprite-geometry-items). They are off at start and have
no hotkeys.

Visibility is an authoring aid. It does not remove content or prove runtime
visibility, blocking, lighting, or ownership.

When `Map.ScrollAxialArea` is nonzero, camera clamping keeps one complete map
hex inside each configured edge, so the boundary row itself is outside the
view. A zero rectangle leaves the whole map scrollable.

### Tools

| Command | Intended use |
|---|---|
| **Rebuild map** | Recreate current map presentation after relevant data or visibility changes. |
| **Mark blocked hexes** | Visualize blocked cells for authoring inspection. |
| **Reverse lights** | Run the mapper reverse-light command. |
| **Merge by command / Break by command** | Run project command handlers for item composition. |
| **Merge multihex items / Break multihex items** | Convert between compatible item sets and multihex meshes. Both read the footprint of each item at its `Dir`, so items with sprite geometry take part, and items that face different ways never merge. |

Merge and break are structural changes. Review selection, ownership, offsets,
blocking, and undo history before saving.

### System

System toggles fullscreen (`F11`), minimizes (`F12`), dumps texture atlases,
and controls edge scrolling for the active window mode. At start edge scrolling
follows `Mapper.FullscreenMouseScroll` and `Mapper.WindowedMouseScroll`. Atlas dumps are
diagnostic output; they are not authored resources.

## Open and inspect a map

1. Bake the current project resources.
2. Launch the project-owned Mapper task or executable.
3. Open **Map browser**, filter by declared map name, and select the map.
4. Confirm the map name in **Controls**.
5. Inspect size, work hex, fixed/outside behavior, and authored sections
   against [Map Format](../content/map-format.md).
6. Toggle one content class at a time when a dense map is hard to read.
7. Open **Content** to confirm loaded-map state and source destination before
   editing.

The Mapper may keep multiple maps loaded while showing one current map.
Current, loaded, and saved are separate states. Closing a tab or changing the
current map does not silently make another map's dirty state authoritative.

## Place and edit entities

Workspace tabs are driven by loaded prototypes and project script
customization. The stock modes include Item, Tile, Critter, Fast, Ignore,
Inventory, Messages, Maps, and ten custom slots.

1. Open Workspace from the **Windows** menu.
2. Choose a tab and subtab.
3. Filter by prototype name when the collection is large.
4. Select a prototype preview to enter placement mode.
5. Left-click a valid map hex to place it.
6. Right-click or press `Escape` to leave placement mode.
7. Select the new entity and press `F9` to inspect instance properties.
8. Save only after validating direction, offsets, ownership, blocking, and
   project-required fields.

An item prototype whose picture has sprite geometry can be placed facing a chosen
angle; see [placement direction](#placement-direction).

The Inspector shows the type, the id, the prototype and the properties that the
project's `Game.OnInspectorProperties` handler returns for the selected entity. It
parses values through the same property system used by mapper automation. It
supports scalar values, arrays, and registered structs. Invalid
text is not a partial edit. `PageUp` and `PageDown` move through property
rows; `Escape` first cancels the active property edit, then clears selection or
placement.

Use **Apply to all** only for a deliberately homogeneous selection. A property
with the same display name can still carry prototype-specific meaning in the
embedding project.

For a dynamic item, Inspector also marks stored unsynchronized Common configuration as read-only. This includes constant project properties without Persistent. Use a prototype variant for permanent differences; the named text API rejects invalid overrides before changing any selected sibling or dirty/history state. Repeating a value equal to the prototype is accepted without making the map dirty. Loading, creating, copying and saving items enforce the same rule, and MapBaker checks source files independently. Automatic multihex coalescing is restricted to static items.

## Sprite geometry items

A picture with baked [sprite geometry](../../explanation/content-pipeline/baking.md#sprite-geometry-index)
(`GeometryBox` and `[DirAngle N]` in its `.fofrm`) gives an item a facing and a footprint
that depend on `Dir`. The Mapper needs the same `SpriteGeometry` index as the
client, from the same bake. Rotation and placement direction apply only to items
whose picture has geometry with more than one angle; the layers and the inspector
rows also describe a single-angle picture. Footprint and distance rules are in
[maps and movement](../../explanation/maps-and-movement.md#item-direction-and-footprint),
and the strips that draw such an item are in
[the rendering guide](../../explanation/rendering/index.md#strips-of-items-with-sprite-geometry).
An item whose picture has no geometry is a complete route of its own, with one
prototype per facing and a manual `MultihexLines` footprint: it is placed from the
palette by its prototype, has no rotation or geometry layers, and is checked with
**Mark blocked hexes**.
[Choose How to Build Map Items](../../explanation/content-pipeline/choosing-item-presentation.md)
compares the two routes.

### Rotation

`R` and `Shift+R` step every selected item that has geometry to the next and the
previous baked angle, wrapping around. Each item steps through its own angle
list from the angle that serves its current `Dir`, and the new `Dir` is that
angle. The **Rotate** button in Controls does the same through the same handler
and has the same availability: it steps forward, or backward when `Shift` is
held, and it is disabled when nothing can rotate. Its tooltip reads `Rotate
selected items, or the placement direction in placement mode (R / Shift+R)`. The
keys need no modifier except `Shift`, and they are ignored while a text field or
the console has focus.

- Only the selected items turn. A same-sibling neighbour is not touched, unlike
  an Inspector edit with **Apply to all**. A merged multihex mesh is one item, so
  it turns as a whole only when it is selected as a whole: with `Select entire
  entity` off, a click first breaks the clicked part out of the mesh and selects
  only that part. A click on a strip of an item counts as a click on the item's
  own hex, whichever hex that strip sorts by.
- Items built without geometry, whose facing is chosen by their prototype, and
  items whose picture has a single angle are skipped. Tiles are skipped too, as in placement mode, even when their picture
  has several angles. The keys and the button stay idle when nothing else is
  selected.
- One keypress is one history entry, `Rotate items`. Undo and redo replay
  exactly the items it turned, by id. The map becomes dirty, and the saved map
  holds the new `Dir` as `Dir = <degrees>`.
- The sprite angle, its screen shift and the footprint refresh at once. Editing
  `Dir` or `PicMap` in the Inspector refreshes them in the same way.

### Placement direction

While a prototype is armed for placement, `R`, `Shift+R` and the Rotate button
step the placement direction through the angles of the prototype's picture
instead of the selection. The cursor preview shows that angle with its screen
shift, and the click creates the item with that `Dir`, so undoing the creation
removes the item. A direction equal to the prototype's own is not stored as an
override. Tiles ignore the placement direction, and a prototype without
geometry, or with a picture of a single angle, leaves the keys idle.

The placement direction starts again from the prototype's own `Dir` whenever
the chosen prototype, the Workspace tab or subtab, or the current map changes.
The Workspace list always previews the prototype's own angle.

### Geometry layers

Four independent layers draw over the map, between the map and the interface:

| Layer | Draws |
|---|---|
| `Geometry box` | The 12 edges of the box at the item's angle (plus the box yaw) and elevation, a translucent floor, and a cross at the base centre. |
| `Geometry footprint` | The main hex outline and, with the percentage of each hex the box base covers, the hexes of the footprint (green), hexes the base touches that the footprint does not occupy (orange). Any hex other than the main one that lies outside the map is red, whether the footprint claims it or the base only touches it; the footprint itself skips such hexes. |
| `Geometry strips` | A vertical line at every strip cut, a line from each strip to the centre of its hex, and a label `#N` with the strip's draw-order number counted from zero. The strips take six colours in turn by strip index (blue, pink, green, yellow, violet, cyan), so the seventh strip reuses the first colour; a strip's cut line and hex link share its colour. Items that are not cut into strips show nothing: tiles, flattened items, and items whose sprite cannot be drawn in regions, such as particles drawn directly in the scene. |
| `Exploded strips` | Selected items only: every strip drawn again, shifted right by its index times 8 screen pixels, so the cuts show as gaps. |

The layers show the selected items, or every visible geometry item when nothing
is selected. The percentage is always the coverage of the box base, while the
occupied hexes follow the footprint the mechanics use, including a manual
item `MultihexLines` footprint. A hex the base touches below the baked
`Baking.FootprintCoverage` threshold stays orange. A touched hex whose coverage
rounds to zero shows `<1%`, and a footprint hex the base does not reach at all,
such as one a manual footprint claims, shows `0%`.

`Game.SaveMapperScreenshot` contains the layer lines, the floor and the exploded
strips, which the Mapper draws before the script interface. The percentage and
strip labels are ImGui text and belong to the application-level composition
that the method excludes.

### Inspector and warnings

The Inspector of a selected item with geometry adds rows after `ProtoId`:
`Angles` (the baked angles), `Set angle` (the `Dir`), `Effective angle` (the
baked angle that serves it), `Footprint source` (`Box`, or `Manual
MultihexLines` for a manual footprint), `Shift` (the ground and screen shift of the angle) and, only for a
box turned by a non-zero yaw, `Box yaw` (the yaw in degrees). A `Geometry
viewer` row below them has the **Open in Geometry Viewer** button of the
[Geometry viewer](#geometry-viewer) section.

Two situations raise a warning, shown as an orange `Warning` row and reported
when the item is selected:

- the item has a manual `MultihexLines` footprint, which replaces the footprint
  of the box, so the mechanics ignore the box while the strips still follow
  it;
- the sprite extends beyond the projection of the box by more than 25 percent of
  the projection's width horizontally, or of its height vertically. The sprite
  rectangle is its trimmed view rectangle when the sprite has one, so
  transparent padding does not count.

A single selected item reports each warning as a console line. Items selected
together by a rectangle, `Select all`, paste or `Game.SelectEntities` form one
batch: it prints a single summary line with the count and the first item only
when more than one item has warnings. When just one item of the batch has
warnings, it prints that item's own lines like a single selection, and a batch
without warnings prints nothing.

### Palette angle preview

With an item prototype that has geometry active in Workspace, a strip above the
prototype list shows every angle of its picture in a fixed 128 by 112 pixel
cell with the enabled layers, without placing anything. Large pictures can be
clipped by the cell, and the strip scrolls horizontally.

### Geometry viewer

The Geometry viewer window (**Windows -> Geometry viewer**) lists every picture
and item prototype with geometry and lets a box or coverage threshold be tried
on without writing anything. The Mapper hands a selection over with the
**Open in Geometry Viewer** button, which shows the window:

- In Workspace, the button sits above the angle preview of the active item
  prototype with geometry and opens the prototype at the direction it would be
  placed at: the placement direction, or the prototype's own `Dir` for a tile.
- In the Inspector, the `Geometry viewer` row of a selected item with geometry
  opens the item's prototype at the item's `Dir`. An item with a `PicMap` of its
  own is shown with that picture and the rules of its prototype.

The hand-over only selects in the viewer; it edits no map, palette, or history.
The viewer works per prototype, so the `MultihexLines` and `Offset` that a single
map item carries instead of its prototype's are not shown there; the Inspector
rows above describe the item.
Controls, try-on, and the GeometryBox line are in the
[geometry review workflow](animation-particle-viewers.md#geometry-review-workflow).

### Limits

- `MultihexMesh` hexes are not reflected in the footprint layer or in
  `Footprint source`: both show the footprint of the item's own hex only.
- The percentage and strip labels are ImGui text, which the application draws
  after the script interface, so they appear over it, while the lines and the
  floor are drawn under it.
- Rectangle selection tests hexes, as it always did: an item is selected when
  any hex of its footprint is in the rectangle, whatever its strips. The
  selection outline that project scripts draw with `Map.DrawEntitySprite` is the
  whole sprite, not its strips.

## Selection, movement, and clipboard

Left-click selects or places according to the current mode. Drag selection and
movement are committed as history entries when the interaction finishes.
Right-drag pans the map and preserves inertial motion; a right click without a
pan cancels placement or selection context. Arrow keys scroll.

Middle-click invokes the current context action: it can rotate selected
critters or the particle preview direction, and returns zoom to `1.0`.
Use Controls when direction or current zoom must be explicit.

Copy, cut, and paste preserve mapper entity data in an internal buffer.
After pasting:

- confirm the destination hex and offsets;
- inspect placement IDs and ownership;
- verify multihex and blocking behavior;
- check references that may not be valid outside the source map;
- review the resulting history entry before save.

For serialized placement identity and section ownership, use
[Map Format](../content/map-format.md).

## Keyboard reference

Hotkeys are suppressed while an ImGui text field is active.

| Key | Action |
|---|---|
| `F1` .. `F6` | Toggle Items, Scenery, Walls, Critters, Tiles, and Fast visibility. |
| `F7` / `Shift+F7` | Hide or restore the complete ImGui interface / toggle Content. |
| `F8` | Toggle edge scrolling for the current fullscreen/windowed mode. |
| `F9` | Open Inspector for selection, or clear selection when Inspector is visible. |
| `F10` | Toggle the mapper hex overlay. |
| `F11` / `F12` | Toggle fullscreen / minimize. |
| `Shift+F11` | Dump texture atlases. |
| `Shift+0` .. `Shift+4` | Choose tile layer 0 through 4. |
| `Tab` / `Shift+Tab` | Toggle axial-grid selection / whole-entity selection. |
| `R` / `Shift+R` | Rotate selected geometry items to the next / previous angle, or step the placement direction in placement mode. |
| `Delete` | Delete selected entities. |
| `Escape` | Cancel property edit, clear selection, or leave placement mode. |
| `Ctrl+Z` / `Ctrl+Y` | Undo / redo. |
| `Ctrl+A` | Select all. |
| `Ctrl+C` / `Ctrl+X` / `Ctrl+V` | Copy / cut / paste. |
| `Ctrl+S` | Save current map. |
| `Ctrl+D` | Toggle camera scroll checking for the current map. Keep it enabled during normal interactive work; disable it deliberately for overscan inspection. |
| `Ctrl+B` | Mark blocked hexes, equivalent to **Tools -> Mark blocked hexes**. |
| `~` | Toggle Console. |
| Arrow keys | Scroll the current map. |

## Undo, reset, and save discipline

History is per current map and bounded; it is not a source-control replacement.
Use it for local authoring operations, then review the serialized diff.

1. Confirm the map name and source file. Keep a recoverable copy. A file declaring only one map is [rewritten in full](../content/map-format.md#mapper-round-trip).
2. Check the dirty marker and recent History entries. Review placement IDs, including those referenced by inventory children.
3. Rebuild the map if visibility or composition changed. Save with `Ctrl+S`.
4. Inspect the text diff for unexpected changes to siblings, ownership and IDs. Reopen the map, run project validation and rebake.
5. Create a fresh location in the game. In the runtime scene, compare the placement, visibility and [blocking](../../explanation/maps-and-movement.md#blocking-model) with what you saw in Mapper. If static item IDs changed, check an existing save too.

**Reset changes** discards the current map's unsaved edits and restores the
source version. Source control remains the recovery path after a saved mistake.

## Settings and layout recovery

Settings lists the current resolution, fullscreen state, popular resolutions,
and **Reset layout**. A resolution chosen here lasts until the Mapper closes;
`Window.Width` and `Window.Height` set the size at start. Window layout is stored separately from baked resources:
the registry under `HKCU\Software\FOnline\Mapper` on Windows and the
per-application user-data store on other platforms.

Reset layout when windows are off-screen after a monitor or DPI change. Do not
delete resource caches or rebake merely to repair an ImGui layout.

## Particle and viewer windows

Use Particle Preview for map-context placement, deterministic seed/prewarm,
scale, offsets, restart, and removal. Use Particle Viewer for isolated
playback and viewport diagnostics. Use the SPARK editor only on authored
`.spark` sources. The complete choice and validation workflow is in
[Particle Authoring Tools](particle-authoring.md). Use Geometry viewer for the
box, angles, footprint, and strips of a picture or an item prototype, and for
trying another box on (see [Geometry viewer](#geometry-viewer)).

## Screenshot and automation contract

The mapper script API exposes one screenshot method:

| Method | Frame contents | Completion |
|---|---|---|
| `Game.SaveMapperScreenshot(path)` | Current map render target and mapper script interface drawing; excludes the later application-level ImGui composition. | Synchronous PNG write. |

The sprite-geometry layers appear in this capture, except their text labels.
There is no Engine script method for full-window UI capture. The minimal
multiplayer example provides a reproducible visible profile; after its windows
settle, capture the application window with a platform screenshot tool:

```powershell
cmake --build Build\windows --config Release --target ForceBakeResources FOMM_Mapper
Build\windows\Binaries\Mapper-Windows-win64\FOMM_Mapper.exe `
  -ApplyConfig FOnlineMinimalMultiplayer.fomain `
  -ApplySubConfig MapperDocumentationCapture
```

The profile opens `TutorialMap`, starts `Documentation.spk` with a fixed seed,
and fixes the viewport at `1280x800`. The checked-in PNG and complete source
hashes are recorded in
[generated/screenshots.json](https://fonline.ru/Docs/generated/screenshots.json).

Use `Window.Hidden = True` for off-screen map rendering, but not
`Render.NullRenderer`: a null renderer cannot produce a visual frame.

## Failure diagnosis

| Symptom | Check |
|---|---|
| Map is absent from Map browser | Prototype input roots, `Baking.ProtoFileExtensions`, declared `[ProtoMap]` name, and bake/config selection. |
| Prototype is absent from Workspace | Resource pack inclusion, prototype bake, collection name, and project tab scripts. |
| Map renders black | Whether the map is intentionally empty, current zoom/hex, missing tiles/images/effects, and renderer log. |
| Edit appears but cannot save | Source path resolution, read-only files, multi-map container ownership, and mapper messages. |
| Inspector rejects a value | Generated property type, enum spelling, array/struct syntax, nullability, and prototype constraints. |
| Particle source is listed but preview is not | Enabled backend, baked `.spk`/`.efk`, referenced effect/texture, bounds, seed/prewarm, and log exceptions. |
| Windows are missing or off-screen | Open Windows menu, then use Settings -> Reset layout. |
| UI screenshot contains only the map | `SaveMapperScreenshot` is map-only; capture the visible application window with a platform screenshot tool. |

Treat `ScriptException`, `VerificationException`, assertion/fatal lines,
missing resource logs, failed saves, and invalid map declarations as failures.
Do not publish a screenshot or map because the process merely returned zero.

## Project-owned completion gate

An embedding project should add:

- a documented launch task and representative map;
- project tab/filter conventions;
- property and placement rules;
- content and map validators;
- a clean bake;
- runtime scene acceptance on supported renderers;
- screenshot provenance when project docs show concrete assets;
- an update rule that reviews this manual and [Mapper Tools](mapper.md)
  whenever its Engine pin changes.

The interactive Mapper is an authoring surface. The serialized source, project
tests, and runtime behavior remain the authority.
