// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Test_ServerNetworkHelpers.h"

FO_BEGIN_NAMESPACE

using namespace ServerEngineTests;
using namespace ServerNetworkTests;

namespace
{
    // Two locations with a native, a coin in its hands and a chest on the ground, and a traveller that no location brings
    struct TestWorld
    {
        ident_t NearId {};
        ident_t NearNativeId {};
        ident_t FarId {};
        ident_t FarNativeId {};
        ident_t TravellerId {};
        map<ident_t, string> Names {};
    };

    auto GetMapOf(ptr<ServerEngine> engine, ident_t loc_id) -> ptr<Map>
    {
        return FindLocation(engine, loc_id)->GetMaps().front();
    }

    // Made by an ordinary run of the server
    auto MakeTestWorld(TestNetwork& network, string_view name) -> TestWorld
    {
        TestWorld world {};
        auto engine {network.Start(name)};

        RunCovered(engine, [&]() {
            hstring critter_pid {engine->Hashes.to_hashed_string("UnitTestRat")};
            hstring item_pid {engine->Hashes.to_hashed_string("TestItem")};
            auto give_coin {[&](ptr<Critter> cr, string_view cr_name) {
                auto coin {engine->CrMngr.AddItemToCritter(cr, engine->ItemMngr.CreateItem(item_pid, nullptr), false)};
                world.Names.emplace(cr->GetId(), cr_name);
                world.Names.emplace(coin->GetId(), strex("{}.Coin", cr_name).str());
            }};
            auto make_location {[&](string_view loc_name, ident_t& loc_id, ident_t& native_id) {
                auto loc {CreateTestLocation(engine)};
                ptr<Map> map {loc->GetMaps().front()};
                auto native {engine->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, mpos {20, 21}, mdir {})};
                auto chest {engine->ItemMngr.CreateItemOnHex(map, mpos {22, 23}, mdir {}, item_pid, nullptr)};
                give_coin(native, strex("{}.Native", loc_name));
                world.Names.emplace(loc->GetId(), loc_name);
                world.Names.emplace(map->GetId(), strex("{}.Map", loc_name).str());
                world.Names.emplace(chest->GetId(), strex("{}.Chest", loc_name).str());
                loc_id = loc->GetId();
                native_id = native->GetId();
                engine->EntityMngr.MakePersistent(loc, true, true);
            }};
            make_location("Near", world.NearId, world.NearNativeId);
            make_location("Far", world.FarId, world.FarNativeId);

            auto traveller {engine->CreateCritter(critter_pid, false)};
            give_coin(traveller, "Traveller");
            world.TravellerId = traveller->GetId();
            engine->EntityMngr.MakePersistent(traveller, true, true);
        });

        CHECK(network.FindOwnershipFaults() == "");
        network.Stop(name);
        return world;
    }

    // One more native of the near location, with a record of an older version that does not tell the place. He has no items: their
    // records go when he dies, and then nobody can make him again anyway
    auto AddOlderNative(TestNetwork& network, const TestWorld& world) -> ident_t
    {
        auto engine {network.Start("")};
        ident_t native_id {};

        CHECK(TryLoadLocation(engine, world.NearId) == OwnershipResult::Granted);
        RunCovered(engine, [&]() {
            ptr<Map> map {GetMapOf(engine, world.NearId)};
            native_id = engine->CrMngr.CreateCritterOnMap(engine->Hashes.to_hashed_string("UnitTestRat"), nullptr, map, mpos {30, 30}, mdir {})->GetId();
        });
        UnloadLocation(engine, world.NearId);
        network.Stop("");

        AnyData::Document doc {network.GetRecord("Critters", native_id)};
        doc.Erase(string {IN_LOCATION_DOCUMENT_KEY});
        network.EraseRecord("Critters", native_id);
        network.PutRecord("Critters", native_id, doc);
        return native_id;
    }

    // Every event about an entity of the world as a line with the name of its first entity, in the order of the calls
    void RecordEvents(ptr<ServerEngine> engine, const TestWorld& world, vector<string>& events)
    {
        auto add_event {[&world, &events](string_view event_name, ident_t id, bool is_first_time) {
            auto it {world.Names.find(id)};
            events.emplace_back(strex("{} {}{}", event_name, it != world.Names.end() ? it->second : string {"somebody"}, is_first_time ? " for the first time" : "").str());
        }};
        auto note {[add_event](string_view event_name) {
            return [add_event, event_name](FuncCallData& call) {
                add_event(event_name, GetEventEntity<ServerEntity>(call, 0)->GetId(), false);
                return Entity::EventResult::ContinueChain;
            };
        }};
        auto note_init {[add_event](FuncCallData& call) {
            add_event("Init", GetEventEntity<ServerEntity>(call, 0)->GetId(), GetEventValue<bool>(call, 1));
            return Entity::EventResult::ContinueChain;
        }};

        Subscribe(engine->OnLocationStartupLoad, [add_event](FuncCallData& call) {
            add_event("Question", GetEventValue<ident_t>(call, 0), false);
            return Entity::EventResult::ContinueChain;
        });
        Subscribe(engine->OnLocationInit, note_init);
        Subscribe(engine->OnMapInit, note_init);
        Subscribe(engine->OnCritterInit, note_init);
        Subscribe(engine->OnItemInit, note_init);
        Subscribe(engine->OnLocationLoad, note("Load"));
        Subscribe(engine->OnLocationUnload, note("Unload"));
        Subscribe(engine->OnLocationFinish, note("Finish"));
        Subscribe(engine->OnMapFinish, note("Finish"));
        Subscribe(engine->OnMapCritterIn, note("CritterIn"));
        Subscribe(engine->OnMapCritterOut, note("CritterOut"));
        Subscribe(engine->OnCritterPreLoad, note("PreLoad"));
        Subscribe(engine->OnCritterLoad, note("Load"));
        Subscribe(engine->OnCritterUnload, note("Unload"));
        Subscribe(engine->OnCritterFinish, note("Finish"));
        Subscribe(engine->OnCritterTransfer, note("Transfer"));
        Subscribe(engine->OnOffMapCritterIn, note("OffMapIn"));
        Subscribe(engine->OnOffMapCritterOut, note("OffMapOut"));
        Subscribe(engine->OnItemFinish, note("Finish"));
        Subscribe(engine->OnFinish, [&events](FuncCallData&) {
            events.emplace_back("Finish server");
            return Entity::EventResult::ContinueChain;
        });
    }

    // The events about one location in their order. Nobody promises an order of two locations
    auto TakeEventsOf(vector<string>& events, string_view loc_name) -> vector<string>
    {
        vector<string> taken {};
        vector<string> left {};
        string mark {strex(" {}", loc_name).str()};

        for (auto& event : events) {
            (event.contains(mark) ? taken : left).emplace_back(std::move(event));
        }

        events = std::move(left);
        return taken;
    }
}

// Scripts get the same events in a network as from a server that works alone, so a project can prepare for it without one
TEST_CASE("LocationEventsAreTheSameInANetwork")
{
    string name {GENERATE("", "Alpha")};
    CAPTURE(name);

    vector<string> events {};
    TestWorld world {};
    TestNetwork network {};
    world = MakeTestWorld(network, name);
    network.SetPreparer(name, [&](ptr<ServerEngine> engine) {
        RecordEvents(engine, world, events);
        ChooseLocations(engine, {world.NearId});
    });

    auto engine {network.Start(name)};
    CHECK(TakeEventsOf(events, "Near") == vector<string> {"Question Near", "PreLoad Near.Native", "Init Near", "Init Near.Map", "Init Near.Native", "Init Near.Native.Coin", "Init Near.Chest"});
    CHECK(TakeEventsOf(events, "Far") == vector<string> {"Question Far"});
    CHECK(events.empty());

    CHECK(TryLoadLocation(engine, world.FarId) == OwnershipResult::Granted);
    CHECK(events == vector<string> {"PreLoad Far.Native", "Init Far", "Init Far.Map", "Init Far.Native", "Init Far.Native.Coin", "Init Far.Chest", "Load Far"});

    events.clear();
    UnloadLocation(engine, world.FarId);
    CHECK(events == vector<string> {"Unload Far", "Unload Far.Native"});

    events.clear();
    CHECK(TryLoadCritter(engine, world.TravellerId) == OwnershipResult::Granted);
    CHECK(events == vector<string> {"PreLoad Traveller", "OffMapIn Traveller", "Init Traveller", "Init Traveller.Coin", "Load Traveller"});

    events.clear();
    UnloadCritter(engine, world.TravellerId);
    CHECK(events == vector<string> {"Unload Traveller", "OffMapOut Traveller"});

    // Whoever stops says it once
    events.clear();
    CHECK(TryLoadLocation(engine, world.FarId) == OwnershipResult::Granted);
    CHECK(network.FindOwnershipFaults() == "");
    events.clear();
    network.Stop(name);
    CHECK(events == vector<string> {"Finish server"});
}

// A start asks about every stored location before it claims it, whoever has it. What scripts do not want belongs to nobody,
// also when an earlier run of the node had it
TEST_CASE("NodeAsksBeforeItClaimsALocation")
{
    TestNetwork network {};
    TestWorld world {MakeTestWorld(network, "Alpha")};
    set<ident_t> all_locations {world.NearId, world.FarId};
    set<ident_t> questions {};
    set<string> pids {};
    set<ident_t> beta_choice {all_locations};
    network.SetPreparer("Alpha", [&](ptr<ServerEngine> engine) { ChooseLocations(engine, {world.NearId}); });
    network.SetPreparer("Beta", [&](ptr<ServerEngine> engine) {
        Subscribe(engine->OnLocationStartupLoad, [&questions, &pids](FuncCallData& call) {
            questions.emplace(GetEventValue<ident_t>(call, 0));
            pids.emplace(GetEventValue<hstring>(call, 1).as_str());
            return Entity::EventResult::ContinueChain;
        });
        ChooseLocations(engine, beta_choice);
    });

    auto alpha {network.Start("Alpha")};
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetOwners() == map<string, string> {{strex("{}", world.NearId).str(), "Alpha"}});

    {
        LogRecorder log {};
        network.Start("Beta");
        CHECK(log.Contains("Left 1 locations in the database, 1 belong to other nodes"));
        CHECK_FALSE(log.Contains("Left 1 locations in the database, 0 belong to other nodes"));
    }

    CHECK(questions == all_locations);
    CHECK(pids == set<string> {"UnitTestLocation"});
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetPartOwner(world.FarId) == "Beta");
    CHECK(TryLoadLocation(alpha, world.FarId) == OwnershipResult::OtherNode);

    // It changes its mind after a crash
    network.Kill("Beta");
    questions.clear();
    beta_choice.clear();
    network.Start("Beta");
    CHECK(questions == all_locations);
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetPartOwner(world.FarId).empty());
    CHECK(TryLoadLocation(alpha, world.FarId) == OwnershipResult::Granted);
}

// Between the question about a location and its claim another node can change it and give it back, so the start reads it again
TEST_CASE("NodeReadsALocationAfterItsClaim")
{
    std::atomic_bool is_asked {};
    std::atomic_bool is_left {};
    TestNetwork network {};
    TestWorld world {MakeTestWorld(network, "")};
    network.SetPreparer("Beta", [&](ptr<ServerEngine> engine) {
        Subscribe(engine->OnLocationStartupLoad, [&](FuncCallData& call) {
            if (GetEventValue<ident_t>(call, 0) == world.NearId) {
                is_asked = true;
                (void)WaitUntil([&]() -> bool { return is_left; });
            }

            return Entity::EventResult::ContinueChain;
        });
    });
    auto alpha {network.Start("Alpha")};

    // Nobody can load it as it is now
    RunCovered(alpha, [&]() { FindLocation(alpha, world.NearId)->SetInitScript(alpha->Hashes.to_hashed_string("Missing::InitScript")); });
    REQUIRE(alpha->DbStorage.WaitCommitChanges());

    auto beta {network.Launch("Beta")};
    auto let_go {scope_exit([&is_left]() noexcept { is_left = true; })};
    REQUIRE(WaitUntil([&]() -> bool { return is_asked; }));
    RunCovered(alpha, [&]() { FindLocation(alpha, world.NearId)->SetInitScript({}); });
    UnloadLocation(alpha, world.NearId);
    REQUIRE(WaitForRest(alpha));
    is_left = true;

    REQUIRE(network.WaitForStart("Beta"));
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetPartOwner(world.NearId) == "Beta");
    CHECK(network.GetPartOwner(world.FarId) == "Alpha");
    CHECK(RunCovered(beta, [&]() { return FindLocation(beta, world.NearId)->GetInitScript(); }) == hstring {});
}

// A handler that stops the chain or fails ends the start, and what was claimed for the answers before goes back
TEST_CASE("QuestionThatFailsEndsTheStartOfANode")
{
    bool throws {GENERATE(false, true)};
    CAPTURE(throws);

    int32_t questions {};
    TestNetwork network {};
    TestWorld world {MakeTestWorld(network, "Alpha")};
    map<string, string> records {network.GetWorldRecords()};
    network.SetPreparer("Beta", [&](ptr<ServerEngine> engine) {
        Subscribe(engine->OnLocationStartupLoad, [&](FuncCallData&) -> Entity::EventResult {
            questions++;

            if (questions == 1) {
                return Entity::EventResult::ContinueChain;
            }
            if (throws) {
                throw GenericException("The answer of a script fails");
            }

            return Entity::EventResult::StopChain;
        });
    });

    string log {network.TryStart("Beta")};
    CHECK(log.contains("Location startup load script failed"));
    CHECK(questions == 2);
    CHECK(network.IsNobodyLeft());
    CHECK(network.GetWorldRecords() == records);

    network.Start("Alpha");
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetOwners().size() == 2);
}

// Whoever asks for a part that it does not get has nothing of it in memory, and nobody owns the part because of the question
TEST_CASE("RefusedLoadLeavesNothingBehind")
{
    enum class HandlerMode : uint8_t
    {
        Accept,
        Stop,
        Throw,
        BreakInitScript,
        RepairInitScript,
    };

    bool is_location {GENERATE(false, true)};
    CAPTURE(is_location);

    auto mode {HandlerMode::Accept};
    optional<OwnershipResult> answer_in_unload {};
    TestNetwork network {};
    TestWorld world {MakeTestWorld(network, "")};
    ident_t part_id {is_location ? world.NearId : world.TravellerId};
    ident_t other_type_id {is_location ? world.TravellerId : world.NearId};
    auto ask {[is_location](ptr<ServerEngine> engine, ident_t id) { return is_location ? TryLoadLocation(engine, id) : TryLoadCritter(engine, id); }};
    auto unload {[is_location, part_id](ptr<ServerEngine> engine) { is_location ? UnloadLocation(engine, part_id) : UnloadCritter(engine, part_id); }};

    network.SetPreparer("Alpha", [&](ptr<ServerEngine> engine) { ChooseLocations(engine, {}); });
    network.SetPreparer("Beta", [&](ptr<ServerEngine> engine) {
        auto ask_in_unload {[&, engine](FuncCallData&) mutable {
            auto result {OwnershipResult::None};

            if (is_location) {
                (void)engine->TryLoadLocation(part_id, result);
            }
            else {
                (void)engine->TryLoadCritter(part_id, false, result);
            }

            answer_in_unload = result;
            return Entity::EventResult::ContinueChain;
        }};

        ChooseLocations(engine, {});
        Subscribe(engine->OnCritterPreLoad, [&, engine](FuncCallData& call) mutable -> Entity::EventResult {
            auto cr {GetEventEntity<Critter>(call, 0)};

            switch (mode) {
            case HandlerMode::Accept:
                break;
            case HandlerMode::Stop:
                return Entity::EventResult::StopChain;
            case HandlerMode::Throw:
                throw GenericException("Critter can't be migrated");
            case HandlerMode::BreakInitScript:
                cr->SetInitScript(engine->Hashes.to_hashed_string("Missing::InitScript"));
                break;
            case HandlerMode::RepairInitScript:
                cr->SetInitScript({});
                break;
            }

            return Entity::EventResult::ContinueChain;
        });
        is_location ? Subscribe(engine->OnLocationUnload, ask_in_unload) : Subscribe(engine->OnCritterUnload, ask_in_unload);
    });

    auto alpha {network.Start("Alpha")};
    auto beta {network.Start("Beta")};
    size_t idle_count {beta->EntityMngr.GetEntitiesCount()};
    auto check_refused {[&](ident_t id, OwnershipResult expected) {
        CHECK(ask(beta, id) == expected);
        CHECK(beta->EntityMngr.GetEntitiesCount() == idle_count);
        CHECK(network.FindOwnershipFaults() == "");
        CHECK_FALSE(network.GetPartOwner(part_id) == "Beta");
    }};

    check_refused(ident_t {123456789}, OwnershipResult::NotFound);
    check_refused(other_type_id, OwnershipResult::NotFound);

    CHECK(ask(alpha, part_id) == OwnershipResult::Granted);
    CHECK(ask(alpha, part_id) == OwnershipResult::AlreadyLoaded);
    check_refused(part_id, OwnershipResult::OtherNode);
    unload(alpha);
    REQUIRE(WaitForRest(alpha));

    // Scripts refuse it, and then the engine can't initialize it
    for (auto refusal : {HandlerMode::Stop, HandlerMode::Throw, HandlerMode::BreakInitScript}) {
        CAPTURE(static_cast<int32_t>(refusal));
        mode = refusal;
        check_refused(part_id, OwnershipResult::Rejected);
    }

    mode = HandlerMode::RepairInitScript;
    CHECK(ask(beta, part_id) == OwnershipResult::Granted);
    CHECK(network.FindOwnershipFaults() == "");
    answer_in_unload.reset();
    unload(beta);
    CHECK(answer_in_unload == OwnershipResult::Busy);
    CHECK(network.FindOwnershipFaults() == "");
    mode = HandlerMode::Accept;

    // Its record names something that the game does not have
    string_view collection {is_location ? "Locations" : "Critters"};
    AnyData::Document record {network.GetRecord(collection, part_id)};
    AnyData::Document damaged_record {record.Copy()};
    damaged_record.Assign(PropertiesSerializer::PROTO_DOCUMENT_KEY, string {"Nobody"});
    network.EraseRecord(collection, part_id);
    network.PutRecord(collection, part_id, damaged_record);
    check_refused(part_id, OwnershipResult::Rejected);
    network.EraseRecord(collection, part_id);
    network.PutRecord(collection, part_id, record);

    // A claim that nobody can read keeps everybody away until an operator has looked at it
    AnyData::Document broken_claim {};
    broken_claim.Assign("Node", int64_t {5});
    network.PutRecord("NetworkParts", part_id, broken_claim);
    CHECK(ask(beta, part_id) == OwnershipResult::Unavailable);
    CHECK(ask(alpha, part_id) == OwnershipResult::Unavailable);
    CHECK(beta->EntityMngr.GetEntitiesCount() == idle_count);
    network.EraseRecord("NetworkParts", part_id);

    // The storage gives no answer to the claim, whether it has got it or not, and comes back at once
    for (auto fate : {DataBaseMemory::WriteFate::Fail, DataBaseMemory::WriteFate::LoseAnswer}) {
        CAPTURE(static_cast<int32_t>(fate));
        std::atomic_bool is_failing {true};
        network.SetWriteHook("Beta", [&is_failing, fate](const_span<DataBaseWrite> writes) { return !writes.empty() && is_failing.exchange(false) ? fate : DataBaseMemory::WriteFate::Apply; });
        CHECK(ask(beta, part_id) == OwnershipResult::Unavailable);
        CHECK_FALSE(is_failing);
        CHECK(beta->EntityMngr.GetEntitiesCount() == idle_count);
        network.SetWriteHook("Beta", {});
        CHECK(network.FindOwnershipFaults() == "");
        CHECK(network.GetPartOwner(part_id).empty());
        CHECK(ask(alpha, part_id) == OwnershipResult::Granted);
        unload(alpha);
        REQUIRE(WaitForRest(alpha));
    }

    // It is away for longer, so not even a record can be read
    network.SetStorageAway("Beta", true);
    CHECK(ask(beta, part_id) == OwnershipResult::Unavailable);
    CHECK(ask(beta, part_id) == OwnershipResult::Unavailable);
    CHECK(beta->EntityMngr.GetEntitiesCount() == idle_count);
    network.SetStorageAway("Beta", false);
    CHECK(WaitUntil([&]() { return ask(beta, part_id) == OwnershipResult::Granted; }));
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetPartOwner(part_id) == "Beta");
}

// A part that its handlers destroy on the way in is gone for everybody
TEST_CASE("PartDestroyedDuringItsLoadIsGone")
{
    // Before that a location can't go
    string place {GENERATE("PreLoad", "Init", "Load")};
    bool is_location {place != "PreLoad" && GENERATE(false, true)};
    CAPTURE(place, is_location);

    TestNetwork network {};
    TestWorld world {MakeTestWorld(network, "")};
    ident_t part_id {is_location ? world.NearId : world.TravellerId};
    network.SetPreparer("Alpha", [&](ptr<ServerEngine> engine) {
        ChooseLocations(engine, {});
        auto destroy {[&, engine](FuncCallData&) mutable {
            if (is_location) {
                engine->MapMngr.DestroyLocation(FindLocation(engine, part_id));
            }
            else {
                engine->CrMngr.DestroyCritter(FindCritter(engine, part_id));
            }

            return Entity::EventResult::ContinueChain;
        }};

        if (place == "PreLoad") {
            Subscribe(engine->OnCritterPreLoad, destroy);
        }
        else if (place == "Init") {
            is_location ? Subscribe(engine->OnLocationInit, destroy) : Subscribe(engine->OnCritterInit, destroy);
        }
        else {
            is_location ? Subscribe(engine->OnLocationLoad, destroy) : Subscribe(engine->OnCritterLoad, destroy);
        }
    });

    auto alpha {network.Start("Alpha")};
    size_t idle_count {alpha->EntityMngr.GetEntitiesCount()};
    CHECK((is_location ? TryLoadLocation(alpha, part_id) : TryLoadCritter(alpha, part_id)) == OwnershipResult::NotFound);
    CHECK(alpha->EntityMngr.GetEntitiesCount() == idle_count);
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetOwners().empty());
    CHECK(network.GetRecord(is_location ? "Locations" : "Critters", part_id).Empty());
    CHECK((is_location ? TryLoadLocation(alpha, part_id) : TryLoadCritter(alpha, part_id)) == OwnershipResult::NotFound);
}

// The form that throws tells an operator what has happened and who is in the way
TEST_CASE("RefusedCritterOfANodeSaysWhy")
{
    TestNetwork network {};
    TestWorld world {MakeTestWorld(network, "")};
    network.SetPreparer("Beta", [&](ptr<ServerEngine> engine) { ChooseLocations(engine, {}); });
    auto alpha {network.Start("Alpha")};
    auto beta {network.Start("Beta")};
    CHECK(TryLoadCritter(alpha, world.TravellerId) == OwnershipResult::Granted);

    auto get_refusal {[](ptr<ServerEngine> engine, const function<void()>& step) -> string {
        try {
            RunCovered(engine, step);
            return {};
        }
        catch (const std::exception& ex) {
            return string {ex.what()};
        }
    }};
    auto load {[](ptr<ServerEngine> engine, ident_t cr_id) { return [engine, cr_id]() mutable { (void)engine->LoadCritter(cr_id, false); }; }};
    auto destroy {[](ptr<ServerEngine> engine, ident_t cr_id) { return [engine, cr_id]() mutable { engine->DestroyUnloadedCritter(cr_id); }; }};
    ident_t near_map_id {RunCovered(alpha, [&]() { return GetMapOf(alpha, world.NearId)->GetId(); })};

    CHECK(get_refusal(alpha, load(alpha, world.TravellerId)).contains(strex("Critter already in game\n- {}", world.TravellerId)));
    CHECK(get_refusal(alpha, load(alpha, ident_t {123456789})).contains("Critter data base loading error\n- 123456789"));
    CHECK(get_refusal(beta, load(beta, world.TravellerId)).contains(strex("Critter is owned by another node\n- {}\n- Alpha", world.TravellerId)));
    CHECK(get_refusal(beta, load(beta, world.NearNativeId)).contains(strex("Critter belongs to a location and is loaded with it\n- {}\n- {}", world.NearNativeId, near_map_id)));

    CHECK(get_refusal(alpha, destroy(alpha, world.TravellerId)).contains("Critter must be unloaded before destroying"));
    CHECK(get_refusal(beta, destroy(beta, world.TravellerId)).contains(strex("Critter is owned by another node\n- {}\n- Alpha", world.TravellerId)));
    CHECK(get_refusal(beta, destroy(beta, world.NearNativeId)).contains(strex("Critter belongs to a location and is loaded with it\n- {}\n- {}", world.NearNativeId, near_map_id)));

    {
        LogRecorder log {};
        CHECK(get_refusal(beta, destroy(beta, ident_t {123456789})) == "");
        CHECK(log.Contains("Unloaded critter 123456789 has no stored data to destroy"));
    }

    // Onto a map that is not in its record
    RunCovered(alpha, [&]() { alpha->UnloadCritter(FindCritter(alpha, world.TravellerId)); });
    REQUIRE(WaitForRest(alpha));
    CHECK(get_refusal(alpha, [&]() { (void)alpha->LoadCritter(world.TravellerId, false, GetMapOf(alpha, world.NearId)); }).contains("Cannot restore critter on stored map\n- Stored map differs from target"));
    CHECK_FALSE(alpha->EntityMngr.GetCritter(world.TravellerId));
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetPartOwner(world.TravellerId).empty());

    CHECK(get_refusal(beta, destroy(beta, world.TravellerId)) == "");
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetRecord("Critters", world.TravellerId).Empty());
    CHECK(network.GetPartOwner(world.TravellerId).empty());
    CHECK(TryLoadCritter(alpha, world.TravellerId) == OwnershipResult::NotFound);
}

// Jobs of two nodes ask for one part at once: one of them gets it, and nobody waits for ever
TEST_CASE("OnlyOneJobGetsAPart")
{
    constexpr int32_t ROUNDS {30};
    constexpr int32_t JOBS_OF_A_NODE {3};
    bool is_location {GENERATE(false, true)};
    CAPTURE(is_location);

    TestNetwork network {};
    TestWorld world {MakeTestWorld(network, "")};
    ident_t part_id {is_location ? world.NearId : world.TravellerId};

    for (string_view name : {"Alpha", "Beta"}) {
        network.SetPreparer(name, [](ptr<ServerEngine> engine) { ChooseLocations(engine, {}); });
        network.Start(name);
    }

    for (int32_t round {0}; round < ROUNDS; round++) {
        CAPTURE(round);
        vector<function<OwnershipResult()>> jobs {};

        for (string_view name : {"Alpha", "Beta"}) {
            for (int32_t i {0}; i < JOBS_OF_A_NODE; i++) {
                jobs.emplace_back([engine = network.GetEngine(name), part_id, is_location]() mutable {
                    auto result {OwnershipResult::Busy};
                    (void)WaitUntil([&]() {
                        (void)engine->RunScriptContext([&]() {
                            if (is_location) {
                                (void)engine->TryLoadLocation(part_id, result);
                            }
                            else {
                                (void)engine->TryLoadCritter(part_id, false, result);
                            }
                        });
                        return result != OwnershipResult::Busy;
                    });
                    return result;
                });
            }
        }

        int32_t granted {};
        int32_t refused {};

        for (auto answer : RunAtOnce(std::move(jobs))) {
            granted += answer == OwnershipResult::Granted ? 1 : 0;
            refused += answer == OwnershipResult::AlreadyLoaded || answer == OwnershipResult::OtherNode ? 1 : 0;
        }

        CHECK(granted == 1);
        CHECK(refused == 2 * JOBS_OF_A_NODE - 1);
        CHECK(network.FindOwnershipFaults() == "");
        auto owner {network.GetEngine(network.GetPartOwner(part_id))};
        is_location ? UnloadLocation(owner, part_id) : UnloadCritter(owner, part_id);
    }

    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetOwners().empty());
}

// Everybody who gets the part finds what the one before him has written, and adds to it. So nobody has an old copy of it, and
// nobody has it together with somebody else
TEST_CASE("EveryHolderOfAPartAddsToTheLastValue")
{
    constexpr int32_t JOBS_OF_A_NODE {2};
    constexpr int32_t VISITS {25};
    bool is_location {GENERATE(false, true)};
    CAPTURE(is_location);

    TestNetwork network {};
    TestWorld world {MakeTestWorld(network, "")};
    ident_t cr_id {is_location ? world.NearNativeId : world.TravellerId};
    vector<function<int32_t()>> jobs {};

    auto add_one {[](ptr<Critter> cr) { cr->SetScaleFactor(cr->GetScaleFactor() + 1); }};
    auto visit {[&](ptr<ServerEngine> engine) -> OwnershipResult {
        auto result {OwnershipResult::None};

        (void)engine->RunScriptContext([&]() {
            if (is_location) {
                if (auto loc {engine->TryLoadLocation(world.NearId, result)}) {
                    auto native {FindCritter(engine, cr_id)};
                    vector<ptr<ServerEntity>> cover {loc, native};
                    engine->RequireCurrentSyncContext()->SyncEntities(cover);
                    add_one(native);
                    engine->UnloadLocation(loc);
                }
            }
            else if (auto cr {engine->TryLoadCritter(cr_id, false, result)}) {
                add_one(cr);
                engine->UnloadCritter(cr);
            }
        });

        return result;
    }};

    for (string_view name : {"Alpha", "Beta"}) {
        network.SetPreparer(name, [](ptr<ServerEngine> engine) { ChooseLocations(engine, {}); });
        network.Start(name);

        for (int32_t i {0}; i < JOBS_OF_A_NODE; i++) {
            jobs.emplace_back([&visit, engine = network.GetEngine(name)]() mutable {
                int32_t visits {};
                (void)WaitUntil([&]() {
                    auto result {visit(engine)};
                    bool is_answer {result == OwnershipResult::Granted || result == OwnershipResult::AlreadyLoaded || result == OwnershipResult::Busy || result == OwnershipResult::OtherNode};
                    FO_VERIFY_AND_THROW(is_answer, "Part has got lost", result);
                    visits += result == OwnershipResult::Granted ? 1 : 0;
                    return visits == VISITS;
                });
                return visits;
            });
        }
    }

    int32_t all_visits {};

    for (int32_t visits : RunAtOnce(std::move(jobs))) {
        CHECK(visits == VISITS);
        all_visits += visits;
    }

    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetOwners().empty());
    CHECK(network.GetRecord("Critters", cr_id)["ScaleFactor"].AsInt64() == all_visits);
}

// Whoever gets a claim loads the part at once, and by then the one that was here before has to be out of the registry. A rival
// asks all the time while the part comes and goes
TEST_CASE("PartIsGoneBeforeItsClaimIsFree")
{
    string kind {GENERATE("Location", "Critter", "Player")};
    int32_t visits {kind == "Player" ? 30 : 80}; // A login takes its time
    CAPTURE(kind);

    TestNetwork network {};
    TestWorld world {MakeTestWorld(network, "")};
    network.SetPreparer("", [](ptr<ServerEngine> engine) { ChooseLocations(engine, {}); });
    auto engine {network.Start("")};
    ident_t player_id {CreateLoggedPlayer(engine)};
    LogoutPlayer(engine, player_id);

    ident_t part_id {kind == "Location" ? world.NearId : kind == "Critter" ? world.TravellerId : player_id};
    hstring collection {kind == "Location" ? engine->Hashes.to_hashed_string("Locations") : kind == "Critter" ? engine->CrittersCollectionName : engine->PlayersCollectionName};

    auto visit {[&]() {
        if (kind == "Location") {
            REQUIRE(WaitUntil([&]() { return TryLoadLocation(engine, part_id) == OwnershipResult::Granted; }));
            UnloadLocation(engine, part_id);
        }
        else if (kind == "Critter") {
            REQUIRE(WaitUntil([&]() { return TryLoadCritter(engine, part_id) == OwnershipResult::Granted; }));
            UnloadCritter(engine, part_id);
        }
        else {
            auto guest {ConnectPlayer(engine)};
            REQUIRE(WaitUntil([&]() { return TryLogin(engine, guest, part_id).empty(); }));
            LogoutPlayer(engine, part_id);
        }
    }};

    std::atomic_bool is_over {};
    auto rival {std::async(std::launch::async, [&]() -> int32_t {
        int32_t meetings {0};

        while (!is_over) {
            if (engine->Node.ClaimPart(collection, part_id).Status == NodeClaimStatus::Owned) {
                meetings += engine->EntityMngr.GetEntity(part_id) ? 1 : 0;
                engine->Node.ReleasePart(part_id);
            }
        }

        return meetings;
    })};
    auto stop_rival {scope_exit([&is_over]() noexcept { is_over = true; })};

    for (int32_t i {0}; i < visits; i++) {
        visit();
    }

    is_over = true;
    CHECK(rival.get() == 0);
    CHECK(network.FindOwnershipFaults() == "");
}

// A job has looked for the critter before he came, and asks for his claim while he leaves again. He is out of the memory before
// his claim is free, so the job brings him once more, and as he was at the end
TEST_CASE("CritterComesAgainForAJobThatLookedTooEarly")
{
    TestNetwork network {};
    TestWorld world {MakeTestWorld(network, "")};
    network.SetPreparer("Alpha", [](ptr<ServerEngine> engine) { ChooseLocations(engine, {}); });
    auto engine {network.Start("Alpha")};

    StorageGate record_gate {};
    record_gate.HoldRead(network, "Alpha", "Critters", world.TravellerId);
    auto early_job {std::async(std::launch::async, [&]() { return TryLoadCritter(engine, world.TravellerId); })};
    auto let_job_go {scope_exit([&record_gate]() noexcept { record_gate.Open(); })};
    REQUIRE(record_gate.WaitForArrival());

    CHECK(TryLoadCritter(engine, world.TravellerId) == OwnershipResult::Granted);
    auto leaving {std::async(std::launch::async, [&]() {
        RunCovered(engine, [&]() {
            auto traveller {FindCritter(engine, world.TravellerId)};
            traveller->SetScaleFactor(33);
            engine->UnloadCritter(traveller);
        });
    })};
    CHECK(WaitUntil([&]() { return !engine->Node.IsHeld(DataBaseKey {world.TravellerId}); }));
    record_gate.Open();
    leaving.get();

    CHECK(early_job.get() == OwnershipResult::Granted);
    CHECK(GetScaleFactor(engine, world.TravellerId) == 33);
    CHECK(network.FindOwnershipFaults() == "");
}

// The changes of a part wait for the storage while the part leaves the memory and comes back. Nobody has to wait for them, the
// part has them, and no other node gets it meanwhile
TEST_CASE("NodeTakesAPartBackBeforeItsChangesAreStored")
{
    TestNetwork network {};
    TestWorld world {MakeTestWorld(network, "Alpha")};
    auto alpha {network.Start("Alpha")};
    network.SetPreparer("Beta", [](ptr<ServerEngine> engine) { ChooseLocations(engine, {}); });
    auto beta {network.Start("Beta")};
    CHECK(TryLoadCritter(alpha, world.TravellerId) == OwnershipResult::Granted);
    REQUIRE(WaitForRest(alpha));

    network.SetStorageHeld("Alpha", true);

    for (int32_t value {1}; value <= 3; value++) {
        CAPTURE(value);
        SetScaleFactor(alpha, world.NearNativeId, value);
        SetScaleFactor(alpha, world.TravellerId, value);
        UnloadLocation(alpha, world.NearId);
        UnloadCritter(alpha, world.TravellerId);
        CHECK(alpha->Node.GetStatus().Keys.WaitingReleases == 2);
        CHECK(TryLoadLocation(beta, world.NearId) == OwnershipResult::OtherNode);
        CHECK(TryLoadCritter(beta, world.TravellerId) == OwnershipResult::OtherNode);

        CHECK(TryLoadLocation(alpha, world.NearId) == OwnershipResult::Granted);
        CHECK(TryLoadCritter(alpha, world.TravellerId) == OwnershipResult::Granted);
        CHECK(alpha->Node.GetStatus().Keys.WaitingReleases == 0);
        CHECK(GetScaleFactor(alpha, world.NearNativeId) == value);
        CHECK(GetScaleFactor(alpha, world.TravellerId) == value);
    }

    // None of it has reached the storage yet
    CHECK_FALSE(network.GetRecord("Critters", world.TravellerId).Contains("ScaleFactor"));
    network.SetStorageHeld("Alpha", false);
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetPartOwner(world.NearId) == "Alpha");
    CHECK(network.GetPartOwner(world.TravellerId) == "Alpha");

    // The other node gets the last values, however long they are on their way
    network.SetStorageHeld("Alpha", true);
    SetScaleFactor(alpha, world.NearNativeId, 7);
    SetScaleFactor(alpha, world.TravellerId, 8);
    UnloadLocation(alpha, world.NearId);
    UnloadCritter(alpha, world.TravellerId);
    CHECK(TryLoadLocation(beta, world.NearId) == OwnershipResult::OtherNode);
    CHECK(TryLoadCritter(beta, world.TravellerId) == OwnershipResult::OtherNode);
    network.SetStorageHeld("Alpha", false);
    CHECK(WaitUntil([&]() { return TryLoadLocation(beta, world.NearId) == OwnershipResult::Granted; }));
    CHECK(WaitUntil([&]() { return TryLoadCritter(beta, world.TravellerId) == OwnershipResult::Granted; }));
    CHECK(GetScaleFactor(beta, world.NearNativeId) == 7);
    CHECK(GetScaleFactor(beta, world.TravellerId) == 8);
    CHECK(network.FindOwnershipFaults() == "");
}

// A critter that a stored location brings is neither loaded nor destroyed alone, whether its record tells the place or only the
// list of the map. The refusal claims nothing and changes nothing, on a server that works alone as well
TEST_CASE("CritterOfAStoredLocationComesOnlyWithIt")
{
    string name {GENERATE("", "Alpha")};
    string_view records {GENERATE("Present", "Older", "OlderWithoutMap")};
    bool is_older_record {records != "Present"};
    CAPTURE(name, records);

    std::atomic_int32_t changes {};
    TestNetwork network {};
    TestWorld world {MakeTestWorld(network, "")};

    // The record of a critter as it was before it told the place. A traveller may name the map where it was last
    if (is_older_record) {
        network.SetPreparer("", [](ptr<ServerEngine> engine) { ChooseLocations(engine, {}); });
        auto engine {network.Start("")};
        hstring critters {engine->Hashes.to_hashed_string("Critters")};
        int64_t map_id {network.GetRecord("Critters", world.NearNativeId)["MapId"].AsInt64()};

        for (ident_t cr_id : {world.NearNativeId, world.TravellerId}) {
            AnyData::Document doc {engine->DbStorage.Get(critters, cr_id)};
            doc.Erase(string {IN_LOCATION_DOCUMENT_KEY});

            if (cr_id == world.TravellerId && records == "Older") {
                doc.Assign("MapId", map_id);
            }

            engine->DbStorage.Delete(critters, cr_id);
            engine->DbStorage.Insert(critters, cr_id, doc);
        }

        network.Stop("");
    }

    network.SetPreparer(name, [](ptr<ServerEngine> engine) { ChooseLocations(engine, {}); });
    network.SetWriteHook(name, [&changes](const_span<DataBaseWrite> writes) {
        changes += numeric_cast<int32_t>(std::ranges::count_if(writes, [](const DataBaseWrite& write) { return write.CollectionName.as_str() == "Critters" || write.CollectionName.as_str() == PARTS_COLLECTION; }));
        return DataBaseMemory::WriteFate::Apply;
    });
    auto engine {network.Start(name)};
    changes = 0;

    CHECK(TryLoadCritter(engine, world.NearNativeId) == OwnershipResult::Rejected);
    RunCovered(engine, [&]() {
        CHECK_THROWS_WITH(engine->LoadCritter(world.NearNativeId, false), Catch::Matchers::ContainsSubstring("Critter belongs to a location and is loaded with it"));
        CHECK_THROWS_WITH(engine->DestroyUnloadedCritter(world.NearNativeId), Catch::Matchers::ContainsSubstring("Critter belongs to a location and is loaded with it"));
    });
    CHECK(engine->DbStorage.WaitCommitChanges());
    CHECK(changes == 0);
    CHECK(network.FindOwnershipFaults() == "");

    // The traveller comes, although a map is in its record
    CHECK(TryLoadCritter(engine, world.TravellerId) == OwnershipResult::Granted);
    CHECK(TryLoadLocation(engine, world.NearId) == OwnershipResult::Granted);
    CHECK(engine->EntityMngr.GetCritter(world.NearNativeId));
    CHECK(engine->EntityMngr.GetCrittersCount() == 2);
    CHECK(network.FindOwnershipFaults() == "");

    // One server alone leaves an older record as it is, the nodes tell each other
    CHECK(network.GetRecord("Critters", world.NearNativeId).Contains(string {IN_LOCATION_DOCUMENT_KEY}) == (!is_older_record || !name.empty()));
    CHECK(network.GetRecord("Critters", world.TravellerId).Contains(string {IN_LOCATION_DOCUMENT_KEY}) == (!is_older_record || !name.empty()));
}

// An older record leaves the question to the list of the map. Somebody who comes back with his location and dies between the two
// looks is on no list either, and he stays dead
TEST_CASE("CritterThatDiesDuringTheLookAtHimStaysDead")
{
    TestNetwork network {};
    TestWorld world {MakeTestWorld(network, "")};
    network.SetPreparer("", [](ptr<ServerEngine> engine) { ChooseLocations(engine, {}); });
    ident_t victim_id {AddOlderNative(network, world)};
    ident_t old_map_id {network.GetRecord("Critters", victim_id)["MapId"].AsInt64()};
    auto engine {network.Start("")};

    StorageGate list_gate {};
    list_gate.HoldRead(network, "", "Maps", old_map_id);
    auto late_job {std::async(std::launch::async, [&]() { return TryLoadCritter(engine, victim_id); })};
    auto let_job_go {scope_exit([&list_gate]() noexcept { list_gate.Open(); })};
    REQUIRE(list_gate.WaitForArrival());

    CHECK(TryLoadLocation(engine, world.NearId) == OwnershipResult::Granted);
    RunCovered(engine, [&]() { engine->CrMngr.DestroyCritter(FindCritter(engine, victim_id)); });
    list_gate.Open();

    CHECK(late_job.get() == OwnershipResult::NotFound);
    CHECK_FALSE(engine->EntityMngr.GetCritter(victim_id));
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetRecord("Critters", victim_id).Empty());
}

// The same with somebody who walks into another location meanwhile and leaves the memory with it. He comes back with that one
TEST_CASE("CritterThatMovesDuringTheLookAtHimComesWithHisNewLocation")
{
    TestNetwork network {};
    TestWorld world {MakeTestWorld(network, "")};
    network.SetPreparer("", [](ptr<ServerEngine> engine) { ChooseLocations(engine, {}); });
    ident_t walker_id {AddOlderNative(network, world)};
    ident_t old_map_id {network.GetRecord("Critters", walker_id)["MapId"].AsInt64()};
    auto engine {network.Start("")};

    StorageGate list_gate {};
    list_gate.HoldRead(network, "", "Maps", old_map_id);
    auto late_job {std::async(std::launch::async, [&]() { return TryLoadCritter(engine, walker_id); })};
    auto let_job_go {scope_exit([&list_gate]() noexcept { list_gate.Open(); })};
    REQUIRE(list_gate.WaitForArrival());

    CHECK(TryLoadLocation(engine, world.NearId) == OwnershipResult::Granted);
    CHECK(TryLoadLocation(engine, world.FarId) == OwnershipResult::Granted);
    RunCovered(engine, [&]() { SendCritter(engine, walker_id, GetMapOf(engine, world.FarId)->GetId()); });
    UnloadLocation(engine, world.NearId);
    UnloadLocation(engine, world.FarId);
    list_gate.Open();

    CHECK(late_job.get() == OwnershipResult::Rejected);
    CHECK_FALSE(engine->EntityMngr.GetCritter(walker_id));
    CHECK(network.FindOwnershipFaults() == "");

    CHECK(TryLoadLocation(engine, world.FarId) == OwnershipResult::Granted);
    CHECK(engine->EntityMngr.GetCritter(walker_id));
    CHECK(network.FindOwnershipFaults() == "");
}

// A location that can't leave stays with everything it has and with its claim, and it leaves as soon as nothing is in the way
TEST_CASE("RefusedUnloadChangesNothingOnANode")
{
    TestNetwork network {};
    TestWorld world {MakeTestWorld(network, "")};
    vector<string> refusals {};
    int32_t unloads {};
    auto try_unload {[&](ptr<ServerEngine> engine) {
        try {
            engine->UnloadLocation(FindLocation(engine, world.NearId));
            refusals.emplace_back("none");
        }
        catch (const GenericException& ex) {
            refusals.emplace_back(ex.message());
        }
    }};

    network.SetPreparer("Alpha", [&](ptr<ServerEngine> engine) {
        auto ask_inside {[&, engine](FuncCallData&) mutable {
            if (engine->EntityMngr.GetLocation(world.NearId)) {
                try_unload(engine);
            }

            return Entity::EventResult::ContinueChain;
        }};

        ChooseLocations(engine, {});
        Subscribe(engine->OnCritterPreLoad, ask_inside);
        Subscribe(engine->OnCritterFinish, ask_inside);
        Subscribe(engine->OnLocationUnload, ask_inside);
        Subscribe(engine->OnCritterUnload, ask_inside);
        Subscribe(engine->OnLocationUnload, [&unloads](FuncCallData&) {
            unloads++;
            return Entity::EventResult::ContinueChain;
        });
    });
    network.SetPreparer("Beta", [](ptr<ServerEngine> engine) { ChooseLocations(engine, {}); });
    auto alpha {network.Start("Alpha")};
    auto beta {network.Start("Beta")};

    auto check_kept {[&](const vector<string>& expected) {
        CHECK(refusals == expected);
        CHECK(unloads == 0);
        refusals.clear();
        CHECK(network.FindOwnershipFaults() == "");
        CHECK(network.GetPartOwner(world.NearId) == "Alpha");
        CHECK(TryLoadLocation(beta, world.NearId) == OwnershipResult::OtherNode);
        RunCovered(alpha, [&]() {
            CHECK_FALSE(GetMapOf(alpha, world.NearId)->IsDestroying());
            CHECK_FALSE(FindCritter(alpha, world.NearNativeId)->IsDestroying());
        });
    }};

    CHECK(TryLoadLocation(alpha, world.NearId) == OwnershipResult::Granted);
    check_kept({"Location is not initialized yet"});

    // Somebody of the location dies at this moment
    RunCovered(alpha, [&]() { alpha->CrMngr.DestroyCritter(alpha->CrMngr.CreateCritterOnMap(alpha->Hashes.to_hashed_string("UnitTestRat"), nullptr, GetMapOf(alpha, world.NearId), mpos {30, 30}, mdir {})); });
    check_kept({"Location has content that is being destroyed"});

    ident_t visitor_id {RunCovered(alpha, [&]() {
        auto visitor {alpha->CreateCritter(alpha->Hashes.to_hashed_string("UnitTestRat"), true)};
        alpha->EntityMngr.MakePersistent(visitor, true, true);
        alpha->MapMngr.TransferToMap(visitor, GetMapOf(alpha, world.NearId), mpos {25, 25}, mdir {}, std::nullopt);
        return visitor->GetId();
    })};
    RunCovered(alpha, [&]() { try_unload(alpha); });
    check_kept({"Location has a critter of a player"});
    RunCovered(alpha, [&]() { alpha->MapMngr.TransferOffMap(FindCritter(alpha, visitor_id), {}); });

    // Without a record it has nothing to come back from. The claim stays, because the location is still here
    RunCovered(alpha, [&]() {
        auto loc {FindLocation(alpha, world.NearId)};
        alpha->EntityMngr.MakePersistent(loc, false, true);
        try_unload(alpha);
    });
    CHECK(refusals == vector<string> {"Location is not persistent, destroy it instead"});
    refusals.clear();
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(TryLoadLocation(beta, world.NearId) == OwnershipResult::OtherNode);
    CHECK(TryLoadLocation(alpha, world.NearId) == OwnershipResult::AlreadyLoaded);
    RunCovered(alpha, [&]() { alpha->EntityMngr.MakePersistent(FindLocation(alpha, world.NearId), true, true); });
    check_kept({});

    UnloadLocation(alpha, world.NearId);
    CHECK(refusals == vector<string> {"Location is being destroyed or unloaded", "Location is being destroyed or unloaded"});
    CHECK(unloads == 1);
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(TryLoadLocation(beta, world.NearId) == OwnershipResult::Granted);
    CHECK(beta->EntityMngr.GetCritter(world.NearNativeId));
    CHECK(network.FindOwnershipFaults() == "");
}

// Scripts may take out of a leaving location what has to stay in the game. It stays with this node, with and without a record of
// its own, and the rest goes to whoever loads the location. Nothing comes in any more, and the location neither stays nor dies
TEST_CASE("NodeKeepsWhatScriptsTakeOutOfALocation")
{
    bool is_killed_after {GENERATE(false, true)};
    CAPTURE(is_killed_after);

    TestNetwork network {};
    TestWorld world {MakeTestWorld(network, "")};
    vector<string> refusals {};
    string owner_in_unload {};
    ident_t player_cr_id {};
    ident_t settler_id {};
    ident_t victim_id {};
    ident_t resident_id {};

    network.SetPreparer("Alpha", [&](ptr<ServerEngine> engine) {
        Subscribe(engine->OnLocationUnload, [&, engine](FuncCallData& call) mutable {
            auto loc {GetEventEntity<Location>(call, 0)};
            auto refuse {[&](const function<void()>& step) {
                try {
                    step();
                    refusals.emplace_back("none");
                }
                catch (const BaseEngineException& ex) {
                    refusals.emplace_back(ex.message());
                }
            }};

            // One goes into another stored location, one onto the global map, one dies
            engine->MapMngr.TransferToMap(FindCritter(engine, world.NearNativeId), GetMapOf(engine, world.FarId), mpos {40, 40}, mdir {}, std::nullopt);
            engine->MapMngr.TransferOffMap(FindCritter(engine, settler_id), {});
            engine->CrMngr.DestroyCritter(FindCritter(engine, victim_id));
            FindCritter(engine, resident_id)->SetScaleFactor(4);

            refuse([&]() { engine->MapMngr.TransferToMap(FindCritter(engine, player_cr_id), loc->GetMaps().front(), mpos {40, 40}, mdir {}, std::nullopt); });
            refuse([&]() { (void)engine->CrMngr.CreateCritterOnMap(engine->Hashes.to_hashed_string("UnitTestRat"), nullptr, loc->GetMaps().front(), mpos {41, 41}, mdir {}); });
            refuse([&]() { FindCritter(engine, resident_id)->MarkIsForPlayer(); });
            engine->MapMngr.DestroyLocation(loc);

            // As long as scripts can change something the claim stays, whatever is stored already
            owner_in_unload = WaitForRest(engine) ? network.GetPartOwner(world.NearId) : string {};
            return Entity::EventResult::ContinueChain;
        });
    });
    network.SetPreparer("Beta", [](ptr<ServerEngine> engine) { ChooseLocations(engine, {}); });
    auto alpha {network.Start("Alpha")};
    auto beta {network.Start("Beta")};

    RunCovered(alpha, [&]() {
        hstring critter_pid {alpha->Hashes.to_hashed_string("UnitTestRat")};
        ptr<Map> map {GetMapOf(alpha, world.NearId)};
        victim_id = alpha->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, mpos {31, 31}, mdir {})->GetId();
        resident_id = alpha->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, mpos {33, 31}, mdir {})->GetId();

        auto settler {alpha->CreateCritter(critter_pid, false)};
        settler_id = settler->GetId();
        settler->SetScaleFactor(3);
        alpha->EntityMngr.MakePersistent(settler, true, true);
        alpha->MapMngr.TransferToMap(settler, map, mpos {35, 31}, mdir {}, std::nullopt);

        auto player_cr {alpha->CreateCritter(critter_pid, true)};
        player_cr_id = player_cr->GetId();
        alpha->EntityMngr.MakePersistent(player_cr, true, true);
    });
    CHECK(network.FindOwnershipFaults() == "");

    UnloadLocation(alpha, world.NearId);
    CHECK(owner_in_unload == "Alpha");
    REQUIRE(refusals.size() == 3);
    CHECK(refusals[0] == "Cannot transfer a critter to a map that is being destroyed");
    CHECK(refusals[1].contains("being destroyed"));
    CHECK(refusals[2] == "Cannot change the player control of a critter on a map that is being destroyed");
    CHECK(network.FindOwnershipFaults() == "");

    if (is_killed_after) {
        network.Kill("Alpha");
    }

    CHECK(TryLoadLocation(beta, world.NearId) == OwnershipResult::Granted);
    CHECK(beta->EntityMngr.GetCrittersCount() == 1);
    CHECK(GetScaleFactor(beta, resident_id) == 4);
    CHECK(TryLoadCritter(beta, settler_id) == OwnershipResult::OtherNode);
    CHECK(TryLoadCritter(beta, world.NearNativeId) == OwnershipResult::Rejected);
    CHECK(TryLoadCritter(beta, victim_id) == OwnershipResult::NotFound);
    CHECK(network.GetRecord("Critters", victim_id).Empty());

    if (is_killed_after) {
        network.SetPreparer("Alpha", {});
        alpha = network.Start("Alpha");
        CHECK(TryLoadCritter(alpha, settler_id) == OwnershipResult::Granted);
    }

    CHECK(GetScaleFactor(alpha, settler_id) == 3);
    RunCovered(alpha, [&]() { CHECK(FindCritter(alpha, world.NearNativeId)->GetMapId() == GetMapOf(alpha, world.FarId)->GetId()); });
    CHECK(network.FindOwnershipFaults() == "");
}

FO_END_NAMESPACE
