// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ModelSprites.h"

#if FO_ENABLE_3D

#include "Application.h"
#include "EngineBase.h"
#include "ModelInstance.h"
#include "ModelManager.h"

FO_BEGIN_NAMESPACE

static constexpr timespan HIT_MASK_REFRESH_INTERVAL {std::chrono::milliseconds {100}};

auto ModelSpriteHitMask::IsHitTest(ipos32 pos) const -> bool
{
    if (!_maskSize.is_valid_pos(pos)) {
        return false;
    }

    return _mask[numeric_cast<size_t>(pos.y) * numeric_cast<size_t>(_maskSize.width) + numeric_cast<size_t>(pos.x)];
}

void ModelSpriteHitMask::Refresh(ptr<const RenderTexture> texture, ipos32 pos, isize32 size, const function<bool(int32_t)>& check_hit, nanotime now)
{
    FO_TRACE_ZONE(Render);

    auto discard_readback_on_fail {scope_fail([this]() noexcept {
        _readback.reset();
        _stale = true;
        _refreshRequested = true;
    })};

    if (!_readback && _stale && _refreshRequested && now >= _nextRefreshTime) {
        _readback = texture->RequestTextureRegion(pos, size);
        _readbackSize = size;
        _stale = false;
        _refreshRequested = false;
        _nextRefreshTime = now + HIT_MASK_REFRESH_INTERVAL;
    }

    if (!_readback) {
        return;
    }

    optional<vector<ucolor>> pixels {_readback->TakePixels()};

    if (!pixels.has_value()) {
        return;
    }

    vector<bool> mask {vector<bool>(pixels->size())};

    for (size_t i {0}; i < pixels->size(); i++) {
        mask[i] = check_hit(numeric_cast<int32_t>((*pixels)[i].comp.a));
    }

    _mask = std::move(mask);
    _maskSize = _readbackSize;
    _readback.reset();
}

ModelSprite::ModelSprite(ptr<SpriteManager> spr_mngr, ptr<ModelSpriteFactory> factory, unique_ptr<ModelInstance> model, AtlasType atlas_type) :
    AtlasSprite(spr_mngr, {}, {}, {}, {}, {}, {}),
    _factory {factory},
    _model {std::move(model)},
    _atlasType {atlas_type}
{
}

ModelSprite::~ModelSprite() = default;

auto ModelSprite::GetModel() -> ptr<ModelInstance>
{
    return _model;
}

auto ModelSprite::IsPlaying() const -> bool
{
    return _model->IsAnimationPlaying();
}

auto ModelSprite::IsHitTest(ipos32 pos) const -> bool
{
    if (!_size.is_valid_pos(pos)) {
        return false;
    }

    _hitMask.RequestRefresh();

    return _hitMask.IsHitTest(pos);
}

// New copies are throttled; pending readbacks are polled independently until their pixels arrive
void ModelSprite::RefreshHitMask() const
{
    ptr<const RenderTexture> atlas_tex {GetAtlas()->GetTexture()};
    ipos32 atlas_pos {iround<int32_t>(atlas_tex->SizeData[0] * GetAtlasRect().x), iround<int32_t>(atlas_tex->SizeData[1] * GetAtlasRect().y)};
    _hitMask.Refresh(atlas_tex, atlas_pos, _size, [this](int32_t value) { return _sprMngr->CheckHitTest(value); }, _sprMngr->GetTimer().GetFrameTime());
}

auto ModelSprite::GetViewSize() const -> optional<irect32>
{
    irect32 view_rect {_model->GetViewRect()};

    return irect32 {
        view_rect.x + view_rect.width / 2 - _offset.x,
        view_rect.y + view_rect.height - _offset.y,
        view_rect.width,
        view_rect.height,
    };
}

// The model lights its whole logical frame, so the colors of a picture column stay put while the crop follows the pose
auto ModelSprite::GetSpanColors(int32_t left, int32_t right, const tuple<ucolor, ucolor>& colors) const -> tuple<ucolor, ucolor>
{
    FO_STRONG_ASSERT(_frameSize.width > 0 && _frameSize.height > 0 && _cropRect.x >= 0 && _cropRect.y >= 0 && _cropRect.width > 0 && _cropRect.height > 0 && numeric_cast<int64_t>(_cropRect.x) + _cropRect.width <= _frameSize.width && numeric_cast<int64_t>(_cropRect.y) + _cropRect.height <= _frameSize.height, "Model sprite crop is outside the logical frame", _cropRect, _frameSize);

    isize32 lighting_size {_model->GetLightingSize()};
    FO_STRONG_ASSERT(lighting_size.width > 0, "Model sprite lighting frame width must be positive", lighting_size.width);

    // The lighting frame is centered in the logical frame, where the picture starts at the crop column
    int32_t span_left {_frameSize.width / 2 - lighting_size.width / 2 - _cropRect.x};
    return InterpolateSpanColors(left, right, span_left, lighting_size.width, colors);
}

auto ModelSprite::FillData(ptr<RenderDrawBuffer> dbuf, const frect32& pos, const tuple<ucolor, ucolor>& colors) const -> size_t
{
    return AtlasSprite::FillData(dbuf, pos, GetSpanColors(0, _size.width, colors));
}

void ModelSprite::Prewarm()
{
    FO_TRACE_ZONE(Model);

    _model->PrewarmParticles();
    _model->RequestRedraw();
}

void ModelSprite::SetDirection(mdir dir)
{
    _model->SetLookDir(dir);
    _model->SetMoveDir(dir, true);
}

void ModelSprite::Play(hstring anim_name, bool looped, bool reversed)
{
    ignore_unused(anim_name);
    ignore_unused(looped);
    ignore_unused(reversed);

    StartUpdate();
}

void ModelSprite::Stop()
{
}

auto ModelSprite::PrepareUpdate() -> bool
{
    _frameUpdatePrepared = true;
    _frameCpuPosePrepared = false;
    _model->PrepareFrameLayout();

    _frameAtlasDrawPending = _model->NeedForceDraw() || _model->NeedDraw();

    if (!_frameAtlasDrawPending) {
        return false;
    }

    // Everything a worker must not touch happens right here: the layout refresh above, the frame resize below, and
    // the pose inputs the model settles from its controllers. What is left for the batch is the evaluation itself
    _preparedRenderFrameSize = _factory->SettleModelFrame(this);
    _model->PrepareSpriteFramePose(true);
    _frameCpuPosePrepared = true;

    return true;
}

void ModelSprite::RunPreparedUpdate()
{
    _model->EvaluateFramePose();
}

auto ModelSprite::Update() -> bool
{
    // Without a preparation pass this is the original single-pass update, predicate included
    if (!_frameUpdatePrepared) {
        _model->PrepareFrameLayout();
        _frameAtlasDrawPending = _model->NeedForceDraw() || _model->NeedDraw();
    }

    _frameUpdatePrepared = false;

    if (_frameAtlasDrawPending) {
        _frameAtlasDrawPending = false;
        DrawToAtlas();
    }

    RefreshHitMask();

    return true;
}

void ModelSprite::SetSize(isize32 size)
{
    FO_VERIFY_AND_THROW(size.width > 0, "Size width must be positive", size.width);
    FO_VERIFY_AND_THROW(size.height > 0, "Size height must be positive", size.height);

    int32_t max_draw_width {AppRender::MAX_ATLAS_WIDTH / ModelInstance::FRAME_SCALE};
    int32_t max_draw_height {AppRender::MAX_ATLAS_HEIGHT / ModelInstance::FRAME_SCALE};
    FO_VERIFY_AND_THROW(size.width <= max_draw_width, "Requested model sprite width exceeds the renderable frame", size.width, max_draw_width);
    FO_VERIFY_AND_THROW(size.height <= max_draw_height, "Requested model sprite height exceeds the renderable frame", size.height, max_draw_height);

    _requestedFrameSize = size;
    _model->RequestRedraw();
}

void ModelSprite::DrawToAtlas()
{
    _factory->DrawModelToAtlas(this);

    // Redraws alone do not request readback; picking asks for a newer mask when needed
    _hitMask.MarkStale();
}

void ModelSprite::SetupFrame(isize32 frame_size)
{
    FO_VERIFY_AND_THROW(frame_size.width > 0, "Frame width must be positive", frame_size.width);
    FO_VERIFY_AND_THROW(frame_size.height > 0, "Frame height must be positive", frame_size.height);

    if (frame_size == _frameSize) {
        return;
    }

    if (_model->GetDrawSize() != frame_size) {
        _model->SetupFrame(frame_size, _model->GetFramePivot());
    }

    _frameSize = frame_size;
    _boundedCropEstablished = false;
    _cropEnvelopeId.reset();
}

auto ModelSprite::PrepareFrameCrop(isize32 frame_size, optional<ModelSpriteBounds> bounds) -> PreparedFrameCrop
{
    FO_VERIFY_AND_THROW(frame_size.width > 0, "Frame width must be positive", frame_size.width);
    FO_VERIFY_AND_THROW(frame_size.height > 0, "Frame height must be positive", frame_size.height);

    irect32 full_frame_crop {0, 0, frame_size.width, frame_size.height};
    irect32 normalized_crop {full_frame_crop};
    bool has_bounded_crop {false};
    optional<ModelSpriteBoundsEnvelopeId> envelope_id {};

    if (bounds && bounds->Rect.width > 0 && bounds->Rect.height > 0) {
        const irect32& crop_rect {bounds->Rect};
        int64_t crop_left {std::clamp<int64_t>(crop_rect.x, 0, frame_size.width)};
        int64_t crop_top {std::clamp<int64_t>(crop_rect.y, 0, frame_size.height)};
        int64_t crop_right {std::clamp<int64_t>(numeric_cast<int64_t>(crop_rect.x) + crop_rect.width, 0, frame_size.width)};
        int64_t crop_bottom {std::clamp<int64_t>(numeric_cast<int64_t>(crop_rect.y) + crop_rect.height, 0, frame_size.height)};

        if (crop_right > crop_left && crop_bottom > crop_top) {
            normalized_crop = {
                numeric_cast<int32_t>(crop_left),
                numeric_cast<int32_t>(crop_top),
                numeric_cast<int32_t>(crop_right - crop_left),
                numeric_cast<int32_t>(crop_bottom - crop_top),
            };
            has_bounded_crop = true;
            envelope_id = bounds->EnvelopeId;
        }
    }

    bool same_frame {frame_size == _frameSize};
    bool same_envelope {envelope_id && _cropEnvelopeId && envelope_id->BodyAnimationIndices == _cropEnvelopeId->BodyAnimationIndices && envelope_id->MoveAnimationIndices == _cropEnvelopeId->MoveAnimationIndices && envelope_id->CombinedMeshGenerationRevision == _cropEnvelopeId->CombinedMeshGenerationRevision && envelope_id->BodyAnimationCount == _cropEnvelopeId->BodyAnimationCount && envelope_id->MoveAnimationCount == _cropEnvelopeId->MoveAnimationCount && envelope_id->ShadowEnabled == _cropEnvelopeId->ShadowEnabled && envelope_id->FullFrame == _cropEnvelopeId->FullFrame};

    if (same_frame && same_envelope && has_bounded_crop && _boundedCropEstablished) {
        // Keep the slot stable across small pose-to-pose bounds changes
        normalized_crop.expand(_cropRect);
    }

    // Anchor the sprite on the model origin's exact pixel inside the frame (its ground point), not a fixed
    // centre-x / three-quarter-y fraction: X keeps the crop centred on the origin, Y hangs it from the origin row
    ipos32 pivot {_model->GetFramePivot()};
    int32_t offset_x {numeric_cast<int32_t>(numeric_cast<int64_t>(normalized_crop.x) + normalized_crop.width / 2 - pivot.x)};
    int32_t offset_y {numeric_cast<int32_t>(numeric_cast<int64_t>(normalized_crop.y) + normalized_crop.height - pivot.y)};
    PreparedFrameCrop prepared_crop {
        .FrameSize = frame_size,
        .CropRect = normalized_crop,
        .Size = normalized_crop.size(),
        .Offset = {offset_x, offset_y},
        .BoundedCropEstablished = has_bounded_crop,
        .CropEnvelopeId = envelope_id,
    };

    if (_atlasAllocation && same_frame && normalized_crop == _cropRect) {
        prepared_crop.Atlas = _atlas;
        prepared_crop.AtlasRect = _atlasRect;
        prepared_crop.ReuseAtlasAllocation = true;
        return prepared_crop;
    }

    auto&& [atlas, atlas_allocation, pos] {_sprMngr->GetAtlasMngr()->FindAtlasPlace(_atlasType, normalized_crop.size())};

    prepared_crop.Atlas = atlas;
    prepared_crop.AtlasRect.x = numeric_cast<float32_t>(pos.x) / numeric_cast<float32_t>(atlas->GetSize().width);
    prepared_crop.AtlasRect.y = numeric_cast<float32_t>(pos.y) / numeric_cast<float32_t>(atlas->GetSize().height);
    prepared_crop.AtlasRect.width = numeric_cast<float32_t>(normalized_crop.width) / numeric_cast<float32_t>(atlas->GetSize().width);
    prepared_crop.AtlasRect.height = numeric_cast<float32_t>(normalized_crop.height) / numeric_cast<float32_t>(atlas->GetSize().height);
    prepared_crop.AtlasAllocation = std::move(atlas_allocation);
    return prepared_crop;
}

void ModelSprite::CommitFrameCrop(PreparedFrameCrop&& prepared_crop)
{
    SetupFrame(prepared_crop.FrameSize);
    _cropRect = prepared_crop.CropRect;
    _size = prepared_crop.Size;
    _offset = prepared_crop.Offset;
    _boundedCropEstablished = prepared_crop.BoundedCropEstablished;
    _cropEnvelopeId = prepared_crop.CropEnvelopeId;

    if (!prepared_crop.ReuseAtlasAllocation) {
        _atlas = prepared_crop.Atlas;
        _atlasRect = prepared_crop.AtlasRect;
        _atlasAllocation = std::move(prepared_crop.AtlasAllocation);
    }
}

void ModelSprite::ApplyFrameCrop(isize32 frame_size, optional<ModelSpriteBounds> bounds)
{
    CommitFrameCrop(PrepareFrameCrop(frame_size, bounds));
}

ModelSpriteFactory::ModelSpriteFactory(ptr<SpriteManager> spr_mngr, ptr<ResourceManager> res_mngr, ptr<RenderSettings> settings, ptr<const EngineMetadata> engine_metadata, ptr<EffectManager> effect_mngr, ptr<GameTimer> game_time, ptr<AnimationResolver> anim_name_resolver) :
    _sprMngr {spr_mngr},
    _resMngr {res_mngr},
    _settings {settings},
    _effectMngr {effect_mngr},
    _modelMngr {safe_alloc::make_unique<ModelManager>(
        settings, res_mngr->GetResources(), engine_metadata, effect_mngr, &spr_mngr->GetRender(), game_time, anim_name_resolver, //
        [this, engine_metadata](string_view path) mutable FO_DEFERRED { return LoadTexture(engine_metadata->Hashes.to_hashed_string(path), AtlasType::MeshTextures); }, //
        [this, engine_metadata](string_view path) mutable FO_DEFERRED { return LoadTexture(engine_metadata->Hashes.to_hashed_string(path), AtlasType::ParticleTextures); }, //
        [spr_mngr]() mutable FO_DEFERRED { return spr_mngr->IsDrawWireframe(); }, //
        spr_mngr->GetWorkScheduler())},
    _recentPose {safe_alloc::make_unique<ModelSpritePose>()}
{
}

ModelSpriteFactory::~ModelSpriteFactory() = default;

auto ModelSpriteFactory::GetModelMngr() -> ptr<ModelManager>
{
    return _modelMngr;
}

auto ModelSpriteFactory::LoadSprite(hstring path, AtlasType atlas_type) -> shared_ptr<Sprite>
{
    FO_TRACE_ZONE(Model);

    auto model {_modelMngr->CreateModel(path)};

    if (!model) {
        return nullptr;
    }

    if (atlas_type == AtlasType::IfaceSprites && UsesModelDetail(_settings->Render.ModelQuality)) {
        model->ScheduleSprite(MODEL_SPRITE_LEVEL_DETAIL, true);
        model->ApplySpriteQuality();
    }

    model->PrepareFrameLayout();
    isize32 draw_size {model->GetDrawSize()};
    auto model_owner {model.take_not_null()};
    auto model_spr {safe_alloc::make_shared<ModelSprite>(_sprMngr, this, std::move(model_owner), atlas_type)};
    model_spr->ApplyFrameCrop(draw_size, model_spr->_model->GetSpriteBounds());

    return model_spr;
}

void ModelSpriteFactory::ClenupCache()
{
    FO_TRACE_ZONE(Model);

    _sprMngr->Flush();

    _recentTarget = nullptr;

    while (!_rtIntermediate.empty()) {
        ptr<RenderTarget> rt {_rtIntermediate.back()};
        _rtIntermediate.pop_back();
        ReleaseIntermediateRenderTarget(rt);
    }
}

auto ModelSpriteFactory::AcquireIntermediateRenderTarget(isize32 size, nptr<const RenderTarget> keep) -> ptr<RenderTarget>
{
    FO_TRACE_ZONE(Model);

    // 32 MiB of RGBA colour storage, plus backend depth storage. One oversized frame may use the cache alone
    constexpr uint64_t pixel_budget {8 * 1024 * 1024};
    uint64_t cached_pixels {0};

    for (auto it {_rtIntermediate.begin()}; it != _rtIntermediate.end(); ++it) {
        isize32 cached_size {(*it)->GetTexture()->Size};

        if (cached_size == size) {
            std::rotate(it, std::next(it), _rtIntermediate.end());
            return _rtIntermediate.back();
        }

        cached_pixels += numeric_cast<uint64_t>(cached_size.width) * numeric_cast<uint64_t>(cached_size.height);
    }

    uint64_t requested_pixels {numeric_cast<uint64_t>(size.width) * numeric_cast<uint64_t>(size.height)};

    // The kept target is still to be read by the caller, so it survives the eviction even over the budget
    while (cached_pixels + requested_pixels > pixel_budget) {
        auto retired_it {std::ranges::find_if(_rtIntermediate, [keep](ptr<RenderTarget> cached) { return nptr<const RenderTarget> {cached} != keep; })};

        if (retired_it == _rtIntermediate.end()) {
            break;
        }

        _sprMngr->Flush();
        ptr<RenderTarget> rt {*retired_it};
        isize32 retired_size {rt->GetTexture()->Size};
        cached_pixels -= numeric_cast<uint64_t>(retired_size.width) * numeric_cast<uint64_t>(retired_size.height);
        _rtIntermediate.erase(retired_it);
        ReleaseIntermediateRenderTarget(rt);
    }

    ptr<RenderTarget> rt {_sprMngr->GetRtMngr().CreateRenderTarget(true, size, true)};
    _rtIntermediate.emplace_back(rt);
    return rt;
}

void ModelSpriteFactory::ReleaseIntermediateRenderTarget(ptr<RenderTarget> rt)
{
    FO_TRACE_ZONE(Model);

    // DrawTexture stores this borrow after the immediate draw; discard it before retiring its owner
    ptr<const RenderTexture> texture {rt->GetTexture()};

    for (nptr<RenderEffect> effect : {_effectMngr->Effects.FlushRenderTarget, _effectMngr->Effects.ModelShadowBlur}) {
        if (effect && effect->MainTex == texture) {
            effect->MainTex.reset();
        }
    }

    _sprMngr->GetRtMngr().DeleteRenderTarget(rt);
}

auto ModelSpriteFactory::RenderShadowMask(ptr<ModelInstance> model, isize32 mask_size) -> ptr<RenderTarget>
{
    FO_TRACE_ZONE(Model);

    // The frame projection fills any viewport, so the smaller target receives the same picture at the mask's resolution
    ptr<RenderTarget> rt_mask {AcquireIntermediateRenderTarget(mask_size)};

    _sprMngr->GetRtMngr().PushRenderTarget(rt_mask);
    auto pop_mask_rt_on_fail {scope_fail([this]() noexcept { safe_call([this] { _sprMngr->GetRtMngr().PopRenderTarget(); }); })};

    // The shadow pass tests and writes depth, and a leased target still carries the previous draw's depth
    _sprMngr->GetRtMngr().ClearCurrentRenderTarget(ucolor::clear, true);
    model->DrawSpriteFrame(ModelSpritePasses::Shadow);
    _sprMngr->GetRtMngr().PopRenderTarget();
    pop_mask_rt_on_fail.release();

    return rt_mask;
}

void ModelSpriteFactory::DrawBlurredShadow(ptr<const RenderTexture> mask, float32_t blur)
{
    FO_TRACE_ZONE(Model);

    nptr<RenderEffect> effect {_effectMngr->Effects.ModelShadowBlur};
    FO_VERIFY_AND_THROW(effect, "Model shadow blur effect is not loaded");

    ModelShadowBlurKernel kernel {CalculateModelShadowBlurKernel(blur)};
    auto& script_values {effect->ScriptValueBuf = RenderEffect::ScriptValueBuffer()};
    script_values->ScriptValue[0] = kernel.PairOffsets[0];
    script_values->ScriptValue[1] = kernel.PairOffsets[1];
    script_values->ScriptValue[2] = kernel.Weights[0];
    script_values->ScriptValue[3] = kernel.Weights[1];
    script_values->ScriptValue[4] = kernel.Weights[2];

    // The mask fills its whole texture and maps onto the whole frame; the clamped sampler repeats the mask's edge
    _sprMngr->DrawTexture(mask, false, nullptr, nullptr, effect);
}

auto ModelSpriteFactory::LoadTexture(hstring path, AtlasType atlas_type) -> pair<nptr<RenderTexture>, frect32>
{
    FO_TRACE_ZONE(Model);

    auto& loaded_textures {atlas_type == AtlasType::ParticleTextures ? _loadedParticleTextures : _loadedMeshTextures};
    auto result {pair<nptr<RenderTexture>, frect32>()};

    if (auto it {loaded_textures.find(path)}; it == loaded_textures.end()) {
        // Model UVs address the complete source bitmap; this callback cannot carry a cropped frame's SourceOffset
        auto atlas_spr {_resMngr->LoadSpriteAsQuad(path, atlas_type)};

        if (atlas_spr) {
            loaded_textures[path] = atlas_spr;
            result = {atlas_spr->GetAtlas()->GetTexture(), atlas_spr->GetAtlasRect()};
        }
        else {
            break_into_debugger();
            logging::write(logging::type::warning, "Texture '{}' not found", path);
            loaded_textures[path] = nullptr;
        }
    }
    else if (auto& atlas_spr {it->second}) {
        result = {atlas_spr->GetAtlas()->GetTexture(), atlas_spr->GetAtlasRect()};
    }

    return result;
}

static auto GrowModelFrame(ptr<const ModelInstance> model, isize32 frame_size, const ModelSpriteBounds& bounds, isize32 max_logical_frame) -> optional<ModelSpriteFramePlacement>
{
    ModelSpriteFramePlacement current_placement {.Size = frame_size, .Pivot = model->GetFramePivot()};
    ModelSpriteFramePlacement required_placement {.Size = bounds.RequiredFrameSize, .Pivot = bounds.Pivot};
    optional<ModelSpriteFramePlacement> settled_placement {MergeModelSpriteFramePlacements(current_placement, required_placement)};
    FO_VERIFY_AND_THROW(settled_placement, "Model sprite frame placements could not be merged", current_placement.Size, current_placement.Pivot, required_placement.Size, required_placement.Pivot);
    *settled_placement = ClampModelSpriteFramePlacement(*settled_placement, max_logical_frame);

    // A full-frame particle crop may already have enough pixels but still need its root moved inside that frame
    if (settled_placement->Size == current_placement.Size && settled_placement->Pivot == current_placement.Pivot) {
        return std::nullopt;
    }

    return settled_placement;
}

auto ModelSpriteFactory::SettleModelFrame(ptr<ModelSprite> model_spr) -> isize32
{
    FO_TRACE_ZONE(Model);

    auto request_redraw_on_fail {scope_fail([model = model_spr->GetModel()]() mutable noexcept { model->RequestRedraw(); })};
    model_spr->GetModel()->ApplySpriteQuality();
    model_spr->GetModel()->PrepareFrameLayout();
    isize32 max_logical_frame {ResolveModelSpriteMaxLogicalFrame(_settings->Render.ModelSpriteMaxTextureWidth, _settings->Render.ModelSpriteMaxTextureHeight, AppRender::MAX_ATLAS_WIDTH, AppRender::MAX_ATLAS_HEIGHT)};
    isize32 render_frame_size {model_spr->_requestedFrameSize.value_or(model_spr->GetModel()->GetDrawSize())};
    ModelSpriteFramePlacement start_placement {ClampModelSpriteFramePlacement({.Size = render_frame_size, .Pivot = model_spr->GetModel()->GetFramePivot()}, max_logical_frame)};
    render_frame_size = start_placement.Size;
    bool frame_reset {model_spr->GetModel()->TakeFrameLayoutReset()};

    if (model_spr->GetModel()->GetDrawSize() != render_frame_size) {
        model_spr->GetModel()->SetupFrame(render_frame_size, start_placement.Pivot);
        frame_reset = true;
    }

    // A reset frame is a tight box that the facing sweep and the shadow outgrow, and growing it after the pose
    // costs a second pose of the whole hierarchy
    if (frame_reset) {
        if (optional<ModelSpriteBounds> predicted_bounds {model_spr->GetModel()->PredictSpriteBounds()}) {
            if (optional<ModelSpriteFramePlacement> grown_placement {GrowModelFrame(model_spr->GetModel(), render_frame_size, *predicted_bounds, max_logical_frame)}) {
                model_spr->GetModel()->SetupFrame(grown_placement->Size, grown_placement->Pivot);
                render_frame_size = grown_placement->Size;
            }
        }
    }

    return render_frame_size;
}

void ModelSpriteFactory::DrawModelToAtlas(ptr<ModelSprite> model_spr)
{
    FO_TRACE_ZONE(Model);

    auto request_redraw_on_fail = scope_fail([model = model_spr->GetModel()]() mutable noexcept { model->RequestRedraw(); });

    isize32 max_logical_frame = ResolveModelSpriteMaxLogicalFrame(_settings->Render.ModelSpriteMaxTextureWidth, _settings->Render.ModelSpriteMaxTextureHeight, AppRender::MAX_ATLAS_WIDTH, AppRender::MAX_ATLAS_HEIGHT);

    // A sprite whose CPU pose was prepared before the frame batch keeps the frame that pose was built against;
    // settling it again here would move the root under an already evaluated skeleton
    bool pose_prepared = model_spr->_frameCpuPosePrepared;
    isize32 render_frame_size = pose_prepared ? model_spr->_preparedRenderFrameSize : SettleModelFrame(model_spr);
    model_spr->_frameCpuPosePrepared = false;

    // The frame size is known from the posed skeleton without any GPU read-back, so the model is posed and measured
    // first; placements merge in root-relative coordinates, or rounding could alternate pivots forever
    optional<ModelSpriteBounds> bounds {};

    for (size_t size_pass = 0; size_pass < 3; size_pass++) {
        if (size_pass == 0 && pose_prepared) {
            // Prepared on the owner, evaluated by the batch, finished here: the same three phases PoseSpriteFrame runs
            model_spr->GetModel()->FinalizeFramePose();
        }
        else {
            model_spr->GetModel()->PoseSpriteFrame(size_pass == 0);
        }

        bounds = model_spr->_model->GetSpriteBounds();

        if (bounds) {
            if (optional<ModelSpriteFramePlacement> grown_placement {GrowModelFrame(model_spr->GetModel(), render_frame_size, *bounds, max_logical_frame)}) {
                FO_VERIFY_AND_THROW(size_pass + 1 < 3, "Model sprite frame did not converge after expansion", render_frame_size, model_spr->GetModel()->GetFramePivot(), bounds->RequiredFrameSize, bounds->Pivot, grown_placement->Size, grown_placement->Pivot);
                model_spr->_model->SetupFrame(grown_placement->Size, grown_placement->Pivot);
                render_frame_size = grown_placement->Size;
                continue;
            }
        }

        break;
    }

    // Render the posed model once, at the settled size, into the full logical frame before applying the tight atlas crop
    int32_t quality {model_spr->GetModel()->GetSpriteQuality()};
    bool detailed {quality == MODEL_SPRITE_LEVEL_DETAIL && render_frame_size.width <= max_logical_frame.width / 2 && render_frame_size.height <= max_logical_frame.height / 2};
    int32_t samples {detailed ? 4 : (quality == MODEL_SPRITE_LEVEL_LOW ? 1 : ModelInstance::FRAME_SCALE)};
    isize32 frame_size {render_frame_size.width * samples, render_frame_size.height * samples};
    FO_VERIFY_AND_THROW(frame_size.width <= AppRender::MAX_ATLAS_WIDTH && frame_size.height <= AppRender::MAX_ATLAS_HEIGHT, "Model sprite frame exceeds the device texture limit", frame_size.width, frame_size.height, render_frame_size.width, render_frame_size.height, samples, AppRender::MAX_ATLAS_WIDTH, AppRender::MAX_ATLAS_HEIGHT);

    // Every actor advances its own pose and events. Only an identical completed frame can skip the GPU passes
    ptr<RenderTarget> rt_model {[&]() -> ptr<RenderTarget> {
        if (model_spr->GetModel()->MatchSpritePose(*_recentPose) && _recentTarget && _recentTarget->GetSize() == frame_size) {
            return _recentTarget;
        }

        _recentTarget = nullptr;
        // The mask is drawn before the frame target is leased, and that lease keeps the mask for the blurred composite
        nptr<RenderTarget> rt_shadow_mask {};
        float32_t shadow_blur {quality < MODEL_SPRITE_LEVEL_MEDIUM ? model_spr->GetModel()->GetShadowBlur() : 0.0f};

        if (shadow_blur > 0.0f) {
            rt_shadow_mask = RenderShadowMask(model_spr->GetModel(), CalculateModelShadowMaskSize(render_frame_size, shadow_blur));
        }

        ptr<RenderTarget> target {AcquireIntermediateRenderTarget(frame_size, rt_shadow_mask)};

        _sprMngr->GetRtMngr().PushRenderTarget(target);
        auto pop_model_rt_on_fail {scope_fail([this]() noexcept { safe_call([this] { _sprMngr->GetRtMngr().PopRenderTarget(); }); })};
        _sprMngr->GetRtMngr().ClearCurrentRenderTarget(ucolor::clear, true);

        if (rt_shadow_mask) {
            DrawBlurredShadow(rt_shadow_mask->GetTexture(), shadow_blur);
        }

        model_spr->GetModel()->DrawSpriteFrame(rt_shadow_mask ? ModelSpritePasses::Body : ModelSpritePasses::All);
        _sprMngr->GetRtMngr().PopRenderTarget();
        pop_model_rt_on_fail.release();

        if (_recentPose->Model) {
            _recentTarget = target;
        }

        return target;
    }()};

    // Two bilinear half-size resolves include all 16 samples. A single 3x resolve would pick only the centre
    if (detailed) {
        samples = ModelInstance::FRAME_SCALE;
        isize32 half_size {render_frame_size.width * samples, render_frame_size.height * samples};
        ptr<RenderTarget> half_target {AcquireIntermediateRenderTarget(half_size, rt_model)};
        _sprMngr->GetRtMngr().PushRenderTarget(half_target);
        auto pop_half_on_fail {scope_fail([this]() noexcept { safe_call([this] { _sprMngr->GetRtMngr().PopRenderTarget(); }); })};
        _sprMngr->DrawTexture(rt_model->GetTexture(), false, nullptr, nullptr);
        _sprMngr->GetRtMngr().PopRenderTarget();
        pop_half_on_fail.release();
        rt_model = half_target;
    }

    auto prepared_crop {model_spr->PrepareFrameCrop(render_frame_size, bounds)};

    // Copy render; the frame's edge texels also fill the padding of the place
    int32_t l {iround<int32_t>(prepared_crop.AtlasRect.x * numeric_cast<float32_t>(prepared_crop.Atlas->GetSize().width))};
    int32_t t {iround<int32_t>(prepared_crop.AtlasRect.y * numeric_cast<float32_t>(prepared_crop.Atlas->GetSize().height))};
    int32_t w {iround<int32_t>(prepared_crop.AtlasRect.width * numeric_cast<float32_t>(prepared_crop.Atlas->GetSize().width))};
    int32_t h {iround<int32_t>(prepared_crop.AtlasRect.height * numeric_cast<float32_t>(prepared_crop.Atlas->GetSize().height))};
    float32_t frame_scale {numeric_cast<float32_t>(samples)};
    frect32 region_from {
        numeric_cast<float32_t>(prepared_crop.CropRect.x) * frame_scale,
        numeric_cast<float32_t>(prepared_crop.CropRect.y) * frame_scale,
        numeric_cast<float32_t>(prepared_crop.CropRect.width) * frame_scale,
        numeric_cast<float32_t>(prepared_crop.CropRect.height) * frame_scale,
    };

    _sprMngr->GetRtMngr().PushRenderTarget(prepared_crop.Atlas->GetRenderTarget());
    auto pop_atlas_rt_on_fail {scope_fail([this]() noexcept { safe_call([this] { _sprMngr->GetRtMngr().PopRenderTarget(); }); })};
    _sprMngr->DrawRenderTargetCopies(rt_model, MakeAtlasPlaceCopies({l, t}, {w, h}, region_from));
    _sprMngr->GetRtMngr().PopRenderTarget();
    pop_atlas_rt_on_fail.release();

    model_spr->CommitFrameCrop(std::move(prepared_crop));
    model_spr->_requestedFrameSize.reset();
    request_redraw_on_fail.release();
}

FO_END_NAMESPACE

#endif
