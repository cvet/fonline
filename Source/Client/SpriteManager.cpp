// FOnline Engine
// SPDX-License-Identifier: MIT

#include "SpriteManager.h"

#include "Application.h"
#include "DefaultSprites.h"
#include "ParticleSprites.h"

FO_BEGIN_NAMESPACE

static constexpr float32_t EGG_ENABLED_FLAG {1.0f};
static constexpr ucolor SPRITE_MESH_WIREFRAME_COLOR {255, 0, 255, 255};
static constexpr float32_t MAP_LAYER_DEPTH_BIAS_PIXEL_BUDGET {0.5f};
static constexpr size_t MAP_LAYER_DEPTH_BIAS_STEPS {static_cast<size_t>(DrawOrderType::Last) + 1};
static constexpr float32_t MAP_LAYER_DEPTH_BIAS {MAP_LAYER_DEPTH_BIAS_PIXEL_BUDGET / numeric_cast<float32_t>(MAP_LAYER_DEPTH_BIAS_STEPS)};
static constexpr size_t MAP_SPRITES_PER_SPAN {128};
static constexpr size_t MAP_SPRITE_SPANS_MIN_COUNT {3};

// A draw buffer that never reaches the renderer: its content is copied into the shared one
class MapSpriteSpanBuffer final : public RenderDrawBuffer
{
public:
    MapSpriteSpanBuffer() :
        RenderDrawBuffer(false)
    {
    }

    void Upload(EffectUsage usage, optional<size_t> custom_vertices_size, optional<size_t> custom_indices_size) override
    {
        ignore_unused(usage, custom_vertices_size, custom_indices_size);
        FO_UNREACHABLE_PLACE();
    }
};

// Shared rotation and map-projected flattening around the bitmap rectangle center
struct MapSpriteTransform
{
    bool Enabled {};
    float32_t Cos {};
    float32_t Sin {};
    float32_t YScale {};
    float32_t CenterX {};
    float32_t CenterY {};
};

static auto MakeMapSpriteTransform(int16_t angle_deg, bool use_map_projected, float32_t center_x, float32_t center_y, float32_t map_camera_angle) -> MapSpriteTransform;
static void ApplyMapSpriteTransform(float32_t& pos_x, float32_t& pos_y, const MapSpriteTransform& transform);

Sprite::Sprite(ptr<SpriteManager> spr_mngr, isize32 size, ipos32 offset) :
    _sprMngr {spr_mngr},
    _size {size},
    _offset {offset}
{
}

auto Sprite::GetDrawEffectOr(ptr<RenderEffect> default_effect) const noexcept -> ptr<RenderEffect>
{
    if (_drawEffect) {
        return _drawEffect;
    }

    return default_effect;
}

auto Sprite::IsHitTest(ipos32 pos) const -> bool
{
    ignore_unused(pos);
    return false;
}

void Sprite::StartUpdate()
{
    _sprMngr->_updateSprites.emplace(make_ptr(this), weak_from_this());
}

SpriteManager::SpriteManager(ptr<RenderSettings> settings, ptr<IAppWindow> window, ptr<GameTimer> game_time, ptr<EffectManager> effect_mngr, ptr<hash_resolver> hashes, nptr<WorkScheduler> work_scheduler) :
    _settings {settings},
    _window {window},
    _gameTimer {game_time},
    _rtMngr(window->GetRender(), [this]() FO_DEFERRED { Flush(); }),
    _atlasMngr(settings, &_rtMngr),
    _render {window->GetRender()},
    _input {window->GetInput()},
    _effectMngr {effect_mngr},
    _hashResolver {hashes},
    _workScheduler {work_scheduler},
    _spritesDrawBuf {window->GetRender()->CreateDrawBuffer(false)},
    _primitiveDrawBuf {window->GetRender()->CreateDrawBuffer(false)},
    _flushDrawBuf {window->GetRender()->CreateDrawBuffer(false)},
    _spriteEffectDrawBuf {window->GetRender()->CreateDrawBuffer(false)}
{
    FO_TRACE_ZONE(Render);

    _flushVertCount = 4096;
    _dipQueue.reserve(1000);

    _spritesDrawBuf->Vertices.resize(_flushVertCount + 1024);
    _spritesDrawBuf->Indices.resize(_flushVertCount / 4 * 6 + 1024);
    _primitiveDrawBuf->Vertices.resize(1024);
    _primitiveDrawBuf->Indices.resize(1024);
    _flushDrawBuf->Vertices.resize(4);
    _flushDrawBuf->VertCount = 4;
    _flushDrawBuf->Indices = {0, 1, 3, 1, 2, 3};
    _flushDrawBuf->IndCount = 6;
    _spriteEffectDrawBuf->Vertices.resize(4);
    _spriteEffectDrawBuf->VertCount = 4;
    _spriteEffectDrawBuf->Indices = {0, 1, 3, 1, 2, 3};
    _spriteEffectDrawBuf->IndCount = 6;

    _alwaysOnTop = _settings->Render.AlwaysOnTop;
    _drawWireframe = _settings->Render.DrawWireframe;

    isize32 screen_size {_window->GetScreenSize()};

#if !FO_DIRECT_SPRITES_DRAW
    _rtMain = _rtMngr.CreateRenderTarget(false, screen_size, true);
#endif

    _eventUnsubscriber += (*_window->GetOnScreenSizeChanged()) += [this]() FO_DEFERRED {
        isize32 new_screen_size {_window->GetScreenSize()};

        if (_rtMain) {
            _rtMngr.ResizeRenderTarget(_rtMain, new_screen_size);
        }
    };
}

auto SpriteManager::Random(int32_t min_value, int32_t max_value) -> int32_t
{
    FO_VERIFY_AND_THROW(min_value <= max_value, "Sprite random integer range has an inverted min/max", min_value, max_value);

    return _randomGenerator.next_between(min_value, max_value);
}

void SpriteManager::UnsubscribeWindowEvents() noexcept
{
    _eventUnsubscriber.Unsubscribe();
}

auto SpriteManager::GetWindowSize() const -> isize32
{
    return _window->GetSize();
}

void SpriteManager::SetWindowSize(isize32 size)
{
    if (IsFullscreen() && !_window->IsVirtual()) {
        _pendingWindowedSize = size;
        return;
    }

    _pendingWindowedSize.reset();
    _window->SetSize(size);
}

auto SpriteManager::GetScreenSize() const -> isize32
{
    return _window->GetScreenSize();
}

void SpriteManager::SetScreenSize(isize32 size)
{
    isize32 current_screen_size {GetScreenSize()};
    int32_t diff_w {size.width - current_screen_size.width};
    int32_t diff_h {size.height - current_screen_size.height};

    if (!_window->IsVirtual()) {
        if (!IsFullscreen()) {
            ipos32 window_pos {_window->GetPosition()};

            _window->SetPosition({window_pos.x - diff_w / 2, window_pos.y - diff_h / 2});
        }
        else {
            _windowSizeDiff.x += diff_w / 2;
            _windowSizeDiff.y += diff_h / 2;
        }
    }

    _window->SetScreenSize(size);
}

void SpriteManager::ToggleFullscreen()
{
    if (!IsFullscreen()) {
        _window->ToggleFullscreen(true);
    }
    else {
        if (_window->ToggleFullscreen(false)) {
            if (_pendingWindowedSize.has_value()) {
                _window->SetSize(_pendingWindowedSize.value());
                _pendingWindowedSize.reset();
            }

            if (_windowSizeDiff != ipos32 {}) {
                ipos32 window_pos {_window->GetPosition()};

                _window->SetPosition({window_pos.x - _windowSizeDiff.x, window_pos.y - _windowSizeDiff.y});
                _windowSizeDiff = {};
            }
        }
    }
}

void SpriteManager::SetMousePosition(ipos32 pos)
{
    _input->SetMousePosition(pos, _window);
}

auto SpriteManager::IsFullscreen() const -> bool
{
    return _window->IsFullscreen();
}

auto SpriteManager::IsWindowFocused() const -> bool
{
    return _window->IsFocused();
}

void SpriteManager::MinimizeWindow()
{
    _window->Minimize();
}

void SpriteManager::BlinkWindow()
{
    _window->Blink();
}

void SpriteManager::SetAlwaysOnTop(bool enable)
{
    _alwaysOnTop = enable;
    _window->AlwaysOnTop(enable);
}

void SpriteManager::BeginScene()
{
    FO_TRACE_ZONE(Render);

    _rtMngr.ClearStack();
    _scissorStack.clear();

    // Unbinds only on unwind: EndScene owns the normal pop, but a throw below skips it and leaves the
    // backend bound to a target the stack no longer tracks, which surfaces a frame later in EndFrame
    bool main_rt_pushed {false};
    auto pop_main_rt_on_fail {scope_fail([this, &main_rt_pushed]() noexcept {
        if (main_rt_pushed) {
            safe_call([this] { _rtMngr.PopRenderTarget(); });
        }
    })};

    if (_rtMain) {
        _rtMngr.PushRenderTarget(_rtMain);
        main_rt_pushed = true;
        _rtMngr.ClearCurrentRenderTarget(ucolor::clear);
    }

    EventDispatcher<> {&_onBeginScene}();

    UpdateSprites();
}

void SpriteManager::UpdateSprites()
{
    FO_TRACE_ZONE(Render);

    // The live set is materialized first because an Update may start updating another sprite, and inserting into the
    // map being walked would rehash it under the iterator. It also gives the prepared CPU work a stable index space
    _liveUpdateSprites.clear();

    for (auto it = _updateSprites.begin(); it != _updateSprites.end();) {
        if (auto spr = it->second.lock()) {
            _liveUpdateSprites.emplace_back(std::move(spr));
            ++it;
        }
        else {
            it = _updateSprites.erase(it);
        }
    }

    // A serial client never enters the two-phase path: with no worker the split would only move effects and
    // callbacks relative to the other sprites of the frame while buying nothing
    if (_workScheduler && _workScheduler->IsParallel()) {
        PrepareSpriteCpuUpdates();
    }

    for (size_t index = 0; index < _liveUpdateSprites.size();) {
        if (_workScheduler && _workScheduler->IsParallel()) {
            size_t updated = TryUpdateParticleCpuSpan(index);

            if (updated != 0) {
                index += updated;
                continue;
            }
        }

        auto& spr = _liveUpdateSprites[index];

        if (!spr->Update()) {
            _updateSprites.erase(make_ptr(spr.get()));
        }

        index++;
    }

    _liveUpdateSprites.clear();
}

auto SpriteManager::TryUpdateParticleCpuSpan(size_t begin) -> size_t
{
    size_t end = begin;

    while (end < _liveUpdateSprites.size()) {
        auto particle = _liveUpdateSprites[end].as_ptr().dyn_cast<ParticleSprite>();

        if (!particle || !particle->CanUpdateParticleCpu()) {
            break;
        }

        end++;
    }

    size_t count = end - begin;

    if (!_workScheduler->ShouldRunParallel(count, 2)) {
        return 0;
    }

    struct ParticleUpdateJob
    {
        ptr<ParticleSystem> Particle;
        timespan Elapsed {};
        CpuUpdateDiagnostics Result {};
    };

    // Nothing is allocated or copied until the complete contiguous span passes the threshold
    vector<ParticleUpdateJob> jobs;
    jobs.reserve(count);
    size_t particle_count {};
    auto retire_on_failure = scope_fail([this, begin, end]() noexcept {
        for (size_t index = begin; index < end; index++) {
            auto sprite = _liveUpdateSprites[index].as_ptr().dyn_cast<ParticleSprite>();
            sprite->GetParticle()->GetRuntimeSystem()->RetireCpuUpdate();
        }
    });

    for (size_t index = begin; index < end; index++) {
        auto sprite = _liveUpdateSprites[index].as_ptr().dyn_cast<ParticleSprite>();
        ptr<ParticleSystem> particle = sprite->GetParticle();
        timespan elapsed = particle->PrepareCpuUpdate();
        jobs.emplace_back(ParticleUpdateJob {particle, elapsed, {}});
        particle_count += particle->GetRuntimeSystem()->EstimateCpuUpdateParticles();
    }

    std::thread::id owner_thread = std::this_thread::get_id();
    _workScheduler->RunBatch("ParticleCpuUpdate", jobs.size(), ChooseParticleChunkSize(jobs.size(), particle_count), [&jobs, owner_thread](size_t index) {
        auto& job = jobs[index];
        job.Particle->GetRuntimeSystem()->UpdateCpu(job.Elapsed.to_sec<float32_t>(), std::this_thread::get_id() != owner_thread, job.Result);
    });

    for (size_t index = 0; index < jobs.size(); index++) {
        auto& job = jobs[index];
        job.Particle->CommitCpuUpdate(job.Elapsed, job.Result);

        if (!job.Particle->IsActive()) {
            _updateSprites.erase(make_ptr(_liveUpdateSprites[begin + index].get()));
        }
    }

    return count;
}

void SpriteManager::PrepareSpriteCpuUpdates()
{
    FO_TRACE_ZONE(Render);

    {
        FO_TRACE_ZONE_NAMED(Render, "SpriteCpuUpdatePrepare");

        _preparedUpdateSprites.clear();

        for (auto& spr : _liveUpdateSprites) {
            if (spr->PrepareUpdate()) {
                _preparedUpdateSprites.emplace_back(spr.get());
            }
        }
    }

    ptr<WorkScheduler> work_scheduler = _workScheduler;

    // The one place this stage chooses between the two ways of running the same kernel. A frame with too few
    // prepared sprites runs them right here instead, because the batch would cost more than it spreads
    if (work_scheduler->ShouldRunParallel(_preparedUpdateSprites.size(), numeric_cast<size_t>(std::max(_settings->Render.ParallelSpriteUpdateMinCount, 1)))) {
        work_scheduler->RunBatch("SpriteCpuUpdate", _preparedUpdateSprites.size(), 1, [this](size_t index) { _preparedUpdateSprites[index]->RunPreparedUpdate(); });
    }
    else {
        for (ptr<Sprite> spr : _preparedUpdateSprites) {
            spr->RunPreparedUpdate();
        }
    }

    _preparedUpdateSprites.clear();
}

void SpriteManager::EndScene()
{
    FO_TRACE_ZONE(Render);

    Flush();

    if (_rtMain) {
        FO_VERIFY_AND_THROW(_rtMain == _rtMngr.GetCurrentRenderTarget(), "Sprite manager render target was changed unexpectedly");
        _rtMngr.PopRenderTarget();

        if (_window->IsVirtual()) {
            irect32 region_to {MakeAspectFitRect(_rtMain->GetTexture()->Size, _window->GetSize())};
            DrawRenderTarget(_rtMain, false, nullptr, &region_to);
        }
        else {
            DrawRenderTarget(_rtMain, false);
        }
    }

    FO_VERIFY_AND_THROW(_rtMngr.GetRenderTargetStack().empty(), "Sprite drawing left render targets on the render-target stack", _rtMngr.GetRenderTargetStack().size());
    FO_VERIFY_AND_THROW(_scissorStack.empty(), "Scissor stack must be empty before this operation");
}

void SpriteManager::AbortScene() noexcept
{
    // Runs on the unwind path, so it hands the renderer back as it was found — dropped draws, released scissor and
    // render target — and reports rather than raises the one step that can fail on an already-gone render context
    _dipQueue.clear();
    _spriteWireframeVertices.clear();
    _spritesDrawBuf->VertCount = 0;
    _spritesDrawBuf->IndCount = 0;
    _scissorStack.clear();
    _rtMngr.ClearStack();

    // An abandoned update leaves its working set behind, and those entries hold a sprite alive until the next frame
    _preparedUpdateSprites.clear();
    _liveUpdateSprites.clear();

    safe_call([this] {
        _render->DisableScissor();
        _render->SetRenderTarget(nullptr);
    });
}

auto SpriteManager::MakeAspectFitRect(isize32 source_size, isize32 target_size) const -> irect32
{
    if (source_size.width <= 0 || source_size.height <= 0 || target_size.width <= 0 || target_size.height <= 0) {
        return {};
    }

    float32_t source_aspect {checked_div(numeric_cast<float32_t>(source_size.width), numeric_cast<float32_t>(source_size.height))};
    float32_t target_aspect {checked_div(numeric_cast<float32_t>(target_size.width), numeric_cast<float32_t>(target_size.height))};
    int32_t width {iround<int32_t>(source_aspect <= target_aspect ? numeric_cast<float32_t>(target_size.height) * source_aspect : numeric_cast<float32_t>(target_size.width))};
    int32_t height {iround<int32_t>(source_aspect <= target_aspect ? numeric_cast<float32_t>(target_size.height) : numeric_cast<float32_t>(target_size.width) / source_aspect)};

    return {
        (target_size.width - width) / 2,
        (target_size.height - height) / 2,
        width,
        height,
    };
}

void SpriteManager::DrawTexture(ptr<const RenderTexture> tex, bool alpha_blend, nptr<const frect32> region_from, nptr<const irect32> region_to, nptr<RenderEffect> custom_effect)
{
    TextureCopy copy {.From = region_from ? *region_from : frect32 {}, .To = region_to ? *region_to : irect32 {}};
    DrawTextureCopies(tex, alpha_blend, {&copy, 1}, custom_effect);
}

void SpriteManager::DrawTextureCopies(ptr<const RenderTexture> tex, bool alpha_blend, const_span<const TextureCopy> copies, nptr<RenderEffect> custom_effect)
{
    FO_TRACE_ZONE(Render);

    if (copies.empty()) {
        return;
    }

    Flush();

    const_span<ptr<RenderTarget>> rt_stack {_rtMngr.GetRenderTargetStack()};
    int32_t width_from_i {tex->Size.width};
    int32_t height_from_i {tex->Size.height};
    isize32 screen_size {GetScreenSize()};
    int32_t width_to_i {rt_stack.empty() ? screen_size.width : rt_stack.back()->GetTexture()->Size.width};
    int32_t height_to_i {rt_stack.empty() ? screen_size.height : rt_stack.back()->GetTexture()->Size.height};
    float32_t width_from_f {numeric_cast<float32_t>(width_from_i)};
    float32_t height_from_f {numeric_cast<float32_t>(height_from_i)};
    float32_t height_to_f {numeric_cast<float32_t>(height_to_i)};
    bool flip_from {tex->FlippedHeight};
    bool flip_to {_render->IsRenderTargetFlipped() && !rt_stack.empty() && !rt_stack.back()->GetTexture()->FlippedHeight};

    auto effect {custom_effect ? custom_effect : _effectMngr->Effects.FlushRenderTarget};
    FO_VERIFY_AND_THROW(effect, "Effect is null");

    size_t quad_count {copies.size()};
    size_t vertex_count {quad_count * 4};
    size_t index_count {quad_count * 6};
    auto& vbuf {_flushDrawBuf->Vertices};
    auto& ibuf {_flushDrawBuf->Indices};

    // Quads never share vertices, so every run of six indices addresses the four vertices of one quad
    if (ibuf.size() < index_count) {
        static constexpr array<vindex_t, 6> QUAD_INDICES {0, 1, 3, 1, 2, 3};
        vbuf.resize(std::max(vbuf.size(), vertex_count));
        ibuf.resize(std::max(ibuf.size(), index_count));

        for (size_t index {0}; index < ibuf.size(); index++) {
            ibuf[index] = numeric_cast<vindex_t>(index / 6 * 4 + QUAD_INDICES[index % 6]);
        }
    }

    size_t vpos {0};

    for (const TextureCopy& copy : copies) {
        // An empty region covers the whole source or the whole target
        frect32 rect_from {copy.From.width > 0.0f ? copy.From : frect32(0.0f, 0.0f, width_from_f, height_from_f)};
        frect32 rect_to {frect32(copy.To.width > 0 ? copy.To : irect32(0, 0, width_to_i, height_to_i))};

        vbuf[vpos].PosX = rect_to.x;
        vbuf[vpos].PosY = flip_to ? height_to_f - rect_to.y : rect_to.y;
        vbuf[vpos].PosZ = 0.0f;
        vbuf[vpos].TexU = rect_from.x / width_from_f;
        vbuf[vpos].TexV = flip_from ? 1.0f - (rect_from.y) / height_from_f : rect_from.y / height_from_f;
        vbuf[vpos].EggFlags[0] = 0.0f;
        vbuf[vpos++].EggFlags[1] = 0.0f;

        vbuf[vpos].PosX = rect_to.x;
        vbuf[vpos].PosY = flip_to ? height_to_f - (rect_to.y + rect_to.height) : rect_to.y + rect_to.height;
        vbuf[vpos].PosZ = 0.0f;
        vbuf[vpos].TexU = rect_from.x / width_from_f;
        vbuf[vpos].TexV = flip_from ? 1.0f - (rect_from.y + rect_from.height) / height_from_f : (rect_from.y + rect_from.height) / height_from_f;
        vbuf[vpos].EggFlags[0] = 0.0f;
        vbuf[vpos++].EggFlags[1] = 0.0f;

        vbuf[vpos].PosX = rect_to.x + rect_to.width;
        vbuf[vpos].PosY = flip_to ? height_to_f - (rect_to.y + rect_to.height) : rect_to.y + rect_to.height;
        vbuf[vpos].PosZ = 0.0f;
        vbuf[vpos].TexU = (rect_from.x + rect_from.width) / width_from_f;
        vbuf[vpos].TexV = flip_from ? 1.0f - (rect_from.y + rect_from.height) / height_from_f : (rect_from.y + rect_from.height) / height_from_f;
        vbuf[vpos].EggFlags[0] = 0.0f;
        vbuf[vpos++].EggFlags[1] = 0.0f;

        vbuf[vpos].PosX = rect_to.x + rect_to.width;
        vbuf[vpos].PosY = flip_to ? height_to_f - rect_to.y : rect_to.y;
        vbuf[vpos].PosZ = 0.0f;
        vbuf[vpos].TexU = (rect_from.x + rect_from.width) / width_from_f;
        vbuf[vpos].TexV = flip_from ? 1.0f - (rect_from.y) / height_from_f : rect_from.y / height_from_f;
        vbuf[vpos].EggFlags[0] = 0.0f;
        vbuf[vpos++].EggFlags[1] = 0.0f;
    }

    _flushDrawBuf->VertCount = vertex_count;
    _flushDrawBuf->IndCount = index_count;

    effect->MainTex = tex;

    bool blending_was_disabled {effect->DisableBlending};
    effect->DisableBlending = !alpha_blend;
    scope_exit restore_blending {[&effect, blending_was_disabled]() noexcept { effect->DisableBlending = blending_was_disabled; }};

    _flushDrawBuf->Upload(effect->GetUsage());
    effect->DrawBuffer(_flushDrawBuf);
}

void SpriteManager::DrawRenderTarget(ptr<RenderTarget> rt, bool alpha_blend, nptr<const frect32> region_from, nptr<const irect32> region_to)
{
    DrawTexture(rt->GetTexture(), alpha_blend, region_from, region_to, rt->GetCustomDrawEffect());
}

void SpriteManager::DrawRenderTargetCopies(ptr<RenderTarget> rt, const_span<const TextureCopy> copies)
{
    DrawTextureCopies(rt->GetTexture(), false, copies, rt->GetCustomDrawEffect());
}

auto SpriteManager::AcquireSceneBackground() -> nptr<const RenderTexture>
{
    FO_TRACE_ZONE(Render);

    nptr<RenderTarget> current_rt {_rtMngr.GetCurrentRenderTarget()};

    if (!current_rt) {
        return nullptr;
    }

    if (_sceneBackgroundValid && _rtSceneBackground && _rtSceneBackground->GetSize() == current_rt->GetSize()) {
        return _rtSceneBackground->GetTexture();
    }

    if (!_rtSceneBackground) {
        _rtSceneBackground = _rtMngr.CreateRenderTarget(false, current_rt->GetSize(), true);
    }
    else if (_rtSceneBackground->GetSize() != current_rt->GetSize()) {
        _rtMngr.ResizeRenderTarget(_rtSceneBackground, current_rt->GetSize());
    }

    // Reading the target that is currently bound is not allowed, so the scene is copied out of it first. The copy is a
    // plain opaque blit: the refracting draw wants the colours behind it, not another blend of them
    _rtMngr.PushRenderTarget(_rtSceneBackground);
    _rtMngr.ClearCurrentRenderTarget(ucolor::clear);
    DrawRenderTarget(current_rt, false);
    Flush();
    _rtMngr.PopRenderTarget();

    _sceneBackgroundValid = true;
    return _rtSceneBackground->GetTexture();
}

void SpriteManager::PushScissor(irect32 rect)
{
    Flush();

    _scissorStack.emplace_back(rect);

    RefreshScissor();
}

void SpriteManager::PopScissor()
{
    if (!_scissorStack.empty()) {
        Flush();

        _scissorStack.pop_back();

        RefreshScissor();
    }
}

void SpriteManager::RefreshScissor()
{
    if (!_scissorStack.empty()) {
        _scissorRect = _scissorStack.front();
        int32_t right {_scissorRect.x + _scissorRect.width};
        int32_t bottom {_scissorRect.y + _scissorRect.height};

        for (size_t i {1}; i < _scissorStack.size(); i++) {
            _scissorRect.x = std::max(_scissorStack[i].x, _scissorRect.x);
            _scissorRect.y = std::max(_scissorStack[i].y, _scissorRect.y);
            right = std::min(_scissorStack[i].x + _scissorStack[i].width, right);
            bottom = std::min(_scissorStack[i].y + _scissorStack[i].height, bottom);
        }

        right = std::max(right, _scissorRect.x);
        bottom = std::max(bottom, _scissorRect.y);

        _scissorRect.width = right - _scissorRect.x;
        _scissorRect.height = bottom - _scissorRect.y;
    }
}

void SpriteManager::EnableScissor()
{
    if (!_scissorStack.empty()) {
        _render->EnableScissor(_scissorRect);
    }
}

void SpriteManager::DisableScissor()
{
    if (!_scissorStack.empty()) {
        _render->DisableScissor();
    }
}

void SpriteManager::Flush()
{
    // Every render target switch flushes, and most find nothing queued, so only a real batch opens a zone
    if (_spritesDrawBuf->VertCount == 0) {
        return;
    }

    FlushBatch();
}

void SpriteManager::FlushBatch()
{
    FO_TRACE_ZONE(Render);

    _spritesDrawBuf->Upload(EffectUsage::QuadSprite);

    size_t ipos {0};

    {
        EnableScissor();
        scope_exit disable_scissor {[this]() noexcept { safe_call([this] { DisableScissor(); }); }};

        for (auto& dip : _dipQueue) {
            FO_VERIFY_AND_THROW(dip.SourceEffect->GetUsage() == EffectUsage::QuadSprite, "Draw primitive source effect is not a quad sprite effect");

            if (dip.SourceEffect->IsNeedEggBuf()) {
                auto& egg_buf {dip.SourceEffect->EggBuf = RenderEffect::EggBuffer()};

                for (size_t slot_index {0}; slot_index < EGG_SLOT_COUNT; slot_index++) {
                    const auto& egg {_eggSlots[slot_index]};
                    size_t data_index {slot_index * 4};

                    egg_buf->EggData[data_index + 0] = egg.Center.x - egg.DrawOffset.x;
                    egg_buf->EggData[data_index + 1] = egg.Center.y - egg.DrawOffset.y;
                    egg_buf->EggData[data_index + 2] = egg.Valid ? egg.Radius.width : 0.0f;
                    egg_buf->EggData[data_index + 3] = egg.Valid ? egg.Radius.height : 0.0f;
                }

                egg_buf->EggData[8] = std::clamp(_settings->Render.EggTransparencyTransitionFactor, 0.0f, 0.9999f);
            }

            dip.SourceEffect->DrawBuffer(_spritesDrawBuf, ipos, dip.IndicesCount, dip.MainTexture);

            ipos += dip.IndicesCount;
        }
    }

    if (_drawWireframe) {
        DrawSpriteWireframe();
    }

    _dipQueue.clear();

    FO_VERIFY_AND_THROW(ipos == _spritesDrawBuf->IndCount, "Sprite index buffer position is out of sync with draw buffer");

    _spritesDrawBuf->VertCount = 0;
    _spritesDrawBuf->IndCount = 0;
}

void SpriteManager::QueueSpriteWireframe(size_t start_index, size_t index_count)
{
    FO_VERIFY_AND_THROW(index_count % 3 == 0, "Sprite wireframe source indices are not grouped by triangles", start_index, index_count);
    FO_VERIFY_AND_THROW(start_index <= _spritesDrawBuf->IndCount && index_count <= _spritesDrawBuf->IndCount - start_index, "Sprite wireframe source range is outside the index buffer", start_index, index_count, _spritesDrawBuf->IndCount);

    _spriteWireframeVertices.reserve(_spriteWireframeVertices.size() + index_count * 2);

    for (size_t i {start_index}; i < start_index + index_count; i += 3) {
        const vindex_t triangle_indices[3] {
            _spritesDrawBuf->Indices[i],
            _spritesDrawBuf->Indices[i + 1],
            _spritesDrawBuf->Indices[i + 2],
        };

        for (size_t edge {0}; edge < 3; edge++) {
            vindex_t from_index {triangle_indices[edge]};
            vindex_t to_index {triangle_indices[(edge + 1) % 3]};
            FO_VERIFY_AND_THROW(from_index < _spritesDrawBuf->VertCount && to_index < _spritesDrawBuf->VertCount, "Sprite wireframe index is outside the vertex buffer", from_index, to_index, _spritesDrawBuf->VertCount);

            Vertex2D from_vertex {_spritesDrawBuf->Vertices[from_index]};
            Vertex2D to_vertex {_spritesDrawBuf->Vertices[to_index]};
            from_vertex.Color = SPRITE_MESH_WIREFRAME_COLOR;
            to_vertex.Color = SPRITE_MESH_WIREFRAME_COLOR;
            from_vertex.TexU = from_vertex.TexV = 0.0f;
            to_vertex.TexU = to_vertex.TexV = 0.0f;
            from_vertex.EggFlags[0] = from_vertex.EggFlags[1] = 0.0f;
            to_vertex.EggFlags[0] = to_vertex.EggFlags[1] = 0.0f;
            _spriteWireframeVertices.emplace_back(from_vertex);
            _spriteWireframeVertices.emplace_back(to_vertex);
        }
    }
}

void SpriteManager::DrawSpriteWireframe()
{
    FO_TRACE_ZONE(Render);

    if (_spriteWireframeVertices.empty()) {
        return;
    }

    nptr<RenderEffect> effect {_effectMngr->Effects.Primitive};
    FO_VERIFY_AND_THROW(effect, "Primitive effect is unavailable for sprite wireframe rendering");
    FO_VERIFY_AND_THROW(effect->GetUsage() == EffectUsage::Primitive, "Sprite wireframe effect is not a primitive effect", effect->GetUsage());

    size_t vertex_count {_spriteWireframeVertices.size()};
    FO_VERIFY_AND_THROW(vertex_count % 2 == 0, "Sprite wireframe vertex count is not grouped by line segments", vertex_count);
    _primitiveDrawBuf->CheckAllocBuf(vertex_count, vertex_count);
    _primitiveDrawBuf->VertCount = vertex_count;
    _primitiveDrawBuf->IndCount = vertex_count;

    for (size_t i {0}; i < vertex_count; i++) {
        _primitiveDrawBuf->Vertices[i] = _spriteWireframeVertices[i];
        _primitiveDrawBuf->Indices[i] = numeric_cast<vindex_t>(i);
    }

    _primitiveDrawBuf->PrimType = RenderPrimitiveType::LineList;
    _primitiveDrawBuf->Upload(EffectUsage::Primitive, vertex_count, vertex_count);

    {
        EnableScissor();
        scope_exit disable_scissor {[this]() noexcept { safe_call([this] { DisableScissor(); }); }};

        effect->DrawBuffer(_primitiveDrawBuf, 0, vertex_count);
    }

    _primitiveDrawBuf->VertCount = 0;
    _primitiveDrawBuf->IndCount = 0;
    _spriteWireframeVertices.clear();
}

void SpriteManager::DrawSprite(ptr<const Sprite> spr, ipos32 pos, ucolor color)
{
    auto effect {spr->GetDrawEffectOr(_effectMngr->Effects.Iface)};

    color = ApplyColorBrightness(color);

    size_t start_index {_spritesDrawBuf->IndCount};
    size_t ind_count {spr->FillData(_spritesDrawBuf, frect32(fpos32(pos), fsize32(spr->GetSize())), {color, color})};

    if (ind_count != 0) {
        if (_drawWireframe) {
            QueueSpriteWireframe(start_index, ind_count);
        }

        if (_dipQueue.empty() || _dipQueue.back().MainTexture != spr->GetBatchTexture() || _dipQueue.back().SourceEffect != effect) {
            _dipQueue.emplace_back(DipData {.MainTexture = spr->GetBatchTexture(), .SourceEffect = effect, .IndicesCount = ind_count});
        }
        else {
            _dipQueue.back().IndicesCount += ind_count;
        }

        if (_spritesDrawBuf->VertCount >= _flushVertCount) {
            Flush();
        }
    }
}

void SpriteManager::DrawSpriteSize(ptr<const Sprite> spr, ipos32 pos, isize32 size, bool fit, bool center, ucolor color)
{
    DrawSpriteSizeExt(spr, fpos32(pos), fsize32(size), fit, center, false, color);
}

void SpriteManager::DrawSpriteSizeExt(ptr<const Sprite> spr, fpos32 pos, fsize32 size, bool fit, bool center, bool stretch, ucolor color)
{
    float32_t xf {pos.x};
    float32_t yf {pos.y};
    float32_t wf {numeric_cast<float32_t>(spr->GetSize().width)};
    float32_t hf {numeric_cast<float32_t>(spr->GetSize().height)};
    float32_t k {std::min(size.width / wf, size.height / hf)};

    if (!stretch) {
        if (k < 1.0f || (k > 1.0f && fit)) {
            wf = std::floor(wf * k + 0.5f);
            hf = std::floor(hf * k + 0.5f);
        }

        if (center) {
            xf += std::floor((size.width - wf) / 2.0f + 0.5f);
            yf += std::floor((size.height - hf) / 2.0f + 0.5f);
        }
    }
    else if (fit) {
        wf = std::floor(wf * k + 0.5f);
        hf = std::floor(hf * k + 0.5f);

        if (center) {
            xf += std::floor((size.width - wf) / 2.0f + 0.5f);
            yf += std::floor((size.height - hf) / 2.0f + 0.5f);
        }
    }
    else {
        wf = size.width;
        hf = size.height;
    }

    auto effect {spr->GetDrawEffectOr(_effectMngr->Effects.Iface)};

    color = ApplyColorBrightness(color);

    size_t start_index {_spritesDrawBuf->IndCount};
    size_t ind_count {spr->FillData(_spritesDrawBuf, {xf, yf, wf, hf}, {color, color})};

    if (ind_count != 0) {
        if (_drawWireframe) {
            QueueSpriteWireframe(start_index, ind_count);
        }

        if (_dipQueue.empty() || _dipQueue.back().MainTexture != spr->GetBatchTexture() || _dipQueue.back().SourceEffect != effect) {
            _dipQueue.emplace_back(DipData {.MainTexture = spr->GetBatchTexture(), .SourceEffect = effect, .IndicesCount = ind_count});
        }
        else {
            _dipQueue.back().IndicesCount += ind_count;
        }

        if (_spritesDrawBuf->VertCount >= _flushVertCount) {
            Flush();
        }
    }
}

void SpriteManager::DrawSpriteSizeUnblended(ptr<const Sprite> spr, ipos32 pos, isize32 size, ucolor color)
{
    // Sprites queued earlier may share the effect, so they flush with their own blending before it is switched off
    Flush();

    ptr<RenderEffect> effect {spr->GetDrawEffectOr(_effectMngr->Effects.Iface)};

    bool blending_was_disabled {effect->DisableBlending};
    effect->DisableBlending = true;
    scope_exit restore_blending {[&effect, blending_was_disabled]() noexcept { effect->DisableBlending = blending_was_disabled; }};

    DrawSpriteSize(spr, pos, size, true, false, color);
    Flush();
}

auto SpriteManager::DrawSpriteRegion(ptr<const Sprite> spr, fpos32 uv0, fpos32 uv1, fpos32 pos, fsize32 size, ucolor color) -> bool
{
    auto atlas_spr {AtlasSprite::FindAtlasFrame(spr)};

    if (!atlas_spr) {
        return false;
    }

    auto effect {spr->GetDrawEffectOr(_effectMngr->Effects.Iface)};

    color = ApplyColorBrightness(color);

    size_t ind_count {atlas_spr->FillRegionData(_spritesDrawBuf, uv0, uv1, frect32 {pos, size}, color)};

    if (ind_count != 0) {
        if (_dipQueue.empty() || _dipQueue.back().MainTexture != atlas_spr->GetBatchTexture() || _dipQueue.back().SourceEffect != effect) {
            _dipQueue.emplace_back(DipData {.MainTexture = atlas_spr->GetBatchTexture(), .SourceEffect = effect, .IndicesCount = ind_count});
        }
        else {
            _dipQueue.back().IndicesCount += ind_count;
        }

        if (_spritesDrawBuf->VertCount >= _flushVertCount) {
            Flush();
        }
    }

    return true;
}

void SpriteManager::DrawSpritePattern(ptr<const Sprite> spr, ipos32 pos, isize32 size, isize32 spr_size, ucolor color)
{
    FO_VERIFY_AND_THROW(size.width > 0, "Size width must be positive", size.width);
    FO_VERIFY_AND_THROW(size.height > 0, "Size height must be positive", size.height);

    auto atlas_spr {spr.dyn_cast<const AtlasSprite>()};
    if (!atlas_spr) {
        return;
    }

    float32_t width {numeric_cast<float32_t>(atlas_spr->GetSize().width)};
    float32_t height {numeric_cast<float32_t>(atlas_spr->GetSize().height)};

    if (spr_size.width != 0 && spr_size.height != 0) {
        width = numeric_cast<float32_t>(spr_size.width);
        height = numeric_cast<float32_t>(spr_size.height);
    }
    else if (spr_size.width != 0) {
        float32_t ratio {numeric_cast<float32_t>(spr_size.width) / width};
        width = numeric_cast<float32_t>(spr_size.width);
        height *= ratio;
    }
    else if (spr_size.height != 0) {
        float32_t ratio {numeric_cast<float32_t>(spr_size.height) / height};
        height = numeric_cast<float32_t>(spr_size.height);
        width *= ratio;
    }

    color = ApplyColorBrightness(color);

    auto effect {atlas_spr->GetDrawEffectOr(_effectMngr->Effects.Iface)};
    float32_t end_x {numeric_cast<float32_t>(pos.x + size.width)};
    float32_t end_y {numeric_cast<float32_t>(pos.y + size.height)};

    for (float32_t yy {numeric_cast<float32_t>(pos.y)}; yy < end_y; yy += height) {
        float32_t local_height {std::min(height, end_y - yy)};

        for (float32_t xx {numeric_cast<float32_t>(pos.x)}; xx < end_x; xx += width) {
            float32_t local_width {std::min(width, end_x - xx)};
            fpos32 uv1 {local_width / width, local_height / height};
            size_t ind_count {atlas_spr->FillRegionData(_spritesDrawBuf, {}, uv1, {xx, yy, local_width, local_height}, color)};

            if (ind_count != 0) {
                if (_dipQueue.empty() || _dipQueue.back().MainTexture != atlas_spr->GetBatchTexture() || _dipQueue.back().SourceEffect != effect) {
                    _dipQueue.emplace_back(DipData {.MainTexture = atlas_spr->GetBatchTexture(), .SourceEffect = effect, .IndicesCount = ind_count});
                }
                else {
                    _dipQueue.back().IndicesCount += ind_count;
                }

                if (_spritesDrawBuf->VertCount >= _flushVertCount) {
                    Flush();
                }
            }
        }
    }
}

void SpriteManager::PrepareSquare(vector<PrimitivePoint>& points, irect32 r, ucolor color) const
{
    points.emplace_back(PrimitivePoint {.PointPos = {r.x, r.y + r.height}, .PointColor = color});
    points.emplace_back(PrimitivePoint {.PointPos = {r.x, r.y}, .PointColor = color});
    points.emplace_back(PrimitivePoint {.PointPos = {r.x + r.width, r.y + r.height}, .PointColor = color});
    points.emplace_back(PrimitivePoint {.PointPos = {r.x, r.y}, .PointColor = color});
    points.emplace_back(PrimitivePoint {.PointPos = {r.x + r.width, r.y}, .PointColor = color});
    points.emplace_back(PrimitivePoint {.PointPos = {r.x + r.width, r.y + r.height}, .PointColor = color});
}

void SpriteManager::PrepareSquare(vector<PrimitivePoint>& points, fpos32 lt, fpos32 rt, fpos32 lb, fpos32 rb, ucolor color) const
{
    points.emplace_back(PrimitivePoint {.PointPos = {iround<int32_t>(lb.x), iround<int32_t>(lb.y)}, .PointColor = color});
    points.emplace_back(PrimitivePoint {.PointPos = {iround<int32_t>(lt.x), iround<int32_t>(lt.y)}, .PointColor = color});
    points.emplace_back(PrimitivePoint {.PointPos = {iround<int32_t>(rb.x), iround<int32_t>(rb.y)}, .PointColor = color});
    points.emplace_back(PrimitivePoint {.PointPos = {iround<int32_t>(lt.x), iround<int32_t>(lt.y)}, .PointColor = color});
    points.emplace_back(PrimitivePoint {.PointPos = {iround<int32_t>(rt.x), iround<int32_t>(rt.y)}, .PointColor = color});
    points.emplace_back(PrimitivePoint {.PointPos = {iround<int32_t>(rb.x), iround<int32_t>(rb.y)}, .PointColor = color});
}

void SpriteManager::InvalidateEgg(TransparentEggSlot slot)
{
    _eggSlots[static_cast<size_t>(slot)] = {};
}

void SpriteManager::InvalidateEgg()
{
    InvalidateEgg(TransparentEggSlot::Primary);
    InvalidateEgg(TransparentEggSlot::Secondary);
}

void SpriteManager::SetEgg(TransparentEggSlot slot, mpos hex, fpos32 center, fsize32 radius, TransparentEggTarget target)
{
    size_t slot_index {static_cast<size_t>(slot)};
    auto& egg {_eggSlots[slot_index]};

    if (radius.width <= 0.0f || radius.height <= 0.0f) {
        InvalidateEgg(slot);
        egg.Hex = hex;
        return;
    }

    egg.Center = center;
    egg.Radius = radius;
    egg.Hex = hex;
    egg.Target = target;
    egg.Valid = true;
}

auto SpriteManager::CheckEggAppearence(TransparentEggSlot slot, ptr<const MapSprite> mspr) const -> bool
{
    const auto& egg {_eggSlots[static_cast<size_t>(slot)]};

    if (!egg.Valid) {
        return false;
    }

    return IsCutByTransparentEgg(egg.Target, egg.Hex, mspr->GetEggAppearence(), mspr->IsEggStructure(), mspr->GetHex());
}

auto IsCutByTransparentEgg(TransparentEggTarget target, mpos egg_hex, EggAppearenceType appearence, bool egg_structure, mpos hex) -> bool
{
    if (appearence == EggAppearenceType::None) {
        return false;
    }
    if (target == TransparentEggTarget::Structure && !egg_structure) {
        return false;
    }
    if (appearence == EggAppearenceType::Always) {
        return true;
    }

    // Each comparison asks on which side of a hex-axis line the sprite stands, so every piece of one run shares the
    // answer and a piece on the egg's own line counts as in front
    switch (appearence) {
    case EggAppearenceType::ByX:
        return hex.x >= egg_hex.x;
    case EggAppearenceType::ByY:
        return hex.y >= egg_hex.y;
    case EggAppearenceType::ByXAndY:
        return hex.x >= egg_hex.x || hex.y >= egg_hex.y;
    case EggAppearenceType::ByXOrY:
        return hex.x >= egg_hex.x && hex.y >= egg_hex.y;
    default:
        break;
    }

    return false;
}

void SpriteManager::DrawSprites(MapSpriteList& mspr_list, irect32 draw_area, int32_t depth_origin_y, bool use_egg, DrawOrderType draw_oder_from, DrawOrderType draw_oder_to, ucolor color, ptr<RenderEffect> default_effect)
{
    FO_TRACE_ZONE(Render);

    for (auto& egg : _eggSlots) {
        egg.DrawOffset = {numeric_cast<float32_t>(draw_area.x), numeric_cast<float32_t>(draw_area.y)};
    }

    mspr_list.SortIfNeeded();

    const auto [range_begin, range_end] {mspr_list.GetDrawOrderRange(draw_oder_from, draw_oder_to)};
    const_span<unique_ptr<MapSprite>> sprites {mspr_list.GetActiveSprites().subspan(range_begin, range_end - range_begin)};
    MapSpriteDrawContext context {.DrawArea = draw_area, .DepthOriginY = depth_origin_y, .UseEgg = use_egg, .Color = color};
    size_t span_count {(sprites.size() + MAP_SPRITES_PER_SPAN - 1) / MAP_SPRITES_PER_SPAN};

    _directDrawSprites.clear();

    // The wireframe overlay reads the shared draw buffer back sprite by sprite, so it keeps the single pass
    if (_workScheduler && !_drawWireframe && _workScheduler->ShouldRunParallel(span_count, MAP_SPRITE_SPANS_MIN_COUNT)) {
        AppendMapSpritesInSpans(sprites, context, default_effect, span_count);
    }
    else {
        AppendMapSprites(sprites, context, default_effect);
    }

    Flush();

    // Anything drawn after this point sees the scene as it is now, so a snapshot taken during an earlier replay is
    // stale for this one
    _sceneBackgroundValid = false;

    for (const auto& dd : _directDrawSprites) {
        dd.Spr->DrawInScene(dd.ScenePos, dd.Depth);
    }

    _directDrawSprites.clear();
}

void SpriteManager::AppendMapSprites(const_span<unique_ptr<MapSprite>> sprites, const MapSpriteDrawContext& context, ptr<RenderEffect> default_effect)
{
    for (const auto& mspr : sprites) {
        size_t ind_count {AppendMapSprite(mspr, context, default_effect, _spritesDrawBuf, _dipQueue, _directDrawSprites)};

        if (ind_count != 0) {
            if (_drawWireframe) {
                QueueSpriteWireframe(_spritesDrawBuf->IndCount - ind_count, ind_count);
            }

            if (_spritesDrawBuf->VertCount >= _flushVertCount) {
                Flush();
            }
        }
    }
}

void SpriteManager::AppendMapSpritesInSpans(const_span<unique_ptr<MapSprite>> sprites, const MapSpriteDrawContext& context, ptr<RenderEffect> default_effect, size_t span_count)
{
    while (_mapSpriteSpans.size() < span_count) {
        _mapSpriteSpans.emplace_back(MapSpriteSpan {.DrawBuf = safe_alloc::make_unique<MapSpriteSpanBuffer>()});
    }

    // Walking the list is most of the cost, so a worker walks its own run instead of receiving captured sprites
    _workScheduler->RunBatch("MapSpriteGeometry", span_count, 1, [this, &sprites, &context, &default_effect](size_t span_index) {
        auto& span {_mapSpriteSpans[span_index]};
        span.DrawBuf->VertCount = 0;
        span.DrawBuf->IndCount = 0;
        span.DipQueue.clear();
        span.DirectDrawSprites.clear();

        size_t index {span_index * MAP_SPRITES_PER_SPAN};
        size_t end {std::min(index + MAP_SPRITES_PER_SPAN, sprites.size())};

        // A run of large meshes stops at the flush limit, which keeps it addressable by the index type
        for (; index < end && span.DrawBuf->VertCount < _flushVertCount; index++) {
            AppendMapSprite(sprites[index], context, default_effect, span.DrawBuf, span.DipQueue, span.DirectDrawSprites);
        }

        span.ReachedIndex = index;
    });

    for (size_t span_index {0}; span_index < span_count; span_index++) {
        const auto& span {_mapSpriteSpans[span_index]};
        size_t end {std::min((span_index + 1) * MAP_SPRITES_PER_SPAN, sprites.size())};

        AppendMapSpriteSpan(span);
        AppendMapSprites(sprites.subspan(span.ReachedIndex, end - span.ReachedIndex), context, default_effect);
    }
}

void SpriteManager::AppendMapSpriteSpan(const MapSpriteSpan& span)
{
    _directDrawSprites.insert(_directDrawSprites.end(), span.DirectDrawSprites.begin(), span.DirectDrawSprites.end());

    size_t vert_count {span.DrawBuf->VertCount};
    size_t ind_count {span.DrawBuf->IndCount};

    if (ind_count == 0) {
        return;
    }

    _spritesDrawBuf->CheckAllocBuf(vert_count, ind_count);

    vindex_t base_vertex {numeric_cast<vindex_t>(_spritesDrawBuf->VertCount)};
    auto span_vertices {span.DrawBuf->Vertices.begin()};
    auto span_indices {span.DrawBuf->Indices.begin()};
    auto target_indices {_spritesDrawBuf->Indices.begin() + numeric_cast<ptrdiff_t>(_spritesDrawBuf->IndCount)};

    std::copy_n(span_vertices, vert_count, _spritesDrawBuf->Vertices.begin() + numeric_cast<ptrdiff_t>(_spritesDrawBuf->VertCount));
    std::transform(span_indices, span_indices + numeric_cast<ptrdiff_t>(ind_count), target_indices, [base_vertex](vindex_t index) noexcept -> vindex_t { return static_cast<vindex_t>(index + base_vertex); });

    _spritesDrawBuf->VertCount += vert_count;
    _spritesDrawBuf->IndCount += ind_count;

    for (const auto& dip : span.DipQueue) {
        if (_dipQueue.empty() || _dipQueue.back().MainTexture != dip.MainTexture || _dipQueue.back().SourceEffect != dip.SourceEffect) {
            _dipQueue.emplace_back(dip);
        }
        else {
            _dipQueue.back().IndicesCount += dip.IndicesCount;
        }
    }

    if (_spritesDrawBuf->VertCount >= _flushVertCount) {
        Flush();
    }
}

// Reads the sprite and writes only into the given destinations, so a worker may call it for the run it owns
auto SpriteManager::AppendMapSprite(ptr<const MapSprite> mspr, const MapSpriteDrawContext& context, ptr<RenderEffect> default_effect, ptr<RenderDrawBuffer> dbuf, vector<DipData>& dip_queue, vector<DirectDrawSprite>& direct_draw_sprites) const -> size_t
{
    auto visible_rect {GetMapSpriteDrawRect(mspr, context.DrawArea)};

    if (!visible_rect) {
        return 0;
    }

    auto get_map_sprite_depth {[&mspr, &context]() -> float32_t {
        float32_t elevation {numeric_cast<float32_t>(mspr->GetElevation())};
        return GeometryHelper::GetHexMapDepth(ipos32(mspr->GetHex()), mspr->GetMapRootOffset(), elevation, context.DepthOriginY) + mspr->GetDepthOffset();
    }};

    nptr<const uint8_t> alpha {mspr->GetAlpha()};

    if (alpha && *alpha == 0) {
        return 0;
    }

    auto spr {mspr->GetSprite()};
    FO_VERIFY_AND_THROW(spr, "Missing required sprite");
    irect32 mspr_rect {*visible_rect};
    optional<pair<int32_t, int32_t>> clip_x {mspr->GetClipMapX()};
    optional<pair<int32_t, int32_t>> clip_y {mspr->GetClipMapY()};
    nptr<const AtlasSprite> clip_atlas {};

    if (clip_x || clip_y) {
        clip_atlas = AtlasSprite::FindRegionDrawable(spr);
    }

    // Parts of a picture that cannot be cut would repeat it, so only the part at the origin draws it whole
    if ((clip_x || clip_y) && !clip_atlas && (!mspr->IsClipXOrigin() || !mspr->IsClipYOrigin())) {
        return 0;
    }

    if (spr->IsDirectDraw()) {
        // Only a tiny ground separation, because inheriting the direct-draw draw-order bias would pull
        // particles in front of critters and scenery
        float32_t direct_layer_bias {MAP_LAYER_DEPTH_BIAS};
        float32_t depth {get_map_sprite_depth() + direct_layer_bias};
        // scene_pos == GetDrawRootPos() - draw_area == mspr_rect.pos + sprite root offset (already computed
        // by GetDrawRect above), so reuse mspr_rect instead of calling GetDrawRootPos a second time
        ipos32 root_offset {mspr->GetSpriteRootOffset()};
        fpos32 scene_pos {numeric_cast<float32_t>(mspr_rect.x + root_offset.x), numeric_cast<float32_t>(mspr_rect.y + root_offset.y)};
        direct_draw_sprites.emplace_back(DirectDrawSprite {.Spr = spr, .ScenePos = scene_pos, .Depth = depth});
        return 0;
    }

    // Base color
    ucolor spr_color {mspr->GetColor()};
    ucolor color_r {};
    ucolor color_l {};

    if (spr_color != ucolor::clear) {
        color_r = color_l = ucolor(spr_color, 255);
    }
    else {
        color_r = color_l = context.Color;
    }

    // Light
    auto light {mspr->GetLight()};

    if (light) {
        auto mix_light {[](ucolor& c, ptr<const ucolor> l, nptr<const ucolor> l2_opt) {
            auto l2 {l};

            if (l2_opt) {
                l2 = l2_opt;
            }

            c.comp.r = numeric_cast<uint8_t>(std::min(c.comp.r + (l->comp.r + l2->comp.r) / 2, 255));
            c.comp.g = numeric_cast<uint8_t>(std::min(c.comp.g + (l->comp.g + l2->comp.g) / 2, 255));
            c.comp.b = numeric_cast<uint8_t>(std::min(c.comp.b + (l->comp.b + l2->comp.b) / 2, 255));
        }};

        mix_light(color_r, light, mspr->GetLightRight());
        mix_light(color_l, light, mspr->GetLightLeft());
    }

    // Alpha
    if (alpha) {
        color_r.comp.a = *alpha;
        color_l.comp.a = *alpha;
    }

    // Fix color
    if (_settings->Render.Brightness != 0) {
        color_r = ApplyColorBrightness(color_r);
        color_l = ApplyColorBrightness(color_l);
    }

    DrawOrderType draw_order {mspr->GetDrawOrder()};

    // Choose effect: explicit override, then the sprite resource effect, then the owner's role effect
    auto effect {mspr->GetDrawEffectOverride()};

    if (!effect) {
        auto role_effect {mspr->GetDrawEffect()};
        effect = spr->GetDrawEffectOr(role_effect ? role_effect.as_ptr() : default_effect);
    }

    // Fill buffer
    float32_t xf {numeric_cast<float32_t>(mspr_rect.x)};
    float32_t yf {numeric_cast<float32_t>(mspr_rect.y)};
    float32_t wf {numeric_cast<float32_t>(spr->GetSize().width)};
    float32_t hf {numeric_cast<float32_t>(spr->GetSize().height)};
    size_t start_vpos {dbuf->VertCount};
    size_t ind_count {0};
    nptr<const RenderTexture> batch_texture {spr->GetBatchTexture()};

    if (clip_atlas) {
        int64_t rect_left {numeric_cast<int64_t>(mspr_rect.x)};
        int64_t rect_right {rect_left + numeric_cast<int64_t>(mspr_rect.width)};
        int64_t rect_top {numeric_cast<int64_t>(mspr_rect.y)};
        int64_t rect_bottom {rect_top + numeric_cast<int64_t>(mspr_rect.height)};
        int64_t edge_left {rect_left};
        int64_t edge_right {rect_right};
        int64_t edge_top {rect_top};
        int64_t edge_bottom {rect_bottom};

        if (clip_x) {
            edge_left = std::clamp<int64_t>(numeric_cast<int64_t>(clip_x->first) - numeric_cast<int64_t>(context.DrawArea.x), rect_left, rect_right);
            edge_right = std::clamp<int64_t>(numeric_cast<int64_t>(clip_x->second) - numeric_cast<int64_t>(context.DrawArea.x), rect_left, rect_right);
        }
        if (clip_y) {
            edge_top = std::clamp<int64_t>(numeric_cast<int64_t>(clip_y->first) - numeric_cast<int64_t>(context.DrawArea.y), rect_top, rect_bottom);
            edge_bottom = std::clamp<int64_t>(numeric_cast<int64_t>(clip_y->second) - numeric_cast<int64_t>(context.DrawArea.y), rect_top, rect_bottom);
        }

        if (edge_right > edge_left && edge_bottom > edge_top) {
            float32_t region_left {numeric_cast<float32_t>(edge_left)};
            float32_t region_right {numeric_cast<float32_t>(edge_right)};
            float32_t region_top {numeric_cast<float32_t>(edge_top)};
            float32_t region_bottom {numeric_cast<float32_t>(edge_bottom)};
            fpos32 uv0 {(region_left - xf) / wf, (region_top - yf) / hf};
            fpos32 uv1 {(region_right - xf) / wf, (region_bottom - yf) / hf};

            // An item footprint strip is lit by its own hex; body strips and ground bands keep one hex and take
            // their share of the light of the whole picture
            tuple<ucolor, ucolor> region_colors {color_l, color_r};

            if (!clip_x || mspr->IsBodyStrip()) {
                region_colors = clip_atlas->GetSpanColors(numeric_cast<int32_t>(edge_left - rect_left), numeric_cast<int32_t>(edge_right - rect_left), region_colors);
            }

            ind_count = clip_atlas->FillRegionData(dbuf, uv0, uv1, {region_left, region_top, region_right - region_left, region_bottom - region_top}, region_colors);
        }

        batch_texture = clip_atlas->GetBatchTexture();
    }
    else {
        ind_count = spr->FillData(dbuf, {xf, yf, wf, hf}, {color_l, color_r});
    }

    auto& vbuf {dbuf->Vertices};
    bool standing_sprite {draw_order >= DrawOrderType::NormalBegin && draw_order <= DrawOrderType::NormalEnd && !MapSpriteList::IsGroundBandDrawOrder(draw_order)};
    float32_t pos_z {get_map_sprite_depth()};

    for (size_t j {start_vpos}; j < dbuf->VertCount; j++) {
        vbuf[j].PosZ = pos_z;
    }

    // Rotation and map-projected flattening
    MapSpriteTransform transform {MakeMapSpriteTransform(mspr->GetAngle(), mspr->GetMapProjected(), xf + wf * 0.5f, yf + hf * 0.5f, _settings->Geometry.MapCameraAngle)};

    if (transform.Enabled) {
        for (size_t j {start_vpos}; j < dbuf->VertCount; j++) {
            ApplyMapSpriteTransform(vbuf[j].PosX, vbuf[j].PosY, transform);
        }
    }

    if (standing_sprite) {
        float32_t scene_pos_y {numeric_cast<float32_t>(mspr_rect.y + mspr->GetSpriteRootOffset().y - mspr->GetRootOffset().y)};
        float32_t angle_rad {GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT};
        float32_t sin_a {std::sin(angle_rad)};
        float32_t cos_a {std::cos(angle_rad)};
        float32_t tan_a {sin_a / cos_a};

        // A vertex's map row lies its screen offset from the root's, so only that offset scales the depth slope
        for (size_t j {start_vpos}; j < dbuf->VertCount; j++) {
            vbuf[j].PosZ = pos_z - (vbuf[j].PosY - scene_pos_y) * tan_a;
        }
    }

    // Setup eggs
    bool use_first_egg {context.UseEgg && CheckEggAppearence(TransparentEggSlot::Primary, mspr)};
    bool use_second_egg {context.UseEgg && CheckEggAppearence(TransparentEggSlot::Secondary, mspr)};

    if (use_first_egg || use_second_egg) {
        for (size_t j {start_vpos}; j < dbuf->VertCount; j++) {
            vbuf[j].EggFlags[0] = use_first_egg ? EGG_ENABLED_FLAG : 0.0f;
            vbuf[j].EggFlags[1] = use_second_egg ? EGG_ENABLED_FLAG : 0.0f;
        }
    }

    if (ind_count != 0) {
        if (dip_queue.empty() || dip_queue.back().MainTexture != batch_texture || dip_queue.back().SourceEffect != effect) {
            dip_queue.emplace_back(DipData {.MainTexture = batch_texture, .SourceEffect = effect, .IndicesCount = ind_count});
        }
        else {
            dip_queue.back().IndicesCount += ind_count;
        }
    }

    return ind_count;
}

auto SpriteManager::SpriteHitTest(ptr<const Sprite> spr, ipos32 pos) const -> bool
{
    if (pos.x < 0 || pos.y < 0) {
        return false;
    }

    return spr->IsHitTest(pos);
}

auto SpriteManager::GetMapSpriteDrawRect(ptr<const MapSprite> mspr, irect32 draw_area) const -> optional<irect32>
{
    FO_VERIFY_AND_THROW(mspr->IsValid(), "Map sprite is invalid");

    if (mspr->IsHidden()) {
        return std::nullopt;
    }

    auto spr {mspr->GetSprite()};
    FO_VERIFY_AND_THROW(spr, "Missing required sprite");

    irect32 rect {mspr->GetDrawRect()};
    rect.x -= draw_area.x;
    rect.y -= draw_area.y;

    if (rect.x > draw_area.width || rect.x + rect.width < 0 || rect.y > draw_area.height || rect.y + rect.height < 0) {
        return std::nullopt;
    }

    return rect;
}

// Converts a draw-root-relative logical sprite point into holder map pixels and a depth-only correction for the submitted plane.
// Returns no value for entries without a bitmap plane or results that are not representable
auto SpriteManager::GetMapSpritePointAnchor(ptr<const MapSprite> mspr, ipos32 local_point) const -> optional<pair<ipos32, float32_t>>
{
    if (!mspr->IsValid() || mspr->IsHidden()) {
        return std::nullopt;
    }

    nptr<const Sprite> spr {mspr->GetSprite()};

    if (!spr || spr->IsDirectDraw() || spr->GetSize().width <= 0 || spr->GetSize().height <= 0) {
        return std::nullopt;
    }

    isize32 spr_size {spr->GetSize()};
    ipos32 sprite_root_offset {mspr->GetSpriteRootOffset()};
    int16_t angle_deg {mspr->GetAngle()};
    bool use_map_projected {mspr->GetMapProjected()};
    ipos32 local_displacement;

    if (angle_deg == 0 && !use_map_projected) {
        local_displacement = local_point;
    }
    else {
        float32_t center_x {numeric_cast<float32_t>(spr_size.width) * 0.5f - numeric_cast<float32_t>(sprite_root_offset.x)};
        float32_t center_y {numeric_cast<float32_t>(spr_size.height) * 0.5f - numeric_cast<float32_t>(sprite_root_offset.y)};
        MapSpriteTransform transform {MakeMapSpriteTransform(angle_deg, use_map_projected, center_x, center_y, _settings->Geometry.MapCameraAngle)};
        float32_t point_x {numeric_cast<float32_t>(local_point.x)};
        float32_t point_y {numeric_cast<float32_t>(local_point.y)};

        ApplyMapSpriteTransform(point_x, point_y, transform);

        float32_t int32_min {numeric_cast<float32_t>(std::numeric_limits<int32_t>::min())};
        float32_t int32_max {numeric_cast<float32_t>(std::numeric_limits<int32_t>::max())};

        if (!std::isfinite(point_x) || !std::isfinite(point_y) || point_x < int32_min || point_x >= int32_max || point_y < int32_min || point_y >= int32_max) {
            return std::nullopt;
        }

        local_displacement = ipos32 {iround<int32_t>(point_x), iround<int32_t>(point_y)};
    }

    nptr<const ipos32> spr_offset_ptr {mspr->GetPSprOffset()};
    ipos32 spr_offset {spr_offset_ptr ? *spr_offset_ptr : ipos32 {}};
    int32_t elevation_offset {0};

    if (mspr->GetElevation() != 0) {
        float32_t elevation {numeric_cast<float32_t>(mspr->GetElevation())};
        float32_t elevation_y {std::cos(GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT) * elevation};
        elevation_offset = iround<int32_t>(elevation_y);
    }

    constexpr int32_t CENTER_X {GameSettings::MAP_HEX_WIDTH / 2};
    constexpr int32_t CENTER_Y {GameSettings::MAP_HEX_HEIGHT / 2};
    ipos32 hex_offset {mspr->GetHexOffset()};
    int64_t offset_x {numeric_cast<int64_t>(hex_offset.x) + numeric_cast<int64_t>(spr_offset.x) + numeric_cast<int64_t>(local_displacement.x) - CENTER_X};
    int64_t offset_y {numeric_cast<int64_t>(hex_offset.y) + numeric_cast<int64_t>(spr_offset.y) + numeric_cast<int64_t>(local_displacement.y) - CENTER_Y - elevation_offset};

    int64_t center_offset_x {offset_x + CENTER_X};
    int64_t center_offset_y {offset_y + CENTER_Y};

    // DrawMapSprite adds the hex center in int32 arithmetic when attaching the holder
    if (offset_x < std::numeric_limits<int32_t>::min() || offset_x > std::numeric_limits<int32_t>::max() || //
        offset_y < std::numeric_limits<int32_t>::min() || offset_y > std::numeric_limits<int32_t>::max() || //
        center_offset_x < std::numeric_limits<int32_t>::min() || center_offset_x > std::numeric_limits<int32_t>::max() || //
        center_offset_y < std::numeric_limits<int32_t>::min() || center_offset_y > std::numeric_limits<int32_t>::max()) {
        return std::nullopt;
    }

    ipos32 holder_offset {numeric_cast<int32_t>(offset_x), numeric_cast<int32_t>(offset_y)};
    ipos32 ground_offset {numeric_cast<int32_t>(center_offset_x), numeric_cast<int32_t>(center_offset_y)};
    vec3 carrier {mspr->GetMapRootProjection()};
    DrawOrderType draw_order {mspr->GetDrawOrder()};
    float32_t target_depth {carrier.z};

    if (draw_order >= DrawOrderType::NormalBegin && draw_order <= DrawOrderType::NormalEnd) {
        float32_t angle_rad {GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT};
        float32_t sin_a {std::sin(angle_rad)};
        float32_t cos_a {std::cos(angle_rad)};
        float32_t tan_a {sin_a / cos_a};
        int64_t depth_y {numeric_cast<int64_t>(local_displacement.y) + numeric_cast<int64_t>(mspr->GetRootOffset().y)};

        target_depth = carrier.z - numeric_cast<float32_t>(depth_y) * tan_a;
    }

    vec3 ground_world {GeometryHelper::GetHexWorldPos(mspr->GetHex(), ground_offset, 0.0f)};
    float32_t ground_depth {GeometryHelper::ProjectWorldToMap(ground_world).z};

    if (!std::isfinite(target_depth) || !std::isfinite(ground_depth)) {
        return std::nullopt;
    }

    float32_t depth_correction {target_depth - ground_depth};

    if (!std::isfinite(depth_correction)) {
        return std::nullopt;
    }

    return pair<ipos32, float32_t> {holder_offset, depth_correction};
}

auto SpriteManager::IsEggTransp(ipos32 pos, ptr<const MapSprite> mspr) const -> bool
{
    for (size_t slot_index {0}; slot_index < EGG_SLOT_COUNT; slot_index++) {
        const auto& egg {_eggSlots[slot_index]};
        auto slot {slot_index == 0 ? TransparentEggSlot::Primary : TransparentEggSlot::Secondary};

        if (!egg.Valid) {
            continue;
        }
        if (!CheckEggAppearence(slot, mspr)) {
            continue;
        }
        if (egg.Radius.width <= 0.0f || egg.Radius.height <= 0.0f) {
            continue;
        }

        float32_t dx {(numeric_cast<float32_t>(pos.x) - egg.Center.x) / egg.Radius.width};
        float32_t dy {(numeric_cast<float32_t>(pos.y) - egg.Center.y) / egg.Radius.height};
        float32_t egg_alpha_raw {std::clamp(dx * dx + dy * dy, 0.0f, 1.0f)};
        float32_t transition_start {std::clamp(_settings->Render.EggTransparencyTransitionFactor, 0.0f, 0.9999f)};
        float32_t egg_alpha {egg_alpha_raw <= transition_start ? 0.0f : (egg_alpha_raw - transition_start) / (1.0f - transition_start)};

        if (!CheckHitTest(iround<int32_t>(egg_alpha * 255.0f))) {
            return true;
        }
    }

    return false;
}

void SpriteManager::DrawPoints(const_span<PrimitivePoint> points, RenderPrimitiveType prim, nptr<const irect32> draw_area, nptr<RenderEffect> custom_effect)
{
    FO_TRACE_ZONE(Render);

    if (points.empty()) {
        return;
    }

    Flush();

    auto effect {custom_effect ? custom_effect : _effectMngr->Effects.Primitive};
    FO_VERIFY_AND_THROW(effect, "Effect is null");

    // Check primitives
    size_t count {points.size()};

    if (count == 0) {
        return;
    }

    switch (prim) {
    case RenderPrimitiveType::PointList:
        break;
    case RenderPrimitiveType::LineList:
        FO_VERIFY_AND_THROW(count % 2 == 0, "LineList primitive requires an even number of sprite vertices", count, prim);
        break;
    case RenderPrimitiveType::LineStrip:
        FO_VERIFY_AND_THROW(count > 1, "Sprite corner count is too small", count);
        break;
    case RenderPrimitiveType::TriangleList:
        FO_VERIFY_AND_THROW(count % 3 == 0, "TriangleList primitive requires sprite vertices grouped by triples", count, prim);
        break;
    case RenderPrimitiveType::TriangleStrip:
        FO_VERIFY_AND_THROW(count > 2, "Sprite triangle corner count is too small", count);
        break;
    }

    auto& vbuf {_primitiveDrawBuf->Vertices};
    size_t& vpos {_primitiveDrawBuf->VertCount};
    auto& ibuf {_primitiveDrawBuf->Indices};
    size_t& ipos {_primitiveDrawBuf->IndCount};

    vpos = 0;
    ipos = 0;

    _primitiveDrawBuf->CheckAllocBuf(count, count);

    vpos = count;
    ipos = count;

    fpos32 draw_area_offset {draw_area ? fpos32 {numeric_cast<float32_t>(draw_area->x), numeric_cast<float32_t>(draw_area->y)} : fpos32 {}};

    for (size_t i {0}; i < count; i++) {
        const auto& point {points[i]};
        ipos32 pos {point.PointPos};

        if (point.PointOffset) {
            pos += *point.PointOffset;
        }
        if (draw_area) {
            pos -= ipos32(draw_area->x, draw_area->y);
        }

        vbuf[i].PosX = numeric_cast<float32_t>(pos.x);
        vbuf[i].PosY = numeric_cast<float32_t>(pos.y);
        vbuf[i].PosZ = point.PointPosZ;
        vbuf[i].Color = point.PPointColor ? *point.PPointColor : point.PointColor;

        // TexU/TexV = caller's PrimitivePoint::TexUV + draw_area top-left
        vbuf[i].TexU = point.TexUV.x + draw_area_offset.x;
        vbuf[i].TexV = point.TexUV.y + draw_area_offset.y;
        // Free-form per-vertex data forwarded verbatim to location 3 (InTexEggCoord)
        vbuf[i].EggFlags[0] = point.EggData.x;
        vbuf[i].EggFlags[1] = point.EggData.y;

        ibuf[i] = numeric_cast<vindex_t>(i);
    }

    _primitiveDrawBuf->PrimType = prim;
    _primitiveDrawBuf->Upload(effect->GetUsage(), count, count);

    EnableScissor();
    scope_exit disable_scissor {[this]() noexcept { safe_call([this] { DisableScissor(); }); }};

    effect->DrawBuffer(_primitiveDrawBuf, 0, count);
}

void SpriteManager::DrawSpriteWithEffect(ptr<const Sprite> spr, ipos32 pos, ucolor color, ptr<RenderEffect> effect, int32_t padding)
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(padding >= 0, "Padding is negative");
    FO_VERIFY_AND_THROW(effect->GetUsage() == EffectUsage::QuadSprite, "Effect usage is not quad sprite");

    auto source_spr {spr};

    if (auto sheet {spr.dyn_cast<const SpriteSheet>()}) {
        source_spr = sheet->GetCurrentSprite();
    }

    auto atlas_spr {source_spr.dyn_cast<const AtlasSprite>()};

    if (!atlas_spr) {
        return;
    }

    optional<AtlasSpriteRegion> region {atlas_spr->ResolveRegion({}, {1.0f, 1.0f}, {fpos32(pos), fsize32(atlas_spr->GetSize())})};

    if (!region.has_value()) {
        return;
    }

    Flush();

    auto texture {atlas_spr->GetAtlas()->GetTexture()};
    frect32 sr {region->TextureRect};
    float32_t padding_f {numeric_cast<float32_t>(padding)};
    float32_t txw {texture->SizeData[2] * padding_f};
    float32_t txh {texture->SizeData[3] * padding_f};
    frect32 textureuv {frect32(sr.x - txw, sr.y - txh, sr.width + txw * 2.0f, sr.height + txh * 2.0f)};
    frect32 borders {frect32(region->DrawRect.x - padding_f, region->DrawRect.y - padding_f, region->DrawRect.width + padding_f * 2.0f, region->DrawRect.height + padding_f * 2.0f)};

    color = ApplyColorBrightness(color);

    auto& vbuf {_spriteEffectDrawBuf->Vertices};
    size_t vpos {0};

    vbuf[vpos].PosX = borders.x;
    vbuf[vpos].PosY = borders.y + borders.height;
    vbuf[vpos].PosZ = 0.0f;
    vbuf[vpos].TexU = textureuv.x;
    vbuf[vpos].TexV = textureuv.y + textureuv.height;
    vbuf[vpos].EggFlags[0] = 0.0f;
    vbuf[vpos].EggFlags[1] = 0.0f;
    vbuf[vpos++].Color = color;

    vbuf[vpos].PosX = borders.x;
    vbuf[vpos].PosY = borders.y;
    vbuf[vpos].PosZ = 0.0f;
    vbuf[vpos].TexU = textureuv.x;
    vbuf[vpos].TexV = textureuv.y;
    vbuf[vpos].EggFlags[0] = 0.0f;
    vbuf[vpos].EggFlags[1] = 0.0f;
    vbuf[vpos++].Color = color;

    vbuf[vpos].PosX = borders.x + borders.width;
    vbuf[vpos].PosY = borders.y;
    vbuf[vpos].PosZ = 0.0f;
    vbuf[vpos].TexU = textureuv.x + textureuv.width;
    vbuf[vpos].TexV = textureuv.y;
    vbuf[vpos].EggFlags[0] = 0.0f;
    vbuf[vpos].EggFlags[1] = 0.0f;
    vbuf[vpos++].Color = color;

    vbuf[vpos].PosX = borders.x + borders.width;
    vbuf[vpos].PosY = borders.y + borders.height;
    vbuf[vpos].PosZ = 0.0f;
    vbuf[vpos].TexU = textureuv.x + textureuv.width;
    vbuf[vpos].TexV = textureuv.y + textureuv.height;
    vbuf[vpos].EggFlags[0] = 0.0f;
    vbuf[vpos].EggFlags[1] = 0.0f;
    vbuf[vpos].Color = color;

    if (effect->IsNeedSpriteBorderBuf()) {
        auto& sprite_border_buf {effect->SpriteBorderBuf = RenderEffect::SpriteBorderBuffer()};

        sprite_border_buf->SpriteBorder[0] = sr.x;
        sprite_border_buf->SpriteBorder[1] = sr.y;
        sprite_border_buf->SpriteBorder[2] = sr.x + sr.width;
        sprite_border_buf->SpriteBorder[3] = sr.y + sr.height;
    }

    _spriteEffectDrawBuf->Upload(effect->GetUsage());
    effect->DrawBuffer(_spriteEffectDrawBuf, 0, std::nullopt, texture);
}

auto SpriteManager::ApplyColorBrightness(ucolor color) const -> ucolor
{
    if (_settings->Render.Brightness != 0) {
        int32_t r {std::clamp(numeric_cast<int32_t>(color.comp.r) + _settings->Render.Brightness, 0, 255)};
        int32_t g {std::clamp(numeric_cast<int32_t>(color.comp.g) + _settings->Render.Brightness, 0, 255)};
        int32_t b {std::clamp(numeric_cast<int32_t>(color.comp.b) + _settings->Render.Brightness, 0, 255)};
        return ucolor {numeric_cast<uint8_t>(r), numeric_cast<uint8_t>(g), numeric_cast<uint8_t>(b), color.comp.a};
    }
    else {
        return color;
    }
}

static auto MakeMapSpriteTransform(int16_t angle_deg, bool use_map_projected, float32_t center_x, float32_t center_y, float32_t map_camera_angle) -> MapSpriteTransform
{
    MapSpriteTransform transform {};

    if (angle_deg == 0 && !use_map_projected) {
        return transform;
    }

    transform.Enabled = true;

    float32_t rad {numeric_cast<float32_t>(angle_deg) * (3.14159265f / 180.0f)};
    transform.Cos = angle_deg != 0 ? std::cos(rad) : 1.0f;
    transform.Sin = angle_deg != 0 ? std::sin(rad) : 0.0f;
    transform.YScale = use_map_projected ? std::cos(map_camera_angle * (3.14159265f / 180.0f)) : 1.0f;
    transform.CenterX = center_x;
    transform.CenterY = center_y;

    return transform;
}

static void ApplyMapSpriteTransform(float32_t& pos_x, float32_t& pos_y, const MapSpriteTransform& transform)
{
    if (!transform.Enabled) {
        return;
    }

    float32_t dx {pos_x - transform.CenterX};
    float32_t dy {pos_y - transform.CenterY};
    pos_x = transform.CenterX + dx * transform.Cos - dy * transform.Sin;
    pos_y = transform.CenterY + (dx * transform.Sin + dy * transform.Cos) * transform.YScale;
}

FO_END_NAMESPACE
