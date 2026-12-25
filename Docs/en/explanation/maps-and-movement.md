---
layout: default
title: Maps, Movement, and Geometry
locale: en
document_id: maps-movement-geometry
permalink: /Docs/en/explanation/maps-and-movement.html
---

# Maps, Movement, and Geometry

Engine geometry/movement owners: `Source/Common/Geometry.*`, `LineTracer.*`, `Movement.*`, `PathFinding.*`, `MapLoader.*`, map bakers and tests.

For `.fomap` sections, placement identity/ownership, Mapper round-trips, side-specific baking and runtime materialization, see [Map Format](../how-to/content/map-format.md).

## Ownership model

Engine owns coordinate types, path algorithms, interpolation and file loading. Projects own maps, blockers, encounter rules and gameplay navigation/quests.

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
- `FO_GEOMETRY == 2` — eight directions: the six above plus south and north.

`GameSettings::MAP_DIR_COUNT` participates in direction normalization. When changing geometry, inspect compile-time geometry settings, generated value types, path-finding tests, and any rendering code that projects map positions.

`mdir` stores normalized angles and `hdir` stores discrete map directions. Use the shared conversion helpers when moving or reversing directions: square builds place the north direction at angle `0`, so hand-written angle bucketing must handle wraparound at `360`/`0`.

`MapView::RebuildMapOffset` keeps the camera center visible when reversing or combining axes on large maps. Negative X uses west; alternating positive Y uses south-east/south-west, negative Y north-east/north-west, in both geometries.

## Map camera projection

The map camera uses a world frame of `+X` right, `+Y` up, and `+Z` map-south, with one world unit equal to one pixel of hex spacing. Its parallel projection tilts the world around X by `MAP_CAMERA_ANGLE` (`arcsin(sqrt(3)/4)`): ground northing is foreshortened by `sin(angle)` and elevation by `cos(angle)`. Anchoring a ground point at `z = legacy_y / sin(angle)` makes `ProjectWorldToMap` reproduce the legacy `GetHexPos` position at elevation zero.

`ProjectWorldToMap` is the reference form without scroll or zoom. It returns map-space pixels in `.x/.y` and view depth in `.z`; larger depth is nearer the camera. Its `(.y, .z)` result is an orthonormal rotation of world `(Z, Y)`, not a shear.

`MakeMapCameraView` is the GPU form with scroll, zoom, and a `yaw_deg` orbit around the vertical axis. At zero yaw it reproduces `(ProjectWorldToMap(world).xy - scroll) * zoom` with unchanged depth. The backend ortho composes over this matrix, so sprites, 3D models, and particles share one world-to-clip transform. Map sprites also write world depth with `DepthFunc = LessEqual`; CPU painter order still handles blended layers while the shared depth buffer resolves cross-type occlusion. `Test_Geometry.cpp` pins both projection forms against each other and against `GetHexPos`. It also pins `GetHexOffset(from, to) == GetHexPos(to) - GetHexPos(from)`, which makes a view-origin change a uniform pixel translation; `MapView` relies on that identity when shifting cached light primitives during scroll.

## Geometry helper responsibilities

`GeometryHelper` is a static utility class. It owns coordinate projection and directional math such as:

- map hex/tile to projected screen/map coordinate conversion: `GetHexPos()`, `GetHexPosCoord()`, `GetHexOffset()`;
- hex/offset canonicalization: `NormalizeHexOffset()` rewrites a projected point to the nearest in-bounds hex plus a small local offset;
- axial-coordinate helpers: `GetHexAxialCoord()`, `GetAxialHexes()`;
- distance and direction: `GetDistance()`, `GetDistanceToHexes()` (nearest of a hex set), `FindNearestHexes()` (nearest pair of two hex sets), `GetBodyContactHex()` (hex of a multihex body nearest to a target), `GetHexDir()`, `GetDirAngle()`, angle-difference helpers;
- radius and line/circle checks: `HexesInRadius()`, `IntersectCircleLine()`;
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
  `MapManager` and `MapView` use `Geometry.PathFindCritterDetour` (default `12`).
- `Cut` — stop when route is within this distance of target; `0` requires exact target.
- `Multihex` — radius for multihex actors.
- `FreeMovement` — enables the line-tracer optimization for control steps and the continuous sub-hex end offset (see below).
- `CheckTarget` — optional exact-goal predicate for multi-target searches. When set, it replaces
  the single `ToHex` / `Cut` goal check; the nearest reachable goal is returned in `NewToHex`.
- `CheckHex` — callback returning block/defer status.
- `CheckStop` — optional predicate for a hex the route may cross but not end on. When no hex within `Cut` may end the
  route, or no way leads to those that may, it ends on one of the nearest hexes that may, counted in steps on foot from
  the refused goals and at most eight of them. A hex behind a wall or a closed door therefore never stands in for the
  goal; with none in reach the result is `NoWay`. `CheckTarget` searches ignore the substitution.
- `CheckGround` — optional companion of `CheckStop`: the `CheckHex` answer with critters left out. Those steps on foot are
  counted over it, so a crowd around the goal or the start does not hide the nearest hex. Without it `CheckHex` is asked.
- `EnclosureProbeLimit` — reverse-flood budget; `0` disables it. `MapManager`/`MapView` use `Geometry.PathFindEnclosureProbe` (default `1024`).

`FindPathOutput` returns a result, direction steps, control steps, the (possibly cut-adjusted) `NewToHex`, and `EndHexOffset` (concrete `ipos16`, zero when FreeMovement is off).

Client `Map.GetPath(critter, target, cut)` and `GetPathLength` use the same
native search at every distance. `cut` measures the center's distance to the
target; `Multihex` checks the moving body's clearance and does not add a stopping
radius. With cut zero, a nearby reachable target still requires every step to
its center. The same hex and a blocked target both have length zero; the path
and its reported length agree. `Test_ClientMapPaths.cpp` exercises these script
exports with a real client map and multihex critter.

For non-adjacent hexes, the client `Map.GetPath(fromHex, toHex, cut, gagCallback)`
overload applies `cut` and the gag predicate in one native search. A permitted gag
may be crossed even when the ordinary physical route is blocked; a refused gag
or a solid non-gag blocker still prevents that route. Cut zero reaches the exact
target, a positive cut stops within the requested distance, and a start already
within that distance needs no movement. Negative cut follows native zero-cut
normalization. The existing adjacent-hex shortcut is unchanged. The native client
map tests exercise the exported callback, real script-function argument/return
conversion and a complete wall barrier, separately from core path-finding tests.

`MapManager::FindPathToAny()` builds an indexed target set and supplies it through `CheckTarget`,
so a server caller can find the nearest reachable exact target with one search instead of launching a
full path search for every candidate. The server script `Map.FindPathToAny(...)` overloads expose
the same operation for a raw start hex or a critter and return both the selected target and route
length through output arguments.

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
around the whole building. This replaces the former rule that charged more than
any critter-free route: a ring of critters no longer makes the search exhaust a
large free region before considering a route through them.

For a single `ToHex`/`Cut` goal, the search checks the goal disk before its first
step. A hex occupied by a critter may be crossed at its detour cost but is not a
stopping point while any goal hex is `Passable` or `DeferGag`. If every goal is
blocked or occupied and at least one is occupied, the route may stop on an
occupied goal. A `CheckTarget` multi-target search has no goal disk and accepts
its selected target as given. A caller that must never end on another critter
passes `CheckStop`, as movement does under the
[critter blocking settings](#critters-that-hold-their-hex).

A goal farther than `MaxLength` even by straight-line distance returns
`TooFar` without asking `CheckHex`. Other hexes whose route length plus
remaining distance exceeds the limit are not entered. Exhausting a truncated
search returns `TooFar`; closing the whole reachable region returns `NoWay`.
The engine caches each single-hex `CheckHex` answer, while multihex footprints
are checked for the entry direction, so an actor can enter the same center hex
from one side but not another.

After finding the cheapest goal, the search settles all equally cheap choices
and backtracks along the straightest cheapest route. For equally cheap goals
within `Cut`, it prefers the one nearest the direct start-to-target line. The
cost-bucket open list preserves deterministic route selection across platforms.

For one target, the probe floods back from its `Cut` radius over non-`Blocked` hexes. A closed region short of the start means `NoWay`; budget exhaustion resumes forward search. `FindPathToAny()` is not probed. Early success pays no probe cost.

`MapManager::FindPath(max_length)` uses `Geometry.MaxPathFindLength` for `0`, caps positives, and rejects negatives. Server `Critter.MoveToHex(..., maxPathLength, ...)` returns `HexTooFar` beyond the bound. Use it to avoid purposeless detours.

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

Callers supply `ToHexOffset` and consume `EndHexOffset` directly: on the client through
`MapView::FindPath` plus the cut-aware `Critter.MoveToHex(hex, cut, hexOffset, speed)` script
overload; on the server through `MapManager::FindPath` plus
`Critter.MoveToHex(hex, cut, endHexOffset, speed)`. The resolved offset travels in the existing
`SendCritterMove` end-offset field (a concrete `ipos16`), so client prediction and server
authority stop at the same continuous point and there is no protocol change.

## Blocking model

`HexBlockResult` expresses path-finding priority:

- `Passable` — hex can be used.
- `Blocked` — permanent blocker.
- `DeferGag` — gag item, passable at the cost of ten extra steps.
- `DeferCritter` — critter, passable for `CritterDetour` extra cost; a stopping point only if no goal hex is free.

For multihex actors, `CheckHexWithMultihex()` checks the directional front arc and returns the worst blocker result across checked hexes.

When gameplay code changes blocker semantics, update the callback provider and tests; do not bake game-specific blocking rules into the generic path algorithm.

### Critters that hold their hex

By default critters share hexes freely: a critter with `PathfindingObstacle` only makes a route through it dearer. Two
independent settings, both off by default, close its hex to others:

| Setting | Rule |
| --- | --- |
| `Geometry.CritterBlockStop` | A critter does not end its movement on a hex where another obstacle critter rests. Walking through one stays allowed. |
| `Geometry.CritterBlockPass` | A critter does not enter a hex another obstacle critter holds, resting or walking. |

Both compare whole `Multihex` bodies. An attached critter holds no hex and is held by none. A critter without
`PathfindingObstacle` neither blocks nor is blocked, so the project decides with that flag whether the dead or the flying
take part. Critters that share a nonzero `MovementGroup` pass through each other, and so do two whose bodies already
overlap. A critter the mover does not see is walked through: a refused step would give it away.

**Searching for a way.** A resting critter next to the mover is a wall for its first step, and so is every resting
critter the same movement has already run into, or two standers would send it to and fro between them. Any other critter
keeps the finite `Geometry.PathFindCritterDetour` price, because it may be gone by the time the route gets there. The
route ends on the nearest hex it may stop on, and it avoids ending on a trigger unless the target is one. When critters
alone close the way, a server `Critter.MoveToHex` completes with `MovingState.GagCritter`; an immediate `Success` means
nothing nearer to the goal is free. The client knows no hidden triggers, so its plan names the hex that was ordered, and
the server ends a plan led aside from that hex before a trigger nobody ordered.

**Meeting on the way.** The server checks each hex as the plan enters it. Two critters bound for each other's hexes,
with no way round, pass through each other at once, so a corridor one hex wide never locks two walkers. On the last step
only the ordered hex counts as a way round, so two neighbours can swap places. A third critter on that hex closes it as
usual. Any other closed hex takes the plan's progress back to the border, where it waits up to
`Geometry.CritterBlockGraceMs` for a critter that walks; a player's plan waits for a resting one as well, since the
player may have turned away already. The plan's clock runs on, so it catches up when the hex opens. After the wait:

- a plan the server made is led round over a way at most `Geometry.PathFindCritterDetour` steps longer than the rest; it
  opens only the doors the plan already had on its way, and ends with `Success` where its target is taken and nothing
  nearer to it is free;
- a player's plan is the player's to turn, so it ends at the hex centre with `MovingState.GagCritter`;
- a plan marked with `MovingContext.SetEndAtCritter(true)` always ends there. Use it for a flight or a throw, which must
  neither turn nor pass through anybody.

**Telling who is in the way.** `Critter.MovementBlocker` names the critter a way ended at until the next movement starts,
and `Game.OnCritterWayBlocked(cr, blocker)` fires on the server each time that happens, so a script can make the blocker
step aside. A client that foresees the closed way never sends the move; it reports the blocker instead, and the server
checks the report before it raises the same event. `MovingState.HexBusy` is never used for critters.

**Placing.** Spawning and transfers with a search radius pick the hex they always picked. When a critter holds it, the
nearest free one is taken instead, counted on foot within the same radius and never on a trigger the first hex did not
have; a taken one is used when nothing around is free. A critter without `PathfindingObstacle` stays where it was
placed. Two critters that still rest on one hex under `Geometry.CritterBlockStop`, such as a revived body or a
dismounted rider, are parted: the one that came or changed last walks up to six steps to the nearest free hex and keeps
off triggers on the way.

**Prediction.** The client applies the same settings to the player's critter, so server and client must be built with
the same values. The player sees others one downlink late and is played on the server one uplink later, so the client
judges a hex by who holds it one round trip after the player's critter reaches it. It never predicts another critter
past the player's own hex. When the hex ahead will be closed, the client turns or ends the plan itself before the server
would correct it. A stopped critter's offset can reach into the next hex; when a critter stands there, the client leaves
it on its own hex and pulls the offset back inside, where the server has it. What it cannot foresee, such as another player's
sudden turn, comes back as an ordinary position correction. An order sent while such a correction was on its way is
[known by the number it names](authority-and-networking/index.md#an-order-names-the-correction-it-was-given-after) and
is not played: the critter stays where the correction put it, and the player orders again.

`Test_ServerMoveReconciliation.cpp` covers the server rules and `Test_ClientMapPaths.cpp` the client's look-ahead.

Server-side `Map::IsHexMovable()` / `IsHexShootable()` combine two grids: the map's own `Field`, recomputed by `RecacheHexFlags()` from dynamic items and manual blocks, and the static `StaticMap::Field` for the same hex. The static half is read through `Map::GetStaticField()`, which is where per-instance static item removal is applied — see below.

Map item blocking flags are cached across the item's entire registered footprint:
the origin, `MultihexMesh` cells and the lines expanded from each origin, as
[resolved from the item and its sprite geometry](#item-direction-and-footprint).
Changes to `NoBlock`, `ShootThru`, `IsGag` or `IsTrigger` recache all those fields.
Recaching only the sprite origin leaves stale server blockers after a wide door
opens even when the client already admits the route. The `MapHexOperations`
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
footprint hexes. The critter's multihex radius is still subtracted where it was
before. The signatures are unchanged and nothing fails to compile or bake, so
the results of existing calls change for every item that has `MultihexLines`,
`MultihexMesh` or baked sprite geometry; items without any keep their results.
Find affected call sites by searching scripts for `GetDistance(` calls that take
an `Item` or `StaticItem`. The server adds `Game.GetDistance` overloads for a critter
and a `StaticItem` in both orders.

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

`Map.CheckPlaceForItem` (both overloads) and the native
`Map::IsValidPlaceForItem` are removed, and a script that calls them fails to
compile: AngelScript reports `No matching signatures to
'Map::CheckPlaceForItem(...)'`, Managed C# reports `CS1061`. The old check
answered whether `IsHexMovable(hex)` held and no critter stood on the cells of the
prototype's `MultihexLines` walked from `hex`, ignoring `MultihexMesh`, the sprite
geometry and the direction. For the `hstring` overload resolve the prototype with
`Game.GetProtoItem(pid)` first, and pass the prototype's own `proto.Dir`. For a
prototype without mesh and sprite geometry the footprint beyond the origin is
exactly its line cells, so the equivalent is, in AngelScript, `mpos[] fp =
map.GetItemFootprintHexes(proto, hex, proto.Dir); bool ok = map.IsHexMovable(fp[0]);
for (uint i = 1; ok && i < fp.length(); i++) { ok =
map.GetCrittersOnHex(fp[i], CritterFindType::Any).length() == 0; }` and, in
Managed C#, `List<mpos> fp = ...; bool ok = map.IsHexMovable(fp[0]); for (int i = 1;
ok && i < fp.Count; i++) { ok = map.GetCrittersOnHex(fp[i],
CritterFindType.Any).Count == 0; }`. With a mesh or sprite geometry the same
code also covers those cells, which is the new footprint. Requiring `IsHexMovable` for every footprint
hex is a stricter policy, not the old check. The full migration record is in the
[changelog](../reference/changelog.md).

## Static item removal

Baked static items live in `StaticMap` (`Source/Server/StaticMap.h`), which `MapManager` keys by `ProtoMap` and shares across **every** live instance of that map. A map instance can still drop individual static items, and it does so without touching that shared data.

**Removal is one-way for the life of the map instance.** `RemovedStaticItemIds` only ever grows: scripts read the property but cannot write it, and its only writer, `Map::RemoveStaticItem()`, appends an id and never takes one out. Do not expect an item to reappear on maps players already have loaded — the live client path is only ever told to drop a static item, never to build one back. `MapManager::RegenerateMap()` regenerates map *content* and leaves removals in place; a map that needs its static layer whole again is a new map instance.

The mechanics:

- `Map::RemovedStaticItemIds` (`Common PublicSync Persistent`, without `Mutable`) is the stored list. It is the whole contract: persistence, client sync, and script visibility all follow from the property.
- `Map` derives three caches from it in `RefreshRemovedStaticItems()` → `RebuildStaticOverlay()`: the removed-id set, a `vector` of the surviving static items, and a `StaticMap::Field` override for each hex a removed item covered. All three stay empty while the map keeps every baked item, so an untouched map reads the shared grid with no extra indirection.
- `Map::RemoveStaticItem()` owns the append-only rule: it refuses a runtime static item, returns `false` for an id already in the list, and otherwise appends the id and rebuilds the caches itself.
- `Map::GetStaticField()` returns the override when one exists, otherwise a non-empty field of the map's [runtime static items](#runtime-map-content), otherwise the shared cell. Every static query (`GetStaticItem`, `GetStaticItemOnHex`, `GetStaticItems`, `GetStaticItemsOnHex`, `GetStaticItemsInRadius`, `GetTriggerStaticItemsOnHex`, `IsTriggerStaticItemOnHex`) and both blocking queries go through it, so a removed item is gone from movement, shooting, triggers, and lookup alike.
- `StaticMap::ForEachItemHex()` gives the hexes an item covers, and the private `StaticMap::ApplyItemToField()` adds an item to a field for the loader (`AddStaticItem()`), for the overlay rebuild (`BuildFieldWithout()`, `MergeFieldInto()`) and for unloading runtime static items (`RemoveStaticItems()`), so none of them can disagree about which hexes an item contributes to or what blocking it implies.
- `StaticMap::Field::ScrollBlocked` exists for this rebuild. The loader's scroll-block pass writes `MoveBlocked` with no owning item, so an override rebuilt purely from the surviving items would silently open the map border; the rebuild seeds `MoveBlocked` from `ScrollBlocked` first.
- Baked static items carry the `ident_t` their map file authored, read with the map's content on first use (`MapManager::ReadStaticMap()`); runtime static items carry that id plus their load's `idOffset`. That id is what `GetStaticItem()` looks up and what the client's `ItemHexView` carries; the removal list records baked ids only.

`EntityManager::CallInit(Map, bool)` builds the overlay once per map — that hook covers both a freshly created map and one restored from the database. At runtime the list changes only through `RemoveStaticItem()`, which rebuilds the overlay after appending the id.

On the client there are exactly two paths, and the map view holds no state of its own for this. `ContinueStaticDataLoading()` skips an id in the removed list outright, so the item is never constructed, fielded, drawn, or indexed — the record is still walked past, because the baked entries are variable length and the reader has no index to seek with. `ClientEngine::OnSetMapRemovedStaticItems` calls `MapView::ApplyStaticItemRemovals()`, which destroys the now-removed views through the ordinary `DestroyItems()` path. There is no third path: nothing on the client ever rebuilds a static item on a loaded map.

## Runtime map content

A map instance can take in the content of other proto maps while it runs and give the static part back later. Projects use this to stream a large map in pieces, to compose a map from reusable parts or to place a prefab into a running map; which content goes where and when belongs to project scripts.

- **Baked content on demand.** `MapManager::LoadFromResources()` only checks that every `.fomap-bin-server` has its proto map. `MapManager::GetStaticMap()` reads a proto map's baked content (`ReadStaticMap()`, on the requesting thread) when a map instance, `LoadRuntimeStaticItems`, `GenerateContent` or `Game.GetStaticItemsForProtoMap` first needs it, and caches it. The pending read is cached at once, so concurrent first requests for one map wait for a single read and share its result; a failed read is dropped and the next request reads the file again. `Game.LoadStaticMap(mapPid, asyncLoad)` and `Game.LoadStaticMaps(mapPids, asyncLoad)` read one or several maps ahead: on the calling thread when the flag is false, otherwise on worker threads (each with its own sync context), returning at once; a request for a map being read waits for its read, and `Game.IsStaticMapLoaded(mapPid)` reports a finished one. `ClearStaticMaps()` waits for background reads before the manager goes away. `Game.UnloadStaticMap(mapPid)` frees it and returns whether it is unloaded: false while it is being read or while a map instance of that proto exists, because an instance reads its proto's content through a plain pointer. A damaged map file is therefore reported on first use, not at startup.
- **Runtime static items.** `Map.LoadRuntimeStaticItems(mapPid, destHex, idOffset)` (`MapManager::LoadRuntimeStaticItems()`) copies the source's static items into the map as its runtime static items, with `Hex` and `MultihexMesh` moved so that the source's first hex lands at `destHex`; every copy must land on the map. `Map.LoadRuntimeStaticItems(mapPid, destHex, sourceHex, sourceSize, idOffset)` copies only the items whose hex lies in that area of the source, which must lie inside the source map, and the area's first hex lands at `destHex`; the shorter form is this with the whole source map. Each copy's id is its baked id plus `idOffset`. A collision is an error that rejects the whole load before the map changes: a copy id that overflows, is zero, repeats or is already used by the map's baked or runtime static items. Choose `idOffset` per placement, outside the range of baked ids and entity ids (`Server.EntityStartId`), so the client can reproduce it. Copies keep the source's bound static and trigger scripts and live in a per-instance sparse `StaticMap` of the map's size (`Server.MapInstanceGridType`). They are not persisted: a restored map has only its baked static items, and the project loads its content again.
- **Queries and blocking.** `Map::GetStaticField()` reads an override first, then a non-empty runtime field, then the baked field. Where baked and runtime static items share a hex, `RefreshStaticFieldOverride()` merges them into an override, so every static query, both blocking queries and triggers see both. `GetStaticItems()` returns the baked or the runtime list directly when only one is non-empty, and otherwise a joined list without removed items. `HasStaticItem()` and `GetStaticItem()` cover runtime static items, and `IsRuntimeStaticItem()` tells them apart. `RemoveStaticItem()` refuses a runtime static item, because the removal list persists baked ids only.
- **Unloading.** `Map.UnloadRuntimeStaticItems(runtimeStaticItemIds)` accepts only ids of this map's runtime static items. `StaticMap::RemoveStaticItems()` rebuilds each covered field from the remaining items and releases fields left with no item and no scroll block.
- **Critters and dynamic items.** `Map.GenerateContent(mapPid, destHex)` creates the source's critters, map items and the items inside them the way `GenerateMapContent()` fills a new map, with the source's first hex at `destHex`, after checking that all of them land on the map. It returns the ids of the created critters and map items; they are ordinary entities that persist with the map until the project destroys them.
- **Clients.** The engine sends no runtime static items. A client script calls `Map.LoadRuntimeStaticItems(mapPid, destHex, idOffset)` or its area overload on its map view, which reads the same proto map's client bake (`{map}.fomap-bin-client`) and needs that proto map on the client; the client passes the server's `idOffset`, so every item gets the id the server gave it, and the same collisions reject the load. `Map.UnloadRuntimeStaticItems(runtimeStaticItemIds)` destroys those views and releases client field blocks inside the unloaded runtime static items' area that hold nothing, except blocks within one block of the current view, whose fields map sprites may reference for light.

`MapLoadsAndUnloadsContentOfOtherMaps` and `ClientMapLoadsAndUnloadsStaticItemsOfOtherMaps` own the contract.

## Line tracing

`LineTracer` works in `float64_t` coordinates relative to its start hex; a square-geometry trace takes each position from its step count, so rounding never accumulates along the line. Its angle-and-distance form finds the ray's end from a hex at the map origin with the start's column parity, then moves it back by whole cells. Rounding therefore depends neither on where a line lies nor on its length, and a line far out on a continent-sized map takes the same steps as near the origin.

`TraceLineInput`: `StartHex` toward `TargetHex`; `MaxDist` limits length (`0`: start/target distance), `Angle` sets direction, `CheckLastMovable` requests the last movable hex, `IsHexBlocked` stops tracing, optional `IsHexMovable` records move-valid cells. `TraceLineOutput`: completion, last-movable presence, pre-block/block/last-movable hexes. Uses: movement/pathfinding, visibility, shooting.

Under caller-held map cover, native `Map::GetMovableHexesInSight` / script `Map.GetMovableHexesInSight(origin, radius)` returns movable cells by ascending x/y with `GeometryHelper::GetDistance <= radius`. Negative radii or out-of-bounds origins throw. The origin skips tracing; others match scalar `TracePath(..., distance, 0.0f).PreBlock` via `PathFinding::TraceLine` + `Map::IsHexShootable`. Dynamic/manual/instance-static blockers are read anew, without caching. Visibility/vision/friendliness/sneak/privacy remain project-owned.

### Direction traces

`TraceDirectionInput`: `StartHex`, rendered `StartHexOffset`, `Dir`, line point (`RayHex` + `RayHexOffset`), `MaxSteps`, `Multihex`, `MapSize`, `CheckHex`, `Slide`. `PathFinding::TraceDirection()` picks the bracketing direction whose hex centre is nearest the line in `MovingContext`'s camera-projected plane, without re-aiming at rounded targets. Only `Passable` permits steps; gags/critters block. `TraceDirectionOutput`: steps, control steps, `EndHexOffset`:

- Without deviation: one segment ends projected onto the line. Its line point is the fresh start or whole run's start on extension; rounding never accumulates across plans.
- `Slide`: replace a blocked step with the free neighbour nearest the input angle, strictly within 90°; resume parallel from there. Steps advance without oscillation/backtracking. Slid traces use hex centres, a control step per side step, zero `EndHexOffset`. Perpendicular flat-wall input stops. Map edges stop without `Slide`, follow with it.

`MapView::TraceMoveWay()` adds map blocking; only the client's [direct-move controller](runtime/client.md#held-direction-movement) calls it.

## Movement contexts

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

- evaluate: `EvaluateMetrics()`, `EvaluateProjectedHex()`, `EvaluateNearestPathHex()`, `EvaluatePathHexes()`, `EvaluateProgress()`;
- look ahead of the stored progress: `EvaluateStepsTaken()`, `EvaluateNextStep()`, `EvaluateHexesAhead()`;
- advance time: `UpdateCurrentTime()`, `UpdateCurrentTimeToNextHex()`;
- wait at a closed hex: `WaitBeforeNextHex()` takes the progress back and measures the wait, `EndWait()` ends it;
- mutate runtime state: `ChangeSpeed()`, `Complete()`, `SetBlockHexes()`;
- sanity check: `ValidateRuntimeState()`.

Movement is therefore a reusable time-based plan, not just a list of positions. Client prediction, server correction, and script-visible movement data should all preserve that distinction.

`_offsetTime` tells an observer how far a plan has already progressed: server-to-client movement includes it, while a client's initial move request does not. The server therefore starts the player's plan one uplink transit later than the client. On ordinary completion, the client reports its arrival and the server reconciles along that same plan before processing the next ordered request; see [Networking](authority-and-networking/#the-client-reports-a-movement-it-finished-predicting).

Server and client runtime processing keep `MovingContext` active regardless of game-defined critter state; the Engine has no life state of its own. Game scripts own state-based movement permissions, so a game can represent knockout falls, dead-body slides, or custom state movement while still relying on the same path, offset, and completion state machinery. Attached critters are still stopped by runtime processing because attachment is a transport/ownership relationship rather than a critter state.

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

`Source/Common/MapLoader.h` exposes `MapLoader::Load()`:

```cpp
static void Load(
    string_view name,
    string_view file_name,
    const string& buf,
    const EngineMetadata& meta,
    HashResolver& hash_resolver,
    const CrLoadFunc& cr_load,
    const ItemLoadFunc& item_load);
```

The loader parses a map buffer, uses `file_name` in source diagnostics, and calls engine/runtime-provided callbacks for critters and items:

- `CrLoadFunc(ident_t id, ptr<const ProtoCritter> proto, ptr<const map<string_view, string_view>> kv)`
- `ItemLoadFunc(ident_t id, ptr<const ProtoItem> proto, ptr<const map<string_view, string_view>> kv)`

This keeps file parsing generic while letting server/tools decide how loaded critters/items become live entities or editor objects.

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
- `Source/Tests/Test_ServerMoveReconciliation.cpp`
- `Source/Tests/Test_ClientMapPaths.cpp`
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
