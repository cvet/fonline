// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ServerHooks.h"

#include "WorldChangeBan.h"

FO_BEGIN_NAMESPACE

auto ServerHooks::CheckInventoryItemVisibility(ptr<const Item> item) const noexcept -> bool
{
    if (!_inventoryItemVisibility) {
        return false;
    }

    bool visible {};

    // Removal and destruction ask as well, and a project error must not stop them
    safe_call([&] {
        WorldChangeBan change_ban {};
        visible = _inventoryItemVisibility(item);
    });

    return visible;
}

auto ServerHooks::CheckCritterVisibility(ptr<const Map> map, ptr<const Critter> observer, ptr<const Critter> target) const -> CritterVisibilityMode
{
    if (!_critterVisibility) {
        return CritterVisibilityMode::Full;
    }

    WorldChangeBan change_ban {};
    return _critterVisibility(map, observer, target);
}

auto ServerHooks::CheckItemVisibility(ptr<const Map> map, ptr<const Critter> observer, ptr<const Item> item) const -> bool
{
    if (!_itemVisibility) {
        return true;
    }

    WorldChangeBan change_ban {};
    return _itemVisibility(map, observer, item);
}

auto ServerHooks::CheckViewMapCritterVisibility(ptr<const Map> map, nptr<const Entity> context, mpos hex, ptr<const Critter> target) const -> CritterVisibilityMode
{
    if (!_viewMapCritterVisibility) {
        return CritterVisibilityMode::Full;
    }

    WorldChangeBan change_ban {};
    return _viewMapCritterVisibility(map, context, hex, target);
}

auto ServerHooks::CheckViewMapItemVisibility(ptr<const Map> map, nptr<const Entity> context, mpos hex, ptr<const Item> item) const -> bool
{
    if (!_viewMapItemVisibility) {
        return true;
    }

    WorldChangeBan change_ban {};
    return _viewMapItemVisibility(map, context, hex, item);
}

void ServerHooks::SetCritterVisibility(string_view owner, CritterVisibilityFunc func)
{
    FO_VERIFY_AND_THROW(func, "Server hook function is empty", "CritterVisibility", owner);
    Claim(_critterVisibilityOwner, "CritterVisibility", owner);
    _critterVisibility = std::move(func);
}

void ServerHooks::SetInventoryItemVisibility(string_view owner, InventoryItemVisibilityFunc func)
{
    FO_VERIFY_AND_THROW(func, "Server hook function is empty", "InventoryItemVisibility", owner);
    Claim(_inventoryItemVisibilityOwner, "InventoryItemVisibility", owner);
    _inventoryItemVisibility = std::move(func);
}

void ServerHooks::SetItemVisibility(string_view owner, ItemVisibilityFunc func)
{
    FO_VERIFY_AND_THROW(func, "Server hook function is empty", "ItemVisibility", owner);
    Claim(_itemVisibilityOwner, "ItemVisibility", owner);
    _itemVisibility = std::move(func);
}

void ServerHooks::SetViewMapCritterVisibility(string_view owner, ViewMapCritterVisibilityFunc func)
{
    FO_VERIFY_AND_THROW(func, "Server hook function is empty", "ViewMapCritterVisibility", owner);
    Claim(_viewMapCritterVisibilityOwner, "ViewMapCritterVisibility", owner);
    _viewMapCritterVisibility = std::move(func);
}

void ServerHooks::SetViewMapItemVisibility(string_view owner, ViewMapItemVisibilityFunc func)
{
    FO_VERIFY_AND_THROW(func, "Server hook function is empty", "ViewMapItemVisibility", owner);
    Claim(_viewMapItemVisibilityOwner, "ViewMapItemVisibility", owner);
    _viewMapItemVisibility = std::move(func);
}

void ServerHooks::Claim(string& current_owner, string_view hook_name, string_view owner)
{
    FO_VERIFY_AND_THROW(!owner.empty(), "Server hook owner is unnamed", hook_name);

    if (_sealed) {
        throw ServerHooksException("Server hooks are set only while the server initializes", hook_name, owner);
    }
    if (!current_owner.empty()) {
        throw ServerHooksException("Server hook already has an owner", hook_name, current_owner, owner);
    }

    current_owner = owner;
}

FO_END_NAMESPACE
