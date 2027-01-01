// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "ScriptSystem.h"
#include "Server.h"

FO_BEGIN_NAMESPACE

// Return this player's connection host
///@ ExportMethod
FO_SCRIPT_API string Server_Player_GetHost(ptr<Player> self)
{
    return string(self->GetConnection()->GetHost());
}

// Return this player's connection port
///@ ExportMethod
FO_SCRIPT_API int32_t Server_Player_GetPort(ptr<Player> self)
{
    return numeric_cast<int32_t>(self->GetConnection()->GetPort());
}

// Request graceful disconnection of this player's connection
///@ ExportMethod
FO_SCRIPT_API void Server_Player_Disconnect(ptr<Player> self)
{
    self->GetConnection()->GracefulDisconnect();
}

// Force-close this player's connection with the script request reason
///@ ExportMethod
FO_SCRIPT_API void Server_Player_HardDisconnect(ptr<Player> self)
{
    self->GetConnection()->HardDisconnect(DisconnectReason::ScriptRequest);
}

// Return the reason this player's connection was closed
///@ ExportMethod
FO_SCRIPT_API DisconnectReason Server_Player_GetDisconnectReason(ptr<Player> self)
{
    return self->GetConnection()->GetDisconnectReason();
}

// Set the player name after rejecting empty, untrimmed or invalid UTF-8 input; a player with a database record stores it there
///@ ExportMethod
FO_SCRIPT_API void Server_Player_SetName(ptr<Player> self, string_view name)
{
    if (name.empty()) {
        throw ScriptException("Player name arg is empty");
    }
    if (strvex(name).trim() != name) {
        throw ScriptException("Wrong player name (trimmed space)");
    }
    if (!strvex(name).is_valid_utf8()) {
        throw ScriptException("Wrong player name encoding");
    }

    self->SetName(name);
}

// Switch the player to the specified critter, or detach control when the argument is null
///@ ExportMethod
FO_SCRIPT_API void Server_Player_SwitchCritter(ptr<Player> self, FO_LTA_REQUIRES_COVER nptr<Critter> cr)
{
    ValidateEntityAccess(cr);

    self->GetEngine()->SwitchPlayerCritter(self, cr);
}

// Return the critter controlled by this player, or null when none is controlled
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Critter> Server_Player_GetControlledCritter(ptr<Player> self)
{
    auto controlled_cr {self->GetControlledCritter()};
    return controlled_cr;
}

// Send movement state for a critter on the player's current map
///@ ExportMethod
FO_SCRIPT_API void Server_Player_RefreshCritterMoving(ptr<Player> self, FO_LTA_REQUIRES_COVER ptr<Critter> cr)
{
    ValidateEntityAccess(cr);

    if (cr->GetMapId() == ident_t {}) {
        throw ScriptException("Critter is not on map");
    }

    ident_t player_map_id {};

    if (auto controlled_cr {self->GetControlledCritter()}) {
        player_map_id = controlled_cr->GetMapId();
    }
    else if (auto view_map {self->GetViewMap()}; view_map) {
        player_map_id = view_map->MapId;
    }

    if (player_map_id != cr->GetMapId()) {
        throw ScriptException("Critter is not on player's current map");
    }

    self->Send_Moving(cr);
}

// Return the map this player currently spectates
///@ ExportMethod PassOwnership
FO_SCRIPT_API nptr<Map> Server_Player_GetViewMapTarget(ptr<Player> self)
{
    auto map {self->GetViewMapTarget().try_hold_ref()};

    return map ? map.take_not_null().release_ownership() : nullptr;
}

// Load the map for a player without a controlled critter and open a full map view
///@ ExportMethod
FO_SCRIPT_API void Server_Player_ViewMap(ptr<Player> self, FO_LTA_REQUIRES_COVER ptr<Map> map, mpos hex)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot view a map for a player that is being destroyed", self->GetId());
    }
    if (self->GetControlledCritter()) {
        throw ScriptException("Player controls critter");
    }

    ValidateEntityAccess(map);

    if (!map->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hexes args");
    }

    auto loc {map->GetLocation()};
    FO_VERIFY_AND_THROW(loc, "Missing location instance");
    ValidateEntityAccess(loc);

    self->SetViewMap(map, hex);
    self->Send_LoadMap(map);
    self->GetEngine()->MapMngr.ViewMap(self, map);
    self->Send_ViewMap();
    self->Send_PlaceToGameComplete();
}

// Open a bounded view of the map after validating the player, hex and positive int16_t radius
///@ ExportMethod
FO_SCRIPT_API void Server_Player_ViewMapArea(ptr<Player> self, FO_LTA_REQUIRES_COVER ptr<Map> map, mpos hex, int32_t radius, FO_LTA_REQUIRES_COVER nptr<ServerEntity> context)
{
    ValidateEntityAccess(map);

    if (self->IsDestroying() || !map->GetSize().is_valid_pos(hex) || radius <= 0 || radius > std::numeric_limits<int16_t>::max()) {
        throw ScriptException("Invalid bounded map view", self->GetId(), hex, radius);
    }

    auto loc {map->GetLocation()};
    FO_VERIFY_AND_THROW(loc, "Missing location instance");
    ValidateEntityAccess(loc);
    self->SetViewMap(map, hex, radius, context);
    self->Send_LoadMap(map);
    self->GetEngine()->MapMngr.ViewMap(self, map);
    self->Send_ViewMap();
    self->Send_PlaceToGameComplete();
}

///@ ApiContract script.method.server.Player.RefreshViewMapVisibility experimental Since=2026.1.83-dev
// Recomputes visible subjects for the retained view context without reloading the map
///@ ExportMethod
FO_SCRIPT_API void Server_Player_RefreshViewMapVisibility(ptr<Player> self, FO_LTA_REQUIRES_COVER ptr<Map> map)
{
    ValidateEntityAccess(map);

    if (map->IsDestroying()) {
        throw ScriptException("Cannot refresh the view of a map that is being destroyed", self->GetId(), map->GetId());
    }

    self->RefreshViewMapVisibility(map);
}

// Restores the controlled critter's ordinary display and its initial visible subjects
///@ ExportMethod
FO_SCRIPT_API void Server_Player_ReturnFromViewMap(ptr<Player> self)
{
    auto cr {self->GetControlledCritter()};

    if (!cr) {
        throw ScriptException("Map view return requires a controlled critter", self->GetId());
    }

    self->GetEngine()->ReturnPlayerFromViewMap(self);
}

// Clear view-map state without reparenting any entity
///@ ExportMethod
FO_SCRIPT_API void Server_Player_ResetViewMap(ptr<Player> self)
{
    self->ResetViewMap();
}

// Clear view-map state and send a map unload when the player controls no critter
///@ ExportMethod
FO_SCRIPT_API void Server_Player_UnloadMap(ptr<Player> self)
{
    if (auto controlled_cr {self->GetControlledCritter()}) {
        throw ScriptException("Player controls critter");
    }

    self->ResetViewMap();
    self->Send_LoadMap(nullptr);
}

FO_END_NAMESPACE
