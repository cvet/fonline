// FOnline Engine
// SPDX-License-Identifier: MIT

#include "DataBase.h"

#include "DataBase-Json.h"
#include "DataBase-Memory.h"
#include "DataBase-Mongo.h"
#include "DataBase-SQLite.h"
#include "DataBaseSerialization.h"
#include "ImGuiStuff.h"

FO_DISABLE_WARNINGS_PUSH()
#include <json.hpp>
FO_DISABLE_WARNINGS_POP()

#include "WinApiUndef.inc"

FO_BEGIN_NAMESPACE

static constexpr std::chrono::milliseconds FAILED_BACKEND_POLL_INTERVAL {10};
static constexpr std::chrono::minutes REPORT_REPEAT_PERIOD {1};
// A storage that answers again, but gets no further with the replay this many times in a row, will not take the changes
static constexpr int32_t MAX_FAILED_REPLAYS {5};
static constexpr int32_t MAX_COUNTER_ATTEMPTS {1000};
static constexpr std::chrono::seconds REPLAY_PROGRESS_PERIOD {1};
// The first step of a replay looks for what a broken step has left in the storage, so a later version may not make it shorter
static constexpr size_t REPLAY_STEP_SIZE {256};
static constexpr string_view COUNTER_FIELD {"Value"};

static void ValidateFiniteAnyValue(const AnyData::Value& value);
static void ValidateDocument(const AnyData::Document& doc);
static void ValidateCondition(const AnyData::Document& expected);
static void AssignFields(AnyData::Document& target, const AnyData::Document& patch);
static auto DoesDocumentContain(const AnyData::Document& target, const AnyData::Document& patch) -> bool;
static auto IsSameValue(const AnyData::Value& left, const AnyData::Value& right) -> bool;
static auto IsDbKeyValueValid(const DataBaseKey& key) noexcept -> bool;
static auto DbKeyTypeName(DataBaseKeyType key_type) noexcept -> string_view;
static auto EncodeStorageDbKey(const DataBaseKey& key, DataBaseKeyType key_type, DataBaseStringKeyEscaping escaping) -> string;
static auto DecodeStorageDbKey(string_view key_str, DataBaseKeyType key_type, DataBaseStringKeyEscaping escaping) -> DataBaseKey;
static auto EncodeBackendDbKey(const DataBaseKey& key, DataBaseKeyType key_type, DataBaseStringKeyEscaping escaping) -> DataBaseKey;
static auto DecodeBackendDbKey(const DataBaseKey& key, DataBaseKeyType key_type, DataBaseStringKeyEscaping escaping) -> DataBaseKey;
static auto EncodeDbStringKey(string_view value, DataBaseStringKeyEscaping escaping) -> string;
static auto DecodeDbStringKey(string_view value, DataBaseStringKeyEscaping escaping) -> string;
static auto ShouldEscapeDbStringByte(uint8_t byte, DataBaseStringKeyEscaping escaping) noexcept -> bool;
static auto DecodeHexDigit(char ch) -> uint8_t;

DataBase::DataBase() = default;

DataBase::DataBase(DataBase&&) noexcept = default;

auto DataBase::operator=(DataBase&& other) noexcept -> DataBase&
{
    if (this != &other) {
        _impl = std::move(other._impl);
    }

    return *this;
}

DataBase::~DataBase() = default;

DataBase::DataBase(unique_ptr<DataBaseImpl> impl) :
    _impl {std::move(impl)}
{
    FO_VERIFY_AND_THROW(_impl, "Missing database backend state");
}

auto DataBase::InValidState() const noexcept -> bool
{
    FO_STRONG_ASSERT(_impl, "Database implementation is null");
    return _impl->InValidState();
}

auto DataBase::IsShared() const -> bool
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->IsShared();
}

auto DataBase::GetQueueState() const -> DataBaseQueueState
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->GetQueueState();
}

auto DataBase::GetDbRequestsPerMinute() const -> size_t
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->GetDbRequestsPerMinute();
}

auto DataBase::GetDbRequestsTotal() const -> size_t
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->GetDbRequestsTotal();
}

auto DataBase::GetWriterNumber() const -> int64_t
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->GetWriterNumber();
}

auto DataBase::GetRecordMark(hstring collection_name, const DataBaseKey& id) const -> int64_t
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->GetRecordMark(collection_name, id);
}

auto DataBase::GetKnownMark(hstring collection_name, const DataBaseKey& id) const -> int64_t
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->GetKnownMark(collection_name, id);
}

auto DataBase::GetOldWritesTime() const -> timespan
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->GetOldWritesTime();
}

auto DataBase::GetAllIds(hstring collection_name) const -> vector<DataBaseKey>
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->GetAllDocumentIds(collection_name);
}

auto DataBase::GetAllIntIds(hstring collection_name) const -> vector<ident_t>
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    auto key_type {_impl->GetCollectionKeyType(collection_name)};

    if (key_type != DataBaseKeyType::IntId) {
        throw DataBaseException("Invalid database collection key type", collection_name, DbKeyTypeName(DataBaseKeyType::IntId), DbKeyTypeName(key_type));
    }

    vector<ident_t> typed_ids {};

    for (const auto& id : GetAllIds(collection_name)) {
        typed_ids.emplace_back(std::get<ident_t>(id));
    }

    return typed_ids;
}

auto DataBase::GetAllStringIds(hstring collection_name) const -> vector<string>
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    auto key_type {_impl->GetCollectionKeyType(collection_name)};

    if (key_type != DataBaseKeyType::String) {
        throw DataBaseException("Invalid database collection key type", collection_name, DbKeyTypeName(DataBaseKeyType::String), DbKeyTypeName(key_type));
    }

    vector<string> typed_ids {};

    for (const auto& id : GetAllIds(collection_name)) {
        typed_ids.emplace_back(std::get<string>(id));
    }

    return typed_ids;
}

auto DataBase::Get(hstring collection_name, const DataBaseKey& id) const -> AnyData::Document
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->GetDocument(collection_name, id);
}

auto DataBase::GetMany(hstring collection_name, const vector<DataBaseKey>& ids) const -> vector<AnyData::Document>
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->GetDocuments(collection_name, ids);
}

auto DataBase::Valid(hstring collection_name, const DataBaseKey& id) const -> bool
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return !_impl->GetDocument(collection_name, id).Empty();
}

void DataBase::Insert(hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc)
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    _impl->Insert(collection_name, id, doc);
}

void DataBase::Update(hstring collection_name, const DataBaseKey& id, string_view key, const AnyData::Value& value)
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    _impl->Update(collection_name, id, key, value);
}

void DataBase::UpdateFields(hstring collection_name, const DataBaseKey& id, const AnyData::Document& changes)
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    _impl->UpdateFields(collection_name, id, changes);
}

void DataBase::Delete(hstring collection_name, const DataBaseKey& id)
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    _impl->Delete(collection_name, id);
}

auto DataBase::TryInsert(hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc, DataBaseChangeOrder order) -> bool
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->TryInsert(collection_name, id, doc, order);
}

auto DataBase::TryUpdate(hstring collection_name, const DataBaseKey& id, const AnyData::Document& expected, const AnyData::Document& changes, DataBaseChangeOrder order) -> bool
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->TryUpdate(collection_name, id, expected, changes, order);
}

auto DataBase::TryDelete(hstring collection_name, const DataBaseKey& id, const AnyData::Document& expected, DataBaseChangeOrder order) -> bool
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->TryDelete(collection_name, id, expected, order);
}

auto DataBase::CompareExchange(hstring collection_name, const DataBaseKey& id, string_view key, const AnyData::Value& expected, const AnyData::Value& desired, DataBaseChangeOrder order) -> bool
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->CompareExchange(collection_name, id, key, expected, desired, order);
}

auto DataBase::AdvanceCounter(hstring collection_name, const DataBaseKey& id, int64_t amount, int64_t min_value) -> int64_t
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->AdvanceCounter(collection_name, id, amount, min_value);
}

auto DataBase::RewindCounter(hstring collection_name, const DataBaseKey& id, int64_t last_taken, int64_t first_unused) -> bool
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->RewindCounter(collection_name, id, last_taken, first_unused);
}

void DataBase::SetRefusalCallback(function<void()> callback)
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    _impl->SetRefusalCallback(std::move(callback));
}

void DataBase::RaiseWriterNumber(int64_t number)
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    _impl->RaiseWriterNumber(number);
}

void DataBase::MarkRecords(hstring collection_name, const vector<DataBaseKey>& ids, int64_t mark)
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    _impl->MarkRecords(collection_name, ids, mark);
}

auto DataBase::InitializeOpLogs() -> bool
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->InitializeOpLogs();
}

void DataBase::RestorePendingChanges()
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    _impl->RestorePendingChanges();
}

void DataBase::StartCommitChanges()
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    _impl->StartCommitChanges();
}

auto DataBase::WaitCommitChanges() -> bool
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->WaitCommitChanges();
}

auto DataBase::CreateSnapshot() -> vector<uint8_t>
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->CreateSnapshot();
}

void DataBase::RestoreSnapshot(const_span<uint8_t> snapshot_data)
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    _impl->RestoreSnapshot(snapshot_data);
}

void DataBase::ClearChanges() noexcept
{
    FO_STRONG_ASSERT(_impl, "Database implementation is null");
    _impl->ClearChanges();
}

void DataBase::DrawGui()
{
    if (!InValidState()) {
        ImGui::TextColored(ImVec4 {1.0f, 0.4f, 0.4f, 1.0f}, "Database is in failed state");
        return;
    }

    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    _impl->DrawGui();
}

DataBaseImpl::DataBaseImpl(ptr<DataBaseSettings> db_settings, DataBasePanicCallback panic_callback) :
    _settings {db_settings},
    _opLogEnabled {_settings->DataBase.OpLogEnabled},
    _pendingChangesPanicThreshold {numeric_cast<size_t>(_settings->DataBase.PanicOpLogSizeThreshold)},
    _commitBatchSize {numeric_cast<size_t>(std::max(_settings->DataBase.CommitBatchSize, 1))},
    _queueWarningSize {numeric_cast<size_t>(std::max(_settings->DataBase.QueueWarningSize, 0))},
    _queueWarningAge {std::chrono::milliseconds {std::max(_settings->DataBase.QueueWarningAge, 0)}},
    _panicShutdownTimeout {std::chrono::milliseconds {_settings->DataBase.PanicShutdownTimeout}},
    _reconnectRetryPeriod {std::chrono::milliseconds {std::max(_settings->DataBase.ReconnectRetryPeriod, 1)}},
    _panicCallback {std::move(panic_callback)}
{
}

auto DataBaseImpl::InValidState() const noexcept -> bool
{
    return !_backendFailed.load(std::memory_order_relaxed) && !_refused.load(std::memory_order_relaxed) && !_panicStarted.load(std::memory_order_relaxed);
}

auto DataBaseImpl::GetQueueState() const -> DataBaseQueueState
{
    scoped_lock locker {_stateLocker};
    return MeasureQueue(nanotime::now());
}

auto DataBaseImpl::GetDbRequestsPerMinute() const -> size_t
{
    return _dbRequestsPerMinute.load(std::memory_order_relaxed);
}

// Monotonic, unlike the sliding per-minute window, whose old buckets age out between two reads of a slow caller
auto DataBaseImpl::GetDbRequestsTotal() const -> size_t
{
    return _dbRequestsTotal.load(std::memory_order_relaxed);
}

auto DataBaseImpl::GetWriterNumber() const -> int64_t
{
    scoped_lock locker {_stateLocker};
    return _writerNumber;
}

auto DataBaseImpl::GetRecordMark(hstring collection_name, const DataBaseKey& id) const -> int64_t
{
    FO_TRACE_ZONE(Database);

    ValidateCollectionKey(collection_name, id);

    if (!InValidState()) {
        throw DataBaseException("Database backend is in failed state");
    }

    return ReadRecords(collection_name, {id}).front().Mark;
}

auto DataBaseImpl::GetKnownMark(hstring collection_name, const DataBaseKey& id) const -> int64_t
{
    ValidateCollectionKey(collection_name, id);

    scoped_lock locker {_stateLocker};
    return GetKnownMark({collection_name, id});
}

auto DataBaseImpl::GetCollectionKeyType(hstring collection_name) const -> DataBaseKeyType
{
    auto it {_collectionKeyTypes.find(collection_name)};

    if (it == _collectionKeyTypes.end()) {
        throw DataBaseException("Unknown database collection", collection_name);
    }

    return it->second;
}

auto DataBaseImpl::GetAllDocumentIds(hstring collection_name) const -> vector<DataBaseKey>
{
    FO_TRACE_ZONE(Database);

    auto key_type {GetCollectionKeyType(collection_name)};
    auto key_escaping {GetStringKeyEscaping()};

    // Keys the commit thread added or removed while the backend was listed are listed again, so the result is the
    // stored key set with the still-pending inserts and deletes laid over it, the same view document reads give
    while (true) {
        uint64_t committed_before {0};

        {
            scoped_lock locker {_stateLocker};

            auto it {_committedKeyChanges.find(collection_name)};
            committed_before = it != _committedKeyChanges.end() ? it->second : 0;
        }

        // A failed backend lacks the changes that were moved from the queue to the pending log
        if (!InValidState()) {
            throw DataBaseException("Database backend is in failed state");
        }

        auto ids {GetAllRecordIds(collection_name)};

        for (auto& id : ids) {
            id = DecodeBackendDbKey(id, key_type, key_escaping);

            if (GetDbKeyType(id) != key_type) {
                throw DataBaseException("Database collection returned invalid key type", collection_name, id, DbKeyTypeName(key_type));
            }
        }

        scoped_lock locker {_stateLocker};

        auto committed_it {_committedKeyChanges.find(collection_name)};
        uint64_t committed_after {committed_it != _committedKeyChanges.end() ? committed_it->second : 0};

        if (committed_after != committed_before) {
            continue;
        }

        unordered_set<DataBaseKey> present {ids.begin(), ids.end()};
        vector<DataBaseKey> inserted {};

        for (const auto& change : _pendingChanges) {
            if (change->CollectionName != collection_name) {
                continue;
            }

            if (change->Type == DataBaseChangeType::Insert) {
                if (present.emplace(change->RecordId).second) {
                    inserted.emplace_back(change->RecordId);
                }
            }
            else if (change->Type == DataBaseChangeType::Delete) {
                present.erase(change->RecordId);
            }
        }

        vector<DataBaseKey> result {};
        result.reserve(present.size());

        auto take_present {[&](vector<DataBaseKey>& source) {
            for (auto& id : source) {
                if (present.erase(id) != 0) {
                    result.emplace_back(std::move(id));
                }
            }
        }};

        take_present(ids);
        take_present(inserted);
        return result;
    }
}

auto DataBaseImpl::GetDocument(hstring collection_name, const DataBaseKey& id) const -> AnyData::Document
{
    auto docs {GetDocuments(collection_name, {id})};
    FO_VERIFY_AND_THROW(docs.size() == 1, "Database returned a different number of documents than requested", collection_name, id, docs.size());
    return std::move(docs.front());
}

auto DataBaseImpl::GetDocuments(hstring collection_name, const vector<DataBaseKey>& ids) const -> vector<AnyData::Document>
{
    FO_TRACE_ZONE(Database);

    vector<AnyData::Document> docs {vector<AnyData::Document>(ids.size())};

    if (ids.empty()) {
        return docs;
    }

    unordered_map<DataBaseKey, size_t> unique_index_by_id {};
    vector<DataBaseKey> unique_ids {};
    vector<size_t> doc_unique_index {};
    doc_unique_index.reserve(ids.size());

    for (const auto& id : ids) {
        auto [it, inserted] {unique_index_by_id.emplace(id, unique_ids.size())};

        if (inserted) {
            ValidateCollectionKey(collection_name, id);
            unique_ids.emplace_back(id);
        }

        doc_unique_index.emplace_back(it->second);
    }

    {
        scoped_lock locker {_stateLocker};

        for (const auto& id : unique_ids) {
            _recordStates[{collection_name, id}].Users++;
        }
    }

    auto release_records {scope_exit([&]() noexcept {
        safe_call([&]() {
            scoped_lock locker {_stateLocker};

            for (const auto& id : unique_ids) {
                ReleaseRecord({collection_name, id});
            }
        });
    })};

    vector<AnyData::Document> unique_docs {vector<AnyData::Document>(unique_ids.size())};
    vector<size_t> pending_indices {vector<size_t>(unique_ids.size())};
    std::iota(pending_indices.begin(), pending_indices.end(), size_t {0});

    // A record changed in the storage while it was being read has a new generation and is read again, so every
    // returned document is the stored one with the still-queued changes laid over it
    while (!pending_indices.empty()) {
        vector<DataBaseKey> request_ids {vec_transform(pending_indices, [&](size_t index) -> DataBaseKey { return unique_ids[index]; })};
        vector<uint64_t> expected_generations {};
        expected_generations.reserve(pending_indices.size());

        {
            scoped_lock locker {_stateLocker};

            for (const auto& id : request_ids) {
                expected_generations.emplace_back(_recordStates.at({collection_name, id}).Generation);
            }
        }

        // A failed backend lacks the changes that were moved from the queue to the pending log
        if (!InValidState()) {
            throw DataBaseException("Database backend is in failed state");
        }

        auto records {ReadRecords(collection_name, request_ids)};
        vector<size_t> retry_indices {};
        vector<uint8_t> read_completed {vector<uint8_t>(request_ids.size())};
        vector<vector<shared_ptr<PendingChange>>> queued_changes {vector<vector<shared_ptr<PendingChange>>>(request_ids.size())};

        {
            scoped_lock locker {_stateLocker};

            for (size_t i {0}; i < request_ids.size(); i++) {
                const auto& state {_recordStates.at({collection_name, request_ids[i]})};

                if (state.Generation != expected_generations[i]) {
                    retry_indices.emplace_back(pending_indices[i]);
                    continue;
                }

                read_completed[i] = 1;

                for (uint64_t sequence {state.FirstChange}; sequence != 0; sequence = queued_changes[i].back()->NextOfRecord) {
                    queued_changes[i].emplace_back(_pendingChanges[GetChangeIndex(sequence)]);
                }
            }
        }

        for (size_t i {0}; i < request_ids.size(); i++) {
            if (read_completed[i] == 0) {
                continue;
            }

            AnyData::Document doc {std::move(records[i].Doc)};

            for (const auto& change : queued_changes[i]) {
                if (change->Type == DataBaseChangeType::Insert) {
                    doc = change->Doc.Copy();
                }
                else if (change->Type == DataBaseChangeType::Update) {
                    AssignFields(doc, change->Doc);
                }
                else {
                    doc = {};
                }
            }

            unique_docs[pending_indices[i]] = std::move(doc);
        }

        pending_indices = std::move(retry_indices);
    }

    vector<size_t> first_doc_position {vector<size_t>(unique_ids.size(), ids.size())};

    for (size_t i {0}; i < ids.size(); i++) {
        size_t index {doc_unique_index[i]};

        if (first_doc_position[index] == ids.size()) {
            docs[i] = std::move(unique_docs[index]);
            first_doc_position[index] = i;
        }
        else {
            docs[i] = docs[first_doc_position[index]].Copy();
        }
    }

    return docs;
}

void DataBaseImpl::InitializeCollections(const DataBaseCollectionSchemas& collection_schemas)
{
    FO_TRACE_ZONE(Database);

    for (const auto& [collection_name, key_type] : collection_schemas) {
        FO_VERIFY_AND_THROW(!_collectionNames.contains(collection_name.as_str()), "Database collection name is already registered", collection_name, key_type);
        _collectionNames.emplace(collection_name.as_str(), collection_name);
        _collectionKeyTypes.emplace(collection_name, key_type);
        EnsureCollection(collection_name, key_type);
    }
}

auto DataBaseImpl::InitializeOpLogs() -> bool
{
    FO_TRACE_ZONE(Database);

    if (!_opLogEnabled) {
        return false;
    }

    {
        scoped_lock locker {_stateLocker};
        FO_VERIFY_AND_THROW(!_commitThreadActive, "Recovery log has to be opened before commits start", _settings->DataBase.OpLogPath);
    }

    if (_settings->DataBase.OpLogPath.empty()) {
        throw DataBaseException("Empty oplog path in settings");
    }

    string pending_path {fs::make_writable_path(_settings->Common.UserWritablePath, _settings->DataBase.OpLogPath)};
    string committed_path {strex(pending_path).replace(".oplog", "-committed.oplog").str()};
    string dir {strex(pending_path).extract_dir().str()};

    if (!dir.empty() && !fs::create_directories(dir)) {
        throw DataBaseException("Oplog directory can't be created", dir);
    }

    // A start that goes on nevertheless finds no log to restore, and an operator can take the files
    auto close_logs {scope_fail([this]() noexcept {
        _pendingChangesLog.reset();
        _committedChangesLog.reset();
    })};

    _pendingChangesLog.emplace(std::move(pending_path));
    _committedChangesLog.emplace(std::move(committed_path));

    // A command nobody can replay has to stop the start before anything is written
    for (const auto& portion : _pendingChangesLog->GetPortions()) {
        for (const auto& command : portion) {
            (void)ParseLogCommand(command);
        }
    }

    // After an interrupted cleanup only the progress is left, and the storage has everything. Files that contradict each
    // other stop the start as well, because nobody can tell what the storage lacks
    auto pending_portions {_pendingChangesLog->GetPortions()};
    bool has_changes {!pending_portions.empty() && CountCommittedPortions() < pending_portions.size()};

    CountLoggedChanges();

    return has_changes;
}

void DataBaseImpl::RestorePendingChanges()
{
    FO_TRACE_ZONE(Database);

    if (!_opLogEnabled) {
        return;
    }

    uint64_t failures_before {0};

    {
        scoped_lock locker {_stateLocker};
        FO_VERIFY_AND_THROW(!_commitThreadActive, "Recovery log has to be restored before commits start", _settings->DataBase.OpLogPath);

        failures_before = _backendFailures;
    }

    FO_VERIFY_AND_THROW(_pendingChangesLog && _committedChangesLog, "Recovery log has to be opened before its changes are restored", _settings->DataBase.OpLogPath);

    // The storage may still lose what it has got before the crash, and the replay would take that for saved. A request of
    // this start may have failed as well, and only the storage can tell that it is back
    if ((_pendingChangesLog->GetCommandsCount() != 0 || _backendFailed) && !TryReconnect()) {
        throw DataBaseException("Storage is not ready to take pending database changes", _settings->DataBase.OpLogPath);
    }

    switch (ReplayPendingChanges()) {
    case ReplayResult::Restored:
        break;
    case ReplayResult::StorageFailed:
        throw DataBaseException("Storage failed while pending database changes were restored", _settings->DataBase.OpLogPath);
    case ReplayResult::Refused:
        throw DataBaseException("Storage refused pending database changes, their records have a newer owner", _settings->DataBase.OpLogPath);
    }

    FinishRecovery(failures_before);
}

void DataBaseImpl::Insert(hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc)
{
    FO_TRACE_ZONE(Database);

    if (doc.Empty()) {
        throw DataBaseException("Cannot insert empty document");
    }

    EnqueueChange(DataBaseChangeType::Insert, collection_name, id, doc.Copy());
}

void DataBaseImpl::Update(hstring collection_name, const DataBaseKey& id, string_view key, const AnyData::Value& value)
{
    AnyData::Document changes {};
    changes.Assign(string(key), value.Copy());

    EnqueueChange(DataBaseChangeType::Update, collection_name, id, std::move(changes));
}

void DataBaseImpl::UpdateFields(hstring collection_name, const DataBaseKey& id, const AnyData::Document& changes)
{
    FO_TRACE_ZONE(Database);

    if (changes.Empty()) {
        throw DataBaseException("Cannot update with empty document");
    }

    EnqueueChange(DataBaseChangeType::Update, collection_name, id, changes.Copy());
}

void DataBaseImpl::Delete(hstring collection_name, const DataBaseKey& id)
{
    FO_TRACE_ZONE(Database);

    EnqueueChange(DataBaseChangeType::Delete, collection_name, id, {});
}

auto DataBaseImpl::TryInsert(hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc, DataBaseChangeOrder order) -> bool
{
    FO_TRACE_ZONE(Database);

    if (doc.Empty()) {
        throw DataBaseException("Cannot insert empty document");
    }

    return ChangeDirectly(DataBaseChangeType::Insert, collection_name, id, doc, {}, order);
}

auto DataBaseImpl::TryUpdate(hstring collection_name, const DataBaseKey& id, const AnyData::Document& expected, const AnyData::Document& changes, DataBaseChangeOrder order) -> bool
{
    FO_TRACE_ZONE(Database);

    if (changes.Empty()) {
        throw DataBaseException("Cannot update with empty document");
    }

    return ChangeDirectly(DataBaseChangeType::Update, collection_name, id, changes, expected, order);
}

auto DataBaseImpl::TryDelete(hstring collection_name, const DataBaseKey& id, const AnyData::Document& expected, DataBaseChangeOrder order) -> bool
{
    FO_TRACE_ZONE(Database);

    return ChangeDirectly(DataBaseChangeType::Delete, collection_name, id, {}, expected, order);
}

auto DataBaseImpl::CompareExchange(hstring collection_name, const DataBaseKey& id, string_view key, const AnyData::Value& expected, const AnyData::Value& desired, DataBaseChangeOrder order) -> bool
{
    AnyData::Document expected_fields {};
    expected_fields.Assign(string(key), expected.Copy());
    AnyData::Document changes {};
    changes.Assign(string(key), desired.Copy());

    return TryUpdate(collection_name, id, expected_fields, changes, order);
}

auto DataBaseImpl::AdvanceCounter(hstring collection_name, const DataBaseKey& id, int64_t amount, int64_t min_value) -> int64_t
{
    FO_TRACE_ZONE(Database);

    if (amount <= 0) {
        throw DataBaseException("Database counter can only grow", collection_name, id, amount);
    }

    ValidateCollectionKey(collection_name, id);

    vector<DataBaseKey> ids {id};
    bool keys_changed {false};
    auto direct_change {RegisterDirectChange(collection_name, ids)};
    auto finish_change {scope_exit([&]() noexcept { FinishDirectChange(collection_name, ids, direct_change, keys_changed); })};
    WaitDirectChangeTurn(collection_name, ids, direct_change, DataBaseChangeOrder::PastQueue);

    // The other threads wait for this turn to end, so an attempt fails only when another process gets in between
    for (int32_t attempt {0}; attempt < MAX_COUNTER_ATTEMPTS; attempt++) {
        auto counter {std::move(ReadRecords(collection_name, ids).front().Doc)};
        AnyData::Document changes {};

        if (counter.Empty()) {
            changes.Assign(string(COUNTER_FIELD), checked_add(min_value, amount));

            if (ChangeRecordIf(DataBaseChangeType::Insert, collection_name, id, changes, {}, keys_changed)) {
                return min_value;
            }

            continue;
        }

        FO_VERIFY_AND_THROW(counter.Contains(COUNTER_FIELD) && counter[string(COUNTER_FIELD)].Type() == AnyData::ValueType::Int64, "Database counter record has no numeric value", collection_name, id);
        int64_t stored_value {counter[string(COUNTER_FIELD)].AsInt64()};
        int64_t last_taken {std::max(stored_value, min_value)};
        AnyData::Document expected {};
        expected.Assign(string(COUNTER_FIELD), stored_value);
        changes.Assign(string(COUNTER_FIELD), checked_add(last_taken, amount));

        if (ChangeRecordIf(DataBaseChangeType::Update, collection_name, id, changes, expected, keys_changed)) {
            return last_taken;
        }
    }

    throw DataBaseException("Database counter stays contended", collection_name, id, MAX_COUNTER_ATTEMPTS);
}

auto DataBaseImpl::RewindCounter(hstring collection_name, const DataBaseKey& id, int64_t last_taken, int64_t first_unused) -> bool
{
    FO_TRACE_ZONE(Database);

    if (first_unused > last_taken + 1) {
        throw DataBaseException("Database counter gives back numbers that it has not given out", collection_name, id, last_taken, first_unused);
    }

    return CompareExchange(collection_name, id, COUNTER_FIELD, last_taken, first_unused - 1, DataBaseChangeOrder::PastQueue);
}

void DataBaseImpl::SetRefusalCallback(function<void()> callback)
{
    scoped_lock locker {_stateLocker};

    FO_VERIFY_AND_THROW(!_commitThreadActive, "Refusal callback has to be set before commits start");
    _refusalCallback = std::move(callback);
}

void DataBaseImpl::RaiseWriterNumber(int64_t number)
{
    scoped_lock locker {_stateLocker};

    _writerNumber = std::max(_writerNumber, number);
}

void DataBaseImpl::MarkRecords(hstring collection_name, const vector<DataBaseKey>& ids, int64_t mark)
{
    FO_TRACE_ZONE(Database);

    if (mark <= 0) {
        throw DataBaseException("Record mark has to be positive", collection_name, mark);
    }
    if (ids.empty()) {
        return;
    }

    vector<DataBaseKey> storage_ids {};
    storage_ids.reserve(ids.size());

    for (const auto& id : ids) {
        ValidateCollectionKey(collection_name, id);
        storage_ids.emplace_back(EncodeBackendDbKey(id, GetCollectionKeyType(collection_name), GetStringKeyEscaping()));
    }

    auto direct_change {RegisterDirectChange(collection_name, ids)};
    auto finish_change {scope_exit([&]() noexcept { FinishDirectChange(collection_name, ids, direct_change, false); })};
    WaitDirectChangeTurn(collection_name, ids, direct_change, DataBaseChangeOrder::PastQueue);

    try {
        WriteMarks(collection_name, storage_ids, mark);
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
        MarkBackendFailed(true);
        throw DataBaseException("Database backend failed to mark records", collection_name, ids.size(), ex.what());
    }

    RegisterDbRequests(1);

    scoped_lock locker {_stateLocker};

    for (const auto& id : ids) {
        auto& known_mark {_recordMarks[{collection_name, id}]};
        known_mark = std::max(known_mark, mark);
    }
}

void DataBaseImpl::StartCommitChanges()
{
    {
        scoped_lock locker {_stateLocker};

        if (!_commitThreadActive) {
            // What an earlier run has left goes before the first change of this one, and a failure needs an open log
            FO_VERIFY_AND_THROW(IsLogRestored(), "Recovery log has to be restored before commits start", _settings->DataBase.OpLogPath);

            _commitThreadActive = true;
            _commitStartTime = nanotime::now();
        }
    }

    _commitThreadSignal.notify_one();
}

auto DataBaseImpl::WaitCommitChanges() -> bool
{
    FO_TRACE_ZONE(Database);

    unique_lock locker {_stateLocker};

    uint64_t last_change {_lastSequence};
    uint64_t clear_generation {_clearGeneration};

    while (_commitThreadActive && InValidState() && _clearGeneration == clear_generation && HasChangesUpTo(last_change)) {
        OnWaitForChanges();
        _commitThreadDoneSignal.wait(locker);
    }

    return InValidState() && _clearGeneration == clear_generation && !HasChangesUpTo(last_change);
}

auto DataBaseImpl::CreateSnapshot() -> vector<uint8_t>
{
    FO_TRACE_ZONE(Database);

    {
        unique_lock locker {_stateLocker};

        // Another snapshot may begin while this one waits for the queue
        while (_snapshotInProgress || !_pendingChanges.empty() || !_directChanges.empty()) {
            if (_snapshotInProgress) {
                _snapshotDoneSignal.wait(locker);
                continue;
            }

            if (!_commitThreadActive) {
                throw DataBaseException("Database snapshot requires an active commit thread");
            }
            if (!InValidState()) {
                throw DataBaseException("Database snapshot cannot drain a failed backend");
            }

            _commitThreadDoneSignal.wait(locker);
        }

        if (!_commitThreadActive) {
            throw DataBaseException("Database snapshot requires an active commit thread");
        }
        if (!InValidState()) {
            throw DataBaseException("Database snapshot requires a valid backend");
        }

        _snapshotInProgress = true;
    }

    auto finish_snapshot {scope_exit([this]() noexcept { FinishSnapshot(); })};

    return CreateSnapshotData();
}

void DataBaseImpl::RestoreSnapshot(const_span<uint8_t> snapshot_data)
{
    FO_TRACE_ZONE(Database);

    if (snapshot_data.empty()) {
        throw DataBaseException("Database snapshot data is empty");
    }

    {
        unique_lock locker {_stateLocker};

        while (_snapshotInProgress || !_directChanges.empty()) {
            if (_snapshotInProgress) {
                _snapshotDoneSignal.wait(locker);
            }
            else {
                _commitThreadDoneSignal.wait(locker);
            }
        }

        if (!_pendingChanges.empty()) {
            throw DataBaseException("Database snapshot restore requires a drained commit queue", _pendingChanges.size());
        }
        if (!InValidState()) {
            throw DataBaseException("Database snapshot restore requires a valid backend");
        }
        // The changes in the log belong to the world that is replaced. After the start the log belongs to the commits
        if (!_commitThreadActive && !IsLogRestored()) {
            throw DataBaseException("Database snapshot restore requires a restored recovery log", _settings->DataBase.OpLogPath);
        }

        _snapshotInProgress = true;
        _recordMarks.clear();
    }

    auto finish_restore {scope_exit([this]() noexcept { FinishSnapshot(); })};

    RestoreSnapshotData(snapshot_data);

    // The snapshot can come from a server without some of the collections
    for (const auto& [collection_name, key_type] : _collectionKeyTypes) {
        EnsureCollection(collection_name, key_type);
    }
}

void DataBaseImpl::FinishSnapshot() noexcept
{
    {
        scoped_lock locker {_stateLocker};

        _snapshotInProgress = false;
    }

    _snapshotDoneSignal.notify_all();
}

void DataBaseImpl::ClearChanges() noexcept
{
    {
        scoped_lock locker {_stateLocker};

        if (_pendingChanges.size() == _takenChanges) {
            return;
        }

        // The front of the queue is already on its way to the storage, so it stays
        _lastSequence -= _pendingChanges.size() - _takenChanges;

        while (_pendingChanges.size() > _takenChanges) {
            _pendingChanges.pop_back();
        }

        _clearGeneration++;

        for (auto it {_recordStates.begin()}; it != _recordStates.end();) {
            it->second.FirstChange = 0;
            it->second.LastChange = 0;
            it = it->second.Users == 0 ? _recordStates.erase(it) : std::next(it);
        }

        for (auto& change : _pendingChanges) {
            change->NextOfRecord = 0;
            LinkChange(change);
        }

        // The next queued changes repeat the dropped sequences, and they still go after the changes past the queue
        for (auto& direct_changes : _directChanges | std::views::values) {
            for (auto& direct_change : direct_changes) {
                direct_change.LastQueued = std::min(direct_change.LastQueued, _lastSequence);
            }
        }
    }

    _commitThreadDoneSignal.notify_all();
}

void DataBaseImpl::DrawGui()
{
    constexpr ImGuiTableFlags TABLE_FLAGS {ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_SizingStretchProp};

    auto info_row {[](string_view key, string_view value) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGuiTextUnformatted(key);
        ImGui::TableSetColumnIndex(1);
        ImGuiTextUnformatted(value);
    }};

    auto queue_state {GetQueueState()};
    bool commit_thread_active {false};

    {
        scoped_lock locker {_stateLocker};

        commit_thread_active = _commitThreadActive;
    }

    if (ImGui::BeginTable("##DbSummary", 2, TABLE_FLAGS)) {
        ImGui::TableSetupColumn("Property", ImGuiTableColumnFlags_WidthFixed, 220.0f);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

        info_row("Valid state", strex("{}", InValidState()).str());
        info_row("Backend failed", strex("{}", _backendFailed.load()).str());
        info_row("Refused by newer owner", strex("{}", _refused.load()).str());
        info_row("Panic started", strex("{}", _panicStarted.load()).str());
        info_row("Op log enabled", strex("{}", _opLogEnabled).str());
        info_row("Commit thread active", strex("{}", commit_thread_active).str());
        info_row("Queued changes", strex("{}", queue_state.PendingChanges).str());
        info_row("Oldest queued change age", strex("{}", queue_state.OldestChangeAge).str());
        info_row("Writer number", strex("{}", GetWriterNumber()).str());
        info_row("Pending changes panic threshold", strex("{}", _pendingChangesPanicThreshold).str());
        info_row("DB requests per minute", strex("{}", GetDbRequestsPerMinute()).str());
        info_row("Collections", strex("{}", _collectionKeyTypes.size()).str());

        if (_pendingChangesLog) {
            info_row("Pending changes log path", _pendingChangesLog->GetPath());
            info_row("Pending changes log commands", strex("{}", _pendingChangesLog->GetCommandsCount()).str());
            info_row("Pending changes log size", strex("{}", _pendingChangesLog->GetTextSize()).str());
        }

        if (_committedChangesLog) {
            info_row("Committed changes log path", _committedChangesLog->GetPath());
            info_row("Committed changes log commands", strex("{}", _committedChangesLog->GetCommandsCount()).str());
            info_row("Committed changes log size", strex("{}", _committedChangesLog->GetTextSize()).str());
        }

        ImGui::EndTable();
    }

    if (!_collectionKeyTypes.empty()) {
        string collections_label {strex("Collections ({})", _collectionKeyTypes.size()).str()};
        auto collections_label_cstr {make_ptr(collections_label.c_str())};

        if (ImGui::TreeNode(collections_label_cstr.get())) {
            if (ImGui::BeginTable("##DbCollections", 2, TABLE_FLAGS)) {
                ImGui::TableSetupColumn("Collection", ImGuiTableColumnFlags_WidthFixed, 220.0f);
                ImGui::TableSetupColumn("Key type", ImGuiTableColumnFlags_WidthStretch);

                for (const auto& [collection_name, key_type] : _collectionKeyTypes) {
                    string_view key_type_str {key_type == DataBaseKeyType::IntId ? "IntId" : "String"};
                    info_row(collection_name, key_type_str);
                }

                ImGui::EndTable();
            }

            ImGui::TreePop();
        }
    }
}

void DataBaseImpl::StartCommitThread()
{
    FO_VERIFY_AND_THROW(!_commitThread.joinable(), "Commit thread joinable is already set");

    {
        scoped_lock locker {_stateLocker};

        _commitThreadStopRequested = false;
    }

    _commitThread = run_thread("DataBaseCommitter", [this] { CommitThreadEntry(); });
}

void DataBaseImpl::StopCommitThread() noexcept
{
    FO_TRACE_ZONE(Database);

    try {
        FO_VERIFY_AND_THROW(_commitThread.joinable(), "Commit thread is not joinable");

        {
            scoped_lock locker {_stateLocker};

            _commitThreadStopRequested = true;
        }

        _commitThreadSignal.notify_one();
        _commitThread.join();
        _commitThread = {};
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }
}

auto DataBaseImpl::CreateSnapshotData() -> vector<uint8_t>
{
    throw DataBaseException("Database backend does not support snapshots");
}

void DataBaseImpl::RestoreSnapshotData(const_span<uint8_t> snapshot_data)
{
    throw DataBaseException("Database backend does not support snapshots", snapshot_data.size());
}

auto DataBaseImpl::GetDocumentMark(const AnyData::Document& record) -> int64_t
{
    return record.Contains(DATABASE_MARK_FIELD) ? record[string(DATABASE_MARK_FIELD)].AsInt64() : 0;
}

// Returns false when the record needs no change
auto DataBaseImpl::RaiseDocumentMark(AnyData::Document& record, int64_t mark) -> bool
{
    if (record.Empty() || GetDocumentMark(record) >= mark) {
        return false;
    }

    record.Assign(string(DATABASE_MARK_FIELD), mark);
    return true;
}

// Returns false when the call that writes the records has to stop
auto DataBaseImpl::ApplyWrite(AnyData::Document& record, const DataBaseWrite& write, int64_t writer_number, DataBaseWriteResult& result) -> bool
{
    if (GetDocumentMark(record) > writer_number) {
        result.Refused = true;
        return false;
    }

    if (write.Type == DataBaseChangeType::Insert) {
        if (!record.Empty()) {
            throw DataBaseException("Inserted database record already exists", write.CollectionName, write.RecordId);
        }

        record = write.Doc->Copy();
        RaiseDocumentMark(record, write.KnownMark);
    }
    else if (record.Empty()) {
        result.Applied++;
        result.Missing++;
        return false;
    }
    else if (write.Type == DataBaseChangeType::Update) {
        AssignFields(record, *write.Doc);
    }
    else {
        record = {};
    }

    result.Applied++;
    return true;
}

auto DataBaseImpl::ApplyWriteIf(AnyData::Document& record, const DataBaseWrite& write, const AnyData::Document& expected, int64_t writer_number) -> DataBaseConditionResult
{
    bool matched {write.Type == DataBaseChangeType::Insert ? record.Empty() : !record.Empty() && DoesDocumentContain(record, expected)};

    if (!matched) {
        return DataBaseConditionResult::Mismatch;
    }

    DataBaseWriteResult result {};
    (void)ApplyWrite(record, write, writer_number, result);

    return result.Refused ? DataBaseConditionResult::Refused : DataBaseConditionResult::Applied;
}

DataBaseQueueState DataBaseImpl::MeasureQueue(nanotime now) const
{
    DataBaseQueueState state {.PendingChanges = _pendingChanges.size(), .LoggedChanges = _loggedChanges};

    // Before the commits start, the queue waits on purpose
    if (_commitThreadActive && !_pendingChanges.empty()) {
        state.OldestChangeAge = now - std::max(_pendingChanges.front()->QueuedTime, _commitStartTime);
    }

    return state;
}

// Returns what to log when the queue becomes too long or gets back to normal
optional<DataBaseImpl::QueueNotice> DataBaseImpl::CheckQueueLoad(nanotime now)
{
    if (!_commitThreadActive) {
        return std::nullopt;
    }

    auto state {MeasureQueue(now)};
    bool too_long {_queueWarningSize != 0 && state.PendingChanges >= _queueWarningSize};
    bool too_old {_queueWarningAge && state.OldestChangeAge >= _queueWarningAge};

    if (too_long || too_old) {
        if (_queueWarningTime && now - _queueWarningTime < REPORT_REPEAT_PERIOD) {
            return std::nullopt;
        }

        _queueWarningTime = now;
        return QueueNotice {.Type = logging::type::warning, .Text = strex("Database falls behind the server: {} changes are queued, the oldest one waits for {}, the recovery log has {} more", state.PendingChanges, state.OldestChangeAge, state.LoggedChanges).str()};
    }

    // Half of the limits, so a queue that stays near one of them does not flood the log
    bool still_long {_queueWarningSize != 0 && state.PendingChanges > _queueWarningSize / 2};
    bool still_old {_queueWarningAge && state.OldestChangeAge + state.OldestChangeAge > _queueWarningAge};

    if (!_queueWarningTime || still_long || still_old) {
        return std::nullopt;
    }

    // The queue of a failed storage gets short because the recovery log takes it
    if (_backendFailed || state.LoggedChanges != 0) {
        return std::nullopt;
    }

    _queueWarningTime = {};
    return QueueNotice {.Type = logging::type::info, .Text = strex("Database has caught up with the server: {} changes are queued", state.PendingChanges).str()};
}

void DataBaseImpl::LogQueueNotice(const optional<QueueNotice>& notice)
{
    if (notice.has_value()) {
        logging::write(notice->Type, "{}", notice->Text);
    }
}

auto DataBaseImpl::ReadRecords(hstring collection_name, const vector<DataBaseKey>& ids) const -> vector<StoredRecord>
{
    FO_TRACE_ZONE(Database);

    auto key_type {GetCollectionKeyType(collection_name)};
    vector<DataBaseKey> storage_ids {vec_transform(ids, [&](const DataBaseKey& id) -> DataBaseKey { return EncodeBackendDbKey(id, key_type, GetStringKeyEscaping()); })};
    vector<AnyData::Document> docs {};

    try {
        docs = GetRecords(collection_name, storage_ids);
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
        MarkBackendFailed(false);
        throw DataBaseException("Database backend failed to get document", ex.what());
    }

    FO_VERIFY_AND_THROW(docs.size() == ids.size(), "Database backend returned a different number of documents than requested", collection_name, ids.size(), docs.size());
    RegisterDbRequests(1);

    vector<StoredRecord> records {};
    records.reserve(docs.size());
    bool has_marks {false};

    for (auto& doc : docs) {
        int64_t mark {GetDocumentMark(doc)};

        if (mark != 0) {
            doc.Erase(string(DATABASE_MARK_FIELD));
            has_marks = true;
        }

        records.emplace_back(StoredRecord {.Doc = std::move(doc), .Mark = mark});
    }

    if (has_marks) {
        scoped_lock locker {_stateLocker};

        for (size_t i {0}; i < ids.size(); i++) {
            if (records[i].Mark != 0) {
                auto& known_mark {_recordMarks[{collection_name, ids[i]}]};
                known_mark = std::max(known_mark, records[i].Mark);
            }
        }
    }

    return records;
}

void DataBaseImpl::EnqueueChange(DataBaseChangeType type, hstring collection_name, const DataBaseKey& id, AnyData::Document doc)
{
    ValidateDocument(doc);
    ValidateCollectionKey(collection_name, id);

    auto change {safe_alloc::make_shared<PendingChange>()};
    change->Type = type;
    change->CollectionName = collection_name;
    change->RecordId = id;
    change->Doc = std::move(doc);

    optional<QueueNotice> queue_notice {};

    {
        unique_lock locker {_stateLocker};

        while (_snapshotInProgress) {
            _snapshotDoneSignal.wait(locker);
        }

        change->QueuedTime = nanotime::now();
        change->Sequence = ++_lastSequence;
        LinkChange(change);
        _pendingChanges.emplace_back(change);
        queue_notice = CheckQueueLoad(change->QueuedTime);
    }

    _commitThreadSignal.notify_one();
    LogQueueNotice(queue_notice);
}

void DataBaseImpl::LinkChange(const shared_ptr<PendingChange>& change)
{
    auto& state {_recordStates[{change->CollectionName, change->RecordId}]};

    if (state.LastChange != 0) {
        _pendingChanges[GetChangeIndex(state.LastChange)]->NextOfRecord = change->Sequence;
    }
    else {
        state.FirstChange = change->Sequence;
    }

    state.LastChange = change->Sequence;
}

size_t DataBaseImpl::GetChangeIndex(uint64_t sequence) const
{
    return numeric_cast<size_t>(sequence - _pendingChanges.front()->Sequence);
}

int64_t DataBaseImpl::GetKnownMark(const RecordName& record) const
{
    auto it {_recordMarks.find(record)};
    return it != _recordMarks.end() ? it->second : 0;
}

bool DataBaseImpl::HasChangesUpTo(uint64_t sequence) const
{
    return !_pendingChanges.empty() && _pendingChanges.front()->Sequence <= sequence;
}

// Everything the commit thread may write now: a queued change waits for an earlier change of its record past the queue
size_t DataBaseImpl::CountChangesToTake() const
{
    // Without the oplog nothing holds the order for a change past the queue that may still be on its way to the storage
    if (_directChangeLost && !_opLogEnabled && !_commitThreadStopRequested) {
        return 0;
    }

    size_t count {std::min(_pendingChanges.size(), _commitBatchSize)};

    if (_directChanges.empty()) {
        return count;
    }

    for (size_t i {0}; i < count; i++) {
        const auto& change {*_pendingChanges[i]};
        auto it {_directChanges.find({change.CollectionName, change.RecordId})};

        if (it != _directChanges.end() && it->second.front().LastQueued < change.Sequence) {
            return i;
        }
    }

    return count;
}

auto DataBaseImpl::ChangeDirectly(DataBaseChangeType type, hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc, const AnyData::Document& expected, DataBaseChangeOrder order) -> bool
{
    ValidateDocument(doc);
    ValidateCondition(expected);
    ValidateCollectionKey(collection_name, id);

    vector<DataBaseKey> ids {id};
    bool keys_changed {false};
    auto direct_change {RegisterDirectChange(collection_name, ids)};
    auto finish_change {scope_exit([&]() noexcept { FinishDirectChange(collection_name, ids, direct_change, keys_changed); })};
    WaitDirectChangeTurn(collection_name, ids, direct_change, order);

    return ChangeRecordIf(type, collection_name, id, doc, expected, keys_changed);
}

// Needs the turn of a registered direct change
auto DataBaseImpl::ChangeRecordIf(DataBaseChangeType type, hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc, const AnyData::Document& expected, bool& keys_changed) -> bool
{
    DataBaseWrite write {.Type = type, .CollectionName = collection_name, .RecordId = EncodeBackendDbKey(id, GetCollectionKeyType(collection_name), GetStringKeyEscaping()), .Doc = &doc};
    int64_t writer_number {0};

    {
        scoped_lock locker {_stateLocker};

        write.KnownMark = GetKnownMark({collection_name, id});
        writer_number = _writerNumber;
    }

    DataBaseConditionResult result {};
    keys_changed = type != DataBaseChangeType::Update;

    try {
        result = WriteRecordIf(write, expected, writer_number);
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
        MarkBackendFailed(true);
        throw DataBaseException("Outcome of a conditional database change is unknown", collection_name, id, ex.what());
    }

    keys_changed = keys_changed && result == DataBaseConditionResult::Applied;
    RegisterDbRequests(1);

    if (result == DataBaseConditionResult::Refused) {
        StopRefused();
        throw DataBaseException("Conditional database change is refused, its record has a newer owner", collection_name, id, writer_number);
    }

    return result == DataBaseConditionResult::Applied;
}

// Takes the place of the change among the other changes of these records: each of them waits only for the earlier ones,
// so they never wait for each other in a circle
auto DataBaseImpl::RegisterDirectChange(hstring collection_name, const vector<DataBaseKey>& ids) -> DirectChange
{
    unique_lock locker {_stateLocker};

    while (_snapshotInProgress) {
        _snapshotDoneSignal.wait(locker);
    }

    DirectChange change {.Ticket = ++_lastTicket, .LastQueued = _lastSequence, .ClearGeneration = _clearGeneration};

    for (const auto& id : ids) {
        _directChanges[{collection_name, id}].emplace_back(change);
        _recordStates[{collection_name, id}].Users++;
    }

    return change;
}

void DataBaseImpl::WaitDirectChangeTurn(hstring collection_name, const vector<DataBaseKey>& ids, const DirectChange& change, DataBaseChangeOrder order)
{
    FO_TRACE_ZONE(Database);

    unique_lock locker {_stateLocker};

    size_t ready_ids {0};

    while (true) {
        if (!InValidState()) {
            throw DataBaseException("Database backend is in failed state");
        }
        if (_clearGeneration != change.ClearGeneration) {
            throw DataBaseException("Changes queued before a direct database change are dropped", collection_name, ids.front());
        }

        while (ready_ids != ids.size()) {
            const auto& state {_recordStates.at({collection_name, ids[ready_ids]})};
            bool queued_before {state.FirstChange != 0 && state.FirstChange <= change.LastQueued};

            if (queued_before && !_commitThreadActive) {
                throw DataBaseException("Record can't be changed past its queued changes before commits start", collection_name, ids[ready_ids]);
            }
            if (queued_before || _directChanges.at({collection_name, ids[ready_ids]}).front().Ticket != change.Ticket) {
                break;
            }

            ready_ids++;
        }

        bool wait_queue {order == DataBaseChangeOrder::AfterQueue && _commitThreadActive && HasChangesUpTo(change.LastQueued)};

        if (ready_ids == ids.size() && !wait_queue) {
            return;
        }

        OnWaitForChanges();
        _commitThreadDoneSignal.wait(locker);
    }
}

void DataBaseImpl::FinishDirectChange(hstring collection_name, const vector<DataBaseKey>& ids, const DirectChange& change, bool keys_changed) noexcept
{
    safe_call([&]() {
        scoped_lock locker {_stateLocker};

        for (const auto& id : ids) {
            RecordName record {collection_name, id};

            if (auto it {_directChanges.find(record)}; it != _directChanges.end()) {
                std::erase_if(it->second, [&change](const DirectChange& other) { return other.Ticket == change.Ticket; });

                if (it->second.empty()) {
                    _directChanges.erase(it);
                }
            }

            _recordStates.at(record).Generation++;
            ReleaseRecord(record);
        }

        if (keys_changed) {
            _committedKeyChanges[collection_name]++;
        }
    });

    _commitThreadSignal.notify_one();
    _commitThreadDoneSignal.notify_all();
}

void DataBaseImpl::ReleaseRecord(const RecordName& record) const
{
    auto it {_recordStates.find(record)};
    FO_VERIFY_AND_THROW(it != _recordStates.end() && it->second.Users != 0, "Released database record is not in use", record.first, record.second);

    it->second.Users--;

    if (it->second.Users == 0 && it->second.FirstChange == 0) {
        _recordStates.erase(it);
    }
}

void DataBaseImpl::CommitThreadEntry() noexcept
{
    while (true) {
        try {
            bool has_changes {false};
            bool stop_requested {false};

            {
                unique_lock locker {_stateLocker};

                // Until the owner starts the commits, a failed storage waits as well: the owner may stop the database instead
                while ((!_commitThreadActive || (CountChangesToTake() == 0 && !_backendFailed)) && !_commitThreadStopRequested && !_refused) {
                    _commitThreadDoneSignal.notify_all();
                    _commitThreadSignal.wait(locker);
                }

                // The records of a refused queue belong to a newer owner, so nothing of it may be saved anywhere
                if (_refused || !_commitThreadActive) {
                    break;
                }

                has_changes = CountChangesToTake() != 0;
                stop_requested = _commitThreadStopRequested;
            }

            if (stop_requested) {
                while (has_changes && CommitPendingChanges()) {
                    scoped_lock locker {_stateLocker};

                    has_changes = CountChangesToTake() != 0;
                }

                break;
            }
            else if (_backendFailed && !_panicStarted && nanotime::now() >= _reconnectRetryTime) {
                // An attempt may take long, and only the oplog keeps the queue from a crash meanwhile
                if (_opLogEnabled && !LogQueue()) {
                    break;
                }
                if (!_panicStarted) {
                    RecoverBackend();
                }
            }
            else if (has_changes) {
                if (!CommitPendingChanges()) {
                    break;
                }
            }
            else if (_backendFailed) {
                coarse_sleep(FAILED_BACKEND_POLL_INTERVAL);
            }
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);
        }
    }

    _commitThreadDoneSignal.notify_all();
}

// Moves what is queued by now to the oplog of a failed storage. Returns false when nothing else can be saved
auto DataBaseImpl::LogQueue() -> bool
{
    FO_TRACE_ZONE(Database);

    uint64_t last_sequence {0};

    {
        scoped_lock locker {_stateLocker};

        last_sequence = _lastSequence;
    }

    while (true) {
        {
            scoped_lock locker {_stateLocker};

            if (!HasChangesUpTo(last_sequence) || CountChangesToTake() == 0) {
                return true;
            }
        }

        if (!CommitPendingChanges()) {
            return false;
        }
    }
}

// Returns false when nothing else can be saved: after a refusal, or after a panic that left the changes queued
auto DataBaseImpl::CommitPendingChanges() noexcept -> bool
{
    FO_TRACE_ZONE(Database);

    auto finish_commit {scope_exit([this]() noexcept {
        scoped_lock locker {_stateLocker};

        _takenChanges = 0;
    })};

    try {
        vector<shared_ptr<PendingChange>> changes {};
        int64_t writer_number {0};

        {
            scoped_lock locker {_stateLocker};

            _takenChanges = CountChangesToTake();
            changes.assign(_pendingChanges.begin(), _pendingChanges.begin() + numeric_cast<ptrdiff_t>(_takenChanges));
            writer_number = _writerNumber;

            if (!_recordMarks.empty()) {
                for (auto& change : changes) {
                    change->KnownMark = GetKnownMark({change->CollectionName, change->RecordId});
                }
            }
        }

        size_t written {0};

        // Without the oplog the changes are always written: a failed read alone must not lead to the panic below
        if (!_backendFailed || !_opLogEnabled) {
            bool accepted {true};

            try {
                accepted = WriteChanges(changes, writer_number, written);
            }
            catch (const std::exception& ex) {
                exceptions::report_and_continue(ex);
                MarkBackendFailed(false);
                _reconnectRetryTime = nanotime::now() + _reconnectRetryPeriod;
            }

            // Before the waiters learn that the changes are saved
            safe_call([&]() { RegisterDbRequests(written); });
            SettleChanges(written);

            if (!accepted) {
                StopRefused();
                return false;
            }
        }

        if (written == changes.size()) {
            return true;
        }

        // Another thread has met the newer owner while the write was failing
        if (_refused) {
            return false;
        }

        if (!_opLogEnabled) {
            StartPanic("Database backend write failed and oplog is disabled, can't recover");
            return false;
        }

        auto unwritten {const_span<shared_ptr<PendingChange>> {changes}.subspan(written)};

        if (!LogChanges(unwritten)) {
            return false;
        }

        SettleChanges(unwritten.size());
        OnChangesWrittenToOpLog(unwritten.size());
        return true;
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
        StartPanic("Exception while queued database changes were saved");
        return false;
    }
}

// Returns false when a newer owner refuses the next change. A throw leaves it unknown whether the storage has got anything
// after the first `written` changes
auto DataBaseImpl::WriteChanges(const_span<shared_ptr<PendingChange>> changes, int64_t writer_number, size_t& written) -> bool
{
    FO_TRACE_ZONE(Database);

    vector<DataBaseWrite> writes {};
    vector<size_t> write_ends {};
    deque<AnyData::Document> merged_docs {};
    writes.reserve(changes.size());
    write_ends.reserve(changes.size());

    for (size_t i {0}; i < changes.size(); i++) {
        const auto& change {changes[i]};

        // The storage changes a record in one step, so neighbouring changes of the same record may arrive as one
        if (i != 0 && change->Type == DataBaseChangeType::Update && changes[i - 1]->Type != DataBaseChangeType::Delete && change->CollectionName == changes[i - 1]->CollectionName && change->RecordId == changes[i - 1]->RecordId) {
            auto& last_write {writes.back()};

            if (merged_docs.empty() || last_write.Doc != &merged_docs.back()) {
                merged_docs.emplace_back(last_write.Doc->Copy());
                last_write.Doc = &merged_docs.back();
            }

            AssignFields(merged_docs.back(), change->Doc);
            write_ends.back() = i + 1;
            continue;
        }

        auto storage_id {EncodeBackendDbKey(change->RecordId, GetCollectionKeyType(change->CollectionName), GetStringKeyEscaping())};
        writes.emplace_back(DataBaseWrite {.Type = change->Type, .CollectionName = change->CollectionName, .RecordId = std::move(storage_id), .Doc = &change->Doc, .KnownMark = change->KnownMark});
        write_ends.emplace_back(i + 1);
    }

    size_t applied_writes {0};

    while (applied_writes < writes.size()) {
        // Another thread may have met the newer owner meanwhile
        if (_refused) {
            return false;
        }

        auto rest {const_span<DataBaseWrite> {writes}.subspan(applied_writes)};
        auto result {WriteRecords(rest, writer_number)};
        FO_VERIFY_AND_THROW(result.Applied <= rest.size() && result.Missing <= result.Applied && (result.Applied != 0 || result.Refused), "Database backend returned an invalid write result", rest.size(), result.Applied, result.Missing, result.Refused);

        if (result.Applied != 0) {
            applied_writes += result.Applied;
            written = write_ends[applied_writes - 1];
        }
        if (result.Missing != 0) {
            ReportMissingRecords(*changes[written - 1], result.Missing);
        }
        if (result.Refused) {
            return false;
        }
    }

    return true;
}

auto DataBaseImpl::LogChanges(const_span<shared_ptr<PendingChange>> changes) -> bool
{
    FO_TRACE_ZONE(Database);

    // Cleanup can fail after retiring pending commands; finish it before reusing that file
    if (_recoveryLogCleanupPending) {
        FinishRecoveryLogCleanup();
    }

    vector<string> commands {};
    commands.reserve(changes.size());

    for (const auto& change : changes) {
        commands.emplace_back(FormatLogCommand(*change));
    }

    if (!_pendingChangesLog->Append(std::move(commands))) {
        StartPanic("Append failed during commit failure handling");
        return false;
    }

    CountLoggedChanges();

    // The changes are saved, but nobody knows whether the storage will ever come back to take them
    if (_pendingChangesLog->GetTextSize() >= _pendingChangesPanicThreshold) {
        StartPanic("Oplog file exceeds configured panic threshold");
    }

    return true;
}

// Removes saved changes from the front of the queue, from now on reads do not lay them over the stored records
void DataBaseImpl::SettleChanges(size_t count) noexcept
{
    if (count == 0) {
        return;
    }

    optional<QueueNotice> queue_notice {};

    {
        scoped_lock locker {_stateLocker};

        for (size_t i {0}; i < count; i++) {
            auto change {std::move(_pendingChanges.front())};
            _pendingChanges.pop_front();

            auto it {_recordStates.find({change->CollectionName, change->RecordId})};
            FO_STRONG_ASSERT(it != _recordStates.end() && it->second.FirstChange == change->Sequence, "Saved database change is not the first one of its record", change->CollectionName, change->RecordId, change->Sequence);

            it->second.Generation++;
            it->second.FirstChange = change->NextOfRecord;

            if (change->NextOfRecord == 0) {
                it->second.LastChange = 0;

                if (it->second.Users == 0) {
                    _recordStates.erase(it);
                }
            }

            if (change->Type != DataBaseChangeType::Update) {
                _committedKeyChanges[change->CollectionName]++;
            }
        }

        _takenChanges -= count;
        queue_notice = CheckQueueLoad(nanotime::now());
    }

    _commitThreadDoneSignal.notify_all();

    safe_call([&]() { LogQueueNotice(queue_notice); });
}

// A change of a record that does not exist is a mistake of the caller, and the queue goes on without it. The report names
// the last change the storage had taken by then: among several deletes it does not tell the absent record
void DataBaseImpl::ReportMissingRecords(const PendingChange& change, size_t count)
{
    _missingRecords += count;

    nanotime now {nanotime::now()};

    if (_missingReportTime && now - _missingReportTime < REPORT_REPEAT_PERIOD) {
        return;
    }

    _missingReportTime = now;
    exceptions::report_and_continue(DataBaseException("Database change found no record", change.CollectionName, change.RecordId, _missingRecords));
}

void DataBaseImpl::RecoverBackend()
{
    FO_TRACE_ZONE(Database);

    _reconnectRetryTime = nanotime::now() + _reconnectRetryPeriod;

    size_t replayed_before {_replayedChanges};
    uint64_t failures_before {0};

    {
        scoped_lock locker {_stateLocker};

        failures_before = _backendFailures;
    }

    try {
        if (!TryReconnect()) {
            return;
        }

        switch (_opLogEnabled ? ReplayPendingChanges() : ReplayResult::Restored) {
        case ReplayResult::Restored:
            FinishRecovery(failures_before);
            break;
        case ReplayResult::StorageFailed:
            if (_replayedChanges != replayed_before) {
                _failedReplays = 0;
            }
            else if (++_failedReplays >= MAX_FAILED_REPLAYS) {
                StartPanic("Storage is connected, but keeps failing to take pending changes");
            }

            break;
        case ReplayResult::Refused:
            StopRefused();
            break;
        }
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
        StartPanic("Failed to restore pending changes after successful backend reconnection");
    }
}

// Ends a recovery that has begun after `failures_before` failures and has left nothing in the log
void DataBaseImpl::FinishRecovery(uint64_t failures_before)
{
    _failedReplays = 0;
    _replayedChanges = 0;

    {
        scoped_lock locker {_stateLocker};

        // A change of another thread may have failed after the reconnection, and its outcome is not confirmed
        if (_backendFailures == failures_before) {
            _backendFailed = false;
            _directChangeLost = false;
        }
    }

    if (_opLogEnabled) {
        OnPendingChangesRestored();
    }
}

auto DataBaseImpl::IsLogRestored() const -> bool
{
    if (!_opLogEnabled) {
        return true;
    }

    return _pendingChangesLog && _committedChangesLog && _pendingChangesLog->GetCommandsCount() == 0 && _committedChangesLog->GetCommandsCount() == 0;
}

// Throws when the storage contradicts the log, then it needs a decision of an operator
auto DataBaseImpl::ReplayPendingChanges() -> ReplayResult
{
    FO_TRACE_ZONE(Database);

    FO_VERIFY_AND_THROW(_pendingChangesLog, "Missing required pending changes log");
    FO_VERIFY_AND_THROW(_committedChangesLog, "Missing required committed changes log");

    auto pending_portions {_pendingChangesLog->GetPortions()};

    // An empty pending log marks a retired recovery generation; remaining progress belongs to interrupted cleanup
    if (!pending_portions.empty()) {
        size_t next_portion {CountCommittedPortions()};
        int64_t writer_number {GetWriterNumber()};
        size_t commands_to_replay {_pendingChangesLog->GetCommandsCount() - _committedChangesLog->GetCommandsCount()};
        size_t replayed_commands {0};
        nanotime progress_time {nanotime::now()};

        while (next_portion < pending_portions.size()) {
            vector<string> commands {};

            // An outage leaves many small portions, and each step waits for the disk twice
            while (next_portion < pending_portions.size() && commands.size() < REPLAY_STEP_SIZE) {
                commands.insert(commands.end(), pending_portions[next_portion].begin(), pending_portions[next_portion].end());
                next_portion++;
            }

            vector<shared_ptr<PendingChange>> changes {vec_transform(commands, [this](const string& command) -> shared_ptr<PendingChange> { return ParseLogCommand(command); })};
            optional<size_t> applied {size_t {0}};
            size_t written {0};
            bool accepted {true};

            try {
                // The storage could have got a part of the step before a failure, and nothing of the later ones
                if (replayed_commands == 0) {
                    applied = CountAppliedChanges(changes);
                    accepted = !HasNewerOwner(changes, writer_number);
                }
                if (accepted && applied.has_value()) {
                    accepted = WriteChanges(const_span<shared_ptr<PendingChange>> {changes}.subspan(*applied), writer_number, written);
                }
            }
            catch (const std::exception& ex) {
                exceptions::report_and_continue(ex);
                _replayedChanges = std::max(_replayedChanges, _committedChangesLog->GetCommandsCount() + applied.value_or(0) + written);
                return ReplayResult::StorageFailed;
            }

            if (!accepted) {
                return ReplayResult::Refused;
            }
            if (!applied.has_value()) {
                throw DataBaseException("Pending database changes conflict with the stored records", _committedChangesLog->GetCommandsCount() + 1, changes.front()->CollectionName, changes.front()->RecordId, _settings->DataBase.OpLogPath);
            }
            if (!_committedChangesLog->Append(std::move(commands))) {
                throw DataBaseException("Committed pending database changes file append failed during restore", _settings->DataBase.OpLogPath);
            }

            CountLoggedChanges();
            replayed_commands += changes.size();
            RegisterDbRequests(written);

            if (nanotime::now() - progress_time >= REPLAY_PROGRESS_PERIOD) {
                progress_time = nanotime::now();
                logging::write("Replayed {}/{} pending database commands", replayed_commands, commands_to_replay);
            }
        }

        logging::write("Pending database changes successfully restored, total {} commands replayed", replayed_commands);
    }
    else if (_committedChangesLog->GetCommandsCount() != 0) {
        logging::write("Completing interrupted database recovery log cleanup");
    }

    _recoveryLogCleanupPending = true;
    FinishRecoveryLogCleanup();

    return ReplayResult::Restored;
}

// The committed log repeats the commands of the pending one, and one portion of it holds several whole portions of that
auto DataBaseImpl::CountCommittedPortions() const -> size_t
{
    auto pending_portions {_pendingChangesLog->GetPortions()};
    size_t count {0};

    for (const auto& committed_portion : _committedChangesLog->GetPortions()) {
        const_span<string> commands {committed_portion};

        while (!commands.empty()) {
            if (count == pending_portions.size() || pending_portions[count].size() > commands.size() || !std::ranges::equal(pending_portions[count], commands.first(pending_portions[count].size()))) {
                throw DataBaseException("Committed database changes file doesn't match pending database changes file", count + 1, pending_portions.size(), _settings->DataBase.OpLogPath);
            }

            commands = commands.subspan(pending_portions[count].size());
            count++;
        }
    }

    return count;
}

// Finds how many of the changes the storage has already got: the longest beginning of them after which every record
// would look as it is stored. Nothing is returned when the storage could not come from these changes at all
auto DataBaseImpl::CountAppliedChanges(const_span<shared_ptr<PendingChange>> changes) const -> optional<size_t>
{
    FO_TRACE_ZONE(Database);

    unordered_map<RecordName, vector<size_t>> record_changes {};
    unordered_map<hstring, vector<DataBaseKey>> record_ids {};

    for (size_t i {0}; i < changes.size(); i++) {
        auto [it, inserted] {record_changes.try_emplace({changes[i]->CollectionName, changes[i]->RecordId})};

        if (inserted) {
            record_ids[changes[i]->CollectionName].emplace_back(changes[i]->RecordId);
        }

        it->second.emplace_back(i);
    }

    // Each record adds one to every count of changes it agrees with, kept as differences between neighbouring counts
    vector<int64_t> agreed_records {vector<int64_t>(changes.size() + 2)};

    for (const auto& [collection_name, ids] : record_ids) {
        auto records {ReadRecords(collection_name, ids)};

        for (size_t i {0}; i < ids.size(); i++) {
            const auto& stored_doc {records[i].Doc};
            const auto& change_indices {record_changes.at({collection_name, ids[i]})};
            AnyData::Document expected_doc {};
            bool whole_doc_known {false};
            size_t first_count {0};

            auto check_record {[&](size_t end_count, bool insert_follows) {
                bool agrees {false};

                if (whole_doc_known) {
                    agrees = stored_doc.Size() == expected_doc.Size() && DoesDocumentContain(stored_doc, expected_doc);
                }
                else if (insert_follows) {
                    agrees = stored_doc.Empty();
                }
                else {
                    agrees = stored_doc.Empty() || DoesDocumentContain(stored_doc, expected_doc);
                }

                if (agrees) {
                    agreed_records[first_count]++;
                    agreed_records[end_count]--;
                }

                first_count = end_count;
            }};

            for (size_t change_index : change_indices) {
                const auto& change {*changes[change_index]};
                check_record(change_index + 1, change.Type == DataBaseChangeType::Insert);

                auto stored_changes {MakeStoredDocument(change.Doc)};

                if (change.Type != DataBaseChangeType::Update) {
                    expected_doc = std::move(stored_changes);
                    whole_doc_known = true;
                }
                else if (!whole_doc_known || !expected_doc.Empty()) {
                    AssignFields(expected_doc, stored_changes);
                }
            }

            check_record(changes.size() + 1, false);
        }
    }

    optional<size_t> applied {};
    int64_t agreed_count {0};

    for (size_t i {0}; i <= changes.size(); i++) {
        agreed_count += agreed_records[i];

        if (agreed_count == numeric_cast<int64_t>(record_changes.size())) {
            applied = i;
        }
    }

    return applied;
}

auto DataBaseImpl::HasNewerOwner(const_span<shared_ptr<PendingChange>> changes, int64_t writer_number) const -> bool
{
    scoped_lock locker {_stateLocker};

    for (const auto& change : changes) {
        if (GetKnownMark({change->CollectionName, change->RecordId}) > writer_number) {
            return true;
        }
    }

    return false;
}

auto DataBaseImpl::FormatLogCommand(const PendingChange& change) const -> string
{
    string key {EncodeStorageDbKey(change.RecordId, GetCollectionKeyType(change.CollectionName), GetStringKeyEscaping())};

    switch (change.Type) {
    case DataBaseChangeType::Insert: {
        auto doc {change.Doc.Copy()};
        RaiseDocumentMark(doc, change.KnownMark);
        return strex("insert {} {} {}", change.CollectionName, key, DataBaseSerialization::ToJson(doc).dump()).str();
    }
    case DataBaseChangeType::Update:
        return strex("update {} {} {}", change.CollectionName, key, DataBaseSerialization::ToJson(change.Doc).dump()).str();
    case DataBaseChangeType::Delete:
        return strex("delete {} {}", change.CollectionName, key).str();
    }

    FO_UNREACHABLE_PLACE();
}

auto DataBaseImpl::ParseLogCommand(string_view command) const -> shared_ptr<PendingChange>
{
    string_view payload {command};

    auto take_word {[&payload]() -> string_view {
        size_t word_size {payload.find(' ')};
        string_view word {payload.substr(0, word_size)};
        payload = word_size != string_view::npos ? payload.substr(word_size + 1) : string_view {};
        return word;
    }};

    string_view type_name {take_word()};
    string_view collection_name {take_word()};
    string_view key {take_word()};

    auto change {safe_alloc::make_shared<PendingChange>()};

    if (type_name == "insert") {
        change->Type = DataBaseChangeType::Insert;
    }
    else if (type_name == "update") {
        change->Type = DataBaseChangeType::Update;
    }
    else if (type_name == "delete") {
        change->Type = DataBaseChangeType::Delete;
    }
    else {
        throw DataBaseException("Oplog file has unknown command", type_name, _settings->DataBase.OpLogPath);
    }

    if (collection_name.empty() || key.empty() || command.ends_with(' ') || payload.empty() != (change->Type == DataBaseChangeType::Delete)) {
        throw DataBaseException("Oplog file has invalid command format", type_name, collection_name, key, payload.size(), _settings->DataBase.OpLogPath);
    }

    change->CollectionName = ResolveCollectionName(collection_name);
    change->RecordId = DecodeStorageDbKey(key, GetCollectionKeyType(change->CollectionName), GetStringKeyEscaping());

    if (change->Type != DataBaseChangeType::Delete) {
        try {
            change->Doc = DataBaseSerialization::FromJson(nlohmann::json::parse(payload));
        }
        catch (const std::exception& ex) {
            throw DataBaseException("Oplog file has invalid command payload", type_name, collection_name, key, ex.what(), _settings->DataBase.OpLogPath);
        }

        change->KnownMark = GetDocumentMark(change->Doc);
        change->Doc.Erase(string(DATABASE_MARK_FIELD));

        if (change->Doc.Empty()) {
            throw DataBaseException("Oplog file has a command without fields", type_name, collection_name, key, _settings->DataBase.OpLogPath);
        }
    }

    return change;
}

// Wakes the commit waiters, and the commit thread too: idle, it would reconnect only after the next write
void DataBaseImpl::MarkBackendFailed(bool direct_change_lost) const
{
    {
        scoped_lock locker {_stateLocker};

        _backendFailed = true;
        _backendFailures++;

        if (direct_change_lost) {
            _directChangeLost = true;
        }
    }

    _commitThreadSignal.notify_one();
    _commitThreadDoneSignal.notify_all();
}

void DataBaseImpl::FinishRecoveryLogCleanup()
{
    FO_TRACE_ZONE(Database);

    // Retire and sync pending commands before discarding their durable replay progress.
    // Re-sync an already empty pending log as well when resuming interrupted cleanup
    if (!_pendingChangesLog->Truncate()) {
        throw DataBaseException("Pending database changes file can't be truncated after successful restore", _settings->DataBase.OpLogPath);
    }
    if (!_committedChangesLog->Truncate()) {
        throw DataBaseException("Committed pending database changes file can't be truncated after successful restore", strex(_settings->DataBase.OpLogPath).replace(".oplog", "-committed.oplog").str());
    }

    _recoveryLogCleanupPending = false;
    CountLoggedChanges();
}

// Tells the observers in other threads what the logs hold
void DataBaseImpl::CountLoggedChanges()
{
    // The cleanup empties the pending log first, and what is left of the progress then means nothing
    size_t logged_changes {_pendingChangesLog->GetCommandsCount()};
    size_t restored_changes {_committedChangesLog->GetCommandsCount()};

    scoped_lock locker {_stateLocker};

    _loggedChanges = logged_changes > restored_changes ? logged_changes - restored_changes : 0;
}

void DataBaseImpl::RegisterDbRequests(size_t request_count) const
{
    if (request_count == 0) {
        return;
    }

    auto now_second {std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count()};

    scoped_lock locker {_dbRequestsMetricLocker};

    auto& bucket {_dbRequestsPerMinuteBuckets[static_cast<size_t>(now_second % numeric_cast<int64_t>(_dbRequestsPerMinuteBuckets.size()))]};

    if (bucket.Second != now_second) {
        bucket.Second = now_second;
        bucket.Count = 0;
    }

    bucket.Count += request_count;

    size_t requests_per_minute {0};

    for (const auto& it : _dbRequestsPerMinuteBuckets) {
        if (it.Second > 0 && now_second - it.Second < 60) {
            requests_per_minute += it.Count;
        }
    }

    _dbRequestsPerMinute.store(requests_per_minute, std::memory_order_relaxed);
    _dbRequestsTotal.fetch_add(request_count, std::memory_order_relaxed);
}

auto DataBaseImpl::ResolveCollectionName(string_view collection_name) const -> hstring
{
    auto it {_collectionNames.find(collection_name)};

    if (it == _collectionNames.end()) {
        throw DataBaseException("Unknown database collection name", collection_name);
    }

    return it->second;
}

void DataBaseImpl::ValidateCollectionKey(hstring collection_name, const DataBaseKey& id) const
{
    if (!IsDbKeyValueValid(id)) {
        throw DataBaseException("Invalid database key value", collection_name, id);
    }

    auto expected_type {GetCollectionKeyType(collection_name)};

    if (GetDbKeyType(id) != expected_type) {
        throw DataBaseException("Invalid database key type for collection", collection_name, DbKeyTypeName(expected_type), id);
    }
}

// The numbers of a newer owner are above ours, so not even the recovery log may keep the refused changes for a retry
void DataBaseImpl::StopRefused()
{
    function<void()> refusal_callback {};

    {
        scoped_lock locker {_stateLocker};

        if (_refused.exchange(true)) {
            return;
        }

        refusal_callback = std::move(_refusalCallback);
    }

    logging::write(logging::type::error, "Database refused a change, its record has a newer owner");

    _commitThreadSignal.notify_one();
    _commitThreadDoneSignal.notify_all();

    if (refusal_callback) {
        safe_call([&refusal_callback]() { refusal_callback(); });
    }
    else {
        StartPanic("Database refused a change, its record has a newer owner");
    }
}

void DataBaseImpl::StartPanic(string_view message)
{
    if (_panicStarted.exchange(true)) {
        return;
    }

    logging::write(logging::type::error, "Critical database failure: {}", message);

    if (_panicCallback) {
        safe_call([this] { _panicCallback(); });
    }

    run_thread("Panic", [timeout = _panicShutdownTimeout.value()]() {
        coarse_sleep(timeout);
        fatal::report_and_exit("Database panic shutdown timed out");
    }).detach();
}

auto ConnectToDataBase(ptr<DataBaseSettings> db_settings, string_view connection_info, const DataBaseCollectionSchemas& collection_schemas, DataBasePanicCallback panic_callback) -> DataBase
{
    FO_TRACE_ZONE(Database);

    auto finish_connect {[&](unique_ptr<DataBaseImpl> impl) -> DataBase {
        impl->InitializeCollections(collection_schemas);
        return DataBase(std::move(impl));
    }};

    connection_info = strvex(connection_info).trim();

    if (auto options {strvex(connection_info).split(' ')}; !options.empty()) {
        string_view provider {options.front()};

        if (provider == "JSON" || provider == "SQLite" || provider == "Mongo" || provider == "Memory") {
            logging::write("Connect to {} data base", provider);
        }

        string_view storage_dir {static_cast<string_view>(strvex(connection_info.substr(provider.size())).trim())};
        ignore_unused(storage_dir);

#if FO_DATABASE_JSON
        if (provider == "JSON" && !storage_dir.empty()) {
            return finish_connect(DataBaseJson::Create(db_settings, storage_dir, std::move(panic_callback)));
        }
#else
        if (provider == "JSON") {
            throw DataBaseException("Database provider is disabled; enable FO_DATABASE_JSON");
        }
#endif
#if FO_DATABASE_SQLITE
        if (provider == "SQLite" && !storage_dir.empty()) {
            return finish_connect(DataBaseSQLite::Create(db_settings, storage_dir, std::move(panic_callback)));
        }
#else
        if (provider == "SQLite") {
            throw DataBaseException("Database provider is disabled; enable FO_DATABASE_SQLITE");
        }
#endif
#if FO_DATABASE_MONGO
        if (provider == "Mongo" && options.size() == 3) {
            return finish_connect(DataBaseMongo::Create(db_settings, options[1], options[2], std::move(panic_callback)));
        }
#else
        if (provider == "Mongo") {
            throw DataBaseException("Database provider is disabled; enable FO_DATABASE_MONGO");
        }
#endif
        if (provider == "Memory" && options.size() <= 2) {
            return finish_connect(DataBaseMemory::Create(db_settings, storage_dir, std::move(panic_callback)));
        }
    }

    throw DataBaseException("Wrong storage options");
}

static void ValidateFiniteAnyValue(const AnyData::Value& value)
{
    switch (value.Type()) {
    case AnyData::ValueType::Float64:
        if (!std::isfinite(value.AsDouble())) {
            throw DataBaseException("Database value is not finite", value.AsDouble());
        }

        break;
    case AnyData::ValueType::Array:
        for (const AnyData::Value& array_value : value.AsArray()) {
            ValidateFiniteAnyValue(array_value);
        }

        break;
    case AnyData::ValueType::Dict:
        for (const auto& dict_entry : value.AsDict()) {
            ValidateFiniteAnyValue(dict_entry.second);
        }

        break;
    case AnyData::ValueType::Int64:
    case AnyData::ValueType::Bool:
    case AnyData::ValueType::String:
        break;
    default:
        break;
    }
}

static void ValidateDocument(const AnyData::Document& doc)
{
    if (doc.Contains(DATABASE_MARK_FIELD)) {
        throw DataBaseException("Database document uses a reserved field name", DATABASE_MARK_FIELD);
    }

    for (const auto& doc_entry : doc) {
        ValidateFiniteAnyValue(doc_entry.second);
    }
}

// Storages compare nested values and their field order differently, so a condition may only ask for simple ones
static void ValidateCondition(const AnyData::Document& expected)
{
    ValidateDocument(expected);

    for (auto&& [key, value] : expected) {
        if (value.Type() == AnyData::ValueType::Array || value.Type() == AnyData::ValueType::Dict) {
            throw DataBaseException("Expected value of a conditional database change has to be a number, a flag or a string", key);
        }
    }
}

static void AssignFields(AnyData::Document& target, const AnyData::Document& patch)
{
    for (auto&& [patch_key, patch_value] : patch) {
        target.Assign(patch_key, patch_value.Copy());
    }
}

static auto DoesDocumentContain(const AnyData::Document& target, const AnyData::Document& patch) -> bool
{
    for (auto&& [patch_key, patch_value] : patch) {
        if (!target.Contains(patch_key) || !IsSameValue(target[patch_key], patch_value)) {
            return false;
        }
    }

    return true;
}

// Every digit counts here, while the values compare themselves with a tolerance for fractional numbers
static auto IsSameValue(const AnyData::Value& left, const AnyData::Value& right) -> bool
{
    if (left.Type() != right.Type()) {
        return false;
    }

    switch (left.Type()) {
    case AnyData::ValueType::Float64:
        return left.AsDouble() == right.AsDouble();
    case AnyData::ValueType::Array:
        return std::ranges::equal(left.AsArray(), right.AsArray(), IsSameValue);
    case AnyData::ValueType::Dict:
        return std::ranges::equal(left.AsDict(), right.AsDict(), [](const auto& left_entry, const auto& right_entry) { return left_entry.first == right_entry.first && IsSameValue(left_entry.second, right_entry.second); });
    default:
        return left == right;
    }
}

static auto IsDbKeyValueValid(const DataBaseKey& key) noexcept -> bool
{
    return std::visit(
        [](const auto& value) noexcept -> bool {
            using T = std::decay_t<decltype(value)>;

            if constexpr (std::is_same_v<T, ident_t>) {
                return value != ident_t {};
            }
            else {
                return !value.empty() && strvex(value).is_valid_utf8();
            }
        },
        key);
}

auto GetDbKeyType(const DataBaseKey& key) noexcept -> DataBaseKeyType
{
    return std::holds_alternative<ident_t>(key) ? DataBaseKeyType::IntId : DataBaseKeyType::String;
}

static auto DbKeyTypeName(DataBaseKeyType key_type) noexcept -> string_view
{
    switch (key_type) {
    case DataBaseKeyType::IntId:
        return "Id";
    case DataBaseKeyType::String:
        return "String";
    }

    return "Unknown";
}

static auto EncodeStorageDbKey(const DataBaseKey& key, DataBaseKeyType key_type, DataBaseStringKeyEscaping escaping) -> string
{
    if (GetDbKeyType(key) != key_type) {
        throw DataBaseException("Database key type mismatch", DbKeyTypeName(key_type), key);
    }

    return std::visit(
        [key_type, escaping](const auto& value) -> string {
            using T = std::decay_t<decltype(value)>;

            if constexpr (std::is_same_v<T, ident_t>) {
                FO_VERIFY_AND_THROW(key_type == DataBaseKeyType::IntId, "Database storage key expected a numeric identifier but the collection key type differs", DbKeyTypeName(key_type), value);
                FO_VERIFY_AND_THROW(value != ident_t {}, "Database storage key cannot encode an empty identifier", DbKeyTypeName(key_type));
                return strex("{}", value).str();
            }
            else {
                FO_VERIFY_AND_THROW(key_type == DataBaseKeyType::String, "Database storage key expected a string identifier but the collection key type differs", DbKeyTypeName(key_type), value);
                FO_VERIFY_AND_THROW(!value.empty(), "Database storage key cannot encode an empty string identifier", DbKeyTypeName(key_type), escaping);
                return EncodeDbStringKey(value, escaping);
            }
        },
        key);
}

static auto DecodeStorageDbKey(string_view key_str, DataBaseKeyType key_type, DataBaseStringKeyEscaping escaping) -> DataBaseKey
{
    if (key_str.empty()) {
        throw DataBaseException("Invalid database key value", key_str);
    }

    if (key_type == DataBaseKeyType::IntId) {
        if (!strvex(key_str).is_number()) {
            throw DataBaseException("Invalid database numeric key format", key_str);
        }

        int64_t id_value {strvex(key_str).to_int64()};

        if (id_value <= 0) {
            throw DataBaseException("Invalid database numeric key value", key_str);
        }

        return ident_t {id_value};
    }

    string decoded_value {DecodeDbStringKey(key_str, escaping)};

    if (decoded_value.empty()) {
        throw DataBaseException("Invalid database string key value", key_str);
    }
    if (!strvex(decoded_value).is_valid_utf8()) {
        throw DataBaseException("Invalid database string key utf8", key_str);
    }

    return decoded_value;
}

static auto EncodeBackendDbKey(const DataBaseKey& key, DataBaseKeyType key_type, DataBaseStringKeyEscaping escaping) -> DataBaseKey
{
    if (key_type == DataBaseKeyType::IntId) {
        return key;
    }

    if (GetDbKeyType(key) != key_type) {
        throw DataBaseException("Database key type mismatch", DbKeyTypeName(key_type), key);
    }

    const auto& value {std::get<string>(key)};
    FO_VERIFY_AND_THROW(!value.empty(), "Backend database key cannot encode an empty string identifier", DbKeyTypeName(key_type), escaping);

    if (!strvex(value).is_valid_utf8()) {
        throw DataBaseException("Invalid database string key utf8", value);
    }

    if (escaping == DataBaseStringKeyEscaping::Raw) {
        return string(value);
    }

    return EncodeDbStringKey(value, escaping);
}

static auto DecodeBackendDbKey(const DataBaseKey& key, DataBaseKeyType key_type, DataBaseStringKeyEscaping escaping) -> DataBaseKey
{
    if (key_type == DataBaseKeyType::IntId) {
        return key;
    }

    if (GetDbKeyType(key) != key_type) {
        throw DataBaseException("Database collection returned invalid key type", DbKeyTypeName(key_type), key);
    }

    const auto& value {std::get<string>(key)};
    FO_VERIFY_AND_THROW(!value.empty(), "Backend database key cannot decode an empty string identifier", DbKeyTypeName(key_type), escaping);

    if (escaping == DataBaseStringKeyEscaping::Raw) {
        if (!strvex(value).is_valid_utf8()) {
            throw DataBaseException("Invalid database string key utf8", value);
        }

        return string(value);
    }

    string decoded_value {DecodeDbStringKey(value, escaping)};

    if (!strvex(decoded_value).is_valid_utf8()) {
        throw DataBaseException("Invalid database string key utf8", value);
    }

    return decoded_value;
}

static auto EncodeDbStringKey(string_view value, DataBaseStringKeyEscaping escaping) -> string
{
    static constexpr char hex_digits[] {"0123456789abcdef"};

    if (escaping == DataBaseStringKeyEscaping::Hex) {
        string result {};
        result.reserve(2 + value.size() * 2);
        result += "s_";

        for (auto ch : value) {
            uint8_t byte {static_cast<uint8_t>(ch)};
            result.push_back(hex_digits[byte >> 4]);
            result.push_back(hex_digits[byte & 0x0F]);
        }

        return result;
    }

    string result {};
    result.reserve(value.size());

    for (auto ch : value) {
        uint8_t byte {static_cast<uint8_t>(ch)};

        if (!ShouldEscapeDbStringByte(byte, escaping)) {
            result.push_back(ch);
            continue;
        }

        result.push_back('%');
        result.push_back(hex_digits[byte >> 4]);
        result.push_back(hex_digits[byte & 0x0F]);
    }

    return result;
}

static auto DecodeDbStringKey(string_view value, DataBaseStringKeyEscaping escaping) -> string
{
    if (escaping == DataBaseStringKeyEscaping::Hex) {
        if (!value.starts_with("s_")) {
            throw DataBaseException("Invalid database string key format", value);
        }

        auto encoded_value {value.substr(2)};

        if (encoded_value.empty() || encoded_value.size() % 2 != 0) {
            throw DataBaseException("Invalid database string key value", value);
        }

        string decoded_value {};
        decoded_value.reserve(encoded_value.size() / 2);

        for (size_t i {0}; i < encoded_value.size(); i += 2) {
            uint8_t high {DecodeHexDigit(encoded_value[i])};
            uint8_t low {DecodeHexDigit(encoded_value[i + 1])};
            decoded_value.push_back(static_cast<char>((high << 4) | low));
        }

        return decoded_value;
    }

    string decoded_value {};
    decoded_value.reserve(value.size());

    for (size_t i {0}; i < value.size(); i++) {
        if (value[i] != '%') {
            decoded_value.push_back(value[i]);
            continue;
        }

        if (i + 2 >= value.size()) {
            throw DataBaseException("Invalid database string key value", value);
        }

        uint8_t high {DecodeHexDigit(value[i + 1])};
        uint8_t low {DecodeHexDigit(value[i + 2])};
        decoded_value.push_back(static_cast<char>((high << 4) | low));
        i += 2;
    }

    return decoded_value;
}

static auto ShouldEscapeDbStringByte(uint8_t byte, DataBaseStringKeyEscaping escaping) noexcept -> bool
{
    if (byte == '%') {
        return true;
    }

    switch (escaping) {
    case DataBaseStringKeyEscaping::Raw:
        return byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n';
    case DataBaseStringKeyEscaping::File:
        return byte < 32 || byte == ' ' || byte == '\\' || byte == '/' || byte == ':' || byte == '*' || byte == '?' || byte == '"' || byte == '<' || byte == '>' || byte == '|';
    case DataBaseStringKeyEscaping::Hex:
        return true;
    }

    return true;
}

static auto DecodeHexDigit(char ch) -> uint8_t
{
    if (ch >= '0' && ch <= '9') {
        return static_cast<uint8_t>(ch - '0');
    }
    if (ch >= 'a' && ch <= 'f') {
        return static_cast<uint8_t>(10 + ch - 'a');
    }
    if (ch >= 'A' && ch <= 'F') {
        return static_cast<uint8_t>(10 + ch - 'A');
    }

    throw DataBaseException("Invalid database key hex digit", string_view {&ch, 1});
}

FO_END_NAMESPACE
