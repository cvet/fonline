// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ItemFootprint.h"

FO_BEGIN_NAMESPACE

auto ItemFootprint::GetAngle(const EngineMetadata& metadata, hstring pic_map, mdir dir) -> nptr<const SpriteGeometryAngle>
{
    auto geometry {metadata.GetSpriteGeometry(pic_map)};

    if (!geometry) {
        return nullptr;
    }

    return make_nptr(&geometry->Angles[SpriteGeometryHelper::ResolveAngleIndex(*geometry, dir)]);
}

auto ItemFootprint::GetLines(const EngineMetadata& metadata, const ItemProperties& item, mdir dir) -> vector<uint8_t>
{
    auto item_lines {item.GetMultihexLines()};

    if (!item_lines.empty()) {
        return item_lines;
    }

    auto angle {GetAngle(metadata, item.GetPicMap(), dir)};

    if (angle) {
        return angle->MultihexLines;
    }

    return {};
}

auto ItemFootprint::IsCutIntoStrips(const ItemProperties& item) -> bool
{
    return !item.GetIsTile() && !item.GetDrawFlatten();
}

auto ItemFootprint::GetStrips(const EngineMetadata& metadata, hstring pic_map, mpos hex, mdir dir, msize map_size) -> vector<ItemStrip>
{
    auto angle {GetAngle(metadata, pic_map, dir)};

    if (!angle) {
        return {};
    }

    return GetAngleStrips(pic_map, *angle, hex, map_size);
}

auto ItemFootprint::GetAngleStrips(hstring pic_map, const SpriteGeometryAngle& angle, mpos hex, msize map_size) -> vector<ItemStrip>
{
    if (angle.StripHexes.size() < 2) {
        return {};
    }

    vector<ipos32> walk_hexes {SpriteGeometryHelper::GetWalkOrder(angle.MultihexLines, ipos32 {numeric_cast<int32_t>(hex.x), numeric_cast<int32_t>(hex.y)})};
    vector<ItemStrip> strips {};

    for (size_t i {0}; i < angle.StripHexes.size(); i++) {
        size_t walk_index {numeric_cast<size_t>(angle.StripHexes[i])};
        FO_VERIFY_AND_THROW(walk_index < walk_hexes.size(), "Sprite geometry strip hex index is outside the footprint walk", pic_map, angle.Angle, walk_index, walk_hexes.size());

        ItemStrip strip {};
        strip.Hex = map_size.is_valid_pos(walk_hexes[walk_index]) ? map_size.from_raw_pos(walk_hexes[walk_index]) : hex;
        strip.Left = i == 0 ? std::numeric_limits<int32_t>::min() : angle.StripCuts[i - 1];
        strip.Right = i + 1 == angle.StripHexes.size() ? std::numeric_limits<int32_t>::max() : angle.StripCuts[i];
        strips.emplace_back(strip);
    }

    return strips;
}

void ItemFootprint::ForEachHex(const EngineMetadata& metadata, const ItemProperties& item, mpos hex, mdir dir, msize map_size, const function<void(mpos, ItemFootprintSource)>& callback)
{
    auto lines {GetLines(metadata, item, dir)};
    auto mesh {item.GetMultihexMesh()};

    unordered_set<mpos> visited {hex};

    auto visit {[&](mpos visit_hex, ItemFootprintSource source) {
        if (visited.emplace(visit_hex).second) {
            callback(visit_hex, source);
        }
    }};

    callback(hex, ItemFootprintSource::Origin);

    GeometryHelper::ForEachMultihexLines(lines, hex, map_size, [&](mpos line_hex) { visit(line_hex, ItemFootprintSource::Lines); });

    for (auto mesh_hex : mesh) {
        if (mesh_hex != hex && map_size.is_valid_pos(mesh_hex)) {
            visit(mesh_hex, ItemFootprintSource::Mesh);

            GeometryHelper::ForEachMultihexLines(lines, mesh_hex, map_size, [&](mpos line_hex) { visit(line_hex, ItemFootprintSource::Lines); });
        }
    }
}

auto ItemFootprint::GetHexes(const EngineMetadata& metadata, const ItemProperties& item, mpos hex, mdir dir, msize map_size) -> vector<mpos>
{
    vector<mpos> hexes {};

    ForEachHex(metadata, item, hex, dir, map_size, [&hexes](mpos footprint_hex, ItemFootprintSource) { hexes.emplace_back(footprint_hex); });

    return hexes;
}

FO_END_NAMESPACE
