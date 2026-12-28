// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Location.h"

#include "Critter.h"
#include "Map.h"
#include "Server.h"

FO_BEGIN_NAMESPACE

Location::Location(ptr<ServerEngine> engine, ident_t id, ptr<const ProtoLocation> proto, nptr<const Properties> props) noexcept :
    ServerEntity(engine, id, engine->GetPropertyRegistrar(ENTITY_TYPE_NAME), props ? props : nptr<const Properties> {proto->GetProperties()}, proto->GetProperties()),
    EntityWithProto(proto),
    LocationProperties(*GetInitRef())
{
    FO_VALIDATE_ENTITY(NONE);
    SetEntityLock(&_ownedLock);
}

Location::~Location()
{
    FO_VALIDATE_ENTITY(NONE);

    FO_VERIFY_AND_CONTINUE(_locMaps.empty(), "Server location has maps during destruction", GetId(), _locMaps.size());
}

void Location::ClearAllAssociations() noexcept
{
    FO_VALIDATE_ENTITY(NONE);

    _locMaps.clear();
}

auto Location::GetRawMaps() noexcept -> vector<refcount_ptr<Map>>&
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _locMaps;
}

auto Location::GetName() const noexcept -> string_view
{
    FO_VALIDATE_ENTITY(NONE);
    return _proto->GetName();
}

auto Location::GetProtoLoc() const noexcept -> ptr<const ProtoLocation>
{
    FO_VALIDATE_ENTITY(NONE);
    return _proto.dyn_cast<ProtoLocation>();
}

auto Location::GetMaps() const -> vector<ptr<const Map>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    vector<ptr<const Map>> result {};
    result.reserve(_locMaps.size());

    for (const auto& map : _locMaps) {
        result.emplace_back(map);
    }

    return result;
}

auto Location::GetMaps() -> vector<ptr<Map>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    vector<ptr<Map>> result {};
    result.reserve(_locMaps.size());

    for (auto& map : _locMaps) {
        result.emplace_back(map);
    }

    return result;
}

auto Location::GetMapsCount() const -> size_t
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _locMaps.size();
}

auto Location::HasMaps() const -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return !_locMaps.empty();
}

auto Location::GetMapByIndex(int32_t index) noexcept -> nptr<Map>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    if (index < 0 || index >= numeric_cast<int32_t>(_locMaps.size())) {
        return nullptr;
    }

    return _locMaps[numeric_cast<size_t>(index)];
}

auto Location::GetMapByPid(hstring map_pid) noexcept -> nptr<Map>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    for (auto& map : _locMaps) {
        if (map->GetProtoId() == map_pid) {
            return map;
        }
    }

    return nullptr;
}

auto Location::GetMapIndex(hstring map_pid) const -> size_t
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    size_t index {0};

    for (const auto& map : _locMaps) {
        if (map->GetProtoId() == map_pid) {
            return index;
        }

        index++;
    }

    throw GenericException("Map not found", map_pid);
}

auto Location::IsBeingLoaded() const noexcept -> bool
{
    // NOT LOCKED: a transfer covers only the maps, and the mark changes only while nobody else can cover them
    FO_VALIDATE_ENTITY(NONE);
    return _beingLoaded;
}

void Location::SetBeingLoaded(bool being_loaded) noexcept
{
    FO_VALIDATE_ENTITY(LOCKED);
    _beingLoaded = being_loaded;
}

void Location::RestoreMap(ptr<Map> map)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Cannot add a map to an already destroyed location", GetId());
    FO_VERIFY_AND_THROW(!IsDestroying(), "Cannot add a map to a location that is being destroyed", GetId());
    FO_VERIFY_AND_THROW(!map->IsDestroyed(), "Cannot add an already destroyed map to a location", map->GetId());
    FO_VERIFY_AND_THROW(!map->IsDestroying(), "Cannot add a map that is being destroyed to a location", map->GetId());

    size_t maps_count {_locMaps.size()};
    vec_add_unique_value(_locMaps, map.hold_ref());
    FO_VERIFY_AND_THROW(_locMaps.size() == maps_count + 1, "Restored map was not added to the location map list");
    map->SetLocation(this);
}

void Location::AddMap(ptr<Map> map)
{
    vec_add_unique_value(_locMaps, map.hold_ref());

    map->SetLocId(GetId());
    map->SetLocMapIndex(numeric_cast<int32_t>(_locMaps.size()) - 1);
    map->SetLocation(this);

    // The restore index lists maps that have their own records; promotion lists a temporary one
    if (map->IsPersistent()) {
        auto map_ids {GetMapIds()};
        vec_add_unique_value(map_ids, map->GetId());
        SetMapIds(map_ids);
    }

    if (IsPersistent()) {
        _engine->EntityMngr.MakePersistent(map, true);
    }
}

void Location::RemoveMap(ptr<Map> map)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    vec_remove_unique_value(_locMaps, map.hold_ref());

    if (map->IsPersistent()) {
        auto map_ids {GetMapIds()};
        vec_remove_unique_value(map_ids, map->GetId());
        SetMapIds(map_ids);
    }

    map->SetLocId({});
    map->SetLocMapIndex({});
    map->SetLocation(nullptr);

    for (size_t index {0}; index < _locMaps.size(); index++) {
        _locMaps[index]->SetLocMapIndex(numeric_cast<int32_t>(index));
    }

    // Currently all maps are destroyed on this stage but in future maps can be reused or
    // moved to another location, so keep the persistence flag in sync with the location
    if (map->IsPersistent() && !map->IsExplicitlyPersistent() && !map->IsDestroying() && !map->IsDestroyed()) {
        _engine->EntityMngr.MakePersistent(map, false);
    }
}

FO_END_NAMESPACE
