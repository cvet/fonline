---
layout: default
title: Optional Client Multithreading
locale: en
document_id: client-multithreading
permalink: /Docs/en/explanation/runtime/client-multithreading.html
---

# Optional Client Multithreading

## Source paths inspected

- `Source/Client/WorkScheduler.h` and `Source/Client/WorkScheduler.cpp`
- `Source/Client/Client.cpp`, `SpriteManager.cpp`, `ModelSprites.cpp`, and `ModelInstance.cpp`
- `Source/Client/FontManager.h`, `FontManager.cpp`, `FontRasterizer.cpp`, and `Source/Tests/Test_FontLayout.cpp`
- `Source/Client/MapLightCalculation.h`, `MapLightCalculation.cpp`, `MapView.cpp`, `FogOfWar.h`, and `FogOfWar.cpp`
- `Source/Common/Settings.inc`
- `Source/Client/ParticleRuntime.cpp`, `VisualParticles.cpp`, `SparkExtension.cpp`, and `EffekseerExtension.cpp`
- `Source/Tests/Test_WorkScheduler.cpp`, `Test_ModelAnimationPoseProcedural.cpp`, and `Test_ClientEngine.cpp`

## What this is

`Client.Multithreading` selects serial execution or CPU workers at startup in one binary. [Worker selection](#how-many-workers) derives their count; there is no fixed-count setting, `FO_ENABLE_CLIENT_MULTITHREADING` macro or separate artifact. Compare both modes on one machine with identical resources.

What is implemented today:

- [WorkScheduler](../../../../Source/Client/WorkScheduler.h): bounded CPU batches and owning background tasks over each `ClientEngine`'s persistent workers.
- [ResourcePreparation](../../../../Source/Client/ResourcePreparation.h): sprite files opened, unpacked and decoded on workers, with admission, publication and fallback on the owner. Static-map loading and native extensions ask for sprites ahead of their use.
- [SpriteManager](../../../../Source/Client/SpriteManager.cpp): two-phase frame updates with declared CPU-only work, and [map sprite geometry built in runs](#runs-of-map-sprites).
- [FontManager](../../../../Source/Client/FontManager.cpp): pure measurement and draw-layout preparation with owner-only cache publication.
- [MapView](../../../../Source/Client/MapView.cpp) and [FogShape](../../../../Source/Client/FogOfWar.cpp): dirty light-source and fog-sector calculations over passive obstacle snapshots.
- [ModelInstance](../../../../Source/Client/ModelInstance.cpp): prepare / evaluate / finalize poses; evaluation is one worker stage.
- SPARK independent-system CPU batches and Effekseer per-generation instance chunks, through the same client scheduler.

The option does not provide a render thread, GPU recording off the application thread, concurrent scripts or threaded Web. Their prerequisites and proposed order follow below.

Expect a few percent of a frame, not a multiple: scripts and GPU recording stay on the application thread and take most of it. One embedding project (`Release`, Windows, Direct3D, a 14-core desktop) alternated a serial and a parallel mode inside one client. Mean difference of the whole frame with its 95 % interval:

| Scene | Frame time | Serial frame |
|---|---|---|
| Crowd | -5.1 % ± 1.5 | 4.4 ms |
| Combat | -2.8 % ± 2.0 | 3.8 ms |
| Full-screen interface | -2.5 % ± 2.7 | 4.6 ms |
| Few moving characters | +1.0 % ± 1.7 | 2.8 ms |

Two identical modes compared the same way differed by up to 2 %, so only the crowd is clearly outside the error of the method. Two workers already give most of the gain, twelve are not better than eight, and a client pinned to two or four cores was not slower in parallel mode.

The larger effect is on stalls. Scrolling an unloaded world map made the longest frame 92 ms on average in serial mode and 31 ms in parallel mode, and the parallel client was better in all six pairs. These numbers qualify that project, revision and machine only; tests establish pose and geometry equality and the serial bypass. See [Measuring it](#measuring-it).

## The execution contract

The application thread is the sole owner of client entities, scripts, input, the renderer, the sprite/atlas
managers, and resource publication. A worker only ever runs a **kernel**: a pure CPU computation over state the
batch item exclusively owns, plus immutable data whose lifetime the owner has pinned for the batch.

```text
flowchart LR
    A[Owner: network, input, scripts, map update] --> B[Eligible stage]
    B -->|no workers| S[Direct: the owner calls the kernel itself]
    B -->|workers started| P[Owner prepares a bounded batch]
    P --> W[Workers + owner run the kernels]
    W --> J[Batch drains, first failure is kept]
    S --> C[Owner: apply results, effects, callbacks]
    J --> C
    C --> R[Owner: GPU submission, present]
```

Batch rules:

- **A worker never holds a borrow it did not get through its own item index.** Capturing a client, an entity, a
  manager or the renderer and calling methods through it is out, whatever `const` says about the signature.
- **The owner never publishes anything while a batch is running.** `RunBatch` is synchronous: it returns only
  after every item has completed, so there is no window in which a worker and the owner both touch the frame.

A foreground batch cannot outlive its stage. Owning background resource tasks can remain outstanding outside `RunBatch`; they use the same workers but separate pending/failure accounting. Foreground batches take priority at worker acquisition, and the owner can finish their chunks while workers are busy decoding. `FinishBackground` makes one task terminal: the owner runs a queued one itself and waits for a running one. With a deadline it stops waiting there and returns false while a worker still runs the task. Cancel removes queued captures outside the scheduler lock, active work retains ownership until exit, and drain establishes quiescence. Only the constructing owner manages groups and consumption; workers cannot submit or drain nested work. No additional pool or dispatcher is created.

## The scheduler

`ClientEngine::WorkSched` is handed to `SpriteManager` at construction. Embedded clients in one process have separate workers, cancellation and failure state.

```cpp
if (scheduler->ShouldRunParallel(item_count, min_items)) {
    scheduler->RunBatch("StageName", item_count, 1, [&](size_t index) { RunKernel(items[index]); });
}
else {
    for (auto& item : items) {
        RunKernel(item);
    }
}
```

Each eligible stage decides here. `ShouldRunParallel` is false for serial mode, fewer than the caller's threshold or one item. Its ordinary loop creates no job, future, completion counter or scratch buffer.

- **Chunks are coarse.** At most one per participating thread, never smaller than the caller's
  `min_items_per_chunk`. Scheduling cost scales with threads, not with items.
- **Only the needed workers wake.** A batch of one chunk is an ordinary loop on the owner and is not counted in
  `Diagnostics`. A larger batch wakes one worker per chunk beyond the owner's, and only the last participant signals the owner.
- **A batch ends quickly.** A worker that wakes after the last chunk was taken does not join, so the owner never waits
  for a thread that has nothing to run. The owner then spins for at most 30 us before it parks: the last chunks usually
  end within that time, and parking adds a wake-up on top of them. On a 14-core desktop with `Release` flags the two
  rules take a batch of six 30 us chunks from 93 to 77 us, and one of nine 60 us chunks from 148 to 123 us.
- **The owner participates.** With busy or slow-to-wake workers it can run the whole batch itself, so a chunk is
  never left unclaimed and a saturated machine degrades to serial rather than stalling.
- **A batch is closed before the next opens.** Workers copy the batch descriptor under the mutex and are counted
  while they hold it; `RunBatch` waits for that count to reach zero. Without it, a worker that woke after its
  batch finished would claim a chunk index against the *next* batch and run the previous batch's kernel.
- **Failure is reported once, on the owner.** The first `std::exception` an item throws is captured, the
  remaining chunks stop early, and the exception is rethrown from `RunBatch` at the owner's own consumption
  point. A failed item is never silently rerun on the main thread. `catch (...)` in a worker is a defect handler:
  it raises `FO_UNKNOWN_EXCEPTION()` and the process exits, per [ExceptionSafety.md](../../contributing/coding-contracts/exception-safety.md) §2.1.
- **Nesting is refused.** With workers, a batch submitted from inside a batch throws instead of deadlocking against
  a pool it is itself occupying. The size of either batch does not matter: one chunk refuses in the same way.

## Text-layout batches

`FontManager::PrepareTextLayouts` prepares measurement and final draw formats in two synchronous phases. Each worker owns one `FontFormatInfo` and reads the selected font's immutable metrics; it never receives a client, entity, cache or renderer. Glyphs rasterize on first use, so the application thread rasterizes the missing letters of every pending text before a phase starts, and the workers only read the font. Kerning still reaches FreeType from the workers; each face serializes its glyph, metric, kerning and render queries with its own mutex (`FontFace::Impl::FaceLocker` in `FontRasterizer.cpp`). The application thread coalesces duplicate keys, updates cache recency, applies brightness and publishes completed formats after each barrier. Draw formats use the measured extent and actual color, preserving the separate measurement/draw cache keys.

Warm caches submit no jobs. The preliminary minimum is 32 distinct misses with at least 16 items per chunk. `Game.CanPrepareTextLayoutsInParallel()` reports worker availability, while `Game.PrepareTextLayouts` also supports explicit serial callers. Consumer scripts retain their existing direct route with no batch lists when workers are unavailable. Font replacement clears the cache; no prepared result exposes a native cache borrow. See [batch preparation](../../how-to/content/font-format.md#batch-preparation).

## Light and fog batches

`MapView::ProcessLighting` coalesces the global reapply request, intensity changes and source dirty flags into one ordered source list. At least eight dirty sources and available workers select `MapLightCalculation`; chunks contain at least two sources. The owner snapshots only a clipped rectangle around each source, including `LightBlocked`, `HasWall`, `HasTransparentWall` and `Corner`. The conservative rectangle includes the square perimeter and adjacent-wall marks. Inputs contain scalar source/daylight values, never `MapView`, `Field`, entities or callbacks. One worker result holds ordered mark events and fan tuples. Only after the complete batch joins does the owner clean and replace each source in the collected order, update visibility/global counters and rebuild render primitives. Removal and intensity interpolation remain on the owner. `UpdateHexLightSources` also batches the sources already marking an obstacle cell when eligible; its False/zero/small branch retains the original copied-map/direct loop. Individual source creation, movement and parameter updates remain immediate owner calculations. Existing obstacle invalidation coverage is unchanged: removing a cell no longer marked by a blocked source does not itself discover that source.

`CalculateMapLight` and the owner-only `CalculateMapLightDirect` use one private calculation with separate obstacle readers and mark sinks. The direct sink publishes marks as before: False, zero workers and small dirty lists build neither obstacle snapshots nor temporary mark-event queues. The fan result is still a temporary vector moved into the source, so direct-path allocation cost requires measurement. The original float stepping, wall orientation, half-intensity neighbors, integer clamps/divisions and fan order are preserved. A repeated mark from one source replaces its whole color when any channel is stronger; the combined cell light takes a per-channel maximum across sources. These are different operations.

`FogShape` separates its passive `CalculationInput` from the owner `Input` containing the direct trace callback. A dirty shape of radius at least 32 uses six hex or four square sectors through `FogGeometry`. Traced sectors receive a bounded immutable shoot-block mask; untraced shapes and overlays ignoring shoot blocks need no mask. `LineTracer` returns the blocked cell itself, including map-edge termination, matching `TraceBullet`'s block result rather than its previous-cell result. Sector results contain positions, colors and offset kinds. The owner concatenates sectors in perimeter order, preserving the center after every two edges, then binds stable draw/base offset borrows and runs transitions. Clean, disabled, small and zero-worker shapes create no snapshot or jobs.

The light thresholds rest on a measurement with `Release` flags: calculated directly, one source takes 46 us at distance 5, 162 us at distance 10 and 522 us at distance 20, and its obstacle snapshot 3, 9 and 33 us. Two sources therefore outweigh waking a worker, which costs 15-20 us. The fog threshold is still provisional. Both stages share `ClientEngine::WorkSched`'s existing worker budget; neither stage adds a pool or a public setting. Failed worker batches join before rethrowing and publish no pending results. Source dirty flags and fog rebuild requests remain set for a later retry; already published geometry stays valid. A direct light failure retains its recorded marks as a cleanable applied source. Native tests use frozen legacy hex mask/color/fan fixtures, hand-derived center and blocked-cell colors, actual dirty consumers, direct/zero/small paths and failure/recovery checks. These do not establish GPU equivalence, square-build qualification, platform qualification or frame-time speedup.

Native consumers must rebuild: `FogShape::Input` now derives from `CalculationInput`, and `Prepare` accepts the optional scheduler and owner obstacle reader. Script declarations, serialized resources, saves, networking and Managed ABI 9 are unchanged by these internal interfaces.

## How many workers

`Client.Multithreading` is a switch, and the worker count behind it is chosen once, at client construction, by
`WorkScheduler::ChooseWorkerCount`. It reads three facts through `ReadWorkerCountInputs` — the logical core count,
whether the build can start threads at all, and whether the CPU is a phone's — and applies these rules in order,
with the three thresholds taken from settings (defaults in brackets):

| Rule | Why |
|---|---|
| No thread support (Web) → no workers | Without `-pthread`, an enabled shared config falls back to serial. |
| Unknown core count → no workers | Serial avoids oversubscription when the machine reports no count. |
| Keep one core for the application thread | The owner also executes chunks; counting it as a worker would double-book a core. |
| Keep another from `Client.MultithreadingHeadroomMinCores` (4) | Headroom serves graphics-driver, audio and managed-runtime threads; smaller machines give that core to the batch. |
| Phone cap: `Client.MultithreadingMaxMobileWorkers` (2) | Mixed cores and thermal limits make the reliable fast cluster small. Dynamically claimed, equal chunks on a slow core delay the batch. This cap never raises the general cap. |
| General cap: `Client.MultithreadingMaxWorkers` (8) | Further splitting small batches adds worker wake/join overhead. Each stage also sets its own minimum chunk size. |

Defaults give 0 workers on 1 core, 1 on 2, 2 on 3 and 4, 4 on 6, 6 on 8, and 8 from 10 cores up; a phone gets at most 2. Zero remains valid with the switch on. The startup log reports the actual count and limiting reason, including serial fallback.

These unmeasured thresholds tune the rule through profiling without rebuilding. Caps accept `0..MAX_WORKER_THREADS` (64); a zero mobile cap keeps phones serial. Headroom cannot be negative. `ChooseWorkerCount` validates them on every platform. Each stage chooses its chunk minimum; `ShouldRunParallel` keeps small batches on the owner.

## The first stage: sprite CPU updates

`SpriteManager::BeginScene` used to walk `_updateSprites` and call `Update()` on each sprite. It now materializes
the live set into a vector first — which also removes a latent hazard, since an `Update()` that starts updating
another sprite used to insert into the map being iterated — and then, **only when the client is parallel**, runs
a preparation pass over it:

1. `Sprite::PrepareUpdate()` on the owner. It decides what this sprite will do this frame and settles everything
   a worker must not touch. Returning `true` means `RunPreparedUpdate()` now holds CPU-only work.
2. `Sprite::RunPreparedUpdate()` — the batch item. It may touch nothing but that sprite's own state.
3. `Sprite::Update()` on the owner, where the GPU and the shared managers exist again.

A serial client keeps the original single-pass `Update()` and its predicate. Preparing all models first changes callback order: advancing a timeline can re-resolve movement and fire animation-init scripts that modify another critter. An already prepared model then sees that modification one frame later. Joint masks are sized at construction and the live set holds every sprite by `shared_ptr` until completion, so nothing dangles. The prior unordered-map walk was not deterministic, but this mode-specific ordering difference still requires visual comparison.

### Model animation poses

`ModelSprite` is the only sprite kind that implements the two phases so far. A model frame pose is now three
phases, and `PoseSpriteFrame` is the three called in a row:

| Phase | Thread | What it does |
|---|---|---|
| `PrepareSpriteFramePose` | owner | Root transformation, body rotation, timeline advance (which can re-resolve a movement animation and reach the client's animation-init callback), track inputs and joint masks read out of the controllers, procedural rotations, ground position pushed down the hierarchy. Recursive. |
| `EvaluateFramePose` | worker | `ModelAnimationRuntimePose::Evaluate` per node, the world-matrix snapshot, the linked-joint overrides, and each child's parent matrix, recursively; then the configuration layout refresh of the root. Reads only this hierarchy's own buffers and settled tracks plus the immutable rig and baked bounds. |
| `FinalizeFramePose` | owner | Children first, then attached particle setup and update, and the animation callbacks. Recursive. |

A whole hierarchy is one item: each child reads its parent's newly posed joint. Per-node jobs would require per-depth barriers with little gain in shallow hierarchies.

Ozz sampling is safe here because every buffer it writes belongs to the pose object — the sampling contexts, the
per-track locals, the joint weights and the model matrices are all per-instance — while the skeleton and the
clips are shared and immutable. The ozz allocator is installed before any pose is constructed and forwards to
`safe_alloc`, which is thread-safe.

The frame-sizing loop in `ModelSpriteFactory::DrawModelToAtlas` consumes the prepared pose as its first pass and
finishes it there; the re-poses that converge the frame size stay serial and run inside the GPU-owning stage. A
sprite carrying a prepared pose keeps the frame that pose was built against — settling the frame again would move
the root under an already evaluated skeleton.

A re-pose costs the whole hierarchy a second time on the application thread, so `SettleModelFrame` avoids the
common one. Every layout refresh — a new animation, a movement change, a rotation — drops the frame back to its
tight box, which the facing sweep and the shadow always outgrow. Settling therefore grows a freshly reset frame
from `ModelInstance::PredictSpriteBounds` before anything is posed. The prediction covers the meshes; live
particles still sit where the previous pose left them, so an effect that outgrows the frame converges through the
loop as before.

GUI previews and `Prewarm` keep the single-pass path: their poses happen on demand, inside drawing, where no
batch boundary exists.

## Particle CPU Updates

Particle creation, cloning, respawn, resource access, transforms, prewarm, drawing
and lifecycle publication remain on the owner. Workers execute only the audited
simulation kernels. `ClientEngine::WorkSched` outlives its sprite/model factories
and particle managers; their scheduler references are borrowed, and each update
joins before returning. There is no second particle pool.

| Backend | Parallel unit | Owner boundary |
|---|---|---|
| SPARK | Independent runtime systems, each with a private `SPKContext` | Owner setup, joined CPU updates, owner timing/diagnostic publication. Sprite batches contain only contiguous draw-in-scene systems without pending prewarm. Atlas sprites and unsupported systems interrupt a span. |
| Effekseer | Useful active instance chunks within one generation of one handle | The existing manager retains its 16384-instance budget. Handles update sequentially; generation children, shared pools, global state, sounds, Begin/End/Flip and rendering remain owner operations. |

Model particles finalize after the hierarchy's pose evaluation joins. Children
still finalize first. Contiguous eligible SPARK attachments share one CPU batch;
Effekseer attachments use their inner chunk executor during the ordinary owner
update. The pose's delta is used once, while zero-delta frame-layout re-poses
retain the original update meaning. Layout refresh and animation callbacks run
after particle completion. Model atlas drawing does not occur inside this
attachment update span; standalone SPARK atlas updates retain their original
immediate owner draw ordering.

SPARK admission walks the actual graph, checks its context bindings, rejects
cycles, and accepts exact audited built-in types rather than subclasses. The
initial family includes System/Group; float and color DefaultInitializer,
RandomInitializer, SimpleInterpolator, RandomInterpolator and GraphInterpolator;
Point/Sphere/Plane/Ring/Box; Static/Random/Straight/Spheric/NormalEmitter;
Gravity/Friction/Obstacle/LinearForce/Vortex/Rotator; and the exact engine quad
renderer. Rotator requires both ANGLE and ROTATION_SPEED interpolators before
initialization and both enabled runtime parameters afterwards. Cylinder,
actions, unknown callbacks/types and custom renderers retain direct execution.
`SPK_DEBUG` also forces direct execution because its logging has shared state;
an ordinary Debug configuration does not by itself define that macro.

Private-context copying preserves the existing derived constructor calls and
source-context random draws, including consumed draws on unwinding. It preserves
DAG aliases without adding cycle support. The requested system seed is applied
at the original later boundary. Context creation and cloning remain owner-only
between joins. See the [vendored maintenance contract](../../contributing/third-party/index.md#particle-cpu-extensions).

Effekseer admission requires the exact supported effect/node/model families,
immutable loaded resources, no local dynamic-equation VM, sound or GPU particle
work, no external collision requirement and no non-file model spawning. Each
generation additionally checks parent transform readiness without warming or
changing it. A newly installed manager collision callback vetoes execution
even after effect admission. Unknown graphs and unready generations keep their
original owner path. A resource replacement creates a new runtime and admission
decision; respawn reuses its immutable effect. The existing nonzero look-angle
restriction still applies to [model attachments](../../how-to/content/particle-format.md#runtime-contract).

Both stages require at least two useful items before creating descriptors. A
chunk then has to be worth waking a worker: `ChooseParticleChunkSize` gives it
SPARK systems with about 1000 live particles in total, and Effekseer gives it at
least eight vendor chunks of up to 16 instances. A batch that fits one chunk runs
on the owner. The numbers come from a loaded 14-core Windows machine with
`Release` flags: a simple SPARK system takes 2.5 us with 100 particles and 11 us
with 500, while a batch of two nearly empty chunks costs the owner about 16 us.
False and zero-worker modes
call the existing kernels without a new per-frame queue or snapshot. Persistent
costs still exist: an admitted SPARK runtime retains a private context even in
serial mode, and runtimes retain passive diagnostics and eligibility state.
Scheduler borrows and padding also contribute to object size. These are storage
costs, not an RSS or peak-memory measurement.

On the verified Windows x64 MSVC build, `sizeof(CpuUpdateDiagnostics)` is 24 bytes,
a scheduler borrow is 8 bytes and an eligibility flag is 1 byte. SPARK adds one
8-byte context owner per runtime and allocates a 24-byte `SPKContext` for an
admitted system. The context also owns a separately allocated IO manager with
registered converter/object maps; a lazy default zone and allocator/container
storage are additional costs. The 24-byte context size is therefore not its total
heap cost. Existing graph copies and particle buffers are separate. Effekseer
retains diagnostics/eligibility per runtime and one scheduler borrow in shared
runtime state. `ModelManager` adds one scheduler borrow; the aggregation getter
adds no field to `ModelInstance`. Full measured object sizes are 232 bytes for
`ParticleRuntimeServices`, 456 for `ModelManager` and 1952 for `ModelInstance` in
that build. These ABI-specific sizes include existing members and padding and
must not be summed as a per-particle memory estimate. The hidden
`[.particle-cpu-storage]` test records sizes without a memory campaign.

`CpuUpdateDiagnostics` counts actual successful owner/worker kernel calls;
Effekseer also counts actual active `Instance::Update` invocations. Filtered and
inactive entries do not inflate that count. Results accumulate per job and are
reduced by the owner after joining. A faulted update does not publish its partial
results as success. Native observation accessors have no script API and do not
enable unknown callbacks or alter random state.

On an Effekseer update failure, the synchronous executor drains first, the owner
ends an update that successfully began, invalidates the affected handle, and
attempts its existing retirement sequence of three lifecycle flips before the
original exception propagates. Cleanup uses `safe_call`: a persistent removal
callback failure is reported and may prevent full instance-budget reclamation.
The self-clearing callback fixture verifies successful reclamation after its
one-shot failure; it does not prove recovery from a callback that keeps throwing.
`BeginUpdate` itself releases its lock/reset flag when automatic `Flip` throws.
Invalid deltas are rejected before mutation and do not retire a handle. The
functional tests exercise real partial instance state and unrelated handle
survival. For admitted SPARK graphs, no natural recoverable worker exception has
been identified; allocation failure terminates. Its drain/retire boundary has
source and scheduler coverage, but an actual SPARK worker fault through the
consumer remains unverified. This qualification must not be replaced by a
synthetic GPU callback or a broader eligibility exception.

`Test_ParticleCpuUpdates.cpp`, `Test_ParticleBaker.cpp` and
`Test_EffekseerParticleRuntime.cpp` own the direct-state, constructor-stream,
runtime-consumer and lifecycle fixtures. Passing them establishes functional
boundaries; it does not establish corpus-wide eligibility, frame-time gains or
visual acceptance of an embedding project's current assets.

## Sprite and glyph geometry

Sprites, sprite regions, meshes and glyphs write their vertices straight into a draw buffer. `AtlasSprite::FillData`, `AtlasSprite::FillRegionData` and `FontManager::DrawText` own that path, and `SpriteManager::AppendMapSprite` applies depth, rotation, flattening and egg flags to the vertices it just received. Interface sprites and text always do this on the application thread.

### Runs of map sprites

`SpriteManager::DrawSprites` splits the sorted range of a map list into runs of 128 sprites. From three runs on a parallel client gives each run to a batch item, `MapSpriteGeometry`: the worker walks its own part of the list and writes vertices, draw calls and deferred direct draws into the buffers of that run. The owner then appends the runs in list order, so the draw buffer receives the same vertices in the same order as in the single pass. The lists do not change while the batch runs, because the owner waits inside `DrawSprites`.

- `Sprite::FillData`, `GetBatchTexture`, `GetSize`, `GetOffset`, `IsDirectDraw` and `GetDrawEffectOr` may therefore be called from a worker, and from two workers at once when a list holds the same sprite twice. They must write only into the buffer they receive; a sprite kind that poses itself while drawing guards that state with its own lock.
- A run stops at the flush limit of the draw buffer, so a run of large meshes stays addressable by the index type. The owner draws the rest of that run itself.
- The wireframe overlay reads the shared buffer back after every sprite and keeps the single pass.

Walking the list and reading the sprites is most of the cost, and it needs no description of each sprite on the owner. That is the difference from the stage below, which must not come back.

### Why sprites are not captured one by one

A worker stage that received sprites, regions and glyphs one by one was built, measured and removed. Such a stage has to describe each item before a worker can take it, and here the description costs as much as the work. Per element in a `Release` build, on the application thread:

| Element | Direct write | Capture for a worker |
|---|---|---|
| Quad | 46-47 ns | 62-66 ns |
| Glyph | 26-27 ns | 44-45 ns |
| Mesh of up to 8 triangles | 119-124 ns | 66-73 ns, and the workers then spend 132-137 ns |

Only meshes left the owner any time to gain, and they are a minority of the sprites on a map. Do not reintroduce a queue for per-vertex work without a measurement of the capture alone. `Test_SpriteDrawing.cpp` pins the written positions, texture coordinates, colors, depth and egg flags, and compares the runs with the single pass byte for byte.

## What stays on the owner, and why

| Area | Why it is not a batch item |
|---|---|
| `MapView::Process`, `CritterHexView::Process` | Iteration mutates entities, map fields and deletion lists. |
| `MapView::DrawMap` | Rebuilds map data, fires script events between render stages, and records GPU work. |
| Light/fog publication | Map fields, source ownership, visibility/global counters, offset borrows and fog transitions remain owner-only; workers calculate passive marks and geometry. |
| Particle ownership | Loading, transforms, prewarm, unsupported simulation, shared-manager lifecycle, child generation and drawing stay on the owner; only the audited kernels above use workers. |
| Network | Stream decompression is stateful and ordered, and packet handlers mutate client entities. A transport offload needs an ordered byte handoff, not a parallel loop. |
| Resource admission/publication | The owner finds the file, admits the request and publishes factories, caches, atlas and GPU state. A `ResourcePreparation` worker opens, unpacks and decodes the admitted file and builds its hit masks. `ResourceManager::PrepareSprite` declines a sprite whose metadata declares sprite geometry, because that sprite decodes only its requested direction on the owner; see [limits and lifetime](../../how-to/content/image-format.md#bounded-cpu-resource-preparation). |
| Scripts, renderer, GPU objects | Single-owner by design. Concurrent C# callbacks and a render thread are outside this feature. The frame path no longer reads the GPU back synchronously — a model's hit mask arrives through a non-blocking readback ([FrontendAndRendering.md](../rendering/index.md#reading-a-texture-back)) — so a future render thread would not be stalled by picking. |

SDL documents event polling and GL context selection as main-thread operations, so the portable renderer stays
there regardless of what the CPU workers do.
([SDL_PollEvent](https://wiki.libsdl.org/SDL3/SDL_PollEvent),
[SDL_GL_MakeCurrent](https://wiki.libsdl.org/SDL3/SDL_GL_MakeCurrent).)

## Platforms

| Target | State |
|---|---|
| Windows, Linux | Both modes available. Validate here first. |
| macOS, Android, iOS | Both modes compile and the scheduler is generic, but neither has been validated; do not advertise parallel mode there until it has. Android and iOS get the mobile cap. |
| Web | Serial only. The worker-count rule answers zero there, so `Client.Multithreading` may be on in a shared config and the client still starts serial, saying so in its log. The Emscripten configuration does not enable `-pthread`, and the browser Mono runtime has its own initialization and main-thread attachment rules ([WebDebugging.md](../../how-to/platforms/web-debugging.md), [Emscripten pthreads](https://emscripten.org/docs/porting/pthreads.html)). A threaded Web build is a separate artifact with COOP/COEP isolation and loader selection, and blocking the browser main thread on a worker would stall it — that lane needs non-blocking orchestration of its own. |
| Mapper | Serial always, whatever the setting says. It edits content on one thread and gains nothing. |

## Measuring it

Four lanes, identical resources, settings, renderer, optimization and workload:

| Lane | Purpose |
|---|---|
| A: the revision before this feature | Detect cost introduced by splitting the shared kernels. |
| B: this revision, `Multithreading = False` | The serial path, against A. |
| C: this revision, `Multithreading = True` on a small scene | Scheduler overhead where there is nothing to spread. |
| D: this revision, `Multithreading = True` on a crowded scene | Useful scaling, and whether the chosen count is the one that pays — lane D rerun with `Client.MultithreadingMaxWorkers` lowered shows where more workers stop paying, and that answer revises the defaults. |

Measure median/p95/p99 frame time, CPU critical-path time, GPU time, batch preparation and join wait, allocations
after warmup, RSS, and input-to-present latency. Run both uncapped and frame-capped sessions, and include a
low-core machine so scheduler overhead cannot hide inside a crowd scene. Average FPS proves nothing.

`SpriteManager::UpdateSprites` and `PrepareSpriteCpuUpdates` (`Render`) frame the stage on the application
thread. `SpriteCpuUpdatePrepare` isolates preparation of the eligible sprite set. `WorkScheduler::RunBatch`
(`Threading`) spans submission, the owner's work and participant drain; each participant has a
`WorkScheduler::RunClaimedChunks` zone containing its kernel work. Time outside the owner's `RunClaimedChunks`
also includes submission and closing overhead, so that residual is not a measurement of join wait.

`ClientWorkBatchJoin` spans batch-mutex acquisition, drain and closing. Nested `ClientWorkBatchWait` starts
after acquisition: predicate loop, condition-variable waits and mutex reacquisition, even if already drained.
Elapsed zone time proves neither sleep time nor contention.
RunBatch text `items=N;chunks=N;workers=N;minItemsPerChunk=N` describes planned work. Participant text
`batch=<name>;completedItems=N` counts successful callback returns, including partial chunks before an exception;
late participants may report zero. Complete batches require containment, matching names and completed totals
equal to planned items. Positive completedItems on a worker proves execution; zone entry does not.
Name snapshots live through join. Only `Threading` builds create metadata. With zero workers and for a batch of one
chunk the owner runs the items directly, and such a call has no `RunBatch` zone at all.
Participant durations overlap; their sum is not the owner's critical path.

The `Engine` category also provides `ClientFrameCallbacks` (scheduled callbacks and time events),
`ClientFrameOnLoop` and `ClientFrameOnRenderIface`. These boundaries remain available with `-Script`, without
installing Mono per-method hooks. They include native calls made by their handlers and do not isolate managed
CPU time. Correlate complete batch zones with intervals between `Application::EndFrame` completions, preserving
capture identity, source paths, owner thread and incomplete-boundary exclusions.

Proposed gates, to pin before promoting the mode: A→B no worse than 1% on median CPU frame time and 2% on
p95/p99, with enough repeated runs to resolve that; for D, a repeatable end-to-end gain on a declared target
workload with no extra buffered frame and no material regression on small scenes. The benefit is bounded by the
serial remainder — `T ≈ T_serial + T_parallel / P + T_prepare + T_join` — so a large speedup of one kernel does
not imply a comparable frame-time gain, especially when the GPU or the scripts dominate.

Structural gates are stricter than the timing ones, and they hold today: no queue or scratch storage on the direct path, no
worker access to owner-only state, bounded pending work, and no task left at teardown.

## Tests

The hidden `ClientPoseBatchCost` experiment compares identical baked animation inputs with alternating direct/batch order and exact matrix checks. Its [native input contract](../../../../Source/Tests/README.md#opt-in-pose-batch-cost) separates kernel cost from scene variability; frame and visual validation remain necessary.

- [Test_WorkScheduler.cpp](../../../../Source/Tests/Test_WorkScheduler.cpp) covers the rules above with own limits:
  zero/mobile caps (mobile never raises the general cap), invalid limits, platform inputs and a 0..256
  monotonicity/headroom sweep. Also covered: serial/exact-once work, repeated/empty/single batches, chunk
  minimum/threshold, exception forwarding/reuse, nesting refusal, shutdown, two schedulers and serial/parallel equality.
  `ClientMultithreadingFollowsTheSetting` checks client frames: off starts none; on uses the host choice and a
  lowered `Client.MultithreadingMaxWorkers`.
  `ClientSpriteUpdatePhasesFollowTheClientMode` checks serial `Update()` only, all preparation before evaluation
  and finish after drain; deleting the serial guard fails it. Hidden `[scheduler-trace]` counters use the native
  test README protocol.
- [Test_ModelAnimationPoseProcedural.cpp](../../../../Source/Tests/Test_ModelAnimationPoseProcedural.cpp) —
  `ModelAnimationRuntimePosesEvaluateIdenticallyOnClientWorkers`: separate poses over one shared rig, evaluated
  across real worker threads and repeated, give world matrices bit-identical to the serial evaluation. This is the
  claim the whole feature rests on, so it is covered where it can run in every configuration.
- [Test_ClientEngine.cpp](../../../../Source/Tests/Test_ClientEngine.cpp) — `ModelPosePhasesMatchTheSinglePassPose`: the
  split `ModelInstance` phases, interleaved as a batch interleaves them and then run through a real scheduler,
  land on the same pose as the single-pass one. The model fixtures and this native test run with either scripting backend;
  the kernel-level cover above also remains backend-neutral.

Run the native tests under ThreadSanitizer where it is available, and apply
[ThreadSafetyAnalysis.md](../../contributing/coding-contracts/thread-safety-analysis.md) to the scheduler's shared state. Neither proves task lifetime,
exclusive ownership or callback order on its own. Headless tests cannot establish visual parity: a real renderer
still has to be inspected for animation, attachments, shadows, particle timing, bounds and hit testing, map
transitions and GUI previews. An embedding project with a live client harness should also walk one
player-visible surface twice, once per mode, and compare the two verdicts.

## Where this goes next

1. **Profile.** The frame-time lanes above, on the two validated platforms. Everything below is worth doing only
   in the order the profile puts them.
2. **A further stage, chosen by that profile.** Light and fog now have passive calculation boundaries; qualify
   their existing stages before adding more work to the scheduler.
3. **Resource-lane qualification.** Measure loading latency, stalls and memory for the existing bounded prepare/publish lane; qualify other STL implementations before shipping them. The pinned MSVC reservation excludes retained diagnostic exception payloads and is not a physical peak bound.
4. **Platform validation** for macOS and Android, and a decision on whether a threaded Web artifact is worth its
   separate loader and isolation requirements.
