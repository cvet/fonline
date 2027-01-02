---
layout: default
title: Client Runtime
locale: en
document_id: client-runtime
permalink: /Docs/en/explanation/runtime/client.html
---

# Client Runtime

> Engine-owned documentation. This page describes reusable client runtime behavior in `Source/Client/`; game UI policy, gameplay rules, and concrete content remain in the embedding project.

## Purpose

The client runtime turns baked resources, server state, local input, and scripts into the player-facing game view. It does not own game design decisions. Instead, it provides the reusable engine pieces that a game project drives through scripts, configuration, resources, and server messages.

Read this page together with:

- [Entity Model](../entity-and-property-model/) for the entity/property/prototype model that client views wrap.
- [Maps, Movement, and Geometry](../maps-and-movement.md) for map positions, path finding, line tracing, and movement contexts.
- [Image And Sprite Formats](../../how-to/content/image-format.md) for image import, FOFRM composition, baked sprite loading, atlases, and cache behavior.
- [Font Formats And Text Layout](../../how-to/content/font-format.md) for TrueType face binding, the default font, colored faces, the bitmap-font converter, text layout, rendering flags, and inline colors.
- [Sprite Root Motion](../../how-to/content/sprite-root-motion.md) for 2D per-frame offsets and movement-driven walk/run cycle alignment.
- [Video.md](../../how-to/content/video.md) for experimental Ogg/Theora resources, script-owned playback, memory, and visible validation.
- [Networking](../authority-and-networking/) for command buffers, transports, and property sync.
- [Embed the Agent Host](../../how-to/project/agent-host.md) for the optional development endpoint that a client can carry (`ClientEngine::GetAgentHost()`).
- [Frontend and Rendering](../rendering/) for platform windows, input, audio, and renderer backends.
- [Web Build, Packaging, and Browser Debugging](../../how-to/platforms/web-debugging.md), [Android Build, Packaging, and Device Debugging](../../how-to/platforms/android-debugging.md), and [Native, AngelScript, and Managed C# Debugging](../../troubleshooting/debugging.md) for platform-specific validation flows.

## Source paths inspected

- `Source/Client/Client.h`
- `Source/Client/Client.cpp`
- `Source/Client/ClientMainLoop.cpp`
- `Source/Client/ClientConnection.h`
- `Source/Client/ClientConnection.cpp`
- `Source/Client/ResourceManager.h`
- `Source/Client/ResourceManager.cpp`
- `Source/Client/FontManager.h`
- `Source/Client/FontManager.cpp`
- `Source/Client/FontRasterizer.h`
- `Source/Client/FontRasterizer.cpp`
- `Source/Client/MapView.h`
- `Source/Client/MapView.cpp`
- `Source/Scripting/ClientMapScriptMethods.cpp`
- `Source/Scripting/ClientGlobalScriptMethods.cpp`
- `Source/Scripting/Managed/ManagedScriptBackend.cpp`
- `Source/Client/CritterView.h`
- `Source/Client/CritterHexView.h`
- `Source/Client/ItemView.h`
- `Source/Client/ItemHexView.h`
- `Source/Client/LocationView.h`
- `Source/Client/PlayerView.h`
- `Source/Client/DefaultSprites.h`
- `Source/Client/DefaultSprites.cpp`
- `Source/Client/SpriteManager.h`
- `Source/Client/SpriteManager.cpp`
- `Source/Client/TextureAtlas.h`
- `Source/Client/TextureAtlas.cpp`
- `Source/Client/ModelAnimation.h`
- `Source/Client/ModelAnimation.cpp`
- `Source/Client/ModelBakedData.h`
- `Source/Client/ModelBakedData.cpp`
- `Source/Client/ModelManager.h`
- `Source/Client/ModelManager.cpp`
- `Source/Client/ModelInstance.h`
- `Source/Client/ModelInstance.cpp`
- `Source/Client/ModelInformation.h`
- `Source/Client/ModelInformation.cpp`
- `Source/Client/ModelHierarchy.h`
- `Source/Client/ModelHierarchy.cpp`
- `Source/Client/ModelSprites.h`
- `Source/Client/ModelSprites.cpp`
- `Source/Client/ModelSpriteLayout.h`
- `Source/Client/ModelSpriteLayout.cpp`
- `Source/Common/AnimationInfo.h`
- `Source/Common/AnimationInfo.cpp`
- `Source/Common/ModelBounds.h`
- `Source/Common/ModelBounds.cpp`
- `Source/Client/ParticleSprites.h`
- `Source/Client/ParticleSprites.cpp`
- `Source/Client/RenderTarget.h`
- `Source/Client/RenderTarget.cpp`
- `Source/Tests/Test_ClientEngine.cpp`
- `Source/Tests/Test_AngelScriptClientEngine.cpp`
- `Source/Tests/Test_ClientRuntimeApi.cpp`
- `Source/Tests/Test_ClientDataValidation.cpp`
- `Source/Tests/Test_ClientServerIntegration.cpp`
- `Source/Tests/Test_ModelBaker.cpp`
- `Source/Tests/Test_ModelAnimationRuntime.cpp`

## Runtime owner: `ClientEngine`

`ClientEngine` in `Source/Client/Client.h` is the central client-side engine object. It derives from `BaseEngine` and `AnimationResolver`, owns the high-level client lifecycle, and exposes event hooks used by client scripts.

Major responsibilities:

- initialize and shut down the client runtime;
- run the per-frame `MainLoop()`;
- process application input events;
- connect and disconnect from a server through `ClientConnection`;
- create, register, unregister, and look up client-side entities by id;
- receive and apply network messages for critters, items, maps, custom entities, time sync, movement, actions, and properties;
- own client-facing managers such as sprites, effects, fonts, sounds, video playback, resources, cache storage, and render targets;
- raise engine events such as `OnStart`, `OnLoop`, `OnConnected`, `OnDisconnected`, render-map stages, input events, entity in/out events, and map load/unload events.

`ClientEngine` is intentionally broad: it is the composition root where Common-layer data (`Entity`, properties, prototypes, networking buffers) meets Frontend-layer services (`Application`, render, input, audio) and game scripts. Game-facing media contracts are documented separately in [Audio.md](../../how-to/content/audio.md) and [Video.md](../../how-to/content/video.md).

## Client lifecycle

Follow `Source/Client/ClientMainLoop.cpp` for the application loop shared by
the executable and runtime library. An embedded client constructed directly
by a test can skip the host and updater entirely.

1. The [frontend](../rendering/) initializes the window, renderer, input and audio services. In a headless run there is no visible window to interact with.
2. `SyncClientResources()` skips the updater when `Common.Packaged` is false. In a package, `ResourcesReady` allows construction on a **later frame**. `SettingsRestartRequired` requests exit. `BinariesStaged` also records the staged runtime path for the host. See [Client Updater](client-updater.md) before diagnosing a missing login screen.
3. `GetClientResources` mounts the [resource sources](../../reference/settings/configuration-and-data-sources.md), including the higher-priority writable overlay for installed clients. The constructor loads metadata and initializes the selected script backends. `ClientInitHook` runs before `InitModules()`, which runs before `OnStart`.
4. The headless loop calls `Connect()` automatically after construction. A graphical game can connect in response to a UI action. `MainLoop()` advances input, network processing, scripts and presentation. A single client can disconnect and connect again.
5. On shutdown `ClientEngine::Shutdown()` calls `Disconnect()`, fires `OnFinish` and drains deferred teardown before releasing subscriptions and managers. An outdated-resource exception in the main loop can also shut down the instance and return to resource synchronization. Any other error that leaves the main loop is reported, and the same client goes on with the next frame; with `Client.RecreateOnError = True` the client is shut down instead and the next frame constructs a new one. Keep session state out of process globals.

For the normal player path, choose the earliest event that actually supplies the data you need.

| Event | Safe conclusion | Common mistake |
|---|---|---|
| `OnConnected` | The handshake succeeded and the client created a `PlayerView` with an empty ID. | Drawing the character screen as if login had succeeded. |
| `OnLoginSuccess` | The server accepted login. | Assuming a controlled critter and map already exist. |
| `OnMapLoad` | A local or off-map context has been established. | Treating the initial list of entities as complete. |
| `OnMapLoaded` | `Net_OnPlaceToGameComplete` has set `_mapLoaded`. | Assuming a local map exists. Check the current map and chosen critter before accessing either. |

Use [the first client](../../tutorials/first-client.md) to observe a game-specific
readiness signal. For failures, match [log files](../../reference/runtime/log-files.md)
to the current run. A previous map's completion line cannot establish readiness after travel.

`ClientSessionMarker` is a best-effort record in the writable client root, shared by the host and runtime. It records build/start time, process identity (`Pid` plus `ProcessStart`), and the last shutdown stage: `MainLoopExited`, `ClientStopped`, `ApplicationReset`, `ShutdownHookDone`, `GlobalDataTeardown` (with the active global-data set), `RuntimeReturned`, then `ExitRequested`. Numeric stage values retain their historical meanings rather than their order here. The host leaves the marker through process exit, because DLL detach and runtime callbacks can still hang. The next launch consumes a marker at `ExitRequested` silently only when its exact process is gone; other markers report either a still-running previous process or an unclean exit. An unknown/malformed stage or missing process identity cannot prove clean exit. Every write checks identity so an older instance cannot mark a newer instance's marker complete. This file is diagnostic, not a cross-process registry or lock. Windows liveness polls the handle rather than treating exit code `259` as proof of life.

## Server connection and message dispatch

`ClientConnection` (`Source/Client/ClientConnection.h`, `Source/Client/ClientConnection.cpp`) owns the client-side transport state. It hides whether the current connection is interthread, TCP sockets, or UDP-capable sockets.

`ClientNetwork.RequireInterthreadTransport = True` requires an in-process listener on `Network.ServerPort`. A missing listener fails `Connect()` immediately with `ConnectResult::Failed`, without attempting TCP, UDP or WebSocket; an available listener takes precedence even when `ClientNetwork.UseUdp` is true. The default is false and preserves normal transport selection and fallback. This client-side opt-in is intended for embedded clients; server-side admission and authentication remain independent.

Important responsibilities:

- `Connect()` selects the connection mode from `ClientNetworkSettings` and creates a `NetworkClientConnection`;
- `CreateNetworkConnection(bool use_udp)` selects socket or UDP socket transport;
- `Process()` advances connect, receive, dispatch, and send work;
- `Disconnect()` tears down active transport and raises the configured disconnect handler;
- `TryFallbackToTcp()` provides a fallback path while the connection is still being established, from the UDP connect until the server answers the handshake. A transport failure after that answer ends the session through the disconnect handler: a TCP connection would be a new server session, and the state built on the first one cannot continue on it;
- `Net_SendHandshake()`, `Net_OnHandshakeAnswer()`, and `Net_OnPing()` handle connection-level protocol messages;
- `AddMessageHandler(NetMessage, MessageCallback)` binds protocol messages to `ClientEngine::Net_On...` handlers.

`ClientEngine` owns the semantic handlers. Examples include `Net_OnInitData`, `Net_OnAddCritter`, `Net_OnRemoveCritter`, `Net_OnProperty`, `Net_OnLoadMap`, `Net_OnSomeItems`, `Net_OnRemoteCall`, `Net_OnAddCustomEntity`, and `Net_OnRemoveCustomEntity`.

On an ordinary failed connection attempt, `Net_OnConnect()` clears the pending
request before firing `OnConnectingFailed`. The main loop does not retry every
frame; a script or user action must request another `Game.Connect()` explicitly.

For protocol format details, use [Networking](../authority-and-networking/). For client/server handshake validation, see `Source/Tests/Test_AngelScriptClientServerIntegration.cpp`, especially `AngelScriptClientAndServerHandshakeOverInterthreadTransport`.

Client-side script continuations scheduled through `ScheduleDelayedCallback()` are processed once per main-loop pass from a snapshot of callbacks already due at the start of that pass. A callback that schedules another zero-delay callback, including `Yield(0)`, resumes on the next pass instead of re-entering immediately. This prevents script wait loops from starving the next network/input tick.

## Entity and view model

Client-side game objects are not raw server entities. They are view entities that combine Common-layer entity data with client-only rendering, input, and presentation state.

Primary view types:

- `PlayerView` — client representation of the current player entity.
- `LocationView` — client-side location entity.
- `MapView` — map entity plus map rendering, local spatial indexes, lighting, scrolling, zoom, and hit testing.
- `CritterView` — critter entity visible outside the current map context.
- `CritterHexView` — critter placed on a map hex, with movement, direction, and map rendering behavior.
- `ItemView` — item entity visible in inventory or generic client contexts.
- `ItemHexView` — item placed on a map hex, with map flags, sprite placement, blockers, and lighting implications.
- custom client entities — created by `CreateCustomEntityView()` when a synced custom entity entry arrives.

`ItemHexView::RefreshAnim()` prepares the replacement sprite before switching the animation owner and display pointer. If sprite setup throws, the previous animation remains selected; changes already made by a loader, shared sprite, or property setter are not rolled back. `Test_ClientEntityLifetime.cpp` exercises failed phase, direction and playback setup followed by a successful refresh.

`ClientEngine::RegisterEntity()` and `ClientEngine::UnregisterEntity()` maintain the id-to-entity lookup used by network handlers and scripts. `Source/Tests/Test_ClientEngine.cpp` validates that client entities can be registered and removed from the lookup.

`Item.Ownership` is not synchronized. Item snapshots received outside an owned
holder therefore pass through `ClientEngine::ReceiveDetachedItem()`, which
restores their data and explicitly assigns `ItemOwnership::Nowhere`. Item lists
arrive this way. A detached snapshot must never retain the enum's zero default
(`MapHex`), because client presentation and actions would then treat another
inventory's item as an object lying on the current map. The list handler also
requires a nonzero entity id because callers retain and address those items.

`ClientEngine::Net_OnCritterInventory()` replaces the whole visible inventory of another critter on the current map or off it, even when the new set is empty. New item views receive their prototype, public properties and visible inner entities. Then the client refreshes a hex critter's view and light source. The handler refuses a replacement for the chosen critter, whose items arrive through `Net_OnChosenAddItem()`, `Net_OnChosenRemoveItem()` and property updates. It reads the items of an unknown critter and drops them.

`Net_OnProperty()` skips an update of an item that the client does not have. The server sends such an update when a write makes an item visible, and the item itself comes with the next replacement. Projects define any higher-level action, prediction and notification. See [inventory delivery](../authority-and-networking/#change-routing).

## 3D model runtime architecture

The client 3D path uses same-named `Model*.h` / `Model*.cpp` module pairs with
one ownership boundary per module. Mesh representation types live with
`ModelHierarchy`; renderer-independent pose/link operations are part of
`ModelAnimation`.

| Module | Responsibility |
| --- | --- |
| `ModelManager` | Runtime entry point, model-description and hierarchy caches, baked mesh loading, and construction of model instances. |
| `ModelHierarchy` | Shared loaded `ModelBone` topology, mesh/bind data, model textures/effects, and the mesh representation types used by hierarchy and instances. It does not own mutable animation pose output. |
| `ModelInformation` | One resolved baked `.fo3d` description: hierarchy reference, canonical/runtime joint identities, animation lookup tables, cuts/links, draw metadata, and one immutable `ModelAnimationRuntimeRig`. |
| `ModelInstance` | All mutable per-instance state: controller timelines, runtime pose, world-matrix snapshots, mesh state and batching, cuts, attachments, particles, procedural transforms, projection, and draw submission. |
| `ModelAnimation` | Engine animation-controller timeline, transition, callback, reverse/freeze/play-once, and binding semantics together with the engine-owned clip/rig/pose contract, Ozz-backed sampling and blending behind PImpl, canonical-joint mapping, linked-pose resolution, and validated rest-pose matrix construction for direct raw models. |
| `ModelBakedData` | Small defensive reader helpers shared by client model loaders, especially count-versus-unread-data preflight before allocation. |
| `ModelCut` | Geometry operations of cuts: removing the inside of a cut volume and severing a skinned subtree. |
| `ModelSpriteLayout` | Calculations for model sprites: quality level, update budget, frame size and placement, and shadow blur margins. |
| `ModelSprites` | Adapter from `ModelManager` / `ModelInstance` to atlas-backed sprite rendering. |

The ownership direction is deliberate:

- `ModelManager` caches shared `ModelHierarchy` and `ModelInformation` objects;
- every created `ModelInstance` references one `ModelInformation` but owns its
  mutable controllers, pose buffers, matrices, mesh overrides, and children;
- shared `ModelBone` nodes retain topology, rest/bind, and drawable data only;
  pose results never flow back into the shared hierarchy;
- canonical animation joints may exist without a physical `ModelBone`, so
  canonical indexing and cross-model pose links belong to
  `ModelAnimation`, not `ModelHierarchy`.

A caller includes the
manager, information, hierarchy, instance, animation, or baked-data contract it
actually consumes. Small passive types stay with their owning module instead of
forming empty translation units.

`ModelAnimationRuntimeClip`, `ModelAnimationRuntimeRig`, and
`ModelAnimationRuntimePose` keep their backend state behind PImpl. The public
header exposes only engine-owned runtime values and spans; Ozz headers, archive
objects, sampling contexts, and matrix buffers stay in
`ModelAnimation.cpp`. `ModelAnimationData` defines the native versioned wire
contract shared with the baker, while
`ModelAnimationConverter` owns offline conversion. The engine API does not name
or model interchangeable animation backends: Ozz is an implementation detail of
the engine's native model-animation runtime and baked format.

## Critter model animation

The complete `.fo3d` loading and composition contract - source meshes, layers, root modifiers, child models, particles, transforms, materials, cuts, and rendering controls - is [Model Format](../../how-to/content/model-format.md).

3D critter models use separate body/action and movement animation controllers. `ModelInstance::PlayAnim()` applies
animation-specific speed (`AnimSpeed`) to the body/action controller, while `RefreshMoveAnimation()` assigns gait and
movement-speed scaling to the movement controller's track. When both are active, the movement controller advances with
the model base/link/global speed only; it must not inherit the current body action's `AnimSpeed`, otherwise fast actions
such as use/pick-up make the leg cycle run too quickly while the critter is moving.

Movement animation selection retains its current initialization callback until it returns. If the callback replaces or clears itself, or a nested selection starts a newer request, the older selection is discarded before its output is applied.

An animation name prefixed with `~` plays the source clip in reverse: playback time `t` samples the clip at
`duration - fmod(t, duration)`, so an exact loop boundary restarts at the clip end. If interpolation is disabled, the
same nearest-key rule is applied at that reversed source time.

Every baked `.fo3d` has the required versioned `LFMODINF` schema-7 header and a
required `LFOZZRIG` schema-2 payload generated for pinned `ozz-animation` 0.16.0.
`ModelInformation` strictly loads and owns one immutable
`ModelAnimationRuntimeRig`. Its PImpl contains the canonical Ozz skeleton,
unique clips, base/clip remaps, presence masks, nearest timelines, and resolved
state/action binding table. The loader rejects unversioned files and any
partial or inconsistent rig; it never falls back to another payload after an
Ozz load error.

Ozz is the production animated-pose path. The body and movement controllers
advance timeline/event state only. Each registered animation stores direct Ozz
clip index/duration/reverse metadata and an immutable bound-joint set derived
from the clip presence mask. A joint is bound only when its canonical and exact
runtime names match, so this gate deliberately keeps a resource-renamed model
root out of a source-root animation. Per-track allowed-joint and transition-
suppression masks further filter those bindings before the track state feeds the
per-instance Ozz pose.
Ozz performs clip sampling, body blending,
movement-only joint replacement, the turns of `RotationBone` and `DrivenBone`
joints, and local-to-model evaluation. Each `ModelInstance` snapshots the resulting world
matrices, and skin palettes, linked children, particles, and bone queries read
that owning instance snapshot. Link-all attachments override only the matched
joint after evaluation and deliberately do not recompute its descendants,
preserving the established attachment order.

Canonical joint names, exact runtime lookup names, and name-to-index bindings
are independent of the physical `ModelBone` hierarchy. Base joints retain a
read-only physical bone for meshes and cuts; animation-contributed joints have
no `ModelBone` and are never materialized into the shared cached hierarchy.
The base root deliberately keeps its resource-path runtime alias, while
contributed joints use their canonical names, preserving exact legacy lookup
and root-animation suppression semantics. Runtime particles, attachment
resolution, link-all matching, and bone-position queries operate on canonical
indices; link-all can therefore bind contributed joints without physical
bones. Authored one-bone link validation remains base-hierarchy-only in the
current baking schema.

Static `.fo3d` instances evaluate an empty Ozz track set so canonical rest and
the turns of `RotationBone` and `DrivenBone` joints follow the same runtime as
animated instances.
Only direct raw-model instances remain outside Ozz and build parent-ordered
world matrices through the validation helpers owned by
`ModelAnimation`.

Use `Game.DrawMountedCritter3d(...)` to preview a model with a rider. Supply the
same placement, animation and layer arguments as for `Game.DrawCritter3d(...)`,
then a seat declared by the base model, a rider model, its state, action and
layers. The rider follows the seat and its IK targets. Both models share one
rotation, clock, clip rectangle and bounds query. The preview's `viewRect`
includes the seated rider above the resting silhouette of the base model. On a
map, `Critter.GetTopScreenPos` does not count the rider. Repeated calls reuse
the rider until the model or seat changes. A plain draw on the same instance
clears the rider. An empty model name for the rider or a missing seat is an error.

The client script pair `Game.DrawCritter3d(...)` and
`Game.GetDrawCritter3dBounds(...)` supports reusable GUI layout around a model
sprite. After drawing an instance, the bounds query returns two rectangles
relative to the draw anchor, or `false` when that instance has not produced a
valid model sprite. `drawRect` covers the selected animation's complete cycle
and continuous facing range, including its projected shadow. `viewRect` is the
stable logical model-and-layers rectangle used by names, coarse picking, and
similar presentation. GUI preview code fits and centres the view rectangle;
world-space overlays use the stable view rectangle as their logical anchor,
without duplicating 3D projection rules or depending on the current atlas crop.
Baked model meshes begin with the mandatory `LFMODMSH`
schema-1 header and contain only the recursive hierarchy/bind/drawable mesh
payload, with an optional tail of reduced index streams under flag `1`. The
client consumes it exactly and rejects headerless, mismatched, truncated, or
trailing data.
Runtime clip identity, duration, joint presence, and sampling come exclusively
from the baked Ozz rig.

The nested LF archive hash detects accidental corruption but is not an
authentication mechanism. Ozz deserialization assumes the baked resource pack
is trusted; deployments that permit attacker-rewritable packs must authenticate
the pack before this loader runs.

## Sprite loading and atlases

The stock client does not decode source PNG/TGA or legacy image bytes. `ResourceManager` lowercases a baked resource's extension, selects a registered `SpriteFactory`, and caches copyable sprites by path plus `AtlasType`. `DefaultSpriteFactory` reads the private `ImageBaker` container and returns `AtlasSprite` for one static frame or `SpriteSheet` for animation/directions. Concrete RGBA frames are uploaded into the requested atlas with duplicated one-pixel filter borders and an alpha-derived hit mask. Missing paths and unknown/failing factories are memoized separately; routine cleanup preserves them, while ForgetFailedSprite or InvalidateSpriteResource explicitly permits retry.

The complete source-format, FOFRM, baked-record, default-extension, atlas, and cache contract is [Image And Sprite Formats](../../how-to/content/image-format.md). Project code should feed supported sources through the pinned baker rather than parse the private baked stream.

Particle resources follow a separate backend-neutral factory path. `ParticleManager` selects the enabled SPARK or Effekseer backend from a baked `.spk` or `.efk` extension and creates independent simulation state per instance. The SPARK backend caches parsed graphs by exact path; failed loads are not cached. `ParticleSpriteFactory` derives sprite framing from mandatory baked bounds and then selects atlas-backed or direct map-scene rendering; model-bone attachments use the 3D composition path. The complete authoring, baking, renderer, cache, tooling, script, and validation contract is [Particle Format And Runtime](../../how-to/content/particle-format.md).

## 2D sprite root motion

Moving 2D critters keep logical path/hex progress in `MovingContext` while `CritterHexView` projects the current integer-pixel displacement onto the selected walk/run sheet's accumulated `Motion` cycle. The resulting frame and `_offsAnim` align the rendered gait without changing authoritative movement. Direction-specific sheet changes preserve wrapped cycle phase; movement start/stop resets the anchor. The complete data and math contract is [Sprite Root Motion](../../how-to/content/sprite-root-motion.md).

## `MapView`: map presentation and local spatial state

`MapView` is the largest client view class because it bridges several subsystems:

- map file/static-data loading through `LoadFromFile()`, `StartStaticDataLoading()` and `ContinueStaticDataLoading()`;
- per-instance static item removal, skipped in `ContinueStaticDataLoading()` and applied live by `ApplyStaticItemRemovals()`, driven by the map's `RemovedStaticItemIds` property; removal is one-way and never reversed on a loaded map — see [Maps and Movement](../maps-and-movement.md#static-item-removal);
- map processing through `Process()`;
- map rendering through `DrawMap()` and staged render events on `ClientEngine`, listed in [the map drawing order](../rendering/#map-drawing-order-and-project-layers);
- field indexes for items and critters;
- item hit testing over active map and indoor-mask sprites: each drawable keeps
  its `ItemHexView` owner, hidden primary sprites are skipped, and eligible
  extra/multihex sprites remain selectable. Moving or destroying an item changes
  the active-sprite set directly, so stale padded viewport cells cannot win. An
  item that has left the map stays drawn until its fade-out ends, but it lets the
  hit test through, and `map.GetItemsOnHex(hex)` no longer returns it;
- coordinate conversion, zoom, scrolling, screen-to-map and map-to-screen transformations;
- path finding and cut-path helpers built on `PathFinding::FindPath()`;
- line tracing for bullets and light fans; `MapView::ApplyLightFan` traces every light source out to its full `Distance` in hexes (kept at >= 1) and forwards per-light falloff metadata to primitive shaders via `PrimitivePoint::EggData` → vertex attribute slot 3 (`InTexEggCoord`): `LightFanToPrimitves` writes the traced radius (hexes) and the normalized center alpha so a shader can reconstruct each fragment's hex-distance-from-edge and fade over a fixed hex band independent of the light's total length. A critter's light fan follows the critter's sprite offset (`HexView::GetSpriteOffsetPtr()`) so the light stays exactly under the sprite — the two must never diverge. The offset is kept bounded at the source: `MovingContext::EvaluateRawProgress`'s `current_hex` can lag the smooth lerp, and client prediction reconciliation in `ReceiveCritterMoving` can fold an inter-hex delta into the offset during rapid step taps, but `CritterHexView::StopMoving` cashes any accumulated offset back into the hex (snapping to the hex the sprite actually reached and keeping only the sub-hex remainder, with `hex + offset` invariant so the sprite never jumps). Normalization refuses a different target hex when that field is movement-blocked and retains the original offset, preventing client reconciliation from reporting a hex the server cannot path to. The offset therefore cannot run away and drag the fan off the critter. Items use the same `GetSpriteOffsetPtr()`;
- local lighting sources and render targets;
- mapper mode helpers used by engine tools.

`map.GetEntityAtScreenPos(pos, ignoreTransparentEgg = false)` returns the picked
entity or null at an empty point. The default prefers non-egg items over sprites
faded by an egg. Passing `true` removes that preference while retaining sprite
alpha checks and ordinary entity draw-order selection; a tool can target the
faded structure itself. It changes picking policy, not either render mask.
Native `MapView::GetItemAtScreen` and `GetEntityAtScreen` expose the same
default-false option. The script default applies to every script backend;
an embedding project owns when its input mode opts in.

`map.GetVisibleItemOnHex(itemId, hex)` resolves an exact item ID only when a
valid, nonhidden sprite represents it at the requested occupied hex. This
includes drawn multihex copies whose primary sprite is hidden or outside the
viewport. The requested hex must be inside the bounded view area; the item's
origin may be outside it. Zero IDs and invalid hexes throw; unknown IDs, hidden
or invalid copies, physical-only mesh cells and removed items return null. An
item drawn as [strips](../rendering/index.md#strips-of-items-with-sprite-geometry)
counts as having a visible sprite at each hex of its strips, the strip being that
sprite, so the query and `item.GetSpriteMapAnchor` accept those hexes too.
With a manual `MultihexLines` footprint on an item with geometry, the strips keep following the box lines while the
field footprint follows the manual footprint, so the query returns null at a strip hex
outside it, where `item.GetSpriteMapAnchor` still accepts it.
`item.GetSpriteMapAnchor(hex, localOffset, mapOffset, depthOffset)` uses the
item's owning map and the same exact-copy visibility rule. It returns a logical
pixel offset and depth correction for an independent map holder on that bitmap
plane; see [particle anchors](../../how-to/content/particle-format.md#integration).

This query checks render entries, not pixel alpha or frontmost screen picking.

Existing `GetItem`, `GetItemOnHex`, `GetItems` and `GetItemsOnHex` retain their
origin-based view-area filtering. `Item.IsVisible()` still checks the primary
sprite; it does not report visibility of every additional copy.

`MapView` is still a client-side view over the Common map model. Reusable coordinate/pathfinding rules belong in [Maps, Movement, and Geometry](../maps-and-movement.md); presentation details such as render targets, light textures, transparent eggs, map scrolling, and hit testing belong here and in [Frontend and Rendering](../rendering/).

`MapView::SetTransparentEgg` configures either screen-space egg slot; its critter overload uses sprite size. The explicit-rectangle script overload takes `TransparentEggTarget` after `eggSize`. `TransparentEggTarget::AnyOccluder` cuts all occluders; `Structure` cuts only walls and roofs, not props. `MapSprite::SetEggStructure` holds prototype-derived classification; roofs use `EggAppearenceType::Always`. `CheckEggAppearence` includes the egg's own line, so full wall runs are cut without hex-parity adjustment. `IsCutByTransparentEgg` defines eligibility (`Test_TransparentEgg.cpp`).

Map light source intensity is authored as a percentage magnitude (`0..100`, with negative values keeping the same magnitude but opting into constant/personal capacity semantics). `MapView` clamps the current animated percentage, converts it to an internal raw falloff scale (`0..10000`), and then scales light-map RGB to the engine light range (`0..200`) and primitive alpha to `0..255` through the source's day-light capacity percentage. `SetDayColors()` invalidates applied light fans when the map color or a light-capacity percentage changes. The capacity feeds cached per-hex lighting, while the color tints sprites when they are drawn.

`GetHexOffset(from, to)` equals `GetHexPos(to) - GetHexPos(from)`, so `RebuildMapOffset()` moves every light vertex by the same pixel delta when the view origin scrolls. `MapView` translates cached `_lightPoints` by that delta instead of rebuilding every fan. Hiding the last visible hex of a light still forces a primitive rebuild to remove leftover triangles, while lights entering the view reapply their fans and rebuild normally. `Test_Geometry.cpp` pins the uniform-translation identity.

The reusable map presentation API includes `SetExtraScrollOffset()` for script-owned transient camera offsets. The engine applies the offset to the map view, but game-specific screen effects such as quake/shake timing and fade overlays are owned by embedding-project scripts.

## Resources, sprites, effects, and render targets

### Client map field storage

`MapView` stores fields in `ChunkedTwoDimensionalGrid`: a two-level, directly
indexed table of nullable owners of dense blocks. The grid's `ChunkSide` template
parameter must be a nonzero power of two. `MapView` supplies
`GameSettings::CLIENT_MAP_CHUNK_SIDE`, currently 16, so its blocks are 16x16.
Changing this compile-time setting requires rebuilding native consumers;
it is not a runtime configuration key. The top level holds one owner per
32x32 block slots; a slot table is allocated on the first write inside it.
The first write to a block constructs its `ChunkSide * ChunkSide` default
fields. Reading a missing block returns the shared empty field without
allocating. Access uses coordinate division/remainder by compile-time sides and
two array lookups; it does not hash coordinates or allocate per-field nodes.
Existing field addresses survive allocations of other blocks.
`ClearArea(origin, size)` resets every field of a clipped rectangle, releases
blocks it covers completely, and releases a slot table when its last block goes;
callers remove the views those fields own first. Mapper resize preserves
overlapping coordinates, discards removed fields, and may invalidate field
addresses. Unload releases the tables and every block.

`MapView::GetShootBlockRevision()` changes each time `ShootBlocked` of any field
changes. Native code that derives something from these flags, such as the
obstacles around a hex, compares the revision with the one it has used and walks
the fields again only when they differ.

Each field carries its own `Light`, the strongest colour of the light sources
applied to it. A map sprite keeps pointers to the light of its hex and two
neighbours so later changes reach it directly. `MapView::SetupSpriteLight()`
normally selects the neighbours by corner type. At a shared edge of two
[item strips](../rendering/index.md#strips-of-items-with-sprite-geometry),
each strip uses the other strip's hex as its neighbour. Light storage grows
with the fields touched.

Only sprites drawn after the light pass take this per-hex light. Sprites below
`DrawOrderType::PreLight` (tiles and flat static items) are composited under the
light render target and are lit by it alone, so `ItemHexView::SetupSprite()`
gives them no vertex light.

No map-sized allocation or whole-map pass remains on construction, scrolling or
lighting. Roof groups are numbered from the tracked set of roof fields in
x-major, y-minor order. A map without a
scroll axial area clears only the fields it blocked before; a map with one still
visits every cell to mark its lines. Mapper resize destroys the views outside the
new size from the view lists. Populated blocks consume their full capacity, so a
map with writes in every block can still approach dense field storage.

`ClientLargeMapFieldsStayWithinMemoryBudget` and
`ClientLargeMapScrollBoundsStayWithinMemoryBudget` measure the real constructor
on an empty 1200x1200 map, including its view buffers and scroll bounds.
`ClientMaximumSizeMapLoadsWithoutMapSizedWork` constructs a map at the configured
`FO_MAP_MAX_SIZE` (up to 128,000 cells per side), scrolls across it and checks
time and private memory.
The hidden `ClientMapFieldAccessCost` compares actual field reads/writes with
dense and hash-based storage. Its timings qualify only those workloads, not
whole-game FPS or a fragmented 32-bit long session; see [Testing](../../contributing/testing/).

### Map unload and native storage lifetime

`ClientEngine::UnloadMap()` destroys the previous `MapView` before the next map is constructed, unless a map change retains it as the departed map described below. A script handle can retain the destroyed entity shell: Managed wrappers release native references only at finalization, and either backend can retain an explicit handle. Unload, not final object destruction, therefore releases the cell grid, view/light buffers, entity collections, deferred item owners and scratch capacity. `MapSpriteList::InvalidateAll()` preserves the pool for camera rebuilds; permanent teardown uses `Clear()` to detach sprite holders and release the pool.

Pathfinding asks the gag callback about a snapshot of the cell's items and skips an item that an earlier callback destroyed or moved out of the cell. After the last callback the live cell decides: a new solid obstacle blocks it, and a gag item the callback was not asked about raises an error. The search also raises an error when a callback unloads the map. Only a mapper callback can destroy an item or unload the map at once; on the client the removals that a script requests wait until the script call is over. Callback side effects are not rolled back.

All manager-owned targets of the map are retired at unload, and failed construction releases any already-created targets. Queued draws are flushed before teardown and matching cached indoor-mask borrows are cleared before texture deletion; see [render-target ownership](../rendering/#render-targets-and-client-bridge). Sprite-cache eviction also deletes empty atlas pages and their targets while preserving live allocations. Model mesh/animation definitions remain a separate resource-identity cache, not owners of retired maps.

`CritterView::OnDestroySelf()` clears this view’s attachment IDs and inventory without destroying passengers or a successor sharing its entity ID. Map and off-map removal use it; `ClientCritterDestroyClearsAttachmentsBeforeDelayedFinalRelease` tests delayed release and successor registration.

`Test_ClientEntityLifetime.cpp` covers retained handles, pending item owners, construction failure and empty/live atlas pages. Its retained-storage bound runs only when debug/profiling allocator statistics are available. Process private bytes and working set also include allocator, managed-runtime and renderer/driver caches; a remaining high-water mark alone is not proof of a loaded map, and headless target counts do not qualify hardware memory behavior.

#### Departed map

With a positive `View.DepartedMapRetainMs`, a map change (`Net_OnLoadMap`) keeps the map being left as the departed map instead of destroying it, so a script transition can show that map still living. `OnMapUnload` fires first and still sees it as the current map. `ClientEngine::DepartMap()` then freezes its camera: auto and manual scrolling stop, the zoom target becomes the current zoom, and `MapView::MarkDeparted()` suppresses `OnScreenScroll` for it. The chosen critter on that map starts the ordinary `HexView::Finish()` fade, and `_chosen` is cleared, so the next map's `AddCritter` registers the successor under the same entity ID. The departed map keeps its entities, which go on moving along their received paths and playing animations. It receives no further network updates and sends none: a walk that ends on it, the departed copy of the chosen critter included, is not reported to the server, which has already moved that critter away.

`MainLoop()` processes the departed map after the current one. The engine, not a script, decides when the departed map ends. It ends when `View.DepartedMapRetainMs` has elapsed after `PlaceToGameComplete`, at the next map change, on disconnect and at shutdown. Scripts read it through `Game.HasDepartedMap` and `Game.DepartedMap`, tell it and its critters from the current ones with `Map.IsDeparted()` and `Critter.IsOnDepartedMap()`, and may end it early with `Game.ReleaseDepartedMap()`. A release only moves the deadline to the current frame. The destruction then happens at the start of the next departed-map processing, outside any script call, so a handler raised by that map's entities never sees its map destroyed. Map critter views borrow frames from `CritterFramesCache`, so `CleanupSpriteCache()` trims that cache only while neither a current nor a departed map is alive. With the default `0`, map changes destroy the map at once as before. `ClientKeepsTheDepartedMapLivingUntilItsRetainTimeEnds` covers retention, the fading chosen critter, timer and script release, replacement by the next departure, disconnect and the disabled setting; `ClientDoesNotReportAWalkEndingOnTheDepartedMap` covers a walk ending there after a move to the global map or to another map.

#### Map arrival budget

A map change constructs the new `MapView` inside `Net_OnLoadMap`, but `MapView::StartStaticDataLoading()` only reads the baked map file there. `ClientEngine::ContinueMapArrival()` then creates the static items with `MapView::ContinueStaticDataLoading()`, which stops at a deadline after at least one item and ends with the roof numbering and `RebuildMapNow()`. Gameplay messages after the map change wait in the connection's input buffer until the map holds every static item. Only then do `OnMapLoad` and the `Start load map` log follow. Until `PlaceToGameComplete` the rest of the arrival messages are dispatched under the same per-frame deadline, set through `ClientConnection::SetInboundDeadline()`, and later frames continue it before `ClientConnection::Process()`. Receiving and sending continue. Once the handshake is complete, ping requests and replies can pass deferred messages even after the deadline. The client examines only complete frames and leaves the other messages in their original order. A stalled main loop that cannot service the connection can still time out. The custom entities of the location and the map are read with the map-change message, before its static items.

`View.MapArrivalFrameBudgetMs` sets the least deadline in milliseconds per frame. A frame slower than that gives the arrival as long as the rest of the previous frame took, so a low frame rate costs the arrival at most about half of each frame instead of stretching it out. With a positive value, an arrival that takes longer than a frame is spread over several frames, so the departed map, the interface and script transitions keep animating instead of freezing for the whole load. Scripts see `Game.CurMap` as the arriving map from `OnPreLoadMap` on, without a chosen critter and with only part of its static items until `OnMapLoad`. With the default `0`, the whole arrival happens in the frame that received it, as before. The retaining variant of `ClientKeepsTheDepartedMapLivingUntilItsRetainTimeEnds` travels with a positive budget and checks that the arrived map holds its static item.

The client resource path starts with a `FileSystem` from `GetClientResources()` and is organized by runtime managers:

- `ResourceManager` owns sprite factories, extension dispatch, template/missing caches, invalidation and defaults. `CritterFramesCache` caches project-resolved directional sheets; Mapper owns mutable preview models. Audio path handling belongs to `AudioManager`; project sound naming belongs to scripts.
- `SpriteManager` owns atlases, live sprite updates, primitive drawing, draw ordering, scissor stack, window/screen sizing, and render-target drawing.
- `DefaultSpriteFactory` loads atlas sprites and sprite sheets from default
  image/animation resources, including the optional per-frame silhouette mesh
  produced by `ImageBaker`. The resource decoder also fills the `Sprite`
  payload of the common `AnimationInfo` record with frame count, duration,
  directions, and resolved per-frame bounds; this payload remains available in
  builds without 3D support. `EngineMetadata` reads the matching compact
  version 1 `SpriteInfo/<PackName>.foinfo` indexes at startup, so common sprite metadata
  queries do not decode pixel payloads. A source-backed sprite uses its mesh for ordinary
  full-image draws; an explicit empty mesh skips the draw, while a missing/quad
  mesh keeps the four-vertex path used by runtime-generated atlas sprites.
- With `FO_ENABLE_3D`, `ModelSpriteFactory` turns model resources into
  atlas-backed sprites. It asks
  `EngineMetadata` for the already parsed version 2 aggregate, view, and
  per-animation bounds from `ModelAnimationInfo.foinfo`; the client model
  layer never reopens or reparses that companion, and no authored `.fo3d`
  `DrawSize` or `ViewSize` remains.
  Enabled body/movement animation envelopes are projected through the active
  model transform across every facing direction to derive a grid-aligned
  logical scratch frame large enough for the body and projected shadow. The
  separate view envelope, the box of the
  [resting clip](../../how-to/content/model-animation.md#resting-pose), seeds the body
  `ViewRect`; aggregate `ModelBounds` sizes the
  horizontal-lighting frame. Layout math without a live GPU uses
  `AppRender::MIN_ATLAS_SIZE / FRAME_SCALE` as the portable logical ceiling
  (`MODEL_SPRITE_MAX_LOGICAL_FRAME_DIMENSION`), rather than treating the bake
  host's atlas limit as the game device. At runtime the scratch texture is
  capped on both sides by `Model.MaxSpriteTextureSize` and the current
  machine's atlas; the logical frame is that texture divided by `FRAME_SCALE`.
  A pose or lighting envelope that exceeds the cap is cropped, including when
  authored scale and GUI preview `SetScale` combine to enlarge an otherwise
  valid model. Invalid or non-finite bounds still assert and report the six
  coordinates plus the model file. Runtime layer and child-model bounds
  extend both the view/name rectangle and the aggregate horizontal-lighting
  frame; the envelope resets when mesh composition changes and otherwise only
  grows. Names, coarse picking, transparent eggs, flying text, and attachments
  therefore stay inside automatically derived bounds without authored sizes.
  A body/movement animation switch can refresh the scratch frame, but it must
  retain this accumulated configuration view envelope instead of falling back
  to the resting view of the root model; otherwise a turn animation temporarily
  moves the name and flying-text anchor for equipped critters.

  The model is rendered into a reusable scratch target for the automatic frame,
  at 1x, 2x or 4x scale by character quality. Per-animation prediction is united
  with the baked AABBs of selected geometry links; runtime projects envelope corners
  instead of skinning combined-mesh vertices for sizing. If live particle bounds
  require a larger scratch frame,
  the factory merges the current and required placements as signed root-relative
  intervals before expanding and rerendering. This absorbs adjacent pixel-rounded
  pivot alternation and allows a tight frame to sit wholly on one side of the
  model root; the bounded retry loop still fails rather than accepting a genuinely
  unbounded or clipped frame. The
  cropped sprite offset preserves the fixed model root, hit-test coordinates,
  and stable horizontal lighting gradient. Scratch-frame setup does not reserve
  atlas space; allocation happens only after the final crop is known. A changed
  placement is prepared locally, rendered, and published only after the atlas
  copy succeeds, while failures request an immediate redraw and retain the old
  allocation. An atlas
  slot only expands while its active animation/mesh/shadow envelope identity is
  unchanged, then may shrink once when a transition settles or mesh composition
  changes. An emitting model-attached particle contributes its mandatory
  bake-time bounds, transformed through the current attachment, without a
  per-frame live-AABB walk. Frame changes rebase already emitted atlas-space
  particles so expansion does not move them, and particles force a full-frame
  crop. Full-frame cropping does not freeze the
  frame pivot: expansion still derives the model-origin position from the complete
  geometry/particle envelope, and a pivot-only change triggers another sizing pose,
  so added space lands on the side where the effect extends instead of accumulating
  to the right and bottom. A non-default model effect also disables the tight
  crop; effects that displace vertices beyond ordinary skinned geometry need a
  separate conservative rendering contract because bounds schema version 2 does
  not encode shader displacement.
- `ParticleSpriteFactory` does the same for particle resources.
- `EffectManager` loads default/minimal effects, resolves script-selected effects, and updates per-frame effect buffers.
- `FontManager` loads fonts and formats/draws text, including inline color tags.
- `RenderTargetManager` creates, resizes, pushes, pops, reads, clears, dumps, and deletes offscreen render targets.

For 3D critter views, idle refresh plays the identifiers, start position and flags that `OnCritterAnimationPlaybackInit` selects. A selection with `CritterAnimationFlags::Freeze` holds the pose at its `normalizedPosition` instead of playing, so embedding projects express resting poses of their own critter states, such as the last frame of a death animation, through that selection.

These managers are renderer-facing but not renderer-specific. They talk through `IAppRender` / `Renderer` abstractions, so the same client logic can run against OpenGL, Direct3D, Vulkan, SDL GPU, or the null renderer depending on platform/build configuration.

`ParticleManager` and `ParticleSystem` are backend-neutral dispatch facades used
by sprites and model attachments. `ParticleRuntime.cpp` is the composition point:
it creates the enabled `ParticleRuntimeBackend` implementations, and the manager
selects one by resource extension. Every live particle owns exactly one
`ParticleRuntimeSystem`; common timing, scale, and render scheduling stay in
`ParticleSystem`, while simulation and backend-specific rendering are virtual
runtime operations.

Model attachments do not own a `ParticleSprite`, so their simulation is advanced
explicitly by `ModelInstance::ProcessAnimation` after the complete parent/child
hierarchy has been posed. This order is required for effects attached to child
joints: using the previous child pose makes automatic frame sizing chase a stale
effect box and fail to converge. The particle receives the model's logical frame
delta; zero-delta sizing re-poses update placement without advancing emission a
second time. Prewarming defers a model-clock reset until the next real animation
advance, preventing time spent waiting off-screen from becoming one large first
update that destroys the warmed particle-age distribution.

Resource invalidation follows the same neutral boundary:
`ResourceManager -> ParticleSpriteFactory -> ParticleManager` notifies every
backend through `ParticleRuntimeBackend::InvalidateResource()`, because a
changed file may be a dependency rather than a backend-owned root asset. SPARK
drops the matching parsed graph for a changed `.spk` and clears its graph
cache when a texture or render-effect dependency changes, so the next particle
creation reloads both graph and dependency. Failed loads are not cached.
Backends without a parsed-asset cache keep the invalidation operation as a
no-op.

`VisualParticles.h` / `.cpp` contain no particle-backend names or feature guards.
Concrete types and capabilities live in their extension files. The SPARK editor
performs its checked typed access only after crossing the neutral
`GetRuntimeSystem()` boundary, so adding another runtime does not add another
branch, enum value, or vendor type to the common facade.

Particle backends are independent build features: `FO_SPARK_PARTICLES` and
`FO_EFFEKSEER_PARTICLES` both default to `OFF`. The embedding project may enable
one or both; the particle sprite factory advertises only the extensions owned by
enabled backends, and a disabled backend does not compile or link its upstream
runtime.

SPARK `.spark` sources are baked to `.spk` binaries.
`SparkParticleRuntimeBackend` accepts only `.spk` and loads it through SPARK's
binary `loadFromBuffer` path; XML never reaches runtime. The binary path must remain
behaviorally equivalent to its stream loader; truncated/oversized payloads,
unknown object types, descriptor-signature mismatches, zero/out-of-range object
references, and references to an incompatible object class invalidate the graph.
Custom FOnline SPARK object registration is shared by the baker, editor, and
client through the thread-safe `EnsureSparkParticleObjectsRegistered()` path.
`SparkQuadRenderer::Setup()` resolves the effect and texture before a particle
is returned; missing render dependencies produce a normal load failure instead
of a later exception on the first draw. A renderer newly added in the SPARK
editor is bound to the owning runtime before the preview graph is initialized;
while its effect or texture is still unassigned it draws nothing, allowing the
author to complete the renderer without dereferencing an incomplete backend
state.

Baked raw `.efk` resources select `EffekseerParticleRuntimeBackend` behind the
same facade. The client never
loads `.efkproj` XML or invokes the build-time compiler. This includes Web:
the host pipeline must bake `.efk` before packaging. Each `ClientEngine` or
Mapper instance owns an Effekseer core manager; each `Create` parses a new
effect, while the shared particle sprite factory separately caches successfully
loaded atlas textures. Effekseer advances hierarchy, emission, and lifetime
state; custom renderer callbacks copy the evaluated render snapshot into
FOnline-owned packets. No Effekseer graphics backend participates. The initial
capability gate is CPU Sprite/Ring-only and rejects unsupported renderer or
material families before returning a particle system. Dynamic callback checks
still fail closed on non-finite evaluated data, invalid UV ranges, or an atlas
filter mismatch and retire that already-created handle. Simulation update is
separate from draw, so effect lifetime does not pause when a direct-scene sprite
is outside the rendered viewport; stopped handles are advanced through
Effekseer's deferred removal queues before their wrapper is released.

The exception is an explicit direct-scene prewarm request: it remains pending
until the first `DrawInScene` can provide the current transform, and scheduled
updates pause meanwhile. Effekseer prewarm advances exactly one second, then
resynchronizes the update clock before ordinary simulation resumes so the
offscreen wait is not double-counted.
Sprite mesh geometry is independent of the pixel-exact hit mask. `FillAtlas`
still derives hit testing directly from source alpha and `Render.SpriteHitAlphaThreshold`;
contour simplification/dilation only changes which triangles are submitted for
drawing. Cropped regions, repeated patterns, fonts, render-target blits, and
padded custom-effect/contour draws intentionally construct quads because their
sampling rectangle is not the source sprite silhouette.

### Fonts and Inline Color Tags

The complete authoring and runtime contract is owned by [Font Formats And Text Layout](../../how-to/content/font-format.md); use its [generated reference](../../reference/font-format/index.md) for exact fields, enum values, limits, and validation records. This page only places `FontManager` in the wider client lifecycle.

`FontManager::FormatText()` strips `@color:0xBBGGRR@` / `@color:0xAABBGGRR@` tags and records the parsed `ucolor` value in the formatted text's per-glyph color buffer during draw formatting. The reset tag is `@color@`; it restores the previous inline color, or the base draw color when no inline color is active. `FontFlag::NoColorize` still strips these tags, but keeps rendering with the caller-provided base color.

`Game.BindFont(font, faces, pixelSize, options, preloadRanges)` binds a slot to TrueType faces that `FontRasterizer` (FreeType) rasterizes on first use into one glyph sheet per font; rebinding rebuilds the font and releases the old sheet, and the caller re-lays out any cached text. The [font guide](../../how-to/content/font-format.md#truetype-fonts) owns the fallback, metric, and limit contract.

The client and the Mapper bind the engine default font `Fonts/FOnline-Regular.ttf` (pixel size 10, Embedded pack) to `FontType::Default` in their constructors, and the updater binds it too, so a bare executable can draw text before any script runs; a script that binds the slot replaces it. Every metric (advances, offsets, line height, space width) is rounded to integers at the bound pixel size. The runtime text pipeline (`Game.GetTextInfo(...)`, `Game.GetTextLines(...)`, `Game.DrawText(...)`) therefore always works in plain integer pixel coordinates — a font behaves the same at every pixel size, with no fractional glyph positions. Bind a slot at the pixel size the text needs; there is no bind-time scale.

## Input and script-facing hooks

`ClientEngine::ProcessInputEvent()` receives frontend `InputEvent` values and raises higher-level script events such as:

- `OnMouseDown`, `OnMouseUp`, `OnMouseMove`;
- `OnTouchDown`, `OnTouchMove`, `OnTouchUp` for raw per-finger touch streams, plus `OnTouchTap`, `OnTouchDoubleTap`, `OnTouchScroll`, `OnTouchZoom` for aggregated gestures;
- `OnKeyDown`, `OnKeyUp`, `OnInputLost`;
- `OnScreenScroll` and `OnScreenSizeChanged`;
- map render-stage events such as `OnRenderMap_BeforeTiles`, `OnRenderMap_AfterSprites`, and `OnRenderMap_AfterFlushMap`.

Input semantics originate in `Source/Frontend/Application.h`; game-specific UI behavior should stay in scripts and GUI resources owned by the embedding project.

**Typed text is filtered here, not in the frontend layer.** `ProcessInputEvent()` strips C0 control characters and `DEL` from `KeyDown.Text` before raising `OnKeyDown`, and drops a `KeyCode::Text` event whose payload was nothing but control characters. Windows delivers Alt+numpad as an ordinary OS text-input event, so codes below `0x20` arrive as bare control characters, which would otherwise surface as junk glyphs in chat and text fields. Filtering by *character* rather than by the Alt modifier keeps AltGr, ordinary typing, and printable Alt codes (`Alt+0169`) working. Byte-wise filtering is safe for UTF-8 because every byte of a multi-byte sequence is `>= 0x80`.

`ProcessInputEvent()` is the correct place for this because it is the single point every input source funnels through — SDL events polled by `ProcessInputEvents()`, scripted `Game.Simulate*` calls, and an embedding project's automation bridge alike. A filter placed in the frontend/SDL layer would cover only the OS path and would be invisible to simulated-input tests.

Client scripts can synthesize local input through the same runtime path for automation and embedded-client probes. `Game.SimulateMouseMove(pos)`, `Game.SimulateMouseDown(pos, button)`, and `Game.SimulateMouseUp(pos, button)` preserve held-button state across a raw mouse gesture, including positions outside the render window; `Game.SimulateMouseClick(pos, button)` sends a complete mouse click or wheel event. `Game.SimulateTouchDown(fingerId, pos)`, `Game.SimulateTouchMove(fingerId, pos, offsetPos)`, and `Game.SimulateTouchUp(fingerId, pos)` send raw touch streams, `Game.SimulateTouchTap(pos)` sends a completed tap event, `Game.SimulateTouchScroll(pos, offsetPos)` sends an aggregated scroll gesture with signed pixel offsets, `Game.SimulateKeyPress(key, text)` sends one key down/up pair, and `Game.SimulateKeyboardPress(key1, key2, key1Text, key2Text)` remains available for two-key sequences. Two network notifications are synthesizable the same way: `Game.SimulateDisconnect()` delivers the `OnDisconnected` notification a real disconnect ends with, and `Game.SimulateInfoMessage(infoMessage, extraText)` delivers `OnInfoMessage`. Both leave the connection itself untouched — a probe testing the reaction to a dropped session must not end the session it reports through. `Game.SimulateLinkDelay(delayMs, jitterMs)` works on the connection itself: it slows the messages of both directions down until the next call. See [network latency emulation](../../troubleshooting/debugging.md#network-latency-emulation).

For local critter movement prediction, `ClientEngine::CritterMoveTo()` synchronizes any active `MovingContext` to the current client frame before starting a new movement or sending a stop request. It then normalizes the local hex/offset pair before the next request is sent, so rapid start/stop input does not report one-frame-stale or overlarge offsets to the server.

### Held-direction movement

`Critter.MoveToDir(dir, speed)` is a held direction — keyboard, D-pad or stick — not a path to a point ahead. It sets or steers the critter's *direct-move intent*, which lasts until `StopMove()`, a path order (`MoveToHex()`), or the critter leaving the current map (`UnloadMap()` drops it). A stop still sends `SendStopCritterMove` when local playback has already ended but the direct intent remains active; the server may still hold its lease.

Call `Critter.HoldDirectMove()` before map processing on each frame in which a pending server decision should hold local directional prediction. It keeps the current plan and sends no stop. Calling it twice in a frame has the same effect as calling it once. When the calls cease, the same plan recovers the deferred time at `ClientMovement.CatchUpRate`. A stop or replacement discards that time. The method ignores path orders and movement the game has ordered. A way to which the server corrected the direction is held like the direction's own plan.

`Critter.ReleaseDirectMove()` lets go of a held direction. The movement made for that direction ends at once and the server is told. A path order, and a movement the server has ordered since, play on. Use it where a script takes the keys away from the player; `StopMove()` would also end a movement that is not the player's direction. Steering another critter releases the one steered before.

The client materialises the intent itself:

- `ClientMovement.DirectMoveTraceSteps` bounds each trace. `ClientMovement.DirectMoveSlide` allows forward side steps around blockers. Extensions retain the ray and authoritative speed without rounding drift. Only full traces extend when `ClientMovement.DirectMoveExtendAheadSteps` remain.
- Numbered plans lease projected distance. Server and observers advance at most `ClientMovement.DirectMoveLeaseSteps` ahead of confirmed input. `SendCritterMoveLease` renews when `ClientMovement.DirectMoveLeaseRenewSteps` remain. Uplink stalls stop them at the lease regardless of speed corrections or usual transit delay. The two plans of one order set off from different places within the first hex, so a lease to the very end of a plan is sent one hex beyond it.
- `ClientMovement.DirectMoveRetargetImmediateAngle` turns, speed changes, starts and stops apply immediately. Smaller turns (45° with the default 60° threshold) wait for `ClientMovement.DirectMoveRetargetMinMs`; the latest input wins. Blocked directions retry at that interval.
- The way the server corrects a held direction to becomes that direction's own plan. It plays to its end without renewals, a turn or a release takes over from it at once, and the held input resumes after it. Movement the game has ordered plays to its end while the direction stays the same. A turn or a change of pace takes over from it at once.

Observers match `CritterMoveLease` by server movement revision and shift its boundary by joined path distance at current speed. The renewal also names the critter's progress, so a copy that waited at the old lease makes up the way it is behind by, whichever of the two links held the renewal back. `MovingContext::SetLeaseTime` pauses the clock there until renewal; `CritterHexView` draws the wait standing. See [direction traces](../maps-and-movement.md#direction-traces) and [tracing](../authority-and-networking/index.md#movement-synchronization-trace).

### Late plans catch up

Movement and ping messages carry sender-clock stamps (see [networking](../authority-and-networking/)). Each connection's `LinkDelayEstimator` measures excess over median receive-minus-send offset within `Network.LinkDelayWindowMs`, without shared clocks. Usual samples survive silence. A client can write any stamp, so the server counts no more lateness than a recent silence of the connection accounts for. Excluding lateness from `Network.LinkDelayLateMs` keeps stall bursts visible. Lateness persisting for `Network.LinkDelayRebaseMs` rebases usual transit independently of the bounded queue. The median keeps ordinary jitter from moving the server ahead of later stops.

Plans catch up from that minimum to `Movement.LateCatchUpMaxMs`, and the server gives a renewal the time its plan has waited at the lease, however short. The server puts the time on the plan's clock and walks the owed steps; observers play up to `ClientMovement.CatchUpSmoothMaxMs` at `ClientMovement.CatchUpRate` and skip the excess. Observers play server-ahead progress from where the copy is drawn, less the steps a joined copy has already walked; a newly visible copy starts at current progress unless it stands at the plan start.

A copy walks its way in the server's time, however far within the first hex it stands from the plan's start. Only a copy that joined further on, or one still running well behind, takes its own time for a way that is so much shorter or longer. A second plan that arrives while a copy still runs behind adds to what is left to make up.

Chosen input is not caught up. When the server returns or corrects the player's own order, the critter is placed at the plan's progress at once.

### Joining a plan already under way

`FindPathPrefixSteps` / `DropPathPrefix` join at the current hex within `Movement.PlanJoinMaxSteps`, without backward replay. The server first advances its previous plan to the moment the order was given, and joins only where the critter already was by then. Zero disables joining.

## Client-side validation tests

Use the smallest relevant test scope when changing client runtime behavior:

- `Source/Tests/Test_ClientEngine.cpp` — native client construction, entity registration and rendering resources with either scripting backend.
- `Source/Tests/Test_AngelScriptClientEngine.cpp` — AngelScript initialization, loop callbacks and client bindings.
- `Source/Tests/Test_ManagedScriptRuntime.cpp` — real managed client assembly loading and module initialization.
- `Source/Tests/Test_NativeScripting.cpp` — native script library loading and calls, in builds with `FO_NATIVE_SCRIPTING`.
- `Source/Tests/Test_ClientServerIntegration.cpp` — native transport, malformed payload and connection behavior.
- `Source/Tests/Test_AngelScriptClientServerIntegration.cpp` — client/server handshake, login, shared maps and connection events through AngelScript.
- `Source/Tests/Test_ClientDataValidation.cpp` — inbound remote-call payload validation for UTF-8, enums, floats, hashed strings, bools, truncation, and ref-type payloads.
- `Source/Tests/Test_ClientRuntimeApi.cpp` — client runtime ABI/export/result validation for the host/runtime split described in [Client Updater](client-updater.md).

Exact test target names are generated by the embedding project's CMake/BuildTools configuration; do not hard-code one project's target names in engine docs.

## Change checklist

When changing client runtime code, verify:

- `ClientEngine` startup/shutdown still leaves no stale registered entities or render targets.
- New network messages are documented in [Networking](../authority-and-networking/) and bound through `ClientConnection::AddMessageHandler()`.
- New synced state has a clear ownership boundary between Common entities/properties and client-only view state.
- Map presentation changes do not duplicate coordinate/pathfinding rules already owned by [Maps, Movement, and Geometry](../maps-and-movement.md).
- Resource changes describe whether they affect `ResourceManager`, `SpriteManager`, a sprite factory, `EffectManager`, or `RenderTargetManager`.
- Platform-specific rendering/input implications are reflected in [Frontend and Rendering](../rendering/), [Web Build, Packaging, and Browser Debugging](../../how-to/platforms/web-debugging.md), or [Android Build, Packaging, and Device Debugging](../../how-to/platforms/android-debugging.md) as appropriate.
