// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "ProtoTextBaker.h"
#include "Test_BakerHelpers.h"
#include "TextBaker.h"

FO_BEGIN_NAMESPACE

// A project convention for the tests: an entry naming `Item` first is a text of the item it names next
static auto BindItemTexts(const FotxtEntry& entry, const RawTextSource& source) -> RawTextBinding
{
    if (entry.Key1 != "Item") {
        return RawTextBinding {.Kind = RawTextKind::PackText};
    }
    if (IsProtoExcluded(*source.Excluded, entry.Key1, entry.Key2)) {
        return RawTextBinding {.Kind = RawTextKind::Dropped};
    }

    return RawTextBinding {.Kind = RawTextKind::ProtoText, .ProtoType = entry.Key1, .ProtoName = entry.Key2, .Key2 = entry.Key3, .Key3 = entry.Key4};
}

static auto LoadPackSize(const BakerTests::TestRig& rig, string_view path, string_view collection) -> size_t
{
    hash_storage hashes {};
    TextPack pack {&hashes};
    REQUIRE(pack.LoadFromBinaryData(rig.Outputs.at(string(path)), collection));
    return pack.GetSize();
}

TEST_CASE("TextBaker")
{
    using namespace BakerTests;

    SECTION("RejectsEmptyBakeLanguages")
    {
        TestRig rig {};
        OverrideSetting(rig.Settings.Baking.BakeLanguages, vector<string> {});

        CHECK_THROWS_AS(TextBaker(rig.MakeContext("CorePack")), TextBakerException);
    }

    SECTION("IgnoresNonTextSourceFiles")
    {
        TestRig rig {};
        rig.AddSourceFile("Readme.txt", "not a text pack", 7);

        TextBaker baker {rig.MakeContext("CorePack")};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        CHECK(rig.Outputs.empty());
    }

    SECTION("BakesTextPackToBinary")
    {
        TestRig rig {};
        rig.AddSourceFile("Game.engl.fotxt", "# Test pack\n\n1 = \"Hello wasteland\"\n", 7);

        TextBaker baker {rig.MakeContext("CorePack")};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        REQUIRE(rig.Outputs.size() == 1);
        CHECK(rig.Outputs.contains("CorePack.Game.engl.fotxt-bin"));
        CHECK_FALSE(rig.Outputs.at("CorePack.Game.engl.fotxt-bin").empty());
    }

    SECTION("BakesCollectionsOutsideTheClientListForTheServerAlone")
    {
        TestRig rig {};
        OverrideSetting(rig.Settings.Baking.ClientTextCollections, vector<string> {"Game"});
        rig.AddSourceFile("Game.engl.fotxt", "1 = \"Hello wasteland\"\n", 7);
        rig.AddSourceFile("Dialogs.engl.fotxt", "Speech 1 = \"Halt\"\n", 7);

        TextBaker baker {rig.MakeContext("CorePack")};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        REQUIRE(rig.Outputs.size() == 2);
        CHECK(rig.Outputs.contains("CorePack.Game.engl.fotxt-bin"));
        CHECK(rig.Outputs.contains("CorePack.Dialogs.engl.fotxt-bin-server"));

        // Only the server reads the second extension, so the client never loads those entries
        auto context {rig.MakeContext("CorePack")};
        CHECK(context->GetTextOutputName("Dialogs", "russ") == "CorePack.Dialogs.russ.fotxt-bin-server");
        CHECK(context->GetTextOutputName("Game", "russ") == "CorePack.Game.russ.fotxt-bin");
    }

    SECTION("SetupBakersReturnsRequestedBaker")
    {
        TestRig rig {};
        auto bakers {MakeRequestedBakers({string(TextBaker::NAME)}, rig)};

        REQUIRE(bakers.size() == 1);
        CHECK(bakers.front()->GetName() == TextBaker::NAME);
        CHECK(bakers.front()->GetOrder() == 4);
    }

    SECTION("SkipsUnsupportedTargetPath")
    {
        TestRig rig {};
        rig.AddSourceFile("Game.engl.fotxt", "# Test pack\n\n1 = \"Hello wasteland\"\n", 7);

        TextBaker baker {rig.MakeContext("CorePack")};
        baker.BakeFiles(rig.GetAllSourceFiles(), "skip.bin");

        CHECK(rig.Outputs.empty());
    }

    SECTION("ThrowsWhenDefaultLanguageMissing")
    {
        TestRig rig {};
        rig.AddSourceFile("Game.russ.fotxt", "# Test pack\n\n1 = \"Privet\"\n", 7);

        TextBaker baker {rig.MakeContext("CorePack")};

        CHECK_THROWS_AS(baker.BakeFiles(rig.GetAllSourceFiles(), ""), TextBakerException);
    }

    SECTION("BakeCheckerCanSkipTextBake")
    {
        TestRig rig {};
        rig.AddSourceFile("Game.engl.fotxt", "# Test pack\n\n1 = \"Hello wasteland\"\n", 7);

        TextBaker baker {rig.MakeContext("CorePack", [](string_view, uint64_t) { return false; })};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        CHECK(rig.Outputs.empty());
    }

    SECTION("BakeCheckerCompletesChangedPackLanguages")
    {
        TestRig rig {};
        OverrideSetting(rig.Settings.Baking.BakeLanguages, vector<string> {"engl", "russ"});
        rig.AddSourceFile("Readme.txt", "not a text pack", 7);
        rig.AddSourceFile("Game.engl.fotxt", "# Test pack\n\n1 = \"Hello wasteland\"\n", 7);
        rig.AddSourceFile("Game.russ.fotxt", "# Test pack\n\n1 = \"Privet\"\n", 9);

        vector<pair<string, uint64_t>> checks {};
        TextBaker baker {rig.MakeContext("CorePack", [&checks](string_view path, uint64_t write_time) {
            checks.emplace_back(string(path), write_time);
            return path == "CorePack.Game.engl.fotxt-bin";
        })};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        REQUIRE(checks.size() == 2);
        CHECK(checks[0] == pair<string, uint64_t> {"CorePack.Game.engl.fotxt-bin", 7});
        CHECK(checks[1] == pair<string, uint64_t> {"CorePack.Game.russ.fotxt-bin", 9});
        CHECK(rig.Outputs.contains("CorePack.Game.engl.fotxt-bin"));
        CHECK(rig.Outputs.contains("CorePack.Game.russ.fotxt-bin"));
        CHECK(rig.Outputs.size() == 2);
    }

    SECTION("RejectsInvalidTextPack")
    {
        TestRig rig {};
        rig.AddSourceFile("Game.engl.fotxt", "10 = \"Valid\"\n20 = \"Broken\n", 7);

        TextBaker baker {rig.MakeContext("CorePack")};
        CHECK_THROWS_AS(baker.BakeFiles(rig.GetAllSourceFiles(), ""), TextPackException);
    }

    SECTION("RejectsRemovedBraceSyntax")
    {
        FO_TEMPORARY_COMPAT(FotxtBraceSyntax, "2027-03-31");

        TestRig rig {};
        rig.AddSourceFile("Game.engl.fotxt", "# Test pack\n{10}{}{Old entry}\n", 7);

        TextBaker baker {rig.MakeContext("CorePack")};
        CHECK_THROWS_AS(baker.BakeFiles(rig.GetAllSourceFiles(), ""), TextPackException);
    }

    SECTION("LeavesPrototypePacksToRequestedProtoTextBaker")
    {
        TestRig rig {};
        rig.AddSourceFile("Game.engl.fotxt", "1 = \"Hello wasteland\"\n", 7);
        rig.AddSourceFile("Items.engl.fotxt", "LaserRifle = \"Laser rifle\"\n", 7);

        auto options {rig.MakeContextOptions("CorePack")};
        options.RequestedBakers = {string(TextBaker::NAME), string(ProtoTextBaker::NAME)};
        TextBaker baker {safe_alloc::make_shared<BakingContext>(std::move(options))};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        REQUIRE(rig.Outputs.size() == 1);
        CHECK(rig.Outputs.contains("CorePack.Game.engl.fotxt-bin"));
    }

    SECTION("LeavesBoundPrototypeTextsToProtoTextBaker")
    {
        auto bake {[](bool proto_text_requested) {
            TestRig rig {};
            rig.AddSourceFile("Game.engl.fotxt", "1 = \"Hello wasteland\"\nItem LaserRifle Desc = \"Typed\"\n", 7);

            auto options {rig.MakeContextOptions("CorePack")};
            options.RequestedBakers = {string(TextBaker::NAME)};

            if (proto_text_requested) {
                options.RequestedBakers.emplace_back(ProtoTextBaker::NAME);
            }

            auto ctx {safe_alloc::make_shared<BakingContext>(std::move(options))};
            ctx->GetTextRules().SetRawTextBinder(BindItemTexts);
            TextBaker baker {ctx};
            baker.BakeFiles(rig.GetAllSourceFiles(), "");

            return LoadPackSize(rig, "CorePack.Game.engl.fotxt-bin", "Game");
        }};

        CHECK(bake(true) == 1);
        CHECK_THROWS_AS(bake(false), TextBakerException);
    }

    SECTION("KeepsEveryEntryInItsPackWithoutBinder")
    {
        TestRig rig {};
        rig.AddSourceFile("Game.engl.fotxt", "1 = \"Hello wasteland\"\nItem LaserRifle Desc = \"Plain\"\n", 7);

        TextBaker baker {rig.MakeContext("CorePack")};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        CHECK(LoadPackSize(rig, "CorePack.Game.engl.fotxt-bin", "Game") == 2);
    }

    SECTION("LeavesOutEntriesTheBinderDrops")
    {
        TestRig rig {};
        rig.AddSourceFile("Game.engl.fotxt", "1 = \"Hello wasteland\"\nItem Gone = \"Excluded\"\n", 7);

        auto excluded {safe_alloc::make_shared<ExcludedContent>()};
        excluded->Protos.emplace(pair {string("Item"), string("Gone")}, "CorePack/Items/Gone.foitem");
        auto ctx {rig.MakeContext("CorePack")};
        ctx->GetTextRules().SetRawTextBinder(BindItemTexts);
        CHECK_THROWS_AS(ctx->GetTextRules().SetRawTextBinder(BindItemTexts), TextBakingRulesException);

        TextBaker baker {ctx};
        baker.SetExcludedContent(excluded);
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        CHECK(LoadPackSize(rig, "CorePack.Game.engl.fotxt-bin", "Game") == 1);
    }

    SECTION("TextFiltersLeaveEntriesOutOfWrittenPacks")
    {
        TestRig rig {};
        OverrideSetting(rig.Settings.Baking.ClientTextCollections, vector<string> {"Game"});
        rig.AddSourceFile("Game.engl.fotxt", "Keep = \"Shown\"\nDev Note = \"Hidden\"\n", 7);
        rig.AddSourceFile("Quest.engl.fotxt", "Dev Stage = \"Hidden\"\nReal Stage = \"Shown\"\n", 7);

        vector<pair<string, bool>> seen {};
        auto ctx {rig.MakeContext("CorePack")};
        ctx->GetTextRules().AddTextFilter("NoDev", [&seen](const TextPackOutput& output, TextPackKey key, string_view text) {
            ignore_unused(text);
            seen.emplace_back(string(output.Collection), output.ServerOnly);
            return key.Key1.as_str() != "Dev";
        });
        CHECK_THROWS_AS(ctx->GetTextRules().AddTextFilter("NoDev", [](const TextPackOutput&, TextPackKey, string_view) { return true; }), TextBakingRulesException);

        TextBaker baker {ctx};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        CHECK(LoadPackSize(rig, "CorePack.Game.engl.fotxt-bin", "Game") == 1);
        CHECK(LoadPackSize(rig, "CorePack.Quest.engl.fotxt-bin-server", "Quest") == 1);
        CHECK(std::ranges::find(seen, pair {string("Game"), false}) != seen.end());
        CHECK(std::ranges::find(seen, pair {string("Quest"), true}) != seen.end());
    }

    SECTION("BakesPrototypePackWithoutProtoTextBaker")
    {
        TestRig rig {};
        rig.AddSourceFile("Items.engl.fotxt", "LaserRifle = \"Laser rifle\"\n", 7);

        auto options {rig.MakeContextOptions("CorePack")};
        options.RequestedBakers = {string(TextBaker::NAME)};
        TextBaker baker {safe_alloc::make_shared<BakingContext>(std::move(options))};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        REQUIRE(rig.Outputs.size() == 1);
        CHECK(rig.Outputs.contains("CorePack.Items.engl.fotxt-bin"));
    }
}

FO_END_NAMESPACE
