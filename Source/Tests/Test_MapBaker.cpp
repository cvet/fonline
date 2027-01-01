// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "ManagedRuntime.h"
#include "MapBaker.h"
#include "MapLoader.h"
#include "Test_BakerHelpers.h"

FO_BEGIN_NAMESPACE

static auto MakeMapProtoBlob(EngineMetadata& proto_engine, hstring type_name, string_view proto_name) -> vector<uint8_t>
{
    vector<uint8_t> props_data {};
    set<hstring> str_hashes {};

    auto registrar {proto_engine.GetPropertyRegistrar(type_name)};
    REQUIRE(static_cast<bool>(registrar));

    ProtoMap proto {proto_engine.Hashes.to_hashed_string(proto_name), registrar};
    proto.SetSize(msize {50, 50});
    proto.GetProperties()->StoreAllData(props_data, str_hashes);

    vector<uint8_t> protos_data {};
    data_writer writer {data_writer(protos_data)};

    writer.write<uint32_t>(uint32_t {0});
    ignore_unused(str_hashes);
    writer.write<uint32_t>(uint32_t {1});
    writer.write<uint32_t>(uint32_t {1});
    writer.write<uint16_t>(numeric_cast<uint16_t>(type_name.as_str().length()));
    writer.write_string_bytes(type_name.as_str());
    writer.write<uint16_t>(numeric_cast<uint16_t>(proto_name.length()));
    writer.write_string_bytes(proto_name);
    writer.write<uint32_t>(numeric_cast<uint32_t>(props_data.size()));

    if (!props_data.empty()) {
        writer.write_bytes({props_data.data(), props_data.size()});
    }

    return protos_data;
}

static void AddMapBakerMetadataAndProto(BakerTests::TestRig& rig, string_view proto_name)
{
    vector<uint8_t> metadata_blob {BakerTests::MakeEmptyMetadataBlob()};
    rig.AddBakedFile("Metadata.fometa-server", metadata_blob);
    rig.AddBakedFile("Metadata.fometa-client", metadata_blob);

    BakerServerEngine server_proto_engine {rig.BakedFiles};
    BakerClientEngine client_proto_engine {rig.BakedFiles};
    hstring server_map_type {server_proto_engine.Hashes.to_hashed_string("Map")};
    hstring client_map_type {client_proto_engine.Hashes.to_hashed_string("Map")};

    rig.AddBakedFile("MapBakerTest.fopro-bin-server", MakeMapProtoBlob(server_proto_engine, server_map_type, proto_name));
    rig.AddBakedFile("MapBakerTest.fopro-bin-client", MakeMapProtoBlob(client_proto_engine, client_map_type, proto_name));

#if FO_ANGELSCRIPT_SCRIPTING
    vector<uint8_t> script_blob {BakerTests::CompileInlineScripts(&server_proto_engine, "MapBakerScripts", {{"Scripts/MapBakerScripts.fos", "namespace MapBakerScripts\n{\nvoid Dummy()\n{\n}\n}\n"}}, [](string_view message) {
        string message_str {string(message)};

        if (message_str.find("error") != string::npos || message_str.find("Error") != string::npos || message_str.find("fatal") != string::npos || message_str.find("Fatal") != string::npos) {
            throw ScriptSystemException(message_str);
        }
    })};

    rig.AddBakedFile("MapBakerScripts.fos-bin-server", script_blob);
#endif
}

static void AddMapBakerMetadataAndEntityProtos(BakerTests::TestRig& rig, string_view map_proto_name, string_view critter_proto_name, string_view visible_item_proto_name, string_view hidden_item_proto_name, bool visible_item_static = true)
{
    AddMapBakerMetadataAndProto(rig, map_proto_name);

    BakerServerEngine server_proto_engine {rig.BakedFiles};
    BakerClientEngine client_proto_engine {rig.BakedFiles};

    hstring server_critter_type {server_proto_engine.Hashes.to_hashed_string("Critter")};
    hstring server_item_type {server_proto_engine.Hashes.to_hashed_string("Item")};
    hstring client_item_type {client_proto_engine.Hashes.to_hashed_string("Item")};

    vector<pair<string, function<void(ProtoCritter&)>>> critter_protos {};
    critter_protos.emplace_back(string(critter_proto_name), [&server_proto_engine](ProtoCritter& proto) { proto.SetModelName(server_proto_engine.Hashes.to_hashed_string("MapBakerCritterModel")); });

    rig.AddBakedFile("MapBakerCritters.fopro-bin-server", BakerTests::MakeMultiProtoResourceBlob<ProtoCritter>(server_proto_engine, server_critter_type, critter_protos));

    auto make_item_protos {[visible_item_static](auto& proto_engine, hstring item_type, string_view visible_proto, string_view hidden_proto, bool set_hidden) {
        vector<pair<string, function<void(ProtoItem&)>>> item_protos {};
        item_protos.emplace_back(string(visible_proto), [&proto_engine, set_hidden, visible_item_static](ProtoItem& proto) {
            proto.SetStatic(visible_item_static);

            if (set_hidden) {
                proto.SetHidden(false);
            }

            proto.SetPicMap(proto_engine.Hashes.to_hashed_string("MapBakerVisibleItemPic"));
        });

        item_protos.emplace_back(string(hidden_proto), [&proto_engine, set_hidden](ProtoItem& proto) {
            proto.SetStatic(true);

            if (set_hidden) {
                proto.SetHidden(true);
            }

            proto.SetPicMap(proto_engine.Hashes.to_hashed_string("MapBakerHiddenItemPic"));
        });

        return BakerTests::MakeMultiProtoResourceBlob<ProtoItem>(proto_engine, item_type, item_protos);
    }};

    rig.AddBakedFile("MapBakerItems.fopro-bin-server", make_item_protos(server_proto_engine, server_item_type, visible_item_proto_name, hidden_item_proto_name, true));
    rig.AddBakedFile("MapBakerItems.fopro-bin-client", make_item_protos(client_proto_engine, client_item_type, visible_item_proto_name, hidden_item_proto_name, false));

    rig.AddBakedFile("MapBakerCritterModel", "");
    rig.AddBakedFile("MapBakerVisibleItemPic", "");
    rig.AddBakedFile("MapBakerHiddenItemPic", "");
    rig.AddBakedFile("MapBakerCritterOverride", "");
    rig.AddBakedFile("MapBakerVisibleItemOverride", "");
    rig.AddBakedFile("MapBakerHiddenItemOverride", "");
}

struct BakedMapServerSummary
{
    uint32_t Hashes {};
    uint32_t Critters {};
    uint32_t Items {};
};

struct BakedMapClientSummary
{
    uint32_t Hashes {};
    uint32_t Items {};
    vector<ident_t> ItemIds {};
};

static void SkipBakedMapStrings(data_reader& reader, uint32_t count)
{
    for (uint32_t i {0}; i < count; i++) {
        uint32_t len {reader.read<uint32_t>()};
        (void)reader.read_bytes(len);
    }
}

static void SkipBakedMapEntities(data_reader& reader, uint32_t count)
{
    for (uint32_t i {0}; i < count; i++) {
        (void)reader.read<ident_t::underlying_type>();
        (void)reader.read<hstring::hash_t>();
        uint32_t props_size {reader.read<uint32_t>()};
        (void)reader.read_bytes(props_size);
    }
}

static auto ReadBakedMapServerSummary(const vector<uint8_t>& data, string_view map_name) -> BakedMapServerSummary
{
    data_reader reader {data_reader {data}};
    auto summary {BakedMapServerSummary {}};

    MapLoader::ReadBakedFileHeader(reader, map_name);
    summary.Hashes = reader.read<uint32_t>();
    SkipBakedMapStrings(reader, summary.Hashes);
    summary.Critters = reader.read<uint32_t>();
    SkipBakedMapEntities(reader, summary.Critters);
    summary.Items = reader.read<uint32_t>();
    SkipBakedMapEntities(reader, summary.Items);
    reader.verify_end();

    return summary;
}

static auto ReadBakedMapClientSummary(const vector<uint8_t>& data, string_view map_name) -> BakedMapClientSummary
{
    data_reader reader {data_reader {data}};
    auto summary {BakedMapClientSummary {}};

    MapLoader::ReadBakedFileHeader(reader, map_name);
    summary.Hashes = reader.read<uint32_t>();
    SkipBakedMapStrings(reader, summary.Hashes);
    summary.Items = reader.read<uint32_t>();

    for (uint32_t i {0}; i < summary.Items; i++) {
        summary.ItemIds.emplace_back(reader.read<ident_t::underlying_type>());
        (void)reader.read<hstring::hash_t>();
        uint32_t props_size {reader.read<uint32_t>()};
        (void)reader.read_bytes(props_size);
    }

    reader.verify_end();

    return summary;
}

static auto ReadBakedMapClientStrings(const vector<uint8_t>& data, string_view map_name) -> set<string>
{
    data_reader reader {data_reader {data}};
    set<string> strings {};

    MapLoader::ReadBakedFileHeader(reader, map_name);
    uint32_t count {reader.read<uint32_t>()};

    for (uint32_t i {0}; i < count; i++) {
        strings.emplace(reader.read_string());
    }

    return strings;
}

static void ConfigureMapSourceExtensions(BakerTests::TestRig& rig)
{
    BakerTests::OverrideSetting(rig.Settings.Baking.ProtoFileExtensions, vector<string> {"fopro", "fomap"});
}

TEST_CASE("MapBaker")
{
    using namespace BakerTests;

    TestRig rig {};
    auto bakers {MakeRequestedBakers({string(MapBaker::NAME)}, rig)};

    REQUIRE(bakers.size() == 1);
    CHECK(bakers.front()->GetName() == MapBaker::NAME);
    CHECK(bakers.front()->GetOrder() == 8);
    CHECK_NOTHROW(bakers.front()->BakeFiles(TestRig::MakeEmptyFiles(), "skip.bin"));
    CHECK_NOTHROW(bakers.front()->BakeFiles(TestRig::MakeEmptyFiles(), ""));

    SECTION("SkipsNonMapSourcesAndCheckerRejectedMaps")
    {
        TestRig local_rig {};
        ConfigureMapSourceExtensions(local_rig);
        local_rig.AddSourceFile("Nested/Readme.txt", "not a map");
        local_rig.AddSourceFile("Nested/SkippedMap.fomap",
            "[ProtoMap]\n"
            "$Name = SkippedMap\n");

        vector<pair<string, uint64_t>> checks {};
        MapBaker baker {local_rig.MakeContext("Maps", [&checks](string_view path, uint64_t write_time) {
            checks.emplace_back(string(path), write_time);
            return false;
        })};
        CHECK_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));

        CHECK(local_rig.Outputs.empty());
        REQUIRE(checks.size() == 2);
        CHECK(checks[0].first == "SkippedMap.fomap-bin-server");
        CHECK(checks[1].first == "SkippedMap.fomap-bin-client");
    }

#if FO_MANAGED_SCRIPTING
    SECTION("InMemoryFixturesIgnoreForeignManagedAssembliesUntilExplicitlyEnabled")
    {
        std::filesystem::path previous_dir {std::filesystem::current_path()};
        std::filesystem::path temp_dir {std::filesystem::temp_directory_path() / fs::make_path(strex("FOnlineMapBakerIsolation_{}", std::chrono::steady_clock::now().time_since_epoch().count()))};
        REQUIRE(std::filesystem::create_directory(temp_dir));
        auto restore {scope_exit([&]() noexcept {
            std::error_code error {};
            std::filesystem::current_path(previous_dir, error);
            std::filesystem::remove_all(temp_dir, error);
        })};

        // The fixture asks for the directory the backend will scan instead of spelling it: the naming moved
        // to MakeManagedAssemblyResourceDir once already, and a hand-written path went quietly stale
        std::filesystem::path foreign_assembly {temp_dir / "Baking" / "ForeignPack" / fs::make_path(MakeManagedAssemblyResourceDir("Server")) / "Foreign.Server.dll"};
        std::filesystem::create_directories(foreign_assembly.parent_path());
        REQUIRE(fs::write_file(fs::path_to_string(foreign_assembly), string_view {"unrelated managed output"}));
        std::filesystem::current_path(temp_dir);

        TestRig local_rig {};
        ConfigureMapSourceExtensions(local_rig);
        AddMapBakerMetadataAndProto(local_rig, "IsolatedMap");
        local_rig.AddSourceFile("IsolatedMap.fomap", "[ProtoMap]\n$Name = IsolatedMap\n");
        MapBaker baker {local_rig.MakeContext("Maps")};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));
        CHECK(local_rig.Outputs.contains("IsolatedMap.fomap-bin-server"));
        CHECK(local_rig.Outputs.contains("IsolatedMap.fomap-bin-client"));

        // The poisoned entry is observable when a disk-backed fixture deliberately opts in
        OverrideSetting(local_rig.Settings.Baking.BakeOutput, string {"Baking"});
        CHECK_THROWS_WITH(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Managed load-context host assembly not found"));
        optional<string> foreign_data {fs::read_file(fs::path_to_string(foreign_assembly))};
        REQUIRE(foreign_data.has_value());
        CHECK(*foreign_data == "unrelated managed output");
    }
#endif

    SECTION("RechecksSkippedServerSideWhenClientSideNeedsBake")
    {
        TestRig local_rig {};
        ConfigureMapSourceExtensions(local_rig);
        AddMapBakerMetadataAndProto(local_rig, "UnitTestMap");
        local_rig.AddSourceFile("Nested/UnitTestMap.fomap",
            "[ProtoMap]\n"
            "$Name = UnitTestMap\n");

        vector<string> checked_paths {};
        MapBaker baker {local_rig.MakeContext("Maps", [&checked_paths](string_view path, uint64_t) {
            checked_paths.emplace_back(path);
            return path.ends_with("-client");
        })};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));

        CHECK(local_rig.Outputs.contains("UnitTestMap.fomap-bin-server"));
        CHECK(local_rig.Outputs.contains("UnitTestMap.fomap-bin-client"));
        CHECK(std::ranges::count(checked_paths, string {"UnitTestMap.fomap-bin-server"}) == 2);
        CHECK(std::ranges::count(checked_paths, string {"UnitTestMap.fomap-bin-client"}) == 1);
    }

    SECTION("RechecksSkippedClientSideWhenServerSideNeedsBake")
    {
        TestRig local_rig {};
        ConfigureMapSourceExtensions(local_rig);
        AddMapBakerMetadataAndProto(local_rig, "UnitTestMap");
        local_rig.AddSourceFile("Nested/UnitTestMap.fomap",
            "[ProtoMap]\n"
            "$Name = UnitTestMap\n");

        vector<string> checked_paths {};
        MapBaker baker {local_rig.MakeContext("Maps", [&checked_paths](string_view path, uint64_t) {
            checked_paths.emplace_back(path);
            return path.ends_with("-server");
        })};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));

        CHECK(local_rig.Outputs.contains("UnitTestMap.fomap-bin-server"));
        CHECK(local_rig.Outputs.contains("UnitTestMap.fomap-bin-client"));
        CHECK(std::ranges::count(checked_paths, string {"UnitTestMap.fomap-bin-server"}) == 1);
        CHECK(std::ranges::count(checked_paths, string {"UnitTestMap.fomap-bin-client"}) == 2);
    }

    SECTION("UsesMapNameForBakedOutputAndIncrementalTracking")
    {
        TestRig local_rig {};
        ConfigureMapSourceExtensions(local_rig);
        AddMapBakerMetadataAndProto(local_rig, "UnitTestMap");
        local_rig.AddSourceFile("Nested/UnitTestMap.fomap",
            "[ProtoMap]\n"
            "$Name = UnitTestMap\n");

        vector<string> checked_paths {};
        auto bake_checker {[&](string_view path, uint64_t) {
            checked_paths.emplace_back(path);
            return true;
        }};

        MapBaker baker {local_rig.MakeContext("Maps", bake_checker)};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));
        CHECK(local_rig.Outputs.contains("UnitTestMap.fomap-bin-server"));
        CHECK(local_rig.Outputs.contains("UnitTestMap.fomap-bin-client"));
        CHECK(std::ranges::find(checked_paths, string {"UnitTestMap.fomap-bin-server"}) != checked_paths.end());
        CHECK(std::ranges::find(checked_paths, string {"UnitTestMap.fomap-bin-client"}) != checked_paths.end());
        CHECK(std::ranges::find(checked_paths, string {"Nested/UnitTestMap.fomap-bin-server"}) == checked_paths.end());
        CHECK(std::ranges::find(checked_paths, string {"Nested/UnitTestMap.fomap-bin-client"}) == checked_paths.end());
    }

    SECTION("FindsExactSourceMapForTargetedRuntimeBake")
    {
        TestRig local_rig {};
        ConfigureMapSourceExtensions(local_rig);
        AddMapBakerMetadataAndProto(local_rig, "ExactMap");
        local_rig.AddSourceFile("ExactMap.fomap",
            "[ProtoMap]\n"
            "$Name = ExactMap\n");

        MapBaker baker {local_rig.MakeContext("Maps")};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), "ExactMap.fomap-bin-client"));
        CHECK(local_rig.Outputs.contains("ExactMap.fomap-bin-server"));
        CHECK(local_rig.Outputs.contains("ExactMap.fomap-bin-client"));
    }

    SECTION("FindsSourceMapInSubdirectoryForTargetedRuntimeBake")
    {
        TestRig local_rig {};
        ConfigureMapSourceExtensions(local_rig);
        AddMapBakerMetadataAndProto(local_rig, "UnitTestMap");
        local_rig.AddSourceFile("Nested/UnitTestMap.fomap",
            "[ProtoMap]\n"
            "$Name = UnitTestMap\n");

        MapBaker baker {local_rig.MakeContext("Maps")};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), "UnitTestMap.fomap-bin-server"));
        CHECK(local_rig.Outputs.contains("UnitTestMap.fomap-bin-server"));
        CHECK(local_rig.Outputs.contains("UnitTestMap.fomap-bin-client"));
    }

    SECTION("BakesCrittersAndStaticItems")
    {
        TestRig local_rig {};
        ConfigureMapSourceExtensions(local_rig);
        AddMapBakerMetadataAndEntityProtos(local_rig, "RichMap", "MapBakerCritter", "MapBakerVisibleItem", "MapBakerHiddenItem");
        local_rig.AddSourceFile("RichMap.fomap",
            "[ProtoMap]\n"
            "$Name = RichMap\n"
            "[$Name/Critter]\n"
            "$Id = 11\n"
            "$Proto = MapBakerCritter\n"
            "Hex = 10 11\n"
            "ModelName = MapBakerCritterOverride\n"
            "[$Name/Item]\n"
            "$Id = 21\n"
            "$Proto = MapBakerVisibleItem\n"
            "Hex = 12 13\n"
            "PicMap = MapBakerVisibleItemOverride\n"
            "[$Name/Item]\n"
            "$Id = 22\n"
            "$Proto = MapBakerHiddenItem\n"
            "Hex = 14 15\n"
            "PicMap = MapBakerHiddenItemOverride\n");

        MapBaker baker {local_rig.MakeContext("Maps")};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));

        REQUIRE(local_rig.Outputs.contains("RichMap.fomap-bin-server"));
        REQUIRE(local_rig.Outputs.contains("RichMap.fomap-bin-client"));

        auto server_summary {ReadBakedMapServerSummary(local_rig.Outputs.at("RichMap.fomap-bin-server"), "RichMap")};
        auto client_summary {ReadBakedMapClientSummary(local_rig.Outputs.at("RichMap.fomap-bin-client"), "RichMap")};

        CHECK(server_summary.Hashes >= 3);
        CHECK(server_summary.Critters == 1);
        CHECK(server_summary.Items == 2);
        CHECK(client_summary.Hashes >= 1);
        CHECK(client_summary.Items == 1);

        // The client pool holds only what the client map-bin itself carries: strings of a critter or a hidden item
        // reach a client with the synced data that carries them
        auto client_strings {ReadBakedMapClientStrings(local_rig.Outputs.at("RichMap.fomap-bin-client"), "RichMap")};
        CHECK_FALSE(client_strings.contains("MapBakerCritterOverride"));
        CHECK(client_strings.contains("MapBakerVisibleItemOverride"));
        CHECK_FALSE(client_strings.contains("MapBakerHiddenItemOverride"));
    }

    SECTION("ItemPlacementOverridesControlClientStaticItems")
    {
        TestRig local_rig {};
        ConfigureMapSourceExtensions(local_rig);
        AddMapBakerMetadataAndEntityProtos(local_rig, "OverrideMap", "MapBakerCritter", "MapBakerDynamicItem", "MapBakerHiddenItem", false);
        local_rig.AddSourceFile("OverrideMap.fomap",
            "[ProtoMap]\n"
            "$Name = OverrideMap\n"
            "[$Name/Item]\n"
            "$Id = 21\n"
            "$Proto = MapBakerDynamicItem\n"
            "Hex = 12 13\n"
            "PicMap = MapBakerVisibleItemOverride\n"
            "Static = True\n"
            "[$Name/Item]\n"
            "$Id = 22\n"
            "$Proto = MapBakerHiddenItem\n"
            "Hex = 14 15\n"
            "PicMap = MapBakerHiddenItemOverride\n"
            "Hidden = False\n"
            "[$Name/Item]\n"
            "$Id = 23\n"
            "$Proto = MapBakerHiddenItem\n"
            "Hex = 16 17\n"
            "PicMap = MapBakerHiddenItemOverride\n"
            "Static = False\n"
            "Hidden = False\n"
            "[$Name/Item]\n"
            "$Id = 24\n"
            "$Proto = MapBakerDynamicItem\n"
            "Hex = 18 19\n"
            "PicMap = MapBakerVisibleItemOverride\n"
            "Static = True\n"
            "Hidden = True\n");

        MapBaker baker {local_rig.MakeContext("Maps")};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));
        auto server_summary {ReadBakedMapServerSummary(local_rig.Outputs.at("OverrideMap.fomap-bin-server"), "OverrideMap")};
        auto client_summary {ReadBakedMapClientSummary(local_rig.Outputs.at("OverrideMap.fomap-bin-client"), "OverrideMap")};
        CHECK(server_summary.Items == 4);
        REQUIRE(client_summary.Items == 2);
        CHECK(client_summary.ItemIds[0] == ident_t {21});
        CHECK(client_summary.ItemIds[1] == ident_t {22});
    }

    SECTION("DynamicItemKeepsItsAuthoredPlacementDirection")
    {
        TestRig local_rig {};
        ConfigureMapSourceExtensions(local_rig);
        AddMapBakerMetadataAndEntityProtos(local_rig, "DirMap", "MapBakerCritter", "MapBakerDynamicItem", "MapBakerHiddenItem", false);
        local_rig.AddSourceFile("DirMap.fomap",
            "[ProtoMap]\n"
            "$Name = DirMap\n"
            "[$Name/Item]\n"
            "$Id = 21\n"
            "$Proto = MapBakerDynamicItem\n"
            "Hex = 12 13\n"
            "Dir = 60\n");

        MapBaker baker {local_rig.MakeContext("Maps")};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));
        REQUIRE(local_rig.Outputs.contains("DirMap.fomap-bin-server"));

        BakerServerEngine server_engine {local_rig.BakedFiles};
        server_engine.RegisterProtos(local_rig.BakedFiles);
        server_engine.FinalizeRegistration();
        auto server_proto {server_engine.GetProtoItem(server_engine.Hashes.to_hashed_string("MapBakerDynamicItem"))};
        REQUIRE(server_proto);
        REQUIRE(server_proto->GetDir() == mdir {0});

        // Restore the baked record the same way the server map manager does
        data_reader reader {data_reader {local_rig.Outputs.at("DirMap.fomap-bin-server")}};
        MapLoader::ReadBakedFileHeader(reader, "DirMap");
        SkipBakedMapStrings(reader, reader.read<uint32_t>());
        SkipBakedMapEntities(reader, reader.read<uint32_t>());
        REQUIRE(reader.read<uint32_t>() == 1);
        CHECK(ident_t {reader.read<ident_t::underlying_type>()} == ident_t {21});
        CHECK(reader.read<hstring::hash_t>() == server_proto->GetProtoId().as_hash());
        vector<uint8_t> props_data {};
        props_data.resize(numeric_cast<size_t>(reader.read<uint32_t>()));
        span<uint8_t> props_data_span {props_data};
        reader.read_bytes(props_data_span);
        reader.verify_end();

        Properties server_props {server_proto->GetProperties()->GetRegistrar()};
        server_props.RestoreAllData(props_data);
        ItemProperties server_item_props {server_props};
        CHECK_FALSE(server_item_props.GetStatic());
        CHECK(server_item_props.GetDir() == mdir {60});

        // The client and the Mapper validate the authored record against their own prototype
        BakerClientEngine client_engine {local_rig.BakedFiles};
        client_engine.RegisterProtos(local_rig.BakedFiles);
        client_engine.FinalizeRegistration();
        auto client_proto {client_engine.GetProtoItem(client_engine.Hashes.to_hashed_string("MapBakerDynamicItem"))};
        REQUIRE(client_proto);
        auto client_props {client_proto->GetProperties()->Copy()};
        client_props.ApplyFromText(map<string, string> {{"Hex", "12 13"}, {"Dir", "60"}});
        REQUIRE(ItemProperties {client_props}.GetDir() == mdir {60});
        CHECK_NOTHROW(MapLoader::ValidateItemProperties(client_props, *client_proto->GetProperties(), client_proto->GetName(), ident_t {21}));
    }

    SECTION("RejectsValidationErrors")
    {
        TestRig local_rig {};
        ConfigureMapSourceExtensions(local_rig);
        AddMapBakerMetadataAndEntityProtos(local_rig, "InvalidResourceMap", "MapBakerCritter", "MapBakerVisibleItem", "MapBakerHiddenItem");
        local_rig.AddSourceFile("InvalidResourceMap.fomap",
            "[ProtoMap]\n"
            "$Name = InvalidResourceMap\n"
            "[$Name/Item]\n"
            "$Id = 21\n"
            "$Proto = MapBakerVisibleItem\n"
            "Hex = 12 13\n"
            "PicMap = MissingMapBakerPic\n");

        MapBaker baker {local_rig.MakeContext("Maps")};
        CHECK_THROWS_AS(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""), MapBakerException);
    }

    SECTION("SkipsMissingTargetedRuntimeBake")
    {
        TestRig local_rig {};
        ConfigureMapSourceExtensions(local_rig);
        local_rig.AddSourceFile("Nested/Readme.txt", "not a map");
        local_rig.AddSourceFile("Nested/UnitTestMap.fomap",
            "[ProtoMap]\n"
            "$Name = UnitTestMap\n");

        MapBaker baker {local_rig.MakeContext("Maps")};
        CHECK_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), "MissingMap.fomap-bin-client"));
        CHECK(local_rig.Outputs.empty());
    }

    SECTION("BakeCheckerCanSkipTargetedRuntimeBake")
    {
        TestRig local_rig {};
        ConfigureMapSourceExtensions(local_rig);
        local_rig.AddSourceFile("UnitTestMap.fomap",
            "[ProtoMap]\n"
            "$Name = UnitTestMap\n",
            123);

        vector<pair<string, uint64_t>> checks {};
        MapBaker baker {local_rig.MakeContext("Maps", [&checks](string_view path, uint64_t write_time) {
            checks.emplace_back(string(path), write_time);
            return false;
        })};
        CHECK_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), "UnitTestMap.fomap-bin-client"));

        CHECK(local_rig.Outputs.empty());
        REQUIRE(checks.size() == 2);
        CHECK(checks[0] == pair<string, uint64_t> {"UnitTestMap.fomap-bin-server", 123});
        CHECK(checks[1] == pair<string, uint64_t> {"UnitTestMap.fomap-bin-client", 123});
    }

    SECTION("BakesEveryMapFromMultiMapFile")
    {
        TestRig local_rig {};
        ConfigureMapSourceExtensions(local_rig);
        AddMapBakerMetadataAndProto(local_rig, "MultiMapOne");
        local_rig.AddSourceFile("Nested/MultiMaps.fomap",
            "[ProtoMap]\n"
            "$Name = MultiMapOne\n"
            "[ProtoMap]\n"
            "$Name = MultiMapTwo\n");

        MapBaker baker {local_rig.MakeContext("Maps")};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));

        CHECK(local_rig.Outputs.contains("MultiMapOne.fomap-bin-server"));
        CHECK(local_rig.Outputs.contains("MultiMapOne.fomap-bin-client"));
        CHECK(local_rig.Outputs.contains("MultiMapTwo.fomap-bin-server"));
        CHECK(local_rig.Outputs.contains("MultiMapTwo.fomap-bin-client"));
    }

    SECTION("FindsMapInsideMultiMapFileForTargetedRuntimeBake")
    {
        TestRig local_rig {};
        ConfigureMapSourceExtensions(local_rig);
        AddMapBakerMetadataAndProto(local_rig, "MultiMapOne");
        local_rig.AddSourceFile("Nested/MultiMaps.fomap",
            "[ProtoMap]\n"
            "$Name = MultiMapOne\n"
            "[ProtoMap]\n"
            "$Name = MultiMapTwo\n");

        MapBaker baker {local_rig.MakeContext("Maps")};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), "MultiMapTwo.fomap-bin-server"));

        CHECK(local_rig.Outputs.contains("MultiMapTwo.fomap-bin-server"));
        CHECK(local_rig.Outputs.contains("MultiMapTwo.fomap-bin-client"));
        CHECK_FALSE(local_rig.Outputs.contains("MultiMapOne.fomap-bin-server"));
        CHECK_FALSE(local_rig.Outputs.contains("MultiMapOne.fomap-bin-client"));
    }

    SECTION("SkipsProtoFilesWithoutMapAnchors")
    {
        TestRig local_rig {};
        ConfigureMapSourceExtensions(local_rig);
        local_rig.AddSourceFile("Items/Plain.fopro",
            "[ProtoItem]\n"
            "$Name = PlainItem\n");

        MapBaker baker {local_rig.MakeContext("Maps")};
        CHECK_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));
        CHECK(local_rig.Outputs.empty());
    }

    SECTION("BakesMapsFromAnyProtoExtensionContainer")
    {
        TestRig local_rig {};
        ConfigureMapSourceExtensions(local_rig);
        AddMapBakerMetadataAndProto(local_rig, "FoproDeclaredMap");
        local_rig.AddSourceFile("Protos/MixedContainer.fopro",
            "[ProtoMap]\n"
            "$Name = FoproDeclaredMap\n");

        MapBaker baker {local_rig.MakeContext("Maps")};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));

        CHECK(local_rig.Outputs.contains("FoproDeclaredMap.fomap-bin-server"));
        CHECK(local_rig.Outputs.contains("FoproDeclaredMap.fomap-bin-client"));
    }

    SECTION("AnonymousAnchorBakesUnderFileStemAlongsideNamedOnes")
    {
        TestRig local_rig {};
        ConfigureMapSourceExtensions(local_rig);
        AddMapBakerMetadataAndProto(local_rig, "MixedMaps");
        local_rig.AddSourceFile("Nested/MixedMaps.fomap",
            "[ProtoMap]\n"
            "Outside = True\n"
            "[ProtoMap]\n"
            "$Name = MixedMapTwo\n");

        MapBaker baker {local_rig.MakeContext("Maps")};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));

        CHECK(local_rig.Outputs.contains("MixedMaps.fomap-bin-server"));
        CHECK(local_rig.Outputs.contains("MixedMaps.fomap-bin-client"));
        CHECK(local_rig.Outputs.contains("MixedMapTwo.fomap-bin-server"));
        CHECK(local_rig.Outputs.contains("MixedMapTwo.fomap-bin-client"));
    }
}

TEST_CASE("MapBakerDynamicItemOverridesRequireClientDelivery")
{
    using namespace BakerTests;

    string_view override_text {GENERATE("AuthoringNumber = 0", "DrawFlatten = True", "MultihexLines = 5 1", "AuthoringClient = 0", "AuthoringClient = 0\nHidden = True")};

    TestRig rig {};
    ConfigureMapSourceExtensions(rig);
    AddMapBakerMetadataAndProto(rig, "DynamicValidation");
    auto metadata {MakeMetadataBlob({{"Property", {{"Item", "Common", "int32", "AuthoringNumber"}, {"Item", "Client", "int32", "AuthoringClient"}}}})};
    rig.AddBakedFile("Metadata.fometa-server", metadata);
    rig.AddBakedFile("Metadata.fometa-client", metadata);

    BakerServerEngine server {rig.BakedFiles};
    BakerClientEngine client {rig.BakedFiles};
    vector<pair<string, function<void(ProtoItem&)>>> protos {};
    protos.emplace_back("ValidationItem", [](ProtoItem& proto) { proto.GetPropertiesForEdit()->ApplyFromText(map<string, string> {{"AuthoringNumber", "20"}, {"AuthoringClient", "20"}}); });
    rig.AddBakedFile("Items.fopro-bin-server", MakeMultiProtoResourceBlob<ProtoItem>(server, server.Hashes.to_hashed_string("Item"), protos));
    rig.AddBakedFile("Items.fopro-bin-client", MakeMultiProtoResourceBlob<ProtoItem>(client, client.Hashes.to_hashed_string("Item"), protos));

    SECTION("Dynamic authoring rejects the differing constant before either output is written")
    {
        rig.AddSourceFile("DynamicValidation.fomap", strex("[ProtoMap]\n$Name = DynamicValidation\n[$Name/Item]\n$Id = 1\n$Proto = ValidationItem\nHex = 8 8\n{}\n", override_text).str());
        MapBaker baker {rig.MakeContext("Maps")};
        CHECK_THROWS_AS(baker.BakeFiles(rig.GetAllSourceFiles(), ""), MapBakerException);
        CHECK(rig.Outputs.empty());
    }

    SECTION("The same override is valid for a static placement")
    {
        rig.AddSourceFile("DynamicValidation.fomap", strex("[ProtoMap]\n$Name = DynamicValidation\n[$Name/Item]\n$Id = 1\n$Proto = ValidationItem\nHex = 8 8\nStatic = True\n{}\n", override_text).str());
        MapBaker baker {rig.MakeContext("Maps")};
        CHECK_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        CHECK(rig.Outputs.contains("DynamicValidation.fomap-bin-server"));
        CHECK(rig.Outputs.contains("DynamicValidation.fomap-bin-client"));
    }

    SECTION("A redundant client-only prototype value is accepted")
    {
        rig.AddSourceFile("DynamicValidation.fomap", "[ProtoMap]\n$Name = DynamicValidation\n[$Name/Item]\n$Id = 1\n$Proto = ValidationItem\nHex = 8 8\nAuthoringClient = 20\n");
        MapBaker baker {rig.MakeContext("Maps")};
        CHECK_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        CHECK(rig.Outputs.contains("DynamicValidation.fomap-bin-server"));
        CHECK(rig.Outputs.contains("DynamicValidation.fomap-bin-client"));
    }
}

#if FO_ANGELSCRIPT_SCRIPTING
TEST_CASE("MapBakerVerifiesProjectCallbacksOfPlacedEntities")
{
    using namespace BakerTests;

    TestRig rig {};
    ConfigureMapSourceExtensions(rig);
    AddMapBakerMetadataAndProto(rig, "CallbackMap");
    auto metadata {MakeMetadataBlob({{"Property", {{"Item", "Server", "hstring", "TestCallback", "Mutable", "Persistent", "ScriptFuncType", "=", "callback", "(", "void", ")"}}}})};
    rig.AddBakedFile("Metadata.fometa-server", metadata);
    rig.AddBakedFile("Metadata.fometa-client", metadata);

    BakerServerEngine server {rig.BakedFiles};
    BakerClientEngine client {rig.BakedFiles};
    vector<pair<string, function<void(ProtoItem&)>>> protos {};
    protos.emplace_back("CallbackItem", [](ProtoItem&) { });
    rig.AddBakedFile("Items.fopro-bin-server", MakeMultiProtoResourceBlob<ProtoItem>(server, server.Hashes.to_hashed_string("Item"), protos));
    rig.AddBakedFile("Items.fopro-bin-client", MakeMultiProtoResourceBlob<ProtoItem>(client, client.Hashes.to_hashed_string("Item"), protos));

    auto bake_map {[&rig](string_view callback) {
        rig.AddSourceFile("CallbackMap.fomap", strex("[ProtoMap]\n$Name = CallbackMap\n[$Name/Item]\n$Id = 1\n$Proto = CallbackItem\nHex = 8 8\nTestCallback = {}\n", callback).str());
        MapBaker baker {rig.MakeContext("Maps")};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");
    }};

    SECTION("A function of the declared type is accepted")
    {
        CHECK_NOTHROW(bake_map("MapBakerScripts::Dummy"));
        CHECK(rig.Outputs.contains("CallbackMap.fomap-bin-server"));
    }

    SECTION("An unknown function stops the bake before either output is written")
    {
        CHECK_THROWS_AS(bake_map("MapBakerScripts::Missing"), MapBakerException);
        CHECK(rig.Outputs.empty());
    }
}
#endif

FO_END_NAMESPACE
