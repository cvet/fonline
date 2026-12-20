// FOnline Engine
// SPDX-License-Identifier: MIT

#include "MapScene.h"

#include "Critter.h"
#include "EntitySync.h"
#include "Item.h"
#include "Map.h"
#include "Properties.h"

FO_BEGIN_NAMESPACE

static auto CaptureMapSceneInstance(ptr<const Map> map, const MapSceneOptions& options) -> MapSceneFrame;
static auto CaptureBlockedStaticItems(ptr<const Map> map, const MapSceneOptions& options) -> vector<ident_t>;
static auto CaptureMapSceneItem(ptr<const Item> item, bool runtime_static, const MapSceneOptions& options) -> MapSceneItem;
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

    for (ptr<const Critter> cr : critters) {
        auto& actor {frame.Critters.emplace_back(MapSceneCritter {
            .Id = cr->GetId(),
            .Proto = cr->GetProtoId(),
            .Hex = cr->GetHex(),
            .Dir = cr->GetDir(),
            .HexOffset = cr->GetHexOffset(),
            .ControlledByPlayer = cr->GetControlledByPlayer(),
            .ModelName = cr->GetModelName(),
            .Elevation = cr->GetElevation(),
            .ScaleFactor = cr->GetScaleFactor(),
            .HideSprite = cr->GetHideSprite(),
            .MovingSpeed = cr->GetMovingSpeed(),
        })};

        actor.Visuals.reserve(options.CritterVisuals.size());

        for (ptr<const Property> prop : options.CritterVisuals) {
            actor.Visuals.emplace_back(cr->GetProperties()->GetPlainDataValueAsInt(prop));
        }

        if (frame.HasView) {
            actor.Blocked = actor.HideSprite || cr->GetIsPlayerOffline() || actor.ControlledByPlayer != cr->HasPlayer() || !options.AllowViewCritter(cr);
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
    return MapSceneItem {
        .Id = item->GetId(),
        .Proto = item->GetProtoId(),
        .Hex = item->GetHex(),
        .Dir = item->GetDir(),
        .Hidden = item->GetHidden(),
        .RuntimeStatic = runtime_static,
        .PicMap = item->GetPicMap(),
        .Offset = item->GetOffset(),
        .HideSprite = item->GetHideSprite(),
        .AlwaysHideSprite = item->GetAlwaysHideSprite(),
        .Blocked = !options.AllowViewItem || item->GetHidden() || item->GetHideSprite() || item->GetAlwaysHideSprite() || !options.AllowViewItem(item),
    };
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

        for (const auto& item : frame.Items) {
            if (!item.Blocked && viewer->IsSeeItem(item.Id)) {
                eye.Items.emplace_back(item.Id);
            }
        }
    }
}

MapSceneRecorder::MapSceneRecorder(MapSceneOptions options, function<bool(MapSceneFrame&&)> consume) :
    _options {std::move(options)},
    _consume {std::move(consume)}
{
    FO_VERIFY_AND_THROW(_consume, "Missing map scene consumer");
}

auto MapSceneRecorder::TrySample(ptr<Map> map, bool last_attempt) noexcept -> bool
{
    bool complete {true};

    if (_active) {
        safe_call([this, map, &complete] {
            scope_fail fail {[this]() noexcept { Fail(); }};
            complete = RecordSample(map);
        });
    }

    if (!complete) {
        auto& counter {last_attempt ? _missedSamples : _deferredSamples};
        counter.fetch_add(1, std::memory_order_relaxed);
    }

    return complete;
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

auto MapSceneRecorder::Capture(ptr<const Map> map) -> MapSceneFrame
{
    MapSceneFrame frame {CaptureMapSceneInstance(map, _options)};

    if (!frame.HasView) {
        return frame;
    }

    {
        scoped_lock lock {_delivery};

        if (auto it {_blockedStatic.find(frame.MapProto)}; it != _blockedStatic.end()) {
            frame.BlockedStaticItems = it->second;
            return frame;
        }
    }

    // Different instances share the same immutable base. Never run predicates under the delivery lock
    frame.BlockedStaticItems = CaptureBlockedStaticItems(map, _options);
    {
        scoped_lock lock {_delivery};
        _blockedStatic.try_emplace(frame.MapProto, frame.BlockedStaticItems);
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

void MapSceneRecorder::RecordCovered(ptr<const Map> map, MapSceneMoment moment)
{
    MapSceneFrame frame {Capture(map)};
    frame.Moment = moment;

    // Independent maps can finish copying in any order. Stamp a covered observation at handoff
    // and serialize only the consumer, never the walk over entities
    scoped_lock lock {_delivery};

    if (!_active) {
        return;
    }

    frame.Time = nanotime::now();

    if (!_consume(std::move(frame))) {
        _active = false;
    }
}

void MapSceneRecorder::Fail() noexcept
{
    if (_active.exchange(false) && _options.OnFailure) {
        safe_call([this] { _options.OnFailure(); });
    }
}

FO_END_NAMESPACE
