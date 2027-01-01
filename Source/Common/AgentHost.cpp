// FOnline Engine
// SPDX-License-Identifier: MIT

#include "AgentHost.h"

#if FO_HAVE_AGENT_INTERFACE

FO_DISABLE_WARNINGS_PUSH()
#include <json.hpp>
FO_DISABLE_WARNINGS_POP()

FO_BEGIN_NAMESPACE

static constexpr timespan AGENT_POLL_TIMEOUT {std::chrono::milliseconds(50)};
static constexpr timespan AGENT_CONNECTION_RELEASE_WAIT {std::chrono::milliseconds(500)};
static constexpr timespan AGENT_CONNECTION_RELEASE_POLL {std::chrono::milliseconds(5)};
static constexpr timespan AGENT_SEND_TIMEOUT {std::chrono::seconds(10)};
static constexpr timespan AGENT_DEFAULT_CALL_WAIT {std::chrono::seconds(10)};
static constexpr int64_t AGENT_MAX_WAIT_MS {60000};
static constexpr int32_t AGENT_READ_CHUNK {4096};
static constexpr int32_t AGENT_ENVELOPE_RESERVE {4096};
static constexpr int32_t AGENT_MAX_EVENT_BYTES {64 * 1024};
static constexpr int32_t AGENT_MAX_MESSAGE_BYTES {4096};

// BuildTools/agent_release_guard.py finds this text in every binary that links the host; identity reports it too
static constexpr string_view AGENT_BUILD_MARKER {"FONLINE-AGENT-INTERFACE roles=" FO_AGENT_BUILD_ROLES ";"};
static constexpr int32_t AGENT_MAX_ACTOR_BYTES {4096};
static constexpr int32_t AGENT_MAX_REASON_BYTES {1024};
static constexpr int32_t AGENT_MAX_ID_BYTES {128};
static constexpr int32_t AGENT_MAX_NAME_BYTES {128};
static constexpr int32_t AGENT_DEFAULT_EVENT_LIMIT {100};
static constexpr int32_t AGENT_MAX_EVENT_LIMIT {500};
static constexpr int32_t AGENT_MAX_TOPIC_FILTERS {32};
static constexpr int32_t AGENT_MAX_PENDING_AUDIT_RECORDS {1024};
static constexpr int32_t AGENT_MAX_POLICY_REASON_BYTES {1024};
static constexpr timespan AGENT_RATE_WINDOW {std::chrono::minutes(1)};
static constexpr int32_t AGENT_LOG_TAIL_LINES {256};
static constexpr string_view AGENT_LOG_SCHEMA {R"({"type":"object","properties":{"limit":{"type":"integer","minimum":1,"maximum":256},"level":{"type":"string","enum":["info","warning","error"]}},"additionalProperties":false})"};
static constexpr string_view AGENT_SETTINGS_SCHEMA {R"({"type":"object","properties":{"prefix":{"type":"string"},"names":{"type":"array","items":{"type":"string"}}},"additionalProperties":false})"};

static constexpr int32_t AGENT_ERROR_PARSE {-32700};
static constexpr int32_t AGENT_ERROR_INVALID_REQUEST {-32600};
static constexpr int32_t AGENT_ERROR_METHOD_NOT_FOUND {-32601};
static constexpr int32_t AGENT_ERROR_INVALID_PARAMS {-32602};
static constexpr int32_t AGENT_ERROR_UNAUTHORIZED {-32001};
static constexpr int32_t AGENT_ERROR_QUEUE_FULL {-32002};
static constexpr int32_t AGENT_ERROR_FORBIDDEN {-32003};
static constexpr int32_t AGENT_ERROR_NOT_FOUND {-32004};
static constexpr int32_t AGENT_ERROR_AUDIT_FAILED {-32005};
static constexpr int32_t AGENT_ERROR_RATE_LIMITED {-32006};

static constexpr string_view AGENT_AUDIT_TOPIC {"app.audit"};

struct AgentHost::Request
{
    nlohmann::json Id {};
    nlohmann::json Params {};
};

static auto DumpJson(const nlohmann::json& value) -> string;
static auto MakeResult(const nlohmann::json& id, string_view result_json) -> string;
static auto MakeError(const nlohmann::json& id, int32_t code, string_view message) -> string;
static auto ParseJsonText(string_view text) -> nlohmann::json;
static auto IsValidRequestId(const nlohmann::json& id) -> bool;
static auto IsLoopbackAddress(uint32_t addr_net_order) -> bool;
static auto TokensEqual(string_view left, string_view right) noexcept -> bool;
static auto JsonStringView(const nlohmann::json& value) -> string_view;
static auto ReadUInt64(const nlohmann::json& params, string_view name, uint64_t& value) -> bool;
static auto ReadWait(const nlohmann::json& params, timespan& wait) -> bool;
static auto ReadScopeList(const nlohmann::json& value, AgentScope& scopes) -> bool;
static auto ValidateJsonValue(const nlohmann::json& value, const nlohmann::json& schema, const string& path, string& error) -> bool;
static auto JsonTypeMatches(const nlohmann::json& value, string_view type) -> bool;
static void MaskSecretValues(nlohmann::json& value, const vector<string>& key_tokens);
static auto ScopesToJson(AgentScope scopes) -> nlohmann::json;
static auto ScopeName(AgentScope scope) noexcept -> string_view;
static auto IsSingleScope(AgentScope scope) noexcept -> bool;
static auto ExecutionName(AgentExecution execution) noexcept -> string_view;
static auto OperationStatusName(AgentOperationStatus status) noexcept -> string_view;
static auto IsTerminalStatus(AgentOperationStatus status) noexcept -> bool;
static auto IsValidName(string_view name) noexcept -> bool;
static auto IsVisibleTopic(string_view topic, AgentScope scopes) noexcept -> bool;
static auto TopicMatches(string_view topic, const vector<string>& filters) noexcept -> bool;
static auto MakeUtcTimestamp() -> string;
static auto ClassifyLogMessage(logging::type type, string_view message) -> string_view;
static auto LogTypeToString(logging::type type) noexcept -> string_view;
static auto LogLevelRank(string_view level) noexcept -> int32_t;
static auto TrimText(string_view text) -> string_view;
static auto LimitText(string_view text, int32_t max_bytes) -> string_view;
static auto ContainsCaseInsensitive(string_view text, string_view needle) noexcept -> bool;
static auto ParseDescriptorObject(string_view subject, string_view descriptor_json) -> nlohmann::json;
static auto ReadDescriptorString(const nlohmann::json& descriptor, string_view subject, string_view key) -> string;
static auto ReadDescriptorBool(const nlohmann::json& descriptor, string_view subject, string_view key) -> bool;
static auto ReadDescriptorScope(const nlohmann::json& descriptor, string_view subject) -> AgentScope;

auto ParseAgentScopes(string_view text) -> AgentScope
{
    AgentScope scopes {AgentScope::None};

    for (string_view rest {text}; !rest.empty();) {
        size_t separator {rest.find(',')};
        string_view name {TrimText(rest.substr(0, separator))};
        rest = separator == string_view::npos ? string_view {} : rest.substr(separator + 1);

        if (name.empty()) {
            continue;
        }

        string lower_name {strex(name).lower()};

        if (lower_name == "all") {
            scopes = AgentScope::All;
        }
        else if (lower_name == "observe") {
            scopes = combine_enum(scopes, AgentScope::Observe);
        }
        else if (lower_name == "control") {
            scopes = combine_enum(scopes, AgentScope::Control);
        }
        else if (lower_name == "develop") {
            scopes = combine_enum(scopes, AgentScope::Develop);
        }
        else if (lower_name == "operate") {
            scopes = combine_enum(scopes, AgentScope::Operate);
        }
        else {
            throw AgentInterfaceException("Unknown agent scope", name);
        }
    }

    return scopes;
}

auto FormatAgentScopes(AgentScope scopes) -> string
{
    string result {};

    for (AgentScope scope : {AgentScope::Observe, AgentScope::Control, AgentScope::Develop, AgentScope::Operate}) {
        if (is_enum_set(scopes, scope)) {
            if (!result.empty()) {
                result += ',';
            }

            result += ScopeName(scope);
        }
    }

    return result.empty() ? string {"none"} : result;
}

auto IntersectAgentScopes(AgentScope left, AgentScope right) noexcept -> AgentScope
{
    return exclude_enum(left, exclude_enum(AgentScope::All, right));
}

auto IsAgentScopeSubset(AgentScope scopes, AgentScope container) noexcept -> bool
{
    return exclude_enum(scopes, container) == AgentScope::None;
}

auto MakeAgentHostConfig(const GlobalSettings& settings, string_view app_role, string_view app_name) -> AgentHostConfig
{
    FO_TRACE_ZONE(Engine);

    AgentHostConfig config {};
    config.AppRole = string {app_role};
    config.AppName = string {app_name};
    config.EmbeddedIndex = settings.Agent.EmbeddedIndex;
    config.EngineVersion = FO_ENGINE_VERSION;
    config.ProjectVersion = settings.Common.GameVersion;
    config.Host = settings.Agent.Host;
    config.AuditEveryCall = settings.Agent.AuditEveryCall;
    config.SecretKeyTokens = settings.Common.SecretSettingTokens;
    config.SecretKeyTokens.emplace_back(SettingNames::DataBase_Storage);
    config.MaxConnections = settings.Agent.MaxConnections;
    config.OperateCallsPerMinute = settings.Agent.OperateCallsPerMinute;

    if (config.EmbeddedIndex < 0) {
        throw AgentInterfaceException("Agent.EmbeddedIndex must not be negative", config.EmbeddedIndex);
    }

    // Embedded clients share the server settings, so a fixed port would collide without the per-index offset
    if (settings.Agent.Port != 0) {
        int64_t port {int64_t {settings.Agent.Port} + int64_t {config.EmbeddedIndex}};

        if (settings.Agent.Port < 0 || port > std::numeric_limits<uint16_t>::max()) {
            throw AgentInterfaceException("Agent.Port plus the index of the embedded client is not a valid port", settings.Agent.Port, config.EmbeddedIndex);
        }

        config.Port = numeric_cast<uint16_t>(port);
    }

    config.ScopeCap = AgentScope::None;

    for (const string& scopes : settings.Agent.Scopes) {
        config.ScopeCap = combine_enum(config.ScopeCap, ParseAgentScopes(scopes));
    }

    for (const string& entry : settings.Agent.Tokens) {
        // The secret goes last so that it may contain colons; errors name only the label
        size_t label_end {entry.find(':')};
        size_t scopes_end {label_end != string::npos ? entry.find(':', label_end + 1) : string::npos};
        string label {entry.substr(0, label_end != string::npos ? label_end : 0)};

        if (scopes_end == string::npos) {
            throw AgentInterfaceException("Agent.Tokens entry must be 'label:scope,scope:secret'", label);
        }

        AgentToken token {};
        token.Label = label;

        try {
            token.Scopes = ParseAgentScopes(string_view {entry}.substr(label_end + 1, scopes_end - label_end - 1));
        }
        catch (const AgentInterfaceException&) {
            // An entry without scopes holds a part of its secret in this place
            throw AgentInterfaceException("Agent.Tokens entry names an unknown scope, it must be 'label:scope,scope:secret'", label);
        }

        token.Secret = entry.substr(scopes_end + 1);
        config.Tokens.emplace_back(std::move(token));
    }

    if (!settings.Agent.EndpointDir.empty()) {
        string endpoint_dir {fs::make_writable_path(settings.Common.UserWritablePath, settings.Agent.EndpointDir)};
        string role_name {strex(app_role).lower()};
        string file_name {strex("{}-{}", role_name, platform::get_current_process_id_str()).str()};

        if (config.EmbeddedIndex != 0) {
            file_name += strex("-{}", config.EmbeddedIndex).str();
        }

        config.EndpointFile = strex(endpoint_dir).combine_path(file_name + ".json").str();
    }

    if (!settings.Agent.AuditFile.empty()) {
        config.AuditFile = fs::make_writable_path(settings.Common.UserWritablePath, settings.Agent.AuditFile);
    }

    return config;
}

void RegisterAgentAppTools(AgentHost& host, ptr<const GlobalSettings> settings, AgentScope quit_scope, function<void()> quit)
{
    FO_TRACE_ZONE(Core);

    AgentToolDesc settings_desc {};
    settings_desc.Name = "app.settings";
    settings_desc.Title = "Application settings";
    settings_desc.Description = "Current setting values by full name, all or those starting with prefix or listed in names; values of DataBase.Storage and names like Common.SecretSettingTokens read ***";
    settings_desc.Group = "app";
    settings_desc.InputSchemaJson = AGENT_SETTINGS_SCHEMA;
    settings_desc.Scope = AgentScope::Observe;
    settings_desc.Execution = AgentExecution::MainLoop;
    settings_desc.ReadOnly = true;
    settings_desc.Idempotent = true;

    host.RegisterTool(std::move(settings_desc), [settings](const AgentCall& call) -> optional<AgentToolResult> {
        nlohmann::json args {};
        args = ParseJsonText(call.ArgumentsJson);
        string prefix {};
        vector<string> names {};

        if (args.is_object()) {
            if (auto it {args.find("prefix")}; it != args.end() && it->is_string()) {
                prefix = string {JsonStringView(*it)};
            }

            if (auto it {args.find("names")}; it != args.end() && it->is_array()) {
                for (const auto& name : *it) {
                    names.emplace_back(JsonStringView(name));
                }
            }
        }

        map<string, string> texts {settings->CollectSettingTexts()};
        nlohmann::json values {};
        values = nlohmann::json::object();
        nlohmann::json unknown {};
        unknown = nlohmann::json::array();

        if (!names.empty()) {
            for (const string& name : names) {
                if (auto it {texts.find(name)}; it != texts.end()) {
                    values[name.c_str()] = it->second;
                }
                else {
                    unknown.push_back(name);
                }
            }
        }
        else {
            for (const auto& [name, text] : texts) {
                if (string_view {name}.starts_with(prefix)) {
                    values[name.c_str()] = text;
                }
            }
        }

        nlohmann::json result {};
        result["settings"] = std::move(values);
        result["unknown"] = std::move(unknown);

        return AgentToolResult {.Success = true, .ResultJson = DumpJson(result), .Error = {}};
    });

    // A role whose build cap lacks the quit scope keeps running without the tool instead of refusing to start
    if (!quit || !IsAgentScopeSubset(quit_scope, host.GetBuildScopeCap())) {
        return;
    }

    AgentToolDesc quit_desc {};
    quit_desc.Name = "app.quit";
    quit_desc.Title = "Quit application";
    quit_desc.Description = "Requests the ordinary shutdown of this application; the call completes before the application stops";
    quit_desc.Group = "app";
    quit_desc.Scope = quit_scope;
    quit_desc.Execution = AgentExecution::MainLoop;
    quit_desc.Destructive = true;
    quit_desc.SupportsDryRun = true;

    host.RegisterTool(std::move(quit_desc), [quit = std::move(quit)](const AgentCall& call) -> optional<AgentToolResult> {
        if (!call.DryRun) {
            quit();
        }

        nlohmann::json result {};
        result["quitRequested"] = !call.DryRun;
        result["dryRun"] = call.DryRun;

        return AgentToolResult {.Success = true, .ResultJson = DumpJson(result), .Error = {}};
    });
}

auto ParseAgentToolDesc(string_view name, string_view descriptor_json, AgentExecution execution) -> AgentToolDesc
{
    nlohmann::json descriptor {};
    descriptor = ParseDescriptorObject(name, descriptor_json);

    for (const auto& [key, value] : descriptor.items()) {
        ignore_unused(value);

        if (key != "title" && key != "description" && key != "group" && key != "inputSchema" && key != "scope" && key != "readOnly" && key != "destructive" && key != "idempotent" && key != "supportsDryRun") {
            throw AgentInterfaceException("Agent tool descriptor has an unknown key", name, key);
        }
    }

    AgentToolDesc desc {};
    desc.Name = string {name};
    desc.Title = ReadDescriptorString(descriptor, name, "title");
    desc.Description = ReadDescriptorString(descriptor, name, "description");
    desc.Group = ReadDescriptorString(descriptor, name, "group");
    desc.Scope = ReadDescriptorScope(descriptor, name);
    desc.Execution = execution;
    desc.ReadOnly = ReadDescriptorBool(descriptor, name, "readOnly");
    desc.Destructive = ReadDescriptorBool(descriptor, name, "destructive");
    desc.Idempotent = ReadDescriptorBool(descriptor, name, "idempotent");
    desc.SupportsDryRun = ReadDescriptorBool(descriptor, name, "supportsDryRun");

    if (auto it {descriptor.find("inputSchema")}; it != descriptor.end()) {
        if (!it->is_object()) {
            throw AgentInterfaceException("Agent tool input schema must be a JSON object", name);
        }

        desc.InputSchemaJson = DumpJson(*it);
    }

    return desc;
}

auto ParseAgentResourceDesc(string_view uri, string_view descriptor_json) -> AgentResourceDesc
{
    nlohmann::json descriptor {};
    descriptor = ParseDescriptorObject(uri, descriptor_json);

    for (const auto& [key, value] : descriptor.items()) {
        ignore_unused(value);

        if (key != "name" && key != "description" && key != "scope") {
            throw AgentInterfaceException("Agent resource descriptor has an unknown key", uri, key);
        }
    }

    AgentResourceDesc desc {};
    desc.Uri = string {uri};
    desc.Name = ReadDescriptorString(descriptor, uri, "name");
    desc.Description = ReadDescriptorString(descriptor, uri, "description");
    desc.Scope = ReadDescriptorScope(descriptor, uri);

    return desc;
}

AgentHost::AgentHost(AgentScope build_scope_cap) :
    _buildScopeCap {build_scope_cap}
{
    // Observation is the baseline every role exposes, so the built-in identity and status tools are always present
    if (!is_enum_set(_buildScopeCap, AgentScope::Observe)) {
        throw AgentInterfaceException("Agent build scope cap must include observe", FormatAgentScopes(_buildScopeCap));
    }

    _scopeCap = _buildScopeCap;

    RegisterBuiltinTools();
}

AgentHost::~AgentHost()
{
    safe_call([this] { Stop(); });

    // The threads work with the fields of the host, so one that a failed stop has left is waited for here
    safe_call([this] {
        if (_acceptThread.joinable()) {
            _acceptThread.join();
        }
    });
    safe_call([this] {
        if (_workerThread.joinable()) {
            _workerThread.join();
        }
    });
}

auto AgentHost::IsRunning() const noexcept -> bool
{
    return _running.load(std::memory_order_acquire);
}

auto AgentHost::GetPort() const noexcept -> uint16_t
{
    return _port.load(std::memory_order_acquire);
}

auto AgentHost::GetScopeCap() const noexcept -> AgentScope
{
    return _scopeCap;
}

auto AgentHost::GetInstanceId() const -> string
{
    return _config.InstanceId;
}

auto AgentHost::GetStatusJson() const -> string
{
    nlohmann::json status {};
    status["running"] = _running.load(std::memory_order_acquire);
    status["host"] = string_view {_config.Host};
    status["port"] = _port.load(std::memory_order_acquire);
    status["uptimeMs"] = _started ? (nanotime::now() - _startTime).milliseconds() : 0;

    scoped_lock locker {_locker};

    int32_t running_operations {};

    for (const auto& operation : _operations | std::views::values) {
        if (operation->Status == AgentOperationStatus::Running) {
            running_operations++;
        }
    }

    status["ready"] = _ready;
    status["readyDetail"] = string_view {_readyDetail};
    status["connections"] = CountLiveConnectionsLocked();
    status["maxConnections"] = _config.MaxConnections;
    status["queuedMainLoop"] = _mainLoopQueue.size();
    status["queuedWorker"] = _workerQueue.size();
    status["runningOperations"] = running_operations;
    status["maxQueuedOperations"] = _config.MaxQueuedOperations;
    status["maxRunningOperations"] = _config.MaxRunningOperations;
    status["tools"] = _tools.size();
    status["resources"] = _resources.size();
    status["latestEventSeq"] = _nextEventSeq;
    status["events"] = _events.size();
    status["maxEvents"] = _config.MaxEvents;
    status["lastError"] = string_view {_lastError};

    return DumpJson(status);
}

auto AgentHost::IsCancelRequested(uint64_t operation_id) const -> bool
{
    if (_stopRequested.load(std::memory_order_acquire)) {
        return true;
    }

    scoped_lock locker {_locker};

    auto it {_operations.find(operation_id)};

    // A handler polling for cancellation stops as well once its operation has already ended
    return it == _operations.end() || it->second->CancelRequested || IsTerminalStatus(it->second->Status);
}

auto AgentHost::GetCallInfoJson(uint64_t operation_id) const -> string
{
    AgentCall call {};

    {
        scoped_lock locker {_locker};

        auto it {_operations.find(operation_id)};

        if (it == _operations.end()) {
            throw AgentInterfaceException("Agent operation is unknown or no longer retained", operation_id);
        }

        call = it->second->Call;
    }

    nlohmann::json info {};
    info["operationId"] = call.OperationId;
    info["tool"] = string_view {call.ToolName};
    info["arguments"] = ParseJsonText(call.ArgumentsJson);
    info["actor"] = call.ActorJson.empty() ? nlohmann::json {} : ParseJsonText(call.ActorJson);
    info["reason"] = string_view {call.Reason};
    info["token"] = string_view {call.TokenLabel};
    info["dryRun"] = call.DryRun;

    return DumpJson(info);
}

void AgentHost::RegisterTool(AgentToolDesc desc, AgentToolHandler handler)
{
    if (!IsValidName(desc.Name)) {
        throw AgentInterfaceException("Agent tool name is invalid", desc.Name);
    }

    if (!handler) {
        throw AgentInterfaceException("Agent tool handler is empty", desc.Name);
    }

    if (!IsSingleScope(desc.Scope)) {
        throw AgentInterfaceException("Agent tool must require exactly one scope", desc.Name, FormatAgentScopes(desc.Scope));
    }

    // The build cap is the release guarantee: a role built without a scope cannot carry tools that need it
    if (!IsAgentScopeSubset(desc.Scope, _buildScopeCap)) {
        throw AgentInterfaceException("Agent tool scope exceeds the build scope cap", desc.Name, FormatAgentScopes(desc.Scope), FormatAgentScopes(_buildScopeCap));
    }

    // A tool without a schema takes an empty object. The type key is filled in below
    nlohmann::json schema {};
    schema = nlohmann::json::object();

    if (!desc.InputSchemaJson.empty()) {
        schema = ParseJsonText(desc.InputSchemaJson);
    }

    if (!schema.is_object()) {
        throw AgentInterfaceException("Agent tool input schema must be a JSON object", desc.Name);
    }

    if (auto type_it {schema.find("type")}; type_it != schema.end() && (!type_it->is_string() || JsonStringView(*type_it) != "object")) {
        throw AgentInterfaceException("Agent tool input schema must describe an object", desc.Name);
    }

    schema["type"] = "object";
    desc.InputSchemaJson = DumpJson(schema);

    auto entry {safe_alloc::make_unique<ToolEntry>()};
    entry->Desc = std::move(desc);
    entry->Handler = std::move(handler);

    scoped_lock locker {_locker};

    if (_tools.contains(entry->Desc.Name)) {
        throw AgentInterfaceException("Agent tool is already registered", entry->Desc.Name);
    }

    string name {entry->Desc.Name};
    _toolOrder.emplace_back(name);
    _tools.emplace(std::move(name), std::move(entry));
}

void AgentHost::RegisterResource(AgentResourceDesc desc)
{
    if (desc.Uri.empty() || numeric_cast<int32_t>(desc.Uri.size()) > AGENT_MAX_NAME_BYTES * 2 || desc.Uri.find("://") == string::npos) {
        throw AgentInterfaceException("Agent resource URI is invalid", desc.Uri);
    }

    if (!IsSingleScope(desc.Scope) || !IsAgentScopeSubset(desc.Scope, _buildScopeCap)) {
        throw AgentInterfaceException("Agent resource scope is invalid or exceeds the build scope cap", desc.Uri, FormatAgentScopes(desc.Scope));
    }

    auto entry {safe_alloc::make_unique<ResourceEntry>()};
    entry->Desc = std::move(desc);

    scoped_lock locker {_locker};

    if (_resources.contains(entry->Desc.Uri)) {
        throw AgentInterfaceException("Agent resource is already registered", entry->Desc.Uri);
    }

    string uri {entry->Desc.Uri};
    _resourceOrder.emplace_back(uri);
    _resources.emplace(std::move(uri), std::move(entry));
}

void AgentHost::SetAuditHandler(AgentAuditHandler handler)
{
    // Connection threads read the handler without a lock, so it is fixed before they start
    if (_started) {
        throw AgentInterfaceException("Agent audit handler must be set before the host starts");
    }

    _auditHandler = std::move(handler);
}

void AgentHost::SetCallPolicy(AgentCallPolicy policy)
{
    // Connection threads read the policy without a lock, so it is fixed before they start
    if (_started) {
        throw AgentInterfaceException("Agent call policy must be set before the host starts");
    }

    _callPolicy = std::move(policy);
}

void AgentHost::SetMainLoopWakeup(AgentMainLoopWakeup wakeup)
{
    // Connection threads read the wakeup without a lock, so it is fixed before they start
    if (_started) {
        throw AgentInterfaceException("Agent main loop wakeup must be set before the host starts");
    }

    _mainLoopWakeup = std::move(wakeup);
}

void AgentHost::Start(AgentHostConfig config)
{
    FO_TRACE_ZONE(Network);

    if (_started) {
        throw AgentInterfaceException("Agent host is already started", _config.AppRole, _port.load(std::memory_order_acquire));
    }

    // A replaced handle would leave its thread alone with this host
    FO_VERIFY_AND_THROW(!_acceptThread.joinable(), "Agent host cannot start while its accept thread still runs");
    FO_VERIFY_AND_THROW(!_workerThread.joinable(), "Agent host cannot start while its worker thread still runs");

    if (!is_enum_set(config.ScopeCap, AgentScope::Observe)) {
        throw AgentInterfaceException("Agent runtime scope cap must include observe", FormatAgentScopes(config.ScopeCap));
    }

    if (config.EmbeddedIndex < 0) {
        throw AgentInterfaceException("Agent embedded index must not be negative", config.EmbeddedIndex);
    }

    if (config.MaxConnections <= 0 || config.MaxQueuedOperations <= 0 || config.MaxRunningOperations <= 0 || config.MaxEvents <= 0 || config.MaxRetainedOperations <= 0) {
        throw AgentInterfaceException("Agent host limits must be positive", config.MaxConnections, config.MaxQueuedOperations, config.MaxRunningOperations, config.MaxEvents, config.MaxRetainedOperations);
    }

    if (config.OperateCallsPerMinute < 0) {
        throw AgentInterfaceException("Agent operate rate limit must not be negative", config.OperateCallsPerMinute);
    }

    for (const AgentToken& token : config.Tokens) {
        if (token.Label.empty() || token.Secret.empty() || token.Scopes == AgentScope::None) {
            throw AgentInterfaceException("Agent token needs a label, a secret and at least one scope", token.Label);
        }
    }

    if (config.Host.empty()) {
        config.Host = "127.0.0.1";
    }

    if (!net_sockets::startup()) {
        throw AgentInterfaceException("Agent host cannot initialize sockets", net_sockets::last_error_text());
    }

    optional<uint32_t> address {net_sockets::resolve_ipv4(config.Host)};

    if (!address.has_value()) {
        throw AgentInterfaceException("Agent host cannot resolve the address", config.Host);
    }

    // Without tokens every peer gets the whole cap, so beyond loopback it would be an open control channel
    if (config.Tokens.empty() && !IsLoopbackAddress(*address)) {
        throw AgentInterfaceException("Agent host on a non-loopback address requires tokens", config.Host);
    }

    if (config.InstanceId.empty()) {
        random_generator generator {};
        config.InstanceId = strex("{:016x}", generator.next()).str();
    }

    string bind_address {net_sockets::ipv4_to_string(*address)};

    if (!_server.listen(bind_address, config.Port, 8, true)) {
        throw AgentInterfaceException("Agent host cannot listen", bind_address, config.Port, net_sockets::last_error_text());
    }

    _config = std::move(config);
    _scopeCap = IntersectAgentScopes(_buildScopeCap, _config.ScopeCap);
    _port.store(_server.local_port(), std::memory_order_release);
    _startTime = nanotime::now();
    _stopRequested.store(false, std::memory_order_release);
    _started = true;
    _running.store(true, std::memory_order_release);

    // Stop releases whatever part of the start succeeded, so a failed endpoint file, log hook or thread start leaves
    // no bound port, waiting thread or running state behind, and the host can be started again
    auto stop_on_fail {scope_fail([this]() noexcept {
        safe_call([this] { Stop(); });
        _started = false;
    })};

    WriteEndpointFile();
    RegisterLogCallback();

    nlohmann::json lifecycle {};
    lifecycle["state"] = "started";
    lifecycle["port"] = _port.load(std::memory_order_acquire);
    AppendEvent("app.lifecycle", DumpJson(lifecycle));

    _workerThread = run_thread("AgentWorker", [this] { RunWorker(); });
    _acceptThread = run_thread("AgentAccept", [this] { AcceptConnections(); });
}

void AgentHost::SetReady(bool ready, string_view detail)
{
    nlohmann::json lifecycle {};
    lifecycle["state"] = ready ? "ready" : "notReady";
    lifecycle["detail"] = LimitText(detail, AGENT_MAX_MESSAGE_BYTES);

    {
        scoped_lock locker {_locker};

        _ready = ready;
        _readyDetail = string {LimitText(detail, AGENT_MAX_MESSAGE_BYTES)};
        AppendEventLocked("app.lifecycle", DumpJson(lifecycle));
    }

    _signal.notify_all();
}

void AgentHost::PublishResource(string_view uri, string_view json)
{
    nlohmann::json value {};
    value = ParseJsonText(json);

    if (value.is_discarded()) {
        throw AgentInterfaceException("Agent resource content is not valid JSON", uri);
    }

    string compact {DumpJson(value)};

    if (numeric_cast<int32_t>(compact.size()) > MAX_LINE_BYTES - AGENT_ENVELOPE_RESERVE) {
        throw AgentInterfaceException("Agent resource content exceeds the size limit", uri, compact.size());
    }

    {
        scoped_lock locker {_locker};

        auto it {_resources.find(string {uri})};

        if (it == _resources.end()) {
            throw AgentInterfaceException("Agent resource is not registered", uri);
        }

        _nextResourceSeq++;
        it->second->Seq = _nextResourceSeq;
        it->second->Json = std::move(compact);
    }

    // Readers waiting for a newer version of this resource wake on the shared signal
    _signal.notify_all();
}

void AgentHost::PushEvent(string_view topic, string_view data_json)
{
    if (!IsValidName(topic)) {
        throw AgentInterfaceException("Agent event topic is invalid", topic);
    }

    nlohmann::json value {};
    value = ParseJsonText(data_json);

    if (value.is_discarded()) {
        throw AgentInterfaceException("Agent event data is not valid JSON", topic);
    }

    string compact {DumpJson(value)};

    if (numeric_cast<int32_t>(compact.size()) > AGENT_MAX_EVENT_BYTES) {
        throw AgentInterfaceException("Agent event data exceeds the size limit", topic, compact.size());
    }

    AppendEvent(topic, compact);
}

void AgentHost::ReportProgress(uint64_t operation_id, float64_t progress, string_view message)
{
    {
        scoped_lock locker {_locker};

        if (operation_id == 0 || operation_id > _nextOperationId) {
            throw AgentInterfaceException("Agent operation is unknown", operation_id);
        }

        auto it {_operations.find(operation_id)};

        // Progress after the terminal outcome adds nothing, the peer already has the final state
        if (it == _operations.end() || it->second->Status != AgentOperationStatus::Running) {
            return;
        }

        Operation& operation {*it->second};
        operation.Progress = std::clamp(progress, 0.0, 1.0);
        operation.ProgressMessage = string {LimitText(message, AGENT_MAX_MESSAGE_BYTES)};

        nlohmann::json data {};
        data["operationId"] = operation_id;
        data["tool"] = string_view {operation.Call.ToolName};
        data["progress"] = operation.Progress;
        data["message"] = string_view {operation.ProgressMessage};
        AppendEventLocked("operation.progress", DumpJson(data));
    }

    _signal.notify_all();
}

void AgentHost::CompleteOperation(uint64_t operation_id, AgentToolResult result)
{
    {
        scoped_lock locker {_locker};

        if (operation_id == 0 || operation_id > _nextOperationId) {
            throw AgentInterfaceException("Agent operation is unknown", operation_id);
        }
    }

    bool finished {FinishOperation(operation_id, std::move(result), false)};

    // Only a stopping host ends a running operation on its own; otherwise a second completion is a caller bug
    if (!finished && !_stopRequested.load(std::memory_order_acquire)) {
        throw AgentInterfaceException("Agent operation is already finished", operation_id);
    }
}

void AgentHost::CancelOperation(uint64_t operation_id, string_view message)
{
    {
        scoped_lock locker {_locker};

        if (operation_id == 0 || operation_id > _nextOperationId) {
            throw AgentInterfaceException("Agent operation is unknown", operation_id);
        }

        auto it {_operations.find(operation_id)};
        bool unrequested {it != _operations.end() && !IsTerminalStatus(it->second->Status) && !it->second->CancelRequested};

        // Cancelled tells the peer its own request stopped the work, so a tool that gives up by itself fails instead
        if (unrequested && !_stopRequested.load(std::memory_order_acquire)) {
            throw AgentInterfaceException("Agent operation was not asked to cancel", operation_id);
        }
    }

    bool finished {FinishOperation(operation_id, AgentToolResult {.Success = false, .ResultJson = {}, .Error = string {message}}, true)};

    if (!finished && !_stopRequested.load(std::memory_order_acquire)) {
        throw AgentInterfaceException("Agent operation is already finished", operation_id);
    }
}

void AgentHost::DispatchMainLoop()
{
    DeliverAuditRecords();

    uint64_t operation_id {};
    AgentCall call {};
    nptr<ToolEntry> tool {};

    while (TakeQueuedOperation(AgentExecution::MainLoop, operation_id, call, tool)) {
        RunOperation(operation_id, call, *tool, true);
    }
}

void AgentHost::Stop()
{
    FO_TRACE_ZONE(Network);

    if (!_started || !_running.load(std::memory_order_acquire)) {
        return;
    }

    _stopRequested.store(true, std::memory_order_release);
    UnregisterLogCallback();

    // Waiters check the stop flag under the lock, so taking it once orders the flag before the wake
    {
        scoped_lock locker {_locker};
    }

    _signal.notify_all();

    if (_acceptThread.joinable()) {
        _acceptThread.join();
    }

    ReapConnections(true);

    if (_workerThread.joinable()) {
        _workerThread.join();
    }

    _server.close();
    _running.store(false, std::memory_order_release);

    FailUnfinishedOperations("Agent host stopped");
    RemoveEndpointFile();
}

void AgentHost::AcceptConnections()
{
    try {
        while (!_stopRequested.load(std::memory_order_acquire)) {
            ReapConnections(false);

            if (!_server.can_accept(AGENT_POLL_TIMEOUT)) {
                continue;
            }

            tcp_socket socket {_server.accept()};

            if (!socket.is_valid() || !socket.set_nonblocking(true)) {
                SetLastError(strex("Agent accept failed: {}", net_sockets::last_error_text()));
                socket.close();
                continue;
            }

            auto connection {safe_alloc::make_unique<Connection>()};
            connection->Socket = std::move(socket);
            ptr<Connection> connection_ptr {connection.as_ptr()};
            bool accepted {};

            {
                unique_lock locker {_locker};

                // A peer that closed just before reconnecting holds its slot until its thread sees the close; threads
                // mark themselves finished without the lock, so the wait rechecks them in short slices
                nanotime release_deadline {nanotime::now() + AGENT_CONNECTION_RELEASE_WAIT};

                while (CountLiveConnectionsLocked() >= _config.MaxConnections && !_stopRequested.load(std::memory_order_acquire) && nanotime::now() < release_deadline) {
                    nanotime slice_end {std::min(release_deadline, nanotime::now() + AGENT_CONNECTION_RELEASE_POLL)};
                    _signal.wait_until(locker, slice_end.value());
                }

                if (CountLiveConnectionsLocked() < _config.MaxConnections) {
                    _connections.emplace_back(std::move(connection));
                    accepted = true;
                }
            }

            if (!accepted) {
                (void)SendResponse(connection_ptr->Socket, MakeError(nullptr, AGENT_ERROR_QUEUE_FULL, "Too many agent connections"));
                connection_ptr->Socket.close();
                continue;
            }

            connection_ptr->Thread = run_thread("AgentConnection", [this, connection_ptr] { ServeConnection(connection_ptr); });
        }
    }
    catch (const std::exception& ex) {
        SetLastError(ex.what());
        exceptions::report_and_continue(ex);
    }
}

int32_t AgentHost::CountLiveConnectionsLocked() const
{
    int32_t live {};

    for (const auto& connection : _connections) {
        if (!connection->Finished.load(std::memory_order_acquire)) {
            live++;
        }
    }

    return live;
}

void AgentHost::ReapConnections(bool all)
{
    vector<unique_ptr<Connection>> finished {};

    {
        scoped_lock locker {_locker};

        for (auto it {_connections.begin()}; it != _connections.end();) {
            if (all || (*it)->Finished.load(std::memory_order_acquire)) {
                finished.emplace_back(std::move(*it));
                it = _connections.erase(it);
            }
            else {
                ++it;
            }
        }
    }

    for (auto& connection : finished) {
        if (connection->Thread.joinable()) {
            connection->Thread.join();
        }
    }
}

void AgentHost::ServeConnection(ptr<Connection> connection)
{
    try {
        Session session {};
        string input {};

        while (!_stopRequested.load(std::memory_order_acquire) && connection->Socket.is_valid()) {
            if (!connection->Socket.can_read(AGENT_POLL_TIMEOUT)) {
                continue;
            }

            array<uint8_t, AGENT_READ_CHUNK> buffer {};
            int32_t received {connection->Socket.receive(span<uint8_t> {buffer.data(), buffer.size()})};

            if (received == 0) {
                break;
            }

            if (received < 0) {
                if (net_sockets::last_recv_was_would_block()) {
                    continue;
                }

                SetLastError(strex("Agent read failed: {}", net_sockets::last_error_text()));
                break;
            }

            input.append(span_to_string(const_span<uint8_t> {buffer.data(), numeric_cast<size_t>(received)}));

            if (!ProcessInput(connection->Socket, input, session)) {
                break;
            }
        }
    }
    catch (const std::exception& ex) {
        SetLastError(ex.what());
        exceptions::report_and_continue(ex);
    }

    connection->Socket.close();
    connection->Finished.store(true, std::memory_order_release);
}

auto AgentHost::ProcessInput(tcp_socket& socket, string& input, Session& session) -> bool
{
    size_t max_line_bytes {numeric_cast<size_t>(MAX_LINE_BYTES)};

    while (true) {
        size_t line_end {input.find('\n')};

        if (line_end == string::npos) {
            break;
        }

        if (line_end > max_line_bytes) {
            break;
        }

        string line {input.substr(0, line_end)};
        input.erase(0, line_end + 1);

        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }

        string response {HandleLine(line, session)};

        if (!SendResponse(socket, response)) {
            return false;
        }
    }

    if (input.size() > max_line_bytes) {
        SetLastError(strex("Agent request exceeded {} bytes; connection closed", MAX_LINE_BYTES));
        (void)SendResponse(socket, MakeError(nullptr, AGENT_ERROR_INVALID_REQUEST, "Request too large"));
        return false;
    }

    return true;
}

auto AgentHost::SendResponse(tcp_socket& socket, string_view response) -> bool
{
    string line {response};
    line += '\n';

    const_span<uint8_t> remaining {make_const_span(line.data(), line.size())};
    nanotime deadline {nanotime::now() + AGENT_SEND_TIMEOUT};

    while (!remaining.empty()) {
        if (_stopRequested.load(std::memory_order_acquire)) {
            return false;
        }

        if (nanotime::now() >= deadline) {
            SetLastError("Agent response was not consumed before the send timeout; connection closed");
            return false;
        }

        int32_t sent {socket.send(remaining)};

        if (sent > 0) {
            remaining = remaining.subspan(numeric_cast<size_t>(sent));
            continue;
        }

        if (sent < 0 && net_sockets::last_recv_was_would_block()) {
            (void)socket.can_write(AGENT_POLL_TIMEOUT);
            continue;
        }

        SetLastError(strex("Agent write failed: {}", net_sockets::last_error_text()));
        return false;
    }

    return true;
}

auto AgentHost::HandleLine(string_view line, Session& session) -> string
{
    FO_TRACE_ZONE(Network);

    nlohmann::json message {};
    message = ParseJsonText(line);

    if (message.is_discarded()) {
        return MakeError(nullptr, AGENT_ERROR_PARSE, "Parse error");
    }

    if (!message.is_object()) {
        return MakeError(nullptr, AGENT_ERROR_INVALID_REQUEST, "Invalid request");
    }

    Request request {};

    if (auto id_it {message.find("id")}; id_it != message.end()) {
        request.Id = *id_it;
    }

    if (!IsValidRequestId(request.Id)) {
        return MakeError(nullptr, AGENT_ERROR_INVALID_REQUEST, "Invalid request");
    }

    auto jsonrpc_it {message.find("jsonrpc")};
    auto method_it {message.find("method")};
    auto params_it {message.find("params")};
    bool valid_jsonrpc {jsonrpc_it != message.end() && jsonrpc_it->is_string() && JsonStringView(*jsonrpc_it) == "2.0"};
    bool valid_method {method_it != message.end() && method_it->is_string() && !JsonStringView(*method_it).empty()};
    bool valid_params {params_it == message.end() || params_it->is_object()};

    if (!valid_jsonrpc || !valid_method || !valid_params) {
        return MakeError(request.Id, AGENT_ERROR_INVALID_REQUEST, "Invalid request");
    }

    request.Params = params_it != message.end() ? *params_it : nlohmann::json::object();
    string_view method {JsonStringView(*method_it)};

    if (method == "initialize") {
        return HandleInitialize(request, session);
    }

    if (!session.Initialized) {
        return MakeError(request.Id, AGENT_ERROR_UNAUTHORIZED, "Not initialized");
    }

    if (method == "ping") {
        return MakeResult(request.Id, R"({"ok":true})");
    }

    if (method == "status") {
        return MakeResult(request.Id, GetStatusJson());
    }

    if (method == "tools/list") {
        return HandleToolsList(request, session);
    }

    if (method == "tools/call") {
        return HandleToolsCall(request, session);
    }

    if (method == "operations/get") {
        return HandleOperationsGet(request, session);
    }

    if (method == "operations/cancel") {
        return HandleOperationsCancel(request, session);
    }

    if (method == "resources/list") {
        return HandleResourcesList(request, session);
    }

    if (method == "resources/read") {
        return HandleResourcesRead(request, session);
    }

    if (method == "events/read") {
        return HandleEventsRead(request, session);
    }

    return MakeError(request.Id, AGENT_ERROR_METHOD_NOT_FOUND, "Method not found");
}

auto AgentHost::HandleInitialize(const Request& request, Session& session) -> string
{
    const nlohmann::json& params {request.Params};
    auto version_it {params.find("protocolVersion")};

    if (version_it == params.end() || !version_it->is_string() || JsonStringView(*version_it) != PROTOCOL_VERSION) {
        return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, strex("Unsupported protocol version, expected {}", PROTOCOL_VERSION));
    }

    AgentScope granted {_scopeCap};
    string token_label {"loopback"};

    if (!_config.Tokens.empty()) {
        auto token_it {params.find("token")};
        string_view token {token_it != params.end() && token_it->is_string() ? JsonStringView(*token_it) : string_view {}};
        nptr<const AgentToken> matched {};

        // Every configured token is compared, so the reply time does not reveal which one matched
        for (const AgentToken& candidate : _config.Tokens) {
            if (TokensEqual(token, candidate.Secret) && !matched) {
                matched = &candidate;
            }
        }

        if (!matched) {
            session = {};
            SetLastError("Agent initialize rejected: invalid token");
            return MakeError(request.Id, AGENT_ERROR_UNAUTHORIZED, "Unauthorized");
        }

        granted = IntersectAgentScopes(matched->Scopes, _scopeCap);
        token_label = matched->Label;
    }

    if (auto scopes_it {params.find("scopes")}; scopes_it != params.end() && !scopes_it->is_null()) {
        AgentScope requested {};

        if (!ReadScopeList(*scopes_it, requested)) {
            return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "Invalid scopes");
        }

        granted = IntersectAgentScopes(granted, requested);
    }

    session.Initialized = true;
    session.Scopes = granted;
    session.TokenLabel = std::move(token_label);

    nlohmann::json limits {};
    limits["maxLineBytes"] = MAX_LINE_BYTES;
    limits["maxWaitMs"] = AGENT_MAX_WAIT_MS;
    limits["maxEventLimit"] = AGENT_MAX_EVENT_LIMIT;

    // Optional protocol features a peer checks before it relies on them
    nlohmann::json capabilities {};
    capabilities["resourceWait"] = true;

    nlohmann::json result {};
    result["protocolVersion"] = PROTOCOL_VERSION;
    result["app"] = nlohmann::json::parse(BuildIdentityJson());
    result["grantedScopes"] = ScopesToJson(session.Scopes);
    result["tokenLabel"] = string_view {session.TokenLabel};
    result["limits"] = std::move(limits);
    result["capabilities"] = std::move(capabilities);

    return MakeResult(request.Id, DumpJson(result));
}

auto AgentHost::HandleToolsList(const Request& request, const Session& session) const -> string
{
    string group_filter {};

    if (auto group_it {request.Params.find("group")}; group_it != request.Params.end() && !group_it->is_null()) {
        if (!group_it->is_string()) {
            return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "Invalid group");
        }

        group_filter = string {JsonStringView(*group_it)};
    }

    nlohmann::json tools {};
    tools = nlohmann::json::array();

    {
        scoped_lock locker {_locker};

        for (const string& name : _toolOrder) {
            const ToolEntry& tool {*_tools.at(name)};
            const AgentToolDesc& desc {tool.Desc};

            if (!IsAgentScopeSubset(desc.Scope, session.Scopes) || (!group_filter.empty() && desc.Group != group_filter)) {
                continue;
            }

            nlohmann::json annotations {};
            annotations["readOnly"] = desc.ReadOnly;
            annotations["destructive"] = desc.Destructive;
            annotations["idempotent"] = desc.Idempotent;

            nlohmann::json item {};
            item["name"] = string_view {desc.Name};
            item["title"] = string_view {desc.Title};
            item["description"] = string_view {desc.Description};
            item["group"] = string_view {desc.Group};
            item["scope"] = ScopeName(desc.Scope);
            item["execution"] = ExecutionName(desc.Execution);
            item["supportsDryRun"] = desc.SupportsDryRun;
            item["annotations"] = std::move(annotations);
            item["inputSchema"] = nlohmann::json::parse(desc.InputSchemaJson);
            tools.emplace_back(std::move(item));
        }
    }

    nlohmann::json result {};
    result["tools"] = std::move(tools);

    return MakeResult(request.Id, DumpJson(result));
}

auto AgentHost::HandleToolsCall(const Request& request, const Session& session) -> string
{
    const nlohmann::json& params {request.Params};
    auto name_it {params.find("name")};

    if (name_it == params.end() || !name_it->is_string() || JsonStringView(*name_it).empty()) {
        return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "Missing tool name");
    }

    string tool_name {JsonStringView(*name_it)};
    nlohmann::json arguments {};
    arguments = nlohmann::json::object();
    nlohmann::json actor {};
    string reason {};
    bool dry_run {};
    timespan wait {AGENT_DEFAULT_CALL_WAIT};

    if (auto it {params.find("arguments")}; it != params.end() && !it->is_null()) {
        if (!it->is_object()) {
            return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "Arguments must be an object");
        }

        arguments = *it;
    }

    if (auto it {params.find("actor")}; it != params.end() && !it->is_null()) {
        if (!it->is_object() || numeric_cast<int32_t>(DumpJson(*it).size()) > AGENT_MAX_ACTOR_BYTES) {
            return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "Actor must be a small object");
        }

        actor = *it;
    }

    if (auto it {params.find("reason")}; it != params.end() && !it->is_null()) {
        if (!it->is_string() || numeric_cast<int32_t>(JsonStringView(*it).size()) > AGENT_MAX_REASON_BYTES) {
            return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "Reason must be a short string");
        }

        reason = string {TrimText(JsonStringView(*it))};
    }

    if (auto it {params.find("dryRun")}; it != params.end() && !it->is_null()) {
        if (!it->is_boolean()) {
            return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "dryRun must be a boolean");
        }

        dry_run = it->get<bool>();
    }

    if (!ReadWait(params, wait)) {
        return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "Invalid waitMs");
    }

    nptr<ToolEntry> tool {};

    {
        scoped_lock locker {_locker};

        if (auto tool_it {_tools.find(tool_name)}; tool_it != _tools.end()) {
            tool = tool_it->second.as_ptr();
        }
    }

    // Entries are never removed while the host lives and their descriptions do not change after registration
    if (!tool) {
        return MakeError(request.Id, AGENT_ERROR_NOT_FOUND, strex("Tool not found: {}", tool_name));
    }

    const AgentToolDesc& desc {tool->Desc};

    if (!IsAgentScopeSubset(desc.Scope, session.Scopes)) {
        return MakeError(request.Id, AGENT_ERROR_FORBIDDEN, strex("Tool {} requires the {} scope", tool_name, ScopeName(desc.Scope)));
    }

    if (desc.Scope == AgentScope::Operate && reason.empty()) {
        return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "Operate tools require a reason");
    }

    if (dry_run && !desc.SupportsDryRun) {
        return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, strex("Tool {} does not support dryRun", tool_name));
    }

    string validation_error {};

    if (!ValidateJsonValue(arguments, nlohmann::json::parse(desc.InputSchemaJson), "arguments", validation_error)) {
        return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, validation_error);
    }

    AgentCall call {};
    call.ToolName = tool_name;
    call.ArgumentsJson = DumpJson(arguments);
    call.ActorJson = actor.is_null() ? string {} : DumpJson(actor);
    call.Reason = reason;
    call.TokenLabel = session.TokenLabel;
    call.DryRun = dry_run;

    {
        scoped_lock locker {_locker};

        _nextOperationId++;
        call.OperationId = _nextOperationId;
    }

    bool audited {_config.AuditEveryCall || desc.Scope == AgentScope::Develop || desc.Scope == AgentScope::Operate};

    if (auto denial {CheckCallAdmission(call, desc)}) {
        if (audited) {
            WriteDeniedAudit(call, desc, denial->second);
        }

        return MakeError(request.Id, denial->first, denial->second);
    }

    // The record precedes execution, so a call that cannot be audited never runs
    if (audited) {
        nlohmann::json masked_arguments {};
        masked_arguments = arguments;
        MaskSecretValues(masked_arguments, _config.SecretKeyTokens);

        nlohmann::json record {};
        record["type"] = "call";
        record["time"] = MakeUtcTimestamp();
        record["appRole"] = string_view {_config.AppRole};
        record["instanceId"] = string_view {_config.InstanceId};
        record["operationId"] = call.OperationId;
        record["tool"] = string_view {tool_name};
        record["scope"] = ScopeName(desc.Scope);
        record["token"] = string_view {session.TokenLabel};
        record["actor"] = actor;
        record["reason"] = string_view {reason};
        record["dryRun"] = dry_run;
        record["arguments"] = std::move(masked_arguments);

        if (!WriteAudit(DumpJson(record))) {
            ReturnOperateCallSlot(call, desc);
            return MakeError(request.Id, AGENT_ERROR_AUDIT_FAILED, "Audit record could not be written; call cancelled");
        }
    }

    string queue_error {};

    {
        scoped_lock locker {_locker};

        size_t queued {desc.Execution == AgentExecution::MainLoop ? _mainLoopQueue.size() : _workerQueue.size()};
        int32_t running {};

        for (const auto& operation : _operations | std::views::values) {
            if (operation->Status == AgentOperationStatus::Running) {
                running++;
            }
        }

        // Immediate tools stay callable, so status and log reads keep working while asynchronous operations pile up
        if (desc.Execution != AgentExecution::Immediate && numeric_cast<int32_t>(queued) >= _config.MaxQueuedOperations) {
            queue_error = "Operation queue full";
        }
        else if (desc.Execution != AgentExecution::Immediate && running >= _config.MaxRunningOperations) {
            queue_error = "Too many running operations";
        }
        else {
            auto operation {safe_alloc::make_unique<Operation>()};
            operation->Call = call;
            operation->Tool = tool;
            operation->Status = desc.Execution == AgentExecution::Immediate ? AgentOperationStatus::Running : AgentOperationStatus::Queued;
            operation->Audited = audited;
            operation->StartTime = nanotime::now();
            _operations.emplace(call.OperationId, std::move(operation));

            if (desc.Execution == AgentExecution::MainLoop) {
                _mainLoopQueue.emplace_back(call.OperationId);
            }
            else if (desc.Execution == AgentExecution::Worker) {
                _workerQueue.emplace_back(call.OperationId);
            }
        }
    }

    if (!queue_error.empty()) {
        ReturnOperateCallSlot(call, desc);

        if (audited) {
            nlohmann::json record {};
            record["type"] = "result";
            record["time"] = MakeUtcTimestamp();
            record["appRole"] = string_view {_config.AppRole};
            record["instanceId"] = string_view {_config.InstanceId};
            record["operationId"] = call.OperationId;
            record["tool"] = string_view {tool_name};
            record["status"] = "rejected";
            record["error"] = string_view {queue_error};
            (void)WriteAudit(DumpJson(record));
        }

        return MakeError(request.Id, AGENT_ERROR_QUEUE_FULL, queue_error);
    }

    _signal.notify_all();

    if (desc.Execution == AgentExecution::MainLoop && _mainLoopWakeup) {
        _mainLoopWakeup();
    }

    if (desc.Execution == AgentExecution::Immediate) {
        RunOperation(call.OperationId, call, *tool, false);
    }

    return MakeResult(request.Id, WaitOperationJson(call.OperationId, wait));
}

auto AgentHost::HandleOperationsGet(const Request& request, const Session& session) -> string
{
    uint64_t operation_id {};
    timespan wait {};

    if (!ReadUInt64(request.Params, "operationId", operation_id) || operation_id == 0 || !ReadWait(request.Params, wait)) {
        return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "Invalid operationId or waitMs");
    }

    if (!FindVisibleOperation(operation_id, session)) {
        return MakeError(request.Id, AGENT_ERROR_NOT_FOUND, "Operation not found");
    }

    string operation_json {WaitOperationJson(operation_id, wait)};

    if (operation_json.empty()) {
        return MakeError(request.Id, AGENT_ERROR_NOT_FOUND, "Operation not found");
    }

    return MakeResult(request.Id, operation_json);
}

auto AgentHost::HandleOperationsCancel(const Request& request, const Session& session) -> string
{
    uint64_t operation_id {};

    if (!ReadUInt64(request.Params, "operationId", operation_id) || operation_id == 0) {
        return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "Invalid operationId");
    }

    if (!FindVisibleOperation(operation_id, session)) {
        return MakeError(request.Id, AGENT_ERROR_NOT_FOUND, "Operation not found");
    }

    bool cancel_queued {};

    {
        scoped_lock locker {_locker};

        auto it {_operations.find(operation_id)};

        if (it != _operations.end()) {
            Operation& operation {*it->second};
            operation.CancelRequested = true;
            cancel_queued = operation.Status == AgentOperationStatus::Queued;
        }
    }

    // A queued operation never reaches its handler; a running one sees the request through IsCancelRequested
    if (cancel_queued) {
        (void)FinishOperation(operation_id, AgentToolResult {.Success = false, .ResultJson = {}, .Error = "Cancelled before start"}, true);
    }

    scoped_lock locker {_locker};

    string operation_json {BuildOperationJsonLocked(operation_id)};

    if (operation_json.empty()) {
        return MakeError(request.Id, AGENT_ERROR_NOT_FOUND, "Operation not found");
    }

    return MakeResult(request.Id, operation_json);
}

auto AgentHost::HandleResourcesList(const Request& request, const Session& session) const -> string
{
    nlohmann::json resources {};
    resources = nlohmann::json::array();

    {
        scoped_lock locker {_locker};

        for (const string& uri : _resourceOrder) {
            const ResourceEntry& resource {*_resources.at(uri)};

            if (!IsAgentScopeSubset(resource.Desc.Scope, session.Scopes)) {
                continue;
            }

            nlohmann::json item {};
            item["uri"] = string_view {resource.Desc.Uri};
            item["name"] = string_view {resource.Desc.Name};
            item["description"] = string_view {resource.Desc.Description};
            item["mimeType"] = "application/json";
            item["scope"] = ScopeName(resource.Desc.Scope);
            item["seq"] = resource.Seq;
            resources.emplace_back(std::move(item));
        }
    }

    nlohmann::json result {};
    result["resources"] = std::move(resources);

    return MakeResult(request.Id, DumpJson(result));
}

auto AgentHost::HandleResourcesRead(const Request& request, const Session& session) const -> string
{
    auto uri_it {request.Params.find("uri")};

    if (uri_it == request.Params.end() || !uri_it->is_string()) {
        return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "Missing uri");
    }

    string uri {JsonStringView(*uri_it)};
    optional<uint64_t> after_seq {};
    timespan wait {};

    if (request.Params.contains("afterSeq")) {
        uint64_t seq {};

        if (!ReadUInt64(request.Params, "afterSeq", seq)) {
            return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "Invalid afterSeq");
        }

        after_seq = seq;
    }

    if (!ReadWait(request.Params, wait)) {
        return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "Invalid waitMs");
    }

    // Without a version to compare with there is nothing to wait for, so the wait is not silently ignored
    if (!after_seq.has_value() && wait != timespan::zero) {
        return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "waitMs requires afterSeq");
    }

    nanotime deadline {nanotime::now() + wait};

    unique_lock locker {_locker};

    auto it {_resources.find(uri)};

    if (it == _resources.end() || !IsAgentScopeSubset(it->second->Desc.Scope, session.Scopes)) {
        return MakeError(request.Id, AGENT_ERROR_NOT_FOUND, strex("Resource not found: {}", uri));
    }

    // Entries are never removed while the host lives, so the reference survives the unlocked waits
    const ResourceEntry& resource {*it->second};

    while (after_seq.has_value() && resource.Seq <= *after_seq && !_stopRequested.load(std::memory_order_acquire) && nanotime::now() < deadline) {
        _signal.wait_until(locker, deadline.value());
    }

    nlohmann::json head {};
    head["uri"] = string_view {resource.Desc.Uri};
    head["mimeType"] = "application/json";
    head["seq"] = resource.Seq;
    head["timedOut"] = after_seq.has_value() && resource.Seq <= *after_seq;

    // The published document is embedded as is, so it is not parsed again on every read
    string head_json {DumpJson(head)};
    head_json.pop_back();

    return MakeResult(request.Id, strex(R"({},"json":{}}})", head_json, resource.Json.empty() ? string_view {"null"} : string_view {resource.Json}).str());
}

auto AgentHost::HandleEventsRead(const Request& request, const Session& session) -> string
{
    const nlohmann::json& params {request.Params};
    uint64_t after_seq {};
    int32_t limit {AGENT_DEFAULT_EVENT_LIMIT};
    vector<string> topics {};
    timespan wait {};

    if (params.contains("afterSeq") && !ReadUInt64(params, "afterSeq", after_seq)) {
        return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "Invalid afterSeq");
    }

    if (auto it {params.find("limit")}; it != params.end() && !it->is_null()) {
        if (!it->is_number_integer()) {
            return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "Invalid limit");
        }

        int64_t requested {it->is_number_unsigned() ? numeric_cast<int64_t>(std::min(it->get<uint64_t>(), uint64_t {AGENT_MAX_EVENT_LIMIT})) : it->get<int64_t>()};
        limit = numeric_cast<int32_t>(std::clamp(requested, int64_t {1}, int64_t {AGENT_MAX_EVENT_LIMIT}));
    }

    if (auto it {params.find("topics")}; it != params.end() && !it->is_null()) {
        if (!it->is_array() || numeric_cast<int32_t>(it->size()) > AGENT_MAX_TOPIC_FILTERS) {
            return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "Invalid topics");
        }

        for (const nlohmann::json& topic : *it) {
            if (!topic.is_string() || !IsValidName(JsonStringView(topic))) {
                return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "Invalid topics");
            }

            topics.emplace_back(JsonStringView(topic));
        }
    }

    if (!ReadWait(params, wait)) {
        return MakeError(request.Id, AGENT_ERROR_INVALID_PARAMS, "Invalid waitMs");
    }

    nanotime deadline {nanotime::now() + wait};

    unique_lock locker {_locker};

    while (!_stopRequested.load(std::memory_order_acquire) && !HasMatchingEventsLocked(after_seq, topics, session) && nanotime::now() < deadline) {
        _signal.wait_until(locker, deadline.value());
    }

    return MakeResult(request.Id, BuildEventsJsonLocked(after_seq, limit, topics, session));
}

auto AgentHost::CheckCallAdmission(const AgentCall& call, const AgentToolDesc& desc) -> optional<pair<int32_t, string>>
{
    // The project policy sees only calls the host itself would run, and a refused call does not use up the rate
    if (_callPolicy) {
        string denial {_callPolicy(call, desc)};

        if (!denial.empty()) {
            return pair {AGENT_ERROR_FORBIDDEN, strex("Call denied by policy: {}", LimitText(denial, AGENT_MAX_POLICY_REASON_BYTES)).str()};
        }
    }

    if (desc.Scope == AgentScope::Operate && _config.OperateCallsPerMinute != 0) {
        nanotime now {nanotime::now()};

        scoped_lock locker {_locker};

        deque<nanotime>& times {_operateCallTimes[call.TokenLabel]};

        while (!times.empty() && now - times.front() >= AGENT_RATE_WINDOW) {
            times.pop_front();
        }

        if (numeric_cast<int32_t>(times.size()) >= _config.OperateCallsPerMinute) {
            return pair {AGENT_ERROR_RATE_LIMITED, strex("Operate rate limit of {} calls per minute reached", _config.OperateCallsPerMinute).str()};
        }

        times.emplace_back(now);
    }

    return std::nullopt;
}

void AgentHost::WriteDeniedAudit(const AgentCall& call, const AgentToolDesc& desc, string_view error)
{
    nlohmann::json record {};
    record["type"] = "denied";
    record["time"] = MakeUtcTimestamp();
    record["appRole"] = string_view {_config.AppRole};
    record["instanceId"] = string_view {_config.InstanceId};
    record["operationId"] = call.OperationId;
    record["tool"] = string_view {call.ToolName};
    record["scope"] = ScopeName(desc.Scope);
    record["token"] = string_view {call.TokenLabel};
    record["actor"] = call.ActorJson.empty() ? nlohmann::json {} : nlohmann::json::parse(call.ActorJson);
    record["reason"] = string_view {call.Reason};
    record["dryRun"] = call.DryRun;
    record["error"] = error;

    // The call is refused whether or not its record lands, so a write failure only reaches the log
    (void)WriteAudit(DumpJson(record));
}

// A call rejected after admission never ran, so it gives back the rate slot it took; any slot of the label serves,
// because the window only counts them
void AgentHost::ReturnOperateCallSlot(const AgentCall& call, const AgentToolDesc& desc)
{
    if (desc.Scope != AgentScope::Operate || _config.OperateCallsPerMinute == 0) {
        return;
    }

    scoped_lock locker {_locker};

    if (auto it {_operateCallTimes.find(call.TokenLabel)}; it != _operateCallTimes.end() && !it->second.empty()) {
        it->second.pop_back();
    }
}

auto AgentHost::FindVisibleOperation(uint64_t operation_id, const Session& session) const -> bool
{
    scoped_lock locker {_locker};

    auto it {_operations.find(operation_id)};

    return it != _operations.end() && IsAgentScopeSubset(it->second->Tool->Desc.Scope, session.Scopes);
}

auto AgentHost::WaitOperationJson(uint64_t operation_id, timespan wait) -> string
{
    nanotime deadline {nanotime::now() + wait};

    unique_lock locker {_locker};

    while (!_stopRequested.load(std::memory_order_acquire) && nanotime::now() < deadline) {
        auto it {_operations.find(operation_id)};

        if (it == _operations.end() || IsTerminalStatus(it->second->Status)) {
            break;
        }

        _signal.wait_until(locker, deadline.value());
    }

    return BuildOperationJsonLocked(operation_id);
}

string AgentHost::BuildOperationJsonLocked(uint64_t operation_id) const
{
    auto it {_operations.find(operation_id)};

    if (it == _operations.end()) {
        return {};
    }

    const Operation& operation {*it->second};

    nlohmann::json head {};
    head["operationId"] = operation_id;
    head["tool"] = string_view {operation.Call.ToolName};
    head["status"] = OperationStatusName(operation.Status);
    head["success"] = operation.Status == AgentOperationStatus::Completed;

    if (operation.Status == AgentOperationStatus::Running) {
        head["progress"] = operation.Progress;
        head["message"] = string_view {operation.ProgressMessage};
        head["cancelRequested"] = operation.CancelRequested;
    }

    if (operation.Status == AgentOperationStatus::Failed || operation.Status == AgentOperationStatus::Cancelled) {
        head["error"] = string_view {operation.Error};
    }

    if (operation.Status != AgentOperationStatus::Completed) {
        return DumpJson(head);
    }

    // The result was validated and compacted when the operation finished, so it is embedded without parsing
    string head_json {DumpJson(head)};
    head_json.pop_back();

    return strex(R"({},"result":{}}})", head_json, operation.ResultJson).str();
}

auto AgentHost::BuildIdentityJson() const -> string
{
    nlohmann::json identity {};
    identity["protocolVersion"] = PROTOCOL_VERSION;
    identity["appRole"] = string_view {_config.AppRole};
    identity["appName"] = string_view {_config.AppName};
    identity["instanceId"] = string_view {_config.InstanceId};
    identity["pid"] = platform::get_current_process_identity().pid;

    if (_config.EmbeddedIndex != 0) {
        identity["embeddedIndex"] = _config.EmbeddedIndex;
    }
    else {
        identity["embeddedIndex"] = nullptr;
    }

    identity["engineVersion"] = string_view {_config.EngineVersion};
    identity["projectVersion"] = string_view {_config.ProjectVersion};
    identity["buildScopeCap"] = ScopesToJson(_buildScopeCap);
    identity["scopeCap"] = ScopesToJson(_scopeCap);
    identity["tokenRequired"] = !_config.Tokens.empty();
    identity["buildMarker"] = AGENT_BUILD_MARKER;

    return DumpJson(identity);
}

string AgentHost::BuildEventsJsonLocked(uint64_t after_seq, int32_t limit, const vector<string>& topics, const Session& session) const
{
    size_t max_result_bytes {numeric_cast<size_t>(MAX_LINE_BYTES - AGENT_ENVELOPE_RESERVE)};
    uint64_t oldest_seq {_events.empty() ? 0 : _events.front().Seq};

    string result {strex(R"({{"latestSeq":{},"oldestSeq":{},"events":[)", _nextEventSeq, oldest_seq).str()};
    int32_t count {};

    for (const StoredEvent& event : _events) {
        if (event.Seq <= after_seq || !IsVisibleTopic(event.Topic, session.Scopes) || !TopicMatches(event.Topic, topics)) {
            continue;
        }

        // A partial page keeps the response inside the line limit; the peer continues from the last returned seq
        if (result.size() + event.Json.size() + 3 > max_result_bytes) {
            break;
        }

        if (count != 0) {
            result += ',';
        }

        result += event.Json;
        count++;

        if (count == limit) {
            break;
        }
    }

    result += "]}";

    return result;
}

bool AgentHost::HasMatchingEventsLocked(uint64_t after_seq, const vector<string>& topics, const Session& session) const
{
    for (auto it {_events.rbegin()}; it != _events.rend() && it->Seq > after_seq; ++it) {
        if (IsVisibleTopic(it->Topic, session.Scopes) && TopicMatches(it->Topic, topics)) {
            return true;
        }
    }

    return false;
}

auto AgentHost::TakeQueuedOperation(AgentExecution execution, uint64_t& operation_id, AgentCall& call, nptr<ToolEntry>& tool) -> bool
{
    scoped_lock locker {_locker};

    deque<uint64_t>& queue {execution == AgentExecution::MainLoop ? _mainLoopQueue : _workerQueue};

    while (!queue.empty()) {
        uint64_t queued_id {queue.front()};
        queue.pop_front();

        auto it {_operations.find(queued_id)};

        // Cancelled entries stay in the queue until they reach its front
        if (it == _operations.end() || it->second->Status != AgentOperationStatus::Queued) {
            continue;
        }

        Operation& operation {*it->second};
        operation.Status = AgentOperationStatus::Running;
        operation_id = queued_id;
        call = operation.Call;
        tool = operation.Tool;

        return true;
    }

    return false;
}

void AgentHost::RunWorker()
{
    try {
        while (true) {
            {
                unique_lock locker {_locker};

                while (!_stopRequested.load(std::memory_order_acquire) && _workerQueue.empty()) {
                    _signal.wait(locker);
                }
            }

            if (_stopRequested.load(std::memory_order_acquire)) {
                break;
            }

            uint64_t operation_id {};
            AgentCall call {};
            nptr<ToolEntry> tool {};

            if (TakeQueuedOperation(AgentExecution::Worker, operation_id, call, tool)) {
                RunOperation(operation_id, call, *tool, false);
            }
        }
    }
    catch (const std::exception& ex) {
        SetLastError(ex.what());
        exceptions::report_and_continue(ex);
    }
}

void AgentHost::RunOperation(uint64_t operation_id, const AgentCall& call, ToolEntry& tool, bool rethrow)
{
    optional<AgentToolResult> result {};

    try {
        result = tool.Handler(call);
    }
    catch (const std::exception& ex) {
        // The peer receives the terminal outcome before the failure reaches the owning loop
        (void)FinishOperation(operation_id, AgentToolResult {.Success = false, .ResultJson = {}, .Error = ex.what()}, false);

        if (rethrow) {
            throw;
        }

        exceptions::report_and_continue(ex);
        return;
    }

    if (result.has_value()) {
        (void)FinishOperation(operation_id, std::move(*result), false);
    }
}

auto AgentHost::FinishOperation(uint64_t operation_id, AgentToolResult result, bool cancelled) -> bool
{
    bool success {result.Success && !cancelled};
    string result_json {};
    string error {std::move(result.Error)};

    if (success) {
        nlohmann::json value {};
        value = result.ResultJson.empty() ? nlohmann::json {} : ParseJsonText(result.ResultJson);

        if (value.is_discarded()) {
            success = false;
            error = "Tool result is not valid JSON";
        }
        else {
            result_json = DumpJson(value);

            if (numeric_cast<int32_t>(result_json.size()) > MAX_LINE_BYTES - AGENT_ENVELOPE_RESERVE) {
                success = false;
                error = strex("Tool result exceeds {} bytes", MAX_LINE_BYTES - AGENT_ENVELOPE_RESERVE);
                result_json.clear();
            }
        }
    }
    else if (error.empty()) {
        error = cancelled ? "Cancelled" : "Tool failed without an error message";
    }

    AgentOperationStatus status {cancelled ? AgentOperationStatus::Cancelled : (success ? AgentOperationStatus::Completed : AgentOperationStatus::Failed)};
    string limited_error {LimitText(error, AGENT_MAX_MESSAGE_BYTES)};
    bool audited {};
    string tool_name {};
    int64_t duration_ms {};

    {
        scoped_lock locker {_locker};

        auto it {_operations.find(operation_id)};

        if (it == _operations.end() || IsTerminalStatus(it->second->Status)) {
            return false;
        }

        Operation& operation {*it->second};
        operation.Status = status;
        operation.ResultJson = std::move(result_json);
        operation.Error = limited_error;
        audited = operation.Audited;
        tool_name = operation.Call.ToolName;
        duration_ms = (nanotime::now() - operation.StartTime).milliseconds();
        _finishedOperations.emplace_back(operation_id);

        nlohmann::json data {};
        data["operationId"] = operation_id;
        data["tool"] = string_view {tool_name};
        data["status"] = OperationStatusName(status);
        data["success"] = status == AgentOperationStatus::Completed;

        if (status != AgentOperationStatus::Completed) {
            data["error"] = string_view {limited_error};
        }

        AppendEventLocked("operation.completed", DumpJson(data));
        PruneFinishedOperationsLocked();
    }

    _signal.notify_all();

    if (audited) {
        nlohmann::json record {};
        record["type"] = "result";
        record["time"] = MakeUtcTimestamp();
        record["appRole"] = string_view {_config.AppRole};
        record["instanceId"] = string_view {_config.InstanceId};
        record["operationId"] = operation_id;
        record["tool"] = string_view {tool_name};
        record["status"] = OperationStatusName(status);
        record["error"] = string_view {limited_error};
        record["durationMs"] = duration_ms;

        // The outcome already happened, so a failed write is only reported through the log
        (void)WriteAudit(DumpJson(record));
    }

    return true;
}

void AgentHost::PruneFinishedOperationsLocked()
{
    while (numeric_cast<int32_t>(_finishedOperations.size()) > _config.MaxRetainedOperations) {
        _operations.erase(_finishedOperations.front());
        _finishedOperations.pop_front();
    }
}

void AgentHost::FailUnfinishedOperations(string_view message)
{
    vector<uint64_t> unfinished {};

    {
        scoped_lock locker {_locker};

        for (const auto& [operation_id, operation] : _operations) {
            if (!IsTerminalStatus(operation->Status)) {
                unfinished.emplace_back(operation_id);
            }
        }

        _mainLoopQueue.clear();
        _workerQueue.clear();
    }

    std::ranges::sort(unfinished);

    for (uint64_t operation_id : unfinished) {
        (void)FinishOperation(operation_id, AgentToolResult {.Success = false, .ResultJson = {}, .Error = string {message}}, false);
    }
}

void AgentHost::AppendEvent(string_view topic, string_view data_json)
{
    {
        scoped_lock locker {_locker};

        AppendEventLocked(topic, data_json);
    }

    _signal.notify_all();
}

void AgentHost::AppendEventLocked(string_view topic, string_view data_json)
{
    int64_t uptime_ms {_started ? (nanotime::now() - _startTime).milliseconds() : 0};

    _nextEventSeq++;
    string json {strex(R"({{"seq":{},"topic":"{}","uptimeMs":{},"data":{}}})", _nextEventSeq, topic, uptime_ms, data_json).str()};
    _events.emplace_back(StoredEvent {.Seq = _nextEventSeq, .Topic = string {topic}, .Json = std::move(json)});

    while (numeric_cast<int32_t>(_events.size()) > std::max(_config.MaxEvents, 1)) {
        _events.pop_front();
    }
}

auto AgentHost::WriteAudit(string_view record_json) -> bool
{
    bool written {true};

    if (!_config.AuditFile.empty()) {
        string line {record_json};
        line += '\n';

        scoped_lock locker {_auditLocker};

        fs::disk_write_file file {_config.AuditFile, fs::disk_write_mode::append};
        written = static_cast<bool>(file) && file.write(make_const_span(line.data(), line.size())) && file.flush();
    }

    logging::write("Agent audit: {}", record_json);

    if (!written) {
        logging::write(logging::type::error, "Agent audit file write failed: {}", _config.AuditFile);
    }

    bool audit_pending {};

    {
        scoped_lock locker {_locker};

        AppendEventLocked(AGENT_AUDIT_TOPIC, record_json);

        // The project hook runs on the owner thread, where scripts and engine state are safe to touch
        if (_auditHandler && numeric_cast<int32_t>(_pendingAuditRecords.size()) < AGENT_MAX_PENDING_AUDIT_RECORDS) {
            _pendingAuditRecords.emplace_back(record_json);
            audit_pending = true;
        }
    }

    _signal.notify_all();

    if (audit_pending && _mainLoopWakeup) {
        _mainLoopWakeup();
    }

    return written;
}

void AgentHost::DeliverAuditRecords()
{
    if (!_auditHandler) {
        return;
    }

    deque<string> records {};

    {
        scoped_lock locker {_locker};

        records.swap(_pendingAuditRecords);
    }

    for (const string& record : records) {
        _auditHandler(record);
    }
}

void AgentHost::WriteEndpointFile()
{
    if (_config.EndpointFile.empty()) {
        return;
    }

    nlohmann::json endpoint {};
    endpoint = nlohmann::json::parse(BuildIdentityJson());
    endpoint["host"] = string_view {_config.Host};
    endpoint["port"] = _port.load(std::memory_order_acquire);
    endpoint["startedAt"] = MakeUtcTimestamp();

    string content {DumpJson(endpoint)};
    content += '\n';

    size_t dir_end {_config.EndpointFile.find_last_of("/\\")};

    if (dir_end != string::npos && dir_end != 0) {
        (void)fs::create_directories(string_view {_config.EndpointFile}.substr(0, dir_end));
    }

    // Readers never see a partial file: the content lands under a temporary name and then replaces the target
    string temp_path {strex("{}.tmp", _config.EndpointFile).str()};

    if (!fs::write_file(temp_path, content) || !fs::replace_file(temp_path, _config.EndpointFile)) {
        (void)fs::remove_file(temp_path);
        throw AgentInterfaceException("Agent host cannot write the endpoint file", _config.EndpointFile);
    }
}

void AgentHost::RemoveEndpointFile() noexcept
{
    if (_config.EndpointFile.empty()) {
        return;
    }

    (void)fs::remove_file(_config.EndpointFile);
}

void AgentHost::SetLastError(string_view error)
{
    scoped_lock locker {_locker};

    _lastError = string {LimitText(error, AGENT_MAX_MESSAGE_BYTES)};
}

void AgentHost::RegisterBuiltinTools()
{
    AgentToolDesc info {};
    info.Name = "app.info";
    info.Title = "Application identity";
    info.Description = "Role, name, instance, process, versions and scope caps of this application instance";
    info.Group = "app";
    info.Scope = AgentScope::Observe;
    info.Execution = AgentExecution::Immediate;
    info.ReadOnly = true;
    info.Idempotent = true;
    RegisterTool(std::move(info), [this](const AgentCall&) -> optional<AgentToolResult> { return AgentToolResult {.Success = true, .ResultJson = BuildIdentityJson(), .Error = {}}; });

    AgentToolDesc status {};
    status.Name = "app.status";
    status.Title = "Host status";
    status.Description = "Readiness, uptime, connections, queues and the latest event sequence of the agent host";
    status.Group = "app";
    status.Scope = AgentScope::Observe;
    status.Execution = AgentExecution::Immediate;
    status.ReadOnly = true;
    RegisterTool(std::move(status), [this](const AgentCall&) -> optional<AgentToolResult> { return AgentToolResult {.Success = true, .ResultJson = GetStatusJson(), .Error = {}}; });

    AgentToolDesc log {};
    log.Name = "app.log";
    log.Title = "Log tail";
    log.Description = "Latest log lines of this application since the host started, oldest first; level keeps lines at or above it";
    log.Group = "app";
    log.InputSchemaJson = AGENT_LOG_SCHEMA;
    log.Scope = AgentScope::Observe;
    log.Execution = AgentExecution::Immediate;
    log.ReadOnly = true;
    RegisterTool(std::move(log), [this](const AgentCall& call) -> optional<AgentToolResult> { return AgentToolResult {.Success = true, .ResultJson = BuildLogTailJson(call.ArgumentsJson), .Error = {}}; });
}

auto AgentHost::BuildLogTailJson(string_view arguments_json) const -> string
{
    nlohmann::json args {};
    args = ParseJsonText(arguments_json);
    int32_t limit {100};
    int32_t min_rank {0};

    if (args.is_object()) {
        if (auto it {args.find("limit")}; it != args.end() && it->is_number_integer()) {
            limit = std::clamp(it->get<int32_t>(), 1, AGENT_LOG_TAIL_LINES);
        }

        if (auto it {args.find("level")}; it != args.end() && it->is_string()) {
            min_rank = LogLevelRank(JsonStringView(*it));
        }
    }

    nlohmann::json lines {};
    lines = nlohmann::json::array();

    {
        scoped_lock locker {_locker};

        for (auto it {_logTail.rbegin()}; it != _logTail.rend() && numeric_cast<int32_t>(lines.size()) < limit; ++it) {
            if (LogLevelRank(it->Level) >= min_rank) {
                lines.push_back({{"time", it->Time}, {"level", it->Level}, {"message", it->Message}});
            }
        }
    }

    std::reverse(lines.begin(), lines.end());

    nlohmann::json result {};
    result["lines"] = std::move(lines);

    return DumpJson(result);
}

void AgentHost::RegisterLogCallback()
{
    // One host owns a bound port at a time, so the role and port keep the key unique per running host
    _logCallbackKey = strex("AgentHost.{}.{}", _config.AppRole, _port.load(std::memory_order_acquire)).str();

    logging::set_callback(_logCallbackKey, [this](logging::type type, string_view message, nptr<const stack_trace::catched_data> st) {
        if (_stopRequested.load(std::memory_order_acquire)) {
            return;
        }

        AppendLogLine(type, message);

        optional<string> event {MakeAgentLogEvent(type, message, !!st)};

        if (event.has_value()) {
            AppendEvent("app.log", *event);
        }
    });
}

void AgentHost::AppendLogLine(logging::type type, string_view message)
{
    LogLine line {.Time = MakeUtcTimestamp(), .Level = string {LogTypeToString(type)}, .Message = string {LimitText(TrimText(message), AGENT_MAX_MESSAGE_BYTES)}};

    scoped_lock locker {_locker};

    _logTail.emplace_back(std::move(line));

    while (numeric_cast<int32_t>(_logTail.size()) > AGENT_LOG_TAIL_LINES) {
        _logTail.pop_front();
    }
}

void AgentHost::UnregisterLogCallback() noexcept
{
    if (_logCallbackKey.empty()) {
        return;
    }

    safe_call([this] { logging::set_callback(_logCallbackKey, {}); });
    _logCallbackKey.clear();
}

static auto DumpJson(const nlohmann::json& value) -> string
{
    // Project and log text is not guaranteed to be valid UTF-8, and a strict dump would throw on a connection thread
    return string {value.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)};
}

static auto MakeResult(const nlohmann::json& id, string_view result_json) -> string
{
    return strex(R"({{"jsonrpc":"2.0","id":{},"result":{}}})", DumpJson(id), result_json).str();
}

static auto MakeError(const nlohmann::json& id, int32_t code, string_view message) -> string
{
    nlohmann::json response {};
    response["jsonrpc"] = "2.0";
    response["id"] = id;
    response["error"] = {{"code", code}, {"message", LimitText(message, AGENT_MAX_MESSAGE_BYTES)}};

    return DumpJson(response);
}

static auto ParseJsonText(string_view text) -> nlohmann::json
{
    return nlohmann::json::parse(text.begin(), text.end(), nullptr, false);
}

static auto IsValidRequestId(const nlohmann::json& id) -> bool
{
    if (id.is_null() || id.is_number_integer()) {
        return true;
    }

    return id.is_string() && JsonStringView(id).size() <= numeric_cast<size_t>(AGENT_MAX_ID_BYTES);
}

static auto IsLoopbackAddress(uint32_t addr_net_order) -> bool
{
    string text {net_sockets::ipv4_to_string(addr_net_order)};

    return string_view {text}.starts_with("127.");
}

static auto TokensEqual(string_view left, string_view right) noexcept -> bool
{
    // Every byte is compared so the reply time does not reveal how much of the token matched
    size_t length {std::max(left.size(), right.size())};
    uint32_t difference {left.size() == right.size() ? 0u : 1u};

    for (size_t i {}; i < length; i++) {
        uint8_t left_byte {i < left.size() ? std::bit_cast<uint8_t>(left[i]) : uint8_t {}};
        uint8_t right_byte {i < right.size() ? std::bit_cast<uint8_t>(right[i]) : uint8_t {}};
        difference |= numeric_cast<uint32_t>(left_byte ^ right_byte);
    }

    return difference == 0;
}

static auto JsonStringView(const nlohmann::json& value) -> string_view
{
    // Reads the text the json value already owns instead of copying it out; callers check is_string first
    return value.get_ref<const nlohmann::json::string_t&>();
}

static auto ReadUInt64(const nlohmann::json& params, string_view name, uint64_t& value) -> bool
{
    auto it {params.find(name)};

    if (it == params.end() || !it->is_number_integer()) {
        return false;
    }

    if (it->is_number_unsigned()) {
        value = it->get<uint64_t>();
        return true;
    }

    int64_t number {it->get<int64_t>()};

    if (number < 0) {
        return false;
    }

    value = numeric_cast<uint64_t>(number);
    return true;
}

static auto ReadWait(const nlohmann::json& params, timespan& wait) -> bool
{
    auto it {params.find("waitMs")};

    if (it == params.end() || it->is_null()) {
        return true;
    }

    if (!it->is_number_integer()) {
        return false;
    }

    int64_t requested {it->is_number_unsigned() ? numeric_cast<int64_t>(std::min(it->get<uint64_t>(), uint64_t {AGENT_MAX_WAIT_MS})) : it->get<int64_t>()};
    wait = std::chrono::milliseconds(std::clamp(requested, int64_t {0}, AGENT_MAX_WAIT_MS));

    return true;
}

static auto ReadScopeList(const nlohmann::json& value, AgentScope& scopes) -> bool
{
    if (!value.is_array()) {
        return false;
    }

    scopes = AgentScope::None;

    for (const nlohmann::json& item : value) {
        if (!item.is_string()) {
            return false;
        }

        string_view name {JsonStringView(item)};

        if (name == "observe") {
            scopes = combine_enum(scopes, AgentScope::Observe);
        }
        else if (name == "control") {
            scopes = combine_enum(scopes, AgentScope::Control);
        }
        else if (name == "develop") {
            scopes = combine_enum(scopes, AgentScope::Develop);
        }
        else if (name == "operate") {
            scopes = combine_enum(scopes, AgentScope::Operate);
        }
        else {
            return false;
        }
    }

    return true;
}

static auto ValidateJsonValue(const nlohmann::json& value, const nlohmann::json& schema, const string& path, string& error) -> bool
{
    // A practical subset of JSON Schema: type, enum, properties, required, additionalProperties, items and bounds
    if (!schema.is_object()) {
        return true;
    }

    if (auto type_it {schema.find("type")}; type_it != schema.end()) {
        bool matched {};

        if (type_it->is_string()) {
            matched = JsonTypeMatches(value, JsonStringView(*type_it));
        }
        else if (type_it->is_array()) {
            for (const nlohmann::json& type : *type_it) {
                matched = matched || (type.is_string() && JsonTypeMatches(value, JsonStringView(type)));
            }
        }
        else {
            matched = true;
        }

        if (!matched) {
            error = strex("{} must be of type {}", path, DumpJson(*type_it)).str();
            return false;
        }
    }

    if (auto enum_it {schema.find("enum")}; enum_it != schema.end() && enum_it->is_array()) {
        if (std::find(enum_it->begin(), enum_it->end(), value) == enum_it->end()) {
            error = strex("{} must be one of {}", path, DumpJson(*enum_it)).str();
            return false;
        }
    }

    if (value.is_object()) {
        auto properties_it {schema.find("properties")};
        bool has_properties {properties_it != schema.end() && properties_it->is_object()};

        if (auto required_it {schema.find("required")}; required_it != schema.end() && required_it->is_array()) {
            for (const nlohmann::json& name : *required_it) {
                if (name.is_string() && !value.contains(JsonStringView(name))) {
                    error = strex("{}.{} is required", path, JsonStringView(name)).str();
                    return false;
                }
            }
        }

        auto additional_it {schema.find("additionalProperties")};

        for (const auto& [key, item] : value.items()) {
            string item_path {strex("{}.{}", path, key).str()};

            if (has_properties && properties_it->contains(key)) {
                if (!ValidateJsonValue(item, properties_it->at(key), item_path, error)) {
                    return false;
                }
            }
            else if (additional_it != schema.end() && additional_it->is_boolean() && !additional_it->get<bool>()) {
                error = strex("{} is not an allowed property", item_path).str();
                return false;
            }
            else if (additional_it != schema.end() && additional_it->is_object()) {
                if (!ValidateJsonValue(item, *additional_it, item_path, error)) {
                    return false;
                }
            }
        }
    }

    if (value.is_array()) {
        if (auto min_it {schema.find("minItems")}; min_it != schema.end() && min_it->is_number_unsigned() && value.size() < min_it->get<uint64_t>()) {
            error = strex("{} needs at least {} items", path, min_it->get<uint64_t>()).str();
            return false;
        }

        if (auto max_it {schema.find("maxItems")}; max_it != schema.end() && max_it->is_number_unsigned() && value.size() > max_it->get<uint64_t>()) {
            error = strex("{} allows at most {} items", path, max_it->get<uint64_t>()).str();
            return false;
        }

        if (auto items_it {schema.find("items")}; items_it != schema.end() && items_it->is_object()) {
            for (size_t i {}; i < value.size(); i++) {
                if (!ValidateJsonValue(value[i], *items_it, strex("{}[{}]", path, i).str(), error)) {
                    return false;
                }
            }
        }
    }

    if (value.is_number()) {
        float64_t number {value.get<float64_t>()};

        if (auto min_it {schema.find("minimum")}; min_it != schema.end() && min_it->is_number() && number < min_it->get<float64_t>()) {
            error = strex("{} must be at least {}", path, DumpJson(*min_it)).str();
            return false;
        }

        if (auto max_it {schema.find("maximum")}; max_it != schema.end() && max_it->is_number() && number > max_it->get<float64_t>()) {
            error = strex("{} must be at most {}", path, DumpJson(*max_it)).str();
            return false;
        }
    }

    if (value.is_string()) {
        size_t length {JsonStringView(value).size()};

        if (auto min_it {schema.find("minLength")}; min_it != schema.end() && min_it->is_number_unsigned() && length < min_it->get<uint64_t>()) {
            error = strex("{} must be at least {} bytes long", path, min_it->get<uint64_t>()).str();
            return false;
        }

        if (auto max_it {schema.find("maxLength")}; max_it != schema.end() && max_it->is_number_unsigned() && length > max_it->get<uint64_t>()) {
            error = strex("{} must be at most {} bytes long", path, max_it->get<uint64_t>()).str();
            return false;
        }
    }

    return true;
}

static auto JsonTypeMatches(const nlohmann::json& value, string_view type) -> bool
{
    if (type == "object") {
        return value.is_object();
    }

    if (type == "array") {
        return value.is_array();
    }

    if (type == "string") {
        return value.is_string();
    }

    if (type == "boolean") {
        return value.is_boolean();
    }

    if (type == "null") {
        return value.is_null();
    }

    if (type == "integer") {
        return value.is_number_integer();
    }

    if (type == "number") {
        return value.is_number();
    }

    return false;
}

static void MaskSecretValues(nlohmann::json& value, const vector<string>& key_tokens)
{
    if (value.is_array()) {
        for (nlohmann::json& item : value) {
            MaskSecretValues(item, key_tokens);
        }

        return;
    }

    if (!value.is_object()) {
        return;
    }

    for (auto& [key, item] : value.items()) {
        bool secret {std::ranges::any_of(key_tokens, [&key](const string& token) { return !token.empty() && ContainsCaseInsensitive(key, token); })};

        if (secret) {
            item = "***";
        }
        else {
            MaskSecretValues(item, key_tokens);
        }
    }
}

static auto ScopesToJson(AgentScope scopes) -> nlohmann::json
{
    nlohmann::json result {};
    result = nlohmann::json::array();

    for (AgentScope scope : {AgentScope::Observe, AgentScope::Control, AgentScope::Develop, AgentScope::Operate}) {
        if (is_enum_set(scopes, scope)) {
            result.emplace_back(ScopeName(scope));
        }
    }

    return result;
}

static auto ScopeName(AgentScope scope) noexcept -> string_view
{
    switch (scope) {
    case AgentScope::Observe:
        return "observe";
    case AgentScope::Control:
        return "control";
    case AgentScope::Develop:
        return "develop";
    case AgentScope::Operate:
        return "operate";
    default:
        break;
    }

    return "none";
}

static auto IsSingleScope(AgentScope scope) noexcept -> bool
{
    return scope == AgentScope::Observe || scope == AgentScope::Control || scope == AgentScope::Develop || scope == AgentScope::Operate;
}

static auto ExecutionName(AgentExecution execution) noexcept -> string_view
{
    switch (execution) {
    case AgentExecution::Immediate:
        return "immediate";
    case AgentExecution::MainLoop:
        return "mainLoop";
    case AgentExecution::Worker:
        return "worker";
    }

    return "unknown";
}

static auto OperationStatusName(AgentOperationStatus status) noexcept -> string_view
{
    switch (status) {
    case AgentOperationStatus::Queued:
        return "queued";
    case AgentOperationStatus::Running:
        return "running";
    case AgentOperationStatus::Completed:
        return "completed";
    case AgentOperationStatus::Failed:
        return "failed";
    case AgentOperationStatus::Cancelled:
        return "cancelled";
    }

    return "unknown";
}

static auto IsTerminalStatus(AgentOperationStatus status) noexcept -> bool
{
    return status == AgentOperationStatus::Completed || status == AgentOperationStatus::Failed || status == AgentOperationStatus::Cancelled;
}

static auto IsValidName(string_view name) noexcept -> bool
{
    if (name.empty() || numeric_cast<int32_t>(name.size()) > AGENT_MAX_NAME_BYTES) {
        return false;
    }

    return std::ranges::all_of(name, [](char ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '.' || ch == '-'; });
}

static auto IsVisibleTopic(string_view topic, AgentScope scopes) noexcept -> bool
{
    // Audit records name tokens and actors, so only peers that may run audited tools read them
    if (topic == AGENT_AUDIT_TOPIC) {
        return is_enum_set(scopes, AgentScope::Develop) || is_enum_set(scopes, AgentScope::Operate);
    }

    return true;
}

static auto TopicMatches(string_view topic, const vector<string>& filters) noexcept -> bool
{
    if (filters.empty()) {
        return true;
    }

    return std::ranges::any_of(filters, [topic](const string& filter) { return topic == filter || (topic.size() > filter.size() && topic.starts_with(filter) && topic[filter.size()] == '.'); });
}

static auto MakeUtcTimestamp() -> string
{
    time_desc_t time {make_time_desc(timespan {}, false)};

    return strex("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}.{:03}Z", time.year, time.month, time.day, time.hour, time.minute, time.second, time.millisecond).str();
}

auto MakeAgentLogEvent(logging::type type, string_view message, bool has_stack_trace) -> optional<string>
{
    string_view category {ClassifyLogMessage(type, message)};

    if (category.empty()) {
        return std::nullopt;
    }

    nlohmann::json event {};
    event["level"] = LogTypeToString(type);
    event["category"] = category;
    event["message"] = LimitText(TrimText(message), AGENT_MAX_MESSAGE_BYTES);
    event["hasStackTrace"] = has_stack_trace;

    return DumpJson(event);
}

auto ParseAgentDiagnostic(string_view message) -> optional<string>
{
    string_view text {TrimText(message)};

    // Log tags (date, time, thread) precede the text when the application keeps them
    while (text.starts_with('[')) {
        size_t tag_end {text.find("] ")};

        if (tag_end == string_view::npos) {
            break;
        }

        text = TrimText(text.substr(tag_end + 2));
    }

    size_t position_end {text.find("): ")};

    if (position_end == string_view::npos) {
        return std::nullopt;
    }

    size_t position_begin {text.rfind('(', position_end)};

    if (position_begin == string_view::npos || position_begin == 0) {
        return std::nullopt;
    }

    string_view file {TrimText(text.substr(0, position_begin))};
    string_view position {text.substr(position_begin + 1, position_end - position_begin - 1)};
    string_view rest {TrimText(text.substr(position_end + 3))};
    string_view severity {};

    if (rest.starts_with("error")) {
        severity = "error";
    }
    else if (rest.starts_with("warning")) {
        severity = "warning";
    }
    else {
        return std::nullopt;
    }

    rest = rest.substr(severity.size());
    size_t code_end {rest.find(':')};

    if (code_end == string_view::npos) {
        return std::nullopt;
    }

    string_view code {TrimText(rest.substr(0, code_end))};

    if (code.find_first_of(" \t") != string_view::npos) {
        return std::nullopt;
    }

    string_view body {TrimText(rest.substr(code_end + 1))};

    // The C# compiler names the project after the text
    if (body.ends_with("proj]")) {
        if (size_t project_begin {body.rfind(" [")}; project_begin != string_view::npos) {
            body = TrimText(body.substr(0, project_begin));
        }
    }

    size_t comma {position.find(',')};
    string_view line_text {position.substr(0, comma)};
    string_view column_text {comma != string_view::npos ? position.substr(comma + 1) : string_view {}};
    auto is_number {[](string_view value) { return !value.empty() && value.size() <= 9 && std::ranges::all_of(value, [](char ch) { return ch >= '0' && ch <= '9'; }); }};

    if (file.empty() || !is_number(line_text) || (comma != string_view::npos && !is_number(column_text))) {
        return std::nullopt;
    }

    nlohmann::json diagnostic {};
    diagnostic["severity"] = severity;
    diagnostic["file"] = file;
    diagnostic["line"] = strex(line_text).to_int32();
    diagnostic["column"] = comma != string_view::npos ? strex(column_text).to_int32() : 0;
    diagnostic["code"] = code;
    diagnostic["message"] = LimitText(body, AGENT_MAX_MESSAGE_BYTES);

    return DumpJson(diagnostic);
}

AgentReport::AgentReport(string_view path, string_view app_role, string_view app_name, string_view project_version) :
    _path {path},
    _startTime {nanotime::now()}
{
    FO_TRACE_ZONE(Core);

    if (_path.empty()) {
        throw AgentInterfaceException("Agent report path is empty", app_role);
    }

    string dir {strex(_path).extract_dir().str()};

    if (!dir.empty() && !fs::create_directories(dir)) {
        throw AgentInterfaceException("Unable to create the agent report directory", dir);
    }

    nlohmann::json app {};
    app["role"] = app_role;
    app["name"] = app_name;
    app["engineVersion"] = FO_ENGINE_VERSION;
    app["projectVersion"] = project_version;
    app["processId"] = platform::get_current_process_id_str();

    nlohmann::json header {};
    header["type"] = "report";
    header["protocolVersion"] = AgentHost::PROTOCOL_VERSION;
    header["app"] = std::move(app);
    header["startedAt"] = MakeUtcTimestamp();

    string line {DumpJson(header)};
    line += '\n';

    fs::disk_write_file file {_path, fs::disk_write_mode::create};

    if (!file || !file.write(make_const_span(line.data(), line.size())) || !file.flush()) {
        throw AgentInterfaceException("Unable to write the agent report", _path);
    }
}

auto AgentReport::IsFinished() const -> bool
{
    scoped_lock locker {_locker};

    return _finished;
}

void AgentReport::PushEvent(string_view topic, string_view data_json)
{
    scoped_lock locker {_locker};

    if (_finished) {
        return;
    }

    if (topic == "diagnostic") {
        if (data_json.find(R"("severity":"error")") != string_view::npos) {
            _errors++;
        }
        else if (data_json.find(R"("severity":"warning")") != string_view::npos) {
            _warnings++;
        }
    }

    _nextSeq++;
    int64_t uptime_ms {(nanotime::now() - _startTime).milliseconds()};
    string data {data_json.empty() ? string {"null"} : string {data_json}};
    WriteLineLocked(strex(R"({{"type":"event","seq":{},"topic":"{}","uptimeMs":{},"data":{}}})", _nextSeq, topic, uptime_ms, data).str());
}

void AgentReport::Finish(bool success, string_view status, string_view summary_json)
{
    bool write_failed {};

    {
        scoped_lock locker {_locker};

        if (_finished) {
            return;
        }

        _finished = true;
        WriteResultLocked(success, status, summary_json);
        write_failed = _writeFailed;
    }

    // Logged outside the lock: a log callback of the owner may push events into this report
    if (write_failed) {
        logging::write(logging::type::error, "Agent report write failed: {}", _path);
    }
}

void AgentReport::WriteResultLocked(bool success, string_view status, string_view summary_json)
{
    nlohmann::json diagnostics {};
    diagnostics["errors"] = _errors;
    diagnostics["warnings"] = _warnings;

    nlohmann::json result {};
    result["type"] = "result";
    result["success"] = success;
    result["status"] = status;
    result["finishedAt"] = MakeUtcTimestamp();
    result["uptimeMs"] = (nanotime::now() - _startTime).milliseconds();
    result["events"] = _nextSeq;
    result["diagnostics"] = std::move(diagnostics);
    result["summary"] = summary_json.empty() ? nlohmann::json::object() : ParseJsonText(summary_json);

    WriteLineLocked(DumpJson(result));
}

void AgentReport::WriteLineLocked(string_view line)
{
    // Runs inside log callbacks too, so a failure is reported once and never logged from here
    if (_writeFailed) {
        return;
    }

    string text {line};
    text += '\n';

    fs::disk_write_file file {_path, fs::disk_write_mode::append};

    if (!file || !file.write(make_const_span(text.data(), text.size())) || !file.flush()) {
        _writeFailed = true;
    }
}

static auto ClassifyLogMessage(logging::type type, string_view message) -> string_view
{
    // Audit lines are already delivered under their own topic; log tags precede the text
    if (message.find("Agent audit: ") != string_view::npos) {
        return {};
    }

    if (ContainsCaseInsensitive(message, "ScriptException") || ContainsCaseInsensitive(message, "Script exception")) {
        return "script_exception";
    }

    if (ContainsCaseInsensitive(message, "assert") || ContainsCaseInsensitive(message, "verification")) {
        return "assertion";
    }

    if (ContainsCaseInsensitive(message, "fatal") || ContainsCaseInsensitive(message, "crash")) {
        return "fatal";
    }

    if (ContainsCaseInsensitive(message, "exception")) {
        return "exception";
    }

    if (type == logging::type::error || ContainsCaseInsensitive(message, "error :")) {
        return "error";
    }

    if (type == logging::type::warning) {
        return "warning";
    }

    return {};
}

static auto LogTypeToString(logging::type type) noexcept -> string_view
{
    switch (type) {
    case logging::type::info:
        return "info";
    case logging::type::info_section:
        return "info_section";
    case logging::type::warning:
        return "warning";
    case logging::type::error:
        return "error";
    default:
        break;
    }

    return "unknown";
}

static auto LogLevelRank(string_view level) noexcept -> int32_t
{
    if (level == "error") {
        return 2;
    }

    if (level == "warning") {
        return 1;
    }

    return 0;
}

static auto TrimText(string_view text) -> string_view
{
    size_t begin {text.find_first_not_of(" \t\r\n")};

    if (begin == string_view::npos) {
        return {};
    }

    size_t end {text.find_last_not_of(" \t\r\n")};

    return text.substr(begin, end - begin + 1);
}

static auto LimitText(string_view text, int32_t max_bytes) -> string_view
{
    return text.substr(0, std::min(text.size(), numeric_cast<size_t>(max_bytes)));
}

static auto ContainsCaseInsensitive(string_view text, string_view needle) noexcept -> bool
{
    if (needle.size() > text.size()) {
        return false;
    }

    for (size_t i {}; i + needle.size() <= text.size(); i++) {
        bool match {true};

        for (size_t j {}; j < needle.size(); j++) {
            char left {text[i + j]};
            char right {needle[j]};

            if (left >= 'A' && left <= 'Z') {
                left = numeric_cast<char>(left - 'A' + 'a');
            }

            if (right >= 'A' && right <= 'Z') {
                right = numeric_cast<char>(right - 'A' + 'a');
            }

            if (left != right) {
                match = false;
                break;
            }
        }

        if (match) {
            return true;
        }
    }

    return false;
}

static auto ParseDescriptorObject(string_view subject, string_view descriptor_json) -> nlohmann::json
{
    nlohmann::json descriptor {};
    descriptor = TrimText(descriptor_json).empty() ? nlohmann::json::object() : ParseJsonText(descriptor_json);

    if (!descriptor.is_object()) {
        throw AgentInterfaceException("Agent descriptor must be a JSON object", subject);
    }

    return descriptor;
}

static auto ReadDescriptorString(const nlohmann::json& descriptor, string_view subject, string_view key) -> string
{
    auto it {descriptor.find(key)};

    if (it == descriptor.end()) {
        return {};
    }

    if (!it->is_string()) {
        throw AgentInterfaceException("Agent descriptor value must be a string", subject, key);
    }

    return it->get<string>();
}

static auto ReadDescriptorBool(const nlohmann::json& descriptor, string_view subject, string_view key) -> bool
{
    auto it {descriptor.find(key)};

    if (it == descriptor.end()) {
        return false;
    }

    if (!it->is_boolean()) {
        throw AgentInterfaceException("Agent descriptor value must be a boolean", subject, key);
    }

    return it->get<bool>();
}

static auto ReadDescriptorScope(const nlohmann::json& descriptor, string_view subject) -> AgentScope
{
    string scope_name {ReadDescriptorString(descriptor, subject, "scope")};

    if (scope_name.empty()) {
        return AgentScope::Observe;
    }

    AgentScope scope {ParseAgentScopes(scope_name)};

    if (!IsSingleScope(scope)) {
        throw AgentInterfaceException("Agent descriptor scope must name exactly one scope", subject, scope_name);
    }

    return scope;
}

FO_END_NAMESPACE

#endif
