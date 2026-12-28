// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(NodeDirectoryException);

// Lock and tokens in the writable directory of a node. They prove that this process runs where the earlier one ran and
// that the earlier one is gone
class NodeDirectory final
{
public:
    // One directory serves one process at a time, whatever the name of its node is, and every name has tokens of its own
    explicit NodeDirectory(string_view writable_path, string_view node_name);
    NodeDirectory(const NodeDirectory&) = delete;
    NodeDirectory(NodeDirectory&&) noexcept = delete;
    auto operator=(const NodeDirectory&) = delete;
    auto operator=(NodeDirectory&&) noexcept = delete;
    ~NodeDirectory() = default;

    [[nodiscard]] auto GetPath() const noexcept -> const string& { return _path; }
    [[nodiscard]] auto GetTokens() const noexcept -> const vector<string>& { return _tokens; }

    // Replaces all tokens at once. After a failure or a crash the file has the old tokens or the new ones, never a mix
    void SaveTokens(vector<string> tokens);

private:
    static constexpr size_t TOKEN_LENGTH {32};

    static auto IsToken(string_view text) noexcept -> bool;
    auto LoadTokens() const -> vector<string>;

    fs::exclusive_file_lock _lock {};
    string _path {}; // Absolute, for the operator
    string _tokensPath;
    vector<string> _tokens {};
};

FO_END_NAMESPACE
