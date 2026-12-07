// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "EngineBase.h"
#include "FileSystem.h"
#include "ImageRecipe.h"
#include "SpriteGeometry.h"
#include "SpriteGeometryBaker.h"
#include "Test_BakerHelpers.h"

FO_BEGIN_NAMESPACE

static constexpr string_view GEOMETRY_INDEX_PATH {"SpriteGeometry/TestPack.foinfo"};

static auto MakeIndexTestEntries() -> vector<SpriteGeometryFileEntry>
{
    SpriteGeometryAngle multi_hex {};
    multi_hex.Angle = 30;
    multi_hex.GroundShift = {1.5f, -2.25f};
    multi_hex.ScreenShift = {2, -1};
    multi_hex.MultihexLines = {0, 1, 3, 2};
    multi_hex.StripCuts = {-32, 0};
    multi_hex.StripHexes = {0, 1, 2};

    SpriteGeometryAngle single_hex {};
    single_hex.Angle = 90;
    single_hex.StripHexes = {0};

    SpriteGeometryAngle other {};
    other.Angle = 0;
    other.GroundShift = {-0.125f, 7.0f};
    other.ScreenShift = {-3, 4};
    other.MultihexLines = {5, 1};
    other.StripCuts = {16};
    other.StripHexes = {1, 0};

    SpriteGeometryFileEntry bench {};
    bench.SourcePath = "gfx/bench.fofrm";
    bench.ResourcePath = "gfx/bench.fofrm";
    bench.Geometry.Box = {64.0f, 28.5f, 20.0f};
    bench.Geometry.FootprintCoverage = 50;
    bench.Geometry.Angles = {multi_hex, single_hex};

    SpriteGeometryFileEntry crate {};
    crate.SourcePath = "gfx/crate.fofrm";
    crate.ResourcePath = "gfx/crate.fofrm";
    crate.Geometry.Box = {10.0f, 12.0f, 3.5f, 25.5f};
    crate.Geometry.FootprintCoverage = 75;
    crate.Geometry.Angles = {other};

    return {bench, crate};
}

static void CheckAngleEqual(const SpriteGeometryAngle& actual, const SpriteGeometryAngle& expected)
{
    CHECK(actual.Angle == expected.Angle);
    CHECK(actual.GroundShift.x == expected.GroundShift.x);
    CHECK(actual.GroundShift.y == expected.GroundShift.y);
    CHECK(actual.ScreenShift == expected.ScreenShift);
    CHECK(actual.MultihexLines == expected.MultihexLines);
    CHECK(actual.StripCuts == expected.StripCuts);
    CHECK(actual.StripHexes == expected.StripHexes);
}

static void CheckGeometryEqual(const SpriteGeometry& actual, const SpriteGeometry& expected)
{
    CHECK(actual.Box.Width == expected.Box.Width);
    CHECK(actual.Box.Depth == expected.Box.Depth);
    CHECK(actual.Box.Height == expected.Box.Height);
    CHECK(actual.Box.Yaw == expected.Box.Yaw);
    CHECK(actual.FootprintCoverage == expected.FootprintCoverage);
    REQUIRE(actual.Angles.size() == expected.Angles.size());

    for (size_t i {0}; i < expected.Angles.size(); i++) {
        CheckAngleEqual(actual.Angles[i], expected.Angles[i]);
    }
}

// Replaces the value of the first line that starts with the key
static auto ReplaceIndexValue(string text, string_view key, string_view value) -> string
{
    string marker {strex("\n{} = ", key).str()};
    size_t begin {text.find(marker)};
    REQUIRE(begin != string::npos);

    size_t value_begin {begin + marker.size()};
    size_t value_end {text.find('\n', value_begin)};
    REQUIRE(value_end != string::npos);

    text.replace(value_begin, value_end - value_begin, string {value});

    return text;
}

// Packs are listed by priority; a mounted source takes precedence over the earlier ones, so they are mounted in reverse
static auto MakeGeometryFiles(const vector<pair<string, string>>& packs) -> FileSystem
{
    FileSystem resources {};

    for (const auto& [pack_name, content] : packs | std::views::reverse) {
        auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>(strex("{}Pack", pack_name).str())};
        source->AddFile(strex("{}/{}.foinfo", SPRITE_GEOMETRY_DIRECTORY, pack_name).str(), content);
        resources.AddCustomSource(std::move(source));
    }

    return resources;
}

static void AddBenchFofrm(BakerTests::TestRig& rig)
{
    rig.AddSourceFile("gfx/bench.fofrm", "GeometryBox = 64 28 20\n[DirAngle 30]\nFrame = a.tga\n[DirAngle 90]\nFrame = b.tga\n");
    rig.AddSourceFile("gfx/plain.fofrm", "Frame = a.tga\n");
}

static auto ReadBakedIndex(const BakerTests::TestRig& rig) -> vector<SpriteGeometryFileEntry>
{
    REQUIRE(rig.Outputs.contains(string {GEOMETRY_INDEX_PATH}));

    return SpriteGeometryHelper::ReadFile(GEOMETRY_INDEX_PATH, rig.GetOutputText(GEOMETRY_INDEX_PATH));
}

TEST_CASE("SpriteGeometryIndexFile")
{
    SECTION("RoundTrip")
    {
        vector<SpriteGeometryFileEntry> entries {MakeIndexTestEntries()};
        vector<SpriteGeometryFileEntry> reversed {entries.rbegin(), entries.rend()};

        string text {SpriteGeometryHelper::WriteFile(reversed)};
        vector<SpriteGeometryFileEntry> read {SpriteGeometryHelper::ReadFile("SpriteGeometry/Test.foinfo", text)};

        REQUIRE(read.size() == entries.size());

        for (size_t i {0}; i < entries.size(); i++) {
            CHECK(read[i].SourcePath == entries[i].SourcePath);
            CHECK(read[i].ResourcePath == entries[i].ResourcePath);
            CheckGeometryEqual(read[i].Geometry, entries[i].Geometry);
        }
    }

    SECTION("WritesYawOnlyWhenItIsNotZero")
    {
        string text {SpriteGeometryHelper::WriteFile(MakeIndexTestEntries())};

        // The unyawed bench keeps the three-number line, so existing indexes stay byte for byte the same
        CHECK(text.contains("\nGeometryBox = 64 28.5 20\n"));
        CHECK(text.contains("\nGeometryBox = 10 12 3.5 25.5\n"));
    }

    SECTION("ReadsAnIndexWithoutYawAsZeroYaw")
    {
        string text {SpriteGeometryHelper::WriteFile(MakeIndexTestEntries())};
        vector<SpriteGeometryFileEntry> read {SpriteGeometryHelper::ReadFile("SpriteGeometry/Test.foinfo", text)};

        REQUIRE(read.size() == 2);
        CHECK(read[0].Geometry.Box.Yaw == 0.0f);
        CHECK(read[1].Geometry.Box.Yaw == 25.5f);
    }

    SECTION("RejectsInvalidBoxYaw")
    {
        string text {SpriteGeometryHelper::WriteFile(MakeIndexTestEntries())};

        // The first entry is gfx/bench.fofrm
        CHECK_NOTHROW(SpriteGeometryHelper::ReadFile("SpriteGeometry/Test.foinfo", ReplaceIndexValue(text, "GeometryBox", "64 28.5 20 359.5")));

        for (string_view box : {"64 28.5 20 360", "64 28.5 20 -1", "64 28.5 20 nan", "64 28.5 20 inf", "64 28.5 20 abc", "64 28.5 20 1 2", "64 28.5"}) {
            CAPTURE(box);
            CHECK_THROWS_AS(SpriteGeometryHelper::ReadFile("SpriteGeometry/Test.foinfo", ReplaceIndexValue(text, "GeometryBox", box)), VerificationException);
        }

        for (float32_t yaw : {std::numeric_limits<float32_t>::quiet_NaN(), std::numeric_limits<float32_t>::infinity(), -1.0f, 360.0f}) {
            CAPTURE(yaw);
            vector<SpriteGeometryFileEntry> entries {MakeIndexTestEntries()};
            entries[0].Geometry.Box.Yaw = yaw;

            CHECK_THROWS_AS(SpriteGeometryHelper::WriteFile(entries), VerificationException);
        }
    }

    SECTION("RejectsOtherVersion")
    {
        string text {SpriteGeometryHelper::WriteFile(MakeIndexTestEntries())};
        text = ReplaceIndexValue(text, "GeometryVersion", "2");

        CHECK_THROWS_AS(SpriteGeometryHelper::ReadFile("SpriteGeometry/Test.foinfo", text), VerificationException);
    }

    SECTION("RejectsTheKeyWithoutTheDirPrefix")
    {
        string text {SpriteGeometryHelper::WriteFile(MakeIndexTestEntries())};
        size_t position {text.find("DirAngles = ")};
        REQUIRE(position != string::npos);
        text.replace(position, string_view {"DirAngles"}.size(), "Angles");

        CHECK_THROWS_AS(SpriteGeometryHelper::ReadFile("SpriteGeometry/Test.foinfo", text), VerificationException);
    }

    SECTION("RejectsDuplicateSource")
    {
        string text {SpriteGeometryHelper::WriteFile(MakeIndexTestEntries())};
        string duplicate {text};
        size_t position {duplicate.rfind("SourcePath = gfx/crate.fofrm")};
        REQUIRE(position != string::npos);
        duplicate.replace(position, string_view {"SourcePath = gfx/crate.fofrm"}.size(), "SourcePath = gfx/bench.fofrm");

        CHECK_THROWS_AS(SpriteGeometryHelper::ReadFile("SpriteGeometry/Test.foinfo", duplicate), VerificationException);

        vector<SpriteGeometryFileEntry> entries {MakeIndexTestEntries()};
        entries[1].SourcePath = entries[0].SourcePath;

        CHECK_THROWS_AS(SpriteGeometryHelper::WriteFile(entries), VerificationException);
    }

    SECTION("RejectsMismatchedStripArrays")
    {
        string text {SpriteGeometryHelper::WriteFile(MakeIndexTestEntries())};

        // The first entry is gfx/bench.fofrm: two angles with 3 and 1 strip hexes
        CHECK_THROWS_AS(SpriteGeometryHelper::ReadFile("SpriteGeometry/Test.foinfo", ReplaceIndexValue(text, "StripCuts", "-32")), VerificationException);
        CHECK_THROWS_AS(SpriteGeometryHelper::ReadFile("SpriteGeometry/Test.foinfo", ReplaceIndexValue(text, "StripCounts", "2 1")), VerificationException);
        CHECK_THROWS_AS(SpriteGeometryHelper::ReadFile("SpriteGeometry/Test.foinfo", ReplaceIndexValue(text, "StripHexes", "0 1 2 0 0")), VerificationException);

        vector<SpriteGeometryFileEntry> entries {MakeIndexTestEntries()};
        entries[0].Geometry.Angles[0].StripCuts.clear();

        CHECK_THROWS_AS(SpriteGeometryHelper::WriteFile(entries), VerificationException);
    }

    SECTION("RejectsFootprintReferencesOutsideTheWalk")
    {
        string text {SpriteGeometryHelper::WriteFile(MakeIndexTestEntries())};

        // The first entry is gfx/bench.fofrm: lines 0 1 3 2 walk three hexes at angle 30, angle 90 has only the main hex
        CHECK_NOTHROW(SpriteGeometryHelper::ReadFile("SpriteGeometry/Test.foinfo", ReplaceIndexValue(text, "StripHexes", "0 2 1 0")));
        CHECK_THROWS_AS(SpriteGeometryHelper::ReadFile("SpriteGeometry/Test.foinfo", ReplaceIndexValue(text, "StripHexes", "0 1 3 0")), VerificationException);
        CHECK_THROWS_AS(SpriteGeometryHelper::ReadFile("SpriteGeometry/Test.foinfo", ReplaceIndexValue(text, "StripHexes", "0 1 2 1")), VerificationException);
        CHECK_NOTHROW(SpriteGeometryHelper::ReadFile("SpriteGeometry/Test.foinfo", ReplaceIndexValue(text, "Lines", strex("{} 1 3 2", GameSettings::MAP_DIR_COUNT - 1).str())));
        CHECK_THROWS_AS(SpriteGeometryHelper::ReadFile("SpriteGeometry/Test.foinfo", ReplaceIndexValue(text, "Lines", strex("{} 1 3 2", GameSettings::MAP_DIR_COUNT).str())), VerificationException);
        CHECK_THROWS_AS(SpriteGeometryHelper::ReadFile("SpriteGeometry/Test.foinfo", ReplaceIndexValue(text, "Lines", "0 1 255 2")), VerificationException);

        vector<SpriteGeometryFileEntry> far_hex {MakeIndexTestEntries()};
        far_hex[0].Geometry.Angles[0].StripHexes = {0, 1, 3};

        CHECK_THROWS_AS(SpriteGeometryHelper::WriteFile(far_hex), VerificationException);

        vector<SpriteGeometryFileEntry> bad_dir {MakeIndexTestEntries()};
        bad_dir[0].Geometry.Angles[0].MultihexLines[0] = numeric_cast<uint8_t>(GameSettings::MAP_DIR_COUNT);

        CHECK_THROWS_AS(SpriteGeometryHelper::WriteFile(bad_dir), VerificationException);
    }
}

TEST_CASE("SpriteGeometryBaker")
{
    using namespace BakerTests;

    SECTION("BakesIndexFromFofrmBoxes")
    {
        TestRig rig {};
        AddBenchFofrm(rig);

        SpriteGeometryBaker baker {rig.MakeContext()};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        vector<SpriteGeometryFileEntry> entries {ReadBakedIndex(rig)};
        REQUIRE(entries.size() == 1);
        CHECK(entries[0].SourcePath == "gfx/bench.fofrm");
        CHECK(entries[0].ResourcePath == "gfx/bench.fofrm");

        const SpriteGeometry& geometry {entries[0].Geometry};
        CHECK(geometry.Box.Width == 64.0f);
        CHECK(geometry.Box.Depth == 28.0f);
        CHECK(geometry.Box.Height == 20.0f);
        CHECK(geometry.FootprintCoverage == 50);
        REQUIRE(geometry.Angles.size() == 2);

        CheckAngleEqual(geometry.Angles[0], SpriteGeometryHelper::ComputeAngle(geometry.Box, 30, 50));
        CheckAngleEqual(geometry.Angles[1], SpriteGeometryHelper::ComputeAngle(geometry.Box, 90, 50));
    }

    SECTION("BakesBoxYawIntoTheIndexAndPlacementsOfTheRotatedBase")
    {
        TestRig rig {};
        rig.AddSourceFile("gfx/bench.fofrm", "GeometryBox = 64 28 20 40\n[DirAngle 30]\nFrame = a.tga\n[DirAngle 90]\nFrame = b.tga\n");

        SpriteGeometryBaker baker {rig.MakeContext()};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        vector<SpriteGeometryFileEntry> entries {ReadBakedIndex(rig)};
        REQUIRE(entries.size() == 1);

        const SpriteGeometry& geometry {entries[0].Geometry};
        CHECK(geometry.Box.Width == 64.0f);
        CHECK(geometry.Box.Depth == 28.0f);
        CHECK(geometry.Box.Height == 20.0f);
        CHECK(geometry.Box.Yaw == 40.0f);
        REQUIRE(geometry.Angles.size() == 2);

        // The angle keys stay the facing; the yaw is only the offset of the box
        CHECK(geometry.Angles[0].Angle == 30);
        CHECK(geometry.Angles[1].Angle == 90);

        SpriteGeometryBox plain {.Width = 64.0f, .Depth = 28.0f, .Height = 20.0f};
        CheckAngleEqual(geometry.Angles[0], SpriteGeometryHelper::ComputeAngle(geometry.Box, 30, 50));
        CheckAngleEqual(geometry.Angles[1], SpriteGeometryHelper::ComputeAngle(geometry.Box, 90, 50));

        SpriteGeometryAngle same_as_unyawed {SpriteGeometryHelper::ComputeAngle(plain, 70, 50)};
        same_as_unyawed.Angle = 30;
        CheckAngleEqual(geometry.Angles[0], same_as_unyawed);
    }

    SECTION("NormalizesBoxYawBeforeTheIndex")
    {
        TestRig rig {};
        rig.AddSourceFile("gfx/bench.fofrm", "GeometryBox = 64 28 20 -30\n[DirAngle 30]\nFrame = a.tga\n");

        SpriteGeometryBaker baker {rig.MakeContext()};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        vector<SpriteGeometryFileEntry> entries {ReadBakedIndex(rig)};
        REQUIRE(entries.size() == 1);
        CHECK(entries[0].Geometry.Box.Yaw == 330.0f);
    }

    SECTION("UsesFootprintCoverageSetting")
    {
        TestRig rig {};
        AddBenchFofrm(rig);
        OverrideSetting(rig.Settings.Baking.FootprintCoverage, 95);

        SpriteGeometryBaker baker {rig.MakeContext()};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        vector<SpriteGeometryFileEntry> entries {ReadBakedIndex(rig)};
        REQUIRE(entries.size() == 1);
        CHECK(entries[0].Geometry.FootprintCoverage == 95);
        REQUIRE(entries[0].Geometry.Angles.size() == 2);

        for (const SpriteGeometryAngle& angle : entries[0].Geometry.Angles) {
            CHECK(angle.MultihexLines.empty());
        }
    }

    SECTION("RejectsCoverageOutOfRange")
    {
        for (int32_t coverage : {0, 101}) {
            CAPTURE(coverage);
            TestRig rig {};
            AddBenchFofrm(rig);
            OverrideSetting(rig.Settings.Baking.FootprintCoverage, coverage);

            SpriteGeometryBaker baker {rig.MakeContext()};
            CHECK_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Baking.FootprintCoverage must be within 1..100"));
            CHECK(rig.Outputs.empty());
        }
    }

    SECTION("PublishesEmptyIndexWithoutBoxes")
    {
        TestRig rig {};
        rig.AddSourceFile("gfx/plain.fofrm", "Frame = a.tga\n");

        SpriteGeometryBaker baker {rig.MakeContext()};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        CHECK(ReadBakedIndex(rig).empty());
    }

    SECTION("RebakesWhenCoverageChanges")
    {
        TestRig rig {};
        AddBenchFofrm(rig);

        SpriteGeometryBaker first_baker {rig.MakeContext()};
        first_baker.BakeFiles(rig.GetAllSourceFiles(), "");
        string previous_index {rig.GetOutputText(GEOMETRY_INDEX_PATH)};

        FileSystem pack_files {MakeGeometryFiles({{"TestPack", previous_index}})};
        auto skip_everything {[](string_view, uint64_t) { return false; }};

        // The checker alone would keep the output, and unchanged inputs and settings keep it
        BakingContextOptions unchanged_options {rig.MakeContextOptions("TestPack", skip_everything)};
        unchanged_options.PackBakedFiles = make_nptr(&pack_files);
        SpriteGeometryBaker unchanged_baker {safe_alloc::make_shared<BakingContext>(std::move(unchanged_options))};
        unchanged_baker.BakeFiles(rig.GetAllSourceFiles(), "");

        CHECK(rig.Outputs.empty());

        OverrideSetting(rig.Settings.Baking.FootprintCoverage, 80);

        BakingContextOptions changed_options {rig.MakeContextOptions("TestPack", skip_everything)};
        changed_options.PackBakedFiles = make_nptr(&pack_files);
        SpriteGeometryBaker changed_baker {safe_alloc::make_shared<BakingContext>(std::move(changed_options))};
        changed_baker.BakeFiles(rig.GetAllSourceFiles(), "");

        vector<SpriteGeometryFileEntry> entries {ReadBakedIndex(rig)};
        REQUIRE(entries.size() == 1);
        CHECK(entries[0].Geometry.FootprintCoverage == 80);
    }

    SECTION("RebakesWhenBoxIsRemoved")
    {
        TestRig rig {};
        AddBenchFofrm(rig);

        SpriteGeometryBaker first_baker {rig.MakeContext()};
        first_baker.BakeFiles(rig.GetAllSourceFiles(), "");
        string previous_index {rig.GetOutputText(GEOMETRY_INDEX_PATH)};

        FileSystem pack_files {MakeGeometryFiles({{"TestPack", previous_index}})};
        TestRig changed_rig {};
        changed_rig.AddSourceFile("gfx/plain.fofrm", "Frame = a.tga\n");

        BakingContextOptions options {changed_rig.MakeContextOptions("TestPack", [](string_view, uint64_t) { return false; })};
        options.PackBakedFiles = make_nptr(&pack_files);
        SpriteGeometryBaker baker {safe_alloc::make_shared<BakingContext>(std::move(options))};
        baker.BakeFiles(changed_rig.GetAllSourceFiles(), "");

        CHECK(ReadBakedIndex(changed_rig).empty());
    }

    SECTION("IgnoresOtherTargetPaths")
    {
        TestRig rig {};
        AddBenchFofrm(rig);

        SpriteGeometryBaker baker {rig.MakeContext()};
        baker.BakeFiles(rig.GetAllSourceFiles(), "gfx/bench.fofrm");

        CHECK(rig.Outputs.empty());

        baker.BakeFiles(rig.GetAllSourceFiles(), GEOMETRY_INDEX_PATH);

        CHECK(rig.Outputs.contains(string {GEOMETRY_INDEX_PATH}));
    }
}

TEST_CASE("ImageRecipeBoxYaw")
{
    static constexpr string_view ANGLES {"\n[DirAngle 30]\nFrame = a.tga\n"};

    auto parse_box {[](string_view box_value) {
        ImageRecipe recipe {ParseImageRecipe("gfx/bench.fofrm", strex("GeometryBox = {}{}", box_value, ANGLES).str())};
        REQUIRE(recipe.Box.has_value());

        return recipe.Box.value();
    }};

    SECTION("YawIsOptionalAndDefaultsToZero")
    {
        SpriteGeometryBox box {parse_box("64 28 20")};
        CHECK(box.Width == 64.0f);
        CHECK(box.Depth == 28.0f);
        CHECK(box.Height == 20.0f);
        CHECK(box.Yaw == 0.0f);
    }

    SECTION("ExplicitYawIsKept")
    {
        SpriteGeometryBox box {parse_box("64 28 20 12.5")};
        CHECK(box.Width == 64.0f);
        CHECK(box.Depth == 28.0f);
        CHECK(box.Height == 20.0f);
        CHECK(box.Yaw == 12.5f);
        CHECK(parse_box("64 28 20 0").Yaw == 0.0f);
    }

    SECTION("YawIsNormalizedIntoTheCanonicalRange")
    {
        CHECK(parse_box("64 28 20 360").Yaw == 0.0f);
        CHECK(parse_box("64 28 20 390").Yaw == 30.0f);
        CHECK(parse_box("64 28 20 -30").Yaw == 330.0f);
        CHECK(parse_box("64 28 20 -0").Yaw == 0.0f);
    }

    SECTION("RejectsInvalidYawAndNumberCount")
    {
        for (string_view box : {"64 28 20 nan", "64 28 20 inf", "64 28 20 -inf", "64 28 20 abc", "64 28 20 1e999", "64 28 20 30 5", "64 28", "64"}) {
            CAPTURE(box);
            CHECK_THROWS_WITH(ParseImageRecipe("gfx/bench.fofrm", strex("GeometryBox = {}{}", box, ANGLES).str()), Catch::Matchers::ContainsSubstring("FOFRM GeometryBox requires three positive finite numbers and an optional finite yaw"));
        }
    }

    SECTION("SizesStayPositive")
    {
        for (string_view box : {"0 28 20 30", "64 -1 20 30", "64 28 0 30"}) {
            CAPTURE(box);
            CHECK_THROWS_WITH(ParseImageRecipe("gfx/bench.fofrm", strex("GeometryBox = {}{}", box, ANGLES).str()), Catch::Matchers::ContainsSubstring("FOFRM GeometryBox requires three positive finite numbers"));
        }
    }
}

TEST_CASE("EngineMetadataSpriteGeometry")
{
    vector<SpriteGeometryFileEntry> entries {MakeIndexTestEntries()};
    vector<SpriteGeometryFileEntry> shadowing {entries[0]};
    shadowing[0].Geometry.Angles.resize(1);
    shadowing[0].Geometry.FootprintCoverage = 99;

    SECTION("ReturnsRegisteredGeometry")
    {
        EngineMetadata meta {[] { }};
        FileSystem resources {MakeGeometryFiles({{"First", SpriteGeometryHelper::WriteFile(entries)}})};
        meta.RegisterSpriteGeometry(resources);

        auto bench {meta.GetSpriteGeometry(meta.Hashes.to_hashed_string("gfx/bench.fofrm"))};
        REQUIRE(static_cast<bool>(bench));
        CheckGeometryEqual(*bench, entries[0].Geometry);
        CHECK(bench->Angles.size() == 2);

        CHECK_FALSE(static_cast<bool>(meta.GetSpriteGeometry(meta.Hashes.to_hashed_string("gfx/missing.fofrm"))));
    }

    SECTION("MostRecentlyMountedPackWinsOnDuplicate")
    {
        EngineMetadata meta {[] { }};
        FileSystem resources {MakeGeometryFiles({{"First", SpriteGeometryHelper::WriteFile(entries)}, {"Second", SpriteGeometryHelper::WriteFile(shadowing)}})};
        meta.RegisterSpriteGeometry(resources);

        auto bench {meta.GetSpriteGeometry(meta.Hashes.to_hashed_string("gfx/bench.fofrm"))};
        REQUIRE(static_cast<bool>(bench));
        CHECK(bench->Angles.size() == 2);
        CHECK(bench->FootprintCoverage == 50);
    }

    SECTION("MalformedIndexThrows")
    {
        string malformed {ReplaceIndexValue(SpriteGeometryHelper::WriteFile(entries), "StripHexes", "0 1 3 0")};
        FileSystem resources {MakeGeometryFiles({{"First", SpriteGeometryHelper::WriteFile(shadowing)}, {"Second", malformed}})};
        EngineMetadata meta {[] { }};

        CHECK_THROWS_AS(SpriteGeometryHelper::ReadAll(resources, meta.Hashes), VerificationException);
        CHECK_THROWS_AS(meta.RegisterSpriteGeometry(resources), VerificationException);
    }

    SECTION("RejectsRegistrationAfterFinalize")
    {
        EngineMetadata meta {[] { }};
        FileSystem resources {MakeGeometryFiles({{"First", SpriteGeometryHelper::WriteFile(entries)}})};
        meta.FinalizeRegistration();

        CHECK_THROWS_AS(meta.RegisterSpriteGeometry(resources), VerificationException);
        CHECK_FALSE(static_cast<bool>(meta.GetSpriteGeometry(meta.Hashes.to_hashed_string("gfx/bench.fofrm"))));
    }

    SECTION("EmptyWithoutIndex")
    {
        EngineMetadata meta {[] { }};
        FileSystem resources {};
        meta.RegisterSpriteGeometry(resources);

        CHECK_FALSE(static_cast<bool>(meta.GetSpriteGeometry(meta.Hashes.to_hashed_string("gfx/bench.fofrm"))));
    }
}

FO_END_NAMESPACE
