// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "EntitySync.h"
#include "FileSystem.h"
#include "Geometry.h"
#include "NetworkServer.h"
#include "Platform.h"
#include "PropertiesSerializer.h"
#include "ScriptSystem.h"
#include "Server.h"
#include "ServerImage.h"

FO_BEGIN_NAMESPACE

// Script-facing lookups treat an entity inside its destroy window as already gone: whatever adds to it or moves
// it throws, so handing one out would force IsDestroying boilerplate at every call site
template<typename T>
static auto DropDestroyingEntity(FO_LTA_ACCEPTS_DESTROYED refcount_nptr<T> entity) -> refcount_nptr<T>
{
    // FO_LTA_KEEP: Scripts get no entity whose end has begun, because whatever adds to it or moves it would refuse
    if (entity && entity->IsDestroying()) {
        return refcount_nptr<T> {};
    }

    return entity;
}

// Returns immutable metadata for the current content update catalog
///@ ExportMethod
FO_SCRIPT_API vector<refcount_ptr<ContentUpdateArtifact>> Server_Game_GetContentUpdateCatalog(ptr<ServerEngine> server)
{
    return server->GetContentUpdateCatalog();
}

// Adds or refreshes an external source for a content update artifact
///@ ExportMethod
FO_SCRIPT_API bool Server_Game_UpsertContentUpdateSource(ptr<ServerEngine> server, uint64_t generation, uint32_t fileId, string_view expectedSha256, string_view provider, string_view sourceKey, string_view transport, string_view locator, int32_t priority, int64_t expiresAt)
{
    Sha256Digest expected_sha256 {};

    if (!TryParseSha256Digest(expectedSha256, expected_sha256)) {
        throw ScriptException("Invalid content update artifact SHA-256", expectedSha256);
    }

    ContentUpdateSource source {
        .Provider = string(provider),
        .SourceKey = string(sourceKey),
        .Transport = string(transport),
        .Locator = string(locator),
        .Priority = priority,
        .ExpiresAt = expiresAt,
    };

    return server->UpsertContentUpdateSource(generation, fileId, expected_sha256, std::move(source));
}

// Removes one external source from a content update artifact
///@ ExportMethod
FO_SCRIPT_API bool Server_Game_RemoveContentUpdateSource(ptr<ServerEngine> server, uint64_t generation, uint32_t fileId, string_view expectedSha256, string_view provider, string_view sourceKey)
{
    Sha256Digest expected_sha256 {};

    if (!TryParseSha256Digest(expectedSha256, expected_sha256)) {
        throw ScriptException("Invalid content update artifact SHA-256", expectedSha256);
    }

    return server->RemoveContentUpdateSource(generation, fileId, expected_sha256, provider, sourceKey);
}

// Removes external sources for a provider from the content update catalog
///@ ExportMethod
FO_SCRIPT_API bool Server_Game_ClearContentUpdateSources(ptr<ServerEngine> server, uint64_t generation, string_view provider)
{
    return server->ClearContentUpdateSources(generation, provider);
}

// Returns an external source the server currently offers together with the client reports it received, or null when the generation is stale or the source is absent or expired
///@ ExportMethod PassOwnership
FO_SCRIPT_API nptr<ContentUpdateSourceState> Server_Game_GetContentUpdateSource(ptr<ServerEngine> server, uint64_t generation, uint32_t fileId, string_view provider, string_view sourceKey)
{
    auto source {server->GetContentUpdateSource(generation, fileId, provider, sourceKey)};
    return source ? source.take_not_null().release_ownership() : nullptr;
}

// Create a detached critter from a prototype id
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Critter> Server_Game_CreateCritter(ptr<ServerEngine> server, hstring protoId, bool forPlayer)
{
    auto cr {server->CreateCritter(protoId, forPlayer)};
    return cr;
}

// Create a detached critter from a prototype descriptor
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Critter> Server_Game_CreateCritter(ptr<ServerEngine> server, ptr<ProtoCritter> proto, bool forPlayer)
{
    auto cr {server->CreateCritter(proto->GetProtoId(), forPlayer)};
    return cr;
}

// Create a detached critter with property overrides
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Critter> Server_Game_CreateCritter(ptr<ServerEngine> server, hstring protoId, bool forPlayer, readonly_map<CritterProperty, any_t> props)
{
    auto proto {server->GetProtoCritter(protoId)};

    if (!proto) {
        throw ScriptException("Invalid critter proto id arg", protoId);
    }

    Properties props_ {proto->GetProperties()->Copy()};

    for (const auto& [key, value] : props) {
        props_.SetValueAsAnyProps(static_cast<int32_t>(key), value);
    }

    auto props_ptr {make_nptr(&props_)};
    auto cr {server->CreateCritter(protoId, forPlayer, props_ptr)};
    return cr;
}

// Create a detached critter from a prototype descriptor with property overrides
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Critter> Server_Game_CreateCritter(ptr<ServerEngine> server, ptr<ProtoCritter> proto, bool forPlayer, readonly_map<CritterProperty, any_t> props)
{
    Properties props_ {proto->GetProperties()->Copy()};

    for (const auto& [key, value] : props) {
        props_.SetValueAsAnyProps(static_cast<int32_t>(key), value);
    }

    auto props_ptr {make_nptr(&props_)};
    auto cr {server->CreateCritter(proto->GetProtoId(), forPlayer, props_ptr)};
    return cr;
}

// Load a stored critter
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Critter> Server_Game_LoadCritter(ptr<ServerEngine> server, ident_t crId, bool forPlayer)
{
    auto cr {server->LoadCritter(crId, forPlayer)};
    return cr;
}

// Load a stored critter onto a map
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Critter> Server_Game_LoadCritter(ptr<ServerEngine> server, ident_t crId, bool forPlayer, FO_LTA_REQUIRES_COVER ptr<Map> map)
{
    ValidateEntityAccess(map);

    auto cr {server->LoadCritter(crId, forPlayer, map)};
    return cr;
}

// Unload a critter from simulation
///@ ExportMethod
FO_SCRIPT_API void Server_Game_UnloadCritter(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Critter> cr)
{
    ValidateEntityAccess(cr);
    // FO_LTA_KEEP: A script covers the holder too. Otherwise the call would wait for its lock itself, and others could change
    // what the script has just checked
    ValidateEntityAccess(cr->GetParentRaw());

    server->UnloadCritter(cr);
}

// Delete an unloaded critter record by id
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DestroyUnloadedCritter(ptr<ServerEngine> server, ident_t crId)
{
    server->DestroyUnloadedCritter(crId);
}

// Distance and the hexes it is measured between, the first hex belongs to the first entity
struct ContactResult
{
    int32_t Distance {};
    mpos First {};
    mpos Second {};
};

// Shrinks a distance by the critter multihex radius, keeping the arithmetic of the distance queries
static auto ReduceByMultihex(int32_t dist, int32_t multihex) -> int32_t
{
    return multihex < dist ? dist - multihex : 0;
}

// Critter body to any hex, the body hex is the one nearest to the target
static auto MeasureCritterToHex(ptr<Critter> cr, mpos hex) -> ContactResult
{
    int32_t dist {GeometryHelper::GetDistance(cr->GetHex(), hex)};
    mpos body_hex {GeometryHelper::GetBodyContactHex(cr->GetHex(), cr->GetMultihex(), hex)};

    return {ReduceByMultihex(dist, cr->GetMultihex()), body_hex, hex};
}

// Critter body to the nearest hex of a footprint
static auto MeasureCritterToFootprint(ptr<Critter> cr, const_span<mpos> footprint) -> ContactResult
{
    mpos footprint_hex {GeometryHelper::FindNearestHexes(vector<mpos> {cr->GetHex()}, footprint).second};

    return MeasureCritterToHex(cr, footprint_hex);
}

// Nearest hex of a footprint to any hex
static auto MeasureFootprintToHex(const_span<mpos> footprint, mpos hex) -> ContactResult
{
    mpos footprint_hex {GeometryHelper::FindNearestHexes(footprint, vector<mpos> {hex}).first};

    return {GeometryHelper::GetDistance(footprint_hex, hex), footprint_hex, hex};
}

static void ValidateCritterOnMap(ptr<Critter> cr)
{
    ValidateEntityAccess(cr);

    if (!cr->GetMapId()) {
        throw ScriptException("Critter not on map");
    }
}

static void ValidateItemOnMap(ptr<Item> item)
{
    ValidateEntityAccess(item);

    if (!item->GetMapId()) {
        throw ScriptException("Item not on map");
    }
}

// Only contact queries refuse a hex outside the map, the distance queries accept any hex
static void ValidateContactHex(refcount_nptr<Map> map, mpos hex)
{
    FO_VERIFY_AND_THROW(map, "Missing map instance");

    ValidateEntityAccess(map);

    msize map_size {map->GetSize()};

    if (!map_size.is_valid_pos(hex)) {
        throw ScriptException("Hex is outside the map", hex);
    }
}

// Return the surface distance between two critters on the same map and write the hexes of their bodies it is measured between
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetContactHexes(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Critter> cr1, FO_LTA_REQUIRES_COVER ptr<Critter> cr2, mpos& hex1, mpos& hex2)
{
    ignore_unused(server);

    ValidateEntityAccess(cr1);
    ValidateEntityAccess(cr2);

    if (cr1->GetMapId() != cr2->GetMapId()) {
        throw ScriptException("Critters different maps");
    }
    if (!cr1->GetMapId()) {
        throw ScriptException("Critters not on map");
    }

    int32_t dist {GeometryHelper::GetDistance(cr1->GetHex(), cr2->GetHex())};
    mpos cr1_hex {GeometryHelper::GetBodyContactHex(cr1->GetHex(), cr1->GetMultihex(), cr2->GetHex())};
    mpos cr2_hex {GeometryHelper::GetBodyContactHex(cr2->GetHex(), cr2->GetMultihex(), cr1_hex)};

    hex1 = cr1_hex;
    hex2 = cr2_hex;
    return ReduceByMultihex(dist, cr1->GetMultihex() + cr2->GetMultihex());
}

// Return the distance between the nearest footprint hexes of two items on the same map and write those hexes
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetContactHexes(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Item> item1, FO_LTA_REQUIRES_COVER ptr<Item> item2, mpos& hex1, mpos& hex2)
{
    ignore_unused(server);

    ValidateEntityAccess(item1);
    ValidateEntityAccess(item2);

    if (item1->GetMapId() != item2->GetMapId()) {
        throw ScriptException("Items different maps");
    }
    if (!item1->GetMapId()) {
        throw ScriptException("Items not on map");
    }

    auto nearest {GeometryHelper::FindNearestHexes(item1->GetFootprintHexes(), item2->GetFootprintHexes())};

    hex1 = nearest.first;
    hex2 = nearest.second;
    return GeometryHelper::GetDistance(nearest.first, nearest.second);
}

// Return the surface distance from a critter to the nearest footprint hex of an item on the same map and write the contact hexes
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetContactHexes(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Critter> cr, FO_LTA_REQUIRES_COVER ptr<Item> item, mpos& crHex, mpos& itemHex)
{
    ignore_unused(server);

    ValidateEntityAccess(cr);
    ValidateEntityAccess(item);

    if (cr->GetMapId() != item->GetMapId()) {
        throw ScriptException("Critter/Item different maps");
    }
    if (!cr->GetMapId()) {
        throw ScriptException("Critter/Item not on map");
    }

    auto contacts {MeasureCritterToFootprint(cr, item->GetFootprintHexes())};

    crHex = contacts.First;
    itemHex = contacts.Second;
    return contacts.Distance;
}

// Return the surface distance from the nearest footprint hex of an item to a critter on the same map and write the contact hexes
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetContactHexes(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Item> item, FO_LTA_REQUIRES_COVER ptr<Critter> cr, mpos& itemHex, mpos& crHex)
{
    ignore_unused(server);

    ValidateEntityAccess(item);
    ValidateEntityAccess(cr);

    if (cr->GetMapId() != item->GetMapId()) {
        throw ScriptException("Item/Critter different maps");
    }
    if (!cr->GetMapId()) {
        throw ScriptException("Item/Critter not on map");
    }

    auto contacts {MeasureCritterToFootprint(cr, item->GetFootprintHexes())};

    crHex = contacts.First;
    itemHex = contacts.Second;
    return contacts.Distance;
}

// Return the surface distance from a critter to the nearest footprint hex of a static item on the critter map and write the contact hexes
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetContactHexes(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Critter> cr, ptr<StaticItem> staticItem, mpos& crHex, mpos& itemHex)
{
    ignore_unused(server);

    ValidateEntityAccess(cr);

    if (!cr->GetMapId()) {
        throw ScriptException("Critter/StaticItem not on map");
    }

    auto map {cr->GetParent<Map>()};
    FO_VERIFY_AND_THROW(map, "Missing map instance");

    ValidateEntityAccess(map);

    if (map->GetStaticItem(staticItem->GetId()) != staticItem) {
        throw ScriptException("Critter/StaticItem different maps");
    }

    auto contacts {MeasureCritterToFootprint(cr, staticItem->GetFootprintHexes())};

    crHex = contacts.First;
    itemHex = contacts.Second;
    return contacts.Distance;
}

// Return the surface distance from the nearest footprint hex of a static item to a critter on the static item map and write the contact hexes
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetContactHexes(ptr<ServerEngine> server, ptr<StaticItem> staticItem, FO_LTA_REQUIRES_COVER ptr<Critter> cr, mpos& itemHex, mpos& crHex)
{
    return Server_Game_GetContactHexes(server, cr, staticItem, crHex, itemHex);
}

// Return the surface distance from a critter on a map to a hex of that map and write the contact hexes; throws when the hex is outside the map
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetContactHexes(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Critter> cr, mpos hex, mpos& crHex, mpos& targetHex)
{
    ignore_unused(server);

    ValidateCritterOnMap(cr);
    ValidateContactHex(cr->GetParent<Map>(), hex);

    auto contacts {MeasureCritterToHex(cr, hex)};

    crHex = contacts.First;
    targetHex = contacts.Second;
    return contacts.Distance;
}

// Return the surface distance from a hex of a map to a critter on that map and write the contact hexes; throws when the hex is outside the map
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetContactHexes(ptr<ServerEngine> server, mpos hex, FO_LTA_REQUIRES_COVER ptr<Critter> cr, mpos& targetHex, mpos& crHex)
{
    return Server_Game_GetContactHexes(server, cr, hex, crHex, targetHex);
}

// Return the distance from the nearest footprint hex of an item on a map to a hex of that map and write the contact hexes; throws when the hex is outside the map
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetContactHexes(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Item> item, mpos hex, mpos& itemHex, mpos& targetHex)
{
    ignore_unused(server);

    ValidateItemOnMap(item);
    ValidateContactHex(item->GetParent<Map>(), hex);

    auto contacts {MeasureFootprintToHex(item->GetFootprintHexes(), hex)};

    itemHex = contacts.First;
    targetHex = contacts.Second;
    return contacts.Distance;
}

// Return the distance from a hex of a map to the nearest footprint hex of an item on that map and write the contact hexes; throws when the hex is outside the map
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetContactHexes(ptr<ServerEngine> server, mpos hex, FO_LTA_REQUIRES_COVER ptr<Item> item, mpos& targetHex, mpos& itemHex)
{
    return Server_Game_GetContactHexes(server, item, hex, itemHex, targetHex);
}

// Return the surface distance between two critters on the same map
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetDistance(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Critter> cr1, FO_LTA_REQUIRES_COVER ptr<Critter> cr2)
{
    mpos hex1 {};
    mpos hex2 {};
    return Server_Game_GetContactHexes(server, cr1, cr2, hex1, hex2);
}

// Return the distance between the nearest footprint hexes of two items on the same map
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetDistance(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Item> item1, FO_LTA_REQUIRES_COVER ptr<Item> item2)
{
    mpos hex1 {};
    mpos hex2 {};
    return Server_Game_GetContactHexes(server, item1, item2, hex1, hex2);
}

// Return the surface distance from a critter to the nearest footprint hex of an item on the same map
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetDistance(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Critter> cr, FO_LTA_REQUIRES_COVER ptr<Item> item)
{
    mpos cr_hex {};
    mpos item_hex {};
    return Server_Game_GetContactHexes(server, cr, item, cr_hex, item_hex);
}

// Return the surface distance from a critter to the nearest footprint hex of a static item on the critter map
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetDistance(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Critter> cr, ptr<StaticItem> staticItem)
{
    mpos cr_hex {};
    mpos item_hex {};
    return Server_Game_GetContactHexes(server, cr, staticItem, cr_hex, item_hex);
}

// Return the surface distance from the nearest footprint hex of an item to a critter on the same map
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetDistance(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Item> item, FO_LTA_REQUIRES_COVER ptr<Critter> cr)
{
    mpos item_hex {};
    mpos cr_hex {};
    return Server_Game_GetContactHexes(server, item, cr, item_hex, cr_hex);
}

// Return the surface distance from the nearest footprint hex of a static item to a critter on the static item map
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetDistance(ptr<ServerEngine> server, ptr<StaticItem> staticItem, FO_LTA_REQUIRES_COVER ptr<Critter> cr)
{
    mpos item_hex {};
    mpos cr_hex {};
    return Server_Game_GetContactHexes(server, staticItem, cr, item_hex, cr_hex);
}

// Return the surface distance from a critter on a map to a hex
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetDistance(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Critter> cr, mpos hex)
{
    ignore_unused(server);

    ValidateCritterOnMap(cr);

    return MeasureCritterToHex(cr, hex).Distance;
}

// Return the surface distance from a hex to a critter on a map
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetDistance(ptr<ServerEngine> server, mpos hex, FO_LTA_REQUIRES_COVER ptr<Critter> cr)
{
    return Server_Game_GetDistance(server, cr, hex);
}

// Return the distance from the nearest footprint hex of an item on a map to a hex
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetDistance(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Item> item, mpos hex)
{
    ignore_unused(server);

    ValidateItemOnMap(item);

    return MeasureFootprintToHex(item->GetFootprintHexes(), hex).Distance;
}

// Return the distance from a hex to the nearest footprint hex of an item on a map
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetDistance(ptr<ServerEngine> server, mpos hex, FO_LTA_REQUIRES_COVER ptr<Item> item)
{
    return Server_Game_GetDistance(server, item, hex);
}

// Return a live item by id after rejecting a zero id, or null when it is missing or destroying
///@ ExportMethod PassOwnership
FO_SCRIPT_API nptr<Item> Server_Game_GetItem(ptr<ServerEngine> server, ident_t itemId)
{
    if (!itemId) {
        throw ScriptException("Item id arg is zero");
    }

    auto item {DropDestroyingEntity(server->EntityMngr.GetItem(itemId))};
    return item ? item.take_not_null().release_ownership() : nullptr;
}

// Creates an item from the supplied prototype id and returns it with synchronization cover
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Server_Game_CreateItem(ptr<ServerEngine> server, hstring protoId)
{
    if (!server->GetProtoItem(protoId)) {
        throw ScriptException("Invalid item proto id arg", protoId);
    }

    return server->ItemMngr.CreateItem(protoId, nullptr);
}

// Creates an item from the supplied prototype descriptor and returns it with synchronization cover
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Server_Game_CreateItem(ptr<ServerEngine> server, ptr<ProtoItem> proto)
{
    return server->ItemMngr.CreateItem(proto->GetProtoId(), nullptr);
}

// Creates an item with integer property overrides applied before OnItemInit and returns it with synchronization cover
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Server_Game_CreateItem(ptr<ServerEngine> server, hstring protoId, readonly_map<ItemProperty, int32_t> props)
{
    auto proto {server->GetProtoItem(protoId)};

    if (!proto) {
        throw ScriptException("Invalid item proto id arg", protoId);
    }

    // The properties are applied before OnItemInit, so init handlers see them
    Properties item_props {proto->GetProperties()->Copy()};

    for (const auto& [key, value] : props) {
        item_props.SetValueAsIntProps(static_cast<int32_t>(key), value);
    }

    return server->ItemMngr.CreateItem(protoId, &item_props);
}

// Creates an item with mutable property overrides applied before OnItemInit and returns it with synchronization cover
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Server_Game_CreateItem(ptr<ServerEngine> server, hstring protoId, readonly_map<ItemProperty, any_t> props)
{
    auto proto {server->GetProtoItem(protoId)};

    if (!proto) {
        throw ScriptException("Invalid item proto id arg", protoId);
    }

    Properties item_props {proto->GetProperties()->Copy()};

    for (const auto& [key, value] : props) {
        item_props.SetValueAsAnyProps(static_cast<int32_t>(key), value);
    }

    return server->ItemMngr.CreateItem(protoId, &item_props);
}

// Clones the complete live item and returns the new item with synchronization cover
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Server_Game_CloneItem(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Item> item)
{
    ValidateEntityAccess(item);

    if (item->IsDestroying()) {
        throw ScriptException("Cannot clone an item that is being destroyed", item->GetId());
    }

    return server->ItemMngr.CloneItem(item);
}

// Moves the complete item to the destination critter and returns it, or null if the move removes it
///@ ExportMethod
FO_SCRIPT_API nptr<Item> Server_Game_MoveItem(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Item> item, FO_LTA_REQUIRES_COVER ptr<Critter> toCr)
{
    ValidateEntityAccess(item);
    ValidateEntityAccess(item->GetParentRaw());
    ValidateEntityAccess(toCr);

    return server->ItemMngr.MoveItem(item, toCr);
}

// Move the item to a valid hex on a map keeping its current direction and return it
///@ ExportMethod
FO_SCRIPT_API nptr<Item> Server_Game_MoveItem(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Item> item, FO_LTA_REQUIRES_COVER ptr<Map> toMap, mpos toHex)
{
    ValidateEntityAccess(item);
    ValidateEntityAccess(item->GetParentRaw());
    ValidateEntityAccess(toMap);

    if (!toMap->GetSize().is_valid_pos(toHex)) {
        throw ScriptException("Invalid hexex args");
    }

    auto moved_item {server->ItemMngr.MoveItem(item, toMap, toHex, item->GetDir())};
    return moved_item;
}

// Move the item to a valid hex on a map facing the given direction and return it
///@ ExportMethod
FO_SCRIPT_API nptr<Item> Server_Game_MoveItem(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Item> item, FO_LTA_REQUIRES_COVER ptr<Map> toMap, mpos toHex, mdir toDir)
{
    ValidateEntityAccess(item);
    ValidateEntityAccess(item->GetParentRaw());
    ValidateEntityAccess(toMap);

    if (!toMap->GetSize().is_valid_pos(toHex)) {
        throw ScriptException("Invalid hexex args");
    }

    auto moved_item {server->ItemMngr.MoveItem(item, toMap, toHex, toDir)};
    return moved_item;
}

// Move the item into a container and return it
///@ ExportMethod
FO_SCRIPT_API nptr<Item> Server_Game_MoveItem(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Item> item, FO_LTA_REQUIRES_COVER ptr<Item> toCont)
{
    ValidateEntityAccess(item);
    ValidateEntityAccess(item->GetParentRaw());
    ValidateEntityAccess(toCont);

    return server->ItemMngr.MoveItem(item, toCont);
}

// Move each non-null live item to a critter
///@ ExportMethod
FO_SCRIPT_API void Server_Game_MoveItems(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER readonly_vector<nptr<Item>> items, FO_LTA_REQUIRES_COVER ptr<Critter> toCr)
{
    ValidateEntityAccess(toCr);

    for (nptr<Item> item : items) {
        if (item && !item->IsDestroyed()) {
            // FO_LTA_KEEP: The loop below asks again, but the whole list is refused before its first item moves
            ValidateEntityAccess(item);
            ValidateEntityAccess(item->GetParentRaw());
        }
    }

    for (nptr<Item> item : items) {
        if (!item) {
            continue;
        }

        // FO_LTA_KEEP: Skips an item that events of the items before it have destroyed; the check below would throw
        if (item->IsDestroyed()) {
            continue;
        }

        // The items left in the list stay with their holders
        if (toCr->IsDestroying()) {
            break;
        }

        // Events of the items before it may have given the item to someone else
        ValidateEntityAccess(item);
        ValidateEntityAccess(item->GetParentRaw());
        server->ItemMngr.MoveItem(item, toCr);
    }
}

// Move each non-null live item to a valid hex on a map
///@ ExportMethod
FO_SCRIPT_API void Server_Game_MoveItems(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER readonly_vector<nptr<Item>> items, FO_LTA_REQUIRES_COVER ptr<Map> toMap, mpos toHex)
{
    ValidateEntityAccess(toMap);

    for (auto item : items) {
        if (item && !item->IsDestroyed()) {
            // FO_LTA_KEEP: The loop below asks again, but the whole list is refused before its first item moves
            ValidateEntityAccess(item);
            ValidateEntityAccess(item->GetParentRaw());
        }
    }

    if (!toMap->GetSize().is_valid_pos(toHex)) {
        throw ScriptException("Invalid hexex args");
    }

    for (auto item : items) {
        if (!item) {
            continue;
        }

        // FO_LTA_KEEP: Skips an item that events of the items before it have destroyed; the check below would throw
        if (item->IsDestroyed()) {
            continue;
        }

        // The items left in the list stay with their holders
        if (toMap->IsDestroying()) {
            break;
        }

        // Events of the items before it may have given the item to someone else
        ValidateEntityAccess(item);
        ValidateEntityAccess(item->GetParentRaw());
        server->ItemMngr.MoveItem(item, toMap, toHex, item->GetDir());
    }
}

// Move each non-null live item into a container
///@ ExportMethod
FO_SCRIPT_API void Server_Game_MoveItems(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER readonly_vector<nptr<Item>> items, FO_LTA_REQUIRES_COVER ptr<Item> toCont)
{
    ValidateEntityAccess(toCont);

    for (auto item : items) {
        if (item && !item->IsDestroyed()) {
            // FO_LTA_KEEP: The loop below asks again, but the whole list is refused before its first item moves
            ValidateEntityAccess(item);
            ValidateEntityAccess(item->GetParentRaw());
        }
    }

    for (auto item : items) {
        if (!item) {
            continue;
        }

        // FO_LTA_KEEP: Skips an item that events of the items before it have destroyed; the check below would throw
        if (item->IsDestroyed()) {
            continue;
        }

        // The items left in the list stay with their holders
        if (toCont->IsDestroying()) {
            break;
        }

        // Events of the items before it may have given the item to someone else
        ValidateEntityAccess(item);
        ValidateEntityAccess(item->GetParentRaw());
        server->ItemMngr.MoveItem(item, toCont);
    }
}

// Destroy the entity subtree when the entity is non-null
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DestroyEntity(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER nptr<ServerEntity> entity)
{
    if (entity) {
        ValidateEntityAccess(entity);
        ValidateEntityAccess(entity->GetParentRaw());

        server->EntityMngr.DestroyEntity(entity);
    }
}

// Destroy each non-null entity subtree
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DestroyEntities(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER readonly_vector<nptr<ServerEntity>> entities)
{
    for (auto entity : entities) {
        // The end of an earlier one may have taken it along
        if (entity && !entity->IsDestroyed()) {
            ValidateEntityAccess(entity);
            ValidateEntityAccess(entity->GetParentRaw());

            server->EntityMngr.DestroyEntity(entity);
        }
    }
}

// Destroy the item subtree when the item is non-null
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DestroyItem(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER nptr<Item> item)
{
    if (item) {
        ValidateEntityAccess(item);
        ValidateEntityAccess(item->GetParentRaw());

        server->ItemMngr.DestroyItem(item);
    }
}

// Destroy each non-null item subtree
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DestroyItems(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER readonly_vector<nptr<Item>> items)
{
    for (nptr<Item> item : items) {
        // The end of an earlier one may have taken it along
        if (item && !item->IsDestroyed()) {
            ValidateEntityAccess(item);
            ValidateEntityAccess(item->GetParentRaw());

            server->ItemMngr.DestroyItem(item);
        }
    }
}

// Destroy a non-player critter subtree
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DestroyCritter(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER nptr<Critter> cr)
{
    if (cr) {
        ValidateEntityAccess(cr);

        if (!cr->GetControlledByPlayer()) {
            // FO_LTA_KEEP: A script covers the holder too. Otherwise the call would wait for its lock itself, and others could
            // change what the script has just checked
            ValidateEntityAccess(cr->GetParentRaw());

            server->CrMngr.DestroyCritter(cr);
        }
    }
}

// Destroy each non-null non-player critter subtree
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DestroyCritters(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER readonly_vector<nptr<Critter>> critters)
{
    for (nptr<Critter> cr : critters) {
        // The end of an earlier one may have taken it along
        if (cr && !cr->IsDestroyed()) {
            ValidateEntityAccess(cr);

            if (!cr->GetControlledByPlayer()) {
                // FO_LTA_KEEP: A script covers the holder too. Otherwise the call would wait for its lock itself, and others
                // could change what the script has just checked
                ValidateEntityAccess(cr->GetParentRaw());

                server->CrMngr.DestroyCritter(cr);
            }
        }
    }
}

// Create a location from a prototype id
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Location> Server_Game_CreateLocation(ptr<ServerEngine> server, hstring protoId)
{
    auto loc {server->MapMngr.CreateLocation(protoId)};
    return loc;
}

// Create a location from a prototype descriptor
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Location> Server_Game_CreateLocation(ptr<ServerEngine> server, ptr<ProtoLocation> proto)
{
    auto loc {server->MapMngr.CreateLocation(proto->GetProtoId())};
    return loc;
}

// Create a location with child maps from prototype ids
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Location> Server_Game_CreateLocation(ptr<ServerEngine> server, hstring protoId, readonly_vector<hstring> map_pids)
{
    auto loc {server->MapMngr.CreateLocation(protoId, map_pids)};
    return loc;
}

static auto CreateLocationWithProperties(ptr<ServerEngine> server, hstring proto_id, const_span<hstring> map_pids, const map<LocationProperty, any_t>& props) -> ptr<Location>
{
    auto proto {server->GetProtoLocation(proto_id)};

    if (!proto) {
        throw ScriptException("Invalid location proto id arg", proto_id);
    }

    Properties overrides {proto->GetProperties()->Copy()};

    for (const auto& [key, value] : props) {
        overrides.SetValueAsAnyProps(static_cast<int32_t>(key), value);
    }

    return server->MapMngr.CreateLocation(proto_id, map_pids, make_nptr(&overrides));
}

// Create a location with property overrides
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Location> Server_Game_CreateLocation(ptr<ServerEngine> server, hstring protoId, readonly_map<LocationProperty, any_t> props)
{
    return CreateLocationWithProperties(server, protoId, {}, props);
}

// Create a location from a prototype descriptor with property overrides
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Location> Server_Game_CreateLocation(ptr<ServerEngine> server, ptr<ProtoLocation> proto, readonly_map<LocationProperty, any_t> props)
{
    Properties props_ {proto->GetProperties()->Copy()};

    for (const auto& [key, value] : props) {
        props_.SetValueAsAnyProps(static_cast<int32_t>(key), value);
    }

    auto props_ptr {make_nptr(&props_)};
    auto loc {server->MapMngr.CreateLocation(proto->GetProtoId(), {}, props_ptr)};
    return loc;
}

// Create a location with child map ids and property overrides
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Location> Server_Game_CreateLocation(ptr<ServerEngine> server, hstring protoId, readonly_vector<hstring> map_pids, readonly_map<LocationProperty, any_t> props)
{
    return CreateLocationWithProperties(server, protoId, map_pids, props);
}

// Destroy a location subtree when the location is non-null
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DestroyLocation(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER nptr<Location> loc)
{
    if (loc) {
        ValidateEntityAccess(loc);

        server->MapMngr.DestroyLocation(loc);
    }
}

// Destroy a map subtree when the map is non-null
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DestroyMap(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER nptr<Map> map)
{
    if (map) {
        ValidateEntityAccess(map);
        ValidateEntityAccess(map->GetParentRaw());

        server->MapMngr.DestroyMap(map);
    }
}

// Return a live critter by id, or null when the id is zero or the entity is missing or being destroyed
///@ ExportMethod PassOwnership
FO_SCRIPT_API nptr<Critter> Server_Game_GetCritter(ptr<ServerEngine> server, ident_t crId)
{
    if (!crId) {
        return nullptr;
    }

    auto cr {DropDestroyingEntity(server->EntityMngr.GetCritter(crId))};
    return cr ? cr.take_not_null().release_ownership() : nullptr;
}

// Return a live entity by id, or null when the id is zero or the entity is missing or being destroyed
///@ ExportMethod PassOwnership
FO_SCRIPT_API nptr<ServerEntity> Server_Game_GetEntity(ptr<ServerEngine> server, ident_t entityId)
{
    if (!entityId) {
        return nullptr;
    }

    auto entity {DropDestroyingEntity(server->EntityMngr.GetEntity(entityId))};
    return entity ? entity.take_not_null().release_ownership() : nullptr;
}

// Return registered critters matching the find type
///@ ExportMethod
FO_SCRIPT_API vector<refcount_ptr<Critter>> Server_Game_GetCritters(ptr<ServerEngine> server, CritterFindType findType)
{
    vector<refcount_ptr<Critter>> critters {server->EntityMngr.GetCritters()};

    if (findType == CritterFindType::Any) {
        return critters;
    }

    vector<refcount_ptr<Critter>> result {};
    result.reserve(critters.size());

    for (auto& cr : critters) {
        ValidateEntityAccess(cr);

        if (cr->CheckFind(findType)) {
            result.emplace_back(std::move(cr));
        }
    }

    return result;
}

// Create a not-logged-in player session with a dummy connection
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Player> Server_Game_CreateNotLoggedInPlayer(ptr<ServerEngine> server)
{
    auto dummy_net_conn {NetworkServer::CreateDummyConnection(server->Settings, NetworkServer::DummyConnectionState::Connected)};
    auto player {server->CreateNotLoggedInPlayer(std::move(dummy_net_conn))};
    ValidateEntityAccess(player);
    return player;
}

// Log a non-logged-in player into a new record and return the resulting player
///@ ExportMethod
FO_SCRIPT_API ptr<Player> Server_Game_LoginPlayerToNewRecord(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Player> notLoggedInPlayer)
{
    ValidateEntityAccess(notLoggedInPlayer);
    EnsureEntitySynced(notLoggedInPlayer);

    if (notLoggedInPlayer->GetLoggedIn()) {
        throw ScriptException("Player is already logged in");
    }

    auto player {server->LoginPlayerToNewRecord(notLoggedInPlayer)};
    return player;
}

// Log a non-logged-in player into a temporary session and return the resulting player
///@ ExportMethod
FO_SCRIPT_API ptr<Player> Server_Game_LoginPlayerToTempSession(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Player> notLoggedInPlayer)
{
    ValidateEntityAccess(notLoggedInPlayer);
    EnsureEntitySynced(notLoggedInPlayer);

    if (notLoggedInPlayer->GetLoggedIn()) {
        throw ScriptException("Player is already logged in");
    }

    auto player {server->LoginPlayerToTempSession(notLoggedInPlayer)};
    return player;
}

// Log a non-logged-in player into an existing record and return the resulting player
///@ ExportMethod
FO_SCRIPT_API ptr<Player> Server_Game_LoginPlayerToExistentRecord(ptr<ServerEngine> server, FO_LTA_REQUIRES_COVER ptr<Player> notLoggedInPlayer, ident_t playerId)
{
    ValidateEntityAccess(notLoggedInPlayer);
    EnsureEntitySynced(notLoggedInPlayer);

    if (notLoggedInPlayer->GetLoggedIn()) {
        throw ScriptException("Player is already logged in");
    }
    if (!playerId) {
        throw ScriptException("Player id arg is zero");
    }

    auto player {server->LoginPlayerToExistentRecord(notLoggedInPlayer, playerId)};
    return player;
}

// Return a live player by id, or null when the id is zero or the entity is missing or being destroyed
///@ ExportMethod PassOwnership
FO_SCRIPT_API nptr<Player> Server_Game_GetPlayer(ptr<ServerEngine> server, ident_t playerId)
{
    if (!playerId) {
        return nullptr;
    }

    auto player {DropDestroyingEntity(server->EntityMngr.GetPlayer(playerId))};
    return player ? player.take_not_null().release_ownership() : nullptr;
}

// Return a live map by id, or null for a missing or destroying map
///@ ExportMethod PassOwnership
FO_SCRIPT_API nptr<Map> Server_Game_GetMap(ptr<ServerEngine> server, ident_t mapId)
{
    auto map {DropDestroyingEntity(server->EntityMngr.GetMap(mapId))};
    return map ? map.take_not_null().release_ownership() : nullptr;
}

// Return a live map by prototype id and occurrence index, or null
///@ ExportMethod PassOwnership
FO_SCRIPT_API nptr<Map> Server_Game_GetMap(ptr<ServerEngine> server, hstring mapPid, int32_t skipCount = 0)
{
    auto map {server->MapMngr.GetMapByPid(mapPid, skipCount)};
    return map ? map.take_not_null().release_ownership() : nullptr;
}

// Return a live map by prototype descriptor and occurrence index, or null
///@ ExportMethod PassOwnership
FO_SCRIPT_API nptr<Map> Server_Game_GetMap(ptr<ServerEngine> server, ptr<ProtoMap> mapProto, int32_t skipCount = 0)
{
    ptr<const ProtoMap> map_proto {mapProto};
    auto map {server->MapMngr.GetMapByPid(map_proto->GetProtoId(), skipCount)};
    return map ? map.take_not_null().release_ownership() : nullptr;
}

// Return all registered maps
///@ ExportMethod
FO_SCRIPT_API vector<refcount_ptr<Map>> Server_Game_GetMaps(ptr<ServerEngine> server)
{
    vector<refcount_ptr<Map>> maps {server->EntityMngr.GetMaps()};
    return maps;
}

// Return registered maps matching the optional prototype id
///@ ExportMethod
FO_SCRIPT_API vector<refcount_ptr<Map>> Server_Game_GetMaps(ptr<ServerEngine> server, hstring pid)
{
    vector<refcount_ptr<Map>> maps {server->EntityMngr.GetMaps()};
    vector<refcount_ptr<Map>> result {};

    if (!pid) {
        result.reserve(maps.size());
    }

    for (size_t i {0}; i != maps.size(); i++) {
        auto map {maps[i].as_ptr()};

        if (!pid || pid == map->GetProtoId()) {
            result.emplace_back(std::move(maps[i]));
        }
    }

    return result;
}

// Return registered maps matching the optional prototype descriptor
///@ ExportMethod
FO_SCRIPT_API vector<refcount_ptr<Map>> Server_Game_GetMaps(ptr<ServerEngine> server, nptr<ProtoMap> proto)
{
    nptr<const ProtoMap> proto_lookup {proto};
    vector<refcount_ptr<Map>> maps {server->EntityMngr.GetMaps()};
    vector<refcount_ptr<Map>> result {};

    if (!proto_lookup) {
        result.reserve(maps.size());

        for (size_t i {0}; i != maps.size(); i++) {
            result.emplace_back(std::move(maps[i]));
        }

        return result;
    }

    for (size_t i {0}; i != maps.size(); i++) {
        auto map {maps[i].as_ptr()};

        if (proto_lookup->GetProtoId() == map->GetProtoId()) {
            result.emplace_back(std::move(maps[i]));
        }
    }

    return result;
}

// Return a live location by id, or null for a missing or destroying location
///@ ExportMethod PassOwnership
FO_SCRIPT_API nptr<Location> Server_Game_GetLocation(ptr<ServerEngine> server, ident_t locId)
{
    auto loc {DropDestroyingEntity(server->EntityMngr.GetLocation(locId))};
    return loc ? loc.take_not_null().release_ownership() : nullptr;
}

// Return a live location by prototype id and occurrence index, or null
///@ ExportMethod PassOwnership
FO_SCRIPT_API nptr<Location> Server_Game_GetLocation(ptr<ServerEngine> server, hstring locPid, int32_t skipCount = 0)
{
    auto loc {server->MapMngr.GetLocationByPid(locPid, skipCount)};
    return loc ? loc.take_not_null().release_ownership() : nullptr;
}

// Return a live location by prototype descriptor and occurrence index, or null
///@ ExportMethod PassOwnership
FO_SCRIPT_API nptr<Location> Server_Game_GetLocation(ptr<ServerEngine> server, ptr<ProtoLocation> locProto, int32_t skipCount = 0)
{
    ptr<const ProtoLocation> loc_proto {locProto};
    auto loc {server->MapMngr.GetLocationByPid(loc_proto->GetProtoId(), skipCount)};
    return loc ? loc.take_not_null().release_ownership() : nullptr;
}

// Return the first live location whose integer property equals the value
///@ ExportMethod PassOwnership
FO_SCRIPT_API nptr<Location> Server_Game_GetLocation(ptr<ServerEngine> server, LocationProperty property, int32_t propertyValue)
{
    auto prop {ScriptHelpers::GetIntConvertibleEntityProperty<Location>(server, property)};
    vector<refcount_ptr<Location>> locs {server->EntityMngr.GetLocations()};

    for (auto& loc : locs) {
        ValidateEntityAccess(loc);

        if (!loc->IsDestroying() && loc->GetValueAsInt(prop) == propertyValue) {
            return loc.release_ownership();
        }
    }

    return nullptr;
}

// Return all registered locations
///@ ExportMethod
FO_SCRIPT_API vector<refcount_ptr<Location>> Server_Game_GetLocations(ptr<ServerEngine> server)
{
    vector<refcount_ptr<Location>> locs {server->EntityMngr.GetLocations()};
    vector<refcount_ptr<Location>> result {};
    result.reserve(locs.size());

    for (size_t i {0}; i != locs.size(); i++) {
        result.emplace_back(std::move(locs[i]));
    }

    return result;
}

// Return registered locations matching the optional prototype id
///@ ExportMethod
FO_SCRIPT_API vector<refcount_ptr<Location>> Server_Game_GetLocations(ptr<ServerEngine> server, hstring pid)
{
    vector<refcount_ptr<Location>> locs {server->EntityMngr.GetLocations()};
    vector<refcount_ptr<Location>> result {};

    if (!pid) {
        result.reserve(locs.size());
    }

    for (size_t i {0}; i != locs.size(); i++) {
        if (!pid || pid == locs[i]->GetProtoId()) {
            result.emplace_back(std::move(locs[i]));
        }
    }

    return result;
}

// Return registered locations matching the optional prototype descriptor
///@ ExportMethod
FO_SCRIPT_API vector<refcount_ptr<Location>> Server_Game_GetLocations(ptr<ServerEngine> server, nptr<ProtoLocation> proto)
{
    nptr<const ProtoLocation> proto_lookup {proto};
    vector<refcount_ptr<Location>> locs {server->EntityMngr.GetLocations()};
    vector<refcount_ptr<Location>> result {};

    if (!proto_lookup) {
        result.reserve(locs.size());

        for (size_t i {0}; i != locs.size(); i++) {
            result.emplace_back(std::move(locs[i]));
        }

        return result;
    }

    for (size_t i {0}; i != locs.size(); i++) {
        if (proto_lookup->GetProtoId() == locs[i]->GetProtoId()) {
            result.emplace_back(std::move(locs[i]));
        }
    }

    return result;
}

// Return registered locations whose integer property equals the value
///@ ExportMethod
FO_SCRIPT_API vector<refcount_ptr<Location>> Server_Game_GetLocations(ptr<ServerEngine> server, LocationProperty property, int32_t propertyValue)
{
    auto prop {ScriptHelpers::GetIntConvertibleEntityProperty<Location>(server, property)};
    vector<refcount_ptr<Location>> locs {server->EntityMngr.GetLocations()};
    vector<refcount_ptr<Location>> result {};
    result.reserve(locs.size());

    for (auto& loc : locs) {
        ValidateEntityAccess(loc);

        if (loc->GetValueAsInt(prop) == propertyValue) {
            result.emplace_back(std::move(loc));
        }
    }

    return result;
}

// Return registered items matching the optional prototype id
///@ ExportMethod
FO_SCRIPT_API vector<refcount_ptr<Item>> Server_Game_GetAllItems(ptr<ServerEngine> server, hstring pid)
{
    vector<refcount_ptr<Item>> items {server->EntityMngr.GetItems()};
    vector<refcount_ptr<Item>> result {};

    if (!pid) {
        result.reserve(items.size());
    }

    for (size_t i {0}; i != items.size(); i++) {
        if (!pid || pid == items[i]->GetProtoId()) {
            result.emplace_back(std::move(items[i]));
        }
    }

    return result;
}

// Return registered items matching the optional prototype descriptor
///@ ExportMethod
FO_SCRIPT_API vector<refcount_ptr<Item>> Server_Game_GetAllItems(ptr<ServerEngine> server, nptr<ProtoItem> proto)
{
    nptr<const ProtoItem> proto_lookup {proto};
    vector<refcount_ptr<Item>> items {server->EntityMngr.GetItems()};
    vector<refcount_ptr<Item>> result {};

    if (!proto_lookup) {
        result.reserve(items.size());

        for (size_t i {0}; i != items.size(); i++) {
            result.emplace_back(std::move(items[i]));
        }

        return result;
    }

    for (size_t i {0}; i != items.size(); i++) {
        if (proto_lookup->GetProtoId() == items[i]->GetProtoId()) {
            result.emplace_back(std::move(items[i]));
        }
    }

    return result;
}

// Return all online players
///@ ExportMethod
FO_SCRIPT_API vector<refcount_ptr<Player>> Server_Game_GetOnlinePlayers(ptr<ServerEngine> server)
{
    vector<refcount_ptr<Player>> players {server->EntityMngr.GetPlayers()};
    vector<refcount_ptr<Player>> result {};
    result.reserve(players.size());

    for (size_t i {0}; i != players.size(); i++) {
        result.emplace_back(std::move(players[i]));
    }

    return result;
}

// Return all player record ids from the database
///@ ExportMethod
FO_SCRIPT_API vector<ident_t> Server_Game_GetRegisteredPlayerIds(ptr<ServerEngine> server)
{
    return server->DbStorage.GetAllIntIds(server->PlayersCollectionName);
}

// Return all integer record ids in a database collection
///@ ExportMethod
FO_SCRIPT_API vector<ident_t> Server_Game_DbGetAllRecordIds(ptr<ServerEngine> server, hstring collectionName)
{
    if (!collectionName) {
        throw ScriptException("Collection name arg is empty");
    }

    return server->DbStorage.GetAllIntIds(collectionName);
}

// Return all string record keys in a database collection
///@ ExportMethod
FO_SCRIPT_API vector<string> Server_Game_DbGetAllRecordKeys(ptr<ServerEngine> server, hstring collectionName)
{
    if (!collectionName) {
        throw ScriptException("Collection name arg is empty");
    }

    return server->DbStorage.GetAllStringIds(collectionName);
}

// Return whether a entity has a database record
///@ ExportMethod
FO_SCRIPT_API bool Server_Game_DbHasEntity(ptr<ServerEngine> server, ptr<ServerEntity> entity)
{
    return server->DbStorage.Valid(entity->GetTypeNamePlural(), entity->GetId());
}

// Return a player database record as string key-value pairs
///@ ExportMethod
FO_SCRIPT_API map<string, string> Server_Game_DbGetPlayerData(ptr<ServerEngine> server, ident_t playerId)
{
    if (!playerId) {
        throw ScriptException("Player id arg is zero");
    }

    auto doc {server->DbStorage.Get(server->PlayersCollectionName, playerId)};
    map<string, string> result {};

    for (const auto& [key, value] : doc) {
        result.emplace(key, AnyData::ValueToString(value));
    }

    return result;
}

// Return whether a database collection contains the integer record id
///@ ExportMethod
FO_SCRIPT_API bool Server_Game_DbHasRecord(ptr<ServerEngine> server, hstring collectionName, ident_t id)
{
    if (!collectionName) {
        throw ScriptException("Collection name arg is empty");
    }
    if (!id) {
        throw ScriptException("Record id arg is zero");
    }

    return server->DbStorage.Valid(collectionName, id);
}

// Return whether a database collection contains the string record key
///@ ExportMethod
FO_SCRIPT_API bool Server_Game_DbHasRecord(ptr<ServerEngine> server, hstring collectionName, string_view id)
{
    if (!collectionName) {
        throw ScriptException("Collection name arg is empty");
    }
    if (id.empty()) {
        throw ScriptException("Record id arg is empty");
    }

    return server->DbStorage.Valid(collectionName, string(id));
}

// Return a database record by integer id as string key-value pairs
///@ ExportMethod
FO_SCRIPT_API map<string, string> Server_Game_DbGetRecord(ptr<ServerEngine> server, hstring collectionName, ident_t id)
{
    if (!collectionName) {
        throw ScriptException("Collection name arg is empty");
    }
    if (!id) {
        throw ScriptException("Record id arg is zero");
    }

    auto doc {server->DbStorage.Get(collectionName, id)};
    map<string, string> result {};

    for (const auto& [key, value] : doc) {
        result.emplace(key, AnyData::ValueToString(value));
    }

    return result;
}

// Return a database record by string key as string key-value pairs
///@ ExportMethod
FO_SCRIPT_API map<string, string> Server_Game_DbGetRecord(ptr<ServerEngine> server, hstring collectionName, string_view id)
{
    if (!collectionName) {
        throw ScriptException("Collection name arg is empty");
    }
    if (id.empty()) {
        throw ScriptException("Record id arg is empty");
    }

    auto doc {server->DbStorage.Get(collectionName, string(id))};
    map<string, string> result {};

    for (const auto& [key, value] : doc) {
        result.emplace(key, AnyData::ValueToString(value));
    }

    return result;
}

// Try to insert a database record with an integer id
///@ ExportMethod
FO_SCRIPT_API bool Server_Game_DbTryInsertRecord(ptr<ServerEngine> server, hstring collectionName, ident_t id, readonly_map<string, string> keyValues)
{
    if (!collectionName) {
        throw ScriptException("Collection name arg is empty");
    }
    if (!id) {
        throw ScriptException("Record id arg is zero");
    }
    if (keyValues.empty()) {
        throw ScriptException("Record values are empty");
    }

    AnyData::Document doc {};

    for (const auto& [key, value] : keyValues) {
        if (key.empty()) {
            throw ScriptException("Record key is empty");
        }
        if (!strvex(key).is_valid_utf8()) {
            throw ScriptException("Record key has invalid encoding");
        }
        if (!strvex(value).is_valid_utf8()) {
            throw ScriptException("Record value has invalid encoding");
        }

        doc.Emplace(key, string(value));
    }

    return server->DbStorage.TryInsert(collectionName, id, doc);
}

// Try to insert a database record with a string key
///@ ExportMethod
FO_SCRIPT_API bool Server_Game_DbTryInsertRecord(ptr<ServerEngine> server, hstring collectionName, string_view id, readonly_map<string, string> keyValues)
{
    if (!collectionName) {
        throw ScriptException("Collection name arg is empty");
    }
    if (id.empty()) {
        throw ScriptException("Record id arg is empty");
    }
    if (keyValues.empty()) {
        throw ScriptException("Record values are empty");
    }

    AnyData::Document doc {};

    for (const auto& [key, value] : keyValues) {
        if (key.empty()) {
            throw ScriptException("Record key is empty");
        }
        if (!strvex(key).is_valid_utf8()) {
            throw ScriptException("Record key has invalid encoding");
        }
        if (!strvex(value).is_valid_utf8()) {
            throw ScriptException("Record value has invalid encoding");
        }

        doc.Emplace(key, string(value));
    }

    return server->DbStorage.TryInsert(collectionName, string(id), doc);
}

// Compare and exchange one string field of a database record with an integer id
///@ ExportMethod
FO_SCRIPT_API bool Server_Game_DbCompareExchangeRecordString(ptr<ServerEngine> server, hstring collectionName, ident_t id, string_view key, string_view expected, string_view desired)
{
    if (!collectionName) {
        throw ScriptException("Collection name arg is empty");
    }
    if (!id) {
        throw ScriptException("Record id arg is zero");
    }
    if (key.empty()) {
        throw ScriptException("Record key is empty");
    }
    if (!strvex(key).is_valid_utf8() || !strvex(expected).is_valid_utf8() || !strvex(desired).is_valid_utf8()) {
        throw ScriptException("Record compare-exchange value has invalid encoding");
    }

    return server->DbStorage.CompareExchange(collectionName, id, key, AnyData::Value {string {expected}}, AnyData::Value {string {desired}});
}

// Compare and exchange one string field of a database record with a string key
///@ ExportMethod
FO_SCRIPT_API bool Server_Game_DbCompareExchangeRecordString(ptr<ServerEngine> server, hstring collectionName, string_view id, string_view key, string_view expected, string_view desired)
{
    if (!collectionName) {
        throw ScriptException("Collection name arg is empty");
    }
    if (id.empty()) {
        throw ScriptException("Record id arg is empty");
    }
    if (key.empty()) {
        throw ScriptException("Record key is empty");
    }
    if (!strvex(key).is_valid_utf8() || !strvex(expected).is_valid_utf8() || !strvex(desired).is_valid_utf8()) {
        throw ScriptException("Record compare-exchange value has invalid encoding");
    }

    return server->DbStorage.CompareExchange(collectionName, string {id}, key, AnyData::Value {string {expected}}, AnyData::Value {string {desired}});
}

// Insert a database record with an integer id, rejecting an existing record
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DbInsertRecord(ptr<ServerEngine> server, hstring collectionName, ident_t id, readonly_map<string, string> keyValues)
{
    if (!collectionName) {
        throw ScriptException("Collection name arg is empty");
    }
    if (!id) {
        throw ScriptException("Record id arg is zero");
    }
    if (keyValues.empty()) {
        throw ScriptException("Record values are empty");
    }

    if (server->DbStorage.Valid(collectionName, id)) {
        throw ScriptException("Record already exists");
    }

    AnyData::Document doc {};

    for (const auto& [key, value] : keyValues) {
        if (key.empty()) {
            throw ScriptException("Record key is empty");
        }
        if (!strvex(key).is_valid_utf8()) {
            throw ScriptException("Record key has invalid encoding");
        }
        if (!strvex(value).is_valid_utf8()) {
            throw ScriptException("Record value has invalid encoding");
        }

        doc.Emplace(key, string(value));
    }

    server->DbStorage.Insert(collectionName, id, doc);
}

// Insert a database record with a string key, rejecting an existing record
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DbInsertRecord(ptr<ServerEngine> server, hstring collectionName, string_view id, readonly_map<string, string> keyValues)
{
    if (!collectionName) {
        throw ScriptException("Collection name arg is empty");
    }
    if (id.empty()) {
        throw ScriptException("Record id arg is empty");
    }
    if (keyValues.empty()) {
        throw ScriptException("Record values are empty");
    }

    if (server->DbStorage.Valid(collectionName, string(id))) {
        throw ScriptException("Record already exists");
    }

    AnyData::Document doc {};

    for (const auto& [key, value] : keyValues) {
        if (key.empty()) {
            throw ScriptException("Record key is empty");
        }
        if (!strvex(key).is_valid_utf8()) {
            throw ScriptException("Record key has invalid encoding");
        }
        if (!strvex(value).is_valid_utf8()) {
            throw ScriptException("Record value has invalid encoding");
        }

        doc.Emplace(key, string(value));
    }

    server->DbStorage.Insert(collectionName, string(id), doc);
}

namespace
{
    template<typename T>
    static void ValidateAndUpdateRecord(ptr<ServerEngine> server_ptr, hstring collectionName, const auto& id, string_view key, const T& value)
    {
        if (!collectionName) {
            throw ScriptException("Collection name arg is empty");
        }

        if constexpr (std::is_same_v<std::decay_t<decltype(id)>, ident_t>) {
            if (!id) {
                throw ScriptException("Record id arg is zero");
            }
        }
        else {
            if (id.empty()) {
                throw ScriptException("Record id arg is empty");
            }
        }
        if (key.empty()) {
            throw ScriptException("Record key is empty");
        }
        if (!strvex(key).is_valid_utf8()) {
            throw ScriptException("Record key has invalid encoding");
        }

        if constexpr (std::is_same_v<T, string_view>) {
            if (!strvex(value).is_valid_utf8()) {
                throw ScriptException("Record value has invalid encoding");
            }
        }
        else if constexpr (std::floating_point<T>) {
            if (!std::isfinite(value)) {
                throw ScriptException("Record float value is not finite");
            }
        }

        if (!server_ptr->DbStorage.Valid(collectionName, id)) {
            throw ScriptException("Record not found");
        }

        if constexpr (std::is_same_v<T, string_view>) {
            server_ptr->DbStorage.Update(collectionName, id, key, string(value));
        }
        else {
            server_ptr->DbStorage.Update(collectionName, id, key, value);
        }
    }
}

// Update one string field of an existing database record with an integer id
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DbUpdateRecordString(ptr<ServerEngine> server, hstring collectionName, ident_t id, string_view key, string_view value)
{
    ValidateAndUpdateRecord(server, collectionName, id, key, value);
}

// Update one string field of an existing database record with a string key
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DbUpdateRecordString(ptr<ServerEngine> server, hstring collectionName, string_view id, string_view key, string_view value)
{
    ValidateAndUpdateRecord(server, collectionName, string(id), key, value);
}

// Update one int64 field of an existing database record with an integer id
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DbUpdateRecordInt64(ptr<ServerEngine> server, hstring collectionName, ident_t id, string_view key, int64_t value)
{
    ValidateAndUpdateRecord(server, collectionName, id, key, value);
}

// Update one int64 field of an existing database record with a string key
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DbUpdateRecordInt64(ptr<ServerEngine> server, hstring collectionName, string_view id, string_view key, int64_t value)
{
    ValidateAndUpdateRecord(server, collectionName, string(id), key, value);
}

// Update one float64 field of an existing database record with an integer id
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DbUpdateRecordFloat64(ptr<ServerEngine> server, hstring collectionName, ident_t id, string_view key, float64_t value)
{
    ValidateAndUpdateRecord(server, collectionName, id, key, value);
}

// Update one float64 field of an existing database record with a string key
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DbUpdateRecordFloat64(ptr<ServerEngine> server, hstring collectionName, string_view id, string_view key, float64_t value)
{
    ValidateAndUpdateRecord(server, collectionName, string(id), key, value);
}

// Update one bool field of an existing database record with an integer id
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DbUpdateRecordBool(ptr<ServerEngine> server, hstring collectionName, ident_t id, string_view key, bool value)
{
    ValidateAndUpdateRecord(server, collectionName, id, key, value);
}

// Update one bool field of an existing database record with a string key
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DbUpdateRecordBool(ptr<ServerEngine> server, hstring collectionName, string_view id, string_view key, bool value)
{
    ValidateAndUpdateRecord(server, collectionName, string(id), key, value);
}

// Remove a database record with an integer id when it exists
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DbRemoveRecord(ptr<ServerEngine> server, hstring collectionName, ident_t id)
{
    if (!collectionName) {
        throw ScriptException("Collection name arg is empty");
    }
    if (!id) {
        throw ScriptException("Record id arg is zero");
    }

    if (server->DbStorage.Valid(collectionName, id)) {
        server->DbStorage.Delete(collectionName, id);
    }
}

// Remove a database record with a string key when it exists
///@ ExportMethod
FO_SCRIPT_API void Server_Game_DbRemoveRecord(ptr<ServerEngine> server, hstring collectionName, string_view id)
{
    if (!collectionName) {
        throw ScriptException("Collection name arg is empty");
    }
    if (id.empty()) {
        throw ScriptException("Record id arg is empty");
    }

    if (server->DbStorage.Valid(collectionName, string(id))) {
        server->DbStorage.Delete(collectionName, string(id));
    }
}

// Set the global synchronized game time
///@ ExportMethod
FO_SCRIPT_API void Server_Game_SetSynchronizedTime(ptr<ServerEngine> server, synctime time)
{
    server->LockForPropertyAccess();
    auto unlock_prop {scope_exit([server]() mutable noexcept { server->UnlockForPropertyAccess(); })};

    server->GameTime.SetSynchronizedTime(time);
    server->SetSynchronizedTime(time);
}

// Read the baked content of a prototype map into the cache, now or on a worker thread; a request before that read ends waits for it
///@ ExportMethod
FO_SCRIPT_API void Server_Game_LoadStaticMap(ptr<ServerEngine> server, hstring mapPid, bool asyncLoad)
{
    auto proto {server->GetProtoMap(mapPid)};

    if (!proto) {
        throw ScriptException("Map proto not found", mapPid);
    }

    server->MapMngr.LoadStaticMap(proto, asyncLoad);
}

// Read the baked content of prototype maps into the cache, now or on worker threads; a request for one of them waits for its read
///@ ExportMethod
FO_SCRIPT_API void Server_Game_LoadStaticMaps(ptr<ServerEngine> server, readonly_vector<hstring> mapPids, bool asyncLoad)
{
    vector<ptr<const ProtoMap>> protos {};
    protos.reserve(mapPids.size());

    for (hstring map_pid : mapPids) {
        auto proto {server->GetProtoMap(map_pid)};

        if (!proto) {
            throw ScriptException("Map proto not found", map_pid);
        }

        protos.emplace_back(proto);
    }

    server->MapMngr.LoadStaticMaps(protos, asyncLoad);
}

// Return whether the baked content of a prototype map is cached
///@ ExportMethod
FO_SCRIPT_API bool Server_Game_IsStaticMapLoaded(ptr<ServerEngine> server, hstring mapPid)
{
    auto proto {server->GetProtoMap(mapPid)};

    if (!proto) {
        throw ScriptException("Map proto not found", mapPid);
    }

    return server->MapMngr.IsStaticMapLoaded(proto);
}

// Free the cached baked content of a prototype map and return whether it is unloaded; it stays while being read, used by a map, or while any map is being created or choosing its items
///@ ExportMethod
FO_SCRIPT_API bool Server_Game_UnloadStaticMap(ptr<ServerEngine> server, hstring mapPid)
{
    auto proto {server->GetProtoMap(mapPid)};

    if (!proto) {
        throw ScriptException("Map proto not found", mapPid);
    }

    return server->MapMngr.UnloadStaticMap(proto);
}

// The items leave with references of their own, because the content of an unused map can be unloaded at any moment
static auto HoldStaticItems(const_span<refcount_ptr<const StaticItem>> items) -> vector<refcount_ptr<StaticItem>>
{
    return vec_transform(items, [](ptr<const StaticItem> item) { return MakeMutableScriptHandle(item).hold_ref(); });
}

// Return the static items of a prototype map
///@ ExportMethod
FO_SCRIPT_API vector<refcount_ptr<StaticItem>> Server_Game_GetStaticItemsForProtoMap(ptr<ServerEngine> server, ptr<ProtoMap> proto)
{
    auto static_map {server->MapMngr.GetStaticMap(proto)};
    return HoldStaticItems(static_map->GetStaticItems());
}

// Return the immutable dynamic placements of a prototype map, including inventories and container contents
///@ ExportMethod
FO_SCRIPT_API vector<refcount_ptr<StaticItem>> Server_Game_GetDynamicItemBilletsForProtoMap(ptr<ServerEngine> server, ptr<ProtoMap> proto)
{
    auto static_map {server->MapMngr.GetStaticMap(proto)};
    return HoldStaticItems(static_map->GetDynamicItemBillets());
}

// Return the critter prototypes placed in a prototype map
///@ ExportMethod
FO_SCRIPT_API vector<ptr<ProtoCritter>> Server_Game_GetProtoCrittersForProtoMap(ptr<ServerEngine> server, ptr<ProtoMap> proto)
{
    auto static_map {server->MapMngr.GetStaticMap(proto)};
    vector<ptr<const ProtoCritter>> proto_critters {};
    auto critter_billets {static_map->GetCritterBillets()};
    proto_critters.reserve(critter_billets.size());

    for (const StaticMap::CritterBillet& billet : critter_billets) {
        proto_critters.emplace_back(billet.Proto);
    }

    return MakeMutableScriptHandleVector<ProtoCritter>(proto_critters);
}

// Return whether the language pack contains the text key
///@ ExportMethod
FO_SCRIPT_API bool Server_Game_IsTextPresent(ptr<ServerEngine> server, TextPackKey textKey)
{
    return server->GetLangPack().IsTextPresent(textKey);
}

// Return the number of language-pack texts for the key
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetTextCount(ptr<ServerEngine> server, TextPackKey textKey)
{
    return numeric_cast<int32_t>(server->GetLangPack().GetTextCount(textKey));
}

// Server-only on purpose: the subprocess-spawning Win32 path (CreateProcessW with a hidden window + pipe
// capture) must not land in the client binary, where antivirus heuristics would flag it
static auto SystemCall(string_view command, FO_LTA_NO_SCRIPTS const function<void(string_view)>& log_callback) -> int32_t
{
    auto print_log {[&log_callback](string& log, bool last_call) {
        log = strex(log).replace('\r', '\n', '\n').erase('\r');

        while (true) {
            auto pos {log.find('\n')};

            if (pos == string::npos && last_call && !log.empty()) {
                pos = log.size();
            }

            if (pos != string::npos) {
                log_callback(log.substr(0, pos));
                log.erase(0, pos + 1);
            }
            else {
                break;
            }
        }
    }};

    string log {};

    auto on_output {[&log, &print_log](string_view chunk) {
        log.append(chunk);
        print_log(log, false);
    }};

#if FO_WINDOWS
    int32_t exit_code {winapi::run_process_capturing_output(string(command), on_output)};
#else
    int32_t exit_code {posix::run_process_capturing_output(string(command), on_output)};
#endif

    print_log(log, true);

    return exit_code;
}

// Run an external command, log its output and return the exit code
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_SystemCall(ptr<ServerEngine> server, string_view command)
{
    ignore_unused(server);

    auto prefix {command.substr(0, command.find(' '))};
    return SystemCall(command, [&prefix](string_view line) { logging::write("{} : {}\n", prefix, line); });
}

// Run an external command, capture its output lines and return the exit code
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_SystemCall(ptr<ServerEngine> server, string_view command, string& output)
{
    ignore_unused(server);

    output = "";

    return SystemCall(command, [&output](string_view line) {
        if (!output.empty()) {
            output += "\n";
        }

        output += line;
    });
}

// Resolves an entity id, acquires synchronization cover for the live entity, and reports whether it remains usable
///@ ExportMethod Async
FO_SCRIPT_API bool Server_Game_TrySyncEntity(ptr<ServerEngine> server, ident_t entity_id)
{
    refcount_nptr<ServerEntity> entity {server->EntityMngr.GetEntity(entity_id)};

    // FO_LTA_KEEP: Nobody waits for the lock of an entity whose end has begun; the last line asks for what ends meanwhile
    if (!entity || entity->IsDestroyed() || entity->IsDestroying()) {
        return false;
    }

    auto ctx {server->RequireCurrentSyncContext()};
    array<ptr<ServerEntity>, 1> entities {entity};
    // FO_LTA_KEEP: The lock is for the script that calls this function
    ctx->SyncEntities(entities);

    return !entity->IsDestroyed() && !entity->IsDestroying();
}

// Replace the current cover with one live entity and its auto-widen partners
///@ ExportMethod Async AllowDestroyedEntityArgs
FO_SCRIPT_API FO_COVER_PRIMITIVE void Server_Game_Sync(ptr<ServerEngine> server, ptr<ServerEntity> entity)
{
    auto ctx {server->RequireCurrentSyncContext()};
    small_vector<ptr<ServerEntity>, 3> syncable {};

    if (!entity->IsDestroyed()) {
        syncable.emplace_back(entity);
    }

    ctx->SyncEntities(syncable);
}

// Replace the current cover with two live entities and their auto-widen partners
///@ ExportMethod Async AllowDestroyedEntityArgs
FO_SCRIPT_API FO_COVER_PRIMITIVE void Server_Game_Sync(ptr<ServerEngine> server, ptr<ServerEntity> entity1, ptr<ServerEntity> entity2)
{
    auto ctx {server->RequireCurrentSyncContext()};
    small_vector<ptr<ServerEntity>, 3> syncable {};

    if (!entity1->IsDestroyed()) {
        syncable.emplace_back(entity1);
    }

    if (!entity2->IsDestroyed()) {
        syncable.emplace_back(entity2);
    }

    ctx->SyncEntities(syncable);
}

// Replace the current cover with three live entities and their auto-widen partners
///@ ExportMethod Async AllowDestroyedEntityArgs
FO_SCRIPT_API FO_COVER_PRIMITIVE void Server_Game_Sync(ptr<ServerEngine> server, ptr<ServerEntity> entity1, ptr<ServerEntity> entity2, ptr<ServerEntity> entity3)
{
    auto ctx {server->RequireCurrentSyncContext()};
    small_vector<ptr<ServerEntity>, 3> syncable {};

    if (!entity1->IsDestroyed()) {
        syncable.emplace_back(entity1);
    }

    if (!entity2->IsDestroyed()) {
        syncable.emplace_back(entity2);
    }

    if (!entity3->IsDestroyed()) {
        syncable.emplace_back(entity3);
    }

    ctx->SyncEntities(syncable);
}

// Replace the current cover with all non-null live entities and their auto-widen partners
///@ ExportMethod Async AllowDestroyedEntityArgs
FO_SCRIPT_API FO_COVER_PRIMITIVE void Server_Game_Sync(ptr<ServerEngine> server, readonly_vector<nptr<ServerEntity>> entities)
{
    vector<ptr<ServerEntity>> syncable {};
    syncable.reserve(entities.size());

    for (auto entity : entities) {
        if (!entity) {
            throw ScriptException("Entity in array arg is null");
        }

        // FO_LTA_KEEP: A null argument is still a caller error, but an entity destroyed since the caller checked it
        // is the race described above and is simply dropped
        if (entity->IsDestroyed()) {
            continue;
        }

        syncable.emplace_back(entity);
    }

    auto ctx {server->RequireCurrentSyncContext()};
    ctx->SyncEntities(syncable);
}

// Widens the current cover with the supplied live entities; an uncovered one may release and reacquire the held set
///@ ExportMethod Async AllowDestroyedEntityArgs
FO_SCRIPT_API FO_COVER_PRIMITIVE void Server_Game_SyncWiden(ptr<ServerEngine> server, readonly_vector<nptr<ServerEntity>> entities)
{
    vector<ptr<ServerEntity>> syncable {};
    syncable.reserve(entities.size());

    for (auto entity : entities) {
        if (!entity) {
            throw ScriptException("Entity in array arg is null");
        }

        // FO_LTA_KEEP: Dropped for the same race Game.Sync drops it for: destroyed after the caller checked it
        if (entity->IsDestroyed()) {
            continue;
        }

        syncable.emplace_back(entity);
    }

    auto ctx {server->RequireCurrentSyncContext()};
    ctx->WidenEntities(syncable);
}

// Release the held entity cover and Game singleton locks
///@ ExportMethod
FO_SCRIPT_API FO_COVER_PRIMITIVE void Server_Game_SyncRelease(ptr<ServerEngine> server)
{
    auto ctx {server->RequireCurrentSyncContext()};
    ctx->Release();
}

// Hands the current thread's whole entity cover to waiting workers and reacquires it before returning; a held Game singleton forbids this call
///@ ExportMethod Async
FO_SCRIPT_API FO_COVER_PRIMITIVE void Server_Game_SyncYield(ptr<ServerEngine> server)
{
    auto ctx {server->RequireCurrentSyncContext()};
    ctx->YieldLocks();
}

// Return the entities currently held in the synchronization cover
///@ ExportMethod
FO_SCRIPT_API vector<refcount_ptr<ServerEntity>> Server_Game_GetHeldSyncEntities(ptr<ServerEngine> server)
{
    auto ctx {server->RequireCurrentSyncContext()};
    vector<ptr<ServerEntity>> held_entities {ctx->GetHeldEntities()};
    vector<refcount_ptr<ServerEntity>> result {};
    result.reserve(held_entities.size());

    for (auto entity : held_entities) {
        result.emplace_back(entity.hold_ref());
    }

    return result;
}

// Return whether the entity is covered without emitting diagnostics
///@ ExportMethod AllowDestroyedEntityArgs
FO_SCRIPT_API FO_COVER_PROBE bool Server_Game_IsEntityLocked(ptr<ServerEngine> server, nptr<ServerEntity> entity)
{
    auto ctx {server->RequireCurrentSyncContext()};
    ignore_unused(ctx);
    return IsEntityAccessValid(entity, false);
}

// Lock the Game singleton bucket
///@ ExportMethod
FO_SCRIPT_API FO_SINGLETON_LOCK void Server_Game_Lock(ptr<ServerEngine> server)
{
    auto ctx {server->RequireCurrentSyncContext()};
    ctx->LockSingleton(server->GetEntityLock());
}

// Unlock the Game singleton bucket while keeping entity cover
///@ ExportMethod
FO_SCRIPT_API FO_SINGLETON_LOCK void Server_Game_Unlock(ptr<ServerEngine> server)
{
    auto ctx {server->RequireCurrentSyncContext()};
    ctx->UnlockSingleton(server->GetEntityLock());
}

// Return the process memory usage in bytes
///@ ExportMethod
FO_SCRIPT_API int64_t Server_Game_GetProcessMemoryUsage(ptr<ServerEngine> server)
{
    ignore_unused(server);

    return static_cast<int64_t>(platform::get_process_memory_usage());
}

// Return the allocator's in-use memory in bytes
///@ ExportMethod
FO_SCRIPT_API int64_t Server_Game_GetAllocatorMemoryUsage(ptr<ServerEngine> server)
{
    ignore_unused(server);

    return static_cast<int64_t>(memory::get_in_use_bytes());
}

// Return the number of entities in the registry
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetEntityRegistryCount(ptr<ServerEngine> server)
{
    return static_cast<int32_t>(server->EntityMngr.GetEntitiesCount());
}

// Return the number of players in the registry
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetPlayerRegistryCount(ptr<ServerEngine> server)
{
    return static_cast<int32_t>(server->EntityMngr.GetPlayersCount());
}

// Return the number of locations in the registry
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetLocationRegistryCount(ptr<ServerEngine> server)
{
    return static_cast<int32_t>(server->EntityMngr.GetLocationsCount());
}

// Return the number of maps in the registry
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetMapRegistryCount(ptr<ServerEngine> server)
{
    return static_cast<int32_t>(server->EntityMngr.GetMapsCount());
}

// Return the number of critters in the registry
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetCritterRegistryCount(ptr<ServerEngine> server)
{
    return static_cast<int32_t>(server->EntityMngr.GetCrittersCount());
}

// Return the number of items in the registry
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_GetItemRegistryCount(ptr<ServerEngine> server)
{
    return static_cast<int32_t>(server->EntityMngr.GetItemsCount());
}

// Return the prototype ids of all registered items
///@ ExportMethod
FO_SCRIPT_API vector<hstring> Server_Game_GetItemRegistryProtoIds(ptr<ServerEngine> server)
{
    vector<hstring> proto_ids {};
    vector<refcount_ptr<Item>> items {server->EntityMngr.GetItems()};
    proto_ids.reserve(items.size());

    for (const auto& item : items) {
        proto_ids.emplace_back(item->GetProtoId());
    }

    return proto_ids;
}

// Loads a baked single-frame image resource into a script-owned pixel image; throws when it is missing, animated or empty
///@ ExportMethod PassOwnership
FO_SCRIPT_API ptr<ServerImage> Server_Game_LoadImage(ptr<ServerEngine> server, string_view imageName)
{
    auto image {LoadServerImage(server->Resources, imageName)};

    return image.release_ownership();
}

#if FO_HAVE_AGENT_SERVER
static auto GetServerAgentHost(ptr<ServerEngine> server) -> ptr<AgentHost>
{
    auto host {server->GetAgentHost()};

    if (!host) {
        throw AgentInterfaceException("Agent host is not enabled in this application (Agent.Enabled) or is already released by server shutdown");
    }

    return host;
}
#endif

// Returns whether this application runs an agent host: the build compiled the agent interface into the role and Agent.Enabled is set
///@ ExportMethod GlobalGetter
FO_SCRIPT_API bool Server_Game_AgentAvailable(ptr<ServerEngine> server)
{
#if FO_HAVE_AGENT_SERVER
    return !!server->GetAgentHost();
#else
    ignore_unused(server);
    return false;
#endif
}

// Registers a project tool; the handler runs in a server worker job with the operation id and the validated arguments object as JSON text and must finish the operation with AgentCompleteOperation or AgentFailOperation, now or later
///@ ExportMethod
FO_SCRIPT_API void Server_Game_AgentRegisterTool(ptr<ServerEngine> server, string_view name, string_view descriptorJson, ScriptFunc<void, uint64_t, string> handler)
{
#if FO_HAVE_AGENT_SERVER
    auto host {GetServerAgentHost(server)};
    AgentToolDesc desc {ParseAgentToolDesc(name, descriptorJson, AgentExecution::MainLoop)};
    auto script_handler {safe_alloc::make_shared<ScriptFunc<void, uint64_t, string>>(std::move(handler))};

    host->RegisterTool(std::move(desc), [script_handler](const AgentCall& call) mutable -> optional<AgentToolResult> {
        // A failed handler has already reported its exception; an operation it completed before failing stays as completed
        if (!script_handler->Call(call.OperationId, call.ArgumentsJson)) {
            return AgentToolResult {.Success = false, .ResultJson = {}, .Error = "Script tool handler failed"};
        }

        return std::nullopt;
    });
#else
    ignore_unused(server, name, descriptorJson, handler);
    throw AgentInterfaceException("Agent interface is not compiled into the server role of this build");
#endif
}

// Declares a project resource readable through resources/read; its content comes from AgentPublishResource
///@ ExportMethod
FO_SCRIPT_API void Server_Game_AgentRegisterResource(ptr<ServerEngine> server, string_view uri, string_view descriptorJson)
{
#if FO_HAVE_AGENT_SERVER
    GetServerAgentHost(server)->RegisterResource(ParseAgentResourceDesc(uri, descriptorJson));
#else
    ignore_unused(server, uri, descriptorJson);
    throw AgentInterfaceException("Agent interface is not compiled into the server role of this build");
#endif
}

// Replaces the content of a registered resource with a complete JSON document
///@ ExportMethod
FO_SCRIPT_API void Server_Game_AgentPublishResource(ptr<ServerEngine> server, string_view uri, string_view json)
{
#if FO_HAVE_AGENT_SERVER
    GetServerAgentHost(server)->PublishResource(uri, json);
#else
    ignore_unused(server, uri, json);
    throw AgentInterfaceException("Agent interface is not compiled into the server role of this build");
#endif
}

// Appends one event with a project topic and JSON data to the bounded event history
///@ ExportMethod
FO_SCRIPT_API void Server_Game_AgentPushEvent(ptr<ServerEngine> server, string_view topic, string_view dataJson)
{
#if FO_HAVE_AGENT_SERVER
    GetServerAgentHost(server)->PushEvent(topic, dataJson);
#else
    ignore_unused(server, topic, dataJson);
    throw AgentInterfaceException("Agent interface is not compiled into the server role of this build");
#endif
}

// Reports the progress of a running operation as a fraction from 0 to 1 with a short message
///@ ExportMethod
FO_SCRIPT_API void Server_Game_AgentReportProgress(ptr<ServerEngine> server, uint64_t operationId, float32_t progress, string_view message)
{
#if FO_HAVE_AGENT_SERVER
    GetServerAgentHost(server)->ReportProgress(operationId, progress, message);
#else
    ignore_unused(server, operationId, progress, message);
    throw AgentInterfaceException("Agent interface is not compiled into the server role of this build");
#endif
}

// Completes a running operation successfully with any JSON value as its result; empty text means null
///@ ExportMethod
FO_SCRIPT_API void Server_Game_AgentCompleteOperation(ptr<ServerEngine> server, uint64_t operationId, string_view resultJson)
{
#if FO_HAVE_AGENT_SERVER
    GetServerAgentHost(server)->CompleteOperation(operationId, AgentToolResult {.Success = true, .ResultJson = string {resultJson}, .Error = {}});
#else
    ignore_unused(server, operationId, resultJson);
    throw AgentInterfaceException("Agent interface is not compiled into the server role of this build");
#endif
}

// Fails a running operation with an error message for the agent
///@ ExportMethod
FO_SCRIPT_API void Server_Game_AgentFailOperation(ptr<ServerEngine> server, uint64_t operationId, string_view error)
{
#if FO_HAVE_AGENT_SERVER
    GetServerAgentHost(server)->CompleteOperation(operationId, AgentToolResult {.Success = false, .ResultJson = {}, .Error = string {error}});
#else
    ignore_unused(server, operationId, error);
    throw AgentInterfaceException("Agent interface is not compiled into the server role of this build");
#endif
}

// Ends a running operation the agent asked to cancel as cancelled with a short message; an operation without such a request throws
///@ ExportMethod
FO_SCRIPT_API void Server_Game_AgentCancelOperation(ptr<ServerEngine> server, uint64_t operationId, string_view message)
{
#if FO_HAVE_AGENT_SERVER
    GetServerAgentHost(server)->CancelOperation(operationId, message);
#else
    ignore_unused(server, operationId, message);
    throw AgentInterfaceException("Agent interface is not compiled into the server role of this build");
#endif
}

// Returns whether the agent asked to cancel a running operation; the tool decides how and when it stops
///@ ExportMethod
FO_SCRIPT_API bool Server_Game_AgentIsCancelRequested(ptr<ServerEngine> server, uint64_t operationId)
{
#if FO_HAVE_AGENT_SERVER
    return GetServerAgentHost(server)->IsCancelRequested(operationId);
#else
    ignore_unused(server, operationId);
    throw AgentInterfaceException("Agent interface is not compiled into the server role of this build");
#endif
}

// Returns the call of an operation as a JSON object: operationId, tool, arguments, actor, reason, token and dryRun
///@ ExportMethod
FO_SCRIPT_API string Server_Game_AgentGetCallInfo(ptr<ServerEngine> server, uint64_t operationId)
{
#if FO_HAVE_AGENT_SERVER
    return GetServerAgentHost(server)->GetCallInfoJson(operationId);
#else
    ignore_unused(server, operationId);
    throw AgentInterfaceException("Agent interface is not compiled into the server role of this build");
#endif
}

// Marks the application ready or not ready for agent work with a short detail; reported by app.status and app.lifecycle events
///@ ExportMethod
FO_SCRIPT_API void Server_Game_AgentSetReady(ptr<ServerEngine> server, bool ready, string_view detail)
{
#if FO_HAVE_AGENT_SERVER
    GetServerAgentHost(server)->SetReady(ready, detail);
#else
    ignore_unused(server, ready, detail);
    throw AgentInterfaceException("Agent interface is not compiled into the server role of this build");
#endif
}

// Returns the host status object served by app.status as JSON text
///@ ExportMethod
FO_SCRIPT_API string Server_Game_AgentGetStatus(ptr<ServerEngine> server)
{
#if FO_HAVE_AGENT_SERVER
    return GetServerAgentHost(server)->GetStatusJson();
#else
    ignore_unused(server);
    throw AgentInterfaceException("Agent interface is not compiled into the server role of this build");
#endif
}

FO_END_NAMESPACE
