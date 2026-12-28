// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "DataBase.h"
#include "DiskFileSystem.h"

#if FO_DATABASE_MONGO
FO_DISABLE_WARNINGS_PUSH()
#include <mongoc/mongoc.h>
FO_DISABLE_WARNINGS_POP()
#endif

// The requirements every storage has to meet, checked through the facade the server works with.
// MongoDB takes part when FO_TEST_MONGO_URI names a local server that belongs to the tests

FO_BEGIN_NAMESPACE

namespace
{
    using ContractDocs = map<string, AnyData::Document>;

    template<typename T>
    auto OverrideContractSetting(const T& setting) noexcept -> ptr<T>
    {
        return const_cast<T*>(&setting);
    }

    auto GetContractProviders() -> const vector<string>&
    {
        static vector<string> providers {[]() -> vector<string> {
            vector<string> names {"Memory"};
#if FO_DATABASE_JSON
            names.emplace_back("JSON");
#endif
#if FO_DATABASE_SQLITE
            names.emplace_back("SQLite");
#endif
#if FO_DATABASE_MONGO
            if (nptr<const char> uri {std::getenv("FO_TEST_MONGO_URI")}; uri && string_view {uri.get()}.starts_with("mongodb://127.0.0.1:")) {
                names.emplace_back("Mongo");
            }
#endif
            return names;
        }()};

        return providers;
    }

    // One storage of its own for a test, which opens it as a server does, once or several times
    class ContractStorage final
    {
    public:
        explicit ContractStorage(string_view provider)
        {
            static std::atomic_int32_t storage_number {};
            _name = strex("fo_contract_{}_{}", std::chrono::system_clock::now().time_since_epoch().count(), ++storage_number).str();

            // A test looks at the outcome of a failure itself, so the timer of the panic must not end the process
            _settings.SetupDefaultSettings();
            *OverrideContractSetting(_settings.DataBase.OpLogEnabled) = false;
            *OverrideContractSetting(_settings.DataBase.PanicShutdownTimeout) = std::numeric_limits<int32_t>::max();

            if (provider == "Memory") {
                _connection = strex("Memory {}", _name).str();
                _anchor = Open();
            }
#if FO_DATABASE_MONGO
            else if (provider == "Mongo") {
                _mongoUri = std::getenv("FO_TEST_MONGO_URI");
                _mongoDatabase = _name;
                _connection = strex("Mongo {} {}", _mongoUri, _name).str();
            }
#endif
            else {
                _dir = strex("{}/{}", fs::path_to_string(std::filesystem::temp_directory_path()), _name).str();
                _connection = strex("{} {}", provider, _dir).str();
            }
        }

        ContractStorage(const ContractStorage&) = delete;
        ContractStorage(ContractStorage&&) noexcept = delete;
        auto operator=(const ContractStorage&) = delete;
        auto operator=(ContractStorage&&) noexcept = delete;

        ~ContractStorage()
        {
            for (const auto& dir : {_dir, _logDir}) {
                if (!dir.empty()) {
                    std::error_code ec {};
                    std::filesystem::remove_all(std::filesystem::path {fs::make_path(dir)}, ec);
                }
            }

#if FO_DATABASE_MONGO
            if (!_mongoDatabase.empty()) {
                auto client {make_nptr(mongoc_client_new(_mongoUri.c_str()))};

                if (client) {
                    auto database {make_ptr(mongoc_client_get_database(client.get(), _mongoDatabase.c_str()))};
                    (void)mongoc_database_drop(database.get(), nullptr);
                    mongoc_database_destroy(database.get());
                    mongoc_client_destroy(client.get());
                }
            }
#endif
        }

        [[nodiscard]] auto Numbers() const noexcept -> hstring { return _numbers; }
        [[nodiscard]] auto OtherNumbers() const noexcept -> hstring { return _otherNumbers; }
        [[nodiscard]] auto Names() const noexcept -> hstring { return _names; }
        [[nodiscard]] auto PanicCount() const noexcept -> const std::atomic_int32_t& { return _panicCount; }
        [[nodiscard]] auto Settings() noexcept -> ptr<GlobalSettings> { return &_settings; }

        auto Open() -> DataBase
        {
            DataBaseCollectionSchemas schemas {{_numbers, DataBaseKeyType::IntId}, {_otherNumbers, DataBaseKeyType::IntId}, {_names, DataBaseKeyType::String}};
            auto db {ConnectToDataBase(&_settings, _connection, schemas, [this]() { ++_panicCount; })};
            (void)db.InitializeOpLogs();
            db.RestorePendingChanges();
            return db;
        }

        auto OpenStarted() -> DataBase
        {
            auto db {Open()};
            db.StartCommitChanges();
            return db;
        }

        // As a server leaves it when the storage fails and the process ends before the recovery
        void LeaveRecoveryLog(vector<string> commands)
        {
            _logDir = strex("{}/{}_log", fs::path_to_string(std::filesystem::temp_directory_path()), _name).str();
            string log_path {strex("{}/Pending.oplog", _logDir).str()};
            REQUIRE(fs::create_directories(_logDir));
            *OverrideContractSetting(_settings.DataBase.OpLogEnabled) = true;
            *OverrideContractSetting(_settings.DataBase.OpLogPath) = log_path;

            DataBaseRecoveryLog log {log_path};
            REQUIRE(log.Truncate());
            bool appended {log.Append(std::move(commands))};
            REQUIRE(appended);
        }

        auto CountCommandsInRecoveryLog() const -> size_t { return DataBaseRecoveryLog {_settings.DataBase.OpLogPath}.GetCommandsCount(); }

    private:
        GlobalSettings _settings {false};
        hash_storage _hashes {};
        hstring _numbers {_hashes.to_hashed_string("contract_numbers")};
        hstring _otherNumbers {_hashes.to_hashed_string("contract_other_numbers")};
        hstring _names {_hashes.to_hashed_string("contract_names")};
        string _name {};
        string _connection {};
        string _dir {};
        string _logDir {};
        string _mongoUri {};
        string _mongoDatabase {};
        std::atomic_int32_t _panicCount {};
        optional<DataBase> _anchor {}; // Keeps the records of a storage that lives in memory
    };

    // Reports of the expected mistakes, which would fail a test otherwise
    class ContractReports final
    {
    public:
        ContractReports()
        {
            exceptions::set_callback([this](string_view message, const stack_trace::catched_data&, bool) {
                scoped_lock locker {_locker};

                _messages.emplace_back(message);
            });
        }

        ContractReports(const ContractReports&) = delete;
        ContractReports(ContractReports&&) noexcept = delete;
        auto operator=(const ContractReports&) = delete;
        auto operator=(ContractReports&&) noexcept = delete;
        ~ContractReports() { exceptions::set_callback(std::move(_previous)); }

        auto Count(string_view text) const -> size_t
        {
            scoped_lock locker {_locker};
            return numeric_cast<size_t>(std::ranges::count_if(_messages, [text](const string& message) { return string_view {message}.find(text) != string_view::npos; }));
        }

    private:
        exceptions::callback _previous {exceptions::get_callback()};
        mutable mutex _locker {};
        vector<string> _messages FO_TSA_GUARDED_BY(_locker) {};
    };

    auto MakeRecord(int64_t value) -> AnyData::Document
    {
        AnyData::Document doc {};
        doc.Assign("Value", value);
        return doc;
    }

    auto GetValue(const DataBase& db, hstring collection_name, const DataBaseKey& id) -> optional<int64_t>
    {
        auto doc {db.Get(collection_name, id)};
        return !doc.Empty() ? optional<int64_t> {doc["Value"].AsInt64()} : std::nullopt;
    }

    auto NumberKey(int64_t value) -> DataBaseKey
    {
        return ident_t {value};
    }

    // The callbacks of a failure run after the barrier has returned
    auto WaitForCount(const std::atomic_int32_t& counter, int32_t expected) -> bool
    {
        nanotime deadline {nanotime::now() + std::chrono::seconds {20}};

        while (counter < expected && nanotime::now() < deadline) {
            coarse_sleep(std::chrono::milliseconds {1});
        }

        return counter == expected;
    }

    void RunThreads(int32_t count, const function<void(int32_t)>& body)
    {
        std::atomic_int32_t ready_threads {};
        vector<thread> threads {};
        vector<std::exception_ptr> errors {vector<std::exception_ptr>(numeric_cast<size_t>(count))};

        for (int32_t i {0}; i < count; i++) {
            threads.emplace_back(run_thread("Contract", [&, i] {
                try {
                    ++ready_threads;

                    while (ready_threads < count) {
                        std::this_thread::yield();
                    }

                    body(i);
                }
                catch (const std::exception&) {
                    errors[numeric_cast<size_t>(i)] = std::current_exception();
                }
            }));
        }

        for (auto& running : threads) {
            running.join();
        }

        for (const auto& error : errors) {
            if (error) {
                std::rethrow_exception(error);
            }
        }
    }
}

TEST_CASE("DataBaseContractStorageDeclaresWhetherItIsShared")
{
    auto provider {GENERATE(from_range(GetContractProviders()))};
    CAPTURE(provider);
    ContractStorage storage {provider};
    auto db {storage.OpenStarted()};

    CHECK(db.IsShared() == (provider != "JSON"));

    // Only a server of a database may still be busy with the writes of a process that is gone
    CHECK((db.GetOldWritesTime() > timespan::zero) == (provider == "Mongo"));

    if (!db.IsShared()) {
        CHECK_THROWS_AS(storage.Open(), DataBaseException);

        // The refused attempt has not touched the owner
        db.Insert(storage.Numbers(), NumberKey(1), MakeRecord(1));
        CHECK(db.WaitCommitChanges());
        CHECK(GetValue(db, storage.Numbers(), NumberKey(1)) == 1);
        return;
    }

    auto other_db {storage.OpenStarted()};
    db.Insert(storage.Numbers(), NumberKey(1), MakeRecord(1));
    CHECK(db.WaitCommitChanges());
    CHECK(GetValue(other_db, storage.Numbers(), NumberKey(1)) == 1);

    other_db.Update(storage.Numbers(), NumberKey(1), "Value", int64_t {2});
    CHECK(other_db.WaitCommitChanges());
    CHECK(GetValue(db, storage.Numbers(), NumberKey(1)) == 2);

    REQUIRE(db.TryInsert(storage.Names(), string {"name"}, MakeRecord(3)));
    CHECK_FALSE(other_db.TryInsert(storage.Names(), string {"name"}, MakeRecord(4)));
    CHECK(other_db.GetAllStringIds(storage.Names()) == vector<string> {"name"});
}

TEST_CASE("DataBaseContractKeepsTheOrderOfChanges")
{
    auto provider {GENERATE(from_range(GetContractProviders()))};
    CAPTURE(provider);
    ContractStorage storage {provider};
    ContractDocs expected {};

    struct Record
    {
        hstring CollectionName {};
        DataBaseKey Id {};
        string Name {};
    };

    vector<Record> records {};

    for (int64_t i {0}; i < 5; i++) {
        records.emplace_back(Record {.CollectionName = storage.Numbers(), .Id = NumberKey(i + 1), .Name = strex("number {}", i).str()});
        records.emplace_back(Record {.CollectionName = storage.OtherNumbers(), .Id = NumberKey(i + 1), .Name = strex("other {}", i).str()});
        records.emplace_back(Record {.CollectionName = storage.Names(), .Id = strex("имя: {}/%", i).str(), .Name = strex("name {}", i).str()});
    }

    auto check_records {[&](const DataBase& db) {
        for (const auto& record : records) {
            CAPTURE(record.Name);
            auto it {expected.find(record.Name)};
            CHECK(db.Get(record.CollectionName, record.Id) == (it != expected.end() ? it->second.Copy() : AnyData::Document {}));
        }
    }};

    {
        auto db {storage.OpenStarted()};
        random_generator random {20261226};

        for (int64_t step {0}; step < 1500; step++) {
            const auto& record {records[random.next_below(numeric_cast<uint32_t>(records.size()))]};
            auto it {expected.find(record.Name)};

            if (it == expected.end()) {
                auto doc {MakeRecord(step)};
                db.Insert(record.CollectionName, record.Id, doc);
                expected.emplace(record.Name, std::move(doc));
            }
            else if (random.next_below(6) == 0) {
                db.Delete(record.CollectionName, record.Id);
                expected.erase(it);
            }
            else {
                string field {strex("Field{}", random.next_below(4)).str()};
                db.Update(record.CollectionName, record.Id, field, step);
                it->second.Assign(field, step);
            }

            if (step % 400 == 0) {
                REQUIRE(db.WaitCommitChanges());
            }
        }

        check_records(db);
        REQUIRE(db.WaitCommitChanges());
        check_records(db);

        if (db.IsShared()) {
            check_records(storage.Open());
        }
    }

    check_records(storage.Open());
    CHECK(storage.PanicCount() == 0);
}

TEST_CASE("DataBaseContractWritesLargeBatches")
{
    auto provider {GENERATE(from_range(GetContractProviders()))};
    CAPTURE(provider);
    ContractStorage storage {provider};
    *OverrideContractSetting(storage.Settings()->DataBase.CommitBatchSize) = 100000;

    // More records and more bytes than one request to a storage may carry
    constexpr int64_t RECORDS_COUNT {2600};
    constexpr int64_t LONG_RECORDS_COUNT {20};
    string text(4000, 'x');
    string long_text(1000000, 'x');
    auto db {storage.Open()};

    for (int64_t i {1}; i <= RECORDS_COUNT; i++) {
        auto doc {MakeRecord(i)};
        doc.Assign("Text", i <= LONG_RECORDS_COUNT ? long_text : text);
        db.Insert(storage.Numbers(), NumberKey(i), doc);
    }
    for (int64_t i {1}; i <= RECORDS_COUNT; i++) {
        db.Update(storage.Numbers(), NumberKey(i), "Value", -i);
    }
    for (int64_t i {1}; i <= RECORDS_COUNT; i += 2) {
        db.Delete(storage.Numbers(), NumberKey(i));
    }

    db.StartCommitChanges();
    REQUIRE(db.WaitCommitChanges());

    auto ids {db.GetAllIntIds(storage.Numbers())};
    CHECK(ids.size() == numeric_cast<size_t>(RECORDS_COUNT / 2));

    vector<DataBaseKey> keys {};

    for (int64_t i {1}; i <= RECORDS_COUNT; i++) {
        keys.emplace_back(NumberKey(i));
    }

    auto docs {db.GetMany(storage.Numbers(), keys)};
    size_t wrong_docs {0};

    for (int64_t i {1}; i <= RECORDS_COUNT; i++) {
        const auto& doc {docs[numeric_cast<size_t>(i - 1)]};
        const string& expected_text {i <= LONG_RECORDS_COUNT ? long_text : text};
        bool as_expected {i % 2 != 0 ? doc.Empty() : !doc.Empty() && doc["Value"].AsInt64() == -i && doc["Text"].AsString() == expected_text};
        wrong_docs += as_expected ? 0 : 1;
    }

    CHECK(wrong_docs == 0);
}

TEST_CASE("DataBaseContractAppliesThePrefixBeforeARefusal")
{
    auto provider {GENERATE(from_range(GetContractProviders()))};
    CAPTURE(provider);
    ContractStorage storage {provider};

    constexpr int32_t CHANGES_COUNT {8};

    struct Change
    {
        DataBaseChangeType Type {};
        hstring CollectionName {};
        DataBaseKey Id {};
    };

    for (int32_t refused_change {0}; refused_change < CHANGES_COUNT; refused_change++) {
        CAPTURE(refused_change);
        int64_t first_id {refused_change * 100 + 1};

        vector<Change> changes {
            {.Type = DataBaseChangeType::Update, .CollectionName = storage.Numbers(), .Id = NumberKey(first_id)},
            {.Type = DataBaseChangeType::Update, .CollectionName = storage.Numbers(), .Id = NumberKey(first_id + 1)},
            {.Type = DataBaseChangeType::Insert, .CollectionName = storage.Numbers(), .Id = NumberKey(first_id + 2)},
            {.Type = DataBaseChangeType::Insert, .CollectionName = storage.Names(), .Id = strex("name {}", first_id).str()},
            {.Type = DataBaseChangeType::Delete, .CollectionName = storage.Numbers(), .Id = NumberKey(first_id + 3)},
            {.Type = DataBaseChangeType::Delete, .CollectionName = storage.Numbers(), .Id = NumberKey(first_id + 4)},
            {.Type = DataBaseChangeType::Update, .CollectionName = storage.Names(), .Id = strex("other name {}", first_id).str()},
            {.Type = DataBaseChangeType::Delete, .CollectionName = storage.OtherNumbers(), .Id = NumberKey(first_id)},
        };
        REQUIRE(changes.size() == numeric_cast<size_t>(CHANGES_COUNT));

        const auto& refused {changes[numeric_cast<size_t>(refused_change)]};

        {
            auto new_owner {storage.OpenStarted()};

            for (const auto& change : changes) {
                if (change.Type != DataBaseChangeType::Insert) {
                    new_owner.Insert(change.CollectionName, change.Id, MakeRecord(1));
                }
            }

            // A record that appears under the hands of its former owner belongs to the new one
            if (refused.Type == DataBaseChangeType::Insert) {
                new_owner.Insert(refused.CollectionName, refused.Id, MakeRecord(1));
            }

            REQUIRE(new_owner.WaitCommitChanges());
            new_owner.MarkRecords(refused.CollectionName, {refused.Id}, 7);
        }

        {
            auto former_owner {storage.Open()};
            std::atomic_int32_t refusals {};
            former_owner.SetRefusalCallback([&refusals]() { ++refusals; });
            former_owner.RaiseWriterNumber(6);

            for (const auto& change : changes) {
                if (change.Type == DataBaseChangeType::Insert) {
                    former_owner.Insert(change.CollectionName, change.Id, MakeRecord(2));
                }
                else if (change.Type == DataBaseChangeType::Update) {
                    former_owner.Update(change.CollectionName, change.Id, "Value", int64_t {2});
                }
                else {
                    former_owner.Delete(change.CollectionName, change.Id);
                }
            }

            former_owner.StartCommitChanges();
            CHECK_FALSE(former_owner.WaitCommitChanges());
            CHECK_FALSE(former_owner.InValidState());

            // Nothing can be saved or read after the refusal, not even in records of its own
            former_owner.Insert(storage.OtherNumbers(), NumberKey(first_id + 50), MakeRecord(3));
            CHECK_FALSE(former_owner.WaitCommitChanges());
            CHECK_THROWS_AS(former_owner.TryInsert(storage.OtherNumbers(), NumberKey(first_id + 51), MakeRecord(3)), DataBaseException);
            CHECK_THROWS_AS(former_owner.Get(storage.OtherNumbers(), NumberKey(first_id + 52)), DataBaseException);
            CHECK(WaitForCount(refusals, 1));
        }

        auto reader {storage.Open()};

        for (int32_t i {0}; i < CHANGES_COUNT; i++) {
            CAPTURE(i);
            const auto& change {changes[numeric_cast<size_t>(i)]};
            auto value {GetValue(reader, change.CollectionName, change.Id)};

            if (i >= refused_change) {
                CHECK(value == (change.Type != DataBaseChangeType::Insert || i == refused_change ? optional<int64_t> {1} : std::nullopt));
            }
            else {
                CHECK(value == (change.Type != DataBaseChangeType::Delete ? optional<int64_t> {2} : std::nullopt));
            }
        }

        CHECK_FALSE(reader.Valid(storage.OtherNumbers(), NumberKey(first_id + 50)));
        CHECK_FALSE(reader.Valid(storage.OtherNumbers(), NumberKey(first_id + 51)));
    }

    CHECK(storage.PanicCount() == 0);
}

TEST_CASE("DataBaseContractRefusesConditionalChangesOfAFormerOwner")
{
    auto provider {GENERATE(from_range(GetContractProviders()))};
    CAPTURE(provider);
    ContractStorage storage {provider};
    auto id {NumberKey(1)};

    {
        auto db {storage.OpenStarted()};
        REQUIRE(db.TryInsert(storage.Numbers(), id, MakeRecord(1)));
        db.MarkRecords(storage.Numbers(), {id}, 7);
    }

    for (int32_t operation {0}; operation < 2; operation++) {
        CAPTURE(operation);
        auto former_owner {storage.OpenStarted()};
        former_owner.RaiseWriterNumber(6);

        auto change_record {[&](int64_t expected) -> bool { return operation == 0 ? former_owner.CompareExchange(storage.Numbers(), id, "Value", expected, int64_t {2}) : former_owner.TryDelete(storage.Numbers(), id, MakeRecord(expected)); }};

        // The condition is judged first, a change that would not happen anyway stops nobody
        CHECK_FALSE(change_record(5));
        CHECK_FALSE(former_owner.TryInsert(storage.Numbers(), id, MakeRecord(5)));
        CHECK(former_owner.InValidState());
        CHECK_THROWS_AS(change_record(1), DataBaseException);
        CHECK_FALSE(former_owner.InValidState());
        CHECK(WaitForCount(storage.PanicCount(), operation + 1));
    }

    auto owner {storage.OpenStarted()};
    owner.RaiseWriterNumber(7);
    CHECK(owner.GetWriterNumber() == 7);
    owner.RaiseWriterNumber(3);
    CHECK(owner.GetWriterNumber() == 7);
    CHECK(owner.CompareExchange(storage.Numbers(), id, "Value", int64_t {1}, int64_t {2}));
    CHECK(owner.TryDelete(storage.Numbers(), id, MakeRecord(2)));
    CHECK_FALSE(owner.Valid(storage.Numbers(), id));
}

TEST_CASE("DataBaseContractKeepsMarksOutOfDocuments")
{
    auto provider {GENERATE(from_range(GetContractProviders()))};
    CAPTURE(provider);
    ContractStorage storage {provider};
    auto id {NumberKey(1)};
    auto other_id {NumberKey(2)};
    auto absent_id {NumberKey(3)};
    DataBaseKey name {string {"name"}};

    auto db {storage.OpenStarted()};
    db.Insert(storage.Numbers(), id, MakeRecord(1));
    db.Insert(storage.Numbers(), other_id, MakeRecord(2));
    db.Insert(storage.Names(), name, MakeRecord(3));

    // Marking waits for the changes that are queued already
    db.MarkRecords(storage.Numbers(), {id, other_id, absent_id}, 5);
    db.MarkRecords(storage.Names(), {name}, 4);
    CHECK(db.GetRecordMark(storage.Numbers(), id) == 5);
    CHECK(db.GetRecordMark(storage.Numbers(), other_id) == 5);
    CHECK(db.GetRecordMark(storage.Numbers(), absent_id) == 0);
    CHECK(db.GetRecordMark(storage.Names(), name) == 4);

    // Marks only grow
    db.MarkRecords(storage.Numbers(), {id}, 3);
    db.MarkRecords(storage.Numbers(), {other_id}, 8);
    CHECK(db.GetRecordMark(storage.Numbers(), id) == 5);
    CHECK(db.GetRecordMark(storage.Numbers(), other_id) == 8);

    CHECK_FALSE(db.Valid(storage.Numbers(), absent_id));
    CHECK(db.GetAllIntIds(storage.Numbers()).size() == 2);
    CHECK(db.Get(storage.Numbers(), id) == MakeRecord(1));
    CHECK(db.Get(storage.Names(), name) == MakeRecord(3));

    auto docs {db.GetMany(storage.Numbers(), {id, other_id})};
    REQUIRE(docs.size() == 2);
    CHECK(docs[0] == MakeRecord(1));
    CHECK(docs[1] == MakeRecord(2));

    CHECK_THROWS_AS(db.MarkRecords(storage.Numbers(), {id}, 0), DataBaseException);

    AnyData::Document reserved {MakeRecord(1)};
    reserved.Assign(string(DATABASE_MARK_FIELD), int64_t {1});
    CHECK_THROWS_AS(db.Insert(storage.Numbers(), absent_id, reserved), DataBaseException);
    CHECK_THROWS_AS(db.UpdateFields(storage.Numbers(), id, reserved), DataBaseException);
    CHECK_THROWS_AS(db.Update(storage.Numbers(), id, DATABASE_MARK_FIELD, int64_t {1}), DataBaseException);
    CHECK_THROWS_AS(db.TryInsert(storage.Numbers(), absent_id, reserved), DataBaseException);
    CHECK_THROWS_AS(db.TryUpdate(storage.Numbers(), id, reserved, MakeRecord(1)), DataBaseException);
    CHECK(db.InValidState());

    // The owner changes a marked record like any other
    db.RaiseWriterNumber(5);
    db.Update(storage.Numbers(), id, "Value", int64_t {10});
    db.Update(storage.Names(), name, "Value", int64_t {30});
    REQUIRE(db.WaitCommitChanges());
    CHECK(db.Get(storage.Numbers(), id) == MakeRecord(10));
    CHECK(db.Get(storage.Names(), name) == MakeRecord(30));
    CHECK(db.GetRecordMark(storage.Numbers(), id) == 5);
    CHECK(storage.PanicCount() == 0);
}

TEST_CASE("DataBaseContractKeepsTheMarkOfARecreatedRecord")
{
    auto provider {GENERATE(from_range(GetContractProviders()))};
    CAPTURE(provider);
    ContractStorage storage {provider};
    auto queued_id {NumberKey(1)};
    auto direct_id {NumberKey(2)};

    {
        auto db {storage.OpenStarted()};
        db.Insert(storage.Numbers(), queued_id, MakeRecord(1));
        db.Insert(storage.Numbers(), direct_id, MakeRecord(1));
        db.MarkRecords(storage.Numbers(), {queued_id, direct_id}, 7);
    }

    {
        // The owner knows the marks from reading the records
        auto db {storage.OpenStarted()};
        db.RaiseWriterNumber(7);
        CHECK(db.GetMany(storage.Numbers(), {queued_id, direct_id}).size() == 2);

        db.Delete(storage.Numbers(), queued_id);
        db.Insert(storage.Numbers(), queued_id, MakeRecord(2));
        CHECK(db.TryDelete(storage.Numbers(), direct_id, MakeRecord(1)));
        CHECK(db.TryInsert(storage.Numbers(), direct_id, MakeRecord(2)));
        REQUIRE(db.WaitCommitChanges());
        CHECK(db.GetRecordMark(storage.Numbers(), queued_id) == 7);
        CHECK(db.GetRecordMark(storage.Numbers(), direct_id) == 7);
    }

    auto former_owner {storage.OpenStarted()};
    former_owner.RaiseWriterNumber(6);
    former_owner.Update(storage.Numbers(), queued_id, "Value", int64_t {3});
    CHECK_FALSE(former_owner.WaitCommitChanges());
    CHECK(WaitForCount(storage.PanicCount(), 1));
}

TEST_CASE("DataBaseContractGoesOnPastMissingRecords")
{
    auto provider {GENERATE(from_range(GetContractProviders()))};
    CAPTURE(provider);
    ContractStorage storage {provider};
    ContractReports reports {};

    {
        auto db {storage.Open()};
        db.Insert(storage.Numbers(), NumberKey(1), MakeRecord(1));
        db.Update(storage.Numbers(), NumberKey(2), "Value", int64_t {2});
        db.Update(storage.Numbers(), NumberKey(1), "Value", int64_t {3});
        db.Delete(storage.Numbers(), NumberKey(4));
        db.Delete(storage.Numbers(), NumberKey(1));
        db.Delete(storage.Numbers(), NumberKey(5));
        db.Insert(storage.Names(), string {"last"}, MakeRecord(6));
        db.Update(storage.Names(), string {"nobody"}, "Value", int64_t {7});
        db.Update(storage.Names(), string {"last"}, "Value", int64_t {8});
        db.StartCommitChanges();
        REQUIRE(db.WaitCommitChanges());
        CHECK(db.InValidState());
    }

    auto reader {storage.Open()};
    CHECK(reader.GetAllIntIds(storage.Numbers()).empty());
    CHECK(reader.GetAllStringIds(storage.Names()) == vector<string> {"last"});
    CHECK(GetValue(reader, storage.Names(), string {"last"}) == 8);

    // The mistakes are counted, but a stream of them must not flood the log
    CHECK(reports.Count("Database change found no record") == 1);
    CHECK(storage.PanicCount() == 0);
}

TEST_CASE("DataBaseContractReportsAnUpdateOfADeletedRecord")
{
    auto provider {GENERATE(from_range(GetContractProviders()))};
    CAPTURE(provider);
    ContractStorage storage {provider};
    ContractReports reports {};

    {
        auto db {storage.Open()};
        db.Insert(storage.Numbers(), NumberKey(1), MakeRecord(1));
        db.Delete(storage.Numbers(), NumberKey(1));
        db.Update(storage.Numbers(), NumberKey(1), "Value", int64_t {2});
        db.Insert(storage.Numbers(), NumberKey(2), MakeRecord(3));
        db.StartCommitChanges();
        REQUIRE(db.WaitCommitChanges());
    }

    CHECK(storage.Open().GetAllIntIds(storage.Numbers()) == vector<ident_t> {ident_t {2}});
    CHECK(reports.Count("Database change found no record") == 1);
    CHECK(storage.PanicCount() == 0);
}

TEST_CASE("DataBaseContractDoesNotOverwriteAnExistingRecord")
{
    auto provider {GENERATE(from_range(GetContractProviders()))};
    CAPTURE(provider);
    ContractStorage storage {provider};
    ContractReports reports {};

    {
        auto db {storage.OpenStarted()};
        db.Insert(storage.Numbers(), NumberKey(2), MakeRecord(1));
        REQUIRE(db.WaitCommitChanges());
    }

    {
        auto db {storage.Open()};
        db.Insert(storage.Numbers(), NumberKey(1), MakeRecord(2));
        db.Insert(storage.Numbers(), NumberKey(2), MakeRecord(2));
        db.Insert(storage.Numbers(), NumberKey(3), MakeRecord(2));
        db.StartCommitChanges();
        CHECK_FALSE(db.WaitCommitChanges());
        CHECK_FALSE(db.InValidState());
    }

    CHECK(WaitForCount(storage.PanicCount(), 1));
    CHECK(reports.Count("already exists") == 1);

    auto reader {storage.Open()};
    CHECK(GetValue(reader, storage.Numbers(), NumberKey(2)) == 1);
    CHECK_FALSE(reader.Valid(storage.Numbers(), NumberKey(3)));
}

TEST_CASE("DataBaseContractLetsOneConditionalChangeWin")
{
    auto provider {GENERATE(from_range(GetContractProviders()))};
    CAPTURE(provider);
    ContractStorage storage {provider};

    constexpr int32_t THREADS_COUNT {8};
    vector<DataBase> connections {};
    connections.emplace_back(storage.OpenStarted());

    if (connections.front().IsShared()) {
        connections.emplace_back(storage.OpenStarted());
        connections.emplace_back(storage.OpenStarted());
    }

    for (int64_t round {1}; round <= 10; round++) {
        CAPTURE(round);
        auto id {NumberKey(round)};
        std::atomic_int32_t inserts {};
        std::atomic_int64_t inserted_value {};

        RunThreads(THREADS_COUNT, [&](int32_t index) {
            auto& db {connections[numeric_cast<size_t>(index) % connections.size()]};

            if (db.TryInsert(storage.Numbers(), id, MakeRecord(index + 1))) {
                ++inserts;
                inserted_value = index + 1;
            }
        });

        REQUIRE(inserts == 1);
        REQUIRE(GetValue(connections.back(), storage.Numbers(), id) == inserted_value.load());

        std::atomic_int32_t exchanges {};
        std::atomic_int64_t exchanged_value {};

        RunThreads(THREADS_COUNT, [&](int32_t index) {
            auto& db {connections[numeric_cast<size_t>(index) % connections.size()]};

            if (db.CompareExchange(storage.Numbers(), id, "Value", inserted_value.load(), int64_t {100} + index)) {
                ++exchanges;
                exchanged_value = int64_t {100} + index;
            }
        });

        REQUIRE(exchanges == 1);
        REQUIRE(GetValue(connections.front(), storage.Numbers(), id) == exchanged_value.load());

        std::atomic_int32_t deletes {};

        RunThreads(THREADS_COUNT, [&](int32_t index) {
            auto& db {connections[numeric_cast<size_t>(index) % connections.size()]};
            deletes += db.TryDelete(storage.Numbers(), id, {}) ? 1 : 0;
        });

        REQUIRE(deletes == 1);
        REQUIRE_FALSE(connections.back().Valid(storage.Numbers(), id));
    }

    CHECK(storage.PanicCount() == 0);
}

TEST_CASE("DataBaseContractComparesWholeTypedValues")
{
    auto provider {GENERATE(from_range(GetContractProviders()))};
    CAPTURE(provider);
    ContractStorage storage {provider};
    auto db {storage.OpenStarted()};
    auto id {NumberKey(1)};

    AnyData::Array numbers {};
    numbers.EmplaceBack(int64_t {1});
    numbers.EmplaceBack(string {"text"});
    AnyData::Dict nested {};
    nested.Emplace("Inner", int64_t {1});

    AnyData::Document doc {};
    doc.Assign("Int", int64_t {1});
    doc.Assign("BigInt", int64_t {9007199254740993});
    doc.Assign("Zero", int64_t {0});
    doc.Assign("Float", 1.0);
    doc.Assign("BigFloat", 1000000.0);
    doc.Assign("Bool", true);
    doc.Assign("String", string {"text"});
    doc.Assign("Empty", string {});
    doc.Assign("Array", AnyData::Value {std::move(numbers)});
    doc.Assign("Dict", AnyData::Value {std::move(nested)});
    doc.Assign("Counter", int64_t {0});
    REQUIRE(db.TryInsert(storage.Numbers(), id, doc));

    int64_t counter {0};

    auto check_condition {[&](string_view field, const AnyData::Value& expected, bool should_match) {
        CAPTURE(field, AnyData::ValueToString(expected), should_match);
        AnyData::Document condition {};
        condition.Assign(string(field), expected.Copy());
        AnyData::Document changes {};
        changes.Assign("Counter", counter + 1);
        CHECK(db.TryUpdate(storage.Numbers(), id, condition, changes) == should_match);
        counter += should_match ? 1 : 0;
        CHECK(db.Get(storage.Numbers(), id)["Counter"].AsInt64() == counter);
    }};

    check_condition("Int", int64_t {1}, true);
    check_condition("Int", int64_t {2}, false);
    check_condition("Int", 1.0, false);
    check_condition("Int", true, false);
    check_condition("Int", string {"1"}, false);
    check_condition("BigInt", int64_t {9007199254740993}, true);
    check_condition("BigInt", int64_t {9007199254740992}, false);
    check_condition("BigInt", 9007199254740992.0, false);
    check_condition("Zero", int64_t {0}, true);
    check_condition("Zero", false, false);
    check_condition("Zero", string {}, false);
    check_condition("Float", 1.0, true);
    check_condition("Float", int64_t {1}, false);
    check_condition("Float", 1.5, false);
    check_condition("Float", 1.0000000000000002, false);
    check_condition("BigFloat", 1000000.0, true);
    check_condition("BigFloat", 1000009.0, false);
    check_condition("Bool", true, true);
    check_condition("Bool", false, false);
    check_condition("Bool", int64_t {1}, false);
    check_condition("String", string {"text"}, true);
    check_condition("String", string {"Text"}, false);
    check_condition("String", string {"text "}, false);
    check_condition("Empty", string {}, true);
    check_condition("Empty", int64_t {0}, false);

    // A field that only contains the value is not equal to it
    check_condition("Array", int64_t {1}, false);
    check_condition("Array", string {"text"}, false);
    check_condition("Dict", int64_t {1}, false);
    check_condition("Dict.Inner", int64_t {1}, false);
    check_condition("Missing", int64_t {0}, false);
    check_condition("Missing", string {}, false);
    check_condition("Missing", false, false);

    AnyData::Document two_fields {};
    two_fields.Assign("Int", int64_t {1});
    two_fields.Assign("String", string {"other"});
    CHECK_FALSE(db.TryUpdate(storage.Numbers(), id, two_fields, MakeRecord(1)));
    CHECK_FALSE(db.TryDelete(storage.Numbers(), id, two_fields));
    two_fields.Assign("String", string {"text"});
    CHECK(db.TryUpdate(storage.Numbers(), id, two_fields, MakeRecord(1)));
    CHECK(GetValue(db, storage.Numbers(), id) == 1);

    // An empty condition asks only for the record itself
    CHECK(db.TryUpdate(storage.Numbers(), id, {}, MakeRecord(2)));
    CHECK_FALSE(db.TryUpdate(storage.Numbers(), NumberKey(2), {}, MakeRecord(2)));
    CHECK_FALSE(db.Valid(storage.Numbers(), NumberKey(2)));

    AnyData::Document nested_condition {};
    nested_condition.Assign("Dict", doc["Dict"].Copy());
    CHECK_THROWS_AS(db.TryUpdate(storage.Numbers(), id, nested_condition, MakeRecord(3)), DataBaseException);

    CHECK(db.TryDelete(storage.Numbers(), id, two_fields));
    CHECK_FALSE(db.TryDelete(storage.Numbers(), id, {}));
    CHECK(db.InValidState());
}

TEST_CASE("DataBaseContractConditionalChangeFollowsTheQueue")
{
    auto provider {GENERATE(from_range(GetContractProviders()))};
    CAPTURE(provider);
    ContractStorage storage {provider};
    *OverrideContractSetting(storage.Settings()->DataBase.CommitBatchSize) = 7;
    auto db {storage.OpenStarted()};
    optional<DataBase> reader {};

    if (db.IsShared()) {
        reader = storage.Open();
    }

    for (int64_t round {1}; round <= 10; round++) {
        CAPTURE(round);

        for (int64_t i {1}; i <= 50; i++) {
            db.Insert(storage.OtherNumbers(), NumberKey(round * 100 + i), MakeRecord(i));
        }

        REQUIRE(db.TryInsert(storage.Numbers(), NumberKey(round), MakeRecord(round)));
        CHECK(db.GetQueueState().PendingChanges == 0);

        if (reader) {
            CHECK(reader->GetAllIntIds(storage.OtherNumbers()).size() == numeric_cast<size_t>(round * 50));
        }
    }

    // Before the commits start the queue waits for the whole start, and the change can only go past it
    auto starting_db {[&]() -> optional<DataBase> {
        if (!db.IsShared()) {
            db = {};
        }

        return storage.Open();
    }()};
    starting_db->Insert(storage.OtherNumbers(), NumberKey(1), MakeRecord(1));
    CHECK(starting_db->TryInsert(storage.Numbers(), NumberKey(100), MakeRecord(100)));
    CHECK(starting_db->GetQueueState().PendingChanges == 1);
    starting_db->Update(storage.Numbers(), NumberKey(100), "Value", int64_t {101});
    CHECK_THROWS_AS(starting_db->TryDelete(storage.Numbers(), NumberKey(100), {}), DataBaseException);
    starting_db->ClearChanges();
    CHECK(GetValue(*starting_db, storage.Numbers(), NumberKey(100)) == 100);
}

TEST_CASE("DataBaseContractCounterNeverRepeatsANumber")
{
    auto provider {GENERATE(from_range(GetContractProviders()))};
    CAPTURE(provider);
    ContractStorage storage {provider};
    DataBaseKey id {string {"counter"}};

    constexpr int32_t THREADS_COUNT {6};
    constexpr int32_t BLOCKS_COUNT {12};
    constexpr int64_t MIN_VALUE {1000};
    vector<DataBase> connections {};
    connections.emplace_back(storage.OpenStarted());

    if (connections.front().IsShared()) {
        connections.emplace_back(storage.OpenStarted());
    }

    mutex blocks_locker {};
    vector<pair<int64_t, int64_t>> blocks {};

    RunThreads(THREADS_COUNT, [&](int32_t index) {
        auto& db {connections[numeric_cast<size_t>(index) % connections.size()]};

        for (int32_t i {0}; i < BLOCKS_COUNT; i++) {
            int64_t amount {1 + (index + i) % 3};
            int64_t last_taken {db.AdvanceCounter(storage.Names(), id, amount, MIN_VALUE)};

            scoped_lock locker {blocks_locker};

            blocks.emplace_back(last_taken, amount);
        }
    });

    std::ranges::sort(blocks);
    int64_t expected {MIN_VALUE};
    size_t torn_blocks {0};

    for (const auto& [last_taken, amount] : blocks) {
        torn_blocks += last_taken == expected ? 0 : 1;
        expected = last_taken + amount;
    }

    CHECK(torn_blocks == 0);
    CHECK(connections.back().AdvanceCounter(storage.Names(), id, 1, MIN_VALUE) == expected);

    // A higher minimum moves the counter forward, a lower one does not move it back
    CHECK(connections.front().AdvanceCounter(storage.Names(), id, 5, MIN_VALUE * 10) == MIN_VALUE * 10);
    CHECK(connections.back().AdvanceCounter(storage.Names(), id, 1, 0) == MIN_VALUE * 10 + 5);

    // Only the numbers that nobody has overtaken go back
    int64_t last_taken {connections.front().AdvanceCounter(storage.Names(), id, 10, 0)};
    CHECK_FALSE(connections.back().RewindCounter(storage.Names(), id, last_taken, last_taken));
    CHECK(connections.back().RewindCounter(storage.Names(), id, last_taken + 10, last_taken + 4));
    CHECK_FALSE(connections.front().RewindCounter(storage.Names(), id, last_taken + 10, last_taken + 4));
    CHECK(connections.front().RewindCounter(storage.Names(), id, last_taken + 3, last_taken + 4));
    CHECK(connections.front().AdvanceCounter(storage.Names(), id, 1, 0) == last_taken + 3);
    CHECK_THROWS_AS(connections.front().RewindCounter(storage.Names(), id, 5, 7), DataBaseException);
    CHECK_THROWS_AS(connections.front().AdvanceCounter(storage.Names(), id, 0, 0), DataBaseException);
    CHECK_THROWS_AS(connections.front().AdvanceCounter(storage.Names(), id, -1, 0), DataBaseException);
}

TEST_CASE("DataBaseContractBarrierWaitsOnlyForEarlierChanges")
{
    auto provider {GENERATE(from_range(GetContractProviders()))};
    CAPTURE(provider);
    ContractStorage storage {provider};
    *OverrideContractSetting(storage.Settings()->DataBase.CommitBatchSize) = 16;
    auto db {storage.Open()};
    optional<DataBase> reader {};

    if (db.IsShared()) {
        reader = storage.Open();
    }

    // Nothing is on its way yet, so there is nothing to wait for and nothing to promise
    CHECK(db.WaitCommitChanges());
    db.Insert(storage.Names(), string {"early"}, MakeRecord(1));
    CHECK_FALSE(db.WaitCommitChanges());
    db.StartCommitChanges();
    CHECK(db.WaitCommitChanges());

    std::atomic_bool stop {};
    std::atomic_int64_t produced {};
    thread producer {run_thread("ContractProducer", [&] {
        while (!stop) {
            // The queue is never empty, but it does not outgrow the storage either
            if (db.GetQueueState().PendingChanges < 100) {
                db.Insert(storage.OtherNumbers(), NumberKey(++produced), MakeRecord(1));
            }
            else {
                std::this_thread::yield();
            }
        }
    })};
    auto join_producer {scope_exit([&]() noexcept {
        stop = true;
        producer.join();
    })};

    size_t missed_changes {0};

    for (int64_t i {1}; i <= 30; i++) {
        db.Insert(storage.Numbers(), NumberKey(i), MakeRecord(i));
        REQUIRE(db.WaitCommitChanges());

        if (reader) {
            missed_changes += GetValue(*reader, storage.Numbers(), NumberKey(i)) == i ? 0 : 1;
        }
    }

    CHECK(missed_changes == 0);
}

TEST_CASE("DataBaseContractRestoresTheRestOfARecoveryLog")
{
    auto provider {GENERATE(from_range(GetContractProviders()))};
    CAPTURE(provider);
    ContractStorage storage {provider};

    // The names are for the storages that can't keep every field as it is
    auto make_changes {[](int64_t version) -> AnyData::Document {
        AnyData::Dict dict {};
        dict.Emplace("with.dot", version);
        dict.Emplace("with:colon", int64_t {2});
        dict.Emplace("$dollar", string {"text"});
        AnyData::Array list {};
        list.EmplaceBack(std::move(dict));
        AnyData::Document changes {};
        changes.Assign("List", AnyData::Value {std::move(list)});
        changes.Assign("Float", 0.1);
        changes.Assign("Value", version);
        return changes;
    }};
    vector<string> commands {
        "insert contract_numbers 1 {\"Float\":0.1,\"List\":[{\"$dollar\":\"text\",\"with.dot\":1,\"with:colon\":2}],\"Value\":1}",
        "insert contract_numbers 2 {\"Value\":5}",
        "update contract_numbers 1 {\"Float\":0.1,\"List\":[{\"$dollar\":\"text\",\"with.dot\":2,\"with:colon\":2}],\"Value\":2}",
        "delete contract_numbers 2",
        "update contract_numbers 1 {\"Float\":0.30000000000000004}",
    };

    for (size_t stored_changes {0}; stored_changes <= commands.size(); stored_changes++) {
        CAPTURE(stored_changes);

        {
            auto db {storage.OpenStarted()};
            vector<function<void()>> changes {};
            changes.emplace_back([&] { db.Insert(storage.Numbers(), NumberKey(1), make_changes(1)); });
            changes.emplace_back([&] { db.Insert(storage.Numbers(), NumberKey(2), MakeRecord(5)); });
            changes.emplace_back([&] { db.UpdateFields(storage.Numbers(), NumberKey(1), make_changes(2)); });
            changes.emplace_back([&] { db.Delete(storage.Numbers(), NumberKey(2)); });
            changes.emplace_back([&] { db.Update(storage.Numbers(), NumberKey(1), "Float", 0.30000000000000004); });

            for (size_t i {0}; i < stored_changes; i++) {
                changes[i]();
            }

            REQUIRE(db.WaitCommitChanges());
        }

        storage.LeaveRecoveryLog(commands);

        {
            auto db {storage.OpenStarted()};
            auto doc {db.Get(storage.Numbers(), NumberKey(1))};
            CHECK(doc["Value"].AsInt64() == 2);
            CHECK(doc["Float"].AsDouble() == 0.30000000000000004);
            CHECK(doc["List"].AsArray()[0].AsDict()["with.dot"].AsInt64() == 2);
            CHECK(doc["List"].AsArray()[0].AsDict()["$dollar"].AsString() == "text");
            CHECK_FALSE(db.Valid(storage.Numbers(), NumberKey(2)));

            db.Delete(storage.Numbers(), NumberKey(1));
            REQUIRE(db.WaitCommitChanges());
        }

        CHECK(storage.CountCommandsInRecoveryLog() == 0);
    }

    CHECK(storage.PanicCount() == 0);
}

TEST_CASE("DataBaseContractKeepsAcknowledgedChangesAfterReopening")
{
    auto provider {GENERATE(from_range(GetContractProviders()))};
    CAPTURE(provider);
    ContractStorage storage {provider};

    for (int64_t round {0}; round < 4; round++) {
        CAPTURE(round);
        auto db {storage.OpenStarted()};
        CHECK(db.GetAllIntIds(storage.Numbers()).size() == numeric_cast<size_t>(round * 2));

        for (int64_t i {0}; i < round; i++) {
            CHECK(GetValue(db, storage.Numbers(), NumberKey(i * 2 + 1)) == i + 100);
            CHECK(GetValue(db, storage.Numbers(), NumberKey(i * 2 + 2)) == i);
        }

        db.Insert(storage.Numbers(), NumberKey(round * 2 + 1), MakeRecord(round));
        CHECK(db.TryInsert(storage.Numbers(), NumberKey(round * 2 + 2), MakeRecord(round)));

        // Closing writes the rest of the queue
        db.UpdateFields(storage.Numbers(), NumberKey(round * 2 + 1), MakeRecord(round + 100));
    }
}

FO_END_NAMESPACE
