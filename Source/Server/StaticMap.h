// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "EntityProtos.h"
#include "Geometry.h"
#include "Properties.h"
#include "TwoDimensionalGrid.h"

FO_BEGIN_NAMESPACE

class StaticItem;

// The baked static layer of one ProtoMap shared by every live instance of that map, or the static items of one instance
// It owns the hex field outright: callers describe content through the loading API and read it back
class FO_LTA_ENTITY_STORAGE StaticMap final
{
public:
    // Passive per-hex aggregate. StaticMap performs every mutation of it, so readers only ever read
    struct FO_LTA_ENTITY_STORAGE Field
    {
        bool MoveBlocked {};
        bool ShootBlocked {};
        bool ScrollBlocked {};
        vector<refcount_ptr<const StaticItem>> StaticItems {};
        vector<refcount_ptr<const StaticItem>> TriggerItems {};
    };

    // What a critter of the map is created from. Hex and Dir repeat the properties, whose accessors want to write them
    struct CritterBillet
    {
        ident_t Id {};
        refcount_ptr<const ProtoCritter> Proto;
        Properties Props;
        mpos Hex {};
        mdir Dir {};
    };

    // Every thread reads the content of a published map without a lock, so nobody gets it for writing
    using ItemBillet = pair<ident_t, refcount_ptr<const StaticItem>>;

    StaticMap() = delete;
    StaticMap(msize map_size, string_view grid_type);
    StaticMap(const StaticMap&) = delete;
    // A loader builds the layer as a value of its own and shares it only when it is complete
    StaticMap(StaticMap&&) noexcept = default;
    auto operator=(const StaticMap&) = delete;
    auto operator=(StaticMap&&) noexcept = delete;
    ~StaticMap() = default;

    [[nodiscard]] auto GetSize() const noexcept -> msize;
    [[nodiscard]] auto GetField(mpos hex) const noexcept -> const Field&;
    [[nodiscard]] auto GetStaticItem(ident_t static_item_id) const noexcept -> nptr<const StaticItem>;
    [[nodiscard]] auto HasStaticItem(ident_t static_item_id) const noexcept -> bool;
    [[nodiscard]] auto GetStaticItems() const noexcept -> const_span<refcount_ptr<const StaticItem>>;
    [[nodiscard]] auto GetCritterBillets() const noexcept -> const_span<CritterBillet>;
    [[nodiscard]] auto GetHexItemBillets() const noexcept -> const_span<ItemBillet>;
    [[nodiscard]] auto GetChildItemBillets() const noexcept -> const_span<ItemBillet>;

    void ForEachItemHex(ident_t static_item_id, FO_LTA_NO_SCRIPTS const function<void(mpos)>& callback) const;
    auto BuildFieldWithout(mpos hex, const unordered_set<ident_t>& removed_ids) const -> Field;
    void MergeFieldInto(mpos hex, ptr<Field> field) const;
    void ReserveCritters(size_t critter_count);
    void ReserveItems(size_t item_count);
    void AddCritterBillet(CritterBillet billet);
    void AddStaticItem(ident_t item_id, refcount_ptr<const StaticItem> item);
    void AddHexItemBillet(ident_t item_id, refcount_ptr<const StaticItem> item);
    void AddChildItemBillet(ident_t item_id, refcount_ptr<const StaticItem> item);
    void MarkScrollBlocked(mpos hex);
    void ShrinkToFit();
    void RemoveStaticItems(const unordered_set<ident_t>& static_item_ids);

private:
    static void ApplyItemToField(ptr<const StaticItem> item, ptr<Field> field);
    auto CreateHexField(string_view grid_type) -> unique_ptr<TwoDimensionalGrid<Field, mpos, msize>>;
    void ForEachItemHex(ptr<const StaticItem> item, FO_LTA_NO_SCRIPTS const function<void(mpos)>& callback) const;

    msize _mapSize;
    unique_ptr<TwoDimensionalGrid<Field, mpos, msize>> _hexField;
    vector<CritterBillet> _critterBillets {};
    vector<ItemBillet> _hexItemBillets {};
    vector<ItemBillet> _childItemBillets {};
    vector<refcount_ptr<const StaticItem>> _staticItems {};
    unordered_map<ident_t, refcount_ptr<const StaticItem>> _staticItemsById {};
};

FO_END_NAMESPACE
