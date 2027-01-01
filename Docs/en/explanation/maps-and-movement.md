---
layout: default
title: Maps, Movement, and Geometry
locale: en
document_id: maps-movement-geometry
permalink: /Docs/en/explanation/maps-and-movement.html
---

# Maps, Movement, and Geometry

A door can look open, still block a path and change state again before a critter arrives. Trace these decisions separately.

1. The [map file](../how-to/content/map-format.md) places the item. Its [footprint](#item-direction-and-footprint) determines which cells the server and client index.
2. [Blocking flags](#blocking-model) describe those cells. [Path finding](#path-finding) chooses a route for one body and one goal using the current flags.
3. A [movement context](#movement-contexts) evaluates the route over time. Check how it finished before running the next action. The [NPC patrol recipe](../how-to/mechanics/npc-patrol.md) does this on the server.

## Ownership model

The Engine provides coordinates, loading, search and interpolation in `Source/Common/Geometry.*`, `LineTracer.*`, `Movement.*`, `PathFinding.*` and `MapLoader.*`. The project decides who may open a door, when it changes the item's flags and how to handle a failed move.

## Coordinate and direction types

`Source/Common/Geometry.h` exports these runtime/API/script value types:

- `mpos` — map hex/tile position stored as `mcoord x` + `mcoord y`.
- `msize` — map dimensions stored as `mcoord width` + `mcoord height`.
- `hdir` — discrete hex/tile direction.
- `mdir` — movement direction angle; convertible to/from hex direction.

`msize` bounds helpers:

- `clamp_pos()` clamps raw coordinates into map bounds;
- `from_raw_pos()` asserts that raw coordinates are already in bounds.

Public map API substitutions with `ipos`/`isize` require generated metadata and script-layout checks.

### Coordinate width and map size limit

`mcoord` (`mcoord_t` in native code) is `int16` by default and `int32` when the embedding project enables the `FO_MAP_WIDE_COORDS` CMake option. Codegen resolves the `mcoord` layout field type from that option, so native structs, AngelScript fields (`int16`/`int32`), Managed C# fields (`short`/`int`), network messages and baked property data follow it. The resolved layout is part of `FO_COMPATIBILITY_VERSION`, so a client and server built with different widths refuse to connect. Database documents and text maps store coordinates as numbers, so switching the width needs a rebake but no data migration while every stored value fits the target width.

Wide coordinates add four bytes to each position in network messages and baked property data. Per-hex grids do not grow: their cells hold no positions.

Managed `mpos` and `msize` constructors take `int` at either width and narrow 16-bit fields with an overflow check. Script code that constructs positions with `new mpos(x, y)` and reads fields into `int` compiles for both widths; code that stores a field in `short` builds only with 16-bit coordinates.

`FO_MAP_MAX_SIZE` (default `4000`) bounds map width and height. It must be at least the Mapper default size `200` and at most `32767`, the `int16` coordinate range, or `GameSettings::MAP_SIZE_LIMIT` (`4194304`) with wide coordinates: the client sprite draw-order key stores a cell X in 22 bits and a screen row, at most twice a side, in 24 bits. Configure rejects other values, and static assertions repeat the bounds. Map area and every array index derived from coordinates are computed in 64 bits and converted to `size_t` with an overflow check, so on a 32-bit target coordinates that `size_t` cannot index raise `OverflowException` instead of wrapping; a static assertion keeps pixel positions within half of the `int32` range for the configured hex size. The server and client reject a map whose `Size` exceeds the limit on load, and the Mapper clamps resizing to it. Client hex lighting lives in the chunked field grid, and a path search indexes its 16x16 search blocks only within the window its length limit allows around the start (`MaxLength`, plus the multihex footprint and the goal ring), so neither grows with map area. The enclosure probe, which floods from the target, tracks the few hexes it visits outside that window separately. Render positions are `float32`, so far from the map origin (past about 2^23 pixels) they lose sub-pixel precision.

`MapView::Resize` checks that the requested area fits `size_t` before changing the map or removing items. A static two-dimensional grid also checks the new area before moving cells and publishes its new dimensions only with the replacement storage. An area-overflow rejection preserves the previous dimensions and cells.

### Sub-hex offset convention

Sub-hex pixel offsets use the hex **visual center**, bounded by `±{MAP_HEX_WIDTH/2, MAP_HEX_HEIGHT/2}`. Critter `HexOffset`, `MovingContext` start/end, `MoveToHex`, transparent eggs and `MapView::GetHexAtScreen` / `Client_Map_GetHexAtScreenPos` share this convention; cursor offsets need no conversion.

`GeometryHelper::GetHexPos`, `MapView::GetHexMapPos` and per-`Field` `Offset` return the **top-left** origin, stepping by `MAP_HEX_WIDTH` / `MAP_HEX_LINE_HEIGHT`. `HexView::AddSprite` anchors critters/items at origin `+ {MAP_HEX_WIDTH/2, MAP_HEX_HEIGHT/2}`; `MapView::GetHexScreenPos` returns this visual center (critter feet).

When combining center offsets with `GetHexMapPos`, apply that half-hex bias. `GetHexAtScreen` subtracts it before `GetHexPosCoord`, selecting the nearest visual center and returning an in-range center offset without clamping. `UpdateTransparentEgg` and critter-based `SetTransparentEgg` add/subtract the same bias. `GetHexScreenPos(hex) + offset` projects directly without another bias. `MapView::InstantScrollTo` and `MapView::ScrollToHex` put this visual center in the middle of the view, the latter with the given center offset added.

## Geometry modes

`hdir` is compiled differently depending on `FO_GEOMETRY`:

- `FO_GEOMETRY == 1` — six directions: north-east, east, south-east, south-west, west, north-west.
- `FO_GEOMETRY == 2` — eight directions in index order: north-east, east, south-east, south, south-west, west, north-west, north.

For example, index `3` means south-west (210°) on a hex grid and south (180°) on a square grid. Check authored [`MultihexLines`](../how-to/content/prototype-format.md) when changing geometry. Their indices depend on `GameSettings::MAP_DIR_COUNT`. Review generated value types, path-finding tests and projection code too.

`mdir` stores normalized angles and `hdir` stores discrete map directions. Use the shared conversion helpers when moving or reversing directions: square builds place the north direction at angle `0`, so hand-written angle bucketing must handle wraparound at `360`/`0`.

`MapView::RebuildMapOffset` keeps the camera center visible when reversing or combining axes on large maps. Negative X uses west; alternating positive Y uses south-east/south-west, negative Y north-east/north-west, in both geometries.

## Map camera projection

The map camera uses a world frame of `+X` right, `+Y` up, and `+Z` map-south, with one world unit equal to one pixel of hex spacing. Its parallel projection tilts the world around X by `MAP_CAMERA_ANGLE`, the CMake option `FO_MAP_CAMERA_ANGLE`; `arcsin(sqrt(3)/4)`, about 25.66 degrees, fits hexes half as high as wide. Ground northing is foreshortened by `sin(angle)` and elevation by `cos(angle)`. Anchoring a ground point at `z = legacy_y / sin(angle)` makes `ProjectWorldToMap` reproduce the legacy `GetHexPos` position at elevation zero.

`ProjectWorldToMap` is the reference form without scroll or zoom. It returns map-space pixels in `.x/.y` and view depth in `.z`; larger depth is nearer the camera. Its `(.y, .z)` result is an orthonormal rotation of world `(Z, Y)`, not a shear.

`MakeMapCameraView` is the GPU form with scroll, zoom, and a `yaw_deg` orbit around the vertical axis. At zero yaw it reproduces `(ProjectWorldToMap(world).xy - scroll) * zoom` with unchanged depth. The backend ortho composes over this matrix, so sprites, 3D models, and particles share one world-to-clip transform. Map sprites also write world depth with `DepthFunc = LessEqual`; CPU painter order still handles blended layers while the shared depth buffer resolves cross-type occlusion. `Test_Geometry.cpp` pins both projection forms against each other and against `GetHexPos`. It also pins `GetHexOffset(from, to) == GetHexPos(to) - GetHexPos(from)`, which makes a view-origin change a uniform pixel translation; `MapView` relies on that identity when shifting cached light primitives during scroll.

## Geometry helper responsibilities

`GeometryHelper` is a namespace. It owns coordinate projection and directional math such as:

- map hex/tile to projected screen/map coordinate conversion: `GetHexPos()`, `GetHexPosCoord()`, `GetHexOffset()`;
- hex/offset canonicalization: `NormalizeHexOffset()` rewrites a projected point to the nearest in-bounds hex plus a small local offset;
- axial-coordinate helpers: `GetHexAxialCoord()`, `GetAxialHexes()`;
- distance and direction: `GetDistance()`, `GetDistanceToHexes()` (nearest of a hex set), `FindNearestHexes()` (nearest pair of two hex sets), `GetBodyContactHex()` (hex of a multihex body nearest to a target), `GetHexDir()`, `GetDirAngle()`, angle-difference helpers;
- number of hexes in a radius: `HexesInRadius()`;
- movement stepping: `MoveHexByDir()`, `MoveHexByDirUnsafe()`, `MoveHexAroundAway()`;
- multihex traversal helpers: `ForEachMultihexLines()`.

Safe helpers check `msize` bounds; unsafe helpers are for internal algorithms that already proved bounds.

## Path finding

`Source/Common/PathFinding.h` exposes the core path-finding API:

- `FindPathInput`
- `FindPathOutput`
- `TraceLineInput`
- `TraceLineOutput`
- `PathFinding::CheckHexWithMultihex()`
- `PathFinding::FindPath()`
- `PathFinding::EvaluateFreeMovementEndOffset()`
- `PathFinding::TraceLine()`

`FindPathInput` is deliberately callback-driven. Runtime code supplies `CheckHex(mpos)` so map ownership, blockers, critters, gag items, and game-specific blocking policy stay outside the generic algorithm.

Important `FindPathInput` fields:

- `FromHex` / `ToHex` — requested route endpoints.
- `ToHexOffset` — the target's real sub-hex offset within `ToHex` (the continuous target position is `ToHex` center + `ToHexOffset`). Used only by the `FreeMovement` end-offset computation.
- `MapSize` — bounds for all checks.
- `MaxLength` — longest permitted route in steps, normally derived from engine
  settings. A route of exactly this length is allowed; search state is allocated
  in 16×16 blocks only for touched hexes, not in proportion to the limit.
- `CritterDetour` — extra route cost for entering a hex occupied by a critter with `PathfindingObstacle`.
  `MapManager` and `MapView` use `Movement.PathFindCritterDetour` (default `12`).
- `Cut` — stop when route is within this distance of target; `0` requires exact target.
- `Multihex` — radius for multihex actors.
- `FreeMovement` — enables the line-tracer optimization for control steps and the continuous sub-hex end offset (see below).
- `CheckTarget` — optional exact-goal predicate for multi-target searches. When set, it replaces
  the single `ToHex` / `Cut` goal check; the nearest reachable goal is returned in `NewToHex`.
- `CheckHex` — callback returning block/defer status.
- `EnclosureProbeLimit` — reverse-flood budget; `0` disables it. `MapManager`/`MapView` use `Movement.PathFindEnclosureProbe` (default `1024`).

`FindPathOutput` returns a result, direction steps, control steps, the (possibly cut-adjusted) `NewToHex`, and `EndHexOffset` (concrete `ipos16`, zero when FreeMovement is off).

Client `Map.GetPath(critter, target, cut)` and `GetPathLength` use the same
native search at every distance. `cut` measures the center's distance to the
target; `Multihex` checks the moving body's clearance and does not add a stopping
radius. With cut zero, a nearby reachable target still requires every step to
its center. The same hex and a blocked target both have length zero; the path
and its reported length agree. `Test_ClientMapPaths.cpp` exercises these script
exports with a real client map and multihex critter.

The client coordinate overloads in `Source/Scripting/ClientMapScriptMethods.cpp` have a shortcut. For identical hexes they return an empty path and length zero. For distinct **adjacent** hexes at `cut = 0`, both coordinate versions of `GetPath` return one direction and `GetPathLength` returns one, even across a blocker. The callback overload requires a callback but does not invoke it here. With positive `cut` the move is empty. With negative `cut` these adjacent cases disagree in the current implementation (empty path, length one). Use a nonnegative cut and the critter overload to preview actual clearance. The server checks its own map.

For non-adjacent hexes, the client `Map.GetPath(fromHex, toHex, cut, gagCallback)`
overload applies `cut` and the gag predicate in one native search. A permitted gag
may be crossed even when the ordinary physical route is blocked; a refused gag
or a solid non-gag blocker still prevents that route. Cut zero reaches the exact
target, a positive cut stops within the requested distance, and a start already
within that distance needs no movement. Negative cut follows native zero-cut
normalization. The native client
map tests exercise the exported callback, real script-function argument/return
conversion and a complete wall barrier, separately from core path-finding tests.

On the server, `Map.GetPathLength` returns zero for both an already satisfied goal and a failed search. To distinguish them for **exact** targets, use `Map.FindPathToAny` with a nonempty list of in-bounds cells, even for one candidate. Check the boolean before reading the selected target. A start already in the list succeeds with length zero. Failure returns false and sets the length to zero. The critter overload takes its body size into account. `MapManager::FindPathToAny()` indexes candidates for one `CheckTarget` search. Route costs can make a farther cell cheaper to reach.

For a set of targets that each needs a reachability answer rather than one chosen route,
`PathFinding::FindReachable()` performs one breadth-first flood from `FromHex` and stops when
all targets are found or `MaxLength` steps are exhausted. `Map.FindReachableHexes(fromHex,
targetHexes, gagCallback)` exposes it on the server: it returns the reachable targets in input
order, including repeated targets, and rejects out-of-bounds inputs. It checks only map
blockers (and optional gag passability), not occupied critter hexes or actor-specific
multihex clearance; use `FindPathToAny()` when route choice or movement costs matter.

### A* search and route choice

`FindPath()` uses A*: route cost so far plus the hex distance still needed to
reach the target's `Cut` radius. For `CheckTarget`, the remaining-distance
estimate is zero, so the search spreads evenly toward the nearest reachable
goal. Each step costs one; `DeferGag` adds ten, and `DeferCritter` adds
`CritterDetour` (clamped to zero if negative). A shorter way around a critter is
preferred, but a critter standing in a doorway may be crossed instead of routing
around the whole building. The bounded cost also keeps a ring of critters from
making the search exhaust a large free region before it considers a route
through them.

For a single `ToHex`/`Cut` goal, the search checks the goal disk before its first
step. A hex occupied by a critter may be crossed at its detour cost but is not a
stopping point while any goal hex is `Passable` or `DeferGag`. If every goal is
blocked or occupied and at least one is occupied, the route may stop on an
occupied goal. A `CheckTarget` multi-target search has no goal disk and accepts
its selected target as given. Gameplay that must never end on another critter
must enforce that rule at its own movement request boundary.

A goal farther than `MaxLength` even by straight-line distance returns
`TooFar` without asking `CheckHex`. Other hexes whose route length plus
remaining distance exceeds the limit are not entered. Exhausting a truncated
search returns `TooFar`; closing the whole reachable region returns `NoWay`.
The engine caches each single-hex `CheckHex` answer, while multihex footprints
are checked for the entry direction, so an actor can enter the same center hex
from one side but not another.

The step limit applies independently of cost. The first pass keeps only the
cheapest route to each hex. Its answer stands unless the pass met an obstacle
that costs extra and the limit cut a route that could have ended cheaper than
the one found. If the first pass found no route, a second pass by steps alone
tells whether any fits the limit. The last pass keeps every route that is
cheaper or shorter than the others through the same hex. A detour that exceeds
the limit therefore cannot displace a shorter route through an obstacle, and an
ordinary request does not pay for the extra routes. The passes share the cached
`CheckHex` answers. The `PathFindingCost` benchmark covers obstacles, a tight
limit and multihex actors.

After finding the cheapest goal, the search settles all equally cheap choices
and backtracks along the straightest cheapest route. For equally cheap goals
within `Cut`, it prefers the one nearest the direct start-to-target line. The
cost-bucket open list preserves deterministic route selection across platforms.

For one target, the probe floods back from its `Cut` radius over non-`Blocked` hexes. A closed region short of the start means `NoWay`; budget exhaustion resumes forward search. `FindPathToAny()` is not probed. Early success pays no probe cost.

`MapManager::FindPath(max_length)` uses `Movement.MaxPathFindLength` for `0`, caps positives, and rejects negatives. Server `Critter.MoveToHex(..., maxPathLength, ...)` returns `HexTooFar` beyond the bound. Use it to avoid purposeless detours.

Backtracking must enumerate `GameSettings::MAP_DIR_COUNT` through `GeometryHelper::MoveHexByDirUnsafe()` instead of hard-coding the six hex-neighbor offsets. Hexagonal builds compile six directions, while square builds compile eight; using the shared direction helpers keeps both search expansion and path reconstruction on the same geometry rules.

### FreeMovement end offset

When `FreeMovement` is set, straight segments may replace stretches of the
searched route if every hex can be entered from the side of the segment, even
when that hex was not reached during search, and the segment costs no more than
the stretch it replaces: a line through a critter the search went round stays
a detour. The route is still cut to whole
hexes by the search, but the final
standing position is refined to a sub-hex point instead of snapping to `NewToHex` center.
`PathFinding::EvaluateFreeMovementEndOffset()` computes `EndHexOffset` (relative to `NewToHex`
center) so the continuous end position sits exactly at the cut gap
`R = dist(NewToHex center, ToHex center)` from the target's real position
(`ToHex` center + `ToHexOffset`), on the `NewToHex` side of it. Distances use the camera `Y`
projection (`GeometryHelper::GetYProj()`), matching the metric `MovingContext` uses for segment
distances. Behavior:

- `EndHexOffset` is a plain `ipos16`: when `FreeMovement` is off (or the request short-circuits
  before the FreeMovement pass) it stays at its zero default, meaning the mover stops at the
  reached hex center.
- A centered target reached short of its hex (`ToHexOffset == 0`, `Cut > 0`) yields
  `EndHexOffset == 0` (hex center).
- `Cut == 0` onto an off-center target yields `EndHexOffset == ToHexOffset` (stop exactly on the
  target point).
- The offset magnitude is bounded by `|ToHexOffset|` and clamped to half a hex.
- Degenerate stop direction. Internally `EvaluateFreeMovementEndOffset` returns `optional<ipos16>`
  and yields `nullopt` when the real target essentially coincides with the reached hex center
  (e.g. `Cut == 0` onto a centered target, or `Cut > 0` with a target offset that exactly cancels
  the inter-hex vector). In that case `FindPath` substitutes `FindPathInput::FromHexOffset` — the
  mover's own current sub-hex offset — so the mover stays where it already is instead of being
  snapped to the reached hex center. `MapView::FindPath` and `MapManager::FindPath` fill
  `FromHexOffset` from the supplied critter automatically.

Both movement requests clamp the target offset to half a hex on each axis. The client overload `Critter.MoveToHex(hex, cut, hexOffset, speed)` accepts `ipos32` and returns a nullable movement context. The corresponding server overload `Critter.MoveToHex(hex, cut, endHexOffset, speed, gagCallback)` accepts `ipos16` and returns a [context that may already be complete](#movement-contexts). The resolved `ipos16` travels in the `SendCritterMove` end-offset field.

## Blocking model

Read these as the contribution of **one item** on each cell it covers. A shot blocker always blocks ordinary movement too.

| `NoBlock` | `ShootThru` | Movement | Shots |
| --- | --- | --- | --- |
| `False` | `False` | Blocked | Blocked |
| `True` | `False` | Blocked | Blocked |
| `False` | `True` | Blocked | Allowed |
| `True` | `True` | Allowed | Allowed |

For example, open a passable door by setting both flags to `True`. If a path still fails, inspect overlapping footprints, static scenery, scroll boundaries and manual blocks. `StaticMap::ApplyItemToField`, `Map::RecacheHexFlags` and `MapView::RecacheHexFlags` apply the same item rule. Allowing an `IsGag` item in a path query only changes the search. Gameplay must still arrange passage.

`HexBlockResult` expresses path-finding priority:

- `Passable` — hex can be used.
- `Blocked` — permanent blocker.
- `DeferGag` — gag item, passable at the cost of ten extra steps.
- `DeferCritter` — critter, passable for `CritterDetour` extra cost; a stopping point only if no goal hex is free.

For multihex actors, `CheckHexWithMultihex()` checks the directional front arc and returns the worst blocker result across checked hexes.

When gameplay code changes blocker semantics, update the callback provider and tests; do not bake game-specific blocking rules into the generic path algorithm.

Server-side `Map::IsHexMovable()` / `IsHexShootable()` combine two grids: the map's own `Field`, recomputed by `RecacheHexFlags()` from dynamic items and manual blocks, and the static `StaticMap::Field` for the same hex. The static half is read through `Map::GetStaticField()`, which is where per-instance static item removal is applied — see below.

Map item blocking flags are cached across the item's entire registered footprint:
the origin, `MultihexMesh` cells and the lines expanded from each origin, as
[resolved from the item and its sprite geometry](#item-direction-and-footprint).
Changes to `NoBlock`, `ShootThru`, `IsGag` or `IsTrigger` recache all those fields.
Recaching only the sprite origin leaves stale server blockers after a wide door
opens even when the client already admits the route. The `AngelScriptMapHexOperations`
`MultihexItemFlagChanges` regression covers movement/shooting transitions and
retains blocking contributed by a different item on a shared cell.

`DeferGag` is opt-in for each server or client search. `Map::CheckGagItem()` and
`MapView::CheckGagItem()` require the field's `MovableWithGag` flag—set only
when every movement blocker on that hex is a gag item—and a caller predicate
that accepts every gag item there. `MapManager::FindPath()` and
`MapView::FindPath()` return `Blocked` for the same hex when no predicate is
supplied, so ordinary movement is unchanged. The client `Map.GetPath` and
server `Map.GetPathLength` script overloads with a `gagCallback` expose the
same choice; a caller can therefore distinguish a route sealed by a wall from
one that passes a door it is allowed to open.

A script `gagCallback` only answers the question. On the server it cannot create,
move, attach or destroy entities, add or remove static items of a map, wait for
entity locks or yield them: such a call throws `WorldChangeBanException`. It may
write properties. A write to `PicMap` registers the item's footprint again at once
and so may change which items lie on a hex; a `Map::CheckGagItem()` that is already
running goes on with the items that lay on the hex when it began. On the client an
item that the callback removes stays on the map until the script call has ended; in
the Mapper `Game.DeleteEntity` removes it at once.

Server gag checks reject `MoveBlocked` in the instance's current static field
before considering dynamic gag items. An accepting predicate cannot override a
static wall. Removing that static item through the instance overlay releases
its blocking contribution; a remaining dynamic gag still needs an accepting
predicate. `MapPathGagChecksRespectStaticBlockers` covers exact path queries,
batch reachability and the removal transition using baked static items.

## Item direction and footprint

`Item.Dir` is the facing of a map item: a persistent `mdir` whose angle is in
degrees, 0 pointing up the screen and growing clockwise. A prototype supplies
the default. Scripts read it but cannot assign it; it changes only through the
`dir` argument of `Map.AddItem` and `Game.MoveItem`. The footprint of an item is
the set of hexes it occupies, and the engine derives it from the item's data and
the baked [sprite geometry](content-pipeline/baking.md#sprite-geometry-index) in
one place, `ItemFootprint` (`Source/Common/ItemFootprint.h`), for the server,
the client and static map loading alike.

An item gets its footprint in one of two supported ways. Without geometry the
author writes it as the item's `MultihexLines` and `MultihexMesh`, one prototype
per facing. With geometry the engine derives it from the baked box of the angle
that serves `Dir`. Both feed the same resolver, and a manual `MultihexLines` on
a geometry item wins for the mechanics.
[Choose How to Build Map Items](content-pipeline/choosing-item-presentation.md)
compares the routes.

Resolution order:

1. The origin hex, always first. Callers rely on this order.
2. The `MultihexLines` expanded from the origin. A non-empty item `MultihexLines`
   (a manual footprint) wins. Otherwise the lines are those of the sprite-geometry angle that serves
   `Dir` for the item's `PicMap`: the baked angle nearest to `Dir`, measured on
   the circle, with a tie going to the smaller angle. A `PicMap` without geometry
   contributes no lines.
3. Every valid `MultihexMesh` hex other than the origin, each with the same lines
   expanded around it.

Hexes outside the map are skipped and a hex reached twice is reported once. The
engine never restricts where an item may be placed: the footprint is not
checked against blockers, critters or other items, and an item may stand next to
the map edge with part of its footprint outside. Only the origin hex must lie on
the map. Placement policy belongs to the game scripts.

### Rotation is re-placement

Facing is part of placement. `Map.AddItem(hex, dir, proto)` and
`Game.MoveItem(item, map, hex, dir)` take the direction explicitly; the
overloads without `dir` use the prototype's `Dir` (property-map overloads use
the `Dir` of the resulting properties) and keep the item's current `Dir`
respectively. Rotating an item means moving it to the same or another hex with
the new direction. When hex or direction differs the server removes the item
from the map and adds it again, so viewers receive the usual leave and appear
events, and the footprint is registered again around the main hex for the new
angle. A call with the same map, hex and direction does nothing. `Dir` is
read-only for scripts, so this call is the only way to rotate an item.

The direction travels with the item: `AddItemOnMap` carries `dir` after `hex`,
and the client keeps it on the `ItemHexView`. The footprint is also registered
again when `PicMap` or the item `MultihexLines` change, on the server and, for
`PicMap`, on the client; the server skips this while the map is being destroyed.
`MultihexLines` is neither `Mutable` nor synchronized, so only native code can
change it on a map item, and that change refreshes the server footprint only;
the client never receives the change and keeps its previous footprint.
Static and runtime static items receive their footprint when the static map is
loaded, because the static map holds no engine metadata.

### Editing direction in the Mapper

The Mapper sets `Dir` without re-placement, because it edits the authored item
itself, not an item on a live server map. `R` and `Shift+R` (or the Rotate button),
placement with a chosen direction, and Inspector edits of `Dir` or `PicMap`
change the `Dir` of map items, `Static` ones included, and the saved map keeps
it as `Dir`. After such an edit the Mapper refreshes the item animation and puts
the item into its field again (`MapView::RefreshItem`), which registers the
footprint of the new angle and draws the strips for it. The baked map carries
`Dir` with the item, and baked static items receive their footprint when the
static map is loaded. Controls and layers are in the
[Mapper interactive manual](../how-to/tools/mapper-interactive.md#sprite-geometry-items).

### Distances and footprint queries

`GetDistance` involving an item measures from the nearest footprint hex, through
`GeometryHelper::GetDistanceToHexes`: critter-to-item, hex-to-item and
item-to-critter use that hex, item-to-item takes the minimum over the pairs of
footprint hexes. The critter's multihex radius is subtracted from the distance.
An item without `MultihexLines`, `MultihexMesh` or baked sprite geometry is
measured from its own hex. The server also has `Game.GetDistance` overloads for a
critter and a `StaticItem` in both orders.

`Game.GetContactHexes(a, b, aHex, bHex)` takes the same argument pairs as
`GetDistance` (server: `Critter`, `Item`, `StaticItem`, `mpos`; client:
`CritterView`, `ItemView`, `mpos`), in the same order and with the same
exceptions. It returns exactly the `GetDistance` value and writes the two hexes
that distance is measured between: `aHex` belongs to the footprint or body of the
first argument, `bHex` to the second, and
`GeometryHelper::GetDistance(aHex, bHex)` equals the returned value. The body of
a critter is the hexes within its multihex radius, and its contact hex is the one
nearest to the other side. When the entities overlap the value is `0` and both
hexes are the same shared hex. `GetDistance` is computed from the same contacts,
so the two never disagree.

Ties are resolved deterministically. For item footprints the first pair wins in
the order of the first argument's hexes, then the second's. A critter body walks
from its center toward the other contact, one hex at a time: each step shortens
the distance by one and stays inside the raw coordinate box of the current hex
and the target, so the walk never leaves the map for two on-map entities. Among
the directions that satisfy both conditions the sector direction of
`GeometryHelper::GetHexDir` goes first, then the others in index order. A
negative multihex radius keeps the `GetDistance` arithmetic of subtracting it and
gives the center as the body contact.

The `GetContactHexes` overloads that take an `mpos` read the map of the entity
and throw `Hex is outside the map` for a hex outside it. `GetDistance` with an
`mpos` does not read the map and keeps accepting any hex. All other overloads add
no entity cover or map access beyond what the matching `GetDistance` overload
needed. Native code uses `GeometryHelper::FindNearestHexes(from, to)` for two hex
sets and `GeometryHelper::GetBodyContactHex(center, radius, target)` for a body.

Scripts read the footprint through these methods, each returning the hexes with
the origin first:

- `Item.GetFootprintHexes()` on the server and the client, for an item on a map.
  In Managed C# a server `StaticItem` is an `AbstractItem` and calls it too,
  including an item of `Game.GetStaticItemsForProtoMap` with no live map: static
  map loading assigns the footprint before the item is registered. AngelScript's
  `StaticItem` carries no methods and reads it through
  `Map.GetStaticItemFootprintHexes`;
- `Map.GetItemFootprintHexes(proto, hex, dir)` on the server and the client, for
  a prototype that is not placed yet;
- `Map.GetStaticItemFootprintHexes(staticItem)` on the server;
- `Game.GetSpriteAngles(picMap)` and `Game.ResolveSpriteAngle(picMap, dir)` on
  every side, listing the baked angles of a picture or resolving a direction to
  the angle that serves it, or returning the direction itself without geometry;
- `Game.LoadMapSprite(picMap, dir)` on the client, loading the angle that serves
  the direction for a script preview; `Map.DrawMapSprite` then applies the screen
  shift of that angle as `ItemHexView` does for a placed item.

The Engine has no method that decides whether an item may be placed on a hex,
because that policy belongs to the project. A script checks the footprint itself:

1. Resolve the prototype with `Game.GetProtoItem(pid)` when only its ID is known.
2. Get the footprint with `map.GetItemFootprintHexes(proto, hex, proto.Dir)`, or
   with the direction the item will have.
3. Require `map.IsHexMovable` for the origin, which comes first, and no critter
   from `map.GetCrittersOnHex` on the other hexes. Requiring `IsHexMovable` for
   every footprint hex is a stricter policy.

## Item selection during generation

The server fires `OnMapGenerate(map, staticItems, dynamicItems)` when it first
fills a map and when it regenerates one, before spawning critters and dynamic
items. The handler can remove, add or replace entries in both lists of immutable
`StaticItem` templates. The map's critters are outside these lists. See
[selecting placements](../how-to/content/map-format.md#selecting-placements).

Each run starts with the map's own remaining baked static items and its full
set of dynamic placements, including inventories and container contents. The
server checks the placement kind, rejects null and duplicate entries and checks that
items on the ground fit the map at their authored coordinates. Dynamic owner
IDs are local to the source map. The server skips a child whose owner was never
spawned. Omitted dynamic items never receive a live ID or run initialization.

The handler only chooses. It runs with the map and its location covered, so it can
read a choice stored on either of them. After the last handler the server clears
the map and spawns the selection. Critters and items that a handler creates on the
map are lost, so create extra content in `OnMapInit`. Regeneration does not fire
`OnMapInit`; there, create it after `Map.Regenerate()` returns. While the handlers
run, a map being regenerated still holds its old content.

All maps of a prototype share the templates, so scripts can only read them.
Property writes, `SetupScript`, `AddItem` and `MakePersistent` on a template
throw. Templates may come from any loaded map, but not from its
[runtime layer](#runtime-map-content): the server refuses such copies. A script
that unloaded a donor map earlier with `Game.UnloadStaticMap` holds the last
references to its templates and must keep them until the generation ends.

The server checks both lists before it changes the map. The map's own static
entries must come from the offered list, so an item removed earlier cannot
return. An invalid selection throws from the call that started the generation.
A regenerated map then keeps its content. A new map stays registered but empty.
A location whose creation stops this way stays registered as well: none of its
maps is initialized, and those filled earlier keep their content.
`Location.Regenerate()` takes its maps in order and stops at the first invalid
selection. If a handler throws, its own edits are dropped and generation
continues with the lists it was given.

Clearing a map runs exit and finish handlers. Critters and items that such a
handler has destroyed or moved away are skipped. The call throws if a finish
handler destroys the map or keeps filling it. A handler cannot start another
generation of the same map from inside a running one: `Map.Regenerate()` throws
there.

Never destroy or regenerate the map from `OnMapCritterOut`, or from `OnItemFinish`
of an item in an inventory or a container. The critter or the item is still
attached there, so the call throws, or the server hangs or stops. Start a time
event and do it there.

Without a subscriber the server spawns the baked placements directly. Every
subscriber costs one transfer of both lists to the script and back, so prefer one
handler to several. With a subscriber, the caller of `Map.Regenerate()` must cover
the location as well.

Omitting a baked static item adds its ID to `Map.RemovedStaticItemIds`.
[Permanent removals](#static-item-removal) survive regeneration and restoration.
A later generation does not offer these items again.

A static placement from another map enters the [runtime layer](#runtime-map-content)
through `LoadRuntimeStaticItems` on the server. It keeps its coordinates and
positive placement ID. Reserve distinct IDs across all additions and avoid
the destination's baked IDs, including removed ones, and existing runtime IDs.
Regeneration leaves runtime layers in place. To replace a previous addition,
unload it with `Map.UnloadRuntimeStaticItems` before selecting its ID again.

Project scripts must reproduce runtime loads on clients and reload them on the
server after a restart. For a source rectangle at its original coordinates,
use `Map.LoadRuntimeStaticItems(mapPid, sourceHex, sourceHex, sourceSize, 0)`.
The call loads the entire rectangle. Neither restoring a saved map nor
calling `Map.GenerateContent` explicitly fires `OnMapGenerate`.

## Static item removal

Baked static items live in `StaticMap` (`Source/Server/StaticMap.h`), which `MapManager` keys by `ProtoMap` and shares across **every** live instance of that map. A map instance can still drop individual static items, and it does so without touching that shared data.

Nobody changes the baked content after it was read, because every thread reads it without a lock. Native code gets it as `shared_ptr<const StaticMap>` and its items as `ptr<const StaticItem>`; `MakeMutableScriptHandle` (`Source/Server/Item.h`) makes the handle that a script receives. A static item cannot hold other items, and a script cannot change it: writing its properties, moving it, destroying it, making it persistent or giving it an init script throws.

**Permanent removal lasts for the life of the map instance.** Both generation exclusions and `Map::RemoveStaticItem()` append to `RemovedStaticItemIds`. Scripts can read the property. `MapManager::RegenerateMap()` preserves all removals. A permanently removed item can appear again on a new map instance. Regeneration throws `Map content destruction made no progress` when scripts keep bringing critters or items into the map while it destroys the old ones. The content of the proto map is then not created, and the map has to be regenerated once more.

The server uses the saved removal list when building the map's static fields.

- `Map::RemovedStaticItemIds` is stored as `Common PublicSync Persistent NoPostSetter` without `Mutable`.
- `Map` builds an ID set from the list in `RefreshRemovedStaticItems()`. From this set `RebuildStaticOverlay()` builds a vector of surviving static items and `StaticMap::Field` overrides for affected hexes. An untouched map reads the shared grid directly.
- `Map::RemoveStaticItem()` rejects runtime items, returns `false` for a baked item already removed, and otherwise appends the ID and rebuilds the caches.
- `Map::GetStaticField()` starts from the shared cell. A cell with items or a scroll block gives way to its override when one exists. Any other cell has no override and gives way to the map's [runtime static items](#runtime-map-content). Every static query (`GetStaticItem`, `GetStaticItemOnHex`, `GetStaticItems`, `GetStaticItemsOnHex`, `GetStaticItemsInRadius`, `GetTriggerStaticItemsOnHex`, `IsTriggerStaticItemOnHex`) and both blocking queries go through it, so a removed item is gone from movement, shooting, triggers, and lookup alike.
- `StaticMap::ForEachItemHex()` gives the hexes an item covers, and the private `StaticMap::ApplyItemToField()` adds an item to a field for the loader (`AddStaticItem()`), for the overlay rebuild (`BuildFieldWithout()`, `MergeFieldInto()`) and for unloading runtime static items (`RemoveStaticItems()`), so none of them can disagree about which hexes an item contributes to or what blocking it implies.
- `StaticMap::Field::ScrollBlocked` exists for this rebuild. The loader's scroll-block pass writes `MoveBlocked` with no owning item, so an override rebuilt purely from the surviving items would silently open the map border; the rebuild seeds `MoveBlocked` from `ScrollBlocked` first.
- Baked static items carry the `ident_t` their map file authored, read with the map's content on first use (`MapManager::ReadStaticMap()`); runtime static items carry that id plus their load's `idOffset`. That id is what `GetStaticItem()` looks up and what the client's `ItemHexView` carries; the removal list records baked ids only.

`EntityManager::LoadMap()` applies the saved list before any script can look at the restored map, `OnLocationInit` included. A new map starts without removals, and its generation applies the selection before spawning any critters or dynamic items.

On entry, `MapView::ContinueStaticDataLoading()` skips removed records before constructing any views for them. During play `ClientEngine::OnSetMapRemovedStaticItems` calls `MapView::ApplyStaticItemRemovals()`, which destroys newly removed views through `DestroyItems()`.

## Runtime map content

A map instance can take in the content of other proto maps while it runs and give the static part back later. Projects use this to stream a large map in pieces, to compose a map from reusable parts or to place a prefab into a running map; which content goes where and when belongs to project scripts.

- **Baked content on demand.** `MapManager::LoadFromResources()` only checks that every `.fomap-bin-server` has its proto map. `MapManager::GetStaticMap()` reads a proto map's baked content (`ReadStaticMap()`, on the requesting thread) when a map instance, `LoadRuntimeStaticItems`, `GenerateContent`, `Game.GetStaticItemsForProtoMap` or `Game.GetDynamicItemBilletsForProtoMap` first needs it, and caches it. The pending read is cached at once, so concurrent first requests for one map wait for a single read and share its result; a failed read is dropped and the next request reads the file again. `Game.LoadStaticMap(mapPid, asyncLoad)` and `Game.LoadStaticMaps(mapPids, asyncLoad)` read one or several maps ahead: on the calling thread when the flag is false, otherwise on worker threads (each with its own sync context), returning at once; a request for a map being read waits for its read, and `Game.IsStaticMapLoaded(mapPid)` reports a finished one. `ClearStaticMaps()` waits for background reads before the manager goes away. `Game.UnloadStaticMap(mapPid)` drops it from the cache and returns whether it is unloaded: false while it is being read, while a map instance of that proto exists, because an instance holds its proto's content for its whole life, or while any map is being created or is choosing its items in `OnMapGenerate`. Code that is still using the dropped content keeps it in memory until it is done. Because the content is read on demand, a damaged map file is reported on first use, not at startup.
- **Runtime static items.** `Map.LoadRuntimeStaticItems(mapPid, destHex, idOffset)` (`MapManager::LoadRuntimeStaticItems()`) copies the source's static items into the map as its runtime static items, with `Hex` and `MultihexMesh` moved so that the source's first hex lands at `destHex`; every copy must land on the map. `Map.LoadRuntimeStaticItems(mapPid, destHex, sourceHex, sourceSize, idOffset)` copies only the items whose hex lies in that area of the source, which must lie inside the source map, and the area's first hex lands at `destHex`; the shorter form is this with the whole source map. Each copy's id is its baked id plus `idOffset`. A collision is an error that rejects the whole load before the map changes: a copy id that overflows, is zero, repeats or is already used by the map's baked or runtime static items. Choose `idOffset` per placement, outside the range of baked ids and entity ids (`Server.EntityStartId`), so the client can reproduce it. Copies live in a per-instance sparse `StaticMap` of the map's size (`Server.MapInstanceGridType`). They are not persisted: a restored map has only its baked static items, and the project loads its content again.
- **Queries and blocking.** `Map::GetStaticField()` returns the runtime field where the baked one is empty. Elsewhere it returns the override when one exists, otherwise the baked field. Where baked and runtime static items share a hex, `RefreshStaticFieldOverride()` merges them into an override, so every static query, both blocking queries and triggers see both. `GetStaticItems()` returns the baked or the runtime list directly when only one is non-empty and no static item is removed, and otherwise a joined list without removed items. `HasStaticItem()` and `GetStaticItem()` cover runtime static items, and `IsRuntimeStaticItem()` tells them apart. `RemoveStaticItem()` refuses a runtime static item, because the removal list persists baked ids only.
- **Unloading.** `Map.UnloadRuntimeStaticItems(runtimeStaticItemIds)` accepts only ids of this map's runtime static items. `StaticMap::RemoveStaticItems()` rebuilds each covered field from the remaining items and releases fields left with no item and no scroll block. The static or trigger script of an item may unload that very item, so native code that keeps a runtime static item across a script call holds a counted reference to it.
- **Critters and dynamic items.** `Map.GenerateContent(mapPid, destHex)` places the source's critters, map items and their contents with the source's first hex at `destHex`. It checks the destination bounds and bypasses `OnMapGenerate`. In the baked content a critter is a record (`StaticMap::CritterBillet`: prototype, properties, hex and direction) and not an entity, so every call creates new critters from the same records. The returned IDs refer to the new critters and map items. They persist with the map until the project destroys them.
- **Clients.** The engine sends no runtime static items. A client script calls `Map.LoadRuntimeStaticItems(mapPid, destHex, idOffset)` or its area overload on its map view, which reads the same proto map's client bake (`{map}.fomap-bin-client`) and needs that proto map on the client; the client passes the server's `idOffset`, so every item gets the id the server gave it, and the same collisions reject the load. `Map.UnloadRuntimeStaticItems(runtimeStaticItemIds)` destroys those views and releases client field blocks inside the unloaded runtime static items' area that hold nothing, except blocks within one block of the current view, whose fields map sprites may reference for light.

`MapLoadsAndUnloadsContentOfOtherMaps` and `ClientMapLoadsAndUnloadsStaticItemsOfOtherMaps` own the contract.

## Line tracing

`LineTracer` works in `float64_t` coordinates relative to its start hex; a square-geometry trace takes each position from its step count, so rounding never accumulates along the line. Its angle-and-distance form finds the ray's end from a hex at the map origin with the start's column parity, then moves it back by whole cells. Rounding therefore depends neither on where a line lies nor on its length, and a line far out on a continent-sized map takes the same steps as near the origin.

`TraceLineInput`: `StartHex` toward `TargetHex`; `MaxDist` limits length (`0`: start/target distance), `Angle` sets direction, `CheckLastMovable` requests the last movable hex, `IsHexBlocked` stops tracing, optional `IsHexMovable` records move-valid cells. `TraceLineOutput`: completion, last-movable presence, pre-block/block/last-movable hexes. Uses: movement/pathfinding, visibility, shooting.

Under caller-held map cover, native `Map::GetMovableHexesInSight` / script `Map.GetMovableHexesInSight(origin, radius)` returns movable cells by ascending x/y with `GeometryHelper::GetDistance <= radius`. Negative radii or out-of-bounds origins throw. The origin skips tracing; others match scalar `TracePath(..., distance, 0.0f).PreBlock` via `PathFinding::TraceLine` + `Map::IsHexShootable`. Dynamic/manual/instance-static blockers are read anew, without caching. Visibility/vision/friendliness/sneak/privacy remain project-owned.

### Direction traces

`TraceDirectionInput`: `StartHex`, rendered `StartHexOffset`, `Dir`, line point (`RayHex` + `RayHexOffset`), `MaxSteps`, `Multihex`, `MapSize`, `CheckHex`, `Slide`. `PathFinding::TraceDirection()` picks the bracketing direction whose hex centre is nearest the line in `MovingContext`'s camera-projected plane, without re-aiming at rounded targets. Only `Passable` permits steps; gags/critters block. `TraceDirectionOutput`: steps, control steps, `EndHexOffset`:

- Without deviation: one segment ends projected onto the line. Its line point is the fresh start or whole run's start on extension; rounding never accumulates across plans.
- `Slide`: replace a blocked step with the free neighbour nearest the input angle, strictly within 90°; resume parallel from there. Steps advance without oscillation/backtracking. Slid traces use hex centres, a control step per side step, zero `EndHexOffset`. Perpendicular flat-wall input stops. A step off the map counts as blocked, so map edges stop without `Slide`, follow with it.

`MapView::TraceMoveWay()` adds map blocking; only the client's [direct-move controller](runtime/client.md#held-direction-movement) calls it.

## Movement contexts

On the server, hold cover for the critter and map. `StartCritterMoveToHex` in `Source/Scripting/ServerCritterScriptMethods.cpp` validates the request, searches and can stop a previous route even when the new one fails. Use a path query for a preview.

- Check `IsCompleted()` on the returned context immediately. A zero speed completes as `CantMove`. Speeds outside `0..65535` throw. For a moving leg, speed is distance per second in the map's projected pixel metric (`MovingContext::EvaluateSegment` applies `GetYProj()` to Y).
- If complete, read `GetCompleteReason()`. Already within range counts as `Success`. A busy exact target can give `HexBusy`, a length limit `HexTooFar` and no route `Deadlock`. Waiting for a future stop event for this request would stall the action.
- Otherwise observe `Game.OnCritterStopMoving`, verify the critter still belongs to the intended action and inspect `GetMovingState()`. A script can stop or replace a route. Recheck interaction conditions at the destination.

`Source/Common/Movement.h` defines movement state and interpolation:

- `MovingState` — completion/error reason.
- `MovingMetrics` — end hex, whole time, whole distance.
- `MovingProgress` — current hex, offset, direction, completion flag.
- `MovingRawProgress` — internal segment/progress data.
- `MovingContext` — ref-counted movement plan and runtime evaluator.

`MovingContext` stores:

- map size;
- speed;
- direction steps;
- control steps;
- start time and offset time;
- start/end hex and offsets;
- computed whole time/distance;
- completion state and block/pre-block hexes.

Key operations:

- evaluate: `EvaluateMetrics()`, `EvaluateProjectedHex()`, `EvaluateNearestPathHex()`, `EvaluatePathHexes()`, `EvaluateProgress()`, `EvaluateProgressAt()`;
- find the plan time of a place: `EvaluateNearestHexPlace()` for a hex of the route, `EvaluateHexPlaceBeside()` for a hex the route passes by, `EvaluateNearestPlace()` for any point, measured on the drawn line;
- advance time: `UpdateCurrentTime()`, `EnterNextHex()`, `FastForward()`;
- hold a plan at a boundary: `SetLeaseTime()`;
- mutate runtime state: `ChangeSpeed()`, `SetElapsedTime()`, `SetWholeTime()`, `Complete()`, `SetBlockHexes()`;
- sanity check: `ValidateRuntimeState()`.

Movement is therefore a reusable time-based plan, not just a list of positions. Client prediction, server correction, and script-visible movement data should all preserve that distinction.

A plan keeps two times. The clock (`GetRuntimeElapsedTime()`) tells how far the critter should be, the stored progress (`GetElapsedTime()`) how far its steps have been processed. Between them lies way the critter still owes. `EnterNextHex()` pays it back one hex at a time: it counts the steps made so far and returns the hex the next one leads to, so no hex is skipped even when the plan sets off from a place far ahead of the center of its first hex. `ChangeSpeed()` and `FastForward()` keep it owed, so a server that is behind with its work enters every hex of the route with its checks and triggers.

The critter's hex changes where the critter is drawn: once its drawn place passes the middle between the centers of two neighboring hexes of the segment. It does not matter how far off the center of its first hex the plan starts, so orders given one after another on the way never take the hex ahead of the picture. No step is made before the plan sets off, and all of them are made when it completes. The server sets the offset of a stepping critter together with its hex, before any reaction to the step. A trigger or a handler that stops the critter there leaves it at the edge it came over.

A server script gets a copy of the plan. `Critter.GetMovingContext()` and `Critter.MoveToHex()` return it as it is at that moment, and the copy does not follow later steps, speed changes or the stop. Ask the critter for the current state with `IsMoving()`, `GetMovingState()` or `GetLastMovingRevision()`, or take a new copy.

`_offsetTime` tells an observer how far a plan has already progressed: server-to-client movement includes it, while a client's initial move request does not. The server therefore starts the player's plan one uplink transit later than the client. On ordinary completion, the client reports its arrival and the server reconciles along that same plan before processing the next ordered request; see [Networking](authority-and-networking/#the-client-reports-a-movement-it-finished-predicting).

Server and client runtime processing keep `MovingContext` active regardless of game-defined critter state; the Engine has no life state of its own. Game scripts own state-based movement permissions, so a game can represent knockout falls, dead-body slides, or custom state movement while still relying on the same path, offset, and completion state machinery. Attached critters are still stopped by runtime processing because attachment is a transport/ownership relationship rather than a critter state.

On the server a movement step runs scripts: triggers, visibility events, `Game.OnCritterMoved` and the reactions to the `Hex`, `HexOffset` and `Dir` properties. When one of them stops or restarts the movement, the step ends there. The critter keeps the hex that it has reached, and the critters attached to it are placed there too. A stop writes 0 to `MovingSpeed`; when a reaction to that write starts another movement, `Game.OnCritterStopMoving` does not fire for the stop.

### Move destination index

Each server `Map` indexes the hexes its critters claim as move destinations, so a script can ask whether another critter is already heading to a hex without walking the map's critters. A critter claims the end hex of its active movement: `Critter::SetMoving` registers it and `Critter::StopMoving` releases it, whatever stopped the movement. A script may also claim one hex per critter with `Critter.ReserveMoveDestination(hex)` until `Critter.ClearMoveDestinationReservation()`. An AI planner uses the reservation for a destination that its route does not end on yet: the route has not started, or it ends short of the hex because of `cut`. A reservation belongs to the critter, is not persisted and is reported on whichever map the critter is on. `Map::AddCritter` indexes the critter's current claims and `Map::RemoveCritter` drops them, so a transfer, a teleport (which stops the movement) and destruction keep the index exact.

`Map.IsMoveDestination(hex, findType, ignoreCr)` reports whether a critter of this map that matches `findType`, other than `ignoreCr`, claims the hex. The find type filters by player ownership only; a critter claims its end hex whatever its game state, so a project that keeps a life state of its own filters the claimants by it. The query needs the map's cover. Claims change under the claiming critter's own cover while other critters of the map may be covered by other threads, so the index has its own lock (`Map::SetCritterMoveDestinations`). `Test_ServerMapOperations.cpp` covers movement, reservation, teleport, map change and destruction.

## Sparse field storage

`DynamicTwoDimensionalGrid` stores cells created by writes. `Resize` validates
the new bounds, visits only stored cells and erases those outside the new size.
Values inside the overlap remain intact; growth does not materialize missing
cells, and previously erased cells do not return. Its work scales with stored
cells rather than the old or new map area. `TwoDimensionalGrid` tests cover
shrink/grow preservation and removal independently of map geometry.

## Map loading

`Source/Common/MapLoader.h` declares this function inside namespace `MapLoader`.

```cpp
void Load(
    string_view name,
    string_view file_name,
    const string& buf,
    const EngineMetadata& meta,
    hash_resolver& hashes,
    const CrLoadFunc& cr_load,
    const ItemLoadFunc& item_load);
```

The loader parses a map buffer, uses `file_name` in source diagnostics, and calls engine/runtime-provided callbacks for critters and items:

- `CrLoadFunc(ident_t id, ptr<const ProtoCritter> proto, ptr<const map<string_view, string_view>> kv)`
- `ItemLoadFunc(ident_t id, ptr<const ProtoItem> proto, ptr<const map<string_view, string_view>> kv)`

`MapBaker` and Mapper use the parser for authored source. At runtime the server and client read their own baked binaries, checking the header with `MapLoader::ReadBakedFileHeader`. Rebuild both sides from the same source when the file version changes.

`MapLoader::EnumerateMaps(file_name, buf)` returns the map names declared by a source file without materializing their entities. Keep source-name diagnostics and multi-map enumeration covered when changing the parser.

Map resource production is adjacent to baking. For `MapBaker`, see [Baking Pipeline](content-pipeline/baking.md).

## Tests to inspect

Relevant tests include:

- `Source/Tests/Test_Geometry.cpp`
- `Source/Tests/Test_PathFinding.cpp`
- `Source/Tests/Test_Movement.cpp`
- `Source/Tests/Test_MapLoader.cpp`
- `Source/Tests/Test_MapBaker.cpp`
- `Source/Tests/Test_ServerMapOperations.cpp`
- `Source/Tests/Test_AngelScriptServerMapOperations.cpp`

## Change routing

- Coordinate/value-type changes: `Source/Common/Geometry.*` and generated metadata docs.
- Line tracing: `Source/Common/LineTracer.*` and `Source/Common/PathFinding.*`.
- Path search and blocking behavior: `Source/Common/PathFinding.*` plus caller-provided blocker callbacks.
- Movement interpolation/state: `Source/Common/Movement.*`.
- Client 2D walk/run presentation over movement interpolation: [Sprite Root Motion](../how-to/content/sprite-root-motion.md).
- Map file parsing: `Source/Common/MapLoader.*`.
- Map resource baking: `Source/Tools/MapBaker.*` and [Baking Pipeline](content-pipeline/baking.md).
- Runtime map entity behavior: [Server Runtime](runtime/server.md), [Client Runtime](runtime/client.md), and [Entity Model](entity-and-property-model/).

## Validation checklist

1. Run movement/path/map-loader tests relevant to the changed algorithm.
2. Test both direct and multihex movement if blocker logic changes.
3. Validate `FO_GEOMETRY` assumptions when changing directions/projection.
4. Validate map loading with real baked map resources from an embedding project when parser behavior changes.
5. If movement state is replicated, validate network and client/server behavior; update [Networking](authority-and-networking/) if packet/property flow changes.
6. If script-visible movement APIs change, update [GeneratedApiAndMetadata.md](../reference/metadata/index.md) and [Nullability.md](../../Nullability.md) if signatures/nullability changed.
