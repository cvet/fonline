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
        (void)fs::create_directories(_storageDir);
        StartCommitThread();
    }

    ~DbJson() override { StopCommitThread(); }

protected:
    auto GetStringKeyEscaping() const noexcept -> DataBaseStringKeyEscaping override { return DataBaseStringKeyEscaping::File; }

    void EnsureCollection(hstring collection_name, DataBaseKeyType key_type) override
    {
        ignore_unused(key_type);

        scoped_lock locker {_storageLocker};

        string dir {strex("{}/{}", _storageDir, collection_name).str()};

        if (!fs::create_directories(dir)) {
            throw DataBaseException("DbJson Can't ensure collection directory", dir);
        }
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
            throw DataBaseException("DbJson Can't enumerate collection directory", fs::path_to_string(dir_path), ec.value(), ec.message());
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

protected:
    auto GetRecord(hstring collection_name, const DataBaseKey& id) const -> AnyData::Document override
    {
        FO_TRACE_ZONE(Database);

        scoped_lock locker {_storageLocker};

        return ReadRecordFile(collection_name, GetCollectionKeyType(collection_name), id);
    }

    auto GetRecords(hstring collection_name, const vector<DataBaseKey>& ids) const -> vector<AnyData::Document> override
    {
        FO_TRACE_ZONE(Database);

        scoped_lock locker {_storageLocker};

        DataBaseKeyType key_type {GetCollectionKeyType(collection_name)};
        vector<AnyData::Document> docs {};
        docs.reserve(ids.size());

        for (const auto& id : ids) {
            docs.emplace_back(ReadRecordFile(collection_name, key_type, id));
        }

        return docs;
    }

    auto ReadReplayRecord(hstring collection_name, const DataBaseKey& id) const -> ReplayRecordSnapshot override
    {
        scoped_lock locker {_storageLocker};
        auto record {ReadRecordFile(collection_name, GetCollectionKeyType(collection_name), id)};
        return {std::move(record), _storageRevision};
    }

    auto ApplyReplayMutation(hstring collection_name, const DataBaseKey& id, uint64_t expected_revision, ReplayMutation mutation, const AnyData::Document& doc) -> bool override
    {
        scoped_lock locker {_storageLocker};

        if (_storageRevision != expected_revision) {
            return false;
        }

        if (mutation == ReplayMutation::None) {
            return true;
        }

        if (mutation == ReplayMutation::Insert) {
            FO_VERIFY_AND_THROW(!doc.Empty(), "JSON database insert received an empty document", collection_name, id);
            InsertRecordLocked(collection_name, id, doc);
        }
        else if (mutation == ReplayMutation::Update) {
            FO_VERIFY_AND_THROW(!doc.Empty(), "JSON database update received an empty document", collection_name, id);
            UpdateRecordLocked(collection_name, id, doc);
        }
        else {
            FO_VERIFY_AND_THROW(mutation == ReplayMutation::Delete, "Unknown JSON database replay mutation", collection_name, id);
            DeleteRecordLocked(collection_name, id);
        }

        return true;
    }

    void InsertRecord(hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc) override
    {
        FO_TRACE_ZONE(Database);

        FO_VERIFY_AND_THROW(!doc.Empty(), "JSON database insert received an empty document", collection_name, id);

        scoped_lock locker {_storageLocker};

        InsertRecordLocked(collection_name, id, doc);
    }

    void UpdateRecord(hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc) override
    {
        FO_TRACE_ZONE(Database);

        FO_VERIFY_AND_THROW(!doc.Empty(), "JSON database update received an empty document", collection_name, id);

        scoped_lock locker {_storageLocker};

        UpdateRecordLocked(collection_name, id, doc);
    }

    void DeleteRecord(hstring collection_name, const DataBaseKey& id) override
    {
        FO_TRACE_ZONE(Database);

        scoped_lock locker {_storageLocker};

        DeleteRecordLocked(collection_name, id);
    }

private:
    void AdvanceStorageRevision() FO_TSA_REQUIRES(_storageLocker)
    {
        FO_STRONG_ASSERT(_storageRevision != std::numeric_limits<uint64_t>::max(), "JSON database storage revision overflow");
        _storageRevision++;
    }

    void InsertRecordLocked(hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc) FO_TSA_REQUIRES(_storageLocker)
    {
        AdvanceStorageRevision();

        string path {static_cast<string&&>(strex("{}/{}/{}.json", _storageDir, collection_name, FormatJsonStorageDbKey(id, GetCollectionKeyType(collection_name))))};

        if (fs::exists(path)) {
            throw DataBaseException("DbJson File exists for inserting", path);
        }

        nlohmann::json pretty_json {};
        pretty_json = DataBaseSerialization::ToJson(doc);
        auto pretty_json_dump {pretty_json.dump(_jsonIndent > 0 ? _jsonIndent : -1)};

        FO_VERIFY_AND_THROW(pretty_json_dump.size() <= DataBaseSerialization::MAX_DOCUMENT_BYTES, "Database document size limit exceeded", pretty_json_dump.size());

        string dir {strex(path).extract_dir().str()};

        if (!dir.empty() && !fs::create_directories(dir)) {
            throw DataBaseException("DbJson Can't open file", path);
        }

        if (!fs::write_file(path, pretty_json_dump)) {
            throw DataBaseException("DbJson Can't write file", path);
        }
    }

    void UpdateRecordLocked(hstring collection_name, const DataBaseKey& id, const AnyData::Document& doc) FO_TSA_REQUIRES(_storageLocker)
    {
        AdvanceStorageRevision();

        string path {static_cast<string&&>(strex("{}/{}/{}.json", _storageDir, collection_name, FormatJsonStorageDbKey(id, GetCollectionKeyType(collection_name))))};

        auto json {fs::read_file_bounded(path, DataBaseSerialization::MAX_DOCUMENT_BYTES)};

        if (!json) {
            throw DataBaseException("DbJson Can't open file for reading", path);
        }

        AnyData::Document existing {DataBaseSerialization::FromJsonText(string_view {json->data(), json->size()})};

        for (const auto& [key, value] : doc) {
            existing.Assign(key, value.Copy());
        }

        auto pretty_json_dump {DataBaseSerialization::ToJson(existing).dump(_jsonIndent > 0 ? _jsonIndent : -1)};

        FO_VERIFY_AND_THROW(pretty_json_dump.size() <= DataBaseSerialization::MAX_DOCUMENT_BYTES, "Database document size limit exceeded", pretty_json_dump.size());

        string dir {strex(path).extract_dir().str()};

        if (!dir.empty() && !fs::create_directories(dir)) {
            throw DataBaseException("DbJson Can't open file for writing", path);
        }

        if (!fs::write_file(path, pretty_json_dump)) {
            throw DataBaseException("DbJson Can't write file", path);
        }
    }

    void DeleteRecordLocked(hstring collection_name, const DataBaseKey& id) FO_TSA_REQUIRES(_storageLocker)
    {
        AdvanceStorageRevision();

        string path {static_cast<string&&>(strex("{}/{}/{}.json", _storageDir, collection_name, FormatJsonStorageDbKey(id, GetCollectionKeyType(collection_name))))};

        if (!fs::remove_file(path)) {
            throw DataBaseException("DbJson Can't delete file", path);
        }
    }

    AnyData::Document ReadRecordFile(hstring collection_name, DataBaseKeyType key_type, const DataBaseKey& id) const FO_TSA_REQUIRES(_storageLocker)
    {
        string path {static_cast<string&&>(strex("{}/{}/{}.json", _storageDir, collection_name, FormatJsonStorageDbKey(id, key_type)))};
        auto json {fs::read_file_bounded(path, DataBaseSerialization::MAX_DOCUMENT_BYTES)};

        if (!json) {
            std::error_code error {};
            auto status {fs::symlink_status(path, error)};

            if (error == std::errc::no_such_file_or_directory || (!error && status.type() == std::filesystem::file_type::not_found)) {
                auto collection_path {std::filesystem::path {fs::make_path(strex(_storageDir).combine_path(collection_name))}};
                error.clear();
                auto collection_status {std::filesystem::status(collection_path, error)};

                if (!error && std::filesystem::is_directory(collection_status)) {
                    return {};
                }
            }

            throw DataBaseException("DbJson Can't read a bounded record file", path, DataBaseSerialization::MAX_DOCUMENT_BYTES);
        }

        return DataBaseSerialization::FromJsonText(string_view {json->data(), json->size()});
    }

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
    uint64_t _storageRevision FO_TSA_GUARDED_BY(_storageLocker) {};
    string _storageDir {};
    int32_t _jsonIndent {};
};

auto DataBaseJson::Create(ptr<DataBaseSettings> db_settings, string_view storage_dir, DataBasePanicCallback panic_callback) -> unique_ptr<DataBaseImpl>
{
    return safe_alloc::make_unique<DbJson>(db_settings, storage_dir, std::move(panic_callback));
}

FO_END_NAMESPACE
#endif
