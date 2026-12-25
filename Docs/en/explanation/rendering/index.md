---
layout: default
title: Frontend and Rendering
locale: en
document_id: frontend-rendering
permalink: /Docs/en/explanation/rendering/
---

# Frontend and Rendering

## Bounded map view presentation

The `ViewMap` packet carries a focal hex and signed 32-bit radius. Zero shows the full map; a positive radius initially centers the camera there and anchors visibility to that hex. Manual and automatic scrolling remain available within authored bounds after zoom or screen-size changes. Resizing clamps the camera instead of returning it to the focal hex. Camera movement never moves or enlarges visibility.

After map sprites and fog, before the final map flush, `MapView` draws the bounded-view fog with `Effects/Primitive_ViewAreaFog.fofx`. The core effect smoothly fades inward from the inclusive hex boundary and stays opaque outside, independently of regular fog settings, under both direct and offscreen map drawing. An embedding project may override the same effect path. Vertex color red encodes the hex radius fraction (zero at the center, one at the boundary and outside); texture coordinates encode the normalized ellipse position; egg coordinates encode absolute world pixels for camera-independent edge noise. Any override must preserve full opacity outside the hex boundary. Dynamic subject visibility is enforced separately by the server; static baked resources remain in the client package. Hex and item screen queries exclude cells outside the radius. Ordinary map item lookup APIs filter by the item's origin; `GetVisibleItemOnHex` instead checks the requested occupied cell and its actual visible sprite copy. These restrictions also apply to statically baked items.

For an independent holder on an item's visible bitmap copy, use
`Item.GetSpriteMapAnchor` with its contact hex. SpriteManager shares the actual
rotation/projected transform with the query; the returned integer offset and
depth correction belong to that submitted plane. Direct scene sprites have no
bitmap plane for this query. See [particle anchors](../../how-to/content/particle-format.md#integration).

See [Video](../../how-to/content/video.md) for the experimental Ogg/Theora decoder, fullscreen draw order, embedded `RenderIface` presentation, texture upload, aspect behavior and visible acceptance boundary. This page owns generic frontend/rendering infrastructure; projects own cinematic policy.

> Engine-owned documentation of reusable application, input, audio, window and rendering abstractions in `Source/Frontend/`, plus the client render-target bridge in `Source/Client/`.

## Contract status

This source-backed guide explains current reusable frontend/rendering architecture. Project settings, generated script APIs, resource formats and serialized effect metadata retain their owning references' stability status. Native classes such as `Application`, `Renderer`, backend contexts, atlas allocators and client draw managers remain implementation surfaces unless the [Public Contract Index](../../reference/public-contract/index.md) states otherwise.

Projects own backend selection, authored effects, visual quality, target resolutions, performance budgets and platform acceptance. Engine owns backend-selection semantics, render-resource contracts, matrix/depth conventions and the validation routes here.

## Purpose

The frontend connects platform and engine runtime: windows, frame boundaries, input queues, touch/gamepad translation, audio devices, renderer selection and low-level backend objects. Clients use its stable interfaces rather than SDL, OpenGL, Direct3D or Web APIs directly.

Read this page together with:

- [Client Runtime](../runtime/client.md) for how `ClientEngine`, `SpriteManager`, `MapView`, and runtime managers use these services.
- [Image And Sprite Formats](../../how-to/content/image-format.md) for baked sprite loading, atlas placement, filter borders, hit masks, and image cache identity.
- [Font Formats And Text Layout](../../how-to/content/font-format.md) for TrueType face binding, the default font, colored faces, glyph-sheet atlas placement, text layout, and rendering flags.
- [Build Workflow](../../how-to/build/) and [BuildTools Pipeline](../../reference/cmake-and-buildtools/pipeline.md) for configure/build composition.
- [Web Build, Packaging, and Browser Debugging](../../how-to/platforms/web-debugging.md) and [Android Build, Packaging, and Device Debugging](../../how-to/platforms/android-debugging.md) for platform package/debug flows.
- [Native, AngelScript, and Managed Debugging](../../troubleshooting/debugging.md) for native debugging and stack traces.

## Source paths inspected

- `Source/Frontend/Application.h`
- `Source/Frontend/Application.cpp`
- `Source/Frontend/ApplicationInit.cpp`
- `Source/Frontend/ApplicationHeadless.cpp`
- `Source/Frontend/ApplicationStub.cpp`
- `Source/Frontend/Rendering.h`
- `Source/Frontend/Rendering.cpp`
- `Source/Frontend/Rendering-OpenGL.cpp`
- `Source/Frontend/Rendering-Direct3D.cpp`
- `Source/Frontend/Rendering-Vulkan.cpp`
- `Source/Frontend/VulkanColorFormat.h`
- `Source/Frontend/VulkanColorFormat.cpp`
- `Source/Frontend/Rendering-SDLGpu.cpp`
- `Source/Frontend/Rendering-Null.cpp`
- `Source/Common/Settings.inc`
- `Source/Client/RenderTarget.h`
- `Source/Client/RenderTarget.cpp`
- `Source/Client/ResourceManager.h`
- `Source/Client/ResourceManager.cpp`
- `Source/Client/CritterFramesCache.h`
- `Source/Client/CritterFramesCache.cpp`
- `Source/Client/SpriteManager.h`
- `Source/Client/SpriteManager.cpp`
- `Source/Client/DefaultSprites.h`
- `Source/Client/DefaultSprites.cpp`
- `Source/Client/TextureAtlas.h`
- `Source/Client/TextureAtlas.cpp`
- `Source/Client/ModelSprites.h`
- `Source/Client/ModelSprites.cpp`
- `Source/Client/ModelSpriteLayout.h`
- `Source/Client/ModelSpriteLayout.cpp`
- `Source/Common/AnimationInfo.h`
- `Source/Common/AnimationInfo.cpp`
- `Source/Common/ModelBounds.h`
- `Source/Common/ModelBounds.cpp`
- `Source/Common/Geometry.h`
- `Source/Common/Geometry.cpp`
- `Source/Client/EffectManager.h`
- `BuildTools/cmake/stages/Packages.cmake`
- `Source/Tests/Test_Rendering.cpp`
- `Source/Tests/Test_VulkanColorFormat.cpp`
- `Source/Tests/Test_Geometry.cpp`
- `Source/Tests/Test_ModelBaker.cpp`
- `Source/Tests/Test_ImageBaker.cpp`
- `Source/Tests/Test_TextureAtlas.cpp`
- `Source/Tools/ImageBaker.cpp`
- `Source/Tools/SpriteMeshing.cpp`
- `Source/Tools/BakingReport.cpp`
- `BuildTools/cmake/stages/Init.cmake`

## Layer map

The frontend/rendering split has three layers:

1. **Application layer** (`Application`, `AppWindow`, `AppInput`, `AppAudio`, `AppRender`) owns platform services and frame boundaries.
2. **Renderer layer** (`Renderer` and its backends) owns GPU/null rendering resources: textures, draw buffers, effects, matrices, scissor state, presentation, and resize handling.
3. **Client drawing layer** (`SpriteManager`, `RenderTargetManager`, `EffectManager`, `MapView`) builds engine/game drawing operations on top of the renderer abstraction.

Most client code is renderer-agnostic: it requests sprites, effects, draw buffers, render targets and input events; the selected backend implements them.

The baker decodes image sources. At runtime, `DefaultSpriteFactory` converts baked RGBA containers to atlas-backed sprites; `TextureAtlasManager` allocates by `AtlasType`; renderers receive only texture-region uploads and draw data. [Image And Sprite Formats](../../how-to/content/image-format.md) owns this source-to-atlas contract; [Sprite Root Motion](../../how-to/content/sprite-root-motion.md) owns movement-driven per-frame offsets.

TrueType faces are raw runtime resources. `FontManager` rasterizes the faces through FreeType, uploads normal and bordered glyph sheets (colored faces keep their own glyph colors) to the font atlas, and submits text through `SpriteManager`; backend renderers do not interpret font files or wrapping flags. See [Font Formats And Text Layout](../../how-to/content/font-format.md) for that boundary and the exact draw/measurement behavior.

## Matrix convention

Engine render math uses one convention:

- `mat44` is the GLM matrix type defined in `Source/Common/Common.h`.
- Storage is column-major. Direct indexing is `matrix[column][row]`; translation is `matrix[3].xyz`; `glm::value_ptr(matrix)` can be copied into uniform buffers without transposing.
- Algebra uses column vectors. Compose transforms as `clip = Proj * View * Model * vec4(position, 1.0)`.
- Shader code follows the same convention with `ProjMatrix * vec4(...)`. Backend differences belong in matrix constructors and shader cross-compilation, not ad-hoc row/column transposes at call sites.

Use `RowMajor`/`ColumnMajor` only for explicit external-data conversion. Internal renderer, model, particle and geometry matrices should use role names (`ProjMatrix`, `ViewMatrix`, `ViewProjMatrix`, `WorldMatrix`), not storage order.

## Application initialization

`InitApp()` and `LoadAppSettings()` in `Source/Frontend/ApplicationInit.cpp` prepare global settings and application services before client, server or tool engine creation.

Windows installs console Ctrl+C/Ctrl+Break handling unconditionally after frontend initialization. It only latches quit; applications service `IsQuitRequested()` at safe exits. Tools/tests ignoring quit may finish current work, with no immediate-cancellation guarantee. POSIX registration is unchanged. Custom native loops needing cooperative early termination should poll `IsQuitRequested()`. See [Release Operations](../../how-to/release/operations.md#stop-safely).

Notable responsibilities:

- parse command-line and local configuration;
- load app settings from config/cache sources;
- initialize frontend globals once;
- optionally locate and call baking support through `FO_BakeResources` when resource baking is needed by the current app flow;
- prepare the app-level services used by clients, tools, and headless/test modes.

Server, mapper, editor, testing and package flows share frontend initialization where applicable, despite different flags or window modes; it is not exclusive to graphical clients.

`Common.NonInteractive = True` makes system dialogs unattended: errors/tracebacks are logged and initialized apps receive `RequestQuit(false)`, the desktop `Exit` button's failed-shutdown request. Before app creation, the process immediately exits with failure. It also covers direct `ShowErrorMessage` calls and debugger runs; game GUI behavior stays normal. Graphical frontends default to `False`.

`Common.FatalOnReportedError` (default `False`) decides what an unattended process does with a
reported error. `False`, the default for a process that serves players, logs the message and
stack, keeps the process running, and a non-fatal report such as an exception that
`report_and_continue` logged for a failed script handler ends only the action that raised it;
a fatal error (`report_and_exit`, `FO_STRONG_ASSERT`, a failed startup) still requests the
failed exit. `True` is for automated test and agent-driven runs: any report requests a failed
exit, so a run cannot pass over an error. The setting has no effect on a process that is not
unattended, and before the application exists every error exits.

For interactive applications, `Common.ReportedErrorDialog` defaults to `True`. Once the application
exists, a non-fatal report opens a system dialog only if both this setting and
`AppInitFlags::ShowMessageOnException` are enabled. The dialog blocks the reporting thread until
the user responds. Set the option to `False` to keep logging and forwarding reports through the
exception callback without waiting for input.

Fatal reports and reports before application creation ignore this setting. They open a dialog
when the flag is enabled or the application is unpackaged. A headless window clears the flag
after settings load. Unattended processes never show a dialog. Direct calls to
`Application::ShowErrorMessage` bypass this setting. See `IsErrorDialogWanted()` in `ApplicationInit.cpp`.

`IsNonInteractiveMode()` in `Application.h` works before/after app creation. Headless always returns `true`, ignoring `Common.NonInteractive`; its `ShowErrorMessage` logs and directly requests failed shutdown. Graphical code owns unattended reporting and system dialogs. `Application.cpp` and `ApplicationHeadless.cpp` own messages; `ApplicationInit.cpp` owns early policy resolution and exception callbacks. `Render.HeadlessWindow` hides a graphical window without selecting the headless frontend.

Unattended graphical launchers should explicitly pass `--Common.NonInteractive True`. Initialization reads it before config, preventing missing/invalid config dialogs. During startup hooks, reporting reads live settings, protecting failures inside hooks when enabled. Every hook exit retains the final mode and clears the temporary settings borrow before move or unwind. Later fatal errors still exit with failure; nonfatal errors request ordinary shutdown under that resolved policy.

`AppInitFlags::StandaloneClient` identifies the standalone player-client application,
including its runtime DLL. Client engines embedded in a server window leave this
flag unset. It controls the standalone window's native-cursor policy, screen saver,
clear color, initial fullscreen and always-on-top behavior. Resource configuration
loads before frontend creation, preferring a server config and otherwise a client
config. The flag describes the application that owns these services; client
engines are created later and their presence alone does not set it.

After initialization, the client records the OS/version, CPU count, memory, SDL video driver, display mode and window metrics once in its log; a browser build also records its user agent. Each renderer names its selected device and driver, while degraded capabilities are warnings. These diagnostics describe the environment, not a guarantee that a particular GPU or platform passed release acceptance.

## Application services

`Source/Frontend/Application.h` defines the public frontend surface.

### `Application`

`Application` owns process-level frontend state:

- main and child windows;
- active window selection;
- the main loop: `RunMainLoop()` calls the frame function between the private `BeginFrame()` and `EndFrame()`;
- render-window boundaries through `BeginWindowRender()` and `EndWindowRender()`;
- link opening and user-facing message/progress/choice dialogs;
- main-loop callback registration;
- quit requests and wait-for-quit synchronization;
- touch gesture resolution and gamepad state refresh.

### `AppRender` / `IAppRender`

`AppRender` is the application-owned facade over the selected `Renderer`; client/tool consumers use it without downcasting to a GPU backend. It provides:

- resource creation through `CreateTexture()`, `CreateDrawBuffer()`, and
  `CreateEffect()`;
- projection access through `CreateOrthoMatrix()` and `GetProjMatrix()`;
- target and depth-range selection through `SetRenderTarget()` and
  `SetOrthoDepthRange()`;
- target clearing through `ClearRenderTarget()`;
- clipping through `EnableScissor()` and `DisableScissor()`;
- render-target orientation through `IsRenderTargetFlipped()`.

`AppWindow::GetRender()` exposes that real or virtual window's facade. Operations must use the owning window/engine instance; embedded-client render resources and settings are not host globals.

### `AppWindow` / `IAppWindow`

Window responsibilities include:

- size, screen size, position, display rect, focus, fullscreen state;
- minimize, blink, always-on-top, title, input grabbing, and destruction;
- distinguishing real OS windows from **virtual** windows (`IsVirtual()`) — host-composited embedded windows used by the multi-client host, whose render size is their own per-window virtual size rather than the shared logical screen size;
- resolving a native `WindowInternalHandle` for render backends;
- resolving a `HeadlessWindowStub` in headless/stub contexts.

### Display information for resolution selectors

`IAppWindow::GetDisplaySize()` returns desktop mode dimensions for the display containing the native window centre. `GetDisplayModes()` returns its unique positive SDL fullscreen width/height pairs, ignoring refresh-rate/pixel-format duplicates. Both query the current association each call, refreshing selectors after monitor moves. SDL display-mode units match existing monitor settings.

Managed clients use `Game.GetDisplaySize()` and `Game.GetDisplayModes()`. Virtual windows query the host main window's display. Null/headless/stub modes and native query failures return empty size/list. Callers own min/max filtering, standard-mode fallback and preservation of logical resolution. Queries follow the native window frontend's thread contract and alter neither window, logical resolution, fullscreen state nor refresh rate.

### `AppInput` / `IAppInput`

Input responsibilities include:

- polling queued `InputEvent` values;
- clearing and pushing events;
- mouse position control;
- screen keyboard enablement;
- clipboard text;
- gamepad state;
- normalization of mouse, keyboard, wheel, touch tap, touch double-tap, touch scroll, and touch zoom events.

Mouse input maps concrete platform button ids to script `MouseButton` values (`Left`, `Right`, `Middle`, `Ext0`/`Ext1`, ...). Unknown native buttons are ignored, never converted to primary clicks.

The client turns these lower-level events into script events in `ClientEngine::ProcessInputEvent()`.

SDL mouse-motion events primarily supply `InputEvent::MouseMoveEvent`. Where global coordinates exist (Windows, macOS, X11, whitelisted OS/2 drivers), `Application::BeginFrame()` also polls them while focused. If no motion event arrived that frame and position changed, it synthesizes a mouse-move event, keeping cursor/edge scrolling current outside the window. Host-to-active-window translation still maps embedded virtual clients through their display rect/aspect fit to local logical coordinates.

### `AppAudio` / `IAppAudio`

Audio responsibilities include:

- reporting whether audio is enabled;
- setting an audio stream callback;
- converting audio formats;
- mixing audio;
- locking and unlocking the audio device around critical sections.

[Audio](../../how-to/content/audio.md) and its generated [audio reference](../../reference/audio/index.md) own supported WAV/Ogg authoring profiles, AudioBaker delivery, effect/music lookup, playback handles, spatial updates, repeat, volume and audible validation. This page owns platform abstraction rather than game-facing audio authoring.

## Headless and stub modes

Two non-normal modes are important for tools, tests, CI, and platform staging:

- `Source/Frontend/ApplicationHeadless.cpp` supports headless operation where a real visible client window is not required.
- `Source/Frontend/ApplicationStub.cpp` provides stub implementations of render, input, audio, and window interfaces.

Stubs let tests and non-graphical flows exercise engine logic without a GPU, window or audio device; they are not full renderers. Tests requiring visible rendering should state that requirement explicitly.

### Frame pacing

`Application::RunMainLoop(frame, finish)` runs the desktop client, Mapper, the viewers, the server window and a headless server with embedded clients until a quit is requested. It paces them with the `FrameBalancer` (`Source/Common/Common.h`) that the application owns. On iOS and Web the platform calls the frame, so the same call returns `false` at once and the application leaves `main` without teardown. After a quit request `Application` stops the loop on every platform and calls the optional `finish` once. The client passes its cleanup there, because on iOS and Web nothing after the loop would run it. The frame function draws between the begin and the end that `Application` performs itself, so no caller can leave a frame unpaired. Both functions are `noexcept` by type, because iOS and the browser have nowhere to take an exception: they handle their own failures. A failed begin or end is reported and ends the process. The loop calls the frame directly, without a wrapper in between, so the call stack of every frame stays short; keep it that way. `Render.VSync = true` disables its own pacing because presentation waits for the display. Otherwise a positive `Render.FixedFPS` caps the loop with `precise_sleep` regardless of `Render.Sleep`; an over-budget frame is paid back by shorter following waits, carrying at most one second of debt. `Render.Sleep` applies only when `FixedFPS = 0`: zero yields, a positive value uses `coarse_sleep`, and `-1` leaves the loop unpaced. `Source/Tests/Test_Common.cpp` exercises the branches.

`Render.FixedFPS` is only the startup value of the cap. `Game.SetFrameRateCap(fps)` changes it in the balancer through `Application::SetFrameRateCap`, and the current frame already ends with the new cap; zero removes the cap and falls back to `Render.Sleep`. Changing the cap drops the time debt of the previous one. The display paces the frames in Web, Android and iOS builds, and elsewhere while `Render.VSync` is on. There the balancer stays off, `SetFrameRateCap` has no effect, and `GetFrameRateCap` returns the refresh rate of the display instead of the configured number. Browsers do not report that rate, so in Web builds the result is zero. A headless application has no display and always follows its own cap.

## Rendering abstraction

`Source/Frontend/Rendering.h` defines the renderer-facing types:

- `RenderType` — backend family selection.
- `EffectUsage` — effect category used when loading/compiling effects.
- `RenderPrimitiveType` — primitive topology used by draw buffers.
- `BlendFuncType` and `BlendEquationType` — blend-state configuration read from effect config.
- `DepthVariantType` and `EFFECT_DEPTH_VARIANTS` — the per-draw depth-state variant slot (see below).
- `Vertex2D` and `Vertex3D` — vertex layouts for sprite and model paths. For primitive batches uploaded through `SpriteManager::DrawPoints`, `PosX/PosY` are draw-area-local pixel coordinates (with the `draw_area` scroll offset subtracted), and `TexU/TexV` carry `PrimitivePoint::TexUV + draw_area.xy`; `DrawPoints` adds the draw-area top-left to whatever the caller authored. For world-stable per-fragment effects (dither, noise, gradient mapping), author the **same constant** `TexUV` on every vertex of a primitive batch — the absolute map-origin-anchored pixel position of the screen-anchor hex `_screenRawHex`. The fragment shader then reconstructs each fragment's true absolute world pixel as `gl_FragCoord.xy + InTexCoord`. With a constant on every vertex, varying interpolation is degenerate (no barycentric rounding can crawl the noise), and per-pixel `gl_FragCoord` supplies spatial variation. This is robust against camera scroll, zoom, fan-triangle deformation from smooth sprite movement, and the `from_hex.x` parity sensitivity of `GeometryHelper::GetHexOffset` on offset-row hexagonal grids. `MapView::LightFanToPrimitves` authors it via `GeometryHelper::GetHexOffset(mpos(0, 0), _screenRawHex)`. `Primitive_Light.fofx` consumes it (`worldPixel = gl_FragCoord.xy + InTexCoord`) to jitter the light's edge taper with world-stable noise; other primitive shaders ignore `InTexCoord`. The light fan also carries **normalized radial distance** in `PrimitivePoint::PointPosZ` (`LightFanToPrimitves`' `rim_dell`: 0 at the center, ~1 at the rim) → `InPosition.z`; `Primitive_Light.fofx` reads it as `Rim` and `smoothstep`s the outer band (`EdgeTaperStart`..1.0) to zero, so brightness rises gently *from zero* at the rim instead of ending in a hard constant-slope edge (very visible when the light moves).
- `RenderTexture` — backend texture/render-target resource, with blocking and requested-region readback paths.
- `RenderTextureReadback` — a pending CPU pixel snapshot; `ImmediateTextureReadback` holds pixels already available on the CPU.
- `RenderDrawBuffer` — vertex/index storage uploaded to the backend.
- `RenderEffect` — shader/effect object plus standard uniform/script-value buffers.
- `Renderer` — backend interface implemented by concrete renderers.

`Source/Frontend/Rendering.cpp` owns backend-independent draw-buffer allocation checks and effect parsing. It reads `Effect`/`EffectInfo` sections, pass counts, blending and script-visible buffers before backends consume shader files.

### Reading a texture back

`RenderTexture::GetTextureRegion(pos, size)` **blocks** for initialization, screenshots/dumps and other immediate-pixel callers, not repeated frame-path picking. Both readback paths require positive in-bounds rectangles.

`RequestTextureRegion(pos, size)` records a copy after earlier draws/clears at that request point. `RenderTextureReadback::TakePixels()` polls without waiting: `std::nullopt` until ready, then exactly one pixel transfer. Repeated taking or readback failure throws; discard failed requests before retrying, never treating unconfirmed pixels as ready. Layout/row order match `GetTextureRegion`. Requests and backend resources must stay within their owning renderer/context lifetime.

Requesting itself is not universally non-blocking; these fallbacks remain contractual:

| Backend | Request and completion |
| --- | --- |
| Null | CPU copy into `ImmediateTextureReadback`; ready immediately. |
| Direct3D 11 | `CopySubresourceRegion` to owned staging storage; `Map` with `D3D11_MAP_FLAG_DO_NOT_WAIT` polls completion. |
| OpenGL | Pixel-pack buffer plus `glFenceSync`; a zero-timeout `glClientWaitSync` polls completion. Requires sync, pixel-buffer and map-range support; Web and missing capabilities fall back to a blocking read at request time. |
| Vulkan | Host-visible copy in the recording frame command buffer, between render passes; completed-frame tracking or the frame fence establishes readiness without a request-time submit/wait. Outside frame recording, the request falls back to the blocking read. |
| SDL_GPU | Download transfer buffer in the current command buffer; a shared `SDL_QueryGPUFence` tracks completion. Only command buffers carrying readbacks acquire a submission fence; before submission the request is not ready. |

`ModelSprite::IsHitTest` reads a completed CPU `vector<bool>` alpha mask and requests refresh only inside sprite bounds; it never starts or collects GPU readback. Sprite updates prepare the first mask without picking. Later copies need a stale picture (`DrawToAtlas`) and refresh demand, at most once per 100 ms per sprite. Hover refreshes animated silhouettes; animation alone requests no copies. Every render update polls the single pending readback, keeping the last completed mask until replacement arrives. **Before the first mask is ready, hit testing returns false.** The silhouette can lag by refresh interval plus readback latency, without a completion deadline. Games must bound cursor-entity cache lifetime for stationary cursors to see new masks. This is client presentation/picking, not a server-authoritative hit or combat validation. Ordinary `AtlasSprite` masks use source pixels at load. `RenderTargetManager` no longer owns a last-pixel-pick cache or invalidation API.

`ModelSpriteHitMask` owns pending request, refresh demand/deadline and completed alpha mask. Request/collection exceptions release the request, mark stale, restore demand and propagate; later render updates retry under the copy interval. Redraw/demand during a pending request survive completion. `ModelSpriteHitMaskRetriesFailedReadback` covers first/replacement masks; `ModelSpriteHitMaskKeepsRedrawsWhileReadbackIsPending` pins redraw ordering. Deterministic `ModelSpriteHitMaskThrottlesRequestedCopiesButPollsPendingPixels` checks the 99/100 ms boundary, immediate polling and no demand-free copies. `ModelSpritePreparesItsHitMaskDuringRenderUpdate` checks first preparation/query-only picking with the Null renderer; visible backends separately require first-click checks with/without hover.

### Sprite and model atlas geometry

`EffectUsage::QuadSprite` is a historical effect slot, not four-vertex topology. All backends consume indexed triangle-list sprite buffers; source-backed `AtlasSprite` frames can emit baked silhouettes instead of implicit 4-vertex/6-index rectangles. No backend-specific polygon path exists.

Mesh coordinates use the exact selected-geometry bounding box. Baked frames retain original logical bitmap size and cropped-frame origin; sprite offset preserves the logical root. Screen position and atlas UV map the same cropped coordinate affinely, applying scaling, rotation, map projection, standing depth and egg flags to every vertex without unused texture rows/columns. Lighting retains the full-bitmap quad plane: `DrawSprites` supplies left/right colours; a cropped local X receives `lerp(left, right, clamp((localX + sourceOffsetX) / sourceWidth, 0, 1))`. This is normalized original-bitmap X (0 left, 0.5 centre, 1 right), not crop/contour position. RGBA8 `Vertex2D::Color` rounding can put intermediate vertices at most one channel unit from ideal quad interpolation.

Only ordinary full-image draws use baked polygon meshes. Every allocation retains a rectangular `GetAtlasRect()`, possibly smaller than and offset within the logical image. Region crops, tiled patterns, padded custom-effect/outline draws and mapper previews map it through `SourceOffset`. Region UVs stay normalized to the original image; transparent cropped margins are clipped from the destination. Polygon crops cannot shift/stretch GUI 9-slices, patterns, previews or source-region composition. Effects creating pixels outside the silhouette require a padded/quad path.

Runtime model sprites can use cropped quads with automatic layout. `.fo3d` rejects `DrawSize`/`ViewSize`; default render settings supply no fallback dimensions. `ModelAnimationInfo.foinfo` bounds schema version 2 provides aggregate root-space AABB, project-selected preview view AABB and per-animation AABBs. Under `FO_ENABLE_3D`, the common `EngineMetadata` loader parses/validates this companion once; rendering uses immutable registry records, never a second client parser or bounds cache.

The client projects enabled animation bounds through the active base transform over every continuous facing angle. Body plus projected shadow defines animation-wide `DrawRect` and logical scratch-frame dimensions. The separate view bound prefers `Animation.PreviewStateAnim` / `Animation.PreviewActionAnim`, then deterministic animation/static fallback; projection over all directions yields stable `ViewRect`. Logical frames tightly enclose the current animation, aligned to sprite scale rather than power of two. Ground root uses its exact projected pixel (`(-DrawRect.x, -DrawRect.y)`, exposed by `ModelInstance::GetFramePivot()`), not `(DrawWidth / 2, 3 * DrawHeight / 4)`. Low/centre-origin creatures reserve no tall empty area above a fixed anchor. Shadow-free view bounds ignore changing atlas crops, keeping names, coarse picking, transparent eggs and flying text steady across turns/animation changes.

View bounds start from the baked project-selected preview. Live weighted poses never contribute: per-frame vertex accumulation would let root motion enlarge the name rectangle across a clip. Selected children contribute baked link envelopes. `SelectModelViewBounds` substitutes the whole current animation-plus-link envelope only when its projected top is lower than the preview, lowering prone/corpse names without lifting them for raised weapons. Projects may still author `NameOffset`.

`SelectModelViewBounds` follows animation **downwards**: if the active clip's baked box tops out below idle under the same base transform/projection, it selects that whole box. Projected comparison handles imports with `RotX = +/-90`, where source Z points screen-up. Corpses/prone bodies would otherwise keep standing-height names; their greater width also requires more than replacing the top. Higher raised-weapon/swing bounds are intentionally ignored, so names never rise with swings. Both inputs are baked per clip, making the result constant within an animation.

Logical frames reuse a scratch target at 1x, 2x or 4x scale, chosen by character quality; level 0 at 4x also leases a 2x target for the first of its two resolves. The factory caches matching sizes by LRU under a soft 8 x 1024 x 1024 colour-pixel budget (32 MiB RGBA plus backend depth); oversized frames occupy it alone. Cleanup releases all scratch targets, clearing the blit texture borrow before its owner; live atlas allocations/shared model materials survive. This bounds retained intermediate colour pixels, not total renderer memory or target count. Framing unions baked active-animation bounds with per-animation AABBs of selected direct non-particle child links with active parent clips. Missing matching clips or nested child rigs use aggregate link envelopes. Eight selected corners span the facing sweep; an affine inverse keeps the exact homogeneous row for division-free orthographic projection. Frames cover layer/equipment geometry without reserving rigid attachments' all-animation travel or traversing weighted vertices every frame. Only emitting particles extend them; dormant effects reserve nothing and expand boundedly on emission.

Internal `ModelSpriteBounds::Rect` contains baked geometry, projected shadow, live particles and effect-forced full frames. This dynamic renderer envelope sizes the frame and atlas crop.

[Character quality](../../how-to/content/model-format.md#map-character-quality)
sets the rasterization scale independently of the logical frame and the atlas crop.
Maximum detail uses a 4× target when it fits, then two bilinear half-size copies.
High and medium use 2× and low uses 1×. Interface model previews use maximum
detail in modes 1 through 3. Only a simple uncut mesh without attachments or
custom effects can reuse the previous scratch image. Frame time, model, textures,
projection, light, shadow state, quality, ground and every world matrix must
match after posing. This leaves events and hit masks local to each actor.

`Render.ModelDisableShadows = True` omits both shadow passes and the frame margin
they need. Medium and low quality keep the projected silhouette without the blur. At higher quality
the projected shadow is hard-edged unless `Render.ModelShadowBlur` names a blur radius in logical
sprite pixels; `0` keeps the hard edge. A blurred shadow costs one extra target switch. The model
sprite factory draws the shadow passes alone into a mask target leased from the intermediate cache,
then draws the mask into the scratch frame through the engine-internal `ModelShadow_Blur` effect,
which blurs it while compositing, and the body passes draw over the result. The composite kernel is a
fixed separable Gaussian over mask texels -4..4 read by 5x5 bilinear fetches, so its sigma stays
within two mask texels. A larger radius renders a coarser mask instead: up to a radius of `4` the mask
has one texel per logical pixel, and beyond it an integer downscale of `ceil(radius / 4)` keeps the
kernel sigma within reach, so every radius costs the same 25 fetches per frame pixel. The mask fills
its whole target and the clamped sampler repeats its edge. `RenderEffect::ShadowPassesOnly` keeps the
shadow passes alone in the mask and `RenderEffect::DisableShadow` drops them from the frame.
`DrawRect` and `ModelSpriteBounds::Rect` reserve `1.25` times the radius around the projected shadow
so the fade ends inside the frame and the atlas crop; `ViewRect` and the lighting frame do not move.
A negative or non-finite radius is the hard edge and the radius is clamped to `16`. The frame target
is leased while the mask is still to be read, so that lease never retires the mask; the pair may
exceed the cache budget for one oversized frame, as a single oversized frame already may. The
penumbra is ordinary sprite alpha: picking follows `Render.SpriteHitValue`.

`Game.GetDrawCritter3dBounds` exposes two stable layout rectangles. `DrawRect` conservatively bounds baked active clips, selected links and projected shadow for renderer-layout diagnostics. Semantic interface `ViewRect` normally uses project-selected preview bounds, substituting the complete lower/prone active clip when needed. Portraits/world overlays use it rather than the larger draw envelope. The separate pose rectangle was removed: it duplicated `DrawRect`'s active-model-occupancy contract without distinct behavior.

World-space emitted particles do not scale with models. Fitting internal `Rect` would repeatedly shrink the model while particles kept their size. Effects belong in frame bounds, not interface fitting.

If the exact envelope needs more logical space, the client expands and rerenders before copying. Root-relative interval unions prevent rounded adjacent pivots or live world-space particles from making stable frames oscillate. Signed anchors allow tight frames wholly on one side of the root, with pivots outside them; bounded retries still reject genuinely unbounded layouts.

GPU-free helpers use `AppRender::MIN_ATLAS_SIZE / FRAME_SCALE` (`MODEL_SPRITE_MAX_LOGICAL_FRAME_DIMENSION`) as portable logical ceiling; bake-host limits do not describe the game device. `Render.ModelSpriteMaxTextureWidth` / `Height` and the current atlas cap scratch textures. Larger envelopes draw cropped; bounded retries reject non-convergence within the cap. `ModelInstance::SetupFrame` rejects logical `draw_size * FRAME_SCALE` beyond current `AppRender::MAX_ATLAS_WIDTH` / `MAX_ATLAS_HEIGHT`, reporting model and both sizes before anonymous allocation failure. Default `.fo3d`-disabled meshes contribute to neither drawn nor pose bounds. Runtime honors that default like layer/attachment `DisableMesh`, keeping geometry within the baked budget.

Only selected regions enter the atlas. Crop origin adjusts sprite offset, preserving frame root, hit-test coordinates and map position. Active layer/child trees extend the project-selected preview view and aggregate lighting bounds. Animation changes may refresh `DrawRect`/scratch frame; `ViewRect` retains accumulated model/layer bounds instead of briefly using smaller root preview bounds, keeping names stable through turns. Left/right light colours sample root-relative crop endpoints on that envelope: scratch resizing preserves the mix, and wide gear avoids clamping to base-model endpoint colours.

Within one active animation/combined-mesh envelope, pose changes only enlarge slots. Identity changes when enabled body/movement tracks settle after transition, generated mesh composition changes or shadow coverage changes, permitting one shrink to the new stable envelope rather than lifetime accumulation. Direction is excluded, so turns retain the high-water slot. Reserve/copy new placements before publishing frame/crop/allocation; failed copies retain the old allocation and schedule retry. Active attached particles use SPARK's live render AABB after first update, the advertised canvas before it, and the entire current frame. Scratch resizing rebases emitted atlas-space particles before rerendering; non-default model effects also disable tight crops. This protects ordinary skinned output, not shader displacement: effects moving vertices beyond geometry need a separate conservative contract.

`Game.DumpAtlases()` and mapper **Dump atlases** annotate read-back PNGs, never runtime textures: magenta triangle edges, cyan mesh vertices, yellow implicit quads and red X for explicitly empty baked frames. `AtlasSprite` owns mesh metadata; the live allocation borrows a nullable observer and clears it on release, preventing stale geometry after slot reuse.

`AtlasSprite` separates logical authored size/offset from atlas crops. Vertices use `SourceOffset` in logical-canvas coordinates; UVs stay crop-local. `GetSize()`, `GetOffset()`, scaling and hit tests retain source-image semantics despite removed transparent borders. Cropping saves texture memory without changing GUI layout, anchoring or input routing.

Allocation remains per image. Dynamic MaxRects `TextureAtlasLayout` retains overlapping maximal free rectangles, choosing short-side fit, long-side fit, then wasted area without rotation. The manager compares all existing atlases of the requested type before adding a page; ties retain the older page. Packed rectangles include the one-pixel border, preserving filtering padding, sprite pixels and UV calculation.

Every sprite keeps that one-pixel border, because a linearly filtered sample at the
edge of a magnified sprite reads it. Baked images upload their edge pixels into the
border. Model and particle sprites render into a scratch target first, so their copy
into the atlas is one batch of nine quads built by `MakeAtlasPlaceCopies`: the sprite,
then its edge texels replicated into the border. A border left to an earlier occupant
of the place shows through a magnified sprite as a fringe or a line.

Model textures share `AtlasType::MeshTextures` pages of 4096 × 4096, so the parts of
one character and even different models can draw from one page. Particle textures use
their own `AtlasType::ParticleTextures` pages of 1024 × 2048, including the textures of
particles attached to a model. The backend texture limit caps both sizes. A device limited
to 2048 spreads model textures over several pages, which adds draw calls and keeps the
picture. Within that limit a page starts larger when a padded image needs it: a 1024-wide
particle texture takes 1026 pixels including its border.

`ModelSpriteFactory` loads a texture through `LoadSpriteAsQuad` with the first model that
uses it and keeps the sprite handle, so later models reuse the same placement. See the
[model material guide](../../how-to/content/model-format.md) for the other conditions that
affect batching.

Font sheets, model materials, particle maps and Spine attachments consume rectangles rather than drawable polygons. Authored glyph/normalized UVs address the whole bitmap; consumers receive only atlas rectangles, no `SourceOffset`. They use `ResourceManager::LoadSpriteAsQuad`, reconstructing the logical canvas from baked mesh metadata before upload. Ordinary `AtlasSprite` loading would shift authored UVs through mesh padding/cropping. Runtime-generated model/particle sprites already have rectangular allocations and need no reconstruction.

Live sprites own engine `unique_del_*` handles to stable-address encapsulated `TextureAtlasLayout::Allocation`. Release clears the mesh observer and returns its rectangle to the free list in constant time. Free rectangles do not eagerly coalesce: on a placement miss, `DefragmentFreeRectangles` rebuilds the exact maximal set from live allocations before adding pages. Containment pruning runs only after growth well beyond the last pruned size, indexing keepers by coarse atlas cells to avoid hot-path scans. Surviving sprites, pixels and UVs never move; settings/resource serialization are unchanged.

`TextureAtlasManager::CleanupAtlases()` deletes empty pages and their manager-owned targets, including `OneImage`. `ResourceManager` calls it after cache eviction; new-page creation also cleans up. Pages with live allocations survive without pixel/UV movement. `ExpiredOneImageAtlasReleasesRenderTarget` and `AtlasCleanupReleasesOnlyEmptyPages` pin this boundary.

`Render.DrawWireframe` enables a backend-independent geometry overlay. `SpriteManager` copies submitted triangle edges after positioning, scaling, rotation, map projection and standing depth, drawing opaque magenta primitive lines over the normal sprite pass. It shows both ordinary-quad triangles independently of `SpriteMesh.Enabled`. Disabled by default, it changes neither sprite buffers, atlas textures nor baked resources.

## Render backends

The compiled `RenderType` inventory and selection surface are:

| `RenderType` | Selection | Current contract |
| --- | --- | --- |
| `Null` | `Render.NullRenderer` or a headless/stub path | Implemented CPU-only validation backend; no visible GPU output. |
| `OpenGL` | `Render.ForceOpenGL` or the last automatic GPU choice when compiled | Implemented native OpenGL/OpenGL ES/WebGL backend; render targets are flipped. |
| `Direct3D` | `Render.ForceDirect3D` or the first automatic Windows choice | Implemented Direct3D 11 backend; render targets are not flipped. |
| `Metal` | `Render.ForceMetal` | Direct Metal is a placeholder: the enum/platform flag exists, but forcing it throws `AppInitException`; there is no `Metal_Renderer`. |
| `Vulkan` | `Render.ForceVulkan` or the automatic choice before OpenGL when no earlier backend was created | Implemented dynamically loaded Vulkan backend; render targets are not flipped. |
| `SDLGpu` | `Render.ForceSDLGpu`, optionally with `Render.SDLGpuDriver` | Implemented explicit opt-in SDL_GPU backend over Vulkan/Metal/D3D12 drivers; render targets are not flipped. |

`Application` honors force selectors before compiled automatic selection. After backend creation, initialization failure is reported and it does not retry another backend; this is not health-probing fallback. Keep force selectors mutually exclusive. `Render.ForceSDLGpu` is never automatic. Direct Metal remains unavailable; supported Apple builds use SDL_GPU via `Render.ForceSDLGpu = True` and `Render.SDLGpuDriver = metal`.

Non-headless, non-Web builds enable Vulkan/SDL_GPU by default; `FO_DISABLE_VULKAN` and `FO_DISABLE_SDL_GPU` remove them. Vendored SDL headers/drivers require no external Vulkan SDK. The platform branch in `BuildTools/cmake/stages/Init.cmake` selects OpenGL, Direct3D and platform flags.

### Null renderer

`Source/Frontend/Rendering-Null.cpp` implements `Null_Renderer`, `Null_Texture`, `Null_DrawBuffer`, and `Null_Effect`.

Use it for tests, headless flows and GPU-free validation. Dimension, buffer-count, render-target-state and texture-region checks still catch API misuse.

A render-target clear costs no work until the pixels matter: the texture keeps the clear color and fills its memory only before a partial update. Atlas pages are limited to 4096 pixels per side.

Scissors allow negative origins and extension beyond targets, like GPU backends, for partially offscreen GUI. Width/height cannot be negative; texture read/write regions remain in-bounds. `NullRenderer` scissor sections cover both contracts.

### OpenGL renderer

`Source/Frontend/Rendering-OpenGL.cpp` implements the OpenGL/WebGL path.

Important behaviors:

- creates an SDL/OpenGL or WebGL context depending on platform;
- loads and validates required GL entry points/extensions;
- sizes the atlas against `AppRender::MAX_ATLAS_SIZE` and backend limits;
- creates textures, draw buffers, and effects;
- compiles/loads vertex and fragment shader content through the effect loader;
- reports render-target textures as vertically flipped (`IsRenderTargetFlipped() == true`);
- **Uniform blocks go through one shared bump-allocated UBO** (ES 3.0 / GL 3.1 compatible): per draw, every shader-required block — zero-initialized when the engine did not fill it, since a skipped block would keep a binding into storage orphaned by `Present()` — is packed contiguously, uploaded with one `glBufferSubData`, and bound per pass with `glBindBufferRange` (replacing up to ~8 tiny per-draw `glBufferData` re-specifications of per-effect UBOs);
- **The Web build gives every draw a small uniform buffer of its own** from a pool that `Present()` rewinds. A browser may copy a uniform buffer whole for each draw that follows its update (Chrome on Windows does), so a shared megabyte buffer makes the GPU process limit the frame rate;
- **The Web build queries GL errors once in 60 presents**, or on every one with `Render.RenderDebug`. `getError` stalls the page until the browser has executed the frame, and GL keeps an error until it is read, so the client still stops on it, at most 60 frames later;
- **`SetRenderTarget` elides redundant re-selects** of the applied target (bind, viewport, aspect-fit and ortho recompute are skipped); the cache is invalidated on resize and cached-texture destruction, and mid-frame texture creation restores the *current* target's framebuffer, not unconditionally the base one.

Inspect OpenGL for WebAssembly/WebGL behavior; pair changes with [Web Build, Packaging, and Browser Debugging](../../how-to/platforms/web-debugging.md) validation.

### Direct3D renderer

`Source/Frontend/Rendering-Direct3D.cpp` implements the Direct3D 11 path.

Baked `-dxbc` loads without client-side HLSL compilation or `d3dcompiler_47.dll`. Hardware normally requires feature level 10.0. A 2D-only build may accept 9.3 with `Baking.Direct3DLevel9Shaders`-baked effects; 3D builds never create 9.3 devices. That path caps atlases at 4096 pixels and uses unindexed point-list draws. Levels 9.1/9.2 are unsupported.

Device requests try 11.1 first. If an older Direct3D 11.0 runtime rejects the list with `E_INVALIDARG` (notably Windows 7 without its platform update), the engine retries the same hardware/WARP request without 11.1. Swap chains use the chosen adapter's DXGI factory; DXGI 1.1 rejects a separate factory. Other failures retain normal handling. Logs include feature level and available DXGI adapter, vendor/device IDs, user-mode driver version and dedicated video memory.

Important behaviors:

- creates D3D device/swap-chain/render-target resources;
- leaves the refresh rate unspecified for the windowed swap chain so DXGI follows the desktop compositor instead of requiring one hard-coded display mode;
- creates textures, staging textures, draw buffers, constant buffers, and effects;
- loads vertex/pixel shader content through the effect loader;
- handles resize by recreating backbuffer/depth resources;
- reports render-target textures as not flipped (`IsRenderTargetFlipped() == false`).

**Missing hardware is refused by default.** Without hardware, DXGI's WARP software rasterizer renders every frame on the CPU, starting an unplayable client. `Render.AllowSoftwareRenderer` (default off) explicitly allows it for diagnostics/headless machines; logs name it `Warp`. Otherwise device creation fails explicitly instead of presenting an apparently playable client.

Validate Windows-specific Direct3D changes through a Windows embedding-project build/debug flow.

### Direct Metal placeholder

`FO_HAVE_METAL`, `RenderType::Metal`, `Render.ForceMetal` and the SDL Metal window flag exist in the platform/application surface, but no direct `Metal_Renderer` is implemented. Selecting its compiled `Render.ForceMetal = True` branch immediately throws `AppInitException`. Direct Metal is unsupported and must not be advertised or used as release evidence.

SDL_GPU's separate implemented Metal backend uses `Render.ForceSDLGpu = True` and `Render.SDLGpuDriver = metal`. Apply the same visible, shader, interaction and performance gates as for its Vulkan/D3D12 drivers.

### Vulkan renderer

`Source/Frontend/Rendering-Vulkan.cpp` builds by default except with `FO_DISABLE_VULKAN`, headless-only or Web. SDL3's vendored headers (`ThirdParty/SDL/src/video/khronos`, SYSTEM with `FO_HAVE_VULKAN`) need no SDK or `find_package(Vulkan)`. `Render.ForceVulkan` selects it; automatic selection uses it only if no earlier backend is configured.

`Rendering-Vulkan.cpp` uses `VK_NO_PROTOTYPES`, neither linking `vulkan-1.lib` nor importing `vulkan-1.dll`. `SDL_Vulkan_LoadLibrary`/`SDL_Vulkan_GetVkGetInstanceProcAddr` bootstrap `vkGetInstanceProcAddr`; an X-macro table loads globals with null instance and remaining functions from the created instance, like `SDL_GL_GetProcAddress` for OpenGL. Missing runtime fails at `SDL_Vulkan_LoadLibrary` only when Vulkan is selected; other backends can start.

Design and important behaviors:

- **Single queue, two frames in flight.** The context owns `VULKAN_FRAMES_IN_FLIGHT` (= 2) frame slots, each bundling a command buffer, an in-flight fence, an acquire semaphore, a descriptor pool, a persistently-mapped uniform bump buffer, a texture-staging ring and a deferred-destroy queue. `BeginFrame()` advances the slot, waits its fence (normally instant — this replaces the old full `vkQueueWaitIdle`, so the CPU records frame N while the GPU renders frame N-1), flushes the slot's deferred destroys, resets its descriptor pool, points the context's current-slot aliases (`CommandBuffer`, `FrameDescriptorPool`, `FrameUniformBuffer`, …) at it, acquires a swapchain image, clears it, and begins the render pass; `EndFrame()` ends the pass, submits (signaling the slot fence and the acquired image's render-complete semaphore), and presents. Render-complete semaphores are **per swapchain image**, so a semaphore is never re-signaled while the presentation engine may still wait on it; acquire semaphores are per slot. A fence signal implies completion of all earlier submissions on the queue, which is the single correctness anchor for every per-slot resource reuse.
- **Deferred destroys are per frame slot.** The typed `Destroy*Safe(...)` helpers enqueue into the *current* slot's queue; the queue is flushed right after that slot's fence is waited, by which point both in-flight frames that could reference the resource are provably complete. They intentionally have distinct names because Vulkan non-dispatchable handle typedefs collapse to the same integer type on 32-bit targets. All Vulkan handles use `VK_NULL_HANDLE` rather than `nullptr`, so the same code remains valid for both pointer-backed and integer-backed handle ABIs. Swapchain recreation paths settle the device (`vkDeviceWaitIdle`), flush all queues wholesale and rebuild every sync object.
- **Effect pipelines use the deferred destroys.** `Vulkan_Effect::~Vulkan_Effect` enqueues its pipelines, pipeline layout and shader modules into the current slot's queue: an effect can be unloaded while an in-flight frame still references its pipeline, and immediate destruction violates `VUID-vkDestroyPipeline-pipeline-00765`. The renderer teardown flushes any remaining entries against the idle device.
- **Texture uploads and requested readbacks record into the frame command buffer; blocking readbacks flush it.** `UpdateTextureRegion` suspends the render pass and records barrier → copy → barrier in the frame buffer, preserving the ordering of prior clears and uploads through the slot's staging ring. `RequestTextureRegion` similarly records its copy between render passes without a mid-frame submit/wait; `TakePixels` checks the completed-frame index or submission fence. `GetTextureRegion` still calls `FlushFrameCommandBufferMidFrame()` (submit the recorded prefix, wait idle, resume recording) before its immediate staging copy. Uploads and readback requests outside frame recording use the immediate path. Keep these ordering and readiness boundaries when adding immediate-queue operations.
- **Dynamic geometry goes through per-draw-buffer, per-frame-slot ring pools.** Every dynamic `DrawBuffer::Upload` takes the next buffer of the draw buffer's growable ring of persistently-mapped HOST_VISIBLE buffers for the current frame slot (one ring buffer per upload within a frame, so earlier draws pending in the frame command buffer keep their geometry snapshots). A ring resets on its first acquire in a new frame; its slot's in-flight fence was waited by then, so every buffer in it is GPU-free. Ring buffers only reallocate on capacity growth, so steady-state uploads are pure memcpy with zero `vkCreateBuffer`/`vkAllocateMemory`/`vkFreeMemory` traffic (per-upload buffer churn plus the matching deferred-destroy sweep previously dominated the backend's CPU frame cost ~25 ms/frame in crowd scenes). Static buffers keep the one-off staging copy to device-local memory.
- **Shaders are baked with `highp` floats.** The effect baker emits ES shaders with `precision highp float`. `mediump` would become SPIR-V `RelaxedPrecision`, which desktop GL/D3D silently ignore but NVIDIA Vulkan drivers honor as FP16 — large uniform values (frame time in seconds, world-anchored UVs) then overflow half-float range (max 65504) and shaders that consume them (e.g. time-driven weather/atmosphere post-processing) collapse to black on Vulkan only.
- **Back-buffer target metrics follow resizes without `SetRenderTarget`.** The letterboxed viewport, logical target size and projection for back-buffer rendering are recomputed by `ApplySwapchainTargetMetrics()` — from `SetRenderTarget(nullptr)`, from `OnResizeWindow()` and after a deferred swapchain recreation when the back buffer is the active target. The server host UI renders ImGui straight into the swapchain and never calls `SetRenderTarget`, so without the resize-path refresh a post-init window/logical-size change leaves a stale projection and the UI renders shrunken into a corner (Direct3D gets the same refresh by ending its `OnResizeWindow` with `SetRenderTarget(nullptr)`).
- **Two fixed descriptor set layouts.** **Set 0 holds uniform buffers** and **set 1 holds combined image samplers** (each layout declares a fixed number of bindings). Per draw, the backend allocates one descriptor set per layout from a per-frame descriptor pool (reset every `BeginFrame()`), and writes uniform data into a single host-visible **bump-allocated** uniform buffer. The binding index used within each set is the effect's reflected binding from the baked `EffectInfo`.
- **Authored `.fofx` descriptor-set contract.** Because of the two-set layout, every effect's shader **must** declare uniform blocks with `layout(set = 0, binding = N, std140)` and samplers with `layout(set = 1, binding = N)`. An effect that omits the `set` qualifier defaults every resource to set 0, which collides samplers with uniform buffers and produces `VkDescriptorType` mismatch (`VUID-…-layout-07990`) and "descriptor never updated" (`VUID-vkCmdDrawIndexed-None-08114`) validation errors, leading to device loss. Engine core/embedded effects follow this convention; embedding-project effects must follow it too. (OpenGL/Direct3D ignore the `set` qualifier because they bind UBOs and samplers in separate namespaces, so this only surfaces on Vulkan.)
- **Uniform completeness.** Unlike OpenGL/D3D, where an unbound UBO retains its last value, a per-draw descriptor set must write every uniform block the shader uses. The backend default-initializes any required-but-unset standard buffer (egg, sprite-border, time, random, script, camera, …) to zero before upload so no shader reads an unwritten descriptor.
- **Surface format.** The swapchain uses `VK_FORMAT_B8G8R8A8_UNORM` / `SRGB_NONLINEAR`, verified against `vkGetPhysicalDeviceSurfaceFormatsKHR`. The single render pass is shared by the swapchain framebuffers and all texture render targets, so texture render targets use the same color format for render-pass compatibility. CPU pixel upload/readback swizzles R↔B to match this format.
- **Present mode honors `Render.VSync`.** `VSync = true` (or a surface with no better mode) uses `VK_PRESENT_MODE_FIFO_KHR`; with VSync off the swapchain prefers `IMMEDIATE` (uncapped, possible tearing), then `MAILBOX` (uncapped, no tearing), matching how the other backends honor the setting in their present paths. The chosen mode is logged at swapchain (re)creation (`Vulkan swapchain present mode: …`). A hardcoded FIFO would silently vsync-lock the backend and make cross-renderer frame-rate comparisons meaningless.
- **Orientation.** Render-target textures are reported as not flipped (`IsRenderTargetFlipped() == false`, like Direct3D). The projection matrices are **identical to the other backends** (Y-up ortho); Vulkan's Y-down clip space is compensated by a **negative-height viewport** (core since Vulkan 1.1 — the instance requests `VK_API_VERSION_1_1`). Keeping the matrices identical matters beyond the GPU: `GetProjMatrix()` feeds engine-side 3D model camera math (`ModelSprites`/`ModelInstance`), and a backend-specific Y-negated matrix breaks that CPU-side placement (3D models render clipped). The negative viewport flips screen-space winding exactly like the old Y-negated matrix did, so pipeline front-face settings are unaffected.
- **Point primitives.** Effect shaders are cross-compiled to HLSL/MSL via spirv-cross, which cannot express `gl_PointSize`, so a `POINT_LIST` topology (which Vulkan requires `PointSize` for) is mapped to `TRIANGLE_LIST`. Point primitives are not used by current content; revisit if real point rendering is needed.
- **Physical device selection.** The backend prefers a discrete GPU that exposes a graphics+present queue family for the surface and the swapchain extension, instead of blindly taking the first enumerated device.
- **Validation.** When `Render.RenderDebug` is set (or in a debug build) and the `VK_LAYER_KHRONOS_validation` layer is available, the backend enables it and routes layer messages to the log as `[VkLayer/…]` through a `VK_EXT_debug_utils` messenger. Use this for backend validation; a correct change should run with zero validation errors.

Image allocation publishes its output handles only after successful creation,
memory allocation and binding. A failed API call does not transfer ownership of
its output values.
Texture construction guards confirmed views, images and memory; a recoverable
failure after recording starts resets the nonpending staging command buffer
before releasing resources referenced by its commands. Successful construction
also resets that buffer before publishing the sampling layout.

The synchronous staging helper is shared by texture construction, blocking
readback, immediate texture uploads and static-buffer copies. Submit host/device
OOM remains recoverable under Vulkan's unchanged-object guarantee. Other submit
errors, any failed wait after successful submission, and a failed recovery reset
write a synchronous stage/result diagnostic and call native
[`exit_app_immediately`](../../reference/native/essentials.md). They do not unwind
into GPU resource cleanup or application teardown. This policy belongs to the
synchronous helper; frame submission and deferred destruction have separate owners.

Vulkan changes should be validated on a machine with a working Vulkan runtime
and, for validation output, the Khronos validation layer. Run a visible client
with `Render.ForceVulkan=True Render.RenderDebug=True` and confirm the log has
zero `[VkLayer/...` errors. A Vulkan SDK is not a build prerequisite for the
Engine itself.

### SDL_GPU renderer

`Source/Frontend/Rendering-SDLGpu.cpp` is an opt-in SDL3 `SDL_GPU` backend for Vulkan/Metal/D3D12; vendored SDL3 ships all three drivers. Enabled by default (`FO_HAVE_SDL_GPU`) except headless-only/Web, it needs no external SDK and can be removed with `FO_DISABLE_SDL_GPU`. `Render.ForceSDLGpu` selects it; automatic selection remains unchanged, never defaulting to it. Optional `Render.SDLGpuDriver` pins `vulkan`/`metal`/`direct3d12`; `Render.RenderDebug` enables debug mode, including Vulkan validation on Vulkan.

Design and important behaviors:

- **Immediate-mode contract on explicit passes.** `Context` keeps at most one render/copy pass open, opens passes lazily, delays clears until a load-op, and uploads through cycled transfer buffers. Blocking `GetTextureRegion` submits and waits a fence. `RequestTextureRegion` materializes pending clears and records a download in the current command buffer without that wait; `Present()` acquires a shared submission fence only for command buffers with pending readbacks. `TakePixels()` polls the fence, and a blocking flush marks readbacks on its completed buffer ready.
- **Backbuffer proxy.** The window backbuffer is never rendered directly: `SetRenderTarget(nullptr)` targets an RGBA8 proxy texture (letterbox math shared with other backends), and `Present()` blits the proxy to the acquired swapchain texture, keeping mid-frame flushes safe and pipeline color formats uniform.
- **Per-effect pipeline cache.** Immutable graphics pipelines are cached per effect, keyed by pass, topology, depth-target presence, `DisableBlending`, and `DisableCulling`.
- **Consumes SDL-convention baked flavors, not native `-spv`.** SDL_GPU mandates per-stage descriptors (vertex samplers = set 0 / UBOs = set 1, fragment samplers = set 2 / UBOs = set 3), unlike native Vulkan's 2-set convention (UBO = set 0, sampler = set 1). The baker emits `-spv_sdl` — native SPIR-V with decorations rewritten for SDL — plus remapped `-msl_*` and `[EffectInfoSdl]` (per-stage sampler/UBO counts and dense slot indices). Native `-spv` (used by `Rendering-Vulkan`) is untouched. The backend picks `-spv_sdl` for Vulkan or `-msl_*` for Metal via `SDL_GetGPUShaderFormats` and reads `[EffectInfoSdl]`.
- **Push-style uniforms.** Uniform data is pushed with `SDL_PushGPU{Vertex,Fragment}UniformData` (at most 4 slots per stage) and re-pushed every draw; public uniform optionals keep their last value to emulate persistent buffers on other backends. The baker enforces the 4-UBO-per-stage limit at bake time.
- **`ProjBuf`/`MainTexBuf` are caller-owned when set, renderer-derived otherwise.** `DrawBuffer` auto-fills `ProjBuf` from current 2D ortho and `MainTexBuf` from bound texture size **only when the caller has not supplied them** (`_needX && !X.has_value()`), then `reset()`s those two after the draw. This mirrors native Vulkan and is load-bearing for 3D: `ModelSprites`/`ModelInstance` set `ProjBuf` to the per-frame model projection before drawing a critter to its atlas; overwriting it with 2D ortho projects the skinned mesh off-screen, so nothing rasterizes into the model atlas and 3D critters render as name-plates only (the "characters not drawn in SDL" bug). Other externally fed buffers (`EggBuf`, `ModelBuf`, …) are auto-derived only behind `!has_value()` and keep their last value.
- **Shares engine-wide black-map fixes.** Reusing the same baked SPIR-V pipeline (`precision highp float`) and epoch-based shader-time wrap in `EffectManager::PerFrameEffectUpdate`, the SDL_GPU backend inherits both Vulkan fixes (half-float overflow and `sin(large accumulated time)` NaN) and does not reproduce the black-map failure.
- **Point primitives, orientation, depth.** `POINT_LIST` maps to `TRIANGLE_LIST` (shaders lack `gl_PointSize`), mirroring native Vulkan. `IsRenderTargetFlipped()` is `false`, and ortho uses the `[0,1]` depth convention. Depth targets use `D24_UNORM` when supported, otherwise `D32_FLOAT`. Max atlas size is fixed at 4096 (SDL_GPU exposes no texture-size query).

Submit/wait failure marks every command-buffer readback failed. Later `TakePixels()` polls throw instead of staying pending or mapping unconfirmed transfer bytes. Only successful waits make a blocking flush's readbacks ready. Once rendering resumes, consumers may discard failed requests and record new ones.

Validate SDL_GPU with `Render.ForceSDLGpu=True Render.RenderDebug=True` (Vulkan-driver validation), checking a visible map and GUI without validation errors alongside the default backend. Pin `Render.SDLGpuDriver` for driver-specific acceptance.

## Render targets and client bridge

`Source/Client/RenderTarget.h` and `Source/Client/RenderTarget.cpp` bridge high-level drawing code to backend textures.

`RenderTargetManager` responsibilities:

- create render targets with optional depth and linear filtering;
- allocate backend `RenderTexture` objects through `IAppRender::CreateTexture()`;
- preserve/restore the previous backend render target while allocating and clearing a new target;
- maintain a render-target stack through `PushRenderTarget()` and `PopRenderTarget()`;
- clear the current render target;
- resize render targets;
- delete render targets and clear the stack;
- dump render-target textures for debugging.

`MapView`, `SpriteManager`, `ModelSpriteFactory` and `ParticleSpriteFactory` use targets for map layers, light buffers, model/particle atlases, hit tests and offscreen composition.

The manager owns all created targets; `MapView` borrows map/light/indoor-mask targets and releases all three in `OnDestroySelf()`. First flush queued sprite draws while textures live. Before mask deletion, `EffectManager::ClearIndoorMaskTexture()` clears matching `IndoorMaskTex` borrows in all cached effects, including inactive map-flush effects. Other maps' masks and surrounding target stacks survive. `GetRenderTargetCount()` counts manager-owned targets for lifecycle diagnostics, not backend memory or driver residency.

`Source/Tests/Test_ClientEntityLifetime.cpp` covers repeated default/disabled-mask/direct-draw release (`MapViewRenderTargetsAreReleasedOnDestroy`) and queued draws, cached effects, another live map and outer target (`MapViewDestroyClearsOnlyItsCachedIndoorMaskReferences`). Hardware memory and visible transitions require separate acceptance.

`MapView::DestroyRenderTargets()` serves unload and construction-failure cleanup; retained script handles never delay retirement. `ClientMapUnloadReleasesRenderTargetsWithRetainedHandles` and `ClientMapConstructionFailureReleasesRenderTargets` cover both. See [client lifetime](../runtime/client.md#map-unload-and-native-storage-lifetime) for immediate native buffer/pool retirement.

At local-map load, `View.MapRenderTargetScale` sets map/light/indoor-mask dimensions to logical screen size times scale, clamped to the renderer's texture limit. Larger views use multiple chunks.

Light compositing covers only the current chunk's drawn area, plus target padding and a one-eighth-chunk shake/refraction margin. `MapView::GetMapCompositeRect` supplies both ordinary `FlushLight` and custom fog-slot paths. When zoomed in, this avoids flushing the whole oversized target while preserving effect-readable edge pixels.

GUI object trees, screen traversal and any cached screen-tree query results belong to the embedding project; [GUI Integration Boundary](../../how-to/runtime/gui.md) defines the split. Engine supplies frame time, input and sprite hit-test primitives. Screen-tree cache keys and invalidation for activation, geometry, ordering, scroll, crop, transparency, hittability, language/resolution and persistent movement are project policy, including the distinction from transient draw-time offsets.

Model-attached SPARK particles keep simulation-space positions while emitters follow attachments. Non-identity resource root transforms select position-plus-facing rather than full-bone inheritance: lingering particles stay world-stable during model movement, new ones spawn at the current attachment. Model movement is subtracted in particle model space before camera rotation/projection; setup-positive and draw-negative offsets cancel for newly emitted particles.

## Screen size, resolution, and letterboxing

Two distinct sizes drive client rendering:

- **Logical screen size** — current `IAppWindow::GetScreenSize()` (script `Game.ScreenSize`). Startup `View.ScreenWidth`/`View.ScreenHeight` seed this state; `Render.Fullscreen` seeds live fullscreen state. These settings remain immutable. The main target `_rtMain` (`SpriteManager`), projection and GUI/ImGui use the live logical viewport.
- **Backbuffer (framebuffer) size** — the actual output surface: the OS window's pixel size in windowed mode, the monitor size in fullscreen, or an embedded client's virtual render texture in the multi-client host.

The game always renders to `_rtMain` at logical size. The final blit (`Renderer::SetRenderTarget(nullptr)`) centers and scales `_rtMain` to the backbuffer with aspect ratio preserved; bars occur only for aspect mismatch. Fullscreen must scale the chosen logical resolution proportionally. Equal sizes yield a bar-free 1:1 blit. `_rtMain` follows `GetScreenSize()` on screen-size-changed events. Main-window dispatchers distinguish logical changes (`OnScreenSizeChanged`) from physical/window changes (`OnWindowSizeChanged`).

While the main window requests a mouse grab, SDL confines the cursor to the rendered viewport in either window mode. The application applies grab requests immediately. Window or logical size changes, display scale changes, and regained focus schedule an update in the next input pass. The update converts the backbuffer rectangle to SDL window coordinates and clears the custom rectangle when the viewport fills the window or the grab ends.

Script offscreen surfaces (`Game.ActivateOffscreenSurface` / `Game.PresentOffscreenSurface`) also operate in the logical screen coordinate space, because scripts draw them while `_rtMain` is active. Pooled offscreen render targets must therefore be created at `SpriteManager::GetScreenSize()` and resized when the logical resolution changes before they are reused; otherwise effects such as monitor-noise GUI composition can clip content that moves outside the old resolution. `SpriteManager` applies its active scissor stack while flushing to these surfaces as well as to `_rtMain`, so a cropped GUI subtree keeps the same viewport boundary when it is wrapped in an offscreen effect.

### Windowed

The main-window pixel-resize handler updates `ScreenState.Size` from reported pixels only for events not classified as fullscreen/backbuffer resizes. It emits `OnWindowSizeChanged`, and `OnScreenSizeChanged` only if logical size changed. `Game.SetResolution(w, h)` first calls `SetScreenSize` for logical dimensions, then requests native resizing only for non-fullscreen, non-virtual clients. A follow-up event reporting that logical size causes only a window-size notification, avoiding duplicate GUI/map refresh. Startup settings stay unchanged.

### Fullscreen (borderless desktop)

`SDL_SetWindowFullscreenMode(window, nullptr)` keeps the framebuffer at monitor size, never a smaller selectable resolution. Fullscreen resolution is logical: `Game.SetResolution` changes it through `SetScreenSize`, then aspect-preserving blitting scales to the monitor. Fullscreen startup/toggles/`SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED` update renderer/backbuffer only; never overwrite `ScreenState.Size` or fire `OnScreenSizeChanged`, which would collapse chosen resolution to monitor size. `AppWindow::ToggleFullscreen()` marks transitions before SDL calls because queued events may arrive under old OS/window flags. Scaling stays proportional, with bars only for aspect mismatch.

SDL documents that `SDL_SetWindowSize` has no effect while fullscreen/maximized; it cannot resize the live fullscreen framebuffer. Native non-virtual `Game.SetResolution` still records pending windowed size while fullscreen. On fullscreen exit, `SpriteManager::ToggleFullscreen()` applies it and re-centers using accumulated resolution delta. Fullscreen preserves aspect; windowed mode restores the last selected resolution.

### Embedded clients in the multi-client host (virtual windows)

`ServerApp` hosts embedded clients in `Single`/`Tile`/`Cascade` layouts through `Spawn Client`. Each owns an engine instance, `GlobalSettings` and virtual `AppWindow` (`IsVirtual()`), which:

- keeps physical virtual-window size (`_virtualSize`, `GetSize()`) separate from logical client resolution (`_virtualScreenSize`, `GetScreenSize()`);
- renders game content into `_rtMain` at the logical size, then aspect-fits that render target into `_virtualRenderTex` at the physical virtual-window size;
- is composited by the host: `ServerApp` draws the client's virtual render texture aspect-fitted and centered into a per-client display rect (`SetDisplayRect`), and maps input back through that rect, `_virtualSize`, and the same aspect-fit content rect used for rendering so black bars do not skew client-local mouse coordinates.

Each embedded client keeps live logical size in its virtual `AppWindow`: `SetScreenSize`/`GetScreenSize` use `_virtualScreenSize`. `SpriteManager::SetScreenSize` forwards to that window before handlers run; it does not write startup settings. Virtual `SetResolution` skips `SetWindowSize`, and logical resizing leaves `_virtualSize`, the render texture and host layout unchanged. The standalone client shares its startup settings instance with `GetApp()->Settings`; its main window reads live size from `Application::ScreenState`.

An embedding project's `OnScreenSizeChanged` handler owns GUI relayout and re-centering from the owning client's live logical viewport, exposed by `Game.ScreenSize`; docking and anchoring remain project policy. `_rtMain`/`GetScreenSize()` and the GUI viewport must follow that logical size. Immutable `View.ScreenWidth`/`View.ScreenHeight` startup defaults are not live layout coordinates.

Actual logical screen-size changes instantly recenter local-map viewports on the chosen critter in standalone, fullscreen and virtual clients. `MapView` must use logical client size, not OS/backbuffer pixels; final target blitting owns fullscreen scaling.

## Effects and shader data

[Effect Format](../../how-to/content/effect-format.md) and the generated [effect-format reference](../../reference/effect-format/index.md) own `.fofx` sections, pass/render state, vertex inputs, resources, descriptors, baked artifacts, path-cache identity, script-value lifetime and authoring validation. This page owns frontend/render-pipeline participation.

`RenderEffect` owns standard buffers used by render paths:

- projection/main texture data;
- transparent egg parameters;
- sprite border parameters;
- time/random/script values;
- camera/model/model-texture/model-animation data.

`EffectManager` (`Source/Client/EffectManager.h`) loads minimal/default effects, resolves script selections, writes script-value buffers and updates each frame. Scripts write one `ScriptValueBuf` float through `Game.SetEffectScriptValue(...)`, or a contiguous range through `Game.SetEffectScriptValues(effectType, effectSubtype, valueStartIndex, values, valuesOffset = 0, valuesCount = -1)` to avoid repeated parameter-block native calls. Both validate the selected effect, require a `ScriptValueBuf` declaration and enforce `EFFECT_SCRIPT_VALUES` bounds.

**Shader time is session-relative and wrapped.** `TimeBuf` (`FrameTime.x` / `GameTime.x`, seconds) rebases to the first rendered frame and wraps at 8192 s in `EffectManager::PerFrameEffectUpdate`. It is periodic animation phase, not an absolute clock. Raw steady time counts seconds since boot; embedded clients can reach 10^5–10^6 s, where fp32 `fract()`/hash/`sin` steps and granularity exceeds frame delta (`sin(t * 76)` breaks within a day). Exact wrapping keeps granularity below 1 ms for any session, costing one phase pop per ~2.3h; consumers must confine this to noisy/ambient math. Still wrap hash-lattice time locally (`mod(p, period)` fog noise), and treat script `ScriptValueBuf` accumulators likewise: they quantize/freeze once ulp exceeds tick increment.

When adding an effect feature, document whether the change belongs in:

- effect config parsing in `Rendering.cpp`;
- backend shader loading/drawing in the affected OpenGL, Direct3D, Vulkan, or
  SDL_GPU implementation;
- client effect selection/update code in `EffectManager`;
- map/client draw sequencing in `MapView` or `SpriteManager`.

### Minimal-profile base effects

Engine base effects live in `Resources/Core/Effects/`, loaded as draw-slot defaults by `LOAD_DEFAULT_EFFECT` in `Source/Client/EffectManager.cpp`. Bootstrap `Resources/Embedded/Effects/` effects compile into binaries for rendering before external packs mount. Every `.fofx` starts with a `#` comment header describing purpose, slot and mechanism.

Base shaders support the optional Direct3D feature level 9.3 profile: no `gl_FragCoord`/position-semantic reads, derivatives (`dFdx`/`dFdy`/`fwidth`), texture-size queries or dynamic array/vector indexing. Bakers emit GLSL 330, GLSL ES 300, Metal and HLSL Shader Model 4.0, compiling HLSL to `-dxbc`; opt-in 9.3 adds `Aon9` for non-model effects. Engine bases stay minimal, per `Profile: minimal` headers. Normal Direct3D still requires feature level 10.0 or newer.

Default slot → effect mapping (`Source/Client/EffectManager.cpp`): `Font`/`Iface`/`Generic`/`Critter`/`Rain` → `2D_Default`; `Roof`/`Tile`/`Flat` → `2D_NoDepth`; `Primitive` → `Primitive_Default`; `Light` → `Primitive_Light`; `Fog` → `Primitive_Fog`; `FlushPrimitive`/`FlushMap`/`FlushLight`/`FlushFog`/`FlushRenderTarget` → the matching `Flush_*`; `SkinnedModel` → `3D_Skinned`; `ImGui` → the `ImGuiDefaultEffect` setting (`ImGui_Default`). `2D_WithoutEgg`, `3D_NormalMapping`, `Flush_Map_BlackWhite`, `Font_Default`, `Interface_Default` and the `Particles_*` set are available effects selected per-draw / per-mesh / by the particle system rather than fixed slot defaults. `ModelShadow_Blur` has no script slot: the model sprite factory alone draws it for a blurred model shadow.

`FlushMap` turns the intermediate map target into a completed viewport layer. Its RGB is already alpha-composited: never multiply it by target alpha or carry that coverage into the completed frame. `Flush_Map` and optional `Flush_Map_BlackWhite` write opaque alpha (`1.0`); project `FlushMap` overrides must preserve this. Generic `FlushRenderTarget` still preserves RGBA for authored model, particle, GUI and other offscreen alpha.

A render target drawn with ordinary alpha blending keeps blending residue in its alpha channel, not coverage: each translucent layer lowers it. The server host presents every embedded client frame as an ImGui image drawn without blending (`RenderEffect::DisableBlending`, the same flag the client uses to present its own frame), so the window shows the same picture as the client frame instead of one darkened by that residue. Other ImGui output keeps normal blending, because there alpha is real transparency. The host brackets such images with `ImGuiExt::BeginOpaqueTextures` / `EndOpaqueTextures`, and the draw loop turns blending off for the commands between the markers.

An **embedding project that targets richer hardware** keeps its own advanced-profile copies in a resource pack that bakes *after* `Core`/`Embedded` under the same resource name, so the project copy shadows the engine base at runtime while the engine keeps the minimal fallback. The richer copy is free to use `gl_FragCoord`, derivatives, per-fragment lighting, and similar; the engine base is not.

## Per-effect depth state and the shared map depth buffer

Effects carry per-pass depth state parsed from the `.fofx` `[Effect]` block:

- `DepthWrite` (default `True`) → `RenderEffect::_depthWrite[pass]` (depth write mask).
- `DepthFunc` (default `Always`) → `RenderEffect::_depthFunc[pass]` (`DepthFuncType`: `Always`/`Never`/`Less`/`LessEqual`/`Equal`/`GreaterEqual`/`Greater`/`NotEqual`). `Rendering-OpenGL.cpp` and `Rendering-Direct3D.cpp` translate it (`ConvertDepthFunc`), and backends diverge in NDC-Z (`[-1,1]` GL/GL-ES vs `[0,1]` D3D), so depth-dependent effects must be validated on both.
- `DepthVariants` (default `False`) → `RenderEffect::_depthVariants`. Opting in lets a **single draw** choose a depth state other than the declared one through `RenderEffect::DepthVariant` (`DepthVariantType`: `FromEffect`/`TestWrite`/`TestNoWrite`/`NoTestWrite`/`NoTestNoWrite`, where `Test` reuses the effect's own `DepthFunc` and `NoTest` replaces it with `Always`). Transparent geometry can carry per-item depth intent orthogonal to the shader — a particle system stores depth-test and depth-write flags per emitter node — and separate effect files would multiply with every other shader feature.

  Resolved state uses a **slot** (`ResolveDepthVariantSlot`, `EFFECT_DEPTH_VARIANTS` = 4) for prebuilt objects: `Rendering-Direct3D.cpp` creates `ID3D11DepthStencilState` per used slot, `Rendering-Vulkan.cpp` a pipeline per `(pass, primitive, blend, slot)`, `Rendering-SDLGpu.cpp` includes slot in its lazy cache key, and `Rendering-OpenGL.cpp` applies resolved state. Unbuilt resolved slots throw, preventing silent depth disable in Direct3D, stale Vulkan pipelines or OpenGL divergence. Resolved-state identity lets effects without declared variants accept equivalent requested states matching their own built slot. `RenderEffect::CanBatch` compares `DepthVariant`, keeping differently resolved draws separate.

## The scene background snapshot

Refraction cannot read its current draw target. `SpriteManager::AcquireSceneBackground()` copies it into a target-sized render target and returns the texture. Copying is lazy, at most once per direct-draw replay: `DrawSprites` invalidates before replay; only requesting draws copy, so non-refracting frames pay nothing. The opaque blit supplies background colours without another blend.

Effects sample the copy through `RenderEffect::BackgroundTex`, beside `MainTex`/`IndoorMaskTex`, with identical binding across all four backends and shader name `BackgroundTex`. Snapshot orientation matches its source target; shaders flip screen-space lookup for flipped targets instead of reorienting the copy.

`ParticleRuntimeServices::SceneBackgroundProvider` is pulled when a draw needs it, never pushed into every `Setup`. `Unavailable` means no refractable scene, such as an ordinary offscreen atlas; runtimes fail closed rather than sample empty targets.

Model-attached particle runtimes get no provider: a model and its particles draw into its atlas frame, which has no scene behind it, so a distortion attachment retires there instead of refracting an empty target.

## Per-draw face culling

Culling belongs to the draw: callers set `RenderEffect::CullMode` (`CullModeType`: `None`/`Back`/`Front`, zero-initialized `None`). `RenderEffect::CanBatch` separates differing modes. Model assembly keeps intact meshes (`Back`) and meshes opened by cuts (`None`) in separate batches; per-emitter formats such as Effekseer (`Front`, `Back`, `Double`) map their modes per draw.

Prebuilt rasterizers need each drawable mode, enabled by `CullVariants = True` in `[Effect]`: `Rendering-Direct3D.cpp` creates `ID3D11RasterizerState` per mode, `Rendering-Vulkan.cpp` a pipeline per `(pass, primitive, blend, depth slot, cull mode)`, `Rendering-SDLGpu.cpp` includes mode in its lazy cache key, and `Rendering-OpenGL.cpp` calls `glCullFace`. Central `RenderEffect::ResolveCullMode()` throws for unbuilt modes instead of dropping Vulkan draws or choosing different Direct3D state. Every backend uses counter-clockwise front faces.

Both render paths use `MapSprite::GetMapRootProjection`, including `DepthOffset`;
see [particle integration](../../how-to/content/particle-format.md#integration).

The map render target (`MapView::_rtMap`) is created `with_depth`, giving the world one shared depth buffer. `EffectUsage::QuadSprite` and `EffectUsage::Model` effects participate in it (depth state is a hardware no-op on targets without a depth attachment — UI, light, flush-to-screen):

- Scene depth is measured from the view's top map pixel row (`MapView::GetMapDepthOriginY()`): `GeometryHelper::GetHexMapDepth` gives a sprite's depth relative to that row, with the row difference taken in integers, and direct-draw particles anchor at the same relative depth. `MapView::DrawMap` sizes the ortho depth range per frame from the view height plus an atlas page of rows, `Render.MapMaxElevation` and a fixed margin, so a continent-sized map keeps the depth precision of a small one; absolute depths of millions would round away the sub-unit layer bias and let particles z-fight against walls far from the map origin.
- Screen-space quads (GUI, fonts, render-target blits, and non-map sprite effects) initialize `Vertex2D::PosZ` to `0.0f`; map sprites may start from the same atlas data, but `SpriteManager` overwrites their Z before flushing them into `_rtMap`.
- Standing map sprites (`Item`/`Critter`) **write** the shared depth buffer but do **not** test it (`DepthFunc = Always` in `2D_Default.fofx` / `2D_WithoutEgg.fofx`): the write is what lets direct-draw particles occlude against sprites, while sprite-vs-sprite occlusion is decided purely by the painter order. That is exact rather than approximate, because every standing sprite's depth plane shares one gradient (`ProjectMapYToVerticalDepth`): parallel planes never intersect, so "which sprite is in front" is a whole-sprite fact, and ordering by the anchor depth reproduces a per-pixel `LessEqual` result pixel for pixel — without the interpolation noise that made *coincident* planes (hexes on the same screen row) flip the winner per pixel row and show up as horizontal z-fighting stripes on far rows of large maps. This is why `MapSpriteList::MakeDrawOrderPos` sorts standing sprites by `GeometryHelper::GetHexScreenRow` (the row of `GetHexPos().y`, i.e. the equivalence class of equal ground depth — hexes related by +2X/−1Y) instead of the hex row: the hex row disagrees with depth order (e.g. `hy−1, hx+4` is nearer yet sorts earlier) and would make the painter order wrong for overlapping large scenery. Pinned by `Source/Tests/Test_Geometry.cpp` (`GetHexScreenRow`). The trade-off is that a *flat* depth-writing layer no longer clips a standing sprite per pixel (their planes do intersect), so a flattened critter or dynamic flat item is cut into [ground bands](#ground-bands-of-flattened-sprites), each sorted with the standing sprites of its own ground row. Their per-vertex depth is the vertical-billboard proxy (`GeometryHelper::GetHexMapDepth`, anchored on the sprite root and relative to the current view origin). **The depth/sort anchor is the object's LOGICAL root, not the bitmap bottom-center.** For an item the proto `Offset` is the bottom-center→root vector (a tree's trunk): it still positions the bitmap through `MapSprite::_pSprOffset` (so the visual, lighting and `MeasureMapBorders` are unchanged), but it is *also* kept as a separate static root offset (`HexView::_rootOffset` → `MapSprite::_pRootOffset`) that the depth proxy subtracts — in `GetMapRootOffset()` for the anchor depth and from `scene_pos_y` for the per-vertex reference — so a tall sprite anchors on its trunk instead of `Offset` pixels below it. Without this, the tree's depth anchored at the bitmap bottom (too far south/near) and it wrongly occluded a critter standing in front of it. Critters carry no proto `Offset` (their root comes from the sprite anchor), so their `_rootOffset` is zero. They are the **only** map sprite layer that participates in the depth buffer; every flat/background layer (floor tiles, roofs, flat ground overlays) is painter-only and depth-inert — neither writes nor tests (see below). `MapSprite` receives critter/item `Elevation`; positive elevation shifts the sprite upward in screen Y and increases the same world-Z depth. `MapSprite::HexOffset` plus runtime sprite/tweak offsets are projected along the ground plane before depth is computed, so sub-hex movement changes both screen position and 3D depth continuously; viewport-only `field.Offset` is not part of world depth. The intrinsic `Sprite::Offset` is different: it defines which pixel inside the atlas quad is the logical root on the ground, so vertical depth and direct-to-scene anchors use that root instead of assuming the bitmap's lower center. Floor tile layers (`DrawOrderType::Tile..Tile4`) and flat ground overlays (`FlatItemPreLight`/`HexGrid` pre-light, and `FlatCritter`/`FlatItemAfterLight` post-light — the layers below `NormalBegin`, which map critters and dynamic items no longer use; script `MapSpriteHolder` sprites still can) are upright background sprites: they keep their atlas-provided screen-space XY/UV and **never touch the shared depth buffer**. Entity sprites choose the no-depth effect at the entity level: tiles and roofs resolve `Effects.Tile` / `Effects.Roof`; flat items resolve `Effects.Flat` (`ItemHexView::Init`, by `GetDrawFlatten()`) — all three → `2D_NoDepth.fofx`. Script-created `MapSpriteHolder` sprites have no entity-level effect handle, so `MapView` supplies the pass default effect to `SpriteManager::DrawSprites` from the draw-order segment before batching: `Tile..PreLight` → `Effects.Tile`, `AfterLight..FlatEnd` → `Effects.Flat`, `Roof..RoofParticles` → `Effects.Roof`, and normal layers → `Effects.Generic`. Item draw order is decided by `GetDrawFlatten()`, never by `IsScenery`/`IsWall`: upright → `Item` (the default), flat → `FlatItemPreLight` if `GetStatic()` (drawn pre-light) else `GroundItem`, which `MapView::DrawHexItem` draws as ground bands. The former `Scenery`/`Item` (and `FlatScenery`/`FlatItem`) layers were merged, so upright items on one hex no longer force scenery behind items by class — they draw in **add order** (the `MapSprite::_globalPos` tiebreaker once `_drawOrderPos` ties on the merged layer + hex). (Critters with project-selected `DrawFlatten` keep `Effects.Critter` and still write depth, but since standing sprites no longer depth-test, a corpse cannot clip a standing sprite — each of its ground bands is ordered by draw order.) All of these (`DepthWrite = False` + `DepthFunc = Always`) are drawn before the standing sprites and fully painter-sorted, so they cannot z-fight (coplanar layers), seam (abutting sprites), or clip a standing sprite's feet — they need no per-vertex depth, no ground-plane projection, and no per-layer bias. Standing sprite layers (`Item`, `Critter`) keep atlas XY/UV but write per-vertex `PosZ` from relative anchor depth and screen-row offset, so they behave like vertical planes standing on their ground anchor; they carry no draw-order depth bias, because one would pull the vertical plane toward the camera and move the particle-occlusion line off the logical root point. The only remaining depth-bias user is the direct-draw path (particles replayed at the end of each sprite pass): `SpriteManager` adds the small `MAP_LAYER_DEPTH_BIAS` separation to its view-relative depth, keeping it below the subpixel snapping threshold (see *Direct-to-scene sprites*). Both `Core` and `Embedded` `2D_Default.fofx` must project the full `InPosition.xyz`; if an override flattens to `InPosition.xy, 0.0`, particles have no useful scene depth to test against. `2D_Default.fofx` and `2D_WithoutEgg.fofx` discard fragments whose final alpha is at or below `1/255` (after egg alpha), so fully transparent sprite texels do not populate the depth buffer and clip in-scene particles behind the empty parts of the atlas quad.
- Within one standing screen row, `MapSpriteList::MakeDrawOrderPos` sorts by
  `[group 6][primary row 24][layer 4][sub-layer 8][hex X 22]`. Layer precedes
  sub-layer and X: critters paint in front of every upright item in their
  screen row; within the item layer, lower-sub-layer walls paint first.
  Nearer rows still win, and insertion order breaks an otherwise equal key.
  `Item.DrawOrderSubLayer` is mutable and publicly synchronized; a client
  property update refreshes the item's map sprites so their sort keys change
  without reloading the map.
- A flat sprite has no ground depth, so below `NormalBegin` the key is `[group 6][sub-layer 8][gap 4][hex Y 24][hex X 22]`: the sub-layer is a paint layer that outranks the row, and rows and X only order sprites of one sub-layer. A map marker that must cover other flat decals (an exit strip over snow drifts) carries a higher `Item.DrawOrderSubLayer` instead of relying on where its hex lies. Pinned by `Test_MapSprite.cpp`.
- A ground band (`GroundCritter`, `GroundItem`) sorts in the standing group
  by the screen row it covers: after every sprite of farther rows and before
  the upright items and critters of its own row, and a `GroundItem` band after
  the `GroundCritter` band of the same row, so loot lies over a corpse. Same-row
  door flaps and frames still follow sub-layer before X within the item layer.
  `Test_MapSprite.cpp` pins these cases; visual acceptance must still check the
  actual scene.
- Roof tiles (`IsRoofTile`) are ordinary floor tiles given a fixed positive `Elevation` (`Geometry.MapRoofElevation`): the projection raises their screen position onto the building's wall tops (the engine still auto-hides the roof group whose `RoofNum` the camera is inside). A roof is just a tile lifted in screen Y — the flat tile/roof sub-hex XY anchor now lives on the `BaseTile` prototype's `Offset`, not on the former per-side `Geometry.MapTileOffs*`/`MapRoofOffs*` settings (removed); the roof-particle and mapper tile-preview paths read the same `Elevation` instead of the old 2D roof offset. The **roof draw-order range (`Roof..Last`) is rendered as a separate trailing pass** (`MapView::DrawSpritesWithFog` splits at `below_roof = Roof-1` and draws `[Roof..Last]` last, via `DrawFoggedSpriteRange`): everything below it — including the in-scene particles each sprite pass replays at its end — is drawn first. Like floor tiles, roofs do not touch the depth buffer (`Effects.Roof` → `2D_NoDepth.fofx`, `DepthWrite = False` + `DepthFunc = Always`): being drawn last and never depth-tested, the roof layer always paints on top of the building regardless of the scene depth buffer, and being depth-write-free it never clips anything drawn after it.
- Particle effects (`Particles_*.fofx`) declare `DepthFunc = LessEqual` + `DepthWrite = False`: tested against scene depth so they are occluded by closer geometry, without occluding each other. The colour variants (`Particles_Color*.fofx`) additionally declare `DepthVariants = True`, because a particle runtime whose format stores depth-test/depth-write per emitter node selects the matching variant per draw. All colour and distortion `*Atlas` fragments discard final alpha at or below `1/255`, so a node that opts into depth writing cannot turn transparent or filter-fringe atlas texels into invisible occluders. They also read `ParticleSamplingBuf`, whose `.x` snaps the sampled coordinate to the texel centre: filtering is a per-atlas property here (`Render.AtlasLinearFiltration` applies to every atlas) but a per-node one in particle formats, and a bilinear fetch at a texel centre returns exactly that texel, so a node can get true point sampling from a linearly filtered atlas without a second atlas. The `*Atlas` variants additionally read `SpriteBorderBuf` and address the whole coordinate inside that atlas sub-rectangle, tiling or clamping as `ParticleSamplingBuf.y` says: neither a hardware wrap mode nor hardware clamping can serve a shared atlas, because both would reach into neighbouring entries. A runtime whose format supplies raw per-node coordinates therefore draws through the `*Atlas` variants exclusively; the non-atlas variants are for SPARK, which supplies final atlas coordinates and explicitly binds the neutral sampling buffer before every draw.
- Model effects (`3D_*.fofx`) use `DepthFunc = LessEqual` + `DepthWrite = True` inside the model's scratch frame, where the mesh occludes itself; on the map the model is the atlas quad of a standing sprite.
- `OnRenderMap_AfterSpritesAndFog` fires after the sprite/fog pass and before the map target flush. Scripts needing entity debug markers should iterate visible `Item`/`Critter` objects, combine `Map.GetHexMapPos(entity.Hex)`, `entity.GetSpriteOffset()`, and `entity.Elevation`, then subtract the event draw-area origin; selection and filtering stay in scripts without depending on transient sprite instances.
- **Entity contours/outlines are script-driven, not native.** There is no engine contour pass; an embedding-project script (Last Frontier: `ContourPipeline.fos`, compiled for `CLIENT` and `MAPPER`) caches entities whose `Contour` colour property is non-zero and, on `OnRenderMap_AfterSprites`, draws each via `Map.DrawEntitySprite(entity, contourEffectSubtype, colour, padding)` (a dilated silhouette, then the sprite on top so only the rim shows). The mapper's selection outline uses the same path by setting the selected entity's `Contour` property (registered for the mapper because `Client` registration includes that target), not a native call.

The ordinary map pass skips a sprite whose current alpha is zero, while `Map.DrawEntitySprite` can still draw that sprite with an independent effect and color. Explicitly hidden sprites remain hidden in both paths. Alpha changes therefore do not leave a recreated sprite permanently hidden.

## Direct-to-scene sprites

`Sprite` may override `IsDirectDraw()` for shared-depth geometry in the current scene target rather than atlas-quad batching. Interleaving its own shader would split every surrounding batch. Instead `SpriteManager::DrawSprites` collects these sprites, then replays one `Sprite::DrawInScene(scene_pos, depth)` pass (`const`, like `FillData`) after flushing. Opaque sprites write depth (`DepthFunc = Always`, `DepthWrite = True`); direct transparents only test (`LessEqual`, `DepthWrite = False`). Anchors use projected `hex + HexOffset + SpriteOffset/TweakOffset + Elevation`, exclude viewport-only `field.Offset`, and retain one anchor-bias step rather than late draw order; otherwise `DrawOrderType::Particles` would appear depth-closer than critters/scenery before geometry is considered.

`ParticleSprite` supports **two render types**, chosen per particle system by the `SparkQuadRenderer` `draw in scene` `.spark` attribute (`ATTRIBUTE_TYPE_BOOL`, default false, alongside `draw size`):

- **Atlas type** (default, `draw in scene` absent/false): `Update()` advances simulation independently, then refreshes the offscreen atlas (`ParticleSpriteFactory::DrawParticleToAtlas`) at the configured animation cadence; the sprite is drawn as a flat batched quad and `IsDirectDraw()==false`.
- **Scene type** (`draw in scene = true`): `IsDirectDraw()==true`; `Update()` advances simulation even offscreen, and `DrawInScene` refreshes the scene transform without advancing frame time before rendering directly into `_rtMap` through the map view-proj. Particles keep their lifetime offscreen and depth-sort against scene geometry instead of being baked to a flat sprite.

`ParticleSprite::Play()` respawns backend-neutral `ParticleSystem` before updating. It delegates through `ParticleRuntimeSystem`; render-facing code has no SPARK/Effekseer dispatch or unnamed fallback. One-shot SPARK can replay after `Game.PlaySprite(...)` or `AnimFree`/`AnimLoad` cache reuse.

Initial loading and switching from atlas to scene mode establish identity World
before simulation. `DrawInScene` later supplies the map projection, so nodes
that retain their birth placement cannot inherit atlas-frame translation.
Atlas mode keeps the orthographic transform from `ComputeSpriteFrame`.

Live render bounds and rebasing of already emitted particles are backend capabilities behind the same facade. Both backends report live bounds from their baked extent (SPARK through the `.spk` `bounds` attribute, Effekseer through the `.efk` bounds trailer). Rebasing of already emitted particles is SPARK-only, because it emits in world space; Effekseer composes instance transforms with the effect root matrix, so it treats rebasing as a no-op and needs none.

Seeded respawn is deterministic per instance in both bundled runtimes. Effekseer seeds its manager handle. Each `SparkParticleRuntimeBackend` owns an `SPKContext` with IO registry, default zone and ambient generator; loaded graphs bind it before attribute import. Each `SparkParticleRuntimeSystem` keeps its generator state, temporarily binding it for cloning, prewarm and updates. Interleaved effects or separate engines cannot perturb seeded sequences.

`SparkExtension.h` exposes only facade, forward declarations and plain renderer-data helpers. SPARK headers, `SparkQuadRenderer` and its buffer adapter stay private to `SparkExtension.cpp`; Mapper/baker inspect data helpers rather than concrete renderer types.

`ParticleSystem::SetScale()` updates cached neutral setup, reapplies it with zero-delta transform refresh and forces atlas redraw without respawn or elapsed-time reset. All enabled runtimes, atlas and direct-scene sprites share this contract.

Core-only Effekseer uses the same sprite/direct-scene paths. Its renderer interfaces supply evaluated-data callbacks, not graphics backends: FOnline copies values, builds its `RenderDrawBuffer`, selects `RenderEffect` and submits normally. Mapper/game previews share this route without Effekseer Direct3D/OpenGL/Vulkan/SDL GPU code.

Collectors fail closed on malformed topology, enforcing the fixed supported-instance hard limit and exact `BeginRendering` count (`BeginRenderingGroup` for strip geometry per group, not node). Later `Rendering` cannot exceed it; indexed stitching requires strip chain order. Rings copy evaluated outer/center/inner shape/colours, preserve upstream eight-vertex/twelve-index topology, angular fades and Z-sort, splitting at 64,000 vertices for 16-bit indices. Both collectors stably Z-sort index permutations then materialize reordered instances, never sorting snapshots in place: `alignas(16)` SIMD members make `std::stable_sort` instantiate rejected extended-alignment `std::aligned_storage`. Stable permutation preserves deterministic order.

**Distortion nodes** displace background sampling with red/green texture channels in the particle's own plane, retaining alpha to mask refraction. Rotated/free particles require tangent/bitangent per vertex; screen axes would rotate refraction incorrectly. These draws use model layout rather than widening 2D vertices. Reserved `ParticleSamplingBuf` channels carry intensity/background orientation. Only sprites refract; other families reject this material at load, preventing accepted effects that later vanish.

**Model nodes** draw meshes per instance. `.efkmodel` loads through `Effekseer::ModelLoader`, whose vendored parser trusts byte counts/face indices. Engine first validates the whole payload and budgets (64 MiB, 4096 frames, 64000 vertices, 21333 faces per frame); only then does core parsing proceed. Instance transforms fold into world-space vertices like other families, retaining common draw-buffer/atlas/batching paths. `CullMode` carries node culling; instance time modulo frame count selects animated mesh frames.

**Ribbon/Track strips** differ only in cross-section production and share a builder: per-instance width triples (left/centre/right, with colours) become two quad strips sharing the centre line, with stretched chain UVs, resolved colour texture, atlas flags and Ring-budget chunks. Ribbon transforms both authored edge offsets through instance matrices, or spreads them around the emitter up axis for camera-facing viewpoint dependence. Track centres sections per instance across travel direction, averaged at interior joints to avoid kinks, interpolating head/tail width/colour toward the middle. Spline smoothing, tiled strip UVs, trail smoothing, view offset, left-handed strips, non-Default track materials and Z-sorting (which reorders stitched instances) are rejected before vertices. Ribbon `Positions[2]`/`[3]` are spline-only and arrive uninitialized; never validate them.

`Source/Tests/Test_EffekseerParticleRuntime.cpp` provides cooked callback-to-buffer fixtures without stock graphics backends. Legacy tests cover fixed-seed determinism, repeated fixed steps, multi-instance topology, quad/index order and atlas UVs. A project-authored Effekseer 1.80.5 fixture checks cooked `None`/`NormalOrder`/`ReverseOrder` Sprite Z-sort reaches callbacks with expected depth. SKFE/1810 TestData checks deterministic Ring topology/radii/UV/index order, all three Z-sort modes and 64,000-vertex chunks preventing 16-bit overflow. Project-compiled strips supply several live group instances, pinning two quads per segment, shared centre, continuity, stretched UVs, width and viewpoint orientation.

Adapters accept one Default-material colour texture, optionally omitted for renderer-owned white pixels matching Effekseer vertex colour. `Clamp`/`Repeat` resolve against published atlas sub-rectangles for any UV; only `Mirror` is rejected. Linear/Nearest requests need not match atlases: `Nearest` on linear atlases snaps each draw to texel centres. Non-zero intensity with Default-material distortion disabled is dormant/ignored; active distortion still fails the capability gate.

Effekseer sprites always use scene rendering. Prewarm waits for first `DrawInScene` after `Setup` supplies current map transform; `ParticleSprite::Update()` never advances while pending. Effekseer then advances exactly one second and resets wall-clock origin, avoiding another offscreen-time advance. `RefreshRenderTransform()` only refreshes at zero delta, never taking scheduled simulation's forced first-tick path.

`SparkQuadRenderer::GetDrawInScene()` → `ParticleSystem::GetDrawInScene()` → `ParticleSpriteFactory::LoadSprite` carries the flag. Model-bone particles (`ModelInstance::RunParticle`) follow a separate path and ignore it.

Map models always take the cached atlas-sprite path: `ModelSprite::Update()` poses the model, refreshes its atlas frame at the animation cadence, and the sprite batch draws the frame like any standing sprite. The frame can therefore be cut into [body strips](#strips-of-multihex-critters) and [ground bands](#ground-bands-of-flattened-sprites) like a bitmap. Model-bone SPARK and Effekseer particles draw into the same frame with the projection of the root frame. The former `Render.ModelDirectDraw` setting, which drew visible map models straight into the scene, is retired: a configuration that still names it fails while the settings load, instead of keeping it as an unused custom setting.

`ModelInstance::GetBonePos` returns a logical pixel offset relative to the model
sprite origin of the current atlas pose. `Critter.GetBonePos` adds the critter sprite
offset through the same native route. A missing bone or a non-finite posed position
returns no offset.

`Critter.GetBonePosWithOffset(boneName, moveX, moveY, moveZ, boneOffset)`
projects a point in that bone's local coordinates through the complete current
bone transform before the same sprite conversion. The offset uses the model's
authored units and axes, including its descriptor transforms; it is not a pixel
offset or a map position. Use this for a rigid mesh that has no dedicated socket,
and prefer an existing authored socket where one is available. Missing bones,
non-finite inputs and positions outside the representable pixel range return
`false` and leave `boneOffset` at the critter sprite offset. Zero local offset
matches `GetBonePos`. Pose the model before querying either method.

Effekseer attachments use the complete bone pose without applying the legacy
look-direction hint again. Their frame includes live world-space trails and
previous particle scales through CPU renderer probes; these bounds queries do
not draw GPU packets or capture a distortion background. Atlas-origin rebases
translate old particles once and compensate the emitter root before its paired
absolute setup and zero-time refresh. See the [particle runtime contract](../../how-to/content/particle-format.md#runtime-contract).

Cached model-sprite frames use the resolved logical cap: the minimum of
`Render.ModelSpriteMaxTextureWidth` / `Height` and the current machine's
`AppRender::MAX_ATLAS_WIDTH` / `HEIGHT`, divided by `FRAME_SCALE` because the
ordinary physical scratch texture is 2x. The 4x one serves only frames of at most
half this cap in each dimension. Dynamic model-bone
particle bounds above this budget are treated as unavailable: the established
model frame remains valid and only runaway outlying geometry is clipped. This
prevents malformed or long-lived particle motion from requesting unbounded
CPU/GPU allocations in headless and rendered paths.

**World scale.** `Render.ModelProjFactor` is pixels per 3D world unit for 3D models and in-scene particles. Default `40.0` may be consistently overridden for both. **1 world unit = 1 hex = 1 m** remains the authoring metric; the pixel factor need not equal `MAP_HEX_WIDTH`. Radius N units therefore spans N ground hexes, matching 3D models authored to the same scale. [Particle Format And Runtime](../../how-to/content/particle-format.md#runtime-contract) owns the full neutral route.

## Embedding-project practices

Current embedding projects illustrate composition; their settings, effect names, scripts and acceptance remain project-owned:

1. Keep every `Render.Force*` selector false in shipping. Use narrow backend sub-configs or launch recipes for diagnosis and cross-backend acceptance, with exactly one force selector per recipe.
2. Do not copy an older project's render block. Start from settings generated for the pinned Engine revision, then review each override. Backend selectors and model/layout settings have changed; an old `.fomain` is migration evidence, not a template.
3. Put richer project-owned shaders in a resource pack ordered after Engine `Core`/`Embedded`. Shadow the same resource name only when intentionally replacing a minimal base effect, preserving alpha, depth, descriptor, and uniform contracts. These are advanced-profile overrides, not Engine-fallback changes.
4. Treat `Render.ModelProjFactor` as one project-wide authoring decision shared by models and in-scene particles. Changing it is a visible content-scale migration; validate representative creatures, attachments, effects, hit areas, and map occlusion together.
5. Keep logical resolution policy, settings choices, effect slots, offscreen composition, contours, and accessibility/visual acceptance in project docs and tests. The Engine supplies mechanics but cannot certify a game's UI or art direction.
6. Qualify every renderer/driver a release claims. A clean default-backend scene does not prove Vulkan, SDL_GPU, WebGL, or a specific SDL_GPU driver; record selector, driver, platform, scene, logs, and screenshot or interaction evidence.

## Platform packages and BuildTools relationship

`BuildTools/cmake/stages/Packages.cmake` generates package targets. Platform workflows choose packaged app/runtime artifacts; backend availability still depends on configured source, compile definitions, dependencies and platform toolchains.

Keep these boundaries clear:

- frontend source defines what the engine can do;
- CMake/BuildTools decide which apps/backends/platform packages are built;
- embedding-project presets choose concrete configurations;
- platform docs explain how to debug the resulting package.

Do not document one embedding project's generated target names as universal engine target names.

## Frontend/rendering validation tests

`Source/Tests/Test_Rendering.cpp` is the minimal local GPU-free surface: `NullRenderer` covers texture read/write/clear, draw-buffer upload/effect draw and unbuilt-depth rejection. `Test_TextureAtlas.cpp` owns packing/dump geometry; `Test_Geometry.cpp` owns matrix/depth projection. Model/image/particle suites own their runtime paths.

`NullRenderer` readback sections check row layout, request-time snapshot, bounds and exactly-once transfer. `Test_ClientEngine.cpp`'s `ModelSpriteHitTestReadsItsMaskFromTheAtlas` covers CPU-mask reuse/redraw refresh, requires `FO_ENABLE_3D` and executes with either scripting backend. Neither proves fence timing or visible GPU picking.

Native tests prove backend-neutral invariants; GPU implementations need separate visible, target-specific acceptance for every affected backend: Null/headless, OpenGL/WebGL, Direct3D, Vulkan, SDL_GPU. Unimplemented direct Metal cannot supply acceptance evidence.

## Resource ownership

`ResourceManager` owns factory registration, extension dispatch, copyable templates, failed-path memoization, invalidation and retries. `SpriteManager` owns rendering, atlases, batching and live updates; `FileSystem` owns mounts/raw reads. Factories retain textures borrowed by model/particle render callbacks; lifetimes are unchanged and no shared texture cache is added.

Construct `SpriteManager`, `ResourceManager`, then `CritterFramesCache` and `FontManager`; destroy in reverse. Factories receive both sprite/resource managers. ResourceManager subscribes to begin-scene at the former factory-update position before live sprite updates, and to low-memory cleanup. Both callbacks detach before caches/factories die; `ClientEngine::Shutdown` also detaches them.

`CritterFramesCache` caches project-resolved directional sheets/animation tags. `MapperEngine` owns mutable critter previews. Neither selects project filenames, animation IDs or frame-splice rules.

### Single-angle sprite loading

A baked sprite with geometry stores one direction per authored angle.
`ResourceManager` receives the engine metadata at construction, and
`LoadSprite(path, atlas, dir)` looks up the baked
[sprite geometry](../content-pipeline/baking.md#sprite-geometry-index) of the
path, resolves `dir` to an angle (the nearest one, a tie going to the smaller
angle) and asks `DefaultSpriteFactory::LoadSpriteDirection` for that direction
only. The container is still validated as a whole, but the pixels of the other
directions are neither copied nor uploaded to an atlas. A path with geometry must
be served by `DefaultSpriteFactory`; otherwise `LoadSprite` throws. A path without
geometry, the picture of an item built as one prototype per facing, loads as one
whole sprite; that is a complete route of its own
([Choose How to Build Map Items](../content-pipeline/choosing-item-presentation.md)).

The copyable-sprite cache is keyed by path, atlas type and direction index, with
`-1` for a whole sprite, so the angles of one resource are cached and copied
independently and invalidating a path drops all of them. The plain overload
without a direction loads for `mdir {}`, which selects the angle nearest to 0.
Map items load with their `Dir` and reload when `PicMap` changes. The updater
has no metadata and always loads whole sprites.

The ScreenShift of the angle moves only the sprite offset: `ItemHexView` adds it
to the drawn offset while the root offset used for depth sorting stays on the
logical root of the object. A move animation starts without the shift and the
offset is refreshed when the move ends, so the item stops exactly where a fresh
one on the target hex would be.

A script preview of such a picture loads it with `Game.LoadMapSprite(picMap, dir)`.
It loads the angle that serves `dir` through the same resolution rule as an item,
and `ClientEngine::AnimGetScreenShift` returns the ScreenShift of that angle for
the handle. `Map.DrawMapSprite` adds it to the offset of the map sprite it
creates, so a ghost drawn at a hex with the `Offset` of the item lines up with the
item, which gets the same sum from `ItemHexView`. The shift stays beside the
handle instead of inside the sprite because every handle of an angle copies one
cached sprite, and the draw offset is where an item applies it. Only
`Map.DrawMapSprite` applies the shift: screen-space draws (`Game.DrawSprite`,
`DrawSpritePattern`, ImGui image draws) draw the sprite unshifted. Loads without a
direction and pictures without geometry carry no shift. Freed handles are reused
by name, atlas and angle index, so a handle of one angle is never handed out for
another.

### Strips of items with sprite geometry

A standing item whose `PicMap` has baked
[sprite geometry](../content-pipeline/baking.md#sprite-geometry-index) is drawn
as vertical strips of one picture. Each strip is a separate map sprite that
sorts, is lit and takes part in the transparent egg by the footprint hex it
belongs to, so a wide prop stays correctly ordered against critters and walls
beside its far end instead of being sorted as one sprite at the main hex.

An item without sprite geometry is one map sprite that sorts by the screen row of
its one hex (`MapSpriteList::MakeDrawOrderPos`). The mitigations for a large
picture, including `DrawFlatten` and the copies drawn by `DrawMultihexLines` and
`DrawMultihexMesh`, are in
[Choose How to Build Map Items](../content-pipeline/choosing-item-presentation.md#sorting-and-occlusion).

`ItemHexView::GetStrips(hex)` is the single rule for which items are cut. It
returns nothing for tiles (floor and roof) and for `DrawFlatten` items
(`ItemFootprint::IsCutIntoStrips`), and for an item whose current sprite is not
a region-drawable atlas sprite, so only standing items with an atlas picture are
strips. Otherwise it forwards to `ItemFootprint::GetStrips`.
`MapView::DrawHexItem`, the Mapper geometry overlay of a placed item and the
exploded-strips view call it, so they cannot disagree. The palette angle preview
has no sprite and applies `ItemFootprint::IsCutIntoStrips` to the prototype.
`ItemFootprint::GetAngleStrips` is the same strip rule for an explicit angle, such as
one a tool recomputed for a try-on; `GetStrips` resolves the baked angle and forwards to it.
`ItemFootprint::GetStrips` is empty without sprite geometry and for an angle
that serves `Dir` with a single strip. Otherwise it returns one `ItemStrip` per
baked `StripHexes` entry:

- `Hex` is the hex at that index of the first-visit walk of the angle's lines
  from the item's hex (`SpriteGeometryHelper::GetWalkOrder`, the main hex first),
  or the item's own hex when the walk reaches a hex outside the map;
- `Left` and `Right` are the neighbouring `StripCuts`, in map pixels from the
  centre of the item's hex at zoom 1; the outer sides are open
  (`int32_t` limits).

A manual item `MultihexLines` footprint changes the mechanics footprint only, never the
strips: they always follow the box geometry.

`DrawHexItem` creates the strips for the primary draw of the item, the first one
with `AddSprite` and the others with `AddExtraSprite`. Every strip is positioned
at the screen position of the item's own field (`Field::Offset` of the origin
hex), so the strips join into the whole picture, but its map-sprite hex is the
strip hex. That hex drives everything that is not placement:

- the sort key (`GetHexScreenRow` of the strip hex, then its X);
- the depth anchor of `GetHexMapDepth`;
- the light colours of `SetupSpriteLight`, taken from `Field::Light` of that hex;
- the transparent-egg eligibility of `IsCutByTransparentEgg`.

All strips follow the hiding policy of the primary sprite, so a hidden item
(`SetHideSprite`) is neither drawn nor hit through any strip (`SetItemOwner` is
called with `hit_test_when_hidden` false). Strips exist while the origin hex is
drawn and are created again when it returns to the view. Copies drawn for
`DrawMultihexLines` and `DrawMultihexMesh` remain whole sprites without a clip.

`MapSprite::SetClipX(left, right)` stores a `[left, right)` range in map pixels
from the centre of the hex whose field offset the sprite uses; `GetClipX` returns
it and `ResetClipX` clears it. The range is cleared when the sprite is issued
from the pool again. `GetClipMapX` resolves it to map coordinates, and an open
side stays open whatever the position. `SpriteManager::DrawSprites` draws a
clipped sprite as one region quad of the current frame (the current sprite of a
`SpriteSheet`, so an animated picture keeps every strip in step with the frame)
through `AtlasSprite::FillRegionData`, which also takes the left and right edge
colours. Depth, egg flags, rotation and projection work on the quad vertices as
for a whole sprite, a range that misses the sprite draws nothing, and
`GetDrawRect` still reports the whole sprite. Strip boundaries come from one map
coordinate and an edge the frame crop leaves untouched stays exact, so
neighbouring strips share their border without a gap or an overlap at any zoom.

Only an atlas frame can be cut. A bitmap, the current frame of a `SpriteSheet`
and a 3D model frame (`ModelSprite`) qualify. A direct-draw sprite
(`AtlasSprite::IsRegionDrawable` is false while `IsDirectDraw` is true, as for a
particle in scene mode) and every other sprite that is not a region-drawable
`AtlasSprite` (`AtlasSprite::FindRegionDrawable`, which looks through a
`SpriteSheet` to its current frame) do not: `ItemHexView::GetStrips` returns
nothing for them, so the item is one whole sprite at its main hex, drawn and hit
once. If the sprite of an already cut picture can no longer be cut, the picture
draws whole once, in the strip that contains the origin (`MapSprite::IsClipXOrigin`).
Explicit region drawing (`Game.DrawSpriteRegion`) is a separate path and is not
affected.

`MapView::GetItemAtScreen` rejects a pixel outside the clip of a strip before
the transparency test, which measures the pixel from the whole sprite rectangle.
A click in a strip therefore returns the item and that strip's sprite, and the
sprite drawn last wins where pictures overlap. The click tolerance
(`extra_range`) widens only the whole-sprite rectangle, never the clip.
`HexView::GetVisibleMapSpriteAtHex` and `IsMapSpriteVisibleAtHex` compare the
requested hex with the hex of each sprite, so at a strip hex they return that
strip, and they return nothing at a footprint hex that no strip uses.

### Strips of multihex critters

A standing critter with a positive `Multihex` radius covers several hexes. Sorted
as one sprite at its main hex, its picture would draw over the standing sprites
beside the far side of its body and under the ones on the rows its front hexes
reach. `MapView::DrawHexCritter` therefore cuts the picture of such a critter
into vertical body strips when its current sprite is a region-drawable atlas
frame: a bitmap, a frame of a `SpriteSheet` or a 3D model frame.

`MapView::AddBodyStrips` lists the body hexes as the movement footprint does
(`GeometryHelper::MoveHexAroundAwayUnsafe` for the `HexesInRadius(Multihex)`
indices, the main hex first) and gives them to
`SpriteGeometryHelper::ComputeStrips`, the column rule that also bakes item
strips: column `k` spans `[k * C, (k + 1) * C)` of screen X from the main hex,
`C` being half a hex width, and belongs to the covering hex nearest to the
camera. A body of radius 1 gets four strips: the open western one, two strips
over the front hexes that meet at the hex center, and the open eastern one. The
strip that contains the sprite root is the critter sprite itself; the others are
`AddExtraSprite` sprites chained to the critter field.

`MapSprite::SetBodyStrip(left, right, sortHex)` sets the column range and the
sort key of a strip. Unlike an item strip:

- the range is measured from the sprite root, the hex center plus the sprite
  offset, so the strips move with a body that walks between hexes;
- the map-sprite hex stays the critter hex, so the light colours, the depth
  anchor, the entity hex queries and the hiding policy stay those of the whole
  body; only the sort key (`GetHexScreenRow` of the column hex, then its X)
  follows the column, and a column hex outside the map sorts with the critter hex;
- `SpriteManager::DrawSprites` gives a strip its share of the light of the whole
  picture through `AtlasSprite::GetSpanColors`, so a body standing across a light
  boundary has no seam.

`SetClipX`, `ResetClipX` and the sprite pool end a body strip. The strips are made
again whenever the critter is drawn again, such as after a move to another hex or
a `DrawFlatten` change; a flattened critter is cut into
[ground bands](#ground-bands-of-flattened-sprites) instead. A model renders its
atlas frame once per update, and every strip samples that frame.
`MapView::GetCritterAtScreen` and `GetCrittersAtScreen` order critters by the part
drawn under the pointer, so a body is hit with the order of the strip drawn there.

### Ground bands of flattened sprites

Map rendering draws the range from `AfterLight` through `FlatEnd` once,
between `BeforeFlatSprites` and `AfterFlatSprites`. Fog at a draw-order
boundary follows the sprites up to that boundary. Ground bands of dynamic
items belong to the subsequent normal sprite stage, so an effect on such
an item should shade its own sprite to follow the same occlusion rules.

A flattened critter (`DrawFlatten`, normally a corpse) and a flattened dynamic
item (`DrawFlatten` without `Static`, such as loot on the ground) lie on the
ground. Drawn whole under every standing sprite, a body that lies in front of a
wall, a statue or an arch would vanish under the parts of that picture that hang
over the rows in front of its hex. Drawn whole at its own row, a body that fell
away from the camera would paint over the critters standing on the rows it
covers. So `MapView` cuts the picture into horizontal bands, one per ground
row, and each band sorts with the standing sprites of the row it covers.

`MapView::DrawHexCritter` adds the sprite of a flattened critter as
`DrawOrderType::GroundCritter`; `MapView::DrawHexItem` draws a dynamic flat
item, whose order `GetItemDrawOrder` already names `GroundItem`, including its
`DrawMultihexLines` and `DrawMultihexMesh` copies, as `GroundItem` bands.
`MapView::AddGroundBands` then asks the origin sprite for
`GetGroundBandShifts(mapSize)`: the range of row shifts from the origin hex row
that the current frame covers, always including `0`, limited to the rows of the
map. The origin sprite becomes the band of shift `0` and every other shift gets
an `AddExtraSprite` band; all of them are chained to the origin field and
follow its hiding, alpha and invalidation like strips.

`MapSprite::SetGroundBand(rowShift, firstShift, lastShift)` sets the vertical
clip and the sort key of a band. The band of shift `k` covers the map rows
`[k * L + H / 2 - L, k * L + H / 2)` from the hex center, where `L` is
`MAP_HEX_LINE_HEIGHT` and `H` is `MAP_HEX_HEIGHT`: it ends at the lower edge
of the hexes of its row, so the feet of a standing sprite inside its own hex
are never covered by the band of the next row. The first and the last band are
open, so a later animation frame of another size is still drawn whole. The
range is held relative to the hex center raised by the sprite elevation;
`GetClipY` returns it and `GetClipMapY` resolves it to map coordinates. The key
is the standing key of `MakeDrawOrderPos` with the row of the origin hex plus
`k`; it is rejected for other draw orders and for a row above the map.

Unlike strips, every band keeps the origin hex as its map-sprite hex. The
light colours, the depth anchor, the entity hex queries
(`GetVisibleMapSpriteAtHex`) and the hiding policy therefore stay those of the
whole picture, so a body lying across a light boundary has no seam. A ground
band carries no vertical depth slope: `SpriteManager::DrawSprites` writes the
constant anchor depth for it, as for the former flat layer.

`DrawSprites` intersects the vertical clip with the horizontal one and draws
the band as one region quad of the current frame. A flattened 3D model is cut
the same way, and the model is rendered to the atlas only once per frame update.
Every band takes the light colours of the whole picture at its edges
(`AtlasSprite::GetSpanColors`), so the bands of a body join without a light seam.
`ModelSprite::GetSpanColors` spans the model's lighting frame rather than its
pose crop, so the light of a picture column stays put while the crop follows the
pose.

A direct scene draw or another sprite without a usable atlas region draws
once, in the band containing the hex center (`MapSprite::IsClipYOrigin`). A
particle in scene mode is such a direct draw: its atlas frame is not
region-drawable, so `DrawSprites` replays its `DrawInScene` once.
`MapView::GetItemAtScreen` rejects a pixel outside the vertical clip as it does
for the horizontal one, and `MapView::GetCritterAtScreen` compares a flattened
critter through the band under the pointer, so a corpse is hit with the order it
is drawn in. A sprite without a picture at creation is one band with both sides
open.

A static flat item stays whole in `FlatItemPreLight`, under the light pass,
because the light render target already lights it. Script `MapSpriteHolder`
sprites keep the order they ask for and are never cut. A fog layer added at
`FlatCritter` or `FlatItemAfterLight` is drawn before the ground bands, so
corpses and loot paint over it.

## Validation checklist

When changing frontend or rendering behavior, verify:

- `Application` init still works for graphical, headless, and test/tool flows.
- Input changes preserve `InputEvent` invariants and client script event mapping.
- Touch/gamepad changes are platform-neutral unless clearly guarded.
- Renderer changes are tested on the affected backend: Null/headless, OpenGL/WebGL, Direct3D, Vulkan, or SDL_GPU. Direct Metal is a placeholder, not coverage.
- Render-target changes preserve stack push/pop and previous-target restoration.
- Texture orientation changes account for `IsRenderTargetFlipped()` differences between OpenGL (flipped) and Direct3D/Vulkan/SDL_GPU (not flipped).
- Effect changes document config parsing, shader files, and script-value buffers. On Vulkan, confirm the set-0-UBO / set-1-sampler descriptor-set contract.
- Web changes cross-link to [Web Build, Packaging, and Browser Debugging](../../how-to/platforms/web-debugging.md); Android changes to [Android Build, Packaging, and Device Debugging](../../how-to/platforms/android-debugging.md); native attach/debug changes to [Native, AngelScript, and Managed Debugging](../../troubleshooting/debugging.md).

The application thread retains rendering under [client multithreading](../runtime/client-multithreading.md); CPU pose batches own no GPU objects or command recording.

## Parallel map preparation

Light/fog workers produce only passive CPU results. `MapView` publishes source marks/ordered fans after its light barrier; `FogShape` binds draw/base offsets after sector completion, retaining transition state on the owner. Target selection, primitive assembly, upload and compositing keep application-thread order. [Client multithreading](../runtime/client-multithreading.md#light-and-fog-batches) owns direct bypass, immutable obstacles, failure/retry and provisional thresholds. Native equality is separate from visible backend/GPU validation.

Roof groups are rebuilt lazily after roof coverage changes, including dynamic insertion, removal and movement. Queries and map rebuilding call `EnsureRoofNums`; unchanged frames do not scan the entire map. The last hex passed to `SetHiddenRoof` is retained and resolved again after renumbering, so splitting or merging a group does not hide an unrelated roof. Roof lattices start at each actual tile anchor, including odd coordinates.
