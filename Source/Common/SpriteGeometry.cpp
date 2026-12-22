// FOnline Engine
// SPDX-License-Identifier: MIT

#include "SpriteGeometry.h"

#include "ConfigFile.h"
#include "FileSystem.h"
#include "Geometry.h"

FO_BEGIN_NAMESPACE

// Keeps the part of the polygon where c + nx * x + ny * y >= 0
static auto ClipPolygonByLine(const_span<fpos32> polygon, float32_t nx, float32_t ny, float32_t c) -> vector<fpos32>
{
    vector<fpos32> result {};

    if (polygon.empty()) {
        return result;
    }

    result.reserve(polygon.size() + 1);

    for (size_t i {0}; i < polygon.size(); i++) {
        fpos32 prev {polygon[(i + polygon.size() - 1) % polygon.size()]};
        fpos32 cur {polygon[i]};
        float32_t prev_side {c + nx * prev.x + ny * prev.y};
        float32_t cur_side {c + nx * cur.x + ny * cur.y};
        bool prev_inside {prev_side >= 0.0f};
        bool cur_inside {cur_side >= 0.0f};

        if (prev_inside != cur_inside) {
            float32_t t {prev_side / (prev_side - cur_side)};
            result.emplace_back(prev.x + (cur.x - prev.x) * t, prev.y + (cur.y - prev.y) * t);
        }

        if (cur_inside) {
            result.emplace_back(cur);
        }
    }

    return result;
}

// Clips by every edge of a convex polygon whose interior lies on the positive side of the shoelace orientation
static auto ClipPolygonByConvex(const_span<fpos32> polygon, const_span<fpos32> convex) -> vector<fpos32>
{
    vector<fpos32> result {};
    result.assign(polygon.begin(), polygon.end());

    for (size_t i {0}; i < convex.size() && !result.empty(); i++) {
        fpos32 a {convex[i]};
        fpos32 b {convex[(i + 1) % convex.size()]};
        float32_t dx {b.x - a.x};
        float32_t dy {b.y - a.y};

        result = ClipPolygonByLine(result, -dy, dx, dy * a.x - dx * a.y);
    }

    return result;
}

// Origin cell with the hex search bounds: no cell point lies farther than CellRadius from its centre,
// and a hex N steps from the origin lies at least N * StepDistance from it on the ground
struct SpriteGeometryLattice
{
    vector<fpos32> Cell {};
    float32_t CellArea {};
    float32_t CellRadius {};
    float32_t StepDistance {};
};

static auto MakeSpriteGeometryLattice() -> SpriteGeometryLattice
{
    SpriteGeometryLattice lattice {};
    lattice.Cell = SpriteGeometryHelper::GetCellPolygon();
    lattice.CellArea = SpriteGeometryHelper::GetPolygonArea(lattice.Cell);
    FO_VERIFY_AND_THROW(lattice.CellArea > 0.0f, "Lattice cell has no area", lattice.CellArea);

    for (const fpos32& vertex : lattice.Cell) {
        lattice.CellRadius = std::max(lattice.CellRadius, std::sqrt(vertex.x * vertex.x + vertex.y * vertex.y));
    }

    vector<fpos32> neighbours {};

    for (int32_t dir {0}; dir < GameSettings::MAP_DIR_COUNT; dir++) {
        ipos32 neighbour_hex {};
        GeometryHelper::MoveHexByDirUnsafe(neighbour_hex, mdir(hdir(dir)));
        neighbours.emplace_back(SpriteGeometryHelper::GetHexGroundPos(neighbour_hex));
    }

    // Neighbours in direction order outline the convex one-step region, whose step distance is its gauge,
    // so the nearest edge line of that outline bounds the ground length of a step
    lattice.StepDistance = std::numeric_limits<float32_t>::max();

    for (size_t i {0}; i < neighbours.size(); i++) {
        fpos32 a {neighbours[i]};
        fpos32 b {neighbours[(i + 1) % neighbours.size()]};
        float32_t dx {b.x - a.x};
        float32_t dy {b.y - a.y};
        float32_t length {std::sqrt(dx * dx + dy * dy)};
        lattice.StepDistance = std::min(lattice.StepDistance, std::abs(a.x * dy - a.y * dx) / length);
    }

    FO_VERIFY_AND_THROW(lattice.StepDistance > 0.0f, "Lattice step has no ground length", lattice.StepDistance);

    return lattice;
}

static auto IsPointInConvexPolygon(fpos32 point, const_span<fpos32> convex, float32_t tolerance) -> bool
{
    for (size_t i {0}; i < convex.size(); i++) {
        fpos32 a {convex[i]};
        fpos32 b {convex[(i + 1) % convex.size()]};
        float32_t dx {b.x - a.x};
        float32_t dy {b.y - a.y};
        float32_t length {std::sqrt(dx * dx + dy * dy)};

        if (length <= tolerance) {
            continue;
        }

        float32_t inner_distance {(dx * (point.y - a.y) - dy * (point.x - a.x)) / length};

        if (inner_distance < -tolerance) {
            return false;
        }
    }

    return true;
}

static void AddSpriteGeometryShiftCandidate(vector<fpos32>& candidates, fpos32 point)
{
    constexpr float32_t duplicate_distance {0.001f};

    for (const fpos32& candidate : candidates) {
        float32_t dx {candidate.x - point.x};
        float32_t dy {candidate.y - point.y};

        if (dx * dx + dy * dy < duplicate_distance * duplicate_distance) {
            return;
        }
    }

    candidates.emplace_back(point);
}

// Exact symmetric lattice points precede the grid, so they win ties against it
static auto CollectSpriteGeometryShiftCandidates(const_span<fpos32> cell) -> vector<fpos32>
{
    constexpr float32_t boundary_tolerance {0.001f};

    vector<fpos32> candidates {};
    AddSpriteGeometryShiftCandidate(candidates, {0.0f, 0.0f});

    for (const fpos32& vertex : cell) {
        AddSpriteGeometryShiftCandidate(candidates, vertex);
    }

    for (int32_t dir {0}; dir < GameSettings::MAP_DIR_COUNT; dir++) {
        ipos32 neighbour_hex {};
        GeometryHelper::MoveHexByDirUnsafe(neighbour_hex, mdir(hdir(dir)));
        fpos32 neighbour {SpriteGeometryHelper::GetHexGroundPos(neighbour_hex)};
        fpos32 edge_middle {neighbour.x * 0.5f, neighbour.y * 0.5f};

        // A neighbour that shares no edge with the cell has its midpoint outside it
        if (IsPointInConvexPolygon(edge_middle, cell, boundary_tolerance)) {
            AddSpriteGeometryShiftCandidate(candidates, edge_middle);
        }
    }

    float32_t step {numeric_cast<float32_t>(GameSettings::MAP_HEX_WIDTH) / 8.0f};
    float32_t min_x {cell.front().x};
    float32_t max_x {cell.front().x};
    float32_t min_y {cell.front().y};
    float32_t max_y {cell.front().y};

    for (const fpos32& vertex : cell) {
        min_x = std::min(min_x, vertex.x);
        max_x = std::max(max_x, vertex.x);
        min_y = std::min(min_y, vertex.y);
        max_y = std::max(max_y, vertex.y);
    }

    int32_t first_column {iround<int32_t>(std::floor(min_x / step))};
    int32_t last_column {iround<int32_t>(std::ceil(max_x / step))};
    int32_t first_row {iround<int32_t>(std::floor(min_y / step))};
    int32_t last_row {iround<int32_t>(std::ceil(max_y / step))};

    for (int32_t row {first_row}; row <= last_row; row++) {
        for (int32_t column {first_column}; column <= last_column; column++) {
            fpos32 point {numeric_cast<float32_t>(column) * step, numeric_cast<float32_t>(row) * step};

            if (IsPointInConvexPolygon(point, cell, boundary_tolerance)) {
                AddSpriteGeometryShiftCandidate(candidates, point);
            }
        }
    }

    return candidates;
}

// Breadth-first walk from the origin up to max_distance steps
static auto CollectSpriteGeometryHexes(int32_t max_distance) -> vector<ipos32>
{
    vector<ipos32> hexes {ipos32 {}};
    vector<int32_t> distances {0};
    unordered_set<ipos32> visited {ipos32 {}};

    for (size_t i {0}; i < hexes.size(); i++) {
        if (distances[i] == max_distance) {
            continue;
        }

        ipos32 raw_hex {hexes[i]};
        int32_t next_distance {distances[i] + 1};

        for (int32_t dir {0}; dir < GameSettings::MAP_DIR_COUNT; dir++) {
            ipos32 neighbour_hex {raw_hex};
            GeometryHelper::MoveHexByDirUnsafe(neighbour_hex, mdir(hdir(dir)));

            if (visited.emplace(neighbour_hex).second) {
                hexes.emplace_back(neighbour_hex);
                distances.emplace_back(next_distance);
            }
        }
    }

    return hexes;
}

static auto IsSpriteGeometryFootprintConnected(const_span<ipos32> raw_hexes) -> bool
{
    unordered_set<ipos32> remaining {raw_hexes.begin(), raw_hexes.end()};
    vector<ipos32> reached {raw_hexes.front()};
    remaining.erase(raw_hexes.front());

    for (size_t i {0}; i < reached.size(); i++) {
        ipos32 raw_hex {reached[i]};

        for (int32_t dir {0}; dir < GameSettings::MAP_DIR_COUNT; dir++) {
            ipos32 neighbour_hex {raw_hex};
            GeometryHelper::MoveHexByDirUnsafe(neighbour_hex, mdir(hdir(dir)));

            if (remaining.erase(neighbour_hex) != 0) {
                reached.emplace_back(neighbour_hex);
            }
        }
    }

    return remaining.empty();
}

// Margin is the distance to the threshold of the most contested hex that the base touches
static auto EvaluateSpriteGeometryPlacement(const SpriteGeometryBox& box, int16_t angle, fpos32 shift, const SpriteGeometryLattice& lattice, float32_t threshold) -> optional<SpriteGeometryPlacement>
{
    float32_t base_area {box.Width * box.Depth};
    float32_t half_diagonal {std::sqrt(box.Width * box.Width + box.Depth * box.Depth) * 0.5f};
    float32_t shift_length {std::sqrt(shift.x * shift.x + shift.y * shift.y)};
    vector<fpos32> base {SpriteGeometryHelper::GetBoxBasePolygon(box, angle, shift)};

    // A cell touching the base has its centre within the base reach plus the cell radius
    float32_t search_reach {half_diagonal + shift_length + lattice.CellRadius};
    int32_t max_distance {iround<int32_t>(std::ceil(search_reach / lattice.StepDistance))};

    SpriteGeometryPlacement placement {.Shift = shift, .ShiftLength = shift_length, .Margin = 1.0f};
    float32_t intersection_area {};

    for (const ipos32& raw_hex : CollectSpriteGeometryHexes(max_distance)) {
        float32_t coverage {SpriteGeometryHelper::GetCellCoverage(base, lattice.Cell, raw_hex)};

        if (coverage > 0.0f) {
            placement.Margin = std::min(placement.Margin, std::abs(coverage - threshold));
        }

        if (raw_hex == ipos32 {} || coverage >= threshold) {
            placement.Hexes.emplace_back(raw_hex);
            intersection_area += coverage * lattice.CellArea;
        }
    }

    if (!IsSpriteGeometryFootprintConnected(placement.Hexes)) {
        return std::nullopt;
    }

    float32_t claimed_area {numeric_cast<float32_t>(placement.Hexes.size()) * lattice.CellArea};
    placement.Iou = intersection_area / (base_area + claimed_area - intersection_area);

    return placement;
}

// Keeps, in their order, the candidates whose value lies within the tolerance of the largest candidate value
static void KeepNearBestSpriteGeometryPlacements(vector<size_t>& candidates, const vector<float32_t>& values, float32_t tolerance)
{
    float32_t best_value {values[candidates.front()]};

    for (size_t index : candidates) {
        best_value = std::max(best_value, values[index]);
    }

    std::erase_if(candidates, [&values, best_value, tolerance](size_t index) { return best_value - values[index] > tolerance; });
}

auto SpriteGeometryHelper::ComputeAngle(const SpriteGeometryBox& box, int16_t angle, int32_t coverage_percent) -> SpriteGeometryAngle
{
    FO_TRACE_ZONE(Baking);

    FO_VERIFY_AND_THROW(box.Width > 0.0f, "Sprite geometry box width must be positive", box.Width);
    FO_VERIFY_AND_THROW(box.Depth > 0.0f, "Sprite geometry box depth must be positive", box.Depth);
    FO_VERIFY_AND_THROW(std::isfinite(box.Yaw) && box.Yaw >= 0.0f && box.Yaw < 360.0f, "Sprite geometry box yaw must be within 0..360", box.Yaw);
    FO_VERIFY_AND_THROW(angle >= 0 && angle < 360, "Sprite geometry angle is outside 0..359", angle);
    FO_VERIFY_AND_THROW(coverage_percent > 0 && coverage_percent <= 100, "Footprint coverage percent is outside 1..100", coverage_percent);

    SpriteGeometryLattice lattice {MakeSpriteGeometryLattice()};
    float32_t threshold {numeric_cast<float32_t>(coverage_percent) / 100.0f};
    vector<SpriteGeometryPlacement> placements {};

    for (const fpos32& shift : CollectSpriteGeometryShiftCandidates(lattice.Cell)) {
        optional<SpriteGeometryPlacement> placement {EvaluateSpriteGeometryPlacement(box, angle, shift, lattice, threshold)};

        if (placement.has_value()) {
            placements.emplace_back(std::move(placement.value()));
        }
    }

    const SpriteGeometryPlacement& best {placements[SelectPlacement(box, angle, placements)]};
    fpos32 shift {best.Shift};
    float32_t sin_a {std::sin(GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT)};

    SpriteGeometryAngle geometry_angle {};
    geometry_angle.Angle = angle;
    geometry_angle.GroundShift = shift;
    geometry_angle.ScreenShift = {iround<int32_t>(shift.x), iround<int32_t>(shift.y * sin_a)};
    geometry_angle.MultihexLines = EncodeMultihexLines(best.Hexes, ipos32 {});

    vector<ipos32> walk_hexes {SpriteGeometryHelper::GetWalkOrder(geometry_angle.MultihexLines, ipos32 {})};
    FO_VERIFY_AND_THROW(walk_hexes.size() == best.Hexes.size(), "Footprint walk does not reach every claimed hex", walk_hexes.size(), best.Hexes.size());

    SpriteGeometryStrips strips {ComputeStrips(walk_hexes)};
    geometry_angle.StripCuts = std::move(strips.Cuts);
    geometry_angle.StripHexes = std::move(strips.Hexes);

    return geometry_angle;
}

auto SpriteGeometryHelper::ComputeStrips(const_span<ipos32> raw_hexes) -> SpriteGeometryStrips
{
    constexpr int32_t column_width {GameSettings::MAP_HEX_WIDTH / 2};

    FO_VERIFY_AND_THROW(!raw_hexes.empty(), "Footprint strips need at least one hex");

    ipos32 origin_pos {GeometryHelper::GetHexPos(raw_hexes.front())};
    vector<ipos32> hex_positions {};
    int32_t min_column {std::numeric_limits<int32_t>::max()};
    int32_t max_column {std::numeric_limits<int32_t>::min()};

    for (const ipos32& raw_hex : raw_hexes) {
        ipos32 hex_pos {GeometryHelper::GetHexPos(raw_hex)};
        ipos32 relative_pos {hex_pos.x - origin_pos.x, hex_pos.y - origin_pos.y};
        hex_positions.emplace_back(relative_pos);
        min_column = std::min(min_column, relative_pos.x / column_width - 1);
        max_column = std::max(max_column, relative_pos.x / column_width);
    }

    vector<int32_t> column_hexes {};
    vector<int32_t> column_rows {};
    column_hexes.resize(numeric_cast<size_t>(max_column - min_column + 1), -1);
    column_rows.resize(column_hexes.size());

    for (size_t i {0}; i < hex_positions.size(); i++) {
        int32_t column {hex_positions[i].x / column_width};

        for (int32_t covered_column {column - 1}; covered_column <= column; covered_column++) {
            size_t slot {numeric_cast<size_t>(covered_column - min_column)};

            if (column_hexes[slot] == -1 || hex_positions[i].y > column_rows[slot]) {
                column_hexes[slot] = numeric_cast<int32_t>(i);
                column_rows[slot] = hex_positions[i].y;
            }
        }
    }

    SpriteGeometryStrips strips {};

    for (int32_t column {min_column}; column <= max_column; column++) {
        int32_t hex_index {column_hexes[numeric_cast<size_t>(column - min_column)]};
        FO_VERIFY_AND_THROW(hex_index != -1, "Footprint strip column has no hex", column);

        if (strips.Hexes.empty()) {
            strips.Hexes.emplace_back(hex_index);
        }
        else if (hex_index != strips.Hexes.back()) {
            strips.Cuts.emplace_back(column * column_width);
            strips.Hexes.emplace_back(hex_index);
        }
    }

    return strips;
}

auto SpriteGeometryHelper::SelectPlacement(const SpriteGeometryBox& box, int16_t angle, const vector<SpriteGeometryPlacement>& placements) -> size_t
{
    constexpr float32_t ratio_tolerance {1.0e-4f};
    constexpr float32_t distance_tolerance {0.001f};

    if (placements.empty()) {
        throw GenericException("Sprite geometry footprint is not connected at any placement", angle, box.Width, box.Depth, box.Height);
    }

    vector<float32_t> ious {};
    vector<float32_t> margins {};
    vector<float32_t> negated_shift_lengths {};

    for (const SpriteGeometryPlacement& placement : placements) {
        ious.emplace_back(placement.Iou);
        margins.emplace_back(placement.Margin);
        negated_shift_lengths.emplace_back(-placement.ShiftLength);
    }

    // Filtering against the best value keeps the choice transitive, so it does not depend on the candidate order
    vector<size_t> candidates {};
    candidates.resize(placements.size());
    std::iota(candidates.begin(), candidates.end(), size_t {});

    KeepNearBestSpriteGeometryPlacements(candidates, ious, ratio_tolerance);
    KeepNearBestSpriteGeometryPlacements(candidates, margins, ratio_tolerance);
    KeepNearBestSpriteGeometryPlacements(candidates, negated_shift_lengths, distance_tolerance);

    return candidates.front();
}

auto SpriteGeometryHelper::ResolveAngleIndex(const SpriteGeometry& geometry, mdir dir) -> size_t
{
    FO_VERIFY_AND_THROW(!geometry.Angles.empty(), "Sprite geometry has no angles");

    int32_t target_angle {numeric_cast<int32_t>(dir.angle())};
    size_t best_index {0};
    int32_t best_angle {};
    int32_t best_distance {360};

    // Circular distance; an equal distance resolves to the smaller angle
    for (size_t i {0}; i < geometry.Angles.size(); i++) {
        int32_t angle {numeric_cast<int32_t>(geometry.Angles[i].Angle)};
        int32_t difference {std::abs(angle - target_angle) % 360};
        int32_t distance {std::min(difference, 360 - difference)};

        if (distance < best_distance || (distance == best_distance && angle < best_angle)) {
            best_index = i;
            best_angle = angle;
            best_distance = distance;
        }
    }

    return best_index;
}

auto SpriteGeometryHelper::GetHexGroundPos(ipos32 raw_hex) -> fpos32
{
    vec3 world_pos {GeometryHelper::GetHexWorldPos(raw_hex, {})};

    return {world_pos.x, world_pos.z};
}

auto SpriteGeometryHelper::GetCellPolygon() -> vector<fpos32>
{
    vector<fpos32> neighbours {};
    float32_t max_distance {};

    for (int32_t dir {0}; dir < GameSettings::MAP_DIR_COUNT; dir++) {
        ipos32 neighbour_hex {};
        GeometryHelper::MoveHexByDirUnsafe(neighbour_hex, mdir(hdir(dir)));
        fpos32 neighbour {GetHexGroundPos(neighbour_hex)};
        neighbours.emplace_back(neighbour);
        max_distance = std::max(max_distance, std::sqrt(neighbour.x * neighbour.x + neighbour.y * neighbour.y));
    }

    // The cell lies within the farthest neighbour distance, so the start square never clips it
    float32_t extent {max_distance * 2.0f};
    vector<fpos32> cell {{-extent, -extent}, {extent, -extent}, {extent, extent}, {-extent, extent}};

    for (const fpos32& neighbour : neighbours) {
        // Points closer to the origin than to this neighbour: dot(p, n) <= |n|^2 / 2
        cell = ClipPolygonByLine(cell, -neighbour.x, -neighbour.y, (neighbour.x * neighbour.x + neighbour.y * neighbour.y) * 0.5f);
    }

    return cell;
}

auto SpriteGeometryHelper::GetPolygonArea(const_span<fpos32> polygon) -> float32_t
{
    float32_t doubled_area {};

    for (size_t i {0}; i < polygon.size(); i++) {
        fpos32 cur {polygon[i]};
        fpos32 next {polygon[(i + 1) % polygon.size()]};
        doubled_area += cur.x * next.y - next.x * cur.y;
    }

    return std::abs(doubled_area) * 0.5f;
}

auto SpriteGeometryHelper::NormalizeBoxYaw(float32_t yaw) -> float32_t
{
    float32_t result {std::fmod(yaw, 360.0f)};

    if (result < 0.0f) {
        result += 360.0f;
    }

    // A tiny negative remainder rounds up to a full turn in float, and zero may carry a sign
    if (result >= 360.0f || result == 0.0f) {
        result = 0.0f;
    }

    return result;
}

auto SpriteGeometryHelper::GetBoxError(const SpriteGeometryBox& box) -> string_view
{
    if (!std::isfinite(box.Width) || box.Width <= 0.0f) {
        return "Box width must be a positive finite number";
    }

    if (!std::isfinite(box.Depth) || box.Depth <= 0.0f) {
        return "Box depth must be a positive finite number";
    }

    if (!std::isfinite(box.Height) || box.Height <= 0.0f) {
        return "Box height must be a positive finite number";
    }

    if (!std::isfinite(box.Yaw)) {
        return "Box yaw must be a finite number";
    }

    return {};
}

auto SpriteGeometryHelper::GetBoxBasePolygon(const SpriteGeometryBox& box, int16_t angle, fpos32 shift) -> vector<fpos32>
{
    float32_t half_width {box.Width * 0.5f};
    float32_t half_depth {box.Depth * 0.5f};
    float32_t angle_rad {(numeric_cast<float32_t>(angle) + box.Yaw) * DEG_TO_RAD_FLOAT};
    float32_t sin_a {std::sin(angle_rad)};
    float32_t cos_a {std::cos(angle_rad)};

    // Corners run clockwise on screen, matching the cell polygon orientation
    vector<fpos32> corners {{-half_width, -half_depth}, {half_width, -half_depth}, {half_width, half_depth}, {-half_width, half_depth}};
    vector<fpos32> polygon {};
    polygon.reserve(corners.size());

    for (const fpos32& corner : corners) {
        polygon.emplace_back(corner.x * cos_a - corner.y * sin_a + shift.x, corner.x * sin_a + corner.y * cos_a + shift.y);
    }

    return polygon;
}

auto SpriteGeometryHelper::GetCellCoverage(const_span<fpos32> base, ipos32 raw_hex) -> float32_t
{
    vector<fpos32> cell {GetCellPolygon()};

    return GetCellCoverage(base, cell, raw_hex);
}

auto SpriteGeometryHelper::GetCellCoverage(const_span<fpos32> base, const_span<fpos32> cell, ipos32 raw_hex) -> float32_t
{
    float32_t cell_area {GetPolygonArea(cell)};
    FO_VERIFY_AND_THROW(cell_area > 0.0f, "Lattice cell has no area", cell_area);

    fpos32 cell_pos {GetHexGroundPos(raw_hex)};
    vector<fpos32> local_base {};
    local_base.reserve(base.size());

    for (const fpos32& point : base) {
        local_base.emplace_back(point.x - cell_pos.x, point.y - cell_pos.y);
    }

    vector<fpos32> overlap {ClipPolygonByConvex(local_base, cell)};

    return std::clamp(GetPolygonArea(overlap) / cell_area, 0.0f, 1.0f);
}

auto SpriteGeometryHelper::EncodeMultihexLines(const_span<ipos32> raw_hexes, ipos32 raw_origin) -> vector<uint8_t>
{
    struct WalkFrame
    {
        ipos32 Hex {};
        int32_t NextDir {};
        int32_t ArrivalDir {};
    };

    constexpr int32_t dir_count {GameSettings::MAP_DIR_COUNT};

    unordered_set<ipos32> remaining {};

    for (const ipos32& raw_hex : raw_hexes) {
        if (raw_hex != raw_origin) {
            remaining.emplace(raw_hex);
        }
    }

    // Depth-first walk over the set; every step back uses the reverse direction of the step in
    vector<int32_t> walk {};
    size_t walk_end {0};
    vector<WalkFrame> frames {{.Hex = raw_origin, .NextDir = 0, .ArrivalDir = 0}};

    while (!frames.empty()) {
        size_t frame_index {frames.size() - 1};

        if (frames[frame_index].NextDir >= dir_count) {
            int32_t arrival_dir {frames[frame_index].ArrivalDir};
            frames.pop_back();

            if (!frames.empty()) {
                walk.emplace_back((arrival_dir + dir_count / 2) % dir_count);
            }

            continue;
        }

        int32_t dir {frames[frame_index].NextDir};
        frames[frame_index].NextDir++;

        ipos32 next_hex {frames[frame_index].Hex};
        GeometryHelper::MoveHexByDirUnsafe(next_hex, mdir(hdir(dir)));

        if (remaining.erase(next_hex) == 0) {
            continue;
        }

        walk.emplace_back(dir);
        walk_end = walk.size();
        frames.push_back({.Hex = next_hex, .NextDir = 0, .ArrivalDir = dir});
    }

    FO_VERIFY_AND_THROW(remaining.empty(), "Multihex footprint is not connected", remaining.size());

    // Walking back after the last new hex adds nothing
    walk.resize(walk_end);

    vector<uint8_t> lines {};

    for (int32_t dir : walk) {
        if (!lines.empty() && lines[lines.size() - 2] == dir && lines.back() < std::numeric_limits<uint8_t>::max()) {
            lines.back()++;
        }
        else {
            lines.emplace_back(numeric_cast<uint8_t>(dir));
            lines.emplace_back(uint8_t {1});
        }
    }

    return lines;
}

auto SpriteGeometryHelper::GetWalkOrder(const_span<uint8_t> lines, ipos32 raw_origin) -> vector<ipos32>
{
    vector<ipos32> walk_hexes {raw_origin};
    ipos32 raw_hex {raw_origin};

    for (size_t i {0}; i + 1 < lines.size(); i += 2) {
        hdir dir {numeric_cast<int32_t>(lines[i])};
        int32_t steps {numeric_cast<int32_t>(lines[i + 1])};

        for (int32_t step {0}; step < steps; step++) {
            GeometryHelper::MoveHexByDirUnsafe(raw_hex, dir);

            if (std::ranges::find(walk_hexes, raw_hex) == walk_hexes.end()) {
                walk_hexes.emplace_back(raw_hex);
            }
        }
    }

    return walk_hexes;
}

static auto GetRequiredGeometryValue(const map<string_view, string_view>& values, string_view file_name, string_view section_name, string_view key) -> string_view
{
    auto it {values.find(key)};
    FO_VERIFY_AND_THROW(it != values.end(), "Sprite geometry section is missing a required key", file_name, section_name, key);

    return it->second;
}

static auto ParseGeometryInts(const map<string_view, string_view>& values, string_view file_name, string_view section_name, string_view key) -> vector<int32_t>
{
    vector<int32_t> result {};

    for (string_view token : strvex(GetRequiredGeometryValue(values, file_name, section_name, key)).split(' ')) {
        int32_t value {};
        auto token_begin {make_nptr(token.data())};
        ptr<const char> token_end {token_begin.offset(token.size())};
        auto parse_result {std::from_chars(token_begin.get(), token_end.get(), value)};
        FO_VERIFY_AND_THROW(parse_result.ec == std::errc {} && parse_result.ptr == token_end.get(), "Sprite geometry integer contains invalid text", file_name, section_name, key, token);
        result.emplace_back(value);
    }

    return result;
}

static auto ParseGeometryFloats(const map<string_view, string_view>& values, string_view file_name, string_view section_name, string_view key) -> vector<float32_t>
{
    vector<float32_t> result {};

    for (string_view token : strvex(GetRequiredGeometryValue(values, file_name, section_name, key)).split(' ')) {
        float32_t value {};
        auto token_begin {make_nptr(token.data())};
        ptr<const char> token_end {token_begin.offset(token.size())};
        auto parse_result {std::from_chars(token_begin.get(), token_end.get(), value)};
        FO_VERIFY_AND_THROW(parse_result.ec == std::errc {} && parse_result.ptr == token_end.get() && std::isfinite(value), "Sprite geometry number contains invalid text", file_name, section_name, key, token);
        result.emplace_back(value);
    }

    return result;
}

static auto ParseGeometryScalar(const map<string_view, string_view>& values, string_view file_name, string_view section_name, string_view key) -> int32_t
{
    vector<int32_t> parsed {ParseGeometryInts(values, file_name, section_name, key)};
    FO_VERIFY_AND_THROW(parsed.size() == 1, "Sprite geometry scalar must contain exactly one value", file_name, section_name, key, parsed.size());

    return parsed.front();
}

// Invariants shared by the writer and the reader; the reader checks array lengths while it splits the document
static void CheckSpriteGeometry(string_view file_name, string_view section_name, const SpriteGeometry& geometry)
{
    FO_VERIFY_AND_THROW(std::isfinite(geometry.Box.Width) && std::isfinite(geometry.Box.Depth) && std::isfinite(geometry.Box.Height), "Sprite geometry box contains a non-finite size", file_name, section_name);
    FO_VERIFY_AND_THROW(geometry.Box.Width > 0.0f && geometry.Box.Depth > 0.0f && geometry.Box.Height > 0.0f, "Sprite geometry box requires positive sizes", file_name, section_name);
    FO_VERIFY_AND_THROW(std::isfinite(geometry.Box.Yaw) && geometry.Box.Yaw >= 0.0f && geometry.Box.Yaw < 360.0f, "Sprite geometry box yaw must be within 0..360", file_name, section_name, geometry.Box.Yaw);
    FO_VERIFY_AND_THROW(geometry.FootprintCoverage > 0 && geometry.FootprintCoverage <= 100, "Sprite geometry footprint coverage is outside 1..100", file_name, section_name, geometry.FootprintCoverage);
    FO_VERIFY_AND_THROW(!geometry.Angles.empty() && geometry.Angles.size() <= 255, "Sprite geometry angle count is invalid", file_name, section_name, geometry.Angles.size());

    int32_t previous_angle {-1};

    for (const SpriteGeometryAngle& angle : geometry.Angles) {
        int32_t angle_value {angle.Angle};
        FO_VERIFY_AND_THROW(angle_value > previous_angle && angle_value < 360, "Sprite geometry angles must be ascending within 0..359", file_name, section_name, angle_value);
        previous_angle = angle_value;

        FO_VERIFY_AND_THROW(std::isfinite(angle.GroundShift.x) && std::isfinite(angle.GroundShift.y), "Sprite geometry ground shift is not finite", file_name, section_name, angle_value);
        FO_VERIFY_AND_THROW(angle.MultihexLines.size() % 2 == 0, "Sprite geometry multihex lines must be direction and length pairs", file_name, section_name, angle_value, angle.MultihexLines.size());
        FO_VERIFY_AND_THROW(!angle.StripHexes.empty(), "Sprite geometry angle has no strip hexes", file_name, section_name, angle_value);
        FO_VERIFY_AND_THROW(angle.StripCuts.size() + 1 == angle.StripHexes.size(), "Sprite geometry strip cuts and hexes have different sizes", file_name, section_name, angle_value, angle.StripCuts.size(), angle.StripHexes.size());
        FO_VERIFY_AND_THROW(std::ranges::adjacent_find(angle.StripCuts, std::greater_equal<int32_t> {}) == angle.StripCuts.end(), "Sprite geometry strip cuts must be ascending", file_name, section_name, angle_value);
        FO_VERIFY_AND_THROW(std::ranges::all_of(angle.StripHexes, [](int32_t hex_index) { return hex_index >= 0; }), "Sprite geometry strip hex index is negative", file_name, section_name, angle_value);

        for (size_t i {0}; i < angle.MultihexLines.size(); i += 2) {
            int32_t dir {numeric_cast<int32_t>(angle.MultihexLines[i])};
            FO_VERIFY_AND_THROW(dir < GameSettings::MAP_DIR_COUNT, "Sprite geometry multihex line direction is invalid", file_name, section_name, angle_value, dir);
        }

        // Strip hexes index the raw first-visit walk, which also counts the hexes a placement leaves outside the map
        int32_t walk_length {numeric_cast<int32_t>(SpriteGeometryHelper::GetWalkOrder(angle.MultihexLines, ipos32 {}).size())};
        FO_VERIFY_AND_THROW(std::ranges::all_of(angle.StripHexes, [walk_length](int32_t hex_index) { return hex_index < walk_length; }), "Sprite geometry strip hex index is outside the footprint walk", file_name, section_name, angle_value, walk_length);
    }
}

template<typename T>
static auto JoinGeometryValues(const vector<T>& values) -> string
{
    string result {};

    for (const T& value : values) {
        if (!result.empty()) {
            result += ' ';
        }

        result += strex("{}", value).str();
    }

    return result;
}

static void AppendGeometryLine(string& output, string_view key, string_view value)
{
    output += key;
    output += " =";

    if (!value.empty()) {
        output += ' ';
        output += value;
    }

    output += '\n';
}

auto SpriteGeometryHelper::WriteFile(const vector<SpriteGeometryFileEntry>& entries) -> string
{
    FO_TRACE_ZONE(Baking);

    vector<size_t> order {vector<size_t>(entries.size())};
    std::iota(order.begin(), order.end(), size_t {});
    std::ranges::sort(order, [&entries](size_t left, size_t right) { return entries[left].ResourcePath < entries[right].ResourcePath; });

    set<string_view> sources {};
    set<string_view> resources {};
    string result {};

    for (size_t entry_index : order) {
        const SpriteGeometryFileEntry& entry {entries[entry_index]};
        FO_VERIFY_AND_THROW(!entry.SourcePath.empty() && !entry.ResourcePath.empty(), "Sprite geometry file entry contains an empty path", entry.SourcePath, entry.ResourcePath);

        bool first_source {sources.emplace(entry.SourcePath).second};
        FO_VERIFY_AND_THROW(first_source, "Sprite geometry file contains a duplicate source path", entry.SourcePath);
        bool first_resource {resources.emplace(entry.ResourcePath).second};
        FO_VERIFY_AND_THROW(first_resource, "Sprite geometry file contains a duplicate resource path", entry.ResourcePath);

        const SpriteGeometry& geometry {entry.Geometry};
        CheckSpriteGeometry("", entry.ResourcePath, geometry);

        vector<int32_t> angles {};
        vector<float32_t> ground_shifts {};
        vector<int32_t> screen_shifts {};
        vector<size_t> line_counts {};
        vector<uint32_t> lines {};
        vector<size_t> strip_counts {};
        vector<int32_t> strip_cuts {};
        vector<int32_t> strip_hexes {};

        for (const SpriteGeometryAngle& angle : geometry.Angles) {
            angles.emplace_back(angle.Angle);
            ground_shifts.emplace_back(angle.GroundShift.x);
            ground_shifts.emplace_back(angle.GroundShift.y);
            screen_shifts.emplace_back(angle.ScreenShift.x);
            screen_shifts.emplace_back(angle.ScreenShift.y);
            line_counts.emplace_back(angle.MultihexLines.size());
            lines.insert(lines.end(), angle.MultihexLines.begin(), angle.MultihexLines.end());
            strip_counts.emplace_back(angle.StripHexes.size());
            strip_cuts.insert(strip_cuts.end(), angle.StripCuts.begin(), angle.StripCuts.end());
            strip_hexes.insert(strip_hexes.end(), angle.StripHexes.begin(), angle.StripHexes.end());
        }

        result += strex("[{}]\n", entry.ResourcePath).str();
        AppendGeometryLine(result, "SourcePath", entry.SourcePath);
        AppendGeometryLine(result, "GeometryVersion", strex("{}", SPRITE_GEOMETRY_VERSION).str());
        AppendGeometryLine(result, "FootprintCoverage", strex("{}", geometry.FootprintCoverage).str());
        string box_text {strex("{} {} {}", geometry.Box.Width, geometry.Box.Depth, geometry.Box.Height).str()};

        // Zero yaw is left out, so an index of unturned boxes keeps its form
        if (geometry.Box.Yaw != 0.0f) {
            box_text += strex(" {}", geometry.Box.Yaw).str();
        }

        AppendGeometryLine(result, "GeometryBox", box_text);
        AppendGeometryLine(result, "DirAngles", JoinGeometryValues(angles));
        AppendGeometryLine(result, "GroundShifts", JoinGeometryValues(ground_shifts));
        AppendGeometryLine(result, "ScreenShifts", JoinGeometryValues(screen_shifts));
        AppendGeometryLine(result, "LineCounts", JoinGeometryValues(line_counts));
        AppendGeometryLine(result, "Lines", JoinGeometryValues(lines));
        AppendGeometryLine(result, "StripCounts", JoinGeometryValues(strip_counts));
        AppendGeometryLine(result, "StripCuts", JoinGeometryValues(strip_cuts));
        AppendGeometryLine(result, "StripHexes", JoinGeometryValues(strip_hexes));
        result += '\n';
    }

    return result;
}

auto SpriteGeometryHelper::ReadFile(string_view file_name, string_view content) -> vector<SpriteGeometryFileEntry>
{
    FO_TRACE_ZONE(Core);

    ConfigFile config {string {content}};
    vector<SpriteGeometryFileEntry> result {};
    set<string> source_paths {};
    set<string> resource_paths {};

    for (const auto& [section_name, values] : *config.GetSections()) {
        if (section_name.empty()) {
            FO_VERIFY_AND_THROW(values.empty(), "Sprite geometry resource has entries outside a section", file_name);
            continue;
        }

        SpriteGeometryFileEntry entry {};
        entry.SourcePath = GetRequiredGeometryValue(values, file_name, section_name, "SourcePath");
        entry.ResourcePath = section_name;
        FO_VERIFY_AND_THROW(!entry.SourcePath.empty(), "Sprite geometry source path is empty", file_name, section_name);

        bool first_source {source_paths.emplace(entry.SourcePath).second};
        FO_VERIFY_AND_THROW(first_source, "Sprite geometry resource contains a duplicate source path", file_name, entry.SourcePath);
        bool first_resource {resource_paths.emplace(entry.ResourcePath).second};
        FO_VERIFY_AND_THROW(first_resource, "Sprite geometry resource contains a duplicate resource path", file_name, entry.ResourcePath);

        int32_t version {ParseGeometryScalar(values, file_name, section_name, "GeometryVersion")};
        FO_VERIFY_AND_THROW(version == SPRITE_GEOMETRY_VERSION, "Sprite geometry version is unsupported", file_name, section_name, version, SPRITE_GEOMETRY_VERSION);

        SpriteGeometry& geometry {entry.Geometry};
        geometry.FootprintCoverage = ParseGeometryScalar(values, file_name, section_name, "FootprintCoverage");

        vector<float32_t> box {ParseGeometryFloats(values, file_name, section_name, "GeometryBox")};
        FO_VERIFY_AND_THROW(box.size() == 3 || box.size() == 4, "Sprite geometry box requires three sizes and an optional yaw", file_name, section_name, box.size());
        geometry.Box = {box[0], box[1], box[2], box.size() == 4 ? box[3] : 0.0f};

        vector<int32_t> angles {ParseGeometryInts(values, file_name, section_name, "DirAngles")};
        vector<float32_t> ground_shifts {ParseGeometryFloats(values, file_name, section_name, "GroundShifts")};
        vector<int32_t> screen_shifts {ParseGeometryInts(values, file_name, section_name, "ScreenShifts")};
        vector<int32_t> line_counts {ParseGeometryInts(values, file_name, section_name, "LineCounts")};
        vector<int32_t> lines {ParseGeometryInts(values, file_name, section_name, "Lines")};
        vector<int32_t> strip_counts {ParseGeometryInts(values, file_name, section_name, "StripCounts")};
        vector<int32_t> strip_cuts {ParseGeometryInts(values, file_name, section_name, "StripCuts")};
        vector<int32_t> strip_hexes {ParseGeometryInts(values, file_name, section_name, "StripHexes")};

        size_t angle_count {angles.size()};
        FO_VERIFY_AND_THROW(angle_count != 0 && angle_count <= 255, "Sprite geometry angle count is invalid", file_name, section_name, angle_count);
        FO_VERIFY_AND_THROW(ground_shifts.size() == angle_count * 2 && screen_shifts.size() == angle_count * 2 && line_counts.size() == angle_count && strip_counts.size() == angle_count, "Sprite geometry per-angle arrays have different sizes", file_name, section_name, angle_count);
        FO_VERIFY_AND_THROW(std::ranges::all_of(lines, [](int32_t value) { return value >= 0 && value <= 255; }), "Sprite geometry multihex line value is outside a byte", file_name, section_name);
        FO_VERIFY_AND_THROW(std::ranges::all_of(angles, [](int32_t value) { return value >= 0 && value < 360; }), "Sprite geometry angle is outside 0..359", file_name, section_name);
        FO_VERIFY_AND_THROW(std::ranges::all_of(line_counts, [](int32_t value) { return value >= 0; }) && std::ranges::all_of(strip_counts, [](int32_t value) { return value >= 1; }), "Sprite geometry per-angle counts are invalid", file_name, section_name);

        int32_t line_total {0};
        int32_t hex_total {0};

        for (size_t i {0}; i < angle_count; i++) {
            line_total = checked_add(line_total, line_counts[i]);
            hex_total = checked_add(hex_total, strip_counts[i]);
        }

        int32_t cut_total {checked_sub(hex_total, numeric_cast<int32_t>(angle_count))};
        FO_VERIFY_AND_THROW(numeric_cast<int32_t>(lines.size()) == line_total, "Sprite geometry lines do not match their counts", file_name, section_name, lines.size(), line_total);
        FO_VERIFY_AND_THROW(numeric_cast<int32_t>(strip_hexes.size()) == hex_total && numeric_cast<int32_t>(strip_cuts.size()) == cut_total, "Sprite geometry strip arrays do not match their counts", file_name, section_name, strip_hexes.size(), hex_total, strip_cuts.size(), cut_total);

        size_t line_pos {0};
        size_t hex_pos {0};
        size_t cut_pos {0};

        for (size_t i {0}; i < angle_count; i++) {
            SpriteGeometryAngle& angle {geometry.Angles.emplace_back()};
            angle.Angle = numeric_cast<int16_t>(angles[i]);
            angle.GroundShift = {ground_shifts[i * 2], ground_shifts[i * 2 + 1]};
            angle.ScreenShift = {screen_shifts[i * 2], screen_shifts[i * 2 + 1]};

            for (int32_t j {0}; j < line_counts[i]; j++) {
                angle.MultihexLines.emplace_back(numeric_cast<uint8_t>(lines[line_pos]));
                line_pos++;
            }
            for (int32_t j {0}; j < strip_counts[i] - 1; j++) {
                angle.StripCuts.emplace_back(strip_cuts[cut_pos]);
                cut_pos++;
            }
            for (int32_t j {0}; j < strip_counts[i]; j++) {
                angle.StripHexes.emplace_back(strip_hexes[hex_pos]);
                hex_pos++;
            }
        }

        CheckSpriteGeometry(file_name, section_name, geometry);
        result.emplace_back(std::move(entry));
    }

    return result;
}

auto SpriteGeometryHelper::ReadAll(const FileSystem& resources, hash_resolver& hashes) -> unordered_map<hstring, SpriteGeometry>
{
    FO_TRACE_ZONE(Core);

    unordered_map<hstring, SpriteGeometry> geometries {};

    for (const FileHeader& file_header : resources.FilterFiles("foinfo", SPRITE_GEOMETRY_DIRECTORY)) {
        File info_file {File::Load(file_header)};
        FO_VERIFY_AND_THROW(info_file, "Sprite geometry resource is not readable", file_header.GetPath());

        for (SpriteGeometryFileEntry& entry : ReadFile(info_file.GetPath(), info_file.GetStr())) {
            hstring resource_name {hashes.to_hashed_string(entry.ResourcePath)};

            // Sources are listed from the most recently mounted one, so the highest-priority pack wins
            geometries.emplace(resource_name, std::move(entry.Geometry));
        }
    }

    return geometries;
}

FO_END_NAMESPACE
