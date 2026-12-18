// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#if FO_ANGELSCRIPT_SCRIPTING

#include "Test_AgentHostHelpers.h"
#include "Test_ClientEngineHelpers.h"
#include "Test_ServerEngineHelpers.h"

FO_BEGIN_NAMESPACE

using namespace AgentHostTests;

// Script tools cover every scope, so the role must keep all of them in this build
#if FO_HAVE_AGENT_SERVER && (FO_AGENT_SERVER_SCOPES & 15) == 15
static auto MakeServerAgentToolsScript(const FileSystem& compiler_resources) -> vector<uint8_t>
{
    BakerServerEngine compiler_engine {compiler_resources};

    return BakerTests::CompileInlineScripts(&compiler_engine, "AgentToolsServerScripts",
        {
            {"Scripts/AgentToolsTest.fos", R"AS(
namespace AgentToolsTest
{
    int64 PingCalls = 0;
    uint64 PendingOperation = 0;
    string LastCallInfo;

    [[ModuleInit]]
    void RegisterAgentTools()
    {
        if (!AgentAvailable) {
            return;
        }

        Game.AgentRegisterTool("test.ping", "{\"title\":\"Ping\",\"group\":\"test\",\"scope\":\"observe\",\"readOnly\":true,\"inputSchema\":{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\",\"maxLength\":16}},\"required\":[\"text\"],\"additionalProperties\":false}}", OnPing);
        Game.AgentRegisterTool("test.deferred", "{\"title\":\"Deferred\",\"group\":\"test\",\"scope\":\"control\"}", OnDeferred);
        Game.AgentRegisterTool("test.refuse", "{\"title\":\"Refuse\",\"group\":\"test\",\"scope\":\"operate\",\"destructive\":true,\"supportsDryRun\":true}", OnRefuse);
        Game.AgentRegisterTool("test.throw", "{\"title\":\"Throw\",\"group\":\"test\",\"scope\":\"develop\"}", OnThrow);
        Game.AgentRegisterResource("test://server/state", "{\"name\":\"Server test state\",\"scope\":\"observe\"}");
        Game.AgentPublishResource("test://server/state", "{\"pings\":0}");
    }

    void OnPing(uint64 operationId, string argumentsJson)
    {
        PingCalls++;
        Game.AgentPublishResource("test://server/state", "{\"pings\":" + PingCalls + "}");
        Game.AgentPushEvent("test.ping", argumentsJson);
        Game.AgentCompleteOperation(operationId, "{\"calls\":" + PingCalls + ",\"arguments\":" + argumentsJson + "}");
    }

    void OnDeferred(uint64 operationId, string argumentsJson)
    {
        PendingOperation = operationId;
        Game.AgentReportProgress(operationId, 0.5f, "half");
    }

    void OnRefuse(uint64 operationId, string argumentsJson)
    {
        LastCallInfo = Game.AgentGetCallInfo(operationId);
        Game.AgentFailOperation(operationId, "Refused by script");
    }

    void OnThrow(uint64 operationId, string argumentsJson)
    {
        throw("Script tool failure");
    }

    bool UnitTestIsAvailable()
    {
        return AgentAvailable;
    }

    bool UnitTestCancelRequested()
    {
        return Game.AgentIsCancelRequested(PendingOperation);
    }

    void UnitTestFinishDeferred()
    {
        Game.AgentCompleteOperation(PendingOperation, "\"finished\"");
        PendingOperation = 0;
    }

    void UnitTestCancelDeferred()
    {
        Game.AgentCancelOperation(PendingOperation, "Stopped by script");
        PendingOperation = 0;
    }

    string UnitTestGetLastCallInfo()
    {
        return LastCallInfo;
    }

    void UnitTestSetNotReady()
    {
        Game.AgentSetReady(false, "Script maintenance");
    }

    string UnitTestGetStatus()
    {
        return Game.AgentGetStatus();
    }
}
)AS"},
        },
        [](string_view message) {
            string message_str {string(message)};

            if (message_str.find("error") != string::npos || message_str.find("Error") != string::npos) {
                throw ScriptSystemException(message_str);
            }
        });
}

static auto WaitForAgentOperation(AgentTestClient& client, uint64_t operation_id, string_view status) -> nlohmann::json
{
    nanotime deadline {nanotime::now() + AGENT_TEST_LINE_TIMEOUT};

    while (true) {
        nlohmann::json operation {};
        operation = GetAgentTestResult(client.Call("operations/get", {{"operationId", operation_id}}));

        if (operation["status"].get<string>() == status) {
            return operation;
        }

        INFO(operation.dump());
        REQUIRE(nanotime::now() < deadline);
        std::this_thread::sleep_for(std::chrono::milliseconds {10});
    }
}

// The operation turns running before the script reports its progress, so a reader waits for the report too
static auto WaitForAgentProgress(AgentTestClient& client, uint64_t operation_id, float64_t progress) -> nlohmann::json
{
    nanotime deadline {nanotime::now() + AGENT_TEST_LINE_TIMEOUT};

    while (true) {
        nlohmann::json operation {};
        operation = WaitForAgentOperation(client, operation_id, "running");

        if (operation["progress"].get<float64_t>() >= progress) {
            return operation;
        }

        INFO(operation.dump());
        REQUIRE(nanotime::now() < deadline);
        std::this_thread::sleep_for(std::chrono::milliseconds {10});
    }
}

TEST_CASE("AngelScriptAgentToolsOnServer")
{
    auto settings {ServerEngineTests::MakeServerTestSettings()};
    BakerTests::OverrideSetting(settings.Agent.Enabled, true);

    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerEngineTests::MakeServerTestResourcesWithScript("AgentToolsTest.fos-bin-server", MakeServerAgentToolsScript))};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {ServerEngineTests::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    auto call_script {[&server]<typename T>(string_view name, T& result) {
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
        REQUIRE(server->CallFunc(server->Hashes.to_hashed_string(name), result));
    }};
    auto call_script_void {[&server](string_view name) {
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
        REQUIRE(server->CallFunc(server->Hashes.to_hashed_string(name)));
    }};

    bool available {};
    call_script("AgentToolsTest::UnitTestIsAvailable", available);
    REQUIRE(available);

    nptr<AgentHost> host {server->GetAgentHost()};
    REQUIRE(host);

    AgentTestClient client {host->GetPort()};
    GetAgentTestResult(client.Initialize());

    SECTION("ScriptToolsJoinTheCatalog")
    {
        nlohmann::json tools {};
        tools = GetAgentTestResult(client.Call("tools/list", nlohmann::json::object()));
        vector<string> names {ListToolNames(tools)};

        for (string_view name : {"test.ping", "test.deferred", "test.refuse", "test.throw", "server.status"}) {
            INFO(name);
            CHECK(std::ranges::find(names, name) != names.end());
        }

        nlohmann::json ping {};

        for (const nlohmann::json& tool : tools["tools"]) {
            if (tool["name"] == "test.ping") {
                ping = tool;
            }
        }

        REQUIRE(ping.is_object());
        CHECK(ping["title"] == "Ping");
        CHECK(ping["inputSchema"]["required"] == nlohmann::json {"text"});
    }

    SECTION("HandlerCompletesPublishesAndPushes")
    {
        nlohmann::json completed {};
        completed = GetAgentTestResult(client.Call("tools/call", {{"name", "test.ping"}, {"arguments", {{"text", "hello"}}}}));
        CHECK(completed["status"] == "completed");
        CHECK(completed["result"]["calls"] == 1);
        CHECK(completed["result"]["arguments"]["text"] == "hello");

        CHECK(GetAgentTestErrorCode(client.Call("tools/call", {{"name", "test.ping"}, {"arguments", nlohmann::json::object()}})) == -32602);

        nlohmann::json state {};
        state = GetAgentTestResult(client.Call("resources/read", {{"uri", "test://server/state"}}));
        CHECK(state["json"]["pings"] == 1);

        nlohmann::json events {};
        events = GetAgentTestResult(client.Call("events/read", {{"topics", {"test"}}}));
        REQUIRE(events["events"].size() == 1);
        CHECK(events["events"][0]["topic"] == "test.ping");
        CHECK(events["events"][0]["data"]["text"] == "hello");
    }

    SECTION("DeferredOperationReportsProgressAndSeesCancellation")
    {
        nlohmann::json queued {};
        queued = GetAgentTestResult(client.Call("tools/call", {{"name", "test.deferred"}, {"arguments", nlohmann::json::object()}, {"waitMs", 0}}));
        uint64_t operation_id {queued["operationId"].get<uint64_t>()};

        nlohmann::json running {};
        running = WaitForAgentProgress(client, operation_id, 0.5);
        CHECK(running["progress"] == 0.5);
        CHECK(running["message"] == "half");

        bool cancel_requested {};
        call_script("AgentToolsTest::UnitTestCancelRequested", cancel_requested);
        CHECK_FALSE(cancel_requested);

        CHECK(GetAgentTestResult(client.Call("operations/cancel", {{"operationId", operation_id}}))["cancelRequested"] == true);
        call_script("AgentToolsTest::UnitTestCancelRequested", cancel_requested);
        CHECK(cancel_requested);

        call_script_void("AgentToolsTest::UnitTestFinishDeferred");

        nlohmann::json finished {};
        finished = WaitForAgentOperation(client, operation_id, "completed");
        CHECK(finished["result"] == "finished");
    }

    SECTION("DeferredOperationEndsAsCancelledOnRequest")
    {
        nlohmann::json queued {};
        queued = GetAgentTestResult(client.Call("tools/call", {{"name", "test.deferred"}, {"arguments", nlohmann::json::object()}, {"waitMs", 0}}));
        uint64_t operation_id {queued["operationId"].get<uint64_t>()};
        WaitForAgentOperation(client, operation_id, "running");

        CHECK(GetAgentTestResult(client.Call("operations/cancel", {{"operationId", operation_id}}))["cancelRequested"] == true);
        call_script_void("AgentToolsTest::UnitTestCancelDeferred");

        nlohmann::json cancelled {};
        cancelled = WaitForAgentOperation(client, operation_id, "cancelled");
        CHECK(cancelled["error"] == "Stopped by script");
    }

    SECTION("ScriptOverrunsReachEventsAndStatus")
    {
        server->RegisterScriptOverrun("AgentToolsTest::Slow", timespan {std::chrono::milliseconds {250}}, timespan {std::chrono::milliseconds {3}});

        nlohmann::json overrun {};
        nanotime deadline {nanotime::now() + AGENT_TEST_LINE_TIMEOUT};

        while (overrun.is_null()) {
            nlohmann::json events {};
            events = GetAgentTestResult(client.Call("events/read", {{"topics", {"server.script_overrun"}}}));

            if (!events["events"].empty()) {
                overrun = events["events"][0]["data"];
            }
            else {
                REQUIRE(nanotime::now() < deadline);
                std::this_thread::sleep_for(std::chrono::milliseconds {10});
            }
        }

        CHECK(overrun["entry"] == "AgentToolsTest::Slow");
        CHECK(overrun["count"] == 1);
        CHECK(overrun["maxExecutionMs"] == 250);
        CHECK(overrun["maxLockWaitMs"] == 3);

        nlohmann::json status {};
        status = GetAgentTestResult(client.Call("tools/call", {{"name", "server.status"}, {"arguments", nlohmann::json::object()}}))["result"];
        REQUIRE(status["recentScriptOverruns"].size() == 1);
        CHECK(status["recentScriptOverruns"][0]["entry"] == "AgentToolsTest::Slow");
    }

    SECTION("OperateCallInfoAndFailures")
    {
        nlohmann::json actor {{"kind", "unit-test"}, {"id", "as-1"}};
        nlohmann::json refused {};
        refused = GetAgentTestResult(client.Call("tools/call", {{"name", "test.refuse"}, {"arguments", nlohmann::json::object()}, {"actor", actor}, {"reason", "Script refusal check"}, {"dryRun", true}}));
        CHECK(refused["status"] == "failed");
        CHECK(refused["error"] == "Refused by script");

        string call_info_text {};
        call_script("AgentToolsTest::UnitTestGetLastCallInfo", call_info_text);
        nlohmann::json call_info {};
        call_info = nlohmann::json::parse(call_info_text);
        CHECK(call_info["tool"] == "test.refuse");
        CHECK(call_info["reason"] == "Script refusal check");
        CHECK(call_info["dryRun"] == true);
        CHECK(call_info["actor"] == actor);

        nlohmann::json thrown {};
        thrown = GetAgentTestResult(client.Call("tools/call", {{"name", "test.throw"}, {"arguments", nlohmann::json::object()}}));
        CHECK(thrown["status"] == "failed");
        CHECK(thrown["error"] == "Script tool handler failed");
    }

    SECTION("ReadinessAndStatus")
    {
        call_script_void("AgentToolsTest::UnitTestSetNotReady");

        string status_text {};
        call_script("AgentToolsTest::UnitTestGetStatus", status_text);
        nlohmann::json status {};
        status = nlohmann::json::parse(status_text);
        CHECK(status["ready"] == false);
        CHECK(status["readyDetail"] == "Script maintenance");
        CHECK(status["port"] == host->GetPort());

        nlohmann::json app_status {};
        app_status = GetAgentTestResult(client.Call("tools/call", {{"name", "app.status"}, {"arguments", nlohmann::json::object()}}));
        CHECK(app_status["result"]["ready"] == false);
    }
}

TEST_CASE("AngelScriptAgentToolsStayOffWithoutTheSetting")
{
    auto settings {ServerEngineTests::MakeServerTestSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerEngineTests::MakeServerTestResourcesWithScript("AgentToolsTest.fos-bin-server", MakeServerAgentToolsScript))};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {ServerEngineTests::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    CHECK_FALSE(server->GetAgentHost());

    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    bool available {true};
    REQUIRE(server->CallFunc(server->Hashes.to_hashed_string("AgentToolsTest::UnitTestIsAvailable"), available));
    CHECK_FALSE(available);
}
#endif

#if FO_HAVE_AGENT_CLIENT && (FO_AGENT_CLIENT_SCOPES & 2) == 2
static auto MakeClientAgentToolsScript(const FileSystem& compiler_resources) -> vector<uint8_t>
{
    BakerClientEngine compiler_engine {compiler_resources};

    return BakerTests::CompileInlineScripts(&compiler_engine, "AgentToolsClientScripts",
        {
            {"Scripts/AgentToolsClientTest.fos", R"AS(
namespace AgentToolsClientTest
{
    int64 Calls = 0;

    [[ModuleInit]]
    void RegisterAgentTools()
    {
        if (!AgentAvailable) {
            return;
        }

        Game.AgentRegisterTool("test.client_ping", "{\"title\":\"Client ping\",\"group\":\"test\",\"scope\":\"control\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},\"required\":[\"text\"]}}", OnClientPing);
        Game.AgentRegisterResource("test://client/state", "{\"name\":\"Client test state\",\"scope\":\"observe\"}");
        Game.AgentPublishResource("test://client/state", "{\"calls\":0}");
    }

    void OnClientPing(uint64 operationId, string argumentsJson)
    {
        Calls++;
        Game.AgentPublishResource("test://client/state", "{\"calls\":" + Calls + "}");
        Game.AgentPushEvent("test.client_ping", argumentsJson);
        Game.AgentCompleteOperation(operationId, "{\"calls\":" + Calls + "}");
    }

    void UnitTestSetReady()
    {
        Game.AgentSetReady(true, "Client script ready");
    }
}
)AS"},
        },
        [](string_view message) {
            string message_str {string(message)};

            if (message_str.find("error") != string::npos || message_str.find("Error") != string::npos) {
                throw ScriptSystemException(message_str);
            }
        });
}

TEST_CASE("AngelScriptAgentToolsOnClient")
{
    auto settings {ClientEngineTests::MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Agent.Enabled, true);

    auto client {ClientEngineTests::MakeClientEngine(settings, ClientEngineTests::MakeClientTestResourcesWithScript("AgentToolsClientTest.fos-bin-client", MakeClientAgentToolsScript))};

    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    nptr<AgentHost> host {client->GetAgentHost()};
    REQUIRE(host);

    AgentTestClient agent {host->GetPort()};
    GetAgentTestResult(agent.Initialize());

    nlohmann::json tools {};
    tools = GetAgentTestResult(agent.Call("tools/list", nlohmann::json::object()));
    vector<string> names {ListToolNames(tools)};
    CHECK(std::ranges::find(names, "test.client_ping") != names.end());

    // Client tools run on the client loop, which this test drives itself
    nlohmann::json queued {};
    queued = GetAgentTestResult(agent.Call("tools/call", {{"name", "test.client_ping"}, {"arguments", {{"text", "hi"}}}, {"waitMs", 0}}));
    CHECK(queued["status"] == "queued");
    uint64_t operation_id {queued["operationId"].get<uint64_t>()};

    client->MainLoop();

    nlohmann::json completed {};
    completed = GetAgentTestResult(agent.Call("operations/get", {{"operationId", operation_id}}));
    CHECK(completed["status"] == "completed");
    CHECK(completed["result"]["calls"] == 1);

    nlohmann::json state {};
    state = GetAgentTestResult(agent.Call("resources/read", {{"uri", "test://client/state"}}));
    CHECK(state["json"]["calls"] == 1);

    nlohmann::json events {};
    events = GetAgentTestResult(agent.Call("events/read", {{"topics", {"test"}}}));
    REQUIRE(events["events"].size() == 1);
    CHECK(events["events"][0]["data"]["text"] == "hi");

    REQUIRE(client->CallFunc(client->Hashes.to_hashed_string("AgentToolsClientTest::UnitTestSetReady")));

    nlohmann::json app_status {};
    app_status = GetAgentTestResult(agent.Call("tools/call", {{"name", "app.status"}, {"arguments", nlohmann::json::object()}}));
    CHECK(app_status["result"]["ready"] == true);
    CHECK(app_status["result"]["readyDetail"] == "Client script ready");
}
#endif

FO_END_NAMESPACE

#endif
