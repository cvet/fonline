// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "EffectManager.h"
#include "Geometry.h"
#include "MapSprite.h"
#include "RenderTarget.h"
#include "Settings.h"
#include "TextureAtlas.h"
#include "VisualParticles.h"
#include "WorkScheduler.h"

FO_BEGIN_NAMESPACE

namespace Color
{
    static constexpr auto Neutral {ucolor {128, 128, 128}};
    static constexpr auto TextWhite {ucolor {255, 255, 255}};
}

class IAppWindow;
class IAppRender;
class IAppInput;
class SpriteManager;
class AtlasSprite;

// Selects one of the two simultaneous transparency-egg masks supported by sprite rendering
///@ ExportEnum
enum class TransparentEggSlot : uint8_t
{
    Primary = 0, // First transparency-egg mask evaluated for map sprites
    Secondary = 1, // Second independent transparency-egg mask evaluated for map sprites
};

// Which of the sprites standing in front of an egg's hex the egg cuts
///@ ExportEnum
enum class TransparentEggTarget : uint8_t
{
    AnyOccluder = 0, // Cut every sprite whose egg appearance places it before the egg
    Structure = 1, // Cut walls and roofs only, leaving foreground props drawn
};

// Whether an egg of this target standing on egg_hex fades a sprite standing on hex
auto IsCutByTransparentEgg(TransparentEggTarget target, mpos egg_hex, EggAppearenceType appearence, bool egg_structure, mpos hex) -> bool;

class Sprite : public enable_shared_from_this<Sprite>
{
public:
    explicit Sprite(ptr<SpriteManager> spr_mngr, isize32 size, ipos32 offset);
    Sprite(const Sprite&) = delete;
    Sprite(Sprite&&) noexcept = default;
    auto operator=(const Sprite&) = delete;
    auto operator=(Sprite&&) noexcept -> Sprite& = delete;
    virtual ~Sprite() = default;

    [[nodiscard]] auto GetSize() const noexcept -> isize32 { return _size; }
    [[nodiscard]] auto GetOffset() const noexcept -> ipos32 { return _offset; }
    [[nodiscard]] auto GetDrawEffect() const noexcept -> nptr<RenderEffect> { return _drawEffect; }
    [[nodiscard]] auto GetDrawEffectOr(ptr<RenderEffect> default_effect) const noexcept -> ptr<RenderEffect>;
    [[nodiscard]] virtual auto IsHitTest(ipos32 pos) const -> bool;
    [[nodiscard]] virtual auto GetBatchTexture() const -> nptr<const RenderTexture> { return nullptr; }
    [[nodiscard]] virtual auto GetViewSize() const -> optional<irect32> { return std::nullopt; }
    [[nodiscard]] virtual auto IsDirectDraw() const -> bool { return false; }
    [[nodiscard]] virtual auto IsCopyable() const -> bool { return false; }
    [[nodiscard]] virtual auto IsPlaying() const -> bool { return false; }
    [[nodiscard]] virtual auto GetPhase() const -> float32_t { return 0.0f; }

    void SetOffset(ipos32 offset) noexcept { _offset = offset; }
    void SetDrawEffect(nptr<RenderEffect> effect) const noexcept { _drawEffect = effect; }
    virtual auto MakeCopy() const -> shared_ptr<Sprite> { throw InvalidCallException(FO_LINE_STR); }
    virtual auto FillData(ptr<RenderDrawBuffer> dbuf, const frect32& pos, const tuple<ucolor, ucolor>& colors) const -> size_t = 0;
    virtual void Prewarm() { }
    virtual void SetPhase(float32_t normalized_phase) { ignore_unused(normalized_phase); }
    virtual void SetDirection(mdir dir) { ignore_unused(dir); }
    // Playback rate multiplier for the current and later clips: 1 keeps the authored timing, 0 holds the pose
    virtual void SetSpeed(float32_t speed) { ignore_unused(speed); }
    // Share of the clip pose over the rest pose in 0..1, for sprites with a skeletal rest pose
    virtual void SetWeight(float32_t weight) { ignore_unused(weight); }
    virtual void PlayDefault() { Play({}, true, false); }
    virtual void Play(hstring anim_name, bool looped, bool reversed) { ignore_unused(anim_name, looped, reversed); }
    virtual void Stop() { }
    virtual auto PrepareUpdate() -> bool { return false; }
    virtual void RunPreparedUpdate() { }
    virtual auto Update() -> bool { return false; }
    virtual void DrawInScene(fpos32 scene_pos, float32_t depth) const { ignore_unused(scene_pos, depth); }

protected:
    void StartUpdate();

    ptr<SpriteManager> _sprMngr;
    isize32 _size {};
    ipos32 _offset {};
    mutable nptr<RenderEffect> _drawEffect {};
};

struct PrimitivePoint
{
    ipos32 PointPos {};
    ucolor PointColor {};
    nptr<const ipos32> PointOffset {};
    nptr<const ucolor> PPointColor {};
    fpos32 TexUV {}; // Custom data for shader
    fpos32 EggData {}; // Custom data for shader
    float32_t PointPosZ {}; // Free-form per-vertex scalar forwarded to Vertex2D::PosZ → shader InPosition.z
};
static_assert(std::is_standard_layout_v<PrimitivePoint>);

struct DipData
{
    nptr<const RenderTexture> MainTexture {};
    nptr<RenderEffect> SourceEffect {};
    size_t IndicesCount {};
};

// A direct-to-scene sprite (e.g. particle system) deferred to a single pass after the sprite batch, so its
// own shader does not split the batch. Occlusion stays correct via the shared scene depth buffer
struct DirectDrawSprite
{
    nptr<const Sprite> Spr {};
    fpos32 ScenePos {};
    float32_t Depth {};
};

// The inputs every sprite of one map list draw shares
struct MapSpriteDrawContext
{
    irect32 DrawArea {};
    int32_t DepthOriginY {};
    bool UseEgg {};
    ucolor Color {};
};

// The geometry of one consecutive run of a map list, built apart so a worker can own it and appended in list order
struct MapSpriteSpan
{
    unique_ptr<RenderDrawBuffer> DrawBuf;
    vector<DipData> DipQueue {};
    vector<DirectDrawSprite> DirectDrawSprites {};
    size_t ReachedIndex {};
};

class SpriteManager final
{
    friend class FontManager;
    friend class Sprite;

public:
    static constexpr size_t EGG_SLOT_COUNT {2};

    SpriteManager() = delete;
    SpriteManager(ptr<RenderSettings> settings, ptr<IAppWindow> window, ptr<GameTimer> game_time, ptr<EffectManager> effect_mngr, ptr<hash_resolver> hashes, nptr<WorkScheduler> work_scheduler);
    SpriteManager(const SpriteManager&) = delete;
    SpriteManager(SpriteManager&&) noexcept = delete;
    auto operator=(const SpriteManager&) = delete;
    auto operator=(SpriteManager&&) noexcept = delete;
    ~SpriteManager() = default;

    [[nodiscard]] auto ToHashedString(string_view str) -> hstring { return _hashResolver->to_hashed_string(str); }
    [[nodiscard]] auto GetRtMngr() const noexcept -> const RenderTargetManager& { return _rtMngr; }
    [[nodiscard]] auto GetRtMngr() noexcept -> RenderTargetManager& { return _rtMngr; }
    [[nodiscard]] auto GetMainRenderTarget() noexcept -> nptr<RenderTarget> { return _rtMain; }
    [[nodiscard]] auto GetMainRenderTarget() const noexcept -> nptr<const RenderTarget> { return _rtMain; }
    [[nodiscard]] auto GetAtlasMngr() noexcept -> ptr<TextureAtlasManager> { return &_atlasMngr; }
    [[nodiscard]] auto GetEffectMngr() noexcept -> ptr<EffectManager> { return _effectMngr; }
    [[nodiscard]] auto GetTimer() const noexcept -> const GameTimer& { return *_gameTimer; }
    [[nodiscard]] auto GetWindow() noexcept -> ptr<IAppWindow> { return _window; }
    [[nodiscard]] auto GetWorkScheduler() const noexcept -> nptr<WorkScheduler> { return _workScheduler; }
    [[nodiscard]] auto GetRender() noexcept -> IAppRender& { return *_render; }
    [[nodiscard]] auto GetRender() const noexcept -> const IAppRender& { return *_render; }
    [[nodiscard]] auto GetInput() noexcept -> ptr<IAppInput> { return _input; }
    [[nodiscard]] auto GetWindowSize() const -> isize32;
    [[nodiscard]] auto GetScreenSize() const -> isize32;
    [[nodiscard]] auto IsFullscreen() const -> bool;
    [[nodiscard]] auto IsAlwaysOnTop() const noexcept -> bool { return _alwaysOnTop; }
    [[nodiscard]] auto IsDrawWireframe() const noexcept -> bool { return _drawWireframe; }
    [[nodiscard]] auto IsWindowFocused() const -> bool;
    [[nodiscard]] auto GetHitThreshold() const -> int32_t { return _settings->Render.SpriteHitValue; }
    [[nodiscard]] auto CheckHitTest(int32_t value) const -> bool { return value > GetHitThreshold(); }
    [[nodiscard]] auto SpriteHitTest(ptr<const Sprite> spr, ipos32 pos) const -> bool;
    [[nodiscard]] auto IsEggTransp(ipos32 pos, ptr<const MapSprite> mspr) const -> bool;
    [[nodiscard]] auto GetMapSpriteDrawRect(ptr<const MapSprite> mspr, irect32 draw_area) const -> optional<irect32>;
    [[nodiscard]] auto GetMapSpritePointAnchor(ptr<const MapSprite> mspr, ipos32 local_point) const -> optional<pair<ipos32, float32_t>>;
    [[nodiscard]] auto GetOnBeginScene() noexcept -> ptr<EventObserver<>> { return &_onBeginScene; }

    auto AcquireSceneBackground() -> nptr<const RenderTexture>;
    auto Random(int32_t min_value, int32_t max_value) -> int32_t;

    void SetWindowSize(isize32 size);
    void SetScreenSize(isize32 size);
    void ToggleFullscreen();
    void SetMousePosition(ipos32 pos);
    void MinimizeWindow();
    void BlinkWindow();
    void SetAlwaysOnTop(bool enable);
    void SetDrawWireframe(bool enable) noexcept { _drawWireframe = enable; }

    void UnsubscribeWindowEvents() noexcept;

    void PushScissor(irect32 rect);
    void PopScissor();

    void PrepareSquare(vector<PrimitivePoint>& points, irect32 r, ucolor color) const;
    void PrepareSquare(vector<PrimitivePoint>& points, fpos32 lt, fpos32 rt, fpos32 lb, fpos32 rb, ucolor color) const;

    void BeginScene();
    void EndScene();
    void AbortScene() noexcept; // Must be called if an exception escapes between BeginScene and EndScene, or the sprite manager state stays corrupt

    void DrawSprite(ptr<const Sprite> spr, ipos32 pos, ucolor color);
    void DrawSpriteSize(ptr<const Sprite> spr, ipos32 pos, isize32 size, bool fit, bool center, ucolor color);
    void DrawSpriteSizeExt(ptr<const Sprite> spr, fpos32 pos, fsize32 size, bool fit, bool center, bool stretch, ucolor color);
    void DrawSpriteSizeUnblended(ptr<const Sprite> spr, ipos32 pos, isize32 size, ucolor color);
    auto DrawSpriteRegion(ptr<const Sprite> spr, fpos32 uv0, fpos32 uv1, fpos32 pos, fsize32 size, ucolor color) -> bool;
    void DrawSpritePattern(ptr<const Sprite> spr, ipos32 pos, isize32 size, isize32 spr_size, ucolor color);
    void DrawSprites(MapSpriteList& mspr_list, irect32 draw_area, int32_t depth_origin_y, bool use_egg, DrawOrderType draw_oder_from, DrawOrderType draw_oder_to, ucolor color, ptr<RenderEffect> default_effect);
    void DrawSpriteWithEffect(ptr<const Sprite> spr, ipos32 pos, ucolor color, ptr<RenderEffect> effect, int32_t padding);
    void DrawPoints(const_span<PrimitivePoint> points, RenderPrimitiveType prim, nptr<const irect32> draw_area = nullptr, nptr<RenderEffect> custom_effect = nullptr);
    void DrawTexture(ptr<const RenderTexture> tex, bool alpha_blend, nptr<const frect32> region_from = nullptr, nptr<const irect32> region_to = nullptr, nptr<RenderEffect> custom_effect = nullptr);
    void DrawTextureCopies(ptr<const RenderTexture> tex, bool alpha_blend, const_span<const TextureCopy> copies, nptr<RenderEffect> custom_effect = nullptr);
    void DrawRenderTarget(ptr<RenderTarget> rt, bool alpha_blend, nptr<const frect32> region_from = nullptr, nptr<const irect32> region_to = nullptr);
    void DrawRenderTargetCopies(ptr<RenderTarget> rt, const_span<const TextureCopy> copies);
    void Flush();

    void SetEgg(TransparentEggSlot slot, mpos hex, fpos32 center, fsize32 radius, TransparentEggTarget target);
    void InvalidateEgg(TransparentEggSlot slot);
    void InvalidateEgg();

private:
    struct EggSlot
    {
        bool Valid {};
        mpos Hex {};
        fpos32 Center {};
        fsize32 Radius {};
        TransparentEggTarget Target {};
        fpos32 DrawOffset {};
    };

    auto ApplyColorBrightness(ucolor color) const -> ucolor;
    auto CheckEggAppearence(TransparentEggSlot slot, ptr<const MapSprite> mspr) const -> bool;
    auto MakeAspectFitRect(isize32 source_size, isize32 target_size) const -> irect32;

    void UpdateSprites();
    auto TryUpdateParticleCpuSpan(size_t begin) -> size_t;
    void PrepareSpriteCpuUpdates();
    auto AppendMapSprite(ptr<const MapSprite> mspr, const MapSpriteDrawContext& context, ptr<RenderEffect> default_effect, ptr<RenderDrawBuffer> dbuf, vector<DipData>& dip_queue, vector<DirectDrawSprite>& direct_draw_sprites) const -> size_t;
    void AppendMapSprites(const_span<unique_ptr<MapSprite>> sprites, const MapSpriteDrawContext& context, ptr<RenderEffect> default_effect);
    void AppendMapSpritesInSpans(const_span<unique_ptr<MapSprite>> sprites, const MapSpriteDrawContext& context, ptr<RenderEffect> default_effect, size_t span_count);
    void AppendMapSpriteSpan(const MapSpriteSpan& span);
    void FlushBatch();
    void RefreshScissor();
    void EnableScissor();
    void DisableScissor();
    void QueueSpriteWireframe(size_t start_index, size_t index_count);
    void DrawSpriteWireframe();

    ptr<RenderSettings> _settings;
    ptr<IAppWindow> _window;
    ptr<GameTimer> _gameTimer;
    RenderTargetManager _rtMngr;
    TextureAtlasManager _atlasMngr;
    ptr<IAppRender> _render;
    ptr<IAppInput> _input;
    ptr<EffectManager> _effectMngr;
    ptr<hash_resolver> _hashResolver;
    nptr<WorkScheduler> _workScheduler;
    random_generator _randomGenerator {};
    unordered_map<ptr<const Sprite>, weak_ptr<Sprite>> _updateSprites {};
    // Rebuilt every BeginScene and kept alive for the whole update, so a sprite that Update starts updating cannot
    // rehash the set being walked, and so the prepared CPU work has a stable index space for a batch
    vector<shared_ptr<Sprite>> _liveUpdateSprites {};
    vector<ptr<Sprite>> _preparedUpdateSprites {};

    nptr<RenderTarget> _rtMain {};
    nptr<RenderTarget> _rtSceneBackground {};
    bool _alwaysOnTop {};
    bool _drawWireframe {};
    bool _sceneBackgroundValid {};

    vector<DipData> _dipQueue {};
    vector<DirectDrawSprite> _directDrawSprites {};
    vector<MapSpriteSpan> _mapSpriteSpans {};
    vector<Vertex2D> _spriteWireframeVertices {};
    unique_ptr<RenderDrawBuffer> _spritesDrawBuf;
    unique_ptr<RenderDrawBuffer> _primitiveDrawBuf;
    unique_ptr<RenderDrawBuffer> _flushDrawBuf;
    unique_ptr<RenderDrawBuffer> _spriteEffectDrawBuf;
    size_t _flushVertCount {};

    vector<irect32> _scissorStack {};
    irect32 _scissorRect {};

    EggSlot _eggSlots[EGG_SLOT_COUNT] {};

    ipos32 _windowSizeDiff {};
    optional<isize32> _pendingWindowedSize {};

    EventObserver<> _onBeginScene {};
    EventUnsubscriber _eventUnsubscriber {};
};

FO_END_NAMESPACE
