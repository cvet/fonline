// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Client.h"
#include "ImGuiStuff.h"
#include "ImageWriter.h"
#include "ModelAnimation.h"
#include "ModelInstance.h"
#include "ModelManager.h"
#include "ModelSprites.h"
#include "ParticleSprites.h"
#include "ScriptSystem.h"

FO_BEGIN_NAMESPACE

// Returns whether the client currently has a chosen critter
///@ ExportMethod GlobalGetter
FO_SCRIPT_API bool Client_Game_HasChosen(ptr<ClientEngine> client)
{
    return !!client->GetChosen();
}

// Returns the chosen critter, or throws when none is currently assigned; check HasChosen first when absence is expected
///@ ExportMethod GlobalGetter
FO_SCRIPT_API ptr<CritterView> Client_Game_Chosen(ptr<ClientEngine> client)
{
    auto chosen {client->GetChosen()};

    if (!chosen) {
        throw ScriptException("No chosen critter (check HasChosen first)");
    }

    return chosen;
}

// Returns whether the client currently has a replicated Player view
///@ ExportMethod GlobalGetter
FO_SCRIPT_API bool Client_Game_HasCurPlayer(ptr<ClientEngine> client)
{
    return !!client->GetCurPlayer();
}

// Returns the current Player view, or throws when none is available; check HasCurPlayer first when absence is expected
///@ ExportMethod GlobalGetter
FO_SCRIPT_API ptr<PlayerView> Client_Game_CurPlayer(ptr<ClientEngine> client)
{
    auto cur_player {client->GetCurPlayer()};

    if (!cur_player) {
        throw ScriptException("No current player (check HasCurPlayer first)");
    }

    return cur_player;
}

// Returns whether the client currently has a Location view
///@ ExportMethod GlobalGetter
FO_SCRIPT_API bool Client_Game_HasCurLocation(ptr<ClientEngine> client)
{
    return !!client->GetCurLocation();
}

// Returns the current Location view, or throws when none is available; check HasCurLocation first when absence is expected
///@ ExportMethod GlobalGetter
FO_SCRIPT_API ptr<LocationView> Client_Game_CurLocation(ptr<ClientEngine> client)
{
    auto cur_location {client->GetCurLocation()};

    if (!cur_location) {
        throw ScriptException("No current location (check HasCurLocation first)");
    }

    return cur_location;
}

// Returns whether the client is currently displaying a local Map view
///@ ExportMethod GlobalGetter
FO_SCRIPT_API bool Client_Game_HasCurMap(ptr<ClientEngine> client)
{
    return !!client->GetCurMap();
}

// Returns the current local Map view, or throws when none is loaded; check HasCurMap first when absence is expected
///@ ExportMethod GlobalGetter
FO_SCRIPT_API ptr<MapView> Client_Game_CurMap(ptr<ClientEngine> client)
{
    auto cur_map {client->GetCurMap()};

    if (!cur_map) {
        throw ScriptException("No current map (check HasCurMap first)");
    }

    return cur_map;
}

///@ ApiContract script.method.client.Game.HasDepartedMap experimental Since=2026.1.220-dev
// Returns whether the client still processes the map the player has just left; see View.DepartedMapRetainTime
///@ ExportMethod GlobalGetter
FO_SCRIPT_API bool Client_Game_HasDepartedMap(ptr<ClientEngine> client)
{
    return !!client->GetDepartedMap();
}

///@ ApiContract script.method.client.Game.DepartedMap experimental Since=2026.1.220-dev
// Returns the map the player has just left, or throws when none is retained; check HasDepartedMap first
///@ ExportMethod GlobalGetter
FO_SCRIPT_API ptr<MapView> Client_Game_DepartedMap(ptr<ClientEngine> client)
{
    auto departed_map {client->GetDepartedMap()};

    if (!departed_map) {
        throw ScriptException("No departed map (check HasDepartedMap first)");
    }

    return departed_map;
}

///@ ApiContract script.method.client.Game.ReleaseDepartedMap experimental Since=2026.1.220-dev
// Ends the retention of the departed map before its retain time; the map is destroyed before its next processing
///@ ExportMethod
FO_SCRIPT_API void Client_Game_ReleaseDepartedMap(ptr<ClientEngine> client)
{
    client->ReleaseDepartedMap();
}

// Returns the latest mouse position processed by the client input pipeline
///@ ExportMethod Getter
FO_SCRIPT_API ipos32 Client_Game_MousePos(ptr<ClientEngine> client)
{
    return client->MousePos;
}

// Returns whether the active input backend currently exposes mouse input
///@ ExportMethod
FO_SCRIPT_API bool Client_Game_IsMouseAvailable(ptr<ClientEngine> client)
{
    return client->SprMngr.GetInput()->IsMouseAvailable();
}

// Returns a snapshot of the active input backend's gamepad state
///@ ExportMethod
FO_SCRIPT_API GamepadState Client_Game_GetGamepadState(ptr<ClientEngine> client)
{
    return client->SprMngr.GetInput()->GetGamepadState();
}

// Returns the desktop pixel dimensions of the display containing the client window, or zero when unavailable
///@ ExportMethod
FO_SCRIPT_API isize32 Client_Game_GetDisplaySize(ptr<ClientEngine> client)
{
    return client->SprMngr.GetWindow()->GetDisplaySize();
}

// Returns the client window size in the units SetResolution takes, which are window pixels except on a high-density display
///@ ExportMethod
FO_SCRIPT_API isize32 Client_Game_GetWindowSize(ptr<ClientEngine> client)
{
    return client->SprMngr.GetWindowSize();
}

// Returns the content scale the system applies to the display containing the client window, where 1 is unscaled, or zero when unavailable
///@ ExportMethod
FO_SCRIPT_API float32_t Client_Game_GetDisplayContentScale(ptr<ClientEngine> client)
{
    return client->SprMngr.GetWindow()->GetDisplayContentScale();
}

// Returns distinct pixel dimensions of fullscreen modes for the display containing the client window, or an empty list when unavailable
///@ ExportMethod
FO_SCRIPT_API vector<isize32> Client_Game_GetDisplayModes(ptr<ClientEngine> client)
{
    return client->SprMngr.GetWindow()->GetDisplayModes();
}

// Returns the current logical screen size
///@ ExportMethod GlobalGetter
FO_SCRIPT_API isize32 Client_Game_ScreenSize(ptr<ClientEngine> client)
{
    return client->SprMngr.GetScreenSize();
}

// Returns whether the client window is currently fullscreen
///@ ExportMethod
FO_SCRIPT_API bool Client_Game_IsFullscreen(ptr<ClientEngine> client)
{
    return client->SprMngr.IsFullscreen();
}

// Switches the client window between fullscreen and windowed modes
///@ ExportMethod
FO_SCRIPT_API void Client_Game_ToggleFullscreen(ptr<ClientEngine> client)
{
    client->SprMngr.ToggleFullscreen();
}

// Requests minimization of the client window
///@ ExportMethod
FO_SCRIPT_API void Client_Game_MinimizeWindow(ptr<ClientEngine> client)
{
    client->SprMngr.MinimizeWindow();
}

// Returns whether a connection attempt is currently in progress
///@ ExportMethod
FO_SCRIPT_API bool Client_Game_IsConnecting(ptr<ClientEngine> client)
{
    return client->IsConnecting();
}

// Returns whether the client connection is currently established
///@ ExportMethod
FO_SCRIPT_API bool Client_Game_IsConnected(ptr<ClientEngine> client)
{
    return client->IsConnected();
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
static auto MeasureCritterToHex(ptr<const CritterHexView> cr, mpos hex) -> ContactResult
{
    int32_t dist {GeometryHelper::GetDistance(cr->GetHex(), hex)};
    mpos body_hex {GeometryHelper::GetBodyContactHex(cr->GetHex(), cr->GetMultihex(), hex)};

    return {ReduceByMultihex(dist, cr->GetMultihex()), body_hex, hex};
}

// Critter body to the nearest hex of a footprint
static auto MeasureCritterToFootprint(ptr<const CritterHexView> cr, const_span<mpos> footprint) -> ContactResult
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

// Only contact queries refuse a hex outside the map, the distance queries accept any hex
static void ValidateContactHex(ptr<const MapView> map, mpos hex)
{
    msize map_size {map->GetSize()};

    if (!map_size.is_valid_pos(hex)) {
        throw ScriptException("Hex is outside the map", hex);
    }
}

// Returns edge-to-edge hex distance between two critters on the same map after subtracting both multihex radii and writes the hexes of their bodies it is measured between; throws for off-map or different-map inputs
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetContactHexes(ptr<ClientEngine> client, ptr<CritterView> cr1, ptr<CritterView> cr2, mpos& hex1, mpos& hex2)
{
    ignore_unused(client);

    auto hex_cr1 {cr1.dyn_cast<const CritterHexView>()};
    auto hex_cr2 {cr2.dyn_cast<const CritterHexView>()};

    if (!hex_cr1 || !hex_cr2) {
        throw ScriptException("Critters not on map");
    }

    if (hex_cr1->GetMapId() != hex_cr2->GetMapId()) {
        throw ScriptException("Critters not on map");
    }

    int32_t dist {GeometryHelper::GetDistance(hex_cr1->GetHex(), hex_cr2->GetHex())};
    mpos cr1_hex {GeometryHelper::GetBodyContactHex(hex_cr1->GetHex(), hex_cr1->GetMultihex(), hex_cr2->GetHex())};
    mpos cr2_hex {GeometryHelper::GetBodyContactHex(hex_cr2->GetHex(), hex_cr2->GetMultihex(), cr1_hex)};

    hex1 = cr1_hex;
    hex2 = cr2_hex;
    return ReduceByMultihex(dist, hex_cr1->GetMultihex() + hex_cr2->GetMultihex());
}

// Returns hex distance between the nearest footprint hexes of two items on the same map and writes those hexes; throws for off-map or different-map inputs
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetContactHexes(ptr<ClientEngine> client, ptr<ItemView> item1, ptr<ItemView> item2, mpos& hex1, mpos& hex2)
{
    ignore_unused(client);

    auto hex_item1 {item1.dyn_cast<const ItemHexView>()};
    auto hex_item2 {item2.dyn_cast<const ItemHexView>()};

    if (!hex_item1 || !hex_item2) {
        throw ScriptException("Items not on map");
    }

    if (hex_item1->GetMapId() != hex_item2->GetMapId()) {
        throw ScriptException("Items not on map");
    }

    auto nearest {GeometryHelper::FindNearestHexes(hex_item1->GetFootprintHexes(), hex_item2->GetFootprintHexes())};

    hex1 = nearest.first;
    hex2 = nearest.second;
    return GeometryHelper::GetDistance(nearest.first, nearest.second);
}

// Returns hex distance from a critter to the nearest footprint hex of an item on the same map after subtracting the critter multihex radius and writes the contact hexes; throws for off-map or different-map inputs
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetContactHexes(ptr<ClientEngine> client, ptr<CritterView> cr, ptr<ItemView> item, mpos& crHex, mpos& itemHex)
{
    ignore_unused(client);

    auto hex_cr {cr.dyn_cast<const CritterHexView>()};
    auto hex_item {item.dyn_cast<const ItemHexView>()};

    if (!hex_cr || !hex_item) {
        throw ScriptException("Critter/Item not on map");
    }

    if (hex_cr->GetMapId() != hex_item->GetMapId()) {
        throw ScriptException("Critter/Item not on map");
    }

    auto contacts {MeasureCritterToFootprint(hex_cr, hex_item->GetFootprintHexes())};

    crHex = contacts.First;
    itemHex = contacts.Second;
    return contacts.Distance;
}

// Returns hex distance from the nearest footprint hex of an item to a critter on the same map after subtracting the critter multihex radius and writes the contact hexes; throws for off-map or different-map inputs
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetContactHexes(ptr<ClientEngine> client, ptr<ItemView> item, ptr<CritterView> cr, mpos& itemHex, mpos& crHex)
{
    ignore_unused(client);

    auto hex_cr {cr.dyn_cast<const CritterHexView>()};
    auto hex_item {item.dyn_cast<const ItemHexView>()};

    if (!hex_cr || !hex_item) {
        throw ScriptException("Item/Critter not on map");
    }

    if (hex_cr->GetMapId() != hex_item->GetMapId()) {
        throw ScriptException("Item/Critter not on map");
    }

    auto contacts {MeasureCritterToFootprint(hex_cr, hex_item->GetFootprintHexes())};

    crHex = contacts.First;
    itemHex = contacts.Second;
    return contacts.Distance;
}

// Returns edge-to-center hex distance from an on-map critter to a hex of its map after subtracting its multihex radius and writes the contact hexes; throws when the critter is off map or the hex is outside the map
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetContactHexes(ptr<ClientEngine> client, ptr<CritterView> cr, mpos hex, mpos& crHex, mpos& targetHex)
{
    ignore_unused(client);

    auto hex_cr {cr.dyn_cast<const CritterHexView>()};

    if (!hex_cr) {
        throw ScriptException("Critter not on map");
    }

    ValidateContactHex(hex_cr->GetMap(), hex);

    auto contacts {MeasureCritterToHex(hex_cr, hex)};

    crHex = contacts.First;
    targetHex = contacts.Second;
    return contacts.Distance;
}

// Returns center-to-edge hex distance from a hex of the map to an on-map critter after subtracting its multihex radius and writes the contact hexes; throws when the critter is off map or the hex is outside the map
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetContactHexes(ptr<ClientEngine> client, mpos hex, ptr<CritterView> cr, mpos& targetHex, mpos& crHex)
{
    return Client_Game_GetContactHexes(client, cr, hex, crHex, targetHex);
}

// Returns hex distance from a hex of the map to the nearest footprint hex of an on-map item and writes the contact hexes; throws when the item is off map or the hex is outside the map
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetContactHexes(ptr<ClientEngine> client, mpos hex, ptr<ItemView> item, mpos& targetHex, mpos& itemHex)
{
    ignore_unused(client);

    auto hex_item {item.dyn_cast<const ItemHexView>()};

    if (!hex_item) {
        throw ScriptException("Item not on map");
    }

    ValidateContactHex(hex_item->GetMap(), hex);

    auto contacts {MeasureFootprintToHex(hex_item->GetFootprintHexes(), hex)};

    itemHex = contacts.First;
    targetHex = contacts.Second;
    return contacts.Distance;
}

// Returns hex distance from the nearest footprint hex of an on-map item to a hex of the map and writes the contact hexes; throws when the item is off map or the hex is outside the map
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetContactHexes(ptr<ClientEngine> client, ptr<ItemView> item, mpos hex, mpos& itemHex, mpos& targetHex)
{
    return Client_Game_GetContactHexes(client, hex, item, targetHex, itemHex);
}

// Returns edge-to-edge hex distance between two critters on the same map after subtracting both multihex radii; throws for off-map or different-map inputs
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetDistance(ptr<ClientEngine> client, ptr<CritterView> cr1, ptr<CritterView> cr2)
{
    mpos hex1 {};
    mpos hex2 {};
    return Client_Game_GetContactHexes(client, cr1, cr2, hex1, hex2);
}

// Returns hex distance between the nearest footprint hexes of two items on the same map; throws for off-map or different-map inputs
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetDistance(ptr<ClientEngine> client, ptr<ItemView> item1, ptr<ItemView> item2)
{
    mpos hex1 {};
    mpos hex2 {};
    return Client_Game_GetContactHexes(client, item1, item2, hex1, hex2);
}

// Returns hex distance from a critter to the nearest footprint hex of an item on the same map after subtracting the critter multihex radius; throws for off-map or different-map inputs
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetDistance(ptr<ClientEngine> client, ptr<CritterView> cr, ptr<ItemView> item)
{
    mpos cr_hex {};
    mpos item_hex {};
    return Client_Game_GetContactHexes(client, cr, item, cr_hex, item_hex);
}

// Returns hex distance from the nearest footprint hex of an item to a critter on the same map after subtracting the critter multihex radius; throws for off-map or different-map inputs
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetDistance(ptr<ClientEngine> client, ptr<ItemView> item, ptr<CritterView> cr)
{
    mpos item_hex {};
    mpos cr_hex {};
    return Client_Game_GetContactHexes(client, item, cr, item_hex, cr_hex);
}

// Returns edge-to-center hex distance from an on-map critter to a hex after subtracting its multihex radius; throws when the critter is off map
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetDistance(ptr<ClientEngine> client, ptr<CritterView> cr, mpos hex)
{
    ignore_unused(client);

    auto hex_cr {cr.dyn_cast<const CritterHexView>()};

    if (!hex_cr) {
        throw ScriptException("Critter not on map");
    }

    return MeasureCritterToHex(hex_cr, hex).Distance;
}

// Returns center-to-edge hex distance from a hex to an on-map critter after subtracting its multihex radius; throws when the critter is off map
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetDistance(ptr<ClientEngine> client, mpos hex, ptr<CritterView> cr)
{
    return Client_Game_GetDistance(client, cr, hex);
}

// Returns hex distance from a hex to the nearest footprint hex of an on-map item; throws when the item is off map
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetDistance(ptr<ClientEngine> client, mpos hex, ptr<ItemView> item)
{
    ignore_unused(client);

    auto hex_item {item.dyn_cast<const ItemHexView>()};

    if (!hex_item) {
        throw ScriptException("Item not on map");
    }

    return MeasureFootprintToHex(hex_item->GetFootprintHexes(), hex).Distance;
}

// Returns hex distance from the nearest footprint hex of an on-map item to a hex; throws when the item is off map
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetDistance(ptr<ClientEngine> client, ptr<ItemView> item, mpos hex)
{
    return Client_Game_GetDistance(client, hex, item);
}

// Writes every current texture atlas to a timestamped diagnostic PNG directory whose name includes total atlas memory use
///@ ExportMethod
FO_SCRIPT_API void Client_Game_DumpAtlases(ptr<ClientEngine> client)
{
    client->SprMngr.GetAtlasMngr()->DumpAtlases(client->Settings->Common.UserWritablePath);
}

// Changes the logical screen size and, for a non-virtual window, the native client window size to the supplied dimensions
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetResolution(ptr<ClientEngine> client, int32_t width, int32_t height)
{
    client->SprMngr.SetResolution({width, height}, {width, height});
}

// Changes the logical screen size and, for a non-virtual window, the native client window size independently, so the interface can be larger than one window pixel per unit
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetResolution(ptr<ClientEngine> client, isize32 screenSize, isize32 windowSize)
{
    if (screenSize.width <= 0 || screenSize.height <= 0) {
        throw ScriptException("Screen size must be positive", screenSize);
    }
    if (windowSize.width <= 0 || windowSize.height <= 0) {
        throw ScriptException("Window size must be positive", windowSize);
    }

    client->SprMngr.SetResolution(screenSize, windowSize);
}

// Reports whether the client window currently stays above other windows
///@ ExportMethod
FO_SCRIPT_API bool Client_Game_IsAlwaysOnTop(ptr<ClientEngine> client)
{
    return client->SprMngr.IsAlwaysOnTop();
}

// Enables or disables the client window's always-on-top mode
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetAlwaysOnTop(ptr<ClientEngine> client, bool enable)
{
    client->SprMngr.SetAlwaysOnTop(enable);
}

// Returns the frame rate cap in frames per second or zero without one; where the display paces the frames (iOS, Android, Web, VSync) the cap is its refresh rate, or zero when the platform does not report it
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetFrameRateCap(ptr<ClientEngine> client)
{
    ignore_unused(client);

    return GetApp()->GetFrameRateCap();
}

// Changes the live frame rate cap of the application loop without mutating startup settings; zero removes the cap, and where the display paces the frames the call has no effect
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetFrameRateCap(ptr<ClientEngine> client, int32_t fps)
{
    ignore_unused(client);

    if (fps < 0) {
        throw ScriptException("Frame rate cap can't be negative", fps);
    }

    GetApp()->SetFrameRateCap(fps);
}

// Returns the live music-volume percentage owned by the audio manager
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetMusicVolume(ptr<ClientEngine> client)
{
    return client->AudioMngr.GetMusicVolume();
}

// Changes the live music-volume percentage without mutating startup settings
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetMusicVolume(ptr<ClientEngine> client, int32_t volume)
{
    client->AudioMngr.SetMusicVolume(volume);
}

// Returns the live sound-effect volume percentage owned by the audio manager
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetSoundVolume(ptr<ClientEngine> client)
{
    return client->AudioMngr.GetSoundVolume();
}

// Changes the live sound-effect volume percentage without mutating startup settings
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetSoundVolume(ptr<ClientEngine> client, int32_t volume)
{
    client->AudioMngr.SetSoundVolume(volume);
}

// Returns the connection's cumulative sent-byte counter narrowed to uint32
///@ ExportMethod
FO_SCRIPT_API uint32_t Client_Game_BytesSend(ptr<ClientEngine> client)
{
    return numeric_cast<uint32_t>(client->GetConnection()->GetBytesSend());
}

// Returns the connection's cumulative received-byte counter narrowed to uint32
///@ ExportMethod
FO_SCRIPT_API uint32_t Client_Game_BytesReceive(ptr<ClientEngine> client)
{
    return numeric_cast<uint32_t>(client->GetConnection()->GetBytesReceived());
}

// Returns the most recently measured client-server round-trip time in milliseconds
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetPing(ptr<ClientEngine> client)
{
    return client->GetConnection()->GetPing();
}

// Finds a live item by nonzero id, searching the chosen inventory first and then visible map/off-map items and critter inventories; returns null when absent or destroyed
///@ ExportMethod
FO_SCRIPT_API nptr<ItemView> Client_Game_GetItem(ptr<ClientEngine> client, ident_t itemId)
{
    if (!itemId) {
        throw ScriptException("Item id arg is zero");
    }

    nptr<ItemView> item {};

    // On chosen
    if (auto chosen {client->GetChosen()}) {
        item = chosen->GetInvItem(itemId);
    }

    // On map
    auto cur_map {client->GetCurMap()};

    if (cur_map) {
        if (!item) {
            if (auto map_item {cur_map->GetItem(itemId)}) {
                item = map_item;
            }
        }

        if (!item) {
            span<refcount_ptr<CritterHexView>> map_critters {cur_map->GetCritters()};

            for (size_t i {0}; i < map_critters.size(); i++) {
                auto cr {map_critters[i].as_ptr()};

                if (!cr->GetIsChosen()) {
                    item = cr->GetInvItem(itemId);

                    if (item) {
                        break;
                    }
                }
            }
        }
    }
    else {
        if (!item) {
            span<refcount_ptr<CritterView>> off_map_critters {client->GetOffMapCritters()};

            for (size_t i {0}; i < off_map_critters.size(); i++) {
                auto cr {off_map_critters[i].as_ptr()};

                if (!cr->GetIsChosen()) {
                    item = cr->GetInvItem(itemId);

                    if (item) {
                        break;
                    }
                }
            }
        }
    }

    if (!item) {
        return nullptr;
    }

    if (item->IsDestroyed()) {
        return nullptr;
    }

    return item;
}

// Finds a critter by id on the current local map, or among off-map group critters when no local map is loaded; returns null for zero, absent, or destroying local-map entries
///@ ExportMethod
FO_SCRIPT_API nptr<CritterView> Client_Game_GetCritter(ptr<ClientEngine> client, ident_t crId)
{
    if (!crId) {
        return nullptr;
    }

    if (auto cur_map {client->GetCurMap()}) {
        auto cr {cur_map->GetCritter(crId)};

        if (!cr) {
            return nullptr;
        }

        if (cr->IsDestroyed() || cr->IsDestroying()) {
            return nullptr;
        }

        return cr;
    }
    else {
        auto cr {client->GetOffMapCritter(crId)};
        return cr;
    }
}

// Returns current local-map or off-map group critters that satisfy the requested CritterFindType filter
///@ ExportMethod
FO_SCRIPT_API vector<ptr<CritterView>> Client_Game_GetCritters(ptr<ClientEngine> client, CritterFindType findType)
{
    vector<ptr<CritterView>> critters {};

    if (auto cur_map {client->GetCurMap()}) {
        span<refcount_ptr<CritterHexView>> map_critters {cur_map->GetCritters()};
        critters.reserve(map_critters.size());

        for (size_t i {0}; i < map_critters.size(); i++) {
            auto cr {map_critters[i].as_ptr()};

            if (cr->CheckFind(findType)) {
                critters.emplace_back(cr);
            }
        }
    }
    else {
        span<refcount_ptr<CritterView>> off_map_critters {client->GetOffMapCritters()};
        critters.reserve(off_map_critters.size());

        for (size_t i {0}; i < off_map_critters.size(); i++) {
            auto cr {off_map_critters[i].as_ptr()};

            if (cr->CheckFind(findType)) {
                critters.emplace_back(cr);
            }
        }
    }

    return critters;
}

// Returns current local-map or off-map group critters that match the optional prototype id and requested CritterFindType filter; an empty id matches every prototype
///@ ExportMethod
FO_SCRIPT_API vector<ptr<CritterView>> Client_Game_GetCritters(ptr<ClientEngine> client, hstring pid, CritterFindType findType)
{
    vector<ptr<CritterView>> critters {};

    if (auto cur_map {client->GetCurMap()}) {
        span<refcount_ptr<CritterHexView>> map_critters {cur_map->GetCritters()};

        if (!pid) {
            for (size_t i {0}; i < map_critters.size(); i++) {
                auto cr {map_critters[i].as_ptr()};

                if (cr->CheckFind(findType)) {
                    critters.emplace_back(cr);
                }
            }
        }
        else {
            for (size_t i {0}; i < map_critters.size(); i++) {
                auto cr {map_critters[i].as_ptr()};

                if (cr->GetProtoId() == pid && cr->CheckFind(findType)) {
                    critters.emplace_back(cr);
                }
            }
        }
    }
    else {
        span<refcount_ptr<CritterView>> off_map_critters {client->GetOffMapCritters()};

        if (!pid) {
            for (size_t i {0}; i < off_map_critters.size(); i++) {
                auto cr {off_map_critters[i].as_ptr()};

                if (cr->CheckFind(findType)) {
                    critters.emplace_back(cr);
                }
            }
        }
        else {
            for (size_t i {0}; i < off_map_critters.size(); i++) {
                auto cr {off_map_critters[i].as_ptr()};

                if (cr->GetProtoId() == pid && cr->CheckFind(findType)) {
                    critters.emplace_back(cr);
                }
            }
        }
    }

    return critters;
}

// Returns current local-map or off-map group critters whose prototype id matches the supplied prototype and that satisfy the requested CritterFindType filter
///@ ExportMethod
FO_SCRIPT_API vector<ptr<CritterView>> Client_Game_GetCritters(ptr<ClientEngine> client, ptr<ProtoCritter> proto, CritterFindType findType)
{
    vector<ptr<CritterView>> critters {};

    if (auto cur_map {client->GetCurMap()}) {
        span<refcount_ptr<CritterHexView>> map_critters {cur_map->GetCritters()};

        for (size_t i {0}; i < map_critters.size(); i++) {
            auto cr {map_critters[i].as_ptr()};

            if (cr->GetProtoId() == proto->GetProtoId() && cr->CheckFind(findType)) {
                critters.emplace_back(cr);
            }
        }
    }
    else {
        span<refcount_ptr<CritterView>> off_map_critters {client->GetOffMapCritters()};

        for (size_t i {0}; i < off_map_critters.size(); i++) {
            auto cr {off_map_critters[i].as_ptr()};

            if (cr->GetProtoId() == proto->GetProtoId() && cr->CheckFind(findType)) {
                critters.emplace_back(cr);
            }
        }
    }

    return critters;
}

// Drops null handles and stably sorts critters by map render depth: hex Y, hex X, then sprite sort value when available, with handle order as the final tie-breaker
///@ ExportMethod
FO_SCRIPT_API vector<ptr<CritterView>> Client_Game_SortCrittersByDeep(ptr<ClientEngine> client, readonly_vector<nptr<CritterView>> critters)
{
    ignore_unused(client);

    vector<ptr<CritterView>> sorted_critters {};
    sorted_critters.reserve(critters.size());

    for (nptr<CritterView> cr : critters) {
        if (!cr) {
            continue;
        }

        sorted_critters.emplace_back(cr);
    }

    std::ranges::stable_sort(sorted_critters, [](ptr<const CritterView> cr1, ptr<const CritterView> cr2) {
        mpos cr1_pos {cr1->GetHex()};
        mpos cr2_pos {cr2->GetHex()};

        if (cr1_pos.y == cr2_pos.y) {
            if (cr1_pos.x == cr2_pos.x) {
                auto cr1_hex {cr1.dyn_cast<const CritterHexView>()};
                auto cr2_hex {cr2.dyn_cast<const CritterHexView>()};

                if (cr1_hex && cr2_hex) {
                    if (cr1_hex->IsMapSpriteValid() && cr2_hex->IsMapSpriteValid()) {
                        return cr1_hex->GetMapSprite()->GetSortValue() < cr2_hex->GetMapSprite()->GetSortValue();
                    }
                }

                return cr1 < cr2;
            }

            return cr1_pos.x < cr2_pos.x;
        }

        return cr1_pos.y < cr2_pos.y;
    });

    return sorted_critters;
}

// Returns the source-backed audio resource paths indexed by Audio.SoundFileExtensions
///@ ExportMethod
FO_SCRIPT_API vector<string> Client_Game_GetSoundNames(ptr<ClientEngine> client)
{
    auto sound_names {client->AudioMngr.GetSoundNames()};
    return vector<string> {sound_names.begin(), sound_names.end()};
}

// Starts the exact baked audio resource and returns its non-reused lifetime handle, or zero when no live sound starts
///@ ExportMethod
FO_SCRIPT_API uint32_t Client_Game_PlaySound(ptr<ClientEngine> client, string_view soundName)
{
    return client->AudioMngr.PlaySound(soundName);
}

// Starts the exact baked audio resource with initial attenuation and pan and returns its lifetime handle, or zero on failure
///@ ExportMethod
FO_SCRIPT_API uint32_t Client_Game_PlaySound(ptr<ClientEngine> client, string_view soundName, float32_t attenuation, float32_t pan)
{
    return client->AudioMngr.PlaySound(soundName, attenuation, pan);
}

// Updates attenuation and pan for a live sound handle and returns false after that sound has ended
///@ ExportMethod
FO_SCRIPT_API bool Client_Game_UpdateSound(ptr<ClientEngine> client, uint32_t soundId, float32_t attenuation, float32_t pan)
{
    return client->AudioMngr.UpdateSound(soundId, attenuation, pan);
}

// Starts a continuous sound effect and returns its lifetime handle, or zero when no sound starts
///@ ExportMethod
FO_SCRIPT_API uint32_t Client_Game_PlaySoundLoop(ptr<ClientEngine> client, string_view soundName)
{
    return client->AudioMngr.PlaySoundLoop(soundName);
}

// Stops the sound effect with the supplied handle and reports whether it was still playing
///@ ExportMethod
FO_SCRIPT_API bool Client_Game_StopSound(ptr<ClientEngine> client, uint32_t soundId)
{
    return client->AudioMngr.StopSound(soundId);
}

// Reports whether the mixer still holds a music track, regardless of its volume
///@ ExportMethod
FO_SCRIPT_API bool Client_Game_IsMusicPlaying(ptr<ClientEngine> client)
{
    return client->AudioMngr.IsMusicPlaying();
}

// Starts named music with the supplied repeat delay and returns whether playback was accepted; an empty name stops current music and returns true
///@ ExportMethod
FO_SCRIPT_API bool Client_Game_PlayMusic(ptr<ClientEngine> client, string_view musicName, timespan repeatTime)
{
    if (musicName.empty()) {
        client->AudioMngr.StopMusic();
        return true;
    }

    return client->AudioMngr.PlayMusic(musicName, repeatTime);
}

// Starts fullscreen video playback, optionally queueing behind an active video; a nonqueued request replaces playback and clears the queue, and an empty name stops it
///@ ExportMethod
FO_SCRIPT_API void Client_Game_PlayVideo(ptr<ClientEngine> client, string_view videoName, bool canInterrupt, bool enqueue)
{
    client->PlayVideo(videoName, canInterrupt, enqueue);
}

// Returns whether a fullscreen video clip is currently active
///@ ExportMethod
FO_SCRIPT_API bool Client_Game_IsVideoPlaying(ptr<ClientEngine> client)
{
    return client->IsVideoPlaying();
}

// Creates an independently drawable video playback object from a required resource, configures looping, and transfers ownership to the script
///@ ExportMethod PassOwnership
FO_SCRIPT_API ptr<VideoPlayback> Client_Game_CreateVideoPlayback(ptr<ClientEngine> client, string_view videoName, bool looped)
{
    auto file {client->Resources.ReadFile(videoName)};

    if (!file) {
        throw ScriptException("Video file not found", videoName);
    }

    VideoClip clip {file.GetData()};
    auto tex {client->SprMngr.GetRender().CreateTexture(clip.GetSize(), true, false)};

    clip.SetLooped(looped);

    auto video {safe_alloc::make_refcounted<VideoPlayback>()};

    video->PlaybackResources.emplace(std::move(clip), std::move(tex));

    video->addref();
    return video;
}

// During RenderIface, advances and draws a non-null video playback into a positive-size rectangle and marks the object stopped when its clip ends
///@ ExportMethod
FO_SCRIPT_API void Client_Game_DrawVideoPlayback(ptr<ClientEngine> client, nptr<VideoPlayback> video, ipos32 pos, isize32 size)
{
    if (!client->CanDrawInScripts) {
        throw ScriptException("You can use this function only in RenderIface event");
    }

    if (!video) {
        return;
    }

    if (!video->PlaybackResources) {
        return;
    }

    auto resources {make_ptr(&*video->PlaybackResources)};

    if (size.width > 0 && size.height > 0) {
        resources->Tex->UpdateTextureRegion({}, resources->Tex->Size, resources->Clip.RenderFrame());

        irect32 r {pos.x, pos.y, size.width, size.height};
        client->SprMngr.DrawTexture(resources->Tex, false, nullptr, &r);
    }

    if (resources->Clip.IsStopped()) {
        video->PlaybackResources.reset();
        video->Stopped = true;
    }
}

// Returns a uniformly random text variant from the requested language pack, using the current pack for an empty or current language name and caching other loaded packs; texts the server delivers exist only in the current language
///@ ExportMethod
FO_SCRIPT_API string Client_Game_GetText(ptr<ClientEngine> client, string_view langName, TextPackKey textKey)
{
    if (langName.empty() || langName == client->GetCurLangName()) {
        return string(client->GetCurLangPack(textKey).GetText(textKey));
    }

    return string(client->GetLangPack(langName).GetText(textKey));
}

// Returns a uniformly random current-language text variant for a key, from the baked packs or the texts the server delivered
///@ ExportMethod
FO_SCRIPT_API string Client_Game_GetText(ptr<ClientEngine> client, TextPackKey textKey)
{
    return string(client->GetCurLangPack(textKey).GetText(textKey));
}

// Returns the zero-based current-language text variant for a key; an out-of-range index yields an empty string and a negative index throws
///@ ExportMethod
FO_SCRIPT_API string Client_Game_GetText(ptr<ClientEngine> client, TextPackKey textKey, int32_t textIndex)
{
    if (textIndex < 0) {
        throw ScriptException("Text index arg must not be negative", textIndex);
    }

    return string(client->GetCurLangPack(textKey).GetText(textKey, numeric_cast<size_t>(textIndex)));
}

// Returns the number of current-language text variants registered for a key, in the baked packs or the texts the server delivered
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetTextCount(ptr<ClientEngine> client, TextPackKey textKey)
{
    return numeric_cast<int32_t>(client->GetCurLangPack(textKey).GetTextCount(textKey));
}

// Returns whether the current language holds the supplied text key, in the baked packs or the texts the server delivered
///@ ExportMethod
FO_SCRIPT_API bool Client_Game_IsTextPresent(ptr<ClientEngine> client, TextPackKey textKey)
{
    return client->GetCurLangPack(textKey).IsTextPresent(textKey);
}

// Returns a copy of text with occurrences of the supplied substring replaced by another string
///@ ExportMethod
FO_SCRIPT_API string Client_Game_ReplaceText(ptr<ClientEngine> client, string_view text, string_view from, string_view to)
{
    ignore_unused(client);

    return strex(text).replace(from, to);
}

// Returns a copy of text with occurrences of the supplied substring replaced by the decimal representation of an integer
///@ ExportMethod
FO_SCRIPT_API string Client_Game_ReplaceText(ptr<ClientEngine> client, string_view text, string_view from, int64_t to)
{
    ignore_unused(client);

    return strex(text).replace(from, strex("{}", to));
}

// Preloads each named model through the 3D model manager; throws when the 3D submodule or model sprite factory is unavailable
///@ ExportMethod
FO_SCRIPT_API void Client_Game_Preload3dFiles(ptr<ClientEngine> client, readonly_vector<string> fnames)
{
#if FO_ENABLE_3D
    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    FO_VERIFY_AND_THROW(factory, "Missing model sprite factory");

    for (const auto& fname : fnames) {
        factory->GetModelMngr()->PreloadModel(fname);
    }

#else
    ignore_unused(client, fnames);
    throw NotEnabled3DException("3D submodule not enabled");
#endif
}

// Binds TrueType faces as a fallback chain to a client font slot at a pixel size; rebinding the slot rebuilds the font and releases its previous glyph sheet
///@ ExportMethod
FO_SCRIPT_API void Client_Game_BindFont(ptr<ClientEngine> client, FontType font, readonly_vector<string> faceFnames, int32_t pixelSize, FontOptions options, readonly_vector<int32_t> preloadRanges)
{
    client->FontMngr.BindTrueTypeFont(font, faceFnames, pixelSize, options, preloadRanges, AtlasType::IfaceSprites);
}

// Rebinds effect slots selected by EffectType to an effect resource; subtype selects font or offscreen instances where that effect class requires one.
// The sprite classes rebind only their shared slot with subtype 0, one item picks its own effect through Item.SpriteEffect
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetEffect(ptr<ClientEngine> client, EffectType effectType, int64_t effectSubtype, string_view effectPath)
{
    client->SetEffect(effectType, effectSubtype, effectPath);
}

// Writes one script float at a validated index in the selected effect instance's script-value buffer
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetEffectScriptValue(ptr<ClientEngine> client, EffectType effectType, int64_t effectSubtype, int32_t valueIndex, float32_t value)
{
    client->SetEffectScriptValue(effectType, effectSubtype, valueIndex, value);
}

// Copies a validated slice of the supplied values into the selected effect instance's script-value buffer starting at valueStartIndex
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetEffectScriptValues(ptr<ClientEngine> client, EffectType effectType, int64_t effectSubtype, int32_t valueStartIndex, readonly_vector<float32_t> values, int32_t valuesOffset = 0, int32_t valuesCount = -1)
{
    const_span<float32_t> values_span {};

    if (!values.empty()) {
        values_span = {values.data(), values.size()};
    }

    client->SetEffectScriptValues(effectType, effectSubtype, valueStartIndex, values_span, valuesOffset, valuesCount);
}

// Clears all script values associated with the selected effect instance
///@ ExportMethod
FO_SCRIPT_API void Client_Game_ClearEffectScriptValues(ptr<ClientEngine> client, EffectType effectType, int64_t effectSubtype)
{
    client->ClearEffectScriptValues(effectType, effectSubtype);
}

// Injects a mouse-move input event when the requested position differs from the current client mouse position, including the computed delta
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SimulateMouseMove(ptr<ClientEngine> client, ipos32 pos)
{
    ipos32 prev_pos {client->MousePos};

    if (prev_pos.x != pos.x || prev_pos.y != pos.y) {
        client->ProcessInputEvent(MakeInputEvent(InputEvent::MouseMoveEvent {pos.x, pos.y, checked_sub(pos.x, prev_pos.x), checked_sub(pos.y, prev_pos.y)}));
    }
}

// Moves the simulated mouse to the requested position when needed, then injects a button-down event
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SimulateMouseDown(ptr<ClientEngine> client, ipos32 pos, MouseButton button)
{
    ipos32 prev_pos {client->MousePos};

    if (prev_pos.x != pos.x || prev_pos.y != pos.y) {
        client->ProcessInputEvent(MakeInputEvent(InputEvent::MouseMoveEvent {pos.x, pos.y, checked_sub(pos.x, prev_pos.x), checked_sub(pos.y, prev_pos.y)}));
    }

    client->ProcessInputEvent(MakeInputEvent(InputEvent::MouseDownEvent {button}));
}

// Moves the simulated mouse to the requested position when needed, then injects a button-up event
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SimulateMouseUp(ptr<ClientEngine> client, ipos32 pos, MouseButton button)
{
    ipos32 prev_pos {client->MousePos};

    if (prev_pos.x != pos.x || prev_pos.y != pos.y) {
        client->ProcessInputEvent(MakeInputEvent(InputEvent::MouseMoveEvent {pos.x, pos.y, checked_sub(pos.x, prev_pos.x), checked_sub(pos.y, prev_pos.y)}));
    }

    client->ProcessInputEvent(MakeInputEvent(InputEvent::MouseUpEvent {button}));
}

// Moves the simulated mouse when needed and injects either a wheel step or a matching button-down/button-up pair
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SimulateMouseClick(ptr<ClientEngine> client, ipos32 pos, MouseButton button)
{
    ipos32 prev_pos {client->MousePos};

    if (prev_pos.x != pos.x || prev_pos.y != pos.y) {
        client->ProcessInputEvent(MakeInputEvent(InputEvent::MouseMoveEvent {pos.x, pos.y, checked_sub(pos.x, prev_pos.x), checked_sub(pos.y, prev_pos.y)}));
    }

    if (button == MouseButton::WheelUp) {
        client->ProcessInputEvent(MakeInputEvent(InputEvent::MouseWheelEvent {1}));
    }
    else if (button == MouseButton::WheelDown) {
        client->ProcessInputEvent(MakeInputEvent(InputEvent::MouseWheelEvent {-1}));
    }
    else {
        client->ProcessInputEvent(MakeInputEvent(InputEvent::MouseDownEvent {button}));
        client->ProcessInputEvent(MakeInputEvent(InputEvent::MouseUpEvent {button}));
    }
}

// Injects a touch-down event for the supplied finger id and client position
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SimulateTouchDown(ptr<ClientEngine> client, int64_t fingerId, ipos32 pos)
{
    client->ProcessInputEvent(MakeInputEvent(InputEvent::TouchDownEvent {fingerId, pos.x, pos.y}));
}

// Injects a touch-move event with the supplied finger id, position, and movement offset
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SimulateTouchMove(ptr<ClientEngine> client, int64_t fingerId, ipos32 pos, ipos32 offsetPos)
{
    client->ProcessInputEvent(MakeInputEvent(InputEvent::TouchMoveEvent {fingerId, pos.x, pos.y, offsetPos.x, offsetPos.y}));
}

// Injects a touch-up event for the supplied finger id and client position
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SimulateTouchUp(ptr<ClientEngine> client, int64_t fingerId, ipos32 pos)
{
    client->ProcessInputEvent(MakeInputEvent(InputEvent::TouchUpEvent {fingerId, pos.x, pos.y}));
}

// Injects a touch-tap event at the supplied client position
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SimulateTouchTap(ptr<ClientEngine> client, ipos32 pos)
{
    client->ProcessInputEvent(MakeInputEvent(InputEvent::TouchTapEvent {pos.x, pos.y}));
}

// Injects a touch-scroll event at the supplied client position with the signed pixel offset
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SimulateTouchScroll(ptr<ClientEngine> client, ipos32 pos, ipos32 offsetPos)
{
    client->ProcessInputEvent(MakeInputEvent(InputEvent::TouchScrollEvent {pos.x, pos.y, offsetPos.x, offsetPos.y}));
}

// Raises the disconnect notification without touching the connection itself
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SimulateDisconnect(ptr<ClientEngine> client)
{
    // Delivers the notification a real disconnect ends with, leaving the connection itself alone, the way
    // simulated input delivers a key without a keyboard: a test of the reaction must not end its own session
    client->OnDisconnected.Fire();
}

// Raises the client connecting-failed event as the transport would deliver it
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SimulateConnectingFailed(ptr<ClientEngine> client)
{
    client->OnConnectingFailed.Fire();
}

// Raises an engine info message with optional extra text, as the server would deliver it
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SimulateInfoMessage(ptr<ClientEngine> client, EngineInfoMessage infoMessage, string_view extraText = "")
{
    client->OnInfoMessage.Fire(infoMessage, string(extraText));
}

// Injects a key-down event carrying optional text followed by key-up; KeyCode::None is a no-op
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SimulateKeyPress(ptr<ClientEngine> client, KeyCode key, string_view text = "")
{
    if (key == KeyCode::None) {
        return;
    }

    client->ProcessInputEvent(MakeInputEvent(InputEvent::KeyDownEvent {key, string(text)}));
    client->ProcessInputEvent(MakeInputEvent(InputEvent::KeyUpEvent {key}));
}

// Injects key1 down, a complete key2 press, then key1 up, skipping either KeyCode::None value and doing nothing when both are None
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SimulateKeyboardPress(ptr<ClientEngine> client, KeyCode key1, KeyCode key2, string_view key1Text, string_view key2Text)
{
    if (key1 == KeyCode::None && key2 == KeyCode::None) {
        return;
    }

    if (key1 != KeyCode::None) {
        client->ProcessInputEvent(MakeInputEvent(InputEvent::KeyDownEvent {key1, string(key1Text)}));
    }

    if (key2 != KeyCode::None) {
        client->ProcessInputEvent(MakeInputEvent(InputEvent::KeyDownEvent {key2, string(key2Text)}));
        client->ProcessInputEvent(MakeInputEvent(InputEvent::KeyUpEvent {key2}));
    }

    if (key1 != KeyCode::None) {
        client->ProcessInputEvent(MakeInputEvent(InputEvent::KeyUpEvent {key1}));
    }
}

// Loads a named sprite into the interface atlas, starts its default animation, and returns a client-local handle, or zero when unresolved
///@ ExportMethod
FO_SCRIPT_API uint32_t Client_Game_LoadSprite(ptr<ClientEngine> client, string_view sprName)
{
    return client->AnimLoad(client->Hashes.to_hashed_string(sprName), AtlasType::IfaceSprites);
}

// Loads a hashed sprite resource into the interface atlas, starts its default animation, and returns a client-local handle, or zero when unresolved
///@ ExportMethod
FO_SCRIPT_API uint32_t Client_Game_LoadSprite(ptr<ClientEngine> client, hstring nameHash)
{
    return client->AnimLoad(nameHash, AtlasType::IfaceSprites);
}

// Loads a named sprite into the map-sprite atlas, starts its default animation, and returns a client-local handle, or zero when unresolved
///@ ExportMethod
FO_SCRIPT_API uint32_t Client_Game_LoadMapSprite(ptr<ClientEngine> client, string_view sprName)
{
    return client->AnimLoad(client->Hashes.to_hashed_string(sprName), AtlasType::MapSprites);
}

// Loads a hashed sprite resource into the map-sprite atlas, starts its default animation, and returns a client-local handle, or zero when unresolved
///@ ExportMethod
FO_SCRIPT_API uint32_t Client_Game_LoadMapSprite(ptr<ClientEngine> client, hstring nameHash)
{
    return client->AnimLoad(nameHash, AtlasType::MapSprites);
}

// Loads the sprite-geometry angle of a picture map resource that serves the direction into the map-sprite atlas, starts its default animation, and returns a client-local handle, or zero when unresolved.
// Only Map.DrawMapSprite applies the screen shift of that angle on top of the holder offset, as for a placed item; screen-space draws (Game.DrawSprite, DrawSpritePattern, ImGui image draws) draw the sprite unshifted, and a picture without geometry ignores the direction
///@ ExportMethod
FO_SCRIPT_API uint32_t Client_Game_LoadMapSprite(ptr<ClientEngine> client, hstring nameHash, mdir dir)
{
    return client->AnimLoad(nameHash, AtlasType::MapSprites, dir);
}

// Loads a named sprite as a separate one-image texture, starts its default animation, and returns a client-local handle, or zero when unresolved
///@ ExportMethod
FO_SCRIPT_API uint32_t Client_Game_LoadSeparateSprite(ptr<ClientEngine> client, string_view sprName)
{
    return client->AnimLoad(client->Hashes.to_hashed_string(sprName), AtlasType::OneImage);
}

// Loads a hashed sprite resource as a separate one-image texture, starts its default animation, and returns a client-local handle, or zero when unresolved
///@ ExportMethod
FO_SCRIPT_API uint32_t Client_Game_LoadSeparateSprite(ptr<ClientEngine> client, hstring nameHash)
{
    return client->AnimLoad(nameHash, AtlasType::OneImage);
}

static auto RequireAnimationSprite(ptr<ClientEngine> client, uint32_t spr_id) -> ptr<Sprite>
{
    auto sprite {client->AnimGetSpr(spr_id)};
    FO_VERIFY_AND_THROW(sprite, "Unknown sprite handle", spr_id);
    FO_VERIFY_AND_THROW(sprite.dyn_cast<SpriteSheet>() || sprite.dyn_cast<AtlasSprite>(), "Sprite is not a 2D frame resource", spr_id);

    return sprite;
}

static auto RequireAnimationFrame(ptr<ClientEngine> client, uint32_t spr_id, int32_t frame, mdir dir) -> ptr<const Sprite>
{
    auto sprite {RequireAnimationSprite(client, spr_id)};
    auto sheet {sprite.dyn_cast<SpriteSheet>()};

    if (sheet) {
        auto direction {sheet->GetDirection(dir)};
        FO_VERIFY_AND_THROW(direction, "Missing sprite direction", spr_id, dir);
        int32_t frame_count {direction->GetFramesCount()};
        FO_VERIFY_AND_THROW(frame >= 0 && frame < frame_count, "Sprite frame index is out of range", spr_id, frame, frame_count);

        return direction->GetSprite(frame);
    }

    FO_VERIFY_AND_THROW(frame == 0, "Static sprite frame index must be zero", spr_id, frame);

    return sprite;
}

// Returns a checked 2D sprite's frame count; static images have one frame
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetSpriteFrameCount(ptr<ClientEngine> client, uint32_t sprId)
{
    auto sprite {RequireAnimationSprite(client, sprId)};
    auto sheet {sprite.dyn_cast<SpriteSheet>()};

    return sheet ? sheet->GetFramesCount() : 1;
}

// Returns a checked 2D sprite's direction count; static images have one direction
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetSpriteDirectionCount(ptr<ClientEngine> client, uint32_t sprId)
{
    auto sprite {RequireAnimationSprite(client, sprId)};
    auto sheet {sprite.dyn_cast<SpriteSheet>()};

    return sheet ? sheet->GetDirectionCount() : 1;
}

// Returns a checked 2D sprite's duration; static images have zero duration
///@ ExportMethod
FO_SCRIPT_API timespan Client_Game_GetSpriteDuration(ptr<ClientEngine> client, uint32_t sprId)
{
    auto sprite {RequireAnimationSprite(client, sprId)};
    auto sheet {sprite.dyn_cast<SpriteSheet>()};

    return sheet ? sheet->GetDuration() : timespan::zero;
}

// Returns a checked frame's absolute pixel draw offset; one-direction sources serve every direction
///@ ExportMethod
FO_SCRIPT_API ipos32 Client_Game_GetSpriteFrameOffset(ptr<ClientEngine> client, uint32_t sprId, int32_t frame, mdir dir)
{
    auto frame_sprite {RequireAnimationFrame(client, sprId, frame, dir)};
    auto sprite {RequireAnimationSprite(client, sprId)};
    auto sheet {sprite.dyn_cast<SpriteSheet>()};

    return sheet ? sheet->GetDirection(dir)->GetSpriteOffset(frame) : frame_sprite->GetOffset();
}

// Returns a checked frame's pixel motion delta; static images have zero displacement
///@ ExportMethod
FO_SCRIPT_API ipos32 Client_Game_GetSpriteFrameMotion(ptr<ClientEngine> client, uint32_t sprId, int32_t frame, mdir dir)
{
    (void)RequireAnimationFrame(client, sprId, frame, dir);

    auto sprite {RequireAnimationSprite(client, sprId)};
    auto sheet {sprite.dyn_cast<SpriteSheet>()};

    return sheet ? sheet->GetDirection(dir)->GetSpriteMotion()[numeric_cast<size_t>(frame)] : ipos32 {};
}

// Creates a stopped independent 2D sequence from explicit direction-major frame arrays and duration
///@ ExportMethod
FO_SCRIPT_API uint32_t Client_Game_CreateSpriteSequence(ptr<ClientEngine> client, readonly_vector<uint32_t> sources, readonly_vector<int32_t> frames, readonly_vector<ipos32> offsets, readonly_vector<ipos32> motions, int32_t framesPerDirection, timespan duration)
{
    FO_VERIFY_AND_THROW(framesPerDirection > 0 && !sources.empty(), "Sprite sequence must contain frames");
    FO_VERIFY_AND_THROW(sources.size() == frames.size() && sources.size() == offsets.size() && sources.size() == motions.size(), "Sprite sequence frame arrays differ in length");
    size_t frames_per_direction {numeric_cast<size_t>(framesPerDirection)};
    FO_VERIFY_AND_THROW(sources.size() % frames_per_direction == 0, "Sprite sequence direction is incomplete");

    int32_t directions {numeric_cast<int32_t>(sources.size() / frames_per_direction)};
    FO_VERIFY_AND_THROW(directions == 1 || directions == GameSettings::MAP_DIR_COUNT, "Sprite sequence direction count is unsupported", directions);
    FO_VERIFY_AND_THROW(duration >= timespan::zero, "Sprite sequence duration must be nonnegative");

    vector<shared_ptr<Sprite>> frame_owners {};
    frame_owners.reserve(sources.size());

    for (size_t i {0}; i < sources.size(); i++) {
        mdir dir {hdir {numeric_cast<int32_t>(i / frames_per_direction)}};
        auto source {RequireAnimationFrame(client, sources[i], frames[i], dir)};

        auto atlas {source.dyn_cast<const AtlasSprite>()};
        FO_VERIFY_AND_THROW(atlas, "Sprite sequence frame must be an atlas sprite");

        frame_owners.emplace_back(atlas->shared_from_this().cast_no_const());
    }

    auto sequence {safe_alloc::make_shared<SpriteSheet>(&client->SprMngr, framesPerDirection, duration, directions)};

    for (size_t i {0}; i < sources.size(); i++) {
        mdir dir {hdir {numeric_cast<int32_t>(i / frames_per_direction)}};
        auto direction {sequence->GetDirection(dir)};
        FO_VERIFY_AND_THROW(direction, "Missing sprite sequence direction");

        direction->SetFrame(numeric_cast<int32_t>(i % frames_per_direction), std::move(frame_owners[i]), offsets[i], motions[i]);
    }

    return client->AnimAdd(std::move(sequence));
}

// Releases a client-local sprite handle; named resources enter the atlas-specific reuse cache, constructed sequences are released, and unknown handles are ignored
///@ ExportMethod
FO_SCRIPT_API void Client_Game_FreeSprite(ptr<ClientEngine> client, uint32_t sprId)
{
    client->AnimFree(sprId);
}

// Returns the current sprite size for a client-local handle, or a zero size when the handle is unknown
///@ ExportMethod
FO_SCRIPT_API isize32 Client_Game_GetSpriteSize(ptr<ClientEngine> client, uint32_t sprId)
{
    auto sprite {client->AnimGetSpr(sprId)};

    if (!sprite) {
        return {};
    }

    return sprite->GetSize();
}

// Hit-tests a client position against the current sprite frame and returns false when the handle is unknown
///@ ExportMethod
FO_SCRIPT_API bool Client_Game_IsSpriteHit(ptr<ClientEngine> client, uint32_t sprId, ipos32 pos)
{
    auto sprite {client->AnimGetSpr(sprId)};

    if (!sprite) {
        return false;
    }

    return client->SprMngr.SpriteHitTest(sprite, pos);
}

// Stops animation for a client-local sprite handle; unknown handles are ignored
///@ ExportMethod
FO_SCRIPT_API void Client_Game_StopSprite(ptr<ClientEngine> client, uint32_t sprId)
{
    auto sprite {client->AnimGetSpr(sprId)};

    if (!sprite) {
        return;
    }

    sprite->Stop();
}

// Sets the normalized playback phase of a client-local sprite; unknown handles are ignored
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetSpritePhase(ptr<ClientEngine> client, uint32_t sprId, float32_t normalizedPhase)
{
    auto sprite {client->AnimGetSpr(sprId)};

    if (!sprite) {
        return;
    }

    sprite->SetPhase(normalizedPhase);
}

// Changes the scale of a loaded particle sprite and returns false for an unknown handle or non-particle sprite
///@ ExportMethod
FO_SCRIPT_API bool Client_Game_SetParticleScale(ptr<ClientEngine> client, uint32_t sprId, float32_t scale)
{
    auto sprite {client->AnimGetSpr(sprId)};

    if (!sprite) {
        return false;
    }

    auto particle_sprite {sprite.dyn_cast<ParticleSprite>()};

    if (!particle_sprite) {
        return false;
    }

    particle_sprite->GetParticle()->SetScale(scale);
    return true;
}

// Sets the wind that drifts particles already left in the world by effects listed in Render.ParticleWindResponses, in map world units per second: +X screen right, +Y up, +Z toward the camera; throws for a non-finite component
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetParticleWind(ptr<ClientEngine> client, float32_t x, float32_t y, float32_t z)
{
    vec3 wind {x, y, z};
    auto particle_factory {client->ResMngr.GetSpriteFactory(typeid(ParticleSpriteFactory)).dyn_cast<ParticleSpriteFactory>()};
    FO_VERIFY_AND_THROW(particle_factory, "Missing particle sprite factory");

    particle_factory->GetParticleMngr()->SetWind(wind);

#if FO_ENABLE_3D
    auto model_factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    FO_VERIFY_AND_THROW(model_factory, "Missing model sprite factory");

    model_factory->GetModelMngr()->GetParticleMngr()->SetWind(wind);
#endif
}

// Starts the named animation on a client-local sprite with the requested looping and reverse flags; unknown handles are ignored
///@ ExportMethod
FO_SCRIPT_API void Client_Game_PlaySprite(ptr<ClientEngine> client, uint32_t sprId, hstring animName, bool looped, bool reversed)
{
    auto sprite {client->AnimGetSpr(sprId)};

    if (!sprite) {
        return;
    }

    sprite->Play(animName, looped, reversed);
}

// Starts a loaded particle sprite with a deterministic seed and returns false for an unknown handle, non-particle sprite, or rejected playback
///@ ExportMethod
FO_SCRIPT_API bool Client_Game_PlayParticleWithSeed(ptr<ClientEngine> client, uint32_t sprId, int32_t seed)
{
    auto sprite {client->AnimGetSpr(sprId)};

    if (!sprite) {
        return false;
    }

    auto particle_sprite {sprite.dyn_cast<ParticleSprite>()};

    if (!particle_sprite) {
        return false;
    }

    return particle_sprite->PlayWithSeed(seed);
}

// Advances a loaded particle sprite through its prewarm phase and returns false for an unknown handle or non-particle sprite
///@ ExportMethod
FO_SCRIPT_API bool Client_Game_PrewarmParticle(ptr<ClientEngine> client, uint32_t sprId)
{
    auto sprite {client->AnimGetSpr(sprId)};

    if (!sprite) {
        return false;
    }

    auto particle_sprite {sprite.dyn_cast<ParticleSprite>()};

    if (!particle_sprite) {
        return false;
    }

    particle_sprite->Prewarm();
    return true;
}

// Measures formatted text inside the supplied size, writing its resulting extent and line count, and throws when the selected font cannot be evaluated
///@ ExportMethod
FO_SCRIPT_API void Client_Game_GetTextInfo(ptr<ClientEngine> client, string_view text, isize32 size, TextFormat format, isize32& resultSize, int32_t& resultLines)
{
    if (!client->FontMngr.GetTextInfo(size, text, format, resultSize, resultLines)) {
        throw ScriptException("Can't evaluate text information", format.Font);
    }
}

// Returns how many complete lines of the selected font fit within a positive-size rectangle, or zero for nonpositive dimensions
///@ ExportMethod
FO_SCRIPT_API int32_t Client_Game_GetTextLines(ptr<ClientEngine> client, isize32 size, FontType font)
{
    return client->FontMngr.GetLinesCount(size, "", font);
}

// During RenderIface, draws a loaded sprite at an integer position; offs applies bottom-center anchoring plus the sprite offset, and an empty color uses neutral tint
///@ ExportMethod
FO_SCRIPT_API void Client_Game_DrawSprite(ptr<ClientEngine> client, uint32_t sprId, ipos32 pos, ucolor color = ucolor {}, bool offs = false)
{
    if (!client->CanDrawInScripts) {
        throw ScriptException("You can use this function only in RenderIface event");
    }

    auto sprite {client->AnimGetSpr(sprId)};

    if (!sprite) {
        return;
    }

    int32_t x {pos.x};
    int32_t y {pos.y};

    if (offs) {
        x = checked_add(x, checked_add(checked_sub(0, sprite->GetSize().width) / 2, sprite->GetOffset().x));
        y = checked_add(y, checked_add(checked_sub(0, sprite->GetSize().height), sprite->GetOffset().y));
    }

    client->SprMngr.DrawSprite(sprite, {x, y}, color != ucolor::clear ? color : Color::Neutral);
}

// During RenderIface, draws a loaded sprite at a floating-point position using its intrinsic size; an empty color uses neutral tint
///@ ExportMethod
FO_SCRIPT_API void Client_Game_DrawSprite(ptr<ClientEngine> client, uint32_t sprId, fpos32 pos, ucolor color)
{
    if (!client->CanDrawInScripts) {
        throw ScriptException("You can use this function only in RenderIface event");
    }

    auto sprite {client->AnimGetSpr(sprId)};

    if (!sprite) {
        return;
    }

    client->SprMngr.DrawSpriteSizeExt(sprite, pos, fsize32(sprite->GetSize()), false, false, true, color != ucolor::clear ? color : Color::Neutral);
}

// During RenderIface, draws a loaded sprite at a floating-point position scaled to the supplied size; an empty color uses neutral tint
///@ ExportMethod
FO_SCRIPT_API void Client_Game_DrawSprite(ptr<ClientEngine> client, uint32_t sprId, fpos32 pos, fsize32 size, ucolor color)
{
    if (!client->CanDrawInScripts) {
        throw ScriptException("You can use this function only in RenderIface event");
    }

    auto sprite {client->AnimGetSpr(sprId)};

    if (!sprite) {
        return;
    }

    client->SprMngr.DrawSpriteSizeExt(sprite, pos, size, false, false, true, color != ucolor::clear ? color : Color::Neutral);
}

// During RenderIface, draws a loaded sprite into an integer rectangle with optional fitting and sprite-offset application; an empty color uses neutral tint
///@ ExportMethod
FO_SCRIPT_API void Client_Game_DrawSprite(ptr<ClientEngine> client, uint32_t sprId, ipos32 pos, isize32 size, ucolor color = ucolor {}, bool fit = true, bool offs = false)
{
    if (!client->CanDrawInScripts) {
        throw ScriptException("You can use this function only in RenderIface event");
    }

    auto sprite {client->AnimGetSpr(sprId)};

    if (!sprite) {
        return;
    }

    ipos32 offset {offs ? sprite->GetOffset() : ipos32 {}};
    fpos32 draw_pos {numeric_cast<float32_t>(checked_add(pos.x, offset.x)), numeric_cast<float32_t>(checked_add(pos.y, offset.y))};
    client->SprMngr.DrawSpriteSizeExt(sprite, draw_pos, fsize32(size), fit, true, true, color != ucolor::clear ? color : Color::Neutral);
}

// During RenderIface, tiles a loaded sprite over the supplied rectangle using sprSize as the tile dimensions; an empty color uses neutral tint
///@ ExportMethod
FO_SCRIPT_API void Client_Game_DrawSpritePattern(ptr<ClientEngine> client, uint32_t sprId, ipos32 pos, isize32 size, isize32 sprSize, ucolor color)
{
    if (!client->CanDrawInScripts) {
        throw ScriptException("You can use this function only in RenderIface event");
    }

    auto sprite {client->AnimGetSpr(sprId)};

    if (!sprite) {
        return;
    }

    client->SprMngr.DrawSpritePattern(sprite, pos, size, sprSize, color != ucolor::clear ? color : Color::Neutral);
}

// During RenderIface, draws a UV region of a loaded sprite into the supplied rectangle and returns the renderer result, or false for an unknown handle
///@ ExportMethod
FO_SCRIPT_API bool Client_Game_DrawSpriteRegion(ptr<ClientEngine> client, uint32_t sprId, fpos32 uv0, fpos32 uv1, ipos32 pos, isize32 size, ucolor color = ucolor {})
{
    if (!client->CanDrawInScripts) {
        throw ScriptException("You can use this function only in RenderIface event");
    }

    auto sprite {client->AnimGetSpr(sprId)};

    if (!sprite) {
        return false;
    }

    return client->SprMngr.DrawSpriteRegion(sprite, uv0, uv1, fpos32(pos), fsize32(size), color != ucolor::clear ? color : Color::Neutral);
}

// During RenderIface, draws nonempty formatted text in the supplied rectangle; negative dimensions extend left or up, and an empty color uses text white
///@ ExportMethod
FO_SCRIPT_API void Client_Game_DrawText(ptr<ClientEngine> client, string_view text, ipos32 pos, isize32 size, ucolor color, TextFormat format)
{
    if (!client->CanDrawInScripts) {
        throw ScriptException("You can use this function only in RenderIface event");
    }
    if (text.empty()) {
        return;
    }

    int32_t x {pos.x};
    int32_t y {pos.y};
    int32_t width {size.width};
    int32_t height {size.height};

    if (width < 0) {
        width = checked_sub(0, width);
        x = checked_sub(x, width);
    }
    if (height < 0) {
        height = checked_sub(0, height);
        y = checked_sub(y, height);
    }

    client->FontMngr.DrawText(irect32 {x, y, width, height}, text, color != ucolor::clear ? color : Color::TextWhite, format);
}

// During RenderIface, draws primitive points decoded from complete x, y, packed-color triplets; empty data is ignored and trailing incomplete values are dropped
///@ ExportMethod
FO_SCRIPT_API void Client_Game_DrawPrimitive(ptr<ClientEngine> client, RenderPrimitiveType primitiveType, readonly_vector<int32_t> data)
{
    if (!client->CanDrawInScripts) {
        throw ScriptException("You can use this function only in RenderIface event");
    }
    if (data.empty()) {
        return;
    }

    vector<PrimitivePoint> points {};
    auto size {data.size() / 3};
    points.reserve(size);

    for (size_t i {0}; i < size; i++) {
        points.emplace_back(ipos32 {data[i * 3], data[i * 3 + 1]}, ucolor {std::bit_cast<uint32_t>(data[i * 3 + 2])});
    }

    client->SprMngr.DrawPoints(points, primitiveType);
}

// Draws the resolved current 2D critter frame into the supplied bounds, forwarding scratch and center scaling modes; unresolved animation tuples are ignored
///@ ExportMethod
FO_SCRIPT_API void Client_Game_DrawCritter2d(ptr<ClientEngine> client, hstring modelName, CritterStateAnim stateAnim, CritterActionAnim actionAnim, mdir dir, int32_t l, int32_t t, int32_t r, int32_t b, bool scratch, bool center, ucolor color)
{
    auto frames {client->CritterFrames.GetCritterAnimFrames(modelName, stateAnim, actionAnim, dir)};

    if (frames) {
        isize32 size {checked_sub(r, l), checked_sub(b, t)};
        client->SprMngr.DrawSpriteSize(frames->GetCurrentSprite(), {l, t}, size, scratch, center, color != ucolor::clear ? color : Color::Neutral);
    }
}

struct CritterPreviewRider
{
    hstring Seat {};
    hstring Model {};
    CritterStateAnim State {};
    CritterActionAnim Action {};
    const_span<int32_t> Layers {};
};

static void DrawCritter3dPreview(ptr<ClientEngine> client, uint32_t instance, hstring model_name, CritterStateAnim state_anim, CritterActionAnim action_anim, const_span<int32_t> layers, const_span<float32_t> position, ucolor color, const CritterPreviewRider& rider)
{
#if FO_ENABLE_3D
    size_t instance_index {numeric_cast<size_t>(instance)};

    // Layout: xy, rotation xyz, scale xyz, speed, scissor ltrb
    if (instance_index >= client->DrawCritterModel.size()) {
        client->DrawCritterModel.resize(instance_index + 1);
        client->DrawCritterModelCrType.resize(instance_index + 1);
        client->DrawCritterModelFailedToLoad.resize(instance_index + 1);
    }

    if (client->DrawCritterModelFailedToLoad[instance_index] && client->DrawCritterModelCrType[instance_index] == model_name) {
        return;
    }

    auto& model_spr {client->DrawCritterModel[instance_index]};

    if (!model_spr || client->DrawCritterModelCrType[instance_index] != model_name) {
        model_spr = client->ResMngr.LoadSprite(model_name, AtlasType::IfaceSprites).dyn_cast<ModelSprite>();

        client->DrawCritterModelCrType[instance_index] = model_name;
        client->DrawCritterModelFailedToLoad[instance_index] = false;

        if (!model_spr) {
            client->DrawCritterModelFailedToLoad[instance_index] = true;
            return;
        }

        auto model {model_spr->GetModel()};

        model->EnableShadow(false);
        model->StartMeshGeneration();
    }

    size_t count {position.size()};
    float32_t x {count > 0 ? position[0] : 0.0f};
    float32_t y {count > 1 ? position[1] : 0.0f};
    float32_t rx {count > 2 ? position[2] : 0.0f};
    float32_t ry {count > 3 ? position[3] : 0.0f};
    float32_t rz {count > 4 ? position[4] : 0.0f};
    float32_t sx {count > 5 ? position[5] : 1.0f};
    float32_t sy {count > 6 ? position[6] : 1.0f};
    float32_t sz {count > 7 ? position[7] : 1.0f};
    float32_t speed {count > 8 ? position[8] : 1.0f};
    float32_t ntime {count > 9 ? position[9] : 0.0f};
    float32_t stl {count > 10 ? position[10] : 0.0f};
    float32_t stt {count > 11 ? position[11] : 0.0f};
    float32_t str {count > 12 ? position[12] : 0.0f};
    float32_t stb {count > 13 ? position[13] : 0.0f};

    if (count > 13) {
        client->SprMngr.PushScissor({iround<int32_t>(stl), iround<int32_t>(stt), iround<int32_t>(str) - iround<int32_t>(stl), iround<int32_t>(stb) - iround<int32_t>(stt)});
    }

    auto scissor_guard {scope_fail([&]() noexcept {
        if (count > 13) {
            client->SprMngr.PopScissor();
        }
    })};

    memory::fill(client->DrawCritterModelLayers, 0, sizeof(client->DrawCritterModelLayers));

    for (size_t i {0}, j {layers.size()}; i < j && i < MODEL_LAYERS_COUNT; i++) {
        client->DrawCritterModelLayers[i] = layers[i];
    }

    auto model {model_spr->GetModel()};

    model->SetLookDir(mdir());
    model->SetMoveDir(mdir(), false);
    model->SetRotation(rx * DEG_TO_RAD_FLOAT, ry * DEG_TO_RAD_FLOAT, rz * DEG_TO_RAD_FLOAT);
    model->SetScale(sx, sy, sz);
    model->SetSpeed(speed);
    model->PlayAnim(state_anim, action_anim, client->DrawCritterModelLayers, ntime, ModelAnimFlags::NoSmooth);

    if (auto mounted {model->SetPreviewRider(rider.Model, rider.Seat)}) {
        int32_t rider_layers[MODEL_LAYERS_COUNT] {};

        for (size_t i {0}; i < rider.Layers.size() && i < MODEL_LAYERS_COUNT; i++) {
            rider_layers[i] = rider.Layers[i];
        }

        mounted->SetSpeed(speed);
        mounted->PlayAnim(rider.State, rider.Action, rider_layers, ntime, ModelAnimFlags::NoSmooth);
    }

    if (count > 13) {
        int32_t max_height {iround<int32_t>(stb - stt) * 4 / 3};
        model_spr->SetSize({iround<int32_t>(str - stl), max_height});
    }

    model_spr->DrawToAtlas();

    int32_t result_x {iround<int32_t>(x) - model_spr->GetSize().width / 2 + model_spr->GetOffset().x};
    int32_t result_y {iround<int32_t>(y) - model_spr->GetSize().height + model_spr->GetOffset().y};

    client->SprMngr.DrawSprite(model_spr, {result_x, result_y}, color != ucolor::clear ? color : Color::Neutral);

    if (count > 13) {
        client->SprMngr.PopScissor();
    }

#else
    ignore_unused(client);
    ignore_unused(instance);
    ignore_unused(model_name);
    ignore_unused(state_anim);
    ignore_unused(action_anim);
    ignore_unused(layers);
    ignore_unused(position);
    ignore_unused(color);
    ignore_unused(rider);

    throw NotEnabled3DException("3D submodule not enabled");
#endif
}

// Draws a cached 3D critter instance using layers and optional position values x, y, rotations, scales, speed, normalized time, and scissor bounds; throws without 3D support
///@ ExportMethod
FO_SCRIPT_API void Client_Game_DrawCritter3d(ptr<ClientEngine> client, uint32_t instance, hstring modelName, CritterStateAnim stateAnim, CritterActionAnim actionAnim, readonly_vector<int32_t> layers, readonly_vector<float32_t> position, ucolor color)
{
    DrawCritter3dPreview(client, instance, modelName, stateAnim, actionAnim, layers, position, color, {});
}

///@ ApiContract script.method.client.Game.DrawMountedCritter3d experimental Since=2026.1.246-dev
// Draws a cached 3D preview with an independently posed rider on a declared seat. Uses the same placement and bounds as DrawCritter3d
///@ ExportMethod
FO_SCRIPT_API void Client_Game_DrawMountedCritter3d(ptr<ClientEngine> client, uint32_t instance, hstring modelName, CritterStateAnim stateAnim, CritterActionAnim actionAnim, readonly_vector<int32_t> layers, readonly_vector<float32_t> position, ucolor color, hstring seatBone, hstring riderModelName, CritterStateAnim riderStateAnim, CritterActionAnim riderActionAnim, readonly_vector<int32_t> riderLayers)
{
    if (!seatBone || !riderModelName) {
        throw GenericException("A mounted preview requires a seat and a rider model", seatBone, riderModelName);
    }

    CritterPreviewRider rider {seatBone, riderModelName, riderStateAnim, riderActionAnim, riderLayers};
    DrawCritter3dPreview(client, instance, modelName, stateAnim, actionAnim, layers, position, color, rider);
}

// Returns positive draw and view bounds for a previously loaded 3D critter instance, false when unavailable, and throws without 3D support
///@ ExportMethod
FO_SCRIPT_API bool Client_Game_GetDrawCritter3dBounds(ptr<ClientEngine> client, uint32_t instance, irect32& drawRect, irect32& viewRect)
{
#if FO_ENABLE_3D
    size_t instance_index {numeric_cast<size_t>(instance)};

    if (instance_index >= client->DrawCritterModel.size()) {
        return false;
    }

    shared_ptr<ModelSprite> model_spr {client->DrawCritterModel[instance_index]};

    if (!model_spr) {
        return false;
    }

    irect32 draw_rect {model_spr->GetModel()->GetDrawRect()};
    irect32 view_rect {model_spr->GetModel()->GetViewRect()};

    if (draw_rect.width <= 0 || draw_rect.height <= 0 || view_rect.width <= 0 || view_rect.height <= 0) {
        return false;
    }

    drawRect = draw_rect;
    viewRect = view_rect;
    return true;

#else
    ignore_unused(client);
    ignore_unused(instance);
    ignore_unused(drawRect);
    ignore_unused(viewRect);

    throw NotEnabled3DException("3D submodule not enabled");
#endif
}

// Pushes a drawing scissor rectangle onto the client renderer stack
///@ ExportMethod
FO_SCRIPT_API void Client_Game_PushDrawScissor(ptr<ClientEngine> client, ipos32 pos, isize32 size)
{
    client->SprMngr.PushScissor(irect32 {pos, size});
}

// Pops the top drawing scissor rectangle from the client renderer stack
///@ ExportMethod
FO_SCRIPT_API void Client_Game_PopDrawScissor(ptr<ClientEngine> client)
{
    client->SprMngr.PopScissor();
}

static auto TakeActiveOffscreenSurface(ptr<ClientEngine> client) -> ptr<RenderTarget>
{
    if (!client->CanDrawInScripts) {
        throw ScriptException("You can use this function only in RenderIface event");
    }
    if (client->ActiveOffscreenSurfaces.empty()) {
        throw ScriptException("No active offscreen surfaces");
    }

    auto rt {client->ActiveOffscreenSurfaces.back()};

    client->SprMngr.GetRtMngr().PopRenderTarget();

    client->ActiveOffscreenSurfaces.pop_back();
    client->OffscreenSurfaces.emplace_back(rt);

    return rt;
}

// During RenderIface, pushes a pooled screen-sized offscreen render target, clearing it when forced, dirty, or resized; presentations must consume active surfaces in stack order
///@ ExportMethod
FO_SCRIPT_API void Client_Game_ActivateOffscreenSurface(ptr<ClientEngine> client, bool forceClear)
{
    if (!client->CanDrawInScripts) {
        throw ScriptException("You can use this function only in RenderIface event");
    }

    isize32 surface_size {client->SprMngr.GetScreenSize()};
    float32_t pixel_scale {client->SprMngr.GetScenePixelScale()};

    if (client->OffscreenSurfaces.empty()) {
        auto rt {client->SprMngr.GetRtMngr().CreateRenderTarget(false, surface_size, false, pixel_scale)};

        client->OffscreenSurfaces.emplace_back(rt);
    }

    auto rt {client->OffscreenSurfaces.back()};

    if (rt->GetSize() != surface_size || !is_float_equal(rt->GetPixelScale(), pixel_scale)) {
        client->SprMngr.GetRtMngr().ResizeRenderTarget(rt, surface_size, pixel_scale);
        forceClear = true;
    }

    client->SprMngr.GetRtMngr().PushRenderTarget(rt);

    client->OffscreenSurfaces.pop_back();
    client->ActiveOffscreenSurfaces.emplace_back(rt);

    auto it {std::ranges::find(client->DirtyOffscreenSurfaces, rt)};

    if (it != client->DirtyOffscreenSurfaces.end() || forceClear) {
        if (it != client->DirtyOffscreenSurfaces.end()) {
            client->DirtyOffscreenSurfaces.erase(it);
        }

        client->SprMngr.GetRtMngr().ClearCurrentRenderTarget(ucolor::clear);
    }

    if (std::ranges::find(client->PreDirtyOffscreenSurfaces, rt) == client->PreDirtyOffscreenSurfaces.end()) {
        client->PreDirtyOffscreenSurfaces.emplace_back(rt);
    }
}

// During RenderIface, consumes the active offscreen surface and draws it over the screen with the selected offscreen effect
///@ ExportMethod
FO_SCRIPT_API void Client_Game_PresentOffscreenSurface(ptr<ClientEngine> client, int32_t effectSubtype)
{
    auto rt {TakeActiveOffscreenSurface(client)};
    rt->SetCustomDrawEffect(client->GetOffscreenEffect(effectSubtype));

    client->SprMngr.DrawRenderTarget(rt, true);
}

// During RenderIface, consumes the active offscreen surface and draws the clamped same-position source and destination rectangle with the selected effect
///@ ExportMethod
FO_SCRIPT_API void Client_Game_PresentOffscreenSurface(ptr<ClientEngine> client, int32_t effectSubtype, ipos32 pos, isize32 size)
{
    int32_t l {std::clamp(pos.x, 0, client->SprMngr.GetScreenSize().width)};
    int32_t t {std::clamp(pos.y, 0, client->SprMngr.GetScreenSize().height)};
    int32_t r {std::clamp(checked_add(pos.x, size.width), 0, client->SprMngr.GetScreenSize().width)};
    int32_t b {std::clamp(checked_add(pos.y, size.height), 0, client->SprMngr.GetScreenSize().height)};
    frect32 from {l, t, r - l, b - t};
    irect32 to {l, t, r - l, b - t};

    auto rt {TakeActiveOffscreenSurface(client)};
    rt->SetCustomDrawEffect(client->GetOffscreenEffect(effectSubtype));

    client->SprMngr.DrawRenderTarget(rt, true, &from, &to);
}

// During RenderIface, sets the first four script values when supported, then consumes and draws the active offscreen surface in the clamped rectangle
///@ ExportMethod
FO_SCRIPT_API void Client_Game_PresentOffscreenSurface(ptr<ClientEngine> client, int32_t effectSubtype, ipos32 pos, isize32 size, float32_t scriptValue0, float32_t scriptValue1, float32_t scriptValue2, float32_t scriptValue3)
{
    int32_t l {std::clamp(pos.x, 0, client->SprMngr.GetScreenSize().width)};
    int32_t t {std::clamp(pos.y, 0, client->SprMngr.GetScreenSize().height)};
    int32_t r {std::clamp(checked_add(pos.x, size.width), 0, client->SprMngr.GetScreenSize().width)};
    int32_t b {std::clamp(checked_add(pos.y, size.height), 0, client->SprMngr.GetScreenSize().height)};
    frect32 from {l, t, r - l, b - t};
    irect32 to {l, t, r - l, b - t};

    auto rt {TakeActiveOffscreenSurface(client)};
    auto effect {client->GetOffscreenEffect(effectSubtype)};

    if (effect->IsNeedScriptValueBuf()) {
        auto script_value_buf {client->EffectMngr.GetOrCreateScriptValueBuf(effect)};

        script_value_buf->ScriptValue[0] = scriptValue0;
        script_value_buf->ScriptValue[1] = scriptValue1;
        script_value_buf->ScriptValue[2] = scriptValue2;
        script_value_buf->ScriptValue[3] = scriptValue3;
    }

    rt->SetCustomDrawEffect(effect);

    client->SprMngr.DrawRenderTarget(rt, true, &from, &to);
}

// During RenderIface, consumes the active offscreen surface and draws independently clamped source and destination rectangles with the selected effect
///@ ExportMethod
FO_SCRIPT_API void Client_Game_PresentOffscreenSurface(ptr<ClientEngine> client, int32_t effectSubtype, int32_t fromX, int32_t fromY, int32_t fromW, int32_t fromH, int32_t toX, int32_t toY, int32_t toW, int32_t toH)
{
    frect32 from {frect32(std::clamp(fromX, 0, client->SprMngr.GetScreenSize().width), //
        std::clamp(fromY, 0, client->SprMngr.GetScreenSize().height), //
        std::clamp(fromW, 0, std::max(checked_sub(client->SprMngr.GetScreenSize().width, fromX), 0)), //
        std::clamp(fromH, 0, std::max(checked_sub(client->SprMngr.GetScreenSize().height, fromY), 0)))};
    irect32 to {irect32(std::clamp(toX, 0, client->SprMngr.GetScreenSize().width), //
        std::clamp(toY, 0, client->SprMngr.GetScreenSize().height), //
        std::clamp(toW, 0, std::max(checked_sub(client->SprMngr.GetScreenSize().width, toX), 0)), //
        std::clamp(toH, 0, std::max(checked_sub(client->SprMngr.GetScreenSize().height, toY), 0)))};

    auto rt {TakeActiveOffscreenSurface(client)};
    rt->SetCustomDrawEffect(client->GetOffscreenEffect(effectSubtype));

    client->SprMngr.DrawRenderTarget(rt, true, &from, &to);
}

// Reads the last main render target, corrects backend vertical flipping, and writes a PNG to a required nonempty path
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SaveScreenshot(ptr<ClientEngine> client, string_view filePath)
{
    if (filePath.empty()) {
        throw ScriptException("Screenshot file path is empty");
    }

    isize32 size {};
    vector<ucolor> pixels {client->CaptureScreen(0, size)};

    string path {fs::make_writable_path(client->Settings->Common.UserWritablePath, strex(filePath).format_path())};
    string dir {strex(path).extract_dir().str()};

    if (!dir.empty()) {
        if (!fs::create_directories(dir)) {
            throw ScriptException("Can't create directory for screenshot", filePath);
        }
    }

    ImageWriter::WritePng(path, size, pixels);
}

// Returns the last complete frame as compact RGB PNG bytes, downscaled to maxSide when positive
///@ ExportMethod
FO_SCRIPT_API vector<uint8_t> Client_Game_CaptureScreenshot(ptr<ClientEngine> client, int32_t maxSide)
{
    if (maxSide < 0) {
        throw ScriptException("Negative screenshot side limit", maxSide);
    }
    if (client->CanDrawInScripts) {
        throw ScriptException("Screenshot can't be captured while the frame is being drawn");
    }

    isize32 size {};
    vector<ucolor> pixels {client->CaptureScreen(maxSide, size)};

    return ImageWriter::EncodeCompactPng(size, pixels);
}

// Creates parent directories and truncates the target file before writing the supplied text bytes; write and directory failures throw
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SaveText(ptr<ClientEngine> client, string_view filePath, string_view text)
{
    string path {fs::make_writable_path(client->Settings->Common.UserWritablePath, strex(filePath).format_path())};
    string dir {strex(path).extract_dir().str()};

    if (!dir.empty()) {
        if (!fs::create_directories(dir)) {
            throw ScriptException("Can't open file for writing", filePath);
        }
    }

    std::ofstream file {std::filesystem::path {fs::make_path(path)}, std::ios::binary | std::ios::trunc};

    if (!file) {
        throw ScriptException("Can't open file for writing", filePath);
    }

    if (!text.empty()) {
        file.write(text.data(), static_cast<std::streamsize>(text.size()));
    }

    if (!file) {
        throw ScriptException("Can't write file", filePath, text.length());
    }
}

// Stores the complete byte array under a client cache entry name
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetCacheData(ptr<ClientEngine> client, string_view name, readonly_vector<uint8_t> data)
{
    client->Cache.SetData(name, data);
}

// Stores a resized copy of the byte array under a client cache entry, truncating or zero-extending it to a required nonnegative dataSize
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetCacheData(ptr<ClientEngine> client, string_view name, readonly_vector<uint8_t> data, int32_t dataSize)
{
    if (dataSize < 0) {
        throw ScriptException("Negative data size", dataSize);
    }

    vector<uint8_t> data_copy {to_vector(data)};
    data_copy.resize(numeric_cast<size_t>(dataSize));
    client->Cache.SetData(name, data_copy);
}

// Returns the bytes stored under a client cache entry name, or an empty array when the entry cannot be read
///@ ExportMethod
FO_SCRIPT_API vector<uint8_t> Client_Game_GetCacheData(ptr<ClientEngine> client, string_view name)
{
    return client->Cache.GetData(name);
}

// Stores a string under a client cache entry name
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetCacheText(ptr<ClientEngine> client, string_view name, string_view str)
{
    client->Cache.SetString(name, str);
}

// Returns the string stored under a client cache entry name, or an empty string when the entry cannot be read
///@ ExportMethod
FO_SCRIPT_API string Client_Game_GetCacheText(ptr<ClientEngine> client, string_view name)
{
    return client->Cache.GetString(name);
}

// Returns whether the named client cache entry exists
///@ ExportMethod
FO_SCRIPT_API bool Client_Game_IsCacheEntry(ptr<ClientEngine> client, string_view name)
{
    return client->Cache.HasEntry(name);
}

// Removes the named client cache entry when present
///@ ExportMethod
FO_SCRIPT_API void Client_Game_RemoveCacheEntry(ptr<ClientEngine> client, string_view name)
{
    client->Cache.RemoveEntry(name);
}

// Replaces the cached user configuration with key/value lines serialized as `key = value`
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetUserConfig(ptr<ClientEngine> client, readonly_map<string, string> keyValues)
{
    string cfg_user {};

    for (const auto& [key, value] : keyValues) {
        cfg_user += strex("{} = {}\n", key, value);
    }

    client->Cache.SetString(LOCAL_CONFIG_NAME, cfg_user);
}

// Replaces the cached user configuration with consecutive key/value pairs serialized as `key = value`, ignoring an unmatched final element
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetUserConfig(ptr<ClientEngine> client, readonly_vector<string> keyValues)
{
    string cfg_user {};

    for (size_t i {0}; i + 1 < keyValues.size(); i += 2) {
        cfg_user += strex("{} = {}\n", keyValues[i], keyValues[i + 1]);
    }

    client->Cache.SetString(LOCAL_CONFIG_NAME, cfg_user);
}

// Moves the native input backend's mouse cursor to the supplied client position
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetMousePos(ptr<ClientEngine> client, ipos32 pos)
{
    client->SprMngr.SetMousePosition(pos);
}

// Forces the client's logical mouse position to the supplied value after each input poll without moving the native cursor
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetForcedMousePos(ptr<ClientEngine> client, ipos32 pos)
{
    client->ForcedMousePos = pos;
    client->HasForcedMousePos = true;
}

// Stops overriding the client's logical mouse position after input polling
///@ ExportMethod
FO_SCRIPT_API void Client_Game_ClearForcedMousePos(ptr<ClientEngine> client)
{
    client->HasForcedMousePos = false;
}

///@ ApiContract script.method.client.Game.SetMouseGrab experimental Since=2026.1.176-dev
// Keeps the mouse cursor confined to the focused client window until disabled; the client also grabs it while the map scrolls manually
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetMouseGrab(ptr<ClientEngine> client, bool enable)
{
    client->MouseGrabRequested = enable;
}

// Loads the named language pack and makes it current without changing the configured startup language
///@ ExportMethod
FO_SCRIPT_API void Client_Game_ChangeLanguage(ptr<ClientEngine> client, string_view langName)
{
    client->ChangeLanguage(langName);
}

// Requests a taskbar or window-manager attention flash only when the client window is unfocused
///@ ExportMethod
FO_SCRIPT_API void Client_Game_FlashUnfocusedWindow(ptr<ClientEngine> client)
{
    if (!client->SprMngr.IsWindowFocused()) {
        client->SprMngr.BlinkWindow();
    }
}

// Queues a client connection request for processing by the main loop
///@ ExportMethod
FO_SCRIPT_API void Client_Game_Connect(ptr<ClientEngine> client)
{
    client->Connect();
}

// Cancels any pending connection request and disconnects the active transport at the next frame boundary, outside script calls, where the session entities are destroyed and the disconnect event fires
///@ ExportMethod
FO_SCRIPT_API void Client_Game_Disconnect(ptr<ClientEngine> client)
{
    client->RequestDisconnect();
}

// Enables or disables the active input backend's on-screen keyboard
///@ ExportMethod
FO_SCRIPT_API void Client_Game_SetScreenKeyboard(ptr<ClientEngine> client, bool enabled)
{
    client->SprMngr.GetInput()->SetScreenKeyboardEnabled(enabled);
}

#if FO_HAVE_AGENT_CLIENT
static auto GetClientAgentHost(ptr<ClientEngine> client) -> ptr<AgentHost>
{
    auto host {client->GetAgentHost()};

    if (!host) {
        throw AgentInterfaceException("Agent host is not enabled in this application (Agent.Enabled) or is already released by client shutdown");
    }

    return host;
}
#endif

// Returns whether this application runs an agent host: the build compiled the agent interface into the role and Agent.Enabled is set
///@ ExportMethod GlobalGetter
FO_SCRIPT_API bool Client_Game_AgentAvailable(ptr<ClientEngine> client)
{
#if FO_HAVE_AGENT_CLIENT
    return !!client->GetAgentHost();
#else
    ignore_unused(client);
    return false;
#endif
}

// Registers a project tool; the handler runs on the client loop with the operation id and the validated arguments object as JSON text and must finish the operation with AgentCompleteOperation or AgentFailOperation, now or later
///@ ExportMethod
FO_SCRIPT_API void Client_Game_AgentRegisterTool(ptr<ClientEngine> client, string_view name, string_view descriptorJson, ScriptFunc<void, uint64_t, string> handler)
{
#if FO_HAVE_AGENT_CLIENT
    auto host {GetClientAgentHost(client)};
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
    ignore_unused(client, name, descriptorJson, handler);
    throw AgentInterfaceException("Agent interface is not compiled into the client role of this build");
#endif
}

// Declares a project resource readable through resources/read; its content comes from AgentPublishResource
///@ ExportMethod
FO_SCRIPT_API void Client_Game_AgentRegisterResource(ptr<ClientEngine> client, string_view uri, string_view descriptorJson)
{
#if FO_HAVE_AGENT_CLIENT
    GetClientAgentHost(client)->RegisterResource(ParseAgentResourceDesc(uri, descriptorJson));
#else
    ignore_unused(client, uri, descriptorJson);
    throw AgentInterfaceException("Agent interface is not compiled into the client role of this build");
#endif
}

// Replaces the content of a registered resource with a complete JSON document
///@ ExportMethod
FO_SCRIPT_API void Client_Game_AgentPublishResource(ptr<ClientEngine> client, string_view uri, string_view json)
{
#if FO_HAVE_AGENT_CLIENT
    GetClientAgentHost(client)->PublishResource(uri, json);
#else
    ignore_unused(client, uri, json);
    throw AgentInterfaceException("Agent interface is not compiled into the client role of this build");
#endif
}

// Appends one event with a project topic and JSON data to the bounded event history
///@ ExportMethod
FO_SCRIPT_API void Client_Game_AgentPushEvent(ptr<ClientEngine> client, string_view topic, string_view dataJson)
{
#if FO_HAVE_AGENT_CLIENT
    GetClientAgentHost(client)->PushEvent(topic, dataJson);
#else
    ignore_unused(client, topic, dataJson);
    throw AgentInterfaceException("Agent interface is not compiled into the client role of this build");
#endif
}

// Reports the progress of a running operation as a fraction from 0 to 1 with a short message
///@ ExportMethod
FO_SCRIPT_API void Client_Game_AgentReportProgress(ptr<ClientEngine> client, uint64_t operationId, float32_t progress, string_view message)
{
#if FO_HAVE_AGENT_CLIENT
    GetClientAgentHost(client)->ReportProgress(operationId, progress, message);
#else
    ignore_unused(client, operationId, progress, message);
    throw AgentInterfaceException("Agent interface is not compiled into the client role of this build");
#endif
}

// Completes a running operation successfully with any JSON value as its result; empty text means null
///@ ExportMethod
FO_SCRIPT_API void Client_Game_AgentCompleteOperation(ptr<ClientEngine> client, uint64_t operationId, string_view resultJson)
{
#if FO_HAVE_AGENT_CLIENT
    GetClientAgentHost(client)->CompleteOperation(operationId, AgentToolResult {.Success = true, .ResultJson = string {resultJson}, .Error = {}});
#else
    ignore_unused(client, operationId, resultJson);
    throw AgentInterfaceException("Agent interface is not compiled into the client role of this build");
#endif
}

// Fails a running operation with an error message for the agent
///@ ExportMethod
FO_SCRIPT_API void Client_Game_AgentFailOperation(ptr<ClientEngine> client, uint64_t operationId, string_view error)
{
#if FO_HAVE_AGENT_CLIENT
    GetClientAgentHost(client)->CompleteOperation(operationId, AgentToolResult {.Success = false, .ResultJson = {}, .Error = string {error}});
#else
    ignore_unused(client, operationId, error);
    throw AgentInterfaceException("Agent interface is not compiled into the client role of this build");
#endif
}

// Ends a running operation the agent asked to cancel as cancelled with a short message; an operation without such a request throws
///@ ExportMethod
FO_SCRIPT_API void Client_Game_AgentCancelOperation(ptr<ClientEngine> client, uint64_t operationId, string_view message)
{
#if FO_HAVE_AGENT_CLIENT
    GetClientAgentHost(client)->CancelOperation(operationId, message);
#else
    ignore_unused(client, operationId, message);
    throw AgentInterfaceException("Agent interface is not compiled into the client role of this build");
#endif
}

// Returns whether the agent asked to cancel a running operation; the tool decides how and when it stops
///@ ExportMethod
FO_SCRIPT_API bool Client_Game_AgentIsCancelRequested(ptr<ClientEngine> client, uint64_t operationId)
{
#if FO_HAVE_AGENT_CLIENT
    return GetClientAgentHost(client)->IsCancelRequested(operationId);
#else
    ignore_unused(client, operationId);
    throw AgentInterfaceException("Agent interface is not compiled into the client role of this build");
#endif
}

// Returns the call of an operation as a JSON object: operationId, tool, arguments, actor, reason, token and dryRun
///@ ExportMethod
FO_SCRIPT_API string Client_Game_AgentGetCallInfo(ptr<ClientEngine> client, uint64_t operationId)
{
#if FO_HAVE_AGENT_CLIENT
    return GetClientAgentHost(client)->GetCallInfoJson(operationId);
#else
    ignore_unused(client, operationId);
    throw AgentInterfaceException("Agent interface is not compiled into the client role of this build");
#endif
}

// Marks the application ready or not ready for agent work with a short detail; reported by app.status and app.lifecycle events
///@ ExportMethod
FO_SCRIPT_API void Client_Game_AgentSetReady(ptr<ClientEngine> client, bool ready, string_view detail)
{
#if FO_HAVE_AGENT_CLIENT
    GetClientAgentHost(client)->SetReady(ready, detail);
#else
    ignore_unused(client, ready, detail);
    throw AgentInterfaceException("Agent interface is not compiled into the client role of this build");
#endif
}

// Returns the host status object served by app.status as JSON text
///@ ExportMethod
FO_SCRIPT_API string Client_Game_AgentGetStatus(ptr<ClientEngine> client)
{
#if FO_HAVE_AGENT_CLIENT
    return GetClientAgentHost(client)->GetStatusJson();
#else
    ignore_unused(client);
    throw AgentInterfaceException("Agent interface is not compiled into the client role of this build");
#endif
}

FO_END_NAMESPACE
