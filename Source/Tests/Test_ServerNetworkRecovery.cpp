// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "MetadataBaker.h"
#include "Test_ServerNetworkHelpers.h"

FO_BEGIN_NAMESPACE

using namespace ServerEngineTests;
using namespace ServerNetworkTests;

namespace
{
#if FO_ANGELSCRIPT_SCRIPTING
    // The declarations and the code of a project, baked once for any number of servers
    class ScriptResources final
    {
    public:
        explicit ScriptResources(string_view script)
        {
            BakerTests::TestRig rig {};
            rig.AddSourceFile("Scripts/World.fos", script);
            MetadataBaker metadata_baker {rig.MakeContext("Metadata")};
            metadata_baker.BakeFiles(rig.GetAllSourceFiles(), "");
            _metadata = rig.Outputs.at("Metadata.fometa-server");

            auto metadata_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("WorldMetadata")};
            metadata_source->AddFile("Metadata.fometa-server", _metadata);
            FileSystem metadata_files {};
            metadata_files.AddCustomSource(std::move(metadata_source));
            BakerServerEngine baker_engine {metadata_files};

            _bytecode = BakerTests::CompileInlineScripts(&baker_engine, "WorldScripts", {{"Scripts/World.fos", string {script}}}, [](string_view message) {
                if (strex(message).lower().str().find("error") != string::npos) {
                    throw ScriptSystemException(message);
                }
            });
        }

        [[nodiscard]] auto MakeFiles() const -> FileSystem
        {
            return MakeServerTestResourcesWithScript("WorldScripts.fos-bin-server", [this](const FileSystem&) { return _bytecode; }, _metadata);
        }

    private:
        vector<uint8_t> _metadata {};
        vector<uint8_t> _bytecode {};
    };

    constexpr size_t WORLD_LOCATIONS {3};
    constexpr string_view WORLD_SCRIPT {R"(
namespace World
{

[[ModuleInit]]
void Subscribe()
{
    Game.OnGenerateWorld.Subscribe(OnGenerateWorld);
}

[[Event]]
void OnGenerateWorld()
{
    hstring[] mapPids = {"UnitTestMap".hstr()};

    for (int i = 0; i < 3; i++) {
        Location loc = Game.CreateLocation("UnitTestLocation".hstr(), mapPids);
        loc.MakePersistent(true);
    }
}

}
)"};
#endif

    auto CreateStoredCritter(ptr<ServerEngine> engine, int32_t look_distance) -> ident_t
    {
        ident_t cr_id {RunLocked(engine, [&]() {
            auto cr {engine->CreateCritter(engine->Hashes.to_hashed_string("UnitTestRat"), false)};
            engine->EntityMngr.MakePersistent(cr, true, true);
            cr->SetLookDistance(look_distance);
            return cr->GetId();
        })};
        REQUIRE(engine->DbStorage.WaitCommitChanges());
        return cr_id;
    }

    void SetLookDistance(ptr<ServerEngine> engine, ident_t cr_id, int32_t look_distance)
    {
        RunLocked(engine, [&]() {
            auto cr {require_refcount_ptr(engine->EntityMngr.GetCritter(cr_id))};
            engine->RequireCurrentSyncContext()->SyncEntity(cr);
            cr->SetLookDistance(look_distance);
        });
    }

    auto FailEveryWrite(const_span<DataBaseWrite>) -> DataBaseMemory::WriteFate
    {
        return DataBaseMemory::WriteFate::Fail;
    }
}

// The nodes have changed the same records since, so the old recovery log of the single server must not reach the database
TEST_CASE("ServerNetworkRefusedSingleServerWritesNothing")
{
    bool is_killed {GENERATE(true, false)};
    CAPTURE(is_killed);
    constexpr int32_t CRITTERS_COUNT {300};

    TestNetwork network {};
    auto single {network.Start("")};
    vector<ident_t> cr_ids {};

    for (int32_t i {0}; i < CRITTERS_COUNT; i++) {
        cr_ids.emplace_back(CreateStoredCritter(single, 1));
    }

    // The database goes away, so the last changes of the single server stay in its log
    network.SetWriteHook("", FailEveryWrite);

    for (ident_t cr_id : cr_ids) {
        SetLookDistance(single, cr_id, 2);
    }

    string log_path {fs::make_writable_path(network.GetDirectory(""), network.GetSettings("")->DataBase.OpLogPath)};
    optional<string> log {};
    size_t logged_changes {};

    while (logged_changes < cr_ids.size()) {
        log = fs::read_file(log_path);
        REQUIRE(log);
        logged_changes = numeric_cast<size_t>(std::ranges::count(*log, '\n'));
        coarse_sleep(std::chrono::milliseconds {1});
    }

    network.Stop("");
    network.SetWriteHook("", {});

    // The log of a killed server has no time of a clean stop at its end
    if (is_killed) {
        REQUIRE(fs::write_file(log_path, *log));
    }

    log = fs::read_file(log_path);

    // The first node takes the world over and changes the same critter
    auto node {network.Start("Alpha")};
    RunLocked(node, [&]() {
        auto result {OwnershipResult::None};
        auto cr {node->TryLoadCritter(cr_ids.front(), false, result)};
        REQUIRE(result == OwnershipResult::Granted);
        cr->SetLookDistance(3);
    });
    REQUIRE(node->DbStorage.WaitCommitChanges());
    network.Stop("Alpha");
    REQUIRE(network.GetRecord("Critters", cr_ids.front())["LookDistance"].AsInt64() == 3);

    string startup_error {network.TryStart("")};
    CAPTURE(startup_error);
    CHECK(startup_error.find("Database belongs to a server network") != string::npos);
    CHECK(network.GetRecord("Critters", cr_ids.front())["LookDistance"].AsInt64() == 3);
    CHECK(fs::read_file(log_path) == log);
}

// A single server that has crashed before it becomes a node has to save its last changes itself
TEST_CASE("ServerNetworkLogOfASingleServerIsNamed")
{
    TestNetwork network {};
    ident_t cr_id {CreateStoredCritter(network.Start(""), 1)};
    network.SetWriteHook("", FailEveryWrite);
    SetLookDistance(network.GetEngine(""), cr_id, 2);
    network.Stop("");
    network.SetWriteHook("", {});
    REQUIRE(network.GetRecord("Critters", cr_id)["LookDistance"].AsInt64() == 1);

    network.GetSettings("Alpha")->ApplyWritableRoot(network.GetDirectory(""));
    string startup_error {network.TryStart("Alpha")};
    CAPTURE(startup_error);
    CHECK(startup_error.find("left by a server without Server.NodeName") != string::npos);
    CHECK(startup_error.find(network.GetDirectory("")) != string::npos);

    (void)network.Start("");
    network.Stop("");
    CHECK(network.GetRecord("Critters", cr_id)["LookDistance"].AsInt64() == 2);
    (void)network.Start("Alpha");
}

// The log of a node whose database was cleared is no log of a single server, which would write it into the new database
TEST_CASE("ServerNetworkLogOfAClearedNetworkIsNamed")
{
    TestNetwork cleared {};
    ident_t cr_id {CreateStoredCritter(cleared.Start("Alpha"), 1)};
    cleared.SetWriteHook("Alpha", FailEveryWrite);
    SetLookDistance(cleared.GetEngine("Alpha"), cr_id, 2);
    cleared.Stop("Alpha");

    TestNetwork network {};
    network.GetSettings("Alpha")->ApplyWritableRoot(cleared.GetDirectory("Alpha"));
    string startup_error {network.TryStart("Alpha")};
    CAPTURE(startup_error);
    CHECK(startup_error.find("Recovery log belongs to a run that is over") != string::npos);
    CHECK(startup_error.find("without Server.NodeName") == string::npos);
}

// The run stays open for the changes in its recovery log, and the operator learns the way out
TEST_CASE("ServerNetworkRefusedBuildSaysWhatItHasDone")
{
    TestNetwork network {};
    auto first {network.Start("Alpha")};
    (void)network.Start("Beta");
    ident_t cr_id {CreateStoredCritter(first, 1)};

    network.SetWriteHook("Alpha", FailEveryWrite);
    SetLookDistance(first, cr_id, 2);
    network.Stop("Alpha");
    network.SetWriteHook("Alpha", {});
    REQUIRE(network.IsRunOpen("Alpha"));

    BakerTests::OverrideSetting(network.GetSettings("Alpha")->Server.BuildNumber, int64_t {2});
    string startup_error {network.TryStart("Alpha")};
    CAPTURE(startup_error);
    CHECK(startup_error.find("Nodes of another build still have open runs") != string::npos);
    CHECK(startup_error.find("closed its ended run") == string::npos);
    CHECK(startup_error.find("start it once more with the earlier build to save them") != string::npos);
    CHECK(network.IsRunOpen("Alpha"));
}

// The same build number with other resources: the message shows what differs
TEST_CASE("ServerNetworkRefusedFingerprintIsNamed")
{
    TestNetwork network {};
    auto other_files {safe_alloc::make_unique<BakerTests::MemoryDataSource>("OtherFiles")};
    other_files->AddFile("Other.txt", vector<uint8_t> {1, 2, 3});
    FileSystem other_resources {MakeServerTestResources()};
    other_resources.AddCustomSource(std::move(other_files));
    network.SetResources("Beta", other_resources);

    auto first {network.Start("Alpha")};
    string startup_error {network.TryStart("Beta")};
    CAPTURE(startup_error);
    CHECK(startup_error.find("Nodes with the same build number but another executable or other resources still have open runs") != string::npos);
    CHECK(startup_error.find(first->Node.GetStatus().Fingerprint) != string::npos);
}

// The answer sends the reader to the log, so the log has the reason
TEST_CASE("ServerNetworkBrokenRoleRecordIsLogged")
{
    TestNetwork network {};
    auto node {network.Start("Alpha")};
    AnyData::Document broken_claim {};
    broken_claim.Assign("Node", int64_t {5});
    REQUIRE(network.GetObserver()->TryInsert(node->RolesCollectionName, string {"Harbor"}, broken_claim));

    LogRecorder log {};
    OwnershipResult result {RunLocked(node, [&]() { return node->ClaimRole("Harbor"); })};
    CAPTURE(log.GetText());
    CHECK(result == OwnershipResult::Unavailable);
    CHECK(log.Contains("Harbor"));
    CHECK(log.Contains("broken"));
}

#if FO_DATABASE_SQLITE
// A location that a migration rule drops at every start keeps its record, and a snapshot carries it
TEST_CASE("SingleServerMakesASnapshotWithADroppedLocation")
{
    TestNetwork network {[]() { return MakeServerTestResources(ServerTestScriptMode::Default, BakerTests::MakeMetadataBlob({{"MigrationRule", {{"Proto", "Location", "Remove", "RetiredLocation"}}}})); }};
    BakerTests::OverrideSetting(network.GetSettings("")->Server.DbStorage, strex("SQLite {}", strex(network.GetDirectory("")).combine_path("World")).str());

    auto server {network.Start("")};
    hstring locations {server->Hashes.to_hashed_string("Locations")};
    ident_t loc_id {RunLocked(server, [&]() {
        auto loc {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("UnitTestLocation"))};
        server->EntityMngr.MakePersistent(loc, true, true);
        return loc->GetId();
    })};
    server->DbStorage.Update(locations, loc_id, "_Proto", string {"RetiredLocation"});
    network.Stop("");

    server = network.Start("");
    locations = server->Hashes.to_hashed_string("Locations");
    REQUIRE(server->EntityMngr.GetLocationsCount() == 0);
    REQUIRE(server->DbStorage.GetAllIntIds(locations) == vector<ident_t> {loc_id});
    auto result {server->CreateSnapshot(timespan {std::chrono::seconds {10}})};
    REQUIRE(result.ReachedQuiescence);
    CHECK(result.Blockers.empty());
    CHECK(result.State.has_value());
}
#endif

// The world is complete with its last change. The right to generate it goes back later, and with a dead node not at all
TEST_CASE("ServerNetworkCompleteWorldWaitsForNobody")
{
    TestNetwork network {};
    network.SetWriteHook("Alpha", [](const_span<DataBaseWrite> writes) {
        bool gives_role_back {std::ranges::any_of(writes, [](const auto& write) { return write.Type == DataBaseChangeType::Delete && write.CollectionName.as_str() == "NetworkRoles"; })};
        return gives_role_back ? DataBaseMemory::WriteFate::Vanish : DataBaseMemory::WriteFate::Apply;
    });
    (void)network.Launch("Alpha");
    REQUIRE(network.WaitForStart("Alpha"));
    network.Kill("Alpha");
    REQUIRE(network.GetOwners() == map<string, string> {{"_WorldGeneration", "Alpha"}});

    string startup_error {network.TryStart("Beta")};
    CAPTURE(startup_error);
    CHECK(startup_error.empty());
}

// The node dies before it marks the database, and the world tells whose it is
TEST_CASE("ServerNetworkGeneratedWorldRefusesASingleServer")
{
    std::atomic_bool is_dead {};
    TestNetwork network {};
    network.SetWriteHook("Alpha", [&is_dead](const_span<DataBaseWrite> writes) {
        // A mark is a write without fields
        if (std::ranges::any_of(writes, [](const auto& write) { return write.CollectionName.as_str() == "Game" && write.Type == DataBaseChangeType::Update && !write.Doc; })) {
            is_dead = true;
        }

        return is_dead ? DataBaseMemory::WriteFate::Vanish : DataBaseMemory::WriteFate::Apply;
    });
    (void)network.Launch("Alpha");
    REQUIRE(network.WaitForStart("Alpha"));
    network.Kill("Alpha");
    REQUIRE(is_dead);

    string startup_error {network.TryStart("")};
    CAPTURE(startup_error);
    CHECK(startup_error.find("Database belongs to a server network") != string::npos);
}

#if FO_ANGELSCRIPT_SCRIPTING
// The node that generates the world dies after a part of it is stored. Neither it nor a single server takes this for a world
TEST_CASE("ServerNetworkHalfOfAGeneratedWorldIsRefused")
{
    ScriptResources resources {WORLD_SCRIPT};
    std::atomic_bool is_dead {};
    TestNetwork network {[&resources]() { return resources.MakeFiles(); }};
    BakerTests::OverrideSetting(network.GetSettings("Alpha")->DataBase.CommitBatchSize, int32_t {1});
    network.SetWriteHook("Alpha", [&is_dead](const_span<DataBaseWrite> writes) {
        if (is_dead) {
            return DataBaseMemory::WriteFate::Vanish;
        }

        for (const auto& write : writes) {
            if (write.CollectionName.as_str() == "Locations" && write.Type == DataBaseChangeType::Insert) {
                is_dead = true;
            }
        }

        return DataBaseMemory::WriteFate::Apply;
    });

    (void)network.Launch("Alpha");
    REQUIRE(network.WaitForStart("Alpha"));
    CHECK(network.GetIds("Locations").size() == 1);
    network.Kill("Alpha");
    network.SetWriteHook("Alpha", {});
    is_dead = false;

    string node_error {network.TryStart("Alpha")};
    string single_error {network.TryStart("")};
    CAPTURE(node_error, single_error);
    CHECK(node_error.find("Database has only a part of the generated world") != string::npos);
    CHECK(single_error.find("Database belongs to a server network") != string::npos);
}

// The first start of a network, or a later one, ends at one of its changes: the process dies, or the storage goes away and the
// server stops with or without a recovery log. Whoever starts first after it, the world is there once and nobody is locked out
TEST_CASE("ServerNetworkNodeEndsAtEveryChangeOfItsStart", "[.]")
{
    ScriptResources resources {WORLD_SCRIPT};
    bool is_killed {GENERATE(true, false)};
    bool has_log {GENERATE(true, false)};
    bool has_world {GENERATE(false, true)};
    bool other_first {GENERATE(false, true)};

    for (int32_t dying_change {1};; dying_change++) {
        CAPTURE(is_killed, has_log, has_world, other_first, dying_change);
        std::filesystem::path image {std::filesystem::temp_directory_path() / std::format("fo_engine_image_{}", std::chrono::steady_clock::now().time_since_epoch().count())};
        std::atomic_int32_t changes_count {};
        std::atomic_bool is_dead {};
        TestNetwork network {[&resources]() { return resources.MakeFiles(); }};
        std::filesystem::path directory {fs::make_path(network.GetDirectory("Alpha"))};
        BakerTests::OverrideSetting(network.GetSettings("Alpha")->DataBase.CommitBatchSize, int32_t {1});
        BakerTests::OverrideSetting(network.GetSettings("Alpha")->DataBase.OpLogEnabled, has_log);

        if (has_world) {
            (void)network.Start("Alpha");
            network.Stop("Alpha");
        }

        // What a dead process leaves is the storage before this change and its directory at the same moment
        network.SetWriteHook("Alpha", [&](const_span<DataBaseWrite> writes) {
            if (!writes.empty() && ++changes_count == dying_change) {
                std::filesystem::copy(directory, image, std::filesystem::copy_options::recursive);
                is_dead = true;
            }

            return is_dead ? DataBaseMemory::WriteFate::Fail : DataBaseMemory::WriteFate::Apply;
        });

        string startup_error {network.TryStart("Alpha")};
        CAPTURE(startup_error);

        if (startup_error.empty()) {
            network.Stop("Alpha");
        }

        if (!is_dead) {
            CHECK(startup_error.empty());
            CHECK(dying_change > 5);
            break;
        }

        if (is_killed) {
            std::filesystem::remove_all(directory);
            std::filesystem::copy(image, directory, std::filesystem::copy_options::recursive);
        }

        std::filesystem::remove_all(image);
        network.SetWriteHook("Alpha", {});

        auto start {[&network](string_view name) {
            string text {network.TryStart(name)};
            CAPTURE(name, text);

            if (!text.empty()) {
                CHECK((text.find("World is being generated by another node") != string::npos || text.find("only a part of the generated world") != string::npos));
            }

            return text.empty();
        }};

        bool other_started {other_first && start("Beta")};
        bool started {start("Alpha")};
        // Only a generated world without its last changes is no world
        CHECK((started || (!has_world && (is_killed || !has_log))));

        if (!other_started) {
            other_started = start("Beta");
        }

        CHECK(started == other_started);

        if (started && other_started) {
            size_t loaded_locations {};
            size_t loaded_maps {};

            for (string_view name : {"Alpha", "Beta"}) {
                auto engine {network.GetEngine(name)};

                for (const auto& loc : engine->EntityMngr.GetLocations()) {
                    CHECK(network.GetPartOwner(loc->GetId()) == name);
                }

                loaded_locations += engine->EntityMngr.GetLocationsCount();
                loaded_maps += engine->EntityMngr.GetMapsCount();
            }

            CHECK(loaded_locations == WORLD_LOCATIONS);
            CHECK(loaded_maps == WORLD_LOCATIONS);
            CHECK(network.GetIds("Locations").size() == WORLD_LOCATIONS);
        }
        else {
            CHECK(network.GetRecord("Game", ident_t {1})["_Incomplete"].AsBool());
        }

        for (string_view name : {"Alpha", "Beta"}) {
            if ((name == "Alpha" && started) || (name == "Beta" && other_started)) {
                network.Stop(name);
            }

            CHECK_FALSE(network.IsRunOpen(name));
        }

        CHECK(network.GetOwners().empty());
    }
}

// A request to stop comes at one of the changes of a start. Nothing stays open, and the next start has the whole world
TEST_CASE("ServerNetworkNodeStopsAtEveryChangeOfItsStart", "[.]")
{
    ScriptResources resources {WORLD_SCRIPT};
    bool has_world {GENERATE(false, true)};
    bool is_network {GENERATE(false, true)};
    string_view name {is_network ? "Alpha" : ""};

    for (int32_t stopping_change {1};; stopping_change++) {
        CAPTURE(has_world, is_network, stopping_change);
        std::atomic_int32_t changes_count {};
        std::atomic_bool is_reached {};
        std::atomic_bool is_stopping {};
        TestNetwork network {[&resources]() { return resources.MakeFiles(); }};
        BakerTests::OverrideSetting(network.GetSettings(name)->DataBase.CommitBatchSize, int32_t {1});

        if (has_world) {
            (void)network.Start(name);
            network.Stop(name);
        }

        network.SetWriteHook(name, [&](const_span<DataBaseWrite> writes) {
            if (!writes.empty() && ++changes_count == stopping_change) {
                is_reached = true;

                while (!is_stopping) {
                    coarse_sleep(std::chrono::milliseconds {1});
                }
            }

            return DataBaseMemory::WriteFate::Apply;
        });

        refcount_nptr<ServerEngine> engine {safe_alloc::make_refcounted<ServerEngine>(network.GetSettings(name), resources.MakeFiles())};

        while (!is_reached && !engine->IsStarted() && !engine->IsStartingError()) {
            coarse_sleep(std::chrono::milliseconds {1});
        }

        bool is_complete {!is_reached};
        auto release_change {run_thread("ReleaseChange", [&engine, &is_stopping]() {
            while (!engine->IsShutdownInProgress()) {
                coarse_sleep(std::chrono::milliseconds {1});
            }

            is_stopping = true;
        })};
        engine->Shutdown();
        engine->Shutdown();
        release_change.join();
        CHECK_FALSE(engine->IsStartingError());
        engine = nullptr;
        network.SetWriteHook(name, {});

        CHECK_FALSE(network.IsRunOpen(name));
        CHECK(network.GetOwners().empty());

        CHECK(network.Start(name)->EntityMngr.GetLocationsCount() == WORLD_LOCATIONS);
        network.Stop(name);
        CHECK(network.GetIds("Locations").size() == WORLD_LOCATIONS);

        if (is_complete) {
            CHECK(stopping_change > 3);
            break;
        }
    }
}
#endif

// Whoever rides on a visitor goes with the place, so nobody asks for a claim that a database without an answer would refuse
TEST_CASE("PlaceIsDestroyedWhileTheStorageIsAway")
{
    bool is_location {GENERATE(false, true)};
    CAPTURE(is_location);

    TestNetwork network {};
    auto alpha {network.Start("Alpha")};
    ident_t loc_id {RunLocked(alpha, [&]() { return CreateStoredLocation(alpha); })};
    ident_t map_id {};
    ident_t rider_id {};
    RunCovered(alpha, [&]() {
        auto map {FindLocation(alpha, loc_id)->GetMaps().front()};
        auto rider {alpha->CrMngr.CreateCritterOnMap(alpha->Hashes.to_hashed_string("UnitTestRat"), nullptr, map, mpos {20, 21}, mdir {})};
        alpha->EntityMngr.MakePersistent(rider, true, true);
        map_id = map->GetId();
        rider_id = rider->GetId();
    });

    // A rider that comes with its location has no claim of its own
    UnloadLocation(alpha, loc_id);
    REQUIRE(WaitForRest(alpha));
    REQUIRE(TryLoadLocation(alpha, loc_id) == OwnershipResult::Granted);
    REQUIRE(network.GetPartOwner(rider_id).empty());
    ident_t visitor_id {RunCovered(alpha, [&]() {
        auto visitor {alpha->CreateCritter(alpha->Hashes.to_hashed_string("UnitTestRat"), true)};
        SendCritter(alpha, visitor->GetId(), map_id);
        FindCritter(alpha, rider_id)->AttachToCritter(visitor);
        return visitor->GetId();
    })};
    REQUIRE(WaitForRest(alpha));

    network.SetStorageAway("Alpha", true);
    RunCovered(alpha, [&]() { is_location ? alpha->MapMngr.DestroyLocation(FindLocation(alpha, loc_id)) : alpha->MapMngr.DestroyMap(FindMap(alpha, map_id)); });
    CHECK_FALSE(alpha->EntityMngr.GetMap(map_id));
    CHECK_FALSE(alpha->EntityMngr.GetCritter(rider_id));
    CHECK(RunCovered(alpha, [&]() { return !FindCritter(alpha, visitor_id)->GetMapId() && !FindCritter(alpha, visitor_id)->HasAttachedCritters(); }));

    network.SetStorageAway("Alpha", false);
    REQUIRE(WaitUntil([&]() { return alpha->DbStorage.InValidState() && WaitForRest(alpha); }));
    CHECK(network.GetRecord("Critters", rider_id).Empty());
    CHECK(network.GetPartOwner(rider_id).empty());
    CHECK(network.FindOwnershipFaults() == "");
}

// Without an id there is no player, so nobody has any use for the session and its job
TEST_CASE("LoginWithoutAnIdEndsTheSession")
{
    bool is_temporary {GENERATE(false, true)};
    CAPTURE(is_temporary);

    TestNetwork network {};
    BakerTests::OverrideSetting(network.GetSettings("Alpha")->Server.EntityIdReserveBatch, int32_t {8});
    auto alpha {network.Start("Alpha")};
    auto guest {ConnectPlayer(alpha)};

    auto log_in {[&]() { RunCovered(alpha, [&]() { is_temporary ? (void)alpha->LoginPlayerToTempSession(guest) : (void)alpha->LoginPlayerToNewRecord(guest); }, guest); }};

    // The ids at hand run out while the database gives no new ones
    network.SetStorageAway("Alpha", true);
    CHECK_THROWS(RunLocked(alpha, [&]() {
        for (int32_t i {0}; i < 1000; i++) {
            (void)alpha->EntityIds.TakeId();
        }
    }));

    auto connection {RunCovered(alpha, [&]() { return guest->HoldConnection(); }, guest)};

    CHECK_THROWS(log_in());
    CHECK(guest->IsDestroyed());
    CHECK(connection->IsHardDisconnected());
    CHECK(alpha->EntityMngr.GetPlayersCount() == 0);

    network.SetStorageAway("Alpha", false);
    REQUIRE(WaitUntil([&]() { return alpha->DbStorage.InValidState() && WaitForRest(alpha); }));
    CHECK(network.FindOwnershipFaults() == "");

    guest = ConnectPlayer(alpha);
    CHECK_NOTHROW(log_in());
    CHECK_FALSE(guest->IsDestroyed());
}

FO_END_NAMESPACE
