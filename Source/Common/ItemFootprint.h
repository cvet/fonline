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

// Footprint of a map item: item MultihexLines override the sprite-geometry lines of the resolved angle,
// while MultihexMesh always applies. ForEachHex and GetHexes always emit the origin hex first, and callers rely on it
namespace ItemFootprint
{
    auto GetAngle(const EngineMetadata& metadata, hstring pic_map, mdir dir) -> nptr<const SpriteGeometryAngle>;
    auto GetLines(const EngineMetadata& metadata, const ItemProperties& item, mdir dir) -> vector<uint8_t>;
    void ForEachHex(const EngineMetadata& metadata, const ItemProperties& item, mpos hex, mdir dir, msize map_size, const function<void(mpos, ItemFootprintSource)>& callback);
    auto GetHexes(const EngineMetadata& metadata, const ItemProperties& item, mpos hex, mdir dir, msize map_size) -> vector<mpos>;
}

FO_END_NAMESPACE
