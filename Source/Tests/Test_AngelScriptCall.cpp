// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#if FO_ANGELSCRIPT_SCRIPTING

#include "catch_amalgamated.hpp"

#if FO_ANGELSCRIPT_SCRIPTING
#include "AngelScriptBackend.h"
#include "AngelScriptContext.h"
#include "AngelScriptHelpers.h"
#include "AngelScriptScripting.h"
#include "Baker.h"
#include "Server.h"
#include "Test_BakerHelpers.h"

#include <angelscript.h>
#endif

FO_BEGIN_NAMESPACE

#if FO_ANGELSCRIPT_SCRIPTING

// Exercise every call-frame shape with 8-byte locals and both argument-slot parities.
// Exact checksums pin values and aliasing while UBSan pins alignment
namespace
{
    class ManagedCallDataAccessor final : public DataAccessor
    {
    public:
        [[nodiscard]] auto GetBackendIndex() const noexcept -> int32_t override { return ScriptSystemBackend::MANAGED_BACKEND_INDEX; }
    };

    namespace CallTestRig
    {
        static auto MakeSettings() -> GlobalSettings
        {
            auto settings {GlobalSettings(false)};

            settings.SetupDefaultSettings();
            settings.ApplyAutoSettings({});

            BakerTests::ApplySelfContainedServerSettings(settings);

            return settings;
        }

        static auto MakeScriptBinary(const FileSystem& metadata_resources) -> vector<uint8_t>
        {
            BakerServerEngine compiler_engine {metadata_resources};

            return BakerTests::CompileInlineScripts(&compiler_engine, "CallTestScripts",
                {
                    {"Scripts/CallTest.fos",
                        R"(
namespace CallTest
{
    funcdef int64 UnaryOp(int8);

    Entity? EchoEntity(Entity? value, bool fail)
    {
        if (fail) {
            throw("Expected entity-return failure");
        }

        return value;
    }

    Entity EchoNonNullEntity(Entity value)
    {
        return value;
    }

    [[Async]]
    int32 YieldWithResult()
    {
        Yield(1);
        return 42;
    }

    [[Async]]
    void YieldOnce()
    {
        Yield(1000);
    }

    [[Async]]
    [[TimeEvent]]
    void WaitTimer(TimeEventContext context)
    {
        int32 waitingById = Game.CountTimeEvent(context.GetId(), true);
        int32 executingById = Game.CountTimeEvent(context.GetId());
        int32 waitingByCallback = Game.CountTimeEvent(WaitTimer, true);
        int32 executingByCallback = Game.CountTimeEvent(WaitTimer, false);

        if (waitingById != 0 || waitingByCallback != 0 || executingById != 1 || executingByCallback != 1) {
            throw("Running timer count must honor excludeExecuting");
        }

        Yield(1);
        context.Repeat(timespan(5, 3));
    }

    [[Async]]
    [[TimeEvent]]
    void WaitFaultTimer(TimeEventContext context)
    {
        int32 waitingById = Game.CountTimeEvent(context.GetId(), true);
        int32 executingById = Game.CountTimeEvent(context.GetId());
        int32 waitingByCallback = Game.CountTimeEvent(WaitFaultTimer, true);
        int32 executingByCallback = Game.CountTimeEvent(WaitFaultTimer, false);

        if (waitingById != 0 || waitingByCallback != 0 || executingById != 1 || executingByCallback != 1) {
            throw("Running timer count must honor excludeExecuting");
        }

        Yield(1);
        context.Repeat(timespan(5, 3));
        throw("Awaited timer probe failure");
    }

    uint32 StartFaultTimer()
    {
        return Game.StartTimeEvent(timespan(1, 3), timespan(1, 3), WaitFaultTimer);
    }

    uint32 StartTimer()
    {
        return Game.StartTimeEvent(timespan(1, 3), timespan(1, 3), WaitTimer);
    }

    CallReturnProbe? MakeManagedReturnProbe()
    {
        CallReturnProbe probe = CallReturnProbe();
        probe.Value = 42;
        return probe;
    }

    // Deep call chain with varying argument-block parity at every level, 8-byte locals at each
    int64 Chain3(int8 a, int16 b, int8 c)
    {
        int64 wide = 1;
        nanotime nt;

        return wide + a + b + c;
    }

    int64 Chain2(int8 a)
    {
        int64 wide = 2;
        ident id;

        return wide + Chain3(a, 2, 3) + a;
    }

    int64 Chain1()
    {
        int64 wide = 3;
        timespan ts;

        return wide + Chain2(1);
    }

    // Class method with `this` + one small argument (odd combined block) and 8-byte locals inside;
    // the constructor itself takes a small argument and initializes 8-byte members
    class OpHost
    {
        int8 Bias;
        ident HostId;
        timespan HostTs;

        OpHost(int8 b)
        {
            Bias = b;
            HostId = ident();
            HostTs = timespan(8, 3);
        }

        int64 Op(int8 x)
        {
            int64 wide = 30;
            double real = 1.5;

            return wide + int64(real) + x + Bias;
        }
    }

    int64 UseMethodCall()
    {
        OpHost host = OpHost(2);

        return host.Op(3) + host.HostTs.seconds;
    }

    int64 CallThroughDelegate()
    {
        OpHost host = OpHost(1);
        UnaryOp op = UnaryOp(host.Op);

        return op(1);
    }

    interface IWide
    {
        int64 Compute(int8 pad);
    }

    class WideImpl : IWide
    {
        int64 Compute(int8 pad)
        {
            int64 wide = 50;
            timespan ts = timespan(2, 3);

            return wide + pad + ts.seconds;
        }
    }

    int64 CallThroughInterface()
    {
        IWide it = WideImpl();

        return it.Compute(1);
    }

    class BaseVirt
    {
        int64 Compute(int8 pad)
        {
            return 1;
        }
    }

    class DerivedVirt : BaseVirt
    {
        int64 Compute(int8 pad) override
        {
            int64 wide = 60;
            double real = 2.5;

            return wide + int64(real) + pad;
        }
    }

    int64 CallVirtual()
    {
        BaseVirt b = DerivedVirt();

        return b.Compute(1);
    }

    // Reference parameters: out-references written by the callee, const in-references read from
    // 8-byte locals of the caller
    void WriteRefs(int64 &out wide, timespan &out ts, double &out real)
    {
        wide = 70;
        ts = timespan(3, 3);
        real = 2.5;
    }

    int64 UseRefParams()
    {
        int8 pad = 1;
        int64 wide = 0;
        timespan ts;
        double real = 0.0;

        WriteRefs(wide, ts, real);

        return wide + ts.seconds + int64(real) + pad;
    }

    int64 ReadConstRefs(const int64 &in wide, const ident &in id, const timespan &in ts)
    {
        return wide + ts.seconds;
    }

    int64 UseConstRefs()
    {
        int64 wide = 20;
        ident id;
        timespan ts = timespan(4, 3);

        return ReadConstRefs(wide, id, ts);
    }

    // By-value parameters of every width, 8-byte value types included: the caller constructs them
    // into argument slots, the callee reads them from its frame
    int64 SumMixedParams(int8 a, int64 b, int16 c, double d, bool e, ident id, timespan ts)
    {
        return a + b + c + int64(d) + (e ? 1 : 0) + ts.seconds;
    }

    int64 UseMixedParams()
    {
        return SumMixedParams(1, 10, 2, 3.5, true, ident(), timespan(5, 3));
    }

    // Script call into a registered engine method returning vector<ptr<T>>: pins the generated
    // native-call cast's return-type spelling under -fsanitize=function
    int64 CallVectorReturningApi()
    {
        Entity[] held = Game.GetHeldSyncEntities();

        return int64(held.length());
    }

    [[Event]]
    EventResult ReplaceCollections(int[]& numbers, dict<int, int>& scores)
    {
        int[] replacement = {scores[3], numbers[0]};
        dict<int, int> updated = {};
        updated[9] = numbers[1];
        numbers = replacement;
        scores = updated;
        return EventResult::StopChain;
    }

    [[Event]]
    void ClearCollections(int[]& numbers, dict<int, int>& scores)
    {
        numbers.resize(0);
        scores.clear();
    }

    bool FireCollections()
    {
        int[] numbers = {4, 5};
        dict<int, int> scores = {};
        scores[3] = 7;
        Game.OnCallCollections.Subscribe(ReplaceCollections, EventPriority::High);
        Game.OnCallCollections.Subscribe(ClearCollections, EventPriority::Low);

        EventResult result = Game.OnCallCollections.Fire(numbers, scores);
        Game.OnCallCollections.Unsubscribe(ReplaceCollections);
        bool replaced = result == EventResult::StopChain && numbers.length() == 2 && numbers[0] == 7 &&
                        numbers[1] == 4 && scores.length() == 1 && scores[9] == 5;

        result = Game.OnCallCollections.Fire(numbers, scores);
        Game.OnCallCollections.Unsubscribe(ClearCollections);
        return replaced && result == EventResult::ContinueChain && numbers.length() == 0 && scores.length() == 0;
    }

    void ChangeCollections(int[]& numbers, dict<int, int>& scores)
    {
        int[] replacement = {scores[1]};
        numbers = replacement;
        scores.clear();
    }

    void RejectCollections(Entity[]& entities)
    {
        Entity[] replacement = {entities[0], entities[0]};
        entities = replacement;
        throw("Expected failure after replacement");
    }

    void LeaveEmptyHandle(Entity[]& shortened, Entity[]& broken)
    {
        shortened.resize(1);
        broken.resize(3);
    }

    void LeaveForeignEntity(Entity[]& shortened, Entity[]& broken)
    {
        broken.insertLast(shortened[0]);
        shortened.resize(1);
    }

    int[] ReturnIntArray()
    {
        int[] values = {4, 5, 6};
        return values;
    }

    dict<int, int> ReturnIntDict()
    {
        dict<int, int> values = {};
        values[2] = 7;
        values[3] = 9;
        return values;
    }
}
)"},
                },
                [](string_view message) {
                    string message_str {string(message)};

                    if (message_str.find("error") != string::npos || message_str.find("Error") != string::npos || message_str.find("fatal") != string::npos || message_str.find("Fatal") != string::npos) {
                        throw ScriptSystemException(message_str);
                    }
                });
        }

        static auto MakeResources() -> FileSystem
        {
            auto metadata_blob {BakerTests::MakeMetadataBlob({
                {"RefType", {{"CallReturnProbe", "Value", "int32", "0"}}},
                {"Event", {{"Game", "OnCallCollections", "int32[] &", "", "numbers", "int32=>int32 &", "", "scores"}}},
            })};

            auto compiler_resources_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("CallTestCompilerResources")};
            compiler_resources_source->AddFile("Metadata.fometa-server", metadata_blob);

            FileSystem compiler_resources {};
            compiler_resources.AddCustomSource(std::move(compiler_resources_source));

            auto script_blob {MakeScriptBinary(compiler_resources)};

            auto runtime_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("CallTestRuntimeResources")};
            runtime_source->AddFile("Metadata.fometa-server", metadata_blob);
            runtime_source->AddFile("CallTest.fos-bin-server", script_blob);

            FileSystem resources {};
            resources.AddCustomSource(std::move(runtime_source));

            return resources;
        }

        static auto WaitForStart(ptr<ServerEngine> server) -> string
        {
            for (int32_t i {0}; i < 6000; i++) {
                if (server->IsStarted()) {
                    return {};
                }
                if (server->IsStartingError()) {
                    return "ServerEngine startup failed";
                }

                std::this_thread::sleep_for(std::chrono::milliseconds {10});
            }

            return "ServerEngine startup timed out";
        }

        static auto MakeServerEngine(GlobalSettings& settings) -> refcount_ptr<ServerEngine>
        {
            return safe_alloc::make_refcounted<ServerEngine>(&settings, MakeResources());
        }
    }
}

TEST_CASE("AngelScriptCallShapes")
{
    auto settings {CallTestRig::MakeSettings()};
    auto server {CallTestRig::MakeServerEngine(settings)};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {CallTestRig::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));

    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};

    auto call_and_check {[&](string_view func_name, int64_t expected) {
        INFO(func_name);
        auto func {server->FindFunc<int64_t>(fn(func_name))};
        REQUIRE(func);
        REQUIRE(func.Call());
        CHECK(func.GetResult() == expected);
    }};

    {
        int32_t baseline_refs {server->GetRefCount()};

        {
            auto echo {server->FindFunc<nptr<Entity>, nptr<Entity>, bool>(fn("CallTest::EchoEntity"))};
            REQUIRE(echo);
            int32_t completions {0};
            bool completed_successfully {false};
            auto completion {[&](bool success) {
                completions++;
                completed_successfully = success;
            }};

            REQUIRE(echo.CallWithCompletion(completion, server, false));
            CHECK(echo.GetResult() == server);
            CHECK(echo.GetResult() == server);
            CHECK(server->GetRefCount() == baseline_refs + 1);
            CHECK(completions == 1);
            CHECK(completed_successfully);

            REQUIRE(echo.Call(server, false));
            CHECK(echo.GetResult() == server);
            CHECK(server->GetRefCount() == baseline_refs + 1);

            CHECK_FALSE(echo.CallWithCompletion(completion, server, true));
            CHECK(echo.GetResult() == server);
            CHECK(server->GetRefCount() == baseline_refs + 1);
            CHECK(completions == 2);
            CHECK_FALSE(completed_successfully);

            REQUIRE(echo.Call(nullptr, false));
            CHECK_FALSE(echo.GetResult());
            CHECK(server->GetRefCount() == baseline_refs);
            REQUIRE(echo.Call(server, false));

            auto moved {std::move(echo)};
            CHECK_FALSE(echo); // FO_USE_AFTER_MOVE_SUPPRESS: test verifies the moved-from function contract
            CHECK(moved.GetResult() == server);
            moved = ScriptFunc<nptr<Entity>, nptr<Entity>, bool> {};
            CHECK(server->GetRefCount() == baseline_refs);

            auto non_null_echo {server->FindFunc<ptr<Entity>, ptr<Entity>>(fn("CallTest::EchoNonNullEntity"))};
            REQUIRE(non_null_echo);
            REQUIRE(non_null_echo.Call(server));
            CHECK(non_null_echo.GetResult() == server);
            CHECK(server->GetRefCount() == baseline_refs + 1);
        }

        CHECK(server->GetRefCount() == baseline_refs);
    }

    call_and_check("CallTest::Chain1", 13);
    call_and_check("CallTest::UseMethodCall", 44);
    call_and_check("CallTest::CallThroughDelegate", 33);
    call_and_check("CallTest::CallThroughInterface", 53);
    call_and_check("CallTest::CallVirtual", 63);
    call_and_check("CallTest::UseRefParams", 76);
    call_and_check("CallTest::UseConstRefs", 24);
    call_and_check("CallTest::UseMixedParams", 22);

    {
        auto candidates {server->FindFuncCandidates(fn("CallTest::MakeManagedReturnProbe"))};
        REQUIRE(candidates.size() == 1);
        ptr<ScriptFuncDesc> func_desc {candidates.front()};
        REQUIRE(func_desc->Call);

        ManagedCallDataAccessor accessor {};
        DynamicRefTypeInstance* return_handle {nullptr};
        refcount_nptr<DynamicRefTypeInstance> retained {};

        {
            FuncCallData call {.Accessor = &accessor, .RetData = make_nptr(&return_handle).void_cast()};
            func_desc->Call(call);

            nptr<DynamicRefTypeInstance> returned {return_handle};
            REQUIRE(returned);
            retained = refcount_nptr<DynamicRefTypeInstance>::from_addref(returned.get_no_const());
            CHECK(returned->get_refcount() == 2);
        }

        REQUIRE(retained);
        CHECK(retained->get_refcount() == 1);
    }

    {
        auto fire {server->FindFunc<bool>(fn("CallTest::FireCollections"))};
        REQUIRE(fire);
        REQUIRE(fire.Call());
        CHECK(fire.GetResult());

        auto change {server->FindFunc<void, vector<int32_t>&, map<int32_t, int32_t>&>(fn("CallTest::ChangeCollections"))};
        REQUIRE(change);
        vector<int32_t> numbers {1, 2};
        map<int32_t, int32_t> scores {{1, 57}};
        REQUIRE(change.Call(numbers, scores));
        CHECK(numbers == vector<int32_t> {57});
        CHECK(scores.empty());
    }

    {
        auto reject {server->FindFunc<void, vector<ptr<Entity>>&>(fn("CallTest::RejectCollections"))};
        REQUIRE(reject);
        vector<ptr<Entity>> entities {server};
        int32_t before {server->GetRefCount()};
        CHECK_FALSE(reject.Call(entities));
        REQUIRE(entities.size() == 1);
        CHECK(entities.front() == server);
        CHECK(server->GetRefCount() == before);
    }

    // A list with an entry it cannot hold is refused before any argument of the call changes, a correct one included
    for (string_view name : {"CallTest::LeaveEmptyHandle", "CallTest::LeaveForeignEntity"}) {
        CAPTURE(name);
        auto candidates {server->FindFuncCandidates(fn(name))};
        REQUIRE(candidates.size() == 1);
        ptr<ScriptFuncDesc> func_desc {candidates.front()};
        REQUIRE(func_desc->Call);

        auto proto {safe_alloc::make_refcounted<ProtoItem>(fn("CallTestItem"), server->GetPropertyRegistrar("Item"))};
        vector<ptr<Entity>> shortened {server, server};
        vector<ptr<ProtoItem>> broken {proto, proto};
        NativeDataProvider::ArrayDataProxy shortened_proxy {shortened};
        NativeDataProvider::ArrayDataProxy broken_proxy {broken};
        array<ptr<void>, 2> args {&shortened_proxy, &broken_proxy};
        FuncCallData call {.Accessor = &NativeDataProvider::NATIVE_DATA_ACCESSOR, .ArgsData = args};

        CHECK_THROWS_WITH(func_desc->Call(call), Catch::Matchers::ContainsSubstring("does not fit the native array"));
        CHECK(shortened == vector<ptr<Entity>> {server, server});
        CHECK(broken == vector<ptr<ProtoItem>> {proto, proto});
    }

    {
        auto func {server->FindFunc<vector<int32_t>>(fn("CallTest::ReturnIntArray"))};
        REQUIRE(func);
        REQUIRE(func.Call());
        CHECK(func.GetResult() == vector<int32_t> {4, 5, 6});
    }

    {
        auto func {server->FindFunc<map<int32_t, int32_t>>(fn("CallTest::ReturnIntDict"))};
        REQUIRE(func);
        REQUIRE(func.Call());
        CHECK(func.GetResult() == map<int32_t, int32_t> {{2, 7}, {3, 9}});
    }

    // The vector<ptr<T>>-returning call is about the generated cast, not the value: with the
    // test-side server lock held the sync context may legitimately hold entities
    {
        auto func {server->FindFunc<int64_t>(fn("CallTest::CallVectorReturningApi"))};
        REQUIRE(func);
        REQUIRE(func.Call());
        CHECK(func.GetResult() >= 0);
    }
}

TEST_CASE("AngelScriptRejectedYieldCannotResumeReusedContext", "[scripting]")
{
    bool retry {GENERATE(false, true)};
    auto settings {CallTestRig::MakeSettings()};
    auto server {CallTestRig::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    string startup_error {CallTestRig::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto backend {GetScriptBackend(ptr<BaseEngine>(server.get()))};
    auto manager {backend->GetContextMngr()};
    REQUIRE(manager);

    int32_t scheduled {};
    function<void()> pending {};
    nptr<AngelScript::asIScriptContext> slot {};
    manager->SetDelayedScheduler([&](timespan, function<void()> body) {
        scheduled++;
        slot = make_nptr(AngelScript::asGetActiveContext());

        // A worker can pick up the first resume before Execute returns, leaving a delayed retry
        if (retry && scheduled == 1) {
            body();
            return;
        }

        pending = std::move(body);
    });
    auto clear_scheduler {scope_exit([&]() noexcept { manager->SetDelayedScheduler({}); })};

    auto rejected {server->FindFuncCandidates(server->Hashes.to_hashed_string("CallTest::YieldWithResult"))};
    REQUIRE(rejected.size() == 1);
    int32_t result {};
    FuncCallData call {.Accessor = &NativeDataProvider::NATIVE_DATA_ACCESSOR, .RetData = make_nptr(&result).void_cast()};
    REQUIRE_THROWS_WITH(rejected.front()->Call(call), Catch::Matchers::ContainsSubstring("Can't yield current routine"));
    REQUIRE(scheduled == (retry ? 2 : 1));
    REQUIRE(pending);
    REQUIRE(slot);

    auto stale {std::exchange(pending, {})};
    auto previous_slot {slot};
    uint64_t previous_generation {manager->GetContextGeneration(slot)};

    auto accepted {server->FindFunc<void>(server->Hashes.to_hashed_string("CallTest::YieldOnce"))};
    REQUIRE(accepted);
    int32_t completions {};
    bool succeeded {};
    REQUIRE(accepted.CallWithCompletion([&](bool success) {
        completions++;
        succeeded = success;
    }));
    REQUIRE(pending);
    REQUIRE(slot == previous_slot);
    REQUIRE(manager->GetContextGeneration(slot) != previous_generation);
    REQUIRE(manager->GetDiagnostics().SuspendedContexts == 1);

    stale();
    CHECK(completions == 0);
    CHECK(manager->GetDiagnostics().SuspendedContexts == 1);

    pending();
    CHECK(completions == 1);
    CHECK(succeeded);
    CHECK(manager->GetDiagnostics().BusyContexts == 0);
}

TEST_CASE("AngelScriptTimeEventWaitsForContextCompletion", "[scripting][time-events]")
{
    auto settings {CallTestRig::MakeSettings()};
    auto server {CallTestRig::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    string startup_error {CallTestRig::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
    auto backend {GetScriptBackend(ptr<BaseEngine>(server.get()))};
    auto context_manager {backend->GetContextMngr()};
    function<void()> resume {};
    int32_t scheduled_contexts {0};
    // Each invocation reaches one Yield, so scheduler submissions count actual script starts
    context_manager->SetDelayedScheduler([&](timespan, function<void()> body) {
        scheduled_contexts++;
        resume = std::move(body);
    });

    server->TimeEventMngr.SetDispatcherHooks({});
    auto clear_hooks {scope_exit([&]() noexcept {
        context_manager->SetDelayedScheduler({});
        server->TimeEventMngr.ClearDispatcherHooks();
    })};

    bool cancel {false};
    bool shutdown_pending {false};
    bool fault {false};
    SECTION("ShutdownDuringYield")
    {
        shutdown_pending = true;
    }
    SECTION("RepeatAfterYield")
    {
    }
    SECTION("RepeatSurvivesFailureAfterYield")
    {
        fault = true;
    }
    SECTION("CancelDuringYield")
    {
        cancel = true;
    }

    auto start {server->FindFunc<uint32_t>(server->Hashes.to_hashed_string(fault ? "CallTest::StartFaultTimer" : "CallTest::StartTimer"))};
    REQUIRE(start);
    REQUIRE(start.Call());
    uint32_t id {start.GetResult()};
    auto events {server->GetTimeEvents()};
    REQUIRE(events);
    REQUIRE(events->size() == 1);
    auto event {events->front()};
    event->FireTime = server->GameTime.GetFrameTime();
    CHECK_FALSE(server->TimeEventMngr.FireAndAdvance(server, id).has_value());
    REQUIRE(resume);
    CHECK(server->TimeEventMngr.CountTimeEvent(server, {}, id, false) == 1);
    CHECK(server->TimeEventMngr.CountTimeEvent(server, {}, id, true) == 0);
    CHECK(server->TimeEventMngr.CountTimeEvent(server, event->FuncName, {}, true) == 0);
    CHECK(server->TimeEventMngr.CountTimeEvent(server, event->FuncName, {}, false) == 1);
    event->FireTime = server->GameTime.GetFrameTime();
    CHECK_FALSE(server->TimeEventMngr.FireAndAdvance(server, id).has_value());
    server->TimeEventMngr.ProcessTimeEvents();
    optional<timespan> next {};
    CHECK(server->TimeEventMngr.CollectReadyTimeEvents(next).empty());
    CHECK(scheduled_contexts == 1);

    if (shutdown_pending) {
        context_manager->SetDelayedScheduler({});
        server->TimeEventMngr.ClearDispatcherHooks();
        clear_hooks.release();
        resume = {};
        start = {};
        event.reset();
        server->Unlock();
        unlock.release();
        server->Shutdown();
        shutdown.release();
        CHECK(server->GetRefCount() == 1);
        return;
    }

    if (cancel) {
        server->TimeEventMngr.StopTimeEvent(server, {}, id);
    }

    nanotime completed_at {server->GameTime.GetFrameTime()};
    resume();
    resume = {};
    auto delay {server->TimeEventMngr.FireAndAdvance(server, id)};
    CHECK(delay.has_value() == !cancel);
    CHECK(server->TimeEventMngr.CountTimeEvent(server, {}, id, false) == (cancel ? 0 : 1));

    if (!cancel) {
        CHECK(event->FireTime == completed_at + timespan {std::chrono::seconds {5}});
        server->TimeEventMngr.StopTimeEvent(server, {}, id);
    }

    CHECK(scheduled_contexts == 1);
}

TEST_CASE("AngelScriptTypeIdsAreLazilyAssignedAcrossThreads")
{
    nptr<AngelScript::asIScriptEngine> as_engine {AngelScript::asCreateScriptEngine(ANGELSCRIPT_VERSION)};
    REQUIRE(as_engine);
    auto release_engine {scope_exit([&as_engine]() noexcept {
        safe_call([&as_engine] {
            if (as_engine) {
                as_engine->ShutDownAndRelease();
            }
        });
    })};

    constexpr size_t THREAD_COUNT {16};
    constexpr size_t TYPE_COUNT {128};

    vector<nptr<AngelScript::asITypeInfo>> probe_types {};
    probe_types.reserve(TYPE_COUNT);

    for (size_t type_index {0}; type_index < TYPE_COUNT; type_index++) {
        string type_name {static_cast<string&&>(strex("ConcurrentTypeIdProbe{}", type_index))};
        REQUIRE(as_engine->RegisterObjectType(type_name.c_str(), 0, AngelScript::asOBJ_REF | AngelScript::asOBJ_NOCOUNT) >= 0);
        nptr<AngelScript::asITypeInfo> type_info {as_engine->GetTypeInfoByName(type_name.c_str())};
        REQUIRE(type_info);
        probe_types.emplace_back(type_info);
    }

    vector<vector<int32_t>> results {vector<vector<int32_t>>(THREAD_COUNT, vector<int32_t>(TYPE_COUNT, -1))};
    std::atomic<size_t> ready_count {0};
    std::atomic<size_t> completed_count {0};
    std::atomic<size_t> phase {0};
    vector<thread> workers {};
    workers.reserve(THREAD_COUNT);

    for (size_t thread_index {0}; thread_index < THREAD_COUNT; thread_index++) {
        workers.emplace_back(run_thread("AngelScriptTypeIdProbe", [&, thread_index] {
            for (size_t type_index {0}; type_index < TYPE_COUNT; type_index++) {
                ready_count.fetch_add(1, std::memory_order_release);

                while (phase.load(std::memory_order_acquire) <= type_index) {
                    std::this_thread::yield();
                }

                results[thread_index][type_index] = probe_types[type_index]->GetTypeId();
                completed_count.fetch_add(1, std::memory_order_release);
            }
        }));
    }

    for (size_t type_index {0}; type_index < TYPE_COUNT; type_index++) {
        size_t expected_count {(type_index + 1) * THREAD_COUNT};

        while (ready_count.load(std::memory_order_acquire) < expected_count) {
            std::this_thread::yield();
        }

        phase.store(type_index + 1, std::memory_order_release);

        while (completed_count.load(std::memory_order_acquire) < expected_count) {
            std::this_thread::yield();
        }
    }

    for (thread& worker : workers) {
        worker.join();
    }

    for (size_t type_index {0}; type_index < TYPE_COUNT; type_index++) {
        int32_t expected_type_id {results[0][type_index]};
        REQUIRE(expected_type_id > AngelScript::asTYPEID_DOUBLE);
        REQUIRE(as_engine->GetTypeInfoById(expected_type_id));

        for (size_t thread_index {1}; thread_index < THREAD_COUNT; thread_index++) {
            CHECK(results[thread_index][type_index] == expected_type_id);
        }
    }
}

TEST_CASE("ScriptFuncCleansStoredReturnHandle")
{
    ScriptFunc<nptr<void>> empty_func {unique_del_nptr<ScriptFuncDesc> {}};
    CHECK_FALSE(empty_func);

    int32_t release_count {0};
    nptr<void> returned_obj {std::addressof(release_count)};

    ScriptFunc<nptr<void>> moved {};

    {
        ScriptFunc<nptr<void>> func {};
        ScriptFuncDesc func_desc {};
        func_desc.Call = [returned_obj](FuncCallData& call) {
            FO_VERIFY_AND_THROW(call.RetData, "Missing return storage");
            NativeDataProvider::WriteHandleSlot(call.RetData, returned_obj);
        };

        func_desc.ReturnValueCleaner = [&release_count, returned_obj](ptr<void> ret_data) {
            nptr<void> stored_obj {NativeDataProvider::ReadHandleSlot(ret_data)};

            if (stored_obj == returned_obj) {
                release_count++;
                NativeDataProvider::WriteHandleSlot(ret_data, nullptr);
            }
        };

        func = ScriptFunc<nptr<void>> {&func_desc};
        REQUIRE(func.Call());
        CHECK(func.GetResult() == returned_obj);
        CHECK(release_count == 0);

        moved = std::move(func);
    }

    CHECK(release_count == 0);

    ScriptFunc<nptr<void>> moved_again {std::move(moved)};
    CHECK(release_count == 0);

    moved_again = ScriptFunc<nptr<void>> {};
    CHECK(release_count == 1);
}

TEST_CASE("VoidScriptFuncDoesNotRetainReturnCleanerAcrossDeferredLifetime")
{
    CHECK(sizeof(ScriptFunc<void>) < sizeof(ScriptFunc<nptr<void>>));

    constexpr size_t CALLBACK_COUNT {64};

    int32_t call_count {0};
    int32_t failed_call_count {0};
    auto cleanup_token {safe_alloc::make_shared<int32_t>(1)};
    weak_ptr<int32_t> cleanup_token_weak {cleanup_token};

    ScriptFuncDesc func_desc {};
    func_desc.Call = [&call_count](FuncCallData& call) {
        ignore_unused(call);
        call_count++;
    };

    func_desc.ReturnValueCleaner = [cleanup_token](ptr<void> ret_data) {
        ignore_unused(cleanup_token, ret_data);
        FO_UNREACHABLE_PLACE();
    };

    vector<function<void()>> deferred_callbacks {};
    deferred_callbacks.reserve(CALLBACK_COUNT);

    for (size_t i {0}; i < CALLBACK_COUNT; i++) {
        ScriptFunc<void> callback_func {};
        callback_func = ScriptFunc<void> {&func_desc};

        auto stored_func {safe_alloc::make_shared<ScriptFunc<void>>(std::move(callback_func))};
        deferred_callbacks.emplace_back([stored_func, &failed_call_count]() mutable {
            if (!stored_func->Call()) {
                failed_call_count++;
            }
        });
    }

    func_desc.ReturnValueCleaner = {};
    cleanup_token.reset();

    CHECK_FALSE(cleanup_token_weak.lock());

    for (auto& callback : deferred_callbacks) {
        callback();
    }

    CHECK(failed_call_count == 0);
    CHECK(call_count == CALLBACK_COUNT);

    deferred_callbacks.clear();
    CHECK_FALSE(cleanup_token_weak.lock());
}

#endif

FO_END_NAMESPACE

#endif
