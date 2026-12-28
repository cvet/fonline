// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "Test_BakerHelpers.h"

#include "DataSerialization.h"

#include "MetadataBaker.h"
#include "MetadataRegistration.h"
#include "PropertiesSerializer.h"

FO_BEGIN_NAMESPACE

static auto ReadMetadataTags(const vector<uint8_t>& output) -> map<string, vector<vector<string>>>
{
    data_reader reader {output};
    REQUIRE(reader.read<uint32_t>() == METADATA_FILE_MAGIC);
    REQUIRE(reader.read<uint16_t>() == METADATA_FILE_VERSION);
    uint16_t version_size {reader.read<uint16_t>()};
    (void)reader.read_string_view(version_size);
    uint16_t tag_count {reader.read<uint16_t>()};
    auto read_string {[&reader](uint16_t size) -> string {
        string value {};
        value.resize(size);
        reader.read_string_bytes(value);
        return value;
    }};

    map<string, vector<vector<string>>> tags {};

    for (uint16_t i {0}; i < tag_count; i++) {
        uint16_t tag_name_len {reader.read<uint16_t>()};
        string tag_name {read_string(tag_name_len)};
        uint32_t tag_value_count {reader.read<uint32_t>()};

        for (uint32_t j {0}; j < tag_value_count; j++) {
            uint32_t value_parts_count {reader.read<uint32_t>()};
            vector<string> value_parts {};
            value_parts.reserve(value_parts_count);

            for (uint32_t k {0}; k < value_parts_count; k++) {
                uint16_t part_len {reader.read<uint16_t>()};
                value_parts.emplace_back(read_string(part_len));
            }

            tags[tag_name].emplace_back(std::move(value_parts));
        }
    }

    reader.verify_end();
    return tags;
}

static auto ReadGameRecords(const map<string, vector<vector<string>>>& tags, string_view section, size_t holder_index) -> vector<vector<string>>
{
    vector<vector<string>> records {};
    std::ranges::copy_if(tags.at(string(section)), std::back_inserter(records), [holder_index](const auto& record) { return record[holder_index] == "Game"; });
    return records;
}

static auto ContainsText(const vector<uint8_t>& data, string_view text) -> bool
{
    return !std::ranges::search(data, text, {}, [](uint8_t byte) { return static_cast<char>(byte); }).empty();
}

#if FO_ANGELSCRIPT_SCRIPTING
static void ExpectMetadataBakerError(string_view script, string_view message)
{
    BakerTests::TestRig local_rig {};
    local_rig.AddSourceFile("Scripts/BrokenMetadata.fos", string(script));

    MetadataBaker baker {local_rig.MakeContext()};
    REQUIRE_THROWS_WITH(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring(std::string(message)));
}
#endif

TEST_CASE("MetadataBaker")
{
#if FO_ANGELSCRIPT_SCRIPTING
    using namespace BakerTests;

    TestRig rig {};
    auto bakers {MakeRequestedBakers({string(MetadataBaker::NAME)}, rig)};
    auto skip_baked_header {[](data_reader& reader) {
        ignore_unused(reader.read<uint32_t>());
        ignore_unused(reader.read<uint16_t>());
        auto version_size {reader.read<uint16_t>()};
        ignore_unused(reader.read_string_view(version_size));
    }};

    auto read_baked_header {[](const vector<uint8_t>& output) {
        data_reader reader {output};
        CHECK(reader.read<uint32_t>() == METADATA_FILE_MAGIC);
        CHECK(reader.read<uint16_t>() == METADATA_FILE_VERSION);
        auto version_size {reader.read<uint16_t>()};
        string version {};
        version.resize(version_size);
        reader.read_string_bytes(version);
        return version;
    }};

    auto read_baked_tags {[](const vector<uint8_t>& output) { return ReadMetadataTags(output); }};

    REQUIRE(bakers.size() == 1);
    CHECK(bakers.front()->GetName() == MetadataBaker::NAME);
    CHECK(bakers.front()->GetOrder() == 1);
    CHECK_NOTHROW(bakers.front()->BakeFiles(TestRig::MakeEmptyFiles(), "skip.bin"));

    SECTION("serializes metadata tags from managed scripts")
    {
        ConfigFile config {"ManagedMetadata.ServerFlag = true\nManagedMetadata.ClientFlag = false\n"};
        rig.Settings.ApplyConfigFile(config, "");
        rig.AddSourceFile("Scripts/TestManagedMetadata.cs", R"(
namespace TestManagedMetadata
{
///@ Setting Server bool ManagedMetadata.ServerFlag
///@ Setting Client bool ManagedMetadata.ClientFlag
///@ Enum ManagedMetadataKind ServerEntry
///@ Enum ManagedMetadataKind MapperEntry
///@ RefType Common ManagedMetadataSnapshot
///@ Property ManagedMetadataSnapshot Common int32 Value
///@ FixedType Mapper ManagedMetadataMarker
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        REQUIRE(rig.Outputs.contains("TestPack.fometa-server"));
        REQUIRE(rig.Outputs.contains("TestPack.fometa-client"));
        REQUIRE(rig.Outputs.contains("TestPack.fometa-mapper"));

        const auto server_tags {read_baked_tags(rig.Outputs.at("TestPack.fometa-server"))};
        const auto client_tags {read_baked_tags(rig.Outputs.at("TestPack.fometa-client"))};
        const auto mapper_tags {read_baked_tags(rig.Outputs.at("TestPack.fometa-mapper"))};

        REQUIRE(server_tags.contains("Setting"));
        REQUIRE(client_tags.contains("Setting"));

        REQUIRE(rig.Settings.FindSettingValue("ManagedMetadata.ServerFlag"));
        REQUIRE(rig.Settings.FindSettingValue("ManagedMetadata.ClientFlag"));
        CHECK(std::ranges::count(server_tags.at("Setting"), vector<string> {"ManagedMetadata.ServerFlag", "bool"}) == 1);
        CHECK(std::ranges::count(client_tags.at("Setting"), vector<string> {"ManagedMetadata.ClientFlag", "bool"}) == 1);
        CHECK((!mapper_tags.contains("Setting") || mapper_tags.at("Setting").empty()));

        REQUIRE(server_tags.contains("Enum"));
        CHECK(std::ranges::count(server_tags.at("Enum"), vector<string> {"ManagedMetadataKind", "uint8", "ServerEntry", "0", "MapperEntry", "1"}) == 1);

        REQUIRE(client_tags.contains("RefType"));
        CHECK(std::ranges::count(client_tags.at("RefType"), vector<string> {"ManagedMetadataSnapshot", "Value", "int32", "0"}) == 1);

        REQUIRE(mapper_tags.contains("FixedType"));
        CHECK(std::ranges::count(mapper_tags.at("FixedType"), vector<string> {"ManagedMetadataMarker"}) == 1);
    }

    SECTION("skips non metadata targets before parsing scripts")
    {
        rig.AddSourceFile("Scripts/Broken.fos", "///@ Unknown Tag");

        MetadataBaker baker {rig.MakeContext()};
        CHECK_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), "metadata.bin"));
        CHECK(rig.Outputs.empty());
    }

    SECTION("ignores non script inputs")
    {
        rig.AddSourceFile("Docs/Notes.txt", "///@ Enum Ignored Value = 1");

        MetadataBaker baker {rig.MakeContext()};
        CHECK_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        CHECK(rig.Outputs.empty());
    }

    SECTION("uses bake checker per side with newest script write time")
    {
        rig.AddSourceFile("Scripts/01_Enum.fos", "///@ Enum CoverageSide First = 1", 11);
        rig.AddSourceFile("Scripts/02_Enum.fos", "///@ Enum CoverageSide Second = 2", 42);

        vector<pair<string, uint64_t>> checks {};
        MetadataBaker baker {rig.MakeContext("MetaPack", [&checks](string_view path, uint64_t write_time) {
            checks.emplace_back(string(path), write_time);
            return path.ends_with(".fometa-client");
        })};

        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

        REQUIRE(checks.size() == 3);
        CHECK(checks[0] == pair<string, uint64_t> {"MetaPack.fometa-server", 42});
        CHECK(checks[1] == pair<string, uint64_t> {"MetaPack.fometa-client", 42});
        CHECK(checks[2] == pair<string, uint64_t> {"MetaPack.fometa-mapper", 42});
        REQUIRE(rig.Outputs.size() == 1);
        REQUIRE(rig.Outputs.contains("MetaPack.fometa-client"));

        auto tags {read_baked_tags(rig.Outputs.at("MetaPack.fometa-client"))};
        auto enum_it {tags.find("Enum")};

        REQUIRE(enum_it != tags.end());
        CHECK(std::ranges::count(enum_it->second, vector<string> {"CoverageSide", "uint8", "First", "1", "Second", "2"}) == 1);
    }

    SECTION("uses the applied config write time for setting declarations")
    {
        string temp_dir {fs::path_to_string(std::filesystem::temp_directory_path() / std::format("metadata_setting_config_{}", std::chrono::steady_clock::now().time_since_epoch().count()))};
        REQUIRE(fs::create_directories(temp_dir));
        string config_path {strex(temp_dir).combine_path("Test.fomain").str()};
        REQUIRE(fs::write_file(config_path, "Coverage.Enabled = true\n"));

        TestRig configured_rig {"Test.fomain", temp_dir};
        configured_rig.AddSourceFile("Scripts/TestSetting.fos", "///@ Setting Client bool Coverage.Enabled", 1);

        vector<uint64_t> checked_write_times {};
        MetadataBaker baker {configured_rig.MakeContext("MetaPack", [&checked_write_times](string_view, uint64_t write_time) {
            checked_write_times.emplace_back(write_time);
            return false;
        })};

        REQUIRE_NOTHROW(baker.BakeFiles(configured_rig.GetAllSourceFiles(), ""));
        REQUIRE(checked_write_times.size() == 3);
        CHECK(std::ranges::all_of(checked_write_times, [&](uint64_t write_time) { return write_time == fs::last_write_time(config_path); }));
        CHECK(fs::remove_dir_tree(temp_dir));
    }

    SECTION("returns without output when bake checker rejects every side")
    {
        rig.AddSourceFile("Scripts/TestEnum.fos", "///@ Enum CoverageDisabled Value = 1", 7);

        vector<pair<string, uint64_t>> checks {};
        MetadataBaker baker {rig.MakeContext("MetaPack", [&checks](string_view path, uint64_t write_time) {
            checks.emplace_back(string(path), write_time);
            return false;
        })};

        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

        REQUIRE(checks.size() == 3);
        CHECK(checks[0] == pair<string, uint64_t> {"MetaPack.fometa-server", 7});
        CHECK(checks[1] == pair<string, uint64_t> {"MetaPack.fometa-client", 7});
        CHECK(checks[2] == pair<string, uint64_t> {"MetaPack.fometa-mapper", 7});
        CHECK(rig.Outputs.empty());
    }

    SECTION("writes one metadata version shared by every target")
    {
        rig.AddSourceFile("Scripts/TestMetadataVersion.fos", R"(
namespace TestMetadataVersion
{
///@ Property Critter Server int32 LayoutValue Mutable
///@ Property Critter Common bool LayoutFlag Mutable PublicSync
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

        auto read_metadata_version {[&](string_view target) -> string {
            string output_name {strex("TestPack.fometa-{}", target).str()};
            REQUIRE(rig.Outputs.contains(output_name));

            return read_baked_header(rig.Outputs.at(output_name));
        }};

        // Client and server resolve wire property indices through their own metadata, so a target-dependent
        // version would leave the mismatch it exists to catch undetectable
        string client_version {read_metadata_version("client")};
        CHECK_FALSE(client_version.empty());
        CHECK(read_metadata_version("server") == client_version);
        CHECK(read_metadata_version("mapper") == client_version);

        auto bake_version_of {[&](string_view script) -> string {
            TestRig changed_rig {};
            changed_rig.AddSourceFile("Scripts/TestMetadataVersion.fos", string(script));

            MetadataBaker changed_baker {changed_rig.MakeContext()};
            REQUIRE_NOTHROW(changed_baker.BakeFiles(changed_rig.GetAllSourceFiles(), ""));
            REQUIRE(changed_rig.Outputs.contains("TestPack.fometa-client"));

            return read_baked_header(changed_rig.Outputs.at("TestPack.fometa-client"));
        }};

        // Inserting a property shifts every reg index below it, which is exactly the desync being versioned
        CHECK(bake_version_of(R"(
namespace TestMetadataVersion
{
///@ Property Critter Server int32 LayoutValue Mutable
///@ Property Critter Server int32 LayoutExtra Mutable
///@ Property Critter Common bool LayoutFlag Mutable PublicSync
}
)") != client_version);

        // Every tag kind takes part, not only the ones that shape the property table: metadata that differs in
        // any way came from another bake, and that is what the version has to catch
        CHECK(bake_version_of(R"(
namespace TestMetadataVersion
{
///@ Property Critter Server int32 LayoutValue Mutable
///@ Property Critter Common bool LayoutFlag Mutable PublicSync
///@ Enum CoverageMood Calm = 1
}
)") != client_version);
    }

    SECTION("keeps the metadata version apart when a token repeats the tag name")
    {
        auto bake_version_of {[&](string_view script) -> string {
            TestRig local_rig {};
            local_rig.AddSourceFile("Scripts/TestMetadataVersionCollision.fos", string(script));

            MetadataBaker baker {local_rig.MakeContext()};
            REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));
            REQUIRE(local_rig.Outputs.contains("TestPack.fometa-client"));

            return read_baked_header(local_rig.Outputs.at("TestPack.fometa-client"));
        }};

        // Two tags versus one tag whose trailing tokens spell out the second one. ParseEnum reads the first entry
        // and ignores the tail, so these are genuinely different metadata, and the version has to say so
        string two_tags {bake_version_of(R"(
namespace TestMetadataVersionCollision
{
///@ Enum CoverageAlpha Key = 1
///@ Enum CoverageBeta Key = 2
}
)")};
        string one_tag {bake_version_of(R"(
namespace TestMetadataVersionCollision
{
///@ Enum CoverageAlpha Key = 1 Enum CoverageBeta Key = 2
}
)")};

        CHECK_FALSE(two_tags.empty());
        CHECK(two_tags != one_tag);
    }

    SECTION("parses continued tags and strips trailing comments")
    {
        rig.AddSourceFile("Scripts/TestContinuation.fos",
            R"(
namespace TestContinuation
{
///@ Enum ContinuedCoverage )"
            "\\\n"
            R"(Value = 5 // trailing comment
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        REQUIRE(rig.Outputs.contains("TestPack.fometa-client"));

        auto tags {read_baked_tags(rig.Outputs.at("TestPack.fometa-client"))};
        auto enum_it {tags.find("Enum")};

        REQUIRE(enum_it != tags.end());
        CHECK(std::ranges::count(enum_it->second, vector<string> {"ContinuedCoverage", "uint8", "Value", "5"}) == 1);
    }

    SECTION("serializes enum value edges")
    {
        rig.AddSourceFile("Scripts/TestEnumEdges.fos", R"(
namespace TestEnumEdges
{
///@ Enum CoverageSigned Negative = - 2
///@ Enum CoverageSigned Auto
///@ Enum CoverageUint8 High = 255
///@ Enum CoverageUint16 Wide = 256
///@ Enum CoverageInt32 Wide = 65536
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        REQUIRE(rig.Outputs.contains("TestPack.fometa-client"));

        auto tags {read_baked_tags(rig.Outputs.at("TestPack.fometa-client"))};
        auto enum_it {tags.find("Enum")};

        REQUIRE(enum_it != tags.end());
        CHECK(std::ranges::count(enum_it->second, vector<string> {"CoverageSigned", "int32", "Negative", "-2", "Auto", "0"}) == 1);
        CHECK(std::ranges::count(enum_it->second, vector<string> {"CoverageUint8", "uint8", "High", "255"}) == 1);
        CHECK(std::ranges::count(enum_it->second, vector<string> {"CoverageUint16", "uint16", "Wide", "256"}) == 1);
        CHECK(std::ranges::count(enum_it->second, vector<string> {"CoverageInt32", "int32", "Wide", "65536"}) == 1);
    }

    SECTION("extends engine enums and rejects engine enum collisions")
    {
        rig.AddSourceFile("Scripts/TestEngineEnumEdges.fos", R"(
namespace TestEngineEnumEdges
{
///@ Enum CritterProperty MetadataBakerCoverageExtra
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        REQUIRE(rig.Outputs.contains("TestPack.fometa-server"));

        auto tags {read_baked_tags(rig.Outputs.at("TestPack.fometa-server"))};
        auto enum_it {tags.find("Enum")};

        REQUIRE(enum_it != tags.end());
        CHECK(std::ranges::any_of(enum_it->second, [](const vector<string>& entry) { return entry.size() == 4 && entry[0] == "CritterProperty" && entry[1].empty() && entry[2] == "MetadataBakerCoverageExtra"; }));

        vector<pair<string_view, string_view>> cases {
            {"///@ Enum CritterProperty None", "cannot override engine enum value"},
            {"///@ Enum CritterProperty MetadataBakerCoverageCollision = 0", "duplicate enum value in engine enum"},
        };

        for (const auto& [script, message] : cases) {
            ExpectMetadataBakerError(script, message);
        }
    }

    SECTION("rejects invalid enum declarations")
    {
        vector<pair<string_view, string_view>> cases {
            {"///@ Enum BadOnly", "insufficient parameters"},
            {"///@ Enum Bad Entry\n///@ Enum Bad Entry", "duplicate enum entry"},
            {"///@ Enum Bad Entry =", "expected value after '='"},
            {"///@ Enum Bad Entry = word", "expected number after '='"},
            {"///@ Enum Bad Entry = - word", "expected number after '-'"},
            {"///@ Enum Bad Entry = 2147483648", "enum value out of int32 range"},
            {"///@ Enum Bad First = 1\n///@ Enum Bad Second = 1", "duplicate enum value"},
        };

        for (const auto& [script, message] : cases) {
            ExpectMetadataBakerError(script, message);
        }
    }

    SECTION("rejects invalid entity declarations")
    {
        vector<pair<string_view, string_view>> cases {
            {"///@ Entity Server", "insufficient parameters"},
            {"///@ Entity Server ProtoBad", "entity name cannot start with 'Proto'"},
            {"///@ Entity Server AbstractBad", "entity name cannot start with 'Abstract'"},
            {"///@ Entity Server StaticBad", "entity name cannot start with 'Static'"},
            {"///@ Entity Server CoverageEntity\n///@ Entity Server CoverageEntity", "duplicate entity type"},
            {"///@ Entity Server int32", "entity name conflict with another type"},
            {"///@ Enum CoverageEntityProperty Entry\n///@ Entity Server CoverageEntity", "property enum conflict with another type"},
        };

        for (const auto& [script, message] : cases) {
            ExpectMetadataBakerError(script, message);
        }
    }

    SECTION("serializes value type layouts")
    {
        rig.AddSourceFile("Scripts/TestValueType.fos", R"(
namespace TestValueType
{
///@ ValueType Common CoverageValue Layout = hstring - Label + int32 - Count + bool - Enabled + bool - Visible + int16 - Order
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        REQUIRE(rig.Outputs.contains("TestPack.fometa-client"));

        auto tags {read_baked_tags(rig.Outputs.at("TestPack.fometa-client"))};
        auto value_type_it {tags.find("ValueType")};

        REQUIRE(value_type_it != tags.end());
        CHECK(std::ranges::count(value_type_it->second, vector<string> {"CoverageValue", "Label", "hstring", "Count", "int32", "Enabled", "bool", "Visible", "bool", "Order", "int16"}) == 1);

        EngineMetadata meta {[] { }};
        meta.RegisterSide(EngineSideKind::ClientSide);
        REQUIRE_NOTHROW(RegisterDynamicMetadata(&meta, rig.Outputs.at("TestPack.fometa-client")));
        CHECK(meta.GetBaseType("CoverageValue").IsComplexStruct);
    }

    SECTION("rejects invalid value type declarations")
    {
        vector<pair<string_view, string_view>> cases {
            {"///@ ValueType Common Bad Layout =", "insufficient parameters"},
            {"///@ ValueType Mapper Bad Layout = int32 - Value", "invalid target"},
            {"///@ ValueType Common Bad Wrong = int32 - Value", "expected 'Layout ='"},
            {"///@ ValueType Common Bad Layout = int32 - Value\n///@ ValueType Common Bad Layout = bool - Flag", "duplicate type name"},
            {"///@ ValueType Common Bad Layout = - Value + bool - Flag", "expected 'type-field' layout entry"},
            {"///@ ValueType Common Bad Layout = MissingType - Value", "cannot resolve field type"},
            {"///@ ValueType Common Bad Layout = int32 Extra - Value", "invalid field type"},
            {"///@ ValueType Common Bad Layout = int32[] - Values", "field type must be a plain value"},
            {"///@ Entity Common TargetEntity\n///@ ValueType Common Bad Layout = TargetEntity - Value", "unsupported field type"},
            {"///@ ValueType Common Bad Layout = int32 -", "insufficient parameters"},
            {"///@ ValueType Common Bad Layout = int32 - ,", "invalid field name"},
            {"///@ ValueType Common Bad Layout = int32 - Value + bool - Value", "duplicate field name"},
            {"///@ ValueType Common Bad Layout = int32 - Count bool - Enabled", "expected '+' between layout entries"},
        };

        for (const auto& [script, message] : cases) {
            ExpectMetadataBakerError(script, message);
        }
    }

    SECTION("serializes entity flags and holder entries")
    {
        rig.AddSourceFile("Scripts/TestEntityFlagsAndHolders.fos", R"(
namespace TestEntityFlagsAndHolders
{
///@ Entity Common CoverageHolder Global HasProtos HasStatics HasAbstract
///@ Entity Server CoverageTarget
///@ EntityHolder Server CoverageHolder CoverageTarget Items Persistent
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        REQUIRE(rig.Outputs.contains("TestPack.fometa-server"));

        auto tags {read_baked_tags(rig.Outputs.at("TestPack.fometa-server"))};
        auto entity_it {tags.find("Entity")};
        auto holder_it {tags.find("EntityHolder")};

        REQUIRE(entity_it != tags.end());
        CHECK(std::ranges::count(entity_it->second, vector<string> {"CoverageHolder", "Global", "HasProtos", "HasStatics", "HasAbstract"}) == 1);
        CHECK(std::ranges::count(entity_it->second, vector<string> {"CoverageTarget"}) == 1);

        REQUIRE(holder_it != tags.end());
        CHECK(std::ranges::count(holder_it->second, vector<string> {"Server", "CoverageHolder", "CoverageTarget", "Items", "Persistent"}) == 1);
    }

    SECTION("serializes off-target entity holder stubs")
    {
        rig.AddSourceFile("Scripts/TestOffTargetMetadataStubs.fos", R"(
namespace TestOffTargetMetadataStubs
{
///@ Entity Client ClientHeld
///@ FixedType Client ClientFixed
///@ ValueType Client ClientSnapshot Layout = int32 - Value
///@ EntityHolder Client Critter ClientHeld ClientEntries PublicSync
///@ Property ClientHeld Client int32 Ignored
///@ Property ClientFixed Client int32 IgnoredFixed
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        REQUIRE(rig.Outputs.contains("TestPack.fometa-server"));

        auto tags {read_baked_tags(rig.Outputs.at("TestPack.fometa-server"))};
        auto holder_it {tags.find("EntityHolder")};

        REQUIRE(holder_it != tags.end());
        CHECK(std::ranges::count(holder_it->second, vector<string> {"Stub", "Critter", "", "ClientEntries", "PublicSync"}) == 1);

        auto entity_it {tags.find("Entity")};
        if (entity_it != tags.end()) {
            CHECK(std::ranges::none_of(entity_it->second, [](const vector<string>& entry) { return !entry.empty() && entry.front() == "ClientHeld"; }));
        }

        auto fixed_type_it {tags.find("FixedType")};
        if (fixed_type_it != tags.end()) {
            CHECK(std::ranges::none_of(fixed_type_it->second, [](const vector<string>& entry) { return !entry.empty() && entry.front() == "ClientFixed"; }));
        }
    }

    SECTION("rejects invalid entity holder declarations")
    {
        vector<pair<string_view, string_view>> cases {
            {"///@ EntityHolder Server Holder Target", "insufficient parameters"},
            {"///@ EntityHolder Server MissingHolder MissingTarget Entry", "unknown holder entity type"},
            {R"(
///@ Entity Server Holder
///@ Entity Server Target
///@ EntityHolder Server Holder Target Entry OwnerSync
)",
                "sync flags cannot be used with Server target"},
            {R"(
///@ Entity Server Holder
///@ EntityHolder Server Holder MissingTarget Entry
)",
                "unknown target entity type"},
            {R"(
///@ Entity Common Holder
///@ Entity Common Target
///@ EntityHolder Common Holder Target Entry OwnerSync PublicSync
)",
                "sync flags invalid mixture"},
            {R"(
///@ Entity Common Holder
///@ Entity Common Target
///@ EntityHolder Common Holder Target Entry
)",
                "Common target requires sync flag"},
            {"///@ EntityHolder Server Critter Item Entries", "cannot hold exported entity type"},
        };

        for (const auto& [script, message] : cases) {
            ExpectMetadataBakerError(script, message);
        }
    }

    SECTION("rejects invalid fixed type declarations")
    {
        vector<pair<string_view, string_view>> cases {
            {"///@ FixedType Server", "insufficient parameters"},
            {"///@ FixedType Server CoverageFixed ExtraFlag", "flags are not supported"},
            {"///@ FixedType Server CoverageFixed\n///@ FixedType Server CoverageFixed", "duplicate fixed type"},
            {"///@ FixedType Server int32", "type name conflict with another type"},
            {"///@ Enum CoverageFixedProperty Entry\n///@ FixedType Server CoverageFixed", "property enum conflict with another type"},
        };

        for (const auto& [script, message] : cases) {
            ExpectMetadataBakerError(script, message);
        }
    }

    SECTION("reports empty and unknown codegen tags")
    {
        {
            TestRig local_rig {};
            local_rig.AddSourceFile("Scripts/EmptyTag.fos", "///@ // comment only");

            MetadataBaker baker {local_rig.MakeContext()};
            REQUIRE_THROWS_WITH(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("empty tag"));
        }

        {
            TestRig local_rig {};
            local_rig.AddSourceFile("Scripts/UnknownTag.fos", "///@ Unknown Tag");

            MetadataBaker baker {local_rig.MakeContext()};
            REQUIRE_THROWS_WITH(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("unknown tag name"));
        }
    }

    SECTION("aggregates async metadata errors when sync mode is disabled")
    {
        TestRig local_rig {};
        local_rig.AddSourceFile("Scripts/BrokenAsync.fos", "///@ Unknown Tag");

        auto context {local_rig.MakeContext()};
        context->SetForceSyncMode(false);

        MetadataBaker baker {context};
        REQUIRE_THROWS_WITH(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Errors during preparing of metadata"));
    }

    SECTION("resolves setting groups and serializes their names and types")
    {
        ConfigFile config {"Project.DebugBuild = true\nProject.DebugFlag = false\n"};
        rig.Settings.ApplyConfigFile(config, "");
        rig.AddSourceFile("Scripts/TestSettings.fos", R"(
namespace TestSettings
{
#if CLIENT
///@ Setting Client bool Project.DebugBuild
///@ Setting Client bool Project . DebugBuild
///@ Setting Client bool Project.DebugFlag
#endif
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        REQUIRE(rig.Outputs.contains("TestPack.fometa-client"));

        const auto& output {rig.Outputs.at("TestPack.fometa-client")};
        data_reader reader {output};
        skip_baked_header(reader);
        auto tag_count {reader.read<uint16_t>()};
        auto read_string {[&reader](uint16_t size) -> string {
            string value {};
            value.resize(size);
            reader.read_string_bytes(value);
            return value;
        }};

        vector<vector<string>> settings_entries {};

        for (uint16_t i {0}; i < tag_count; i++) {
            auto tag_name_len {reader.read<uint16_t>()};
            string tag_name {read_string(tag_name_len)};
            auto tag_value_count {reader.read<uint32_t>()};

            for (uint32_t j {0}; j < tag_value_count; j++) {
                auto value_parts_count {reader.read<uint32_t>()};
                vector<string> value_parts {};
                value_parts.reserve(value_parts_count);

                for (uint32_t k {0}; k < value_parts_count; k++) {
                    auto part_len {reader.read<uint16_t>()};
                    value_parts.emplace_back(read_string(part_len));
                }

                if (tag_name == "Setting") {
                    settings_entries.emplace_back(std::move(value_parts));
                }
            }
        }

        reader.verify_end();

        REQUIRE(rig.Settings.FindSettingValue("Project.DebugBuild"));
        REQUIRE(rig.Settings.FindSettingValue("Project.DebugFlag"));
        CHECK(std::ranges::all_of(settings_entries, [](const vector<string>& entry) { return entry.size() == 2; }));
        CHECK(std::ranges::count(settings_entries, vector<string> {"Project.DebugBuild", "bool"}) == 2);
        CHECK(std::ranges::count(settings_entries, vector<string> {"Project.DebugFlag", "bool"}) == 1);
    }

    SECTION("rejects a setting declaration that names no group")
    {
        // The group is part of the name; guessing it from a bare one is what made a short name global
        ExpectMetadataBakerError("///@ Setting Client bool DebugBuild", "expected the Group.Name form");
    }

    SECTION("rejects setting declarations without a configured value")
    {
        ExpectMetadataBakerError("///@ Setting Client bool Missing.Value", "setting has no configured value");
    }

    SECTION("serializes setting names and registers their types")
    {
        ConfigFile bake_config {"Common.GameName = MetadataGame\n"};
        rig.Settings.ApplyConfigFile(bake_config, "");
        rig.Settings.SetCustomSetting("Daylight.SunriseMinute", any_t(string("540")));
        rig.AddSourceFile("Scripts/TestSettingValue.fos", "///@ Setting Common string Common.GameName\n///@ Setting Client int32 Daylight.SunriseMinute");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        REQUIRE(rig.Outputs.contains("TestPack.fometa-client"));

        const auto& output {rig.Outputs.at("TestPack.fometa-client")};
        auto tags {read_baked_tags(output)};
        auto setting_it {tags.find("Setting")};

        REQUIRE(setting_it != tags.end());
        CHECK(std::ranges::all_of(setting_it->second, [](const vector<string>& entry) { return entry.size() == 2; }));
        CHECK(std::ranges::count(setting_it->second, vector<string> {"Common.GameName", "string"}) == 1);
        CHECK(std::ranges::count(setting_it->second, vector<string> {"Daylight.SunriseMinute", "int32"}) == 1);

        EngineMetadata meta {[] { }};
        meta.RegisterSide(EngineSideKind::ClientSide);
        REQUIRE_NOTHROW(RegisterDynamicMetadata(&meta, output));
        REQUIRE(meta.GetGameSettings().size() == 2);
        CHECK(meta.GetGameSettings().contains("Common.GameName"));
        CHECK(meta.GetGameSettings().contains("Daylight.SunriseMinute"));
        CHECK(meta.GetGameSetting("Common.GameName").Name == "string");
        CHECK(meta.GetGameSetting("Daylight.SunriseMinute").Name == "int32");
    }

    SECTION("refuses a pack written in an older file layout")
    {
        // Version 5 stored an initial value in every Setting record, and a token layout change leaves the
        // metadata version untouched, so only the file layout version can stop such a pack from being read
        constexpr uint16_t value_carrying_layout {5};
        STATIC_REQUIRE(METADATA_FILE_VERSION > value_carrying_layout);

        vector<uint8_t> outdated_metadata {};
        auto writer {data_writer(outdated_metadata)};
        writer.write<uint32_t>(METADATA_FILE_MAGIC);
        writer.write<uint16_t>(value_carrying_layout);
        writer.write<uint16_t>(numeric_cast<uint16_t>(TEST_METADATA_VERSION.length()));
        writer.write_string_bytes(TEST_METADATA_VERSION);
        writer.write<uint16_t>(const_numeric_cast<uint16_t>(1));
        writer.write<uint16_t>(numeric_cast<uint16_t>(METADATA_SETTING_SECTION.length()));
        writer.write_string_bytes(METADATA_SETTING_SECTION);
        writer.write<uint32_t>(const_numeric_cast<uint32_t>(1));
        writer.write<uint32_t>(const_numeric_cast<uint32_t>(3));

        for (string_view token : {string_view("Common.GameName"), string_view("string"), string_view("FOnline")}) {
            writer.write<uint16_t>(numeric_cast<uint16_t>(token.length()));
            writer.write_string_bytes(token);
        }

        CHECK_THROWS_WITH(ReadMetadataVersion(outdated_metadata), Catch::Matchers::ContainsSubstring("resources must be rebaked"));

        EngineMetadata outdated_meta {[] { }};
        outdated_meta.RegisterSide(EngineSideKind::ClientSide);
        CHECK_THROWS_AS(RegisterDynamicMetadata(&outdated_meta, outdated_metadata), MetadataOutdatedException);
    }

    SECTION("serializes events and remote calls")
    {
        ConfigFile config {"Coverage.LineCount = 32\n"};
        rig.Settings.ApplyConfigFile(config, "");
        rig.AddSourceFile("Scripts/TestEventsAndRemoteCalls.fos", R"(
namespace TestEventsAndRemoteCalls
{
///@ Setting Common int32 Coverage.LineCount
///@ Event Server Critter CoverageEvent ( )
///@ Event Server Critter CoverageEventArgs ( int32 amount , string? note )
///@ RemoteCall Server CoverageCall ( int32 amount , [MaxBytes 4096] string? note , [MaxCount Coverage.LineCount, Item.MaxBytes 256, MaxBytes ServerNetwork.MaxRemoteCallPayloadSize] string[] lines )
///@ RemoteCall Server CountedCoverage ( [MaxCount 4] int32[] counts )
///@ RemoteCall Server GroupedCoverage ( [Value.Item.MaxBytes 64, MaxCount 8, Key.MaxBytes 32, Value.MaxCount 4] string=>string[] groups )
///@ RemoteCall Client ClientCoverage ( string text , int32[] values )
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        REQUIRE(rig.Outputs.contains("TestPack.fometa-server"));

        auto tags {read_baked_tags(rig.Outputs.at("TestPack.fometa-server"))};
        auto event_it {tags.find("Event")};
        auto remote_call_it {tags.find("RemoteCall")};

        REQUIRE(event_it != tags.end());
        CHECK(std::ranges::count(event_it->second, vector<string> {"Critter", "CoverageEvent"}) == 1);
        CHECK(std::ranges::count(event_it->second, vector<string> {"Critter", "CoverageEventArgs", "int32", "", "amount", "string", "?", "note"}) == 1);

        REQUIRE(remote_call_it != tags.end());
        // Each argument lists the count of its limits, then selector and value pairs in the canonical selector order
        CHECK(std::ranges::count(remote_call_it->second, vector<string> {"CoverageCall", "TestEventsAndRemoteCalls.fos", "In", "int32", "", "amount", "0", "string", "?", "note", "1", "MaxBytes", "4096", "string [ ]", "", "lines", "3", "MaxBytes", "ServerNetwork.MaxRemoteCallPayloadSize", "MaxCount", "Coverage.LineCount", "Item.MaxBytes", "256"}) == 1);
        CHECK(std::ranges::count(remote_call_it->second, vector<string> {"CountedCoverage", "TestEventsAndRemoteCalls.fos", "In", "int32 [ ]", "", "counts", "1", "MaxCount", "4"}) == 1);
        CHECK(std::ranges::count(remote_call_it->second, vector<string> {"GroupedCoverage", "TestEventsAndRemoteCalls.fos", "In", "string = > string [ ]", "", "groups", "4", "MaxCount", "8", "Key.MaxBytes", "32", "Value.MaxCount", "4", "Value.Item.MaxBytes", "64"}) == 1);
        CHECK(std::ranges::count(remote_call_it->second, vector<string> {"ClientCoverage", "TestEventsAndRemoteCalls.fos", "Out", "string", "", "text", "0", "int32 [ ]", "", "values", "0"}) == 1);
    }

    SECTION("rejects invalid event declarations")
    {
        vector<pair<string_view, string_view>> cases {
            {"///@ Event Server Critter CoverageEvent", "insufficient parameters"},
            {"///@ Event Server MissingEntity CoverageEvent ( )", "invalid entity type"},
            {"///@ Event Server Critter CoverageEvent ) trailing", "expected '(' after event name"},
            {"///@ Event Server Critter CoverageEvent ( MissingType value )", "cannot resolve arg type"},
            {"///@ Event Server Critter CoverageEvent ( int32", "expected arg name after it's type"},
            {"///@ Event Server Critter CoverageEvent ( int32 value bool next )", "expected ')' or ',' after arg"},
            {"///@ Event Server Critter CoverageEvent ( ) trailing", "unexpected tokens after ')'"},
        };

        for (const auto& [script, message] : cases) {
            ExpectMetadataBakerError(script, message);
        }
    }

    SECTION("rejects invalid remote call declarations")
    {
        vector<pair<string_view, string_view>> cases {
            {"///@ RemoteCall Server CoverageCall", "insufficient parameters"},
            {"///@ RemoteCall Mapper CoverageCall ( )", "expected 'Server' or 'Client' as target"},
            {"///@ RemoteCall Server CoverageCall ) trailing", "expected '(' after remote call name"},
            {"///@ RemoteCall Server CoverageCall ( MissingType value )", "cannot resolve arg type"},
            {"///@ RemoteCall Server CoverageCall ( int32", "expected arg name after it's type"},
            {"///@ RemoteCall Server CoverageCall ( int32 value bool next )", "expected ')' or ',' after arg"},
            {"///@ RemoteCall Server CoverageCall ( string value ) MaxBytes 1", "declare limits per argument"},
            {"///@ RemoteCall Server CoverageCall ( [ MaxBytes ] string value )", "requires a positive integer or a Group.Name setting"},
            {"///@ RemoteCall Server CoverageCall ( [ MaxBytes -1 ] string value )", "requires a positive integer or a Group.Name setting"},
            {"///@ RemoteCall Server CoverageCall ( [ MaxBytes 1 string value )", "requires a positive integer or a Group.Name setting"},
            {"///@ RemoteCall Server CoverageCall ( [ MaxBytes 0 ] string value )", "must be positive"},
            {"///@ RemoteCall Server CoverageCall ( [ ] string value )", "unknown argument limit"},
            {"///@ RemoteCall Server CoverageCall ( [ UnknownLimit 1 ] string value )", "unknown argument limit"},
            {"///@ RemoteCall Server CoverageCall ( [ MaxCollectionSize 4 ] int32[] values )", "unknown argument limit"},
            {"///@ RemoteCall Server CoverageCall ( [ Item.MaxCount 4 ] string[] values )", "unknown argument limit"},
            {"///@ RemoteCall Server CoverageCall ( [ MaxBytes 1 , MaxBytes 2 ] string value )", "duplicate argument limit"},
            {"///@ RemoteCall Server CoverageCall ( [ MaxCount 1 , Item.MaxBytes 8 , MaxCount 2 ] string[] value )", "duplicate argument limit"},
            {"///@ RemoteCall Server CoverageCall ( [ MaxBytes 8 ] int32 value )", "names no value of variable size or collection"},
            {"///@ RemoteCall Server CoverageCall ( [ MaxCount 8 ] string value )", "names no value of variable size or collection"},
            {"///@ RemoteCall Server CoverageCall ( [ MaxCount 8 , Item.MaxBytes 8 ] int32[] values )", "names no value of variable size or collection"},
            {"///@ RemoteCall Server CoverageCall ( [ MaxCount 8 , Key.MaxBytes 8 ] string[] values )", "names no value of variable size or collection"},
            {"///@ RemoteCall Server CoverageCall ( [ MaxCount 8 , Value.Item.MaxBytes 8 ] string[] values )", "names no value of variable size or collection"},
            {"///@ RemoteCall Server CoverageCall ( [ MaxBytes Missing.Setting ] string value )", "unknown setting"},
            {"///@ RemoteCall Server CoverageCall ( [ MaxBytes ServerNetwork.DisableNetworking ] string value )", "must have an integer type"},
            {"///@ Setting Common bool Coverage.Flag\n///@ RemoteCall Server CoverageCall ( [ MaxBytes Coverage.Flag ] string value )", "must have an integer type"},
            {"///@ Setting Server int32 Coverage.Limit\n///@ RemoteCall Client CoverageCall ( [ MaxBytes Coverage.Limit ] string value )", "not available on the receiving side"},
            {"///@ RemoteCall Server CoverageCall ( int32 amount , string value )", "needs MaxCount on every collection level"},
            {"///@ RemoteCall Server CoverageCall ( int32[] values )", "needs MaxCount on every collection level"},
            {"///@ RemoteCall Server CoverageCall ( [ MaxBytes 64 ] int32[] values )", "needs MaxCount on every collection level"},
            {"///@ RemoteCall Server CoverageCall ( [ MaxCount 4 ] string[] values )", "needs MaxCount on every collection level"},
            {"///@ RemoteCall Server CoverageCall ( [ MaxCount 4 , MaxBytes 4096 ] string[] values )", "needs MaxCount on every collection level"},
            {"///@ RemoteCall Server CoverageCall ( [ MaxCount 4 , Key.MaxBytes 8 ] string=>int32[] groups )", "needs MaxCount on every collection level"},
        };

        for (const auto& [script, message] : cases) {
            ExpectMetadataBakerError(script, message);
        }
    }

    SECTION("rejects invalid setting declarations")
    {
        vector<pair<string_view, string_view>> cases {
            {"///@ Setting Server bool", "insufficient parameters"},
            {"///@ Setting Mapper bool Coverage.Setting", "expected 'Common', 'Server' or 'Client' as target"},
            {"///@ Setting Server MissingType Coverage.Setting", "invalid type"},
            {"///@ Setting Server Critter Coverage.Setting", "type must be primitive or enum or string or any"},
        };

        for (const auto& [script, message] : cases) {
            ExpectMetadataBakerError(script, message);
        }
    }

    SECTION("rejects malformed migration rules")
    {
        vector<pair<string_view, string_view>> cases {
            {"///@ MigrationRule Property Item Rename OnlyOneArg", "insufficient parameters"},
            {"///@ MigrationRule Property Item Rename . _", "insufficient parameters"},
            {"///@ MigrationRule Property Item Rename . Bad _", "malformed dotted name"},
            {"///@ MigrationRule Property Item Rename Bad Name _", "too many rule arguments"},
            {"///@ MigrationRule Property Item Rename Bad .", "malformed dotted name"},
            {"///@ MigrationRule Property Item Transform Identity Migrations:Rewrite", "too many rule arguments"},
            {"///@ MigrationRule Property Item Transform Identity Migrations:::Rewrite", "too many rule arguments"},
            {"///@ MigrationRule Property Item Transform Identity Migrations::", "too many rule arguments"},
            {"///@ MigrationRule Property Item Rename Old Migrations::New", "too many rule arguments"},
            {"///@ MigrationRule Proto Modifier Rename Local knowledge LocalKnowledge", "too many rule arguments"},
            {"///@ MigrationRule Proto Modifier Remove Old New", "too many rule arguments"},
            {"///@ MigrationRule Proto Modifier Rename \"Local knowledge LocalKnowledge", "malformed quoted rule argument"},
            {"///@ MigrationRule Proto Modifier Rename \"\" LocalKnowledge", "empty rule argument"},
            {"///@ MigrationRule Proto Modifier Rename Old \"New Name\"", "rule replacement must not contain whitespace"},
        };

        for (const auto& [script, message] : cases) {
            ExpectMetadataBakerError(script, message);
        }
    }

    SECTION("serializes migration rules with dotted names and quoted spaces")
    {
        rig.AddSourceFile("Scripts/TestMigration.fos", R"(
namespace TestMigration
{
///@ Entity Client Modifier HasProtos
///@ Property Item Common bool Weapon Component
///@ Property Item Common hstring Weapon.Ammo Mutable Persistent PublicSync
///@ MigrationRule Property Item Rename Weapon.AmmoPid Weapon.Ammo
///@ MigrationRule Proto Modifier Remove "Legacy achievement"
///@ MigrationRule Proto Modifier Transform "Conditional legacy" GameMigrations.RewriteProto
///@ MigrationRule Proto Modifier Rename "Local knowledge" LocalKnowledge // legacy identifier with a space
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        REQUIRE(rig.Outputs.contains("TestPack.fometa-client"));

        const auto& output {rig.Outputs.at("TestPack.fometa-client")};
        data_reader reader {output};
        skip_baked_header(reader);
        auto tag_count {reader.read<uint16_t>()};
        auto read_string {[&reader](uint16_t size) -> string {
            string value {};
            value.resize(size);
            reader.read_string_bytes(value);
            return value;
        }};

        vector<vector<string>> migration_entries {};
        vector<vector<string>> settings_entries {};

        for (uint16_t i {0}; i < tag_count; i++) {
            auto tag_name_len {reader.read<uint16_t>()};
            string tag_name {read_string(tag_name_len)};
            auto tag_value_count {reader.read<uint32_t>()};

            for (uint32_t j {0}; j < tag_value_count; j++) {
                auto value_parts_count {reader.read<uint32_t>()};
                vector<string> value_parts {};
                value_parts.reserve(value_parts_count);

                for (uint32_t k {0}; k < value_parts_count; k++) {
                    auto part_len {reader.read<uint16_t>()};
                    value_parts.emplace_back(read_string(part_len));
                }

                if (tag_name == "MigrationRule") {
                    migration_entries.emplace_back(std::move(value_parts));
                }
                else if (tag_name == "Setting") {
                    settings_entries.emplace_back(std::move(value_parts));
                }
            }
        }

        reader.verify_end();

        CHECK(std::ranges::count(migration_entries, vector<string> {"Property", "Item", "Rename", "Weapon.AmmoPid", "Weapon.Ammo"}) == 1);
        CHECK(std::ranges::count(migration_entries, vector<string> {"Proto", "Modifier", "Remove", "Legacy achievement"}) == 1);
        CHECK(std::ranges::count(migration_entries, vector<string> {"Proto", "Modifier", "Transform", "Conditional legacy", "GameMigrations.RewriteProto"}) == 1);
        CHECK(std::ranges::count(migration_entries, vector<string> {"Proto", "Modifier", "Rename", "Local knowledge", "LocalKnowledge"}) == 1);
        CHECK(settings_entries.empty());

        EngineMetadata meta {[] { }};
        meta.RegisterSide(EngineSideKind::ClientSide);
        meta.RegisterValueType("ident", sizeof(ident_t));
        meta.RegisterValueTypeLayout("ident", {{"value", "int64"}});
        meta.RegisterEntityType("Item", true, false, true, true, true);
        meta.RegisterEnumGroup("ItemProperty", "int32", {});
        REQUIRE_NOTHROW(RegisterDynamicMetadata(&meta, output));
        REQUIRE(meta.GetEntityType(meta.Hashes.to_hashed_string("Modifier")).HasProtos);

        auto property_rule {meta.CheckMigrationRule(meta.Hashes.to_hashed_string("Property"), meta.Hashes.to_hashed_string("Item"), meta.Hashes.to_hashed_string("Weapon.AmmoPid"))};
        REQUIRE(property_rule.has_value());
        CHECK(property_rule.value() == meta.Hashes.to_hashed_string("Weapon.Ammo"));

        auto proto_rule {meta.CheckMigrationRule(meta.Hashes.to_hashed_string("Proto"), meta.Hashes.to_hashed_string("Modifier"), meta.Hashes.to_hashed_string("Legacy achievement"))};
        REQUIRE(proto_rule.has_value());
        CHECK_FALSE(static_cast<bool>(proto_rule.value()));

        auto legacy_proto_rule {meta.CheckMigrationRule(meta.Hashes.to_hashed_string("Proto"), meta.Hashes.to_hashed_string("Modifier"), meta.Hashes.to_hashed_string("Local knowledge"))};
        REQUIRE(legacy_proto_rule.has_value());
        CHECK(legacy_proto_rule.value() == meta.Hashes.to_hashed_string("LocalKnowledge"));
    }

    SECTION("serializes ref type fields declared via property tags")
    {
        rig.AddSourceFile("Scripts/TestRefTypeProps.fos", R"(
namespace TestRefTypeProps
{
///@ RefType Common RouteSnapshot
///@ Property RouteSnapshot Common int32[] Steps
///@ Property RouteSnapshot Common hstring[] Tags
///@ Property RouteSnapshot Common string Note
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        REQUIRE(rig.Outputs.contains("TestPack.fometa-client"));

        const auto& output {rig.Outputs.at("TestPack.fometa-client")};
        auto tags {read_baked_tags(output)};
        auto ref_type_it {tags.find("RefType")};

        REQUIRE(ref_type_it != tags.end());
        CHECK(std::ranges::count(ref_type_it->second, vector<string> {"RouteSnapshot", "Steps", "int32[]", "0", "Tags", "hstring[]", "0", "Note", "string", "0"}) == 1);

        auto property_it {tags.find("Property")};
        if (property_it != tags.end()) {
            CHECK(std::ranges::none_of(property_it->second, [](const auto& entry) { return !entry.empty() && entry.front() == "RouteSnapshot"; }));
        }

        EngineMetadata meta {[] { }};
        meta.RegisterSide(EngineSideKind::ClientSide);
        REQUIRE_NOTHROW(RegisterDynamicMetadata(&meta, output));

        const auto& route_snapshot_type {meta.GetBaseType("RouteSnapshot")};
        REQUIRE(route_snapshot_type.IsRefType);
        REQUIRE(route_snapshot_type.RefType);
        REQUIRE(route_snapshot_type.RefType->FieldsRegistrar);
        auto steps_prop {route_snapshot_type.RefType->FieldsRegistrar->FindProperty("Steps")};
        auto tags_prop {route_snapshot_type.RefType->FieldsRegistrar->FindProperty("Tags")};
        auto note_prop {route_snapshot_type.RefType->FieldsRegistrar->FindProperty("Note")};
        REQUIRE(static_cast<bool>(steps_prop));
        REQUIRE(static_cast<bool>(tags_prop));
        REQUIRE(static_cast<bool>(note_prop));
        CHECK(steps_prop->GetViewTypeName() == "int32[]");
        CHECK(tags_prop->GetViewTypeName() == "hstring[]");
        CHECK(note_prop->GetViewTypeName() == "string");
    }

    SECTION("registers entity properties that use baked ref types")
    {
        rig.AddSourceFile("Scripts/TestRefTypeEntityProps.fos", R"(
namespace TestRefTypeEntityProps
{
///@ RefType Common RouteSnapshot
///@ Property RouteSnapshot Common int32[] Steps
///@ Property RouteSnapshot Common string Note
///@ Property Critter Server RouteSnapshot Snapshot Mutable Persistent
///@ Property Critter Server RouteSnapshot[] Snapshots Mutable Persistent
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        REQUIRE(rig.Outputs.contains("TestPack.fometa-server"));

        const auto& output {rig.Outputs.at("TestPack.fometa-server")};
        auto tags {read_baked_tags(output)};
        auto property_it {tags.find("Property")};

        REQUIRE(property_it != tags.end());
        CHECK(std::ranges::count(property_it->second, vector<string> {"Critter", "Server", "RouteSnapshot", "Snapshot", "Mutable", "Persistent"}) == 1);
        CHECK(std::ranges::count(property_it->second, vector<string> {"Critter", "Server", "RouteSnapshot[]", "Snapshots", "Mutable", "Persistent"}) == 1);

        EngineMetadata meta {[] { }};
        meta.RegisterSide(EngineSideKind::ServerSide);
        meta.RegisterEntityType("Critter", true, false, true, true, true);
        meta.RegisterEnumGroup("CritterProperty", "uint16", {{"None", 0}});
        REQUIRE_NOTHROW(RegisterDynamicMetadata(&meta, output));

        auto critter_registrar {meta.GetPropertyRegistrar("Critter")};
        REQUIRE(static_cast<bool>(critter_registrar));

        auto snapshot_prop {critter_registrar->FindProperty("Snapshot")};
        auto snapshots_prop {critter_registrar->FindProperty("Snapshots")};

        REQUIRE(static_cast<bool>(snapshot_prop));
        REQUIRE(static_cast<bool>(snapshots_prop));
        CHECK(snapshot_prop->GetViewTypeName() == "RouteSnapshot");
        CHECK(snapshot_prop->IsBaseTypeRefType());
        CHECK_FALSE(snapshot_prop->IsArray());
        CHECK(snapshots_prop->GetViewTypeName() == "RouteSnapshot[]");
        CHECK(snapshots_prop->IsBaseTypeRefType());
        CHECK(snapshots_prop->IsArray());
        CHECK(static_cast<bool>(meta.GetBaseType("RouteSnapshot").RefType->FieldsRegistrar->FindProperty("Steps")));
        CHECK(static_cast<bool>(meta.GetBaseType("RouteSnapshot").RefType->FieldsRegistrar->FindProperty("Note")));
    }

    SECTION("serializes entity component properties")
    {
        rig.AddSourceFile("Scripts/TestEntityComponentProps.fos", R"(
namespace TestEntityComponentProps
{
///@ Property Critter Server bool Marker Component
///@ Property Critter Server int32 Marker.Step
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        REQUIRE(rig.Outputs.contains("TestPack.fometa-server"));

        auto tags {read_baked_tags(rig.Outputs.at("TestPack.fometa-server"))};
        auto property_it {tags.find("Property")};

        REQUIRE(property_it != tags.end());
        CHECK(std::ranges::count(property_it->second, vector<string> {"Critter", "Server", "bool", "Marker", "Component"}) == 1);
        CHECK(std::ranges::count(property_it->second, vector<string> {"Critter", "Server", "int32", "Marker.Step"}) == 1);
    }

    SECTION("rejects invalid entity properties")
    {
        vector<pair<string_view, string_view>> cases {
            {"///@ Property Critter Server int32", "insufficient parameters"},
            {"///@ Property MissingEntity Server int32 Value", "unknown entity type"},
            {"///@ Property Critter Mapper int32 Value", "invalid target"},
            {"///@ Property Critter Server MissingType Value", "cannot resolve property type"},
            {"///@ Property Critter Server int32 &", "property type can't be ref"},
            {"///@ Property Critter Server int32 & Value", "property type can't be ref"},
            {"///@ Property Critter Server int32 Marker Component", "component property must be plain bool"},
            {"///@ Property Critter Server bool Marker Component\n///@ Property Critter Server bool Marker Component", "duplicate component"},
            {"///@ Property Critter Server int32 Missing.Step", "unknown component for property"},
            {"///@ Property Critter Server bool Marker Component\n///@ Property Critter Server int32 Other.Step", "unknown component for property"},
            {"///@ Property Critter Server int32 Marker.Step Component", "component property cannot be nested"},
            {"///@ Property Critter Server bool Marker Component\n///@ Property Critter Client int32 Marker.Step", "property target is incompatible with component target"},
            {"///@ Property Critter Server int32 Value\n///@ Property Critter Server int32 Value", "duplicate property"},
            {"///@ Property Critter Common int32 Value Mutable", "common mutable property must have sync type"},
            {"///@ Property Critter Common int32 Value Mutable OwnerSync PublicSync", "sync flags invalid mixture"},
            {"///@ Property Critter Common int32 Value Mutable NoSync ModifiableByClient", "modifiable property must be synced"},
            {"///@ Property Critter Common int32 Value Mutable OwnerSync ModifiableByAnyClient", "modifiable by any property must be public synced"},
            {"///@ Property Critter Server int32 Value Persistent", "persistent property must be mutable"},
            {"///@ Property Critter Common int32 Value Mutable Virtual OwnerSync", "synced property can't be virtual"},
            {"///@ Property Critter Server int32 Value Mutable Virtual Persistent", "virtual property can't be persistent"},
            {"///@ Property Critter Server int32 Value NullGetterForProto", "null getter can only be on virtual property"},
            {"///@ Property Critter Server int32 Value Nullable", "Nullable can only be used on FixedType or Proto entity properties"},
            {"///@ Property Critter Client int32 Value Mutable Persistent", "persistent property can't be client only"},
        };

        for (const auto& [script, message] : cases) {
            ExpectMetadataBakerError(script, message);
        }
    }

    SECTION("registers ref types in declaration order")
    {
        rig.AddSourceFile("Scripts/TestNestedRefTypeProps.fos", R"(
namespace TestNestedRefTypeProps
{
///@ RefType Common Alpha
///@ Property Alpha Common Beta Dependency
///@ RefType Common Beta
///@ Property Beta Common int32 Value
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        REQUIRE(rig.Outputs.contains("TestPack.fometa-client"));

        const auto& output {rig.Outputs.at("TestPack.fometa-client")};
        auto tags {read_baked_tags(output)};
        auto ref_type_it {tags.find("RefType")};

        REQUIRE(ref_type_it != tags.end());
        REQUIRE(ref_type_it->second.size() == 2);
        CHECK(ref_type_it->second[0].front() == "Alpha");
        CHECK(ref_type_it->second[1].front() == "Beta");

        EngineMetadata meta {[] { }};
        meta.RegisterSide(EngineSideKind::ClientSide);
        REQUIRE_NOTHROW(RegisterDynamicMetadata(&meta, output));

        const auto& alpha_type {meta.GetBaseType("Alpha")};
        const auto& beta_type {meta.GetBaseType("Beta")};
        REQUIRE(alpha_type.IsRefType);
        REQUIRE(beta_type.IsRefType);
        REQUIRE(alpha_type.RefType);
        REQUIRE(beta_type.RefType);
        REQUIRE(alpha_type.RefType->FieldsRegistrar);
        REQUIRE(beta_type.RefType->FieldsRegistrar);

        auto dependency_prop {alpha_type.RefType->FieldsRegistrar->FindProperty("Dependency")};
        REQUIRE(static_cast<bool>(dependency_prop));
        CHECK(dependency_prop->GetViewTypeName() == "Beta");
        CHECK(dependency_prop->IsBaseTypeRefType());
        CHECK(static_cast<bool>(beta_type.RefType->FieldsRegistrar->FindProperty("Value")));
    }

    SECTION("rejects legacy ref type layout syntax")
    {
        rig.AddSourceFile("Scripts/TestLegacyRefType.fos", R"(
namespace TestLegacyRefType
{
///@ RefType Common LegacyRefType Layout = int32-Value
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Layout is no longer supported"));
    }

    SECTION("rejects invalid ref type declarations")
    {
        vector<pair<string_view, string_view>> cases {
            {"///@ RefType Server", "insufficient parameters"},
            {"///@ RefType Mapper BadRef", "invalid target"},
            {"///@ RefType Server BadRef Extra", "unexpected parameters"},
            {R"(
///@ RefType Server BadRef
///@ Property BadRef Server int32 Value
///@ RefType Server BadRef
)",
                "duplicate type name"},
            {"///@ RefType Server EmptyRef", "no fields declared via Property"},
        };

        for (const auto& [script, message] : cases) {
            ExpectMetadataBakerError(script, message);
        }
    }

    SECTION("rejects invalid ref type field declarations")
    {
        vector<pair<string_view, string_view>> cases {
            {R"(
///@ RefType Server BadRef
///@ Property BadRef Client int32 Value
)",
                "RefType field target must match RefType target"},
            {R"(
///@ RefType Server BadRef
///@ Property BadRef Server MissingType Value
)",
                "cannot resolve property type"},
            {R"(
///@ RefType Server BadRef
///@ Property BadRef Server int32 & Value
)",
                "RefType field type can't be ref"},
            {R"(
///@ RefType Server BadRef
///@ Property BadRef Server callback ( void ) Value
)",
                "RefType callback fields are unsupported"},
            {R"(
///@ RefType Server BadRef
///@ Property BadRef Server Critter Target
)",
                "RefType entity fields must be fixed or proto references"},
            {R"(
///@ RefType Server BadRef
///@ Property BadRef Server Critter = > int32 Mapping
)",
                "RefType entity dict keys are unsupported"},
            {R"(
///@ RefType Server BadRef
///@ Property BadRef Server bool Marker Component
///@ Property BadRef Server int32 Marker.Step Component
)",
                "component property cannot be nested"},
            {R"(
///@ RefType Server BadRef
///@ Property BadRef Server int32 Value
///@ Property BadRef Server bool Value
)",
                "duplicate RefType field name"},
        };

        for (const auto& [script, message] : cases) {
            ExpectMetadataBakerError(script, message);
        }
    }

    SECTION("rejects ref type property flags")
    {
        rig.AddSourceFile("Scripts/TestRefTypeFlags.fos", R"(
namespace TestRefTypeFlags
{
///@ RefType Common RefTypeWithFlags
///@ Property RefTypeWithFlags Common int32 Value Persistent
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("RefType fields only allow the 'Component' flag"));
    }

    SECTION("accepts ref type component marker and component sub-properties")
    {
        rig.AddSourceFile("Scripts/TestRefTypeComponent.fos", R"(
namespace TestRefTypeComponent
{
///@ RefType Server RouteSnapshot
///@ Property RouteSnapshot Server bool Marker Component
///@ Property RouteSnapshot Server int32 Marker.Steps
///@ Property RouteSnapshot Server string Marker.Note
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

        REQUIRE(rig.Outputs.contains("TestPack.fometa-server"));

        const auto& output {rig.Outputs.at("TestPack.fometa-server")};
        auto tags {read_baked_tags(output)};
        auto ref_type_it {tags.find("RefType")};

        REQUIRE(ref_type_it != tags.end());
        // Encoded as: name, "<field> <type> <flag-count> <flag*>" repeating
        CHECK(std::ranges::count(ref_type_it->second, vector<string> {"RouteSnapshot", "Marker", "bool", "1", "Component", "Marker.Steps", "int32", "0", "Marker.Note", "string", "0"}) == 1);
    }

    SECTION("rejects ref type component sub-property without declared component")
    {
        rig.AddSourceFile("Scripts/TestRefTypeComponentMissing.fos", R"(
namespace TestRefTypeComponentMissing
{
///@ RefType Server RouteSnapshot
///@ Property RouteSnapshot Server int32 Missing.Steps
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("RefType component is not declared"));
    }

    SECTION("rejects property owners that are not ref types")
    {
        rig.AddSourceFile("Scripts/TestValueTypePropertyOwner.fos", R"(
namespace TestValueTypePropertyOwner
{
///@ ValueType Common PlainSnapshot Layout = int32-Value
///@ Property PlainSnapshot Common int32 AnotherValue
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("only RefType supports script metadata properties"));
    }
#endif
}

TEST_CASE("MetadataBakerKeepsSideOnlyFixedTypesOffOtherSides")
{
    using namespace BakerTests;

    SECTION("StoresOtherSideReferencesAsHashes")
    {
        TestRig rig {};
        rig.AddSourceFile("Scripts/TestSideFixedType.cs", R"(
namespace TestSideFixedType
{
///@ FixedType Server LootTable
///@ Property LootTable Server int32[] Chances
///@ Property Critter Server LootTable[] DropTables
///@ Property Critter Server LootTable LastTable Nullable
///@ RefType Server LootRoll
///@ Property LootRoll Server LootTable Table
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

        auto server_tags {ReadMetadataTags(rig.Outputs.at("TestPack.fometa-server"))};
        auto client_tags {ReadMetadataTags(rig.Outputs.at("TestPack.fometa-client"))};

        // The server keeps the typed reference; the client holds the same slot as a plain hash and never names the type
        CHECK(std::ranges::count(server_tags.at("Property"), vector<string> {"Critter", "Server", "LootTable[]", "DropTables"}) == 1);
        CHECK(std::ranges::count(client_tags.at("Property"), vector<string> {"Critter", "Server", "hstring[]", "DropTables"}) == 1);
        CHECK(std::ranges::count(client_tags.at("Property"), vector<string> {"Critter", "Server", "hstring", "LastTable"}) == 1);

        for (const auto& entry : client_tags.at("Property")) {
            CHECK(std::ranges::find(entry, "LootTable") == entry.end());
            CHECK(std::ranges::find(entry, "LootTable[]") == entry.end());
        }
    }

    SECTION("NamesOnlyTheBackendOfAManagedRemoteCall")
    {
        TestRig rig {};
        rig.AddSourceFile("Scripts/Admin/SecretPanel.cs", R"(
namespace TestManagedRemoteCall
{
///@ RemoteCall Client RefreshPanel(int32 value)
}
)");

        MetadataBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

        auto client_tags {ReadMetadataTags(rig.Outputs.at("TestPack.fometa-client"))};
        auto server_tags {ReadMetadataTags(rig.Outputs.at("TestPack.fometa-server"))};

        // The handler is resolved by name, so its source file never reaches either side
        CHECK(std::ranges::count(client_tags.at("RemoteCall"), vector<string> {"RefreshPanel", "cs", "In", "int32", "", "value", "0"}) == 1);
        CHECK(std::ranges::count(server_tags.at("RemoteCall"), vector<string> {"RefreshPanel", "cs", "Out", "int32", "", "value", "0"}) == 1);
    }

    SECTION("RejectsASharedPropertyTypedBySideOnlyFixedType")
    {
        TestRig rig {};
        rig.AddSourceFile("Scripts/TestSharedSideFixedType.cs", R"(
namespace TestSharedSideFixedType
{
///@ FixedType Server LootTable
///@ Property LootTable Server int32[] Chances
///@ Property Critter Common LootTable SharedTable
}
)");

        MetadataBaker baker {rig.MakeContext()};
        CHECK_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("property type is not declared for the property side"));
    }
}

TEST_CASE("MetadataBakerSettingRecordsCarryOnlyNameAndType")
{
    using namespace BakerTests;

    constexpr string_view marker_value {"metadata-setting-value-marker"};
    string marker_token {marker_value};

    TestRig rig {};
    rig.Settings.SetCustomSetting("Probe.Value", any_t(string("540")));
    rig.Settings.SetCustomSetting("Probe.Note", any_t(string(marker_token)));
    rig.Settings.SetCustomSetting("Probe.Empty", any_t(string("")));
    REQUIRE(rig.Settings.FindSettingValue("Probe.Value"));
    REQUIRE(rig.Settings.FindSettingValue("Probe.Note"));
    REQUIRE(rig.Settings.FindSettingValue("Probe.Empty"));
    CHECK(rig.Settings.FindSettingValue("Probe.Empty")->empty());
    rig.AddSourceFile("Scripts/ProbeSettings.cs", R"(
///@ Setting Common int32 Probe.Value
///@ Setting Common string Probe.Note
///@ Setting Common string Probe.Empty
)");

    MetadataBaker baker {rig.MakeContext()};
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
    REQUIRE(rig.Outputs.contains("TestPack.fometa-client"));

    const auto& output {rig.Outputs.at("TestPack.fometa-client")};
    auto tags {ReadMetadataTags(output)};
    auto setting_it {tags.find("Setting")};

    REQUIRE(setting_it != tags.end());
    const auto& settings {setting_it->second};
    REQUIRE(settings.size() == 3);
    CHECK(std::ranges::all_of(settings, [](const vector<string>& entry) { return entry.size() == 2; }));
    CHECK(std::ranges::count(settings, vector<string> {"Probe.Value", "int32"}) == 1);
    CHECK(std::ranges::count(settings, vector<string> {"Probe.Note", "string"}) == 1);
    CHECK(std::ranges::count(settings, vector<string> {"Probe.Empty", "string"}) == 1);
    CHECK(std::ranges::none_of(settings, [&marker_token](const vector<string>& entry) { return std::ranges::find(entry, marker_token) != entry.end(); }));
    CHECK(std::ranges::none_of(settings, [](const vector<string>& entry) { return std::ranges::find(entry, string {"540"}) != entry.end(); }));

    string raw_output {output.begin(), output.end()};
    CHECK(raw_output.find(marker_token) == string::npos);

    EngineMetadata meta {[] { }};
    meta.RegisterSide(EngineSideKind::ClientSide);
    REQUIRE_NOTHROW(RegisterDynamicMetadata(&meta, output));
    REQUIRE(meta.GetGameSettings().size() == 3);
    CHECK(meta.GetGameSetting("Probe.Value").Name == "int32");
    CHECK(meta.GetGameSetting("Probe.Note").Name == "string");
    CHECK(meta.GetGameSetting("Probe.Empty").Name == "string");

    TestRig missing_rig {};
    missing_rig.AddSourceFile("Scripts/MissingSetting.cs", "///@ Setting Common bool Missing.Value\n");
    MetadataBaker missing_baker {missing_rig.MakeContext()};
    REQUIRE_THROWS_WITH(missing_baker.BakeFiles(missing_rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("setting has no configured value"));

    vector<vector<string_view>> invalid_settings {
        {},
        {"Probe.Value"},
        {"Probe.Value", "int32", "540"},
        {"Probe.Value", "int32", "540", "extra"},
    };

    for (const auto& tokens : invalid_settings) {
        vector<pair<string_view, vector<vector<string_view>>>> sections {};
        sections.emplace_back(string_view {"Setting"}, vector<vector<string_view>> {tokens});
        auto invalid_output {MakeMetadataBlob(sections)};
        EngineMetadata invalid_meta {[] { }};
        invalid_meta.RegisterSide(EngineSideKind::ClientSide);
        CHECK_THROWS_WITH(RegisterDynamicMetadata(&invalid_meta, invalid_output), Catch::Matchers::ContainsSubstring("must contain setting name and value type"));
    }

    constexpr uint16_t value_carrying_layout {5};
    STATIC_REQUIRE(METADATA_FILE_VERSION > value_carrying_layout);

    vector<uint8_t> outdated_metadata {};
    data_writer writer {outdated_metadata};
    writer.write<uint32_t>(METADATA_FILE_MAGIC);
    writer.write<uint16_t>(value_carrying_layout);
    writer.write<uint16_t>(numeric_cast<uint16_t>(TEST_METADATA_VERSION.length()));
    writer.write_string_bytes(TEST_METADATA_VERSION);
    writer.write<uint16_t>(const_numeric_cast<uint16_t>(1));
    writer.write<uint16_t>(numeric_cast<uint16_t>(METADATA_SETTING_SECTION.length()));
    writer.write_string_bytes(METADATA_SETTING_SECTION);
    writer.write<uint32_t>(const_numeric_cast<uint32_t>(1));
    writer.write<uint32_t>(const_numeric_cast<uint32_t>(3));

    for (string_view token : {string_view("Probe.Value"), string_view("int32"), string_view("540")}) {
        writer.write<uint16_t>(numeric_cast<uint16_t>(token.length()));
        writer.write_string_bytes(token);
    }

    CHECK_THROWS_WITH(ReadMetadataVersion(outdated_metadata), Catch::Matchers::ContainsSubstring("resources must be rebaked"));

    EngineMetadata outdated_meta {[] { }};
    outdated_meta.RegisterSide(EngineSideKind::ClientSide);
    CHECK_THROWS_AS(RegisterDynamicMetadata(&outdated_meta, outdated_metadata), MetadataOutdatedException);
}

TEST_CASE("NativeScriptMetadataNeedsABuildThatRunsIt")
{
    auto register_records {[](const vector<vector<string_view>>& records) {
        vector<pair<string_view, vector<vector<string_view>>>> sections {};
        sections.emplace_back(METADATA_NATIVE_SCRIPT_SECTION, records);

        EngineMetadata meta {[] { }};
        meta.RegisterSide(EngineSideKind::ClientSide);
        RegisterDynamicMetadata(&meta, BakerTests::MakeMetadataBlob(sections));
    }};

    CHECK_NOTHROW(register_records({}));
    CHECK_THROWS_WITH(register_records({{"Client", "extra"}}), Catch::Matchers::ContainsSubstring("must contain one role"));

#if FO_NATIVE_SCRIPTING
    CHECK_NOTHROW(register_records({{"Client"}}));
#else
    CHECK_THROWS_AS(register_records({{"Client"}}), MetadataOutdatedException);
#endif
}

TEST_CASE("MetadataBakerCarriesPropertyRenameRules")
{
    BakerTests::TestRig rig {};
    rig.AddSourceFile("Scripts/RenamedMetadata.cs", R"(
///@ Property Critter Common int16 Step Mutable Persistent PublicSync
///@ MigrationRule Property Critter Rename OldStep Step
)");
    MetadataBaker baker {rig.MakeContext()};
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

    for (auto target : {"server", "client", "mapper"}) {
        EngineMetadata meta {[] { }};
        meta.RegisterSide(target == string_view {"server"} ? EngineSideKind::ServerSide : EngineSideKind::ClientSide);
        meta.RegisterEntityType("Critter", true, false, true, true, true);
        meta.RegisterEnumGroup("CritterProperty", "int32", {});
        const auto& output {rig.Outputs.at(strex("TestPack.fometa-{}", target))};
        REQUIRE_NOTHROW(RegisterDynamicMetadata(&meta, output));
        auto registrar {meta.GetPropertyRegistrar("Critter")};
        REQUIRE(registrar);
        Properties props {registrar};
        AnyData::Document doc {};
        doc.Emplace("OldStep", int64_t {7});
        REQUIRE(PropertiesSerializer::LoadFromDocument(&props, doc, meta.Hashes, meta));
        CHECK(props.GetValue<int16_t>(registrar->FindProperty("Step").as_ptr()) == 7);
    }
}

TEST_CASE("MetadataBakerRejectsPropertyRuleRetiringLiveName")
{
    for (auto rule : {"Property Critter Rename Step LegacyStep", "Property Critter Rename Step LegacyStep BeforeVersion DataVersion 3270", "Property Critter Remove Step"}) {
        BakerTests::TestRig rig {};
        rig.AddSourceFile("Scripts/ReusedMetadata.cs", strex("///@ Property Critter Common int32 LegacyStep Mutable Persistent PublicSync\n///@ Property Critter Common int16 Step Mutable Persistent PublicSync\n///@ MigrationRule {}\n", rule));
        MetadataBaker baker {rig.MakeContext()};
        CHECK_THROWS(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
    }
}

TEST_CASE("MetadataBakerPropertyTransformRoundTripsAndValidates")
{
    BakerTests::TestRig rig {};
    rig.AddSourceFile("Scripts/DocumentMigration.cs", R"(
///@ Property Critter Common hstring MigrationIdentity Mutable Persistent PublicSync
///@ Entity Server ServerOnlyRecord
///@ Property ServerOnlyRecord Server hstring Stored Mutable Persistent
///@ MigrationRule Property ServerOnlyRecord Transform Stored ServerMigrations.Rewrite
///@ MigrationRule Property ServerOnlyRecord Remove Deleted
///@ MigrationRule Proto Critter Rename BeforeLegacy LegacyIdentity
///@ MigrationRule Proto Critter Transform LegacyIdentity GameMigrations.RewriteProto
///@ MigrationRule Proto Critter Remove Removed.Identity
///@ MigrationRule Property Critter Rename OldIdentity MigrationIdentity
///@ MigrationRule Property Critter Transform MigrationIdentity GameMigrations.RewriteIdentity
///@ MigrationRule Property Critter Remove Removed.Identity
)");
    rig.AddSourceFile("Scripts/AngelScriptMigration.fos", R"(
///@ Property Critter Common hstring AngelScriptIdentity Mutable Persistent PublicSync
///@ MigrationRule Property Critter Transform AngelScriptIdentity Migrations::RewriteIdentity
///@ MigrationRule Proto Critter Transform AngelScriptLegacy Migrations::Nested::RewriteProto
)");

    MetadataBaker baker {rig.MakeContext()};
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

    for (auto target : {"server", "client", "mapper"}) {
        EngineMetadata meta {[] { }};
        meta.RegisterSide(target == string_view {"server"} ? EngineSideKind::ServerSide : EngineSideKind::ClientSide);
        meta.RegisterValueType("ident", sizeof(ident_t));
        meta.RegisterValueTypeLayout("ident", {{"value", "int64"}});
        meta.RegisterEntityType("Critter", true, false, true, true, true);
        meta.RegisterEnumGroup("CritterProperty", "int32", {});
        REQUIRE_NOTHROW(RegisterDynamicMetadata(&meta, rig.Outputs.at(strex("TestPack.fometa-{}", target))));
        auto registrar {meta.GetPropertyRegistrar("Critter")};
        REQUIRE(registrar);
        auto prop {registrar->FindProperty("MigrationIdentity")};
        REQUIRE(prop);
        CHECK(meta.GetProtoMigrators().at(meta.Hashes.to_hashed_string("Critter")).at(meta.Hashes.to_hashed_string("LegacyIdentity")).Name == "GameMigrations.RewriteProto");
        auto removed {meta.CheckMigrationRule(meta.Hashes.to_hashed_string("Proto"), meta.Hashes.to_hashed_string("Critter"), meta.Hashes.to_hashed_string("Removed.Identity"))};
        REQUIRE(removed.has_value());
        CHECK_FALSE(*removed);
        CHECK(prop->GetMigratorName() == "GameMigrations.RewriteIdentity");
        CHECK(registrar->FindProperty("AngelScriptIdentity")->GetMigratorName() == "Migrations::RewriteIdentity");
        CHECK(meta.GetProtoMigrators().at(meta.Hashes.to_hashed_string("Critter")).at(meta.Hashes.to_hashed_string("AngelScriptLegacy")).Name == "Migrations::Nested::RewriteProto");
        CHECK(registrar->FindPersistedProperty("OldIdentity") == prop);
        auto removed_property {meta.CheckMigrationRule(meta.Hashes.to_hashed_string("Property"), meta.Hashes.to_hashed_string("Critter"), meta.Hashes.to_hashed_string("Removed.Identity"))};
        REQUIRE(removed_property.has_value());
        CHECK_FALSE(*removed_property);
        CHECK_FALSE(registrar->FindPersistedProperty("Removed.Identity"));
    }
    for (auto rule : {"Property Critter Transform Missing Rewrite", "Property Critter Transform Transient Rewrite", "Property Critter Rename Old Missing", "Property Critter MigrationIdentity Rewrite", "Property Critter Remove", "Property Critter Remove Old New", "Property Critter Rename Old __remove__", "Property Missing Remove Old", "Proto Critter Old New", "Proto Critter Remove Old New", "Proto Critter Unknown Old New", "Proto Critter Rename Old __remove__"}) {
        BakerTests::TestRig invalid {};
        invalid.AddSourceFile("Scripts/InvalidMigration.cs", strex("///@ Property Critter Common hstring Transient Mutable PublicSync\n///@ MigrationRule {}\n", rule));
        MetadataBaker invalid_baker {invalid.MakeContext()};
        CHECK_THROWS(invalid_baker.BakeFiles(invalid.GetAllSourceFiles(), ""));
    }
}

TEST_CASE("MetadataBakerEntityHolderScopes")
{
    BakerTests::TestRig rig {};
    rig.AddSourceFile("Scripts/SideSpecificHolders.cs", R"(
///@ Entity Server ScopeServerHolder
///@ Entity Server ScopeServerChild
///@ EntityHolder Server Game ScopeServerHolder ServerRoot Persistent
///@ EntityHolder Server ScopeServerHolder ScopeServerChild Children Persistent
///@ Entity Client ScopeClientHolder
///@ Entity Client ScopeClientChild
///@ EntityHolder Client Game ScopeClientHolder ClientRoot NoSync
///@ EntityHolder Client ScopeClientHolder ScopeClientChild Children NoSync
///@ Entity Mapper ScopeMapperHolder
///@ Entity Mapper ScopeMapperChild
///@ EntityHolder Mapper Game ScopeMapperHolder MapperRoot NoSync
///@ EntityHolder Mapper ScopeMapperHolder ScopeMapperChild Children NoSync
)");
    MetadataBaker baker {rig.MakeContext()};
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

    for (const auto& [target, side] : {pair<string_view, string_view> {"server", "Server"}, {"client", "Client"}, {"mapper", "Mapper"}}) {
        auto tags {ReadMetadataTags(rig.Outputs.at(strex("TestPack.fometa-{}", target)))};
        REQUIRE(tags.contains("Entity"));
        REQUIRE(tags.contains("EntityHolder"));
        const auto& entities {tags.at("Entity")};
        const auto& holders {tags.at("EntityHolder")};

        for (string_view candidate : {"Server", "Client", "Mapper"}) {
            string holder {static_cast<string&&>(strex("Scope{}Holder", candidate))};
            string child {static_cast<string&&>(strex("Scope{}Child", candidate))};
            string flag {candidate == "Server" ? "Persistent" : "NoSync"};

            if (candidate == side) {
                CHECK(std::ranges::count(entities, vector<string> {holder}) == 1);
                CHECK(std::ranges::count(entities, vector<string> {child}) == 1);
                CHECK(std::ranges::count(holders, vector<string> {string(candidate), holder, child, "Children", flag}) == 1);
            }
            else {
                CHECK(std::ranges::count(entities, vector<string> {holder}) == 0);
                CHECK(std::ranges::count(entities, vector<string> {child}) == 0);
                CHECK(std::ranges::none_of(holders, [&holder](const auto& entry) { return entry[1] == holder; }));
                CHECK(std::ranges::count(holders, vector<string> {"Stub", "Game", "", strex("{}Root", candidate), flag}) == 1);
            }
        }
    }

    SECTION("still rejects an unknown holder on its declared side")
    {
        BakerTests::TestRig invalid_rig {};
        invalid_rig.AddSourceFile("Scripts/UnknownHolder.cs", "///@ Entity Server ScopeTarget\n///@ EntityHolder Server MissingHolder ScopeTarget Children Persistent\n");
        MetadataBaker invalid_baker {invalid_rig.MakeContext()};
        REQUIRE_THROWS_WITH(invalid_baker.BakeFiles(invalid_rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("unknown holder entity type"));
    }
}

TEST_CASE("MetadataBakerGameValueScopes")
{
    BakerTests::TestRig rig {};

    SECTION("names a role only in the pack of the server")
    {
        // Roles named like a flag must stay values, and a group or a property named Scope is no scope
        rig.AddSourceFile("Scripts/GameValueScopes.cs", R"(
///@ Entity Common ScopedRecord
///@ Property Game Server int32 NodeCounter Mutable Scope = Node
///@ Property Game Server int32 AuctionLots Mutable Scope = AuctionKeeper Persistent Group = Auction ^ 5
///@ Property Game Common int32 SeasonStage Mutable PublicSync Scope = SeasonKeeper
///@ Property Game Server bool Trade Component Scope = TradeKeeper
///@ Property Game Server int32 Trade.Rate Scope = TradeKeeper Mutable Min = -7
///@ Property Game Server int32 FlagRole Mutable Scope = Persistent
///@ Property Game Server int32 MarkerRole Mutable Scope = Component
///@ Property Game Server int32 Ungoverned Mutable Group = Scope
///@ Property Game Server int32 Scope Mutable Scope = Node
///@ Property ScopedRecord Server hstring Scope
///@ EntityHolder Server Game ScopedRecord ServerRecords Scope = RecordKeeper Persistent
///@ EntityHolder Server Game ScopedRecord FlagRecords Scope = Persistent
///@ EntityHolder Common Game ScopedRecord SharedRecords Scope = ShowcaseKeeper PublicSync
)");
        MetadataBaker baker {rig.MakeContext("Metadata")};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

        const auto& server_pack {rig.Outputs.at("Metadata.fometa-server")};
        auto server_tags {ReadMetadataTags(server_pack)};

        CHECK(ReadGameRecords(server_tags, "Property", 0) ==
            vector<vector<string>> {
                {"Game", "Server", "int32", "NodeCounter", "Mutable", "Scope", "=", "Node"},
                {"Game", "Server", "int32", "AuctionLots", "Mutable", "Persistent", "Group", "=", "Auction", "^", "5", "Scope", "=", "AuctionKeeper"},
                {"Game", "Common", "int32", "SeasonStage", "Mutable", "PublicSync", "Scope", "=", "SeasonKeeper"},
                {"Game", "Server", "bool", "Trade", "Component", "Scope", "=", "TradeKeeper"},
                {"Game", "Server", "int32", "Trade.Rate", "Mutable", "Min", "=", "-", "7", "Scope", "=", "TradeKeeper"},
                {"Game", "Server", "int32", "FlagRole", "Mutable", "Scope", "=", "Persistent"},
                {"Game", "Server", "int32", "MarkerRole", "Mutable", "Scope", "=", "Component"},
                {"Game", "Server", "int32", "Ungoverned", "Mutable", "Group", "=", "Scope"},
                {"Game", "Server", "int32", "Scope", "Mutable", "Scope", "=", "Node"},
            });
        CHECK(ReadGameRecords(server_tags, "EntityHolder", 1) ==
            vector<vector<string>> {
                {"Server", "Game", "ScopedRecord", "ServerRecords", "Persistent", "Scope", "=", "RecordKeeper"},
                {"Server", "Game", "ScopedRecord", "FlagRecords", "Scope", "=", "Persistent"},
                {"Common", "Game", "ScopedRecord", "SharedRecords", "PublicSync", "Scope", "=", "ShowcaseKeeper"},
            });

        for (string_view target : {"client", "mapper"}) {
            CAPTURE(target);
            const auto& player_pack {rig.Outputs.at(strex("Metadata.fometa-{}", target))};
            auto player_tags {ReadMetadataTags(player_pack)};

            // Every property keeps its place, only the scope is missing
            CHECK(ReadGameRecords(player_tags, "Property", 0) ==
                vector<vector<string>> {
                    {"Game", "Server", "int32", "NodeCounter", "Mutable"},
                    {"Game", "Server", "int32", "AuctionLots", "Mutable", "Persistent", "Group", "=", "Auction", "^", "5"},
                    {"Game", "Common", "int32", "SeasonStage", "Mutable", "PublicSync"},
                    {"Game", "Server", "bool", "Trade", "Component"},
                    {"Game", "Server", "int32", "Trade.Rate", "Mutable", "Min", "=", "-", "7"},
                    {"Game", "Server", "int32", "FlagRole", "Mutable"},
                    {"Game", "Server", "int32", "MarkerRole", "Mutable"},
                    {"Game", "Server", "int32", "Ungoverned", "Mutable", "Group", "=", "Scope"},
                    {"Game", "Server", "int32", "Scope", "Mutable"},
                });
            CHECK(ReadGameRecords(player_tags, "EntityHolder", 1) ==
                vector<vector<string>> {
                    {"Stub", "Game", "", "ServerRecords", "Persistent"},
                    {"Stub", "Game", "", "FlagRecords"},
                    {"Common", "Game", "ScopedRecord", "SharedRecords", "PublicSync"},
                });

            // Nothing of a role may be left anywhere in the file, not only in the records that carry a scope
            for (string_view role : {"AuctionKeeper", "SeasonKeeper", "TradeKeeper", "RecordKeeper", "ShowcaseKeeper"}) {
                CAPTURE(role);
                CHECK(ContainsText(server_pack, role));
                CHECK_FALSE(ContainsText(player_pack, role));
            }
        }

        for (string_view target : {"server", "client", "mapper"}) {
            rig.AddBakedFile(strex("Metadata.fometa-{}", target), rig.Outputs.at(strex("Metadata.fometa-{}", target)));
        }

        BakerServerEngine server {rig.BakedFiles};
        BakerClientEngine client {rig.BakedFiles};
        BakerMapperEngine mapper {rig.BakedFiles};

        // The packs differ, but their version stays common: a client of the same bake is accepted
        CHECK_FALSE(server.GetMetadataVersion().empty());
        CHECK(client.GetMetadataVersion() == server.GetMetadataVersion());
        CHECK(mapper.GetMetadataVersion() == server.GetMetadataVersion());

        auto server_game {server.GetPropertyRegistrar("Game")};
        REQUIRE(server_game);

        for (const auto& [name, role] : {pair<string_view, string_view> {"NodeCounter", ""}, {"Scope", ""}, {"AuctionLots", "AuctionKeeper"}, {"SeasonStage", "SeasonKeeper"}, {"Trade", "TradeKeeper"}, {"Trade.Rate", "TradeKeeper"}, {"FlagRole", "Persistent"}, {"MarkerRole", "Component"}, {"ServerRecordsIds", "RecordKeeper"}, {"FlagRecordsIds", "Persistent"}, {"SharedRecordsIds", "ShowcaseKeeper"}}) {
            CAPTURE(name);
            auto prop {server_game->FindProperty(name)};
            REQUIRE(prop);
            CHECK(prop->HasScope());
            CHECK(prop->GetScopeRole() == role);
        }

        CHECK_FALSE(server_game->FindProperty("Ungoverned")->HasScope());
        CHECK_FALSE(server.GetPropertyRegistrar("ScopedRecord")->FindProperty("Scope")->HasScope());
        CHECK(server_game->FindProperty("AuctionLots")->IsPersistent());
        CHECK_FALSE(server_game->FindProperty("FlagRole")->IsPersistent());
        CHECK_FALSE(server_game->FindProperty("MarkerRole")->IsComponentItself());
        CHECK(server_game->FindProperty("ServerRecordsIds")->IsPersistent());
        CHECK_FALSE(server_game->FindProperty("FlagRecordsIds")->IsPersistent());

        for (ptr<const EngineMetadata> player_meta : {ptr<const EngineMetadata> {&client}, ptr<const EngineMetadata> {&mapper}}) {
            auto player_game {player_meta->GetPropertyRegistrar("Game")};
            REQUIRE(player_game);
            CHECK(player_game->GetPropertiesCount() == server_game->GetPropertiesCount());

            for (size_t i {1}; i < player_game->GetPropertiesCount(); i++) {
                auto prop {player_game->GetPropertyByIndexUnsafe(i)};
                CAPTURE(prop->GetName());
                CHECK(prop->GetName() == server_game->GetPropertyByIndexUnsafe(i)->GetName());
                CHECK(prop->IsPersistent() == server_game->GetPropertyByIndexUnsafe(i)->IsPersistent());
                CHECK(prop->GetScopeRole().empty());
            }
        }
    }

    SECTION("takes every word as the name of a role")
    {
        // A role is UTF-8 text, the second one is Cyrillic
        rig.AddSourceFile("Scripts/RoleNames.cs", "///@ Property Game Server int32 DigitRole Mutable Scope = Keeper_2\n///@ Property Game Server int32 TextRole Scope = \xD0\x9C\xD0\xB8\xD1\x80 Mutable\n");
        MetadataBaker baker {rig.MakeContext("Metadata")};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

        CHECK(ReadGameRecords(ReadMetadataTags(rig.Outputs.at("Metadata.fometa-server")), "Property", 0) ==
            vector<vector<string>> {
                {"Game", "Server", "int32", "DigitRole", "Mutable", "Scope", "=", "Keeper_2"},
                {"Game", "Server", "int32", "TextRole", "Mutable", "Scope", "=", "\xD0\x9C\xD0\xB8\xD1\x80"},
            });
    }

    SECTION("stops the bake at a wrong scope")
    {
        struct WrongScope
        {
            string_view Script {};
            string_view Message {};
            string_view Name {};
        };

        constexpr string_view expected_value {"expected '=' and Node or a role name"};
        constexpr string_view duplicate {"duplicate scope"};
        constexpr string_view only_game {"only Game properties and holder entries have a scope"};
        constexpr string_view client_property {"client property can't have a scope"};
        constexpr string_view client_holder {"client holder entry can't have a scope"};
        constexpr string_view virtual_property {"virtual property can't have a scope"};
        constexpr string_view engine_name {"names starting with '_' belong to the engine"};

        vector<WrongScope> cases {
            {"///@ Property Game Server int32 Broken Mutable Scope", expected_value, "Broken"},
            {"///@ Property Game Server int32 Broken Mutable Scope =", expected_value, "Broken"},
            {"///@ Property Game Server int32 Broken Mutable Scope Node", expected_value, "Broken"},
            {"///@ Property Game Server int32 Broken Scope Mutable = Node", expected_value, "Broken"},
            {"///@ Property Game Server int32 Broken Scope Node Mutable", expected_value, "Broken"},
            {"///@ Property Game Server int32 Broken Mutable Scope = = Node", expected_value, "Broken"},
            {"///@ Property Game Server int32 Broken Mutable Scope = Auction.Keeper", expected_value, "Broken"},
            {"///@ Property Game Server int32 Broken Mutable Scope = Auction-Keeper", expected_value, "Broken"},
            {"///@ Property Game Server int32 Broken Mutable Scope = Auction/Keeper", expected_value, "Broken"},
            {"///@ Property Game Server int32 Broken Mutable Scope = Keeper?", expected_value, "Broken"},
            {"///@ Property Game Server int32 Broken Scope = Node Mutable Scope = Node", duplicate, "Broken"},
            {"///@ Property Game Server int32 Broken Mutable Scope = AuctionKeeper Scope = Node", duplicate, "Broken"},
            {"///@ Property Game Server int32 Broken Mutable Scope = _Engine", engine_name, "Broken"},
            {"///@ Property Critter Server int32 Broken Mutable Scope = Node", only_game, "Broken"},
            {"///@ Property Game Client int32 Broken Mutable Scope = Node", client_property, "Broken"},
            {"///@ Property Game Server int32 Broken Virtual Scope = Node", virtual_property, "Broken"},
            {"///@ RefType Common Snapshot\n///@ Property Snapshot Common int32 Broken Scope = Node", only_game, "Broken"},
            {"///@ FixedType Server Table\n///@ Property Table Server int32 Broken Scope = Node", only_game, "Broken"},
            {"///@ Property Game Server bool Marker Component Scope = Node\n///@ Property Game Server int32 Marker.Broken Mutable Scope", expected_value, "Marker.Broken"},
            {"///@ Entity Server Record\n///@ EntityHolder Server Game Record Broken Persistent Scope", expected_value, "Broken"},
            {"///@ Entity Server Record\n///@ EntityHolder Server Game Record Broken Scope = Record.Keeper Persistent", expected_value, "Broken"},
            {"///@ Entity Server Record\n///@ EntityHolder Server Game Record Broken Scope = Node Scope = Node", duplicate, "Broken"},
            {"///@ Entity Server Record\n///@ EntityHolder Server Game Record Broken Scope = _Engine", engine_name, "Broken"},
            {"///@ Entity Server Record\n///@ EntityHolder Server Critter Record Broken Scope = Node", only_game, "Broken"},
            {"///@ Entity Client Record\n///@ EntityHolder Client Game Record Broken NoSync Scope = Node", client_holder, "Broken"},
            {"///@ Entity Mapper Record\n///@ EntityHolder Mapper Game Record Broken NoSync Scope = Node", client_holder, "Broken"},
        };

        for (const auto& wrong : cases) {
            CAPTURE(wrong.Script);
            BakerTests::TestRig wrong_rig {};
            wrong_rig.AddSourceFile("Scripts/WrongScope.cs", wrong.Script);
            MetadataBaker baker {wrong_rig.MakeContext()};

            // Every case has its fault in its last line
            string expected {strex("Invalid Scope flag: {}\n- Scripts/WrongScope.cs\n- {}\n- {}", wrong.Message, std::ranges::count(wrong.Script, '\n') + 1, wrong.Name)};
            CHECK_THROWS_WITH(baker.BakeFiles(wrong_rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring(std::string(expected)));
            CHECK(wrong_rig.Outputs.empty());
        }
    }
}

TEST_CASE("MetadataBakerRejectsTruncatedNegativeEnum")
{
    for (auto extension : {"cs", "fos"}) {
        for (auto suffix : {"", "\n", " // unfinished value\n"}) {
            BakerTests::TestRig rig {};
            rig.AddSourceFile(std::format("Scripts/TruncatedEnum.{}", extension), std::format("///@ Enum TruncatedEnum Entry = -{}", suffix));
            auto context {rig.MakeContext()};
            context->SetForceSyncMode(true);
            MetadataBaker baker {context};

            REQUIRE_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("expected number after '-'"));
            CHECK(rig.Outputs.empty());
        }
    }
}

FO_END_NAMESPACE
