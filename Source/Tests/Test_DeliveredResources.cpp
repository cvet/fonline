// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "DeliveredResources.h"
#include "FileSystem.h"
#include "OnDemandResources.h"
#include "ResourceReceiver.h"
#include "Test_BakerHelpers.h"

FO_BEGIN_NAMESPACE

struct SentResource
{
    ResourcePackEntryRef Entry {};
    vector<uint8_t> Stored {};
};

static auto MakeTempStoreDir(string_view name) -> string
{
    auto base {std::filesystem::temp_directory_path() / std::format("lf_delivered_{}_{}", name, std::chrono::steady_clock::now().time_since_epoch().count())};
    return fs::path_to_string(base);
}

static auto MakeContent(size_t size, uint32_t seed) -> vector<uint8_t>
{
    vector<uint8_t> content {vector<uint8_t>(size)};
    uint32_t state {seed * 2654435761u + 1};

    for (uint8_t& value : content) {
        state = state * 1664525u + 1013904223u;
        value = static_cast<uint8_t>(state >> 24);
    }

    return content;
}

static auto MakeSentResource(string_view path, const vector<uint8_t>& content) -> SentResource
{
    SentResource resource {};
    resource.Stored = EncodeResourceBlob(content, {}, resource.Entry.Codec);
    resource.Entry.Path = path;
    resource.Entry.StoredSize = numeric_cast<uint64_t>(resource.Stored.size());
    resource.Entry.DecodedSize = numeric_cast<uint64_t>(content.size());
    resource.Entry.FileContentHash = HashResourceBytes(RESOURCE_PACK_HASH_SEED, content);
    return resource;
}

static auto MakeDigests(const vector<SentResource>& resources) -> vector<uint64_t>
{
    OnDemandResourceIndex index {};

    for (const SentResource& resource : resources) {
        index.Resources.emplace_back(OnDemandResource {.Pack = "Art", .Path = resource.Entry.Path, .Size = resource.Entry.DecodedSize, .ContentHash = resource.Entry.FileContentHash});
    }

    return MakeOnDemandResourceDigests(index);
}

static auto MakeSentResources(size_t count, size_t size) -> vector<SentResource>
{
    vector<SentResource> resources {};

    for (size_t i {0}; i < count; i++) {
        resources.emplace_back(MakeSentResource(strex("Art/Picture{:03}.fofrm", i).str(), MakeContent(size, numeric_cast<uint32_t>(i + 1))));
    }

    return resources;
}

static auto TakeAllChanges(DeliveredResources& store) -> DeliveredResourcesChanges
{
    store.WaitForWorker();
    return store.TakeChanges();
}

static auto ReadStoreFile(const DataSource& source, string_view path) -> optional<vector<uint8_t>>
{
    size_t size {0};
    uint64_t write_time {0};
    auto data {source.OpenFile(path, size, write_time)};

    if (!data) {
        return std::nullopt;
    }

    const_span<uint8_t> bytes {make_const_span(data.get(), size)};
    return vector<uint8_t> {bytes.begin(), bytes.end()};
}

static auto ListStoreFiles(string_view directory) -> vector<string>
{
    vector<string> files {};

    for (const string& name : fs::list_dir_file_names(directory)) {
        if (name.ends_with(".fores")) {
            files.emplace_back(strex(directory).combine_path(name).str());
        }
    }

    std::ranges::sort(files);
    return files;
}

static void DamageFile(string_view path, size_t position)
{
    optional<string> data {fs::read_file(path)};
    REQUIRE(data.has_value());
    REQUIRE(position < data->size());
    (*data)[position] = static_cast<char>((*data)[position] ^ 0x5A);
    REQUIRE(fs::write_file(path, *data));
}

TEST_CASE("DeliveredResourcesOutliveTheirSession")
{
    string directory {MakeTempStoreDir("session")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(directory); })};
    vector<SentResource> resources {MakeSentResources(5, 3000)};
    vector<uint64_t> digests {MakeDigests(resources)};

    {
        DeliveredResources store {digests, {.Directory = directory}};
        CHECK(std::ranges::all_of(store.MakeHeldBitmap(), [](uint8_t bits) { return bits == 0; }));

        for (size_t i {0}; i < 3; i++) {
            store.Receive(resources[i].Entry, resources[i].Stored);
        }

        store.WaitForWorker();
        CHECK_FALSE(store.IsFileExists(resources[0].Entry.Path));

        DeliveredResourcesChanges changes {store.TakeChanges()};
        CHECK(changes.Arrived.size() == 3);
        CHECK(changes.Lost.empty());

        for (const DeliveredResourceChange& change : changes.Arrived) {
            CHECK((store.MakeHeldBitmap()[change.DigestIndex / 8] & (1u << (change.DigestIndex % 8))) != 0);
        }

        CHECK(ReadStoreFile(store, resources[1].Entry.Path) == MakeContent(3000, 2));
        CHECK(ListStoreFiles(directory).empty());

        store.Flush();
        CHECK(TakeAllChanges(store).Arrived.empty());
        CHECK(ListStoreFiles(directory).size() == 1);
        CHECK(ReadStoreFile(store, resources[1].Entry.Path) == MakeContent(3000, 2));

        // The rest is written by the destructor
        store.Receive(resources[3].Entry, resources[3].Stored);
    }

    {
        DeliveredResources store {digests, {.Directory = directory}};
        size_t size {0};
        uint64_t write_time {0};

        for (size_t i {0}; i < 4; i++) {
            CHECK(store.GetFileInfo(resources[i].Entry.Path, size, write_time));
            CHECK(size == 3000);
            CHECK(ReadStoreFile(store, resources[i].Entry.Path) == MakeContent(3000, numeric_cast<uint32_t>(i + 1)));
        }

        CHECK_FALSE(store.IsFileExists(resources[4].Entry.Path));
        CHECK(store.GetFileNames("Art", true, "fofrm").size() == 4);
        CHECK(store.GetIndexSnapshot().value().size() == 4);
    }

    SECTION("AnotherBuildSeesOnlyWhatItSharesWithTheOldOne")
    {
        vector<SentResource> next_build {resources};
        next_build[0] = MakeSentResource(resources[0].Entry.Path, MakeContent(3000, 77));
        DeliveredResources store {MakeDigests(next_build), {.Directory = directory}};
        CHECK_FALSE(store.IsFileExists(resources[0].Entry.Path));
        CHECK(store.IsFileExists(resources[1].Entry.Path));

        store.Receive(next_build[0].Entry, next_build[0].Stored);
        CHECK(TakeAllChanges(store).Arrived.size() == 1);
        CHECK(ReadStoreFile(store, resources[0].Entry.Path) == MakeContent(3000, 77));
    }

    SECTION("ContentOfNoBuildIsNotAccepted")
    {
        DeliveredResources store {digests, {.Directory = directory}};
        SentResource foreign {MakeSentResource("Art/Foreign.fofrm", MakeContent(100, 5))};
        CHECK_THROWS(store.Receive(foreign.Entry, foreign.Stored));
    }
}

TEST_CASE("DeliveredResourcesAskAgainForDamagedContent")
{
    string directory {MakeTempStoreDir("damage")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(directory); })};
    vector<SentResource> resources {MakeSentResources(2, 5000)};
    vector<uint64_t> digests {MakeDigests(resources)};

    SECTION("PayloadDamagedOnTheWay")
    {
        DeliveredResources store {digests, {.Directory = directory}};
        vector<uint8_t> damaged {resources[0].Stored};
        damaged[100] = static_cast<uint8_t>(damaged[100] ^ 1);
        store.Receive(resources[0].Entry, damaged);
        DeliveredResourcesChanges changes {TakeAllChanges(store)};
        CHECK(changes.Arrived.empty());
        REQUIRE(changes.Lost.size() == 1);
        CHECK(changes.Lost.front().Path == resources[0].Entry.Path);

        store.Receive(resources[0].Entry, resources[0].Stored);
        CHECK(TakeAllChanges(store).Arrived.size() == 1);
    }

    SECTION("PayloadDamagedOnTheDisk")
    {
        {
            DeliveredResources store {digests, {.Directory = directory}};
            store.Receive(resources[0].Entry, resources[0].Stored);
            store.Receive(resources[1].Entry, resources[1].Stored);
        }

        vector<string> files {ListStoreFiles(directory)};
        REQUIRE(files.size() == 1);
        ResourcePackSource segment {files.front()};
        vector<ResourcePackEntryRef> entries {segment.GetEntryRefs()};
        REQUIRE(entries.size() == 2);
        DamageFile(files.front(), numeric_cast<size_t>(entries.front().DataOffset) + 10);

        {
            DeliveredResources store {digests, {.Directory = directory}};
            CHECK(store.IsFileExists(entries.front().Path));
            CHECK_FALSE(ReadStoreFile(store, entries.front().Path).has_value());
            CHECK(ReadStoreFile(store, entries.back().Path).has_value());
            DeliveredResourcesChanges changes {TakeAllChanges(store)};
            REQUIRE(changes.Lost.size() == 1);
            CHECK(changes.Lost.front().Path == entries.front().Path);
            CHECK_FALSE(store.IsFileExists(entries.front().Path));

            // File times move in steps
            std::this_thread::sleep_for(std::chrono::milliseconds {50});
            const SentResource& again {resources[0].Entry.Path == entries.front().Path ? resources[0] : resources[1]};
            store.Receive(again.Entry, again.Stored);
        }

        DeliveredResources store {digests, {.Directory = directory}};
        CHECK(ReadStoreFile(store, entries.front().Path).has_value());
        CHECK(ReadStoreFile(store, entries.back().Path).has_value());
    }

    SECTION("DamagedCopyDoesNotStandForTheSameContent")
    {
        {
            DeliveredResources store {digests, {.Directory = directory}};
            store.Receive(resources[0].Entry, resources[0].Stored);
        }

        vector<string> files {ListStoreFiles(directory)};
        REQUIRE(files.size() == 1);
        DamageFile(files.front(), numeric_cast<size_t>(ResourcePackSource(files.front()).GetEntryRefs().front().DataOffset) + 10);

        {
            DeliveredResources store {digests, {.Directory = directory}};
            CHECK_FALSE(ReadStoreFile(store, resources[0].Entry.Path).has_value());
            CHECK(TakeAllChanges(store).Lost.size() == 1);

            std::this_thread::sleep_for(std::chrono::milliseconds {50});
            store.Receive(resources[0].Entry, resources[0].Stored);
            store.Flush();
            CHECK(TakeAllChanges(store).Arrived.size() == 1);
            CHECK(ReadStoreFile(store, resources[0].Entry.Path) == MakeContent(5000, 1));
            CHECK(ListStoreFiles(directory).size() == 2);
        }

        DeliveredResources store {digests, {.Directory = directory}};
        CHECK(ReadStoreFile(store, resources[0].Entry.Path) == MakeContent(5000, 1));
        CHECK(TakeAllChanges(store).Lost.empty());
        CHECK(ListStoreFiles(directory).size() == 1);
        CHECK(ReadStoreFile(store, resources[0].Entry.Path) == MakeContent(5000, 1));
    }

    SECTION("SegmentWithoutAReadableCatalog")
    {
        {
            DeliveredResources store {digests, {.Directory = directory}};
            store.Receive(resources[0].Entry, resources[0].Stored);
        }

        vector<string> files {ListStoreFiles(directory)};
        REQUIRE(files.size() == 1);
        DamageFile(files.front(), 0);

        DeliveredResources store {digests, {.Directory = directory}};
        CHECK_FALSE(store.IsFileExists(resources[0].Entry.Path));
        CHECK(ListStoreFiles(directory).empty());
    }
}

TEST_CASE("DeliveredResourcesWorkWithoutADisk")
{
    vector<SentResource> resources {MakeSentResources(6, 1000)};
    vector<uint64_t> digests {MakeDigests(resources)};

    SECTION("DirectoryThatCannotExist")
    {
        string occupied {MakeTempStoreDir("occupied")};
        auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_file(occupied); })};
        REQUIRE(fs::write_file(occupied, "not a directory"));

        DeliveredResources store {digests, {.Directory = occupied, .SegmentSize = 1}};
        store.Receive(resources[0].Entry, resources[0].Stored);
        CHECK(TakeAllChanges(store).Arrived.size() == 1);
        CHECK(ReadStoreFile(store, resources[0].Entry.Path) == MakeContent(1000, 1));
        CHECK(fs::read_file(occupied) == optional<string> {"not a directory"});
    }

    SECTION("OldestContentLeavesALimitedMemory")
    {
        DeliveredResources store {digests, {.MemoryLimit = 3500}};

        for (size_t i {0}; i < 3; i++) {
            store.Receive(resources[i].Entry, resources[i].Stored);
        }

        CHECK(TakeAllChanges(store).Dropped.empty());

        for (size_t i {3}; i < 5; i++) {
            store.Receive(resources[i].Entry, resources[i].Stored);
        }

        DeliveredResourcesChanges changes {TakeAllChanges(store)};
        CHECK(changes.Arrived.size() == 2);
        CHECK(changes.Lost.empty());
        REQUIRE(changes.Dropped.size() == 2);
        CHECK(changes.Dropped[0].Path == resources[0].Entry.Path);
        CHECK(changes.Dropped[1].Path == resources[1].Entry.Path);
        CHECK_FALSE(store.IsFileExists(resources[0].Entry.Path));
        CHECK(store.IsFileExists(resources[4].Entry.Path));
    }
}

TEST_CASE("DeliveredResourcesMergeSmallAndOutdatedSegments")
{
    string directory {MakeTempStoreDir("merge")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(directory); })};
    vector<SentResource> resources {MakeSentResources(20, 1500)};
    vector<uint64_t> digests {MakeDigests(resources)};

    {
        DeliveredResources store {digests, {.Directory = directory, .SegmentSize = 1}};

        for (const SentResource& resource : resources) {
            store.Receive(resource.Entry, resource.Stored);
        }

        CHECK(TakeAllChanges(store).Arrived.size() == resources.size());
    }

    REQUIRE(ListStoreFiles(directory).size() == resources.size());
    string abandoned {strex(directory).combine_path("~1-2.fores").str()};
    REQUIRE(fs::write_file(abandoned, "half of a segment"));

    SECTION("SmallOnes")
    {
        DeliveredResources store {digests, {.Directory = directory}};
        CHECK_FALSE(fs::exists(abandoned));
        DeliveredResourcesChanges changes {TakeAllChanges(store)};
        CHECK(changes.Arrived.empty());
        CHECK(changes.Lost.empty());
        CHECK(ListStoreFiles(directory).size() == 1);

        for (size_t i {0}; i < resources.size(); i++) {
            CHECK(ReadStoreFile(store, resources[i].Entry.Path) == MakeContent(1500, numeric_cast<uint32_t>(i + 1)));
        }
    }

    SECTION("OutdatedOnesGiveTheirSpaceBack")
    {
        vector<SentResource> next_build {resources[3], resources[7]};
        DeliveredResources store {MakeDigests(next_build), {.Directory = directory}};
        CHECK(TakeAllChanges(store).Lost.empty());
        CHECK(ListStoreFiles(directory).size() <= 2);
        CHECK(ReadStoreFile(store, resources[3].Entry.Path) == MakeContent(1500, 4));
        CHECK(ReadStoreFile(store, resources[7].Entry.Path) == MakeContent(1500, 8));
    }

    SECTION("AnotherClientOnTheSameDirectoryKeepsReading")
    {
        DeliveredResources first {digests, {.Directory = directory}};
        DeliveredResources second {digests, {.Directory = directory}};
        (void)TakeAllChanges(first);
        (void)TakeAllChanges(second);

        for (size_t i {0}; i < resources.size(); i++) {
            CHECK(ReadStoreFile(first, resources[i].Entry.Path).has_value());
            CHECK(ReadStoreFile(second, resources[i].Entry.Path).has_value());
        }
    }
}

TEST_CASE("InstalledResourcesMoveToTheDeliveredOnes")
{
    string root {MakeTempStoreDir("keeper")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(root); })};
    REQUIRE(fs::create_directories(root));
    string base_path {strex(root).combine_path("Art.fores").str()};
    string directory {strex(root).combine_path(DELIVERED_RESOURCES_SUBDIR).str()};
    vector<SentResource> resources {MakeSentResources(4, 2000)};

    {
        ResourcePackWriter writer {base_path};
        writer.AddFile(resources[0].Entry.Path, MakeContent(2000, 1));
        writer.AddFile(resources[1].Entry.Path, MakeContent(2000, 2));
        writer.AddFile(resources[2].Entry.Path, MakeContent(2000, 99));
        writer.AddFile("Art/Installed.fofrm", MakeContent(2000, 50));
        writer.Finish();
    }

    vector<uint64_t> digests {MakeDigests(resources)};

    {
        InstalledResourceKeeper keeper {base_path, {}, directory, digests, false};
        CHECK(keeper.GetEntryCount() == 2);
        CHECK(keeper.GetTotalBytes() == resources[0].Entry.StoredSize + resources[1].Entry.StoredSize);
        keeper.Step(1);
        CHECK_FALSE(keeper.IsFinished());

        while (!keeper.IsFinished()) {
            keeper.Step(1);
        }

        CHECK(keeper.GetKeptBytes() == keeper.GetTotalBytes());
    }

    REQUIRE(fs::remove_file(base_path));
    DeliveredResources store {digests, {.Directory = directory}};
    CHECK(ReadStoreFile(store, resources[0].Entry.Path) == MakeContent(2000, 1));
    CHECK(ReadStoreFile(store, resources[1].Entry.Path) == MakeContent(2000, 2));
    CHECK_FALSE(store.IsFileExists(resources[2].Entry.Path));

    SECTION("WhatAPatchHasTakenOutIsKeptToo")
    {
        string target_path {strex(root).combine_path("Target.fores").str()};
        string patch_path {strex(root).combine_path("Art.patch.fores").str()};
        resources = MakeSentResources(6, 2000);
        digests = MakeDigests(resources);

        {
            ResourcePackWriter writer {base_path};
            writer.AddFile(resources[4].Entry.Path, MakeContent(2000, 5));
            writer.AddFile("Art/Installed.fofrm", MakeContent(2000, 50));
            writer.Finish();
        }
        {
            ResourcePackWriter writer {target_path};
            writer.AddFile(resources[5].Entry.Path, MakeContent(2000, 6));
            writer.AddFile("Art/Installed.fofrm", MakeContent(2000, 50));
            writer.Finish();
        }

        {
            ResourcePackSource target {target_path};
            ResourcePatchWriter writer {base_path, patch_path, target.GetEntryRefs(), target.GetContentHash()};
            fs::disk_directory_lock patch_lock {root};
            writer.Begin(patch_lock);
            REQUIRE(writer.GetDownloads().size() == 1);
            writer.AddEncodedFile(target.ReadStoredEntry(writer.GetDownloads().front()));
            writer.Finish();
        }

        // A base that stays goes on giving its own content, so only the one of the patch needs a copy
        bool base_stays {GENERATE(false, true)};
        InstalledResourceKeeper keeper {base_path, patch_path, directory, digests, base_stays};
        CHECK(keeper.GetEntryCount() == (base_stays ? 1 : 2));

        while (!keeper.IsFinished()) {
            keeper.Step(1);
        }

        DeliveredResources next_store {digests, {.Directory = directory}};
        CHECK(next_store.IsFileExists(resources[4].Entry.Path) == !base_stays);
        CHECK(ReadStoreFile(next_store, resources[5].Entry.Path) == MakeContent(2000, 6));
    }

    SECTION("NothingIsKeptTwice")
    {
        ResourcePackWriter writer {base_path};
        writer.AddFile(resources[0].Entry.Path, MakeContent(2000, 1));
        writer.Finish();
        InstalledResourceKeeper keeper {base_path, {}, directory, digests, false};
        CHECK(keeper.GetEntryCount() == 0);
        CHECK(keeper.IsFinished());
    }
}

TEST_CASE("InstalledPacksStillGiveWhatAnUpdateTookOut")
{
    string root {MakeTempStoreDir("superseded")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(root); })};
    string install {strex(root).combine_path("Install").str()};
    string writable {strex(root).combine_path("Writable").str()};
    string updated {strex(writable).combine_path("Resources").str()};
    REQUIRE(fs::create_directories(install));
    REQUIRE(fs::create_directories(updated));
    string installed_path {strex(install).combine_path("Art.fores").str()};
    string updated_path {strex(updated).combine_path("Art.fores").str()};
    vector<SentResource> resources {MakeSentResources(3, 2000)};
    vector<uint64_t> digests {MakeDigests(resources)};

    auto write_pack {[&](string_view path, size_t resource_index) {
        ResourcePackWriter writer {path};
        writer.AddFile(resources[resource_index].Entry.Path, MakeContent(2000, numeric_cast<uint32_t>(resource_index + 1)));
        writer.AddFile("Art/Installed.fofrm", MakeContent(2000, 50));
        writer.Finish();
    }};

    GlobalSettings settings {GlobalSettings(false)};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::OverrideSetting(settings.Common.Packaged, true);
    BakerTests::OverrideSetting(settings.Common.ResourcesPath, install);
    auto pack_config {ConfigFile("[ResourcePack]\nName = Art\nClientOnly = True\n[ResourcePack]\nName = Absent\nClientOnly = True\n")};
    settings.ApplyConfigFile(pack_config, "");
    settings.ApplyWritableRoot(writable);

    // The catalog of a pack in use names everything it gives, so there is nothing to look for in it
    write_pack(installed_path, 0);
    CHECK(GetSupersededPackFiles(settings).empty());

    write_pack(updated_path, 1);
    CHECK(GetSupersededPackFiles(settings) == vector<string> {installed_path});

    REQUIRE(fs::write_file(strex(updated).combine_path("Art.patch.fores").str(), "patch"));
    CHECK(GetSupersededPackFiles(settings) == vector<string> {updated_path, installed_path});

    DeliveredResources store {digests, MakeDeliveredResourcesOptions(settings)};
    CHECK(ReadStoreFile(store, resources[0].Entry.Path) == MakeContent(2000, 1));
    CHECK(ReadStoreFile(store, resources[1].Entry.Path) == MakeContent(2000, 2));
    CHECK_FALSE(store.IsFileExists(resources[2].Entry.Path));
    CHECK_FALSE(store.IsFileExists("Art/Installed.fofrm"));
    CHECK(ListStoreFiles(GetDeliveredResourcesDir(settings)).empty());
}

TEST_CASE("InstalledResourcesHideTheDeliveredOnes")
{
    vector<SentResource> resources {MakeSentResources(2, 500)};
    auto installed {safe_alloc::make_unique<BakerTests::MemoryDataSource>("Installed")};
    installed->AddFile(resources[0].Entry.Path, "installed");
    FileSystem files {};
    files.AddCustomSource(std::move(installed));

    ResourceReceiver receiver {&files, MakeDigests(resources), {}};
    auto store {receiver.GetStore()};

    for (const SentResource& resource : resources) {
        store->Receive(resource.Entry, resource.Stored);
    }

    store->WaitForWorker();
    CHECK_FALSE(files.IsFileExists(resources[1].Entry.Path));
    CHECK(receiver.Process(nullptr).size() == 2);
    CHECK(files.ReadFileText(resources[0].Entry.Path) == "installed");
    CHECK(files.ReadFile(resources[1].Entry.Path).GetData() == MakeContent(500, 2));

    // A source mounted later still goes in front
    auto override_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("Override")};
    override_source->AddFile(resources[1].Entry.Path, "override");
    files.AddCustomSource(std::move(override_source));
    CHECK(files.ReadFileText(resources[1].Entry.Path) == "override");
    CHECK_THROWS(files.AddFallbackSource(safe_alloc::make_unique<BakerTests::MemoryDataSource>("Second")));
}

static auto MakePortion(uint32_t resource_index, const SentResource& resource, uint64_t offset, uint64_t size) -> vector<uint8_t>
{
    NetOutBuffer out_buf {1024};
    out_buf.Write(resource_index);
    out_buf.Write(offset);

    if (offset == 0) {
        out_buf.Write(resource.Entry.Path);
        out_buf.Write(resource.Entry.StoredSize);
        out_buf.Write(resource.Entry.DecodedSize);
        out_buf.Write(resource.Entry.Codec);
        out_buf.Write(resource.Entry.FileContentHash);
    }

    out_buf.Write(numeric_cast<uint32_t>(size));
    out_buf.Push(const_span<uint8_t> {resource.Stored.data() + offset, numeric_cast<size_t>(size)});
    const_span<uint8_t> data {out_buf.GetData()};
    return {data.begin(), data.end()};
}

static void ReceivePortion(ResourceReceiver& receiver, const vector<uint8_t>& portion)
{
    NetInBuffer in_buf {1024};
    in_buf.AddData(portion);
    receiver.ReceiveData(in_buf);
}

TEST_CASE("ResourceReceiverPutsPortionsTogether")
{
    vector<SentResource> resources {MakeSentResources(3, 10000)};
    vector<uint64_t> digests {MakeDigests(resources)};
    vector<uint32_t> numbers {};

    for (const SentResource& resource : resources) {
        uint64_t digest {MakeOnDemandResourceDigest(resource.Entry.Path, resource.Entry.DecodedSize, resource.Entry.FileContentHash)};
        numbers.emplace_back(numeric_cast<uint32_t>(std::distance(digests.begin(), std::ranges::find(digests, digest))));
    }

    FileSystem files {};
    ResourceReceiver receiver {&files, digests, {}};
    NetOutBuffer reports {1024};
    receiver.StartSession(reports);
    size_t session_size {reports.GetDataSize()};
    CHECK(session_size != 0);

    // A resource somebody waits for goes in between the portions of another one
    uint64_t size {resources[0].Entry.StoredSize};
    ReceivePortion(receiver, MakePortion(numbers[0], resources[0], 0, 4000));
    ReceivePortion(receiver, MakePortion(numbers[1], resources[1], 0, resources[1].Entry.StoredSize));
    ReceivePortion(receiver, MakePortion(numbers[0], resources[0], 4000, size - 4000));
    CHECK(receiver.GetReceivedBytes() == size + resources[1].Entry.StoredSize);

    receiver.GetStore()->WaitForWorker();
    CHECK(receiver.Process(&reports).size() == 2);
    CHECK(reports.GetDataSize() > session_size);
    CHECK(files.ReadFile(resources[0].Entry.Path).GetData() == MakeContent(10000, 1));
    CHECK(files.ReadFile(resources[1].Entry.Path).GetData() == MakeContent(10000, 2));

    // Nothing new to tell, nothing sent
    size_t reported_size {reports.GetDataSize()};
    CHECK(receiver.Process(&reports).empty());
    CHECK(reports.GetDataSize() == reported_size);

    SECTION("BrokenPortionsAreRefused")
    {
        SentResource renamed {resources[2]};
        renamed.Entry.Path = "Art/Renamed.fofrm";
        CHECK_THROWS_AS(ReceivePortion(receiver, MakePortion(numeric_cast<uint32_t>(digests.size()), resources[2], 0, 10)), NetBufferException);
        CHECK_THROWS_AS(ReceivePortion(receiver, MakePortion(numbers[2], renamed, 0, 10)), NetBufferException);
        CHECK_THROWS_AS(ReceivePortion(receiver, MakePortion(numbers[2], resources[2], 100, 10)), NetBufferException);

        ReceivePortion(receiver, MakePortion(numbers[2], resources[2], 0, 100));
        CHECK_THROWS_AS(ReceivePortion(receiver, MakePortion(numbers[2], resources[2], 50, 10)), NetBufferException);
        CHECK_THROWS_AS(ReceivePortion(receiver, MakePortion(numbers[2], resources[2], 200, 10)), NetBufferException);
    }

    SECTION("NewSessionForgetsHalfOfAResource")
    {
        ReceivePortion(receiver, MakePortion(numbers[2], resources[2], 0, 100));
        receiver.StartSession(reports);
        CHECK(receiver.GetReceivedBytes() == 0);
        CHECK_THROWS_AS(ReceivePortion(receiver, MakePortion(numbers[2], resources[2], 100, 100)), NetBufferException);
        ReceivePortion(receiver, MakePortion(numbers[2], resources[2], 0, resources[2].Entry.StoredSize));
        receiver.GetStore()->WaitForWorker();
        CHECK(receiver.Process(&reports).size() == 1);
    }
}

FO_END_NAMESPACE
