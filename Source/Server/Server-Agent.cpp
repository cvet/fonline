// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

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
static constexpr WorkerJobKey AGENT_DISPATCH_JOB {.Type = WorkerJobType::Agent, .Id = 0};

void ServerEngine::CreateAgentHost()
{
    FO_TRACE_ZONE(Engine);

    if (!Settings->Agent.Enabled) {
        return;
    }

    _agentHost = safe_alloc::make_unique<AgentHost>(static_cast<AgentScope>(FO_AGENT_SERVER_SCOPES));

    AgentToolDesc status {};
    status.Name = "server.status";
    status.Title = "Server status";
    status.Description = "Session state of this server and its stats sampled every second: online, entity counts, job throughput, CPU and database load";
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
        }

        return AgentToolResult {.Success = true, .ResultJson = string {result.dump()}, .Error = {}};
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

FO_END_NAMESPACE

#endif
