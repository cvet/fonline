// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Item.h"

#include "CritterManager.h"
#include "ItemManager.h"
#include "Server.h"

FO_BEGIN_NAMESPACE

Item::Item(ptr<ServerEngine> engine, ident_t id, ptr<const ProtoItem> proto, nptr<const Properties> props) noexcept :
    ServerEntity(engine, id, engine->GetPropertyRegistrar(ENTITY_TYPE_NAME), props ? props : nptr<const Properties> {proto->GetProperties()}, proto->GetProperties()),
    EntityWithProto(proto),
    ItemProperties(*GetInitRef()),
    _protoItem {proto}
{
    SetEntityLock(&_ownedLock);
}

Item::~Item()
{
    FO_VERIFY_AND_CONTINUE(!_innerItems || _innerItems->empty(), "Server item has inner items during destruction", GetId());
}

void Item::ClearAllAssociations() noexcept
{
    _innerItems.reset();
}

auto Item::GetName() const noexcept -> string_view
{
    return _protoItem->GetName();
}

auto Item::GetProtoItem() const noexcept -> ptr<const ProtoItem>
{
    return _protoItem;
}

auto Item::HasMultihexEntries() const noexcept -> bool
{
    return !!_multihexEntries;
}

auto Item::GetMultihexEntries() const noexcept -> nptr<const vector<mpos>>
{
    return _multihexEntries ? nptr<const vector<mpos>> {&*_multihexEntries} : nullptr;
}

auto Item::GetFootprintHexes() const -> vector<mpos>
{
    FO_VERIFY_AND_THROW(GetOwnership() == ItemOwnership::MapHex, "Item is not placed on a map hex", GetId(), GetProtoId());

    vector<mpos> hexes {GetHex()};

    if (_multihexEntries) {
        hexes.insert(hexes.end(), _multihexEntries->begin(), _multihexEntries->end());
    }

    return hexes;
}

auto Item::GetOwnedLock() noexcept -> ptr<EntityLock>
{
    return &_ownedLock;
}

auto Item::IsInsideContainer(ptr<const Item> container) -> bool
{
    for (auto current {make_nptr(this).try_hold_ref()}; current;) {
        if (current == container.get()) {
            return true;
        }

        // The lock of a container says nothing about what holds it, so the walk asks about every holder
        ValidateEntityAccess(current);

        if (current->GetOwnership() != ItemOwnership::ItemContainer) {
            break;
        }

        current = current->GetParent<Item>();
    }

    return false;
}

// A container moved into its own subtree tears that branch off the world and makes every holder walk endless, so a
// move checks this before it detaches the item from its current holder
void Item::ValidateCanContain(ptr<const Item> item)
{
    FO_VERIFY_AND_THROW(!IsInsideContainer(item), "Container cannot be placed inside itself", GetId(), item->GetId());
}

auto Item::GetInnerItem(ident_t item_id) noexcept -> nptr<Item>
{
    if (!_innerItems) {
        return nullptr;
    }

    for (auto& item : *_innerItems) {
        if (item->GetId() == item_id) {
            return item;
        }
    }

    return nullptr;
}

auto Item::GetInnerItems(const any_t& stack_id) -> vector<ptr<Item>>
{
    vector<ptr<Item>> result {};

    if (!_innerItems) {
        return result;
    }

    result.reserve(_innerItems->size());

    for (auto& item : *_innerItems) {
        if (stack_id.empty() || item->GetContainerStack() == stack_id) {
            result.emplace_back(item);
        }
    }

    return result;
}

auto Item::HasInnerItems() const noexcept -> bool
{
    return _innerItems && !_innerItems->empty();
}

auto Item::GetAllInnerItems() -> vector<ptr<Item>>
{
    FO_VERIFY_AND_THROW(_innerItems, "Item inner container storage is missing");

    vector<ptr<Item>> result {};
    result.reserve(_innerItems->size());

    for (auto& item : *_innerItems) {
        result.emplace_back(item);
    }

    return result;
}

auto Item::GetAllInnerItems() const -> vector<ptr<const Item>>
{
    FO_VERIFY_AND_THROW(_innerItems, "Item inner container storage is missing");

    vector<ptr<const Item>> result {};
    result.reserve(_innerItems->size());

    for (const auto& item : *_innerItems) {
        result.emplace_back(item);
    }

    return result;
}

auto Item::TakeAllInnerItems() -> vector<refcount_ptr<Item>>
{
    FO_VERIFY_AND_THROW(_innerItems, "Item inner container storage is missing");

    // Without a holder an item has only its own lock
    vector<refcount_ptr<Item>> result {*_innerItems};
    EnsureEntitiesSynced(result);

    _innerItems.reset();

    for (ptr<Item> item : result) {
        item->SetParent(nullptr);
    }

    return result;
}

void Item::SetItemToContainer(ptr<Item> item)
{
    item->SetParent(this);

    if (!_innerItems) {
        _innerItems.emplace();
    }

    vec_add_unique_value(*_innerItems, item.hold_ref());

    item->SetOwnership(ItemOwnership::ItemContainer);
    item->SetContainerId(GetId());
}

auto Item::AddItemToContainer(ptr<Item> item, const any_t& stack_id) -> ptr<Item>
{
    EnsureEntitySynced(item);

    ValidateCanContain(item);
    // The new holder refuses such an item too, but only after the stack id is written
    FO_VERIFY_AND_THROW(!item->GetParent(), "Item has not left its holder yet", GetId(), item->GetId());

    if (!_innerItems) {
        _innerItems.emplace();
    }

    item->SetContainerStack(stack_id);
    SetItemToContainer(item);

    // The restore index lists items that have their own records; promotion lists a temporary one
    if (item->IsPersistent()) {
        auto inner_item_ids {GetInnerItemIds()};
        vec_add_unique_value(inner_item_ids, item->GetId());
        SetInnerItemIds(inner_item_ids);
    }

    if (IsPersistent()) {
        _engine->EntityMngr.MakePersistent(item, true);
    }

    return item;
}

void Item::RemoveItemFromContainer(ptr<Item> item)
{
    FO_VERIFY_AND_THROW(_innerItems, "Item inner container storage is missing");

    vec_remove_unique_value(*_innerItems, item.hold_ref());

    if (_innerItems->empty()) {
        _innerItems.reset();
    }

    item->SetParent(nullptr);
    item->SetOwnership(ItemOwnership::Nowhere);
    item->SetContainerId({});
    item->SetContainerStack({});

    if (item->IsPersistent()) {
        auto inner_item_ids {GetInnerItemIds()};
        vec_remove_unique_value(inner_item_ids, item->GetId());
        SetInnerItemIds(inner_item_ids);
    }

    if (item->IsPersistent() && !item->IsExplicitlyPersistent()) {
        _engine->EntityMngr.MakePersistent(item, false);
    }
}

auto Item::IsInPublicSlot() const noexcept -> bool
{
    return IsSlotSet(_engine->Settings->Critter.CritterSlotEnabled) && IsSlotSet(_engine->Settings->Critter.CritterSlotSendData);
}

auto Item::IsSlotSet(const vector<bool>& slots) const noexcept -> bool
{
    size_t slot_num {static_cast<size_t>(GetCritterSlot())};

    return slot_num < slots.size() && slots[slot_num];
}

auto Item::CanSendItem(bool as_public) const noexcept -> bool
{
    switch (GetOwnership()) {
    case ItemOwnership::CritterInventory:
        if (!IsSlotSet(_engine->Settings->Critter.CritterSlotEnabled) || (as_public && !IsInPublicSlot())) {
            return false;
        }
        break;
    case ItemOwnership::MapHex:
        break;
    case ItemOwnership::ItemContainer:
        return false;
    default:
        return false;
    }

    if (GetHidden()) {
        return false;
    }

    return true;
}

void Item::SetMultihexEntries(vector<mpos> entries)
{
    if (!entries.empty()) {
        if (!_multihexEntries) {
            _multihexEntries.emplace();
        }

        *_multihexEntries = std::move(entries);
    }
    else {
        _multihexEntries.reset();
    }
}

void StaticItem::LockForPropertyAccess()
{
    throw ScriptException("Static item is shared by every copy of its map and cannot be changed", GetName(), GetId());
}

auto MakeMutableScriptHandle(ptr<const StaticItem> item) noexcept -> ptr<StaticItem>
{
    return make_ptr(const_cast<StaticItem*>(std::addressof(*item)));
}

auto MakeMutableScriptHandle(nptr<const StaticItem> item) noexcept -> nptr<StaticItem>
{
    if (!item) {
        return nullptr;
    }

    return MakeMutableScriptHandle(item.as_ptr());
}

FO_END_NAMESPACE
