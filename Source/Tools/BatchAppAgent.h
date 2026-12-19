// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "AgentHost.h"
#include "Baker.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

#if FO_HAVE_AGENT_BAKER

// Batch applications of the Baker role write the Agent.ReportFile run report, and the Baker with Agent.Enabled serves
// a live host with progress and cancellation; they leave through exit_app, so Finish ends the session
class BatchAppAgent final
{
public:
    BatchAppAgent(ptr<const GlobalSettings> settings, string_view app_name, bool live_host);
    BatchAppAgent(const BatchAppAgent&) = delete;
    BatchAppAgent(BatchAppAgent&&) noexcept = delete;
    auto operator=(const BatchAppAgent&) = delete;
    auto operator=(BatchAppAgent&&) noexcept = delete;
    ~BatchAppAgent();

    [[nodiscard]] auto GetHostPort() const noexcept -> uint16_t { return _host ? _host->GetPort() : uint16_t {}; }

    // Reports the stages of the bake and serves host calls while it runs; the baker must outlive Finish
    void AttachBaker(ptr<MasterBaker> baker);
    // A batch application without a MasterBaker publishes its own stages as baker.progress the same way
    void ReportProgress(const MasterBakerProgress& progress);
    void Finish(bool success, string_view failure_message);

private:
    void RegisterTools();
    void HandleLogMessage(logging::type type, string_view message);
    void PushEvent(string_view topic, string_view data_json, bool to_host);
    auto BuildStatusJson() const -> string;
    void Shutdown() noexcept;

    ptr<const GlobalSettings> _settings;
    string _appName {};
    unique_nptr<AgentHost> _host {};
    unique_nptr<AgentReport> _report {};
    string _logCallbackKey {};
    nanotime _startTime {};
    mutable mutex _locker {};
    nptr<MasterBaker> _baker FO_TSA_GUARDED_BY(_locker) {};
    MasterBakerProgress _progress FO_TSA_GUARDED_BY(_locker) {};
    string _state FO_TSA_GUARDED_BY(_locker) {};
    bool _cancelRequested FO_TSA_GUARDED_BY(_locker) {};
    unordered_set<string> _reportedDiagnostics FO_TSA_GUARDED_BY(_locker) {};
};

#else

// Without the role a requested report or host throws AgentInterfaceException instead of silently missing
class BatchAppAgent final
{
public:
    BatchAppAgent(ptr<const GlobalSettings> settings, string_view app_name, bool live_host);

    void AttachBaker(ptr<MasterBaker> baker) { ignore_unused(baker); }
    void ReportProgress(const MasterBakerProgress& progress) { ignore_unused(progress); }
    void Finish(bool success, string_view failure_message) { ignore_unused(success, failure_message); }
};

#endif

FO_END_NAMESPACE
