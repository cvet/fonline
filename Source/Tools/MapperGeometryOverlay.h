// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "EngineBase.h"
#include "ItemHexView.h"
#include "MapView.h"
#include "SpriteManager.h"

FO_BEGIN_NAMESPACE

// Independent debug layers of the Mapper sprite-geometry overlay; ExplodedStrips is drawn by the Mapper itself
enum class MapperGeometryLayer : uint8_t
{
    Box = 1,
    Footprint = 2,
    Strips = 4,
    ExplodedStrips = 8,
};

// Overlay primitives in screen pixels; a label position is the centre of its text
struct MapperGeometryOverlayData
{
    vector<PrimitivePoint> Lines {};
    vector<PrimitivePoint> Triangles {};
    vector<pair<ipos32, string>> Labels {};
};

// Builders only read the item and its picture geometry, so they draw nothing and keep no state
namespace MapperGeometryOverlay
{
    // Line colours; the floor tint and the strip colours stay private
    inline constexpr ucolor BoxColor {255, 200, 40};
    inline constexpr ucolor BaseCenterColor {255, 255, 255};
    inline constexpr ucolor MainHexColor {255, 255, 255};
    inline constexpr ucolor OccupiedHexColor {70, 220, 90};
    inline constexpr ucolor TouchedHexColor {255, 150, 40};
    inline constexpr ucolor OutsideHexColor {235, 60, 60};

    auto IsLayerEnabled(uint8_t layers, MapperGeometryLayer layer) -> bool;
    auto SetLayerEnabled(uint8_t layers, MapperGeometryLayer layer, bool enabled) -> uint8_t;
    // Box edges and floor, footprint hexes with coverage, strip cuts and hex links of the item at its hex
    auto Build(const EngineMetadata& metadata, const MapView& map, const ItemHexView& item, uint8_t layers) -> MapperGeometryOverlayData;
    // The same layers of a prototype angle, in pixels from the main hex centre and without any map
    auto BuildAngle(const EngineMetadata& metadata, const ItemProperties& proto, mdir dir, uint8_t layers) -> MapperGeometryOverlayData;
    auto GetWarnings(const EngineMetadata& metadata, const ItemHexView& item) -> vector<string>;
    // Label and value pairs describing the resolved angle of an item with sprite geometry
    auto GetInfoRows(const EngineMetadata& metadata, const ItemHexView& item) -> vector<pair<string, string>>;
}

FO_END_NAMESPACE
