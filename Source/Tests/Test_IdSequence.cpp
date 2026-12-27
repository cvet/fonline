// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Test_ServerEngineHelpers.h"

FO_BEGIN_NAMESPACE

using namespace ServerEngineTests;

namespace
{
    // Several servers of one database that lives in the memory of the test
    class IdTestNetwork final
    {
    public:
        explicit IdTestNetwork(int64_t block_size) :
            _storageName {strex("Memory id_test_{}", std::chrono::steady_clock::now().time_since_epoch().count())},
            _blockSize {block_size}
        {
        }

        IdTestNetwork(const IdTestNetwork&) = delete;
        IdTestNetwork(IdTestNetwork&&) noexcept = delete;
        auto operator=(const IdTestNetwork&) = delete;
        auto operator=(IdTestNetwork&&) noexcept = delete;

        ~IdTestNetwork()
        {
            for (auto& server : _servers) {
                safe_call([&]() { server->Shutdown(); });
            }
        }

        auto StartServer() -> ptr<ServerEngine>
        {
            auto& settings {_settings.emplace_back(safe_alloc::make_unique<GlobalSettings>(MakeServerTestSettings()))};
            BakerTests::OverrideSetting(settings->Server.DbStorage, _storageName);
            BakerTests::OverrideSetting(settings->Server.EntityIdReserveBatch, _blockSize);
            BakerTests::OverrideSetting(settings->Server.WorkerThreads, int32_t {1});
            BakerTests::OverrideSetting(settings->Network.DisableInterthreadCommunication, true);

            auto metadata {BakerTests::MakeMetadataBlob({{"Property", {{"Critter", "Server", "int32", "TrackedValue", "Mutable", "Persistent", "Historical"}}}})};
            auto server {safe_alloc::make_refcounted<ServerEngine>(settings, MakeServerTestResources(ServerTestScriptMode::Default, std::move(metadata)))};
            _servers.emplace_back(server);

            string startup_error {WaitForServerStart(server)};
            INFO(startup_error);
            REQUIRE(startup_error.empty());
            return _servers.back();
        }

        // Keeps the storage after the last server and takes nothing from it
        auto OpenStorage() -> DataBase
        {
            auto& settings {_settings.emplace_back(safe_alloc::make_unique<GlobalSettings>(MakeServerTestSettings()))};
            BakerTests::OverrideSetting(settings->DataBase.OpLogEnabled, false);
            return ConnectToDataBase(settings.as_ptr(), _storageName, {}, {});
        }

        void StopServer(ptr<ServerEngine> server)
        {
            server->Shutdown();
            std::erase_if(_servers, [&](const refcount_ptr<ServerEngine>& other) { return other == server.get(); });
        }

    private:
        string _storageName;
        int64_t _blockSize;
        vector<unique_ptr<GlobalSettings>> _settings {};
        vector<refcount_ptr<ServerEngine>> _servers {};
    };

    auto GetTakenBound(ptr<ServerEngine> server, string_view counter_name = "EntityIds") -> int64_t
    {
        auto counter {server->DbStorage.Get(server->CountersCollectionName, string {counter_name})};
        return counter.Empty() ? 0 : counter["Value"].AsInt64();
    }

    auto GetSavedBound(ptr<ServerEngine> server) -> int64_t
    {
        server->LockForPropertyAccess();
        auto unlock_game {scope_exit([&]() noexcept { server->UnlockForPropertyAccess(); })};

        return server->GetLastEntityId().underlying_value();
    }

    // The ids of a block are free to take as soon as somebody else can see its bound
    auto WaitForSavedBound(ptr<ServerEngine> server, int64_t bound) -> bool
    {
        nanotime deadline {nanotime::now() + timespan {std::chrono::seconds {10}}};

        while (GetSavedBound(server) != bound) {
            if (nanotime::now() >= deadline) {
                return false;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds {1});
        }

        return true;
    }
}

TEST_CASE("ServersOfOneDatabaseNeverShareEntityIds")
{
    constexpr int32_t THREADS_PER_SERVER {3};
    constexpr int32_t IDS_PER_THREAD {400};
    int64_t block_size {GENERATE(int64_t {2}, int64_t {64})};
    CAPTURE(block_size);
    IdTestNetwork network {block_size};
    vector<ptr<ServerEngine>> servers {network.StartServer(), network.StartServer()};
    vector<vector<int64_t>> taken {vector<vector<int64_t>>(servers.size() * THREADS_PER_SERVER)};
    vector<thread> threads {};
    std::atomic_int32_t errors {};
    std::atomic_int32_t unsaved_ids {};

    for (size_t i {0}; i < taken.size(); i++) {
        threads.emplace_back(run_thread("IdTaker", [&servers, &taken, &errors, &unsaved_ids, i]() {
            ScopedSyncContext sync_ctx {};

            try {
                for (int32_t j {0}; j < IDS_PER_THREAD; j++) {
                    auto server {servers[i % servers.size()]};
                    int64_t id {server->EntityIds.TakeId().underlying_value()};
                    taken[i].emplace_back(id);

                    // A crash right after this must not bring the id back
                    unsaved_ids += id <= GetSavedBound(server) ? 0 : 1;
                }
            }
            catch (const std::exception& ex) {
                exceptions::report_and_continue(ex);
                errors++;
            }
        }));
    }

    for (auto& taker : threads) {
        taker.join();
    }

    REQUIRE(errors == 0);
    CHECK(unsaved_ids == 0);

    ScopedSyncContext sync_ctx {};
    unordered_set<int64_t> unique_ids {};
    int64_t last_id {0};

    for (size_t i {0}; i < taken.size(); i++) {
        for (int64_t id : taken[i]) {
            CHECK(unique_ids.emplace(id).second);
            CHECK(id > servers.front()->Settings->Server.EntityStartId);
            CHECK(id <= GetSavedBound(servers[i % servers.size()]));
            last_id = std::max(last_id, id);
        }
    }

    CHECK(unique_ids.size() == taken.size() * IDS_PER_THREAD);
    CHECK(GetTakenBound(servers.front()) >= last_id);
    CHECK(network.StartServer()->EntityIds.TakeId().underlying_value() > last_id);
}

TEST_CASE("ServerGivesUnusedIdsBack")
{
    IdTestNetwork network {1000};
    auto storage {network.OpenStorage()};
    auto server {network.StartServer()};
    int64_t start_id {server->Settings->Server.EntityStartId};

    // A started server may have to create its first entities and history records without the database
    CHECK(GetTakenBound(server) == start_id + 1000);
    CHECK(GetSavedBound(server) == start_id + 1000);
    CHECK(GetTakenBound(server, "HistoryIds") == 1000);

    {
        ScopedSyncContext sync_ctx {};

        for (int32_t i {1}; i <= 3; i++) {
            CHECK(server->EntityIds.TakeId().underlying_value() == start_id + i);
        }

        server->EntityIds.ReturnBlocks();
        CHECK(GetTakenBound(server) == start_id + 3);
        CHECK(GetSavedBound(server) == start_id + 3);

        CHECK(server->EntityIds.TakeId().underlying_value() == start_id + 4);
    }

    // An ordinary stop does the same
    network.StopServer(server);
    auto next_server {network.StartServer()};
    CHECK(GetTakenBound(next_server) == start_id + 1004);
    CHECK(GetSavedBound(next_server) == start_id + 1004);
    CHECK(GetTakenBound(next_server, "HistoryIds") == 1000);

    ScopedSyncContext sync_ctx {};
    CHECK(next_server->EntityIds.TakeId().underlying_value() == start_id + 5);
}

TEST_CASE("ServerKeepsIdsThatAnotherServerHasOvertaken")
{
    IdTestNetwork network {100};
    auto first {network.StartServer()};
    auto second {network.StartServer()};
    ScopedSyncContext sync_ctx {};
    int64_t start_id {first->Settings->Server.EntityStartId};

    CHECK(first->EntityIds.TakeId().underlying_value() == start_id + 1);
    CHECK(second->EntityIds.TakeId().underlying_value() == start_id + 101);

    first->EntityIds.ReturnBlocks();
    CHECK(GetTakenBound(first) == start_id + 200);
    CHECK(GetSavedBound(first) == start_id + 100);
    CHECK(first->EntityIds.TakeId().underlying_value() == start_id + 2);

    second->EntityIds.ReturnBlocks();
    CHECK(GetTakenBound(first) == start_id + 101);
    CHECK(GetSavedBound(second) == start_id + 101);
    CHECK(first->EntityIds.TakeId().underlying_value() == start_id + 3);
    CHECK(second->EntityIds.TakeId().underlying_value() == start_id + 102);
}

TEST_CASE("ServerNeverHandsOutAnIdThatIsInUse")
{
    IdTestNetwork network {100};
    auto server {network.StartServer()};
    ScopedSyncContext sync_ctx {};
    int64_t start_id {server->Settings->Server.EntityStartId};

    CHECK(server->EntityIds.TakeId().underlying_value() == start_id + 1);

    // In the taken block, at its end and above everything that has been taken
    server->EntityIds.SkipId(ident_t {start_id + 10});
    CHECK(server->EntityIds.TakeId().underlying_value() == start_id + 11);
    server->EntityIds.SkipId(ident_t {start_id + 5});
    CHECK(server->EntityIds.TakeId().underlying_value() == start_id + 12);
    server->EntityIds.SkipId(ident_t {start_id + 100});
    server->EntityIds.SkipId(ident_t {start_id + 555});
    CHECK(server->EntityIds.TakeId().underlying_value() == start_id + 556);

    server->EntityIds.ReturnBlocks();
    CHECK(GetSavedBound(server) == start_id + 556);
}

TEST_CASE("ServerTakesNextIdsInAdvance")
{
    IdTestNetwork network {100};
    auto server {network.StartServer()};
    ScopedSyncContext sync_ctx {};
    int64_t start_id {server->Settings->Server.EntityStartId};

    for (int32_t i {0}; i < 50; i++) {
        (void)server->EntityIds.TakeId();
    }

    CHECK(GetTakenBound(server) == start_id + 100);

    // Less than a half of a block is left, every time
    for (int64_t block {1}; block <= 3; block++) {
        CAPTURE(block);
        CHECK(server->EntityIds.TakeId().underlying_value() == start_id + block * 100 - 49);
        CHECK(WaitForSavedBound(server, start_id + (block + 1) * 100));
        CHECK(GetTakenBound(server) == start_id + (block + 1) * 100);

        for (int32_t i {0}; i < 99; i++) {
            (void)server->EntityIds.TakeId();
        }

        CHECK(GetTakenBound(server) == start_id + (block + 1) * 100);
    }
}

TEST_CASE("ServerTakesIdsAgainAfterASnapshot")
{
    IdTestNetwork network {1000};
    auto server {network.StartServer()};
    int64_t start_id {server->Settings->Server.EntityStartId};

    {
        ScopedSyncContext sync_ctx {};
        CHECK(server->EntityIds.TakeId().underlying_value() == start_id + 1);
    }

    // The storage in memory has no data to give, but by then the blocks are back in the counters
    CHECK_THROWS_AS(server->CreateSnapshot(timespan {std::chrono::seconds {10}}), DataBaseException);

    // Nobody has asked for an id since, and the database may go away before the next entity
    CHECK(WaitForSavedBound(server, start_id + 1001));
    CHECK(GetTakenBound(server) == start_id + 1001);
    CHECK(GetTakenBound(server, "HistoryIds") == 1000);
}

TEST_CASE("HistoryRecordsOfAllServersHaveOwnIds")
{
    constexpr int32_t CHANGES {30};
    IdTestNetwork network {8};
    vector<ptr<ServerEngine>> servers {network.StartServer(), network.StartServer()};
    ScopedSyncContext sync_ctx {};

    for (int32_t i {0}; i < CHANGES; i++) {
        for (auto& server : servers) {
            auto cr {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestRat"), false)};
            server->EntityMngr.MakePersistent(cr, true, true);
            cr->GetPropertiesForEdit()->SetValue<int32_t>(server->GetPropertyRegistrar("Critter")->FindProperty("TrackedValue"), i + 1);
        }
    }

    unordered_set<int64_t> changed_entities {};

    for (auto& server : servers) {
        CHECK(server->DbStorage.WaitCommitChanges());
    }

    auto record_ids {servers.front()->DbStorage.GetAllIntIds(servers.front()->HistoryCollectionName)};
    CHECK(record_ids.size() == servers.size() * CHANGES);

    for (ident_t record_id : record_ids) {
        auto record {servers.front()->DbStorage.Get(servers.front()->HistoryCollectionName, record_id)};
        CHECK(record["Property"].AsString() == "TrackedValue");
        CHECK(changed_entities.emplace(record["EntityId"].AsInt64()).second);
    }
}

FO_END_NAMESPACE
