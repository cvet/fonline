// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ParticleViewer.h"

#include "AgentHost.h"
#include "Application.h"
#include "ImGuiStuff.h"
#include "ParticleSprites.h"
#include "VisualParticles.h"

#if FO_HAVE_AGENT_VIEWERS
FO_DISABLE_WARNINGS_PUSH()
#include <json.hpp>
FO_DISABLE_WARNINGS_POP()
#endif

FO_BEGIN_NAMESPACE

// Preview surface: the same for every effect so silhouettes stay comparable
// between takes
static constexpr isize32 PREVIEW_SIZE {512, 512};

// Fixed screen point the effect root (its ground anchor) is pinned to. Kept
// below the middle so an effect that rises from the ground has headroom above
static constexpr ipos32 ROOT_ANCHOR {PREVIEW_SIZE.width / 2, PREVIEW_SIZE.height * 2 / 3};

// Faint cyan so the ground crosshair reads as a reference without competing with
// the effect drawn over it
static constexpr ucolor ROOT_CROSSHAIR_COLOR {100, 200, 220, 110};

// Overlay colour, drawn over the effect so it stays legible
static constexpr ucolor DRAW_RECT_COLOR {90, 220, 90, 200}; // full sprite draw frame

static constexpr float32_t MIN_ZOOM {0.25f};
static constexpr float32_t MAX_ZOOM {8.0f};
static constexpr float32_t ZOOM_WHEEL_STEP {1.15f};

// Degrees of effect facing per pixel of held-LMB horizontal drag over the preview
static constexpr float32_t DIR_DRAG_SENSITIVITY {0.5f};

// Ortho depth half-range used while drawing a draw-in-scene effect, wide enough
// that a magnified effect is not clipped by the near/far planes
static constexpr float32_t SCENE_DEPTH_HALF {64.0f};

template<size_t Size>
static auto InputBufferView(const array<char, Size>& buffer) -> string_view
{
    auto end {std::find(buffer.begin(), buffer.end(), char {0})};
    return {buffer.data(), numeric_cast<size_t>(std::distance(buffer.begin(), end))};
}

ParticleViewer::ParticleViewer(ptr<BaseEngine> engine, ptr<SpriteManager> spr_mngr, ptr<ResourceManager> res_mngr) :
    _engine {engine},
    _sprMngr {spr_mngr},
    _resMngr {res_mngr}
{
    LoadSettings();
}

ParticleViewer::~ParticleViewer() = default;

void ParticleViewer::LoadSettings()
{
    FO_TRACE_ZONE(Editor);

    // The ImGui context may not exist yet (a headless host constructs the viewer without UI), so the saved
    // layout is only remembered here and applied lazily on the first Draw, when a context is guaranteed
    _pendingImguiLayout = _settings.GetString("ImGuiLayout");

    _zoom = numeric_cast<float32_t>(_settings.GetFloat("Zoom", _zoom));
    _dirAngle = numeric_cast<float32_t>(_settings.GetFloat("DirAngle", _dirAngle));
    _seed = numeric_cast<int32_t>(_settings.GetInt("Seed", _seed));
    _looped = _settings.GetBool("Looped", _looped);
    _prewarm = _settings.GetBool("Prewarm", _prewarm);
    _drawRoot = _settings.GetBool("DrawRoot", _drawRoot);
    _drawDrawRect = _settings.GetBool("DrawDrawRect", _drawDrawRect);
    _showWireframe = _settings.GetBool("ShowWireframe", _showWireframe);

    // Re-open the last previewed effect, but only if that resource still exists, so a removed/renamed file never
    // surfaces as a selection error on startup
    string last_path {_settings.GetString("SelectedPath")};

    if (!last_path.empty()) {
        RefreshResourceList();

        if (std::ranges::find(_resourcePaths, last_path) != _resourcePaths.end()) {
            SelectParticle(last_path);
        }
    }
}

void ParticleViewer::SaveSettings()
{
    FO_TRACE_ZONE(Editor);

    if (auto ctx {make_nptr(ImGui::GetCurrentContext())}) {
        size_t ini_size {0};

        if (auto ini_data {make_nptr(ImGui::SaveIniSettingsToMemory(&ini_size))}) {
            _settings.SetString("ImGuiLayout", string_view(ini_data.get(), ini_size));
        }
    }

    _settings.SetFloat("Zoom", _zoom);
    _settings.SetFloat("DirAngle", _dirAngle);
    _settings.SetInt("Seed", _seed);
    _settings.SetBool("Looped", _looped);
    _settings.SetBool("Prewarm", _prewarm);
    _settings.SetBool("DrawRoot", _drawRoot);
    _settings.SetBool("DrawDrawRect", _drawDrawRect);
    _settings.SetBool("ShowWireframe", _showWireframe);
    _settings.SetString("SelectedPath", _selectedPath);
}

void ParticleViewer::Draw()
{
    FO_TRACE_ZONE(Editor);

    if (!_pendingImguiLayout.empty()) {
        ImGui::LoadIniSettingsFromMemory(_pendingImguiLayout.c_str(), _pendingImguiLayout.size());
        ImGui::GetIO().WantSaveIniSettings = false;
        _pendingImguiLayout.clear();
    }

    if (!_visible) {
        return;
    }

    ImGuiWindowFlags window_flags {0};
    bool keep_open {true};

    if (_fillViewport) {
        auto viewport {make_ptr(ImGui::GetMainViewport())};
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        window_flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings;
    }
    else {
        ImGui::SetNextWindowSize({720.0f, 620.0f}, ImGuiCond_FirstUseEver);
    }

    // A viewport-filling window has no close button, so it must not be handed a
    // visibility flag it could never turn back on
    if (!ImGui::Begin("Particle Viewer", _fillViewport ? nullptr : &keep_open, window_flags)) {
        ImGui::End();
        return;
    }

    if (!_fillViewport) {
        _visible = keep_open;
    }

    if (ImGui::BeginChild("Particles", {260.0f, 0.0f}, ImGuiChildFlags_Borders)) {
        DrawResourceList();
    }

    ImGui::EndChild();

    ImGui::SameLine();

    if (ImGui::BeginChild("Preview", {0.0f, 0.0f}, ImGuiChildFlags_Borders)) {
        DrawPreview();
    }

    ImGui::EndChild();

    ImGui::End();
}

void ParticleViewer::RefreshResourceList()
{
    FO_TRACE_ZONE(Editor);

    if (_resourcesIndexed) {
        return;
    }

    _resourcesIndexed = true;

    // The list is built from the extensions the sprite factory advertises, so it reflects exactly the
    // runtimes the loaded content can play
    auto factory {_resMngr->GetSpriteFactory(typeid(ParticleSpriteFactory)).dyn_cast<ParticleSpriteFactory>()};

    if (!factory) {
        return;
    }

    for (const string& particle_extension : factory->GetExtensions()) {
        for (const auto& particle_file : _engine->Resources.FilterFiles(particle_extension)) {
            _resourcePaths.emplace_back(particle_file.GetPath());
        }
    }

    std::ranges::sort(_resourcePaths);
    _resourcePaths.erase(std::ranges::unique(_resourcePaths).begin(), _resourcePaths.end());
}

void ParticleViewer::DrawResourceList()
{
    FO_TRACE_ZONE(Editor);

    RefreshResourceList();

    ImGui::TextUnformatted("Particles");
    ImGui::Separator();

    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##Filter", "Filter", _filterBuf.data(), _filterBuf.size());
    string filter {strex(InputBufferView(_filterBuf)).trim().lower().str()};

    for (const string& path : _resourcePaths) {
        if (!filter.empty() && strex(path).lower().str().find(filter) == string::npos) {
            continue;
        }

        bool selected {path == _selectedPath};

        if (ImGui::Selectable(path.c_str(), selected)) {
            SelectParticle(path);
        }
    }
}

void ParticleViewer::DrawPreview()
{
    FO_TRACE_ZONE(Editor);

    if (_selectedPath.empty()) {
        ImGui::TextUnformatted("Select a particle");
        return;
    }

    ImGui::TextUnformatted(_selectedPath.c_str());

    if (!_selectionError.empty()) {
        ImGui::TextUnformatted(_selectionError.c_str());
        return;
    }
    if (!_previewSprite) {
        return;
    }

    ImGui::SetNextItemWidth(140.0f);
    ImGui::SliderFloat("Zoom", &_zoom, MIN_ZOOM, MAX_ZOOM, "%.2fx");

    isize32 sprite_size {_previewSprite->GetSize()};
    ImGui::SameLine();
    ImGui::Text("Frame: %d x %d px", sprite_size.width, sprite_size.height);

    DrawControls();
    DrawDebugToggles();

    RenderPreview();

    if (_renderTarget) {
        auto draw_list {make_ptr(ImGui::GetWindowDrawList())};
        ImVec2 pos {ImGui::GetCursorScreenPos()};
        ImVec2 end {pos.x + numeric_cast<float32_t>(PREVIEW_SIZE.width), pos.y + numeric_cast<float32_t>(PREVIEW_SIZE.height)};

        if (_renderTarget->FlippedHeight) {
            draw_list->AddImage(_renderTarget.get(), pos, end, {0.0f, 1.0f}, {1.0f, 0.0f});
        }
        else {
            draw_list->AddImage(_renderTarget.get(), pos, end, {0.0f, 0.0f}, {1.0f, 1.0f});
        }

        // Invisible button over the image so the preview captures the mouse:
        // held-left drag turns the effect, held-right drag pans, wheel zooms
        ImGui::InvisibleButton("PreviewArea", {numeric_cast<float32_t>(PREVIEW_SIZE.width), numeric_cast<float32_t>(PREVIEW_SIZE.height)}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);

        if (ImGui::IsItemActive()) {
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Right)) {
                ImVec2 drag {ImGui::GetIO().MouseDelta};
                PanBy(fpos32 {drag.x, drag.y});
            }

            if (ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
                ImVec2 drag {ImGui::GetIO().MouseDelta};
                _dirAngle += drag.x * DIR_DRAG_SENSITIVITY;
                _dirAngle -= std::floor(_dirAngle / 360.0f) * 360.0f;
                ApplyDirection();
            }
        }

        if (ImGui::IsItemHovered()) {
            float32_t wheel {ImGui::GetIO().MouseWheel};

            if (wheel != 0.0f) {
                _zoom = std::clamp(_zoom * (wheel > 0.0f ? ZOOM_WHEEL_STEP : 1.0f / ZOOM_WHEEL_STEP), MIN_ZOOM, MAX_ZOOM);
            }
        }
    }
}

void ParticleViewer::DrawControls()
{
    ImGui::SetNextItemWidth(120.0f);
    ImGui::InputInt("Seed", &_seed);

    ImGui::SameLine();

    if (ImGui::Button("New seed")) {
        _seed++;
        PlayCurrent();
    }

    ImGui::SameLine();

    if (ImGui::Button("Replay")) {
        PlayCurrent();
    }

    ImGui::Checkbox("Loop", &_looped);
    ImGui::SameLine();
    ImGui::Checkbox("Prewarm", &_prewarm);

    // Flipping the authored `draw in scene` flag previews the other render path without touching the
    // resource, and the difference shows because the sprite frame clips an atlas effect
    if (auto particle_sprite {_previewSprite.dyn_cast<ParticleSprite>()}) {
        bool draw_in_scene {particle_sprite->IsDirectDraw()};

        ImGui::SameLine();

        if (ImGui::Checkbox("Draw in scene", &draw_in_scene)) {
            particle_sprite->SetDrawInScene(draw_in_scene);
        }
    }

    // Review facing: the look-direction a critter would pass to an attached effect. Held-LMB drag over the preview
    // turns it too
    ImGui::SetNextItemWidth(200.0f);

    if (ImGui::SliderFloat("Direction", &_dirAngle, 0.0f, 360.0f, "%.0f deg")) {
        ApplyDirection();
    }
}

void ParticleViewer::DrawDebugToggles()
{
    ImGui::Checkbox("Root", &_drawRoot);
    ImGui::SameLine();
    ImGui::Checkbox("Draw rect", &_drawDrawRect);
    ImGui::SameLine();
    ImGui::Checkbox("Show wireframe", &_showWireframe);
}

void ParticleViewer::SelectParticle(string_view path)
{
    FO_TRACE_ZONE(Editor);

    _selectedPath = path;
    _selectionError.clear();
    _pan = {};
    _previewSprite = nullptr;

    // The viewer browses resources the runtime may fail to load, and that throw must not unwind through
    // the ImGui frame, which would corrupt it
    shared_ptr<Sprite> sprite {};

    try {
        sprite = _resMngr->LoadSprite(_selectedPath, AtlasType::MapSprites);
    }
    catch (const std::exception& ex) {
        _selectionError = strex("Failed to load: {}", ex.what()).str();
        logging::write("ParticleViewer: failed to load '{}': {}", _selectedPath, ex.what());
        return;
    }

    if (!sprite) {
        _selectionError = "Particle resource failed to load";
        return;
    }

    if (!sprite.dyn_cast<ParticleSprite>()) {
        _selectionError = "Resource is not a particle sprite";
        return;
    }

    // The effect keeps its authored render path (the `draw in scene` flag) - the preview shows what the game does.
    // The `Draw in scene` control below reflects it and can flip it to compare the two paths
    _previewSprite = std::move(sprite);
    _appliedScale = 0.0f;
    PlayCurrent();
}

void ParticleViewer::PlayCurrent()
{
    if (!_previewSprite) {
        return;
    }

    auto particle_sprite {_previewSprite.dyn_cast<ParticleSprite>()};

    if (!particle_sprite) {
        return;
    }

    particle_sprite->PlayWithSeed(_seed);

    // Apply the review facing before prewarming so the warmed-up particles are already emitted in the right
    // direction (Respawn re-applied the effect's stored setup, which carries the previous angle)
    ApplyDirection();

    if (_prewarm) {
        _previewSprite->Prewarm();
    }
}

void ParticleViewer::ApplyDirection()
{
    if (_previewSprite) {
        _previewSprite->SetDirection(mdir(iround<int32_t>(_dirAngle)));
    }
}

void ParticleViewer::PanBy(fpos32 screen_delta)
{
    _pan.x += screen_delta.x;
    _pan.y += screen_delta.y;

    // Pass the inverse of the camera move to the effect as emitter motion, so world-space particles trail as if the
    // emitter (a moving critter) had travelled through them instead of the whole view sliding rigidly
    if (auto particle_sprite {_previewSprite.dyn_cast<ParticleSprite>()}) {
        float32_t px_per_world_unit {_engine->Settings->Geometry.WorldUnitPixels * _zoom};

        if (px_per_world_unit > 0.0f) {
            vec3 world_move {-screen_delta.x / px_per_world_unit, screen_delta.y / px_per_world_unit, 0.0f};
            particle_sprite->GetParticle()->RebaseWorldParticles(world_move);
        }
    }
}

void ParticleViewer::RenderPreview()
{
    FO_TRACE_ZONE(Editor);

    if (!_previewSprite) {
        return;
    }

    // Scope the wireframe overlay to the preview render only: the particle backends draw quad edges while
    // the renderer is asked to overlay it, and restoring it right after keeps a hosting mapper scene unaffected
    bool prev_draw_wireframe {_sprMngr->IsDrawWireframe()};
    _sprMngr->SetDrawWireframe(_showWireframe);
    auto wireframe_guard {scope_exit([&]() noexcept { _sprMngr->SetDrawWireframe(prev_draw_wireframe); })};

    if (!_renderTarget || _renderTargetSize != PREVIEW_SIZE) {
        // Nearest filtering, because ImGui presents the target scaled by the display's DPI scale and a
        // linear target would blur the magnified effect
        _renderTarget = GetApp()->Render.CreateTexture(PREVIEW_SIZE, false, true);
        // The target records its orientation, so the preview and a frontend.capture of it read it the same way
        _renderTarget->FlippedHeight = GetApp()->Render.IsRenderTargetFlipped();
        _renderTargetSize = PREVIEW_SIZE;
    }

    // A finite burst would otherwise freeze once emitted; restart it when looping
    // is on so the window keeps showing the live effect
    if (_looped && !_previewSprite->IsPlaying()) {
        PlayCurrent();
    }

    bool direct {_previewSprite->IsDirectDraw()};

    // Scene drawing has no baked frame to magnify, so zoom becomes the effect's own scale; the atlas path
    // must stay at the authored scale or the effect overflows the frame it rasterizes into
    float32_t effect_scale {direct ? _zoom : 1.0f};

    if (auto particle_sprite {_previewSprite.dyn_cast<ParticleSprite>()}; particle_sprite && _appliedScale != effect_scale) {
        particle_sprite->GetParticle()->SetScale(effect_scale);
        _appliedScale = effect_scale;
    }

    // Step the particle simulation. In atlas mode this also renders the current frame into the factory's atlas
    // (drawn below); a draw-in-scene effect is rendered straight into the preview target instead
    _previewSprite->Update();

    float32_t draw_scale {_zoom};

    auto prev_rt {GetApp()->Render.GetRenderTarget()};
    GetApp()->Render.SetRenderTarget(_renderTarget);
    auto rt_guard {scope_fail([&]() noexcept { GetApp()->Render.SetRenderTarget(prev_rt); })};
    GetApp()->Render.ClearRenderTarget(ucolor::clear, true);

    // Camera pan shifts the whole view (effect + crosshair + overlays) together
    ipos32 anchor {ROOT_ANCHOR.x + iround<int32_t>(_pan.x), ROOT_ANCHOR.y + iround<int32_t>(_pan.y)};

    // Background crosshair through the (panned) root anchor, drawn first so it
    // reads as a ground reference behind the effect
    if (_drawRoot) {
        DrawRootCrosshair(anchor);
    }

    // Anchored by the effect root — the ground point the game pins it to, as MapSprite::GetSpriteRootOffset
    // computes it — rather than by the bounds, so the preview holds still while the effect evolves
    isize32 sprite_size {_previewSprite->GetSize()};
    ipos32 sprite_offset {_previewSprite->GetOffset()};
    ipos32 root_in_sprite {sprite_size.width / 2 - sprite_offset.x, sprite_size.height - sprite_offset.y};
    ipos32 pos {
        anchor.x - iround<int32_t>(numeric_cast<float32_t>(root_in_sprite.x) * draw_scale),
        anchor.y - iround<int32_t>(numeric_cast<float32_t>(root_in_sprite.y) * draw_scale),
    };

    if (direct) {
        // Clear depth again so the crosshair cannot occlude the effect, and widen the ortho range so a
        // scaled effect is not clipped by the near/far planes
        GetApp()->Render.ClearRenderTarget(std::nullopt, true);
        GetApp()->Render.SetOrthoDepthRange(-SCENE_DEPTH_HALF, SCENE_DEPTH_HALF);
        auto restore_depth {scope_exit([]() noexcept { GetApp()->Render.SetOrthoDepthRange(ORTHO_DEPTH_DEFAULT_NEAR, ORTHO_DEPTH_DEFAULT_FAR); })};
        _previewSprite->DrawInScene(fpos32 {numeric_cast<float32_t>(anchor.x), numeric_cast<float32_t>(anchor.y)}, 0.0f, ucolor {255, 255, 255});
    }
    else {
        isize32 scaled {iround<int32_t>(numeric_cast<float32_t>(sprite_size.width) * draw_scale), iround<int32_t>(numeric_cast<float32_t>(sprite_size.height) * draw_scale)};
        _sprMngr->DrawSpriteSize(_previewSprite.get(), pos, scaled, true, false, Color::Neutral);
        _sprMngr->Flush();
    }

    // Diagnostic overlays go on top of the effect so they stay readable
    DrawOverlays(pos, sprite_size, draw_scale);

    GetApp()->Render.SetRenderTarget(prev_rt);
}

void ParticleViewer::DrawRootCrosshair(ipos32 anchor)
{
    // Two full-span segments (LineList draws consecutive point pairs), crossing
    // at the anchor to mark the root
    array<PrimitivePoint, 4> lines {
        PrimitivePoint {.PointPos = {anchor.x, 0}, .PointColor = ROOT_CROSSHAIR_COLOR},
        PrimitivePoint {.PointPos = {anchor.x, PREVIEW_SIZE.height}, .PointColor = ROOT_CROSSHAIR_COLOR},
        PrimitivePoint {.PointPos = {0, anchor.y}, .PointColor = ROOT_CROSSHAIR_COLOR},
        PrimitivePoint {.PointPos = {PREVIEW_SIZE.width, anchor.y}, .PointColor = ROOT_CROSSHAIR_COLOR},
    };

    _sprMngr->DrawPoints(lines, RenderPrimitiveType::LineList);
}

void ParticleViewer::DrawOverlays(ipos32 sprite_pos, isize32 sprite_size, float32_t draw_scale)
{
    // Map a sprite-local pixel to the preview render target (same transform the
    // effect draw uses: top-left at sprite_pos, scaled by the draw scale)
    auto to_screen {[&](ipos32 sl) -> ipos32 { return {sprite_pos.x + iround<int32_t>(numeric_cast<float32_t>(sl.x) * draw_scale), sprite_pos.y + iround<int32_t>(numeric_cast<float32_t>(sl.y) * draw_scale)}; }};

    vector<PrimitivePoint> lines {};

    auto add_segment {[&](ipos32 a, ipos32 b, ucolor color) {
        lines.emplace_back(PrimitivePoint {.PointPos = a, .PointColor = color});
        lines.emplace_back(PrimitivePoint {.PointPos = b, .PointColor = color});
    }};

    auto add_rect {[&](irect32 sprite_rect, ucolor color) {
        ipos32 tl {to_screen({sprite_rect.x, sprite_rect.y})};
        ipos32 tr {to_screen({sprite_rect.x + sprite_rect.width, sprite_rect.y})};
        ipos32 br {to_screen({sprite_rect.x + sprite_rect.width, sprite_rect.y + sprite_rect.height})};
        ipos32 bl {to_screen({sprite_rect.x, sprite_rect.y + sprite_rect.height})};
        add_segment(tl, tr, color);
        add_segment(tr, br, color);
        add_segment(br, bl, color);
        add_segment(bl, tl, color);
    }};

    // The draw rect is the whole sprite frame the effect rasterizes into - the
    // maximal area it can cover
    if (_drawDrawRect) {
        add_rect({0, 0, sprite_size.width, sprite_size.height}, DRAW_RECT_COLOR);
    }

    if (!lines.empty()) {
        _sprMngr->DrawPoints(lines, RenderPrimitiveType::LineList);
    }
}

#if FO_HAVE_AGENT_VIEWERS
auto ParticleViewer::GetAgentCaptureTexture() const noexcept -> nptr<const RenderTexture>
{
    return _renderTarget.as_nptr();
}

void ParticleViewer::RegisterAgentTools(AgentHost& host)
{
    FO_TRACE_ZONE(Editor);

    AgentToolDesc state {};
    state.Name = "viewer.state";
    state.Title = "Particle viewer state";
    state.Description = "Selected particle resource and its load error, facing, zoom, seed, loop and prewarm modes; includeResources adds every particle resource the sprite factory can play";
    state.Group = "viewer";
    state.InputSchemaJson = R"({"type":"object","properties":{"includeResources":{"type":"boolean"}},"additionalProperties":false})";
    state.Scope = AgentScope::Observe;
    state.Execution = AgentExecution::MainLoop;
    state.ReadOnly = true;
    state.Idempotent = true;

    host.RegisterTool(std::move(state), [this](const AgentCall& call) -> optional<AgentToolResult> {
        nlohmann::json args {};
        args = nlohmann::json::parse(call.ArgumentsJson.empty() ? string_view {"{}"} : string_view {call.ArgumentsJson});
        return AgentToolResult {.Success = true, .ResultJson = BuildAgentStateJson(args.value("includeResources", false)), .Error = {}};
    });

    if (!IsAgentScopeSubset(AgentScope::Control, host.GetBuildScopeCap())) {
        return;
    }

    AgentToolDesc select {};
    select.Name = "viewer.select";
    select.Title = "Particle viewer selection";
    select.Description = "Selects a particle resource by path, then applies facing (degrees), zoom (0.25-8), seed, loop and prewarm modes";
    select.Group = "viewer";
    select.InputSchemaJson = R"({"type":"object","properties":{"path":{"type":"string"},"dirAngle":{"type":"number"},"zoom":{"type":"number","minimum":0.25,"maximum":8},"seed":{"type":"integer"},"looped":{"type":"boolean"},"prewarm":{"type":"boolean"}},"additionalProperties":false})";
    select.Scope = AgentScope::Control;
    select.Execution = AgentExecution::MainLoop;
    select.Idempotent = true;

    host.RegisterTool(std::move(select), [this](const AgentCall& call) -> optional<AgentToolResult> {
        nlohmann::json args {};
        args = nlohmann::json::parse(call.ArgumentsJson.empty() ? string_view {"{}"} : string_view {call.ArgumentsJson});

        if (args.contains("seed")) {
            _seed = args["seed"].get<int32_t>();
        }

        if (args.contains("looped")) {
            _looped = args["looped"].get<bool>();
        }

        if (args.contains("prewarm")) {
            _prewarm = args["prewarm"].get<bool>();
        }

        if (args.contains("zoom")) {
            _zoom = std::clamp(args["zoom"].get<float32_t>(), MIN_ZOOM, MAX_ZOOM);
        }

        if (args.contains("dirAngle")) {
            float32_t angle {args["dirAngle"].get<float32_t>()};
            _dirAngle = angle - std::floor(angle / 360.0f) * 360.0f;
            ApplyDirection();
        }

        if (args.contains("path")) {
            string path {args["path"].get<string>()};
            RefreshResourceList();

            if (std::ranges::find(_resourcePaths, path) == _resourcePaths.end()) {
                return AgentToolResult {.Success = false, .ResultJson = {}, .Error = strex("Particle resource {} is not available", path).str()};
            }

            SelectParticle(path);
        }

        return AgentToolResult {.Success = true, .ResultJson = BuildAgentStateJson(false), .Error = {}};
    });
}

auto ParticleViewer::BuildAgentStateJson(bool include_list) const -> string
{
    nlohmann::json result {};
    result["viewer"] = "particle";
    result["path"] = _selectedPath.empty() ? nlohmann::json() : nlohmann::json(_selectedPath);
    result["error"] = _selectionError;
    result["loaded"] = !!_previewSprite;
    result["dirAngle"] = _dirAngle;
    result["zoom"] = _zoom;
    result["seed"] = _seed;
    result["looped"] = _looped;
    result["prewarm"] = _prewarm;

    if (include_list) {
        result["resources"] = _resourcePaths;
        result["resourcesIndexed"] = _resourcesIndexed;
    }

    return string {result.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)};
}
#endif

FO_END_NAMESPACE
