// FOnline Engine
// SPDX-License-Identifier: MIT

#include "MapScene.h"

#include "Critter.h"
#include "Item.h"
#include "Map.h"

FO_BEGIN_NAMESPACE

static auto CaptureMapSceneItem(ptr<const Item> item, bool runtime_static) -> MapSceneItem;

auto CaptureMapScene(ptr<const Map> map) -> MapSceneFrame
{
    FO_TRACE_ZONE(Entity);

    MapSceneFrame frame {};
    frame.Time = nanotime::now();
    frame.MapId = map->GetId();
    frame.MapProto = map->GetProtoId();
    frame.LocationId = map->GetLocId();

    const_span<ptr<Critter>> critters {map->GetCritters()};
    frame.Critters.reserve(critters.size());

    for (ptr<const Critter> cr : critters) {
        frame.Critters.emplace_back(MapSceneCritter {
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
        });
    }

    const_span<ptr<Item>> items {map->GetItems()};
    frame.Items.reserve(items.size());

    for (ptr<const Item> item : items) {
        frame.Items.emplace_back(CaptureMapSceneItem(item, false));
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
                frame.Items.emplace_back(CaptureMapSceneItem(item, true));
            }
        }
    }

    return frame;
}

static auto CaptureMapSceneItem(ptr<const Item> item, bool runtime_static) -> MapSceneItem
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
    };
}

FO_END_NAMESPACE
