#include "Common.h"

#include "Server.h"

FO_USING_NAMESPACE();

FO_BEGIN_NAMESPACE

///@ EngineHook
FO_SCRIPT_API void ServerInitHook(ptr<ServerEngine> server);

FO_END_NAMESPACE

void FO_NAMESPACE ServerInitHook(ptr<ServerEngine> server)
{
    // A unit test claims the visibility rules it needs, and a hook has one owner
    if (IsTestingInProgress) {
        return;
    }

    // A critter sees another within its look distance
    server->Hooks.SetCritterVisibility("ServerExtension", [](ptr<const Map> map, ptr<const Critter> cr, ptr<const Critter> target) -> CritterVisibilityMode {
        FO_TRACE_ZONE(Map);

        ignore_unused(map);

        return GeometryHelper::GetDistance(cr->GetHex(), target->GetHex()) <= cr->GetLookDistance() ? CritterVisibilityMode::Full : CritterVisibilityMode::None;
    });
}
