// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "Critter.h"
#include "DataBase.h"
#include "Item.h"
#include "Location.h"
#include "Map.h"
#include "Player.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(EntityManagerException);

class EntityManager final
{
public:
    EntityManager() = delete;
    explicit EntityManager(ptr<ServerEngine> engine);
    EntityManager(const EntityManager&) = delete;
    EntityManager(EntityManager&&) noexcept = delete;
    auto operator=(const EntityManager&) = delete;
    auto operator=(EntityManager&&) noexcept = delete;
    ~EntityManager() = default;

    [[nodiscard]] auto GetEntity(ident_t id) const noexcept -> refcount_nptr<const ServerEntity>;
    [[nodiscard]] auto GetEntity(ident_t id) noexcept -> refcount_nptr<ServerEntity>;
    [[nodiscard]] auto GetEntities() noexcept -> vector<refcount_ptr<ServerEntity>>;
    [[nodiscard]] auto GetEntitiesCount() const noexcept -> size_t;
    [[nodiscard]] auto GetPlayer(ident_t id) const noexcept -> refcount_nptr<const Player>;
    [[nodiscard]] auto GetPlayer(ident_t id) noexcept -> refcount_nptr<Player>;
    [[nodiscard]] auto GetPlayers() noexcept -> vector<refcount_ptr<Player>>;
    [[nodiscard]] auto GetPlayersCount() const noexcept -> size_t;
    [[nodiscard]] auto GetLocation(ident_t id) const noexcept -> refcount_nptr<const Location>;
    [[nodiscard]] auto GetLocation(ident_t id) noexcept -> refcount_nptr<Location>;
    [[nodiscard]] auto GetLocations() noexcept -> vector<refcount_ptr<Location>>;
    [[nodiscard]] auto GetLocationsCount() const noexcept -> size_t;
    [[nodiscard]] auto GetMap(ident_t id) const noexcept -> refcount_nptr<const Map>;
    [[nodiscard]] auto GetMap(ident_t id) noexcept -> refcount_nptr<Map>;
    [[nodiscard]] auto GetMaps() noexcept -> vector<refcount_ptr<Map>>;
    [[nodiscard]] auto GetMapsCount() const noexcept -> size_t;
    [[nodiscard]] auto GetCritter(ident_t id) const noexcept -> refcount_nptr<const Critter>;
    [[nodiscard]] auto GetCritter(ident_t id) noexcept -> refcount_nptr<Critter>;
    [[nodiscard]] auto GetCritters() noexcept -> vector<refcount_ptr<Critter>>;
    [[nodiscard]] auto GetCrittersCount() const noexcept -> size_t;
    [[nodiscard]] auto GetItem(ident_t id) const noexcept -> refcount_nptr<const Item>;
    [[nodiscard]] auto GetItem(ident_t id) noexcept -> refcount_nptr<Item>;
    [[nodiscard]] auto GetItems() noexcept -> vector<refcount_ptr<Item>>;
    [[nodiscard]] auto GetItemsCount() const noexcept -> size_t;

    template<typename T>
    [[nodiscard]] auto Get(ident_t id) noexcept -> refcount_nptr<T>
    {
        static_assert(std::is_base_of_v<ServerEntity, T>);
        shared_lock lock {_registryLock};

        auto it {_allEntities.find(id)};

        if (it == _allEntities.end()) {
            return nullptr;
        }

        return it->second.template dyn_cast<T>();
    }

    template<typename T>
    [[nodiscard]] auto Get(ident_t id) const noexcept -> refcount_nptr<const T>
    {
        static_assert(std::is_base_of_v<ServerEntity, T>);
        shared_lock lock {_registryLock};

        auto it {_allEntities.find(id)};

        if (it == _allEntities.end()) {
            return nullptr;
        }

        return it->second.template dyn_cast<const T>();
    }

    void InitEntityIdBoundary();
    FO_LTA_RUNS_SCRIPTS void LoadEntities();
    FO_LTA_RUNS_SCRIPTS void InitLoadedEntities();
    FO_LTA_RUNS_SCRIPTS auto LoadLocation(ident_t loc_id, bool& is_error) noexcept -> refcount_nptr<Location>;
    FO_LTA_RUNS_SCRIPTS auto LoadMap(ident_t map_id, bool& is_error) noexcept -> refcount_nptr<Map>;
    FO_LTA_RUNS_SCRIPTS FO_LTA_PROVIDES_COVER auto LoadCritter(ident_t cr_id, bool for_player, nptr<ident_t> stored_map_id, bool& is_error) noexcept -> refcount_nptr<Critter>;
    auto LoadItem(ident_t item_id, bool& is_error) noexcept -> refcount_nptr<Item>;
    auto LoadItems(const vector<ident_t>& item_ids, bool& is_error) noexcept -> vector<refcount_nptr<Item>>;

    FO_LTA_RUNS_SCRIPTS void CallInit(ptr<Location> loc, bool first_time);
    FO_LTA_RUNS_SCRIPTS void CallInit(ptr<Map> map, bool first_time);
    FO_LTA_RUNS_SCRIPTS void CallInit(ptr<Critter> cr, bool first_time);
    FO_LTA_RUNS_SCRIPTS void CallInit(ptr<Item> item, bool first_time);

    void RegisterPlayer(ptr<Player> player, ident_t id, bool persistent = true);
    void UnregisterPlayer(FO_LTA_ACCEPTS_DESTROYED ptr<Player> player);
    void RegisterLocation(ptr<Location> loc);
    void UnregisterLocation(FO_LTA_ACCEPTS_DESTROYED ptr<Location> loc);
    void RegisterMap(ptr<Map> map);
    void UnregisterMap(FO_LTA_ACCEPTS_DESTROYED ptr<Map> map);
    void RegisterCritter(ptr<Critter> cr);
    void UnregisterCritter(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr, bool delete_from_db);
    void RegisterItem(ptr<Item> item);
    void UnregisterItem(FO_LTA_ACCEPTS_DESTROYED ptr<Item> item, bool delete_from_db);
    void RegisterCustomEntity(ptr<CustomEntity> custom_entity);
    void UnregisterCustomEntity(FO_LTA_ACCEPTS_DESTROYED ptr<CustomEntity> custom_entity, bool delete_from_db);
    void MakePersistent(ptr<ServerEntity> entity, bool persistent, bool explicitly_requested = false);
    void ReleaseCritterExplicitPersistence(ptr<Critter> cr, ptr<Map> map);

    auto CreateCustomInnerEntity(ptr<Entity> holder, hstring entry, hstring pid) -> ptr<CustomEntity>;
    auto LoadCustomEntity(ptr<Entity> holder, hstring type_name, ident_t id, bool& is_error) noexcept -> refcount_nptr<CustomEntity>;
    auto LoadCustomEntities(ptr<Entity> holder, hstring type_name, const vector<ident_t>& ids, bool& is_error) noexcept -> vector<refcount_nptr<CustomEntity>>;
    auto GetCustomEntity(hstring type_name, ident_t id) -> refcount_nptr<CustomEntity>;
    void DestroyCustomEntity(FO_LTA_ACCEPTS_DESTROYED ptr<CustomEntity> entity);
    void ForEachCustomEntityView(ptr<CustomEntity> entity, FO_LTA_NO_SCRIPTS FO_LTA_ACCEPTS_DESTROYED const function<void(ptr<Player> player, bool owner)>& callback);
    // The players that get what the entry holds, each with whether it owns the holder. What the engine itself holds is sent only
    // with the login
    auto CollectEntryViewers(ptr<Entity> holder, hstring entry) -> vector<pair<refcount_ptr<Player>, bool>>;
    // The way up has no fixed length, so each step asks at run time whether the next holder is locked
    void ForEachHolderView(ptr<ServerEntity> holder, EntityHolderEntrySync sync, FO_LTA_NO_SCRIPTS FO_LTA_ACCEPTS_DESTROYED const function<void(ptr<Player> player, bool owner)>& callback);

    FO_LTA_RUNS_SCRIPTS void DestroyEntity(FO_LTA_ACCEPTS_DESTROYED ptr<Entity> entity);
    void DestroyInnerEntities(ptr<Entity> holder);
    FO_LTA_WORLD_LOCKED void DestroyAllEntities(FO_LTA_ACCEPTS_DESTROYED span<const refcount_ptr<Player>> not_logged_in_players = {});
    void FlushExactEntityId();

private:
    void MakePersistentRecursive(ptr<ServerEntity> entity, unordered_set<ptr<ServerEntity>>& processed);
    void MakeNonPersistentRecursive(ptr<ServerEntity> entity, unordered_set<ptr<ServerEntity>>& processed);
    void UpdateHolderRestoreIndex(ptr<ServerEntity> entity, bool persistent);
    auto GetRestoreIndexHolder(ptr<ServerEntity> entity) -> refcount_nptr<Entity>;
    void ForEachPersistentChildEntity(ptr<ServerEntity> entity, FO_LTA_NO_SCRIPTS const function<void(ptr<ServerEntity> child)>& callback) const;

    void LoadInnerEntities(ptr<Entity> holder, bool& is_error) noexcept;
    void LoadInnerEntitiesEntry(ptr<Entity> holder, hstring entry, bool& is_error) noexcept;
    void PruneRestoredEntityIds(ptr<ServerEntity> entity, bool is_error, FO_LTA_NO_SCRIPTS const function<void()>& prune_ids);
    auto RestoreItem(ident_t item_id, const AnyData::Document& item_doc, hstring item_pid, bool& is_error) noexcept -> refcount_nptr<Item>;
    auto RestoreCustomEntity(ptr<Entity> holder, hstring type_name, ident_t id, const AnyData::Document& doc, hstring pid, bool& is_error) noexcept -> refcount_nptr<CustomEntity>;
    auto LoadEntityDoc(hstring type_name, hstring collection_name, ident_t id, bool expect_proto, bool& is_error) noexcept -> tuple<AnyData::Document, hstring>;
    auto LoadEntityDocs(hstring type_name, hstring collection_name, const vector<ident_t>& ids, bool expect_proto, bool& is_error) noexcept -> vector<tuple<AnyData::Document, hstring>>;
    auto ParseEntityDoc(hstring type_name, hstring collection_name, ident_t id, AnyData::Document doc, bool expect_proto, bool& is_error) noexcept -> tuple<AnyData::Document, hstring>;
    auto StoreEntityDoc(ptr<ServerEntity> entity) -> AnyData::Document;

    auto ConstructCustomEntity(hstring type_name, hstring pid) -> refcount_ptr<CustomEntity>;
    void AttachCustomEntityToHolder(ptr<CustomEntity> entity, ptr<Entity> holder);
    auto GetCustomEntityHolder(ptr<CustomEntity> entity) -> refcount_ptr<Entity>;

    ident_t ReserveRegistrationId(ptr<const ServerEntity> entity) FO_TSA_EXCLUDES(_registryLock);
    void ReserveEntityIdRange() FO_TSA_EXCLUDES(_registryLock);
    void CaptureFreshEntity(ptr<ServerEntity> entity) FO_TSA_REQUIRES(_registryLock);
    void RegisterEntity(ptr<ServerEntity> entity, ident_t fresh_id) FO_TSA_REQUIRES(_registryLock);
    void UnregisterEntity(FO_LTA_ACCEPTS_DESTROYED ptr<ServerEntity> entity, bool delete_from_db) FO_TSA_REQUIRES(_registryLock);

    ptr<ServerEngine> _engine;

    mutable shared_mutex _registryLock {};
    unordered_map<ident_t, refcount_ptr<Player>> _allPlayers FO_TSA_GUARDED_BY(_registryLock) {};
    unordered_map<ident_t, refcount_ptr<Location>> _allLocations FO_TSA_GUARDED_BY(_registryLock) {};
    unordered_map<ident_t, refcount_ptr<Map>> _allMaps FO_TSA_GUARDED_BY(_registryLock) {};
    unordered_map<ident_t, refcount_ptr<Critter>> _allCritters FO_TSA_GUARDED_BY(_registryLock) {};
    unordered_map<ident_t, refcount_ptr<Item>> _allItems FO_TSA_GUARDED_BY(_registryLock) {};
    unordered_map<hstring, unordered_map<ident_t, refcount_ptr<CustomEntity>>> _allCustomEntities FO_TSA_GUARDED_BY(_registryLock) {};
    unordered_map<ident_t, refcount_ptr<ServerEntity>> _allEntities FO_TSA_GUARDED_BY(_registryLock) {};

    mutex _entityIdLock {};
    int64_t _lastEntityId FO_TSA_GUARDED_BY(_entityIdLock) {};
    int64_t _persistedEntityId FO_TSA_GUARDED_BY(_entityIdLock) {};

    hstring _playerTypeName {};
    hstring _locationTypeName {};
    hstring _mapTypeName {};
    hstring _critterTypeName {};
    hstring _itemTypeName {};
    hstring _playerCollectionName {};
    hstring _locationCollectionName {};
    hstring _mapCollectionName {};
    hstring _critterCollectionName {};
    hstring _itemCollectionName {};
    hstring _protoMigrationRuleName {};
};

FO_END_NAMESPACE
