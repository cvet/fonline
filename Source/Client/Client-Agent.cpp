// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Client.h"

#if FO_HAVE_AGENT_CLIENT

FO_DISABLE_WARNINGS_PUSH()
#include <json.hpp>
FO_DISABLE_WARNINGS_POP()

FO_BEGIN_NAMESPACE

static auto BuildClientStateJson(ptr<ClientEngine> client) -> string;

void ClientEngine::CreateAgentHost(string_view app_role, AgentScope build_scope_cap)
{
    FO_TRACE_ZONE(Engine);

    if (!Settings->Agent.Enabled) {
        return;
    }

    _agentRole = string {app_role};
    _agentHost = safe_alloc::make_unique<AgentHost>(build_scope_cap);

    AgentToolDesc state {};
    state.Name = "client.state";
    state.Title = "Client state";
    state.Description = "Connection, current map, chosen critter and screen of this client";
    state.Group = "client";
    state.Scope = AgentScope::Observe;
    state.Execution = AgentExecution::MainLoop;
    state.ReadOnly = true;
    state.Idempotent = true;
    _agentHost->RegisterTool(std::move(state), [this](const AgentCall&) -> optional<AgentToolResult> { return AgentToolResult {.Success = true, .ResultJson = BuildClientStateJson(this), .Error = {}}; });
}

void ClientEngine::StartAgentHost()
{
    FO_TRACE_ZONE(Engine);

    if (!_agentHost) {
        return;
    }

    _agentHost->Start(MakeAgentHostConfig(*Settings, _agentRole, Settings->Common.GameName));

    logging::write("Agent host of {} listens on {}:{}", _agentRole, Settings->Agent.Host, _agentHost->GetPort());
}

static auto BuildClientStateJson(ptr<ClientEngine> client) -> string
{
    isize32 screen_size {client->SprMngr.GetScreenSize()};

    nlohmann::json state {};
    state["connected"] = client->IsConnected();
    state["connecting"] = client->IsConnecting();
    state["fps"] = client->GameTime.GetFramesPerSecond();
    state["screen"] = {{"width", screen_size.width}, {"height", screen_size.height}};

    if (auto map {client->GetCurMap()}) {
        state["map"] = {{"id", map->GetId().underlying_value()}, {"proto", map->GetProtoId().as_str()}};
    }
    else {
        state["map"] = nullptr;
    }

    if (auto chosen {client->GetChosen()}) {
        nlohmann::json chosen_json {};
        chosen_json["id"] = chosen->GetId().underlying_value();
        chosen_json["name"] = chosen->GetName();

        if (auto hex_chosen {client->GetMapChosen()}) {
            mpos hex {hex_chosen->GetHex()};
            chosen_json["hex"] = {{"x", hex.x}, {"y", hex.y}};
        }

        state["chosen"] = std::move(chosen_json);
    }
    else {
        state["chosen"] = nullptr;
    }

    return string {state.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)};
}

FO_END_NAMESPACE

#endif
