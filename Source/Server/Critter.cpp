// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Critter.h"

#include "Item.h"
#include "Location.h"
#include "Map.h"
#include "MapManager.h"
#include "Player.h"
#include "Server.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

Critter::Critter(ptr<ServerEngine> engine, ident_t id, ptr<const ProtoCritter> proto, nptr<const Properties> props) noexcept :
    ServerEntity(engine, id, engine->GetPropertyRegistrar(ENTITY_TYPE_NAME), props ? props : nptr<const Properties> {proto->GetProperties()}, proto->GetProperties()),
    EntityWithProto(proto),
    CritterProperties(*GetInitRef())
{
    SetEntityLock(&_ownedLock);
}

Critter::~Critter()
{
    FO_VERIFY_AND_CONTINUE(!_player.load(std::memory_order_relaxed), "Server critter still has player during destruction", GetId());
    FO_VERIFY_AND_CONTINUE(_invItems.empty(), "Server critter has inventory items during destruction", GetId(), _invItems.size());
    FO_VERIFY_AND_CONTINUE(_attachedCritters.empty(), "Server critter has attached critters during destruction", GetId(), _attachedCritters.size());
    FO_VERIFY_AND_CONTINUE(!_offMapGroup, "Server critter still has an off-map group during destruction", GetId());
    FO_VERIFY_AND_CONTINUE(_visibleCrWhoSeeMe.empty(), "Server critter has reverse visible critters during destruction", GetId(), _visibleCrWhoSeeMe.size());
    FO_VERIFY_AND_CONTINUE(_visibleCr.empty(), "Server critter has visible critters during destruction", GetId(), _visibleCr.size());
    FO_VERIFY_AND_CONTINUE(_visibleCrWhoSeeMeMap.empty(), "Server critter has reverse visible critter map entries during destruction", GetId(), _visibleCrWhoSeeMeMap.size());
    FO_VERIFY_AND_CONTINUE(_visibleCrMap.empty(), "Server critter has visible critter map entries during destruction", GetId(), _visibleCrMap.size());
    FO_VERIFY_AND_CONTINUE(_visibleCrModes.empty(), "Server critter has visible critter modes during destruction", GetId(), _visibleCrModes.size());
    FO_VERIFY_AND_CONTINUE(_visibleItems.empty(), "Server critter has visible items during destruction", GetId(), _visibleItems.size());
    FO_VERIFY_AND_CONTINUE(_lockMapTransfers == 0, "Server critter has locked map transfers during destruction", GetId(), _lockMapTransfers);
}

void Critter::ClearAllAssociations() noexcept
{
    if (nptr<Player> player {_player.load(std::memory_order_acquire)}) {
        UnlinkPlayer(player);
    }

    _invItems.clear();
    _attachedCritters.clear();
    _offMapGroup.reset();
    _visibleCrWhoSeeMe.clear();
    _visibleCr.clear();
    _visibleCrWhoSeeMeMap.clear();
    _visibleCrMap.clear();
    _visibleCrModes.clear();
    _visibleItems.clear();
}

auto Critter::GetRawOffMapGroup() -> shared_ptr<OffMapGroup>&
{
    return _offMapGroup;
}

void Critter::LockMapTransfers() noexcept
{
    _lockMapTransfers++;
    _mapTransfersLockRevision++;
}

void Critter::UnlockMapTransfers() noexcept
{
    // Teardown events may destroy this ref-held critter before scope_exit balances the counter.
    // The destructor requires _lockMapTransfers == 0
    _lockMapTransfers--;
}

auto Critter::HasPlayer() const noexcept -> bool
{
    return _player.load(std::memory_order_acquire) != nullptr;
}

auto Critter::GetPlayer() const noexcept -> nptr<const Player>
{
    return nptr<const Player>(_player.load(std::memory_order_acquire));
}

auto Critter::GetPlayer() noexcept -> nptr<Player>
{
    return nptr<Player>(_player.load(std::memory_order_acquire));
}

auto Critter::GetVisibleItems() const noexcept -> const unordered_set<ident_t>&
{
    return _visibleItems;
}

auto Critter::IsSeeItem(ident_t item_id) const noexcept -> bool
{
    return _visibleItems.contains(item_id);
}

auto Critter::IsMoving() const noexcept -> bool
{
    return !!_moving;
}

auto Critter::HasMovementObservers() -> bool
{
    // Include the controlling player even when its predicted route needs no echo
    if (HasPlayer() || std::ranges::any_of(_visibleCrWhoSeeMe, [](ptr<Critter> viewer) { return viewer->HasPlayer(); })) {
        return true;
    }

    return !GetMapSpectators().empty();
}

auto Critter::GetMovingRevision() const noexcept -> uint64_t
{
    return _movingRevision;
}

auto Critter::GetLastMovingRevision() const noexcept -> uint64_t
{
    return _lastMovingRevision;
}

auto Critter::GetMoving() const noexcept -> nptr<const MovingContext>
{
    return _moving;
}

auto Critter::GetMoving() noexcept -> nptr<MovingContext>
{
    return _moving;
}

auto Critter::GetMovingContext() const noexcept -> nptr<const MovingContext>
{
    return _moving ? nptr<const MovingContext> {_moving} : nptr<const MovingContext> {_lastMoving};
}

auto Critter::GetMovingContext() noexcept -> nptr<MovingContext>
{
    return _moving ? nptr<MovingContext> {_moving} : nptr<MovingContext> {_lastMoving};
}

auto Critter::GetMovingState() const noexcept -> MovingState
{
    return _moving ? MovingState::InProgress : (_lastMoving ? _lastMoving->GetCompleteReason() : MovingState::Success);
}

auto Critter::GetReservedMoveDestination() const noexcept -> optional<mpos>
{
    return _reservedMoveDestination;
}

auto Critter::GetMoveDestinations() const -> small_vector<mpos, 2>
{
    small_vector<mpos, 2> hexes {};

    if (_moving) {
        hexes.emplace_back(_moving->GetEndHex());
    }
    if (_reservedMoveDestination) {
        hexes.emplace_back(*_reservedMoveDestination);
    }

    return hexes;
}

// The plan the controlling player started, when the last thing that happened to the critter's movement is that plan
// running out on its own: no plan since, no stop, no script plan in between
auto Critter::GetFinishedPlayerMoving() noexcept -> nptr<MovingContext>
{
    if (_moving || !_lastMoving || _playerMovingRevision == 0 || _lastMovingRevision != _playerMovingRevision) {
        return {};
    }
    if (_lastMoving->GetCompleteReason() != MovingState::Success) {
        return {};
    }

    return _lastMoving;
}

// The plan that tells where the critter has been lately: the one it walks, or its player's last one as long as nothing
// has moved or stopped the critter since that ran out
auto Critter::GetMovingOrFinished() noexcept -> nptr<MovingContext>
{
    return _moving ? nptr<MovingContext> {_moving} : GetFinishedPlayerMoving();
}

// The plan the controlling player started under this number, while the critter still walks it
auto Critter::GetPlayerPlanMoving(uint32_t plan_seq) noexcept -> nptr<MovingContext>
{
    if (!_moving || plan_seq == 0 || _playerPlanSeq != plan_seq || _playerMovingRevision != _movingRevision) {
        return {};
    }

    return _moving;
}

auto Critter::IsPlayerMovementOwner(ptr<const Player> player) const -> bool
{
    if (player->IsDestroyed() || _playerMovingRevision == 0 || _playerMovingPlayerId != player->GetId()) {
        return false;
    }

    auto actor {player->GetControlledCritter()};

    if (!actor || actor->IsDestroyed() || actor->GetId() != _playerMovingActorId || player->GetMovementControlRevision() != _playerControlRevision || actor->GetAttachmentRevision() != _playerAttachmentRevision) {
        return false;
    }

    return _movingRevision == _playerMovingRevision || (!_moving && _lastMoving && _lastMovingRevision == _playerMovingRevision && _lastMoving->GetCompleteReason() == MovingState::Success);
}

auto Critter::IsMapTransfersLocked() const noexcept -> bool
{
    return _lockMapTransfers != 0;
}

auto Critter::HasAttachedCritters() const noexcept -> bool
{
    return !_attachedCritters.empty();
}

auto Critter::GetAttachedCritters() noexcept -> span<refcount_ptr<Critter>>
{
    return _attachedCritters;
}

auto Critter::GetAttachedCritters() const noexcept -> const_span<refcount_ptr<Critter>>
{
    return _attachedCritters;
}

auto Critter::GetName() const noexcept -> string_view
{
    // Pinned rather than read raw: a concurrent DetachPlayer would otherwise free the player inside GetName.
    // The name itself is interned and outlives the player
    if (auto player {GetPlayerForSend()}) {
        return player->GetName();
    }

    return _proto->GetName();
}

auto Critter::GetSyncWidenEntity() noexcept -> refcount_nptr<ServerEntity>
{
    return GetPlayerForSend();
}

auto Critter::GetSyncWidenEntity() const noexcept -> refcount_nptr<const ServerEntity>
{
    return GetPlayerForSend();
}

auto Critter::GetPlayerForSend() const noexcept -> refcount_nptr<Player>
{
    // Load and pin under one hold: DetachPlayer clears the pointer under the same lock and only then drops the
    // link's ref, so a player reachable here still carries that ref and TryAddRef cannot resurrect a dead object
    scoped_lock locker {_playerLinkLocker};

    return nptr<Player>(_player.load(std::memory_order_acquire)).try_hold_ref();
}

auto Critter::GetObserverPlayers() const -> vector<refcount_ptr<Player>>
{
    if (!GetMapId()) {
        // Nobody sees a critter that is still being loaded and has no group yet
        return _offMapGroup ? _offMapGroup->GetMemberPlayers(this) : vector<refcount_ptr<Player>> {};
    }

    vector<refcount_ptr<Player>> players {};
    players.reserve(_visibleCrWhoSeeMe.size());

    for (ptr<const Critter> cr : _visibleCrWhoSeeMe) {
        if (auto player {cr->GetPlayerForSend()}) {
            players.emplace_back(std::move(player).take_not_null());
        }
    }

    return players;
}

auto Critter::GetOfflineTime() const -> timespan
{
    return GetControlledByPlayer() && _player.load(std::memory_order_acquire) == nullptr ? _engine->GameTime.GetFrameTime() - _playerDetachTime : timespan::zero;
}

auto Critter::CheckFind(CritterFindType find_type) const noexcept -> bool
{
    if (find_type == CritterFindType::Any) {
        return true;
    }
    if (find_type == CritterFindType::Players) {
        return GetControlledByPlayer();
    }

    FO_VERIFY_AND_RETURN_VALUE(find_type == CritterFindType::NonPlayers, false, "Unknown critter find type", static_cast<int32_t>(find_type));
    return !GetControlledByPlayer();
}

void Critter::MarkIsForPlayer()
{
    FO_VERIFY_AND_THROW(!GetControlledByPlayer(), "Controlled by player is already set");

    refcount_nptr<Map> map {};

    if (GetMapId()) {
        map = GetParent<Map>();
        FO_VERIFY_AND_THROW(map, "Missing map instance");
    }

    SetControlledByPlayer(true);
    SetIsPlayerOffline(true);
    _playerDetachTime = _engine->GameTime.GetFrameTime();

    if (map) {
        map->RefreshCritterPlayerState(this);
    }
}

void Critter::UnmarkIsForPlayer()
{
    FO_VERIFY_AND_THROW(GetControlledByPlayer(), "Critter is not controlled by a player");
    FO_VERIFY_AND_THROW(!_player.load(std::memory_order_acquire), "Player is already set");

    refcount_nptr<Map> map {};

    if (GetMapId()) {
        map = GetParent<Map>();
        FO_VERIFY_AND_THROW(map, "Missing map instance");
    }

    SetControlledByPlayer(false);
    SetIsPlayerOffline(false);

    if (map) {
        map->RefreshCritterPlayerState(this);
    }
}

void Critter::AttachPlayer(ptr<Player> player)
{
    FO_VERIFY_AND_THROW(GetControlledByPlayer(), "Critter is not controlled by a player");
    FO_VERIFY_AND_THROW(!player->GetControlledCritter(), "Player already controls a critter");
    FO_VERIFY_AND_THROW(!_player.load(std::memory_order_acquire), "Player is already set");
    FO_VERIFY_AND_THROW(!player->GetViewMap(), "Player still has an active view map");
    WorldChangeBan::VerifyInactive();

    SyncContext::RetainEntityPairInCurrentChain(player, this);

    // Observers learn of the connection before the link, so the attaching player receives it with its critter
    SetIsPlayerOffline(false);

    // Owning publication (mirrors ServerEntity::SetParent): AddRef the new owner, then publish under the link
    // lock so an uncovered GetPlayerForSend can pin it before the detach path drops this link's ref
    player->AddRef();

    {
        scoped_lock locker {_playerLinkLocker};

        _player.store(player.get(), std::memory_order_release);
    }

    player->SetControlledCritter(this);

    // The handlers of these properties find the link whole
    player->SetLastControlledCritterId(GetId());
    player->SetControlledCritterId(GetId());
}

void Critter::DetachPlayer()
{
    FO_VERIFY_AND_THROW(GetControlledByPlayer(), "Critter is not controlled by a player");
    auto player {GetPlayerForSend()};
    FO_VERIFY_AND_THROW(player, "Missing required player");
    FO_VERIFY_AND_THROW(player->GetControlledCritter() == this, "Player does not control this critter");
    WorldChangeBan::VerifyInactive();

    // Each of the two may be covered through the other one only
    EnsureEntitySynced(this);
    EnsureEntitySynced(player);

    UnlinkPlayer(player);
    _playerDetachTime = _engine->GameTime.GetFrameTime();

    // The handlers of these properties find the two parted, and only the observers learn that the critter is offline: the
    // departing player is already unlinked
    SetIsPlayerOffline(true);
    player->SetControlledCritterId({});
}

void Critter::UnlinkPlayer(ptr<Player> player) noexcept
{
    player->ResetControlledCritter();

    {
        scoped_lock locker {_playerLinkLocker};

        _player.store(nullptr, std::memory_order_release);
    }

    // The reference of the link itself
    player->Release();
}

void Critter::SetMoving(refcount_ptr<MovingContext> moving)
{
    if (_moving) {
        _moving->Complete(MovingState::Stopped);
        _lastMoving = _moving;
        _lastMovingRevision = _movingRevision;
    }

    _moving = std::move(moving);
    _movingRevision = _engine->NextRevision();
    _placedByGame = false;
    RefreshMapMoveDestinations();
    SetMovingSpeed(numeric_cast<int32_t>(_moving->GetSpeed()));
}

void Critter::MarkMovingStartedByPlayer(ptr<const Player> player, uint32_t plan_seq, float32_t plan_distance_shift)
{
    FO_VERIFY_AND_THROW(_moving, "Critter has no movement to mark as started by its player");

    auto actor {player->GetControlledCritter()};
    FO_VERIFY_AND_THROW(actor, "Movement initiator has no controlled actor");

    _playerMovingRevision = _movingRevision;
    _playerMovingPlayerId = player->GetId();
    _playerMovingActorId = actor->GetId();
    _playerControlRevision = player->GetMovementControlRevision();
    _playerAttachmentRevision = actor->GetAttachmentRevision();
    _playerPlanSeq = plan_seq;
    _playerPlanDistanceShift = plan_distance_shift;
}

// Time the critter was brought ahead by was never seen walked. It is given back at a quarter of real time, so whatever
// a client claims, its critter gains no more than that on its speed once the allowance is spent
auto Critter::TakeMoveCatchUp(timespan time, timespan max_time, nanotime current_time) -> bool
{
    constexpr int32_t drain_divider {4};

    timespan drained {(current_time - _moveCatchUpTime).value() / drain_divider};
    timespan debt {_moveCatchUpDebt > drained ? _moveCatchUpDebt - drained : timespan::zero};

    if (debt + time > max_time) {
        return false;
    }

    _moveCatchUpDebt = debt + time;
    _moveCatchUpTime = current_time;
    return true;
}

void Critter::StopMoving(MovingState reason)
{
    // Transfer teardown stops movement after IsDestroying begins, too
    if (reason != MovingState::Success) {
        _playerMovingRevision = 0;
        _playerMovingPlayerId = {};
        _playerMovingActorId = {};
        _playerPlanSeq = 0;
    }
    if (reason != MovingState::Success && reason != MovingState::HexBusy) {
        _stopRevision = _engine->NextRevision();
    }

    // What the game does to a standing critter ends the time an order may be dated back into
    if (!_moving) {
        if (reason != MovingState::Success) {
            _standingSince = _engine->GameTime.GetFrameTime();
        }

        return;
    }

    _moving->Complete(reason);

    // The plan's clock may have come to this place some time ago: at its end, at its lease or where its player stopped
    nanotime current_time {_engine->GameTime.GetFrameTime()};
    timespan stood_time {_moving->GetUnheldElapsedTime(current_time) - std::min(_moving->GetElapsedTime(), _moving->GetWholeTime())};
    _standingSince = current_time - std::max(stood_time, timespan::zero);

    _lastMoving = _moving;
    _lastMovingRevision = _movingRevision;
    _moving.reset();
    _movingRevision = _engine->NextRevision();
    RefreshMapMoveDestinations();
    SetMovingSpeed(0);
}

void Critter::SetStandingSince(nanotime time)
{
    _standingSince = time;
}

void Critter::MarkPlacedByGame()
{
    _standingSince = _engine->GameTime.GetFrameTime();
    _placedByGame = true;
}

void Critter::UnmarkPlacedByGame()
{
    _placedByGame = false;
}

void Critter::SetReservedMoveDestination(optional<mpos> hex)
{
    // Finish handlers clear the reservation while the critter is being destroyed
    if (_reservedMoveDestination == hex) {
        return;
    }

    _reservedMoveDestination = hex;
    RefreshMapMoveDestinations();
}

void Critter::RefreshMapMoveDestinations()
{
    // Only critter cover may be held here, so the map is reached through its own index lock and not its entity lock
    if (auto map {GetParent<Map>()}) {
        map->SetCritterMoveDestinations(GetId(), GetMoveDestinations());
    }
}

void Critter::AddAttachedCritter(ptr<Critter> cr)
{
    vec_add_unique_value(_attachedCritters, cr.hold_ref());
}

void Critter::RemoveAttachedCritter(ptr<Critter> cr)
{
    vec_remove_unique_value(_attachedCritters, cr.hold_ref());
}

void Critter::AttachToCritter(ptr<Critter> cr)
{
    FO_TRACE_ZONE(Entity);

    FO_VERIFY_AND_THROW(!IsDestroyed(), "Cannot attach an already destroyed critter", GetId());
    FO_VERIFY_AND_THROW(!IsDestroying(), "Cannot attach a critter that is being destroyed", GetId());
    FO_VERIFY_AND_THROW(!cr->IsDestroyed(), "Cannot attach to an already destroyed critter", cr->GetId());
    FO_VERIFY_AND_THROW(!cr->IsDestroying(), "Cannot attach to a critter that is being destroyed", cr->GetId());
    FO_VERIFY_AND_THROW(cr != this, "Critter visibility cannot target itself");
    FO_VERIFY_AND_THROW(cr->GetMapId() == GetMapId(), "Critter belongs to a different map");
    FO_VERIFY_AND_THROW(!cr->GetIsAttached(), "Critter is already attached");
    FO_VERIFY_AND_THROW(!GetIsAttached(), "Is attached is already set");
    FO_VERIFY_AND_THROW(!HasAttachedCritters(), "Has attached critters is already set");
    WorldChangeBan::VerifyInactive();

    // A standing critter leaves its finished way too: from here on it is where the other one carries it
    StopMoving(MovingState::Stopped);

    // The master comes first, so the handlers of IsAttached find the whole pair
    SetAttachMaster(cr->GetId());
    cr->AddAttachedCritter(this);
    _attachmentRevision = _engine->NextRevision();
    SetIsAttached(true);

    SendAndBroadcast_Attachments();
    cr->SendAndBroadcast_Attachments();
}

void Critter::DetachFromCritter(bool publish)
{
    FO_TRACE_ZONE(Entity);

    FO_VERIFY_AND_THROW(GetIsAttached(), "Missing required is attached");
    FO_VERIFY_AND_THROW(GetAttachMaster(), "Missing required attach master");

    auto cr {_engine->EntityMngr.GetCritter(GetAttachMaster())};
    FO_VERIFY_AND_THROW(cr, "Attach master not found");

    // The pair may stand outside of a map, where its members have no common holder
    ValidateEntityAccess(cr);
    WorldChangeBan::VerifyInactive();

    cr->RemoveAttachedCritter(this);
    _attachmentRevision = _engine->NextRevision();
    _standingSince = _engine->GameTime.GetFrameTime();
    SetIsAttached(false);
    SetAttachMaster({});

    if (publish) {
        // A destroying endpoint is removed normally and cannot publish attachment snapshots
        if (!IsDestroying()) {
            SendAndBroadcast_Attachments();
        }
        if (!cr->IsDestroying()) {
            cr->SendAndBroadcast_Attachments();
        }
    }
}

void Critter::EnsureAttachmentSynced()
{
    if (GetIsAttached()) {
        auto master {_engine->EntityMngr.GetCritter(GetAttachMaster())};
        FO_VERIFY_AND_THROW(master, "Attach master not found");
        ValidateEntityAccess(master);
        EnsureEntitySynced(master);
    }

    for (auto& attached_cr : _attachedCritters) {
        ValidateEntityAccess(attached_cr);
        EnsureEntitySynced(attached_cr);
    }
}

void Critter::MoveAttachedCritters()
{
    FO_TRACE_ZONE(Map);

    // Reached from MapManager::Transfer on a destroying critter as well: its IsDestroyed-only guard lets such
    // a critter through during the transfer/destroy cascade
    if (!GetMapId()) {
        return;
    }

    // Sync position
    auto map {require_refcount_ptr(GetParent<Map>())};

    vector<pair<refcount_ptr<Critter>, mpos>> moved_critters {};

    auto new_hex {GetHex()};
    auto new_hex_offset {GetHexOffset()};
    auto dir {GetDir()};

    auto this_ref_holder {refcount_ptr<Critter>::from_addref(this)};
    auto attached {copy_hold_ref(GetAttachedCritters())};

    // Offset and hex setters and the callbacks below may run scripts that move the master or detach and destroy
    // riders, or destroy the map. The map lock covers only the critters that the map still lists
    auto is_on_map {[&map](ptr<const Critter> cr) { return !map->IsDestroyed() && map->GetCritter(cr->GetId()) == cr; }};
    auto is_master_in_place {[this, &is_on_map, new_hex] { return is_on_map(this) && GetHex() == new_hex; }};
    auto is_rider {[this, &is_on_map](ptr<const Critter> cr) { return is_on_map(cr) && cr->GetIsAttached() && cr->GetAttachMaster() == GetId(); }};

    for (ptr<Critter> cr : attached) {
        if (!is_master_in_place()) {
            break;
        }
        if (!is_rider(cr)) {
            continue;
        }

        cr->SetHexOffset(new_hex_offset);

        auto hex {cr->GetHex()};

        if (hex != new_hex && is_master_in_place() && is_rider(cr)) {
            map->MoveCritterOnField(cr, new_hex);

            // Riders moved before a failure still need their trigger and visibility callbacks below
            if (is_rider(cr) && cr->GetHex() == new_hex) {
                moved_critters.emplace_back(cr.hold_ref(), hex);
            }
        }
    }

    // Callbacks time
    for (auto& [cr, prev_hex] : moved_critters) {
        if (!is_on_map(cr)) {
            continue;
        }

        map->VerifyTrigger(cr, prev_hex, new_hex, dir);

        if (!is_on_map(cr)) {
            continue;
        }

        _engine->MapMngr.ProcessVisibleEntities(cr);
    }
}

void Critter::ClearVisibleEnitites()
{
    FO_TRACE_ZONE(Map);

    FO_VERIFY_AND_THROW(GetMapId(), "Entity has no map id");

    while (!_visibleCrWhoSeeMe.empty()) {
        auto cr {_visibleCrWhoSeeMe.front()};
        bool del_ok {RemoveVisibleCritter(cr)};
        FO_STRONG_ASSERT(del_ok, "Failed to remove visible critter");
        cr->Send_RemoveCritter(this);
    }
    while (!_visibleCr.empty()) {
        auto cr {_visibleCr.front()};
        bool del_ok2 {cr->RemoveVisibleCritter(this)};
        FO_STRONG_ASSERT(del_ok2, "Failed to remove self from visible critter");
    }

    _visibleItems.clear();

    FO_STRONG_ASSERT(_visibleCrWhoSeeMe.empty(), "Visible cr who see me must be empty before this operation");
    FO_STRONG_ASSERT(_visibleCrWhoSeeMeMap.empty(), "Visible cr who see me map must be empty before this operation");
    FO_STRONG_ASSERT(_visibleCr.empty(), "Visible cr must be empty before this operation");
    FO_STRONG_ASSERT(_visibleCrMap.empty(), "Visible cr map must be empty before this operation");
    FO_STRONG_ASSERT(_visibleCrModes.empty(), "Visible cr modes must be empty before this operation");
    FO_STRONG_ASSERT(_visibleItems.empty(), "Visible items must be empty before this operation");
}

auto Critter::IsSeeCritter(ident_t cr_id) const -> bool
{
    if (!GetMapId()) {
        FO_VERIFY_AND_THROW(_offMapGroup, "Critter has no off-map group");
        auto members {_offMapGroup->GetMembers()};
        return cr_id != GetId() && std::ranges::any_of(members, [&cr_id](const auto& other) { return other->GetId() == cr_id; });
    }

    if (_visibleCrMap.count(cr_id) != 0) {
        return true;
    }

    return false;
}

auto Critter::GetCritter(ident_t cr_id, CritterSeeType see_type) -> refcount_nptr<Critter>
{
    if (!GetMapId()) {
        FO_VERIFY_AND_THROW(_offMapGroup, "Critter has no off-map group");
        auto members {_offMapGroup->GetMembers()};
        auto it {std::ranges::find_if(members, [&cr_id](const auto& other) { return other->GetId() == cr_id; })};

        if (it != members.end() && cr_id != GetId()) {
            return std::move(*it);
        }

        return nullptr;
    }

    if (see_type == CritterSeeType::WhoSeeMe || see_type == CritterSeeType::Any) {
        auto it {_visibleCrWhoSeeMeMap.find(cr_id)};

        if (it != _visibleCrWhoSeeMeMap.end()) {
            return it->second.hold_ref();
        }
    }

    if (see_type == CritterSeeType::WhoISee || see_type == CritterSeeType::Any) {
        auto it {_visibleCrMap.find(cr_id)};

        if (it != _visibleCrMap.end()) {
            return it->second.hold_ref();
        }
    }

    return nullptr;
}

auto Critter::GetCritters(CritterSeeType see_type, CritterFindType find_type) -> vector<refcount_ptr<Critter>>
{
    if (!GetMapId()) {
        FO_VERIFY_AND_THROW(_offMapGroup, "Critter has no off-map group");
        auto critters {_offMapGroup->GetMembers()};
        std::erase_if(critters, [this](const refcount_ptr<Critter>& other) { return other == this; });
        return critters;
    }

    return vec_transform(GetCrittersOnMap(see_type, find_type), [](ptr<Critter> cr) { return cr.hold_ref(); });
}

auto Critter::GetCrittersOnMap(CritterSeeType see_type, CritterFindType find_type) -> vector<ptr<Critter>>
{
    FO_VERIFY_AND_THROW(GetMapId(), "Critter is not on a map", GetId());

    if (see_type == CritterSeeType::WhoSeeMe && find_type == CritterFindType::Any) {
        return _visibleCrWhoSeeMe;
    }
    if (see_type == CritterSeeType::WhoISee && find_type == CritterFindType::Any) {
        return _visibleCr;
    }

    vector<ptr<Critter>> critters {};

    if (see_type == CritterSeeType::Any) {
        critters.reserve(_visibleCrWhoSeeMe.size() + _visibleCr.size());
    }
    else if (see_type == CritterSeeType::WhoSeeMe) {
        critters.reserve(_visibleCrWhoSeeMe.size());
    }
    else if (see_type == CritterSeeType::WhoISee) {
        critters.reserve(_visibleCr.size());
    }

    if (see_type == CritterSeeType::WhoSeeMe || see_type == CritterSeeType::Any) {
        for (ptr<Critter> cr : _visibleCrWhoSeeMe) {
            if (cr->CheckFind(find_type)) {
                critters.emplace_back(cr);
            }
        }
    }

    if (see_type == CritterSeeType::WhoISee || see_type == CritterSeeType::Any) {
        for (ptr<Critter> cr : _visibleCr) {
            if (cr->CheckFind(find_type)) {
                // Both passes use the same filter. A mutual observer already occupies its reverse-list position
                if (see_type == CritterSeeType::Any && _visibleCrWhoSeeMeMap.count(cr->GetId()) != 0) {
                    continue;
                }

                critters.emplace_back(cr);
            }
        }
    }

    return critters;
}

auto Critter::GetOffMapGroup() -> vector<refcount_ptr<Critter>>
{
    // The DestroyCritter -> TransferOffMap cascade unhooks a destroying critter into a new off-map group and
    // reads it here (MapManager::Transfer), so this runs while IsDestroying
    FO_VERIFY_AND_THROW(!GetMapId(), "Map id is already set");
    FO_VERIFY_AND_THROW(_offMapGroup, "Critter has no off-map group");

    return _offMapGroup->GetMembers();
}

auto Critter::GetOffMapGroupIds(uint64_t& revision) const -> vector<ident_t>
{
    // A caller preparing the cover for a destroy enumerates the group of a critter that is already being
    // destroyed, exactly like GetOffMapGroup above
    revision = 0;

    if (!_offMapGroup) {
        return {};
    }

    return _offMapGroup->GetMemberIds(revision);
}

auto Critter::GetVisibleCritterMode(ident_t cr_id) const noexcept -> CritterVisibilityMode
{
    auto it {_visibleCrModes.find(cr_id)};
    return it != _visibleCrModes.end() ? it->second : CritterVisibilityMode::None;
}

void Critter::SetVisibleCritterMode(ident_t cr_id, CritterVisibilityMode mode) noexcept
{
    if (mode == CritterVisibilityMode::None) {
        _visibleCrModes.erase(cr_id);
    }
    else {
        _visibleCrModes[cr_id] = mode;
    }
}

auto Critter::AddVisibleCritter(ptr<Critter> cr, CritterVisibilityMode mode) -> bool
{
    FO_VERIFY_AND_THROW(GetMapId(), "Entity has no map id");
    FO_VERIFY_AND_THROW(cr != this, "Critter visibility cannot target itself");
    FO_VERIFY_AND_THROW(cr->GetId() != GetId(), "Critter visibility target has the same id as source");
    FO_VERIFY_AND_THROW(cr->GetParent() == GetParent(), "Critter belongs to a different map");
    FO_VERIFY_AND_THROW(mode != CritterVisibilityMode::None, "Critter visibility mode is not set");

    if (_visibleCrWhoSeeMeMap.count(cr->GetId()) != 0) {
        return false;
    }

    _visibleCrWhoSeeMeMap.emplace(cr->GetId(), cr);
    bool inserted {cr->_visibleCrMap.emplace(GetId(), this).second};
    FO_STRONG_ASSERT(inserted, "Visible critter graph asymmetry on add", GetId(), cr->GetId());

    cr->_visibleCrModes[GetId()] = mode;
    _visibleCrWhoSeeMe.emplace_back(cr);
    cr->_visibleCr.emplace_back(this);

    return true;
}

auto Critter::RemoveVisibleCritter(ptr<Critter> cr) -> bool
{
    FO_VERIFY_AND_THROW(GetMapId(), "Entity has no map id");
    FO_VERIFY_AND_THROW(cr != this, "Critter visibility cannot target itself");
    FO_VERIFY_AND_THROW(cr->GetId() != GetId(), "Critter visibility target has the same id as source");
    FO_VERIFY_AND_THROW(cr->GetParent() == GetParent(), "Critter belongs to a different map");

    auto it_map {_visibleCrWhoSeeMeMap.find(cr->GetId())};

    if (it_map == _visibleCrWhoSeeMeMap.end()) {
        return false;
    }

    _visibleCrWhoSeeMeMap.erase(it_map);

    auto it_map2 {cr->_visibleCrMap.find(GetId())};
    FO_STRONG_ASSERT(it_map2 != cr->_visibleCrMap.end(), "Lookup failed in critter visible cr map");
    cr->_visibleCrMap.erase(it_map2);

    cr->_visibleCrModes.erase(GetId());

    auto it {std::ranges::find(_visibleCrWhoSeeMe, cr)};
    FO_STRONG_ASSERT(it != _visibleCrWhoSeeMe.end(), "Lookup failed in visible cr who see me");
    _visibleCrWhoSeeMe.erase(it);

    auto it2 {std::ranges::find(cr->_visibleCr, this)};
    FO_STRONG_ASSERT(it2 != cr->_visibleCr.end(), "Lookup failed in critter visible cr");
    cr->_visibleCr.erase(it2);

    return true;
}

auto Critter::AddVisibleItem(ident_t item_id) noexcept -> bool
{
    return _visibleItems.emplace(item_id).second;
}

auto Critter::RemoveVisibleItem(ident_t item_id) noexcept -> bool
{
    return _visibleItems.erase(item_id) != 0;
}

auto Critter::CheckVisibleItem(ident_t item_id) const noexcept -> bool
{
    return _visibleItems.count(item_id) != 0;
}

auto Critter::CanSeeItemOnMap(ptr<const Item> item) const -> bool
{
    // Event-driven loops may query after either entity is destroyed
    if (IsDestroyed() || item->IsDestroyed()) {
        return false;
    }
    if (item->GetOwnership() != ItemOwnership::MapHex) {
        return false;
    }
    if (!GetMapId() || item->GetMapId() != GetMapId()) {
        return false;
    }

    auto map {require_refcount_ptr(GetParent<Map>())};

    return _engine->Hooks.CheckItemVisibility(map, this, item);
}

void Critter::ChangeDir(mdir dir)
{
    // MapManager::AddCritterToMap sets a critter's facing during the transfer/destroy cascade (past an
    // IsDestroyed-only guard), so this can run while the critter is IsDestroying
    SetDir(dir);
}

void Critter::SetItem(ptr<Item> item)
{
    item->SetParent(this);
    vec_add_unique_value(_invItems, item);
}

void Critter::RemoveItem(ptr<Item> item)
{
    vec_remove_unique_value(_invItems, item);
    item->SetParent(nullptr);
}

auto Critter::GetInvItem(ident_t item_id) noexcept -> nptr<Item>
{
    for (ptr<Item> item : _invItems) {
        if (item->GetId() == item_id) {
            return item;
        }
    }

    return nullptr;
}

auto Critter::GetInvItems() noexcept -> vector<ptr<Item>>
{
    return _invItems;
}

auto Critter::GetInvItems() const noexcept -> vector<ptr<const Item>>
{
    vector<ptr<const Item>> result {};
    result.reserve(_invItems.size());

    for (ptr<const Item> item : _invItems) {
        result.emplace_back(item);
    }

    return result;
}

auto Critter::HasItems() const noexcept -> bool
{
    return !_invItems.empty();
}

auto Critter::GetMapSpectators() -> vector<refcount_ptr<Player>>
{
    auto map {GetParent<Map>()};

    if (map) {
        return map->GetSpectatorPlayersForSend(GetId(), GetHex());
    }

    return {};
}

auto Critter::GetBroadcastRecipients(nptr<const Player> ignore_player) -> small_vector<refcount_ptr<Player>, 8>
{
    auto spectators {GetMapSpectators()};

    small_vector<refcount_ptr<Player>, 8> recipients {};
    recipients.reserve(_visibleCrWhoSeeMe.size() + spectators.size());

    for (ptr<Critter> cr : _visibleCrWhoSeeMe) {
        if (auto player {cr->GetPlayerForSend()}; player && player != ignore_player) {
            recipients.emplace_back(std::move(player).take_not_null());
        }
    }

    for (refcount_ptr<Player> player : spectators) {
        if (player != ignore_player) {
            recipients.emplace_back(std::move(player));
        }
    }

    return recipients;
}

void Critter::Broadcast_Property(NetProperty type, ptr<const Property> prop, ptr<const ServerEntity> entity)
{
    FO_TRACE_ZONE(Entity);

    // The final viewer state push may fire during teardown.
    // GetBroadcastRecipients and Send_Property tolerate that state
    for (refcount_ptr<Player> player : GetBroadcastRecipients()) {
        player->Send_Property(type, prop, entity);
    }
}

void Critter::Broadcast_RemoteCall(hstring name, const_span<uint8_t> data)
{
    FO_TRACE_ZONE(Entity);

    for (refcount_ptr<Player> player : GetBroadcastRecipients()) {
        player->Send_RemoteCall(name, data);
    }
}

void Critter::Broadcast_Dir()
{
    FO_TRACE_ZONE(Map);

    for (refcount_ptr<Player> player : GetBroadcastRecipients()) {
        player->Send_Dir(this);
    }
}

void Critter::Broadcast_Teleport(mpos to_hex)
{
    FO_TRACE_ZONE(Map);

    for (refcount_ptr<Player> player : GetBroadcastRecipients()) {
        player->Send_Teleport(this, to_hex);
    }
}

void Critter::Broadcast_Inventory()
{
    FO_TRACE_ZONE(Entity);

    // The owner knows every item and hears about each change separately
    auto observers {GetBroadcastRecipients(GetPlayerForSend())};

    if (observers.empty()) {
        return;
    }

    auto inv_items {copy_hold_ref(_invItems)};
    vector<ptr<const Item>> visible_items {};

    for (ptr<const Item> item : inv_items) {
        if (item->CanSendItem(true)) {
            visible_items.emplace_back(item);
        }
    }

    for (refcount_ptr<Player> player : observers) {
        player->Send_Inventory(this, visible_items);
    }
}

void Critter::SendAndBroadcast(nptr<const Player> ignore_player, const function<void(ptr<Player>)>& player_callback)
{
    FO_TRACE_ZONE(Entity);

    if (auto self_player {_player.load(std::memory_order_acquire)}; self_player && self_player != ignore_player) {
        player_callback(self_player);
    }

    for (refcount_ptr<Player> player : GetBroadcastRecipients(ignore_player)) {
        player_callback(player);
    }
}

void Critter::SendAndBroadcast_Moving()
{
    FO_TRACE_ZONE(Map);

    Send_Moving(this);

    for (refcount_ptr<Player> player : GetBroadcastRecipients()) {
        player->Send_Moving(this);
    }
}

void Critter::SendAndBroadcast_Attachments()
{
    FO_TRACE_ZONE(Entity);

    if (!GetMapId() && _offMapGroup) {
        auto own_player {GetPlayerForSend()};

        if (own_player) {
            own_player->Send_Attachments(this, this);
        }

        _offMapGroup->BroadcastAttachments(this, own_player);
        return;
    }

    Send_Attachments(this);

    for (refcount_ptr<Player> player : GetBroadcastRecipients()) {
        player->Send_Attachments(this);
    }
}

void Critter::Send_Property(NetProperty type, ptr<const Property> prop, ptr<const ServerEntity> entity)
{
    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_Property(type, prop, entity);
    }
}

void Critter::Send_Moving(ptr<const Critter> from_cr)
{
    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_Moving(from_cr);
    }
}

void Critter::Send_MovingSpeed(ptr<const Critter> from_cr)
{
    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_MovingSpeed(from_cr);
    }
}

void Critter::Send_Dir(ptr<const Critter> from_cr)
{
    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_Dir(from_cr);
    }
}

void Critter::Send_AddCritter(ptr<const Critter> cr)
{
    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_AddCritter(cr);
    }
}

void Critter::Send_RemoveCritter(ptr<const Critter> cr)
{
    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_RemoveCritter(cr);
    }
}

void Critter::Send_CritterVisibilityMode(ptr<const Critter> cr, CritterVisibilityMode mode)
{
    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_CritterVisibilityMode(cr, mode);
    }
}

void Critter::Send_LoadMap(nptr<const Map> map)
{
    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_LoadMap(map);
    }
}

void Critter::Send_AddItemOnMap(ptr<const Item> item)
{
    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_AddItemOnMap(item);
    }
}

void Critter::Send_RemoveItemFromMap(ptr<const Item> item)
{
    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_RemoveItemFromMap(item);
    }
}

void Critter::Send_ChosenAddItem(ptr<const Item> item)
{
    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_ChosenAddItem(item);
    }
}

void Critter::Send_ChosenRemoveItem(ptr<const Item> item)
{
    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_ChosenRemoveItem(item);
    }
}

void Critter::Send_Teleport(ptr<const Critter> cr, mpos to_hex)
{
    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_Teleport(cr, to_hex);
    }
}

void Critter::Send_TimeSync()
{
    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_TimeSync();
    }
}

void Critter::Send_InfoMessage(EngineInfoMessage info_message, string_view extra_text)
{
    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_InfoMessage(info_message, extra_text);
    }
}

void Critter::Send_PlaceToGameComplete()
{
    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_PlaceToGameComplete();
    }
}

void Critter::Send_SomeItems(const_span<ptr<const Item>> items, bool owned, bool with_inner_entities, const any_t& context_param)
{
    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_SomeItems(items, owned, with_inner_entities, context_param);
    }
}

void Critter::Send_Attachments(ptr<const Critter> from_cr)
{
    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_Attachments(from_cr);
    }
}

auto OffMapGroup::GetMembers() const -> vector<refcount_ptr<Critter>>
{
    shared_lock lock {_lock};

    return _members;
}

auto OffMapGroup::GetMemberIds(uint64_t& revision) const -> vector<ident_t>
{
    shared_lock lock {_lock};

    vector<ident_t> ids {};
    ids.reserve(_members.size());

    for (ptr<const Critter> member : _members) {
        ids.emplace_back(member->GetId());
    }

    revision = _revision;

    return ids;
}

auto OffMapGroup::GetMemberPlayers(ptr<const Critter> except_cr) const -> vector<refcount_ptr<Player>>
{
    shared_lock lock {_lock};

    vector<refcount_ptr<Player>> players {};
    players.reserve(_members.size());

    for (ptr<const Critter> member : _members) {
        if (member == except_cr) {
            continue;
        }
        if (auto player {member->GetPlayerForSend()}) {
            players.emplace_back(std::move(player).take_not_null());
        }
    }

    return players;
}

void OffMapGroup::AddMember(ptr<Critter> cr, uint64_t revision)
{
    scoped_lock lock {_lock};

    vec_add_unique_value(_members, cr.hold_ref());
    _revision = revision;
}

void OffMapGroup::RemoveMember(ptr<Critter> cr, uint64_t revision)
{
    scoped_lock lock {_lock};

    vec_remove_unique_value(_members, cr.hold_ref());
    _revision = revision;
}

void OffMapGroup::BroadcastAttachments(ptr<const Critter> from_cr, nptr<const Player> ignore_player) const
{
    // Keep membership stable until enqueue, before a departing member can send its next map load
    shared_lock lock {_lock};

    small_vector<refcount_ptr<Player>, 8> recipients {};

    for (ptr<const Critter> member : _members) {
        auto player {member->GetPlayerForSend()};

        if (!player || player == ignore_player) {
            continue;
        }
        if (std::ranges::any_of(recipients, [&player](const refcount_ptr<Player>& recipient) { return recipient == player; })) {
            continue;
        }

        player->Send_Attachments(from_cr, member);
        recipients.emplace_back(std::move(player).take_not_null());
    }
}

FO_END_NAMESPACE
