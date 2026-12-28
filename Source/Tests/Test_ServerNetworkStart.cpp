// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "NetSockets.h"
#include "Test_AgentHostHelpers.h"
#include "Test_ServerNetworkHelpers.h"

FO_BEGIN_NAMESPACE

using namespace ServerEngineTests;
using namespace ServerNetworkTests;

namespace
{
    // No start and no stop makes so many changes
    constexpr int32_t MAX_WRITES {200};

    // A stored location with a native, and an NPC of its own that somebody has to load
    struct SmallWorld
    {
        ident_t LocId {};
        ident_t NativeId {};
        ident_t TravellerId {};
    };

    // Made by an ordinary run of the node, which leaves nothing open
    auto MakeSmallWorld(TestNetwork& network, string_view name) -> SmallWorld
    {
        SmallWorld world {};
        auto engine {network.Start(name)};

        RunLocked(engine, [&]() {
            auto loc {CreateTestLocation(engine)};
            auto native {CreateCritterWithItems(engine)};
            auto traveller {CreateCritterWithItems(engine)};
            engine->MapMngr.TransferToMap(native, loc->GetMaps().front(), mpos {20, 21}, mdir {}, std::nullopt);
            engine->EntityMngr.MakePersistent(loc, true, true);
            engine->EntityMngr.MakePersistent(traveller, true, true);
            world = SmallWorld {.LocId = loc->GetId(), .NativeId = native->GetId(), .TravellerId = traveller->GetId()};
        });

        CHECK(network.FindOwnershipFaults() == "");
        network.Stop(name);
        CHECK(network.IsNobodyLeft());
        return world;
    }

    // What a start of a project does: a role, a critter that no location brings, and a change of the world
    void PlayStart(ptr<ServerEngine> engine, const SmallWorld& world)
    {
        Subscribe(engine->OnInit, [engine](FuncCallData&) mutable {
            (void)engine->ClaimRole("Trader");
            return Entity::EventResult::ContinueChain;
        });
        Subscribe(engine->OnStart, [engine, &world](FuncCallData&) mutable {
            auto result {OwnershipResult::None};

            if (auto cr {engine->TryLoadCritter(world.TravellerId, false, result)}) {
                cr->SetScaleFactor(cr->GetScaleFactor() + 1);
            }

            return Entity::EventResult::ContinueChain;
        });
    }

    // The whole small world is in the memory of this node, and nobody else owns anything of it
    void CheckSmallWorld(TestNetwork& network, string_view name, const SmallWorld& world)
    {
        CHECK(network.FindOwnershipFaults() == "");

        auto engine {network.GetEngine(name)};
        CHECK(engine->HasRole("Trader"));
        CHECK(engine->EntityMngr.GetLocation(world.LocId));
        CHECK(engine->EntityMngr.GetCritter(world.NativeId));
        CHECK(engine->EntityMngr.GetCritter(world.TravellerId));
        CHECK(engine->EntityMngr.GetItemsCount() == 8);
    }

    // The reason of a refusal without the log around it
    auto HasReason(const string& startup_log, string_view reason) -> bool
    {
        return startup_log.contains(reason);
    }
}

// The process ends without a word at any change after the opening of its run: its next start takes over what the run has left,
// and a clean stop leaves nothing behind
TEST_CASE("NodeSurvivesDeathAtEveryWrite")
{
    TestNetwork network {};
    SmallWorld world {MakeSmallWorld(network, "Alpha")};
    network.SetPreparer("Alpha", [&world](ptr<ServerEngine> engine) { PlayStart(engine, world); });

    int32_t deaths {};

    for (int32_t number {1}; number <= MAX_WRITES; number++) {
        CAPTURE(number);
        network.DieAtWrite("Alpha", number);
        network.Launch("Alpha");
        CHECK(network.WaitForStart("Alpha"));
        CHECK(network.Stop("Alpha") == ServerSessionState::Stopped);

        if (!network.HasDied("Alpha")) {
            break;
        }

        deaths++;
        CHECK(network.IsRunOpen("Alpha"));

        network.Start("Alpha");
        CheckSmallWorld(network, "Alpha", world);
        network.Stop("Alpha");
        CHECK(network.IsNobodyLeft());
    }

    // At least three claims, the queue and two blocks of ids, then the rest of both blocks, the exact time, and the number and the
    // record of the run
    CHECK(deaths >= 11);
    CHECK(deaths < MAX_WRITES);
}

// What a dead node has had waits for it until the end of its next start, whoever asks for it meanwhile
TEST_CASE("NodeComesBackToItsWorld")
{
    constexpr int32_t TRIES {50};

    std::atomic_bool is_loading {};
    std::atomic_bool may_go_on {};
    TestNetwork network {};
    SmallWorld world {MakeSmallWorld(network, "Alpha")};
    network.SetPreparer("Alpha", [&world](ptr<ServerEngine> engine) { PlayStart(engine, world); });
    network.SetPreparer("Beta", [](ptr<ServerEngine> engine) { ChooseLocations(engine, {}); });
    network.Start("Alpha");
    auto beta {network.Start("Beta")};
    network.Kill("Alpha");

    network.SetPreparer("Alpha", [&](ptr<ServerEngine> engine) {
        PlayStart(engine, world);
        Subscribe(engine->OnLocationStartupLoad, [&](FuncCallData&) {
            is_loading = true;
            (void)WaitUntil([&]() { return may_go_on.load(); });
            return Entity::EventResult::ContinueChain;
        });
    });
    network.Launch("Alpha");
    REQUIRE(WaitUntil([&]() { return is_loading.load(); }));

    for (int32_t i {0}; i < TRIES; i++) {
        REQUIRE(TryLoadLocation(beta, world.LocId) == OwnershipResult::OtherNode);
        REQUIRE(TryLoadCritter(beta, world.TravellerId) == OwnershipResult::OtherNode);
        coarse_sleep(std::chrono::milliseconds {1});
    }

    may_go_on = true;
    CHECK(network.WaitForStart("Alpha"));
    CheckSmallWorld(network, "Alpha", world);
}

// A stop reaches the start in the middle of any change. It does not wait for the rest of the start, nothing has failed, and
// nothing stays open
TEST_CASE("NodeStopsAtEveryWriteOfTheStart")
{
    std::atomic_int32_t writes {};
    std::atomic_int32_t held_write {};
    std::atomic_bool is_held {};
    std::atomic_bool has_seen_stop {};

    TestNetwork network {};
    SmallWorld world {MakeSmallWorld(network, "Alpha")};
    network.SetPreparer("Alpha", [&world](ptr<ServerEngine> engine) { PlayStart(engine, world); });
    network.SetWriteHook("Alpha", [&](const_span<DataBaseWrite> batch) {
        if (!batch.empty() && ++writes == held_write) {
            is_held = true;
            auto engine {network.GetEngine("Alpha")};
            has_seen_stop = WaitUntil([&engine]() { return engine->IsShutdownInProgress(); });
        }

        return DataBaseMemory::WriteFate::Apply;
    });

    int32_t stops {};

    for (int32_t number {1}; number <= MAX_WRITES; number++) {
        CAPTURE(number);
        writes = 0;
        held_write = number;
        is_held = false;
        has_seen_stop = false;

        auto engine {network.Launch("Alpha")};
        REQUIRE(WaitUntil([&]() { return is_held || engine->IsStarted() || engine->IsStartingError(); }));
        bool is_over {!is_held};
        CHECK(network.Stop("Alpha") == ServerSessionState::Stopped);
        CHECK((is_over || has_seen_stop));
        CHECK(network.IsNobodyLeft());

        if (is_over) {
            break;
        }

        stops++;
    }

    // At least the number and the record of the run, three claims, the queue and two blocks of ids. The start does not wait for the
    // first saved values
    CHECK(stops >= 8);
    CHECK(stops < MAX_WRITES);

    held_write = 0;
    network.Start("Alpha");
    CheckSmallWorld(network, "Alpha", world);
}

// The storage goes away for a moment or for good at any change of a start, and the change is lost or only its answer. Whatever
// comes of this start, the next one has the whole world
TEST_CASE("NodeStartMeetsAFailureAtEveryWrite")
{
    auto fate {GENERATE(DataBaseMemory::WriteFate::Fail, DataBaseMemory::WriteFate::LoseAnswer)};
    bool comes_back {GENERATE(true, false)};
    CAPTURE(static_cast<int32_t>(fate), comes_back);

    std::atomic_int32_t writes {};
    std::atomic_int32_t failed_write {};
    std::atomic_bool has_failed {};

    TestNetwork network {};
    SmallWorld world {MakeSmallWorld(network, "Alpha")};
    network.SetPreparer("Alpha", [&world](ptr<ServerEngine> engine) { PlayStart(engine, world); });
    network.SetWriteHook("Alpha", [&](const_span<DataBaseWrite> batch) {
        if (!batch.empty() && ++writes == failed_write) {
            has_failed = true;
            return fate;
        }

        return has_failed && !comes_back ? DataBaseMemory::WriteFate::Fail : DataBaseMemory::WriteFate::Apply;
    });

    int32_t failures {};

    for (int32_t number {1}; number <= MAX_WRITES; number++) {
        CAPTURE(number);
        writes = 0;
        failed_write = number;
        has_failed = false;

        network.Launch("Alpha");
        bool is_over {network.WaitForStart("Alpha") && !has_failed};
        network.Stop("Alpha");
        failed_write = 0;
        has_failed = false;

        if (is_over) {
            break;
        }

        failures++;
        network.Start("Alpha");
        CheckSmallWorld(network, "Alpha", world);
        network.Stop("Alpha");
        CHECK(network.IsNobodyLeft());
    }

    CHECK(failures >= 8);
    CHECK(failures < MAX_WRITES);
}

// Two nodes in every order of their starts and stops, twice each, so every start but the first finds an older run of the node.
// The first one takes the whole world, and the other one gets it when the first one is gone
TEST_CASE("NodesStartAndStopInEveryOrder")
{
    string_view order {GENERATE("ABab", "ABba", "AaBb", "BAab", "BAba", "BbAa")};
    CAPTURE(order);

    TestNetwork network {};
    SmallWorld world {MakeSmallWorld(network, "A")};

    for (int32_t round {0}; round < 2; round++) {
        for (char step : order) {
            string name {string_view {"AB"}.substr(step == 'A' || step == 'a' ? 0 : 1, 1)};
            CAPTURE(round, step);

            if (step == 'A' || step == 'B') {
                bool is_alone {network.GetOwners().empty()};
                network.Start(name);
                CHECK(static_cast<bool>(network.GetEngine(name)->EntityMngr.GetLocation(world.LocId)) == is_alone);
            }
            else {
                CHECK(network.Stop(name) == ServerSessionState::Stopped);
                CHECK_FALSE(network.IsRunOpen(name));

                for (const auto& owner : network.GetOwners() | std::views::values) {
                    CHECK(owner != name);
                }
            }

            CHECK(network.FindOwnershipFaults() == "");
        }

        CHECK(network.IsNobodyLeft());
    }
}

// A second process with the same name is refused before it can do any harm, whether it has the directory of the first one or
// another one
TEST_CASE("NodeDirectoryBelongsToOneProcess")
{
    TestNetwork network {};
    SmallWorld world {MakeSmallWorld(network, "Alpha")};
    auto engine {network.Start("Alpha")};

    auto twin {network.GetSettings("Twin")};
    BakerTests::OverrideSetting(twin->Server.NodeName, string {"Alpha"});
    twin->ApplyWritableRoot(network.GetDirectory("Alpha"));
    CHECK(HasReason(network.TryStart("Twin"), "Lock file of the node is held by another process"));

    auto stranger {network.GetSettings("Stranger")};
    BakerTests::OverrideSetting(stranger->Server.NodeName, string {"Alpha"});
    CHECK(HasReason(network.TryStart("Stranger"), "Another server runs with this Server.NodeName or has crashed in another directory"));

    // The first one goes on as before
    RunLocked(engine, [&]() {
        auto result {OwnershipResult::None};
        CHECK(engine->TryLoadCritter(world.TravellerId, false, result));
        CHECK(result == OwnershipResult::Granted);
    });
    CHECK(network.FindOwnershipFaults() == "");

    // Its files are the only proof that its run is over, so nobody else goes on after its death
    network.Kill("Alpha");
    CHECK(HasReason(network.TryStart("Stranger"), "Another server runs with this Server.NodeName or has crashed in another directory"));
    network.Start("Twin");
    CHECK(network.FindOwnershipFaults() == "");
    network.Stop("Twin");

    // After a clean stop the node may move to another directory
    network.Start("Stranger");
    CHECK(network.FindOwnershipFaults() == "");
    network.Stop("Stranger");
    CHECK(network.IsNobodyLeft());
}

// Only one build works in a network at a time, and it never goes back
TEST_CASE("NodeBuildRules")
{
    auto make_other_resources {[]() {
        FileSystem resources {MakeServerTestResources()};
        auto change {safe_alloc::make_unique<BakerTests::MemoryDataSource>("ChangedResources")};
        change->AddFile("Changed.txt", {1, 2, 3});
        resources.AddCustomSource(std::move(change));
        return resources;
    }};

    TestNetwork network {};
    SmallWorld world {MakeSmallWorld(network, "Older")};
    BakerTests::OverrideSetting(network.GetSettings("Older")->Server.BuildNumber, int64_t {9});
    BakerTests::OverrideSetting(network.GetSettings("Alpha")->Server.BuildNumber, int64_t {10});
    BakerTests::OverrideSetting(network.GetSettings("Beta")->Server.BuildNumber, int64_t {10});
    BakerTests::OverrideSetting(network.GetSettings("Rebuilt")->Server.BuildNumber, int64_t {10});
    BakerTests::OverrideSetting(network.GetSettings("Newer")->Server.BuildNumber, int64_t {11});
    network.SetResources("Rebuilt", make_other_resources());
    network.SetResources("Newer", make_other_resources());

    auto alpha {network.Start("Alpha")};

    // The older one learns that it is of no use any more
    {
        LogRecorder log {};
        auto older {network.Launch("Older")};
        CHECK_FALSE(network.WaitForStart("Older"));
        CHECK(older->IsBuildOutdated());
        CHECK(older->GetSessionState() == ServerSessionState::Failed);
        network.Stop("Older");
        CHECK(log.Contains("Network runs a newer build"));
        CHECK_FALSE(network.IsRunOpen("Older"));
    }

    // The newer one waits until everybody has stopped, and so does one that only claims to be the same build
    for (string_view name : {"Newer", "Rebuilt"}) {
        CAPTURE(name);
        string startup_log {network.TryStart(name)};
        CHECK(HasReason(startup_log, name == "Newer" ? "Nodes of another build still have open runs" : "Nodes with the same build number but another executable or other resources still have open runs"));
        CHECK(HasReason(startup_log, "Alpha"));
        CHECK_FALSE(network.IsRunOpen(name));
    }

    // Nothing of this has touched the ones that work
    network.Start("Beta");
    RunLocked(alpha, [&]() {
        auto result {OwnershipResult::None};
        CHECK(alpha->TryLoadCritter(world.TravellerId, false, result));
        CHECK(result == OwnershipResult::Granted);
    });
    CHECK(network.FindOwnershipFaults() == "");
    network.Stop("Alpha");
    CHECK(HasReason(network.TryStart("Newer"), "Nodes of another build still have open runs"));
    network.Stop("Beta");

    // With nobody left another build of the same number comes in, and then the first one is the stranger
    network.Start("Rebuilt");
    CHECK(HasReason(network.TryStart("Alpha"), "Nodes with the same build number but another executable or other resources still have open runs"));
    network.Stop("Rebuilt");

    network.Start("Newer");
    CHECK(network.FindOwnershipFaults() == "");
    network.Stop("Newer");
    CHECK(HasReason(network.TryStart("Alpha"), "Network runs a newer build"));
    CHECK(network.IsNobodyLeft());
}

// A storage that is away at the stop keeps the run of the node open, because only its own log has the last changes. The next
// start brings them back
TEST_CASE("NodeReplaysItsLog")
{
    TestNetwork network {};
    SmallWorld world {MakeSmallWorld(network, "Alpha")};
    auto engine {network.Start("Alpha")};
    auto other {network.Start("Beta")};
    ident_t new_loc_id {};

    network.SetStorageAway("Alpha", true);
    RunCovered(engine, [&]() {
        auto loc {require_refcount_ptr(engine->EntityMngr.GetLocation(world.LocId))};
        engine->MapMngr.AddCritterToMap(CreateCritterWithItems(engine), loc->GetMaps().front(), mpos {30, 21}, mdir {}, ident_t {});
        new_loc_id = CreateStoredLocation(engine);
        require_refcount_ptr(engine->EntityMngr.GetCritter(world.NativeId))->SetScaleFactor(33);
    });

    network.Stop("Alpha");
    CHECK(network.IsRunOpen("Alpha"));
    CHECK(network.GetPartOwner(world.LocId) == "Alpha");
    CHECK(network.GetRecord("Locations", new_loc_id).Empty());
    CHECK(fs::file_size(network.GetLogPath("Alpha")).value_or(0) != 0);

    // The others keep their hands off until the log is back
    CHECK(TryLoadLocation(other, world.LocId) == OwnershipResult::OtherNode);

    network.SetStorageAway("Alpha", false);
    engine = network.Start("Alpha");
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(engine->EntityMngr.GetLocation(new_loc_id));
    CHECK(GetScaleFactor(engine, world.NativeId) == 33);
    CHECK(engine->EntityMngr.GetItemsCount() == 8);
    CHECK(fs::file_size(network.GetLogPath("Alpha")).value_or(0) == 0);

    network.Stop("Alpha");
    network.Stop("Beta");
    CHECK(network.IsNobodyLeft());
}

// A log that contradicts the storage waits for an operator. Until then everything that its node owned stays with it
TEST_CASE("NodeKeepsTheRunOfAnUnrestoredLog")
{
    TestNetwork network {};
    SmallWorld world {MakeSmallWorld(network, "Alpha")};
    auto engine {network.Start("Alpha")};

    auto other {network.Start("Beta")};

    network.SetStorageAway("Alpha", true);
    ident_t new_loc_id {RunCovered(engine, [&]() { return CreateStoredLocation(engine); })};
    network.Stop("Alpha");
    network.SetStorageAway("Alpha", false);

    optional<string> log {fs::read_file(network.GetLogPath("Alpha"))};
    REQUIRE(log);
    CHECK_FALSE(log->empty());

    // Somebody has made a record under an id that only this node could give
    AnyData::Document stranger {};
    stranger.Assign("_Proto", string {"Stranger"});
    network.PutRecord("Locations", new_loc_id, stranger);

    for (int32_t attempt {1}; attempt <= 2; attempt++) {
        CAPTURE(attempt);
        CHECK(HasReason(network.TryStart("Alpha"), "Pending database changes conflict with the stored records"));
        CHECK(network.IsRunOpen("Alpha"));
        CHECK(network.GetPartOwner(world.LocId) == "Alpha");
        CHECK(TryLoadLocation(other, world.LocId) == OwnershipResult::OtherNode);
        CHECK(fs::read_file(network.GetLogPath("Alpha")) == log);
    }

    network.EraseRecord("Locations", new_loc_id);
    engine = network.Start("Alpha");
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(engine->EntityMngr.GetLocation(world.LocId));
    CHECK(engine->EntityMngr.GetLocation(new_loc_id));

    network.Stop("Alpha");
    network.Stop("Beta");
    CHECK(network.IsNobodyLeft());
}

// The log of a server that has worked alone belongs to no run of the network, so a node can't tell what its changes are worth
TEST_CASE("NodeRefusesTheLogOfASingleServer")
{
    TestNetwork network {};
    SmallWorld world {MakeSmallWorld(network, "")};
    auto single {network.Start("")};

    network.SetStorageAway("", true);
    RunCovered(single, [&]() { require_refcount_ptr(single->EntityMngr.GetCritter(world.NativeId))->SetScaleFactor(33); });
    network.Stop("");
    network.SetStorageAway("", false);

    optional<string> log {fs::read_file(network.GetLogPath(""))};
    REQUIRE(log);
    CHECK_FALSE(log->empty());

    network.GetSettings("Alpha")->ApplyWritableRoot(network.GetDirectory(""));
    CHECK(HasReason(network.TryStart("Alpha"), "Recovery log was left by a server without Server.NodeName"));
    CHECK(fs::read_file(network.GetLogPath("")) == log);
    CHECK_FALSE(network.IsRunOpen("Alpha"));

    // The single server takes its changes back, and after it the network gets the whole world
    network.Start("");
    network.Stop("");
    auto engine {network.Start("Alpha")};
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(GetScaleFactor(engine, world.NativeId) == 33);
}

// Wherever a script ends a start, nothing of it has reached the storage, nothing is owned, and another node has the whole world
TEST_CASE("NodeFailedStartGivesEverythingBack")
{
    bool throws {GENERATE(false, true)};
    string_view place {GENERATE("OnInit", "OnStart")};
    CAPTURE(throws, place);

    TestNetwork network {};
    SmallWorld world {MakeSmallWorld(network, "Alpha")};
    size_t locations {network.GetIds("Locations").size()};
    bool was_claimed {};
    bool was_loaded {};

    network.SetPreparer("Alpha", [&](ptr<ServerEngine> engine) {
        auto fail {[throws]() -> Entity::EventResult {
            if (throws) {
                throw GenericException("Start of the test fails");
            }

            return Entity::EventResult::StopChain;
        }};

        Subscribe(engine->OnInit, [&, engine, fail](FuncCallData&) mutable {
            was_claimed = engine->ClaimRole("Trader") == OwnershipResult::Granted;
            return place == "OnInit" ? fail() : Entity::EventResult::ContinueChain;
        });
        Subscribe(engine->OnStart, [&, engine, fail](FuncCallData&) mutable {
            auto result {OwnershipResult::None};
            auto traveller {engine->TryLoadCritter(world.TravellerId, false, result)};
            was_loaded = traveller && engine->EntityMngr.GetLocation(world.LocId);

            if (traveller) {
                traveller->SetScaleFactor(33);
            }

            (void)CreateStoredLocation(engine);
            return fail();
        });
    });

    string startup_log {network.TryStart("Alpha")};
    CHECK(HasReason(startup_log, place == "OnInit" ? "Initialization script failed" : "Start script failed"));
    CHECK(was_claimed);
    CHECK(was_loaded == (place == "OnStart"));
    CHECK(network.IsNobodyLeft());
    CHECK(network.GetIds("Locations").size() == locations);

    auto other {network.Start("Beta")};
    CHECK(RunLocked(other, [&]() { return other->ClaimRole("Trader"); }) == OwnershipResult::Granted);
    CHECK(TryLoadCritter(other, world.TravellerId) == OwnershipResult::Granted);
    CHECK(GetScaleFactor(other, world.TravellerId) != 33);
    CHECK(other->EntityMngr.GetLocation(world.LocId));
    CHECK(network.FindOwnershipFaults() == "");
}

#if FO_ANGELSCRIPT_SCRIPTING
// The same for the scripts of a project, which end the start themselves
TEST_CASE("NodeFailedScriptStartGivesEverythingBack")
{
    auto mode {GENERATE(ServerTestScriptMode::StopOnInit, ServerTestScriptMode::ThrowOnInit)};
    CAPTURE(static_cast<int32_t>(mode));

    TestNetwork network {};
    SmallWorld world {MakeSmallWorld(network, "Alpha")};
    bool was_claimed {};

    network.SetResources("Alpha", MakeServerTestResources(mode));
    network.SetPreparer("Alpha", [&](ptr<ServerEngine> engine) {
        Subscribe(engine->OnInit, [&, engine](FuncCallData&) mutable {
            was_claimed = engine->ClaimRole("Trader") == OwnershipResult::Granted;
            return Entity::EventResult::ContinueChain;
        });
    });

    CHECK(HasReason(network.TryStart("Alpha"), "Initialization script failed"));
    CHECK(was_claimed);
    CHECK(network.IsNobodyLeft());

    auto other {network.Start("Beta")};
    CHECK(other->EntityMngr.GetLocation(world.LocId));
    CHECK(network.FindOwnershipFaults() == "");
}
#endif

// A node that other nodes could never see would have the whole world for itself
TEST_CASE("NodeNeedsASharedStorage")
{
    TestNetwork network {};
    auto settings {network.GetSettings("Alpha")};
    vector<string> private_storages {"Memory"};

#if FO_DATABASE_JSON
    private_storages.emplace_back("JSON Storage");
    private_storages.emplace_back(strex("JSON {}", strex(network.GetDirectory("Alpha")).combine_path("Json")).str());
#endif
#if FO_DATABASE_SQLITE
    private_storages.emplace_back("SQLite Storage");
#endif

    for (const string& storage : private_storages) {
        CAPTURE(storage);
        BakerTests::OverrideSetting(settings->Server.DbStorage, storage);
        CHECK(HasReason(network.TryStart("Alpha"), "Node of a network needs a database that several servers can open, SQLite by an absolute path"));
    }

#if FO_DATABASE_SQLITE
    BakerTests::OverrideSetting(settings->Server.DbStorage, strex("SQLite {}", strex(network.GetDirectory("Alpha")).combine_path("Shared")).str());
    network.Start("Alpha");
    CHECK(network.Stop("Alpha") == ServerSessionState::Stopped);
    network.Start("Alpha");
#endif
}

// Settings that would do harm later are refused before the node has touched anything
TEST_CASE("NodeRefusesWrongSettings")
{
    int32_t writes {};
    TestNetwork network {};
    MakeSmallWorld(network, "Alpha");

    // Its name is the key of the records and a part of the file names
    auto settings {network.GetSettings("Alpha")};
    network.SetWriteHook("Alpha", [&writes](const_span<DataBaseWrite>) {
        writes++;
        return DataBaseMemory::WriteFate::Apply;
    });
    auto check_refused {[&](string_view reason) {
        CAPTURE(reason);
        CHECK(HasReason(network.TryStart("Alpha"), reason));
        CHECK(writes == 0);
        CHECK(network.IsNobodyLeft());
    }};

    for (const string& name : {string {"Al/pha"}, string {"Al pha"}, string {"Al.pha"}, string {"..\\Alpha"}, string(65, 'a')}) {
        CAPTURE(name);
        BakerTests::OverrideSetting(settings->Server.NodeName, name);
        check_refused("Node name may have only latin letters, digits, '-' and '_', 64 at most");
    }

    BakerTests::OverrideSetting(settings->Server.NodeName, string {"Alpha"});

    BakerTests::OverrideSetting(settings->DataBase.MongoEscapeChar, string {"p"});
    check_refused("DataBase.MongoEscapeChar can't be '/' or a character of the node name");
    BakerTests::OverrideSetting(settings->DataBase.MongoEscapeChar, string {"/"});
    check_refused("DataBase.MongoEscapeChar can't be '/' or a character of the node name");
    BakerTests::OverrideSetting(settings->DataBase.MongoEscapeChar, string {"$"});

    BakerTests::OverrideSetting(settings->Server.BuildNumber, int64_t {-1});
    check_refused("Build number of the server is negative");
    BakerTests::OverrideSetting(settings->Server.BuildNumber, int64_t {0});

    // Nobody would read the last changes of the run before
    REQUIRE(fs::write_file(network.GetLogPath("Alpha"), "insert Game 1 {}\n"));
    BakerTests::OverrideSetting(settings->DataBase.OpLogEnabled, false);
    check_refused("Recovery log has changes of an earlier start, but DataBase.OpLogEnabled is off");
    REQUIRE(fs::remove_file(network.GetLogPath("Alpha")));

    // Without a log to lose there is nothing wrong with this
    network.Start("Alpha");
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.Stop("Alpha") == ServerSessionState::Stopped);
    CHECK(network.IsNobodyLeft());
}

// A snapshot has the whole world, and no node has it
TEST_CASE("NodeHasNoSnapshots")
{
    TestNetwork network {};
    MakeSmallWorld(network, "Alpha");
    CHECK_THROWS_WITH(safe_alloc::make_refcounted<ServerEngine>(network.GetSettings("Alpha"), MakeServerTestResources(), ServerSnapshotRestore {}), Catch::Matchers::ContainsSubstring("Snapshot can't be restored into a server network"));
    CHECK(network.IsNobodyLeft());

    auto engine {network.Start("Alpha")};
    CHECK_THROWS_WITH(engine->CreateSnapshot(timespan {std::chrono::seconds {60}}), Catch::Matchers::ContainsSubstring("Snapshot of one node is not a snapshot of the network"));

    // The node goes on
    ident_t loc_id {RunLocked(engine, [&]() { return CreateStoredLocation(engine); })};
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetPartOwner(loc_id) == "Alpha");
}

// By the time of a second stop others may have taken what the server had
TEST_CASE("SecondShutdownChangesNothing")
{
    string name {GENERATE("", "Alpha")};
    CAPTURE(name);

    std::atomic_int32_t writes {};
    TestNetwork network {};
    SmallWorld world {MakeSmallWorld(network, name)};
    network.SetWriteHook(name, [&writes](const_span<DataBaseWrite>) {
        ++writes;
        return DataBaseMemory::WriteFate::Apply;
    });

    auto engine {network.Start(name)};
    engine->Shutdown();
    CHECK(engine->GetSessionState() == ServerSessionState::Stopped);
    CHECK(network.IsNobodyLeft());

    int32_t writes_of_life {writes};
    size_t requests_of_life {engine->DbStorage.GetDbRequestsTotal()};
    CHECK(writes_of_life != 0);

    if (!name.empty()) {
        CHECK(network.Start("Beta")->EntityMngr.GetLocation(world.LocId));
    }

    engine->Shutdown();
    CHECK(engine->GetSessionState() == ServerSessionState::Stopped);
    CHECK(writes == writes_of_life);
    CHECK(engine->DbStorage.GetDbRequestsTotal() == requests_of_life);

    network.Stop(name);
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetPartOwner(world.LocId) == (name.empty() ? "" : "Beta"));
}

// Scripts have the last word. What they still write is saved, and an exception of them holds nothing back
TEST_CASE("ServerStopsAfterAnExceptionInOnFinish")
{
    string name {GENERATE("", "Alpha")};
    CAPTURE(name);

    TestNetwork network {};
    SmallWorld world {MakeSmallWorld(network, name)};
    int32_t finishes {};

    network.SetPreparer(name, [&](ptr<ServerEngine> engine) {
        Subscribe(engine->OnFinish, [&, engine](FuncCallData&) mutable -> Entity::EventResult {
            finishes++;
            FindCritter(engine, world.NativeId)->SetScaleFactor(9);
            throw GenericException("Last handler fails");
        });
    });
    network.Start(name);
    CHECK(network.Stop(name) == ServerSessionState::Stopped);
    CHECK(finishes == 1);
    CHECK(network.IsNobodyLeft());

    network.SetPreparer(name, {});
    auto next {network.Start(name.empty() ? name : string {"Beta"})};
    CHECK(GetScaleFactor(next, world.NativeId) == 9);
    CHECK(network.FindOwnershipFaults() == "");
}

// The last change of a node is on its way for as long as it likes, and its run stays open until then. Otherwise somebody else would
// get the old state, and the change would come afterwards
TEST_CASE("NodeEndsItsRunAfterItsLastChange")
{
    TestNetwork network {};
    SmallWorld world {MakeSmallWorld(network, "Alpha")};
    network.SetPreparer("Alpha", [&](ptr<ServerEngine> engine) {
        Subscribe(engine->OnFinish, [&, engine](FuncCallData&) mutable {
            FindCritter(engine, world.NativeId)->SetScaleFactor(9);
            return Entity::EventResult::ContinueChain;
        });
    });
    network.Start("Alpha");
    auto other {network.Start("Beta")};

    StorageGate last_change {};
    last_change.HoldWrite(network, "Alpha", [&world](const DataBaseWrite& write) { return write.RecordId == DataBaseKey {world.NativeId}; });
    LogRecorder log {};
    auto stop {std::async(std::launch::async, [&network]() { return network.Stop("Alpha"); })};
    auto let_node_go {scope_exit([&last_change]() noexcept { last_change.Open(); })};
    REQUIRE(last_change.WaitForArrival());
    CHECK(WaitUntil([&log]() { return log.Contains("Shutdown stage: DbStorage.WaitCommitChanges"); }));

    CHECK(network.IsRunOpen("Alpha"));
    CHECK(TryLoadLocation(other, world.LocId) == OwnershipResult::OtherNode);
    last_change.Open();

    CHECK(stop.get() == ServerSessionState::Stopped);
    CHECK_FALSE(network.IsRunOpen("Alpha"));
    CHECK(TryLoadLocation(other, world.LocId) == OwnershipResult::Granted);
    CHECK(GetScaleFactor(other, world.NativeId) == 9);
    CHECK(network.FindOwnershipFaults() == "");
}

// Whoever looks at a node sees who it is and what it has, and a single server says nothing about a network
TEST_CASE("NodeStatusIsVisible")
{
    TestNetwork network {};
    SmallWorld world {MakeSmallWorld(network, "")};
    vector<string> rows {"Node name: ", "Network: ", "Node run: ", "Node build: ", "Owned parts: ", "Owned roles: ", "Waiting releases: "};
    auto get_health {[](ptr<ServerEngine> engine) { return RunLocked(engine, [&]() { return engine->GetHealthInfo(); }); }};

    {
        auto single {network.Start("")};
        CHECK(RunLocked(single, [&]() { return single->ClaimRole("Trader"); }) == OwnershipResult::Granted);
        string health {get_health(single)};

        for (const string& row : rows) {
            CAPTURE(row);
            CHECK_FALSE(health.contains(strex("\n{}", row).str()));
        }

        network.Stop("");
    }

    BakerTests::OverrideSetting(network.GetSettings("Alpha")->Server.BuildNumber, int64_t {7});
    network.SetPreparer("Alpha", [&world](ptr<ServerEngine> engine) { PlayStart(engine, world); });
    auto engine {network.Start("Alpha")};
    CHECK(RunLocked(engine, [&]() { return engine->ClaimRole("Guard"); }) == OwnershipResult::Granted);
    REQUIRE(WaitForRest(engine));

    AnyData::Document network_doc {network.GetRecord("NetworkState", string(NETWORK_RECORD_KEY))};
    optional<NetworkRecord> record {ParseNetworkRecord(network_doc)};
    REQUIRE(record);
    CHECK_FALSE(record->Id.empty());
    CHECK_FALSE(record->Fingerprint.empty());

    string health {get_health(engine)};
    CAPTURE(health);
    vector<string> values {"Alpha", record->Id, strex("{}", record->Nodes.at("Alpha").Run).str(), strex("7 {}", record->Fingerprint).str(), "2", "Guard, Trader", "0"};
    REQUIRE(values.size() == rows.size());

    for (size_t i {0}; i < rows.size(); i++) {
        CHECK(health.contains(strex("\n{}{}\n", rows[i], values[i]).str()));
    }
}

#if FO_HAVE_AGENT_SERVER
// The same for a program that asks
TEST_CASE("NodeStatusIsVisibleForAgents")
{
    string name {GENERATE("", "Alpha")};
    CAPTURE(name);

    TestNetwork network {};
    SmallWorld world {MakeSmallWorld(network, name)};
    network.SetPreparer(name, [&world](ptr<ServerEngine> engine) { PlayStart(engine, world); });
    BakerTests::OverrideSetting(network.GetSettings(name)->Agent.Enabled, true);
    BakerTests::OverrideSetting(network.GetSettings(name)->Server.BuildNumber, int64_t {7});
    auto engine {network.Start(name)};
    REQUIRE(WaitForRest(engine));

    nptr<AgentHost> host {engine->GetAgentHost()};
    REQUIRE(host);

    AgentHostTests::AgentTestClient client {host->GetPort()};
    (void)AgentHostTests::GetAgentTestResult(client.Initialize());

    // Made anew every second, and the first one may be older than the start
    nlohmann::json stats {};
    auto read_stats {[&]() {
        stats = AgentHostTests::GetAgentTestResult(client.Call("tools/call", {{"name", "server.status"}, {"arguments", nlohmann::json::object()}}))["result"]["stats"];
        return !stats.is_null() && stats["critters"] == 2 && stats["locations"] == 1;
    }};
    REQUIRE(WaitUntil(read_stats));

    if (name.empty()) {
        CHECK_FALSE(stats.contains("node"));
        return;
    }

    REQUIRE(WaitUntil([&]() { return read_stats() && stats["node"]["waitingReleases"] == 0; }));

    optional<NetworkRecord> record {ParseNetworkRecord(network.GetRecord("NetworkState", string(NETWORK_RECORD_KEY)))};
    REQUIRE(record);

    nlohmann::json expected {};
    expected["name"] = "Alpha";
    expected["network"] = record->Id;
    expected["run"] = record->Nodes.at("Alpha").Run;
    expected["build"] = 7;
    expected["fingerprint"] = record->Fingerprint;
    expected["parts"] = 2;
    expected["roles"] = {"Trader"};
    expected["waitingReleases"] = 0;
    CHECK(stats["node"].dump() == expected.dump());
}
#endif

// A server without a node name would take every part for its own. It leaves before it has changed or told anybody anything,
// whether a node is there or not
TEST_CASE("SingleServerRefusesTheDatabaseOfANetwork")
{
    std::atomic_int32_t writes {};
    std::atomic_int32_t events {};
    TestNetwork network {};

    // The world is older than the network, and this server has worked with it until the first node came
    SmallWorld world {MakeSmallWorld(network, "")};
    network.SetWriteHook("", [&writes](const_span<DataBaseWrite>) {
        ++writes;
        return DataBaseMemory::WriteFate::Apply;
    });
    network.SetPreparer("", [&events](ptr<ServerEngine> engine) {
        auto count {[&events](FuncCallData&) {
            ++events;
            return Entity::EventResult::ContinueChain;
        }};
        Subscribe(engine->OnInit, count);
        Subscribe(engine->OnGenerateWorld, count);
        Subscribe(engine->OnLocationInit, count);
        Subscribe(engine->OnStart, count);
    });

    network.Start("Alpha");
    CHECK(HasReason(network.TryStart(""), "Database belongs to a server network, Server.NodeName is required"));
    CHECK(network.FindOwnershipFaults() == "");

    network.Stop("Alpha");
    CHECK(HasReason(network.TryStart(""), "Database belongs to a server network, Server.NodeName is required"));
    CHECK(writes == 0);
    CHECK(events == 0);

    CHECK(network.Start("Beta")->EntityMngr.GetLocation(world.LocId));
}

#if FO_HAVE_ASIO
// The port of the server belongs to somebody else for longer than anybody wants to wait
TEST_CASE("ServerStopsWhileAListenerWaits")
{
    string name {GENERATE("", "Alpha")};
    CAPTURE(name);

    tcp_server other_server {};
    REQUIRE(other_server.listen("0.0.0.0", 0));

    TestNetwork network {};
    MakeSmallWorld(network, name);
    auto settings {network.GetSettings(name)};
    BakerTests::OverrideSetting(settings->ServerNetwork.DisableNetworking, false);
    BakerTests::OverrideSetting(settings->Network.ServerPort, int32_t {other_server.local_port()});
    BakerTests::OverrideSetting(settings->Network.WebSocketPort, int32_t {0}); // Any free one
    BakerTests::OverrideSetting(settings->ServerNetwork.ListenRetryTime, int32_t {600000});
    BakerTests::OverrideSetting(settings->ServerNetwork.ListenRetryDelay, int32_t {600000});

    LogRecorder log {};
    auto engine {network.Launch(name)};
    REQUIRE(WaitUntil([&log]() { return log.Contains("Listener TCP did not start on attempt 1, retrying in 600000 ms"); }));
    CHECK(engine->GetSessionState() == ServerSessionState::Starting);

    nanotime stop_time {nanotime::now()};
    CHECK(network.Stop(name) == ServerSessionState::Stopped);
    CHECK(nanotime::now() - stop_time < timespan {std::chrono::minutes {5}});
    CHECK_FALSE(log.Contains("Listener TCP did not start on attempt 2"));
    CHECK(network.IsNobodyLeft());

    // With its port free the server starts as ever
    other_server.close();
    network.Start(name);
}
#endif

// Only one node makes a new world, and the others come in when it is ready. A node that dies meanwhile has left nothing but
// its claim, so it is the one that makes the world after all
TEST_CASE("OneNodeGeneratesTheWorld")
{
    std::atomic_int32_t generations {};
    std::atomic_bool is_generating {};
    std::atomic_bool may_go_on {};

    TestNetwork network {};
    auto prepare {[&](ptr<ServerEngine> engine) {
        Subscribe(engine->OnGenerateWorld, [&, engine](FuncCallData&) mutable {
            ++generations;
            (void)CreateStoredLocation(engine);
            is_generating = true;
            (void)WaitUntil([&]() { return may_go_on.load(); });
            return Entity::EventResult::ContinueChain;
        });
    }};
    network.SetPreparer("Alpha", prepare);
    network.SetPreparer("Beta", prepare);

    // Its last hour comes in the middle of the generation
    network.Launch("Alpha");
    REQUIRE(WaitUntil([&]() { return is_generating.load(); }));
    CHECK(HasReason(network.TryStart("Beta"), "World is being generated by another node, start again when it is ready\n- Alpha"));
    network.MarkDead("Alpha");
    may_go_on = true;
    network.Stop("Alpha");
    CHECK(generations == 1);
    CHECK(network.GetOwners() == map<string, string> {{"_WorldGeneration", "Alpha"}});
    CHECK(network.GetIds("Game").empty());
    CHECK(network.GetIds("Locations").empty());
    CHECK(HasReason(network.TryStart("Beta"), "World is being generated by another node, start again when it is ready\n- Alpha"));

    network.Start("Alpha");
    CHECK(generations == 2);
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetIds("Locations").size() == 1);

    // From now on the world is there for everybody
    auto beta {network.Start("Beta")};
    CHECK(beta->EntityMngr.GetLocationsCount() == 0);
    network.Stop("Alpha");
    network.Stop("Beta");
    beta = network.Start("Beta");
    CHECK(beta->EntityMngr.GetLocationsCount() == 1);
    CHECK(generations == 2);
    CHECK(network.FindOwnershipFaults() == "");
}

// The same at any change of the first start. The storage takes this small world as one change, so either it is not there and its
// maker makes it once more, or it is whole
TEST_CASE("WorldGenerationSurvivesDeathAtEveryWrite")
{
    int32_t deaths {};
    int32_t repeated {};

    for (int32_t number {1}; number <= MAX_WRITES; number++) {
        CAPTURE(number);
        std::atomic_int32_t generations {};
        TestNetwork network {};

        for (string_view name : {"Alpha", "Beta"}) {
            network.SetPreparer(name, [&generations](ptr<ServerEngine> engine) {
                Subscribe(engine->OnGenerateWorld, [&generations, engine](FuncCallData&) mutable {
                    ++generations;
                    auto loc {CreateTestLocation(engine)};
                    engine->MapMngr.AddCritterToMap(CreateCritterWithItems(engine), loc->GetMaps().front(), mpos {20, 21}, mdir {}, ident_t {});
                    engine->EntityMngr.MakePersistent(loc, true, true);
                    return Entity::EventResult::ContinueChain;
                });
            });
        }

        network.DieAtWrite("Alpha", number);
        network.Launch("Alpha");
        CHECK(network.WaitForStart("Alpha"));
        network.Stop("Alpha");
        CHECK(generations == 1);

        if (!network.HasDied("Alpha")) {
            break;
        }

        deaths++;
        bool world_exists {!network.GetIds("Game").empty()};
        CHECK(network.GetIds("Locations").size() == (world_exists ? 1 : 0));
        CHECK(network.GetIds("Critters").size() == (world_exists ? 1 : 0));
        CHECK(network.GetIds("Items").size() == (world_exists ? 4 : 0));

        // Another node never makes a second world
        string beta_log {network.TryStart("Beta")};
        CHECK((beta_log.empty() || HasReason(beta_log, "World is being generated by another node, start again when it is ready\n- Alpha")));

        if (beta_log.empty()) {
            network.Stop("Beta");
        }

        network.Start("Alpha");
        CHECK(network.FindOwnershipFaults() == "");
        CHECK(network.GetIds("Locations").size() == 1);
        CHECK(network.GetEngine("Alpha")->EntityMngr.GetLocationsCount() == 1);
        CHECK(network.GetEngine("Alpha")->EntityMngr.GetItemsCount() == 4);
        CHECK(generations == (world_exists ? 1 : 2));
        repeated += world_exists ? 0 : 1;
        network.Stop("Alpha");
        CHECK(network.IsNobodyLeft());
    }

    // The death comes at least once before the first record of the world, and at least once after the last one
    CHECK(repeated >= 1);
    CHECK(deaths > repeated);
    CHECK(deaths < MAX_WRITES);
}

// One node waits at any change of its start while the other one comes from the beginning to the end of its own
TEST_CASE("TwoNodesGenerateOneWorld")
{
    int32_t refusals {};
    int32_t rounds {};

    for (int32_t number {1}; number <= MAX_WRITES; number++) {
        CAPTURE(number);
        std::atomic_int32_t generations {};
        std::atomic_int32_t writes {};
        std::atomic_bool is_held {};
        std::atomic_bool may_go_on {};
        TestNetwork network {};

        for (string_view name : {"Alpha", "Beta"}) {
            network.SetPreparer(name, [&generations](ptr<ServerEngine> engine) {
                Subscribe(engine->OnGenerateWorld, [&generations, engine](FuncCallData&) mutable {
                    ++generations;
                    (void)CreateStoredLocation(engine);
                    return Entity::EventResult::ContinueChain;
                });
            });
        }

        network.SetWriteHook("Alpha", [&, number](const_span<DataBaseWrite> batch) {
            if (!batch.empty() && ++writes == number) {
                is_held = true;
                (void)WaitUntil([&]() { return may_go_on.load(); });
            }

            return DataBaseMemory::WriteFate::Apply;
        });

        auto alpha {network.Launch("Alpha")};
        REQUIRE(WaitUntil([&]() { return is_held || alpha->IsStarted() || alpha->IsStartingError(); }));
        string beta_log {network.TryStart("Beta")};
        // The right to generate the world goes back a little later than the end of the start
        CHECK((!beta_log.empty() || WaitUntil([&]() { return network.HoldsWhatItOwns("Beta"); })));
        may_go_on = true;
        CHECK(network.WaitForStart("Alpha"));
        CHECK((beta_log.empty() || HasReason(beta_log, "World is being generated by another node, start again when it is ready\n- Alpha")));
        CHECK(generations == 1);
        CHECK(network.GetIds("Locations").size() == 1);
        CHECK(network.FindOwnershipFaults() == "");
        refusals += beta_log.empty() ? 0 : 1;

        if (!is_held) {
            break;
        }

        rounds++;
    }

    CHECK(refusals >= 1);
    CHECK(rounds > refusals);
    CHECK(rounds < MAX_WRITES);
}

// Another node looks for the world at the wrong moment. It never takes the beginning of the world for the whole one, and never
// makes a second one
TEST_CASE("NodeTakesAWorldOnlyAsAWhole")
{
    std::atomic_int32_t generations {};
    TestNetwork network {};
    StorageGate world_gate {};
    StorageGate look_gate {};

    for (string_view name : {"Alpha", "Beta"}) {
        BakerTests::OverrideSetting(network.GetSettings(name)->DataBase.CommitBatchSize, int32_t {1});
        network.SetPreparer(name, [&generations](ptr<ServerEngine> engine) {
            Subscribe(engine->OnGenerateWorld, [&generations, engine](FuncCallData&) mutable {
                ++generations;
                (void)CreateStoredLocation(engine);
                return Entity::EventResult::ContinueChain;
            });
        });
    }

    SECTION("AfterItsFirstRecord")
    {
        LogRecorder log {};
        look_gate.HoldRead(network, "Beta", "Game", ident_t {1});
        world_gate.HoldWrite(network, "Alpha", [](const DataBaseWrite& write) { return write.CollectionName.as_str() == "Locations"; });
        network.Launch("Beta");
        REQUIRE(look_gate.WaitForArrival());
        network.Launch("Alpha");
        REQUIRE(world_gate.WaitForArrival());
        CHECK(network.GetIds("Game").size() == 1);
        CHECK(network.GetIds("Locations").empty());

        look_gate.Open();
        CHECK_FALSE(network.WaitForStart("Beta"));
        CHECK(log.Contains("World is being generated by another node, start again when it is ready\n- Alpha"));
        network.Stop("Beta");
        world_gate.Open();
        CHECK(network.WaitForStart("Alpha"));
    }

    SECTION("AfterALookAtNothing")
    {
        look_gate.HoldRead(network, "Beta", ROLES_COLLECTION, string("_WorldGeneration"));
        network.Launch("Beta");
        REQUIRE(look_gate.WaitForArrival());
        CHECK(network.GetIds("Game").empty());
        network.Start("Alpha");
        look_gate.Open();
        CHECK(network.WaitForStart("Beta"));
    }

    CHECK(generations == 1);
    CHECK(network.GetIds("Locations").size() == 1);
    CHECK(network.FindOwnershipFaults() == "");
}

FO_END_NAMESPACE
