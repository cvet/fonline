// FOnline Engine
// SPDX-License-Identifier: MIT

#include "MapScene.h"

#include "Critter.h"
#include "EntitySync.h"
#include "Item.h"
#include "Map.h"
#include "Movement.h"
#include "Properties.h"

FO_BEGIN_NAMESPACE

static auto CaptureMapSceneInstance(ptr<const Map> map, const MapSceneOptions& options) -> MapSceneFrame;
static auto ReadMapSceneCritter(ptr<const Critter> cr) noexcept -> MapSceneCritter;
static auto CaptureBlockedStaticItems(ptr<const Map> map, const MapSceneOptions& options) -> vector<ident_t>;
static auto CaptureMapSceneItem(ptr<const Item> item, bool runtime_static, const MapSceneOptions& options) -> MapSceneItem;
static auto ReadMapSceneItem(ptr<const Item> item, bool runtime_static) noexcept -> MapSceneItem;
static auto ReadMapSceneHash(ptr<const Properties> props, ptr<const Property> prop) noexcept -> hstring::hash_t;
static void CaptureMapSceneSeating(MapSceneFrame& frame, const_span<ptr<Critter>> critters, const MapSceneOptions& options);
static void CaptureMapSceneEyes(MapSceneFrame& frame, const_span<ptr<Critter>> critters);

auto CaptureMapScene(ptr<const Map> map, const MapSceneOptions& options) -> MapSceneFrame
{
    MapSceneFrame frame {CaptureMapSceneInstance(map, options)};

    if (frame.HasView) {
        frame.BlockedStaticItems = CaptureBlockedStaticItems(map, options);
    }

    return frame;
}

static auto CaptureMapSceneInstance(ptr<const Map> map, const MapSceneOptions& options) -> MapSceneFrame
{
    FO_TRACE_ZONE(Entity);

    MapSceneFrame frame {};
    frame.Time = nanotime::now();
    frame.MapId = map->GetId();
    frame.MapProto = map->GetProtoId();
    frame.LocationId = map->GetLocId();
    frame.HasView = options.AllowViewCritter && options.AllowViewItem;

    const_span<ptr<Critter>> critters {map->GetCritters()};
    frame.Critters.reserve(critters.size());
    bool has_attachments {};

    for (ptr<const Critter> cr : critters) {
        auto& actor {frame.Critters.emplace_back(ReadMapSceneCritter(cr))};
        bool has_player {cr->HasPlayer()};

        bool non_player_actor {actor.ControlledByPlayer && !has_player && options.IsNonPlayerActor && options.IsNonPlayerActor(cr)};
        if (non_player_actor) {
            actor.ControlledByPlayer = false;
        }

        // Player facing is independent of travel. Only trust progress already reflected in the map
        if (actor.ControlledByPlayer && actor.MovingSpeed > 0) {
            nptr<const MovingContext> moving {cr->GetMoving()};

            if (moving && !moving->IsCompleted() && !moving->IsHeldByLease() && moving->GetElapsedTime() > timespan::zero && !moving->GetSteps().empty() && !moving->GetControlSteps().empty()) {
                MovingProgress progress {moving->EvaluateProgress()};

                if (!progress.Completed && progress.Hex == actor.Hex && progress.HexOffset == actor.HexOffset) {
                    actor.MoveDir = progress.Dir;
                }
            }
        }

        actor.Visuals.reserve(options.CritterVisuals.size());

        for (ptr<const Property> prop : options.CritterVisuals) {
            actor.Visuals.emplace_back(cr->GetProperties()->GetPlainDataValueAsInt(prop));
        }

        if (frame.HasView) {
            actor.Blocked = actor.HideSprite || (!non_player_actor && cr->GetIsPlayerOffline()) || actor.ControlledByPlayer != has_player || !options.AllowViewCritter(cr);
        }

        if (options.SelectMountSeat && cr->IsSceneAttachmentInTransit()) {
            actor.AttachmentInTransit = true;
            actor.Blocked = true;
            has_attachments = true;
        }

        if (options.IncludePublicEquipment && cr->HasItems()) {
            for (ptr<const Item> item : cr->GetInvItems()) {
                auto slot {item->GetCritterSlot()};

                if (slot != CritterItemSlot::Inventory && item->CanSendItem(true) && !item->GetHideSprite() && !item->GetAlwaysHideSprite() &&
                    (!options.AllowViewItem || options.AllowViewItem(item))) {
                    actor.Equipment.emplace_back(MapSceneEquipment {static_cast<uint8_t>(slot), item->GetProtoId()});
                }
            }
        }

        if (options.SelectCritterAppearance) {
            actor.Appearance = options.SelectCritterAppearance(cr, actor);
        }

        if (options.SelectMountSeat && !has_attachments) {
            has_attachments = cr->HasAttachedCritters() || cr->GetIsAttached() || cr->GetAttachMaster();
        }
    }

    if (has_attachments) {
        CaptureMapSceneSeating(frame, critters, options);
    }

    const_span<ptr<Item>> items {map->GetItems()};
    frame.Items.reserve(items.size());

    for (ptr<const Item> item : items) {
        frame.Items.emplace_back(CaptureMapSceneItem(item, false, options));
    }

    ptr<const StaticMap> baked {map->GetStaticMap()};

    if (map->HasRemovedStaticItems()) {
        // A persisted removal can outlive the baked item it referred to
        unordered_set<ident_t> removed {};

        for (ident_t id : map->GetRemovedStaticItemIds()) {
            if (baked->HasStaticItem(id) && removed.emplace(id).second) {
                frame.RemovedStaticItems.emplace_back(id);
            }
        }
    }

    // Skip the shared baked layer entirely unless this instance has added static items
    const_span<ptr<StaticItem>> static_items {map->GetStaticItems()};

    if (static_items.size() > baked->GetStaticItems().size() - frame.RemovedStaticItems.size()) {
        for (ptr<const StaticItem> item : static_items) {
            if (map->IsRuntimeStaticItem(item->GetId())) {
                frame.Items.emplace_back(CaptureMapSceneItem(item, true, options));
            }
        }
    }

    if (frame.HasView && !map->GetPlayerCritters().empty()) {
        CaptureMapSceneEyes(frame, critters);
    }

    return frame;
}

// Validate the property owner once per uninterrupted read under map cover. Keep callbacks outside both readers
static auto ReadMapSceneCritter(ptr<const Critter> cr) noexcept -> MapSceneCritter
{
    auto props {cr->GetProperties()};
    FO_VALIDATE_ENTITY_ACCESS_VALUE(props->GetEntity());

    return MapSceneCritter {
        .Id = cr->GetId(),
        .Proto = cr->GetProtoId(),
        .Hex = props->GetValueFast<mpos>(cr->GetPropertyHex()),
        .Dir = props->GetValueFast<mdir>(cr->GetPropertyDir()),
        .HexOffset = props->GetValueFast<ipos16>(cr->GetPropertyHexOffset()),
        .ControlledByPlayer = props->GetValueFast<bool>(cr->GetPropertyControlledByPlayer()),
        .ModelNameHash = ReadMapSceneHash(props, cr->GetPropertyModelName()),
        .Elevation = props->GetValueFast<int16_t>(cr->GetPropertyElevation()),
        .ScaleFactor = props->GetValueFast<int32_t>(cr->GetPropertyScaleFactor()),
        .HideSprite = props->GetValueFast<bool>(cr->GetPropertyHideSprite()),
        .MovingSpeed = props->GetValueFast<int32_t>(cr->GetPropertyMovingSpeed()),
    };
}

static auto CaptureBlockedStaticItems(ptr<const Map> map, const MapSceneOptions& options) -> vector<ident_t>
{
    vector<ident_t> blocked {};

    // MapBaker omits hidden items from the client layer. Other baked items can still be private
    for (ptr<const StaticItem> item : map->GetStaticMap()->GetStaticItems()) {
        if (!item->GetHidden() && (item->GetHideSprite() || item->GetAlwaysHideSprite() || !options.AllowViewItem(item))) {
            blocked.emplace_back(item->GetId());
        }
    }

    return blocked;
}

static auto CaptureMapSceneItem(ptr<const Item> item, bool runtime_static, const MapSceneOptions& options) -> MapSceneItem
{
    MapSceneItem entry {ReadMapSceneItem(item, runtime_static)};
    entry.Blocked = !options.AllowViewItem || entry.Hidden || entry.HideSprite || entry.AlwaysHideSprite || !options.AllowViewItem(item);

    if (!runtime_static && options.SelectItemPose) {
        entry.Pose = options.SelectItemPose(item);
    }

    return entry;
}

static auto ReadMapSceneItem(ptr<const Item> item, bool runtime_static) noexcept -> MapSceneItem
{
    auto props {item->GetProperties()};
    FO_VALIDATE_ENTITY_ACCESS_VALUE(props->GetEntity());

    return MapSceneItem {
        .Id = item->GetId(),
        .Proto = item->GetProtoId(),
        .Hex = props->GetValueFast<mpos>(item->GetPropertyHex()),
        .Dir = props->GetValueFast<mdir>(item->GetPropertyDir()),
        .Hidden = props->GetValueFast<bool>(item->GetPropertyHidden()),
        .RuntimeStatic = runtime_static,
        .PicMapHash = ReadMapSceneHash(props, item->GetPropertyPicMap()),
        .Offset = props->GetValueFast<ipos16>(item->GetPropertyOffset()),
        .HideSprite = props->GetValueFast<bool>(item->GetPropertyHideSprite()),
        .AlwaysHideSprite = props->GetValueFast<bool>(item->GetPropertyAlwaysHideSprite()),
    };
}

// Keep string table lookup off the thread holding the map. The receiver resolves both names in the originating engine
static auto ReadMapSceneHash(ptr<const Properties> props, ptr<const Property> prop) noexcept -> hstring::hash_t
{
    FO_STRONG_ASSERT(prop->IsBaseTypeHash(), "Map scene property must contain a hash", prop->GetName());
    return props->GetValueFast<hstring::hash_t>(prop);
}

static void CaptureMapSceneSeating(MapSceneFrame& frame, const_span<ptr<Critter>> critters, const MapSceneOptions& options)
{
    FO_TRACE_ZONE(Entity);

    struct Membership
    {
        size_t Index {};
        size_t Listings {};
        bool Resolved {};
    };

    unordered_map<ptr<const Critter>, Membership> members {};
    members.reserve(critters.size());
    unordered_map<ident_t, size_t> claims {};

    for (size_t i {}; i < critters.size(); i++) {
        ptr<const Critter> cr {critters[i]};
        members.emplace(cr, Membership {.Index = i});

        if (ident_t master {cr->GetAttachMaster()}) {
            claims[master]++;
        }
    }

    // Count both directions independently. An attachment can point outside this map during a transfer
    for (ptr<const Critter> carrier : critters) {
        for (ptr<const Critter> rider : carrier->GetAttachedCritters()) {
            if (auto it {members.find(rider)}; it != members.end()) {
                it->second.Listings++;
            }
        }
    }

    for (size_t i {}; i < critters.size(); i++) {
        ptr<const Critter> carrier {critters[i]};
        const auto& actor {frame.Critters[i]};
        auto attached {carrier->GetAttachedCritters()};

        if (attached.empty() || actor.Blocked || actor.ControlledByPlayer || carrier->IsDestroyed() || carrier->IsDestroying() ||
            carrier->GetMapId() != frame.MapId || carrier->GetIsAttached() || carrier->GetAttachMaster() || members.at(carrier).Listings != 0) {
            continue;
        }

        auto expected {claims.find(actor.Id)};
        if (expected == claims.end() || expected->second != attached.size()) {
            continue;
        }

        MapSceneSeatGroup group {.Carrier = actor.Id};
        group.Riders.reserve(attached.size());

        for (ptr<const Critter> rider : attached) {
            // Prove membership before reading any state from the other endpoint
            auto it {members.find(rider)};
            if (it == members.end() || it->second.Listings != 1 || frame.Critters[it->second.Index].Blocked ||
                rider->IsDestroyed() || rider->IsDestroying() || rider->GetMapId() != frame.MapId || !rider->GetIsAttached() ||
                rider->GetAttachMaster() != actor.Id || rider->HasAttachedCritters() || claims.contains(rider->GetId())) {
                break;
            }

            auto seat {options.SelectMountSeat(carrier, rider)};
            if (!seat) {
                break;
            }

            group.Riders.emplace_back(MapSceneRider {.Actor = rider->GetId(), .Seat = *seat});
        }

        if (group.Riders.size() != attached.size()) {
            continue;
        }

        std::ranges::sort(group.Riders, {}, &MapSceneRider::Seat);
        if (group.Riders.front().Seat != 0 || std::ranges::adjacent_find(group.Riders, {}, &MapSceneRider::Seat) != group.Riders.end()) {
            continue;
        }

        members.at(carrier).Resolved = true;

        for (ptr<const Critter> rider : attached) {
            members.at(rider).Resolved = true;
        }

        frame.Seating.emplace_back(std::move(group));
    }

    // Exclude incomplete groups before building the eyes. Retain no partial seat or ownership data
    for (ptr<const Critter> cr : critters) {
        const auto& member {members.at(cr)};
        auto& actor {frame.Critters[member.Index]};

        if (!member.Resolved && (actor.AttachmentInTransit || member.Listings != 0 || cr->GetIsAttached() ||
                                    cr->GetAttachMaster() || cr->HasAttachedCritters() || claims.contains(cr->GetId()))) {
            actor.Blocked = true;
            frame.UnresolvedSeating.emplace_back(cr->GetId());
        }
    }
}

static void CaptureMapSceneEyes(MapSceneFrame& frame, const_span<ptr<Critter>> critters)
{
    // Read the delivered visibility cache under map cover. Do not retrace sight lines or consult spectator views
    for (size_t i {}; i < critters.size(); i++) {
        const auto& actor {frame.Critters[i]};

        if (!actor.ControlledByPlayer || actor.Blocked) {
            continue;
        }

        ptr<const Critter> viewer {critters[i]};
        auto& eye {frame.Eyes.emplace_back(MapSceneEye {.Id = actor.Id})};

        for (const auto& target : frame.Critters) {
            if (!target.Blocked && (target.Id == actor.Id || viewer->GetVisibleCritterMode(target.Id) == CritterVisibilityMode::Full)) {
                eye.Critters.emplace_back(target.Id);
            }
        }

        if (frame.Items.empty()) {
            continue;
        }

        const auto& visible_items {viewer->GetVisibleItems()};
        if (visible_items.empty()) {
            continue;
        }

        for (const auto& item : frame.Items) {
            if (!item.Blocked && visible_items.contains(item.Id)) {
                eye.Items.emplace_back(item.Id);
            }
        }
    }
}

static constexpr timespan MIN_SCENE_RETRY_DELAY {std::chrono::milliseconds {10}};

MapSceneSchedule::MapSceneSchedule(timespan interval) :
    _interval {interval},
    _regularDelay {std::max(MIN_SCENE_RETRY_DELAY, timespan {std::chrono::nanoseconds {interval.nanoseconds() / 7}})},
    _tailDelay {std::max(MIN_SCENE_RETRY_DELAY, timespan {std::chrono::nanoseconds {interval.nanoseconds() / 35}})}
{
    FO_VERIFY_AND_THROW(interval > timespan::zero, "Map scene interval must be positive");
}

auto MapSceneSchedule::BeginPass(nanotime job_time) noexcept -> bool
{
    if (_offset == timespan::zero) {
        _start = job_time;
    }

    return _interval - _offset < _tailDelay + _tailDelay || _interval - (job_time - _start) <= MIN_SCENE_RETRY_DELAY;
}

auto MapSceneSchedule::EndPass(nanotime job_time, bool retry) noexcept -> timespan
{
    // A retry cannot reclaim time already charged to its scheduled slot
    timespan elapsed {std::max(_offset, job_time - _start)};

    if (!retry) {
        _offset = timespan::zero;
        return std::max(std::min(_interval, MIN_SCENE_RETRY_DELAY), _interval - elapsed);
    }

    // Give a short-lived holder an early chance to finish without shifting any regular slots
    if (_offset == timespan::zero && _regularDelay - elapsed >= MIN_SCENE_RETRY_DELAY + MIN_SCENE_RETRY_DELAY) {
        _offset = elapsed + MIN_SCENE_RETRY_DELAY;
        return MIN_SCENE_RETRY_DELAY;
    }

    // Only the early retry can have a nonzero offset before the first regular slot
    if (_offset < _regularDelay) {
        _offset = timespan::zero;
    }

    // Skip expired slots, keeping one final attempt even if the pass itself ran past the deadline
    do {
        timespan remaining {_interval - _offset};
        _offset += remaining >= _regularDelay + _regularDelay ? _regularDelay : _tailDelay;
    } while (_offset <= elapsed && _interval - _offset >= _tailDelay + _tailDelay);

    return std::max(MIN_SCENE_RETRY_DELAY, _offset - elapsed);
}

MapSceneRecorder::MapSceneRecorder(MapSceneOptions options, function<bool(MapSceneFrame&&)> consume) :
    _options {std::move(options)},
    _consume {std::move(consume)}
{
    FO_VERIFY_AND_THROW(_consume, "Missing map scene consumer");
    FO_VERIFY_AND_THROW(_options.SlowCycleThreshold >= timespan::zero, "Negative map scene cycle threshold");

    if (_options.SlowCycleThreshold > timespan::zero) {
        _slowCycles.resize(SLOW_CYCLE_CAPACITY);
    }

    if (TracesPassTimings()) {
        _trace.resize(TRACE_CAPACITY);
    }
}

auto MapSceneRecorder::GetTraceCycle(size_t index) const -> const MapSceneCycle&
{
    FO_VERIFY_AND_THROW(index < _passReport.Stored, "Map scene trace index out of bounds", index, _passReport.Stored);

    size_t oldest {_passReport.Stored == TRACE_CAPACITY ? _nextTrace : 0};
    return _trace[(oldest + index) % TRACE_CAPACITY];
}

void MapSceneRecorder::RecordPass(nanotime wall_start, nanotime active_start, nanotime active_end, timespan delay, bool retry, timespan dispatch_lag) noexcept
{
    // Count each eligible instance once per full walk, including busy and empty maps
    if (!retry) {
        _passReport.LastActiveMaps = _activeMapsInPass;
        _passReport.PeakActiveMaps = std::max(_passReport.PeakActiveMaps, _activeMapsInPass);
    }

    _activeMapsInPass = 0;

    // The returned delay starts after the job and its cleanup. Measure all excess time on the same active clock
    timespan lag {_passReport.Full == 0 ? timespan::zero : std::max(timespan::zero, (active_start - _passEnd) - _passDelay)};

    if (retry) {
        _cycle.Retries++;
        _cycle.RetryLag += lag;

        if (MeasuresDispatchLag()) {
            _cycle.RetryDispatchLag += dispatch_lag;
        }

        _passReport.Retry++;
        _passReport.MaxRetryLag = std::max(_passReport.MaxRetryLag, lag);
    }
    else {
        // The wait for this full pass belongs to the cycle that requested it
        if (_passReport.Full != 0) {
            _cycle.Wall = wall_start - _cycle.Start;
            _cycle.Active = active_start - _cycleStart;
            _cycle.FullLag = lag;

            if (MeasuresDispatchLag()) {
                _cycle.FullDispatchLag = dispatch_lag;
            }

            if (!_slowCycles.empty() && _cycle.Wall > _options.SlowCycleThreshold) {
                RetainSlowCycle();
            }

            if (TracesPassTimings()) {
                _trace[_nextTrace] = _cycle;
                _nextTrace = (_nextTrace + 1) % TRACE_CAPACITY;

                if (_passReport.Stored < TRACE_CAPACITY) {
                    _passReport.Stored++;
                }
                else {
                    _passReport.Overwritten++;
                }
            }

            if (_passReport.Full == 1 || _cycle.Wall > _passReport.Longest.Wall) {
                _passReport.Longest = _cycle;
            }
        }

        _passReport.Full++;
        _passReport.MaxFullLag = std::max(_passReport.MaxFullLag, lag);
        _cycle = MapSceneCycle {.Start = wall_start};
        _cycleStart = active_start;
    }

    timespan scan {active_end - active_start};
    _passReport.MaxScan = std::max(_passReport.MaxScan, scan);
    _cycle.Scan += scan;
    _cycle.Delay += delay;
    _passEnd = active_end;
    _passDelay = delay;
}

void MapSceneRecorder::RetainSlowCycle() noexcept
{
    // Storage is fixed before the first job. Once full, a shorter cycle touches no entries
    size_t slot {std::min(_passReport.SlowCount, _slowCycles.size())};
    _passReport.SlowCount++;

    while (slot > 0 && _slowCycles[slot - 1].Wall < _cycle.Wall) {
        if (slot < _slowCycles.size()) {
            _slowCycles[slot] = _slowCycles[slot - 1];
        }

        slot--;
    }

    if (slot < _slowCycles.size()) {
        _slowCycles[slot] = _cycle;
    }
}

auto MapSceneRecorder::TrySample(ptr<Map> map, bool last_attempt) noexcept -> bool
{
    bool complete {true};

    // A registered map can still be generating its first scene. The initial boundary covers that interval
    if (_active && (!_options.IncludeBoundaries || map->_sceneStarted.load(std::memory_order_acquire))) {
        _activeMapsInPass++;

        safe_call([this, map, last_attempt, &complete] {
            scope_fail fail {[this]() noexcept { Fail(); }};
            complete = RecordSample(map);

            if (!complete) {
                complete = OnBusyMap(map->GetId(), last_attempt);
            }
        });
    }

    return complete;
}

auto MapSceneRecorder::OnBusyMap(ident_t map_id, bool last_attempt) -> bool
{
    FO_TRACE_ZONE(Entity);

    // Timestamp contention before waiting for a concurrent handoff
    nanotime stamp {nanotime::now()};
    scoped_lock lock {_delivery};

    if (!last_attempt) {
        auto it {_requests.find(map_id)};
        if (it != _requests.end() && !it->second.Request) {
            _requests.erase(it);
            return true;
        }

        uint64_t attempt {_deferredSamples.fetch_add(1, std::memory_order_relaxed)};

        if (_options.IncludeBoundaries && it == _requests.end()) {
            _requests.emplace(map_id, PendingSample {.Request = attempt});
            _waiting.fetch_add(1, std::memory_order_relaxed);
        }

        return false;
    }

    // Attribute a miss only on the final failed acquisition, never on a successful retry
    if (_options.TracePassTimings) {
        auto it {_requests.find(map_id)};
        if (it != _requests.end() && it->second.Request && it->second.SeenAtScriptExit) {
            _scriptExitMisses.fetch_add(1, std::memory_order_relaxed);
        }
    }

    if (FinishRetry(map_id)) {
        return true;
    }

    _missedSamples.fetch_add(1, std::memory_order_relaxed);

    if (_active && _options.OnMissedSample) {
        _options.OnMissedSample(map_id, stamp);
    }

    return false;
}

bool MapSceneRecorder::FinishRetry(ident_t map_id)
{
    auto it {_requests.find(map_id)};

    if (it == _requests.end()) {
        return false;
    }

    bool completed {!it->second.Request};
    _requests.erase(it);

    if (!completed) {
        _waiting.fetch_sub(1, std::memory_order_relaxed);
    }

    return completed;
}

void MapSceneRecorder::CompleteDeferredSample(ptr<Map> map) noexcept
{
    if (!HasDeferredSamples()) {
        return;
    }

    safe_call([this, map] {
        scope_fail fail {[this]() noexcept { Fail(); }};
        auto entity_lock {map->GetEntityLock()};

        if (!entity_lock || !entity_lock->IsLockedByCurrentThread() || map->IsDestroyed() || map->IsDestroying()) {
            return;
        }

        optional<uint64_t> request {};
        {
            scoped_lock lock {_delivery};
            auto it {_requests.find(map->GetId())};

            if (it == _requests.end() || !it->second.Request) {
                return;
            }

            request = it->second.Request;
        }

        RecordCovered(map, MapSceneMoment::Sample, request);
    });
}

void MapSceneRecorder::TraceScriptExit(ptr<const Map> map) noexcept
{
    if (!_options.TracePassTimings || !HasDeferredSamples()) {
        return;
    }

    auto owner {map->GetEntityLock()};

    if (!owner || !owner->IsLockedByCurrentThread() || map->IsDestroyed() || map->IsDestroying() || !map->_sceneStarted.load(std::memory_order_acquire)) {
        return;
    }

    ident_t id {map->GetId()};

    if (!_delivery.try_lock()) {
        _scriptExitBusy.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    auto it {_requests.find(id)};

    if (it != _requests.end() && it->second.Request && !it->second.SeenAtScriptExit) {
        it->second.SeenAtScriptExit = true;
        _scriptExitRequests.fetch_add(1, std::memory_order_relaxed);
    }

    _delivery.unlock();
}

void MapSceneRecorder::TrySampleBeforeScriptRelease(ptr<const Map> map) noexcept
{
    if (!_options.SampleBeforeScriptRelease || !_options.IncludeBoundaries || !HasDeferredSamples()) {
        return;
    }

    safe_call([this, map] {
        scope_fail fail {[this]() noexcept { Fail(); }};
        CoveredCopy state {};
        auto frame {TryCopyCovered(map, state, true)};

        if (!frame || !state.Request) {
            return;
        }

        if (!_delivery.try_lock()) {
            return;
        }

        // Release before reporting a callback failure. Fail() serializes the stop on the same mutex
        {
            scope_fail unlock {[this]() FO_TSA_RELEASE(_delivery) noexcept { _delivery.unlock(); }};
            DeliverCovered(*frame, state.Request, map->_scenePopulationRevision);
        }

        _delivery.unlock();
    });
}

void MapSceneRecorder::RecordBoundary(ptr<const Map> map, MapSceneMoment moment) noexcept
{
    if (_options.IncludeBoundaries && _active) {
        safe_call([this, map, moment] {
            scope_fail fail {[this]() noexcept { Fail(); }};
            RecordCovered(map, moment);
        });
    }
}

void MapSceneRecorder::RecordAttachmentChange(ptr<const Critter> first, ptr<const Critter> second, bool committed) noexcept
{
    FO_TRACE_ZONE(Entity);

    if (!_options.OnAttachmentChange || !_active) {
        return;
    }

    safe_call([this, first, second, committed] {
        scope_fail fail {[this]() noexcept { Fail(); }};

        if (!committed) {
            _options.OnAttachmentChange(std::nullopt);
            return;
        }

        // A departing endpoint can already be off map while its former partner is still in the scene
        nanotime stamp {nanotime::now()};
        ident_t first_map {first->GetMapId()};
        ident_t second_map {second->GetMapId()};

        if (first_map || second_map) {
            _options.OnAttachmentChange(MapSceneAttachmentChange {stamp, first_map, first->GetId(), second_map, second->GetId()});
        }
    });
}

auto MapSceneRecorder::TryCopyStaleScene(ptr<const Map> map) -> optional<MapSceneFrame>
{
    optional<MapSceneFrame> result {};
    (void)TrySupplement(map, false, [&result](MapSceneFrame&& frame) {
        result.emplace(std::move(frame));
        return true;
    });

    return result;
}

auto MapSceneRecorder::TrySubmitPopulationChange(ptr<const Map> map, const function<bool(MapSceneFrame&&)>& submit) -> bool
{
    return TrySupplement(map, true, submit);
}

auto MapSceneRecorder::TrySupplement(ptr<const Map> map, bool population_changed, const function<bool(MapSceneFrame&&)>& submit) -> bool
{
    FO_TRACE_ZONE(Entity);

    if (!submit || _options.SupplementAfter <= timespan::zero || !_options.IncludeBoundaries || !_active) {
        return false;
    }

    CoveredCopy state {.PopulationChanged = population_changed};
    auto frame {TryCopyCovered(map, state, false)};

    if (!frame) {
        return false;
    }

    if (!_delivery.try_lock()) {
        return false;
    }

    bool accepted {};
    {
        scope_fail unlock {[this]() FO_TSA_RELEASE(_delivery) noexcept { _delivery.unlock(); }};
        accepted = CommitSupplement(*frame, state, submit);
    }

    _delivery.unlock();
    return accepted;
}

auto MapSceneRecorder::TryCopyCovered(ptr<const Map> map, CoveredCopy& state, bool deferred) -> optional<MapSceneFrame>
{
    auto owner {map->GetEntityLock()};

    if (!owner || !owner->IsLockedByCurrentThread() || map->IsDestroyed() || map->IsDestroying() || !map->_sceneStarted.load(std::memory_order_acquire)) {
        return std::nullopt;
    }

    ident_t id {map->GetId()};
    hstring proto {map->GetProtoId()};

    if (!_delivery.try_lock()) {
        return std::nullopt;
    }

    bool prepared {PrepareCoveredCopy(id, proto, state, deferred)};
    _delivery.unlock();

    if (!prepared) {
        return std::nullopt;
    }

    if (state.Served) {
        state.PopulationRevision = map->_scenePopulationRevision;

        if (state.Served->Revision == state.PopulationRevision) {
            return std::nullopt;
        }
    }

    MapSceneFrame frame {CaptureMapSceneInstance(map, _options)};

    if (state.BlockedStatic) {
        frame.BlockedStaticItems = *state.BlockedStatic;
    }

    if (map->GetEntityLock() != owner || !owner->IsLockedByCurrentThread() || map->IsDestroyed() || map->IsDestroying() ||
        !map->_sceneStarted.load(std::memory_order_acquire) || map->GetId() != id || map->GetProtoId() != proto || map->GetLocId() != frame.LocationId ||
        (state.Served && map->_scenePopulationRevision != state.PopulationRevision)) {
        return std::nullopt;
    }

    return frame;
}

bool MapSceneRecorder::PrepareCoveredCopy(ident_t id, hstring proto, CoveredCopy& state, bool deferred) const noexcept
{
    if (!_active) {
        return false;
    }

    // Only a new arrival can supplement a served request before the sampler acknowledges it
    if (auto request {_requests.find(id)}; request != _requests.end()) {
        if (request->second.Request) {
            state.Request = request->second.Request;
        }
        else if (!deferred && state.PopulationChanged && request->second.Served) {
            state.Served = request->second.Served;
        }
        else {
            return false;
        }
    }

    if (deferred) {
        if (!state.Request) {
            return false;
        }
    }
    else {
        auto last {_lastCopy.find(id)};

        // A recent creation frame or another group's arrival cannot describe the new occupants
        if (last == _lastCopy.end() || (!state.PopulationChanged && nanotime::now() - last->second < _options.SupplementAfter)) {
            return false;
        }

        state.Previous = last->second;
    }

    if (_options.AllowViewCritter && _options.AllowViewItem) {
        auto layer {_blockedStatic.find(proto)};

        if (layer == _blockedStatic.end()) {
            return false;
        }

        // Pin only immutable storage. The potentially allocating vector copy happens after unlocking
        state.BlockedStatic = layer->second;
    }

    return true;
}

bool MapSceneRecorder::CommitSupplement(MapSceneFrame& frame, const CoveredCopy& state, const function<bool(MapSceneFrame&&)>& submit)
{
    ident_t id {frame.MapId};
    auto last {_lastCopy.find(id)};

    if (!_active || last == _lastCopy.end() || last->second != state.Previous) {
        return false;
    }

    auto request {_requests.find(id)};

    if (state.Served) {
        if (request == _requests.end() || request->second.Request || !request->second.Served ||
            request->second.Served->Request != state.Served->Request || request->second.Served->Revision != state.Served->Revision) {
            return false;
        }
    }
    else if (request == _requests.end() ? state.Request.has_value() : !request->second.Request || request->second.Request != state.Request) {
        return false;
    }

    nanotime stamp {nanotime::now()};
    frame.CaptureToHandoff = stamp - frame.Time;
    frame.Time = stamp;

    // A declined extra frame neither starts a cooldown nor completes the periodic request
    if (!submit(std::move(frame))) {
        return false;
    }

    if (state.Served) {
        request->second.Served->Revision = state.PopulationRevision;
    }

    last->second = stamp;
    return true;
}

auto MapSceneRecorder::Capture(ptr<const Map> map) -> MapSceneFrame
{
    MapSceneFrame frame {CaptureMapSceneInstance(map, _options)};

    if (!frame.HasView) {
        return frame;
    }

    shared_ptr<const vector<ident_t>> layer {};
    {
        scoped_lock lock {_delivery};

        if (auto it {_blockedStatic.find(frame.MapProto)}; it != _blockedStatic.end()) {
            layer = it->second;
        }
    }

    if (layer) {
        frame.BlockedStaticItems = *layer;
        return frame;
    }

    // Different instances share the same immutable base. Never run predicates under the delivery lock
    frame.BlockedStaticItems = CaptureBlockedStaticItems(map, _options);
    layer = safe_alloc::make_shared<const vector<ident_t>>(frame.BlockedStaticItems);

    {
        scoped_lock lock {_delivery};
        _blockedStatic.try_emplace(frame.MapProto, std::move(layer));
    }

    return frame;
}

auto MapSceneRecorder::RecordSample(ptr<Map> map) -> bool
{
    FO_TRACE_ZONE(Entity);

    MapSceneFrame frame {};
    {
        ScopedSyncContext sync {};
        if (!sync.GetContext().TrySyncEntity(map)) {
            return false;
        }

        if (_options.IncludeBoundaries) {
            scoped_lock lock {_delivery};

            if (FinishRetry(map->GetId())) {
                return true;
            }
        }

        if (map->IsDestroyed() || map->IsDestroying()) {
            return true;
        }

        if (_options.IncludeBoundaries) {
            RecordCovered(map, MapSceneMoment::Sample);
            return true;
        }

        frame = Capture(map);
    }

    if (!_consume(std::move(frame))) {
        _active = false;
    }

    return true;
}

void MapSceneRecorder::RecordCovered(ptr<const Map> map, MapSceneMoment moment, optional<uint64_t> request)
{
    MapSceneFrame frame {Capture(map)};
    frame.Moment = moment;

    // Independent maps can finish copying in any order. Stamp a covered observation at handoff
    // and serialize only the consumer, never the walk over entities
    scoped_lock lock {_delivery};
    DeliverCovered(frame, request, request ? map->_scenePopulationRevision : uint64_t {});
}

void MapSceneRecorder::DeliverCovered(MapSceneFrame& frame, optional<uint64_t> request, uint64_t population_revision)
{
    MapSceneMoment moment {frame.Moment};

    if (!_active) {
        return;
    }

    auto pending {_requests.end()};

    if (request || moment != MapSceneMoment::Sample) {
        // The last attempt can close the request while this job is copying. A boundary also ends the old cycle
        pending = _requests.find(frame.MapId);

        if (request && (pending == _requests.end() || pending->second.Request != request)) {
            return;
        }

        if (pending != _requests.end()) {
            pending->second.Served.reset();

            if (pending->second.Request) {
                pending->second.Request.reset();
                _waiting.fetch_sub(1, std::memory_order_relaxed);
            }
        }
    }

    nanotime handoff {nanotime::now()};
    frame.CaptureToHandoff = handoff - frame.Time;
    frame.Time = handoff;

    ident_t id {frame.MapId};

    if (!_consume(std::move(frame))) {
        _active = false;
        return;
    }

    if (request) {
        _jobSamples.fetch_add(1, std::memory_order_relaxed);

        if (_options.SupplementAfter > timespan::zero) {
            pending->second.Served = ServedPopulation {*request, population_revision};
        }
    }

    if (_options.SupplementAfter > timespan::zero) {
        if (moment == MapSceneMoment::Destroy || moment == MapSceneMoment::Final) {
            _lastCopy.erase(id);
        }
        else {
            _lastCopy.insert_or_assign(id, handoff);
        }
    }
}

void MapSceneRecorder::Fail() noexcept
{
    // Serialize the stop with handoffs, then notify the host outside the delivery lock
    {
        scoped_lock lock {_delivery};

        if (!_active.exchange(false)) {
            return;
        }
    }

    if (_options.OnFailure) {
        safe_call([this] { _options.OnFailure(); });
    }
}

FO_END_NAMESPACE
