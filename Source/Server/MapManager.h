// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "Critter.h"
#include "Geometry.h"
#include "Item.h"
#include "Location.h"
#include "Map.h"
#include "PathFinding.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(MapManagerException);

class ServerEngine;
class ProtoManager;
class EntityManager;
class ItemManager;
class CritterManager;
class Player;

struct TraceResult
{
    bool FullyTraced {};
    bool IsCritterFound {};
    bool HasLastMovable {};
    mpos PreBlock {};
    mpos Block {};
    mpos LastMovable {};
    vector<ptr<const Critter>> Critters {};
};

class MapManager final
{
public:
    MapManager() = delete;
    explicit MapManager(ptr<ServerEngine> engine);
    MapManager(const MapManager&) = delete;
    MapManager(MapManager&&) noexcept = delete;
    auto operator=(const MapManager&) = delete;
    auto operator=(MapManager&&) noexcept = delete;
    ~MapManager() = default;

    [[nodiscard]] auto GetStaticMap(ptr<const ProtoMap> proto) -> shared_ptr<const StaticMap>;
    [[nodiscard]] auto IsStaticMapLoaded(ptr<const ProtoMap> proto) const -> bool;
    [[nodiscard]] auto GetLocationByPid(hstring loc_pid, int32_t skip_count) noexcept -> refcount_nptr<Location>;
    [[nodiscard]] auto GetMapByPid(hstring map_pid, int32_t skip_count) noexcept -> refcount_nptr<Map>;

    auto FindPath(ptr<const Map> map, nptr<const Critter> from_cr, mpos from_hex, mpos to_hex, int32_t multihex, int32_t cut, ipos16 to_hex_offset = {}, FO_LTA_NO_SCRIPTS function<bool(ptr<const Item>)> gag_callback = {}, int32_t max_length = 0) const -> FindPathOutput;
    auto FindPathToAny(ptr<const Map> map, nptr<const Critter> from_cr, mpos from_hex, const_span<mpos> target_hexes, int32_t multihex, FO_LTA_NO_SCRIPTS function<bool(ptr<const Item>)> gag_callback = {}) const -> FindPathOutput;
    auto FindReachableHexes(ptr<const Map> map, mpos from_hex, const_span<mpos> target_hexes, FO_LTA_NO_SCRIPTS function<bool(ptr<const Item>)> gag_callback = {}) const -> vector<mpos>;
    auto TracePath(ptr<const Map> map, mpos start_hex, mpos target_hex, int32_t max_dist = 0, float32_t angle = 0.0f, nptr<const Critter> find_cr = nullptr, CritterFindType find_type = CritterFindType::Any, bool check_last_movable = false, bool collect_critters = false) const -> TraceResult;

    void LoadFromResources();
    FO_LTA_RUNS_SCRIPTS FO_LTA_PROVIDES_COVER auto CreateLocation(hstring proto_id, const_span<hstring> map_pids = {}, nptr<const Properties> props = {}) -> ptr<Location>;
    FO_LTA_RUNS_SCRIPTS void DestroyLocation(FO_LTA_ACCEPTS_DESTROYED ptr<Location> loc);
    FO_LTA_RUNS_SCRIPTS FO_LTA_PROVIDES_COVER auto CreateMap(hstring proto_id, ptr<Location> loc) -> ptr<Map>;
    FO_LTA_RUNS_SCRIPTS void DestroyMap(FO_LTA_ACCEPTS_DESTROYED ptr<Map> map);
    FO_LTA_RUNS_SCRIPTS void RegenerateMap(ptr<Map> map);
    void AddCritterToMap(ptr<Critter> cr, nptr<Map> map, mpos hex, mdir dir, ident_t group_cr_id);
    void AddCritterToMap(ptr<Critter> cr, nptr<Map> map, mpos hex, hdir dir, ident_t group_cr_id) { AddCritterToMap(cr, map, hex, mdir(dir), group_cr_id); }
    FO_LTA_RUNS_SCRIPTS void RemoveCritterFromMap(ptr<Critter> cr, nptr<Map> map);
    FO_LTA_RUNS_SCRIPTS void TransferToMap(ptr<Critter> cr, ptr<Map> map, mpos hex, mdir dir, optional<int32_t> safe_radius);
    FO_LTA_RUNS_SCRIPTS void TransferToMap(ptr<Critter> cr, ptr<Map> map, mpos hex, hdir dir, optional<int32_t> safe_radius) { TransferToMap(cr, map, hex, mdir(dir), safe_radius); }
    FO_LTA_RUNS_SCRIPTS void TransferOffMap(ptr<Critter> cr, ident_t group_cr_id);
    FO_LTA_RUNS_SCRIPTS void RegroupOffMap(ptr<Critter> cr, ident_t group_cr_id);
    // Recomputes everything the critter sees and everyone who sees it, unless visibility events took it off its map
    FO_LTA_RUNS_SCRIPTS void ProcessVisibleEntities(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr);
    FO_LTA_RUNS_SCRIPTS void ProcessVisibleCritters(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr);
    FO_LTA_RUNS_SCRIPTS void ProcessVisibleItems(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr);
    void ViewMap(ptr<Player> view_player, ptr<Map> map);
    void LoadStaticMap(ptr<const ProtoMap> proto, bool async_load);
    void LoadStaticMaps(const_span<ptr<const ProtoMap>> protos, bool async_load);
    auto UnloadStaticMap(ptr<const ProtoMap> proto) -> bool;
    void ClearStaticMaps() noexcept;
    auto LoadRuntimeStaticItems(ptr<Map> map, ptr<const ProtoMap> source_proto, mpos dest_hex, int64_t id_offset) -> vector<ident_t>;
    auto LoadRuntimeStaticItems(ptr<Map> map, ptr<const ProtoMap> source_proto, mpos dest_hex, mpos source_hex, msize source_size, int64_t id_offset) -> vector<ident_t>;
    void UnloadRuntimeStaticItems(ptr<Map> map, const_span<ident_t> runtime_static_item_ids);
    FO_LTA_RUNS_SCRIPTS auto GenerateContent(ptr<Map> map, ptr<const ProtoMap> source_proto, mpos dest_hex) -> vector<ident_t>;
    void AssignStaticItemFootprint(ptr<StaticItem> item, msize map_size);

private:
    using ItemPlacements = vector<refcount_ptr<const StaticItem>>;
    using PendingStaticMap = std::shared_future<shared_ptr<const StaticMap>>;
    using StaticMapRead = std::promise<shared_ptr<const StaticMap>>;

    struct StaticMapEntry
    {
        PendingStaticMap Data {};
        shared_ptr<StaticMapRead> Read {};
    };

    auto IsCritterSeeCritter(ptr<const Map> map, ptr<const Critter> cr, ptr<const Critter> target) const -> CritterVisibilityMode;
    auto GetCritterLook(ptr<Map> map, ptr<const Critter> cr, ptr<Critter> target) const -> CritterVisibilityMode;
    FO_LTA_RUNS_SCRIPTS void ProcessCritterLook(FO_LTA_ACCEPTS_DESTROYED ptr<Map> map, FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr, FO_LTA_ACCEPTS_DESTROYED ptr<Critter> target);
    void RemoveOutOfSight(ptr<Map> map, ptr<Critter> cr);
    // A forced transfer takes the critter even out of a transfer that another thread has begun and that waits in its events
    FO_LTA_RUNS_SCRIPTS void Transfer(ptr<Critter> cr, nptr<Map> map, mpos hex, mdir dir, optional<int32_t> safe_radius, ident_t group_cr_id, bool is_forced = false);
    auto PrepareOffMapGroup(ptr<Critter> cr, ident_t group_cr_id) -> shared_ptr<OffMapGroup>;
    auto FindOffMapGroup(ptr<Critter> cr, ident_t group_cr_id) -> shared_ptr<OffMapGroup>;
    auto NextOffMapGroupRevision() noexcept -> uint64_t;
    void AttachCritterToMap(ptr<Critter> cr, nptr<Map> map, mpos hex, mdir dir, shared_ptr<OffMapGroup> off_map_group);
    // False when the critter is not there any more: while the handlers run it may end or its map may, or another thread that ends
    // one of the two has taken it off
    FO_LTA_RUNS_SCRIPTS auto NotifyCritterLeavingMap(ptr<Critter> cr, nptr<Map> map) -> bool;
    void DetachCritterFromMap(ptr<Critter> cr, nptr<Map> map);
    FO_LTA_RUNS_SCRIPTS void GenerateMapContent(ptr<Map> map);
    FO_LTA_RUNS_SCRIPTS auto SelectMapItems(ptr<Map> map) -> ItemPlacements;
    void CheckDynamicSelection(ptr<const Map> map, const_span<ptr<StaticItem>> selected_items) const;
    void ApplyStaticSelection(ptr<Map> map, const_span<ptr<StaticItem>> offered_items, const_span<ptr<StaticItem>> selected_items);
    FO_LTA_RUNS_SCRIPTS auto SpawnContent(ptr<Map> map, shared_ptr<const StaticMap> source, hstring source_pid, const ItemPlacements& placements, mpos dest_hex, bool fresh_map) -> vector<ident_t>;
    auto LoadRuntimeStaticItems(ptr<Map> map, const_span<ptr<const StaticItem>> source_items, mpos dest_hex, mpos source_hex, int64_t id_offset) -> vector<ident_t>;
    auto IsStaticMapReady(const PendingStaticMap& static_map) const -> bool;
    auto ReadStaticMap(ptr<const ProtoMap> map_proto) -> shared_ptr<const StaticMap>;
    void BindStaticItemScripts(string_view map_name, ptr<StaticItem> item);
    auto RequestStaticMap(ptr<const ProtoMap> proto, bool in_background) -> PendingStaticMap;
    void FailStaticMapRead(ptr<const ProtoMap> proto, shared_ptr<StaticMapRead> read_promise, std::exception_ptr error);
    void RetainStaticItems(const_span<refcount_ptr<const StaticItem>> items);
    void EndStaticMapUse() noexcept;
    auto AddNewMap(ptr<const ProtoMap> proto, ptr<Location> loc) -> refcount_ptr<Map>;
    FO_LTA_RUNS_SCRIPTS void DestroyMapContent(ptr<Map> map);
    FO_LTA_RUNS_SCRIPTS void DestroyMapInternal(FO_LTA_OWNS_DESTRUCTION ptr<Map> map);

    ptr<ServerEngine> _engine;
    // Off-map group revisions never repeat within the engine, so a revision snapshot also identifies the group
    std::atomic<uint64_t> _offMapGroupRevision {};
    mutable mutex _staticMapsLock {};
    unordered_map<ptr<const ProtoMap>, StaticMapEntry> _staticMaps FO_TSA_GUARDED_BY(_staticMapsLock) {};
    // Uses of static map content that no registered map stands for, a choice that comes back from scripts as plain pointers
    // among them
    std::atomic<int32_t> _staticMapUses {};
    // Runtime copies that left their maps during such a use
    vector<refcount_ptr<const StaticItem>> _retainedStaticItems FO_TSA_GUARDED_BY(_staticMapsLock) {};
};

FO_END_NAMESPACE
