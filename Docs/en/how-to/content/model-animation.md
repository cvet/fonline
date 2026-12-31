---
layout: default
title: Model Animation Metadata and Duration
locale: en
document_id: model-animation
permalink: /Docs/en/how-to/content/model-animation.html
---

# Model Animation Metadata and Duration

This guide documents the reusable FOnline contract that maps authored model-animation sources, their clip events and `(state, action)` pairs into the client runtime rig and common effective-cycle metadata. It follows the current source loader, converter, `ModelInfoBaker`, client lookup, common metadata registration, script exports, and engine tests. An embedding project may define its own model names, animation enum usage, gameplay timing, and fallback policy, but it should not reimplement the engine lookup or parse private baked payloads.

## Contract status

This is the Engine-owned production contract for `.fo3d` animation tuples, authored playback speed, one-step aliases, canonical rig conversion, authored clip events, effective-duration metadata, and typed duration and event lookup. Engine source and tests are normative. Last Frontier and FOnline TLA are discovery and compatibility evidence only; their assets, enum policy, timing policy, and historical tokens do not extend the grammar.

The contract is independently usable without either project checkout. Project evidence is recorded in `BuildTools/ExternalProjectEvidence.json`, while this page re-derives every promoted claim from current Engine source and tests.

## Scope and authority

The owning sources are:

- `Source/Tools/ModelSourceLoader.*` for source skeleton/TRS/clip/event extraction, validation, and per-bake single-flight caching;
- `Source/Tools/ModelAnimationConverter.*` and `Source/Common/ModelAnimationData.*` for canonical compatibility analysis, Ozz conversion, and the versioned runtime-rig wire contract;
- `Source/Tools/ModelInfoBaker.cpp` for `.fo3d` animation tokens, dependency and geometry validation, effective-duration calculation, alias materialization, `LFMODINF`/`LFOZZRIG`, and `ModelAnimationInfo.foinfo` output;
- `Source/Client/ModelInformation.*`, `ModelAnimation.*`, and `ModelInstance.*` for strict rig loading, one-step alias lookup, timeline/sampling/pose ownership, and loaded-instance duration queries;
- `Source/Common/AnimationInfo.cpp` for duration/bounds decoding and `Source/Common/EngineBase.cpp` for common metadata registration and lookup;
- `Source/Scripting/CommonGlobalScriptMethods.cpp` and `Source/Scripting/ClientCritterScriptMethods.cpp` for script access;
- the model baker, source-loader, animation-data/converter/runtime, skeleton-compatibility, Ozz, client-engine, and common script-method tests for executable examples and failure behavior.

Use [Model Format](model-format.md) for the complete `.fo3d` language, FBX/OBJ inputs, layers, attachments, transforms, materials, cuts, rendering controls, and runtime composition. This page owns the narrower tuple, alias, speed, duration, and script-lookup contract; project gameplay policy remains project-owned.

## Project playback selection

Native `CritterStateAnim` and `CritterActionAnim` declare only `None = 0`. Other values, their names and their gameplay meaning belong to project metadata; numeric pairs in the examples are project-owned.

`OnCritterAnimationPlaybackInit(cr, stateAnim&, actionAnim&, contextItem, context, movingSpeed, flags&, normalizedPosition&, speed&)` selects identifiers and playback independently. `CritterAnimationContext` reports Default, Moving, MovingBack, TurnLeft, TurnRight or Action. The tools show a critter outside a map in its [resting pose](#resting-pose) without calling the subscriber. Direction and body rotation remain generic geometry. The engine never substitutes a named walk/run/idle/death action based on an identifier or critter condition.

`movingSpeed` is the movement plan speed, divided by model scale for 3D playback. Network catch-up advances movement time separately. `CritterAnimationFlags::Freeze` holds `normalizedPosition` in [0,1]; `Movement` aligns 2D sprite frames and visual offsets with world movement, irrespective of the action number. Freeze takes precedence. The requested speed must be finite and positive and multiplies authored clip speed and instance/global playback adjustments. Queued frozen actions remain selected until stopped; ordinary queued actions play once. Projects choose condition-specific poses and walk/run thresholds in their subscriber.

The Action context receives the same effective movement speed, or zero when stationary. A frozen model body owns the whole skeleton even while moving, and normalized time 1 holds the final pose without wrapping. Changing only the selected 3D playback speed preserves the current phase; changing normalized time seeks to that position. Frozen turns can be selected again with a different time or flags. Stopping the action queue immediately selects the current default or movement animation again.

For a queued action, a selection, sprite-resolution, or processing callback can stop the action or replace it with another. The interrupted action does not continue into playback, and its context stays alive through the callback. A replacement remains selected even if validation of the interrupted selection subsequently fails. If a callback unloads the map and destroys the actor, queued processing stops before using its model or sprite again.

During a direction change, an animation-selection callback can also unload the map or replace the model. The active actor and model remain alive until the callback returns, and the interrupted direction change stops before firing another selection for a destroyed actor.

A non-frozen turn completes after the remaining clip duration from its selected normalized start. Changing its speed updates the completion deadline from its current position.

## Authored clip events

An animation clip may carry named moments: a foot touching the ground, a muzzle flash, a sound cue. They belong to
the clip, so every state/action pair that plays it, every playback speed and every reversed binding meets them at
the right pose without per-model constants in scripts.

The source is the user string property `AnimationEvents` of an FBX animation stack. Its value lists entries
`Name[:Bone]@Seconds` separated by `;`; seconds count from the start of the stack. The name and the optional bone
are UTF-8 tokens without whitespace, control characters or the `:`, `@`, `;` and `|` separators. The bone names the
node that gives the event its point and must exist in the same source file; an event without a bone has no point.
Whitespace around entries and empty entries are ignored, and entries are sorted by time.

```text
FootstepL:L_Toes@0.4;FootstepR:R_Toes@0.833;Shot@0.25
```

`ModelSourceLoader` rejects a malformed entry, a time outside `[0, duration]` and an unknown bone. The converter
keeps the events with their clip in the runtime rig (schema 2 of `LFOZZRIG`), and `ModelInfoBaker` writes every
materialized pair's events into `ModelAnimationInfo.foinfo` as a phase of the pair's cycle in playback order. A
reversed binding (`~clip`) meets an authored time `t` at `duration - t`; `AnimSpeed` changes the pair duration but
not the phase. How a project authors the property belongs to its export pipeline.

## Runtime timeline and phase callbacks

For a non-negative elapsed step, each enabled controller track advances by the
integral of its current speed over elapsed time. Enable, disable, speed and weight events take effect at their actual
timeline boundaries. A linear speed ramp therefore advances by its average speed,
including when a displayed frame crosses the ramp or a stop. A new speed or weight
event replaces an active ramp of that kind from its own start time. Equal-time
events retain insertion order. `ResetEvents` clears schedules and resets event time
without seeking the current tracks; `Copy` shares animation bindings but creates
fresh tracks and event time.

A joint supplied by one active track takes its full local transform even while
the track's weight is below one. A joint absent from both body tracks uses the
rest pose. Movement replaces only the joints supplied by its active tracks and
their masks. A stationary character without a movement track skips evaluation
of that layer. The final rotation still goes through normalization before
procedural adjustments and the calculation of world matrices.

Tracks loop by default. One-shot actions, frozen poses, initialization and movement
turns use non-looping sampling; their position at or beyond the clip duration samples
the final pose instead of wrapping to the first. Reverse playback holds the opposite
authored endpoint. `Freeze` at normalized time 1 selects that exact endpoint. The
looping choice follows each track through transitions and into the runtime pose.

Clip events use the interval strictly after the previous position through the new
position, including its endpoint. Seeking to a later start does not replay earlier
events. A completed one-shot may reach an event at its end, but it does not reach an
event at time 0 as a new cycle. Re-posing an unchanged position does not repeat
events. A looping event fires once per displayed advance if its time was crossed,
even when that advance spans several cycles; it does not synthesize one invocation
per missed cycle.

Only the current track of a controller reaches events; a track fading out during a
transition does not, so a clip change never repeats an event. While the movement
overlay plays (a model with `RotationBone`), the movement clip poses the bones
outside the turned part: those that are neither a rotation bone nor below one,
normally the pelvis and the legs. An event of such a bone comes from the movement
track; every other event, including one without a bone, comes from the body track.
The same leg event of a body clip is therefore not repeated, and a step still
arrives while the body plays another action. A model instance reports the reached
events of its own clips through its animation-event callback; the client forwards
those of critter models to the script event `OnCritterAnimationEvent`.

A negative elapsed step retains the existing backward clock and endpoint event
evaluation; it does not reconstruct removed events or reach clip events.
Timeline and track times retain nanosecond precision, and an invalid advance leaves
all tracks and their event clock unchanged. These presentation contracts do not
define server attack timing, damage or visibility policy.

## Authoring animation tuples

`ModelInfoBaker` bakes non-template `.fo3d` model descriptions. A basename beginning with `TEMPLATE_` is an include-only template: its declarations affect concrete model descriptions after `Include` expansion, but it does not become an independent baked model or metadata section.

The duration path uses these declarations:

```text
Anim <state> <action> <model-file> <animation-name>
AnimSpeed <state> <action> <positive-playback-factor>
AllowAnimationGeometry <external-animation-file>
StateAnimEqual <input-state> <resolved-state>
ActionAnimEqual <input-action> <resolved-action>
```

`<state>` and `<action>` must resolve to current `CritterStateAnim` and `CritterActionAnim` enum values. Prefer named enum entries in authored files because they expose intent and are checked by the same name resolver as numeric values.

An `Anim` declaration identifies one clip by a `(state, action)` tuple:

```text
Anim 401 509 ModelFile Walk
Anim 401 510 ANIM_Human.fbx Run
```

- `ModelFile` selects the source named by the model description's `Model` declaration.
- Another filename is resolved relative to the `.fo3d` file.
- `Base` selects the first animation clip in that validated source asset.
- A leading `~` is removed before animation-name validation and duration lookup.
- The referenced baked mesh, current source file, and animation clip must exist. Duplicate tuple declarations are not a useful override mechanism; the first tuple is selected for conversion and duration metadata, so keep each canonical tuple unique.

`AnimSpeed` applies to the same tuple and must be positive with a finite reciprocal. The baker records the effective authored cycle, not the raw clip length:

```text
effective_duration_ms = round((clip_duration_seconds / AnimSpeed) * 1000)
```

For example, a 1-second clip with `AnimSpeed ... 2` produces `500 ms`. The unrounded result must be finite, greater than zero, and no larger than the signed 32-bit millisecond maximum. A positive sub-millisecond result that rounds to zero is rejected. Runtime movement-speed scaling is applied separately while the client plays an animation and is not baked into this value.

### Resting pose

The first `Anim` entry with a positive clip duration is the resting pose of the model. Entries of a template count at the place of its `Include`. The critter previews of the Mapper, the Animation Viewer between clips and the figure of the Geometry Viewer show this clip. No numeric pair is recognized as an idle posture. A description without clips shows its bind pose. A critter on a map plays the clips that the project selects, in the Mapper as in the game.

The baker writes the bounds of the resting clip as the view bounds of the model; without clips these are the bounds of the static geometry. View bounds frame the model in the interface and anchor the name over its head.

Declare the resting clip first. When a description declares clips above the `Include` of its template, repeat the resting clip above them: the first of two equal tuples wins.

### Source conversion and geometry exceptions

`ModelInfoBaker` loads selected source assets through one per-bake `ModelSourceAssetCache`, validates source and baked-mesh freshness, analyzes skeleton compatibility, and converts the selected clips into the canonical runtime rig. Animation-only joints may contribute compatible canonical joints without becoming physical mesh bones. Incompatible roots, parents, transforms, names, limits, or clip data fail before output.

An external `Anim` source should contain transform hierarchy and animation only. Drawable geometry is rejected because the client rig does not consume that duplicate mesh. `AllowAnimationGeometry <file>` is an exact, temporary validation exception for repairing existing exports:

- it resolves from the final concrete `.fo3d`, like an external `Anim` path;
- it must name an exact external source selected by the first effective `Anim` tuple;
- duplicate lines, duplicate resolved paths, non-selected files, and exceptions left after geometry removal fail the bake;
- it is not serialized and has no runtime effect.

Preserve helper/bone names, parents, and tracks while removing geometry from an animation export. Remove the exception with the repaired source instead of treating it as a permanent allowlist.

## One-step aliases

`StateAnimEqual A B` means that an input state `A` is replaced with `B` once before tuple lookup. `ActionAnimEqual` does the same for the action. State and action mappings are independent and both are applied before the lookup.

The rules intentionally match `ModelInformation::GetAnimationIndexEx`:

- each map is consulted once; aliases are not followed recursively;
- an alias has priority over an exact tuple whose state or action is the alias source;
- cycles therefore describe one-step swaps, not recursive chains;
- an alias input is emitted into common metadata only when its one-step result reaches a real positive-duration tuple;
- aliases that do not resolve to such a tuple are omitted.

The native regression uses this compact case:

```text
Anim 1 3 ModelFile Base
Anim 0 3 ModelFile Base
Anim 1 5 ModelFile Base
AnimSpeed 1 3 2
AnimSpeed 0 3 4
AnimSpeed 1 5 5
StateAnimEqual 0 1
ActionAnimEqual 3 5
ActionAnimEqual 5 3
ActionAnimEqual 4 6
```

With a 1-second base clip, input `(0, 3)` resolves once to `(1, 5)` and therefore returns `200 ms`. The exact authored `(0, 3)` value of `250 ms` is not reachable because both input components are alias sources. Input action `4` resolves to `6`, for which no tuple exists, so it has no metadata entry.

## Bake output and distribution

`ModelInfoBaker::BakeFiles` produces two related outputs: each concrete `.fo3d` becomes versioned `LFMODINF` with a required `LFOZZRIG` runtime payload, and the selected model set also produces `ModelAnimationInfo.foinfo` for common duration and bounds lookup. The metadata pass:

1. collects every non-template `.fo3d` selected by the baker;
2. expands includes, verifies source/baked-mesh dependency freshness, and reads clip durations from validated source assets;
3. computes positive effective durations;
4. materializes input tuples with the one-step alias rules above;
5. writes model sections in deterministic source-path order.

The generated metadata file uses one section per concrete model path. Parallel `StateAnimations`, `ActionAnimations`, and `DurationsMs` arrays carry the effective durations, and `Events` carries the clip events of each pair with their cycle phases. Bounds schema version 2 also carries aggregate model bounds, the view bounds of the [resting clip](#resting-pose), and parallel per-animation bounds arrays in the order of the `Anim` entries. Both that representation and the model-info/rig byte streams are private baker/runtime contracts. Game scripts must use typed engine methods instead of reading them.

The behavior does not branch on resource `PackName`: any resource pack that selects `ModelInfo` can produce the table. Put the resulting pack on every runtime side that calls the common duration API. A common setup ships model metadata to server and client while keeping client-only mesh, texture, and rendering assets in client packs.

If the selected source set contains no concrete `.fo3d` files, no duration metadata file is written. A concrete model with no positive-duration animation tuples has no duration section, although its model-info output still contains the required validated rig payload for the current schema.

## Runtime and script lookup

`ModelInformation` strictly loads one immutable canonical skeleton, clip set, binding table, remaps, presence/nearest data, and rest-pose contract from the required rig payload. It rejects old unversioned model-info data, missing/partial rigs, identity mismatches, malformed counts, and trailing data; there is no fallback to a legacy pose evaluator. `ModelAnimation` keeps Ozz objects behind the Engine-owned runtime interface, while each `ModelInstance` owns mutable controller timelines, sampled pose buffers, world matrices, linked children, and procedural overrides. Shared `ModelHierarchy` data remains physical mesh topology and never receives mutable pose output.

Controller durations, positions, event times and instance elapsed time use `timespan`. Advance validates all tracks before mutation and keeps end-of-step speed/event ordering. Clip events retain the two endpoint-cycle checks, at most once per update; they do not replay skipped middle cycles. Runtime clip/Ozz sampling DTOs and GPU absolute time use seconds only at their adapters. Instance duration queries preserve nanoseconds; common baked metadata retains whole milliseconds.

At the sampling adapter, track position retains double precision until cycle wrapping. Only the wrapped sample time converts to float precision for Ozz. This keeps a frozen position just before the clip endpoint from rounding up to a full cycle and wrapping to the first pose.

`BaseEngine` registers `ModelAnimationInfo.foinfo` during startup after prototypes and before metadata registration is finalized. Registration validates the versioned duration, event and bounds payload, unique model sections, and unique tuples; an event must belong to a pair with a duration and keep its phase in `[0, 1]` and in order. Each section path is registered in the engine hash storage and becomes the model key used by scripts.

The common API is available on server, client, and mapper runtimes:

```angelscript
timespan cycle = Game.GetModelAnimDuration(
    modelName,
    CritterStateAnim::Unarmed,
    CritterActionAnim::Walk);
```

It returns the baked effective duration for the exact input tuple after aliases were materialized. It returns a zero `timespan` when the metadata file, model, or tuple is absent. A game that uses the value for authoritative timing should define and test its own explicit zero-duration fallback.

`Game.GetModelAnimEventPhases(modelName, state, action, eventName)` returns the cycle phases at which the same
baked pair reaches events of one name, in playback order, so a server can pace its own logic by the authored
moments. It returns an empty list when the metadata, model, pair or event is absent.

On the client, `Game.OnCritterAnimationEvent(cr, eventName, boneName)` runs when a rendered critter model reaches an
authored event; `boneName` is empty for an event without a point. Use `Critter.GetBonePos` with that bone for the
event position, and `Critter.GetBodyAngle` for the drawn body direction, which already includes the turn of a model
walking backwards.

`Game.OnCritterAnimationDrivenBone(cr, boneName, elapsed, bodyTurn, angle&)` asks for the angle of a
[`DrivenBone`](model-format.md#mounted-riders-ik-and-driven-bones). It runs on the client and in the Mapper for the
own model of a critter, once per driven bone in the order of the description, before every pose that advances time.
`angle` is in degrees, starts at zero for a new model and then keeps its last value; the limit from the description
applies only to the pose, and a non-finite value is an error. `bodyTurn` is the turn that the body still has to make
toward its new direction, in degrees, positive to the left. Models in AnimationViewer and other previews, item pictures
and attached child models have no critter to ask for, so their driven bones keep the clip pose. So do the bones of a
critter when no handler sets the angle.

The body makes most of its turn in a fraction of a second. A wheel that copied the remaining turn would only flick, so
let it follow a growing turn quickly and return slowly:

```csharp
[ModuleInit]
internal static void InitVehicleSteering()
{
    Game.OnCritterAnimationDrivenBone.Subscribe(OnCritterAnimationDrivenBone);
}

// The wheel closes the gap to the body turn with a time constant, short for a growing turn and long for the return
[Event]
internal static void OnCritterAnimationDrivenBone([RequiresCover] Critter cr, hstring boneName, timespan elapsed, float bodyTurn, ref float angle)
{
    bool growing = MathF.Abs(bodyTurn) > MathF.Abs(angle) || bodyTurn * angle < 0.0f;
    float responseSeconds = growing ? 0.05f : 0.3f;
    float elapsedSeconds = elapsed.nanoseconds / 1_000_000_000.0f;

    angle += (bodyTurn - angle) * (1.0f - MathF.Exp(-elapsedSeconds / responseSeconds));
}
```

Subscribe in code compiled for the client and the Mapper (`#if CLIENT || MAPPER` in C#). Step by `elapsed`, because the
time between poses varies. Choose the law by `boneName` when the bones of one model move differently, and read
properties of the critter when the angle does not depend on the body turn, as for a turret that follows a target.

The client/mapper-only `Critter.GetModelAnimDuration(state, action)` is a different boundary. It asks the currently loaded 3D model instance, uses the converted runtime clip/controller metadata, and may continue through the client's configured cross-model animation-substitute path. It returns zero for a non-model critter or unresolved animation and throws when 3D support is not built. Use the common `Game` method when server and client need the same baked local-model duration; use the `Critter` method when code specifically needs the rendered instance's client result.

## Timing acceptance matrix

| Layer | What to verify | Required evidence |
|---|---|---|
| Authored tuple | Named state/action, selected source and clip, speed, and intentional aliases | Focused source test plus model bake |
| Baked metadata | Exact effective milliseconds, deterministic aliases, bounds, and pack distribution | Model-baker tests and inspection through the typed common API |
| Client pose | Converted rig, sampled pose, attachments, substitutions, and visual cycle | Visible representative client or viewer scene |
| Gameplay timing | Attack windows, movement cadence, effects, and zero-duration fallback | Project-owned gameplay or integration test on every authoritative side |

A successful bake proves grammar, source compatibility, conversion, and metadata shape. It does not prove that the visible pose is correct or that gameplay timing policy is fair and synchronized. Keep those acceptance claims separate.

## Failure behavior

| Condition | Result |
|---|---|
| Unknown state/action enum value | Model bake fails. |
| `AnimSpeed <= 0` or its reciprocal is not finite | Model bake fails. |
| Effective milliseconds are non-finite, non-positive, above `int32_t` maximum, or round to zero | Model bake fails. |
| Referenced baked mesh, source file, or animation name is absent or stale | Model bake fails. |
| Source skeleton/clip data is malformed or incompatible with the canonical rig | Model bake fails with source/conversion context. |
| Direct attached FBX contains clips | Model bake fails; use a child `.fo3d` with explicit mappings. |
| External animation source contains drawable geometry | Model bake fails unless that exact selected source has a temporary `AllowAnimationGeometry` line. |
| Geometry exception is duplicate, non-selected, duplicate-resolved, or stale | Model bake fails; narrow or remove the exception. |
| Source clip duration is not positive or finite | Source/model validation fails before output. |
| An `AnimationEvents` entry is malformed, lies outside its clip or names a bone absent from its source | Source validation fails before output. |
| Alias expansion would produce a duplicate output tuple | Model bake fails. |
| No concrete model or no positive tuple | File or model section is omitted. |
| `ModelAnimationInfo.foinfo` is absent at startup | Engine logs an informational message; common lookups return zero. |
| Metadata arrays are malformed, non-positive, or duplicated | Runtime startup registration fails. |
| Model-info or rig payload is missing, old, truncated, inconsistent, or has trailing data | Client loading fails; no legacy runtime fallback is attempted. |
| Model or tuple is absent at query time | The typed common lookup returns zero. |

## Authoring practices

1. Keep one canonical `Anim` tuple for each semantic state/action pair and use aliases only for intentional reuse.
2. Prefer named `CritterStateAnim` and `CritterActionAnim` values; do not encode project meaning in unexplained integers.
3. Put repeated families in include-only templates and keep concrete models small enough to review.
4. Treat `AnimSpeed` as authored playback speed. Do not confuse a model `Speed` property or runtime movement scaling with tuple duration.
5. Keep the pack containing `ModelAnimationInfo.foinfo` available to every side that calls `Game.GetModelAnimDuration`.
6. Query the typed API. Never bind game scripts to the private duration or bounds-array layout.
7. Make zero handling a visible project policy. Missing metadata must not silently become an arbitrary timing constant.
8. Validate both the model bake and the gameplay path that consumes the duration, especially for attacks, movement cadence, or effects.
9. Keep external animation sources geometry-free. Use `AllowAnimationGeometry` only as temporary, exact migration debt and remove it with the repaired export.
10. Preserve helper/bone hierarchy and animation tracks when stripping duplicate geometry; animation-only canonical joints are supported, silent branch pruning is not.
11. Force-bake after source-loader, converter, wire, skeleton, or source-animation changes, then run an incremental bake to prove dependency timestamps settle cleanly.

## Project evidence and extraction rules

Last Frontier currently centralizes named animation tuples, all tuple `AnimSpeed` declarations, five state aliases, and exact temporary geometry exceptions in `Resources/CrittersArt/Critters/TEMPLATE_HumanAnimations.fo3d`. Concrete models such as `CR_HumanMaleNormal.fo3d` include that template; vehicles such as `VH_Jagger.fo3d` and `VH_Snowmobile.fo3d` use current `ActionAnimEqual` declarations. The reusable lessons are named enums, reviewable include templates, deliberate one-step aliases, exact speed tuning, and temporary geometry debt. The project-specific clip catalog, values, combat semantics, and asset layout remain outside this contract.

FOnline TLA provides useful compatibility evidence through `_VBMob.fo3d`, `_VBWeapon.fo3d`, `_VBHuman.fo3d`, and concrete includes such as `VbDog.fo3d`. Its named `Anim` tuples and template composition remain useful observations. However, `_VBHuman.fo3d` also contains historical bare `AnimEqual` declarations that the current Engine parser does not accept; current aliases are `StateAnimEqual` and `ActionAnimEqual`. Its model-level `Speed` declarations are not tuple `AnimSpeed`. Do not copy either historical form into new content.

When an embedding project or TLA revision changes, update the evidence snapshot and re-audit the complete affected files. Promote only behavior that current Engine source and tests confirm. Record useful project policy in that project's documentation, and record rejected legacy patterns as migration evidence rather than silently normalizing them into the Engine contract.

## Project boundary

The engine owns token parsing, source/dependency and compatibility validation, canonical rig conversion, Ozz-backed runtime sampling, effective-duration calculation, one-step local aliases, baked metadata, startup registration, and typed lookups.

The embedding project owns concrete model paths and assets, state/action selection, cross-model substitute configuration, resource-pack composition, combat or movement timing policy, fallback behavior, and semantic tests. Project documentation should link here for the reusable mechanism and document only those project decisions beside it.

## Maintenance triggers

Update this guide, its focused test, the documentation manifest, and external evidence in the same change when any of these surfaces change:

- `.fo3d` animation token parsing, enum resolution, duplicate handling, source selection, or `AnimSpeed` validation;
- source loading, skeleton compatibility, Ozz conversion, rig or model-info wire contracts;
- one-step alias lookup, duration materialization, bounds output, pack distribution, or startup registration;
- `Game.GetModelAnimDuration`, `Critter.GetModelAnimDuration`, substitutions, or zero-result behavior;
- the `AnimationEvents` grammar, event storage in the rig or metadata, event emission or `OnCritterAnimationEvent`;
- rotation and driven bones, the set of bones that the movement overlay poses, or `OnCritterAnimationDrivenBone`;
- a pinned Last Frontier or TLA revision that changes the cited evidence files.

Re-run the source-derived checks before editing prose. An incoming project commit may be evidence of a practice or migration need, but it is never sufficient proof of Engine behavior by itself.

## Validation routes

For documentation changes:

```bash
python BuildTools/tests/test_docs_model_animation.py
python BuildTools/docs_external_evidence.py --check --verify-sources --last-frontier-root ../ --tla-root ../Workspace/fonline-tla
python BuildTools/docs_api.py --check
python BuildTools/docs_reference.py --check
python BuildTools/docs_site.py --check
python BuildTools/docs_ai_delivery.py --check
python BuildTools/docs_validate.py
```

A frozen movement-layer clip can coexist with interpolating world facing. Projected
bone coordinates therefore do not isolate animation time during a turn. The
`FrozenTurnCanBeReselected` regression first settles facing with a failing deadline,
then checks the changed normalized pose, its hold and the retained turn context.

For engine behavior, build the embedding project's engine unit-test target. Run the focused model baker, mesh-data, source-loader, animation-data/converter/runtime, procedural-pose, skeleton-compatibility, Ozz, client-engine, and `ModelAnimationInfoLookup` cases, then run the complete unit-test target before integrating an engine revision.

After changing `.fo3d` animation declarations, enum metadata, model sources, mesh/rig wire contracts, source loading/conversion, `ModelInfoBaker`, metadata registration, or either script method, force-rebake an affected embedding project and then rerun its incremental bake. Exercise the project path that consumes the animation or duration; a successful resource bake proves syntax/conversion/assets, while visible gameplay or integration testing proves pose, attachments, timing, and presentation.
