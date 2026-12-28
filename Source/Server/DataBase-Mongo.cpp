// FOnline Engine
// SPDX-License-Identifier: MIT

#include "DataBase-Mongo.h"

#if FO_DATABASE_MONGO

FO_DISABLE_WARNINGS_PUSH()
#include <mongoc/mongoc.h>
FO_DISABLE_WARNINGS_POP()

#include "WinApiUndef.inc"

FO_BEGIN_NAMESPACE

FO_CLANG_IGNORE_WARNINGS_PUSH("-Walign-mismatch")
FO_GCC_IGNORE_WARNINGS_PUSH("-Wignored-attributes")

// Upper bound on the ids one batch read sends in a single $in filter, keeping the query document far below the 16 MB limit
static constexpr size_t MONGO_BATCH_READ_SIZE {1000};
// The server takes a command of at most 16 MB, and a record alone may be that large
static constexpr size_t MONGO_COMMAND_WRITES_LIMIT {1000};
static constexpr uint32_t MONGO_COMMAND_SIZE_LIMIT {4 * 1024 * 1024};
// Enough for an overloaded disk to save the journal, but after a lost answer nothing is written for as long
static constexpr std::chrono::milliseconds MONGO_COMMAND_TIME_LIMIT {30000};
// Longer than a pause of the server that no ping has noticed
static constexpr std::chrono::milliseconds MONGO_LOST_WRITE_MARGIN {6000};
// From the first answer of the server on, it may be busy for so long with a write that nobody waits for any more
static constexpr std::chrono::milliseconds MONGO_OLD_WRITES_TIME {MONGO_COMMAND_TIME_LIMIT + MONGO_LOST_WRITE_MARGIN};
// A write command may run for its time limit and then wait as long again for the other servers of a replica set. A read gets
// no longer either: while it waits for a primary that hangs, the storage cannot go over to a new one
static constexpr std::chrono::milliseconds MONGO_ANSWER_LIMIT {MONGO_COMMAND_TIME_LIMIT * 2 + std::chrono::milliseconds {5000}};
// An overloaded server creates a collection much longer than it writes
static constexpr std::chrono::milliseconds MONGO_CREATION_ANSWER_LIMIT {300000};
static constexpr std::chrono::milliseconds MONGO_PING_ANSWER_LIMIT {5000};
static constexpr std::chrono::milliseconds MONGO_CONNECT_TIME_LIMIT {60000};
static constexpr std::chrono::milliseconds MONGO_CONNECT_RETRY_PERIOD {1000};
// Nobody creates it, a command that changes nothing can wait for the others without a collection of its own
static constexpr string_view MONGO_CONFIRMATION_COLLECTION {"_confirmation"};
// Repeats of a guarded update whose record exists, but did not match, which takes a change of the record in between
static constexpr int32_t MONGO_CONTENDED_WRITE_ATTEMPTS {10};

// Answers of the server that have a meaning here, most of them are provoked by the guards of the writes
static constexpr int32_t MONGO_ERROR_BAD_VALUE {2};
static constexpr int32_t MONGO_ERROR_NAMESPACE_EXISTS {48};
static constexpr int32_t MONGO_ERROR_IMMUTABLE_FIELD {66};
static constexpr int32_t MONGO_ERROR_CONVERSION_FAILURE {241};
static constexpr int32_t MONGO_ERROR_DUPLICATE_KEY {11000};

struct MongoWriteReply
{
    size_t MatchedRecords {}; // Inserted, found or deleted records
    optional<size_t> FailedWrite {}; // Index of the write the ordered command has stopped at
    int32_t ErrorCode {};
    string ErrorText {};
};

// Owns a BSON document that is built in place
class BsonHolder final
{
public:
    BsonHolder() noexcept { bson_init(&_bson); }
    BsonHolder(const BsonHolder&) = delete;
    BsonHolder(BsonHolder&&) noexcept = delete;
    auto operator=(const BsonHolder&) = delete;
    auto operator=(BsonHolder&&) noexcept = delete;
    ~BsonHolder() { bson_destroy(&_bson); }

    [[nodiscard]] auto Get() noexcept -> ptr<bson_t> { return &_bson; }
    [[nodiscard]] auto Get() const noexcept -> ptr<const bson_t> { return &_bson; }

private:
    bson_t _bson {};
};

static void InitializeMongoRuntime();
static void InitializeBsonMemory() noexcept;
static auto ParseMongoUri(string_view uri) -> unique_del_ptr<mongoc_uri_t>;
static auto MakeWriterUri(ptr<const mongoc_uri_t> uri) -> unique_del_ptr<mongoc_uri_t>;
static void ValueToBson(string_view key, const AnyData::Value& value, ptr<bson_t> bson, char escape_dot);
static void DocumentToBson(const AnyData::Document& doc, ptr<bson_t> bson, char escape_dot = 0);
static void BsonToDocument(ptr<const bson_t> bson, AnyData::Document& doc, char escape_dot = 0);
static void AppendBsonNull(ptr<bson_t> bson, string_view key);
static void AppendBsonDocument(ptr<bson_t> bson, string_view key, ptr<const bson_t> value);
template<typename T>
static void BuildBsonDocument(ptr<bson_t> bson, string_view key, const T& fill);
template<typename T>
static void BuildBsonArray(ptr<bson_t> bson, string_view key, const T& fill);
static void AppendMongoDbKey(ptr<bson_t> bson, string_view field_name, const DataBaseKey& key);
static auto ReadMongoDbKey(ptr<const bson_t> bson, hstring collection_name, DataBaseKeyType key_type) -> DataBaseKey;
static auto FormatMongoDbKey(const DataBaseKey& key) -> string;
static auto FormatObjectId(ptr<const bson_oid_t> id) -> string;
static void MongoLogHandler(mongoc_log_level_t log_level, const char* log_domain, const char* message, void* user_data);

// One client of the driver, which only one thread may use at a time
class MongoConnection final
{
public:
    explicit MongoConnection(ptr<const mongoc_uri_t> uri, string_view db_name, char escape_dot);
    MongoConnection(const MongoConnection&) = delete;
    MongoConnection(MongoConnection&&) noexcept = delete;
    auto operator=(const MongoConnection&) = delete;
    auto operator=(MongoConnection&&) noexcept = delete;
    ~MongoConnection();

    // The process of a standalone server or the election of a primary, empty when nobody tells it
    [[nodiscard]] auto GetServer() const noexcept -> string_view { return _server; }
    [[nodiscard]] auto FindCollectionNames() -> unordered_set<string>;
    [[nodiscard]] auto FindAllKeys(hstring collection_name, DataBaseKeyType key_type) -> vector<DataBaseKey>;
    [[nodiscard]] auto FindRecords(hstring collection_name, DataBaseKeyType key_type, const vector<DataBaseKey>& ids) -> vector<AnyData::Document>;

    // The next write tells which server it is, and then a write that gets to another one throws
    auto CheckServer() -> bool;
    auto CheckLostWrites() -> bool;
    void RestartLostWritesWait();
    void CreateCollection(hstring collection_name);
    // The last command of a batch returns when no crash can take back the whole batch
    auto RunWriteCommand(string_view collection_name, ptr<const bson_t> command, bool last_of_batch) -> MongoWriteReply;
    // Changes nothing, but returns only when nothing that the server has got before it, from anybody, can be lost
    void ConfirmWrites();

private:
    void PrepareWriteOptions(ptr<const mongoc_uri_t> uri);
    static void AppendWriteOptions(ptr<bson_t> opts, ptr<mongoc_write_concern_t> write_concern);
    auto SelectWriteOptions(bool last_of_batch) const -> ptr<const bson_t>;
    auto SelectWriteServer() -> uint32_t;
    auto GetCollection(hstring collection_name) -> ptr<mongoc_collection_t>;
    auto FindServer(ptr<const bson_t> reply) const -> string;
    auto FindServerProcess() const -> string;

    string _dbName;
    char _escapeDot {};
    int32_t _answerLimit {};
    nptr<mongoc_client_t> _client {};
    unordered_map<string, ptr<mongoc_collection_t>> _collections {};
    BsonHolder _plainOpts {};
    BsonHolder _journaledOpts {};
    BsonHolder _replicatedOpts {};
    bool _standaloneServer {};
    uint32_t _batchServerId {}; // Of a batch that is not over yet
    string _server {};
    string _confirmationCollection {MONGO_CONFIRMATION_COLLECTION}; // Of the last failed command, whose lock somebody may still hold
    bool _writeLost {};
    string _lostWriteProcess {}; // The only one that the lost write can be running in
    nanotime _serverReturnTime {};
};

class DbMongo final : public DataBaseImpl
{
public:
    DbMongo(const DbMongo&) = delete;
    DbMongo(DbMongo&&) noexcept = delete;
    auto operator=(const DbMongo&) = delete;
    auto operator=(DbMongo&&) noexcept = delete;

    explicit DbMongo(ptr<DataBaseSettings> db_settings, string_view uri, string_view db_name, DataBasePanicCallback panic_callback) :
        DataBaseImpl(db_settings, std::move(panic_callback)),
        _escapeDot {GetEscapeChar(db_settings->DataBase.MongoEscapeChar)},
        _uri {ParseMongoUri(uri)},
        _writerUri {MakeWriterUri(_uri)},
        _reader {_uri, db_name, _escapeDot},
        _batchWriter {_writerUri, db_name, _escapeDot},
        _directWriter {_writerUri, db_name, _escapeDot}
    {
        // Reads have to see every acknowledged write, and a write without an answer proves nothing
        if (mongoc_read_prefs_get_mode(mongoc_uri_get_read_prefs_t(_uri.get())) != MONGOC_READ_PRIMARY) {
            throw DataBaseException("DbMongo requires the primary read preference");
        }
        if (!mongoc_write_concern_is_acknowledged(mongoc_uri_get_write_concern(_uri.get()))) {
            throw DataBaseException("DbMongo requires an acknowledged write concern");
        }

        {
            scoped_lock direct_locker {_directLocker};
            scoped_lock batch_locker {_batchLocker};
            scoped_lock read_locker {_readLocker};

            nanotime deadline {nanotime::now() + MONGO_CONNECT_TIME_LIMIT};

            while (true) {
                if (!CheckServer()) {
                    throw DataBaseException("DbMongo Can't ping database", db_name);
                }
                if (ConfirmServer()) {
                    break;
                }
                if (nanotime::now() >= deadline) {
                    throw DataBaseException("DbMongo server answers, but does not save changes", db_name);
                }

                // An overloaded server needs its time
                coarse_sleep(MONGO_CONNECT_RETRY_PERIOD);
            }

            _knownCollections = _reader.FindCollectionNames();
        }

        StartCommitThread();
    }

    ~DbMongo() override { StopCommitThread(); }

    [[nodiscard]] auto IsShared() const noexcept -> bool override { return true; }
    [[nodiscard]] auto GetOldWritesTime() const noexcept -> timespan override { return MONGO_OLD_WRITES_TIME; }

protected:
    auto GetStringKeyEscaping() const noexcept -> DataBaseStringKeyEscaping override { return DataBaseStringKeyEscaping::Raw; }

    void EnsureCollection(hstring collection_name, DataBaseKeyType key_type) override
    {
        ignore_unused(key_type);

        scoped_lock locker {_readLocker};

        if (_knownCollections.emplace(string(collection_name)).second) {
            _reader.CreateCollection(collection_name);
        }
    }

    auto GetAllRecordIds(hstring collection_name) const -> vector<DataBaseKey> override
    {
        FO_TRACE_ZONE(Database);

        scoped_lock locker {_readLocker};

        return _reader.FindAllKeys(collection_name, GetCollectionKeyType(collection_name));
    }

    auto GetRecords(hstring collection_name, const vector<DataBaseKey>& ids) const -> vector<AnyData::Document> override
    {
        FO_TRACE_ZONE(Database);

        scoped_lock locker {_readLocker};

        return _reader.FindRecords(collection_name, GetCollectionKeyType(collection_name), ids);
    }

    auto WriteRecords(const_span<DataBaseWrite> writes, int64_t writer_number) -> DataBaseWriteResult override
    {
        FO_TRACE_ZONE(Database);

        DataBaseWriteResult result {};
        bool confirmed {true};
        bool first_is_marked {false};
        int32_t contended_attempts {0};

        scoped_lock locker {_batchLocker};

        while (result.Applied < writes.size() && result.Missing == 0 && !result.Refused) {
            auto rest {writes.subspan(result.Applied)};
            auto type {rest.front().Type};
            BsonHolder command {};
            size_t count {BuildWriteCommand(command.Get(), rest, writer_number, first_is_marked)};

            // The server saves the changes in their order, so waiting for that once after the last command is enough
            bool last_command {count == rest.size()};
            auto reply {_batchWriter.RunWriteCommand(rest.front().CollectionName, command.Get(), last_command)};
            size_t passed {reply.FailedWrite.value_or(count)};
            confirmed = last_command && !reply.FailedWrite.has_value();
            result.Applied += passed;

            // A delete tells only how many records it has found
            if (type == DataBaseChangeType::Delete && reply.MatchedRecords < passed) {
                result.Missing += passed - reply.MatchedRecords;
            }

            bool was_marked {passed < count && (rest[passed].KnownMark != 0 || (first_is_marked && passed == 0))};
            first_is_marked = false;

            if (!reply.FailedWrite.has_value()) {
                continue;
            }

            const auto& failed_write {rest[passed]};

            if (type == DataBaseChangeType::Delete && reply.ErrorCode == MONGO_ERROR_CONVERSION_FAILURE) {
                result.Refused = true;
            }
            else if (type == DataBaseChangeType::Update && reply.ErrorCode == MONGO_ERROR_BAD_VALUE && !was_marked) {
                first_is_marked = true;
            }
            else if (type == DataBaseChangeType::Update && reply.ErrorCode == MONGO_ERROR_IMMUTABLE_FIELD && !was_marked) {
                result.Applied++;
                result.Missing++;
            }
            else if (reply.ErrorCode == (type == DataBaseChangeType::Update ? MONGO_ERROR_IMMUTABLE_FIELD : MONGO_ERROR_DUPLICATE_KEY)) {
                auto records {_batchWriter.FindRecords(failed_write.CollectionName, GetCollectionKeyType(failed_write.CollectionName), {failed_write.RecordId})};

                if (GetDocumentMark(records.front()) > writer_number) {
                    result.Refused = true;
                }
                else if (type != DataBaseChangeType::Update) {
                    throw DataBaseException("Inserted database record already exists", failed_write.CollectionName, failed_write.RecordId, reply.ErrorText);
                }
                else if (records.front().Empty()) {
                    result.Applied++;
                    result.Missing++;
                }
                else if (++contended_attempts < MONGO_CONTENDED_WRITE_ATTEMPTS) {
                    first_is_marked = true;
                }
                else {
                    throw DataBaseException("DbMongo update keeps missing an existing record", failed_write.CollectionName, failed_write.RecordId);
                }
            }
            else {
                throw DataBaseException("DbMongo write failed", failed_write.CollectionName, failed_write.RecordId, reply.ErrorCode, reply.ErrorText);
            }
        }

        if (result.Applied != 0 && !confirmed) {
            _batchWriter.ConfirmWrites();
        }

        return result;
    }

    auto WriteRecordIf(const DataBaseWrite& write, const AnyData::Document& expected, int64_t writer_number) -> DataBaseConditionResult override
    {
        FO_TRACE_ZONE(Database);

        BsonHolder command {};

        if (write.Type == DataBaseChangeType::Insert) {
            (void)BuildWriteCommand(command.Get(), {&write, 1}, writer_number, false);
        }
        else {
            BuildConditionCommand(command.Get(), write, expected, writer_number);
        }

        scoped_lock locker {_directLocker};

        auto reply {_directWriter.RunWriteCommand(write.CollectionName, command.Get(), true)};

        if (write.Type == DataBaseChangeType::Insert && reply.ErrorCode == MONGO_ERROR_DUPLICATE_KEY) {
            return DataBaseConditionResult::Mismatch;
        }
        if (reply.FailedWrite.has_value()) {
            throw DataBaseException("DbMongo conditional write failed", write.CollectionName, write.RecordId, reply.ErrorCode, reply.ErrorText);
        }
        if (reply.MatchedRecords != 0) {
            return DataBaseConditionResult::Applied;
        }

        // The filter does not tell which of its parts has failed
        auto records {_directWriter.FindRecords(write.CollectionName, GetCollectionKeyType(write.CollectionName), {write.RecordId})};
        auto result {ApplyWriteIf(records.front(), write, expected, writer_number)};
        return result == DataBaseConditionResult::Refused ? DataBaseConditionResult::Refused : DataBaseConditionResult::Mismatch;
    }

    void WriteMarks(hstring collection_name, const vector<DataBaseKey>& ids, int64_t mark) override
    {
        FO_TRACE_ZONE(Database);

        scoped_lock locker {_directLocker};

        for (size_t chunk_start {0}; chunk_start < ids.size(); chunk_start += MONGO_COMMAND_WRITES_LIMIT) {
            size_t chunk_end {std::min(chunk_start + MONGO_COMMAND_WRITES_LIMIT, ids.size())};
            BsonHolder operation {};

            BuildBsonDocument(operation.Get(), "q", [&](ptr<bson_t> query) {
                BuildBsonDocument(query, "_id", [&](ptr<bson_t> id_filter) {
                    BuildBsonArray(id_filter, "$in", [&](ptr<bson_t> id_list) {
                        for (size_t i {chunk_start}; i < chunk_end; i++) {
                            AppendMongoDbKey(id_list, strex("{}", i - chunk_start), ids[i]);
                        }
                    });
                });
            });
            BuildBsonDocument(operation.Get(), "u", [&](ptr<bson_t> update) { BuildBsonDocument(update, "$max", [&](ptr<bson_t> fields) { ValueToBson(DATABASE_MARK_FIELD, mark, fields, 0); }); });
            ValueToBson("multi", true, operation.Get(), 0);

            BsonHolder command {};
            ValueToBson("update", string(collection_name), command.Get(), 0);
            BuildBsonArray(command.Get(), "updates", [&](ptr<bson_t> operations) { AppendBsonDocument(operations, "0", operation.Get()); });

            auto reply {_directWriter.RunWriteCommand(collection_name, command.Get(), true)};

            if (reply.FailedWrite.has_value()) {
                throw DataBaseException("DbMongo can't mark records", collection_name, reply.ErrorCode, reply.ErrorText);
            }
        }
    }

    auto TryReconnect() -> bool override
    {
        FO_TRACE_ZONE(Database);

        scoped_lock direct_locker {_directLocker};
        scoped_lock batch_locker {_batchLocker};
        scoped_lock read_locker {_readLocker};

        return CheckServer() && ConfirmServer();
    }

    // A dot in a name gets replaced, and then the reverse replacement also takes the names that had the other sign
    auto MakeStoredDocument(const AnyData::Document& doc) const -> AnyData::Document override
    {
        BsonHolder bson {};
        DocumentToBson(doc, bson.Get(), _escapeDot);

        AnyData::Document stored_doc {};
        BsonToDocument(bson.Get(), stored_doc, _escapeDot);
        return stored_doc;
    }

private:
    static auto GetEscapeChar(string_view setting) -> char
    {
        if (setting.length() > 1) {
            throw DataBaseException("DbMongo escape char must be empty or a single character", setting);
        }
        if (setting == ".") {
            throw DataBaseException("DbMongo escape char can't be '.'", setting);
        }

        return setting.empty() ? '\0' : setting.front();
    }

    bool CheckServer() FO_TSA_REQUIRES(_directLocker, _batchLocker, _readLocker)
    {
        if (!_directWriter.CheckServer() || !_batchWriter.CheckServer() || !_reader.CheckServer()) {
            _directWriter.RestartLostWritesWait();
            _batchWriter.RestartLostWritesWait();
            return false;
        }

        return true;
    }

    // A write without an answer may have reached only one server of a replica set, or only its memory. And a primary that has
    // lost its place still answers for a while, so a read would miss what the other connections have already written
    bool ConfirmServer() FO_TSA_REQUIRES(_directLocker, _batchLocker, _readLocker)
    {
        // Both wait for their writes at the same time
        bool direct_writes_over {_directWriter.CheckLostWrites()};
        bool batch_writes_over {_batchWriter.CheckLostWrites()};

        if (!direct_writes_over || !batch_writes_over) {
            return false;
        }

        try {
            _directWriter.ConfirmWrites();
            _batchWriter.ConfirmWrites();
            _reader.ConfirmWrites();
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);
            return false;
        }

        return _directWriter.GetServer() == _batchWriter.GetServer() && _reader.GetServer() == _batchWriter.GetServer();
    }

    // Puts the leading writes of one kind and collection into one command and returns their number
    auto BuildWriteCommand(ptr<bson_t> command, const_span<DataBaseWrite> writes, int64_t writer_number, bool first_is_marked) const -> size_t
    {
        auto type {writes.front().Type};
        hstring collection_name {writes.front().CollectionName};
        bool insert {type == DataBaseChangeType::Insert};
        bool update {type == DataBaseChangeType::Update};
        string_view command_name {"delete"};
        string_view operations_name {"deletes"};
        size_t count {0};

        if (insert) {
            command_name = "insert";
            operations_name = "documents";
        }
        else if (update) {
            command_name = "update";
            operations_name = "updates";
        }

        ValueToBson(command_name, string(collection_name), command, 0);
        BuildBsonArray(command, operations_name, [&](ptr<bson_t> operations) {
            for (const auto& write : writes) {
                if (write.Type != type || write.CollectionName != collection_name || count == MONGO_COMMAND_WRITES_LIMIT) {
                    break;
                }

                BsonHolder operation {};

                if (insert) {
                    AppendMongoDbKey(operation.Get(), "_id", write.RecordId);
                    DocumentToBson(*write.Doc, operation.Get(), _escapeDot);

                    if (write.KnownMark != 0) {
                        ValueToBson(DATABASE_MARK_FIELD, write.KnownMark, operation.Get(), 0);
                    }
                }
                else if (update) {
                    BuildUpdate(operation.Get(), write, writer_number, write.KnownMark != 0 || (first_is_marked && count == 0));
                }
                else {
                    BuildDelete(operation.Get(), write, writer_number);
                }

                if (count != 0 && operations->len + operation.Get()->len > MONGO_COMMAND_SIZE_LIMIT) {
                    break;
                }

                AppendBsonDocument(operations, strex("{}", count), operation.Get());
                count++;
            }
        });

        return count;
    }

    // An update must stop the ordered command when its record is absent or has a higher mark, but an update that finds
    // nothing is not an error. So it is an upsert that fails on an attempt to insert: a new record can't get a null key
    void BuildUpdate(ptr<bson_t> operation, const DataBaseWrite& write, int64_t writer_number, bool marked) const
    {
        BuildBsonDocument(operation, "q", [&](ptr<bson_t> query) {
            AppendMongoDbKey(query, "_id", write.RecordId);

            if (marked) {
                AppendMarkGuard(query, writer_number);
            }
        });
        BuildBsonDocument(operation, "u", [&](ptr<bson_t> update) {
            BuildBsonDocument(update, "$set", [&](ptr<bson_t> fields) { DocumentToBson(*write.Doc, fields, _escapeDot); });
            BuildBsonDocument(update, "$setOnInsert", [](ptr<bson_t> fields) { AppendBsonNull(fields, "_id"); });

            // A filter by the key alone is much faster, and most records have no mark. This fails when there is one
            if (!marked) {
                BuildBsonDocument(update, "$pull", [](ptr<bson_t> fields) { ValueToBson(DATABASE_MARK_FIELD, int64_t {0}, fields, 0); });
            }
        });
        ValueToBson("upsert", true, operation, 0);
    }

    // A higher mark makes the filter fail with a conversion error, which stops the ordered command
    static void BuildDelete(ptr<bson_t> operation, const DataBaseWrite& write, int64_t writer_number)
    {
        string mark_path {strex("${}", DATABASE_MARK_FIELD).str()};

        BuildBsonDocument(operation, "q", [&](ptr<bson_t> query) {
            AppendMongoDbKey(query, "_id", write.RecordId);
            BuildBsonDocument(query, "$expr", [&](ptr<bson_t> expression) {
                BuildBsonArray(expression, "$cond", [&](ptr<bson_t> condition) {
                    BuildBsonDocument(condition, "0", [&](ptr<bson_t> comparison) {
                        BuildBsonArray(comparison, "$gt", [&](ptr<bson_t> operands) {
                            ValueToBson("0", mark_path, operands, 0);
                            ValueToBson("1", writer_number, operands, 0);
                        });
                    });
                    BuildBsonDocument(condition, "1", [&](ptr<bson_t> failure) { ValueToBson("$toObjectId", mark_path, failure, 0); });
                    ValueToBson("2", true, condition, 0);
                });
            });
        });
        ValueToBson("limit", int64_t {1}, operation, 0);
    }

    void BuildConditionCommand(ptr<bson_t> command, const DataBaseWrite& write, const AnyData::Document& expected, int64_t writer_number) const
    {
        bool update {write.Type == DataBaseChangeType::Update};
        BsonHolder operation {};

        BuildBsonDocument(operation.Get(), "q", [&](ptr<bson_t> query) {
            AppendMongoDbKey(query, "_id", write.RecordId);
            AppendMarkGuard(query, writer_number);

            for (auto&& [key, value] : expected) {
                AppendEqualityFilter(query, key, value);
            }
        });

        if (update) {
            BuildBsonDocument(operation.Get(), "u", [&](ptr<bson_t> update_doc) { BuildBsonDocument(update_doc, "$set", [&](ptr<bson_t> fields) { DocumentToBson(*write.Doc, fields, _escapeDot); }); });
        }
        else {
            ValueToBson("limit", int64_t {1}, operation.Get(), 0);
        }

        ValueToBson(update ? "update" : "delete", string(write.CollectionName), command, 0);
        BuildBsonArray(command, update ? "updates" : "deletes", [&](ptr<bson_t> operations) { AppendBsonDocument(operations, "0", operation.Get()); });
    }

    static void AppendMarkGuard(ptr<bson_t> query, int64_t writer_number)
    {
        BuildBsonDocument(query, DATABASE_MARK_FIELD, [&](ptr<bson_t> filter) { BuildBsonDocument(filter, "$not", [&](ptr<bson_t> negation) { ValueToBson("$gt", writer_number, negation, 0); }); });
    }

    // The server also finds equal numbers of other types and arrays that contain the value
    void AppendEqualityFilter(ptr<bson_t> query, string_view key, const AnyData::Value& value) const
    {
        string stored_key {_escapeDot != 0 ? strex(key).replace('.', _escapeDot).str() : string(key)};

        BuildBsonDocument(query, stored_key, [&](ptr<bson_t> filter) {
            ValueToBson("$eq", value, filter, 0);
            BuildBsonArray(filter, "$type", [&](ptr<bson_t> types) {
                switch (value.Type()) {
                case AnyData::ValueType::Int64:
                    ValueToBson("0", string("int"), types, 0);
                    ValueToBson("1", string("long"), types, 0);
                    break;
                case AnyData::ValueType::Float64:
                    ValueToBson("0", string("double"), types, 0);
                    break;
                case AnyData::ValueType::Bool:
                    ValueToBson("0", string("bool"), types, 0);
                    break;
                case AnyData::ValueType::String:
                    ValueToBson("0", string("string"), types, 0);
                    break;
                default:
                    throw DataBaseException("DbMongo can't compare a nested value", key);
                }
            });
            BuildBsonDocument(filter, "$not", [](ptr<bson_t> negation) { ValueToBson("$type", string("array"), negation, 0); });
        });
    }

    char _escapeDot {};
    unique_del_ptr<mongoc_uri_t> _uri;
    unique_del_ptr<mongoc_uri_t> _writerUri;
    // Reads, the commit thread and conditional writes do not wait for each other
    mutable mutex _readLocker {};
    mutable mutex _batchLocker {};
    mutable mutex _directLocker {};
    mutable MongoConnection _reader FO_TSA_GUARDED_BY(_readLocker);
    MongoConnection _batchWriter FO_TSA_GUARDED_BY(_batchLocker);
    MongoConnection _directWriter FO_TSA_GUARDED_BY(_directLocker);
    unordered_set<string> _knownCollections FO_TSA_GUARDED_BY(_readLocker) {};
};

auto DataBaseMongo::Create(ptr<DataBaseSettings> db_settings, string_view uri, string_view db_name, DataBasePanicCallback panic_callback) -> unique_ptr<DataBaseImpl>
{
    InitializeBsonMemory();
    InitializeMongoRuntime();
    return safe_alloc::make_unique<DbMongo>(db_settings, uri, db_name, std::move(panic_callback));
}

static auto ParseMongoUri(string_view uri) -> unique_del_ptr<mongoc_uri_t>
{
    bson_error_t error {};
    string uri_text {uri};
    auto uri_ptr {make_ptr(uri_text.c_str())};
    auto parsed_uri {make_nptr(mongoc_uri_new_with_error(uri_ptr.get(), &error))};

    if (!parsed_uri) {
        // The driver message may quote the URI with its credentials, so only the error identity leaves
        throw DataBaseException("DbMongo Failed to parse URI", error.domain, error.code);
    }

    auto limited_uri {make_unique_del_ptr(make_ptr(parsed_uri.get()), [](ptr<mongoc_uri_t> value) { mongoc_uri_destroy(value.get()); })};

    // On its own the driver waits for five minutes, and without a limit in the URI for ever
    int32_t answer_limit {numeric_cast<int32_t>(MONGO_ANSWER_LIMIT.count())};
    int32_t uri_answer_limit {mongoc_uri_get_option_as_int32(limited_uri.get(), MONGOC_URI_SOCKETTIMEOUTMS, 0)};

    if ((uri_answer_limit <= 0 || uri_answer_limit > answer_limit) && !mongoc_uri_set_option_as_int32(limited_uri.get(), MONGOC_URI_SOCKETTIMEOUTMS, answer_limit)) {
        throw DataBaseException("DbMongo can't limit the time of an answer");
    }

    return limited_uri;
}

static auto MakeWriterUri(ptr<const mongoc_uri_t> uri) -> unique_del_ptr<mongoc_uri_t>
{
    auto writer_uri {make_unique_del_ptr(make_ptr(mongoc_uri_copy(uri.get())), [](ptr<mongoc_uri_t> value) { mongoc_uri_destroy(value.get()); })};

    // The driver may not repeat a command after a silent reconnect: the server could have lost the commands before it, which
    // the last one of a batch confirms
    if (!mongoc_uri_set_option_as_bool(writer_uri.get(), MONGOC_URI_RETRYWRITES, false) || !mongoc_uri_set_option_as_bool(writer_uri.get(), MONGOC_URI_RETRYREADS, false)) {
        throw DataBaseException("DbMongo can't turn off repeated commands of the driver");
    }

    // A writer looks at the records of the batch that it is writing, and the other servers may not have them yet
    auto read_concern {make_unique_del_ptr(make_ptr(mongoc_read_concern_new()), [](ptr<mongoc_read_concern_t> value) { mongoc_read_concern_destroy(value.get()); })};

    if (!mongoc_read_concern_set_level(read_concern.get(), MONGOC_READ_CONCERN_LEVEL_LOCAL)) {
        throw DataBaseException("DbMongo can't set the read concern of a writer");
    }

    mongoc_uri_set_read_concern(writer_uri.get(), read_concern.get());
    return writer_uri;
}

MongoConnection::MongoConnection(ptr<const mongoc_uri_t> uri, string_view db_name, char escape_dot) :
    _dbName {db_name},
    _escapeDot {escape_dot},
    _answerLimit {mongoc_uri_get_option_as_int32(uri.get(), MONGOC_URI_SOCKETTIMEOUTMS, MONGOC_DEFAULT_SOCKETTIMEOUTMS)},
    _client {mongoc_client_new_from_uri(uri.get())}
{
    if (!_client) {
        throw DataBaseException("DbMongo Can't create client");
    }

    auto destroy_client {scope_fail([this]() noexcept { mongoc_client_destroy(_client.get()); })};

    mongoc_client_set_appname(_client.get(), FO_DEV_NAME);
    PrepareWriteOptions(uri);
}

MongoConnection::~MongoConnection()
{
    for (auto& collection : _collections | std::views::values) {
        mongoc_collection_destroy(collection.get());
    }

    mongoc_client_destroy(_client.get());
}

auto MongoConnection::FindCollectionNames() -> unordered_set<string>
{
    FO_TRACE_ZONE(Database);

    auto database {make_unique_del_ptr(make_ptr(mongoc_client_get_database(_client.get(), make_ptr(_dbName.c_str()).get())), [](ptr<mongoc_database_t> value) { mongoc_database_destroy(value.get()); })};
    bson_error_t error {};
    auto names {make_nptr(mongoc_database_get_collection_names_with_opts(database.get(), nullptr, &error))};

    if (!names) {
        throw DataBaseException("DbMongo Can't retreive collections", error.message);
    }

    auto free_names {scope_exit([&names]() noexcept { bson_strfreev(names.get()); })};
    unordered_set<string> collection_names {};

    for (size_t i {0}; names[i] != nullptr; i++) {
        collection_names.emplace(names[i]);
    }

    return collection_names;
}

void MongoConnection::CreateCollection(hstring collection_name)
{
    FO_TRACE_ZONE(Database);

    BsonHolder command {};
    ValueToBson("create", string(collection_name), command.Get(), 0);

    bson_t reply {};
    bson_error_t error {};
    auto aligned_command {std::assume_aligned<BSON_ALIGN_OF_PTR>(command.Get().get())};
    mongoc_client_set_sockettimeoutms(_client.get(), numeric_cast<int32_t>(MONGO_CREATION_ANSWER_LIMIT.count()));
    bool created {mongoc_client_write_command_with_opts(_client.get(), make_ptr(_dbName.c_str()).get(), aligned_command, nullptr, &reply, &error)};
    mongoc_client_set_sockettimeoutms(_client.get(), _answerLimit);
    bson_destroy(&reply);

    // Another process may start with the same new database
    if (!created && error.code != MONGO_ERROR_NAMESPACE_EXISTS) {
        throw DataBaseException("DbMongo Can't create collection", collection_name, error.code, error.message);
    }
}

auto MongoConnection::FindAllKeys(hstring collection_name, DataBaseKeyType key_type) -> vector<DataBaseKey>
{
    FO_TRACE_ZONE(Database);

    BsonHolder filter {};
    BsonHolder opts {};
    BuildBsonDocument(opts.Get(), "projection", [](ptr<bson_t> projection) { ValueToBson("_id", true, projection, 0); });

    auto aligned_filter {std::assume_aligned<BSON_ALIGN_OF_PTR>(filter.Get().get())};
    auto aligned_opts {std::assume_aligned<BSON_ALIGN_OF_PTR>(opts.Get().get())};
    auto cursor {make_nptr(mongoc_collection_find_with_opts(GetCollection(collection_name).get(), aligned_filter, aligned_opts, nullptr))};

    if (!cursor) {
        throw DataBaseException("DbMongo mongoc_collection_find", collection_name);
    }

    auto destroy_cursor {scope_exit([&cursor]() noexcept { mongoc_cursor_destroy(cursor.get()); })};
    vector<DataBaseKey> ids {};
    nptr<const bson_t> document {};

    while (mongoc_cursor_next(cursor.get(), document.get_pp())) {
        FO_VERIFY_AND_THROW(document, "Cursor returned a null document");
        ids.emplace_back(ReadMongoDbKey(document, collection_name, key_type));
    }

    bson_error_t error {};

    if (mongoc_cursor_error(cursor.get(), &error)) {
        throw DataBaseException("DbMongo mongoc_cursor_error", collection_name, error.message);
    }

    return ids;
}

auto MongoConnection::FindRecords(hstring collection_name, DataBaseKeyType key_type, const vector<DataBaseKey>& ids) -> vector<AnyData::Document>
{
    FO_TRACE_ZONE(Database);

    vector<AnyData::Document> docs {vector<AnyData::Document>(ids.size())};
    unordered_map<DataBaseKey, size_t> index_by_id {};

    for (size_t i {0}; i < ids.size(); i++) {
        bool first_request {index_by_id.emplace(ids[i], i).second};
        FO_VERIFY_AND_THROW(first_request, "Batch read requested the same record twice", collection_name, FormatMongoDbKey(ids[i]));
    }

    for (size_t chunk_start {0}; chunk_start < ids.size(); chunk_start += MONGO_BATCH_READ_SIZE) {
        size_t chunk_end {std::min(chunk_start + MONGO_BATCH_READ_SIZE, ids.size())};
        BsonHolder filter {};

        BuildBsonDocument(filter.Get(), "_id", [&](ptr<bson_t> id_filter) {
            BuildBsonArray(id_filter, "$in", [&](ptr<bson_t> id_list) {
                for (size_t i {chunk_start}; i < chunk_end; i++) {
                    AppendMongoDbKey(id_list, strex("{}", i - chunk_start), ids[i]);
                }
            });
        });

        // The server answers a find with 101 documents unless told otherwise, and each further batch is one more round
        // trip; the limit closes the cursor with the last record instead of leaving an empty getMore to find the end
        int64_t chunk_size {numeric_cast<int64_t>(chunk_end - chunk_start)};
        BsonHolder opts {};
        ValueToBson("batchSize", chunk_size, opts.Get(), 0);
        ValueToBson("limit", chunk_size, opts.Get(), 0);

        auto aligned_filter {std::assume_aligned<BSON_ALIGN_OF_PTR>(filter.Get().get())};
        auto aligned_opts {std::assume_aligned<BSON_ALIGN_OF_PTR>(opts.Get().get())};
        auto cursor {make_nptr(mongoc_collection_find_with_opts(GetCollection(collection_name).get(), aligned_filter, aligned_opts, nullptr))};

        if (!cursor) {
            throw DataBaseException("DbMongo mongoc_collection_find", collection_name);
        }

        auto destroy_cursor {scope_exit([&cursor]() noexcept { mongoc_cursor_destroy(cursor.get()); })};
        nptr<const bson_t> bson {};

        while (mongoc_cursor_next(cursor.get(), bson.get_pp())) {
            FO_VERIFY_AND_THROW(bson, "Cursor returned a null document");
            auto it {index_by_id.find(ReadMongoDbKey(bson, collection_name, key_type))};
            FO_VERIFY_AND_THROW(it != index_by_id.end(), "Batch read returned a record that was not requested", collection_name);
            BsonToDocument(bson, docs[it->second], _escapeDot);
        }

        bson_error_t error {};

        if (mongoc_cursor_error(cursor.get(), &error)) {
            throw DataBaseException("DbMongo mongoc_cursor_error", collection_name, error.message);
        }
    }

    return docs;
}

auto MongoConnection::RunWriteCommand(string_view collection_name, ptr<const bson_t> command, bool last_of_batch) -> MongoWriteReply
{
    FO_TRACE_ZONE(Database);

    auto invalid_reply {[]() { return DataBaseException("DbMongo got an unexpected reply to a write command"); }};

    // In the middle of a batch the driver may not go over to a new primary, which could lack the changes before this one
    uint32_t server_id {_batchServerId != 0 ? std::exchange(_batchServerId, uint32_t {0}) : SelectWriteServer()};
    BsonHolder opts {};
    auto aligned_opts {std::assume_aligned<BSON_ALIGN_OF_PTR>(opts.Get().get())};
    auto aligned_base_opts {std::assume_aligned<BSON_ALIGN_OF_PTR>(SelectWriteOptions(last_of_batch).get())};

    if (!bson_concat(aligned_opts, aligned_base_opts)) {
        throw DataBaseException("DbMongo bson_concat");
    }

    ValueToBson("serverId", numeric_cast<int64_t>(server_id), opts.Get(), 0);

    string server_process {FindServerProcess()};
    bson_t reply {};
    bson_error_t error {};
    auto aligned_command {std::assume_aligned<BSON_ALIGN_OF_PTR>(command.get())};
    bool ok {mongoc_client_write_command_with_opts(_client.get(), make_ptr(_dbName.c_str()).get(), aligned_command, aligned_opts, &reply, &error)};
    auto destroy_reply {scope_exit([&reply]() noexcept { bson_destroy(&reply); })};
    bson_iter_t iter {};

    if (!ok) {
        _confirmationCollection = string(collection_name);

        // A command without an answer may still be running, and nothing else can be written until it is over
        if (error.domain != MONGOC_ERROR_SERVER_SELECTION && !bson_iter_init_find(&iter, &reply, "ok")) {
            _writeLost = true;
            _lostWriteProcess = std::move(server_process);
            _serverReturnTime = {};
        }

        throw DataBaseException("DbMongo write command failed", error.domain, error.code, error.message);
    }

    MongoWriteReply result {};

    if (!bson_iter_init_find(&iter, &reply, "n") || !BSON_ITER_HOLDS_NUMBER(&iter)) {
        throw invalid_reply();
    }

    result.MatchedRecords = numeric_cast<size_t>(bson_iter_as_int64(&iter));

    // This server may not have what the former one has taken, and the other connections may still work with the former one
    string server {FindServer(&reply)};

    if (!_server.empty() && server != _server) {
        throw DataBaseException("DbMongo server has changed");
    }

    _server = std::move(server);

    if (bson_iter_init_find(&iter, &reply, "writeErrors")) {
        bson_iter_t errors_iter {};
        bson_iter_t error_iter {};

        if (!bson_iter_recurse(&iter, &errors_iter) || !bson_iter_next(&errors_iter) || !bson_iter_recurse(&errors_iter, &error_iter)) {
            throw invalid_reply();
        }

        while (bson_iter_next(&error_iter)) {
            string_view key {bson_iter_key(&error_iter)};

            if (key == "index") {
                result.FailedWrite = numeric_cast<size_t>(bson_iter_as_int64(&error_iter));
            }
            else if (key == "code") {
                result.ErrorCode = numeric_cast<int32_t>(bson_iter_as_int64(&error_iter));
            }
            else if (key == "errmsg" && BSON_ITER_HOLDS_UTF8(&error_iter)) {
                result.ErrorText = bson_iter_utf8(&error_iter, nullptr);
            }
        }

        if (!result.FailedWrite.has_value()) {
            throw invalid_reply();
        }
    }

    if (!last_of_batch) {
        _batchServerId = server_id;
    }

    return result;
}

void MongoConnection::ConfirmWrites()
{
    FO_TRACE_ZONE(Database);

    BsonHolder operation {};
    BuildBsonDocument(operation.Get(), "q", [](ptr<bson_t> query) { AppendBsonNull(query, "_id"); });
    BuildBsonDocument(operation.Get(), "u", [](ptr<bson_t> update) { BuildBsonDocument(update, "$set", [](ptr<bson_t> fields) { ValueToBson(DATABASE_MARK_FIELD, int64_t {0}, fields, 0); }); });

    BsonHolder command {};
    ValueToBson("update", _confirmationCollection, command.Get(), 0);
    BuildBsonArray(command.Get(), "updates", [&](ptr<bson_t> operations) { AppendBsonDocument(operations, "0", operation.Get()); });

    // Without an answer it may be running for a while too, but there is nothing in it to wait for
    auto forget_write {scope_fail([this]() noexcept { _writeLost = false; })};
    auto reply {RunWriteCommand(_confirmationCollection, command.Get(), true)};

    if (reply.FailedWrite.has_value()) {
        throw DataBaseException("DbMongo can't confirm the writes of the server", reply.ErrorCode, reply.ErrorText);
    }
}

// Returns false while the server does not answer
auto MongoConnection::CheckServer() -> bool
{
    FO_TRACE_ZONE(Database);

    BsonHolder command {};
    ValueToBson("ping", int64_t {1}, command.Get(), 0);

    bson_t reply {};
    bson_error_t error {};
    auto aligned_command {std::assume_aligned<BSON_ALIGN_OF_PTR>(command.Get().get())};
    mongoc_client_set_sockettimeoutms(_client.get(), numeric_cast<int32_t>(MONGO_PING_ANSWER_LIMIT.count()));
    bool ok {mongoc_client_command_simple(_client.get(), "admin", aligned_command, nullptr, &reply, &error)};
    mongoc_client_set_sockettimeoutms(_client.get(), _answerLimit);
    bson_destroy(&reply); // The driver initializes the reply on failure too

    auto server {make_nptr(ok ? mongoc_client_select_server(_client.get(), true, nullptr, &error) : nullptr)};

    if (!server) {
        logging::write("Mongo reconnect probe failed: {}", error.message);
        return false;
    }

    _standaloneServer = string_view {mongoc_server_description_type(server.get())} == "Standalone";
    mongoc_server_description_destroy(server.get());
    _batchServerId = 0;
    _server = {};
    return true;
}

void MongoConnection::PrepareWriteOptions(ptr<const mongoc_uri_t> uri)
{
    auto destroy_concern {[](ptr<mongoc_write_concern_t> value) { mongoc_write_concern_destroy(value.get()); }};

    auto plain_concern {make_unique_del_ptr(make_ptr(mongoc_write_concern_new()), destroy_concern)};
    mongoc_write_concern_set_w(plain_concern.get(), 1);
    AppendWriteOptions(_plainOpts.Get(), plain_concern);

    auto journaled_concern {make_unique_del_ptr(make_ptr(mongoc_write_concern_copy(plain_concern.get())), destroy_concern)};
    mongoc_write_concern_set_journal(journaled_concern.get(), true);
    AppendWriteOptions(_journaledOpts.Get(), journaled_concern);

    auto replicated_concern {make_unique_del_ptr(make_ptr(mongoc_write_concern_copy(mongoc_uri_get_write_concern(uri.get()))), destroy_concern)};

    // A replica set must not lose an acknowledged change together with its primary
    if (mongoc_write_concern_get_w(replicated_concern.get()) == MONGOC_WRITE_CONCERN_W_DEFAULT) {
        mongoc_write_concern_set_w(replicated_concern.get(), MONGOC_WRITE_CONCERN_W_MAJORITY);
    }
    if (mongoc_write_concern_get_wtimeout_int64(replicated_concern.get()) == 0) {
        mongoc_write_concern_set_wtimeout_int64(replicated_concern.get(), MONGO_COMMAND_TIME_LIMIT.count());
    }

    mongoc_write_concern_set_journal(replicated_concern.get(), true);
    AppendWriteOptions(_replicatedOpts.Get(), replicated_concern);
}

void MongoConnection::AppendWriteOptions(ptr<bson_t> opts, ptr<mongoc_write_concern_t> write_concern)
{
    ValueToBson("ordered", true, opts, 0);
    ValueToBson("maxTimeMS", numeric_cast<int64_t>(MONGO_COMMAND_TIME_LIMIT.count()), opts, 0);

    auto aligned_opts {std::assume_aligned<BSON_ALIGN_OF_PTR>(opts.get())};

    if (!mongoc_write_concern_append(write_concern.get(), aligned_opts)) {
        throw DataBaseException("DbMongo mongoc_write_concern_append");
    }
}

auto MongoConnection::SelectWriteOptions(bool last_of_batch) const -> ptr<const bson_t>
{
    // While nobody can tell whether the server is still the same, which a router never does, every command waits
    bool waits {last_of_batch || _server.empty()};

    // A standalone server has no majority to wait for, and asked for one it answers before the journal is on the disk
    if (_standaloneServer) {
        return waits ? _journaledOpts.Get() : _plainOpts.Get();
    }

    return waits ? _replicatedOpts.Get() : _plainOpts.Get();
}

auto MongoConnection::SelectWriteServer() -> uint32_t
{
    bson_error_t error {};
    auto server {make_nptr(mongoc_client_select_server(_client.get(), true, nullptr, &error))};

    if (!server) {
        throw DataBaseException("DbMongo has no server for writes", error.domain, error.code, error.message);
    }

    uint32_t server_id {mongoc_server_description_id(server.get())};
    mongoc_server_description_destroy(server.get());
    return server_id;
}

// Returns false while a write whose answer was lost may still be running on the server, which already answers
auto MongoConnection::CheckLostWrites() -> bool
{
    FO_TRACE_ZONE(Database);

    if (!_writeLost) {
        return true;
    }

    nanotime time {nanotime::now()};

    // A suspended server takes the write up only when it is back
    if (!_serverReturnTime) {
        _serverReturnTime = time;
    }

    // A server that has been restarted knows nothing of the write, and a new primary takes nothing more from the former one
    string server_process {FindServerProcess()};
    bool process_changed {!_lostWriteProcess.empty() && !server_process.empty() && server_process != _lostWriteProcess};

    if (!process_changed && time - _serverReturnTime < MONGO_OLD_WRITES_TIME) {
        return false;
    }

    _writeLost = false;
    _serverReturnTime = {};
    return true;
}

// The server has gone again, and with it the time that the lost writes had to end
void MongoConnection::RestartLostWritesWait()
{
    _serverReturnTime = {};
}

auto MongoConnection::GetCollection(hstring collection_name) -> ptr<mongoc_collection_t>
{
    if (auto it {_collections.find(collection_name.as_str())}; it != _collections.end()) {
        return it->second;
    }

    auto collection {make_ptr(mongoc_client_get_collection(_client.get(), make_ptr(_dbName.c_str()).get(), collection_name.c_str()))};
    _collections.emplace(string(collection_name), collection);
    return collection;
}

auto MongoConnection::FindServer(ptr<const bson_t> reply) const -> string
{
    bson_iter_t iter {};
    auto aligned_reply {std::assume_aligned<BSON_ALIGN_OF_PTR>(reply.get())};

    if (bson_iter_init_find(&iter, aligned_reply, "electionId") && BSON_ITER_HOLDS_OID(&iter)) {
        return FormatObjectId(bson_iter_oid(&iter));
    }

    return _standaloneServer ? FindServerProcess() : string {};
}

// The driver asks the server about itself on every new connection, so this is the process that the current one leads to.
// Behind a router nobody knows it
auto MongoConnection::FindServerProcess() const -> string
{
    size_t servers_count {0};
    auto servers {make_nptr(mongoc_client_get_server_descriptions(_client.get(), &servers_count))};
    auto destroy_servers {scope_exit([&]() noexcept { mongoc_server_descriptions_destroy_all(servers.get(), servers_count); })};

    for (size_t i {0}; i < servers_count; i++) {
        string_view type {mongoc_server_description_type(servers[i])};
        bson_iter_t iter {};
        bson_iter_t id_iter {};

        if (type != "RSPrimary" && type != "Standalone") {
            continue;
        }
        if (bson_iter_init(&iter, mongoc_server_description_hello_response(servers[i])) && bson_iter_find_descendant(&iter, "topologyVersion.processId", &id_iter) && BSON_ITER_HOLDS_OID(&id_iter)) {
            return FormatObjectId(bson_iter_oid(&id_iter));
        }
    }

    return {};
}

// Once per process and never undone. mongoc_init and mongoc_cleanup are each one-shot: a cleanup frees the
// handshake data and its lock, and no later init restores them, so a second database would run on freed state
static void InitializeMongoRuntime()
{
    static std::once_flag once {};
    std::call_once(once, [] {
        mongoc_init();
        mongoc_log_set_handler(&MongoLogHandler, nullptr);
    });
}

static void MongoLogHandler(mongoc_log_level_t log_level, const char* log_domain, const char* message, void* user_data)
{
    ignore_unused(user_data);

    auto domain_text {make_nptr(log_domain)};
    auto message_text {make_nptr(message)};
    string_view domain {domain_text ? string_view(domain_text.get()) : string_view("mongoc")};
    string_view text {message_text ? string_view(message_text.get()) : string_view()};

    safe_call([&] {
        switch (log_level) {
        case MONGOC_LOG_LEVEL_ERROR:
        case MONGOC_LOG_LEVEL_CRITICAL:
            logging::write(logging::type::error, "Mongo driver [{}]: {}", domain, text);
            break;
        case MONGOC_LOG_LEVEL_WARNING:
            logging::write(logging::type::warning, "Mongo driver [{}]: {}", domain, text);
            break;
        case MONGOC_LOG_LEVEL_MESSAGE:
        case MONGOC_LOG_LEVEL_INFO:
            logging::write("Mongo driver [{}]: {}", domain, text);
            break;
        default:
            break;
        }
    });
}

static auto BsonMalloc(size_t size) noexcept -> void*
{
    return safe_alloc::malloc_raw(size).get();
}

static auto BsonCalloc(size_t num, size_t size) noexcept -> void*
{
    return safe_alloc::calloc_raw(num, size).get();
}

static auto BsonRealloc(void* mem, size_t size) noexcept -> void*
{
    return safe_alloc::realloc_raw(mem, size).get();
}

static void BsonFree(void* mem) noexcept
{
    safe_alloc::free_raw(mem);
}

// bson frees every block through the plain free member, so the aligned path must stay free()-compatible — on
// Windows without rpmalloc it is not, which is why bson's own vtable also falls back to plain malloc
static auto BsonAlignedAlloc(size_t alignment, size_t size) noexcept -> void*
{
#if FO_HAVE_RPMALLOC || !FO_WINDOWS
    return safe_alloc::malloc_aligned_raw(size, alignment).get();
#else
    ignore_unused(alignment);

    return safe_alloc::malloc_raw(size).get();
#endif
}

static void InitializeBsonMemory() noexcept
{
    static std::once_flag once {};
    std::call_once(once, [] {
        bson_mem_vtable_t vtable {};
        vtable.malloc = &BsonMalloc;
        vtable.calloc = &BsonCalloc;
        vtable.realloc = &BsonRealloc;
        vtable.free = &BsonFree;
        vtable.aligned_alloc = &BsonAlignedAlloc;
        bson_mem_set_vtable(&vtable);
    });
}

static void AppendBsonNull(ptr<bson_t> bson, string_view key)
{
    auto aligned_bson {std::assume_aligned<BSON_ALIGN_OF_PTR>(bson.get())};

    if (!bson_append_null(aligned_bson, key.data(), numeric_cast<int32_t>(key.length()))) {
        throw DataBaseException("DbMongo bson_append_null", key);
    }
}

static void AppendBsonDocument(ptr<bson_t> bson, string_view key, ptr<const bson_t> value)
{
    auto aligned_bson {std::assume_aligned<BSON_ALIGN_OF_PTR>(bson.get())};
    auto aligned_value {std::assume_aligned<BSON_ALIGN_OF_PTR>(value.get())};

    if (!bson_append_document(aligned_bson, key.data(), numeric_cast<int32_t>(key.length()), aligned_value)) {
        throw DataBaseException("DbMongo bson_append_document", key);
    }
}

template<typename T>
static void BuildBsonDocument(ptr<bson_t> bson, string_view key, const T& fill)
{
    auto aligned_bson {std::assume_aligned<BSON_ALIGN_OF_PTR>(bson.get())};
    bson_t child {};

    if (!bson_append_document_begin(aligned_bson, key.data(), numeric_cast<int32_t>(key.length()), &child)) {
        throw DataBaseException("DbMongo bson_append_document_begin", key);
    }

    fill(ptr<bson_t> {&child});

    if (!bson_append_document_end(aligned_bson, &child)) {
        throw DataBaseException("DbMongo bson_append_document_end", key);
    }
}

template<typename T>
static void BuildBsonArray(ptr<bson_t> bson, string_view key, const T& fill)
{
    auto aligned_bson {std::assume_aligned<BSON_ALIGN_OF_PTR>(bson.get())};
    bson_t child {};

    if (!bson_append_array_unsafe_begin(aligned_bson, key.data(), numeric_cast<int32_t>(key.length()), &child)) {
        throw DataBaseException("DbMongo bson_append_array_unsafe_begin", key);
    }

    fill(ptr<bson_t> {&child});

    if (!bson_append_array_end(aligned_bson, &child)) {
        throw DataBaseException("DbMongo bson_append_array_end", key);
    }
}

static void AppendMongoDbKey(ptr<bson_t> bson, string_view field_name, const DataBaseKey& key)
{
    if (std::holds_alternative<ident_t>(key)) {
        ValueToBson(field_name, std::get<ident_t>(key).underlying_value(), bson, 0);
    }
    else {
        ValueToBson(field_name, std::get<string>(key), bson, 0);
    }
}

static auto ReadMongoDbKey(ptr<const bson_t> bson, hstring collection_name, DataBaseKeyType key_type) -> DataBaseKey
{
    bson_iter_t iter {};
    auto aligned_bson {std::assume_aligned<BSON_ALIGN_OF_PTR>(bson.get())};

    if (!bson_iter_init_find(&iter, aligned_bson, "_id")) {
        throw DataBaseException("DbMongo record without _id", collection_name);
    }

    if (key_type == DataBaseKeyType::IntId && BSON_ITER_HOLDS_INT64(&iter)) {
        return ident_t {bson_iter_int64(&iter)};
    }

    if (key_type == DataBaseKeyType::String && BSON_ITER_HOLDS_UTF8(&iter)) {
        uint32_t len {0};
        auto value {make_nptr(bson_iter_utf8(&iter, &len))};

        if (!value || len == 0) {
            throw DataBaseException("DbMongo invalid string key", collection_name);
        }

        return string(value.get(), len);
    }

    throw DataBaseException("DbMongo invalid key type in collection", collection_name, key_type == DataBaseKeyType::IntId ? "Id" : "String", static_cast<int32_t>(bson_iter_type(&iter)));
}

static auto FormatMongoDbKey(const DataBaseKey& key) -> string
{
    return strex("{}", key).str();
}

static auto FormatObjectId(ptr<const bson_oid_t> id) -> string
{
    array<char, 25> text {};
    bson_oid_to_string(id.get(), text.data());
    return text.data();
}

static void ValueToBson(string_view key, const AnyData::Value& value, ptr<bson_t> bson, char escape_dot)
{
    strex key_buf {strex(key)};
    string_view escaped_key {escape_dot != 0 ? key_buf.replace('.', escape_dot).strv() : key};
    string_view key_data {escaped_key};
    int32_t key_len {numeric_cast<int32_t>(escaped_key.length())};
    auto key_ptr {make_nptr(key_data.data())};
    auto aligned_bson {std::assume_aligned<BSON_ALIGN_OF_PTR>(bson.get())};

    if (value.Type() == AnyData::ValueType::Int64) {
        if (!bson_append_int64(aligned_bson, key_ptr.get(), key_len, value.AsInt64())) {
            throw DataBaseException("ValueToBson bson_append_int64", key, value.AsInt64());
        }
    }
    else if (value.Type() == AnyData::ValueType::Float64) {
        float64_t double_value {value.AsDouble()};

        if (!std::isfinite(double_value)) {
            throw DataBaseException("ValueToBson non-finite double", key, double_value);
        }
        if (!bson_append_double(aligned_bson, key_ptr.get(), key_len, double_value)) {
            throw DataBaseException("ValueToBson bson_append_double", key, double_value);
        }
    }
    else if (value.Type() == AnyData::ValueType::Bool) {
        if (!bson_append_bool(aligned_bson, key_ptr.get(), key_len, value.AsBool())) {
            throw DataBaseException("ValueToBson bson_append_bool", key, value.AsBool());
        }
    }
    else if (value.Type() == AnyData::ValueType::String) {
        string_view value_str {value.AsString()};

        if (!bson_append_utf8(aligned_bson, key_ptr.get(), key_len, value_str.data(), numeric_cast<int32_t>(value_str.length()))) {
            throw DataBaseException("ValueToBson bson_append_utf8", key, value_str);
        }
    }
    else if (value.Type() == AnyData::ValueType::Array) {
        bson_t bson_arr {};

        if (!bson_append_array_unsafe_begin(aligned_bson, key_ptr.get(), key_len, &bson_arr)) {
            throw DataBaseException("ValueToBson bson_append_array_unsafe_begin", key);
        }

        const auto& arr {value.AsArray()};
        size_t arr_index {0};

        for (const auto& arr_entry : arr) {
            string arr_key {static_cast<string&&>(strex("{}", arr_index++))};
            ValueToBson(arr_key, arr_entry, &bson_arr, escape_dot);
        }

        if (!bson_append_array_end(aligned_bson, &bson_arr)) {
            throw DataBaseException("ValueToBson bson_append_array_end");
        }
    }
    else if (value.Type() == AnyData::ValueType::Dict) {
        bson_t bson_doc {};

        if (!bson_append_document_begin(aligned_bson, key_ptr.get(), key_len, &bson_doc)) {
            throw DataBaseException("ValueToBson bson_append_bool", key);
        }

        const auto& dict {value.AsDict()};

        for (auto&& [dict_key, dict_value] : dict) {
            ValueToBson(dict_key, dict_value, &bson_doc, escape_dot);
        }

        if (!bson_append_document_end(aligned_bson, &bson_doc)) {
            throw DataBaseException("ValueToBson bson_append_document_end");
        }
    }
    else {
        FO_UNREACHABLE_PLACE();
    }
}

static void DocumentToBson(const AnyData::Document& doc, ptr<bson_t> bson, char escape_dot)
{
    for (auto&& [doc_key, doc_value] : doc) {
        ValueToBson(doc_key, doc_value, bson, escape_dot);
    }
}

static auto BsonToValue(ptr<bson_iter_t> iter, char escape_dot) -> AnyData::Value
{
    auto value {make_ptr(bson_iter_value(iter.get()))};

    if (value->value_type == BSON_TYPE_INT32) {
        return numeric_cast<int64_t>(value->value.v_int32);
    }
    else if (value->value_type == BSON_TYPE_INT64) {
        return value->value.v_int64;
    }
    else if (value->value_type == BSON_TYPE_DOUBLE) {
        float64_t double_value {value->value.v_double};

        if (!std::isfinite(double_value)) {
            throw DataBaseException("BsonToValue non-finite double", bson_iter_key(iter.get()), double_value);
        }

        return double_value;
    }
    else if (value->value_type == BSON_TYPE_BOOL) {
        return value->value.v_bool;
    }
    else if (value->value_type == BSON_TYPE_UTF8) {
        return string(value->value.v_utf8.str, value->value.v_utf8.len);
    }
    else if (value->value_type == BSON_TYPE_ARRAY) {
        bson_iter_t arr_iter {};

        if (!bson_iter_recurse(iter.get(), &arr_iter)) {
            throw DataBaseException("BsonToValue bson_iter_recurse");
        }

        AnyData::Array arr {};

        while (bson_iter_next(&arr_iter)) {
            auto arr_entry {BsonToValue(&arr_iter, escape_dot)};
            arr.EmplaceBack(std::move(arr_entry));
        }

        return arr;
    }
    else if (value->value_type == BSON_TYPE_DOCUMENT) {
        bson_iter_t doc_iter {};

        if (!bson_iter_recurse(iter.get(), &doc_iter)) {
            throw DataBaseException("BsonToValue bson_iter_recurse");
        }

        AnyData::Dict dict {};

        while (bson_iter_next(&doc_iter)) {
            auto key {make_ptr(bson_iter_key(&doc_iter))};
            string unescaped_key {escape_dot != 0 ? strex(key.get()).replace(escape_dot, '.') : string(key.get())};
            auto dict_value {BsonToValue(&doc_iter, escape_dot)};
            dict.Emplace(std::move(unescaped_key), std::move(dict_value));
        }

        return dict;
    }
    else {
        throw DataBaseException("BsonToValue Invalid type", value->value_type);
    }
}

static void BsonToDocument(ptr<const bson_t> bson, AnyData::Document& doc, char escape_dot)
{
    bson_iter_t iter {};
    auto aligned_bson {std::assume_aligned<BSON_ALIGN_OF_PTR>(bson.get())};

    if (!bson_iter_init(&iter, aligned_bson)) {
        throw DataBaseException("BsonToDocument bson_iter_init");
    }

    while (bson_iter_next(&iter)) {
        auto key {make_ptr(bson_iter_key(&iter))};
        string_view key_text {key.get()};

        if (key_text == "_id") {
            continue;
        }

        auto value {BsonToValue(&iter, escape_dot)};
        bool raw_key {escape_dot == 0 || key_text == DATABASE_MARK_FIELD};
        string unescaped_key {raw_key ? string(key_text) : strex(key_text).replace(escape_dot, '.').str()};
        doc.Emplace(std::move(unescaped_key), std::move(value));
    }
}

FO_GCC_IGNORE_WARNINGS_POP()
FO_CLANG_IGNORE_WARNINGS_POP()

FO_END_NAMESPACE
#endif
