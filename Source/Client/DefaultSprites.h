// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "Rendering.h"
#include "ResourceDefaults.h"
#include "ResourceManager.h"
#include "SpriteManager.h"
#include "SpriteResource.h"

FO_BEGIN_NAMESPACE

struct AtlasSpriteRegion
{
    frect32 DrawRect {};
    frect32 TextureRect {};
};

class AtlasSprite : public Sprite
{
public:
    explicit AtlasSprite(ptr<SpriteManager> spr_mngr, isize32 size, ipos32 offset, nptr<TextureAtlas> atlas, unique_del_nptr<TextureAtlasLayout::Allocation> atlas_allocation, frect32 atlas_rect, vector<bool>&& hit_data, optional<SpriteMeshData> mesh_data = std::nullopt);
    AtlasSprite(const AtlasSprite&) = delete;
    AtlasSprite(AtlasSprite&& other) noexcept;
    auto operator=(const AtlasSprite&) = delete;
    auto operator=(AtlasSprite&&) noexcept -> AtlasSprite& = delete;

    [[nodiscard]] auto IsHitTest(ipos32 pos) const -> bool override;
    [[nodiscard]] auto GetAtlas() const -> nptr<const TextureAtlas> { return _atlas; }
    [[nodiscard]] auto GetAtlas() -> nptr<TextureAtlas> { return _atlas; }
    [[nodiscard]] auto GetBatchTexture() const -> nptr<const RenderTexture> override;
    [[nodiscard]] auto IsCopyable() const -> bool override { return true; }
    [[nodiscard]] auto GetAtlasRect() const noexcept -> frect32 { return _atlasRect; }
    // A frame drawn straight into the scene has no atlas picture to cut into strips or ground bands
    [[nodiscard]] virtual auto IsRegionDrawable() const -> bool { return !IsDirectDraw(); }
    // Colors of the picture columns left and right under a light running from the first color at the left edge of
    // the lighting span to the second at its right edge; the span is the picture unless the sprite lights a wider frame
    [[nodiscard]] virtual auto GetSpanColors(int32_t left, int32_t right, const tuple<ucolor, ucolor>& colors) const -> tuple<ucolor, ucolor>;
    [[nodiscard]] auto ResolveRegion(fpos32 uv0, fpos32 uv1, const frect32& pos) const -> optional<AtlasSpriteRegion>;
    // Colors belong to the left and right edge of pos, so a region narrower than pos receives the interpolated pair
    [[nodiscard]] auto PrepareRegionGeometry(fpos32 uv0, fpos32 uv1, const frect32& pos, const tuple<ucolor, ucolor>& colors) const -> optional<PreparedSpriteGeometry>;

    [[nodiscard]] auto PrepareGeometry(const frect32& pos, const tuple<ucolor, ucolor>& colors) const -> optional<PreparedSpriteGeometry> override;
    // The atlas frame of a sprite, looking through a sprite sheet to its current frame
    static auto FindAtlasFrame(nptr<const Sprite> spr) -> nptr<const AtlasSprite>;
    // The atlas frame of a sprite when it can be cut into regions
    static auto FindRegionDrawable(nptr<const Sprite> spr) -> nptr<const AtlasSprite>;

    auto MakeCopy() const -> shared_ptr<Sprite> override;

    auto FillData(ptr<RenderDrawBuffer> dbuf, const frect32& pos, const tuple<ucolor, ucolor>& colors) const -> size_t override;
    auto FillRegionData(ptr<RenderDrawBuffer> dbuf, fpos32 uv0, fpos32 uv1, const frect32& pos, ucolor color) const -> size_t;
    auto FillRegionData(ptr<RenderDrawBuffer> dbuf, fpos32 uv0, fpos32 uv1, const frect32& pos, const tuple<ucolor, ucolor>& colors) const -> size_t;

private:
    [[nodiscard]] auto GetGeometry(const frect32& pos, const tuple<ucolor, ucolor>& colors) const -> PreparedSpriteGeometry;

protected:
    [[nodiscard]] auto PrepareAtlasGeometry(const frect32& pos, const tuple<ucolor, ucolor>& colors) const -> PreparedSpriteGeometry;
    // The same colors for a lighting span of span_width columns that starts at the picture column span_left
    static auto InterpolateSpanColors(int32_t left, int32_t right, int32_t span_left, int32_t span_width, const tuple<ucolor, ucolor>& colors) -> tuple<ucolor, ucolor>;

    nptr<TextureAtlas> _atlas {};
    frect32 _atlasRect {};
    vector<bool> _hitTestData {};
    shared_ptr<const SpriteMeshData> _meshData {};
    isize32 _meshFrameSize {};
    unique_del_nptr<TextureAtlasLayout::Allocation> _atlasAllocation {};
};

class SpriteSheet final : public Sprite
{
    friend class DefaultSpriteFactory;
    friend class ResourceManager;
    friend class CritterFramesCache;

public:
    explicit SpriteSheet(ptr<SpriteManager> spr_mngr, int32_t frames, timespan duration, int32_t dirs);
    explicit SpriteSheet(ptr<SpriteManager> spr_mngr, const vector<vector<timespan>>& timelines);
    SpriteSheet(const SpriteSheet&) = delete;
    SpriteSheet(SpriteSheet&&) noexcept = default;
    auto operator=(const SpriteSheet&) = delete;
    auto operator=(SpriteSheet&&) noexcept -> SpriteSheet& = delete;
    ~SpriteSheet() override = default;

    [[nodiscard]] auto IsHitTest(ipos32 pos) const -> bool override;
    [[nodiscard]] auto GetBatchTexture() const -> nptr<const RenderTexture> override;
    [[nodiscard]] auto IsCopyable() const -> bool override { return true; }

    [[nodiscard]] auto GetCurrentSprite() const -> ptr<const Sprite>;
    [[nodiscard]] auto GetCurrentSprite() -> ptr<Sprite>;
    [[nodiscard]] auto GetSprite(int32_t num_frm) const -> ptr<const Sprite>;
    [[nodiscard]] auto GetSprite(int32_t num_frm) -> ptr<Sprite>;
    [[nodiscard]] auto GetDirection(mdir dir) const -> nptr<const SpriteSheet>;
    [[nodiscard]] auto GetDirection(mdir dir) -> nptr<SpriteSheet>;
    [[nodiscard]] auto IsPlaying() const -> bool override { return _playing; }
    [[nodiscard]] auto GetPhase() const -> float32_t override;
    [[nodiscard]] auto GetDuration() const noexcept -> timespan { return GetCurrentDirection()->_duration; }
    [[nodiscard]] auto GetFramesCount() const noexcept -> int32_t { return GetCurrentDirection()->_framesCount; }
    [[nodiscard]] auto GetStateAnimation() const noexcept -> CritterStateAnim { return _stateAnim; }
    [[nodiscard]] auto GetActionAnimation() const noexcept -> CritterActionAnim { return _actionAnim; }
    [[nodiscard]] auto GetDirectionCount() const noexcept -> int32_t { return _dirCount; }
    [[nodiscard]] auto GetSpriteOffset(int32_t num_frm) const -> ipos32;
    [[nodiscard]] auto GetSpriteMotion() const noexcept -> const_span<ipos32> { return GetCurrentDirection()->_sprMotion; }
    [[nodiscard]] auto GetFrameDurations() const noexcept -> const_span<timespan> { return GetCurrentDirection()->_frameDurations; }
    [[nodiscard]] auto GetFrameIndexAtPhase(float64_t phase, bool reversed = false) const -> int32_t;

    [[nodiscard]] auto PrepareGeometry(const frect32& pos, const tuple<ucolor, ucolor>& colors) const -> optional<PreparedSpriteGeometry> override;
    auto MakeCopy() const -> shared_ptr<Sprite> override;

    auto FillData(ptr<RenderDrawBuffer> dbuf, const frect32& pos, const tuple<ucolor, ucolor>& colors) const -> size_t override;
    void SetFrame(int32_t index, shared_ptr<Sprite> sprite, ipos32 offset, ipos32 motion);
    void Prewarm() override;
    void SetPhase(float32_t normalized_phase) override;
    void SetDirection(mdir dir) override;
    void SetSpeed(float32_t speed) override;
    void Play(hstring anim_name, bool looped, bool reversed) override;
    void Stop() override;
    auto AdvanceTime(timespan elapsed) -> bool;
    auto Update() -> bool override;

private:
    void RefreshParameters();
    void SetFrameTimeline(vector<timespan> durations);
    auto GetCurrentDirection() const noexcept -> ptr<const SpriteSheet>;
    auto GetCurrentDirection() noexcept -> ptr<SpriteSheet>;

    vector<shared_ptr<Sprite>> _spr {};
    vector<ipos32> _sprOffset {};
    vector<ipos32> _sprMotion {};
    int32_t _framesCount {};
    timespan _duration {};
    vector<timespan> _frameDurations {};
    vector<timespan> _frameEnds {};
    float64_t _phase {};
    float64_t _speed {1.0};
    CritterStateAnim _stateAnim {};
    CritterActionAnim _actionAnim {};
    int32_t _dirCount {};
    shared_ptr<SpriteSheet> _dirs[GameSettings::MAP_DIR_COUNT] {};

    hdir _curDir {};
    int32_t _curIndex {};
    bool _playing {};
    bool _looped {};
    bool _reversed {};
    nanotime _startTick {};
};

class DefaultSpriteFactory : public SpriteFactory
{
public:
    explicit DefaultSpriteFactory(ptr<SpriteManager> spr_mngr, ptr<ResourceManager> res_mngr);
    DefaultSpriteFactory(const DefaultSpriteFactory&) = delete;
    DefaultSpriteFactory(DefaultSpriteFactory&&) noexcept = default;
    auto operator=(const DefaultSpriteFactory&) = delete;
    auto operator=(DefaultSpriteFactory&&) noexcept -> DefaultSpriteFactory& = delete;
    ~DefaultSpriteFactory() override = default;

    [[nodiscard]] auto GetExtensions() const -> vector<string> override
    {
        vector<string> extensions {ResourceExtensions::Fofrm};

#if FO_IMAGE_FRM
        extensions.emplace_back(ResourceExtensions::Frm);
        extensions.emplace_back(ResourceExtensions::Fr0);
#endif
#if FO_IMAGE_RIX
        extensions.emplace_back(ResourceExtensions::Rix);
#endif
#if FO_IMAGE_ART
        extensions.emplace_back(ResourceExtensions::Art);
#endif
#if FO_IMAGE_ZAR
        extensions.emplace_back(ResourceExtensions::Zar);
#endif
#if FO_IMAGE_TIL
        extensions.emplace_back(ResourceExtensions::Til);
#endif
#if FO_IMAGE_MOS
        extensions.emplace_back(ResourceExtensions::Mos);
#endif
#if FO_IMAGE_BAM
        extensions.emplace_back(ResourceExtensions::Bam);
#endif

        extensions.emplace_back(ResourceExtensions::Png);
        extensions.emplace_back(ResourceExtensions::Tga);

        return extensions;
    }

    auto LoadSprite(hstring path, AtlasType atlas_type) -> shared_ptr<Sprite> override;
    auto LoadSpriteDirection(hstring path, AtlasType atlas_type, int32_t direction) -> shared_ptr<Sprite>;
    auto LoadSpriteAsQuad(hstring path, AtlasType atlas_type) -> shared_ptr<AtlasSprite>;
    static auto CreateDummySprite(ptr<SpriteManager> spr_mngr, AtlasType atlas_type) -> shared_ptr<AtlasSprite>;
    auto CreateQuadSprite(AtlasType atlas_type, isize32 size, const_span<ucolor> pixels) -> shared_ptr<AtlasSprite>;

private:
    auto PublishSprite(hstring path, AtlasType atlas_type, SpriteResourceData resource) -> shared_ptr<Sprite>;
    auto PublishQuad(hstring path, AtlasType atlas_type, SpriteResourceData resource) -> shared_ptr<AtlasSprite>;
    auto FillAtlas(AtlasType atlas_type, isize32 size, ipos32 offset, nptr<const ucolor> pixels, optional<SpriteMeshData> mesh_data) -> shared_ptr<AtlasSprite>;
    auto LoadResourceEffect(hstring path, string_view effect_path) -> nptr<RenderEffect>;

    ptr<SpriteManager> _sprMngr;
    ptr<ResourceManager> _resMngr;
    vector<ucolor> _borderBuf {};
};

FO_END_NAMESPACE
