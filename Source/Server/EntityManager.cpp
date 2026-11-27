// FOnline Engine
// SPDX-License-Identifier: MIT

#include "EntityManager.h"

#include "CritterManager.h"
#include "EntitySync.h"
#include "ItemManager.h"
#include "MapManager.h"
#include "PropertiesSerializer.h"
#include "ProtoManager.h"
#include "Server.h"

FO_BEGIN_NAMESPACE

EntityManager::EntityManager(ptr<ServerEngine> engine) :
    _engine {engine},
    _playerTypeName {engine->Hashes.to_hashed_string(Player::ENTITY_TYPE_NAME)},
    _locationTypeName {engine->Hashes.to_hashed_string(Location::ENTITY_TYPE_NAME)},
    _mapTypeName {engine->Hashes.to_hashed_string(Map::ENTITY_TYPE_NAME)},
    _critterTypeName {engine->Hashes.to_hashed_string(Critter::ENTITY_TYPE_NAME)},
    _itemTypeName {engine->Hashes.to_hashed_string(Item::ENTITY_TYPE_NAME)},
    _playerCollectionName {engine->Hashes.to_hashed_string(strex("{}s", Player::ENTITY_TYPE_NAME))},
    _locationCollectionName {engine->Hashes.to_hashed_string(strex("{}s", Location::ENTITY_TYPE_NAME))},
    _mapCollectionName {engine->Hashes.to_hashed_string(strex("{}s", Map::ENTITY_TYPE_NAME))},
    _critterCollectionName {engine->Hashes.to_hashed_string(strex("{}s", Critter::ENTITY_TYPE_NAME))},
    _itemCollectionName {engine->Hashes.to_hashed_string(strex("{}s", Item::ENTITY_TYPE_NAME))},
    _protoMigrationRuleName {engine->Hashes.to_hashed_string("Proto")}
{
}

auto EntityManager::GetEntity(ident_t id) const noexcept -> refcount_nptr<const ServerEntity>
{
    shared_lock lock {_registryLock};

    if (auto it {_allEntities.find(id)}; it != _allEntities.end()) {
        return it->second;
    }

    return nullptr;
}

auto EntityManager::GetEntity(ident_t id) noexcept -> refcount_nptr<ServerEntity>
{
    shared_lock lock {_registryLock};

    if (auto it {_allEntities.find(id)}; it != _allEntities.end()) {
        return it->second;
    }

    return nullptr;
}

auto EntityManager::GetEntities() noexcept -> vector<refcount_ptr<ServerEntity>>
{
    FO_TRACE_ZONE(Entity);

    shared_lock lock {_registryLock};

    vector<refcount_ptr<ServerEntity>> result {};
    result.reserve(_allEntities.size());

    for (auto& [id, ptr] : _allEntities) {
        result.emplace_back(ptr);
    }

    return result;
}

auto EntityManager::GetEntitiesCount() const noexcept -> size_t
{
    shared_lock lock {_registryLock};

    return _allEntities.size();
}

auto EntityManager::GetPlayer(ident_t id) const noexcept -> refcount_nptr<const Player>
{
    shared_lock lock {_registryLock};

    if (auto it {_allPlayers.find(id)}; it != _allPlayers.end()) {
        return it->second.try_hold_ref();
    }

    return nullptr;
}

auto EntityManager::GetPlayer(ident_t id) noexcept -> refcount_nptr<Player>
{
    shared_lock lock {_registryLock};

    if (auto it {_allPlayers.find(id)}; it != _allPlayers.end()) {
        return it->second.try_hold_ref();
    }

    return nullptr;
}

auto EntityManager::GetPlayers() noexcept -> vector<refcount_ptr<Player>>
{
    FO_TRACE_ZONE(Entity);

    shared_lock lock {_registryLock};

    vector<refcount_ptr<Player>> result {};
    result.reserve(_allPlayers.size());

    for (auto& [id, ptr] : _allPlayers) {
        result.emplace_back(ptr.hold_ref());
    }

    return result;
}

auto EntityManager::GetPlayersCount() const noexcept -> size_t
{
    shared_lock lock {_registryLock};

    return _allPlayers.size();
}

auto EntityManager::GetLocation(ident_t id) const noexcept -> refcount_nptr<const Location>
{
    shared_lock lock {_registryLock};

    if (auto it {_allLocations.find(id)}; it != _allLocations.end()) {
        return it->second.try_hold_ref();
    }

    return nullptr;
}

auto EntityManager::GetLocation(ident_t id) noexcept -> refcount_nptr<Location>
{
    shared_lock lock {_registryLock};

    if (auto it {_allLocations.find(id)}; it != _allLocations.end()) {
        return it->second.try_hold_ref();
    }

    return nullptr;
}

auto EntityManager::GetLocations() noexcept -> vector<refcount_ptr<Location>>
{
    FO_TRACE_ZONE(Entity);

    shared_lock lock {_registryLock};

    vector<refcount_ptr<Location>> result {};
    result.reserve(_allLocations.size());

    for (const auto& [id, ptr] : _allLocations) {
        result.emplace_back(ptr.hold_ref());
    }

    return result;
}

auto EntityManager::GetLocationsCount() const noexcept -> size_t
{
    shared_lock lock {_registryLock};

    return _allLocations.size();
}

auto EntityManager::GetMap(ident_t id) const noexcept -> refcount_nptr<const Map>
{
    shared_lock lock {_registryLock};

    if (auto it {_allMaps.find(id)}; it != _allMaps.end()) {
        return it->second.try_hold_ref();
    }

    return nullptr;
}

auto EntityManager::GetMap(ident_t id) noexcept -> refcount_nptr<Map>
{
    shared_lock lock {_registryLock};

    if (auto it {_allMaps.find(id)}; it != _allMaps.end()) {
        return it->second.try_hold_ref();
    }

    return nullptr;
}

auto EntityManager::GetMaps() noexcept -> vector<refcount_ptr<Map>>
{
    FO_TRACE_ZONE(Entity);

    shared_lock lock {_registryLock};

    vector<refcount_ptr<Map>> result {};
    result.reserve(_allMaps.size());

    for (const auto& [id, ptr] : _allMaps) {
        result.emplace_back(ptr.hold_ref());
    }

    return result;
}

auto EntityManager::GetMapsCount() const noexcept -> size_t
{
    shared_lock lock {_registryLock};

    return _allMaps.size();
}

auto EntityManager::GetCritter(ident_t id) const noexcept -> refcount_nptr<const Critter>
{
    shared_lock lock {_registryLock};

    if (auto it {_allCritters.find(id)}; it != _allCritters.end()) {
        return it->second.try_hold_ref();
    }

    return nullptr;
}

auto EntityManager::GetCritter(ident_t id) noexcept -> refcount_nptr<Critter>
{
    shared_lock lock {_registryLock};

    if (auto it {_allCritters.find(id)}; it != _allCritters.end()) {
        return it->second.try_hold_ref();
    }

    return nullptr;
}

auto EntityManager::GetCritters() noexcept -> vector<refcount_ptr<Critter>>
{
    FO_TRACE_ZONE(Entity);

    shared_lock lock {_registryLock};

    vector<refcount_ptr<Critter>> result {};
    result.reserve(_allCritters.size());

    for (const auto& [id, ptr] : _allCritters) {
        result.emplace_back(ptr.hold_ref());
    }

    return result;
}

auto EntityManager::GetCrittersCount() const noexcept -> size_t
{
    shared_lock lock {_registryLock};

    return _allCritters.size();
}

auto EntityManager::GetItem(ident_t id) const noexcept -> refcount_nptr<const Item>
{
    shared_lock lock {_registryLock};

    if (auto it {_allItems.find(id)}; it != _allItems.end()) {
        return it->second.try_hold_ref();
    }

    return nullptr;
}

auto EntityManager::GetItem(ident_t id) noexcept -> refcount_nptr<Item>
{
    shared_lock lock {_registryLock};

    if (auto it {_allItems.find(id)}; it != _allItems.end()) {
        return it->second.try_hold_ref();
    }

    return nullptr;
}

auto EntityManager::GetItems() noexcept -> vector<refcount_ptr<Item>>
{
    FO_TRACE_ZONE(Entity);

    shared_lock lock {_registryLock};

    vector<refcount_ptr<Item>> result {};
    result.reserve(_allItems.size());

    for (const auto& [id, ptr] : _allItems) {
        result.emplace_back(ptr.hold_ref());
    }

    return result;
}

auto EntityManager::GetItemsCount() const noexcept -> size_t
{
    shared_lock lock {_registryLock};

    return _allItems.size();
}

void EntityManager::InitEntityIdBoundary()
{
    int64_t last {_engine->GetLastEntityId().underlying_value()};
    int64_t start {_engine->Settings->Server.EntityStartId};

    scoped_lock lock {_registryLock};

    FO_VERIFY_AND_THROW(_allEntities.empty(), "Entity id boundary must be set before any entity is registered", _allEntities.size());

    scoped_lock id_lock {_entityIdLock};

    // A snapshot carries the exact boundary its world stopped at and validates it against the payload
    // before this runs, so raising it to the configured floor would break the continuity it promises
    _lastEntityId = _engine->IsRestoredFromSnapshot() ? last : std::max(last, start);
    _persistedEntityId = _lastEntityId;
}

// Runs single-threaded during init and calls back into the engine, which re-locks the registry
void EntityManager::LoadEntities() FO_TSA_NO_ANALYSIS
{
    FO_TRACE_ZONE(Entity);

    logging::write("Load entities");

    bool is_error {false};

    {
        auto engine_lock {_engine->GetEntityLock()};
        auto ctx {_engine->RequireCurrentSyncContext()};
        ctx->LockSingleton(engine_lock);
        auto unlock_engine {scope_exit([&]() noexcept { safe_call([&] { ctx->UnlockSingleton(engine_lock); }); })};

        LoadInnerEntities(_engine, is_error);
    }

    auto loc_ids {_engine->DbStorage.GetAllIntIds(_locationCollectionName)};

    for (auto loc_id : loc_ids) {
        LoadLocation(loc_id, is_error);
    }

    if (is_error) {
        throw ServerInitException("Load entities failed");
    }

    logging::write("Loaded {} locations", _allLocations.size());
    logging::write("Loaded {} maps", _allMaps.size());
    logging::write("Loaded {} critters", _allCritters.size());
    logging::write("Loaded {} items", _allItems.size());
    logging::write("Loaded {} other entities", _allEntities.size() - _allLocations.size() - _allMaps.size() - _allCritters.size() - _allItems.size());
}

void EntityManager::InitLoadedEntities() FO_TSA_NO_ANALYSIS
{
    FO_TRACE_ZONE(Entity);

    logging::write("Init entities");

    for (ptr<Location> loc : copy_hold_ref(_allLocations)) {
        if (!loc->IsDestroyed()) {
            CallInit(loc, false);
        }
    }

    for (ptr<Critter> cr : copy_hold_ref(_allCritters)) {
        if (!cr->IsDestroyed()) {
            _engine->MapMngr.ProcessVisibleCritters(cr);
        }
        if (!cr->IsDestroyed()) {
            _engine->MapMngr.ProcessVisibleItems(cr);
        }
    }
}

void EntityManager::FlushExactEntityId()
{
    // Same order as a range reserve: an exhausted range cannot hand out an id until this engine lock is released
    _engine->LockForPropertyAccess();
    auto unlock_prop {scope_exit([this]() noexcept { _engine->UnlockForPropertyAccess(); })};

    int64_t last_id {};

    {
        scoped_lock lock {_entityIdLock};

        _persistedEntityId = _lastEntityId;
        last_id = _lastEntityId;
    }

    _engine->SetLastEntityId(ident_t {last_id});
}

// Failed restoration prunes runtime IDs without overwriting the durable list needed by the next attempt
void EntityManager::PruneRestoredEntityIds(ptr<ServerEntity> entity, bool is_error, const function<void()>& prune_ids)
{
    bool restore_persistent {is_error && entity->IsPersistent()};

    if (restore_persistent) {
        entity->SetPersistent(false);
    }

    auto restore_persistence {scope_exit([entity, restore_persistent]() mutable noexcept {
        if (restore_persistent) {
            entity->SetPersistent(true);
        }
    })};

    prune_ids();
}

auto EntityManager::LoadLocation(ident_t loc_id, bool& is_error) noexcept -> refcount_nptr<Location>
{
    FO_TRACE_ZONE(Entity);

    auto&& [loc_doc, loc_pid] {LoadEntityDoc(_locationTypeName, _locationCollectionName, loc_id, true, is_error)};

    if (!loc_pid) {
        return nullptr;
    }

    auto loc_proto {_engine->GetProtoLocation(loc_pid)};

    if (!loc_proto) {
        logging::write(logging::type::warning, "Location {} proto {} not found", loc_id, loc_pid);
        is_error = true;
        return nullptr;
    }

    auto loc {safe_alloc::make_refcounted<Location>(_engine, loc_id, loc_proto)};

    if (!PropertiesSerializer::LoadFromDocument(loc->GetPropertiesForEdit(), loc_doc, _engine->Hashes, *_engine)) {
        logging::write(logging::type::warning, "Failed to restore location {} {} properties", loc_pid, loc_id);
        is_error = true;
        return nullptr;
    }

    try {
        RegisterLocation(loc);
        loc->SetPersistent(true);
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Failed to register location {} {}", loc_pid, loc_id);
        exceptions::report_and_continue(ex);
        is_error = true;
        return nullptr;
    }

    try {
        auto map_ids {loc->GetMapIds()};
        bool map_ids_changed {false};

        for (const auto& map_id : map_ids) {
            auto map {LoadMap(map_id, is_error)};

            if (map) {
                FO_VERIFY_AND_THROW(map->GetLocId() == loc->GetId(), "Loaded map belongs to a different location");

                int32_t loc_map_index {map->GetLocMapIndex()};
                int32_t expected_loc_map_index {numeric_cast<int32_t>(loc->GetMapsCount())};

                if (loc_map_index != expected_loc_map_index) {
                    map_ids_changed = true;
                    map->SetLocMapIndex(expected_loc_map_index);
                }

                loc->RestoreMap(map);
            }
            else {
                map_ids_changed = true;
            }
        }

        if (map_ids_changed) {
            vector<ident_t> actual_map_ids {vec_transform(loc->GetMaps(), [](ptr<Map> map) -> ident_t { return map->GetId(); })};
            PruneRestoredEntityIds(loc, is_error, [&] { loc->SetMapIds(actual_map_ids); });
        }

        // Inner entities
        LoadInnerEntities(loc, is_error);
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Failed during restore location content {} {}", loc_pid, loc_id);
        exceptions::report_and_continue(ex);
        is_error = true;
    }

    return std::move(loc);
}

auto EntityManager::LoadMap(ident_t map_id, bool& is_error) noexcept -> refcount_nptr<Map>
{
    FO_TRACE_ZONE(Entity);

    auto&& [map_doc, map_pid] {LoadEntityDoc(_mapTypeName, _mapCollectionName, map_id, true, is_error)};

    if (!map_pid) {
        return nullptr;
    }

    auto map_proto {_engine->GetProtoMap(map_pid)};

    if (!map_proto) {
        logging::write(logging::type::warning, "Map {} proto {} not found", map_id, map_pid);
        is_error = true;
        return nullptr;
    }

    auto static_map {_engine->MapMngr.GetStaticMap(map_proto)};
    auto map {safe_alloc::make_refcounted<Map>(_engine, map_id, map_proto, nullptr, static_map)};

    if (!PropertiesSerializer::LoadFromDocument(map->GetPropertiesForEdit(), map_doc, _engine->Hashes, *_engine)) {
        logging::write(logging::type::warning, "Failed to restore map {} {} properties", map_pid, map_id);
        is_error = true;
        return nullptr;
    }

    try {
        RegisterMap(map);
        map->SetPersistent(true);
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Failed to register map {} {}", map_pid, map_id);
        exceptions::report_and_continue(ex);
        is_error = true;
        return nullptr;
    }

    try {
        // Map critters
        auto cr_ids {map->GetCritterIds()};
        bool cr_ids_changed {false};

        for (const auto& cr_id : cr_ids) {
            auto cr {LoadCritter(cr_id, false, nullptr, is_error)};

            if (cr) {
                cr->SetMapId(map->GetId());
                FO_VERIFY_AND_THROW(cr->GetMapId() == map->GetId(), "Critter belongs to a different map");

                if (auto hex {cr->GetHex()}; !map->GetSize().is_valid_pos(hex)) {
                    cr->SetHex(map->GetSize().clamp_pos(hex));
                }

                map->AddCritter(cr);
            }
            else {
                cr_ids_changed = true;
            }
        }

        if (cr_ids_changed) {
            vector<ident_t> actual_cr_ids {vec_transform(map->GetCritters(), [](ptr<Critter> cr) -> ident_t { return cr->GetId(); })};
            PruneRestoredEntityIds(map, is_error, [&] { map->SetCritterIds(actual_cr_ids); });
        }

        // Map items
        auto item_ids {map->GetItemIds()};
        bool item_ids_changed {false};
        auto items {LoadItems(item_ids, is_error)};

        for (auto& item : items) {
            if (item) {
                FO_VERIFY_AND_THROW(item->GetOwnership() == ItemOwnership::MapHex, "Item is not placed on map hex");
                FO_VERIFY_AND_THROW(item->GetMapId() == map->GetId(), "Item belongs to a different map");

                if (auto hex {item->GetHex()}; !map->GetSize().is_valid_pos(hex)) {
                    item->SetHex(map->GetSize().clamp_pos(hex));
                }

                map->SetItem(item);
            }
            else {
                item_ids_changed = true;
            }
        }

        if (item_ids_changed) {
            vector<ident_t> actual_item_ids {vec_transform(map->GetItems(), [](ptr<Item> item) -> ident_t { return item->GetId(); })};
            PruneRestoredEntityIds(map, is_error, [&] { map->SetItemIds(actual_item_ids); });
        }

        // Inner entities
        LoadInnerEntities(map, is_error);
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Failed during restore map content {} {}", map_pid, map_id);
        exceptions::report_and_continue(ex);
        is_error = true;
    }

    return std::move(map);
}

auto EntityManager::LoadCritter(ident_t cr_id, bool for_player, nptr<ident_t> stored_map_id, bool& is_error) noexcept -> refcount_nptr<Critter>
{
    FO_TRACE_ZONE(Entity);

    auto&& [cr_doc, cr_pid] {LoadEntityDoc(_critterTypeName, _critterCollectionName, cr_id, true, is_error)};

    if (!cr_pid) {
        return nullptr;
    }

    auto proto {_engine->GetProtoCritter(cr_pid)};

    if (!proto) {
        logging::write(logging::type::warning, "Critter {} proto {} not found", cr_id, cr_pid);
        is_error = true;
        return nullptr;
    }

    auto cr {safe_alloc::make_refcounted<Critter>(_engine, cr_id, proto)};

    if (!PropertiesSerializer::LoadFromDocument(cr->GetPropertiesForEdit(), cr_doc, _engine->Hashes, *_engine)) {
        logging::write(logging::type::warning, "Failed to restore critter {} {} properties", cr_pid, cr_id);
        is_error = true;
        return nullptr;
    }

    try {
        RegisterCritter(cr);

        if (stored_map_id) {
            *stored_map_id = cr->GetMapId();
        }

        cr->SetMapId({});
        cr->SetPersistent(true);
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Failed to register critter {} {}", cr_pid, cr_id);
        exceptions::report_and_continue(ex);
        is_error = true;
        return nullptr;
    }

    try {
        // Inventory
        auto item_ids {cr->GetItemIds()};
        bool item_ids_changed {false};
        auto items {LoadItems(item_ids, is_error)};

        for (auto& item : items) {
            if (item) {
                FO_VERIFY_AND_THROW(item->GetOwnership() == ItemOwnership::CritterInventory, "Loaded critter inventory item has a non-inventory ownership state", item->GetId(), cr->GetId(), item->GetOwnership());
                FO_VERIFY_AND_THROW(item->GetCritterId() == cr->GetId(), "Loaded inventory item belongs to a different critter");

                cr->SetItem(item);
            }
            else {
                item_ids_changed = true;
            }
        }

        if (item_ids_changed) {
            vector<ident_t> actual_item_ids {vec_transform(cr->GetInvItems(), [](ptr<Item> item) -> ident_t { return item->GetId(); })};
            PruneRestoredEntityIds(cr, is_error, [&] { cr->SetItemIds(actual_item_ids); });
        }

        // Inner entities
        LoadInnerEntities(cr, is_error);

        // The persistence-migration boundary: scripts see a fully restored critter before any map attachment or
        // world-entry event, with player binding already marked so handlers see the real state
        if (!is_error) {
            ValidateEntityAccess(cr);

            if (for_player) {
                cr->MarkIsForPlayer();
            }

            cr->LockMapTransfers();
            auto restore_transfers {scope_exit([cr]() mutable noexcept { cr->UnlockMapTransfers(); })};

            if (_engine->OnCritterPreLoad.Fire(cr) == Entity::EventResult::StopChain) {
                logging::write(logging::type::warning, "Critter {} {} pre-load failed", cr_pid, cr_id);
                is_error = true;
            }
        }
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Failed during restore critter content {} {}", cr_pid, cr_id);
        exceptions::report_and_continue(ex);
        is_error = true;
    }

    if (cr->IsDestroyed()) {
        if (!is_error) {
            logging::write(logging::type::info, "Critter {} {} dropped during pre-load", cr_pid, cr_id);
        }

        return nullptr;
    }

    return std::move(cr);
}

auto EntityManager::LoadItem(ident_t item_id, bool& is_error) noexcept -> refcount_nptr<Item>
{
    auto items {LoadItems({item_id}, is_error)};
    return std::move(items.front());
}

// Each nesting level of the item tree is read with one database request, so restoring an inventory costs as many
// requests as its deepest container is deep rather than one per item
auto EntityManager::LoadItems(const vector<ident_t>& item_ids, bool& is_error) noexcept -> vector<refcount_nptr<Item>>
{
    FO_TRACE_ZONE(Entity);

    vector<refcount_nptr<Item>> items {vector<refcount_nptr<Item>>(item_ids.size())};

    if (item_ids.empty()) {
        return items;
    }

    auto item_docs {LoadEntityDocs(_itemTypeName, _itemCollectionName, item_ids, true, is_error)};

    for (size_t i {0}; i < item_ids.size(); i++) {
        auto& [item_doc, item_pid] {item_docs[i]};

        if (item_pid) {
            items[i] = RestoreItem(item_ids[i], item_doc, item_pid, is_error);
        }
    }

    vector<ident_t> inner_item_ids {};
    vector<size_t> inner_item_counts {vector<size_t>(items.size())};
    vector<uint8_t> content_failed {vector<uint8_t>(items.size())};

    for (size_t i {0}; i < items.size(); i++) {
        if (!items[i]) {
            continue;
        }

        try {
            auto item_inner_ids {items[i]->GetInnerItemIds()};
            inner_item_ids.insert(inner_item_ids.end(), item_inner_ids.begin(), item_inner_ids.end());
            inner_item_counts[i] = item_inner_ids.size();
        }
        catch (const std::exception& ex) {
            logging::write(logging::type::warning, "Failed during restore item content {} {}", items[i]->GetProtoId(), item_ids[i]);
            exceptions::report_and_continue(ex);
            is_error = true;
            content_failed[i] = 1;
        }
    }

    auto inner_items {LoadItems(inner_item_ids, is_error)};
    size_t inner_item_pos {0};

    for (size_t i {0}; i < items.size(); i++) {
        size_t first_inner_item {inner_item_pos};
        inner_item_pos += inner_item_counts[i];

        if (!items[i] || content_failed[i] != 0) {
            continue;
        }

        ptr<Item> item {items[i]};

        try {
            bool inner_item_ids_changed {false};

            for (size_t k {first_inner_item}; k < inner_item_pos; k++) {
                if (!inner_items[k]) {
                    inner_item_ids_changed = true;
                    continue;
                }

                ptr<Item> inner_item {inner_items[k]};
                FO_VERIFY_AND_THROW(inner_item->GetOwnership() == ItemOwnership::ItemContainer, "Loaded container item has a non-container ownership state", inner_item->GetId(), item->GetId(), inner_item->GetOwnership());
                FO_VERIFY_AND_THROW(inner_item->GetContainerId() == item->GetId(), "Loaded inner item belongs to a different container");

                item->SetItemToContainer(inner_item);
            }

            if (inner_item_ids_changed) {
                PruneRestoredEntityIds(item, is_error, [&] {
                    if (item->HasInnerItems()) {
                        auto actual_inner_item_ids {vec_transform(item->GetAllInnerItems(), [](auto&& inner_item) -> ident_t { return inner_item->GetId(); })};
                        item->SetInnerItemIds(actual_inner_item_ids);
                    }
                    else {
                        item->SetInnerItemIds({});
                    }
                });
            }

            LoadInnerEntities(item, is_error);
        }
        catch (const std::exception& ex) {
            logging::write(logging::type::warning, "Failed during restore item content {} {}", item->GetProtoId(), item->GetId());
            exceptions::report_and_continue(ex);
            is_error = true;
        }
    }

    return items;
}

auto EntityManager::RestoreItem(ident_t item_id, const AnyData::Document& item_doc, hstring item_pid, bool& is_error) noexcept -> refcount_nptr<Item>
{
    FO_TRACE_ZONE(Entity);

    auto proto {_engine->GetProtoItem(item_pid)};

    if (!proto) {
        logging::write(logging::type::warning, "Item {} proto {} not found", item_id, item_pid);
        is_error = true;
        return nullptr;
    }

    auto item {safe_alloc::make_refcounted<Item>(_engine, item_id, proto)};

    if (!PropertiesSerializer::LoadFromDocument(item->GetPropertiesForEdit(), item_doc, _engine->Hashes, *_engine)) {
        logging::write(logging::type::warning, "Failed to restore item {} {} properties", item_pid, item_id);
        is_error = true;
        return nullptr;
    }

    try {
        RegisterItem(item);
        item->SetStatic(false);
        item->SetPersistent(true);
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Failed to register item {} {}", item_pid, item_id);
        exceptions::report_and_continue(ex);
        is_error = true;
        return nullptr;
    }

    return std::move(item);
}

void EntityManager::LoadInnerEntities(ptr<Entity> holder, bool& is_error) noexcept
{
    try {
        const auto& holder_type {_engine->GetEntityType(holder->GetTypeName())};

        for (const auto& entry : holder_type.HolderEntries | std::views::keys) {
            LoadInnerEntitiesEntry(holder, entry, is_error);
        }
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Failed during restore inner entities for {}", holder->GetTypeName());
        exceptions::report_and_continue(ex);
        is_error = true;
    }
}

void EntityManager::LoadInnerEntitiesEntry(ptr<Entity> holder, hstring entry, bool& is_error) noexcept
{
    try {
        auto holder_prop {_engine->GetEntityHolderIdsProp(holder, entry)};
        auto holder_props {holder->GetPropertiesForEdit()};
        auto inner_entity_ids {holder_props->GetValueFast<vector<ident_t>>(holder_prop)};

        if (inner_entity_ids.empty()) {
            return;
        }

        bool inner_entity_ids_changed {false};
        ident_t holder_id {};

        if (auto holder_with_id {holder.dyn_cast<ServerEntity>()}) {
            holder_id = holder_with_id->GetId();
        }

        const auto& holder_type {_engine->GetEntityType(holder->GetTypeName())};
        hstring inner_entity_type_name {holder_type.HolderEntries.at(entry).TargetType};
        auto custom_entities {LoadCustomEntities(holder, inner_entity_type_name, inner_entity_ids, is_error)};

        for (auto& custom_entity : custom_entities) {
            if (custom_entity) {
                FO_VERIFY_AND_THROW(custom_entity->GetCustomHolderId() == holder_id, "Custom entity belongs to a different holder");

                holder->AddInnerEntity(custom_entity->GetCustomHolderEntry(), custom_entity);

                // Inner entities
                LoadInnerEntities(custom_entity, is_error);
            }
            else {
                inner_entity_ids_changed = true;
            }
        }

        if (inner_entity_ids_changed) {
            vector<ident_t> actual_inner_entity_ids {};
            auto inner_entities {holder->GetInnerEntities(entry)};

            if (inner_entities) {
                actual_inner_entity_ids = vec_transform(*inner_entities, [](auto&& entity) -> ident_t {
                    auto custom_entity {require_refcount_ptr(entity.template dyn_cast<const CustomEntity>())};
                    return custom_entity->GetId();
                });
            }

            if (auto server_holder {holder.dyn_cast<ServerEntity>()}) {
                PruneRestoredEntityIds(server_holder, is_error, [&] { holder_props->SetValue(holder_prop, actual_inner_entity_ids); });
            }
            else {
                holder_props->SetValue(holder_prop, actual_inner_entity_ids);
            }
        }
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Failed during restore inner entities for {}", holder->GetTypeName());
        exceptions::report_and_continue(ex);
        is_error = true;
    }
}

auto EntityManager::LoadEntityDoc(hstring type_name, hstring collection_name, ident_t id, bool expect_proto, bool& is_error) noexcept -> tuple<AnyData::Document, hstring>
{
    auto docs {LoadEntityDocs(type_name, collection_name, {id}, expect_proto, is_error)};
    return std::move(docs.front());
}

auto EntityManager::LoadEntityDocs(hstring type_name, hstring collection_name, const vector<ident_t>& ids, bool expect_proto, bool& is_error) noexcept -> vector<tuple<AnyData::Document, hstring>>
{
    FO_TRACE_ZONE(Entity);

    vector<tuple<AnyData::Document, hstring>> result {vector<tuple<AnyData::Document, hstring>>(ids.size())};
    vector<DataBaseKey> request_ids {};
    vector<size_t> request_positions {};

    for (size_t i {0}; i < ids.size(); i++) {
        if (ids[i].underlying_value() == 0) {
            logging::write(logging::type::warning, "Failed during load document {} {}: generated entity id is zero", collection_name, ids[i]);
            is_error = true;
            continue;
        }

        request_ids.emplace_back(ids[i]);
        request_positions.emplace_back(i);
    }

    if (request_ids.empty()) {
        return result;
    }

    vector<AnyData::Document> docs {};

    try {
        docs = _engine->DbStorage.GetMany(collection_name, request_ids);
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Failed during load documents {}", collection_name);
        exceptions::report_and_continue(ex);
        is_error = true;
        return result;
    }

    for (size_t i {0}; i < request_positions.size(); i++) {
        size_t position {request_positions[i]};
        result[position] = ParseEntityDoc(type_name, collection_name, ids[position], std::move(docs[i]), expect_proto, is_error);
    }

    return result;
}

auto EntityManager::ParseEntityDoc(hstring type_name, hstring collection_name, ident_t id, AnyData::Document doc, bool expect_proto, bool& is_error) noexcept -> tuple<AnyData::Document, hstring>
{
    try {
        if (doc.Empty()) {
            logging::write(logging::type::warning, "{} document {} not found", collection_name, id);
            is_error = true;
            return {};
        }

        auto registrar {_engine->GetPropertyRegistrar(type_name)};
        FO_VERIFY_AND_THROW(registrar, "Missing property registrar for document migration", type_name);

        auto migrate_document {[&](optional<AnyData::Value> prototype = std::nullopt) {
            AnyData::Document updates {};
            (void)PropertiesSerializer::MigrateDocument(registrar.as_ptr(), doc, &updates, std::move(prototype));

            if (!updates.Empty()) {
                _engine->DbStorage.UpdateFields(collection_name, id, updates);
            }
        }};

        if (!doc.Contains(PropertiesSerializer::PROTO_DOCUMENT_KEY)) {
            if (expect_proto) {
                logging::write(logging::type::warning, "{} '_Proto' section not found in entity {}", collection_name, id);
                is_error = true;
            }
            else {
                migrate_document();
            }

            return {std::move(doc), hstring()};
        }

        const auto& proto_value {doc[PropertiesSerializer::PROTO_DOCUMENT_KEY]};

        if (proto_value.Type() != AnyData::ValueType::String) {
            logging::write(logging::type::warning, "{} '_Proto' section of entity {} is not string type (but {})", collection_name, id, proto_value.Type());
            is_error = true;
            return {};
        }

        string_view proto_name {proto_value.AsString()};

        if (proto_name.empty()) {
            logging::write(logging::type::warning, "{} '_Proto' section of entity {} is empty", collection_name, id);
            is_error = true;
            return {};
        }

        hstring proto_id {_engine->Hashes.to_hashed_string(proto_name)};

        // A proto removed on purpose by a migration rule skips cleanly so callers drop the entity, while a
        // genuinely missing one keeps its id and surfaces later as proto-not-found
        hstring migrated_proto_id {_engine->ResolveDocumentProto(type_name, proto_id, doc)};

        if (!migrated_proto_id) {
            logging::write(logging::type::info, "{} {} dropped: proto {} removed by migration rule", collection_name, id, proto_id);
            return {};
        }

        FO_VERIFY_AND_THROW(migrated_proto_id == proto_id || _engine->GetProtoEntity(type_name, migrated_proto_id), "Document Proto migration destination does not exist", type_name, proto_id, migrated_proto_id);
        migrate_document(migrated_proto_id != proto_id ? optional<AnyData::Value> {AnyData::Value {string {migrated_proto_id.as_str()}}} : std::nullopt);

        return {std::move(doc), migrated_proto_id};
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Failed during load document {} {}", collection_name, id);
        exceptions::report_and_continue(ex);
        is_error = true;
        return {};
    }
}

void EntityManager::CallInit(ptr<Location> loc, bool first_time)
{
    FO_TRACE_ZONE(Entity);

    FO_VERIFY_AND_THROW(!loc->IsDestroyed(), "Location is already destroyed");
    ValidateEntityAccess(loc);

    if (loc->IsInitCalled()) {
        return;
    }

    auto loc_holder {loc.hold_ref()};

    loc->SetInitCalled();

    _engine->OnLocationInit.Fire(loc, first_time);

    if (!loc->IsDestroyed()) {
        // An unresolvable init script throws; a false result means the script itself threw and was already reported
        (void)ScriptHelpers::CallInitScript(ptr<ScriptSystem>(_engine), loc, loc->GetInitScript(), first_time);
    }

    if (!loc->IsDestroyed()) {
        for (ptr<Map> map : copy_hold_ref(loc->GetMaps())) {
            if (!map->IsDestroyed()) {
                CallInit(map, first_time);
            }
        }
    }
}

void EntityManager::CallInit(ptr<Map> map, bool first_time)
{
    FO_TRACE_ZONE(Entity);

    FO_VERIFY_AND_THROW(!map->IsDestroyed(), "Map is already destroyed");
    ValidateEntityAccess(map);

    if (map->IsInitCalled()) {
        return;
    }

    auto map_holder {map.hold_ref()};

    // Static removals arrive from the database as a bare id list; the map turns them into its overlay here,
    // before any script or visibility pass can observe a static item the instance no longer has
    map->RefreshRemovedStaticItems();

    map->SetInitCalled();

    _engine->OnMapInit.Fire(map, first_time);

    if (!map->IsDestroyed()) {
        // An unresolvable init script throws; a false result means the script itself threw and was already reported
        (void)ScriptHelpers::CallInitScript(ptr<ScriptSystem>(_engine), map, map->GetInitScript(), first_time);
    }

    if (!map->IsDestroyed()) {
        for (ptr<Critter> cr : copy_hold_ref(map->GetCritters())) {
            if (!cr->IsDestroyed()) {
                CallInit(cr, first_time);
            }
        }
    }

    if (!map->IsDestroyed()) {
        for (ptr<Item> item : copy_hold_ref(map->GetItems())) {
            if (!item->IsDestroyed()) {
                CallInit(item, first_time);
            }
        }
    }
}

void EntityManager::CallInit(ptr<Critter> cr, bool first_time)
{
    FO_TRACE_ZONE(Entity);

    FO_VERIFY_AND_THROW(!cr->IsDestroyed(), "Critter is already destroyed");
    ValidateEntityAccess(cr);

    if (cr->IsInitCalled()) {
        return;
    }

    auto cr_holder {cr.hold_ref()};

    cr->SetInitCalled();

    _engine->OnCritterInit.Fire(cr, first_time);

    if (!cr->IsDestroyed()) {
        // An unresolvable init script throws; a false result means the script itself threw and was already reported
        (void)ScriptHelpers::CallInitScript(ptr<ScriptSystem>(_engine), cr, cr->GetInitScript(), first_time);
    }

    if (!cr->IsDestroyed()) {
        for (ptr<Item> item : copy_hold_ref(cr->GetInvItems())) {
            if (!item->IsDestroyed()) {
                CallInit(item, first_time);
            }
        }
    }
}

void EntityManager::CallInit(ptr<Item> item, bool first_time)
{
    FO_TRACE_ZONE(Entity);

    FO_VERIFY_AND_THROW(!item->IsDestroyed(), "Item is already destroyed");
    ValidateEntityAccess(item);

    if (item->IsInitCalled()) {
        return;
    }

    auto item_holder {item.hold_ref()};

    item->SetInitCalled();

    _engine->OnItemInit.Fire(item, first_time);

    if (!item->IsDestroyed()) {
        // An unresolvable init script throws; a false result means the script itself threw and was already reported
        (void)ScriptHelpers::CallInitScript(ptr<ScriptSystem>(_engine), item, item->GetInitScript(), first_time);
    }

    if (!item->IsDestroyed() && item->HasInnerItems()) {
        for (ptr<Item> inner_item : copy_hold_ref(item->GetAllInnerItems())) {
            if (!inner_item->IsDestroyed()) {
                CallInit(inner_item, first_time);
            }
        }
    }
}

void EntityManager::RegisterPlayer(ptr<Player> player, ident_t id, bool persistent)
{
    FO_TRACE_ZONE(Entity);

    // Connection shells are covered before publication. Registration validates that caller-owned
    // cover; it is not a trusted fresh-entity publication boundary
    ValidateEntityAccess(player);

    ident_t assigned_id {player->GetId()};
    FO_VERIFY_AND_THROW(!id || !assigned_id || assigned_id == id, "Player is already assigned a different id", assigned_id, id);
    ident_t requested_id {id ? id : assigned_id};
    ident_t fresh_id {requested_id ? ident_t {} : ReserveRegistrationId(player)};
    scoped_lock lock {_registryLock};

    if (requested_id) {
        if (_allPlayers.contains(requested_id)) {
            throw EntityManagerException("Player id is already registered", requested_id);
        }

        FO_VERIFY_AND_THROW(!_allEntities.contains(requested_id), "Player registry is inconsistent with the global entity registry", requested_id);
    }

    if (id) {
        player->SetId(id);
    }

    RegisterEntity(player, fresh_id);
    player->SetPersistent(persistent);
    const auto [it, inserted] {_allPlayers.emplace(player->GetId(), player)};
    FO_STRONG_ASSERT(inserted, "Player id is already registered", player->GetId());
}

void EntityManager::UnregisterPlayer(ptr<Player> player)
{
    FO_TRACE_ZONE(Entity);

    scoped_lock lock {_registryLock};

    auto it {_allPlayers.find(player->GetId())};
    FO_STRONG_ASSERT(it != _allPlayers.end(), "Lookup failed in all players");
    _allPlayers.erase(it);
    UnregisterEntity(player, false);
}

void EntityManager::RegisterLocation(ptr<Location> loc)
{
    FO_TRACE_ZONE(Entity);

    ident_t fresh_id {ReserveRegistrationId(loc)};
    scoped_lock lock {_registryLock};

    CaptureFreshEntity(loc);

    RegisterEntity(loc, fresh_id);
    const auto [it, inserted] {_allLocations.emplace(loc->GetId(), loc)};
    FO_STRONG_ASSERT(inserted, "Location id is already registered", loc->GetId(), loc->GetProtoId());
}

void EntityManager::UnregisterLocation(ptr<Location> loc)
{
    FO_TRACE_ZONE(Entity);

    scoped_lock lock {_registryLock};

    auto it {_allLocations.find(loc->GetId())};
    FO_STRONG_ASSERT(it != _allLocations.end(), "Lookup failed in all locations");
    _allLocations.erase(it);
    UnregisterEntity(loc, true);
}

void EntityManager::RegisterMap(ptr<Map> map)
{
    FO_TRACE_ZONE(Entity);

    ident_t fresh_id {ReserveRegistrationId(map)};
    scoped_lock lock {_registryLock};

    CaptureFreshEntity(map);

    RegisterEntity(map, fresh_id);
    const auto [it, inserted] {_allMaps.emplace(map->GetId(), map)};
    FO_STRONG_ASSERT(inserted, "Map id is already registered", map->GetId(), map->GetProtoId());
}

void EntityManager::UnregisterMap(ptr<Map> map)
{
    FO_TRACE_ZONE(Entity);

    scoped_lock lock {_registryLock};

    auto it {_allMaps.find(map->GetId())};
    FO_STRONG_ASSERT(it != _allMaps.end(), "Lookup failed in all maps");
    _allMaps.erase(it);
    UnregisterEntity(map, true);
}

void EntityManager::RegisterCritter(ptr<Critter> cr)
{
    FO_TRACE_ZONE(Entity);

    ident_t fresh_id {ReserveRegistrationId(cr)};
    scoped_lock lock {_registryLock};

    CaptureFreshEntity(cr);

    RegisterEntity(cr, fresh_id);
    const auto [it, inserted] {_allCritters.emplace(cr->GetId(), cr)};
    FO_STRONG_ASSERT(inserted, "Critter id is already registered", cr->GetId(), cr->GetProtoId());
}

void EntityManager::UnregisterCritter(ptr<Critter> cr, bool delete_from_db)
{
    FO_TRACE_ZONE(Entity);

    scoped_lock lock {_registryLock};

    auto it {_allCritters.find(cr->GetId())};
    FO_STRONG_ASSERT(it != _allCritters.end(), "Lookup failed in all critters");
    _allCritters.erase(it);
    UnregisterEntity(cr, delete_from_db);
}

void EntityManager::RegisterItem(ptr<Item> item)
{
    FO_TRACE_ZONE(Entity);

    ident_t fresh_id {ReserveRegistrationId(item)};
    scoped_lock lock {_registryLock};

    CaptureFreshEntity(item);

    RegisterEntity(item, fresh_id);
    const auto [it, inserted] {_allItems.emplace(item->GetId(), item)};
    FO_STRONG_ASSERT(inserted, "Item id is already registered", item->GetId(), item->GetProtoId());
}

void EntityManager::UnregisterItem(ptr<Item> item, bool delete_from_db)
{
    FO_TRACE_ZONE(Entity);

    scoped_lock lock {_registryLock};

    auto it {_allItems.find(item->GetId())};
    FO_STRONG_ASSERT(it != _allItems.end(), "Lookup failed in all items");
    _allItems.erase(it);
    UnregisterEntity(item, delete_from_db);
}

void EntityManager::RegisterCustomEntity(ptr<CustomEntity> custom_entity)
{
    FO_TRACE_ZONE(Entity);

    FO_VERIFY_AND_THROW(!custom_entity->IsDestroying(), "Cannot publish a custom entity that is being destroyed", custom_entity->GetName(), custom_entity->GetId());
    FO_VERIFY_AND_THROW(!custom_entity->IsDestroyed(), "Cannot publish a destroyed custom entity", custom_entity->GetName(), custom_entity->GetId());
    FO_VERIFY_AND_THROW(custom_entity->GetCustomHolderEntry(), "Custom entity publication requires a holder entry", custom_entity->GetName(), custom_entity->GetId());

    auto holder {custom_entity->GetParentRaw()};

    if (holder) {
        auto holder_lock {holder->GetEntityLock()};

        while (!holder_lock) {
            holder = holder->GetParentRaw();
            FO_VERIFY_AND_THROW(holder, "Custom entity publication requires a lockable holder", custom_entity->GetName(), custom_entity->GetId());
            holder_lock = holder->GetEntityLock();
        }

        FO_VERIFY_AND_THROW(custom_entity->GetEntityLock() == holder_lock, "Custom entity must use its nearest holder lock", custom_entity->GetName(), custom_entity->GetId());
        FO_VERIFY_AND_THROW(IsSingleThreadedLogic(custom_entity) || holder_lock->IsLockedByCurrentThread(), "Custom entity publication requires its holder lock", custom_entity->GetName(), custom_entity->GetId());
    }
    else {
        auto engine_lock {_engine->GetEntityLock()};
        FO_VERIFY_AND_THROW(custom_entity->GetEntityLock() == engine_lock, "Engine-held custom entity must use the engine lock", custom_entity->GetName(), custom_entity->GetId());
        FO_VERIFY_AND_THROW(IsSingleThreadedLogic(custom_entity) || engine_lock->IsLockedByCurrentThread(), "Engine-held custom entity publication requires the engine lock", custom_entity->GetName(), custom_entity->GetId());
    }

    ValidateEntityAccess(custom_entity);

    ident_t fresh_id {ReserveRegistrationId(custom_entity)};
    scoped_lock lock {_registryLock};

    RegisterEntity(custom_entity, fresh_id);

    auto& custom_entities {_allCustomEntities[custom_entity->GetTypeName()]};
    const auto [it, inserted] {custom_entities.emplace(custom_entity->GetId(), custom_entity)};
    FO_STRONG_ASSERT(inserted, "Custom entity id is already registered", custom_entity->GetTypeName(), custom_entity->GetId());
}

void EntityManager::UnregisterCustomEntity(ptr<CustomEntity> custom_entity, bool delete_from_db)
{
    FO_TRACE_ZONE(Entity);

    scoped_lock lock {_registryLock};

    auto& custom_entities {_allCustomEntities[custom_entity->GetTypeName()]};
    auto it {custom_entities.find(custom_entity->GetId())};
    FO_STRONG_ASSERT(it != custom_entities.end(), "Lookup failed in custom entities");
    custom_entities.erase(it);
    UnregisterEntity(custom_entity, delete_from_db);
}

auto EntityManager::IsRestoreIndexRemovalInProgress(ptr<const ServerEntity> entity, ptr<const Entity> holder) const noexcept -> bool
{
    scoped_lock locker {_restoreIndexLock};
    auto it {_restoreIndexRemovals.find(entity->GetId())};
    return it != _restoreIndexRemovals.end() && it->second == holder->GetId();
}

auto EntityManager::IsRestoreIndexRemovalInProgress(ident_t entity_id) const noexcept -> bool
{
    scoped_lock locker {_restoreIndexLock};
    return _restoreIndexRemovals.contains(entity_id);
}

void EntityManager::BeginRestoreIndexRemoval(ident_t entity_id, ident_t holder_id)
{
    scoped_lock locker {_restoreIndexLock};
    bool added {_restoreIndexRemovals.emplace(entity_id, holder_id).second};
    FO_VERIFY_AND_THROW(added, "Restore index removal already in progress", entity_id, holder_id);
}

void EntityManager::EndRestoreIndexRemoval(ident_t entity_id, ident_t holder_id) noexcept
{
    scoped_lock locker {_restoreIndexLock};
    auto it {_restoreIndexRemovals.find(entity_id)};
    FO_STRONG_ASSERT(it != _restoreIndexRemovals.end() && it->second == holder_id, "Restore index removal ownership mismatch", entity_id, holder_id);
    _restoreIndexRemovals.erase(it);
}

void EntityManager::MakePersistent(ptr<ServerEntity> entity, bool persistent, bool explicitly_requested)
{
    FO_TRACE_ZONE(Entity);

    ValidateEntityAccess(entity);
    FO_VERIFY_AND_THROW(entity->GetId(), "Entity has no assigned id");

    if (auto player {entity.dyn_cast<Player>()}) {
        throw EntityManagerException("Can't change persistence of player", player->GetId());
    }

    ValidateEntityAccess(GetRestoreIndexHolder(entity));
    auto entity_holder {entity.hold_ref()};

    if (explicitly_requested) {
        entity->SetExplicitlyPersistent(persistent);

        if (entity->IsDestroyed() || entity->IsDestroying()) {
            throw EntityManagerException("Persistence callback ended an entity lifetime");
        }

        ValidateEntityAccess(entity);
        ValidateEntityAccess(GetRestoreIndexHolder(entity));
    }

    unordered_set<ptr<ServerEntity>> processed {};

    if (persistent) {
        MakePersistentRecursive(entity, processed);
    }
    else {
        MakeNonPersistentRecursive(entity, processed);
    }
}

void EntityManager::ReleaseCritterExplicitPersistence(ptr<Critter> cr, ptr<Map> map)
{
    FO_TRACE_ZONE(Entity);

    if (cr->GetEngine() != _engine || map->GetEngine() != _engine) {
        throw EntityManagerException("Persistence release requires entities from this engine");
    }

    ValidateEntityAccess(cr);
    ValidateEntityAccess(map);

    if (cr->IsDestroyed() || cr->IsDestroying() || map->IsDestroyed() || map->IsDestroying()) {
        throw EntityManagerException("Persistence release requires live entities");
    }

    auto current_map {cr->GetParent<Map>()};

    if (!current_map || current_map != map || cr->GetMapId() != map->GetId() || map->GetCritter(cr->GetId()) != cr) {
        throw EntityManagerException("Persistence release requires the actual current map", cr->GetId(), map->GetId());
    }

    bool inherited {map->IsPersistent()};
    bool release_needed {cr->IsExplicitlyPersistent()};
    unordered_set<ptr<ServerEntity>> validated {};
    function<void(ptr<ServerEntity>)> validate_tree {};
    validate_tree = [&](ptr<ServerEntity> entity) {
        if (validated.contains(entity)) {
            return;
        }

        ValidateEntityAccess(entity);

        if (entity->IsDestroyed() || entity->IsDestroying()) {
            throw EntityManagerException("Persistence release requires live descendants", entity->GetId());
        }
        if (release_needed && !inherited && entity != cr && entity->IsExplicitlyPersistent()) {
            throw EntityManagerException("Persistence release would remove an independently persistent descendant", entity->GetId());
        }

        validated.emplace(entity);
        ForEachPersistentChildEntity(entity, validate_tree);
    };
    validate_tree(cr);

    if (!release_needed) {
        return;
    }

    auto cr_holder {cr.hold_ref()};
    auto map_holder {map.hold_ref()};
    cr->ServerEntity::SetExplicitlyPersistent(false);

    ValidateEntityAccess(cr);
    ValidateEntityAccess(map);

    if (cr->IsDestroyed() || cr->IsDestroying() || map->IsDestroyed() || map->IsDestroying()) {
        throw EntityManagerException("Persistence release callback ended an entity lifetime");
    }

    current_map = cr->GetParent<Map>();

    if (!current_map || current_map != map || cr->GetMapId() != map->GetId() || map->GetCritter(cr->GetId()) != cr) {
        throw EntityManagerException("Persistence release callback changed the actual current map", cr->GetId(), map->GetId());
    }
    if (cr->IsExplicitlyPersistent()) {
        throw EntityManagerException("Persistence release callback retained the explicit request", cr->GetId());
    }

    inherited = map->IsPersistent();
    validated.clear();
    validate_tree(cr);

    if (!inherited) {
        unordered_set<ptr<ServerEntity>> processed {};
        MakeNonPersistentRecursive(cr, processed);
    }
}

void EntityManager::MakePersistentRecursive(ptr<ServerEntity> entity, unordered_set<ptr<ServerEntity>>& processed)
{
    if (processed.contains(entity)) {
        return;
    }

    processed.emplace(entity);

    ValidateEntityAccess(entity);

    // Children get their records before the holder that lists them, and a record exists before its listing,
    // so an interrupted promotion leaves unreferenced records rather than references to missing ones
    ForEachPersistentChildEntity(entity, [this, &processed](ptr<ServerEntity> child) { MakePersistentRecursive(child, processed); });

    if (!entity->IsPersistent()) {
        _engine->DbStorage.Insert(entity->GetTypeNamePlural(), entity->GetId(), StoreEntityDoc(entity));
        entity->SetPersistent(true);
        UpdateHolderRestoreIndex(entity, true);
    }
}

void EntityManager::MakeNonPersistentRecursive(ptr<ServerEntity> entity, unordered_set<ptr<ServerEntity>>& processed)
{
    if (processed.contains(entity) || IsRestoreIndexRemovalInProgress(entity->GetId())) {
        return;
    }

    processed.emplace(entity);

    ValidateEntityAccess(entity);

    // A listing is removed before its record and a holder before its children, so an interrupted demotion
    // leaves unreferenced records rather than references to missing ones
    if (entity->IsPersistent()) {
        bool initially_explicit {entity->IsExplicitlyPersistent()};
        auto previous_holder {GetRestoreIndexHolder(entity)};
        UpdateHolderRestoreIndex(entity, false);

        while (true) {
            if (entity->IsDestroyed() || entity->IsDestroying() || !entity->IsPersistent()) {
                return;
            }

            auto current_holder {GetRestoreIndexHolder(entity)};
            bool same_holder {(!previous_holder && !current_holder) || (previous_holder && current_holder && previous_holder->GetId() == current_holder->GetId())};

            if (!initially_explicit && entity->IsExplicitlyPersistent()) {
                if (same_holder && current_holder) {
                    UpdateHolderRestoreIndex(entity, true);
                }
                return;
            }
            if (same_holder || !current_holder) {
                break;
            }

            auto server_holder {current_holder.dyn_cast<ServerEntity>()};

            if (!server_holder || server_holder->IsPersistent()) {
                return;
            }

            previous_holder = current_holder;
            UpdateHolderRestoreIndex(entity, false);
        }

        _engine->DbStorage.Delete(entity->GetTypeNamePlural(), entity->GetId());
        entity->SetPersistent(false);
    }

    ForEachPersistentChildEntity(entity, [this, &processed](ptr<ServerEntity> child) { MakeNonPersistentRecursive(child, processed); });
}

// A restore index lists exactly the children that have their own records, so every change of membership is strict
void EntityManager::UpdateHolderRestoreIndex(ptr<ServerEntity> entity, bool persistent)
{
    FO_TRACE_ZONE(Entity);

    auto holder {GetRestoreIndexHolder(entity)};

    if (!holder) {
        return;
    }

    ValidateEntityAccess(holder);

    ident_t id {entity->GetId()};

    auto update_ids {[id, persistent](vector<ident_t>& ids) {
        if (persistent) {
            vec_add_unique_value(ids, id);
        }
        else {
            vec_remove_unique_value(ids, id);
        }
    }};

    auto holder_props {holder->GetPropertiesForEdit()};
    auto update_property {[&](nptr<const Property> prop) {
        FO_VERIFY_AND_THROW(prop, "Restore index property is missing", holder->GetId(), id);
        auto original_ids {holder_props->GetValueFast<vector<ident_t>>(prop)};
        auto ids {original_ids};
        update_ids(ids);
        bool expected_explicit {entity->IsExplicitlyPersistent()};
        ident_t holder_id {holder->GetId()};
        bool removal_started {false};
        auto finish_removal {scope_exit([&]() noexcept {
            if (removal_started) {
                EndRestoreIndexRemoval(id, holder_id);
            }
        })};
        auto start_removal {[&] {
            if (!persistent) {
                BeginRestoreIndexRemoval(id, holder_id);
                removal_started = true;
            }
        }};

        function<bool(PropertyRawData&, bool)> validate_and_resolve {[&](PropertyRawData& proposed, bool changed) -> bool {
            if (entity->IsDestroyed() || entity->IsDestroying() || !entity->IsPersistent() || entity->IsExplicitlyPersistent() != expected_explicit) {
                return false;
            }

            auto current_holder {GetRestoreIndexHolder(entity)};

            if (!current_holder || current_holder->GetId() != holder->GetId()) {
                return false;
            }
            size_t expected_size {ids.size() * sizeof(ident_t)};

            if (proposed.GetSize() != expected_size || (expected_size != 0 && !memory::compare(proposed.GetPtr(), ids.data(), expected_size))) {
                return false;
            }

            if (!changed) {
                start_removal();
                return true;
            }

            auto current_ids {holder_props->GetValueFast<vector<ident_t>>(prop)};
            auto count {std::ranges::count(current_ids, id)};

            if ((persistent && count != 0) || (!persistent && count != 1)) {
                return false;
            }

            update_ids(current_ids);
            proposed.Set(current_ids.data(), current_ids.size() * sizeof(ident_t));
            start_removal();
            return true;
        }};

        bool updated {};

        try {
            updated = holder_props->SetValueIfUnchanged(prop, ids, validate_and_resolve);
        }
        catch (const std::exception& callback_error) {
            try {
                if (!persistent && removal_started && !entity->IsDestroyed() && !entity->IsDestroying() && entity->IsPersistent() && !holder->IsDestroyed() && !holder->IsDestroying()) {
                    auto current_holder {GetRestoreIndexHolder(entity)};

                    if (current_holder && current_holder->GetId() == holder_id) {
                        auto current_ids {holder_props->GetValueFast<vector<ident_t>>(prop)};
                        auto count {std::ranges::count(current_ids, id)};
                        FO_VERIFY_AND_THROW(count <= 1, "Restore index contains duplicate identity during recovery", holder_id, id);

                        if (count == 0) {
                            auto original_position {std::ranges::find(original_ids, id)};
                            FO_STRONG_ASSERT(original_position != original_ids.end(), "Removed restore index identity is missing from original value", holder_id, id);
                            auto position {current_ids.end()};

                            for (auto next {std::next(original_position)}; next != original_ids.end(); ++next) {
                                auto found {std::ranges::find(current_ids, *next)};

                                if (found != current_ids.end()) {
                                    position = found;
                                    break;
                                }
                            }

                            if (position == current_ids.end()) {
                                for (auto previous {original_position}; previous != original_ids.begin();) {
                                    --previous;
                                    auto found {std::ranges::find(current_ids, *previous)};

                                    if (found != current_ids.end()) {
                                        position = std::next(found);
                                        break;
                                    }
                                }
                            }

                            current_ids.insert(position, id);
                            holder_props->RestoreCoreIdListAfterCallbackFailure(prop, current_ids);
                        }
                    }
                }
            }
            catch (const std::exception& recovery_error) {
                throw EntityManagerException("Restore index recovery failed after callback error", holder_id, id, callback_error.what(), recovery_error.what());
            }

            throw;
        }

        FO_VERIFY_AND_THROW(updated, "Persistence index changed during callback", holder->GetId(), id);
    }};

    if (auto custom_entity {entity.dyn_cast<CustomEntity>()}) {
        auto holder_prop {_engine->GetEntityHolderIdsProp(holder, custom_entity->GetCustomHolderEntry())};
        update_property(holder_prop);
    }
    else if (entity.dyn_cast<Item>()) {
        if (auto holder_map {holder.dyn_cast<Map>()}) {
            update_property(holder_map->GetProperties()->GetRegistrar()->FindProperty("ItemIds"));
        }
        else if (auto holder_cr {holder.dyn_cast<Critter>()}) {
            update_property(holder_cr->GetProperties()->GetRegistrar()->FindProperty("ItemIds"));
        }
        else if (auto container {holder.dyn_cast<Item>()}) {
            update_property(container->GetProperties()->GetRegistrar()->FindProperty("InnerItemIds"));
        }
    }
    else if (entity.dyn_cast<Critter>()) {
        if (auto holder_map {holder.dyn_cast<Map>()}) {
            update_property(holder_map->GetProperties()->GetRegistrar()->FindProperty("CritterIds"));
        }
    }
    else if (entity.dyn_cast<Map>()) {
        if (auto holder_loc {holder.dyn_cast<Location>()}) {
            update_property(holder_loc->GetProperties()->GetRegistrar()->FindProperty("MapIds"));
        }
    }
}

// The holder whose stored ID list restores the entity; locations, global-map and player-controlled critters have none
auto EntityManager::GetRestoreIndexHolder(ptr<ServerEntity> entity) -> refcount_nptr<Entity>
{
    if (auto custom_entity {entity.dyn_cast<CustomEntity>()}) {
        hstring entry {custom_entity->GetCustomHolderEntry()};

        if (!entry) {
            return nullptr;
        }

        auto holder {GetCustomEntityHolder(custom_entity)};

        if (!_engine->GetEntityType(holder->GetTypeName()).HolderEntries.at(entry).Persistent) {
            return nullptr;
        }

        return holder;
    }

    if (auto cr {entity.dyn_cast<Critter>()}; cr && cr->GetControlledByPlayer()) {
        return nullptr;
    }

    return entity->GetParent();
}

void EntityManager::ForEachPersistentChildEntity(ptr<ServerEntity> entity, const function<void(ptr<ServerEntity> child)>& callback) const
{
    ValidateEntityAccess(entity);

    if (auto loc {entity.dyn_cast<Location>()}) {
        for (ptr<Map> map : copy_hold_ref(loc->GetMaps())) {
            callback(map);
        }
    }
    else if (auto map {entity.dyn_cast<Map>()}; map) {
        for (ptr<Critter> cr : copy_hold_ref(map->GetCritters())) {
            callback(cr);
        }

        for (ptr<Item> item : copy_hold_ref(map->GetItems())) {
            callback(item);
        }
    }
    else if (auto cr {entity.dyn_cast<Critter>()}; cr) {
        for (ptr<Item> item : copy_hold_ref(cr->GetInvItems())) {
            callback(item);
        }
    }
    else if (auto item {entity.dyn_cast<Item>()}; item) {
        if (item->HasInnerItems()) {
            for (ptr<Item> inner_item : copy_hold_ref(item->GetAllInnerItems())) {
                callback(inner_item);
            }
        }
    }

    if (entity->HasInnerEntities()) {
        const auto& entity_type {_engine->GetEntityType(entity->GetTypeName())};
        auto entity_inner_entities {entity->GetInnerEntities()};
        FO_VERIFY_AND_THROW(entity_inner_entities, "Entity inner entities collection is null");

        for (auto& [entry, inner_entities] : *entity_inner_entities) {
            FO_VERIFY_AND_THROW(entity_type.HolderEntries.count(entry), "Entity has an inner-entity holder entry that is not registered for its type", entity->GetTypeName(), entity->GetId(), entry, entity_type.HolderEntries.size());

            if (!entity_type.HolderEntries.at(entry).Persistent) {
                continue;
            }

            for (auto& inner_entity : inner_entities) {
                auto server_entity {require_refcount_ptr(inner_entity.dyn_cast<ServerEntity>())};
                callback(server_entity);
            }
        }
    }
}

auto EntityManager::StoreEntityDoc(ptr<ServerEntity> entity) -> AnyData::Document
{
    FO_TRACE_ZONE(Entity);

    if (auto entity_with_proto {entity.dyn_cast<EntityWithProto>()}) {
        auto proto {entity_with_proto->GetProto()};
        auto doc {PropertiesSerializer::SaveToDocument(entity->GetProperties(), proto->GetProperties(), _engine->Hashes, *_engine)};
        doc.Emplace(PropertiesSerializer::PROTO_DOCUMENT_KEY, string(proto->GetName()));
        return doc;
    }
    else {
        auto doc {PropertiesSerializer::SaveToDocument(entity->GetProperties(), nullptr, _engine->Hashes, *_engine)};
        return doc;
    }
}

// Persisting a new id range takes the engine lock, which ranks above the registry because `Game.Lock()` holders look
// entities up, so a fresh id is reserved before the caller takes the registry
auto EntityManager::ReserveRegistrationId(ptr<const ServerEntity> entity) -> ident_t
{
    if (entity->GetId()) {
        return ident_t {};
    }

    while (true) {
        {
            scoped_lock lock {_entityIdLock};

            if (_lastEntityId < _persistedEntityId) {
                int64_t id_num {++_lastEntityId};
                return ident_t {id_num};
            }
        }

        ReserveEntityIdRange();
    }
}

void EntityManager::ReserveEntityIdRange()
{
    int64_t batch {_engine->Settings->Server.EntityIdReserveBatch};
    FO_VERIFY_AND_THROW(batch > 0, "Entity id reserve batch must be positive", batch);

    _engine->LockForPropertyAccess();
    auto unlock_prop {scope_exit([this]() noexcept { _engine->UnlockForPropertyAccess(); })};

    int64_t boundary {};

    {
        scoped_lock lock {_entityIdLock};

        // Another thread may have persisted a range while this one waited for the engine lock
        if (_lastEntityId < _persistedEntityId) {
            return;
        }

        boundary = _lastEntityId + batch;
    }

    // The boundary is stored before any id of its range is handed out
    _engine->SetLastEntityId(ident_t {boundary});

    scoped_lock lock {_entityIdLock};

    _persistedEntityId = boundary;
}

void EntityManager::CaptureFreshEntity(ptr<ServerEntity> entity)
{
    ident_t id {entity->GetId()};
    FO_VERIFY_AND_THROW(!id || !_allEntities.contains(id), "Fresh entity is already published in the global entity registry", entity->GetTypeName(), id);
    _engine->RequireCurrentSyncContext()->EnsureFreshEntitySynced(entity);
}

void EntityManager::RegisterEntity(ptr<ServerEntity> entity, ident_t fresh_id)
{
    // Caller must hold _registryLock (unique) and pass the id reserved for an entity without one
    if (!entity->GetId()) {
        FO_VERIFY_AND_THROW(fresh_id, "Entity without an id is registered without a reserved id", entity->GetTypeName());
        FO_STRONG_ASSERT(_allEntities.count(fresh_id) == 0, "Generated entity id is already present in the entity registry", entity->GetTypeName(), fresh_id);

        entity->SetId(fresh_id);
    }
    else {
        FO_VERIFY_AND_THROW(!fresh_id, "Entity with an id is registered with a reserved id", entity->GetTypeName(), entity->GetId(), fresh_id);

        int64_t id_num {entity->GetId().underlying_value()};

        scoped_lock id_lock {_entityIdLock};

        _lastEntityId = std::max(_lastEntityId, id_num);
    }

    const auto [it, inserted] {_allEntities.emplace(entity->GetId(), entity.hold_ref())};
    FO_VERIFY_AND_THROW(inserted, "Entity id is already registered in the global entity registry", entity->GetTypeName(), entity->GetId());
}

void EntityManager::UnregisterEntity(ptr<ServerEntity> entity, bool delete_from_db)
{
    // Caller must hold _registryLock (unique) for the erase portion
    ident_t entity_id {entity->GetId()};
    hstring type_name_plural {entity->GetTypeNamePlural()};
    bool is_persistent {entity->IsPersistent()};
    FO_VERIFY_AND_THROW(entity_id, "Missing required entity id");

    auto it {_allEntities.find(entity_id)};
    FO_STRONG_ASSERT(it != _allEntities.end(), "Lookup failed in all entities");
    _allEntities.erase(it); // This may be the last ptr to the entity, so it may be destroyed here

    if (delete_from_db && is_persistent) {
        _engine->DbStorage.Delete(type_name_plural, entity_id);
    }
}

void EntityManager::DestroyEntity(ptr<Entity> entity)
{
    auto entity_ref {entity.hold_ref()};
    ignore_unused(entity_ref);

    if (auto loc {entity.dyn_cast<Location>()}) {
        _engine->MapMngr.DestroyLocation(loc);
    }
    else if (auto cr {entity.dyn_cast<Critter>()}; cr) {
        if (cr->GetControlledByPlayer()) {
            throw ScriptException("Cannot destroy a player-controlled critter; detach the player first", cr->GetId());
        }

        _engine->CrMngr.DestroyCritter(cr);
    }
    else if (auto item {entity.dyn_cast<Item>()}; item) {
        _engine->ItemMngr.DestroyItem(item);
    }
    else if (auto custom_entity {entity.dyn_cast<CustomEntity>()}; custom_entity) {
        DestroyCustomEntity(custom_entity);
    }
    else {
        auto proto_entity {entity.dyn_cast<ProtoEntity>()};
        logging::write(logging::type::warning, "Trying to destroy entity: {}{}", proto_entity ? "Proto" : "", entity->GetTypeName());
    }
}

void EntityManager::DestroyInnerEntities(ptr<Entity> holder)
{
    FO_TRACE_ZONE(Entity);

    auto holder_ref {holder.hold_ref()};
    ignore_unused(holder_ref);

    for (size_t prev_deps {std::numeric_limits<size_t>::max()}; holder->HasInnerEntities();) {
        auto inner_entities {holder->GetInnerEntities()};
        FO_VERIFY_AND_THROW(inner_entities, "Inner entities collection is null");

        for (auto&& [entry, entities] : copy(*inner_entities)) {
            for (auto& entity : entities) {
                DestroyEntity(entity);
            }
        }

        // Each pass must strictly reduce the holder's remaining inner entities; non-convergence is corruption
        size_t remaining_deps {holder->GetInnerEntitiesCount()};
        FO_STRONG_ASSERT(remaining_deps < prev_deps, "Inner-entity destruction made no progress", holder->GetId(), remaining_deps, prev_deps);
        prev_deps = remaining_deps;
    }
}

void EntityManager::DestroyAllEntities() FO_TSA_NO_ANALYSIS
{
    FO_TRACE_ZONE(Entity);

    // Release runtime links while the registry still owns every entity, without gameplay deletion or script events.
    // Persistent holder IDs and child documents survive shutdown; empty runtime associations keep destructor checks valid
    _engine->ClearInnerEntities();

    for (auto& entity : _allEntities | std::views::values) {
        entity->ClearInnerEntities();
    }

    for (auto& player : _allPlayers | std::views::values) {
        player->ClearAllAssociations();
    }

    for (auto& location : _allLocations | std::views::values) {
        location->ClearAllAssociations();
    }

    for (auto& map : _allMaps | std::views::values) {
        map->ClearAllAssociations();
    }

    for (auto& cr : _allCritters | std::views::values) {
        cr->ClearAllAssociations();
    }

    for (auto& item : _allItems | std::views::values) {
        item->ClearAllAssociations();
    }

    auto destroy_entities {[this](auto& entities) FO_TSA_NO_ANALYSIS {
        for (auto&& [id, entity] : copy(entities)) {
            entity->SetParent(nullptr);
            entity->MarkAsDestroyed();
            entities.erase(id);
            _allEntities.erase(id);
        }

        FO_VERIFY_AND_THROW(entities.empty(), "Entities must be empty before this operation");
    }};

    destroy_entities(_allPlayers);
    destroy_entities(_allLocations);
    destroy_entities(_allMaps);
    destroy_entities(_allCritters);
    destroy_entities(_allItems);

    for (auto& val : _allCustomEntities | std::views::values) {
        destroy_entities(val);
    }

    FO_VERIFY_AND_THROW(_allEntities.empty(), "All entities must be empty before this operation");
}

auto EntityManager::CreateCustomInnerEntity(ptr<Entity> holder, hstring entry, hstring pid) -> ptr<CustomEntity>
{
    FO_TRACE_ZONE(Entity);

    auto holder_ref {holder.hold_ref()};
    ignore_unused(holder_ref);

    auto server_holder {holder.dyn_cast<ServerEntity>()};
    EnsureEntitySynced(server_holder);

    FO_VERIFY_AND_THROW(_engine->GetEntityType(holder->GetTypeName()).HolderEntries.count(entry), "Holder entity type has no custom inner entry with the requested name", holder->GetTypeName(), holder->GetId(), entry);
    hstring type_name {_engine->GetEntityType(holder->GetTypeName()).HolderEntries.at(entry).TargetType};

    auto entity {ConstructCustomEntity(type_name, pid)};

    // Publication makes the entity globally reachable and is validated against its final holder
    // linkage, so the parent, the nearest-holder lock and the holder entry are established first
    AttachCustomEntityToHolder(entity, holder);
    entity->SetCustomHolderEntry(entry);

    if (auto holder_with_id {holder.dyn_cast<ServerEntity>()}) {
        entity->SetCustomHolderId(holder_with_id->GetId());
    }

    RegisterCustomEntity(entity);

    holder->AddInnerEntity(entry, entity);

    bool persistent_entry {_engine->GetEntityType(holder->GetTypeName()).HolderEntries.at(entry).Persistent};

    // A persistent entry is a restore index of entities that have their own records, so promotion lists a new one
    if (!persistent_entry) {
        auto holder_prop {_engine->GetEntityHolderIdsProp(holder, entry)};
        auto holder_props {holder->GetPropertiesForEdit()};
        auto inner_entity_ids {holder_props->GetValueFast<vector<ident_t>>(holder_prop)};
        vec_add_unique_value(inner_entity_ids, entity->GetId());
        holder_props->SetValue(holder_prop, inner_entity_ids);
    }

    if (auto holder_entity {holder.dyn_cast<ServerEntity>()}) {
        if (persistent_entry && holder_entity->IsPersistent()) {
            MakePersistent(entity, true);
        }
    }
    else if (persistent_entry) {
        MakePersistent(entity, true);
    }

    ForEachCustomEntityView(entity, [entity_ = entity.as_ptr()](ptr<Player> player, bool owner) { player->Send_AddCustomEntity(entity_, owner); });
    return entity;
}

auto EntityManager::CreateCustomEntity(hstring type_name, hstring pid) -> ptr<CustomEntity>
{
    FO_TRACE_ZONE(Entity);

    refcount_ptr<CustomEntity> entity {ConstructCustomEntity(type_name, pid)};

    RegisterCustomEntity(entity);
    return entity;
}

// A ServerEntity holder supplies both the parent link and its lock, while the engine singleton supplies only
// its lock, so either way the validator's chain walk finds a real cover on the entity
void EntityManager::AttachCustomEntityToHolder(ptr<CustomEntity> entity, ptr<Entity> holder)
{
    if (auto holder_entity {holder.dyn_cast<ServerEntity>()}) {
        FO_VERIFY_AND_THROW(holder_entity->GetId(), "Entity holder has no assigned id");
        auto holder_lock {holder_entity->GetEntityLock()};
        FO_VERIFY_AND_THROW(holder_lock, "Missing required holder lock");

        entity->SetParent(holder_entity);
        entity->SetEntityLock(holder_lock);
    }
    else {
        nptr<const Entity> engine_holder {_engine};
        FO_VERIFY_AND_THROW(engine_holder == holder, "Entity holder is not the engine singleton");

        entity->SetEntityLock(_engine->GetEntityLock());
    }
}

// An entity without a holder id belongs to the engine singleton, which has no parent link
auto EntityManager::GetCustomEntityHolder(ptr<CustomEntity> entity) -> refcount_ptr<Entity>
{
    if (auto id {entity->GetCustomHolderId()}) {
        auto parent {entity->GetParent()};
        FO_VERIFY_AND_THROW(parent, "Custom entity holder has no parent entity");
        FO_VERIFY_AND_THROW(parent->GetId() == id, "Custom entity parent id does not match the holder id");
        ValidateEntityAccess(parent);
        return std::move(parent).take_not_null();
    }

    return _engine.hold_ref();
}

auto EntityManager::ConstructCustomEntity(hstring type_name, hstring pid) -> refcount_ptr<CustomEntity>
{
    FO_VERIFY_AND_THROW(_engine->IsValidEntityType(type_name), "Invalid entity type name");
    FO_VERIFY_AND_THROW(!_engine->GetEntityType(type_name).Exported, "Exported entity type cannot be created as custom entity");

    bool has_protos {_engine->GetEntityType(type_name).HasProtos};
    nptr<const ProtoEntity> proto {};

    if (pid) {
        FO_VERIFY_AND_THROW(has_protos, "Entity type with prototype id has no prototypes");
        proto = _engine->GetProtoEntity(type_name, pid);
        FO_VERIFY_AND_THROW(proto, "Missing prototype instance");
    }
    else {
        FO_VERIFY_AND_THROW(!has_protos, "Has protos is already set");
    }

    auto registrar {_engine->GetPropertyRegistrar(type_name)};
    FO_VERIFY_AND_THROW(registrar, "Missing property registrar for custom entity type");

    refcount_ptr<CustomEntity> entity {[&]() -> refcount_ptr<CustomEntity> {
        if (proto) {
            return safe_alloc::make_refcounted<CustomEntityWithProto>(_engine, ident_t {}, registrar, proto);
        }

        return safe_alloc::make_refcounted<CustomEntity>(_engine, ident_t {}, registrar, nullptr);
    }()};

    return entity;
}

auto EntityManager::LoadCustomEntity(ptr<Entity> holder, hstring type_name, ident_t id, bool& is_error) noexcept -> refcount_nptr<CustomEntity>
{
    auto entities {LoadCustomEntities(holder, type_name, {id}, is_error)};
    return std::move(entities.front());
}

// All ids of one holder entry are read with one database request, like one nesting level of an item tree
auto EntityManager::LoadCustomEntities(ptr<Entity> holder, hstring type_name, const vector<ident_t>& ids, bool& is_error) noexcept -> vector<refcount_nptr<CustomEntity>>
{
    FO_TRACE_ZONE(Entity);

    vector<refcount_nptr<CustomEntity>> entities {vector<refcount_nptr<CustomEntity>>(ids.size())};

    if (ids.empty()) {
        return entities;
    }

    vector<tuple<AnyData::Document, hstring>> docs {};

    try {
        if (!_engine->IsValidEntityType(type_name)) {
            logging::write(logging::type::warning, "Custom entity type {} not valid, {} entities not loaded", type_name, ids.size());
            is_error = true;
            return entities;
        }

        hstring collection_name {_engine->Hashes.to_hashed_string(strex("{}s", type_name))};
        docs = LoadEntityDocs(type_name, collection_name, ids, false, is_error);
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Failed during load custom entities of type {}", type_name);
        exceptions::report_and_continue(ex);
        is_error = true;
        return entities;
    }

    for (size_t i {0}; i < ids.size(); i++) {
        auto& [doc, pid] {docs[i]};
        entities[i] = RestoreCustomEntity(holder, type_name, ids[i], doc, pid, is_error);
    }

    return entities;
}

auto EntityManager::RestoreCustomEntity(ptr<Entity> holder, hstring type_name, ident_t id, const AnyData::Document& doc, hstring pid, bool& is_error) noexcept -> refcount_nptr<CustomEntity>
{
    FO_TRACE_ZONE(Entity);

    try {
        FO_VERIFY_AND_THROW(id.underlying_value() != 0, "Generated entity id is zero");

        // Also catches an id repeated in one holder list, whose batch read hands back the same document twice
        {
            shared_lock lock {_registryLock};

            auto type_it {_allCustomEntities.find(type_name)};
            FO_VERIFY_AND_THROW(type_it == _allCustomEntities.end() || type_it->second.count(id) == 0, "Custom entity id is already registered for this type while loading from storage", type_name, id);
        }

        if (doc.Empty()) {
            logging::write(logging::type::warning, "Custom entity {} with type {} invalid document", id, type_name);
            is_error = true;
            return nullptr;
        }

        bool has_protos {_engine->GetEntityType(type_name).HasProtos};
        nptr<const ProtoEntity> proto {};

        if (has_protos) {
            if (pid) {
                proto = _engine->GetProtoEntity(type_name, pid);
            }
            else {
                proto = _engine->GetProtoEntity(type_name, _engine->Hashes.to_hashed_string("Default"));
            }

            if (!proto) {
                logging::write(logging::type::warning, "Proto {} for custom entity {} with type {} not found", pid, id, type_name);
                is_error = true;
                return nullptr;
            }
        }

        auto registrar {_engine->GetPropertyRegistrar(type_name)};
        FO_VERIFY_AND_THROW(registrar, "Missing property registrar for custom entity type");
        refcount_ptr<CustomEntity> entity {[&]() -> refcount_ptr<CustomEntity> {
            if (proto) {
                return safe_alloc::make_refcounted<CustomEntityWithProto>(_engine, id, registrar, proto);
            }

            return safe_alloc::make_refcounted<CustomEntity>(_engine, id, registrar, nullptr);
        }()};

        if (!PropertiesSerializer::LoadFromDocument(entity->GetPropertiesForEdit(), doc, _engine->Hashes, *_engine)) {
            logging::write(logging::type::warning, "Failed to load properties for custom entity {} with type {}", id, type_name);
            is_error = true;
            return nullptr;
        }

        // The loaded document carries the holder entry, but the parent link and the nearest-holder lock
        // still have to be in place before publication makes the entity globally reachable
        AttachCustomEntityToHolder(entity, holder);

        RegisterCustomEntity(entity);
        entity->SetPersistent(true);
        return std::move(entity);
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Failed during load custom entity {}", id);
        exceptions::report_and_continue(ex);
        is_error = true;
        return nullptr;
    }
}

auto EntityManager::GetCustomEntity(hstring type_name, ident_t id) -> refcount_nptr<CustomEntity>
{
    shared_lock lock {_registryLock};

    auto type_it {_allCustomEntities.find(type_name)};

    if (type_it == _allCustomEntities.end()) {
        return nullptr;
    }

    auto it {type_it->second.find(id)};

    if (it != type_it->second.end()) {
        return it->second.try_hold_ref();
    }

    return nullptr;
}

void EntityManager::DestroyCustomEntity(ptr<CustomEntity> entity)
{
    FO_TRACE_ZONE(Entity);

    EnsureEntitySynced(entity);

    if (entity->IsDestroying() || entity->IsDestroyed()) {
        return;
    }

    entity->MarkAsDestroying();

    for (size_t prev_deps {std::numeric_limits<size_t>::max()}; entity->HasInnerEntities();) {
        DestroyInnerEntities(entity);

        // Each pass must strictly reduce the entity's remaining inner entities; non-convergence is corruption
        size_t remaining_deps {entity->GetInnerEntitiesCount()};
        FO_STRONG_ASSERT(remaining_deps < prev_deps, "Custom-entity destruction made no progress", entity->GetId(), remaining_deps, prev_deps);
        prev_deps = remaining_deps;
    }

    auto holder {GetCustomEntityHolder(entity)};

    ForEachCustomEntityView(entity, [entity](ptr<Player> player, bool owner) {
        ignore_unused(owner);
        safe_call([&] { player->Send_RemoveCustomEntity(entity->GetId()); });
    });

    auto entry {entity->GetCustomHolderEntry()};
    bool index_removal {IsRestoreIndexRemovalInProgress(entity, holder)};
    holder->RemoveInnerEntity(entry, entity);

    bool persistent_entry {_engine->GetEntityType(holder->GetTypeName()).HolderEntries.at(entry).Persistent};

    std::exception_ptr notification_error {};

    if ((!persistent_entry || entity->IsPersistent()) && !index_removal) {
        auto holder_prop {_engine->GetEntityHolderIdsProp(holder, entry)};
        auto holder_props {holder->GetPropertiesForEdit()};
        auto inner_entity_ids {holder_props->GetValueFast<vector<ident_t>>(holder_prop)};
        vec_remove_unique_value(inner_entity_ids, entity->GetId());

        bool index_write_completed {false};

        try {
            if (persistent_entry) {
                bool updated {holder_props->SetValueIfUnchanged(holder_prop, inner_entity_ids, {}, &index_write_completed)};
                FO_VERIFY_AND_THROW(updated, "Custom entity index changed before destruction", holder->GetId(), entity->GetId());
            }
            else {
                holder_props->SetValue(holder_prop, inner_entity_ids);
            }
        }
        catch (const std::exception& callback_error) {
            notification_error = std::current_exception();

            if (!holder->IsDestroying() && !holder->IsDestroyed()) {
                try {
                    auto current_ids {holder_props->GetValueFast<vector<ident_t>>(holder_prop)};
                    FO_VERIFY_AND_THROW(std::ranges::find(current_ids, entity->GetId()) == current_ids.end(), "Destroyed custom entity is still listed in holder index", holder->GetId(), entity->GetId());

                    if (persistent_entry && (!index_write_completed || current_ids != inner_entity_ids)) {
                        holder_props->RestoreCoreIdListAfterCallbackFailure(holder_prop, current_ids);
                    }
                }
                catch (const std::exception& recovery_error) {
                    throw EntityManagerException("Custom entity index recovery failed after callback error", holder->GetId(), entity->GetId(), callback_error.what(), recovery_error.what());
                }
            }
        }
    }

    _engine->TimeEventMngr.CancelAllForEntity(entity);
    entity->SetParent(nullptr);
    entity->MarkAsDestroyed();
    UnregisterCustomEntity(entity, true);

    if (notification_error) {
        std::rethrow_exception(notification_error);
    }
}

void EntityManager::ForEachCustomEntityView(ptr<CustomEntity> entity, const function<void(ptr<Player> player, bool owner)>& callback)
{
    FO_TRACE_ZONE(Entity);

    ValidateEntityAccess(entity);
    auto entity_ref {entity.hold_ref()};
    ignore_unused(entity_ref);

    auto view_callback {[&](nptr<Player> player, bool owner) {
        if (player) {
            callback(player, owner);
        }
    }};

    function<void(ptr<Entity>, EntityHolderEntrySync)> find_players_recursively {};

    find_players_recursively = [this, &find_players_recursively, &view_callback](ptr<Entity> holder, EntityHolderEntrySync derived_sync) {
        if (auto custom_entity {holder.dyn_cast<CustomEntity>()}) {
            auto custom_entity_holder {custom_entity->GetParent()};

            if (custom_entity_holder) {
                FO_VERIFY_AND_THROW(custom_entity_holder->GetId() == custom_entity->GetCustomHolderId(), "Custom entity holder id does not match custom entity owner");
                ValidateEntityAccess(custom_entity_holder);

                const auto& custom_entity_holder_type {_engine->GetEntityType(custom_entity_holder->GetTypeName())};
                auto entry {custom_entity->GetCustomHolderEntry()};
                auto entry_sync {custom_entity_holder_type.HolderEntries.at(entry).Sync};

                if (entry_sync == EntityHolderEntrySync::OwnerSync || entry_sync == EntityHolderEntrySync::PublicSync) {
                    find_players_recursively(custom_entity_holder, std::min(entry_sync, derived_sync));
                }
            }
        }
        else if (auto cr {holder.dyn_cast<Critter>()}; cr) {
            view_callback(cr->GetPlayer(), true);

            if (derived_sync == EntityHolderEntrySync::PublicSync) {
                for (ptr<Critter> another_cr : cr->GetCritters(CritterSeeType::WhoSeeMe, CritterFindType::Any)) {
                    view_callback(another_cr->GetPlayer(), false);
                }
            }
        }
        else if (auto player {holder.dyn_cast<Player>()}; player) {
            view_callback(player, true);
        }
        else if (holder.dyn_cast<ServerEngine>()) {
            vector<refcount_ptr<Player>> game_players {GetPlayers()};

            for (size_t i {0}; i < game_players.size(); i++) {
                view_callback(game_players[i], false);
            }
        }
        else if (auto loc {holder.dyn_cast<Location>()}; loc) {
            for (ptr<Map> loc_map : loc->GetMaps()) {
                find_players_recursively(loc_map, derived_sync);
            }
        }
        else if (auto map {holder.dyn_cast<Map>()}; map) {
            for (auto& map_cr : map->GetPlayerCritters()) {
                view_callback(map_cr->GetPlayer(), false);
            }
        }
        else if (auto item {holder.dyn_cast<Item>()}; item) {
            switch (item->GetOwnership()) {
            case ItemOwnership::CritterInventory: {
                auto item_cr_ref {require_refcount_ptr(item->GetParent<Critter>())};
                FO_VERIFY_AND_THROW(item_cr_ref->GetId() == item->GetCritterId(), "Inventory item critter owner id mismatch");
                ValidateEntityAccess(item_cr_ref);
                find_players_recursively(item_cr_ref, derived_sync);
            } break;
            case ItemOwnership::MapHex: {
                if (derived_sync == EntityHolderEntrySync::PublicSync) {
                    auto item_map {require_refcount_ptr(item->GetParent<Map>())};
                    FO_VERIFY_AND_THROW(item_map->GetId() == item->GetMapId(), "Map item owner id mismatch");
                    ValidateEntityAccess(item_map);

                    for (auto& map_cr : item_map->GetPlayerCritters()) {
                        if (map_cr->IsSeeItem(item->GetId())) {
                            view_callback(map_cr->GetPlayer(), false);
                        }
                    }
                }
            } break;
            case ItemOwnership::ItemContainer: {
                auto item_cont_ref {require_refcount_ptr(item->GetParent<Item>())};
                FO_VERIFY_AND_THROW(item_cont_ref->GetId() == item->GetContainerId(), "Container item owner id mismatch");
                ValidateEntityAccess(item_cont_ref);
                find_players_recursively(item_cont_ref, derived_sync);
            } break;
            default:
                break;
            }
        }
    };

    find_players_recursively(entity, EntityHolderEntrySync::PublicSync);
}

FO_END_NAMESPACE
