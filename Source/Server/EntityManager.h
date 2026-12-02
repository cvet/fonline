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

    struct RestoredHolderIds
    {
        refcount_ptr<ServerEntity> Holder;
        ptr<const Property> Index;
        unordered_set<ident_t> RemovedIds {};
    };

    void InitEntityIdBoundary();
    void LoadEntities();
    void InitLoadedEntities();
    auto LoadLocation(ident_t loc_id, bool& is_error) noexcept -> refcount_nptr<Location>;
    auto LoadMap(ident_t map_id, bool& is_error) noexcept -> refcount_nptr<Map>;
    auto LoadCritter(ident_t cr_id, bool for_player, nptr<ident_t> stored_map_id, bool& is_error) noexcept -> refcount_nptr<Critter>;
    auto LoadCritter(ident_t cr_id, bool for_player, nptr<ident_t> stored_map_id, bool& is_error, vector<RestoredHolderIds>& deferred) noexcept -> refcount_nptr<Critter>;
    auto FinishRestoredHolderIds(vector<RestoredHolderIds>& deferred, bool& is_error) noexcept -> bool;
    auto LoadItem(ident_t item_id, bool& is_error) noexcept -> refcount_nptr<Item>;
    auto LoadItems(const vector<ident_t>& item_ids, bool& is_error) noexcept -> vector<refcount_nptr<Item>>;

    void CallInit(ptr<Location> loc, bool first_time);
    void CallInit(ptr<Map> map, bool first_time);
    void CallInit(ptr<Critter> cr, bool first_time);
    void CallInit(ptr<Item> item, bool first_time);

    void RegisterPlayer(ptr<Player> player, ident_t id, bool persistent = true);
    void UnregisterPlayer(ptr<Player> player);
    void RegisterLocation(ptr<Location> loc);
    void UnregisterLocation(ptr<Location> loc);
    void RegisterMap(ptr<Map> map);
    void UnregisterMap(ptr<Map> map);
    void RegisterCritter(ptr<Critter> cr);
    void UnregisterCritter(ptr<Critter> cr, bool delete_from_db);
    void RegisterItem(ptr<Item> item);
    void UnregisterItem(ptr<Item> item, bool delete_from_db);
    void RegisterCustomEntity(ptr<CustomEntity> custom_entity);
    void UnregisterCustomEntity(ptr<CustomEntity> custom_entity, bool delete_from_db);
    void MakePersistent(ptr<ServerEntity> entity, bool persistent, bool explicitly_requested = false);

    auto CreateCustomInnerEntity(ptr<Entity> holder, hstring entry, hstring pid) -> ptr<CustomEntity>;
    auto CreateCustomEntity(hstring type_name, hstring pid) -> ptr<CustomEntity>;
    auto LoadCustomEntity(ptr<Entity> holder, hstring type_name, ident_t id, bool& is_error) noexcept -> refcount_nptr<CustomEntity>;
    auto LoadCustomEntities(ptr<Entity> holder, hstring type_name, const vector<ident_t>& ids, bool& is_error) noexcept -> vector<refcount_nptr<CustomEntity>>;
    auto GetCustomEntity(hstring type_name, ident_t id) -> refcount_nptr<CustomEntity>;
    void DestroyCustomEntity(ptr<CustomEntity> entity);
    void ForEachCustomEntityView(ptr<CustomEntity> entity, const function<void(ptr<Player> player, bool owner)>& callback);

    void DestroyEntity(ptr<Entity> entity);
    void DestroyInnerEntities(ptr<Entity> holder);
    void DestroyAllEntities();
    void FlushExactEntityId();

private:
    void MakePersistentRecursive(ptr<ServerEntity> entity, unordered_set<ptr<ServerEntity>>& processed);
    void MakeNonPersistentRecursive(ptr<ServerEntity> entity, unordered_set<ptr<ServerEntity>>& processed);
    void UpdateHolderRestoreIndex(ptr<ServerEntity> entity, bool persistent);
    auto GetRestoreIndexHolder(ptr<ServerEntity> entity) -> refcount_nptr<Entity>;
    void ForEachPersistentChildEntity(ptr<ServerEntity> entity, const function<void(ptr<ServerEntity> child)>& callback) const;

    struct LoadedEntityDoc
    {
        AnyData::Document Doc {};
        hstring Proto {};
        bool RemovedByMigration {};
    };

    auto LoadItems(const vector<ident_t>& item_ids, bool& is_error, nptr<vector<RestoredHolderIds>> deferred) noexcept -> vector<refcount_nptr<Item>>;
    void LoadInnerEntities(ptr<Entity> holder, bool& is_error, nptr<vector<RestoredHolderIds>> deferred = nullptr) noexcept;
    void LoadInnerEntitiesEntry(ptr<Entity> holder, hstring entry, bool& is_error, nptr<vector<RestoredHolderIds>> deferred) noexcept;
    void UpdateRestoredHolderIds(ptr<ServerEntity> holder, ptr<const Property> prop, const vector<ident_t>& actual_ids, bool is_error, nptr<vector<RestoredHolderIds>> deferred);
    void PruneRestoredEntityIds(ptr<ServerEntity> entity, bool is_error, const function<void()>& prune_ids);
    auto RestoreItem(ident_t item_id, const AnyData::Document& item_doc, hstring item_pid, bool& is_error) noexcept -> refcount_nptr<Item>;
    auto RestoreCustomEntity(ptr<Entity> holder, hstring type_name, ident_t id, const AnyData::Document& doc, hstring pid, bool& is_error) noexcept -> refcount_nptr<CustomEntity>;
    auto LoadEntityDoc(hstring type_name, hstring collection_name, ident_t id, bool expect_proto, bool& is_error) noexcept -> tuple<AnyData::Document, hstring>;
    auto LoadEntityDocs(hstring type_name, hstring collection_name, const vector<ident_t>& ids, bool expect_proto, bool& is_error) noexcept -> vector<LoadedEntityDoc>;
    auto ParseEntityDoc(hstring type_name, hstring collection_name, ident_t id, AnyData::Document doc, bool expect_proto, bool& is_error) noexcept -> LoadedEntityDoc;
    auto StoreEntityDoc(ptr<ServerEntity> entity) -> AnyData::Document;

    auto ConstructCustomEntity(hstring type_name, hstring pid) -> refcount_ptr<CustomEntity>;
    void AttachCustomEntityToHolder(ptr<CustomEntity> entity, ptr<Entity> holder);
    auto GetCustomEntityHolder(ptr<CustomEntity> entity) -> refcount_ptr<Entity>;

    ident_t ReserveRegistrationId(ptr<const ServerEntity> entity) FO_TSA_EXCLUDES(_registryLock);
    void ReserveEntityIdRange() FO_TSA_EXCLUDES(_registryLock);
    void CaptureFreshEntity(ptr<ServerEntity> entity) FO_TSA_REQUIRES(_registryLock);
    void RegisterEntity(ptr<ServerEntity> entity, ident_t fresh_id) FO_TSA_REQUIRES(_registryLock);
    void UnregisterEntity(ptr<ServerEntity> entity, bool delete_from_db) FO_TSA_REQUIRES(_registryLock);

    ptr<ServerEngine> _engine;

    mutable shared_mutex _registryLock {};
    unordered_map<ident_t, ptr<Player>> _allPlayers FO_TSA_GUARDED_BY(_registryLock) {};
    unordered_map<ident_t, ptr<Location>> _allLocations FO_TSA_GUARDED_BY(_registryLock) {};
    unordered_map<ident_t, ptr<Map>> _allMaps FO_TSA_GUARDED_BY(_registryLock) {};
    unordered_map<ident_t, ptr<Critter>> _allCritters FO_TSA_GUARDED_BY(_registryLock) {};
    unordered_map<ident_t, ptr<Item>> _allItems FO_TSA_GUARDED_BY(_registryLock) {};
    unordered_map<hstring, unordered_map<ident_t, ptr<CustomEntity>>> _allCustomEntities FO_TSA_GUARDED_BY(_registryLock) {};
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
