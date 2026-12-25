// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Map.h"

#include "Critter.h"
#include "CritterManager.h"
#include "Item.h"
#include "ItemFootprint.h"
#include "Location.h"
#include "PathFinding.h"
#include "Player.h"
#include "Server.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

Map::Map(ptr<ServerEngine> engine, ident_t id, ptr<const ProtoMap> proto, nptr<Location> location, ptr<StaticMap> static_map, nptr<const Properties> props) :
    ServerEntity(engine, id, engine->GetPropertyRegistrar(ENTITY_TYPE_NAME), props ? props : nptr<const Properties> {proto->GetProperties()}, proto->GetProperties()),
    EntityWithProto(proto),
    MapProperties(*GetInitRef()),
    _protoMap {proto},
    _staticMap {static_map},
    _mapSize {GetSize()},
    _hexField {CreateHexField(engine->Settings->Server.MapInstanceGridType)},
    _mapLocation {location}
{
    FO_VALIDATE_ENTITY(NONE);

    SetEntityLock(&_ownedLock);
}

Map::~Map()
{
    FO_VALIDATE_ENTITY(NONE);

    FO_VERIFY_AND_CONTINUE(_spectatorPlayers.empty(), "Server map has spectator players during destruction", GetId(), _spectatorPlayers.size());
    FO_VERIFY_AND_CONTINUE(_critters.empty(), "Server map has critters during destruction", GetId(), _critters.size());
    FO_VERIFY_AND_CONTINUE(_crittersMap.empty(), "Server map has critter map entries during destruction", GetId(), _crittersMap.size());
    FO_VERIFY_AND_CONTINUE(_playerCritters.empty(), "Server map has player critters during destruction", GetId(), _playerCritters.size());
    FO_VERIFY_AND_CONTINUE(_nonPlayerCritters.empty(), "Server map has non-player critters during destruction", GetId(), _nonPlayerCritters.size());
    FO_VERIFY_AND_CONTINUE(_items.empty(), "Server map has items during destruction", GetId(), _items.size());
    FO_VERIFY_AND_CONTINUE(_itemsMap.empty(), "Server map has item map entries during destruction", GetId(), _itemsMap.size());
}

void Map::ClearAllAssociations() noexcept
{
    FO_VALIDATE_ENTITY(NONE);

    {
        scoped_lock locker {_spectatorLock};

        _spectatorPlayers.clear();
        _spectatorAreas.clear();
    }

    _critters.clear();
    _crittersMap.clear();
    _playerCritters.clear();
    _nonPlayerCritters.clear();
    _items.clear();
    _itemsMap.clear();
}

auto Map::CreateHexField(string_view grid_type) -> unique_ptr<TwoDimensionalGrid<Field, mpos, msize>>
{
    if (grid_type == "Static") {
        return safe_alloc::make_unique<StaticTwoDimensionalGrid<Field, mpos, msize>>(_mapSize);
    }
    if (grid_type == "Chunked") {
        return safe_alloc::make_unique<ChunkedTwoDimensionalGrid<Field, mpos, msize, GameSettings::SERVER_MAP_CHUNK_SIDE>>(_mapSize);
    }
    if (grid_type == "Dynamic") {
        return safe_alloc::make_unique<DynamicTwoDimensionalGrid<Field, mpos, msize>>(_mapSize);
    }

    throw SettingsException("Unknown server map grid type; expected Static, Chunked or Dynamic", SettingNames::Server_MapInstanceGridType, grid_type);
}

auto Map::GetName() const noexcept -> string_view
{
    FO_VALIDATE_ENTITY(NONE);
    return _protoMap->GetName();
}

auto Map::GetStaticMap() const noexcept -> ptr<const StaticMap>
{
    FO_VALIDATE_ENTITY(NONE);
    return _staticMap;
}

auto Map::GetProtoMap() const noexcept -> ptr<const ProtoMap>
{
    FO_VALIDATE_ENTITY(NONE);
    return _protoMap;
}

auto Map::GetLocation() noexcept -> nptr<Location>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _mapLocation;
}

auto Map::GetLocation() const noexcept -> nptr<const Location>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _mapLocation;
}

auto Map::HasItems() const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return !_items.empty();
}

auto Map::GetItems() noexcept -> span<ptr<Item>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _items;
}

auto Map::GetItems() const noexcept -> const_span<ptr<Item>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _items;
}

auto Map::HasCritters() const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return !_critters.empty();
}

auto Map::GetCritters() noexcept -> span<ptr<Critter>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _critters;
}

auto Map::GetCritters() const noexcept -> const_span<ptr<Critter>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _critters;
}

auto Map::GetCritters(CritterFindType find_type) -> vector<ptr<Critter>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    span<ptr<Critter>> source {_critters};

    if (find_type == CritterFindType::Players) {
        source = _playerCritters;
    }
    else if (find_type == CritterFindType::NonPlayers) {
        source = _nonPlayerCritters;
    }

    vector<ptr<Critter>> critters {};
    critters.reserve(source.size());

    for (ptr<Critter> cr : source) {
        if (cr->CheckFind(find_type)) {
            critters.emplace_back(cr);
        }
    }

    return critters;
}

auto Map::GetPlayerCritters() noexcept -> span<ptr<Critter>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _playerCritters;
}

auto Map::GetPlayerCritters() const noexcept -> const_span<ptr<Critter>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _playerCritters;
}

auto Map::GetNonPlayerCritters() noexcept -> span<ptr<Critter>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _nonPlayerCritters;
}

auto Map::GetNonPlayerCritters() const noexcept -> const_span<ptr<Critter>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _nonPlayerCritters;
}

bool Map::HasSpectatorPlayers() const noexcept FO_TSA_NO_ANALYSIS
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return !_spectatorPlayers.empty();
}

span<ptr<Player>> Map::GetSpectatorPlayers() noexcept FO_TSA_NO_ANALYSIS
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _spectatorPlayers;
}

const_span<ptr<Player>> Map::GetSpectatorPlayers() const noexcept FO_TSA_NO_ANALYSIS
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _spectatorPlayers;
}

auto Map::GetStaticItems() const noexcept -> const_span<ptr<StaticItem>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    bool has_runtime {_runtimeStatics && !_runtimeStatics->GetStaticItems().empty()};

    if (_removedStaticItems.empty()) {
        if (!has_runtime) {
            return _staticMap->GetStaticItems();
        }
        if (_staticMap->GetStaticItems().empty()) {
            return _runtimeStatics->GetStaticItems();
        }
    }

    return _visibleStaticItems;
}

void Map::AddSpectatorPlayer(ptr<Player> player)
{
    FO_VALIDATE_ENTITY(NOT_DESTROYED, NOT_DESTROYING);

    scoped_lock lock {_spectatorLock};

    vec_add_unique_value(_spectatorPlayers, player);
}

void Map::RemoveSpectatorPlayer(ptr<Player> player)
{
    FO_VALIDATE_ENTITY(NOT_DESTROYED);

    scoped_lock lock {_spectatorLock};

    vec_remove_unique_value(_spectatorPlayers, player);
    _spectatorAreas.erase(player->GetId());
}

void Map::SetSpectatorArea(ptr<Player> player, mpos hex, int32_t radius, nptr<Entity> context)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

    auto area {safe_alloc::make_shared<SpectatorArea>()};
    area->Hex = hex;
    area->Radius = radius;
    area->Context = context.try_hold_ref();

    if (context) {
        context->ValidateAccess();
    }

    for (auto cr : copy_hold_ref(_critters)) {
        CritterVisibilityMode mode {GetSpectatorCritterVisibility(*area, cr)};

        if (mode != CritterVisibilityMode::None) {
            area->VisibleEntities.emplace(cr->GetId());
            area->CritterModes.emplace(cr->GetId(), mode);
        }
    }
    for (auto item : copy_hold_ref(_items)) {
        if (IsSpectatorItemVisible(*area, item)) {
            area->VisibleEntities.emplace(item->GetId());
        }
    }

    scoped_lock lock {_spectatorLock};

    _spectatorAreas.insert_or_assign(player->GetId(), std::move(area));
}

void Map::RefreshSpectatorVisibility(ptr<Player> player)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

    shared_ptr<SpectatorArea> area {};

    {
        shared_lock lock {_spectatorLock};

        auto it {_spectatorAreas.find(player->GetId())};
        FO_VERIFY_AND_THROW(it != _spectatorAreas.end(), "Map view subscription is missing", GetId(), player->GetId());
        area = it->second;
    }

    if (area->Context && !area->Context->IsDestroyed() && !area->Context->IsDestroying()) {
        area->Context->ValidateAccess();
    }

    RefreshSpectatorVisibility(player, area);
}

auto Map::GetSpectatorAreas() -> vector<pair<refcount_ptr<Player>, shared_ptr<SpectatorArea>>>
{
    shared_lock lock {_spectatorLock};

    vector<pair<refcount_ptr<Player>, shared_ptr<SpectatorArea>>> areas {};
    areas.reserve(_spectatorPlayers.size());

    for (auto player : _spectatorPlayers) {
        auto it {_spectatorAreas.find(player->GetId())};

        if (it != _spectatorAreas.end()) {
            areas.emplace_back(player.hold_ref(), it->second);
        }
    }

    return areas;
}

bool Map::IsSpectatorEntityVisible(ident_t player_id, ident_t entity_id)
{
    FO_VALIDATE_ENTITY(NONE);

    shared_lock lock {_spectatorLock};

    auto area {_spectatorAreas.find(player_id)};
    return area != _spectatorAreas.end() && (!area->second->Context || (!area->second->Context->IsDestroyed() && !area->second->Context->IsDestroying())) && area->second->VisibleEntities.contains(entity_id);
}

auto Map::GetSpectatorCritterVisibility(ident_t player_id, ident_t critter_id) -> CritterVisibilityMode
{
    FO_VALIDATE_ENTITY(NONE);

    shared_lock lock {_spectatorLock};

    auto area {_spectatorAreas.find(player_id)};

    if (area == _spectatorAreas.end() || (area->second->Context && (area->second->Context->IsDestroyed() || area->second->Context->IsDestroying()))) {
        return CritterVisibilityMode::None;
    }

    auto mode {area->second->CritterModes.find(critter_id)};
    return mode != area->second->CritterModes.end() ? mode->second : CritterVisibilityMode::None;
}

auto Map::GetSpectatorPlayersForSend(ident_t entity_id, mpos hex) -> vector<refcount_ptr<Player>>
{
    FO_VALIDATE_ENTITY(NONE);

    shared_lock lock {_spectatorLock};

    vector<refcount_ptr<Player>> recipients {};

    for (auto player : _spectatorPlayers) {
        auto area {_spectatorAreas.find(player->GetId())};

        if (area != _spectatorAreas.end() && (!area->second->Context || (!area->second->Context->IsDestroyed() && !area->second->Context->IsDestroying())) && area->second->VisibleEntities.contains(entity_id) && (area->second->Radius == 0 || GeometryHelper::GetDistance(area->second->Hex, hex) <= area->second->Radius)) {
            recipients.emplace_back(player.hold_ref());
        }
    }

    return recipients;
}

void Map::RefreshAreaSpectators(ptr<const Critter> cr, bool removed)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(cr);

    for (auto& [player, area] : GetSpectatorAreas()) {
        if (removed || HasSpectatorContextCover(*area)) {
            RefreshSpectatorCritter(player, area, cr, removed, true);
        }
        else {
            RefreshSpectatorCritter(player, area, cr, true, false);
            ScheduleSpectatorRefresh(player, area);
        }
    }
}

void Map::RefreshAreaSpectators(ptr<const Item> item, bool removed)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(item);

    for (auto& [player, area] : GetSpectatorAreas()) {
        if (removed || HasSpectatorContextCover(*area)) {
            RefreshSpectatorItem(player, area, item, removed);
        }
        else {
            RefreshSpectatorItem(player, area, item, true);
            ScheduleSpectatorRefresh(player, area);
        }
    }
}

auto Map::HasSpectatorContextCover(const SpectatorArea& area) const -> bool
{
    if (!area.Context || area.Context->IsDestroyed() || area.Context->IsDestroying()) {
        return true;
    }

    auto server_context {area.Context.dyn_cast<const ServerEntity>()};
    return !server_context || IsEntityAccessValid(server_context, false);
}

auto Map::GetSpectatorCritterVisibility(const SpectatorArea& area, ptr<const Critter> cr) const -> CritterVisibilityMode
{
    if (cr->IsDestroyed() || cr->IsDestroying() || (area.Context && (area.Context->IsDestroyed() || area.Context->IsDestroying())) || (area.Radius > 0 && GeometryHelper::GetDistance(area.Hex, cr->GetHex()) > area.Radius)) {
        return CritterVisibilityMode::None;
    }

    return _engine->Hooks.CheckViewMapCritterVisibility(this, area.Context, area.Hex, cr);
}

auto Map::IsSpectatorItemVisible(const SpectatorArea& area, ptr<const Item> item) const -> bool
{
    if (item->IsDestroyed() || item->IsDestroying() || (area.Context && (area.Context->IsDestroyed() || area.Context->IsDestroying())) || (area.Radius > 0 && GeometryHelper::GetDistance(area.Hex, item->GetHex()) > area.Radius)) {
        return false;
    }

    return _engine->Hooks.CheckViewMapItemVisibility(this, area.Context, area.Hex, item);
}

void Map::ScheduleSpectatorRefresh(ptr<Player> player, shared_ptr<SpectatorArea> area)
{
    {
        scoped_lock lock {_spectatorLock};

        auto current {_spectatorAreas.find(player->GetId())};

        if (current == _spectatorAreas.end() || current->second != area || area->RefreshPending) {
            return;
        }

        area->RefreshPending = true;
    }

    bool submitted {false};
    auto clear_pending_on_failure {scope_exit([&]() noexcept {
        if (!submitted) {
            scoped_lock lock {_spectatorLock};

            area->RefreshPending = false;
        }
    })};

    // A fresh dispatcher acquires the complete cover without releasing the mutating caller's locks
    _engine->ScheduleDelayedCallback(timespan::zero, [map = refcount_ptr<Map>::from_addref(this), recipient = player.hold_ref(), area]() mutable FO_DEFERRED {
        ScopedSyncContext sync {};
        vector<ptr<ServerEntity>> roots {map, recipient};

        if (auto context {area->Context.dyn_cast<ServerEntity>()}) {
            roots.emplace_back(context);
        }

        sync.GetContext().SyncEntities(roots);

        if (map->IsDestroyed() || map->IsDestroying() || recipient->IsDestroyed() || recipient->IsDestroying()) {
            return;
        }

        map->RefreshSpectatorVisibility(recipient, area);
    });

    submitted = true;
}

void Map::RefreshSpectatorVisibility(ptr<Player> player, shared_ptr<SpectatorArea> area)
{
    {
        scoped_lock lock {_spectatorLock};

        auto current {_spectatorAreas.find(player->GetId())};

        if (current == _spectatorAreas.end() || current->second != area) {
            return;
        }

        area->RefreshPending = true;
    }

    auto finish_refresh {scope_exit([&]() noexcept {
        scoped_lock lock {_spectatorLock};

        area->RefreshPending = false;
    })};

    for (auto cr : copy_hold_ref(_critters)) {
        RefreshSpectatorCritter(player, area, cr, false, false);
    }
    for (auto item : copy_hold_ref(_items)) {
        RefreshSpectatorItem(player, area, item, false);
    }
}

void Map::RefreshSpectatorCritter(ptr<Player> player, shared_ptr<SpectatorArea> area, ptr<const Critter> cr, bool removed, bool send_movement)
{
    CritterVisibilityMode mode {removed ? CritterVisibilityMode::None : GetSpectatorCritterVisibility(*area, cr)};

    scoped_lock lock {_spectatorLock};

    auto current {_spectatorAreas.find(player->GetId())};

    if (current == _spectatorAreas.end() || current->second != area) {
        return;
    }

    auto previous {area->CritterModes.find(cr->GetId())};
    CritterVisibilityMode old_mode {previous != area->CritterModes.end() ? previous->second : CritterVisibilityMode::None};

    if (mode == CritterVisibilityMode::None) {
        if (old_mode != CritterVisibilityMode::None) {
            area->VisibleEntities.erase(cr->GetId());
            area->CritterModes.erase(cr->GetId());
            player->Send_RemoveCritter(cr);
        }
    }
    else if (old_mode == CritterVisibilityMode::None) {
        area->VisibleEntities.emplace(cr->GetId());
        area->CritterModes.emplace(cr->GetId(), mode);
        player->Send_AddObservedCritter(cr, mode);
    }
    else {
        if (mode != old_mode) {
            previous->second = mode;
            player->Send_CritterVisibilityMode(cr, mode);
        }
        if (send_movement && area->Radius > 0) {
            player->Send_Moving(cr);
        }
    }
}

void Map::RefreshSpectatorItem(ptr<Player> player, shared_ptr<SpectatorArea> area, ptr<const Item> item, bool removed)
{
    bool visible {!removed && IsSpectatorItemVisible(*area, item)};

    scoped_lock lock {_spectatorLock};

    auto current {_spectatorAreas.find(player->GetId())};

    if (current == _spectatorAreas.end() || current->second != area) {
        return;
    }

    bool known {area->VisibleEntities.contains(item->GetId())};

    if (visible && !known) {
        area->VisibleEntities.emplace(item->GetId());
        player->Send_AddItemOnMap(item);
    }
    else if (!visible && known) {
        area->VisibleEntities.erase(item->GetId());
        player->Send_RemoveItemFromMap(item);
    }
}

auto Map::GetSpectatorPlayersForSend() -> vector<refcount_ptr<Player>>
{
    FO_VALIDATE_ENTITY(NONE);

    shared_lock lock {_spectatorLock};

    vector<refcount_ptr<Player>> recipients {};
    recipients.reserve(_spectatorPlayers.size());

    for (auto player : _spectatorPlayers) {
        recipients.emplace_back(player.hold_ref());
    }

    return recipients;
}

void Map::SetLocation(nptr<Location> loc) noexcept
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    _mapLocation = loc;
    SetParent(loc);
}

auto Map::FindStartHex(mpos hex, int32_t multihex, int32_t seek_radius, bool skip_unsafe, nptr<const Critter> placed_cr) const -> optional<mpos>
{
    FO_TRACE_ZONE(Map);

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    if (IsHexesMovable(hex, multihex) && !(skip_unsafe && (IsTriggerStaticItemOnHex(hex) || IsTriggerItemOnHex(hex)))) {
        return FindUncrowdedHex(hex, multihex, seek_radius, placed_cr);
    }
    if (seek_radius == 0) {
        return std::nullopt;
    }

    int32_t hexes_around {GeometryHelper::HexesInRadius(seek_radius)};
    int32_t pos {GetEngine()->Random(1, hexes_around)};
    int32_t iterations {0};

    while (true) {
        if (++iterations > hexes_around) {
            return std::nullopt;
        }
        if (++pos > hexes_around) {
            pos = 1;
        }

        mpos check_hex {hex};

        if (!GeometryHelper::MoveHexAroundAway(check_hex, pos, _mapSize)) {
            continue;
        }
        if (!IsHexesMovable(check_hex, multihex)) {
            continue;
        }
        if (skip_unsafe && (IsTriggerStaticItemOnHex(check_hex) || IsTriggerItemOnHex(check_hex))) {
            continue;
        }

        break;
    }

    mpos result_hex {hex};
    GeometryHelper::MoveHexAroundAway(result_hex, pos, _mapSize);
    return FindUncrowdedHex(result_hex, multihex, seek_radius, placed_cr);
}

auto Map::FindUncrowdedHex(mpos hex, int32_t multihex, int32_t max_steps, nptr<const Critter> placed_cr) const -> mpos
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    if (!_engine->Settings->Geometry.CritterBlockStop && !_engine->Settings->Geometry.CritterBlockPass) {
        return hex;
    }
    if ((placed_cr && !placed_cr->GetPathfindingObstacle()) || IsHexesFreeOfCritters(hex, multihex, placed_cr)) {
        return hex;
    }

    bool trigger_allowed {IsTriggerStaticItemOnHex(hex) || IsTriggerItemOnHex(hex)};
    auto can_enter {[&](mpos check_hex) -> bool { return IsHexesMovable(check_hex, multihex); }};
    auto is_free {[&](mpos check_hex) -> bool { return (trigger_allowed || (!IsTriggerStaticItemOnHex(check_hex) && !IsTriggerItemOnHex(check_hex))) && IsHexesFreeOfCritters(check_hex, multihex, placed_cr); }};
    vector<mpos> free_hexes {PathFinding::FindNearestHexes(const_span<mpos> {&hex, 1}, _mapSize, max_steps, can_enter, is_free)};

    return !free_hexes.empty() ? free_hexes.front() : hex;
}

void Map::AddCritter(ptr<Critter> cr)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Cannot add a critter to an already destroyed map", GetId());
    FO_VERIFY_AND_THROW(!IsDestroying(), "Cannot add a critter to a map that is being destroyed", GetId());
    FO_VERIFY_AND_THROW(!_crittersMap.count(cr->GetId()), "Server map already contains a critter with the same id", GetId(), cr->GetId());

    _crittersMap.emplace(cr->GetId(), cr);
    SetCritterMoveDestinations(cr->GetId(), cr->GetMoveDestinations());
    vec_add_unique_value(_critters, cr);

    if (cr->GetControlledByPlayer()) {
        vec_add_unique_value(_playerCritters, cr);
    }
    else {
        vec_add_unique_value(_nonPlayerCritters, cr);
    }

    cr->SetParent(this);

    AddCritterToField(cr);

    if (IsPersistent()) {
        _engine->EntityMngr.MakePersistent(cr, true);
    }
}

void Map::RemoveCritter(ptr<Critter> cr)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    auto it {_crittersMap.find(cr->GetId())};
    FO_VERIFY_AND_THROW(it != _crittersMap.end(), "Lookup failed in critters map");
    _crittersMap.erase(it);
    SetCritterMoveDestinations(cr->GetId(), {});

    vec_remove_unique_value(_critters, cr);

    if (cr->GetControlledByPlayer()) {
        vec_remove_unique_value(_playerCritters, cr);
    }
    else {
        vec_remove_unique_value(_nonPlayerCritters, cr);
    }

    cr->SetParent(nullptr);

    RemoveCritterFromField(cr);

    if (cr->IsPersistent() && !cr->IsExplicitlyPersistent()) {
        _engine->EntityMngr.MakePersistent(cr, false);
    }
}

void Map::SetCritterMoveDestinations(ident_t cr_id, small_vector<mpos, 2> hexes)
{
    // Callers hold the critter's cover, not necessarily the map's; the index lock guards these containers alone
    FO_VALIDATE_ENTITY(NONE);

    scoped_lock locker {_moveDestinationsLock};

    auto prev_it {_critterMoveDestinations.find(cr_id)};

    if (prev_it != _critterMoveDestinations.end()) {
        for (mpos hex : prev_it->second) {
            auto hex_it {_moveDestinationCritters.find(hex)};
            FO_STRONG_ASSERT(hex_it != _moveDestinationCritters.end(), "Move destination index lost a critter hex", cr_id, hex);

            auto& hex_critters {hex_it->second};
            auto cr_it {std::ranges::find(hex_critters, cr_id)};
            FO_STRONG_ASSERT(cr_it != hex_critters.end(), "Move destination index lost a critter entry", cr_id, hex);
            hex_critters.erase(cr_it);

            if (hex_critters.empty()) {
                _moveDestinationCritters.erase(hex_it);
            }
        }

        _critterMoveDestinations.erase(prev_it);
    }

    if (hexes.empty()) {
        return;
    }

    for (mpos hex : hexes) {
        _moveDestinationCritters[hex].emplace_back(cr_id);
    }

    _critterMoveDestinations.emplace(cr_id, std::move(hexes));
}

void Map::RefreshCritterPlayerState(ptr<Critter> cr)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    FO_VERIFY_AND_THROW(_crittersMap.count(cr->GetId()), "Server map is refreshing a critter that is absent from the map critter lookup", GetId(), cr->GetId(), _crittersMap.size());

    bool removed_from_players {vec_safe_remove_unique_value(_playerCritters, cr)};
    bool removed_from_non_players {vec_safe_remove_unique_value(_nonPlayerCritters, cr)};
    FO_VERIFY_AND_THROW(removed_from_players || removed_from_non_players, "Critter was not removed from any map critter bucket");

    // The restore index lists critters that have their own records and are not player-controlled
    if (cr->IsPersistent()) {
        auto cr_ids {GetCritterIds()};

        if (removed_from_non_players) {
            vec_remove_unique_value(cr_ids, cr->GetId());
        }
        if (!cr->GetControlledByPlayer()) {
            vec_add_unique_value(cr_ids, cr->GetId());
        }

        SetCritterIds(cr_ids);
    }

    if (cr->GetControlledByPlayer()) {
        vec_add_unique_value(_playerCritters, cr);
    }
    else {
        vec_add_unique_value(_nonPlayerCritters, cr);
    }
}

void Map::AddCritterToField(ptr<Critter> cr)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    auto hex {cr->GetHex()};
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Server map cannot add critter to a field outside map bounds", GetId(), cr->GetId(), hex, _mapSize);

    auto field {_hexField->GetCellForWriting(hex)};

    vec_add_unique_value(field->Critters, cr);
    RecacheHexFlags(field);
    SetMultihexCritter(cr, true);
}

void Map::RemoveCritterFromField(ptr<Critter> cr)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    auto hex {cr->GetHex()};
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Server map cannot remove critter from a field outside map bounds", GetId(), cr->GetId(), hex, _mapSize);

    auto field {_hexField->GetCellForWriting(hex)};

    vec_remove_unique_value(field->Critters, cr);
    RecacheHexFlags(field);
    SetMultihexCritter(cr, false);
}

void Map::MoveCritterOnField(ptr<Critter> cr, mpos hex)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    ValidateEntityAccess(cr);
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Critter field movement target is outside map bounds", hex, _mapSize);
    FO_VERIFY_AND_THROW(GetCritter(cr->GetId()) == cr, "Critter is not registered on its field movement map", cr->GetId());

    mpos old_hex {cr->GetHex()};
    int32_t multihex {cr->GetMultihex()};

    auto set_field_membership {[&](mpos center_hex, bool set) {
        int32_t hexes_count {multihex != 0 ? GeometryHelper::HexesInRadius(multihex) : 1};

        for (int32_t i {0}; i < hexes_count; i++) {
            mpos field_hex {center_hex};

            if (i != 0 && !GeometryHelper::MoveHexAroundAway(field_hex, i, _mapSize)) {
                continue;
            }

            auto field {_hexField->GetCellForWriting(field_hex)};

            if (set) {
                vec_add_unique_value(field->Critters, cr);
            }
            else {
                vec_remove_unique_value(field->Critters, cr);
            }

            field->HasCritter = !field->Critters.empty();
        }
    }};

    set_field_membership(old_hex, false);
    set_field_membership(hex, true);
    cr->SetHex(hex);
}

auto Map::GetStaticItemHexes(ptr<const StaticItem> item) const -> vector<mpos>
{
    vector<mpos> hexes {};
    auto collect {[&hexes](mpos hex) { hexes.emplace_back(hex); }};

    if (IsRuntimeStaticItem(item->GetId())) {
        _runtimeStatics->ForEachItemHex(item->GetId(), collect);
    }
    else {
        _staticMap->ForEachItemHex(item->GetId(), collect);
    }

    return hexes;
}

// Identical triggers (same prototype, same data apart from the placement: hex, facing and mesh) that touch each other act as one trigger
auto Map::GetLinkedStaticTriggers(ptr<StaticItem> item) -> vector<ptr<StaticItem>>
{
    vector<ptr<StaticItem>> linked {};
    small_vector<ptr<const Property>, 3> ignore_props {item->GetPropertyHex(), item->GetPropertyDir(), item->GetPropertyMultihexMesh()};

    for (mpos cell : GetStaticItemHexes(item)) {
        for (int32_t i {-1}; i < GameSettings::MAP_DIR_COUNT; i++) {
            mpos hex {cell};

            if (i >= 0 && !GeometryHelper::MoveHexByDir(hex, hdir(i), _mapSize)) {
                continue;
            }
            if (!IsTriggerStaticItemOnHex(hex)) {
                continue;
            }

            for (auto other : GetTriggerStaticItemsOnHex(hex)) {
                if (other != item && other->GetProtoId() == item->GetProtoId() && !vec_exists(linked, other) && item->GetProperties()->CompareData(*other->GetProperties(), ignore_props, true)) {
                    linked.emplace_back(other);
                }
            }
        }
    }

    return linked;
}

auto Map::GetLinkedItemTriggers(ptr<Item> item) -> vector<ptr<Item>>
{
    vector<ptr<Item>> linked {};
    small_vector<ptr<const Property>, 3> ignore_props {item->GetPropertyHex(), item->GetPropertyDir(), item->GetPropertyMultihexMesh()};
    vector<mpos> cells {item->GetHex()};

    if (auto entries {item->GetMultihexEntries()}) {
        cells.insert(cells.end(), entries->begin(), entries->end());
    }

    for (mpos cell : cells) {
        for (int32_t i {-1}; i < GameSettings::MAP_DIR_COUNT; i++) {
            mpos hex {cell};

            if (i >= 0 && !GeometryHelper::MoveHexByDir(hex, hdir(i), _mapSize)) {
                continue;
            }
            if (!IsTriggerItemOnHex(hex)) {
                continue;
            }

            for (auto other : GetTriggerItemsOnHex(hex)) {
                if (other != item && other->GetProtoId() == item->GetProtoId() && !vec_exists(linked, other) && item->GetProperties()->CompareData(*other->GetProperties(), ignore_props, true)) {
                    linked.emplace_back(other);
                }
            }
        }
    }

    return linked;
}

void Map::SetMultihexCritter(ptr<Critter> cr, bool set)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    int32_t multihex {cr->GetMultihex()};

    if (multihex != 0) {
        auto hex {cr->GetHex()};
        int32_t hexes_around {GeometryHelper::HexesInRadius(multihex)};

        for (int32_t i {1}; i < hexes_around; i++) {
            if (auto hex_around {hex}; GeometryHelper::MoveHexAroundAway(hex_around, i, _mapSize)) {
                auto field {_hexField->GetCellForWriting(hex_around)};

                if (set) {
                    vec_add_unique_value(field->Critters, cr);
                }
                else {
                    vec_remove_unique_value(field->Critters, cr);
                }

                RecacheHexFlags(field);
            }
        }
    }
}

// Refusals of a placement, checked by a move before it detaches the item from its current holder
void Map::ValidateCanAddItem(ptr<const Item> item, mpos hex) const
{
    FO_VERIFY_AND_THROW(!item->GetStatic(), "Item is static and cannot be attached here");
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Server map cannot place item on a hex outside map bounds", GetId(), item->GetId(), item->GetProtoId(), hex, _mapSize);
}

void Map::AddItem(ptr<Item> item, mpos hex, mdir dir, nptr<Critter> dropper)
{
    FO_TRACE_ZONE(Map);

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    ValidateCanAddItem(item, hex);
    EnsureEntitySynced(item);
    auto map_holder {refcount_ptr<Map>::from_addref(this)};
    auto item_holder {item.hold_ref()};
    ignore_unused(map_holder);
    ignore_unused(item_holder);

    item->SetOwnership(ItemOwnership::MapHex);
    item->SetMapId(GetId());
    item->SetHex(hex);
    item->SetDir(dir);

    SetItem(item);

    // The restore index lists items that have their own records; promotion lists a temporary one
    if (item->IsPersistent()) {
        auto item_ids {GetItemIds()};
        vec_add_unique_value(item_ids, item->GetId());
        SetItemIds(item_ids);
    }

    if (IsPersistent()) {
        _engine->EntityMngr.MakePersistent(item, true);
    }

    ident_t initial_item_map_id {item->GetMapId()};
    mpos initial_item_hex {item->GetHex()};

    // Process critters view
    for (auto cr : copy_hold_ref(_critters)) {
        if (cr->IsDestroyed()) {
            continue;
        }

        if (cr->CanSeeItemOnMap(item)) {
            cr->AddVisibleItem(item->GetId());
            cr->Send_AddItemOnMap(item);
            ValidateEntityAccess(cr);
            ValidateEntityAccess(item);
            ValidateEntityAccess(dropper);
            cr->OnItemOnMapAppeared.Fire(item, dropper);

            if (IsMapItemContextChanged(item, initial_item_map_id, initial_item_hex)) {
                return;
            }
        }
    }

    // Notify spectators
    RefreshAreaSpectators(item);
}

void Map::SetItem(ptr<Item> item)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Cannot add an item to an already destroyed map", GetId());
    FO_VERIFY_AND_THROW(!IsDestroying(), "Cannot add an item to a map that is being destroyed", GetId());
    FO_VERIFY_AND_THROW(!_itemsMap.count(item->GetId()), "Server map already contains an item with the same id", GetId(), item->GetId(), item->GetProtoId());
    EnsureEntitySynced(item);

    _itemsMap.emplace(item->GetId(), item);
    vec_add_unique_value(_items, item);
    item->SetParent(this);

    auto hex {item->GetHex()};
    auto field {_hexField->GetCellForWriting(hex)};

    vec_add_unique_value(field->Items, item);

    RecacheHexFlags(field);

    RegisterItemFootprint(item);
}

void Map::RemoveItem(ident_t item_id)
{
    FO_TRACE_ZONE(Map);

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    FO_VERIFY_AND_THROW(item_id, "Missing required item id");
    auto it {_itemsMap.find(item_id)};
    FO_VERIFY_AND_THROW(it != _itemsMap.end(), "Lookup failed in items map");
    auto item {it->second};
    EnsureEntitySynced(item);
    auto map_holder {refcount_ptr<Map>::from_addref(this)};
    auto item_holder {item.hold_ref()};
    ignore_unused(map_holder);
    ignore_unused(item_holder);
    _itemsMap.erase(it);

    vec_remove_unique_value(_items, item);

    auto hex {item->GetHex()};
    auto field {_hexField->GetCellForWriting(hex)};

    vec_remove_unique_value(field->Items, item);

    item->SetParent(nullptr);
    item->SetOwnership(ItemOwnership::Nowhere);
    item->SetMapId(ident_t {});
    item->SetHex({});

    if (item->IsPersistent()) {
        auto item_ids {GetItemIds()};
        vec_remove_unique_value(item_ids, item->GetId());
        SetItemIds(item_ids);
    }

    RefreshAreaSpectators(item, true);

    if (item->IsPersistent() && !item->IsExplicitlyPersistent()) {
        _engine->EntityMngr.MakePersistent(item, false);
    }

    RecacheHexFlags(field);

    UnregisterItemFootprint(item);

    // Process critters view
    for (auto cr : copy_hold_ref(_critters)) {
        if (cr->IsDestroyed()) {
            continue;
        }

        if (cr->RemoveVisibleItem(item->GetId())) {
            cr->Send_RemoveItemFromMap(item);
            ValidateEntityAccess(cr);
            ValidateEntityAccess(item);
            cr->OnItemOnMapDisappeared.Fire(item, nullptr);

            if (IsDestroyed() || item->IsDestroyed()) {
                return;
            }
        }
    }
}

void Map::RefreshItemFootprint(ptr<Item> item)
{
    FO_TRACE_ZONE(Map);

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    FO_VERIFY_AND_THROW(item->GetOwnership() == ItemOwnership::MapHex && item->GetMapId() == GetId(), "Item is not placed on this map hex", GetId(), item->GetId(), item->GetProtoId());
    FO_VERIFY_AND_THROW(GetItem(item->GetId()) == item, "Map item index returned a different item instance", GetId(), item->GetId());
    EnsureEntitySynced(item);

    UnregisterItemFootprint(item);
    RegisterItemFootprint(item);

    RecacheHexFlags(item->GetHex());
}

void Map::RegisterItemFootprint(ptr<Item> item)
{
    auto hexes {ItemFootprint::GetHexes(*_engine, *item, item->GetHex(), item->GetDir(), _mapSize)};

    vector<mpos> multihex_entries {};
    multihex_entries.reserve(hexes.size());

    // The first hex is the origin, which the caller has already registered
    for (size_t i {1}; i < hexes.size(); i++) {
        auto multihex_field {_hexField->GetCellForWriting(hexes[i])};

        if (vec_safe_add_unique_value(multihex_field->Items, item)) {
            RecacheHexFlags(multihex_field);
            multihex_entries.emplace_back(hexes[i]);
        }
    }

    item->SetMultihexEntries(std::move(multihex_entries));
}

void Map::UnregisterItemFootprint(ptr<Item> item)
{
    if (!item->HasMultihexEntries()) {
        return;
    }

    auto multihex_entries {item->GetMultihexEntries()};
    FO_VERIFY_AND_THROW(multihex_entries, "Multihex entries collection is null");

    for (auto multihex : *multihex_entries) {
        auto multihex_field {_hexField->GetCellForWriting(multihex)};
        vec_remove_unique_value(multihex_field->Items, item);
        RecacheHexFlags(multihex_field);
    }

    item->SetMultihexEntries({});
}

void Map::SendProperty(NetProperty type, ptr<const Property> prop, ptr<ServerEntity> entity)
{
    FO_TRACE_ZONE(Entity);

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

    if (type == NetProperty::Map || type == NetProperty::Location) {
        if (type == NetProperty::Map) {
            auto map {entity.dyn_cast<Map>()};
            FO_VERIFY_AND_THROW(map == this, "Map callback was invoked for a different map instance");
        }
        else {
            auto loc {entity.dyn_cast<Location>()};
            FO_VERIFY_AND_THROW(loc, "Missing location instance");
            FO_VERIFY_AND_THROW(GetLocation() == loc, "Location callback was invoked for a map outside the location");
        }

        // Pure fan-out to every map critter's player plus the spectators (both resolved lock-free, pinned).
        // Send_Property validates the subject (this map) and reads its data live; the map is in sync here
        for (auto cr : _critters) {
            if (auto player {cr->GetPlayerForSend()}) {
                player->Send_Property(type, prop, entity);
            }
        }

        for (auto player : GetSpectatorPlayersForSend()) {
            player->Send_Property(type, prop, entity);
        }
    }
    else if (type == NetProperty::MapItem) {
        auto item {entity.dyn_cast<Item>()};
        FO_VERIFY_AND_THROW(item, "Missing item instance");

        FO_VERIFY_AND_THROW(item->GetOwnership() == ItemOwnership::MapHex, "Item is not placed on map hex");
        FO_VERIFY_AND_THROW(item->GetMapId() == GetId(), "Item belongs to a different map");
        FO_VERIFY_AND_THROW(GetItem(item->GetId()) == item, "Map item index returned a different item instance");
        auto map_holder {refcount_ptr<Map>::from_addref(this)};
        auto item_holder {item.hold_ref()};
        ignore_unused(map_holder);
        ignore_unused(item_holder);

        ident_t initial_item_map_id {item->GetMapId()};
        mpos initial_item_hex {item->GetHex()};

        for (auto cr : copy_hold_ref(_critters)) {
            if (cr->CheckVisibleItem(item->GetId())) {
                cr->Send_Property(type, prop, entity);
                ValidateEntityAccess(cr);
                ValidateEntityAccess(item);
                cr->OnItemOnMapChanged.Fire(item);

                if (IsMapItemContextChanged(item, initial_item_map_id, initial_item_hex)) {
                    return;
                }
            }
        }

        RefreshAreaSpectators(item);

        for (refcount_ptr<Player> player : GetSpectatorPlayersForSend(item->GetId(), item->GetHex())) {
            player->Send_Property(type, prop, entity);
        }
    }
    else {
        FO_UNREACHABLE_PLACE();
    }
}

auto Map::IsHexMovable(mpos hex) const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    const auto& field {_hexField->GetCellForReading(hex)};
    const auto& static_field {GetStaticField(hex)};

    return !field.MoveBlocked && !static_field.MoveBlocked;
}

// A stopped critter keeps the lag offset of its plan, which can reach into the next hex; the client re-homes it there
// unless that hex is blocked. Only an offset inside its own hex or one the client declines is settled
auto Map::IsHexOffsetSettled(mpos hex, ipos16 hex_offset) const -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    mpos normalized_hex {hex};
    ipos16 normalized_offset {hex_offset};
    auto is_movable {[this](mpos check_hex) { return IsHexMovable(check_hex); }};

    return !GeometryHelper::NormalizeHexOffset(normalized_hex, normalized_offset, GetSize(), is_movable) || normalized_hex == hex;
}

auto Map::IsHexShootable(mpos hex) const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    const auto& field {_hexField->GetCellForReading(hex)};
    const auto& static_field {GetStaticField(hex)};

    return !field.ShootBlocked && !static_field.ShootBlocked;
}

auto Map::IsHexesMovable(mpos hex, int32_t radius) const -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    int32_t hexes_around {GeometryHelper::HexesInRadius(radius)};

    for (int32_t i {0}; i < hexes_around; i++) {
        if (mpos check_hex {hex}; GeometryHelper::MoveHexAroundAway(check_hex, i, _mapSize)) {
            if (!IsHexMovable(check_hex)) {
                return false;
            }
        }
    }

    return true;
}

auto Map::GetMovableHexesInSight(mpos origin, int32_t radius) const -> vector<mpos>
{
    FO_TRACE_ZONE(Map);

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    FO_VERIFY_AND_THROW(radius >= 0, "Sight radius must not be negative", radius);

    msize map_size {GetSize()};
    FO_VERIFY_AND_THROW(map_size.is_valid_pos(origin), "Sight origin is outside map bounds", origin, map_size);

    // Cap only the rectangle expansion; the original radius still filters true distance
    int32_t expansion_radius {std::min(radius, numeric_cast<int32_t>(std::max(map_size.width, map_size.height)))};
    int32_t origin_x {numeric_cast<int32_t>(origin.x)};
    int32_t origin_y {numeric_cast<int32_t>(origin.y)};
    int32_t min_x {std::max(origin_x - expansion_radius, 0)};
    int32_t min_y {std::max(origin_y - expansion_radius, 0)};
    int32_t max_x {std::min(origin_x + expansion_radius, numeric_cast<int32_t>(map_size.width) - 1)};
    int32_t max_y {std::min(origin_y + expansion_radius, numeric_cast<int32_t>(map_size.height) - 1)};

    TraceLineInput trace_input {};
    trace_input.StartHex = origin;
    trace_input.MapSize = map_size;
    trace_input.IsHexBlocked = [this](mpos hex) { return !IsHexShootable(hex); };

    vector<mpos> hexes {};

    for (int32_t x {min_x}; x <= max_x; x++) {
        for (int32_t y {min_y}; y <= max_y; y++) {
            mpos probe {numeric_cast<mcoord_t>(x), numeric_cast<mcoord_t>(y)};
            int32_t distance {GeometryHelper::GetDistance(origin, probe)};

            if (distance > radius) {
                continue;
            }
            if (!IsHexMovable(probe)) {
                continue;
            }
            if (distance > 0) {
                trace_input.TargetHex = probe;
                trace_input.MaxDist = distance;
                TraceLineOutput trace {PathFinding::TraceLine(trace_input)};

                if (trace.PreBlock != probe) {
                    continue;
                }
            }

            hexes.emplace_back(probe);
        }
    }

    return hexes;
}

auto Map::HasPathfindingObstacle(mpos hex, nptr<const Critter> ignore_cr) const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    const auto& field {_hexField->GetCellForReading(hex)};

    for (auto cr : field.Critters) {
        auto field_cr {cr};

        if (field_cr->GetPathfindingObstacle() && !(field_cr == ignore_cr)) {
            return true;
        }
    }

    return false;
}

auto Map::IsHexesFreeOfCritters(mpos hex, int32_t radius, nptr<const Critter> ignore_cr) const -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    int32_t hexes_around {GeometryHelper::HexesInRadius(radius)};

    for (int32_t i {0}; i < hexes_around; i++) {
        if (mpos check_hex {hex}; GeometryHelper::MoveHexAroundAway(check_hex, i, _mapSize) && HasPathfindingObstacle(check_hex, ignore_cr)) {
            return false;
        }
    }

    return true;
}

auto Map::IsPassBlocker(ptr<const Critter> cr, ptr<const Critter> other) const -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    if (!_engine->Settings->Geometry.CritterBlockPass || other == cr) {
        return false;
    }
    if (!cr->GetPathfindingObstacle() || !other->GetPathfindingObstacle() || other->GetIsAttached()) {
        return false;
    }
    if (cr->GetMovementGroup() && cr->GetMovementGroup() == other->GetMovementGroup()) {
        return false;
    }

    // Bodies that share hexes already may part in any direction
    if (GeometryHelper::GetDistance(cr->GetHex(), other->GetHex()) <= cr->GetMultihex() + other->GetMultihex()) {
        return false;
    }

    // An unseen critter is walked through, or running into it would give it away
    return cr->IsMoverSeeCritter(other);
}

auto Map::GetPassBlockerOnHex(ptr<const Critter> cr, mpos hex, bool only_resting) const -> nptr<const Critter>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    for (ptr<const Critter> field_cr : _hexField->GetCellForReading(hex).Critters) {
        if ((!only_resting || field_cr->IsRestingOnHex()) && IsPassBlocker(cr, field_cr)) {
            return field_cr;
        }
    }

    return nullptr;
}

auto Map::GetPassBlockers(ptr<const Critter> cr, mpos hex) const -> vector<ptr<const Critter>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    vector<ptr<const Critter>> blockers {};

    if (!_engine->Settings->Geometry.CritterBlockPass) {
        return blockers;
    }

    int32_t body_hexes {GeometryHelper::HexesInRadius(cr->GetMultihex())};

    for (int32_t i {0}; i < body_hexes; i++) {
        mpos body_hex {hex};

        if (!GeometryHelper::MoveHexAroundAway(body_hex, i, _mapSize)) {
            continue;
        }

        for (ptr<const Critter> field_cr : _hexField->GetCellForReading(body_hex).Critters) {
            if (IsPassBlocker(cr, field_cr)) {
                vec_safe_add_unique_value(blockers, field_cr);
            }
        }
    }

    return blockers;
}

auto Map::GetStopBlocker(ptr<const Critter> cr, mpos hex) const -> nptr<const Critter>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    bool block_stop {_engine->Settings->Geometry.CritterBlockStop};

    if ((!block_stop && !_engine->Settings->Geometry.CritterBlockPass) || !cr->GetPathfindingObstacle()) {
        return nullptr;
    }

    ident_t movement_group {cr->GetMovementGroup()};
    int32_t body_hexes {GeometryHelper::HexesInRadius(cr->GetMultihex())};

    for (int32_t i {0}; i < body_hexes; i++) {
        mpos body_hex {hex};

        if (!GeometryHelper::MoveHexAroundAway(body_hex, i, _mapSize)) {
            continue;
        }

        for (ptr<const Critter> field_cr : _hexField->GetCellForReading(body_hex).Critters) {
            if (field_cr == cr || !field_cr->GetPathfindingObstacle() || field_cr->GetIsAttached() || !field_cr->IsRestingOnHex()) {
                continue;
            }
            if (!block_stop && movement_group && field_cr->GetMovementGroup() == movement_group) {
                continue;
            }

            if (cr->IsMoverSeeCritter(field_cr)) {
                return field_cr;
            }
        }
    }

    return nullptr;
}

void Map::ChangeViewItem(ptr<Item> item)
{
    FO_TRACE_ZONE(Map);

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    FO_VERIFY_AND_THROW(item->GetOwnership() == ItemOwnership::MapHex, "Item is not placed on map hex");
    FO_VERIFY_AND_THROW(item->GetMapId() == GetId(), "Item belongs to a different map");
    FO_VERIFY_AND_THROW(GetItem(item->GetId()) == item, "Map item index returned a different item instance");
    auto map_holder {refcount_ptr<Map>::from_addref(this)};
    auto item_holder {item.hold_ref()};
    ignore_unused(map_holder);
    ignore_unused(item_holder);

    ident_t initial_item_map_id {item->GetMapId()};
    mpos initial_item_hex {item->GetHex()};
    RefreshAreaSpectators(item);

    for (auto cr : copy_hold_ref(_critters)) {
        if (cr->IsDestroyed()) {
            continue;
        }

        if (cr->CheckVisibleItem(item->GetId())) {
            if (!cr->CanSeeItemOnMap(item)) {
                cr->RemoveVisibleItem(item->GetId());
                cr->Send_RemoveItemFromMap(item);
                ValidateEntityAccess(cr);
                ValidateEntityAccess(item);
                cr->OnItemOnMapDisappeared.Fire(item, nullptr);

                if (IsMapItemContextChanged(item, initial_item_map_id, initial_item_hex)) {
                    return;
                }
            }
        }
        else if (cr->CanSeeItemOnMap(item)) {
            cr->AddVisibleItem(item->GetId());
            cr->Send_AddItemOnMap(item);
            ValidateEntityAccess(cr);
            ValidateEntityAccess(item);
            cr->OnItemOnMapAppeared.Fire(item, nullptr);

            if (IsMapItemContextChanged(item, initial_item_map_id, initial_item_hex)) {
                return;
            }
        }
    }
}

auto Map::IsMapItemContextChanged(ptr<const Item> item, ident_t map_id, mpos hex) const -> bool
{
    // NOT NOT_DESTROYED: OnItemOnMapAppeared may destroy this map before post-event revalidation.
    // Report that state through the return value instead of asserting
    FO_VALIDATE_ENTITY(LOCKED);

    if (IsDestroyed() || item->IsDestroyed()) {
        return true;
    }
    if (item->GetOwnership() != ItemOwnership::MapHex || item->GetMapId() != map_id || item->GetHex() != hex) {
        return true;
    }

    auto it {_itemsMap.find(item->GetId())};

    if (it == _itemsMap.end() || !(it->second == item)) {
        return true;
    }

    return false;
}

auto Map::IsBlockItemOnHex(mpos hex) const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    const auto& field {_hexField->GetCellForReading(hex)};

    return field.HasNoMoveItem;
}

auto Map::IsTriggerItemOnHex(mpos hex) const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    const auto& field {_hexField->GetCellForReading(hex)};

    return field.HasTriggerItem;
}

auto Map::GetItem(ident_t item_id) noexcept -> nptr<Item>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    auto it {_itemsMap.find(item_id)};

    if (it != _itemsMap.end()) {
        return it->second;
    }

    return nullptr;
}

auto Map::GetItemOnHex(mpos hex, hstring item_pid, nptr<const Critter> picker) -> nptr<Item>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    const auto& field {_hexField->GetCellForReading(hex)};

    if (field.Items.empty()) {
        return nullptr;
    }

    auto field2 {_hexField->GetCellForWriting(hex)};

    for (auto item : field2->Items) {
        if ((!item_pid || item->GetProtoId() == item_pid) && (!picker || picker->CanSeeItemOnMap(item))) {
            return item;
        }
    }

    return nullptr;
}

auto Map::GetItemsOnHex(mpos hex) noexcept -> vector<ptr<Item>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    const auto& field {_hexField->GetCellForReading(hex)};

    if (field.Items.empty()) {
        return {};
    }

    auto field2 {_hexField->GetCellForWriting(hex)};
    return field2->Items;
}

auto Map::GetItemsInRadius(mpos hex, int32_t radius) -> vector<ptr<Item>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    vector<ptr<Item>> items {};

    int32_t hexes_around {GeometryHelper::HexesInRadius(radius)};
    unordered_set<ident_t> seen {};
    seen.reserve(numeric_cast<size_t>(hexes_around));
    items.reserve(numeric_cast<size_t>(hexes_around));

    for (int32_t i {0}; i < hexes_around; i++) {
        if (mpos hex_around {hex}; GeometryHelper::MoveHexAroundAway(hex_around, i, _mapSize)) {
            const auto& field {_hexField->GetCellForReading(hex_around)};

            if (!field.Items.empty()) {
                auto field2 {_hexField->GetCellForWriting(hex_around)};

                for (auto item : field2->Items) {
                    if (seen.insert(item->GetId()).second) {
                        items.emplace_back(item);
                    }
                }
            }
        }
    }

    return items;
}

auto Map::GetTriggerItemsOnHex(mpos hex) noexcept -> vector<ptr<Item>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    const auto& field {_hexField->GetCellForReading(hex)};

    if (field.Items.empty()) {
        return {};
    }

    auto field2 {_hexField->GetCellForWriting(hex)};
    vector<ptr<Item>> triggers {};

    for (auto item : field2->Items) {
        if (item->GetIsTrigger()) {
            triggers.emplace_back(item);
        }
    }

    return triggers;
}

void Map::RecacheHexFlags(mpos hex)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    auto field {_hexField->GetCellForWriting(hex)};

    RecacheHexFlags(field);
}

void Map::RecacheHexFlags(ptr<Field> field)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    field->HasCritter = !field->Critters.empty();
    field->HasTriggerItem = false;
    field->HasNoMoveItem = false;
    field->MovableWithGag = false;
    field->HasNoShootItem = false;
    field->MovableWithGag = !field->ManualBlock;

    if (!field->Items.empty()) {
        for (auto item : field->Items) {
            if (!item->GetNoBlock()) {
                field->HasNoMoveItem = true;
                field->MovableWithGag = field->MovableWithGag && item->GetIsGag();
            }
            if (!item->GetShootThru()) {
                field->HasNoShootItem = true;
                field->MovableWithGag = field->MovableWithGag && item->GetIsGag();
            }
            if (!field->HasTriggerItem && item->GetIsTrigger()) {
                field->HasTriggerItem = true;
            }
        }
    }

    field->ShootBlocked = field->HasNoShootItem || (field->ManualBlock && field->ManualBlockFull);
    field->MoveBlocked = field->ShootBlocked || field->HasNoMoveItem || field->ManualBlock;
    field->MovableWithGag = field->MovableWithGag && (field->HasNoMoveItem || field->HasNoShootItem);
}

void Map::SetHexManualBlock(mpos hex, bool enable, bool full)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    auto field {_hexField->GetCellForWriting(hex)};

    field->ManualBlock = enable;
    field->ManualBlockFull = full;

    RecacheHexFlags(field);
}

auto Map::IsCritterOnHex(mpos hex, CritterFindType find_type) const -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    const auto& field {_hexField->GetCellForReading(hex)};

    if (field.HasCritter) {
        if (find_type == CritterFindType::Any) {
            return true;
        }

        for (auto cr : field.Critters) {
            if (cr->CheckFind(find_type)) {
                return true;
            }
        }
    }

    return false;
}

auto Map::IsCritterOnHex(mpos hex, ptr<const Critter> cr) const -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    const auto& field {_hexField->GetCellForReading(hex)};

    if (field.HasCritter) {
        for (auto field_cr : field.Critters) {
            if (field_cr == cr) {
                return true;
            }
        }
    }

    return false;
}

auto Map::GetCritter(ident_t cr_id) noexcept -> nptr<Critter>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    if (auto it {_crittersMap.find(cr_id)}; it != _crittersMap.end()) {
        return it->second;
    }

    return nullptr;
}

auto Map::GetCritter(ident_t cr_id) const noexcept -> nptr<const Critter>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    if (auto it {_crittersMap.find(cr_id)}; it != _crittersMap.end()) {
        return it->second;
    }

    return nullptr;
}

auto Map::GetCritterOnHex(mpos hex, CritterFindType find_type) noexcept -> nptr<Critter>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    const auto& field {_hexField->GetCellForReading(hex)};

    if (field.HasCritter) {
        auto field2 {_hexField->GetCellForWriting(hex)};

        for (auto cr : field2->Critters) {
            if (cr->CheckFind(find_type)) {
                return cr;
            }
        }
    }

    return nullptr;
}

auto Map::GetCrittersOnHex(mpos hex, CritterFindType find_type) -> vector<ptr<Critter>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    vector<ptr<Critter>> critters {};
    const auto& field {_hexField->GetCellForReading(hex)};

    if (field.HasCritter) {
        auto field2 {_hexField->GetCellForWriting(hex)};

        for (auto cr : field2->Critters) {
            if (cr->CheckFind(find_type)) {
                critters.emplace_back(cr);
            }
        }
    }

    return critters;
}

auto Map::GetCrittersOnHex(mpos hex, CritterFindType find_type) const -> vector<ptr<const Critter>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    vector<ptr<const Critter>> critters {};
    const auto& field {_hexField->GetCellForReading(hex)};

    if (field.HasCritter) {
        for (auto cr : field.Critters) {
            if (cr->CheckFind(find_type)) {
                critters.emplace_back(cr);
            }
        }
    }

    return critters;
}

auto Map::GetCrittersInRadius(mpos hex, int32_t radius, CritterFindType find_type) -> vector<ptr<Critter>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    vector<ptr<Critter>> critters {};

    int32_t hexes_in_radius {GeometryHelper::HexesInRadius(radius)};

    if (numeric_cast<size_t>(hexes_in_radius) < _critters.size()) {
        unordered_set<ident_t> seen {};
        seen.reserve(numeric_cast<size_t>(hexes_in_radius));

        for (int32_t i {0}; i < hexes_in_radius; i++) {
            if (mpos cur_hex {hex}; GeometryHelper::MoveHexAroundAway(cur_hex, numeric_cast<int32_t>(i), _mapSize)) {
                const auto& field {_hexField->GetCellForReading(cur_hex)};

                if (!field.HasCritter) {
                    continue;
                }

                auto field2 {_hexField->GetCellForWriting(cur_hex)};

                for (auto cr : field2->Critters) {
                    if (seen.insert(cr->GetId()).second && cr->CheckFind(find_type)) {
                        critters.emplace_back(cr);
                    }
                }
            }
        }
    }
    else {
        critters.reserve(_critters.size());

        for (auto cr : _critters) {
            int32_t distance {GeometryHelper::GetDistance(hex, cr->GetHex()) - cr->GetMultihex()};

            if (distance <= radius && cr->CheckFind(find_type)) {
                critters.emplace_back(cr);
            }
        }
    }

    return critters;
}

auto Map::IsTriggerStaticItemOnHex(mpos hex) const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    const auto& static_field {GetStaticField(hex)};

    return !static_field.TriggerItems.empty();
}

auto Map::GetStaticItem(ident_t id) const noexcept -> nptr<StaticItem>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    if (_runtimeStatics) {
        if (auto runtime_item {_runtimeStatics->GetStaticItem(id)}) {
            return runtime_item;
        }
    }

    if (_removedStaticItems.count(id) != 0) {
        return nullptr;
    }

    return _staticMap->GetStaticItem(id);
}

auto Map::GetStaticItemOnHex(mpos hex, hstring pid) const noexcept -> nptr<StaticItem>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    const auto& static_field {GetStaticField(hex)};

    if (static_field.StaticItems.empty()) {
        return nullptr;
    }

    for (ptr<StaticItem> static_item : static_field.StaticItems) {
        if (!pid || static_item->GetProtoId() == pid) {
            return static_item;
        }
    }

    return nullptr;
}

auto Map::GetStaticItems(hstring pid) const -> vector<ptr<StaticItem>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    vector<ptr<StaticItem>> items {};

    for (auto static_item : GetStaticItems()) {
        if (!pid || static_item->GetProtoId() == pid) {
            items.emplace_back(static_item);
        }
    }

    return items;
}

auto Map::GetStaticItemsOnHex(mpos hex) const noexcept -> const_span<ptr<StaticItem>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    // Reuse the guaranteed shared prototype cell without invoking mutating GetCellForWriting.
    // Runtime-map locks do not serialize this cross-map static grid
    const auto& static_field {GetStaticField(hex)};

    if (static_field.StaticItems.empty()) {
        return {};
    }

    return static_field.StaticItems;
}

auto Map::GetStaticItemsInRadius(mpos hex, int32_t radius, hstring pid) const -> vector<ptr<StaticItem>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    vector<ptr<StaticItem>> items {};

    int32_t hexes_in_radius {GeometryHelper::HexesInRadius(radius)};
    unordered_set<ptr<const StaticItem>> seen {};
    seen.reserve(numeric_cast<size_t>(hexes_in_radius));

    for (int32_t i {0}; i < hexes_in_radius; i++) {
        if (mpos cur_hex {hex}; GeometryHelper::MoveHexAroundAway(cur_hex, i, _mapSize)) {
            const auto& static_field {GetStaticField(cur_hex)};

            if (static_field.StaticItems.empty()) {
                continue;
            }

            for (ptr<StaticItem> static_item : static_field.StaticItems) {
                if (seen.insert(static_item).second && (!pid || static_item->GetProtoId() == pid)) {
                    items.emplace_back(static_item);
                }
            }
        }
    }

    return items;
}

auto Map::GetTriggerStaticItemsOnHex(mpos hex) const noexcept -> const_span<ptr<StaticItem>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    const auto& static_field {GetStaticField(hex)};

    if (static_field.TriggerItems.empty()) {
        return {};
    }

    return static_field.TriggerItems;
}

auto Map::HasStaticItem(ident_t static_item_id) const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    // Asks the baked map, so a removed item still answers true. GetStaticItem() is the query that hides it
    return _staticMap->HasStaticItem(static_item_id) || IsRuntimeStaticItem(static_item_id);
}

auto Map::IsRuntimeStaticItem(ident_t static_item_id) const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    return _runtimeStatics && _runtimeStatics->HasStaticItem(static_item_id);
}

auto Map::HasRemovedStaticItems() const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    return !_removedStaticItems.empty();
}

auto Map::RemoveStaticItem(ident_t static_item_id) -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    FO_VERIFY_AND_THROW(HasStaticItem(static_item_id), "Map has no static item with this id", GetId(), GetProtoId(), static_item_id);

    // The removal list persists baked ids only; a runtime static item leaves through RemoveRuntimeStaticItems
    FO_VERIFY_AND_THROW(!IsRuntimeStaticItem(static_item_id), "Runtime static item cannot join the removal list", GetId(), GetProtoId(), static_item_id);

    if (_removedStaticItems.count(static_item_id) != 0) {
        return false;
    }

    vector<ident_t> removed_ids {GetRemovedStaticItemIds()};
    removed_ids.emplace_back(static_item_id);
    SetRemovedStaticItemIds(removed_ids);
    RefreshRemovedStaticItems();

    return true;
}

void Map::RefreshRemovedStaticItems()
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    unordered_set<ident_t> removed {};

    if (IsNonEmptyRemovedStaticItemIds()) {
        vector<ident_t> removed_ids {GetRemovedStaticItemIds()};
        removed.reserve(removed_ids.size());

        for (ident_t static_item_id : removed_ids) {
            // An id the current bake no longer contains stays in the stored list but contributes nothing to the
            // overlay: rebaked content legitimately drops static items, and a saved map must still load
            if (_staticMap->HasStaticItem(static_item_id)) {
                removed.emplace(static_item_id);
            }
        }
    }

    if (removed == _removedStaticItems) {
        return;
    }

    _removedStaticItems = std::move(removed);
    RebuildStaticOverlay();
}

auto Map::GetStaticField(mpos hex) const noexcept -> const StaticMap::Field&
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    if (!_staticFieldOverrides.empty()) {
        if (auto it {_staticFieldOverrides.find(hex)}; it != _staticFieldOverrides.end()) {
            return it->second;
        }
    }

    // Where both static maps hold content an override merges them, so a non-empty runtime field here stands alone
    if (_runtimeStatics) {
        const auto& runtime_field {_runtimeStatics->GetField(hex)};

        if (!runtime_field.StaticItems.empty()) {
            return runtime_field;
        }
    }

    return _staticMap->GetField(hex);
}

void Map::RebuildStaticOverlay()
{
    FO_TRACE_ZONE(Map);

    _staticFieldOverrides.clear();

    unordered_set<mpos> dirty_hexes {};

    for (ident_t static_item_id : _removedStaticItems) {
        _staticMap->ForEachItemHex(static_item_id, [&dirty_hexes](mpos item_hex) { dirty_hexes.emplace(item_hex); });
    }

    if (_runtimeStatics) {
        for (ptr<StaticItem> runtime_item : _runtimeStatics->GetStaticItems()) {
            _runtimeStatics->ForEachItemHex(runtime_item->GetId(), [this, &dirty_hexes](mpos item_hex) {
                const auto& baked_field {_staticMap->GetField(item_hex)};

                if (!baked_field.StaticItems.empty() || baked_field.ScrollBlocked) {
                    dirty_hexes.emplace(item_hex);
                }
            });
        }
    }

    for (mpos hex : dirty_hexes) {
        RefreshStaticFieldOverride(hex);
    }

    RebuildVisibleStaticItems();
}

void Map::RefreshStaticFieldOverride(mpos hex)
{
    const auto& baked_field {_staticMap->GetField(hex)};
    bool baked_removed {!_removedStaticItems.empty() && std::ranges::any_of(baked_field.StaticItems, [this](ptr<StaticItem> item) { return _removedStaticItems.count(item->GetId()) != 0; })};
    nptr<const StaticMap::Field> runtime_field {_runtimeStatics ? nptr<const StaticMap::Field> {&_runtimeStatics->GetField(hex)} : nullptr};
    bool has_runtime {runtime_field && !runtime_field->StaticItems.empty()};
    bool has_baked {!baked_field.StaticItems.empty() || baked_field.ScrollBlocked};

    if (!baked_removed && !(has_runtime && has_baked)) {
        _staticFieldOverrides.erase(hex);
        return;
    }

    // Both maps hand their items to the override from their own fields; the baked cell holds content here, so taking
    // it for writing allocates nothing in the grid other instances share
    StaticMap::Field field {_staticMap->BuildFieldWithout(hex, _removedStaticItems)};

    if (has_runtime) {
        _runtimeStatics->MergeFieldInto(hex, make_ptr(&field));
    }

    _staticFieldOverrides.insert_or_assign(hex, std::move(field));
}

void Map::RebuildVisibleStaticItems()
{
    _visibleStaticItems.clear();

    bool has_runtime {_runtimeStatics && !_runtimeStatics->GetStaticItems().empty()};

    // GetStaticItems() reads a single source directly when nothing needs filtering or joining
    if (_removedStaticItems.empty() && (!has_runtime || _staticMap->GetStaticItems().empty())) {
        return;
    }

    const_span<ptr<StaticItem>> baked_items {_staticMap->GetStaticItems()};
    _visibleStaticItems.reserve(baked_items.size() + (has_runtime ? _runtimeStatics->GetStaticItems().size() : 0));

    for (ptr<StaticItem> static_item : baked_items) {
        if (_removedStaticItems.count(static_item->GetId()) == 0) {
            _visibleStaticItems.emplace_back(static_item);
        }
    }

    if (has_runtime) {
        for (ptr<StaticItem> runtime_item : _runtimeStatics->GetStaticItems()) {
            _visibleStaticItems.emplace_back(runtime_item);
        }
    }
}

void Map::AddRuntimeStaticItems(span<refcount_ptr<StaticItem>> static_items)
{
    FO_TRACE_ZONE(Map);
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

    for (const auto& static_item : static_items) {
        FO_VERIFY_AND_THROW(!HasStaticItem(static_item->GetId()), "Map already has a static item with this id", GetId(), GetProtoId(), static_item->GetId());
        FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(static_item->GetHex()), "Runtime static item is outside the map", GetId(), GetProtoId(), static_item->GetId(), static_item->GetHex());
    }

    // The footprint can throw, so it is assigned before the runtime static map is touched
    for (auto& static_item : static_items) {
        _engine->MapMngr.AssignStaticItemFootprint(static_item, _mapSize);
    }

    if (!_runtimeStatics) {
        _runtimeStatics = safe_alloc::make_unique<StaticMap>(_mapSize, _engine->Settings->Server.MapInstanceGridType);
    }

    for (auto& static_item : static_items) {
        ident_t static_item_id {static_item->GetId()};
        _runtimeStatics->AddOwnedItemBillet(static_item_id, static_item);
        _runtimeStatics->AddStaticItem(static_item_id, static_item);
    }

    unordered_set<mpos> merged_hexes {};

    for (const auto& static_item : static_items) {
        _runtimeStatics->ForEachItemHex(static_item->GetId(), [this, &merged_hexes](mpos item_hex) {
            const auto& baked_field {_staticMap->GetField(item_hex)};

            if (!baked_field.StaticItems.empty() || baked_field.ScrollBlocked) {
                merged_hexes.emplace(item_hex);
            }
        });
    }

    for (mpos hex : merged_hexes) {
        RefreshStaticFieldOverride(hex);
    }

    RebuildVisibleStaticItems();
}

void Map::RemoveRuntimeStaticItems(const unordered_set<ident_t>& static_item_ids)
{
    FO_TRACE_ZONE(Map);
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    if (static_item_ids.empty()) {
        return;
    }

    FO_VERIFY_AND_THROW(_runtimeStatics, "Map has no runtime static items", GetId(), GetProtoId());

    unordered_set<mpos> merged_hexes {};

    for (ident_t static_item_id : static_item_ids) {
        FO_VERIFY_AND_THROW(_runtimeStatics->HasStaticItem(static_item_id), "Map has no runtime static item with this id", GetId(), GetProtoId(), static_item_id);

        _runtimeStatics->ForEachItemHex(static_item_id, [this, &merged_hexes](mpos item_hex) {
            if (_staticFieldOverrides.count(item_hex) != 0) {
                merged_hexes.emplace(item_hex);
            }
        });
    }

    _runtimeStatics->RemoveStaticItems(static_item_ids);

    for (mpos hex : merged_hexes) {
        RefreshStaticFieldOverride(hex);
    }

    RebuildVisibleStaticItems();
}

auto Map::IsOutsideArea(mpos hex) const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    irect32 scroll_area {GetScrollAxialArea()};

    if (!scroll_area.is_zero()) {
        ipos32 axial_hex {GeometryHelper::GetHexAxialCoord(hex)};

        if (axial_hex.x < scroll_area.x || axial_hex.x > scroll_area.x + scroll_area.width || //
            axial_hex.y < scroll_area.y || axial_hex.y > scroll_area.y + scroll_area.height) {
            return true;
        }
    }

    return false;
}

auto Map::IsMoveDestination(mpos hex, CritterFindType find_type, nptr<const Critter> ignore_cr) const -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    small_vector<ident_t, 2> claimants {};

    {
        shared_lock locker {_moveDestinationsLock};

        auto it {_moveDestinationCritters.find(hex)};

        if (it == _moveDestinationCritters.end()) {
            return false;
        }

        claimants = it->second;
    }

    for (ident_t cr_id : claimants) {
        if (ignore_cr && cr_id == ignore_cr->GetId()) {
            continue;
        }

        auto it {_crittersMap.find(cr_id)};

        if (it != _crittersMap.end() && it->second->CheckFind(find_type)) {
            return true;
        }
    }

    return false;
}

void Map::VerifyTrigger(ptr<Critter> cr, mpos from_hex, mpos to_hex, mdir dir)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

    ident_t initial_cr_map_id {cr->GetMapId()};
    mpos initial_cr_hex {cr->GetHex()};

    auto is_trigger_context_changed {[this, cr, initial_cr_map_id, initial_cr_hex]() noexcept -> bool {
        if (IsDestroyed() || cr->IsDestroyed()) {
            return true;
        }
        if (cr->GetMapId() != initial_cr_map_id || cr->GetHex() != initial_cr_hex) {
            return true;
        }

        nptr<Critter> trigger_cr {cr};
        auto map_cr {GetCritter(cr->GetId())};

        if (initial_cr_map_id == GetId() && !(map_cr == trigger_cr)) {
            return true;
        }

        return false;
    }};

    if (is_trigger_context_changed()) {
        return;
    }

    // A trigger is entered once any hex of the critter's footprint lands on it and left only when no hex remains on it
    int32_t multihex {cr->GetMultihex()};

    auto get_footprint {[this, multihex](mpos center) {
        int32_t hexes_count {GeometryHelper::HexesInRadius(multihex)};
        vector<mpos> hexes {};
        hexes.reserve(numeric_cast<size_t>(hexes_count));

        for (int32_t i {0}; i < hexes_count; i++) {
            mpos hex {center};

            if (i == 0 || GeometryHelper::MoveHexAroundAway(hex, i, _mapSize)) {
                hexes.emplace_back(hex);
            }
        }

        return hexes;
    }};

    auto from_footprint {get_footprint(from_hex)};
    auto to_footprint {get_footprint(to_hex)};

    auto collect_static_triggers {[this](const vector<mpos>& footprint) {
        vector<ptr<StaticItem>> static_items {};

        for (mpos hex : footprint) {
            if (IsTriggerStaticItemOnHex(hex)) {
                for (auto static_item : GetTriggerStaticItemsOnHex(hex)) {
                    if (!vec_exists(static_items, static_item)) {
                        static_items.emplace_back(static_item);
                    }
                }
            }
        }

        return static_items;
    }};

    auto collect_item_triggers {[this](const vector<mpos>& footprint) {
        vector<ptr<Item>> items {};

        for (mpos hex : footprint) {
            if (IsTriggerItemOnHex(hex)) {
                for (auto item : GetTriggerItemsOnHex(hex)) {
                    if (!vec_exists(items, item)) {
                        items.emplace_back(item);
                    }
                }
            }
        }

        return items;
    }};

    // EachStep repeats only the arrival. Losing contact still emits a single exit for the whole group
    auto select_triggers {[](const auto& touched, const auto& other, bool step_arrival, const auto& get_linked) {
        std::remove_cvref_t<decltype(touched)> selected {};
        unordered_set<ident_t> grouped {};

        for (auto trigger : touched) {
            TriggerPolicyType policy {trigger->GetTriggerPolicy()};
            bool repeat {step_arrival && policy == TriggerPolicyType::EachStep};

            if ((!repeat && vec_exists(other, trigger)) || grouped.contains(trigger->GetId())) {
                continue;
            }
            if (policy == TriggerPolicyType::ItemBoundary) {
                selected.emplace_back(trigger);
                continue;
            }

            // Only a trigger with an identical peer among the compared ones can belong to a larger group
            bool has_peer {false};

            auto find_peer {[&](const auto& list) {
                for (auto candidate : list) {
                    has_peer |= candidate != trigger && candidate->GetProtoId() == trigger->GetProtoId();
                }
            }};

            find_peer(touched);
            if (!repeat) {
                find_peer(other);
            }

            bool reaches_other {false};

            if (has_peer) {
                auto queue {std::remove_cvref_t<decltype(touched)> {trigger}};
                unordered_set<ident_t> visited {trigger->GetId()};

                for (size_t i {0}; i < queue.size() && !reaches_other; i++) {
                    for (auto next : get_linked(queue[i])) {
                        if (!repeat && vec_exists(other, next)) {
                            reaches_other = true;
                            break;
                        }
                        if (visited.insert(next->GetId()).second) {
                            queue.emplace_back(next);
                        }
                    }
                }

                grouped.insert(visited.begin(), visited.end());
            }

            if (!reaches_other) {
                selected.emplace_back(trigger);
            }
        }

        return selected;
    }};

    auto select_static {[this, &select_triggers](const vector<ptr<StaticItem>>& touched, const vector<ptr<StaticItem>>& other, bool step_arrival) { //
        return select_triggers(touched, other, step_arrival, [this](ptr<StaticItem> item) { return GetLinkedStaticTriggers(item); });
    }};

    auto select_items {[this, &select_triggers](const vector<ptr<Item>>& touched, const vector<ptr<Item>>& other, bool step_arrival) { //
        return select_triggers(touched, other, step_arrival, [this](ptr<Item> item) { return GetLinkedItemTriggers(item); });
    }};

    // Own the lists: a callback below may call RemoveStaticItem(), which rebuilds the very field the
    // returned span borrows from
    auto from_static_triggers {collect_static_triggers(from_footprint)};
    auto from_item_triggers {collect_item_triggers(from_footprint)};
    auto exited_static_triggers {select_static(from_static_triggers, collect_static_triggers(to_footprint), false)};
    auto exited_item_triggers {select_items(from_item_triggers, collect_item_triggers(to_footprint), false)};

    for (auto static_item : exited_static_triggers) {
        if (static_item->TriggerScriptFunc) {
            static_item->TriggerScriptFunc.Call(cr, static_item, false, dir);

            if (is_trigger_context_changed()) {
                return;
            }
        }

        ValidateEntityAccess(static_item);
        ValidateEntityAccess(cr);
        _engine->OnStaticItemWalk.Fire(static_item, cr, false, dir);

        if (is_trigger_context_changed()) {
            return;
        }
    }

    // Read after the exit callbacks: a removed static item contributes no trigger
    for (auto static_item : select_static(collect_static_triggers(to_footprint), from_static_triggers, from_hex != to_hex)) {
        if (static_item->TriggerScriptFunc) {
            static_item->TriggerScriptFunc.Call(cr, static_item, true, dir);

            if (is_trigger_context_changed()) {
                return;
            }
        }

        ValidateEntityAccess(static_item);
        ValidateEntityAccess(cr);
        _engine->OnStaticItemWalk.Fire(static_item, cr, true, dir);

        if (is_trigger_context_changed()) {
            return;
        }
    }

    for (auto item : exited_item_triggers) {
        if (item->IsDestroyed()) {
            continue;
        }

        ValidateEntityAccess(item);
        ValidateEntityAccess(cr);
        item->OnCritterWalk.Fire(cr, false, dir);

        if (is_trigger_context_changed()) {
            return;
        }
    }

    for (auto item : select_items(collect_item_triggers(to_footprint), from_item_triggers, from_hex != to_hex)) {
        if (item->IsDestroyed()) {
            continue;
        }

        ValidateEntityAccess(item);
        ValidateEntityAccess(cr);
        item->OnCritterWalk.Fire(cr, true, dir);

        if (is_trigger_context_changed()) {
            return;
        }
    }
}

auto Map::CheckGagItems(mpos hex, int32_t radius, const function<bool(ptr<const Item>)>& gag_callback) const -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    int32_t hexes_around {GeometryHelper::HexesInRadius(radius)};

    for (int32_t i {0}; i < hexes_around; i++) {
        if (mpos check_hex {hex}; GeometryHelper::MoveHexAroundAway(check_hex, i, _mapSize)) {
            if (IsHexMovable(check_hex)) {
                continue;
            }
            if (!CheckGagItem(check_hex, gag_callback)) {
                return false;
            }
        }
    }

    return true;
}

auto Map::CheckGagItem(mpos hex, const function<bool(ptr<const Item>)>& gag_callback) const -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    const auto& static_field {GetStaticField(hex)};

    if (static_field.MoveBlocked) {
        return false;
    }

    const auto& field {_hexField->GetCellForReading(hex)};

    if (!field.MovableWithGag) {
        return false;
    }

    for (auto item : field.Items) {
        if (item->GetIsGag() && (!gag_callback || !gag_callback(item))) {
            return false;
        }
    }

    return true;
}

FO_END_NAMESPACE
