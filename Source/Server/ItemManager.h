// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "Critter.h"
#include "Geometry.h"
#include "Item.h"
#include "Map.h"

FO_BEGIN_NAMESPACE

class ServerEngine;
class ProtoManager;
class EntityManager;
class MapManager;
class CritterManager;

FO_DECLARE_EXCEPTION(ItemManagerException);

class ItemManager final
{
public:
    ItemManager() = delete;
    explicit ItemManager(ptr<ServerEngine> engine);
    ItemManager(const ItemManager&) = delete;
    ItemManager(ItemManager&&) noexcept = delete;
    auto operator=(const ItemManager&) = delete;
    auto operator=(ItemManager&&) noexcept = delete;
    ~ItemManager() = default;

    FO_LTA_RUNS_SCRIPTS FO_LTA_PROVIDES_COVER auto CreateItem(hstring pid, nptr<const Properties> props) -> ptr<Item>;
    FO_LTA_RUNS_SCRIPTS FO_LTA_PROVIDES_COVER auto CreateItemOnHex(ptr<Map> map, mpos hex, mdir dir, hstring pid, nptr<const Properties> props) -> ptr<Item>;
    FO_LTA_RUNS_SCRIPTS FO_LTA_PROVIDES_COVER auto CloneItem(ptr<Item> source) -> ptr<Item>;
    FO_LTA_RUNS_SCRIPTS void DestroyItem(FO_LTA_ACCEPTS_DESTROYED ptr<Item> item);
    // For a holder that goes away: an item already being destroyed further up the stack only leaves the holder
    FO_LTA_RUNS_SCRIPTS void DestroyHeldItem(ptr<Item> item);
    FO_LTA_RUNS_SCRIPTS void ReleaseEndingItem(ptr<Item> item);
    FO_LTA_RUNS_SCRIPTS auto MoveItem(ptr<Item> item, ptr<Critter> to_cr) -> nptr<Item>;
    FO_LTA_RUNS_SCRIPTS auto MoveItem(ptr<Item> item, ptr<Map> to_map, mpos to_hex, mdir to_dir) -> nptr<Item>;
    FO_LTA_RUNS_SCRIPTS auto MoveItem(ptr<Item> item, ptr<Item> to_cont, const any_t& stack_id) -> nptr<Item>;

private:
    FO_LTA_HOLDER_COVER auto GetItemHolder(ptr<Item> item) -> ptr<Entity>;
    FO_LTA_RUNS_SCRIPTS void RemoveItemHolder(ptr<Item> item, ptr<Entity> holder);
    auto GetMoveSourceHolder(ptr<Item> item) -> nptr<Entity>;

    ptr<ServerEngine> _engine;
};

FO_END_NAMESPACE
