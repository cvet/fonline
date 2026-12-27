// FOnline Engine
// SPDX-License-Identifier: MIT

#include "DataBaseRecoveryLog.h"

#include "DataBase.h"

#include "WinApiUndef.inc"

FO_BEGIN_NAMESPACE

#if FO_WINDOWS
namespace osfile = winapi;
#else
namespace osfile = posix;
#endif

// A portion begins with the line `batch <commands count> <checksum>`, and no command begins with this word
static constexpr string_view PORTION_HEADER {"batch "};
static constexpr string_view NEXT_PORTION_HEADER {"\nbatch "};

static auto MakePortionChecksum(string_view text) -> string;

DataBaseRecoveryLog::DataBaseRecoveryLog(string path) :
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

    // Only a new file needs this, and its directory may be closed to the account of the server
    (void)fs::sync_parent(_path);

    auto content {Read()};

    if (!content.has_value()) {
        throw DataBaseException("Oplog file can't be read", _path);
    }

    _textSize = ParsePortions(*content);

    // Nobody was told that an unfinished portion is saved, and the storage holds a prefix of the changes without it
    if (_textSize != content->size()) {
        logging::write(logging::type::warning, "Oplog file ends with an unfinished portion, {} bytes are dropped: {}", content->size() - _textSize, _path);

        if (!TruncateTo(_textSize)) {
            throw DataBaseException("Unfinished portion of the oplog file can't be dropped", _path);
        }
    }
}

DataBaseRecoveryLog::~DataBaseRecoveryLog()
{
    osfile::close_exclusive_file(_fd);
}

auto DataBaseRecoveryLog::Read() noexcept -> optional<string>
{
    int64_t size {osfile::seek_file_end(_fd)};

    if (size < 0 || !osfile::seek_file_begin(_fd)) {
        return std::nullopt;
    }

    string content {};
    content.resize(numeric_cast<size_t>(size));

    size_t offset {0};

    while (offset < content.size()) {
        auto read_pos {make_ptr(content.data() + offset)};
        int64_t read_size {osfile::read_file_chunk(_fd, read_pos, content.size() - offset)};

        if (read_size <= 0) {
            return std::nullopt;
        }

        offset += numeric_cast<size_t>(read_size);
    }

    return content;
}

// Returns the size of the text up to the end of its last whole portion
auto DataBaseRecoveryLog::ParsePortions(string_view text) -> size_t
{
    // Zeros stand for a part of an append that a crash has kept from the disk
    size_t portion_begin {text.starts_with('\0') ? size_t {0} : ParseCommandsWithoutHeaders(text)};

    while (portion_begin != text.size()) {
        auto portion_end {ParsePortion(text, portion_begin)};

        if (!portion_end.has_value()) {
            // A crash may leave anything of the last append, but whatever comes before another portion was whole once
            if (text.find(NEXT_PORTION_HEADER, portion_begin) != string_view::npos) {
                throw DataBaseException("Oplog file has a damaged portion", portion_begin, _path);
            }

            break;
        }

        portion_begin = *portion_end;
    }

    return portion_begin;
}

// Returns the end of the portion, or nothing when it is not whole
auto DataBaseRecoveryLog::ParsePortion(string_view text, size_t portion_begin) -> optional<size_t>
{
    size_t header_end {text.find('\n', portion_begin)};

    if (header_end == string_view::npos) {
        return std::nullopt;
    }

    string_view header {text.substr(portion_begin, header_end - portion_begin)};
    auto header_values {strvex(header).split(' ')};

    if (!header.starts_with(PORTION_HEADER) || header_values.size() != 3 || !strvex(header_values[1]).is_number()) {
        return std::nullopt;
    }

    int64_t commands_count {strvex(header_values[1]).to_int64()};
    size_t body_begin {header_end + 1};
    size_t body_end {body_begin};
    vector<string> commands {};

    while (numeric_cast<int64_t>(commands.size()) < commands_count) {
        size_t command_end {text.find('\n', body_end)};

        if (command_end == string_view::npos) {
            return std::nullopt;
        }

        commands.emplace_back(text.substr(body_end, command_end - body_end));
        body_end = command_end + 1;
    }

    if (commands.empty() || MakePortionChecksum(text.substr(body_begin, body_end - body_begin)) != header_values[2]) {
        return std::nullopt;
    }

    _commandsCount += commands.size();
    _portions.emplace_back(std::move(commands));
    return body_end;
}

// The log of an earlier version begins with commands, each of them was one append. Returns the end of them
auto DataBaseRecoveryLog::ParseCommandsWithoutHeaders(string_view text) -> size_t
{
    size_t command_begin {0};
    size_t command_end {text.find('\n')};

    while (command_end != string_view::npos && !text.substr(command_begin).starts_with(PORTION_HEADER)) {
        _portions.emplace_back(vector<string> {string(text.substr(command_begin, command_end - command_begin))});
        _commandsCount++;
        command_begin = command_end + 1;
        command_end = text.find('\n', command_begin);
    }

    return command_begin;
}

auto DataBaseRecoveryLog::Append(vector<string> commands) noexcept -> bool
{
    FO_TRACE_ZONE(Database);

    if (commands.empty()) {
        return true;
    }

    string text {};

    for (const auto& command : commands) {
        if (command.empty() || command.find_first_of("\r\n") != string::npos) {
            return false;
        }

        text += command;
        text += '\n';
    }

    text.insert(0, strex("{}{} {}\n", PORTION_HEADER, commands.size(), MakePortionChecksum(text)));

    if (osfile::seek_file_end(_fd) < 0) {
        return false;
    }

    size_t offset {0};

    while (offset < text.size()) {
        auto write_pos {make_ptr(text.data() + offset)};
        int64_t written_size {osfile::write_file_chunk(_fd, write_pos, text.size() - offset)};

        if (written_size <= 0) {
            return false;
        }

        offset += numeric_cast<size_t>(written_size);
    }

    if (!osfile::sync_file(_fd)) {
        return false;
    }

    _textSize += text.size();
    _commandsCount += commands.size();
    _portions.emplace_back(std::move(commands));
    return true;
}

auto DataBaseRecoveryLog::Truncate() noexcept -> bool
{
    FO_TRACE_ZONE(Database);

    if (!TruncateTo(0)) {
        return false;
    }

    _portions.clear();
    _commandsCount = 0;
    _textSize = 0;
    return true;
}

auto DataBaseRecoveryLog::TruncateTo(size_t text_size) noexcept -> bool
{
    return osfile::truncate_file(_fd, numeric_cast<uint64_t>(text_size)) && osfile::sync_file(_fd);
}

static auto MakePortionChecksum(string_view text) -> string
{
    auto hash {crypto::hash_data({make_const_span(text)})};
    string checksum {};

    for (size_t i {0}; i < sizeof(uint64_t); i++) {
        checksum += strex("{:02x}", hash[i]).str();
    }

    return checksum;
}

FO_END_NAMESPACE
