// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Server.h"

FO_USING_NAMESPACE();

FO_BEGIN_NAMESPACE

///@ EngineHook
FO_SCRIPT_API void ServerInitHook(ptr<ServerEngine> server);

FO_END_NAMESPACE

void FO_NAMESPACE ServerInitHook(ptr<ServerEngine> server)
{
    // The engine's own unit tests run in the same test program and choose their rules themselves
    if (IsTestingInProgress) {
        return;
    }

    // A critter sees another within a fixed range in hexes
    server->Hooks.SetCritterVisibility("ServerExtension", [](ptr<const Map> map, ptr<const Critter> cr, ptr<const Critter> target) -> CritterVisibilityMode {
        ignore_unused(map);

        constexpr int32_t sight_range {20};

        return GeometryHelper::GetDistance(cr->GetHex(), target->GetHex()) <= sight_range ? CritterVisibilityMode::Full : CritterVisibilityMode::None;
    });
}
