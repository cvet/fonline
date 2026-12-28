// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "DataBase.h"
#include "DiskFileSystem.h"

#if FO_WINDOWS
#include "WinApi.h"
#endif

// The process that BuildTools/tests/test_database_crash.py kills in the middle of its writes. Started again, it finds out
// from the stored records alone where the previous run was cut, checks that nothing is torn or lost, and goes on

FO_BEGIN_NAMESPACE

namespace
{
    constexpr int64_t CRASH_RECORDS {7};
    constexpr int64_t CRASH_NAMES {12};

    using CrashDocs = map<pair<string, string>, AnyData::Document>;

    template<typename T>
    auto OverrideCrashSetting(const T& setting) noexcept -> ptr<T>
    {
        return const_cast<T*>(&setting);
    }

    auto GetCrashParameter(const string& name) -> string
    {
#if FO_WINDOWS
        return winapi::get_environment_variable(name).value_or("");
#else
        auto value {make_nptr(std::getenv(name.c_str()))};
        return value ? string {value.get()} : string {};
#endif
    }

    // Every step leaves a mark of its own, so no two beginnings of the history lead to the same records
    struct CrashStep
    {
        DataBaseChangeType Type {};
        bool Named {};
        DataBaseKey Id {};
        string Field {};
    };

    auto MakeCrashStep(int64_t step) -> CrashStep
    {
        auto name {[](int64_t inserted_at) -> string { return strex("name:{}", inserted_at).str(); }};

        if (step <= CRASH_RECORDS) {
            return CrashStep {.Type = DataBaseChangeType::Insert, .Named = false, .Id = ident_t {step}, .Field = "Value"};
        }
        if (step % 4 == 0) {
            return CrashStep {.Type = DataBaseChangeType::Insert, .Named = true, .Id = name(step), .Field = "Value"};
        }
        if (step % 4 == 3 && step - 3 - CRASH_NAMES * 4 > CRASH_RECORDS) {
            return CrashStep {.Type = DataBaseChangeType::Delete, .Named = true, .Id = name(step - 3 - CRASH_NAMES * 4)};
        }

        return CrashStep {.Type = DataBaseChangeType::Update, .Named = false, .Id = ident_t {step * 5 % CRASH_RECORDS + 1}, .Field = step % 4 == 2 ? "Other" : "Value"};
    }

    void ApplyCrashStep(CrashDocs& docs, int64_t step)
    {
        auto change {MakeCrashStep(step)};
        pair<string, string> record {change.Named ? "names" : "numbers", strex("{}", change.Id).str()};

        if (change.Type == DataBaseChangeType::Delete) {
            docs.erase(record);
        }
        else {
            docs[record].Assign(change.Field, step);
        }
    }

    class CrashStorage final
    {
    public:
        CrashStorage()
        {
            _settings.SetupDefaultSettings();
            *OverrideCrashSetting(_settings.DataBase.OpLogEnabled) = true;
            *OverrideCrashSetting(_settings.DataBase.OpLogPath) = GetCrashParameter("FO_DB_PROBE_OPLOG");
            *OverrideCrashSetting(_settings.DataBase.ReconnectRetryPeriod) = 250;
            _db = ConnectToDataBase(&_settings, GetCrashParameter("FO_DB_PROBE_CONNECTION"), {{_numbers, DataBaseKeyType::IntId}, {_names, DataBaseKeyType::String}, {_direct, DataBaseKeyType::String}}, {});
            (void)_db.InitializeOpLogs();
            _db.RestorePendingChanges();
        }

        [[nodiscard]] auto Db() noexcept -> ptr<DataBase> { return &_db; }
        [[nodiscard]] auto Direct() const noexcept -> hstring { return _direct; }

        [[nodiscard]] auto ReadDocs() const -> CrashDocs
        {
            CrashDocs docs {};

            for (ident_t id : _db.GetAllIntIds(_numbers)) {
                docs.emplace(pair<string, string> {"numbers", strex("{}", id).str()}, _db.Get(_numbers, id));
            }
            for (const string& id : _db.GetAllStringIds(_names)) {
                docs.emplace(pair<string, string> {"names", id}, _db.Get(_names, id));
            }

            return docs;
        }

        void QueueStep(int64_t step)
        {
            auto change {MakeCrashStep(step)};
            hstring collection {change.Named ? _names : _numbers};
            AnyData::Document doc {};
            doc.Assign(change.Field, step);

            switch (change.Type) {
            case DataBaseChangeType::Insert:
                _db.Insert(collection, change.Id, doc);
                break;
            case DataBaseChangeType::Update:
                _db.UpdateFields(collection, change.Id, doc);
                break;
            case DataBaseChangeType::Delete:
                _db.Delete(collection, change.Id);
                break;
            }
        }

    private:
        GlobalSettings _settings {false};
        hash_storage _hashes {};
        hstring _numbers {_hashes.to_hashed_string("crash_numbers")};
        hstring _names {_hashes.to_hashed_string("crash_names")};
        hstring _direct {_hashes.to_hashed_string("crash_direct")};
        DataBase _db {};
    };

    // Finds the only beginning of the history that leads to the stored records
    auto FindCrashStep(const CrashDocs& stored) -> optional<int64_t>
    {
        int64_t last_mark {0};

        for (const auto& doc : stored | std::views::values) {
            for (auto&& [field, value] : doc) {
                last_mark = std::max(last_mark, value.AsInt64());
            }
        }

        CrashDocs docs {};

        for (int64_t step {1}; step <= last_mark; step++) {
            ApplyCrashStep(docs, step);
        }

        // Only a delete leaves no mark
        for (int64_t step {last_mark}; step <= last_mark + 1; step++) {
            if (docs == stored) {
                return step;
            }

            ApplyCrashStep(docs, step + 1);
        }

        return std::nullopt;
    }

    // What the killed run has been told about: the storage has the changes up to `Step` and the counter has got to `Counter`
    struct CrashProgress
    {
        int64_t Step {};
        int64_t Counter {};
    };

    auto ReadCrashProgress(string_view path) -> CrashProgress
    {
        CrashProgress progress {};
        auto text {fs::read_file(path)};

        if (!text.has_value()) {
            return progress;
        }

        for (const auto& line : strvex(*text).split('\n')) {
            auto words {strvex(line).split(' ')};

            // The last line can be cut
            if (words.size() != 3 || words[2] != ".") {
                continue;
            }

            int64_t& value {words[0] == "step" ? progress.Step : progress.Counter};
            value = std::max(value, strvex(words[1]).to_int64());
        }

        return progress;
    }
}

TEST_CASE("DataBaseCrashProcessProbe", "[.process]")
{
    string progress_path {GetCrashParameter("FO_DB_PROBE_PROGRESS")};
    string stop_path {GetCrashParameter("FO_DB_PROBE_STOP")};

    if (progress_path.empty() || stop_path.empty()) {
        SKIP("Only the driver of the crash test starts this process");
    }

    CrashStorage storage {};
    auto db {storage.Db()};
    auto progress {ReadCrashProgress(progress_path)};
    auto stored {storage.ReadDocs()};
    auto cut_step {FindCrashStep(stored)};
    INFO("Told about " << progress.Step << " steps and the counter " << progress.Counter);

    // The storage has a beginning of the history, and everything it has confirmed is there
    REQUIRE(cut_step.has_value());
    CHECK(*cut_step >= progress.Step);

    if (auto counter {db->Get(storage.Direct(), string {"counter"})}; !counter.Empty()) {
        CHECK(counter["Value"].AsInt64() >= progress.Counter);
    }
    else {
        CHECK(progress.Counter == 0);
    }

    // A conditional change waits for everything queued before it, so it cannot outlive an earlier change
    if (auto ordered {db->Get(storage.Direct(), string {"ordered"})}; !ordered.Empty()) {
        CHECK(ordered["Value"].AsInt64() <= *cut_step);
    }

    std::ofstream progress_file {std::filesystem::path {fs::make_path(progress_path)}, std::ios::app | std::ios::binary};
    REQUIRE(progress_file.good());
    auto tell {[&](string_view what, int64_t value) { progress_file << what << ' ' << value << " .\n" << std::flush; }};
    db->StartCommitChanges();
    tell("step", *cut_step);

    int64_t step {*cut_step};
    bool stop {false};

    while (!stop) {
        storage.QueueStep(++step);

        if (step % 40 == 0) {
            stop = fs::exists(stop_path);

            if (db->WaitCommitChanges()) {
                tell("step", step);
            }
            else {
                // Everything queued without the storage has to be replayed later
                coarse_sleep(std::chrono::milliseconds {50});
            }
        }

        try {
            if (step % 60 == 0) {
                tell("counter", db->AdvanceCounter(storage.Direct(), string {"counter"}, 3, 0) + 3);
            }
            if (step % 90 == 0) {
                AnyData::Document ordered {};
                ordered.Assign("Value", step);

                if (db->Valid(storage.Direct(), string {"ordered"}) ? db->TryUpdate(storage.Direct(), string {"ordered"}, {}, ordered) : db->TryInsert(storage.Direct(), string {"ordered"}, ordered)) {
                    tell("step", step);
                }
            }
        }
        catch (const DataBaseException&) {
            // The storage is away: the outcome is unknown, and the check after the crash accepts both
        }
    }

    // The driver stops a run only when the storage works
    nanotime deadline {nanotime::now() + timespan {std::chrono::seconds {30}}};

    while (!db->WaitCommitChanges() && nanotime::now() < deadline) {
        coarse_sleep(std::chrono::milliseconds {5});
    }

    CHECK(db->WaitCommitChanges());
    CHECK(FindCrashStep(storage.ReadDocs()) == step);
}

FO_END_NAMESPACE
