// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "DiskSpace.h"
#include "ResourcePack.h"
#include "Test_ClientServerIntegrationHelpers.h"
#include "TextPack.h"
#include "Updater.h"

#if FO_WINDOWS
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <winioctl.h>

#include "WinApiUndef.inc"
#endif

FO_BEGIN_NAMESPACE

namespace TestDiskSpace
{
    static constexpr uint64_t MEGABYTE {1024 * 1024};

    // A volume no test machine has room for, and far from the overflow of the sums over it
    static constexpr uint64_t UNREACHABLE_SIZE {uint64_t {1} << 60};

    // A hole takes no space in the published pack
    static auto ExtendWithHole(string_view path, uint64_t size) -> bool
    {
#if FO_WINDOWS
        HANDLE file {::CreateFileW(strex(path).to_wide_char().c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};

        if (file == INVALID_HANDLE_VALUE) {
            return false;
        }

        auto close_file {scope_exit([file]() noexcept { ::CloseHandle(file); })};
        DWORD returned_bytes {0};
        LARGE_INTEGER end {};
        end.QuadPart = numeric_cast<LONGLONG>(size);

        return ::DeviceIoControl(file, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned_bytes, nullptr) != 0 && ::SetFilePointerEx(file, end, nullptr, FILE_BEGIN) != 0 && ::SetEndOfFile(file) != 0;
#else
        fs::disk_write_file file {path, fs::disk_write_mode::append};
        return file && file.truncate_to(size);
#endif
    }

    static auto MakeStoredEntry(string_view path, uint64_t offset, uint64_t size, uint64_t content_hash) -> ResourcePackEntryRef
    {
        ResourcePackEntryRef entry {};
        entry.Path = path;
        entry.DataOffset = offset;
        entry.StoredSize = size;
        entry.DecodedSize = size;
        entry.FileContentHash = content_hash;
        return entry;
    }

    static auto MakeIndex(const vector<ResourcePackEntryRef>& entries) -> vector<uint8_t>
    {
        vector<uint8_t> index {vector<uint8_t>(entries.size() * RESOURCE_PACK_ENTRY_SIZE)};

        for (size_t i {0}; i < entries.size(); i++) {
            const ResourcePackEntryRef& entry {entries[i]};
            size_t offset {i * RESOURCE_PACK_ENTRY_SIZE};
            span_write_uint32(index, offset, numeric_cast<uint32_t>(index.size()));
            span_write_uint32(index, offset + 4, numeric_cast<uint32_t>(entry.Path.size()));
            span_write_uint64(index, offset + 8, entry.DataOffset);
            span_write_uint64(index, offset + 16, entry.StoredSize);
            span_write_uint64(index, offset + 24, entry.DecodedSize);
            span_write_uint32(index, offset + 32, entry.Codec);
            span_write_uint32(index, offset + 36, entry.Source);
            span_write_uint64(index, offset + 40, entry.FileContentHash);
            index.insert(index.end(), entry.Path.begin(), entry.Path.end());
        }

        return index;
    }

    // Carries the shared file for real and one more file as a hole; its body hash is never reached
    static auto WriteOversizedPack(string_view path, string_view shared_name, const vector<uint8_t>& shared, uint64_t hole_size) -> bool
    {
        uint64_t hole_offset {RESOURCE_PACK_HEADER_SIZE + shared.size()};
        vector<ResourcePackEntryRef> entries {};
        entries.emplace_back(MakeStoredEntry("Huge.bin", hole_offset, hole_size, 1));
        entries.emplace_back(MakeStoredEntry(shared_name, RESOURCE_PACK_HEADER_SIZE, shared.size(), HashResourceBytes(RESOURCE_PACK_HASH_SEED, shared)));
        vector<uint8_t> index {MakeIndex(entries)};

        ResourcePackHeader header {};
        header.PackHash = 0x1234;
        header.ContentHash = ComputeResourcePackContentHash(entries);
        header.DataOffset = RESOURCE_PACK_HEADER_SIZE;
        header.DataSize = shared.size() + hole_size;
        header.IndexOffset = header.DataOffset + header.DataSize;
        header.IndexStoredSize = index.size();
        header.IndexDecodedSize = index.size();
        header.EntryCount = numeric_cast<uint32_t>(entries.size());
        header.VersionMajor = RESOURCE_PACK_VERSION_MAJOR;
        header.VersionMinor = RESOURCE_PACK_VERSION_MINOR;

        {
            fs::disk_write_file file {path};

            if (!file || !file.write(SerializeResourcePackHeader(header)) || !file.write(shared)) {
                return false;
            }
        }

        if (!ExtendWithHole(path, header.IndexOffset)) {
            return false;
        }

        fs::disk_write_file file {path, fs::disk_write_mode::append};
        return file && file.write(index);
    }
}

TEST_CASE("DiskSpaceShortageIsFoundOnlyWhenTheVolumeLacksRoom")
{
    using namespace TestDiskSpace;

    string dir {TestClientServerIntegration::MakeTempClientUpdaterBakeDir("disk-space")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(dir); })};
    REQUIRE(fs::create_directories(dir));

    CHECK_FALSE(FindDiskSpaceShortage(dir, 0).has_value());
    CHECK_FALSE(FindDiskSpaceShortage(dir, 1).has_value());
    CHECK_NOTHROW(VerifyDiskSpace(dir, 1));

    // The caches are checked before their directories exist
    for (const string& checked_dir : {dir, strex(dir).combine_path("not/created/yet").str()}) {
        auto shortage {FindDiskSpaceShortage(checked_dir, UNREACHABLE_SIZE)};
        REQUIRE(shortage.has_value());
        CHECK(shortage->Path == checked_dir);
        CHECK(shortage->RequiredBytes == UNREACHABLE_SIZE);
        REQUIRE(shortage->AvailableBytes.has_value());
        CHECK(*shortage->AvailableBytes < UNREACHABLE_SIZE);
        CHECK_THROWS_AS(VerifyDiskSpace(checked_dir, UNREACHABLE_SIZE), DiskSpaceException);
    }
}

TEST_CASE("FailedDiskWriteIsBlamedOnSpaceOnlyWithEvidence")
{
    using namespace TestDiskSpace;

    string dir {TestClientServerIntegration::MakeTempClientUpdaterBakeDir("disk-write")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(dir); })};
    REQUIRE(fs::create_directories(dir));

    // A locked or forbidden file on a volume with room stays an ordinary failure
    CHECK_FALSE(DiagnoseFailedDiskWrite(dir, 1).has_value());
    CHECK_NOTHROW(ThrowIfDiskWriteLackedSpace(dir, 1));
    CHECK(DiagnoseFailedDiskWrite(dir, UNREACHABLE_SIZE).has_value());

    // The system may refuse a write that the free space figure allows; the message must not contradict it
    auto refused {DiagnoseFailedDiskWrite(dir, 1, true)};
    REQUIRE(refused.has_value());
    CHECK_FALSE(refused->AvailableBytes.has_value());
    CHECK_THROWS_AS(ThrowIfDiskWriteLackedSpace(dir, 1, true), DiskSpaceException);
}

TEST_CASE("DiskSpaceMessageAsksForSpaceInsteadOfAReinstall")
{
    using namespace TestDiskSpace;

#if FO_WINDOWS
    string path {"C:/Users/Player/AppData/Local/Game/Resources"};
    string_view place {"C:"};
#else
    string path {"/home/player/game/Resources"};
    string_view place {"/home/player/game/Resources"};
#endif

    string message {MakeDiskSpaceMessage({.Path = path, .RequiredBytes = 20137930, .AvailableBytes = 3 * MEGABYTE + 5})};
    CHECK(message == strex("Not enough disk space ({}). Free up another 17 MB and start the game again.", place).str());

    string close_message {MakeDiskSpaceMessage({.Path = path, .RequiredBytes = 3 * MEGABYTE + 10, .AvailableBytes = 3 * MEGABYTE + 5})};
    CHECK(close_message.find("another 1 MB") != string::npos);

    string runtime_message {MakeDiskSpaceMessage({.Path = path, .RequiredBytes = 18760192, .AvailableBytes = 0})};
    CHECK(runtime_message.find("another 18 MB") != string::npos);

    string unknown_message {MakeDiskSpaceMessage({.Path = path, .RequiredBytes = MEGABYTE})};
    CHECK(unknown_message == strex("Not enough disk space ({}). The game needs 1 MB of free space to start.", place).str());
}

TEST_CASE("ClientDiskSpaceMessageUsesEmbeddedLanguageBeforeResourcesAreReady")
{
    using namespace TestClientServerIntegration;
    using namespace TestDiskSpace;

    string dir {MakeTempClientUpdaterBakeDir("space-text")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(dir); })};
    string embedded {strex(dir).combine_path("Embedded").str()};
    REQUIRE(fs::create_directories(embedded));

    GlobalSettings settings {MakeClientTestSettings(IntegrationTestPort.fetch_add(1))};
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, dir);
    BakerTests::OverrideSetting(settings.Client.Language, string {"test"});
    DiskSpaceShortage shortage {.Path = dir, .RequiredBytes = 5 * MEGABYTE + 1, .AvailableBytes = 4 * MEGABYTE + 1};
    CHECK(MakeClientDiskSpaceMessage(shortage, settings) == MakeDiskSpaceMessage(shortage));

    hash_storage hashes {};
    TextPack texts {&hashes};
    texts.LoadFromFotxtEntries(ParseFotxt("[Updater test]\nFreeDiskSpace = \"missing {mb} on {volume}\"\nRequiredDiskSpace = \"need {mb} on {volume}\"\n", "Updater.test.fotxt"), "Updater.test.fotxt");
    auto data {texts.GetBinaryData()};
    REQUIRE(fs::write_file(strex(embedded).combine_path("Embedded.Updater.test.fotxt-bin").str(), data));

    CHECK(GetUpdaterText("FreeDiskSpace", "default", settings) == "missing {mb} on {volume}");
    CHECK(GetUpdaterText("RestartRequired", "default", settings) == "default");
    CHECK(MakeClientDiskSpaceMessage(shortage, settings).starts_with("missing 1 on "));
    shortage.AvailableBytes.reset();
    CHECK(MakeClientDiskSpaceMessage(shortage, settings).starts_with("need 6 on "));
    BakerTests::OverrideSetting(settings.Client.Language, string {"other"});
    CHECK(MakeClientDiskSpaceMessage(shortage, settings) == MakeDiskSpaceMessage(shortage));
}

TEST_CASE("DiskWriteFileReportsAFullVolume")
{
    string dir {TestClientServerIntegration::MakeTempClientUpdaterBakeDir("disk-full")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(dir); })};
    REQUIRE(fs::create_directories(dir));
    array<uint8_t, 4> bytes {1, 2, 3, 4};

    fs::disk_write_file healthy {strex(dir).combine_path("Healthy.bin").str()};
    REQUIRE(healthy);
    CHECK(healthy.write(bytes));
    CHECK(healthy.flush());
    CHECK_FALSE(healthy.is_out_of_space());

    // A directory can't be opened as a file, and that has nothing to do with space
    fs::disk_write_file refused {dir};
    CHECK_FALSE(refused);
    CHECK_FALSE(refused.is_out_of_space());

#if FO_WINDOWS
    int32_t previous_errno {errno};
    unsigned long previous_system_error {_doserrno};
    auto restore_errors {scope_exit([&]() noexcept {
        errno = previous_errno;
        _doserrno = previous_system_error;
    })};

    // What the runtime leaves after a write and after a flush that met a full disk
    errno = ENOSPC;
    _doserrno = 0;
    CHECK(winapi::is_last_file_error_no_space());
    errno = EBADF;
    _doserrno = ERROR_DISK_FULL;
    CHECK(winapi::is_last_file_error_no_space());
    errno = EACCES;
    _doserrno = ERROR_ACCESS_DENIED;
    CHECK_FALSE(winapi::is_last_file_error_no_space());
#elif FO_LINUX
    fs::disk_write_file full {"/dev/full", fs::disk_write_mode::append};
    REQUIRE(full);
    CHECK_FALSE(full.write(bytes));
    CHECK(full.is_out_of_space());

    fs::disk_write_file moved {std::move(full)};
    CHECK(moved.is_out_of_space());
    moved.close();
    CHECK(moved.is_out_of_space());
#endif
}

TEST_CASE("ClientUpdaterReportsAFullDiskAndRecoversOnceSpaceIsFreed")
{
    using namespace TestClientServerIntegration;
    using namespace TestDiskSpace;

    // An installed pack is updated by a patch and a missing one is downloaded whole; each has its own space check
    bool pack_installed {GENERATE(true, false)};
    string install {PrepareClientUpdaterBakeOutput()};
    string published_root {MakeTempClientUpdaterBakeDir("space-published")};
    string published {strex(published_root).combine_path("Client").str()};
    string writable {MakeTempClientUpdaterBakeDir("space-writable")};
    auto cleanup {scope_exit([&]() noexcept {
        (void)fs::remove_dir_tree(install);
        (void)fs::remove_dir_tree(published_root);
        (void)fs::remove_dir_tree(writable);
    })};
    REQUIRE(fs::create_directories(published));
    REQUIRE(fs::create_directories(writable));
    vector<uint8_t> metadata {BakerTests::MakeMetadataBlob({})};

    for (const string& directory : {install, published}) {
        ResourcePackWriter writer {strex(directory).combine_path("TestMetadata.fores").str()};
        writer.AddFile("Metadata.fometa-client", metadata);
        writer.Finish();
    }

    vector<uint8_t> shared {vector<uint8_t>(65536, numeric_cast<uint8_t>('b'))};
    string installed_pack {strex(install).combine_path("Art.fores").str()};
    string published_pack {strex(published).combine_path("Art.fores").str()};
    string resources_dir {strex(writable).combine_path("Resources").str()};

    // A small download fits on either side of the oversized one
    for (string_view name : {"Add.fores", "Tail.fores"}) {
        ResourcePackWriter writer {strex(published).combine_path(name).str(), {0, 100}};
        writer.AddFile("More.bin", shared);
        writer.Finish();
    }

    if (pack_installed) {
        ResourcePackWriter writer {installed_pack, {0, 100}};
        writer.AddFile("Keep.bin", shared);
        writer.Finish();
    }

    auto installed_bytes {fs::read_file(installed_pack)};

    // The server copies and hashes every pack it publishes, so the volume is made small instead of the pack huge
    uint64_t hole_size {8 * MEGABYTE};
    LimitAvailableDiskSpaceForTests(hole_size / 2);
    auto lift_limit {scope_exit([]() noexcept { LimitAvailableDiskSpaceForTests(std::nullopt); })};

    if (!WriteOversizedPack(published_pack, "Keep.bin", shared, hole_size)) {
        SKIP("The temporary directory does not support sparse files");
    }

    auto synchronize {[&](const function<void(Updater&)>& check) {
        uint16_t port {IntegrationTestPort.fetch_add(1)};
        GlobalSettings server_settings {MakeServerTestSettings(port)};
        BakerTests::OverrideSetting(server_settings.Common.Packaged, true);
        BakerTests::OverrideSetting(server_settings.Common.ResourcesPath, published_root);
        auto server_pack_config {ConfigFile("[ResourcePack]\nName = TestMetadata\nClientOnly = True\n[ResourcePack]\nName = Add\nClientOnly = True\n[ResourcePack]\nName = Art\nClientOnly = True\n[ResourcePack]\nName = Tail\nClientOnly = True\n")};
        server_settings.ApplyConfigFile(server_pack_config, "");
        BakerTests::OverrideSetting(server_settings.Common.PlatformBinariesPath, strex(published).combine_path("NoBinaries").str());
        BakerTests::OverrideSetting(server_settings.ServerNetwork.UpdateFilesInMemory, false);
        auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
        auto shutdown {scope_exit([&]() noexcept { safe_call([&] { server->Shutdown(); }); })};
        string error {WaitForServerStart(server)};
        INFO(error);
        REQUIRE(error.empty());

        GlobalSettings client_settings {MakeClientTestSettings(port)};
        BakerTests::OverrideSetting(client_settings.Common.Packaged, true);
        BakerTests::OverrideSetting(client_settings.Common.ResourcesPath, install);
        auto client_pack_config {ConfigFile("[ResourcePack]\nName = Embedded\nClientOnly = True\n[ResourcePack]\nName = TestMetadata\nClientOnly = True\n[ResourcePack]\nName = Add\nClientOnly = True\n[ResourcePack]\nName = Art\nClientOnly = True\n[ResourcePack]\nName = Tail\nClientOnly = True\n")};
        client_settings.ApplyConfigFile(client_pack_config, "");
        client_settings.ApplyWritableRoot(writable);
        Updater updater {&client_settings, &GetApp()->MainWindow};
        REQUIRE(WaitForUpdaterResult(updater));
        check(updater);
    }};

    synchronize([&](Updater& updater) {
        CHECK(updater.IsAborted());
        REQUIRE(updater.GetResult() == UpdaterResult::NotEnoughDiskSpace);
        CHECK_FALSE(IsUpdaterFailureReportable(updater.GetResult()));

        const auto& shortage {updater.GetDiskShortage()};
        REQUIRE(shortage.has_value());
        CHECK(shortage->RequiredBytes >= hole_size + shared.size());
        REQUIRE(shortage->AvailableBytes.has_value());
        CHECK(*shortage->AvailableBytes < shortage->RequiredBytes);
        CHECK(MakeDiskSpaceMessage(*shortage).starts_with("Not enough disk space ("));
    });

    // The refused update leaves the installed client as it was
    CHECK(fs::read_file(installed_pack) == installed_bytes);
    CHECK_FALSE(fs::exists(strex(resources_dir).combine_path("Art.patch.fores").str()));
    CHECK_FALSE(fs::exists(strex(resources_dir).combine_path("~Art.fores").str()));

    if (!pack_installed) {
        CHECK_FALSE(fs::exists(strex(resources_dir).combine_path("Add.fores").str()));
    }

    // The same update at a size that fits stands in for the space the player has freed
    LimitAvailableDiskSpaceForTests(std::nullopt);

    {
        ResourcePackWriter writer {published_pack, {0, 100}};
        writer.AddFile("Huge.bin", metadata);
        writer.AddFile("Keep.bin", shared);
        writer.Finish();
    }

    synchronize([&](Updater& updater) {
        CHECK(updater.GetResult() == UpdaterResult::ResourcesReady);
        CHECK_FALSE(updater.GetDiskShortage().has_value());
    });
}

FO_END_NAMESPACE
