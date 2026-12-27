// FOnline Engine
// SPDX-License-Identifier: MIT

#include "DataBase-Json.h"

#if FO_DATABASE_JSON

FO_DISABLE_WARNINGS_PUSH()
#include <json.hpp>
FO_DISABLE_WARNINGS_POP()

#include "DataBaseSerialization.h"
#include "ResourceDefaults.h"
#include "WinApiUndef.inc"

FO_BEGIN_NAMESPACE

class DbJson final : public DataBaseImpl
{
public:
    DbJson(const DbJson&) = delete;
    DbJson(DbJson&&) noexcept = delete;
    auto operator=(const DbJson&) = delete;
    auto operator=(DbJson&&) noexcept = delete;

    explicit DbJson(ptr<DataBaseSettings> db_settings, string_view storage_dir, DataBasePanicCallback panic_callback) :
        DataBaseImpl(db_settings, std::move(panic_callback)),
        _storageDir {fs::make_writable_path(db_settings->Common.UserWritablePath, storage_dir)},
        _jsonIndent {db_settings->DataBase.JsonIndent}
    {
        if (!fs::create_directories(_storageDir)) {
            throw DataBaseException("DbJson can't create the storage directory", _storageDir);
        }

        // Only a new directory needs this, and its parent may be closed to the account of the server
        (void)fs::sync_parent(_storageDir);

        // A change is a read and a write of a whole file, so another process would lose changes
        _storageLock = fs::try_lock_file(strex("{}/Storage.lock", _storageDir).str());

        if (!_storageLock.owns_lock()) {
            throw DataBaseException("DbJson storage directory is already in use or can't be locked", _storageDir);
        }

        StartCommitThread();
    }

    ~DbJson() override { StopCommitThread(); }

    [[nodiscard]] auto IsShared() const noexcept -> bool override { return false; }

protected:
    auto GetStringKeyEscaping() const noexcept -> DataBaseStringKeyEscaping override { return DataBaseStringKeyEscaping::File; }

    void EnsureCollection(hstring collection_name, DataBaseKeyType key_type) override
    {
        ignore_unused(key_type);

        scoped_lock locker {_storageLocker};

        string dir {strex("{}/{}", _storageDir, collection_name).str()};

        if (!fs::create_directories(dir) || !fs::sync_parent(dir)) {
            throw DataBaseException("DbJson Can't ensure collection directory", dir);
        }

        _collections.emplace(collection_name);
    }

    auto GetAllRecordIds(hstring collection_name) const -> vector<DataBaseKey> override
    {
        FO_TRACE_ZONE(Database);

        scoped_lock locker {_storageLocker};

        auto key_type {GetCollectionKeyType(collection_name)};
        vector<DataBaseKey> ids {};

        std::error_code ec {};
        auto dir_path {std::filesystem::path {fs::make_path(strex(_storageDir).combine_path(collection_name))}};
        auto dir_iterator {std::filesystem::directory_iterator(dir_path, ec)};

        if (ec) {
            throw DataBaseException("DbJson can't list a collection directory", fs::path_to_string(dir_path), ec.message());
        }

        for (const auto& dir_entry : dir_iterator) {
            if (dir_entry.is_directory()) {
                continue;
            }

            auto path_str {dir_entry.path().filename().u8string()};
            string path {string(path_str.begin(), path_str.end())};

            if (strex(path).get_file_extension() != ResourceExtensions::Json) {
                continue;
            }

            string key_str {strvex(path).extract_file_name().erase_file_extension().str()};

            if (key_type == DataBaseKeyType::IntId) {
                if (!strvex(key_str).is_number()) {
                    throw DataBaseException("DbJson invalid numeric key format", key_str);
                }

                int64_t id_value {strvex(key_str).to_int64()};

                if (id_value <= 0) {
                    throw DataBaseException("DbJson invalid numeric key value", key_str);
                }

                ids.emplace_back(ident_t {id_value});
            }
            else {
                ids.emplace_back(key_str);
            }
        }

        return ids;
    }

    auto GetRecords(hstring collection_name, const vector<DataBaseKey>& ids) const -> vector<AnyData::Document> override
    {
        FO_TRACE_ZONE(Database);

        scoped_lock locker {_storageLocker};

        vector<AnyData::Document> docs {};
        docs.reserve(ids.size());

        for (const auto& id : ids) {
            docs.emplace_back(ReadRecordFile(collection_name, id));
        }

        return docs;
    }

    auto WriteRecords(const_span<DataBaseWrite> writes, int64_t writer_number) -> DataBaseWriteResult override
    {
        FO_TRACE_ZONE(Database);

        DataBaseWriteResult result {};
        hstring unsaved_collection {};

        for (const auto& write : writes) {
            // Reads get their turn between the slow writes of a batch
            scoped_lock locker {_storageLocker};

            // Changes of two directories may reach the disk in any order
            if (unsaved_collection && unsaved_collection != write.CollectionName) {
                SyncCollection(unsaved_collection);
                unsaved_collection = {};
            }

            auto record {ReadRecordFile(write.CollectionName, write.RecordId)};

            if (!ApplyWrite(record, write, writer_number, result)) {
                break;
            }

            WriteRecordFile(write.CollectionName, write.RecordId, record);
            unsaved_collection = write.CollectionName;
        }

        if (unsaved_collection) {
            SyncCollection(unsaved_collection);
        }

        return result;
    }

    auto WriteRecordIf(const DataBaseWrite& write, const AnyData::Document& expected, int64_t writer_number) -> DataBaseConditionResult override
    {
        FO_TRACE_ZONE(Database);

        scoped_lock locker {_storageLocker};

        auto record {ReadRecordFile(write.CollectionName, write.RecordId)};
        auto result {ApplyWriteIf(record, write, expected, writer_number)};

        if (result == DataBaseConditionResult::Applied) {
            WriteRecordFile(write.CollectionName, write.RecordId, record);
            SyncCollection(write.CollectionName);
        }

        return result;
    }

    void WriteMarks(hstring collection_name, const vector<DataBaseKey>& ids, int64_t mark) override
    {
        FO_TRACE_ZONE(Database);

        scoped_lock locker {_storageLocker};

        for (const auto& id : ids) {
            auto record {ReadRecordFile(collection_name, id)};

            if (RaiseDocumentMark(record, mark)) {
                WriteRecordFile(collection_name, id, record);
            }
        }

        SyncCollection(collection_name);
    }

    auto TryReconnect() -> bool override
    {
        FO_TRACE_ZONE(Database);

        scoped_lock locker {_storageLocker};

        try {
            // A batch that has failed midway has not synced the files it had written
            for (hstring collection_name : _collections) {
                SyncCollection(collection_name);
            }

            // A full or read-only disk still syncs its directories, so only a new file tells whether it takes changes
            string probe_path {strex("{}/Storage.probe", _storageDir).str()};

            if (!fs::write_file(probe_path, probe_path) || !fs::remove_file(probe_path)) {
                throw DataBaseException("DbJson Can't write to the storage directory", _storageDir);
            }

            return true;
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);
            return false;
        }
    }

private:
    // An absent record is an empty document
    AnyData::Document ReadRecordFile(hstring collection_name, const DataBaseKey& id) const FO_TSA_REQUIRES(_storageLocker)
    {
        string path {GetRecordPath(collection_name, id)};
        auto json {fs::read_file_bounded(path, DataBaseSerialization::MAX_DOCUMENT_BYTES)};

        if (!json) {
            if (!IsRecordFileAbsent(path)) {
                throw DataBaseException("DbJson Can't read a bounded record file", path, DataBaseSerialization::MAX_DOCUMENT_BYTES);
            }

            return {};
        }

        return DataBaseSerialization::FromJsonText(string_view {json->data(), json->size()});
    }

    void WriteRecordFile(hstring collection_name, const DataBaseKey& id, const AnyData::Document& record) FO_TSA_REQUIRES(_storageLocker)
    {
        string path {GetRecordPath(collection_name, id)};

        if (record.Empty()) {
            if (!fs::remove_file(path)) {
                throw DataBaseException("DbJson Can't delete file", path);
            }
        }
        else {
            auto json {DataBaseSerialization::ToJson(record).dump(_jsonIndent > 0 ? _jsonIndent : -1)};
            FO_VERIFY_AND_THROW(json.size() <= DataBaseSerialization::MAX_DOCUMENT_BYTES, "Database document size limit exceeded", json.size());

            if (!fs::write_file(path, json)) {
                throw DataBaseException("DbJson Can't write file", path);
            }
        }
    }

    // A file system keeps the order of renames and deletes, but only this call makes the last of them survive a power loss
    void SyncCollection(hstring collection_name) const
    {
        string any_file {strex("{}/{}/Any", _storageDir, collection_name).str()};

        if (!fs::sync_parent(any_file)) {
            throw DataBaseException("DbJson Can't save changes of a collection directory", collection_name);
        }
    }

    // Without its directory, or without the right to look into it, nobody knows whether a record exists
    static auto IsRecordFileAbsent(string_view path) -> bool
    {
        std::error_code ec {};
        auto file_path {std::filesystem::path {fs::make_path(path)}};
        auto file_status {std::filesystem::status(file_path, ec)};
        return file_status.type() == std::filesystem::file_type::not_found && std::filesystem::is_directory(file_path.parent_path(), ec);
    }

    auto GetRecordPath(hstring collection_name, const DataBaseKey& id) const -> string { return strex("{}/{}/{}.json", _storageDir, collection_name, FormatJsonStorageDbKey(id, GetCollectionKeyType(collection_name))).str(); }

    static auto FormatJsonStorageDbKey(const DataBaseKey& key, DataBaseKeyType key_type) -> string
    {
        if (GetDbKeyType(key) != key_type) {
            throw DataBaseException("DbJson invalid key type", key_type == DataBaseKeyType::IntId ? "Id" : "String");
        }

        return std::visit(
            [key_type](const auto& value) -> string {
                using T = std::decay_t<decltype(value)>;

                if constexpr (std::is_same_v<T, ident_t>) {
                    FO_VERIFY_AND_THROW(key_type == DataBaseKeyType::IntId, "JSON database key expected a numeric identifier but the collection key type differs", value);
                    FO_VERIFY_AND_THROW(value != ident_t {}, "JSON database key cannot encode an empty identifier");
                    return strex("{}", value).str();
                }
                else {
                    FO_VERIFY_AND_THROW(key_type == DataBaseKeyType::String, "JSON database key expected a string identifier but the collection key type differs", value);
                    FO_VERIFY_AND_THROW(!value.empty(), "JSON database key cannot encode an empty string identifier");
                    return value;
                }
            },
            key);
    }

    mutable mutex _storageLocker {};
    unordered_set<hstring> _collections FO_TSA_GUARDED_BY(_storageLocker) {};
    string _storageDir {};
    fs::exclusive_file_lock _storageLock {};
    int32_t _jsonIndent {};
};

auto DataBaseJson::Create(ptr<DataBaseSettings> db_settings, string_view storage_dir, DataBasePanicCallback panic_callback) -> unique_ptr<DataBaseImpl>
{
    return safe_alloc::make_unique<DbJson>(db_settings, storage_dir, std::move(panic_callback));
}

FO_END_NAMESPACE
#endif
