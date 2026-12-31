// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#if FO_ANGELSCRIPT_SCRIPTING

#include "catch_amalgamated.hpp"

#if FO_ANGELSCRIPT_SCRIPTING
#include "AngelScriptBackend.h"
#include "AngelScriptBaker.h"
#include "Test_BakerHelpers.h"
#endif

FO_BEGIN_NAMESPACE

#if FO_ANGELSCRIPT_SCRIPTING
static void AddAngelScriptMetadataForAllSides(BakerTests::TestRig& rig)
{
    auto metadata_blob {BakerTests::MakeEmptyMetadataBlob()};
    rig.AddBakedFile("Metadata.fometa-server", metadata_blob);
    rig.AddBakedFile("Metadata.fometa-client", metadata_blob);
    rig.AddBakedFile("Metadata.fometa-mapper", metadata_blob);
}
#endif

TEST_CASE("AngelScriptBaker")
{
#if FO_ANGELSCRIPT_SCRIPTING
    using namespace BakerTests;

    TestRig rig {};
    auto bakers {MakeRequestedBakers({string(AngelScriptBaker::NAME)}, rig)};

    REQUIRE(bakers.size() == 1);
    CHECK(bakers.front()->GetName() == AngelScriptBaker::NAME);
    CHECK(bakers.front()->GetOrder() == 4);
    CHECK_NOTHROW(bakers.front()->BakeFiles(TestRig::MakeEmptyFiles(), "skip.bin"));

    SECTION("IgnoresNonScriptSourceFiles")
    {
        TestRig local_rig {};
        local_rig.AddSourceFile("Scripts/Readme.txt", "not a script");

        AngelScriptBaker baker {local_rig.MakeContext("ScriptsIgnored")};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));
        CHECK(local_rig.Outputs.empty());
    }

    SECTION("BakeCheckerCanSkipAllScriptTargets")
    {
        TestRig local_rig {};
        AddAngelScriptMetadataForAllSides(local_rig);
        local_rig.AddSourceFile("Scripts/Skip.fos", "namespace BakerScriptSkip { void Touch() {} }\n", 77);

        vector<pair<string, uint64_t>> checks {};
        AngelScriptBaker baker {local_rig.MakeContext("ScriptsSkip", [&checks](string_view path, uint64_t write_time) {
            checks.emplace_back(string(path), write_time);
            return false;
        })};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));

        CHECK(local_rig.Outputs.empty());
        REQUIRE(checks.size() == 3);
        CHECK(checks.front().second == 77);
        CHECK(std::ranges::any_of(checks, [](const auto& check) { return check.first == "ScriptsSkip.fos-bin-server"; }));
        CHECK(std::ranges::any_of(checks, [](const auto& check) { return check.first == "ScriptsSkip.fos-bin-client"; }));
        CHECK(std::ranges::any_of(checks, [](const auto& check) { return check.first == "ScriptsSkip.fos-bin-mapper"; }));
    }

    SECTION("BakesSelectedScriptTargets")
    {
        TestRig local_rig {};
        AddAngelScriptMetadataForAllSides(local_rig);
        local_rig.AddSourceFile("Scripts/Selected.fos", "namespace BakerScriptSelected { void Touch() {} }\n");

        AngelScriptBaker baker {local_rig.MakeContext("ScriptsSelected", [](string_view path, uint64_t) { return path.ends_with(".fos-bin-client") || path.ends_with(".fos-bin-mapper"); })};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));

        CHECK_FALSE(local_rig.Outputs.contains("ScriptsSelected.fos-bin-server"));
        CHECK(local_rig.Outputs.contains("ScriptsSelected.fos-bin-client"));
        CHECK(local_rig.Outputs.contains("ScriptsSelected.fos-bin-mapper"));
        CHECK(local_rig.Outputs.size() == 2);
    }

    SECTION("RegistersVerifyMacroWithoutCoreScripts")
    {
        TestRig local_rig {};
        local_rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());

        BakerServerEngine compiler_engine {local_rig.BakedFiles};
        REQUIRE_NOTHROW(CompileInlineScripts(&compiler_engine, "VerifyMacroScripts", {{"Scripts/VerifyMacro.fos", R"(
namespace VerifyMacro
{
    void Check(bool condition)
    {
        verify(condition, "Programmatic verify failed", 17, "context");
    }
}
)"}},
            [](string_view) { }));
    }

    SECTION("RejectsIncompatibleOrOversizedBytecodeContainers")
    {
        TestRig local_rig {};
        AddAngelScriptMetadataForAllSides(local_rig);
        BakerServerEngine compiler_engine {local_rig.BakedFiles};
        vector<uint8_t> valid {CompileInlineScripts(&compiler_engine, "ContainerTest", {{"Scripts/Container.fos", "namespace Container { void Touch() {} }"}}, [](string_view) { })};
        REQUIRE(valid.size() > 11);

        for (bool incompatible : {true, false}) {
            vector<uint8_t> malformed {valid};

            if (incompatible) {
                malformed[0] ^= 0xff;
            }
            else {
                uint32_t oversized {std::numeric_limits<uint32_t>::max()};
                memory::copy(malformed.data() + sizeof(uint32_t) + 3 * sizeof(uint8_t), &oversized, sizeof(oversized));
            }

            auto source {safe_alloc::make_unique<MemoryDataSource>("MalformedBytecode")};
            source->AddFile("ContainerTest.fos-bin-server", malformed);
            FileSystem resources {};
            resources.AddCustomSource(std::move(source));
            AngelScriptSettings settings {};
            AngelScriptBackend backend {&settings};
            backend.RegisterMetadata(&compiler_engine);
            CHECK_THROWS(backend.LoadBinaryScripts(resources));
        }
    }

    SECTION("RejectsBrokenScripts")
    {
        TestRig local_rig {};
        AddAngelScriptMetadataForAllSides(local_rig);
        local_rig.AddSourceFile("Scripts/Broken.fos", "namespace BakerScriptBroken { void Broken() { int value = ; } }\n");

        AngelScriptBaker baker {local_rig.MakeContext("ScriptsBroken", [](string_view path, uint64_t) { return path.ends_with(".fos-bin-server"); })};
        CHECK_THROWS_AS(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""), AngelScriptBakerException);
    }

    SECTION("DeduplicatesCompileMessagesAcrossTargets")
    {
        TestRig local_rig {};
        AddAngelScriptMetadataForAllSides(local_rig);
        local_rig.AddSourceFile("Scripts/DuplicateDiagnostic.fos", "namespace BakerScriptDuplicateDiagnostic { void Broken() { int value = ; } }\n");

        AngelScriptBaker baker {local_rig.MakeContext("ScriptsDuplicateDiagnostic", [](string_view path, uint64_t) { return path.ends_with(".fos-bin-client") || path.ends_with(".fos-bin-mapper"); })};
        CHECK_THROWS_AS(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""), AngelScriptBakerException);
    }

    SECTION("RethrowsUnexpectedErrorsInSyncMode")
    {
        TestRig local_rig {};
        local_rig.AddSourceFile("Scripts/MissingMetadata.fos", "namespace BakerScriptMissingMetadata { void Touch() {} }\n");

        AngelScriptBaker baker {local_rig.MakeContext("ScriptsMissingMetadataSync", [](string_view path, uint64_t) { return path.ends_with(".fos-bin-server"); })};
        CHECK_THROWS(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));
    }

    SECTION("AggregatesUnexpectedErrorsOutsideSyncMode")
    {
        TestRig local_rig {};
        local_rig.AddSourceFile("Scripts/MissingMetadata.fos", "namespace BakerScriptMissingMetadata { void Touch() {} }\n");

        auto context {local_rig.MakeContext("ScriptsMissingMetadataAsync", [](string_view path, uint64_t) { return path.ends_with(".fos-bin-server"); })};
        context->SetForceSyncMode(false);

        AngelScriptBaker baker {std::move(context)};
        CHECK_THROWS_AS(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""), AngelScriptBakerException);
    }

    SECTION("CompilerDiagnosticsUseSourceFileNameOnly")
    {
        TestRig local_rig {};
        local_rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());

        BakerServerEngine compiler_engine {local_rig.BakedFiles};
        vector<pair<string, string>> script_files {{"Scripts/Nested/BrokenScript.fos", "namespace BrokenScript\n{\nvoid Broken()\n{\n    int value = ;\n}\n}\n"}};
        vector<string> messages {};

        CHECK_THROWS_AS(CompileInlineScripts(&compiler_engine, "DiagnosticScripts", script_files, [&messages](string_view message) { messages.emplace_back(message); }), ScriptCompilerException);

        REQUIRE(!messages.empty());

        auto first_error {std::ranges::find_if(messages, [](const string& message) { return message.find("error") != string::npos; })};

        REQUIRE(first_error != messages.end());
        CHECK(first_error->starts_with("BrokenScript.fos("));
        CHECK(first_error->find("Scripts/Nested/") == string::npos);
    }
#endif
}

TEST_CASE("AngelScript mutable globals are disallowed")
{
#if FO_ANGELSCRIPT_SCRIPTING
    using namespace BakerTests;

    // Defaults: AngelScriptSettings::MutableGlobalsAllowedNamespaces is empty, so no namespace is exempt.
    // The gate must fire for any non-const module-level global
    TestRig rig {};
    rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());

    {
        BakerServerEngine compiler_engine {rig.BakedFiles};
        REQUIRE_THROWS_WITH(CompileInlineScripts(&compiler_engine, rig.Settings, "MutableGlobalScripts", {{"Scripts/MutableGlobal.fos", "namespace MutableGlobal\n{\nint Value = 1;\n}\n"}}, [](string_view) { }), Catch::Matchers::ContainsSubstring("mutable global variable"));
    }

    {
        BakerServerEngine compiler_engine {rig.BakedFiles};
        REQUIRE_NOTHROW(CompileInlineScripts(&compiler_engine, rig.Settings, "ConstGlobalScripts", {{"Scripts/ConstGlobal.fos", "namespace ConstGlobal\n{\nconst int Value = 1;\nconst int[] Values = {1, 2, 3};\n}\n"}}, [](string_view) { }));
    }
#endif
}

TEST_CASE("AngelScriptNestedSettingsBake")
{
    using namespace BakerTests;

    TestRig rig {};
    auto metadata {MakeMetadataBlob({{"Setting", {{"Example.Value", "int32"}, {"Android.GradleDependency.Sample", "string"}, {"Android.ManifestMetaData.Value", "string"}, {"Example.Deep.Level.Enabled", "bool"}, {"Ungrouped", "string"}}}})};

    for (string_view side : {"server", "client", "mapper"}) {
        rig.AddBakedFile(strex("Metadata.fometa-{}", side).str(), metadata);
    }

    rig.AddSourceFile("Scripts/Nested.fos", R"(
namespace NestedSettings
{
    bool Read()
    {
        return Settings.Example.Value == 7 && Settings.Example.Deep.Level.Enabled &&
            Settings.Android.GradleDependency.Sample == "sample:dependency:1" &&
            Settings.Android.ManifestMetaData.Value == "metadata" && Settings.Ungrouped == "legacy";
    }
}
)");
    AngelScriptBaker baker {rig.MakeContext("NestedSettings")};
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

    for (string_view side : {"server", "client", "mapper"}) {
        CHECK_FALSE(rig.Outputs.at(strex("NestedSettings.fos-bin-{}", side).str()).empty());
    }
}

TEST_CASE("AngelScriptNestedSettingsDistinctGroupPaths")
{
    using namespace BakerTests;

    TestRig rig {};
    auto metadata {MakeMetadataBlob({{"Setting", {{"SettingsPath.A_B.Value", "string"}, {"SettingsPath.A.B.Value", "string"}}}})};

    for (string_view side : {"server", "client", "mapper"}) {
        rig.AddBakedFile(strex("Metadata.fometa-{}", side).str(), metadata);
    }

    rig.AddSourceFile("Scripts/Distinct.fos", "bool Distinct() { return Settings.SettingsPath.A_B.Value != Settings.SettingsPath.A.B.Value; }\n");
    AngelScriptBaker baker {rig.MakeContext("DistinctSettings")};
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
    CHECK(rig.Outputs.size() == 3);
}

TEST_CASE("AngelScriptNestedSettingsRejectsEmptySegments")
{
    using namespace BakerTests;

    string name {GENERATE(string {".Android.Name"}, string {"Android..Name"}, string {"Android.Name."}, string {})};
    CAPTURE(name);
    TestRig rig {};
    rig.AddBakedFile("Metadata.fometa-server", MakeMetadataBlob({{"Setting", {{name, "string"}}}}));
    rig.AddSourceFile("Scripts/Invalid.fos", "void Read() {}\n");
    AngelScriptBaker baker {rig.MakeContext("InvalidSettings", [](string_view path, uint64_t) { return path.ends_with(".fos-bin-server"); })};
    CHECK_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Setting path"));
}

TEST_CASE("AngelScriptNestedSettingsRejectsPropertyGroupCollision")
{
    using namespace BakerTests;

    string nested_setting {GENERATE(string {"Android.Group.Name"}, string {"Network.ServerPort.Name"})};
    CAPTURE(nested_setting);
    TestRig rig {};
    rig.AddBakedFile("Metadata.fometa-server", MakeMetadataBlob({{"Setting", {{"Android.Group", "string"}, {nested_setting, "string"}}}}));
    rig.AddSourceFile("Scripts/Collision.fos", "void Read() {}\n");
    AngelScriptBaker baker {rig.MakeContext("CollisionSettings", [](string_view path, uint64_t) { return path.ends_with(".fos-bin-server"); })};
    CHECK_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("both a property and a group"));
}

TEST_CASE("AngelScriptNestedSettingsKeepsBuiltinsReadOnly")
{
    using namespace BakerTests;

    TestRig rig {};
    AddAngelScriptMetadataForAllSides(rig);
    rig.AddSourceFile("Scripts/ReadOnly.fos", "void Write() { Settings.Network.ServerPort = 1234; }\n");
    AngelScriptBaker baker {rig.MakeContext("ReadOnlySettings")};
    CHECK_THROWS_AS(baker.BakeFiles(rig.GetAllSourceFiles(), ""), AngelScriptBakerException);
}

TEST_CASE("AngelScriptReadsOnlyEngineSettingsOfItsSide")
{
    using namespace BakerTests;

    string side {GENERATE(string {"server"}, string {"client"}, string {"mapper"})};
    CAPTURE(side);

    vector<pair<string_view, vector<string_view>>> reads {
        {"string value = Settings.Common.GameName;", {"server", "client", "mapper"}},
        {"bool value = Settings.ServerNetwork.EnableUdp;", {"server"}},
        {"string value = Settings.Baking.BakeOutput;", {"server"}},
        {"bool value = Settings.Render.VSync;", {"client", "mapper"}},
        {"int value = Settings.Mapper.ConsoleHistorySize;", {"mapper"}},
    };

    for (const auto& [read, readable_sides] : reads) {
        CAPTURE(read);
        TestRig rig {};
        AddAngelScriptMetadataForAllSides(rig);
        rig.AddSourceFile("Scripts/Read.fos", strex("void Read() {{ {} }}\n", read));
        AngelScriptBaker baker {rig.MakeContext("SideSettings", [&side](string_view path, uint64_t) { return path.ends_with(strex(".fos-bin-{}", side).str()); })};

        if (vec_exists(readable_sides, string_view {side})) {
            CHECK_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
            CHECK(rig.Outputs.contains(strex("SideSettings.fos-bin-{}", side).str()));
        }
        else {
            CHECK_THROWS_AS(baker.BakeFiles(rig.GetAllSourceFiles(), ""), AngelScriptBakerException);
        }
    }
}

TEST_CASE("AngelScriptNestedSettingsRejectsOldGroupTypeNames")
{
    using namespace BakerTests;

    TestRig rig {};
    rig.AddBakedFile("Metadata.fometa-server", MakeMetadataBlob({{"Setting", {{"Android.GradleDependency.Sample", "string"}}}}));
    rig.AddSourceFile("Scripts/OldType.fos", "string Hold() { GlobalSettingsGroup_Android_GradleDependency value = Settings.Android.GradleDependency; return value.Sample; }\n");
    AngelScriptBaker baker {rig.MakeContext("OldGroupType", [](string_view path, uint64_t) { return path.ends_with(".fos-bin-server"); })};
    CHECK_THROWS_AS(baker.BakeFiles(rig.GetAllSourceFiles(), ""), AngelScriptBakerException);
}

FO_END_NAMESPACE

#endif
