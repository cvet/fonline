// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#if FO_ANGELSCRIPT_SCRIPTING
#include "AngelScriptBaker.h"
#endif
#include "AudioBaker.h"
#include "BakingReport.h"
#include "ConfigBaker.h"
#include "ConfigFile.h"
#include "EffectBaker.h"
#include "ImageBaker.h"
#include "MapBaker.h"
#include "MetadataBaker.h"
#include "ModelInfoBaker.h"
#include "ModelMeshBaker.h"
#include "ParticleBaker.h"
#include "ProtoBaker.h"
#include "ProtoTextBaker.h"
#include "RawCopyBaker.h"
#include "ResourceUsage.h"
#include "SpriteGeometryBaker.h"
#include "Test_BakerHelpers.h"
#include "TextBaker.h"

FO_DISABLE_WARNINGS_PUSH()
#include <json.hpp>
FO_DISABLE_WARNINGS_POP()

FO_BEGIN_NAMESPACE

TEST_CASE("Baking report accumulates duration before converting to JSON milliseconds")
{
    BakingSettings settings {};
    BakingReport report {&settings};
    report.RecordBakerInvocation("pack", "baker", 1, 0, 0, timespan {600000}, true, {});
    report.RecordBakerInvocation("pack", "baker", 1, 0, 0, timespan {600000}, true, {});
    report.RecordPackDuration("pack", timespan {1200000});

    nlohmann::json json {};
    json = nlohmann::json::parse(report.Serialize());
    CHECK(json.at("bakers").at(0).at("durationMs") == 1);
    CHECK(json.at("packs").at(0).at("bakers").at(0).at("durationMs") == 1);
    CHECK(json.at("packs").at(0).at("durationMs") == 1);
}

TEST_CASE("Baking report rejects duration overflow before changing invocation statistics")
{
    BakingSettings settings {};
    BakingReport report {&settings};
    report.RecordBakerInvocation("first", "baker", 1, 0, 0, timespan {std::numeric_limits<int64_t>::max()}, true, {});
    CHECK_THROWS(report.RecordBakerInvocation("second", "baker", 1, 0, 0, timespan {1}, true, {}));
    CHECK_THROWS(report.RecordBakerInvocation("second", "other", 1, 0, 0, timespan {-1}, true, {}));

    nlohmann::json json {};
    json = nlohmann::json::parse(report.Serialize());
    REQUIRE(json.at("bakers").size() == 1);
    REQUIRE(json.at("packs").size() == 1);
    CHECK(json.at("bakers").at(0).at("invocations") == 1);
    CHECK(json.at("bakers").at(0).at("durationMs") == std::numeric_limits<int64_t>::max() / 1000000);
}

static auto MakeUsageManifest(const ResourceUsage& usage, bool filter_resources, const ResourceUsage::OutputAvailable& available, const ResourceUsage::Dependencies& dependencies) -> string
{
    return MakeResourceUsageManifest(usage.Select({.FilterResources = filter_resources}, available, dependencies), "build", "config");
}

static auto MakeTempBakerSetupDir(string_view name) -> string
{
    auto base {std::filesystem::temp_directory_path() / std::format("lf_{}_{}", name, std::chrono::steady_clock::now().time_since_epoch().count())};
    return fs::path_to_string(base);
}

static auto MakeBakerSetupReportPath(string_view output_dir) -> string
{
    string normalized_output {strex(output_dir).normalize_path_slashes().rtrim("/").str()};
    return strex(normalized_output).combine_path("Baking.report.json").str();
}

static auto MakeBakerSetupFullReportPath(string_view output_dir) -> string
{
    string normalized_output {strex(output_dir).normalize_path_slashes().rtrim("/").str()};
    return strex(normalized_output).combine_path("Baking.full.report.json").str();
}

static auto ReadBakerSetupReport(string_view output_dir) -> nlohmann::json
{
    auto report_data {fs::read_file(MakeBakerSetupReportPath(output_dir))};
    REQUIRE(report_data.has_value());
    return nlohmann::json::parse(*report_data);
}

static auto FindBakerSetupReportEntry(const nlohmann::json& entries, string_view name) -> const nlohmann::json&
{
    REQUIRE(entries.is_array());
    auto it {std::ranges::find_if(entries, [name](const nlohmann::json& entry) { return entry.at("name").get<std::string>() == name; })};
    REQUIRE(it != entries.end());
    return *it;
}

static auto SumBakerSetupReportCounts(const nlohmann::json& entries) -> uint64_t
{
    REQUIRE(entries.is_array());
    uint64_t total {0};

    for (const nlohmann::json& entry : entries) {
        total += entry.at("count").get<uint64_t>();
    }

    return total;
}

static auto MakeBakerSetupSpriteMeshTga() -> vector<uint8_t>
{
    constexpr uint16_t width {16};
    constexpr uint16_t height {16};
    constexpr size_t header_size {18};
    vector<uint8_t> data {vector<uint8_t>(header_size + numeric_cast<size_t>(width) * height * 4)};
    data[2] = 2; // Uncompressed true-color image
    data[12] = numeric_cast<uint8_t>(width & 0xFF);
    data[13] = numeric_cast<uint8_t>(width >> 8);
    data[14] = numeric_cast<uint8_t>(height & 0xFF);
    data[15] = numeric_cast<uint8_t>(height >> 8);
    data[16] = 32;
    data[17] = 8; // Eight attribute bits carry alpha

    for (uint16_t y {0}; y < height; y++) {
        for (uint16_t x {0}; x < width; x++) {
            bool opaque {(x < 4 && y < 4) || (x >= width - 4 && y >= height - 4)};
            size_t pixel_offset {header_size + (numeric_cast<size_t>(y) * width + x) * 4};
            data[pixel_offset + 0] = 255;
            data[pixel_offset + 1] = 255;
            data[pixel_offset + 2] = 255;
            data[pixel_offset + 3] = opaque ? 255 : 0;
        }
    }

    return data;
}

static void SetBakerSetupFileWriteTime(string_view path, std::filesystem::file_time_type time)
{
    std::filesystem::last_write_time(std::filesystem::path {fs::make_path(path)}, time);
}

static auto CalcBakerSetupZipCrc32(string_view data) noexcept -> uint32_t
{
    uint32_t crc {0xFFFFFFFF};

    for (char ch : data) {
        crc ^= numeric_cast<uint8_t>(ch);

        for (size_t bit {0}; bit != 8; bit++) {
            crc = (crc >> 1) ^ ((crc & 1) != 0 ? 0xEDB88320 : 0);
        }
    }

    return crc ^ 0xFFFFFFFF;
}

static void AppendBakerSetupZipLe16(string& output, uint16_t value)
{
    uint8_t byte0 {numeric_cast<uint8_t>(value & 0x00FF)};
    uint8_t byte1 {numeric_cast<uint8_t>((value >> 8) & 0x00FF)};

    output.append(reinterpret_cast<const char*>(&byte0), sizeof(byte0));
    output.append(reinterpret_cast<const char*>(&byte1), sizeof(byte1));
}

static void AppendBakerSetupZipLe32(string& output, uint32_t value)
{
    uint8_t byte0 {numeric_cast<uint8_t>(value & 0x000000FF)};
    uint8_t byte1 {numeric_cast<uint8_t>((value >> 8) & 0x000000FF)};
    uint8_t byte2 {numeric_cast<uint8_t>((value >> 16) & 0x000000FF)};
    uint8_t byte3 {numeric_cast<uint8_t>((value >> 24) & 0x000000FF)};

    output.append(reinterpret_cast<const char*>(&byte0), sizeof(byte0));
    output.append(reinterpret_cast<const char*>(&byte1), sizeof(byte1));
    output.append(reinterpret_cast<const char*>(&byte2), sizeof(byte2));
    output.append(reinterpret_cast<const char*>(&byte3), sizeof(byte3));
}

static auto MakeBakerSetupStoredZip(string_view file_name, string_view file_content, uint32_t declared_size) -> string
{
    string zip {};
    uint16_t name_size {numeric_cast<uint16_t>(file_name.size())};
    uint32_t crc {CalcBakerSetupZipCrc32(file_content)};

    AppendBakerSetupZipLe32(zip, 0x04034B50);
    AppendBakerSetupZipLe16(zip, 20);
    AppendBakerSetupZipLe16(zip, 0);
    AppendBakerSetupZipLe16(zip, 0);
    AppendBakerSetupZipLe16(zip, 0);
    AppendBakerSetupZipLe16(zip, 0);
    AppendBakerSetupZipLe32(zip, crc);
    AppendBakerSetupZipLe32(zip, declared_size);
    AppendBakerSetupZipLe32(zip, declared_size);
    AppendBakerSetupZipLe16(zip, name_size);
    AppendBakerSetupZipLe16(zip, 0);
    zip.append(file_name);
    zip.append(file_content);

    uint32_t central_dir_offset {numeric_cast<uint32_t>(zip.size())};

    AppendBakerSetupZipLe32(zip, 0x02014B50);
    AppendBakerSetupZipLe16(zip, 20);
    AppendBakerSetupZipLe16(zip, 20);
    AppendBakerSetupZipLe16(zip, 0);
    AppendBakerSetupZipLe16(zip, 0);
    AppendBakerSetupZipLe16(zip, 0);
    AppendBakerSetupZipLe16(zip, 0);
    AppendBakerSetupZipLe32(zip, crc);
    AppendBakerSetupZipLe32(zip, declared_size);
    AppendBakerSetupZipLe32(zip, declared_size);
    AppendBakerSetupZipLe16(zip, name_size);
    AppendBakerSetupZipLe16(zip, 0);
    AppendBakerSetupZipLe16(zip, 0);
    AppendBakerSetupZipLe16(zip, 0);
    AppendBakerSetupZipLe16(zip, 0);
    AppendBakerSetupZipLe32(zip, 0);
    AppendBakerSetupZipLe32(zip, 0);
    zip.append(file_name);

    uint32_t central_dir_size {numeric_cast<uint32_t>(zip.size() - central_dir_offset)};

    AppendBakerSetupZipLe32(zip, 0x06054B50);
    AppendBakerSetupZipLe16(zip, 0);
    AppendBakerSetupZipLe16(zip, 0);
    AppendBakerSetupZipLe16(zip, 1);
    AppendBakerSetupZipLe16(zip, 1);
    AppendBakerSetupZipLe32(zip, central_dir_size);
    AppendBakerSetupZipLe32(zip, central_dir_offset);
    AppendBakerSetupZipLe16(zip, 0);

    return zip;
}

static auto MakeBakerSetupStoredZip(string_view file_name, string_view file_content) -> string
{
    return MakeBakerSetupStoredZip(file_name, file_content, numeric_cast<uint32_t>(file_content.size()));
}

TEST_CASE("BakerSetup")
{
    using namespace BakerTests;

    SECTION("ReturnsBakersInCanonicalSetupOrder")
    {
        TestRig rig {};
        vector<string> requested_bakers {
            string(TextBaker::NAME),
            string(MapBaker::NAME),
            string(RawCopyBaker::NAME),
            string(ProtoBaker::NAME),
            string(ImageBaker::NAME),
            string(SpriteGeometryBaker::NAME),
            string(AudioBaker::NAME),
            string(EffectBaker::NAME),
            string(ProtoTextBaker::NAME),
        };
        vector<string> expected_names {};

#if FO_ANGELSCRIPT_SCRIPTING
        requested_bakers.emplace_back(string(AngelScriptBaker::NAME));
        requested_bakers.emplace_back(string(ConfigBaker::NAME));
        requested_bakers.emplace_back(string(MetadataBaker::NAME));

        expected_names.emplace_back(string(MetadataBaker::NAME));
        expected_names.emplace_back(string(ConfigBaker::NAME));
#endif

        expected_names.emplace_back(string(RawCopyBaker::NAME));
        expected_names.emplace_back(string(ImageBaker::NAME));
        expected_names.emplace_back(string(SpriteGeometryBaker::NAME));
        expected_names.emplace_back(string(AudioBaker::NAME));
        expected_names.emplace_back(string(EffectBaker::NAME));
        expected_names.emplace_back(string(ProtoBaker::NAME));
        expected_names.emplace_back(string(MapBaker::NAME));
        expected_names.emplace_back(string(TextBaker::NAME));
        expected_names.emplace_back(string(ProtoTextBaker::NAME));

#if FO_ENABLE_3D
        requested_bakers.emplace_back(string(ModelInfoBaker::NAME));
        requested_bakers.emplace_back(string(ModelMeshBaker::NAME));

        expected_names.emplace_back(string(ModelMeshBaker::NAME));
        expected_names.emplace_back(string(ModelInfoBaker::NAME));
#endif

#if FO_ANGELSCRIPT_SCRIPTING
        expected_names.emplace_back(string(AngelScriptBaker::NAME));
#endif

        auto bakers {MakeRequestedBakers(requested_bakers, rig)};

        REQUIRE(bakers.size() == expected_names.size());

        for (size_t i {0}; i < expected_names.size(); i++) {
            CHECK(bakers[i]->GetName() == expected_names[i]);
        }
    }

    SECTION("ReturnsNoBakersWhenRequestIsEmpty")
    {
        TestRig rig {};
        auto bakers {MakeRequestedBakers({}, rig)};

        CHECK(bakers.empty());
    }

    SECTION("IgnoresUnknownBakerNames")
    {
        TestRig rig {};
        auto bakers {MakeRequestedBakers({"UnknownBaker", string(RawCopyBaker::NAME)}, rig)};

        REQUIRE(bakers.size() == 1);
        CHECK(bakers.front()->GetName() == RawCopyBaker::NAME);
    }

#if FO_ENABLE_3D && (FO_SPARK_PARTICLES || FO_EFFEKSEER_PARTICLES)
    SECTION("PreservesCrossPackBakerDependencyStages")
    {
        TestRig rig {};
        auto bakers {MakeRequestedBakers({string(MapBaker::NAME), string(ProtoBaker::NAME), string(ModelInfoBaker::NAME), string(ParticleBaker::NAME)}, rig)};

        REQUIRE(bakers.size() == 4);

        auto find_order {[&bakers](string_view name) {
            auto it {std::ranges::find_if(bakers, [name](const unique_ptr<BaseBaker>& baker) { return baker->GetName() == name; })};
            REQUIRE(it != bakers.end());
            return (*it)->GetOrder();
        }};

        CHECK(find_order(ParticleBaker::NAME) < find_order(ModelInfoBaker::NAME));
        CHECK(find_order(ModelInfoBaker::NAME) < find_order(ProtoBaker::NAME));
        CHECK(find_order(ProtoBaker::NAME) < find_order(MapBaker::NAME));
    }
#endif
}

TEST_CASE("BakerDataSource")
{
    string temp_dir {MakeTempBakerSetupDir("baker_data_source")};
    string input_dir {strex(temp_dir).combine_path("input").str()};
    string output_dir {strex(temp_dir).combine_path("output").str()};
    string prebaked_input_path {strex(input_dir).combine_path("Data/prebaked.json").str()};
    string prebaked_output_path {strex(output_dir).combine_path("Core/Data/prebaked.json").str()};
    string runtime_input_path {strex(input_dir).combine_path("Data/runtime.json").str()};
    string stale_input_path {strex(input_dir).combine_path("Data/stale.json").str()};
    string stale_output_path {strex(output_dir).combine_path("Core/Data/stale.json").str()};

    ignore_unused(fs::remove_dir_tree(temp_dir));

    REQUIRE(fs::write_file(prebaked_input_path, string_view {"source-prebaked"}));
    std::this_thread::sleep_for(std::chrono::milliseconds {2});
    REQUIRE(fs::write_file(prebaked_output_path, string_view {"cached-prebaked"}));
    REQUIRE(fs::last_write_time(prebaked_input_path) <= fs::last_write_time(prebaked_output_path));

    REQUIRE(fs::write_file(runtime_input_path, string_view {"runtime-source"}));
    REQUIRE(fs::write_file(strex(input_dir).combine_path("Data/Nested/child.json").str(), string_view {"nested-source"}));
    REQUIRE(fs::write_file(strex(input_dir).combine_path("Data/_scratch.json").str(), string_view {"scratch"}));
    REQUIRE(fs::write_file(stale_input_path, string_view {"stale-source"}));
    REQUIRE(fs::write_file(stale_output_path, string_view {"stale-output"}));
    REQUIRE(fs::write_file(strex(input_dir).combine_path("Data/readme.txt").str(), string_view {"ignored"}));

    auto stale_base_time {std::filesystem::file_time_type::clock::now() - std::chrono::minutes {5}};
    SetBakerSetupFileWriteTime(runtime_input_path, stale_base_time);
    SetBakerSetupFileWriteTime(stale_output_path, stale_base_time);
    SetBakerSetupFileWriteTime(stale_input_path, stale_base_time + std::chrono::minutes {1});
    REQUIRE(fs::last_write_time(stale_input_path) > fs::last_write_time(stale_output_path));

    GlobalSettings settings {true};
    settings.SetupDefaultSettings();

    auto config {ConfigFile(strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = true
[ResourcePack]
Name = Core
InputDirs = input
IncludePatterns = **/*.json
ExcludePatterns = **/_*.json
Bakers = {}
)",
        output_dir, RawCopyBaker::NAME)
            .str())};

    settings.ApplyConfigFile(config, temp_dir);

    BakerDataSource data_source {&settings};

    CHECK_FALSE(data_source.IsDiskDir());
    CHECK(data_source.GetPackName() == "Baker");
    CHECK(data_source.IsFileExists("Data/prebaked.json"));
    CHECK(data_source.IsFileExists("Data/runtime.json"));
    CHECK(data_source.IsFileExists("Data/stale.json"));
    CHECK(data_source.IsFileExists("Data/Nested/child.json"));
    CHECK_FALSE(data_source.IsFileExists("Data/_scratch.json"));
    CHECK_FALSE(data_source.IsFileExists("Data/readme.txt"));

    size_t size {0};
    uint64_t write_time {0};

    REQUIRE(data_source.GetFileInfo("Data/prebaked.json", size, write_time));
    CHECK(size == string_view {"cached-prebaked"}.size());
    CHECK(write_time == fs::last_write_time(prebaked_input_path));

    auto prebaked_data {data_source.OpenFile("Data/prebaked.json", size, write_time)};
    REQUIRE(prebaked_data);
    ptr<const uint8_t> prebaked_data_ptr {prebaked_data};
    CHECK(prebaked_data_ptr.reinterpret_as<char>().as_str(size) == "cached-prebaked");

    string runtime_output_path {strex(output_dir).combine_path("Core/Data/runtime.json").str()};
    CHECK_FALSE(fs::exists(runtime_output_path));

    auto runtime_data {data_source.OpenFile("Data/runtime.json", size, write_time)};
    REQUIRE(runtime_data);
    ptr<const uint8_t> runtime_data_ptr {runtime_data};
    CHECK(runtime_data_ptr.reinterpret_as<char>().as_str(size) == "runtime-source");
    REQUIRE(fs::read_file(runtime_output_path).has_value());
    CHECK(*fs::read_file(runtime_output_path) == "runtime-source");
    CHECK(write_time != 0);

    auto stale_data {data_source.OpenFile("Data/stale.json", size, write_time)};
    REQUIRE(stale_data);
    ptr<const uint8_t> stale_data_ptr {stale_data};
    CHECK(stale_data_ptr.reinterpret_as<char>().as_str(size) == "stale-source");
    REQUIRE(fs::read_file(stale_output_path).has_value());
    CHECK(*fs::read_file(stale_output_path) == "stale-source");
    CHECK(write_time == fs::last_write_time(stale_input_path));

    CHECK_FALSE(data_source.GetFileInfo("Data/missing.json", size, write_time));
    CHECK_FALSE(data_source.OpenFile("Data/missing.json", size, write_time));

    auto flat_json {data_source.GetFileNames("Data", false, "json")};
    CHECK(flat_json.size() == 3);
    CHECK(std::ranges::find(flat_json, string {"Data/prebaked.json"}) != flat_json.end());
    CHECK(std::ranges::find(flat_json, string {"Data/runtime.json"}) != flat_json.end());
    CHECK(std::ranges::find(flat_json, string {"Data/stale.json"}) != flat_json.end());
    CHECK(std::ranges::find(flat_json, string {"Data/Nested/child.json"}) == flat_json.end());

    auto recursive_json {data_source.GetFileNames("Data/", true, "json")};
    CHECK(recursive_json.size() == 4);
    CHECK(std::ranges::find(recursive_json, string {"Data/Nested/child.json"}) != recursive_json.end());

    auto flat_all {data_source.GetFileNames("Data", false, "")};
    CHECK(flat_all.size() == 3);
    CHECK(data_source.GetFileNames("Other", true, "json").empty());
    CHECK(data_source.GetFileNames("Data/Nested/child/extra", true, "json").empty());
    CHECK(data_source.GetFileNames("Data", true, "txt").empty());

    CHECK(fs::remove_dir_tree(temp_dir));
}

#if FO_ANGELSCRIPT_SCRIPTING && FO_ENABLE_3D
TEST_CASE("BakerDataSourceRegistersPackOutputsInDependencyOrder")
{
    using namespace BakerTests;

    string temp_dir {MakeTempBakerSetupDir("baker_data_source_dependency_order")};
    string metadata_input_path {strex(temp_dir).combine_path("metadata_input/Metadata.fos").str()};
    string metadata_output_path {strex(temp_dir).combine_path("output/Metadata/Metadata.fometa-client").str()};
    string model_input_path {strex(temp_dir).combine_path("model_input/placeholder.txt").str()};

    ignore_unused(fs::remove_dir_tree(temp_dir));

    REQUIRE(fs::write_file(metadata_input_path, string_view {"void Placeholder() { }"}));
    REQUIRE(fs::write_file(model_input_path, string_view {"placeholder"}));

    auto source_time {std::filesystem::file_time_type::clock::now() - std::chrono::minutes {2}};
    SetBakerSetupFileWriteTime(metadata_input_path, source_time);
    REQUIRE(fs::write_file(metadata_output_path, MakeEmptyMetadataBlob()));
    SetBakerSetupFileWriteTime(metadata_output_path, source_time + std::chrono::minutes {1});

    GlobalSettings settings {true};
    settings.SetupDefaultSettings();

    auto config {ConfigFile(strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = true
[ResourcePack]
Name = Metadata
InputDirs = metadata_input
IncludePatterns = **/*.fos
Bakers = {}
[ResourcePack]
Name = ModelInfo
InputDirs = model_input
IncludePatterns = **/*.fo3d
Bakers = {}
)",
        strex(temp_dir).combine_path("output").str(), MetadataBaker::NAME, ModelInfoBaker::NAME)
            .str())};

    settings.ApplyConfigFile(config, temp_dir);

    BakerDataSource data_source {&settings};

    CHECK(data_source.IsFileExists("Metadata.fometa-client"));
    CHECK(fs::remove_dir_tree(temp_dir));
}

TEST_CASE("BakerDataSourceResolvesMetadataReadDuringModelInfoDiscovery")
{
    using namespace BakerTests;

    // A baker reading another's output mid-discovery only resolves if inputs are published before the loop and
    // outputs as they appear; the .fo3d input is what makes ModelInfoBaker build its engine at all
    string temp_dir {MakeTempBakerSetupDir("baker_data_source_reentrant_metadata")};
    string metadata_input_path {strex(temp_dir).combine_path("metadata_input/Metadata.fos").str()};
    string model_desc_path {strex(temp_dir).combine_path("model_input/Test.fo3d").str()};
    string model_mesh_path {strex(temp_dir).combine_path("model_input/Body.fbx").str()};
    string metadata_output_dir {strex(temp_dir).combine_path("output/Metadata").str()};

    ignore_unused(fs::remove_dir_tree(temp_dir));

    REQUIRE(fs::write_file(metadata_input_path, string_view {"void Placeholder() { }"}));
    REQUIRE(fs::write_file(model_desc_path, string_view {"Model Body.fbx\n"}));
    REQUIRE(fs::write_file(model_mesh_path, string_view {"placeholder"}));

    auto source_time {std::filesystem::file_time_type::clock::now() - std::chrono::minutes {2}};
    SetBakerSetupFileWriteTime(metadata_input_path, source_time);
    SetBakerSetupFileWriteTime(model_desc_path, source_time);
    SetBakerSetupFileWriteTime(model_mesh_path, source_time);

    // RegisterClientStubMetadata reads the server, client and mapper metadata; write all three newer than the
    // source so the re-entrant resolve returns them from disk instead of re-baking mid-discovery
    array<string_view, 3> metadata_targets {"server", "client", "mapper"};

    for (string_view target : metadata_targets) {
        string metadata_output_path {strex(metadata_output_dir).combine_path(strex("Metadata.fometa-{}", target).str()).str()};
        REQUIRE(fs::write_file(metadata_output_path, MakeEmptyMetadataBlob()));
        SetBakerSetupFileWriteTime(metadata_output_path, source_time + std::chrono::minutes {1});
    }

    GlobalSettings settings {true};
    settings.SetupDefaultSettings();

    auto config {ConfigFile(strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = true
[ResourcePack]
Name = Metadata
InputDirs = metadata_input
IncludePatterns = **/*.fos
Bakers = {}
[ResourcePack]
Name = ModelInfo
InputDirs = model_input
IncludePatterns = **/*
Bakers = {}
)",
        strex(temp_dir).combine_path("output").str(), MetadataBaker::NAME, ModelInfoBaker::NAME)
            .str())};

    settings.ApplyConfigFile(config, temp_dir);

    // Construction runs Reindex, whose output-discovery pass triggers the re-entrant metadata read
    CHECK_NOTHROW(BakerDataSource {&settings});

    BakerDataSource data_source {&settings};

    CHECK(data_source.IsFileExists("Metadata.fometa-server"));
    CHECK(data_source.IsFileExists("Metadata.fometa-client"));
    CHECK(data_source.IsFileExists("Metadata.fometa-mapper"));
    CHECK(fs::remove_dir_tree(temp_dir));
}
#endif

TEST_CASE("BakerDataSourcePrefersLaterResourcePack")
{
    string temp_dir {MakeTempBakerSetupDir("baker_data_source_pack_priority")};
    string base_input_path {strex(temp_dir).combine_path("base_input/Data/shared.json").str()};
    string override_input_path {strex(temp_dir).combine_path("override_input/Data/shared.json").str()};
    string base_output_path {strex(temp_dir).combine_path("output/Base/Data/shared.json").str()};
    string override_output_path {strex(temp_dir).combine_path("output/Override/Data/shared.json").str()};

    ignore_unused(fs::remove_dir_tree(temp_dir));

    REQUIRE(fs::write_file(base_input_path, string_view {"base-source"}));
    REQUIRE(fs::write_file(override_input_path, string_view {"override-source"}));
    REQUIRE(fs::write_file(base_output_path, string_view {"base-output"}));
    REQUIRE(fs::write_file(override_output_path, string_view {"override-output"}));

    auto base_time {std::filesystem::file_time_type::clock::now() - std::chrono::minutes {4}};
    auto override_time {base_time + std::chrono::minutes {1}};
    SetBakerSetupFileWriteTime(base_input_path, base_time);
    SetBakerSetupFileWriteTime(override_input_path, override_time);
    SetBakerSetupFileWriteTime(base_output_path, base_time + std::chrono::minutes {2});
    SetBakerSetupFileWriteTime(override_output_path, base_time + std::chrono::minutes {2});

    GlobalSettings settings {true};
    settings.SetupDefaultSettings();

    auto config {ConfigFile(strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = true
[ResourcePack]
Name = Base
InputDirs = base_input
IncludePatterns = **/*.json
Bakers = {}
[ResourcePack]
Name = Override
InputDirs = override_input
IncludePatterns = **/*.json
Bakers = {}
)",
        strex(temp_dir).combine_path("output").str(), RawCopyBaker::NAME, RawCopyBaker::NAME)
            .str())};

    settings.ApplyConfigFile(config, temp_dir);

    BakerDataSource data_source {&settings};
    size_t size {0};
    uint64_t write_time {0};
    auto data {data_source.OpenFile("Data/shared.json", size, write_time)};

    REQUIRE(data);
    ptr<const uint8_t> data_ptr {data};
    CHECK(data_ptr.reinterpret_as<char>().as_str(size) == "override-output");
    CHECK(write_time == fs::last_write_time(override_input_path));
    CHECK(fs::remove_dir_tree(temp_dir));
}

TEST_CASE("BakerDataSourceResolvesEmptyIndexesOfPacksWithoutRoots")
{
    // A pack with image or sprite geometry bakers but no matching sources still publishes an empty index that
    // dependent bakers and engine metadata read through the data source
    string temp_dir {MakeTempBakerSetupDir("baker_data_source_empty_indexes")};
    string input_dir {strex(temp_dir).combine_path("input").str()};
    string output_dir {strex(temp_dir).combine_path("output").str()};

    ignore_unused(fs::remove_dir_tree(temp_dir));

    REQUIRE(fs::write_file(strex(input_dir).combine_path("Data/plain.json").str(), string_view {"{}"}));

    auto source_time {std::filesystem::file_time_type::clock::now() - std::chrono::minutes {2}};
    SetBakerSetupFileWriteTime(strex(input_dir).combine_path("Data/plain.json").str(), source_time);

    GlobalSettings settings {true};
    settings.SetupDefaultSettings();

    auto config {ConfigFile(strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = true
[ResourcePack]
Name = Embedded
InputDirs = input
IncludePatterns = **/*
Bakers = {}
[ResourcePack]
Name = Geometry
InputDirs = input
IncludePatterns = **/*.json
Bakers = {}
)",
        output_dir, ImageBaker::NAME, SpriteGeometryBaker::NAME)
            .str())};

    settings.ApplyConfigFile(config, temp_dir);

    // Both the first resolution that bakes the empty index and the later one that finds it on disk must succeed
    for (int32_t pass {0}; pass < 2; pass++) {
        BakerDataSource data_source {&settings};

        for (string_view path : {"SpriteInfo/Embedded.foinfo", "SpriteGeometry/Geometry.foinfo"}) {
            size_t size {0};
            uint64_t write_time {0};

            CHECK(data_source.IsFileExists(path));
            CHECK_NOTHROW(data_source.GetFileInfo(path, size, write_time));
            CHECK(write_time != 0);

            auto data {data_source.OpenFile(path, size, write_time)};
            CHECK(data);
            CHECK(write_time != 0);
        }
    }

    CHECK(fs::remove_dir_tree(temp_dir));
}

TEST_CASE("BakerMasterRawCopy")
{
    string temp_dir {MakeTempBakerSetupDir("master_baker_raw_copy")};
    string input_dir {strex(temp_dir).combine_path("input").str()};
    string output_dir {strex(temp_dir).combine_path("output").str()};
    string source_path {strex(input_dir).combine_path("Data/keep.json").str()};
    string excluded_source_path {strex(input_dir).combine_path("Data/_scratch.json").str()};
    string output_path {strex(output_dir).combine_path("Core/Data/keep.json").str()};
    string excluded_output_path {strex(output_dir).combine_path("Core/Data/_scratch.json").str()};
    string outdated_path {strex(output_dir).combine_path("Core/Data/obsolete.json").str()};
    string build_hash_path {strex(output_dir).combine_path("Resources.build-hash").str()};
    string internal_cache_path {strex(output_dir).combine_path(BAKER_CACHE_DIR).combine_path("Test/state.txt").str()};
    string stale_effekseer_cache_path {strex(output_dir).combine_path(BAKER_CACHE_DIR).combine_path("Effekseer/Core/Particles/Removed.efk.deps").str()};
    string report_path {MakeBakerSetupReportPath(output_dir)};
    string full_report_path {MakeBakerSetupFullReportPath(output_dir)};

    ignore_unused(fs::remove_dir_tree(temp_dir));

    REQUIRE(fs::write_file(source_path, string_view {"raw-copy"}));
    REQUIRE(fs::write_file(excluded_source_path, string_view {"scratch"}));
    REQUIRE(fs::write_file(outdated_path, string_view {"obsolete"}));

    GlobalSettings settings {true};
    settings.SetupDefaultSettings();

    auto config {ConfigFile(strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = true
[ResourcePack]
Name = Core
InputDirs = input
IncludePatterns = **/*.json
ExcludePatterns = **/_*.json
Bakers = {}
)",
        output_dir, RawCopyBaker::NAME)
            .str())};

    settings.ApplyConfigFile(config, temp_dir);

    MasterBaker first_baker {&settings};
    REQUIRE(first_baker.BakeAll());
    REQUIRE(fs::read_file(output_path).has_value());
    CHECK(*fs::read_file(output_path) == "raw-copy");
    CHECK_FALSE(fs::exists(excluded_output_path));
    CHECK_FALSE(fs::exists(outdated_path));
    CHECK(fs::read_file(build_hash_path).has_value());
    REQUIRE(fs::write_file(internal_cache_path, "cache-state"));
    REQUIRE(fs::write_file(stale_effekseer_cache_path, "stale-cache"));

    REQUIRE(fs::exists(report_path));
    REQUIRE(fs::exists(full_report_path));
    auto full_report_data {fs::read_file(full_report_path)};
    REQUIRE(full_report_data.has_value());
    auto report_parent {std::filesystem::path {fs::make_path(report_path)}.parent_path()};
    auto output_path_object {std::filesystem::path {fs::make_path(output_dir)}};
    CHECK(report_parent == output_path_object);

    nlohmann::json first_report {};
    first_report = ReadBakerSetupReport(output_dir);
    CHECK(first_report.at("schemaVersion") == 1);
    CHECK(first_report.at("status") == "success");
    CHECK(first_report.at("failureMessage") == "");
    CHECK(first_report.at("bakeOutput") == output_dir);
    CHECK(first_report.at("mode").at("forceRequested") == false);
    CHECK(first_report.at("mode").at("fullRebuild") == true);
    CHECK(first_report.at("mode").at("rebuildReason") == "missing_build_hash");
    CHECK(first_report.at("totals").at("packs") == 1);
    CHECK(first_report.at("totals").at("bakers") == 1);
    CHECK(first_report.at("totals").at("bakerRuns") == 1);
    CHECK(first_report.at("totals").at("inputFiles") == 1);
    CHECK(first_report.at("totals").at("outputsScheduled") == 1);
    CHECK(first_report.at("totals").at("outputsUpToDate") == 0);
    CHECK(first_report.at("totals").at("outputsSubmitted") == 1);
    CHECK(first_report.at("totals").at("filesChanged") == 1);

    const nlohmann::json& first_raw_copy {FindBakerSetupReportEntry(first_report.at("bakers"), RawCopyBaker::NAME)};
    CHECK(first_raw_copy.at("status") == "success");
    CHECK(first_raw_copy.at("invocations") == 1);
    CHECK(first_raw_copy.at("successfulInvocations") == 1);
    CHECK(first_raw_copy.at("failedInvocations") == 0);
    CHECK(first_raw_copy.at("availableInputFiles") == 1);
    CHECK(first_raw_copy.at("outputs").at("checked").at("count") == 1);
    CHECK(first_raw_copy.at("outputs").at("scheduled").at("count") == 1);
    CHECK(first_raw_copy.at("outputs").at("upToDate").at("count") == 0);
    CHECK(first_raw_copy.at("outputs").at("submitted").at("count") == 1);
    CHECK(first_raw_copy.at("outputs").at("changed").at("count") == 1);

    const nlohmann::json& first_core {FindBakerSetupReportEntry(first_report.at("packs"), "Core")};
    CHECK(first_core.at("inputs").at("count") == 1);
    CHECK(first_core.at("outputs").at("changed").at("count") == 1);
    CHECK(FindBakerSetupReportEntry(first_core.at("bakers"), RawCopyBaker::NAME).at("status") == "success");

    string lock_path {output_dir + ".lock"};
    auto output_lock {fs::try_lock_file(lock_path)};
    REQUIRE(output_lock.owns_lock());
    auto protected_hash {fs::read_file(build_hash_path)};
    auto protected_report {fs::read_file(report_path)};
    CHECK_FALSE(first_baker.BakeAll());
    CHECK(fs::read_file(build_hash_path) == protected_hash);
    CHECK(fs::read_file(report_path) == protected_report);
    CHECK(fs::read_file(full_report_path) == full_report_data);
    CHECK(fs::read_file(output_path) == optional<string> {"raw-copy"});
    BakerTests::OverrideSetting(settings.Baking.ForceBaking, true);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, output_dir + "/./");
    MasterBaker contending_baker {&settings};
    CHECK_FALSE(contending_baker.BakeAll());
    CHECK(fs::read_file(build_hash_path) == protected_hash);
    CHECK(fs::read_file(report_path) == protected_report);
    CHECK(fs::read_file(output_path) == optional<string> {"raw-copy"});
    BakerTests::OverrideSetting(settings.Baking.ForceBaking, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, output_dir);
    output_lock.reset();

    MasterBaker incremental_baker {&settings};
    REQUIRE(incremental_baker.BakeAll());
    CHECK(fs::read_file(full_report_path) == full_report_data);

    nlohmann::json incremental_report {};
    incremental_report = ReadBakerSetupReport(output_dir);
    CHECK(incremental_report.at("status") == "success");
    CHECK(incremental_report.at("mode").at("fullRebuild") == false);
    CHECK(incremental_report.at("mode").at("rebuildReason") == "incremental");
    CHECK(incremental_report.at("totals").at("outputsScheduled") == 0);
    CHECK(incremental_report.at("totals").at("outputsUpToDate") == 1);
    CHECK(incremental_report.at("totals").at("outputsSubmitted") == 0);
    CHECK(incremental_report.at("totals").at("filesChanged") == 0);

    const nlohmann::json& incremental_raw_copy {FindBakerSetupReportEntry(incremental_report.at("bakers"), RawCopyBaker::NAME)};
    CHECK(incremental_raw_copy.at("outputs").at("checked").at("count") == 1);
    CHECK(incremental_raw_copy.at("outputs").at("scheduled").at("count") == 0);
    CHECK(incremental_raw_copy.at("outputs").at("upToDate").at("count") == 1);
    CHECK(incremental_raw_copy.at("outputs").at("cacheHitPercent").get<float64_t>() == 100.0);
    CHECK(incremental_raw_copy.at("outputs").at("submitCalls") == 0);

    auto future_source_time {std::filesystem::file_time_type::clock::now() + std::chrono::minutes {1}};
    SetBakerSetupFileWriteTime(source_path, future_source_time);
    REQUIRE(fs::last_write_time(source_path) > fs::last_write_time(output_path));
    uint64_t output_write_time_before_rebake {fs::last_write_time(output_path)};

    MasterBaker stale_source_baker {&settings};
    REQUIRE(stale_source_baker.BakeAll());
    REQUIRE(fs::read_file(output_path).has_value());
    CHECK(*fs::read_file(output_path) == "raw-copy");
    CHECK(fs::last_write_time(output_path) >= output_write_time_before_rebake);
    CHECK(fs::read_file(build_hash_path).has_value());
    REQUIRE(fs::read_file(internal_cache_path).has_value());
    CHECK(*fs::read_file(internal_cache_path) == "cache-state");
    CHECK_FALSE(fs::exists(stale_effekseer_cache_path));

    CHECK(fs::remove_dir_tree(temp_dir));
}

TEST_CASE("BakerMasterRenamesStaleCasedOutputAfterCaseOnlyInputRename")
{
    string temp_dir {MakeTempBakerSetupDir("master_baker_case_rename")};
    string input_dir {strex(temp_dir).combine_path("input").str()};
    string output_dir {strex(temp_dir).combine_path("output").str()};
    string lower_source_path {strex(input_dir).combine_path("Data/keep.json").str()};
    string upper_source_path {strex(input_dir).combine_path("Data/Keep.json").str()};
    string output_data_dir {strex(output_dir).combine_path("Core/Data").str()};
    string upper_output_path {strex(output_data_dir).combine_path("Keep.json").str()};

    ignore_unused(fs::remove_dir_tree(temp_dir));

    REQUIRE(fs::write_file(lower_source_path, string_view {"before-rename"}));

    GlobalSettings settings {true};
    settings.SetupDefaultSettings();

    auto config {ConfigFile(strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = true
[ResourcePack]
Name = Core
InputDirs = input
IncludePatterns = **/*.json
Bakers = {}
)",
        output_dir, RawCopyBaker::NAME)
            .str())};

    settings.ApplyConfigFile(config, temp_dir);

    {
        MasterBaker first_baker {&settings};
        REQUIRE(first_baker.BakeAll());
    }

    // A case-only rename, the kind a content-naming pass makes: the baked entry keeps its pre-rename name unless
    // the baker reconciles it, and incremental baking never revisits a file it considers up to date
    REQUIRE(fs::remove_file(lower_source_path));
    REQUIRE(fs::write_file(upper_source_path, string_view {"after-rename"}));

    {
        MasterBaker second_baker {&settings};
        REQUIRE(second_baker.BakeAll());
    }

    bool exact_upper_name_found {false};
    bool exact_lower_name_found {false};

    std::error_code ec {};

    for (const auto& entry : std::filesystem::directory_iterator {std::filesystem::path {fs::make_path(output_data_dir)}, ec}) {
        string entry_name {fs::path_to_string(entry.path().filename())};

        if (entry_name == "Keep.json") {
            exact_upper_name_found = true;
        }
        if (entry_name == "keep.json") {
            exact_lower_name_found = true;
        }
    }

    CHECK_FALSE(ec);
    CHECK(exact_upper_name_found);
    CHECK_FALSE(exact_lower_name_found);
    REQUIRE(fs::read_file(upper_output_path).has_value());
    CHECK(*fs::read_file(upper_output_path) == "after-rename");

    CHECK(fs::remove_dir_tree(temp_dir));
}

TEST_CASE("BakerMasterRenamesStaleCasedOutputDirAfterCaseOnlyInputDirRename")
{
    string temp_dir {MakeTempBakerSetupDir("master_baker_case_dir_rename")};
    string input_dir {strex(temp_dir).combine_path("input").str()};
    string output_dir {strex(temp_dir).combine_path("output").str()};
    string lower_source_path {strex(input_dir).combine_path("data/keep.json").str()};
    string upper_source_path {strex(input_dir).combine_path("Data/keep.json").str()};
    string output_pack_dir {strex(output_dir).combine_path("Core").str()};
    string upper_output_path {strex(output_pack_dir).combine_path("Data/keep.json").str()};

    ignore_unused(fs::remove_dir_tree(temp_dir));

    REQUIRE(fs::write_file(lower_source_path, string_view {"before-rename"}));

    GlobalSettings settings {true};
    settings.SetupDefaultSettings();

    auto config {ConfigFile(strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = true
[ResourcePack]
Name = Core
InputDirs = input
IncludePatterns = **/*.json
Bakers = {}
)",
        output_dir, RawCopyBaker::NAME)
            .str())};

    settings.ApplyConfigFile(config, temp_dir);

    {
        MasterBaker first_baker {&settings};
        REQUIRE(first_baker.BakeAll());
    }

    // Rename the authored *directory* by letter case only. Creating the new output directory reuses the existing
    // one and keeps its name, so every path underneath would silently keep the pre-rename spelling
    REQUIRE(fs::remove_dir_tree(strex(input_dir).combine_path("data").str()));
    REQUIRE(fs::write_file(upper_source_path, string_view {"after-rename"}));

    {
        MasterBaker second_baker {&settings};
        REQUIRE(second_baker.BakeAll());
    }

    bool exact_upper_dir_found {false};
    bool exact_lower_dir_found {false};

    std::error_code ec {};

    for (const auto& entry : std::filesystem::directory_iterator {std::filesystem::path {fs::make_path(output_pack_dir)}, ec}) {
        string entry_name {fs::path_to_string(entry.path().filename())};

        if (entry_name == "Data") {
            exact_upper_dir_found = true;
        }
        if (entry_name == "data") {
            exact_lower_dir_found = true;
        }
    }

    CHECK_FALSE(ec);
    CHECK(exact_upper_dir_found);
    CHECK_FALSE(exact_lower_dir_found);
    REQUIRE(fs::read_file(upper_output_path).has_value());
    CHECK(*fs::read_file(upper_output_path) == "after-rename");

    CHECK(fs::remove_dir_tree(temp_dir));
}

TEST_CASE("BakerResourcePacksCanSplitSharedInputDirectoryByGlob")
{
    string temp_dir {MakeTempBakerSetupDir("resource_pack_glob_split")};
    string input_dir {strex(temp_dir).combine_path("input").str()};
    string output_dir {strex(temp_dir).combine_path("output").str()};

    ignore_unused(fs::remove_dir_tree(temp_dir));

    REQUIRE(fs::write_file(strex(input_dir).combine_path("Data/json-keep.json").str(), string_view {"json"}));
    REQUIRE(fs::write_file(strex(input_dir).combine_path("Data/text-keep.json").str(), string_view {"text"}));
    REQUIRE(fs::write_file(strex(input_dir).combine_path("Data/private/secret.json").str(), string_view {"secret"}));

    GlobalSettings settings {true};
    settings.SetupDefaultSettings();

    auto config {ConfigFile(strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = true
[ResourcePack]
Name = Json
InputDirs = input
IncludePatterns = **/json-*.json
ExcludePatterns = **/private/**
Bakers = {}
[ResourcePack]
Name = Text
InputDirs = input
IncludePatterns = **/text-*.json
Bakers = {}
)",
        output_dir, RawCopyBaker::NAME, RawCopyBaker::NAME)
            .str())};

    settings.ApplyConfigFile(config, temp_dir);

    MasterBaker baker {&settings};
    REQUIRE(baker.BakeAll());
    CHECK(fs::read_file(strex(output_dir).combine_path("Json/Data/json-keep.json").str()).has_value());
    CHECK_FALSE(fs::exists(strex(output_dir).combine_path("Json/Data/text-keep.json").str()));
    CHECK_FALSE(fs::exists(strex(output_dir).combine_path("Json/Data/private/secret.json").str()));
    CHECK(fs::read_file(strex(output_dir).combine_path("Text/Data/text-keep.json").str()).has_value());
    CHECK_FALSE(fs::exists(strex(output_dir).combine_path("Text/Data/json-keep.json").str()));

    CHECK(fs::remove_dir_tree(temp_dir));
}

TEST_CASE("BakerMasterReportsProgressAndCancels")
{
    string temp_dir {MakeTempBakerSetupDir("progress_cancel")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(temp_dir); })};
    string output_dir {strex(temp_dir).combine_path("output").str()};
    REQUIRE(fs::write_file(strex(temp_dir).combine_path("input/Data/a.json").str(), string_view {"a"}));

    GlobalSettings settings {true};
    settings.SetupDefaultSettings();
    auto config {ConfigFile(strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = false
[ResourcePack]
Name = First
InputDirs = input
Bakers = {}
[ResourcePack]
Name = Second
InputDirs = input
Bakers = {}
)",
        output_dir, RawCopyBaker::NAME, RawCopyBaker::NAME)
            .str())};
    settings.ApplyConfigFile(config, temp_dir);

    SECTION("StagesArriveInOrder")
    {
        MasterBaker baker {&settings};
        vector<MasterBakerProgress> stages {};
        baker.SetProgressCallback([&stages](const MasterBakerProgress& progress) { stages.emplace_back(progress); }, [] {});
        REQUIRE(baker.BakeAll());
        CHECK(baker.GetFailureMessage().empty());

        REQUIRE(stages.size() >= 4);
        CHECK(stages.front().Stage == "prepare");
        CHECK(stages.front().PacksTotal == 2);
        CHECK(stages[stages.size() - 2].Stage == "validate");
        CHECK(stages.back().Stage == "finalize");
        CHECK(stages.back().PacksDone == 2);
        CHECK(std::ranges::any_of(stages, [](const MasterBakerProgress& progress) { return progress.Stage == "bake"; }));
    }

    SECTION("CancelStopsAtTheNextBoundary")
    {
        MasterBaker baker {&settings};
        baker.SetProgressCallback(
            [&baker](const MasterBakerProgress& progress) {
                if (progress.Stage == "bake") {
                    baker.RequestCancel();
                }
            },
            {});
        CHECK_FALSE(baker.BakeAll());
        CHECK(baker.GetFailureMessage().find("Baking cancelled on request") != string::npos);
        CHECK_FALSE(fs::exists(strex(output_dir).combine_path("Resources.build-hash").str()));
    }
}

#if FO_ANGELSCRIPT_SCRIPTING
TEST_CASE("BakerMasterAngelScriptMultiplePacks")
{
    string temp_dir {MakeTempBakerSetupDir("as_debug_packs")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(temp_dir); })};
    string output_dir {strex(temp_dir).combine_path("output").str()};
    REQUIRE(fs::write_file(strex(temp_dir).combine_path("scripts/Shared.fos").str(), "namespace SharedDiagnostics { int Value() { return 42; } }\n"));

    GlobalSettings settings {true};
    settings.SetupDefaultSettings();
    auto config {ConfigFile(strex(R"(Baking.BakeOutput = {}
Baking.ForceBaking = true
Baking.SingleThreadBaking = false
[ResourcePack]
Name = Metadata
InputDirs = scripts
Bakers = Metadata
[ResourcePack]
Name = ScriptsA
InputDirs = scripts
Bakers = AngelScript
[ResourcePack]
Name = ScriptsB
InputDirs = scripts
Bakers = AngelScript
)",
        output_dir)
            .str())};
    settings.ApplyConfigFile(config, temp_dir);
    MasterBaker baker {&settings};
#if defined(AS_DEBUG)
    auto diagnostics_lock {fs::try_lock_file("AS_DEBUG.lock")};
    REQUIRE(diagnostics_lock.owns_lock());
    CHECK_FALSE(baker.BakeAll());
    CHECK_FALSE(fs::exists(output_dir));
    diagnostics_lock.reset();
#endif
    REQUIRE(baker.BakeAll());

    for (string_view pack : {"ScriptsA", "ScriptsB"}) {
        for (string_view side : {"server", "client", "mapper"}) {
            string path {strex(output_dir).combine_path(pack).combine_path(strex("{}.fos-bin-{}", pack, side)).str()};
            REQUIRE(fs::file_size(path).has_value());
            CHECK(*fs::file_size(path) > 0);
        }
    }

    CHECK(fs::try_lock_file(output_dir + ".lock").owns_lock());
#if defined(AS_DEBUG)
    CHECK(fs::try_lock_file("AS_DEBUG.lock").owns_lock());
#endif
}
#endif

TEST_CASE("BakerMasterImageReport")
{
    string temp_dir {MakeTempBakerSetupDir("master_baker_image_report")};
    string input_dir {strex(temp_dir).combine_path("input").str()};
    string output_dir {strex(temp_dir).combine_path("output").str()};
    string source_path {strex(input_dir).combine_path("gfx/report.tga").str()};
    string output_path {strex(output_dir).combine_path("Art/gfx/report.tga").str()};

    ignore_unused(fs::remove_dir_tree(temp_dir));

    vector<uint8_t> source_data {MakeBakerSetupSpriteMeshTga()};
    REQUIRE(fs::write_file(source_path, {source_data.data(), source_data.size()}));

    GlobalSettings settings {true};
    settings.SetupDefaultSettings();

    auto config {ConfigFile(strex(R"(Baking.BakeOutput = {}
Baking.ForceBaking = True
Baking.SingleThreadBaking = True
SpriteMesh.Enabled = True
SpriteMesh.AlphaThreshold = 0
SpriteMesh.MaxTriangles = 8
SpriteMesh.AreaSavingsWeight = 100.0
[ResourcePack]
Name = Art
InputDirs = input
Bakers = {}
)",
        output_dir, ImageBaker::NAME)
            .str())};

    settings.ApplyConfigFile(config, temp_dir);

    MasterBaker baker {&settings};
    REQUIRE(baker.BakeAll());
    REQUIRE(fs::exists(output_path));
    REQUIRE(fs::exists(strex(output_dir).combine_path("Art/SpriteInfo/Art.foinfo").str()));

    nlohmann::json report {};
    report = ReadBakerSetupReport(output_dir);
    CHECK(report.at("schemaVersion") == 1);
    CHECK(report.at("status") == "success");
    CHECK(report.at("totals").at("inputFiles") == 1);
    CHECK(report.at("totals").at("filesChanged") == 2);

    const nlohmann::json& image {FindBakerSetupReportEntry(report.at("bakers"), ImageBaker::NAME)};
    REQUIRE(image.at("details").contains("spriteMesh"));
    const nlohmann::json& sprite_mesh {image.at("details").at("spriteMesh")};
    CHECK(sprite_mesh.at("settings").at("enabled") == true);
    CHECK(sprite_mesh.at("settings").at("alphaThreshold") == 0);
    CHECK(sprite_mesh.at("settings").at("maxTriangles") == 8);
    CHECK(sprite_mesh.at("settings").at("baseDilation").is_number_integer());

    const nlohmann::json& frames {sprite_mesh.at("frames")};
    uint64_t unique_frames {frames.at("unique").get<uint64_t>()};
    uint64_t mesh_frames {frames.at("mesh").at("count").get<uint64_t>()};
    uint64_t quad_frames {frames.at("quad").at("count").get<uint64_t>()};
    uint64_t empty_frames {frames.at("empty").at("count").get<uint64_t>()};
    CHECK(unique_frames == 1);
    CHECK(mesh_frames + quad_frames + empty_frames == unique_frames);

    float64_t form_percent {frames.at("mesh").at("percent").get<float64_t>() + frames.at("quad").at("percent").get<float64_t>() + frames.at("empty").at("percent").get<float64_t>()};
    CHECK(std::abs(form_percent - 100.0) < 0.000001);

    const nlohmann::json& triangle_histogram {sprite_mesh.at("triangleHistogram")};
    const nlohmann::json& source_component_histogram {sprite_mesh.at("sourceComponentHistogram")};
    const nlohmann::json& dilated_component_histogram {sprite_mesh.at("dilatedComponentHistogram")};
    CHECK(triangle_histogram.is_array());
    CHECK(source_component_histogram.is_array());
    CHECK(dilated_component_histogram.is_array());
    CHECK(SumBakerSetupReportCounts(triangle_histogram) == mesh_frames);
    CHECK(SumBakerSetupReportCounts(source_component_histogram) == unique_frames);
    CHECK(SumBakerSetupReportCounts(dilated_component_histogram) <= unique_frames);

    const nlohmann::json& selection_score {sprite_mesh.at("selectionScore")};
    CHECK((selection_score.at("minimum").is_number() || selection_score.at("minimum").is_null()));
    CHECK((selection_score.at("maximum").is_number() || selection_score.at("maximum").is_null()));
    CHECK(sprite_mesh.at("largestRejectedCandidateSavings").is_array());

    uint64_t mesh_triangles {0};

    for (const nlohmann::json& entry : triangle_histogram) {
        mesh_triangles += entry.at("triangles").get<uint64_t>() * entry.at("count").get<uint64_t>();
    }

    const nlohmann::json& geometry {sprite_mesh.at("geometry")};
    uint64_t mesh_vertices {geometry.at("meshVertices").get<uint64_t>()};
    CHECK(geometry.at("meshTriangles") == mesh_triangles);
    CHECK(geometry.at("submittedTriangles") == mesh_triangles + quad_frames * 2);
    CHECK(geometry.at("submittedVertices") == mesh_vertices + quad_frames * 4);

    const nlohmann::json& area {sprite_mesh.at("area")};
    uint64_t baseline_double_area {area.at("baselineQuadDoubleArea").get<uint64_t>()};
    uint64_t submitted_double_area {area.at("submittedGeometryDoubleArea").get<uint64_t>()};
    uint64_t visible_double_area {area.at("visibleDoubleArea").get<uint64_t>()};
    CHECK(baseline_double_area == 16 * 16 * 2);
    CHECK(visible_double_area == 2 * 4 * 4 * 2);
    CHECK(submitted_double_area >= visible_double_area);
    CHECK(submitted_double_area <= baseline_double_area);
    CHECK(area.at("savedDoubleArea") == numeric_cast<int64_t>(baseline_double_area - submitted_double_area));

    uint64_t source_texture_pixels {baseline_double_area / 2};
    const nlohmann::json& padding {sprite_mesh.at("padding")};
    uint64_t serialized_texture_pixels {padding.at("serializedTexturePixels").get<uint64_t>()};
    uint64_t expected_added_texture_pixels {serialized_texture_pixels > source_texture_pixels ? serialized_texture_pixels - source_texture_pixels : 0};
    uint64_t expected_cropped_texture_pixels {source_texture_pixels > serialized_texture_pixels ? source_texture_pixels - serialized_texture_pixels : 0};
    CHECK(padding.at("addedTexturePixels") == expected_added_texture_pixels);
    CHECK(padding.at("framesExpanded") == (expected_added_texture_pixels != 0 ? 1 : 0));

    const nlohmann::json& cropping {sprite_mesh.at("cropping")};
    CHECK(cropping.at("savedTexturePixels") == expected_cropped_texture_pixels);
    CHECK(cropping.at("savedTextureBytesRgba") == expected_cropped_texture_pixels * 4);
    CHECK(cropping.at("framesCropped") == (expected_cropped_texture_pixels != 0 ? 1 : 0));
    CHECK(sprite_mesh.at("largestCroppingSavings").is_array());

    const nlohmann::json& diagnostic_rows {mesh_frames != 0 ? sprite_mesh.at("mostComplexMeshes") : sprite_mesh.at("largestMissedSavings")};
    REQUIRE(diagnostic_rows.size() == 1);
    const nlohmann::json& diagnostic_row {diagnostic_rows.front()};
    CHECK((diagnostic_row.at("dilatedComponents").is_number_integer() || diagnostic_row.at("dilatedComponents").is_null()));
    CHECK((diagnostic_row.at("selectionScore").is_number() || diagnostic_row.at("selectionScore").is_null()));
    CHECK(diagnostic_row.at("croppingSavedPixels").is_number_unsigned());

    const nlohmann::json& art_pack {FindBakerSetupReportEntry(report.at("packs"), "Art")};
    const nlohmann::json& pack_image {FindBakerSetupReportEntry(art_pack.at("bakers"), ImageBaker::NAME)};
    CHECK(pack_image.at("details").at("spriteMesh").at("frames").at("unique") == unique_frames);

    BakerTests::OverrideSetting(settings.Baking.ForceBaking, false);
    MasterBaker incremental_baker {&settings};
    REQUIRE(incremental_baker.BakeAll());
    REQUIRE(fs::exists(strex(output_dir).combine_path("Art/SpriteInfo/Art.foinfo").str()));

    nlohmann::json incremental_report {};
    incremental_report = ReadBakerSetupReport(output_dir);
    CHECK(incremental_report.at("status") == "success");
    CHECK(incremental_report.at("totals").at("filesChanged") == 0);

    CHECK(fs::remove_dir_tree(temp_dir));
}

TEST_CASE("BakerMasterRawCopyEdges")
{
    SECTION("Force baking deletes previous output")
    {
        string temp_dir {MakeTempBakerSetupDir("master_baker_force_raw_copy")};
        string input_dir {strex(temp_dir).combine_path("input").str()};
        string output_dir {strex(temp_dir).combine_path("output").str()};
        string source_path {strex(input_dir).combine_path("Data/force.json").str()};
        string output_path {strex(output_dir).combine_path("Core/Data/force.json").str()};
        string outdated_path {strex(output_dir).combine_path("Core/Data/outdated.json").str()};
        string build_hash_path {strex(output_dir).combine_path("Resources.build-hash").str()};

        ignore_unused(fs::remove_dir_tree(temp_dir));

        REQUIRE(fs::write_file(source_path, string_view {"force-source"}));
        REQUIRE(fs::write_file(outdated_path, string_view {"outdated"}));

        GlobalSettings settings {true};
        settings.SetupDefaultSettings();

        auto config {ConfigFile(strex(R"(Baking.BakeOutput = {}
Baking.ForceBaking = true
Baking.SingleThreadBaking = true
[ResourcePack]
Name = Core
InputDirs = input
IncludePatterns = **
Bakers = {}
)",
            output_dir, RawCopyBaker::NAME)
                .str())};

        settings.ApplyConfigFile(config, temp_dir);

        MasterBaker baker {&settings};
        REQUIRE(baker.BakeAll());
        REQUIRE(fs::read_file(output_path).has_value());
        CHECK(*fs::read_file(output_path) == "force-source");
        CHECK_FALSE(fs::exists(outdated_path));
        CHECK(fs::read_file(build_hash_path).has_value());

        auto output_lock {fs::try_lock_file(output_dir + ".lock")};
        REQUIRE(output_lock.owns_lock());
        CHECK_FALSE(baker.BakeAll());
        output_lock.reset();
        REQUIRE(baker.BakeAll());
        CHECK(fs::try_lock_file(output_dir + ".lock").owns_lock());

        CHECK(fs::remove_dir_tree(temp_dir));
    }

    SECTION("Build hash mismatch forces output rebuild")
    {
        string temp_dir {MakeTempBakerSetupDir("master_baker_hash_raw_copy")};
        string input_dir {strex(temp_dir).combine_path("input").str()};
        string output_dir {strex(temp_dir).combine_path("output").str()};
        string source_path {strex(input_dir).combine_path("Data/hash.json").str()};
        string output_path {strex(output_dir).combine_path("Core/Data/hash.json").str()};
        string outdated_path {strex(output_dir).combine_path("Core/Data/outdated.json").str()};
        string build_hash_path {strex(output_dir).combine_path("Resources.build-hash").str()};

        ignore_unused(fs::remove_dir_tree(temp_dir));

        REQUIRE(fs::write_file(source_path, string_view {"hash-source"}));
        REQUIRE(fs::write_file(outdated_path, string_view {"outdated"}));
        REQUIRE(fs::write_file(build_hash_path, string_view {"old-build"}));

        GlobalSettings settings {true};
        settings.SetupDefaultSettings();

        auto config {ConfigFile(strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = true
[ResourcePack]
Name = Core
InputDirs = input
IncludePatterns = **
Bakers = {}
)",
            output_dir, RawCopyBaker::NAME)
                .str())};

        settings.ApplyConfigFile(config, temp_dir);

        MasterBaker baker {&settings};
        REQUIRE(baker.BakeAll());
        REQUIRE(fs::read_file(output_path).has_value());
        CHECK(*fs::read_file(output_path) == "hash-source");
        CHECK_FALSE(fs::exists(outdated_path));
        REQUIRE(fs::read_file(build_hash_path).has_value());
        CHECK(*fs::read_file(build_hash_path) != "old-build");

        CHECK(fs::remove_dir_tree(temp_dir));
    }

    SECTION("Missing input directory reports bake failure")
    {
        string temp_dir {MakeTempBakerSetupDir("master_baker_missing_input")};
        string output_dir {strex(temp_dir).combine_path("output").str()};
        string build_hash_path {strex(output_dir).combine_path("Resources.build-hash").str()};

        ignore_unused(fs::remove_dir_tree(temp_dir));

        GlobalSettings settings {true};
        settings.SetupDefaultSettings();

        auto config {ConfigFile(strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = true
[ResourcePack]
Name = Core
InputDirs = missing
IncludePatterns = **
Bakers = {}
)",
            output_dir, RawCopyBaker::NAME)
                .str())};

        settings.ApplyConfigFile(config, temp_dir);

        MasterBaker baker {&settings};
        CHECK_FALSE(baker.BakeAll());
        CHECK_FALSE(fs::read_file(build_hash_path).has_value());
        CHECK(fs::try_lock_file(output_dir + ".lock").owns_lock());

        string report_path {MakeBakerSetupReportPath(output_dir)};
        REQUIRE(fs::exists(report_path));
        CHECK(std::filesystem::path {fs::make_path(report_path)}.parent_path() == std::filesystem::path {fs::make_path(output_dir)});

        nlohmann::json report {};
        report = ReadBakerSetupReport(output_dir);
        CHECK(report.at("schemaVersion") == 1);
        CHECK(report.at("status") == "failed");
        CHECK_FALSE(report.at("failureMessage").get<std::string>().empty());
        CHECK(report.at("totals").at("filesChanged") == 0);
        CHECK(report.at("bakers").is_array());
        CHECK(report.at("packs").is_array());

        CHECK(fs::remove_dir_tree(temp_dir));
    }
}

TEST_CASE("BakerMasterRawCopyPackInputs")
{
    SECTION("InputFiles zip pack follows provider selection")
    {
        string temp_dir {MakeTempBakerSetupDir("master_baker_input_file_pack")};
        string output_dir {strex(temp_dir).combine_path("output").str()};
        string pack_path {strex(temp_dir).combine_path("PackedInput.zip").str()};
        string output_path {strex(output_dir).combine_path("Core/Data/from_pack.json").str()};
        string build_hash_path {strex(output_dir).combine_path("Resources.build-hash").str()};

        ignore_unused(fs::remove_dir_tree(temp_dir));

        REQUIRE(fs::write_file(pack_path, MakeBakerSetupStoredZip("Data/from_pack.json", "packed-source")));

        GlobalSettings settings {true};
        settings.SetupDefaultSettings();

        auto config {ConfigFile(strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = false
[ResourcePack]
Name = Core
InputFiles = PackedInput.zip
Bakers = {}
)",
            output_dir, RawCopyBaker::NAME)
                .str())};

        settings.ApplyConfigFile(config, temp_dir);

        MasterBaker baker {&settings};
#if FO_DATA_SOURCE_ZIP
        REQUIRE(baker.BakeAll());
        REQUIRE(fs::read_file(output_path).has_value());
        CHECK(*fs::read_file(output_path) == "packed-source");
        CHECK(fs::read_file(build_hash_path).has_value());
#else
        CHECK_FALSE(baker.BakeAll());
        CHECK_FALSE(fs::read_file(output_path).has_value());
        CHECK_FALSE(fs::read_file(build_hash_path).has_value());
        auto report {fs::read_file(strex(output_dir).combine_path("Baking.report.json").str())};
        REQUIRE(report);
        CHECK(report->find("FO_DATA_SOURCE_ZIP") != string::npos);
#endif

        CHECK(fs::remove_dir_tree(temp_dir));
    }

    SECTION("InputFiles read failure reports bake failure")
    {
        string temp_dir {MakeTempBakerSetupDir("master_baker_input_file_pack_error")};
        string output_dir {strex(temp_dir).combine_path("output").str()};
        string pack_path {strex(temp_dir).combine_path("BrokenInput.zip").str()};
        string output_path {strex(output_dir).combine_path("Core/Data/broken.json").str()};
        string build_hash_path {strex(output_dir).combine_path("Resources.build-hash").str()};

        ignore_unused(fs::remove_dir_tree(temp_dir));

        REQUIRE(fs::write_file(pack_path, MakeBakerSetupStoredZip("Data/broken.json", "tiny", 32)));

        GlobalSettings settings {true};
        settings.SetupDefaultSettings();

        auto config {ConfigFile(strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = true
[ResourcePack]
Name = Core
InputFiles = BrokenInput.zip
Bakers = {}
)",
            output_dir, RawCopyBaker::NAME)
                .str())};

        settings.ApplyConfigFile(config, temp_dir);

        MasterBaker baker {&settings};
        CHECK_FALSE(baker.BakeAll());
        CHECK_FALSE(fs::read_file(output_path).has_value());
        CHECK_FALSE(fs::read_file(build_hash_path).has_value());

        CHECK(fs::remove_dir_tree(temp_dir));
    }
}

TEST_CASE("BakerConfigChangesInvalidateOutputsWithoutChangingRevision")
{
    string temp_dir {MakeTempBakerSetupDir("baking-configuration")};
    string input_dir {strex(temp_dir).combine_path("input").str()};
    string output_dir {strex(temp_dir).combine_path("output").str()};
    ignore_unused(fs::remove_dir_tree(temp_dir));
    REQUIRE(fs::write_file(strex(input_dir).combine_path("Data/source.json").str(), string_view {"source"}));

    GlobalSettings settings {true};
    settings.SetupDefaultSettings();
    ConfigFile config {strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = true
[ResourcePack]
Name = Core
InputDirs = input
IncludePatterns = **
Bakers = {}
)",
        output_dir, RawCopyBaker::NAME)
            .str()};
    settings.ApplyConfigFile(config, temp_dir);

    MasterBaker initial {&settings};
    REQUIRE(initial.BakeAll());
    string build_path {strex(output_dir).combine_path("Resources.build-hash").str()};
    string baking_config_path {strex(output_dir).combine_path("Resources.baking-config-hash").str()};
    REQUIRE(fs::read_file(build_path));
    CHECK(*fs::read_file(build_path) == FO_BUILD_HASH);
    REQUIRE(fs::read_file(baking_config_path));
    CHECK(*fs::read_file(baking_config_path) == FO_BAKING_CONFIG_HASH);

    string stale_path {strex(output_dir).combine_path("Stale/source.frm").str()};
    REQUIRE(fs::write_file(stale_path, string_view {"old decoder output"}));
    SECTION("Changed configuration fingerprint")
    {
        REQUIRE(fs::write_file(baking_config_path, string_view {"previous-configuration"}));
    }
    SECTION("Missing configuration fingerprint")
    {
        REQUIRE(fs::remove_file(baking_config_path));
    }
    MasterBaker changed {&settings};
    REQUIRE(changed.BakeAll());
    CHECK_FALSE(fs::exists(stale_path));
    CHECK(*fs::read_file(build_path) == FO_BUILD_HASH);
    CHECK(*fs::read_file(baking_config_path) == FO_BAKING_CONFIG_HASH);
    CHECK(fs::read_file(strex(output_dir).combine_path("Core/Data/source.json").str()));
    nlohmann::json changed_report {};
    changed_report = ReadBakerSetupReport(output_dir);
    CHECK(changed_report.at("bakingConfigHash") == FO_BAKING_CONFIG_HASH);
    CHECK(changed_report.at("mode").at("fullRebuild") == true);
    CHECK(changed_report.at("mode").at("rebuildReason") == "baking_config_changed");

    MasterBaker unchanged {&settings};
    REQUIRE(unchanged.BakeAll());
    nlohmann::json unchanged_report {};
    unchanged_report = ReadBakerSetupReport(output_dir);
    CHECK(unchanged_report.at("mode").at("fullRebuild") == false);
    CHECK(unchanged_report.at("mode").at("rebuildReason") == "incremental");
    CHECK(fs::remove_dir_tree(temp_dir));
}

TEST_CASE("BakerMasterEffectiveConversionSettings")
{
    string temp_dir {MakeTempBakerSetupDir("conversion_settings")};
    string output_dir {strex(temp_dir).combine_path("output").str()};
    string english {strex(output_dir).combine_path("Core/Core.Game.engl.fotxt-bin").str()};
    string russian {strex(output_dir).combine_path("Core/Core.Game.russ.fotxt-bin").str()};
    string variant {strex(output_dir).combine_path("Core/Core.Game.variant.fotxt-bin").str()};
    scope_exit cleanup {[&]() noexcept { (void)fs::remove_dir_tree(temp_dir); }};

    REQUIRE(fs::write_file(strex(temp_dir).combine_path("input/Game.engl.fotxt"), "Greeting = \"Hello\"\n"));
    REQUIRE(fs::write_file(strex(temp_dir).combine_path("input/Game.russ.fotxt"), "Greeting = \"Privet\"\n"));

    GlobalSettings settings {true};
    settings.SetupDefaultSettings();
    ConfigFile config {strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = True
Baking.BakeLanguages = engl russ variant:russ
Baking.ClientTextCollections = Game
[ResourcePack]
Name = Core
InputDirs = input
Bakers = Text
)",
        output_dir)
            .str()};
    settings.ApplyConfigFile(config, temp_dir);

    auto bake {[&]() -> nlohmann::json {
        MasterBaker baker {&settings};
        REQUIRE(baker.BakeAll());
        return ReadBakerSetupReport(output_dir);
    }};

    REQUIRE(bake().at("mode").at("fullRebuild") == true);
    REQUIRE(fs::exists(variant));
    REQUIRE(fs::read_file(english) != fs::read_file(russian));
    CHECK(fs::read_file(variant) == fs::read_file(russian));

    SECTION("Fallback changed without source changes")
    {
        BakerTests::OverrideSetting(settings.Baking.BakeLanguages, vector<string> {"engl", "russ", "variant:engl"});
        CHECK(bake().at("mode").at("rebuildReason") == "content_selection_changed");
        CHECK(fs::read_file(variant) == fs::read_file(english));
    }
    SECTION("Missing selection invalidates the cache")
    {
        REQUIRE(fs::remove_file(strex(output_dir).combine_path("Resources.content-selection")));
        CHECK(bake().at("mode").at("rebuildReason") == "content_selection_changed");
    }
    SECTION("Packaging and scheduling are independent of conversion")
    {
        BakerTests::OverrideSetting(settings.Baking.SingleThreadBaking, false);
        BakerTests::OverrideSetting(settings.Baking.ResourcePackCompressLevel, 0);
    }

    CHECK(bake().at("totals").at("outputsScheduled") == 0);
}

TEST_CASE("BakerMasterRechecksAggregateInputs")
{
    string temp_dir {MakeTempBakerSetupDir("aggregate_inputs")};
    string output_dir {strex(temp_dir).combine_path("output").str()};
    string extra_source {strex(temp_dir).combine_path("input/Game.russ.fotxt").str()};
    string english {strex(output_dir).combine_path("Core/Core.Game.engl.fotxt-bin").str()};
    string russian {strex(output_dir).combine_path("Core/Core.Game.russ.fotxt-bin").str()};
    string usage_path {strex(output_dir).combine_path("Resources.usage.json").str()};
    scope_exit cleanup {[&]() noexcept { (void)fs::remove_dir_tree(temp_dir); }};

    REQUIRE(fs::write_file(strex(temp_dir).combine_path("input/Game.engl.fotxt"), "Greeting = \"Hello\"\n"));
    REQUIRE(fs::write_file(strex(temp_dir).combine_path("other/Data.json"), "{}"));
    REQUIRE(fs::write_file(strex(temp_dir).combine_path("other/dev/First.fopro"), "[ProtoItem]\n$Name = First\n"));
    REQUIRE(fs::write_file(strex(temp_dir).combine_path("other/dev/Second.fopro"), "[ProtoItem]\n$Name = Second\n"));

    GlobalSettings settings {true};
    settings.SetupDefaultSettings();
    ConfigFile config {strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = True
Baking.BakeLanguages = engl russ
Baking.ClientTextCollections = Game
Baking.ExcludeContent = other/dev/**
[ResourcePack]
Name = Core
InputDirs = input
Bakers = Text
[ResourcePack]
Name = Other
InputDirs = other
Bakers = RawCopy
)",
        output_dir)
            .str()};
    settings.ApplyConfigFile(config, temp_dir);

    auto bake {[&]() -> nlohmann::json {
        MasterBaker baker {&settings};
        REQUIRE(baker.BakeAll());
        return ReadBakerSetupReport(output_dir);
    }};

    REQUIRE(bake().at("mode").at("fullRebuild") == true);
    REQUIRE(fs::exists(russian));
    CHECK(fs::read_file(russian) == fs::read_file(english));
    auto original {fs::read_file(usage_path)};
    REQUIRE(original.has_value());

    SECTION("Old translations added and removed")
    {
        REQUIRE(fs::write_file(extra_source, "Greeting = \"Privet\"\n"));
        SetBakerSetupFileWriteTime(extra_source, std::filesystem::file_time_type::clock::now() - std::chrono::hours {1});
        nlohmann::json added {};
        added = bake();
        CHECK(added.at("mode").at("fullRebuild") == false);
        const nlohmann::json& other {FindBakerSetupReportEntry(added.at("packs"), "Other")};
        const nlohmann::json& raw_copy {FindBakerSetupReportEntry(other.at("bakers"), RawCopyBaker::NAME)};
        CHECK(raw_copy.at("outputs").at("scheduled").at("count") == 0);
        CHECK(raw_copy.at("outputs").at("upToDate").at("count") == 1);
        CHECK(fs::read_file(russian) != fs::read_file(english));

        REQUIRE(fs::remove_file(extra_source));
        CHECK(bake().at("mode").at("fullRebuild") == false);
        CHECK(fs::read_file(russian) == fs::read_file(english));
    }
    SECTION("Removed collection does not survive next to a sibling")
    {
        string source {strex(temp_dir).combine_path("input/Obsolete.engl.fotxt").str()};
        string output {strex(output_dir).combine_path("Core/Core.Obsolete.russ.fotxt-bin-server").str()};
        REQUIRE(fs::write_file(source, "Greeting = \"Farewell\"\n"));
        REQUIRE(bake().at("mode").at("fullRebuild") == false);
        REQUIRE(fs::exists(output));
        REQUIRE(fs::remove_file(source));
        CHECK(bake().at("mode").at("fullRebuild") == false);
        CHECK_FALSE(fs::exists(output));
    }
    SECTION("Excluded content of a different pack changes text filters")
    {
        REQUIRE(fs::remove_file(strex(temp_dir).combine_path("other/dev/First.fopro")));
        CHECK(bake().at("totals").at("outputsScheduled") == 2);
    }

    CHECK(bake().at("totals").at("outputsScheduled") == 0);
    CHECK(fs::read_file(usage_path) == original);
}

TEST_CASE("BakerMasterMetadataMembershipAndStaleMapRoots")
{
    string temp_dir {MakeTempBakerSetupDir("metadata_membership")};
    string output_dir {strex(temp_dir).combine_path("output").str()};
    string first {strex(temp_dir).combine_path("input/First.cs").str()};
    string second {strex(temp_dir).combine_path("input/Second.cs").str()};
    string metadata {strex(output_dir).combine_path("Metadata/Metadata.fometa-client").str()};
    scope_exit cleanup {[&]() noexcept { (void)fs::remove_dir_tree(temp_dir); }};

    REQUIRE(fs::write_file(first, "///@ Enum CoverageSide First = 1\n"));

    GlobalSettings settings {true};
    settings.SetupDefaultSettings();
    ConfigFile config {strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = True
Baking.FilterResources = True
[ResourcePack]
Name = Metadata
InputDirs = input
Bakers = Metadata
)",
        output_dir)
            .str()};
    settings.ApplyConfigFile(config, temp_dir);

    MasterBaker baker {&settings};
    REQUIRE(baker.BakeAll());
    auto original {fs::read_file(metadata)};
    REQUIRE(original.has_value());

    SECTION("Membership changes without newer timestamps")
    {
        REQUIRE(fs::write_file(second, "///@ Enum CoverageSide Second = 2\n"));
        SetBakerSetupFileWriteTime(second, std::filesystem::file_time_type::clock::now() - std::chrono::hours {1});
        REQUIRE(baker.BakeAll());
        CHECK(fs::read_file(metadata) != original);

        REQUIRE(fs::remove_file(second));
        REQUIRE(baker.BakeAll());
        CHECK(fs::read_file(metadata) == original);

        REQUIRE(fs::remove_file(first));
        REQUIRE(baker.BakeAll());
        CHECK_FALSE(fs::exists(metadata));
    }
    SECTION("A partial script build cannot leave metadata mounted until the final sweep")
    {
        REQUIRE(fs::remove_file(first));
        REQUIRE(fs::remove_file(strex(output_dir).combine_path("Resources.build-hash")));
        REQUIRE(fs::remove_file(strex(output_dir).combine_path("Resources.usage.json")));

        bool removed_before_validation {false};
        baker.SetProgressCallback(
            [&](const MasterBakerProgress& progress) {
                if (progress.Stage == "validate") {
                    removed_before_validation = !fs::exists(metadata);
                }
            },
            [] {});

        REQUIRE(baker.BakeAll());
        CHECK(ReadBakerSetupReport(output_dir).at("mode").at("rebuildReason") == "missing_build_hash");
        CHECK(removed_before_validation);
    }
    SECTION("Unclaimed maps cannot contribute roots or fail their parsing")
    {
        string stale {strex(output_dir).combine_path("Metadata/Stale.fomap-bin-server").str()};
        REQUIRE(fs::write_file(stale, "obsolete map format"));
        REQUIRE(baker.BakeAll());
        CHECK_FALSE(fs::exists(stale));
        CHECK(ReadBakerSetupReport(output_dir).at("totals").at("outputsScheduled") == 0);
    }
}

TEST_CASE("BakerMasterResourceUsageRebuildsCompleteManifest")
{
    string temp_dir {MakeTempBakerSetupDir("resource_usage")};
    string output_dir {strex(temp_dir).combine_path("output").str()};
    string source_path {strex(temp_dir).combine_path("input/Unused.json").str()};
    string usage_path {strex(output_dir).combine_path("Resources.usage.json").str()};
    REQUIRE(fs::write_file(source_path, "unused"));

    scope_exit cleanup {[&]() noexcept { (void)fs::remove_dir_tree(temp_dir); }};
    GlobalSettings settings {true};
    settings.SetupDefaultSettings();
    ConfigFile config {strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = True
Baking.FilterResources = True
[ResourcePack]
Name = Art
InputDirs = input
Bakers = RawCopy
)",
        output_dir)
            .str()};
    settings.ApplyConfigFile(config, temp_dir);

    MasterBaker first {&settings};
    REQUIRE(first.BakeAll());
    REQUIRE(fs::exists(strex(output_dir).combine_path("Art/Unused.json")));
    optional<string> first_usage {fs::read_file(usage_path)};
    REQUIRE(first_usage.has_value());
    nlohmann::json manifest {};
    manifest = nlohmann::json::parse(*first_usage);
    CHECK(manifest.at("Version") == 2);
    CHECK(manifest.at("BuildHash") == FO_BUILD_HASH);
    CHECK(manifest.at("BakingConfigHash") == FO_BAKING_CONFIG_HASH);
    CHECK(manifest.at("Packs").at("Art").empty());

    MasterBaker second {&settings};
    REQUIRE(second.BakeAll());
    CHECK(fs::read_file(usage_path) == first_usage);

    REQUIRE(fs::remove_dir_tree(strex(temp_dir).combine_path("input")));
    MasterBaker failed {&settings};
    CHECK_FALSE(failed.BakeAll());
    CHECK_FALSE(fs::exists(usage_path));
}

TEST_CASE("BakerMasterWritesTheOnDemandIndexBesideThePacks")
{
    string temp_dir {MakeTempBakerSetupDir("on_demand_index")};
    string output_dir {strex(temp_dir).combine_path("output").str()};
    string index_path {strex(output_dir).combine_path(ON_DEMAND_INDEX_FILE_NAME).str()};
    string digests_path {strex(output_dir).combine_path(ON_DEMAND_DIGESTS_FILE_NAME).str()};
    string usage_path {strex(output_dir).combine_path("Resources.usage.json").str()};
    REQUIRE(fs::write_file(strex(temp_dir).combine_path("input/Unused.json"), "unused"));
    REQUIRE(fs::write_file(index_path, "stale"));
    REQUIRE(fs::write_file(digests_path, "stale"));

    scope_exit cleanup {[&]() noexcept { (void)fs::remove_dir_tree(temp_dir); }};

    auto bake {[&](string_view on_demand_settings) {
        GlobalSettings settings {true};
        settings.SetupDefaultSettings();
        ConfigFile config {strex("Baking.BakeOutput = {}\nBaking.SingleThreadBaking = True\nBaking.FilterResources = True\n{}[ResourcePack]\nName = Art\nInputDirs = input\nBakers = RawCopy\n", output_dir, on_demand_settings).str()};
        settings.ApplyConfigFile(config, temp_dir);
        MasterBaker baker {&settings};
        return baker.BakeAll();
    }};

    REQUIRE(bake(""));
    CHECK_FALSE(fs::exists(index_path));
    CHECK_FALSE(fs::exists(digests_path));
    CHECK(fs::exists(usage_path));

    // A pack nobody declared and a rule nothing matches both fail the bake instead of installing everything in silence
    CHECK_FALSE(bake("Baking.OnDemandPacks = Typo\nBaking.OnDemandReferences = Item.PicMap\n"));
    CHECK(fs::exists(usage_path));
    CHECK_FALSE(bake("Baking.OnDemandPacks = Art\nBaking.OnDemandReferences = Item.PicMap\n"));
    CHECK_FALSE(fs::exists(usage_path));
    CHECK_FALSE(fs::exists(index_path));
}

TEST_CASE("BakerMasterClientTextCollections")
{
    string temp_dir {MakeTempBakerSetupDir("master_baker_client_text_collections")};
    string input_dir {strex(temp_dir).combine_path("input").str()};
    string output_dir {strex(temp_dir).combine_path("output").str()};
    string client_output_path {strex(output_dir).combine_path("Core/Core.Dialogs.engl.fotxt-bin").str()};
    string server_output_path {strex(output_dir).combine_path("Core/Core.Dialogs.engl.fotxt-bin-server").str()};
    string game_output_path {strex(output_dir).combine_path("Core/Core.Game.engl.fotxt-bin").str()};

    scope_exit cleanup {[&]() noexcept { (void)fs::remove_dir_tree(temp_dir); }};

    REQUIRE(fs::write_file(strex(input_dir).combine_path("Dialogs.engl.fotxt").str(), string_view {"Speech 1 = \"Halt\"\n"}));
    REQUIRE(fs::write_file(strex(input_dir).combine_path("Game.engl.fotxt").str(), string_view {"1 = \"Hello wasteland\"\n"}));

    auto bake {[&](string_view client_text_collections) -> nlohmann::json {
        GlobalSettings settings {true};
        settings.SetupDefaultSettings();

        ConfigFile config {strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = True
Baking.BakeLanguages = engl
Baking.ClientTextCollections = {}
[ResourcePack]
Name = Core
InputDirs = input
Bakers = {}
)",
            output_dir, client_text_collections, TextBaker::NAME)
                .str()};
        settings.ApplyConfigFile(config, temp_dir);

        MasterBaker baker {&settings};
        (void)baker.BakeAll();
        return ReadBakerSetupReport(output_dir);
    }};

    REQUIRE(bake("Dialogs Game").at("status") == "success");
    CHECK(fs::exists(client_output_path));
    CHECK_FALSE(fs::exists(server_output_path));

    // The texts are unchanged and older than their outputs, so only the recorded selection drops the client copy
    nlohmann::json report {};
    report = bake("Game");
    CHECK(report.at("status") == "success");
    CHECK(report.at("mode").at("rebuildReason") == "content_selection_changed");
    CHECK_FALSE(fs::exists(client_output_path));
    CHECK(fs::exists(server_output_path));
    CHECK(fs::exists(game_output_path));
}

TEST_CASE("BakerMasterExcludedContent")
{
    string temp_dir {MakeTempBakerSetupDir("master_baker_excluded_content")};
    string input_dir {strex(temp_dir).combine_path("input").str()};
    string output_dir {strex(temp_dir).combine_path("output").str()};
    string kept_path {strex(input_dir).combine_path("Data/Kept.json").str()};
    string secret_path {strex(input_dir).combine_path("Dev/Secret.json").str()};
    string refs_path {strex(input_dir).combine_path("Data/Refs.fopro-bin-server").str()};
    string kept_output_path {strex(output_dir).combine_path("Core/Data/Kept.json").str()};
    string secret_output_path {strex(output_dir).combine_path("Core/Dev/Secret.json").str()};

    scope_exit cleanup {[&]() noexcept { (void)fs::remove_dir_tree(temp_dir); }};

    // A stand-in server pack: its string table is what the closure check reads for references
    auto write_server_pack {[&](string_view reference) {
        vector<uint8_t> pack {};
        data_writer writer {pack};
        writer.write<uint32_t>(uint32_t {1});
        writer.write_string(reference);
        REQUIRE(fs::write_file(refs_path, pack));
    }};

    auto bake {[&](string_view exclude_content) -> nlohmann::json {
        GlobalSettings settings {true};
        settings.SetupDefaultSettings();

        ConfigFile config {strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = True
Baking.RawCopyFileExtensions = json fopro-bin-server
Baking.ExcludeContent = {}
[ResourcePack]
Name = Core
InputDirs = input
Bakers = RawCopy
)",
            output_dir, exclude_content)
                .str()};
        settings.ApplyConfigFile(config, temp_dir);

        MasterBaker baker {&settings};
        (void)baker.BakeAll();
        return ReadBakerSetupReport(output_dir);
    }};

    REQUIRE(fs::write_file(kept_path, string_view {"kept"}));
    REQUIRE(fs::write_file(secret_path, string_view {"secret"}));

    SECTION("LeavesMatchedInputsOutOfEveryPack")
    {
        write_server_pack("Use|Kept|1");

        nlohmann::json report {};
        report = bake("input/Dev/**");
        CHECK(report.at("status") == "success");
        CHECK(fs::exists(kept_output_path));
        CHECK_FALSE(fs::exists(secret_output_path));
    }

    SECTION("RebuildsEverythingWhenTheSelectionChanges")
    {
        write_server_pack("Use|Kept|1");

        REQUIRE(bake("input/Dev/**").at("status") == "success");
        CHECK_FALSE(fs::exists(secret_output_path));

        // The restored file is older than every output, so only the recorded selection can bring it back
        nlohmann::json report {};
        report = bake("");
        CHECK(report.at("status") == "success");
        CHECK(report.at("mode").at("rebuildReason") == "content_selection_changed");
        CHECK(fs::exists(secret_output_path));
    }

    SECTION("RejectsAPatternThatMatchesNothing")
    {
        write_server_pack("Use|Kept|1");

        nlohmann::json report {};
        report = bake("input/Missing/**");
        CHECK(report.at("status") != "success");
        CHECK(report.at("failureMessage").get<std::string>().find("matches no resource pack input file") != std::string::npos);
    }

    SECTION("RejectsIncludedContentThatNamesExcludedContent")
    {
        write_server_pack("Use|Secret|1");

        nlohmann::json report {};
        report = bake("input/Dev/**");
        CHECK(report.at("status") != "success");
        CHECK(report.at("failureMessage").get<std::string>().find("references content the profile excludes") != std::string::npos);
    }
}

TEST_CASE("BakerMasterResourceFilteringModes")
{
    string temp_dir {MakeTempBakerSetupDir("master_baker_resource_filtering_modes")};
    string input_dir {strex(temp_dir).combine_path("input").str()};
    string output_dir {strex(temp_dir).combine_path("output").str()};
    string referenced_path {strex(input_dir).combine_path("Data/Referenced.json").str()};
    string unused_path {strex(input_dir).combine_path("Data/Unused.json").str()};
    string referenced_output_path {strex(output_dir).combine_path("Art/Data/Referenced.json").str()};
    string unused_output_path {strex(output_dir).combine_path("Art/Data/Unused.json").str()};
    string usage_path {strex(output_dir).combine_path("Resources.usage.json").str()};

    scope_exit cleanup {[&]() noexcept { (void)fs::remove_dir_tree(temp_dir); }};

    REQUIRE(fs::write_file(referenced_path, string_view {"referenced"}));
    REQUIRE(fs::write_file(unused_path, string_view {"unused"}));

    GlobalSettings settings {true};
    settings.SetupDefaultSettings();
    CHECK_FALSE(settings.Baking.FilterResources);

    ConfigFile config {strex(R"(Baking.BakeOutput = {}
Baking.SingleThreadBaking = True
Baking.RawCopyFileExtensions = json
Render.ImGuiDefaultEffect = Data/Referenced.json
[ResourcePack]
Name = Art
InputDirs = input
Bakers = RawCopy
)",
        output_dir)
            .str()};
    settings.ApplyConfigFile(config, temp_dir);

    auto read_manifest {[&]() -> nlohmann::json {
        auto usage {fs::read_file(usage_path)};
        REQUIRE(usage.has_value());
        return nlohmann::json::parse(*usage);
    }};

    MasterBaker default_baker {&settings};
    REQUIRE(default_baker.BakeAll());
    CHECK(read_manifest().at("Packs").at("Art") == nlohmann::json::array({"Data/Referenced.json", "Data/Unused.json"}));
    auto default_usage {fs::read_file(usage_path)};
    REQUIRE(default_usage.has_value());

    MasterBaker repeated_default_baker {&settings};
    REQUIRE(repeated_default_baker.BakeAll());
    CHECK(fs::read_file(usage_path) == default_usage);

    BakerTests::OverrideSetting(settings.Baking.FilterResources, false);
    MasterBaker explicit_false_baker {&settings};
    REQUIRE(explicit_false_baker.BakeAll());
    CHECK(read_manifest().at("Packs").at("Art") == nlohmann::json::array({"Data/Referenced.json", "Data/Unused.json"}));
    CHECK(fs::read_file(usage_path) == default_usage);

    BakerTests::OverrideSetting(settings.Baking.FilterResources, true);
    MasterBaker filtered_baker {&settings};
    REQUIRE(filtered_baker.BakeAll());
    CHECK(read_manifest().at("Packs").at("Art") == nlohmann::json::array({"Data/Referenced.json"}));
    CHECK(fs::read_file(unused_output_path).has_value());
    auto filtered_usage {fs::read_file(usage_path)};
    REQUIRE(filtered_usage.has_value());
    CHECK(filtered_usage != default_usage);

    MasterBaker repeated_filtered_baker {&settings};
    REQUIRE(repeated_filtered_baker.BakeAll());
    CHECK(fs::read_file(usage_path) == filtered_usage);

    BakerTests::OverrideSetting(settings.Baking.FilterResources, false);
    MasterBaker restored_baker {&settings};
    REQUIRE(restored_baker.BakeAll());
    CHECK(read_manifest().at("Packs").at("Art") == nlohmann::json::array({"Data/Referenced.json", "Data/Unused.json"}));
    CHECK(fs::read_file(usage_path) == default_usage);
    CHECK(fs::read_file(referenced_output_path).has_value());
    CHECK(fs::read_file(unused_output_path).has_value());
}

TEST_CASE("ResourceUsageFilteringModes")
{
    ResourceUsage usage {};
    usage.RegisterPack("Empty");
    usage.RegisterOutput("Required", "Metadata.fometa-client", "Metadata", BakingOutputKind::Required);
    usage.RegisterOutput("Art", "Z.png", "Image", BakingOutputKind::Resource);
    usage.RegisterOutput("Art", "Unavailable.png", "Image", BakingOutputKind::Resource);
    usage.RegisterOutput("Art", "A.png", "Image", BakingOutputKind::Resource);
    usage.RegisterOutput("Other", "B.png", "Image", BakingOutputKind::Resource);

    auto available {[](const ResourceOutput& output) { return output.Path != "Unavailable.png"; }};
    size_t dependency_calls {0};
    auto dependencies {[&dependency_calls](const ResourceOutput& output) -> vector<string> {
        dependency_calls++;

        if (output.Path == "A.png") {
            return {"Z.png"};
        }

        return {};
    }};

    SECTION("DisabledSelectsEveryAvailableOutput")
    {
        nlohmann::json manifest {};
        manifest = nlohmann::json::parse(MakeUsageManifest(usage, false, available, dependencies));
        CHECK(manifest.at("Packs").at("Art") == nlohmann::json::array({"A.png", "Z.png"}));
        CHECK(manifest.at("Packs").at("Other") == nlohmann::json::array({"B.png"}));
        CHECK(manifest.at("Packs").at("Required") == nlohmann::json::array({"Metadata.fometa-client"}));
        CHECK(manifest.at("Packs").at("Empty").empty());
        CHECK(dependency_calls == 0);
    }
    SECTION("DisabledIgnoresDanglingReferences")
    {
        usage.AddReference("Dangling.png", "Filtering-only root");
        CHECK_NOTHROW(MakeUsageManifest(usage, false, available, dependencies));
        CHECK(dependency_calls == 0);
    }
    SECTION("DisabledRejectsUnavailableRequiredOutput")
    {
        auto unavailable_required {[](const ResourceOutput& output) { return output.Path != "Metadata.fometa-client"; }};
        CHECK_THROWS_WITH(MakeUsageManifest(usage, false, unavailable_required, dependencies), Catch::Matchers::ContainsSubstring("Required baked output is missing"));
        CHECK(dependency_calls == 0);
    }
    SECTION("EnabledUsesRootsAndDependencies")
    {
        usage.AddReference("A.png", "Root A");
        nlohmann::json manifest {};
        manifest = nlohmann::json::parse(MakeUsageManifest(usage, true, available, dependencies));
        CHECK(manifest.at("Packs").at("Art") == nlohmann::json::array({"A.png", "Z.png"}));
        CHECK(manifest.at("Packs").at("Other").empty());
        CHECK(manifest.at("Packs").at("Required") == nlohmann::json::array({"Metadata.fometa-client"}));
        CHECK(manifest.at("Packs").at("Empty").empty());
        CHECK(manifest.at("Reasons").at("Art/A.png") == nlohmann::json::array({"Root A"}));
        CHECK(manifest.at("Reasons").at("Art/Z.png") == nlohmann::json::array({"Dependency of Art/A.png"}));
        CHECK(dependency_calls == 3);
    }
    SECTION("EnabledRejectsMissingRoots")
    {
        usage.AddReference("Dangling.png", "Filtering-only root");
        CHECK_THROWS_WITH(MakeUsageManifest(usage, true, available, dependencies), Catch::Matchers::ContainsSubstring("Dangling.png"));
        CHECK(dependency_calls == 0);
    }
}

TEST_CASE("ResourceUsageFollowsRuntimeClosureAndPreservesRequiredOutputs")
{
    ResourceUsage usage {};
    usage.RegisterPack("Empty");
    usage.RegisterOutput("Metadata", "Metadata.fometa-client", "Metadata", BakingOutputKind::Required);
    usage.RegisterOutput("Art", "A.fofrm", "Image", BakingOutputKind::Resource);
    usage.RegisterOutput("Art", "Source.png", "Image", BakingOutputKind::Resource);
    usage.RegisterOutput("Art", "Unused.png", "Image", BakingOutputKind::Resource);
    usage.RegisterOutput("Other", "A.fofrm", "Image", BakingOutputKind::Resource);
    usage.RegisterOutput("Other", "B.png", "Image", BakingOutputKind::Resource);
    usage.AddReference("A.fofrm", "Proto Item Example PicMap");
    auto available {[](const ResourceOutput&) { return true; }};
    auto dependencies {[](const ResourceOutput& output) -> vector<string> {
        if (output.Pack == "Other" && output.Path == "A.fofrm") {
            return {"B.png"};
        }
        if (output.Path == "B.png") {
            return {"A.fofrm"};
        }
        return {};
    }};
    nlohmann::json manifest {};
    manifest = nlohmann::json::parse(MakeUsageManifest(usage, true, available, dependencies));
    CHECK(manifest.at("Packs").at("Empty").empty());
    CHECK(manifest.at("Packs").at("Metadata") == nlohmann::json::array({"Metadata.fometa-client"}));
    CHECK(manifest.at("Packs").at("Art") == nlohmann::json::array({"A.fofrm"}));
    CHECK(manifest.at("Packs").at("Other") == nlohmann::json::array({"A.fofrm", "B.png"}));
    CHECK(manifest.at("Reasons").at("Art/A.fofrm") == nlohmann::json::array({"Dependency of Other/B.png", "Proto Item Example PicMap"}));

    SECTION("ExplicitSourceReferenceKeepsStandaloneOutput")
    {
        usage.AddReference("Source.png", "ResourceSet Direct");
        manifest = nlohmann::json::parse(MakeUsageManifest(usage, true, available, dependencies));
        CHECK(manifest.at("Packs").at("Art") == nlohmann::json::array({"A.fofrm", "Source.png"}));
    }
    SECTION("MissingReferenceIsAnError")
    {
        usage.AddReference("Missing.png", "ResourceSet Typo");
        CHECK_THROWS_WITH(MakeUsageManifest(usage, true, available, dependencies), Catch::Matchers::ContainsSubstring("Missing.png"));
    }
    SECTION("UnavailableRequiredOutputIsAnError")
    {
        CHECK_THROWS(MakeUsageManifest(usage, true, [](const ResourceOutput&) { return false; }, dependencies));
    }
}

TEST_CASE("ResourceUsageReadsTypedBakedPrototypesWithoutRebakingThem")
{
    BakerTests::TestRig rig {};
    auto metadata {BakerTests::MakeMetadataBlob({
        {"FixedType", {{"ResourceSet"}}},
        {"Property",
            {
                {"ResourceSet", "Common", "hstring[]", "Files", "Resource"},
                {"ResourceSet", "Server", "hstring", "ServerFile", "Resource"},
                {"ResourceSet", "Client", "hstring", "ClientFile", "Resource"},
            }},
    })};

    for (string_view role : {"server", "client", "mapper"}) {
        rig.AddBakedFile(strex("Metadata.fometa-{}", role), metadata);
    }

    rig.AddSourceFile("Required.fopro", R"([ResourceSet]
$Name = Startup
Files = "Image With Space.png" Music.ogg
ServerFile = Server.png
ClientFile = Client.png
)");
    rig.AddBakedFile("Image With Space.png", "image");
    rig.AddBakedFile("Music.ogg", "music");
    rig.AddBakedFile("Server.png", "server image");
    rig.AddBakedFile("Client.png", "client image");

#if FO_ANGELSCRIPT_SCRIPTING
    BakerTests::AddBakedScriptBytecode(rig);
#endif

    ProtoBaker baker {rig.MakeContext("Protos")};
    baker.BakeFiles(rig.GetAllSourceFiles(), {});

    for (const auto& [path, bytes] : rig.Outputs) {
        rig.AddBakedFile(path, bytes);
    }

    for (size_t i {0}; i < 2; i++) {
        ResourceUsage usage {};
        usage.RegisterOutput("Art", "Image With Space.png", "Image", BakingOutputKind::Resource);
        usage.RegisterOutput("Sound", "Music.ogg", "Audio", BakingOutputKind::Resource);
        usage.RegisterOutput("Art", "Unused.png", "Image", BakingOutputKind::Resource);
        usage.RegisterOutput("Art", "Server.png", "Image", BakingOutputKind::Resource);
        usage.RegisterOutput("Art", "Client.png", "Image", BakingOutputKind::Resource);
        usage.CollectReferences(rig.BakedFiles);
        nlohmann::json manifest {};
        manifest = nlohmann::json::parse(MakeUsageManifest(usage, true, [](const ResourceOutput&) { return true; }, [](const ResourceOutput&) { return vector<string> {}; }));
        CHECK(manifest.at("Packs").at("Art") == nlohmann::json::array({"Client.png", "Image With Space.png", "Server.png"}));
        CHECK(manifest.at("Packs").at("Sound") == nlohmann::json::array({"Music.ogg"}));
    }
}

TEST_CASE("ResourceUsageCollectsInheritedPrototypesAndPlacedMapOverrides")
{
    BakerTests::TestRig rig {};

    // A second resource property lets the derived prototype carry an own reference beside the inherited one
    auto metadata {BakerTests::MakeMetadataBlob({{"Property", {{"Item", "Common", "hstring", "InventoryPicture", "Mutable", "PublicSync", "Persistent", "Resource"}}}})};

    for (string_view role : {"server", "client", "mapper"}) {
        rig.AddBakedFile(strex("Metadata.fometa-{}", role), metadata);
    }

    rig.AddSourceFile("Items.fopro", R"([ProtoItem]
$Name = Base
PicMap = Inherited.png
[ProtoItem]
$Name = Derived
$Parent = Base
InventoryPicture = Inventory.png
)");
    rig.AddSourceFile("Example.fomap", R"([ProtoMap]
$Name = Example
[$Name/Item]
$Id = 21
$Proto = Derived
Hex = 12 13
PicMap = Placed.png
[$Name/Item]
$Id = 22
$Proto = Derived
Hex = 13 13
PicMap = Placed.png
Hidden = True
[$Name/Item]
$Id = 23
$Proto = Derived
Hex = 14 13
PicMap = Concealed.png
Hidden = True
)");
    rig.AddSourceFile("Deleted.fomap", R"([ProtoMap]
$Name = Deleted
[$Name/Item]
$Id = 21
$Proto = Derived
Hex = 12 13
PicMap = Unused.png
)");

    for (string_view path : {"Concealed.png", "Inherited.png", "Inventory.png", "Placed.png", "Unused.png"}) {
        rig.AddBakedFile(path, "image");
    }

#if FO_ANGELSCRIPT_SCRIPTING
    BakerTests::AddBakedScriptBytecode(rig);
#endif

    ProtoBaker prototypes {rig.MakeContext("Protos")};
    prototypes.BakeFiles(rig.GetAllSourceFiles(), {});

    for (const auto& [path, bytes] : rig.Outputs) {
        rig.AddBakedFile(path, bytes);
    }

    MapBaker maps {rig.MakeContext("Maps")};
    maps.BakeFiles(rig.GetAllSourceFiles(), {});

    for (const auto& [path, bytes] : rig.Outputs) {
        rig.AddBakedFile(path, bytes);
    }

    ResourceUsage usage {};

    for (string_view path : {"Concealed.png", "Inherited.png", "Inventory.png", "Placed.png", "Unused.png"}) {
        usage.RegisterOutput("Art", path, "Image", BakingOutputKind::Resource);
    }

    // The output of a map that has left the sources stays in the directory until the end of a bake, but says nothing
    usage.RegisterOutput("Maps", "Example.fomap-bin-server", "Map", BakingOutputKind::Required);
    usage.RegisterOutput("Maps", "Example.fomap-bin-client", "Map", BakingOutputKind::Required);
    usage.CollectReferences(rig.BakedFiles);
    nlohmann::json manifest {};
    manifest = nlohmann::json::parse(MakeUsageManifest(usage, true, [](const ResourceOutput&) { return true; }, [](const ResourceOutput&) { return vector<string> {}; }));
    CHECK(manifest.at("Packs").at("Art") == nlohmann::json::array({"Concealed.png", "Inherited.png", "Inventory.png", "Placed.png"}));
    CHECK(manifest.at("Reasons").at("Art/Placed.png") == nlohmann::json::array({"Map Example.fomap-bin-server Item Derived property PicMap"}));

    ResourceSelectionRules rules {.FilterResources = true, .OnDemandPacks = {"Art"}, .OnDemandReferences = {"Item.PicMap"}, .OnDemandOwners = {"Map", "Item"}};
    ResourceSelection selection {};
    selection = usage.Select(rules, [](const ResourceOutput&) { return true; }, [](const ResourceOutput&) { return vector<string> {}; });
    // What only a concealed item shows stays installed, since no list of a map may tell of it
    CHECK(selection.OnDemand == set<string> {"Art/Inherited.png", "Art/Placed.png"});
    CHECK(selection.OnDemandOwners.at({"Map", "Example"}) == set<string> {"Art/Placed.png"});
    CHECK(selection.OnDemandOwners.at({"Item", "Base"}) == set<string> {"Art/Inherited.png"});
    CHECK(selection.OnDemandOwners.at({"Item", "Derived"}) == set<string> {"Art/Inherited.png"});
    CHECK(selection.OnDemandOwners.size() == 3);

    // Without the prototype owners only the art placed on the map is ever asked for
    rules.OnDemandOwners = {"Map"};
    selection = usage.Select(rules, [](const ResourceOutput&) { return true; }, [](const ResourceOutput&) { return vector<string> {}; });
    CHECK(selection.OnDemand == set<string> {"Art/Placed.png"});
    CHECK(selection.OnDemandOwners.size() == 1);

#if FO_WINDOWS
    // A map renamed only by letter case is still listed under its former name when the references are collected
    string renamed_dir {MakeTempBakerSetupDir("usage_case_rename")};
    ignore_unused(fs::remove_dir_tree(renamed_dir));
    auto cleanup {scope_exit([&]() noexcept { ignore_unused(fs::remove_dir_tree(renamed_dir)); })};

    for (const FileHeader& header : rig.BakedFiles.GetAllFiles()) {
        string disk_path {strex(renamed_dir).combine_path(strex(header.GetPath()).replace("Example.fomap", "example.fomap").str()).str()};
        REQUIRE(fs::write_file(disk_path, File::Load(header).GetStr()));
    }

    FileSystem renamed_files {};
    renamed_files.AddDirSource(renamed_dir, true, true);
    ResourceUsage renamed_usage {};

    for (const ResourceOutput& output : usage.GetOutputs()) {
        renamed_usage.RegisterOutput(output.Pack, output.Path, output.Baker, output.Kind);
    }

    renamed_usage.CollectReferences(renamed_files);
    manifest = nlohmann::json::parse(MakeUsageManifest(renamed_usage, true, [](const ResourceOutput&) { return true; }, [](const ResourceOutput&) { return vector<string> {}; }));
    CHECK(manifest.at("Packs").at("Art") == nlohmann::json::array({"Concealed.png", "Inherited.png", "Inventory.png", "Placed.png"}));
#endif
}

TEST_CASE("ResourceUsageLeavesResourcesForDeliveryOnDemand")
{
    ResourceUsage usage {};
    usage.RegisterOutput("Maps", "Town.fomap-bin-server", "Map", BakingOutputKind::Required);
    usage.RegisterOutput("Maps", "Town.fomap-bin-client", "Map", BakingOutputKind::Required);

    for (string_view path : {"Wall.fofrm", "Wall.png", "Shared.png", "Icon.fofrm", "Sign.png", "Twice.png", "Side-mapper/Grid.png"}) {
        usage.RegisterOutput("Art", path, "Image", BakingOutputKind::Resource);
    }

    usage.RegisterOutput("Interface", "Twice.png", "Image", BakingOutputKind::Resource);
    usage.RegisterOutput("Interface", "Panel.png", "Image", BakingOutputKind::Resource);

    ResourceReference placed_wall {.Map = "Town.fomap-bin-server", .Type = "Item", .Id = "WallProto", .Property = "PicMap"};
    ResourceReference wall {.Type = "Item", .Id = "WallProto", .Property = "PicMap"};
    ResourceReference sign {.Type = "Item", .Id = "SignProto", .Property = "PicMap"};
    ResourceReference icon {.Type = "Item", .Id = "WallProto", .Property = "PicInv"};
    usage.AddReference("Wall.fofrm", "Placed wall", placed_wall);
    usage.AddReference("Wall.fofrm", "Wall", wall);
    usage.AddReference("Sign.png", "Sign", sign);
    usage.AddReference("Icon.fofrm", "Icon", icon);
    usage.AddReference("Twice.png", "Twice", sign);
    usage.AddReference("Panel.png", "Panel", sign);
    usage.AddReference("Side-mapper/Grid.png", "Grid", sign);

    auto available {[](const ResourceOutput&) { return true; }};
    auto dependencies {[](const ResourceOutput& output) -> vector<string> {
        if (output.Path == "Wall.fofrm") {
            return {"Shared.png", "Wall.png"};
        }
        if (output.Path == "Icon.fofrm") {
            return {"Shared.png"};
        }

        return {};
    }};

    ResourceSelectionRules rules {.FilterResources = true, .OnDemandPacks = {"Art", "Maps"}, .OnDemandReferences = {"Item.PicMap", "Map"}, .OnDemandOwners = {"Map", "Item"}};

    SECTION("OnlyResourcesReachedThroughListedReferencesAreLeftOut")
    {
        ResourceSelection selection {usage.Select(rules, available, dependencies)};

        // Installed: a frame the icon shares, a path of two packs, a pack that is not listed and other sides' outputs
        CHECK(selection.OnDemand == set<string> {"Art/Sign.png", "Art/Wall.fofrm", "Art/Wall.png", "Maps/Town.fomap-bin-client"});
        CHECK(selection.OnDemandDependencies.size() == 1);
        CHECK(selection.OnDemandDependencies.at("Art/Wall.fofrm") == set<string> {"Art/Wall.png"});
        CHECK(selection.OnDemandOwners.size() == 3);
        CHECK(selection.OnDemandOwners.at({"Map", "Town"}) == set<string> {"Art/Wall.fofrm", "Maps/Town.fomap-bin-client"});
        CHECK(selection.OnDemandOwners.at({"Item", "WallProto"}) == set<string> {"Art/Wall.fofrm"});
        CHECK(selection.OnDemandOwners.at({"Item", "SignProto"}) == set<string> {"Art/Sign.png"});

        nlohmann::json manifest {};
        manifest = nlohmann::json::parse(MakeResourceUsageManifest(selection, "build", "config"));
        CHECK(manifest.at("OnDemand") == nlohmann::json {{"Art", {"Sign.png", "Wall.fofrm", "Wall.png"}}, {"Maps", {"Town.fomap-bin-client"}}});
        CHECK(manifest.at("Packs").at("Art").size() == 7);

        OnDemandResourceIndex index {MakeOnDemandResourceIndex(selection, [](const ResourceOutput& output) { return vector<uint8_t> {output.Path.begin(), output.Path.end()}; })};
        REQUIRE(index.Resources.size() == 4);
        CHECK(index.Resources[1].Pack == "Art");
        CHECK(index.Resources[1].Path == "Wall.fofrm");
        CHECK(index.Resources[1].Size == string_view {"Wall.fofrm"}.size());
        CHECK(index.Resources[1].ContentHash != index.Resources[2].ContentHash);
        CHECK(index.Resources[1].Dependencies == vector<uint32_t> {2});
        REQUIRE(index.Owners.size() == 3);
        CHECK(index.Owners[2].Type == "Map");
        CHECK(index.Owners[2].Id == "Town");
        CHECK(index.Owners[2].Resources == vector<uint32_t> {1, 3});
    }
    SECTION("AnyOtherReferenceKeepsTheResourceInstalled")
    {
        usage.AddReference("Sign.png", "Setting Render.ItemStubSpriteName");
        CHECK(usage.Select(rules, available, dependencies).OnDemand == set<string> {"Art/Wall.fofrm", "Art/Wall.png", "Maps/Town.fomap-bin-client"});
    }
    SECTION("PrototypeRuleCoversOnlyItsPrototype")
    {
        rules.OnDemandReferences = {"Item:SignProto.PicMap"};
        rules.OnDemandPacks = {"Art"};
        CHECK(usage.Select(rules, available, dependencies).OnDemand == set<string> {"Art/Sign.png"});
    }
    SECTION("ResourcesOfNoListedOwnerStayInstalled")
    {
        rules.OnDemandOwners = {"Map"};
        ResourceSelection selection {usage.Select(rules, available, dependencies)};
        CHECK(selection.OnDemand == set<string> {"Art/Wall.fofrm", "Art/Wall.png", "Maps/Town.fomap-bin-client"});

        // The remaining resources still name every owner, the prototypes included
        CHECK(selection.OnDemandOwners.size() == 2);
        CHECK(selection.OnDemandOwners.contains({"Item", "WallProto"}));

        // An installed resource takes along the dependency it shares with an on-demand one
        usage.AddReference("Shared.png", "Sign", sign);
        rules.OnDemandReferences = {"Item.PicMap", "Item.PicInv", "Map"};
        CHECK(usage.Select(rules, available, dependencies).OnDemand == set<string> {"Art/Wall.fofrm", "Art/Wall.png", "Maps/Town.fomap-bin-client"});
    }
    SECTION("ExceptionsKeepTheirResourcesInstalled")
    {
        rules.OnDemandReferences = {"Item.PicMap", "Map", "!Item:SignProto.PicMap"};
        CHECK(usage.Select(rules, available, dependencies).OnDemand == set<string> {"Art/Wall.fofrm", "Art/Wall.png", "Maps/Town.fomap-bin-client"});

        // An excepted map keeps its data and all that is placed on it
        rules.OnDemandReferences = {"Item.PicMap", "Map", "!Map:Town"};
        CHECK(usage.Select(rules, available, dependencies).OnDemand == set<string> {"Art/Sign.png"});

        rules.OnDemandReferences = {"Item.PicMap", "Map:Town"};
        CHECK(usage.Select(rules, available, dependencies).OnDemand.contains("Maps/Town.fomap-bin-client"));

        rules.OnDemandReferences = {"Item.PicMap", "Map", "!Map:Twon"};
        CHECK_THROWS_WITH(usage.Select(rules, available, dependencies), Catch::Matchers::ContainsSubstring("!Map:Twon"));

        // The prototype of the map is a part of it as well
        usage.RegisterOutput("Art", "Poster.png", "Image", BakingOutputKind::Resource);
        usage.AddReference("Poster.png", "Poster", {.Type = "Map", .Id = "Town", .Property = "Poster"});
        rules.OnDemandReferences = {"Item.PicMap", "Map", "Map.Poster"};
        CHECK(usage.Select(rules, available, dependencies).OnDemand.contains("Art/Poster.png"));
        rules.OnDemandReferences.emplace_back("!Map:Town");
        CHECK(usage.Select(rules, available, dependencies).OnDemand == set<string> {"Art/Sign.png"});
    }
    SECTION("NothingIsLeftOutByDefault")
    {
        ResourceSelection selection {usage.Select({.FilterResources = true}, available, dependencies)};
        CHECK(selection.OnDemand.empty());
        CHECK(nlohmann::json::parse(MakeResourceUsageManifest(selection, "build", "config")).at("OnDemand").empty());
    }
    SECTION("UnusedRuleIsAnError")
    {
        rules.OnDemandReferences.emplace_back("Item.PicMpa");
        CHECK_THROWS_WITH(usage.Select(rules, available, dependencies), Catch::Matchers::ContainsSubstring("Item.PicMpa"));
    }
    SECTION("MalformedRulesAreErrors")
    {
        for (string_view reference : {"", "!", "Item", "Item:Id", "Item.", ".PicMap", "Item:.PicMap", ":Id.PicMap", "Map:", "!!Map"}) {
            rules.OnDemandReferences = {string {reference}};
            CHECK_THROWS(VerifyResourceSelectionRules(rules));
        }

        rules.OnDemandReferences = {"Item.Container.Sound", "Item:Box.Container.Sound", "Map", "!Map:Town", "!Item:Box.PicMap"};
        CHECK_NOTHROW(VerifyResourceSelectionRules(rules));
        rules.FilterResources = false;
        CHECK_THROWS(VerifyResourceSelectionRules(rules));
        rules.FilterResources = true;
        rules.OnDemandOwners = {};
        CHECK_THROWS(VerifyResourceSelectionRules(rules));
        CHECK_THROWS(VerifyResourceSelectionRules({.FilterResources = true, .OnDemandPacks = {"Art"}, .OnDemandOwners = {"Map"}}));
        CHECK_THROWS(VerifyResourceSelectionRules({.FilterResources = true, .OnDemandReferences = {"Item.PicMap"}, .OnDemandOwners = {"Map"}}));
    }
}

TEST_CASE("ResourceUsageOwnersKeepOnlyCurrentEffectPasses")
{
    BakerTests::TestRig rig {};
    rig.AddSourceFile("Effects/Test.fofx", "[Effect]\nPasses = 1\n");
    rig.AddBakedFile("Effects/Test.fofx-1-info", "current");
    rig.AddBakedFile("Effects/Test.fofx-1-vert-glsl", "current");
    rig.AddBakedFile("Effects/Test.fofx-2-info", "stale");
    EffectBaker effects {rig.MakeContext("Effects")};

    const BaseBaker& effect_dependencies {effects};
    CHECK(effect_dependencies.CollectResourceDependencies(rig.GetAllSourceFiles(), "Effects/Test.fofx") == vector<string> {"Effects/Test.fofx-1-info", "Effects/Test.fofx-1-vert-glsl"});
}

FO_END_NAMESPACE
