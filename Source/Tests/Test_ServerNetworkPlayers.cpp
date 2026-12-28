// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Test_ServerNetworkHelpers.h"

FO_BEGIN_NAMESPACE

using namespace ServerNetworkTests;

namespace
{
    constexpr string_view LOGGED_IN {};
    constexpr string_view NO_PLAYER {"Player data not found"};
    constexpr string_view OTHER_NODE {"Player is owned by another node"};
    constexpr string_view NO_STORAGE {"Player data base loading error"};

    // With a character on the map of a stored location. Returns the ids of the player and of his critter
    auto CreatePlayerWithCritter(ptr<ServerEngine> engine, ident_t map_id) -> pair<ident_t, ident_t>
    {
        ident_t player_id {CreateLoggedPlayer(engine)};
        ident_t cr_id {RunCovered(engine, [&]() {
            auto cr {engine->CreateCritter(engine->Hashes.to_hashed_string("UnitTestRat"), true)};
            engine->EntityMngr.MakePersistent(cr, true, true);
            SendCritter(engine, cr->GetId(), map_id);
            engine->SwitchPlayerCritter(FindPlayer(engine, player_id), cr);
            return cr->GetId();
        })};

        return {player_id, cr_id};
    }

    auto CreateStoredMap(ptr<ServerEngine> engine) -> ident_t
    {
        return RunLocked(engine, [&]() { return FindLocation(engine, CreateStoredLocation(engine))->GetMaps().front()->GetId(); });
    }

    // The way of a script that has the player and wants his critter
    auto TakeCritterOfPlayer(ptr<ServerEngine> engine, ident_t player_id, ident_t cr_id) -> OwnershipResult
    {
        auto answer {RunLocked(engine, [&]() {
            auto result {OwnershipResult::None};
            (void)engine->TryLoadCritter(cr_id, true, result);
            return result;
        })};

        if (answer == OwnershipResult::Granted) {
            RunCovered(engine, [&]() { engine->SwitchPlayerCritter(FindPlayer(engine, player_id), FindCritter(engine, cr_id)); });
        }

        return answer;
    }

    auto GetLastCritterId(ptr<ServerEngine> engine, ident_t player_id) -> ident_t
    {
        return RunCovered(engine, [&]() { return FindPlayer(engine, player_id)->GetLastControlledCritterId(); });
    }
}

// A player and his critter belong to the node where they are. Another node refuses him, but he keeps his connection there and
// gets in with it as soon as he has left the first one. His critter follows when its server lets it go
TEST_CASE("PlayerIsOnOneNodeAtATime")
{
    TestNetwork network {};
    auto first {network.Start("Alpha")};
    auto second {network.Start("Beta")};
    auto [player_id, cr_id] {CreatePlayerWithCritter(first, CreateStoredMap(first))};
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetPartOwner(player_id) == "Alpha");
    CHECK(network.GetPartOwner(cr_id) == "Alpha");

    // Whoever holds a player lets him go before the end of his server
    {
        auto guest {ConnectPlayer(second)};

        for (int32_t attempt {0}; attempt < 3; attempt++) {
            CHECK(TryLogin(second, guest, player_id) == OTHER_NODE);
            CHECK(IsConnected(second, guest));
            CHECK_FALSE(second->EntityMngr.GetPlayer(player_id));
        }

        CHECK_THROWS_WITH(RunCovered(second, [&, id = player_id]() { (void)second->LoginPlayerToExistentRecord(guest, id); }, guest), Catch::Matchers::ContainsSubstring("Alpha"));

        // On his own node he only gets another connection
        refcount_ptr<Player> player {FindPlayer(first, player_id)};
        CHECK(TryLogin(first, ConnectPlayer(first), player_id) == LOGGED_IN);
        CHECK(FindPlayer(first, player_id) == player);
        CHECK(network.FindOwnershipFaults() == "");

        LogoutPlayer(first, player_id);
        CHECK(network.FindOwnershipFaults() == "");
        CHECK(network.GetPartOwner(player_id).empty());
        CHECK(network.GetPartOwner(cr_id) == "Alpha");

        CHECK(TryLogin(second, guest, player_id) == LOGGED_IN);
    }

    CHECK(GetLastCritterId(second, player_id) == cr_id);
    CHECK(TakeCritterOfPlayer(second, player_id, cr_id) == OwnershipResult::OtherNode);
    CHECK(network.FindOwnershipFaults() == "");

    UnloadCritter(first, cr_id);
    REQUIRE(WaitForRest(first));
    CHECK(TakeCritterOfPlayer(second, player_id, cr_id) == OwnershipResult::Granted);
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetPartOwner(player_id) == "Beta");
    CHECK(network.GetPartOwner(cr_id) == "Beta");

    {
        auto returned_guest {ConnectPlayer(first)};
        CHECK(TryLogin(first, returned_guest, player_id) == OTHER_NODE);

        // The end of the server is a way out too
        network.Stop("Beta");
        CHECK(network.FindOwnershipFaults() == "");
        CHECK(TryLogin(first, returned_guest, player_id) == LOGGED_IN);
    }

    CHECK(TakeCritterOfPlayer(first, player_id, cr_id) == OwnershipResult::Granted);
    CHECK(network.FindOwnershipFaults() == "");

    network.Stop("Alpha");
    CHECK(network.IsNobodyLeft());
}

// The other node tries to log the player in before every change that a new record, a login and a logout make. It gets him when
// nothing of him is left on the first node, and there is no moment at which a record without an owner can be found
TEST_CASE("PlayerOnHisWayIsOnOneNodeOnly")
{
    TestNetwork network {};
    BakerTests::OverrideSetting(network.GetSettings("Alpha")->DataBase.CommitBatchSize, int32_t {1});
    auto first {network.Start("Alpha")};
    auto second {network.Start("Beta")};
    auto guest {ConnectPlayer(second)};
    std::atomic<ident_t> player_id {};

    // Without a player on the way Beta asks for an id that nobody has
    auto ask {[&]() { return TryLogin(second, guest, player_id.load() ? player_id.load() : ident_t {1}); }};
    auto new_player_step {[&]() {
        RunLocked(first, [&]() {
            Subscribe(first->OnPlayerLogin, [&player_id](FuncCallData& call) {
                player_id = GetEventEntity<Player>(call, 0)->GetId();
                return Entity::EventResult::ContinueChain;
            });
            (void)ServerEngineTests::CreateLoggedPlayer(first, "Player");
        });
    }};
    CHECK(AskDuringStep<string>(network, "Alpha", new_player_step, ask) == vector<string> {string {NO_PLAYER}, string {OTHER_NODE}});
    CHECK(IsConnected(second, guest));
    CHECK(network.FindOwnershipFaults() == "");

    // The last answer comes when he is out, and it is a login on the second node
    auto logout_step {[&]() {
        RunCovered(first, [&]() { FindPlayer(first, player_id)->SetLastControlledCritterId(ident_t {77}); });
        LogoutPlayer(first, player_id);
    }};
    CHECK(AskDuringStep<string>(network, "Alpha", logout_step, ask) == vector<string> {string {OTHER_NODE}, string {LOGGED_IN}});
    CHECK(GetLastCritterId(second, player_id) == ident_t {77});
    CHECK(network.FindOwnershipFaults() == "");

    LogoutPlayer(second, player_id);
    REQUIRE(WaitForRest(second));
    guest = ConnectPlayer(second);
    auto login_step {[&]() { FO_VERIFY_AND_THROW(TryLogin(first, ConnectPlayer(first), player_id).empty(), "Test player is refused"); }};
    auto held_ask {[&]() { return first->EntityMngr.GetPlayer(player_id) ? ask() : string {OTHER_NODE}; }};
    CHECK(AskDuringStep<string>(network, "Alpha", login_step, held_ask) == vector<string> {string {OTHER_NODE}});
    CHECK(network.FindOwnershipFaults() == "");
}

// A login that comes to nothing leaves the records and the claims as they were. When the player himself is not the reason, he
// keeps his connection and may try again with it
TEST_CASE("RefusedLoginLeavesNothingBehind")
{
    string name {GENERATE("", "Alpha")};
    CAPTURE(name);

    auto login_answer {Entity::EventResult::ContinueChain};
    bool login_throws {};
    int32_t logins {};

    TestNetwork network {};
    ident_t player_id {CreateLoggedPlayer(network.Start(name))};
    network.Stop(name);

    network.SetPreparer(name, [&](ptr<ServerEngine> engine) {
        Subscribe(engine->OnPlayerLogin, [&](FuncCallData&) {
            logins++;

            if (login_throws) {
                throw GenericException("Login handler of the test has failed");
            }

            return login_answer;
        });
    });
    auto engine {network.Start(name)};
    REQUIRE(WaitForRest(engine));
    map<string, string> records {network.GetWorldRecords()};
    auto check_nothing_left {[&]() {
        CHECK(engine->EntityMngr.GetPlayersCount() == 0);
        CHECK(network.FindOwnershipFaults() == "");
        CHECK(network.GetWorldRecords() == records);
        CHECK(network.GetPartOwner(player_id).empty());
    }};
    auto check_refusal {[&](ptr<Player> guest, ident_t id, string_view reason, bool is_connected) {
        CAPTURE(reason);
        CHECK(TryLogin(engine, guest, id) == reason);
        CHECK(IsConnected(engine, guest) == is_connected);
        check_nothing_left();
    }};

    // A server that works alone has always closed the connection of somebody it does not know
    check_refusal(ConnectPlayer(engine), ident_t {1}, NO_PLAYER, !name.empty());

    // The same connection goes through everything that is not the fault of the player. Without a network nobody can refuse a claim
    auto guest {ConnectPlayer(engine)};

    if (!name.empty()) {
        check_refusal(guest, ident_t {1}, NO_PLAYER, true);

        // The earlier run has left its claim
        AnyData::Document broken_claim {};
        broken_claim.Assign("Node", int64_t {1});
        network.EraseRecord(PARTS_COLLECTION, player_id);
        network.PutRecord(PARTS_COLLECTION, player_id, broken_claim);
        CHECK(TryLogin(engine, guest, player_id) == NO_STORAGE);
        CHECK(IsConnected(engine, guest));
        network.EraseRecord(PARTS_COLLECTION, player_id);
        check_nothing_left();

        for (auto fate : {DataBaseMemory::WriteFate::Fail, DataBaseMemory::WriteFate::LoseAnswer}) {
            CAPTURE(static_cast<int32_t>(fate));
            network.SetWriteHook(name, [fate, is_lost = safe_alloc::make_shared<std::atomic_bool>()](const_span<DataBaseWrite> writes) mutable {
                bool is_claim {std::ranges::any_of(writes, [](const DataBaseWrite& write) { return write.CollectionName.as_str() == PARTS_COLLECTION; })};
                return is_claim && !is_lost->exchange(true) ? fate : DataBaseMemory::WriteFate::Apply;
            });
            CHECK(TryLogin(engine, guest, player_id) == NO_STORAGE);
            CHECK(IsConnected(engine, guest));
            network.SetWriteHook(name, {});
            REQUIRE(WaitUntil([&engine]() { return engine->DbStorage.InValidState() && WaitForRest(engine); }));
            check_nothing_left();
        }

        network.SetStorageAway(name, true);
        CHECK(TryLogin(engine, guest, player_id) == NO_STORAGE);
        CHECK(TryLogin(engine, guest, player_id) == NO_STORAGE);
        CHECK(IsConnected(engine, guest));
        network.SetStorageAway(name, false);
        REQUIRE(WaitUntil([&engine]() { return engine->DbStorage.InValidState() && WaitForRest(engine); }));
        check_nothing_left();
    }

    CHECK(logins == 0);

    // The scripts do not want him
    login_answer = Entity::EventResult::StopChain;
    check_refusal(ConnectPlayer(engine), player_id, "Existing player login rejected by OnPlayerLogin", false);
    login_throws = true;
    check_refusal(ConnectPlayer(engine), player_id, "Existing player login rejected by OnPlayerLogin", false);
    CHECK_THROWS_WITH(CreateLoggedPlayer(engine), Catch::Matchers::ContainsSubstring("New player login rejected by OnPlayerLogin"));
    check_nothing_left();
    login_throws = false;
    CHECK_THROWS_WITH(CreateLoggedPlayer(engine), Catch::Matchers::ContainsSubstring("New player login rejected by OnPlayerLogin"));
    check_nothing_left();
    CHECK(logins == 4);
    login_answer = Entity::EventResult::ContinueChain;

    // His record is broken
    hstring players {engine->Hashes.to_hashed_string("Players")};
    AnyData::Document good_doc {engine->DbStorage.Get(players, player_id)};
    auto write_record {[&](AnyData::Value value) {
        REQUIRE(engine->Node.ClaimPart(players, player_id).Status == NodeClaimStatus::Owned);
        engine->DbStorage.Update(players, player_id, "LastControlledCritterId", value);
        engine->Node.ReleasePart(player_id);
        REQUIRE(WaitForRest(engine));
        records = network.GetWorldRecords();
    }};
    write_record(string {"nobody"});
    check_refusal(ConnectPlayer(engine), player_id, "Invalid player data", false);
    write_record(good_doc["LastControlledCritterId"].Copy());

    // After all of it he gets in with his first connection
    CHECK(TryLogin(engine, guest, player_id) == LOGGED_IN);
    CHECK(logins == 5);
    CHECK(engine->EntityMngr.GetPlayersCount() == 1);
    CHECK(network.FindOwnershipFaults() == "");
}

// A session has its view and its critter before a login already, for example behind the window of the login
TEST_CASE("EndedSessionLeavesItsMapViewAndItsCritter")
{
    string end {GENERATE("NoId", "NoIdForTemporary", "NoRecord", "Reconnected", "ReconnectRefused", "Disconnected")};
    CAPTURE(end);

    TestNetwork network {};
    BakerTests::OverrideSetting(network.GetSettings("")->Server.EntityIdReserveBatch, int32_t {8});
    auto engine {network.Start("")};
    ident_t player_id {CreateLoggedPlayer(engine)};
    ident_t map_id {CreateStoredMap(engine)};
    auto guest {ConnectPlayer(engine)};

    ident_t cr_id {RunCovered(
        engine,
        [&]() {
            auto cr {engine->CreateCritter(engine->Hashes.to_hashed_string("UnitTestRat"), true)};
            engine->SwitchPlayerCritter(guest, cr);
            guest->SetViewMap(FindMap(engine, map_id), mpos {10, 10}, 3, nullptr);
            return cr->GetId();
        },
        guest)};

    if (end == "NoId" || end == "NoIdForTemporary") {
        // The ids at hand run out while the database gives no new ones
        network.SetStorageAway("", true);
        CHECK_THROWS(RunLocked(engine, [&]() {
            for (int32_t i {0}; i < 1000; i++) {
                (void)engine->EntityIds.TakeId();
            }
        }));
        CHECK_THROWS(RunCovered(engine, [&]() { end == "NoId" ? (void)engine->LoginPlayerToNewRecord(guest) : (void)engine->LoginPlayerToTempSession(guest); }, guest));
        network.SetStorageAway("", false);
        REQUIRE(WaitUntil([&]() { return engine->DbStorage.InValidState() && WaitForRest(engine); }));
    }
    else if (end == "NoRecord") {
        CHECK(TryLogin(engine, guest, ident_t {1}) == NO_PLAYER);
    }
    else if (end == "Reconnected") {
        CHECK(TryLogin(engine, guest, player_id) == LOGGED_IN);
    }
    else if (end == "ReconnectRefused") {
        Subscribe(engine->OnPlayerLogin, [](FuncCallData&) { return Entity::EventResult::StopChain; });
        CHECK(TryLogin(engine, guest, player_id) == "Player reconnect rejected by OnPlayerLogin");
    }
    else {
        RunCovered(engine, [&]() { guest->GetConnection()->HardDisconnect(DisconnectReason::ScriptRequest); }, guest);
    }

    REQUIRE(WaitUntil([&]() { return guest->IsDestroyed(); }));
    CHECK(RunCovered(engine, [&]() { return FindMap(engine, map_id)->GetSpectatorPlayers().empty(); }));
    CHECK(RunCovered(engine, [&]() { return !FindCritter(engine, cr_id)->GetPlayer(); }));
}

// Sessions that are not logged in have the same id, and one of them can end before the others
TEST_CASE("GuestKeepsHisMapViewWhenAnotherOneLeaves")
{
    TestNetwork network {};
    auto engine {network.Start("")};
    ident_t map_id {CreateStoredMap(engine)};
    auto guest {ConnectPlayer(engine)};
    auto other_guest {ConnectPlayer(engine)};

    RunCovered(engine, [&]() { guest->SetViewMap(FindMap(engine, map_id), mpos {10, 10}, 3, nullptr); }, guest);
    RunCovered(engine, [&]() { other_guest->SetViewMap(FindMap(engine, map_id), mpos {10, 10}, 3, nullptr); }, other_guest);
    RunCovered(engine, [&]() { guest->GetConnection()->HardDisconnect(DisconnectReason::ScriptRequest); }, guest);
    REQUIRE(WaitUntil([&]() { return guest->IsDestroyed(); }));

    CHECK(RunCovered(engine, [&]() { return FindMap(engine, map_id)->GetSpectatorPlayers().size(); }) == 1);
    CHECK_NOTHROW(RunCovered(engine, [&]() { other_guest->RefreshViewMapVisibility(FindMap(engine, map_id)); }, other_guest));
}

// Nothing changes before the switch is certain, and a critter on its way out of the game gets no player any more
TEST_CASE("PlayerKeepsHisCritterWhenTheOtherOneIsLeaving")
{
    TestNetwork network {};
    auto engine {network.Start("")};
    ident_t map_id {CreateStoredMap(engine)};
    ident_t player_id {};
    ident_t cr_id {};
    std::tie(player_id, cr_id) = CreatePlayerWithCritter(engine, map_id);
    ident_t other_id {RunCovered(engine, [&]() { return engine->CreateCritter(engine->Hashes.to_hashed_string("UnitTestRat"), true)->GetId(); })};
    int32_t refusals {0};

    Subscribe(engine->OnCritterUnload, [&](FuncCallData&) {
        CHECK_THROWS_WITH(engine->SwitchPlayerCritter(FindPlayer(engine, player_id), FindCritter(engine, other_id)), Catch::Matchers::ContainsSubstring("Critter is being unloaded or destroyed"));
        refusals++;
        return Entity::EventResult::ContinueChain;
    });
    RunCovered(engine, [&]() { engine->UnloadCritter(FindCritter(engine, other_id)); });

    CHECK(refusals == 1);
    CHECK_FALSE(engine->EntityMngr.GetCritter(other_id));
    CHECK(RunCovered(engine, [&]() { return FindPlayer(engine, player_id)->GetControlledCritter()->GetId(); }) == cr_id);
}

// However many nodes a player tries at the same moment, one of them has him afterwards, and the others tell him so
TEST_CASE("OnlyOneNodeGetsAPlayer")
{
    constexpr int32_t ROUNDS {20};
    vector<string> names {"Alpha", "Beta", "Gamma"};

    TestNetwork network {};

    for (const string& name : names) {
        network.Start(name);
    }

    ident_t player_id {CreateLoggedPlayer(network.GetEngine("Alpha"))};
    LogoutPlayer(network.GetEngine("Alpha"), player_id);
    REQUIRE(WaitForRest(network.GetEngine("Alpha")));

    map<string, refcount_ptr<Player>> guests {};

    for (const string& name : names) {
        guests.emplace(name, ConnectPlayer(network.GetEngine(name)));
    }

    for (int32_t round {0}; round < ROUNDS; round++) {
        CAPTURE(round);
        vector<function<string()>> logins {};

        for (const string& name : names) {
            logins.emplace_back([engine = network.GetEngine(name), guest = guests.at(name), player_id]() mutable { return TryLogin(engine, guest, player_id); });
        }

        vector<string> answers {RunAtOnce(std::move(logins))};
        vector<string> winners {};

        for (size_t i {0}; i < names.size(); i++) {
            if (answers[i].empty()) {
                winners.emplace_back(names[i]);
            }
            else {
                CHECK(answers[i] == OTHER_NODE);
                CHECK(IsConnected(network.GetEngine(names[i]), guests.at(names[i])));
            }
        }

        REQUIRE(winners.size() == 1);
        CHECK(network.GetPartOwner(player_id) == winners.front());
        CHECK(network.FindOwnershipFaults() == "");

        auto winner {network.GetEngine(winners.front())};
        LogoutPlayer(winner, player_id);
        REQUIRE(WaitForRest(winner));
        guests.at(winners.front()) = ConnectPlayer(winner);
    }
}

// Who leaves and comes back at once is let in without a request, while his last change is still on its way. Another node has to
// wait for this change
TEST_CASE("PlayerComesBackBeforeHisChangesAreStored")
{
    TestNetwork network {};
    auto first {network.Start("Alpha")};
    auto second {network.Start("Beta")};
    ident_t player_id {CreateLoggedPlayer(first)};
    auto guest {ConnectPlayer(second)};
    REQUIRE(WaitForRest(first));
    network.SetStorageHeld("Alpha", true);

    for (int32_t value : {21, 22}) {
        RunCovered(first, [&]() { FindPlayer(first, player_id)->SetLastControlledCritterId(ident_t {value}); });
        LogoutPlayer(first, player_id);
        CHECK(TryLogin(second, guest, player_id) == OTHER_NODE);
        CHECK(TryLogin(first, ConnectPlayer(first), player_id) == LOGGED_IN);
        CHECK(GetLastCritterId(first, player_id) == ident_t {value});
        CHECK(TryLogin(second, guest, player_id) == OTHER_NODE);
    }

    RunCovered(first, [&]() { FindPlayer(first, player_id)->SetLastControlledCritterId(ident_t {23}); });
    LogoutPlayer(first, player_id);
    CHECK(TryLogin(second, guest, player_id) == OTHER_NODE);
    network.SetStorageHeld("Alpha", false);
    REQUIRE(WaitForRest(first));
    CHECK(TryLogin(second, guest, player_id) == LOGGED_IN);
    CHECK(GetLastCritterId(second, player_id) == ident_t {23});
    CHECK(network.FindOwnershipFaults() == "");
}

// A node that has died still has its players, because nobody knows what they have done last. They are free as soon as the node
// is back, also when it has died in the middle of a first login
TEST_CASE("PlayerOfADeadNodeWaitsForItsNextStart")
{
    // The claim of a new player, then his record
    constexpr int32_t NEW_PLAYER_CHANGES {2};

    TestNetwork network {};
    BakerTests::OverrideSetting(network.GetSettings("Alpha")->DataBase.CommitBatchSize, int32_t {1});
    auto second {network.Start("Beta")};
    auto guest {ConnectPlayer(second)};

    for (int32_t stored_changes {0}; stored_changes <= NEW_PLAYER_CHANGES; stored_changes++) {
        CAPTURE(stored_changes);
        auto first {network.Start("Alpha")};
        REQUIRE(WaitForRest(first));

        auto player_changes {safe_alloc::make_shared<std::atomic_int32_t>()};
        network.SetWriteHook("Alpha", [&network, stored_changes, player_changes](const_span<DataBaseWrite> writes) mutable {
            bool is_player_change {std::ranges::any_of(writes, [](const DataBaseWrite& write) { return write.CollectionName.as_str() == PARTS_COLLECTION || write.CollectionName.as_str() == "Players"; })};

            if (!is_player_change || ++*player_changes <= stored_changes) {
                return DataBaseMemory::WriteFate::Apply;
            }

            network.MarkDead("Alpha");
            return DataBaseMemory::WriteFate::Vanish;
        });
        ident_t player_id {CreateLoggedPlayer(first)};
        REQUIRE(first->DbStorage.WaitCommitChanges());
        CHECK(*player_changes == std::min(stored_changes + 1, NEW_PLAYER_CHANGES));
        network.SetWriteHook("Alpha", {});
        network.Kill("Alpha");

        CHECK(TryLogin(second, guest, player_id) == (stored_changes == 0 ? NO_PLAYER : OTHER_NODE));
        CHECK(network.GetPartOwner(player_id) == (stored_changes == 0 ? "" : "Alpha"));
        CHECK(network.FindOwnershipFaults() == "");

        first = network.Start("Alpha");
        CHECK(network.FindOwnershipFaults() == "");
        CHECK(network.GetPartOwner(player_id).empty());
        CHECK(TryLogin(second, guest, player_id) == (stored_changes == NEW_PLAYER_CHANGES ? LOGGED_IN : NO_PLAYER));
        CHECK(network.FindOwnershipFaults() == "");
        network.Stop("Alpha");
        guest = ConnectPlayer(second);
    }
}

FO_END_NAMESPACE
