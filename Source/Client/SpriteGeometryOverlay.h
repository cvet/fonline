// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "EngineBase.h"
#include "ItemHexView.h"
#include "MapView.h"
#include "SpriteManager.h"

FO_BEGIN_NAMESPACE

// Independent debug layers of the sprite-geometry overlay; ExplodedStrips is drawn by the host tool itself
enum class SpriteGeometryLayer : uint8_t
{
    Box = 1,
    Footprint = 2,
    Strips = 4,
    ExplodedStrips = 8,
};

// Overlay primitives in pixels: screen pixels for an item on a map, otherwise from the main hex centre.
// A label position is the centre of its text
struct SpriteGeometryOverlayData
{
    vector<PrimitivePoint> Lines {};
    vector<PrimitivePoint> Triangles {};
    vector<pair<ipos32, string>> Labels {};
};

// Builders only read geometry, items and prototypes, so they draw nothing and keep no state
namespace SpriteGeometryOverlay
{
    // Line colours; the floor tint and the strip colours stay private
    inline constexpr ucolor BoxColor {255, 200, 40};
    inline constexpr ucolor BaseCenterColor {255, 255, 255};
    inline constexpr ucolor MainHexColor {255, 255, 255};
    inline constexpr ucolor OccupiedHexColor {70, 220, 90};
    inline constexpr ucolor TouchedHexColor {255, 150, 40};
    inline constexpr ucolor OutsideHexColor {235, 60, 60};

    // The main hex and the map of the picture and prototype builders, far enough from every border for any footprint
    inline constexpr ipos32 VirtualHex {50, 50};
    inline constexpr isize32 VirtualMapSize {100, 100};

    auto IsLayerEnabled(uint8_t layers, SpriteGeometryLayer layer) -> bool;
    auto SetLayerEnabled(uint8_t layers, SpriteGeometryLayer layer, bool enabled) -> uint8_t;
    // Box edges and floor, footprint hexes with coverage, strip cuts and hex links of the item at its hex
    auto Build(const EngineMetadata& metadata, const MapView& map, const ItemHexView& item, uint8_t layers) -> SpriteGeometryOverlayData;
    // The same layers of a prototype angle with the baked footprint, in pixels from the main hex centre and without any map
    auto BuildAngle(const EngineMetadata& metadata, const ItemProperties& proto, mdir dir, uint8_t layers) -> SpriteGeometryOverlayData;
    // The same layers of a prototype as the game uses it: the MultihexLines override and the tile and flat strip rule apply
    auto BuildProto(const EngineMetadata& metadata, const ItemProperties& proto, mdir dir, uint8_t layers) -> SpriteGeometryOverlayData;
    // The same layers of an angle that is already resolved, for example a recomputed one; the box must be valid for the baker
    auto BuildResolved(hstring pic_map, const SpriteGeometryBox& box, const SpriteGeometryAngle& angle, const vector<uint8_t>& footprint_lines, bool is_cut_into_strips, uint8_t layers) -> SpriteGeometryOverlayData;
    // Empty when the overrides are acceptable to the baker, like a fofrm GeometryBox and the footprint coverage percent; otherwise the reason
    auto GetOverrideError(const optional<SpriteGeometryBox>& box_override, const optional<int32_t>& coverage_override) -> string;
    // The same layers of one angle of a picture; an override is validated and its yaw folded as the baker does,
    // then the angle is recomputed by the baker algorithm; nothing is written
    auto BuildPicture(const EngineMetadata& metadata, hstring picture, size_t angle_index, const optional<SpriteGeometryBox>& box_override, const optional<int32_t>& coverage_override, uint8_t layers) -> SpriteGeometryOverlayData;
    // Picture geometry with the overrides applied: the baked one without overrides, otherwise every angle recomputed
    auto ResolvePicture(const EngineMetadata& metadata, hstring picture, const optional<SpriteGeometryBox>& box_override, const optional<int32_t>& coverage_override) -> optional<SpriteGeometry>;
    // Coverage of a raw hex by the box base of an angle placed at the main hex, from 0 to 1
    auto GetHexCoverage(const SpriteGeometryBox& box, const SpriteGeometryAngle& angle, ipos32 main_hex, ipos32 raw_hex) -> float32_t;
    // The hex cell as screen pixels from its own centre
    auto GetHexOutline() -> vector<ipos32>;
    auto GetWarnings(const EngineMetadata& metadata, const ItemHexView& item) -> vector<string>;
    // Prototype warnings against the sprite drawn at its Offset and angle shift; without a sprite only the override warns
    auto GetProtoWarnings(const EngineMetadata& metadata, const ItemProperties& proto, mdir dir, nptr<const Sprite> sprite) -> vector<string>;
    // The override warning and the sprite extent warnings of any box and angle; without a sprite only the override warns
    auto GetAngleWarnings(const SpriteGeometryBox& box, const SpriteGeometryAngle& angle, bool is_footprint_override, nptr<const Sprite> sprite, ipos32 sprite_offset, float32_t elevation) -> vector<string>;
    // Sprite extent warnings of any box and angle, for example a recomputed one; the offset is from the main hex centre
    auto GetSpriteWarnings(const SpriteGeometryBox& box, const SpriteGeometryAngle& angle, const Sprite& sprite, ipos32 sprite_offset, float32_t elevation) -> vector<string>;
    // Label and value pairs describing the resolved angle of an item with sprite geometry
    auto GetInfoRows(const EngineMetadata& metadata, const ItemHexView& item) -> vector<pair<string, string>>;
    // The item rows plus the prototype Offset and strip rule
    auto GetProtoInfoRows(const EngineMetadata& metadata, const ItemProperties& proto, mdir dir) -> vector<pair<string, string>>;
    // The prototype Offset and the strip rule of an angle
    auto GetProtoRuleRows(const ItemProperties& proto, const SpriteGeometryAngle& angle) -> vector<pair<string, string>>;
    // Rows of any geometry and angle, for example a recomputed one
    auto GetGeometryInfoRows(const SpriteGeometry& geometry, const SpriteGeometryAngle& angle, mdir dir, bool is_footprint_override) -> vector<pair<string, string>>;
    // Pixel offset of a prototype sprite from the main hex centre: its Offset plus the screen shift of the resolved angle
    auto GetProtoSpriteOffset(const EngineMetadata& metadata, const ItemProperties& proto, mdir dir) -> ipos32;
}

FO_END_NAMESPACE
