// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "EntityProperties.h"
#include "EntityProtos.h"
#include "EntitySync.h"
#include "Geometry.h"
#include "Movement.h"
#include "ServerEntity.h"

FO_BEGIN_NAMESPACE

class Player;
class MapManager;
class Item;
class Map;
class Location;
class OffMapGroup;

class Critter final : public ServerEntity, public EntityWithProto, public CritterProperties
{
public:
    Critter() = delete;
    Critter(ptr<ServerEngine> engine, ident_t id, ptr<const ProtoCritter> proto, nptr<const Properties> props = nullptr) noexcept;
    Critter(const Critter&) = delete;
    Critter(Critter&&) noexcept = delete;
    auto operator=(const Critter&) = delete;
    auto operator=(Critter&&) noexcept = delete;
    ~Critter() override;

    [[nodiscard]] auto GetName() const noexcept -> string_view override;
    [[nodiscard]] auto HasPlayer() const noexcept -> bool;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetPlayer() const noexcept -> nptr<const Player>;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetPlayer() noexcept -> nptr<Player>;
    [[nodiscard]] refcount_nptr<Player> GetPlayerForSend() const noexcept FO_TSA_EXCLUDES(_playerLinkLocker);
    // The players whose critters see this one, pinned because its lock does not cover them
    [[nodiscard]] auto GetObserverPlayers() const -> vector<refcount_ptr<Player>>;
    [[nodiscard]] auto GetSyncWidenEntity() noexcept -> refcount_nptr<ServerEntity> override;
    [[nodiscard]] auto GetSyncWidenEntity() const noexcept -> refcount_nptr<const ServerEntity> override;
    [[nodiscard]] auto GetOfflineTime() const -> timespan;
    [[nodiscard]] auto CheckFind(CritterFindType find_type) const noexcept -> bool;
    [[nodiscard]] auto HasItems() const noexcept -> bool;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetInvItem(ident_t item_id) noexcept -> nptr<Item>;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetInvItems() noexcept -> vector<ptr<Item>>;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetInvItems() const noexcept -> vector<ptr<const Item>>;
    [[nodiscard]] auto GetVisibleItems() const noexcept -> const unordered_set<ident_t>&;
    [[nodiscard]] auto IsSeeItem(ident_t item_id) const noexcept -> bool;
    [[nodiscard]] auto IsSeeCritter(ident_t cr_id) const -> bool;
    // The members of an off-map group have no common lock, so what may name one of them is pinned
    [[nodiscard]] auto GetCritter(ident_t cr_id, CritterSeeType see_type) -> refcount_nptr<Critter>;
    [[nodiscard]] auto GetCritters(CritterSeeType see_type, CritterFindType find_type) -> vector<refcount_ptr<Critter>>;
    [[nodiscard]] auto GetOffMapGroup() -> vector<refcount_ptr<Critter>>;
    // The visible critters of the map alone, which its lock covers
    [[nodiscard]] auto GetCrittersOnMap(CritterSeeType see_type, CritterFindType find_type) -> vector<ptr<Critter>>;
    [[nodiscard]] auto GetOffMapGroupIds(uint64_t& revision) const -> vector<ident_t>;
    [[nodiscard]] auto GetRawOffMapGroup() -> shared_ptr<OffMapGroup>&;
    [[nodiscard]] auto IsMoving() const noexcept -> bool;
    [[nodiscard]] auto HasMovementObservers() -> bool;
    [[nodiscard]] auto GetMovingRevision() const noexcept -> uint64_t;
    // Changes with every stop the game makes, of a standing critter too. The end of a way and a blocked hex leave it alone
    [[nodiscard]] auto GetStopRevision() const noexcept -> uint64_t { return _stopRevision; }
    [[nodiscard]] auto GetLastMovingRevision() const noexcept -> uint64_t;
    [[nodiscard]] auto GetMoving() const noexcept -> nptr<const MovingContext>;
    [[nodiscard]] auto GetMoving() noexcept -> nptr<MovingContext>;
    [[nodiscard]] auto GetMovingContext() const noexcept -> nptr<const MovingContext>;
    [[nodiscard]] auto GetMovingContext() noexcept -> nptr<MovingContext>;
    [[nodiscard]] auto GetMovingState() const noexcept -> MovingState;
    [[nodiscard]] auto GetReservedMoveDestination() const noexcept -> optional<mpos>;
    [[nodiscard]] auto GetMoveDestinations() const -> small_vector<mpos, 2>;
    [[nodiscard]] auto GetFinishedPlayerMoving() noexcept -> nptr<MovingContext>;
    [[nodiscard]] auto GetMovingOrFinished() noexcept -> nptr<MovingContext>;
    [[nodiscard]] auto GetPlayerPlanMoving(uint32_t plan_seq) noexcept -> nptr<MovingContext>;
    [[nodiscard]] auto GetPlayerPlanDistanceShift() const noexcept -> float32_t { return _playerPlanDistanceShift; }
    [[nodiscard]] auto GetPlayerMovingPlayerId() const noexcept -> ident_t { return _playerMovingPlayerId; }
    [[nodiscard]] auto GetStandingSince() const noexcept -> nanotime { return _standingSince; }
    // Whether the game has put a standing critter where it is, on the map it was on already
    [[nodiscard]] auto IsPlacedByGame() const noexcept -> bool { return _placedByGame; }
    [[nodiscard]] auto GetAttachmentRevision() const noexcept -> uint64_t { return _attachmentRevision; }
    [[nodiscard]] auto IsPlayerMovementOwner(ptr<const Player> player) const -> bool;
    [[nodiscard]] auto IsMapTransfersLocked() const noexcept -> bool;
    // Changes with every lock, so whoever holds one learns that somebody has locked the transfers over it
    [[nodiscard]] auto GetMapTransfersLockRevision() const noexcept -> uint32_t { return _mapTransfersLockRevision; }
    [[nodiscard]] auto HasAttachedCritters() const noexcept -> bool;
    [[nodiscard]] auto GetAttachedCritters() noexcept -> span<refcount_ptr<Critter>>;
    [[nodiscard]] auto GetAttachedCritters() const noexcept -> const_span<refcount_ptr<Critter>>;

    FO_LTA_BEFORE_DESTRUCTION auto AddVisibleCritter(ptr<Critter> cr, CritterVisibilityMode mode) -> bool;
    auto GetVisibleCritterMode(ident_t cr_id) const noexcept -> CritterVisibilityMode;
    void SetVisibleCritterMode(ident_t cr_id, CritterVisibilityMode mode) noexcept;
    auto RemoveVisibleCritter(ptr<Critter> cr) -> bool;
    auto AddVisibleItem(ident_t item_id) noexcept -> bool;
    auto RemoveVisibleItem(ident_t item_id) noexcept -> bool;
    auto CheckVisibleItem(ident_t item_id) const noexcept -> bool;
    auto CanSeeItemOnMap(ptr<const Item> item) const -> bool;

    FO_LTA_BEFORE_DESTRUCTION void MarkIsForPlayer();
    void UnmarkIsForPlayer();
    FO_LTA_BEFORE_DESTRUCTION void SetMoving(refcount_ptr<MovingContext> moving);
    FO_LTA_BEFORE_DESTRUCTION void MarkMovingStartedByPlayer(ptr<const Player> player, uint32_t plan_seq, float32_t plan_distance_shift);
    auto TakeMoveCatchUp(timespan time, timespan max_time, nanotime current_time) -> bool;
    void StopMoving(MovingState reason = MovingState::Stopped);
    void SetStandingSince(nanotime time);
    void MarkPlacedByGame();
    void UnmarkPlacedByGame();
    void SetReservedMoveDestination(optional<mpos> hex);
    FO_LTA_BEFORE_DESTRUCTION void AttachPlayer(ptr<Player> player) FO_TSA_EXCLUDES(_playerLinkLocker);
    void DetachPlayer() FO_TSA_EXCLUDES(_playerLinkLocker);
    FO_LTA_BEFORE_DESTRUCTION void AttachToCritter(ptr<Critter> cr);
    void DetachFromCritter(bool publish = true);
    // Outside of a map nothing that covers a critter covers the others of its attachment, so whoever ends one takes the locks
    // of all of them before anything changes
    void EnsureAttachmentSynced();
    FO_LTA_RUNS_SCRIPTS void MoveAttachedCritters();
    FO_LTA_BEFORE_DESTRUCTION void AddAttachedCritter(ptr<Critter> cr);
    void RemoveAttachedCritter(ptr<Critter> cr);
    void ClearVisibleEnitites();
    FO_LTA_BEFORE_DESTRUCTION void SetItem(FO_LTA_BEFORE_DESTRUCTION ptr<Item> item);
    void RemoveItem(ptr<Item> item);
    void ChangeDir(mdir dir);
    void LockMapTransfers() noexcept;
    FO_LTA_ACCEPTS_DESTROYED void UnlockMapTransfers() noexcept;
    void ClearAllAssociations() noexcept FO_TSA_EXCLUDES(_playerLinkLocker);

    void Broadcast_Property(NetProperty type, ptr<const Property> prop, ptr<const ServerEntity> entity);
    FO_LTA_BEFORE_DESTRUCTION void Broadcast_RemoteCall(hstring name, const_span<uint8_t> data);
    void Broadcast_Dir();
    void Broadcast_Teleport(mpos to_hex);
    void Broadcast_Inventory();

    void SendAndBroadcast(FO_LTA_ACCEPTS_DESTROYED nptr<const Player> ignore_player, FO_LTA_NO_SCRIPTS FO_LTA_ACCEPTS_DESTROYED const function<void(ptr<Player>)>& player_callback);
    void SendAndBroadcast_Moving();
    FO_LTA_BEFORE_DESTRUCTION void SendAndBroadcast_Attachments();

    void Send_Property(NetProperty type, ptr<const Property> prop, ptr<const ServerEntity> entity);
    void Send_Moving(ptr<const Critter> from_cr);
    void Send_MovingSpeed(ptr<const Critter> from_cr);
    void Send_Dir(ptr<const Critter> from_cr);
    void Send_AddCritter(ptr<const Critter> cr);
    void Send_RemoveCritter(FO_LTA_ACCEPTS_DESTROYED ptr<const Critter> cr);
    void Send_CritterVisibilityMode(ptr<const Critter> cr, CritterVisibilityMode mode);
    void Send_LoadMap(nptr<const Map> map);
    void Send_AddItemOnMap(ptr<const Item> item);
    void Send_RemoveItemFromMap(FO_LTA_ACCEPTS_DESTROYED ptr<const Item> item);
    void Send_ChosenAddItem(ptr<const Item> item);
    void Send_ChosenRemoveItem(ptr<const Item> item);
    void Send_Teleport(ptr<const Critter> cr, mpos to_hex);
    void Send_TimeSync();
    void Send_InfoMessage(EngineInfoMessage info_message, string_view extra_text = "");
    void Send_PlaceToGameComplete();
    void Send_SomeItems(const_span<ptr<const Item>> items, bool owned, bool with_inner_entities, const any_t& context_param);
    void Send_Attachments(ptr<const Critter> from_cr);

    // Runs while this critter is being finished
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnFinish);
    // Runs when another critter enters this critter's current visibility set
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterAppeared, ptr<Critter> /*appearedCr*/);
    // Runs when another critter leaves this critter's current visibility set
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterDisappeared, ptr<Critter> /*disappearedCr*/);
    // Runs when `targetCr` remains visible but changes visibility mode for this critter
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterVisibilityModeChanged, ptr<Critter> /*targetCr*/, CritterVisibilityMode /*mode*/);
    // Runs when a map item enters this critter's visibility set; `dropper` is present for a direct critter drop
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnItemOnMapAppeared, ptr<Item> /*item*/, nptr<Critter> /*dropper*/);
    // Runs when a map item leaves this critter's visibility set; `picker` is present when a critter picks it up
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnItemOnMapDisappeared, ptr<Item> /*item*/, nptr<Critter> /*picker*/);
    // Runs when a still-visible map item's view-relevant state changes
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnItemOnMapChanged, ptr<Item> /*item*/);

private:
    auto GetMapSpectators() -> vector<refcount_ptr<Player>>;
    auto GetBroadcastRecipients(FO_LTA_ACCEPTS_DESTROYED nptr<const Player> ignore_player = nullptr) -> small_vector<refcount_ptr<Player>, 8>;
    void UnlinkPlayer(ptr<Player> player) noexcept FO_TSA_EXCLUDES(_playerLinkLocker);
    void RefreshMapMoveDestinations();

    // Changes whenever a movement plan starts or stops; the last one keeps the value the most recently stopped plan had
    uint64_t _movingRevision {};
    uint64_t _lastMovingRevision {};
    uint64_t _stopRevision {};
    uint64_t _playerMovingRevision {};
    ident_t _playerMovingPlayerId {};
    ident_t _playerMovingActorId {};
    uint64_t _playerControlRevision {};
    uint64_t _playerAttachmentRevision {};
    uint64_t _attachmentRevision {};

    // The player's plan number and the distance added by bridging its start or removed by joining its prefix
    uint32_t _playerPlanSeq {};
    float32_t _playerPlanDistanceShift {};
    timespan _moveCatchUpDebt {};
    nanotime _moveCatchUpTime {};
    // When a standing critter came to its place, by walking there or by being put there
    nanotime _standingSince {};
    bool _placedByGame {};
    refcount_nptr<MovingContext> _moving {};
    refcount_nptr<MovingContext> _lastMoving {};
    // A script-owned move destination that the map index reports beside the end hex of the active movement
    optional<mpos> _reservedMoveDestination {};
    mutable atomic_mutex _playerLinkLocker {};
    FO_LTA_PROVIDES_COVER std::atomic<Player*> _player {};
    nanotime _playerDetachTime {};
    vector<refcount_ptr<Critter>> _attachedCritters {};
    FO_LTA_PROVIDES_COVER vector<ptr<Item>> _invItems {};
    FO_LTA_HOLDER_COVER vector<ptr<Critter>> _visibleCrWhoSeeMe {};
    FO_LTA_HOLDER_COVER vector<ptr<Critter>> _visibleCr {};
    FO_LTA_HOLDER_COVER unordered_map<ident_t, ptr<Critter>> _visibleCrWhoSeeMeMap {};
    FO_LTA_HOLDER_COVER unordered_map<ident_t, ptr<Critter>> _visibleCrMap {};
    unordered_map<ident_t, CritterVisibilityMode> _visibleCrModes {};
    unordered_set<ident_t> _visibleItems {};
    shared_ptr<OffMapGroup> _offMapGroup {};
    int32_t _lockMapTransfers {};
    uint32_t _mapTransfersLockRevision {};
    EntityLock _ownedLock {this};
};

// Members are separate entity-lock roots, so a join under one member's cover races a read under another's and
// the internal lock is what makes both safe; the engine-unique revision lets a caller prove what it covered is current
class OffMapGroup final
{
public:
    OffMapGroup() = default;
    OffMapGroup(const OffMapGroup&) = delete;
    OffMapGroup(OffMapGroup&&) noexcept = delete;
    auto operator=(const OffMapGroup&) = delete;
    auto operator=(OffMapGroup&&) noexcept = delete;
    ~OffMapGroup() = default;

    [[nodiscard]] auto GetMembers() const -> vector<refcount_ptr<Critter>>;
    [[nodiscard]] auto GetMemberIds(uint64_t& revision) const -> vector<ident_t>;
    [[nodiscard]] auto GetMemberPlayers(ptr<const Critter> except_cr) const -> vector<refcount_ptr<Player>>;

    void AddMember(ptr<Critter> cr, uint64_t revision);
    void RemoveMember(ptr<Critter> cr, uint64_t revision);
    void BroadcastAttachments(ptr<const Critter> from_cr, nptr<const Player> ignore_player) const;

private:
    // Declared before the state it guards so it outlives it
    mutable shared_mutex _lock {};
    vector<refcount_ptr<Critter>> _members FO_TSA_GUARDED_BY(_lock) {};
    uint64_t _revision FO_TSA_GUARDED_BY(_lock) {};
};

FO_END_NAMESPACE
