// FOnline Engine
// SPDX-License-Identifier: MIT

#include "NodeDirectory.h"

FO_BEGIN_NAMESPACE

NodeDirectory::NodeDirectory(string_view writable_path, string_view node_name) :
    _tokensPath {fs::make_writable_path(writable_path, strex("Node-{}.tokens", node_name).str())}
{
    FO_TRACE_ZONE(FileSystem);

    string lock_path {fs::make_writable_path(writable_path, "Node.lock")};
    string dir {strex(lock_path).extract_dir().str()};

    if (!fs::create_directories(dir)) {
        throw NodeDirectoryException("Directory of the node can't be created", dir);
    }

    // Only a new directory needs this, and its parent may be closed to the account of the server
    (void)fs::sync_parent(dir);
    _path = strex(fs::resolve_path(lock_path)).extract_dir().str();

    _lock = fs::try_lock_file(lock_path);

    if (!_lock.owns_lock()) {
        throw NodeDirectoryException("Lock file of the node is held by another process or can't be opened", lock_path);
    }

    _tokens = LoadTokens();
}

auto NodeDirectory::LoadTokens() const -> vector<string>
{
    std::error_code error {};
    (void)fs::file_size(_tokensPath, error);

    // Only a missing file means that there are no tokens. Any other failure may hide the only proof for an open run
    if (error == std::errc::no_such_file_or_directory) {
        return {};
    }

    auto content {fs::read_file(_tokensPath)};

    if (!content.has_value()) {
        throw NodeDirectoryException("Token file of the node is damaged", _tokensPath, "Can't read the file");
    }

    vector<string> tokens {};
    tokens.reserve(content->size() / (TOKEN_LENGTH + 1));

    for (size_t pos {0}; pos < content->size(); pos += TOKEN_LENGTH + 1) {
        string_view line {string_view {*content}.substr(pos, TOKEN_LENGTH + 1)};

        if (!line.ends_with('\n') || !IsToken(line.substr(0, line.size() - 1))) {
            throw NodeDirectoryException("Token file of the node is damaged", _tokensPath, tokens.size() + 1);
        }

        tokens.emplace_back(line.substr(0, TOKEN_LENGTH));
    }

    return tokens;
}

void NodeDirectory::SaveTokens(vector<string> tokens)
{
    FO_TRACE_ZONE(FileSystem);

    string content {};
    content.reserve(tokens.size() * (TOKEN_LENGTH + 1));

    for (const string& token : tokens) {
        FO_VERIFY_AND_THROW(IsToken(token), "Token of the node is malformed", _tokensPath);
        content.append(token).append("\n");
    }

    string temp_path {strex("{}.tmp", _tokensPath).str()};

    // A process that dies here leaves its temporary file, and a durable write takes no existing one
    if (!fs::remove_file(temp_path) || !fs::write_file_durable_new(temp_path, make_const_span(content)) || !fs::rename_durable(temp_path, _tokensPath)) {
        throw NodeDirectoryException("Token file of the node can't be saved", _tokensPath);
    }

    _tokens = std::move(tokens);
}

auto NodeDirectory::IsToken(string_view text) noexcept -> bool
{
    return text.size() == TOKEN_LENGTH && text.find_first_not_of("0123456789abcdefABCDEF") == string_view::npos;
}

FO_END_NAMESPACE
