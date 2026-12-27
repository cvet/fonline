// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "DataBase.h"
#include "DataBaseRecoveryLog.h"
#include "DiskFileSystem.h"

FO_BEGIN_NAMESPACE

namespace
{
    class ScopedRecoveryLogFile final
    {
    public:
        explicit ScopedRecoveryLogFile(string_view test_name) :
            _dir {strex("{}/lf-recovery-log-{}-{}", fs::path_to_string(std::filesystem::temp_directory_path()), test_name, std::chrono::steady_clock::now().time_since_epoch().count()).str()},
            _path {strex("{}/Changes.oplog", _dir).str()}
        {
            REQUIRE(fs::create_directories(_dir));
        }

        ScopedRecoveryLogFile(const ScopedRecoveryLogFile&) = delete;
        ScopedRecoveryLogFile(ScopedRecoveryLogFile&&) noexcept = delete;
        auto operator=(const ScopedRecoveryLogFile&) = delete;
        auto operator=(ScopedRecoveryLogFile&&) noexcept = delete;

        ~ScopedRecoveryLogFile()
        {
            std::error_code ec {};
            std::filesystem::remove_all(std::filesystem::path {fs::make_path(_dir)}, ec);
        }

        [[nodiscard]] auto Path() const -> const string& { return _path; }

        auto Read() const -> string
        {
            auto content {fs::read_file(_path)};
            REQUIRE(content.has_value());
            return *content;
        }

        void Write(string_view content) const { REQUIRE(fs::write_file(_path, content)); }

    private:
        string _dir {};
        string _path {};
    };

    auto MakePortions() -> vector<vector<string>>
    {
        return {
            {"insert test_collection 1001 {\"value\":1}"},
            {"update test_collection 1001 {\"value\":2}", "delete test_collection 1002", "insert test_collection 1003 {\"text\":\"batch 2 0\"}"},
            {"delete test_collection 1003"},
            {"insert test_collection 1004 {\"value\":4}", "update test_collection 1004 {\"value\":5}"},
        };
    }

    void CheckPortions(const DataBaseRecoveryLog& log, const_span<vector<string>> expected)
    {
        size_t commands_count {0};

        for (const auto& portion : expected) {
            commands_count += portion.size();
        }

        CHECK(std::ranges::equal(log.GetPortions(), expected));
        CHECK(log.GetCommandsCount() == commands_count);
    }
}

TEST_CASE("DataBaseRecoveryLogKeepsPortions")
{
    ScopedRecoveryLogFile file {"portions"};
    auto portions {MakePortions()};
    size_t text_size {0};

    {
        DataBaseRecoveryLog log {file.Path()};
        CheckPortions(log, {});

        for (const auto& portion : portions) {
            REQUIRE(log.Append(portion));
        }

        CheckPortions(log, portions);
        CHECK(log.GetPath() == file.Path());
        text_size = log.GetTextSize();
    }

    CHECK(file.Read().size() == text_size);
    CHECK(file.Read().starts_with("batch 1 "));

    {
        DataBaseRecoveryLog log {file.Path()};
        CheckPortions(log, portions);

        REQUIRE(log.Append({}));
        CheckPortions(log, portions);

        REQUIRE(log.Truncate());
        CheckPortions(log, {});
        CHECK(log.GetTextSize() == 0);
    }

    CHECK(file.Read().empty());

    DataBaseRecoveryLog log {file.Path()};
    REQUIRE(log.Append(portions.back()));
    CheckPortions(log, const_span<vector<string>> {portions}.last(1));
}

TEST_CASE("DataBaseRecoveryLogRejectsCommandsThatBreakItsLines")
{
    ScopedRecoveryLogFile file {"commands"};

    {
        DataBaseRecoveryLog log {file.Path()};
        CHECK_FALSE(log.Append({""}));
        CHECK_FALSE(log.Append({"delete test_collection 1001\ndelete test_collection 1002"}));
        CHECK_FALSE(log.Append({"delete test_collection 1001", "delete test_collection 1002\r"}));
        CheckPortions(log, {});
    }

    CHECK(file.Read().empty());
}

TEST_CASE("DataBaseRecoveryLogDropsAnUnfinishedPortion")
{
    ScopedRecoveryLogFile file {"unfinished"};
    auto portions {MakePortions()};
    vector<size_t> portion_ends {};

    {
        DataBaseRecoveryLog log {file.Path()};

        for (const auto& portion : portions) {
            REQUIRE(log.Append(portion));
            portion_ends.emplace_back(log.GetTextSize());
        }
    }

    string content {file.Read()};

    // A crash can cut the last append at any byte
    for (size_t cut {0}; cut < content.size(); cut++) {
        CAPTURE(cut);
        file.Write(string_view {content}.substr(0, cut));

        size_t whole_portions {numeric_cast<size_t>(std::ranges::count_if(portion_ends, [cut](size_t portion_end) { return portion_end <= cut; }))};
        size_t whole_size {whole_portions != 0 ? portion_ends[whole_portions - 1] : 0};
        vector<vector<string>> expected {portions.begin(), portions.begin() + numeric_cast<ptrdiff_t>(whole_portions)};

        {
            DataBaseRecoveryLog log {file.Path()};
            CheckPortions(log, expected);
            CHECK(log.GetTextSize() == whole_size);
        }

        CHECK(file.Read().size() == whole_size);

        {
            DataBaseRecoveryLog log {file.Path()};
            REQUIRE(log.Append(portions[1]));
        }

        // The next portion does not continue the dropped bytes
        expected.emplace_back(portions[1]);
        DataBaseRecoveryLog reopened_log {file.Path()};
        CheckPortions(reopened_log, expected);
    }
}

TEST_CASE("DataBaseRecoveryLogDropsAnyTraceOfTheLastAppend")
{
    // A disk writes whole sectors in any order, and a file may already have its new size while they are still empty
    constexpr size_t SECTOR_SIZE {24};
    ScopedRecoveryLogFile file {"sectors"};
    auto portions {MakePortions()};
    size_t kept_portions {GENERATE(size_t {0}, size_t {1})};
    CAPTURE(kept_portions);
    size_t old_size {0};

    {
        DataBaseRecoveryLog log {file.Path()};

        for (size_t i {0}; i < kept_portions; i++) {
            REQUIRE(log.Append(portions[i]));
        }

        old_size = log.GetTextSize();
        REQUIRE(log.Append(portions[1]));
    }

    string content {file.Read()};
    size_t first_sector {old_size / SECTOR_SIZE};
    size_t sectors_count {(content.size() - 1) / SECTOR_SIZE - first_sector + 1};
    REQUIRE(sectors_count > 4);
    size_t wrong_logs {0};

    for (size_t written_sectors {0}; written_sectors < (size_t {1} << sectors_count); written_sectors++) {
        string crashed_content {content};

        for (size_t i {old_size}; i < content.size(); i++) {
            if ((written_sectors & (size_t {1} << (i / SECTOR_SIZE - first_sector))) == 0) {
                crashed_content[i] = '\0';
            }
        }

        file.Write(crashed_content);

        DataBaseRecoveryLog log {file.Path()};
        size_t expected_portions {crashed_content == content ? kept_portions + 1 : kept_portions};
        wrong_logs += log.GetPortions().size() == expected_portions && log.GetTextSize() == (expected_portions == kept_portions ? old_size : content.size()) ? 0 : 1;
    }

    CHECK(wrong_logs == 0);
}

TEST_CASE("DataBaseRecoveryLogRefusesDamageBeforeAnotherPortion")
{
    ScopedRecoveryLogFile file {"damage"};
    auto portions {MakePortions()};
    size_t first_size {0};

    {
        DataBaseRecoveryLog log {file.Path()};
        REQUIRE(log.Append(portions[1]));
        first_size = log.GetTextSize();
        REQUIRE(log.Append(portions[2]));
        REQUIRE(log.Append(portions[3]));
    }

    string content {file.Read()};
    size_t accepted_damage {0};

    // The later portions were appended to a whole one, so this is not the trace of a crash, and nothing may be dropped
    for (size_t i {string_view {"batch "}.size()}; i < first_size; i++) {
        string damaged_content {content};
        damaged_content[i] = static_cast<char>(damaged_content[i] ^ 1);
        file.Write(damaged_content);

        try {
            DataBaseRecoveryLog log {file.Path()};
            accepted_damage++;
        }
        catch (const DataBaseException&) {
            accepted_damage += file.Read() == damaged_content ? 0 : 1;
        }
    }

    CHECK(accepted_damage == 0);

    for (string_view header : {"batch 0 0123456789abcdef", "batch -1 0123456789abcdef", "batch two 0123456789abcdef", "batch 1", "batch 1 0123456789abcdef extra", "batch 9 0123456789abcdef"}) {
        CAPTURE(header);
        string portion {strex("{}\ndelete test_collection 1001\n", header).str()};
        file.Write(portion + content);
        CHECK_THROWS_AS(DataBaseRecoveryLog {file.Path()}, DataBaseException);
        CHECK(file.Read() == portion + content);

        // At the end it can be a trace of a crash
        file.Write(content + portion);

        {
            DataBaseRecoveryLog log {file.Path()};
            CheckPortions(log, const_span<vector<string>> {portions}.subspan(1));
        }

        CHECK(file.Read() == content);
    }
}

TEST_CASE("DataBaseRecoveryLogReadsTheLogOfAnEarlierVersion")
{
    ScopedRecoveryLogFile file {"earlier"};
    vector<vector<string>> expected {{"insert test_collection 1001 {\"value\":1}"}, {"delete test_collection 1002"}};
    string whole_text {"insert test_collection 1001 {\"value\":1}\ndelete test_collection 1002\n"};

    for (string_view tail : {string_view {}, string_view {"update test_coll"}, string_view {"\0\0\0", 3}}) {
        CAPTURE(tail);
        file.Write(whole_text + string(tail));

        {
            DataBaseRecoveryLog log {file.Path()};
            CheckPortions(log, expected);
        }

        CHECK(file.Read() == whole_text);
    }

    // A recovery that an earlier version has begun goes on in the same file
    {
        DataBaseRecoveryLog log {file.Path()};
        REQUIRE(log.Append(MakePortions()[1]));
    }

    expected.emplace_back(MakePortions()[1]);
    DataBaseRecoveryLog log {file.Path()};
    CheckPortions(log, expected);
}

TEST_CASE("DataBaseRecoveryLogBelongsToOneOwner")
{
    ScopedRecoveryLogFile file {"owner"};

    CHECK_THROWS_AS(DataBaseRecoveryLog {string {}}, DataBaseException);

    {
        DataBaseRecoveryLog log {file.Path()};
        CHECK_THROWS_AS(DataBaseRecoveryLog {file.Path()}, DataBaseException);
    }

    CHECK_NOTHROW(DataBaseRecoveryLog {file.Path()});
}

FO_END_NAMESPACE
