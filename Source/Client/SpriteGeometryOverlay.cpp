// FOnline Engine
// SPDX-License-Identifier: MIT

#include "SpriteGeometryOverlay.h"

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

static void BuildBoxLayer(SpriteGeometryOverlayData& data, const SpriteGeometryBox& box, const SpriteGeometryAngle& angle, float32_t elevation)
{
    vector<ipos32> corners {GetBoxCorners(box, angle, elevation)};
    size_t base_count {corners.size() / 2};

    for (size_t i {0}; i < base_count; i++) {
        size_t next {(i + 1) % base_count};

        AddLine(data.Lines, corners[i], corners[next], SpriteGeometryOverlay::BoxColor);
        AddLine(data.Lines, corners[base_count + i], corners[base_count + next], SpriteGeometryOverlay::BoxColor);
        AddLine(data.Lines, corners[i], corners[base_count + i], SpriteGeometryOverlay::BoxColor);
    }

    // The floor is a fan over the convex base
    for (size_t i {1}; i + 1 < base_count; i++) {
        for (size_t corner : {size_t {0}, i, i + 1}) {
            data.Triangles.emplace_back(PrimitivePoint {.PointPos = corners[corner], .PointColor = BOX_FLOOR_COLOR});
        }
    }

    // The base centre cross shows where the box stands inside the main hex
    ipos32 base_center {ProjectGroundPoint(angle.GroundShift, elevation)};
    AddLine(data.Lines, ipos32 {base_center.x - BASE_CENTER_CROSS_HALF_SIZE, base_center.y}, ipos32 {base_center.x + BASE_CENTER_CROSS_HALF_SIZE, base_center.y}, SpriteGeometryOverlay::BaseCenterColor);
    AddLine(data.Lines, ipos32 {base_center.x, base_center.y - BASE_CENTER_CROSS_HALF_SIZE}, ipos32 {base_center.x, base_center.y + BASE_CENTER_CROSS_HALF_SIZE}, SpriteGeometryOverlay::BaseCenterColor);
}

// The base of the box on the ground of a map whose main hex is origin_raw
static auto GetBoxBaseAtHex(const SpriteGeometryBox& box, const SpriteGeometryAngle& angle, ipos32 origin_raw) -> vector<fpos32>
{
    fpos32 origin_ground {SpriteGeometryHelper::GetHexGroundPos(origin_raw)};

    return SpriteGeometryHelper::GetBoxBasePolygon(box, angle.Angle, fpos32 {angle.GroundShift.x + origin_ground.x, angle.GroundShift.y + origin_ground.y});
}

// Coverage is always the box coverage, while the occupied hexes follow the effective footprint lines
static void BuildFootprintLayer(SpriteGeometryOverlayData& data, const SpriteGeometryBox& box, const SpriteGeometryAngle& angle, const vector<uint8_t>& footprint_lines, mpos hex, msize map_size)
{
    ipos32 origin_raw {ipos32(hex)};
    vector<fpos32> base {GetBoxBaseAtHex(box, angle, origin_raw)};
    vector<fpos32> cell {SpriteGeometryHelper::GetCellPolygon()};
    vector<ipos32> cell_outline {SpriteGeometryOverlay::GetHexOutline()};

    AddPolygonOutline(data.Lines, cell_outline, ipos32 {}, SpriteGeometryOverlay::MainHexColor);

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
            ucolor color {!map_size.is_valid_pos(raw_hex) ? SpriteGeometryOverlay::OutsideHexColor : (is_occupied ? SpriteGeometryOverlay::OccupiedHexColor : SpriteGeometryOverlay::TouchedHexColor)};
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

static void BuildStripsLayer(SpriteGeometryOverlayData& data, const SpriteGeometryBox& box, const SpriteGeometryAngle& angle, const vector<ItemStrip>& strips, float32_t elevation, mpos hex)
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
static auto BuildLocal(const SpriteGeometryBox& box, const SpriteGeometryAngle& angle, mpos hex, msize map_size, uint8_t layers, const vector<uint8_t>& footprint_lines, const vector<ItemStrip>& strips, float32_t elevation) -> SpriteGeometryOverlayData
{
    SpriteGeometryOverlayData data {};

    if (SpriteGeometryOverlay::IsLayerEnabled(layers, SpriteGeometryLayer::Box)) {
        BuildBoxLayer(data, box, angle, elevation);
    }

    if (SpriteGeometryOverlay::IsLayerEnabled(layers, SpriteGeometryLayer::Footprint)) {
        BuildFootprintLayer(data, box, angle, footprint_lines, hex, map_size);
    }

    if (SpriteGeometryOverlay::IsLayerEnabled(layers, SpriteGeometryLayer::Strips) && !strips.empty()) {
        BuildStripsLayer(data, box, angle, strips, elevation, hex);
    }

    return data;
}

static auto BuildPrototype(const EngineMetadata& metadata, const ItemProperties& proto, mdir dir, bool is_override_applied, uint8_t layers) -> SpriteGeometryOverlayData
{
    hstring pic_map {proto.GetPicMap()};
    auto geometry {metadata.GetSpriteGeometry(pic_map)};
    auto angle {ItemFootprint::GetAngle(metadata, pic_map, dir)};

    if (!geometry || !angle) {
        return {};
    }

    vector<uint8_t> footprint_lines {is_override_applied ? ItemFootprint::GetLines(metadata, proto, dir) : angle->MultihexLines};

    return SpriteGeometryOverlay::BuildResolved(pic_map, geometry->Box, *angle, footprint_lines, ItemFootprint::IsCutIntoStrips(proto), layers);
}

// An override is validated as the baker validates a fofrm GeometryBox and its yaw is folded the same way, so no invalid input
// reaches ComputeAngle
static auto NormalizeBoxOverride(const optional<SpriteGeometryBox>& box_override, const optional<int32_t>& coverage_override) -> optional<SpriteGeometryBox>
{
    string error {SpriteGeometryOverlay::GetOverrideError(box_override, coverage_override)};
    FO_VERIFY_AND_THROW(error.empty(), "Sprite geometry override is invalid", error);

    if (!box_override.has_value()) {
        return std::nullopt;
    }

    SpriteGeometryBox box {box_override.value()};
    box.Yaw = SpriteGeometryHelper::NormalizeBoxYaw(box.Yaw);

    return box;
}

// An override recomputes the angle by the baker algorithm, otherwise the baked angle is kept; the override is normalized
static auto ResolveAngle(const SpriteGeometry& geometry, size_t angle_index, const optional<SpriteGeometryBox>& box_override, const optional<int32_t>& coverage_override) -> SpriteGeometryAngle
{
    const SpriteGeometryAngle& baked {geometry.Angles[angle_index]};

    if (!box_override.has_value() && !coverage_override.has_value()) {
        return baked;
    }

    return SpriteGeometryHelper::ComputeAngle(box_override.value_or(geometry.Box), baked.Angle, coverage_override.value_or(geometry.FootprintCoverage));
}

auto SpriteGeometryOverlay::IsLayerEnabled(uint8_t layers, SpriteGeometryLayer layer) -> bool
{
    return (layers & static_cast<uint8_t>(layer)) != 0;
}

auto SpriteGeometryOverlay::SetLayerEnabled(uint8_t layers, SpriteGeometryLayer layer, bool enabled) -> uint8_t
{
    uint8_t bit {static_cast<uint8_t>(layer)};

    return enabled ? numeric_cast<uint8_t>(layers | bit) : numeric_cast<uint8_t>(layers & ~bit);
}

auto SpriteGeometryOverlay::Build(const EngineMetadata& metadata, const MapView& map, const ItemHexView& item, uint8_t layers) -> SpriteGeometryOverlayData
{
    SpriteGeometryOverlayData data {};
    auto geometry {metadata.GetSpriteGeometry(item.GetPicMap())};
    auto angle {ItemFootprint::GetAngle(metadata, item.GetPicMap(), item.GetDir())};

    if (geometry && angle) {
        data = BuildLocal(geometry->Box, *angle, item.GetHex(), map.GetSize(), layers, ItemFootprint::GetLines(metadata, item, item.GetDir()), item.GetStrips(item.GetHex()), numeric_cast<float32_t>(item.GetDrawElevation()));
    }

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

auto SpriteGeometryOverlay::BuildAngle(const EngineMetadata& metadata, const ItemProperties& proto, mdir dir, uint8_t layers) -> SpriteGeometryOverlayData
{
    return BuildPrototype(metadata, proto, dir, false, layers);
}

auto SpriteGeometryOverlay::BuildProto(const EngineMetadata& metadata, const ItemProperties& proto, mdir dir, uint8_t layers) -> SpriteGeometryOverlayData
{
    return BuildPrototype(metadata, proto, dir, true, layers);
}

auto SpriteGeometryOverlay::BuildPicture(const EngineMetadata& metadata, hstring picture, size_t angle_index, const optional<SpriteGeometryBox>& box_override, const optional<int32_t>& coverage_override, uint8_t layers) -> SpriteGeometryOverlayData
{
    auto geometry {metadata.GetSpriteGeometry(picture)};

    if (!geometry) {
        return {};
    }

    FO_VERIFY_AND_THROW(angle_index < geometry->Angles.size(), "Sprite geometry angle index is outside the picture angles", picture, angle_index, geometry->Angles.size());

    optional<SpriteGeometryBox> box {NormalizeBoxOverride(box_override, coverage_override)};
    SpriteGeometryAngle angle {ResolveAngle(*geometry, angle_index, box, coverage_override)};

    return BuildResolved(picture, box.value_or(geometry->Box), angle, angle.MultihexLines, true, layers);
}

auto SpriteGeometryOverlay::BuildResolved(hstring pic_map, const SpriteGeometryBox& box, const SpriteGeometryAngle& angle, const vector<uint8_t>& footprint_lines, bool is_cut_into_strips, uint8_t layers) -> SpriteGeometryOverlayData
{
    mpos hex {numeric_cast<mcoord_t>(VirtualHex.x), numeric_cast<mcoord_t>(VirtualHex.y)};
    msize map_size {numeric_cast<mcoord_t>(VirtualMapSize.width), numeric_cast<mcoord_t>(VirtualMapSize.height)};
    vector<ItemStrip> strips {is_cut_into_strips ? ItemFootprint::GetAngleStrips(pic_map, angle, hex, map_size) : vector<ItemStrip> {}};

    return BuildLocal(box, angle, hex, map_size, layers, footprint_lines, strips, 0.0f);
}

auto SpriteGeometryOverlay::GetOverrideError(const optional<SpriteGeometryBox>& box_override, const optional<int32_t>& coverage_override) -> string
{
    if (box_override.has_value()) {
        string_view box_error {SpriteGeometryHelper::GetBoxError(box_override.value())};

        if (!box_error.empty()) {
            return string {box_error};
        }
    }

    if (coverage_override.has_value() && (coverage_override.value() < 1 || coverage_override.value() > 100)) {
        return "Footprint coverage must be from 1 to 100 percent";
    }

    return {};
}

auto SpriteGeometryOverlay::ResolvePicture(const EngineMetadata& metadata, hstring picture, const optional<SpriteGeometryBox>& box_override, const optional<int32_t>& coverage_override) -> optional<SpriteGeometry>
{
    auto geometry {metadata.GetSpriteGeometry(picture)};

    if (!geometry) {
        return std::nullopt;
    }

    optional<SpriteGeometryBox> box {NormalizeBoxOverride(box_override, coverage_override)};

    SpriteGeometry resolved {};
    resolved.Box = box.value_or(geometry->Box);
    resolved.FootprintCoverage = coverage_override.value_or(geometry->FootprintCoverage);

    for (size_t i {0}; i < geometry->Angles.size(); i++) {
        resolved.Angles.emplace_back(ResolveAngle(*geometry, i, box, coverage_override));
    }

    return resolved;
}

auto SpriteGeometryOverlay::GetHexCoverage(const SpriteGeometryBox& box, const SpriteGeometryAngle& angle, ipos32 main_hex, ipos32 raw_hex) -> float32_t
{
    return SpriteGeometryHelper::GetCellCoverage(GetBoxBaseAtHex(box, angle, main_hex), raw_hex);
}

auto SpriteGeometryOverlay::GetHexOutline() -> vector<ipos32>
{
    vector<ipos32> outline {};

    for (const fpos32& point : SpriteGeometryHelper::GetCellPolygon()) {
        outline.emplace_back(ProjectGroundPoint(point, 0.0f));
    }

    return outline;
}

auto SpriteGeometryOverlay::GetWarnings(const EngineMetadata& metadata, const ItemHexView& item) -> vector<string>
{
    auto geometry {metadata.GetSpriteGeometry(item.GetPicMap())};
    auto angle {ItemFootprint::GetAngle(metadata, item.GetPicMap(), item.GetDir())};

    if (!geometry || !angle) {
        return {};
    }

    return SpriteGeometryOverlay::GetAngleWarnings(geometry->Box, *angle, !item.GetMultihexLines().empty(), item.GetSprite(), item.GetSpriteOffset(), numeric_cast<float32_t>(item.GetDrawElevation()));
}

auto SpriteGeometryOverlay::GetProtoWarnings(const EngineMetadata& metadata, const ItemProperties& proto, mdir dir, nptr<const Sprite> sprite) -> vector<string>
{
    auto geometry {metadata.GetSpriteGeometry(proto.GetPicMap())};
    auto angle {ItemFootprint::GetAngle(metadata, proto.GetPicMap(), dir)};

    if (!geometry || !angle) {
        return {};
    }

    return SpriteGeometryOverlay::GetAngleWarnings(geometry->Box, *angle, !proto.GetMultihexLines().empty(), sprite, GetProtoSpriteOffset(metadata, proto, dir), 0.0f);
}

auto SpriteGeometryOverlay::GetAngleWarnings(const SpriteGeometryBox& box, const SpriteGeometryAngle& angle, bool is_footprint_override, nptr<const Sprite> sprite, ipos32 sprite_offset, float32_t elevation) -> vector<string>
{
    vector<string> warnings {};

    if (is_footprint_override) {
        warnings.emplace_back("Manual MultihexLines replace the sprite-geometry footprint, so the mechanics ignore the box");
    }

    if (sprite) {
        for (string& warning : GetSpriteWarnings(box, angle, *sprite, sprite_offset, elevation)) {
            warnings.emplace_back(std::move(warning));
        }
    }

    return warnings;
}

auto SpriteGeometryOverlay::GetSpriteWarnings(const SpriteGeometryBox& box, const SpriteGeometryAngle& angle, const Sprite& sprite, ipos32 sprite_offset, float32_t elevation) -> vector<string>
{
    vector<string> warnings {};

    // The sprite rectangle relative to the main hex centre, as MapSprite::GetDrawRect places it, raised by the elevation
    isize32 spr_size {sprite.GetSize()};
    ipos32 spr_offset {sprite.GetOffset()};
    int32_t elevation_shift {iround<int32_t>(std::cos(GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT) * elevation)};
    irect32 rect {sprite_offset.x - spr_size.width / 2 + spr_offset.x, sprite_offset.y - spr_size.height + spr_offset.y - elevation_shift, spr_size.width, spr_size.height};

    // The trimmed view rectangle is what MapSprite::GetViewRect reports, so transparent padding does not count
    if (auto view_rect {sprite.GetViewSize()}; view_rect.has_value()) {
        rect = irect32 {rect.x + rect.width / 2 - view_rect->width / 2 + view_rect->x, rect.y + rect.height - view_rect->height + view_rect->y, view_rect->width, view_rect->height};
    }

    int32_t spr_left {rect.x};
    int32_t spr_top {rect.y};
    int32_t spr_right {rect.x + rect.width};
    int32_t spr_bottom {rect.y + rect.height};

    irect32 bounds {GetBoxBounds(box, angle, elevation)};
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

auto SpriteGeometryOverlay::GetInfoRows(const EngineMetadata& metadata, const ItemHexView& item) -> vector<pair<string, string>>
{
    auto geometry {metadata.GetSpriteGeometry(item.GetPicMap())};
    auto angle {ItemFootprint::GetAngle(metadata, item.GetPicMap(), item.GetDir())};

    if (!geometry || !angle) {
        return {};
    }

    return GetGeometryInfoRows(*geometry, *angle, item.GetDir(), !item.GetMultihexLines().empty());
}

auto SpriteGeometryOverlay::GetProtoInfoRows(const EngineMetadata& metadata, const ItemProperties& proto, mdir dir) -> vector<pair<string, string>>
{
    auto geometry {metadata.GetSpriteGeometry(proto.GetPicMap())};
    auto angle {ItemFootprint::GetAngle(metadata, proto.GetPicMap(), dir)};

    if (!geometry || !angle) {
        return {};
    }

    vector<pair<string, string>> rows {GetGeometryInfoRows(*geometry, *angle, dir, !proto.GetMultihexLines().empty())};

    for (auto& row : GetProtoRuleRows(proto, *angle)) {
        rows.emplace_back(std::move(row));
    }

    return rows;
}

auto SpriteGeometryOverlay::GetProtoRuleRows(const ItemProperties& proto, const SpriteGeometryAngle& angle) -> vector<pair<string, string>>
{
    ipos16 offset {proto.GetOffset()};
    string strips {};

    if (proto.GetIsTile()) {
        strips = "Whole (tile)";
    }
    else if (proto.GetDrawFlatten()) {
        strips = "Whole (flattened)";
    }
    else if (angle.StripHexes.size() >= 2) {
        strips = strex("Cut into {} strips", angle.StripHexes.size()).str();
    }
    else {
        strips = "Whole (single strip)";
    }

    vector<pair<string, string>> rows {};
    rows.emplace_back("Offset", strex("{}, {}", offset.x, offset.y).str());
    rows.emplace_back("Strips", std::move(strips));

    return rows;
}

auto SpriteGeometryOverlay::GetGeometryInfoRows(const SpriteGeometry& geometry, const SpriteGeometryAngle& angle, mdir dir, bool is_footprint_override) -> vector<pair<string, string>>
{
    vector<pair<string, string>> rows {};
    string angles {};

    for (const SpriteGeometryAngle& geometry_angle : geometry.Angles) {
        angles += angles.empty() ? strex("{}", geometry_angle.Angle).str() : strex(", {}", geometry_angle.Angle).str();
    }

    string shift {strex("ground ({:.1f}, {:.1f}), screen ({}, {})", numeric_cast<float64_t>(angle.GroundShift.x), numeric_cast<float64_t>(angle.GroundShift.y), angle.ScreenShift.x, angle.ScreenShift.y).str()};

    rows.emplace_back("Angles", std::move(angles));
    rows.emplace_back("Set angle", strex("{}", dir).str());
    rows.emplace_back("Effective angle", strex("{}", angle.Angle).str());
    rows.emplace_back("Footprint source", is_footprint_override ? "Manual MultihexLines" : "Box");

    if (geometry.Box.Yaw != 0.0f) {
        rows.emplace_back("Box yaw", strex("{:.1f}", numeric_cast<float64_t>(geometry.Box.Yaw)).str());
    }

    rows.emplace_back("Shift", std::move(shift));

    return rows;
}

auto SpriteGeometryOverlay::GetProtoSpriteOffset(const EngineMetadata& metadata, const ItemProperties& proto, mdir dir) -> ipos32
{
    ipos16 offset {proto.GetOffset()};
    auto angle {ItemFootprint::GetAngle(metadata, proto.GetPicMap(), dir)};
    ipos32 screen_shift {angle ? angle->ScreenShift : ipos32 {}};

    return ipos32 {numeric_cast<int32_t>(offset.x) + screen_shift.x, numeric_cast<int32_t>(offset.y) + screen_shift.y};
}

FO_END_NAMESPACE
