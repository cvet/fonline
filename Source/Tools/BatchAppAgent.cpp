// FOnline Engine
// SPDX-License-Identifier: MIT

#include "BatchAppAgent.h"

#if FO_HAVE_AGENT_BAKER
#include "BakingReport.h"

#include <json.hpp>
#endif

FO_BEGIN_NAMESPACE

#if FO_HAVE_AGENT_BAKER

static auto DumpAgentJson(const nlohmann::json& value) -> string
{
    // Compiler output is not guaranteed to be valid UTF-8
    return string {value.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)};
}

BatchAppAgent::BatchAppAgent(ptr<const GlobalSettings> settings, string_view app_name, bool live_host) :
    _settings {settings},
    _appName {app_name},
    _startTime {nanotime::now()},
    _state {"running"}
{
    FO_TRACE_ZONE(Baking);

    if (!_settings->Agent.ReportFile.empty()) {
        string report_path {fs::make_writable_path(_settings->Common.UserWritablePath, _settings->Agent.ReportFile)};
        _report = safe_alloc::make_unique<AgentReport>(report_path, "Baker", _appName, _settings->Common.GameVersion);
    }

    // Script compilers finish in seconds and only report; the Baker runs long enough to be watched and cancelled
    if (live_host && _settings->Agent.Enabled) {
        _host = safe_alloc::make_unique<AgentHost>(static_cast<AgentScope>(FO_AGENT_BAKER_SCOPES));
        RegisterAgentAppTools(*_host, _settings, AgentScope::Control, {});
        RegisterTools();
        _host->Start(MakeAgentHostConfig(*_settings, "Baker", _settings->Common.GameName));
        _host->SetReady(true, "Baking");
        logging::write("Agent host of Baker listens on {}:{}", _settings->Agent.Host, _host->GetPort());
    }

    // Registered last: a constructor that throws runs no destructor to remove it
    if (_report || _host) {
        _logCallbackKey = strex("BatchAppAgent.{}", _appName).str();
        logging::set_callback(_logCallbackKey, [this](logging::type type, string_view message, nptr<const stack_trace::catched_data> st) {
            ignore_unused(st);
            HandleLogMessage(type, message);
        });
    }
}

BatchAppAgent::~BatchAppAgent()
{
    Shutdown();
}

void BatchAppAgent::AttachBaker(ptr<MasterBaker> baker)
{
    FO_TRACE_ZONE(Baking);

    {
        scoped_lock locker {_locker};

        _baker = baker.as_nptr();
    }

    function<void()> poll {};

    if (_host) {
        poll = [this] { _host->DispatchMainLoop(); };
    }

    baker->SetProgressCallback([this](const MasterBakerProgress& progress) { ReportProgress(progress); }, std::move(poll));
}

void BatchAppAgent::Finish(bool success, string_view failure_message)
{
    FO_TRACE_ZONE(Baking);

    string status {};

    {
        scoped_lock locker {_locker};

        status = success ? "succeeded" : (_cancelRequested ? "cancelled" : "failed");
        _state = status;
        _baker = nullptr;
    }

    nlohmann::json summary {};
    summary["application"] = _appName;

    if (!failure_message.empty()) {
        summary["failure"] = failure_message;
    }

    if (!_settings->Baking.BakeOutput.empty()) {
        summary["bakeOutput"] = _settings->Baking.BakeOutput;

        if (_appName == "Baker") {
            summary["bakingReport"] = GetBakingReportPath(_settings->Baking.BakeOutput);
        }
    }

    string summary_json {DumpAgentJson(summary)};

    nlohmann::json finished {};
    finished["success"] = success;
    finished["status"] = status;
    finished["summary"] = summary;
    PushEvent("baker.finished", DumpAgentJson(finished), true);

    if (_report) {
        _report->Finish(success, status, summary_json);
    }

    Shutdown();
}

void BatchAppAgent::RegisterTools()
{
    FO_TRACE_ZONE(Baking);

    AgentToolDesc status {};
    status.Name = "baker.status";
    status.Title = "Baking status";
    status.Description = "State of this batch run (running, succeeded, failed, cancelled), the current stage, bake order and finished packs";
    status.Group = "baker";
    status.Scope = AgentScope::Observe;
    status.Execution = AgentExecution::Immediate;
    status.ReadOnly = true;
    status.Idempotent = true;

    _host->RegisterTool(std::move(status), [this](const AgentCall& call) -> optional<AgentToolResult> {
        ignore_unused(call);

        return AgentToolResult {.Success = true, .ResultJson = BuildStatusJson(), .Error = {}};
    });

    AgentToolDesc cancel {};
    cancel.Name = "baker.cancel";
    cancel.Title = "Cancel baking";
    cancel.Description = "Stops the bake with a failure at the next stage or bake order boundary; outputs stay incomplete, so the next bake redoes the unfinished work";
    cancel.Group = "baker";
    cancel.Scope = AgentScope::Control;
    cancel.Execution = AgentExecution::Immediate;
    cancel.Destructive = true;
    cancel.SupportsDryRun = true;

    _host->RegisterTool(std::move(cancel), [this](const AgentCall& call) -> optional<AgentToolResult> {
        scoped_lock locker {_locker};

        if (!_baker) {
            return AgentToolResult {.Success = false, .ResultJson = {}, .Error = "No bake is running"};
        }

        if (!call.DryRun) {
            _cancelRequested = true;
            _baker->RequestCancel();
        }

        nlohmann::json result {};
        result["cancelRequested"] = !call.DryRun;
        result["dryRun"] = call.DryRun;

        return AgentToolResult {.Success = true, .ResultJson = DumpAgentJson(result), .Error = {}};
    });
}

void BatchAppAgent::HandleLogMessage(logging::type type, string_view message)
{
    optional<string> diagnostic {ParseAgentDiagnostic(message)};

    if (diagnostic.has_value()) {
        // The C# compiler repeats every diagnostic in its closing summary
        {
            scoped_lock locker {_locker};

            if (!_reportedDiagnostics.emplace(*diagnostic).second) {
                return;
            }
        }

        PushEvent("diagnostic", *diagnostic, true);
        return;
    }

    // The host forwards app.log itself
    if (_report) {
        optional<string> log_event {MakeAgentLogEvent(type, message, false)};

        if (log_event.has_value()) {
            _report->PushEvent("app.log", *log_event);
        }
    }
}

void BatchAppAgent::ReportProgress(const MasterBakerProgress& progress)
{
    FO_TRACE_ZONE(Baking);

    {
        scoped_lock locker {_locker};

        _progress = progress;
    }

    nlohmann::json data {};
    data["stage"] = progress.Stage;
    data["order"] = progress.Order;
    data["packsDone"] = progress.PacksDone;
    data["packsTotal"] = progress.PacksTotal;
    data["elapsedMs"] = (nanotime::now() - _startTime).milliseconds();
    PushEvent("baker.progress", DumpAgentJson(data), true);

    if (_host) {
        _host->DispatchMainLoop();
    }
}

void BatchAppAgent::PushEvent(string_view topic, string_view data_json, bool to_host)
{
    if (_report) {
        _report->PushEvent(topic, data_json);
    }

    if (to_host && _host) {
        _host->PushEvent(topic, data_json);
    }
}

auto BatchAppAgent::BuildStatusJson() const -> string
{
    nlohmann::json status {};

    {
        scoped_lock locker {_locker};

        status["application"] = _appName;
        status["state"] = _state;
        status["stage"] = _progress.Stage;
        status["order"] = _progress.Order;
        status["packsDone"] = _progress.PacksDone;
        status["packsTotal"] = _progress.PacksTotal;
        status["cancelRequested"] = _cancelRequested;
    }

    status["elapsedMs"] = (nanotime::now() - _startTime).milliseconds();
    status["reportFile"] = _report ? _report->GetPath() : string {};

    return DumpAgentJson(status);
}

void BatchAppAgent::Shutdown() noexcept
{
    if (!_logCallbackKey.empty()) {
        safe_call([this] { logging::set_callback(_logCallbackKey, {}); });
        _logCallbackKey.clear();
    }

    if (_host) {
        safe_call([this] {
            _host->SetReady(false, "Batch run finished");
            _host->Stop();
        });
    }
}

#else

BatchAppAgent::BatchAppAgent(ptr<const GlobalSettings> settings, string_view app_name, bool live_host)
{
    FO_TRACE_ZONE(Baking);

    if ((live_host && settings->Agent.Enabled) || !settings->Agent.ReportFile.empty()) {
        throw AgentInterfaceException("Agent.Enabled or Agent.ReportFile is set, but this build does not compile the agent interface into the baker role", app_name);
    }
}

#endif

FO_END_NAMESPACE
