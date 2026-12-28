// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Test_ServerEngineHelpers.h"

#if FO_NATIVE_SCRIPTING
#include "NativeScriptHost.h"
#include "NativeScriptManifest.h"
#endif

FO_BEGIN_NAMESPACE

using namespace ServerEngineTests;

namespace
{
    struct StartResult
    {
        bool Started {};
        vector<string> MissingScopes {};
        vector<string> Exceptions {};
    };

    // One value of every kind a project can declare for Game; `scoped` tells whether it is ready for a network
    auto MakeGameValuesMetadata(bool scoped) -> vector<uint8_t>
    {
        auto with_scope {[scoped](vector<string_view> record, string_view scope) -> vector<string_view> {
            if (scoped) {
                record.insert(record.end(), {"Scope", "=", scope});
            }

            return record;
        }};

        return BakerTests::MakeMetadataBlob({
            {"Entity", {{"TradeRoute"}}},
            {"EntityHolder",
                {
                    with_scope({"Server", "Game", "TradeRoute", "TradeRoutes", "Persistent"}, "TradeKeeper"),
                    {"Server", "Game", "TradeRoute", "ReadyRoutes", "Scope", "=", "TradeKeeper"},
                    {"Stub", "Game", "", "ClientRoutes"},
                    {"Server", "Critter", "TradeRoute", "OwnRoutes"},
                }},
            {"Property",
                {
                    with_scope({"Game", "Server", "int32", "DayNumber", "Mutable", "Persistent"}, "World"),
                    with_scope({"Game", "Common", "int32", "SeasonStage", "Mutable", "PublicSync"}, "World"),
                    with_scope({"Game", "Server", "int32", "ConstantValue"}, "Node"),
                    with_scope({"Game", "Server", "bool", "Trade", "Component"}, "TradeKeeper"),
                    with_scope({"Game", "Server", "int32", "Trade.Rate", "Mutable"}, "TradeKeeper"),
                    {"Game", "Server", "int32", "ReadyValue", "Mutable", "Scope", "=", "World"},
                    {"Game", "Client", "int32", "WindowState", "Mutable"},
                    {"Game", "Server", "int32", "ComputedValue", "Virtual"},
                    {"Critter", "Server", "int32", "CritterValue", "Mutable"},
                }},
        });
    }

    auto TryStartServer(GlobalSettings& settings, vector<uint8_t> metadata) -> StartResult
    {
        StartResult result {};
        mutex result_locker {};
        constexpr string_view callback_key {"network-scopes-test"};

        logging::set_callback(callback_key, [&](logging::type type, string_view message, nptr<const stack_trace::catched_data>) {
            if (type == logging::type::error && message.find(" has no scope") != string_view::npos) {
                scoped_lock locker {result_locker};
                result.MissingScopes.emplace_back(strvex(message.substr(message.find("Game "))).trim());
            }
        });
        auto restore_logger {scope_exit([callback_key]() noexcept { logging::set_callback(callback_key, {}); })};

        auto previous_exception_callback {exceptions::get_callback()};
        exceptions::set_callback([&](string_view message, const stack_trace::catched_data&, bool) {
            scoped_lock locker {result_locker};
            result.Exceptions.emplace_back(message);
        });
        auto restore_exception_callback {scope_exit([previous = std::move(previous_exception_callback)]() mutable noexcept { exceptions::set_callback(std::move(previous)); })};

        auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeServerTestResources(ServerTestScriptMode::Default, std::move(metadata)))};
        result.Started = WaitForServerStart(server).empty();
        server->Shutdown();

        std::ranges::sort(result.MissingScopes);
        return result;
    }
}

TEST_CASE("NodeWithUnscopedGameValuesOpensNothing")
{
    // Everything that a server opens or creates lies below this directory
    string root {MakeTempServerResourceDir("network_scopes")};
    string storage_dir {strex(root).combine_path("Storage").str()};
    string oplog_dir {strex(root).combine_path("OpLog").str()};
    auto remove_root {scope_exit([root]() noexcept { safe_call([root] { ignore_unused(fs::remove_dir_tree(root)); }); })};

    // The files of a storage show that it was opened; without such a storage the recovery log alone has to show it
#if FO_DATABASE_JSON
    string file_storage {strex("JSON {}", storage_dir).str()};
#else
    string file_storage {"Memory"};
#endif

    // A network needs a storage that several servers can open, in one process it is a named one
    string shared_storage {strex("Memory network_scopes_{}", std::chrono::steady_clock::now().time_since_epoch().count()).str()};

    auto start {[&](string_view node_name, string_view storage, bool scoped) -> StartResult {
        GlobalSettings settings {MakeServerTestSettings()};
        settings.ApplyWritableRoot(root);
        BakerTests::OverrideSetting(settings.Server.NodeName, string {node_name});
        BakerTests::OverrideSetting(settings.Server.DbStorage, string {storage});
        BakerTests::OverrideSetting(settings.DataBase.OpLogEnabled, true);
        BakerTests::OverrideSetting(settings.DataBase.OpLogPath, strex(oplog_dir).combine_path("Pending.oplog").str());
        return TryStartServer(settings, MakeGameValuesMetadata(scoped));
    }};

    StartResult refused {start("harbor", file_storage, false)};
    CHECK_FALSE(refused.Started);

    // One start names everything that is missing and nothing that needs no scope
    CHECK(refused.MissingScopes ==
        vector<string> {
            "Game holder entry TradeRoutes has no scope, add 'Scope = Node' or 'Scope = <Role>'",
            "Game property ConstantValue has no scope, add 'Scope = Node' or 'Scope = <Role>'",
            "Game property DayNumber has no scope, add 'Scope = Node' or 'Scope = <Role>'",
            "Game property SeasonStage has no scope, add 'Scope = Node' or 'Scope = <Role>'",
            "Game property Trade has no scope, add 'Scope = Node' or 'Scope = <Role>'",
            "Game property Trade.Rate has no scope, add 'Scope = Node' or 'Scope = <Role>'",
        });
    REQUIRE(refused.Exceptions.size() == 1);
    CHECK(refused.Exceptions.front().find("Server network needs a scope of every Game property\n- 6") != string::npos);
    CHECK_FALSE(fs::exists(root));

    // A single server needs no scopes; it also shows what the refused start would have opened
    StartResult single {start("", file_storage, false)};
    CHECK(single.Started);
    CHECK(single.MissingScopes.empty());
    CHECK(single.Exceptions.empty());
    CHECK(fs::exists(oplog_dir));
#if FO_DATABASE_JSON
    CHECK(fs::exists(storage_dir));
#endif

    for (const auto& [node_name, storage] : {pair<string_view, string_view> {"harbor", shared_storage}, {"", file_storage}}) {
        CAPTURE(node_name);
        StartResult scoped {start(node_name, storage, true)};
        CHECK(scoped.Started);
        CHECK(scoped.MissingScopes.empty());
        CHECK(scoped.Exceptions.empty());
    }
}

TEST_CASE("ClosedHolderEntryOfGameTakesNoEntity")
{
    GlobalSettings settings {MakeServerTestSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeServerTestResources(ServerTestScriptMode::Default, MakeGameValuesMetadata(true)))};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    string startup_error {WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
    auto ctx {server->RequireCurrentSyncContext()};
    auto engine_lock {server->GetEntityLock()};
    ctx->LockSingleton(engine_lock);
    auto unlock_singleton {scope_exit([&]() noexcept { safe_call([&] { ctx->UnlockSingleton(engine_lock); }); })};

    hstring routes_entry {server->Hashes.to_hashed_string("TradeRoutes")};
    hstring own_routes_entry {server->Hashes.to_hashed_string("OwnRoutes")};
    auto ids_prop {server->GetEntityHolderIdsProp(server, routes_entry)};
    auto cr {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestRat"), false)};
    ident_t route_id {server->EntityMngr.CreateCustomInnerEntity(server, routes_entry, {})->GetId()};
    size_t entities_count {server->EntityMngr.GetEntitiesCount()};

    auto check_refused {[](function<void()> access) { //
        CHECK_THROWS_MATCHES(access(), PropertiesException, Catch::Matchers::MessageMatches(Catch::Matchers::ContainsSubstring("Shared value is available only on the node that holds its role\n- TradeRoutesIds\n- TradeKeeper")));
    }};

    ids_prop->SetAvailable(false);
    check_refused([&] { server->ValidateHolderEntryAvailable(server, routes_entry); });
    check_refused([&] { ignore_unused(server->EntityMngr.CreateCustomInnerEntity(server, routes_entry, {})); });

#if FO_NATIVE_SCRIPTING
    NativeScriptHost host {server, &settings, BuildNativeScriptManifest(*server, "Server")};
    auto routes_it {std::ranges::find(host.GetManifest().HolderEntries, "TradeRoutes", &NativeScriptManifestHolderEntry::Name)};
    REQUIRE(routes_it != host.GetManifest().HolderEntries.end());
    check_refused([&] { ignore_unused(host.CreateInnerEntity(server, routes_it->Id, 0)); });
#endif

    CHECK(server->EntityMngr.GetEntitiesCount() == entities_count);
    CHECK(server->GetInnerEntities(routes_entry)->size() == 1);
    CHECK(server->GetProperties()->GetValueFast<vector<ident_t>>(ids_prop) == vector<ident_t> {route_id});

    // The held entities of a critter belong to its owner and ask no role; an unknown entry stays a separate fault
    CHECK_NOTHROW(server->ValidateHolderEntryAvailable(cr, own_routes_entry));
    CHECK_NOTHROW(server->ValidateHolderEntryAvailable(server, server->Hashes.to_hashed_string("ReadyRoutes")));
    CHECK_THROWS_WITH(server->ValidateHolderEntryAvailable(server, own_routes_entry), Catch::Matchers::ContainsSubstring("Missing required holder property"));

    ids_prop->SetAvailable(true);
    CHECK_NOTHROW(server->EntityMngr.CreateCustomInnerEntity(server, routes_entry, {}));
    CHECK(server->GetInnerEntities(routes_entry)->size() == 2);
}

FO_END_NAMESPACE
