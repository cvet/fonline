// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "AnyData.h"
#include "DataBaseRecoveryLog.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(DataBaseException);

enum class DataBaseKeyType
{
    IntId,
    String,
};

enum class DataBaseStringKeyEscaping
{
    Raw,
    File,
    Hex,
};

using DataBasePanicCallback = function<void()>;
using DataBaseKey = variant<ident_t, string>;
using DataBaseCollection = unordered_map<DataBaseKey, AnyData::Document>;
using DataBaseCollections = unordered_map<hstring, DataBaseCollection>;
using DataBaseCollectionSchema = pair<hstring, DataBaseKeyType>;
using DataBaseCollectionSchemas = vector<DataBaseCollectionSchema>;

// Reserved field of a stored record: writers with a lower number may not change the record
inline constexpr string_view DATABASE_MARK_FIELD {"_WriterMark"};

enum class DataBaseChangeType
{
    Insert,
    Update,
    Delete,
};

// One change as a storage receives it
struct DataBaseWrite
{
    DataBaseChangeType Type {};
    hstring CollectionName {};
    DataBaseKey RecordId {};
    nptr<const AnyData::Document> Doc {}; // The whole record of an insert, the changed fields of an update
    int64_t KnownMark {}; // The highest mark this process has seen on the record, a repeated insert restores it
};

struct DataBaseWriteResult
{
    size_t Applied {}; // The leading writes that no crash can take back
    size_t Missing {}; // Updates and deletes among them that found no record
    bool Refused {}; // The next write met a mark above the number of the writer
};

enum class DataBaseConditionResult
{
    Applied,
    Mismatch,
    Refused,
};

// When a conditional change may reach the storage
enum class DataBaseChangeOrder
{
    AfterQueue, // After every change queued before it, so no crash can keep it and lose an earlier one
    PastQueue, // After the queued changes of the same record only
};

struct DataBaseQueueState
{
    size_t PendingChanges {}; // Kept only in memory
    timespan OldestChangeAge {};
    size_t LoggedChanges {}; // Saved in the recovery log until a failed storage takes them
};

FO_DECLARE_TYPE_FORMATTER_EXT(FO_NAMESPACE DataBaseKey,
    std::visit(
        [](const auto& raw_value) -> FO_NAMESPACE string {
            using T = std::decay_t<decltype(raw_value)>;
            if constexpr (std::is_same_v<T, FO_NAMESPACE ident_t>) {
                return FO_NAMESPACE strex("{}", raw_value).str();
            }
            else {
                return raw_value;
            }
        },
        value));

FO_DECLARE_TYPE_HASHER_EXT2(FO_NAMESPACE DataBaseKey, std::visit([](const auto& value) -> uint64_t { return FO_NAMESPACE hashing::hash<std::decay_t<decltype(value)>> {}(value); }, v));

class DataBaseImpl;

class DataBase
{
    friend auto ConnectToDataBase(ptr<DataBaseSettings> db_settings, string_view connection_info, const DataBaseCollectionSchemas& collection_schemas, DataBasePanicCallback panic_callback) -> DataBase;

public:
    using Collection = DataBaseCollection;
    using Collections = DataBaseCollections;

    DataBase();
    DataBase(const DataBase&) = delete;
    DataBase(DataBase&&) noexcept;
    auto operator=(const DataBase&) = delete;
    auto operator=(DataBase&&) noexcept -> DataBase&;
    ~DataBase();

    [[nodiscard]] auto InValidState() const noexcept -> bool;
    // Whether several processes may keep this storage open at once
    [[nodiscard]] auto IsShared() const -> bool;
    [[nodiscard]] auto GetQueueState() const -> DataBaseQueueState;
    [[nodiscard]] auto GetDbRequestsPerMinute() const -> size_t;
    [[nodiscard]] auto GetDbRequestsTotal() const -> size_t;
    [[nodiscard]] auto GetWriterNumber() const -> int64_t;
    [[nodiscard]] auto GetRecordMark(hstring collection_name, const DataBaseKey& id) const -> int64_t;
    // The highest mark this process has met on the record, without a request
    [[nodiscard]] auto GetKnownMark(hstring collection_name, const DataBaseKey& id) const -> int64_t;
    // How long the storage may still execute the writes of a process that is gone
    [[nodiscard]] auto GetOldWritesTime() const -> timespan;
    [[nodiscard]] auto GetAllIds(hstring collection_name) const -> vector<DataBaseKey>;
    [[nodiscard]] auto GetAllIntIds(hstring collection_name) const -> vector<ident_t>;
    [[nodiscard]] auto GetAllStringIds(hstring collection_name) const -> vector<string>;
    [[nodiscard]] auto Get(hstring collection_name, const DataBaseKey& id) const -> AnyData::Document;
    [[nodiscard]] auto GetMany(hstring collection_name, const vector<DataBaseKey>& ids) const -> vector<AnyData::Document>;
    [[nodiscard]] auto Valid(hstring collection_name, const DataBaseKey& id) const -> bool;

    // Queued changes reach the storage in the order of these calls. An insert expects that nobody else creates the record:
    // rivals have to use TryInsert, all of them
    void Insert(hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc);
    void Update(hstring collection_name, const DataBaseKey& id, string_view key, const AnyData::Value& value);
    void UpdateFields(hstring collection_name, const DataBaseKey& id, const AnyData::Document& changes);
    void Delete(hstring collection_name, const DataBaseKey& id);

    // Conditional changes: every process sees them at once, they survive a crash and keep the order of the calls for one
    // record. A throw leaves the outcome unknown until the next read. Before the commits start they go past the queue
    auto TryInsert(hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc, DataBaseChangeOrder order = DataBaseChangeOrder::AfterQueue) -> bool;
    // The record has to exist and to have all of the `expected` fields, whose values may not be arrays or dictionaries
    auto TryUpdate(hstring collection_name, const DataBaseKey& id, const AnyData::Document& expected, const AnyData::Document& changes, DataBaseChangeOrder order = DataBaseChangeOrder::AfterQueue) -> bool;
    auto TryDelete(hstring collection_name, const DataBaseKey& id, const AnyData::Document& expected, DataBaseChangeOrder order = DataBaseChangeOrder::AfterQueue) -> bool;
    auto CompareExchange(hstring collection_name, const DataBaseKey& id, string_view key, const AnyData::Value& expected, const AnyData::Value& desired, DataBaseChangeOrder order = DataBaseChangeOrder::AfterQueue) -> bool;
    // Takes the next `amount` numbers above `min_value` from the counter in the record, past the queue, and returns the one
    // before the first of them
    auto AdvanceCounter(hstring collection_name, const DataBaseKey& id, int64_t amount, int64_t min_value) -> int64_t;
    // Gives back the numbers from `first_unused` on, unless somebody has taken more after `last_taken`
    auto RewindCounter(hstring collection_name, const DataBaseKey& id, int64_t last_taken, int64_t first_unused) -> bool;

    // A record refuses the changes of a writer whose number is lower than the mark of the record. The first refusal stops
    // the queue for good and calls `callback`, set before the commits start, instead of the panic
    void SetRefusalCallback(function<void()> callback);
    // The number and the marks only grow, and a record that does not exist gets no mark
    void RaiseWriterNumber(int64_t number);
    void MarkRecords(hstring collection_name, const vector<DataBaseKey>& ids, int64_t mark);

    // The start goes on with these two. The first opens the recovery log and tells whether it has changes for the storage,
    // the second writes them
    auto InitializeOpLogs() -> bool;
    void RestorePendingChanges();

    void StartCommitChanges();
    // Waits for the changes queued before the call; false when they have not reached the storage
    auto WaitCommitChanges() -> bool;
    auto CreateSnapshot() -> vector<uint8_t>;
    void RestoreSnapshot(const_span<uint8_t> snapshot_data);
    void ClearChanges() noexcept;
    void DrawGui();

private:
    explicit DataBase(unique_ptr<DataBaseImpl> impl);

    unique_nptr<DataBaseImpl> _impl {};
};

auto ConnectToDataBase(ptr<DataBaseSettings> db_settings, string_view connection_info, const DataBaseCollectionSchemas& collection_schemas, DataBasePanicCallback panic_callback) -> DataBase;

class DataBaseImpl
{
public:
    explicit DataBaseImpl(ptr<DataBaseSettings> db_settings, DataBasePanicCallback panic_callback);
    DataBaseImpl(const DataBaseImpl&) = delete;
    DataBaseImpl(DataBaseImpl&&) noexcept = delete;
    auto operator=(const DataBaseImpl&) = delete;
    auto operator=(DataBaseImpl&&) noexcept = delete;
    virtual ~DataBaseImpl() = default;

    [[nodiscard]] auto InValidState() const noexcept -> bool;
    [[nodiscard]] virtual auto IsShared() const noexcept -> bool = 0;
    [[nodiscard]] virtual auto GetOldWritesTime() const noexcept -> timespan { return timespan::zero; }
    [[nodiscard]] auto GetQueueState() const -> DataBaseQueueState;
    [[nodiscard]] auto GetDbRequestsPerMinute() const -> size_t;
    [[nodiscard]] auto GetDbRequestsTotal() const -> size_t;
    [[nodiscard]] auto GetWriterNumber() const -> int64_t;
    [[nodiscard]] auto GetRecordMark(hstring collection_name, const DataBaseKey& id) const -> int64_t;
    [[nodiscard]] auto GetKnownMark(hstring collection_name, const DataBaseKey& id) const -> int64_t;
    [[nodiscard]] auto GetCollectionKeyType(hstring collection_name) const -> DataBaseKeyType;
    [[nodiscard]] virtual auto GetStringKeyEscaping() const noexcept -> DataBaseStringKeyEscaping = 0;
    [[nodiscard]] virtual auto GetAllRecordIds(hstring collection_name) const -> vector<DataBaseKey> = 0;
    [[nodiscard]] auto GetAllDocumentIds(hstring collection_name) const -> vector<DataBaseKey>;
    [[nodiscard]] auto GetDocument(hstring collection_name, const DataBaseKey& id) const -> AnyData::Document;
    [[nodiscard]] auto GetDocuments(hstring collection_name, const vector<DataBaseKey>& ids) const -> vector<AnyData::Document>;

    void InitializeCollections(const DataBaseCollectionSchemas& collection_schemas);
    auto InitializeOpLogs() -> bool;
    void RestorePendingChanges();
    void Insert(hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc);
    void Update(hstring collection_name, const DataBaseKey& id, string_view key, const AnyData::Value& value);
    void UpdateFields(hstring collection_name, const DataBaseKey& id, const AnyData::Document& changes);
    void Delete(hstring collection_name, const DataBaseKey& id);
    auto TryInsert(hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc, DataBaseChangeOrder order = DataBaseChangeOrder::AfterQueue) -> bool;
    auto TryUpdate(hstring collection_name, const DataBaseKey& id, const AnyData::Document& expected, const AnyData::Document& changes, DataBaseChangeOrder order = DataBaseChangeOrder::AfterQueue) -> bool;
    auto TryDelete(hstring collection_name, const DataBaseKey& id, const AnyData::Document& expected, DataBaseChangeOrder order = DataBaseChangeOrder::AfterQueue) -> bool;
    auto CompareExchange(hstring collection_name, const DataBaseKey& id, string_view key, const AnyData::Value& expected, const AnyData::Value& desired, DataBaseChangeOrder order = DataBaseChangeOrder::AfterQueue) -> bool;
    auto AdvanceCounter(hstring collection_name, const DataBaseKey& id, int64_t amount, int64_t min_value) -> int64_t;
    auto RewindCounter(hstring collection_name, const DataBaseKey& id, int64_t last_taken, int64_t first_unused) -> bool;
    void SetRefusalCallback(function<void()> callback);
    void RaiseWriterNumber(int64_t number);
    void MarkRecords(hstring collection_name, const vector<DataBaseKey>& ids, int64_t mark);
    void StartCommitChanges();
    auto WaitCommitChanges() -> bool;
    auto CreateSnapshot() -> vector<uint8_t>;
    void RestoreSnapshot(const_span<uint8_t> snapshot_data);
    void ClearChanges() noexcept;
    virtual void DrawGui();

protected:
    void StartCommitThread();
    void StopCommitThread() noexcept;

    virtual void EnsureCollection(hstring collection_name, DataBaseKeyType key_type) = 0;
    // Records come and go through these calls together with their mark field, an absent one as an empty document
    virtual auto GetRecords(hstring collection_name, const vector<DataBaseKey>& ids) const -> vector<AnyData::Document> = 0;
    // Applies the writes in order, each of them whole. Stops before a refused one and soon after one that found no record.
    // A throw leaves it unknown how many are applied; an insert of an existing record throws too
    virtual auto WriteRecords(const_span<DataBaseWrite> writes, int64_t writer_number) -> DataBaseWriteResult = 0;
    // Applies the write if the record has the expected fields, for an insert if there is no record. The result is visible to
    // every process and survives a crash
    virtual auto WriteRecordIf(const DataBaseWrite& write, const AnyData::Document& expected, int64_t writer_number) -> DataBaseConditionResult = 0;
    // Raises the marks of the records that exist and never lowers one. The marks survive a crash
    virtual void WriteMarks(hstring collection_name, const vector<DataBaseKey>& ids, int64_t mark) = 0;
    virtual auto CreateSnapshotData() -> vector<uint8_t>;
    virtual void RestoreSnapshotData(const_span<uint8_t> snapshot_data);
    // The document as a read returns it after a write, for a storage that can't keep every field name
    virtual auto MakeStoredDocument(const AnyData::Document& doc) const -> AnyData::Document { return doc.Copy(); }
    // Returns true when the storage takes changes again, and no crash can take back anything that it already has
    virtual auto TryReconnect() -> bool = 0;

    virtual void OnWaitForChanges() { } // Testing override point for a call that has its place and goes to wait for others, runs under the lock of the queue
    virtual void OnChangesWrittenToOpLog(size_t count) { ignore_unused(count); } // Testing override point for failed changes that have left the queue for the oplog
    virtual void OnPendingChangesRestored() { } // Testing override point for successful pending oplog restore

    // For the storages that keep a record as one document, where an empty document stands for an absent record
    static auto GetDocumentMark(const AnyData::Document& record) -> int64_t;
    static auto RaiseDocumentMark(AnyData::Document& record, int64_t mark) -> bool;
    static auto ApplyWrite(AnyData::Document& record, const DataBaseWrite& write, int64_t writer_number, DataBaseWriteResult& result) -> bool;
    static auto ApplyWriteIf(AnyData::Document& record, const DataBaseWrite& write, const AnyData::Document& expected, int64_t writer_number) -> DataBaseConditionResult;

private:
    using RecordName = pair<hstring, DataBaseKey>;

    struct DbRequestsPerMinuteBucket
    {
        int64_t Second {};
        size_t Count {};
    };

    struct PendingChange
    {
        DataBaseChangeType Type {};
        hstring CollectionName {};
        DataBaseKey RecordId {};
        AnyData::Document Doc {};
        int64_t KnownMark {};
        nanotime QueuedTime {};
        uint64_t Sequence {}; // Grows by one with every queued change
        uint64_t NextOfRecord {}; // Sequence of the next queued change of the same record, zero for the last one
    };

    // Kept while the record has queued changes, or somebody works with it past the queue
    struct RecordState
    {
        uint64_t FirstChange {}; // Sequences of the queued changes of the record, zeros without them
        uint64_t LastChange {};
        size_t Users {}; // Reads and changes past the queue in progress
        uint64_t Generation {}; // Grows with every change that reaches the storage, so a read notices it
    };

    // A change past the queue, which still has its place among the queued changes of the record
    struct DirectChange
    {
        uint64_t Ticket {}; // Grows by one with every such change
        uint64_t LastQueued {}; // The queued changes up to this sequence go before it, the later ones wait for it
        uint64_t ClearGeneration {};
    };

    struct StoredRecord
    {
        AnyData::Document Doc {};
        int64_t Mark {};
    };

    struct QueueNotice
    {
        logging::type Type {};
        string Text {};
    };

    enum class ReplayResult
    {
        Restored,
        StorageFailed,
        Refused,
    };

    DataBaseQueueState MeasureQueue(nanotime now) const FO_TSA_REQUIRES(_stateLocker);
    optional<QueueNotice> CheckQueueLoad(nanotime now) FO_TSA_REQUIRES(_stateLocker);
    static void LogQueueNotice(const optional<QueueNotice>& notice);
    auto ReadRecords(hstring collection_name, const vector<DataBaseKey>& ids) const -> vector<StoredRecord>;
    void EnqueueChange(DataBaseChangeType type, hstring collection_name, const DataBaseKey& id, AnyData::Document doc);
    void LinkChange(const shared_ptr<PendingChange>& change) FO_TSA_REQUIRES(_stateLocker);
    size_t GetChangeIndex(uint64_t sequence) const FO_TSA_REQUIRES(_stateLocker);
    int64_t GetKnownMark(const RecordName& record) const FO_TSA_REQUIRES(_stateLocker);
    bool HasChangesUpTo(uint64_t sequence) const FO_TSA_REQUIRES(_stateLocker);
    size_t CountChangesToTake() const FO_TSA_REQUIRES(_stateLocker);
    auto ChangeDirectly(DataBaseChangeType type, hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc, const AnyData::Document& expected, DataBaseChangeOrder order) -> bool;
    auto ChangeRecordIf(DataBaseChangeType type, hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc, const AnyData::Document& expected, bool& keys_changed) -> bool;
    auto RegisterDirectChange(hstring collection_name, const vector<DataBaseKey>& ids) -> DirectChange;
    void WaitDirectChangeTurn(hstring collection_name, const vector<DataBaseKey>& ids, const DirectChange& change, DataBaseChangeOrder order);
    void FinishDirectChange(hstring collection_name, const vector<DataBaseKey>& ids, const DirectChange& change, bool keys_changed) noexcept;
    void ReleaseRecord(const RecordName& record) const FO_TSA_REQUIRES(_stateLocker);
    void FinishSnapshot() noexcept;
    void CommitThreadEntry() noexcept;
    auto LogQueue() -> bool;
    auto CommitPendingChanges() noexcept -> bool;
    auto WriteChanges(const_span<shared_ptr<PendingChange>> changes, int64_t writer_number, size_t& written) -> bool;
    auto LogChanges(const_span<shared_ptr<PendingChange>> changes) -> bool;
    void SettleChanges(size_t count) noexcept;
    void CountLoggedChanges();
    void ReportMissingRecords(const PendingChange& change, size_t count);
    void RecoverBackend();
    void FinishRecovery(uint64_t failures_before);
    auto IsLogRestored() const -> bool;
    auto ReplayPendingChanges() -> ReplayResult;
    auto CountCommittedPortions() const -> size_t;
    auto CountAppliedChanges(const_span<shared_ptr<PendingChange>> changes) const -> optional<size_t>;
    auto HasNewerOwner(const_span<shared_ptr<PendingChange>> changes, int64_t writer_number) const -> bool;
    auto FormatLogCommand(const PendingChange& change) const -> string;
    auto ParseLogCommand(string_view command) const -> shared_ptr<PendingChange>;
    void MarkBackendFailed(bool direct_change_lost) const;
    void FinishRecoveryLogCleanup();
    void RegisterDbRequests(size_t request_count) const;
    auto ResolveCollectionName(string_view collection_name) const -> hstring;
    void ValidateCollectionKey(hstring collection_name, const DataBaseKey& id) const;
    void StopRefused();
    void StartPanic(string_view message);

    ptr<DataBaseSettings> _settings;
    mutable mutex _stateLocker {};
    thread _commitThread {};
    mutable std::condition_variable_any _commitThreadSignal {};
    mutable std::condition_variable_any _commitThreadDoneSignal {};
    bool _commitThreadStopRequested FO_TSA_GUARDED_BY(_stateLocker) {};
    bool _commitThreadActive FO_TSA_GUARDED_BY(_stateLocker) {};
    bool _snapshotInProgress FO_TSA_GUARDED_BY(_stateLocker) {};
    std::condition_variable_any _snapshotDoneSignal {};
    deque<shared_ptr<PendingChange>> _pendingChanges FO_TSA_GUARDED_BY(_stateLocker) {};
    size_t _takenChanges FO_TSA_GUARDED_BY(_stateLocker) {}; // The front of the queue that the commit thread is writing
    uint64_t _lastSequence FO_TSA_GUARDED_BY(_stateLocker) {};
    uint64_t _clearGeneration FO_TSA_GUARDED_BY(_stateLocker) {};
    uint64_t _lastTicket FO_TSA_GUARDED_BY(_stateLocker) {};
    unordered_map<RecordName, vector<DirectChange>> _directChanges FO_TSA_GUARDED_BY(_stateLocker) {}; // In the order of the calls
    mutable unordered_map<RecordName, RecordState> _recordStates FO_TSA_GUARDED_BY(_stateLocker) {};
    mutable unordered_map<RecordName, int64_t> _recordMarks FO_TSA_GUARDED_BY(_stateLocker) {};
    unordered_map<hstring, uint64_t> _committedKeyChanges FO_TSA_GUARDED_BY(_stateLocker) {};
    int64_t _writerNumber FO_TSA_GUARDED_BY(_stateLocker) {};
    nanotime _commitStartTime FO_TSA_GUARDED_BY(_stateLocker) {};
    nanotime _queueWarningTime FO_TSA_GUARDED_BY(_stateLocker) {};
    size_t _loggedChanges FO_TSA_GUARDED_BY(_stateLocker) {};
    mutable std::atomic_bool _backendFailed {};
    mutable uint64_t _backendFailures FO_TSA_GUARDED_BY(_stateLocker) {}; // Grows with every failure
    mutable bool _directChangeLost FO_TSA_GUARDED_BY(_stateLocker) {}; // Its outcome is unknown, and it may still be on its way
    std::atomic_bool _refused {};
    std::atomic_bool _panicStarted {};
    bool _opLogEnabled {};
    bool _recoveryLogCleanupPending {};
    optional<DataBaseRecoveryLog> _pendingChangesLog {};
    optional<DataBaseRecoveryLog> _committedChangesLog {};
    size_t _pendingChangesPanicThreshold {};
    size_t _commitBatchSize {};
    size_t _queueWarningSize {};
    timespan _queueWarningAge {};
    timespan _panicShutdownTimeout {};
    timespan _reconnectRetryPeriod {};
    nanotime _reconnectRetryTime {};
    int32_t _failedReplays {};
    size_t _replayedChanges {}; // How far into the pending log the replays have got
    size_t _missingRecords {};
    nanotime _missingReportTime {};
    DataBasePanicCallback _panicCallback {};
    function<void()> _refusalCallback {};
    mutable mutex _dbRequestsMetricLocker {};
    mutable vector<DbRequestsPerMinuteBucket> _dbRequestsPerMinuteBuckets FO_TSA_GUARDED_BY(_dbRequestsMetricLocker) {vector<DbRequestsPerMinuteBucket>(60)};
    mutable std::atomic_size_t _dbRequestsPerMinute {};
    mutable std::atomic_size_t _dbRequestsTotal {};
    unordered_map<string, hstring> _collectionNames {};
    unordered_map<hstring, DataBaseKeyType> _collectionKeyTypes {};
};

auto GetDbKeyType(const DataBaseKey& key) noexcept -> DataBaseKeyType;

FO_END_NAMESPACE
