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
    size_t WalkedSteps {};
    bool Completed {};
};

struct MovingRawProgress
{
    mpos Hex {};
    mpos SegmentStartHex {};
    ipos32 SegmentOffset {};
    bool FirstSegment {}; // Sets off from the start offset; the route may pass its start hex again later
    float32_t NormalizedDist {};
    size_t WalkedSteps {};
    bool Completed {};
    bool Found {};
};

// Where the route keeps the critter in a hex, at the moment nearest to a given one
struct MovingHexPlace
{
    timespan PlanTime {};
    timespan AwayTime {}; // How long the way to it takes when the route only passes by the hex
    ipos16 HexOffset {};
    size_t WalkedSteps {}; // Steps the route makes before it leads through the hex or past it
};

// The place of the route nearest to a given one
struct MovingNearestPlace
{
    timespan PlanTime {}; // Plan time the route comes to it at
    timespan AwayTime {}; // How long the way from it to the given place takes
};

// Shared movement-path state containing route geometry, timing, offsets, blocking information, and current completion progress
///@ ExportRefType Common RefCounted Export = GetSpeed, GetStartHex, GetEndHex, GetStartHexOffset, GetEndHexOffset, GetPreBlockHex, GetBlockHex, GetWholeTime, GetWholeDist, GetElapsedTime, IsCompleted, GetCompleteReason, EvaluateProjectedHex, EvaluateNearestPathHex, EvaluatePathHexes
class FO_LTA_ENTITY_STORAGE MovingContext final : public refcounted<MovingContext>
{
public:
    explicit MovingContext(msize map_size, uint16_t speed, vector<mdir> steps, vector<uint16_t> control_steps, nanotime start_time, timespan offset_time, mpos start_hex, ipos16 start_hex_offset, ipos16 end_hex_offset);
    explicit MovingContext(const MovingContext& other);
    MovingContext(MovingContext&&) noexcept = delete;
    auto operator=(const MovingContext&) -> MovingContext& = delete;
    auto operator=(MovingContext&&) noexcept -> MovingContext& = delete;
    ~MovingContext() = default;

    // A copy that the movement in progress never changes, for a reader that may outlive the lock of the critter
    [[nodiscard]] auto MakeSnapshot() const -> refcount_ptr<MovingContext>;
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
    // The hex of the route EnterNextHex has led the critter to so far
    [[nodiscard]] auto GetEnteredHex() const noexcept -> mpos { return _enteredHex; }
    [[nodiscard]] auto GetRuntimeElapsedTime(nanotime current_time) const noexcept -> timespan;
    // Plan time the plan would have run to by current_time had it never waited at its lease, its end not regarded
    [[nodiscard]] auto GetUnheldElapsedTime(nanotime current_time) const noexcept -> timespan;
    // How far back the clock tells where the critter was: a change of speed retells the way before it in another time
    [[nodiscard]] auto GetRecordedTime(nanotime current_time) const noexcept -> timespan;
    // Plan time of the place the critter had the given time ago; waiting at the lease and standing at the end count
    [[nodiscard]] auto GetElapsedTimeBefore(nanotime current_time, timespan ago) const noexcept -> timespan;
    // Plan time the plan may run to, zero when it may run to its end; see SetLeaseTime
    [[nodiscard]] auto GetLeaseTime() const noexcept -> timespan { return _leaseTime; }
    [[nodiscard]] auto IsHeldByLease() const noexcept -> bool { return _leaseTime > timespan::zero && _elapsedTime >= _leaseTime && _elapsedTime < _wholeTime; }
    // Returns whether the movement has been explicitly completed
    [[nodiscard]] auto IsCompleted() const noexcept -> bool { return _completed; }
    // Returns the reason supplied when the movement was completed
    [[nodiscard]] auto GetCompleteReason() const noexcept -> MovingState { return _completeReason; }

    [[nodiscard]] auto EvaluateMetrics() const -> MovingMetrics;
    // Evaluates the route hex at the stored elapsed time plus a nonnegative look-ahead interval
    [[nodiscard]] auto EvaluateProjectedHex(timespan look_ahead) const -> mpos;
    // Returns the route hex at or after current_hex nearest to from_hex, falling back to fallback_hex when no closer path point exists
    [[nodiscard]] auto EvaluateNearestPathHex(mpos current_hex, mpos from_hex, mpos fallback_hex) const -> mpos;
    // Returns route hexes from current_hex through the available path end, or a current/end pair for a route without stored steps
    [[nodiscard]] auto EvaluatePathHexes(mpos current_hex) const -> vector<mpos>;
    [[nodiscard]] auto EvaluateProgress() const -> MovingProgress;
    [[nodiscard]] auto EvaluateProgress(mpos current_hex) const -> MovingProgress;
    [[nodiscard]] auto EvaluateProgressAt(timespan elapsed_time) const -> MovingProgress;
    // None when the route does not lead through the hex. The hex the critter is drawn in by then counts as reached, though
    // the count of steps turns over only halfway between two hexes
    [[nodiscard]] auto EvaluateNearestHexPlace(mpos hex, timespan elapsed_time) const -> optional<MovingHexPlace>;
    // The place of a hex the route passes by nearest to its line, which may even cut a corner of the hex. None when the
    // hex is not a neighbour of the route
    [[nodiscard]] auto EvaluateHexPlaceBeside(mpos hex, timespan elapsed_time) const -> optional<MovingHexPlace>;
    // Of places of the route equally near to the given one the nearest in time to elapsed_time counts
    [[nodiscard]] auto EvaluateNearestPlace(mpos hex, ipos16 hex_offset, timespan elapsed_time) const -> MovingNearestPlace;

    void UpdateCurrentTime(nanotime current_time);
    // Advances no further than to the next step due by then and returns the hex it leads to, so a critter led to one
    // returned hex after another skips none; none is returned when no step is due
    auto EnterNextHex(nanotime current_time) -> optional<mpos>;
    [[nodiscard]] auto HoldCurrentTime(nanotime current_time) -> timespan;
    // Both the stored progress and the clock keep their place on the route, so steps not made yet are still to be made
    void ChangeSpeed(uint16_t speed, nanotime current_time);
    void FastForward(timespan time);
    // The critter has been put at another place of the route: its progress follows, the clock does not
    void SetElapsedTime(timespan elapsed_time);
    // A plan rebuilt on its way goes on from the hex the critter stands in; of the route's visits to that hex the one nearest
    // to the stored progress counts. False when the route does not lead through the hex
    auto SetEnteredHex(mpos hex) -> bool;
    // A copy of the plan keeps the time its owner walks it in, wherever within a step the copy sets off
    void SetWholeTime(timespan whole_time);
    // Holds the plan at the lease with its clock stopped until a longer lease resumes it from there; zero lifts the
    // lease. Returns how long the plan has waited at the lease it had
    auto SetLeaseTime(timespan lease_time, nanotime current_time) -> timespan;
    void Complete(MovingState reason) noexcept;
    void SetBlockHexes(mpos pre_block_hex, mpos block_hex) noexcept;
    void ValidateRuntimeState() const;

private:
    auto EvaluateRawProgress(timespan elapsed_time) const -> MovingRawProgress;
    auto BuildProgress(const MovingRawProgress& raw_progress, mpos current_hex) const -> MovingProgress;
    void EvaluateSegment(uint16_t control_step_begin, uint16_t control_step_end, mpos segment_start_hex, bool is_last, mpos& segment_end_hex, ipos32& offset, float32_t& dist) const;
    void RecalculateMetrics();
    auto FindStepTime(size_t steps, timespan before_time, timespan after_time) const -> timespan;
    auto HoldAtLease(nanotime current_time) noexcept -> timespan;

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
    size_t _enteredSteps {};
    mpos _enteredHex {};
    timespan _leaseTime {};
    timespan _leaseWaitTime {}; // Waited at the current lease and already taken out of the clock
    nanotime _speedChangeTime {}; // Zero while the plan keeps the speed it began with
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
// The time the same way takes at another speed
[[nodiscard]] auto RescaleMovementTime(timespan time, uint16_t speed, uint16_t new_speed) -> timespan;

// One MOVESYNC key=value line per movement synchronization event while Network.MoveSyncTrace is on, read by tooling:
// `t` is the local monotonic clock in microseconds, shared by every process on one machine, `st` the synchronized time
void WriteMoveSyncTrace(string_view side, string_view event, synctime sync_time, string_view details);

FO_END_NAMESPACE
