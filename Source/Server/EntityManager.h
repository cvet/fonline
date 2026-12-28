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

// In the record of a critter: true when it comes back with its location, false when it is loaded alone
inline constexpr string_view IN_LOCATION_DOCUMENT_KEY {"_InLocation"};

// What became of a request to load a part of the world. Any result but `Loaded` leaves nothing of the part in memory
enum class EntityLoadResult : uint8_t
{
    Loaded,
    NotFound, // The part itself has no record
    Dropped, // Removed by a migration rule or a script, or a critter that is not on the map that lists it any more
    Unavailable, // The database has not answered
    Rejected, // A record is missing or damaged, or a script has refused the part
    Contained, // The critter belongs to a stored location and comes back with it
    AlreadyHeld, // This server has the part in memory, or another job works on it
    OtherOwner, // The part belongs to another node of the network
    Stopping, // This node takes nothing any more
};

struct EntityLoadDetails
{
    ident_t StoredMapId {}; // Of a loaded or a contained critter
    string Owner {}; // Name of the other node
};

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
    // The entity with everything it holds, holders before their content
    [[nodiscard]] auto GetEntityTree(ptr<ServerEntity> root) const -> vector<refcount_ptr<ServerEntity>>;
    // The property lists what comes back with the entity when it is loaded
    [[nodiscard]] auto IsContentList(ptr<const ServerEntity> entity, ptr<const Property> prop) const -> bool;
    [[nodiscard]] auto GetPlayer(ident_t id) const noexcept -> refcount_nptr<const Player>;
    [[nodiscard]] auto GetPlayer(ident_t id) noexcept -> refcount_nptr<Player>;
    [[nodiscard]] auto GetPlayers() noexcept -> vector<refcount_ptr<Player>>;
    [[nodiscard]] auto GetPlayersCount() const noexcept -> size_t;
    [[nodiscard]] auto GetLocation(ident_t id) const noexcept -> refcount_nptr<const Location>;
    [[nodiscard]] auto GetLocation(ident_t id) noexcept -> refcount_nptr<Location>;
    [[nodiscard]] auto GetLocations() noexcept -> vector<refcount_ptr<Location>>;
    [[nodiscard]] auto GetLocationsCount() const noexcept -> size_t;
    // What a single server has left in its database or unloaded. A node does not count
    [[nodiscard]] auto GetUnloadedLocationsCount() const noexcept -> size_t;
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

    // Scripts are asked about each stored location unless the whole world has to come back
    void LoadEntities(bool whole_world);
    void InitLoadedEntities();
    void InitLoadedLocation(ptr<Location> loc);
    // The init events of everything that a load has brought, which are due when the root is in place
    void InitLoadedPart(ptr<ServerEntity> root);
    // The caller's context covers the result, which nobody has initialized yet
    auto LoadLocation(ident_t loc_id, EntityLoadResult& result) -> refcount_nptr<Location>;
    auto LoadCritter(ident_t cr_id, bool for_player, nptr<EntityLoadDetails> details, EntityLoadResult& result) -> refcount_nptr<Critter>;
    // Claims a critter that is not in memory and reads its record. With any result but `Loaded` the caller has no claim
    auto ClaimStoredCritter(ident_t cr_id, AnyData::Document& cr_doc, nptr<EntityLoadDetails> details = nullptr) -> EntityLoadResult;
    // Before a critter with a record stops being content of its location, or gets a record again after it did. Throws when
    // another node has the claim, or for the moment another job that looks for this critter
    void ClaimSeparateCritter(ptr<Critter> cr);
    // The same for a critter and its riders before a transfer to `map` or off the map, whatever becomes of them on their way. A
    // transfer that has changed something already could not be refused any more
    void ClaimForTransfer(ptr<Critter> cr, nptr<Map> map);
    // For a persistent critter, after the map lists it or, without a map, before the last one stops doing so. Whoever wants to
    // load a critter alone reads nothing but its record, so a critter never looks separate while it comes back with a location
    void SaveCritterPlacement(ptr<Critter> cr, nptr<Map> map);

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
    void UnregisterCritter(ptr<Critter> cr);
    void RegisterItem(ptr<Item> item);
    void UnregisterItem(ptr<Item> item);
    void RegisterCustomEntity(ptr<CustomEntity> custom_entity);
    void UnregisterCustomEntity(ptr<CustomEntity> custom_entity);
    void MakePersistent(ptr<ServerEntity> entity, bool persistent, bool explicitly_requested = false);
    void ReleaseCritterExplicitPersistence(ptr<Critter> cr, ptr<Map> map);
    void DeleteEntityRecord(ptr<ServerEntity> entity);
    // Takes an entity that no holder lists any more out of memory with its content and leaves the records as they are
    void ForgetEntity(ptr<ServerEntity> entity);

    auto CreateCustomInnerEntity(ptr<Entity> holder, hstring entry, hstring pid) -> ptr<CustomEntity>;
    auto CreateCustomEntity(hstring type_name, hstring pid) -> ptr<CustomEntity>;
    auto GetCustomEntity(hstring type_name, ident_t id) -> refcount_nptr<CustomEntity>;
    void DestroyCustomEntity(ptr<CustomEntity> entity);
    void ForEachCustomEntityView(ptr<CustomEntity> entity, const function<void(ptr<Player> player, bool owner)>& callback);

    void DestroyEntity(ptr<Entity> entity);
    void DestroyInnerEntities(ptr<Entity> holder);
    void DestroyAllEntities();

private:
    // Read from the database and not registered yet
    struct StoredEntity
    {
        refcount_ptr<ServerEntity> Entity;
        nptr<ServerEntity> Holder {}; // Empty for the entity that is loaded and for what the engine holds
        AnyData::Document Updates {}; // What the record still has to take over
    };

    // The ids of one type that one holder lists
    struct StoredList
    {
        optional<size_t> HolderIndex {}; // Position in the part, empty for the engine
        nptr<const Property> IdsProp {}; // Empty for the entity that is loaded, which no holder lists
        hstring TypeName {};
        hstring Entry {};
        vector<ident_t> Ids {};
    };

    // What is loaded as a whole or not at all, holders before their content
    struct StoredPart
    {
        EntityLoadResult Result {EntityLoadResult::Loaded};
        bool RootRegistered {}; // The claim goes back when the root is unregistered, and not before
        vector<StoredEntity> Entities {};
        unordered_set<ident_t> KnownIds {};
        vector<pair<ptr<const Property>, vector<ident_t>>> EngineLists {}; // Lists of the engine that have to be shortened
        vector<ident_t> CritterClaims {}; // Of older critters whose place was in doubt, held until their records tell it
    };

    void ProcessLoadedLocationView(ptr<Location> loc);
    auto CoverEntityTree(ptr<ServerEntity> root) -> vector<refcount_ptr<ServerEntity>>;
    auto LoadEngineEntities() -> bool;
    auto ClaimPart(hstring root_collection, ident_t id, nptr<EntityLoadDetails> details) -> EntityLoadResult;
    void ReleasePart(ident_t id) noexcept;
    static auto IsBeingLoaded(ptr<ServerEntity> entity) -> bool;
    static auto IsBeingDestroyed(ptr<const ServerEntity> entity) noexcept -> bool;
    auto IsPartRoot(ptr<ServerEntity> entity, const unordered_set<ptr<ServerEntity>>& promoted) -> bool;
    static auto IsStoredMap(ptr<Map> map) -> bool;
    static auto NeedsClaimForTransfer(ptr<Critter> cr, nptr<Map> map) -> bool;
    void SaveContentPlacement(ptr<Map> map);
    auto RestoreLocation(ident_t loc_id, AnyData::Document loc_doc, EntityLoadResult& result) -> refcount_nptr<Location>;
    auto PreLoadCritter(ptr<Critter> cr) -> bool;

    auto ReadStoredRecord(hstring type_name, ident_t id, AnyData::Document& doc) -> EntityLoadResult;
    auto ReadStoredCritter(ident_t cr_id, AnyData::Document& cr_doc, nptr<EntityLoadDetails> details) -> EntityLoadResult;
    static auto GetStoredPlacement(const AnyData::Document& cr_doc) -> optional<bool>;
    auto ReadStoredListing(ident_t map_id, ident_t cr_id) -> optional<bool>;
    auto IsStoredPlaceRemoved(ident_t map_id) -> optional<bool>;
    auto IsStoredProtoRemoved(hstring type_name, const AnyData::Document& doc) const -> bool;
    static auto GetStoredId(const AnyData::Document& doc, const string& key) -> ident_t;
    static auto IsStoredIdListed(const AnyData::Document& doc, const string& key, ident_t id) -> bool;
    auto ReadStoredDocs(hstring type_name, const vector<DataBaseKey>& ids, vector<AnyData::Document>& docs) -> bool;
    auto ReadStoredPart(hstring type_name, ident_t id, AnyData::Document doc) -> StoredPart;
    void ReadStoredContent(StoredPart& part, vector<StoredList> lists);
    void AddStoredEntities(StoredPart& part, const_span<StoredList> lists, vector<AnyData::Document>& docs, vector<StoredList>& inner_lists);
    auto AddStoredEntity(StoredPart& part, const StoredList& list, ident_t id, AnyData::Document doc, int32_t position, vector<StoredList>& inner_lists) -> EntityLoadResult;
    auto ClaimOlderCritter(StoredPart& part, ident_t cr_id, ident_t listing_map_id, AnyData::Document& cr_doc) -> EntityLoadResult;
    void ReleaseCritterClaims(const StoredPart& part) noexcept;
    auto ResolveStoredProto(hstring type_name, ident_t id, const AnyData::Document& doc, hstring& proto_id) -> EntityLoadResult;
    auto MigrateStoredRecord(hstring type_name, AnyData::Document& doc, hstring proto_id) -> AnyData::Document;
    auto ConstructStoredEntity(hstring type_name, ident_t id, hstring proto_id) -> refcount_ptr<ServerEntity>;
    auto FitStoredEntity(StoredEntity& stored, const StoredList& list, int32_t position) -> bool;
    auto FitStoredPlacement(StoredEntity& stored, optional<bool> stored_placement) -> bool;
    void CorrectStoredValue(StoredEntity& stored, ptr<const Property> prop, const_span<uint8_t> raw_value);
    void CollectStoredLists(StoredPart& part, size_t entity_index, vector<StoredList>& lists);
    void CollectStoredCustomLists(StoredPart& part, ptr<Entity> holder, optional<size_t> holder_index, vector<StoredList>& lists);
    void AddStoredList(StoredPart& part, vector<StoredList>& lists, StoredList list, const vector<ident_t>& ids);
    auto GetCollectionName(hstring type_name) const -> hstring;
    auto GetStoredKey(hstring type_name, int32_t prop_index) const -> string;

    auto RestoreStoredPart(StoredPart& part) -> bool;
    void RegisterStoredEntity(StoredEntity& stored);
    void AttachStoredEntity(StoredEntity& stored);
    auto PlaceStoredCritters(StoredPart& part) -> bool;
    auto PlaceStoredCritter(ptr<Critter> cr) -> bool;

    void ClaimStoredBefore(ptr<ServerEntity> entity, unordered_set<ptr<ServerEntity>>& promoted);
    void MakePersistentRecursive(ptr<ServerEntity> entity, unordered_set<ptr<ServerEntity>>& processed);
    void MakeNonPersistentRecursive(ptr<ServerEntity> entity, unordered_set<ptr<ServerEntity>>& processed);
    void UpdateHolderRestoreIndex(ptr<ServerEntity> entity, bool persistent);
    auto GetRestoreIndexHolder(ptr<ServerEntity> entity) -> refcount_nptr<Entity>;
    void ForEachChildEntity(ptr<ServerEntity> entity, bool with_temporary_entries, const function<void(ptr<ServerEntity> child)>& callback) const;
    void AddEntityTree(ptr<ServerEntity> root, vector<refcount_ptr<ServerEntity>>& entities) const;
    void ForgetEntities(vector<refcount_ptr<ServerEntity>> entities);
    auto StoreEntityDoc(ptr<ServerEntity> entity) -> AnyData::Document;

    auto ConstructCustomEntity(hstring type_name, ident_t id, hstring pid) -> refcount_ptr<CustomEntity>;
    void AttachCustomEntityToHolder(ptr<CustomEntity> entity, ptr<Entity> holder);
    auto GetCustomEntityHolder(ptr<CustomEntity> entity) -> refcount_ptr<Entity>;

    ident_t ReserveRegistrationId(ptr<const ServerEntity> entity) FO_TSA_EXCLUDES(_registryLock);
    void CaptureFreshEntity(ptr<ServerEntity> entity) FO_TSA_REQUIRES(_registryLock);
    void RegisterEntity(ptr<ServerEntity> entity, ident_t fresh_id) FO_TSA_REQUIRES(_registryLock);
    void UnregisterEntity(ptr<ServerEntity> entity) FO_TSA_REQUIRES(_registryLock);

    ptr<ServerEngine> _engine;

    mutable shared_mutex _registryLock {};
    unordered_map<ident_t, ptr<Player>> _allPlayers FO_TSA_GUARDED_BY(_registryLock) {};
    unordered_map<ident_t, ptr<Location>> _allLocations FO_TSA_GUARDED_BY(_registryLock) {};
    unordered_map<ident_t, ptr<Map>> _allMaps FO_TSA_GUARDED_BY(_registryLock) {};
    unordered_map<ident_t, ptr<Critter>> _allCritters FO_TSA_GUARDED_BY(_registryLock) {};
    unordered_map<ident_t, ptr<Item>> _allItems FO_TSA_GUARDED_BY(_registryLock) {};
    unordered_map<hstring, unordered_map<ident_t, ptr<CustomEntity>>> _allCustomEntities FO_TSA_GUARDED_BY(_registryLock) {};
    unordered_map<ident_t, refcount_ptr<ServerEntity>> _allEntities FO_TSA_GUARDED_BY(_registryLock) {};
    unordered_set<ident_t> _unloadedLocations FO_TSA_GUARDED_BY(_registryLock) {};

    hstring _locationTypeName {};
    hstring _mapTypeName {};
    hstring _critterTypeName {};
    hstring _itemTypeName {};
};

FO_END_NAMESPACE
