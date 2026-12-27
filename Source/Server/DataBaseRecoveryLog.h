// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

FO_BEGIN_NAMESPACE

// Text commands that one process keeps in a file of its own. A portion is what one append wrote, and after a crash
// the file holds a portion whole or not at all
class DataBaseRecoveryLog final
{
public:
    explicit DataBaseRecoveryLog(string path);
    DataBaseRecoveryLog(const DataBaseRecoveryLog&) = delete;
    DataBaseRecoveryLog(DataBaseRecoveryLog&&) noexcept = delete;
    auto operator=(const DataBaseRecoveryLog&) = delete;
    auto operator=(DataBaseRecoveryLog&&) noexcept = delete;
    ~DataBaseRecoveryLog();

    [[nodiscard]] auto GetPath() const noexcept -> string_view { return _path; }
    [[nodiscard]] auto GetPortions() const noexcept -> const_span<vector<string>> { return _portions; }
    [[nodiscard]] auto GetCommandsCount() const noexcept -> size_t { return _commandsCount; }
    [[nodiscard]] auto GetTextSize() const noexcept -> size_t { return _textSize; }

    // After a failure the file may end with a part of the portion, and nothing may be appended to it
    auto Append(vector<string> commands) noexcept -> bool;
    auto Truncate() noexcept -> bool;

private:
    auto Read() noexcept -> optional<string>;
    auto ParsePortions(string_view text) -> size_t;
    auto ParsePortion(string_view text, size_t portion_begin) -> optional<size_t>;
    auto ParseCommandsWithoutHeaders(string_view text) -> size_t;
    auto TruncateTo(size_t text_size) noexcept -> bool;

    string _path;
    int32_t _fd {-1};
    size_t _textSize {};
    size_t _commandsCount {};
    vector<vector<string>> _portions {};
};

FO_END_NAMESPACE
