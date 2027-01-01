// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "BakingReport.h"
#include "BatchAppAgent.h"
#include "ConfigFile.h"
#include "Test_AgentHostHelpers.h"

#if FO_HAVE_AGENT_INTERFACE

FO_BEGIN_NAMESPACE

using namespace AgentHostTests;

static auto MakeAgentTestDir(string_view name) -> string
{
    auto base {std::filesystem::temp_directory_path() / std::format("fo_agent_{}_{}", name, std::chrono::steady_clock::now().time_since_epoch().count())};
    string dir {fs::path_to_string(base)};
    REQUIRE(fs::create_directories(dir));
    return dir;
}

static auto MakeAgentTestConfig() -> AgentHostConfig
{
    AgentHostConfig config {};
    config.AppRole = "Test";
    config.AppName = "AgentHostTest";
    config.Host = "127.0.0.1";
    config.Port = 0;
    config.MaxConnections = 4;
    config.MaxQueuedOperations = 4;
    config.MaxEvents = 64;
    config.MaxRetainedOperations = 16;
    config.SecretKeyTokens = {"secret", "token", "password"};
    return config;
}

static auto ReadAgentTestFile(string_view path) -> string
{
    optional<string> content {fs::read_file(path)};
    REQUIRE(content.has_value());
    return *content;
}

static auto MakeEchoTool(string_view name, AgentScope scope, AgentExecution execution) -> AgentToolDesc
{
    AgentToolDesc desc {};
    desc.Name = string {name};
    desc.Title = "Echo";
    desc.Description = "Returns its arguments";
    desc.Group = "test";
    desc.Scope = scope;
    desc.Execution = execution;
    desc.InputSchemaJson = R"({"type":"object","properties":{"text":{"type":"string","maxLength":16},"count":{"type":"integer","minimum":0}},"required":["text"],"additionalProperties":false})";
    return desc;
}

static auto EchoHandler(const AgentCall& call) -> optional<AgentToolResult>
{
    return AgentToolResult {.Success = true, .ResultJson = call.ArgumentsJson, .Error = {}};
}

TEST_CASE("AgentScopes")
{
    SECTION("ParsesFormatsAndCombines")
    {
        CHECK(ParseAgentScopes("observe, operate") == combine_enum(AgentScope::Observe, AgentScope::Operate));
        CHECK(ParseAgentScopes("all") == AgentScope::All);
        CHECK(ParseAgentScopes("") == AgentScope::None);
        CHECK(FormatAgentScopes(combine_enum(AgentScope::Control, AgentScope::Develop)) == "control,develop");
        CHECK(FormatAgentScopes(AgentScope::None) == "none");
        CHECK(IntersectAgentScopes(AgentScope::All, AgentScope::Control) == AgentScope::Control);
        CHECK(IsAgentScopeSubset(AgentScope::Observe, combine_enum(AgentScope::Observe, AgentScope::Operate)));
        CHECK_FALSE(IsAgentScopeSubset(AgentScope::Develop, combine_enum(AgentScope::Observe, AgentScope::Operate)));
        CHECK_THROWS_AS(ParseAgentScopes("observe,admin"), AgentInterfaceException);
    }
}

TEST_CASE("AgentHostConfiguration")
{
    SECTION("BuildCapLimitsRegistrations")
    {
        CHECK_THROWS_AS(AgentHost {AgentScope::Operate}, AgentInterfaceException);

        AgentHost host {combine_enum(AgentScope::Observe, AgentScope::Operate)};
        CHECK_THROWS_AS(host.RegisterTool(MakeEchoTool("test.develop", AgentScope::Develop, AgentExecution::MainLoop), EchoHandler), AgentInterfaceException);
        CHECK_THROWS_AS(host.RegisterTool(MakeEchoTool("test.multi", combine_enum(AgentScope::Observe, AgentScope::Operate), AgentExecution::MainLoop), EchoHandler), AgentInterfaceException);
        CHECK_THROWS_AS(host.RegisterTool(MakeEchoTool("bad name", AgentScope::Observe, AgentExecution::MainLoop), EchoHandler), AgentInterfaceException);
        CHECK_NOTHROW(host.RegisterTool(MakeEchoTool("test.operate", AgentScope::Operate, AgentExecution::MainLoop), EchoHandler));
        CHECK_THROWS_AS(host.RegisterTool(MakeEchoTool("test.operate", AgentScope::Operate, AgentExecution::MainLoop), EchoHandler), AgentInterfaceException);

        AgentToolDesc bad_schema {MakeEchoTool("test.schema", AgentScope::Observe, AgentExecution::MainLoop)};
        bad_schema.InputSchemaJson = R"({"type":"array"})";
        CHECK_THROWS_AS(host.RegisterTool(std::move(bad_schema), EchoHandler), AgentInterfaceException);
    }

    SECTION("RejectsUnsafeOrIncompleteConfiguration")
    {
        AgentHost host {AgentScope::All};

        AgentHostConfig limits {MakeAgentTestConfig()};
        limits.MaxQueuedOperations = 0;
        CHECK_THROWS_AS(host.Start(limits), AgentInterfaceException);

        AgentHostConfig remote {MakeAgentTestConfig()};
        remote.Host = "0.0.0.0";
        CHECK_THROWS_AS(host.Start(remote), AgentInterfaceException);

        AgentHostConfig token {MakeAgentTestConfig()};
        token.Tokens.emplace_back(AgentToken {.Label = "ops", .Secret = {}, .Scopes = AgentScope::Observe});
        CHECK_THROWS_AS(host.Start(token), AgentInterfaceException);

        AgentHostConfig no_observe {MakeAgentTestConfig()};
        no_observe.ScopeCap = AgentScope::Control;
        CHECK_THROWS_AS(host.Start(no_observe), AgentInterfaceException);

        AgentHostConfig negative_index {MakeAgentTestConfig()};
        negative_index.EmbeddedIndex = -1;
        CHECK_THROWS_AS(host.Start(negative_index), AgentInterfaceException);

        CHECK_FALSE(host.IsRunning());
    }

    SECTION("ConfigurationFromSettings")
    {
        GlobalSettings settings {false};
        settings.SetSettingValue(SettingNames::Agent_Port, "43100");
        settings.SetSettingValue(SettingNames::Agent_EmbeddedIndex, "2");
        settings.SetSettingValue(SettingNames::Agent_EndpointDir, "AgentEndpoints");
        settings.SetSettingValue(SettingNames::Agent_Scopes, "observe control");
        settings.SetSettingValue(SettingNames::Agent_Tokens, "ops:observe,operate:sec:ret");

        AgentHostConfig config {MakeAgentHostConfig(settings, "Client", "Game")};
        CHECK(config.AppRole == "Client");
        CHECK(config.AppName == "Game");
        CHECK(config.EmbeddedIndex == 2);
        CHECK(config.Port == 43102);
        CHECK(config.ScopeCap == combine_enum(AgentScope::Observe, AgentScope::Control));
        CHECK(config.EngineVersion == FO_ENGINE_VERSION);
        CHECK(config.EndpointFile.find(strex("client-{}-2.json", platform::get_current_process_id_str()).str()) != string::npos);
        REQUIRE(config.Tokens.size() == 1);
        CHECK(config.Tokens[0].Label == "ops");
        CHECK(config.Tokens[0].Scopes == combine_enum(AgentScope::Observe, AgentScope::Operate));
        CHECK(config.Tokens[0].Secret == "sec:ret");
        // The storage may hold credentials under a name that no secret token marks
        CHECK(std::ranges::find(config.SecretKeyTokens, SettingNames::DataBase_Storage) != config.SecretKeyTokens.end());

        settings.SetSettingValue(SettingNames::Agent_Port, "0");
        CHECK(MakeAgentHostConfig(settings, "Client", "Game").Port == 0);

        settings.SetSettingValue(SettingNames::Agent_Port, "65533");
        CHECK(MakeAgentHostConfig(settings, "Client", "Game").Port == 65535);

        settings.SetSettingValue(SettingNames::Agent_Port, "65534");
        CHECK_THROWS_AS(MakeAgentHostConfig(settings, "Client", "Game"), AgentInterfaceException);

        settings.SetSettingValue(SettingNames::Agent_Port, "0");
        settings.SetSettingValue(SettingNames::Agent_Tokens, "ops-observe-secret");
        CHECK_THROWS_AS(MakeAgentHostConfig(settings, "Client", "Game"), AgentInterfaceException);

        // The entry forgot its scopes, so a part of the secret stands in their place
        settings.SetSettingValue(SettingNames::Agent_Tokens, "ops:canary:secret");
        CHECK_THROWS_WITH(MakeAgentHostConfig(settings, "Client", "Game"), Catch::Matchers::ContainsSubstring("ops") && !Catch::Matchers::ContainsSubstring("canary"));
    }

    SECTION("ScriptDescriptors")
    {
        AgentToolDesc tool {ParseAgentToolDesc("lf.act", R"({"title":"Act","group":"lf","scope":"control","readOnly":false,"supportsDryRun":true,"inputSchema":{"type":"object","required":["type"]}})", AgentExecution::MainLoop)};
        CHECK(tool.Name == "lf.act");
        CHECK(tool.Title == "Act");
        CHECK(tool.Group == "lf");
        CHECK(tool.Scope == AgentScope::Control);
        CHECK(tool.Execution == AgentExecution::MainLoop);
        CHECK(tool.SupportsDryRun);
        CHECK(nlohmann::json::parse(tool.InputSchemaJson)["required"] == nlohmann::json {"type"});

        CHECK(ParseAgentToolDesc("lf.empty", "", AgentExecution::MainLoop).Scope == AgentScope::Observe);
        CHECK_THROWS_AS(ParseAgentToolDesc("lf.bad", R"({"scop":"control"})", AgentExecution::MainLoop), AgentInterfaceException);
        CHECK_THROWS_AS(ParseAgentToolDesc("lf.bad", R"({"scope":"observe,control"})", AgentExecution::MainLoop), AgentInterfaceException);
        CHECK_THROWS_AS(ParseAgentToolDesc("lf.bad", R"({"readOnly":"yes"})", AgentExecution::MainLoop), AgentInterfaceException);
        CHECK_THROWS_AS(ParseAgentToolDesc("lf.bad", R"({"inputSchema":[]})", AgentExecution::MainLoop), AgentInterfaceException);
        CHECK_THROWS_AS(ParseAgentToolDesc("lf.bad", "[]", AgentExecution::MainLoop), AgentInterfaceException);

        AgentResourceDesc resource {ParseAgentResourceDesc("lf://client/observation", R"({"name":"Observation","scope":"observe"})")};
        CHECK(resource.Uri == "lf://client/observation");
        CHECK(resource.Name == "Observation");
        CHECK(resource.Scope == AgentScope::Observe);
        CHECK_THROWS_AS(ParseAgentResourceDesc("lf://client/observation", R"({"title":"Observation"})"), AgentInterfaceException);
    }

    SECTION("EphemeralPortAndEndpointFile")
    {
        string dir {MakeAgentTestDir("endpoint")};
        auto cleanup {scope_exit([&dir]() noexcept { (void)fs::remove_dir_tree(dir); })};
        string endpoint_path {strex("{}/Agent/endpoint.json", dir).str()};

        AgentHost host {AgentScope::All};
        AgentHostConfig config {MakeAgentTestConfig()};
        config.EndpointFile = endpoint_path;
        config.InstanceId = "instance-1";
        host.Start(config);

        REQUIRE(host.IsRunning());
        REQUIRE(host.GetPort() != 0);
        CHECK_THROWS_AS(host.Start(MakeAgentTestConfig()), AgentInterfaceException);

        nlohmann::json endpoint {};
        endpoint = nlohmann::json::parse(ReadAgentTestFile(endpoint_path));
        CHECK(endpoint["port"].get<uint16_t>() == host.GetPort());
        CHECK(endpoint["host"] == "127.0.0.1");
        CHECK(endpoint["appRole"] == "Test");
        CHECK(endpoint["instanceId"] == "instance-1");
        CHECK(endpoint["protocolVersion"].get<string>() == AgentHost::PROTOCOL_VERSION);
        CHECK_FALSE(endpoint.contains("token"));

        host.Stop();
        CHECK_FALSE(host.IsRunning());
        CHECK_FALSE(fs::exists(endpoint_path));
    }

    SECTION("FailedStartReleasesTheHost")
    {
        string dir {MakeAgentTestDir("failed_start")};
        auto cleanup {scope_exit([&dir]() noexcept { (void)fs::remove_dir_tree(dir); })};
        string blocker_path {strex("{}/blocker", dir).str()};
        REQUIRE(fs::write_file(blocker_path, "file"));

        AgentHost host {AgentScope::All};
        AgentHostConfig config {MakeAgentTestConfig()};
        config.EndpointFile = strex("{}/endpoint.json", blocker_path).str();

        CHECK_THROWS_AS(host.Start(config), AgentInterfaceException);
        CHECK_FALSE(host.IsRunning());

        // The same port binds again only if the failed start closed its listener
        uint16_t failed_port {host.GetPort()};
        REQUIRE(failed_port != 0);

        AgentHostConfig retry {MakeAgentTestConfig()};
        retry.Port = failed_port;
        host.Start(retry);

        CHECK(host.IsRunning());
        CHECK(host.GetPort() == failed_port);

        host.Stop();
        CHECK_FALSE(host.IsRunning());
    }
}

TEST_CASE("AgentHostProtocol")
{
    SECTION("InitializeIsRequiredAndReportsIdentity")
    {
        AgentHost host {combine_enum(AgentScope::Observe, AgentScope::Control)};
        AgentHostConfig config {MakeAgentTestConfig()};
        config.InstanceId = "identity";
        config.EngineVersion = "1.2.3";
        host.Start(config);

        AgentTestClient client {host.GetPort()};
        CHECK(GetAgentTestErrorCode(client.Call("ping", nlohmann::json::object())) == -32001);
        CHECK(GetAgentTestErrorCode(client.Call("initialize", {{"protocolVersion", "fonline-agent/0"}})) == -32602);
        CHECK(GetAgentTestErrorCode(client.CallLine("{not json")) == -32700);
        CHECK(GetAgentTestErrorCode(client.CallLine(R"({"jsonrpc":"1.0","id":1,"method":"ping"})")) == -32600);

        nlohmann::json initialized {};
        initialized = GetAgentTestResult(client.Initialize());
        CHECK(initialized["protocolVersion"].get<string>() == AgentHost::PROTOCOL_VERSION);
        CHECK(initialized["app"]["instanceId"] == "identity");
        CHECK(initialized["app"]["engineVersion"] == "1.2.3");
        CHECK(initialized["grantedScopes"] == nlohmann::json {"observe", "control"});
        CHECK(initialized["tokenLabel"] == "loopback");

        CHECK(GetAgentTestResult(client.Call("ping", nlohmann::json::object()))["ok"] == true);
        CHECK(GetAgentTestResult(client.Call("status", nlohmann::json::object()))["running"] == true);
        CHECK(GetAgentTestErrorCode(client.Call("observe", nlohmann::json::object())) == -32601);

        nlohmann::json info {};
        info = GetAgentTestResult(client.Call("tools/call", {{"name", "app.info"}}));
        CHECK(info["status"] == "completed");
        CHECK(info["success"] == true);
        CHECK(info["result"]["appName"] == "AgentHostTest");
        CHECK(info["result"]["buildScopeCap"] == nlohmann::json {"observe", "control"});
    }

    SECTION("TokensGrantScopesAndHideTools")
    {
        AgentHost host {AgentScope::All};
        host.RegisterTool(MakeEchoTool("test.control", AgentScope::Control, AgentExecution::Immediate), EchoHandler);

        AgentHostConfig config {MakeAgentTestConfig()};
        config.Tokens.emplace_back(AgentToken {.Label = "watcher", .Secret = "watch-secret", .Scopes = AgentScope::Observe});
        config.Tokens.emplace_back(AgentToken {.Label = "player", .Secret = "play-secret", .Scopes = combine_enum(AgentScope::Observe, AgentScope::Control)});
        host.Start(config);

        AgentTestClient anonymous {host.GetPort()};
        CHECK(GetAgentTestErrorCode(anonymous.Initialize()) == -32001);
        CHECK(GetAgentTestErrorCode(anonymous.Initialize("wrong")) == -32001);
        CHECK(GetAgentTestErrorCode(anonymous.Call("tools/list", nlohmann::json::object())) == -32001);

        AgentTestClient watcher {host.GetPort()};
        CHECK(GetAgentTestResult(watcher.Initialize("watch-secret"))["tokenLabel"] == "watcher");
        vector<string> watcher_tools {ListToolNames(GetAgentTestResult(watcher.Call("tools/list", nlohmann::json::object())))};
        CHECK(std::ranges::find(watcher_tools, "app.info") != watcher_tools.end());
        CHECK(std::ranges::find(watcher_tools, "test.control") == watcher_tools.end());
        CHECK(GetAgentTestErrorCode(watcher.Call("tools/call", {{"name", "test.control"}, {"arguments", {{"text", "hi"}}}})) == -32003);

        AgentTestClient player {host.GetPort()};
        CHECK(GetAgentTestResult(player.Initialize("play-secret"))["grantedScopes"] == nlohmann::json {"observe", "control"});
        CHECK(GetAgentTestResult(player.Call("tools/call", {{"name", "test.control"}, {"arguments", {{"text", "hi"}}}}))["result"]["text"] == "hi");

        AgentTestClient narrowed {host.GetPort()};
        CHECK(GetAgentTestResult(narrowed.Initialize("play-secret", {"observe"}))["grantedScopes"] == nlohmann::json {"observe"});
        CHECK(GetAgentTestErrorCode(narrowed.Call("tools/call", {{"name", "test.control"}, {"arguments", {{"text", "hi"}}}})) == -32003);

        CHECK(ListToolNames(GetAgentTestResult(player.Call("tools/list", {{"group", "test"}}))) == vector<string> {"test.control"});
    }

    SECTION("RuntimeCapNarrowsBuildCap")
    {
        AgentHost host {AgentScope::All};
        host.RegisterTool(MakeEchoTool("test.develop", AgentScope::Develop, AgentExecution::Immediate), EchoHandler);

        AgentHostConfig config {MakeAgentTestConfig()};
        config.ScopeCap = combine_enum(AgentScope::Observe, AgentScope::Control);
        host.Start(config);

        AgentTestClient client {host.GetPort()};
        CHECK(GetAgentTestResult(client.Initialize())["grantedScopes"] == nlohmann::json {"observe", "control"});
        CHECK(GetAgentTestErrorCode(client.Call("tools/call", {{"name", "test.develop"}, {"arguments", {{"text", "hi"}}}})) == -32003);
    }

    SECTION("ArgumentsFollowTheInputSchema")
    {
        AgentHost host {AgentScope::All};
        host.RegisterTool(MakeEchoTool("test.echo", AgentScope::Observe, AgentExecution::Immediate), EchoHandler);
        host.Start(MakeAgentTestConfig());

        AgentTestClient client {host.GetPort()};
        GetAgentTestResult(client.Initialize());

        CHECK(GetAgentTestErrorCode(client.Call("tools/call", {{"name", "test.echo"}})) == -32602);
        CHECK(GetAgentTestErrorCode(client.Call("tools/call", {{"name", "test.echo"}, {"arguments", {{"text", 5}}}})) == -32602);
        CHECK(GetAgentTestErrorCode(client.Call("tools/call", {{"name", "test.echo"}, {"arguments", {{"text", "hi"}, {"extra", 1}}}})) == -32602);
        CHECK(GetAgentTestErrorCode(client.Call("tools/call", {{"name", "test.echo"}, {"arguments", {{"text", "hi"}, {"count", -1}}}})) == -32602);
        CHECK(GetAgentTestErrorCode(client.Call("tools/call", {{"name", "test.echo"}, {"arguments", {{"text", "a very long text value"}}}})) == -32602);
        CHECK(GetAgentTestErrorCode(client.Call("tools/call", {{"name", "test.echo"}, {"arguments", "text"}})) == -32602);
        CHECK(GetAgentTestErrorCode(client.Call("tools/call", {{"name", "test.missing"}})) == -32004);
        CHECK(GetAgentTestErrorCode(client.Call("tools/call", {{"name", "test.echo"}, {"arguments", {{"text", "hi"}}}, {"dryRun", true}})) == -32602);

        nlohmann::json echo {};
        echo = GetAgentTestResult(client.Call("tools/call", {{"name", "test.echo"}, {"arguments", {{"text", "hi"}, {"count", 3}}}}));
        CHECK(echo["result"]["count"] == 3);
    }

    SECTION("OversizedRequestClosesTheConnection")
    {
        AgentHost host {AgentScope::All};
        host.Start(MakeAgentTestConfig());

        AgentTestClient client {host.GetPort()};
        client.Send(string(numeric_cast<size_t>(AgentHost::MAX_LINE_BYTES) + 16, 'x'));

        optional<string> response {client.ReadLine()};
        REQUIRE(response.has_value());
        CHECK(GetAgentTestErrorCode(nlohmann::json::parse(*response)) == -32600);
        CHECK_FALSE(client.ReadLine().has_value());
    }

    SECTION("ConnectionLimitIsEnforced")
    {
        AgentHost host {AgentScope::All};
        AgentHostConfig config {MakeAgentTestConfig()};
        config.MaxConnections = 1;
        host.Start(config);

        AgentTestClient first {host.GetPort()};
        GetAgentTestResult(first.Initialize());

        AgentTestClient second {host.GetPort()};
        optional<string> rejection {second.ReadLine()};
        REQUIRE(rejection.has_value());
        CHECK(GetAgentTestErrorCode(nlohmann::json::parse(*rejection)) == -32002);

        CHECK(GetAgentTestResult(first.Call("ping", nlohmann::json::object()))["ok"] == true);
    }

    SECTION("ClosedConnectionsReleaseTheirSlots")
    {
        AgentHost host {AgentScope::All};
        AgentHostConfig config {MakeAgentTestConfig()};
        config.MaxConnections = 2;
        host.Start(config);

        AgentTestClient held {host.GetPort()};
        GetAgentTestResult(held.Initialize());

        // Each short client closes and the next connects at once, as gateway reads do
        for (int32_t i {0}; i < 32; i++) {
            AgentTestClient short_lived {host.GetPort()};
            GetAgentTestResult(short_lived.Initialize());
        }

        CHECK(GetAgentTestResult(held.Call("ping", nlohmann::json::object()))["ok"] == true);
    }
}

TEST_CASE("AgentHostOperations")
{
    SECTION("MainLoopToolsRunOnlyInDispatch")
    {
        AgentHost host {AgentScope::All};
        std::atomic_int calls {};
        host.RegisterTool(MakeEchoTool("test.loop", AgentScope::Control, AgentExecution::MainLoop), [&calls](const AgentCall& call) -> optional<AgentToolResult> {
            calls++;
            return EchoHandler(call);
        });
        host.Start(MakeAgentTestConfig());

        AgentTestClient client {host.GetPort()};
        GetAgentTestResult(client.Initialize());

        nlohmann::json queued {};
        queued = GetAgentTestResult(client.Call("tools/call", {{"name", "test.loop"}, {"arguments", {{"text", "loop"}}}, {"waitMs", 0}}));
        CHECK(queued["status"] == "queued");
        CHECK(calls == 0);

        uint64_t operation_id {queued["operationId"].get<uint64_t>()};
        host.DispatchMainLoop();
        CHECK(calls == 1);

        nlohmann::json completed {};
        completed = GetAgentTestResult(client.Call("operations/get", {{"operationId", operation_id}}));
        CHECK(completed["status"] == "completed");
        CHECK(completed["result"]["text"] == "loop");

        nlohmann::json events {};
        events = GetAgentTestResult(client.Call("events/read", {{"topics", {"operation"}}}));
        REQUIRE(events["events"].size() == 1);
        CHECK(events["events"][0]["topic"] == "operation.completed");
        CHECK(events["events"][0]["data"]["operationId"] == operation_id);
        CHECK(GetAgentTestErrorCode(client.Call("operations/get", {{"operationId", 999}})) == -32004);
    }

    SECTION("CallWaitsForTheMainLoop")
    {
        AgentHost host {AgentScope::All};
        host.RegisterTool(MakeEchoTool("test.loop", AgentScope::Control, AgentExecution::MainLoop), EchoHandler);
        host.Start(MakeAgentTestConfig());

        std::atomic_bool stop_loop {};
        thread loop {run_thread("AgentTestLoop", [&host, &stop_loop] {
            while (!stop_loop) {
                host.DispatchMainLoop();
                coarse_sleep(std::chrono::milliseconds(5));
            }
        })};
        auto join_loop {scope_exit([&]() noexcept {
            stop_loop = true;
            safe_call([&loop] { loop.join(); });
        })};

        AgentTestClient client {host.GetPort()};
        GetAgentTestResult(client.Initialize());

        nlohmann::json completed {};
        completed = GetAgentTestResult(client.Call("tools/call", {{"name", "test.loop"}, {"arguments", {{"text", "wait"}}}}));
        CHECK(completed["status"] == "completed");
        CHECK(completed["result"]["text"] == "wait");
    }

    SECTION("WakeupSignalsMainLoopWorkOnly")
    {
        AgentHost host {AgentScope::All};
        std::atomic_int wakeups {};
        host.RegisterTool(MakeEchoTool("test.loop", AgentScope::Control, AgentExecution::MainLoop), EchoHandler);
        host.RegisterTool(MakeEchoTool("test.now", AgentScope::Observe, AgentExecution::Immediate), EchoHandler);
        host.SetMainLoopWakeup([&wakeups] { wakeups++; });
        host.Start(MakeAgentTestConfig());

        CHECK_THROWS_AS(host.SetMainLoopWakeup([] { }), AgentInterfaceException);

        AgentTestClient client {host.GetPort()};
        GetAgentTestResult(client.Initialize());

        nlohmann::json immediate {};
        immediate = GetAgentTestResult(client.Call("tools/call", {{"name", "test.now"}, {"arguments", {{"text", "now"}}}}));
        CHECK(immediate["status"] == "completed");
        CHECK(wakeups == 0);

        nlohmann::json queued {};
        queued = GetAgentTestResult(client.Call("tools/call", {{"name", "test.loop"}, {"arguments", {{"text", "loop"}}}, {"waitMs", 0}}));
        CHECK(queued["status"] == "queued");
        CHECK(wakeups == 1);

        host.DispatchMainLoop();

        nlohmann::json completed {};
        completed = GetAgentTestResult(client.Call("operations/get", {{"operationId", queued["operationId"]}}));
        CHECK(completed["status"] == "completed");
    }

    SECTION("WorkerToolsRunWithoutTheMainLoop")
    {
        AgentHost host {AgentScope::All};
        host.RegisterTool(MakeEchoTool("test.worker", AgentScope::Develop, AgentExecution::Worker), EchoHandler);
        host.Start(MakeAgentTestConfig());

        AgentTestClient client {host.GetPort()};
        GetAgentTestResult(client.Initialize());

        nlohmann::json completed {};
        completed = GetAgentTestResult(client.Call("tools/call", {{"name", "test.worker"}, {"arguments", {{"text", "work"}}}}));
        CHECK(completed["status"] == "completed");
        CHECK(completed["result"]["text"] == "work");
    }

    SECTION("AsyncHandlersCompleteLater")
    {
        AgentHost host {AgentScope::All};
        std::atomic<uint64_t> pending_id {};
        host.RegisterTool(MakeEchoTool("test.async", AgentScope::Control, AgentExecution::MainLoop), [&host, &pending_id](const AgentCall& call) -> optional<AgentToolResult> {
            pending_id = call.OperationId;
            host.ReportProgress(call.OperationId, 0.5, "half");
            return std::nullopt;
        });
        host.Start(MakeAgentTestConfig());

        AgentTestClient client {host.GetPort()};
        GetAgentTestResult(client.Initialize());

        nlohmann::json queued {};
        queued = GetAgentTestResult(client.Call("tools/call", {{"name", "test.async"}, {"arguments", {{"text", "x"}}}, {"waitMs", 0}}));
        host.DispatchMainLoop();

        uint64_t operation_id {queued["operationId"].get<uint64_t>()};
        REQUIRE(pending_id == operation_id);

        nlohmann::json running {};
        running = GetAgentTestResult(client.Call("operations/get", {{"operationId", operation_id}}));
        CHECK(running["status"] == "running");
        CHECK(running["progress"] == 0.5);
        CHECK(running["message"] == "half");
        CHECK_FALSE(host.IsCancelRequested(operation_id));
        CHECK_THROWS_AS(host.CancelOperation(operation_id, "gave up"), AgentInterfaceException);

        CHECK(GetAgentTestResult(client.Call("operations/cancel", {{"operationId", operation_id}}))["cancelRequested"] == true);
        CHECK(host.IsCancelRequested(operation_id));

        host.CancelOperation(operation_id, "stopped on request");

        nlohmann::json cancelled {};
        cancelled = GetAgentTestResult(client.Call("operations/get", {{"operationId", operation_id}}));
        CHECK(cancelled["status"] == "cancelled");
        CHECK(cancelled["error"] == "stopped on request");

        nlohmann::json events {};
        events = GetAgentTestResult(client.Call("events/read", {{"topics", {"operation"}}}));
        REQUIRE_FALSE(events["events"].empty());
        CHECK(events["events"].back()["data"]["status"] == "cancelled");

        CHECK_THROWS_AS(host.CancelOperation(operation_id, "again"), AgentInterfaceException);
        CHECK_THROWS_AS(host.CompleteOperation(operation_id, AgentToolResult {.Success = true, .ResultJson = {}, .Error = {}}), AgentInterfaceException);
        CHECK_THROWS_AS(host.CompleteOperation(operation_id + 100, AgentToolResult {.Success = true, .ResultJson = {}, .Error = {}}), AgentInterfaceException);
        CHECK_THROWS_AS(host.CancelOperation(operation_id + 100, "unknown"), AgentInterfaceException);
    }

    SECTION("FailingAfterACancelRequestStaysFailed")
    {
        AgentHost host {AgentScope::All};
        host.RegisterTool(MakeEchoTool("test.async", AgentScope::Control, AgentExecution::MainLoop), [](const AgentCall&) -> optional<AgentToolResult> { return std::nullopt; });
        host.Start(MakeAgentTestConfig());

        AgentTestClient client {host.GetPort()};
        GetAgentTestResult(client.Initialize());

        uint64_t operation_id {GetAgentTestResult(client.Call("tools/call", {{"name", "test.async"}, {"arguments", {{"text", "x"}}}, {"waitMs", 0}}))["operationId"].get<uint64_t>()};
        host.DispatchMainLoop();
        GetAgentTestResult(client.Call("operations/cancel", {{"operationId", operation_id}}));
        host.CompleteOperation(operation_id, AgentToolResult {.Success = false, .ResultJson = {}, .Error = "broke while stopping"});

        nlohmann::json failed {};
        failed = GetAgentTestResult(client.Call("operations/get", {{"operationId", operation_id}}));
        CHECK(failed["status"] == "failed");
        CHECK(failed["error"] == "broke while stopping");
    }

    SECTION("RunningLimitRejectsAsynchronousCalls")
    {
        AgentHost host {AgentScope::All};
        host.RegisterTool(MakeEchoTool("test.async", AgentScope::Control, AgentExecution::MainLoop), [](const AgentCall&) -> optional<AgentToolResult> { return std::nullopt; });
        host.RegisterTool(MakeEchoTool("test.now", AgentScope::Observe, AgentExecution::Immediate), EchoHandler);
        AgentHostConfig config {MakeAgentTestConfig()};
        config.MaxRunningOperations = 2;
        host.Start(config);

        AgentTestClient client {host.GetPort()};
        GetAgentTestResult(client.Initialize());

        nlohmann::json params {{"name", "test.async"}, {"arguments", {{"text", "x"}}}, {"waitMs", 0}};
        uint64_t first_id {GetAgentTestResult(client.Call("tools/call", params))["operationId"].get<uint64_t>()};
        GetAgentTestResult(client.Call("tools/call", params));
        host.DispatchMainLoop();
        host.DispatchMainLoop();

        nlohmann::json rejected {};
        rejected = client.Call("tools/call", params);
        CHECK(GetAgentTestErrorCode(rejected) == -32002);
        CHECK(rejected["error"]["message"].get<string>().find("Too many running operations") != string::npos);
        CHECK(GetAgentTestResult(client.Call("tools/call", {{"name", "test.now"}, {"arguments", {{"text", "now"}}}}))["status"] == "completed");
        CHECK(GetAgentTestResult(client.Call("status", nlohmann::json::object()))["maxRunningOperations"] == 2);

        host.CompleteOperation(first_id, AgentToolResult {.Success = true, .ResultJson = {}, .Error = {}});
        CHECK(GetAgentTestResult(client.Call("tools/call", params))["status"] == "queued");
    }

    SECTION("QueuedOperationsCanBeCancelled")
    {
        AgentHost host {AgentScope::All};
        std::atomic_int calls {};
        host.RegisterTool(MakeEchoTool("test.loop", AgentScope::Control, AgentExecution::MainLoop), [&calls](const AgentCall& call) -> optional<AgentToolResult> {
            calls++;
            return EchoHandler(call);
        });
        host.Start(MakeAgentTestConfig());

        AgentTestClient client {host.GetPort()};
        GetAgentTestResult(client.Initialize());

        uint64_t operation_id {GetAgentTestResult(client.Call("tools/call", {{"name", "test.loop"}, {"arguments", {{"text", "x"}}}, {"waitMs", 0}}))["operationId"].get<uint64_t>()};
        CHECK(GetAgentTestResult(client.Call("operations/cancel", {{"operationId", operation_id}}))["status"] == "cancelled");

        host.DispatchMainLoop();
        CHECK(calls == 0);
    }

    SECTION("QueueLimitRejectsCalls")
    {
        AgentHost host {AgentScope::All};
        host.RegisterTool(MakeEchoTool("test.loop", AgentScope::Control, AgentExecution::MainLoop), EchoHandler);
        AgentHostConfig config {MakeAgentTestConfig()};
        config.MaxQueuedOperations = 2;
        host.Start(config);

        AgentTestClient client {host.GetPort()};
        GetAgentTestResult(client.Initialize());

        nlohmann::json params {{"name", "test.loop"}, {"arguments", {{"text", "x"}}}, {"waitMs", 0}};
        GetAgentTestResult(client.Call("tools/call", params));
        GetAgentTestResult(client.Call("tools/call", params));
        CHECK(GetAgentTestErrorCode(client.Call("tools/call", params)) == -32002);

        host.DispatchMainLoop();
        CHECK(GetAgentTestResult(client.Call("tools/call", params))["status"] == "queued");
    }

    SECTION("HandlerFailuresReachThePeerAndTheLoop")
    {
        AgentHost host {AgentScope::All};
        host.RegisterTool(MakeEchoTool("test.throw", AgentScope::Control, AgentExecution::MainLoop), [](const AgentCall&) -> optional<AgentToolResult> { throw GenericException("Handler failure"); });
        host.RegisterTool(MakeEchoTool("test.invalid", AgentScope::Control, AgentExecution::Immediate), [](const AgentCall&) -> optional<AgentToolResult> { return AgentToolResult {.Success = true, .ResultJson = "{broken", .Error = {}}; });
        host.Start(MakeAgentTestConfig());

        AgentTestClient client {host.GetPort()};
        GetAgentTestResult(client.Initialize());

        uint64_t operation_id {GetAgentTestResult(client.Call("tools/call", {{"name", "test.throw"}, {"arguments", {{"text", "x"}}}, {"waitMs", 0}}))["operationId"].get<uint64_t>()};
        CHECK_THROWS_AS(host.DispatchMainLoop(), GenericException);

        nlohmann::json failed {};
        failed = GetAgentTestResult(client.Call("operations/get", {{"operationId", operation_id}}));
        CHECK(failed["status"] == "failed");
        CHECK(failed["error"].get<string>().find("Handler failure") != string::npos);

        nlohmann::json invalid {};
        invalid = GetAgentTestResult(client.Call("tools/call", {{"name", "test.invalid"}, {"arguments", {{"text", "x"}}}}));
        CHECK(invalid["status"] == "failed");
        CHECK(invalid["error"] == "Tool result is not valid JSON");
    }

    SECTION("StopFailsUnfinishedOperations")
    {
        AgentHost host {AgentScope::All};
        host.RegisterTool(MakeEchoTool("test.loop", AgentScope::Control, AgentExecution::MainLoop), EchoHandler);
        host.Start(MakeAgentTestConfig());

        uint64_t operation_id {};

        {
            AgentTestClient client {host.GetPort()};
            GetAgentTestResult(client.Initialize());
            operation_id = GetAgentTestResult(client.Call("tools/call", {{"name", "test.loop"}, {"arguments", {{"text", "x"}}}, {"waitMs", 0}}))["operationId"].get<uint64_t>();
        }

        host.Stop();
        CHECK(host.IsCancelRequested(operation_id));
        CHECK_NOTHROW(host.CompleteOperation(operation_id, AgentToolResult {.Success = true, .ResultJson = {}, .Error = {}}));
    }
}

TEST_CASE("AgentHostAudit")
{
    SECTION("OperateCallsNeedReasonsAndLeaveRecords")
    {
        string dir {MakeAgentTestDir("audit")};
        auto cleanup {scope_exit([&dir]() noexcept { (void)fs::remove_dir_tree(dir); })};
        string audit_path {strex("{}/agent-audit.jsonl", dir).str()};

        AgentHost host {combine_enum(AgentScope::Observe, AgentScope::Operate)};
        AgentToolDesc desc {};
        desc.Name = "test.announce";
        desc.Scope = AgentScope::Operate;
        desc.Execution = AgentExecution::Immediate;
        desc.Destructive = true;
        desc.SupportsDryRun = true;
        desc.InputSchemaJson = R"({"type":"object","properties":{"text":{"type":"string"},"apiToken":{"type":"string"}},"required":["text"]})";
        bool last_dry_run {};
        host.RegisterTool(std::move(desc), [&last_dry_run](const AgentCall& call) -> optional<AgentToolResult> {
            last_dry_run = call.DryRun;
            return AgentToolResult {.Success = true, .ResultJson = R"({"sent":true})", .Error = {}};
        });

        vector<string> hook_records {};
        std::atomic_int wakeups {};
        host.SetAuditHandler([&hook_records](string_view record) { hook_records.emplace_back(record); });
        host.SetMainLoopWakeup([&wakeups] { wakeups++; });

        AgentHostConfig config {MakeAgentTestConfig()};
        config.AuditFile = audit_path;
        config.AuditEveryCall = true;
        config.Tokens.emplace_back(AgentToken {.Label = "ops-agent", .Secret = "ops-secret", .Scopes = combine_enum(AgentScope::Observe, AgentScope::Operate)});
        config.Tokens.emplace_back(AgentToken {.Label = "watcher", .Secret = "watch-secret", .Scopes = AgentScope::Observe});
        host.Start(config);

        AgentTestClient ops {host.GetPort()};
        GetAgentTestResult(ops.Initialize("ops-secret"));

        nlohmann::json arguments {{"text", "Restart soon"}, {"apiToken", "hidden-value"}};
        CHECK(GetAgentTestErrorCode(ops.Call("tools/call", {{"name", "test.announce"}, {"arguments", arguments}})) == -32602);

        nlohmann::json actor {{"kind", "ops-card"}, {"id", "card-1"}};
        nlohmann::json sent {};
        sent = GetAgentTestResult(ops.Call("tools/call", {{"name", "test.announce"}, {"arguments", arguments}, {"actor", actor}, {"reason", "Planned restart"}, {"dryRun", true}}));
        CHECK(sent["status"] == "completed");
        CHECK(last_dry_run);

        GetAgentTestResult(ops.Call("tools/call", {{"name", "app.status"}}));

        vector<nlohmann::json> records {};
        string audit_text {ReadAgentTestFile(audit_path)};

        for (string_view rest {audit_text}; !rest.empty();) {
            size_t line_end {rest.find('\n')};
            REQUIRE(line_end != string_view::npos);
            records.emplace_back(nlohmann::json::parse(rest.substr(0, line_end)));
            rest = rest.substr(line_end + 1);
        }

        REQUIRE(records.size() == 4);
        CHECK(records[0]["type"] == "call");
        CHECK(records[0]["tool"] == "test.announce");
        CHECK(records[0]["token"] == "ops-agent");
        CHECK(records[0]["actor"] == actor);
        CHECK(records[0]["reason"] == "Planned restart");
        CHECK(records[0]["dryRun"] == true);
        CHECK(records[0]["arguments"]["text"] == "Restart soon");
        CHECK(records[0]["arguments"]["apiToken"] == "***");
        CHECK(audit_text.find("hidden-value") == string::npos);
        CHECK(records[1]["type"] == "result");
        CHECK(records[1]["status"] == "completed");
        CHECK(records[2]["tool"] == "app.status");

        // Every record waiting for the project hook asks the owner for a main-loop pass
        CHECK(hook_records.empty());
        CHECK(wakeups == 4);
        host.DispatchMainLoop();
        CHECK(hook_records.size() == 4);

        nlohmann::json ops_events {};
        ops_events = GetAgentTestResult(ops.Call("events/read", {{"topics", {"app.audit"}}}));
        CHECK(ops_events["events"].size() == 4);

        AgentTestClient watcher {host.GetPort()};
        GetAgentTestResult(watcher.Initialize("watch-secret"));
        nlohmann::json watcher_events {};
        watcher_events = GetAgentTestResult(watcher.Call("events/read", {{"topics", {"app.audit"}}}));
        CHECK(watcher_events["events"].empty());
    }

    SECTION("AuditFailureCancelsTheCall")
    {
        string dir {MakeAgentTestDir("audit_fail")};
        auto cleanup {scope_exit([&dir]() noexcept { (void)fs::remove_dir_tree(dir); })};

        AgentHost host {AgentScope::All};
        std::atomic_int calls {};
        host.RegisterTool(MakeEchoTool("test.develop", AgentScope::Develop, AgentExecution::Immediate), [&calls](const AgentCall& call) -> optional<AgentToolResult> {
            calls++;
            return EchoHandler(call);
        });

        AgentHostConfig config {MakeAgentTestConfig()};
        config.AuditFile = strex("{}/missing/agent-audit.jsonl", dir).str();
        host.Start(config);

        AgentTestClient client {host.GetPort()};
        GetAgentTestResult(client.Initialize());

        CHECK(GetAgentTestErrorCode(client.Call("tools/call", {{"name", "test.develop"}, {"arguments", {{"text", "x"}}}})) == -32005);
        CHECK(calls == 0);

        // Observe calls are not audited unless the host audits every call
        CHECK(GetAgentTestResult(client.Call("tools/call", {{"name", "app.status"}}))["status"] == "completed");
    }

    SECTION("PolicyDeniesCallsBeforeTheyRun")
    {
        string dir {MakeAgentTestDir("audit_policy")};
        auto cleanup {scope_exit([&dir]() noexcept { (void)fs::remove_dir_tree(dir); })};
        string audit_path {strex("{}/agent-audit.jsonl", dir).str()};

        AgentHost host {AgentScope::All};
        std::atomic_int calls {};
        host.RegisterTool(MakeEchoTool("test.develop", AgentScope::Develop, AgentExecution::Immediate), [&calls](const AgentCall& call) -> optional<AgentToolResult> {
            calls++;
            return EchoHandler(call);
        });
        host.SetCallPolicy([](const AgentCall& call, const AgentToolDesc& desc) -> string {
            if (desc.Scope == AgentScope::Develop && call.ActorJson.find("intern") != string::npos) {
                return "interns may not develop";
            }

            return {};
        });

        AgentHostConfig config {MakeAgentTestConfig()};
        config.AuditFile = audit_path;
        host.Start(config);

        CHECK_THROWS_AS(host.SetCallPolicy({}), AgentInterfaceException);

        AgentTestClient client {host.GetPort()};
        GetAgentTestResult(client.Initialize());

        nlohmann::json denied {};
        denied = client.Call("tools/call", {{"name", "test.develop"}, {"arguments", {{"text", "x"}}}, {"actor", {{"kind", "intern"}}}});
        CHECK(GetAgentTestErrorCode(denied) == -32003);
        CHECK(denied["error"]["message"].get<string>().find("interns may not develop") != string::npos);
        CHECK(calls == 0);

        CHECK(GetAgentTestResult(client.Call("tools/call", {{"name", "test.develop"}, {"arguments", {{"text", "x"}}}, {"actor", {{"kind", "lead"}}}}))["status"] == "completed");
        CHECK(calls == 1);

        string audit_text {ReadAgentTestFile(audit_path)};
        nlohmann::json first_record {};
        first_record = nlohmann::json::parse(audit_text.substr(0, audit_text.find('\n')));
        CHECK(first_record["type"] == "denied");
        CHECK(first_record["tool"] == "test.develop");
        CHECK(first_record["actor"]["kind"] == "intern");
    }

    SECTION("OperateCallsAreRateLimitedPerToken")
    {
        AgentHost host {AgentScope::All};
        std::atomic_int calls {};
        host.RegisterTool(MakeEchoTool("test.operate", AgentScope::Operate, AgentExecution::Immediate), [&calls](const AgentCall& call) -> optional<AgentToolResult> {
            calls++;
            return EchoHandler(call);
        });

        AgentHostConfig config {MakeAgentTestConfig()};
        config.OperateCallsPerMinute = 2;
        config.Tokens.emplace_back(AgentToken {.Label = "ops-a", .Secret = "secret-a", .Scopes = AgentScope::All});
        config.Tokens.emplace_back(AgentToken {.Label = "ops-b", .Secret = "secret-b", .Scopes = AgentScope::All});
        host.Start(config);

        AgentTestClient first {host.GetPort()};
        GetAgentTestResult(first.Initialize("secret-a"));
        AgentTestClient second {host.GetPort()};
        GetAgentTestResult(second.Initialize("secret-b"));

        nlohmann::json call_params {{"name", "test.operate"}, {"arguments", {{"text", "x"}}}, {"reason", "Rate test"}};
        CHECK(GetAgentTestResult(first.Call("tools/call", call_params))["status"] == "completed");
        CHECK(GetAgentTestResult(first.Call("tools/call", call_params))["status"] == "completed");
        CHECK(GetAgentTestErrorCode(first.Call("tools/call", call_params)) == -32006);
        CHECK(calls == 2);

        // The window belongs to the token label, and observe calls never count
        CHECK(GetAgentTestResult(second.Call("tools/call", call_params))["status"] == "completed");
        CHECK(GetAgentTestResult(first.Call("tools/call", {{"name", "app.status"}}))["status"] == "completed");
        CHECK(calls == 3);

        // A call refused after admission never ran, so it does not use up the window
        string dir {MakeAgentTestDir("rate_audit_fail")};
        auto cleanup {scope_exit([&dir]() noexcept { (void)fs::remove_dir_tree(dir); })};
        AgentHost unaudited_host {AgentScope::All};
        unaudited_host.RegisterTool(MakeEchoTool("test.operate", AgentScope::Operate, AgentExecution::Immediate), EchoHandler);
        AgentHostConfig unaudited_config {MakeAgentTestConfig()};
        unaudited_config.OperateCallsPerMinute = 1;
        unaudited_config.AuditFile = strex("{}/missing/agent-audit.jsonl", dir).str();
        unaudited_host.Start(unaudited_config);

        AgentTestClient unaudited {unaudited_host.GetPort()};
        GetAgentTestResult(unaudited.Initialize());
        CHECK(GetAgentTestErrorCode(unaudited.Call("tools/call", call_params)) == -32005);
        CHECK(GetAgentTestErrorCode(unaudited.Call("tools/call", call_params)) == -32005);

        AgentHost negative_host {AgentScope::All};
        AgentHostConfig negative_config {MakeAgentTestConfig()};
        negative_config.OperateCallsPerMinute = -1;
        CHECK_THROWS_AS(negative_host.Start(negative_config), AgentInterfaceException);
    }
}

TEST_CASE("AgentHostResourcesAndEvents")
{
    SECTION("PublishedResourcesAreReadable")
    {
        AgentHost host {AgentScope::All};
        host.RegisterResource(AgentResourceDesc {.Uri = "fo://test/state", .Name = "State", .Description = "Test state", .Scope = AgentScope::Observe});
        host.RegisterResource(AgentResourceDesc {.Uri = "fo://test/secret", .Name = "Secret", .Description = "Develop only", .Scope = AgentScope::Develop});
        CHECK_THROWS_AS(host.RegisterResource(AgentResourceDesc {.Uri = "no-scheme", .Name = {}, .Description = {}, .Scope = AgentScope::Observe}), AgentInterfaceException);
        CHECK_THROWS_AS(host.PublishResource("fo://test/unknown", "{}"), AgentInterfaceException);
        CHECK_THROWS_AS(host.PublishResource("fo://test/state", "{broken"), AgentInterfaceException);

        AgentHostConfig config {MakeAgentTestConfig()};
        config.Tokens.emplace_back(AgentToken {.Label = "watcher", .Secret = "watch-secret", .Scopes = AgentScope::Observe});
        host.Start(config);

        AgentTestClient client {host.GetPort()};
        GetAgentTestResult(client.Initialize("watch-secret"));

        nlohmann::json empty {};
        empty = GetAgentTestResult(client.Call("resources/read", {{"uri", "fo://test/state"}}));
        CHECK(empty["seq"] == 0);
        CHECK(empty["json"].is_null());

        host.PublishResource("fo://test/state", "{\n  \"hp\": 5\n}");
        nlohmann::json state {};
        state = GetAgentTestResult(client.Call("resources/read", {{"uri", "fo://test/state"}}));
        CHECK(state["seq"] == 1);
        CHECK(state["json"]["hp"] == 5);
        CHECK(state["mimeType"] == "application/json");

        nlohmann::json listed {};
        listed = GetAgentTestResult(client.Call("resources/list", nlohmann::json::object()));
        REQUIRE(listed["resources"].size() == 1);
        CHECK(listed["resources"][0]["uri"] == "fo://test/state");
        CHECK(GetAgentTestErrorCode(client.Call("resources/read", {{"uri", "fo://test/secret"}})) == -32004);
    }

    SECTION("ResourceReadsWaitForANewerVersion")
    {
        AgentHost host {AgentScope::All};
        host.RegisterResource(AgentResourceDesc {.Uri = "fo://test/state", .Name = "State", .Description = "Test state", .Scope = AgentScope::Observe});
        host.Start(MakeAgentTestConfig());

        AgentTestClient client {host.GetPort()};
        CHECK(GetAgentTestResult(client.Initialize())["capabilities"]["resourceWait"] == true);

        host.PublishResource("fo://test/state", R"({"hp":1})");

        nlohmann::json current {};
        current = GetAgentTestResult(client.Call("resources/read", {{"uri", "fo://test/state"}, {"afterSeq", 0}, {"waitMs", 5000}}));
        CHECK(current["seq"] == 1);
        CHECK(current["timedOut"] == false);

        thread publisher {run_thread("AgentTestPublisher", [&host] {
            coarse_sleep(std::chrono::milliseconds(200));
            host.PublishResource("fo://test/state", R"({"hp":2})");
        })};
        auto join_publisher {scope_exit([&publisher]() noexcept { safe_call([&publisher] { publisher.join(); }); })};

        nanotime start {nanotime::now()};
        nlohmann::json waited {};
        waited = GetAgentTestResult(client.Call("resources/read", {{"uri", "fo://test/state"}, {"afterSeq", 1}, {"waitMs", 5000}}));
        CHECK(waited["seq"] == 2);
        CHECK(waited["json"]["hp"] == 2);
        CHECK(waited["timedOut"] == false);
        CHECK((nanotime::now() - start) < AGENT_TEST_TIMEOUT);

        nlohmann::json timed_out {};
        timed_out = GetAgentTestResult(client.Call("resources/read", {{"uri", "fo://test/state"}, {"afterSeq", 2}, {"waitMs", 100}}));
        CHECK(timed_out["seq"] == 2);
        CHECK(timed_out["json"]["hp"] == 2);
        CHECK(timed_out["timedOut"] == true);

        CHECK(GetAgentTestResult(client.Call("resources/read", {{"uri", "fo://test/state"}}))["timedOut"] == false);
        CHECK(GetAgentTestErrorCode(client.Call("resources/read", {{"uri", "fo://test/state"}, {"waitMs", 100}})) == -32602);
        CHECK(GetAgentTestErrorCode(client.Call("resources/read", {{"uri", "fo://test/state"}, {"afterSeq", -1}})) == -32602);
        CHECK(GetAgentTestErrorCode(client.Call("resources/read", {{"uri", "fo://test/state"}, {"afterSeq", 1}, {"waitMs", "long"}})) == -32602);
    }

    SECTION("EventsSupportCursorsFiltersAndLongPoll")
    {
        AgentHost host {AgentScope::All};
        CHECK_THROWS_AS(host.PushEvent("bad topic", "{}"), AgentInterfaceException);
        CHECK_THROWS_AS(host.PushEvent("game.test", "{broken"), AgentInterfaceException);

        AgentHostConfig config {MakeAgentTestConfig()};
        config.MaxEvents = 4;
        host.Start(config);

        AgentTestClient client {host.GetPort()};
        GetAgentTestResult(client.Initialize());

        host.PushEvent("game.first", R"({"n":1})");
        host.PushEvent("other.event", R"({"n":2})");
        host.PushEvent("game.second", R"({"n":3})");

        nlohmann::json game {};
        game = GetAgentTestResult(client.Call("events/read", {{"topics", {"game"}}}));
        REQUIRE(game["events"].size() == 2);
        CHECK(game["events"][0]["data"]["n"] == 1);
        CHECK(game["events"][1]["topic"] == "game.second");

        uint64_t latest {game["latestSeq"].get<uint64_t>()};
        nlohmann::json limited {};
        limited = GetAgentTestResult(client.Call("events/read", {{"afterSeq", 0}, {"limit", 1}}));
        CHECK(limited["events"].size() == 1);

        host.PushEvent("game.third", R"({"n":4})");
        host.PushEvent("game.fourth", R"({"n":5})");
        nlohmann::json trimmed {};
        trimmed = GetAgentTestResult(client.Call("events/read", nlohmann::json::object()));
        CHECK(trimmed["events"].size() == 4);
        CHECK(trimmed["oldestSeq"].get<uint64_t>() > 1);

        thread pusher {run_thread("AgentTestPusher", [&host] {
            coarse_sleep(std::chrono::milliseconds(200));
            host.PushEvent("game.late", R"({"n":6})");
        })};
        auto join_pusher {scope_exit([&pusher]() noexcept { safe_call([&pusher] { pusher.join(); }); })};

        nanotime start {nanotime::now()};
        nlohmann::json waited {};
        waited = GetAgentTestResult(client.Call("events/read", {{"afterSeq", latest + 2}, {"topics", {"game.late"}}, {"waitMs", 5000}}));
        REQUIRE(waited["events"].size() == 1);
        CHECK(waited["events"][0]["data"]["n"] == 6);
        CHECK((nanotime::now() - start) < AGENT_TEST_TIMEOUT);

        nlohmann::json timed_out {};
        timed_out = GetAgentTestResult(client.Call("events/read", {{"afterSeq", waited["latestSeq"]}, {"waitMs", 100}}));
        CHECK(timed_out["events"].empty());
    }

    SECTION("ReadinessIsReported")
    {
        AgentHost host {AgentScope::All};
        host.Start(MakeAgentTestConfig());
        host.SetReady(true, "map loaded");

        AgentTestClient client {host.GetPort()};
        GetAgentTestResult(client.Initialize());

        nlohmann::json status {};
        status = GetAgentTestResult(client.Call("tools/call", {{"name", "app.status"}}))["result"];
        CHECK(status["ready"] == true);
        CHECK(status["readyDetail"] == "map loaded");

        nlohmann::json lifecycle {};
        lifecycle = GetAgentTestResult(client.Call("events/read", {{"topics", {"app.lifecycle"}}}));
        REQUIRE(lifecycle["events"].size() == 2);
        CHECK(lifecycle["events"][0]["data"]["state"] == "started");
        CHECK(lifecycle["events"][1]["data"]["state"] == "ready");
    }
}

static auto CallMainLoopTool(AgentHost& host, AgentTestClient& client, const nlohmann::json& params) -> nlohmann::json
{
    nlohmann::json call_params {};
    call_params = params;
    call_params["waitMs"] = 0;

    nlohmann::json queued {};
    queued = GetAgentTestResult(client.Call("tools/call", call_params));
    REQUIRE(queued["status"] == "queued");

    host.DispatchMainLoop();

    return GetAgentTestResult(client.Call("operations/get", {{"operationId", queued["operationId"]}}));
}

TEST_CASE("AgentHostAppTools")
{
    SECTION("LogTailKeepsRecentLines")
    {
        AgentHost host {AgentScope::All};
        host.Start(MakeAgentTestConfig());

        logging::write("AgentTailInfo marker");
        logging::write(logging::type::warning, "AgentTailWarning marker");

        AgentTestClient client {host.GetPort()};
        GetAgentTestResult(client.Initialize());

        nlohmann::json all {};
        all = GetAgentTestResult(client.Call("tools/call", {{"name", "app.log"}}))["result"];
        string all_text {all["lines"].dump()};
        CHECK(all_text.find("AgentTailInfo marker") != string::npos);
        CHECK(all_text.find("AgentTailWarning marker") != string::npos);

        nlohmann::json warnings {};
        warnings = GetAgentTestResult(client.Call("tools/call", {{"name", "app.log"}, {"arguments", {{"level", "warning"}}}}))["result"];
        REQUIRE_FALSE(warnings["lines"].empty());

        for (const nlohmann::json& line : warnings["lines"]) {
            CHECK((line["level"] == "warning" || line["level"] == "error"));
        }

        nlohmann::json last {};
        last = GetAgentTestResult(client.Call("tools/call", {{"name", "app.log"}, {"arguments", {{"limit", 1}}}}))["result"];
        CHECK(last["lines"].size() == 1);
        CHECK(GetAgentTestErrorCode(client.Call("tools/call", {{"name", "app.log"}, {"arguments", {{"level", "debug"}}}})) == -32602);
    }

    SECTION("SettingsAreMaskedAndQuitHonoursDryRun")
    {
        // Defaults populate Common.SecretSettingTokens, as every application does before agents connect
        GlobalSettings settings {false};
        settings.SetupDefaultSettings();
        settings.SetSettingValue(SettingNames::Agent_Tokens, "ops:observe:top-secret-value");
        settings.SetSettingValue(SettingNames::Agent_Port, "43210");

        AgentHost host {AgentScope::All};
        int32_t quits {};
        RegisterAgentAppTools(host, &settings, AgentScope::Control, [&quits] { quits++; });
        host.Start(MakeAgentTestConfig());

        AgentTestClient client {host.GetPort()};
        GetAgentTestResult(client.Initialize());

        nlohmann::json named {};
        named = CallMainLoopTool(host, client, {{"name", "app.settings"}, {"arguments", {{"names", {"Agent.Tokens", "Agent.Port", "No.Such"}}}}});
        REQUIRE(named["status"] == "completed");
        CHECK(named["result"]["settings"]["Agent.Tokens"] == "***");
        CHECK(named["result"]["settings"]["Agent.Port"] == "43210");
        CHECK(named["result"]["unknown"] == nlohmann::json::array({"No.Such"}));
        CHECK(named.dump().find("top-secret-value") == string::npos);

        nlohmann::json prefixed {};
        prefixed = CallMainLoopTool(host, client, {{"name", "app.settings"}, {"arguments", {{"prefix", "Agent."}}}});
        CHECK(prefixed["result"]["settings"].contains("Agent.MaxConnections"));
        CHECK_FALSE(prefixed["result"]["settings"].contains("Common.GameName"));

        nlohmann::json dry {};
        dry = CallMainLoopTool(host, client, {{"name", "app.quit"}, {"dryRun", true}});
        CHECK(dry["result"]["quitRequested"] == false);
        CHECK(quits == 0);

        nlohmann::json quit {};
        quit = CallMainLoopTool(host, client, {{"name", "app.quit"}});
        CHECK(quit["result"]["quitRequested"] == true);
        CHECK(quits == 1);
    }

    SECTION("QuitAboveTheBuildCapIsLeftOut")
    {
        GlobalSettings settings {false};
        AgentHost host {combine_enum(AgentScope::Observe, AgentScope::Control)};
        RegisterAgentAppTools(host, &settings, AgentScope::Operate, [] { });
        host.Start(MakeAgentTestConfig());

        AgentTestClient client {host.GetPort()};
        GetAgentTestResult(client.Initialize());

        vector<string> names {ListToolNames(GetAgentTestResult(client.Call("tools/list", nlohmann::json::object())))};
        CHECK(std::ranges::find(names, "app.settings") != names.end());
        CHECK(std::ranges::find(names, "app.log") != names.end());
        CHECK(std::ranges::find(names, "app.quit") == names.end());
    }
}

static auto ReadAgentTestJsonLines(string_view path) -> vector<nlohmann::json>
{
    vector<nlohmann::json> lines {};

    for (const string& line : strex(ReadAgentTestFile(path)).split('\n')) {
        if (!line.empty()) {
            lines.emplace_back(nlohmann::json::parse(line));
        }
    }

    return lines;
}

TEST_CASE("AgentReport")
{
    SECTION("DiagnosticsUseTheMsBuildForm")
    {
        optional<string> csharp {ParseAgentDiagnostic("  Scripts/Foo.cs(12,5): error CS0103: The name 'x' does not exist [C:\\Proj\\Scripts.csproj]")};
        REQUIRE(csharp.has_value());
        nlohmann::json csharp_json {};
        csharp_json = nlohmann::json::parse(*csharp);
        CHECK(csharp_json["severity"] == "error");
        CHECK(csharp_json["file"] == "Scripts/Foo.cs");
        CHECK(csharp_json["line"] == 12);
        CHECK(csharp_json["column"] == 5);
        CHECK(csharp_json["code"] == "CS0103");
        CHECK(csharp_json["message"] == "The name 'x' does not exist");

        optional<string> engine {ParseAgentDiagnostic("Scripts/Main.fos(7,0): error : Unknown type")};
        REQUIRE(engine.has_value());
        nlohmann::json engine_json {};
        engine_json = nlohmann::json::parse(*engine);
        CHECK(engine_json["code"] == "");
        CHECK(engine_json["line"] == 7);
        CHECK(engine_json["message"] == "Unknown type");

        optional<string> warning {ParseAgentDiagnostic("[Baker] Data/a.cs(3): warning W1: careful")};
        REQUIRE(warning.has_value());
        nlohmann::json warning_json {};
        warning_json = nlohmann::json::parse(*warning);
        CHECK(warning_json["severity"] == "warning");
        CHECK(warning_json["file"] == "Data/a.cs");
        CHECK(warning_json["column"] == 0);

        optional<string> tagged {ParseAgentDiagnostic("[15/12/26] [22:54:21] [Worker] Data/b.fopro(9): error B1: tagged")};
        REQUIRE(tagged.has_value());
        CHECK(nlohmann::json::parse(*tagged)["file"] == "Data/b.fopro");

        CHECK_FALSE(ParseAgentDiagnostic("Baking complete!").has_value());
        CHECK_FALSE(ParseAgentDiagnostic("Bake order (pack): started").has_value());
        CHECK_FALSE(ParseAgentDiagnostic("a.cs(x,1): error : bad position").has_value());
        CHECK_FALSE(ParseAgentDiagnostic("a.cs(1,1): note : not a severity").has_value());
    }

    SECTION("LinesEndWithOneResult")
    {
        string dir {MakeAgentTestDir("report")};
        string path {strex(dir).combine_path("nested/run.jsonl").str()};

        {
            AgentReport report {path, "Baker", "ASCompiler", "1.2.3"};
            CHECK(report.GetPath() == path);
            report.PushEvent("diagnostic", R"({"severity":"error","file":"a.fos","line":1,"column":0,"code":"","message":"bad"})");
            report.PushEvent("diagnostic", R"({"severity":"warning","file":"a.fos","line":2,"column":0,"code":"","message":"odd"})");
            report.PushEvent("app.log", R"({"level":"error","category":"error","message":"m","hasStackTrace":false})");
            CHECK_FALSE(report.IsFinished());
            report.Finish(false, "failed", R"({"failure":"bad"})");
            CHECK(report.IsFinished());
            report.PushEvent("app.log", R"({"level":"error"})");
            report.Finish(true, "succeeded", {});
        }

        vector<nlohmann::json> lines {};
        lines = ReadAgentTestJsonLines(path);
        REQUIRE(lines.size() == 5);
        CHECK(lines[0]["type"] == "report");
        CHECK(lines[0]["protocolVersion"] == string {AgentHost::PROTOCOL_VERSION});
        CHECK(lines[0]["app"]["role"] == "Baker");
        CHECK(lines[0]["app"]["name"] == "ASCompiler");
        CHECK(lines[0]["app"]["projectVersion"] == "1.2.3");
        CHECK(lines[1]["type"] == "event");
        CHECK(lines[1]["seq"] == 1);
        CHECK(lines[1]["topic"] == "diagnostic");
        CHECK(lines[3]["seq"] == 3);
        CHECK(lines[4]["type"] == "result");
        CHECK(lines[4]["success"] == false);
        CHECK(lines[4]["status"] == "failed");
        CHECK(lines[4]["events"] == 3);
        CHECK(lines[4]["diagnostics"]["errors"] == 1);
        CHECK(lines[4]["diagnostics"]["warnings"] == 1);
        CHECK(lines[4]["summary"]["failure"] == "bad");

        CHECK(fs::remove_dir_tree(dir));
    }
}

#if FO_HAVE_AGENT_BAKER
TEST_CASE("BatchAppAgent")
{
    string dir {MakeAgentTestDir("batch")};
    string report_path {strex(dir).combine_path("baker.jsonl").str()};

    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.SetSettingValue(SettingNames::Agent_Enabled, "True");
    settings.SetSettingValue(SettingNames::Agent_Port, "0");
    settings.SetSettingValue(SettingNames::Agent_ReportFile, report_path);
    settings.SetSettingValue(SettingNames::Baking_BakeOutput, strex(dir).combine_path("output").str());

    // A build with AngelScript debug output reads the pack list before the first stage, so one empty pack is declared
    auto pack_config {ConfigFile("[ResourcePack]\nName = AgentTestPack\n")};
    settings.ApplyConfigFile(pack_config, "");

    MasterBaker baker {&settings};
    BatchAppAgent agent {&settings, "Baker", true};
    agent.AttachBaker(&baker);
    REQUIRE(agent.GetHostPort() != 0);

    logging::write("Scripts/Broken.cs(4,2): error CS1002: ; expected");
    logging::write("Scripts/Broken.cs(4,2): error CS1002: ; expected");

    // A project baker reports through its context, which counts the diagnostic in the baking report as well
    auto baking_report {safe_alloc::make_shared<BakingReport>(&settings)};
    BakingContextOptions baking_options {};
    baking_options.Settings = &settings;
    baking_options.PackName = "Probe";
    baking_options.Report = baking_report;
    BakingContext baking_context {std::move(baking_options)};

    baking_context.ReportDiagnostic("Protos/Probe.fopro", 12, BakingDiagnosticSeverity::Error, "PROBE1", "Unknown proto reference");
    baking_context.ReportDiagnostic("Protos/Probe.fopro", 0, BakingDiagnosticSeverity::Warning, {}, "Whole file is unused");
    CHECK_THROWS(baking_context.ReportDiagnostic({}, 1, BakingDiagnosticSeverity::Error, "PROBE2", "No file"));
    CHECK_THROWS(baking_context.ReportDiagnostic("a.fopro", -1, BakingDiagnosticSeverity::Error, "PROBE2", "Negative line"));
    CHECK_THROWS(baking_context.ReportDiagnostic("a.fopro", 1, BakingDiagnosticSeverity::Error, "PROBE 2", "Spaced code"));
    CHECK_THROWS(baking_context.ReportDiagnostic("a.fopro", 1, BakingDiagnosticSeverity::Error, "PROBE2", "Two\nlines"));
    CHECK_THROWS(baking_context.ReportDiagnostic("a.fopro", 1, BakingDiagnosticSeverity::Error, "PROBE2", {}));

    string baking_report_json {baking_report->Serialize()};
    CHECK(baking_report_json.find("Diagnostics.Errors") != string::npos);
    CHECK(baking_report_json.find("Diagnostics.Warnings") != string::npos);

    {
        AgentTestClient client {agent.GetHostPort()};
        GetAgentTestResult(client.Initialize());

        vector<string> names {ListToolNames(GetAgentTestResult(client.Call("tools/list", nlohmann::json::object())))};
        CHECK(std::ranges::find(names, "baker.status") != names.end());
        CHECK(std::ranges::find(names, "baker.cancel") != names.end());
        CHECK(std::ranges::find(names, "app.quit") == names.end());

        nlohmann::json status {};
        status = GetAgentTestResult(client.Call("tools/call", {{"name", "baker.status"}}))["result"];
        CHECK(status["state"] == "running");
        CHECK(status["reportFile"] == report_path);

        nlohmann::json dry {};
        dry = GetAgentTestResult(client.Call("tools/call", {{"name", "baker.cancel"}, {"dryRun", true}}))["result"];
        CHECK(dry["cancelRequested"] == false);

        nlohmann::json cancel {};
        cancel = GetAgentTestResult(client.Call("tools/call", {{"name", "baker.cancel"}}));
        CHECK(cancel["status"] == "completed");
        CHECK(cancel["result"]["cancelRequested"] == true);
    }

    // The cancel lands at the first stage boundary, before any pack bakes
    CHECK_FALSE(baker.BakeAll());
    CHECK(baker.GetFailureMessage().find("cancelled") != string::npos);
    agent.Finish(false, baker.GetFailureMessage());

    vector<nlohmann::json> lines {};
    lines = ReadAgentTestJsonLines(report_path);
    REQUIRE(lines.size() >= 3);
    CHECK(lines.front()["app"]["name"] == "Baker");

    int32_t diagnostics {};
    int32_t baker_diagnostics {};
    bool finished_event {};

    for (const nlohmann::json& line : lines) {
        if (line["type"] == "event" && line["topic"] == "diagnostic") {
            const nlohmann::json& data {line["data"]};
            diagnostics++;

            if (data["file"] == "Protos/Probe.fopro") {
                baker_diagnostics++;
                CHECK(data["severity"] == (data["line"] == 12 ? "error" : "warning"));
                CHECK(data["code"] == (data["line"] == 12 ? "PROBE1" : ""));
                CHECK(data["message"] == (data["line"] == 12 ? "Unknown proto reference" : "Whole file is unused"));
            }
            else {
                CHECK(data["code"] == "CS1002");
            }
        }

        if (line["type"] == "event" && line["topic"] == "baker.finished") {
            finished_event = true;
            CHECK(line["data"]["status"] == "cancelled");
        }
    }

    CHECK(diagnostics == 3);
    CHECK(baker_diagnostics == 2);
    CHECK(finished_event);
    CHECK(lines.back()["type"] == "result");
    CHECK(lines.back()["status"] == "cancelled");
    CHECK(lines.back()["diagnostics"]["errors"] == 2);
    CHECK(lines.back()["diagnostics"]["warnings"] == 1);
    CHECK(lines.back()["summary"]["bakingReport"].is_string());

    CHECK(fs::remove_dir_tree(dir));
}

TEST_CASE("BatchAppAgentReportsTheStagesOfAnApplicationWithoutMasterBaker")
{
    string dir {MakeAgentTestDir("batch-stages")};
    string report_path {strex(dir).combine_path("scripts.jsonl").str()};

    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.SetSettingValue(SettingNames::Agent_ReportFile, report_path);

    {
        BatchAppAgent agent {&settings, "ManagedScriptBaker", false};
        CHECK(agent.GetHostPort() == 0);

        agent.ReportProgress(MasterBakerProgress {.Stage = "scripts", .Order = 3, .PacksDone = 0, .PacksTotal = 1});
        agent.ReportProgress(MasterBakerProgress {.Stage = "compile Client", .Order = 3, .PacksDone = 0, .PacksTotal = 1});
        agent.Finish(true, {});
    }

    vector<string> stages {};

    for (const nlohmann::json& line : ReadAgentTestJsonLines(report_path)) {
        if (line["type"] == "event" && line["topic"] == "baker.progress") {
            stages.emplace_back(line["data"]["stage"].get<string>());
            CHECK(line["data"]["order"] == 3);
            CHECK(line["data"]["packsDone"] == 0);
            CHECK(line["data"]["packsTotal"] == 1);
        }
    }

    CHECK(stages == vector<string> {"scripts", "compile Client"});

    CHECK(fs::remove_dir_tree(dir));
}
#endif

FO_END_NAMESPACE

#endif
