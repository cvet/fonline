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
    _locationTypeName {engine->Hashes.to_hashed_string(Location::ENTITY_TYPE_NAME)},
    _mapTypeName {engine->Hashes.to_hashed_string(Map::ENTITY_TYPE_NAME)},
    _critterTypeName {engine->Hashes.to_hashed_string(Critter::ENTITY_TYPE_NAME)},
    _itemTypeName {engine->Hashes.to_hashed_string(Item::ENTITY_TYPE_NAME)}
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

auto EntityManager::GetEntityTree(ptr<ServerEntity> root) const -> vector<refcount_ptr<ServerEntity>>
{
    vector<refcount_ptr<ServerEntity>> entities {};
    AddEntityTree(root, entities);
    return entities;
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

auto EntityManager::GetUnloadedLocationsCount() const noexcept -> size_t
{
    shared_lock lock {_registryLock};

    return _unloadedLocations.size();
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

// Runs single-threaded during init and calls back into the engine, which re-locks the registry
void EntityManager::LoadEntities(bool whole_world) FO_TSA_NO_ANALYSIS
{
    FO_TRACE_ZONE(Entity);

    logging::write("Load entities");

    bool is_network {_engine->Node.IsNetwork()};
    bool failed {!LoadEngineEntities()};
    vector<ident_t> damaged_locations {};
    int32_t left_locations {};
    int32_t foreign_locations {};
    auto loc_ids {_engine->DbStorage.GetAllIntIds(GetCollectionName(_locationTypeName))};

    for (auto loc_id : loc_ids) {
        // Scripts can have created or loaded it already while the game was being initialized
        if (GetLocation(loc_id)) {
            continue;
        }

        AnyData::Document loc_doc {};
        hstring loc_pid {};
        bool load {true};
        auto result {ReadStoredRecord(_locationTypeName, loc_id, loc_doc)};

        if (result == EntityLoadResult::Loaded) {
            result = ResolveStoredProto(_locationTypeName, loc_id, loc_doc, loc_pid);
        }

        if (result == EntityLoadResult::Loaded && !whole_world) {
            size_t requests_before {_engine->DbStorage.GetDbRequestsTotal()};

            if (_engine->OnLocationStartupLoad.Fire(loc_id, loc_pid, load) == Entity::EventResult::StopChain) {
                throw ServerInitException("Location startup load script failed", loc_id, loc_pid);
            }

            // The handler can have loaded it itself
            if (GetLocation(loc_id)) {
                continue;
            }

            // Or it has changed or destroyed it, and for that it had to read its records
            if (_engine->DbStorage.GetDbRequestsTotal() != requests_before) {
                result = ReadStoredRecord(_locationTypeName, loc_id, loc_doc);
            }
        }

        if (result == EntityLoadResult::Loaded && !load) {
            left_locations++;

            if (!is_network) {
                _unloadedLocations.emplace(loc_id);
            }

            continue;
        }

        if (result == EntityLoadResult::Loaded) {
            // `OnInit` or the handler can have loaded and unloaded it before
            _unloadedLocations.erase(loc_id);
            result = ClaimPart(GetCollectionName(_locationTypeName), loc_id, nullptr);

            if (result == EntityLoadResult::Loaded) {
                // Until the claim another node could change the location, so its record is read again
                if (is_network) {
                    loc_doc = {};
                }

                (void)RestoreLocation(loc_id, std::move(loc_doc), result);
            }
        }

        switch (result) {
        case EntityLoadResult::Loaded:
        case EntityLoadResult::Dropped:
        case EntityLoadResult::AlreadyHeld:
            break;
        case EntityLoadResult::OtherOwner:
            left_locations++;
            foreign_locations++;
            break;
        case EntityLoadResult::NotFound:
            // Other nodes and handlers can have destroyed it since the ids were listed
            if (!is_network && vec_exists(_engine->DbStorage.GetAllIntIds(GetCollectionName(_locationTypeName)), loc_id)) {
                logging::write(logging::type::warning, "{} {} has no record", _locationTypeName, loc_id);
                damaged_locations.emplace_back(loc_id);
            }

            break;
        case EntityLoadResult::Rejected:
        case EntityLoadResult::Contained:
            damaged_locations.emplace_back(loc_id);
            break;
        case EntityLoadResult::Unavailable:
            throw ServerInitException("Load entities failed, the database has not answered", loc_id);
        case EntityLoadResult::Stopping:
            throw ServerInitException("Load entities failed, the server is stopping", loc_id);
        }
    }

    // The log names every damaged location by now
    if (failed || !damaged_locations.empty()) {
        throw ServerInitException("Load entities failed, the lines before name every damaged record", damaged_locations.size(), damaged_locations.empty() ? ident_t {} : damaged_locations.front());
    }

    logging::write("Loaded {} locations", _allLocations.size());
    logging::write("Loaded {} maps", _allMaps.size());
    logging::write("Loaded {} critters", _allCritters.size());
    logging::write("Loaded {} items", _allItems.size());
    logging::write("Loaded {} other entities", _allEntities.size() - _allLocations.size() - _allMaps.size() - _allCritters.size() - _allItems.size());

    if (left_locations != 0 && is_network) {
        logging::write("Left {} locations in the database, {} belong to other nodes", left_locations, foreign_locations);
    }
    else if (left_locations != 0) {
        logging::write("Left {} locations in the database", left_locations);
    }
}

void EntityManager::InitLoadedEntities() FO_TSA_NO_ANALYSIS
{
    FO_TRACE_ZONE(Entity);

    logging::write("Init entities");

    auto locs {copy_hold_ref(_allLocations)};
    vector<ptr<ServerEntity>> uncovered_locs {};

    for (ptr<Location> loc : locs) {
        if (!IsEntityAccessValid(loc, false)) {
            uncovered_locs.emplace_back(loc);
        }
    }

    // Scripts have loaded or created these in `OnInit`, and the cover of a handler ends with it
    if (!uncovered_locs.empty()) {
        _engine->RequireCurrentSyncContext()->WidenEntities(uncovered_locs);
    }

    for (ptr<Location> loc : locs) {
        if (!loc->IsDestroyed()) {
            InitLoadedPart(loc);
        }
    }

    // Handlers can send somebody off the map, or to a place that has had its turn, before the turn of his old place comes
    auto init_missed {[this](ptr<ServerEntity> entity) {
        // To widen the cover of the whole world for each of them would take all its locks again
        ScopedSyncContext missed_sync {};

        if (!entity->IsDestroyed() && !IsEntityAccessValid(entity, false)) {
            missed_sync.Sync(entity);
        }

        if (!entity->IsDestroyed() && !entity->IsInitCalled()) {
            InitLoadedPart(entity);
        }
    }};

    for (ptr<Critter> cr : GetCritters()) {
        init_missed(cr);
    }
    for (ptr<Item> item : GetItems()) {
        init_missed(item);
    }

    for (ptr<Location> loc : locs) {
        ProcessLoadedLocationView(loc);
    }
}

void EntityManager::InitLoadedLocation(ptr<Location> loc)
{
    FO_TRACE_ZONE(Entity);

    auto loc_holder {loc.hold_ref()};
    ignore_unused(loc_holder);

    InitLoadedPart(loc);
    ProcessLoadedLocationView(loc);
}

void EntityManager::InitLoadedPart(ptr<ServerEntity> root)
{
    FO_TRACE_ZONE(Entity);

    ValidateEntityAccess(root);

    ScopedSyncContext init_sync {};
    auto entities {CoverEntityTree(root)};

    // The root takes along what is in its place, and the rest is what a handler has sent elsewhere before
    for (auto& entity : entities) {
        if (entity->IsDestroyed()) {
            continue;
        }

        // At a start the turn of its new holder may be still to come, while the caller waits for the root itself
        if (auto holder {entity->GetParentRaw()}; entity != root && holder && IsEntityAccessValid(holder, false) && !holder->IsInitCalled()) {
            continue;
        }

        if (auto loc {entity.dyn_cast<Location>()}) {
            CallInit(loc, false);
        }
        else if (auto cr {entity.dyn_cast<Critter>()}) {
            CallInit(cr, false);
        }
        else if (auto item {entity.dyn_cast<Item>()}) {
            CallInit(item, false);
        }
    }
}

void EntityManager::ProcessLoadedLocationView(ptr<Location> loc)
{
    if (loc->IsDestroyed()) {
        return;
    }

    ScopedSyncContext view_sync {};
    (void)CoverEntityTree(loc);

    for (ptr<Map> map : copy_hold_ref(loc->GetMaps())) {
        if (map->IsDestroyed()) {
            continue;
        }

        // Whoever has gone elsewhere meanwhile has been shown there already
        for (ptr<Critter> cr : copy_hold_ref(map->GetCritters())) {
            if (!cr->IsDestroyed() && cr->GetMapId() == map->GetId()) {
                _engine->MapMngr.ProcessVisibleCritters(cr);
            }
            if (!cr->IsDestroyed() && cr->GetMapId() == map->GetId()) {
                _engine->MapMngr.ProcessVisibleItems(cr);
            }
        }
    }
}

// Handlers have contexts of their own and can send any of the entities elsewhere, while the cover of the root ends with it
auto EntityManager::CoverEntityTree(ptr<ServerEntity> root) -> vector<refcount_ptr<ServerEntity>>
{
    auto entities {GetEntityTree(root)};

    for (auto& entity : entities) {
        EnsureEntitySynced(entity);
    }

    return entities;
}

// The custom entities that the engine singleton itself holds
auto EntityManager::LoadEngineEntities() -> bool
{
    FO_TRACE_ZONE(Entity);

    auto engine_lock {_engine->GetEntityLock()};
    auto ctx {_engine->RequireCurrentSyncContext()};
    ctx->LockSingleton(engine_lock);
    auto unlock_engine {scope_exit([&]() noexcept { safe_call([&] { ctx->UnlockSingleton(engine_lock); }); })};

    StoredPart part {};
    vector<StoredList> lists {};
    CollectStoredCustomLists(part, _engine, std::nullopt, lists);
    ReadStoredContent(part, std::move(lists));

    return part.Result == EntityLoadResult::Loaded && RestoreStoredPart(part);
}

auto EntityManager::LoadLocation(ident_t loc_id, EntityLoadResult& result) -> refcount_nptr<Location>
{
    FO_TRACE_ZONE(Entity);

    result = ClaimPart(GetCollectionName(_locationTypeName), loc_id, nullptr);
    auto loc {result == EntityLoadResult::Loaded ? RestoreLocation(loc_id, {}, result) : refcount_nptr<Location> {}};

    if (result == EntityLoadResult::NotFound) {
        logging::write(logging::type::warning, "{} {} has no record", _locationTypeName, loc_id);
    }

    // It is in memory now, or no load brings it back any more
    if (result == EntityLoadResult::Loaded || result == EntityLoadResult::Dropped || result == EntityLoadResult::NotFound) {
        scoped_lock lock {_registryLock};

        _unloadedLocations.erase(loc_id);
    }

    return loc;
}

// Takes over the claim of the location. An empty record is read here
auto EntityManager::RestoreLocation(ident_t loc_id, AnyData::Document loc_doc, EntityLoadResult& result) -> refcount_nptr<Location>
{
    FO_TRACE_ZONE(Entity);

    StoredPart part {};
    auto release_unregistered {scope_exit([this, loc_id, &part]() noexcept {
        ReleaseCritterClaims(part);

        if (!part.RootRegistered) {
            ReleasePart(loc_id);
        }
    })};

    if (loc_doc.Empty()) {
        result = ReadStoredRecord(_locationTypeName, loc_id, loc_doc);

        if (result != EntityLoadResult::Loaded) {
            return nullptr;
        }
    }

    part = ReadStoredPart(_locationTypeName, loc_id, std::move(loc_doc));
    result = part.Result;

    if (result != EntityLoadResult::Loaded) {
        return nullptr;
    }

    auto loc {require_refcount_ptr(part.Entities.front().Entity.dyn_cast<Location>())};

    // The caller keeps the cover of the location, whose content needs locks of its own only until it is in place
    _engine->RequireCurrentSyncContext()->EnsureFreshEntitySynced(loc);

    ScopedSyncContext content_sync {};
    loc->SetBeingLoaded(true);
    auto finish_loading {scope_exit([loc_ = loc.as_ptr()]() mutable noexcept { loc_->SetBeingLoaded(false); })};

    if (!RestoreStoredPart(part) || !PlaceStoredCritters(part)) {
        result = EntityLoadResult::Rejected;
        return nullptr;
    }

    return loc;
}

auto EntityManager::LoadCritter(ident_t cr_id, bool for_player, nptr<EntityLoadDetails> details, EntityLoadResult& result) -> refcount_nptr<Critter>
{
    FO_TRACE_ZONE(Entity);

    AnyData::Document cr_doc {};
    result = ClaimStoredCritter(cr_id, cr_doc, details);

    if (result == EntityLoadResult::NotFound) {
        logging::write(logging::type::warning, "{} {} has no record", _critterTypeName, cr_id);
    }
    if (result != EntityLoadResult::Loaded) {
        return nullptr;
    }

    StoredPart part {};
    auto release_unregistered {scope_exit([this, cr_id, &part]() noexcept {
        if (!part.RootRegistered) {
            ReleasePart(cr_id);
        }
    })};

    part = ReadStoredPart(_critterTypeName, cr_id, std::move(cr_doc));
    result = part.Result;

    if (result != EntityLoadResult::Loaded) {
        return nullptr;
    }

    auto cr {require_refcount_ptr(part.Entities.front().Entity.dyn_cast<Critter>())};

    if (details) {
        details->StoredMapId = cr->GetProperties()->GetValueFast<ident_t>(cr->GetPropertyMapId());
    }

    _engine->RequireCurrentSyncContext()->EnsureFreshEntitySynced(cr);

    {
        ScopedSyncContext content_sync {};

        if (!RestoreStoredPart(part)) {
            result = EntityLoadResult::Rejected;
            return nullptr;
        }
    }

    bool accepted {false};

    try {
        // Handlers of the pre-load event see the critter bound to its player already
        if (for_player) {
            cr->MarkIsForPlayer();
        }

        accepted = PreLoadCritter(cr);
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Failed during pre-load of critter {} {}", cr->GetProtoId(), cr_id);
        exceptions::report_and_continue(ex);
    }

    if (cr->IsDestroyed()) {
        result = accepted ? EntityLoadResult::Dropped : EntityLoadResult::Rejected;
        return nullptr;
    }
    if (!accepted) {
        ForgetEntity(cr);
        result = EntityLoadResult::Rejected;
        return nullptr;
    }

    return cr;
}

// The persistence-migration boundary: scripts see a fully restored critter before any map attachment or world-entry event
auto EntityManager::PreLoadCritter(ptr<Critter> cr) -> bool
{
    ValidateEntityAccess(cr);

    cr->LockMapTransfers();
    auto restore_transfers {scope_exit([cr]() mutable noexcept { cr->UnlockMapTransfers(); })};

    if (_engine->OnCritterPreLoad.Fire(cr) == Entity::EventResult::StopChain) {
        logging::write(logging::type::warning, "Critter {} {} pre-load failed", cr->GetProtoId(), cr->GetId());
        return false;
    }

    if (cr->IsDestroyed()) {
        logging::write(logging::type::info, "Critter {} {} dropped during pre-load", cr->GetProtoId(), cr->GetId());
    }

    return true;
}

auto EntityManager::ClaimStoredCritter(ident_t cr_id, AnyData::Document& cr_doc, nptr<EntityLoadDetails> details) -> EntityLoadResult
{
    FO_TRACE_ZONE(Entity);

    // Only a hint. But the claim of a critter by mistake would keep it in its location on the other node
    if (_engine->Node.IsNetwork()) {
        if (auto result {ReadStoredCritter(cr_id, cr_doc, details)}; result != EntityLoadResult::Loaded) {
            return result;
        }
    }

    if (auto result {ClaimPart(GetCollectionName(_critterTypeName), cr_id, details)}; result != EntityLoadResult::Loaded) {
        return result;
    }

    auto result {EntityLoadResult::Rejected};
    auto release_refused {scope_exit([this, cr_id, &result]() noexcept {
        if (result != EntityLoadResult::Loaded) {
            ReleasePart(cr_id);
        }
    })};

    result = ReadStoredCritter(cr_id, cr_doc, details);

    // An older record does not tell that the critter has come back with its location in the meantime
    if (result == EntityLoadResult::Loaded) {
        shared_lock lock {_registryLock};

        if (_allCritters.contains(cr_id)) {
            result = EntityLoadResult::AlreadyHeld;
        }
    }

    return result;
}

void EntityManager::ClaimSeparateCritter(ptr<Critter> cr)
{
    if (cr->HasOwnClaim()) {
        return;
    }

    // Whoever holds the claim now is a job that looks for the critter and gives it back
    EntityLoadDetails details {};
    auto result {ClaimPart(cr->IsPersistent() ? GetCollectionName(_critterTypeName) : hstring {}, cr->GetId(), &details)};

    if (result != EntityLoadResult::Loaded) {
        throw EntityManagerException("Critter can't leave its location, its claim is refused", cr->GetId(), result, details.Owner);
    }

    cr->SetOwnClaim();
}

void EntityManager::ClaimForTransfer(ptr<Critter> cr, nptr<Map> map)
{
    if (NeedsClaimForTransfer(cr, map)) {
        ClaimSeparateCritter(cr);
    }

    for (ptr<Critter> rider : cr->GetAttachedCritters()) {
        ValidateEntityAccess(rider);

        if (!rider->IsDestroying() && NeedsClaimForTransfer(rider, map)) {
            ClaimSeparateCritter(rider);
        }
    }
}

auto EntityManager::NeedsClaimForTransfer(ptr<Critter> cr, nptr<Map> map) -> bool
{
    // On the way from one stored map to another nobody lists the critter, while its record stays
    if (cr->IsPersistent() && cr->IsExplicitlyPersistent()) {
        return true;
    }

    // Everybody on a persistent map has a record. Only a stored location brings somebody back, and never the critter of a player
    return map && map->IsPersistent() && cr->IsStoredInLocation() && (cr->GetControlledByPlayer() || !IsStoredMap(map));
}

void EntityManager::SaveCritterPlacement(ptr<Critter> cr, nptr<Map> map)
{
    bool in_location {map && IsStoredMap(map)};

    if (cr->IsStoredInLocation() == in_location) {
        return;
    }

    // Scripts can have made a critter explicitly persistent after its transfer was claimed for
    if (!in_location) {
        ClaimSeparateCritter(cr);
    }

    cr->SetStoredInLocation(in_location);
    _engine->DbStorage.Update(_engine->CrittersCollectionName, cr->GetId(), IN_LOCATION_DOCUMENT_KEY, AnyData::Value {in_location});
}

// Nothing of a stored part is read or changed before. Without a collection the part has no record yet
auto EntityManager::ClaimPart(hstring root_collection, ident_t id, nptr<EntityLoadDetails> details) -> EntityLoadResult
{
    NodeClaimResult claim {_engine->Node.ClaimPart(root_collection, id)};

    switch (claim.Status) {
    case NodeClaimStatus::Owned:
        return EntityLoadResult::Loaded;
    case NodeClaimStatus::AlreadyHeld:
    case NodeClaimStatus::Busy:
        return EntityLoadResult::AlreadyHeld;
    case NodeClaimStatus::OtherOwner:
        if (details) {
            details->Owner = std::move(claim.Owner);
        }

        return EntityLoadResult::OtherOwner;
    case NodeClaimStatus::NotFound:
        return EntityLoadResult::NotFound;
    case NodeClaimStatus::RunLost:
    case NodeClaimStatus::NoRun:
        return EntityLoadResult::Stopping;
    case NodeClaimStatus::Failed:
    case NodeClaimStatus::BrokenRecord:
        return EntityLoadResult::Unavailable;
    }

    FO_UNREACHABLE_PLACE();
}

void EntityManager::ReleasePart(ident_t id) noexcept
{
    safe_call([this, id]() { _engine->Node.ReleasePart(id); });
}

auto EntityManager::ReadStoredRecord(hstring type_name, ident_t id, AnyData::Document& doc) -> EntityLoadResult
{
    vector<AnyData::Document> docs {};

    if (!ReadStoredDocs(type_name, {id}, docs)) {
        return EntityLoadResult::Unavailable;
    }
    if (docs.front().Empty()) {
        return EntityLoadResult::NotFound;
    }

    doc = std::move(docs.front());
    return EntityLoadResult::Loaded;
}

// Refuses a critter that comes back with its location, where it would be a second time
auto EntityManager::ReadStoredCritter(ident_t cr_id, AnyData::Document& cr_doc, nptr<EntityLoadDetails> details) -> EntityLoadResult
{
    auto result {ReadStoredRecord(_critterTypeName, cr_id, cr_doc)};

    if (result != EntityLoadResult::Loaded) {
        return result;
    }

    string map_key {GetStoredKey(_critterTypeName, Critter::MapId_RegIndex)};
    ident_t map_id {GetStoredId(cr_doc, map_key)};
    optional<bool> in_location {GetStoredPlacement(cr_doc)};

    // An older record leaves the question to the map. With every location in memory the registry has answered it already
    if (!in_location && map_id && (_engine->Node.IsNetwork() || GetUnloadedLocationsCount() != 0)) {
        in_location = ReadStoredListing(map_id, cr_id);

        if (!in_location) {
            return EntityLoadResult::Unavailable;
        }

        // The critter can have come back with its location and died there since its record was read
        if (!*in_location) {
            result = ReadStoredRecord(_critterTypeName, cr_id, cr_doc);

            if (result != EntityLoadResult::Loaded) {
                return result;
            }

            map_id = GetStoredId(cr_doc, map_key);
            in_location = GetStoredPlacement(cr_doc);
        }
    }

    // Whoever has a record of its own does not go with a place that nobody will ever load again
    if (in_location.value_or(false)) {
        optional<bool> is_removed {IsStoredPlaceRemoved(map_id)};

        if (!is_removed) {
            return EntityLoadResult::Unavailable;
        }

        in_location = !*is_removed;
    }

    if (!in_location.value_or(false)) {
        return EntityLoadResult::Loaded;
    }

    if (details) {
        details->StoredMapId = map_id;
    }

    logging::write(logging::type::warning, "Critter {} belongs to map {} and comes back with its location only", cr_id, map_id);
    return EntityLoadResult::Contained;
}

auto EntityManager::GetStoredPlacement(const AnyData::Document& cr_doc) -> optional<bool>
{
    auto value {cr_doc.Find(IN_LOCATION_DOCUMENT_KEY, AnyData::ValueType::Bool)};
    return value ? optional<bool> {value->AsBool()} : std::nullopt;
}

// Tells whether the map would bring the critter back. The answer is empty when the database gives none
auto EntityManager::ReadStoredListing(ident_t map_id, ident_t cr_id) -> optional<bool>
{
    vector<AnyData::Document> docs {};

    if (!ReadStoredDocs(_mapTypeName, {map_id}, docs)) {
        return std::nullopt;
    }
    if (!IsStoredIdListed(docs.front(), GetStoredKey(_mapTypeName, Map::CritterIds_RegIndex), cr_id)) {
        return false;
    }

    // Scripts can store a map without its location, and a crash can leave one. Nobody loads such a map any more
    ident_t loc_id {GetStoredId(docs.front(), GetStoredKey(_mapTypeName, Map::LocId_RegIndex))};

    if (!loc_id) {
        return false;
    }
    if (!ReadStoredDocs(_locationTypeName, {loc_id}, docs)) {
        return std::nullopt;
    }

    return IsStoredIdListed(docs.front(), GetStoredKey(_locationTypeName, Location::MapIds_RegIndex), map_id);
}

// True when a migration rule has removed the map or its location, so that no node can have them in memory. Anything else, a record
// that is missing too, can change while it is read. The answer is empty when the database gives none
auto EntityManager::IsStoredPlaceRemoved(ident_t map_id) -> optional<bool>
{
    vector<AnyData::Document> docs {};

    if (!map_id) {
        return false;
    }
    if (!ReadStoredDocs(_mapTypeName, {map_id}, docs)) {
        return std::nullopt;
    }
    if (IsStoredProtoRemoved(_mapTypeName, docs.front())) {
        return true;
    }

    ident_t loc_id {GetStoredId(docs.front(), GetStoredKey(_mapTypeName, Map::LocId_RegIndex))};

    if (!loc_id) {
        return false;
    }
    if (!ReadStoredDocs(_locationTypeName, {loc_id}, docs)) {
        return std::nullopt;
    }

    return IsStoredProtoRemoved(_locationTypeName, docs.front());
}

// Scripts that remove entities decide by the whole record, so their answer is not asked here
auto EntityManager::IsStoredProtoRemoved(hstring type_name, const AnyData::Document& doc) const -> bool
{
    auto value {doc.Find(PropertiesSerializer::PROTO_DOCUMENT_KEY, AnyData::ValueType::String)};

    if (!value) {
        return false;
    }

    hstring proto_id {_engine->Hashes.to_hashed_string(value->AsString())};
    optional<hstring> migrated_id {_engine->CheckMigrationRule(_engine->Hashes.to_hashed_string("Proto"), type_name, proto_id)};
    return migrated_id && !*migrated_id;
}

auto EntityManager::GetStoredId(const AnyData::Document& doc, const string& key) -> ident_t
{
    auto value {doc.Find(key, AnyData::ValueType::Int64)};
    return value ? ident_t {value->AsInt64()} : ident_t {};
}

auto EntityManager::IsStoredIdListed(const AnyData::Document& doc, const string& key, ident_t id) -> bool
{
    auto ids {doc.Find(key, AnyData::ValueType::Array)};

    return ids && std::ranges::any_of(ids->AsArray(), [id](const AnyData::Value& value) { //
        return value.Type() == AnyData::ValueType::Int64 && value.AsInt64() == id.underlying_value();
    });
}

auto EntityManager::ReadStoredDocs(hstring type_name, const vector<DataBaseKey>& ids, vector<AnyData::Document>& docs) -> bool
{
    try {
        docs = _engine->DbStorage.GetMany(GetCollectionName(type_name), ids);
        return true;
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Failed to read {} records of type {}", ids.size(), type_name);
        exceptions::report_and_continue(ex);
        return false;
    }
}

// Reads what the entity of the record holds down to the last level. Nothing is registered or written yet, so a part
// that turns out to be damaged leaves no traces
auto EntityManager::ReadStoredPart(hstring type_name, ident_t id, AnyData::Document doc) -> StoredPart
{
    FO_TRACE_ZONE(Entity);

    StoredPart part {};
    auto release_claims {scope_fail([this, &part]() noexcept { ReleaseCritterClaims(part); })};
    vector<StoredList> lists {};
    AddStoredList(part, lists, StoredList {.TypeName = type_name}, {id});

    vector<AnyData::Document> docs {};
    docs.emplace_back(std::move(doc));

    vector<StoredList> inner_lists {};
    AddStoredEntities(part, lists, docs, inner_lists);
    ReadStoredContent(part, std::move(inner_lists));
    return part;
}

// One database request per type and level of nesting, however many entities there are
void EntityManager::ReadStoredContent(StoredPart& part, vector<StoredList> lists)
{
    FO_TRACE_ZONE(Entity);

    while (!lists.empty()) {
        std::ranges::stable_sort(lists, [](const StoredList& left, const StoredList& right) { return left.TypeName.as_str() < right.TypeName.as_str(); });

        vector<StoredList> inner_lists {};

        for (size_t first {0}; first < lists.size();) {
            hstring type_name {lists[first].TypeName};
            vector<DataBaseKey> ids {};
            size_t last {first};

            for (; last < lists.size() && lists[last].TypeName == type_name; last++) {
                ids.insert(ids.end(), lists[last].Ids.begin(), lists[last].Ids.end());
            }

            vector<AnyData::Document> docs {};

            if (!ReadStoredDocs(type_name, ids, docs)) {
                part.Result = EntityLoadResult::Unavailable;
                return;
            }

            AddStoredEntities(part, const_span<StoredList> {lists}.subspan(first, last - first), docs, inner_lists);

            if (part.Result == EntityLoadResult::Unavailable || part.Result == EntityLoadResult::Stopping) {
                return;
            }

            first = last;
        }

        lists = std::move(inner_lists);
    }
}

// The lists have one type. After a damaged record the others are still examined, so the log names every one of them
void EntityManager::AddStoredEntities(StoredPart& part, const_span<StoredList> lists, vector<AnyData::Document>& docs, vector<StoredList>& inner_lists)
{
    FO_TRACE_ZONE(Entity);

    size_t doc_index {0};

    for (const auto& list : lists) {
        vector<ident_t> kept_ids {};
        kept_ids.reserve(list.Ids.size());

        for (auto id : list.Ids) {
            auto result {EntityLoadResult::Rejected};

            try {
                result = AddStoredEntity(part, list, id, std::move(docs[doc_index]), numeric_cast<int32_t>(kept_ids.size()), inner_lists);
            }
            catch (const std::exception& ex) {
                logging::write(logging::type::warning, "Failed to restore {} {}", list.TypeName, id);
                exceptions::report_and_continue(ex);
            }

            doc_index++;

            if (result == EntityLoadResult::Loaded) {
                kept_ids.emplace_back(id);
            }
            else if (result == EntityLoadResult::Unavailable || result == EntityLoadResult::Stopping) {
                part.Result = result;
                return;
            }
            else if (!list.IdsProp) {
                part.Result = result;
            }
            else if (result != EntityLoadResult::Dropped) {
                part.Result = EntityLoadResult::Rejected;
            }
        }

        // What was dropped leaves the list too
        if (list.IdsProp && kept_ids.size() != list.Ids.size()) {
            if (list.HolderIndex) {
                CorrectStoredValue(part.Entities[*list.HolderIndex], list.IdsProp, make_const_span(kept_ids));
            }
            else {
                part.EngineLists.emplace_back(list.IdsProp, std::move(kept_ids));
            }
        }
    }
}

auto EntityManager::AddStoredEntity(StoredPart& part, const StoredList& list, ident_t id, AnyData::Document doc, int32_t position, vector<StoredList>& inner_lists) -> EntityLoadResult
{
    if (doc.Empty()) {
        logging::write(logging::type::warning, "{} {} has no record", list.TypeName, id);
        // An interrupted move leaves a separate critter in the list of its old map, and nobody corrects it while the map is not loaded
        return list.TypeName == _critterTypeName ? EntityLoadResult::Dropped : EntityLoadResult::NotFound;
    }

    if (list.TypeName == _critterTypeName && list.HolderIndex && !GetStoredPlacement(doc)) {
        auto claim_result {ClaimOlderCritter(part, id, part.Entities[*list.HolderIndex].Entity->GetId(), doc)};

        if (claim_result != EntityLoadResult::Loaded) {
            return claim_result;
        }
    }

    hstring proto_id {};
    auto proto_result {ResolveStoredProto(list.TypeName, id, doc, proto_id)};

    if (proto_result != EntityLoadResult::Loaded) {
        return proto_result;
    }

    auto updates {MigrateStoredRecord(list.TypeName, doc, proto_id)};
    auto entity {ConstructStoredEntity(list.TypeName, id, proto_id)};

    if (!PropertiesSerializer::LoadFromDocument(entity->GetPropertiesForEdit(), doc, _engine->Hashes, *_engine)) {
        logging::write(logging::type::warning, "Failed to restore properties of {} {}", list.TypeName, id);
        return EntityLoadResult::Rejected;
    }

    StoredEntity stored {.Entity = std::move(entity), .Updates = std::move(updates)};

    if (list.HolderIndex) {
        stored.Holder = part.Entities[*list.HolderIndex].Entity;
    }

    if (stored.Entity.dyn_cast<Critter>() && !FitStoredPlacement(stored, GetStoredPlacement(doc))) {
        logging::write(logging::type::warning, "Critter {} leaves the list of its map, its record says that it is elsewhere", id);
        return EntityLoadResult::Dropped;
    }
    if (list.IdsProp && !FitStoredEntity(stored, list, position)) {
        logging::write(logging::type::warning, "{} {} is listed by a holder that its record does not name", list.TypeName, id);
        return EntityLoadResult::Rejected;
    }

    part.Entities.emplace_back(std::move(stored));
    CollectStoredLists(part, part.Entities.size() - 1, inner_lists);
    return EntityLoadResult::Loaded;
}

// While an older record names the map that lists the critter, whoever is asked for him alone finds him there. When a crash has left
// anything else, the map that the record names comes first, and then the claim decides
auto EntityManager::ClaimOlderCritter(StoredPart& part, ident_t cr_id, ident_t listing_map_id, AnyData::Document& cr_doc) -> EntityLoadResult
{
    ident_t map_id {GetStoredId(cr_doc, GetStoredKey(_critterTypeName, Critter::MapId_RegIndex))};

    if (map_id == listing_map_id) {
        return EntityLoadResult::Loaded;
    }

    if (map_id) {
        optional<bool> is_listed {ReadStoredListing(map_id, cr_id)};

        if (!is_listed) {
            return EntityLoadResult::Unavailable;
        }
        if (*is_listed) {
            logging::write(logging::type::warning, "Critter {} leaves the list of map {}, its record names map {} that lists it too", cr_id, listing_map_id, map_id);
            return EntityLoadResult::Dropped;
        }
    }

    auto result {ClaimPart(GetCollectionName(_critterTypeName), cr_id, nullptr)};

    if (result == EntityLoadResult::Loaded) {
        part.CritterClaims.emplace_back(cr_id);
        // Until the claim its last owner could change the record
        result = ReadStoredRecord(_critterTypeName, cr_id, cr_doc);
    }

    if (result == EntityLoadResult::OtherOwner || result == EntityLoadResult::AlreadyHeld || result == EntityLoadResult::NotFound) {
        logging::write(logging::type::warning, "Critter {} leaves the list of map {}, it was loaded or destroyed alone", cr_id, listing_map_id);
        return EntityLoadResult::Dropped;
    }

    return result;
}

void EntityManager::ReleaseCritterClaims(const StoredPart& part) noexcept
{
    for (ident_t cr_id : part.CritterClaims) {
        ReleasePart(cr_id);
    }
}

// The prototype after the migration rules. An entity whose prototype a rule has removed is dropped on purpose
auto EntityManager::ResolveStoredProto(hstring type_name, ident_t id, const AnyData::Document& doc, hstring& proto_id) -> EntityLoadResult
{
    const auto& type_desc {_engine->GetEntityType(type_name)};

    if (doc.Contains(PropertiesSerializer::PROTO_DOCUMENT_KEY)) {
        const auto& proto_value {doc[PropertiesSerializer::PROTO_DOCUMENT_KEY]};

        if (proto_value.Type() != AnyData::ValueType::String) {
            logging::write(logging::type::warning, "'_Proto' section of {} {} is not string type (but {})", type_name, id, proto_value.Type());
            return EntityLoadResult::Rejected;
        }

        string_view proto_name {proto_value.AsString()};

        if (proto_name.empty()) {
            logging::write(logging::type::warning, "'_Proto' section of {} {} is empty", type_name, id);
            return EntityLoadResult::Rejected;
        }

        hstring stored_proto_id {_engine->Hashes.to_hashed_string(proto_name)};
        proto_id = _engine->ResolveDocumentProto(type_name, stored_proto_id, doc);

        if (!proto_id) {
            logging::write(logging::type::info, "{} {} dropped: proto {} removed by migration rule", type_name, id, stored_proto_id);
            return EntityLoadResult::Dropped;
        }
    }
    else if (type_desc.Exported) {
        logging::write(logging::type::warning, "'_Proto' section of {} {} not found", type_name, id);
        return EntityLoadResult::Rejected;
    }
    else if (type_desc.HasProtos) {
        proto_id = _engine->Hashes.to_hashed_string("Default");
    }

    if (type_desc.HasProtos && !_engine->GetProtoEntity(type_name, proto_id)) {
        logging::write(logging::type::warning, "{} {} proto {} not found", type_name, id, proto_id);
        return EntityLoadResult::Rejected;
    }

    return EntityLoadResult::Loaded;
}

// Brings a record to the current names and values and returns the changes that the database has to take over
auto EntityManager::MigrateStoredRecord(hstring type_name, AnyData::Document& doc, hstring proto_id) -> AnyData::Document
{
    auto registrar {_engine->GetPropertyRegistrar(type_name)};
    FO_VERIFY_AND_THROW(registrar, "Missing property registrar for document migration", type_name);

    optional<AnyData::Value> migrated_proto {};

    if (doc.Contains(PropertiesSerializer::PROTO_DOCUMENT_KEY) && doc[PropertiesSerializer::PROTO_DOCUMENT_KEY].AsString() != proto_id.as_str()) {
        migrated_proto = AnyData::Value {string {proto_id.as_str()}};
    }

    AnyData::Document updates {};
    (void)PropertiesSerializer::MigrateDocument(registrar, doc, &updates, std::move(migrated_proto));
    return updates;
}

auto EntityManager::ConstructStoredEntity(hstring type_name, ident_t id, hstring proto_id) -> refcount_ptr<ServerEntity>
{
    if (type_name == _locationTypeName) {
        auto proto {_engine->GetProtoLocation(proto_id)};
        FO_VERIFY_AND_THROW(proto, "Missing location prototype", proto_id);
        return safe_alloc::make_refcounted<Location>(_engine, id, proto);
    }

    if (type_name == _mapTypeName) {
        auto proto {_engine->GetProtoMap(proto_id)};
        FO_VERIFY_AND_THROW(proto, "Missing map prototype", proto_id);
        return safe_alloc::make_refcounted<Map>(_engine, id, proto, nullptr, _engine->MapMngr.GetStaticMap(proto));
    }

    if (type_name == _critterTypeName) {
        auto proto {_engine->GetProtoCritter(proto_id)};
        FO_VERIFY_AND_THROW(proto, "Missing critter prototype", proto_id);
        return safe_alloc::make_refcounted<Critter>(_engine, id, proto);
    }

    if (type_name == _itemTypeName) {
        auto proto {_engine->GetProtoItem(proto_id)};
        FO_VERIFY_AND_THROW(proto, "Missing item prototype", proto_id);
        return safe_alloc::make_refcounted<Item>(_engine, id, proto);
    }

    return ConstructCustomEntity(type_name, id, proto_id);
}

// Who holds an entity must agree on both sides, while the list alone decides about the place in it. What a list or a map
// has outgrown is corrected, and `false` means that the record belongs elsewhere
auto EntityManager::FitStoredEntity(StoredEntity& stored, const StoredList& list, int32_t position) -> bool
{
    auto props {stored.Entity->GetProperties()};
    ident_t holder_id {stored.Holder ? stored.Holder->GetId() : ident_t {}};

    if (auto map {stored.Entity.dyn_cast<Map>()}) {
        if (props->GetValueFast<int32_t>(map->GetPropertyLocMapIndex()) != position) {
            CorrectStoredValue(stored, map->GetPropertyLocMapIndex(), object_to_bytes(position));
        }

        return props->GetValueFast<ident_t>(map->GetPropertyLocId()) == holder_id;
    }

    if (auto cr {stored.Entity.dyn_cast<Critter>()}) {
        if (props->GetValueFast<ident_t>(cr->GetPropertyMapId()) != holder_id) {
            CorrectStoredValue(stored, cr->GetPropertyMapId(), object_to_bytes(holder_id));
        }

        return true;
    }

    if (auto item {stored.Entity.dyn_cast<Item>()}) {
        auto ownership {props->GetValueFast<ItemOwnership>(item->GetPropertyOwnership())};

        if (auto holder_map {stored.Holder.dyn_cast<Map>()}) {
            auto map_size {holder_map->GetProperties()->GetValueFast<msize>(holder_map->GetPropertySize())};
            auto hex {props->GetValueFast<mpos>(item->GetPropertyHex())};

            if (!map_size.is_valid_pos(hex)) {
                CorrectStoredValue(stored, item->GetPropertyHex(), object_to_bytes(map_size.clamp_pos(hex)));
            }

            return ownership == ItemOwnership::MapHex && props->GetValueFast<ident_t>(item->GetPropertyMapId()) == holder_id;
        }
        if (stored.Holder.dyn_cast<Critter>()) {
            return ownership == ItemOwnership::CritterInventory && props->GetValueFast<ident_t>(item->GetPropertyCritterId()) == holder_id;
        }

        return ownership == ItemOwnership::ItemContainer && props->GetValueFast<ident_t>(item->GetPropertyContainerId()) == holder_id;
    }

    auto custom_entity {stored.Entity.dyn_cast<CustomEntity>()};
    FO_VERIFY_AND_THROW(custom_entity, "Stored entity has an unexpected type", list.TypeName);

    if (props->GetValueFast<hstring>(custom_entity->GetPropertyCustomHolderEntry()) != list.Entry) {
        CorrectStoredValue(stored, custom_entity->GetPropertyCustomHolderEntry(), object_to_bytes(list.Entry.as_hash()));
    }

    return props->GetValueFast<ident_t>(custom_entity->GetPropertyCustomHolderId()) == holder_id;
}

// The record of a critter has the last word about its place, because it may be separate, on a map of another location and
// with another node already
auto EntityManager::FitStoredPlacement(StoredEntity& stored, optional<bool> stored_placement) -> bool
{
    auto cr {require_refcount_ptr(stored.Entity.dyn_cast<Critter>())};
    bool in_location {static_cast<bool>(stored.Holder)};

    if (in_location && stored_placement) {
        ident_t map_id {cr->GetProperties()->GetValueFast<ident_t>(cr->GetPropertyMapId())};

        if (!*stored_placement || map_id != stored.Holder->GetId()) {
            return false;
        }
    }

    // Only the nodes of a network ask the record before they know the map. Whoever has lost its place says so from now on
    if (stored_placement ? *stored_placement != in_location : _engine->Node.IsNetwork()) {
        stored.Updates.Assign(string {IN_LOCATION_DOCUMENT_KEY}, AnyData::Value {in_location});
    }

    return true;
}

// Past the setters, which would act on an entity that nobody may see yet
void EntityManager::CorrectStoredValue(StoredEntity& stored, ptr<const Property> prop, const_span<uint8_t> raw_value)
{
    stored.Entity->GetPropertiesForEdit()->SetRawData(prop, raw_value);

    if (prop->IsDataBaseStored()) {
        stored.Updates.Assign(string {prop->GetName()}, PropertiesSerializer::SavePropertyToValue(prop, raw_value, _engine->Hashes, *_engine));
    }
}

void EntityManager::CollectStoredLists(StoredPart& part, size_t entity_index, vector<StoredList>& lists)
{
    auto entity {part.Entities[entity_index].Entity};
    auto props {entity->GetProperties()};

    auto add_list {[&](ptr<const Property> ids_prop, hstring type_name) { //
        AddStoredList(part, lists, StoredList {.HolderIndex = entity_index, .IdsProp = ids_prop, .TypeName = type_name}, props->GetValueFast<vector<ident_t>>(ids_prop));
    }};

    if (auto loc {entity.dyn_cast<Location>()}) {
        add_list(loc->GetPropertyMapIds(), _mapTypeName);
    }
    else if (auto map {entity.dyn_cast<Map>()}) {
        add_list(map->GetPropertyCritterIds(), _critterTypeName);
        add_list(map->GetPropertyItemIds(), _itemTypeName);
    }
    else if (auto cr {entity.dyn_cast<Critter>()}) {
        add_list(cr->GetPropertyItemIds(), _itemTypeName);
    }
    else if (auto item {entity.dyn_cast<Item>()}) {
        add_list(item->GetPropertyInnerItemIds(), _itemTypeName);
    }

    CollectStoredCustomLists(part, entity, entity_index, lists);
}

void EntityManager::CollectStoredCustomLists(StoredPart& part, ptr<Entity> holder, optional<size_t> holder_index, vector<StoredList>& lists)
{
    for (const auto& [entry, entry_desc] : _engine->GetEntityType(holder->GetTypeName()).HolderEntries) {
        auto ids_prop {_engine->GetEntityHolderIdsProp(holder, entry)};

        AddStoredList(part, lists, StoredList {.HolderIndex = holder_index, .IdsProp = ids_prop, .TypeName = entry_desc.TargetType, .Entry = entry}, holder->GetProperties()->GetValueFast<vector<ident_t>>(ids_prop));
    }
}

// Every entity has one place in a part, so an id that comes twice is as wrong as an id that names nothing
void EntityManager::AddStoredList(StoredPart& part, vector<StoredList>& lists, StoredList list, const vector<ident_t>& ids)
{
    for (auto id : ids) {
        if (!id || !part.KnownIds.emplace(id).second) {
            logging::write(logging::type::warning, "{} {} is listed {}", list.TypeName, id, id ? "twice" : "without an id");
            part.Result = EntityLoadResult::Rejected;
            continue;
        }

        list.Ids.emplace_back(id);
    }

    if (!list.Ids.empty()) {
        lists.emplace_back(std::move(list));
    }
}

auto EntityManager::GetCollectionName(hstring type_name) const -> hstring
{
    auto registrar {_engine->GetPropertyRegistrar(type_name)};
    FO_VERIFY_AND_THROW(registrar, "Missing property registrar of a stored type", type_name);
    return registrar->GetTypeNamePlural();
}

auto EntityManager::GetStoredKey(hstring type_name, int32_t prop_index) const -> string
{
    auto registrar {_engine->GetPropertyRegistrar(type_name)};
    FO_VERIFY_AND_THROW(registrar, "Missing property registrar of a stored type", type_name);
    auto prop {registrar->GetPropertyByIndex(prop_index)};
    FO_VERIFY_AND_THROW(prop, "Property not found by index", type_name, prop_index);
    return string {prop->GetName()};
}

// The changes that the reading has found necessary are saved only after every entity is in its place
auto EntityManager::RestoreStoredPart(StoredPart& part) -> bool
{
    FO_TRACE_ZONE(Entity);

    vector<refcount_ptr<ServerEntity>> registered {};
    registered.reserve(part.Entities.size());

    try {
        for (auto& stored : part.Entities) {
            RegisterStoredEntity(stored);
            part.RootRegistered = true;
            registered.emplace_back(stored.Entity);
            AttachStoredEntity(stored);
        }

        for (auto& stored : part.Entities) {
            stored.Entity->SetPersistent(true);
        }

        for (auto& stored : part.Entities) {
            if (!stored.Updates.Empty()) {
                _engine->DbStorage.UpdateFields(stored.Entity->GetTypeNamePlural(), stored.Entity->GetId(), stored.Updates);
            }
        }

        for (const auto& [ids_prop, ids] : part.EngineLists) {
            _engine->GetPropertiesForEdit()->SetValue(ids_prop, ids);
        }

        return true;
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Failed to restore {} entities, {} of them registered", part.Entities.size(), registered.size());
        exceptions::report_and_continue(ex);
    }

    ForgetEntities(registered);
    return false;
}

void EntityManager::RegisterStoredEntity(StoredEntity& stored)
{
    if (auto loc {stored.Entity.dyn_cast<Location>()}) {
        RegisterLocation(loc);
    }
    else if (auto map {stored.Entity.dyn_cast<Map>()}) {
        RegisterMap(map);
    }
    else if (auto cr {stored.Entity.dyn_cast<Critter>()}) {
        // Off the map until it is placed there, while the record keeps the map
        cr->GetPropertiesForEdit()->SetRawData(cr->GetPropertyMapId(), object_to_bytes(ident_t {}));

        if (!stored.Holder) {
            cr->SetOwnClaim();
        }

        RegisterCritter(cr);
    }
    else if (auto item {stored.Entity.dyn_cast<Item>()}) {
        RegisterItem(item);
        item->SetStatic(false);
    }
    else {
        auto custom_entity {require_refcount_ptr(stored.Entity.dyn_cast<CustomEntity>())};

        // Publication validates the entity against its final holder and the lock it takes from there
        if (stored.Holder) {
            AttachCustomEntityToHolder(custom_entity, stored.Holder);
        }
        else {
            AttachCustomEntityToHolder(custom_entity, _engine);
        }

        RegisterCustomEntity(custom_entity);
    }
}

void EntityManager::AttachStoredEntity(StoredEntity& stored)
{
    if (auto custom_entity {stored.Entity.dyn_cast<CustomEntity>()}) {
        ptr<Entity> holder {stored.Holder ? ptr<Entity> {stored.Holder} : ptr<Entity> {_engine}};
        holder->AddInnerEntity(custom_entity->GetCustomHolderEntry(), custom_entity);
    }
    else if (auto map {stored.Entity.dyn_cast<Map>()}) {
        auto loc {stored.Holder.dyn_cast<Location>()};
        FO_VERIFY_AND_THROW(loc, "Stored map has no location", map->GetId());
        loc->RestoreMap(map);
    }
    else if (auto cr {stored.Entity.dyn_cast<Critter>()}) {
        cr->SetPendingMap(stored.Holder.dyn_cast<Map>());
        cr->SetStoredInLocation(static_cast<bool>(stored.Holder));
    }
    else if (auto item {stored.Entity.dyn_cast<Item>()}) {
        if (auto holder_map {stored.Holder.dyn_cast<Map>()}) {
            holder_map->SetItem(item);
        }
        else if (auto holder_cr {stored.Holder.dyn_cast<Critter>()}) {
            holder_cr->SetItem(item);
        }
        else {
            auto container {stored.Holder.dyn_cast<Item>()};
            FO_VERIFY_AND_THROW(container, "Stored item has no holder", item->GetId());
            container->SetItemToContainer(item);
        }
    }
}

// Scripts migrate, drop or refuse each critter before it stands on its map, when the rest of the location is in place
auto EntityManager::PlaceStoredCritters(StoredPart& part) -> bool
{
    FO_TRACE_ZONE(Entity);

    bool accepted {true};

    for (auto& stored : part.Entities) {
        auto cr {stored.Entity.dyn_cast<Critter>()};

        if (!cr || cr->IsDestroyed()) {
            continue;
        }

        try {
            accepted = PlaceStoredCritter(cr);
        }
        catch (const std::exception& ex) {
            logging::write(logging::type::warning, "Failed to place critter {} {}", cr->GetProtoId(), cr->GetId());
            exceptions::report_and_continue(ex);
            accepted = false;
        }

        if (!accepted) {
            break;
        }
    }

    if (accepted) {
        return true;
    }

    vector<refcount_ptr<ServerEntity>> entities {};
    AddEntityTree(part.Entities.front().Entity, entities);

    for (auto& stored : part.Entities) {
        if (auto cr {stored.Entity.dyn_cast<Critter>()}; cr && !cr->IsDestroyed() && !cr->GetParentRaw()) {
            AddEntityTree(cr, entities);
        }
    }

    ForgetEntities(entities);
    return false;
}

auto EntityManager::PlaceStoredCritter(ptr<Critter> cr) -> bool
{
    auto map {require_refcount_ptr(cr->GetPendingMap().try_hold_ref())};

    if (!PreLoadCritter(cr)) {
        return false;
    }
    if (cr->IsDestroyed()) {
        return true;
    }

    // The record names the map already, and what scripts have made of the position still has to fit it
    ident_t map_id {map->GetId()};
    cr->GetPropertiesForEdit()->SetRawData(cr->GetPropertyMapId(), object_to_bytes(map_id));

    if (auto hex {cr->GetHex()}; !map->GetSize().is_valid_pos(hex)) {
        cr->SetHex(map->GetSize().clamp_pos(hex));
    }

    map->AddCritter(cr);
    cr->SetPendingMap(nullptr);
    return true;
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

    // Every change of the player is queued by now. Under the lock nobody sees a free claim and the old player together
    ReleasePart(player->GetId());
    UnregisterEntity(player);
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

    ReleasePart(loc->GetId());
    UnregisterEntity(loc);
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
    UnregisterEntity(map);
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

void EntityManager::UnregisterCritter(ptr<Critter> cr)
{
    FO_TRACE_ZONE(Entity);

    scoped_lock lock {_registryLock};

    auto it {_allCritters.find(cr->GetId())};
    FO_STRONG_ASSERT(it != _allCritters.end(), "Lookup failed in all critters");
    _allCritters.erase(it);

    // Under the lock nobody sees a free claim and the critter together
    if (cr->HasOwnClaim()) {
        ReleasePart(cr->GetId());
    }

    UnregisterEntity(cr);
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

void EntityManager::UnregisterItem(ptr<Item> item)
{
    FO_TRACE_ZONE(Entity);

    scoped_lock lock {_registryLock};

    auto it {_allItems.find(item->GetId())};
    FO_STRONG_ASSERT(it != _allItems.end(), "Lookup failed in all items");
    _allItems.erase(it);
    UnregisterEntity(item);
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

void EntityManager::UnregisterCustomEntity(ptr<CustomEntity> custom_entity)
{
    FO_TRACE_ZONE(Entity);

    scoped_lock lock {_registryLock};

    auto& custom_entities {_allCustomEntities[custom_entity->GetTypeName()]};
    auto it {custom_entities.find(custom_entity->GetId())};
    FO_STRONG_ASSERT(it != custom_entities.end(), "Lookup failed in custom entities");
    custom_entities.erase(it);
    UnregisterEntity(custom_entity);
}

void EntityManager::MakePersistent(ptr<ServerEntity> entity, bool persistent, bool explicitly_requested)
{
    FO_TRACE_ZONE(Entity);

    ValidateEntityAccess(entity);
    FO_VERIFY_AND_THROW(entity->GetId(), "Entity has no assigned id");

    if (auto player {entity.dyn_cast<Player>()}) {
        throw EntityManagerException("Can't change persistence of player", player->GetId());
    }

    // The holder's restore index changes together with the persistence, so its cover is proved before any mutation
    ValidateEntityAccess(GetRestoreIndexHolder(entity));
    auto entity_holder {entity.hold_ref()};

    if (!persistent && IsBeingLoaded(entity)) {
        throw EntityManagerException("Entity can't become temporary while its location is being loaded", entity->GetTypeName(), entity->GetId());
    }

    // A refused claim leaves everything as it was
    if (persistent) {
        unordered_set<ptr<ServerEntity>> promoted {};
        ClaimStoredBefore(entity, promoted);
    }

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
        ForEachChildEntity(entity, false, validate_tree);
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

// A listing goes before its record, so an interruption leaves an unreferenced record rather than a reference to a
// missing one. A dying entity therefore loses both before its content is destroyed
void EntityManager::DeleteEntityRecord(ptr<ServerEntity> entity)
{
    FO_TRACE_ZONE(Entity);

    ValidateEntityAccess(entity);

    if (!entity->IsPersistent()) {
        return;
    }

    UpdateHolderRestoreIndex(entity, false);
    _engine->DbStorage.Delete(entity->GetTypeNamePlural(), entity->GetId());
    entity->SetPersistent(false);
}

// Critters that had a record and get one of their own again. The storage may still have an old claim of them, so the new one is a
// request that can be refused, while every other part is new
void EntityManager::ClaimStoredBefore(ptr<ServerEntity> entity, unordered_set<ptr<ServerEntity>>& promoted)
{
    ValidateEntityAccess(entity);

    if (IsBeingDestroyed(entity)) {
        return;
    }

    if (auto cr {entity.dyn_cast<Critter>()}) {
        if (!cr->IsPersistent() && cr->IsStoredInLocation() && IsPartRoot(cr, promoted)) {
            ClaimSeparateCritter(cr);
        }
    }
    else if (entity.dyn_cast<Location>() || entity.dyn_cast<Map>()) {
        promoted.emplace(entity);
        ForEachChildEntity(entity, false, [this, &promoted](ptr<ServerEntity> child) { ClaimStoredBefore(child, promoted); });
    }
}

void EntityManager::MakePersistentRecursive(ptr<ServerEntity> entity, unordered_set<ptr<ServerEntity>>& processed)
{
    if (processed.contains(entity)) {
        return;
    }

    processed.emplace(entity);

    ValidateEntityAccess(entity);

    if (IsBeingDestroyed(entity)) {
        return;
    }

    // The owner of a part is known before anything of it can be found
    if (!entity->IsPersistent() && IsPartRoot(entity, processed)) {
        auto cr {entity.dyn_cast<Critter>()};

        if (cr && cr->IsStoredInLocation()) {
            // Claimed already, unless a handler of the persistence change has brought it here
            ClaimSeparateCritter(cr);
        }
        else {
            _engine->Node.RegisterPart(entity->GetId());

            if (cr) {
                cr->SetOwnClaim();
            }
        }
    }

    // Children get their records before the holder that lists them, and a record exists before its listing,
    // so an interrupted promotion leaves unreferenced records rather than references to missing ones
    ForEachChildEntity(entity, false, [this, &processed](ptr<ServerEntity> child) { MakePersistentRecursive(child, processed); });

    if (!entity->IsPersistent()) {
        if (auto cr {entity.dyn_cast<Critter>()}) {
            cr->SetStoredInLocation(!IsPartRoot(entity, processed));
        }

        _engine->DbStorage.Insert(entity->GetTypeNamePlural(), entity->GetId(), StoreEntityDoc(entity));
        entity->SetPersistent(true);
        UpdateHolderRestoreIndex(entity, true);
    }

    // Critters with records of their own join the location only now, when nothing is missing any more for its return
    if (auto loc {entity.dyn_cast<Location>()}) {
        for (ptr<Map> map : loc->GetMaps()) {
            SaveContentPlacement(map);
        }
    }
    else if (auto map {entity.dyn_cast<Map>()}) {
        SaveContentPlacement(map);
    }
}

// The load can still be refused, and the records have to bring back the same location then
auto EntityManager::IsBeingLoaded(ptr<ServerEntity> entity) -> bool
{
    auto cr {entity.dyn_cast<Critter>()};

    if (cr && cr->GetPendingMap()) {
        return true;
    }

    auto cr_map {cr ? cr->GetParent<Map>() : refcount_nptr<Map> {}};
    nptr<Map> map {cr_map ? cr_map : entity.dyn_cast<Map>()};
    nptr<Location> loc {entity.dyn_cast<Location>()};

    if (map) {
        loc = map->GetLocation();
    }

    return loc && loc->IsBeingLoaded();
}

// A destruction takes the record away, while an entity that is only being unloaded keeps it
auto EntityManager::IsBeingDestroyed(ptr<const ServerEntity> entity) noexcept -> bool
{
    return entity->IsDestroying() && !entity->IsUnloading();
}

// A location with its content, or a critter that comes back without one. One node owns it as a whole
auto EntityManager::IsPartRoot(ptr<ServerEntity> entity, const unordered_set<ptr<ServerEntity>>& promoted) -> bool
{
    if (entity.dyn_cast<Location>()) {
        return true;
    }
    if (!entity.dyn_cast<Critter>()) {
        return false;
    }

    auto map {GetRestoreIndexHolder(entity).dyn_cast<Map>()};

    if (!map || !map->GetLocation()) {
        return true;
    }

    auto is_stored {[&promoted](ptr<ServerEntity> holder) { return holder->IsPersistent() || promoted.contains(holder); }};
    return !is_stored(map) || !is_stored(map->GetLocation());
}

// A map comes back with its location or not at all
auto EntityManager::IsStoredMap(ptr<Map> map) -> bool
{
    auto loc {map->GetLocation()};
    return map->IsPersistent() && loc && loc->IsPersistent();
}

void EntityManager::SaveContentPlacement(ptr<Map> map)
{
    if (!IsStoredMap(map)) {
        return;
    }

    for (ptr<Critter> cr : map->GetCritters()) {
        if (cr->IsPersistent() && !cr->GetControlledByPlayer()) {
            SaveCritterPlacement(cr, map);
        }
    }
}

void EntityManager::MakeNonPersistentRecursive(ptr<ServerEntity> entity, unordered_set<ptr<ServerEntity>>& processed)
{
    if (processed.contains(entity)) {
        return;
    }

    processed.emplace(entity);

    // A holder loses its record before its children lose theirs
    DeleteEntityRecord(entity);

    ForEachChildEntity(entity, false, [this, &processed](ptr<ServerEntity> child) {
        // The critter of a player only visits the map, and its record belongs to nobody but itself
        if (auto cr {child.dyn_cast<Critter>()}; cr && cr->GetControlledByPlayer() && cr->IsExplicitlyPersistent()) {
            return;
        }

        MakeNonPersistentRecursive(child, processed);
    });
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

    if (auto custom_entity {entity.dyn_cast<CustomEntity>()}) {
        auto holder_prop {_engine->GetEntityHolderIdsProp(holder, custom_entity->GetCustomHolderEntry())};
        auto holder_props {holder->GetPropertiesForEdit()};
        auto inner_entity_ids {holder_props->GetValueFast<vector<ident_t>>(holder_prop)};
        update_ids(inner_entity_ids);
        holder_props->SetValue(holder_prop, inner_entity_ids);
    }
    else if (entity.dyn_cast<Item>()) {
        if (auto holder_map {holder.dyn_cast<Map>()}) {
            auto item_ids {holder_map->GetItemIds()};
            update_ids(item_ids);
            holder_map->SetItemIds(item_ids);
        }
        else if (auto holder_cr {holder.dyn_cast<Critter>()}) {
            auto item_ids {holder_cr->GetItemIds()};
            update_ids(item_ids);
            holder_cr->SetItemIds(item_ids);
        }
        else if (auto container {holder.dyn_cast<Item>()}) {
            auto inner_item_ids {container->GetInnerItemIds()};
            update_ids(inner_item_ids);
            container->SetInnerItemIds(inner_item_ids);
        }
    }
    else if (entity.dyn_cast<Critter>()) {
        if (auto holder_map {holder.dyn_cast<Map>()}) {
            auto cr_ids {holder_map->GetCritterIds()};
            update_ids(cr_ids);
            holder_map->SetCritterIds(cr_ids);
        }
    }
    else if (entity.dyn_cast<Map>()) {
        if (auto holder_loc {holder.dyn_cast<Location>()}) {
            auto map_ids {holder_loc->GetMapIds()};
            update_ids(map_ids);
            holder_loc->SetMapIds(map_ids);
        }
    }
}

auto EntityManager::IsContentList(ptr<const ServerEntity> entity, ptr<const Property> prop) const -> bool
{
    if (auto loc {entity.dyn_cast<const Location>()}; loc && prop == loc->GetPropertyMapIds()) {
        return true;
    }
    if (auto map {entity.dyn_cast<const Map>()}; map && (prop == map->GetPropertyCritterIds() || prop == map->GetPropertyItemIds())) {
        return true;
    }
    if (auto cr {entity.dyn_cast<const Critter>()}; cr && prop == cr->GetPropertyItemIds()) {
        return true;
    }
    if (auto item {entity.dyn_cast<const Item>()}; item && prop == item->GetPropertyInnerItemIds()) {
        return true;
    }

    return std::ranges::any_of(_engine->GetEntityType(entity->GetTypeName()).HolderEntries, [&](const auto& entry) { return prop == _engine->GetEntityHolderIdsProp(entity, entry.first); });
}

// The holder whose stored ID list restores the entity; locations, off-map and player-controlled critters have none. A
// critter that waits for its place on a map is listed there already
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

    if (auto cr {entity.dyn_cast<Critter>()}) {
        if (cr->GetControlledByPlayer()) {
            return nullptr;
        }
        if (auto pending_map {cr->GetPendingMap()}) {
            return pending_map.try_hold_ref();
        }
    }

    return entity->GetParent();
}

void EntityManager::ForEachChildEntity(ptr<ServerEntity> entity, bool with_temporary_entries, const function<void(ptr<ServerEntity> child)>& callback) const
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

            if (!with_temporary_entries && !entity_type.HolderEntries.at(entry).Persistent) {
                continue;
            }

            for (auto& inner_entity : inner_entities) {
                auto server_entity {require_refcount_ptr(inner_entity.dyn_cast<ServerEntity>())};
                callback(server_entity);
            }
        }
    }
}

// Holders come before their content
void EntityManager::AddEntityTree(ptr<ServerEntity> root, vector<refcount_ptr<ServerEntity>>& entities) const
{
    size_t next {entities.size()};
    entities.emplace_back(root.hold_ref());

    for (; next < entities.size(); next++) {
        ptr<ServerEntity> entity {entities[next]};
        ForEachChildEntity(entity, true, [&entities](ptr<ServerEntity> child) { entities.emplace_back(child.hold_ref()); });
    }
}

void EntityManager::ForgetEntity(ptr<ServerEntity> entity)
{
    ForgetEntities(GetEntityTree(entity));
}

// Holders are expected before their content, and nobody but the engine may still hold the first of them
void EntityManager::ForgetEntities(vector<refcount_ptr<ServerEntity>> entities)
{
    FO_TRACE_ZONE(Entity);

    // The content stays covered while the links that cover it fall away
    ScopedSyncContext teardown_sync {};

    for (auto& entity : entities) {
        EnsureEntitySynced(entity);
    }

    for (auto& entity : entities) {
        if (!IsBeingDestroyed(entity)) {
            entity->MarkAsDestroying();
        }

        _engine->TimeEventMngr.CancelAllForEntity(entity);
        entity->ClearInnerEntities();

        if (auto loc {entity.dyn_cast<Location>()}) {
            // The records stay in the database. Once a critter of the location is away, a job that asks for it has to look at the
            // list of its map
            if (loc->IsPersistent() && !_engine->Node.IsNetwork()) {
                scoped_lock lock {_registryLock};

                _unloadedLocations.emplace(loc->GetId());
            }

            loc->ClearAllAssociations();
        }
        else if (auto map {entity.dyn_cast<Map>()}; map) {
            map->ClearAllAssociations();
        }
        else if (auto cr {entity.dyn_cast<Critter>()}; cr) {
            _engine->CancelCritterMovementJob(cr);
            cr->ClearAllAssociations();
        }
        else if (auto item {entity.dyn_cast<Item>()}; item) {
            item->ClearAllAssociations();
        }
        else if (auto custom_entity {entity.dyn_cast<CustomEntity>()}; custom_entity && !custom_entity->GetParentRaw()) {
            hstring entry {custom_entity->GetCustomHolderEntry()};
            auto held_entity {ptr<Entity> {entity}.hold_ref()};

            if (auto engine_entities {_engine->GetInnerEntities(entry)}; engine_entities && vec_exists(*engine_entities, held_entity)) {
                _engine->RemoveInnerEntity(entry, custom_entity);
            }
        }
    }

    for (auto& entity : entities | std::views::reverse) {
        entity->SetParent(nullptr);
        entity->MarkAsDestroyed();

        if (auto loc {entity.dyn_cast<Location>()}) {
            UnregisterLocation(loc);
        }
        else if (auto map {entity.dyn_cast<Map>()}; map) {
            UnregisterMap(map);
        }
        else if (auto cr {entity.dyn_cast<Critter>()}; cr) {
            UnregisterCritter(cr);
        }
        else if (auto item {entity.dyn_cast<Item>()}; item) {
            UnregisterItem(item);
        }
        else if (auto custom_entity {entity.dyn_cast<CustomEntity>()}; custom_entity) {
            UnregisterCustomEntity(custom_entity);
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

        if (auto cr {entity.dyn_cast<Critter>()}) {
            doc.Emplace(string {IN_LOCATION_DOCUMENT_KEY}, cr->IsStoredInLocation());
        }

        return doc;
    }
    else {
        auto doc {PropertiesSerializer::SaveToDocument(entity->GetProperties(), nullptr, _engine->Hashes, *_engine)};
        return doc;
    }
}

// A new block of ids takes the engine lock, which ranks above the registry because `Game.Lock()` holders look entities up,
// so a fresh id is reserved before the caller takes the registry
auto EntityManager::ReserveRegistrationId(ptr<const ServerEntity> entity) -> ident_t
{
    return entity->GetId() ? ident_t {} : _engine->EntityIds.TakeId();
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

        _engine->EntityIds.SkipId(entity->GetId());
    }

    const auto [it, inserted] {_allEntities.emplace(entity->GetId(), entity.hold_ref())};
    FO_VERIFY_AND_THROW(inserted, "Entity id is already registered in the global entity registry", entity->GetTypeName(), entity->GetId());
}

void EntityManager::UnregisterEntity(ptr<ServerEntity> entity)
{
    // Caller must hold _registryLock (unique) for the erase portion
    ident_t entity_id {entity->GetId()};
    FO_VERIFY_AND_THROW(entity_id, "Missing required entity id");

    auto it {_allEntities.find(entity_id)};
    FO_STRONG_ASSERT(it != _allEntities.end(), "Lookup failed in all entities");
    _allEntities.erase(it); // This may be the last ptr to the entity, so it may be destroyed here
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

    // The holder refuses the entity in the end, and by then the entity would be registered
    FO_VERIFY_AND_THROW(!holder->IsDestroying(), "Cannot add an inner entity to an object that is being destroyed", holder->GetTypeName(), holder->GetId(), entry);
    FO_VERIFY_AND_THROW(_engine->GetEntityType(holder->GetTypeName()).HolderEntries.count(entry), "Holder entity type has no custom inner entry with the requested name", holder->GetTypeName(), holder->GetId(), entry);
    _engine->ValidateHolderEntryAvailable(holder, entry);
    hstring type_name {_engine->GetEntityType(holder->GetTypeName()).HolderEntries.at(entry).TargetType};

    auto entity {ConstructCustomEntity(type_name, ident_t {}, pid)};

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

    refcount_ptr<CustomEntity> entity {ConstructCustomEntity(type_name, ident_t {}, pid)};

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

auto EntityManager::ConstructCustomEntity(hstring type_name, ident_t id, hstring pid) -> refcount_ptr<CustomEntity>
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
            return safe_alloc::make_refcounted<CustomEntityWithProto>(_engine, id, registrar, proto);
        }

        return safe_alloc::make_refcounted<CustomEntity>(_engine, id, registrar, nullptr);
    }()};

    return entity;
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
    DeleteEntityRecord(entity);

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
    holder->RemoveInnerEntity(entry, entity);

    // A persistent entry lists only entities with records of their own, and this one has lost its record above
    if (!_engine->GetEntityType(holder->GetTypeName()).HolderEntries.at(entry).Persistent) {
        auto holder_prop {_engine->GetEntityHolderIdsProp(holder, entry)};
        auto holder_props {holder->GetPropertiesForEdit()};
        auto inner_entity_ids {holder_props->GetValueFast<vector<ident_t>>(holder_prop)};
        vec_remove_unique_value(inner_entity_ids, entity->GetId());
        holder_props->SetValue(holder_prop, inner_entity_ids);
    }

    _engine->TimeEventMngr.CancelAllForEntity(entity);
    entity->SetParent(nullptr);
    entity->MarkAsDestroyed();
    UnregisterCustomEntity(entity);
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
