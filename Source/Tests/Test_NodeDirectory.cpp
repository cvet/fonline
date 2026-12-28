// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "NodeDirectory.h"

FO_BEGIN_NAMESPACE

static auto MakeTempNodeDir(string_view name) -> string
{
    auto base {std::filesystem::temp_directory_path() / std::format("lf_node_directory_{}_{}", name, std::chrono::steady_clock::now().time_since_epoch().count())};
    return fs::path_to_string(base);
}

static auto MakeTokensPath(string_view dir, string_view node_name) -> string
{
    return strex(dir).combine_path(strex("Node-{}.tokens", node_name)).str();
}

// What the next process of the node finds
static auto LoadTokens(string_view dir, string_view node_name) -> vector<string>
{
    return NodeDirectory {dir, node_name}.GetTokens();
}

static void CheckRefused(string_view dir, string_view node_name, string_view message)
{
    CHECK_THROWS_WITH((NodeDirectory {dir, node_name}), Catch::Matchers::ContainsSubstring(std::string {"NodeDirectoryException: "}.append(message)));
}

TEST_CASE("NodeDirectoryTokens")
{
    string dir {MakeTempNodeDir("tokens")};
    auto cleanup {scope_exit([&dir]() noexcept { (void)fs::remove_dir_tree(dir); })};
    string token_a {"00112233445566778899aabbccddeeff"};
    string token_b {"FFEEDDCCBBAA99887766554433221100"};
    string tokens_path {MakeTokensPath(dir, "Alpha")};

    SECTION("SavedTokensAreReadByTheNextObject")
    {
        {
            NodeDirectory node {dir, "Alpha"};
            CHECK(node.GetTokens().empty());
            CHECK_FALSE(fs::exists(tokens_path));

            node.SaveTokens({token_a});
            CHECK(node.GetTokens() == vector<string> {token_a});
        }

        {
            NodeDirectory node {dir, "Alpha"};
            CHECK(node.GetTokens() == vector<string> {token_a});

            node.SaveTokens({token_a, token_b});
            CHECK(node.GetTokens() == vector<string> {token_a, token_b});
            CHECK(fs::read_file(tokens_path) == optional<string> {token_a + "\n" + token_b + "\n"});
        }

        CHECK(LoadTokens(dir, "Alpha") == vector<string> {token_a, token_b});
    }

    SECTION("EmptyListEmptiesTheFile")
    {
        {
            NodeDirectory node {dir, "Alpha"};
            node.SaveTokens({token_a, token_b});
            node.SaveTokens({});
            CHECK(node.GetTokens().empty());
            CHECK(fs::read_file(tokens_path) == optional<string> {string {}});
        }

        CHECK(LoadTokens(dir, "Alpha").empty());
    }

    SECTION("DamagedFileStopsTheNodeAndStaysAsItIs")
    {
        vector<string> damaged_contents {
            token_a.substr(1) + "\n",
            token_a + "0\n",
            "g" + token_a.substr(1) + "\n",
            token_a + "\r\n",
            token_a,
            token_a + "\n" + token_b.substr(1),
            token_a + "\n\n" + token_b + "\n",
            token_a + token_b + "\n",
            "\n",
            "\xEF\xBB\xBF" + token_a + "\n",
            string(token_a.size() + 1, '\0'),
        };

        for (const string& content : damaged_contents) {
            INFO(content);
            REQUIRE(fs::write_file(tokens_path, content));
            CheckRefused(dir, "Alpha", "Token file of the node is damaged");
            CHECK(fs::read_file(tokens_path) == optional<string> {content});
        }

        // The refused objects gave the lock back
        REQUIRE(fs::write_file(tokens_path, token_a + "\n"));
        CHECK(LoadTokens(dir, "Alpha") == vector<string> {token_a});
    }

    SECTION("UnreadableFileIsNoMissingFile")
    {
        REQUIRE(fs::create_directories(tokens_path));
        CheckRefused(dir, "Alpha", "Token file of the node is damaged");
        CHECK(fs::is_dir(tokens_path));

#if FO_LINUX || FO_MAC
        // A link to itself leads nowhere, and nothing can tell whether there was a file
        std::filesystem::path loop_path {fs::make_path(tokens_path)};
        REQUIRE(fs::remove_dir_tree(tokens_path));
        std::filesystem::create_symlink(loop_path.filename(), loop_path);
        CHECK_FALSE(fs::exists(tokens_path));
        CheckRefused(dir, "Alpha", "Token file of the node is damaged");
        CHECK(std::filesystem::is_symlink(loop_path));
#endif
    }

    SECTION("LeftoverTemporaryFileDoesNotDisturb")
    {
        string temp_path {tokens_path + ".tmp"};
        REQUIRE(fs::write_file(tokens_path, token_a + "\n"));
        REQUIRE(fs::write_file(temp_path, token_b.substr(1)));

        {
            NodeDirectory node {dir, "Alpha"};
            CHECK(node.GetTokens() == vector<string> {token_a});

            node.SaveTokens({token_a, token_b});
            CHECK_FALSE(fs::exists(temp_path));
        }

        CHECK(LoadTokens(dir, "Alpha") == vector<string> {token_a, token_b});
    }

    // The run of a node that crashed stays open while its directory serves another name
    SECTION("NodeNamesDoNotShareTokens")
    {
        NodeDirectory {dir, "Alpha"}.SaveTokens({token_a});

        {
            NodeDirectory node {dir, "Beta"};
            CHECK(node.GetTokens().empty());
            node.SaveTokens({token_b});
            node.SaveTokens({});
        }

        CHECK(LoadTokens(dir, "Alpha") == vector<string> {token_a});
        CHECK(LoadTokens(dir, "Beta").empty());
    }

    SECTION("MalformedTokensAreRefusedBeforeTheFileIsTouched")
    {
        NodeDirectory node {dir, "Alpha"};
        node.SaveTokens({token_a});

        for (const string& malformed : vector<string> {"", token_b.substr(1), token_b + "0", "\n" + token_b.substr(1), "g" + token_b.substr(1)}) {
            INFO(malformed);
            CHECK_THROWS_AS(node.SaveTokens({token_b, malformed}), VerificationException);
            CHECK(node.GetTokens() == vector<string> {token_a});
            CHECK(fs::read_file(tokens_path) == optional<string> {token_a + "\n"});
        }
    }

    // Directories that are not empty stand for whatever keeps a file from being written or replaced
    SECTION("FailedSaveKeepsTheOldTokens")
    {
        string temp_path {tokens_path + ".tmp"};
        auto message_matcher {Catch::Matchers::ContainsSubstring("NodeDirectoryException: Token file of the node can't be saved")};

        NodeDirectory node {dir, "Alpha"};
        node.SaveTokens({token_a});

        REQUIRE(fs::create_directories(strex(temp_path).combine_path("Inside").str()));
        CHECK_THROWS_WITH(node.SaveTokens({token_b}), message_matcher);
        CHECK(node.GetTokens() == vector<string> {token_a});
        CHECK(fs::read_file(tokens_path) == optional<string> {token_a + "\n"});
        REQUIRE(fs::remove_dir_tree(temp_path));

        REQUIRE(fs::remove_file(tokens_path));
        REQUIRE(fs::create_directories(strex(tokens_path).combine_path("Inside").str()));
        CHECK_THROWS_WITH(node.SaveTokens({token_b}), message_matcher);
        CHECK(node.GetTokens() == vector<string> {token_a});
        REQUIRE(fs::remove_dir_tree(tokens_path));

        node.SaveTokens({token_a, token_b});
        CHECK(fs::read_file(tokens_path) == optional<string> {token_a + "\n" + token_b + "\n"});
    }

    // A node that crashes at every start adds a token each time, and its first token may be the one that counts
    SECTION("LongCrashLoopKeepsEveryToken")
    {
        vector<string> tokens {};

        for (int32_t i {0}; i != 40000; i++) {
            tokens.emplace_back(strex("{:032x}", i));
        }

        NodeDirectory {dir, "Alpha"}.SaveTokens(tokens);
        CHECK(LoadTokens(dir, "Alpha") == tokens);
    }
}

TEST_CASE("NodeDirectoryLock")
{
    string dir {MakeTempNodeDir("lock")};
    auto cleanup {scope_exit([&dir]() noexcept { (void)fs::remove_dir_tree(dir); })};
    string token_a {"00112233445566778899aabbccddeeff"};
    string token_b {"FFEEDDCCBBAA99887766554433221100"};
    string lock_path {strex(dir).combine_path("Node.lock").str()};

    SECTION("OneDirectoryServesOneHolder")
    {
        string_view refusal {"Lock file of the node is held by another process or can't be opened"};
        optional<NodeDirectory> node {};
        node.emplace(dir, "Alpha");
        node->SaveTokens({token_a});

        CheckRefused(dir, "Alpha", refusal);
        CheckRefused(dir, "Beta", refusal);

        // The refused ones took nothing away from the holder
        node->SaveTokens({token_a, token_b});
        CHECK(node->GetTokens() == vector<string> {token_a, token_b});
        CheckRefused(dir, "Alpha", refusal);

        string other_dir {strex(dir).combine_path("Other").str()};
        CHECK(LoadTokens(other_dir, "Alpha").empty());

        node.reset();
        CHECK(LoadTokens(dir, "Alpha") == vector<string> {token_a, token_b});
    }

    SECTION("MissingDirectoryIsCreated")
    {
        string deep_dir {strex(dir).combine_path("Серверы/узел 1").str()};
        NodeDirectory {deep_dir + "/", "Alpha"}.SaveTokens({token_a});

        CHECK(fs::exists(strex(deep_dir).combine_path("Node.lock").str()));
        CHECK(fs::read_file(MakeTokensPath(deep_dir, "Alpha")) == optional<string> {token_a + "\n"});
        CHECK(LoadTokens(deep_dir, "Alpha") == vector<string> {token_a});
    }

    SECTION("DirectoryInPlaceOfTheLockFileIsRefused")
    {
        REQUIRE(fs::create_directories(lock_path));
        CheckRefused(dir, "Alpha", "Lock file of the node is held by another process or can't be opened");
    }

    SECTION("FileInPlaceOfTheDirectoryIsRefused")
    {
        REQUIRE(fs::write_file(dir, string_view {"file"}));
        CheckRefused(dir, "Alpha", "Directory of the node can't be created");
    }

    SECTION("EmptyPathIsTheWorkingDirectory")
    {
        REQUIRE(fs::create_directories(dir));
        std::filesystem::path previous_path {std::filesystem::current_path()};
        auto restore_path {scope_exit([&previous_path]() noexcept {
            std::error_code error {};
            std::filesystem::current_path(previous_path, error);
        })};
        std::filesystem::current_path(std::filesystem::path {fs::make_path(dir)});

        NodeDirectory {"", "Alpha"}.SaveTokens({token_a});
        CHECK(fs::exists(lock_path));
        CHECK(fs::read_file(MakeTokensPath(dir, "Alpha")) == optional<string> {token_a + "\n"});
        CHECK(LoadTokens("", "Alpha") == vector<string> {token_a});
    }
}

FO_END_NAMESPACE
