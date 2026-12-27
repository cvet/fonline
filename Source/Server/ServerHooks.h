// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "Geometry.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(ServerHooksException);

class Entity;
class Map;
class Critter;
class Item;

// Gameplay rules the server asks of its project on hot paths. Each hook has at most one owner, set while the server
// initializes: a native script library from its module initializers or a native extension from `ServerInitHook`
class ServerHooks final
{
public:
    using CritterVisibilityFunc = function<CritterVisibilityMode(ptr<const Map> map, ptr<const Critter> observer, ptr<const Critter> target)>;
    using InventoryItemVisibilityFunc = function<bool(ptr<const Item> item)>;
    using ItemVisibilityFunc = function<bool(ptr<const Map> map, ptr<const Critter> observer, ptr<const Item> item)>;
    using ViewMapCritterVisibilityFunc = function<CritterVisibilityMode(ptr<const Map> map, nptr<const Entity> context, mpos hex, ptr<const Critter> target)>;
    using ViewMapItemVisibilityFunc = function<bool(ptr<const Map> map, nptr<const Entity> context, mpos hex, ptr<const Item> item)>;

    ServerHooks() = default;
    ServerHooks(const ServerHooks&) = delete;
    ServerHooks(ServerHooks&&) noexcept = delete;
    auto operator=(const ServerHooks&) = delete;
    auto operator=(ServerHooks&&) noexcept = delete;
    ~ServerHooks() = default;

    [[nodiscard]] auto HasAllVisibilityHooks() const noexcept -> bool { return _critterVisibility && _inventoryItemVisibility && _itemVisibility && _viewMapCritterVisibility && _viewMapItemVisibility; }

    // A project must opt in before any inventory item is visible to an observer. A failed rule is reported
    // and answers `on_failure`
    [[nodiscard]] auto CheckInventoryItemVisibility(ptr<const Item> item, bool on_failure = false) const noexcept -> bool;
    // An unowned hook gives the engine default: every critter and item of the map is seen in full
    [[nodiscard]] auto CheckCritterVisibility(ptr<const Map> map, ptr<const Critter> observer, ptr<const Critter> target) const -> CritterVisibilityMode;
    [[nodiscard]] auto CheckItemVisibility(ptr<const Map> map, ptr<const Critter> observer, ptr<const Item> item) const -> bool;
    // A bounded map view asks with its opaque context, which the owner interprets, and its center hex
    [[nodiscard]] auto CheckViewMapCritterVisibility(ptr<const Map> map, nptr<const Entity> context, mpos hex, ptr<const Critter> target) const -> CritterVisibilityMode;
    [[nodiscard]] auto CheckViewMapItemVisibility(ptr<const Map> map, nptr<const Entity> context, mpos hex, ptr<const Item> item) const -> bool;

    // `owner` names the provider in diagnostics; a second owner and any change once the hooks are sealed fail
    void SetCritterVisibility(string_view owner, CritterVisibilityFunc func);
    void SetInventoryItemVisibility(string_view owner, InventoryItemVisibilityFunc func);
    void SetItemVisibility(string_view owner, ItemVisibilityFunc func);
    void SetViewMapCritterVisibility(string_view owner, ViewMapCritterVisibilityFunc func);
    void SetViewMapItemVisibility(string_view owner, ViewMapItemVisibilityFunc func);
    void Seal() noexcept { _sealed = true; }

private:
    void Claim(string& current_owner, string_view hook_name, string_view owner);

    CritterVisibilityFunc _critterVisibility {};
    string _critterVisibilityOwner {};
    InventoryItemVisibilityFunc _inventoryItemVisibility {};
    string _inventoryItemVisibilityOwner {};
    ItemVisibilityFunc _itemVisibility {};
    string _itemVisibilityOwner {};
    ViewMapCritterVisibilityFunc _viewMapCritterVisibility {};
    string _viewMapCritterVisibilityOwner {};
    ViewMapItemVisibilityFunc _viewMapItemVisibility {};
    string _viewMapItemVisibilityOwner {};
    bool _sealed {};
};

FO_END_NAMESPACE
