---
layout: default
title: Model Format and 3D Composition
document_id: model-format-guide
locale: en
permalink: /Docs/en/how-to/content/model-format.html
---

# Model Format and 3D Composition

FOnline uses `.fo3d` model descriptions to compose baked 3D meshes, converted source animations, layer-selected equipment, child models, particles, material overrides, and cut volumes into a client-side model instance.

Use this guide for the authoring and runtime model. Use the generated [token reference](../../reference/model-format/tokens.md), [asset and limit reference](../../reference/model-format/assets.md), [validation rules](../../reference/model-format/validation.md), and [canonical JSON model](../../../generated/model-format.json) for the exact current-revision contract.

## Scope and authority

The owning sources are:

- `Source/Tools/ModelMeshBaker.cpp` and `Source/Common/ModelMeshData.*` for `.fbx` / `.obj` mesh import, validation, and the mesh-only `LFMODMSH` payload;
- `Source/Tools/ModelSourceLoader.*`, `Source/Tools/ModelAnimationConverter.*`, and `Source/Common/ModelAnimationData.*` for source skeleton/clip extraction, compatibility analysis, Ozz conversion, and the native rig payload;
- `Source/Tools/ModelInfoBaker.cpp` for `.fo3d` parsing, include expansion, dependency and source validation, model-info serialization, runtime-rig creation, and animation metadata;
- `Source/Client/ModelManager.*`, `ModelHierarchy.*`, `ModelInformation.*`, `ModelInstance.*`, and `ModelAnimation.*` for strict runtime loading, shared immutable data, per-instance composition/pose state, animation controllers, and drawing;
- `Source/Frontend/Rendering.h` plus the generated CMake project interface for compile-time model limits;
- the model baker, mesh-data, source-loader, animation-data/converter/runtime, skeleton-compatibility, Ozz, and client-engine tests for executable grammar, wire, conversion, loading, and failure examples.

This page is reusable Engine documentation. An embedding project owns concrete model names, layer meanings, model-layer values, animation enums, art direction, equipment rules, gameplay timing, and visible validation scenes.

The exhaustive machine model is generated from `BuildTools/ModelFormatInterface.json`. Its generator compares the documented token set directly with `ModelDescriptionParser::ParseToken`; parser drift makes documentation validation fail.

## Pipeline overview

The model pipeline has two ordered bakers and shared source/conversion modules:

1. `ModelMeshBaker` runs at order `4`. It imports `.fbx` and `.obj` source files and writes a versioned, mesh-only `LFMODMSH` resource at the same path and extension. Clips and mutable pose data are not stored in this hierarchy payload.
2. `ModelInfoBaker` runs at order `6`. It parses concrete `.fo3d` files, validates references and source freshness, loads the selected source skeletons/clips through the per-bake `ModelSourceAssetCache`, converts a canonical runtime rig, and writes versioned `LFMODINF` with a required `LFOZZRIG` payload at the same `.fo3d` path. It also emits `ModelAnimationInfo.foinfo` for common duration and bounds lookup.

The client never parses authored text or source FBX/OBJ data. `ModelManager` loads shared mesh hierarchies, `ModelInformation` strictly loads one immutable model description and runtime rig, and each `ModelInstance` owns mutable controllers, pose matrices, children, particles, and render composition. Old headerless payloads and partial rig fallbacks are rejected.

`ModelInstance::GetParent()` returns the parent or null; `GetRoot()` returns the root or itself. Both preserve constness and borrow their results.

Files whose basename starts with `TEMPLATE_` are include-only. They affect concrete descriptions and bake timestamps, but are not emitted as independent `.fo3d` resources or `ModelAnimationInfo.foinfo` sections.

## Source mesh contract

### Supported inputs

Current `ModelMeshBaker` scans only:

- `.fbx` for skeletal or static meshes, skinning, material diffuse texture names, source skeletons, and animation clips;
- `.obj` for static models, attachments, and cut volumes.

Legacy `.x` and `.3ds` model paths are not current inputs. A file retaining one of those extensions is not selected by `ModelMeshBaker`.

### Import behavior

The mesh baker and source loader use pinned `ufbx` through separate owners. The mesh baker emits hierarchy, bind, vertex, index, skin, and material data; the source loader extracts validated skeleton/TRS/clip data for animation conversion. Embedded files are ignored, skinning is evaluated, skin weights are cleaned, and missing normals receive deterministic handling in the mesh path.

Author meshes with these constraints:

- faces must already be triangles;
- a concrete model must contain at least one drawable mesh;
- node names become bone names, and nodes with attached geometry become drawable mesh names;
- use one material per drawable node when deterministic texture ownership matters;
- the first material's file-backed `DiffuseColor` texture becomes texture slot `0`;
- texture filenames are stored without their original directory and later resolved relative to the baked mesh;
- only the first skin deformer is consumed;
- skin-cluster count must fit `FO_MODEL_MAX_BONES`;
- only `FO_MODEL_BONES_PER_VERTEX` influences are retained per vertex, then normalized;
- a non-skinned mesh receives a deterministic single-bone fallback;
- animation stack names are the clip names used by `.fo3d` `Anim` entries, but those clips are loaded from source and converted into the model-info rig rather than serialized into `LFMODMSH`;
- direct `.fbx` attachments must be rest-only: use a child `.fo3d` with explicit `Anim` mappings when an attached source contains clips;
- external animation sources should contain hierarchy and animation only. Drawable geometry is rejected unless the exact selected file has a temporary `AllowAnimationGeometry` exception.

The source loader rejects non-finite transforms, duplicate case-insensitive clip names, invalid durations or key times, excessive counts/depth, and malformed skeleton relationships before conversion. Animation sources may contribute compatible canonical joints that have no physical `ModelBone`; physical meshes and cuts remain in the base hierarchy.

The current default limits are:

| Project option | Runtime constant | Default |
|---|---|---:|
| `FO_MODEL_LAYERS_COUNT` | `MODEL_LAYERS_COUNT` | `30` |
| `FO_MODEL_MAX_TEXTURES` | `MODEL_MAX_TEXTURES` | `8` |
| `FO_MODEL_MAX_BONES` | `MODEL_MAX_BONES` | `54` |
| `FO_MODEL_BONES_PER_VERTEX` | `MODEL_BONES_PER_VERTEX` | `4` |

These are binary and shader shape contracts. If a project overrides them, its client binaries, baked model resources, `Critter.ModelLayers` data, effects, and packages must use the same values.

## Lexical syntax

A `.fo3d` file is a sequence of whitespace-separated tokens:

- `#` and `;` start a comment;
- there is no quoted-string or escape syntax;
- paths and names therefore cannot contain whitespace;
- one line may contain multiple directives;
- each directive consumes its required arguments and parsing continues with the next token;
- unknown tokens and missing arguments are bake errors;
- integer arguments accept numbers, explicit booleans, or enum names known to the baking metadata resolver;
- float arguments must parse as finite numbers.

Compact entries are legal:

```text
Layer 1 Value 2 Attach Hat.fbx Link Head RotY 180 Texture 0 Hat.tga
```

For maintainability, keep structural selectors (`Layer`, `Value`, `Root`, `Attach`) before the modifiers that apply to them.

## Minimal descriptions

A static model can be as small as:

```text
Model Props/Crate.obj
```

A skeletal model with one animation and one layer-selected attachment:

```text
Model Characters/Human.fbx
RotationBone Spine 0.6
RotationBone Head 0.4

Anim CritterStateAnim.Unarmed CritterActionAnim.Idle ModelFile Idle
Anim CritterStateAnim.Unarmed CritterActionAnim.Walk ModelFile Walk

Layer 1
Value 1
Attach Items/Hat.fbx Link Head
```

Enum names depend on the embedding project's metadata. Numeric examples in engine tests prove parser behavior but are not a recommended project vocabulary.

## Includes and templates

`Include` parses another file inline:

```text
Include TEMPLATE_Humanoid.fo3d mesh Human.fbx scale 0.9
```

Arguments after the path are name/value pairs. Before tokenization, every literal `%name%` in the included text is replaced with its value:

```text
# TEMPLATE_Humanoid.fo3d
Model %mesh%
Scale* %scale%
```

Important include rules:

- the include path is relative to the file containing `Include`;
- `Model`, `Attach`, and `CutVolume` paths inside the included text are relative to the included file;
- an `Anim` file other than `ModelFile` is resolved later relative to the concrete `.fo3d` output;
- include arguments consume the rest of their line, so do not place another directive after them;
- replacements are plain text, not token-aware substitutions;
- included content shares parser state with its caller;
- recursive includes are rejected;
- the newest timestamp in the complete include graph controls incremental rebaking.

Prefer self-contained templates that establish their own `Root`, `Layer`, `Value`, and `Mesh` context. A template that silently depends on caller state is difficult for humans, AI agents, and validators to reason about.

## Parser state

The parser tracks:

- the selected `Layer`;
- the selected `Value`;
- the current link receiving modifiers;
- the current `Mesh` selector used by `Texture` and `Effect`.

At file start, the current link is the default root. Top-level transforms and material modifiers therefore apply to the base model even without an explicit `Root`.

`Layer` or `Value`:

- updates that selector;
- clears `Mesh`;
- redirects the current link to a dummy object.

After selecting a layer/value pair, write `Root`, `Attach`, or `AttachParticles` before any transform, material, disable, or cut directive. Modifiers written while the dummy link is current are parsed but discarded.

There is no directive that restores `Layer` to the initial `-1` state. Author all default-root declarations before the first `Layer`, or put them in an earlier include.

`Root` also clears `Mesh`. `Attach` and `AttachParticles` create a new link and clear `Mesh`. Put `Mesh` after the link selector it should affect.

`Link` is stored only for a non-default, non-dummy link. On the default root it is ignored. A `Link` on a layer `Root` is serialized but has no child to attach; omit it.

## Layers and values

`Layer` selects an index in the fixed model-layer array. The valid range is:

```text
0 <= layer < FO_MODEL_LAYERS_COUNT
```

`Value` selects an exact project-defined integer. Zero means inactive and cannot create a layer `Root`, `Attach`, or `AttachParticles` entry.

At runtime, `ModelInstance::PlayAnim`:

1. copies the supplied model-layer array, or reuses the previous array;
2. applies exact `AnimLayerValue` overrides for the requested state/action pair;
3. resets the model to default-root data;
4. finds entries whose `Layer` and `Value` match;
5. applies root modifiers and material changes;
6. creates or retains child models and particles;
7. removes no-longer-selected children and particles;
8. regenerates combined meshes when composition changed.

A layer value is rendering composition state, not merely cosmetic metadata. Changing it can alter transforms, animation speed, visible geometry, materials, draw effects, cuts, child models, particles, and batching.

The meaning of every layer index and value belongs in the embedding project's documentation and tests.

## Root modifiers

`Root` selects the base model's default link when no layer has been selected:

```text
Root
Scale 0.9
RotX 90
```

With a selected non-zero layer/value pair, it creates a conditional root modifier:

```text
Layer 3
Value 2
Root
DisableMesh Torso
Texture 0 Armor.tga
```

Conditional root links can:

- add transforms and speed multipliers;
- override textures and effects;
- disable other layers;
- disable meshes;
- add cut volumes.

They do not create a child model.

## Model attachments

`Attach` requires a selected layer and non-zero value:

```text
Layer 1
Value 4
Attach Weapons/Rifle.fo3d Link RightHand
```

The child path is relative to the declaring file.

### Single-bone attachment

With `Link <bone>`, the complete child is parented to one validated bone:

```text
Attach Hat.fbx Link Head
```

The link's rotation, translation, scale, speed, materials, disables, and cuts apply inside the child model instance.

### Shared-skeleton attachment

Without `Link`, runtime pairs same-named child and parent bones:

```text
Attach ArmorTorso.fbx
```

Use this only for clothing or body-part assets authored against the same skeleton. Runtime creation fails if no common bones exist.

### Child descriptor versus direct mesh

Use `Attach child.fo3d` when the child needs its own:

- base mesh selection;
- nested layers or attachments;
- default material/effect policy;
- cuts;
- animation declarations;
- rendering flags.

Use direct `.fbx` / `.obj` attachment for a simple baked hierarchy. A child `.fo3d` is baked and validated independently; the parent validates that the descriptor exists and that the parent `Link` bone is valid.

A direct attachment has no description-level scale correction. Its static maximum-axis extent must remain within `Baking.ModelMinExtent` .. `Baking.ModelMaxExtent`; otherwise baking fails with the measured extent and limit. Use a child `.fo3d` when an explicit scale is part of the composition. Mesh nodes with a negative transform determinant are rejected earlier by `ModelMeshBaker`: reset/freeze mirrored geometry to a positive transform before export instead of relying on the baker to flip normals and winding.

## Mounted riders, IK and driven bones

A vehicle or mount description declares where another critter's live model may sit and which of the rider's limbs it
pulls; the rider's own description declares its limbs. The engine composes both models in one atlas frame with one
shadow, so the rider occludes and is occluded per pixel instead of being sorted as a separate sprite.

```text
# Vehicle
Seat Seat
SeatIk Seat HandL Grip_L
SeatIk Seat HandR Grip_R
DrivenBone Steer Z 30

# Rider body
IkChain HandL L_UpperArm L_Forearm L_Hand
IkChain HandR R_UpperArm R_Forearm R_Hand
```

- `Seat <bone>` declares a seat. The rider's model root is placed on the seat bone, so the seat bone carries the full
  root orientation the rider expects (a Z-up source exported with a Y-up root compensates that rotation on the seat).
- `SeatIk <seat> <chain> <target>` pulls the rider's chain of that name to the target bone after the rider's pose is
  evaluated. The end bone origin reaches the target; the bend plane and elbow side come from the evaluated pose; an
  out-of-reach target stretches the limb toward it. A rider that does not declare the chain keeps its animated limb.
- `IkChain <name> <start> <mid> <end>` names a two-bone limb; the bones must descend from start to mid to end.
- `DrivenBone <bone> <axis> <max-degrees>` lets client scripts turn a bone about its own axis on top of the playing
  clip: a steering wheel, front wheels, a turret. The axis is `X`, `Y` or `Z`, or the same with a leading minus, which
  reverses the turn. The angle comes from the event
  [`Game.OnCritterAnimationDrivenBone`](model-animation.md#runtime-and-script-lookup), and the pose limits it to
  the maximum, a value in `(0, 180]`. Without a handler the bone keeps its clip pose. A description holds at most eight
  `DrivenBone` and [`RotationBone`](#other-flags) entries together, and a bone may appear in only one of them.

Client scripts mount and unmount riders with `Critter.MountCritter(rider, seatBone)` and
`Critter.UnmountCritter(rider)`. Only a critter attached to this critter can be mounted; the mount ends by itself when
the attachment ends or either critter leaves the map. While mounted, the rider's own map sprite is hidden, its
animation, layers and animation callbacks keep working on the mounted model, and `Critter.GetBonePos` on either
critter resolves bones in the vehicle's frame. `Critter.IsMounted()` exposes the state.
Mounting is presentation only: positions, attachment and every server rule stay with the attachment system.

## Particle attachments

`AttachParticles` is layer-selected:

```text
Layer 8
Value 1
AttachParticles Particles/Jet.spk Link Backpack
MoveY 0.15
RotY 90
```

The particle path is a global baked-resource path, not relative to the `.fo3d` file. Reference the generated `.spk` or `.efk` resource rather than its `.spark` or `.efkproj` authoring source. Always provide a valid `Link` bone; runtime particle creation requires it.

The link's `MoveX`, `MoveY`, `MoveZ`, and `RotY` feed particle placement. The particle instance remains alive while the exact layer/value link stays active and is removed when composition changes.

The attached resource's XML, registered SPARK objects, renderer fields, effects/textures, runtime cache, and visible validation are owned by [Particle Format And Runtime](particle-format.md). Model-bone particles use the direct 3D composition path rather than `ParticleSprite`'s atlas/direct-scene selector.

Use `Critter.GetBoneSpriteMapAnchor` for independent [map effects](particle-format.md#integration)
that meet the displayed model. `Critter.GetBoneMapAnchor` preserves physical bone depth,
which differs from the submitted plane of a cached atlas model.

## Transforms and speed

Per-link fields are:

- `RotX`, `RotY`, `RotZ` in degrees;
- `MoveX`, `MoveY`, `MoveZ` in model coordinates;
- `ScaleX`, `ScaleY`, `ScaleZ`;
- `Speed` as a playback multiplier.

`Scale` sets all three scale axes.

Every field has assignment, additive, and multiplicative forms:

```text
Scale 0.9
Scale+ 0.1
Scale* 1.5

RotY 90
RotY+ 15
RotY* 0.5
```

The `+` and `*` forms use special zero initialization:

- if the current field is zero, the operand becomes the field value;
- otherwise addition or multiplication is applied normally.

This lets a template use `Scale* 0.9` or `Speed* 1.2` without requiring an earlier assignment. It also means declaration order is observable.

At runtime, zero means identity/no contribution. Non-zero transforms are multiplied into the current model transform. A negative final `Speed` is rejected during baking; zero means no speed contribution.

## Meshes, textures, and effects

`Mesh` selects a drawable node by name:

```text
Mesh Torso
Texture 0 Armor.tga
Effect Effects/Armor.fofx
```

`Mesh All` clears the selector, so following material directives target every drawable mesh in the current link's model.

`Subset` is obsolete. The parser consumes its argument and logs a warning, but does not select anything. Never use it in new content.

### Textures

```text
Texture 0 Diffuse.fofrm
```

Slots are in `[0, FO_MODEL_MAX_TEXTURES)`; `Mesh` selects drawable targets. Paths
are relative to the mesh. Unconditional slot-0 `Texture` replaces imported diffuse,
whose source may be consumed. Baker validates effective defaults; runtime loads
them for enabled meshes after overrides and attachment links.

A texture requires a published SpriteInfo output with one direction and one frame.
Use FOFRM `Size` to bake a smaller image from a large source; only the root output
is shipped. Select a direction explicitly with FOFRM `InputDir`. Cropped sprite
meshes restore the full logical canvas before upload, preserving the image's UVs.
`TextureAnimation` is unsupported and fails as an unknown directive; multi-frame
texture resources fail validation at both bake time and runtime.

In an attachment, `Parent` or `Parent_<mesh>` inherits the parent's current static
texture at the same slot. Use an explicit mesh suffix when the parent has several
meshes. Root `Parent` fails.

The client accepts only the current LFMODINF schema of baked model descriptions.
After an Engine update that changes it, rebuild the matching binaries and rebake the
model descriptions.

### Map character quality

`Model.Quality` sets the detail and the redraw rate of map characters. It takes one of these words, case-sensitive:

| `Model.Quality` | Map sprites |
| --- | --- |
| `Fixed` | Common rate of `Render.ModelAndParticleFPS`, standard mesh, 2× rasterization. An empty value means the same |
| `Automatic` | Automatic selection by visible population, frame time, zoom and activity |
| `Maximum` | Maximum detail for all visible characters |
| `Balanced` | Population bands with standard detail as the background ceiling |
| `Performance` | Lowest background level, standard detail for the player and hovered characters |

The bake refuses any other word, and so does a client at its start. Keep `Model.DisableShadows` at `False` in ordinary profiles. For debugging and performance measurements set it to `True` to skip projected shadows in atlas sprites together with the frame space reserved for them. Both settings leave direct scene drawing alone.

Automatic selection starts at 60, 30, 20 and 12 updates per second for up to 8, 25, 60 and more than 60 visible characters respectively. Updates rotate through each group with a fractional remainder. Under load the background batch can be capped, so these rates are targets. A single slow frame cannot change the geometry level. The player and hovered actors have a separate budget. Moving actors and one-shot actions get at least the medium quality target. A forced redraw bypasses the update schedule. Animation time comes from the actual interval between poses.

A mount or vehicle is scheduled by the most demanding critter aboard. It joins
the player's budget while it carries the player, and the action queue while
a rider plays a one-shot action.

Characters off screen do not count toward the visible population. The player
keeps 60 updates per second there. Other characters move to queues of their
own: 24 updates per second during a one-shot action, because scripts wait for
its events and its end, 12 while moving and 4 when idle. Authored events such
as footsteps fire with the pose that reaches them, so off screen they can be
late by up to one such interval. In every mode except `Fixed` these schedules replace `Render.ModelAndParticleFPS` for map characters. That
setting still paces `Fixed` and models outside the map schedule, such as
interface previews.

Detail drops after 0.3 seconds of sustained demand and rises after
0.9 seconds, in `Balanced` as well. In `Automatic` a zoom of 1.75 or closer gives up to
25 visible characters one more level of detail. `Automatic` also counts frame time as
load when it stays above limits chosen for 60 FPS. A lower frame rate cap, set by
`Render.FrameRateCap` at start and by `Game.SetFrameRateCap` later, raises them in
proportion while `Render.VSync` is off. Only the desktop client
paces itself to the cap, so on the web, iOS and Android the limits stay
where they are. Any other limiter, such as vertical synchronization, a driver
setting or a battery saver, looks the same as a slow computer. With 2 to 25
visible characters and unscaled limits, `Automatic` lowers the detail below about
42 FPS. Once it is at one of the two lowest levels, whatever lowered it, the
upper two levels return only above about 53 FPS.

At the busiest automatic level, ordinary movement has its own rotating budget.
Up to 32 moving actors can all refresh in one frame. For larger groups the
limit is 32 or half the group rounded up, whichever is greater. A stable group
can therefore refresh in two frames when all poses are due. Movement off screen
has the same limit in its own queue. An actor playing a one-shot action uses
the action queue even while moving. This cap leaves the action queue, player,
hovered actors and the other quality modes unchanged.
It affects the rendered pose only. Map positions still advance every tick.
In every mode except `Fixed` moving the sprite alone does not force an atlas update.
`Fixed` draws a new pose at every movement step. In every mode a particle system
on the model or any of its attachments still requests an immediate redraw
to compensate for the movement of the emitter in world space.

An optional `Name_Lod0.fbx` next to `Name.fbx` replaces its geometry at maximum detail. `Automatic`, `Maximum` and `Balanced` load it automatically, `Fixed` and `Performance` never read it. Include both files in the client pack. The files must have identical node order, names, skin palette, inverse bind matrices and diffuse texture names. Keep the same bind space and fit the original animated bounds. The two lower levels use the original vertex stream. Active cuts that change topology retain their own clipped geometry.

When the mesh baker can reduce a drawable with at least 64 triangles it sets flag 1 of LFMODMSH schema 1. After the ordinary hierarchy, each drawable in preorder contributes two uint32 counts, each followed immediately by that many indices in the configured width. Target counts are 55% and 25% of the original triangles. Boundary locks and error limits take precedence. An empty stream retains the next finer level. Flag 0 retains the original byte layout. Use a baker and a client of the same Engine revision.

### Effects

```text
Effect Effects/SkinnedArmor.fofx
```

Effect paths are global baked-resource paths loaded for model usage. `Parent` and `Parent_<mesh>` copy the parent's current effect using the same attached-child rules as textures.

Model textures load on demand onto shared 4096 × 4096 atlas pages. Each one takes its
own size plus a one-pixel border on each side. See
[atlas geometry](../../explanation/rendering/index.md) for page sizes and allocation.

Meshes can share a draw only when the effect, face culling mode and set of
occupied texture slots match. In each occupied slot the textures must use
the same atlas page. Diffuse UVs are stored per vertex, so two diffuse images
on that page can share a draw. Auxiliary textures also need matching atlas
rectangles. Check representative compositions after changing materials.

## Disabling layers and meshes

`DisableLayer` accepts hyphen-separated layer indices:

```text
DisableLayer 5-6-7
```

When the link is active, those layer slots are skipped inside the affected model instance.

`DisableMesh` accepts hyphen-separated drawable node names:

```text
DisableMesh Hair-HelmetBase
```

`DisableMesh All` stores a wildcard and disables every mesh in the affected model instance.

Use disables to express mutually exclusive composition, but keep project layer ownership explicit. Cyclic or order-dependent exclusion policy quickly becomes difficult to test.

## Cut volumes and severing

Cuts open a mesh so that one model description gives the same wound or separation for every body and every equipment
combination on its skeleton. Two directives on the current link do this:

```text
CutVolume CutVolumes/Helmet.obj All HeadVolume
Sever Spine_1 All
```

`CutVolume` takes the volume `.fbx` / `.obj` path relative to the declaring file, hyphen-separated target layers or
`All`, and hyphen-separated drawable shape names of that file or `All`. The baker classifies every selected shape from
its geometry and stores the primitive, not the file, in the baked description:

- a box when every vertex lies on a corner of the shape's local bounds;
- an ellipsoid when the vertices fit an axis-aligned ellipsoid around the bounds center (a sphere of any tessellation);
- anything else, a skinned shape or a shape flat along an axis fails the bake.

Rotate and scale a primitive through its node transform. Each mesh of a selected layer loses the part inside the
primitives. A triangle that a primitive crosses without covering any of its vertices is halved along its edges, up to
six times, until a vertex falls inside, so a coarse mesh is cut too; the limit leaves only slivers at the primitive edge.

`Sever` takes a bone of the declaring description's model and the target layers. A vertex belongs to the bone subtree
when at least half of its skin weight does. Triangles crossing that boundary are split along it into coincident
vertices of both sides, and every vertex keeps only the influences of its own side. Animate the subtree away from the
rest and the parts separate without stretching, whatever shared-skeleton attachments are worn. Add authored
attachments (`Attach` on the same layer value) for stumps and inner parts.

`All` layers expands to every compile-time layer except the currently selected layer, so a cut never opens the
attachments of its own layer value. At default-root scope all layers are included. A `~` prefix removes a layer from the
list wherever it stands (`All-~Layers::Backpack`), which keeps a rigid accessory such as a backpack or a stove pipe whole. A cut declared anywhere in the
model tree applies to every mesh of its layers; the layer of an attachment's mesh is the root-level link that brought
it in. Bone-linked attachments are cut in their bind placement on the link bone.

The client cuts each mesh once per composition and shares the result between model instances. A cut edge gets one
interpolated vertex shared by both neighbouring triangles, so the mesh stays indexed.
The renderer batches meshes opened by a cut or sever separately from intact meshes.
Only the opened meshes draw both sides. The default model effects shade their back
faces as the inner surface. An intact attachment retains back-face culling even
when it shares an atlas page and pose with the cut body. Every effect a cut mesh
uses must declare `CullVariants = True`.

A model with an active cut or sever also clips below its ground plane: parts of the cut body that an animation throws under
the ground (flying chunks, torn halves) are not drawn, with a tolerance of `0.04` model units under the plane. The
renderer passes the tolerance in `GroundPosition.w`, and both the body pass and the shadow pass of the default model
effects discard the fragments below the plane, so such a part leaves no shadow either and no validation of the
animation height is needed. A project effect that replaces them
should do the same.

## Rendering controls

### Automatic model-sprite layout

`DrawSize` and `ViewSize` are removed legacy directives. `ModelInfoBaker` writes
aggregate, view/name, and per-animation bounds to `ModelAnimationInfo.foinfo`
version 2; the view/name bounds are those of the
[resting clip](model-animation.md#resting-pose). At runtime the client projects those bounds for
each direction, extends them with enabled child models and layers, and derives the
offscreen frame, visual anchor, lighting envelope, and interaction/view rectangle.

Every non-particle child link serializes a validated root-space AABB; the
default link and particle links carry no geometry payload. The baker includes
disabled meshes, nested descriptions, link transforms, and the parent's sampled
animations when calculating that envelope. Runtime framing unions the active
animation bounds with the selected link envelopes and projects only their
corners—there is no per-frame weighted-vertex sweep. Live particles can still
force bounded expansion and rerender when they exceed the baked geometry
envelope. Authors therefore tune source transforms, animation reach,
attachments, and `Geometry.WorldUnitPixels`, not fixed pixel rectangles inside
`.fo3d`.

Validate every direction and representative animation in a visible client. Use
`Game.DumpAtlases()` or the mapper's **Dump atlases** command when diagnosing clipping,
unexpected empty space, polygon edges, or crop placement. See
[Baking Pipeline](../../explanation/content-pipeline/baking.md#shared-animation-metadata) and
[Frontend and Rendering](../../explanation/rendering/#sprite-and-model-atlas-geometry) for the binary and
runtime contracts.

### Other flags

- `DisableShadow` disables model shadow drawing. How far the drawn shadow's edge fades is the
  `Model.ShadowBlur` setting; see [Frontend and Rendering](../../explanation/rendering/#sprite-and-model-atlas-geometry).
- `DisableAnimationInterpolation` selects nearest-key sampling when the baked runtime rig is loaded.
- `DisableBackwardAnim` always reports the `Moving` animation context, never `MovingBack`, and aligns look direction with movement.
- `RotationBone <bone> <share>` enables the movement overlay controller and turns a validated body bone from the body direction toward the look direction by a share, in `(0, 1]`, of the angle between them, about the X axis of its parent joint. Repeat it to spread the turn over several bones. Shares along one chain add up: with `0.6` on the spine and `0.4` on the head, the torso covers 0.6 of the angle and the head all of it. The movement clip poses the bones that no rotation bone carries; see [Runtime timeline and phase callbacks](model-animation.md#runtime-timeline-and-phase-callbacks).
- `FastTransitionBone <bone>` resets transition state for a newly attached child using that link bone.

## Animation boundary

Each model instance resolves the runtime joint names for a body or movement track when it first
contributes to the pose. Advancing time or changing the blend weight reuses that mask. Binding a
clip again, even the same clip, invalidates the track's mask. A fast transition also invalidates
the outgoing track's mask because it can suppress individual joints during the blend.

The `.fo3d` animation directives are:

```text
Anim <state> <action> <ModelFile|animation-source> <clip|~clip|Base>
AnimSpeed <state> <action> <positive-factor>
AllowAnimationGeometry <external-animation-file>
AnimLayerValue <state> <action> <layer> <value>
StateAnimEqual <from> <to>
ActionAnimEqual <from> <to>
FastTransitionBone <bone>
RotationBone <bone> <share>
DisableAnimationInterpolation
DisableBackwardAnim
```

Use [Model Animation](model-animation.md) for:

- first-entry-wins tuple behavior;
- `ModelFile`, `Base`, and reversed `~clip` lookup;
- source skeleton compatibility, conversion into the required runtime rig, and the temporary external-animation geometry exception;
- one-step aliases;
- effective duration;
- common versus loaded-client lookup;
- animation substitutions and validation.

`AnimLayerValue` applies to the exact requested pair before model composition. Alias resolution belongs to animation lookup; do not assume an alias also rewrites the key used for layer overrides.

`AllowAnimationGeometry` is a narrow migration aid, not a normal asset policy. It names one exact external file selected by `Anim`, resolves from the final concrete `.fo3d`, and is consumed only by baker validation. It is not serialized. Duplicate paths, duplicate resolved targets, non-selected files, and exceptions left behind after geometry removal are hard errors. Repair the source into a geometry-free animation export while preserving required helper/bone hierarchy, then remove the exception in the same asset migration.

3D skeletal animation is separate from the 2D `Motion` contract in [Sprite Root Motion](sprite-root-motion.md).

## Runtime loading and caching

`ModelManager::CreateModel(name)` accepts:

- a baked `.fo3d` description, which creates full model information and composition behavior;
- a baked mesh path, which creates a basic rest-pose hierarchy-backed model without `.fo3d` declarations or an animation controller.

Descriptions and meshes are cached by name. Clips, remaps, bindings and skeletons belong to `ModelInformation`; poses, matrices and children belong to `ModelInstance`. Unlinked joints follow parents. Layer changes reuse links by baked id and remove unmatched children and particles.

Cuts are applied to each visible mesh before batching. A cut that removes all
triangles leaves nothing to draw. Appending a mesh must keep the resulting
vertex indices within `vindex_t`. If no existing batch can accept the mesh,
the renderer starts a new one. It reports an error if the mesh alone exceeds
the capacity of an empty batch.
This applies to mounted characters and their equipment as well.

The skin palette holds up to `FO_MODEL_MAX_BONES` bindings per batch (54 by
default). With the default model effect, a mesh can reuse a slot already in the
batch when both bindings resolve to the same pose owner and joint, and the
inverse bind matrices match byte for byte. A linked child joint resolves to
its parent only if it copies the parent's world matrix directly. Equal bone
names alone do not qualify. Only the palette indices change. Vertex weights
are preserved. Custom effects retain their original binding order.

Do not mutate or parse the baked binary `.fo3d`, `.fbx`, or `.obj` payloads from project scripts. Their binary layout is a private baker/runtime contract.

## Failure behavior

`ModelInfoBaker` rejects or reports:

- missing `Model`;
- missing, unreadable, stale, or malformed baked meshes and their source files;
- a primary mesh with no drawable geometry;
- missing default diffuse textures;
- missing explicit textures, effects, particles, child descriptions, or cut files;
- invalid layer or texture indices;
- zero layer values for `Root` / `Attach`;
- missing bones or drawable mesh references;
- more than eight rotation and driven bones, a bone declared twice among them, or a share or limit outside its range;
- malformed include graphs or replacement pairs;
- invalid or non-finite numbers;
- negative link `Speed`;
- non-positive `AnimSpeed`;
- unknown animation enums, missing clips, incompatible source skeletons, or invalid runtime-rig conversion;
- direct attached FBX files with clips, external animation files with unexpected drawable geometry, and duplicate/non-selected/stale `AllowAnimationGeometry` exceptions;
- mirrored mesh nodes and direct FBX/OBJ attachments outside the configured Engine world-unit extent;
- invalid cut layers, missing or unclassifiable cut shapes, and missing sever bones;
- unknown tokens.

Runtime loading repeats critical binary and range checks. Runtime exceptions indicate corrupted/stale baked data or a validation gap; do not catch them and substitute an unrelated model as a silent fallback.

## Legacy content warning

Do not infer current support from old FOnline project files. In particular:

- `.x` and `.3ds` are not selected by the current mesh baker;
- `AnimEqual` was replaced by the domain-specific `StateAnimEqual` and `ActionAnimEqual`;
- `CalculateTangentSpace`, `RenderFrame`, and `RenderFrames` are not current tokens;
- `Subset` is accepted only as an obsolete warning path and has no selection effect.

Port legacy assets by first translating them to the current source formats and grammar, then validating the result against the current Engine revision. Legacy project content is evidence of historical usage, not a normative format specification.

## Authoring practices

For maintainable model descriptions:

1. Keep default-root declarations before the first `Layer`.
2. Give every concrete description exactly one intentional final `Model`.
3. Prefix include-only files with `TEMPLATE_`.
4. Make templates establish their own selector context instead of inheriting caller state.
5. Use enum names for state/action and project layer constants where metadata exposes them.
6. Document every project layer index, allowed value, owner, and conflicting layer.
7. Use one drawable node per independently overridden material or effect.
8. Use direct mesh attachments for simple props and child `.fo3d` descriptions for reusable composed objects.
9. Always give particle attachments an explicit `Link`.
10. Use exact case in paths, bone names, mesh names, animation stacks, and effects.
11. Keep cut volumes simple and purpose-built.
12. Exercise the full layer combination matrix, not only each attachment in isolation.
13. Export external animation files without drawable geometry; preserve required helper/bone hierarchy and tracks when repairing older files.
14. Treat every `AllowAnimationGeometry` line as temporary migration debt with a named source-repair owner, then remove it as soon as the export is clean.
15. After source-loader, converter, mesh-wire, or animation-source changes, run a full force bake followed by an incremental bake to prove both conversion and dependency timestamps.

For AI-authored content, record the intended parser state before emitting each modifier:

```text
current layer = 3
current value = 2
current link = Attach Armor.fo3d
current mesh = Torso
next directive = Texture 0 Parent_Torso
```

If that state cannot be stated unambiguously, split the compact line or make the selectors explicit.

## Validation workflow

After changing model assets or descriptions:

1. Regenerate and validate the format reference:

   ```powershell
   python BuildTools\docs_model_format.py --write
   python BuildTools\docs_model_format.py --check
   python -m unittest BuildTools.tests.test_docs_model_format
   ```

2. Run focused Engine model tests:

   ```powershell
   .\Binaries\Tests-Windows-win64\LF_UnitTests.exe "ModelBaker*"
   ```

3. Rebake the embedding project:

   ```powershell
   cmake --build Build\Auto --config RelWithDebInfo --target BakeResources
   ```

4. Launch a visible client scene that covers:

   - automatic framing, view/name anchoring, and atlas crop bounds;
   - every authored layer/value;
   - single-bone and shared-skeleton attachments;
   - particles;
   - texture/effect inheritance;
   - mesh/layer disables;
   - cuts;
   - idle, movement, turn, backward, and action animations;
   - shadows and animation interpolation.

5. Record project-specific layer semantics, expected screenshots, and regression routes in the embedding project's documentation.

A clean bake proves grammar, asset closure, enum/range validity, and baked serialization. It does not prove pose quality, scale, clipping, material appearance, animation blending, cut geometry, interaction bounds, or performance.

## Change routing

When changing:

- `.fo3d` tokens, parser state, include behavior, path rules, or validation: update this guide, `BuildTools/ModelFormatInterface.json`, generated model-format outputs, and focused tests;
- `.fbx` / `.obj` import, skinning, material extraction, animation-stack conversion, or model limits: update the asset and limit contract and run native mesh-baker tests;
- model layers, attachments, particles, transforms, textures, effects, cuts, batching, or rendering flags: update composition/runtime sections and validate a visible client scene;
- animation tuples, aliases, speed, duration, or script lookups: update [Model Animation](model-animation.md);
- 2D frame offsets or walk/run sprite phase: update [Sprite Root Motion](sprite-root-motion.md);
- project model catalogs or layer meanings: update only the embedding-project documentation while linking back to this reusable contract.
