// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "Geometry.h"

FO_BEGIN_NAMESPACE

class Critter;
class Item;
class Map;
class Property;
struct MapSceneCritter;

enum class MapSceneMoment : uint8_t
{
    Sample,
    Create,
    Destroy,
    Final,
};

enum class MapSceneItemPose : uint8_t
{
    Default,
    FirstFrame,
    LastFrame,
};

struct MapSceneAppearance
{
    vector<int32_t> Layers {};
    hstring Style {};
};

struct MapSceneAttachmentChange
{
    nanotime Time {};
    ident_t FirstMap {};
    ident_t First {};
    ident_t SecondMap {};
    ident_t Second {};
};

struct MapSceneOptions
{
    bool IncludeBoundaries {};
    bool IncludePublicEquipment {};
    vector<ptr<const Property>> CritterVisuals {};
    function<bool(ptr<const Critter>)> AllowViewCritter {};
    function<bool(ptr<const Item>)> AllowViewItem {};
    function<MapSceneItemPose(ptr<const Item>)> SelectItemPose {};
    function<void()> OnFailure {};
    function<void(ident_t, nanotime)> OnMissedSample {};
    // Positive only for boundary recorders with nonblocking view predicates
    timespan SupplementAfter {};
    // Requires read-only predicates and a synchronous consumer that cannot reenter the world or wait for its locks
    bool SampleBeforeScriptRelease {};
    // Keep a bounded trace of completed sampling cycles for shutdown diagnostics
    bool TracePassTimings {};
    // Called under map cover after filtering equipment. Read only public presentation data, without waiting or retaining entities
    function<MapSceneAppearance(ptr<const Critter>, const MapSceneCritter&)> SelectCritterAppearance {};
    // Read-only under map cover. Identify entities marked for player lifecycle that can never be player characters
    function<bool(ptr<const Critter>)> IsNonPlayerActor {};
    // Read only the covered carrier and rider. Slot zero is required, a missing slot excludes the whole group
    function<optional<uint8_t>(ptr<const Critter>, ptr<const Critter>)> SelectMountSeat {};
    // Concurrent, under existing endpoint cover and outside frame delivery. An empty change invalidates the capture
    function<void(optional<MapSceneAttachmentChange>)> OnAttachmentChange {};
    // Retain the longest completed cycles strictly above this duration. Zero disables the independent sample
    timespan SlowCycleThreshold {};
};

struct MapSceneEquipment
{
    uint8_t Slot {};
    hstring Proto {};
};

struct MapSceneCritter
{
    ident_t Id {};
    hstring Proto {};
    mpos Hex {};
    mdir Dir {};
    ipos16 HexOffset {};
    bool ControlledByPlayer {};
    hstring::hash_t ModelNameHash {};
    int16_t Elevation {};
    int32_t ScaleFactor {};
    bool HideSprite {};
    int32_t MovingSpeed {};
    optional<mdir> MoveDir {};
    bool Blocked {true};
    bool AttachmentInTransit {};
    vector<MapSceneEquipment> Equipment {};
    small_vector<int32_t, 24> Visuals {};
    MapSceneAppearance Appearance {};
};

struct MapSceneItem
{
    ident_t Id {};
    hstring Proto {};
    mpos Hex {};
    mdir Dir {};
    bool Hidden {};
    bool RuntimeStatic {};
    hstring::hash_t PicMapHash {};
    ipos16 Offset {};
    bool HideSprite {};
    bool AlwaysHideSprite {};
    bool Blocked {true};
    MapSceneItemPose Pose {};
};

struct MapSceneEye
{
    ident_t Id {};
    vector<ident_t> Critters {};
    vector<ident_t> Items {};
};

struct MapSceneRider
{
    ident_t Actor {};
    uint8_t Seat {};
};

struct MapSceneSeatGroup
{
    ident_t Carrier {};
    vector<MapSceneRider> Riders {};
};

struct MapSceneFrame
{
    nanotime Time {};
    ident_t MapId {};
    hstring MapProto {};
    ident_t LocationId {};
    vector<MapSceneCritter> Critters {};
    vector<MapSceneItem> Items {};
    vector<ident_t> RemovedStaticItems {};
    vector<ident_t> BlockedStaticItems {};
    MapSceneMoment Moment {};
    bool HasView {};
    vector<MapSceneEye> Eyes {};
    timespan CaptureToHandoff {};
    vector<MapSceneSeatGroup> Seating {};
    vector<ident_t> UnresolvedSeating {};
};

// The caller covers the live map. The frame holds no entities, but its hashes belong to the server's hash pool
auto CaptureMapScene(ptr<const Map> map, const MapSceneOptions& options = {}) -> MapSceneFrame;

// One clock for the full pass and all retries. Only the sampling job owns this state
class MapSceneSchedule final
{
public:
    explicit MapSceneSchedule(timespan interval);

    // Returns true if there is no further retry in this cycle
    [[nodiscard]] auto BeginPass(nanotime job_time) noexcept -> bool;
    [[nodiscard]] auto EndPass(nanotime job_time, bool retry) noexcept -> timespan;

private:
    timespan _interval;
    timespan _regularDelay;
    timespan _tailDelay;
    nanotime _start {};
    timespan _offset {};
};

struct MapSceneCycle
{
    nanotime Start {};
    timespan Wall {};
    timespan Active {};
    timespan Scan {};
    timespan Delay {};
    timespan FullLag {};
    timespan RetryLag {};
    int64_t Retries {};
    timespan FullDispatchLag {};
    timespan RetryDispatchLag {};
};

struct MapScenePassReport
{
    int64_t Full {};
    int64_t Retry {};
    size_t LastActiveMaps {};
    size_t PeakActiveMaps {};
    timespan MaxFullLag {};
    timespan MaxRetryLag {};
    timespan MaxScan {};
    MapSceneCycle Longest {};
    size_t Stored {};
    uint64_t Overwritten {};
    size_t SlowCount {};
};

// Boundary observers run under the existing map cover and may only hand off detached values.
// Regular sampling without boundaries still releases the map before calling the consumer
class MapSceneRecorder final
{
public:
    MapSceneRecorder(MapSceneOptions options, function<bool(MapSceneFrame&&)> consume);

    [[nodiscard]] auto SamplesBeforeScriptRelease() const noexcept -> bool { return _options.SampleBeforeScriptRelease; }
    [[nodiscard]] auto IncludesBoundaries() const noexcept -> bool { return _options.IncludeBoundaries; }
    [[nodiscard]] auto TracksAttachments() const noexcept -> bool { return (_options.SelectMountSeat || _options.OnAttachmentChange) && _active; }
    [[nodiscard]] auto TracesPassTimings() const noexcept -> bool { return _options.TracePassTimings; }
    [[nodiscard]] auto MeasuresDispatchLag() const noexcept -> bool { return TracesPassTimings() || _options.SlowCycleThreshold > timespan::zero; }
    [[nodiscard]] auto IsActive() const noexcept -> bool { return _active; }

    [[nodiscard]] auto GetDeferredSampleCount() const noexcept -> uint64_t { return _deferredSamples.load(std::memory_order_relaxed); }
    [[nodiscard]] auto GetJobSampleCount() const noexcept -> uint64_t { return _jobSamples.load(std::memory_order_relaxed); }
    [[nodiscard]] auto GetMissedSampleCount() const noexcept -> uint64_t { return _missedSamples.load(std::memory_order_relaxed); }

    [[nodiscard]] auto GetScriptExitRequestCount() const noexcept -> uint64_t { return _scriptExitRequests.load(std::memory_order_relaxed); }
    [[nodiscard]] auto GetScriptExitMissCount() const noexcept -> uint64_t { return _scriptExitMisses.load(std::memory_order_relaxed); }
    [[nodiscard]] auto GetScriptExitBusyCount() const noexcept -> uint64_t { return _scriptExitBusy.load(std::memory_order_relaxed); }

    [[nodiscard]] auto HasDeferredSamples() const noexcept -> bool { return _waiting.load(std::memory_order_relaxed) != 0 && _active; }

    // Only the sampling job updates timings. Read them after joining the pool. The trace is chronological,
    // the slow sample is ranked by decreasing wall time, preserving arrival order for ties
    [[nodiscard]] auto GetPassReport() const noexcept -> const MapScenePassReport& { return _passReport; }
    [[nodiscard]] auto GetTraceCycle(size_t index) const -> const MapSceneCycle&;
    [[nodiscard]] auto GetSlowCycleThreshold() const noexcept -> timespan { return _options.SlowCycleThreshold; }
    [[nodiscard]] auto GetSlowCycles() const noexcept -> const_span<MapSceneCycle>
    {
        return const_span<MapSceneCycle> {_slowCycles}.first(std::min(_passReport.SlowCount, _slowCycles.size()));
    }

    void RecordPass(nanotime wall_start, nanotime active_start, nanotime active_end, timespan delay, bool retry, timespan dispatch_lag = {}) noexcept;

    // One sampler retries a busy instance until completion or the last attempt. Completion also covers removed maps
    auto TrySample(ptr<Map> map, bool last_attempt) noexcept -> bool;
    // Only for boundary observers, before releasing the job's exclusive map lock
    void CompleteDeferredSample(ptr<Map> map) noexcept;
    // Observe an existing request without copying state or changing its retry schedule
    void TraceScriptExit(ptr<const Map> map) noexcept;
    // A busy handoff leaves the request with the normal retry path
    void TrySampleBeforeScriptRelease(ptr<const Map> map) noexcept;
    void RecordBoundary(ptr<const Map> map, MapSceneMoment moment) noexcept;
    void RecordAttachmentChange(ptr<const Critter> first, ptr<const Critter> second, bool committed) noexcept;

    // Detached observation under the caller's exclusive cover. Does not publish or acknowledge a periodic request
    auto TryCopyStaleScene(ptr<const Map> map) -> optional<MapSceneFrame>;
    // The host confirms a new population. The synchronous callback must not reenter the world or wait for locks
    auto TrySubmitPopulationChange(ptr<const Map> map, const function<bool(MapSceneFrame&&)>& submit) -> bool;

private:
    static constexpr size_t TRACE_CAPACITY = 256;
    static constexpr size_t SLOW_CYCLE_CAPACITY = 64;

    struct ServedPopulation
    {
        uint64_t Request {};
        uint64_t Revision {};
    };

    struct PendingSample
    {
        optional<uint64_t> Request {};
        bool SeenAtScriptExit {};
        optional<ServedPopulation> Served {};
    };

    struct CoveredCopy
    {
        nanotime Previous {};
        bool PopulationChanged {};
        optional<uint64_t> Request {};
        optional<ServedPopulation> Served {};
        uint64_t PopulationRevision {};
        shared_ptr<const vector<ident_t>> BlockedStatic {};
    };

    auto TryCopyCovered(ptr<const Map> map, CoveredCopy& state, bool deferred) -> optional<MapSceneFrame>;
    bool PrepareCoveredCopy(ident_t id, hstring proto, CoveredCopy& state, bool deferred) const noexcept FO_TSA_REQUIRES(_delivery);
    auto TrySupplement(ptr<const Map> map, bool population_changed, const function<bool(MapSceneFrame&&)>& submit) -> bool;
    bool CommitSupplement(MapSceneFrame& frame, const CoveredCopy& state, const function<bool(MapSceneFrame&&)>& submit) FO_TSA_REQUIRES(_delivery);
    auto Capture(ptr<const Map> map) -> MapSceneFrame;
    void RetainSlowCycle() noexcept;
    auto RecordSample(ptr<Map> map) -> bool;
    auto OnBusyMap(ident_t map_id, bool last_attempt) -> bool;
    bool FinishRetry(ident_t map_id) FO_TSA_REQUIRES(_delivery);
    void RecordCovered(ptr<const Map> map, MapSceneMoment moment, optional<uint64_t> request = {});
    void DeliverCovered(MapSceneFrame& frame, optional<uint64_t> request, uint64_t population_revision) FO_TSA_REQUIRES(_delivery);
    void Fail() noexcept;

    MapSceneOptions _options;
    function<bool(MapSceneFrame&&)> _consume;
    mutex _delivery {};
    unordered_map<hstring, shared_ptr<const vector<ident_t>>> _blockedStatic FO_TSA_GUARDED_BY(_delivery) {};
    // A copy cooldown, not a receipt for downstream admission, persistence or delivery
    unordered_map<ident_t, nanotime> _lastCopy FO_TSA_GUARDED_BY(_delivery) {};

    // Retain a completed entry until the sampler acknowledges it. A later cycle has its own request number
    unordered_map<ident_t, PendingSample> _requests FO_TSA_GUARDED_BY(_delivery) {};
    std::atomic<size_t> _waiting {};
    std::atomic<uint64_t> _deferredSamples {};
    std::atomic<uint64_t> _jobSamples {};
    std::atomic<uint64_t> _missedSamples {};
    std::atomic<uint64_t> _scriptExitRequests {};
    std::atomic<uint64_t> _scriptExitMisses {};
    std::atomic<uint64_t> _scriptExitBusy {};
    std::atomic_bool _active {true};

    size_t _activeMapsInPass {};
    MapScenePassReport _passReport {};
    vector<MapSceneCycle> _trace {};
    vector<MapSceneCycle> _slowCycles {};
    size_t _nextTrace {};
    MapSceneCycle _cycle {};
    nanotime _cycleStart {};
    nanotime _passEnd {};
    timespan _passDelay {};
};

FO_END_NAMESPACE
