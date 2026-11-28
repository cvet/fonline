// FOnline Engine
// SPDX-License-Identifier: MIT

#include "MapperGeometryOverlay.h"

#include "ItemFootprint.h"
#include "SpriteGeometry.h"

FO_BEGIN_NAMESPACE

static constexpr ucolor BOX_FLOOR_COLOR {255, 200, 40, 56};
static constexpr array<ucolor, 6> STRIP_COLORS {ucolor {80, 170, 255}, ucolor {255, 90, 200}, ucolor {120, 230, 120}, ucolor {255, 220, 60}, ucolor {180, 120, 255}, ucolor {80, 230, 220}};
static constexpr int32_t BASE_CENTER_CROSS_HALF_SIZE {4};
// Filters float noise, so a hex only brushed by the base edge does not get an outline
static constexpr float32_t MIN_VISIBLE_COVERAGE {0.001f};
static constexpr float32_t SPRITE_OVERFLOW_LIMIT {0.25f};

// Local pixels are map pixels relative to the centre of the main hex at zoom 1
static auto ProjectGroundPoint(fpos32 ground, float32_t height) -> ipos32
{
    vec3 projected {GeometryHelper::ProjectWorldToMap(vec3 {ground.x, height, ground.y})};

    return ipos32 {iround<int32_t>(projected.x), iround<int32_t>(projected.y)};
}

static void AddLine(vector<PrimitivePoint>& lines, ipos32 from, ipos32 to, ucolor color)
{
    lines.emplace_back(PrimitivePoint {.PointPos = from, .PointColor = color});
    lines.emplace_back(PrimitivePoint {.PointPos = to, .PointColor = color});
}

static void AddPolygonOutline(vector<PrimitivePoint>& lines, const vector<ipos32>& polygon, ipos32 offset, ucolor color)
{
    for (size_t i {0}; i < polygon.size(); i++) {
        ipos32 from {polygon[i].x + offset.x, polygon[i].y + offset.y};
        ipos32 to {polygon[(i + 1) % polygon.size()].x + offset.x, polygon[(i + 1) % polygon.size()].y + offset.y};
        AddLine(lines, from, to, color);
    }
}

// The base stands at the item elevation, which MapSprite applies as a screen shift of cos(camera) * elevation
static auto GetBoxCorners(const SpriteGeometryBox& box, const SpriteGeometryAngle& angle, float32_t elevation) -> vector<ipos32>
{
    vector<fpos32> base {SpriteGeometryHelper::GetBoxBasePolygon(box, angle.Angle, angle.GroundShift)};
    vector<ipos32> corners {};
    corners.reserve(base.size() * 2);

    for (const fpos32& point : base) {
        corners.emplace_back(ProjectGroundPoint(point, elevation));
    }

    for (const fpos32& point : base) {
        corners.emplace_back(ProjectGroundPoint(point, elevation + box.Height));
    }

    return corners;
}

static auto GetBoxBounds(const SpriteGeometryBox& box, const SpriteGeometryAngle& angle, float32_t elevation) -> irect32
{
    vector<ipos32> corners {GetBoxCorners(box, angle, elevation)};
    int32_t left {corners.front().x};
    int32_t top {corners.front().y};
    int32_t right {left};
    int32_t bottom {top};

    for (const ipos32& corner : corners) {
        left = std::min(left, corner.x);
        top = std::min(top, corner.y);
        right = std::max(right, corner.x);
        bottom = std::max(bottom, corner.y);
    }

    return irect32 {left, top, right - left, bottom - top};
}

static void BuildBoxLayer(MapperGeometryOverlayData& data, const SpriteGeometryBox& box, const SpriteGeometryAngle& angle, float32_t elevation)
{
    vector<ipos32> corners {GetBoxCorners(box, angle, elevation)};
    size_t base_count {corners.size() / 2};

    for (size_t i {0}; i < base_count; i++) {
        size_t next {(i + 1) % base_count};

        AddLine(data.Lines, corners[i], corners[next], MapperGeometryOverlay::BoxColor);
        AddLine(data.Lines, corners[base_count + i], corners[base_count + next], MapperGeometryOverlay::BoxColor);
        AddLine(data.Lines, corners[i], corners[base_count + i], MapperGeometryOverlay::BoxColor);
    }

    // The floor is a fan over the convex base
    for (size_t i {1}; i + 1 < base_count; i++) {
        for (size_t corner : {size_t {0}, i, i + 1}) {
            data.Triangles.emplace_back(PrimitivePoint {.PointPos = corners[corner], .PointColor = BOX_FLOOR_COLOR});
        }
    }

    // The base centre cross shows where the box stands inside the main hex
    ipos32 base_center {ProjectGroundPoint(angle.GroundShift, elevation)};
    AddLine(data.Lines, ipos32 {base_center.x - BASE_CENTER_CROSS_HALF_SIZE, base_center.y}, ipos32 {base_center.x + BASE_CENTER_CROSS_HALF_SIZE, base_center.y}, MapperGeometryOverlay::BaseCenterColor);
    AddLine(data.Lines, ipos32 {base_center.x, base_center.y - BASE_CENTER_CROSS_HALF_SIZE}, ipos32 {base_center.x, base_center.y + BASE_CENTER_CROSS_HALF_SIZE}, MapperGeometryOverlay::BaseCenterColor);
}

// Coverage is always the box coverage, while the occupied hexes follow the effective footprint lines
static void BuildFootprintLayer(MapperGeometryOverlayData& data, const SpriteGeometryBox& box, const SpriteGeometryAngle& angle, const vector<uint8_t>& footprint_lines, mpos hex, msize map_size)
{
    ipos32 origin_raw {ipos32(hex)};
    fpos32 origin_ground {SpriteGeometryHelper::GetHexGroundPos(origin_raw)};
    vector<fpos32> base {SpriteGeometryHelper::GetBoxBasePolygon(box, angle.Angle, fpos32 {angle.GroundShift.x + origin_ground.x, angle.GroundShift.y + origin_ground.y})};
    vector<fpos32> cell {SpriteGeometryHelper::GetCellPolygon()};
    vector<ipos32> cell_outline {};

    for (const fpos32& point : cell) {
        cell_outline.emplace_back(ProjectGroundPoint(point, 0.0f));
    }

    AddPolygonOutline(data.Lines, cell_outline, ipos32 {}, MapperGeometryOverlay::MainHexColor);

    vector<ipos32> footprint {SpriteGeometryHelper::GetWalkOrder(footprint_lines, origin_raw)};
    unordered_set<ipos32> occupied {footprint.begin(), footprint.end()};

    // The footprint hexes seed a flood fill that adds the hexes the base touches around them
    vector<ipos32> queue {footprint};
    unordered_set<ipos32> visited {footprint.begin(), footprint.end()};

    for (size_t i {0}; i < queue.size(); i++) {
        ipos32 raw_hex {queue[i]};
        float32_t coverage {SpriteGeometryHelper::GetCellCoverage(base, cell, raw_hex)};
        bool is_occupied {occupied.contains(raw_hex)};

        if (coverage <= MIN_VISIBLE_COVERAGE && !is_occupied) {
            continue;
        }

        ipos32 offset {GeometryHelper::GetHexOffset(origin_raw, raw_hex)};

        if (raw_hex != origin_raw) {
            ucolor color {!map_size.is_valid_pos(raw_hex) ? MapperGeometryOverlay::OutsideHexColor : (is_occupied ? MapperGeometryOverlay::OccupiedHexColor : MapperGeometryOverlay::TouchedHexColor)};
            AddPolygonOutline(data.Lines, cell_outline, offset, color);
        }

        // A hex the base only brushes is told apart from one the footprint claims without any base coverage
        int32_t percent {iround<int32_t>(coverage * 100.0f)};
        string label {strex("{}%", percent).str()};

        if (percent == 0 && coverage > MIN_VISIBLE_COVERAGE) {
            label = "<1%";
        }

        data.Labels.emplace_back(offset, std::move(label));

        for (int32_t dir {0}; dir < GameSettings::MAP_DIR_COUNT; dir++) {
            ipos32 neighbour {raw_hex};
            GeometryHelper::MoveHexByDirUnsafe(neighbour, mdir(hdir(dir)));

            if (visited.emplace(neighbour).second) {
                queue.emplace_back(neighbour);
            }
        }
    }
}

static void BuildStripsLayer(MapperGeometryOverlayData& data, const SpriteGeometryBox& box, const SpriteGeometryAngle& angle, const vector<ItemStrip>& strips, float32_t elevation, mpos hex)
{
    irect32 bounds {GetBoxBounds(box, angle, elevation)};
    int32_t middle_y {bounds.y + bounds.height / 2};
    ipos32 origin_raw {ipos32(hex)};

    // Strips are drawn by their hex screen row, then by hex X, then in cut order
    vector<size_t> order {};
    order.resize(strips.size());
    std::iota(order.begin(), order.end(), size_t {0});
    std::stable_sort(order.begin(), order.end(), [&](size_t left, size_t right) {
        int32_t left_row {GeometryHelper::GetHexScreenRow(strips[left].Hex)};
        int32_t right_row {GeometryHelper::GetHexScreenRow(strips[right].Hex)};

        return left_row != right_row ? left_row < right_row : strips[left].Hex.x < strips[right].Hex.x;
    });

    vector<size_t> ranks {};
    ranks.resize(strips.size());

    for (size_t rank {0}; rank < order.size(); rank++) {
        ranks[order[rank]] = rank;
    }

    for (size_t i {0}; i < strips.size(); i++) {
        const ItemStrip& strip {strips[i]};
        ucolor color {STRIP_COLORS[i % STRIP_COLORS.size()]};

        if (i + 1 < strips.size()) {
            AddLine(data.Lines, ipos32 {strip.Right, bounds.y}, ipos32 {strip.Right, bounds.y + bounds.height}, color);
        }

        // An open side of an outer strip stops at the box projection
        int32_t left {strip.Left == std::numeric_limits<int32_t>::min() ? bounds.x : strip.Left};
        int32_t right {strip.Right == std::numeric_limits<int32_t>::max() ? bounds.x + bounds.width : strip.Right};
        ipos32 middle {left + (right - left) / 2, middle_y};

        AddLine(data.Lines, middle, GeometryHelper::GetHexOffset(origin_raw, ipos32(strip.Hex)), color);
        data.Labels.emplace_back(middle, strex("#{}", ranks[i]).str());
    }
}

// Strips are passed in because only the caller knows whether the item is drawn cut
static auto BuildLocal(const EngineMetadata& metadata, hstring pic_map, mpos hex, mdir dir, msize map_size, uint8_t layers, const vector<uint8_t>& footprint_lines, const vector<ItemStrip>& strips, float32_t elevation) -> MapperGeometryOverlayData
{
    MapperGeometryOverlayData data {};
    auto geometry {metadata.GetSpriteGeometry(pic_map)};
    auto angle {ItemFootprint::GetAngle(metadata, pic_map, dir)};

    if (!geometry || !angle) {
        return data;
    }

    if (MapperGeometryOverlay::IsLayerEnabled(layers, MapperGeometryLayer::Box)) {
        BuildBoxLayer(data, geometry->Box, *angle, elevation);
    }

    if (MapperGeometryOverlay::IsLayerEnabled(layers, MapperGeometryLayer::Footprint)) {
        BuildFootprintLayer(data, geometry->Box, *angle, footprint_lines, hex, map_size);
    }

    if (MapperGeometryOverlay::IsLayerEnabled(layers, MapperGeometryLayer::Strips) && !strips.empty()) {
        BuildStripsLayer(data, geometry->Box, *angle, strips, elevation, hex);
    }

    return data;
}

auto MapperGeometryOverlay::IsLayerEnabled(uint8_t layers, MapperGeometryLayer layer) -> bool
{
    return (layers & static_cast<uint8_t>(layer)) != 0;
}

auto MapperGeometryOverlay::SetLayerEnabled(uint8_t layers, MapperGeometryLayer layer, bool enabled) -> uint8_t
{
    uint8_t bit {static_cast<uint8_t>(layer)};

    return enabled ? numeric_cast<uint8_t>(layers | bit) : numeric_cast<uint8_t>(layers & ~bit);
}

auto MapperGeometryOverlay::Build(const EngineMetadata& metadata, const MapView& map, const ItemHexView& item, uint8_t layers) -> MapperGeometryOverlayData
{
    MapperGeometryOverlayData data {BuildLocal(metadata, item.GetPicMap(), item.GetHex(), item.GetDir(), map.GetSize(), layers, ItemFootprint::GetLines(metadata, item, item.GetDir()), item.GetStrips(item.GetHex()), numeric_cast<float32_t>(item.GetDrawElevation()))};
    ipos32 center {map.GetHexMapPos(item.GetHex()) + ipos32 {GameSettings::MAP_HEX_WIDTH / 2, GameSettings::MAP_HEX_HEIGHT / 2}};

    for (PrimitivePoint& point : data.Lines) {
        point.PointPos = map.MapToScreenPos(center + point.PointPos);
    }

    for (PrimitivePoint& point : data.Triangles) {
        point.PointPos = map.MapToScreenPos(center + point.PointPos);
    }

    for (auto& label : data.Labels) {
        label.first = map.MapToScreenPos(center + label.first);
    }

    return data;
}

auto MapperGeometryOverlay::BuildAngle(const EngineMetadata& metadata, const ItemProperties& proto, mdir dir, uint8_t layers) -> MapperGeometryOverlayData
{
    // A virtual hex far from every border keeps the whole footprint inside the virtual map
    mpos hex {50, 50};
    msize map_size {100, 100};
    hstring pic_map {proto.GetPicMap()};
    auto angle {ItemFootprint::GetAngle(metadata, pic_map, dir)};
    vector<ItemStrip> strips {ItemFootprint::IsCutIntoStrips(proto) ? ItemFootprint::GetStrips(metadata, pic_map, hex, dir, map_size) : vector<ItemStrip> {}};

    return BuildLocal(metadata, pic_map, hex, dir, map_size, layers, angle ? angle->MultihexLines : vector<uint8_t> {}, strips, 0.0f);
}

auto MapperGeometryOverlay::GetWarnings(const EngineMetadata& metadata, const ItemHexView& item) -> vector<string>
{
    vector<string> warnings {};
    auto geometry {metadata.GetSpriteGeometry(item.GetPicMap())};
    auto angle {ItemFootprint::GetAngle(metadata, item.GetPicMap(), item.GetDir())};

    if (!geometry || !angle) {
        return warnings;
    }

    if (!item.GetMultihexLines().empty()) {
        warnings.emplace_back("MultihexLines override the sprite-geometry footprint, so the mechanics ignore the box");
    }

    auto spr {item.GetSprite()};

    if (!spr) {
        return warnings;
    }

    // The sprite rectangle relative to the main hex centre, as MapSprite::GetDrawRect places it, raised by the elevation
    float32_t elevation {numeric_cast<float32_t>(item.GetDrawElevation())};
    isize32 spr_size {spr->GetSize()};
    ipos32 spr_offset {spr->GetOffset()};
    ipos32 item_offset {item.GetSpriteOffset()};
    int32_t elevation_shift {iround<int32_t>(std::cos(GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT) * elevation)};
    irect32 rect {item_offset.x - spr_size.width / 2 + spr_offset.x, item_offset.y - spr_size.height + spr_offset.y - elevation_shift, spr_size.width, spr_size.height};

    // The trimmed view rectangle is what MapSprite::GetViewRect reports, so transparent padding does not count
    if (auto view_rect {spr->GetViewSize()}; view_rect.has_value()) {
        rect = irect32 {rect.x + rect.width / 2 - view_rect->width / 2 + view_rect->x, rect.y + rect.height - view_rect->height + view_rect->y, view_rect->width, view_rect->height};
    }

    int32_t spr_left {rect.x};
    int32_t spr_top {rect.y};
    int32_t spr_right {rect.x + rect.width};
    int32_t spr_bottom {rect.y + rect.height};

    irect32 bounds {GetBoxBounds(geometry->Box, *angle, elevation)};
    int32_t margin_x {iround<int32_t>(numeric_cast<float32_t>(bounds.width) * SPRITE_OVERFLOW_LIMIT)};
    int32_t margin_y {iround<int32_t>(numeric_cast<float32_t>(bounds.height) * SPRITE_OVERFLOW_LIMIT)};

    if (spr_left < bounds.x - margin_x || spr_right > bounds.x + bounds.width + margin_x) {
        warnings.emplace_back("Sprite extends beyond the box projection horizontally by more than 25%");
    }

    if (spr_top < bounds.y - margin_y || spr_bottom > bounds.y + bounds.height + margin_y) {
        warnings.emplace_back("Sprite extends beyond the box projection vertically by more than 25%");
    }

    return warnings;
}

auto MapperGeometryOverlay::GetInfoRows(const EngineMetadata& metadata, const ItemHexView& item) -> vector<pair<string, string>>
{
    vector<pair<string, string>> rows {};
    auto geometry {metadata.GetSpriteGeometry(item.GetPicMap())};
    auto angle {ItemFootprint::GetAngle(metadata, item.GetPicMap(), item.GetDir())};

    if (!geometry || !angle) {
        return rows;
    }

    string angles {};

    for (const SpriteGeometryAngle& geometry_angle : geometry->Angles) {
        angles += angles.empty() ? strex("{}", geometry_angle.Angle).str() : strex(", {}", geometry_angle.Angle).str();
    }

    bool is_override {!item.GetMultihexLines().empty()};
    string shift {strex("ground ({:.1f}, {:.1f}), screen ({}, {})", numeric_cast<float64_t>(angle->GroundShift.x), numeric_cast<float64_t>(angle->GroundShift.y), angle->ScreenShift.x, angle->ScreenShift.y).str()};

    rows.emplace_back("Angles", std::move(angles));
    rows.emplace_back("Set angle", strex("{}", item.GetDir()).str());
    rows.emplace_back("Effective angle", strex("{}", angle->Angle).str());
    rows.emplace_back("Footprint source", is_override ? "MultihexLines override" : "Box");

    if (geometry->Box.Yaw != 0.0f) {
        rows.emplace_back("Box yaw", strex("{:.1f}", numeric_cast<float64_t>(geometry->Box.Yaw)).str());
    }

    rows.emplace_back("Shift", std::move(shift));

    return rows;
}

FO_END_NAMESPACE
