// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "DataBase-Memory.h"
#include "DataBase-Mongo.h"
#include "DataBase-SQLite.h"
#include "DataBase.h"
#include "DataBaseSerialization.h"
#include "DiskFileSystem.h"

#if FO_DATABASE_SQLITE
FO_DISABLE_WARNINGS_PUSH()
#include "sqlite3.h"
FO_DISABLE_WARNINGS_POP()
#endif

#include <filesystem>

FO_BEGIN_NAMESPACE

namespace
{
    using DataBaseMemory::WriteFate;

    template<typename T>
    auto FixedSettingForOverride(const T& setting) noexcept -> ptr<T>
    {
        return const_cast<T*>(&setting);
    }

    class TestDataBase final : public DataBaseImpl
    {
    public:
        explicit TestDataBase(DataBaseSettings& db_settings, DataBaseStringKeyEscaping string_key_escaping = DataBaseStringKeyEscaping::Raw, DataBasePanicCallback panic_callback = nullptr) :
            DataBaseImpl(SettingsPtr(db_settings), std::move(panic_callback)),
            _stringKeyEscaping {string_key_escaping}
        {
            // _hashes (member) must outlive _collectionKeyTypes/_collectionNames in the base class,
            // because the hstrings registered below hold pointers into _hashes._hashStorage
            InitializeCollections({
                {_hashes.to_hashed_string("test_collection"), DataBaseKeyType::IntId},
                {_hashes.to_hashed_string("test_string_collection"), DataBaseKeyType::String},
            });
            StartCommitThread();
        }

        ~TestDataBase() override { StopCommitThread(); }

        [[nodiscard]] auto IsShared() const noexcept -> bool override { return false; }
        [[nodiscard]] auto GetStringKeyEscaping() const noexcept -> DataBaseStringKeyEscaping override { return _stringKeyEscaping; }

        [[nodiscard]] auto GetRecordReadCount(ident_t id) const -> size_t
        {
            scoped_lock locker {_readStatsLocker};
            return _recordReadCount.contains(id) ? _recordReadCount.at(id) : 0;
        }

        auto GetAllIds(hstring collection_name) const -> vector<DataBaseKey>
        {
            auto key_type {GetCollectionKeyType(collection_name)};
            auto ids {GetAllRecordIds(collection_name)};

            for (auto& id : ids) {
                if (GetDbKeyType(id) != key_type) {
                    throw DataBaseException("Database collection returned invalid key type", collection_name, id);
                }

                if (key_type == DataBaseKeyType::String) {
                    const auto& value {std::get<string>(id)};

                    if (!strvex(value).is_valid_utf8()) {
                        throw DataBaseException("Invalid database string key utf8", value);
                    }
                }
            }

            return ids;
        }

        auto GetAllRecordIds(hstring collection_name) const -> vector<DataBaseKey> override
        {
            vector<DataBaseKey> ids {};

            {
                scoped_lock locker {_collectionsLocker};

                _listingsCount++;

                if (_collections.count(collection_name) != 0) {
                    for (const auto& id : _collections.at(collection_name) | std::views::keys) {
                        ids.emplace_back(id);
                    }
                }
            }

            function<void()> callback {};

            {
                scoped_lock locker {_callbackLocker};

                callback = std::move(_onGetAllRecordIds);
                _onGetAllRecordIds = {};
            }

            if (callback) {
                callback();
            }

            return ids;
        }

        void PrimeRecord(hstring collection_name, ident_t id, const AnyData::Document& doc) { PrimeRecord(collection_name, DataBaseKey {id}, doc); }

        void PrimeRecord(hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc)
        {
            scoped_lock locker {_collectionsLocker};

            _collections[collection_name][id] = doc.Copy();
        }

        auto SnapshotRecord(hstring collection_name, ident_t id) const -> AnyData::Document { return SnapshotRecord(collection_name, DataBaseKey {id}); }

        auto SnapshotRecord(hstring collection_name, const DataBaseKey& id) const -> AnyData::Document
        {
            scoped_lock locker {_collectionsLocker};

            if (_collections.count(collection_name) == 0) {
                return {};
            }

            const auto& collection {_collections.at(collection_name)};
            auto it {collection.find(id)};
            return it != collection.end() ? it->second.Copy() : AnyData::Document {};
        }

        void SetOnGetRecord(function<void()> callback)
        {
            scoped_lock locker {_callbackLocker};

            _onGetRecord = std::move(callback);
        }

        // Runs once, after a key listing has been taken and before it is returned
        void SetOnGetAllRecordIds(function<void()> callback)
        {
            scoped_lock locker {_callbackLocker};

            _onGetAllRecordIds = std::move(callback);
        }

        void SetBackendWriteFailure(bool enabled = true)
        {
            scoped_lock locker {_collectionsLocker};

            _failBackendWrites = enabled;
        }

        // Each count is the number of writes that still reach the storage before the caller of the next one loses the answer
        void SetWriteFailuresAfter(vector<size_t> counts)
        {
            scoped_lock locker {_collectionsLocker};

            _writesBeforeFailures = std::move(counts);
            _writesSinceFailure = 0;
        }

        // The next conditional change happens, but its caller does not learn about it
        void LoseConditionalAnswer()
        {
            scoped_lock locker {_collectionsLocker};

            _loseConditionalAnswer = true;
        }

        // The caller of the next conditional change loses the answer while the change is on its way, and the storage makes it
        // only when it is asked for the second time whether it is ready
        void DelayConditionalChange()
        {
            scoped_lock locker {_collectionsLocker};

            _delayConditionalChange = true;
        }

        void SetReconnectTime(std::chrono::milliseconds time)
        {
            scoped_lock locker {_collectionsLocker};

            _reconnectTime = time;
        }

        // Outlives the storage, so a test can see what its stop has written
        void SetAppliedWritesCounter(ptr<std::atomic_size_t> counter)
        {
            scoped_lock locker {_collectionsLocker};

            _appliedWritesCounter = counter;
        }

        auto GetFailuresLeft() const -> size_t
        {
            scoped_lock locker {_collectionsLocker};
            return _writesBeforeFailures.size();
        }

        void SetWritesPerCall(size_t count)
        {
            scoped_lock locker {_collectionsLocker};

            _writesPerCall = count;
        }

        auto GetBatchSizes() const -> vector<size_t>
        {
            scoped_lock locker {_collectionsLocker};
            return _batchSizes;
        }

        auto GetListingsCount() const -> size_t
        {
            scoped_lock locker {_collectionsLocker};
            return _listingsCount;
        }

        auto GetReconnectsCount() const -> size_t
        {
            scoped_lock locker {_collectionsLocker};
            return _reconnectsCount;
        }

        void ExpectWaitingCall()
        {
            scoped_lock locker {_waitingLocker};

            _callWaits = false;
        }

        // Returns false when no call has gone to wait for other changes since ExpectWaitingCall
        auto WaitUntilCallWaits() -> bool
        {
            unique_lock locker {_waitingLocker};
            return _waitingCv.wait_for(locker, std::chrono::seconds {30}, [this]() FO_TSA_REQUIRES(_waitingLocker) { return _callWaits; });
        }

        void WaitUntilCommitOperationWrittenToOpLog(size_t count = 1)
        {
            unique_lock locker {_mirrorLocker};

            _mirrorCv.wait(locker, [this, count]() FO_TSA_REQUIRES(_mirrorLocker) { return _mirroredOperations >= count; });
        }

        void WaitUntilPendingChangesRestored()
        {
            unique_lock locker {_restoreLocker};

            _restoreCv.wait(locker, [this]() FO_TSA_REQUIRES(_restoreLocker) { return _pendingChangesRestored; });
        }

        void BlockRecordRead(ident_t id)
        {
            scoped_lock locker {_blockedReadLocker};

            _blockedReadEnabled = true;
            _blockedReadId = id;
            _blockedReadEntered = false;
        }

        void WaitUntilBlockedReadEntered()
        {
            unique_lock locker {_blockedReadLocker};

            _blockedReadCv.wait(locker, [this]() FO_TSA_REQUIRES(_blockedReadLocker) { return _blockedReadEntered; });
        }

        auto WaitUntilBlockedReadEntered(std::chrono::nanoseconds timeout) -> bool
        {
            unique_lock locker {_blockedReadLocker};
            return _blockedReadCv.wait_for(locker, timeout, [this]() FO_TSA_REQUIRES(_blockedReadLocker) { return _blockedReadEntered; });
        }

        void UnblockRecordRead()
        {
            {
                scoped_lock locker {_blockedReadLocker};

                _blockedReadEnabled = false;
                _blockedReadAfterCopy = false;
            }

            _blockedReadCv.notify_all();
        }

        // Holds a read after it has fetched the record, so the backend can change between the fetch and its check
        void BlockRecordReadAfterCopy(ident_t id)
        {
            scoped_lock locker {_blockedReadLocker};

            _blockedReadEnabled = true;
            _blockedReadAfterCopy = true;
            _blockedReadId = id;
            _blockedReadEntered = false;
        }

        void BlockRecordWrite(ident_t id)
        {
            scoped_lock locker {_blockedWriteLocker};

            _blockedWriteEnabled = true;
            _blockedWriteId = id;
            _blockedWriteEntered = false;
        }

        void WaitUntilBlockedWriteEntered()
        {
            unique_lock locker {_blockedWriteLocker};

            _blockedWriteCv.wait(locker, [this]() FO_TSA_REQUIRES(_blockedWriteLocker) { return _blockedWriteEntered; });
        }

        void UnblockRecordWrite()
        {
            {
                scoped_lock locker {_blockedWriteLocker};

                _blockedWriteEnabled = false;
            }

            _blockedWriteCv.notify_all();
        }

        void BlockSnapshot()
        {
            scoped_lock locker {_snapshotTestLocker};

            _snapshotBlocked = true;
            _snapshotEntered = false;
        }

        auto GetSnapshotsCount() const -> size_t
        {
            scoped_lock locker {_snapshotTestLocker};
            return _snapshotsCount;
        }

        void WaitUntilSnapshotEntered()
        {
            unique_lock locker {_snapshotTestLocker};

            _snapshotTestCv.wait(locker, [this]() FO_TSA_REQUIRES(_snapshotTestLocker) { return _snapshotEntered; });
        }

        void UnblockSnapshot()
        {
            {
                scoped_lock locker {_snapshotTestLocker};

                _snapshotBlocked = false;
            }

            _snapshotTestCv.notify_all();
        }

    protected:
        void EnsureCollection(hstring collection_name, DataBaseKeyType key_type) override
        {
            ignore_unused(key_type);

            scoped_lock locker {_collectionsLocker};

            _collections.try_emplace(collection_name);
        }

        auto TryReconnect() -> bool override
        {
            std::chrono::milliseconds reconnect_time {};

            {
                scoped_lock locker {_collectionsLocker};

                reconnect_time = _reconnectTime;
            }

            if (reconnect_time != std::chrono::milliseconds {}) {
                coarse_sleep(reconnect_time);
            }

            scoped_lock locker {_collectionsLocker};

            _reconnectsCount++;

            if (_lateWrite.has_value()) {
                if (!std::exchange(_lateWriteAwaited, true)) {
                    return false;
                }

                (void)ApplyConditionalWrite(*_lateWrite, _lateExpected, _lateWriterNumber);
                _lateWrite.reset();
            }

            return !_failBackendWrites;
        }

        void OnWaitForChanges() override
        {
            {
                scoped_lock locker {_waitingLocker};

                _callWaits = true;
            }

            _waitingCv.notify_all();
        }

        void OnChangesWrittenToOpLog(size_t count) override
        {
            {
                scoped_lock locker {_mirrorLocker};

                _mirroredOperations += count;
            }

            _mirrorCv.notify_all();
        }

        void OnPendingChangesRestored() override
        {
            {
                scoped_lock locker {_restoreLocker};

                _pendingChangesRestored = true;
            }

            _restoreCv.notify_all();
        }

        auto GetRecords(hstring collection_name, const vector<DataBaseKey>& ids) const -> vector<AnyData::Document> override
        {
            return vec_transform(ids, [&](const DataBaseKey& id) -> AnyData::Document { return ReadRecord(collection_name, id); });
        }

        auto WriteRecords(const_span<DataBaseWrite> writes, int64_t writer_number) -> DataBaseWriteResult override
        {
            DataBaseWriteResult result {};
            size_t writes_limit {writes.size()};

            {
                scoped_lock locker {_collectionsLocker};

                _batchSizes.emplace_back(writes.size());

                if (_writesPerCall != 0) {
                    writes_limit = std::min(writes_limit, _writesPerCall);
                }
            }

            for (const auto& write : writes.first(writes_limit)) {
                if (write.Type == DataBaseChangeType::Update) {
                    WaitWhileWriteIsBlocked(write.RecordId);
                }

                scoped_lock locker {_collectionsLocker};

                if (_failBackendWrites) {
                    throw DataBaseException("Simulated database write failure");
                }
                if (!_writesBeforeFailures.empty() && _writesBeforeFailures.front() == _writesSinceFailure) {
                    _writesBeforeFailures.erase(_writesBeforeFailures.begin());
                    _writesSinceFailure = 0;
                    throw DataBaseException("Simulated lost answer to a database write");
                }

                auto& collection {_collections[write.CollectionName]};
                auto it {collection.try_emplace(write.RecordId).first};
                bool applied {ApplyWrite(it->second, write, writer_number, result)};

                if (it->second.Empty()) {
                    collection.erase(it);
                }
                if (!applied) {
                    break;
                }

                _writesSinceFailure++;

                if (_appliedWritesCounter) {
                    ++*_appliedWritesCounter;
                }
            }

            return result;
        }

        auto WriteRecordIf(const DataBaseWrite& write, const AnyData::Document& expected, int64_t writer_number) -> DataBaseConditionResult override
        {
            WaitWhileWriteIsBlocked(write.RecordId);

            scoped_lock locker {_collectionsLocker};

            if (_failBackendWrites) {
                throw DataBaseException("Simulated database write failure");
            }

            if (std::exchange(_delayConditionalChange, false)) {
                _lateDoc = write.Doc->Copy();
                _lateExpected = expected.Copy();
                _lateWriterNumber = writer_number;
                _lateWrite = write;
                _lateWrite->Doc = &_lateDoc;
                throw DataBaseException("Simulated lost answer to a running conditional database write");
            }

            auto result {ApplyConditionalWrite(write, expected, writer_number)};

            if (std::exchange(_loseConditionalAnswer, false)) {
                throw DataBaseException("Simulated lost answer to a conditional database write");
            }

            return result;
        }

        void WriteMarks(hstring collection_name, const vector<DataBaseKey>& ids, int64_t mark) override
        {
            for (const auto& id : ids) {
                WaitWhileWriteIsBlocked(id);
            }

            scoped_lock locker {_collectionsLocker};

            for (const auto& id : ids) {
                if (auto it {_collections[collection_name].find(id)}; it != _collections[collection_name].end()) {
                    (void)RaiseDocumentMark(it->second, mark);
                }
            }
        }

        auto CreateSnapshotData() -> vector<uint8_t> override
        {
            {
                unique_lock locker {_snapshotTestLocker};

                _snapshotEntered = true;
                _snapshotsCount++;
                _snapshotTestCv.notify_all();
                _snapshotTestCv.wait(locker, [this]() FO_TSA_REQUIRES(_snapshotTestLocker) { return !_snapshotBlocked; });
            }

            return vector<uint8_t> {1, 2, 3, 4};
        }

    private:
        static auto SettingsPtr(DataBaseSettings& settings) noexcept -> ptr<DataBaseSettings> { return &settings; }

        auto ReadRecord(hstring collection_name, const DataBaseKey& id) const -> AnyData::Document
        {
            {
                scoped_lock locker {_readStatsLocker};

                _recordReadCount[id]++;
            }

            bool block_after_copy {false};

            {
                unique_lock locker {_blockedReadLocker};

                if (_blockedReadEnabled && _blockedReadId == id) {
                    if (_blockedReadAfterCopy) {
                        block_after_copy = true;
                    }
                    else {
                        _blockedReadEntered = true;
                        _blockedReadCv.notify_all();
                        _blockedReadCv.wait(locker, [this]() FO_TSA_REQUIRES(_blockedReadLocker) { return !_blockedReadEnabled; });
                    }
                }
            }

            {
                function<void()> callback {};
                {
                    scoped_lock locker {_callbackLocker};

                    callback = std::move(_onGetRecord);
                    _onGetRecord = {};
                }

                if (callback) {
                    callback();
                }
            }

            AnyData::Document record {CopyStoredRecord(collection_name, id)};

            if (block_after_copy) {
                unique_lock locker {_blockedReadLocker};

                _blockedReadEntered = true;
                _blockedReadCv.notify_all();
                _blockedReadCv.wait(locker, [this]() FO_TSA_REQUIRES(_blockedReadLocker) { return !_blockedReadEnabled; });
            }

            return record;
        }

        DataBaseConditionResult ApplyConditionalWrite(const DataBaseWrite& write, const AnyData::Document& expected, int64_t writer_number) FO_TSA_REQUIRES(_collectionsLocker)
        {
            auto& collection {_collections[write.CollectionName]};
            auto it {collection.try_emplace(write.RecordId).first};
            auto result {ApplyWriteIf(it->second, write, expected, writer_number)};

            if (it->second.Empty()) {
                collection.erase(it);
            }

            return result;
        }

        void WaitWhileWriteIsBlocked(const DataBaseKey& id)
        {
            unique_lock locker {_blockedWriteLocker};

            if (_blockedWriteEnabled && _blockedWriteId == id) {
                _blockedWriteEntered = true;
                _blockedWriteCv.notify_all();
                _blockedWriteCv.wait(locker, [this]() FO_TSA_REQUIRES(_blockedWriteLocker) { return !_blockedWriteEnabled; });
            }
        }

        auto CopyStoredRecord(hstring collection_name, const DataBaseKey& id) const -> AnyData::Document
        {
            scoped_lock locker {_collectionsLocker};

            if (_collections.count(collection_name) == 0) {
                return {};
            }

            const auto& collection {_collections.at(collection_name)};
            auto it {collection.find(id)};
            return it != collection.end() ? it->second.Copy() : AnyData::Document {};
        }

        hash_storage _hashes {};
        DataBaseStringKeyEscaping _stringKeyEscaping {};
        mutable mutex _collectionsLocker {};
        mutable mutex _callbackLocker {};
        mutable mutex _blockedReadLocker {};
        mutable mutex _blockedWriteLocker {};
        mutable mutex _readStatsLocker {};
        mutable mutex _mirrorLocker {};
        mutable mutex _restoreLocker {};
        mutable mutex _snapshotTestLocker {};
        mutable mutex _waitingLocker {};
        mutable std::condition_variable_any _blockedReadCv {};
        mutable std::condition_variable_any _blockedWriteCv {};
        mutable std::condition_variable_any _mirrorCv {};
        mutable std::condition_variable_any _restoreCv {};
        mutable std::condition_variable_any _snapshotTestCv {};
        std::condition_variable_any _waitingCv {};
        mutable DataBase::Collections _collections FO_TSA_GUARDED_BY(_collectionsLocker) {};
        mutable size_t _listingsCount FO_TSA_GUARDED_BY(_collectionsLocker) {};
        mutable unordered_map<DataBaseKey, size_t> _recordReadCount FO_TSA_GUARDED_BY(_readStatsLocker) {};
        mutable function<void()> _onGetRecord FO_TSA_GUARDED_BY(_callbackLocker) {};
        mutable function<void()> _onGetAllRecordIds FO_TSA_GUARDED_BY(_callbackLocker) {};
        mutable bool _blockedReadEnabled FO_TSA_GUARDED_BY(_blockedReadLocker) {};
        mutable bool _blockedReadEntered FO_TSA_GUARDED_BY(_blockedReadLocker) {};
        mutable DataBaseKey _blockedReadId FO_TSA_GUARDED_BY(_blockedReadLocker) {ident_t {}};
        mutable bool _blockedReadAfterCopy FO_TSA_GUARDED_BY(_blockedReadLocker) {};
        bool _blockedWriteEnabled FO_TSA_GUARDED_BY(_blockedWriteLocker) {};
        bool _blockedWriteEntered FO_TSA_GUARDED_BY(_blockedWriteLocker) {};
        DataBaseKey _blockedWriteId FO_TSA_GUARDED_BY(_blockedWriteLocker) {ident_t {}};
        size_t _mirroredOperations FO_TSA_GUARDED_BY(_mirrorLocker) {};
        bool _pendingChangesRestored FO_TSA_GUARDED_BY(_restoreLocker) {};
        bool _failBackendWrites FO_TSA_GUARDED_BY(_collectionsLocker) {};
        vector<size_t> _writesBeforeFailures FO_TSA_GUARDED_BY(_collectionsLocker) {};
        size_t _writesSinceFailure FO_TSA_GUARDED_BY(_collectionsLocker) {};
        size_t _writesPerCall FO_TSA_GUARDED_BY(_collectionsLocker) {};
        vector<size_t> _batchSizes FO_TSA_GUARDED_BY(_collectionsLocker) {};
        bool _loseConditionalAnswer FO_TSA_GUARDED_BY(_collectionsLocker) {};
        bool _delayConditionalChange FO_TSA_GUARDED_BY(_collectionsLocker) {};
        optional<DataBaseWrite> _lateWrite FO_TSA_GUARDED_BY(_collectionsLocker) {};
        AnyData::Document _lateDoc FO_TSA_GUARDED_BY(_collectionsLocker) {};
        AnyData::Document _lateExpected FO_TSA_GUARDED_BY(_collectionsLocker) {};
        int64_t _lateWriterNumber FO_TSA_GUARDED_BY(_collectionsLocker) {};
        bool _lateWriteAwaited FO_TSA_GUARDED_BY(_collectionsLocker) {};
        std::chrono::milliseconds _reconnectTime FO_TSA_GUARDED_BY(_collectionsLocker) {};
        nptr<std::atomic_size_t> _appliedWritesCounter FO_TSA_GUARDED_BY(_collectionsLocker) {};
        size_t _reconnectsCount FO_TSA_GUARDED_BY(_collectionsLocker) {};
        bool _callWaits FO_TSA_GUARDED_BY(_waitingLocker) {};
        bool _snapshotBlocked FO_TSA_GUARDED_BY(_snapshotTestLocker) {};
        bool _snapshotEntered FO_TSA_GUARDED_BY(_snapshotTestLocker) {};
        size_t _snapshotsCount FO_TSA_GUARDED_BY(_snapshotTestLocker) {};
    };

    // A call in a thread of its own, for the tests that look at the database while the call waits
    class BackgroundCall final
    {
    public:
        explicit BackgroundCall(function<void()> call) :
            _thread {run_thread("BackgroundCall", [this, call = std::move(call)] {
                try {
                    call();
                }
                catch (const std::exception&) {
                    _failed = true;
                }

                _finished = true;
            })}
        {
        }

        BackgroundCall(const BackgroundCall&) = delete;
        BackgroundCall(BackgroundCall&&) noexcept = delete;
        auto operator=(const BackgroundCall&) = delete;
        auto operator=(BackgroundCall&&) noexcept = delete;

        ~BackgroundCall()
        {
            if (_thread.joinable()) {
                _thread.join();
            }
        }

        [[nodiscard]] auto IsFinished() const noexcept -> bool { return _finished; }

        // Returns false when the call has thrown
        auto Wait() -> bool
        {
            _thread.join();
            return !_failed;
        }

    private:
        std::atomic_bool _failed {};
        std::atomic_bool _finished {};
        thread _thread;
    };

    auto MakeDoc(std::initializer_list<pair<string_view, int64_t>> values) -> AnyData::Document
    {
        AnyData::Document doc {};

        for (const auto& [key, value] : values) {
            doc.Assign(string(key), value);
        }

        return doc;
    }

    auto MakeComplexDoc() -> AnyData::Document
    {
        AnyData::Array values {};
        values.EmplaceBack(numeric_cast<int64_t>(7));
        values.EmplaceBack(2.5);
        values.EmplaceBack(false);
        values.EmplaceBack(string {"array"});

        AnyData::Dict nested {};
        nested.Emplace("flag", true);
        nested.Emplace("label", string {"nested"});
        nested.Emplace("score", numeric_cast<int64_t>(9));

        AnyData::Document doc {};
        doc.Assign("int", numeric_cast<int64_t>(42));
        doc.Assign("float", 3.25);
        doc.Assign("bool", true);
        doc.Assign("string", string {"text"});
        doc.Assign("array", AnyData::Value {std::move(values)});
        doc.Assign("dict", AnyData::Value {std::move(nested)});
        return doc;
    }

    void CheckComplexDoc(const AnyData::Document& doc)
    {
        REQUIRE(!doc.Empty());
        CHECK(doc["int"].AsInt64() == 42);
        CHECK(doc["float"].AsDouble() == 3.25);
        CHECK(doc["bool"].AsBool());
        CHECK(doc["string"].AsString() == "text");

        const auto& values {doc["array"].AsArray()};
        REQUIRE(values.Size() == 4);
        CHECK(values[0].AsInt64() == 7);
        CHECK(values[1].AsDouble() == 2.5);
        CHECK_FALSE(values[2].AsBool());
        CHECK(values[3].AsString() == "array");

        const auto& nested {doc["dict"].AsDict()};
        REQUIRE(nested.Size() == 3);
        CHECK(nested["flag"].AsBool());
        CHECK(nested["label"].AsString() == "nested");
        CHECK(nested["score"].AsInt64() == 9);
    }

    class ScopedRecoveryLogs final
    {
    public:
        explicit ScopedRecoveryLogs(string_view test_name)
        {
            auto unique_suffix {std::chrono::steady_clock::now().time_since_epoch().count()};
            string dir_name {strex("lf-db-tests-{}-{}", test_name, unique_suffix).str()};

            _dir = std::filesystem::temp_directory_path() / std::filesystem::path {fs::make_path(dir_name)};
            std::filesystem::create_directories(_dir);
            _pendingPath = fs::path_to_string(_dir / "DbPendingChanges.oplog");
            _committedPath = fs::path_to_string(_dir / "DbPendingChanges-committed.oplog");
        }

        ~ScopedRecoveryLogs()
        {
            std::error_code ec {};
            std::filesystem::remove_all(_dir, ec);
        }

        [[nodiscard]] auto Dir() const -> ptr<const std::filesystem::path> { return &_dir; }
        [[nodiscard]] auto PendingPath() const -> string_view { return _pendingPath; }
        [[nodiscard]] auto CommittedPath() const -> string_view { return _committedPath; }

    private:
        std::filesystem::path _dir {};
        string _pendingPath {};
        string _committedPath {};
    };

    class ScopedCurrentPath final
    {
    public:
        explicit ScopedCurrentPath(const std::filesystem::path& path) :
            _prevPath {std::filesystem::current_path()}
        {
            std::filesystem::current_path(path);
        }

        ~ScopedCurrentPath()
        {
            std::error_code ec {};
            std::filesystem::current_path(_prevPath, ec);
        }

    private:
        std::filesystem::path _prevPath {};
    };

    // Collects the log of the process while it lives
    class LogCapture final
    {
    public:
        LogCapture()
        {
            logging::set_callback("database_log_capture", [this](logging::type, string_view message, nptr<const stack_trace::catched_data>) {
                scoped_lock locker {_messagesLocker};

                _messages.emplace_back(message);
            });
        }

        LogCapture(const LogCapture&) = delete;
        LogCapture(LogCapture&&) noexcept = delete;
        auto operator=(const LogCapture&) = delete;
        auto operator=(LogCapture&&) noexcept = delete;
        ~LogCapture() { logging::set_callback("database_log_capture", {}); }

        [[nodiscard]] auto Count(string_view text) const -> size_t
        {
            scoped_lock locker {_messagesLocker};
            return numeric_cast<size_t>(std::ranges::count_if(_messages, [text](const string& message) { return string_view {message}.find(text) != string_view::npos; }));
        }

    private:
        mutable mutex _messagesLocker {};
        vector<string> _messages FO_TSA_GUARDED_BY(_messagesLocker) {};
    };

    // Names a storage in the memory of the process that only this test opens, as often as it wants
    auto MakeMemoryStorageName(string_view test_name) -> string
    {
        static std::atomic_int32_t storage_number {};
        return strex("{}_{}", test_name, ++storage_number).str();
    }

    void ConfigureRecoverySettings(GlobalSettings& settings, string_view oplog_path)
    {
        *FixedSettingForOverride(settings.DataBase.OpLogEnabled) = true;
        *FixedSettingForOverride(settings.DataBase.OpLogPath) = string(oplog_path);
        *FixedSettingForOverride(settings.DataBase.ReconnectRetryPeriod) = 20;
        *FixedSettingForOverride(settings.DataBase.PanicOpLogSizeThreshold) = 1024 * 1024;
        *FixedSettingForOverride(settings.DataBase.PanicShutdownTimeout) = 1;
    }

    // A panic starts a timer that ends the process, so a test that meets one must not live to see it fire
    void DisableRecovery(GlobalSettings& settings)
    {
        *FixedSettingForOverride(settings.DataBase.OpLogEnabled) = false;
        *FixedSettingForOverride(settings.DataBase.PanicShutdownTimeout) = std::numeric_limits<int32_t>::max();
    }

    // For a writer of a memory storage whose hook takes the answers away. A panic does not end the process
    void ConfigureHookedWriter(GlobalSettings& settings, const ScopedRecoveryLogs& recovery_logs, bool log_enabled)
    {
        ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
        *FixedSettingForOverride(settings.DataBase.OpLogEnabled) = log_enabled;
        *FixedSettingForOverride(settings.DataBase.ReconnectRetryPeriod) = 1;
        *FixedSettingForOverride(settings.DataBase.PanicShutdownTimeout) = std::numeric_limits<int32_t>::max();
    }

    template<typename Predicate>
    auto WaitUntil(const Predicate& predicate) -> bool
    {
        auto deadline {std::chrono::steady_clock::now() + std::chrono::seconds {30}};

        while (!predicate()) {
            if (std::chrono::steady_clock::now() >= deadline) {
                return false;
            }

            coarse_sleep(std::chrono::milliseconds {1});
        }

        return true;
    }

    struct RandomChange
    {
        DataBaseChangeType Type {};
        ident_t Id {};
        AnyData::Document Doc {};
    };

    // Changes of a few records in any order a server can make them, now and then of a record that does not exist
    auto MakeRandomChanges(uint32_t seed, int64_t count) -> vector<RandomChange>
    {
        random_generator random {seed};
        unordered_set<ident_t> existing {};
        vector<RandomChange> changes {};

        for (int64_t i {0}; i < count; i++) {
            ident_t id {numeric_cast<int64_t>(random.next_below(4) + 1)};
            string field {strex("Field{}", random.next_below(3)).str()};
            // Equal values of different changes make the stored records ambiguous
            int64_t value {numeric_cast<int64_t>(random.next_below(3))};
            RandomChange change {.Type = DataBaseChangeType::Update, .Id = id};

            if (!existing.contains(id) && random.next_below(8) != 0) {
                change.Type = DataBaseChangeType::Insert;
                existing.emplace(id);
            }
            else if (random.next_below(4) == 0) {
                change.Type = DataBaseChangeType::Delete;
                existing.erase(id);
            }
            if (change.Type != DataBaseChangeType::Delete) {
                change.Doc.Assign(field, value);
            }

            changes.emplace_back(std::move(change));
        }

        return changes;
    }

    auto ApplyRandomChanges(const vector<RandomChange>& changes) -> unordered_map<ident_t, AnyData::Document>
    {
        unordered_map<ident_t, AnyData::Document> docs {};

        for (const auto& change : changes) {
            if (change.Type == DataBaseChangeType::Insert) {
                docs[change.Id] = change.Doc.Copy();
            }
            else if (change.Type == DataBaseChangeType::Delete) {
                docs.erase(change.Id);
            }
            else if (auto it {docs.find(change.Id)}; it != docs.end()) {
                for (auto&& [field, value] : change.Doc) {
                    it->second.Assign(field, value.Copy());
                }
            }
        }

        return docs;
    }

    void WriteRecoveryLogs(const ScopedRecoveryLogs& recovery_logs, string_view pending_content, string_view committed_content = {})
    {
        REQUIRE(fs::write_file(recovery_logs.PendingPath(), pending_content));
        REQUIRE(fs::write_file(recovery_logs.CommittedPath(), committed_content));
    }

    void CheckRecoveryLogsCleared(const ScopedRecoveryLogs& recovery_logs)
    {
        auto pending_content {fs::read_file(recovery_logs.PendingPath())};
        auto committed_content {fs::read_file(recovery_logs.CommittedPath())};

        REQUIRE(pending_content.has_value());
        REQUIRE(committed_content.has_value());
        CHECK(pending_content->empty());
        CHECK(committed_content->empty());
    }

    // A backend answers a batch read as it answers the same ids one at a time: in request order, empty for a
    // missing record, a copy for a repeated id, and all of it counted as one request
    void CheckBatchReadMatchesSingleReads(DataBase& db, hstring int_collection, hstring string_collection, size_t record_count)
    {
        vector<DataBaseKey> int_ids {};

        for (size_t i {0}; i < record_count; i++) {
            DataBaseKey id {ident_t {numeric_cast<int64_t>(1001 + i)}};
            db.Insert(int_collection, id, MakeDoc({{"value", numeric_cast<int64_t>(i)}}));
            int_ids.emplace_back(id);
        }

        // Keys the file and hex encodings rewrite must still come back under the id they were requested by
        vector<DataBaseKey> string_ids {string("plain"), string("steam:user-123"), string("steam% user/Привет")};

        for (size_t i {0}; i < string_ids.size(); i++) {
            db.Insert(string_collection, string_ids[i], MakeDoc({{"value", numeric_cast<int64_t>(i)}}));
        }

        db.WaitCommitChanges();

        vector<DataBaseKey> requested_int_ids {vector<DataBaseKey>(int_ids.rbegin(), int_ids.rend())};
        requested_int_ids.insert(requested_int_ids.begin() + 1, DataBaseKey {ident_t {999999}});
        requested_int_ids.emplace_back(int_ids.front());

        size_t requests_before {db.GetDbRequestsTotal()};
        auto int_docs {db.GetMany(int_collection, requested_int_ids)};
        size_t requests_after {db.GetDbRequestsTotal()};

        CHECK(requests_after - requests_before == 1);
        REQUIRE(int_docs.size() == requested_int_ids.size());
        CHECK(int_docs[1].Empty());
        REQUIRE_FALSE(int_docs.back().Empty());
        CHECK(int_docs.back()["value"].AsInt64() == 0);

        for (size_t i {0}; i < requested_int_ids.size(); i++) {
            auto single_doc {db.Get(int_collection, requested_int_ids[i])};
            REQUIRE(int_docs[i].Empty() == single_doc.Empty());

            if (!single_doc.Empty()) {
                CHECK(int_docs[i]["value"].AsInt64() == single_doc["value"].AsInt64());
            }
        }

        vector<DataBaseKey> requested_string_ids {string_ids[2], DataBaseKey {string("missing")}, string_ids[0], string_ids[1]};
        auto string_docs {db.GetMany(string_collection, requested_string_ids)};

        REQUIRE(string_docs.size() == 4);
        REQUIRE_FALSE(string_docs[0].Empty());
        CHECK(string_docs[0]["value"].AsInt64() == 2);
        CHECK(string_docs[1].Empty());
        REQUIRE_FALSE(string_docs[2].Empty());
        CHECK(string_docs[2]["value"].AsInt64() == 0);
        REQUIRE_FALSE(string_docs[3].Empty());
        CHECK(string_docs[3]["value"].AsInt64() == 1);
    }

#if FO_DATABASE_SQLITE
    // Writes straight into the storage file, bypassing the backend, so the key-validation paths can be
    // exercised against data the backend would never have produced itself
    void StoreRawSQLiteRecord(const std::filesystem::path& storage_dir, string_view collection_name, const vector<uint8_t>& key_data, string_view value)
    {
        // sqlite3_config only applies before initialization, so initializing directly here would silently lose the
        // engine allocator for the backend created later
        DataBaseSQLite::InitializeRuntime();

        REQUIRE(fs::create_directories(fs::path_to_string(storage_dir)));

        string db_path {fs::path_to_string(storage_dir / "Storage.sqlite")};
        sqlite3* db {nullptr};
        REQUIRE(sqlite3_open_v2(db_path.c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) == SQLITE_OK);

        auto close_db {scope_exit([&]() noexcept { (void)sqlite3_close(db); })};

        string create_sql {strex(R"(CREATE TABLE IF NOT EXISTS "{}" (key BLOB PRIMARY KEY NOT NULL, value BLOB NOT NULL) WITHOUT ROWID)", collection_name).str()};
        REQUIRE(sqlite3_exec(db, create_sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK);

        string insert_sql {strex(R"(INSERT OR REPLACE INTO "{}" (key, value) VALUES (?, ?))", collection_name).str()};
        sqlite3_stmt* stmt {nullptr};
        REQUIRE(sqlite3_prepare_v2(db, insert_sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK);

        auto finalize_stmt {scope_exit([&]() noexcept { (void)sqlite3_finalize(stmt); })};

        REQUIRE(sqlite3_bind_blob(stmt, 1, key_data.data(), numeric_cast<int32_t>(key_data.size()), SQLITE_TRANSIENT) == SQLITE_OK);
        REQUIRE(sqlite3_bind_blob(stmt, 2, value.data(), numeric_cast<int32_t>(value.size()), SQLITE_TRANSIENT) == SQLITE_OK);
        REQUIRE(sqlite3_step(stmt) == SQLITE_DONE);
    }
#endif
} // namespace

TEST_CASE("DataBaseCommitOperationsPreserveOrder")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t record_id {ident_t {1001}};

    db.Insert(collection, record_id, MakeDoc({{"a", 1}}));
    db.Update(collection, record_id, "b", numeric_cast<int64_t>(2));
    db.Update(collection, record_id, "a", numeric_cast<int64_t>(3));

    db.StartCommitChanges();
    db.WaitCommitChanges();

    auto committed_doc {db.SnapshotRecord(collection, record_id)};
    REQUIRE(!committed_doc.Empty());
    CHECK(committed_doc["a"].AsInt64() == 3);
    CHECK(committed_doc["b"].AsInt64() == 2);
}

TEST_CASE("DataBaseSnapshotDrainsAndBlocksNewProducers")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t record_id {ident_t {1001}};

    db.StartCommitChanges();
    db.Insert(collection, record_id, MakeDoc({{"value", 1}}));
    db.BlockSnapshot();

    std::exception_ptr snapshot_error {};
    thread snapshot_thread {run_thread("SnapshotDrain", [&] {
        try {
            (void)db.CreateSnapshot();
        }
        catch (...) {
            snapshot_error = std::current_exception();
        }
    })};

    db.WaitUntilSnapshotEntered();

    auto drained_doc {db.SnapshotRecord(collection, record_id)};
    CHECK_FALSE(drained_doc.Empty());

    if (!drained_doc.Empty()) {
        CHECK(drained_doc["value"].AsInt64() == 1);
    }

    std::atomic_bool producer_started {false};
    std::atomic_bool producer_finished {false};
    std::exception_ptr producer_error {};
    thread producer_thread {run_thread("BlockedProducer", [&] {
        producer_started = true;

        try {
            db.Update(collection, record_id, "value", numeric_cast<int64_t>(2));
        }
        catch (...) {
            producer_error = std::current_exception();
        }

        producer_finished = true;
    })};

    while (!producer_started.load()) {
        std::this_thread::yield();
    }

    std::this_thread::sleep_for(std::chrono::milliseconds {20});
    CHECK_FALSE(producer_finished.load());

    db.UnblockSnapshot();
    snapshot_thread.join();
    producer_thread.join();

    CHECK_FALSE(snapshot_error);
    CHECK_FALSE(producer_error);
    CHECK(producer_finished.load());

    db.WaitCommitChanges();
    auto updated_doc {db.SnapshotRecord(collection, record_id)};
    REQUIRE(!updated_doc.Empty());
    CHECK(updated_doc["value"].AsInt64() == 2);
}

TEST_CASE("DataBaseRejectsNonFiniteFloatUpdates")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t record_id {ident_t {1001}};

    db.PrimeRecord(collection, record_id, MakeDoc({{"value", 1}}));

    CHECK_THROWS_AS(db.Update(collection, record_id, "value", std::numeric_limits<float64_t>::quiet_NaN()), DataBaseException);
    CHECK_THROWS_AS(db.Update(collection, record_id, "value", std::numeric_limits<float64_t>::infinity()), DataBaseException);

    auto doc {db.SnapshotRecord(collection, record_id)};
    REQUIRE(!doc.Empty());
    CHECK(doc["value"].AsInt64() == 1);
}

TEST_CASE("DataBaseRejectsNonFiniteFloatDocuments")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};

    AnyData::Document plain_doc {};
    plain_doc.Assign("value", std::numeric_limits<float64_t>::infinity());
    CHECK_THROWS_AS(db.Insert(collection, ident_t {1001}, plain_doc), DataBaseException);

    AnyData::Array values {};
    values.EmplaceBack(numeric_cast<int64_t>(1));
    values.EmplaceBack(std::numeric_limits<float64_t>::quiet_NaN());

    AnyData::Document array_doc {};
    array_doc.Assign("values", AnyData::Value {std::move(values)});
    CHECK_THROWS_AS(db.Insert(collection, ident_t {1002}, array_doc), DataBaseException);

    AnyData::Dict nested {};
    nested.Emplace("value", std::numeric_limits<float64_t>::infinity());
    CHECK_THROWS_AS(db.Update(collection, ident_t {1003}, "nested", AnyData::Value {std::move(nested)}), DataBaseException);
}

TEST_CASE("DataBaseUpdateFieldsSavesOneChange")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"update-fields"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t record_id {ident_t {1001}};

    {
        TestDataBase db {settings};
        db.InitializeOpLogs();
        db.PrimeRecord(collection, record_id, MakeDoc({{"value", 1}, {"marker", 0}, {"other", 7}}));
        CHECK_THROWS_AS(db.UpdateFields(collection, record_id, AnyData::Document {}), DataBaseException);
        db.UpdateFields(collection, record_id, MakeDoc({{"value", 2}, {"marker", 1}}));

        auto pending_doc {db.GetDocument(collection, record_id)};
        CHECK(pending_doc["value"].AsInt64() == 2);
        CHECK(pending_doc["marker"].AsInt64() == 1);
        CHECK(pending_doc["other"].AsInt64() == 7);

        db.SetBackendWriteFailure();
        db.StartCommitChanges();
        db.WaitUntilCommitOperationWrittenToOpLog();
    }

    // Both fields are in one oplog command, so no interruption can separate them
    DataBaseRecoveryLog pending_log {string(recovery_logs.PendingPath())};
    REQUIRE(pending_log.GetPortions().size() == 1);
    CHECK(pending_log.GetPortions().front() == vector<string> {"update test_collection 1001 {\"marker\":1,\"value\":2}"});
}

TEST_CASE("DataBaseGetDocumentAppliesConcurrentPendingChange")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t record_id {ident_t {1001}};

    db.PrimeRecord(collection, record_id, MakeDoc({{"value", 1}}));
    db.SetOnGetRecord([&] { db.Update(collection, record_id, "value", numeric_cast<int64_t>(2)); });

    auto doc {db.GetDocument(collection, record_id)};

    REQUIRE(!doc.Empty());
    CHECK(doc["value"].AsInt64() == 2);
    CHECK(db.GetRecordReadCount(record_id) == 1);

    db.ClearChanges();
}

TEST_CASE("DataBaseGetDocumentAppliesSameRecordChangesUnderLoad")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t record_id {ident_t {1001}};

    constexpr size_t worker_count {4};
    constexpr int64_t updates_per_worker {5};
    unordered_set<int64_t> expected_values {};

    for (size_t worker_index {0}; worker_index < worker_count; worker_index++) {
        for (int64_t update_index {0}; update_index < updates_per_worker; update_index++) {
            expected_values.emplace(numeric_cast<int64_t>(100 + worker_index * 10 + numeric_cast<size_t>(update_index)));
        }
    }

    db.PrimeRecord(collection, record_id, MakeDoc({{"value", 1}}));
    db.BlockRecordRead(record_id);

    std::promise<AnyData::Document> doc_promise {};
    auto doc_future {doc_promise.get_future()};
    std::thread reader {[&] {
        try {
            doc_promise.set_value(db.GetDocument(collection, record_id));
        }
        catch (...) {
            doc_promise.set_exception(std::current_exception());
        }
    }};

    db.WaitUntilBlockedReadEntered();

    vector<std::thread> workers {};
    workers.reserve(worker_count);

    for (size_t worker_index {0}; worker_index < worker_count; worker_index++) {
        workers.emplace_back([&, worker_index] {
            for (int64_t update_index {0}; update_index < updates_per_worker; update_index++) {
                int64_t value {numeric_cast<int64_t>(100 + worker_index * 10 + numeric_cast<size_t>(update_index))};
                db.Update(collection, record_id, "value", value);
            }
        });
    }

    for (auto& worker : workers) {
        worker.join();
    }

    db.UnblockRecordRead();

    auto doc {doc_future.get()};
    reader.join();

    REQUIRE(!doc.Empty());
    CHECK(expected_values.contains(doc["value"].AsInt64()));
    CHECK(db.GetRecordReadCount(record_id) == 1);

    db.ClearChanges();
}

TEST_CASE("DataBaseGetDocumentAppliesCommittedChangeCompletedDuringRead")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t record_id {ident_t {1001}};

    db.PrimeRecord(collection, record_id, MakeDoc({{"value", 1}}));
    db.StartCommitChanges();
    db.BlockRecordRead(record_id);

    std::promise<AnyData::Document> doc_promise {};
    auto doc_future {doc_promise.get_future()};
    std::thread reader {[&] {
        try {
            doc_promise.set_value(db.GetDocument(collection, record_id));
        }
        catch (...) {
            doc_promise.set_exception(std::current_exception());
        }
    }};

    db.WaitUntilBlockedReadEntered();
    db.Update(collection, record_id, "value", numeric_cast<int64_t>(2));
    db.WaitCommitChanges();
    db.UnblockRecordRead();

    auto doc {doc_future.get()};
    reader.join();

    REQUIRE(!doc.Empty());
    CHECK(doc["value"].AsInt64() == 2);
    CHECK(db.GetRecordReadCount(record_id) >= 2);
}

TEST_CASE("DataBaseGetDocumentRereadsChangeCommittedAfterItsFetch")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t record_id {ident_t {1001}};

    // The commit thread has taken the change before the read starts and writes it after the read fetched the record
    db.PrimeRecord(collection, record_id, MakeDoc({{"value", 1}}));
    db.BlockRecordWrite(record_id);
    db.Update(collection, record_id, "value", numeric_cast<int64_t>(2));
    db.StartCommitChanges();
    db.WaitUntilBlockedWriteEntered();
    db.BlockRecordReadAfterCopy(record_id);

    std::promise<AnyData::Document> doc_promise {};
    auto doc_future {doc_promise.get_future()};
    std::thread reader {[&] {
        try {
            doc_promise.set_value(db.GetDocument(collection, record_id));
        }
        catch (...) {
            doc_promise.set_exception(std::current_exception());
        }
    }};

    db.WaitUntilBlockedReadEntered();
    db.UnblockRecordWrite();
    db.WaitCommitChanges();
    db.UnblockRecordRead();

    auto doc {doc_future.get()};
    reader.join();

    REQUIRE(!doc.Empty());
    CHECK(doc["value"].AsInt64() == 2);
    CHECK(db.GetRecordReadCount(record_id) == 2);
}

TEST_CASE("DataBaseGetDocumentReadsAgainAfterAConditionalChange")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t record_id {1001};
    db.PrimeRecord(collection, record_id, MakeDoc({{"value", 1}}));
    db.BlockRecordReadAfterCopy(record_id);

    std::atomic_int64_t value {};
    BackgroundCall read {[&] { value = db.GetDocument(collection, record_id)["value"].AsInt64(); }};
    auto unblock {scope_exit([&]() noexcept { db.UnblockRecordRead(); })};
    db.WaitUntilBlockedReadEntered();
    CHECK(db.CompareExchange(collection, record_id, "value", int64_t {1}, int64_t {2}));
    db.UnblockRecordRead();
    CHECK(read.Wait());
    CHECK(value == 2);
    CHECK(db.GetRecordReadCount(record_id) == 2);
}

TEST_CASE("DataBaseGetDocumentIgnoresOtherRecordChanges")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t target_id {ident_t {1001}};
    ident_t other_id {ident_t {1002}};

    db.PrimeRecord(collection, target_id, MakeDoc({{"value", 1}}));
    db.PrimeRecord(collection, other_id, MakeDoc({{"value", 10}}));
    db.SetOnGetRecord([&] { db.Update(collection, other_id, "value", numeric_cast<int64_t>(20)); });

    auto doc {db.GetDocument(collection, target_id)};

    REQUIRE(!doc.Empty());
    CHECK(doc["value"].AsInt64() == 1);
    CHECK(db.GetRecordReadCount(target_id) == 1);

    db.ClearChanges();
}

TEST_CASE("DataBaseGetDocumentIgnoresOtherRecordChangesUnderLoad")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t target_id {ident_t {1001}};

    constexpr size_t worker_count {4};
    constexpr size_t records_per_worker {6};

    db.PrimeRecord(collection, target_id, MakeDoc({{"value", 1}}));

    for (size_t worker_index {0}; worker_index < worker_count; worker_index++) {
        for (size_t record_index {0}; record_index < records_per_worker; record_index++) {
            ident_t other_id {ident_t {numeric_cast<int64_t>(2000 + worker_index * 100 + record_index)}};
            db.PrimeRecord(collection, other_id, MakeDoc({{"value", 10}}));
        }
    }

    db.BlockRecordRead(target_id);

    std::promise<AnyData::Document> target_promise {};
    auto target_future {target_promise.get_future()};
    std::thread target_reader {[&] {
        try {
            target_promise.set_value(db.GetDocument(collection, target_id));
        }
        catch (...) {
            target_promise.set_exception(std::current_exception());
        }
    }};

    db.WaitUntilBlockedReadEntered();

    vector<std::thread> workers {};
    workers.reserve(worker_count);

    for (size_t worker_index {0}; worker_index < worker_count; worker_index++) {
        workers.emplace_back([&, worker_index] {
            for (size_t record_index {0}; record_index < records_per_worker; record_index++) {
                ident_t other_id {ident_t {numeric_cast<int64_t>(2000 + worker_index * 100 + record_index)}};

                for (int64_t update_index {0}; update_index < 5; update_index++) {
                    db.Update(collection, other_id, "value", numeric_cast<int64_t>(1000 + worker_index * 100 + record_index * 10 + numeric_cast<size_t>(update_index)));
                }
            }
        });
    }

    for (auto& worker : workers) {
        worker.join();
    }

    db.UnblockRecordRead();

    auto target_doc {target_future.get()};
    target_reader.join();

    REQUIRE(!target_doc.Empty());
    CHECK(target_doc["value"].AsInt64() == 1);
    CHECK(db.GetRecordReadCount(target_id) == 1);

    db.ClearChanges();
}

TEST_CASE("DataBaseGetDocumentsKeepsRequestOrderAndReadsEachRecordOnce")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};

    db.PrimeRecord(collection, ident_t {1001}, MakeDoc({{"value", 1}}));
    db.PrimeRecord(collection, ident_t {1002}, MakeDoc({{"value", 2}}));

    auto docs {db.GetDocuments(collection, {ident_t {1002}, ident_t {1999}, ident_t {1001}, ident_t {1002}})};

    REQUIRE(docs.size() == 4);
    CHECK(docs[0]["value"].AsInt64() == 2);
    CHECK(docs[1].Empty());
    CHECK(docs[2]["value"].AsInt64() == 1);
    CHECK(docs[3]["value"].AsInt64() == 2);
    CHECK(db.GetRecordReadCount(ident_t {1001}) == 1);
    CHECK(db.GetRecordReadCount(ident_t {1002}) == 1);
    CHECK(db.GetDocuments(collection, {}).empty());
}

TEST_CASE("DataBaseGetDocumentsAppliesPendingChangesPerRecord")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};

    db.PrimeRecord(collection, ident_t {1001}, MakeDoc({{"value", 1}}));
    db.PrimeRecord(collection, ident_t {1002}, MakeDoc({{"value", 2}}));
    db.Update(collection, ident_t {1001}, "value", numeric_cast<int64_t>(10));
    db.Delete(collection, ident_t {1002});
    db.Insert(collection, ident_t {1003}, MakeDoc({{"value", 3}}));

    auto docs {db.GetDocuments(collection, {ident_t {1001}, ident_t {1002}, ident_t {1003}})};

    REQUIRE(docs.size() == 3);
    CHECK(docs[0]["value"].AsInt64() == 10);
    CHECK(docs[1].Empty());
    REQUIRE(!docs[2].Empty());
    CHECK(docs[2]["value"].AsInt64() == 3);

    db.ClearChanges();
}

TEST_CASE("DataBaseGetDocumentsRereadsOnlyRecordsCommittedDuringRead")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t committed_id {ident_t {1001}};
    ident_t blocked_id {ident_t {1002}};

    db.PrimeRecord(collection, committed_id, MakeDoc({{"value", 1}}));
    db.PrimeRecord(collection, blocked_id, MakeDoc({{"value", 2}}));
    db.StartCommitChanges();
    db.BlockRecordRead(blocked_id);

    std::promise<vector<AnyData::Document>> docs_promise {};
    auto docs_future {docs_promise.get_future()};
    std::thread reader {[&] {
        try {
            docs_promise.set_value(db.GetDocuments(collection, {committed_id, blocked_id}));
        }
        catch (...) {
            docs_promise.set_exception(std::current_exception());
        }
    }};

    // The first record is already read when the batch stalls on the second, so its commit lands mid-batch
    db.WaitUntilBlockedReadEntered();
    db.Update(collection, committed_id, "value", numeric_cast<int64_t>(10));
    db.WaitCommitChanges();
    db.UnblockRecordRead();

    auto docs {docs_future.get()};
    reader.join();

    REQUIRE(docs.size() == 2);
    CHECK(docs[0]["value"].AsInt64() == 10);
    CHECK(docs[1]["value"].AsInt64() == 2);
    CHECK(db.GetRecordReadCount(committed_id) >= 2);
    CHECK(db.GetRecordReadCount(blocked_id) == 1);
}

TEST_CASE("DataBaseConcurrentProducersCommitAllRecords")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};

    constexpr size_t thread_count {4};
    constexpr size_t records_per_thread {8};

    db.StartCommitChanges();

    vector<std::thread> workers {};
    workers.reserve(thread_count);

    for (size_t thread_index {0}; thread_index < thread_count; thread_index++) {
        workers.emplace_back([&, thread_index] {
            for (size_t record_index {0}; record_index < records_per_thread; record_index++) {
                ident_t id {ident_t {numeric_cast<int64_t>(thread_index * 100 + record_index + 1)}};
                db.Insert(collection, id, MakeDoc({{"thread", numeric_cast<int64_t>(thread_index)}}));
                db.Update(collection, id, "record", numeric_cast<int64_t>(record_index));
                db.Update(collection, id, "value", numeric_cast<int64_t>(thread_index * 1000 + record_index));
            }
        });
    }

    for (auto& worker : workers) {
        worker.join();
    }

    db.WaitCommitChanges();

    for (size_t thread_index {0}; thread_index < thread_count; thread_index++) {
        for (size_t record_index {0}; record_index < records_per_thread; record_index++) {
            ident_t id {ident_t {numeric_cast<int64_t>(thread_index * 100 + record_index + 1)}};
            auto doc {db.SnapshotRecord(collection, id)};

            REQUIRE(!doc.Empty());
            CHECK(doc["thread"].AsInt64() == numeric_cast<int64_t>(thread_index));
            CHECK(doc["record"].AsInt64() == numeric_cast<int64_t>(record_index));
            CHECK(doc["value"].AsInt64() == numeric_cast<int64_t>(thread_index * 1000 + record_index));
        }
    }
}

TEST_CASE("DataBaseTryInsertAtomicallyChoosesOneConcurrentWriter")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t record_id {ident_t {1001}};

    constexpr size_t writer_count {16};
    std::atomic_size_t ready_count {};
    std::atomic_bool start {false};
    std::atomic_size_t inserted_count {};
    vector<std::exception_ptr> errors {vector<std::exception_ptr>(writer_count)};
    vector<std::thread> writers {};
    writers.reserve(writer_count);
    auto join_writers {scope_exit([&]() noexcept {
        start = true;

        for (auto& writer : writers) {
            if (writer.joinable()) {
                writer.join();
            }
        }
    })};

    for (size_t writer_index {0}; writer_index < writer_count; writer_index++) {
        writers.emplace_back([&, writer_index] {
            ready_count.fetch_add(1, std::memory_order_release);

            while (!start.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }

            try {
                if (db.TryInsert(collection, record_id, MakeDoc({{"writer", numeric_cast<int64_t>(writer_index)}}))) {
                    inserted_count.fetch_add(1, std::memory_order_relaxed);
                }
            }
            catch (const std::exception&) {
                errors[writer_index] = std::current_exception();
            }
        });
    }

    auto deadline {std::chrono::steady_clock::now() + std::chrono::seconds {5}};

    while (ready_count.load(std::memory_order_acquire) != writer_count && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }

    bool all_ready {ready_count.load(std::memory_order_acquire) == writer_count};
    start.store(true, std::memory_order_release);

    for (auto& writer : writers) {
        writer.join();
    }

    CHECK(all_ready);

    for (const auto& error : errors) {
        CHECK_FALSE(error);
    }

    CHECK(inserted_count.load(std::memory_order_relaxed) == 1);

    auto pending_doc {db.GetDocument(collection, record_id)};
    REQUIRE_FALSE(pending_doc.Empty());
    CHECK(pending_doc.Contains("writer"));

    db.StartCommitChanges();
    db.WaitCommitChanges();

    auto committed_doc {db.SnapshotRecord(collection, record_id)};
    REQUIRE_FALSE(committed_doc.Empty());
    CHECK(committed_doc["writer"].AsInt64() == pending_doc["writer"].AsInt64());
}

TEST_CASE("DataBaseCompareExchangeAtomicallyAdvancesOneConcurrentWriter")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t record_id {ident_t {1001}};

    AnyData::Document initial_doc {};
    initial_doc.Emplace("state", string {"prepared"});
    db.Insert(collection, record_id, initial_doc);
    db.StartCommitChanges();

    constexpr size_t writer_count {16};
    std::atomic_size_t ready_count {};
    std::atomic_bool start {false};
    std::atomic_size_t exchanged_count {};
    vector<std::exception_ptr> errors {vector<std::exception_ptr>(writer_count)};
    vector<std::thread> writers {};
    writers.reserve(writer_count);
    auto join_writers {scope_exit([&]() noexcept {
        start = true;

        for (auto& writer : writers) {
            if (writer.joinable()) {
                writer.join();
            }
        }
    })};

    for (size_t writer_index {0}; writer_index < writer_count; writer_index++) {
        writers.emplace_back([&, writer_index] {
            ready_count.fetch_add(1, std::memory_order_release);

            while (!start.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }

            string desired {strex("player-bound-{}", writer_index).str()};

            try {
                if (db.CompareExchange(collection, record_id, "state", AnyData::Value {string {"prepared"}}, AnyData::Value {std::move(desired)})) {
                    exchanged_count.fetch_add(1, std::memory_order_relaxed);
                }
            }
            catch (const std::exception&) {
                errors[writer_index] = std::current_exception();
            }
        });
    }

    auto deadline {std::chrono::steady_clock::now() + std::chrono::seconds {5}};

    while (ready_count.load(std::memory_order_acquire) != writer_count && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }

    bool all_ready {ready_count.load(std::memory_order_acquire) == writer_count};
    start.store(true, std::memory_order_release);

    for (auto& writer : writers) {
        writer.join();
    }

    CHECK(all_ready);

    for (const auto& error : errors) {
        CHECK_FALSE(error);
    }

    CHECK(exchanged_count.load(std::memory_order_relaxed) == 1);

    auto stored_doc {db.SnapshotRecord(collection, record_id)};
    REQUIRE_FALSE(stored_doc.Empty());
    CHECK(stored_doc["state"].AsString().starts_with("player-bound-"));
}

TEST_CASE("DataBaseConditionalChangePastTheQueueWaitsForItsRecordOnly")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t id {1001};
    ident_t other_id {1002};
    db.PrimeRecord(collection, id, MakeDoc({{"value", 1}}));
    db.PrimeRecord(collection, other_id, MakeDoc({{"value", 1}}));
    db.BlockRecordWrite(id);
    db.StartCommitChanges();
    db.Update(collection, id, "value", int64_t {2});
    db.WaitUntilBlockedWriteEntered();

    std::atomic_bool exchanged {};
    std::exception_ptr exchange_error {};
    thread exchanger {run_thread("ConditionalChange", [&] {
        try {
            exchanged = db.CompareExchange(collection, id, "value", int64_t {2}, int64_t {3}, DataBaseChangeOrder::PastQueue);
        }
        catch (const std::exception&) {
            exchange_error = std::current_exception();
        }
    })};
    auto join_exchanger {scope_exit([&]() noexcept {
        db.UnblockRecordWrite();

        if (exchanger.joinable()) {
            exchanger.join();
        }
    })};

    // A record without queued changes does not wait for the ones that are being written
    CHECK(db.CompareExchange(collection, other_id, "value", int64_t {1}, int64_t {5}, DataBaseChangeOrder::PastQueue));
    CHECK(db.SnapshotRecord(collection, other_id)["value"].AsInt64() == 5);
    CHECK(db.WaitUntilCallWaits());
    CHECK_FALSE(exchanged);

    db.UnblockRecordWrite();
    exchanger.join();
    CHECK_FALSE(exchange_error);
    CHECK(exchanged);
    CHECK(db.SnapshotRecord(collection, id)["value"].AsInt64() == 3);

    // The queue keeps its order after the change that has bypassed it
    db.Update(collection, id, "value", int64_t {4});
    CHECK_FALSE(db.CompareExchange(collection, id, "value", int64_t {3}, int64_t {9}));
    CHECK(db.GetDocument(collection, id)["value"].AsInt64() == 4);
}

TEST_CASE("DataBaseListingStartsAgainOnlyWhenTheKeysChange")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    db.PrimeRecord(collection, ident_t {1001}, MakeDoc({{"value", 1}}));
    db.PrimeRecord(collection, ident_t {1002}, MakeDoc({{"value", 1}}));

    // A poll of a record must not keep a listing of the collection from its end
    db.SetOnGetAllRecordIds([&] {
        CHECK(db.CompareExchange(collection, ident_t {1001}, "value", int64_t {1}, int64_t {2}));
        CHECK_FALSE(db.CompareExchange(collection, ident_t {1001}, "value", int64_t {1}, int64_t {3}));
        CHECK_FALSE(db.TryInsert(collection, ident_t {1002}, MakeDoc({{"value", 3}})));
        CHECK_FALSE(db.TryDelete(collection, ident_t {1003}, {}));
        db.MarkRecords(collection, {ident_t {1001}}, 1);
    });
    CHECK(db.GetAllDocumentIds(collection).size() == 2);
    CHECK(db.GetListingsCount() == 1);

    db.SetOnGetAllRecordIds([&] { CHECK(db.TryInsert(collection, ident_t {1003}, MakeDoc({{"value", 1}}))); });
    CHECK(db.GetAllDocumentIds(collection).size() == 3);
    CHECK(db.GetListingsCount() == 3);

    db.SetOnGetAllRecordIds([&] { CHECK(db.TryDelete(collection, ident_t {1002}, {})); });
    CHECK(db.GetAllDocumentIds(collection).size() == 2);
    CHECK(db.GetListingsCount() == 5);
}

TEST_CASE("DataBaseCounterServesItsCallersInTurn")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t counter_id {1001};
    ident_t blocked_id {1002};
    db.PrimeRecord(collection, blocked_id, MakeDoc({{"value", 1}}));
    db.StartCommitChanges();
    db.BlockRecordWrite(blocked_id);
    db.Update(collection, blocked_id, "value", int64_t {2});
    db.WaitUntilBlockedWriteEntered();

    std::atomic_int64_t second_taken {};
    optional<BackgroundCall> second {};
    bool second_waits {false};
    auto unblock {scope_exit([&]() noexcept { db.UnblockRecordWrite(); })};

    // The other caller comes between the look at the counter and its change
    db.SetOnGetRecord([&] {
        second.emplace([&] { second_taken = db.AdvanceCounter(collection, counter_id, 10, 100); });
        second_waits = db.WaitUntilCallWaits();
    });
    CHECK(db.AdvanceCounter(collection, counter_id, 5, 100) == 100);
    CHECK(second_waits);

    // The commit thread is busy, so nobody but the first caller can wake the second one
    REQUIRE(second);
    CHECK(WaitUntil([&] { return second->IsFinished(); }));
    db.UnblockRecordWrite();
    CHECK(second->Wait());
    CHECK(second_taken == 105);
    CHECK(db.WaitCommitChanges());
}

TEST_CASE("DataBaseConditionalChangeWaitsForTheWholeQueue")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t queued_id {1001};
    ident_t inserted_id {1002};
    ident_t later_id {1003};
    db.PrimeRecord(collection, queued_id, MakeDoc({{"value", 1}}));
    db.BlockRecordWrite(queued_id);
    db.StartCommitChanges();
    db.Update(collection, queued_id, "value", int64_t {2});
    db.WaitUntilBlockedWriteEntered();

    std::atomic_bool inserted {};
    std::exception_ptr insert_error {};
    thread inserter {run_thread("ConditionalChange", [&] {
        try {
            inserted = db.TryInsert(collection, inserted_id, MakeDoc({{"value", 1}}));
        }
        catch (const std::exception&) {
            insert_error = std::current_exception();
        }
    })};
    auto join_inserter {scope_exit([&]() noexcept {
        db.UnblockRecordWrite();

        if (inserter.joinable()) {
            inserter.join();
        }
    })};

    CHECK(db.WaitUntilCallWaits());
    CHECK_FALSE(inserted);
    CHECK(db.SnapshotRecord(collection, inserted_id).Empty());

    db.UnblockRecordWrite();
    inserter.join();
    CHECK_FALSE(insert_error);
    CHECK(inserted);
    CHECK(db.SnapshotRecord(collection, queued_id)["value"].AsInt64() == 2);
    CHECK_FALSE(db.SnapshotRecord(collection, inserted_id).Empty());

    db.Insert(collection, later_id, MakeDoc({{"value", 3}}));
    CHECK(db.WaitCommitChanges());
    CHECK_FALSE(db.SnapshotRecord(collection, later_id).Empty());
}

TEST_CASE("DataBaseConditionalChangesFollowQueuedStateAndTypedValues")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_strings")};
    auto db {ConnectToDataBase(&settings, "Memory", {{collection, DataBaseKeyType::String}}, {})};
    DataBaseKey id {string {"key with spaces"}};
    AnyData::Document first {};
    first.Emplace("state", string {"first"});
    AnyData::Document second {};
    second.Emplace("state", string {"second"});

    // Nothing can get ahead of a queue that does not move yet
    db.Insert(collection, id, first);
    CHECK_THROWS_AS(db.TryInsert(collection, id, second), DataBaseException);
    CHECK_THROWS_AS(db.TryDelete(collection, id, {}), DataBaseException);
    db.ClearChanges();
    CHECK(db.GetWriterNumber() == 0);

    CHECK_FALSE(db.CompareExchange(collection, id, "state", string {"first"}, string {"wrong"}));
    REQUIRE(db.TryInsert(collection, id, first));
    CHECK_FALSE(db.TryInsert(collection, id, second));
    CHECK_FALSE(db.CompareExchange(collection, id, "missing", string {}, string {"wrong"}));
    CHECK_FALSE(db.CompareExchange(collection, id, "state", int64_t {1}, string {"wrong"}));
    REQUIRE(db.CompareExchange(collection, id, "state", string {"first"}, string {"advanced"}));
    CHECK_FALSE(db.CompareExchange(collection, id, "state", string {"first"}, string {"wrong"}));
    CHECK(db.Get(collection, id)["state"].AsString() == "advanced");

    db.StartCommitChanges();
    db.Update(collection, id, "state", string {"ordinary"});
    REQUIRE(db.CompareExchange(collection, id, "state", string {"ordinary"}, string {"updated"}));
    db.Delete(collection, id);
    CHECK_FALSE(db.CompareExchange(collection, id, "state", string {"updated"}, string {"wrong"}));
    REQUIRE(db.TryInsert(collection, id, second));
    CHECK(db.Get(collection, id)["state"].AsString() == "second");
    CHECK(db.WaitCommitChanges());
    CHECK_FALSE(db.TryInsert(collection, id, first));

    CHECK_THROWS_AS(db.TryInsert(collection, id, {}), DataBaseException);
    CHECK_THROWS_AS(db.TryUpdate(collection, id, second, {}), DataBaseException);
    CHECK_THROWS_AS(db.CompareExchange(collection, id, "state", string {"second"}, std::numeric_limits<float64_t>::infinity()), DataBaseException);
    CHECK_THROWS_AS(db.CompareExchange(collection, id, "state", AnyData::Value {AnyData::Array {}}, string {"wrong"}), DataBaseException);
    CHECK(db.Get(collection, id)["state"].AsString() == "second");
    CHECK(db.InValidState());

    CHECK_FALSE(db.TryDelete(collection, id, first));
    REQUIRE(db.TryDelete(collection, id, second));
    CHECK_FALSE(db.TryDelete(collection, id, {}));
    CHECK(db.Get(collection, id).Empty());
}

TEST_CASE("DataBaseSnapshotRestoreWaitsForAConditionalChange")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t id {1001};
    db.PrimeRecord(collection, id, MakeDoc({{"value", 1}}));
    db.BlockRecordWrite(id);

    std::atomic_bool exchanged {};
    std::atomic_bool restore_finished {};
    std::exception_ptr exchange_error {};
    std::exception_ptr restore_error {};
    thread exchanger {run_thread("ConditionalChange", [&] {
        try {
            exchanged = db.CompareExchange(collection, id, "value", int64_t {1}, int64_t {2});
        }
        catch (const std::exception&) {
            exchange_error = std::current_exception();
        }
    })};
    thread restorer {};
    auto join_threads {scope_exit([&]() noexcept {
        db.UnblockRecordWrite();

        if (exchanger.joinable()) {
            exchanger.join();
        }
        if (restorer.joinable()) {
            restorer.join();
        }
    })};

    db.WaitUntilBlockedWriteEntered();
    restorer = run_thread("SnapshotRestore", [&] {
        try {
            db.RestoreSnapshot(vector<uint8_t> {1});
        }
        catch (const std::exception&) {
            restore_error = std::current_exception();
        }

        restore_finished = true;
    });

    // Clearing the queue does not touch a change that has bypassed it
    db.ClearChanges();
    coarse_sleep(std::chrono::milliseconds {20});
    CHECK_FALSE(restore_finished);

    db.UnblockRecordWrite();
    exchanger.join();
    restorer.join();
    CHECK_FALSE(exchange_error);
    CHECK(exchanged);
    CHECK(restore_error); // The fake backend has no snapshots
    CHECK(db.SnapshotRecord(collection, id)["value"].AsInt64() == 2);
}

// The log has changes of the world that the snapshot replaces
TEST_CASE("DataBaseSnapshotRestoreNeedsARestoredLog")
{
    GlobalSettings settings {false};
    ScopedRecoveryLogs recovery_logs {"snapshot-needs-a-log"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    WriteRecoveryLogs(recovery_logs, "insert test_collection 1001 {\"value\":1}\n");
    vector<uint8_t> snapshot_data {1};
    TestDataBase db {settings};
    CHECK_THROWS_WITH(db.RestoreSnapshot(snapshot_data), Catch::Matchers::ContainsSubstring("Database snapshot restore requires a restored recovery log"));
    CHECK(db.InitializeOpLogs());
    CHECK_THROWS_WITH(db.RestoreSnapshot(snapshot_data), Catch::Matchers::ContainsSubstring("Database snapshot restore requires a restored recovery log"));

    // The fake backend has no snapshots, and this is the only obstacle that is left
    db.RestorePendingChanges();
    CHECK_THROWS_WITH(db.RestoreSnapshot(snapshot_data), Catch::Matchers::ContainsSubstring("Database backend does not support snapshots"));
    db.StartCommitChanges();
    CHECK_THROWS_WITH(db.RestoreSnapshot(snapshot_data), Catch::Matchers::ContainsSubstring("Database backend does not support snapshots"));
}

TEST_CASE("DataBaseClearChangesDuringAWriteKeepsLaterChanges")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t written_id {ident_t {1001}};
    ident_t cleared_id {ident_t {1002}};
    ident_t later_id {ident_t {1003}};
    db.PrimeRecord(collection, written_id, MakeDoc({{"value", 1}}));
    db.BlockRecordWrite(written_id);
    db.Update(collection, written_id, "value", numeric_cast<int64_t>(2));
    db.StartCommitChanges();
    db.WaitUntilBlockedWriteEntered();

    db.Insert(collection, cleared_id, MakeDoc({{"value", 1}}));
    db.ClearChanges();
    db.Insert(collection, later_id, MakeDoc({{"value", 1}}));
    db.Update(collection, later_id, "value", numeric_cast<int64_t>(3));
    CHECK(db.GetDocument(collection, written_id)["value"].AsInt64() == 2);
    CHECK(db.GetDocument(collection, cleared_id).Empty());
    CHECK(db.GetDocument(collection, later_id)["value"].AsInt64() == 3);
    db.UnblockRecordWrite();
    db.WaitCommitChanges();

    CHECK(db.SnapshotRecord(collection, written_id)["value"].AsInt64() == 2);
    CHECK(db.SnapshotRecord(collection, cleared_id).Empty());
    CHECK(db.SnapshotRecord(collection, later_id)["value"].AsInt64() == 3);
}

TEST_CASE("DataBaseQueuedChangeWaitsForAnEarlierConditionalChange")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t id {1001};
    ident_t other_id {1002};
    db.PrimeRecord(collection, id, MakeDoc({{"value", 1}}));
    db.StartCommitChanges();
    db.BlockRecordWrite(id);

    std::atomic_bool first_exchanged {};
    std::atomic_bool second_exchanged {};
    BackgroundCall first {[&] { first_exchanged = db.CompareExchange(collection, id, "value", int64_t {1}, int64_t {2}, DataBaseChangeOrder::PastQueue); }};
    auto unblock_first {scope_exit([&]() noexcept { db.UnblockRecordWrite(); })};
    db.WaitUntilBlockedWriteEntered();

    // Another conditional change of the record keeps its place too
    BackgroundCall second {[&] { second_exchanged = db.CompareExchange(collection, id, "value", int64_t {2}, int64_t {3}, DataBaseChangeOrder::PastQueue); }};
    auto unblock_second {scope_exit([&]() noexcept { db.UnblockRecordWrite(); })};
    CHECK(db.WaitUntilCallWaits());

    db.Update(collection, id, "value", int64_t {4});
    db.Insert(collection, other_id, MakeDoc({{"value", 5}}));
    CHECK(db.GetDocument(collection, id)["value"].AsInt64() == 4);

    coarse_sleep(std::chrono::milliseconds {20});
    CHECK(db.GetBatchSizes().empty());
    CHECK(db.GetQueueState().PendingChanges == 2);
    CHECK_FALSE(first.IsFinished());
    CHECK_FALSE(second.IsFinished());

    db.UnblockRecordWrite();
    CHECK(first.Wait());
    CHECK(second.Wait());
    CHECK(first_exchanged);
    CHECK(second_exchanged);
    CHECK(db.WaitCommitChanges());
    CHECK(db.SnapshotRecord(collection, id)["value"].AsInt64() == 4);
    CHECK(db.SnapshotRecord(collection, other_id)["value"].AsInt64() == 5);
}

TEST_CASE("DataBaseReplayDoesNotUndoAConditionalChange")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"replay-conditional"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    *FixedSettingForOverride(settings.DataBase.CommitBatchSize) = 4;
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t id {1001};
    ident_t blocked_id {1002};
    TestDataBase db {settings};
    db.InitializeOpLogs();
    db.PrimeRecord(collection, id, MakeDoc({{"value", 1}}));
    db.PrimeRecord(collection, blocked_id, MakeDoc({{"value", 1}}));
    db.BlockRecordWrite(blocked_id);
    db.Update(collection, id, "value", int64_t {2});
    db.Update(collection, blocked_id, "value", int64_t {2});
    db.StartCommitChanges();
    db.WaitUntilBlockedWriteEntered();

    // The storage has the first change, but its batch is not over yet
    CHECK(db.SnapshotRecord(collection, id)["value"].AsInt64() == 2);
    std::atomic_bool exchanged {};
    BackgroundCall exchange {[&] { exchanged = db.CompareExchange(collection, id, "value", int64_t {2}, int64_t {3}, DataBaseChangeOrder::PastQueue); }};
    auto unblock {scope_exit([&]() noexcept { db.UnblockRecordWrite(); })};
    CHECK(db.WaitUntilCallWaits());
    CHECK_FALSE(exchange.IsFinished());

    db.SetWriteFailuresAfter({0});
    db.UnblockRecordWrite();
    bool outcome_known {exchange.Wait()};
    CHECK(outcome_known == exchanged);
    CHECK(WaitUntil([&] { return db.WaitCommitChanges(); }));
    CHECK(db.SnapshotRecord(collection, id)["value"].AsInt64() == (exchanged ? 3 : 2));
    CHECK(db.SnapshotRecord(collection, blocked_id)["value"].AsInt64() == 2);
}

TEST_CASE("DataBaseMarkingWaitsForEarlierChangesOfTheRecord")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t id {1001};
    db.PrimeRecord(collection, id, MakeDoc({{"value", 1}}));
    db.RaiseWriterNumber(1);
    db.StartCommitChanges();
    db.BlockRecordWrite(id);

    // The change began with the number that the new mark refuses
    std::atomic_bool exchanged {};
    BackgroundCall exchange {[&] { exchanged = db.CompareExchange(collection, id, "value", int64_t {1}, int64_t {2}); }};
    auto unblock_exchange {scope_exit([&]() noexcept { db.UnblockRecordWrite(); })};
    db.WaitUntilBlockedWriteEntered();
    db.RaiseWriterNumber(2);
    BackgroundCall mark {[&] { db.MarkRecords(collection, {id}, 2); }};
    auto unblock_mark {scope_exit([&]() noexcept { db.UnblockRecordWrite(); })};
    CHECK(db.WaitUntilCallWaits());
    CHECK_FALSE(mark.IsFinished());

    db.UnblockRecordWrite();
    CHECK(exchange.Wait());
    CHECK(exchanged);
    CHECK(mark.Wait());
    CHECK(db.InValidState());
    CHECK(db.GetRecordMark(collection, id) == 2);

    // A record deleted and created again while it is being marked has the mark too
    db.BlockRecordWrite(id);
    db.RaiseWriterNumber(5);
    BackgroundCall next_mark {[&] { db.MarkRecords(collection, {id}, 5); }};
    auto unblock_next_mark {scope_exit([&]() noexcept { db.UnblockRecordWrite(); })};
    db.WaitUntilBlockedWriteEntered();
    db.Delete(collection, id);
    db.Insert(collection, id, MakeDoc({{"value", 3}}));
    coarse_sleep(std::chrono::milliseconds {20});
    CHECK(db.GetBatchSizes().empty());

    db.UnblockRecordWrite();
    CHECK(next_mark.Wait());
    CHECK(db.WaitCommitChanges());
    CHECK(db.GetRecordMark(collection, id) == 5);
    CHECK(db.GetDocument(collection, id)["value"].AsInt64() == 3);
}

TEST_CASE("DataBaseKnownMarkCostsNoRequest")
{
    GlobalSettings settings {false};
    GlobalSettings other_settings {false};
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    DataBaseCollectionSchemas schemas {{collection, DataBaseKeyType::IntId}};
    string connection {strex("Memory {}", MakeMemoryStorageName("known_mark")).str()};
    ident_t id {1001};
    ident_t other_id {1002};
    auto db {ConnectToDataBase(&settings, connection, schemas, {})};
    auto other_db {ConnectToDataBase(&other_settings, connection, schemas, {})};
    REQUIRE(db.TryInsert(collection, id, MakeDoc({{"value", 1}})));
    REQUIRE(db.TryInsert(collection, other_id, MakeDoc({{"value", 2}})));

    auto check_known_mark {[&](const DataBase& asked_db, ident_t asked_id, int64_t mark) {
        size_t requests {asked_db.GetDbRequestsTotal()};
        CHECK(asked_db.GetKnownMark(collection, asked_id) == mark);
        CHECK(asked_db.GetDbRequestsTotal() == requests);
    }};

    check_known_mark(db, id, 0);
    db.MarkRecords(collection, {id}, 5);
    check_known_mark(db, id, 5);
    check_known_mark(db, other_id, 0);

    // Another process learns about the mark with the record
    check_known_mark(other_db, id, 0);
    CHECK(other_db.Get(collection, id)["value"].AsInt64() == 1);
    check_known_mark(other_db, id, 5);

    other_db.MarkRecords(collection, {id, other_id}, 8);
    check_known_mark(other_db, id, 8);
    check_known_mark(db, id, 5);
    CHECK(db.GetMany(collection, {other_id, id}).size() == 2);
    check_known_mark(db, id, 8);
    check_known_mark(db, other_id, 8);

    // A record that has gone keeps its owner
    other_db.RaiseWriterNumber(8);
    REQUIRE(other_db.TryDelete(collection, id, {}));
    CHECK_FALSE(db.Valid(collection, id));
    check_known_mark(db, id, 8);

    CHECK_THROWS_AS(db.GetKnownMark(collection, string {"1001"}), DataBaseException);
    CHECK_THROWS_AS(db.GetKnownMark(hashes.to_hashed_string("unknown_collection"), id), DataBaseException);
}

TEST_CASE("DataBaseClearChangesStopsAWaitingConditionalChange")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t written_id {1001};
    ident_t cleared_id {1002};
    ident_t inserted_id {1003};
    db.PrimeRecord(collection, written_id, MakeDoc({{"value", 1}}));
    db.BlockRecordWrite(written_id);
    db.StartCommitChanges();
    db.Update(collection, written_id, "value", int64_t {2});
    db.WaitUntilBlockedWriteEntered();
    db.Insert(collection, cleared_id, MakeDoc({{"value", 1}}));

    BackgroundCall insert {[&] { (void)db.TryInsert(collection, inserted_id, MakeDoc({{"value", 1}})); }};
    auto unblock {scope_exit([&]() noexcept { db.UnblockRecordWrite(); })};
    CHECK(db.WaitUntilCallWaits());
    CHECK_FALSE(insert.IsFinished());

    // It was called after a change that will never happen
    db.ClearChanges();
    CHECK_FALSE(insert.Wait());
    CHECK(db.SnapshotRecord(collection, inserted_id).Empty());

    db.UnblockRecordWrite();
    CHECK(db.WaitCommitChanges());
    CHECK(db.SnapshotRecord(collection, written_id)["value"].AsInt64() == 2);
    CHECK(db.SnapshotRecord(collection, cleared_id).Empty());
    CHECK(db.TryInsert(collection, inserted_id, MakeDoc({{"value", 3}})));
}

TEST_CASE("DataBaseChangesQueuedAfterClearingWaitForAnEarlierConditionalChange")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t id {1001};
    db.PrimeRecord(collection, id, MakeDoc({{"value", 1}}));
    db.Insert(collection, ident_t {1002}, MakeDoc({{"value", 1}}));
    db.Insert(collection, ident_t {1003}, MakeDoc({{"value", 1}}));
    db.BlockRecordWrite(id);

    std::atomic_bool exchanged {};
    BackgroundCall exchange {[&] { exchanged = db.CompareExchange(collection, id, "value", int64_t {1}, int64_t {2}); }};
    auto unblock {scope_exit([&]() noexcept { db.UnblockRecordWrite(); })};
    db.WaitUntilBlockedWriteEntered();

    db.ClearChanges();
    db.Update(collection, id, "value", int64_t {3});
    db.StartCommitChanges();
    coarse_sleep(std::chrono::milliseconds {20});
    CHECK(db.GetBatchSizes().empty());

    db.UnblockRecordWrite();
    CHECK(exchange.Wait());
    CHECK(exchanged);
    CHECK(db.WaitCommitChanges());
    CHECK(db.SnapshotRecord(collection, id)["value"].AsInt64() == 3);
}

TEST_CASE("DataBaseConditionalChangesAndSnapshotsWaitForEachOther")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t id {1001};
    db.PrimeRecord(collection, id, MakeDoc({{"value", 1}}));
    db.StartCommitChanges();
    db.BlockRecordWrite(id);

    std::atomic_bool first_exchanged {};
    BackgroundCall first {[&] { first_exchanged = db.CompareExchange(collection, id, "value", int64_t {1}, int64_t {2}); }};
    auto unblock_first {scope_exit([&]() noexcept { db.UnblockRecordWrite(); })};
    db.WaitUntilBlockedWriteEntered();
    db.BlockSnapshot();
    BackgroundCall snapshot {[&] { (void)db.CreateSnapshot(); }};
    auto unblock_snapshot {scope_exit([&]() noexcept {
        db.UnblockRecordWrite();
        db.UnblockSnapshot();
    })};
    coarse_sleep(std::chrono::milliseconds {20});
    CHECK(db.GetSnapshotsCount() == 0);

    db.UnblockRecordWrite();
    CHECK(first.Wait());
    CHECK(first_exchanged);
    db.WaitUntilSnapshotEntered();

    std::atomic_bool second_exchanged {};
    BackgroundCall second {[&] { second_exchanged = db.CompareExchange(collection, id, "value", int64_t {2}, int64_t {3}); }};
    auto unblock_second {scope_exit([&]() noexcept { db.UnblockSnapshot(); })};
    coarse_sleep(std::chrono::milliseconds {20});
    CHECK_FALSE(second.IsFinished());
    CHECK(db.SnapshotRecord(collection, id)["value"].AsInt64() == 2);

    db.UnblockSnapshot();
    CHECK(snapshot.Wait());
    CHECK(second.Wait());
    CHECK(second_exchanged);
}

TEST_CASE("DataBaseSnapshotsDoNotOverlap")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t id {1001};
    db.PrimeRecord(collection, id, MakeDoc({{"value", 1}}));
    db.BlockRecordWrite(id);
    db.StartCommitChanges();
    db.Update(collection, id, "value", int64_t {2});
    db.WaitUntilBlockedWriteEntered();
    db.BlockSnapshot();

    // Both wait for the same change
    BackgroundCall first {[&] { (void)db.CreateSnapshot(); }};
    BackgroundCall second {[&] { (void)db.CreateSnapshot(); }};
    auto unblock {scope_exit([&]() noexcept {
        db.UnblockRecordWrite();
        db.UnblockSnapshot();
    })};
    coarse_sleep(std::chrono::milliseconds {20});
    CHECK(db.GetSnapshotsCount() == 0);

    db.UnblockRecordWrite();
    db.WaitUntilSnapshotEntered();
    coarse_sleep(std::chrono::milliseconds {20});
    CHECK(db.GetSnapshotsCount() == 1);

    db.UnblockSnapshot();
    CHECK(first.Wait());
    CHECK(second.Wait());
    CHECK(db.GetSnapshotsCount() == 2);
}

TEST_CASE("DataBaseKeepsTheOrderOfARecordThroughFailures")
{
    constexpr int64_t CHANGES {3000};
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"record-order"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    *FixedSettingForOverride(settings.DataBase.ReconnectRetryPeriod) = 1;
    *FixedSettingForOverride(settings.DataBase.CommitBatchSize) = 16;
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t id {1001};
    TestDataBase db {settings};
    db.InitializeOpLogs();
    db.PrimeRecord(collection, id, MakeDoc({{"queued", 0}, {"direct", 0}}));
    db.SetWriteFailuresAfter(vector<size_t>(40, size_t {25}));
    db.StartCommitChanges();

    auto read_field {[&](string_view field) -> optional<int64_t> {
        try {
            return db.GetDocument(collection, id)[string(field)].AsInt64();
        }
        catch (const DataBaseException&) {
            return std::nullopt;
        }
    }};

    std::atomic_bool stop {};
    std::atomic_size_t wrong_exchanges {};
    std::atomic_size_t wrong_reads {};

    BackgroundCall producer {[&] {
        for (int64_t i {1}; i <= CHANGES; i++) {
            db.Update(collection, id, "queued", i);
        }
    }};
    BackgroundCall exchanger {[&] {
        int64_t value {0};

        while (value < CHANGES / 10) {
            try {
                bool exchanged {db.CompareExchange(collection, id, "direct", value, value + 1, value % 2 == 0 ? DataBaseChangeOrder::PastQueue : DataBaseChangeOrder::AfterQueue)};
                wrong_exchanges += exchanged ? 0 : 1;
                value++;
            }
            catch (const DataBaseException&) {
                // Nobody else changes the field, so the storage tells what has become of the change
                optional<int64_t> stored_value {};
                (void)WaitUntil([&] {
                    stored_value = read_field("direct");
                    return stored_value.has_value();
                });
                wrong_exchanges += stored_value == value || stored_value == value + 1 ? 0 : 1;
                value = stored_value.value_or(CHANGES);
            }
        }
    }};
    BackgroundCall reader {[&] {
        int64_t last_queued {0};
        int64_t last_direct {0};

        while (!stop) {
            if (auto queued {read_field("queued")}; queued.has_value()) {
                wrong_reads += *queued >= last_queued ? 0 : 1;
                last_queued = *queued;
            }
            if (auto direct {read_field("direct")}; direct.has_value()) {
                wrong_reads += *direct >= last_direct ? 0 : 1;
                last_direct = *direct;
            }
        }
    }};

    CHECK(producer.Wait());
    CHECK(exchanger.Wait());
    stop = true;
    CHECK(reader.Wait());
    CHECK(WaitUntil([&] { return db.WaitCommitChanges(); }));
    CHECK(wrong_exchanges == 0);
    CHECK(wrong_reads == 0);
    CHECK(db.GetFailuresLeft() < 40);

    auto stored_doc {db.SnapshotRecord(collection, id)};
    CHECK(stored_doc["queued"].AsInt64() == CHANGES);
    CHECK(stored_doc["direct"].AsInt64() == CHANGES / 10);
}

TEST_CASE("DataBaseFailedConditionalChangeStopsReadsUntilTheRecovery")
{
    GlobalSettings settings {false};
    DisableRecovery(settings);
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t id {1001};
    db.StartCommitChanges();
    db.SetBackendWriteFailure();
    CHECK_THROWS_AS(db.TryInsert(collection, id, MakeDoc({{"value", 1}})), DataBaseException);
    CHECK_FALSE(db.InValidState());
    CHECK_THROWS_AS(db.GetDocument(collection, id), DataBaseException);

    db.SetBackendWriteFailure(false);
    CHECK(WaitUntil([&] { return db.InValidState(); }));
    CHECK(db.TryInsert(collection, id, MakeDoc({{"value", 1}})));
}

TEST_CASE("DataBaseQueuedChangeFollowsALostConditionalChange")
{
    bool with_oplog {GENERATE(true, false)};
    CAPTURE(with_oplog);
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"lost-conditional-change"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    *FixedSettingForOverride(settings.DataBase.OpLogEnabled) = with_oplog;
    *FixedSettingForOverride(settings.DataBase.PanicShutdownTimeout) = std::numeric_limits<int32_t>::max();
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t id {1001};
    TestDataBase db {settings};
    db.InitializeOpLogs();
    db.PrimeRecord(collection, id, MakeDoc({{"value", 1}}));
    db.StartCommitChanges();
    db.DelayConditionalChange();
    CHECK_THROWS_AS(db.TryUpdate(collection, id, {}, MakeDoc({{"value", 2}})), DataBaseException);
    db.Update(collection, id, "value", int64_t {3});

    CHECK(WaitUntil([&] { return db.WaitCommitChanges(); }));
    CHECK(db.GetReconnectsCount() == 2);
    CHECK(db.SnapshotRecord(collection, id)["value"].AsInt64() == 3);
}

TEST_CASE("DataBaseStopWritesTheQueueAfterALostConditionalChange")
{
    GlobalSettings settings {false};
    DisableRecovery(settings);
    *FixedSettingForOverride(settings.DataBase.ReconnectRetryPeriod) = std::numeric_limits<int32_t>::max();
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t id {1001};
    std::atomic_size_t applied_writes {};

    {
        TestDataBase db {settings};
        db.SetAppliedWritesCounter(&applied_writes);
        db.PrimeRecord(collection, id, MakeDoc({{"value", 1}}));
        db.StartCommitChanges();
        db.DelayConditionalChange();
        CHECK_THROWS_AS(db.TryUpdate(collection, id, {}, MakeDoc({{"value", 2}})), DataBaseException);
        db.Update(collection, id, "value", int64_t {3});
        CHECK(WaitUntil([&] { return db.GetReconnectsCount() == 1; }));
        coarse_sleep(std::chrono::milliseconds {20});
        CHECK(applied_writes == 0);
    }

    // There is no time left to wait for the storage
    CHECK(applied_writes == 1);
}

TEST_CASE("DataBaseWritesChangesInBatches")
{
    GlobalSettings settings {false};
    *FixedSettingForOverride(settings.DataBase.CommitBatchSize) = 4;
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};

    {
        TestDataBase db {settings};

        for (int64_t i {1}; i <= 10; i++) {
            db.Insert(collection, ident_t {i}, MakeDoc({{"value", i}}));
        }

        db.StartCommitChanges();
        CHECK(db.WaitCommitChanges());
        CHECK(db.GetBatchSizes() == vector<size_t> {4, 4, 2});
    }

    // Neighbouring changes of a record are one write, but a delete ends the record
    TestDataBase db {settings};
    db.Insert(collection, ident_t {1}, MakeDoc({{"value", 1}}));
    db.Update(collection, ident_t {1}, "value", int64_t {2});
    db.Update(collection, ident_t {1}, "other", int64_t {3});
    db.Insert(collection, ident_t {2}, MakeDoc({{"value", 4}}));
    db.Update(collection, ident_t {1}, "value", int64_t {5});
    db.Delete(collection, ident_t {1});
    db.Insert(collection, ident_t {1}, MakeDoc({{"value", 6}}));
    db.StartCommitChanges();
    CHECK(db.WaitCommitChanges());
    CHECK(db.GetBatchSizes() == vector<size_t> {2, 3});
    CHECK(db.SnapshotRecord(collection, ident_t {1}) == MakeDoc({{"value", 6}}));
}

TEST_CASE("DataBaseStopWritesTheRestOfTheQueue")
{
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    GlobalSettings settings {false};
    *FixedSettingForOverride(settings.DataBase.CommitBatchSize) = 2;
    string connection {strex("Memory stop_test_{}", std::chrono::steady_clock::now().time_since_epoch().count()).str()};
    auto witness {ConnectToDataBase(&settings, connection, {{collection, DataBaseKeyType::IntId}}, {})};

    {
        auto db {ConnectToDataBase(&settings, connection, {{collection, DataBaseKeyType::IntId}}, {})};
        db.StartCommitChanges();

        for (int64_t i {1}; i <= 100; i++) {
            db.Insert(collection, ident_t {i}, MakeDoc({{"value", i}}));
        }
    }

    CHECK(witness.GetAllIntIds(collection).size() == 100);
}

TEST_CASE("DataBasePanicCallbackMayAskTheDatabase")
{
    GlobalSettings settings {false};
    DisableRecovery(settings);
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    nptr<TestDataBase> asked_db {};
    std::atomic_size_t queued_changes {};
    std::atomic_bool panicked {};
    function<void()> on_panic {[&] {
        queued_changes = asked_db->GetQueueState().PendingChanges;
        (void)asked_db->WaitCommitChanges();
        panicked = true;
    }};
    TestDataBase db {settings, DataBaseStringKeyEscaping::Raw, std::move(on_panic)};
    asked_db = &db;

    // Without the oplog the change can't be saved anywhere, so it stays in the queue
    db.SetBackendWriteFailure();
    db.Insert(collection, ident_t {1001}, MakeDoc({{"value", 1}}));
    db.StartCommitChanges();
    CHECK(WaitUntil([&] { return panicked.load(); }));
    CHECK(queued_changes == 1);
}

TEST_CASE("DataBaseSlowReadDoesNotBlockOtherReads")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t blocked_id {ident_t {1001}};
    ident_t free_id {ident_t {1002}};

    db.PrimeRecord(collection, blocked_id, MakeDoc({{"value", 11}}));
    db.PrimeRecord(collection, free_id, MakeDoc({{"value", 22}}));
    db.BlockRecordRead(blocked_id);

    std::promise<AnyData::Document> blocked_promise {};
    auto blocked_future {blocked_promise.get_future()};
    std::thread blocked_reader {[&] {
        try {
            blocked_promise.set_value(db.GetDocument(collection, blocked_id));
        }
        catch (...) {
            blocked_promise.set_exception(std::current_exception());
        }
    }};

    db.WaitUntilBlockedReadEntered();

    std::promise<AnyData::Document> free_promise {};
    auto free_future {free_promise.get_future()};
    std::thread free_reader {[&] {
        try {
            free_promise.set_value(db.GetDocument(collection, free_id));
        }
        catch (...) {
            free_promise.set_exception(std::current_exception());
        }
    }};

    REQUIRE(free_future.wait_for(std::chrono::milliseconds {200}) == std::future_status::ready);
    auto free_doc {free_future.get()};
    REQUIRE(!free_doc.Empty());
    CHECK(free_doc["value"].AsInt64() == 22);

    db.UnblockRecordRead();

    auto blocked_doc {blocked_future.get()};
    REQUIRE(!blocked_doc.Empty());
    CHECK(blocked_doc["value"].AsInt64() == 11);

    blocked_reader.join();
    free_reader.join();
}

TEST_CASE("DataBaseRestorePendingDeleteIsIdempotent")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"restore-delete"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    WriteRecoveryLogs(recovery_logs, "delete test_collection 1001\n");

    {
        TestDataBase db {settings};
        db.InitializeOpLogs();

        REQUIRE_NOTHROW(db.RestorePendingChanges());
        CHECK(db.SnapshotRecord(hashes.to_hashed_string("test_collection"), ident_t {1001}).Empty());
    }

    CheckRecoveryLogsCleared(recovery_logs);
}

TEST_CASE("DataBaseRestoreCompletesInterruptedCleanup")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"restore-cleanup"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    WriteRecoveryLogs(recovery_logs, "", "insert test_collection 1001 {\"value\":1}\n");

    {
        TestDataBase db {settings};
        REQUIRE_NOTHROW(db.InitializeOpLogs());
        REQUIRE_NOTHROW(db.RestorePendingChanges());
        CHECK(db.SnapshotRecord(hashes.to_hashed_string("test_collection"), ident_t {1001}).Empty());
    }

    CheckRecoveryLogsCleared(recovery_logs);
}

TEST_CASE("DataBaseRestorePendingInsertSkipsEqualDocument")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"restore-insert-same"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    WriteRecoveryLogs(recovery_logs, "insert test_collection 1001 {\"value\":1}\n");

    hstring collection {hashes.to_hashed_string("test_collection")};
    {
        TestDataBase db {settings};
        db.PrimeRecord(collection, ident_t {1001}, MakeDoc({{"value", 1}}));
        db.InitializeOpLogs();

        REQUIRE_NOTHROW(db.RestorePendingChanges());

        auto doc {db.SnapshotRecord(collection, ident_t {1001})};
        REQUIRE(!doc.Empty());
        CHECK(doc["value"].AsInt64() == 1);
    }

    CheckRecoveryLogsCleared(recovery_logs);
}

TEST_CASE("DataBaseRestorePendingInsertDetectsConflict")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"restore-insert-conflict"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    WriteRecoveryLogs(recovery_logs, "insert test_collection 1001 {\"value\":1}\n");

    hstring collection {hashes.to_hashed_string("test_collection")};
    {
        TestDataBase db {settings};
        db.PrimeRecord(collection, ident_t {1001}, MakeDoc({{"value", 2}}));
        db.InitializeOpLogs();

        REQUIRE_THROWS_AS(db.RestorePendingChanges(), DataBaseException);
    }
}

TEST_CASE("DataBaseRestoreComparesNumbersExactly")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"restore-close-numbers"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_collection")};

    // Close to the stored value, and still a change
    WriteRecoveryLogs(recovery_logs, "update test_collection 1001 {\"value\":1000009.0}\nupdate test_collection 1002 {\"list\":[1.0,{\"nested\":2.000001}]}\n");

    {
        AnyData::Document record {};
        record.Assign("value", 1000000.0);
        AnyData::Dict nested {};
        nested.Emplace("nested", 2.0);
        AnyData::Array list {};
        list.EmplaceBack(1.0);
        list.EmplaceBack(std::move(nested));
        AnyData::Document list_record {};
        list_record.Assign("list", std::move(list));

        TestDataBase db {settings};
        db.PrimeRecord(collection, ident_t {1001}, record);
        db.PrimeRecord(collection, ident_t {1002}, list_record);
        db.InitializeOpLogs();
        REQUIRE_NOTHROW(db.RestorePendingChanges());
        CHECK(db.SnapshotRecord(collection, ident_t {1001})["value"].AsDouble() == 1000009.0);
        CHECK(db.SnapshotRecord(collection, ident_t {1002})["list"].AsArray()[1].AsDict()["nested"].AsDouble() == 2.000001);
    }

    CheckRecoveryLogsCleared(recovery_logs);

    // A record inserted by somebody else with a close value is still a conflict
    WriteRecoveryLogs(recovery_logs, "insert test_collection 1001 {\"value\":1000009.0}\n");
    AnyData::Document foreign_record {};
    foreign_record.Assign("value", 1000000.0);
    TestDataBase db {settings};
    db.PrimeRecord(collection, ident_t {1001}, foreign_record);
    db.InitializeOpLogs();
    CHECK_THROWS_AS(db.RestorePendingChanges(), DataBaseException);
}

TEST_CASE("DataBaseRestoreRefusesTheRecordsOfANewerOwner")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"restore-newer-owner"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_collection")};
    string_view pending_content {"update test_collection 1001 {\"value\":2}\n"};
    WriteRecoveryLogs(recovery_logs, pending_content);

    // Whether the storage has got the change or not
    int64_t stored_value {GENERATE(int64_t {1}, int64_t {2})};
    CAPTURE(stored_value);

    {
        TestDataBase db {settings};
        db.PrimeRecord(collection, ident_t {1001}, MakeDoc({{"value", stored_value}, {DATABASE_MARK_FIELD, 5}}));
        db.RaiseWriterNumber(4);
        db.InitializeOpLogs();
        CHECK_THROWS_AS(db.RestorePendingChanges(), DataBaseException);
        CHECK(db.SnapshotRecord(collection, ident_t {1001})["value"].AsInt64() == stored_value);
    }

    CHECK(fs::read_file(recovery_logs.PendingPath()) == string(pending_content));

    {
        TestDataBase db {settings};
        db.PrimeRecord(collection, ident_t {1001}, MakeDoc({{"value", stored_value}, {DATABASE_MARK_FIELD, 5}}));
        db.RaiseWriterNumber(5);
        db.InitializeOpLogs();
        CHECK_NOTHROW(db.RestorePendingChanges());
        CHECK(db.SnapshotRecord(collection, ident_t {1001})["value"].AsInt64() == 2);
    }

    CheckRecoveryLogsCleared(recovery_logs);
}

TEST_CASE("DataBaseRestoreWaitsForAReadyStorage")
{
    GlobalSettings settings {false};
    ScopedRecoveryLogs recovery_logs {"restore-not-ready"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    string_view pending_content {"delete test_collection 1001\n"};
    WriteRecoveryLogs(recovery_logs, pending_content);

    {
        TestDataBase db {settings};
        db.SetBackendWriteFailure();
        db.InitializeOpLogs();
        CHECK_THROWS_AS(db.RestorePendingChanges(), DataBaseException);
    }

    CHECK(fs::read_file(recovery_logs.PendingPath()) == string(pending_content));
}

TEST_CASE("DataBaseOplogKeepsTheMarkOfARecreatedRecord")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"oplog-mark"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t id {1001};
    auto marked_doc {MakeDoc({{"value", 1}, {DATABASE_MARK_FIELD, 5}})};

    {
        TestDataBase db {settings};
        db.PrimeRecord(collection, id, marked_doc);
        db.RaiseWriterNumber(5);
        db.InitializeOpLogs();
        CHECK(db.GetRecordMark(collection, id) == 5);
        db.SetBackendWriteFailure();
        db.Delete(collection, id);
        db.Insert(collection, id, MakeDoc({{"value", 2}}));
        db.StartCommitChanges();
        db.WaitUntilCommitOperationWrittenToOpLog(2);
    }

    // The next start knows about the mark only from the log
    TestDataBase db {settings};
    db.RaiseWriterNumber(5);
    db.InitializeOpLogs();
    REQUIRE_NOTHROW(db.RestorePendingChanges());
    CHECK(db.GetRecordMark(collection, id) == 5);
    CHECK(db.GetDocument(collection, id) == MakeDoc({{"value", 2}}));
}

TEST_CASE("DataBaseRefusedChangesStayOutOfTheOplog")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"refused-oplog"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_collection")};
    std::atomic_int32_t refusals {};
    std::atomic_int32_t panics {};

    {
        TestDataBase db {settings, DataBaseStringKeyEscaping::Raw, [&] { ++panics; }};
        db.PrimeRecord(collection, ident_t {1001}, MakeDoc({{"value", 1}, {DATABASE_MARK_FIELD, 5}}));
        db.RaiseWriterNumber(4);
        db.SetRefusalCallback([&] { ++refusals; });
        db.InitializeOpLogs();
        db.Update(collection, ident_t {1001}, "value", int64_t {2});
        db.Insert(collection, ident_t {1002}, MakeDoc({{"value", 1}}));
        db.StartCommitChanges();
        CHECK_THROWS_AS(db.SetRefusalCallback([] { }), VerificationException);
        CHECK_FALSE(db.WaitCommitChanges());
        CHECK(WaitUntil([&] { return refusals != 0; }));
        CHECK(db.SnapshotRecord(collection, ident_t {1001})["value"].AsInt64() == 1);
        CHECK(db.SnapshotRecord(collection, ident_t {1002}).Empty());
    }

    CHECK(refusals == 1);
    CHECK(panics == 0);
    CheckRecoveryLogsCleared(recovery_logs);
}

TEST_CASE("DataBaseRefusalDuringAFailingWriteSavesNothing")
{
    bool with_oplog {GENERATE(true, false)};
    CAPTURE(with_oplog);
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"refusal-during-failure"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    *FixedSettingForOverride(settings.DataBase.OpLogEnabled) = with_oplog;
    *FixedSettingForOverride(settings.DataBase.PanicShutdownTimeout) = std::numeric_limits<int32_t>::max();
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t taken_id {1001};
    ident_t queued_id {1002};
    std::atomic_int32_t refusals {};
    std::atomic_int32_t panics {};

    {
        TestDataBase db {settings, DataBaseStringKeyEscaping::Raw, [&] { ++panics; }};
        db.PrimeRecord(collection, taken_id, MakeDoc({{"value", 1}, {DATABASE_MARK_FIELD, 5}}));
        db.PrimeRecord(collection, queued_id, MakeDoc({{"value", 1}}));
        db.RaiseWriterNumber(4);
        db.SetRefusalCallback([&] { ++refusals; });
        db.InitializeOpLogs();
        db.StartCommitChanges();
        db.BlockRecordWrite(queued_id);
        db.SetWriteFailuresAfter({0});
        db.Update(collection, queued_id, "value", int64_t {2});
        db.WaitUntilBlockedWriteEntered();

        CHECK_THROWS_AS(db.CompareExchange(collection, taken_id, "value", int64_t {1}, int64_t {2}, DataBaseChangeOrder::PastQueue), DataBaseException);
        db.UnblockRecordWrite();
        CHECK_FALSE(db.WaitCommitChanges());
    }

    CHECK(refusals == 1);
    CHECK(panics == 0);
    CHECK(fs::read_file(recovery_logs.PendingPath()).value_or(string {}).empty());
}

TEST_CASE("DataBaseRefusalStopsTheReplay")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"refused-replay"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t taken_id {1001};
    ident_t queued_id {1002};
    std::atomic_bool refused {};
    TestDataBase db {settings};
    db.PrimeRecord(collection, taken_id, MakeDoc({{"value", 1}, {DATABASE_MARK_FIELD, 5}}));
    db.RaiseWriterNumber(4);
    db.SetRefusalCallback([&] { refused = true; });
    db.InitializeOpLogs();
    db.StartCommitChanges();
    db.BlockRecordWrite(taken_id);
    BackgroundCall exchange {[&] { (void)db.CompareExchange(collection, taken_id, "value", int64_t {1}, int64_t {2}, DataBaseChangeOrder::PastQueue); }};
    auto unblock {scope_exit([&]() noexcept { db.UnblockRecordWrite(); })};
    db.WaitUntilBlockedWriteEntered();

    // Another thread meets the newer owner between the two steps of the replay: the look at the records and the writes
    db.SetOnGetRecord([&] {
        db.UnblockRecordWrite();
        (void)WaitUntil([&] { return refused.load(); });
    });
    db.SetWriteFailuresAfter({0});
    db.Insert(collection, queued_id, MakeDoc({{"value", 1}}));

    CHECK_FALSE(exchange.Wait());
    CHECK(refused);
    coarse_sleep(std::chrono::milliseconds {20});
    CHECK(db.SnapshotRecord(collection, queued_id).Empty());
}

TEST_CASE("DataBaseFailureDuringARecoveryNeedsAnotherOne")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"failure-during-recovery"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t changed_id {1001};
    ident_t queued_id {1002};
    TestDataBase db {settings};
    db.InitializeOpLogs();
    db.PrimeRecord(collection, changed_id, MakeDoc({{"value", 1}}));
    db.StartCommitChanges();
    db.BlockRecordWrite(changed_id);
    db.LoseConditionalAnswer();
    BackgroundCall exchange {[&] { (void)db.CompareExchange(collection, changed_id, "value", int64_t {1}, int64_t {2}, DataBaseChangeOrder::PastQueue); }};
    auto unblock {scope_exit([&]() noexcept { db.UnblockRecordWrite(); })};
    db.WaitUntilBlockedWriteEntered();

    // The queue has a failure of its own, and the storage is connected again when the conditional change loses its answer
    std::atomic_size_t reconnects_before_failure {};
    db.SetOnGetRecord([&] {
        db.UnblockRecordWrite();
        (void)WaitUntil([&] { return exchange.IsFinished(); });
        reconnects_before_failure = db.GetReconnectsCount();
    });
    db.SetWriteFailuresAfter({0});
    db.Insert(collection, queued_id, MakeDoc({{"value", 1}}));
    CHECK_FALSE(exchange.Wait());

    // A read may answer again only after the storage has confirmed what it has
    db.WaitUntilPendingChangesRestored();
    CHECK(WaitUntil([&] { return db.InValidState(); }));
    CHECK(reconnects_before_failure == 1);
    CHECK(db.GetReconnectsCount() == 2);
    CHECK(db.GetDocument(collection, changed_id)["value"].AsInt64() == 2);
    CHECK(db.WaitCommitChanges());
    CHECK_FALSE(db.SnapshotRecord(collection, queued_id).Empty());
}

TEST_CASE("DataBaseReplayMayGetFurtherInsideOnePortion")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"advancing-replay"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    *FixedSettingForOverride(settings.DataBase.PanicShutdownTimeout) = std::numeric_limits<int32_t>::max();
    *FixedSettingForOverride(settings.DataBase.ReconnectRetryPeriod) = 1;
    *FixedSettingForOverride(settings.DataBase.CommitBatchSize) = 256;
    hstring collection {hashes.to_hashed_string("test_collection")};
    std::atomic_int32_t panics {};
    TestDataBase db {settings, DataBaseStringKeyEscaping::Raw, [&] { ++panics; }};
    db.InitializeOpLogs();

    for (int64_t i {1}; i <= 200; i++) {
        db.Insert(collection, ident_t {i}, MakeDoc({{"value", i}}));
    }

    // All of it is one portion of the log, and every attempt saves a little more
    db.SetWriteFailuresAfter(vector<size_t>(15, size_t {10}));
    db.StartCommitChanges();
    CHECK(WaitUntil([&] { return db.WaitCommitChanges() || panics != 0; }));
    CHECK(panics == 0);
    CHECK(db.GetFailuresLeft() == 0);
    CHECK(db.GetAllDocumentIds(collection).size() == 200);
}

TEST_CASE("DataBaseRestoreRefusesACommittedLogOfOtherChanges")
{
    string_view committed_content {GENERATE("insert test_collection 1001 {\"value\":3}\n", //
        "insert test_collection 1001 {\"value\":1}\ninsert test_collection 1002 {\"value\":3}\n", //
        "insert test_collection 1001 {\"value\":1}\ninsert test_collection 1002 {\"value\":2}\ndelete test_collection 1001\n")};
    CAPTURE(committed_content);
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"foreign-committed-log"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    string pending_content {"insert test_collection 1001 {\"value\":1}\ninsert test_collection 1002 {\"value\":2}\n"};
    WriteRecoveryLogs(recovery_logs, pending_content, committed_content);

    TestDataBase db {settings};
    CHECK_THROWS_WITH(db.InitializeOpLogs(), Catch::Matchers::ContainsSubstring("Committed database changes file doesn't match pending database changes file"));
    CHECK_THROWS_WITH(db.RestorePendingChanges(), Catch::Matchers::ContainsSubstring("Recovery log has to be opened before its changes are restored"));
    CHECK(db.GetBatchSizes().empty());
    CHECK(fs::read_file(recovery_logs.PendingPath()) == pending_content);
    CHECK(fs::read_file(recovery_logs.CommittedPath()) == string {committed_content});
}

// The replay writes a long log in steps, so it would save everything before the step with the command that nobody can read
TEST_CASE("DataBaseRestoreRefusesALogWithAnUnreadableCommand")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"unreadable-log"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_collection")};
    string readable_content {};

    for (int64_t i {1}; i <= 300; i++) {
        readable_content += strex("insert test_collection {} {{\"value\":1}}\n", i).str();
    }

    WriteRecoveryLogs(recovery_logs, readable_content + "upsert test_collection 301 {\"value\":1}\n");
    TestDataBase db {settings};
    CHECK_THROWS_WITH(db.InitializeOpLogs(), Catch::Matchers::ContainsSubstring("Oplog file has unknown command"));
    CHECK_THROWS_WITH(db.RestorePendingChanges(), Catch::Matchers::ContainsSubstring("Recovery log has to be opened before its changes are restored"));
    CHECK(db.GetBatchSizes().empty());

    // An operator can take the files while the server that has failed is still there
    CHECK_NOTHROW(DataBaseRecoveryLog {string(recovery_logs.PendingPath())});
    CHECK_NOTHROW(DataBaseRecoveryLog {string(recovery_logs.CommittedPath())});
    WriteRecoveryLogs(recovery_logs, readable_content);
    CHECK(db.InitializeOpLogs());
    db.RestorePendingChanges();
    CHECK(db.GetAllDocumentIds(collection).size() == 300);
}

TEST_CASE("DataBaseRestoreMayBeRepeatedAfterAFailure")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"repeated-restore"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    *FixedSettingForOverride(settings.DataBase.PanicShutdownTimeout) = std::numeric_limits<int32_t>::max();
    *FixedSettingForOverride(settings.DataBase.ReconnectRetryPeriod) = 1;
    *FixedSettingForOverride(settings.DataBase.CommitBatchSize) = 256;
    hstring collection {hashes.to_hashed_string("test_collection")};
    string pending_content {};

    for (int64_t i {1}; i <= 20; i++) {
        pending_content += strex("insert test_collection {} {{\"value\":1}}\n", i).str();
    }

    WriteRecoveryLogs(recovery_logs, pending_content);
    std::atomic_int32_t panics {};
    TestDataBase db {settings, DataBaseStringKeyEscaping::Raw, [&] { ++panics; }};
    db.SetWritesPerCall(1);
    db.SetWriteFailuresAfter({19});
    CHECK(db.InitializeOpLogs());
    CHECK_THROWS_WITH(db.RestorePendingChanges(), Catch::Matchers::ContainsSubstring("Storage failed while pending database changes were restored"));
    CHECK(db.GetQueueState().LoggedChanges == 20);

    db.RestorePendingChanges();
    CHECK(db.GetQueueState().LoggedChanges == 0);
    CHECK(db.GetAllDocumentIds(collection).size() == 20);

    // How far the start has got says nothing about a later outage, where every attempt saves a little more
    for (int64_t i {21}; i <= 40; i++) {
        db.Insert(collection, ident_t {i}, MakeDoc({{"value", i}}));
    }

    db.SetWriteFailuresAfter(vector<size_t>(10, size_t {1}));
    db.StartCommitChanges();
    CHECK(WaitUntil([&] { return db.WaitCommitChanges() || panics != 0; }));
    CHECK(panics == 0);
    CHECK(db.GetFailuresLeft() == 0);
    CHECK(db.GetAllDocumentIds(collection).size() == 40);
}

TEST_CASE("DataBaseReplayJoinsSmallPortions")
{
    constexpr size_t COMMANDS {600};
    constexpr size_t STEP_SIZE {256};
    constexpr size_t SAVED_COMMANDS {300};
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"small-portions"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_collection")};
    string pending_content {};

    for (size_t i {1}; i <= COMMANDS; i++) {
        pending_content += strex("insert test_collection {} {{\"value\":{}}}\n", i, i).str();
    }

    // Every command is a portion of its own
    WriteRecoveryLogs(recovery_logs, pending_content);

    {
        TestDataBase db {settings};
        db.InitializeOpLogs();
        db.SetWriteFailuresAfter({SAVED_COMMANDS});
        CHECK_THROWS_AS(db.RestorePendingChanges(), DataBaseException);
        CHECK(db.GetBatchSizes() == vector<size_t> {STEP_SIZE, STEP_SIZE});
    }

    // The broken step is found in the storage, and its place in the logs
    {
        TestDataBase db {settings};

        for (size_t i {1}; i <= SAVED_COMMANDS; i++) {
            db.PrimeRecord(collection, ident_t {numeric_cast<int64_t>(i)}, MakeDoc({{"value", numeric_cast<int64_t>(i)}}));
        }

        db.InitializeOpLogs();
        db.RestorePendingChanges();
        CHECK(db.GetBatchSizes() == vector<size_t> {STEP_SIZE * 2 - SAVED_COMMANDS, COMMANDS - STEP_SIZE * 2});
        CHECK(db.GetAllDocumentIds(collection).size() == COMMANDS);
    }

    CheckRecoveryLogsCleared(recovery_logs);
}

TEST_CASE("DataBaseSavesTheQueueBetweenLongReconnections")
{
    constexpr int64_t CHANGES {20};
    bool conditional_change_fails {GENERATE(false, true)};
    CAPTURE(conditional_change_fails);
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"long-reconnections"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    *FixedSettingForOverride(settings.DataBase.ReconnectRetryPeriod) = 1;
    hstring collection {hashes.to_hashed_string("test_collection")};
    TestDataBase db {settings};
    db.InitializeOpLogs();
    db.StartCommitChanges();

    if (conditional_change_fails) {
        db.DelayConditionalChange();
        CHECK_THROWS_AS(db.TryInsert(collection, ident_t {CHANGES + 1}, MakeDoc({{"value", 1}})), DataBaseException);
    }

    db.SetBackendWriteFailure();
    db.SetReconnectTime(std::chrono::milliseconds {10});

    // The storage stays away, and every attempt takes longer than the pause before the next one
    for (int64_t i {1}; i <= CHANGES; i++) {
        db.Insert(collection, ident_t {i}, MakeDoc({{"value", i}}));
        REQUIRE(WaitUntil([&] { return db.GetQueueState().PendingChanges == 0; }));
    }

    // A saved change is not a stored one yet
    CHECK(db.GetQueueState().LoggedChanges == numeric_cast<size_t>(CHANGES));
    CHECK(db.GetDbRequestsTotal() == 0);

    db.SetBackendWriteFailure(false);
    CHECK(WaitUntil([&] { return db.WaitCommitChanges(); }));
    CHECK(db.GetQueueState().LoggedChanges == 0);
    CHECK(db.GetAllDocumentIds(collection).size() == numeric_cast<size_t>(CHANGES + (conditional_change_fails ? 1 : 0)));
}

TEST_CASE("DataBasePanicsWhenTheReplayGetsNoFurther")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"failing-replay"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    *FixedSettingForOverride(settings.DataBase.PanicShutdownTimeout) = std::numeric_limits<int32_t>::max();
    *FixedSettingForOverride(settings.DataBase.ReconnectRetryPeriod) = 5;
    *FixedSettingForOverride(settings.DataBase.CommitBatchSize) = 1;
    hstring collection {hashes.to_hashed_string("test_collection")};
    std::atomic_int32_t panics {};
    TestDataBase db {settings, DataBaseStringKeyEscaping::Raw, [&] { ++panics; }};
    db.InitializeOpLogs();
    db.StartCommitChanges();
    int64_t last_id {0};

    auto insert_records {[&](int64_t count) {
        for (int64_t i {0}; i < count; i++) {
            db.Insert(collection, ident_t {++last_id}, MakeDoc({{"value", last_id}}));
        }
    }};

    // Every attempt saves one more change, and there are far more of them than a stuck storage is given
    db.SetWriteFailuresAfter({0, 1, 1, 1, 1, 1, 1, 1, 1});
    insert_records(12);
    CHECK(WaitUntil([&] { return db.WaitCommitChanges() || panics != 0; }));
    CHECK(db.GetFailuresLeft() == 0);

    // Attempts of different failures are not counted together
    for (int32_t i {0}; i < 3; i++) {
        db.SetWriteFailuresAfter({0, 0, 0, 0, 0});
        insert_records(1);
        CHECK(WaitUntil([&] { return db.WaitCommitChanges() || panics != 0; }));
        CHECK(db.GetFailuresLeft() == 0);
    }

    CHECK(panics == 0);
    CHECK(db.GetAllDocumentIds(collection).size() == numeric_cast<size_t>(last_id));

    db.SetWriteFailuresAfter(vector<size_t>(20));
    insert_records(1);
    CHECK(WaitUntil([&] { return panics != 0; }));
    CHECK(db.GetFailuresLeft() == 14);
}

TEST_CASE("DataBaseReplayWithProgressIsNotAFailedAttempt")
{
    constexpr size_t ATTEMPTS {20};
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"replay-with-progress"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    *FixedSettingForOverride(settings.DataBase.PanicShutdownTimeout) = std::numeric_limits<int32_t>::max();
    *FixedSettingForOverride(settings.DataBase.ReconnectRetryPeriod) = 1;
    *FixedSettingForOverride(settings.DataBase.CommitBatchSize) = 1;
    hstring collection {hashes.to_hashed_string("test_collection")};
    std::atomic_int32_t panics {};
    TestDataBase db {settings, DataBaseStringKeyEscaping::Raw, [&] { ++panics; }};
    db.InitializeOpLogs();

    for (int64_t i {1}; i <= 5; i++) {
        db.Insert(collection, ident_t {i}, MakeDoc({{"value", i}}));
    }

    // The storage loses the first change, takes two of them in the first attempt, and then nothing more
    vector<size_t> failures {0, 2};
    failures.resize(failures.size() + ATTEMPTS);
    db.SetWritesPerCall(1);
    db.SetWriteFailuresAfter(failures);
    db.StartCommitChanges();

    CHECK(WaitUntil([&] { return panics != 0; }));
    CHECK(db.GetFailuresLeft() == ATTEMPTS - 5);
}

TEST_CASE("DataBaseRestorePendingUpdateSkipsAlreadyAppliedPatch")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"restore-update-same"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    WriteRecoveryLogs(recovery_logs, "update test_collection 1001 {\"value\":1}\n");

    hstring collection {hashes.to_hashed_string("test_collection")};
    {
        TestDataBase db {settings};
        db.PrimeRecord(collection, ident_t {1001}, MakeDoc({{"value", 1}, {"other", 7}}));
        db.InitializeOpLogs();

        REQUIRE_NOTHROW(db.RestorePendingChanges());

        auto doc {db.SnapshotRecord(collection, ident_t {1001})};
        REQUIRE(!doc.Empty());
        CHECK(doc["value"].AsInt64() == 1);
        CHECK(doc["other"].AsInt64() == 7);
    }

    CheckRecoveryLogsCleared(recovery_logs);
}

TEST_CASE("DataBaseRestorePendingUpdateAppliesPatch")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"restore-update-apply"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    WriteRecoveryLogs(recovery_logs, "update test_collection 1001 {\"value\":3,\"added\":9}\n");

    hstring collection {hashes.to_hashed_string("test_collection")};
    {
        TestDataBase db {settings};
        db.PrimeRecord(collection, ident_t {1001}, MakeDoc({{"value", 1}, {"other", 7}}));
        db.InitializeOpLogs();

        REQUIRE_NOTHROW(db.RestorePendingChanges());

        auto doc {db.SnapshotRecord(collection, ident_t {1001})};
        REQUIRE(!doc.Empty());
        CHECK(doc["value"].AsInt64() == 3);
        CHECK(doc["other"].AsInt64() == 7);
        CHECK(doc["added"].AsInt64() == 9);
    }

    CheckRecoveryLogsCleared(recovery_logs);
}

TEST_CASE("DataBaseRestorePendingRejectsInvalidUtf8StringKey")
{
    GlobalSettings settings {false};
    ScopedRecoveryLogs recovery_logs {"restore-invalid-utf8-string-key"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());

    string pending_content {"insert test_string_collection "};
    pending_content.push_back(static_cast<char>(0xC3));
    pending_content += " {\"value\":1}\n";
    WriteRecoveryLogs(recovery_logs, pending_content);

    {
        TestDataBase db {settings};
        REQUIRE_THROWS_AS(db.InitializeOpLogs(), DataBaseException);
    }
}

TEST_CASE("DataBaseInitializeOpLogsRejectsUnknownCommand")
{
    GlobalSettings settings {false};
    ScopedRecoveryLogs recovery_logs {"oplog-unknown-command"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    WriteRecoveryLogs(recovery_logs, "upsert test_collection 1001 {\"value\":1}\n");

    {
        TestDataBase db {settings};
        REQUIRE_THROWS_AS(db.InitializeOpLogs(), DataBaseException);
    }
}

TEST_CASE("DataBaseInitializeOpLogsRejectsInvalidNumericKey")
{
    GlobalSettings settings {false};
    ScopedRecoveryLogs recovery_logs {"oplog-invalid-numeric-key"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    WriteRecoveryLogs(recovery_logs, "insert test_collection invalid-id {\"value\":1}\n");

    {
        TestDataBase db {settings};
        REQUIRE_THROWS_AS(db.InitializeOpLogs(), DataBaseException);
    }
}

TEST_CASE("DataBaseInitializeOpLogsRejectsInvalidEscapedFileStringKey")
{
    GlobalSettings settings {false};
    ScopedRecoveryLogs recovery_logs {"oplog-invalid-file-key"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    WriteRecoveryLogs(recovery_logs, "insert test_string_collection bad%zz {\"value\":1}\n");

    {
        TestDataBase db {settings, DataBaseStringKeyEscaping::File};
        REQUIRE_THROWS_AS(db.InitializeOpLogs(), DataBaseException);
    }
}

TEST_CASE("DataBaseInitializeOpLogsRejectsInvalidHexStringKey")
{
    GlobalSettings settings {false};
    ScopedRecoveryLogs recovery_logs {"oplog-invalid-hex-key"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    WriteRecoveryLogs(recovery_logs, "insert test_string_collection s_1 {\"value\":1}\n");

    {
        TestDataBase db {settings, DataBaseStringKeyEscaping::Hex};
        REQUIRE_THROWS_AS(db.InitializeOpLogs(), DataBaseException);
    }
}

TEST_CASE("DataBaseConnectionLeavesTheRecoveryLogAlone")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"connection"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_collection")};
    DataBaseCollectionSchemas schemas {{collection, DataBaseKeyType::IntId}};

    {
        auto db {ConnectToDataBase(&settings, "Memory", schemas, {})};
        CHECK_FALSE(fs::exists(recovery_logs.PendingPath()));
        CHECK_FALSE(fs::exists(recovery_logs.CommittedPath()));
    }

    WriteRecoveryLogs(recovery_logs, "insert test_collection 1 {\"value\":1}\n");
    auto db {ConnectToDataBase(&settings, "Memory", schemas, {})};
    CHECK(db.GetAllIntIds(collection).empty());

    // An open log is closed for everybody else
    {
        DataBaseRecoveryLog pending_log {string(recovery_logs.PendingPath())};
        DataBaseRecoveryLog committed_log {string(recovery_logs.CommittedPath())};
        CHECK(pending_log.GetCommandsCount() == 1);
        CHECK(committed_log.GetCommandsCount() == 0);
    }

    CHECK(db.InitializeOpLogs());
    CHECK_THROWS_AS(DataBaseRecoveryLog {string(recovery_logs.PendingPath())}, DataBaseException);
    CHECK_THROWS_AS(DataBaseRecoveryLog {string(recovery_logs.CommittedPath())}, DataBaseException);
    CHECK(db.GetAllIntIds(collection).empty());

    db.RestorePendingChanges();
    CHECK(db.GetAllIntIds(collection) == vector<ident_t> {ident_t {1}});
}

TEST_CASE("DataBaseTellsWhetherTheLogHasChanges")
{
    struct LogState
    {
        string Name {};
        string Pending {};
        string Committed {};
        size_t StoredRecords {}; // What the storage has got before the crash
        size_t LoggedChanges {}; // What the log still has for it
        size_t RestoredRecords {};
    };

    string first {"insert test_collection 1 {\"value\":1}\n"};
    string both {first + "insert test_collection 2 {\"value\":2}\n"};
    vector<LogState> states {
        {.Name = "empty", .StoredRecords = 1, .RestoredRecords = 1},
        {.Name = "pending", .Pending = both, .LoggedChanges = 2, .RestoredRecords = 2},
        {.Name = "partly committed", .Pending = both, .Committed = first, .StoredRecords = 1, .LoggedChanges = 1, .RestoredRecords = 2},
        // The log does not know what the storage has, only the replay finds it out
        {.Name = "not confirmed", .Pending = both, .Committed = first, .StoredRecords = 2, .LoggedChanges = 1, .RestoredRecords = 2},
        {.Name = "committed", .Pending = both, .Committed = both, .StoredRecords = 2, .RestoredRecords = 2},
        {.Name = "interrupted cleanup", .Committed = both, .StoredRecords = 2, .RestoredRecords = 2},
    };

    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    DataBaseCollectionSchemas schemas {{collection, DataBaseKeyType::IntId}};

    for (const auto& state : states) {
        CAPTURE(state.Name);
        GlobalSettings settings {false};
        GlobalSettings other_settings {false};
        ScopedRecoveryLogs recovery_logs {"log-state"};
        string connection {strex("Memory {}", MakeMemoryStorageName("log_state")).str()};
        auto other_db {ConnectToDataBase(&other_settings, connection, schemas, {})};

        for (size_t i {1}; i <= state.StoredRecords; i++) {
            REQUIRE(other_db.TryInsert(collection, ident_t {numeric_cast<int64_t>(i)}, MakeDoc({{"value", numeric_cast<int64_t>(i)}})));
        }

        WriteRecoveryLogs(recovery_logs, state.Pending, state.Committed);
        auto check_logs {[&]() {
            CHECK(fs::read_file(recovery_logs.PendingPath()) == optional<string> {state.Pending});
            CHECK(fs::read_file(recovery_logs.CommittedPath()) == optional<string> {state.Committed});
        }};

        // Without the setting nobody looks into the files
        {
            auto db {ConnectToDataBase(&settings, connection, schemas, {})};
            CHECK_FALSE(db.InitializeOpLogs());
            db.RestorePendingChanges();
        }

        CHECK(other_db.GetAllIntIds(collection).size() == state.StoredRecords);
        check_logs();
        ConfigureRecoverySettings(settings, recovery_logs.PendingPath());

        // Whoever leaves after the answer has changed nothing
        {
            auto db {ConnectToDataBase(&settings, connection, schemas, {})};
            CHECK(db.InitializeOpLogs() == (state.LoggedChanges != 0));
            CHECK(db.GetQueueState().LoggedChanges == state.LoggedChanges);
        }

        CHECK(other_db.GetAllIntIds(collection).size() == state.StoredRecords);
        check_logs();

        {
            auto db {ConnectToDataBase(&settings, connection, schemas, {})};
            CHECK(db.InitializeOpLogs() == (state.LoggedChanges != 0));
            db.RestorePendingChanges();
            CHECK(db.GetQueueState().LoggedChanges == 0);
        }

        CHECK(other_db.GetAllIntIds(collection).size() == state.RestoredRecords);
        CheckRecoveryLogsCleared(recovery_logs);
    }
}

TEST_CASE("DataBaseCommitsNeedARestoredLog")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"commits-need-a-log"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    *FixedSettingForOverride(settings.DataBase.PanicShutdownTimeout) = std::numeric_limits<int32_t>::max();
    hstring collection {hashes.to_hashed_string("test_collection")};
    DataBaseCollectionSchemas schemas {{collection, DataBaseKeyType::IntId}};
    string pending {"insert test_collection 1 {\"value\":1}\n"};

    auto check_refusal {[&](DataBase& db) {
        CHECK_THROWS_WITH(db.StartCommitChanges(), Catch::Matchers::ContainsSubstring("Recovery log has to be restored before commits start"));

        // The commits have not started, so nothing leaves the queue
        db.Insert(collection, ident_t {2}, MakeDoc({{"value", 2}}));
        CHECK_FALSE(db.WaitCommitChanges());
        CHECK(db.GetQueueState().PendingChanges == 1);
        db.ClearChanges();
    }};

    {
        auto db {ConnectToDataBase(&settings, "Memory", schemas, {})};
        check_refusal(db);
        CHECK_THROWS_WITH(db.RestorePendingChanges(), Catch::Matchers::ContainsSubstring("Recovery log has to be opened before its changes are restored"));
        CHECK_FALSE(db.InitializeOpLogs());
        db.StartCommitChanges();
        db.Insert(collection, ident_t {2}, MakeDoc({{"value", 2}}));
        CHECK(db.WaitCommitChanges());
    }

    // Changes that wait for the storage, that it has got already, and a cleanup that is not over
    vector<pair<string, string>> logs {{pending, ""}, {pending, pending}, {"", pending}};

    for (const auto& [pending_content, committed_content] : logs) {
        CAPTURE(pending_content, committed_content);
        WriteRecoveryLogs(recovery_logs, pending_content, committed_content);
        auto db {ConnectToDataBase(&settings, "Memory", schemas, {})};
        (void)db.InitializeOpLogs();
        check_refusal(db);

        db.RestorePendingChanges();
        db.StartCommitChanges();

        // The log belongs to the commits from now on
        CHECK_THROWS_WITH(db.InitializeOpLogs(), Catch::Matchers::ContainsSubstring("Recovery log has to be opened before commits start"));
        CHECK_THROWS_WITH(db.RestorePendingChanges(), Catch::Matchers::ContainsSubstring("Recovery log has to be restored before commits start"));
        db.Insert(collection, ident_t {2}, MakeDoc({{"value", 2}}));
        CHECK(db.WaitCommitChanges());
    }

    // The log of a storage that has failed since belongs to commits that go on
    TestDataBase db {settings};
    db.InitializeOpLogs();
    db.StartCommitChanges();
    db.SetBackendWriteFailure();
    db.Insert(collection, ident_t {2}, MakeDoc({{"value", 2}}));
    db.WaitUntilCommitOperationWrittenToOpLog();
    CHECK_NOTHROW(db.StartCommitChanges());

    db.SetBackendWriteFailure(false);
    CHECK(WaitUntil([&]() { return db.WaitCommitChanges(); }));
    CHECK(db.SnapshotRecord(collection, ident_t {2})["value"].AsInt64() == 2);
}

TEST_CASE("DataBaseWaitCommitChangesReturnsAfterSpillToOplog")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"stop-after-spill"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_collection")};

    {
        TestDataBase db {settings};
        db.InitializeOpLogs();
        db.SetBackendWriteFailure();
        db.StartCommitChanges();
        db.Insert(collection, ident_t {1001}, MakeDoc({{"value", 1}}));
        db.WaitUntilCommitOperationWrittenToOpLog();

        mutex fallback_locker {};
        std::condition_variable_any fallback_cv {};
        bool stop_completed {false};
        std::thread fallback_thread {[&] {
            unique_lock locker {fallback_locker};

            if (!fallback_cv.wait_for(locker, std::chrono::milliseconds {500}, [&] { return stop_completed; })) {
                db.SetBackendWriteFailure(false);
            }
        }};

        auto start {std::chrono::steady_clock::now()};
        db.WaitCommitChanges();
        auto elapsed {std::chrono::steady_clock::now() - start};

        {
            scoped_lock locker {fallback_locker};

            stop_completed = true;
        }

        fallback_cv.notify_one();
        fallback_thread.join();

        CHECK(elapsed < std::chrono::milliseconds {250});
    }

    auto pending_content {fs::read_file(recovery_logs.PendingPath())};
    REQUIRE(pending_content.has_value());
    CHECK(!pending_content->empty());
}

TEST_CASE("DataBaseWarnsAboutAQueueThatFallsBehind")
{
    string_view limit {GENERATE("size", "age")};
    CAPTURE(limit);
    GlobalSettings settings {false};
    *FixedSettingForOverride(settings.DataBase.QueueWarningSize) = limit == "size" ? 10 : 0;
    *FixedSettingForOverride(settings.DataBase.QueueWarningAge) = limit == "age" ? 5 : 0;
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t record_id {1001};
    LogCapture log {};
    TestDataBase db {settings};
    db.PrimeRecord(collection, record_id, MakeDoc({{"value", 1}}));

    // Until the commits start the queue waits on purpose
    for (int64_t i {0}; i < 20; i++) {
        db.Update(collection, record_id, "value", i);
    }

    coarse_sleep(std::chrono::milliseconds {20});
    CHECK(db.GetQueueState().PendingChanges == 20);
    CHECK_FALSE(db.GetQueueState().OldestChangeAge);
    CHECK(log.Count("Database falls behind the server") == 0);

    db.BlockRecordWrite(record_id);
    auto unblock {scope_exit([&]() noexcept { db.UnblockRecordWrite(); })};
    nanotime start_time {nanotime::now()};
    db.StartCommitChanges();
    db.WaitUntilBlockedWriteEntered();

    // The time before the start does not count
    auto queue_state {db.GetQueueState()};
    CHECK(queue_state.PendingChanges == 20);
    CHECK(queue_state.OldestChangeAge <= nanotime::now() - start_time);
    coarse_sleep(std::chrono::milliseconds {20});
    CHECK(db.GetQueueState().OldestChangeAge >= std::chrono::milliseconds {20});

    for (int64_t i {0}; i < 50; i++) {
        db.Update(collection, record_id, "value", i);
    }

    CHECK(log.Count("Database falls behind the server") == 1);
    CHECK(log.Count("Database has caught up with the server") == 0);

    db.UnblockRecordWrite();
    CHECK(db.WaitCommitChanges());
    CHECK(WaitUntil([&] { return log.Count("Database has caught up with the server") == 1; }));
    CHECK(log.Count("Database falls behind the server") == 1);
    CHECK(db.GetQueueState().PendingChanges == 0);
    CHECK_FALSE(db.GetQueueState().OldestChangeAge);
}

TEST_CASE("DataBaseStaysBehindWhileTheRecoveryLogHasChanges")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"behind-with-a-log"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    *FixedSettingForOverride(settings.DataBase.ReconnectRetryPeriod) = 1;
    *FixedSettingForOverride(settings.DataBase.QueueWarningSize) = 10;
    hstring collection {hashes.to_hashed_string("test_collection")};
    LogCapture log {};
    TestDataBase db {settings};
    db.InitializeOpLogs();
    db.SetBackendWriteFailure();

    for (int64_t i {1}; i <= 20; i++) {
        db.Insert(collection, ident_t {i}, MakeDoc({{"value", i}}));
    }

    db.StartCommitChanges();
    db.Insert(collection, ident_t {21}, MakeDoc({{"value", 21}}));
    CHECK(WaitUntil([&] { return db.GetQueueState().LoggedChanges == 21; }));
    CHECK(db.GetQueueState().PendingChanges == 0);
    CHECK(log.Count("Database has caught up with the server") == 0);

    db.SetBackendWriteFailure(false);
    CHECK(WaitUntil([&] { return db.WaitCommitChanges(); }));
    db.Insert(collection, ident_t {22}, MakeDoc({{"value", 22}}));
    CHECK(db.WaitCommitChanges());
    CHECK(log.Count("Database has caught up with the server") == log.Count("Database falls behind the server"));
    CHECK(db.GetQueueState().LoggedChanges == 0);
}

TEST_CASE("DataBasePanicsWhenTheOplogOutgrowsItsLimit")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"big-oplog"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    *FixedSettingForOverride(settings.DataBase.PanicOpLogSizeThreshold) = 2000;
    *FixedSettingForOverride(settings.DataBase.PanicShutdownTimeout) = std::numeric_limits<int32_t>::max();
    hstring collection {hashes.to_hashed_string("test_collection")};
    std::atomic_int32_t panics {};
    TestDataBase db {settings, DataBaseStringKeyEscaping::Raw, [&] { ++panics; }};
    db.InitializeOpLogs();
    db.SetBackendWriteFailure();
    db.StartCommitChanges();
    db.Insert(collection, ident_t {1}, MakeDoc({{"value", 1}}));
    db.WaitUntilCommitOperationWrittenToOpLog();
    CHECK(panics == 0);

    // The changes themselves are saved, so an operator loses nothing
    AnyData::Document big_doc {};
    big_doc.Assign("text", string(2000, 'x'));
    db.Insert(collection, ident_t {2}, big_doc);
    CHECK(WaitUntil([&] { return panics != 0; }));
    CHECK(panics == 1);
    CHECK_FALSE(db.WaitCommitChanges());
    CHECK(fs::read_file(recovery_logs.PendingPath()).value_or(string {}).find("insert test_collection 2 ") != string::npos);
}

TEST_CASE("DataBaseBackendFailureWakesCommitWaiters")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"failure-wakes-waiters"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t record_id {ident_t {1001}};

    {
        TestDataBase db {settings};
        db.InitializeOpLogs();
        db.PrimeRecord(collection, record_id, MakeDoc({{"value", 1}}));
        db.BlockRecordWrite(record_id);
        db.Update(collection, record_id, "value", numeric_cast<int64_t>(2));
        db.StartCommitChanges();
        db.WaitUntilBlockedWriteEntered();

        std::atomic_bool wait_finished {};
        std::atomic_bool snapshot_rejected {};

        thread waiter {run_thread("CommitWaiter", [&] {
            db.WaitCommitChanges();
            wait_finished = true;
        })};
        thread snapshot_waiter {run_thread("SnapshotWaiter", [&] {
            try {
                (void)db.CreateSnapshot();
            }
            catch (const DataBaseException&) {
                snapshot_rejected = true;
            }
        })};

        // Both threads have to fall asleep before the failure
        coarse_sleep(std::chrono::milliseconds {50});
        CHECK_FALSE(wait_finished.load());

        // The backend stays broken until they return, so it is not the recovery that wakes them
        db.SetBackendWriteFailure();
        db.UnblockRecordWrite();
        CHECK(WaitUntil([&] { return wait_finished.load() && snapshot_rejected.load(); }));

        db.SetBackendWriteFailure(false);
        waiter.join();
        snapshot_waiter.join();
        db.WaitUntilPendingChangesRestored();
        CHECK(db.SnapshotRecord(collection, record_id)["value"].AsInt64() == 2);
    }

    CheckRecoveryLogsCleared(recovery_logs);
}

TEST_CASE("DataBaseSupportsStringKeys")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_string_collection")};
    DataBaseKey record_id {string("steam:user-123")};

    db.StartCommitChanges();
    db.Insert(collection, record_id, MakeDoc({{"value", 1}}));
    db.WaitCommitChanges();

    auto doc {db.SnapshotRecord(collection, record_id)};
    REQUIRE(!doc.Empty());
    CHECK(doc["value"].AsInt64() == 1);

    db.Update(collection, record_id, "other", numeric_cast<int64_t>(7));
    db.WaitCommitChanges();

    doc = db.SnapshotRecord(collection, record_id);
    REQUIRE(!doc.Empty());
    CHECK(doc["other"].AsInt64() == 7);

    db.Delete(collection, record_id);
    db.WaitCommitChanges();

    CHECK(db.SnapshotRecord(collection, record_id).Empty());
}

TEST_CASE("DataBaseGetAllDocumentIdsAppliesPendingInsertsAndDeletes")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};

    // Nothing is committed yet: the listing must already show the insert and hide the delete
    db.PrimeRecord(collection, ident_t {1}, MakeDoc({{"value", 1}}));
    db.PrimeRecord(collection, ident_t {2}, MakeDoc({{"value", 2}}));
    db.Insert(collection, ident_t {3}, MakeDoc({{"value", 3}}));
    db.Delete(collection, ident_t {1});
    db.Insert(collection, ident_t {4}, MakeDoc({{"value", 4}}));
    db.Delete(collection, ident_t {4});

    auto pending_ids {db.GetAllDocumentIds(collection)};
    CHECK(pending_ids == vector<DataBaseKey> {DataBaseKey {ident_t {2}}, DataBaseKey {ident_t {3}}});

    db.StartCommitChanges();
    db.WaitCommitChanges();

    auto committed_ids {db.GetAllDocumentIds(collection)};
    std::ranges::sort(committed_ids, std::less<> {});
    CHECK(committed_ids == pending_ids);
}

TEST_CASE("DataBaseGetAllDocumentIdsRelistsKeysCommittedDuringListing")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_collection")};

    // The insert is committed and leaves the queue after the backend was listed but before the listing is checked
    db.Insert(collection, ident_t {5}, MakeDoc({{"value", 5}}));
    db.SetOnGetAllRecordIds([&db] {
        db.StartCommitChanges();
        db.WaitCommitChanges();
    });

    auto ids {db.GetAllDocumentIds(collection)};
    CHECK(ids == vector<DataBaseKey> {DataBaseKey {ident_t {5}}});
}

TEST_CASE("DataBaseReadsDoNotMissChangesMovedToOplog")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"reads-during-failure"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t deleted_id {ident_t {1001}};
    ident_t inserted_id {ident_t {1002}};

    TestDataBase db {settings};
    db.InitializeOpLogs();
    db.PrimeRecord(collection, deleted_id, MakeDoc({{"value", 1}}));
    db.SetBackendWriteFailure();

    // Both changes fail and leave the queue for the oplog while the backend is being read. The third one is written
    // only after the first two have left the queue
    auto move_changes_to_oplog {[&] {
        db.Delete(collection, deleted_id);
        db.Insert(collection, inserted_id, MakeDoc({{"value", 2}}));
        db.Insert(collection, ident_t {1003}, MakeDoc({{"value", 3}}));
        db.StartCommitChanges();
        db.WaitUntilCommitOperationWrittenToOpLog(3);
    }};

    SECTION("Document")
    {
        db.SetOnGetRecord(move_changes_to_oplog);
        CHECK_THROWS_AS(db.GetDocument(collection, deleted_id), DataBaseException);
    }

    SECTION("Listing")
    {
        db.SetOnGetAllRecordIds(move_changes_to_oplog);
        CHECK_THROWS_AS(db.GetAllDocumentIds(collection), DataBaseException);
        CHECK_THROWS_AS(db.GetAllDocumentIds(collection), DataBaseException);
    }

    db.SetBackendWriteFailure(false);
    db.WaitUntilPendingChangesRestored();
    CHECK(db.GetDocument(collection, deleted_id).Empty());
    CHECK(db.GetAllDocumentIds(collection).size() == 2);
}

#if FO_DATABASE_JSON
TEST_CASE("DataBaseJsonGetAllStringIdsDecodesStoredKeys")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"json-string-ids"};
    hstring collection {hashes.to_hashed_string("test_string_collection")};
    auto collection_schemas {DataBaseCollectionSchemas {{collection, DataBaseKeyType::String}}};
    string connection_info {strex("JSON {}", fs::path_to_string(*recovery_logs.Dir())).str()};
    DataBaseKey record_id {string("steam% user/Привет")};

    auto db {ConnectToDataBase(&settings, connection_info, collection_schemas, {})};

    db.Insert(collection, record_id, MakeDoc({{"value", 1}}));
    db.StartCommitChanges();
    db.WaitCommitChanges();

    auto all_ids {db.GetAllStringIds(collection)};
    REQUIRE(all_ids.size() == 1);
    CHECK(all_ids.front() == std::get<string>(record_id));
    CHECK(db.Valid(collection, record_id));
}
#endif

TEST_CASE("DataBaseTypedGetAllIdsRejectCollectionTypeMismatch")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    hstring int_collection {hashes.to_hashed_string("test_collection")};
    hstring string_collection {hashes.to_hashed_string("test_string_collection")};
    auto collection_schemas {DataBaseCollectionSchemas {
        {int_collection, DataBaseKeyType::IntId},
        {string_collection, DataBaseKeyType::String},
    }};

    auto db {ConnectToDataBase(&settings, "Memory", collection_schemas, {})};

    REQUIRE_THROWS_AS(db.GetAllIntIds(string_collection), DataBaseException);
    REQUIRE_THROWS_AS(db.GetAllStringIds(int_collection), DataBaseException);
}

TEST_CASE("DataBaseGetAllIdsRejectsBackendKeyTypeMismatch")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring int_collection {hashes.to_hashed_string("test_collection")};
    hstring string_collection {hashes.to_hashed_string("test_string_collection")};

    db.PrimeRecord(int_collection, DataBaseKey {string("wrong-type")}, MakeDoc({{"value", 1}}));
    db.PrimeRecord(string_collection, DataBaseKey {ident_t {1001}}, MakeDoc({{"value", 1}}));

    REQUIRE_THROWS_AS(db.GetAllIds(int_collection), DataBaseException);
    REQUIRE_THROWS_AS(db.GetAllIds(string_collection), DataBaseException);
}

TEST_CASE("DataBaseGetAllIdsRejectsInvalidUtf8BackendStringKey")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings, DataBaseStringKeyEscaping::Raw};
    hstring string_collection {hashes.to_hashed_string("test_string_collection")};
    string invalid_key {string(1, static_cast<char>(0xC3))};

    db.PrimeRecord(string_collection, DataBaseKey {invalid_key}, MakeDoc({{"value", 1}}));

    REQUIRE_THROWS_AS(db.GetAllIds(string_collection), DataBaseException);
}

#if FO_DATABASE_JSON
TEST_CASE("DataBaseJsonGetAllStringIdsRejectsInvalidEscapedKey")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"json-invalid-escaped-string-id"};
    hstring collection {hashes.to_hashed_string("test_string_collection")};
    auto collection_schemas {DataBaseCollectionSchemas {{collection, DataBaseKeyType::String}}};
    string storage_root {fs::path_to_string(*recovery_logs.Dir())};
    string collection_dir {strex("{}/{}", storage_root, collection).str()};
    string bad_doc_path {strex("{}/bad%zz.json", collection_dir).str()};
    string connection_info {strex("JSON {}", storage_root).str()};

    REQUIRE(fs::create_directories(collection_dir));
    REQUIRE(fs::write_file(bad_doc_path, "{\"value\":1}"));

    auto db {ConnectToDataBase(&settings, connection_info, collection_schemas, {})};

    REQUIRE_THROWS_AS(db.GetAllStringIds(collection), DataBaseException);
}
#endif

TEST_CASE("DataBaseRejectsInvalidUtf8StringKeys")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings};
    hstring collection {hashes.to_hashed_string("test_string_collection")};
    DataBaseKey invalid_record_id {string(1, static_cast<char>(0xC3))};

    REQUIRE_THROWS_AS(db.Insert(collection, invalid_record_id, MakeDoc({{"value", 1}})), DataBaseException);
}

TEST_CASE("DataBaseRelaxedStringKeysKeepRawBackendIds")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings, DataBaseStringKeyEscaping::Raw};
    hstring collection {hashes.to_hashed_string("test_string_collection")};
    DataBaseKey record_id {string("steam% user\n123")};

    db.StartCommitChanges();
    db.Insert(collection, record_id, MakeDoc({{"value", 1}}));
    db.WaitCommitChanges();

    auto stored_ids {db.GetAllRecordIds(collection)};
    REQUIRE(stored_ids.size() == 1);
    CHECK(stored_ids.front() == record_id);

    auto doc {db.GetDocument(collection, record_id)};
    REQUIRE(!doc.Empty());
    CHECK(doc["value"].AsInt64() == 1);
}

TEST_CASE("DataBaseFileStringKeysEncodeBackendIds")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings, DataBaseStringKeyEscaping::File};
    hstring collection {hashes.to_hashed_string("test_string_collection")};
    DataBaseKey record_id {string("steam user/123")};

    db.StartCommitChanges();
    db.Insert(collection, record_id, MakeDoc({{"value", 1}}));
    db.WaitCommitChanges();

    auto stored_ids {db.GetAllRecordIds(collection)};
    REQUIRE(stored_ids.size() == 1);
    REQUIRE(std::holds_alternative<string>(stored_ids.front()));
    CHECK(std::get<string>(stored_ids.front()) == "steam%20user%2f123");

    auto doc {db.GetDocument(collection, record_id)};
    REQUIRE(!doc.Empty());
    CHECK(doc["value"].AsInt64() == 1);
}

TEST_CASE("DataBaseHexStringKeysEncodeBackendIds")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    TestDataBase db {settings, DataBaseStringKeyEscaping::Hex};
    hstring collection {hashes.to_hashed_string("test_string_collection")};
    DataBaseKey record_id {string("steam:user-123")};

    db.StartCommitChanges();
    db.Insert(collection, record_id, MakeDoc({{"value", 1}}));
    db.WaitCommitChanges();

    auto stored_ids {db.GetAllRecordIds(collection)};
    REQUIRE(stored_ids.size() == 1);
    REQUIRE(std::holds_alternative<string>(stored_ids.front()));
    CHECK(std::get<string>(stored_ids.front()) == "s_737465616d3a757365722d313233");

    auto doc {db.GetDocument(collection, record_id)};
    REQUIRE(!doc.Empty());
    CHECK(doc["value"].AsInt64() == 1);
}

TEST_CASE("DataBaseReconnectRestoresPendingChangesFromOplog")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"reconnect-restore"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t record_id {ident_t {1001}};

    {
        TestDataBase db {settings};
        db.InitializeOpLogs();
        db.SetBackendWriteFailure();
        db.StartCommitChanges();
        db.Insert(collection, record_id, MakeDoc({{"value", 1}}));
        db.WaitUntilCommitOperationWrittenToOpLog();

        CHECK(db.SnapshotRecord(collection, record_id).Empty());

        db.SetBackendWriteFailure(false);
        db.WaitUntilPendingChangesRestored();
        db.WaitCommitChanges();

        auto doc {db.GetDocument(collection, record_id)};
        REQUIRE(!doc.Empty());
        CHECK(doc["value"].AsInt64() == 1);
    }

    CheckRecoveryLogsCleared(recovery_logs);
}

TEST_CASE("DataBaseRecoversFromAFailureAfterAnyWrite")
{
    constexpr int64_t CHANGES {14};
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    size_t recoveries {0};

    // Every history loses the answer to every one of its writes, and the replay of the rest loses one more
    for (uint32_t seed {1}; seed <= 10; seed++) {
        auto changes {MakeRandomChanges(seed, CHANGES)};
        auto expected {ApplyRandomChanges(changes)};

        for (size_t first_failure {0}; first_failure < changes.size(); first_failure++) {
            size_t second_failure {(first_failure + seed) % 6};
            CAPTURE(seed, first_failure, second_failure);

            ScopedRecoveryLogs recovery_logs {strex("cut-{}-{}", seed, first_failure)};
            std::atomic_bool panic {};
            GlobalSettings settings {false};
            ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
            *FixedSettingForOverride(settings.DataBase.PanicShutdownTimeout) = std::numeric_limits<int32_t>::max();
            *FixedSettingForOverride(settings.DataBase.ReconnectRetryPeriod) = 1;
            *FixedSettingForOverride(settings.DataBase.CommitBatchSize) = seed % 2 == 0 ? 256 : 5;

            {
                TestDataBase db {settings, DataBaseStringKeyEscaping::Raw, [&]() { panic = true; }};
                db.InitializeOpLogs();
                db.SetWriteFailuresAfter({first_failure, second_failure});

                for (const auto& change : changes) {
                    if (change.Type == DataBaseChangeType::Insert) {
                        db.Insert(collection, change.Id, change.Doc);
                    }
                    else if (change.Type == DataBaseChangeType::Update) {
                        db.UpdateFields(collection, change.Id, change.Doc);
                    }
                    else {
                        db.Delete(collection, change.Id);
                    }
                }

                db.StartCommitChanges();
                CHECK(WaitUntil([&]() { return panic || db.WaitCommitChanges(); }));
                CHECK_FALSE(panic);
                recoveries += 2 - db.GetFailuresLeft();

                for (int64_t id {1}; id <= 4; id++) {
                    auto it {expected.find(ident_t {id})};
                    CHECK(db.SnapshotRecord(collection, ident_t {id}) == (it != expected.end() ? it->second.Copy() : AnyData::Document {}));
                }
            }

            CHECK(fs::read_file(recovery_logs.PendingPath()).value_or(string {}).empty());
            CHECK(fs::read_file(recovery_logs.CommittedPath()).value_or(string {}).empty());
        }
    }

    // Only changes of missing records and a short rest of a history leave a run without its failures
    CHECK(recoveries > 200);
}

TEST_CASE("DataBaseBarrierTellsWhetherTheStorageHasTheChanges")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"barrier"};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t record_id {1001};
    TestDataBase db {settings};
    db.InitializeOpLogs();

    // Nothing is on its way, and then something is, but nobody writes it
    CHECK(db.WaitCommitChanges());
    db.Insert(collection, record_id, MakeDoc({{"value", 1}}));
    CHECK_FALSE(db.WaitCommitChanges());
    db.StartCommitChanges();
    CHECK(db.WaitCommitChanges());

    // The recovery log is not the storage
    db.SetBackendWriteFailure();
    db.Update(collection, record_id, "value", int64_t {2});
    CHECK_FALSE(db.WaitCommitChanges());
    db.WaitUntilCommitOperationWrittenToOpLog();
    CHECK_FALSE(db.WaitCommitChanges());

    db.SetBackendWriteFailure(false);
    db.WaitUntilPendingChangesRestored();
    CHECK(WaitUntil([&]() { return db.WaitCommitChanges(); }));
    CHECK(db.SnapshotRecord(collection, record_id)["value"].AsInt64() == 2);

    // Changes thrown away while somebody waits for them never reach the storage
    db.BlockRecordWrite(record_id);
    db.Update(collection, record_id, "value", int64_t {3});
    db.WaitUntilBlockedWriteEntered();
    db.Insert(collection, ident_t {1002}, MakeDoc({{"value", 4}}));
    std::atomic_bool confirmed {true};
    db.ExpectWaitingCall();
    BackgroundCall waiter {[&] { confirmed = db.WaitCommitChanges(); }};
    auto unblock {scope_exit([&]() noexcept { db.UnblockRecordWrite(); })};
    CHECK(db.WaitUntilCallWaits());
    CHECK_FALSE(waiter.IsFinished());
    db.ClearChanges();
    CHECK(WaitUntil([&]() { return waiter.IsFinished(); }));
    CHECK_FALSE(confirmed);
    db.UnblockRecordWrite();
    CHECK(waiter.Wait());
    CHECK(db.WaitCommitChanges());
    CHECK(db.SnapshotRecord(collection, record_id)["value"].AsInt64() == 3);
    CHECK(db.SnapshotRecord(collection, ident_t {1002}).Empty());
}

TEST_CASE("DataBaseReconnectRestoresComplexDocumentFromOplog")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"reconnect-restore-complex-doc"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t record_id {ident_t {1001}};

    {
        TestDataBase db {settings};
        db.InitializeOpLogs();
        db.SetBackendWriteFailure();
        db.StartCommitChanges();
        db.Insert(collection, record_id, MakeComplexDoc());
        db.WaitUntilCommitOperationWrittenToOpLog();

        CHECK(db.SnapshotRecord(collection, record_id).Empty());

        db.SetBackendWriteFailure(false);
        db.WaitUntilPendingChangesRestored();
        db.WaitCommitChanges();

        CheckComplexDoc(db.GetDocument(collection, record_id));
    }

    CheckRecoveryLogsCleared(recovery_logs);
}

TEST_CASE("DataBaseReconnectRestoresStringKeyChangesFromOplog")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"reconnect-restore-string-key"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_string_collection")};
    DataBaseKey record_id {string("steam:user-123")};

    {
        TestDataBase db {settings};
        db.InitializeOpLogs();
        db.SetBackendWriteFailure();
        db.StartCommitChanges();
        db.Insert(collection, record_id, MakeDoc({{"value", 1}}));
        db.WaitUntilCommitOperationWrittenToOpLog();

        CHECK(db.SnapshotRecord(collection, record_id).Empty());

        db.SetBackendWriteFailure(false);
        db.WaitUntilPendingChangesRestored();
        db.WaitCommitChanges();

        auto doc {db.GetDocument(collection, record_id)};
        REQUIRE(!doc.Empty());
        CHECK(doc["value"].AsInt64() == 1);
    }

    CheckRecoveryLogsCleared(recovery_logs);
}

TEST_CASE("DataBaseReconnectRestoresRelaxedStringKeysFromOplog")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"reconnect-restore-relaxed-string-key"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_string_collection")};
    DataBaseKey record_id {string("steam% user\n123")};

    {
        TestDataBase db {settings, DataBaseStringKeyEscaping::Raw};
        db.InitializeOpLogs();
        db.SetBackendWriteFailure();
        db.StartCommitChanges();
        db.Insert(collection, record_id, MakeDoc({{"value", 1}}));
        db.WaitUntilCommitOperationWrittenToOpLog();

        CHECK(db.SnapshotRecord(collection, record_id).Empty());

        db.SetBackendWriteFailure(false);
        db.WaitUntilPendingChangesRestored();
        db.WaitCommitChanges();

        auto stored_ids {db.GetAllRecordIds(collection)};
        REQUIRE(stored_ids.size() == 1);
        CHECK(stored_ids.front() == record_id);

        auto doc {db.GetDocument(collection, record_id)};
        REQUIRE(!doc.Empty());
        CHECK(doc["value"].AsInt64() == 1);
    }

    CheckRecoveryLogsCleared(recovery_logs);
}

TEST_CASE("DataBaseReconnectRestoresFileStringKeysFromOplog")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"reconnect-restore-file-string-key"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_string_collection")};
    DataBaseKey record_id {string("steam% user/123")};

    {
        TestDataBase db {settings, DataBaseStringKeyEscaping::File};
        db.InitializeOpLogs();
        db.SetBackendWriteFailure();
        db.StartCommitChanges();
        db.Insert(collection, record_id, MakeDoc({{"value", 1}}));
        db.WaitUntilCommitOperationWrittenToOpLog();

        CHECK(db.SnapshotRecord(collection, record_id).Empty());

        db.SetBackendWriteFailure(false);
        db.WaitUntilPendingChangesRestored();
        db.WaitCommitChanges();

        auto stored_ids {db.GetAllRecordIds(collection)};
        REQUIRE(stored_ids.size() == 1);
        REQUIRE(std::holds_alternative<string>(stored_ids.front()));
        CHECK(std::get<string>(stored_ids.front()) == "steam%25%20user%2f123");

        auto doc {db.GetDocument(collection, record_id)};
        REQUIRE(!doc.Empty());
        CHECK(doc["value"].AsInt64() == 1);
    }

    CheckRecoveryLogsCleared(recovery_logs);
}

TEST_CASE("DataBaseReconnectRestoresHexStringKeysFromOplog")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs recovery_logs {"reconnect-restore-hex-string-key"};
    ScopedCurrentPath current_path {*recovery_logs.Dir()};
    ConfigureRecoverySettings(settings, recovery_logs.PendingPath());
    hstring collection {hashes.to_hashed_string("test_string_collection")};
    DataBaseKey record_id {string("steam%:user-123")};

    {
        TestDataBase db {settings, DataBaseStringKeyEscaping::Hex};
        db.InitializeOpLogs();
        db.SetBackendWriteFailure();
        db.StartCommitChanges();
        db.Insert(collection, record_id, MakeDoc({{"value", 1}}));
        db.WaitUntilCommitOperationWrittenToOpLog();

        CHECK(db.SnapshotRecord(collection, record_id).Empty());

        db.SetBackendWriteFailure(false);
        db.WaitUntilPendingChangesRestored();
        db.WaitCommitChanges();

        auto stored_ids {db.GetAllRecordIds(collection)};
        REQUIRE(stored_ids.size() == 1);
        REQUIRE(std::holds_alternative<string>(stored_ids.front()));
        CHECK(std::get<string>(stored_ids.front()) == "s_737465616d253a757365722d313233");

        auto doc {db.GetDocument(collection, record_id)};
        REQUIRE(!doc.Empty());
        CHECK(doc["value"].AsInt64() == 1);
    }

    CheckRecoveryLogsCleared(recovery_logs);
}

TEST_CASE("DataBaseFailureBeforeTheStartIsNotAPanic")
{
    bool conditional_change_fails {GENERATE(false, true)};
    bool commits_start {GENERATE(false, true)};
    CAPTURE(conditional_change_fails, commits_start);
    GlobalSettings settings {false};
    DisableRecovery(settings);
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t failed_id {1001};
    ident_t queued_id {1002};
    std::atomic_int32_t panics {};

    {
        TestDataBase db {settings, DataBaseStringKeyEscaping::Raw, [&panics] { ++panics; }};
        db.Insert(collection, queued_id, MakeDoc({{"value", 1}}));

        if (conditional_change_fails) {
            db.SetBackendWriteFailure();
            CHECK_THROWS_AS(db.TryInsert(collection, failed_id, MakeDoc({{"value", 1}})), DataBaseException);
            db.SetBackendWriteFailure(false);
        }
        else {
            db.SetOnGetRecord([] { throw DataBaseException("Test read failure"); });
            CHECK_THROWS_AS(db.GetDocument(collection, failed_id), DataBaseException);
        }

        // Whoever has met the failure decides what comes next, and another queued change does not decide for them
        db.Update(collection, queued_id, "value", int64_t {2});
        coarse_sleep(std::chrono::milliseconds {50});
        CHECK_FALSE(db.InValidState());
        CHECK(db.GetReconnectsCount() == 0);

        if (commits_start) {
            db.StartCommitChanges();
            CHECK(WaitUntil([&db] { return db.WaitCommitChanges(); }));
            CHECK(db.GetReconnectsCount() == 1);
            CHECK(db.SnapshotRecord(collection, queued_id)["value"].AsInt64() == 2);
            CHECK(db.TryInsert(collection, failed_id, MakeDoc({{"value", 1}})));
        }
    }

    CHECK(panics == 0);
}

TEST_CASE("DataBaseStopsWithAChangeLeftByAPanic")
{
    GlobalSettings settings {false};
    DisableRecovery(settings);
    hash_storage hashes {};
    std::atomic_int32_t panics {};

    {
        TestDataBase db {settings, DataBaseStringKeyEscaping::Raw, [&panics] { panics++; }};
        db.SetBackendWriteFailure();
        db.Insert(hashes.to_hashed_string("test_collection"), ident_t {1001}, MakeDoc({{"value", 1}}));
        db.StartCommitChanges();
        REQUIRE(WaitUntil([&panics] { return panics.load() != 0; }));
        CHECK_FALSE(db.InValidState());
    }

    // The database has stopped although the change could not be saved
    CHECK(panics.load() == 1);
}

TEST_CASE("DataBaseIdleCommitThreadRecoversFromAReadFailure")
{
    GlobalSettings settings {false};
    DisableRecovery(settings);
    *FixedSettingForOverride(settings.DataBase.ReconnectRetryPeriod) = std::numeric_limits<int32_t>::max();
    hash_storage hashes {};
    std::atomic_bool panicked {};
    TestDataBase db {settings, DataBaseStringKeyEscaping::Raw, [&panicked] { panicked = true; }};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t record_id {ident_t {1001}};
    db.PrimeRecord(collection, record_id, MakeDoc({{"value", 1}}));
    db.StartCommitChanges();

    // Nothing is queued, so only the failure itself can wake the sleeping committer
    coarse_sleep(std::chrono::milliseconds {20});
    db.SetOnGetRecord([] { throw DataBaseException("Test read failure"); });
    REQUIRE_THROWS_AS(db.GetDocument(collection, record_id), DataBaseException);
    REQUIRE(WaitUntil([&db] { return db.InValidState(); }));

    // The next reconnect is far away, but a change without the oplog is written all the same
    db.SetOnGetRecord([] { throw DataBaseException("Test read failure"); });
    REQUIRE_THROWS_AS(db.GetDocument(collection, record_id), DataBaseException);
    db.Update(collection, record_id, "value", numeric_cast<int64_t>(2));
    CHECK(WaitUntil([&] { return db.SnapshotRecord(collection, record_id)["value"].AsInt64() == 2; }));
    CHECK_FALSE(panicked.load());
}

TEST_CASE("DataBaseReadFailureDuringASuccessfulWriteIsNotAPanic")
{
    GlobalSettings settings {false};
    DisableRecovery(settings);
    hash_storage hashes {};
    std::atomic_bool panicked {};
    TestDataBase db {settings, DataBaseStringKeyEscaping::Raw, [&panicked] { panicked = true; }};
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t written_id {ident_t {1001}};
    db.PrimeRecord(collection, written_id, MakeDoc({{"value", 1}}));
    db.BlockRecordWrite(written_id);
    db.Update(collection, written_id, "value", numeric_cast<int64_t>(2));
    db.StartCommitChanges();
    db.WaitUntilBlockedWriteEntered();

    db.SetOnGetRecord([] { throw DataBaseException("Test read failure"); });
    REQUIRE_THROWS_AS(db.GetDocument(collection, ident_t {1002}), DataBaseException);
    db.UnblockRecordWrite();

    CHECK(WaitUntil([&db] { return db.InValidState(); }));
    CHECK_FALSE(panicked.load());
    CHECK(db.SnapshotRecord(collection, written_id)["value"].AsInt64() == 2);
}

#if FO_DATABASE_JSON
TEST_CASE("JsonDataBaseStorageFollowsTheWritableRoot")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs writable_root_scope {"json-writable-root"};
    string writable_root {fs::path_to_string(*writable_root_scope.Dir())};
    hstring collection {hashes.to_hashed_string("test_collection")};
    auto collection_schemas {DataBaseCollectionSchemas {{collection, DataBaseKeyType::IntId}}};
    ident_t record_id {ident_t {2001}};

    // A relative storage directory is where a server writes its world, so it belongs under the root the
    // process was told it may write to rather than wherever it happens to have been started
    settings.ApplyWritableRoot(writable_root);

    auto db {ConnectToDataBase(&settings, "JSON WorldData", collection_schemas, {})};

    db.Insert(collection, record_id, MakeDoc({{"value", 1}}));
    db.StartCommitChanges();
    db.WaitCommitChanges();

    CHECK(fs::exists(fs::path_to_string(*writable_root_scope.Dir() / "WorldData" / "test_collection" / "2001.json")));
    CHECK_FALSE(fs::exists("WorldData"));
}

TEST_CASE("JsonDataBaseWaitsForADiskThatTakesNoFiles")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs storage_scope {"json-read-only"};
    ConfigureRecoverySettings(settings, storage_scope.PendingPath());
    *FixedSettingForOverride(settings.DataBase.ReconnectRetryPeriod) = 1;
    *FixedSettingForOverride(settings.DataBase.PanicShutdownTimeout) = std::numeric_limits<int32_t>::max();
    hstring collection {hashes.to_hashed_string("test_collection")};
    ident_t record_id {1001};
    auto storage_dir {*storage_scope.Dir() / "storage"};
    std::atomic_int32_t panics {};
    auto db {ConnectToDataBase(&settings, strex("JSON {}", fs::path_to_string(storage_dir)).str(), {{collection, DataBaseKeyType::IntId}}, [&panics] { ++panics; })};
    (void)db.InitializeOpLogs();
    db.RestorePendingChanges();
    db.StartCommitChanges();

    auto set_permissions {[&](std::filesystem::perms permissions) {
        std::filesystem::permissions(storage_dir / "test_collection", permissions);
        std::filesystem::permissions(storage_dir, permissions);
    }};

    set_permissions(std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec);
    auto return_permissions {scope_exit([&]() noexcept { safe_call([&]() { set_permissions(std::filesystem::perms::owner_all); }); })};

    if (fs::write_file(fs::path_to_string(storage_dir / "File.txt"), "text")) {
        SKIP("The account of the test may write to any directory");
    }

    // The recovery log has a place of its own, so the change is safe, and a disk needs its time to get free
    db.Insert(collection, record_id, MakeDoc({{"value", 1}}));
    CHECK_FALSE(db.WaitCommitChanges());
    CHECK(WaitUntil([&] { return db.GetQueueState().LoggedChanges == 1; }));
    coarse_sleep(std::chrono::milliseconds {200});
    CHECK_FALSE(db.InValidState());
    CHECK(panics == 0);

    set_permissions(std::filesystem::perms::owner_all);
    CHECK(WaitUntil([&] { return db.WaitCommitChanges(); }));
    CHECK(db.Get(collection, record_id)["value"].AsInt64() == 1);
}

TEST_CASE("JsonDataBaseWaitsForAnUnreachableDirectory")
{
    bool moved {GENERATE(true, false)};
    CAPTURE(moved);
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs storage_scope {"json-unreachable"};
    ConfigureRecoverySettings(settings, storage_scope.PendingPath());
    *FixedSettingForOverride(settings.DataBase.PanicShutdownTimeout) = std::numeric_limits<int32_t>::max();
    hstring collection {hashes.to_hashed_string("test_collection")};
    auto collection_dir {*storage_scope.Dir() / "storage" / "test_collection"};
    auto other_dir {*storage_scope.Dir() / "moved"};
    ident_t updated_id {1001};
    ident_t deleted_id {1002};
    auto db {ConnectToDataBase(&settings, strex("JSON {}", fs::path_to_string(*storage_scope.Dir() / "storage")).str(), {{collection, DataBaseKeyType::IntId}}, {})};
    (void)db.InitializeOpLogs();
    db.RestorePendingChanges();
    db.Insert(collection, updated_id, MakeDoc({{"value", 1}}));
    db.Insert(collection, deleted_id, MakeDoc({{"value", 2}}));
    db.StartCommitChanges();
    REQUIRE(db.WaitCommitChanges());

    auto return_directory {[&]() {
        std::error_code ec {};

        if (moved) {
            std::filesystem::remove_all(collection_dir, ec);
            std::filesystem::rename(other_dir, collection_dir, ec);
        }
        else {
            std::filesystem::permissions(collection_dir, std::filesystem::perms::owner_all, ec);
        }

        return !ec;
    }};

    {
        auto return_guard {scope_fail([&]() noexcept { safe_call([&]() { (void)return_directory(); }); })};

        if (moved) {
            std::filesystem::rename(collection_dir, other_dir);
        }
        else {
            std::filesystem::permissions(collection_dir, std::filesystem::perms::none);
            std::error_code ec {};

            if (std::filesystem::exists(collection_dir / "1001.json", ec)) {
                SKIP("The account of the test may look into any directory");
            }
        }

        // Nobody knows whether the records exist, so their changes may not be dropped as those of missing records
        CHECK_THROWS_AS(db.Get(collection, updated_id), DataBaseException);
        db.Update(collection, updated_id, "value", int64_t {3});
        db.Delete(collection, deleted_id);
        CHECK_FALSE(db.WaitCommitChanges());
    }

    REQUIRE(return_directory());
    CHECK(WaitUntil([&] { return db.WaitCommitChanges(); }));
    CHECK(db.Get(collection, updated_id)["value"].AsInt64() == 3);
    CHECK_FALSE(db.Valid(collection, deleted_id));
}
#endif

#if FO_DATABASE_JSON
TEST_CASE("JsonDataBaseAcceptsStoragePathWithSpaces")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs storage_dir_scope {"json path with spaces"};
    string storage_dir {fs::path_to_string(*storage_dir_scope.Dir() / "player session")};
    hstring collection {hashes.to_hashed_string("test_collection")};
    hstring string_collection {hashes.to_hashed_string("test_strings")};
    auto collection_schemas {DataBaseCollectionSchemas {{collection, DataBaseKeyType::IntId}, {string_collection, DataBaseKeyType::String}}};
    string connection_info {strex("  JSON  {}  ", storage_dir).str()};
    ident_t record_id {ident_t {1001}};

    {
        auto db {ConnectToDataBase(&settings, connection_info, collection_schemas, {})};
        CHECK(db.TryInsert(collection, record_id, MakeDoc({{"value", 42}})));
        CHECK_FALSE(db.TryInsert(collection, record_id, MakeDoc({{"value", 99}})));
        CHECK(db.CompareExchange(collection, record_id, "value", AnyData::Value {int64_t {42}}, AnyData::Value {int64_t {43}}));
        CHECK_FALSE(db.CompareExchange(collection, record_id, "value", AnyData::Value {int64_t {42}}, AnyData::Value {int64_t {99}}));
        CHECK(db.TryInsert(string_collection, string {"key with spaces"}, MakeDoc({{"value", 5}})));
        CHECK(db.CompareExchange(string_collection, string {"key with spaces"}, "value", AnyData::Value {int64_t {5}}, AnyData::Value {int64_t {6}}));
        CHECK(db.Get(collection, record_id)["value"].AsInt64() == 43);
        db.StartCommitChanges();
        db.WaitCommitChanges();
        CHECK(db.Valid(collection, record_id));
    }

    auto reopened {ConnectToDataBase(&settings, connection_info, collection_schemas, {})};
    REQUIRE(reopened.Valid(collection, record_id));
    CHECK(reopened.Get(collection, record_id)["value"].AsInt64() == 43);
    CHECK(reopened.Get(string_collection, string {"key with spaces"})["value"].AsInt64() == 6);
}

TEST_CASE("JsonDataBaseRoundTripsDocumentsAndIds")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs storage_dir_scope {"json-roundtrip"};
    string storage_dir {fs::path_to_string(*storage_dir_scope.Dir() / "storage")};
    hstring collection {hashes.to_hashed_string("test_collection")};
    auto collection_schemas {DataBaseCollectionSchemas {{collection, DataBaseKeyType::IntId}}};
    ident_t first_id {ident_t {1001}};
    ident_t second_id {ident_t {1002}};
    ident_t complex_id {ident_t {1003}};
    *FixedSettingForOverride(settings.DataBase.JsonIndent) = 2;
    auto db {ConnectToDataBase(&settings, strex("JSON {}", storage_dir).str(), collection_schemas, {})};

    db.Insert(collection, first_id, MakeDoc({{"value", 1}, {"other", 7}}));
    db.Insert(collection, second_id, MakeDoc({{"value", 2}}));
    db.Insert(collection, complex_id, MakeComplexDoc());
    db.StartCommitChanges();
    db.WaitCommitChanges();

    auto ids {db.GetAllIntIds(collection)};
    std::sort(ids.begin(), ids.end());

    REQUIRE(ids.size() == 3);
    CHECK(ids[0] == first_id);
    CHECK(ids[1] == second_id);
    CHECK(ids[2] == complex_id);

    auto first_doc {db.Get(collection, first_id)};
    REQUIRE(!first_doc.Empty());
    CHECK(first_doc["value"].AsInt64() == 1);
    CHECK(first_doc["other"].AsInt64() == 7);
    CheckComplexDoc(db.Get(collection, complex_id));

    auto json_content {fs::read_file(fs::path_to_string(*storage_dir_scope.Dir() / "storage" / "test_collection" / "1001.json"))};
    REQUIRE(json_content.has_value());
    CHECK(json_content->find("\n  \"value\"") != string::npos);

    db.Update(collection, first_id, "value", numeric_cast<int64_t>(3));
    db.UpdateFields(collection, first_id, MakeDoc({{"level", 4}, {"marker", 5}}));
    db.Delete(collection, second_id);
    db.WaitCommitChanges();

    auto updated_doc {db.Get(collection, first_id)};
    REQUIRE(!updated_doc.Empty());
    CHECK(updated_doc["value"].AsInt64() == 3);
    CHECK(updated_doc["other"].AsInt64() == 7);
    CHECK(updated_doc["level"].AsInt64() == 4);
    CHECK(updated_doc["marker"].AsInt64() == 5);
    CHECK_FALSE(db.Valid(collection, second_id));

    ids = db.GetAllIntIds(collection);
    REQUIRE(ids.size() == 2);
    CHECK(std::ranges::find(ids, first_id) != ids.end());
    CHECK(std::ranges::find(ids, complex_id) != ids.end());
    CHECK_FALSE(fs::exists(fs::path_to_string(*storage_dir_scope.Dir() / "storage" / "test_collection" / "1002.json")));
}
#endif

#if FO_DATABASE_JSON
TEST_CASE("JsonDataBaseRejectsBrokenStorageFiles")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs storage_dir_scope {"json-errors"};
    auto storage_dir {*storage_dir_scope.Dir() / "storage"};
    auto collection_dir {storage_dir / "test_collection"};
    hstring collection {hashes.to_hashed_string("test_collection")};
    auto collection_schemas {DataBaseCollectionSchemas {{collection, DataBaseKeyType::IntId}}};
    std::filesystem::create_directories(collection_dir);

    auto db {ConnectToDataBase(&settings, strex("JSON {}", fs::path_to_string(storage_dir)).str(), collection_schemas, {})};

    REQUIRE(fs::write_file(fs::path_to_string(collection_dir / "0.json"), "{}"));
    REQUIRE_THROWS_AS(db.GetAllIds(collection), DataBaseException);

    REQUIRE(std::filesystem::remove(collection_dir / "0.json"));
    REQUIRE(std::filesystem::remove(collection_dir));
    REQUIRE_THROWS_AS(db.GetAllIds(collection), DataBaseException);

    REQUIRE(std::filesystem::create_directory(collection_dir));
    REQUIRE(fs::write_file(fs::path_to_string(collection_dir / "1001.json"), "{"));
    REQUIRE_THROWS_AS(db.Get(collection, ident_t {1001}), DataBaseException);
}
#endif

TEST_CASE("MemoryDataBaseRoundTripsDocumentsAndIds")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    auto collection_schemas {DataBaseCollectionSchemas {{collection, DataBaseKeyType::IntId}}};
    ident_t first_id {ident_t {1001}};
    ident_t second_id {ident_t {1002}};
    auto db {ConnectToDataBase(&settings, "Memory", collection_schemas, {})};

    CHECK(db.InValidState());
    CHECK(db.GetAllIntIds(collection).empty());
    CHECK_FALSE(db.Valid(collection, first_id));
    CHECK(db.Get(collection, first_id).Empty());

    db.StartCommitChanges();
    db.Insert(collection, first_id, MakeDoc({{"value", 1}, {"other", 7}}));
    db.Insert(collection, second_id, MakeDoc({{"value", 2}}));
    db.WaitCommitChanges();

    auto ids {db.GetAllIntIds(collection)};
    std::sort(ids.begin(), ids.end());

    REQUIRE(ids.size() == 2);
    CHECK(ids[0] == first_id);
    CHECK(ids[1] == second_id);

    auto doc {db.Get(collection, first_id)};
    REQUIRE(!doc.Empty());
    CHECK(doc["value"].AsInt64() == 1);
    CHECK(doc["other"].AsInt64() == 7);

    db.Update(collection, first_id, "value", numeric_cast<int64_t>(3));
    db.UpdateFields(collection, first_id, MakeDoc({{"level", 4}, {"marker", 5}}));
    db.Delete(collection, second_id);
    db.WaitCommitChanges();

    doc = db.Get(collection, first_id);
    REQUIRE(!doc.Empty());
    CHECK(doc["value"].AsInt64() == 3);
    CHECK(doc["other"].AsInt64() == 7);
    CHECK(doc["level"].AsInt64() == 4);
    CHECK(doc["marker"].AsInt64() == 5);
    CHECK_FALSE(db.Valid(collection, second_id));
    CHECK(db.Get(collection, second_id).Empty());

    ids = db.GetAllIntIds(collection);
    REQUIRE(ids.size() == 1);
    CHECK(ids.front() == first_id);
}

TEST_CASE("MemoryDataBaseBatchReadMatchesSingleReads")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    hstring int_collection {hashes.to_hashed_string("test_collection")};
    hstring string_collection {hashes.to_hashed_string("test_string_collection")};
    auto collection_schemas {DataBaseCollectionSchemas {{int_collection, DataBaseKeyType::IntId}, {string_collection, DataBaseKeyType::String}}};
    auto db {ConnectToDataBase(&settings, "Memory", collection_schemas, {})};

    db.StartCommitChanges();
    CheckBatchReadMatchesSingleReads(db, int_collection, string_collection, 1100);
}

TEST_CASE("MemoryDataBaseWriteHookDecidesTheFateOfEveryChange")
{
    struct FateOutcome
    {
        string Name {};
        WriteFate Fate {};
        bool Arrives {}; // The storage gets the change
        bool Answered {}; // The writer believes that it has
    };
    struct ChangeKind
    {
        string Name {};
        bool Queued {};
        int64_t Mark {};
        function<bool(DataBase&)> Make {}; // Returns whether the writer believes that the storage has the change
        function<bool(const DataBase&)> IsStored {};
    };

    vector<FateOutcome> outcomes {
        {.Name = "apply", .Fate = WriteFate::Apply, .Arrives = true, .Answered = true},
        {.Name = "fail", .Fate = WriteFate::Fail},
        {.Name = "lose answer", .Fate = WriteFate::LoseAnswer, .Arrives = true},
        {.Name = "vanish", .Fate = WriteFate::Vanish, .Answered = true},
    };

    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    DataBaseCollectionSchemas schemas {{collection, DataBaseKeyType::IntId}};
    ident_t id {1001};
    ident_t new_id {1002};
    ident_t last_id {1003};

    auto insert {[&](DataBase& db) {
        db.Insert(collection, new_id, MakeDoc({{"value", 2}}));
        return db.WaitCommitChanges();
    }};
    auto update {[&](DataBase& db) {
        db.UpdateFields(collection, id, MakeDoc({{"value", 2}}));
        return db.WaitCommitChanges();
    }};
    auto remove {[&](DataBase& db) {
        db.Delete(collection, id);
        return db.WaitCommitChanges();
    }};
    auto try_insert {[&](DataBase& db) { return db.TryInsert(collection, new_id, MakeDoc({{"value", 2}})); }};
    auto try_update {[&](DataBase& db) { return db.TryUpdate(collection, id, MakeDoc({{"value", 1}}), MakeDoc({{"value", 2}})); }};
    auto try_delete {[&](DataBase& db) { return db.TryDelete(collection, id, MakeDoc({{"value", 1}})); }};
    auto mark {[&](DataBase& db) {
        db.MarkRecords(collection, {id}, 5);
        return true;
    }};
    auto is_inserted {[&](const DataBase& db) { return db.Valid(collection, new_id); }};
    auto is_updated {[&](const DataBase& db) { return db.Get(collection, id)["value"].AsInt64() == 2; }};
    auto is_deleted {[&](const DataBase& db) { return !db.Valid(collection, id); }};
    auto is_marked {[&](const DataBase& db) { return db.GetRecordMark(collection, id) == 5; }};

    vector<ChangeKind> kinds {};
    kinds.emplace_back(ChangeKind {.Name = "insert", .Queued = true, .Make = insert, .IsStored = is_inserted});
    kinds.emplace_back(ChangeKind {.Name = "update", .Queued = true, .Make = update, .IsStored = is_updated});
    kinds.emplace_back(ChangeKind {.Name = "delete", .Queued = true, .Make = remove, .IsStored = is_deleted});
    kinds.emplace_back(ChangeKind {.Name = "conditional insert", .Make = try_insert, .IsStored = is_inserted});
    kinds.emplace_back(ChangeKind {.Name = "conditional update", .Make = try_update, .IsStored = is_updated});
    kinds.emplace_back(ChangeKind {.Name = "conditional delete", .Make = try_delete, .IsStored = is_deleted});
    kinds.emplace_back(ChangeKind {.Name = "mark", .Mark = 5, .Make = mark, .IsStored = is_marked});

    auto check_change {[&](const ChangeKind& kind, const FateOutcome& outcome, bool log_enabled) {
        CAPTURE(kind.Name, outcome.Name, log_enabled);
        ScopedRecoveryLogs recovery_logs {"write-fate"};
        GlobalSettings settings {false};
        GlobalSettings observer_settings {false};
        ConfigureHookedWriter(settings, recovery_logs, log_enabled);
        string storage_name {MakeMemoryStorageName("write_fate")};
        string connection {strex("Memory {}", storage_name).str()};
        std::atomic_size_t asked_changes {};
        std::atomic_bool storage_is_back {};
        std::atomic_int32_t panics {};
        auto observer {ConnectToDataBase(&observer_settings, connection, schemas, {})};
        auto db {ConnectToDataBase(&settings, connection, schemas, [&panics] { ++panics; })};
        REQUIRE(observer.TryInsert(collection, id, MakeDoc({{"value", 1}})));
        (void)db.InitializeOpLogs();
        db.RestorePendingChanges();
        db.StartCommitChanges();

        ptr<const DataBaseSettings> hooked_writer {&settings};
        DataBaseMemory::SetWriteHook(storage_name, [&, hooked_writer](ptr<const DataBaseSettings> writer, const_span<DataBaseWrite> writes) -> WriteFate {
            if (writer != hooked_writer) {
                return WriteFate::Apply;
            }
            if (writes.empty()) {
                return storage_is_back ? WriteFate::Apply : WriteFate::Fail;
            }

            return ++asked_changes == 1 ? outcome.Fate : WriteFate::Apply;
        });

        bool believed {false};
        bool unknown {false};

        try {
            believed = kind.Make(db);
        }
        catch (const DataBaseException&) {
            unknown = true;
        }

        CHECK(believed == outcome.Answered);
        CHECK(unknown == (!outcome.Answered && !kind.Queued));
        CHECK(kind.IsStored(observer) == outcome.Arrives);
        CHECK(db.InValidState() == outcome.Answered);
        CHECK(db.GetKnownMark(collection, id) == (outcome.Answered ? kind.Mark : 0));

        if (outcome.Answered) {
            CHECK(kind.IsStored(db) == outcome.Arrives);
        }
        else {
            CHECK_THROWS_AS(kind.IsStored(db), DataBaseException);

            if (kind.Queued && !log_enabled) {
                // Nothing can keep the change for a retry
                REQUIRE(WaitUntil([&]() { return panics == 1; }));
                CHECK(db.GetQueueState().PendingChanges == 1);
                CHECK(asked_changes.load() == 1);
                return;
            }

            size_t logged_changes {kind.Queued ? size_t {1} : size_t {0}};
            REQUIRE(WaitUntil([&]() { return db.GetQueueState().LoggedChanges == logged_changes && db.GetQueueState().PendingChanges == 0; }));
            CHECK(asked_changes.load() == 1);

            storage_is_back = true;
            REQUIRE(WaitUntil([&]() { return db.InValidState(); }));

            // The log brings what has not arrived, while the caller of a conditional change has to look for itself
            bool repeated {kind.Queued && !outcome.Arrives};
            CHECK(kind.IsStored(db) == (outcome.Arrives || repeated));
            CHECK(asked_changes.load() == (repeated ? size_t {2} : size_t {1}));
        }

        CHECK(db.GetQueueState().LoggedChanges == 0);
        db.Insert(collection, last_id, MakeDoc({{"value", 3}}));
        CHECK(db.WaitCommitChanges());
        CHECK(observer.Valid(collection, last_id));
        CHECK(panics.load() == 0);
    }};

    for (const auto& kind : kinds) {
        for (const auto& outcome : outcomes) {
            check_change(kind, outcome, false);
            check_change(kind, outcome, true);
        }
    }
}

TEST_CASE("MemoryDataBaseWithoutAnAnswerKeepsTheBatchInTheLog")
{
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    DataBaseCollectionSchemas schemas {{collection, DataBaseKeyType::IntId}};

    for (auto fate : {WriteFate::Fail, WriteFate::LoseAnswer}) {
        bool arrives {fate == WriteFate::LoseAnswer};
        CAPTURE(arrives);
        ScopedRecoveryLogs recovery_logs {"lost-batch"};
        GlobalSettings settings {false};
        GlobalSettings observer_settings {false};
        ConfigureHookedWriter(settings, recovery_logs, true);
        *FixedSettingForOverride(settings.DataBase.CommitBatchSize) = 16;
        string storage_name {MakeMemoryStorageName("lost_batch")};
        string connection {strex("Memory {}", storage_name).str()};
        std::atomic_size_t asked_changes {};
        auto observer {ConnectToDataBase(&observer_settings, connection, schemas, {})};
        REQUIRE(observer.TryInsert(collection, ident_t {1}, MakeDoc({{"value", 1}})));

        // The process ends while the storage is still away
        {
            auto db {ConnectToDataBase(&settings, connection, schemas, {})};
            CHECK_FALSE(db.InitializeOpLogs());
            db.RestorePendingChanges();
            DataBaseMemory::SetWriteHook(storage_name, [&, fate](ptr<const DataBaseSettings>, const_span<DataBaseWrite> writes) -> WriteFate {
                asked_changes += writes.size();
                return fate;
            });

            db.Update(collection, ident_t {1}, "value", numeric_cast<int64_t>(2));
            db.Insert(collection, ident_t {2}, MakeDoc({{"value", 3}}));
            db.Delete(collection, ident_t {1});
            db.StartCommitChanges();
            CHECK_FALSE(db.WaitCommitChanges());
            REQUIRE(WaitUntil([&]() { return db.GetQueueState().LoggedChanges == 3 && db.GetQueueState().PendingChanges == 0; }));
        }

        CHECK(asked_changes.load() == 3);
        CHECK(observer.Valid(collection, ident_t {1}) == !arrives);
        CHECK(observer.Valid(collection, ident_t {2}) == arrives);

        // The next one writes only what the storage does not have
        DataBaseMemory::SetWriteHook(storage_name, [&](ptr<const DataBaseSettings>, const_span<DataBaseWrite> writes) -> WriteFate {
            asked_changes += writes.size();
            return WriteFate::Apply;
        });

        auto db {ConnectToDataBase(&settings, connection, schemas, {})};
        CHECK(db.InitializeOpLogs());
        db.RestorePendingChanges();
        CHECK(asked_changes.load() == (arrives ? size_t {3} : size_t {6}));
        CHECK(observer.GetAllIntIds(collection) == vector<ident_t> {ident_t {2}});
        CHECK(observer.Get(collection, ident_t {2})["value"].AsInt64() == 3);
    }
}

TEST_CASE("MemoryDataBaseWriteHookDecidesWhenTheStorageIsBack")
{
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    DataBaseCollectionSchemas schemas {{collection, DataBaseKeyType::IntId}};
    ident_t id {1001};

    for (auto good_fate : {WriteFate::Apply, WriteFate::Vanish}) {
        CAPTURE(good_fate == WriteFate::Apply);
        ScopedRecoveryLogs recovery_logs {"reconnection"};
        GlobalSettings settings {false};
        GlobalSettings observer_settings {false};
        ConfigureHookedWriter(settings, recovery_logs, true);
        string storage_name {MakeMemoryStorageName("reconnection")};
        string connection {strex("Memory {}", storage_name).str()};
        std::atomic<WriteFate> reconnection_fate {WriteFate::Fail};
        std::atomic_size_t reconnections {};
        std::atomic_size_t asked_changes {};
        std::atomic_int32_t panics {};
        auto observer {ConnectToDataBase(&observer_settings, connection, schemas, {})};
        DataBaseMemory::SetWriteHook(storage_name, [&](ptr<const DataBaseSettings>, const_span<DataBaseWrite> writes) -> WriteFate {
            if (writes.empty()) {
                ++reconnections;
                return reconnection_fate;
            }

            return ++asked_changes == 1 ? WriteFate::Fail : WriteFate::Apply;
        });

        {
            auto db {ConnectToDataBase(&settings, connection, schemas, [&panics] { ++panics; })};
            CHECK_FALSE(db.InitializeOpLogs());
            db.RestorePendingChanges();
            CHECK(reconnections.load() == 0);

            db.StartCommitChanges();
            db.Insert(collection, id, MakeDoc({{"value", 1}}));
            CHECK_FALSE(db.WaitCommitChanges());

            for (auto bad_fate : {WriteFate::Fail, WriteFate::LoseAnswer}) {
                reconnection_fate = bad_fate;
                size_t made_reconnections {reconnections};
                REQUIRE(WaitUntil([&]() { return reconnections >= made_reconnections + 3; }));
                CHECK_FALSE(db.InValidState());
                CHECK(db.GetQueueState().LoggedChanges == 1);
            }

            CHECK(asked_changes.load() == 1);
            CHECK_FALSE(observer.Valid(collection, id));

            reconnection_fate = good_fate;
            REQUIRE(WaitUntil([&]() { return db.InValidState(); }));
            CHECK(asked_changes.load() == 2);
            CHECK(observer.Valid(collection, id));
            CHECK(db.GetQueueState().LoggedChanges == 0);
        }

        // A start with changes in the log asks the storage as well
        string pending_content {"update test_collection 1001 {\"value\":2}\n"};
        WriteRecoveryLogs(recovery_logs, pending_content);

        for (auto bad_fate : {WriteFate::Fail, WriteFate::LoseAnswer}) {
            reconnection_fate = bad_fate;

            {
                auto db {ConnectToDataBase(&settings, connection, schemas, {})};
                CHECK(db.InitializeOpLogs());
                CHECK_THROWS_WITH(db.RestorePendingChanges(), Catch::Matchers::ContainsSubstring("Storage is not ready to take pending database changes"));
                CHECK(db.GetQueueState().LoggedChanges == 1);
            }

            CHECK(fs::read_file(recovery_logs.PendingPath()) == optional<string> {pending_content});
            CHECK(observer.Get(collection, id)["value"].AsInt64() == 1);
        }

        reconnection_fate = good_fate;
        auto db {ConnectToDataBase(&settings, connection, schemas, {})};
        CHECK(db.InitializeOpLogs());
        db.RestorePendingChanges();
        CHECK(observer.Get(collection, id)["value"].AsInt64() == 2);
        CHECK(asked_changes.load() == 3);
        CHECK(panics.load() == 0);
    }
}

// A start may make requests before it restores the log. The end of the restore must not hide that one of them has failed
TEST_CASE("MemoryDataBaseRestoreAsksAStorageThatHasFailedBefore")
{
    GlobalSettings settings {false};
    ScopedRecoveryLogs recovery_logs {"failed-start"};
    ConfigureHookedWriter(settings, recovery_logs, true);
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    DataBaseCollectionSchemas schemas {{collection, DataBaseKeyType::IntId}};
    ident_t id {1001};
    string storage_name {MakeMemoryStorageName("failed_start")};
    std::atomic_bool storage_is_back {};
    auto db {ConnectToDataBase(&settings, strex("Memory {}", storage_name).str(), schemas, {})};
    DataBaseMemory::SetWriteHook(storage_name, [&](ptr<const DataBaseSettings>, const_span<DataBaseWrite>) -> WriteFate { return storage_is_back ? WriteFate::Apply : WriteFate::Fail; });

    CHECK_FALSE(db.InitializeOpLogs());
    CHECK_THROWS_AS(db.TryInsert(collection, id, MakeDoc({{"value", 1}})), DataBaseException);
    CHECK_THROWS_WITH(db.RestorePendingChanges(), Catch::Matchers::ContainsSubstring("Storage is not ready to take pending database changes"));
    CHECK_FALSE(db.InValidState());

    storage_is_back = true;
    db.RestorePendingChanges();
    CHECK(db.InValidState());
    db.StartCommitChanges();
    CHECK(db.TryInsert(collection, id, MakeDoc({{"value", 1}})));
    CHECK(db.Get(collection, id)["value"].AsInt64() == 1);
}

// The storage has said that it is ready before the restore, and that is no answer to a change that is lost during it
TEST_CASE("MemoryDataBaseRestoreKeepsAFailureThatComesMeanwhile")
{
    GlobalSettings settings {false};
    ScopedRecoveryLogs recovery_logs {"failure-during-restore"};
    ConfigureHookedWriter(settings, recovery_logs, true);
    WriteRecoveryLogs(recovery_logs, "insert test_collection 1001 {\"value\":1}\n");
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    DataBaseCollectionSchemas schemas {{collection, DataBaseKeyType::IntId}};
    ident_t id {1001};
    ident_t lost_id {1002};
    ident_t queued_id {1003};
    string storage_name {MakeMemoryStorageName("failure_during_restore")};
    std::atomic_size_t reconnections {};
    std::atomic_size_t reconnections_before_queue {};
    auto db {ConnectToDataBase(&settings, strex("Memory {}", storage_name).str(), schemas, {})};
    DataBaseMemory::SetWriteHook(storage_name, [&](ptr<const DataBaseSettings>, const_span<DataBaseWrite> writes) -> WriteFate {
        if (writes.empty()) {
            ++reconnections;
            return WriteFate::Apply;
        }
        if (writes.front().RecordId == DataBaseKey {lost_id}) {
            return WriteFate::LoseAnswer;
        }
        if (writes.front().RecordId == DataBaseKey {queued_id}) {
            reconnections_before_queue = reconnections.load();
            return WriteFate::Apply;
        }

        CHECK_THROWS_AS(db.TryInsert(collection, lost_id, MakeDoc({{"value", 2}})), DataBaseException);
        return WriteFate::Apply;
    });

    CHECK(db.InitializeOpLogs());
    db.RestorePendingChanges();
    CHECK(db.GetQueueState().LoggedChanges == 0);
    CHECK(reconnections.load() == 1);
    CHECK_FALSE(db.InValidState());

    // The storage is asked again before it gets the first change of the queue
    db.Insert(collection, queued_id, MakeDoc({{"value", 3}}));
    db.StartCommitChanges();
    REQUIRE(WaitUntil([&]() { return db.InValidState() && db.WaitCommitChanges(); }));
    CHECK(reconnections_before_queue.load() == 2);
    CHECK(db.Get(collection, id)["value"].AsInt64() == 1);
    CHECK(db.Get(collection, lost_id)["value"].AsInt64() == 2);
    CHECK(db.Get(collection, queued_id)["value"].AsInt64() == 3);
}

TEST_CASE("MemoryDataBaseWriteHookHoldsOnlyTheWriterThatAsks")
{
    struct HeldCall
    {
        string Name {};
        function<void(DataBase&)> Make {};
        bool AtReconnection {};
        int64_t Value {}; // What the record has after the call
        int64_t Mark {};
    };

    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    DataBaseCollectionSchemas schemas {{collection, DataBaseKeyType::IntId}};
    ident_t held_id {1001};
    ident_t free_id {1002};

    auto update {[&](DataBase& db) {
        db.UpdateFields(collection, held_id, MakeDoc({{"value", 2}}));
        (void)db.WaitCommitChanges();
    }};
    auto try_update {[&](DataBase& db) { (void)db.TryUpdate(collection, held_id, MakeDoc({{"value", 1}}), MakeDoc({{"value", 2}})); }};
    auto mark {[&](DataBase& db) { db.MarkRecords(collection, {held_id}, 5); }};

    vector<HeldCall> calls {};
    calls.emplace_back(HeldCall {.Name = "queued change", .Make = update, .Value = 2});
    calls.emplace_back(HeldCall {.Name = "conditional change", .Make = try_update, .Value = 2});
    calls.emplace_back(HeldCall {.Name = "mark", .Make = mark, .Value = 1, .Mark = 5});
    calls.emplace_back(HeldCall {.Name = "reconnection", .Make = try_update, .AtReconnection = true, .Value = 1});

    for (const auto& call : calls) {
        CAPTURE(call.Name);
        GlobalSettings held_settings {false};
        GlobalSettings free_settings {false};
        *FixedSettingForOverride(held_settings.DataBase.PanicShutdownTimeout) = std::numeric_limits<int32_t>::max();
        string storage_name {MakeMemoryStorageName("held_writer")};
        string connection {strex("Memory {}", storage_name).str()};
        std::atomic_bool held {};
        std::atomic_bool released {};
        auto held_db {ConnectToDataBase(&held_settings, connection, schemas, {})};
        auto free_db {ConnectToDataBase(&free_settings, connection, schemas, {})};
        REQUIRE(free_db.TryInsert(collection, held_id, MakeDoc({{"value", 1}})));
        held_db.StartCommitChanges();
        free_db.StartCommitChanges();

        ptr<const DataBaseSettings> held_writer {&held_settings};
        auto hook_owner {safe_alloc::make_shared<int32_t>(1)};
        weak_ptr<int32_t> hook_life {hook_owner};
        DataBaseMemory::SetWriteHook(storage_name, [&held, &released, &call, held_writer, owner = std::move(hook_owner)](ptr<const DataBaseSettings> writer, const_span<DataBaseWrite> writes) -> WriteFate {
            if (writer != held_writer) {
                return WriteFate::Apply;
            }
            // The way to a reconnection leads through a failure
            if (writes.empty() != call.AtReconnection) {
                return WriteFate::Fail;
            }

            held = true;
            released.wait(false);
            return WriteFate::Apply;
        });

        bool free_writer_served {false};
        BackgroundCall held_call {[&] { call.Make(held_db); }};
        BackgroundCall free_call {[&] {
            if (!WaitUntil([&]() { return held.load(); })) {
                return;
            }

            free_db.Insert(collection, free_id, MakeDoc({{"value", 1}}));
            bool inserted {free_db.WaitCommitChanges()};
            bool updated {free_db.TryUpdate(collection, free_id, MakeDoc({{"value", 1}}), MakeDoc({{"value", 2}}))};
            free_db.MarkRecords(collection, {free_id}, 3);
            // The call that waits keeps the hook that it has asked
            DataBaseMemory::SetWriteHook(storage_name, {});
            free_writer_served = inserted && updated && free_db.GetRecordMark(collection, free_id) == 3;
        }};
        auto release_call {[&]() noexcept {
            released = true;
            released.notify_all();
        }};
        auto release_finally {scope_exit(release_call)};

        REQUIRE(WaitUntil([&]() { return free_call.IsFinished(); }));
        CHECK(free_writer_served);
        CHECK(free_db.Get(collection, held_id)["value"].AsInt64() == 1);
        CHECK(free_db.GetRecordMark(collection, held_id) == 0);
        CHECK(hook_life.use_count() == 1);

        if (call.AtReconnection) {
            CHECK_FALSE(held_db.InValidState());
        }
        else {
            CHECK_FALSE(held_call.IsFinished());
            CHECK(held_db.InValidState());
            CHECK(held_db.Get(collection, free_id)["value"].AsInt64() == 2);
        }

        release_call();
        CHECK(held_call.Wait() != call.AtReconnection);
        CHECK(WaitUntil([&]() { return held_db.InValidState(); }));
        CHECK(free_db.Get(collection, held_id)["value"].AsInt64() == call.Value);
        CHECK(free_db.GetRecordMark(collection, held_id) == call.Mark);
        CHECK(WaitUntil([&]() { return hook_life.use_count() == 0; }));
    }
}

// Reads are not asked for. A read fails when the hook of the change before it has lost another change of the same writer
TEST_CASE("MemoryDataBaseWriteHookMayUseTheDataBaseThatAsks")
{
    GlobalSettings settings {false};
    GlobalSettings observer_settings {false};
    *FixedSettingForOverride(settings.DataBase.ReconnectRetryPeriod) = 1;
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    DataBaseCollectionSchemas schemas {{collection, DataBaseKeyType::IntId}};
    ident_t id {1001};
    ident_t lost_id {1002};
    string storage_name {MakeMemoryStorageName("nested_change")};
    string connection {strex("Memory {}", storage_name).str()};
    std::atomic_bool storage_is_back {};
    auto observer {ConnectToDataBase(&observer_settings, connection, schemas, {})};
    auto db {ConnectToDataBase(&settings, connection, schemas, {})};
    db.StartCommitChanges();

    DataBaseMemory::SetWriteHook(storage_name, [&](ptr<const DataBaseSettings>, const_span<DataBaseWrite> writes) -> WriteFate {
        if (writes.empty()) {
            return storage_is_back ? WriteFate::Apply : WriteFate::Fail;
        }
        if (writes.front().RecordId == DataBaseKey {lost_id}) {
            return WriteFate::Fail;
        }

        CHECK_THROWS_AS(db.TryInsert(collection, lost_id, MakeDoc({{"value", 2}})), DataBaseException);
        return WriteFate::Apply;
    });

    CHECK(db.TryInsert(collection, id, MakeDoc({{"value", 1}})));
    CHECK_THROWS_AS(db.Get(collection, id), DataBaseException);
    CHECK(observer.GetAllIntIds(collection) == vector<ident_t> {id});

    storage_is_back = true;
    REQUIRE(WaitUntil([&]() { return db.InValidState(); }));
    CHECK(db.Get(collection, id)["value"].AsInt64() == 1);
}

TEST_CASE("MemoryDataBaseVanishedWriterLeavesWhatItHasWrittenBefore")
{
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    DataBaseCollectionSchemas schemas {{collection, DataBaseKeyType::IntId}};
    ident_t id {1001};
    ident_t other_id {1002};

    // One request to the storage each. The result is what the writer believes
    vector<function<bool(DataBase&)>> changes {};
    changes.emplace_back([&](DataBase& db) {
        db.Insert(collection, id, MakeDoc({{"value", 1}}));
        return db.WaitCommitChanges();
    });
    changes.emplace_back([&](DataBase& db) { return db.TryInsert(collection, other_id, MakeDoc({{"value", 1}})); });
    changes.emplace_back([&](DataBase& db) {
        db.UpdateFields(collection, id, MakeDoc({{"value", 2}}));
        return db.WaitCommitChanges();
    });
    changes.emplace_back([&](DataBase& db) { return db.TryUpdate(collection, other_id, MakeDoc({{"value", 1}}), MakeDoc({{"value", 2}})); });
    changes.emplace_back([&](DataBase& db) {
        db.RaiseWriterNumber(5);
        db.MarkRecords(collection, {id, other_id}, 5);
        return true;
    });
    changes.emplace_back([&](DataBase& db) {
        db.Delete(collection, id);
        return db.WaitCommitChanges();
    });
    changes.emplace_back([&](DataBase& db) { return db.TryDelete(collection, other_id, {}); });

    auto read_storage {[&](const DataBase& db) -> vector<string> {
        vector<string> records {};

        for (auto record_id : {id, other_id}) {
            auto doc {db.Get(collection, record_id)};
            records.emplace_back(strex("{} {} {}", record_id, DataBaseSerialization::ToJson(doc).dump(), db.GetRecordMark(collection, record_id)).str());
        }

        return records;
    }};

    for (size_t kept_changes {0}; kept_changes <= changes.size(); kept_changes++) {
        CAPTURE(kept_changes);
        GlobalSettings settings {false};
        GlobalSettings expected_settings {false};
        GlobalSettings observer_settings {false};
        *FixedSettingForOverride(settings.DataBase.PanicShutdownTimeout) = std::numeric_limits<int32_t>::max();
        string storage_name {MakeMemoryStorageName("vanished")};
        string connection {strex("Memory {}", storage_name).str()};
        size_t asked_changes {0};
        auto observer {ConnectToDataBase(&observer_settings, connection, schemas, {})};
        auto expected_db {ConnectToDataBase(&expected_settings, "Memory", schemas, {})};
        expected_db.StartCommitChanges();

        for (size_t i {0}; i < kept_changes; i++) {
            REQUIRE(changes[i](expected_db));
        }

        // The writer makes one change at a time, so nothing else guards the counter
        DataBaseMemory::SetWriteHook(storage_name, [&](ptr<const DataBaseSettings>, const_span<DataBaseWrite>) -> WriteFate { return asked_changes++ < kept_changes ? WriteFate::Apply : WriteFate::Vanish; });

        {
            auto db {ConnectToDataBase(&settings, connection, schemas, {})};
            db.StartCommitChanges();

            for (const auto& change : changes) {
                CHECK(change(db));
            }

            CHECK(asked_changes == changes.size());
            CHECK(db.InValidState());
            CHECK(read_storage(observer) == read_storage(expected_db));

            // The rest of the queue goes the same way when the writer stops
            db.Insert(collection, ident_t {1003}, MakeDoc({{"value", 1}}));
        }

        CHECK(asked_changes == changes.size() + 1);
        CHECK_FALSE(observer.Valid(collection, ident_t {1003}));
        CHECK(read_storage(observer) == read_storage(expected_db));
    }
}

TEST_CASE("MemoryDataBaseWriteHookSeesEveryChange")
{
    GlobalSettings settings {false};
    GlobalSettings other_settings {false};
    *FixedSettingForOverride(settings.DataBase.CommitBatchSize) = 16;
    *FixedSettingForOverride(settings.DataBase.PanicShutdownTimeout) = std::numeric_limits<int32_t>::max();
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    hstring string_collection {hashes.to_hashed_string("test_string_collection")};
    DataBaseCollectionSchemas schemas {{collection, DataBaseKeyType::IntId}, {string_collection, DataBaseKeyType::String}};
    string storage_name {MakeMemoryStorageName("seen_changes")};
    string connection {strex("Memory {}", storage_name).str()};
    mutex calls_locker {};
    vector<string> calls {};
    auto db {ConnectToDataBase(&settings, connection, schemas, {})};
    auto other_db {ConnectToDataBase(&other_settings, connection, schemas, {})};

    ptr<const DataBaseSettings> other_writer {&other_settings};
    DataBaseMemory::SetWriteHook(storage_name, [&, other_writer](ptr<const DataBaseSettings> writer, const_span<DataBaseWrite> writes) -> WriteFate {
        string call {writer == other_writer ? "other writer:" : "writer:"};

        for (const auto& write : writes) {
            string_view type {write.Type == DataBaseChangeType::Insert ? "insert" : write.Type == DataBaseChangeType::Update ? "update" : "delete"};
            string doc {"no document"};

            if (write.Doc) {
                doc = strex("{}", DataBaseSerialization::ToJson(*write.Doc).dump()).str();
            }

            call += strex(" {} {} {} {} {};", type, write.CollectionName, write.RecordId, doc, write.KnownMark).str();
        }

        scoped_lock locker {calls_locker};

        calls.emplace_back(std::move(call));
        return calls.size() == 6 ? WriteFate::Fail : WriteFate::Apply;
    });

    // A batch of queued changes is one question
    db.Insert(collection, ident_t {1}, MakeDoc({{"value", 1}}));
    db.Insert(string_collection, string {"name"}, MakeDoc({{"value", 2}}));
    db.Delete(string_collection, string {"name"});
    db.StartCommitChanges();
    REQUIRE(db.WaitCommitChanges());
    db.MarkRecords(collection, {ident_t {1}, ident_t {2}}, 5);
    db.RaiseWriterNumber(5);
    CHECK(db.CompareExchange(collection, ident_t {1}, "value", numeric_cast<int64_t>(1), numeric_cast<int64_t>(3)));
    CHECK(other_db.TryInsert(collection, ident_t {3}, MakeDoc({{"value", 4}})));
    CHECK(other_db.TryDelete(collection, ident_t {3}, {}));
    CHECK_THROWS_AS(db.TryDelete(collection, ident_t {1}, {}), DataBaseException);
    REQUIRE(WaitUntil([&]() { return db.InValidState(); }));

    // Reads and listings are not asked for
    CHECK(db.GetAllIntIds(collection) == vector<ident_t> {ident_t {1}});
    CHECK(db.Get(collection, ident_t {1})["value"].AsInt64() == 3);

    vector<string> expected_calls {
        "writer: insert test_collection 1 {\"value\":1} 0; insert test_string_collection name {\"value\":2} 0; delete test_string_collection name {} 0;",
        "writer: update test_collection 1 no document 5; update test_collection 2 no document 5;",
        "writer: update test_collection 1 {\"value\":3} 5;",
        "other writer: insert test_collection 3 {\"value\":4} 0;",
        "other writer: delete test_collection 3 {} 0;",
        "writer: delete test_collection 1 {} 5;",
        "writer:",
    };

    scoped_lock locker {calls_locker};

    CHECK(calls == expected_calls);
}

TEST_CASE("MemoryDataBaseWriteHookBelongsToOneOpenStorage")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    DataBaseCollectionSchemas schemas {{collection, DataBaseKeyType::IntId}};
    ident_t id {1001};
    string storage_name {MakeMemoryStorageName("hook_storage")};
    string connection {strex("Memory {}", storage_name).str()};
    auto vanish {[](ptr<const DataBaseSettings>, const_span<DataBaseWrite>) -> WriteFate { return WriteFate::Vanish; }};
    auto insert_arrives {[&](DataBase& db) {
        REQUIRE(db.TryInsert(collection, id, MakeDoc({{"value", 1}})));
        return db.Valid(collection, id);
    }};

    CHECK_THROWS_AS(DataBaseMemory::SetWriteHook(storage_name, vanish), DataBaseException);

    {
        auto db {ConnectToDataBase(&settings, connection, schemas, {})};
        auto other_db {ConnectToDataBase(&settings, strex("{}_other", connection).str(), schemas, {})};
        auto unnamed_db {ConnectToDataBase(&settings, "Memory", schemas, {})};
        DataBaseMemory::SetWriteHook(storage_name, vanish);
        CHECK_THROWS_AS(DataBaseMemory::SetWriteHook("", vanish), DataBaseException);
        CHECK_FALSE(insert_arrives(db));
        CHECK(insert_arrives(other_db));
        CHECK(insert_arrives(unnamed_db));

        DataBaseMemory::SetWriteHook(storage_name, {});
        CHECK(insert_arrives(db));
        DataBaseMemory::SetWriteHook(storage_name, vanish);
    }

    // The hook has gone with the storage
    CHECK_THROWS_AS(DataBaseMemory::SetWriteHook(storage_name, vanish), DataBaseException);
    auto db {ConnectToDataBase(&settings, connection, schemas, {})};
    CHECK(insert_arrives(db));
}

TEST_CASE("MemoryDataBaseReadHookHoldsOnlyTheReader")
{
    GlobalSettings held_settings {false};
    GlobalSettings free_settings {false};
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    DataBaseCollectionSchemas schemas {{collection, DataBaseKeyType::IntId}};
    ident_t id {1001};
    ident_t missing_id {1002};
    string storage_name {MakeMemoryStorageName("held_reader")};
    string connection {strex("Memory {}", storage_name).str()};
    std::atomic_bool held {};
    std::atomic_bool released {};
    CHECK_THROWS_AS(DataBaseMemory::SetReadHook(storage_name, {}), DataBaseException);

    auto held_db {ConnectToDataBase(&held_settings, connection, schemas, {})};
    auto free_db {ConnectToDataBase(&free_settings, connection, schemas, {})};
    REQUIRE(free_db.TryInsert(collection, id, MakeDoc({{"value", 1}})));

    ptr<const DataBaseSettings> held_reader {&held_settings};
    DataBaseMemory::SetReadHook(storage_name, [&held, &released, held_reader](ptr<const DataBaseSettings> reader, string_view, const_span<DataBaseKey>) {
        if (reader == held_reader) {
            held = true;
            released.wait(false);
        }
    });

    int64_t held_value {};
    BackgroundCall held_call {[&] { held_value = held_db.Get(collection, id)["value"].AsInt64(); }};
    auto release_call {[&]() noexcept {
        released = true;
        released.notify_all();
    }};
    auto release_finally {scope_exit(release_call)};
    REQUIRE(WaitUntil([&]() { return held.load(); }));

    // The others go on, and the reader gets what is stored at the end of its wait
    CHECK(free_db.TryUpdate(collection, id, MakeDoc({{"value", 1}}), MakeDoc({{"value", 2}})));
    CHECK(free_db.Get(collection, id)["value"].AsInt64() == 2);
    CHECK_FALSE(held_call.IsFinished());
    release_call();
    CHECK(held_call.Wait());
    CHECK(held_value == 2);

    // Records that do not exist are asked for too
    string asked_collection {};
    vector<DataBaseKey> asked_ids {};
    DataBaseMemory::SetReadHook(storage_name, [&](ptr<const DataBaseSettings>, string_view collection_name, const_span<DataBaseKey> ids) {
        asked_collection = collection_name;
        asked_ids.assign(ids.begin(), ids.end());
    });
    CHECK(free_db.GetMany(collection, {missing_id, id}).size() == 2);
    CHECK(asked_collection == "test_collection");
    CHECK(asked_ids == vector<DataBaseKey> {missing_id, id});

    DataBaseMemory::SetReadHook(storage_name, {});
    asked_ids.clear();
    CHECK(free_db.Get(collection, id)["value"].AsInt64() == 2);
    CHECK(asked_ids.empty());
}

TEST_CASE("DataBaseConnectionDiagnosticsDoNotExposeCredentials")
{
    GlobalSettings settings {false};
    DataBaseCollectionSchemas schemas {};
    string captured {};
    logging::set_callback("database_connection_redaction_test", [&captured](logging::type, string_view message, nptr<const stack_trace::catched_data>) { captured += message; });
    auto remove_callback {scope_exit([]() noexcept { logging::set_callback("database_connection_redaction_test", nullptr); })};
    string_view secret {"database-password-canary"};
    string connection_info {strex("mongodb://user:{}@database.invalid/test", secret).str()};

    try {
        (void)ConnectToDataBase(&settings, connection_info, schemas, {});
        FAIL("Malformed database connection info must be rejected");
    }
    catch (const DataBaseException& ex) {
        string_view message {ex.what()};
        CHECK(message.find("Wrong storage options") != string_view::npos);
        CHECK(message.find(secret) == string_view::npos);
    }

    CHECK(captured.find(secret) == string::npos);

    auto db {ConnectToDataBase(&settings, "Memory", schemas, {})};
    CHECK(db.InValidState());
    CHECK(captured.find("Connect to Memory data base") != string::npos);
}

#if FO_DATABASE_JSON
TEST_CASE("JsonDataBaseBatchReadMatchesSingleReads")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs storage_dir_scope {"json-batch-read"};
    string storage_dir {fs::path_to_string(*storage_dir_scope.Dir() / "storage")};
    hstring int_collection {hashes.to_hashed_string("test_collection")};
    hstring string_collection {hashes.to_hashed_string("test_string_collection")};
    auto collection_schemas {DataBaseCollectionSchemas {{int_collection, DataBaseKeyType::IntId}, {string_collection, DataBaseKeyType::String}}};
    auto db {ConnectToDataBase(&settings, strex("JSON {}", storage_dir).str(), collection_schemas, {})};

    db.StartCommitChanges();
    CheckBatchReadMatchesSingleReads(db, int_collection, string_collection, 30);
}
#endif

#if FO_DATABASE_JSON
TEST_CASE("DataBaseConnectionValidationAndMetrics")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("test_collection")};
    auto collection_schemas {DataBaseCollectionSchemas {{collection, DataBaseKeyType::IntId}}};
    ident_t record_id {ident_t {1001}};

    REQUIRE_THROWS_AS(ConnectToDataBase(&settings, "Unknown", collection_schemas, {}), DataBaseException);
    REQUIRE_THROWS_AS(ConnectToDataBase(&settings, "JSON", collection_schemas, {}), DataBaseException);
    REQUIRE_THROWS_AS(ConnectToDataBase(&settings, "Memory name extra", collection_schemas, {}), DataBaseException);

    auto db {ConnectToDataBase(&settings, "Memory", collection_schemas, {})};
    db.StartCommitChanges();
    db.Insert(collection, record_id, MakeDoc({{"value", 1}}));
    db.WaitCommitChanges();

    auto doc {db.Get(collection, record_id)};
    REQUIRE(!doc.Empty());
    CHECK(doc["value"].AsInt64() == 1);
    CHECK(db.GetDbRequestsPerMinute() >= 1);
    // A backend without a byte representation refuses in both directions instead of returning nothing
    CHECK_THROWS_AS((void)db.CreateSnapshot(), DataBaseException);
    CHECK_THROWS_AS(db.RestoreSnapshot(vector<uint8_t> {1, 2, 3}), DataBaseException);
    CHECK_THROWS_AS(db.RestoreSnapshot(vector<uint8_t> {}), DataBaseException);
}
#endif

#if FO_DATABASE_SQLITE
TEST_CASE("SQLiteDataBaseAcceptsStoragePathWithSpaces")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs storage_dir_scope {"sqlite path with spaces"};
    string storage_dir {fs::path_to_string(*storage_dir_scope.Dir() / "player session")};
    hstring collection {hashes.to_hashed_string("test_collection")};
    hstring string_collection {hashes.to_hashed_string("test_strings")};
    auto collection_schemas {DataBaseCollectionSchemas {{collection, DataBaseKeyType::IntId}, {string_collection, DataBaseKeyType::String}}};
    string connection_info {strex("  SQLite  {}  ", storage_dir).str()};
    ident_t record_id {ident_t {1001}};

    {
        auto db {ConnectToDataBase(&settings, connection_info, collection_schemas, {})};
        CHECK(db.TryInsert(collection, record_id, MakeDoc({{"value", 42}})));
        CHECK_FALSE(db.TryInsert(collection, record_id, MakeDoc({{"value", 99}})));
        CHECK(db.CompareExchange(collection, record_id, "value", AnyData::Value {int64_t {42}}, AnyData::Value {int64_t {43}}));
        CHECK_FALSE(db.CompareExchange(collection, record_id, "value", AnyData::Value {int64_t {42}}, AnyData::Value {int64_t {99}}));
        CHECK(db.TryInsert(string_collection, string {"key with spaces"}, MakeDoc({{"value", 5}})));
        CHECK(db.CompareExchange(string_collection, string {"key with spaces"}, "value", AnyData::Value {int64_t {5}}, AnyData::Value {int64_t {6}}));
        CHECK(db.Get(collection, record_id)["value"].AsInt64() == 43);
        db.StartCommitChanges();
        db.WaitCommitChanges();
        CHECK(db.Valid(collection, record_id));
    }

    auto reopened {ConnectToDataBase(&settings, connection_info, collection_schemas, {})};
    REQUIRE(reopened.Valid(collection, record_id));
    CHECK(reopened.Get(collection, record_id)["value"].AsInt64() == 43);
    CHECK(reopened.Get(string_collection, string {"key with spaces"})["value"].AsInt64() == 6);
}

TEST_CASE("SQLiteDataBaseRoundTripsDocumentsAndIds")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs storage_dir_scope {"sqlite-roundtrip"};
    string storage_dir {fs::path_to_string(*storage_dir_scope.Dir() / "storage")};
    hstring collection {hashes.to_hashed_string("test_collection")};
    auto collection_schemas {DataBaseCollectionSchemas {{collection, DataBaseKeyType::IntId}}};
    ident_t first_id {ident_t {1001}};
    ident_t second_id {ident_t {1002}};
    auto db {ConnectToDataBase(&settings, strex("SQLite {}", storage_dir).str(), collection_schemas, {})};

    CHECK(db.InValidState());
    CHECK(db.GetAllIntIds(collection).empty());
    CHECK_FALSE(db.Valid(collection, first_id));
    CHECK(db.Get(collection, first_id).Empty());

    db.StartCommitChanges();
    db.Insert(collection, first_id, MakeDoc({{"value", 1}, {"other", 7}}));
    db.Insert(collection, second_id, MakeDoc({{"value", 2}}));
    db.WaitCommitChanges();

    auto ids {db.GetAllIntIds(collection)};
    std::sort(ids.begin(), ids.end());

    REQUIRE(ids.size() == 2);
    CHECK(ids[0] == first_id);
    CHECK(ids[1] == second_id);

    auto doc {db.Get(collection, first_id)};
    REQUIRE(!doc.Empty());
    CHECK(doc["value"].AsInt64() == 1);
    CHECK(doc["other"].AsInt64() == 7);

    db.Update(collection, first_id, "value", numeric_cast<int64_t>(3));
    db.UpdateFields(collection, first_id, MakeDoc({{"level", 4}, {"marker", 5}}));
    db.Delete(collection, second_id);
    db.WaitCommitChanges();

    doc = db.Get(collection, first_id);
    REQUIRE(!doc.Empty());
    CHECK(doc["value"].AsInt64() == 3);
    CHECK(doc["other"].AsInt64() == 7);
    CHECK(doc["level"].AsInt64() == 4);
    CHECK(doc["marker"].AsInt64() == 5);
    CHECK_FALSE(db.Valid(collection, second_id));
    CHECK(db.Get(collection, second_id).Empty());

    ids = db.GetAllIntIds(collection);
    REQUIRE(ids.size() == 1);
    CHECK(ids.front() == first_id);
    CHECK(fs::exists(fs::path_to_string(*storage_dir_scope.Dir() / "storage" / "Storage.sqlite")));
}

TEST_CASE("SQLiteDataBasePersistsDocumentsAcrossReconnects")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs storage_dir_scope {"sqlite-reconnect"};
    string storage_dir {fs::path_to_string(*storage_dir_scope.Dir() / "storage")};
    hstring int_collection {hashes.to_hashed_string("test_collection")};
    hstring string_collection {hashes.to_hashed_string("test_string_collection")};
    auto collection_schemas {DataBaseCollectionSchemas {
        {int_collection, DataBaseKeyType::IntId},
        {string_collection, DataBaseKeyType::String},
    }};
    ident_t int_id {ident_t {1001}};
    DataBaseKey string_id {string("steam:user/Привет")};
    string connection_info {strex("SQLite {}", storage_dir).str()};

    {
        auto db {ConnectToDataBase(&settings, connection_info, collection_schemas, {})};

        db.StartCommitChanges();
        db.Insert(int_collection, int_id, MakeDoc({{"value", 1}}));
        db.Insert(string_collection, string_id, MakeDoc({{"value", 2}}));
        db.WaitCommitChanges();

        db.Update(int_collection, int_id, "patched", numeric_cast<int64_t>(7));
        db.WaitCommitChanges();
    }

    {
        auto db {ConnectToDataBase(&settings, connection_info, collection_schemas, {})};

        auto int_ids {db.GetAllIntIds(int_collection)};
        REQUIRE(int_ids.size() == 1);
        CHECK(int_ids.front() == int_id);

        auto string_ids {db.GetAllStringIds(string_collection)};
        REQUIRE(string_ids.size() == 1);
        CHECK(string_ids.front() == std::get<string>(string_id));

        auto doc {db.Get(int_collection, int_id)};
        REQUIRE(!doc.Empty());
        CHECK(doc["value"].AsInt64() == 1);
        CHECK(doc["patched"].AsInt64() == 7);

        doc = db.Get(string_collection, string_id);
        REQUIRE(!doc.Empty());
        CHECK(doc["value"].AsInt64() == 2);

        db.StartCommitChanges();
        db.Delete(int_collection, int_id);
        db.WaitCommitChanges();
    }

    {
        auto db {ConnectToDataBase(&settings, connection_info, collection_schemas, {})};

        CHECK_FALSE(db.Valid(int_collection, int_id));
        CHECK(db.GetAllIntIds(int_collection).empty());

        auto string_ids {db.GetAllStringIds(string_collection)};
        REQUIRE(string_ids.size() == 1);
        CHECK(string_ids.front() == std::get<string>(string_id));
    }
}

TEST_CASE("DataBaseSQLiteIsSharedOnlyByAnAbsolutePath")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs writable_root_scope {"sqlite-shared"};
    string writable_root {fs::path_to_string(*writable_root_scope.Dir())};
    hstring collection {hashes.to_hashed_string("test_collection")};
    DataBaseCollectionSchemas schemas {{collection, DataBaseKeyType::IntId}};
    settings.ApplyWritableRoot(writable_root);

    // Both names lead to one file here, but the first one leads a process with another writable root to another file
    auto relative_db {ConnectToDataBase(&settings, "SQLite WorldData", schemas, {})};
    auto absolute_db {ConnectToDataBase(&settings, strex("SQLite {}/WorldData", writable_root).str(), schemas, {})};
    CHECK(relative_db.TryInsert(collection, ident_t {1001}, MakeDoc({{"value", 1}})));
    CHECK(absolute_db.Get(collection, ident_t {1001})["value"].AsInt64() == 1);

    CHECK_FALSE(relative_db.IsShared());
    CHECK(absolute_db.IsShared());
}

TEST_CASE("SQLiteDataBaseSnapshotRoundTripsThroughBytes")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs storage_dir_scope {"sqlite-snapshot"};
    string source_storage_dir {fs::path_to_string(*storage_dir_scope.Dir() / "source")};
    hstring collection {hashes.to_hashed_string("test_collection")};
    auto collection_schemas {DataBaseCollectionSchemas {{collection, DataBaseKeyType::IntId}}};
    ident_t record_id {ident_t {1001}};
    string source_connection {strex("SQLite {}", source_storage_dir).str()};
    vector<uint8_t> snapshot_data {};

    {
        auto source {ConnectToDataBase(&settings, source_connection, collection_schemas, {})};
        source.StartCommitChanges();
        source.Insert(collection, record_id, MakeDoc({{"value", 1}}));

        // CreateSnapshot drains the commit queue itself and holds new producers until the backend copy ends.
        // The result is plain bytes: the database never names a file or touches a directory
        snapshot_data = source.CreateSnapshot();
        CHECK_FALSE(snapshot_data.empty());

        // A SQLite serialization starts with the file format header, so the bytes are a real page image
        REQUIRE(snapshot_data.size() > 16);
        CHECK(string_view {reinterpret_cast<const char*>(snapshot_data.data()), 15} == string_view {"SQLite format 3"});

        source.Update(collection, record_id, "value", numeric_cast<int64_t>(2));
        source.WaitCommitChanges();

        auto changed_doc {source.Get(collection, record_id)};
        REQUIRE(!changed_doc.Empty());
        CHECK(changed_doc["value"].AsInt64() == 2);

        // Restoring the captured bytes puts the live storage back to the captured content
        source.RestoreSnapshot(snapshot_data);

        auto restored_doc {source.Get(collection, record_id)};
        REQUIRE(!restored_doc.Empty());
        CHECK(restored_doc["value"].AsInt64() == 1);

        CHECK_THROWS_AS(source.RestoreSnapshot(vector<uint8_t> {}), DataBaseException);
        CHECK_THROWS_AS(source.RestoreSnapshot(vector<uint8_t> {1, 2, 3, 4, 5, 6, 7, 8}), DataBaseException);
    }

    {
        // The restore survives a reconnect, so it reached the storage file rather than a memory copy
        auto source {ConnectToDataBase(&settings, source_connection, collection_schemas, {})};
        auto doc {source.Get(collection, record_id)};
        REQUIRE(!doc.Empty());
        CHECK(doc["value"].AsInt64() == 1);
    }

    {
        // The same bytes load into an unrelated storage
        string other_storage_dir {fs::path_to_string(*storage_dir_scope.Dir() / "other")};
        auto other {ConnectToDataBase(&settings, strex("SQLite {}", other_storage_dir).str(), collection_schemas, {})};
        other.RestoreSnapshot(snapshot_data);

        auto doc {other.Get(collection, record_id)};
        REQUIRE(!doc.Empty());
        CHECK(doc["value"].AsInt64() == 1);
    }
}

TEST_CASE("SQLiteDataBaseRestoreForgetsLaterMarksAndKeepsNewCollections")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs storage_dir_scope {"sqlite-old-snapshot"};
    hstring collection {hashes.to_hashed_string("test_collection")};
    hstring new_collection {hashes.to_hashed_string("test_new_collection")};
    string connection {strex("SQLite {}", fs::path_to_string(*storage_dir_scope.Dir() / "storage")).str()};
    ident_t record_id {1001};
    vector<uint8_t> snapshot_data {};

    {
        auto db {ConnectToDataBase(&settings, connection, {{collection, DataBaseKeyType::IntId}}, {})};
        db.StartCommitChanges();
        db.Insert(collection, record_id, MakeDoc({{"value", 1}}));
        snapshot_data = db.CreateSnapshot();
    }

    auto db {ConnectToDataBase(&settings, connection, {{collection, DataBaseKeyType::IntId}, {new_collection, DataBaseKeyType::IntId}}, {})};
    db.StartCommitChanges();
    db.RaiseWriterNumber(7);
    db.MarkRecords(collection, {record_id}, 7);
    CHECK(db.GetRecordMark(collection, record_id) == 7);
    db.RestoreSnapshot(snapshot_data);
    CHECK(db.GetRecordMark(collection, record_id) == 0);

    // The mark belonged to the world that the snapshot has replaced
    db.Delete(collection, record_id);
    db.Insert(collection, record_id, MakeDoc({{"value", 2}}));
    db.Insert(new_collection, record_id, MakeDoc({{"value", 3}}));
    CHECK(db.WaitCommitChanges());
    CHECK(db.GetRecordMark(collection, record_id) == 0);
    CHECK(db.GetAllIntIds(new_collection).size() == 1);
    CHECK(db.InValidState());
}

TEST_CASE("SQLiteDataBaseRejectsCorruptedStoredKeys")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs storage_dir_scope {"sqlite-corrupted-keys"};
    string storage_dir {fs::path_to_string(*storage_dir_scope.Dir() / "storage")};
    hstring int_collection {hashes.to_hashed_string("test_collection")};
    hstring string_collection {hashes.to_hashed_string("test_string_collection")};
    auto collection_schemas {DataBaseCollectionSchemas {
        {int_collection, DataBaseKeyType::IntId},
        {string_collection, DataBaseKeyType::String},
    }};

    SECTION("Invalid numeric key size")
    {
        StoreRawSQLiteRecord(*storage_dir_scope.Dir() / "storage", "test_collection", vector<uint8_t> {1, 2, 3}, "payload");

        auto db {ConnectToDataBase(&settings, strex("SQLite {}", storage_dir).str(), collection_schemas, {})};

        REQUIRE_THROWS_AS(db.GetAllIds(int_collection), DataBaseException);
    }

    SECTION("Invalid numeric key value")
    {
        vector<uint8_t> zero_key {vector<uint8_t>(sizeof(int64_t))};
        StoreRawSQLiteRecord(*storage_dir_scope.Dir() / "storage", "test_collection", zero_key, "payload");

        auto db {ConnectToDataBase(&settings, strex("SQLite {}", storage_dir).str(), collection_schemas, {})};

        REQUIRE_THROWS_AS(db.GetAllIds(int_collection), DataBaseException);
    }

    SECTION("Invalid encoded string key")
    {
        StoreRawSQLiteRecord(*storage_dir_scope.Dir() / "storage", "test_string_collection", vector<uint8_t> {'b', 'a', 'd'}, "payload");

        auto db {ConnectToDataBase(&settings, strex("SQLite {}", storage_dir).str(), collection_schemas, {})};

        REQUIRE_THROWS_AS(db.GetAllStringIds(string_collection), DataBaseException);
    }
}

// More records than one statement binds, so the batch is split and still reads as a single request
TEST_CASE("SQLiteDataBaseBatchReadMatchesSingleReads")
{
    GlobalSettings settings {false};
    hash_storage hashes {};
    ScopedRecoveryLogs storage_dir_scope {"sqlite-batch-read"};
    string storage_dir {fs::path_to_string(*storage_dir_scope.Dir() / "storage")};
    hstring int_collection {hashes.to_hashed_string("test_collection")};
    hstring string_collection {hashes.to_hashed_string("test_string_collection")};
    auto collection_schemas {DataBaseCollectionSchemas {{int_collection, DataBaseKeyType::IntId}, {string_collection, DataBaseKeyType::String}}};
    auto db {ConnectToDataBase(&settings, strex("SQLite {}", storage_dir).str(), collection_schemas, {})};

    db.StartCommitChanges();
    CheckBatchReadMatchesSingleReads(db, int_collection, string_collection, 1100);
}
#endif

#if FO_DATABASE_MONGO
TEST_CASE("MongoDataBaseCanBeCreatedAgainAfterAFailedStart")
{
    // The driver's init and cleanup are one-shot each. A database that cleaned up after failing to start left
    // the next one in the process on freed handshake state, which is what a server stop and start does
    GlobalSettings settings {false};
    ptr<DataBaseSettings> db_settings {&settings};
    string_view unreachable_uri {"mongodb://127.0.0.1:1/?serverSelectionTimeoutMS=200&connectTimeoutMS=200"};

    for (int32_t attempt {0}; attempt < 3; attempt++) {
        CHECK_THROWS_AS(DataBaseMongo::Create(db_settings, unreachable_uri, "lf_unit_tests", [] { }), DataBaseException);
    }
}

TEST_CASE("MongoDataBaseParseErrorsDoNotExposeCredentials")
{
    GlobalSettings settings {false};
    ptr<DataBaseSettings> db_settings {&settings};
    string_view invalid_uri {"mongodb://user:mongo-userinfo-canary@localhost:not-a-port/test?authMechanismProperties=AWS_SESSION_TOKEN:mongo-query-canary"};

    try {
        (void)DataBaseMongo::Create(db_settings, invalid_uri, "lf_unit_tests", [] { });
        FAIL("Malformed Mongo URI must be rejected");
    }
    catch (const DataBaseException& ex) {
        string_view message {ex.what()};
        CHECK(message.find("DbMongo Failed to parse URI") != string_view::npos);
        CHECK(message.find("mongo-userinfo-canary") == string_view::npos);
        CHECK(message.find("mongo-query-canary") == string_view::npos);
    }
}
#endif

TEST_CASE("DatabaseSerializationPreservesAnyDataTypesAndIntegerLimits")
{
    AnyData::Document doc {MakeComplexDoc()};
    doc.Emplace("minimum", std::numeric_limits<int64_t>::min());
    doc.Emplace("maximum", std::numeric_limits<int64_t>::max());
    doc.Emplace("precise", int64_t {9007199254740993});
    doc.Emplace(string {"nul\0key", 7}, string {"nul\0value", 9});

    nlohmann::json json {};
    json = DataBaseSerialization::ToJson(doc);
    CHECK(DataBaseSerialization::FromJson(json) == doc);
    auto text {json.dump()};
    CHECK(DataBaseSerialization::FromJsonText(string_view {text.data(), text.size()}) == doc);

#if FO_DATABASE_SQLITE
    auto cbor {DataBaseSerialization::ToCbor(doc)};
    CHECK(DataBaseSerialization::FromCbor(cbor) == doc);

    // A CBOR record is independent of BSON and must survive close/reopen byte-for-byte
    ScopedRecoveryLogs storage {"cbor-codec"};
    string record_path {fs::path_to_string(*storage.Dir() / "record.cbor")};
    REQUIRE(fs::write_file(record_path, cbor));
    auto stored {fs::read_file(record_path)};
    REQUIRE(stored);
    CHECK(DataBaseSerialization::FromCbor(make_span(stored->data(), stored->size())) == doc);
#endif
}

TEST_CASE("DatabaseSerializationRoundTripsEmptyContainersAtTheDepthLimit")
{
    AnyData::Value nested {AnyData::Array {}};

    SECTION("Arrays")
    {
        for (size_t depth {1}; depth < DataBaseSerialization::MAX_DOCUMENT_DEPTH; depth++) {
            AnyData::Array parent {};
            parent.EmplaceBack(std::move(nested));
            nested = AnyData::Value {std::move(parent)};
        }
    }
    SECTION("Dictionaries")
    {
        nested = AnyData::Value {AnyData::Dict {}};

        for (size_t depth {1}; depth < DataBaseSerialization::MAX_DOCUMENT_DEPTH; depth++) {
            AnyData::Dict parent {};
            parent.Emplace("child", std::move(nested));
            nested = AnyData::Value {std::move(parent)};
        }
    }

    AnyData::Document doc {};
    doc.Emplace("x", std::move(nested));
    nlohmann::json json {};
    json = DataBaseSerialization::ToJson(doc);
    CHECK(DataBaseSerialization::FromJson(json) == doc);
    auto text {json.dump()};
    CHECK(DataBaseSerialization::FromJsonText(string_view {text.data(), text.size()}) == doc);

#if FO_DATABASE_SQLITE
    CHECK(DataBaseSerialization::FromCbor(DataBaseSerialization::ToCbor(doc)) == doc);
#endif
}

TEST_CASE("DatabaseSerializationRejectsUnrepresentableAndCorruptDocuments")
{
    CHECK_THROWS(DataBaseSerialization::FromJsonText("[]"));
    CHECK_THROWS(DataBaseSerialization::FromJsonText("{\"x\":null}"));
    CHECK_THROWS(DataBaseSerialization::FromJsonText("{\"x\":18446744073709551615}"));
    CHECK_THROWS(DataBaseSerialization::FromJsonText("{\"x\":"));

    string deep {"{\"x\":"};
    deep.append(DataBaseSerialization::MAX_DOCUMENT_DEPTH + 1, '[');
    deep += "1";
    deep.append(DataBaseSerialization::MAX_DOCUMENT_DEPTH + 1, ']');
    deep += "}";
    CHECK_THROWS(DataBaseSerialization::FromJsonText(deep));

#if FO_DATABASE_SQLITE
    CHECK_THROWS(DataBaseSerialization::FromCbor(vector<uint8_t> {}));
    CHECK_THROWS(DataBaseSerialization::FromCbor(vector<uint8_t> {0xa1, 0x61, 'x'}));
    CHECK_THROWS(DataBaseSerialization::FromCbor(vector<uint8_t> {0xa1, 0x61, 'x', 0xf6}));
    CHECK_THROWS(DataBaseSerialization::FromCbor(vector<uint8_t> {0xa1, 0x61, 'x', 0x41, 0x00}));
    CHECK_THROWS(DataBaseSerialization::FromCbor(vector<uint8_t> {0xa1, 0x61, 'x', 0x1b, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff}));
    CHECK_THROWS(DataBaseSerialization::FromCbor(vector<uint8_t> {0xa1, 0x61, 'x', 0x9b, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xfe}));
    CHECK_THROWS(DataBaseSerialization::FromCbor(vector<uint8_t> {0xa0, 0x00}));

    vector<uint8_t> deep_cbor {0xa1, 0x61, 'x'};
    deep_cbor.insert(deep_cbor.end(), DataBaseSerialization::MAX_DOCUMENT_DEPTH + 1, 0x81);
    deep_cbor.emplace_back(1);
    CHECK_THROWS(DataBaseSerialization::FromCbor(deep_cbor));
#endif
}

#if !FO_DATABASE_JSON || !FO_DATABASE_SQLITE || !FO_DATABASE_MONGO
TEST_CASE("DisabledDatabaseProvidersIdentifyTheirRequiredOptions")
{
    GlobalSettings settings {false};
    DataBaseCollectionSchemas schemas {};

#if !FO_DATABASE_JSON
    CHECK_THROWS_WITH(ConnectToDataBase(&settings, "JSON WorldData", schemas, {}), Catch::Matchers::ContainsSubstring("FO_DATABASE_JSON"));
#endif
#if !FO_DATABASE_SQLITE
    CHECK_THROWS_WITH(ConnectToDataBase(&settings, "SQLite WorldData", schemas, {}), Catch::Matchers::ContainsSubstring("FO_DATABASE_SQLITE"));
#endif
#if !FO_DATABASE_MONGO
    CHECK_THROWS_WITH(ConnectToDataBase(&settings, "Mongo mongodb://127.0.0.1:1 test", schemas, {}), Catch::Matchers::ContainsSubstring("FO_DATABASE_MONGO"));
#endif
}
#endif

#if FO_DATABASE_MONGO
TEST_CASE("MongoDataBaseRecoversAfterIsolatedServerRestart", "[.MongoIntegration]")
{
    nptr<const char> uri_env {std::getenv("FO_TEST_MONGO_URI")};
    nptr<const char> control_env {std::getenv("FO_TEST_MONGO_CONTROL")};

    if (!uri_env || !control_env) {
        SKIP("Set FO_TEST_MONGO_URI and FO_TEST_MONGO_CONTROL for an isolated local mongod");
    }

    string uri {uri_env.get()};
    REQUIRE(strvex(uri).starts_with("mongodb://127.0.0.1:"));
    string control_dir {control_env.get()};
    string pending_path {strex(control_dir).combine_path("pending.oplog").str()};
    string database_name {strex("fo_optional_components_{}", std::chrono::steady_clock::now().time_since_epoch().count()).str()};
    GlobalSettings settings {false};
    *FixedSettingForOverride(settings.DataBase.OpLogPath) = pending_path;
    *FixedSettingForOverride(settings.DataBase.OpLogEnabled) = true;
    *FixedSettingForOverride(settings.DataBase.ReconnectRetryPeriod) = 100;
    *FixedSettingForOverride(settings.DataBase.PanicOpLogSizeThreshold) = 1024 * 1024;
    *FixedSettingForOverride(settings.DataBase.PanicShutdownTimeout) = 60000;
    hash_storage hashes {};
    hstring collection {hashes.to_hashed_string("codec_records")};
    DataBaseCollectionSchemas schemas {{collection, DataBaseKeyType::IntId}};
    ident_t id {1};
    string connection {strex("Mongo {} {}", uri, database_name).str()};

    {
        auto db {ConnectToDataBase(&settings, connection, schemas, {})};
        (void)db.InitializeOpLogs();
        db.RestorePendingChanges();
        db.StartCommitChanges();
        db.Insert(collection, id, MakeComplexDoc());
        db.WaitCommitChanges();
        CheckComplexDoc(db.Get(collection, id));
        REQUIRE(fs::write_file(strex(control_dir).combine_path("ready").str(), database_name));

        string stopped_path {strex(control_dir).combine_path("stopped").str()};
        auto stop_deadline {std::chrono::steady_clock::now() + std::chrono::seconds {30}};

        while (!fs::exists(stopped_path) && std::chrono::steady_clock::now() < stop_deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds {20});
        }

        REQUIRE(fs::exists(stopped_path));
        db.Update(collection, id, "after_restart", int64_t {9007199254740993});
        auto spill_deadline {std::chrono::steady_clock::now() + std::chrono::seconds {30}};

        while (fs::file_size(pending_path).value_or(0) == 0 && std::chrono::steady_clock::now() < spill_deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds {20});
        }

        REQUIRE(fs::file_size(pending_path).value_or(0) > 0);
        REQUIRE_FALSE(db.InValidState());
        REQUIRE(fs::write_file(strex(control_dir).combine_path("spilled").str(), database_name));
        string restarted_path {strex(control_dir).combine_path("restarted").str()};
        auto recovery_deadline {std::chrono::steady_clock::now() + std::chrono::seconds {30}};

        while ((!fs::exists(restarted_path) || !db.InValidState()) && std::chrono::steady_clock::now() < recovery_deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds {20});
        }

        REQUIRE(fs::exists(restarted_path));
        REQUIRE(db.InValidState());
        db.WaitCommitChanges();
        auto recovered {db.Get(collection, id)};
        CHECK(recovered["after_restart"].AsInt64() == int64_t {9007199254740993});
        CheckComplexDoc(recovered);
    }

    auto db {ConnectToDataBase(&settings, connection, schemas, {})};
    (void)db.InitializeOpLogs();
    db.RestorePendingChanges();
    CHECK(db.Get(collection, id)["after_restart"].AsInt64() == int64_t {9007199254740993});
    db.Delete(collection, id);
    db.WaitCommitChanges();
    CHECK_FALSE(db.Valid(collection, id));
    REQUIRE(fs::write_file(strex(control_dir).combine_path("complete").str(), database_name));
}
#endif

FO_END_NAMESPACE
