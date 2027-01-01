// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Movement.h"

FO_BEGIN_NAMESPACE

static constexpr timespan MIN_MOVEMENT_DURATION {std::chrono::nanoseconds {100}};
static constexpr size_t STEP_TIME_SEARCH_ITERATIONS {20};

static auto EvaluateWalkedPart(ipos32 start_offset, ipos32 segment_offset, ipos32 end_offset, float32_t normalized_dist) -> float64_t;

MovingContext::MovingContext(msize map_size, uint16_t speed, vector<mdir> steps, vector<uint16_t> control_steps, nanotime start_time, timespan offset_time, mpos start_hex, ipos16 start_hex_offset, ipos16 end_hex_offset) :
    _mapSize {map_size},
    _speed {speed},
    _steps {std::move(steps)},
    _controlSteps {std::move(control_steps)},
    _startTime {start_time},
    _offsetTime {offset_time},
    _startHex {start_hex},
    _startHexOffset {start_hex_offset},
    _endHexOffset {end_hex_offset}
{
    _elapsedTime = std::max(offset_time, timespan::zero);
    _enteredHex = start_hex;
    RecalculateMetrics();
}

MovingContext::MovingContext(const MovingContext& other) :
    refcounted(),
    _mapSize {other._mapSize},
    _speed {other._speed},
    _steps {other._steps},
    _controlSteps {other._controlSteps},
    _startTime {other._startTime},
    _offsetTime {other._offsetTime},
    _startHex {other._startHex},
    _endHex {other._endHex},
    _wholeTime {other._wholeTime},
    _wholeDist {other._wholeDist},
    _elapsedTime {other._elapsedTime},
    _enteredSteps {other._enteredSteps},
    _enteredHex {other._enteredHex},
    _leaseTime {other._leaseTime},
    _leaseWaitTime {other._leaseWaitTime},
    _speedChangeTime {other._speedChangeTime},
    _completed {other._completed},
    _completeReason {other._completeReason},
    _startHexOffset {other._startHexOffset},
    _endHexOffset {other._endHexOffset},
    _preBlockHex {other._preBlockHex},
    _blockHex {other._blockHex}
{
}

auto MovingContext::MakeSnapshot() const -> refcount_ptr<MovingContext>
{
    return safe_alloc::make_refcounted<MovingContext>(*this);
}

void MovingContext::RecalculateMetrics()
{
    auto metrics {EvaluateMetrics()};

    _endHex = metrics.EndHex;
    _wholeTime = metrics.WholeTime;
    _wholeDist = metrics.WholeDist;
}

auto MovingContext::GetRuntimeElapsedTime(nanotime current_time) const noexcept -> timespan
{
    timespan runtime_elapsed {std::max(current_time - _startTime + _offsetTime, timespan::zero)};

    if (_leaseTime > timespan::zero && runtime_elapsed > _leaseTime) {
        return _leaseTime;
    }

    return runtime_elapsed;
}

auto MovingContext::GetUnheldElapsedTime(nanotime current_time) const noexcept -> timespan
{
    return std::max(current_time - _startTime + _offsetTime, timespan::zero) + _leaseWaitTime;
}

auto MovingContext::GetRecordedTime(nanotime current_time) const noexcept -> timespan
{
    timespan unheld_time {GetUnheldElapsedTime(current_time)};

    return _speedChangeTime ? std::min(unheld_time, current_time - _speedChangeTime) : unheld_time;
}

auto MovingContext::GetElapsedTimeBefore(nanotime current_time, timespan ago) const noexcept -> timespan
{
    timespan last_time {_leaseTime > timespan::zero ? std::min(_leaseTime, _wholeTime) : _wholeTime};

    return std::clamp(GetUnheldElapsedTime(current_time) - ago, timespan::zero, last_time);
}

// The time a plan spends waiting at its lease is taken out of its clock, so a longer lease resumes it where it stood
auto MovingContext::HoldAtLease(nanotime current_time) noexcept -> timespan
{
    timespan clock_elapsed {std::max(current_time - _startTime + _offsetTime, timespan::zero)};

    if (_leaseTime > timespan::zero && clock_elapsed > _leaseTime) {
        _offsetTime -= clock_elapsed - _leaseTime;
        _leaseWaitTime += clock_elapsed - _leaseTime;
        return _leaseTime;
    }

    return clock_elapsed;
}

void MovingContext::EvaluateSegment(uint16_t control_step_begin, uint16_t control_step_end, mpos segment_start_hex, bool is_last, mpos& segment_end_hex, ipos32& offset, float32_t& dist) const
{
    FO_VERIFY_AND_THROW(control_step_begin <= control_step_end, "Movement control-step segment has inverted boundaries", control_step_begin, control_step_end, _controlSteps.size(), _steps.size());
    FO_VERIFY_AND_THROW(control_step_end <= _steps.size(), "Movement control-step segment ends past the stored movement steps", control_step_begin, control_step_end, _controlSteps.size(), _steps.size());

    segment_end_hex = segment_start_hex;

    for (uint16_t j {control_step_begin}; j < control_step_end; j++) {
        bool move_ok {GeometryHelper::MoveHexByDir(segment_end_hex, _steps[j], _mapSize)};
        FO_VERIFY_AND_THROW(move_ok, "Hex step moved past the map edge");
    }

    auto&& [ox, oy] {GeometryHelper::GetHexOffset(segment_start_hex, segment_end_hex)};

    if (control_step_begin == 0) {
        ox -= _startHexOffset.x;
        oy -= _startHexOffset.y;
    }
    if (is_last) {
        ox += _endHexOffset.x;
        oy += _endHexOffset.y;
    }

    // Squared in double, since a long segment's pixel offset squared exceeds int32
    float64_t fx {numeric_cast<float64_t>(ox)};
    float64_t proj_oy {numeric_cast<float64_t>(oy) * numeric_cast<float64_t>(GeometryHelper::GetYProj())};
    offset = {ox, oy};
    dist = numeric_cast<float32_t>(std::sqrt(fx * fx + proj_oy * proj_oy));
}

auto MovingContext::EvaluateRawProgress(timespan elapsed_time) const -> MovingRawProgress
{
    MovingRawProgress raw_progress {};
    raw_progress.Hex = _startHex;

    if (_steps.empty() || _controlSteps.empty() || _wholeTime <= timespan::zero || _wholeDist <= 0.0f) {
        return raw_progress;
    }

    float32_t normalized_time {std::clamp(elapsed_time.div<float32_t>(_wholeTime), 0.0f, 1.0f)};
    float32_t dist_pos {_wholeDist * normalized_time};
    float32_t cur_dist {0.0f};
    mpos next_start_hex {_startHex};
    uint16_t control_step_begin {0};

    for (size_t i {0}; i < _controlSteps.size(); i++) {
        mpos segment_end_hex {};
        ipos32 segment_offset {};
        float32_t dist {0.0f};
        EvaluateSegment(control_step_begin, _controlSteps[i], next_start_hex, i == _controlSteps.size() - 1, segment_end_hex, segment_offset, dist);
        float32_t clamped_dist {std::max(dist, 0.0001f)};

        if ((normalized_time < 1.0f && dist_pos >= cur_dist && dist_pos <= cur_dist + clamped_dist) || (normalized_time == 1.0f && i == _controlSteps.size() - 1)) {
            float32_t normalized_dist {std::clamp((dist_pos - cur_dist) / clamped_dist, 0.0f, 1.0f)};
            ipos32 start_offset {control_step_begin == 0 ? ipos32(_startHexOffset) : ipos32 {}};
            ipos32 end_offset {i == _controlSteps.size() - 1 ? ipos32(_endHexOffset) : ipos32 {}};
            float64_t walked_part {normalized_time < 1.0f ? EvaluateWalkedPart(start_offset, segment_offset, end_offset, normalized_dist) : 1.0};

            int32_t step_index {control_step_begin + iround<int32_t>(walked_part * numeric_cast<float64_t>(_controlSteps[i] - control_step_begin))};
            FO_VERIFY_AND_THROW(step_index >= numeric_cast<int32_t>(control_step_begin), "Interpolated movement step is before the current control-step segment", step_index, control_step_begin, _controlSteps[i], walked_part);
            FO_VERIFY_AND_THROW(step_index <= numeric_cast<int32_t>(_controlSteps[i]), "Interpolated movement step is after the current control-step segment", step_index, control_step_begin, _controlSteps[i], walked_part);

            mpos current_hex {next_start_hex};

            for (int32_t j {control_step_begin}; j < step_index; j++) {
                bool move_ok {GeometryHelper::MoveHexByDir(current_hex, _steps[numeric_cast<size_t>(j)], _mapSize)};
                FO_VERIFY_AND_THROW(move_ok, "Hex step moved past the map edge");
            }

            raw_progress.Hex = current_hex;
            raw_progress.SegmentStartHex = next_start_hex;
            raw_progress.SegmentOffset = segment_offset;
            raw_progress.FirstSegment = control_step_begin == 0;
            raw_progress.NormalizedDist = normalized_dist;
            raw_progress.WalkedSteps = numeric_cast<size_t>(step_index);
            raw_progress.Completed = normalized_time == 1.0f;
            raw_progress.Found = true;
            return raw_progress;
        }

        cur_dist += clamped_dist;
        raw_progress.Hex = segment_end_hex;
        raw_progress.WalkedSteps = _controlSteps[i];
        control_step_begin = _controlSteps[i];
        next_start_hex = segment_end_hex;
    }

    return raw_progress;
}

void MovingContext::ChangeSpeed(uint16_t speed, nanotime current_time)
{
    FO_VERIFY_AND_THROW(_speed != 0 && speed != 0, "Speed must be non-zero");

    timespan new_elapsed_time {RescaleMovementTime(_elapsedTime, _speed, speed)};
    timespan new_offset_time {RescaleMovementTime(GetRuntimeElapsedTime(current_time), _speed, speed)};
    timespan new_whole_time {std::max(RescaleMovementTime(_wholeTime, _speed, speed), MIN_MOVEMENT_DURATION)};
    timespan new_lease_time {_leaseTime > timespan::zero ? RescaleMovementTime(_leaseTime, _speed, speed) : timespan::zero};

    // The clock starts anew from here, so the wait it has not settled yet is settled first
    (void)HoldAtLease(current_time);

    _wholeTime = new_whole_time;
    _leaseTime = new_lease_time;
    _startTime = current_time;
    _offsetTime = new_offset_time;
    _elapsedTime = new_elapsed_time;
    _speed = speed;
    _speedChangeTime = current_time;
}

auto MovingContext::SetLeaseTime(timespan lease_time, nanotime current_time) -> timespan
{
    FO_VERIFY_AND_THROW(lease_time >= timespan::zero, "Movement lease must not be negative", lease_time);

    // The wait under the old lease is settled first, so a longer lease resumes from where the plan stood
    (void)HoldAtLease(current_time);
    _leaseTime = lease_time;
    return std::exchange(_leaseWaitTime, timespan::zero);
}

// The plan runs ahead by the given time from the next time update on: a late plan catching up with where it would be
void MovingContext::FastForward(timespan time)
{
    FO_VERIFY_AND_THROW(time >= timespan::zero, "Movement can only be fast-forwarded", time.milliseconds());

    _offsetTime += time;
}

void MovingContext::SetElapsedTime(timespan elapsed_time)
{
    FO_VERIFY_AND_THROW(elapsed_time >= timespan::zero && elapsed_time <= _wholeTime, "Movement progress is outside its route", elapsed_time.milliseconds(), _wholeTime.milliseconds());

    _elapsedTime = elapsed_time;
}

auto MovingContext::SetEnteredHex(mpos hex) -> bool
{
    size_t walked_steps {EvaluateRawProgress(_elapsedTime).WalkedSteps};
    optional<size_t> entered_steps {};
    size_t entered_steps_away {};
    mpos route_hex {_startHex};

    for (size_t i {0}; i <= _steps.size(); i++) {
        if (i != 0) {
            bool move_ok {GeometryHelper::MoveHexByDir(route_hex, _steps[i - 1], _mapSize)};
            FO_VERIFY_AND_THROW(move_ok, "Hex step moved past the map edge");
        }

        size_t steps_away {i > walked_steps ? i - walked_steps : walked_steps - i};

        if (route_hex == hex && (!entered_steps.has_value() || steps_away < entered_steps_away)) {
            entered_steps = i;
            entered_steps_away = steps_away;
        }
    }

    if (!entered_steps.has_value()) {
        return false;
    }

    _enteredSteps = entered_steps.value();
    _enteredHex = hex;
    return true;
}

void MovingContext::SetWholeTime(timespan whole_time)
{
    _wholeTime = std::max(whole_time, MIN_MOVEMENT_DURATION);
}

void MovingContext::Complete(MovingState reason) noexcept
{
    if (reason == MovingState::Success) {
        _elapsedTime = std::max(_wholeTime, _elapsedTime);
    }

    _completeReason = reason;
    _completed = true;
}

void MovingContext::SetBlockHexes(mpos pre_block_hex, mpos block_hex) noexcept
{
    _preBlockHex = pre_block_hex;
    _blockHex = block_hex;
}

void MovingContext::ValidateRuntimeState() const
{
    FO_VERIFY_AND_THROW(!_steps.empty(), "Moving context has no movement steps in runtime state", _startHex, _wholeTime, _wholeDist);
    FO_VERIFY_AND_THROW(!_controlSteps.empty(), "Moving context has no control steps in runtime state", _startHex, _steps.size(), _wholeTime, _wholeDist);
    FO_VERIFY_AND_THROW(_wholeTime > timespan::zero, "Whole time must be positive");
    FO_VERIFY_AND_THROW(_wholeDist > 0.0f, "Whole dist must be positive");
}

auto MovingContext::EvaluateMetrics() const -> MovingMetrics
{
    MovingMetrics metrics {};
    metrics.EndHex = _startHex;

    float32_t base_move_speed {numeric_cast<float32_t>(_speed)};
    mpos next_start_hex {_startHex};
    uint16_t control_step_begin {0};

    for (size_t i {0}; i < _controlSteps.size(); i++) {
        mpos segment_end_hex {};
        ipos32 segment_offset {};
        float32_t dist {0.0f};

        EvaluateSegment(control_step_begin, _controlSteps[i], next_start_hex, i == _controlSteps.size() - 1, segment_end_hex, segment_offset, dist);
        ignore_unused(segment_offset);

        metrics.WholeDist += dist;

        if (_speed != 0) {
            metrics.WholeTime += timespan {iround<int64_t>(numeric_cast<float64_t>(dist) / base_move_speed * 1000000000.0)};
        }

        metrics.EndHex = segment_end_hex;
        control_step_begin = _controlSteps[i];
        next_start_hex = segment_end_hex;
    }

    metrics.WholeDist = std::max(metrics.WholeDist, 0.0001f);

    if (_speed != 0) {
        metrics.WholeTime = std::max(metrics.WholeTime, MIN_MOVEMENT_DURATION);
    }

    return metrics;
}

auto MovingContext::EvaluateProjectedHex(timespan look_ahead) const -> mpos
{
    if (_steps.empty() || _controlSteps.empty() || _wholeTime <= timespan::zero || _wholeDist <= 0.0f) {
        return _endHex;
    }

    timespan remaining {std::max(_wholeTime - _elapsedTime, timespan::zero)};
    timespan advance {std::min(std::max(look_ahead, timespan::zero), remaining)};

    return EvaluateRawProgress(_elapsedTime + advance).Hex;
}

auto MovingContext::EvaluateNearestPathHex(mpos current_hex, mpos from_hex, mpos fallback_hex) const -> mpos
{
    mpos best_hex {fallback_hex};
    int32_t best_dist {GeometryHelper::GetDistance(from_hex, best_hex)};

    if (_steps.empty()) {
        int32_t end_dist {GeometryHelper::GetDistance(from_hex, _endHex)};

        if (end_dist < best_dist) {
            best_hex = _endHex;
            best_dist = end_dist;
        }

        int32_t current_dist {GeometryHelper::GetDistance(from_hex, current_hex)};

        if (current_dist < best_dist) {
            best_hex = current_hex;
        }

        return best_hex;
    }

    mpos hex {_startHex};
    bool use_path_point {hex == current_hex};

    for (auto step : _steps) {
        if (!GeometryHelper::MoveHexByDir(hex, step, _mapSize)) {
            break;
        }

        if (!use_path_point) {
            use_path_point = hex == current_hex;
            continue;
        }

        int32_t dist {GeometryHelper::GetDistance(from_hex, hex)};

        if (dist < best_dist) {
            best_dist = dist;
            best_hex = hex;

            if (best_dist == 0) {
                break;
            }
        }
    }

    return best_hex;
}

auto MovingContext::EvaluatePathHexes(mpos current_hex) const -> vector<mpos>
{
    vector<mpos> path_hexes {};

    if (_steps.empty()) {
        if (current_hex != _endHex) {
            path_hexes.emplace_back(current_hex);
            path_hexes.emplace_back(_endHex);
        }

        return path_hexes;
    }

    mpos hex {_startHex};
    bool include_hex {hex == current_hex};

    if (include_hex) {
        path_hexes.emplace_back(hex);
    }

    for (auto step : _steps) {
        if (!GeometryHelper::MoveHexByDir(hex, step, _mapSize)) {
            break;
        }

        if (!include_hex) {
            include_hex = hex == current_hex;
        }

        if (include_hex) {
            path_hexes.emplace_back(hex);
        }
    }

    return path_hexes;
}

auto MovingContext::EvaluateProgress() const -> MovingProgress
{
    auto raw_progress {EvaluateRawProgress(_elapsedTime)};
    return BuildProgress(raw_progress, raw_progress.Hex);
}

auto MovingContext::EvaluateProgress(mpos current_hex) const -> MovingProgress
{
    return BuildProgress(EvaluateRawProgress(_elapsedTime), current_hex);
}

auto MovingContext::EvaluateProgressAt(timespan elapsed_time) const -> MovingProgress
{
    auto raw_progress {EvaluateRawProgress(elapsed_time)};
    return BuildProgress(raw_progress, raw_progress.Hex);
}

auto MovingContext::EvaluateNearestHexPlace(mpos hex, timespan elapsed_time) const -> optional<MovingHexPlace>
{
    timespan place_time {std::clamp(elapsed_time, timespan::zero, _wholeTime)};
    auto progress {EvaluateProgressAt(place_time)};
    mpos drawn_hex {progress.Hex};
    ipos16 drawn_offset {progress.HexOffset};

    if (GeometryHelper::NormalizeHexOffset(drawn_hex, drawn_offset, _mapSize) && drawn_hex == hex) {
        return MovingHexPlace {.PlanTime = place_time, .HexOffset = drawn_offset, .WalkedSteps = progress.WalkedSteps};
    }

    size_t walked_steps {progress.WalkedSteps};
    size_t place_steps {walked_steps};
    optional<size_t> last_visit {};
    optional<size_t> next_visit {};
    mpos route_hex {_startHex};

    for (size_t i {0}; i <= _steps.size() && !next_visit.has_value(); i++) {
        if (i != 0) {
            bool move_ok {GeometryHelper::MoveHexByDir(route_hex, _steps[i - 1], _mapSize)};
            FO_VERIFY_AND_THROW(move_ok, "Hex step moved past the map edge");
        }

        if (route_hex == hex) {
            (i <= walked_steps ? last_visit : next_visit) = i;
        }
    }

    if (!last_visit.has_value() && !next_visit.has_value()) {
        return std::nullopt;
    }

    // Outside the hex by then: the edge the route left it over last or enters it over next, whichever is nearer in time
    if (last_visit != walked_steps) {
        optional<timespan> left_time {};
        optional<timespan> enter_time {};

        if (last_visit.has_value()) {
            left_time = FindStepTime(last_visit.value() + 1, timespan::zero, place_time);
        }
        if (next_visit.has_value()) {
            enter_time = FindStepTime(next_visit.value(), place_time, _wholeTime);
        }

        bool left_nearer {left_time.has_value() && (!enter_time.has_value() || place_time - left_time.value() <= enter_time.value() - place_time)};
        place_time = left_nearer ? left_time.value() : enter_time.value();
        place_steps = left_nearer ? last_visit.value() : next_visit.value();
    }

    return MovingHexPlace {.PlanTime = place_time, .HexOffset = BuildProgress(EvaluateRawProgress(place_time), hex).HexOffset, .WalkedSteps = place_steps};
}

auto MovingContext::EvaluateHexPlaceBeside(mpos hex, timespan elapsed_time) const -> optional<MovingHexPlace>
{
    auto progress {EvaluateProgressAt(EvaluateNearestPlace(hex, {}, elapsed_time).PlanTime)};

    if (GeometryHelper::GetDistance(progress.Hex, hex) != 1) {
        return std::nullopt;
    }

    // The nearest place of the line to the middle of the hex lies in the hex when the line cuts it and beside it otherwise
    ipos32 line_offset {GeometryHelper::GetHexOffset(hex, progress.Hex) + ipos32(progress.HexOffset)};
    ipos16 hex_offset {GeometryHelper::ClampHexOffset(hex, line_offset)};
    auto nearest_place {EvaluateNearestPlace(hex, hex_offset, elapsed_time)};

    return MovingHexPlace {.PlanTime = nearest_place.PlanTime, .AwayTime = nearest_place.AwayTime, .HexOffset = hex_offset, .WalkedSteps = progress.WalkedSteps};
}

// Measured on the drawn line of the route: its hexes only round that line, and neither a stop nor a turn waits for a
// hex to be crossed
auto MovingContext::EvaluateNearestPlace(mpos hex, ipos16 hex_offset, timespan elapsed_time) const -> MovingNearestPlace
{
    ValidateRuntimeState();

    // Whole pixels are all a reported place is told in
    constexpr float64_t equal_away_dist {2.0};

    auto to_plane {[this](mpos at_hex, ipos16 at_offset) -> fpos<float64_t> {
        ipos32 from_start {GeometryHelper::GetHexOffset(_startHex, at_hex)};
        return {numeric_cast<float64_t>(from_start.x + at_offset.x), numeric_cast<float64_t>(from_start.y + at_offset.y) * numeric_cast<float64_t>(GeometryHelper::GetYProj())};
    }};

    fpos<float64_t> place {to_plane(hex, hex_offset)};
    fpos<float64_t> segment_start {to_plane(_startHex, _startHexOffset)};
    float64_t segment_start_dist {0.0};
    float64_t least_away_dist {std::numeric_limits<float64_t>::max()};
    vector<pair<float64_t, float64_t>> segment_places {}; // Nearest place of each segment: its distance along the route and from the given place
    mpos control_hex {_startHex};
    size_t step_index {0};

    for (size_t i {0}; i < _controlSteps.size(); i++) {
        for (; step_index < _controlSteps[i]; step_index++) {
            bool move_ok {GeometryHelper::MoveHexByDir(control_hex, _steps[step_index], _mapSize)};
            FO_VERIFY_AND_THROW(move_ok, "Hex step moved past the map edge");
        }

        fpos<float64_t> segment_end {to_plane(control_hex, i == _controlSteps.size() - 1 ? _endHexOffset : ipos16 {})};
        fpos<float64_t> way {segment_end - segment_start};
        fpos<float64_t> to_place {place - segment_start};
        float64_t segment_dist {way.dist()};
        float64_t nearest_part {segment_dist > 0.0 ? std::clamp((to_place.x * way.x + to_place.y * way.y) / (segment_dist * segment_dist), 0.0, 1.0) : 0.0};
        float64_t away_dist {(to_place - way * nearest_part).dist()};

        segment_places.emplace_back(segment_start_dist + segment_dist * nearest_part, away_dist);
        least_away_dist = std::min(least_away_dist, away_dist);
        segment_start_dist += segment_dist;
        segment_start = segment_end;
    }

    float64_t elapsed_dist {segment_start_dist * std::clamp(elapsed_time.div<float64_t>(_wholeTime), 0.0, 1.0)};
    pair<float64_t, float64_t> nearest {segment_places.front()};
    bool found {};

    for (const auto& segment_place : segment_places) {
        if (segment_place.second > least_away_dist + equal_away_dist) {
            continue;
        }

        if (!found || std::abs(segment_place.first - elapsed_dist) < std::abs(nearest.first - elapsed_dist)) {
            nearest = segment_place;
            found = true;
        }
    }

    // The way aside is no part of the route and takes the time of the critter's speed, however short the route itself is
    float64_t plan_time {nearest.first * numeric_cast<float64_t>(_wholeTime.nanoseconds()) / std::max(segment_start_dist, 0.0001)};
    float64_t away_time {nearest.second * 1000000000.0 / numeric_cast<float64_t>(_speed)};

    return MovingNearestPlace {.PlanTime = std::min(timespan {iround<int64_t>(plan_time)}, _wholeTime), .AwayTime = timespan {iround<int64_t>(away_time)}};
}

auto MovingContext::BuildProgress(const MovingRawProgress& raw_progress, mpos current_hex) const -> MovingProgress
{
    MovingProgress progress {};
    progress.Hex = raw_progress.Hex;
    progress.WalkedSteps = raw_progress.WalkedSteps;
    progress.Completed = raw_progress.Completed;

    if (!raw_progress.Found) {
        return progress;
    }

    auto&& [current_ox, current_oy] {GeometryHelper::GetHexOffset(raw_progress.SegmentStartHex, current_hex)};

    if (raw_progress.FirstSegment) {
        current_ox -= _startHexOffset.x;
        current_oy -= _startHexOffset.y;
    }

    auto lerp {[](int32_t a, int32_t b, float32_t t) -> float32_t { return numeric_cast<float32_t>(a) * (1.0f - t) + numeric_cast<float32_t>(b) * t; }};
    float32_t offset_x {lerp(0, raw_progress.SegmentOffset.x, raw_progress.NormalizedDist) - numeric_cast<float32_t>(current_ox)};
    float32_t offset_y {lerp(0, raw_progress.SegmentOffset.y, raw_progress.NormalizedDist) - numeric_cast<float32_t>(current_oy)};

    // Do not clamp HexOffset: prediction can leave current_hex a full step behind the smooth position.
    // Rendering preserves current_hex + offset; the light fan bounds its own copy
    progress.HexOffset = ipos16 {numeric_cast<int16_t>(iround<int32_t>(offset_x)), numeric_cast<int16_t>(iround<int32_t>(offset_y))};
    progress.Dir = mdir(iround<int16_t>(GeometryHelper::GetLineDirAngle(0, 0, raw_progress.SegmentOffset.x, raw_progress.SegmentOffset.y)));
    return progress;
}

void MovingContext::UpdateCurrentTime(nanotime current_time)
{
    _elapsedTime = HoldAtLease(current_time);
}

// Keep playback at its last sampled position. Repeated holds in the same frame defer no additional time
auto MovingContext::HoldCurrentTime(nanotime current_time) -> timespan
{
    timespan deferred {std::max(HoldAtLease(current_time) - _elapsedTime, timespan::zero)};
    _offsetTime -= deferred;
    return deferred;
}

auto MovingContext::EnterNextHex(nanotime current_time) -> optional<mpos>
{
    timespan runtime_elapsed {HoldAtLease(current_time)};

    if (EvaluateRawProgress(runtime_elapsed).WalkedSteps <= _enteredSteps) {
        _elapsedTime = runtime_elapsed;
        return std::nullopt;
    }

    mpos next_hex {_enteredHex};
    bool move_ok {GeometryHelper::MoveHexByDir(next_hex, _steps[_enteredSteps], _mapSize)};
    FO_VERIFY_AND_THROW(move_ok, "Hex step moved past the map edge");

    // The count of steps can jump past several at once or be ahead of the critter after a change of speed; a step it has
    // passed already is made at once
    _elapsedTime = FindStepTime(_enteredSteps + 1, std::min(_elapsedTime, runtime_elapsed), std::min(runtime_elapsed, _wholeTime));
    _enteredSteps++;
    _enteredHex = next_hex;
    return next_hex;
}

// The moment the plan has made the given number of steps, sought between one before it and one at or after it
auto MovingContext::FindStepTime(size_t steps, timespan before_time, timespan after_time) const -> timespan
{
    timespan low {before_time};
    timespan high {after_time};

    for (size_t i {0}; i < STEP_TIME_SEARCH_ITERATIONS; i++) {
        timespan middle {low + timespan {(high - low).nanoseconds() / 2}};

        if (EvaluateRawProgress(middle).WalkedSteps < steps) {
            low = middle;
        }
        else {
            high = middle;
        }
    }

    return high;
}

// How much of the way between the centers of a segment's end hexes the drawn place has passed. A step is made half way
// between two centers, or a plan begun behind its center would enter the next hex ahead of its own critter
static auto EvaluateWalkedPart(ipos32 start_offset, ipos32 segment_offset, ipos32 end_offset, float32_t normalized_dist) -> float64_t
{
    // No plan has made a step before it sets off
    if (normalized_dist <= 0.0f) {
        return 0.0;
    }

    auto to_plane {[](float64_t x, float64_t y) -> fpos<float64_t> { return {x, y * numeric_cast<float64_t>(GeometryHelper::GetYProj())}; }};
    float64_t passed {numeric_cast<float64_t>(normalized_dist)};
    ipos32 way_offset {segment_offset + start_offset - end_offset};
    fpos<float64_t> way {to_plane(numeric_cast<float64_t>(way_offset.x), numeric_cast<float64_t>(way_offset.y))};
    fpos<float64_t> place {to_plane(numeric_cast<float64_t>(start_offset.x) + numeric_cast<float64_t>(segment_offset.x) * passed, numeric_cast<float64_t>(start_offset.y) + numeric_cast<float64_t>(segment_offset.y) * passed)};
    float64_t way_dist {way.dist()};
    fpos<float64_t> drawn_way {to_plane(numeric_cast<float64_t>(segment_offset.x), numeric_cast<float64_t>(segment_offset.y))};

    // A segment that comes back to its first hex has no way between the two, and one drawn against that way would take
    // back the steps it has made
    if (way_dist <= 0.0 || drawn_way.x * way.x + drawn_way.y * way.y <= 0.0) {
        return passed;
    }

    return std::clamp((place.x * way.x + place.y * way.y) / (way_dist * way_dist), 0.0, 1.0);
}

auto FindPathPrefixSteps(mpos start_hex, const vector<mdir>& steps, mpos hex, msize map_size, size_t max_steps) -> size_t
{
    mpos path_hex {start_hex};
    size_t limit {std::min(max_steps, steps.size())};

    for (size_t i {0}; i < limit; i++) {
        if (!GeometryHelper::MoveHexByDir(path_hex, steps[i], map_size)) {
            return 0;
        }

        if (path_hex == hex) {
            return i + 1;
        }
    }

    return 0;
}

void DropPathPrefix(vector<mdir>& steps, vector<uint16_t>& control_steps, size_t count)
{
    FO_VERIFY_AND_THROW(count < steps.size(), "Dropping a path prefix must leave at least one step", count, steps.size());

    steps.erase(steps.begin(), steps.begin() + numeric_cast<ptrdiff_t>(count));

    vector<uint16_t> shifted_steps {};
    shifted_steps.reserve(control_steps.size());

    for (uint16_t control_step : control_steps) {
        if (control_step > count) {
            shifted_steps.emplace_back(numeric_cast<uint16_t>(control_step - count));
        }
    }

    if (shifted_steps.empty() || shifted_steps.back() != numeric_cast<uint16_t>(steps.size())) {
        shifted_steps.emplace_back(numeric_cast<uint16_t>(steps.size()));
    }

    control_steps = std::move(shifted_steps);
}

auto EvaluateMovementLeaseDuration(float64_t distance, uint16_t speed) -> timespan
{
    FO_VERIFY_AND_THROW(std::isfinite(distance) && speed > 0, "Movement lease requires finite distance and positive speed", distance, speed);

    float64_t seconds {std::max(distance / speed, 0.000001)};

    return timespan {iround<int64_t>(seconds * 1000000000.0)};
}

auto RescaleMovementTime(timespan time, uint16_t speed, uint16_t new_speed) -> timespan
{
    FO_VERIFY_AND_THROW(new_speed != 0, "Speed must be non-zero");

    int64_t numerator {speed};
    int64_t divisor {new_speed};
    int64_t whole {checked_mul(time.nanoseconds() / divisor, numerator)};
    int64_t remainder {(time.nanoseconds() % divisor) * numerator};

    return timespan {checked_add(whole, (remainder + divisor / 2) / divisor)};
}

void WriteMoveSyncTrace(string_view side, string_view event, synctime sync_time, string_view details)
{
    logging::write("MOVESYNC side={} ev={} t={} st={} {}", side, event, nanotime::now().microseconds(), sync_time.milliseconds(), details);
}

FO_END_NAMESPACE
