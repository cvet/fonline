---
layout: default
title: Frontend and Rendering
locale: en
document_id: frontend-rendering
permalink: /Docs/en/explanation/rendering/
---

# Frontend and Rendering

## Bounded map view presentation

The `ViewMap` packet carries a focal hex and signed 32-bit radius. Zero preserves a full map view; a positive radius initially centers the camera on that hex while keeping the visibility area anchored to it. Manual and automatic camera scrolling remain available and respect authored scroll boundaries, including after zoom and screen-size changes. Resizing clamps the current camera position instead of returning it to the focal hex. Moving the camera does not move or expand the visibility area.

After the map sprites and `Game.OnRenderMap_AfterSprites`, before the final map flush, `MapView` draws the bounded-view fog with `Effects/Primitive_ViewAreaFog.fofx`. The core effect smoothly fades inward from the inclusive hex boundary and stays opaque outside under both direct and offscreen map drawing. An embedding project may override the same effect path. Vertex color red encodes the hex radius fraction (zero at the center, one at the boundary and outside); texture coordinates encode the normalized ellipse position; egg coordinates encode absolute world pixels for camera-independent edge noise. Any override must preserve full opacity outside the hex boundary. Dynamic subject visibility is enforced separately by the server; static baked resources remain in the client package. Hex and item screen queries exclude cells outside the radius. Ordinary map item lookup APIs filter by the item's origin; `GetVisibleItemOnHex` instead checks the requested occupied cell and its actual visible sprite copy. These restrictions also apply to statically baked items.

For an independent holder on an item's visible bitmap copy, use
`Item.GetSpriteMapAnchor` with its contact hex. SpriteManager shares the actual
rotation/projected transform with the query; the returned integer offset and
depth correction belong to that submitted plane. Direct scene sprites have no
bitmap plane for this query. See [particle anchors](../../how-to/content/particle-format.md#integration).

For the experimental Ogg/Theora decoder, `RenderIface` presentation, texture
upload, aspect behavior, and visible acceptance boundary, see [Video](../../how-to/content/video.md). This page owns the generic
frontend and renderer infrastructure, not project cinematic policy.

> Engine-owned documentation. This page describes the reusable application, input, audio, window, and rendering abstractions under `Source/Frontend/` plus the client render-target bridge in `Source/Client/`.

## Contract status

This page is a source-backed explanation of the current reusable frontend and
rendering architecture. Project configuration settings, generated script APIs,
resource formats, and serialized effect metadata keep the stability status
assigned by their owning references. Native classes such as `Application`,
`Renderer`, backend contexts, atlas allocators, and client draw managers are
implementation surfaces unless the [Public Contract Index](../../reference/public-contract/index.md) says otherwise.

An embedding project owns its selected backends, authored effects, visual
quality bar, target resolutions, performance budgets, and platform acceptance.
The Engine owns backend selection semantics, render-resource contracts, matrix
and depth conventions, and the reusable validation routes described here.

## Purpose

The frontend layer is the boundary between the platform and the engine runtime. It owns windows, frame boundaries, input queues, touch/gamepad translation, audio device access, renderer selection, and low-level render backend objects. The client runtime consumes this layer through stable interfaces instead of calling SDL, OpenGL, Direct3D, or Web APIs directly.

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

This keeps most client code renderer-agnostic. The client asks for sprites, effects, draw buffers, render targets, and input events; the selected backend decides how those are implemented.

Image source decoding belongs to the baker, not this frontend layer. At runtime, `DefaultSpriteFactory` turns the baked RGBA container into atlas-backed sprites; `TextureAtlasManager` allocates by `AtlasType`, and the renderer receives only texture-region uploads and draw data. See [Image And Sprite Formats](../../how-to/content/image-format.md) for the source-to-atlas contract and [Sprite Root Motion](../../how-to/content/sprite-root-motion.md) for the narrower movement-driven use of per-frame offsets.

TrueType faces are raw runtime resources. `FontManager` rasterizes the faces through FreeType, uploads normal and bordered glyph sheets (colored faces keep their own glyph colors) to the font atlas, and submits text through `SpriteManager`; backend renderers do not interpret font files or wrapping flags. See [Font Formats And Text Layout](../../how-to/content/font-format.md) for that boundary and the exact draw/measurement behavior.

## Matrix convention

Engine render math uses one matrix convention:

- `mat44` is the GLM matrix type defined in `Source/Common/Common.h`.
- Storage is column-major. Direct indexing is `matrix[column][row]`; translation is `matrix[3].xyz`; `glm::value_ptr(matrix)` can be copied into uniform buffers without transposing.
- Algebra uses column vectors. Compose transforms as `clip = Proj * View * Model * vec4(position, 1.0)`.
- Shader code follows the same convention with `ProjMatrix * vec4(...)`. Backend-specific differences belong inside the matrix constructors and shader cross-compilation path, not in ad-hoc row/column transposes at call sites.

Use `RowMajor`/`ColumnMajor` naming only for explicit boundary conversion with external data formats. Internal renderer, model, particle, and geometry code should name matrices by role (`ProjMatrix`, `ViewMatrix`, `ViewProjMatrix`, `WorldMatrix`) rather than by storage order.

## Application initialization

`InitApp()` and `LoadAppSettings()` in `Source/Frontend/ApplicationInit.cpp` prepare global settings and application services before the client/server/tool app creates its engine object.

Windows console Ctrl+C and Ctrl+Break handling is installed unconditionally
after frontend initialization. The handler only latches a quit flag; each
application chooses safe exit points by servicing `IsQuitRequested()`. Batch
tools and tests that do not observe quit can finish their current work (no
immediate cancellation guarantee). POSIX signal registration is unchanged.
Custom native loops that need cooperative early termination should poll
`IsQuitRequested()`. See [Release Operations](../../how-to/release/operations.md#stop-safely)
for the shutdown boundary.

Notable responsibilities:

- parse command-line and local configuration;
- load app settings from config/cache sources;
- initialize frontend globals once;
- optionally locate and call baking support through `FO_BakeResources` when resource baking is needed by the current app flow;
- prepare the app-level services used by clients, tools, and headless/test modes.

Application initialization is intentionally shared by more than the graphical client. Server, mapper, editor, testing, and package flows may use different flags or window modes, but they should still go through the shared frontend setup where applicable.

`Common.NonInteractive = True` makes system error dialogs unattended: the error and
traceback go to the log, and an initialized application receives `RequestQuit(false)`,
the same failed-shutdown request as the desktop dialog's `Exit` button. Before the
application exists, the process exits with failure immediately. This also applies to
direct `ShowErrorMessage` calls and runs under a debugger; game GUI screens retain
their normal behavior. The setting defaults to `False` for graphical frontends.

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

`IsNonInteractiveMode()` is a free function declared in `Application.h`, available
before and after application creation. The headless frontend always returns `true`,
regardless of `Common.NonInteractive`; its `ShowErrorMessage` implementation logs
and requests failed shutdown directly. The graphical implementation owns both the
unattended path and the system dialog. Message handling stays in `Application.cpp`
and `ApplicationHeadless.cpp`; `ApplicationInit.cpp` owns early policy resolution
and exception callback installation. `Render.HeadlessWindow` hides a graphical
window and does not select the headless frontend implementation.

Launchers of unattended graphical apps should pass `--Common.NonInteractive True` explicitly. Initialization reads
this switch before loading configuration, so a missing or invalid config cannot
block the launcher on an error dialog. During the project startup hook, error
reporting reads the live settings, so enabling the mode protects failures inside
the hook too. On every hook exit, initialization retains the final mode and clears
the temporary settings borrow before the settings can move or unwind.
The resolved setting controls subsequent errors. Fatal exception reporting
still exits with failure; a nonfatal error requests the ordinary shutdown path.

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

The SDL frontend scales the length of each stick vector from 20–100% to 0–1
and preserves its direction. The two trigger axes have independent thresholds.
Removing the active controller yields an unavailable snapshot for one frame
before the frontend selects a replacement. Clear held input on that boundary.

### `AppRender` / `IAppRender`

`AppRender` is the application-owned facade over the selected `Renderer`. Client
and tool code use it instead of downcasting to a concrete GPU backend. Its
contract includes:

- resource creation through `CreateTexture()`, `CreateDrawBuffer()`, and
  `CreateEffect()`;
- projection access through `CreateOrthoMatrix()` and `GetProjMatrix()`;
- target and depth-range selection through `SetRenderTarget()` and
  `SetOrthoDepthRange()`;
- target clearing through `ClearRenderTarget()`;
- clipping through `EnableScissor()` and `DisableScissor()`;
- render-target orientation through `IsRenderTargetFlipped()`.

`AppWindow::GetRender()` exposes the render facade belonging to that real or
virtual window. A consumer must keep operations on the owning window/engine
instance; an embedded client's render resources and settings are not host
globals.

### `AppWindow` / `IAppWindow`

Window responsibilities include:

- size, screen size, position, display rect, focus, fullscreen state;
- minimize, blink, always-on-top, title, input grabbing, and destruction;
- distinguishing real OS windows from **virtual** windows (`IsVirtual()`) — host-composited embedded windows used by the multi-client host, whose render size is their own per-window virtual size rather than the shared logical screen size;
- resolving a native `WindowInternalHandle` for render backends;
- resolving a `HeadlessWindowStub` in headless/stub contexts.

### Display information for resolution selectors

`IAppWindow::GetDisplaySize()` returns the desktop display-mode dimensions for the display containing the center of the native window. `GetDisplayModes()` returns unique positive width/height pairs from that display's SDL fullscreen modes; refresh rates and pixel formats do not produce duplicate sizes. Both methods query the current window/display association on each call, so a selector can refresh after a window moves between monitors. Dimensions use the SDL display-mode width/height units, consistent with the existing monitor settings.

The managed client API exposes the same information through `Game.GetDisplaySize()` and `Game.GetDisplayModes()`. Virtual windows query the host main window's display. Null-renderer, headless, and stub frontends return an empty size/list; native query failures do the same. Callers own minimum/maximum filtering, standard-mode fallbacks, and preservation of the current logical resolution. These queries follow the native window frontend's thread contract and do not change the window, logical resolution, fullscreen state, or refresh rate.

### `AppInput` / `IAppInput`

Input responsibilities include:

- polling queued `InputEvent` values;
- clearing and pushing events;
- mouse position control;
- screen keyboard enablement;
- clipboard text;
- gamepad state;
- normalization of mouse, keyboard, wheel, touch tap, touch double-tap, touch scroll, and touch zoom events.

Mouse button input preserves the concrete platform button id when mapping to script-facing `MouseButton`
values (`Left`, `Right`, `Middle`, `Ext0`/`Ext1`, ...); unknown native buttons are ignored rather than
falling back to a primary click.

The client turns these lower-level events into script events in `ClientEngine::ProcessInputEvent()`.

SDL mouse-motion events are the primary source for `InputEvent::MouseMoveEvent`. On backends where SDL exposes global mouse coordinates (Windows, macOS, X11, and the whitelisted OS/2 drivers), `Application::BeginFrame()` also polls global mouse state while the app remains focused. If no SDL motion event arrived in that frame and the global position changed, the frontend synthesizes a mouse-move event from the global position. This keeps the game cursor and edge-scroll state updating when the OS pointer has moved outside the client window instead of freezing at the last in-window event. The same host-to-active-window translation path is used for this synthetic event, so embedded virtual clients still receive local logical coordinates through their display rect and aspect-fit mapping.

### `AppAudio` / `IAppAudio`

Audio responsibilities include:

- reporting whether audio is enabled;
- setting an audio stream callback;
- converting audio formats;
- mixing audio;
- locking and unlocking the audio device around critical sections.

For the supported WAV/Ogg authoring profiles, AudioBaker delivery, effect and
music lookup, playback handles and spatial updates, repeat, volume, and audible-validation
contracts, use [Audio](../../how-to/content/audio.md) and its generated
[audio reference](../../reference/audio/index.md). This page owns the platform
abstraction; it does not duplicate game-facing audio authoring rules.

## Headless and stub modes

Two non-normal modes are important for tools, tests, CI, and platform staging:

- `Source/Frontend/ApplicationHeadless.cpp` supports headless operation where a real visible client window is not required.
- `Source/Frontend/ApplicationStub.cpp` provides stub implementations of render, input, audio, and window interfaces.

The stub layer is not a full renderer. It exists so tests and non-graphical flows can exercise engine logic without assuming that a real GPU/window/audio device is available. When a test depends on visible rendering, it should say so explicitly instead of relying on stub behavior.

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
- `Vertex2D` and `Vertex3D` — vertex layouts used by sprite and model paths. For primitive batches uploaded through `SpriteManager::DrawPoints`, `PosX/PosY` are the draw-area-local pixel coordinates (with the `draw_area` scroll offset subtracted), and `TexU/TexV` carry `PrimitivePoint::TexUV + draw_area.xy` — that is, `DrawPoints` adds the draw-area top-left to whatever the caller authored. The intended idiom for world-stable per-fragment effects (dither, noise, gradient mapping) is to author the **same constant** `TexUV` on every vertex of a primitive batch — the absolute map-origin-anchored pixel position of the screen-anchor hex `_screenRawHex`. The fragment shader then reconstructs each fragment's true absolute world pixel position as `gl_FragCoord.xy + InTexCoord`. Because every vertex carries the same constant, varying interpolation is degenerate (no barycentric rounding can crawl the noise), and the rasterizer's per-pixel `gl_FragCoord` provides the spatial variation. This is robust against camera scroll, camera zoom, fan-triangle deformation from smooth sprite movement, and the `from_hex.x` parity sensitivity of `GeometryHelper::GetHexOffset` on offset-row hexagonal grids. `MapView::LightFanToPrimitves` authors it via `GeometryHelper::GetHexOffset(mpos(0, 0), _screenRawHex)`. `Primitive_Light.fofx` consumes it (`worldPixel = gl_FragCoord.xy + InTexCoord`) to jitter the light's edge taper with world-stable noise; other primitive shaders ignore `InTexCoord` and are unaffected. The light fan also carries the **normalized radial distance** in `PrimitivePoint::PointPosZ` (`LightFanToPrimitves`' `rim_dell`: 0 at the center, ~1 at the rim) → `InPosition.z`; `Primitive_Light.fofx` reads it as `Rim` and `smoothstep`s the outer band (`EdgeTaperStart`..1.0) to zero so brightness rises gently *from zero* at the rim instead of ending in a hard constant-slope edge (which is very visible when the light moves).
- `RenderTexture` — backend texture/render-target resource, with blocking and requested-region readback paths.
- `RenderTextureReadback` — a pending CPU pixel snapshot; `ImmediateTextureReadback` holds pixels already available on the CPU.
- `RenderDrawBuffer` — vertex/index storage uploaded to the backend.
- `RenderEffect` — shader/effect object plus standard uniform/script-value buffers.
- `Renderer` — backend interface implemented by concrete renderers.

`Source/Frontend/Rendering.cpp` owns backend-independent helper behavior, including draw-buffer allocation checks and effect configuration parsing. It reads effect sections such as `Effect` and `EffectInfo`, pass counts, blend settings, and script-visible buffers before backend-specific code consumes shader files.

### Reading a texture back

`RenderTexture::GetTextureRegion(pos, size)` is a **blocking** read. It is appropriate for initialization, screenshot/dump capture, and other callers that require pixels immediately, not repeated frame-path picking. Both readback paths require a positive, in-bounds rectangle.

`RequestTextureRegion(pos, size)` records a copy at the request point, observing draws and clears ordered before it. The returned `RenderTextureReadback::TakePixels()` polls without waiting: it returns `std::nullopt` until ready, then hands over the pixels exactly once. Taking them again throws. A readback failure also throws; discard that request before retrying, and never treat unconfirmed pixels as ready. Pixel layout and row order match `GetTextureRegion`. Keep the request and its backend resources within the owning renderer/context lifetime.

The request itself is not universally non-blocking; the following fallbacks remain part of the current contract:

| Backend | Request and completion |
| --- | --- |
| Null | CPU copy into `ImmediateTextureReadback`; ready immediately. |
| Direct3D 11 | `CopySubresourceRegion` to owned staging storage; `Map` with `D3D11_MAP_FLAG_DO_NOT_WAIT` polls completion. |
| OpenGL | Pixel-pack buffer plus `glFenceSync`; a zero-timeout `glClientWaitSync` polls completion. Requires sync, pixel-buffer and map-range support; Web and missing capabilities fall back to a blocking read at request time. |
| Vulkan | Host-visible copy in the recording frame command buffer, between render passes; completed-frame tracking or the frame fence establishes readiness without a request-time submit/wait. Outside frame recording, the request falls back to the blocking read. |
| SDL_GPU | Download transfer buffer in the current command buffer; a shared `SDL_QueryGPUFence` tracks completion. Only command buffers carrying readbacks acquire a submission fence; before submission the request is not ready. |

`ModelSprite::IsHitTest` reads a completed CPU `vector<bool>` alpha mask and requests a refresh when the query is inside the sprite bounds; it never starts or collects a GPU readback. Sprite updates prepare the first mask without a picking query. Later copies require both a stale picture (`DrawToAtlas`) and a refresh request, and start at most once per 100 ms per sprite. Thus hover queries keep an animated silhouette current without copying every frame; animation alone does not continuously request copies. Render updates poll the single pending readback every frame independently of that interval, retaining the last completed mask until new pixels arrive. **Before the first mask is ready, hit testing returns false.** The silhouette can lag the rendered pose by the refresh interval plus readback latency, without a guaranteed completion deadline. Embedding games must also bound their cursor-entity cache lifetime to observe newer masks under a stationary cursor. This is client presentation/picking evidence, not a server-authoritative hit or combat check. Ordinary `AtlasSprite` masks are built from source pixels at load time. `RenderTargetManager` no longer owns a last-pixel-pick cache or cache-invalidation API.

`ModelSpriteHitMask` owns the pending request, refresh demand/deadline and completed alpha mask. If requesting or collecting pixels throws, it releases the request, marks the mask stale, restores refresh demand and propagates the error; later render updates retry subject to the copy interval. Redraws and refresh demand received during an outstanding request survive its completion. `ModelSpriteHitMaskRetriesFailedReadback` covers the first mask and replacement of a completed mask; `ModelSpriteHitMaskKeepsRedrawsWhileReadbackIsPending` pins redraw ordering. `ModelSpriteHitMaskThrottlesRequestedCopiesButPollsPendingPixels` uses deterministic time to verify the 99/100 ms boundary, immediate completion polling and no repeated copies without demand. `ModelSpritePreparesItsHitMaskDuringRenderUpdate` verifies first preparation and query-only picking with the Null renderer; a visible-backend check must separately verify first clicks with and without prior hover.

Readback and model-mask tests are backend-neutral. `ModelSpriteHitTestReadsItsMaskFromTheAtlas` in `Source/Tests/Test_ClientEngine.cpp` requires `FO_ENABLE_3D`, not `FO_ANGELSCRIPT_SCRIPTING`; AngelScript-only client tests live separately in `Source/Tests/Test_AngelScriptClientEngine.cpp`. Selecting a scripting backend must not remove the native rendering coverage.

### Sprite and model atlas geometry

`EffectUsage::QuadSprite` is a historical effect-slot name, not a four-vertex
topology restriction. The sprite draw buffer is an indexed triangle list, and
source-backed `AtlasSprite` frames may emit their baked silhouette vertices and
indices instead of the implicit 4-vertex/6-index rectangle. All renderer
backends consume the same buffer; no backend-specific polygon path exists.

Local mesh coordinates are relative to the exact bounding box of the selected
geometry. The baked frame carries the original logical bitmap size and the
cropped-frame origin within it, while its individual sprite offset preserves
the original logical root. Screen position and atlas UV are affine mappings of
the same cropped coordinate, so scaling, rotation, map projection,
standing-sprite depth, and egg flags continue to operate over every emitted
vertex without retaining unused texture rows or columns. Map lighting also
preserves the old full-bitmap quad plane: `DrawSprites` still provides the
left/right endpoint colours, and a mesh vertex at cropped local X receives
`lerp(left, right, clamp((localX + sourceOffsetX) / sourceWidth, 0, 1))`.
The factor is the vertex's normalized horizontal position within the original
bitmap — 0 at its left edge, 0.5 at its centre, 1 at its right edge — and is
not measured from the cropped bounds or the opaque contour. Because
`Vertex2D::Color` is RGBA8, intermediate mesh vertices may differ from ideal
quad interpolation by at most one channel unit due to rounding.

Only ordinary full-image sprite draws submit baked polygon meshes. Every atlas
allocation still has a valid rectangular `GetAtlasRect()`; polygon baking can
make that physical frame smaller than, and offset within, the original logical
image. Region crops, tiled patterns, padded custom-effect/outline draws, and
mapper previews map that physical rectangle into logical coordinates through
`SourceOffset`. Region UVs remain normalized to the original logical image, and
transparent cropped margins are clipped out of the destination rectangle. A
polygon crop therefore cannot shift or stretch a GUI 9-slice, repeated pattern,
preview, or source-region composition.
Effects that need to create pixels outside the source silhouette must use such a
padded/quad path rather than an ordinary full-sprite draw.

Runtime model sprites may still use a cropped quad, but their logical layout is
automatic. `.fo3d` no longer accepts `DrawSize` or `ViewSize`, and the
corresponding default render settings no longer provide fallback dimensions.
`ModelAnimationInfo.foinfo` bounds schema version 2 supplies an aggregate root-space
model AABB, a dedicated project-selected preview view AABB, and individual animation AABBs.
In `FO_ENABLE_3D` builds, the common `EngineMetadata` loader parses and validates
the complete companion once; rendering requests immutable model records from that registry rather than
maintaining a second client-side config parser or bounds cache.

The client projects enabled animation bounds through the active base transform
and derives their extrema for every continuous facing angle. Body plus projected
shadow determines both the animation-wide `DrawRect` and the active logical
scratch-frame dimensions. The separate view bound prefers the configured `Animation.PreviewStateAnim` /
`Animation.PreviewActionAnim` pair, then a deterministic animation/static fallback; projecting it
over all directions yields the stable `ViewRect`. Each logical frame is the **tight**
projected extent of the current animation (aligned up to the sprite frame scale, not
padded to a power of two), and the ground root sits at its **exact** projected pixel
inside that frame (`(-DrawRect.x, -DrawRect.y)`, exposed as `ModelInstance::GetFramePivot()`)
rather than a fixed `(DrawWidth / 2, 3 * DrawHeight / 4)` fraction. A low or
centre-origin creature therefore no longer reserves a tall empty frame above a
fixed anchor. The view rectangle deliberately excludes
the shadow and remains independent from the changing atlas crop, so names,
coarse picking, transparent eggs, and flying-text placement do not jitter when
the model turns or changes animation.

The view rectangle starts from the baked project-selected preview bound. The live weighted
pose never contributes: accumulating per-frame vertices would make root motion
grow the name rectangle across a whole clip. Selected child models do contribute
through their baked link envelopes. `SelectModelViewBounds` substitutes the
complete current animation-plus-link envelope only when its projected top is
lower than the preview view, so prone/corpse configurations can lower the name while
raised weapons do not lift it. `Critter.GetTopScreenPos` returns the screen
position of the middle of this rectangle's top edge; a project that draws text
there adds its own offsets.

It does follow the animation **downwards**, which `SelectModelViewBounds` decides: when
the active clip's baked box tops out lower than the idle box after the same model-base
transform and projection used by the layout, that clip's box is taken whole. Comparing
in projected space matters for imported models with `RotX = +/-90`, where source Z
rather than source Y is screen-up. A corpse or a prone body would otherwise wear its
name at standing height, far above itself; a lying pose is also wider than a standing
one, so its top alone would not do. The asymmetry is the point — a raised weapon or an
overhead swing tops out *higher* and is ignored, so names never rise with a swing. Both
inputs are baked per clip, so the result is constant for a given animation and cannot
drift within it.

The automatic logical frame is drawn into a reusable scratch render target at 1x,
2x or 4x scale, chosen by character quality. Level 0 at 4x also leases a 2x target
for the first of its two resolves. The model sprite factory reuses matching sizes
in a least-recently-used cache with a soft
budget of 8 x 1024 x 1024 colour pixels (32 MiB of RGBA storage, plus backend depth
storage). A frame exceeding that budget occupies the cache alone. Sprite-cache
cleanup releases every scratch target and clears the blit effect's borrowed
texture before retiring its owner; live sprite atlas allocations and shared model
materials remain valid. This budget limits retained intermediate colour pixels,
not total renderer memory or a fixed number of targets. The
client unions baked active-animation bounds with the per-animation AABBs of
selected direct non-particle child links whose parent clips are active. If no
matching clip is active, or a link is nested under another child rig, the baked
aggregate link envelope is used. It then projects the eight selected corners
across the facing sweep. This keeps layer/equipment geometry in a
facing-independent fixed frame without reserving a rigid attachment's entire
all-animation travel or performing a per-frame weighted-vertex walk. Only
currently-emitting particle systems extend this envelope; a dormant effect
reserves no frame and is absorbed by the bounded expansion pass if it starts
emitting.

The dynamic draw envelope is `ModelSpriteBounds::Rect`: baked geometry,
projected shadow, live particles, and any effect-forced full frame. It remains
an internal renderer contract that sizes the frame and atlas crop.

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

`Game.GetDrawCritter3dBounds` exposes two stable layout rectangles. `DrawRect`
is the conservative baked active-clip and selected-link envelope plus the
projected shadow, intended for renderer-layout diagnostics. `ViewRect` is the
semantic interface bound: it normally uses the project-selected preview envelope and
selects the complete lower/prone active clip where required. GUI portraits and
world overlays use it instead of the larger draw envelope. The former separate
pose rectangle was removed because it duplicated the same active
model-occupancy contract as `DrawRect` without owning distinct behavior.

Already emitted world-space particles do not scale with the model. Fitting
against the internal `Rect` would therefore create a feedback loop that shrinks
the model while particles retain their size. Effects belong in the frame, not
in an interface fit.

If that
exact envelope needs a larger logical frame,
the client expands the frame and rerenders before copying. Successive frame
placements are merged as root-relative intervals, so adjacent pixel-rounded
pivots or a live world-space particle cannot make an otherwise stable frame
alternate forever. The interval anchor is signed: a tight frame may legitimately
lie completely on one side of the model root, leaving its pivot outside the frame;
the bounded retry loop still rejects a genuinely unbounded layout.

Layout helpers without a live GPU use
`AppRender::MIN_ATLAS_SIZE / FRAME_SCALE`
(`MODEL_SPRITE_MAX_LOGICAL_FRAME_DIMENSION`) as the portable logical ceiling;
the bake host's atlas limit is not the game device. A model sprite's scratch
texture is capped by `Render.ModelSpriteMaxTextureWidth` / `Height` and the
current machine's atlas. An envelope beyond that cap is drawn cropped, while
the bounded retry loop still rejects a layout that cannot converge inside it.
`ModelInstance::SetupFrame` also rejects a logical
`draw_size * FRAME_SCALE` above the current machine's
`AppRender::MAX_ATLAS_WIDTH` / `MAX_ATLAS_HEIGHT`, naming the model and both
sizes before an anonymous device texture-allocation failure can occur. Meshes
disabled by the model's own default `.fo3d` link contribute to neither drawn nor
pose bounds; runtime honors that default exactly as it honors layer/attachment
`DisableMesh`, keeping runtime geometry inside the baked layout budget.

Only the selected region is allocated
and copied into the atlas. The crop origin is reflected in the sprite offset,
preserving the automatic frame's root, hit-test coordinates, and map
positioning. The active layer/child-model tree extends the project-selected preview base
view and aggregate lighting bounds. Animation switches may refresh `DrawRect`
and the logical scratch frame, but `ViewRect` keeps using the accumulated
model-and-layers view envelope rather than temporarily replacing it with the
root model's smaller preview view; the name anchor therefore remains stable
throughout turn animations. Left/right map-light colours are
sampled at root-relative crop endpoints on that configuration envelope, so
animation-driven scratch-size changes do not alter the light mix and wide gear
does not clamp to a base-model endpoint colour.

Within one active animation/combined-mesh envelope, later pose changes only
expand the slot. The envelope identity changes when enabled body/movement
tracks settle after a transition, generated mesh composition changes, or
shadow coverage changes; that permits one shrink to the new stable envelope
instead of accumulating every animation played during the sprite's lifetime.
Direction is deliberately not part of the identity, so ordinary turns retain a
stable high-water slot. New placements are reserved and copied before the
sprite publishes its frame/crop/allocation; a failed copy leaves the previous
allocation live and schedules a retry. Active model-attached particles use the live bounds that their runtime reports while particles live, reserve no
space while none do, and select the entire current frame. Scratch-frame
changes rebase already emitted atlas-space particles before rerendering;
non-default model effects also disable the tight crop.
This protects ordinary skinned output but is not a shader-displacement bound:
an effect that moves vertices outside the normal geometry needs a separate
conservative contract.

`Game.DumpAtlases()` and the mapper's **Dump atlases** command annotate the
read-back PNG copy with the live allocation geometry; the runtime atlas texture
is not modified. Magenta lines show triangle edges, cyan pixels show mesh
vertices, yellow rectangles identify implicit quad geometry, and a red X marks
an explicitly empty baked frame. `AtlasSprite` owns its mesh metadata; the live
atlas allocation keeps a nullable non-owning observer into that data and clears
it when the space is released, so a dump cannot display stale geometry after an
atlas slot is reused.

`AtlasSprite` keeps the authored logical size and offset separate from the
cropped atlas allocation. Mesh vertices are positioned through their
`SourceOffset` in logical-canvas coordinates while UVs remain local to the
cropped allocation. `GetSize()`, `GetOffset()`, scaling, and hit testing
therefore retain the source-image contract even when baking removes transparent
border pixels. Atlas cropping reduces texture memory without becoming visible
to GUI layout, sprite anchoring, or input routing.

Runtime atlas allocation remains per image, but `TextureAtlasLayout` uses
dynamic MaxRects placement instead of an order-sensitive guillotine tree. It
retains overlapping maximal free rectangles and chooses the best short-side
fit, then long-side fit and wasted area, without rotating images. The manager
evaluates that fit across every existing atlas of the requested type before it
creates another page; equal page-level scores keep the older atlas. The packed
rectangle already includes the one-pixel texture border, so the algorithm does
not change filtering padding, sprite pixels, or UV calculation.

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

Font sheets, model material textures, particle texture maps, and Spine
attachment textures are rectangular image consumers, not drawable polygon
sprites. Their authored glyph or normalized UV coordinates address the complete
source bitmap and their consumers receive only an atlas rectangle, without a
`SourceOffset`. They therefore load through `ResourceManager::LoadSpriteAsQuad`,
which uses the baked mesh metadata only to restore the original logical canvas
before atlas upload. Loading them as ordinary `AtlasSprite` instances would
expose mesh padding/cropping dimensions to the authored coordinates and shift
their UVs. Runtime-generated model and particle sprites already occupy ordinary
rectangular atlas allocations and do not need this reconstruction.

Each live sprite owns an engine `unique_del_*` handle to an encapsulated,
stable-address `TextureAtlasLayout::Allocation`. Release clears the mesh observer
and returns the rectangle directly to the free list in constant time. The list
does not coalesce eagerly: on a placement miss, `DefragmentFreeRectangles`
rebuilds the exact maximal set from live allocations before opening a new page.
A contained-rectangle prune runs only after growth well beyond the previous
pruned size and indexes keepers by coarse atlas cells, avoiding hot-path full
scans. No surviving sprite, pixels, or UVs move; this changes no settings or
resource serialization.

`TextureAtlasManager::CleanupAtlases()` deletes empty pages and their manager-owned render targets, including `OneImage` pages. `ResourceManager` invokes it after cache eviction, and new-page creation also performs cleanup. Any page with a live allocation remains valid: cleanup neither moves pixels nor changes UVs. `ExpiredOneImageAtlasReleasesRenderTarget` and `AtlasCleanupReleasesOnlyEmptyPages` pin the empty/live boundary.

`Render.DrawWireframe` enables a backend-independent runtime geometry
overlay. `SpriteManager` copies the actual submitted triangle edges after
positioning, scaling, rotation, map projection, and standing-sprite depth
adjustments, then draws them as an opaque magenta primitive line list over the
normal sprite pass. This also exposes the two triangles of ordinary quad
sprites, so it is independent of `SpriteMesh.Enabled`. The toggle is disabled
by default and does not modify the sprite draw buffer, texture atlas, or baked
resource.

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

`Application` first honors the force selectors, then follows the compiled
automatic order. Selection is not a health-probing fallback chain: after it
creates a backend, initialization failure is reported and the application
does not retry another backend. Keep every force selector mutually exclusive.
`Render.ForceSDLGpu` never becomes an automatic default. Direct Metal remains
unavailable; on a supported Apple build, the implemented Metal route is
SDL_GPU with `Render.ForceSDLGpu = True` and
`Render.SDLGpuDriver = metal`.

Vulkan and SDL_GPU are enabled by default for non-headless, non-Web builds and
can be removed with `FO_DISABLE_VULKAN` and `FO_DISABLE_SDL_GPU`. Their build
uses vendored SDL headers/drivers rather than an external Vulkan SDK. OpenGL,
Direct3D, and platform flags are selected by the platform branch in
`BuildTools/cmake/stages/Init.cmake`.

### Null renderer

`Source/Frontend/Rendering-Null.cpp` implements `Null_Renderer`, `Null_Texture`, `Null_DrawBuffer`, and `Null_Effect`.

Use it for tests, headless flows, and validation that should not require a GPU. It still validates dimensions, buffer counts, render-target state, and texture region access, so it is useful for catching many API misuse errors.

A render-target clear costs no work until the pixels matter: the texture keeps the clear color and fills its memory only before a partial update. Atlas pages are limited to 4096 pixels per side.

Scissor origins may be negative, and a scissor may extend beyond the render target, as on the GPU backends. This supports partially offscreen GUI panels. Negative widths and heights remain invalid; texture read/write regions still require in-bounds coordinates. The `NullRenderer` scissor sections cover both contracts.

### OpenGL renderer

`Source/Frontend/Rendering-OpenGL.cpp` implements the OpenGL/WebGL path.

Important behaviors:

- creates an SDL/OpenGL or WebGL context depending on platform;
- loads and validates required GL entry points/extensions;
- sizes the atlas against `AppRender::MAX_ATLAS_SIZE` and backend limits;
- creates textures, draw buffers, and effects;
- compiles/loads vertex and fragment shader content through the effect loader;
- reports render-target textures as vertically flipped (`IsRenderTargetFlipped() == true`);
- **uniform blocks go through one shared bump-allocated UBO** (ES 3.0 / GL 3.1 compatible): per
  draw, every shader-required block — default-initialized to zero when the engine did not fill
  it, since a skipped block would otherwise keep a binding into a region whose storage dies at
  the per-frame orphan in `Present()` — is packed into a contiguous region, uploaded with a
  single `glBufferSubData`, and bound per pass with `glBindBufferRange` (replaces up to ~8 tiny
  per-draw `glBufferData` re-specifications of per-effect UBOs);
- **the Web build gives every draw a small uniform buffer of its own** from a pool that `Present()`
  rewinds. A browser may copy a uniform buffer whole for each draw that follows its update (Chrome on
  Windows does), so a shared megabyte buffer makes the GPU process the limit of the frame rate;
- **the Web build queries GL errors once in 60 presents**, or on every one with `Render.RenderDebug`.
  `getError` stalls the page until the browser has executed the frame, and GL keeps an error until it
  is read, so the client still stops on it, at most 60 frames later;
- **`SetRenderTarget` elides redundant re-selects** of the already-applied target (bind, viewport,
  aspect-fit and ortho recompute are skipped); the cache is invalidated on resize and on
  destruction of the cached texture, and mid-frame texture creation restores the *current*
  target's framebuffer rather than unconditionally the base one.

OpenGL is the path to inspect for WebAssembly/WebGL behavior. Pair renderer changes with [Web Build, Packaging, and Browser Debugging](../../how-to/platforms/web-debugging.md) validation.

### Direct3D renderer

`Source/Frontend/Rendering-Direct3D.cpp` implements the Direct3D 11 path.

It loads baked `-dxbc` shader bytecode; the client does not compile HLSL at
runtime or require `d3dcompiler_47.dll`. The normal hardware floor is feature
level 10.0. A 2D-only build may accept feature level 9.3 when effects were
baked with `Baking.Direct3DLevel9Shaders`; 3D-enabled builds never create a
9.3 device. That path limits atlases to 4096 pixels and uses point-list draws
without an index buffer. Levels 9.1 and 9.2 are unsupported.

The device request tries feature level 11.1 first. If the older Direct3D 11.0 runtime rejects that list with `E_INVALIDARG` (notably Windows 7 without its platform update), the engine retries the same hardware or WARP request without 11.1. The swap chain is then created from the DXGI factory that owns the chosen device's adapter, not from a separately created factory; DXGI 1.1 rejects the latter pairing. Other device-creation failures retain their normal failure path. The log records the chosen feature level and, when available, the DXGI adapter, vendor/device IDs, user-mode driver version and dedicated video memory.

Important behaviors:

- creates D3D device/swap-chain/render-target resources;
- leaves the refresh rate unspecified for the windowed swap chain so DXGI follows the desktop compositor instead of requiring one hard-coded display mode;
- creates textures, staging textures, draw buffers, constant buffers, and effects;
- loads vertex/pixel shader content through the effect loader;
- handles resize by recreating backbuffer/depth resources;
- reports render-target textures as not flipped (`IsRenderTargetFlipped() == false`).

**A missing GPU is refused rather than papered over.** When no hardware device is available, DXGI will
happily hand back the WARP software rasterizer, which draws every frame on the CPU: the client then
starts, runs, and cannot be played. That substitution is now an explicit choice —
`Render.AllowSoftwareRenderer` (default off) permits it for diagnostics or a headless machine, and the
log names the device as `Warp` so a slow session is never a mystery. With the setting off, device
creation fails loudly instead of producing a playable-looking client that is not one.

Direct3D changes are Windows-specific and should be validated through a Windows embedding-project build/debug flow.

### Direct Metal placeholder

`FO_HAVE_METAL`, `RenderType::Metal`, `Render.ForceMetal`, and the SDL Metal
window flag exist in the platform/application surface, but the Engine has no
direct `Metal_Renderer` implementation. `Render.ForceMetal = True` therefore
fails immediately with `AppInitException`; it is not a supported
rendering configuration and must not be advertised or used as release
evidence.

SDL_GPU's Metal driver is a separate implemented backend. Select it with
`Render.ForceSDLGpu = True` and `Render.SDLGpuDriver = metal`, then apply the
same visible, shader, interaction, and performance gates as for its Vulkan and
D3D12 drivers.

### Vulkan renderer

`Source/Frontend/Rendering-Vulkan.cpp` implements the Vulkan path. It is built by default (opt out with `FO_DISABLE_VULKAN`; also skipped for headless-only and web builds) and needs **no external Vulkan SDK** — there is no `find_package(Vulkan)`. The build compiles against the Vulkan headers already vendored with SDL3 (`ThirdParty/SDL/src/video/khronos`, wired as a SYSTEM include when `FO_HAVE_VULKAN`), and the loader is resolved dynamically at runtime. It is selected at runtime by `Render.ForceVulkan` (or as an automatic fallback when no other backend is configured).

The loader is **not** linked at build time (`vulkan-1.lib` is never referenced). Instead `Rendering-Vulkan.cpp` compiles with `VK_NO_PROTOTYPES` and resolves every entry point dynamically through SDL — `SDL_Vulkan_LoadLibrary` + `SDL_Vulkan_GetVkGetInstanceProcAddr` bootstrap `vkGetInstanceProcAddr`, then a small X-macro table (mirroring the OpenGL backend's `SDL_GL_GetProcAddress` table) loads global functions with a null instance and the rest from the created instance. Consequently a client built with Vulkan support carries **no load-time `vulkan-1.dll` import** and still launches on a machine without the Vulkan runtime; the loader is pulled in only when the Vulkan backend is actually selected (a missing runtime then throws from `SDL_Vulkan_LoadLibrary`, not at process start).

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

`Source/Frontend/Rendering-SDLGpu.cpp` implements a second, opt-in backend on top of SDL3's `SDL_GPU` API, which reaches Vulkan / Metal / D3D12 through one implementation (the vendored SDL3 already ships all three drivers). It is built by default (`FO_HAVE_SDL_GPU`), skipped only for headless-only and web builds, and can be force-disabled with `FO_DISABLE_SDL_GPU`; unlike Vulkan it needs no external SDK because the SDL3 GPU drivers are vendored. It is selected at runtime by `Render.ForceSDLGpu` (auto-selection is unchanged — it never becomes the automatic default). The optional `Render.SDLGpuDriver` pins a specific SDL_GPU driver (`vulkan` / `metal` / `direct3d12`); `Render.RenderDebug` maps to the SDL_GPU debug mode (Vulkan validation layers on the Vulkan driver).

Design and important behaviors:

- **Immediate-mode contract on explicit passes.** `Context` keeps at most one render/copy pass open, opens passes lazily, delays clears until a load-op, and uploads through cycled transfer buffers. Blocking `GetTextureRegion` submits and waits a fence. `RequestTextureRegion` materializes pending clears and records a download in the current command buffer without that wait; `Present()` acquires a shared submission fence only for command buffers with pending readbacks. `TakePixels()` polls the fence, and a blocking flush marks readbacks on its completed buffer ready.
- **Backbuffer proxy.** The window backbuffer is never rendered directly: `SetRenderTarget(nullptr)` targets an RGBA8 proxy texture (letterbox viewport math shared with the other backends) and `Present()` blits the proxy to the acquired swapchain texture, which keeps mid-frame flushes safe and pipeline color formats uniform.
- **Per-effect pipeline cache.** Graphics pipelines are immutable state objects cached per effect, keyed by pass, topology, depth-target presence, `DisableBlending`, the resolved cull mode, and the resolved depth variant.
- **Consumes the SDL-convention baked flavors, not the native `-spv`.** SDL_GPU mandates a per-stage descriptor convention (vertex samplers = set 0 / UBOs = set 1, fragment samplers = set 2 / UBOs = set 3) that differs from the native Vulkan renderer's 2-set convention (UBO = set 0, sampler = set 1). So the effect baker emits an extra `-spv_sdl` flavor — the native SPIR-V with its descriptor decorations rewritten to the SDL convention — plus SDL-remapped `-msl_*` and an `[EffectInfoSdl]` metadata section (per-stage sampler/UBO counts + dense slot indices). The native `-spv` (consumed by `Rendering-Vulkan`) is untouched. The backend picks `-spv_sdl` for the Vulkan driver or `-msl_*` for the Metal driver via `SDL_GetGPUShaderFormats`, and reads the per-stage slots from `[EffectInfoSdl]`.
- **Push-style uniforms.** Uniform data is pushed with `SDL_PushGPU{Vertex,Fragment}UniformData` (at most 4 slots per stage) and re-pushed on every draw; the effect's public uniform optionals keep their last value to emulate the persistent-buffer semantics of the other backends. The 4-UBO-per-stage limit is enforced by the baker at bake time.
- **`ProjBuf`/`MainTexBuf` are caller-owned when set, renderer-derived otherwise.** `DrawBuffer` auto-fills `ProjBuf` from the renderer's current 2D ortho and `MainTexBuf` from the bound texture size **only when the caller has not already supplied them** (`_needX && !X.has_value()`), then `reset()`s just those two after the draw so the next 2D draw re-derives them. This mirrors the native Vulkan backend and is load-bearing for 3D: `ModelSprites`/`ModelInstance` set `ProjBuf` externally to the per-frame model projection before drawing a critter model to its atlas — unconditionally overwriting it with the 2D ortho projects the skinned mesh off-screen, so nothing rasterizes into the model atlas and 3D critters render as name-plates only (the "characters not drawn in SDL" bug). The other externally fed buffers (`EggBuf`, `ModelBuf`, …) are likewise only auto-derived behind `!has_value()` and keep their last value across draws.
- **Shares the engine-wide black-map fixes.** Because it reuses the same baked SPIR-V pipeline (baked with `precision highp float`) and the same epoch-based shader-time wrap in `EffectManager::PerFrameEffectUpdate`, the SDL_GPU backend inherits both Vulkan-only fixes (half-float overflow and `sin(large accumulated time)` NaN) and does not reproduce the black-map failure.
- **Point primitives, orientation, depth.** `POINT_LIST` is remapped to `TRIANGLE_LIST` (shaders lack `gl_PointSize`), mirroring the native Vulkan renderer. `IsRenderTargetFlipped()` is `false` and the ortho matrix uses the `[0,1]` depth convention. Depth targets use `D24_UNORM` when supported, otherwise `D32_FLOAT`. Max atlas size is fixed at 4096 (SDL_GPU exposes no texture-size query).

Failure to submit or wait marks every readback on that command buffer failed.
Subsequent `TakePixels()` polls throw instead of remaining pending or mapping
unconfirmed transfer bytes. Only a successful wait makes a blocking flush's
readbacks ready. After the renderer resumes, consumers can discard failed
requests and record new ones.

Validate SDL_GPU changes with a client scene launch under
`Render.ForceSDLGpu=True Render.RenderDebug=True` (Vulkan validation on the
Vulkan driver), confirming a visible map and GUI with no validation errors,
side by side against the default backend. Pin `Render.SDLGpuDriver` when the
acceptance claim is driver-specific.

## Render targets and client bridge

`Source/Client/RenderTarget.h` and `Source/Client/RenderTarget.cpp` are the client-side bridge from high-level drawing code to backend textures.

`RenderTargetManager` responsibilities:

- create render targets with optional depth and linear filtering;
- allocate backend `RenderTexture` objects through `IAppRender::CreateTexture()`;
- preserve/restore the previous backend render target while allocating and clearing a new target;
- maintain a render-target stack through `PushRenderTarget()` and `PopRenderTarget()`;
- clear the current render target;
- resize render targets;
- delete render targets and clear the stack;
- dump render-target textures for debugging.

`MapView`, `SpriteManager`, `ModelSpriteFactory`, and `ParticleSpriteFactory` all rely on render targets for map layers, light buffers, model/particle atlas rendering, hit testing, and offscreen composition.

The manager owns every target it creates; a `MapView` borrows its map, light and indoor-mask targets and releases all three in `OnDestroySelf()`. Destruction first flushes queued sprite draws while their textures are alive. Before deleting the indoor mask, `EffectManager::ClearIndoorMaskTexture()` clears only matching `IndoorMaskTex` borrows across all cached effects, including effects no longer selected for map flushing. Another live map's mask and the surrounding target stack remain intact. `GetRenderTargetCount()` counts manager-owned targets for lifecycle diagnostics, not backend memory or driver residency.

`Source/Tests/Test_ClientEntityLifetime.cpp` pins repeated release under default, disabled-mask and direct-draw settings (`MapViewRenderTargetsAreReleasedOnDestroy`) plus queued draws, cached effects, another live map and an outer target (`MapViewDestroyClearsOnlyItsCachedIndoorMaskReferences`). Hardware memory and visible map-transition acceptance remain separate checks.

`MapView::DestroyRenderTargets()` is shared by unload and the construction-failure guard; retained script handles do not delay target retirement. `ClientMapUnloadReleasesRenderTargetsWithRetainedHandles` and `ClientMapConstructionFailureReleasesRenderTargets` cover both boundaries. Immediate native buffer/pool retirement is described in [client lifetime](../runtime/client.md#map-unload-and-native-storage-lifetime).

When a local map is loaded, `View.MapRenderTargetScale` fixes the map, light, and indoor-mask target dimensions to the logical screen size multiplied by that scale (a value below `1` counts as `1`), plus a padding of one hex width and two hex lines. The engine clamps the size to the renderer's texture limit; views beyond the resulting target use multiple chunks.

The light target is composited only over the current chunk's drawn area, expanded by render-target padding and a one-eighth-chunk margin for shake and refractive sampling. `MapView::GetMapCompositeRect` supplies that bound to `FlushLight` and to [project layers](#map-drawing-order-and-project-layers) with a target of their own. In a zoomed-in view this avoids flushing the entire oversized light target while retaining the edge pixels the effects may read.

GUI hit testing is not part of the Engine. The project GUI library owns it together with any cache of its results; see [GUI Integration Boundary](../../how-to/runtime/gui.md).

Model-attached SPARK particle systems keep already spawned particles in their simulation space while the emitter follows the model attachment point. A non-identity root transform in the particle resource selects the position-plus-facing path instead of inheriting the full bone matrix; this keeps lingering particles world-stable during model movement while new particles spawn at the current attachment point. The model movement offset is subtracted in particle model space before camera rotation and projection so the setup-time positive offset and draw-time negative offset cancel for newly emitted particles.

### Map drawing order and project layers

The project decides when the map is drawn: a handler of `Game.OnRenderIface`
calls `Map.DrawMap()`, and `MapView::DrawMap` goes through the stages below.
Every event passes the map and the draw area, the rectangle in map pixels that
the pass covers. A view larger than the map render target is drawn in chunks,
and each chunk repeats all stages with its own draw area.

| Stage | What is drawn | Events |
| --- | --- | --- |
| Tiles | Layers `Tile` through `PreLight` into the cleared map target: floor tiles, static flat items, the hex grid | `OnRenderMap_BeforeTiles`, `OnRenderMap_AfterTiles` |
| Lighting | Light primitives into the light target, then that target over the map with `FlushLight` | `OnRenderMap_BeforeLighting`, `OnRenderMap_AfterLighting` |
| Flat sprites | Layers `AfterLight` through `FlatEnd` | `OnRenderMap_BeforeFlatSprites`, `OnRenderMap_AfterFlatSprites` |
| Standing sprites and roofs | Layers `NormalBegin` through `NormalEnd`, then `Roof` through `Last` | `OnRenderMap_BeforeSprites`, `OnRenderMap_AfterSprites` |
| Bounded-view fog | The mask of a [bounded view](#bounded-map-view-presentation), when the map has one | None |
| Map flush | The map target to the screen with `FlushMap` | `OnRenderMap_BeforeFlushMap`, `OnRenderMap_AfterFlushMap` |

`View.DisableLighting` skips the lighting stage together with its events. With
`View.MapDirectDraw` the map goes straight to the scene target, so the flush
stage and its events are absent. `OnRenderMap_Rebuild` is not a stage: it follows
a rebuild of the visible hexes, after which scripts attach their own map sprites
again.

Handlers of one event run from the highest priority to the lowest, so a later
handler paints over an earlier one. Until the flush, a position in the bound
target is the map position from `Map.GetHexMapPos` minus the origin of the draw
area.

Fog of war and other overlays of the whole view belong to the project. A client
[native extension](../../how-to/native-extensions.md) builds such a layer from
these parts:

- **Event.** A layer drawn in `Game.OnRenderMap_AfterFlatSprites` covers the lit
  ground and stays under standing sprites and
  [ground bands](#ground-bands-of-flattened-sprites). A layer drawn in
  `Game.OnRenderMap_AfterSprites` covers the whole map, roofs included, and stays
  under the bounded-view fog. With `Low` priority it also covers what handlers of
  normal priority draw in this event.
- **Render target.** Draw the shape into a target of the layer's own, so that
  overlapping primitives merge there and the effect gets the finished shape.
  `SpriteManager::GetRtMngr()` provides `CreateRenderTarget`, `PushRenderTarget`,
  `ClearCurrentRenderTarget` and `PopRenderTarget`. The target needs the size of
  the one bound in the event (`GetCurrentRenderTarget()`, `ResizeRenderTarget`),
  because the composite uses one rectangle for both. `SpriteManager::DrawPoints`
  takes the draw area of the event and converts map positions itself.
- **Composite.** `MapView::GetMapCompositeRect(draw_area, target_size)` returns
  the part of the target that the flush of the chunk can show, with the margin for
  shake and refraction. Pass it to `SpriteManager::DrawRenderTarget` as both the
  source and the destination, with alpha blending on. A composite of the whole
  target shades pixels that never reach the screen.
- **Effects.** The project ships its `.fofx` files in its own resource pack. Load
  them with `EffectManager::LoadEffect`, as `EffectUsage::Primitive` for the shape
  and `EffectUsage::QuadSprite` for the composite, or take a composite effect that
  a script registered under an `EffectType.Offscreen` subtype
  (`ClientEngine::GetOffscreenEffect`). `RenderTarget::SetCustomDrawEffect`
  selects it. One path is one shared effect, so write the script values of a layer
  (`EffectManager::SetEffectScriptValues`) right before its composite.
- **Lifetime.** Delete the target (`DeleteRenderTarget`) in `Game.OnFinish` at the
  latest, while `SpriteManager` is alive; doing it in `Game.OnMapUnload` frees the
  memory between maps. A [departed map](../runtime/client.md#departed-map) fires
  the same events when it is drawn, and `MapView::IsDeparted()` tells it from the
  current one.

Scripts can draw such a layer without an extension while the draw area fits the
logical screen: `Game.ActivateOffscreenSurface` binds a surface of the screen
size, and the rectangle form of `Game.PresentOffscreenSurface` composites it with
an offscreen effect. With `View.MapRenderTargetScale` above `1` the draw area of a
zoomed-out view is larger than that surface.

## Screen size, resolution, and letterboxing

Two distinct sizes drive client rendering:

- **Logical screen size** — `Settings.View.ScreenWidth/ScreenHeight`. This is the coordinate space the game renders in: the main render target `_rtMain` (`SpriteManager`), the projection matrix, and the GUI/ImGui display size all use it.
- **Backbuffer (framebuffer) size** — the actual output surface: the OS window's pixel size in windowed mode, the monitor size in fullscreen, or an embedded client's virtual render texture in the multi-client host.

The game always renders into `_rtMain` at the logical size; the final blit (`Renderer::SetRenderTarget(nullptr)` in the backends) then **stretches/upscales `_rtMain` with aspect ratio preserved** into the backbuffer (centered, with bars only when the aspects differ). This is deliberate: fullscreen must scale the chosen logical resolution up to the monitor without non-proportional distortion. When the two sizes are equal the blit is 1:1 with no bars. Accordingly `_rtMain` is sized to `GetScreenSize()` and is resized on the screen-size-changed event. Dispatchers are semantic: `OnScreenSizeChanged` fires only when the logical screen size changes, while `OnWindowSizeChanged` fires when the physical/host window changes.

While the main window requests a mouse grab, SDL confines the cursor to the rendered viewport in either window mode. The application applies grab requests immediately. Window or logical size changes, display scale changes, and regained focus schedule an update in the next input pass. The update converts the backbuffer rectangle to SDL window coordinates and clears the custom rectangle when the viewport fills the window or the grab ends.

Script offscreen surfaces (`Game.ActivateOffscreenSurface` / `Game.PresentOffscreenSurface`) also operate in the logical screen coordinate space, because scripts draw them while `_rtMain` is active. Pooled offscreen render targets must therefore be created at `SpriteManager::GetScreenSize()` and resized when the logical resolution changes before they are reused; otherwise effects such as monitor-noise GUI composition can clip content that moves outside the old resolution. `SpriteManager` applies its active scissor stack while flushing to these surfaces as well as to `_rtMain`, so a cropped GUI subtree keeps the same viewport boundary when it is wrapped in an offscreen effect.

### Windowed

Window pixel size and logical screen size are kept equal. Resizing the OS window raises `SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED`; while the main window is not fullscreen, that event writes `Settings.ScreenWidth/Height` from the new pixel size, fires `OnWindowSizeChanged`, and fires `OnScreenSizeChanged` only when those settings actually changed. `Game.SetResolution(w, h)` first updates the logical size through `SetScreenSize`, then resizes the OS window only when the client is neither fullscreen nor virtual; the following OS-window resize is treated as a window-size event only if it reports the same logical size, avoiding a second GUI/map screen-size refresh for the same resolution change.

### Fullscreen (borderless desktop)

The window uses `SDL_SetWindowFullscreenMode(window, nullptr)`, so the framebuffer is always the monitor size and cannot be resized to a sub-monitor resolution. A "resolution" in fullscreen is the **logical** render size: `Game.SetResolution` changes the logical size (`SetScreenSize`), and the backbuffer blit stretches/upscales that logical render to the monitor **with aspect ratio preserved**. Fullscreen startup, fullscreen toggles, and fullscreen `SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED` events update the renderer/backbuffer only; they must not overwrite `Settings.ScreenWidth/Height` or fire `OnScreenSizeChanged`, otherwise the selected logical resolution collapses to the monitor size and there is nothing left to stretch. `AppWindow::ToggleFullscreen()` marks the transition before calling SDL because SDL can queue the pixel-size event while the OS/window flags still appear to be in the previous mode. This is not a non-proportional stretch; bars are expected only when the selected logical aspect differs from the monitor aspect.

SDL documents that `SDL_SetWindowSize` has no effect while a window is fullscreen or maximized, so the engine must not rely on that call changing the live fullscreen framebuffer. For native non-virtual clients, `Game.SetResolution` still records the requested size as the pending windowed size while fullscreen. When the client leaves fullscreen, `SpriteManager::ToggleFullscreen()` applies that pending size to the restored window and then re-centers the window using the accumulated resolution delta. This preserves both rules: fullscreen presents as aspect-preserving stretch to the monitor, and returning to windowed mode uses the last selected resolution as the OS window size.

### Embedded clients in the multi-client host (virtual windows)

`ServerApp` can host several embedded clients (the `Single`/`Tile`/`Cascade` layouts, `Spawn Client`). Each embedded client is its **own engine instance** with its **own `GlobalSettings`** and a **virtual** `AppWindow` (`IsVirtual()`). A virtual window:

- keeps physical virtual-window size (`_virtualSize`, `GetSize()`) separate from logical client resolution (`_virtualScreenSize`, `GetScreenSize()`);
- renders game content into `_rtMain` at the logical size, then aspect-fits that render target into `_virtualRenderTex` at the physical virtual-window size;
- is composited by the host: `ServerApp` draws the client's virtual render texture aspect-fitted and centered into a per-client display rect (`SetDisplayRect`), and maps input back through that rect, `_virtualSize`, and the same aspect-fit content rect used for rendering so black bars do not skew client-local mouse coordinates.

Because each embedded engine owns its settings, a resolution change must update the **owning engine's** settings, not the host's. Virtual `AppWindow::SetScreenSize`/`GetScreenSize` store the logical size in `_virtualScreenSize`, while `SpriteManager::SetScreenSize` mirrors the new size into the embedded engine's own `Settings.ScreenWidth/Height` before the screen-size-changed handlers run. `SetResolution` skips `SetWindowSize` for virtual windows, and `SetScreenSize` does not mutate `_virtualSize`, so changing a client resolution no longer resizes the virtual render texture or the host layout. A standalone client has a single engine where the engine's settings and `App->Settings` are the same instance, so the real window handles it directly.

The client fires `OnScreenSizeChanged` after a resolution change. The project GUI library handles that event and lays its screens out again against the current `Settings.View.ScreenWidth/Height`. This is why both `_rtMain`/`GetScreenSize()` **and** the engine's own settings must reflect the new logical size: the render target controls what is drawn, the settings control where the GUI lays it out.

Local-map viewports recenter instantly on the chosen critter when their screen size actually changes. This keeps the player anchored after resolution changes in standalone clients, fullscreen logical-resolution changes, and embedded virtual clients. `MapView` must derive that size from the logical client screen size, not from the physical OS window/backbuffer size; fullscreen scaling is handled by the final render-target blit.

## Effects and shader data

Use [Effect Format](../../how-to/content/effect-format.md) and the generated
[effect-format reference](../../reference/effect-format/index.md) for `.fofx`
sections, pass/render state, vertex inputs, built-in resources, descriptor
conventions, baked artifacts, path-cache identity, script-value lifetime, and
authoring validation. This page owns how those effects participate in the
frontend/render pipeline.

`RenderEffect` owns standard buffers used by render paths:

- projection/main texture data;
- transparent egg parameters;
- sprite border parameters;
- time/random/script values;
- camera/model/model-texture/model-animation data.

`EffectManager` in `Source/Client/EffectManager.h` loads minimal/default effects, resolves script-selected effects, writes script-value buffers, and performs per-frame updates. Scripts can write one `ScriptValueBuf` float with `Game.SetEffectScriptValue(...)`, or write a contiguous range with `Game.SetEffectScriptValues(effectType, effectSubtype, valueStartIndex, values, valuesOffset = 0, valuesCount = -1)` to avoid repeated native calls when updating shader parameter blocks. Both APIs validate the selected effect, require the shader to declare `ScriptValueBuf`, and enforce the configured `EFFECT_SCRIPT_VALUES` range.

**Shader time is session-relative and wrapped.** `TimeBuf` (`FrameTime.x` / `GameTime.x`, seconds) is rebased to the first rendered frame and wrapped at 8192 s by `EffectManager::PerFrameEffectUpdate` — it is a periodic animation-phase input, not an absolute clock. The raw steady-clock time is seconds since OS boot (days-scale on long-running machines), and even session-relative time reaches 10^5–10^6 s on clients embedded into long-running servers; at such magnitudes fp32 `fract()`/hash/`sin` math degrades into visible stepping (high-frequency phases like `sin(t * 76)` break within a day) and the clock granularity eventually exceeds the frame delta. The fp32-exact wrap keeps granularity under 1 ms for any session length at the cost of a once-per-~2.3h phase pop, which consumers must keep on noisy/ambient math. Effects that feed the time into hash lattices should still wrap locally (`mod(p, period)` over the noise lattice); script-side accumulated effect clocks (e.g. weather anim clocks passed through `ScriptValueBuf`) need the same treatment — an fp32 accumulator that only grows will first quantize and then freeze once its ulp exceeds the per-tick increment.

When adding an effect feature, document whether the change belongs in:

- effect config parsing in `Rendering.cpp`;
- backend shader loading/drawing in the affected OpenGL, Direct3D, Vulkan, or
  SDL_GPU implementation;
- client effect selection/update code in `EffectManager`;
- map/client draw sequencing in `MapView` or `SpriteManager`.

### Minimal-profile base effects

The engine ships a fixed set of base effects under `Resources/Core/Effects/` (loaded as the default for each draw slot by the `LOAD_DEFAULT_EFFECT` table in `Source/Client/EffectManager.cpp`) plus a few bootstrap effects under `Resources/Embedded/Effects/` (compiled into the binary so the renderer can draw before external resource packs are mounted). Each `.fofx` opens with a top-of-file `#` comment header stating what the effect does, which slot uses it, and how it works.

These base shaders are deliberately written for the optional Direct3D feature level 9.3 profile: no `gl_FragCoord` / position-semantic reads, screen-space derivatives (`dFdx`/`dFdy`/`fwidth`), texture-size queries, or dynamic array/vector indexing. The baker emits GLSL 330, GLSL ES 300, Metal, and HLSL Shader Model 4.0, then compiles HLSL to `-dxbc` bytecode; an opt-in 9.3 bake adds `Aon9` for non-model effects. Keep an engine base effect minimal, as its `Profile: minimal` header records. The standard Direct3D path remains feature level 10.0 or newer.

Default slot → effect mapping (`Source/Client/EffectManager.cpp`): `Font`/`Iface`/`Generic`/`Critter` → `2D_Default`; `Roof`/`Tile`/`Flat` → `2D_NoDepth`; `Primitive` → `Primitive_Default`; `Light` → `Primitive_Light`; `FlushPrimitive`/`FlushMap`/`FlushLight`/`FlushRenderTarget` → the matching `Flush_*`; `SkinnedModel` → `3D_Skinned`; `ImGui` → the `ImGuiDefaultEffect` setting (`ImGui_Default`). `2D_WithoutEgg`, `3D_NormalMapping`, `Flush_Map_BlackWhite`, `Font_Default`, `Interface_Default`, `MapSprite_Contour_2px` and the `Particles_*` set are available effects selected per-draw / per-mesh / by the particle system rather than fixed slot defaults. `MapView` loads `Primitive_ViewAreaFog` itself for a bounded view area. `ModelShadow_Blur` has no script slot: the model sprite factory alone draws it for a blurred model shadow.

`FlushMap` is the boundary between the intermediate map render target and the completed viewport layer. Its RGB is already alpha-composited, so a map flush effect must neither multiply RGB by the render-target alpha nor propagate that intermediate coverage into the completed frame. Both `Flush_Map` and the optional `Flush_Map_BlackWhite` therefore write opaque output alpha (`1.0`); embedding-project `FlushMap` overrides must preserve the same contract. Generic `FlushRenderTarget` remains an RGBA-preserving blit because model, particle, GUI, and other offscreen surfaces still need their authored alpha.

A render target drawn with ordinary alpha blending keeps blending residue in its alpha channel, not coverage: each translucent layer lowers it. The server host presents every embedded client frame as an ImGui image drawn without blending (`RenderEffect::DisableBlending`, the same flag the client uses to present its own frame), so the window shows the same picture as the client frame instead of one darkened by that residue. Other ImGui output keeps normal blending, because there alpha is real transparency. The host brackets such images with `ImGuiExt::BeginOpaqueTextures` / `EndOpaqueTextures`, and the draw loop turns blending off for the commands between the markers.

An **embedding project that targets richer hardware** keeps its own advanced-profile copies in a resource pack that bakes *after* `Core`/`Embedded` under the same resource name, so the project copy shadows the engine base at runtime while the engine keeps the minimal fallback. The richer copy is free to use `gl_FragCoord`, derivatives, per-fragment lighting, and similar; the engine base is not.

## Per-effect depth state and the shared map depth buffer

Effects carry per-pass depth state parsed from the `.fofx` `[Effect]` block:

- `DepthWrite` (default `True`) → `RenderEffect::_depthWrite[pass]` (depth write mask).
- `DepthFunc` (default `Always`) → `RenderEffect::_depthFunc[pass]` (`DepthFuncType`: `Always`/`Never`/`Less`/`LessEqual`/`Equal`/`GreaterEqual`/`Greater`/`NotEqual`). Both `Rendering-OpenGL.cpp` and `Rendering-Direct3D.cpp` translate it (`ConvertDepthFunc`) and the backends diverge in NDC-Z (`[-1,1]` GL/GL-ES vs `[0,1]` D3D), so depth-dependent effects must be validated on both.
- `DepthVariants` (default `False`) → `RenderEffect::_depthVariants`. Opting in lets a **single draw** pick a depth state other than the declared one, through the `RenderEffect::DepthVariant` input field (`DepthVariantType`: `FromEffect`/`TestWrite`/`TestNoWrite`/`NoTestWrite`/`NoTestNoWrite`, where `Test` reuses the effect's own `DepthFunc` and `NoTest` replaces it with `Always`). This exists because transparent geometry can carry per-item depth intent that is orthogonal to the shader — a particle system stores a depth-test and a depth-write flag per emitter node — and encoding that as separate effect files multiplies with every other shader feature.

  The resolved state is addressed by a **slot** (`ResolveDepthVariantSlot`, `EFFECT_DEPTH_VARIANTS` = 4) so the backends can keep depth state in pre-built device objects: `Rendering-Direct3D.cpp` builds one `ID3D11DepthStencilState` per used slot, `Rendering-Vulkan.cpp` one pipeline per `(pass, primitive, blend, slot)`, `Rendering-SDLGpu.cpp` folds the slot into its lazy pipeline-cache key, and `Rendering-OpenGL.cpp` simply issues the resolved state. The resolver rejects a draw whose resolved slot was not built, so an unsupported override cannot silently disable depth in Direct3D, reuse a stale Vulkan pipeline, or diverge from the immediate OpenGL state. Because the slot encodes the *resolved* state rather than the requested variant, an effect that declares no variants can still use an equivalent requested state when it lands on the one slot its own state built. `RenderEffect::CanBatch` compares `DepthVariant`, so draws that resolve differently are not merged.

## The scene background snapshot

Content that refracts what is behind it cannot read the render target it is drawing into, so `SpriteManager::AcquireSceneBackground()` copies the current target into a target-sized render target of its own and hands back that texture. The copy is **lazy and at most once per direct-draw replay**: `DrawSprites` invalidates the snapshot before replaying its direct-draw sprites, and the copy happens only when a draw actually asks, so a frame with nothing refracting never pays for it. The blit is opaque — a refracting draw wants the colours behind it, not another blend of them.

A refracting effect reads the copy through `RenderEffect::BackgroundTex`, the second-texture slot alongside `MainTex` and `IndoorMaskTex`, bound the same way in all four backends and declared in a shader as `BackgroundTex`. The snapshot keeps whatever orientation its source target has, so the shader flips the screen-space lookup for a flipped one rather than the copy being re-oriented.

Particle runtimes reach it through `ParticleRuntimeServices::SceneBackgroundProvider`, a callback pulled at the draw that needs it rather than a value pushed into every `Setup`. An `Unavailable` result means there is no scene to refract — an ordinary offscreen atlas, for instance — and the runtime fails closed instead of refracting an empty target.

Model-attached particle runtimes get no provider. A model and its particles draw
into the model's atlas frame, which has no scene behind it, so a distortion
attachment retires there instead of refracting an empty target.

## Per-draw face culling

The caller sets `RenderEffect::CullMode` for each draw. Its `CullModeType` values
are `None` (the default), `Back` and `Front`. `RenderEffect::CanBatch` compares
this mode to keep draws with different culling separate. Model assembly also
keeps intact meshes (`Back`) and meshes opened by cuts (`None`) in separate
batches. A particle runtime that stores a culling mode per emitter node sets
the matching mode per draw. Effekseer supports `Front`, `Back` and `Double`.

Backends that bake the rasterizer state into a device object build one per mode the effect can be drawn with, so an effect declares `CullVariants = True` in its `[Effect]` block to pay for them: `Rendering-Direct3D.cpp` builds one `ID3D11RasterizerState` per mode, `Rendering-Vulkan.cpp` one pipeline per `(pass, primitive, blend, depth slot, cull mode)`, `Rendering-SDLGpu.cpp` folds the mode into its lazy pipeline-cache key, and `Rendering-OpenGL.cpp` issues `glCullFace` directly. `RenderEffect::ResolveCullMode()` is the single choke point: it throws when a draw asks for a mode the effect never built, because a backend that quietly skipped the missing object would drop the draw (Vulkan) or fall back to a different mode (Direct3D) instead of reporting the mismatch. Counter-clockwise is the front face on every backend.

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
- Roof tiles (`IsRoofTile`) are ordinary floor tiles given a fixed positive `Elevation` (`Geometry.MapRoofElevation`): the projection raises their screen position onto the building's wall tops (the engine still auto-hides the roof group whose `RoofNum` the camera is inside). A roof is just a tile lifted in screen Y — the flat tile/roof sub-hex XY anchor now lives on the `BaseTile` prototype's `Offset`, not on the former per-side `Geometry.MapTileOffs*`/`MapRoofOffs*` settings (removed); the roof-particle and mapper tile-preview paths read the same `Elevation` instead of the old 2D roof offset. The **roof draw-order range (`Roof..Last`) is rendered as a separate trailing pass** (`MapView::DrawSpriteLayers` draws `NormalBegin..NormalEnd` with the `Generic` effect first and `Roof..Last` with the `Roof` effect last): everything below it — including the in-scene particles each sprite pass replays at its end — is drawn first. Like floor tiles, roofs do not touch the depth buffer (`Effects.Roof` → `2D_NoDepth.fofx`, `DepthWrite = False` + `DepthFunc = Always`): being drawn last and never depth-tested, the roof layer always paints on top of the building regardless of the scene depth buffer, and being depth-write-free it never clips anything drawn after it.
- Particle effects (`Particles_*.fofx`) declare `DepthFunc = LessEqual` + `DepthWrite = False`: tested against scene depth so they are occluded by closer geometry, without occluding each other. The colour variants (`Particles_Color*.fofx`) additionally declare `DepthVariants = True`, because a particle runtime whose format stores depth-test/depth-write per emitter node selects the matching variant per draw. All colour and distortion `*Atlas` fragments discard final alpha at or below `1/255`, so a node that opts into depth writing cannot turn transparent or filter-fringe atlas texels into invisible occluders. They also read `ParticleSamplingBuf`, whose `.x` snaps the sampled coordinate to the texel centre: filtering is a per-atlas property here (`Render.AtlasLinearFiltration` applies to every atlas) but a per-node one in particle formats, and a bilinear fetch at a texel centre returns exactly that texel, so a node can get true point sampling from a linearly filtered atlas without a second atlas. The `*Atlas` variants additionally read `SpriteBorderBuf` and address the whole coordinate inside that atlas sub-rectangle, tiling or clamping as `ParticleSamplingBuf.y` says: neither a hardware wrap mode nor hardware clamping can serve a shared atlas, because both would reach into neighbouring entries. A runtime whose format supplies raw per-node coordinates therefore draws through the `*Atlas` variants exclusively; the non-atlas variants are for SPARK, which supplies final atlas coordinates and explicitly binds the neutral sampling buffer before every draw.
- Model effects (`3D_*.fofx`) use `DepthFunc = LessEqual` + `DepthWrite = True` inside the model's scratch frame, where the mesh occludes itself; on the map the model is the atlas quad of a standing sprite.
- `OnRenderMap_AfterSprites` fires after the last sprite pass, before the bounded-view fog and the map flush; [the drawing order](#map-drawing-order-and-project-layers) lists every stage with its events. Scripts that need entity debug markers should iterate the relevant visible `Item`/`Critter` objects, combine `Map.GetHexMapPos(entity.Hex)`, `entity.GetSpriteOffset()`, and `entity.Elevation`, then subtract the event draw-area origin; this keeps selection/filtering in scripts without depending on transient sprite instances.
- **Entity contours/outlines are script-driven, not native.** There is no engine contour pass. The Engine ships the `MapSprite_Contour_2px.fofx` effect; the `Contour` colour property and the drawing script belong to the embedding project. Such a script, compiled for the client and the mapper, keeps a cache of entities whose `Contour` is non-zero and, on `OnRenderMap_AfterSprites`, draws each via `Map.DrawEntitySprite(entity, contourEffectSubtype, colour, padding)` (a dilated silhouette in the contour effect, then the sprite on top so only the rim shows). The mapper's selection outline uses the same path — it sets the selected entity's `Contour` property (the property is registered for the mapper because `Client` entity registration includes the mapper target) rather than any native call.

The ordinary map pass skips a sprite whose current alpha is zero, while `Map.DrawEntitySprite` can still draw that sprite with an independent effect and color. Explicitly hidden sprites remain hidden in both paths. Alpha changes therefore do not leave a recreated sprite permanently hidden.

## Direct-to-scene sprites

A `Sprite` may override `IsDirectDraw()` to render its own geometry **straight into the current scene render target** (with the shared depth buffer) instead of being batched as an atlas quad. Because such a sprite uses its own shader (not the sprite batch's), drawing it at its interleaved draw-order position would split the sprite batch around every one. Instead `SpriteManager::DrawSprites` **collects** direct-draw sprites during the batch loop and replays them in a single `Sprite::DrawInScene(scene_pos, depth, tint)` pass (a `const` method, like `FillData`) *after* the whole sprite batch is flushed — so the batch stays intact. Opaque sprites write depth (`DepthFunc = Always`, `DepthWrite = True`) and direct-draw transparents only test it (`LessEqual`, `DepthWrite = False`), so scene occlusion comes from the shared depth buffer. Direct-draw anchors use the projected `hex + HexOffset + SpriteOffset/TweakOffset + Elevation` map position, deliberately excluding viewport-only `field.Offset`, and keep only a single computed anchor-bias step instead of inheriting their late draw order; otherwise `DrawOrderType::Particles` would become depth-closer than critters/scenery before the particle geometry itself is even considered.

`ParticleSprite` supports **two render types**, chosen per particle system by the `SparkQuadRenderer` `draw in scene` `.spark` attribute (`ATTRIBUTE_TYPE_BOOL`, default false — alongside `draw size`):

- **Atlas type** (default, `draw in scene` absent/false): `Update()` advances simulation independently, then refreshes the offscreen atlas (`ParticleSpriteFactory::DrawParticleToAtlas`) at the configured animation cadence; the sprite is drawn as a flat batched quad. `IsDirectDraw()==false`.
- **Scene type** (`draw in scene = true`): `IsDirectDraw()==true`; `Update()` advances simulation even when the sprite is not visible, and `DrawInScene` refreshes the current scene transform without advancing frame time before rendering directly into `_rtMap` through the map view-proj. Particles therefore keep their lifetime offscreen and depth-sort against scene geometry instead of being baked to a flat sprite.

`ParticleSprite::Play()` respawns its backend-neutral `ParticleSystem` before starting updates. The facade delegates through `ParticleRuntimeSystem`; renderer-facing code contains no SPARK/Effekseer dispatch or unnamed default branch. One-shot SPARK systems can therefore be replayed after `Game.PlaySprite(...)` or after `AnimFree`/`AnimLoad` cache reuse.

Initial loading and switching from atlas to scene mode establish identity World
before simulation. `DrawInScene` later supplies the map projection, so nodes
that retain their birth placement cannot inherit atlas-frame translation.
Atlas mode keeps the orthographic transform from `ComputeSpriteFrame`.

Live render bounds and rebasing of already emitted particles are backend capabilities behind the same facade. Both backends start from the baked extent (SPARK from the `.spk` `bounds` attribute, Effekseer from the `.efk` bounds trailer). Effekseer extends the transformed baked extent with the measured geometry of its live instances. Both backends rebase already emitted particles: SPARK shifts the particles themselves, and Effekseer translates the effect root by an accumulated base offset.

Seeded respawn is deterministic per particle-system instance in both bundled
runtimes. Effekseer applies the seed to its manager handle. Each
`SparkParticleRuntimeBackend` owns an explicit `SPKContext` containing its IO
registry, default zone, and ambient generator state. Every loaded SPARK graph is
bound to that context before attribute import. Each `SparkParticleRuntimeSystem`
retains its own generator state and temporarily binds it to the owning context
while cloning, prewarming, or updating, so interleaved effects and separate
engine instances cannot perturb a seeded effect's sequence.

`SparkExtension.h` exposes only the backend facade, forward declarations, and
plain renderer data helpers. The SPARK headers, `SparkQuadRenderer`, and its
render-buffer adapter remain private to `SparkExtension.cpp`; Mapper and baker
inspect renderer properties through the data helpers instead of depending on
the concrete renderer type.

`ParticleSystem::SetScale()` updates the cached neutral runtime setup,
reapplies it with a zero-delta transform refresh, and forces an atlas redraw
without respawning or resetting elapsed time. The same contract therefore
applies to atlas and direct-scene sprites and to every enabled particle runtime.

The same sprite and direct-scene paths also host the core-only Effekseer
runtime. Effekseer renderer interfaces are used as evaluated-data callbacks,
not graphics backends: FOnline copies callback values, builds its own
`RenderDrawBuffer`, selects its own `RenderEffect`, and submits through the
normal renderer abstraction. This keeps Mapper and game preview on one path and
requires no Direct3D/OpenGL/Vulkan/SDL GPU code from Effekseer.

The callback collectors fail closed on malformed callback
topology. They enforce both the fixed supported-instance hard limit and the
exact instance count declared by `BeginRendering` (`BeginRenderingGroup` for the
strip families, whose geometry is per instance group rather than per node);
subsequent `Rendering` calls cannot append more instances than that declaration,
and a strip additionally requires its instances to arrive in chain order, because
the band is stitched by instance index. Ring packets copy
the evaluated outer/center/inner shape and color values, reproduce the upstream
eight-vertex/twelve-index segment topology and angular fades, and preserve
Z-sort order while splitting large geometry at 64,000 vertices for 16-bit index
builds. Both collectors Z-sort a lightweight index permutation and then
materialize the reordered instances, rather than sorting the instance-snapshot
vectors in place: the snapshots embed `alignas(16)` Effekseer SIMD members, and
`std::stable_sort` on an over-aligned element type instantiates
`std::aligned_storage` with an extended alignment that the standard library
rejects. The stable order over the permutation keeps the draw order
deterministic.

**Distortion nodes** refract the scene instead of drawing their own colour: the red and green channels of their texture are a displacement in the *particle's own plane*, and the fragment samples the background snapshot at the displaced position, keeping the texture's alpha so the particle's shape still masks the refraction. Reproducing that faithfully needs the plane per vertex — a rotated or freely oriented particle has its own, and deriving it from screen axes would rotate the refraction wrongly — so these draws use the model vertex layout, which already carries a tangent and a bitangent, rather than widening the 2D vertex. The displacement intensity and the background's orientation travel in the reserved `ParticleSamplingBuf` channels. Only the sprite family refracts; the other families reject the material when the effect loads, so an effect that cannot be drawn is never accepted and then seen to vanish.

**Model nodes** draw a mesh per instance instead of a generated shape. The `.efkmodel` payload is loaded through an `Effekseer::ModelLoader` implementation, but the vendored parser trusts its byte counts and face indices, so the engine first validates the complete payload and enforces structural budgets (64 MiB, 4096 frames, 64000 vertices and 21333 faces per frame). Only then does the core parse it. The renderer folds each instance's transform into the mesh vertices, exactly as the other families bake their geometry into world space. That keeps model particles on the same frontend draw-buffer path, atlas addressing and batching as every other particle draw; the node's culling mode travels as the draw's `CullMode`, and an animated mesh selects its frame by the instance time modulo the frame count.

**Ribbon and Track (strips)** share one geometry builder, because they differ only
in how a single cross-section of the band is produced: the builder turns a chain of
per-instance width triples (left edge, centre, right edge, with the colours at them)
into two quad strips meeting on the centre line, stretches the texture along the
whole chain, resolves the colour texture, publishes the atlas addressing flags, and
chunks against the same vertex budget the Ring path uses. A Ribbon transforms the two
authored edge offsets by the instance matrix, or - when the node is viewpoint
dependent - spreads them around the emitter's own up axis so the band keeps facing
the camera. A Track centres each cross-section on its instance, spreads it across the
direction of travel (averaged at interior joints so the band does not kink), and
interpolates width and colour from the head and tail values toward the middle ones.
Sub-parameters the builder does not implement - spline smoothing, tiled strip UVs,
trail smoothing, view offset, left-handed strips, non-Default track materials, and
Z-sorting, which would reorder the instances the chain is stitched from - are
rejected before a vertex is built. Note that a ribbon's `Positions[2]`/`[3]` are read
only by the spline path and arrive uninitialised, so nothing may validate them.

`Source/Tests/Test_EffekseerParticleRuntime.cpp` carries self-contained cooked
fixtures that exercise the real Effekseer callback-to-FOnline-draw-buffer path
without a stock Effekseer graphics backend. The legacy fixture verifies
fixed-seed determinism, repeated fixed-step generation, multi-instance
callback-to-draw topology, generated quad geometry and index order, and
atlas-remapped UV coordinates. A project-authored Effekseer 1.80.5 fixture
additionally verifies that cooked `None`, `NormalOrder`, and `ReverseOrder`
Sprite Z-sort modes reach the callback and produce the expected quad depth
order. A modern SKFE/1810 upstream TestData fixture verifies deterministic Ring
topology, radii, UVs and index order, all three Ring Z-sort modes, and chunking
across the 64,000-vertex safety budget that prevents 16-bit index overflow. The
strip fixtures are compiled from project source inside the test instead of cooked,
because a strip only becomes geometry once several instances of one group are alive
together; they pin the two-quads-per-segment structure, the shared centre line, chain
continuity, the stretched UV assignment, the band width, and the viewpoint-dependent
orientation.

The callback adapter accepts the Default material with one color texture and the
distortion material. A Default-material node may omit the texture and then draw
against a renderer-owned white pixel so
their vertex colors still match Effekseer. `Clamp` and `Repeat` wrapping are both
accepted and resolved in the shader against the published atlas sub-rectangle,
for any UV value; only `Mirror` is rejected. A node's requested Linear/Nearest
mode need not match the atlas: `Nearest` from a linearly filtered atlas is served
by snapping to the texel centre per draw. Modern editor exports may retain a
non-zero distortion-intensity value while the Default material has distortion
disabled; that dormant value is ignored. An active distortion material is
accepted on Sprite nodes only, in builds with `FO_ENABLE_3D`, and needs a finite
intensity and a distortion texture. Other node families reject it.

Effekseer sprites always use the scene type. Direct-scene prewarm is queued
until the first `DrawInScene` after `Setup` has supplied the current map
transform. `ParticleSprite::Update()` does not advance the system while that
request is pending; Effekseer then advances exactly one second and resets the
wall-clock update origin, avoiding a second advance for time spent offscreen
before the first draw. `RefreshRenderTransform()` then performs only an
Effekseer zero-delta transform refresh before drawing; it never enters the
forced first-tick path used by ordinary scheduled simulation.

The flag flows `SparkQuadRenderer::GetDrawInScene()` → `ParticleSystem::GetDrawInScene()` → `ParticleSpriteFactory::LoadSprite`. Model-bone particles (`ModelInstance::RunParticle`) are a separate path and ignore this attribute.

Map models always take the cached atlas-sprite path: `ModelSprite::Update()` poses the
model, refreshes its atlas frame at the animation cadence, and the sprite batch draws the
frame like any standing sprite. The frame can therefore be cut into
[body strips](#strips-of-multihex-critters) and [ground bands](#ground-bands-of-flattened-sprites)
like a bitmap. Model-bone SPARK and Effekseer particles draw into the same frame with the
projection of the root frame. The former `Render.ModelDirectDraw` setting, which drew
visible map models straight into the scene, is retired: a configuration that still names
it fails while the settings load, instead of keeping it as an unused custom setting.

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

**World scale.** `Render.ModelProjFactor` is the screen px per 3D world unit and is shared by 3D models and in-scene particles. The Engine default is `40.0`; an embedding project may override it consistently for both systems. **1 world unit = 1 hex = 1 m** remains the authoring metric, but the pixel projection factor does not have to equal `MAP_HEX_WIDTH`. A scene-type system that emits within a radius of N units therefore spans N hexes on the ground, matching 3D models authored to the same scale. See [Particle Format And Runtime](../../how-to/content/particle-format.md#runtime-contract) for the complete backend-neutral particle route.

## Embedding-project practices

Current embedding projects demonstrate useful composition patterns, but their
specific settings, effect names, scripts, and acceptance evidence remain
project-owned:

1. Keep every `Render.Force*` selector false in the ordinary shipping profile.
   Add narrow backend sub-configs or launch recipes for diagnosis and
   cross-backend acceptance; set exactly one force selector in each recipe.
2. Do not copy an older project's render block into a current project. Start
   from the settings generated for the pinned Engine revision, then review each
   override. Backend selectors and model/layout settings have changed over
   time, so an old `.fomain` is migration evidence, not a template.
3. Put richer, project-owned shaders in a resource pack ordered after the
   Engine `Core`/`Embedded` packs. Shadow the same resource name only when the
   project intentionally replaces a minimal base effect, and preserve the
   slot's alpha, depth, descriptor, and uniform contract. These are
   advanced-profile overrides, not changes to the Engine fallback.
4. Treat `Render.ModelProjFactor` as one project-wide authoring decision shared
   by models and in-scene particles. Changing it is a visible content-scale
   migration; validate representative creatures, attachments, effects, hit
   areas, and map occlusion together.
5. Keep logical resolution policy, available settings choices, project effect
   slots, offscreen composition, contours, and accessibility/visual acceptance
   in project docs and tests. The Engine supplies the mechanics but cannot
   certify a game's UI or art direction.
6. Qualify every renderer/driver that a release claims. A clean default-backend
   scene does not prove Vulkan, SDL_GPU, WebGL, or a specific SDL_GPU driver;
   record the exact selector, driver, platform, scene, logs, and screenshot or
   interaction evidence.

## Platform packages and BuildTools relationship

`BuildTools/cmake/stages/Packages.cmake` participates in package target generation. Platform package workflows decide which app/runtime artifacts are packaged, but renderer/backend availability still comes from configured source, compile definitions, third-party dependencies, and platform toolchains.

Keep these boundaries clear:

- frontend source defines what the engine can do;
- CMake/BuildTools decide which apps/backends/platform packages are built;
- embedding-project presets choose concrete configurations;
- platform docs explain how to debug the resulting package.

Do not document one embedding project's generated target names as universal engine target names.

## Frontend/rendering validation tests

Use `Source/Tests/Test_Rendering.cpp` as the smallest current engine-local test
surface for renderer API behavior that should not require a real GPU. The
`NullRenderer` case covers texture read/write/clear, draw-buffer upload and
effect draw, and rejection of an unbuilt depth variant. Atlas packing and dump
geometry live in `Test_TextureAtlas.cpp`; matrix/depth projection lives in
`Test_Geometry.cpp`; model, image, and particle suites own their respective
runtime paths.

The `NullRenderer` requested-region sections check row layout, the request-time snapshot, bounds, and exactly-once transfer. `Test_ClientEngine.cpp` contains `ModelSpriteHitTestReadsItsMaskFromTheAtlas`, covering CPU-mask reuse and redraw refresh. That fixture requires `FO_ENABLE_3D` and does not depend on a scripting backend. Neither fixture validates fence timing or visible picking on a GPU backend.

Native tests prove backend-neutral invariants, not a GPU implementation. Pair
them with a visible target-specific route for every affected implementation:
Null/headless, OpenGL/WebGL, Direct3D, Vulkan, and SDL_GPU. Direct Metal has no
implemented route and cannot produce acceptance evidence.

## Resource ownership

`ResourceManager` owns sprite factory registration, extension dispatch, copyable templates,
failed-path memoization, invalidation and retries. `SpriteManager` owns rendering, atlases,
batching and live sprite updates. `FileSystem` owns mounted sources and raw file reads.
Factories retain model/particle textures for borrowed renderer callbacks; there is no shared
texture cache.

Construct `SpriteManager` before `ResourceManager`, then `CritterFramesCache` and
`FontManager`; destroy them in reverse order. Factories receive both managers. ResourceManager
subscribes to begin-scene updates, which run before live sprite updates, and to low-memory cleanup. It detaches both callbacks before destroying its caches
and factories; `ClientEngine::Shutdown` also detaches them explicitly.

`CritterFramesCache` caches project-resolved directional sheets and animation tags.
Mutable critter preview models belong to `MapperEngine`. Neither owner chooses project
filenames, animation identifiers or frame-splice rules.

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
as vertical strips of one picture. Each strip is a separate map sprite whose
footprint hex controls sorting and the transparent egg. This keeps a wide prop
correctly ordered against critters and walls beside its far end.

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
- the strip's own light sample from `Field::Light`;
- the transparent-egg eligibility of `IsCutByTransparentEgg`.

At each shared edge, `GetLitSpriteColors` averages the light of the two
adjacent strips' resolved `ItemStrip::Hex` values. Both sides use the same pair
even where the footprint turns or the two hexes differ in both coordinates.
The two outer edges use the neighbour selected by the item's `Corner`. If that
neighbour falls outside the map, the outer edge uses the strip's own light.
`NoLightInfluence` still disables vertex lighting. Wide scenery without sprite
geometry can use [lighting along its row](#light-of-wide-scenery).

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

### Light of wide scenery

A picture lit by one hex and its neighbours gets one brightness over its whole
width. Scenery made of several wide pictures side by side then shows vertical
edges at night. `MapView::SetupSpriteLightRow` gives a static standing item that
is not a wall, has no sprite geometry and is wider than two hexes the light of
every hex of its row under the picture (`MapSprite::GetLightRow`, the column of
the first one in `GetLightRowFirst`). `SpriteManager::DrawSprites` cuts such a
picture at the hex centres and changes the light evenly between them. Pictures
of one row therefore have the same colour at their common edge. Sorting, depth,
hit testing and the transparent egg still use the item's own hex. `SetLight`
drops the row. A picture without a usable atlas region keeps the light of its hex.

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
between `BeforeFlatSprites` and `AfterFlatSprites`. Ground bands of dynamic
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

`MapSprite::SetGroundBand(rowShift, firstShift, lastShift, sortShift)` sets the
vertical clip and the sort key of a band. The band of shift `k` covers the map rows
`[k * L + H / 2 - L, k * L + H / 2)` from the hex center, where `L` is
`MAP_HEX_LINE_HEIGHT` and `H` is `MAP_HEX_HEIGHT`: it ends at the lower edge
of the hexes of its row, so the feet of a standing sprite inside its own hex
are never covered by the band of the next row. The first and the last band are
open, so a later animation frame of another size is still drawn whole. The
range is held relative to the hex center raised by the sprite elevation;
`GetClipY` returns it and `GetClipMapY` resolves it to map coordinates. The key
is the standing key of `MakeDrawOrderPos` with the row of the origin hex plus
`sortShift`, which is `k` unless the band is raised; it is rejected for other
draw orders and for a row above the map.

The foot of a large standing picture, such as a rock, can go several rows below
the hex it sorts by, and those rows can hold free hexes. A body there lies on
the foot, but its bands of the rows above that hex would go under the picture
and cut the body. `MapView::GetGroundBandFloor` looks for a static standing item
whose picture has opaque pixels under the middle of the body two or more rows
in front of the item's own row, and no farther than the row of the body. Every
band above the row next to that item then sorts by that row, so it is drawn over
the item. The rule raises a band no higher than the origin row. A foot of one
row does not count, so a wall still hides the part of a body that lies behind
it. Items with sprite geometry are skipped, because their strips sort by the
hexes they stand on, and so are movable items, because bands are not made again
when an item moves. A critter standing beside the item on a row above the raised
one is drawn under the raised bands.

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
sprites keep the order they ask for and are never cut. An overlay drawn in
`OnRenderMap_AfterFlatSprites` lies under the ground bands, so corpses and loot
paint over it.

## Validation checklist

When changing frontend or rendering behavior, verify:

- `Application` init still works for graphical, headless, and test/tool flows.
- Input changes preserve `InputEvent` invariants and client script event mapping.
- Touch/gamepad changes are platform-neutral unless clearly guarded.
- Renderer changes are tested on the affected backend: Null/headless,
  OpenGL/WebGL, Direct3D, Vulkan, or SDL_GPU. Do not count the direct Metal
  placeholder as implemented coverage.
- Render-target changes preserve stack push/pop behavior and previous-target restoration.
- Texture orientation changes account for `IsRenderTargetFlipped()` differences
  between OpenGL (flipped) and Direct3D/Vulkan/SDL_GPU (not flipped).
- Effect changes document config parsing, shader files, and script-value buffer implications. On Vulkan, confirm shader resources follow the set-0-UBO / set-1-sampler descriptor-set contract.
- Web changes cross-link to [Web Build, Packaging, and Browser Debugging](../../how-to/platforms/web-debugging.md); Android
  changes cross-link to [Android Build, Packaging, and Device Debugging](../../how-to/platforms/android-debugging.md);
  native attach/debug changes cross-link to [Native, AngelScript, and Managed Debugging](../../troubleshooting/debugging.md).

Roof groups are rebuilt lazily after roof coverage changes, including dynamic insertion, removal and movement. Queries and map rebuilding call `EnsureRoofNums`; unchanged frames do not scan the entire map. The last hex passed to `SetHiddenRoof` is retained and resolved again after renumbering, so splitting or merging a group does not hide an unrelated roof. Roof lattices start at each actual tile anchor, including odd coordinates.
