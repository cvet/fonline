// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "Geometry.h"

FO_BEGIN_NAMESPACE

// Terminal or in-progress result reported by pathfinding and critter movement operations
///@ ExportEnum
enum class MovingState : uint8_t
{
    InProgress = 0, // Movement is active and has not produced a terminal result
    Success = 1, // Movement reached its requested destination successfully
    TargetNotFound = 2, // Movement could not resolve the requested target
    CantMove = 3, // Movement could not start because the critter cannot move
    GagCritter = 4, // Movement was blocked by a critter occupancy callback
    GagItem = 5, // Movement was blocked by an item occupancy callback
    GenericError = 6, // Movement failed without a more specific result
    HexTooFar = 7, // The requested destination is beyond the accepted movement range
    HexBusy = 8, // The requested destination hex is occupied or otherwise unavailable
    Deadlock = 10, // Path construction encountered a movement deadlock
    TraceFailed = 11, // Path tracing could not produce a valid route
    Attached = 13, // Independent movement was rejected because the critter is attached to another critter
    Stopped = 14, // Movement was cancelled or stopped before reaching the destination
};

struct MovingMetrics
{
    mpos EndHex {};
    timespan WholeTime {};
    float32_t WholeDist {};
};

struct MovingProgress
{
    mpos Hex {};
    ipos16 HexOffset {};
    mdir Dir {};
    bool Completed {};
};

// The step a plan takes after its stored progress
struct MovingNextStep
{
    mpos Hex {};
    timespan TimeLeft {}; // Plan time left until the plan enters the hex
    bool IsLast {}; // The plan ends on the hex
};

struct MovingRawProgress
{
    mpos Hex {};
    int32_t StepIndex {}; // Steps of the plan taken by then
    mpos SegmentStartHex {};
    ipos32 SegmentOffset {};
    float32_t NormalizedDist {};
    bool Completed {};
    bool Found {};
};

// Shared movement-path state containing route geometry, timing, offsets, blocking information, and current completion progress
///@ ExportRefType Common RefCounted Export = GetSpeed, GetStartHex, GetEndHex, GetStartHexOffset, GetEndHexOffset, GetPreBlockHex, GetBlockHex, GetWholeTime, GetWholeDist, GetElapsedTime, IsCompleted, GetCompleteReason, EvaluateProjectedHex, EvaluateNearestPathHex, EvaluatePathHexes, IsEndAtCritter, SetEndAtCritter
class MovingContext final : public refcounted<MovingContext>
{
public:
    explicit MovingContext(msize map_size, uint16_t speed, vector<mdir> steps, vector<uint16_t> control_steps, nanotime start_time, timespan offset_time, mpos start_hex, ipos16 start_hex_offset, ipos16 end_hex_offset);
    explicit MovingContext(msize map_size, uint16_t speed, vector<mdir> steps, vector<uint16_t> control_steps, nanotime start_time, timespan offset_time, mpos start_hex, ipos16 start_hex_offset, ipos16 end_hex_offset, timespan whole_time);
    MovingContext(const MovingContext&) = delete;
    MovingContext(MovingContext&&) noexcept = delete;
    auto operator=(const MovingContext&) -> MovingContext& = delete;
    auto operator=(MovingContext&&) noexcept -> MovingContext& = delete;
    ~MovingContext() = default;

    [[nodiscard]] auto GetMapSize() const noexcept -> msize { return _mapSize; }
    // Returns the movement speed used to derive route timing
    [[nodiscard]] auto GetSpeed() const noexcept -> uint16_t { return _speed; }
    [[nodiscard]] auto GetSteps() const noexcept -> const_span<mdir> { return _steps; }
    [[nodiscard]] auto GetControlSteps() const noexcept -> const_span<uint16_t> { return _controlSteps; }
    // Returns the first map hex of the stored route
    [[nodiscard]] auto GetStartHex() const noexcept -> mpos { return _startHex; }
    // Returns the final map hex obtained from the stored route steps
    [[nodiscard]] auto GetEndHex() const noexcept -> mpos { return _endHex; }
    // Returns the last reachable hex recorded immediately before a blocking hex
    [[nodiscard]] auto GetPreBlockHex() const noexcept -> mpos { return _preBlockHex; }
    // Returns the blocking hex recorded for the route
    [[nodiscard]] auto GetBlockHex() const noexcept -> mpos { return _blockHex; }
    // Returns the total route duration after speed and endpoint offsets are applied
    [[nodiscard]] auto GetWholeTime() const noexcept -> timespan { return _wholeTime; }
    // Returns the total projected map-pixel distance across all control-step segments
    [[nodiscard]] auto GetWholeDist() const noexcept -> float32_t { return _wholeDist; }
    // Returns the map-pixel offset applied at the route's starting hex
    [[nodiscard]] auto GetStartHexOffset() const noexcept -> ipos16 { return _startHexOffset; }
    // Returns the map-pixel offset applied at the route's final hex
    [[nodiscard]] auto GetEndHexOffset() const noexcept -> ipos16 { return _endHexOffset; }
    // Returns the stored elapsed movement time
    [[nodiscard]] auto GetElapsedTime() const noexcept -> timespan { return _elapsedTime; }
    [[nodiscard]] auto GetRuntimeElapsedTime(nanotime current_time) const noexcept -> timespan;
    // Plan time the plan may run to, zero when it may run to its end; see SetLeaseTime
    [[nodiscard]] auto GetLeaseTime() const noexcept -> timespan { return _leaseTime; }
    [[nodiscard]] auto IsHeldByLease() const noexcept -> bool { return _leaseTime > timespan::zero && _elapsedTime >= _leaseTime && _elapsedTime < _wholeTime; }
    // Returns whether the movement has been explicitly completed
    [[nodiscard]] auto IsCompleted() const noexcept -> bool { return _completed; }
    // Returns the reason supplied when the movement was completed
    [[nodiscard]] auto GetCompleteReason() const noexcept -> MovingState { return _completeReason; }
    // Returns whether the route ends at a critter in its way instead of being led round it
    [[nodiscard]] auto IsEndAtCritter() const noexcept -> bool { return _endAtCritter; }
    // Critters at rest that closed a way of this order; each stays a wall for its next ways while it rests, so no two
    // of them can send the order back and forth between them
    [[nodiscard]] auto GetMetBlockers() const noexcept -> const_span<ident_t> { return _metBlockers; }

    [[nodiscard]] auto EvaluateMetrics() const -> MovingMetrics;
    // Evaluates the route hex at the stored elapsed time plus a nonnegative look-ahead interval
    [[nodiscard]] auto EvaluateProjectedHex(timespan look_ahead) const -> mpos;
    // Returns the route hex at or after current_hex nearest to from_hex, falling back to fallback_hex when no closer path point exists
    [[nodiscard]] auto EvaluateNearestPathHex(mpos current_hex, mpos from_hex, mpos fallback_hex) const -> mpos;
    // Returns route hexes from current_hex through the available path end, or a current/end pair for a route without stored steps
    [[nodiscard]] auto EvaluatePathHexes(mpos current_hex) const -> vector<mpos>;
    [[nodiscard]] auto EvaluateProgress() const -> MovingProgress;
    [[nodiscard]] auto EvaluateProgress(mpos current_hex) const -> MovingProgress;
    // Steps of the plan taken by its stored progress
    [[nodiscard]] auto EvaluateStepsTaken() const -> size_t;
    // The step after the stored progress, nothing once the plan stands on its last hex
    [[nodiscard]] auto EvaluateNextStep() const -> optional<MovingNextStep>;
    // The hexes the plan enters within a nonnegative look-ahead from its stored progress, in order
    [[nodiscard]] auto EvaluateHexesAhead(timespan look_ahead) const -> vector<mpos>;

    void UpdateCurrentTime(nanotime current_time);
    void UpdateCurrentTimeToNextHex(nanotime current_time, mpos current_hex);
    // Takes the stored progress back from a hex the plan may not enter yet and answers how long it has waited there so
    // far. Its clock runs on, so it catches up later
    auto WaitBeforeNextHex(timespan elapsed_time, nanotime current_time) -> timespan;
    void EndWait() noexcept { _waitStartTime.reset(); }
    void ChangeSpeed(uint16_t speed, nanotime current_time);
    void FastForward(timespan time);
    // A held direction is traced far ahead but runs only as far as its player has confirmed holding it: at the lease
    // the plan waits with its clock stopped, and a longer lease resumes it from there. Zero lifts the lease
    void SetLeaseTime(timespan lease_time, nanotime current_time);
    void Complete(MovingState reason) noexcept;
    void SetBlockHexes(mpos pre_block_hex, mpos block_hex) noexcept;
    // Sets whether a critter holding a hex of the route ends it there, as it does a body thrown about that picks no way of its own
    void SetEndAtCritter(bool enabled) noexcept { _endAtCritter = enabled; }
    void SetMetBlockers(vector<ident_t> met_blockers) noexcept { _metBlockers = std::move(met_blockers); }
    void ValidateRuntimeState() const;

private:
    auto EvaluateRawProgress(timespan elapsed_time) const -> MovingRawProgress;
    auto BuildProgress(const MovingRawProgress& raw_progress, mpos current_hex) const -> MovingProgress;
    void EvaluateSegment(uint16_t control_step_begin, uint16_t control_step_end, mpos segment_start_hex, bool is_last, mpos& segment_end_hex, ipos32& offset, float32_t& dist) const;
    void RecalculateMetrics();
    auto HoldAtLease(nanotime current_time) -> timespan;

    msize _mapSize {};
    uint16_t _speed {};
    vector<mdir> _steps {};
    vector<uint16_t> _controlSteps {};
    nanotime _startTime {};
    timespan _offsetTime {};
    mpos _startHex {};
    mpos _endHex {};
    timespan _wholeTime {};
    float32_t _wholeDist {};
    timespan _elapsedTime {};
    timespan _leaseTime {};
    optional<nanotime> _waitStartTime {};
    bool _endAtCritter {};
    vector<ident_t> _metBlockers {};
    bool _completed {};
    MovingState _completeReason {MovingState::InProgress};
    ipos16 _startHexOffset {};
    ipos16 _endHexOffset {};
    mpos _preBlockHex {};
    mpos _blockHex {};
};

// How many steps of the path from start_hex lead to hex, when hex is among its first max_steps hexes, otherwise zero:
// a receiver whose copy of the critter has already walked into a new plan joins it there instead of walking back
auto FindPathPrefixSteps(mpos start_hex, const vector<mdir>& steps, mpos hex, msize map_size, size_t max_steps) -> size_t;
void DropPathPrefix(vector<mdir>& steps, vector<uint16_t>& control_steps, size_t count);
[[nodiscard]] auto EvaluateMovementLeaseDuration(float64_t distance, uint16_t speed) -> timespan;

// One MOVESYNC key=value line per movement synchronization event while Network.MoveSyncTrace is on, read by tooling:
// `t` is the local monotonic clock in microseconds, shared by every process on one machine, `st` the synchronized time
void WriteMoveSyncTrace(string_view side, string_view event, synctime sync_time, string_view details);

FO_END_NAMESPACE
