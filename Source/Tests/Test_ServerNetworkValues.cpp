// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Test_ServerNetworkHelpers.h"

FO_BEGIN_NAMESPACE

using namespace ServerEngineTests;
using namespace ServerNetworkTests;

namespace
{
    // Values and held entities of the node itself and of two roles
    auto MakeValuesResources() -> FileSystem
    {
        return MakeServerTestResources(ServerTestScriptMode::Default,
            BakerTests::MakeMetadataBlob({
                {"Entity", {{"TradeRoute"}}},
                {"EntityHolder",
                    {
                        {"Server", "Game", "TradeRoute", "WorldRoutes", "Persistent", "Scope", "=", "World"},
                        {"Server", "Game", "TradeRoute", "OwnRoutes", "Persistent", "Scope", "=", "Node"},
                    }},
                {"Property",
                    {
                        {"Game", "Server", "int32", "DayNumber", "Mutable", "Persistent", "Historical", "Scope", "=", "World"},
                        {"Game", "Server", "int32", "SeasonStage", "Mutable", "Persistent", "Scope", "=", "World"},
                        {"Game", "Server", "int32", "AuctionPrice", "Mutable", "Persistent", "Scope", "=", "Auction"},
                        {"Game", "Server", "int32", "VisitCount", "Mutable", "Persistent", "Historical", "Scope", "=", "Node"},
                    }},
            }));
    }

    auto FindGameValue(ptr<ServerEngine> engine, string_view name) -> ptr<const Property>
    {
        auto prop {engine->GetProperties()->GetRegistrar()->FindProperty(name)};
        FO_VERIFY_AND_THROW(prop, "Unknown Game value", name);
        return prop;
    }

    // Inside of a job or of an event
    auto GetGameValue(ptr<ServerEngine> engine, string_view name) -> int32_t
    {
        return engine->GetValueAsInt(FindGameValue(engine, name));
    }

    auto ReadGameValue(ptr<ServerEngine> engine, string_view name) -> int32_t
    {
        return RunLocked(engine, [&]() { return GetGameValue(engine, name); });
    }

    void WriteGameValue(ptr<ServerEngine> engine, string_view name, int32_t value)
    {
        RunLocked(engine, [&]() { engine->SetValueAsInt(FindGameValue(engine, name), value); });
    }

    // Neither readable nor writable
    auto IsGameValueClosed(ptr<ServerEngine> engine, string_view name) -> bool
    {
        auto is_refused {[&](const function<void()>& access) {
            try {
                RunLocked(engine, access);
                return false;
            }
            catch (const PropertiesException& ex) {
                return string {ex.what()}.contains("Shared value is available only on the node that holds its role");
            }
        }};

        return is_refused([&]() { (void)GetGameValue(engine, name); }) && is_refused([&]() { engine->SetValueAsInt(FindGameValue(engine, name), 1); });
    }

    // The value itself, whoever may use it
    auto GetClosedGameValue(ptr<ServerEngine> engine, string_view name) -> int32_t
    {
        return engine->GetProperties()->GetValueFast<int32_t>(FindGameValue(engine, name));
    }

    auto CreateRoute(ptr<ServerEngine> engine, string_view entry) -> ident_t
    {
        return RunLocked(engine, [&]() {
            auto ctx {engine->RequireCurrentSyncContext()};
            auto engine_lock {engine->GetEntityLock()};
            ctx->LockSingleton(engine_lock);
            auto unlock {scope_exit([&]() noexcept { safe_call([&]() { ctx->UnlockSingleton(engine_lock); }); })};

            return engine->EntityMngr.CreateCustomInnerEntity(engine, engine->Hashes.to_hashed_string(entry), {})->GetId();
        });
    }

    auto GetRoutes(ptr<ServerEngine> engine, string_view entry) -> set<ident_t>
    {
        return RunLocked(engine, [&]() {
            set<ident_t> ids {};

            if (auto routes {engine->GetInnerEntities(engine->Hashes.to_hashed_string(entry))}) {
                for (const auto& route : *routes) {
                    ids.emplace(route->GetId());
                }
            }

            return ids;
        });
    }

    // The node asks for the roles before the end of `OnInit`. The answers are for the test
    void ClaimInInit(TestNetwork& network, string_view name, vector<string> roles, map<string, OwnershipResult>& answers)
    {
        network.SetPreparer(name, [roles = std::move(roles), &answers](ptr<ServerEngine> engine) {
            Subscribe(engine->OnInit, [roles, engine, &answers](FuncCallData&) mutable {
                for (const string& role : roles) {
                    answers[role] = engine->ClaimRole(role);
                }

                return Entity::EventResult::ContinueChain;
            });
        });
    }

    auto ClaimRole(ptr<ServerEngine> engine, string_view role) -> OwnershipResult
    {
        return RunLocked(engine, [&]() { return engine->ClaimRole(role); });
    }

    void ReleaseRole(ptr<ServerEngine> engine, string_view role)
    {
        RunLocked(engine, [&]() { engine->ReleaseRole(role); });
    }
}

// The global record of an older database has no name, and a role that has no values there finds nothing in it
TEST_CASE("RoleWithoutValuesIsClaimedInAnOlderDatabase")
{
    AnyData::Document world_doc {};
    world_doc.Assign("SynchronizedTime", int64_t {1000});

    map<string, OwnershipResult> answers {};
    TestNetwork network {MakeValuesResources};
    network.PutRecord("Game", ident_t {1}, world_doc);
    ClaimInInit(network, "Alpha", {"World"}, answers);

    auto alpha {network.Start("Alpha")};
    CHECK(answers == map<string, OwnershipResult> {{"World", OwnershipResult::Granted}});
    CHECK(ReadGameValue(alpha, "DayNumber") == 0);
}

// Every node has values of its own, and a role brings its values to whoever holds it. What a single server has stored before
// becomes the first values of the roles, once and for all
TEST_CASE("NodeValuesFollowTheirScope")
{
    map<string, OwnershipResult> answers {};
    TestNetwork network {MakeValuesResources};

    // A server that works alone has everything, whatever it has claimed
    auto single {network.Start("")};
    WriteGameValue(single, "DayNumber", 5);
    WriteGameValue(single, "SeasonStage", 3);
    WriteGameValue(single, "AuctionPrice", 11);
    WriteGameValue(single, "VisitCount", 7);
    network.Stop("");
    AnyData::Document world_doc {network.GetRecord("Game", ident_t {1})};
    CHECK(world_doc["DayNumber"].AsInt64() == 5);
    CHECK(world_doc["VisitCount"].AsInt64() == 7);

    ClaimInInit(network, "Alpha", {"World"}, answers);
    ClaimInInit(network, "Beta", {"World", "Auction"}, answers);
    auto alpha {network.Start("Alpha")};
    CHECK(answers == map<string, OwnershipResult> {{"World", OwnershipResult::Granted}});
    auto beta {network.Start("Beta")};
    CHECK(answers == map<string, OwnershipResult> {{"World", OwnershipResult::OtherNode}, {"Auction", OwnershipResult::Granted}});

    CHECK(ReadGameValue(alpha, "DayNumber") == 5);
    CHECK(ReadGameValue(alpha, "SeasonStage") == 3);
    CHECK(IsGameValueClosed(alpha, "AuctionPrice"));
    CHECK(ReadGameValue(beta, "AuctionPrice") == 11);
    CHECK(IsGameValueClosed(beta, "DayNumber"));
    CHECK(IsGameValueClosed(beta, "SeasonStage"));

    // A new node begins with nothing
    CHECK(ReadGameValue(alpha, "VisitCount") == 0);
    CHECK(ReadGameValue(beta, "VisitCount") == 0);

    WriteGameValue(alpha, "DayNumber", 6);
    WriteGameValue(alpha, "VisitCount", 1);
    WriteGameValue(beta, "AuctionPrice", 12);
    WriteGameValue(beta, "VisitCount", 2);
    CHECK(network.FindOwnershipFaults() == "");

    // Both come back with what they had, one after a clean stop and one after its death
    network.Stop("Alpha");
    network.Kill("Beta");
    alpha = network.Start("Alpha");
    beta = network.Start("Beta");
    CHECK(ReadGameValue(alpha, "DayNumber") == 6);
    CHECK(ReadGameValue(alpha, "SeasonStage") == 3);
    CHECK(ReadGameValue(alpha, "VisitCount") == 1);
    CHECK(ReadGameValue(beta, "AuctionPrice") == 12);
    CHECK(ReadGameValue(beta, "VisitCount") == 2);

    // The roles change their places and take their values with them, the nodes keep their own
    network.Stop("Alpha");
    network.Stop("Beta");
    ClaimInInit(network, "Alpha", {"Auction"}, answers);
    ClaimInInit(network, "Beta", {"World"}, answers);
    alpha = network.Start("Alpha");
    beta = network.Start("Beta");
    CHECK(ReadGameValue(alpha, "AuctionPrice") == 12);
    CHECK(IsGameValueClosed(alpha, "DayNumber"));
    CHECK(ReadGameValue(alpha, "VisitCount") == 1);
    CHECK(ReadGameValue(beta, "DayNumber") == 6);
    CHECK(ReadGameValue(beta, "SeasonStage") == 3);
    CHECK(IsGameValueClosed(beta, "AuctionPrice"));
    CHECK(ReadGameValue(beta, "VisitCount") == 2);
    CHECK(network.FindOwnershipFaults() == "");

    // Nobody writes into the record of the single server any more
    network.Stop("Alpha");
    network.Stop("Beta");
    CHECK(network.GetRecord("Game", ident_t {1}) == world_doc);
    CHECK(network.IsNobodyLeft());
}

// Values that can't be read are not half read: the role goes back, everybody may ask for it again, and nothing has changed
TEST_CASE("DamagedValuesOfARoleRefuseTheClaim")
{
    bool is_repaired {GENERATE(false, true)};
    CAPTURE(is_repaired);

    AnyData::Document damaged_doc {};
    damaged_doc.Assign("DayNumber", int64_t {9});
    damaged_doc.Assign("SeasonStage", AnyData::Array {});
    AnyData::Document whole_doc {};
    whole_doc.Assign("DayNumber", int64_t {9});
    whole_doc.Assign("SeasonStage", int64_t {4});

    vector<OwnershipResult> answers {};
    vector<bool> held {};
    vector<int32_t> values {};

    TestNetwork network {MakeValuesResources};
    network.PutRecord("NetworkRoleValues", string {"World"}, damaged_doc);
    network.SetPreparer("Alpha", [&](ptr<ServerEngine> engine) {
        Subscribe(engine->OnInit, [&, engine](FuncCallData&) mutable {
            answers.emplace_back(engine->ClaimRole("World"));
            held.emplace_back(engine->HasRole("World"));
            values.emplace_back(GetClosedGameValue(engine, "DayNumber"));

            if (is_repaired) {
                network.EraseRecord("NetworkRoleValues", string {"World"});
                network.PutRecord("NetworkRoleValues", string {"World"}, whole_doc);
                answers.emplace_back(engine->ClaimRole("World"));
                held.emplace_back(engine->HasRole("World"));
                values.emplace_back(GetClosedGameValue(engine, "DayNumber"));
            }

            return Entity::EventResult::ContinueChain;
        });
    });

    auto alpha {network.Start("Alpha")};

    if (is_repaired) {
        CHECK(answers == vector<OwnershipResult> {OwnershipResult::Unavailable, OwnershipResult::Granted});
        CHECK(held == vector<bool> {false, true});
        CHECK(values == vector<int32_t> {0, 9});
        CHECK(ReadGameValue(alpha, "SeasonStage") == 4);
        CHECK(network.FindOwnershipFaults() == "");
        CHECK(network.GetOwners() == map<string, string> {{"World", "Alpha"}});
    }
    else {
        CHECK(answers == vector<OwnershipResult> {OwnershipResult::Unavailable});
        CHECK(held == vector<bool> {false});
        CHECK(values == vector<int32_t> {0});
        CHECK(IsGameValueClosed(alpha, "DayNumber"));
        CHECK(IsGameValueClosed(alpha, "SeasonStage"));
        CHECK(network.FindOwnershipFaults() == "");
        CHECK(network.GetOwners().empty());
        CHECK(network.GetRecord("NetworkRoleValues", string {"World"}) == damaged_doc);
    }
}

// Every node writes the changes of its values into the same history
TEST_CASE("HistoryNamesTheNodeOfAGameValue")
{
    map<string, OwnershipResult> answers {};
    TestNetwork network {MakeValuesResources};
    auto single {network.Start("")};
    WriteGameValue(single, "VisitCount", 1);
    network.Stop("");

    ClaimInInit(network, "Alpha", {"World"}, answers);
    auto alpha {network.Start("Alpha")};
    auto beta {network.Start("Beta")};
    WriteGameValue(alpha, "VisitCount", 2);
    WriteGameValue(beta, "VisitCount", 3);
    WriteGameValue(alpha, "DayNumber", 4);
    network.Stop("Alpha");
    network.Stop("Beta");

    map<int64_t, string> records {};

    for (ident_t id : network.GetIds("History")) {
        AnyData::Document doc {network.GetRecord("History", id)};
        string node {doc.Contains("Node") ? string {doc["Node"].AsString()} : string {"-"}};
        records.emplace(doc["Value"].AsInt64(), strex("{} {}", doc["Property"].AsString(), node).str());
    }

    CHECK(records == map<int64_t, string> {{1, "VisitCount -"}, {2, "VisitCount Alpha"}, {3, "VisitCount Beta"}, {4, "DayNumber Alpha"}});
}

// Parts of the world have deadlines from the clocks of all nodes, so nobody starts behind any of them
TEST_CASE("NodeStartsBehindNoClock")
{
    constexpr int64_t EARLY_TIME_MS {3000000};
    constexpr int64_t LATE_TIME_MS {900000000};
    string_view late_clock {GENERATE("Single", "Alpha", "Beta")};
    CAPTURE(late_clock);

    auto make_doc {[late_clock](string_view clock) {
        AnyData::Document doc {};
        doc.Assign("SynchronizedTime", clock == late_clock ? LATE_TIME_MS : EARLY_TIME_MS);
        return doc;
    }};

    int64_t time_of_scripts {};
    TestNetwork network {};
    network.PutRecord("Game", ident_t {1}, make_doc("Single"));
    network.PutRecord("NetworkNodeValues", string {"Alpha"}, make_doc("Alpha"));
    network.PutRecord("NetworkNodeValues", string {"Beta"}, make_doc("Beta"));
    network.SetPreparer("Alpha", [&time_of_scripts](ptr<ServerEngine> engine) {
        Subscribe(engine->OnInit, [&time_of_scripts, engine](FuncCallData&) mutable {
            time_of_scripts = engine->GameTime.GetSynchronizedTime().milliseconds();
            return Entity::EventResult::ContinueChain;
        });
    });

    network.Start("Alpha");
    CHECK(time_of_scripts >= LATE_TIME_MS);
    CHECK(time_of_scripts < LATE_TIME_MS * 2);

    // It stays there, and a node that nobody has seen before does the same
    network.Stop("Alpha");
    CHECK(network.GetRecord("NetworkNodeValues", string {"Alpha"})["SynchronizedTime"].AsInt64() >= LATE_TIME_MS);
    CHECK(network.GetRecord("Game", ident_t {1}) == make_doc("Single"));
    auto gamma {network.Start("Gamma")};
    CHECK(RunLocked(gamma, [&]() { return gamma->GameTime.GetSynchronizedTime().milliseconds(); }) >= LATE_TIME_MS);
}

// The database of an older server has no counters. Only the record of the world tells which ids it has given
TEST_CASE("NetworkGivesNoIdOfAnOlderDatabaseAgain")
{
    constexpr int64_t LAST_ENTITY_ID {10000500000};
    constexpr int64_t LAST_HISTORY_ID {700000};

    AnyData::Document world_doc {};
    world_doc.Assign("SynchronizedTime", int64_t {1000});
    world_doc.Assign("LastEntityId", LAST_ENTITY_ID);
    world_doc.Assign("HistoryRecordsId", LAST_HISTORY_ID);

    TestNetwork network {};
    network.PutRecord("Game", ident_t {1}, world_doc);
    BakerTests::OverrideSetting(network.GetSettings("Alpha")->Server.EntityIdReserveBatch, int64_t {8});
    BakerTests::OverrideSetting(network.GetSettings("Beta")->Server.EntityIdReserveBatch, int64_t {3});

    set<ident_t> entity_ids {};
    set<ident_t> history_ids {};
    size_t taken_ids {};

    // The ids at hand are of no use to a process that has died
    for (int32_t round {0}; round < 4; round++) {
        CAPTURE(round);
        auto alpha {network.Start("Alpha")};
        auto beta {network.Start("Beta")};

        for (int32_t i {0}; i < 20; i++) {
            for (ptr<ServerEngine> engine : {alpha, beta}) {
                RunLocked(engine, [&]() {
                    entity_ids.emplace(engine->EntityIds.TakeId());
                    history_ids.emplace(engine->HistoryIds.TakeId());
                });
                taken_ids++;
            }
        }

        if (round % 2 == 0) {
            network.Stop("Alpha");
            network.Kill("Beta");
        }
        else {
            network.Kill("Alpha");
            network.Stop("Beta");
        }
    }

    CHECK(entity_ids.size() == taken_ids);
    CHECK(history_ids.size() == taken_ids);
    CHECK(entity_ids.begin()->underlying_value() > LAST_ENTITY_ID);
    CHECK(history_ids.begin()->underlying_value() > LAST_HISTORY_ID);
}

// Entities that `Game` holds go with the record that lists them, and nobody else has them in memory
TEST_CASE("EntitiesOfGameFollowTheirScope")
{
    map<string, OwnershipResult> answers {};
    TestNetwork network {MakeValuesResources};
    auto single {network.Start("")};
    set<ident_t> world_routes {CreateRoute(single, "WorldRoutes"), CreateRoute(single, "WorldRoutes")};
    CreateRoute(single, "OwnRoutes");
    network.Stop("");

    ClaimInInit(network, "Alpha", {"World"}, answers);
    LogRecorder log {};
    auto alpha {network.Start("Alpha")};
    CHECK(GetRoutes(alpha, "WorldRoutes") == world_routes);

    // Every node would load them otherwise, so an operator hears about them
    CHECK(GetRoutes(alpha, "OwnRoutes").empty());
    CHECK(log.Contains("Game holder entry OwnRoutes has 1 stored entities that no node loads, its scope is Node"));
    CHECK_FALSE(log.Contains("Game holder entry WorldRoutes"));

    auto beta {network.Start("Beta")};
    CHECK(GetRoutes(beta, "WorldRoutes").empty());
    CHECK_THROWS_WITH(CreateRoute(beta, "WorldRoutes"), Catch::Matchers::ContainsSubstring("Shared value is available only on the node that holds its role"));

    world_routes.emplace(CreateRoute(alpha, "WorldRoutes"));
    ident_t alpha_route {CreateRoute(alpha, "OwnRoutes")};
    ident_t beta_route {CreateRoute(beta, "OwnRoutes")};
    CHECK(network.FindOwnershipFaults() == "");

    network.Stop("Alpha");
    network.Kill("Beta");
    ClaimInInit(network, "Alpha", {}, answers);
    ClaimInInit(network, "Beta", {"World"}, answers);
    alpha = network.Start("Alpha");
    beta = network.Start("Beta");
    CHECK(GetRoutes(alpha, "WorldRoutes").empty());
    CHECK(GetRoutes(alpha, "OwnRoutes") == set<ident_t> {alpha_route});
    CHECK(GetRoutes(beta, "WorldRoutes") == world_routes);
    CHECK(GetRoutes(beta, "OwnRoutes") == set<ident_t> {beta_route});
    CHECK(network.FindOwnershipFaults() == "");
}

// The values and the entities of a role come with the world, so it is claimed before the world and kept to the end. A server
// that works alone has the same rules, otherwise a project would find its mistake in the network
TEST_CASE("RolesWithValuesAreClaimedInOnInit")
{
    string name {GENERATE("", "Alpha")};
    CAPTURE(name);

    vector<OwnershipResult> answers {};
    vector<string> refusals {};
    TestNetwork network {MakeValuesResources};
    auto claim_late {[&](ptr<ServerEngine> engine) {
        try {
            answers.emplace_back(engine->ClaimRole("Auction"));
        }
        catch (const std::exception& ex) {
            refusals.emplace_back(ex.what());
        }
    }};

    network.SetPreparer(name, [&](ptr<ServerEngine> engine) {
        Subscribe(engine->OnInit, [&, engine](FuncCallData&) mutable {
            answers.emplace_back(engine->ClaimRole("World"));
            answers.emplace_back(engine->ClaimRole("World"));
            return Entity::EventResult::ContinueChain;
        });
        Subscribe(engine->OnGenerateWorld, [&, engine](FuncCallData&) mutable {
            claim_late(engine);
            return Entity::EventResult::ContinueChain;
        });
        Subscribe(engine->OnStart, [&, engine](FuncCallData&) mutable {
            claim_late(engine);
            return Entity::EventResult::ContinueChain;
        });
    });

    auto engine {network.Start(name)};
    CHECK(answers == vector<OwnershipResult> {OwnershipResult::Granted, OwnershipResult::Granted});
    REQUIRE(refusals.size() == 2);
    CHECK(refusals.front().contains("Role with shared values is claimed only before OnInit ends\n- Auction"));
    CHECK(refusals.back() == refusals.front());

    CHECK_THROWS_WITH(ClaimRole(engine, "Auction"), Catch::Matchers::ContainsSubstring("Role with shared values is claimed only before OnInit ends\n- Auction"));
    CHECK_FALSE(engine->HasRole("Auction"));
    CHECK(ClaimRole(engine, "World") == OwnershipResult::Granted);
    CHECK_THROWS_WITH(ReleaseRole(engine, "World"), Catch::Matchers::ContainsSubstring("Role with shared values is kept until the server stops\n- World"));
    CHECK(engine->HasRole("World"));

    // Any other role comes and goes
    CHECK(ClaimRole(engine, "Trader") == OwnershipResult::Granted);
    ReleaseRole(engine, "Trader");
    CHECK_FALSE(engine->HasRole("Trader"));
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetOwners() == (name.empty() ? map<string, string> {} : map<string, string> {{"World", name}}));
}

// Names of the engine and names that no database takes are mistakes of a script, and nobody asks the network about them
TEST_CASE("RoleNamesAreChecked")
{
    string name {GENERATE("", "Alpha")};
    CAPTURE(name);

    TestNetwork network {};
    auto engine {network.Start(name)};

    for (const string& role : {string {}, string {"_WorldGeneration"}, string {"_"}, string {"Node"}, string(129, 'r'), string {"Tr\xFF"}}) {
        CAPTURE(role);
        CHECK_THROWS_WITH(ClaimRole(engine, role), Catch::Matchers::ContainsSubstring("Role name arg is invalid"));
        CHECK_THROWS_WITH(ReleaseRole(engine, role), Catch::Matchers::ContainsSubstring("Role name arg is invalid"));
    }

    for (const string& role : {string {"Location/Harbor 1"}, string {"node"}, string(128, 'r'), string {"\xD0\xA0\xD1\x8B\xD0\xBD\xD0\xBE\xD0\xBA"}}) {
        CAPTURE(role);
        CHECK_THROWS_WITH(ReleaseRole(engine, role), Catch::Matchers::ContainsSubstring("Role is not held by this node"));
        CHECK(ClaimRole(engine, role) == OwnershipResult::Granted);
        CHECK(engine->HasRole(role));
        ReleaseRole(engine, role);
        CHECK_FALSE(engine->HasRole(role));
    }

    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetOwners().empty());
}

// Scripts hear about the roles of a start when everything is there, in the order of the claims, and never about a role that
// they have given back before. A clean stop tells them nothing
TEST_CASE("RolesOfTheStartAreAnnouncedAfterIt")
{
    string name {GENERATE("", "Alpha")};
    CAPTURE(name);

    vector<string> events {};
    vector<string> refusals {};
    auto claim_in_event {OwnershipResult::None};
    TestNetwork network {};
    network.SetPreparer(name, [&](ptr<ServerEngine> engine) {
        Subscribe(engine->OnInit, [&, engine](FuncCallData&) mutable {
            (void)engine->ClaimRole("First");
            (void)engine->ClaimRole("Second");
            (void)engine->ClaimRole("First");
            return Entity::EventResult::ContinueChain;
        });
        Subscribe(engine->OnGenerateWorld, [&, engine](FuncCallData&) mutable {
            (void)engine->ClaimRole("Third");
            events.emplace_back("generate");
            return Entity::EventResult::ContinueChain;
        });
        Subscribe(engine->OnStart, [&, engine](FuncCallData&) mutable {
            engine->ReleaseRole("Second");
            (void)engine->ClaimRole("Fourth");
            events.emplace_back("start");
            return Entity::EventResult::ContinueChain;
        });
        Subscribe(engine->OnRoleClaim, [&, engine](FuncCallData& call) mutable {
            const auto& role {GetEventValue<string>(call, 0)};
            events.emplace_back(strex("claim {}{}", role, engine->HasRole(role) ? "" : " that is not held").str());

            // A role that is still to be announced goes silently, a new one takes its place at the end
            if (role == "First") {
                engine->ReleaseRole("Third");
                (void)engine->ClaimRole("Fifth");
                claim_in_event = engine->ClaimRole("First");

                try {
                    engine->ReleaseRole("First");
                }
                catch (const std::exception& ex) {
                    refusals.emplace_back(ex.what());
                }
            }

            return Entity::EventResult::ContinueChain;
        });
        Subscribe(engine->OnRoleRelease, [&, engine](FuncCallData& call) mutable {
            const auto& role {GetEventValue<string>(call, 0)};
            events.emplace_back(strex("release {}{}", role, engine->HasRole(role) ? "" : " that is not held").str());
            return Entity::EventResult::ContinueChain;
        });
    });

    auto engine {network.Start(name)};
    CHECK(events == vector<string> {"generate", "start", "claim First", "claim Fourth", "claim Fifth"});
    REQUIRE(refusals.size() == 1);
    CHECK(refusals.front().contains("Role is being claimed or released by another job\n- First"));
    CHECK(claim_in_event == OwnershipResult::Granted);

    // From now on every event comes before the end of its call
    events.clear();
    CHECK(ClaimRole(engine, "Second") == OwnershipResult::Granted);
    CHECK(ClaimRole(engine, "Second") == OwnershipResult::Granted);
    ReleaseRole(engine, "First");
    CHECK(events == vector<string> {"claim Second", "release First"});
    CHECK(network.FindOwnershipFaults() == "");

    network.Stop(name);
    CHECK(events == vector<string> {"claim Second", "release First"});
    CHECK(network.IsNobodyLeft());
}

// Several jobs claim and give back one role at once. Scripts see its two events in turns, and the role is held in both
TEST_CASE("RoleEventsTakeTurns")
{
    constexpr int32_t JOBS {4};
    constexpr int32_t ROUNDS {200};
    string name {GENERATE("", "Alpha")};
    CAPTURE(name);

    mutex events_locker {};
    string events {};
    std::atomic_int32_t faults {};
    TestNetwork network {};
    auto engine {network.Start(name)};
    auto note_event {[&](string_view event) {
        return [&, event, engine](FuncCallData&) mutable {
            faults += engine->HasRole("Trader") ? 0 : 1;
            scoped_lock locker {events_locker};

            events += event;
            return Entity::EventResult::ContinueChain;
        };
    }};
    Subscribe(engine->OnRoleClaim, note_event("+"));
    Subscribe(engine->OnRoleRelease, note_event("-"));

    vector<std::future<int32_t>> jobs {};

    for (int32_t job {0}; job < JOBS; job++) {
        jobs.emplace_back(std::async(std::launch::async, [&, engine]() mutable {
            int32_t releases {};

            for (int32_t round {0}; round < ROUNDS; round++) {
                (void)engine->RunScriptContext([&]() {
                    if (auto result {engine->ClaimRole("Trader")}; result != OwnershipResult::Granted && result != OwnershipResult::Busy) {
                        ++faults;
                    }

                    try {
                        engine->ReleaseRole("Trader");
                        releases++;
                    }
                    catch (const GenericException&) {
                        // Another job is at it, or it has just given the role back
                    }
                });
            }

            return releases;
        }));
    }

    int32_t releases {};

    for (auto& job : jobs) {
        releases += job.get();
    }

    if (engine->HasRole("Trader")) {
        ReleaseRole(engine, "Trader");
        releases++;
    }

    scoped_lock locker {events_locker};

    CHECK(faults == 0);
    CHECK(releases > 0);
    REQUIRE(events.size() == numeric_cast<size_t>(releases) * 2);

    for (size_t i {0}; i < events.size(); i++) {
        CAPTURE(i);
        REQUIRE(events[i] == (i % 2 == 0 ? '+' : '-'));
    }

    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetOwners().empty());
}

// Jobs of three nodes want the same role all the time. It never belongs to two of them, and nobody has to wait for ever
TEST_CASE("OnlyOneNodeHoldsARole")
{
    constexpr int32_t ROUNDS {60};
    vector<string> names {"Alpha", "Beta", "Gamma"};
    std::atomic_int32_t holders {};
    std::atomic_int32_t faults {};
    TestNetwork network {};

    for (const string& name : names) {
        network.Start(name);
    }

    vector<std::future<void>> jobs {};

    for (const string& name : names) {
        jobs.emplace_back(std::async(std::launch::async, [&, engine = network.GetEngine(name)]() mutable {
            for (int32_t round {0}; round < ROUNDS; round++) {
                auto result {OwnershipResult::None};
                bool is_granted {WaitUntil([&]() {
                    (void)engine->RunScriptContext([&]() { result = engine->ClaimRole("Trader"); });
                    faults += result == OwnershipResult::Granted || result == OwnershipResult::OtherNode ? 0 : 1;
                    return result == OwnershipResult::Granted;
                })};

                if (!is_granted) {
                    ++faults;
                    return;
                }

                faults += holders.fetch_add(1) == 0 ? 0 : 1;
                std::this_thread::yield();
                holders.fetch_sub(1);
                (void)engine->RunScriptContext([&]() { engine->ReleaseRole("Trader"); });
            }
        }));
    }

    for (auto& job : jobs) {
        job.get();
    }

    CHECK(faults == 0);
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetOwners().empty());
}

// A role stays with a dead node until its next start, and it goes to another node only when it is given back
TEST_CASE("RolesGoFromNodeToNode")
{
    map<string, OwnershipResult> answers {};
    TestNetwork network {};
    ClaimInInit(network, "Alpha", {"Trader", "Guard"}, answers);
    auto alpha {network.Start("Alpha")};
    auto beta {network.Start("Beta")};
    CHECK(ClaimRole(beta, "Trader") == OwnershipResult::OtherNode);
    CHECK(beta->Node.GetOwner(DataBaseKey {string {"Trader"}}) == "Alpha");
    CHECK(alpha->Node.GetOwner(DataBaseKey {string {"Trader"}}) == "Alpha");
    CHECK(beta->Node.GetOwner(DataBaseKey {string {"Nobody"}}).empty());

    ReleaseRole(alpha, "Trader");
    REQUIRE(WaitForRest(alpha));
    CHECK(ClaimRole(beta, "Trader") == OwnershipResult::Granted);
    CHECK(ClaimRole(alpha, "Trader") == OwnershipResult::OtherNode);
    CHECK(network.FindOwnershipFaults() == "");

    network.Kill("Alpha");
    CHECK(ClaimRole(beta, "Guard") == OwnershipResult::OtherNode);

    // It wants only one of them now
    ClaimInInit(network, "Alpha", {"Trader"}, answers);
    alpha = network.Start("Alpha");
    CHECK(answers.at("Trader") == OwnershipResult::OtherNode);
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(ClaimRole(beta, "Guard") == OwnershipResult::Granted);
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetOwners() == map<string, string> {{"Guard", "Beta"}, {"Trader", "Beta"}});

    network.Stop("Beta");
    CHECK(network.GetOwners().empty());
    CHECK(ClaimRole(alpha, "Guard") == OwnershipResult::Granted);
    network.Stop("Alpha");
    CHECK(network.IsNobodyLeft());
}

FO_END_NAMESPACE
