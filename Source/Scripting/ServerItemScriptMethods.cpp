// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Geometry.h"
#include "ScriptSystem.h"
#include "Server.h"

FO_BEGIN_NAMESPACE

static auto ResolveItemMap(ptr<Item> item) -> refcount_nptr<Map>;
static auto ResolveItemMapPosition(ptr<Item> item, mpos& hex) -> refcount_nptr<Map>;
static auto ResolveItemCritter(ptr<Item> item) -> refcount_nptr<Critter>;
static void RequireLiveItem(ptr<const Item> item);

// Run the init callback and store its name as the init script
///@ ExportMethod
FO_SCRIPT_API void Server_Item_SetupScript(ptr<Item> self, ScriptFunc<void, ptr<Item>, bool> initFunc)
{
    RequireLiveItem(self);

    if (initFunc.IsDelegate()) {
        throw ScriptException("Init function must not be a delegate");
    }

    // The init script may take the item away from the holder that covers it
    EnsureEntitySynced(self);

    if (!ScriptHelpers::CallInitScript(self->GetEngine(), self, initFunc.GetName().first, true)) {
        throw ScriptException("Call init failed", initFunc.GetName().first);
    }

    // The init script may have destroyed the item
    if (!self->IsDestroyed()) {
        self->SetInitScript(initFunc.GetName().first);
    }
}

// Run the named init script and store its name
///@ ExportMethod
FO_SCRIPT_API void Server_Item_SetupScriptEx(ptr<Item> self, hstring initFunc)
{
    RequireLiveItem(self);
    EnsureEntitySynced(self);

    if (!ScriptHelpers::CallInitScript(self->GetEngine(), self, initFunc, true)) {
        throw ScriptException("Call init failed", initFunc);
    }

    // The init script may have destroyed the item
    if (!self->IsDestroyed()) {
        self->SetInitScript(initFunc);
    }
}

// Creation events may destroy the container, and the new item would then stay without a holder
static auto AddCreatedItemToContainer(FO_LTA_ACCEPTS_DESTROYED ptr<Item> cont, ptr<Item> item) -> ptr<Item>
{
    if (cont->IsDestroying()) {
        cont->GetEngine()->ItemMngr.DestroyItem(item);
        throw ScriptException("Container was destroyed while its item was being created", cont->GetId());
    }

    return cont->AddItemToContainer(item);
}

// Create an item from a prototype id and add it to a container
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Server_Item_AddItem(ptr<Item> self, hstring pid)
{
    RequireLiveItem(self);

    if (self->IsDestroying()) {
        throw ScriptException("Cannot add an item to a container that is being destroyed", self->GetId());
    }
    if (!self->GetEngine()->GetProtoItem(pid)) {
        throw ScriptException("Invalid proto", pid);
    }

    // Creation events may take the container away from the holder that covers it
    EnsureEntitySynced(self);

    return AddCreatedItemToContainer(self, self->GetEngine()->ItemMngr.CreateItem(pid, nullptr));
}

// Create an item from a prototype descriptor and add it to a container
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Server_Item_AddItem(ptr<Item> self, ptr<ProtoItem> proto)
{
    RequireLiveItem(self);

    if (self->IsDestroying()) {
        throw ScriptException("Cannot add an item to a container that is being destroyed", self->GetId());
    }

    EnsureEntitySynced(self);

    return AddCreatedItemToContainer(self, self->GetEngine()->ItemMngr.CreateItem(proto->GetProtoId(), nullptr));
}

// Return the items directly inside this container
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Item>> Server_Item_GetItems(ptr<Item> self)
{
    vector<ptr<Item>> items {self->GetInnerItems()};

    return items;
}

// Resolve the map containing this item through its critter or container ownership chain
///@ ExportMethod PassOwnership
FO_SCRIPT_API FO_RETURNS_ANCESTOR nptr<Map> Server_Item_GetMap(ptr<Item> self)
{
    auto map {ResolveItemMap(self)};

    return map ? map.take_not_null().release_ownership() : nullptr;
}

// Resolve the containing map and write the item's map hex through the output argument
///@ ExportMethod PassOwnership
FO_SCRIPT_API FO_RETURNS_ANCESTOR nptr<Map> Server_Item_GetMapPosition(ptr<Item> self, mpos& hex)
{
    auto map {ResolveItemMapPosition(self, hex)};

    return map ? map.take_not_null().release_ownership() : nullptr;
}

// Resolve the critter holding this item through container ownership, or null when map-owned
///@ ExportMethod PassOwnership
FO_SCRIPT_API FO_RETURNS_ANCESTOR nptr<Critter> Server_Item_GetCritter(ptr<Item> self)
{
    auto cr {ResolveItemCritter(self)};

    return cr ? cr.take_not_null().release_ownership() : nullptr;
}

// Return the hexes covered by this map item or by a static item, including one of a prototype map, origin first; throws when the item is not owned by a map hex
///@ ExportMethod
FO_SCRIPT_API vector<mpos> Server_Item_GetFootprintHexes(ptr<Item> self)
{
    if (self->GetOwnership() != ItemOwnership::MapHex) {
        throw ScriptException("Item is not on map", self->GetId(), self->GetProtoId());
    }

    return self->GetFootprintHexes();
}

// Reports whether players who see the holder or the hex receive this item: not hidden, and on a map hex or in an inventory that admits the item to observers
///@ ExportMethod
FO_SCRIPT_API bool Server_Item_IsPublic(ptr<Item> self)
{
    return self->CanSendItem(true);
}

// Ask the visibility rules about the item again: on a map hex refresh its observers and the blocking caches, in a critter inventory send every visible item to the observers of the critter, so one call covers several changed items
///@ ExportMethod
FO_SCRIPT_API void Server_Item_RefreshVisibility(ptr<Item> self)
{
    if (self->GetOwnership() == ItemOwnership::MapHex) {
        auto map {self->GetParent<Map>()};
        FO_VERIFY_AND_THROW(map, "Map ownership without a map instance");
        ValidateEntityAccess(map);

        mpos hex {self->GetHex()};
        map->ChangeViewItem(self);

        if (!map->IsDestroyed()) {
            map->RecacheHexFlags(hex);
        }
    }
    else if (self->GetOwnership() == ItemOwnership::CritterInventory) {
        auto cr {self->GetParent<Critter>()};
        FO_VERIFY_AND_THROW(cr, "Critter ownership without a critter instance");
        ValidateEntityAccess(cr);
        cr->Broadcast_Inventory();
    }
}

template<typename TParent, typename TEntity>
static auto RequireParent(ptr<TEntity> entity, string_view error_message) -> refcount_ptr<TParent>
{
    auto parent {entity->template GetParent<TParent>()};

    if (!parent) {
        throw ScriptException(error_message);
    }

    ValidateEntityAccess(parent);
    return std::move(parent).take_not_null();
}

// Scripts receive placement templates as items, and every map of the prototype shares them
static void RequireLiveItem(ptr<const Item> item)
{
    if (item.dyn_cast<const StaticItem>()) {
        throw ScriptException("Static item is shared between maps and cannot be changed", item->GetId(), item->GetProtoId());
    }
}

static auto ResolveItemMap(ptr<Item> item) -> refcount_nptr<Map>
{
    switch (item->GetOwnership()) {
    case ItemOwnership::CritterInventory: {
        auto cr {RequireParent<Critter>(item, "Critter ownership, critter not found")};

        if (!cr->GetMapId()) {
            return nullptr;
        }

        auto map {RequireParent<Map, Critter>(cr, "Critter ownership, map not found")};
        return map;
    } break;
    case ItemOwnership::MapHex: {
        auto map {RequireParent<Map>(item, "Hex ownership, map not found")};
        return map;
    } break;
    case ItemOwnership::ItemContainer: {
        if (item->GetId() == item->GetContainerId()) {
            throw ScriptException("Container ownership, crosslink");
        }

        auto cont {RequireParent<Item>(item, "Container ownership, container not found")};
        return ResolveItemMap(cont);
    } break;
    default:
        throw ScriptException("Invalid ownership");
    }
}

static auto ResolveItemMapPosition(ptr<Item> item, mpos& hex) -> refcount_nptr<Map>
{
    switch (item->GetOwnership()) {
    case ItemOwnership::CritterInventory: {
        auto cr {RequireParent<Critter>(item, "Critter ownership, critter not found")};

        if (!cr->GetMapId()) {
            hex = {};
            return nullptr;
        }

        auto map {RequireParent<Map, Critter>(cr, "Critter ownership, map not found")};
        hex = cr->GetHex();
        return map;
    } break;
    case ItemOwnership::MapHex: {
        auto map {RequireParent<Map>(item, "Hex ownership, map not found")};
        hex = item->GetHex();
        return map;
    } break;
    case ItemOwnership::ItemContainer: {
        if (item->GetId() == item->GetContainerId()) {
            throw ScriptException("Container ownership, crosslink");
        }

        auto cont {RequireParent<Item>(item, "Container ownership, container not found")};
        return ResolveItemMapPosition(cont, hex);
    } break;
    default:
        throw ScriptException("Invalid ownership");
    }
}

static auto ResolveItemCritter(ptr<Item> item) -> refcount_nptr<Critter>
{
    switch (item->GetOwnership()) {
    case ItemOwnership::CritterInventory: {
        auto cr {RequireParent<Critter>(item, "Critter ownership, critter not found")};
        return cr;
    } break;
    case ItemOwnership::MapHex:
        return nullptr;
    case ItemOwnership::ItemContainer: {
        if (item->GetId() == item->GetContainerId()) {
            throw ScriptException("Container ownership, crosslink");
        }

        auto cont {RequireParent<Item>(item, "Container ownership, container not found")};
        return ResolveItemCritter(cont);
    } break;
    default:
        throw ScriptException("Invalid ownership");
    }
}

FO_END_NAMESPACE
