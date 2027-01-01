// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "EntityProperties.h"
#include "EntityProtos.h"
#include "EntitySync.h"
#include "Geometry.h"
#include "MapLoader.h"
#include "ScriptSystem.h"
#include "ServerEntity.h"
#include "StaticMap.h"
#include "TwoDimensionalGrid.h"

FO_BEGIN_NAMESPACE

class Item;
class Critter;
class Map;
class Location;
class Player;

class FO_LTA_FIXED_HOLDER Map final : public ServerEntity, public EntityWithProto, public MapProperties
{
public:
    Map() = delete;
    Map(ptr<ServerEngine> engine, ident_t id, ptr<const ProtoMap> proto, shared_ptr<const StaticMap> static_map, nptr<const Properties> props = nullptr);
    Map(const Map&) = delete;
    Map(Map&&) noexcept = delete;
    auto operator=(const Map&) = delete;
    auto operator=(Map&&) noexcept = delete;
    ~Map() override;

    [[nodiscard]] auto GetName() const noexcept -> string_view override;
    [[nodiscard]] auto GetStaticMap() const noexcept -> ptr<const StaticMap>;
    [[nodiscard]] auto HoldStaticMap() const noexcept -> shared_ptr<const StaticMap>;
    [[nodiscard]] auto GetProtoMap() const noexcept -> ptr<const ProtoMap>;
    [[nodiscard]] FO_LTA_HOLDER_COVER auto GetLocation() noexcept -> nptr<Location>;
    [[nodiscard]] FO_LTA_HOLDER_COVER auto GetLocation() const noexcept -> nptr<const Location>;
    [[nodiscard]] auto IsHexMovable(mpos hex) const noexcept -> bool;
    [[nodiscard]] auto IsHexOffsetSettled(mpos hex, ipos16 hex_offset, int32_t multihex) const -> bool;
    [[nodiscard]] auto IsHexShootable(mpos hex) const noexcept -> bool;
    [[nodiscard]] auto IsHexesMovable(mpos hex, int32_t radius) const -> bool;
    [[nodiscard]] auto GetMovableHexesInSight(mpos origin, int32_t radius) const -> vector<mpos>;
    [[nodiscard]] auto HasPathfindingObstacle(mpos hex, nptr<const Critter> ignore_cr) const noexcept -> bool;
    [[nodiscard]] auto IsBlockItemOnHex(mpos hex) const noexcept -> bool;
    [[nodiscard]] auto IsTriggerItemOnHex(mpos hex) const noexcept -> bool;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetItem(ident_t item_id) noexcept -> nptr<Item>;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetItemOnHex(mpos hex, hstring item_pid, nptr<const Critter> picker) -> nptr<Item>;
    [[nodiscard]] auto HasItems() const noexcept -> bool;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetItems() noexcept -> span<ptr<Item>>;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetItems() const noexcept -> const_span<ptr<Item>>;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetItemsOnHex(mpos hex) noexcept -> vector<ptr<Item>>;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetItemsInRadius(mpos hex, int32_t radius) -> vector<ptr<Item>>;
    [[nodiscard]] auto GetTriggerItemsOnHex(mpos hex) noexcept -> vector<ptr<Item>>;
    [[nodiscard]] auto FindStartHex(mpos hex, int32_t multihex, int32_t seek_radius, bool skip_unsafe) const -> optional<mpos>;
    [[nodiscard]] auto IsCritterOnHex(mpos hex, CritterFindType find_type) const -> bool;
    [[nodiscard]] auto IsCritterOnHex(mpos hex, ptr<const Critter> cr) const -> bool;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetCritter(ident_t cr_id) noexcept -> nptr<Critter>;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetCritterOnHex(mpos hex, CritterFindType find_type) noexcept -> nptr<Critter>;
    [[nodiscard]] auto HasCritters() const noexcept -> bool;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetCritters() noexcept -> span<ptr<Critter>>;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetCritters() const noexcept -> const_span<ptr<Critter>>;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetCritters(CritterFindType find_type) -> vector<ptr<Critter>>;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetCrittersOnHex(mpos hex, CritterFindType find_type) -> vector<ptr<Critter>>;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetCrittersOnHex(mpos hex, CritterFindType find_type) const -> vector<ptr<const Critter>>;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetCrittersInRadius(mpos hex, int32_t radius, CritterFindType find_type) -> vector<ptr<Critter>>;
    [[nodiscard]] auto GetPlayerCritters() noexcept -> span<ptr<Critter>>;
    [[nodiscard]] auto GetPlayerCritters() const noexcept -> const_span<ptr<Critter>>;
    [[nodiscard]] auto GetNonPlayerCritters() noexcept -> span<ptr<Critter>>;
    [[nodiscard]] auto GetNonPlayerCritters() const noexcept -> const_span<ptr<Critter>>;
    [[nodiscard]] auto IsTriggerStaticItemOnHex(mpos hex) const noexcept -> bool;
    [[nodiscard]] auto GetSpectatorPlayersForSend() -> vector<refcount_ptr<Player>>;
    [[nodiscard]] auto GetSpectatorPlayersForSend(ident_t entity_id, mpos hex) -> vector<refcount_ptr<Player>>;
    [[nodiscard]] bool IsSpectatorEntityVisible(ident_t player_id, ident_t entity_id);
    [[nodiscard]] auto GetSpectatorCritterVisibility(ident_t player_id, ident_t critter_id) -> CritterVisibilityMode;
    [[nodiscard]] auto GetStaticItem(ident_t id) const noexcept -> nptr<const StaticItem>;
    [[nodiscard]] auto GetStaticItemOnHex(mpos hex, hstring pid) const noexcept -> nptr<const StaticItem>;
    [[nodiscard]] auto GetStaticItems() const noexcept -> const_span<refcount_ptr<const StaticItem>>;
    [[nodiscard]] auto GetStaticItems(hstring pid) const -> vector<refcount_ptr<const StaticItem>>;
    [[nodiscard]] auto GetStaticItemsOnHex(mpos hex) const noexcept -> const_span<refcount_ptr<const StaticItem>>;
    [[nodiscard]] auto GetStaticItemsInRadius(mpos hex, int32_t radius, hstring pid) const -> vector<refcount_ptr<const StaticItem>>;
    [[nodiscard]] auto GetTriggerStaticItemsOnHex(mpos hex) const noexcept -> const_span<refcount_ptr<const StaticItem>>;
    [[nodiscard]] auto HasStaticItem(ident_t static_item_id) const noexcept -> bool;
    [[nodiscard]] auto GetRuntimeStaticItems() const noexcept -> const_span<refcount_ptr<const StaticItem>>;
    [[nodiscard]] auto IsRuntimeStaticItem(ident_t static_item_id) const noexcept -> bool;
    [[nodiscard]] auto HasRemovedStaticItems() const noexcept -> bool;
    [[nodiscard]] auto IsGenerationLocked() const noexcept -> bool;
    [[nodiscard]] auto IsOutsideArea(mpos hex) const noexcept -> bool;
    [[nodiscard]] auto IsMoveDestination(mpos hex, CritterFindType find_type, nptr<const Critter> ignore_cr) const -> bool;

    void SetLocation(ptr<Location> loc);
    void LeaveLocation();
    void LockGeneration() noexcept;
    void UnlockGeneration() noexcept;
    auto RemoveStaticItem(ident_t static_item_id) -> bool;
    FO_LTA_BEFORE_DESTRUCTION void AddRuntimeStaticItems(span<refcount_ptr<StaticItem>> static_items);
    void RemoveRuntimeStaticItems(const unordered_set<ident_t>& static_item_ids);
    void RefreshRemovedStaticItems();
    FO_LTA_BEFORE_DESTRUCTION void AddCritter(ptr<Critter> cr);
    void RemoveCritter(ptr<Critter> cr);
    void SetCritterMoveDestinations(ident_t cr_id, small_vector<mpos, 2> hexes);
    void RefreshCritterPlayerState(ptr<Critter> cr);
    FO_LTA_BEFORE_DESTRUCTION void AddSpectatorPlayer(ptr<Player> player);
    void RemoveSpectatorPlayer(ptr<Player> player);
    FO_LTA_BEFORE_DESTRUCTION void SetSpectatorArea(ptr<Player> player, mpos hex, int32_t radius, nptr<Entity> context = nullptr);
    FO_LTA_BEFORE_DESTRUCTION void RefreshSpectatorVisibility(ptr<Player> player);
    void RefreshAreaSpectators(ptr<const Critter> cr, bool removed = false);
    void RefreshAreaSpectators(ptr<const Item> item, bool removed = false);
    void ValidateCanAddItem(ptr<const Item> item, mpos hex) const;
    FO_LTA_BEFORE_DESTRUCTION FO_LTA_RUNS_SCRIPTS void AddItem(ptr<Item> item, mpos hex, mdir dir, FO_LTA_ACCEPTS_DESTROYED nptr<Critter> dropper);
    FO_LTA_BEFORE_DESTRUCTION void SetItem(FO_LTA_BEFORE_DESTRUCTION ptr<Item> item);
    FO_LTA_RUNS_SCRIPTS void RemoveItem(ident_t item_id);
    FO_LTA_BEFORE_DESTRUCTION void RefreshItemFootprint(ptr<Item> item);
    void SendProperty(NetProperty type, ptr<const Property> prop, ptr<ServerEntity> entity);
    FO_LTA_RUNS_SCRIPTS void SendItemProperty(ptr<const Property> prop, ptr<Item> item);
    FO_LTA_RUNS_SCRIPTS void ChangeViewItem(ptr<Item> item);
    FO_LTA_BEFORE_DESTRUCTION void SetHexManualBlock(mpos hex, bool enable, bool full);
    FO_LTA_BEFORE_DESTRUCTION void AddCritterToField(ptr<Critter> cr);
    void RemoveCritterFromField(ptr<Critter> cr);
    void MoveCritterOnField(ptr<Critter> cr, mpos hex);
    void RecacheHexFlags(mpos hex);
    FO_LTA_RUNS_SCRIPTS void VerifyTrigger(ptr<Critter> cr, mpos from_hex, mpos to_hex, mdir dir);
    auto CheckGagItem(mpos hex, FO_LTA_NO_SCRIPTS const function<bool(ptr<const Item>)>& gag_callback) const -> bool;
    void ClearAllAssociations() noexcept;

    // Runs while this map is being finished
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnFinish);

private:
    // Shared between threads, so nothing in it changes once a spectator has it
    struct SpectatorArea
    {
        mpos Hex {};
        int32_t Radius {};
        refcount_nptr<Entity> Context {};
    };

    struct SpectatorSight
    {
        shared_ptr<const SpectatorArea> Area {};
        unordered_set<ident_t> VisibleEntities {};
        unordered_map<ident_t, CritterVisibilityMode> CritterModes {};
        bool RefreshPending {};
    };

    struct FO_LTA_ENTITY_STORAGE Field
    {
        bool HasCritter {};
        bool HasTriggerItem {};
        bool HasNoMoveItem {};
        bool HasNoShootItem {};
        bool MovableWithGag {};
        bool MoveBlocked {};
        bool ShootBlocked {};
        FO_LTA_PROVIDES_COVER vector<ptr<Critter>> Critters {};
        FO_LTA_PROVIDES_COVER vector<ptr<Item>> Items {};
        bool ManualBlock {};
        bool ManualBlockFull {};
    };

    auto CreateHexField(string_view grid_type) -> unique_ptr<TwoDimensionalGrid<Field, mpos, msize>>;
    auto GetStaticField(mpos hex) const noexcept -> const StaticMap::Field&;
    void RebuildStaticOverlay();
    void RefreshStaticFieldOverride(mpos hex);
    void RebuildVisibleStaticItems();

    void AddCritterToHexes(ptr<Critter> cr, mpos center_hex);
    void RemoveCritterFromHexes(ptr<Critter> cr, mpos center_hex);
    auto GetStaticItemHexes(ptr<const StaticItem> item) const -> vector<mpos>;
    auto GetLinkedStaticTriggers(ptr<const StaticItem> item) -> vector<ptr<const StaticItem>>;
    auto GetLinkedItemTriggers(ptr<Item> item) -> vector<ptr<Item>>;
    void RegisterItemFootprint(ptr<Item> item);
    void UnregisterItemFootprint(ptr<Item> item);
    void RecacheHexFlags(ptr<Field> field);
    FO_LTA_ACCEPTS_DESTROYED auto IsMapItemContextChanged(FO_LTA_ACCEPTS_DESTROYED ptr<const Item> item, ident_t map_id, mpos hex) const -> bool;
    auto GetSpectatorAreas() -> vector<pair<refcount_ptr<Player>, shared_ptr<const SpectatorArea>>>;
    nptr<SpectatorSight> FindSpectatorSight(ident_t player_id, const shared_ptr<const SpectatorArea>& area) FO_TSA_REQUIRES(_spectatorLock);
    auto HasSpectatorContextCover(const SpectatorArea& area) const -> bool;
    auto GetSpectatorCritterVisibility(const SpectatorArea& area, ptr<const Critter> cr) const -> CritterVisibilityMode;
    auto IsSpectatorItemVisible(const SpectatorArea& area, ptr<const Item> item) const -> bool;
    void ScheduleSpectatorRefresh(FO_LTA_ACCEPTS_DESTROYED ptr<Player> player, shared_ptr<const SpectatorArea> area);
    void ClearPendingRefresh(ident_t player_id, const shared_ptr<const SpectatorArea>& area) noexcept;
    void RefreshSpectatorVisibility(ptr<Player> player, shared_ptr<const SpectatorArea> area);
    void RefreshSpectatorCritter(FO_LTA_ACCEPTS_DESTROYED ptr<Player> player, shared_ptr<const SpectatorArea> area, ptr<const Critter> cr, bool removed, bool send_movement);
    void RefreshSpectatorItem(FO_LTA_ACCEPTS_DESTROYED ptr<Player> player, shared_ptr<const SpectatorArea> area, ptr<const Item> item, bool removed);

    const ptr<const ProtoMap> _protoMap;
    const shared_ptr<const StaticMap> _staticMap;
    const msize _mapSize;
    unique_ptr<TwoDimensionalGrid<Field, mpos, msize>> _hexField;
    FO_LTA_PROVIDES_COVER vector<ptr<Critter>> _critters {};
    FO_LTA_PROVIDES_COVER unordered_map<ident_t, ptr<Critter>> _crittersMap {};
    FO_LTA_PROVIDES_COVER vector<ptr<Critter>> _playerCritters {};
    FO_LTA_PROVIDES_COVER vector<ptr<Critter>> _nonPlayerCritters {};
    FO_LTA_PROVIDES_COVER vector<ptr<Item>> _items {};
    FO_LTA_PROVIDES_COVER unordered_map<ident_t, ptr<Item>> _itemsMap {};
    unordered_set<ident_t> _removedStaticItems {};
    unordered_map<mpos, StaticMap::Field> _staticFieldOverrides {};
    vector<refcount_ptr<const StaticItem>> _visibleStaticItems {};
    unique_nptr<StaticMap> _runtimeStatics {};
    // The end of a generation clears it, possibly without the cover of the map
    std::atomic_bool _generationLocked {};
    FO_LTA_HOLDER_COVER nptr<Location> _mapLocation {};
    // Critters update their destinations under their own cover while other critters of the map are covered elsewhere
    mutable shared_mutex _moveDestinationsLock {};
    unordered_map<ident_t, small_vector<mpos, 2>> _critterMoveDestinations FO_TSA_GUARDED_BY(_moveDestinationsLock) {};
    unordered_map<mpos, small_vector<ident_t, 2>> _moveDestinationCritters FO_TSA_GUARDED_BY(_moveDestinationsLock) {};
    shared_mutex _spectatorLock {};
    vector<refcount_ptr<Player>> _spectatorPlayers FO_TSA_GUARDED_BY(_spectatorLock) {};
    unordered_map<ident_t, SpectatorSight> _spectatorSights FO_TSA_GUARDED_BY(_spectatorLock) {};
    EntityLock _ownedLock {this};
};

FO_END_NAMESPACE
