// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_HAVE_AGENT_CLIENT

FO_DISABLE_WARNINGS_PUSH()
#include <json.hpp>
FO_DISABLE_WARNINGS_POP()

FO_BEGIN_NAMESPACE

class ClientEngine;
class MapView;
class ModelInstance;

// Reacquire actors on this map and verify the same child model survived drawing callbacks
struct AgentSceneMount
{
    ident_t Master {};
    ident_t Rider {};
    hstring MasterModel {};
    hstring RiderModel {};
    hstring Bone {};
    uint32_t Joint {};
    weak_ptr<ModelInstance> Child {};
    CritterStateAnim State {};
    CritterActionAnim Action {};
    pair<int32_t, timespan> Track {};
};

auto PopulateAgentSceneCritters(ptr<ClientEngine> client, ptr<MapView> scene, const nlohmann::json& rows) -> vector<AgentSceneMount>;
auto VerifyAgentSceneMounts(ptr<MapView> scene, const_span<AgentSceneMount> mounts) -> int32_t;

FO_END_NAMESPACE

#endif
