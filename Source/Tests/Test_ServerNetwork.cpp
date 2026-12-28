// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Test_ServerNetworkHelpers.h"

FO_BEGIN_NAMESPACE

using namespace ServerEngineTests;
using namespace ServerNetworkTests;

namespace
{
    // A server that has the database for itself, and the requests that every step of its life makes
    class SingleServer final
    {
    public:
        explicit SingleServer(string_view storage_name, string_view recovery_log = {})
        {
            BakerTests::OverrideSetting(_settings.Server.DbStorage, string {storage_name});
            BakerTests::OverrideSetting(_settings.DataBase.OpLogEnabled, !recovery_log.empty());
            BakerTests::OverrideSetting(_settings.DataBase.OpLogPath, string {recovery_log});
            BakerTests::OverrideSetting(_settings.Server.WorkerThreads, int32_t {1});
            BakerTests::OverrideSetting(_settings.Server.WriteHealthFile, false);
            BakerTests::OverrideSetting(_settings.Network.DisableInterthreadCommunication, true);

            // The server saves its time every ten seconds. They last for minutes here, so a slow machine adds no write
            BakerTests::OverrideSetting(_settings.Timer.DeltaTimeCap, int32_t {1});
            BakerTests::OverrideSetting(_settings.Server.FrameTimePeriodNs, int32_t {100000000});

            _engine = safe_alloc::make_refcounted<ServerEngine>(&_settings, MakeServerTestResources());
        }

        SingleServer(const SingleServer&) = delete;
        SingleServer(SingleServer&&) noexcept = delete;
        auto operator=(const SingleServer&) = delete;
        auto operator=(SingleServer&&) noexcept = delete;
        ~SingleServer() { Stop(); }

        [[nodiscard]] auto Engine() noexcept -> ptr<ServerEngine> { return _engine.as_ptr(); }

        void Stop() noexcept
        {
            if (!std::exchange(_stopped, true)) {
                safe_call([this]() { _engine->Shutdown(); });
            }
        }

        // The requests since the last call, with every change that has been queued until now
        auto CountRequests() -> size_t
        {
            REQUIRE(_engine->DbStorage.WaitCommitChanges());

            size_t requests {_engine->DbStorage.GetDbRequestsTotal()};
            return requests - std::exchange(_countedRequests, requests);
        }

        auto CountRequests(const function<void()>& step) -> size_t
        {
            REQUIRE(_engine->Lock(std::nullopt));

            {
                auto unlock {scope_exit([this]() noexcept { safe_call([this]() { _engine->Unlock(); }); })};

                step();
            }

            return CountRequests();
        }

    private:
        GlobalSettings _settings {MakeServerTestSettings()};
        refcount_nptr<ServerEngine> _engine {};
        size_t _countedRequests {};
        bool _stopped {};
    };

    auto LockCritter(ptr<ServerEngine> engine, ident_t id) -> refcount_ptr<Critter>
    {
        auto cr {require_refcount_ptr(engine->EntityMngr.GetCritter(id))};
        engine->RequireCurrentSyncContext()->SyncEntity(cr);
        return cr;
    }
}

// The whole life of a location in a network: it is made on one node, comes to another one and stays when that one dies
TEST_CASE("NodesHandOverALocation")
{
    TestNetwork network {};
    auto first {network.Start("Alpha")};
    auto second {network.Start("Beta")};
    CHECK(network.IsRunOpen("Alpha"));
    CHECK(network.IsRunOpen("Beta"));
    CHECK(network.GetOwners().empty());

    ident_t loc_id {RunLocked(first, [&]() {
        vector<hstring> map_pids {first->Hashes.to_hashed_string("UnitTestMap")};
        auto loc {first->MapMngr.CreateLocation(first->Hashes.to_hashed_string("UnitTestLocation"), map_pids)};
        first->MapMngr.AddCritterToMap(CreateCritterWithItems(first), loc->GetMaps().front(), mpos {20, 21}, mdir {0}, ident_t {});
        first->EntityMngr.MakePersistent(loc, true, true);
        return loc->GetId();
    })};

    auto try_load {[&](ptr<ServerEngine> engine) {
        return RunLocked(engine, [&]() {
            auto result {OwnershipResult::None};
            auto loc {engine->TryLoadLocation(loc_id, result)};
            CHECK(!!loc == (result == OwnershipResult::Granted));
            return result;
        });
    }};

    REQUIRE(first->DbStorage.WaitCommitChanges());
    CHECK(network.GetOwners() == map<string, string> {{strex("{}", loc_id).str(), "Alpha"}});
    CHECK(try_load(first) == OwnershipResult::AlreadyLoaded);
    CHECK(try_load(second) == OwnershipResult::OtherNode);

    RunLocked(first, [&]() {
        auto loc {require_refcount_ptr(first->EntityMngr.GetLocation(loc_id))};
        first->RequireCurrentSyncContext()->SyncEntity(loc);
        first->UnloadLocation(loc);
    });
    REQUIRE(WaitUntil([&]() { return network.GetPartOwner(loc_id).empty(); }));

    CHECK(try_load(second) == OwnershipResult::Granted);
    CHECK(try_load(first) == OwnershipResult::OtherNode);
    CHECK(second->EntityMngr.GetCrittersCount() == 1);
    CHECK(second->EntityMngr.GetItemsCount() == 4);
    REQUIRE(WaitUntil([&]() { return network.GetPartOwner(loc_id) == "Beta"; }));

    network.Kill("Beta");
    CHECK(network.IsRunOpen("Beta"));
    CHECK(try_load(first) == OwnershipResult::OtherNode);

    // The node goes on from where it was, and a clean stop leaves nothing behind
    second = network.Start("Beta");
    CHECK(second->EntityMngr.GetLocation(loc_id));
    CHECK(second->EntityMngr.GetItemsCount() == 4);

    network.Stop("Beta");
    CHECK_FALSE(network.IsRunOpen("Beta"));
    CHECK(network.GetOwners().empty());
    CHECK(try_load(first) == OwnershipResult::Granted);

    network.Stop("Alpha");
    CHECK_FALSE(network.IsRunOpen("Alpha"));
    CHECK(network.GetOwners().empty());
}

// An NPC has no claim of its own while a location brings it, so only its record keeps the other nodes away. The second node asks
// for it before every change that the first one makes, and it never gets what the first one still has
TEST_CASE("NodesNeverShareACritterOfALocation")
{
    TestNetwork network {};
    auto first {network.Start("Alpha")};
    auto second {network.Start("Beta")};
    hstring critter_pid {first->Hashes.to_hashed_string("UnitTestRat")};
    auto ask_during {[&](ident_t cr_id, const function<void(ptr<ServerEngine>)>& step) { return AskForCritter(network, "Alpha", "Beta", cr_id, step); }};

    // The settler has a record of its own from the start, the native gets one with the location
    ident_t loc_id {};
    ident_t map_id {};
    ident_t native_id {};
    ident_t settler_id {};
    RunLocked(first, [&]() {
        auto loc {CreateTestLocation(first)};
        ptr<Map> map {loc->GetMaps().front()};
        loc_id = loc->GetId();
        map_id = map->GetId();
        native_id = first->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, mpos {20, 21}, mdir {})->GetId();
        auto settler {first->CreateCritter(critter_pid, false)};
        settler_id = settler->GetId();
        first->EntityMngr.MakePersistent(settler, true, true);
        first->MapMngr.TransferToMap(settler, map, mpos {24, 21}, mdir {}, std::nullopt);
    });
    REQUIRE(first->DbStorage.WaitCommitChanges());
    CHECK(TryLoadCritter(second, native_id) == OwnershipResult::NotFound);
    CHECK(TryLoadCritter(second, settler_id) == OwnershipResult::OtherNode);

    auto become_stored {[loc_id](ptr<ServerEngine> engine) { engine->EntityMngr.MakePersistent(FindLocation(engine, loc_id), true, true); }};
    auto become_temporary {[loc_id](ptr<ServerEngine> engine) { engine->EntityMngr.MakePersistent(FindLocation(engine, loc_id), false, true); }};
    auto leave {[settler_id](ptr<ServerEngine> engine) { SendCritter(engine, settler_id, {}); }};
    auto come_back {[settler_id, map_id](ptr<ServerEngine> engine) { SendCritter(engine, settler_id, map_id); }};
    auto destroy {[loc_id](ptr<ServerEngine> engine) { engine->MapMngr.DestroyLocation(FindLocation(engine, loc_id)); }};

    using Answers = vector<OwnershipResult>;
    CHECK(ask_during(settler_id, become_stored) == Answers {OwnershipResult::OtherNode, OwnershipResult::Rejected});
    CHECK(ask_during(settler_id, leave) == Answers {OwnershipResult::Rejected, OwnershipResult::OtherNode});
    CHECK(ask_during(settler_id, come_back) == Answers {OwnershipResult::OtherNode, OwnershipResult::Rejected});
    CHECK(ask_during(native_id, become_temporary) == Answers {OwnershipResult::Rejected, OwnershipResult::NotFound});
    CHECK(ask_during(native_id, become_stored) == Answers {OwnershipResult::NotFound, OwnershipResult::Rejected});
    CHECK(ask_during(native_id, destroy) == Answers {OwnershipResult::Rejected, OwnershipResult::NotFound});
    CHECK(second->EntityMngr.GetCrittersCount() == 0);
    CHECK(network.FindOwnershipFaults() == "");
}

// The claim that a dead process has left for a critter is worth nothing, but its record is still there when the critter gets a
// record of its own again
TEST_CASE("NodeTakesOverTheOldClaimOfACritter")
{
    TestNetwork network {};
    auto node {network.Start("Alpha")};
    hstring critter_pid {node->Hashes.to_hashed_string("UnitTestRat")};
    ident_t loc_id {};
    ident_t cr_id {};

    RunLocked(node, [&]() {
        vector<hstring> map_pids {node->Hashes.to_hashed_string("UnitTestMap")};
        auto loc {node->MapMngr.CreateLocation(node->Hashes.to_hashed_string("UnitTestLocation"), map_pids)};
        loc_id = loc->GetId();
        node->EntityMngr.MakePersistent(loc, true, true);
        auto cr {node->CreateCritter(critter_pid, false)};
        cr_id = cr->GetId();
        node->EntityMngr.MakePersistent(cr, true, true);
        node->MapMngr.TransferToMap(cr, loc->GetMaps().front(), mpos {20, 21}, mdir {}, std::nullopt);
        node->EntityMngr.ReleaseCritterExplicitPersistence(cr, loc->GetMaps().front());
    });
    REQUIRE(node->DbStorage.WaitCommitChanges());
    CHECK(network.GetPartOwner(cr_id) == "Alpha");

    // It comes back with the location and needs no claim, so nobody touches the old one
    network.Kill("Alpha");
    node = network.Start("Alpha");
    REQUIRE(node->EntityMngr.GetCritter(cr_id));
    REQUIRE(WaitUntil([&]() { return network.GetPartOwner(cr_id).empty(); })); // Old claims end in the background after a start
    CHECK_FALSE(network.GetRecord("NetworkParts", cr_id).Empty());

    // Out of the location it has no record at all for a moment
    RunLocked(node, [&]() {
        auto loc {require_refcount_ptr(node->EntityMngr.GetLocation(loc_id))};
        auto cr {require_refcount_ptr(node->EntityMngr.GetCritter(cr_id))};
        node->RequireCurrentSyncContext()->SyncEntities(vector<ptr<ServerEntity>> {loc, cr});
        node->MapMngr.TransferOffMap(cr, {});
        CHECK_FALSE(cr->IsPersistent());
        node->EntityMngr.MakePersistent(cr, true, true);
    });
    REQUIRE(node->DbStorage.WaitCommitChanges());
    CHECK(network.GetPartOwner(cr_id) == "Alpha");
    CHECK(network.GetPartOwner(loc_id) == "Alpha");
    CHECK_FALSE(network.GetRecord("Critters", cr_id).Empty());

    network.Stop("Alpha");
    CHECK(network.GetOwners().empty());
}

// Written down before the server got its network part: a server that works alone has to make these requests and no others.
// A listing of ids is not counted
TEST_CASE("SingleServerMakesTheSameRequests")
{
    constexpr int64_t SAVED_TIME_LEAD_MS {10000};
    string storage_name {strex("Memory single_server_{}", std::chrono::steady_clock::now().time_since_epoch().count())};
    ident_t cr_id {};

    // Keeps the records between the two servers, and its own requests are not counted
    GlobalSettings observer_settings {MakeServerTestSettings()};
    hash_storage hashes {};
    hstring game_collection {hashes.to_hashed_string("Game")};
    auto observer {ConnectToDataBase(&observer_settings, storage_name, {{game_collection, DataBaseKeyType::IntId}}, {})};

    // One of the first frames saves the time in advance, and this is the last request of a start
    auto wait_for_start {[&](SingleServer& server) {
        string startup_error {WaitForServerStart(server.Engine())};
        INFO(startup_error);
        REQUIRE(startup_error.empty());

        nanotime deadline {nanotime::now() + timespan {std::chrono::seconds {60}}};
        auto is_time_saved {[&]() -> bool { return observer.Get(game_collection, ident_t {1})["SynchronizedTime"].AsInt64() >= SAVED_TIME_LEAD_MS; }};

        while (!is_time_saved() && nanotime::now() < deadline) {
            coarse_sleep(std::chrono::milliseconds {1});
        }

        REQUIRE(is_time_saved());
    }};

    {
        SingleServer server {storage_name};
        auto engine {server.Engine()};
        wait_for_start(server);

        // The world record: 3, it is read, inserted and gets its first time. A block of entity ids: 3, the counter is read and
        // inserted, and the world record gets the bound. A block of history ids: 3 as well. The saved time: 1
        CHECK(server.CountRequests() == 10);

        size_t world_requests {server.CountRequests([&]() {
            hstring item_pid {engine->Hashes.to_hashed_string("TestItem")};
            hstring map_pid {engine->Hashes.to_hashed_string("UnitTestMap")};
            vector<hstring> map_pids {map_pid, map_pid};
            auto loc {engine->MapMngr.CreateLocation(engine->Hashes.to_hashed_string("UnitTestLocation"), map_pids)};
            auto maps {loc->GetMaps()};
            REQUIRE(maps.size() == 2);

            for (auto& map : maps) {
                engine->MapMngr.AddCritterToMap(CreateCritterWithItems(engine), map, mpos {20, 21}, mdir {0}, ident_t {});
            }

            auto chest {engine->ItemMngr.CreateItemOnHex(maps.front(), mpos {22, 23}, mdir {}, item_pid, nullptr)};
            (void)chest->AddItemToContainer(engine->ItemMngr.CreateItem(item_pid, nullptr), {});
            engine->EntityMngr.MakePersistent(loc, true, true);
        })};

        // An insert for each: the location, 2 maps, 2 critters with 4 items, the chest and its item
        CHECK(world_requests == 15);

        server.Stop();

        // Entity ids: 2, the unused ones go back into the counter, and the world record gets the exact bound. History ids: 2 as
        // well. The exact time: 1
        CHECK(server.CountRequests() == 5);
    }

    {
        SingleServer server {storage_name};
        auto engine {server.Engine()};
        wait_for_start(server);

        // The world record: 1 read. The location: 6 reads, one for a type on a level, however many entities it has: the location,
        // its maps, their critters, their items, the items inside of both and those in the bags. The ids and the time as above: 7
        CHECK(server.CountRequests() == 14);
        CHECK(engine->EntityMngr.GetLocationsCount() == 1);
        CHECK(engine->EntityMngr.GetMapsCount() == 2);
        CHECK(engine->EntityMngr.GetCrittersCount() == 2);
        CHECK(engine->EntityMngr.GetItemsCount() == 10);

        auto create_critter {[&]() {
            auto cr {CreateCritterWithItems(engine)};
            engine->EntityMngr.MakePersistent(cr, true, true);
            cr_id = cr->GetId();
        }};

        // An insert for each: the critter and its 4 items
        CHECK(server.CountRequests(create_critter) == 5);

        // Its records stay as they are
        CHECK(server.CountRequests([&]() { engine->UnloadCritter(LockCritter(engine, cr_id)); }) == 0);

        // The reads of the critter and of both levels of its items
        CHECK(server.CountRequests([&]() { (void)engine->LoadCritter(cr_id, false); }) == 3);

        // A delete for each: the critter and its 4 items
        CHECK(server.CountRequests([&]() { engine->CrMngr.DestroyCritter(LockCritter(engine, cr_id)); }) == 5);

        // Without a load the critter is read and deleted, its items are left
        CHECK(server.CountRequests(create_critter) == 5);
        CHECK(server.CountRequests([&]() { engine->UnloadCritter(LockCritter(engine, cr_id)); }) == 0);
        CHECK(server.CountRequests([&]() { engine->DestroyUnloadedCritter(cr_id); }) == 2);

        server.Stop();

        // As above
        CHECK(server.CountRequests() == 5);
    }
}

// What a crash has left in the log arrives before the server reads the world. A log that contradicts the storage ends the
// start, and both stay as they are until an operator has decided
TEST_CASE("SingleServerRestoresItsRecoveryLog")
{
    constexpr int64_t STORED_TIME_MS {3000000};
    constexpr int64_t LOGGED_TIME_MS {5000000};
    bool contradicts {GENERATE(false, true)};
    CAPTURE(contradicts);
    auto unique_suffix {std::chrono::steady_clock::now().time_since_epoch().count()};
    string storage_name {strex("Memory recovery_log_{}", unique_suffix)};
    auto log_dir {std::filesystem::temp_directory_path() / std::format("fo_engine_recovery_log_{}", unique_suffix)};
    auto remove_log_dir {scope_exit([&]() noexcept {
        std::error_code ec {};
        std::filesystem::remove_all(log_dir, ec);
    })};
    string recovery_log {fs::path_to_string(log_dir / "Server.oplog")};
    string logged_change {strex("insert Game 1 {{\"SynchronizedTime\":{}}}\n", LOGGED_TIME_MS)};
    REQUIRE(fs::create_directories(fs::path_to_string(log_dir)));
    REQUIRE(fs::write_file(recovery_log, logged_change));

    GlobalSettings observer_settings {MakeServerTestSettings()};
    hash_storage hashes {};
    hstring game_collection {hashes.to_hashed_string("Game")};
    auto observer {ConnectToDataBase(&observer_settings, storage_name, {{game_collection, DataBaseKeyType::IntId}}, {})};

    if (contradicts) {
        AnyData::Document other_world {};
        other_world.Assign("SynchronizedTime", STORED_TIME_MS);
        REQUIRE(observer.TryInsert(game_collection, ident_t {1}, other_world));
    }

    {
        SingleServer server {storage_name, recovery_log};
        string startup_error {WaitForServerStart(server.Engine())};
        CAPTURE(startup_error);
        CHECK(server.Engine()->IsStarted() != contradicts);
        CHECK(server.Engine()->IsStartingError() == contradicts);
    }

    int64_t saved_time {observer.Get(game_collection, ident_t {1})["SynchronizedTime"].AsInt64()};
    CHECK((contradicts ? saved_time == STORED_TIME_MS : saved_time >= LOGGED_TIME_MS));
    CHECK(fs::read_file(recovery_log) == optional<string> {contradicts ? logged_change : string {}});
}

FO_END_NAMESPACE
