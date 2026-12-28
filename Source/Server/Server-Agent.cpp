// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Application.h"
#include "Server.h"

#if FO_HAVE_AGENT_SERVER

FO_DISABLE_WARNINGS_PUSH()
#include <json.hpp>
FO_DISABLE_WARNINGS_POP()

FO_BEGIN_NAMESPACE

// Queued calls and audit records wake the job at once, so the idle period is only a safety net that stays
// out of the job throughput stats
static constexpr auto AGENT_DISPATCH_IDLE_PERIOD {std::chrono::minutes {1}};
static constexpr auto AGENT_STATUS_PERIOD {std::chrono::seconds {1}};
static constexpr int32_t AGENT_RECENT_OVERRUNS {16};
static constexpr WorkerJobKey AGENT_DISPATCH_JOB {.Type = WorkerJobType::Agent, .Id = 0};
static constexpr int32_t AGENT_DEFAULT_LIST_LIMIT {200};
static constexpr int32_t AGENT_MAX_LIST_LIMIT {5000};
static constexpr string_view AGENT_LIST_SCHEMA {R"({"type":"object","properties":{"limit":{"type":"integer","minimum":1,"maximum":5000}},"additionalProperties":false})"};
static constexpr string_view AGENT_ENTITY_SCHEMA {R"({"type":"object","properties":{"id":{"type":"integer","minimum":1}},"required":["id"],"additionalProperties":false})"};

static auto ReadListLimit(const AgentCall& call) -> int32_t;
static auto BuildPlayersJson(ptr<ServerEngine> server, int32_t limit) -> string;
static auto BuildMapsJson(ptr<ServerEngine> server, int32_t limit) -> string;
static auto BuildEntityJson(ptr<ServerEngine> server, ident_t id) -> optional<string>;
static auto MakeReadToolDesc(string_view name, string_view title, string_view description, string_view schema) -> AgentToolDesc;

void ServerEngine::CreateAgentHost()
{
    FO_TRACE_ZONE(Engine);

    if (!Settings->Agent.Enabled) {
        return;
    }

    _agentHost = safe_alloc::make_unique<AgentHost>(static_cast<AgentScope>(FO_AGENT_SERVER_SCOPES));

    // Quitting a server is an operations action: it needs a reason, leaves an audit record and supports a dry run
    RegisterAgentAppTools(*_agentHost, Settings, AgentScope::Operate, [] { GetApp()->RequestQuit(); });

    AgentToolDesc status {};
    status.Name = "server.status";
    status.Title = "Server status";
    status.Description = "Session state of this server, its stats sampled every second (online, entity counts, job throughput, CPU and database load) and the latest script overruns";
    status.Group = "server";
    status.Scope = AgentScope::Observe;
    status.Execution = AgentExecution::Immediate;
    status.ReadOnly = true;
    status.Idempotent = true;

    _agentHost->RegisterTool(std::move(status), [this](const AgentCall&) FO_DEFERRED -> optional<AgentToolResult> {
        nlohmann::json result {};
        result["sessionState"] = ServerSessionStateName(GetSessionState());
        result["simulationPaused"] = IsSimulationPaused();

        {
            scoped_lock locker {_agentStatusLocker};

            // Null until the first sync point after start-up
            result["stats"] = _agentStatusJson.empty() ? nlohmann::json {} : nlohmann::json::parse(_agentStatusJson);

            nlohmann::json overruns {};
            overruns = nlohmann::json::array();

            for (const string& overrun : _agentRecentOverruns) {
                overruns.emplace_back(nlohmann::json::parse(overrun));
            }

            result["recentScriptOverruns"] = std::move(overruns);
        }

        return AgentToolResult {.Success = true, .ResultJson = string {result.dump()}, .Error = {}};
    });

    // Entity reads run in the agent job, which takes each entity's cover itself as the root of its own call chain
    _agentHost->RegisterTool(MakeReadToolDesc("server.players", "Server players", "Logged-in players with their controlled critter and its map, without connection addresses or credentials", AGENT_LIST_SCHEMA), [this](const AgentCall& call) FO_DEFERRED -> optional<AgentToolResult> { //
        return AgentToolResult {.Success = true, .ResultJson = BuildPlayersJson(this, ReadListLimit(call)), .Error = {}};
    });

    _agentHost->RegisterTool(MakeReadToolDesc("server.maps", "Server maps", "Loaded maps with their location and critter, player and item counts", AGENT_LIST_SCHEMA), [this](const AgentCall& call) FO_DEFERRED -> optional<AgentToolResult> { //
        return AgentToolResult {.Success = true, .ResultJson = BuildMapsJson(this, ReadListLimit(call)), .Error = {}};
    });

    _agentHost->RegisterTool(MakeReadToolDesc("server.entity", "Server entity", "Type, name, proto and non-default text properties of one entity; values of properties named like Common.SecretSettingTokens are masked", AGENT_ENTITY_SCHEMA), [this](const AgentCall& call) FO_DEFERRED -> optional<AgentToolResult> {
        nlohmann::json arguments {};
        arguments = nlohmann::json::parse(call.ArgumentsJson);
        ident_t id {arguments["id"].get<ident_t::underlying_type>()};

        if (auto entity_json {BuildEntityJson(this, id)}) {
            return AgentToolResult {.Success = true, .ResultJson = std::move(*entity_json), .Error = {}};
        }

        return AgentToolResult {.Success = false, .ResultJson = {}, .Error = strex("Entity {} not found", id).str()};
    });
}

void ServerEngine::StartAgentHost()
{
    FO_TRACE_ZONE(Engine);

    if (!_agentHost) {
        return;
    }

    // Host threads stop before the pool goes away, and a call queued before the job exists is taken by its first run
    _agentHost->SetMainLoopWakeup([this]() FO_DEFERRED { _workerPool->Wake(AGENT_DISPATCH_JOB); });
    _agentHost->Start(MakeAgentHostConfig(*Settings, "Server", Settings->Common.GameName));
    _workerPool->Submit(AGENT_DISPATCH_JOB, [this]() FO_DEFERRED { return AgentDispatchJob(); });
    _agentHost->SetReady(true, "Server is running");

    logging::write("Agent host of Server listens on {}:{}", Settings->Agent.Host, _agentHost->GetPort());
}

void ServerEngine::StopAgentHost()
{
    FO_TRACE_ZONE(Engine);

    if (!_agentHost) {
        return;
    }

    // The object stays until after OnFinish, so finishing scripts may still publish into it
    _agentHost->SetReady(false, "Server is shutting down");
    _agentHost->Stop();
}

void ServerEngine::UpdateAgentStatus(nanotime cur_time)
{
    FO_TRACE_ZONE(Engine);

    if (_agentStatusTime && cur_time - _agentStatusTime < timespan {AGENT_STATUS_PERIOD}) {
        return;
    }

    _agentStatusTime = cur_time;

    nlohmann::json stats {};
    stats["uptimeMs"] = _stats.Uptime.to_ms<int64_t>();
    stats["compatibilityVersion"] = Settings->Network.CompatibilityVersion;
    stats["metadataVersion"] = GetMetadataVersion();
    stats["connections"] = _stats.CurOnline;
    stats["peakConnections"] = _stats.MaxOnline;
    stats["players"] = EntityMngr.GetPlayersCount();
    stats["critters"] = EntityMngr.GetCrittersCount();
    stats["locations"] = EntityMngr.GetLocationsCount();
    stats["maps"] = EntityMngr.GetMapsCount();
    stats["items"] = EntityMngr.GetItemsCount();
    stats["entities"] = EntityMngr.GetEntitiesCount();
    stats["jobsPerSecond"] = _stats.JobsPerSecond;
    stats["jobsPerMinute"] = _stats.JobsPerMinute;
    stats["jobsTotal"] = _stats.JobsTotal;
    stats["rejectedConnections"] = _stats.RejectedConnections;
    stats["rejectedByRate"] = _stats.RejectedByRate;
    stats["dbRequestsPerMinute"] = DbStorage.GetDbRequestsPerMinute();

    DataBaseQueueState db_queue_state {DbStorage.GetQueueState()};
    stats["dbQueuedChanges"] = db_queue_state.PendingChanges;
    stats["dbOldestQueuedChangeMs"] = db_queue_state.OldestChangeAge.to_ms<int64_t>();
    stats["dbLoggedChanges"] = db_queue_state.LoggedChanges;

    if (Node.IsNetwork()) {
        ServerNodeStatus node_status {Node.GetStatus()};

        nlohmann::json node {};
        node["name"] = node_status.Name;
        node["network"] = node_status.NetworkId;
        node["run"] = node_status.Run;
        node["build"] = node_status.Build;
        node["fingerprint"] = node_status.Fingerprint;
        node["parts"] = node_status.Keys.HeldParts;
        node["roles"] = node_status.Keys.HeldRoles;
        node["waitingReleases"] = node_status.Keys.WaitingReleases;
        stats["node"] = std::move(node);
    }

    if (_stats.CpuUsageAvailable) {
        stats["cpu"] = {{"system", _stats.CpuSystemLoad}, {"process", _stats.CpuProcessLoad}};
    }
    else {
        stats["cpu"] = nullptr;
    }

    string stats_json {stats.dump()};

    scoped_lock locker {_agentStatusLocker};

    _agentStatusJson = std::move(stats_json);
}

void ServerEngine::PublishAgentScriptOverrun(const ScriptOverrunRecord& overrun)
{
    if (!_agentHost) {
        return;
    }

    nlohmann::json data {};
    data["entry"] = overrun.Entry;
    data["count"] = overrun.Count;
    data["maxExecutionMs"] = overrun.MaxExecution.to_ms<int64_t>();
    data["maxLockWaitMs"] = overrun.MaxLockWait.to_ms<int64_t>();
    data["uptimeMs"] = _stats.Uptime.to_ms<int64_t>();

    string data_json {data.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)};
    _agentHost->PushEvent("server.script_overrun", data_json);

    scoped_lock locker {_agentStatusLocker};

    _agentRecentOverruns.emplace_back(std::move(data_json));

    if (numeric_cast<int32_t>(_agentRecentOverruns.size()) > AGENT_RECENT_OVERRUNS) {
        _agentRecentOverruns.pop_front();
    }
}

auto ServerEngine::AgentDispatchJob() -> std::optional<timespan>
{
    FO_TRACE_ZONE(Engine);

    // The failed call has already told its peer; the job reports the failure and keeps serving later calls
    try {
        _agentHost->DispatchMainLoop();
    }
    catch (const std::exception& ex) {
        if (IsShutdownInProgress()) {
            return std::nullopt;
        }

        exceptions::report_and_continue(ex);
    }

    return AGENT_DISPATCH_IDLE_PERIOD;
}

static auto ReadListLimit(const AgentCall& call) -> int32_t
{
    nlohmann::json arguments {};
    arguments = nlohmann::json::parse(call.ArgumentsJson);

    if (auto it {arguments.find("limit")}; it != arguments.end()) {
        return std::clamp(it->get<int32_t>(), 1, AGENT_MAX_LIST_LIMIT);
    }

    return AGENT_DEFAULT_LIST_LIMIT;
}

static auto BuildPlayersJson(ptr<ServerEngine> server, int32_t limit) -> string
{
    FO_TRACE_ZONE(Engine);

    vector<refcount_ptr<Player>> players {server->EntityMngr.GetPlayers()};
    ScopedSyncContext sync {};
    nlohmann::json list {};
    list = nlohmann::json::array();
    bool truncated {};

    for (refcount_ptr<Player>& player : players) {
        if (numeric_cast<int32_t>(list.size()) >= limit) {
            truncated = true;
            break;
        }

        // The registry snapshot predates the cover, so an entity destroyed meanwhile is skipped
        sync.Sync(player.as_ptr());

        if (player->IsDestroyed()) {
            continue;
        }

        ident_t critter_id {player->GetControlledCritterId()};

        nlohmann::json item {};
        item["id"] = player->GetId().underlying_value();
        item["name"] = player->GetName();
        item["loggedIn"] = player->GetLoggedIn();
        item["controlledCritterId"] = nullptr;
        item["mapId"] = nullptr;

        if (critter_id) {
            item["controlledCritterId"] = critter_id.underlying_value();

            if (auto critter {server->EntityMngr.GetCritter(critter_id)}) {
                sync.Sync(critter.as_ptr());

                if (!critter->IsDestroyed() && critter->GetMapId()) {
                    item["mapId"] = critter->GetMapId().underlying_value();
                }
            }
        }

        list.emplace_back(std::move(item));
    }

    nlohmann::json result {};
    result["total"] = players.size();
    result["truncated"] = truncated;
    result["players"] = std::move(list);

    return string {result.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)};
}

static auto BuildMapsJson(ptr<ServerEngine> server, int32_t limit) -> string
{
    FO_TRACE_ZONE(Engine);

    vector<refcount_ptr<Map>> maps {server->EntityMngr.GetMaps()};
    ScopedSyncContext sync {};
    nlohmann::json list {};
    list = nlohmann::json::array();
    bool truncated {};

    for (refcount_ptr<Map>& map : maps) {
        if (numeric_cast<int32_t>(list.size()) >= limit) {
            truncated = true;
            break;
        }

        sync.Sync(map.as_ptr());

        if (map->IsDestroyed()) {
            continue;
        }

        nlohmann::json item {};
        item["id"] = map->GetId().underlying_value();
        item["proto"] = map->GetProtoId().as_str();
        item["locationId"] = map->GetLocId().underlying_value();
        item["critters"] = map->GetCritters().size();
        item["playerCritters"] = map->GetPlayerCritters().size();
        item["items"] = map->GetItems().size();
        list.emplace_back(std::move(item));
    }

    nlohmann::json result {};
    result["total"] = maps.size();
    result["truncated"] = truncated;
    result["maps"] = std::move(list);

    return string {result.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)};
}

static auto BuildEntityJson(ptr<ServerEngine> server, ident_t id) -> optional<string>
{
    FO_TRACE_ZONE(Engine);

    auto entity {server->EntityMngr.GetEntity(id)};

    if (!entity) {
        return std::nullopt;
    }

    ScopedSyncContext sync {};
    sync.Sync(entity.as_ptr());

    if (entity->IsDestroyed()) {
        return std::nullopt;
    }

    vector<string> secret_tokens {};

    for (const string& token : server->Settings->Common.SecretSettingTokens) {
        if (!token.empty()) {
            secret_tokens.emplace_back(strex(token).lower().str());
        }
    }

    nlohmann::json properties {};
    properties = nlohmann::json::object();

    for (auto&& [name, value] : entity->GetProperties()->SaveToText(nullptr)) {
        string lower_name {strex(name).lower().str()};
        bool secret {std::ranges::any_of(secret_tokens, [&lower_name](const string& token) { return lower_name.find(token) != string::npos; })};
        properties[name.c_str()] = secret ? string {"***"} : value;
    }

    nlohmann::json result {};
    result["id"] = entity->GetId().underlying_value();
    result["type"] = entity->GetTypeName().as_str();
    result["name"] = entity->GetName();

    if (auto with_proto {entity.dyn_cast<EntityWithProto>()}) {
        result["proto"] = with_proto->GetProtoId().as_str();
    }
    else {
        result["proto"] = nullptr;
    }

    result["properties"] = std::move(properties);

    return string {result.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)};
}

static auto MakeReadToolDesc(string_view name, string_view title, string_view description, string_view schema) -> AgentToolDesc
{
    AgentToolDesc desc {};
    desc.Name = string {name};
    desc.Title = string {title};
    desc.Description = string {description};
    desc.Group = "server";
    desc.InputSchemaJson = string {schema};
    desc.Scope = AgentScope::Observe;
    desc.Execution = AgentExecution::MainLoop;
    desc.ReadOnly = true;
    desc.Idempotent = true;

    return desc;
}

FO_END_NAMESPACE

#endif
