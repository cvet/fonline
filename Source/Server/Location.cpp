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
    SetEntityLock(&_ownedLock);
}

Location::~Location()
{
    FO_VERIFY_AND_CONTINUE(_locMaps.empty(), "Server location has maps during destruction", GetId(), _locMaps.size());
}

void Location::ClearAllAssociations() noexcept
{
    _locMaps.clear();
}

auto Location::GetRawMaps() noexcept -> vector<refcount_ptr<Map>>&
{
    return _locMaps;
}

auto Location::GetName() const noexcept -> string_view
{
    return _proto->GetName();
}

auto Location::GetProtoLoc() const noexcept -> ptr<const ProtoLocation>
{
    return _proto.dyn_cast<ProtoLocation>();
}

auto Location::GetMaps() const -> vector<ptr<const Map>>
{
    vector<ptr<const Map>> result {};
    result.reserve(_locMaps.size());

    for (const auto& map : _locMaps) {
        result.emplace_back(map);
    }

    return result;
}

auto Location::GetMaps() -> vector<ptr<Map>>
{
    vector<ptr<Map>> result {};
    result.reserve(_locMaps.size());

    for (auto& map : _locMaps) {
        result.emplace_back(map);
    }

    return result;
}

auto Location::GetMapsCount() const -> size_t
{
    return _locMaps.size();
}

auto Location::HasMaps() const -> bool
{
    return !_locMaps.empty();
}

auto Location::GetMapByIndex(int32_t index) noexcept -> nptr<Map>
{
    if (index < 0 || index >= numeric_cast<int32_t>(_locMaps.size())) {
        return nullptr;
    }

    return _locMaps[numeric_cast<size_t>(index)];
}

auto Location::GetMapByPid(hstring map_pid) noexcept -> nptr<Map>
{
    for (auto& map : _locMaps) {
        if (map->GetProtoId() == map_pid) {
            return map;
        }
    }

    return nullptr;
}

auto Location::GetMapIndex(hstring map_pid) const -> size_t
{
    size_t index {0};

    for (const auto& map : _locMaps) {
        if (map->GetProtoId() == map_pid) {
            return index;
        }

        index++;
    }

    throw GenericException("Map not found", map_pid);
}

void Location::RestoreMap(ptr<Map> map)
{
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Cannot add a map to an already destroyed location", GetId());
    FO_VERIFY_AND_THROW(!IsDestroying(), "Cannot add a map to a location that is being destroyed", GetId());
    FO_VERIFY_AND_THROW(!map->IsDestroyed(), "Cannot add an already destroyed map to a location", map->GetId());
    FO_VERIFY_AND_THROW(!map->IsDestroying(), "Cannot add a map that is being destroyed to a location", map->GetId());

    // Handlers have run since the map was created, so only a check tells that it has no location yet
    FO_VERIFY_AND_THROW(!map->GetLocation(), "Restored map already belongs to a location", map->GetId(), GetId());

    map->SetLocation(this);

    size_t maps_count {_locMaps.size()};
    vec_add_unique_value(_locMaps, map.hold_ref());
    FO_VERIFY_AND_THROW(_locMaps.size() == maps_count + 1, "Restored map was not added to the location map list");
}

void Location::AddMap(ptr<Map> map)
{
    map->SetLocation(this);
    vec_add_unique_value(_locMaps, map.hold_ref());

    // The restore index lists maps that have their own records; promotion lists a temporary one
    if (map->IsPersistent()) {
        auto map_ids {GetMapIds()};
        vec_add_unique_value(map_ids, map->GetId());
        SetMapIds(map_ids);
    }

    map->SetLocId(GetId());
    map->SetLocMapIndex(numeric_cast<int32_t>(_locMaps.size()) - 1);

    if (IsPersistent()) {
        _engine->EntityMngr.MakePersistent(map, true);
    }
}

void Location::RemoveMap(ptr<Map> map)
{
    vec_remove_unique_value(_locMaps, map.hold_ref());
    map->LeaveLocation();

    if (map->IsPersistent()) {
        auto map_ids {GetMapIds()};
        vec_remove_unique_value(map_ids, map->GetId());
        SetMapIds(map_ids);
    }

    map->SetLocId({});
    map->SetLocMapIndex({});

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
