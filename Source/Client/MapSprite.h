// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "Geometry.h"

FO_BEGIN_NAMESPACE

constexpr auto SPRITES_POOL_GROW_SIZE {2000};
// Displaced sprites are merged back while at most one sprite in this many is displaced, otherwise the whole list is sorted
constexpr auto SPRITES_MERGE_DIVIDER {4};

class RenderEffect;
class Sprite;
class ItemHexView;
class ItemProperties;
class MapSpriteList;

// Ordered map-render layers spanning flat sprites, lighting, normal objects, particles, and roofs
///@ ExportEnum
enum class DrawOrderType : uint8_t
{
    // Flat sprites pre-light
    Tile = 0, // Base flat tile layer rendered before map lighting
    Tile1 = 1, // First additional flat tile layer rendered before map lighting
    Tile2 = 2, // Second additional flat tile layer rendered before map lighting
    Tile3 = 3, // Third additional flat tile layer rendered before map lighting
    Tile4 = 4, // Fourth additional flat tile layer rendered before map lighting
    FlatItemPreLight = 6, // Flat item layer rendered before map lighting
    HexGrid = 8, // Hex-grid overlay layer rendered before lighting primitives
    // Light primitives
    PreLight = 9, // Primitive layer rendered immediately before map light accumulation
    Light = 10, // Map light accumulation layer
    AfterLight = 11, // Primitive layer rendered immediately after map light accumulation
    // Flat sprites post-light
    FlatCritter = 13, // Flat critter layer rendered after lighting
    FlatItemAfterLight = 16, // Flat item layer rendered after map lighting
    FlatEnd = 18, // Upper ordering boundary for flat post-light sprites
    // Normal sprites
    NormalBegin = 19, // Lower ordering boundary for depth-sorted normal sprites
    GroundCritter = 20, // Ground-row band of a flattened critter, drawn before the standing sprites of its row
    GroundItem = 21, // Ground-row band of a flattened dynamic item, drawn after the ground critters of its row
    Item = 22, // Depth-sorted normal item layer
    Critter = 25, // Depth-sorted critter layer
    Particles = 28, // Depth-sorted map-particle layer
    NormalEnd = 31, // Upper ordering boundary for depth-sorted normal sprites
    // Roof sprites
    Roof = 33, // Base roof-sprite layer
    Roof1 = 34, // First additional roof-sprite layer
    Roof2 = 35, // Second additional roof-sprite layer
    Roof3 = 36, // Third additional roof-sprite layer
    Roof4 = 37, // Fourth additional roof-sprite layer
    RoofParticles = 38, // Particle layer rendered with roof sprites
    // Count: 40
    Last = 39, // Highest valid draw-order marker reserved by the map-sprite sorter
};

// Conditions under which a map sprite participates in the transparency-egg cutout around the player
///@ ExportEnum
enum class EggAppearenceType : uint8_t
{
    None, // Never applies a transparency-egg mask to this sprite
    Always, // Applies a valid transparency-egg mask regardless of relative map hex
    ByX, // Applies the mask when the sprite hex X is at or beyond the egg hex X
    ByY, // Applies the mask when the sprite hex Y is at or beyond the egg hex Y
    ByXAndY, // Applies the mask when either adjusted X or Y is at or beyond the corresponding egg coordinate
    ByXOrY, // Applies the mask only when both adjusted X and Y are at or beyond the corresponding egg coordinates
};

class MapSprite final
{
    friend class MapSpriteList;

public:
    MapSprite() noexcept = default;
    MapSprite(const MapSprite&) = delete;
    MapSprite(MapSprite&&) noexcept = delete;
    auto operator=(const MapSprite&) = delete;
    auto operator=(MapSprite&&) noexcept = delete;
    ~MapSprite();

    [[nodiscard]] auto IsValid() const noexcept -> bool { return !!_owner; }
    [[nodiscard]] auto GetDrawOrder() const noexcept -> DrawOrderType { return _drawOrder; }
    [[nodiscard]] auto GetSortValue() const noexcept -> uint32_t { return _index; }
    [[nodiscard]] auto GetDrawRect() const noexcept -> irect32;
    [[nodiscard]] auto GetDrawRootPos() const noexcept -> ipos32;
    [[nodiscard]] auto GetMapRootOffset() const noexcept -> ipos32;
    [[nodiscard]] auto GetMapRootProjection() const -> vec3;
    [[nodiscard]] auto GetSpriteRootOffset() const noexcept -> ipos32;
    [[nodiscard]] auto GetViewRect() const noexcept -> irect32;
    [[nodiscard]] auto IsHidden() const noexcept -> bool { return _hidden; }
    [[nodiscard]] auto GetSprite() const noexcept -> nptr<const Sprite> { return _pSpr ? *_pSpr : _spr; }
    [[nodiscard]] auto GetHex() const noexcept -> mpos { return _hex; }
    [[nodiscard]] auto GetHexOffset() const noexcept -> ipos32 { return _hexOffset; }
    [[nodiscard]] auto GetPHexOffset() const noexcept -> nptr<const ipos32> { return _pHexOffset; }
    [[nodiscard]] auto GetPSprOffset() const noexcept -> nptr<const ipos32> { return _pSprOffset; }
    [[nodiscard]] auto GetRootOffset() const noexcept -> ipos32 { return _pRootOffset ? *_pRootOffset : ipos32 {}; }
    [[nodiscard]] auto GetAlpha() const noexcept -> nptr<const uint8_t> { return _alpha; }
    [[nodiscard]] auto GetLight() const noexcept -> nptr<const ucolor> { return _light; }
    [[nodiscard]] auto GetLightRight() const noexcept -> nptr<const ucolor> { return _lightRight; }
    [[nodiscard]] auto GetLightLeft() const noexcept -> nptr<const ucolor> { return _lightLeft; }
    // Light of the hexes of the sprite row, from the column GetLightRowFirst() on; column 0 is the sprite hex
    [[nodiscard]] auto GetLightRow() const noexcept -> const_span<ptr<const ucolor>> { return _lightRow; }
    [[nodiscard]] auto GetLightRowFirst() const noexcept -> int32_t { return _lightRowFirst; }
    [[nodiscard]] auto GetGroundCenterX() const noexcept -> int32_t { return _hexOffset.x + _pHexOffset->x; }
    [[nodiscard]] auto GetEggAppearence() const noexcept -> EggAppearenceType { return _eggAppearence; }
    [[nodiscard]] auto IsEggStructure() const noexcept -> bool { return _eggStructure; }
    [[nodiscard]] auto GetColor() const noexcept -> ucolor { return _color; }
    [[nodiscard]] auto GetElevation() const noexcept -> int16_t { return _elevation; }
    [[nodiscard]] auto GetDepthOffset() const noexcept -> float32_t { return _depthOffset; }
    [[nodiscard]] auto GetDrawEffect() const noexcept -> nptr<RenderEffect> { return _drawEffect ? *_drawEffect : nullptr; }
    [[nodiscard]] auto GetDrawEffectOverride() const noexcept -> nptr<RenderEffect> { return _drawEffectOverride ? *_drawEffectOverride : nullptr; }
    [[nodiscard]] auto GetAngle() const noexcept -> int16_t { return _angle; }
    [[nodiscard]] auto GetMapProjected() const noexcept -> bool { return _mapProjected; }
    [[nodiscard]] auto IsLitParticle() const noexcept -> bool { return _litParticle; }
    [[nodiscard]] auto GetItemOwner() const noexcept -> nptr<ItemHexView> { return _itemOwner; }
    [[nodiscard]] auto IsItemHitTestWhenHidden() const noexcept -> bool { return _itemHitTestWhenHidden; }
    [[nodiscard]] auto GetClipX() const noexcept -> optional<pair<int32_t, int32_t>> { return _clipX; }
    [[nodiscard]] auto GetStripLightLeftHex() const noexcept -> optional<mpos> { return _stripLightLeftHex; }
    [[nodiscard]] auto GetStripLightRightHex() const noexcept -> optional<mpos> { return _stripLightRightHex; }
    [[nodiscard]] auto GetClipMapX() const noexcept -> optional<pair<int32_t, int32_t>>;
    [[nodiscard]] auto IsClipXOrigin() const noexcept -> bool;
    [[nodiscard]] auto IsBodyStrip() const noexcept -> bool { return _bodyStrip; }
    [[nodiscard]] auto GetClipY() const noexcept -> optional<pair<int32_t, int32_t>> { return _clipY; }
    [[nodiscard]] auto GetClipMapY() const noexcept -> optional<pair<int32_t, int32_t>>;
    [[nodiscard]] auto IsClipYOrigin() const noexcept -> bool;
    [[nodiscard]] auto GetGroundBandShifts(msize map_size) const -> pair<int32_t, int32_t>;

    void Invalidate() noexcept;
    void SetEggAppearence(EggAppearenceType egg_appearence) noexcept;
    void SetEggStructure(bool egg_structure) noexcept;
    void SetColor(ucolor color) noexcept;
    void SetAlpha(nptr<const uint8_t> alpha) noexcept;
    void SetFixedAlpha(uint8_t alpha) noexcept;
    void SetLight(nptr<const ucolor> light, nptr<const ucolor> light_right, nptr<const ucolor> light_left) noexcept;
    void SetLightRow(vector<ptr<const ucolor>> light_row, int32_t first_column) noexcept;
    void SetHidden(bool hidden) noexcept;
    void SetElevation(int16_t elevation) noexcept;
    void SetDepthOffset(float32_t depth_offset) noexcept;
    void SetAngle(int16_t angle) noexcept;
    void SetMapProjected(bool map_projected) noexcept;
    void SetLitParticle(bool lit_particle) noexcept;
    void SetItemOwner(nptr<ItemHexView> item, bool hit_test_when_hidden) noexcept;
    void SetSpriteOffsetOverride(nptr<const optional<ipos32>> spr_offset_override) noexcept;
    void SetClipX(int32_t left, int32_t right, optional<mpos> light_left = {}, optional<mpos> light_right = {}) noexcept;
    void ResetClipX() noexcept;
    void SetBodyStrip(int32_t left, int32_t right, mpos sort_hex);
    void SetGroundBand(int32_t row_shift, int32_t first_shift, int32_t last_shift, int32_t sort_shift);
    void SetDrawEffectOverride(nptr<RenderEffect*> effect_override) noexcept;
    void CreateExtraChain(ptr<MapSprite*> mspr);
    void AddToExtraChain(ptr<MapSprite> mspr);

private:
    auto GetGroundCenterY() const noexcept -> int32_t;

    void Reset() noexcept;

    nptr<MapSpriteList> _owner {};
    uint64_t _drawOrderPos {};
    uint32_t _globalPos {};
    uint32_t _index {};
    // Stands out of the sorted order until the owner list sorts again
    bool _displaced {};
    DrawOrderType _drawOrder {};
    bool _hidden {};
    nptr<bool> _validCallback {};
    nptr<const Sprite> _spr {};
    nptr<const Sprite*> _pSpr {};
    mpos _hex {};
    ipos32 _hexOffset {};
    nptr<const ipos32> _pHexOffset {};
    nptr<const ipos32> _pSprOffset {};
    // Static bottom-center-to-logical-root offset kept separate from the bitmap-positioning _pSprOffset.
    // Null for sprites without a logical-root adjustment
    nptr<const ipos32> _pRootOffset {};
    // Borrowed HexView-owned frame offset override; absent falls back to the sprite's own offset
    nptr<const optional<ipos32>> _pSprOffsetOverride {};
    // Horizontal draw and hit range [left, right) in map pixels from the hex center, or from the sprite root for a body
    // strip; absent draws the whole sprite
    optional<pair<int32_t, int32_t>> _clipX {};
    optional<mpos> _stripLightLeftHex {};
    optional<mpos> _stripLightRightHex {};
    bool _bodyStrip {};
    // Vertical draw and hit range [top, bottom) in map pixels from the hex center raised by the elevation; absent draws the whole sprite
    optional<pair<int32_t, int32_t>> _clipY {};
    int8_t _subLayer {};
    nptr<const uint8_t> _alpha {};
    nptr<const ucolor> _light {};
    nptr<const ucolor> _lightRight {};
    nptr<const ucolor> _lightLeft {};
    vector<ptr<const ucolor>> _lightRow {};
    int32_t _lightRowFirst {};
    EggAppearenceType _eggAppearence {};
    // Wall pieces and roof tiles, the only sprites a TransparentEggTarget::Structure egg cuts
    bool _eggStructure {};
    ucolor _color {};
    int16_t _elevation {};
    float32_t _depthOffset {};
    int16_t _angle {};
    bool _mapProjected {};
    // A sprite drawn directly into the scene keeps its authored colors unless it asks for the map light
    bool _litParticle {};
    mutable nptr<RenderEffect*> _drawEffect {};
    // Borrowed HexView-owned explicit effect; it wins over the sprite resource effect and the owner's role effect
    mutable nptr<RenderEffect*> _drawEffectOverride {};
    nptr<MapSprite*> _extraChainRoot {};
    nptr<MapSprite> _extraChainParent {};
    nptr<MapSprite> _extraChainChild {};
    nptr<ItemHexView> _itemOwner {};
    bool _itemHitTestWhenHidden {};
};

class MapSpriteList final
{
    friend class MapSprite;

public:
    MapSpriteList() noexcept = default;
    MapSpriteList(const MapSpriteList&) = delete;
    MapSpriteList(MapSpriteList&&) noexcept = delete;
    auto operator=(const MapSpriteList&) = delete;
    auto operator=(MapSpriteList&&) noexcept = delete;
    ~MapSpriteList() = default;

    [[nodiscard]] auto HasActiveSprites() const noexcept { return !_activeSprites.empty(); }
    [[nodiscard]] auto GetActiveSprites() const noexcept -> const_span<unique_ptr<MapSprite>> { return _activeSprites; }
    [[nodiscard]] auto GetDrawOrderRange(DrawOrderType from, DrawOrderType to) const -> pair<uint32_t, uint32_t>;

    auto AddSprite(DrawOrderType draw_order, mpos hex, ipos32 hex_offset, nptr<const ipos32> phex_offset, nptr<const Sprite> spr, nptr<const Sprite*> pspr, nptr<const ipos32> spr_offset, nptr<const ipos32> root_offset, nptr<const uint8_t> alpha, nptr<RenderEffect*> effect, nptr<bool> callback, int8_t sub_layer) noexcept -> ptr<MapSprite>;
    void InvalidateAll() noexcept;
    void SortIfNeeded() noexcept;
    void Clear() noexcept;

    static auto MakeDrawOrderPos(DrawOrderType draw_order, mpos hex, int8_t sub_layer) noexcept -> uint64_t;
    // Ground-row bands lie on the ground: they sort by row like standing sprites but carry no vertical depth slope
    static auto IsGroundBandDrawOrder(DrawOrderType draw_order) noexcept -> bool;
    // The draw-order slot a map item takes: tiles and roof tiles by layer, flattened items before or after the light, others in depth
    static auto GetItemDrawOrder(const ItemProperties& item) -> DrawOrderType;

private:
    static auto MakeStandingDrawOrderPos(DrawOrderType draw_order, int32_t screen_row, mpos hex, int8_t sub_layer) noexcept -> uint64_t;
    static auto IsDrawnBefore(const MapSprite& mspr, const MapSprite& other) noexcept -> bool;

    void GrowPool() noexcept;
    void MarkDisplaced(ptr<MapSprite> mspr) noexcept;
    void Sort() noexcept;
    void MergeDisplacedSprites() noexcept;
    void Invalidate(ptr<MapSprite> mspr) noexcept;

    vector<unique_ptr<MapSprite>> _activeSprites {};
    vector<unique_ptr<MapSprite>> _spritesPool {};
    vector<unique_ptr<MapSprite>> _displacedSprites {};
    uint32_t _globalCounter {};
    bool _needSort {};
    size_t _displacedCount {};
    static constexpr size_t DrawOrderRangeSize {static_cast<size_t>(DrawOrderType::Last) + 2};
    array<uint32_t, DrawOrderRangeSize> _drawOrderRangeBegin {};
};

// Script-configured holder for a client-local map sprite added by Map.DrawMapSprite and kept alive until invalidated or stopped
///@ ExportRefType Client RefCounted HasFactory Export = Valid, SprId, Hex, ProtoId, Offset, Elevation, DepthOffset, IsFlat, NoLight, DrawOrder, DrawOrderSubLayer, Corner, DisableEgg, Color, IsTweakOffs, TweakOffset, IsTweakAlpha, TweakAlpha, Angle, MapProjected, LitParticle, StopDraw
class MapSpriteHolder : public refcounted<MapSpriteHolder>
{
public:
    MapSpriteHolder() = default;
    MapSpriteHolder(const MapSpriteHolder&) = delete;
    MapSpriteHolder(MapSpriteHolder&&) noexcept = delete;
    auto operator=(const MapSpriteHolder&) = delete;
    auto operator=(MapSpriteHolder&&) noexcept = delete;
    ~MapSpriteHolder();

    // Invalidates the attached map sprite, sets Valid to false through its callback, and detaches this holder; repeated calls are harmless
    void StopDraw();

    // Reports whether the attached map sprite remains valid; the sprite writes false when invalidated
    bool Valid {};
    // Sprite resource handle resolved when Map.DrawMapSprite attaches the holder
    uint32_t SprId {};
    // Map hex used as the sprite anchor and visibility test
    mpos Hex {};
    // Optional item prototype whose color, flattening, lighting, draw order, corner, and egg settings override the corresponding holder fields
    hstring ProtoId {};
    // Base map-pixel offset applied when the sprite is attached
    ipos32 Offset {};
    // Vertical map elevation applied at attachment, independently of the sprite pixel offset
    int16_t Elevation {};
    // View-depth correction in logical map pixels copied at attachment;
    // positive is nearer, default 0
    float32_t DepthOffset {};
    // Manual flat-sprite selection used when ProtoId is empty
    bool IsFlat {};
    // Manual lighting bypass used when ProtoId is empty
    bool NoLight {};
    // Manual draw-order slot used when ProtoId is empty
    DrawOrderType DrawOrder {DrawOrderType::Item};
    // Fine ordering within DrawOrder used when ProtoId is empty
    int8_t DrawOrderSubLayer {};
    // Manual corner classification used for lighting and egg appearance when ProtoId is empty
    CornerType Corner {};
    // Manual switch that suppresses egg appearance when ProtoId is empty
    bool DisableEgg {};
    // Optional packed color and fixed alpha applied at attachment; clear leaves the sprite color unchanged
    ucolor Color {};
    // Enables live offset tracking through TweakOffset after attachment
    bool IsTweakOffs {};
    // Mutable map-pixel offset read by the attached sprite while IsTweakOffs was enabled at attachment
    ipos32 TweakOffset {};
    // Enables live alpha tracking through TweakAlpha after attachment
    bool IsTweakAlpha {};
    // Mutable alpha read by the attached sprite while IsTweakAlpha was enabled at attachment
    uint8_t TweakAlpha {};
    // Initial sprite angle in degrees applied when nonzero
    int16_t Angle {};
    // Requests map-projected rendering when the sprite is attached
    bool MapProjected {};
    // Tints a particle sprite with the light of its hex unless NoLight is set; otherwise particles keep their authored colors in any light
    bool LitParticle {};
    nptr<MapSprite> MSpr {};
};

FO_END_NAMESPACE
