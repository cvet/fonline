// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#if FO_MANAGED_SCRIPTING

#include "ManagedInteropAbi.h"
#include "ManagedScriptBackend.h"
#include "ManagedScriptBaker.h"
#include "PropertiesSerializer.h"
#include "Test_AgentHostHelpers.h"
#include "Test_ClientEngineHelpers.h"
#include "Test_MapperHelpers.h"
#include "Test_ServerEngineHelpers.h"

FO_BEGIN_NAMESPACE

static auto RuntimeCallbackPropertyNames() -> vector<string_view>
{
    return {
        "Callback_Probe.Getter_Value",
        "Callback_Probe.Deferred_Action",
        "Callback_Probe.Alias_Action",
        "Callback_Probe.Deferred_Task",
        "Callback_Probe.Alias_Task",
        "Callback_Probe.Transform_Value",
        "Callback_Probe.With_Property",
        "RuntimeGetter",
        "RuntimeDeferredAction",
        "RuntimeAliasAction",
        "RuntimeDeferredTask",
        "RuntimeAliasTask",
        "RuntimeTransform",
        "RuntimeWithProperty",
        "RuntimeRecoveryGetter",
        "RuntimeRecoveryDeferredAction",
        "RuntimeRecoveryAliasAction",
        "RuntimeRecoveryDeferredTask",
        "RuntimeRecoveryAliasTask",
        "RuntimeRecoveryTransform",
        "RuntimeRecoveryWithProperty",
        "Runtime_Plain_Underscore",
    };
}

static auto MakeRuntimeCallbackMetadata(const vector<vector<string_view>>& migration_rules = {}) -> vector<uint8_t>
{
    vector<vector<string_view>> properties {{"Critter", "Server", "bool", "Callback_Probe", "Mutable", "Component"}};
    auto names {RuntimeCallbackPropertyNames()};

    for (size_t i {0}; i < names.size(); i++) {
        properties.emplace_back(vector<string_view> {"Critter", "Server", "int32", names[i], i < 21 && i % 7 == 0 ? "Virtual" : "Mutable"});
    }

    properties.emplace_back(vector<string_view> {"Critter", "Server", "string", "RuntimeStoredText", "Mutable"});
    properties.emplace_back(vector<string_view> {"Critter", "Server", "string", "RuntimeVirtualText", "Virtual"});
    properties.emplace_back(vector<string_view> {"Critter", "Server", "int32[]", "RuntimeVirtualSteps", "Virtual"});
    properties.emplace_back(vector<string_view> {"Critter", "Server", "string[]", "RuntimeTexts", "Mutable"});
    properties.emplace_back(vector<string_view> {"Critter", "Server", "any[]", "RuntimeAnyValues", "Mutable"});
    properties.emplace_back(vector<string_view> {"Critter", "Server", "int32=>any[]", "RuntimeAnyGroups", "Mutable"});
    properties.emplace_back(vector<string_view> {"Critter", "Server", "hstring=>string[]", "RuntimeTextGroups", "Mutable"});
    properties.emplace_back(vector<string_view> {"Critter", "Server", "hstring=>hstring[]", "RuntimeHashGroups", "Mutable"});
    properties.emplace_back(vector<string_view> {"Critter", "Server", "int8=>int64", "RuntimeNumbers", "Mutable"});
    properties.emplace_back(vector<string_view> {"Critter", "Server", "ident=>hstring", "RuntimeHashes", "Mutable"});
    properties.emplace_back(vector<string_view> {"Critter", "Server", "CritterProperty=>any[]", "RuntimeEnumGroups", "Mutable"});
    properties.emplace_back(vector<string_view> {"Critter", "Server", "string", "RuntimeManagedMigrated", "Mutable", "Persistent"});
    properties.emplace_back(vector<string_view> {"Critter", "Server", "string", "RuntimeAngelScriptMigrated", "Mutable", "Persistent"});
    properties.emplace_back(vector<string_view> {"Critter", "Server", "int32[]", "RuntimeCounts", "Mutable"});
    properties.emplace_back(vector<string_view> {"Critter", "Server", "int32", "RuntimeFatalValue", "Mutable"});
    properties.emplace_back(vector<string_view> {"Critter", "Server", "int32[]", "RuntimeShiftingCounts", "Virtual"});
    properties.emplace_back(vector<string_view> {"Game", "Server", "int32[]", "RuntimeSharedCounts", "Mutable"});

    return BakerTests::MakeMetadataBlob({
        {"Setting", {{"PackagedProbe.Value", "int64"}}},
        {"Property", properties},
        {"RemoteCall",
            {
                {"UnitTestRuntimeRpc", "ManagedRuntimeProbe.cs", "In"},
                {"UnitTestRuntimeGenericRpc", "ManagedRuntimeProbe.cs", "In"},
                {"UnitTestRuntimeImmediateCanceledRpc", "ManagedRuntimeProbe.cs", "In"},
                {"UnitTestRuntimeImmediateSuccessRpc", "ManagedRuntimeProbe.cs", "In"},
            }},
        {"MigrationRule", migration_rules},
    });
}

class ManagedRuntimeTestResources final
{
public:
    explicit ManagedRuntimeTestResources(vector<uint8_t> server_metadata = MakeRuntimeCallbackMetadata(), string_view extra_script = {}) :
        Root {std::filesystem::temp_directory_path() / fs::make_path(strex("FOnlineManagedRuntimeTest_{}_{}", platform::get_current_process_id_str(), nanotime::now().milliseconds()).str())},
        ServerMetadata {std::move(server_metadata)}
    {
        bool created {fs::create_directories(fs::path_to_string(Root))};
        REQUIRE(created);

        auto cleanup_failed_construction {scope_fail([this]() noexcept { (void)fs::remove_dir_tree(fs::path_to_string(Root)); })};

        std::filesystem::path engine_root {std::filesystem::path {fs::make_path(__FILE__)}.parent_path().parent_path().parent_path()};
        std::filesystem::path config_path {Root / "Runtime.fomain"};
        bool config_written {fs::write_file(fs::path_to_string(config_path), BakerTests::MakeCompleteConfigBakerConfig())};
        REQUIRE(config_written);

        Rig.emplace("Runtime.fomain", fs::path_to_string(Root));
        BakerTests::OverrideSetting(Rig->Settings.Baking.BakeOutput, fs::path_to_string(Root / "Baking"));
        BakerTests::OverrideSetting(Rig->Settings.ManagedScript.GeneratedDir, fs::path_to_string(Root / "Generated"));
        BakerTests::OverrideSetting(Rig->Settings.ManagedScript.ProjectName, string {"RuntimeProbe"});

        vector<string> script_dirs {
            fs::path_to_string(engine_root / "Source/Scripting/Managed/CoreScripts"),
            fs::path_to_string(engine_root / "Source/Tests/Fixtures"),
        };

        if (!extra_script.empty()) {
            std::filesystem::path extra_script_dir {Root / "ExtraScripts"};
            bool extra_script_dir_created {fs::create_directories(fs::path_to_string(extra_script_dir))};
            REQUIRE(extra_script_dir_created);
            bool extra_script_written {fs::write_file(fs::path_to_string(extra_script_dir / "ExtraScript.cs"), extra_script)};
            REQUIRE(extra_script_written);
            script_dirs.emplace_back(fs::path_to_string(extra_script_dir));
        }

        BakerTests::OverrideSetting(Rig->Settings.ManagedScript.Dirs, std::move(script_dirs));

        Rig->AddBakedFile("Metadata.fometa-server", ServerMetadata);
        Rig->AddBakedFile("Metadata.fometa-client", BakerTests::MakeEmptyMetadataBlob());
        Rig->AddBakedFile("Metadata.fometa-mapper", BakerTests::MakeEmptyMetadataBlob());

        ManagedScriptBaker baker {Rig->MakeContext("RuntimeProbe")};
        baker.BakeFiles(BakerTests::TestRig::MakeEmptyFiles(), "");
        REQUIRE(Rig->Outputs.contains("Assemblies/Assemblies-server/RuntimeProbe.Server.dll"));
        REQUIRE(Rig->Outputs.contains("Assemblies/Assemblies-client/RuntimeProbe.Client.dll"));
        REQUIRE(Rig->Outputs.contains("Assemblies/Assemblies-mapper/RuntimeProbe.Mapper.dll"));
    }
    ManagedRuntimeTestResources(const ManagedRuntimeTestResources&) = delete;
    ManagedRuntimeTestResources(ManagedRuntimeTestResources&&) noexcept = delete;
    auto operator=(const ManagedRuntimeTestResources&) = delete;
    auto operator=(ManagedRuntimeTestResources&&) noexcept = delete;
    ~ManagedRuntimeTestResources() { (void)fs::remove_dir_tree(fs::path_to_string(Root)); }

    auto GetServerMetadata() const -> const vector<uint8_t>& { return ServerMetadata; }

    void AddTo(FileSystem& resources) const
    {
        auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("ManagedRuntimeAssemblies")};

        source->AddFile("Metadata.fometa-server", ServerMetadata);

        for (const auto& [path, bytes] : Rig->Outputs) {
            source->AddFile(path, bytes);
        }

        resources.AddCustomSource(std::move(source));
    }

private:
    std::filesystem::path Root;
    const vector<uint8_t> ServerMetadata;
    optional<BakerTests::TestRig> Rig {};
};

TEST_CASE("ManagedScriptRuntime", "[managed][scripting]")
{
    ManagedRuntimeTestResources assemblies {};
    auto profile_source {ServerEngineTests::MakeServerTestSettings()};
    BakerTests::OverrideSetting(profile_source.Network.DisableInterthreadCommunication, true);
    BakerTests::OverrideSetting(profile_source.DataBase.CustomCollections, vector<string> {"test_collection:Int", "test_strings:Str"});
    string profile {};

#define SETTING(type, group, name, ...) profile += strex("{}={}\n", SettingNames::group##_##name, profile_source.group.name).str()
#define SETTING_GROUP(group, ...)
#define SETTING_GROUP_END(group)
#include "Settings.inc"

    GlobalSettings settings {false};
    settings.SetupResourceConfig(profile);
    auto complete_snapshot {GlobalSettings(false)};
    complete_snapshot.CopyFrom(settings);
    auto resources {ServerEngineTests::MakeServerTestResources(ServerEngineTests::ServerTestScriptMode::Default, assemblies.GetServerMetadata())};
    assemblies.AddTo(resources);
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, std::move(resources))};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    string startup_error {ServerEngineTests::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
    auto name {[&server](string_view method) { return server->Hashes.to_hashed_string(strex("ManagedRuntimeProbe::{}", method).str()); }};

    int64_t packaged_value {-1};
    REQUIRE(server->CallFunc(name("ReadPackagedSetting"), packaged_value));
    CHECK(packaged_value == 0);
    settings.SetRuntimeSetting("PackagedProbe.Value", "17");
    REQUIRE(server->CallFunc(name("ReadPackagedSetting"), packaged_value));
    CHECK(packaged_value == 17);
    settings.CopyFrom(complete_snapshot);
    REQUIRE(server->CallFunc(name("ReadPackagedSetting"), packaged_value));
    CHECK(packaged_value == 0);

    int32_t init_calls {0};
    REQUIRE(server->CallFunc(name("GetInitCalls"), init_calls));
    CHECK(init_calls == 1);
    CHECK_FALSE(server->FindFunc<void>(name("MissingFunction")));

    {
        auto manifest {BuildManagedAbiManifest(*server, "Server")};
        auto start {FindManagedAbiEvent(manifest, "Game", "OnStart")};
        REQUIRE(start);
        REQUIRE(start->Exported);
        REQUIRE(start->UsesScalarFrame);
        auto blocked {server->FindFunc<bool, int32_t, int32_t, bool>(name("RejectScriptStart"))};
        REQUIRE(blocked);

        for (bool indexed : {false, true}) {
            CAPTURE(indexed);
            REQUIRE(blocked.Call(start->Id, numeric_cast<int32_t>(start->FrameSize), indexed));
            CHECK(blocked.GetResult());
        }
    }

    for (bool all : {false, true}) {
        CAPTURE(all);
        auto managed {server->GetBackend<ManagedScriptBackend>(ScriptSystemBackend::MANAGED_BACKEND_INDEX)};
        REQUIRE(managed);
        REQUIRE(server->CallFunc(name("SubscribeStartGate")));
        auto subscriptions {server->GetEventSubscriptions("OnStart", managed.as_uintptr())};
        REQUIRE(subscriptions.size() == 1);

        // A foreign observer with the same token comes first in dispatch and in the subscription list
        int32_t calls {};
        Entity::EventCallbackData observer {};
        observer.Priority = Entity::EventPriority::High;
        observer.SubscriptionPtr = subscriptions.front();
        observer.Callback = [&calls](FuncCallData&) {
            calls++;
            return Entity::EventResult::ContinueChain;
        };
        server->OnStart.Subscribe(std::move(observer));
        auto remove_observer {scope_exit([&]() noexcept { server->OnStart.Unsubscribe(subscriptions.front()); })};

        CHECK(server->OnStart.Fire() == Entity::EventResult::StopChain);
        auto unsubscribe {server->FindFunc<void, bool>(name("UnsubscribeStartGate"))};
        REQUIRE(unsubscribe);
        REQUIRE(unsubscribe.Call(all));

        CHECK(server->OnStart.Fire() == Entity::EventResult::ContinueChain);
        CHECK(calls == 2);
    }

    auto transport {NetworkServer::CreateDummyConnection(server->Settings, NetworkServer::DummyConnectionState::Connected)};
    auto rpc_player {server->CreateNotLoggedInPlayer(std::move(transport))};
    hstring rpc_name {server->Hashes.to_hashed_string("UnitTestRuntimeRpc")};
    auto finish_rpc {server->FindFunc<void, int32_t>(name("FinishRuntimeRpc"))};
    REQUIRE(finish_rpc);

    auto finish_off_thread {server->FindFunc<void, int32_t>(name("FinishRuntimeRpcOffThread"))};
    auto script_errors {server->FindFunc<int32_t>(name("GetRuntimeScriptErrors"))};
    REQUIRE(finish_off_thread);
    REQUIRE(script_errors);
    REQUIRE(script_errors.Call());
    int32_t errors_before {script_errors.GetResult()};

    for (int32_t outcome : {0, 1, 2}) {
        auto invocation {rpc_player->GetConnection()->BeginRemoteCall(rpc_name, rpc_player->GetId())};
        REQUIRE(invocation.Accepted);
        REQUIRE(invocation.Completion);
        server->HandleInboundRemoteCall(rpc_name, rpc_player, span<uint8_t> {}, std::move(invocation.Completion));
        CHECK(rpc_player->GetConnection()->GetDiagnostics().PendingRemoteCalls == 1);
        // The world is stopped and no script pump runs while this foreign thread completes the Task
        REQUIRE(finish_off_thread.Call(outcome));
        CHECK(rpc_player->GetConnection()->GetDiagnostics().PendingRemoteCalls == 0);
    }
    REQUIRE(script_errors.Call());
    CHECK(script_errors.GetResult() == errors_before + 1); // only the fault, neither cancellation

    for (string_view method : {"UnitTestRuntimeImmediateSuccessRpc", "UnitTestRuntimeImmediateCanceledRpc"}) {
        hstring immediate_name {server->Hashes.to_hashed_string(method)};
        auto invocation {rpc_player->GetConnection()->BeginRemoteCall(immediate_name, rpc_player->GetId())};
        REQUIRE(invocation.Accepted);
        REQUIRE(invocation.Completion);
        server->HandleInboundRemoteCall(immediate_name, rpc_player, span<uint8_t> {}, std::move(invocation.Completion));
        CHECK(rpc_player->GetConnection()->GetDiagnostics().PendingRemoteCalls == 0);
    }
    REQUIRE(script_errors.Call());
    CHECK(script_errors.GetResult() == errors_before + 1);

    // Flush only the nested, ownerless generic calls; their completion never owns a tracked RPC
    server->ProcessBackends();
    auto generic_finishes {server->FindFunc<int32_t>(name("GetGenericRpcFinishes"))};
    REQUIRE(generic_finishes);
    REQUIRE(generic_finishes.Call());
    int32_t generic_before {generic_finishes.GetResult()};
    hstring generic_name {server->Hashes.to_hashed_string("UnitTestRuntimeGenericRpc")};
    server->HandleInboundRemoteCall(generic_name, rpc_player, span<uint8_t> {});
    REQUIRE(generic_finishes.Call());
    CHECK(generic_finishes.GetResult() == generic_before); // Task<T> must not synchronously return its wire result
    server->ProcessBackends();
    REQUIRE(generic_finishes.Call());
    CHECK(generic_finishes.GetResult() == generic_before + 1);

    int64_t rpc_metadata_lookups {-1};
    REQUIRE(server->CallFunc(name("MeasureRuntimeRpcMetadataLookups"), rpc_metadata_lookups));
    CHECK(rpc_metadata_lookups == 0);

    int32_t database_result {-1};
    REQUIRE(server->CallFunc(name("TestConditionalDatabaseRecords"), database_result));
    CHECK(database_result == 0);

    auto sum_array {server->FindFunc<int32_t, vector<int32_t>>(name("SumArray"))};
    REQUIRE(sum_array);
    vector<int32_t> values {1, 2, 3};
    REQUIRE(sum_array.Call(values));
    CHECK(sum_array.GetResult() == 6);

    auto transform_array {server->FindFunc<vector<int32_t>, vector<int32_t>>(name("TransformArray"))};
    REQUIRE(transform_array);
    REQUIRE(transform_array.Call(values));
    CHECK(transform_array.GetResult() == vector<int32_t> {11, 2, 3, 77});

    auto echo_raw_bytes {server->FindFunc<vector<uint8_t>, vector<uint8_t>>(name("EchoRawBytesWithCollection"))};
    REQUIRE(echo_raw_bytes);

    for (size_t length : vector<size_t> {0, 1, 65537, 262144}) {
        vector<uint8_t> bytes(length);

        for (size_t index {0}; index < length; index++) {
            bytes[index] = numeric_cast<uint8_t>((index * 17 + 29) % 256);
        }

        for (int32_t iteration {0}; iteration < 4; iteration++) {
            REQUIRE(echo_raw_bytes.Call(bytes));
            CHECK(echo_raw_bytes.GetResult() == bytes);
        }
    }

    auto sum_dict {server->FindFunc<int32_t, map<int32_t, int32_t>>(name("SumDictionary"))};
    REQUIRE(sum_dict);
    REQUIRE(sum_dict.Call(map<int32_t, int32_t> {{1, 10}, {2, 20}}));
    CHECK(sum_dict.GetResult() == 33);

    auto transform_dict {server->FindFunc<map<int32_t, int32_t>, map<int32_t, int32_t>>(name("TransformDictionary"))};
    REQUIRE(transform_dict);
    REQUIRE(transform_dict.Call(map<int32_t, int32_t> {{1, 10}, {2, 20}}));
    CHECK(transform_dict.GetResult() == map<int32_t, int32_t> {{1, 15}, {2, 20}, {3, 30}});

    auto echo_string {server->FindFunc<string, string>(name("EchoString"))};
    REQUIRE(echo_string);
    string text {"UTF-8 \xD0\x9C\xD0\xB8\xD1\x80"};
    REQUIRE(echo_string.Call(text));
    CHECK(echo_string.GetResult() == text);
    string surrogate_text {"\xE2\x82\xAC \xF0\x9F\x98\x80"};
    REQUIRE(echo_string.Call(surrogate_text));
    CHECK(echo_string.GetResult() == surrogate_text);

    auto text_calls {server->FindFunc<string, string>(name("ProbeTextCalls"))};
    REQUIRE(text_calls);
    REQUIRE(text_calls.Call(string {"A\xD0\x9C\xE2\x82\xAC\xF0\x9F\x98\x80"}));
    CHECK(text_calls.GetResult() == "A:1 \xD0\x9C:2 \xE2\x82\xAC:3 \xF0\x9F\x98\x80:4 ");

    auto echo_hash {server->FindFunc<hstring, hstring>(name("EchoHash"))};
    REQUIRE(echo_hash);
    hstring hash {server->Hashes.to_hashed_string("RuntimeHash")};
    REQUIRE(echo_hash.Call(hash));
    CHECK(echo_hash.GetResult() == hash);

    auto critter {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestRat"), false)};
    int32_t critter_init_calls {0};
    int64_t last_critter_id {0};
    REQUIRE(server->CallFunc(name("GetCritterInitCalls"), critter_init_calls));
    REQUIRE(server->CallFunc(name("GetLastCritterId"), last_critter_id));
    CHECK(critter_init_calls == 1);
    CHECK(last_critter_id == critter->GetId().underlying_value());

    auto property_bridge {server->FindFunc<string, ptr<Critter>>(name("ProbePropertyBridge"))};
    REQUIRE(property_bridge);
    REQUIRE(property_bridge.Call(critter));
    CHECK(property_bridge.GetResult() == "set:probe|get:set:probe|1|1");

    auto property_collections {server->FindFunc<string, ptr<Critter>>(name("ProbePropertyCollections"))};
    REQUIRE(property_collections);
    REQUIRE(property_collections.Call(critter));
    CHECK(property_collections.GetResult() == "ok");

    auto critter_id {server->FindFunc<int64_t, ptr<Critter>>(name("GetCritterId"))};
    REQUIRE(critter_id);
    REQUIRE(critter_id.Call(critter));
    CHECK(critter_id.GetResult() == critter->GetId().underlying_value());

    {
        auto echo {server->FindFunc<nptr<Critter>, nptr<Critter>, bool>(name("EchoCritter"))};
        REQUIRE(echo);
        int32_t completions {0};
        bool completed_successfully {false};
        auto completion {[&](bool success) {
            completions++;
            completed_successfully = success;
        }};

        REQUIRE(echo.CallWithCompletion(completion, critter, false));
        REQUIRE(echo.GetResult() == critter);
        CHECK(echo.GetResult() == critter);
        CHECK(completions == 1);
        CHECK(completed_successfully);

        REQUIRE(echo.Call(critter, false));
        CHECK(echo.GetResult() == critter);

        CHECK_FALSE(echo.CallWithCompletion(completion, critter, true));
        CHECK(echo.GetResult() == critter);
        CHECK(completions == 2);
        CHECK_FALSE(completed_successfully);

        REQUIRE(echo.Call(nptr<Critter> {}, false));
        CHECK_FALSE(echo.GetResult());
        REQUIRE(echo.Call(critter, false));

        auto moved {std::move(echo)};
        CHECK_FALSE(echo); // FO_USE_AFTER_MOVE_SUPPRESS: test verifies the moved-from function contract
        CHECK(moved.GetResult() == critter);
        moved = ScriptFunc<nptr<Critter>, nptr<Critter>, bool> {};
        CHECK_FALSE(moved);

        auto non_null_echo {server->FindFunc<ptr<Critter>, ptr<Critter>>(name("EchoNonNullCritter"))};
        REQUIRE(non_null_echo);
        REQUIRE(non_null_echo.Call(critter));
        CHECK(non_null_echo.GetResult() == critter);
    }

    // The call holds the result for these callers, since its managed wrapper may be collected before they read it
    for (int32_t backend_index : {ScriptSystemBackend::MANAGED_BACKEND_INDEX, ScriptSystemBackend::NATIVE_BACKEND_INDEX}) {
        class ScriptCallerAccessor final : public DataAccessor
        {
        public:
            explicit ScriptCallerAccessor(int32_t backend_index) noexcept :
                _backendIndex {backend_index}
            {
            }

            [[nodiscard]] auto GetBackendIndex() const noexcept -> int32_t override { return _backendIndex; }

        private:
            int32_t _backendIndex;
        };

        ScriptCallerAccessor accessor {backend_index};
        auto candidates {server->FindFuncCandidates(name("EchoCritter"))};
        REQUIRE(candidates.size() == 1);

        nptr<Entity> passed_entity {critter};
        nptr<Entity> returned_entity {};
        bool fail {false};
        array<ptr<void>, 2> args_data {make_ptr(passed_entity.get_pp()).void_cast(), make_ptr(&fail).void_cast()};
        FuncCallData call {.Accessor = &accessor};
        call.ArgsData = args_data;
        call.RetData = make_ptr(returned_entity.get_pp()).void_cast();
        candidates.front()->Call(call);
        CHECK(returned_entity == critter);

        int32_t held_refs {critter->GetRefCount()};
        call.RetValueOwner.Reset();
        CHECK(critter->GetRefCount() < held_refs);
    }

    auto update_string {server->FindFunc<void, ptr<Critter>, ptr<Critter>, string&>(name("UpdateString"))};
    REQUIRE(update_string);
    string updated_text {"value"};
    REQUIRE(update_string.Call(critter, critter, updated_text));
    CHECK(updated_text == "same:value");

    auto item_null {server->FindFunc<bool, nptr<Item>>(name("IsItemNull"))};
    REQUIRE(item_null);
    REQUIRE(item_null.Call(nptr<Item> {}));
    CHECK(item_null.GetResult());
    auto item {server->ItemMngr.CreateItem(server->Hashes.to_hashed_string("TestItem"), nullptr)};
    REQUIRE(item_null.Call(item));
    CHECK_FALSE(item_null.GetResult());

    string exception_message {};
    auto previous_exception_callback {exceptions::get_callback()};
    exceptions::set_callback([&exception_message](string_view message, const stack_trace::catched_data&, bool) { exception_message = message; });
    auto restore_exception_callback {scope_exit([&previous_exception_callback]() noexcept { exceptions::set_callback(std::move(previous_exception_callback)); })};
    auto throwing {server->FindFunc<void>(name("ThrowFromScript"))};
    REQUIRE(throwing);
    CHECK_FALSE(throwing.Call());
    CHECK(exception_message.find("Managed runtime probe failure") != string::npos);
    exceptions::set_callback(std::move(previous_exception_callback));
    restore_exception_callback.release();
    auto first_pending {rpc_player->GetConnection()->BeginRemoteCall(rpc_name, rpc_player->GetId())};
    REQUIRE(first_pending.Accepted);
    server->HandleInboundRemoteCall(rpc_name, rpc_player, span<uint8_t> {}, std::move(first_pending.Completion));
    auto first_runtime {rpc_player->GetConnection()->GetRuntimeState()};
    server->Unlock();
    unlock.release();

    // A second live engine must initialize its own assembly statics and event subscriptions
    auto second_settings {ServerEngineTests::MakeServerTestSettings()};
    BakerTests::OverrideSetting(second_settings.Network.DisableInterthreadCommunication, true);
    auto second_resources {ServerEngineTests::MakeServerTestResources(ServerEngineTests::ServerTestScriptMode::Default, assemblies.GetServerMetadata())};
    assemblies.AddTo(second_resources);
    auto second {safe_alloc::make_refcounted<ServerEngine>(&second_settings, std::move(second_resources))};
    auto shutdown_second {scope_exit([&second]() noexcept { safe_call([&second] { second->Shutdown(); }); })};
    startup_error = ServerEngineTests::WaitForServerStart(second);
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(second->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock_second {scope_exit([&second]() noexcept { safe_call([&second] { second->Unlock(); }); })};
    REQUIRE(second->CallFunc(second->Hashes.to_hashed_string("ManagedRuntimeProbe::GetInitCalls"), init_calls));
    CHECK(init_calls == 1);
    REQUIRE(second->CallFunc(second->Hashes.to_hashed_string("ManagedRuntimeProbe::GetCritterInitCalls"), critter_init_calls));
    CHECK(critter_init_calls == 0);
    auto second_transport {NetworkServer::CreateDummyConnection(second->Settings, NetworkServer::DummyConnectionState::Connected)};
    auto second_player {second->CreateNotLoggedInPlayer(std::move(second_transport))};
    hstring second_rpc_name {second->Hashes.to_hashed_string("UnitTestRuntimeRpc")};
    auto second_pending {second_player->GetConnection()->BeginRemoteCall(second_rpc_name, second_player->GetId())};
    REQUIRE(second_pending.Accepted);
    second->HandleInboundRemoteCall(second_rpc_name, second_player, span<uint8_t> {}, std::move(second_pending.Completion));
    auto second_runtime {second_player->GetConnection()->GetRuntimeState()};
    auto race {second->FindFunc<void>(second->Hashes.to_hashed_string("ManagedRuntimeProbe::RaceRuntimeRpcCompletionWithTeardown"))};
    REQUIRE(race);
    REQUIRE(race.Call());
    second->Unlock();
    unlock_second.release();
    second->Shutdown();
    CHECK(ServerConnection::GetRuntimeDiagnostics(second_runtime).PendingRemoteCalls == 0);
    CHECK(ServerConnection::GetRuntimeDiagnostics(first_runtime).PendingRemoteCalls == 1);
    CHECK_THROWS_AS(second->CreateSnapshot(timespan {std::chrono::seconds {10}}), ServerQuiescenceException);

    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock_first_again {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
    REQUIRE(finish_off_thread.Call(0));
    CHECK(ServerConnection::GetRuntimeDiagnostics(first_runtime).PendingRemoteCalls == 0);
    REQUIRE(server->CallFunc(name("GetInitCalls"), init_calls));
    CHECK(init_calls == 1);
    REQUIRE(server->CallFunc(name("GetCritterInitCalls"), critter_init_calls));
    CHECK(critter_init_calls == 1);
    server->Unlock();
    unlock_first_again.release();

    // Snapshot isolation needs a live backend independent of the one already used for teardown
    auto snapshot_resources {ServerEngineTests::MakeServerTestResources(ServerEngineTests::ServerTestScriptMode::Default, assemblies.GetServerMetadata())};
    assemblies.AddTo(snapshot_resources);
    auto snapshot_control {safe_alloc::make_refcounted<ServerEngine>(&second_settings, std::move(snapshot_resources))};
    auto shutdown_snapshot_control {scope_exit([&snapshot_control]() noexcept { safe_call([&snapshot_control] { snapshot_control->Shutdown(); }); })};
    startup_error = ServerEngineTests::WaitForServerStart(snapshot_control);
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    // An externally completed Task must remain blocked while its script continuation is paused
    server->PauseSimulation();
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    {
        auto unlock_gate {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
        REQUIRE(server->CallFunc(name("WaitForSnapshotGate")));
    }
    auto pending {server->CreateSnapshot(timespan {std::chrono::seconds {10}})};
    REQUIRE(pending.ReachedQuiescence);
    REQUIRE(std::ranges::any_of(pending.Blockers, [](const ServerSnapshotBlocker& blocker) { return blocker.Kind == ServerSnapshotBlockerKind::ManagedScriptWork && blocker.Count > 0; }));
    CHECK_FALSE(pending.State.has_value());
    CHECK(pending.Payload.empty());
    // The counter belongs to the first backend, not the other live engine's assembly statics
    CHECK_THROWS_AS(snapshot_control->CreateSnapshot(timespan {std::chrono::seconds {10}}), DataBaseException);
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    {
        auto unlock_gate {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
        REQUIRE(server->CallFunc(name("ReleaseSnapshotGate")));
    }
    coarse_sleep(std::chrono::milliseconds {50});
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    {
        auto unlock_gate {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
        int32_t resumed {-1};
        REQUIRE(server->CallFunc(name("GetSnapshotResumed"), resumed));
        CHECK(resumed == 0);
    }
    pending = server->CreateSnapshot(timespan {std::chrono::seconds {10}});
    REQUIRE(std::ranges::any_of(pending.Blockers, [](const ServerSnapshotBlocker& blocker) { return blocker.Kind == ServerSnapshotBlockerKind::ManagedScriptWork && blocker.Count > 0; }));
    server->ResumeSimulation();
    bool finished {false};
    for (uint32_t attempt {0}; attempt < 200 && !finished; attempt++) {
        coarse_sleep(std::chrono::milliseconds {5});
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock_gate {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
        int32_t resumed {-1};
        REQUIRE(server->CallFunc(name("GetSnapshotResumed"), resumed));
        finished = resumed == 1;
    }
    REQUIRE(finished);
    CHECK_THROWS_AS(server->CreateSnapshot(timespan {std::chrono::seconds {10}}), DataBaseException);

    // A cancelled external Task must release its accounting once the real Mono continuation runs
    server->PauseSimulation();
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    {
        auto unlock_gate {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
        REQUIRE(server->CallFunc(name("WaitForSnapshotGate")));
        REQUIRE(server->CallFunc(name("CancelSnapshotGate")));
    }
    auto backend {server->GetBackend<ManagedScriptBackend>(ScriptSystemBackend::MANAGED_BACKEND_INDEX)};
    REQUIRE(backend);
    CHECK(backend->GetSnapshotWorkCount() > 0);
    server->ResumeSimulation();
    for (uint32_t attempt {0}; attempt < 200 && backend->GetSnapshotWorkCount() != 0; attempt++) {
        coarse_sleep(std::chrono::milliseconds {5});
    }
    CHECK(backend->GetSnapshotWorkCount() == 0);

    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    {
        auto unlock_timer {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
        hstring timer_name {name("OnSnapshotTimer")};
        auto callback {server->FindFunc<void>(timer_name)};
        REQUIRE(callback);
        uint32_t timer_id {server->TimeEventMngr.StartTimeEvent(server.get(), std::move(callback), timespan {std::chrono::hours {1}}, {}, {})};
        auto captured {server->TimeEventMngr.CaptureSerializableTimeEvents()};
        REQUIRE(captured.Events.size() == 1);
        CHECK(captured.UnresolvedFunctionCount == 0);
        CHECK(captured.Events[0].EventId == timer_id);
        server->TimeEventMngr.StopTimeEvent(server.get(), {}, timer_id);
        CHECK(server->TimeEventMngr.RestartTimeEvent(server.get(), timer_name, captured.Events[0].FuncAlternative, timer_id, timespan {std::chrono::milliseconds {20}}, {}, {}) == timer_id);
    }
    finished = false;
    for (uint32_t attempt {0}; attempt < 200 && !finished; attempt++) {
        coarse_sleep(std::chrono::milliseconds {5});
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock_timer {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
        int32_t calls {0};
        REQUIRE(server->CallFunc(name("GetSnapshotTimerCalls"), calls));
        finished = calls == 1;
    }
    REQUIRE(finished);

    auto client_settings {ClientEngineTests::MakeClientTestSettings()};
    auto client_resources {ClientEngineTests::MakeClientTestResources()};
    assemblies.AddTo(client_resources);
    auto client {ClientEngineTests::MakeClientEngine(client_settings, std::move(client_resources))};
    auto shutdown_client {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    REQUIRE(client->CallFunc(client->Hashes.to_hashed_string("ManagedRuntimeProbe::GetInitCalls"), init_calls));
    CHECK(init_calls == 1);
    client->MainLoop();

    auto mapper_settings {MapperTests::MakeMapperTestSettings()};
    auto mapper_resources {MapperTests::MakeMapperTestResources()};
    assemblies.AddTo(mapper_resources);
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&mapper_settings, std::move(mapper_resources), &GetApp()->MainWindow)};
    auto shutdown_mapper {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};
    REQUIRE(mapper->CallFunc(mapper->Hashes.to_hashed_string("ManagedRuntimeProbe::GetInitCalls"), init_calls));
    CHECK(init_calls == 1);
}

TEST_CASE("ManagedPropertyCallbacksUseCanonicalNames", "[managed][scripting][property]")
{
    ManagedRuntimeTestResources assemblies {};
    auto settings {ServerEngineTests::MakeServerTestSettings()};
    BakerTests::OverrideSetting(settings.Network.DisableInterthreadCommunication, true);
    auto resources {ServerEngineTests::MakeServerTestResources(ServerEngineTests::ServerTestScriptMode::Default, assemblies.GetServerMetadata())};
    assemblies.AddTo(resources);
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, std::move(resources))};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    string startup_error {ServerEngineTests::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    bool locked {server->Lock(timespan {std::chrono::seconds {10}})};
    auto unlock {scope_exit([&server, &locked]() noexcept {
        if (locked) {
            safe_call([&server] { server->Unlock(); });
        }
    })};
    REQUIRE(locked);
    auto name {[&server](string_view method) { return server->Hashes.to_hashed_string(strex("ManagedRuntimeProbe::{}", method).str()); }};
    auto indices {server->FindFunc<vector<int32_t>>(name("GetCallbackPropertyIndices"))};
    auto register_callback {server->FindFunc<string, int32_t, int32_t, int32_t>(name("RegisterPropertyCallback"))};
    auto state {server->FindFunc<vector<int32_t>, int32_t>(name("GetPropertyCallbackState"))};
    auto failure {server->FindFunc<string, int32_t>(name("GetPropertyCallbackFailure"))};
    auto owner {server->FindFunc<int64_t, int32_t>(name("GetPropertyCallbackOwner"))};
    auto component {server->FindFunc<bool, ptr<Critter>>(name("HasCallbackComponent"))};
    REQUIRE(indices);
    REQUIRE(register_callback);
    REQUIRE(state);
    REQUIRE(failure);
    REQUIRE(owner);
    REQUIRE(component);
    REQUIRE(indices.Call());
    auto property_indices {indices.GetResult()};
    auto property_names {RuntimeCallbackPropertyNames()};
    REQUIRE(property_indices.size() == property_names.size());
    auto registrar {server->GetPropertyRegistrar("Critter")};
    REQUIRE(registrar);

    // Both the compiled enum and the live registrar must describe this exact metadata layout
    for (size_t slot {0}; slot < property_names.size(); slot++) {
        auto prop {registrar->FindProperty(property_names[slot])};
        INFO(property_names[slot]);
        REQUIRE(prop);
        REQUIRE(property_indices[slot] == prop->GetRegIndex());
        REQUIRE(property_indices[slot] != 0);
        REQUIRE(property_indices[slot] != std::numeric_limits<uint16_t>::max());
    }

    REQUIRE_FALSE(registrar->FindProperty("Callback_Probe_Getter_Value"));
    auto marker {registrar->FindProperty("Callback_Probe")};
    REQUIRE(marker);
    auto critter {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestRat"), false).hold_ref()};
    server->RequireCurrentSyncContext()->SyncEntity(critter);
    critter->SetValueAsInt(marker, 1);
    REQUIRE(component.Call(critter));
    REQUIRE(component.GetResult());
    vector<int32_t> calls(property_names.size(), 0);

    auto register_valid {[&](int32_t slot, int32_t form) {
        size_t slot_index {numeric_cast<size_t>(slot)};
        INFO(strex("register {} form {}", property_names[slot_index], form).str());
        REQUIRE(register_callback.Call(slot, form, property_indices[slot_index]));
        string error {register_callback.GetResult()};
        INFO(error);
        CHECK(error.empty());
        return error.empty();
    }};
    auto reject_invalid {[&](int32_t slot, int32_t form, int32_t invalid) {
        INFO(strex("reject enum {} form {}", invalid, form).str());
        REQUIRE(register_callback.Call(slot, form, invalid));
        string error {register_callback.GetResult()};
        INFO(error);
        CHECK(error.starts_with("NativeCallException|"));
        CHECK(error.find("Managed property not found") != string::npos);
    }};
    auto exercise {[&](int32_t slot, int32_t form, int32_t input) {
        size_t slot_index {numeric_cast<size_t>(slot)};
        INFO(strex("execute {} form {} input {}", property_names[slot_index], form, input).str());
        int32_t expected_calls {++calls[slot_index]};
        int32_t expected_value {form == 0 ? 731 + slot : input + (form == 5 ? 10 : (form == 6 ? 20 : 0))};
        auto prop {registrar->FindProperty(property_names[slot_index])};
        REQUIRE(prop);

        if (form == 0) {
            CHECK(critter->GetValueAsInt(prop) == expected_value);
        }
        else {
            critter->SetValueAsInt(prop, input);
        }

        REQUIRE(state.Call(slot));
        REQUIRE(state.GetResult().size() == 5);
        CHECK(state.GetResult()[0] == expected_calls);

        if (form == 3 || form == 4) {
            // A timer cannot complete while the caller still holds the server lock
            CHECK(state.GetResult()[2] == expected_calls - 1);
        }

        nanotime started {nanotime::now()};
        timespan timeout {std::chrono::seconds {30}};

        for (;;) {
            REQUIRE(failure.Call(slot));
            INFO(failure.GetResult());
            REQUIRE(failure.GetResult().empty());
            REQUIRE(state.Call(slot));
            auto observed {state.GetResult()};
            REQUIRE(observed.size() == 5);
            CHECK(observed[0] == expected_calls);
            REQUIRE(observed[2] <= expected_calls);

            if (observed[2] == expected_calls) {
                CHECK(observed[1] == expected_value);

                if (form == 6) {
                    CHECK(observed[3] == property_indices[slot_index]);
                    CHECK(observed[4] == 1);
                }

                break;
            }

            server->Unlock();
            locked = false;
            coarse_sleep(std::chrono::milliseconds {1});

            // FrameTimeJob advances timers and pumps managed continuations; never pump a live server manually
            while (!locked) {
                timespan elapsed {nanotime::now() - started};
                REQUIRE(elapsed < timeout);
                locked = server->Lock(std::min(timeout - elapsed, timespan {std::chrono::milliseconds {20}}));

                if (!locked) {
                    coarse_sleep(std::chrono::milliseconds {1});
                }
            }

            server->RequireCurrentSyncContext()->SyncEntity(critter);
        }

        REQUIRE(owner.Call(slot));
        CHECK(owner.GetResult() == critter->GetId().underlying_value());

        if (form != 0) {
            CHECK(critter->GetValueAsInt(prop) == expected_value);
        }
    }};

    for (int32_t form {0}; form < 7; form++) {
        int32_t plain {7 + form};
        REQUIRE(register_valid(plain, form));
        exercise(plain, form, 100 + form);
        reject_invalid(form, form, 0);
        exercise(plain, form, 200 + form);

        bool component_registered {register_valid(form, form)};

        if (component_registered) {
            exercise(form, form, 300 + form);
        }

        reject_invalid(14 + form, form, std::numeric_limits<uint16_t>::max());
        exercise(plain, form, 400 + form);

        if (component_registered) {
            exercise(form, form, 500 + form);
        }

        REQUIRE(register_valid(14 + form, form));
        exercise(14 + form, form, 600 + form);
    }

    REQUIRE(register_valid(21, 6));
    exercise(21, 6, 700);

    // Every form of a post-set callback is refused for a list that the engine owns
    auto id_list {registrar->FindProperty("ItemIds")};
    REQUIRE(id_list);

    for (int32_t form : {1, 2, 3, 4}) {
        INFO(strex("engine list form {}", form).str());
        REQUIRE(register_callback.Call(0, form, id_list->GetRegIndex()));
        CHECK(register_callback.GetResult().find("Property does not accept post-setters") != string::npos);
    }

    // No registration or failed enum lookup may attach a callback to a neighbouring property
    for (size_t slot {0}; slot < property_names.size(); slot++) {
        INFO(property_names[slot]);
        REQUIRE(state.Call(numeric_cast<int32_t>(slot)));
        REQUIRE(state.GetResult().size() == 5);
        CHECK(state.GetResult()[0] == calls[slot]);
        CHECK(state.GetResult()[2] == calls[slot]);
    }
}

// Writes properties of critters that end, or would end, before the engine stores the value
static constexpr string_view DESTROYED_OWNER_SCRIPT {R"(namespace EngineTests;

using System;
using System.Collections;
using System.Collections.Generic;
using FOnline;

public static class DestroyedOwnerProbe
{
#if SERVER
    private static int LaterSetterCalls;

    // Tries to destroy its critter when the engine asks for the size of the value
    private sealed class FatalDictionary : Dictionary<sbyte, long>, ICollection
    {
        private readonly Critter Owner;

        internal FatalDictionary(Critter owner)
        {
            Owner = owner;
        }

        int ICollection.Count
        {
            get
            {
                Game.DestroyCritter(Owner);
                return Count;
            }
        }
    }

    [ModuleInit]
    internal static void Init()
    {
        // A later registration runs first, so the setter that destroys the critter stands before the counting one
        Game.AddPropertySetter(CritterProperty.RuntimeFatalValue,
                               (Critter owner, ref int value) =>
                               {
                                   LaterSetterCalls++;
                               });
        Game.AddPropertySetter(CritterProperty.RuntimeFatalValue,
                               (Critter owner, ref int value) =>
                               {
                                   Game.DestroyCritter(owner);
                               });
    }

    [CallableFromNative]
    internal static int GetLaterSetterCalls() => LaterSetterCalls;

    [CallableFromNative]
    internal static string WriteFatalValue(Critter owner)
    {
        return Attempt(() => owner.RuntimeNumbers = new FatalDictionary(owner) { { 1, 10 } });
    }

    [CallableFromNative]
    internal static string WriteThroughFatalSetter(Critter owner)
    {
        return Attempt(() => owner.RuntimeFatalValue = 10);
    }

    // Tries one of the ways a script has to write a property on a critter that has been destroyed
    [CallableFromNative]
    internal static string WriteDestroyed(Critter owner, int way)
    {
        CritterCallback_ProbeComponent component = owner.Callback_Probe;
        Game.DestroyCritter(owner);

        return way switch {
            0 => Attempt(() => owner.Runtime_Plain_Underscore = 10),
            1 => Attempt(() => owner.RuntimeStoredText = "late"),
            2 => Attempt(() => owner.RuntimeCounts = new List<int> { 10 }),
            3 => Attempt(() => owner.RuntimeTexts = new List<string> { "late" }),
            4 => Attempt(() => owner.RuntimeNumbers = new Dictionary<sbyte, long> { { 1, 10 } }),
            5 => Attempt(() => owner.SetAsInt(CritterProperty.Runtime_Plain_Underscore, 10)),
            6 => Attempt(() => owner.SetAsAny(CritterProperty.Runtime_Plain_Underscore, "10")),
            7 => Attempt(() => component.Transform_Value = 10),
            _ => throw new InvalidOperationException("Unknown way to write a property"),
        };
    }

    // Answers with the refusal, or with nothing when the engine took the value
    private static string Attempt(Action write)
    {
        try {
            write();
            return string.Empty;
        }
        catch (InvalidOperationException exception) {
            return exception.GetType().Name + "|" + exception.Message;
        }
    }
#endif
}
)"};

TEST_CASE("ManagedScriptWritesNoPropertyOfADestroyedEntity", "[managed][scripting][property]")
{
    ManagedRuntimeTestResources assemblies {MakeRuntimeCallbackMetadata(), DESTROYED_OWNER_SCRIPT};
    auto settings {ServerEngineTests::MakeServerTestSettings()};
    BakerTests::OverrideSetting(settings.Network.DisableInterthreadCommunication, true);
    auto resources {ServerEngineTests::MakeServerTestResources(ServerEngineTests::ServerTestScriptMode::Default, assemblies.GetServerMetadata())};
    assemblies.AddTo(resources);
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, std::move(resources))};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    string startup_error {ServerEngineTests::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto name {[&server](string_view method) { return server->Hashes.to_hashed_string(strex("DestroyedOwnerProbe::{}", method).str()); }};
    auto write_fatal_value {server->FindFunc<string, ptr<Critter>>(name("WriteFatalValue"))};
    auto write_through_fatal_setter {server->FindFunc<string, ptr<Critter>>(name("WriteThroughFatalSetter"))};
    auto later_setter_calls {server->FindFunc<int32_t>(name("GetLaterSetterCalls"))};
    auto write_destroyed {server->FindFunc<string, ptr<Critter>, int32_t>(name("WriteDestroyed"))};
    REQUIRE(write_fatal_value);
    REQUIRE(write_through_fatal_setter);
    REQUIRE(later_setter_calls);
    REQUIRE(write_destroyed);

    auto registrar {server->GetPropertyRegistrar("Critter")};
    REQUIRE(registrar);
    auto component_marker {registrar->FindProperty("Callback_Probe")};
    REQUIRE(component_marker);

    auto create_critter {[&]() -> refcount_ptr<Critter> {
        auto critter {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestRat"), false).hold_ref()};
        critter->SetValueAsInt(component_marker, 1);
        return critter;
    }};
    auto check_refused {[&](ptr<const Critter> critter, string_view prop_name, string_view refusal, string_view reason) {
        INFO(strex("{}: {}", prop_name, refusal).str());
        CHECK(refusal.starts_with("NativeCallException|"));
        CHECK(refusal.find(reason) != string_view::npos);

        auto prop {registrar->FindProperty(prop_name)};
        REQUIRE(prop);
        CHECK(std::ranges::all_of(critter->GetProperties()->GetRawData(prop), [](uint8_t byte) { return byte == 0; }));
    }};

    // The value itself runs script code while it is converted, and the engine relies on the world it has checked before
    auto converted_critter {create_critter()};
    REQUIRE(write_fatal_value.Call(converted_critter));
    CHECK_FALSE(converted_critter->IsDestroying());
    check_refused(converted_critter, "RuntimeNumbers", write_fatal_value.GetResult(), "Entities cannot be added, moved or destroyed");

    auto reacting_critter {create_critter()};
    REQUIRE(write_through_fatal_setter.Call(reacting_critter));
    CHECK(reacting_critter->IsDestroyed());
    check_refused(reacting_critter, "RuntimeFatalValue", write_through_fatal_setter.GetResult(), "destroyed the entity before the value was stored");
    REQUIRE(later_setter_calls.Call());
    CHECK(later_setter_calls.GetResult() == 0);

    // What the script writes, in the order of its ways to do it
    array<string_view, 8> written_props {"Runtime_Plain_Underscore", "RuntimeStoredText", "RuntimeCounts", "RuntimeTexts", "RuntimeNumbers", "Runtime_Plain_Underscore", "Runtime_Plain_Underscore", "Callback_Probe.Transform_Value"};

    for (size_t way {0}; way < written_props.size(); way++) {
        auto ended_critter {create_critter()};
        REQUIRE(write_destroyed.Call(ended_critter, numeric_cast<int32_t>(way)));
        CHECK(ended_critter->IsDestroyed());
        check_refused(ended_critter, written_props[way], write_destroyed.GetResult(), "Managed entity target is destroyed");
    }
}

static constexpr string_view SILENT_EXCEPTION_SCRIPT {R"(namespace EngineTests;

using System;
using FOnline;

public static class SilentExceptionProbe
{
#if SERVER
    // Fails instead of answering what has happened
    private sealed class SilentException : Exception
    {
        public override string Message => throw new SilentException();

        public override string ToString() => throw new SilentException();
    }

    [CallableFromNative]
    internal static void ThrowSilently() => throw new SilentException();

    [CallableFromNative]
    internal static int Answer() => 42;

    // The engine reports the failure of the write with a text that no managed string can hold
    [CallableFromNative]
    internal static string WriteText(Critter owner)
    {
        try {
            owner.RuntimeStoredText = "text";
            return "Written";
        }
        catch (InvalidOperationException exception) {
            return exception.GetType().Name;
        }
    }
#endif
}
)"};

TEST_CASE("ManagedCallsReportFailuresWithoutAReadableText", "[managed][scripting]")
{
    ManagedRuntimeTestResources assemblies {MakeRuntimeCallbackMetadata(), SILENT_EXCEPTION_SCRIPT};
    auto settings {ServerEngineTests::MakeServerTestSettings()};
    BakerTests::OverrideSetting(settings.Network.DisableInterthreadCommunication, true);
    auto resources {ServerEngineTests::MakeServerTestResources(ServerEngineTests::ServerTestScriptMode::Default, assemblies.GetServerMetadata())};
    assemblies.AddTo(resources);
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, std::move(resources))};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    string startup_error {ServerEngineTests::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto throw_silently {server->FindFunc<void>(server->Hashes.to_hashed_string("SilentExceptionProbe::ThrowSilently"))};
    auto answer {server->FindFunc<int32_t>(server->Hashes.to_hashed_string("SilentExceptionProbe::Answer"))};
    auto write_text {server->FindFunc<string, ptr<Critter>>(server->Hashes.to_hashed_string("SilentExceptionProbe::WriteText"))};
    REQUIRE(throw_silently);
    REQUIRE(answer);
    REQUIRE(write_text);

    string report {};
    auto prev_callback {exceptions::get_callback()};
    exceptions::set_callback([&report](string_view message, const stack_trace::catched_data&, bool) { report = string(message); });
    auto restore_callback {scope_exit([prev = std::move(prev_callback)]() mutable noexcept { exceptions::set_callback(std::move(prev)); })};

    CHECK_FALSE(throw_silently.Call());
    INFO(report);
    CHECK(report.find("SilentException") != string::npos);

    REQUIRE(answer.Call());
    CHECK(answer.GetResult() == 42);

    auto registrar {server->GetPropertyRegistrar("Critter")};
    REQUIRE(registrar);
    auto stored_text {registrar->FindProperty("RuntimeStoredText")};
    REQUIRE(stored_text);
    stored_text->AddPostSetter([](nptr<Entity>, ptr<const Property>) { throw GenericException("\xC4\xE0 is not valid UTF-8"); });

    auto critter {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestRat"), false)};
    REQUIRE(write_text.Call(critter));
    CHECK(write_text.GetResult() == "NativeCallException");
}

static constexpr string_view SHIFTING_LIST_SCRIPT {R"(namespace EngineTests;

using System.Collections.Generic;
using FOnline;

public static class ShiftingListProbe
{
#if SERVER
    [CallableFromNative]
    internal static List<int> ReadCounts(Critter owner) => owner.RuntimeShiftingCounts;

    [CallableFromNative]
    internal static List<int> ReadSharedCounts() => Game.RuntimeSharedCounts;
#endif
}
)"};

// Every read of a virtual list runs its getter, so a script has to get the answer of a single one
TEST_CASE("ManagedVirtualListIsReadOnce", "[managed][scripting][property]")
{
    ManagedRuntimeTestResources assemblies {MakeRuntimeCallbackMetadata(), SHIFTING_LIST_SCRIPT};
    auto settings {ServerEngineTests::MakeServerTestSettings()};
    BakerTests::OverrideSetting(settings.Network.DisableInterthreadCommunication, true);
    auto resources {ServerEngineTests::MakeServerTestResources(ServerEngineTests::ServerTestScriptMode::Default, assemblies.GetServerMetadata())};
    assemblies.AddTo(resources);
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, std::move(resources))};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    string startup_error {ServerEngineTests::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto read_counts {server->FindFunc<vector<int32_t>, ptr<Critter>>(server->Hashes.to_hashed_string("ShiftingListProbe::ReadCounts"))};
    REQUIRE(read_counts);
    auto registrar {server->GetPropertyRegistrar("Critter")};
    REQUIRE(registrar);
    auto prop {registrar->FindProperty("RuntimeShiftingCounts")};
    REQUIRE(prop);

    // The lengths that the reads find one after another, the last of them for all further ones
    auto lengths {GENERATE(vector<size_t> {200, 400}, vector<size_t> {200, 150}, vector<size_t> {100, 400}, vector<size_t> {0, 200})};
    size_t reads {};

    prop->SetGetter([&](nptr<Entity>, ptr<const Property>) -> PropertyRawData {
        size_t length {lengths[std::min(reads, lengths.size() - 1)]};
        reads++;

        vector<int32_t> values(length, numeric_cast<int32_t>(length));
        PropertyRawData prop_data {};
        prop_data.Set(values.data(), values.size() * sizeof(int32_t));
        return prop_data;
    });
    auto reset_getter {scope_exit([prop]() noexcept { prop->SetGetter({}); })};

    auto critter {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestRat"), false)};
    REQUIRE(read_counts.Call(critter));
    CHECK(read_counts.GetResult() == vector<int32_t>(lengths.front(), numeric_cast<int32_t>(lengths.front())));
    CHECK(reads == 1);
    server->CrMngr.DestroyCritter(critter);
}

// Any thread may write a property of the engine, so a list can change its length after the script has made room for it
TEST_CASE("ManagedPropertyListMayChangeItsLengthWhileItIsRead", "[managed][scripting][property]")
{
    ManagedRuntimeTestResources assemblies {MakeRuntimeCallbackMetadata(), SHIFTING_LIST_SCRIPT};
    auto settings {ServerEngineTests::MakeServerTestSettings()};
    BakerTests::OverrideSetting(settings.Network.DisableInterthreadCommunication, true);
    auto resources {ServerEngineTests::MakeServerTestResources(ServerEngineTests::ServerTestScriptMode::Default, assemblies.GetServerMetadata())};
    assemblies.AddTo(resources);
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, std::move(resources))};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    string startup_error {ServerEngineTests::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto read_counts {server->FindFunc<vector<int32_t>>(server->Hashes.to_hashed_string("ShiftingListProbe::ReadSharedCounts"))};
    REQUIRE(read_counts);
    auto registrar {server->GetPropertyRegistrar("Game")};
    REQUIRE(registrar);
    auto prop {registrar->FindProperty("RuntimeSharedCounts")};
    REQUIRE(prop);

    // All of them but the last are over the room on the stack, so they are read a second time
    static constexpr array<size_t, 4> LENGTHS {200, 400, 150, 0};
    std::atomic_bool stop_writing {};
    std::atomic_bool write_failed {};
    std::atomic_size_t writes {};

    std::thread writer {[&] {
        try {
            while (!stop_writing.load()) {
                size_t length {LENGTHS[writes.load() % LENGTHS.size()]};
                vector<int32_t> values(length, numeric_cast<int32_t>(length));
                PropertyRawData prop_data {};
                prop_data.Set(values.data(), values.size() * sizeof(int32_t));

                server->LockForPropertyAccess();
                auto unlock_property {scope_exit([&server]() noexcept { server->UnlockForPropertyAccess(); })};
                server->GetPropertiesForEdit()->SetValue(prop, prop_data);
                writes.fetch_add(1);
            }
        }
        catch (const std::exception&) {
            write_failed.store(true);
        }
    }};
    auto stop_writer {scope_exit([&]() noexcept {
        stop_writing.store(true);
        writer.join();
    })};

    while (writes.load() == 0 && !write_failed.load()) {
        std::this_thread::yield();
    }

    size_t wrong_lists {};
    size_t failed_calls {};

    for (size_t i {0}; i < 20000; i++) {
        if (!read_counts.Call()) {
            failed_calls++;
            continue;
        }

        vector<int32_t> counts {read_counts.GetResult()};
        bool length_is_known {vec_exists(LENGTHS, counts.size())};
        bool is_whole {std::ranges::all_of(counts, [&counts](int32_t count) { return numeric_cast<size_t>(count) == counts.size(); })};

        if (!length_is_known || !is_whole) {
            wrong_lists++;
        }
    }

    CHECK(failed_calls == 0);
    CHECK(wrong_lists == 0);
    CHECK_FALSE(write_failed.load());
    CHECK(writes.load() != 0);
}

#if FO_ANGELSCRIPT_SCRIPTING
static auto MakeMixedMigrationScript(const FileSystem& metadata_resources) -> vector<uint8_t>
{
    BakerServerEngine compiler {metadata_resources};

    return BakerTests::CompileInlineScripts(&compiler, "MixedMigrations", {{"Scripts/MixedMigrations.fos", R"(
namespace MixedMigrations
{
    [[PropertyMigrator]]
    bool Rewrite(string&inout value, const DatabaseDocument&inout document)
    {
        value = "angelscript " + value;

        return true;
    }
}
)"}},
        [](string_view message) { FAIL(message); });
}
#endif

TEST_CASE("ManagedDocumentMigratorsStartWithEveryBackend", "[managed][scripting][migration]")
{
    vector<vector<string_view>> rules {
        {"Property", "Critter", "Transform", "RuntimeManagedMigrated", "ManagedRuntimeProbe::RewriteStoredText"},
        {"Proto", "Critter", "Transform", "RuntimeLegacyRat", "ManagedRuntimeProbe::RewriteStoredProto"},
    };

#if FO_ANGELSCRIPT_SCRIPTING
    rules.emplace_back(vector<string_view> {"Property", "Critter", "Transform", "RuntimeAngelScriptMigrated", "MixedMigrations::Rewrite"});
#endif

    ManagedRuntimeTestResources assemblies {MakeRuntimeCallbackMetadata(rules)};
    auto settings {ServerEngineTests::MakeServerTestSettings()};
#if FO_ANGELSCRIPT_SCRIPTING
    auto resources {ServerEngineTests::MakeServerTestResourcesWithScript("MixedMigrations.fos-bin-server", MakeMixedMigrationScript, assemblies.GetServerMetadata())};
#else
    auto resources {ServerEngineTests::MakeServerTestResources(ServerEngineTests::ServerTestScriptMode::Default, assemblies.GetServerMetadata())};
#endif
    assemblies.AddTo(resources);

    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, std::move(resources))};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    string startup_error {ServerEngineTests::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto registrar {server->GetPropertyRegistrar("Critter")};
    REQUIRE(registrar);
    AnyData::Document document {};
    document.Emplace("RuntimeManagedMigrated", string {"first"});
    document.Emplace("RuntimeAngelScriptMigrated", string {"second"});

    CHECK(PropertiesSerializer::MigrateDocument(registrar, document));
    CHECK(document["RuntimeManagedMigrated"].AsString() == "managed first");
#if FO_ANGELSCRIPT_SCRIPTING
    CHECK(document["RuntimeAngelScriptMigrated"].AsString() == "angelscript second");
#else
    CHECK(document["RuntimeAngelScriptMigrated"].AsString() == "second");
#endif

    hstring migrated_proto {server->ResolveDocumentProto(server->Hashes.to_hashed_string("Critter"), server->Hashes.to_hashed_string("RuntimeLegacyRat"), document)};
    CHECK(migrated_proto.as_str() == "UnitTestRat");
}

TEST_CASE("ManagedDocumentMigratorsMissingEverywhereStopStartup", "[managed][scripting][migration]")
{
    auto metadata {MakeRuntimeCallbackMetadata({{"Property", "Critter", "Transform", "RuntimeManagedMigrated", "ManagedRuntimeProbe::AbsentMigrator"}})};
    auto settings {ServerEngineTests::MakeServerTestSettings()};

    SECTION("WithoutAssemblies")
    {
        ServerEngineTests::CheckServerStartupFailsSafely(settings, ServerEngineTests::MakeServerTestResources(ServerEngineTests::ServerTestScriptMode::Default, metadata));
    }

    SECTION("WithAssemblies")
    {
        ManagedRuntimeTestResources assemblies {metadata};
        auto resources {ServerEngineTests::MakeServerTestResources(ServerEngineTests::ServerTestScriptMode::Default, metadata)};
        assemblies.AddTo(resources);

        ServerEngineTests::CheckServerStartupFailsSafely(settings, std::move(resources));
    }
}

TEST_CASE("ManagedCritterRegistryScanCover", "[managed][scripting][entity]")
{
    ManagedRuntimeTestResources assemblies {};
    auto settings {ServerEngineTests::MakeServerTestSettings()};
    BakerTests::OverrideSetting(settings.Network.DisableInterthreadCommunication, true);
    BakerTests::OverrideSetting(settings.Server.SingleThreadedLogic, false);
    auto resources {ServerEngineTests::MakeServerTestResources(ServerEngineTests::ServerTestScriptMode::Default, assemblies.GetServerMetadata())};
    assemblies.AddTo(resources);
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, std::move(resources))};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    string startup_error {ServerEngineTests::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
    auto ctx {server->RequireCurrentSyncContext()};
    hstring pid {server->Hashes.to_hashed_string("UnitTestRat")};
    REQUIRE(server->EntityMngr.GetCritters().empty());

    auto player {server->CreateCritter(pid, true).hold_ref()};
    auto npc {server->CreateCritter(pid, false).hold_ref()};
    auto other_npc {server->CreateCritter(pid, false).hold_ref()};
    vector<ptr<ServerEntity>> actors {player.get(), npc.get(), other_npc.get()};
    auto cleanup {scope_exit([&]() noexcept {
        safe_call([&] {
            ctx->SyncEntities(actors);
            server->CrMngr.DestroyCritter(other_npc);
            server->CrMngr.DestroyCritter(npc);
            server->CrMngr.DestroyCritter(player);
        });
    })};
    int64_t player_id {player->GetId().underlying_value()};
    int64_t npc_id {npc->GetId().underlying_value()};
    int64_t other_npc_id {other_npc->GetId().underlying_value()};
    auto name {[&server](string_view method) { return server->Hashes.to_hashed_string(strex("ManagedRuntimeProbe::{}", method).str()); }};
    auto raw {server->FindFunc<int32_t, int64_t, int64_t, int64_t>(name("RegistryAnyUncovered"))};
    auto reject {server->FindFunc<string, int32_t, int64_t>(name("RegistryUncoveredFailure"))};
    auto filtered {server->FindFunc<vector<int64_t>, int32_t>(name("RegistryCoveredIds"))};
    REQUIRE(raw);
    REQUIRE(reject);
    REQUIRE(filtered);
    ctx->Release();
    REQUIRE(ctx->IsEmpty());
    REQUIRE_FALSE(IsEntityAccessValid(npc, false));

    SECTION("RawAnyKeepsForeignActorUncovered")
    {
        REQUIRE(raw.Call(player_id, npc_id, other_npc_id));
        CHECK(raw.GetResult() == 0);
        CHECK(ctx->IsEmpty());
        CHECK_FALSE(IsEntityAccessValid(npc, false));

        REQUIRE(reject.Call(10, npc_id));
        CHECK(reject.GetResult().starts_with("NativeCallException|"));
        CHECK(reject.GetResult().find("Entity access without sync") != string::npos);
        CHECK(ctx->IsEmpty());
    }

    SECTION("FilteredScansRejectAnUncoveredCritter")
    {
        for (int32_t query : {1, 2, 3, 4, 5}) {
            INFO(query);
            REQUIRE(reject.Call(query, npc_id));
            CHECK(reject.GetResult().starts_with("NativeCallException|"));
            CHECK(reject.GetResult().find("Entity access without sync") != string::npos);
            CHECK(ctx->IsEmpty());
            CHECK_FALSE(IsEntityAccessValid(npc, false));
        }
    }

    SECTION("CoveredFiltersKeepExactIdentities")
    {
        ctx->SyncEntities(actors);
        vector<ptr<ServerEntity>> before {ctx->GetHeldEntities()};
        vector<vector<int64_t>> expected {
            {player_id, npc_id, other_npc_id},
            {player_id},
            {npc_id, other_npc_id},
            {npc_id, other_npc_id},
            {npc_id, other_npc_id},
            {npc_id, other_npc_id},
        };

        for (size_t query {0}; query < expected.size(); query++) {
            INFO(query);
            REQUIRE(filtered.Call(numeric_cast<int32_t>(query)));
            vector<int64_t> actual {filtered.GetResult()};
            std::ranges::sort(actual);
            std::ranges::sort(expected[query]);
            CHECK(actual == expected[query]);
            CHECK(ctx->GetHeldEntities() == before);
        }
    }
}

TEST_CASE("ManagedEventListsCrossAsBlocksAndApplyTogether", "[managed][scripting][entity]")
{
    ManagedRuntimeTestResources assemblies {};
    auto settings {ServerEngineTests::MakeServerTestSettings()};
    BakerTests::OverrideSetting(settings.Network.DisableInterthreadCommunication, true);
    auto resources {ServerEngineTests::MakeServerTestResources(ServerEngineTests::ServerTestScriptMode::Default, assemblies.GetServerMetadata())};
    assemblies.AddTo(resources);
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, std::move(resources))};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    string startup_error {ServerEngineTests::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
    auto name {[&server](string_view method) { return server->Hashes.to_hashed_string(strex("ManagedRuntimeProbe::{}", method).str()); }};

    auto location {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("UnitTestLocation"), vector<hstring> {server->Hashes.to_hashed_string("UnitTestMap")})};
    REQUIRE(location->GetMaps().size() == 1);
    ptr<Map> map {location->GetMaps().front()};
    auto proto {server->GetProtoItem(server->Hashes.to_hashed_string("TestItem"))};
    REQUIRE(proto);
    vector<refcount_ptr<StaticItem>> items {};

    for (int64_t i {1}; i <= 220; i++) {
        auto item {safe_alloc::make_refcounted<StaticItem>(server.get(), ident_t {i}, proto, nullptr, map->GetProtoId())};
        item->SetEntityLock(nullptr);
        items.emplace_back(std::move(item));
    }

    REQUIRE(server->CallFunc(name("SubscribePlacementEdits")));
    auto choose_edit {server->FindFunc<void, string>(name("ChoosePlacementEdit"))};
    auto take_crossings {server->FindFunc<int64_t>(name("TakeListCrossings"))};
    REQUIRE(choose_edit);
    REQUIRE(take_crossings);

    auto pick {[&items](size_t first, size_t count) {
        vector<ptr<StaticItem>> picked {};

        for (size_t i {first}; i < first + count; i++) {
            picked.emplace_back(items[i]);
        }

        return picked;
    }};
    vector<ptr<StaticItem>> statics {};
    vector<ptr<StaticItem>> dynamics {};
    auto fire {[&](string_view edit, size_t static_count) {
        statics = pick(0, static_count);
        dynamics = pick(static_count, 20);
        REQUIRE(choose_edit.Call(string {edit}));
        REQUIRE(take_crossings.Call());
        Entity::EventResult result {server->OnMapGenerate.Fire(map, statics, dynamics)};
        REQUIRE(take_crossings.Call());
        return result;
    }};

    // Each list goes over once and comes back once, however many placements the map has
    for (size_t static_count : vector<size_t> {10, 200}) {
        INFO(static_count);
        CHECK(fire("", static_count) == Entity::EventResult::ContinueChain);
        CHECK(statics == pick(0, static_count));
        CHECK(dynamics == pick(static_count, 20));
        CHECK(take_crossings.GetResult() == 4);
    }

    CHECK(fire("replace", 10) == Entity::EventResult::ContinueChain);
    CHECK(statics == pick(1, 9));
    CHECK(dynamics == vector<ptr<StaticItem>> {items[11], items[10]});

    // The bridge reports the fault of a handler without a result, and a rejected value reaches the event itself
    for (string_view edit : {"fault", "null list"}) {
        INFO(edit);
        CHECK(fire(edit, 10) == (edit == "fault" ? Entity::EventResult::ContinueChain : Entity::EventResult::StopChain));
        CHECK(statics == pick(0, 10));
        CHECK(dynamics == pick(10, 20));
    }

    // An empty entry crosses as it is, and the map generation refuses it
    CHECK(fire("null entry", 10) == Entity::EventResult::ContinueChain);
    REQUIRE(dynamics.size() == 21);
    CHECK_FALSE(dynamics.back().as_nptr());

    // Placements are shared between maps, so a write is a fault and leaves the template alone
    CHECK(fire("write", 10) == Entity::EventResult::ContinueChain);
    CHECK(statics == pick(0, 10));
    CHECK(items[10]->GetNoBlock() == proto->GetNoBlock());

    // Scalars cross in a frame. A handler that wrote one and then failed does not reach it either
    auto player {ServerEngineTests::CreateStandalonePlayer(server, "SpeedEditor")};
    auto critter {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestRat"), false)};
    vector<ptr<ServerEntity>> cover {player, critter};
    server->RequireCurrentSyncContext()->SyncEntities(cover);
    REQUIRE(server->CallFunc(name("SubscribeFailingSpeedEdit")));
    int32_t speed {400};
    CHECK(server->OnPlayerMoveCritter.Fire(player, critter, speed) == Entity::EventResult::StopChain);
    CHECK(speed == 400);
}

TEST_CASE("ManagedTimeEventsAwaitCompletion", "[managed][scripting][time-events]")
{
    ManagedRuntimeTestResources assemblies {};
    auto settings {ServerEngineTests::MakeServerTestSettings()};
    BakerTests::OverrideSetting(settings.Network.DisableInterthreadCommunication, true);
    auto resources {ServerEngineTests::MakeServerTestResources(ServerEngineTests::ServerTestScriptMode::Default, assemblies.GetServerMetadata())};
    assemblies.AddTo(resources);
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, std::move(resources))};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    string startup_error {ServerEngineTests::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
    vector<timespan> scheduled_delays {};
    TimeEventManager::DispatcherHooks hooks {};
    hooks.Schedule = [&scheduled_delays](refcount_ptr<Entity>, uint32_t, timespan delay) { scheduled_delays.push_back(delay); };
    server->TimeEventMngr.SetDispatcherHooks(std::move(hooks));
    auto clear_hooks {scope_exit([&server]() noexcept { server->TimeEventMngr.ClearDispatcherHooks(); })};

    auto name {[&server](string_view method) { return server->Hashes.to_hashed_string(strex("ManagedRuntimeProbe::{}", method).str()); }};
    auto start {server->FindFunc<uint32_t, int32_t>(name("StartAwaitedTimer"))};
    auto release {server->FindFunc<void>(name("ReleaseAwaitedTimer"))};
    auto starts {server->FindFunc<int32_t>(name("GetTimerStarts"))};
    auto finishes {server->FindFunc<int32_t>(name("GetTimerFinishes"))};
    auto finish_frame {server->FindFunc<int64_t>(name("GetTimerFinishFrame"))};
    auto errors {server->FindFunc<int32_t>(name("GetTimerErrors"))};
    REQUIRE(start);
    REQUIRE(release);
    REQUIRE(starts);
    REQUIRE(finishes);
    REQUIRE(finish_frame);
    REQUIRE(errors);

    auto previous_exception_callback {exceptions::get_callback()};
    exceptions::set_callback([previous = previous_exception_callback](string_view message, const stack_trace::catched_data& trace, bool fatal) {
        if (message.find("Awaited timer probe failure") == string_view::npos && previous) {
            previous(message, trace, fatal);
        }
    });

    auto restore_exception_callback {scope_exit([previous = std::move(previous_exception_callback)]() mutable noexcept { exceptions::set_callback(std::move(previous)); })};

    {
        auto value {server->FindFunc<int32_t>(name("GetCompletedTaskValue"))};
        REQUIRE(value);
        int32_t completions {0};
        bool success {false};
        REQUIRE(value.CallWithCompletion([&](bool result) {
            completions++;
            success = result;
        }));
        CHECK(value.GetResult() == 42);
        CHECK(completions == 1);
        CHECK(success);

        auto text {server->FindFunc<string>(name("GetCompletedTaskText"))};
        REQUIRE(text);
        success = false;
        REQUIRE(text.CallWithCompletion([&](bool result) {
            completions++;
            success = result;
        }));
        CHECK(text.GetResult() == "completed");
        CHECK(completions == 2);
        CHECK(success);
    }

    for (int32_t index {0}; index < 11; index++) {
        int32_t mode {index == 10 ? 7 : index >= 7 ? index + 1 : index};
        CAPTURE(mode);
        REQUIRE(start.Call(mode));
        uint32_t id {start.GetResult()};
        scheduled_delays.clear();
        auto events {server->TimeEventMngr.GetTimeEvents(server)};
        auto found {std::ranges::find_if(events, [id](const auto& event) { return event->Id == id; })};
        REQUIRE(found != events.end());
        auto event {*found};
        CHECK(server->TimeEventMngr.CountTimeEvent(server, {}, id) == 1);
        CHECK(server->TimeEventMngr.CountTimeEvent(server, event->FuncName, {}) == 1);

        event->FireTime = server->GameTime.GetFrameTime();
        (void)server->TimeEventMngr.FireAndAdvance(server, id);

        REQUIRE(starts.Call());
        CHECK(starts.GetResult() == 1);
        CHECK(server->TimeEventMngr.CountTimeEvent(server, {}, id, false) == 1);
        CHECK(server->TimeEventMngr.CountTimeEvent(server, {}, id, true) == 0);
        CHECK(server->TimeEventMngr.CountTimeEvent(server, event->FuncName, {}, true) == 0);
        CHECK(server->TimeEventMngr.CountTimeEvent(server, event->FuncName, {}, false) == 1);
        REQUIRE(finishes.Call());
        CHECK(finishes.GetResult() == 0);

        if (mode == 0) {
            auto queue {server->FindFunc<uint32_t>(name("QueueAwaitedTimer"))};
            REQUIRE(queue);

            bool queued {queue.Call()};
            REQUIRE(queued);

            uint32_t queued_id {queue.GetResult()};
            CHECK(server->TimeEventMngr.CountTimeEvent(server, event->FuncName, {}, true) == 1);
            CHECK(server->TimeEventMngr.CountTimeEvent(server, event->FuncName, {}, false) == 2);
            CHECK(server->TimeEventMngr.CountTimeEvent(server, {}, queued_id) == 1);
            CHECK(server->TimeEventMngr.CountTimeEvent(server, {}, queued_id, false) == 1);

            server->TimeEventMngr.StopTimeEvent(server, {}, queued_id);
            scheduled_delays.clear();

            server->TimeEventMngr.ModifyTimeEvent(server, {}, id, timespan {std::chrono::seconds {7}}, vector<any_t> {any_t {"external"}});
        }
        else if (mode == 5) {
            server->TimeEventMngr.StopTimeEvent(server, {}, id);
            CHECK(server->TimeEventMngr.CountTimeEvent(server, {}, id, false) == 0);
        }

        if (mode == 6) {
            server->TimeEventMngr.ClearTimeEvents();
            CHECK(server->TimeEventMngr.CountTimeEvent(server, {}, id, false) == 0);
        }

        for (int32_t frame {0}; frame < 3; frame++) {
            server->FrameAdvance();
        }

        CHECK(scheduled_delays.empty());
        event->FireTime = server->GameTime.GetFrameTime();
        (void)server->TimeEventMngr.FireAndAdvance(server, id);
        server->TimeEventMngr.ProcessTimeEvents();
        optional<timespan> next {};
        auto ready {server->TimeEventMngr.CollectReadyTimeEvents(next)};
        CHECK(std::ranges::none_of(ready, [id](const auto& candidate) { return candidate.Event->Id == id; }));
        REQUIRE(starts.Call());
        CHECK(starts.GetResult() == 1);

        if (mode == 7) {
            break;
        }

        REQUIRE(release.Call());

        for (int32_t frame {0}; frame < 4; frame++) {
            server->FrameAdvance();
        }

        REQUIRE(finishes.Call());
        CHECK(finishes.GetResult() == 1);
        REQUIRE(errors.Call());
        CHECK(errors.GetResult() == (mode == 4 || mode == 8 || mode == 9 || mode == 10 ? 1 : 0));

        if (mode == 5) {
            CHECK(scheduled_delays.empty());
        }
        else {
            REQUIRE(scheduled_delays.size() == 1);
            CHECK(scheduled_delays.front() == TimeEventManager::MIN_REPEAT_TIME);
        }

        auto next_delay {server->TimeEventMngr.FireAndAdvance(server, id)};

        if (mode == 0 || mode == 1 || mode == 8 || mode == 9) {
            CHECK(server->TimeEventMngr.CountTimeEvent(server, {}, id) == 1);
            CHECK(server->TimeEventMngr.CountTimeEvent(server, {}, id, false) == 1);
            REQUIRE(next_delay.has_value());
            CHECK(next_delay.value() > timespan::zero);
            timespan interval {std::chrono::seconds {mode == 0 ? 7 : 5}};
            CHECK(event->RepeatDuration == interval);
            REQUIRE(finish_frame.Call());
            CHECK(event->FireTime.nanoseconds() == finish_frame.GetResult() + interval.nanoseconds());
            REQUIRE(event->Data.size() == 1);
            CHECK(event->Data.front() == any_t {mode == 0 ? "external" : mode == 9 ? "before await" : "after await"});
        }
        else {
            CHECK(server->TimeEventMngr.CountTimeEvent(server, {}, id, false) == 0);
            CHECK_FALSE(next_delay.has_value());
        }

        server->TimeEventMngr.StopTimeEvent(server, {}, id);
    }

    {
        auto owner {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestRat"), false).hold_ref()};
        auto start_owned {server->FindFunc<uint32_t, ptr<Critter>>(name("StartAwaitedCritterTimer"))};
        REQUIRE(start_owned);
        REQUIRE(start_owned.Call(owner));
        uint32_t id {start_owned.GetResult()};
        auto events {server->TimeEventMngr.GetTimeEvents(owner)};
        REQUIRE(events.size() == 1);
        auto event {events.front()};
        event->FireTime = server->GameTime.GetFrameTime();
        CHECK_FALSE(server->TimeEventMngr.FireAndAdvance(owner, id).has_value());
        scheduled_delays.clear();
        server->CrMngr.DestroyCritter(owner);
        REQUIRE(release.Call());

        for (int32_t frame {0}; frame < 4; frame++) {
            server->FrameAdvance();
        }

        CHECK(scheduled_delays.empty());
        CHECK_FALSE(server->TimeEventMngr.FireAndAdvance(owner, id).has_value());
    }

    server->Unlock();
    unlock.release();
    server->Shutdown();
    shutdown.release();
    CHECK(server->TimeEventMngr.GetDiagnostics().EventCount == 0);
    CHECK(server->GetRefCount() == 1);

    {
        auto live_resources {ServerEngineTests::MakeServerTestResources(ServerEngineTests::ServerTestScriptMode::Default, assemblies.GetServerMetadata())};
        assemblies.AddTo(live_resources);
        auto live_server {safe_alloc::make_refcounted<ServerEngine>(&settings, std::move(live_resources))};
        auto shutdown_live {scope_exit([&live_server]() noexcept { safe_call([&live_server] { live_server->Shutdown(); }); })};
        REQUIRE(ServerEngineTests::WaitForServerStart(live_server).empty());
        REQUIRE(live_server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock_live {scope_exit([&live_server]() noexcept { safe_call([&live_server] { live_server->Unlock(); }); })};
        auto live_name {[&live_server](string_view method) { return live_server->Hashes.to_hashed_string(strex("ManagedRuntimeProbe::{}", method).str()); }};
        auto live_start {live_server->FindFunc<uint32_t, ptr<Critter>>(live_name("StartAwaitedCritterTimer"))};
        auto live_starts {live_server->FindFunc<int32_t>(live_name("GetTimerStarts"))};
        auto live_finishes {live_server->FindFunc<int32_t>(live_name("GetTimerFinishes"))};
        auto live_finish_frame {live_server->FindFunc<int64_t>(live_name("GetTimerFirstFinishFrame"))};
        auto live_second_start {live_server->FindFunc<int64_t>(live_name("GetTimerSecondStartFrame"))};
        auto live_release {live_server->FindFunc<void>(live_name("ReleaseAwaitedTimer"))};
        REQUIRE(live_start);
        REQUIRE(live_starts);
        REQUIRE(live_finishes);
        REQUIRE(live_finish_frame);
        REQUIRE(live_second_start);
        REQUIRE(live_release);
        {
            auto owner {live_server->CreateCritter(live_server->Hashes.to_hashed_string("UnitTestRat"), false).hold_ref()};
            REQUIRE(live_start.Call(owner));
            uint32_t id {live_start.GetResult()};
            auto events {live_server->TimeEventMngr.GetTimeEvents(owner)};
            REQUIRE(events.size() == 1);
            auto event {events.front()};
            live_server->Unlock();
            unlock_live.release();

            auto wait_for {[&](const function<bool()>& condition) {
                auto deadline {std::chrono::steady_clock::now() + std::chrono::seconds {30}};

                while (std::chrono::steady_clock::now() < deadline) {
                    {
                        REQUIRE(live_server->Lock(timespan {std::chrono::seconds {10}}));
                        auto unlock_check {scope_exit([&live_server]() noexcept { safe_call([&live_server] { live_server->Unlock(); }); })};

                        if (condition()) {
                            return true;
                        }
                    }

                    std::this_thread::sleep_for(std::chrono::milliseconds {10});
                }

                return false;
            }};

            REQUIRE(wait_for([&] { return live_starts.Call() && live_starts.GetResult() == 1; }));
            REQUIRE(live_server->Lock(timespan {std::chrono::seconds {10}}));
            auto unlock_modify {scope_exit([&live_server]() noexcept { safe_call([&live_server] { live_server->Unlock(); }); })};
            live_server->RequireCurrentSyncContext()->SyncEntity(owner);
            timespan interval {std::chrono::milliseconds {200}};
            live_server->TimeEventMngr.ModifyTimeEvent(owner, {}, id, interval, std::nullopt);
            live_server->Unlock();
            unlock_modify.release();
            std::this_thread::sleep_for(std::chrono::milliseconds {300});
            REQUIRE(live_server->Lock(timespan {std::chrono::seconds {10}}));
            auto unlock_release {scope_exit([&live_server]() noexcept { safe_call([&live_server] { live_server->Unlock(); }); })};
            live_server->RequireCurrentSyncContext()->SyncEntity(owner);
            REQUIRE(live_starts.Call());
            CHECK(live_starts.GetResult() == 1);
            CHECK(live_server->TimeEventMngr.CountTimeEvent(owner, {}, id, false) == 1);
            CHECK(live_server->TimeEventMngr.CountTimeEvent(owner, {}, id, true) == 0);
            REQUIRE(live_release.Call());
            live_server->Unlock();
            unlock_release.release();
            REQUIRE(wait_for([&] { return live_starts.Call() && live_starts.GetResult() >= 2; }));
            REQUIRE(live_server->Lock(timespan {std::chrono::seconds {10}}));
            auto unlock_stop {scope_exit([&live_server]() noexcept { safe_call([&live_server] { live_server->Unlock(); }); })};
            REQUIRE(live_finish_frame.Call());
            REQUIRE(live_second_start.Call());
            REQUIRE(live_finishes.Call());
            CHECK(live_finishes.GetResult() >= 2);
            CHECK(live_second_start.GetResult() >= live_finish_frame.GetResult() + interval.nanoseconds());
            live_server->RequireCurrentSyncContext()->SyncEntity(owner);
            live_server->TimeEventMngr.StopTimeEvent(owner, {}, id);
            live_server->CrMngr.DestroyCritter(owner);
            event.reset();
            live_server->Unlock();
            unlock_stop.release();
        }

        live_server->Shutdown();
        shutdown_live.release();
        CHECK(live_server->GetRefCount() == 1);
    }

    auto client_settings {ClientEngineTests::MakeClientTestSettings()};
    auto client_resources {ClientEngineTests::MakeClientTestResources()};
    assemblies.AddTo(client_resources);
    auto client {ClientEngineTests::MakeClientEngine(client_settings, std::move(client_resources))};
    auto shutdown_client {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto client_name {[&client](string_view method) { return client->Hashes.to_hashed_string(strex("ManagedRuntimeProbe::{}", method).str()); }};
    auto client_start {client->FindFunc<uint32_t, int32_t>(client_name("StartAwaitedTimer"))};
    auto client_release {client->FindFunc<void>(client_name("ReleaseAwaitedTimer"))};
    auto client_starts {client->FindFunc<int32_t>(client_name("GetTimerStarts"))};
    auto client_finish_frame {client->FindFunc<int64_t>(client_name("GetTimerFinishFrame"))};
    REQUIRE(client_start);
    REQUIRE(client_release);
    REQUIRE(client_starts);
    REQUIRE(client_finish_frame);
    REQUIRE(client_start.Call(0));
    uint32_t client_id {client_start.GetResult()};
    auto client_events {client->TimeEventMngr.GetTimeEvents(client)};
    auto client_found {std::ranges::find_if(client_events, [client_id](const auto& candidate) { return candidate->Id == client_id; })};
    REQUIRE(client_found != client_events.end());
    auto client_event {*client_found};
    client_event->FireTime = client->GameTime.GetFrameTime();
    client->MainLoop();
    CHECK(client->TimeEventMngr.CountTimeEvent(client, {}, client_id, false) == 1);
    CHECK(client->TimeEventMngr.CountTimeEvent(client, {}, client_id, true) == 0);
    client_event->FireTime = client->GameTime.GetFrameTime();
    client->MainLoop();
    REQUIRE(client_starts.Call());
    CHECK(client_starts.GetResult() == 1);

    timespan client_interval {std::chrono::seconds {7}};
    client->TimeEventMngr.ModifyTimeEvent(client, {}, client_id, client_interval, std::nullopt);
    REQUIRE(client_release.Call());

    for (int32_t frame {0}; frame < 4; frame++) {
        client->MainLoop();
    }

    REQUIRE(client_finish_frame.Call());
    CHECK(client_event->FireTime.nanoseconds() == client_finish_frame.GetResult() + client_interval.nanoseconds());
    REQUIRE(client_starts.Call());
    CHECK(client_starts.GetResult() == 1);
    client->TimeEventMngr.StopTimeEvent(client, {}, client_id);
    client_event.reset();
}

#if FO_HAVE_AGENT_CLIENT && (FO_AGENT_CLIENT_SCOPES & 2) == 2
TEST_CASE("ManagedAgentToolsRunAcrossClientFrames", "[managed][scripting][agent]")
{
    using namespace AgentHostTests;

    ManagedRuntimeTestResources assemblies {};
    auto client_settings {ClientEngineTests::MakeClientTestSettings()};
    BakerTests::OverrideSetting(client_settings.Agent.Enabled, true);
    auto client_resources {ClientEngineTests::MakeClientTestResources()};
    assemblies.AddTo(client_resources);
    auto client {ClientEngineTests::MakeClientEngine(client_settings, std::move(client_resources))};
    auto shutdown_client {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto name {[&client](string_view method) { return client->Hashes.to_hashed_string(strex("AgentToolRuntimeProbe::{}", method).str()); }};
    auto set_ready {client->FindFunc<void, bool>(name("SetReady"))};
    REQUIRE(set_ready);
    REQUIRE(set_ready.Call(false));

    nptr<AgentHost> host {client->GetAgentHost()};
    REQUIRE(host);

    AgentTestClient agent {host->GetPort()};
    GetAgentTestResult(agent.Initialize());

    vector<string> names {ListToolNames(GetAgentTestResult(agent.Call("tools/list", nlohmann::json::object())))};
    CHECK(std::ranges::find(names, "probe.wait_ready") != names.end());
    CHECK(std::ranges::find(names, "probe.await_event") != names.end());
    CHECK(std::ranges::find(names, "probe.mapper_echo") == names.end());

    auto start {[&agent](string_view tool, const nlohmann::json& arguments) -> uint64_t {
        nlohmann::json queued {};
        queued = GetAgentTestResult(agent.Call("tools/call", {{"name", tool}, {"arguments", arguments}, {"waitMs", 0}}));
        REQUIRE(queued["status"] == "queued");
        return queued["operationId"].get<uint64_t>();
    }};
    auto get {[&agent](uint64_t operation_id) { return GetAgentTestResult(agent.Call("operations/get", {{"operationId", operation_id}})); }};
    auto cancel {[&agent](uint64_t operation_id) { CHECK(GetAgentTestResult(agent.Call("operations/cancel", {{"operationId", operation_id}}))["cancelRequested"] == true); }};

    // The client dispatches agent calls after the frame pumped the script continuations, so each await takes a frame
    auto run_until_finished {[&client, &get](uint64_t operation_id) {
        nlohmann::json operation {};
        operation = get(operation_id);

        for (int32_t frame {0}; frame < 16 && (operation["status"] == "queued" || operation["status"] == "running"); frame++) {
            client->MainLoop();
            operation = get(operation_id);
        }

        INFO(operation.dump());
        REQUIRE((operation["status"] != "queued" && operation["status"] != "running"));
        return operation;
    }};

    // A wait resumes frame by frame and completes once its condition holds
    {
        uint64_t operation_id {start("probe.wait_ready", {{"timeoutMs", 60000}})};
        client->MainLoop();
        client->MainLoop();

        nlohmann::json running {};
        running = get(operation_id);
        CHECK(running["status"] == "running");
        CHECK(running["message"] == "Waiting for the probe");
        REQUIRE(set_ready.Call(true));

        nlohmann::json completed {};
        completed = run_until_finished(operation_id);
        CHECK(completed["status"] == "completed");
        CHECK(completed["result"].get<int32_t>() >= 3);
    }

    // A cancel request ends the wait as cancelled
    {
        REQUIRE(set_ready.Call(false));

        uint64_t operation_id {start("probe.wait_ready", {{"timeoutMs", 60000}})};
        client->MainLoop();
        cancel(operation_id);

        nlohmann::json cancelled {};
        cancelled = run_until_finished(operation_id);
        CHECK(cancelled["status"] == "cancelled");
    }

    // The call token stops an awaited event, which otherwise completes the call
    {
        uint64_t cancelled_id {start("probe.await_event", nlohmann::json::object())};
        client->MainLoop();
        client->MainLoop();
        CHECK(get(cancelled_id)["status"] == "running");
        cancel(cancelled_id);
        CHECK(run_until_finished(cancelled_id)["status"] == "cancelled");

        uint64_t completed_id {start("probe.await_event", nlohmann::json::object())};
        client->MainLoop();

        auto fire {client->FindFunc<void, int32_t>(name("FireEvent"))};
        REQUIRE(fire);
        REQUIRE(fire.Call(7));

        nlohmann::json completed {};
        completed = run_until_finished(completed_id);
        CHECK(completed["status"] == "completed");
        CHECK(completed["result"] == 7);
    }

    // A target changed during an await fails the call
    {
        uint64_t operation_id {start("probe.revalidate", nlohmann::json::object())};
        client->MainLoop();
        REQUIRE(get(operation_id)["status"] == "running");

        auto change {client->FindFunc<void>(name("ChangeTarget"))};
        REQUIRE(change);
        REQUIRE(change.Call());

        nlohmann::json failed {};
        failed = run_until_finished(operation_id);
        CHECK(failed["status"] == "failed");
        CHECK(failed["error"] == "Target changed while waiting");
    }
}
#endif

#if FO_HAVE_AGENT_MAPPER && (FO_AGENT_MAPPER_SCOPES & 2) == 2
TEST_CASE("ManagedAgentToolsRegisterInTheMapper", "[managed][scripting][agent]")
{
    using namespace AgentHostTests;

    ManagedRuntimeTestResources assemblies {};
    auto mapper_settings {MapperTests::MakeMapperTestSettings()};
    BakerTests::OverrideSetting(mapper_settings.Agent.Enabled, true);
    auto mapper_resources {MapperTests::MakeMapperTestResources()};
    assemblies.AddTo(mapper_resources);
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&mapper_settings, std::move(mapper_resources), &GetApp()->MainWindow)};
    auto shutdown_mapper {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    nptr<AgentHost> host {mapper->GetAgentHost()};
    REQUIRE(host);

    AgentTestClient agent {host->GetPort()};
    GetAgentTestResult(agent.Initialize());

    vector<string> names {ListToolNames(GetAgentTestResult(agent.Call("tools/list", nlohmann::json::object())))};
    CHECK(std::ranges::find(names, "probe.mapper_echo") != names.end());
    CHECK(std::ranges::find(names, "probe.wait_ready") == names.end());

    nlohmann::json queued {};
    queued = GetAgentTestResult(agent.Call("tools/call", {{"name", "probe.mapper_echo"}, {"arguments", {{"text", "hi"}}}, {"waitMs", 0}}));
    REQUIRE(queued["status"] == "queued");

    // The mapper loop dispatches agent calls the same way once its frame has advanced
    host->DispatchMainLoop();

    nlohmann::json completed {};
    completed = GetAgentTestResult(agent.Call("operations/get", {{"operationId", queued["operationId"]}}));
    CHECK(completed["status"] == "completed");
    CHECK(completed["result"] == "mapper:hi");
}
#endif

#if FO_DATABASE_SQLITE
TEST_CASE("ManagedSnapshotRestoresTimersAndMovementInAFreshSession", "[managed][scripting][snapshot]")
{
    ManagedRuntimeTestResources assemblies {};
    string storage_root {ServerEngineTests::MakeTempServerResourceDir("managed_session_restore")};
    auto cleanup {scope_exit([&storage_root]() noexcept { (void)fs::remove_dir_tree(storage_root); })};
    ServerSnapshotState state {};
    vector<uint8_t> payload {};
    ident_t critter_id {};
    mpos expected_end {};

    {
        auto settings {ServerEngineTests::MakeServerTestSettings()};
        BakerTests::OverrideSetting(settings.Server.DbStorage, strex("SQLite {}/source", storage_root).str());
        auto resources {ServerEngineTests::MakeServerTestResources(ServerEngineTests::ServerTestScriptMode::Default, assemblies.GetServerMetadata())};
        assemblies.AddTo(resources);
        auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, std::move(resources))};
        auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
        REQUIRE(ServerEngineTests::WaitForServerStart(server).empty());
        server->PauseSimulation();
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        {
            auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
            hstring map_pids[] {server->Hashes.to_hashed_string("UnitTestMap")};
            auto location {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("UnitTestLocation"), map_pids)};
            server->EntityMngr.MakePersistent(location, true, true);
            auto map {location->GetMapByIndex(0)};
            REQUIRE(map);
            auto critter {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestRat"), false)};
            server->MapMngr.AddCritterToMap(critter, map.get(), ServerEngineTests::SERVER_TEST_MOVE_START_HEX, mdir {}, {});
            server->EntityMngr.MakePersistent(critter, true, true);
            critter_id = critter->GetId();
            auto moving {ServerEngineTests::MakeServerMovementContext(map->GetSize(), critter->GetHex(), server->GameTime.GetFrameTime())};
            expected_end = moving->GetEndHex();
            server->StartCritterMoving(critter, std::move(moving), nullptr);
            auto global {server->FindFunc<void>(server->Hashes.to_hashed_string("ManagedRuntimeProbe::OnSnapshotTimer"))};
            REQUIRE(global);
            (void)server->TimeEventMngr.StartTimeEvent(server.get(), std::move(global), timespan {std::chrono::milliseconds {100}}, {}, {});
            array args {ComplexTypeDesc {.Kind = ComplexTypeKind::Simple, .BaseType = server->GetBaseType("Critter")}};
            nptr<const ScriptFuncDesc> desc {server->FindFunc(server->Hashes.to_hashed_string("ManagedRuntimeProbe::OnSnapshotCritterTimer"), const_span<ComplexTypeDesc> {args})};
            REQUIRE(desc);
            (void)server->TimeEventMngr.StartTimeEvent(critter, ScriptFunc<void, ptr<ScriptSelfEntity>> {desc}, timespan {std::chrono::milliseconds {100}}, {}, {});
        }
        auto captured {server->CreateSnapshot(timespan {std::chrono::seconds {10}})};
        REQUIRE(captured.Blockers.empty());
        REQUIRE(captured.State.has_value());
        state = std::move(*captured.State);
        payload = std::move(captured.Payload);
        REQUIRE(state.TimeEvents.size() == 2);
        REQUIRE(state.CritterMovements.size() == 1);
    }

    auto settings {ServerEngineTests::MakeServerTestSettings()};
    BakerTests::OverrideSetting(settings.Server.DbStorage, strex("SQLite {}/restored", storage_root).str());
    auto resources {ServerEngineTests::MakeServerTestResources(ServerEngineTests::ServerTestScriptMode::Default, assemblies.GetServerMetadata())};
    assemblies.AddTo(resources);
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, std::move(resources), ServerSnapshotRestore {state, payload})};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    REQUIRE(ServerEngineTests::WaitForServerStart(server).empty());
    bool complete {false};
    nanotime deadline {nanotime::now() + std::chrono::seconds {5}};
    while (!complete && nanotime::now() < deadline) {
        coarse_sleep(std::chrono::milliseconds {5});
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
        auto critter {server->EntityMngr.GetCritter(critter_id)};
        REQUIRE(critter);
        server->RequireCurrentSyncContext()->SyncEntity(critter);
        int32_t calls {0};
        REQUIRE(server->CallFunc(server->Hashes.to_hashed_string("ManagedRuntimeProbe::GetSnapshotTimerCalls"), calls));
        complete = calls == 2 && !critter->IsMoving() && critter->GetHex() == expected_end;
    }
    CHECK(complete);
}
#endif

FO_END_NAMESPACE

#endif
