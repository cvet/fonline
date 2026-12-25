// FOnline Engine
// SPDX-License-Identifier: MIT

#include "PathFinding.h"

FO_BEGIN_NAMESPACE

// A gag costs as much as a detour this many steps long, so a short way around is preferred to it
static constexpr int32_t GAG_DETOUR_STEPS {10};
// A plain or gag step raises an estimate by its cost and by at most one hex of distance, so its push lands within the
// ring; a critter dearer than that waits in the heap
static constexpr int32_t OPEN_BUCKETS {16};
static constexpr int32_t SEARCH_BLOCK_SHIFT {4};
static constexpr int32_t SEARCH_BLOCK_SIDE {1 << SEARCH_BLOCK_SHIFT};
static constexpr int32_t SEARCH_BLOCK_CELLS {SEARCH_BLOCK_SIDE * SEARCH_BLOCK_SIDE};
static_assert(1 + GAG_DETOUR_STEPS + 1 < OPEN_BUCKETS);
// How many steps away from a target without room a route may end instead
static constexpr int32_t STOP_SEARCH_STEPS {8};

// One hex of a search, zeroed when its block is first touched
struct PathSearchCell
{
    int64_t Cost {}; // Route cost from the start: steps plus the detours charged for gags and critters
    int32_t Steps {};
    uint8_t Answer {}; // CheckHex answer plus two, zero until asked
    bool Reached {};
    bool Closed {};
    bool Probed {};
};

struct PathSearchNode
{
    int64_t Estimate {};
    uint32_t Order {};
    mpos Hex {};
};

// Open list of a search whose estimate never falls below the one taken last: estimates within a ring of buckets pop in push
// order and a farther one waits in a heap until the ring reaches it, so a request pops the same way everywhere
class PathOpenList
{
public:
    [[nodiscard]] auto IsEmpty() const -> bool { return _bucketed == 0 && _later.empty(); }

    void Push(int64_t estimate, mpos hex);
    auto Pop() -> PathSearchNode;

private:
    void AdmitLater();

    array<vector<PathSearchNode>, OPEN_BUCKETS> _buckets {};
    vector<PathSearchNode> _later {};
    int64_t _front {};
    size_t _frontRead {};
    size_t _bucketed {};
    uint32_t _order {};
};

// Search state for the hexes within reach of the start along both axes, the most a search can touch, so its block index
// follows the route length rather than the map size. Cells are allocated in square blocks on first touch
class PathSearchGrid
{
public:
    PathSearchGrid(msize map_size, mpos start, int64_t reach);

    [[nodiscard]] auto IsInside(mpos hex) const -> bool { return hex.x >= _left && hex.y >= _top && hex.x - _left < _width && hex.y - _top < _height; }
    [[nodiscard]] auto FindCell(mpos hex) const -> nptr<const PathSearchCell>;
    [[nodiscard]] auto GetCellIndex(mpos hex) -> int32_t;
    [[nodiscard]] auto GetCell(int32_t index) -> PathSearchCell& { return _cells[numeric_cast<size_t>(index)]; }
    [[nodiscard]] auto GetCell(mpos hex) -> PathSearchCell& { return _cells[numeric_cast<size_t>(GetCellIndex(hex))]; }

private:
    auto GetBlockSlot(mpos hex) const -> size_t { return numeric_cast<size_t>(((hex.y - _top) >> SEARCH_BLOCK_SHIFT) * _blocksPerRow + ((hex.x - _left) >> SEARCH_BLOCK_SHIFT)); }
    auto GetCellSlot(int32_t block, mpos hex) const -> int32_t { return block * SEARCH_BLOCK_CELLS + ((hex.y - _top) & (SEARCH_BLOCK_SIDE - 1)) * SEARCH_BLOCK_SIDE + ((hex.x - _left) & (SEARCH_BLOCK_SIDE - 1)); }

    int32_t _left;
    int32_t _top;
    int32_t _width;
    int32_t _height;
    int32_t _blocksPerRow;
    vector<int32_t> _blockIndex {};
    vector<PathSearchCell> _cells {};
};

// A* over the hexes CheckHex lets the mover enter. A step costs one, a gag GAG_DETOUR_STEPS more and a critter CritterDetour
// more; a route ends on a critter only when every goal holds one, and no route may run longer than MaxLength steps
class PathSearch
{
public:
    explicit PathSearch(const FindPathInput& input);

    [[nodiscard]] auto GetGoal() const -> mpos { return _goal; }
    [[nodiscard]] auto GetEntryPrice(mpos hex, mdir dir) -> optional<int64_t>;

    auto Run() -> FindPathOutput::ResultType;
    auto Backtrack(vector<mdir>& raw_steps) -> bool;

private:
    auto GetDeviation(mpos hex) const -> int64_t;
    auto IsGoal(mpos hex) -> bool;
    auto CheckEntry(mpos hex, mdir dir) -> HexBlockResult;
    auto CheckHexOnce(mpos hex) -> HexBlockResult;
    auto DoesEveryGoalHoldCritter() -> bool;
    auto IsTargetWalledOff() -> bool;
    auto VisitProbeHex(mpos hex, vector<mpos>& region) -> bool;
    void Expand(mpos hex, int64_t cost, int32_t steps);

    ptr<const FindPathInput> _input;
    PathSearchGrid _grid;
    unordered_set<mpos> _probedOutside {};
    function<HexBlockResult(mpos)> _checkHexOnce;
    PathOpenList _open {};
    ipos32 _lineStart {};
    ipos32 _line {};
    size_t _reached {};
    bool _cutByLength {};
    bool _critterGoalAllowed {};
    mpos _goal {};
};

static auto FindRoute(const FindPathInput& input) -> FindPathOutput;
static auto HasRoomToStop(const FindPathInput& input) -> bool;
static auto FindStopHexes(const FindPathInput& input) -> vector<mpos>;
static auto IsStopHex(const FindPathInput& input, mpos hex) -> bool;
static auto CheckFootprint(const FindPathInput& input, const function<HexBlockResult(mpos)>& check_hex, mpos hex) -> HexBlockResult;
static auto IsPathGoal(const FindPathInput& input, mpos hex) -> bool;
static auto GetStepsToGoal(const FindPathInput& input, mpos hex) -> int32_t;
static auto GetSearchReach(const FindPathInput& input) -> int64_t;
static auto GetEntryCost(const FindPathInput& input, HexBlockResult block) -> int64_t;
static auto GetPlanePos(mpos hex) -> ipos32;
static auto GetBucket(int64_t estimate) -> size_t;
static auto IsNodeAfter(const PathSearchNode& a, const PathSearchNode& b) -> bool;

// The line a direction trace follows: a point on it and the direction as a unit vector in the camera-projected plane,
// the plane MovingContext measures its segments in
struct DirectionLine
{
    mpos AnchorHex {};
    ipos16 AnchorOffset {};
    float32_t DirX {};
    float32_t DirY {};
};

static auto MakeDirectionLine(mpos anchor_hex, ipos16 anchor_offset, float32_t angle) -> DirectionLine;
static auto GetDistanceFromLine(const DirectionLine& line, mpos hex) -> float32_t;
static auto FindDirectionLineStep(mpos hex, const DirectionLine& line, float32_t angle, msize map_size) -> optional<mdir>;
static auto IsDirectionStepPassable(mpos hex, mdir dir, const TraceDirectionInput& input) -> bool;
static auto FindDirectionSideStep(mpos hex, float32_t angle, const TraceDirectionInput& input) -> optional<mdir>;
static auto EvaluateLineEndOffset(const DirectionLine& line, mpos end_hex) -> ipos16;
static void CloseDirectionSegment(TraceDirectionOutput& output);

auto PathFinding::CheckHexWithMultihex(mpos hex, mdir dir, int32_t multihex, msize map_size, const function<HexBlockResult(mpos)>& check_hex) -> HexBlockResult
{
    // Single hex: just check center
    auto worst {check_hex(hex)};

    if (worst == HexBlockResult::Blocked || multihex == 0) {
        return worst;
    }

    auto update_worst {[&worst](HexBlockResult result) -> bool {
        if (result == HexBlockResult::Blocked) {
            worst = result;
            return true; // Short-circuit
        }
        if (static_cast<int8_t>(result) > static_cast<int8_t>(worst)) {
            worst = result;
        }

        return false;
    }};

    // Extend base hex in movement direction
    ipos32 raw_extended {ipos32 {hex.x, hex.y}};

    for (int32_t k {0}; k < multihex; k++) {
        GeometryHelper::MoveHexByDirUnsafe(raw_extended, dir);
    }

    if (!map_size.is_valid_pos(raw_extended)) {
        return HexBlockResult::Blocked;
    }

    if (update_worst(check_hex(map_size.from_raw_pos(raw_extended)))) {
        return worst;
    }

    // CW/CCW perimeter from extended hex
    bool is_square_corner {(dir.hex().value() % 2) != 0 && !GameSettings::HEXAGONAL_GEOMETRY};
    int32_t steps_count {is_square_corner ? multihex * 2 : multihex};

    // Clockwise
    {
        mdir cw_dir {};

        if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
            cw_dir = dir.rotateHex(4);
        }
        else {
            cw_dir = dir.rotateHex(6);
        }

        if (is_square_corner) {
            cw_dir = cw_dir.rotateHex(1);
        }

        ipos32 raw_hex {raw_extended};

        for (int32_t k {0}; k < steps_count; k++) {
            GeometryHelper::MoveHexByDirUnsafe(raw_hex, cw_dir);

            if (!map_size.is_valid_pos(raw_hex)) {
                return HexBlockResult::Blocked;
            }

            if (update_worst(check_hex(map_size.from_raw_pos(raw_hex)))) {
                return worst;
            }
        }
    }

    // Counter-clockwise
    {
        mdir ccw_dir {};

        if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
            ccw_dir = dir.rotateHex(2);
        }
        else {
            ccw_dir = dir.rotateHex(2);
        }

        if (is_square_corner) {
            ccw_dir = ccw_dir.rotateHex(7);
        }

        ipos32 raw_hex {raw_extended};

        for (int32_t k {0}; k < steps_count; k++) {
            GeometryHelper::MoveHexByDirUnsafe(raw_hex, ccw_dir);

            if (!map_size.is_valid_pos(raw_hex)) {
                return HexBlockResult::Blocked;
            }

            if (update_worst(check_hex(map_size.from_raw_pos(raw_hex)))) {
                return worst;
            }
        }
    }

    return worst;
}

auto PathFinding::FindPath(const FindPathInput& input) -> FindPathOutput
{
    FO_TRACE_ZONE(Map);

    if (!input.MapSize.is_valid_pos(input.FromHex) || (!input.CheckTarget && !input.MapSize.is_valid_pos(input.ToHex))) {
        FindPathOutput output {};
        output.Result = FindPathOutput::ResultType::InvalidHexes;
        return output;
    }

    if (!input.CheckStop || input.CheckTarget) {
        return FindRoute(input);
    }

    if (HasRoomToStop(input)) {
        FindPathOutput output {FindRoute(input)};

        if (output.Result != FindPathOutput::ResultType::NoWay) {
            return output;
        }
    }

    // Goals without room are traded for the hexes nearest to them on foot that have some, chosen before the search
    // starts, and so are the goals left when those with room lie behind a wall
    vector<mpos> stop_hexes {FindStopHexes(input)};

    if (stop_hexes.empty()) {
        FindPathOutput output {};
        output.Result = FindPathOutput::ResultType::NoWay;
        return output;
    }

    int32_t stop_cut {0};

    for (mpos stop_hex : stop_hexes) {
        stop_cut = std::max(stop_cut, GeometryHelper::GetDistance(stop_hex, input.ToHex));
    }

    return FindRoute(FindPathInput {
        .FromHex = input.FromHex,
        .FromHexOffset = input.FromHexOffset,
        .ToHex = input.ToHex,
        .ToHexOffset = input.ToHexOffset,
        .MapSize = input.MapSize,
        .MaxLength = input.MaxLength,
        .EnclosureProbeLimit = input.EnclosureProbeLimit,
        .CritterDetour = input.CritterDetour,
        .Cut = stop_cut,
        .Multihex = input.Multihex,
        .FreeMovement = input.FreeMovement,
        .CheckHex = [&input](mpos hex) -> HexBlockResult { return input.CheckHex(hex); },
        .CheckStop = [&stop_hexes](mpos hex) -> bool { return std::ranges::find(stop_hexes, hex) != stop_hexes.end(); },
    });
}

static auto FindRoute(const FindPathInput& input) -> FindPathOutput
{
    FindPathOutput output {};
    msize map_size {input.MapSize};

    if (IsPathGoal(input, input.FromHex) && (!input.CheckStop || input.CheckStop(input.FromHex))) {
        output.Result = FindPathOutput::ResultType::AlreadyHere;
        output.NewToHex = input.FromHex;
        return output;
    }

    // A goal further than the limit in a straight line needs no search to be refused
    if (GetStepsToGoal(input, input.FromHex) > input.MaxLength) {
        output.Result = FindPathOutput::ResultType::TooFar;
        return output;
    }

    PathSearch search {input};
    output.Result = search.Run();

    if (output.Result != FindPathOutput::ResultType::Ok) {
        return output;
    }

    mpos to_hex {search.GetGoal()};
    vector<mdir> raw_steps {};

    if (!search.Backtrack(raw_steps)) {
        output.Result = FindPathOutput::ResultType::BacktraceError;
        return output;
    }

    // Compile steps with control points
    if (input.FreeMovement) {
        // What the search paid to enter each hex of its route: a straightened stretch may not cost more than the route
        // it replaces, or a short line through a critter would undo the detour the search went to
        vector<int64_t> raw_prices_sum {};
        raw_prices_sum.reserve(raw_steps.size() + 1);
        raw_prices_sum.emplace_back(0);

        mpos raw_hex {input.FromHex};

        for (mdir raw_dir : raw_steps) {
            GeometryHelper::MoveHexByDir(raw_hex, raw_dir, map_size);

            auto raw_price {search.GetEntryPrice(raw_hex, raw_dir)};
            FO_VERIFY_AND_THROW(raw_price.has_value(), "Pathfinding route enters a blocked hex", raw_hex, raw_dir);

            raw_prices_sum.emplace_back(raw_prices_sum.back() + raw_price.value());
        }

        mpos trace_hex {input.FromHex};
        size_t trace_index {0};

        while (true) {
            mpos trace_hex2 {to_hex};

            for (int32_t i {numeric_cast<int32_t>(raw_steps.size()) - 1}; i >= 0; i--) {
                LineTracer tracer {trace_hex, trace_hex2, 0.0f, map_size};
                mpos next_hex {trace_hex};
                small_vector<mdir, 64> direct_steps {};
                int64_t line_price {0};
                bool failed {false};

                while (true) {
                    auto dir {tracer.GetNextHex(next_hex)};

                    if (!dir.has_value()) {
                        failed = true;
                        break;
                    }

                    direct_steps.emplace_back(dir.value());

                    if (next_hex == trace_hex2) {
                        break;
                    }

                    auto price {search.GetEntryPrice(next_hex, dir.value())};

                    if (!price.has_value()) {
                        failed = true;
                        break;
                    }

                    line_price += price.value();
                }

                // The last hex of the line is a hex of the route, entered at the price the route paid for it
                if (!failed && numeric_cast<size_t>(i) > trace_index) {
                    int64_t last_price {raw_prices_sum[numeric_cast<size_t>(i) + 1] - raw_prices_sum[numeric_cast<size_t>(i)]};
                    failed = line_price + last_price > raw_prices_sum[numeric_cast<size_t>(i) + 1] - raw_prices_sum[trace_index];
                }

                if (failed) {
                    FO_VERIFY_AND_THROW(i > 0, "I must be positive", i);
                    GeometryHelper::MoveHexByDir(trace_hex2, raw_steps[numeric_cast<size_t>(i)].reverse(), map_size);
                    continue;
                }

                for (const auto& ds : direct_steps) {
                    output.Steps.emplace_back(ds);
                }

                output.ControlSteps.emplace_back(numeric_cast<uint16_t>(output.Steps.size()));

                trace_hex = trace_hex2;
                trace_index = numeric_cast<size_t>(i) + 1;
                break;
            }

            if (trace_hex2 == to_hex) {
                break;
            }
        }
    }
    else {
        for (size_t i {0}; i < raw_steps.size(); i++) {
            auto cur_dir {raw_steps[i]};
            output.Steps.emplace_back(cur_dir);

            for (size_t j {i + 1}; j < raw_steps.size(); j++) {
                if (raw_steps[j] == cur_dir) {
                    output.Steps.emplace_back(cur_dir);
                    i++;
                }
                else {
                    break;
                }
            }

            output.ControlSteps.emplace_back(numeric_cast<uint16_t>(output.Steps.size()));
        }
    }

    FO_VERIFY_AND_THROW(!output.Steps.empty(), "Pathfinding produced no movement steps for an otherwise successful path", input.FromHex, input.ToHex, input.Cut);
    FO_VERIFY_AND_THROW(!output.ControlSteps.empty(), "Pathfinding produced no control steps for an otherwise successful path", input.FromHex, input.ToHex, output.Steps.size());

    output.Result = FindPathOutput::ResultType::Ok;
    output.NewToHex = to_hex;

    if (input.FreeMovement) {
        mpos target_hex {input.CheckTarget ? output.NewToHex : input.ToHex};
        ipos16 target_hex_offset {input.CheckTarget ? ipos16 {} : input.ToHexOffset};
        auto end_offset {PathFinding::EvaluateFreeMovementEndOffset(output.NewToHex, target_hex, target_hex_offset)};
        output.EndHexOffset = end_offset.value_or(input.FromHexOffset);
    }

    return output;
}

auto PathFinding::FindNearestHexes(const_span<mpos> from_hexes, msize map_size, int32_t max_steps, const function<bool(mpos)>& can_enter, const function<bool(mpos)>& is_wanted) -> vector<mpos>
{
    vector<mpos> flood {from_hexes.begin(), from_hexes.end()};
    unordered_set<mpos> visited {from_hexes.begin(), from_hexes.end()};
    vector<mpos> nearest_hexes {};
    size_t flood_index {0};

    for (int32_t step {0}; step < max_steps && nearest_hexes.empty(); step++) {
        size_t step_end {flood.size()};

        for (; flood_index < step_end; flood_index++) {
            mpos hex {flood[flood_index]};

            for (int32_t dir_value {0}; dir_value < GameSettings::MAP_DIR_COUNT; dir_value++) {
                ipos32 raw_next_hex {ipos32 {hex.x, hex.y}};
                GeometryHelper::MoveHexByDirUnsafe(raw_next_hex, hdir(dir_value));

                if (!map_size.is_valid_pos(raw_next_hex)) {
                    continue;
                }

                mpos next_hex {map_size.from_raw_pos(raw_next_hex)};

                if (!visited.emplace(next_hex).second || !can_enter(next_hex)) {
                    continue;
                }

                flood.emplace_back(next_hex);

                if (is_wanted(next_hex)) {
                    nearest_hexes.emplace_back(next_hex);
                }
            }
        }
    }

    return nearest_hexes;
}

auto PathFinding::FindReachable(const FindReachableInput& input) -> vector<mpos>
{
    FO_TRACE_ZONE(Map);

    msize map_size {input.MapSize};
    vector<mpos> reachable {};

    if (!map_size.is_valid_pos(input.FromHex)) {
        return reachable;
    }

    unordered_set<mpos> targets_left {};
    targets_left.reserve(input.TargetHexes.size());

    for (mpos target_hex : input.TargetHexes) {
        if (map_size.is_valid_pos(target_hex)) {
            targets_left.emplace(target_hex);
        }
    }

    // The flood expands hexes fewer than MaxLength steps out, so it touches none past MaxLength
    PathSearchGrid grid {map_size, input.FromHex, numeric_cast<int64_t>(std::max(input.MaxLength, 0))};
    vector<mpos> flood {};
    flood.emplace_back(input.FromHex);
    grid.GetCell(input.FromHex).Reached = true;
    targets_left.erase(input.FromHex);

    // Hexes are expanded in the order they were reached, so each is reached by its fewest steps
    for (size_t i {0}; i < flood.size() && !targets_left.empty(); i++) {
        mpos hex {flood[i]};
        int32_t steps {grid.GetCell(hex).Steps};

        if (steps >= input.MaxLength) {
            continue;
        }

        for (int32_t dir_value {0}; dir_value < GameSettings::MAP_DIR_COUNT; dir_value++) {
            ipos32 raw_next_hex {ipos32 {hex.x, hex.y}};
            GeometryHelper::MoveHexByDirUnsafe(raw_next_hex, hdir(dir_value));

            if (!map_size.is_valid_pos(raw_next_hex)) {
                continue;
            }

            mpos next_hex {map_size.from_raw_pos(raw_next_hex)};
            PathSearchCell& next_cell {grid.GetCell(next_hex)};

            if (next_cell.Reached) {
                continue;
            }

            // A blocked hex is refused to every neighbour, so the map is asked about it once
            if (next_cell.Answer == 0) {
                next_cell.Answer = numeric_cast<uint8_t>(static_cast<int8_t>(input.CheckHex(next_hex)) + 2);
            }

            if (static_cast<HexBlockResult>(next_cell.Answer - 2) == HexBlockResult::Blocked) {
                continue;
            }

            next_cell.Reached = true;
            next_cell.Steps = steps + 1;
            flood.emplace_back(next_hex);
            targets_left.erase(next_hex);
        }
    }

    for (mpos target_hex : input.TargetHexes) {
        if (!map_size.is_valid_pos(target_hex)) {
            continue;
        }

        nptr<const PathSearchCell> cell {grid.FindCell(target_hex)};

        if (cell && cell->Reached) {
            reachable.emplace_back(target_hex);
        }
    }

    return reachable;
}

auto PathFinding::TraceLine(const TraceLineInput& input) -> TraceLineOutput
{
    FO_TRACE_ZONE(Map);

    TraceLineOutput output {};

    int32_t dist {input.MaxDist != 0 ? input.MaxDist : GeometryHelper::GetDistance(input.StartHex, input.TargetHex)};
    auto tracer {LineTracer(input.StartHex, input.TargetHex, input.Angle, input.MapSize)};
    mpos next_hex {input.StartHex};
    mpos prev_hex {next_hex};
    bool last_passed_ok {false};

    for (int32_t i {0};; i++) {
        if (i >= dist) {
            output.FullyTraced = true;
            break;
        }

        if (!tracer.GetNextHex(next_hex).has_value()) {
            break;
        }

        if (input.CheckLastMovable && !last_passed_ok) {
            if (input.IsHexMovable && input.IsHexMovable(next_hex)) {
                output.LastMovable = next_hex;
                output.HasLastMovable = true;
            }
            else {
                last_passed_ok = true;
            }
        }

        if (input.IsHexBlocked(next_hex)) {
            break;
        }

        prev_hex = next_hex;
    }

    output.PreBlock = prev_hex;
    output.Block = next_hex;
    return output;
}

auto PathFinding::TraceDirection(const TraceDirectionInput& input) -> TraceDirectionOutput
{
    FO_TRACE_ZONE(Map);

    FO_VERIFY_AND_THROW(input.MaxSteps >= 0, "Direction trace step limit is negative", input.MaxSteps);
    FO_VERIFY_AND_THROW(input.MapSize.is_valid_pos(input.StartHex), "Direction trace starts outside the map", input.StartHex, input.MapSize);
    FO_VERIFY_AND_THROW(input.MapSize.is_valid_pos(input.RayHex), "Direction trace ray anchor lies outside the map", input.RayHex, input.MapSize);

    TraceDirectionOutput output {};
    float32_t angle {numeric_cast<float32_t>(input.Dir.angle())};
    DirectionLine line {MakeDirectionLine(input.RayHex, input.RayHexOffset, angle)};
    mpos cur_hex {input.StartHex};

    while (std::cmp_less(output.Steps.size(), input.MaxSteps)) {
        optional<mdir> line_dir {FindDirectionLineStep(cur_hex, line, angle, input.MapSize)};

        if (line_dir.has_value()) {
            mpos next_hex {cur_hex};
            bool moved {GeometryHelper::MoveHexByDir(next_hex, line_dir.value(), input.MapSize)};
            FO_VERIFY_AND_THROW(moved, "Direction trace line step left the map", cur_hex, line_dir.value());

            if (IsDirectionStepPassable(next_hex, line_dir.value(), input)) {
                output.Steps.emplace_back(line_dir.value());
                cur_hex = next_hex;
                continue;
            }
        }

        if (!input.Slide) {
            break;
        }

        optional<mdir> side_dir {FindDirectionSideStep(cur_hex, angle, input)};

        if (!side_dir.has_value()) {
            break;
        }

        // The drawn path turns at hex centres, so the run before the side step and the side step itself are segments
        CloseDirectionSegment(output);
        bool moved {GeometryHelper::MoveHexByDir(cur_hex, side_dir.value(), input.MapSize)};
        FO_VERIFY_AND_THROW(moved, "Direction trace side step left the map", cur_hex, side_dir.value());
        output.Steps.emplace_back(side_dir.value());
        CloseDirectionSegment(output);
        output.Slid = true;

        // A parallel line through the hex the side step reached; it slides again for as long as the obstacle keeps blocking
        line = MakeDirectionLine(cur_hex, {}, angle);
    }

    CloseDirectionSegment(output);

    if (!output.Steps.empty() && !output.Slid) {
        output.EndHexOffset = EvaluateLineEndOffset(line, cur_hex);
    }

    return output;
}

auto PathFinding::EvaluateFreeMovementEndOffset(mpos new_to_hex, mpos to_hex, ipos16 to_hex_offset) -> optional<ipos16>
{
    // Work in map pixel space with the final hex center as the origin.
    // C = final hex center -> target hex center; the real target adds the target's own sub-hex offset
    ipos32 center_to_hex {GeometryHelper::GetHexOffset(new_to_hex, to_hex)};
    float32_t target_x {numeric_cast<float32_t>(center_to_hex.x + to_hex_offset.x)};
    float32_t target_y {numeric_cast<float32_t>(center_to_hex.y + to_hex_offset.y)};

    // Distance uses the camera Y projection (same metric as MovingContext segment distances)
    float32_t y_proj {GeometryHelper::GetYProj()};
    float32_t target_proj_y {target_y * y_proj};
    float32_t target_len {std::sqrt(target_x * target_x + target_proj_y * target_proj_y)};

    constexpr float32_t min_len {0.5f};

    if (target_len < min_len) {
        // Already on the target
        return std::nullopt;
    }

    // Gap to preserve = continuous distance between the final hex center and the target hex center (the "cut" gap)
    float32_t gap_x {numeric_cast<float32_t>(center_to_hex.x)};
    float32_t gap_proj_y {numeric_cast<float32_t>(center_to_hex.y) * y_proj};
    float32_t gap_len {std::sqrt(gap_x * gap_x + gap_proj_y * gap_proj_y)};

    // Stand at gap_len from the real target, on the final-hex side of it
    float32_t factor {1.0f - gap_len / target_len};
    int32_t ox {iround<int32_t>(factor * target_x)};
    int32_t oy {iround<int32_t>(factor * target_y)};

    constexpr int32_t half_w {GameSettings::MAP_HEX_WIDTH / 2};
    constexpr int32_t half_h {GameSettings::MAP_HEX_HEIGHT / 2};

    int16_t clamped_ox {numeric_cast<int16_t>(std::clamp(ox, -half_w, half_w))};
    int16_t clamped_oy {numeric_cast<int16_t>(std::clamp(oy, -half_h, half_h))};
    return ipos16 {clamped_ox, clamped_oy};
}

PathSearch::PathSearch(const FindPathInput& input) :
    _input {&input},
    _grid {input.MapSize, input.FromHex, GetSearchReach(input)},
    _checkHexOnce {[this](mpos hex) -> HexBlockResult { return CheckHexOnce(hex); }},
    _lineStart {GetPlanePos(input.FromHex)}
{
    if (!input.CheckTarget) {
        ipos32 to_pos {GetPlanePos(input.ToHex)};
        _line = ipos32 {to_pos.x - _lineStart.x, to_pos.y - _lineStart.y};
    }
}

auto PathSearch::Run() -> FindPathOutput::ResultType
{
    // A route stops in a crowd only when the goal ring holds nothing else, which its own few hexes tell before the
    // first step; a multi-target search has no ring to look at and takes its targets as they are
    _critterGoalAllowed = _input->CheckTarget || DoesEveryGoalHoldCritter();

    PathSearchCell& start {_grid.GetCell(_input->FromHex)};
    start.Reached = true;
    _reached = 1;
    _open.Push(GetStepsToGoal(*_input, _input->FromHex), _input->FromHex);

    bool enclosure_probed {_input->CheckTarget || _input->EnclosureProbeLimit <= 0};
    bool goal_found {false};
    int64_t goal_cost {0};
    int64_t goal_deviation {0};

    while (!_open.IsEmpty()) {
        PathSearchNode node {_open.Pop()};
        PathSearchCell& cell {_grid.GetCell(node.Hex)};

        // A cheaper entry for the same hex always comes out first, so a hex already closed means a stale entry
        if (cell.Closed) {
            continue;
        }

        // Past the cheapest goal the search still settles every hex as cheap, so the route traced back chooses
        // among all the cheapest routes and not only among the ones reached first
        if (goal_found && node.Estimate > goal_cost) {
            break;
        }

        cell.Closed = true;
        int64_t cost {cell.Cost};
        int32_t steps {cell.Steps};

        if (IsGoal(node.Hex)) {
            // Of the cheapest goals, the one nearest the straight line to the target
            int64_t deviation {GetDeviation(node.Hex)};

            if (!goal_found || deviation < goal_deviation) {
                _goal = node.Hex;
                goal_cost = cost;
                goal_deviation = deviation;
                goal_found = true;
            }

            continue;
        }

        Expand(node.Hex, cost, steps);

        // Only a search that has already outgrown the budget pays for flooding back from the target
        if (!goal_found && !enclosure_probed && _reached > numeric_cast<size_t>(_input->EnclosureProbeLimit)) {
            enclosure_probed = true;

            if (IsTargetWalledOff()) {
                return FindPathOutput::ResultType::NoWay;
            }
        }
    }

    if (goal_found) {
        return FindPathOutput::ResultType::Ok;
    }

    return _cutByLength ? FindPathOutput::ResultType::TooFar : FindPathOutput::ResultType::NoWay;
}

// Walks back from the goal over reached hexes whose cost leads exactly to the next one, preferring at every step
// the hex nearest the straight line back to the start, so of all the cheapest routes the straightest is taken
auto PathSearch::Backtrack(vector<mdir>& raw_steps) -> bool
{
    msize map_size {_input->MapSize};
    mpos cur_hex {_goal};
    int32_t cur_steps {_grid.GetCell(_goal).Steps};
    int64_t cur_cost {_grid.GetCell(_goal).Cost};
    float32_t base_angle {GeometryHelper::GetDirAngle(_goal, _input->FromHex)};
    raw_steps.resize(numeric_cast<size_t>(cur_steps));

    while (cur_steps > 0) {
        mdir best_step_dir {};
        mpos best_step_hex {};
        int64_t best_step_cost {0};
        bool step_ok {false};
        float32_t best_step_angle_diff {0.0f};

        for (int32_t dir_value {0}; dir_value < GameSettings::MAP_DIR_COUNT; dir_value++) {
            mdir dir {hdir(dir_value)};
            ipos32 step_raw_hex {cur_hex.x, cur_hex.y};
            GeometryHelper::MoveHexByDirUnsafe(step_raw_hex, dir.reverse());

            if (!map_size.is_valid_pos(step_raw_hex)) {
                continue;
            }

            mpos step_hex {map_size.from_raw_pos(step_raw_hex)};
            nptr<const PathSearchCell> step_cell {_grid.FindCell(step_hex)};

            if (!step_cell || !step_cell->Reached || step_cell->Steps != cur_steps - 1) {
                continue;
            }

            int64_t step_cost {step_cell->Cost};
            HexBlockResult block {CheckEntry(cur_hex, dir)};

            if (block == HexBlockResult::Blocked || step_cost + GetEntryCost(*_input, block) != cur_cost) {
                continue;
            }

            float32_t angle {GeometryHelper::GetDirAngle(step_hex, _input->FromHex)};
            float32_t angle_diff {GeometryHelper::GetDirAngleDiff(base_angle, angle)};

            if (!step_ok || angle_diff < best_step_angle_diff) {
                best_step_dir = dir;
                best_step_hex = step_hex;
                best_step_cost = step_cost;
                best_step_angle_diff = angle_diff;
                step_ok = true;
            }
        }

        if (!step_ok) {
            return false;
        }

        raw_steps[numeric_cast<size_t>(cur_steps - 1)] = best_step_dir;
        cur_hex = best_step_hex;
        cur_cost = best_step_cost;
        cur_steps--;
    }

    return true;
}

// What entering a hex from that side costs a straightened stretch, reached by the search or not; nothing when the mover cannot enter
auto PathSearch::GetEntryPrice(mpos hex, mdir dir) -> optional<int64_t>
{
    HexBlockResult block {CheckEntry(hex, dir)};

    if (block == HexBlockResult::Blocked) {
        return std::nullopt;
    }

    return GetEntryCost(*_input, block);
}

auto PathSearch::GetDeviation(mpos hex) const -> int64_t
{
    ipos32 hex_pos {GetPlanePos(hex)};
    int64_t dx {hex_pos.x - _lineStart.x};
    int64_t dy {hex_pos.y - _lineStart.y};

    return std::abs(dx * _line.y - dy * _line.x);
}

// A goal that holds a critter is walked through like any critter unless no goal is free of one: a route stops beside
// a crowd, and in it only when nothing else within Cut can be stood on
auto PathSearch::IsGoal(mpos hex) -> bool
{
    if (!IsPathGoal(*_input, hex) || (_input->CheckStop && !_input->CheckStop(hex))) {
        return false;
    }

    return _critterGoalAllowed || CheckHexOnce(hex) != HexBlockResult::DeferCritter;
}

auto PathSearch::CheckEntry(mpos hex, mdir dir) -> HexBlockResult
{
    // A footprint takes different hexes depending on the side it enters from, so only single hexes are cached
    if (_input->Multihex != 0) {
        return PathFinding::CheckHexWithMultihex(hex, dir, _input->Multihex, _input->MapSize, _checkHexOnce);
    }

    return CheckHexOnce(hex);
}

auto PathSearch::CheckHexOnce(mpos hex) -> HexBlockResult
{
    PathSearchCell& cell {_grid.GetCell(hex)};

    if (cell.Answer == 0) {
        cell.Answer = numeric_cast<uint8_t>(static_cast<int8_t>(_input->CheckHex(hex)) + 2);
    }

    return static_cast<HexBlockResult>(cell.Answer - 2);
}

void PathSearch::Expand(mpos hex, int64_t cost, int32_t steps)
{
    msize map_size {_input->MapSize};

    for (int32_t dir_value {0}; dir_value < GameSettings::MAP_DIR_COUNT; dir_value++) {
        mdir dir {hdir(dir_value)};
        ipos32 raw_next_hex {ipos32 {hex.x, hex.y}};
        GeometryHelper::MoveHexByDirUnsafe(raw_next_hex, dir);

        if (!map_size.is_valid_pos(raw_next_hex)) {
            continue;
        }

        mpos next_hex {map_size.from_raw_pos(raw_next_hex)};
        int32_t next_index {_grid.GetCellIndex(next_hex)};

        if (_grid.GetCell(next_index).Closed) {
            continue;
        }

        HexBlockResult block {CheckEntry(next_hex, dir)};

        if (block == HexBlockResult::Blocked) {
            continue;
        }

        int64_t next_cost {cost + GetEntryCost(*_input, block)};
        PathSearchCell& next_cell {_grid.GetCell(next_index)};

        if (next_cell.Reached && next_cell.Cost <= next_cost) {
            continue;
        }

        int32_t remaining {GetStepsToGoal(*_input, next_hex)};

        if (int64_t {steps} + 1 + remaining > _input->MaxLength) {
            _cutByLength = true;
            continue;
        }

        if (!next_cell.Reached) {
            next_cell.Reached = true;
            _reached++;
        }

        next_cell.Cost = next_cost;
        next_cell.Steps = steps + 1;
        _open.Push(next_cost + remaining, next_hex);
    }
}

// True when every goal a route may end on is blocked or holds a critter, and at least one holds one. A goal free of
// critters, or a gag the mover may open, ends the check at the first such hex
auto PathSearch::DoesEveryGoalHoldCritter() -> bool
{
    if (_input->Cut < 0) {
        return false;
    }

    int32_t goal_hexes {GeometryHelper::HexesInRadius(_input->Cut)};
    bool critter_found {false};

    for (int32_t i {0}; i < goal_hexes; i++) {
        mpos goal_hex {_input->ToHex};

        if (!GeometryHelper::MoveHexAroundAway(goal_hex, i, _input->MapSize) || (_input->CheckStop && !_input->CheckStop(goal_hex))) {
            continue;
        }

        HexBlockResult block {CheckHexOnce(goal_hex)};

        if (block == HexBlockResult::Passable || block == HexBlockResult::DeferGag) {
            return false;
        }

        critter_found = critter_found || block == HexBlockResult::DeferCritter;
    }

    return critter_found;
}

// Floods back from the goal within the probe budget over every hex the search could ever enter, deferred gags
// and critters included and multihex footprints ignored, so a goal side that closes first cannot be reached
auto PathSearch::IsTargetWalledOff() -> bool
{
    msize map_size {_input->MapSize};
    size_t limit {numeric_cast<size_t>(_input->EnclosureProbeLimit)};
    int32_t goal_hexes {GeometryHelper::HexesInRadius(std::max(_input->Cut, 0))};

    if (numeric_cast<size_t>(goal_hexes) > limit) {
        return false;
    }

    vector<mpos> region {};
    region.reserve(limit);

    for (int32_t i {0}; i < goal_hexes; i++) {
        mpos goal_hex {_input->ToHex};

        if (!GeometryHelper::MoveHexAroundAway(goal_hex, i, map_size) || (_input->CheckStop && !_input->CheckStop(goal_hex))) {
            continue;
        }

        if (!VisitProbeHex(goal_hex, region)) {
            return false;
        }
    }

    for (size_t i {0}; i < region.size(); i++) {
        mpos cur_hex {region[i]};

        for (int32_t dir_value {0}; dir_value < GameSettings::MAP_DIR_COUNT; dir_value++) {
            ipos32 raw_hex {ipos32 {cur_hex.x, cur_hex.y}};
            GeometryHelper::MoveHexByDirUnsafe(raw_hex, hdir(dir_value));

            if (map_size.is_valid_pos(raw_hex) && !VisitProbeHex(map_size.from_raw_pos(raw_hex), region)) {
                return false;
            }
        }

        if (region.size() > limit) {
            return false;
        }
    }

    return true;
}

// Answers false when the hex was reached by the search, which proves the goal side is not closed off
auto PathSearch::VisitProbeHex(mpos hex, vector<mpos>& region) -> bool
{
    if (!_grid.IsInside(hex)) {
        if (_probedOutside.emplace(hex).second && _input->CheckHex(hex) != HexBlockResult::Blocked) {
            region.emplace_back(hex);
        }

        return true;
    }

    PathSearchCell& cell {_grid.GetCell(hex)};

    if (cell.Reached) {
        return false;
    }
    if (cell.Probed) {
        return true;
    }

    cell.Probed = true;

    if (CheckHexOnce(hex) != HexBlockResult::Blocked) {
        region.emplace_back(hex);
    }

    return true;
}

void PathOpenList::Push(int64_t estimate, mpos hex)
{
    if (_order == 0) {
        _front = estimate;
    }

    FO_VERIFY_AND_THROW(estimate >= _front, "Path search estimate fell below the one taken last", estimate, _front);

    PathSearchNode node {.Estimate = estimate, .Order = _order++, .Hex = hex};

    if (estimate < _front + OPEN_BUCKETS) {
        _buckets[GetBucket(estimate)].emplace_back(node);
        _bucketed++;
    }
    else {
        _later.emplace_back(node);
        std::ranges::push_heap(_later, IsNodeAfter);
    }
}

auto PathOpenList::Pop() -> PathSearchNode
{
    FO_VERIFY_AND_THROW(!IsEmpty(), "Path search open list popped while empty");

    while (true) {
        auto& bucket {_buckets[GetBucket(_front)]};

        if (_frontRead < bucket.size()) {
            _bucketed--;
            return bucket[_frontRead++];
        }

        bucket.clear();
        _frontRead = 0;

        // A costlier tier starts where its cheapest entry is, not one bucket at a time
        if (_bucketed == 0) {
            _front = _later.front().Estimate;
        }
        else {
            _front++;
        }

        AdmitLater();
    }
}

void PathOpenList::AdmitLater()
{
    while (!_later.empty() && _later.front().Estimate < _front + OPEN_BUCKETS) {
        std::ranges::pop_heap(_later, IsNodeAfter);
        _buckets[GetBucket(_later.back().Estimate)].emplace_back(_later.back());
        _later.pop_back();
        _bucketed++;
    }
}

PathSearchGrid::PathSearchGrid(msize map_size, mpos start, int64_t reach)
{
    FO_VERIFY_AND_THROW(reach >= 0, "Path search reach is negative", reach);

    int64_t left {std::max(numeric_cast<int64_t>(start.x) - reach, int64_t {0})};
    int64_t top {std::max(numeric_cast<int64_t>(start.y) - reach, int64_t {0})};
    int64_t right {std::min(numeric_cast<int64_t>(start.x) + reach, numeric_cast<int64_t>(map_size.width) - 1)};
    int64_t bottom {std::min(numeric_cast<int64_t>(start.y) + reach, numeric_cast<int64_t>(map_size.height) - 1)};
    _left = numeric_cast<int32_t>(left);
    _top = numeric_cast<int32_t>(top);
    _width = numeric_cast<int32_t>(right - left + 1);
    _height = numeric_cast<int32_t>(bottom - top + 1);
    _blocksPerRow = (_width + SEARCH_BLOCK_SIDE - 1) >> SEARCH_BLOCK_SHIFT;

    int32_t block_rows {(_height + SEARCH_BLOCK_SIDE - 1) >> SEARCH_BLOCK_SHIFT};
    _blockIndex.assign(numeric_cast<size_t>(checked_mul(numeric_cast<int64_t>(_blocksPerRow), numeric_cast<int64_t>(block_rows))), -1);
}

auto PathSearchGrid::FindCell(mpos hex) const -> nptr<const PathSearchCell>
{
    if (!IsInside(hex)) {
        return nullptr;
    }

    int32_t block {_blockIndex[GetBlockSlot(hex)]};

    if (block < 0) {
        return nullptr;
    }

    return &_cells[numeric_cast<size_t>(GetCellSlot(block, hex))];
}

auto PathSearchGrid::GetCellIndex(mpos hex) -> int32_t
{
    FO_VERIFY_AND_THROW(IsInside(hex), "Path search left the window its reach allows", hex, _left, _top, _width, _height);

    int32_t& block {_blockIndex[GetBlockSlot(hex)]};

    if (block < 0) {
        block = numeric_cast<int32_t>(_cells.size()) / SEARCH_BLOCK_CELLS;
        _cells.resize(_cells.size() + numeric_cast<size_t>(SEARCH_BLOCK_CELLS));
    }

    return GetCellSlot(block, hex);
}

// A step moves each coordinate by at most one; past MaxLength a search looks one expansion and one straightened-line hex
// further, three multihex radii around an entered hex (reach plus perimeter) and two cuts around the goal
static auto GetSearchReach(const FindPathInput& input) -> int64_t
{
    int64_t max_length {numeric_cast<int64_t>(std::max(input.MaxLength, 0))};
    int64_t footprint {numeric_cast<int64_t>(std::max(input.Multihex, 0)) * 3};
    int64_t goal_ring {numeric_cast<int64_t>(std::max(input.Cut, 0)) * 2};

    return max_length + 2 + std::max(footprint, goal_ring);
}

static auto HasRoomToStop(const FindPathInput& input) -> bool
{
    int32_t goal_hexes {GeometryHelper::HexesInRadius(std::max(input.Cut, 0))};

    for (int32_t i {0}; i < goal_hexes; i++) {
        if (mpos goal_hex {input.ToHex}; GeometryHelper::MoveHexAroundAway(goal_hex, i, input.MapSize) && IsStopHex(input, goal_hex)) {
            return true;
        }
    }

    return false;
}

// The hexes a route may end on that are nearest on foot to the goals it cannot end on. A closed door parts them as a
// wall does, while critters, who come and go, do not
static auto FindStopHexes(const FindPathInput& input) -> vector<mpos>
{
    const function<HexBlockResult(mpos)>& check_ground {input.CheckGround ? input.CheckGround : input.CheckHex};
    int32_t goal_hexes {GeometryHelper::HexesInRadius(std::max(input.Cut, 0))};
    vector<mpos> standing_goals {};

    for (int32_t i {0}; i < goal_hexes; i++) {
        mpos goal_hex {input.ToHex};

        if (GeometryHelper::MoveHexAroundAway(goal_hex, i, input.MapSize) && CheckFootprint(input, check_ground, goal_hex) != HexBlockResult::Blocked && !IsStopHex(input, goal_hex)) {
            standing_goals.emplace_back(goal_hex);
        }
    }

    auto can_enter {[&input, &check_ground](mpos hex) -> bool {
        HexBlockResult block {CheckFootprint(input, check_ground, hex)};
        return block != HexBlockResult::Blocked && block != HexBlockResult::DeferGag;
    }};

    return PathFinding::FindNearestHexes(standing_goals, input.MapSize, STOP_SEARCH_STEPS, can_enter, [&input](mpos hex) -> bool { return IsStopHex(input, hex); });
}

static auto IsStopHex(const FindPathInput& input, mpos hex) -> bool
{
    return input.CheckStop(hex) && CheckFootprint(input, input.CheckHex, hex) != HexBlockResult::Blocked;
}

// The answer for a mover standing on the hex with its whole footprint, whichever side it came from
static auto CheckFootprint(const FindPathInput& input, const function<HexBlockResult(mpos)>& check_hex, mpos hex) -> HexBlockResult
{
    HexBlockResult worst {check_hex(hex)};
    int32_t footprint_hexes {GeometryHelper::HexesInRadius(std::max(input.Multihex, 0))};

    for (int32_t i {1}; i < footprint_hexes && worst != HexBlockResult::Blocked; i++) {
        mpos footprint_hex {hex};

        if (!GeometryHelper::MoveHexAroundAway(footprint_hex, i, input.MapSize)) {
            return HexBlockResult::Blocked;
        }

        HexBlockResult block {check_hex(footprint_hex)};

        if (block == HexBlockResult::Blocked || block == HexBlockResult::DeferGag || worst == HexBlockResult::Passable) {
            worst = block;
        }
    }

    return worst;
}

static auto IsPathGoal(const FindPathInput& input, mpos hex) -> bool
{
    if (input.CheckTarget) {
        return input.CheckTarget(hex);
    }

    return GeometryHelper::CheckDist(hex, input.ToHex, input.Cut);
}

// Steps still needed at the least, the A* estimate; a multi-target search has no single goal to measure to
static auto GetStepsToGoal(const FindPathInput& input, mpos hex) -> int32_t
{
    if (input.CheckTarget) {
        return 0;
    }

    return std::max(GeometryHelper::GetDistance(hex, input.ToHex) - input.Cut, 0);
}

static auto GetEntryCost(const FindPathInput& input, HexBlockResult block) -> int64_t
{
    switch (block) {
    case HexBlockResult::DeferGag:
        return 1 + GAG_DETOUR_STEPS;
    case HexBlockResult::DeferCritter:
        return int64_t {1} + std::max(input.CritterDetour, 0);
    default:
        return 1;
    }
}

// Hex centres on a plane where distances keep their proportions, as GetDirAngle measures them: odd columns sit
// half a row lower, so rows count in halves
static auto GetPlanePos(mpos hex) -> ipos32
{
    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        return ipos32 {hex.x, hex.y * 2 - hex.x % 2};
    }
    else {
        return ipos32 {hex.x, hex.y};
    }
}

static auto GetBucket(int64_t estimate) -> size_t
{
    return numeric_cast<size_t>(estimate & (OPEN_BUCKETS - 1));
}

static auto IsNodeAfter(const PathSearchNode& a, const PathSearchNode& b) -> bool
{
    if (a.Estimate != b.Estimate) {
        return a.Estimate > b.Estimate;
    }

    return a.Order > b.Order;
}

static auto MakeDirectionLine(mpos anchor_hex, ipos16 anchor_offset, float32_t angle) -> DirectionLine
{
    float32_t angle_rad {(angle - 90.0f) * DEG_TO_RAD_FLOAT};
    return DirectionLine {.AnchorHex = anchor_hex, .AnchorOffset = anchor_offset, .DirX = std::cos(angle_rad), .DirY = std::sin(angle_rad)};
}

static auto GetDistanceFromLine(const DirectionLine& line, mpos hex) -> float32_t
{
    ipos32 center {GeometryHelper::GetHexOffset(line.AnchorHex, hex)};
    float32_t dx {numeric_cast<float32_t>(center.x - line.AnchorOffset.x)};
    float32_t dy {numeric_cast<float32_t>(center.y - line.AnchorOffset.y) * GeometryHelper::GetYProj()};
    return std::abs(dx * line.DirY - dy * line.DirX);
}

// Of the directions either side of the angle, the one whose next hex centre lies closest to the line, so the steps hug
// it; a direction the angle runs exactly along stands alone. Whether that hex is free is the caller's question
static auto FindDirectionLineStep(mpos hex, const DirectionLine& line, float32_t angle, msize map_size) -> optional<mdir>
{
    constexpr float32_t bracket_angle {360.0f / static_cast<float32_t>(GameSettings::MAP_DIR_COUNT)};

    optional<mdir> best_dir {};
    float32_t best_distance {std::numeric_limits<float32_t>::max()};

    for (int32_t i {0}; i < GameSettings::MAP_DIR_COUNT; i++) {
        mdir dir {mdir(hdir(i))};

        if (GeometryHelper::GetDirAngleDiff(numeric_cast<float32_t>(dir.angle()), angle) >= bracket_angle) {
            continue;
        }

        mpos next_hex {hex};
        bool moved {GeometryHelper::MoveHexByDir(next_hex, dir, map_size)};

        if (!moved) {
            continue;
        }

        float32_t distance {GetDistanceFromLine(line, next_hex)};

        if (distance < best_distance) {
            best_dir = dir;
            best_distance = distance;
        }
    }

    return best_dir;
}

static auto IsDirectionStepPassable(mpos hex, mdir dir, const TraceDirectionInput& input) -> bool
{
    return PathFinding::CheckHexWithMultihex(hex, dir, input.Multihex, input.MapSize, input.CheckHex) == HexBlockResult::Passable;
}

// The free neighbour closest to the direction, and strictly under a right angle off it, so every step still advances
// along the direction and a trace can never walk back over hexes it came from
static auto FindDirectionSideStep(mpos hex, float32_t angle, const TraceDirectionInput& input) -> optional<mdir>
{
    optional<mdir> best_dir {};
    float32_t best_diff {90.0f};

    for (int32_t i {0}; i < GameSettings::MAP_DIR_COUNT; i++) {
        mdir dir {mdir(hdir(i))};
        float32_t diff {GeometryHelper::GetDirAngleDiff(numeric_cast<float32_t>(dir.angle()), angle)};

        if (diff >= best_diff) {
            continue;
        }

        mpos next_hex {hex};
        bool moved {GeometryHelper::MoveHexByDir(next_hex, dir, input.MapSize)};

        if (!moved || !IsDirectionStepPassable(next_hex, dir, input)) {
            continue;
        }

        best_dir = dir;
        best_diff = diff;
    }

    return best_dir;
}

// Projects the end hex centre onto the line and returns the map-pixel offset that puts the plan's last point on it
static auto EvaluateLineEndOffset(const DirectionLine& line, mpos end_hex) -> ipos16
{
    ipos32 end_center {GeometryHelper::GetHexOffset(line.AnchorHex, end_hex)};
    float32_t y_proj {GeometryHelper::GetYProj()};
    float32_t anchor_x {numeric_cast<float32_t>(line.AnchorOffset.x)};
    float32_t anchor_y {numeric_cast<float32_t>(line.AnchorOffset.y)};
    float32_t to_end_x {numeric_cast<float32_t>(end_center.x) - anchor_x};
    float32_t to_end_y {(numeric_cast<float32_t>(end_center.y) - anchor_y) * y_proj};
    float32_t along {to_end_x * line.DirX + to_end_y * line.DirY};
    int32_t ox {iround<int32_t>(anchor_x + along * line.DirX) - end_center.x};
    int32_t oy {iround<int32_t>(anchor_y + along * line.DirY / y_proj) - end_center.y};

    constexpr int32_t half_w {GameSettings::MAP_HEX_WIDTH / 2};
    constexpr int32_t half_h {GameSettings::MAP_HEX_HEIGHT / 2};

    int16_t clamped_ox {numeric_cast<int16_t>(std::clamp(ox, -half_w, half_w))};
    int16_t clamped_oy {numeric_cast<int16_t>(std::clamp(oy, -half_h, half_h))};
    return ipos16 {clamped_ox, clamped_oy};
}

static void CloseDirectionSegment(TraceDirectionOutput& output)
{
    uint16_t steps_count {numeric_cast<uint16_t>(output.Steps.size())};

    if (steps_count != 0 && (output.ControlSteps.empty() || output.ControlSteps.back() != steps_count)) {
        output.ControlSteps.emplace_back(steps_count);
    }
}

FO_END_NAMESPACE
