// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_ENABLE_3D

#include "DefaultSprites.h"
#include "ModelSpriteLayout.h"
#include "ResourceDefaults.h"
#include "ResourceManager.h"
#include "SpriteManager.h"

FO_BEGIN_NAMESPACE

class EngineMetadata;
class ModelInstance;
class ModelManager;
class ModelSpriteFactory;

class ModelSpriteHitMask final
{
public:
    [[nodiscard]] auto IsHitTest(ipos32 pos) const -> bool;

    void Refresh(ptr<const RenderTexture> texture, ipos32 pos, isize32 size, const function<bool(int32_t)>& check_hit, nanotime now);
    void RequestRefresh() noexcept { _refreshRequested = true; }
    void MarkStale() noexcept { _stale = true; }

private:
    vector<bool> _mask {};
    isize32 _maskSize {};
    unique_nptr<RenderTextureReadback> _readback {};
    isize32 _readbackSize {};
    bool _stale {true};
    bool _refreshRequested {true};
    nanotime _nextRefreshTime {};
};

class ModelSprite final : public AtlasSprite
{
    friend class ModelSpriteFactory;

public:
    explicit ModelSprite(ptr<SpriteManager> spr_mngr, ptr<ModelSpriteFactory> factory, unique_ptr<ModelInstance> model, AtlasType atlas_type);
    ModelSprite(const ModelSprite&) = delete;
    ModelSprite(ModelSprite&&) noexcept = default;
    auto operator=(const ModelSprite&) = delete;
    auto operator=(ModelSprite&&) noexcept -> ModelSprite& = delete;
    ~ModelSprite() override;

    [[nodiscard]] auto IsHitTest(ipos32 pos) const -> bool override;
    [[nodiscard]] auto GetViewSize() const -> optional<irect32> override;
    [[nodiscard]] auto IsCopyable() const -> bool override { return false; }
    [[nodiscard]] auto IsDirectDraw() const -> bool override;
    [[nodiscard]] auto IsRegionDrawable() const -> bool override { return false; }
    [[nodiscard]] auto GetCropColors(const tuple<ucolor, ucolor>& colors) const -> tuple<ucolor, ucolor>;
    [[nodiscard]] auto GetModel() -> ptr<ModelInstance>;
    [[nodiscard]] auto IsPlaying() const -> bool override;

    [[nodiscard]] auto PrepareGeometry(const frect32& pos, const tuple<ucolor, ucolor>& colors) const -> optional<PreparedSpriteGeometry> override;

    auto FillData(ptr<RenderDrawBuffer> dbuf, const frect32& pos, const tuple<ucolor, ucolor>& colors) const -> size_t override;
    void Prewarm() override;
    void SetDirection(mdir dir) override;
    void Play(hstring anim_name, bool looped, bool reversed) override;
    void Stop() override;
    auto PrepareUpdate() -> bool override;
    void RunPreparedUpdate() override;
    auto Update() -> bool override;
    void SetSize(isize32 size);
    void DrawToAtlas();
    void DrawInScene(fpos32 scene_pos, float32_t depth) const override;

private:
    struct PreparedFrameCrop
    {
        isize32 FrameSize {};
        irect32 CropRect {};
        isize32 Size {};
        ipos32 Offset {};
        nptr<TextureAtlas> Atlas {};
        frect32 AtlasRect {};
        unique_del_nptr<TextureAtlasLayout::Allocation> AtlasAllocation {};
        bool ReuseAtlasAllocation {};
        bool BoundedCropEstablished {};
        optional<ModelSpriteBoundsEnvelopeId> CropEnvelopeId {};
    };

    void RefreshHitMask() const;
    void SetupFrame(isize32 frame_size);
    auto PrepareFrameCrop(isize32 frame_size, optional<ModelSpriteBounds> bounds) -> PreparedFrameCrop;
    void CommitFrameCrop(PreparedFrameCrop&& prepared_crop);
    void ApplyFrameCrop(isize32 frame_size, optional<ModelSpriteBounds> bounds);

    ptr<ModelSpriteFactory> _factory;
    mutable unique_ptr<ModelInstance> _model;
    AtlasType _atlasType {};
    isize32 _frameSize {};
    irect32 _cropRect {};
    optional<isize32> _requestedFrameSize {};
    bool _frameUpdatePrepared {};
    bool _frameAtlasDrawPending {};
    bool _frameCpuPosePrepared {};
    isize32 _preparedRenderFrameSize {};
    bool _boundedCropEstablished {};
    optional<ModelSpriteBoundsEnvelopeId> _cropEnvelopeId {};

    // Picking reads the completed mask and requests a refresh; render updates own the readback
    mutable ModelSpriteHitMask _hitMask {};
};

class ModelSpriteFactory : public SpriteFactory
{
    friend class ModelSprite;

public:
    ModelSpriteFactory(ptr<SpriteManager> spr_mngr, ptr<ResourceManager> res_mngr, ptr<RenderSettings> settings, ptr<const EngineMetadata> engine_metadata, ptr<EffectManager> effect_mngr, ptr<GameTimer> game_time, ptr<AnimationResolver> anim_name_resolver);
    ModelSpriteFactory(const ModelSpriteFactory&) = delete;
    ModelSpriteFactory(ModelSpriteFactory&&) noexcept = delete;
    auto operator=(const ModelSpriteFactory&) = delete;
    auto operator=(ModelSpriteFactory&&) noexcept -> ModelSpriteFactory& = delete;
    ~ModelSpriteFactory() override;

    [[nodiscard]] auto GetExtensions() const -> vector<string> override { return {ResourceExtensions::Fo3d, ResourceExtensions::Fbx, ResourceExtensions::Dae, ResourceExtensions::Obj}; }
    [[nodiscard]] auto GetModelMngr() -> ptr<ModelManager>;

    auto LoadSprite(hstring path, AtlasType atlas_type) -> shared_ptr<Sprite> override;
    void ClenupCache() override;

private:
    auto SettleModelFrame(ptr<ModelSprite> model_spr) -> isize32;
    // keep is a cached target the caller still reads, so making room for the new target never retires it
    auto AcquireIntermediateRenderTarget(isize32 size, nptr<const RenderTarget> keep = nullptr) -> ptr<RenderTarget>;
    void ReleaseIntermediateRenderTarget(ptr<RenderTarget> rt);
    auto RenderShadowMask(ptr<ModelInstance> model, isize32 mask_size) -> ptr<RenderTarget>;
    void DrawBlurredShadow(ptr<const RenderTexture> mask, float32_t blur);
    auto LoadTexture(hstring path) -> pair<nptr<RenderTexture>, frect32>;
    void DrawModelToAtlas(ptr<ModelSprite> model_spr);

    ptr<SpriteManager> _sprMngr;
    ptr<ResourceManager> _resMngr;
    ptr<RenderSettings> _settings;
    ptr<EffectManager> _effectMngr;
    unique_ptr<ModelManager> _modelMngr;
    unordered_map<hstring, shared_ptr<AtlasSprite>> _loadedMeshTextures {};
    vector<ptr<RenderTarget>> _rtIntermediate {};
};

FO_END_NAMESPACE

#endif
