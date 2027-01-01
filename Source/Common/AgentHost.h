// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

FO_BEGIN_NAMESPACE

// Declared in every build: script stubs of builds without the agent interface report its absence with it
FO_DECLARE_EXCEPTION(AgentInterfaceException);

FO_END_NAMESPACE

#if FO_HAVE_AGENT_INTERFACE

#include "Settings.h"

FO_BEGIN_NAMESPACE

// Permission bits: a tool requires one scope, a token grants a set, and the build caps each application role
enum class AgentScope : uint8_t
{
    None = 0x00,
    Observe = 0x01,
    Control = 0x02,
    Develop = 0x04,
    Operate = 0x08,
    All = 0x0F,
};

enum class AgentExecution : uint8_t
{
    Immediate, // Connection thread; only thread-safe reads of host-owned or published state
    MainLoop, // Owner thread inside DispatchMainLoop: between client frames or inside a server job
    Worker, // Host worker thread for long native work
};

enum class AgentOperationStatus : uint8_t
{
    Queued,
    Running,
    Completed,
    Failed,
    Cancelled,
};

struct AgentToken
{
    string Label {}; // Recorded in the audit instead of the secret
    string Secret {};
    AgentScope Scopes {};
};

// Values come from the Agent settings group and the owning application; Engine owns only the policy applied to them
struct AgentHostConfig
{
    string AppRole {};
    string AppName {};
    string InstanceId {}; // Empty generates a random one
    int32_t EmbeddedIndex {}; // One-based index of a client embedded into a server process, 0 otherwise
    string EngineVersion {};
    string ProjectVersion {};
    string Host {}; // IPv4 address or host name, empty selects 127.0.0.1
    uint16_t Port {}; // 0 selects a free port, reported by GetPort and the endpoint file
    string EndpointFile {}; // Optional JSON with the address and identity, removed on stop; never holds a token
    string AuditFile {}; // Optional append-only JSON lines; audit records always reach the log as well
    vector<AgentToken> Tokens {}; // Empty accepts every loopback peer with the whole scope cap
    AgentScope ScopeCap {AgentScope::All}; // Runtime narrowing of the build cap; must keep observe
    bool AuditEveryCall {}; // Audit observe and control calls too, not only develop and operate
    vector<string> SecretKeyTokens {}; // Case-insensitive key substrings whose argument values the audit masks
    int32_t MaxConnections {4};
    int32_t MaxQueuedOperations {64};
    int32_t MaxRunningOperations {32}; // Started and unfinished operations at which further main-loop and worker calls are refused
    int32_t MaxEvents {2048};
    int32_t MaxRetainedOperations {256};
    int32_t OperateCallsPerMinute {30}; // Operate calls one token label may start per minute, dry runs included; 0 removes the limit
};

struct AgentToolDesc
{
    string Name {};
    string Title {};
    string Description {};
    string Group {};
    string InputSchemaJson {}; // JSON Schema object; empty accepts any object
    AgentScope Scope {AgentScope::Observe};
    AgentExecution Execution {AgentExecution::MainLoop};
    bool ReadOnly {};
    bool Destructive {};
    bool Idempotent {};
    bool SupportsDryRun {};
};

struct AgentResourceDesc
{
    string Uri {};
    string Name {};
    string Description {};
    AgentScope Scope {AgentScope::Observe};
};

// One accepted tools/call; arguments and actor are JSON object texts, an absent actor is empty
struct AgentCall
{
    uint64_t OperationId {};
    string ToolName {};
    string ArgumentsJson {};
    string ActorJson {};
    string Reason {};
    string TokenLabel {};
    bool DryRun {};
};

struct AgentToolResult
{
    bool Success {};
    string ResultJson {}; // Any JSON value on success; empty means null
    string Error {};
};

// An empty result leaves the operation running until AgentHost::CompleteOperation
using AgentToolHandler = function<optional<AgentToolResult>(const AgentCall&)>;
using AgentAuditHandler = function<void(string_view)>;
// Returns an empty string to admit a validated call or the reason to refuse it. Runs on a connection thread before the
// audit record, so it reads only state it synchronizes itself and never calls back into the host
using AgentCallPolicy = function<string(const AgentCall&, const AgentToolDesc&)>;
using AgentMainLoopWakeup = function<void()>;

// Comma-separated scope names (observe, control, develop, operate) or "all"; throws on an unknown name
auto ParseAgentScopes(string_view text) -> AgentScope;
auto FormatAgentScopes(AgentScope scopes) -> string;
auto IntersectAgentScopes(AgentScope left, AgentScope right) noexcept -> AgentScope;
auto IsAgentScopeSubset(AgentScope scopes, AgentScope container) noexcept -> bool;

// Host configuration from the Agent settings group; a fixed port of an embedded client is offset by its index
auto MakeAgentHostConfig(const GlobalSettings& settings, string_view app_role, string_view app_name) -> AgentHostConfig;

class AgentHost;

// Registers app.settings and, when quit is set and its scope fits the build cap, app.quit; both run in the owner's main loop,
// and settings must outlive the host
void RegisterAgentAppTools(AgentHost& host, ptr<const GlobalSettings> settings, AgentScope quit_scope, function<void()> quit);

// app.log event data of a log line the host forwards (warnings, errors and failure markers); empty for other lines
auto MakeAgentLogEvent(logging::type type, string_view message, bool has_stack_trace) -> optional<string>;
// Compiler and baker diagnostic in the MSBuild form "file(line[,column]): error|warning [code]: text" as JSON
// {severity, file, line, column, code, message}; empty for any other line
auto ParseAgentDiagnostic(string_view message) -> optional<string>;

// Descriptor objects of script registrations: tools accept title, description, group, inputSchema, scope, readOnly,
// destructive, idempotent and supportsDryRun; resources accept name, description and scope. Unknown keys throw
auto ParseAgentToolDesc(string_view name, string_view descriptor_json, AgentExecution execution) -> AgentToolDesc;
auto ParseAgentResourceDesc(string_view uri, string_view descriptor_json) -> AgentResourceDesc;

// Development and operations endpoint of one application instance for the FOnline Agent Protocol.
// Connection threads only parse, authorize, audit and queue; handlers run in the context each tool declares
class AgentHost final
{
public:
    static constexpr int32_t MAX_LINE_BYTES {1024 * 1024};
    static constexpr string_view PROTOCOL_VERSION {"fonline-agent/1"};

    explicit AgentHost(AgentScope build_scope_cap);
    AgentHost(const AgentHost&) = delete;
    AgentHost(AgentHost&&) noexcept = delete;
    auto operator=(const AgentHost&) = delete;
    auto operator=(AgentHost&&) noexcept = delete;
    ~AgentHost();

    [[nodiscard]] auto IsRunning() const noexcept -> bool;
    [[nodiscard]] auto GetPort() const noexcept -> uint16_t;
    [[nodiscard]] auto GetBuildScopeCap() const noexcept -> AgentScope { return _buildScopeCap; }
    [[nodiscard]] auto GetScopeCap() const noexcept -> AgentScope;
    [[nodiscard]] auto GetInstanceId() const -> string;
    [[nodiscard]] auto GetStatusJson() const -> string;
    [[nodiscard]] auto IsCancelRequested(uint64_t operation_id) const -> bool;
    [[nodiscard]] auto GetCallInfoJson(uint64_t operation_id) const -> string;

    void RegisterTool(AgentToolDesc desc, AgentToolHandler handler);
    void RegisterResource(AgentResourceDesc desc);
    void SetAuditHandler(AgentAuditHandler handler);
    void SetCallPolicy(FO_LTA_NO_SCRIPTS AgentCallPolicy policy);
    // An owner that dispatches on demand is told about queued main-loop calls and pending audit records; any host
    // thread calls it, so it only signals the owner and never calls back into the host
    void SetMainLoopWakeup(FO_LTA_NO_SCRIPTS AgentMainLoopWakeup wakeup);
    void Start(AgentHostConfig config);
    void SetReady(bool ready, string_view detail);
    void PublishResource(string_view uri, string_view json);
    void PushEvent(string_view topic, string_view data_json);
    void ReportProgress(uint64_t operation_id, float64_t progress, string_view message);
    void CompleteOperation(uint64_t operation_id, AgentToolResult result);
    // Ends a running operation as cancelled; only an operation the peer asked to cancel may end so
    void CancelOperation(uint64_t operation_id, string_view message);
    FO_LTA_RUNS_SCRIPTS void DispatchMainLoop();
    void Stop();

private:
    struct Request;

    struct ToolEntry
    {
        AgentToolDesc Desc {};
        AgentToolHandler Handler {};
    };

    struct ResourceEntry
    {
        AgentResourceDesc Desc {};
        string Json {};
        uint64_t Seq {};
    };

    struct Operation
    {
        AgentCall Call {};
        nptr<ToolEntry> Tool {};
        AgentOperationStatus Status {};
        string ResultJson {};
        string Error {};
        float64_t Progress {};
        string ProgressMessage {};
        bool CancelRequested {};
        bool Audited {};
        nanotime StartTime {};
    };

    struct LogLine
    {
        string Time {};
        string Level {};
        string Message {};
    };

    struct StoredEvent
    {
        uint64_t Seq {};
        string Topic {};
        string Json {};
    };

    struct Connection
    {
        tcp_socket Socket {};
        thread Thread {};
        std::atomic_bool Finished {};
    };

    struct Session
    {
        bool Initialized {};
        AgentScope Scopes {};
        string TokenLabel {};
    };

    void AcceptConnections();
    int32_t CountLiveConnectionsLocked() const FO_TSA_REQUIRES(_locker);
    void ReapConnections(bool all);
    FO_LTA_RUNS_SCRIPTS void ServeConnection(ptr<Connection> connection);
    FO_LTA_RUNS_SCRIPTS auto ProcessInput(tcp_socket& socket, string& input, Session& session) -> bool;
    auto SendResponse(tcp_socket& socket, string_view response) -> bool;
    FO_LTA_RUNS_SCRIPTS auto HandleLine(string_view line, Session& session) -> string;
    auto HandleInitialize(const Request& request, Session& session) -> string;
    auto HandleToolsList(const Request& request, const Session& session) const -> string;
    FO_LTA_RUNS_SCRIPTS auto HandleToolsCall(const Request& request, const Session& session) -> string;
    auto HandleOperationsGet(const Request& request, const Session& session) -> string;
    auto HandleOperationsCancel(const Request& request, const Session& session) -> string;
    auto HandleResourcesList(const Request& request, const Session& session) const -> string;
    auto HandleResourcesRead(const Request& request, const Session& session) const -> string;
    auto HandleEventsRead(const Request& request, const Session& session) -> string;
    auto CheckCallAdmission(const AgentCall& call, const AgentToolDesc& desc) -> optional<pair<int32_t, string>>;
    void WriteDeniedAudit(const AgentCall& call, const AgentToolDesc& desc, string_view error);
    void ReturnOperateCallSlot(const AgentCall& call, const AgentToolDesc& desc);
    auto FindVisibleOperation(uint64_t operation_id, const Session& session) const -> bool;
    auto WaitOperationJson(uint64_t operation_id, timespan wait) -> string;
    string BuildOperationJsonLocked(uint64_t operation_id) const FO_TSA_REQUIRES(_locker);
    auto BuildIdentityJson() const -> string;
    string BuildEventsJsonLocked(uint64_t after_seq, int32_t limit, const vector<string>& topics, const Session& session) const FO_TSA_REQUIRES(_locker);
    bool HasMatchingEventsLocked(uint64_t after_seq, const vector<string>& topics, const Session& session) const FO_TSA_REQUIRES(_locker);
    auto TakeQueuedOperation(AgentExecution execution, uint64_t& operation_id, AgentCall& call, nptr<ToolEntry>& tool) -> bool;
    FO_LTA_RUNS_SCRIPTS void RunWorker();
    FO_LTA_RUNS_SCRIPTS void RunOperation(uint64_t operation_id, const AgentCall& call, ToolEntry& tool, bool rethrow);
    auto FinishOperation(uint64_t operation_id, AgentToolResult result, bool cancelled) -> bool;
    void PruneFinishedOperationsLocked() FO_TSA_REQUIRES(_locker);
    void FailUnfinishedOperations(string_view message);
    void AppendEvent(string_view topic, string_view data_json);
    void AppendEventLocked(string_view topic, string_view data_json) FO_TSA_REQUIRES(_locker);
    bool WriteAudit(string_view record_json) FO_TSA_EXCLUDES(_auditLocker);
    FO_LTA_RUNS_SCRIPTS void DeliverAuditRecords();
    void WriteEndpointFile();
    void RemoveEndpointFile() noexcept;
    void SetLastError(string_view error);
    void RegisterBuiltinTools();
    void RegisterLogCallback();
    void AppendLogLine(logging::type type, string_view message);
    auto BuildLogTailJson(string_view arguments_json) const -> string;
    void UnregisterLogCallback() noexcept;

    const AgentScope _buildScopeCap;
    AgentHostConfig _config {};
    AgentScope _scopeCap {};
    bool _started {};
    nanotime _startTime {};
    tcp_server _server {};
    std::atomic<uint16_t> _port {};
    thread _acceptThread {};
    thread _workerThread {};
    std::atomic_bool _stopRequested {};
    std::atomic_bool _running {};
    string _logCallbackKey {};
    AgentAuditHandler _auditHandler {};
    FO_LTA_NO_SCRIPTS AgentCallPolicy _callPolicy {};
    FO_LTA_NO_SCRIPTS AgentMainLoopWakeup _mainLoopWakeup {};

    mutable mutex _locker {};
    mutable std::condition_variable_any _signal {};
    unordered_map<string, unique_ptr<ToolEntry>> _tools FO_TSA_GUARDED_BY(_locker) {};
    vector<string> _toolOrder FO_TSA_GUARDED_BY(_locker) {};
    unordered_map<string, unique_ptr<ResourceEntry>> _resources FO_TSA_GUARDED_BY(_locker) {};
    vector<string> _resourceOrder FO_TSA_GUARDED_BY(_locker) {};
    unordered_map<uint64_t, unique_ptr<Operation>> _operations FO_TSA_GUARDED_BY(_locker) {};
    deque<uint64_t> _mainLoopQueue FO_TSA_GUARDED_BY(_locker) {};
    deque<uint64_t> _workerQueue FO_TSA_GUARDED_BY(_locker) {};
    deque<uint64_t> _finishedOperations FO_TSA_GUARDED_BY(_locker) {};
    deque<StoredEvent> _events FO_TSA_GUARDED_BY(_locker) {};
    deque<LogLine> _logTail FO_TSA_GUARDED_BY(_locker) {};
    deque<string> _pendingAuditRecords FO_TSA_GUARDED_BY(_locker) {};
    unordered_map<string, deque<nanotime>> _operateCallTimes FO_TSA_GUARDED_BY(_locker) {}; // Start times within the last minute per token label
    vector<unique_ptr<Connection>> _connections FO_TSA_GUARDED_BY(_locker) {};
    uint64_t _nextOperationId FO_TSA_GUARDED_BY(_locker) {};
    uint64_t _nextEventSeq FO_TSA_GUARDED_BY(_locker) {};
    uint64_t _nextResourceSeq FO_TSA_GUARDED_BY(_locker) {};
    bool _ready FO_TSA_GUARDED_BY(_locker) {};
    string _readyDetail FO_TSA_GUARDED_BY(_locker) {};
    string _lastError FO_TSA_GUARDED_BY(_locker) {};
    mutex _auditLocker {};
};

// Run report of a batch application in JSON lines: a report header, events shaped like host events and one final
// result. Each line is flushed when written, so a report without a result line belongs to a process that died
class AgentReport final
{
public:
    // Truncates path, creating its directories, and writes the header; throws AgentInterfaceException on failure
    AgentReport(string_view path, string_view app_role, string_view app_name, string_view project_version);
    AgentReport(const AgentReport&) = delete;
    AgentReport(AgentReport&&) noexcept = delete;
    auto operator=(const AgentReport&) = delete;
    auto operator=(AgentReport&&) noexcept = delete;
    ~AgentReport() = default;

    [[nodiscard]] auto GetPath() const noexcept -> const string& { return _path; }
    [[nodiscard]] auto IsFinished() const -> bool;

    // Thread-safe; events after the result are dropped, and diagnostic events are counted by severity
    void PushEvent(string_view topic, string_view data_json);
    // Writes the result line once; summary_json is any JSON object or empty
    void Finish(bool success, string_view status, string_view summary_json);

private:
    void WriteResultLocked(bool success, string_view status, string_view summary_json) FO_TSA_REQUIRES(_locker);
    void WriteLineLocked(string_view line) FO_TSA_REQUIRES(_locker);

    const string _path;
    const nanotime _startTime;
    mutable mutex _locker {};
    uint64_t _nextSeq FO_TSA_GUARDED_BY(_locker) {};
    int32_t _errors FO_TSA_GUARDED_BY(_locker) {};
    int32_t _warnings FO_TSA_GUARDED_BY(_locker) {};
    bool _finished FO_TSA_GUARDED_BY(_locker) {};
    bool _writeFailed FO_TSA_GUARDED_BY(_locker) {};
};

FO_END_NAMESPACE

#endif
