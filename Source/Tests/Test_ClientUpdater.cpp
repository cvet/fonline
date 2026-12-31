// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "Application.h"
#include "FileSystem.h"
#include "ResourcePack.h"
#include "Settings.h"
#include "Test_BakerHelpers.h"
#include "TextPack.h"
#include "Updater.h"

FO_BEGIN_NAMESPACE

TEST_CASE("ClientUpdaterSplashLayoutKeepsTheRequestedGeometry", "[updater]")
{
    isize32 source {400, 200};
    isize32 viewport {600, 400};

    CHECK((GetUpdaterSplashRect(source, viewport, UpdaterSplashLayout::Fit) == frect32 {0, 50, 600, 300}));
    CHECK((GetUpdaterSplashRect(source, viewport, UpdaterSplashLayout::Stretch) == frect32 {0, 0, 600, 400}));
    CHECK((GetUpdaterSplashRect(source, viewport, UpdaterSplashLayout::Fill) == frect32 {-100, 0, 800, 400}));
    CHECK((GetUpdaterSplashRect(source, viewport, UpdaterSplashLayout::Center) == frect32 {100, 100, 400, 200}));
    CHECK((GetUpdaterSplashRect(source, {300, 100}, UpdaterSplashLayout::Center) == frect32 {-50, -50, 400, 200}));
    CHECK((GetUpdaterSplashRect({3, 5}, {8, 8}, UpdaterSplashLayout::Fill) == frect32 {0, -3, 8, 14}));
    CHECK((GetUpdaterSplashRect({0, 200}, viewport, UpdaterSplashLayout::Fit) == frect32 {}));
    CHECK((GetUpdaterSplashRect(source, {600, 0}, UpdaterSplashLayout::Fill) == frect32 {}));
}

TEST_CASE("ClientUpdaterSplashLayoutUsesCanonicalSettingValues", "[updater]")
{
    CHECK(ParseUpdaterSplashLayout("Fit") == UpdaterSplashLayout::Fit);
    CHECK(ParseUpdaterSplashLayout("Stretch") == UpdaterSplashLayout::Stretch);
    CHECK(ParseUpdaterSplashLayout("Fill") == UpdaterSplashLayout::Fill);
    CHECK(ParseUpdaterSplashLayout("Center") == UpdaterSplashLayout::Center);
    CHECK(ParseUpdaterSplashLayout("") == UpdaterSplashLayout::Fit);
    CHECK_FALSE(ParseUpdaterSplashLayout("fill").has_value());

    // The bake accepts exactly these words, so the updater has to know each of them
    for (string_view word : GlobalSettings::GetSettingWords(SettingNames::Updater_SplashLayout)) {
        CAPTURE(word);
        CHECK(ParseUpdaterSplashLayout(word).has_value());
    }
}

TEST_CASE("ClientUpdaterInfoPositionUsesCanonicalSettingValues", "[updater]")
{
    CHECK(ParseUpdaterInfoPosition("Top") == UpdaterInfoPosition::Top);
    CHECK(ParseUpdaterInfoPosition("Center") == UpdaterInfoPosition::Center);
    CHECK(ParseUpdaterInfoPosition("Bottom") == UpdaterInfoPosition::Bottom);
    CHECK(ParseUpdaterInfoPosition("") == UpdaterInfoPosition::Center);
    CHECK_FALSE(ParseUpdaterInfoPosition("top").has_value());
    CHECK_FALSE(ParseUpdaterInfoPosition("1").has_value());

    for (string_view word : GlobalSettings::GetSettingWords(SettingNames::Updater_InfoPosition)) {
        CAPTURE(word);
        CHECK(ParseUpdaterInfoPosition(word).has_value());
    }
}

TEST_CASE("ClientUpdaterInfoTakesItsPartOfTheScreen", "[updater]")
{
    CHECK((GetUpdaterInfoRect({600, 401}, UpdaterInfoPosition::Top) == irect32 {0, 0, 600, 200}));
    CHECK((GetUpdaterInfoRect({600, 401}, UpdaterInfoPosition::Center) == irect32 {0, 0, 600, 401}));
    CHECK((GetUpdaterInfoRect({600, 401}, UpdaterInfoPosition::Bottom) == irect32 {0, 200, 600, 200}));
}

namespace TestClientUpdater
{
    // Candidates stay away from other suites; editors and unrelated processes may still own one
    static std::atomic_uint16_t OfflineServerPort {29500};

    static auto FindUnusedServerPort() -> uint16_t
    {
        REQUIRE(net_sockets::startup());

        tcp_server probe {};

        for (int32_t attempt {0};; attempt++) {
            REQUIRE(attempt < 64);
            uint16_t port {OfflineServerPort.fetch_add(1)};

            if (probe.listen("127.0.0.1", port, 1)) {
                probe.close();
                return port;
            }
        }
    }

    static auto MakeUpdaterClientSettings(uint16_t port) -> GlobalSettings
    {
        GlobalSettings settings {GlobalSettings(false)};

        settings.SetupDefaultSettings();
        settings.ApplyAutoSettings({});

        BakerTests::ApplySelfContainedClientSettings(settings);
        BakerTests::OverrideSetting(settings.Network.ServerPort, port);
        BakerTests::OverrideSetting(settings.Updater.SplashPack, string {"TestUpdaterUi"});

        return settings;
    }

    // The updater draws its own screen before it has downloaded anything, so it reads a font off disk
    // at construction; without one it cannot be built at all
    static auto PrepareUpdaterBakeOutput() -> string
    {
        std::chrono::steady_clock::rep suffix {std::chrono::steady_clock::now().time_since_epoch().count()};
        string dir_name {strex("fo_client_updater_offline_{}", suffix).str()};
        std::filesystem::path base {std::filesystem::temp_directory_path() / std::filesystem::path {fs::make_path(dir_name)}};
        string bake_dir {fs::path_to_string(base)};
        string fonts_dir {strex(bake_dir).combine_path("Embedded/Fonts").str()};

        REQUIRE(fs::create_directories(fonts_dir));

        vector<uint8_t> default_font {BakerTests::MakeDefaultTestFont()};
        REQUIRE(fs::write_file(strex(fonts_dir).combine_path("FOnline-Regular.ttf").str(), default_font));

        string effects_dir {strex(bake_dir).combine_path("Embedded/Effects").str()};
        REQUIRE(fs::create_directories(effects_dir));

        for (string_view name : {"ImGui_Default", "2D_Default", "Flush_RenderTarget"}) {
            REQUIRE(fs::write_file(strex(effects_dir).combine_path(strex("{}.fofx", name).str()).str(), "[Effect]\nPasses = 1\n"));
            REQUIRE(fs::write_file(strex(effects_dir).combine_path(strex("{}.fofx-1-info", name).str()).str(), "[EffectInfo]\n"));
        }

        FileSystem ui_resources {};
        ui_resources.AddDirSource(strex(bake_dir).combine_path("Embedded").str(), true);
        auto ui_files {ui_resources.GetAllFiles()};
        ResourcePackWriter ui_pack {strex(bake_dir).combine_path("TestUpdaterUi.fores").str()};

        for (size_t i {0}; i < ui_files.GetFilesCount(); i++) {
            auto file {ui_resources.ReadFile(ui_files.GetFileByIndex(i).GetPath())};
            REQUIRE(file);
            ui_pack.AddFile(file.GetPath(), file.GetDataSpan());
        }

        ui_pack.Finish();

        return bake_dir;
    }

    static auto WaitForUpdaterResult(Updater& updater) -> bool
    {
        for (int32_t i {0}; i < 2000; i++) {
            if (updater.Process()) {
                return true;
            }

            coarse_sleep(std::chrono::milliseconds {2});
        }

        return false;
    }
}

TEST_CASE("ClientUpdaterMeetsAnOfflineServerAsAConnectionFailure")
{
    using namespace TestClientUpdater;

    uint16_t port {FindUnusedServerPort()};
    GlobalSettings client_settings {MakeUpdaterClientSettings(port)};
    string bake_output {PrepareUpdaterBakeOutput()};
    auto cleanup_bake_output {scope_exit([&bake_output]() noexcept { (void)fs::remove_dir_tree(bake_output); })};
    BakerTests::OverrideSetting(client_settings.Baking.BakeOutput, bake_output);

    // Nothing is listening on this port: the player starts the client while the server is down
    Updater updater {&client_settings, &GetApp()->MainWindow};
    REQUIRE(WaitForUpdaterResult(updater));

    CHECK(updater.IsAborted());
    CHECK(updater.GetResult() == UpdaterResult::ConnectionFailed);

    // The generic Failed result would tell the player to reinstall a client that is not at fault, and
    // would file one crash report for every server restart
    CHECK_FALSE(IsUpdaterFailureReportable(updater.GetResult()));
}

TEST_CASE("ClientUpdaterStartsWithUnknownPlacementWords")
{
    using namespace TestClientUpdater;

    GlobalSettings client_settings {MakeUpdaterClientSettings(FindUnusedServerPort())};
    string bake_output {PrepareUpdaterBakeOutput()};
    auto cleanup_bake_output {scope_exit([&bake_output]() noexcept { (void)fs::remove_dir_tree(bake_output); })};
    BakerTests::OverrideSetting(client_settings.Baking.BakeOutput, bake_output);
    BakerTests::OverrideSetting(client_settings.Updater.SplashLayout, string {"Tile"});
    BakerTests::OverrideSetting(client_settings.Updater.InfoPosition, string {"Left"});

    std::mutex log_locker {};
    vector<string> log_lines {};
    logging::set_callback("updater-placement-words", [&](logging::type, string_view message, nptr<const stack_trace::catched_data>) {
        std::scoped_lock locker {log_locker};
        log_lines.emplace_back(message);
    });
    auto restore_logger {scope_exit([]() noexcept { logging::set_callback("updater-placement-words", {}); })};

    auto count_log_lines {[&](string_view part) {
        std::scoped_lock locker {log_locker};
        return std::ranges::count_if(log_lines, [part](const string& line) { return line.find(part) != string::npos; });
    }};

    // Only the updater can bring a client the corrected profile, so a wrong word there must not stop it
    Updater updater {&client_settings, &GetApp()->MainWindow};
    REQUIRE(WaitForUpdaterResult(updater));
    CHECK(updater.GetResult() == UpdaterResult::ConnectionFailed);

    CHECK(count_log_lines("Client updater: unknown splash layout 'Tile', using Fit") == 1);
    CHECK(count_log_lines("Client updater: unknown info position 'Left', using Center") == 1);
}

TEST_CASE("ClientUpdaterHoldsTheScreenOnceAskedToPromptForARestart")
{
    using namespace TestClientUpdater;

    GlobalSettings client_settings {MakeUpdaterClientSettings(FindUnusedServerPort())};
    string bake_output {PrepareUpdaterBakeOutput()};
    auto cleanup_bake_output {scope_exit([&bake_output]() noexcept { (void)fs::remove_dir_tree(bake_output); })};
    BakerTests::OverrideSetting(client_settings.Baking.BakeOutput, bake_output);
    BakerTests::OverrideSetting(client_settings.Client.Language, string {"test"});

    // The fixture font draws few letters, and a request it could not draw would go to a system message box
    hash_storage hashes {};
    TextPack texts {&hashes};
    texts.LoadFromFotxtEntries(ParseFotxt("[Updater test]\nRestartRequired = \"AAA\"\n", "Updater.test.fotxt"), "Updater.test.fotxt");
    REQUIRE(fs::write_file(strex(bake_output).combine_path("Embedded/Embedded.Updater.test.fotxt-bin").str(), texts.GetBinaryData()));

    Updater updater {&client_settings, &GetApp()->MainWindow};
    REQUIRE(WaitForUpdaterResult(updater));
    CHECK_FALSE(updater.IsRestartPromptShown());
    CHECK(updater.Process());

    updater.ShowRestartPrompt();
    CHECK(updater.IsRestartPromptShown());
    CHECK_FALSE(updater.Process());
}

TEST_CASE("ClientUpdaterGivesUpOnAServerThatStopsAnswering")
{
    using namespace TestClientUpdater;

    REQUIRE(net_sockets::startup());
    uint16_t port {FindUnusedServerPort()};

    // The system accepts the connection and nothing ever serves it, which is what a stopped or hung server, or a peer
    // gone from the network, looks like from the client
    tcp_server silent_server {};
    REQUIRE(silent_server.listen("127.0.0.1", port, 8));

    GlobalSettings client_settings {MakeUpdaterClientSettings(port)};
    string bake_output {PrepareUpdaterBakeOutput()};
    auto cleanup_bake_output {scope_exit([&bake_output]() noexcept { (void)fs::remove_dir_tree(bake_output); })};
    BakerTests::OverrideSetting(client_settings.Baking.BakeOutput, bake_output);
    BakerTests::OverrideSetting(client_settings.ClientNetwork.PingTimeoutMs, 300);

    Updater updater {&client_settings, &GetApp()->MainWindow};
    REQUIRE(WaitForUpdaterResult(updater));

    CHECK(updater.IsAborted());
    CHECK(updater.GetResult() == UpdaterResult::ConnectionFailed);
}

TEST_CASE("ClientUpdaterWaitsForAnotherClientsUpdate")
{
    using namespace TestClientUpdater;

    GlobalSettings settings {MakeUpdaterClientSettings(FindUnusedServerPort())};
    string install {PrepareUpdaterBakeOutput()};
    string writable {strex("{}_writable", install).str()};
    auto cleanup {scope_exit([&]() noexcept {
        (void)fs::remove_dir_tree(install);
        (void)fs::remove_dir_tree(writable);
    })};

    BakerTests::OverrideSetting(settings.Baking.BakeOutput, install);
    settings.ApplyWritableRoot(writable);
    string resources {GetClientWritableResourceDir(settings)};
    string live {strex(resources).combine_path("Held.fores").str()};
    string backup {strex("{}{}", live, REPLACED_FILE_BACKUP_SUFFIX).str()};
    REQUIRE(fs::write_file(backup, "previous"));

    // Held by a thread of its own, because on Windows the thread that owns the named mutex may take it again
    std::promise<bool> held {};
    std::promise<void> release {};
    std::thread other_client {[&] {
        fs::disk_directory_lock lock {resources};
        held.set_value(static_cast<bool>(lock));
        release.get_future().wait();
    }};

    auto join_other_client {scope_exit([&]() noexcept {
        safe_call([&] {
            release.set_value();
            other_client.join();
        });
    })};

    REQUIRE(held.get_future().get());

    Updater updater {&settings, &GetApp()->MainWindow};

    for (int32_t i {0}; i < 20; i++) {
        CHECK_FALSE(updater.Process());
        coarse_sleep(std::chrono::milliseconds {5});
    }

    // Waiting is neither a failure nor a start: the interrupted replacement the other client may be finishing stays put
    CHECK_FALSE(updater.IsAborted());
    CHECK(fs::exists(backup));
    CHECK_FALSE(fs::exists(live));

    release.set_value();
    other_client.join();
    join_other_client.release();

    REQUIRE(WaitForUpdaterResult(updater));
    CHECK(updater.GetResult() == UpdaterResult::ConnectionFailed);
    CHECK(fs::read_file(live) == optional<string> {"previous"});
    CHECK_FALSE(fs::exists(backup));
}

TEST_CASE("ClientUpdaterRecoversNestedBackupsBeforeConnecting")
{
    using namespace TestClientUpdater;

    GlobalSettings settings {MakeUpdaterClientSettings(FindUnusedServerPort())};
    string install {PrepareUpdaterBakeOutput()};
    string writable {strex("{}_writable", install).str()};
    auto cleanup {scope_exit([&]() noexcept {
        (void)fs::remove_dir_tree(install);
        (void)fs::remove_dir_tree(writable);
    })};

    BakerTests::OverrideSetting(settings.Baking.BakeOutput, install);
    settings.ApplyWritableRoot(writable);
    string resources {GetClientWritableResourceDir(settings)};
    string binaries {GetClientBinaryDir(settings.Common.UserWritablePath)};

    auto in_dir {[](string_view directory, string_view name) { return strex(directory).combine_path(name).str(); }};
    auto backup_of {[](string_view name) { return strex("{}{}", name, REPLACED_FILE_BACKUP_SUFFIX).str(); }};

    for (const string& directory : {resources, binaries}) {
        REQUIRE(fs::write_file(in_dir(directory, backup_of("Sub/Missing")), "previous"));
        REQUIRE(fs::write_file(in_dir(directory, backup_of("Sub/Current")), "previous"));
        REQUIRE(fs::write_file(in_dir(directory, "Sub/Current"), "current"));
        REQUIRE(fs::write_file(in_dir(directory, backup_of("Sub/")), "unrelated"));

        // A portable client sweeps the folder the player unpacked it into, where their own copies live too
        REQUIRE(fs::write_file(in_dir(directory, "Sub/Notes.txt"), "notes"));
        REQUIRE(fs::write_file(in_dir(directory, "Sub/Notes.txt-backup"), "player copy"));
    }

    Updater updater {&settings, &GetApp()->MainWindow};

    for (const string& directory : {resources, binaries}) {
        CHECK(fs::read_file(in_dir(directory, "Sub/Missing")) == optional<string> {"previous"});
        CHECK(fs::read_file(in_dir(directory, "Sub/Current")) == optional<string> {"current"});
        CHECK_FALSE(fs::exists(in_dir(directory, backup_of("Sub/Missing"))));
        CHECK_FALSE(fs::exists(in_dir(directory, backup_of("Sub/Current"))));
        CHECK(fs::read_file(in_dir(directory, backup_of("Sub/"))) == optional<string> {"unrelated"});
        CHECK(fs::read_file(in_dir(directory, "Sub/Notes.txt-backup")) == optional<string> {"player copy"});
    }
}

TEST_CASE("ClientResourcePackCurrencyFollowsTheEffectivePair")
{
    using namespace TestClientUpdater;

    GlobalSettings settings {MakeUpdaterClientSettings(FindUnusedServerPort())};
    string install {PrepareUpdaterBakeOutput()};
    string writable {strex("{}_writable", install).str()};
    string remote {strex("{}_remote", install).str()};
    auto cleanup {scope_exit([&]() noexcept {
        (void)fs::remove_dir_tree(install);
        (void)fs::remove_dir_tree(writable);
        (void)fs::remove_dir_tree(remote);
    })};

    BakerTests::OverrideSetting(settings.Common.Packaged, true);
    BakerTests::OverrideSetting(settings.Common.ResourcesPath, install);
    settings.ApplyWritableRoot(writable);
    REQUIRE(fs::create_directories(remote));

    string base_path {strex(install).combine_path("Art.fores").str()};
    string target_path {strex(remote).combine_path("Art.fores").str()};
    auto write_pack {[](string_view path, string_view content) {
        ResourcePackWriter writer {path};
        writer.AddFile("Shared.txt", {reinterpret_cast<const uint8_t*>("shared"), 6});
        writer.AddFile("Changed.txt", {reinterpret_cast<const uint8_t*>(content.data()), content.size()});
        writer.Finish();
    }};

    write_pack(base_path, "installed");
    write_pack(target_path, "server");

    ResourcePackHeader base_header {};
    REQUIRE(ReadResourcePackHeader(base_path, base_header));
    ResourcePackSource target {target_path};
    CHECK(IsClientResourcePackCurrent(settings, "Art", base_header.ContentHash));
    CHECK_FALSE(IsClientResourcePackCurrent(settings, "Art", target.GetContentHash()));

    // An installed base plus a committed patch never has the server base's size, so only the content identity
    // of the pair can tell the game client what the updater already knows
    string patch_path {GetClientResourcePatchPath(settings, "Art")};
    REQUIRE(fs::create_directories(strex(patch_path).extract_dir().str()));
    ResourcePatchWriter writer {base_path, patch_path, target.GetEntryRefs(), target.GetContentHash()};
    fs::disk_read_file remote_file {target_path};
    fs::disk_directory_lock patch_lock {strex(patch_path).extract_dir().str()};
    writer.Begin(patch_lock);

    for (const ResourcePackEntryRef& entry : writer.GetDownloads()) {
        vector<uint8_t> payload {vector<uint8_t>(numeric_cast<size_t>(entry.StoredSize))};
        REQUIRE(remote_file.read_at(entry.DataOffset, payload));
        writer.AddEncodedFile(payload);
    }

    writer.Finish();
    CHECK(IsClientResourcePackCurrent(settings, "Art", target.GetContentHash()));
    CHECK_FALSE(IsClientResourcePackCurrent(settings, "Art", base_header.ContentHash));
    CHECK_FALSE(IsClientResourcePackCurrent(settings, "Missing", target.GetContentHash()));
}

TEST_CASE("ClientRuntimeBootstrapPublishesCompleteSelectorsAndRetainsThePreviousSelectionOnFailure")
{
    auto root_path {std::filesystem::temp_directory_path() / std::format("fo_bootstrap_{}", std::chrono::steady_clock::now().time_since_epoch().count())};
    string root {fs::path_to_string(root_path)};
    auto cleanup {scope_exit([&root]() noexcept { (void)fs::remove_dir_tree(root); })};
    string selector {fs::path_to_string(root_path / "runtime.fo-runtime")};
    string first_target {fs::path_to_string(root_path / "first" / "Runtime.dll")};
    string second_target {fs::path_to_string(root_path / "second" / "Runtime.dll")};
    REQUIRE(WriteClientRuntimeBootstrapTarget(selector, first_target, "Runtime.dll"));
    auto previous {fs::read_file(selector)};
    REQUIRE(previous.has_value());
    fs::disk_read_file reader {selector};
    REQUIRE(static_cast<bool>(reader));

    CHECK_FALSE(WriteClientRuntimeBootstrapTarget(selector, "relative/Runtime.dll", "Runtime.dll"));
    CHECK(fs::read_file(selector) == previous);
    REQUIRE(WriteClientRuntimeBootstrapTarget(selector, second_target, "Runtime.dll"));
    CHECK(ReadClientRuntimeBootstrapTarget(selector, "Runtime.dll") == optional<string> {fs::resolve_path(second_target)});
    vector<uint8_t> old_bytes {vector<uint8_t>(previous->size())};
    REQUIRE(reader.read_at(0, old_bytes));
    CHECK((string_view {make_ptr(old_bytes.data()).reinterpret_as<const char>().get(), old_bytes.size()} == *previous));
    CHECK(fs::list_dir_file_names(root).size() == 1);
}

#if FO_WINDOWS
TEST_CASE("ClientRuntimeBootstrapPublicationFailurePreservesThePreviousSelector")
{
    auto root_path {std::filesystem::temp_directory_path() / std::format("fo_bootstrap_readonly_{}", std::chrono::steady_clock::now().time_since_epoch().count())};
    string root {fs::path_to_string(root_path)};
    string selector {fs::path_to_string(root_path / "runtime.fo-runtime")};
    string first_target {fs::path_to_string(root_path / "first" / "Runtime.dll")};
    string second_target {fs::path_to_string(root_path / "second" / "Runtime.dll")};

    // Restored before removal: Windows refuses to delete a readonly file
    auto cleanup {scope_exit([&]() noexcept {
        std::error_code restore_error {};
        std::filesystem::permissions(std::filesystem::path {fs::make_path(selector)}, std::filesystem::perms::owner_write | std::filesystem::perms::group_write | std::filesystem::perms::others_write, std::filesystem::perm_options::add, restore_error);

        (void)fs::remove_dir_tree(root);
    })};

    REQUIRE(WriteClientRuntimeBootstrapTarget(selector, first_target, "Runtime.dll"));
    auto previous {fs::read_file(selector)};
    REQUIRE(previous.has_value());

    std::error_code perms_error {};
    std::filesystem::permissions(std::filesystem::path {fs::make_path(selector)}, std::filesystem::perms::owner_write | std::filesystem::perms::group_write | std::filesystem::perms::others_write, std::filesystem::perm_options::remove, perms_error);
    REQUIRE_FALSE(perms_error);

    REQUIRE_FALSE(WriteClientRuntimeBootstrapTarget(selector, second_target, "Runtime.dll"));
    CHECK(fs::read_file(selector) == previous);
    CHECK(ReadClientRuntimeBootstrapTarget(selector, "Runtime.dll") == optional<string> {fs::resolve_path(first_target)});
    CHECK(fs::list_dir_file_names(root).size() == 1);
}
#endif

FO_END_NAMESPACE
