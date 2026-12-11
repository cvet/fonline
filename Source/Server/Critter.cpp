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

auto CheckItemVisibilityHook(ptr<const ServerEngine>, ptr<const Map>, ptr<const Critter>, ptr<const Item>) -> bool;

Critter::Critter(ptr<ServerEngine> engine, ident_t id, ptr<const ProtoCritter> proto, nptr<const Properties> props) noexcept :
    ServerEntity(engine, id, engine->GetPropertyRegistrar(ENTITY_TYPE_NAME), props ? props : nptr<const Properties> {proto->GetProperties()}, proto->GetProperties()),
    EntityWithProto(proto),
    CritterProperties(*GetInitRef())
{
    FO_VALIDATE_ENTITY(NONE);
    SetEntityLock(&_ownedLock);
}

Critter::~Critter()
{
    FO_VALIDATE_ENTITY(NONE);

    FO_VERIFY_AND_CONTINUE(!_player.load(std::memory_order_relaxed), "Server critter still has player during destruction", GetId());
    FO_VERIFY_AND_CONTINUE(_invItems.empty(), "Server critter has inventory items during destruction", GetId(), _invItems.size());
    FO_VERIFY_AND_CONTINUE(_attachedCritters.empty(), "Server critter has attached critters during destruction", GetId(), _attachedCritters.size());
    FO_VERIFY_AND_CONTINUE(!_globalMapGroup, "Server critter still has global map group during destruction", GetId());
    FO_VERIFY_AND_CONTINUE(_visibleCrWhoSeeMe.empty(), "Server critter has reverse visible critters during destruction", GetId(), _visibleCrWhoSeeMe.size());
    FO_VERIFY_AND_CONTINUE(_visibleCr.empty(), "Server critter has visible critters during destruction", GetId(), _visibleCr.size());
    FO_VERIFY_AND_CONTINUE(_visibleCrWhoSeeMeMap.empty(), "Server critter has reverse visible critter map entries during destruction", GetId(), _visibleCrWhoSeeMeMap.size());
    FO_VERIFY_AND_CONTINUE(_visibleCrMap.empty(), "Server critter has visible critter map entries during destruction", GetId(), _visibleCrMap.size());
    FO_VERIFY_AND_CONTINUE(_visibleCrModes.empty(), "Server critter has visible critter modes during destruction", GetId(), _visibleCrModes.size());
    FO_VERIFY_AND_CONTINUE(_visibleCrGroup1.empty(), "Server critter has visible critter group1 entries during destruction", GetId(), _visibleCrGroup1.size());
    FO_VERIFY_AND_CONTINUE(_visibleCrGroup2.empty(), "Server critter has visible critter group2 entries during destruction", GetId(), _visibleCrGroup2.size());
    FO_VERIFY_AND_CONTINUE(_visibleCrGroup3.empty(), "Server critter has visible critter group3 entries during destruction", GetId(), _visibleCrGroup3.size());
    FO_VERIFY_AND_CONTINUE(_visibleItems.empty(), "Server critter has visible items during destruction", GetId(), _visibleItems.size());
    FO_VERIFY_AND_CONTINUE(_lockMapTransfers == 0, "Server critter has locked map transfers during destruction", GetId(), _lockMapTransfers);
}

void Critter::ClearAllAssociations() noexcept
{
    FO_VALIDATE_ENTITY(NONE);

    // The player link is the only owning one here; the rest borrow entities the entity manager owns
    nptr<Player> player {};

    {
        scoped_lock locker {_playerLinkLocker};

        player = nptr<Player> {_player.exchange(nullptr, std::memory_order_acq_rel)};
    }

    if (player) {
        player->Release();
    }

    _invItems.clear();
    _attachedCritters.clear();
    _globalMapGroup.reset();
    _visibleCrWhoSeeMe.clear();
    _visibleCr.clear();
    _visibleCrWhoSeeMeMap.clear();
    _visibleCrMap.clear();
    _visibleCrModes.clear();
    _visibleCrGroup1.clear();
    _visibleCrGroup2.clear();
    _visibleCrGroup3.clear();
    _visibleItems.clear();
}

auto Critter::GetRawGlobalMapGroup() -> shared_ptr<GlobalMapGroup>&
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _globalMapGroup;
}

void Critter::LockMapTransfers() noexcept
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    _lockMapTransfers++;
}

void Critter::UnlockMapTransfers() noexcept
{
    // NOT NOT_DESTROYED: teardown events may destroy this ref-held critter before scope_exit balances the counter.
    // The destructor requires _lockMapTransfers == 0
    FO_VALIDATE_ENTITY(LOCKED);
    _lockMapTransfers--;
}

auto Critter::HasPlayer() const noexcept -> bool
{
    FO_VALIDATE_ENTITY(NONE);
    return _player.load(std::memory_order_acquire) != nullptr;
}

auto Critter::GetPlayer() const noexcept -> nptr<const Player>
{
    FO_VALIDATE_ENTITY(NONE);
    return nptr<const Player>(_player.load(std::memory_order_acquire));
}

auto Critter::GetPlayer() noexcept -> nptr<Player>
{
    FO_VALIDATE_ENTITY(NONE);
    return nptr<Player>(_player.load(std::memory_order_acquire));
}

auto Critter::GetVisibleItems() const noexcept -> const unordered_set<ident_t>&
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _visibleItems;
}

auto Critter::IsSeeItem(ident_t item_id) const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _visibleItems.contains(item_id);
}

auto Critter::IsMoving() const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return !!_moving;
}

auto Critter::GetMovingRevision() const noexcept -> uint64_t
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _movingRevision;
}

auto Critter::GetLastMovingRevision() const noexcept -> uint64_t
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _lastMovingRevision;
}

auto Critter::GetMoving() const noexcept -> nptr<const MovingContext>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _moving;
}

auto Critter::GetMoving() noexcept -> nptr<MovingContext>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _moving;
}

auto Critter::GetMovingContext() const noexcept -> nptr<const MovingContext>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _moving ? nptr<const MovingContext> {_moving} : nptr<const MovingContext> {_lastMoving};
}

auto Critter::GetMovingContext() noexcept -> nptr<MovingContext>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _moving ? nptr<MovingContext> {_moving} : nptr<MovingContext> {_lastMoving};
}

auto Critter::GetMovingState() const noexcept -> MovingState
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _moving ? MovingState::InProgress : (_lastMoving ? _lastMoving->GetCompleteReason() : MovingState::Success);
}

auto Critter::GetReservedMoveDestination() const noexcept -> optional<mpos>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _reservedMoveDestination;
}

auto Critter::GetMoveDestinations() const -> small_vector<mpos, 2>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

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
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    if (_moving || !_lastMoving || _playerMovingRevision == 0 || _lastMovingRevision != _playerMovingRevision) {
        return {};
    }
    if (_lastMoving->GetCompleteReason() != MovingState::Success) {
        return {};
    }

    return _lastMoving;
}

// The plan the controlling player started under this number, while the critter still walks it
auto Critter::GetPlayerPlanMoving(uint32_t plan_seq) noexcept -> nptr<MovingContext>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    if (!_moving || plan_seq == 0 || _playerPlanSeq != plan_seq || _playerMovingRevision != _movingRevision) {
        return {};
    }

    return _moving;
}

auto Critter::IsPlayerMovementOwner(ptr<const Player> player) const -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    ValidateEntityAccess(player);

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
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _lockMapTransfers != 0;
}

auto Critter::HasAttachedCritters() const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return !_attachedCritters.empty();
}

auto Critter::GetAttachedCritters() noexcept -> span<ptr<Critter>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _attachedCritters;
}

auto Critter::GetAttachedCritters() const noexcept -> const_span<ptr<Critter>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _attachedCritters;
}

auto Critter::GetName() const noexcept -> string_view
{
    FO_VALIDATE_ENTITY(NONE);

    // Pinned rather than read raw: a concurrent DetachPlayer would otherwise free the player while GetName
    // reads its string. The view stays borrowed from the player, so callers must consume it before returning
    if (auto player {GetPlayerForSend()}) {
        return player->GetName();
    }

    return _proto->GetName();
}

auto Critter::GetSyncWidenEntity() noexcept -> refcount_nptr<ServerEntity>
{
    FO_VALIDATE_ENTITY(NONE);
    return GetPlayerForSend();
}

auto Critter::GetSyncWidenEntity() const noexcept -> refcount_nptr<const ServerEntity>
{
    FO_VALIDATE_ENTITY(NONE);
    return GetPlayerForSend();
}

auto Critter::GetPlayerForSend() const noexcept -> refcount_nptr<Player>
{
    FO_VALIDATE_ENTITY(NONE);

    // Load and pin under one hold: DetachPlayer clears the pointer under the same lock and only then drops the
    // link's ref, so a player reachable here still carries that ref and TryAddRef cannot resurrect a dead object
    scoped_lock locker {_playerLinkLocker};

    return nptr<Player>(_player.load(std::memory_order_acquire)).try_hold_ref();
}

auto Critter::GetOfflineTime() const -> timespan
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    return GetControlledByPlayer() && _player.load(std::memory_order_acquire) == nullptr ? _engine->GameTime.GetFrameTime() - _playerDetachTime : timespan::zero;
}

auto Critter::IsAlive() const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return GetCondition() == CritterCondition::Alive;
}

auto Critter::IsDead() const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return GetCondition() == CritterCondition::Dead;
}

auto Critter::IsKnockout() const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return GetCondition() == CritterCondition::Knockout;
}

auto Critter::CheckFind(CritterFindType find_type) const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    if (find_type == CritterFindType::Any) {
        return true;
    }
    if (is_enum_set(find_type, CritterFindType::Players) && !GetControlledByPlayer()) {
        return false;
    }
    if (is_enum_set(find_type, CritterFindType::Npc) && GetControlledByPlayer()) {
        return false;
    }
    if (is_enum_set(find_type, CritterFindType::NonDead) && IsDead()) {
        return false;
    }
    if (is_enum_set(find_type, CritterFindType::Dead) && !IsDead()) {
        return false;
    }

    return true;
}

void Critter::MarkIsForPlayer()
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    FO_VERIFY_AND_THROW(!GetControlledByPlayer(), "Controlled by player is already set");

    refcount_nptr<Map> map {};

    if (GetMapId()) {
        map = GetParent<Map>();
        FO_VERIFY_AND_THROW(map, "Missing map instance");
        ValidateEntityAccess(map);
    }

    SetControlledByPlayer(true);
    _playerDetachTime = _engine->GameTime.GetFrameTime();

    if (map) {
        map->RefreshCritterPlayerState(this);
    }
}

void Critter::UnmarkIsForPlayer()
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    FO_VERIFY_AND_THROW(GetControlledByPlayer(), "Critter is not controlled by a player");
    FO_VERIFY_AND_THROW(!_player.load(std::memory_order_acquire), "Player is already set");

    refcount_nptr<Map> map {};

    if (GetMapId()) {
        map = GetParent<Map>();
        FO_VERIFY_AND_THROW(map, "Missing map instance");
        ValidateEntityAccess(map);
    }

    SetControlledByPlayer(false);

    if (map) {
        map->RefreshCritterPlayerState(this);
    }
}

void Critter::AttachPlayer(ptr<Player> player)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    FO_VERIFY_AND_THROW(GetControlledByPlayer(), "Critter is not controlled by a player");
    ValidateEntityAccess(player);
    FO_VERIFY_AND_THROW(!player->GetControlledCritterId(), "Player already controls a critter");
    FO_VERIFY_AND_THROW(!_player.load(std::memory_order_acquire), "Player is already set");
    FO_VERIFY_AND_THROW(!player->GetViewMap(), "Player still has an active view map");

    // Owning publication (mirrors ServerEntity::SetParent): AddRef the new owner, then publish under the link
    // lock so an uncovered GetPlayerForSend can pin it before the detach path drops this link's ref
    player->AddRef();

    {
        scoped_lock locker {_playerLinkLocker};

        _player.store(player.get(), std::memory_order_release);
    }

    player->SetControlledCritterId(GetId());
    player->SetLastControlledCritterId(GetId());
    player->SetControlledCritter(this);
}

void Critter::DetachPlayer()
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    FO_VERIFY_AND_THROW(GetControlledByPlayer(), "Critter is not controlled by a player");
    nptr<Player> player {_player.load(std::memory_order_acquire)};
    FO_VERIFY_AND_THROW(player, "Missing required player");
    ValidateEntityAccess(player);
    FO_VERIFY_AND_THROW(player->GetControlledCritterId() == GetId(), "Player controlled critter id does not match this critter");

    player->SetControlledCritterId({});
    player->SetControlledCritter(nullptr);

    {
        scoped_lock locker {_playerLinkLocker};

        _player.store(nullptr, std::memory_order_release);
    }

    player->Release();
    _playerDetachTime = _engine->GameTime.GetFrameTime();
}

void Critter::SetMoving(refcount_ptr<MovingContext> moving)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

    if (_moving) {
        _moving->Complete(MovingState::Stopped);
        _lastMoving = _moving;
        _lastMovingRevision = _movingRevision;
    }

    _moving = std::move(moving);
    _movingRevision = _engine->NextRevision();
    RefreshMapMoveDestinations();
    SetMovingSpeed(numeric_cast<int32_t>(_moving->GetSpeed()));
}

void Critter::MarkMovingStartedByPlayer(ptr<const Player> player, uint32_t plan_seq, float32_t plan_distance_shift)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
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

void Critter::StopMoving(MovingState reason)
{
    // NOT NOT_DESTROYING: transfer teardown stops movement after IsDestroying begins
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    if (reason != MovingState::Success) {
        _playerMovingRevision = 0;
        _playerMovingPlayerId = {};
        _playerMovingActorId = {};
        _playerPlanSeq = 0;
    }

    if (!_moving) {
        return;
    }

    _moving->Complete(reason);
    _lastMoving = _moving;
    _lastMovingRevision = _movingRevision;
    _moving.reset();
    _movingRevision = _engine->NextRevision();
    RefreshMapMoveDestinations();
    SetMovingSpeed(0);
}

void Critter::SetReservedMoveDestination(optional<mpos> hex)
{
    // NOT NOT_DESTROYING: finish handlers clear the reservation while the critter is being destroyed
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    if (_reservedMoveDestination == hex) {
        return;
    }

    _reservedMoveDestination = hex;
    RefreshMapMoveDestinations();
}

void Critter::RefreshMapMoveDestinations()
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    // Only critter cover may be held here, so the map is reached through its own index lock and not its entity lock
    if (auto map {GetParent<Map>()}) {
        map->SetCritterMoveDestinations(GetId(), GetMoveDestinations());
    }
}

void Critter::AddAttachedCritter(ptr<Critter> cr)
{
    // Adds a child into the holder's owned _attachedCritters list (torn down during destruction), so the
    // holder must not be mid-destruction. The only caller (AttachToCritter) already guards both ends
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    vec_add_unique_value(_attachedCritters, cr);
}

void Critter::RemoveAttachedCritter(ptr<Critter> cr)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    vec_remove_unique_value(_attachedCritters, cr);
}

void Critter::AttachToCritter(ptr<Critter> cr)
{
    FO_TRACE_ZONE(Entity);

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Cannot attach an already destroyed critter", GetId());
    FO_VERIFY_AND_THROW(!IsDestroying(), "Cannot attach a critter that is being destroyed", GetId());
    FO_VERIFY_AND_THROW(!cr->IsDestroyed(), "Cannot attach to an already destroyed critter", cr->GetId());
    FO_VERIFY_AND_THROW(!cr->IsDestroying(), "Cannot attach to a critter that is being destroyed", cr->GetId());
    FO_VERIFY_AND_THROW(cr != this, "Critter visibility cannot target itself");
    FO_VERIFY_AND_THROW(cr->GetMapId() == GetMapId(), "Critter belongs to a different map");
    FO_VERIFY_AND_THROW(!cr->GetIsAttached(), "Critter is already attached");
    FO_VERIFY_AND_THROW(!GetIsAttached(), "Is attached is already set");
    FO_VERIFY_AND_THROW(!HasAttachedCritters(), "Has attached critters is already set");

    if (IsMoving()) {
        StopMoving(MovingState::Stopped);
    }

    cr->AddAttachedCritter(this);
    _attachmentRevision = _engine->NextRevision();
    SetIsAttached(true);
    SetAttachMaster(cr->GetId());

    SendAndBroadcast_Attachments();
    cr->SendAndBroadcast_Attachments();
}

void Critter::DetachFromCritter()
{
    FO_TRACE_ZONE(Entity);

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    FO_VERIFY_AND_THROW(GetIsAttached(), "Missing required is attached");
    FO_VERIFY_AND_THROW(GetAttachMaster(), "Missing required attach master");

    auto cr {_engine->EntityMngr.GetCritter(GetAttachMaster())};
    FO_VERIFY_AND_THROW(cr, "Attach master not found");

    cr->RemoveAttachedCritter(this);
    _attachmentRevision = _engine->NextRevision();
    SetIsAttached(false);
    SetAttachMaster({});

    // A destroying endpoint is removed normally and cannot publish attachment snapshots
    if (!IsDestroying()) {
        SendAndBroadcast_Attachments();
    }
    if (!cr->IsDestroying()) {
        cr->SendAndBroadcast_Attachments();
    }
}

void Critter::MoveAttachedCritters()
{
    FO_TRACE_ZONE(Map);

    // NOT NOT_DESTROYING: reached from MapManager::Transfer on a destroying critter (its IsDestroyed-only guard
    // lets an IsDestroying critter through during the transfer/destroy cascade)
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    if (!GetMapId()) {
        return;
    }

    // Sync position
    auto map {require_refcount_ptr(GetParent<Map>())};

    vector<pair<refcount_ptr<Critter>, mpos>> moved_critters {};

    auto new_hex {GetHex()};
    auto new_hex_offset {GetHexOffset()};

    auto this_ref_holder {refcount_ptr<Critter>::from_addref(this)};
    auto attached {copy_hold_ref(GetAttachedCritters())};

    // Offset and hex setters may run scripts that move the master or detach and destroy riders
    auto is_master_in_place {[this, map, new_hex] { return !IsDestroyed() && !map->IsDestroyed() && GetMapId() == map->GetId() && GetHex() == new_hex; }};
    auto is_rider {[this, map](ptr<const Critter> cr) { return !cr->IsDestroyed() && cr->GetIsAttached() && cr->GetAttachMaster() == GetId() && cr->GetMapId() == map->GetId(); }};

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
    auto map_ref_holder {map};
    auto dir {GetDir()};

    auto is_cr_valid {[](ptr<const Critter> checked_cr, ptr<const Map> checked_map) {
        if (checked_cr->IsDestroyed() || checked_map->IsDestroyed()) {
            return false;
        }
        if (checked_cr->GetMapId() != checked_map->GetId()) {
            return false;
        }

        return true;
    }};

    for (auto& [cr, prev_hex] : moved_critters) {
        if (!is_cr_valid(cr, map)) {
            continue;
        }

        map->VerifyTrigger(cr, prev_hex, new_hex, dir);

        if (!is_cr_valid(cr, map)) {
            continue;
        }

        _engine->MapMngr.ProcessVisibleCritters(cr);

        if (!is_cr_valid(cr, map)) {
            continue;
        }

        _engine->MapMngr.ProcessVisibleItems(cr);
    }
}

void Critter::ClearVisibleEnitites()
{
    FO_TRACE_ZONE(Map);

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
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

    _visibleCrGroup1.clear();
    _visibleCrGroup2.clear();
    _visibleCrGroup3.clear();

    _visibleItems.clear();

    FO_STRONG_ASSERT(_visibleCrWhoSeeMe.empty(), "Visible cr who see me must be empty before this operation");
    FO_STRONG_ASSERT(_visibleCrWhoSeeMeMap.empty(), "Visible cr who see me map must be empty before this operation");
    FO_STRONG_ASSERT(_visibleCr.empty(), "Visible cr must be empty before this operation");
    FO_STRONG_ASSERT(_visibleCrMap.empty(), "Visible cr map must be empty before this operation");
    FO_STRONG_ASSERT(_visibleCrModes.empty(), "Visible cr modes must be empty before this operation");
    FO_STRONG_ASSERT(_visibleCrGroup1.empty(), "Visible cr group1 must be empty before this operation");
    FO_STRONG_ASSERT(_visibleCrGroup2.empty(), "Visible cr group2 must be empty before this operation");
    FO_STRONG_ASSERT(_visibleCrGroup3.empty(), "Visible cr group3 must be empty before this operation");
    FO_STRONG_ASSERT(_visibleItems.empty(), "Visible items must be empty before this operation");
}

auto Critter::IsSeeCritter(ident_t cr_id) const -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

    if (!GetMapId()) {
        FO_VERIFY_AND_THROW(_globalMapGroup, "Critter has no global map group");
        vector<ptr<Critter>> members {_globalMapGroup->GetMembers()};
        auto it {std::ranges::find_if(members, [&cr_id](ptr<Critter> other) { return other->GetId() == cr_id; })};
        return it != members.end() && cr_id != GetId();
    }

    if (_visibleCrMap.count(cr_id) != 0) {
        return true;
    }

    return false;
}

auto Critter::GetCritter(ident_t cr_id, CritterSeeType see_type) -> nptr<Critter>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

    if (!GetMapId()) {
        FO_VERIFY_AND_THROW(_globalMapGroup, "Critter has no global map group");
        vector<ptr<Critter>> members {_globalMapGroup->GetMembers()};
        auto it {std::ranges::find_if(members, [&cr_id](ptr<Critter> other) { return other->GetId() == cr_id; })};

        if (it != members.end() && cr_id != GetId()) {
            return it->as_nptr();
        }

        return nullptr;
    }

    if (see_type == CritterSeeType::WhoSeeMe || see_type == CritterSeeType::Any) {
        auto it {_visibleCrWhoSeeMeMap.find(cr_id)};

        if (it != _visibleCrWhoSeeMeMap.end()) {
            return it->second;
        }
    }

    if (see_type == CritterSeeType::WhoISee || see_type == CritterSeeType::Any) {
        auto it {_visibleCrMap.find(cr_id)};

        if (it != _visibleCrMap.end()) {
            return it->second;
        }
    }

    return nullptr;
}

auto Critter::GetCritters(CritterSeeType see_type, CritterFindType find_type) -> vector<ptr<Critter>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    if (!GetMapId()) {
        FO_VERIFY_AND_THROW(_globalMapGroup, "Critter has no global map group");
        vector<ptr<Critter>> critters {_globalMapGroup->GetMembers()};
        vec_remove_unique_value(critters, this);
        return critters;
    }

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
                if (see_type == CritterSeeType::Any && std::ranges::find(critters, cr) != critters.end()) {
                    continue;
                }

                critters.emplace_back(cr);
            }
        }
    }

    return critters;
}

auto Critter::GetGlobalMapGroup() -> vector<ptr<Critter>>
{
    // NOT NOT_DESTROYING: the DestroyCritter -> TransferToGlobal cascade unhooks a destroying critter onto the
    // global map and reads its group here (MapManager::Transfer), so this runs while IsDestroying
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    FO_VERIFY_AND_THROW(!GetMapId(), "Map id is already set");
    FO_VERIFY_AND_THROW(_globalMapGroup, "Critter has no global map group");

    return _globalMapGroup->GetMembers();
}

auto Critter::GetGlobalMapGroupIds(uint64_t& revision) const -> vector<ident_t>
{
    // NOT NOT_DESTROYING: a caller preparing the cover for a destroy enumerates the group of a critter that is
    // already being destroyed, exactly like GetGlobalMapGroup above
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    revision = 0;

    if (!_globalMapGroup) {
        return {};
    }

    return _globalMapGroup->GetMemberIds(revision);
}

auto GlobalMapGroup::GetMembers() const -> vector<ptr<Critter>>
{
    shared_lock lock {_lock};

    return _members;
}

auto GlobalMapGroup::GetMemberIds(uint64_t& revision) const -> vector<ident_t>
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

void GlobalMapGroup::AddMember(ptr<Critter> cr)
{
    scoped_lock lock {_lock};

    vec_add_unique_value(_members, cr);
    _revision++;
}

void GlobalMapGroup::RemoveMember(ptr<Critter> cr)
{
    scoped_lock lock {_lock};

    vec_remove_unique_value(_members, cr);
    _revision++;
}

void GlobalMapGroup::BroadcastAttachments(ptr<const Critter> from_cr, nptr<const Player> ignore_player) const
{
    // Keep membership stable until enqueue, before a departing member can send its next map load
    shared_lock lock {_lock};

    small_vector<refcount_ptr<Player>, 8> recipients {};

    for (ptr<Critter> member : _members) {
        auto player {member->GetPlayerForSend()};

        if (!player || player == ignore_player) {
            continue;
        }
        if (std::ranges::any_of(recipients, [&player](const auto& recipient) { return recipient == player; })) {
            continue;
        }

        player->Send_Attachments(from_cr, member);
        recipients.emplace_back(std::move(player).take_not_null());
    }
}

auto Critter::GetVisibleCritterMode(ident_t cr_id) const noexcept -> CritterVisibilityMode
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    auto it {_visibleCrModes.find(cr_id)};
    return it != _visibleCrModes.end() ? it->second : CritterVisibilityMode::None;
}

void Critter::SetVisibleCritterMode(ident_t cr_id, CritterVisibilityMode mode) noexcept
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    if (mode == CritterVisibilityMode::None) {
        _visibleCrModes.erase(cr_id);
    }
    else {
        _visibleCrModes[cr_id] = mode;
    }
}

auto Critter::AddVisibleCritter(ptr<Critter> cr, CritterVisibilityMode mode) -> bool
{
    // Visibility links mutate storage owned by both critters, so neither endpoint may be destroying
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    FO_VERIFY_AND_THROW(GetMapId(), "Entity has no map id");
    FO_VERIFY_AND_THROW(cr != this, "Critter visibility cannot target itself");
    FO_VERIFY_AND_THROW(cr->GetId() != GetId(), "Critter visibility target has the same id as source");
    FO_VERIFY_AND_THROW(cr->GetMapId() == GetMapId(), "Critter belongs to a different map");
    FO_VERIFY_AND_THROW(mode != CritterVisibilityMode::None, "Critter visibility mode is not set");
    ValidateEntityAccess(cr);

    bool inserted {_visibleCrWhoSeeMeMap.emplace(cr->GetId(), cr).second};

    if (!inserted) {
        return false;
    }

    bool inserted2 {cr->_visibleCrMap.emplace(GetId(), this).second};
    FO_STRONG_ASSERT(inserted2, "Visible critter graph asymmetry on add", GetId(), cr->GetId());

    cr->_visibleCrModes[GetId()] = mode;
    _visibleCrWhoSeeMe.emplace_back(cr);
    cr->_visibleCr.emplace_back(this);

    return true;
}

auto Critter::RemoveVisibleCritter(ptr<Critter> cr) -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    FO_VERIFY_AND_THROW(GetMapId(), "Entity has no map id");
    FO_VERIFY_AND_THROW(cr != this, "Critter visibility cannot target itself");
    FO_VERIFY_AND_THROW(cr->GetId() != GetId(), "Critter visibility target has the same id as source");
    FO_VERIFY_AND_THROW(cr->GetMapId() == GetMapId(), "Critter belongs to a different map");
    ValidateEntityAccess(cr);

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

auto Critter::AddCrIntoVisGroup1(ident_t cr_id) noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _visibleCrGroup1.emplace(cr_id).second;
}

auto Critter::AddCrIntoVisGroup2(ident_t cr_id) noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _visibleCrGroup2.emplace(cr_id).second;
}

auto Critter::AddCrIntoVisGroup3(ident_t cr_id) noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _visibleCrGroup3.emplace(cr_id).second;
}

auto Critter::RemoveCrFromVisGroup1(ident_t cr_id) noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _visibleCrGroup1.erase(cr_id) != 0;
}

auto Critter::RemoveCrFromVisGroup2(ident_t cr_id) noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _visibleCrGroup2.erase(cr_id) != 0;
}

auto Critter::RemoveCrFromVisGroup3(ident_t cr_id) noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _visibleCrGroup3.erase(cr_id) != 0;
}

auto Critter::AddVisibleItem(ident_t item_id) noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _visibleItems.emplace(item_id).second;
}

auto Critter::RemoveVisibleItem(ident_t item_id) noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _visibleItems.erase(item_id) != 0;
}

auto Critter::CheckVisibleItem(ident_t item_id) const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _visibleItems.count(item_id) != 0;
}

auto Critter::CanSeeItemOnMap(ptr<const Item> item) const -> bool
{
    // NOT NOT_DESTROYED/NOT_DESTROYING: event-driven loops may query after either entity is destroyed.
    // The check below reports false instead of asserting
    FO_VALIDATE_ENTITY(LOCKED);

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

    return CheckItemVisibilityHook(_engine, map, this, item);
}

void Critter::ChangeDir(mdir dir)
{
    // NOT NOT_DESTROYING: MapManager::AddCritterToMap sets a critter's facing during the transfer/destroy
    // cascade (past an IsDestroyed-only guard), so this can run while the critter is IsDestroying
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    SetDir(dir);
}

void Critter::SetItem(ptr<Item> item)
{
    // Adds a child item into the critter's owned inventory (_invItems) and parents it to this critter; the
    // inventory is torn down during destruction, so a critter mid-destruction must never gain new inventory
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

    vec_add_unique_value(_invItems, item);
    item->SetParent(this);
}

void Critter::RemoveItem(ptr<Item> item)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    vec_remove_unique_value(_invItems, item);
    item->SetParent(nullptr);
}

auto Critter::GetInvItem(ident_t item_id) noexcept -> nptr<Item>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    for (ptr<Item> item : _invItems) {
        if (item->GetId() == item_id) {
            return item;
        }
    }

    return nullptr;
}

auto Critter::GetInvItems() noexcept -> vector<ptr<Item>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    return _invItems;
}

auto Critter::GetInvItems() const noexcept -> vector<ptr<const Item>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    vector<ptr<const Item>> result {};
    result.reserve(_invItems.size());

    for (ptr<const Item> item : _invItems) {
        result.emplace_back(item);
    }

    return result;
}

auto Critter::HasItems() const noexcept -> bool
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return !_invItems.empty();
}

auto Critter::GetItemByPidInvPriority(hstring item_pid) -> nptr<Item>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    auto proto {_engine->GetProtoItem(item_pid)};
    FO_VERIFY_AND_THROW(proto, "Item proto not found", item_pid);

    // Prefer an item actually in the Inventory slot over one equipped elsewhere
    nptr<Item> another_slot {};

    for (auto& item : _invItems) {
        if (item->GetProtoId() == item_pid) {
            if (item->GetCritterSlot() == CritterItemSlot::Inventory) {
                return item.get();
            }

            another_slot = item.get();
        }
    }

    return another_slot;
}

auto Critter::GetInvItemBySlot(CritterItemSlot slot) noexcept -> nptr<Item>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    auto it {std::ranges::find_if(_invItems, [&](ptr<Item> item) noexcept -> bool { return item->GetCritterSlot() == slot; })};

    if (it == _invItems.end()) {
        return nullptr;
    }

    return it->as_nptr();
}

auto Critter::GetMapSpectators() -> vector<refcount_ptr<Player>>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    auto map {GetParent<Map>()};

    if (map) {
        return map->GetSpectatorPlayersForSend(GetId(), GetHex());
    }

    return {};
}

auto Critter::GetBroadcastRecipients(nptr<const Player> ignore_player) -> small_vector<refcount_ptr<Player>, 8>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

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

    // NOT NOT_DESTROYING: the final viewer state push may fire during teardown.
    // GetBroadcastRecipients and Send_Property tolerate that state
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    for (refcount_ptr<Player> player : GetBroadcastRecipients()) {
        player->Send_Property(type, prop, entity);
    }
}

void Critter::Broadcast_Action(CritterAction action, int32_t action_data, nptr<const Item> item)
{
    FO_TRACE_ZONE(Entity);

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    for (refcount_ptr<Player> player : GetBroadcastRecipients()) {
        player->Send_Action(this, action, action_data, item);
    }
}

void Critter::Broadcast_Dir()
{
    FO_TRACE_ZONE(Map);

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

    for (refcount_ptr<Player> player : GetBroadcastRecipients()) {
        player->Send_Dir(this);
    }
}

void Critter::Broadcast_Teleport(mpos to_hex)
{
    FO_TRACE_ZONE(Map);

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

    for (refcount_ptr<Player> player : GetBroadcastRecipients()) {
        player->Send_Teleport(this, to_hex);
    }
}

void Critter::SendAndBroadcast(nptr<const Player> ignore_player, const function<void(ptr<Player>)>& player_callback)
{
    FO_TRACE_ZONE(Entity);

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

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

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

    Send_Moving(this);

    for (refcount_ptr<Player> player : GetBroadcastRecipients()) {
        player->Send_Moving(this);
    }
}

void Critter::SendAndBroadcast_Action(CritterAction action, int32_t action_data, nptr<const Item> context_item)
{
    FO_TRACE_ZONE(Entity);

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

    Send_Action(this, action, action_data, context_item);

    for (refcount_ptr<Player> player : GetBroadcastRecipients()) {
        player->Send_Action(this, action, action_data, context_item);
    }
}

void Critter::SendAndBroadcast_MoveItem(nptr<const Item> item, CritterAction action, CritterItemSlot prev_slot)
{
    FO_TRACE_ZONE(Entity);

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    Send_MoveItem(this, item, action, prev_slot);

    for (refcount_ptr<Player> player : GetBroadcastRecipients()) {
        player->Send_MoveItem(this, item, action, prev_slot);
    }
}

void Critter::SendAndBroadcast_Attachments()
{
    FO_TRACE_ZONE(Entity);

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

    if (!GetMapId() && _globalMapGroup) {
        auto own_player {GetPlayerForSend()};

        if (own_player) {
            own_player->Send_Attachments(this, this);
        }

        _globalMapGroup->BroadcastAttachments(this, own_player);
        return;
    }

    Send_Attachments(this);

    for (refcount_ptr<Player> player : GetBroadcastRecipients()) {
        player->Send_Attachments(this);
    }
}

void Critter::Send_Property(NetProperty type, ptr<const Property> prop, ptr<const ServerEntity> entity)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(entity);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_Property(type, prop, entity);
    }
}

void Critter::Send_Moving(ptr<const Critter> from_cr)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(from_cr);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_Moving(from_cr);
    }
}

void Critter::Send_MovingSpeed(ptr<const Critter> from_cr)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(from_cr);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_MovingSpeed(from_cr);
    }
}

void Critter::Send_Dir(ptr<const Critter> from_cr)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(from_cr);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_Dir(from_cr);
    }
}

void Critter::Send_AddCritter(ptr<const Critter> cr)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(cr);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_AddCritter(cr);
    }
}

void Critter::Send_RemoveCritter(ptr<const Critter> cr)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(cr);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_RemoveCritter(cr);
    }
}

void Critter::Send_CritterVisibilityMode(ptr<const Critter> cr, CritterVisibilityMode mode)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(cr);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_CritterVisibilityMode(cr, mode);
    }
}

void Critter::Send_LoadMap(nptr<const Map> map)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(map);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_LoadMap(map);
    }
}

void Critter::Send_AddItemOnMap(ptr<const Item> item)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(item);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_AddItemOnMap(item);
    }
}

void Critter::Send_RemoveItemFromMap(ptr<const Item> item)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(item);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_RemoveItemFromMap(item);
    }
}

void Critter::Send_ChosenAddItem(ptr<const Item> item)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(item);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_ChosenAddItem(item);
    }
}

void Critter::Send_ChosenRemoveItem(ptr<const Item> item)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(item);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_ChosenRemoveItem(item);
    }
}

void Critter::Send_Teleport(ptr<const Critter> cr, mpos to_hex)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(cr);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_Teleport(cr, to_hex);
    }
}

void Critter::Send_TimeSync()
{
    FO_VALIDATE_ENTITY(NONE);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_TimeSync();
    }
}

void Critter::Send_InfoMessage(EngineInfoMessage info_message, string_view extra_text)
{
    FO_VALIDATE_ENTITY(NONE);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_InfoMessage(info_message, extra_text);
    }
}

void Critter::Send_Action(ptr<const Critter> from_cr, CritterAction action, int32_t action_data, nptr<const Item> context_item)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(from_cr);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_Action(from_cr, action, action_data, context_item);
    }
}

void Critter::Send_MoveItem(ptr<const Critter> from_cr, nptr<const Item> item, CritterAction action, CritterItemSlot prev_slot)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(from_cr);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_MoveItem(from_cr, item, action, prev_slot);
    }
}

void Critter::Send_PlaceToGameComplete()
{
    FO_VALIDATE_ENTITY(NONE);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_PlaceToGameComplete();
    }
}

void Critter::Send_SomeItems(const_span<ptr<const Item>> items, bool owned, bool with_inner_entities, const any_t& context_param)
{
    FO_VALIDATE_ENTITY(NONE);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_SomeItems(items, owned, with_inner_entities, context_param);
    }
}

void Critter::Send_Attachments(ptr<const Critter> from_cr)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(from_cr);

    if (auto player {_player.load(std::memory_order_acquire)}) {
        player->Send_Attachments(from_cr);
    }
}

FO_END_NAMESPACE
