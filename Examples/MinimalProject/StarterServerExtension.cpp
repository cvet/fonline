#include "Common.h"

#include "Server.h"

#if !defined(FO_STARTER_PROJECT_DEPENDENCY) || FO_STARTER_PROJECT_DEPENDENCY != 1
#error Starter project dependency was not linked to the SERVER role
#endif

FO_USING_NAMESPACE();

FO_BEGIN_NAMESPACE

///@ ExportMethod
FO_SCRIPT_API int32_t Server_Game_NativeStarterValue(ptr<ServerEngine> server);

///@ EngineHook
FO_SCRIPT_API void ServerInitHook(ptr<ServerEngine> server);

FO_END_NAMESPACE

int32_t FO_NAMESPACE Server_Game_NativeStarterValue(ptr<ServerEngine> server)
{
    ignore_unused(server);

    return 42;
}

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
