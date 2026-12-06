---
layout: default
title: Animation and Particle Viewers
locale: en
document_id: viewer-tools
permalink: /Docs/en/how-to/tools/animation-particle-viewers.html
---

# Animation and Particle Viewers

> Engine-owned documentation for the focused AnimationViewer, ParticleViewer,
> and GeometryViewer tools. Project asset catalogs, visual acceptance criteria,
> build presets, package composition, and retained review captures belong to
> the embedding game project.

## Purpose

Use the focused viewers to inspect one critter, one baked particle effect, or
the sprite geometry of one picture or item prototype without starting a server,
entering a map, or navigating the gameplay client. All tools use the same
client-side prototype, resource, sprite, model, effect, font, and renderer
services as the game, but drive a minimal viewer-only frame loop.

The viewers answer focused content questions:

| Question | Tool |
|---|---|
| Which animation pairs does this critter expose, and do its scale, facing, root, frame, hierarchy, and attachments look correct? | AnimationViewer |
| Does this baked particle load through the selected runtime, and how do seed, prewarm, direction, scale, frame, and direct-scene drawing affect it? | ParticleViewer |
| Which hexes, strips, and warnings do the `Box` and angles of this picture or item prototype produce, and what would another box or coverage threshold change? | GeometryViewer |
| Is the asset placed at the correct map depth and position? | Mapper |
| Does the asset behave correctly with gameplay timing, attachments, visibility, networking, and load? | A representative client scene |

For a focused inspection request, make the decision in this order:

1. Select AnimationViewer for critter clips, `1.00x` scale, `Angle`, `Root`,
   one-shot versus `Loop`, hierarchy, layers, and attachments. Select
   ParticleViewer for a baked particle identity, backend, `Seed`, `Prewarm`,
   `Direction`, scale, frame, and direct-scene route. Select GeometryViewer for
   the box, angles, footprint hexes, strips, and warnings of a `.fofrm` picture
   or an item prototype, and for a box or coverage try-on.
2. Record exact Engine/project revisions, configuration, prototype or resource,
   renderer, controls, and logs. For particles, pin `Seed`, `Prewarm`, and
   `Direction`, use `Replay` after a change, and compare atlas/frame drawing
   with `Draw in scene`.
3. Treat a process-start smoke and focused-viewer pixels as focused evidence
   only. Continue through Mapper for placement/depth/composition and a
   representative client scene for timing, attachments, visibility,
   networking, renderer behavior, and load.
4. Retain each layer's captures and provenance separately; one viewer screenshot
   cannot promote an asset to production-ready.

When a launch command is needed, copy the complete platform block from
[Build and launch](#build-and-launch), including its working-directory change
and the exact `--config` spelling. Do not synthesize a shorter cross-platform
path from a project target name.

The focused viewers are inspection tools, not authoring editors. Mapper edits
maps and SPARK sources. The external Effekseer Editor edits `.efkproj`
sources. The current Engine has no generic Editor application and no
AssetExplorer application or `Source/Tools/AssetExplorer.*` implementation.

## Production review contract

A production asset passes through distinct evidence layers. Do not collapse
them into one viewer screenshot:

1. validate authored source and bake output with the owning format tools;
2. use the focused viewer to isolate identity, animation or seed, facing,
   scale, bounds, hierarchy, and render-route defects;
3. use Mapper to prove map placement, depth, and composition;
4. use a representative client scene to prove gameplay timing, attachment
   ownership, visibility, networking, renderer behavior, and load;
5. retain the exact revisions, configuration, controls, logs, and captures
   needed to reproduce the accepted case.

A process-start smoke proves only that startup reached the frame loop. An empty
MinimalMultiplayer window proves the target and asset-free path, not content
quality. A focused viewer capture proves only the isolated state visible in
that capture. State these evidence limits in reviews and automation reports.

Projects should expose stable build and launch tasks for every viewer and put
the binaries only in a developer package that already supplies compatible
resources. Pin the project to an exact Engine revision, rebuild or rebake after
that pin changes, and repeat every affected layer. Last Frontier follows this
shape with project-named viewer targets, VS Code launch tasks, a developer-only
package, model review in `CharacterGenerator.md`, and particle acceptance in
`Particles.md`. Those project names, assets, and policies are examples rather
than Engine contracts. FOnline TLA currently supplies no equivalent focused
viewer workflow and is not normative evidence for these tools.

## Source paths inspected

- `Source/Tools/AnimationViewer.h`
- `Source/Tools/AnimationViewer.cpp`
- `Source/Tools/ParticleViewer.h`
- `Source/Tools/ParticleViewer.cpp`
- `Source/Tools/GeometryViewer.h`
- `Source/Tools/GeometryViewer.cpp`
- `Source/Tools/Mapper.h`
- `Source/Tools/Mapper.cpp`
- `Source/Client/SpriteGeometryOverlay.h`
- `Source/Client/SpriteGeometryOverlay.cpp`
- `Source/Applications/AnimationViewerApp.cpp`
- `Source/Applications/ParticleViewerApp.cpp`
- `Source/Applications/GeometryViewerApp.cpp`
- `Source/Common/SettingsStorage.h`
- `Source/Common/SettingsStorage.cpp`
- `Source/Client/ResourceManager.cpp`
- `Source/Client/CritterFramesCache.cpp`
- `Source/Client/ParticleSprites.h`
- `Source/Client/ParticleSprites.cpp`
- `BuildTools/cmake/stages/Init.cmake`
- `BuildTools/cmake/stages/EngineSources.cmake`
- `BuildTools/cmake/stages/CoreLibs.cmake`
- `BuildTools/cmake/stages/Applications.cmake`
- `BuildTools/cmake/ProjectInterface.json`
- `BuildTools/PackageInterface.json`
- `Examples/MinimalMultiplayer/CMakeLists.txt`
- `Examples/MinimalMultiplayer/CMakePresets.json`
- `Examples/MinimalMultiplayer/FOnlineMinimalMultiplayer.fomain`

## Application and ownership boundary

`FO_BUILD_MAPPER=ON` creates four project-named applications:

- `<DevName>_Mapper`;
- `<DevName>_AnimationViewer`;
- `<DevName>_ParticleViewer`;
- `<DevName>_GeometryViewer`.

The viewer targets link `AppFrontend`, their focused viewer library,
`ClientLib`, and `BakerLib`. They do not run Mapper, a server connection,
login, maps, or `ClientEngine::MainLoop()`. Their application hosts construct
a `ClientEngine`, advance time and render managers, draw one full-viewport
ImGui tool, and save per-user viewer settings during shutdown.

The applications intentionally do not call the gameplay
`ClientStartupSettingsHook`: there is no account, network session, embedded
client index, or gameplay startup policy to customize.

For an unpackaged development build, each viewer mounts a `BakerDataSource`
from the applied project configuration. It can therefore consume the same
authored and on-demand-baked sources as the project. For a packaged process,
it mounts the configured client and Mapper resource entries.

The reusable package interface exposes `AnimationViewer`, `ParticleViewer`,
and `GeometryViewer` only as native Windows/Linux targets. All require `NoRes`:
the package contains the tool binary, not a second copy of game resources.
An embedding project must place the tool beside compatible configured data
sources or include it in a developer bundle that already owns those
resources.

## Build and launch

The Engine-owned MinimalMultiplayer project provides concrete target and
output names. Enable the Mapper target family while configuring.

On Windows:

```powershell
Set-Location Examples\MinimalMultiplayer
cmake --preset windows -DFO_BUILD_MAPPER=ON
cmake --build Build\windows --config RelWithDebInfo --target BakeResources FOMM_AnimationViewer FOMM_ParticleViewer FOMM_GeometryViewer
```

Launch from the generated working directory so relative data-source and
baking paths resolve against `FO_OUTPUT_PATH`:

```powershell
Set-Location Build\windows
.\Binaries\AnimationViewer-Windows-win64\FOMM_AnimationViewer.exe -ApplyConfig ..\..\FOnlineMinimalMultiplayer.fomain
```

Or launch the particle viewer:

```powershell
Set-Location Build\windows
.\Binaries\ParticleViewer-Windows-win64\FOMM_ParticleViewer.exe -ApplyConfig ..\..\FOnlineMinimalMultiplayer.fomain
```

Or launch the geometry viewer:

```powershell
Set-Location Build\windows
.\Binaries\GeometryViewer-Windows-win64\FOMM_GeometryViewer.exe -ApplyConfig ..\..\FOnlineMinimalMultiplayer.fomain
```

On Linux:

```bash
cd Examples/MinimalMultiplayer
cmake --preset linux -DFO_BUILD_MAPPER=ON
cmake --build Build/linux --config RelWithDebInfo --target BakeResources FOMM_AnimationViewer FOMM_ParticleViewer FOMM_GeometryViewer
cd Build/linux
./Binaries/AnimationViewer-Linux-x64/FOMM_AnimationViewer -ApplyConfig ../../FOnlineMinimalMultiplayer.fomain
```

Use `Binaries/ParticleViewer-Linux-x64/FOMM_ParticleViewer` or
`Binaries/GeometryViewer-Linux-x64/FOMM_GeometryViewer` for the other
viewers. In an embedding project, replace `FOMM` with `FO_DEV_NAME` and use
that project's preset, output directory, main config, enabled content
features, and platform architecture.

MinimalMultiplayer deliberately contains no project-owned image, model, or
particle assets, and both particle backends are disabled there. It proves the
target, application startup, config, renderer, and asset-free empty-state
paths. A meaningful visual review requires a content-bearing project:

- AnimationViewer needs at least one `ProtoCritter` with a loadable
  `ModelName`; 3D review also requires `FO_ENABLE_3D`.
- ParticleViewer needs `FO_SPARK_PARTICLES` and/or
  `FO_EFFEKSEER_PARTICLES`, an authored source included in a particle-baked
  resource pack, and the resulting `.spk` or `.efk`.
- GeometryViewer needs at least one `.fofrm` with `Box` and `[Angle N]`
  sections in a resource pack whose `Bakers` list has `SpriteGeometry`, so
  that the baked `SpriteGeometry` index exists.

## Animation review workflow

AnimationViewer lays out a critter filter/list, a fixed 512 by 512 preview,
an animation list, and the 3D model hierarchy.

1. Bake current prototypes, images, models, and scripts before review.
2. Filter by prototype ID and select the exact `ProtoCritter`.
3. Confirm the displayed model path is the intended `ModelName` and that no
   load error appears.
4. Set `Zoom` to `1.00x` for the in-game scale check. Other zoom values are
   inspection aids.
5. Rotate through the required facings with `Angle` or held left-button
   horizontal drag. A 2D critter snaps to its directional frames; a 3D model
   turns continuously.
6. Select `Idle`, then each required state/action pair. Disable `Loop` to
   prove a one-shot finishes and returns to idle. The animation list has a
   `Sort by name` toggle (rows ordered by the displayed `state / action`
   label, kept across runs) and a `Search` field that narrows the rows by a
   case-insensitive part of the label.
7. Enable `Root`, `Name level`, `Draw rect`, and `View rect` as needed to
   inspect anchors and authored bounds.
8. For a 3D model, compare atlas-backed sprite rendering with `Direct draw`,
   then inspect the hierarchy. Tick relevant bones and attachments to project
   their markers into the preview: a cross at the point and three arrows from it,
   the local X (red), Y (green) and Z (blue) axes, so the tilt of a bone and the
   direction an attached effect emits along (its local Y) can be checked against
   the model. A bone that only an attached model has, such as the smoke bone of a
   stove outfit, is listed under `Bones of attached models` with its attachments.
9. Compare the accepted asset in a representative client scene at the same
   facing, scale, layer state, and animation.

The left button rotates, the right button pans, and the wheel zooms while the
pointer is over the preview. Zoom is clamped from `0.25x` through `8.00x`.
Selecting another critter resets pan, active animation, and hierarchy markers.

### Animation discovery

For 3D models, the viewer lists the exact `(CritterStateAnim,
CritterActionAnim)` pairs reported by `ModelInformation`. For 2D critters,
there is no authored clip table, so the viewer probes the resource manager for
resolvable state/action frame sets at the current direction.

Model visual layers are project-defined. The viewer reads
`Render.ModelLayerProperties` entries in `<PropertyName>=<LayerIndex>` form
and supplies the selected prototype's property values to 3D animation
playback. Missing or disabled properties are ignored; malformed mappings are
written to the application log.

`Direct draw` affects 3D models only:

- off renders the normal cached atlas sprite and magnifies its pixels;
- on draws geometry directly into the preview and applies zoom as model
  scale.

The atlas path blends the magnified frame with its own alpha, exactly as the
game blends the cached sprite over the map. The direct path renders into a
preview target that the window blends once more, so its translucent pixels —
the shadow, particles — look lighter than in the game; judge opacity by the
atlas path or in a client scene.

The direct path is useful for geometry inspection, but the atlas path remains
the closer representation of ordinary cached gameplay drawing.

## Particle review workflow

ParticleViewer lists the baked extensions advertised by the active
`ParticleSpriteFactory`. With SPARK enabled this normally includes `.spk`;
with Effekseer enabled it normally includes `.efk`. Authored `.spark` and
`.efkproj` sources are not runtime viewer entries.

1. Enable the intended particle backend, bake the source and its
   dependencies, then launch the viewer against that exact output.
2. Filter by baked resource path and select the effect. A failed load remains
   visible in the window and is written to the application log.
3. Set a fixed `Seed`, disable `Loop`, and press `Replay` repeatedly. The same
   build, backend, asset, seed, direction, and update sequence should produce
   the same review case.
4. Compare `Prewarm` off and on. Off exposes startup emission; on advances the
   system before the first displayed frame.
5. Rotate with `Direction` or held left-button drag. This reproduces the
   facing that a critter attachment can pass to the effect.
6. Pan with held right-button drag and zoom with the wheel. Panning rebases
   world-space particles so the review behaves like a moving emitter rather
   than sliding an unchanged bitmap.
7. Enable `Root`, `Draw rect`, and `Show wireframe` to inspect the ground
   anchor, atlas frame, and particle quads.
8. Compare the authored `Draw in scene` route with the alternate route. This
   checkbox changes only the live preview object; it does not edit or save the
   source.
9. Validate the accepted effect in Mapper for placement/depth, then in a
   representative client scene for gameplay timing, attachment lifetime,
   visibility, renderer behavior, and performance.

`New seed` increments the current seed and immediately restarts the effect.
`Replay` restarts with the current seed. `Loop` restarts a finite effect after
it stops. Zoom is clamped from `0.25x` through `8.00x`.

### Atlas and direct-scene interpretation

An atlas effect rasterizes into its authored sprite frame at scale `1.0`; the
viewer magnifies that frame. A direct-scene effect draws real particle
geometry into the preview and applies viewer zoom to the particle system.
Direct drawing can reveal quads or trails outside the atlas frame, while the
atlas route exposes clipping and actual cached-pixel behavior.

Do not interpret the viewer's isolated transparent preview as proof of
distortion, blending, depth, fog, lighting, or overlap against a real map.
Those need the Mapper and client scene checks.

## Geometry review workflow

GeometryViewer shows what the `Box` and `[Angle N]` sections of a `.fofrm`
([object geometry](../content/image-format.md#object-geometry-and-angles)) and
the `SpriteGeometry` baker make of a picture, and what the game makes of an item
prototype whose `PicMap` has such a picture. It reads the baked
[sprite geometry index](../../explanation/content-pipeline/baking.md#sprite-geometry-index)
that the client and Mapper read, so bake the pack with the `SpriteGeometry`
baker first. The window has three columns: the list, the view, and the panel.
The Mapper hosts the same window under `Windows -> Geometry viewer`.
The viewer lists the pictures that have geometry and the prototypes that use
them. An item built without geometry, with a plain picture per facing and a
manual `MultihexLines` footprint, is a complete route of its own and is reviewed
in the Mapper instead; see
[Choose How to Build Map Items](../../explanation/content-pipeline/choosing-item-presentation.md).

1. Open the list tab. **Pictures** lists every picture with geometry by
   resource path, sorted by name; the directory that all listed names share is
   shown once above the list, the names below it are relative to it, and a
   tooltip gives the full path. **Prototypes** lists the item prototypes whose
   `PicMap` has geometry. `Filter` matches the picture name and, on
   Prototypes, the prototype name. The splitter beside the list resizes it.
2. Select an entry. A picture opens at its smallest angle; a prototype opens at
   its own `Dir`.
3. Turn the item. `Angle` buttons, a row of the angle list, or the held left
   button dragging horizontally (one step per 48 pixels) step through the
   authored angles only, wrapping around.
4. Read the panel: the info rows (`Angles`, `Set angle`, `Effective angle`,
   `Footprint source`, `Shift`, and `Box yaw` for a turned box), the warnings,
   and the angle list with the hexes, strips, and screen shift of every angle.
5. Compare the accepted case with the Mapper and a client scene, as the
   production review contract requires.

### Prototype view

The **Pictures** tab shows a picture as the baker made it. The **Prototypes** tab
applies what the game applies to an item of that prototype, and the panel adds
its rows and warnings:

- the prototype `Dir` chooses the angle nearest to it, as for a placed item
  (`Set angle` against `Effective angle`);
- the prototype `Offset` moves the sprite and enters the sprite-overflow
  warning;
- a manual prototype `MultihexLines` footprint replaces the footprint of the box
  (`Footprint source` reads `MultihexLines override`) and raises a warning,
  because the mechanics then ignore the box while the strips still follow it.
  The tools name this route a `MultihexLines` override in their labels and
  warning;
- the strip rule: a tile and a flattened item are not cut into strips, which
  the `Strips` row names (`Whole (tile)`, `Whole (flattened)`,
  `Cut into N strips`, `Whole (single strip)`), and the strips layers follow it.

A sprite that extends beyond the box projection by more than 25 percent of its
width or height raises the same warning as in the Mapper Inspector.

### View, layers, and hexes

The view is a fixed 640 by 520 pixel render target with the hex grid around the
main hex. The right button pans, the wheel zooms, and `Zoom` is clamped from
`0.25x` through `8.00x`. Selecting an entry, and `Reset view`, fit the box, the
sprite, and the footprint of the shown angle to the view with a margin, clamped
to those limits. A zoom or pan set by hand stays until the next selection. The
zoom is saved with the settings, and the next launch restores it with the last
selection, centred on the shown geometry.

The layers are the Mapper geometry layers, built by the same code
(`SpriteGeometryOverlay`, see [geometry layers](mapper-interactive.md#geometry-layers)):
`Box`, `Footprint` with the percentage of each hex the box base covers,
`Strips`, `Exploded strips`, and `Grid`. They are toggled with the checkboxes
above the view and are saved.

A click on the view (a press that moves less than 4 pixels) picks the hex under
the cursor and outlines it. The line under the view gives its coverage in
percent and whether it is in the footprint, added to it, removed from it, or
outside it.

### Try-on

`Enable try-on` opens the typed inputs `Width`, `Depth`, `Height`, `Yaw`, and
`Coverage %`, which start from the baked values of the selected picture.
Changing one recomputes every angle at once with the baker algorithm
(`SpriteGeometryHelper::ComputeAngle` for the typed box and the coverage
percent) and shows the result in the view and the panel. Nothing is written to a
file and nothing is baked.

- The box follows the fofrm parser rules: positive finite sizes (at most 512
  units in the viewer), a finite yaw normalized into `0` up to but excluding
  `360` (`-30` becomes `330`), and a coverage of `1` through `100`. A rejected
  input, or a footprint the baker would reject as not connected, shows its
  message in red, and the view falls back to the baked angles.
- The diff against the baked footprint is shown for the shown angle in the view
  (blue outlines for hexes the try-on adds, crossed pink ones for hexes it
  removes), as `+n -n` beside every angle of the list, and as the added and
  removed hexes with the strip counts before and after in the try-on section.
- For a prototype with a manual `MultihexLines` footprint the effective footprint
  is that footprint, so the footprint diff is empty and a note says that the try-on
  changes only the picture-level geometry: the box layer, the coverage
  percentages, and the strip counts.
- The `Box = Width Depth Height [Yaw]` line is printed as the parser reads it:
  rounded to four decimals, with the yaw omitted when it is `0`. `Copy Box line`
  puts it on the clipboard and is disabled while the input is invalid.
- The coverage threshold is the global `Baking.FootprintCoverage` setting and is
  not part of the Box line: to keep a result, put the line into the `.fofrm`,
  set the setting, and rebake.
- `Reset to baked` restores the baked values, and selecting another picture
  starts from its own baked values.

### Figure

The **Figure** checkbox above the view (and `Show figure` in the panel) stands a
real critter on a hex of the grid, to check how it overlaps the item sprite in the
game. It draws only the order of the game, not the transparency egg. The figure
is hidden by default and its state is saved.

- **Critter.** The panel combo lists every critter prototype with a filter box;
  `(silhouette)` stands for none. The preview is loaded as the Animation Viewer
  loads it (`CritterPreviewSprite::LoadIdle`): the model dressed through
  `Render.ModelLayerProperties`, the idle pair `Animation.PreviewStateAnim` /
  `Animation.PreviewActionAnim`, facing the chosen direction, with its sprite
  offset, so the feet stand on the hex centre as in the game. A critter without
  a model or without loadable art, and the empty choice, is drawn as a
  silhouette of a typical critter height, with a line on the ground toward its
  facing.
- **Facing.** The `Facing` buttons (`NE`, `E`, `SE`, `SW`, `W`, `NW`) turn the
  figure. The default is `SW`, facing the viewer.
- **Dragging.** The left button pressed on the figure takes it, and it follows
  the mouse while the button is held and stays where it is released; a press
  anywhere else keeps turning the item and picking a hex. The figure is taken by
  the hit test of its drawn sprite, the one the game picks a critter with (the
  silhouette by its shape), so a point beside it or under an item sprite drawn
  over the figure does not take it, and the hand cursor shows what a press takes.
  The grabbed point stays under the cursor.
- **Offset inside the hex.** Like a critter, the figure keeps a pixel offset from
  the centre of its hex, and dragging changes the offset first. When the offset
  passes the border of the hex (half a hex step: 16 pixels across and 8 up or
  down at the default hex size) the figure moves to the neighbouring hex and the
  offset keeps the remainder, by `GeometryHelper::NormalizeHexOffset`, the rule
  the client applies to a critter. The panel shows `Hex (x, y), offset (ox, oy)`;
  the footprint mark and the draw order follow the hex only, as for a critter.
  A drag does not leave the grid, and the figure stays at the last place on it.
- **Keys and buttons.** The `Move` buttons and the keys `Q` `E` `A` `D` `Z` `C`
  (north-west, north-east, west, east, south-west, south-east) move it one hex
  and stand it on the hex centre, while the view is hovered or its window is
  focused and no text is being typed; `Shift` with a key turns it instead. They
  also reach a figure that an item hides completely. `Reset figure` puts it three
  hexes in front of the item again, at the centre of the hex.
- **Blocked hex.** A figure whose hex lies in the effective footprint of the item
  (the box footprint of the shown angle, a try-on, or the manual prototype
  `MultihexLines` footprint) cannot stand there in the game: its hex is outlined
  and crossed out in red, and the line under the view and the panel say so.
- **Draw order.** With the figure shown, the item sprites and the figure are
  drawn in the order that the client sorts map sprites, by the key of
  `MapSpriteList::MakeDrawOrderPos`: the screen row of the hex, the draw-order
  slot, the sub-layer, and the hex column. An item cut into strips draws every
  strip with its own hex and horizontal clip, so a figure on a row between the
  strips is drawn between them; on the row of a strip the critter slot is nearer
  than the item slot, so the figure follows the strip whatever its column. A
  tile, a flattened item, a single strip, and a sprite that cannot draw a region
  draw whole under their own slot at the main hex, so a tile or flat item stays
  under the figure and a roof tile above it. The overlay layers stay on top, and
  `Exploded strips` stays a debug layer shifted apart.
- **Fit.** `Reset view` fits the figure with the rest of the shown geometry
  while it is on.

### Opening from the Mapper

The Mapper hands a selection over; it changes no map, palette, or history:

- In Workspace, the **Open in Geometry Viewer** button above the angle preview of
  the active item prototype with geometry selects the prototype at the direction
  it would be placed at: the placement direction, or its own `Dir` for a tile.
- In the Inspector, the `Geometry viewer` row of a selected item with geometry
  has the same button and selects the item's prototype at the item's `Dir`. An
  item that carries a `PicMap` of its own is shown with that picture and the
  rules of its prototype.
- `Windows -> Geometry viewer` shows or hides the window.

The viewer works per prototype, so the `MultihexLines` and `Offset` that a single
map item carries instead of its prototype's are not shown. Compare the item in the Mapper Inspector, which shows
the footprint source of the instance.

### Standalone program and first launch

`<DevName>_GeometryViewer` is built next to the other viewers and writes to
`Binaries/GeometryViewer-<platform>/` (see
[Build and launch](#build-and-launch)). It opens the full-viewport window with no
selection; there is no command-line selection. An unpackaged build mounts a
`BakerDataSource`, so the first launch after a rebuild or a content change can
spend minutes baking the project resources inside the first frame, during which
the window does not respond. Later launches reuse the baked output.

## Persisted settings

The viewers persist their layout and review state on clean shutdown:

| AnimationViewer | ParticleViewer | GeometryViewer |
|---|---|---|
| ImGui layout | ImGui layout | ImGui layout |
| zoom and direction | zoom and direction | zoom, layers, and grid |
| direct-draw, loop and animation-sort toggles | seed, loop, and prewarm | tab and list width |
| root/name/render/view overlays | root/draw-rect/wireframe overlays | last picture or prototype and its direction |
| last valid prototype | last valid resource path | figure: visibility, critter, facing, hex, and offset |

Filter and search text, pan, active clip, enabled hierarchy markers, a transient
particle `Draw in scene` override, and the geometry try-on state are not
persisted. A saved geometry selection that no longer exists is dropped; a saved
figure critter that no longer exists falls back to the silhouette, a saved
figure hex outside the grid to the default hex, and a saved offset past the
border of its hex is normalized to the neighbouring hex like a dragged one (an
offset that no hex of the grid can hold falls back to the hex centre).

`SettingsStorage` scopes records under `AnimationViewer`, `ParticleViewer`, or
`GeometryViewer`. Windows uses
`HKCU\Software\FOnline\<application-name>`. Other platforms use the Engine
per-user data store. Persistence is best-effort: backend failures are logged
and must not terminate a tool. While unit tests run, every `SettingsStorage`
uses a separate `<name>.Tests` store, so a test run never overwrites what the
tools of a developer saved.

If content changed since the last run, a removed prototype/resource is not
reselected. To diagnose unexpected state, first reproduce with the persisted
selection and toggles recorded; clear only the owning viewer's store when a
clean-state comparison is required.

## Failure diagnosis

| Symptom | Check |
|---|---|
| Viewer target does not exist | Reconfigure with `FO_BUILD_MAPPER=ON`; the viewers are part of the Mapper target family. |
| Application cannot find the baker or resources | Launch from the configured `FO_OUTPUT_PATH` and apply the correct project config. |
| Critter list is empty | Confirm prototype packs are mounted and baked for the client/Mapper side. |
| Prototype declares no model | Set a valid `ProtoCritter.ModelName`; fallback gameplay stubs do not create an authored animation contract. |
| Model cannot load | Check the resource path, image/model baking output, enabled 3D support, and application log. |
| No animation entries | For 3D, inspect the `.fo3d` animation table; for 2D, verify directional state/action frame resources resolve. |
| Expected model clothes/layers are absent | Check `Render.ModelLayerProperties`, layer indices, and selected prototype values. |
| Particle list is empty | Enable at least one particle backend, include a particle baker, and confirm `.spk`/`.efk` exists in the mounted output. |
| Particle load fails | Inspect the visible error and log, then check backend capability, dependencies, atlas bounds, and baked format/version. |
| Seed comparison differs | Pin build/content/backend, fixed timestep/workload, direction, prewarm, scale, and update count before comparing. |
| Geometry picture list is empty | Add `Box` and `[Angle N]` sections to a `.fofrm`, add `SpriteGeometry` to the `Bakers` list of its pack, and rebake; without the index the loader has no geometry for the path. |
| Geometry prototype list is empty or lacks a prototype | The prototype's `PicMap` must be a picture that has geometry. Check the picture on the Pictures tab. |
| Try-on shows a red message | The input breaks a box rule (a size or the yaw not finite or not positive, a coverage outside `1..100`, a side over 512 units) or the baker rejects the footprint as not connected. The view shows the baked angles meanwhile. |
| Try-on shows no diff for a prototype | The prototype has a manual `MultihexLines` footprint, which the game uses instead of the box footprint; the panel says so. |
| Item in the Mapper differs from the viewer | The viewer works per prototype, so an instance `MultihexLines` or `Offset` is not shown. Read the item's Inspector rows. |
| Viewer looks correct but game does not | Reproduce in Mapper/client; focused viewers omit map depth, gameplay ownership, network state, attachment lifecycle, and representative load. |

## Review evidence and screenshots

A retained review record should identify:

- exact Engine and project revisions plus dirty state;
- target, configuration, compiler, platform, architecture, renderer, driver,
  window size, DPI scale, and frame cap;
- selected prototype or baked particle path and content revision;
- all non-default viewer controls, animation pair or seed, and backend;
- source asset, bake log, application log, screenshot, and the later
  Mapper/client acceptance result.

Capture the whole viewer window after resources are loaded and a stable review
state is visible. Do not crop away the selected ID/path, controls, overlays, or
diagnostic error. Public screenshots need licensed content, descriptive alt
text, exact build/tag provenance, and a recapture trigger when the UI,
renderer, selected fixture, or acceptance policy changes.

The viewers currently expose no script, command-line selection, screenshot,
or headless inspection API. Do not describe a manual screenshot as automated
regression evidence. Reusable automation requires a deliberately added stable
selection/control/capture interface plus tests and documentation.

## Maintenance

Update this guide in the same change when:

- the viewer target names, `FO_BUILD_MAPPER` relationship, output paths,
  application links, or package roles change;
- viewer data-source mounting, startup hooks, frame lifecycle, or shutdown
  persistence changes;
- AnimationViewer discovery, layer mapping, direct drawing, controls,
  hierarchy, attachments, overlays, or input changes;
- ParticleViewer extension discovery, seed/prewarm/loop behavior, direction,
  panning, direct-scene drawing, wireframe, overlays, or input changes;
- GeometryViewer lists, view fitting, layers, try-on, Box line, Mapper
  hand-over, or input changes, or the `SpriteGeometryOverlay` builders it
  shares with Mapper;
- `SettingsStorage` backend, scope, keys, test-store naming, or failure behavior changes;
- Mapper embeds, renames, or removes any viewer;
- a stable automation or screenshot-capture interface is added.

Run the focused documentation test, build every viewer target, launch each
against a current project, and perform the smallest affected visible workflow.
Particle backend changes also require [Particle Format](../content/particle-format.md)
tests and a representative client scene. Model/animation changes also require
[Model Format](../content/model-format.md), [Model Animation](../content/model-animation.md), and the
owning model tests.

## See also

- [Tools](../../../Tools.md) for the complete tool-layer map.
- [Mapper Tools](mapper.md) for map editing, particle placement, source
  editing, and mapper automation.
- [Mapper Interactive Manual](mapper-interactive.md#sprite-geometry-items) for
  the geometry layers, Inspector rows, and the hand-over to GeometryViewer.
- [Image Format](../content/image-format.md#object-geometry-and-angles) for the
  `Box` and `[Angle N]` sections that GeometryViewer shows.
- [Model Format](../content/model-format.md) for model composition and baking.
- [Model Animation](../content/model-animation.md) for animation tuples, aliases, speed,
  and effective duration.
- [Particle Format](../content/particle-format.md) for SPARK/Effekseer authoring, baking,
  runtime, and Mapper preview.
- [Configuration And Data Sources](../../reference/settings/configuration-and-data-sources.md) for
  project config and per-user tool settings.
- [Applications](../../reference/applications.md) for application construction and target
  ownership.
- [Generated Package Reference](../../reference/packages/index.md) for native
  viewer package roles and `NoRes`.
