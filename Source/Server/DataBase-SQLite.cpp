// FOnline Engine
// SPDX-License-Identifier: MIT

#include "DataBase-SQLite.h"

#if FO_DATABASE_SQLITE

FO_DISABLE_WARNINGS_PUSH()
#include "sqlite3.h"
FO_DISABLE_WARNINGS_POP()

#include "DataBaseSerialization.h"
#include "WinApiUndef.inc"

FO_BEGIN_NAMESPACE

// SQLite hands xFree/xRealloc/xSize only the pointer, so the usable size is carried in a header ahead
// of every block. Eight bytes keeps the payload on the alignment plain malloc would have given
struct SqliteAllocHeader
{
    uint64_t Size {};
};

static_assert(sizeof(SqliteAllocHeader) == 8);
static_assert(alignof(SqliteAllocHeader) <= 8);

// The single place that steps back from the payload SQLite sees to the header in front of it
static auto SqliteAllocHeaderOf(void* payload) noexcept -> nptr<SqliteAllocHeader>
{
    auto bytes {make_nptr(payload).reinterpret_as<uint8_t>()};

    if (!bytes) {
        return {};
    }

    return make_nptr(bytes.get() - sizeof(SqliteAllocHeader)).reinterpret_as<SqliteAllocHeader>();
}

static auto SqliteMemMalloc(int32_t size) -> void*
{
    if (size <= 0) {
        return nullptr;
    }

    size_t total {numeric_cast<size_t>(size) + sizeof(SqliteAllocHeader)};
    auto block {safe_alloc::malloc_raw(total).reinterpret_as<uint8_t>()};
    auto header {block.reinterpret_as<SqliteAllocHeader>()};
    header->Size = numeric_cast<uint64_t>(size);
    return block.get() + sizeof(SqliteAllocHeader);
}

static void SqliteMemFree(void* mem)
{
    auto header {SqliteAllocHeaderOf(mem)};

    if (!header) {
        return;
    }

    safe_alloc::free_raw(header.void_cast());
}

static auto SqliteMemRealloc(void* mem, int32_t size) -> void*
{
    if (mem == nullptr) {
        return SqliteMemMalloc(size);
    }
    if (size <= 0) {
        SqliteMemFree(mem);
        return nullptr;
    }

    auto base {SqliteAllocHeaderOf(mem)};
    size_t total {numeric_cast<size_t>(size) + sizeof(SqliteAllocHeader)};
    auto moved {safe_alloc::realloc_raw(base.void_cast(), total).reinterpret_as<uint8_t>()};
    auto header {moved.reinterpret_as<SqliteAllocHeader>()};
    header->Size = numeric_cast<uint64_t>(size);
    return moved.get() + sizeof(SqliteAllocHeader);
}

static auto SqliteMemSize(void* mem) -> int32_t
{
    auto header {SqliteAllocHeaderOf(mem)};

    if (!header) {
        return 0;
    }

    return numeric_cast<int32_t>(header->Size);
}

static auto SqliteMemRoundup(int32_t size) -> int32_t
{
    if (size <= 0) {
        return 0;
    }

    constexpr int32_t alignment {8};

    if (size > std::numeric_limits<int32_t>::max() - (alignment - 1)) {
        return 0;
    }

    return (size + alignment - 1) & ~(alignment - 1);
}

static auto SqliteMemInit(void* app_data) -> int32_t
{
    ignore_unused(app_data);
    return SQLITE_OK;
}

static void SqliteMemShutdown(void* app_data)
{
    ignore_unused(app_data);
}

void DataBaseSQLite::InitializeRuntime()
{
    static std::once_flag once {};
    static int32_t init_result {SQLITE_OK};

    std::call_once(once, [] {
        sqlite3_mem_methods methods {};
        methods.xMalloc = &SqliteMemMalloc;
        methods.xFree = &SqliteMemFree;
        methods.xRealloc = &SqliteMemRealloc;
        methods.xSize = &SqliteMemSize;
        methods.xRoundup = &SqliteMemRoundup;
        methods.xInit = &SqliteMemInit;
        methods.xShutdown = &SqliteMemShutdown;

        int32_t config {sqlite3_config(SQLITE_CONFIG_MALLOC, &methods)};

        if (config != SQLITE_OK) {
            init_result = config;
            return;
        }

        init_result = sqlite3_initialize();
    });

    FO_VERIFY_AND_THROW(init_result == SQLITE_OK, "Can't initialize SQLite", init_result);
}

// Ids one batch read binds to a single `key IN (...)` statement, far below SQLITE_MAX_VARIABLE_NUMBER
static constexpr size_t SQLITE_BATCH_READ_SIZE {1000};
// How long one process waits for the write transaction of another one. A busy process leaves the file free only for
// moments, which the pauses of SQLite itself, up to 100 ms, would miss for too long
static constexpr std::chrono::milliseconds SQLITE_LOCK_WAIT_TIMEOUT {30000};
static constexpr std::chrono::milliseconds SQLITE_LOCK_POLL_INTERVAL {1};

class DbSQLite final : public DataBaseImpl
{
public:
    DbSQLite() = delete;
    DbSQLite(const DbSQLite&) = delete;
    DbSQLite(DbSQLite&&) noexcept = delete;
    auto operator=(const DbSQLite&) = delete;
    auto operator=(DbSQLite&&) noexcept = delete;

    explicit DbSQLite(ptr<DataBaseSettings> db_settings, string_view storage_dir, DataBasePanicCallback panic_callback) :
        DataBaseImpl(db_settings, std::move(panic_callback)),
        _storageDir {fs::make_writable_path(db_settings->Common.UserWritablePath, storage_dir)},
        _shared {fs::is_absolute_path(storage_dir)}
    {
        DataBaseSQLite::InitializeRuntime();
        (void)fs::create_directories(_storageDir);
        OpenDataBase();

        // Without the thread there is no storage, and no destructor that would close its handles
        auto close_handles {scope_fail([this]() noexcept { CloseDataBase(); })};

        StartCommitThread();
    }

    ~DbSQLite() override
    {
        // The commit thread drives this backend, so it must be stopped before the handles close
        StopCommitThread();
        CloseDataBase();
    }

    // The locks of the file work between the processes of one machine, but a relative directory is another one for every
    // process with a writable root of its own
    [[nodiscard]] auto IsShared() const noexcept -> bool override { return _shared; }

protected:
    auto GetStringKeyEscaping() const noexcept -> DataBaseStringKeyEscaping override { return DataBaseStringKeyEscaping::Hex; }

    void EnsureCollection(hstring collection_name, DataBaseKeyType key_type) override
    {
        ignore_unused(key_type);

        scoped_lock locker {_writeLocker};

        Execute(GetWriter(), strex("CREATE TABLE IF NOT EXISTS {} (key BLOB PRIMARY KEY NOT NULL, value BLOB NOT NULL) WITHOUT ROWID", QuoteIdentifier(collection_name.as_str())).str(), collection_name);
    }

    auto GetAllRecordIds(hstring collection_name) const -> vector<DataBaseKey> override
    {
        FO_TRACE_ZONE(Database);

        DataBaseKeyType key_type {GetCollectionKeyType(collection_name)};

        scoped_lock locker {_readLocker};

        Statement stmt {GetReader(), strex("SELECT key FROM {}", QuoteIdentifier(collection_name.as_str())).str(), collection_name};
        vector<DataBaseKey> ids {};

        while (stmt.Step()) {
            ids.emplace_back(ParseSqliteKey(stmt.ColumnBlob(0), key_type));
        }

        return ids;
    }

    auto GetRecords(hstring collection_name, const vector<DataBaseKey>& ids) const -> vector<AnyData::Document> override
    {
        FO_TRACE_ZONE(Database);

        DataBaseKeyType key_type {GetCollectionKeyType(collection_name)};
        vector<AnyData::Document> docs {ids.size()};
        unordered_map<DataBaseKey, size_t> index_by_id {};

        for (size_t i {0}; i < ids.size(); i++) {
            bool first_request {index_by_id.emplace(ids[i], i).second};
            FO_VERIFY_AND_THROW(first_request, "Batch read requested the same record twice", collection_name, FormatSqliteDbKey(ids[i]));
        }

        scoped_lock locker {_readLocker};

        for (size_t chunk_start {0}; chunk_start < ids.size(); chunk_start += SQLITE_BATCH_READ_SIZE) {
            size_t chunk_end {std::min(chunk_start + SQLITE_BATCH_READ_SIZE, ids.size())};
            string placeholders {};

            for (size_t i {chunk_start}; i < chunk_end; i++) {
                placeholders += i == chunk_start ? "?" : ", ?";
            }

            Statement stmt {GetReader(), strex("SELECT key, value FROM {} WHERE key IN ({})", QuoteIdentifier(collection_name.as_str()), placeholders).str(), collection_name};

            for (size_t i {chunk_start}; i < chunk_end; i++) {
                stmt.BindBlob(numeric_cast<int32_t>(i - chunk_start + 1), MakeSqliteKey(ids[i], key_type));
            }

            while (stmt.Step()) {
                DataBaseKey id {ParseSqliteKey(stmt.ColumnBlob(0), key_type)};
                auto it {index_by_id.find(id)};
                FO_VERIFY_AND_THROW(it != index_by_id.end(), "Batch read returned a record that was not requested", collection_name, FormatSqliteDbKey(id));
                docs[it->second] = DataBaseSerialization::FromCbor(stmt.ColumnBlob(1));
            }
        }

        return docs;
    }

    auto WriteRecords(const_span<DataBaseWrite> writes, int64_t writer_number) -> DataBaseWriteResult override
    {
        FO_TRACE_ZONE(Database);

        DataBaseWriteResult result {};

        scoped_lock locker {_writeLocker};

        Transaction transaction {GetWriter()};
        map<hstring, RecordEditor> editors {};

        for (const auto& write : writes) {
            auto it {editors.find(write.CollectionName)};

            if (it == editors.end()) {
                it = editors.try_emplace(write.CollectionName, GetWriter(), write.CollectionName, GetCollectionKeyType(write.CollectionName)).first;
            }

            auto record {it->second.Read(write.RecordId)};

            if (!ApplyWrite(record, write, writer_number, result)) {
                break;
            }

            it->second.Write(write.RecordId, record);
        }

        transaction.Commit();

        return result;
    }

    auto WriteRecordIf(const DataBaseWrite& write, const AnyData::Document& expected, int64_t writer_number) -> DataBaseConditionResult override
    {
        FO_TRACE_ZONE(Database);

        scoped_lock locker {_writeLocker};

        Transaction transaction {GetWriter()};
        RecordEditor editor {GetWriter(), write.CollectionName, GetCollectionKeyType(write.CollectionName)};
        auto record {editor.Read(write.RecordId)};
        auto result {ApplyWriteIf(record, write, expected, writer_number)};

        if (result == DataBaseConditionResult::Applied) {
            editor.Write(write.RecordId, record);
        }

        transaction.Commit();

        return result;
    }

    void WriteMarks(hstring collection_name, const vector<DataBaseKey>& ids, int64_t mark) override
    {
        FO_TRACE_ZONE(Database);

        scoped_lock locker {_writeLocker};

        Transaction transaction {GetWriter()};
        RecordEditor editor {GetWriter(), collection_name, GetCollectionKeyType(collection_name)};

        for (const auto& id : ids) {
            auto record {editor.Read(id)};

            if (RaiseDocumentMark(record, mark)) {
                editor.Write(id, record);
            }
        }

        transaction.Commit();
    }

    auto CreateSnapshotData() -> vector<uint8_t> override
    {
        FO_TRACE_ZONE(Database);

        scoped_lock locker {_writeLocker};

        sqlite3_int64 serialized_size {0};
        nptr<uint8_t> serialized {sqlite3_serialize(GetWriter().get(), "main", &serialized_size, 0)};

        if (!serialized) {
            throw DataBaseException("DbSQLite sqlite3_serialize", GetSqliteError(GetWriter()));
        }

        auto free_serialized {scope_exit([&]() noexcept { sqlite3_free(serialized.get()); })};

        if (serialized_size <= 0) {
            throw DataBaseException("DbSQLite produced an empty snapshot", serialized_size);
        }

        // The serialization is the exact page image the database would have on disk, WAL content folded in
        return vector<uint8_t> {serialized.get(), serialized.get() + serialized_size};
    }

    void RestoreSnapshotData(const_span<uint8_t> snapshot_data) override
    {
        FO_TRACE_ZONE(Database);

        // A scratch file, not a deserialized memory image: copying into a WAL destination reaches for the
        // source's own file, and a memory source has none, which SQLite answers with SQLITE_CANTOPEN
        string source_path {static_cast<string&&>(strex("{}/Storage.snapshot-restore", _storageDir))};

        bool source_written {fs::write_file(source_path, snapshot_data)};
        FO_VERIFY_AND_THROW(source_written, "Cannot write the snapshot restore scratch database", source_path);

        auto remove_source_file {scope_exit([&source_path]() noexcept { (void)fs::remove_file(source_path); })};

        auto source_path_ptr {make_ptr(source_path.c_str())};
        nptr<sqlite3> source_db {};
        int32_t open {sqlite3_open_v2(source_path_ptr.get(), source_db.get_pp(), SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX, nullptr)};

        if (open != SQLITE_OK) {
            string error {source_db ? string(sqlite3_errmsg(source_db.get())) : string("unknown")};

            if (source_db) {
                (void)sqlite3_close(source_db.get());
                source_db = nullptr;
            }

            throw DataBaseException("DbSQLite snapshot restore sqlite3_open_v2", open, error);
        }

        FO_VERIFY_AND_THROW(source_db, "Opened SQLite snapshot restore handle is null");

        auto close_source {scope_exit([&]() noexcept {
            if (source_db) {
                (void)sqlite3_close(source_db.get());
                source_db = nullptr;
            }
        })};

        scoped_lock write_locker {_writeLocker};
        scoped_lock read_locker {_readLocker};

        nptr<sqlite3_backup> backup {sqlite3_backup_init(GetWriter().get(), "main", source_db.get(), "main")};

        if (!backup) {
            throw DataBaseException("DbSQLite snapshot restore sqlite3_backup_init", GetSqliteError(GetWriter()));
        }

        int32_t step {sqlite3_backup_step(backup.get(), -1)};
        int32_t finish {sqlite3_backup_finish(backup.get())};
        backup = nullptr;

        if (step != SQLITE_DONE || finish != SQLITE_OK) {
            throw DataBaseException("DbSQLite snapshot restore sqlite3_backup_step", step, finish, GetSqliteError(GetWriter()));
        }
    }

    auto TryReconnect() -> bool override
    {
        FO_TRACE_ZONE(Database);

        try {
            scoped_lock locker {_writeLocker};

            // Any change proves that the file is writable, and its sync covers everything written before. The field is unused
            Transaction transaction {GetWriter()};
            Execute(GetWriter(), "PRAGMA user_version = 0", hstring());
            transaction.Commit();
            return true;
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);
            return false;
        }
    }

private:
    class Statement
    {
    public:
        Statement(ptr<sqlite3> db, string_view sql, hstring context) :
            _db {db},
            _context {context}
        {
            int32_t prepare {sqlite3_prepare_v2(_db.get(), sql.data(), numeric_cast<int32_t>(sql.size()), _stmt.get_pp(), nullptr)};

            if (prepare != SQLITE_OK) {
                throw DataBaseException("DbSQLite sqlite3_prepare_v2", _context, sql, GetSqliteError(_db));
            }

            FO_VERIFY_AND_THROW(_stmt, "Prepared statement is null", _context, sql);
        }

        Statement(const Statement&) = delete;
        Statement(Statement&&) noexcept = delete;
        auto operator=(const Statement&) = delete;
        auto operator=(Statement&&) noexcept = delete;

        ~Statement()
        {
            if (_stmt) {
                (void)sqlite3_finalize(_stmt.get());
            }
        }

        void BindBlob(int32_t index, const_span<uint8_t> data)
        {
            // SQLITE_TRANSIENT makes SQLite copy the bytes, so the caller's buffer need not outlive
            // the bind
            int32_t bind {sqlite3_bind_blob(_stmt.get(), index, data.data(), numeric_cast<int32_t>(data.size()), SQLITE_TRANSIENT)};

            if (bind != SQLITE_OK) {
                throw DataBaseException("DbSQLite sqlite3_bind_blob", _context, GetSqliteError(_db));
            }
        }

        auto Step() -> bool
        {
            int32_t step {sqlite3_step(_stmt.get())};

            if (step == SQLITE_ROW) {
                return true;
            }
            if (step == SQLITE_DONE) {
                return false;
            }

            throw DataBaseException("DbSQLite sqlite3_step", _context, GetSqliteError(_db));
        }

        // Ends the current run, so the statement may be bound and stepped again
        void Reset()
        {
            // The returned code repeats the error of the run that has just ended
            (void)sqlite3_reset(_stmt.get());
        }

        auto ColumnBlob(int32_t index) const -> const_span<uint8_t>
        {
            // The statement stays mutable for the C API even when read through a const accessor
            auto stmt {make_ptr(_stmt.get_no_const())};
            auto data {cast_from_void<const uint8_t*>(sqlite3_column_blob(stmt.get(), index))};
            int32_t size {sqlite3_column_bytes(stmt.get(), index)};
            FO_VERIFY_AND_THROW(size >= 0, "Negative column size", _context, size);

            if (size == 0) {
                return {};
            }

            FO_VERIFY_AND_THROW(data, "Column payload is null with a non-zero size", _context);
            return make_const_span(data.get(), numeric_cast<size_t>(size));
        }

    private:
        ptr<sqlite3> _db;
        nptr<sqlite3_stmt> _stmt {};
        hstring _context {};
    };

    // Takes the write lock of the file at once and rolls back unless committed
    class Transaction
    {
    public:
        explicit Transaction(ptr<sqlite3> db) :
            _db {db}
        {
            Execute(_db, "BEGIN IMMEDIATE", hstring());
        }

        Transaction(const Transaction&) = delete;
        Transaction(Transaction&&) noexcept = delete;
        auto operator=(const Transaction&) = delete;
        auto operator=(Transaction&&) noexcept = delete;

        ~Transaction()
        {
            if (sqlite3_get_autocommit(_db.get()) == 0) {
                (void)sqlite3_exec(_db.get(), "ROLLBACK", nullptr, nullptr, nullptr);
            }
        }

        void Commit() { Execute(_db, "COMMIT", hstring()); }

    private:
        ptr<sqlite3> _db;
    };

    // Prepared statements for the records of one collection
    class RecordEditor
    {
    public:
        RecordEditor(ptr<sqlite3> db, hstring collection_name, DataBaseKeyType key_type) :
            _readStmt {db, strex("SELECT value FROM {} WHERE key = ?1", QuoteIdentifier(collection_name.as_str())).str(), collection_name},
            _writeStmt {db, strex("INSERT INTO {} (key, value) VALUES (?1, ?2) ON CONFLICT (key) DO UPDATE SET value = excluded.value", QuoteIdentifier(collection_name.as_str())).str(), collection_name},
            _deleteStmt {db, strex("DELETE FROM {} WHERE key = ?1", QuoteIdentifier(collection_name.as_str())).str(), collection_name},
            _keyType {key_type}
        {
        }

        RecordEditor(const RecordEditor&) = delete;
        RecordEditor(RecordEditor&&) noexcept = delete;
        auto operator=(const RecordEditor&) = delete;
        auto operator=(RecordEditor&&) noexcept = delete;
        ~RecordEditor() = default;

        // An absent record is an empty document
        auto Read(const DataBaseKey& id) -> AnyData::Document
        {
            auto reset_stmt {scope_exit([this]() noexcept { _readStmt.Reset(); })};

            _readStmt.BindBlob(1, MakeSqliteKey(id, _keyType));
            return _readStmt.Step() ? DataBaseSerialization::FromCbor(_readStmt.ColumnBlob(0)) : AnyData::Document {};
        }

        void Write(const DataBaseKey& id, const AnyData::Document& record)
        {
            auto& stmt {record.Empty() ? _deleteStmt : _writeStmt};
            auto reset_stmt {scope_exit([&stmt]() noexcept { stmt.Reset(); })};

            stmt.BindBlob(1, MakeSqliteKey(id, _keyType));

            if (!record.Empty()) {
                stmt.BindBlob(2, DataBaseSerialization::ToCbor(record));
            }

            (void)stmt.Step();
        }

    private:
        Statement _readStmt;
        Statement _writeStmt;
        Statement _deleteStmt;
        DataBaseKeyType _keyType {};
    };

    void OpenDataBase()
    {
        string db_path {static_cast<string&&>(strex("{}/Storage.sqlite", _storageDir))};
        auto close_handles {scope_fail([this]() noexcept { CloseDataBase(); })};

        {
            scoped_lock locker {_writeLocker};

            _writer = OpenHandle(db_path, &_writerLockWaitStart);

            // A committed transaction has to survive a power loss, and NORMAL would leave the last ones to the page cache
            Execute(GetWriter(), "PRAGMA synchronous = FULL", hstring());
            Execute(GetWriter(), "PRAGMA foreign_keys = ON", hstring());
        }

        {
            scoped_lock locker {_readLocker};

            _reader = OpenHandle(db_path, &_readerLockWaitStart);
            Execute(GetReader(), "PRAGMA query_only = ON", hstring());
        }
    }

    void CloseDataBase() noexcept
    {
        scoped_lock write_locker {_writeLocker};
        scoped_lock read_locker {_readLocker};

        (void)sqlite3_close(_reader.get());
        _reader = nullptr;
        (void)sqlite3_close(_writer.get());
        _writer = nullptr;
    }

    static auto OpenHandle(string_view db_path, ptr<nanotime> lock_wait_start) -> ptr<sqlite3>
    {
        string db_path_str {db_path};
        auto db_path_ptr {make_ptr(db_path_str.c_str())};
        nptr<sqlite3> opened_db {};
        int32_t open {sqlite3_open_v2(db_path_ptr.get(), opened_db.get_pp(), SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr)};
        // sqlite3_open_v2 hands back a handle even on failure so the error can be read from it
        auto close_db {scope_fail([&opened_db]() noexcept { (void)sqlite3_close(opened_db.get()); })};

        if (open != SQLITE_OK) {
            throw DataBaseException("DbSQLite sqlite3_open_v2", db_path, open, opened_db ? string(sqlite3_errmsg(opened_db.get())) : string("unknown"));
        }

        FO_VERIFY_AND_THROW(opened_db, "Opened database handle is null", db_path);
        ptr<sqlite3> db {opened_db};

        (void)sqlite3_busy_handler(db.get(), &WaitForLock, lock_wait_start.void_cast());

        // WAL keeps readers from blocking the writer, which matches the commit-thread model. Processes that switch the mode
        // of a new file at the same moment get an error at once instead of waiting
        nanotime switch_deadline {nanotime::now() + SQLITE_LOCK_WAIT_TIMEOUT};

        while (sqlite3_exec(db.get(), "PRAGMA journal_mode = WAL", nullptr, nullptr, nullptr) == SQLITE_BUSY && nanotime::now() < switch_deadline) {
            coarse_sleep(SQLITE_LOCK_POLL_INTERVAL);
        }

        Statement journal_mode {db, "PRAGMA journal_mode", hstring()};

        if (!journal_mode.Step() || span_to_string(journal_mode.ColumnBlob(0)) != "wal") {
            throw DataBaseException("DbSQLite can't switch the database file to the write-ahead log", db_path, GetSqliteError(db));
        }

        return db;
    }

    // Called by SQLite again and again while another process holds a lock, zero gives up
    // FO_RAW_POINTER_ALLOWLIST: signature of a SQLite callback
    static auto WaitForLock(void* wait_start_data, int32_t earlier_attempts) -> int32_t
    {
        ptr<nanotime> wait_start {cast_from_void<nanotime*>(wait_start_data)};

        if (earlier_attempts == 0) {
            *wait_start = nanotime::now();
        }
        if (nanotime::now() - *wait_start >= SQLITE_LOCK_WAIT_TIMEOUT) {
            return 0;
        }

        coarse_sleep(SQLITE_LOCK_POLL_INTERVAL);
        return 1;
    }

    ptr<sqlite3> GetWriter() const FO_TSA_REQUIRES(_writeLocker)
    {
        FO_VERIFY_AND_THROW(_writer, "SQLite database is not open for writing");
        return make_ptr(_writer.get_no_const());
    }

    ptr<sqlite3> GetReader() const FO_TSA_REQUIRES(_readLocker)
    {
        FO_VERIFY_AND_THROW(_reader, "SQLite database is not open for reading");
        return make_ptr(_reader.get_no_const());
    }

    static auto GetSqliteError(ptr<sqlite3> db) -> string
    {
        auto text {make_nptr(sqlite3_errmsg(db.get()))};
        return strex("{} ({})", text ? text.get() : "unknown", sqlite3_extended_errcode(db.get())).str();
    }

    static void Execute(ptr<sqlite3> db, string_view sql, hstring context)
    {
        Statement stmt {db, sql, context};

        while (stmt.Step()) {
            // Drain any rows a PRAGMA may return
        }
    }

    // Collection names come from engine metadata rather than user input, but they still reach SQL as
    // identifiers, so they are quoted properly instead of interpolated raw
    static auto QuoteIdentifier(string_view name) -> string
    {
        string quoted {};
        quoted.reserve(name.size() + 2);
        quoted += '"';

        for (char ch : name) {
            if (ch == '"') {
                quoted += '"';
            }

            quoted += ch;
        }

        quoted += '"';
        return quoted;
    }

    static auto MakeSqliteKey(const DataBaseKey& key, DataBaseKeyType key_type) -> vector<uint8_t>
    {
        if (key_type == DataBaseKeyType::IntId) {
            nptr<const ident_t> numeric_key {std::get_if<ident_t>(&key)};

            if (!numeric_key) {
                throw DataBaseException("DbSQLite Invalid numeric key type", FormatSqliteDbKey(key));
            }

            static_assert(sizeof(ident_t) == sizeof(int64_t));

            vector<uint8_t> result {vector<uint8_t>(sizeof(int64_t))};
            int64_t value {numeric_key->underlying_value()};
            memory::copy(result.data(), &value, sizeof(value));
            return result;
        }

        string key_str {std::get<string>(key)};
        return vector<uint8_t>(key_str.begin(), key_str.end());
    }

    static auto ParseSqliteKey(const_span<uint8_t> key_data, DataBaseKeyType key_type) -> DataBaseKey
    {
        if (key_type == DataBaseKeyType::IntId) {
            if (key_data.size() != sizeof(int64_t)) {
                throw DataBaseException("DbSQLite invalid numeric key size", key_data.size());
            }

            int64_t value {};
            memory::copy(&value, key_data.data(), sizeof(value));

            if (value <= 0) {
                throw DataBaseException("DbSQLite invalid numeric key", value);
            }

            return ident_t {value};
        }

        if (key_data.empty()) {
            throw DataBaseException("DbSQLite empty key");
        }

        return string {span_to_string(key_data)};
    }

    static auto FormatSqliteDbKey(const DataBaseKey& key) -> string
    {
        return std::visit(
            [](const auto& value) -> string {
                using T = std::decay_t<decltype(value)>;

                if constexpr (std::is_same_v<T, ident_t>) {
                    return strex("{}", value).str();
                }
                else {
                    return value;
                }
            },
            key);
    }

    string _storageDir {};
    bool _shared {};
    mutable mutex _writeLocker {};
    mutable mutex _readLocker {};
    nanotime _writerLockWaitStart FO_TSA_GUARDED_BY(_writeLocker) {};
    nanotime _readerLockWaitStart FO_TSA_GUARDED_BY(_readLocker) {};
    nptr<sqlite3> _writer FO_TSA_GUARDED_BY(_writeLocker) {};
    // Reads have a handle of their own, so they do not wait for the disk together with the commit thread
    nptr<sqlite3> _reader FO_TSA_GUARDED_BY(_readLocker) {};
};

auto DataBaseSQLite::Create(ptr<DataBaseSettings> db_settings, string_view storage_dir, DataBasePanicCallback panic_callback) -> unique_ptr<DataBaseImpl>
{
    return safe_alloc::make_unique<DbSQLite>(db_settings, storage_dir, std::move(panic_callback));
}

FO_END_NAMESPACE
#endif
