// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Geometry.h"
#include "ItemFootprint.h"
#include "ScriptSystem.h"
#include "Server.h"

FO_BEGIN_NAMESPACE

// A trace reads the map as a constant one, so the critters it has met are taken from the map again for the script
static auto TakeTracedCritters(ptr<Map> map, const TraceResult& trace) -> vector<ptr<Critter>>
{
    vector<ptr<Critter>> critters {};
    critters.reserve(trace.Critters.size());

    for (ptr<const Critter> traced_cr : trace.Critters) {
        if (auto cr {map->GetCritter(traced_cr->GetId())}) {
            critters.emplace_back(cr.as_ptr());
        }
    }

    return critters;
}

static auto MakeStaticItemHandles(const_span<refcount_ptr<const StaticItem>> items) -> vector<ptr<StaticItem>>
{
    return MakeScriptHandleVectorWith<StaticItem>(items, [](ptr<const StaticItem> item) noexcept -> ptr<StaticItem> { return MakeMutableScriptHandle(item); });
}

static auto SelectStaticItems(const_span<refcount_ptr<const StaticItem>> items, ptr<const Property> prop, int32_t value) -> vector<ptr<StaticItem>>
{
    vector<ptr<StaticItem>> result {};
    result.reserve(items.size());

    // The getter of a virtual property runs scripts, so the loop goes over a list of its own
    for (ptr<const StaticItem> item : copy_hold_ref(items)) {
        if (item->GetValueAsInt(prop) == value) {
            result.emplace_back(MakeMutableScriptHandle(item));
        }
    }

    return result;
}

// Run the init callback and store its name as the init script
///@ ExportMethod
FO_SCRIPT_API void Server_Map_SetupScript(ptr<Map> self, ScriptFunc<void, ptr<Map>, bool> initFunc)
{
    if (initFunc.IsDelegate()) {
        throw ScriptException("Init function must not be a delegate");
    }
    if (!ScriptHelpers::CallInitScript(self->GetEngine(), self, initFunc.GetName().first, true)) {
        throw ScriptException("Call init failed", initFunc.GetName().first);
    }

    // The init script may have destroyed the map
    if (!self->IsDestroyed()) {
        self->SetInitScript(initFunc.GetName().first);
    }
}

// Run the named init script and store its name
///@ ExportMethod
FO_SCRIPT_API void Server_Map_SetupScriptEx(ptr<Map> self, hstring initFunc)
{
    if (!ScriptHelpers::CallInitScript(self->GetEngine(), self, initFunc, true)) {
        throw ScriptException("Call init failed", initFunc);
    }

    // The init script may have destroyed the map
    if (!self->IsDestroyed()) {
        self->SetInitScript(initFunc);
    }
}

// Return the parent location of this map
///@ ExportMethod
FO_SCRIPT_API FO_RETURNS_PARENT ptr<Location> Server_Map_GetLocation(ptr<Map> self)
{
    auto loc {self->GetLocation()};
    return loc;
}

// Create a map item from a prototype id on a valid hex
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Server_Map_AddItem(ptr<Map> self, mpos hex, hstring protoId)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot add an item to a map that is being destroyed", self->GetId());
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    auto proto {self->GetEngine()->GetProtoItem(protoId)};

    if (!proto) {
        throw ItemManagerException("Item proto not found", protoId);
    }

    auto item {self->GetEngine()->ItemMngr.CreateItemOnHex(self, hex, proto->GetDir(), protoId, nullptr)};
    return item;
}

// Create a map item from a prototype id on a valid hex, facing the given direction
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Server_Map_AddItem(ptr<Map> self, mpos hex, mdir dir, hstring protoId)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot add an item to a map that is being destroyed", self->GetId());
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    auto item {self->GetEngine()->ItemMngr.CreateItemOnHex(self, hex, dir, protoId, nullptr)};
    return item;
}

// Create a map item from a prototype descriptor on a valid hex
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Server_Map_AddItem(ptr<Map> self, mpos hex, ptr<ProtoItem> proto)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot add an item to a map that is being destroyed", self->GetId());
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    auto item {self->GetEngine()->ItemMngr.CreateItemOnHex(self, hex, proto->GetDir(), proto->GetProtoId(), nullptr)};
    return item;
}

// Create a map item from a prototype descriptor on a valid hex, facing the given direction
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Server_Map_AddItem(ptr<Map> self, mpos hex, mdir dir, ptr<ProtoItem> proto)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot add an item to a map that is being destroyed", self->GetId());
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    auto item {self->GetEngine()->ItemMngr.CreateItemOnHex(self, hex, dir, proto->GetProtoId(), nullptr)};
    return item;
}

// Create a map item with integer property overrides on a valid hex
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Server_Map_AddItem(ptr<Map> self, mpos hex, hstring protoId, readonly_map<ItemProperty, int32_t> props)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot add an item to a map that is being destroyed", self->GetId());
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    auto proto {self->GetEngine()->GetProtoItem(protoId)};

    if (!proto) {
        throw ScriptException("Invalid item proto id arg", protoId);
    }

    Properties props_ {proto->GetProperties()->Copy()};

    for (const auto& [key, value] : props) {
        props_.SetValueAsIntProps(static_cast<int32_t>(key), value);
    }

    auto item {self->GetEngine()->ItemMngr.CreateItemOnHex(self, hex, ItemProperties {props_}.GetDir(), protoId, &props_)};
    return item;
}

// Create a map item from a prototype descriptor with integer property overrides on a valid hex
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Server_Map_AddItem(ptr<Map> self, mpos hex, ptr<ProtoItem> proto, readonly_map<ItemProperty, int32_t> props)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot add an item to a map that is being destroyed", self->GetId());
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    Properties props_ {proto->GetProperties()->Copy()};

    for (const auto& [key, value] : props) {
        props_.SetValueAsIntProps(static_cast<int32_t>(key), value);
    }

    auto item {self->GetEngine()->ItemMngr.CreateItemOnHex(self, hex, ItemProperties {props_}.GetDir(), proto->GetProtoId(), &props_)};
    return item;
}

// Return a map item by id, or null when it is absent or the id is zero
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Server_Map_GetItem(ptr<Map> self, ident_t itemId)
{
    if (!itemId) {
        return nullptr;
    }

    auto item {self->GetItem(itemId)};
    return item;
}

// Return the first map item with the given prototype id on a valid hex
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Server_Map_GetItemOnHex(ptr<Map> self, mpos hex, hstring pid)
{
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    auto item {self->GetItemOnHex(hex, pid, nullptr)};
    return item;
}

// Return the first map item with the given prototype descriptor on a valid hex
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Server_Map_GetItemOnHex(ptr<Map> self, mpos hex, ptr<ProtoItem> proto)
{
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    auto item {self->GetItemOnHex(hex, proto->GetProtoId(), nullptr)};
    return item;
}

// Return the first item on a valid hex whose integer property equals the value
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Server_Map_GetItemOnHex(ptr<Map> self, mpos hex, ItemProperty property, int32_t propertyValue)
{
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    auto prop {ScriptHelpers::GetIntConvertibleEntityProperty<Item>(self->GetEngine(), property)};
    vector<ptr<Item>> hex_items {self->GetItemsOnHex(hex)};

    for (ptr<Item> item : hex_items) {
        if (item->GetValueAsInt(prop) == propertyValue) {
            return item;
        }
    }

    return nullptr;
}

// Return the first item with the given prototype id within a non-negative radius
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Server_Map_GetItemInRadius(ptr<Map> self, mpos hex, int32_t radius, hstring pid)
{
    if (radius < 0) {
        throw ScriptException("Radius arg must not be negative", radius);
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    vector<ptr<Item>> hex_items {self->GetItemsInRadius(hex, radius)};

    for (ptr<Item> item : hex_items) {
        if (item->GetProtoId() == pid) {
            return item;
        }
    }

    return nullptr;
}

// Return the first item with the given prototype descriptor within a non-negative radius
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Server_Map_GetItemInRadius(ptr<Map> self, mpos hex, int32_t radius, ptr<ProtoItem> proto)
{
    if (radius < 0) {
        throw ScriptException("Radius arg must not be negative", radius);
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    vector<ptr<Item>> hex_items {self->GetItemsInRadius(hex, radius)};

    for (ptr<Item> item : hex_items) {
        if (item->GetProtoId() == proto->GetProtoId()) {
            return item;
        }
    }

    return nullptr;
}

// Return the first item within a non-negative radius whose integer property equals the value
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Server_Map_GetItemInRadius(ptr<Map> self, mpos hex, int32_t radius, ItemProperty property, int32_t propertyValue)
{
    if (radius < 0) {
        throw ScriptException("Radius arg must not be negative", radius);
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    auto prop {ScriptHelpers::GetIntConvertibleEntityProperty<Item>(self->GetEngine(), property)};
    vector<ptr<Item>> hex_items {self->GetItemsInRadius(hex, radius)};

    for (ptr<Item> item : hex_items) {
        if (item->GetValueAsInt(prop) == propertyValue) {
            return item;
        }
    }

    return nullptr;
}

// Return all dynamic map items
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Item>> Server_Map_GetItems(ptr<Map> self)
{
    span<ptr<Item>> items {self->GetItems()};
    return vector<ptr<Item>>(items.begin(), items.end());
}

// Return dynamic map items with the given prototype id
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Item>> Server_Map_GetItems(ptr<Map> self, hstring pid)
{
    span<ptr<Item>> map_items {self->GetItems()};

    vector<ptr<Item>> result {};
    result.reserve(map_items.size());

    for (ptr<Item> item : map_items) {
        if (item->GetProtoId() == pid) {
            result.emplace_back(item);
        }
    }

    return result;
}

// Return dynamic map items with the given prototype descriptor
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Item>> Server_Map_GetItems(ptr<Map> self, ptr<ProtoItem> proto)
{
    span<ptr<Item>> map_items {self->GetItems()};

    vector<ptr<Item>> result {};
    result.reserve(map_items.size());

    for (ptr<Item> item : map_items) {
        if (item->GetProtoId() == proto->GetProtoId()) {
            result.emplace_back(item);
        }
    }

    return result;
}

// Return dynamic map items on a valid hex
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Item>> Server_Map_GetItemsOnHex(ptr<Map> self, mpos hex)
{
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    vector<ptr<Item>> hex_items {self->GetItemsOnHex(hex)};
    return hex_items;
}

// Return dynamic map items within a non-negative radius of a valid hex
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Item>> Server_Map_GetItemsInRadius(ptr<Map> self, mpos hex, int32_t radius)
{
    if (radius < 0) {
        throw ScriptException("Radius arg must not be negative", radius);
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    return self->GetItemsInRadius(hex, radius);
}

// Return dynamic map items with the given prototype id within a non-negative radius
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Item>> Server_Map_GetItemsInRadius(ptr<Map> self, mpos hex, int32_t radius, hstring pid)
{
    if (radius < 0) {
        throw ScriptException("Radius arg must not be negative", radius);
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    vector<ptr<Item>> hex_items {self->GetItemsInRadius(hex, radius)};

    vector<ptr<Item>> result {};
    result.reserve(hex_items.size());

    for (ptr<Item> item : hex_items) {
        if (item->GetProtoId() == pid) {
            result.emplace_back(item);
        }
    }

    return result;
}

// Return dynamic map items with the given prototype descriptor within a non-negative radius
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Item>> Server_Map_GetItemsInRadius(ptr<Map> self, mpos hex, int32_t radius, ptr<ProtoItem> proto)
{
    if (radius < 0) {
        throw ScriptException("Radius arg must not be negative", radius);
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    vector<ptr<Item>> hex_items {self->GetItemsInRadius(hex, radius)};

    vector<ptr<Item>> result {};
    result.reserve(hex_items.size());

    for (ptr<Item> item : hex_items) {
        if (item->GetProtoId() == proto->GetProtoId()) {
            result.emplace_back(item);
        }
    }

    return result;
}

// Return dynamic map items whose integer property equals the value
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Item>> Server_Map_GetItems(ptr<Map> self, ItemProperty property, int32_t propertyValue)
{
    auto prop {ScriptHelpers::GetIntConvertibleEntityProperty<Item>(self->GetEngine(), property)};
    span<ptr<Item>> map_items {self->GetItems()};

    vector<ptr<Item>> result {};
    result.reserve(map_items.size());

    // The getter of a virtual property may be a script, and no list of the map is walked directly while a script runs
    for (ptr<Item> item : copy_hold_ref(map_items)) {
        if (item->GetValueAsInt(prop) == propertyValue) {
            result.emplace_back(item);
        }
    }

    return result;
}

// Return dynamic map items on a valid hex whose integer property equals the value
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Item>> Server_Map_GetItemsOnHex(ptr<Map> self, mpos hex, ItemProperty property, int32_t propertyValue)
{
    auto prop {ScriptHelpers::GetIntConvertibleEntityProperty<Item>(self->GetEngine(), property)};

    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    vector<ptr<Item>> hex_items {self->GetItemsOnHex(hex)};

    vector<ptr<Item>> result {};
    result.reserve(hex_items.size());

    for (ptr<Item> item : hex_items) {
        if (item->GetValueAsInt(prop) == propertyValue) {
            result.emplace_back(item);
        }
    }

    return result;
}

// Return dynamic map items within a non-negative radius whose integer property equals the value
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Item>> Server_Map_GetItemsInRadius(ptr<Map> self, mpos hex, int32_t radius, ItemProperty property, int32_t propertyValue)
{
    if (radius < 0) {
        throw ScriptException("Radius arg must not be negative", radius);
    }

    auto prop {ScriptHelpers::GetIntConvertibleEntityProperty<Item>(self->GetEngine(), property)};

    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    vector<ptr<Item>> hex_items {self->GetItemsInRadius(hex, radius)};

    vector<ptr<Item>> items {};
    items.reserve(hex_items.size());

    for (ptr<Item> item : hex_items) {
        if (item->GetValueAsInt(prop) == propertyValue) {
            items.emplace_back(item);
        }
    }

    return items;
}

// Removal is one-way for the life of the map instance: clients already on the map are only ever told to drop
// a static item, so taking an id back out of the list is rejected rather than silently ignored
///@ ExportMethod
FO_SCRIPT_API bool Server_Map_RemoveStaticItem(ptr<Map> self, ident_t staticItemId)
{
    if (!self->HasStaticItem(staticItemId)) {
        throw ScriptException("Static item not found on map", staticItemId);
    }
    if (self->IsRuntimeStaticItem(staticItemId)) {
        throw ScriptException("Static item is a runtime static item; unload it with UnloadRuntimeStaticItems", staticItemId);
    }

    return self->RemoveStaticItem(staticItemId);
}

// Remove a static item belonging to this map, rejecting items from another map
///@ ExportMethod
FO_SCRIPT_API bool Server_Map_RemoveStaticItem(ptr<Map> self, ptr<StaticItem> staticItem)
{
    if (self->IsRuntimeStaticItem(staticItem->GetId())) {
        throw ScriptException("Static item is a runtime static item; unload it with UnloadRuntimeStaticItems", staticItem->GetId());
    }
    // Ids are unique within one map only, so another map's item can carry the id of an item of this one
    if (staticItem->GetSourceMap() != self->GetProtoId() || !self->HasStaticItem(staticItem->GetId())) {
        throw ScriptException("Static item belongs to another map", staticItem->GetId(), staticItem->GetProtoId());
    }

    return self->RemoveStaticItem(staticItem->GetId());
}

// Load the static items of a prototype map as runtime static items so that its first hex lands at `destHex`, with baked ids plus `idOffset`, and return their ids
///@ ExportMethod
FO_SCRIPT_API vector<ident_t> Server_Map_LoadRuntimeStaticItems(ptr<Map> self, hstring mapPid, mpos destHex, int64_t idOffset)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot load static items into a map that is being destroyed", self->GetId());
    }

    auto source_proto {self->GetEngine()->GetProtoMap(mapPid)};

    if (!source_proto) {
        throw ScriptException("Map proto not found", mapPid);
    }

    return self->GetEngine()->MapMngr.LoadRuntimeStaticItems(self, source_proto, destHex, idOffset);
}

// Load the static items of a prototype map area as runtime static items so that the area's first hex lands at `destHex`, with baked ids plus `idOffset`, and return their ids
///@ ExportMethod
FO_SCRIPT_API vector<ident_t> Server_Map_LoadRuntimeStaticItems(ptr<Map> self, hstring mapPid, mpos destHex, mpos sourceHex, msize sourceSize, int64_t idOffset)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot load static items into a map that is being destroyed", self->GetId());
    }

    auto source_proto {self->GetEngine()->GetProtoMap(mapPid)};

    if (!source_proto) {
        throw ScriptException("Map proto not found", mapPid);
    }

    return self->GetEngine()->MapMngr.LoadRuntimeStaticItems(self, source_proto, destHex, sourceHex, sourceSize, idOffset);
}

// Remove runtime static items that `LoadRuntimeStaticItems` added to the map
///@ ExportMethod
FO_SCRIPT_API void Server_Map_UnloadRuntimeStaticItems(ptr<Map> self, readonly_vector<ident_t> runtimeStaticItemIds)
{
    self->GetEngine()->MapMngr.UnloadRuntimeStaticItems(self, runtimeStaticItemIds);
}

// Create the critters and dynamic items of a prototype map so that its first hex lands at `destHex` and return the created critter and map item ids
///@ ExportMethod
FO_SCRIPT_API vector<ident_t> Server_Map_GenerateContent(ptr<Map> self, hstring mapPid, mpos destHex)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot generate content on a map that is being destroyed", self->GetId());
    }

    auto source_proto {self->GetEngine()->GetProtoMap(mapPid)};

    if (!source_proto) {
        throw ScriptException("Map proto not found", mapPid);
    }

    return self->GetEngine()->MapMngr.GenerateContent(self, source_proto, destHex);
}

// Return a static map item by id
///@ ExportMethod
FO_SCRIPT_API nptr<StaticItem> Server_Map_GetStaticItem(ptr<Map> self, ident_t id)
{
    return MakeMutableScriptHandle(self->GetStaticItem(id));
}

// Return a static item with the given prototype id on a valid hex
///@ ExportMethod
FO_SCRIPT_API nptr<StaticItem> Server_Map_GetStaticItemOnHex(ptr<Map> self, mpos hex, hstring pid)
{
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    return MakeMutableScriptHandle(self->GetStaticItemOnHex(hex, pid));
}

// Return a static item with the given prototype descriptor on a valid hex
///@ ExportMethod
FO_SCRIPT_API nptr<StaticItem> Server_Map_GetStaticItemOnHex(ptr<Map> self, mpos hex, ptr<ProtoItem> proto)
{
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    return MakeMutableScriptHandle(self->GetStaticItemOnHex(hex, proto->GetProtoId()));
}

// Return static items on a valid hex
///@ ExportMethod
FO_SCRIPT_API vector<ptr<StaticItem>> Server_Map_GetStaticItemsOnHex(ptr<Map> self, mpos hex)
{
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    return MakeStaticItemHandles(self->GetStaticItemsOnHex(hex));
}

// Return static items with the given prototype id within a non-negative radius
///@ ExportMethod
FO_SCRIPT_API vector<ptr<StaticItem>> Server_Map_GetStaticItemsInRadius(ptr<Map> self, mpos hex, int32_t radius, hstring pid)
{
    if (radius < 0) {
        throw ScriptException("Radius arg must not be negative", radius);
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    return MakeStaticItemHandles(self->GetStaticItemsInRadius(hex, radius, pid));
}

// Return static items with the given prototype descriptor within a non-negative radius
///@ ExportMethod
FO_SCRIPT_API vector<ptr<StaticItem>> Server_Map_GetStaticItemsInRadius(ptr<Map> self, mpos hex, int32_t radius, ptr<ProtoItem> proto)
{
    if (radius < 0) {
        throw ScriptException("Radius arg must not be negative", radius);
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    return MakeStaticItemHandles(self->GetStaticItemsInRadius(hex, radius, proto->GetProtoId()));
}

// Return static items on a valid hex whose integer property equals the value
///@ ExportMethod
FO_SCRIPT_API vector<ptr<StaticItem>> Server_Map_GetStaticItemsOnHex(ptr<Map> self, mpos hex, ItemProperty property, int32_t propertyValue)
{
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    auto prop {ScriptHelpers::GetIntConvertibleEntityProperty<Item>(self->GetEngine(), property)};
    return SelectStaticItems(self->GetStaticItemsOnHex(hex), prop, propertyValue);
}

// Return static items within a non-negative radius whose integer property equals the value
///@ ExportMethod
FO_SCRIPT_API vector<ptr<StaticItem>> Server_Map_GetStaticItemsInRadius(ptr<Map> self, mpos hex, int32_t radius, ItemProperty property, int32_t propertyValue)
{
    if (radius < 0) {
        throw ScriptException("Radius arg must not be negative", radius);
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    auto prop {ScriptHelpers::GetIntConvertibleEntityProperty<Item>(self->GetEngine(), property)};
    return SelectStaticItems(self->GetStaticItemsInRadius(hex, radius, {}), prop, propertyValue);
}

// Return static items with the given prototype id
///@ ExportMethod
FO_SCRIPT_API vector<ptr<StaticItem>> Server_Map_GetStaticItems(ptr<Map> self, hstring pid)
{
    return MakeStaticItemHandles(self->GetStaticItems(pid));
}

// Return static items with the given prototype descriptor
///@ ExportMethod
FO_SCRIPT_API vector<ptr<StaticItem>> Server_Map_GetStaticItems(ptr<Map> self, ptr<ProtoItem> proto)
{
    return MakeStaticItemHandles(self->GetStaticItems(proto->GetProtoId()));
}

// Return static items whose integer property equals the value
///@ ExportMethod
FO_SCRIPT_API vector<ptr<StaticItem>> Server_Map_GetStaticItems(ptr<Map> self, ItemProperty property, int32_t propertyValue)
{
    auto prop {ScriptHelpers::GetIntConvertibleEntityProperty<Item>(self->GetEngine(), property)};
    return SelectStaticItems(self->GetStaticItems(), prop, propertyValue);
}

// Return all static items of this map
///@ ExportMethod
FO_SCRIPT_API vector<ptr<StaticItem>> Server_Map_GetStaticItems(ptr<Map> self)
{
    return MakeStaticItemHandles(self->GetStaticItems());
}

// Return a map critter by id
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Critter> Server_Map_GetCritter(ptr<Map> self, ident_t crid)
{
    auto cr {self->GetCritter(crid)};
    return cr;
}

// Return the first critter matching the find type on a valid hex, or null when the hex holds none
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Critter> Server_Map_GetCritterOnHex(ptr<Map> self, mpos hex, CritterFindType findType)
{
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    return self->GetCritterOnHex(hex, findType);
}

// Return the first critter matching an integer property and find type
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Critter> Server_Map_GetCritter(ptr<Map> self, CritterProperty property, int32_t propertyValue, CritterFindType findType)
{
    auto prop {ScriptHelpers::GetIntConvertibleEntityProperty<Critter>(self->GetEngine(), property)};

    for (ptr<Critter> cr : self->GetCritters(findType)) {
        if (cr->GetValueAsInt(prop) == propertyValue) {
            return cr;
        }
    }

    return nullptr;
}

// Return critters on a valid hex sorted by distance including multihex
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Critter>> Server_Map_GetCrittersOnHex(ptr<Map> self, mpos hex, CritterFindType findType)
{
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    vector<ptr<Critter>> critters {self->GetCrittersOnHex(hex, findType)};

    std::ranges::stable_sort(critters, [hex](ptr<const Critter> cr1, ptr<const Critter> cr2) {
        int32_t dist1 {GeometryHelper::GetDistance(hex, cr1->GetHex()) - cr1->GetMultihex()};
        int32_t dist2 {GeometryHelper::GetDistance(hex, cr2->GetHex()) - cr2->GetMultihex()};
        return dist1 < dist2;
    });

    return critters;
}

// Return critters within a non-negative radius of a valid hex sorted by distance
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Critter>> Server_Map_GetCrittersInRadius(ptr<Map> self, mpos hex, int32_t radius, CritterFindType findType)
{
    if (radius < 0) {
        throw ScriptException("Radius arg must not be negative", radius);
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    vector<ptr<Critter>> critters {};

    if (radius == 0) {
        critters = self->GetCrittersOnHex(hex, findType);
    }
    else {
        critters = self->GetCrittersInRadius(hex, radius, findType);
    }

    std::ranges::stable_sort(critters, [hex](ptr<const Critter> cr1, ptr<const Critter> cr2) {
        int32_t dist1 {GeometryHelper::GetDistance(hex, cr1->GetHex()) - cr1->GetMultihex()};
        int32_t dist2 {GeometryHelper::GetDistance(hex, cr2->GetHex()) - cr2->GetMultihex()};
        return dist1 < dist2;
    });

    return critters;
}

// Return the number of player critters currently on the map
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Map_GetPlayerCritterCount(ptr<Map> self)
{
    // The map already maintains this membership, so a count needs no filtered copy of the whole population
    return numeric_cast<int32_t>(self->GetPlayerCritters().size());
}

// Return map critters matching the find type
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Critter>> Server_Map_GetCritters(ptr<Map> self, CritterFindType findType)
{
    return self->GetCritters(findType);
}

// Return a snapshot of the players spectating this map
///@ ExportMethod
FO_SCRIPT_API vector<refcount_ptr<Player>> Server_Map_GetSpectatorPlayers(ptr<Map> self)
{
    // Spectator membership changes under the Player's cover, not the map's, so read the lock-guarded snapshot
    return self->GetSpectatorPlayersForSend();
}

// Return map critters matching the optional prototype id and find type
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Critter>> Server_Map_GetCritters(ptr<Map> self, hstring pid, CritterFindType findType)
{
    vector<ptr<Critter>> map_critters {self->GetCritters(findType)};
    vector<ptr<Critter>> critters {};

    critters.reserve(map_critters.size());

    for (ptr<Critter> cr : map_critters) {
        if (!pid || cr->GetProtoId() == pid) {
            critters.emplace_back(cr);
        }
    }

    return critters;
}

// Return map critters matching the given prototype descriptor and find type
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Critter>> Server_Map_GetCritters(ptr<Map> self, ptr<ProtoCritter> proto, CritterFindType findType)
{
    vector<ptr<Critter>> map_critters {self->GetCritters(findType)};
    vector<ptr<Critter>> critters {};

    critters.reserve(map_critters.size());

    for (ptr<Critter> cr : map_critters) {
        if (cr->GetProtoId() == proto->GetProtoId()) {
            critters.emplace_back(cr);
        }
    }

    return critters;
}

// Return map critters matching an integer property and find type
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Critter>> Server_Map_GetCritters(ptr<Map> self, CritterProperty property, int32_t propertyValue, CritterFindType findType)
{
    auto prop {ScriptHelpers::GetIntConvertibleEntityProperty<Critter>(self->GetEngine(), property)};
    vector<ptr<Critter>> map_critters {self->GetCritters(findType)};
    vector<ptr<Critter>> critters {};

    critters.reserve(map_critters.size());

    for (ptr<Critter> cr : map_critters) {
        if (cr->GetValueAsInt(prop) == propertyValue) {
            critters.emplace_back(cr);
        }
    }

    return critters;
}

// Trace a path and return its critters matching the find type
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Critter>> Server_Map_GetCrittersInPath(ptr<Map> self, mpos fromHex, mpos toHex, float32_t angle, int32_t dist, CritterFindType findType)
{
    auto trace_output {self->GetEngine()->MapMngr.TracePath(self, fromHex, toHex, dist, angle, nullptr, findType, false, true)};
    return TakeTracedCritters(self, trace_output);
}

// Trace a path, write pre-block and block hexes, and return its critters
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Critter>> Server_Map_GetCrittersInPath(ptr<Map> self, mpos fromHex, mpos toHex, float32_t angle, int32_t dist, CritterFindType findType, mpos& preBlockHex, mpos& blockHex)
{
    auto trace_output {self->GetEngine()->MapMngr.TracePath(self, fromHex, toHex, dist, angle, nullptr, findType, false, true)};
    preBlockHex = trace_output.PreBlock;
    blockHex = trace_output.Block;
    return TakeTracedCritters(self, trace_output);
}

// Return critters whose look distance covers the hex
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Critter>> Server_Map_GetCrittersWhoSeeHex(ptr<Map> self, mpos hex, CritterFindType findType)
{
    vector<ptr<Critter>> critters {};

    for (ptr<Critter> cr : self->GetCritters(findType)) {
        if (GeometryHelper::CheckDist(cr->GetHex(), hex, cr->GetLookDistance())) {
            critters.emplace_back(cr);
        }
    }

    return critters;
}

// Return critters whose look distance plus radius covers the hex
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Critter>> Server_Map_GetCrittersWhoSeeHex(ptr<Map> self, mpos hex, int32_t radius, CritterFindType findType)
{
    vector<ptr<Critter>> critters {};

    for (ptr<Critter> cr : self->GetCritters(findType)) {
        if (GeometryHelper::CheckDist(cr->GetHex(), hex, cr->GetLookDistance() + radius)) {
            critters.emplace_back(cr);
        }
    }

    return critters;
}

// Return critters whose look circle intersects the path
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Critter>> Server_Map_GetCrittersWhoSeePath(ptr<Map> self, mpos fromHex, mpos toHex, CritterFindType findType)
{
    vector<ptr<Critter>> critters {};

    for (ptr<Critter> cr : self->GetCritters(findType)) {
        mpos hex {cr->GetHex()};

        if (GeometryHelper::IntersectCircleLine(hex.x, hex.y, cr->GetLookDistance(), fromHex.x, fromHex.y, toHex.x, toHex.y)) {
            critters.emplace_back(cr);
        }
    }

    return critters;
}

// Trace a path and write the last hex before the first blocker
///@ ExportMethod
FO_SCRIPT_API void Server_Map_GetHexInPath(ptr<Map> self, mpos fromHex, mpos& toHex, float32_t angle, int32_t dist)
{
    auto trace_output {self->GetEngine()->MapMngr.TracePath(self, fromHex, toHex, dist, angle)};
    toHex = trace_output.PreBlock;
}

// Trace the shootable line to the hex: whether nothing blocks it, and the last hex before the first blocker
///@ ExportMethod ReadOnly
FO_SCRIPT_API bool Server_Map_TraceShootableLine(ptr<Map> self, mpos fromHex, mpos toHex, mpos& preBlockHex)
{
    auto trace_output {self->GetEngine()->MapMngr.TracePath(self, fromHex, toHex)};
    preBlockHex = trace_output.PreBlock;

    return trace_output.FullyTraced;
}

// Trace a wall-only path and write the last movable hex, or the start hex when none
///@ ExportMethod
FO_SCRIPT_API void Server_Map_GetWallHexInPath(ptr<Map> self, mpos fromHex, mpos& toHex, float32_t angle, int32_t dist)
{
    auto trace_output {self->GetEngine()->MapMngr.TracePath(self, fromHex, toHex, dist, angle, nullptr, CritterFindType::Any, true)};

    if (trace_output.HasLastMovable) {
        toHex = trace_output.LastMovable;
    }
    else {
        toHex = fromHex;
    }
}

// Returns movable cells within the radius that have an unobstructed line of sight from the origin
///@ ExportMethod
FO_SCRIPT_API vector<mpos> Server_Map_GetMovableHexesInSight(ptr<Map> self, mpos origin, int32_t radius)
{
    return self->GetMovableHexesInSight(origin, radius);
}

// Returns the path length in steps between two cells, or zero when no path exists
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Map_GetPathLength(ptr<Map> self, mpos fromHex, mpos toHex, int32_t cut, ScriptFunc<bool, ptr<Item>> gagCallabck)
{
    if (!self->GetSize().is_valid_pos(fromHex)) {
        throw ScriptException("Invalid from hex args");
    }
    if (!self->GetSize().is_valid_pos(toHex)) {
        throw ScriptException("Invalid to hex args");
    }

    function<bool(ptr<const Item>)> gag_callback {};

    if (gagCallabck) {
        gag_callback = [gag_cb = safe_alloc::make_shared<ScriptFunc<bool, ptr<Item>>>(std::move(gagCallabck))](ptr<const Item> gag) mutable {
            WorldChangeBan change_ban {};
            return gag_cb->Call(make_ptr(const_cast<Item*>(std::addressof(*gag)))) && gag_cb->GetResult();
        };
    }

    auto output {self->GetEngine()->MapMngr.FindPath(self, nullptr, fromHex, toHex, 0, cut, ipos16 {}, std::move(gag_callback))};

    if (output.Result != FindPathOutput::ResultType::Ok) {
        return 0;
    }

    return numeric_cast<int32_t>(output.Steps.size());
}

// Return the path length in steps for a critter to a valid hex, or zero when no path exists
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Map_GetPathLength(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Critter> cr, mpos toHex, int32_t cut, ScriptFunc<bool, ptr<Critter>, ptr<Item>> gagCallabck)
{
    if (!self->GetSize().is_valid_pos(toHex)) {
        throw ScriptException("Invalid to hex args");
    }

    ValidateEntityAccess(cr);

    function<bool(ptr<const Item>)> gag_callback {};

    if (gagCallabck) {
        gag_callback = [gag_cb = safe_alloc::make_shared<ScriptFunc<bool, ptr<Critter>, ptr<Item>>>(std::move(gagCallabck)), cr](ptr<const Item> gag) mutable {
            WorldChangeBan change_ban {};
            return gag_cb->Call(cr, make_ptr(const_cast<Item*>(std::addressof(*gag)))) && gag_cb->GetResult();
        };
    }

    auto output {self->GetEngine()->MapMngr.FindPath(self, cr, cr->GetHex(), toHex, cr->GetMultihex(), cut, ipos16 {}, std::move(gag_callback))};

    if (output.Result != FindPathOutput::ResultType::Ok) {
        return 0;
    }

    return numeric_cast<int32_t>(output.Steps.size());
}

// Find a path from a valid hex to any target and write its length and chosen target
///@ ExportMethod
FO_SCRIPT_API bool Server_Map_FindPathToAny(ptr<Map> self, mpos fromHex, readonly_vector<mpos> targetHexes, int32_t& pathLength, mpos& targetHex, ScriptFunc<bool, ptr<Item>> gagCallback)
{
    if (!self->GetSize().is_valid_pos(fromHex)) {
        throw ScriptException("Invalid from hex arg");
    }
    if (targetHexes.empty()) {
        throw ScriptException("Empty target hexes arg");
    }

    for (mpos candidateHex : targetHexes) {
        if (!self->GetSize().is_valid_pos(candidateHex)) {
            throw ScriptException("Invalid target hex arg");
        }
    }

    function<bool(ptr<const Item>)> gag_callback {};

    if (gagCallback) {
        gag_callback = [gag_cb = safe_alloc::make_shared<ScriptFunc<bool, ptr<Item>>>(std::move(gagCallback))](ptr<const Item> gag) mutable {
            WorldChangeBan change_ban {};
            return gag_cb->Call(make_ptr(const_cast<Item*>(std::addressof(*gag)))) && gag_cb->GetResult();
        };
    }

    auto output {self->GetEngine()->MapMngr.FindPathToAny(self, nullptr, fromHex, targetHexes, 0, std::move(gag_callback))};
    pathLength = output.Result == FindPathOutput::ResultType::Ok ? numeric_cast<int32_t>(output.Steps.size()) : 0;

    if (output.Result != FindPathOutput::ResultType::Ok && output.Result != FindPathOutput::ResultType::AlreadyHere) {
        return false;
    }

    targetHex = output.NewToHex;
    return true;
}

// Find a path for a critter to any target and write its length and chosen target
///@ ExportMethod
FO_SCRIPT_API bool Server_Map_FindPathToAny(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Critter> cr, readonly_vector<mpos> targetHexes, int32_t& pathLength, mpos& targetHex, ScriptFunc<bool, ptr<Critter>, ptr<Item>> gagCallback)
{
    if (targetHexes.empty()) {
        throw ScriptException("Empty target hexes arg");
    }

    for (mpos candidateHex : targetHexes) {
        if (!self->GetSize().is_valid_pos(candidateHex)) {
            throw ScriptException("Invalid target hex arg");
        }
    }

    ValidateEntityAccess(cr);

    function<bool(ptr<const Item>)> gag_callback {};

    if (gagCallback) {
        gag_callback = [gag_cb = safe_alloc::make_shared<ScriptFunc<bool, ptr<Critter>, ptr<Item>>>(std::move(gagCallback)), cr](ptr<const Item> gag) mutable {
            WorldChangeBan change_ban {};
            return gag_cb->Call(cr, make_ptr(const_cast<Item*>(std::addressof(*gag)))) && gag_cb->GetResult();
        };
    }

    auto output {self->GetEngine()->MapMngr.FindPathToAny(self, cr, cr->GetHex(), targetHexes, cr->GetMultihex(), std::move(gag_callback))};
    pathLength = output.Result == FindPathOutput::ResultType::Ok ? numeric_cast<int32_t>(output.Steps.size()) : 0;

    if (output.Result != FindPathOutput::ResultType::Ok && output.Result != FindPathOutput::ResultType::AlreadyHere) {
        return false;
    }

    targetHex = output.NewToHex;
    return true;
}

// Answers which target hexes are reachable from the start within the configured path-length limit
///@ ExportMethod
FO_SCRIPT_API vector<mpos> Server_Map_FindReachableHexes(ptr<Map> self, mpos fromHex, readonly_vector<mpos> targetHexes, ScriptFunc<bool, ptr<Item>> gagCallback)
{
    if (!self->GetSize().is_valid_pos(fromHex)) {
        throw ScriptException("Invalid from hex arg");
    }

    for (mpos candidateHex : targetHexes) {
        if (!self->GetSize().is_valid_pos(candidateHex)) {
            throw ScriptException("Invalid target hex arg");
        }
    }

    function<bool(ptr<const Item>)> gag_callback {};

    if (gagCallback) {
        gag_callback = [gag_cb = safe_alloc::make_shared<ScriptFunc<bool, ptr<Item>>>(std::move(gagCallback))](ptr<const Item> gag) mutable {
            WorldChangeBan change_ban {};
            return gag_cb->Call(make_ptr(const_cast<Item*>(std::addressof(*gag)))) && gag_cb->GetResult();
        };
    }

    return self->GetEngine()->MapMngr.FindReachableHexes(self, fromHex, targetHexes, std::move(gag_callback));
}

// Create a critter from a prototype id on a valid map hex and direction
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Critter> Server_Map_AddCritter(ptr<Map> self, hstring protoId, mpos hex, mdir dir)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot add a critter to a map that is being destroyed", self->GetId());
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    auto cr {self->GetEngine()->CrMngr.CreateCritterOnMap(protoId, nullptr, self, hex, dir)};
    return cr;
}

// Create a critter from a prototype descriptor on a valid map hex and direction
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Critter> Server_Map_AddCritter(ptr<Map> self, ptr<ProtoCritter> proto, mpos hex, mdir dir)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot add a critter to a map that is being destroyed", self->GetId());
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    auto cr {self->GetEngine()->CrMngr.CreateCritterOnMap(proto->GetProtoId(), nullptr, self, hex, dir)};
    return cr;
}

// Create a critter with integer property overrides on a valid map hex and direction
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Critter> Server_Map_AddCritter(ptr<Map> self, hstring protoId, mpos hex, mdir dir, readonly_map<CritterProperty, int32_t> props)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot add a critter to a map that is being destroyed", self->GetId());
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    auto proto {self->GetEngine()->GetProtoCritter(protoId)};

    if (!proto) {
        throw ScriptException("Invalid critter proto id arg", protoId);
    }

    Properties props_ {proto->GetProperties()->Copy()};

    for (const auto& [key, value] : props) {
        props_.SetValueAsIntProps(static_cast<int32_t>(key), value);
    }

    auto cr {self->GetEngine()->CrMngr.CreateCritterOnMap(protoId, &props_, self, hex, dir)};
    return cr;
}

// Create a critter from a prototype descriptor with integer property overrides on a valid map hex
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Critter> Server_Map_AddCritter(ptr<Map> self, ptr<ProtoCritter> proto, mpos hex, mdir dir, readonly_map<CritterProperty, int32_t> props)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot add a critter to a map that is being destroyed", self->GetId());
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    Properties props_ {proto->GetProperties()->Copy()};

    for (const auto& [key, value] : props) {
        props_.SetValueAsIntProps(static_cast<int32_t>(key), value);
    }

    auto cr {self->GetEngine()->CrMngr.CreateCritterOnMap(proto->GetProtoId(), &props_, self, hex, dir)};
    return cr;
}

// Create a critter with property overrides on a valid map hex and direction
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Critter> Server_Map_AddCritter(ptr<Map> self, hstring protoId, mpos hex, mdir dir, readonly_map<CritterProperty, any_t> props)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot add a critter to a map that is being destroyed", self->GetId());
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    auto proto {self->GetEngine()->GetProtoCritter(protoId)};

    if (!proto) {
        throw ScriptException("Invalid critter proto id arg", protoId);
    }

    Properties props_ {proto->GetProperties()->Copy()};

    for (const auto& [key, value] : props) {
        props_.SetValueAsAnyProps(static_cast<int32_t>(key), value);
    }

    auto cr {self->GetEngine()->CrMngr.CreateCritterOnMap(protoId, &props_, self, hex, dir)};
    return cr;
}

// Create a critter from a prototype descriptor with property overrides on a valid map hex and direction
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Critter> Server_Map_AddCritter(ptr<Map> self, ptr<ProtoCritter> proto, mpos hex, mdir dir, readonly_map<CritterProperty, any_t> props)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot add a critter to a map that is being destroyed", self->GetId());
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    Properties props_ {proto->GetProperties()->Copy()};

    for (const auto& [key, value] : props) {
        props_.SetValueAsAnyProps(static_cast<int32_t>(key), value);
    }

    auto cr {self->GetEngine()->CrMngr.CreateCritterOnMap(proto->GetProtoId(), &props_, self, hex, dir)};
    return cr;
}

// Return whether the hex lies inside the map bounds
///@ ExportMethod
FO_SCRIPT_API bool Server_Map_IsHexValid(ptr<Map> self, mpos hex)
{
    return self->GetSize().is_valid_pos(hex);
}

// Return whether a valid map hex is movable
///@ ExportMethod
FO_SCRIPT_API bool Server_Map_IsHexMovable(ptr<Map> self, mpos hex)
{
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    return self->IsHexMovable(hex);
}

// Return whether the hex and its neighborhood within the given radius are free for movement
///@ ExportMethod
FO_SCRIPT_API bool Server_Map_IsHexesMovable(ptr<Map> self, mpos hex, int32_t radius)
{
    if (radius < 0) {
        throw ScriptException("Radius arg must not be negative", radius);
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    return self->IsHexesMovable(hex, radius);
}

// Return whether a valid map hex is shootable
///@ ExportMethod
FO_SCRIPT_API bool Server_Map_IsHexShootable(ptr<Map> self, mpos hex)
{
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    return self->IsHexShootable(hex);
}

// Return whether a valid map hex lies outside an indoor area
///@ ExportMethod
FO_SCRIPT_API bool Server_Map_IsOutsideArea(ptr<Map> self, mpos hex)
{
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    return self->IsOutsideArea(hex);
}

///@ ApiContract script.method.server.Map.IsMoveDestination experimental Since=2026.1.215-dev
// Return whether a critter of the find type other than ignoreCr is moving to a valid map hex or has reserved it as its move destination
///@ ExportMethod
FO_SCRIPT_API bool Server_Map_IsMoveDestination(ptr<Map> self, mpos hex, CritterFindType findType, nptr<Critter> ignoreCr)
{
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    return self->IsMoveDestination(hex, findType, ignoreCr);
}

// Return the hexes a prototype item would cover if placed on a valid hex facing the given direction, origin first
///@ ExportMethod
FO_SCRIPT_API vector<mpos> Server_Map_GetItemFootprintHexes(ptr<Map> self, ptr<ProtoItem> proto, mpos hex, mdir dir)
{
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    return ItemFootprint::GetHexes(*self->GetEngine(), *proto, hex, dir, self->GetSize());
}

// Return the hexes covered by a static item of this map, origin first
///@ ExportMethod
FO_SCRIPT_API vector<mpos> Server_Map_GetStaticItemFootprintHexes(ptr<Map> self, ptr<StaticItem> staticItem)
{
    if (self->GetStaticItem(staticItem->GetId()) != staticItem) {
        throw ScriptException("Static item belongs to another map", staticItem->GetId(), staticItem->GetProtoId());
    }

    return staticItem->GetFootprintHexes();
}

// Set manual blocking for a valid map hex with optional full blocking
///@ ExportMethod
FO_SCRIPT_API void Server_Map_BlockHex(ptr<Map> self, mpos hex, bool full)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot modify a map that is being destroyed", self->GetId());
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    self->SetHexManualBlock(hex, true, full);
}

// Clear manual blocking for a valid map hex
///@ ExportMethod
FO_SCRIPT_API void Server_Map_UnblockHex(ptr<Map> self, mpos hex)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot modify a map that is being destroyed", self->GetId());
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    self->SetHexManualBlock(hex, false, false);
}

// Move player critters off the map, destroy its other critters and items, and generate the map again; with an OnMapGenerate handler the caller also covers the location
///@ ExportMethod
FO_SCRIPT_API void Server_Map_Regenerate(ptr<Map> self)
{
    self->GetEngine()->MapMngr.RegenerateMap(self);
}

// Move a hex one step in a direction using map bounds and return whether it moved
///@ ExportMethod
FO_SCRIPT_API bool Server_Map_MoveHexByDir(ptr<Map> self, mpos& hex, mdir dir)
{
    if (GeometryHelper::MoveHexByDir(hex, dir, self->GetSize())) {
        return true;
    }
    else {
        return false;
    }
}

// Move a hex up to the given steps in a direction and return the completed steps
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Map_MoveHexByDir(ptr<Map> self, mpos& hex, mdir dir, int32_t steps)
{
    int32_t result {0};

    for (int32_t i {0}; i < steps; i++) {
        if (GeometryHelper::MoveHexByDir(hex, dir, self->GetSize())) {
            result++;
        }
        else {
            break;
        }
    }

    return result;
}

// Verify map triggers for a critter crossing into a valid hex from the previous direction
///@ ExportMethod
FO_SCRIPT_API void Server_Map_VerifyTrigger(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Critter> cr, mpos hex, mdir dir)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot modify a map that is being destroyed", self->GetId());
    }
    if (!self->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    ValidateEntityAccess(cr);

    mpos from_hex {hex};

    if (GeometryHelper::MoveHexByDir(from_hex, dir.reverse(), self->GetSize())) {
        self->VerifyTrigger(cr, from_hex, hex, dir);
    }
}

FO_END_NAMESPACE
