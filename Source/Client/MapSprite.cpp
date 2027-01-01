// FOnline Engine
// SPDX-License-Identifier: MIT

#include "MapSprite.h"

#include "EntityProperties.h"
#include "SpriteManager.h"

FO_BEGIN_NAMESPACE

MapSprite::~MapSprite()
{
    if (IsValid()) [[unlikely]] {
        Reset();
    }
}

void MapSprite::Invalidate() noexcept
{
    if (_owner) [[likely]] {
        _owner->Invalidate(make_ptr(this));
    }
}

void MapSprite::Reset() noexcept
{
    _owner.reset();

    if (_validCallback) [[likely]] {
        *_validCallback = false;
        _validCallback = nullptr;
    }

    if (_extraChainRoot) [[likely]] {
        *_extraChainRoot = _extraChainChild.get();
    }
    if (_extraChainParent) [[likely]] {
        _extraChainParent->_extraChainChild = _extraChainChild;
    }
    if (_extraChainChild) [[likely]] {
        _extraChainChild->_extraChainParent = _extraChainParent;
    }
    if (_extraChainRoot && _extraChainChild) [[likely]] {
        _extraChainChild->_extraChainRoot = _extraChainRoot;
    }

    _extraChainRoot = nullptr;
    _extraChainParent = nullptr;
    _extraChainChild = nullptr;
    _itemOwner = nullptr;
    _itemHitTestWhenHidden = false;
    _pSprOffsetOverride = nullptr;
    _clipX.reset();
    _bodyStrip = false;
    _clipY.reset();
    _drawEffectOverride = nullptr;
}

// Ground band k holds the map rows [k * L + H / 2 - L, k * L + H / 2) from the hex center, ending at the lower edge of
// its hexes, so the feet of a standing sprite inside its own hex never fall into the band of the next row
static constexpr auto get_ground_band_top {[](int32_t row_shift) noexcept -> int32_t { return row_shift * GameSettings::MAP_HEX_LINE_HEIGHT + GameSettings::MAP_HEX_HEIGHT / 2 - GameSettings::MAP_HEX_LINE_HEIGHT; }};

auto MapSprite::GetClipMapX() const noexcept -> optional<pair<int32_t, int32_t>>
{
    if (!_clipX) {
        return std::nullopt;
    }

    int64_t center_x {numeric_cast<int64_t>(_hexOffset.x) + numeric_cast<int64_t>(_pHexOffset->x)};

    // A body strip follows the body while it walks between hexes
    if (_bodyStrip && _pSprOffset) {
        center_x += numeric_cast<int64_t>(_pSprOffset->x);
    }

    auto to_map_x {[center_x](int32_t value) -> int32_t {
        // An open side stays open whatever the hex position
        if (value == std::numeric_limits<int32_t>::min() || value == std::numeric_limits<int32_t>::max()) {
            return value;
        }

        return numeric_cast<int32_t>(std::clamp<int64_t>(center_x + numeric_cast<int64_t>(value), numeric_cast<int64_t>(std::numeric_limits<int32_t>::min()), numeric_cast<int64_t>(std::numeric_limits<int32_t>::max())));
    }};

    return pair<int32_t, int32_t> {to_map_x(_clipX->first), to_map_x(_clipX->second)};
}

auto MapSprite::GetClipMapY() const noexcept -> optional<pair<int32_t, int32_t>>
{
    if (!_clipY) {
        return std::nullopt;
    }

    int64_t center_y {numeric_cast<int64_t>(GetGroundCenterY())};
    auto to_map_y {[center_y](int32_t value) -> int32_t {
        // An open side stays open whatever the hex position
        if (value == std::numeric_limits<int32_t>::min() || value == std::numeric_limits<int32_t>::max()) {
            return value;
        }

        return numeric_cast<int32_t>(std::clamp<int64_t>(center_y + numeric_cast<int64_t>(value), numeric_cast<int64_t>(std::numeric_limits<int32_t>::min()), numeric_cast<int64_t>(std::numeric_limits<int32_t>::max())));
    }};

    return pair<int32_t, int32_t> {to_map_y(_clipY->first), to_map_y(_clipY->second)};
}

auto MapSprite::IsClipXOrigin() const noexcept -> bool
{
    return !_clipX || (_clipX->first <= 0 && 0 < _clipX->second);
}

auto MapSprite::IsClipYOrigin() const noexcept -> bool
{
    return !_clipY || (_clipY->first <= 0 && 0 < _clipY->second);
}

auto MapSprite::GetGroundBandShifts(msize map_size) const -> pair<int32_t, int32_t>
{
    // Without a picture there are no rows to cut, so the one band draws the whole picture it gets later
    if (!GetSprite()) {
        return {0, 0};
    }

    auto shift_at {[](int32_t y) noexcept -> int32_t {
        int32_t from_first_top {y - get_ground_band_top(0)};

        if (from_first_top >= 0) {
            return from_first_top / GameSettings::MAP_HEX_LINE_HEIGHT;
        }

        return -((-from_first_top + GameSettings::MAP_HEX_LINE_HEIGHT - 1) / GameSettings::MAP_HEX_LINE_HEIGHT);
    }};

    irect32 rect {GetDrawRect()};
    int32_t center_y {GetGroundCenterY()};
    int32_t first_shift {std::min(shift_at(rect.y - center_y), 0)};
    int32_t last_shift {std::max(shift_at(rect.y + rect.height - 1 - center_y), 0)};

    // Rows beyond the map hold no hex, so the outermost band inside it takes the rest through its open side
    int32_t row {GeometryHelper::GetHexScreenRow(_hex)};
    int32_t last_row {GeometryHelper::GetHexScreenRow(mpos {numeric_cast<mcoord_t>(map_size.width - 1), numeric_cast<mcoord_t>(map_size.height - 1)})};
    first_shift = std::max(first_shift, -row);
    last_shift = std::min(last_shift, std::max(last_row - row, 0));

    return {first_shift, last_shift};
}

auto MapSprite::GetGroundCenterY() const noexcept -> int32_t
{
    int32_t center_y {_hexOffset.y + _pHexOffset->y};

    if (_elevation != 0) {
        float32_t elevation {numeric_cast<float32_t>(_elevation)};
        float32_t map_elevation_y {std::cos(GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT) * elevation};
        center_y -= iround<int32_t>(map_elevation_y);
    }

    return center_y;
}

auto MapSprite::GetDrawRect() const noexcept -> irect32
{
    auto spr {GetSprite()};
    FO_VERIFY_AND_RETURN_VALUE(spr, irect32(), "Map sprite has no sprite while computing draw rect", _hex, _drawOrder, _index);

    isize32 spr_size {spr->GetSize()};
    ipos32 root_pos {GetDrawRootPos()};
    ipos32 root_offset {GetSpriteRootOffset()};

    return {ipos32(root_pos.x - root_offset.x, root_pos.y - root_offset.y), spr_size};
}

auto MapSprite::GetDrawRootPos() const noexcept -> ipos32
{
    ipos32 pos {_hexOffset + *_pHexOffset};

    if (_elevation != 0) {
        float32_t elevation {numeric_cast<float32_t>(_elevation)};
        float32_t map_elevation_y {std::cos(GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT) * elevation};
        pos.y -= iround<int32_t>(map_elevation_y);
    }

    if (_pSprOffset) {
        pos += *_pSprOffset;
    }

    return pos;
}

auto MapSprite::GetMapRootOffset() const noexcept -> ipos32
{
    ipos32 offset {_hexOffset};

    if (_pSprOffset) {
        offset += *_pSprOffset;
    }
    if (_pRootOffset) {
        offset -= *_pRootOffset;
    }

    return offset;
}

auto MapSprite::GetMapRootProjection() const -> vec3
{
    vec3 world {GeometryHelper::GetHexWorldPos(_hex, GetMapRootOffset(), numeric_cast<float32_t>(_elevation))};
    vec3 projection {GeometryHelper::ProjectWorldToMap(world)};
    projection.z += _depthOffset;

    return projection;
}

auto MapSprite::GetSpriteRootOffset() const noexcept -> ipos32
{
    auto spr {GetSprite()};
    FO_VERIFY_AND_RETURN_VALUE(spr, ipos32(), "Map sprite has no sprite while computing sprite root offset", _hex, _drawOrder, _index);

    ipos32 spr_offset {_pSprOffsetOverride && _pSprOffsetOverride->has_value() ? _pSprOffsetOverride->value() : spr->GetOffset()};
    isize32 spr_size {spr->GetSize()};

    return {spr_size.width / 2 - spr_offset.x, spr_size.height - spr_offset.y};
}

auto MapSprite::GetViewRect() const noexcept -> irect32
{
    auto spr {GetSprite()};
    FO_VERIFY_AND_RETURN_VALUE(spr, irect32(), "Map sprite has no sprite while computing view rect", _hex, _drawOrder, _index);

    irect32 rect {GetDrawRect()};

    if (auto view_rect {spr->GetViewSize()}; view_rect.has_value()) [[likely]] {
        int32_t view_ox {view_rect->x};
        int32_t view_oy {view_rect->y};
        int32_t view_width {view_rect->width};
        int32_t view_height {view_rect->height};

        rect.x = rect.x + rect.width / 2 - view_width / 2 + view_ox;
        rect.y = rect.y + rect.height - view_height + view_oy;
        rect.width = view_width;
        rect.height = view_height;
    }

    return rect;
}

void MapSprite::SetEggAppearence(EggAppearenceType egg_appearence) noexcept
{
    _eggAppearence = egg_appearence;
}

void MapSprite::SetEggStructure(bool egg_structure) noexcept
{
    _eggStructure = egg_structure;
}

void MapSprite::SetColor(ucolor color) noexcept
{
    _color = color;
}

void MapSprite::SetAlpha(nptr<const uint8_t> alpha) noexcept
{
    _alpha = alpha;
}

void MapSprite::SetFixedAlpha(uint8_t alpha) noexcept
{
    _color.comp.a = alpha;
    _alpha = &_color.comp.a;
}

void MapSprite::SetLight(nptr<const ucolor> light, nptr<const ucolor> light_right, nptr<const ucolor> light_left) noexcept
{
    _light = light;
    _lightRight = light_right;
    _lightLeft = light_left;
    _lightRow.clear();
}

void MapSprite::SetLightRow(vector<ptr<const ucolor>> light_row, int32_t first_column) noexcept
{
    _lightRow = std::move(light_row);
    _lightRowFirst = first_column;
}

void MapSprite::SetHidden(bool hidden) noexcept
{
    _hidden = hidden;
}

void MapSprite::SetElevation(int16_t elevation) noexcept
{
    _elevation = elevation;
}

void MapSprite::SetDepthOffset(float32_t depth_offset) noexcept
{
    _depthOffset = depth_offset;
}

void MapSprite::SetAngle(int16_t angle) noexcept
{
    _angle = angle;
}

void MapSprite::SetMapProjected(bool map_projected) noexcept
{
    _mapProjected = map_projected;
}

void MapSprite::SetLitParticle(bool lit_particle) noexcept
{
    _litParticle = lit_particle;
}

void MapSprite::SetItemOwner(nptr<ItemHexView> item, bool hit_test_when_hidden) noexcept
{
    _itemOwner = item;
    _itemHitTestWhenHidden = hit_test_when_hidden;
}

void MapSprite::SetSpriteOffsetOverride(nptr<const optional<ipos32>> spr_offset_override) noexcept
{
    _pSprOffsetOverride = spr_offset_override;
}

void MapSprite::SetClipX(int32_t left, int32_t right, optional<mpos> light_left, optional<mpos> light_right) noexcept
{
    _clipX = pair<int32_t, int32_t> {left, right};
    _stripLightLeftHex = light_left;
    _stripLightRightHex = light_right;
    _bodyStrip = false;
}

void MapSprite::ResetClipX() noexcept
{
    _clipX.reset();
    _stripLightLeftHex.reset();
    _stripLightRightHex.reset();
    _bodyStrip = false;
}

void MapSprite::SetBodyStrip(int32_t left, int32_t right, mpos sort_hex)
{
    FO_VERIFY_AND_THROW(_owner, "Body strip needs a sprite of a sprite list", _hex);
    FO_VERIFY_AND_THROW(_drawOrder >= DrawOrderType::NormalBegin && _drawOrder <= DrawOrderType::NormalEnd && !MapSpriteList::IsGroundBandDrawOrder(_drawOrder), "Body strip needs a standing draw order", _hex, _drawOrder);
    FO_VERIFY_AND_THROW(left < right, "Body strip has an empty column range", _hex, left, right);

    // Light, depth and the entity hex queries stay with the sprite hex; only the sort follows the column hex
    SetClipX(left, right);
    _bodyStrip = true;
    _drawOrderPos = MapSpriteList::MakeStandingDrawOrderPos(_drawOrder, GeometryHelper::GetHexScreenRow(sort_hex), sort_hex, _subLayer);
    _owner->MarkDisplaced(this);
}

void MapSprite::SetGroundBand(int32_t row_shift, int32_t first_shift, int32_t last_shift, int32_t sort_shift)
{
    FO_VERIFY_AND_THROW(_owner, "Ground band needs a sprite of a sprite list", _hex);
    FO_VERIFY_AND_THROW(MapSpriteList::IsGroundBandDrawOrder(_drawOrder), "Ground band needs a ground draw order", _hex, _drawOrder);
    FO_VERIFY_AND_THROW(first_shift <= row_shift && row_shift <= last_shift, "Ground band lies outside its shift range", _hex, row_shift, first_shift, last_shift);
    FO_VERIFY_AND_THROW(sort_shift == row_shift || (row_shift < sort_shift && sort_shift <= 0), "Ground band is raised beyond the origin row", _hex, row_shift, sort_shift);

    int32_t row {checked_add(GeometryHelper::GetHexScreenRow(_hex), row_shift)};
    FO_VERIFY_AND_THROW(row >= 0, "Ground band row lies above the map", _hex, row_shift);

    // The outermost bands stay open, so a later frame of another size is still drawn whole
    int32_t top {row_shift == first_shift ? std::numeric_limits<int32_t>::min() : get_ground_band_top(row_shift)};
    int32_t bottom {row_shift == last_shift ? std::numeric_limits<int32_t>::max() : get_ground_band_top(row_shift + 1)};

    _clipY = pair<int32_t, int32_t> {top, bottom};
    _drawOrderPos = MapSpriteList::MakeStandingDrawOrderPos(_drawOrder, row + sort_shift - row_shift, _hex, _subLayer);
    _owner->MarkDisplaced(this);
}

void MapSprite::SetDrawEffectOverride(nptr<RenderEffect*> effect_override) noexcept
{
    _drawEffectOverride = effect_override;
}

void MapSprite::CreateExtraChain(ptr<MapSprite*> mspr)
{
    FO_VERIFY_AND_THROW(!_extraChainRoot, "Extra chain root is already set");
    _extraChainRoot = mspr;
}

void MapSprite::AddToExtraChain(ptr<MapSprite> mspr)
{
    FO_VERIFY_AND_THROW(_extraChainRoot, "Extra chain root is null");
    ptr<MapSprite> last_spr {this};

    while (last_spr->_extraChainChild) {
        last_spr = last_spr->_extraChainChild;
    }

    last_spr->_extraChainChild = mspr;
    mspr->_extraChainParent = last_spr;
}

// The draw order key fields hold every draw-order group, standing layer and map coordinate up to GameSettings::MAP_SIZE_LIMIT
static_assert(static_cast<int32_t>(DrawOrderType::Last) < (1 << 6));
static_assert(static_cast<int32_t>(DrawOrderType::NormalEnd) - static_cast<int32_t>(DrawOrderType::NormalBegin) < (1 << 4));
static_assert(GameSettings::MAP_SIZE_LIMIT <= (1 << 22), "Draw order secondary field must hold every cell X below the map size limit");
static_assert((GameSettings::MAP_SIZE_LIMIT - 1) * 2 < (1 << 24), "Draw order primary field must hold every screen row below the map size limit");

auto MapSpriteList::MakeDrawOrderPos(DrawOrderType draw_order, mpos hex, int8_t sub_layer) noexcept -> uint64_t
{
    // Standing: [group 6][screen row 24][layer 4][sub-layer 8][hex X 22], a row is one ground depth, so its critters stand in front of its items and walls go first.
    // Flat: [group 6][sub-layer 8][gap 4][hex Y 24][hex X 22], a flat sprite has no depth, so its sub-layer is a paint layer that outranks the row
    uint64_t group {static_cast<uint64_t>(draw_order < DrawOrderType::NormalBegin || draw_order > DrawOrderType::NormalEnd ? draw_order : DrawOrderType::NormalBegin)};

    if (group == static_cast<uint64_t>(DrawOrderType::NormalBegin)) {
        return MakeStandingDrawOrderPos(draw_order, GeometryHelper::GetHexScreenRow(hex), hex, sub_layer);
    }

    uint64_t primary {std::bit_cast<uint64_t>(safe_numeric_cast<int64_t>(hex.y))};
    uint64_t secondary {std::bit_cast<uint64_t>(safe_numeric_cast<int64_t>(hex.x))};
    uint64_t sub {numeric_cast<uint64_t>(sub_layer - std::numeric_limits<int8_t>::min())};

    return (group << 58) | (sub << 50) | (primary << 22) | secondary;
}

auto MapSpriteList::MakeStandingDrawOrderPos(DrawOrderType draw_order, int32_t screen_row, mpos hex, int8_t sub_layer) noexcept -> uint64_t
{
    uint64_t group {static_cast<uint64_t>(DrawOrderType::NormalBegin)};
    uint64_t primary {std::bit_cast<uint64_t>(safe_numeric_cast<int64_t>(screen_row))};
    uint64_t layer {static_cast<uint64_t>(draw_order) - static_cast<uint64_t>(DrawOrderType::NormalBegin)};
    uint64_t sub {numeric_cast<uint64_t>(sub_layer - std::numeric_limits<int8_t>::min())};
    uint64_t secondary {std::bit_cast<uint64_t>(safe_numeric_cast<int64_t>(hex.x))};

    return (group << 58) | (primary << 34) | (layer << 30) | (sub << 22) | secondary;
}

auto MapSpriteList::IsGroundBandDrawOrder(DrawOrderType draw_order) noexcept -> bool
{
    return draw_order == DrawOrderType::GroundCritter || draw_order == DrawOrderType::GroundItem;
}

auto MapSpriteList::GetItemDrawOrder(const ItemProperties& item) -> DrawOrderType
{
    if (item.GetIsTile()) {
        DrawOrderType first_layer {item.GetIsRoofTile() ? DrawOrderType::Roof : DrawOrderType::Tile};
        return static_cast<DrawOrderType>(static_cast<int32_t>(first_layer) + item.GetTileLayer());
    }

    if (item.GetDrawFlatten()) {
        // A dynamic flat item lies among corpses and critters, so it is drawn as ground bands of the standing group
        return item.GetStatic() ? DrawOrderType::FlatItemPreLight : DrawOrderType::GroundItem;
    }

    return DrawOrderType::Item;
}

void MapSpriteList::GrowPool() noexcept
{
    FO_TRACE_ZONE(Map);

    _spritesPool.reserve(_spritesPool.size() + SPRITES_POOL_GROW_SIZE);

    for (int32_t i {0}; i < SPRITES_POOL_GROW_SIZE; i++) {
        _spritesPool.emplace_back(safe_alloc::make_unique<MapSprite>());
    }
}

auto MapSpriteList::AddSprite(DrawOrderType draw_order, mpos hex, ipos32 hex_offset, nptr<const ipos32> phex_offset, nptr<const Sprite> spr, nptr<const Sprite*> pspr, nptr<const ipos32> spr_offset, nptr<const ipos32> root_offset, nptr<const uint8_t> alpha, nptr<RenderEffect*> effect, nptr<bool> callback, int8_t sub_layer) noexcept -> ptr<MapSprite>
{
    if (_spritesPool.empty()) [[unlikely]] {
        GrowPool();
    }

    auto mspr {std::move(_spritesPool.back())};
    _spritesPool.pop_back();

    mspr->_owner = this;
    mspr->_index = static_cast<uint32_t>(_activeSprites.size());
    mspr->_globalPos = ++_globalCounter;
    mspr->_drawOrder = draw_order;
    mspr->_drawOrderPos = MakeDrawOrderPos(draw_order, hex, sub_layer);
    mspr->_hex = hex;
    mspr->_hexOffset = hex_offset;
    mspr->_pHexOffset = phex_offset;
    mspr->_spr = spr;
    mspr->_pSpr = pspr;
    mspr->_pSprOffset = spr_offset;
    mspr->_pRootOffset = root_offset;
    mspr->_pSprOffsetOverride = nullptr;
    mspr->ResetClipX();
    mspr->_clipY.reset();
    mspr->_subLayer = sub_layer;
    mspr->_alpha = alpha;
    mspr->_light = nullptr;
    mspr->_lightRight = nullptr;
    mspr->_lightLeft = nullptr;
    mspr->_lightRow.clear();
    mspr->_eggAppearence = EggAppearenceType::None;
    mspr->_eggStructure = false;
    mspr->_color = ucolor::clear;
    mspr->_elevation = 0;
    mspr->_depthOffset = 0;
    mspr->_angle = 0;
    mspr->_mapProjected = false;
    mspr->_litParticle = false;
    mspr->_drawEffect = effect;
    mspr->_drawEffectOverride = nullptr;
    mspr->_validCallback = callback;
    mspr->_itemOwner = nullptr;
    mspr->_itemHitTestWhenHidden = false;

    if (callback) [[likely]] {
        *callback = true;
    }

    _activeSprites.emplace_back(std::move(mspr));
    _needSort = true;

    auto tail {_activeSprites.back().as_ptr()};

    // A sprite that continues the sorted order is already in its place
    if (_activeSprites.size() >= 2) {
        auto prev {_activeSprites[_activeSprites.size() - 2].as_ptr()};

        if (prev->_displaced || IsDrawnBefore(*tail, *prev)) {
            MarkDisplaced(tail);
        }
    }

    return tail;
}

void MapSpriteList::InvalidateAll() noexcept
{
    FO_TRACE_ZONE(Map);

    while (!_activeSprites.empty()) {
        Invalidate(_activeSprites.back());
    }

    _globalCounter = 0;
}

void MapSpriteList::Clear() noexcept
{
    FO_TRACE_ZONE(Map);

    InvalidateAll();
    decltype(_activeSprites) {}.swap(_activeSprites);
    decltype(_spritesPool) {}.swap(_spritesPool);
    decltype(_displacedSprites) {}.swap(_displacedSprites);
    _needSort = false;
    _displacedCount = 0;
    _drawOrderRangeBegin = {};
}

void MapSpriteList::Invalidate(ptr<MapSprite> mspr) noexcept
{
    FO_STRONG_ASSERT(mspr->_owner, "Map sprite has no owner", mspr->_index);
    mspr->Reset();

    if (mspr->_displaced) {
        mspr->_displaced = false;
        _displacedCount--;
    }

    uint32_t index {mspr->_index};
    _spritesPool.emplace_back(std::move(_activeSprites[index]));
    _needSort = true;

    if (index < static_cast<uint32_t>(_activeSprites.size() - 1)) [[likely]] {
        _activeSprites[index] = std::move(_activeSprites.back());
        _activeSprites[index]->_index = index;
        MarkDisplaced(_activeSprites[index]);
    }

    _activeSprites.pop_back();
}

auto MapSpriteList::IsDrawnBefore(const MapSprite& mspr, const MapSprite& other) noexcept -> bool
{
    if (mspr._drawOrderPos == other._drawOrderPos) [[unlikely]] {
        return mspr._globalPos < other._globalPos;
    }

    return mspr._drawOrderPos < other._drawOrderPos;
}

void MapSpriteList::MarkDisplaced(ptr<MapSprite> mspr) noexcept
{
    _needSort = true;

    if (!mspr->_displaced) {
        mspr->_displaced = true;
        _displacedCount++;
    }
}

void MapSpriteList::SortIfNeeded() noexcept
{
    // Asked before every draw and usually already sorted, so only a real sort opens a zone
    if (!_needSort) [[likely]] {
        return;
    }

    Sort();
}

void MapSpriteList::Sort() noexcept
{
    FO_TRACE_ZONE(Map);

    if (_displacedCount > _activeSprites.size() / SPRITES_MERGE_DIVIDER) {
        std::ranges::sort(_activeSprites, [](auto&& mspr1, auto&& mspr2) -> bool { return IsDrawnBefore(*mspr1, *mspr2); });
    }
    else if (_displacedCount != 0) {
        MergeDisplacedSprites();
    }

    uint32_t index {0};

    for (auto& mspr : _activeSprites) {
        mspr->_index = index++;
        mspr->_displaced = false;
    }

    uint32_t pos {0};

    for (uint32_t order {0}; order < DrawOrderRangeSize - 1; order++) {
        while (pos < _activeSprites.size() && static_cast<uint32_t>(_activeSprites[pos]->GetDrawOrder()) < order) {
            pos++;
        }

        _drawOrderRangeBegin[order] = pos;
    }

    _drawOrderRangeBegin[DrawOrderRangeSize - 1] = numeric_cast<uint32_t>(_activeSprites.size());

    _needSort = false;
    _displacedCount = 0;
}

void MapSpriteList::MergeDisplacedSprites() noexcept
{
    FO_TRACE_ZONE(Map);

    // The sprites that kept their places are still in order among themselves
    size_t kept_count {0};

    for (size_t i {0}; i < _activeSprites.size(); i++) {
        if (_activeSprites[i]->_displaced) {
            _displacedSprites.emplace_back(std::move(_activeSprites[i]));
            continue;
        }
        if (kept_count != i) {
            _activeSprites[kept_count] = std::move(_activeSprites[i]);
        }

        kept_count++;
    }

    std::ranges::sort(_displacedSprites, [](auto&& mspr1, auto&& mspr2) -> bool { return IsDrawnBefore(*mspr1, *mspr2); });

    // Filled from the back, so the gap before the unplaced sprites never closes over the kept ones
    auto kept_begin {_activeSprites.begin()};
    auto kept_end {kept_begin + numeric_cast<ptrdiff_t>(kept_count)};
    auto free_end {_activeSprites.end()};

    while (!_displacedSprites.empty()) {
        auto mspr {std::move(_displacedSprites.back())};
        _displacedSprites.pop_back();

        auto drawn_after {std::upper_bound(kept_begin, kept_end, mspr, [](auto&& mspr1, auto&& mspr2) -> bool { return IsDrawnBefore(*mspr1, *mspr2); })};
        free_end = std::move_backward(drawn_after, kept_end, free_end);
        kept_end = drawn_after;
        *--free_end = std::move(mspr);
    }
}

auto MapSpriteList::GetDrawOrderRange(DrawOrderType from, DrawOrderType to) const -> pair<uint32_t, uint32_t>
{
    FO_VERIFY_AND_THROW(!_needSort, "Map sprite list must be sorted before querying a draw-order range");
    FO_VERIFY_AND_THROW(static_cast<uint32_t>(from) <= static_cast<uint32_t>(to), "Requested draw-order range has inverted boundaries", from, to);

    return {_drawOrderRangeBegin[static_cast<size_t>(from)], _drawOrderRangeBegin[static_cast<size_t>(to) + 1]};
}

MapSpriteHolder::~MapSpriteHolder()
{
    if (Valid) [[unlikely]] {
        MSpr->Invalidate();
    }
}

void MapSpriteHolder::StopDraw()
{
    if (Valid) [[likely]] {
        FO_VERIFY_AND_THROW(MSpr, "Map sprite holder has no sprite");
        MSpr->Invalidate();
        FO_STRONG_ASSERT(!Valid, "Map sprite holder must be invalidated after stopping draw");
    }

    MSpr.reset();
}

FO_END_NAMESPACE
