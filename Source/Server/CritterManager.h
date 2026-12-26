// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "Critter.h"
#include "Geometry.h"
#include "Item.h"
#include "Map.h"
#include "Player.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

class ServerEngine;
class ProtoManager;
class EntityManager;
class MapManager;
class ItemManager;

FO_DECLARE_EXCEPTION(CritterManagerException);

class CritterManager final
{
public:
    CritterManager() = delete;
    explicit CritterManager(ptr<ServerEngine> engine);
    CritterManager(const CritterManager&) = delete;
    CritterManager(CritterManager&&) noexcept = delete;
    auto operator=(const CritterManager&) = delete;
    auto operator=(CritterManager&&) noexcept = delete;
    ~CritterManager() = default;

    [[nodiscard]] auto GetNonPlayerCritters() -> vector<refcount_ptr<Critter>>;
    [[nodiscard]] auto GetPlayerCritters() -> vector<refcount_ptr<Critter>>;

    FO_LTA_RUNS_SCRIPTS FO_LTA_PROVIDES_COVER auto CreateCritterOnMap(hstring proto_id, nptr<const Properties> props, ptr<Map> map, mpos hex, mdir dir) -> ptr<Critter>;
    FO_LTA_RUNS_SCRIPTS void DestroyCritter(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr);
    FO_LTA_RUNS_SCRIPTS void DestroyInventory(FO_LTA_OWNS_DESTRUCTION ptr<Critter> cr);
    FO_LTA_RUNS_SCRIPTS FO_LTA_PROVIDES_COVER auto AddItemToCritter(ptr<Critter> cr, FO_LTA_REQUIRES_COVER ptr<Item> item, bool send) -> ptr<Item>;
    FO_LTA_RUNS_SCRIPTS void RemoveItemFromCritter(ptr<Critter> cr, ptr<Item> item, bool send);

private:
    ptr<ServerEngine> _engine;
};

FO_END_NAMESPACE
