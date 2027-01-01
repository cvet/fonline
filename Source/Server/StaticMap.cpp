// FOnline Engine
// SPDX-License-Identifier: MIT

#include "StaticMap.h"

#include "Item.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

StaticMap::StaticMap(msize map_size, string_view grid_type) :
    _mapSize {map_size},
    _hexField {CreateHexField(grid_type)}
{
}

auto StaticMap::GetSize() const noexcept -> msize
{
    return _mapSize;
}

auto StaticMap::GetField(mpos hex) const noexcept -> const Field&
{
    // Reuse the guaranteed shared cell without invoking mutating GetCellForWriting. Runtime-map locks do
    // not serialize this cross-map static grid
    return _hexField->GetCellForReading(hex);
}

auto StaticMap::GetStaticItem(ident_t static_item_id) const noexcept -> nptr<const StaticItem>
{
    if (auto it {_staticItemsById.find(static_item_id)}; it != _staticItemsById.end()) {
        return it->second;
    }

    return nullptr;
}

auto StaticMap::HasStaticItem(ident_t static_item_id) const noexcept -> bool
{
    return _staticItemsById.count(static_item_id) != 0;
}

auto StaticMap::GetStaticItems() const noexcept -> const_span<refcount_ptr<const StaticItem>>
{
    return _staticItems;
}

auto StaticMap::GetCritterBillets() const noexcept -> const_span<CritterBillet>
{
    return _critterBillets;
}

auto StaticMap::GetHexItemBillets() const noexcept -> const_span<ItemBillet>
{
    return _hexItemBillets;
}

auto StaticMap::GetChildItemBillets() const noexcept -> const_span<ItemBillet>
{
    return _childItemBillets;
}

void StaticMap::ForEachItemHex(ident_t static_item_id, const function<void(mpos)>& callback) const
{
    auto it {_staticItemsById.find(static_item_id)};
    FO_STRONG_ASSERT(it != _staticItemsById.end(), "Static item id is missing from the baked map", static_item_id);

    ForEachItemHex(it->second, callback);
}

auto StaticMap::BuildFieldWithout(mpos hex, const unordered_set<ident_t>& removed_ids) const -> Field
{
    const auto& own_field {_hexField->GetCellForReading(hex)};
    Field field {};

    // Seeded from the baked scroll block, which owns no item and would otherwise be lost here
    field.ScrollBlocked = own_field.ScrollBlocked;
    field.MoveBlocked = own_field.ScrollBlocked;

    for (ptr<const StaticItem> static_item : own_field.StaticItems) {
        if (removed_ids.count(static_item->GetId()) == 0) {
            ApplyItemToField(static_item, make_ptr(&field));
        }
    }

    return field;
}

// Adds this map's items on a hex to another field, which takes over their blocking and triggers
void StaticMap::MergeFieldInto(mpos hex, ptr<Field> field) const
{
    for (ptr<const StaticItem> static_item : _hexField->GetCellForReading(hex).StaticItems) {
        ApplyItemToField(static_item, field);
    }
}

void StaticMap::ReserveCritters(size_t critter_count)
{
    _critterBillets.reserve(critter_count);
}

void StaticMap::ReserveItems(size_t item_count)
{
    // The record count is the upper bound for each list, because one item lands in exactly one of them
    _hexItemBillets.reserve(item_count);
    _childItemBillets.reserve(item_count);
    _staticItems.reserve(item_count);
    _staticItemsById.reserve(item_count);
}

void StaticMap::AddCritterBillet(CritterBillet billet)
{
    _critterBillets.emplace_back(std::move(billet));
}

void StaticMap::AddStaticItem(ident_t item_id, refcount_ptr<const StaticItem> item)
{
    _staticItems.emplace_back(item);
    _staticItemsById.emplace(item_id, item);

    ForEachItemHex(item, [this, &item](mpos item_hex) { ApplyItemToField(item, _hexField->GetCellForWriting(item_hex)); });
}

void StaticMap::AddHexItemBillet(ident_t item_id, refcount_ptr<const StaticItem> item)
{
    _hexItemBillets.emplace_back(item_id, std::move(item));
}

void StaticMap::AddChildItemBillet(ident_t item_id, refcount_ptr<const StaticItem> item)
{
    _childItemBillets.emplace_back(item_id, std::move(item));
}

void StaticMap::MarkScrollBlocked(mpos hex)
{
    auto field {_hexField->GetCellForWriting(hex)};

    field->ScrollBlocked = true;
    field->MoveBlocked = true;
}

void StaticMap::ShrinkToFit()
{
    _critterBillets.shrink_to_fit();
    _hexItemBillets.shrink_to_fit();
    _childItemBillets.shrink_to_fit();
    _staticItems.shrink_to_fit();
}

void StaticMap::RemoveStaticItems(const unordered_set<ident_t>& static_item_ids)
{
    unordered_set<mpos> dirty_hexes {};

    for (ident_t static_item_id : static_item_ids) {
        auto it {_staticItemsById.find(static_item_id)};
        FO_VERIFY_AND_THROW(it != _staticItemsById.end(), "Static item to remove is missing from the static map", static_item_id);

        ForEachItemHex(it->second, [&dirty_hexes](mpos item_hex) { dirty_hexes.emplace(item_hex); });
    }

    for (mpos hex : dirty_hexes) {
        Field field {BuildFieldWithout(hex, static_item_ids)};

        if (field.StaticItems.empty() && !field.ScrollBlocked) {
            _hexField->ClearArea(hex, msize {1, 1});
        }
        else {
            *_hexField->GetCellForWriting(hex) = std::move(field);
        }
    }

    std::erase_if(_staticItems, [&static_item_ids](ptr<const StaticItem> item) { return static_item_ids.count(item->GetId()) != 0; });

    for (ident_t static_item_id : static_item_ids) {
        _staticItemsById.erase(static_item_id);
    }
}

auto StaticMap::CreateHexField(string_view grid_type) -> unique_ptr<TwoDimensionalGrid<Field, mpos, msize>>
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

    throw SettingsException("Unknown server map grid type; expected Static, Chunked or Dynamic", SettingNames::Server_ProtoMapGridType, grid_type);
}

void StaticMap::ApplyItemToField(ptr<const StaticItem> item, ptr<Field> field)
{
    if (vec_exists(field->StaticItems, item)) {
        return;
    }

    field->StaticItems.reserve(field->StaticItems.size() + 1);
    field->StaticItems.emplace_back(item.hold_ref());

    if (item->GetIsTrigger()) {
        field->TriggerItems.reserve(field->TriggerItems.size() + 1);
        field->TriggerItems.emplace_back(item.hold_ref());
    }

    if (!item->GetNoBlock()) {
        field->MoveBlocked = true;
    }
    if (!item->GetShootThru()) {
        field->ShootBlocked = true;
        field->MoveBlocked = true;
    }
}

void StaticMap::ForEachItemHex(ptr<const StaticItem> item, const function<void(mpos)>& callback) const
{
    callback(item->GetHex());

    // The loader stores the footprint hexes on the item, because the static map knows no engine metadata
    if (auto multihex_entries {item->GetMultihexEntries()}) {
        for (mpos multihex : *multihex_entries) {
            callback(multihex);
        }
    }
}

FO_END_NAMESPACE
