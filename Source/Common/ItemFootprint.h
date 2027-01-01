// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "EngineBase.h"
#include "EntityProperties.h"
#include "Geometry.h"
#include "SpriteGeometry.h"

FO_BEGIN_NAMESPACE

// Which part of the item footprint a hex was reached through
enum class ItemFootprintSource : uint8_t
{
    Origin,
    Lines,
    Mesh,
};

// Column range of a standing item sprite drawn as one map sprite at Hex; Left and Right bound it as a [Left, Right)
// range of map pixels from the origin hex centre, and an open side is a numeric limit
struct ItemStrip
{
    mpos Hex {};
    int32_t Left {};
    int32_t Right {};
};

// Footprint of a map item: item MultihexLines override the sprite-geometry lines of the resolved angle,
// while MultihexMesh always applies. ForEachHex and GetHexes always emit the origin hex first, and callers rely on it
namespace ItemFootprint
{
    auto GetAngle(const EngineMetadata& metadata, hstring pic_map, mdir dir) -> nptr<const SpriteGeometryAngle>;
    auto GetLines(const EngineMetadata& metadata, const ItemProperties& item, mdir dir) -> vector<uint8_t>;
    // Only standing items are drawn in strips: tiles and flattened items stay whole
    auto IsCutIntoStrips(const ItemProperties& item) -> bool;
    // Empty without sprite geometry or with a single-strip angle; the item MultihexLines override does not change the strips
    auto GetStrips(const EngineMetadata& metadata, hstring pic_map, mpos hex, mdir dir, msize map_size) -> vector<ItemStrip>;
    // The same strips of an explicit angle, for example one recomputed from an overridden box
    auto GetAngleStrips(hstring pic_map, const SpriteGeometryAngle& angle, mpos hex, msize map_size) -> vector<ItemStrip>;
    void ForEachHex(const EngineMetadata& metadata, const ItemProperties& item, mpos hex, mdir dir, msize map_size, FO_LTA_NO_SCRIPTS const function<void(mpos, ItemFootprintSource)>& callback);
    auto GetHexes(const EngineMetadata& metadata, const ItemProperties& item, mpos hex, mdir dir, msize map_size) -> vector<mpos>;
}

FO_END_NAMESPACE
