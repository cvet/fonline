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

#if FO_WINDOWS
namespace osfile = winapi;
#else
namespace osfile = posix;
#endif

static constexpr std::chrono::milliseconds FAILED_BACKEND_POLL_INTERVAL {10};

static void ValidateFiniteAnyValue(const AnyData::Value& value);
static void ValidateFiniteAnyDocument(const AnyData::Document& doc);
static auto AreDocumentsEqual(const AnyData::Document& left, const AnyData::Document& right) -> bool;
static auto DoesDocumentContain(const AnyData::Document& target, const AnyData::Document& patch) -> bool;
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

auto DataBase::TryInsert(hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc) -> bool
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->TryInsert(collection_name, id, doc);
}

auto DataBase::CompareExchange(hstring collection_name, const DataBaseKey& id, string_view key, const AnyData::Value& expected, const AnyData::Value& desired) -> bool
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->CompareExchange(collection_name, id, key, expected, desired);
}

auto DataBase::CompareExchangeStored(hstring collection_name, const DataBaseKey& id, string_view key, string_view expected, string_view desired) -> bool
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    return _impl->CompareExchangeStored(collection_name, id, key, expected, desired);
}

void DataBase::Delete(hstring collection_name, const DataBaseKey& id)
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    _impl->Delete(collection_name, id);
}

void DataBase::StartCommitChanges()
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    _impl->StartCommitChanges();
}

void DataBase::WaitCommitChanges()
{
    FO_VERIFY_AND_THROW(_impl, "Database implementation is null");
    _impl->WaitCommitChanges();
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
    _panicShutdownTimeout {std::chrono::milliseconds {_settings->DataBase.PanicShutdownTimeout}},
    _reconnectRetryPeriod {std::chrono::milliseconds {std::max(_settings->DataBase.ReconnectRetryPeriod, 1)}},
    _panicCallback {std::move(panic_callback)}
{
}

auto DataBaseImpl::GetCollectionKeyType(hstring collection_name) const -> DataBaseKeyType
{
    auto it {_collectionKeyTypes.find(collection_name)};

    if (it == _collectionKeyTypes.end()) {
        throw DataBaseException("Unknown database collection", collection_name);
    }

    return it->second;
}

auto DataBaseImpl::ResolveCollectionName(string_view collection_name) const -> hstring
{
    auto it {_collectionNames.find(collection_name)};

    if (it == _collectionNames.end()) {
        throw DataBaseException("Unknown database collection name", collection_name);
    }

    return it->second;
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

void DataBaseImpl::InitializeOpLogs()
{
    FO_TRACE_ZONE(Database);

    if (!_opLogEnabled) {
        return;
    }

    if (_settings->DataBase.OpLogPath.empty()) {
        throw DataBaseException("Empty oplog path in settings");
    }

    auto open_log_file {[&](optional<RecoveryLogHandle>& handle, string_view file_path, string_view file_desc) {
        if (file_path.empty()) {
            throw DataBaseException("Empty oplog path", file_desc);
        }

        string dir {strex(file_path).extract_dir().str()};

        if (!dir.empty() && !fs::create_directories(dir)) {
            throw DataBaseException("Oplog directory can't be created", file_desc, dir);
        }

        handle.emplace(string(file_path));

        // Validate oplog line format
        const_span<string> content {handle->GetContent()};

        for (size_t i {0}; i < handle->GetLinesCount(); i++) {
            auto line {string_view {content[i]}};
            auto first_space {line.find(' ')};
            size_t second_space {first_space != string_view::npos ? line.find(' ', first_space + 1) : string_view::npos};
            size_t third_space {second_space != string_view::npos ? line.find(' ', second_space + 1) : string_view::npos};

            if (first_space == string_view::npos || first_space == 0 || second_space == string_view::npos || second_space == first_space + 1) {
                throw DataBaseException("Oplog file has invalid command format", i + 1, file_path);
            }

            auto command {line.substr(0, first_space)};
            auto collection {line.substr(first_space + 1, second_space - first_space - 1)};
            string_view record_id_str {};
            string_view other {};
            bool has_other {false};

            if (third_space == string_view::npos) {
                if (second_space + 1 >= line.size()) {
                    throw DataBaseException("Oplog file has invalid command format", i + 1, file_path);
                }

                record_id_str = line.substr(second_space + 1);
            }
            else {
                if (third_space == second_space + 1 || third_space + 1 >= line.size()) {
                    throw DataBaseException("Oplog file has invalid command format", i + 1, file_path);
                }

                record_id_str = line.substr(second_space + 1, third_space - second_space - 1);
                other = line.substr(third_space + 1);
                has_other = true;
            }

            if (command != "insert" && command != "update" && command != "delete") {
                throw DataBaseException("Oplog file has unknown command", command, i + 1, file_path);
            }
            if ((command == "insert" || command == "update") && !has_other) {
                throw DataBaseException("Oplog file has invalid insert/update command format", i + 1, file_path);
            }
            if (command == "delete" && has_other) {
                throw DataBaseException("Oplog file has invalid delete command format", i + 1, file_path);
            }

            try {
                hstring collection_name {ResolveCollectionName(collection)};
                auto record_id {DecodeStorageDbKey(record_id_str, GetCollectionKeyType(collection_name), GetStringKeyEscaping())};

                if (!IsDbKeyValueValid(record_id)) {
                    throw DataBaseException("Oplog file has invalid record id value", record_id_str, i + 1, file_path);
                }
            }
            catch (const std::exception&) {
                throw DataBaseException("Oplog file has invalid record id value", record_id_str, i + 1, file_path);
            }

            if (has_other && (other.find('\n') != string_view::npos || other.find('\r') != string_view::npos)) {
                throw DataBaseException("Oplog file has invalid payload line break", i + 1, file_path);
            }
        }

        return;
    }};

    string oplog_path {fs::make_writable_path(_settings->Common.UserWritablePath, _settings->DataBase.OpLogPath)};
    open_log_file(_pendingChangesLog, oplog_path, "pending database changes file");
    open_log_file(_committedChangesLog, strex(oplog_path).replace(".oplog", "-committed.oplog").str(), "committed database changes file");

    const_span<string> pending_changes_content {_pendingChangesLog->GetContent()};
    const_span<string> committed_changes_content {_committedChangesLog->GetContent()};

    if (!pending_changes_content.empty() && committed_changes_content.size() > pending_changes_content.size()) {
        throw DataBaseException("Committed database changes file line count is greater than pending database changes file line count");
    }
}

void DataBaseImpl::RestorePendingChanges()
{
    FO_TRACE_ZONE(Database);

    if (!_opLogEnabled) {
        return;
    }

    FO_VERIFY_AND_THROW(_pendingChangesLog, "Missing required pending changes log");
    FO_VERIFY_AND_THROW(_committedChangesLog, "Missing required committed changes log");

    const_span<string> pending_changes_content {_pendingChangesLog->GetContent()};
    const_span<string> committed_changes_content {_committedChangesLog->GetContent()};

    // An empty pending log marks a retired recovery generation; remaining progress belongs to interrupted cleanup
    if (!pending_changes_content.empty()) {
        if (committed_changes_content.size() > pending_changes_content.size()) {
            throw DataBaseException("Committed database changes file has more lines than pending database changes file");
        }

        for (size_t i {0}; i < committed_changes_content.size(); i++) {
            FO_VERIFY_AND_THROW(i < pending_changes_content.size(), "Committed oplog line index is outside the pending oplog content", i, pending_changes_content.size(), committed_changes_content.size(), _settings->DataBase.OpLogPath);
            size_t line_index {i + 1};

            if (pending_changes_content[i] != committed_changes_content[i]) {
                throw DataBaseException("Committed oplog line doesn't match pending oplog line", line_index, _settings->DataBase.OpLogPath);
            }
        }

        size_t pending_commands_to_replay {pending_changes_content.size() - committed_changes_content.size()};
        size_t replayed_commands {0};

        try {
            for (size_t i {committed_changes_content.size()}; i < pending_changes_content.size(); i++) {
                const auto& line {pending_changes_content[i]};
                auto line_view {string_view {line}};
                auto first_space {line_view.find(' ')};
                auto second_space {line_view.find(' ', first_space + 1)};
                FO_VERIFY_AND_THROW(first_space != string_view::npos && first_space != 0, "Pending database oplog command has no collection name", i + 1, _settings->DataBase.OpLogPath, line_view.size(), first_space);
                FO_VERIFY_AND_THROW(second_space != string_view::npos && second_space != first_space + 1, "Pending database oplog command has no record id", i + 1, _settings->DataBase.OpLogPath, line_view.size(), first_space, second_space);

                auto command {line_view.substr(0, first_space)};
                auto collection {line_view.substr(first_space + 1, second_space - first_space - 1)};
                string_view record_id_str {};
                string_view other {};

                auto third_space {line_view.find(' ', second_space + 1)};

                if (third_space == string_view::npos) {
                    FO_VERIFY_AND_THROW(second_space + 1 < line_view.size(), "Pending database oplog command has no record id after the second separator", i + 1, command, collection, second_space, line_view.size());
                    record_id_str = line_view.substr(second_space + 1);
                }
                else {
                    FO_VERIFY_AND_THROW(third_space != second_space + 1 && third_space + 1 < line_view.size(), "Pending database oplog command has an empty record id or missing payload", i + 1, command, collection, second_space, third_space, line_view.size());
                    record_id_str = line_view.substr(second_space + 1, third_space - second_space - 1);
                    other = line_view.substr(third_space + 1);
                }

                hstring collection_name {ResolveCollectionName(collection)};
                auto key_type {GetCollectionKeyType(collection_name)};
                auto record_id {DecodeStorageDbKey(record_id_str, key_type, GetStringKeyEscaping())};
                auto storage_record_id {EncodeBackendDbKey(record_id, key_type, GetStringKeyEscaping())};
                auto current_doc {GetRecord(collection_name, storage_record_id)};

                if (command == "delete") {
                    if (!current_doc.Empty()) {
                        DeleteRecord(collection_name, storage_record_id);
                    }
                }
                else {
                    auto doc {DataBaseSerialization::FromJson(nlohmann::json::parse(other))};

                    if (command == "insert") {
                        if (current_doc.Empty()) {
                            InsertRecord(collection_name, storage_record_id, doc);
                        }
                        else if (!AreDocumentsEqual(current_doc, doc)) {
                            throw DataBaseException("Pending database insert replay conflict", record_id, _settings->DataBase.OpLogPath);
                        }
                    }
                    else if (!DoesDocumentContain(current_doc, doc)) {
                        UpdateRecord(collection_name, storage_record_id, doc);
                    }
                }

                if (!_committedChangesLog->Append(strex("{}\n", line).str())) {
                    throw DataBaseException("Committed pending database changes file append failed during restore");
                }

                if (++replayed_commands % 100 == 0) {
                    logging::write("Replayed {}/{} pending database commands", replayed_commands, pending_commands_to_replay);
                }
            }
        }
        catch (const DataBaseException&) {
            throw;
        }
        catch (const std::exception& ex) {
            throw DataBaseException("Pending database command parsing failed", ex.what(), _settings->DataBase.OpLogPath);
        }

        FO_VERIFY_AND_THROW(_pendingChangesLog->GetLinesCount() == _committedChangesLog->GetLinesCount(), "Pending and committed database logs have different command counts", _pendingChangesLog->GetLinesCount(), _committedChangesLog->GetLinesCount());
        FO_VERIFY_AND_THROW(std::ranges::equal(_pendingChangesLog->GetContent(), _committedChangesLog->GetContent()), "Pending and committed database logs contain different command payloads");
        logging::write("Pending database changes successfully restored, total {} commands replayed", replayed_commands);
    }
    else if (!committed_changes_content.empty()) {
        logging::write("Completing interrupted database recovery log cleanup");
    }

    _recoveryLogCleanupPending = true;
    FinishRecoveryLogCleanup();

    _backendFailed = false;
    OnPendingChangesRestored();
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
}

auto DataBaseImpl::InValidState() const noexcept -> bool
{
    return !_backendFailed.load(std::memory_order_relaxed) && !_panicStarted.load(std::memory_order_relaxed);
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

        for (const auto& pending_op : _pendingCommitOperations) {
            if (pending_op->CollectionName != collection_name) {
                continue;
            }

            if (pending_op->Type == CommitOperationType::Insert) {
                if (present.emplace(pending_op->RecordId).second) {
                    inserted.emplace_back(pending_op->RecordId);
                }
            }
            else if (pending_op->Type == CommitOperationType::Delete) {
                present.erase(pending_op->RecordId);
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

    auto key_type {GetCollectionKeyType(collection_name)};
    auto key_escaping {GetStringKeyEscaping()};
    unordered_map<DataBaseKey, size_t> unique_index_by_id {};
    vector<DataBaseKey> unique_ids {};
    vector<DataBaseKey> storage_ids {};
    vector<size_t> doc_unique_index {};
    doc_unique_index.reserve(ids.size());

    for (const auto& id : ids) {
        auto [it, inserted] {unique_index_by_id.emplace(id, unique_ids.size())};

        if (inserted) {
            ValidateCollectionKey(collection_name, id);
            storage_ids.emplace_back(EncodeBackendDbKey(id, key_type, key_escaping));
            unique_ids.emplace_back(id);
        }

        doc_unique_index.emplace_back(it->second);
    }

    {
        scoped_lock locker {_stateLocker};

        for (const auto& id : unique_ids) {
            _documentReadStates[{collection_name, id}].Readers++;
        }
    }

    auto release_readers {scope_exit([&]() noexcept {
        safe_call([&]() {
            scoped_lock locker {_stateLocker};

            for (const auto& id : unique_ids) {
                auto it {_documentReadStates.find({collection_name, id})};
                FO_STRONG_ASSERT(it != _documentReadStates.end() && it->second.Readers != 0, "Database reader tracking is missing", collection_name, id);

                if (--it->second.Readers == 0) {
                    _documentReadStates.erase(it);
                }
            }
        });
    })};

    vector<AnyData::Document> unique_docs {vector<AnyData::Document>(unique_ids.size())};
    vector<size_t> pending_indices {vector<size_t>(unique_ids.size())};
    std::iota(pending_indices.begin(), pending_indices.end(), size_t {0});

    // A record committed while it was being read changes its generation and is read again, so
    // every returned document is the stored one with the still-pending operations laid over it
    while (!pending_indices.empty()) {
        vector<DataBaseKey> request_ids {vec_transform(pending_indices, [&](size_t index) -> DataBaseKey { return storage_ids[index]; })};
        vector<uint64_t> expected_generations {};
        expected_generations.reserve(pending_indices.size());

        {
            scoped_lock locker {_stateLocker};

            for (size_t index : pending_indices) {
                expected_generations.emplace_back(_documentReadStates.at({collection_name, unique_ids[index]}).Generation);
            }
        }

        // A failed backend lacks the changes that were moved from the queue to the pending log
        if (!InValidState()) {
            throw DataBaseException("Database backend is in failed state");
        }

        vector<AnyData::Document> records {};

        try {
            records = GetRecords(collection_name, request_ids);
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);
            MarkBackendFailed();
            throw DataBaseException("Database backend failed to get document", ex.what());
        }

        FO_VERIFY_AND_THROW(records.size() == request_ids.size(), "Database backend returned a different number of documents than requested", collection_name, request_ids.size(), records.size());
        RegisterDbRequests(1);

        vector<size_t> retry_indices {};
        vector<uint8_t> read_completed {vector<uint8_t>(unique_ids.size())};
        vector<vector<shared_ptr<CommitOperationData>>> pending_ops {vector<vector<shared_ptr<CommitOperationData>>>(unique_ids.size())};

        {
            scoped_lock locker {_stateLocker};

            for (size_t request_index {0}; request_index < pending_indices.size(); request_index++) {
                size_t index {pending_indices[request_index]};

                if (_documentReadStates.at({collection_name, unique_ids[index]}).Generation != expected_generations[request_index]) {
                    retry_indices.emplace_back(index);
                }
                else {
                    read_completed[index] = 1;
                }
            }

            for (const auto& pending_op : _pendingCommitOperations) {
                if (pending_op->CollectionName != collection_name) {
                    continue;
                }

                if (auto it {unique_index_by_id.find(pending_op->RecordId)}; it != unique_index_by_id.end() && read_completed[it->second] != 0) {
                    pending_ops[it->second].emplace_back(pending_op);
                }
            }
        }

        for (size_t i {0}; i < pending_indices.size(); i++) {
            size_t index {pending_indices[i]};

            if (read_completed[index] == 0) {
                continue;
            }

            AnyData::Document doc {std::move(records[i])};

            for (const auto& pending_op : pending_ops[index]) {
                if (pending_op->Type == CommitOperationType::Insert) {
                    doc = pending_op->Doc.Copy();
                }
                else if (pending_op->Type == CommitOperationType::Update) {
                    for (const auto& [key, value] : pending_op->Doc) {
                        doc.Assign(key, value.Copy());
                    }
                }
                else if (pending_op->Type == CommitOperationType::Delete) {
                    doc = {};
                }
            }

            unique_docs[index] = std::move(doc);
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

auto DataBaseImpl::GetRecords(hstring collection_name, const vector<DataBaseKey>& ids) const -> vector<AnyData::Document>
{
    return vec_transform(ids, [&](const DataBaseKey& id) -> AnyData::Document { return GetRecord(collection_name, id); });
}

void DataBaseImpl::Insert(hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc)
{
    FO_TRACE_ZONE(Database);

    scoped_lock mutation_locker {_mutationLocker};

    InsertInner(collection_name, id, doc);
}

auto DataBaseImpl::TryInsert(hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc) -> bool
{
    FO_TRACE_ZONE(Database);

    if (doc.Empty()) {
        throw DataBaseException("Cannot insert empty document");
    }

    ValidateFiniteAnyDocument(doc);

    scoped_lock mutation_locker {_mutationLocker};

    if (!GetDocument(collection_name, id).Empty()) {
        return false;
    }

    InsertInner(collection_name, id, doc);
    return true;
}

auto DataBaseImpl::CompareExchange(hstring collection_name, const DataBaseKey& id, string_view key, const AnyData::Value& expected, const AnyData::Value& desired) -> bool
{
    FO_TRACE_ZONE(Database);

    ValidateFiniteAnyValue(desired);

    scoped_lock mutation_locker {_mutationLocker};

    auto doc {GetDocument(collection_name, id)};

    if (!doc.Contains(key) || doc[string {key}] != expected) {
        return false;
    }

    AnyData::Document changes {};
    changes.Assign(string(key), desired.Copy());
    UpdateInner(collection_name, id, std::move(changes));
    return true;
}

// Exchanges the field in the storage itself, so processes sharing one database agree on the winner. The exchange is
// never queued or logged: replaying it after a failure could overwrite an exchange made meanwhile by another process
auto DataBaseImpl::CompareExchangeStored(hstring collection_name, const DataBaseKey& id, string_view key, string_view expected, string_view desired) -> bool
{
    FO_TRACE_ZONE(Database);

    if (key.empty()) {
        throw DataBaseException("Cannot exchange a record field with an empty name", collection_name, id);
    }

    ValidateCollectionKey(collection_name, id);

    DataBaseKey storage_record_id {EncodeBackendDbKey(id, GetCollectionKeyType(collection_name), GetStringKeyEscaping())};
    uint64_t earlier_operations {};

    {
        scoped_lock locker {_stateLocker};

        earlier_operations = _finishedOperations + _pendingCommitOperations.size();
    }

    // Another process that sees the exchanged field also sees every write queued before the call. Producers keep running
    WaitFinishedOperations(earlier_operations);

    scoped_lock mutation_locker {_mutationLocker};

    uint64_t record_operations {};

    {
        scoped_lock locker {_stateLocker};

        for (size_t i {0}; i < _pendingCommitOperations.size(); i++) {
            const auto& pending_op {_pendingCommitOperations[i]};

            if (pending_op->CollectionName == collection_name && pending_op->RecordId == id) {
                record_operations = _finishedOperations + i + 1;
            }
        }
    }

    WaitFinishedOperations(record_operations);

    bool exchanged {};

    try {
        exchanged = CompareExchangeRecord(collection_name, storage_record_id, key, expected, desired);
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
        MarkBackendFailed();
        throw DataBaseException("Database backend failed to exchange a record field, its outcome is unknown", collection_name, id, ex.what());
    }

    RegisterDbRequests(1);

    if (exchanged) {
        scoped_lock locker {_stateLocker};

        if (auto it {_documentReadStates.find({collection_name, id})}; it != _documentReadStates.end()) {
            it->second.Generation++;
        }

        // Only an empty expectation can create the record
        if (expected.empty()) {
            _committedKeyChanges[collection_name]++;
        }
    }

    return exchanged;
}

auto DataBaseImpl::ExchangeDocumentField(AnyData::Document& doc, string_view key, string_view expected, string_view desired) -> bool
{
    string field {key};

    if (doc.Contains(field)) {
        const auto& value {doc[field]};

        if (value.Type() != AnyData::ValueType::String || value.AsString() != expected) {
            return false;
        }
    }
    else if (!expected.empty()) {
        return false;
    }

    doc.Assign(field, string {desired});
    return true;
}

void DataBaseImpl::InsertInner(hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc)
{
    if (doc.Empty()) {
        throw DataBaseException("Cannot insert empty document");
    }

    ValidateFiniteAnyDocument(doc);
    ValidateCollectionKey(collection_name, id);

    {
        unique_lock locker {_stateLocker};

        while (_snapshotInProgress) {
            _snapshotDoneSignal.wait(locker);
        }

        auto op {safe_alloc::make_shared<CommitOperationData>()};
        op->Type = CommitOperationType::Insert;
        op->CollectionName = collection_name;
        op->RecordId = id;
        op->Doc = doc.Copy();
        _pendingCommitOperations.emplace_back(std::move(op));
    }

    _commitThreadSignal.notify_one();
}

void DataBaseImpl::Update(hstring collection_name, const DataBaseKey& id, string_view key, const AnyData::Value& value)
{
    AnyData::Document changes {};
    changes.Assign(string(key), value.Copy());

    scoped_lock mutation_locker {_mutationLocker};

    UpdateInner(collection_name, id, std::move(changes));
}

void DataBaseImpl::UpdateFields(hstring collection_name, const DataBaseKey& id, const AnyData::Document& changes)
{
    FO_TRACE_ZONE(Database);

    if (changes.Empty()) {
        throw DataBaseException("Cannot update with empty document");
    }

    scoped_lock mutation_locker {_mutationLocker};

    UpdateInner(collection_name, id, changes.Copy());
}

void DataBaseImpl::UpdateInner(hstring collection_name, const DataBaseKey& id, AnyData::Document changes)
{
    ValidateFiniteAnyDocument(changes);
    ValidateCollectionKey(collection_name, id);

    {
        unique_lock locker {_stateLocker};

        while (_snapshotInProgress) {
            _snapshotDoneSignal.wait(locker);
        }

        auto op {safe_alloc::make_shared<CommitOperationData>()};
        op->Type = CommitOperationType::Update;
        op->CollectionName = collection_name;
        op->RecordId = id;
        op->Doc = std::move(changes);
        _pendingCommitOperations.emplace_back(std::move(op));
    }

    _commitThreadSignal.notify_one();
}

void DataBaseImpl::Delete(hstring collection_name, const DataBaseKey& id)
{
    FO_TRACE_ZONE(Database);

    scoped_lock mutation_locker {_mutationLocker};

    ValidateCollectionKey(collection_name, id);

    {
        unique_lock locker {_stateLocker};

        while (_snapshotInProgress) {
            _snapshotDoneSignal.wait(locker);
        }

        auto op {safe_alloc::make_shared<CommitOperationData>()};
        op->Type = CommitOperationType::Delete;
        op->CollectionName = collection_name;
        op->RecordId = id;
        _pendingCommitOperations.emplace_back(std::move(op));
    }

    _commitThreadSignal.notify_one();
}

void DataBaseImpl::StartCommitChanges()
{
    {
        scoped_lock locker {_stateLocker};

        _commitThreadActive = true;
    }

    _commitThreadSignal.notify_one();
}

void DataBaseImpl::WaitCommitChanges()
{
    FO_TRACE_ZONE(Database);

    unique_lock locker {_stateLocker};

    if (!_commitThreadActive) {
        return;
    }

    while (!_pendingCommitOperations.empty()) {
        if (!InValidState()) {
            logging::write(logging::type::error, "Database is not in valid state, pending commit operations can't be guaranteed to be durably committed");
            break;
        }

        _commitThreadDoneSignal.wait(locker);
    }
}

void DataBaseImpl::WaitFinishedOperations(uint64_t operations)
{
    unique_lock locker {_stateLocker};

    if (!_commitThreadActive) {
        throw DataBaseException("Stored record exchange requires started commits");
    }

    while (InValidState() && _finishedOperations < operations) {
        _commitThreadDoneSignal.wait(locker);
    }

    // Operations spilled to the oplog are finished for the queue but still absent from the storage
    if (!InValidState()) {
        throw DataBaseException("Stored record exchange requires a valid backend");
    }
}

auto DataBaseImpl::CreateSnapshot() -> vector<uint8_t>
{
    FO_TRACE_ZONE(Database);

    {
        unique_lock locker {_stateLocker};

        while (_snapshotInProgress) {
            _snapshotDoneSignal.wait(locker);
        }

        if (!_commitThreadActive) {
            throw DataBaseException("Database snapshot requires an active commit thread");
        }

        while (!_pendingCommitOperations.empty()) {
            if (!InValidState()) {
                throw DataBaseException("Database snapshot cannot drain a failed backend");
            }

            _commitThreadDoneSignal.wait(locker);
        }

        if (!InValidState()) {
            throw DataBaseException("Database snapshot requires a valid backend");
        }

        _snapshotInProgress = true;
    }

    auto finish_snapshot {scope_exit([this]() noexcept {
        safe_call([this] {
            {
                scoped_lock locker {_stateLocker};

                _snapshotInProgress = false;
            }

            _snapshotDoneSignal.notify_all();
        });
    })};

    return CreateSnapshotData();
}

void DataBaseImpl::RestoreSnapshot(const_span<uint8_t> snapshot_data)
{
    FO_TRACE_ZONE(Database);

    scoped_lock mutation_locker {_mutationLocker};

    if (snapshot_data.empty()) {
        throw DataBaseException("Database snapshot data is empty");
    }

    {
        unique_lock locker {_stateLocker};

        while (_snapshotInProgress) {
            _snapshotDoneSignal.wait(locker);
        }

        if (!_pendingCommitOperations.empty()) {
            throw DataBaseException("Database snapshot restore requires a drained commit queue", _pendingCommitOperations.size());
        }
        if (!InValidState()) {
            throw DataBaseException("Database snapshot restore requires a valid backend");
        }

        _snapshotInProgress = true;
    }

    auto finish_restore {scope_exit([this]() noexcept {
        safe_call([this] {
            {
                scoped_lock locker {_stateLocker};

                _snapshotInProgress = false;
            }

            _snapshotDoneSignal.notify_all();
        });
    })};

    RestoreSnapshotData(snapshot_data);
}

auto DataBaseImpl::CreateSnapshotData() -> vector<uint8_t>
{
    throw DataBaseException("Database backend does not support snapshots");
}

void DataBaseImpl::RestoreSnapshotData(const_span<uint8_t> snapshot_data)
{
    throw DataBaseException("Database backend does not support snapshots", snapshot_data.size());
}

void DataBaseImpl::ClearChanges() noexcept
{
    scoped_lock mutation_locker {_mutationLocker};

    scoped_lock locker {_stateLocker};

    _finishedOperations += _pendingCommitOperations.size();
    _pendingCommitOperations.clear();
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

    size_t pending_count {0};
    bool commit_thread_active {false};

    {
        scoped_lock locker {_stateLocker};

        pending_count = _pendingCommitOperations.size();
        commit_thread_active = _commitThreadActive;
    }

    if (ImGui::BeginTable("##DbSummary", 2, TABLE_FLAGS)) {
        ImGui::TableSetupColumn("Property", ImGuiTableColumnFlags_WidthFixed, 220.0f);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

        info_row("Valid state", strex("{}", InValidState()).str());
        info_row("Backend failed", strex("{}", _backendFailed.load()).str());
        info_row("Panic started", strex("{}", _panicStarted.load()).str());
        info_row("Op log enabled", strex("{}", _opLogEnabled).str());
        info_row("Commit thread active", strex("{}", commit_thread_active).str());
        info_row("Pending commit operations", strex("{}", pending_count).str());
        info_row("Pending changes panic threshold", strex("{}", _pendingChangesPanicThreshold).str());
        info_row("DB requests per minute", strex("{}", GetDbRequestsPerMinute()).str());
        info_row("Collections", strex("{}", _collectionKeyTypes.size()).str());

        if (_pendingChangesLog) {
            info_row("Pending changes log path", _pendingChangesLog->GetPath());
            info_row("Pending changes log lines", strex("{}", _pendingChangesLog->GetLinesCount()).str());
            info_row("Pending changes log size", strex("{}", _pendingChangesLog->GetTextSize()).str());
        }

        if (_committedChangesLog) {
            info_row("Committed changes log path", _committedChangesLog->GetPath());
            info_row("Committed changes log lines", strex("{}", _committedChangesLog->GetLinesCount()).str());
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

void DataBaseImpl::ScheduleCommit()
{
    bool should_notify {false};

    {
        scoped_lock locker {_stateLocker};

        if (!_pendingCommitOperations.empty()) {
            should_notify = true;
        }
    }

    if (should_notify) {
        _commitThreadSignal.notify_one();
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

void DataBaseImpl::CommitThreadEntry() noexcept
{
    while (true) {
        try {
            bool has_changes {false};
            bool stop_requested {false};

            {
                unique_lock locker {_stateLocker};

                while ((!_commitThreadActive || _pendingCommitOperations.empty()) && !_commitThreadStopRequested && !_backendFailed) {
                    _commitThreadDoneSignal.notify_all();
                    _commitThreadSignal.wait(locker);
                }

                if (!_commitThreadActive) {
                    if (_commitThreadStopRequested) {
                        break;
                    }

                    if (_backendFailed) {
                        // The owner that met the failure usually shuts the database down at once, so let its stop request
                        // arrive before the panic; a failure nobody stops still panics one poll interval later
                        nanotime panic_deadline {nanotime::now() + FAILED_BACKEND_POLL_INTERVAL};

                        while (!_commitThreadStopRequested && !_commitThreadActive && nanotime::now() < panic_deadline) {
                            _commitThreadSignal.wait_until(locker, panic_deadline.value());
                        }

                        if (_commitThreadStopRequested || _commitThreadActive || !_backendFailed) {
                            continue;
                        }

                        StartPanic("Database backend is in failed state and commit thread is not active, can't recover");
                        break;
                    }

                    continue;
                }

                has_changes = !_pendingCommitOperations.empty();
                stop_requested = _commitThreadStopRequested;
            }

            if (stop_requested) {
                while (has_changes && CommitNextChange()) {
                    scoped_lock locker {_stateLocker};

                    has_changes = !_pendingCommitOperations.empty();
                }

                break;
            }
            else if (_backendFailed && !_panicStarted && nanotime::now() >= _reconnectRetryTime) {
                _reconnectRetryTime = nanotime::now() + _reconnectRetryPeriod;

                try {
                    if (TryReconnect()) {
                        RestorePendingChanges();
                        _backendFailed = false;
                    }
                }
                catch (const std::exception& ex) {
                    exceptions::report_and_continue(ex);
                    StartPanic("Failed to restore pending changes after successful backend reconnection");
                }
            }
            else if (has_changes) {
                if (!CommitNextChange()) {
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

// Returns false when a panic left the change queued, so another attempt cannot save it either
auto DataBaseImpl::CommitNextChange() noexcept -> bool
{
    FO_TRACE_ZONE(Database);

    shared_ptr<CommitOperationData> op {};

    {
        scoped_lock locker {_stateLocker};

        if (_pendingCommitOperations.empty()) {
            return true;
        }

        op = _pendingCommitOperations.front();
    }

    // Exchanges wait for single operations, not for an empty queue, and must also notice a failed backend
    auto notify_finished {scope_exit([this]() noexcept { _commitThreadDoneSignal.notify_all(); })};

    bool saved {false};

    // Without the oplog a change is always written: a failed read alone must not lead to the panic below
    if (!_backendFailed || !_opLogEnabled) {
        try {
            auto storage_record_id {EncodeBackendDbKey(op->RecordId, GetCollectionKeyType(op->CollectionName), GetStringKeyEscaping())};

            switch (op->Type) {
            case CommitOperationType::Insert:
                InsertRecord(op->CollectionName, storage_record_id, op->Doc);
                break;
            case CommitOperationType::Update:
                UpdateRecord(op->CollectionName, storage_record_id, op->Doc);
                break;
            case CommitOperationType::Delete:
                DeleteRecord(op->CollectionName, storage_record_id);
                break;
            }

            saved = true;
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);
            MarkBackendFailed();
            _reconnectRetryTime = nanotime::now() + _reconnectRetryPeriod;
        }
    }

    if (!saved) {
        try {
            if (!_opLogEnabled) {
                StartPanic("Database backend write failed and oplog is disabled, can't recover");
                return false;
            }

            // Cleanup can fail after retiring pending commands; finish it before reusing that file
            if (_recoveryLogCleanupPending) {
                FinishRecoveryLogCleanup();
            }

            string log_data {};

            switch (op->Type) {
            case CommitOperationType::Insert: {
                auto doc_json {DataBaseSerialization::ToJson(op->Doc).dump()};
                FO_VERIFY_AND_THROW(doc_json.find_first_of("\r\n") == string::npos, "Database insert oplog JSON contains a newline and cannot be stored as a single log command", op->CollectionName, doc_json.size(), doc_json.find_first_of("\r\n"));
                string key {EncodeStorageDbKey(op->RecordId, GetCollectionKeyType(op->CollectionName), GetStringKeyEscaping())};
                log_data += strex("insert {} {} {}\n", op->CollectionName.as_str(), key, doc_json).str();
            } break;
            case CommitOperationType::Update: {
                auto doc_json {DataBaseSerialization::ToJson(op->Doc).dump()};
                FO_VERIFY_AND_THROW(doc_json.find_first_of("\r\n") == string::npos, "Database update oplog JSON contains a newline and cannot be stored as a single log command", op->CollectionName, doc_json.size(), doc_json.find_first_of("\r\n"));
                string key {EncodeStorageDbKey(op->RecordId, GetCollectionKeyType(op->CollectionName), GetStringKeyEscaping())};
                log_data += strex("update {} {} {}\n", op->CollectionName.as_str(), key, doc_json).str();
            } break;
            case CommitOperationType::Delete: {
                string key {EncodeStorageDbKey(op->RecordId, GetCollectionKeyType(op->CollectionName), GetStringKeyEscaping())};
                log_data += strex("delete {} {}\n", op->CollectionName.as_str(), key).str();
            } break;
            }

            if (!_pendingChangesLog->Append(log_data)) {
                StartPanic("Append failed during commit failure handling");
                return false;
            }
            if (_pendingChangesLog->GetTextSize() >= _pendingChangesPanicThreshold) {
                StartPanic("Oplog file exceeds configured panic threshold");
            }

            OnCommitOperationWrittenToOpLog();
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);
            StartPanic("Exception during commit failure handling");
            return false;
        }
    }

    try {
        RegisterDbRequests(1);
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
    }

    try {
        scoped_lock state_locker {_stateLocker};

        // The change stops being laid over reads here, so a reader that fetched the record before the write reads it again
        if (auto it {_documentReadStates.find({op->CollectionName, op->RecordId})}; it != _documentReadStates.end()) {
            it->second.Generation++;
        }

        if (op->Type != CommitOperationType::Update) {
            _committedKeyChanges[op->CollectionName]++;
        }

        // The queue could have been cleared and filled again during the write; the clearing counted this change as finished
        if (!_pendingCommitOperations.empty() && _pendingCommitOperations.front() == op) {
            _pendingCommitOperations.pop_front();
            _finishedOperations++;
        }
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
        StartPanic("Exception during post-commit bookkeeping");
        return false;
    }

    return true;
}

// Wakes the commit waiters, and an active commit thread too: idle, it would reconnect only after the next write.
// With commits inactive it could only panic, so it is left asleep
void DataBaseImpl::MarkBackendFailed() const
{
    bool commit_thread_active {false};

    {
        scoped_lock locker {_stateLocker};

        _backendFailed = true;
        commit_thread_active = _commitThreadActive;
    }

    if (commit_thread_active) {
        _commitThreadSignal.notify_one();
    }

    _commitThreadDoneSignal.notify_all();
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

void DataBaseImpl::StartPanic(string_view message)
{
    if (_panicStarted) {
        return;
    }

    logging::write(logging::type::error, "Critical database failure: {}", message);
    _panicStarted = true;

    if (_panicCallback) {
        safe_call([this] { _panicCallback(); });
    }

    run_thread("Panic", [timeout = _panicShutdownTimeout.value()]() {
        coarse_sleep(timeout);
        fatal::report_and_exit("Database panic shutdown timed out");
    }).detach();
}

DataBaseImpl::RecoveryLogHandle::RecoveryLogHandle(string path) :
    _path {std::move(path)}
{
    FO_TRACE_ZONE(Database);

    if (_path.empty()) {
        throw DataBaseException("Empty recovery log file path");
    }

    _fd = osfile::open_exclusive_file(_path);

    if (_fd < 0) {
        throw DataBaseException("Failed to open recovery oplog file, it may be used by another process", _path);
    }

    auto fd_guard {scope_fail([this]() noexcept { osfile::close_exclusive_file(_fd); })};

    auto read_content {Read()};

    if (!read_content.has_value()) {
        throw DataBaseException("Oplog file can't be read", _path);
    }

    string normalized_content {strex(read_content.value()).normalize_line_endings().str()};

    if (!normalized_content.empty() && !normalized_content.ends_with('\n')) {
        throw DataBaseException("Oplog file has invalid line ending", _path);
    }

    _content = strex(normalized_content).split('\n');
    _textSize = normalized_content.size();

    fd_guard.release();
}

DataBaseImpl::RecoveryLogHandle::~RecoveryLogHandle() noexcept
{
    osfile::close_exclusive_file(_fd);
}

auto DataBaseImpl::RecoveryLogHandle::Read() noexcept -> optional<string>
{
    int64_t size {osfile::seek_file_end(_fd)};

    if (size < 0) {
        return std::nullopt;
    }

    if (!osfile::seek_file_begin(_fd)) {
        return std::nullopt;
    }

    string content {};
    content.resize(static_cast<size_t>(size));

    size_t offset {0};

    while (offset < content.size()) {
        size_t remaining {content.size() - offset};
        auto read_pos {make_ptr(content.data() + offset)};

        int64_t read_size {osfile::read_file_chunk(_fd, read_pos, remaining)};

        if (read_size <= 0) {
            return std::nullopt;
        }

        offset += static_cast<size_t>(read_size);
    }

    if (osfile::seek_file_end(_fd) < 0) {
        return std::nullopt;
    }

    return content;
}

auto DataBaseImpl::RecoveryLogHandle::Truncate() noexcept -> bool
{
    FO_TRACE_ZONE(Database);

    if (!osfile::truncate_file(_fd)) {
        return false;
    }

    if (!osfile::seek_file_begin(_fd)) {
        return false;
    }

    if (!osfile::sync_file(_fd)) {
        return false;
    }

    _content.clear();
    _textSize = 0;
    return true;
}

auto DataBaseImpl::RecoveryLogHandle::Append(string_view text) noexcept -> bool
{
    FO_TRACE_ZONE(Database);

    if (_fd < 0) {
        return false;
    }

    if (text.empty()) {
        return true;
    }

    string normalized_content {strex(text).normalize_line_endings().str()};

    if (!normalized_content.ends_with('\n')) {
        return false;
    }

    vector<string> parsed_content {};
    size_t line_begin {0};

    while (line_begin < normalized_content.size()) {
        auto line_end {normalized_content.find('\n', line_begin)};

        if (line_end == string::npos || line_end == line_begin) {
            return false;
        }

        auto line {string_view {normalized_content}.substr(line_begin, line_end - line_begin)};
        auto first_space {line.find(' ')};
        size_t second_space {first_space != string_view::npos ? line.find(' ', first_space + 1) : string_view::npos};
        size_t third_space {second_space != string_view::npos ? line.find(' ', second_space + 1) : string_view::npos};

        if (first_space == string_view::npos || first_space == 0 || second_space == string_view::npos || second_space == first_space + 1) {
            return false;
        }

        auto command {line.substr(0, first_space)};
        string_view other {};
        bool has_other {false};

        if (third_space == string_view::npos) {
            if (second_space + 1 >= line.size()) {
                return false;
            }
        }
        else {
            if (third_space == second_space + 1 || third_space + 1 >= line.size()) {
                return false;
            }

            other = line.substr(third_space + 1);
            has_other = true;
        }

        if (command != "insert" && command != "update" && command != "delete") {
            return false;
        }
        if ((command == "insert" || command == "update") && !has_other) {
            return false;
        }
        if (command == "delete" && has_other) {
            return false;
        }
        if (has_other && (other.find('\n') != string_view::npos || other.find('\r') != string_view::npos)) {
            return false;
        }

        parsed_content.emplace_back(line);
        line_begin = line_end + 1;
    }

    if (osfile::seek_file_end(_fd) < 0) {
        return false;
    }

    size_t offset {0};

    while (offset < normalized_content.size()) {
        size_t remaining {normalized_content.size() - offset};
        auto write_pos {make_ptr(normalized_content.data() + offset)};

        int64_t written_size {osfile::write_file_chunk(_fd, write_pos, remaining)};

        if (written_size <= 0) {
            return false;
        }

        offset += static_cast<size_t>(written_size);
    }

    if (!osfile::sync_file(_fd)) {
        return false;
    }

    for (auto& line : parsed_content) {
        _content.emplace_back(std::move(line));
    }

    _textSize += normalized_content.size();

    return true;
}

auto ConnectToDataBase(ptr<DataBaseSettings> db_settings, string_view connection_info, const DataBaseCollectionSchemas& collection_schemas, DataBasePanicCallback panic_callback) -> DataBase
{
    FO_TRACE_ZONE(Database);

    auto finish_connect {[&](unique_ptr<DataBaseImpl> impl) -> DataBase {
        impl->InitializeCollections(collection_schemas);
        impl->InitializeOpLogs();
        impl->RestorePendingChanges();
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
        if (provider == "Memory" && options.size() == 1) {
            return finish_connect(DataBaseMemory::Create(db_settings, std::move(panic_callback)));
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

static void ValidateFiniteAnyDocument(const AnyData::Document& doc)
{
    for (const auto& doc_entry : doc) {
        ValidateFiniteAnyValue(doc_entry.second);
    }
}

static auto AreDocumentsEqual(const AnyData::Document& left, const AnyData::Document& right) -> bool
{
    return left == right;
}

static auto DoesDocumentContain(const AnyData::Document& target, const AnyData::Document& patch) -> bool
{
    for (auto&& [patch_key, patch_value] : patch) {
        if (!target.Contains(patch_key)) {
            return false;
        }
        if (!(target[patch_key] == patch_value)) {
            return false;
        }
    }

    return true;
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
