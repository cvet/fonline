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

Map::Map(ptr<ServerEngine> engine, ident_t id, ptr<const ProtoMap> proto, shared_ptr<const StaticMap> static_map, nptr<const Properties> props) :
    ServerEntity(engine, id, engine->GetPropertyRegistrar(ENTITY_TYPE_NAME), props ? props : nptr<const Properties> {proto->GetProperties()}, proto->GetProperties()),
    EntityWithProto(proto),
    MapProperties(*GetInitRef()),
    _protoMap {proto},
    _staticMap {std::move(static_map)},
    _mapSize {GetSize()},
    _hexField {CreateHexField(engine->Settings->Server.MapInstanceGridType)}
{
    FO_VERIFY_AND_THROW(_staticMap, "Map is created without its static content", id, proto->GetName());

    SetEntityLock(&_ownedLock);
}

Map::~Map()
{
    {
        scoped_lock locker {_spectatorLock};

        FO_VERIFY_AND_CONTINUE(_spectatorPlayers.empty(), "Server map has spectator players during destruction", GetId(), _spectatorPlayers.size());
    }

    FO_VERIFY_AND_CONTINUE(_critters.empty(), "Server map has critters during destruction", GetId(), _critters.size());
    FO_VERIFY_AND_CONTINUE(_crittersMap.empty(), "Server map has critter map entries during destruction", GetId(), _crittersMap.size());
    FO_VERIFY_AND_CONTINUE(_playerCritters.empty(), "Server map has player critters during destruction", GetId(), _playerCritters.size());
    FO_VERIFY_AND_CONTINUE(_nonPlayerCritters.empty(), "Server map has non-player critters during destruction", GetId(), _nonPlayerCritters.size());
    FO_VERIFY_AND_CONTINUE(_items.empty(), "Server map has items during destruction", GetId(), _items.size());
    FO_VERIFY_AND_CONTINUE(_itemsMap.empty(), "Server map has item map entries during destruction", GetId(), _itemsMap.size());
}

void Map::ClearAllAssociations() noexcept
{
    {
        scoped_lock locker {_spectatorLock};

        _spectatorPlayers.clear();
        _spectatorSights.clear();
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
    return _protoMap->GetName();
}

auto Map::GetStaticMap() const noexcept -> ptr<const StaticMap>
{
    return _staticMap.as_ptr();
}

auto Map::HoldStaticMap() const noexcept -> shared_ptr<const StaticMap>
{
    return _staticMap;
}

auto Map::GetProtoMap() const noexcept -> ptr<const ProtoMap>
{
    return _protoMap;
}

auto Map::GetLocation() noexcept -> nptr<Location>
{
    return _mapLocation;
}

auto Map::GetLocation() const noexcept -> nptr<const Location>
{
    return _mapLocation;
}

auto Map::HasItems() const noexcept -> bool
{
    return !_items.empty();
}

auto Map::GetItems() noexcept -> span<ptr<Item>>
{
    return _items;
}

auto Map::GetItems() const noexcept -> const_span<ptr<Item>>
{
    return _items;
}

auto Map::HasCritters() const noexcept -> bool
{
    return !_critters.empty();
}

auto Map::GetCritters() noexcept -> span<ptr<Critter>>
{
    return _critters;
}

auto Map::GetCritters() const noexcept -> const_span<ptr<Critter>>
{
    return _critters;
}

auto Map::GetCritters(CritterFindType find_type) -> vector<ptr<Critter>>
{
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
    return _playerCritters;
}

auto Map::GetPlayerCritters() const noexcept -> const_span<ptr<Critter>>
{
    return _playerCritters;
}

auto Map::GetNonPlayerCritters() noexcept -> span<ptr<Critter>>
{
    return _nonPlayerCritters;
}

auto Map::GetNonPlayerCritters() const noexcept -> const_span<ptr<Critter>>
{
    return _nonPlayerCritters;
}

auto Map::GetStaticItems() const noexcept -> const_span<refcount_ptr<const StaticItem>>
{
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
    scoped_lock lock {_spectatorLock};

    vec_add_unique_value(_spectatorPlayers, player.hold_ref());
}

void Map::RemoveSpectatorPlayer(ptr<Player> player)
{
    scoped_lock lock {_spectatorLock};

    vec_remove_unique_value(_spectatorPlayers, player.hold_ref());
    _spectatorSights.erase(player->GetId());
}

void Map::SetSpectatorArea(ptr<Player> player, mpos hex, int32_t radius, nptr<Entity> context)
{
    shared_ptr<const SpectatorArea> area {safe_alloc::make_shared<SpectatorArea>(SpectatorArea {.Hex = hex, .Radius = radius, .Context = context.try_hold_ref()})};
    SpectatorSight sight {.Area = area};

    for (auto cr : copy_hold_ref(_critters)) {
        CritterVisibilityMode mode {GetSpectatorCritterVisibility(*area, cr)};

        if (mode != CritterVisibilityMode::None) {
            sight.VisibleEntities.emplace(cr->GetId());
            sight.CritterModes.emplace(cr->GetId(), mode);
        }
    }
    for (auto item : copy_hold_ref(_items)) {
        if (IsSpectatorItemVisible(*area, item)) {
            sight.VisibleEntities.emplace(item->GetId());
        }
    }

    scoped_lock lock {_spectatorLock};

    _spectatorSights.insert_or_assign(player->GetId(), std::move(sight));
}

void Map::RefreshSpectatorVisibility(ptr<Player> player)
{
    shared_ptr<const SpectatorArea> area {};

    {
        shared_lock lock {_spectatorLock};

        auto it {_spectatorSights.find(player->GetId())};
        FO_VERIFY_AND_THROW(it != _spectatorSights.end(), "Map view subscription is missing", GetId(), player->GetId());
        area = it->second.Area;
    }

    RefreshSpectatorVisibility(player, area);
}

auto Map::GetSpectatorAreas() -> vector<pair<refcount_ptr<Player>, shared_ptr<const SpectatorArea>>>
{
    shared_lock lock {_spectatorLock};

    vector<pair<refcount_ptr<Player>, shared_ptr<const SpectatorArea>>> areas {};
    areas.reserve(_spectatorPlayers.size());

    for (auto& player : _spectatorPlayers) {
        auto it {_spectatorSights.find(player->GetId())};

        if (it != _spectatorSights.end()) {
            areas.emplace_back(player, it->second.Area);
        }
    }

    return areas;
}

auto Map::FindSpectatorSight(ident_t player_id, const shared_ptr<const SpectatorArea>& area) -> nptr<SpectatorSight>
{
    auto it {_spectatorSights.find(player_id)};
    return it != _spectatorSights.end() && it->second.Area == area ? make_nptr(&it->second) : nullptr;
}

bool Map::IsSpectatorEntityVisible(ident_t player_id, ident_t entity_id)
{
    shared_lock lock {_spectatorLock};

    auto it {_spectatorSights.find(player_id)};

    if (it == _spectatorSights.end()) {
        return false;
    }

    const auto& [area, visible_entities, critter_modes, refresh_pending] {it->second};
    ignore_unused(critter_modes, refresh_pending);
    return (!area->Context || (!area->Context->IsDestroyed() && !area->Context->IsDestroying())) && visible_entities.contains(entity_id);
}

auto Map::GetSpectatorCritterVisibility(ident_t player_id, ident_t critter_id) -> CritterVisibilityMode
{
    shared_lock lock {_spectatorLock};

    auto it {_spectatorSights.find(player_id)};

    if (it == _spectatorSights.end() || (it->second.Area->Context && (it->second.Area->Context->IsDestroyed() || it->second.Area->Context->IsDestroying()))) {
        return CritterVisibilityMode::None;
    }

    auto mode {it->second.CritterModes.find(critter_id)};
    return mode != it->second.CritterModes.end() ? mode->second : CritterVisibilityMode::None;
}

auto Map::GetSpectatorPlayersForSend(ident_t entity_id, mpos hex) -> vector<refcount_ptr<Player>>
{
    shared_lock lock {_spectatorLock};

    vector<refcount_ptr<Player>> recipients {};

    for (auto& player : _spectatorPlayers) {
        auto it {_spectatorSights.find(player->GetId())};

        if (it == _spectatorSights.end() || !it->second.VisibleEntities.contains(entity_id)) {
            continue;
        }

        const SpectatorArea& area {*it->second.Area};

        if ((!area.Context || (!area.Context->IsDestroyed() && !area.Context->IsDestroying())) && (area.Radius == 0 || GeometryHelper::GetDistance(area.Hex, hex) <= area.Radius)) {
            recipients.emplace_back(player);
        }
    }

    return recipients;
}

void Map::RefreshAreaSpectators(ptr<const Critter> cr, bool removed)
{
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

    // The context belongs to the viewer, so nothing ties it to the locks of the thread that changes the map
    if (area.Context) {
        area.Context->ValidateAccess();
    }

    return _engine->Hooks.CheckViewMapCritterVisibility(this, area.Context, area.Hex, cr);
}

auto Map::IsSpectatorItemVisible(const SpectatorArea& area, ptr<const Item> item) const -> bool
{
    if (item->IsDestroyed() || item->IsDestroying() || (area.Context && (area.Context->IsDestroyed() || area.Context->IsDestroying())) || (area.Radius > 0 && GeometryHelper::GetDistance(area.Hex, item->GetHex()) > area.Radius)) {
        return false;
    }

    // The context belongs to the viewer, so nothing ties it to the locks of the thread that changes the map
    if (area.Context) {
        area.Context->ValidateAccess();
    }

    return _engine->Hooks.CheckViewMapItemVisibility(this, area.Context, area.Hex, item);
}

void Map::ScheduleSpectatorRefresh(ptr<Player> player, shared_ptr<const SpectatorArea> area)
{
    {
        scoped_lock lock {_spectatorLock};

        auto sight {FindSpectatorSight(player->GetId(), area)};

        if (!sight || sight->RefreshPending) {
            return;
        }

        sight->RefreshPending = true;
    }

    auto clear_pending_on_failure {scope_fail([&]() noexcept { ClearPendingRefresh(player->GetId(), area); })};

    // A fresh dispatcher acquires the complete cover without releasing the mutating caller's locks
    _engine->ScheduleDelayedCallback(timespan::zero, [map = refcount_ptr<Map>::from_addref(this), recipient = player.hold_ref(), area]() mutable FO_DEFERRED {
        // A refresh that fails must not stand in the way of the next one
        auto clear_pending {scope_fail([&]() noexcept { map->ClearPendingRefresh(recipient->GetId(), area); })};
        ScopedSyncContext sync {};
        vector<ptr<ServerEntity>> roots {map, recipient};

        if (auto context {make_nptr(area->Context.get_no_const()).dyn_cast<ServerEntity>()}) {
            roots.emplace_back(context);
        }

        sync.GetContext().SyncEntities(roots);

        if (map->IsDestroyed() || map->IsDestroying() || recipient->IsDestroyed() || recipient->IsDestroying()) {
            return;
        }

        map->RefreshSpectatorVisibility(recipient, area);
    });
}

void Map::ClearPendingRefresh(ident_t player_id, const shared_ptr<const SpectatorArea>& area) noexcept
{
    scoped_lock lock {_spectatorLock};

    if (auto sight {FindSpectatorSight(player_id, area)}) {
        sight->RefreshPending = false;
    }
}

void Map::RefreshSpectatorVisibility(ptr<Player> player, shared_ptr<const SpectatorArea> area)
{
    {
        scoped_lock lock {_spectatorLock};

        auto sight {FindSpectatorSight(player->GetId(), area)};

        if (!sight) {
            return;
        }

        sight->RefreshPending = true;
    }

    auto finish_refresh {scope_exit([&]() noexcept { ClearPendingRefresh(player->GetId(), area); })};

    for (auto cr : copy_hold_ref(_critters)) {
        RefreshSpectatorCritter(player, area, cr, false, false);
    }
    for (auto item : copy_hold_ref(_items)) {
        RefreshSpectatorItem(player, area, item, false);
    }
}

void Map::RefreshSpectatorCritter(ptr<Player> player, shared_ptr<const SpectatorArea> area, ptr<const Critter> cr, bool removed, bool send_movement)
{
    CritterVisibilityMode mode {removed ? CritterVisibilityMode::None : GetSpectatorCritterVisibility(*area, cr)};

    scoped_lock lock {_spectatorLock};

    auto sight {FindSpectatorSight(player->GetId(), area)};

    if (!sight) {
        return;
    }

    auto previous {sight->CritterModes.find(cr->GetId())};
    CritterVisibilityMode old_mode {previous != sight->CritterModes.end() ? previous->second : CritterVisibilityMode::None};

    if (mode == CritterVisibilityMode::None) {
        if (old_mode != CritterVisibilityMode::None) {
            sight->VisibleEntities.erase(cr->GetId());
            sight->CritterModes.erase(cr->GetId());
            player->Send_RemoveCritter(cr);
        }
    }
    else if (old_mode == CritterVisibilityMode::None) {
        sight->VisibleEntities.emplace(cr->GetId());
        sight->CritterModes.emplace(cr->GetId(), mode);

        // A walk that started out of sight goes on ahead of unseen work from here
        if (cr->IsMoving()) {
            _engine->MarkCritterMovementObserved(cr);
        }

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

void Map::RefreshSpectatorItem(ptr<Player> player, shared_ptr<const SpectatorArea> area, ptr<const Item> item, bool removed)
{
    bool visible {!removed && IsSpectatorItemVisible(*area, item)};

    scoped_lock lock {_spectatorLock};

    auto sight {FindSpectatorSight(player->GetId(), area)};

    if (!sight) {
        return;
    }

    bool known {sight->VisibleEntities.contains(item->GetId())};

    if (visible && !known) {
        sight->VisibleEntities.emplace(item->GetId());
        player->Send_AddItemOnMap(item);
    }
    else if (!visible && known) {
        sight->VisibleEntities.erase(item->GetId());
        player->Send_RemoveItemFromMap(item);
    }
}

auto Map::GetSpectatorPlayersForSend() -> vector<refcount_ptr<Player>>
{
    shared_lock lock {_spectatorLock};

    return _spectatorPlayers;
}

void Map::SetLocation(ptr<Location> loc)
{
    SetParent(loc);
    _mapLocation = loc;
}

void Map::LeaveLocation()
{
    _mapLocation = nullptr;
    SetParent(nullptr);
}

auto Map::FindStartHex(mpos hex, int32_t multihex, int32_t seek_radius, bool skip_unsafe) const -> optional<mpos>
{
    FO_TRACE_ZONE(Map);

    if (IsHexesMovable(hex, multihex) && !(skip_unsafe && (IsTriggerStaticItemOnHex(hex) || IsTriggerItemOnHex(hex)))) {
        return hex;
    }
    if (seek_radius == 0) {
        return std::nullopt;
    }

    // Index zero is the center already checked above
    int32_t hexes_around {GeometryHelper::HexesInRadius(seek_radius) - 1};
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
    return result_hex;
}

void Map::AddCritter(ptr<Critter> cr)
{
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Cannot add a critter to an already destroyed map", GetId());
    FO_VERIFY_AND_THROW(!IsDestroying(), "Cannot add a critter to a map that is being destroyed", GetId());
    FO_VERIFY_AND_THROW(!_crittersMap.count(cr->GetId()), "Server map already contains a critter with the same id", GetId(), cr->GetId());

    // Whoever finds the critter in a list relies on the lock of the map, so the map becomes its holder first
    cr->SetParent(this);

    _crittersMap.emplace(cr->GetId(), cr);
    SetCritterMoveDestinations(cr->GetId(), cr->GetMoveDestinations());
    vec_add_unique_value(_critters, cr);

    if (cr->GetControlledByPlayer()) {
        vec_add_unique_value(_playerCritters, cr);
    }
    else {
        vec_add_unique_value(_nonPlayerCritters, cr);
    }

    AddCritterToField(cr);

    if (IsPersistent()) {
        _engine->EntityMngr.MakePersistent(cr, true);
    }
}

void Map::RemoveCritter(ptr<Critter> cr)
{
    auto it {_crittersMap.find(cr->GetId())};
    FO_VERIFY_AND_THROW(it != _crittersMap.end(), "Lookup failed in critters map");
    _crittersMap.erase(it);
    SetCritterMoveDestinations(cr->GetId(), {});

    vec_remove_unique_value(_critters, cr);

    bool removed_from_players {vec_safe_remove_unique_value(_playerCritters, cr)};
    bool removed_from_non_players {vec_safe_remove_unique_value(_nonPlayerCritters, cr)};
    FO_VERIFY_AND_CONTINUE(removed_from_players != removed_from_non_players, "Critter was not in exactly one map critter bucket", GetId(), cr->GetId());

    RemoveCritterFromField(cr);

    // Only now nothing on the map leads to the critter any more, so it may lose the lock of the map
    cr->SetParent(nullptr);

    if (cr->IsPersistent() && !cr->IsExplicitlyPersistent()) {
        _engine->EntityMngr.MakePersistent(cr, false);
    }
}

void Map::SetCritterMoveDestinations(ident_t cr_id, small_vector<mpos, 2> hexes)
{
    // Callers hold the critter's cover, not necessarily the map's; the index lock guards these containers alone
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
    auto hex {cr->GetHex()};
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Server map cannot add critter to a field outside map bounds", GetId(), cr->GetId(), hex, _mapSize);

    AddCritterToHexes(cr, hex);
}

void Map::RemoveCritterFromField(ptr<Critter> cr)
{
    auto hex {cr->GetHex()};
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Server map cannot remove critter from a field outside map bounds", GetId(), cr->GetId(), hex, _mapSize);

    RemoveCritterFromHexes(cr, hex);
}

void Map::MoveCritterOnField(ptr<Critter> cr, mpos hex)
{
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Critter field movement target is outside map bounds", hex, _mapSize);
    FO_VERIFY_AND_THROW(GetCritter(cr->GetId()) == cr, "Critter is not registered on its field movement map", cr->GetId());

    RemoveCritterFromHexes(cr, cr->GetHex());
    AddCritterToHexes(cr, hex);
    cr->SetHex(hex);
}

// A critter is listed in every hex that it takes up, and its size never changes
void Map::AddCritterToHexes(ptr<Critter> cr, mpos center_hex)
{
    int32_t multihex {cr->GetMultihex()};
    int32_t hexes_count {multihex != 0 ? GeometryHelper::HexesInRadius(multihex) : 1};

    for (int32_t i {0}; i < hexes_count; i++) {
        mpos hex {center_hex};

        if (i != 0 && !GeometryHelper::MoveHexAroundAway(hex, i, _mapSize)) {
            continue;
        }

        auto field {_hexField->GetCellForWriting(hex)};

        vec_add_unique_value(field->Critters, cr);
        field->HasCritter = true;
    }
}

void Map::RemoveCritterFromHexes(ptr<Critter> cr, mpos center_hex)
{
    int32_t multihex {cr->GetMultihex()};
    int32_t hexes_count {multihex != 0 ? GeometryHelper::HexesInRadius(multihex) : 1};

    for (int32_t i {0}; i < hexes_count; i++) {
        mpos hex {center_hex};

        if (i != 0 && !GeometryHelper::MoveHexAroundAway(hex, i, _mapSize)) {
            continue;
        }

        auto field {_hexField->GetCellForWriting(hex)};

        vec_remove_unique_value(field->Critters, cr);
        field->HasCritter = !field->Critters.empty();
    }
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
auto Map::GetLinkedStaticTriggers(ptr<const StaticItem> item) -> vector<ptr<const StaticItem>>
{
    vector<ptr<const StaticItem>> linked {};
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

            for (ptr<const StaticItem> other : GetTriggerStaticItemsOnHex(hex)) {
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

// Refusals of a placement, checked by a move before it detaches the item from its current holder
void Map::ValidateCanAddItem(ptr<const Item> item, mpos hex) const
{
    FO_VERIFY_AND_THROW(!item->GetStatic(), "Item is static and cannot be attached here");
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Server map cannot place item on a hex outside map bounds", GetId(), item->GetId(), item->GetProtoId(), hex, _mapSize);
}

void Map::AddItem(ptr<Item> item, mpos hex, mdir dir, nptr<Critter> dropper)
{
    FO_TRACE_ZONE(Map);

    ValidateCanAddItem(item, hex);
    // The new holder refuses such an item too, but only after the placement is written
    FO_VERIFY_AND_THROW(!item->GetParent(), "Item has not left its holder yet", GetId(), item->GetId());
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
        // The map lock covers only the critters that earlier handlers left on the map
        if (GetCritter(cr->GetId()) != cr) {
            continue;
        }

        // An earlier observer's callback may already have refreshed this observer's view
        if (cr->CanSeeItemOnMap(item) && cr->AddVisibleItem(item->GetId())) {
            cr->Send_AddItemOnMap(item);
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
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Cannot add an item to an already destroyed map", GetId());
    FO_VERIFY_AND_THROW(!IsDestroying(), "Cannot add an item to a map that is being destroyed", GetId());
    FO_VERIFY_AND_THROW(!_itemsMap.count(item->GetId()), "Server map already contains an item with the same id", GetId(), item->GetId(), item->GetProtoId());
    EnsureEntitySynced(item);

    item->SetParent(this);
    _itemsMap.emplace(item->GetId(), item);
    vec_add_unique_value(_items, item);

    auto hex {item->GetHex()};
    auto field {_hexField->GetCellForWriting(hex)};

    vec_add_unique_value(field->Items, item);

    RecacheHexFlags(field);

    RegisterItemFootprint(item);
}

void Map::RemoveItem(ident_t item_id)
{
    FO_TRACE_ZONE(Map);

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
    RecacheHexFlags(field);
    UnregisterItemFootprint(item);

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

    // Every observer loses sight of the item before the first handler, which may end it or put it back onto the map
    vector<refcount_ptr<Critter>> observers {};

    for (ptr<Critter> cr : _critters) {
        if (cr->RemoveVisibleItem(item_id)) {
            cr->Send_RemoveItemFromMap(item);
            observers.emplace_back(cr.hold_ref());
        }
    }

    for (auto& cr : observers) {
        // Whoever has placed the item anew has told its new observers already
        if (IsDestroyed() || item->IsDestroyed() || item->GetOwnership() != ItemOwnership::Nowhere) {
            return;
        }

        // The map lock covers only the critters that earlier handlers left on the map
        if (GetCritter(cr->GetId()) == cr) {
            cr->OnItemOnMapDisappeared.Fire(item, nullptr);
        }
    }
}

void Map::RefreshItemFootprint(ptr<Item> item)
{
    FO_TRACE_ZONE(Map);

    FO_VERIFY_AND_THROW(item->GetOwnership() == ItemOwnership::MapHex && item->GetMapId() == GetId(), "Item is not placed on this map hex", GetId(), item->GetId(), item->GetProtoId());
    FO_VERIFY_AND_THROW(GetItem(item->GetId()) == item, "Map item index returned a different item instance", GetId(), item->GetId());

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

    if (type == NetProperty::Map) {
        auto map {entity.dyn_cast<Map>()};
        FO_VERIFY_AND_THROW(map == this, "Map callback was invoked for a different map instance");
    }
    else {
        FO_VERIFY_AND_THROW(type == NetProperty::Location, "Map fan-out supports only map and location properties");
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

void Map::SendItemProperty(ptr<const Property> prop, ptr<Item> item)
{
    FO_TRACE_ZONE(Entity);

    FO_VERIFY_AND_THROW(item->GetOwnership() == ItemOwnership::MapHex, "Item is not placed on map hex");
    FO_VERIFY_AND_THROW(item->GetMapId() == GetId(), "Item belongs to a different map");
    FO_VERIFY_AND_THROW(GetItem(item->GetId()) == item, "Map item index returned a different item instance");
    EnsureEntitySynced(item);
    auto map_holder {refcount_ptr<Map>::from_addref(this)};
    auto item_holder {item.hold_ref()};
    ignore_unused(map_holder);
    ignore_unused(item_holder);

    ident_t initial_item_map_id {item->GetMapId()};
    mpos initial_item_hex {item->GetHex()};

    for (auto cr : copy_hold_ref(_critters)) {
        // The map lock covers only the critters that earlier handlers left on the map
        if (GetCritter(cr->GetId()) != cr) {
            continue;
        }

        if (cr->CheckVisibleItem(item->GetId())) {
            cr->Send_Property(NetProperty::MapItem, prop, item);
            cr->OnItemOnMapChanged.Fire(item);

            if (IsMapItemContextChanged(item, initial_item_map_id, initial_item_hex)) {
                return;
            }
        }
    }

    RefreshAreaSpectators(item);

    for (refcount_ptr<Player> player : GetSpectatorPlayersForSend(item->GetId(), item->GetHex())) {
        player->Send_Property(NetProperty::MapItem, prop, item);
    }
}

auto Map::IsHexMovable(mpos hex) const noexcept -> bool
{
    const auto& field {_hexField->GetCellForReading(hex)};
    const auto& static_field {GetStaticField(hex)};

    return !field.MoveBlocked && !static_field.MoveBlocked;
}

// A stopped critter keeps the lag offset of its plan, which can reach into the next hex; the client re-homes it there
// unless it cannot step there. Only an offset inside its own hex or one the client declines is settled
auto Map::IsHexOffsetSettled(mpos hex, ipos16 hex_offset, int32_t multihex) const -> bool
{
    mpos normalized_hex {hex};
    ipos16 normalized_offset {hex_offset};
    auto is_movable {[this](mpos check_hex) { return IsHexMovable(check_hex); }};

    return !PathFinding::NormalizeStandingPlace(normalized_hex, normalized_offset, multihex, GetSize(), is_movable) || normalized_hex == hex;
}

auto Map::IsHexShootable(mpos hex) const noexcept -> bool
{
    const auto& field {_hexField->GetCellForReading(hex)};
    const auto& static_field {GetStaticField(hex)};

    return !field.ShootBlocked && !static_field.ShootBlocked;
}

auto Map::IsHexesMovable(mpos hex, int32_t radius) const -> bool
{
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
    const auto& field {_hexField->GetCellForReading(hex)};

    for (auto cr : field.Critters) {
        auto field_cr {cr};

        if (field_cr->GetPathfindingObstacle() && !(field_cr == ignore_cr)) {
            return true;
        }
    }

    return false;
}

void Map::ChangeViewItem(ptr<Item> item)
{
    FO_TRACE_ZONE(Map);

    FO_VERIFY_AND_THROW(item->GetOwnership() == ItemOwnership::MapHex, "Item is not placed on map hex");
    FO_VERIFY_AND_THROW(item->GetMapId() == GetId(), "Item belongs to a different map");
    FO_VERIFY_AND_THROW(GetItem(item->GetId()) == item, "Map item index returned a different item instance");
    EnsureEntitySynced(item);
    auto map_holder {refcount_ptr<Map>::from_addref(this)};
    auto item_holder {item.hold_ref()};
    ignore_unused(map_holder);
    ignore_unused(item_holder);

    ident_t initial_item_map_id {item->GetMapId()};
    mpos initial_item_hex {item->GetHex()};
    RefreshAreaSpectators(item);

    for (auto cr : copy_hold_ref(_critters)) {
        // The map lock covers only the critters that earlier handlers left on the map
        if (GetCritter(cr->GetId()) != cr) {
            continue;
        }

        if (cr->CheckVisibleItem(item->GetId())) {
            if (!cr->CanSeeItemOnMap(item)) {
                cr->RemoveVisibleItem(item->GetId());
                cr->Send_RemoveItemFromMap(item);
                cr->OnItemOnMapDisappeared.Fire(item, nullptr);

                if (IsMapItemContextChanged(item, initial_item_map_id, initial_item_hex)) {
                    return;
                }
            }
        }
        else if (cr->CanSeeItemOnMap(item)) {
            cr->AddVisibleItem(item->GetId());
            cr->Send_AddItemOnMap(item);
            cr->OnItemOnMapAppeared.Fire(item, nullptr);

            if (IsMapItemContextChanged(item, initial_item_map_id, initial_item_hex)) {
                return;
            }
        }
    }
}

auto Map::IsMapItemContextChanged(ptr<const Item> item, ident_t map_id, mpos hex) const -> bool
{
    // OnItemOnMapAppeared may destroy this map before the caller asks again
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
    const auto& field {_hexField->GetCellForReading(hex)};

    return field.HasNoMoveItem;
}

auto Map::IsTriggerItemOnHex(mpos hex) const noexcept -> bool
{
    const auto& field {_hexField->GetCellForReading(hex)};

    return field.HasTriggerItem;
}

auto Map::GetItem(ident_t item_id) noexcept -> nptr<Item>
{
    auto it {_itemsMap.find(item_id)};

    if (it != _itemsMap.end()) {
        return it->second;
    }

    return nullptr;
}

auto Map::GetItemOnHex(mpos hex, hstring item_pid, nptr<const Critter> picker) -> nptr<Item>
{
    const auto& field {_hexField->GetCellForReading(hex)};

    if (field.Items.empty()) {
        return nullptr;
    }

    auto field2 {_hexField->GetCellForWriting(hex)};

    // A script that answers for the visibility may write a property that takes an item off this hex or brings another one
    for (auto item : copy_hold_ref(field2->Items)) {
        if ((!item_pid || item->GetProtoId() == item_pid) && (!picker || picker->CanSeeItemOnMap(item))) {
            return item;
        }
    }

    return nullptr;
}

auto Map::GetItemsOnHex(mpos hex) noexcept -> vector<ptr<Item>>
{
    const auto& field {_hexField->GetCellForReading(hex)};

    if (field.Items.empty()) {
        return {};
    }

    auto field2 {_hexField->GetCellForWriting(hex)};
    return field2->Items;
}

auto Map::GetItemsInRadius(mpos hex, int32_t radius) -> vector<ptr<Item>>
{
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
    auto field {_hexField->GetCellForWriting(hex)};

    RecacheHexFlags(field);
}

void Map::RecacheHexFlags(ptr<Field> field)
{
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
    auto field {_hexField->GetCellForWriting(hex)};

    field->ManualBlock = enable;
    field->ManualBlockFull = full;

    RecacheHexFlags(field);
}

auto Map::IsCritterOnHex(mpos hex, CritterFindType find_type) const -> bool
{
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
    if (auto it {_crittersMap.find(cr_id)}; it != _crittersMap.end()) {
        return it->second;
    }

    return nullptr;
}

auto Map::GetCritterOnHex(mpos hex, CritterFindType find_type) noexcept -> nptr<Critter>
{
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
    const auto& static_field {GetStaticField(hex)};

    return !static_field.TriggerItems.empty();
}

auto Map::GetStaticItem(ident_t id) const noexcept -> nptr<const StaticItem>
{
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

auto Map::GetStaticItemOnHex(mpos hex, hstring pid) const noexcept -> nptr<const StaticItem>
{
    const auto& static_field {GetStaticField(hex)};

    if (static_field.StaticItems.empty()) {
        return nullptr;
    }

    for (ptr<const StaticItem> static_item : static_field.StaticItems) {
        if (!pid || static_item->GetProtoId() == pid) {
            return static_item;
        }
    }

    return nullptr;
}

auto Map::GetStaticItems(hstring pid) const -> vector<refcount_ptr<const StaticItem>>
{
    vector<refcount_ptr<const StaticItem>> items {};

    for (const auto& static_item : GetStaticItems()) {
        if (!pid || static_item->GetProtoId() == pid) {
            items.emplace_back(static_item);
        }
    }

    return items;
}

auto Map::GetStaticItemsOnHex(mpos hex) const noexcept -> const_span<refcount_ptr<const StaticItem>>
{
    // Reuse the guaranteed shared prototype cell without invoking mutating GetCellForWriting.
    // Runtime-map locks do not serialize this cross-map static grid
    const auto& static_field {GetStaticField(hex)};

    if (static_field.StaticItems.empty()) {
        return {};
    }

    return static_field.StaticItems;
}

auto Map::GetStaticItemsInRadius(mpos hex, int32_t radius, hstring pid) const -> vector<refcount_ptr<const StaticItem>>
{
    vector<refcount_ptr<const StaticItem>> items {};

    int32_t hexes_in_radius {GeometryHelper::HexesInRadius(radius)};
    unordered_set<ptr<const StaticItem>> seen {};
    seen.reserve(numeric_cast<size_t>(hexes_in_radius));

    for (int32_t i {0}; i < hexes_in_radius; i++) {
        if (mpos cur_hex {hex}; GeometryHelper::MoveHexAroundAway(cur_hex, i, _mapSize)) {
            const auto& static_field {GetStaticField(cur_hex)};

            if (static_field.StaticItems.empty()) {
                continue;
            }

            for (const auto& static_item : static_field.StaticItems) {
                if (seen.insert(static_item).second && (!pid || static_item->GetProtoId() == pid)) {
                    items.emplace_back(static_item);
                }
            }
        }
    }

    return items;
}

auto Map::GetTriggerStaticItemsOnHex(mpos hex) const noexcept -> const_span<refcount_ptr<const StaticItem>>
{
    const auto& static_field {GetStaticField(hex)};

    if (static_field.TriggerItems.empty()) {
        return {};
    }

    return static_field.TriggerItems;
}

auto Map::HasStaticItem(ident_t static_item_id) const noexcept -> bool
{
    // Asks the baked map, so a removed item still answers true. GetStaticItem() is the query that hides it
    return _staticMap->HasStaticItem(static_item_id) || IsRuntimeStaticItem(static_item_id);
}

auto Map::GetRuntimeStaticItems() const noexcept -> const_span<refcount_ptr<const StaticItem>>
{
    if (_runtimeStatics) {
        return _runtimeStatics->GetStaticItems();
    }

    return {};
}

auto Map::IsRuntimeStaticItem(ident_t static_item_id) const noexcept -> bool
{
    return _runtimeStatics && _runtimeStatics->HasStaticItem(static_item_id);
}

auto Map::HasRemovedStaticItems() const noexcept -> bool
{
    return !_removedStaticItems.empty();
}

auto Map::IsGenerationLocked() const noexcept -> bool
{
    return _generationLocked;
}

void Map::LockGeneration() noexcept
{
    _generationLocked = true;
}

void Map::UnlockGeneration() noexcept
{
    // Runs on every way out of a generation, also after a handler has destroyed the map or given up its cover
    _generationLocked = false;
}

auto Map::RemoveStaticItem(ident_t static_item_id) -> bool
{
    FO_VERIFY_AND_THROW(HasStaticItem(static_item_id), "Map has no static item with this id", GetId(), GetProtoId(), static_item_id);

    // The removal list persists baked ids only; a runtime static item leaves through RemoveRuntimeStaticItems
    FO_VERIFY_AND_THROW(!IsRuntimeStaticItem(static_item_id), "Runtime static item cannot join the removal list", GetId(), GetProtoId(), static_item_id);

    if (_removedStaticItems.count(static_item_id) != 0) {
        return false;
    }

    WorldChangeBan::VerifyInactive();

    vector<ident_t> removed_ids {GetRemovedStaticItemIds()};
    removed_ids.emplace_back(static_item_id);
    SetRemovedStaticItemIds(removed_ids);
    RefreshRemovedStaticItems();

    return true;
}

void Map::RefreshRemovedStaticItems()
{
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
    const auto& baked_field {_staticMap->GetField(hex)};

    // An override stands only over a baked cell with content, so the empty cells most queries meet need no lookup
    if (!baked_field.StaticItems.empty() || baked_field.ScrollBlocked) {
        if (!_staticFieldOverrides.empty()) {
            if (auto it {_staticFieldOverrides.find(hex)}; it != _staticFieldOverrides.end()) {
                return it->second;
            }
        }

        return baked_field;
    }

    if (_runtimeStatics) {
        return _runtimeStatics->GetField(hex);
    }

    return baked_field;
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
        for (ptr<const StaticItem> runtime_item : _runtimeStatics->GetStaticItems()) {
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
    bool baked_removed {!_removedStaticItems.empty() && std::ranges::any_of(baked_field.StaticItems, [this](ptr<const StaticItem> item) { return _removedStaticItems.count(item->GetId()) != 0; })};
    nptr<const StaticMap::Field> runtime_field {_runtimeStatics ? nptr<const StaticMap::Field> {&_runtimeStatics->GetField(hex)} : nullptr};
    bool has_runtime {runtime_field && !runtime_field->StaticItems.empty()};
    bool has_baked {!baked_field.StaticItems.empty() || baked_field.ScrollBlocked};

    if (!baked_removed && !(has_runtime && has_baked)) {
        _staticFieldOverrides.erase(hex);
        return;
    }

    // Both maps hand their items to the override from their own fields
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

    const_span<refcount_ptr<const StaticItem>> baked_items {_staticMap->GetStaticItems()};
    _visibleStaticItems.reserve(baked_items.size() + (has_runtime ? _runtimeStatics->GetStaticItems().size() : 0));

    for (const auto& static_item : baked_items) {
        if (_removedStaticItems.count(static_item->GetId()) == 0) {
            _visibleStaticItems.emplace_back(static_item);
        }
    }

    if (has_runtime) {
        for (const auto& runtime_item : _runtimeStatics->GetStaticItems()) {
            _visibleStaticItems.emplace_back(runtime_item);
        }
    }
}

void Map::AddRuntimeStaticItems(span<refcount_ptr<StaticItem>> static_items)
{
    FO_TRACE_ZONE(Map);

    for (const auto& static_item : static_items) {
        FO_VERIFY_AND_THROW(!HasStaticItem(static_item->GetId()), "Map already has a static item with this id", GetId(), GetProtoId(), static_item->GetId());
        FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(static_item->GetHex()), "Runtime static item is outside the map", GetId(), GetProtoId(), static_item->GetId(), static_item->GetHex());
    }

    WorldChangeBan::VerifyInactive();

    // The footprint can throw, so it is assigned before the runtime static map is touched
    for (auto& static_item : static_items) {
        _engine->MapMngr.AssignStaticItemFootprint(static_item, _mapSize);
    }

    if (!_runtimeStatics) {
        _runtimeStatics = safe_alloc::make_unique<StaticMap>(_mapSize, _engine->Settings->Server.MapInstanceGridType);
    }

    for (auto& static_item : static_items) {
        _runtimeStatics->AddStaticItem(static_item->GetId(), static_item);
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

    if (static_item_ids.empty()) {
        return;
    }

    FO_VERIFY_AND_THROW(_runtimeStatics, "Map has no runtime static items", GetId(), GetProtoId());
    WorldChangeBan::VerifyInactive();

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
    EnsureEntitySynced(cr);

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
        vector<ptr<const StaticItem>> static_items {};

        for (mpos hex : footprint) {
            if (IsTriggerStaticItemOnHex(hex)) {
                for (ptr<const StaticItem> static_item : GetTriggerStaticItemsOnHex(hex)) {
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

    auto select_static {[this, &select_triggers](const vector<ptr<const StaticItem>>& touched, const vector<ptr<const StaticItem>>& other, bool step_arrival) { //
        return select_triggers(touched, other, step_arrival, [this](ptr<const StaticItem> item) { return GetLinkedStaticTriggers(item); });
    }};

    auto select_items {[this, &select_triggers](const vector<ptr<Item>>& touched, const vector<ptr<Item>>& other, bool step_arrival) { //
        return select_triggers(touched, other, step_arrival, [this](ptr<Item> item) { return GetLinkedItemTriggers(item); });
    }};

    // Retain every original trigger through the arrival comparison. A callback can destroy items, unload runtime
    // statics and load a different instance with the same id
    auto from_static_triggers {collect_static_triggers(from_footprint)};
    auto from_static_holders {copy_hold_ref(from_static_triggers)};
    ignore_unused(from_static_holders);
    auto from_item_triggers {collect_item_triggers(from_footprint)};
    auto from_item_holders {copy_hold_ref(from_item_triggers)};
    ignore_unused(from_item_holders);

    auto exited_static_triggers {select_static(from_static_triggers, collect_static_triggers(to_footprint), false)};
    auto exited_item_triggers {select_items(from_item_triggers, collect_item_triggers(to_footprint), false)};

    for (auto trigger_item : exited_static_triggers) {
        if (GetStaticItem(trigger_item->GetId()) != trigger_item) {
            continue;
        }

        auto static_item {MakeMutableScriptHandle(trigger_item)};

        if (trigger_item->TriggerScriptFunc) {
            trigger_item->TriggerScriptFunc.Call(cr, static_item, false, dir);

            if (is_trigger_context_changed()) {
                return;
            }
            if (GetStaticItem(static_item->GetId()) != static_item) {
                continue;
            }
        }

        _engine->OnStaticItemWalk.Fire(static_item, cr, false, dir);

        if (is_trigger_context_changed()) {
            return;
        }
    }

    // Read after the exit callbacks: a removed static item contributes no trigger
    for (auto trigger_item : copy_hold_ref(select_static(collect_static_triggers(to_footprint), from_static_triggers, from_hex != to_hex))) {
        if (GetStaticItem(trigger_item->GetId()) != trigger_item) {
            continue;
        }

        auto static_item {MakeMutableScriptHandle(trigger_item)};

        if (trigger_item->TriggerScriptFunc) {
            trigger_item->TriggerScriptFunc.Call(cr, static_item, true, dir);

            if (is_trigger_context_changed()) {
                return;
            }
            if (GetStaticItem(static_item->GetId()) != static_item) {
                continue;
            }
        }

        _engine->OnStaticItemWalk.Fire(static_item, cr, true, dir);

        if (is_trigger_context_changed()) {
            return;
        }
    }

    // An item that earlier callbacks took off the map contributes no trigger, and the map lock no longer covers it
    for (auto item : exited_item_triggers) {
        if (GetItem(item->GetId()) != item) {
            continue;
        }

        item->OnCritterWalk.Fire(cr, false, dir);

        if (is_trigger_context_changed()) {
            return;
        }
    }

    for (auto item : copy_hold_ref(select_items(collect_item_triggers(to_footprint), from_item_triggers, from_hex != to_hex))) {
        // Unlike a static item, this one can also move away or stop being a trigger while it stays on the map
        if (GetItem(item->GetId()) != item || !vec_exists(collect_item_triggers(to_footprint), item)) {
            continue;
        }

        item->OnCritterWalk.Fire(cr, true, dir);

        if (is_trigger_context_changed()) {
            return;
        }
    }
}

auto Map::CheckGagItem(mpos hex, const function<bool(ptr<const Item>)>& gag_callback) const -> bool
{
    const auto& static_field {GetStaticField(hex)};

    if (static_field.MoveBlocked) {
        return false;
    }

    const auto& field {_hexField->GetCellForReading(hex)};

    if (!field.MovableWithGag) {
        return false;
    }

    // Without a predicate nobody lets a gag through, and such a hex has at least one
    if (!gag_callback) {
        return false;
    }

    // The callback may write a property that takes an item off this hex or brings another one
    vector<ptr<const Item>> items {field.Items.begin(), field.Items.end()};

    for (ptr<const Item> item : copy_hold_ref(items)) {
        if (item->GetIsGag() && !gag_callback(item)) {
            return false;
        }
    }

    return true;
}

FO_END_NAMESPACE
