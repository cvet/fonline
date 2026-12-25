// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Movement.h"

FO_BEGIN_NAMESPACE

static constexpr timespan MIN_MOVEMENT_DURATION {std::chrono::nanoseconds {100}};
static constexpr timespan MOVEMENT_OFFSET_RESCALE_RESOLUTION {std::chrono::milliseconds {1}};
static constexpr timespan MOVEMENT_DURATION_RESCALE_RESOLUTION {std::chrono::nanoseconds {1}};
static constexpr size_t NEXT_HEX_TIME_SEARCH_ITERATIONS {20};

static auto RescaleMovementTime(timespan time, uint16_t speed, uint16_t new_speed, timespan resolution) -> timespan
{
    int64_t numerator {speed};
    int64_t divisor {checked_mul(numeric_cast<int64_t>(new_speed), resolution.nanoseconds())};

    int64_t whole {checked_mul(time.nanoseconds() / divisor, numerator)};
    int64_t remainder {(time.nanoseconds() % divisor) * numerator};
    int64_t units {checked_add(whole, (remainder + divisor / 2) / divisor)};

    return timespan {checked_mul(units, resolution.nanoseconds())};
}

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
    RecalculateMetrics();
}

MovingContext::MovingContext(msize map_size, uint16_t speed, vector<mdir> steps, vector<uint16_t> control_steps, nanotime start_time, timespan offset_time, mpos start_hex, ipos16 start_hex_offset, ipos16 end_hex_offset, timespan whole_time) :
    MovingContext(map_size, speed, std::move(steps), std::move(control_steps), start_time, offset_time, start_hex, start_hex_offset, end_hex_offset)
{
    _wholeTime = std::max(whole_time, MIN_MOVEMENT_DURATION);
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

// The time a plan spends waiting at its lease is taken out of its clock, so a longer lease resumes it where it stood
auto MovingContext::HoldAtLease(nanotime current_time) -> timespan
{
    timespan clock_elapsed {std::max(current_time - _startTime + _offsetTime, timespan::zero)};

    if (_leaseTime > timespan::zero && clock_elapsed > _leaseTime) {
        _offsetTime -= clock_elapsed - _leaseTime;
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

            int32_t step_index {control_step_begin + iround<int32_t>(normalized_dist * numeric_cast<float32_t>(_controlSteps[i] - control_step_begin))};
            FO_VERIFY_AND_THROW(step_index >= numeric_cast<int32_t>(control_step_begin), "Interpolated movement step is before the current control-step segment", step_index, control_step_begin, _controlSteps[i], normalized_dist);
            FO_VERIFY_AND_THROW(step_index <= numeric_cast<int32_t>(_controlSteps[i]), "Interpolated movement step is after the current control-step segment", step_index, control_step_begin, _controlSteps[i], normalized_dist);

            mpos current_hex {next_start_hex};

            for (int32_t j {control_step_begin}; j < step_index; j++) {
                bool move_ok {GeometryHelper::MoveHexByDir(current_hex, _steps[numeric_cast<size_t>(j)], _mapSize)};
                FO_VERIFY_AND_THROW(move_ok, "Hex step moved past the map edge");
            }

            raw_progress.Hex = current_hex;
            raw_progress.StepIndex = step_index;
            raw_progress.SegmentStartHex = next_start_hex;
            raw_progress.SegmentOffset = segment_offset;
            raw_progress.NormalizedDist = normalized_dist;
            raw_progress.Completed = normalized_time == 1.0f;
            raw_progress.Found = true;
            return raw_progress;
        }

        cur_dist += clamped_dist;
        raw_progress.Hex = segment_end_hex;
        raw_progress.StepIndex = _controlSteps[i];
        control_step_begin = _controlSteps[i];
        next_start_hex = segment_end_hex;
    }

    return raw_progress;
}

void MovingContext::ChangeSpeed(uint16_t speed, nanotime current_time)
{
    FO_VERIFY_AND_THROW(_speed != 0 && speed != 0, "Speed must be non-zero");

    timespan new_offset_time {RescaleMovementTime(_elapsedTime, _speed, speed, MOVEMENT_OFFSET_RESCALE_RESOLUTION)};
    timespan new_whole_time {std::max(RescaleMovementTime(_wholeTime, _speed, speed, MOVEMENT_DURATION_RESCALE_RESOLUTION), MIN_MOVEMENT_DURATION)};
    timespan new_lease_time {_leaseTime > timespan::zero ? RescaleMovementTime(_leaseTime, _speed, speed, MOVEMENT_DURATION_RESCALE_RESOLUTION) : timespan::zero};

    _wholeTime = new_whole_time;
    _leaseTime = new_lease_time;
    _startTime = current_time;
    _offsetTime = new_offset_time;
    _elapsedTime = std::max(_offsetTime, timespan::zero);
    _speed = speed;
}

void MovingContext::SetLeaseTime(timespan lease_time, nanotime current_time)
{
    FO_VERIFY_AND_THROW(lease_time >= timespan::zero, "Movement lease must not be negative", lease_time);

    // The wait under the old lease is settled first, so a longer lease resumes from where the plan stood
    (void)HoldAtLease(current_time);
    _leaseTime = lease_time;
}

// The plan runs ahead by the given time from the next time update on: a late plan catching up with where it would be
void MovingContext::FastForward(timespan time)
{
    FO_VERIFY_AND_THROW(time >= timespan::zero, "Movement can only be fast-forwarded", time.milliseconds());

    _offsetTime += time;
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

auto MovingContext::EvaluateStepsTaken() const -> size_t
{
    return numeric_cast<size_t>(EvaluateRawProgress(_elapsedTime).StepIndex);
}

auto MovingContext::EvaluateNextStep() const -> optional<MovingNextStep>
{
    if (_steps.empty() || _controlSteps.empty() || _wholeTime <= timespan::zero || _wholeDist <= 0.0f) {
        return std::nullopt;
    }

    int32_t next_index {EvaluateRawProgress(_elapsedTime).StepIndex + 1};
    float32_t cur_dist {0.0f};
    mpos next_start_hex {_startHex};
    uint16_t control_step_begin {0};

    for (size_t i {0}; i < _controlSteps.size(); i++) {
        mpos segment_end_hex {};
        ipos32 segment_offset {};
        float32_t dist {0.0f};
        EvaluateSegment(control_step_begin, _controlSteps[i], next_start_hex, i == _controlSteps.size() - 1, segment_end_hex, segment_offset, dist);
        ignore_unused(segment_offset);
        float32_t clamped_dist {std::max(dist, 0.0001f)};

        if (next_index <= numeric_cast<int32_t>(_controlSteps[i])) {
            MovingNextStep next_step {};
            next_step.Hex = next_start_hex;
            next_step.IsLast = std::cmp_equal(next_index, _steps.size());

            for (int32_t j {control_step_begin}; j < next_index; j++) {
                bool move_ok {GeometryHelper::MoveHexByDir(next_step.Hex, _steps[j], _mapSize)};
                FO_VERIFY_AND_THROW(move_ok, "Hex step moved past the map edge");
            }

            // The steps of a segment share its length equally, and each hex is entered halfway from the one before it
            float32_t normalized_dist {(numeric_cast<float32_t>(next_index - control_step_begin) - 0.5f) / numeric_cast<float32_t>(_controlSteps[i] - control_step_begin)};
            float32_t normalized_time {(cur_dist + clamped_dist * normalized_dist) / _wholeDist};
            timespan enter_time {iround<int64_t>(numeric_cast<float64_t>(_wholeTime.nanoseconds()) * numeric_cast<float64_t>(normalized_time))};
            next_step.TimeLeft = std::max(enter_time - _elapsedTime, timespan::zero);
            return next_step;
        }

        cur_dist += clamped_dist;
        control_step_begin = _controlSteps[i];
        next_start_hex = segment_end_hex;
    }

    return std::nullopt;
}

auto MovingContext::EvaluateHexesAhead(timespan look_ahead) const -> vector<mpos>
{
    vector<mpos> hexes {};

    if (_steps.empty() || _controlSteps.empty() || _wholeTime <= timespan::zero || _wholeDist <= 0.0f) {
        return hexes;
    }

    timespan remaining {std::max(_wholeTime - _elapsedTime, timespan::zero)};
    timespan advance {std::min(std::max(look_ahead, timespan::zero), remaining)};
    int32_t steps_taken {EvaluateRawProgress(_elapsedTime).StepIndex};
    int32_t steps_ahead {EvaluateRawProgress(_elapsedTime + advance).StepIndex};
    mpos hex {_startHex};

    for (int32_t i {0}; i < steps_ahead; i++) {
        bool move_ok {GeometryHelper::MoveHexByDir(hex, _steps[i], _mapSize)};
        FO_VERIFY_AND_THROW(move_ok, "Hex step moved past the map edge");

        if (i >= steps_taken) {
            hexes.emplace_back(hex);
        }
    }

    return hexes;
}

auto MovingContext::BuildProgress(const MovingRawProgress& raw_progress, mpos current_hex) const -> MovingProgress
{
    MovingProgress progress {};
    progress.Hex = raw_progress.Hex;
    progress.Completed = raw_progress.Completed;

    if (!raw_progress.Found) {
        return progress;
    }

    auto&& [current_ox, current_oy] {GeometryHelper::GetHexOffset(raw_progress.SegmentStartHex, current_hex)};

    if (raw_progress.SegmentStartHex == _startHex) {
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

void MovingContext::UpdateCurrentTimeToNextHex(nanotime current_time, mpos current_hex)
{
    timespan runtime_elapsed {HoldAtLease(current_time)};

    if (runtime_elapsed <= _elapsedTime) {
        _elapsedTime = runtime_elapsed;
        return;
    }

    if (EvaluateRawProgress(_elapsedTime).Hex != current_hex) {
        _elapsedTime = runtime_elapsed;
        return;
    }

    if (EvaluateRawProgress(runtime_elapsed).Hex == current_hex) {
        _elapsedTime = runtime_elapsed;
        return;
    }

    timespan low {_elapsedTime};
    timespan high {std::min(runtime_elapsed, _wholeTime)};

    for (size_t i {0}; i < NEXT_HEX_TIME_SEARCH_ITERATIONS; i++) {
        timespan middle {low + timespan {(high - low).nanoseconds() / 2}};

        if (EvaluateRawProgress(middle).Hex == current_hex) {
            low = middle;
        }
        else {
            high = middle;
        }
    }

    _elapsedTime = std::min(high, runtime_elapsed);
}

auto MovingContext::WaitBeforeNextHex(timespan elapsed_time, nanotime current_time) -> timespan
{
    FO_VERIFY_AND_THROW(elapsed_time >= timespan::zero && elapsed_time <= _elapsedTime, "Movement progress can only be taken back", elapsed_time, _elapsedTime);

    _elapsedTime = elapsed_time;

    if (!_waitStartTime.has_value()) {
        _waitStartTime = current_time;
    }

    return current_time - _waitStartTime.value();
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

void WriteMoveSyncTrace(string_view side, string_view event, synctime sync_time, string_view details)
{
    logging::write("MOVESYNC side={} ev={} t={} st={} {}", side, event, nanotime::now().microseconds(), sync_time.milliseconds(), details);
}

FO_END_NAMESPACE
