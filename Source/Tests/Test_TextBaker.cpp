// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "BakingReport.h"
#include "ProtoTextBaker.h"
#include "ResourceUsage.h"
#include "Test_BakerHelpers.h"
#include "TextBaker.h"

FO_BEGIN_NAMESPACE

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
        rig.AddSourceFile("Game.engl.fotxt", "[Game engl]\n# Test pack\n\n1 = \"Hello wasteland\"\n", 7);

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
        rig.AddSourceFile("Game.engl.fotxt", "[Game engl]\n1 = \"Hello wasteland\"\n", 7);
        rig.AddSourceFile("Dialogs.engl.fotxt", "[Dialogs engl]\nSpeech 1 = \"Halt\"\n", 7);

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
        rig.AddSourceFile("Game.engl.fotxt", "[Game engl]\n# Test pack\n\n1 = \"Hello wasteland\"\n", 7);

        TextBaker baker {rig.MakeContext("CorePack")};
        baker.BakeFiles(rig.GetAllSourceFiles(), "skip.bin");

        CHECK(rig.Outputs.empty());
    }

    SECTION("ThrowsWhenDefaultLanguageMissing")
    {
        TestRig rig {};
        rig.AddSourceFile("Game.russ.fotxt", "[Game russ]\n# Test pack\n\n1 = \"Privet\"\n", 7);

        TextBaker baker {rig.MakeContext("CorePack")};

        CHECK_THROWS_AS(baker.BakeFiles(rig.GetAllSourceFiles(), ""), TextBakerException);
    }

    SECTION("RequiresTheDefaultLanguageForEachCollection")
    {
        TestRig rig {};
        OverrideSetting(rig.Settings.Baking.BakeLanguages, vector<string> {"engl", "russ"});
        rig.AddSourceFile("Game.engl.fotxt", "[Game engl]\nGreeting = Hello\n");
        rig.AddSourceFile("Notes.russ.fotxt", "[Notes russ]\nTitle = Privet\n");

        TextBaker baker {rig.MakeContext("CorePack")};
        CHECK_THROWS_AS(baker.BakeFiles(rig.GetAllSourceFiles(), ""), TextBakerException);
        CHECK(rig.Outputs.empty());
    }

    SECTION("BakeCheckerCanSkipTextBake")
    {
        TestRig rig {};
        rig.AddSourceFile("Game.engl.fotxt", "[Game engl]\n# Test pack\n\n1 = \"Hello wasteland\"\n", 7);

        TextBaker baker {rig.MakeContext("CorePack", [](string_view, uint64_t) { return false; })};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        CHECK(rig.Outputs.empty());
    }

    SECTION("BakeCheckerCompletesChangedPackLanguages")
    {
        TestRig rig {};
        OverrideSetting(rig.Settings.Baking.BakeLanguages, vector<string> {"engl", "russ"});
        rig.AddSourceFile("Readme.txt", "not a text pack", 7);
        rig.AddSourceFile("Game.engl.fotxt", "[Game engl]\n# Test pack\n\n1 = \"Hello wasteland\"\n", 7);
        rig.AddSourceFile("Game.russ.fotxt", "[Game russ]\n# Test pack\n\n1 = \"Privet\"\n", 9);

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

    SECTION("RegistersFallbackOutputsWithoutRebaking")
    {
        TestRig rig {};
        OverrideSetting(rig.Settings.Baking.BakeLanguages, vector<string> {"engl", "russ", "child:russ", "leaf:child", "other"});
        rig.AddSourceFile("Quest.engl.fotxt", "[Quest engl]\nTitle = Hello\n", 7);
        rig.AddSourceFile("Quest.russ.fotxt", "[Quest russ]\nTitle = Privet\n", 11);
        rig.AddSourceFile("Quest.leaf.fotxt", "[Quest leaf]\nTitle = Welcome\n", 9);
        rig.AddSourceFile("Quest.unknown.fotxt", "[Quest unknown]\nTitle = Ignored\n", 15);
        rig.AddSourceFile("Items.engl.fotxt", "[Items engl]\nKnife = Knife\n", 16);

        auto excluded {safe_alloc::make_shared<ExcludedContent>()};
        excluded->MaxWriteTime = 8;
        auto usage {safe_alloc::make_shared<ResourceUsage>()};
        vector<pair<string, uint64_t>> checks {};
        auto options {rig.MakeContextOptions("CorePack", [&checks](string_view path, uint64_t write_time) {
            checks.emplace_back(string(path), write_time);
            return false;
        })};
        options.RequestedBakers = {string(TextBaker::NAME), string(ProtoTextBaker::NAME)};
        options.Usage = usage;

        TextBaker baker {safe_alloc::make_shared<BakingContext>(std::move(options))};
        baker.SetExcludedContent(excluded);
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        CHECK(rig.Outputs.empty());
        REQUIRE(checks.size() == 5);
        CHECK(checks[0] == pair<string, uint64_t> {"CorePack.Quest.engl.fotxt-bin-server", 8});
        CHECK(checks[1] == pair<string, uint64_t> {"CorePack.Quest.russ.fotxt-bin-server", 11});
        CHECK(checks[2] == pair<string, uint64_t> {"CorePack.Quest.child.fotxt-bin-server", 11});
        CHECK(checks[3] == pair<string, uint64_t> {"CorePack.Quest.leaf.fotxt-bin-server", 11});
        CHECK(checks[4] == pair<string, uint64_t> {"CorePack.Quest.other.fotxt-bin-server", 8});

        auto outputs {usage->GetOutputs()};
        REQUIRE(outputs.size() == checks.size());

        for (const auto& output : outputs) {
            CHECK(output.Baker == TextBaker::NAME);
            CHECK(output.Kind == BakingOutputKind::Required);
            CHECK(std::ranges::find(checks, output.Path, &pair<string, uint64_t>::first) != checks.end());
        }
    }

    SECTION("RestoresMissingFallbackOutputAndItsWholeCollection")
    {
        TestRig rig {};
        OverrideSetting(rig.Settings.Baking.BakeLanguages, vector<string> {"engl", "russ", "child:russ"});
        rig.AddSourceFile("Game.engl.fotxt", "[Game engl]\nGreeting = Hello\nFarewell = Goodbye\n", 7);
        rig.AddSourceFile("Game.russ.fotxt", "[Game russ]\nGreeting = Privet\n", 8);
        rig.AddSourceFile("Notes.engl.fotxt", "[Notes engl]\nTitle = Test\n", 9);

        TextBaker initial {rig.MakeContext("CorePack")};
        initial.BakeFiles(rig.GetAllSourceFiles(), "");
        auto previous {std::move(rig.Outputs)};
        REQUIRE(previous.size() == 6);

        string missing {"CorePack.Game.child.fotxt-bin"};
        auto expected {previous.at(missing)};
        previous.erase(missing);

        TextBaker repair {rig.MakeContext("CorePack", [&previous](string_view path, uint64_t) { return !previous.contains(string {path}); })};
        repair.BakeFiles(rig.GetAllSourceFiles(), missing);

        REQUIRE(rig.Outputs.size() == 3);
        CHECK(rig.Outputs.at("CorePack.Game.engl.fotxt-bin") == previous.at("CorePack.Game.engl.fotxt-bin"));
        CHECK(rig.Outputs.at("CorePack.Game.russ.fotxt-bin") == previous.at("CorePack.Game.russ.fotxt-bin"));
        CHECK(rig.Outputs.at(missing) == expected);

        hash_storage hashes {};
        TextPack restored {&hashes};
        REQUIRE(restored.LoadFromBinaryData(rig.Outputs.at(missing), "Game"));
        CHECK(restored.GetText(TextPackKey::FromParts(hashes, "Game", "Greeting")) == "Privet");
        CHECK(restored.GetText(TextPackKey::FromParts(hashes, "Game", "Farewell")) == "Goodbye");
    }

    SECTION("MergesFilesByCollectionAndLanguageOfTheirKeys")
    {
        TestRig rig {};
        OverrideSetting(rig.Settings.Baking.BakeLanguages, vector<string> {"engl", "russ"});
        rig.AddSourceFile("Texts/Mixed.fotxt", "[Game engl]\nA = \"First\"\nA = \"Variant\"\n[Lore engl]\nStage = \"Lore\"\n[Game russ]\nA = \"Pervyi\"\n[Game span]\nA = \"Skipped\"\n", 7);
        rig.AddSourceFile("Other/Game.txt.fotxt", "Game engl B = \"Second file\"\n", 7);

        TextBaker baker {rig.MakeContext("CorePack")};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        CHECK(rig.Outputs.size() == 4);
        CHECK(LoadPackSize(rig, "CorePack.Game.engl.fotxt-bin", "Game") == 3);
        CHECK(LoadPackSize(rig, "CorePack.Game.russ.fotxt-bin", "Game") == 2);
        CHECK(LoadPackSize(rig, "CorePack.Lore.russ.fotxt-bin", "Lore") == 1);
        CHECK_FALSE(rig.Outputs.contains("CorePack.Game.span.fotxt-bin"));
    }

    SECTION("RejectsKeyDeclaredBySeveralFiles")
    {
        TestRig rig {};
        rig.AddSourceFile("Game.engl.fotxt", "[Game engl]\nA = \"First\"\n", 7);
        rig.AddSourceFile("Extra/Game.engl.fotxt", "[Game engl]\nA = \"Second\"\n", 7);

        TextBaker baker {rig.MakeContext("CorePack")};
        CHECK_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Text key is declared by several text files"));
    }

    SECTION("RejectsCollectionWithoutDefaultLanguage")
    {
        TestRig rig {};
        OverrideSetting(rig.Settings.Baking.BakeLanguages, vector<string> {"engl", "russ"});
        rig.AddSourceFile("Texts.fotxt", "[Game engl]\nA = \"Text\"\n[Quest russ]\nStage = \"Tekst\"\n", 7);

        TextBaker baker {rig.MakeContext("CorePack")};
        CHECK_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Text collection has no entries in the default language"));
    }

    SECTION("RejectsEntryWithoutCollectionAndLanguage")
    {
        TestRig rig {};
        rig.AddSourceFile("Game.engl.fotxt", "# The name means nothing, the key needs its section\nA = \"Text\"\n", 7);

        TextBaker baker {rig.MakeContext("CorePack")};
        CHECK_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Text entry key must name a collection, a language and a key"));
    }

    SECTION("RejectsInvalidTextPack")
    {
        TestRig rig {};
        rig.AddSourceFile("Game.engl.fotxt", "[Game engl]\n10 = \"Valid\"\n20 = \"Broken\n", 7);

        TextBaker baker {rig.MakeContext("CorePack")};
        CHECK_THROWS_AS(baker.BakeFiles(rig.GetAllSourceFiles(), ""), TextPackException);
    }

    SECTION("RejectsRemovedBraceSyntax")
    {
        FO_TEMPORARY_COMPAT(FotxtBraceSyntax, "2027-03-31");

        TestRig rig {};
        rig.AddSourceFile("Game.engl.fotxt", "[Game engl]\n# Test pack\n{10}{}{Old entry}\n", 7);

        TextBaker baker {rig.MakeContext("CorePack")};
        CHECK_THROWS_AS(baker.BakeFiles(rig.GetAllSourceFiles(), ""), TextPackException);
    }

    SECTION("LeavesPrototypePacksToRequestedProtoTextBaker")
    {
        TestRig rig {};
        rig.AddSourceFile("Game.engl.fotxt", "[Game engl]\n1 = \"Hello wasteland\"\n", 7);
        rig.AddSourceFile("Items.engl.fotxt", "[Items engl]\nLaserRifle = \"Laser rifle\"\n", 7);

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
            rig.AddSourceFile("Game.engl.fotxt", "[Game engl]\n1 = \"Hello wasteland\"\nItem LaserRifle Desc = \"Typed\"\n", 7);

            auto options {rig.MakeContextOptions("CorePack")};
            options.RequestedBakers = {string(TextBaker::NAME)};

            if (proto_text_requested) {
                options.RequestedBakers.emplace_back(ProtoTextBaker::NAME);
            }

            auto ctx {safe_alloc::make_shared<BakingContext>(std::move(options))};
            SetTypedProtoTextBinder(*ctx);
            TextBaker baker {ctx};
            baker.BakeFiles(rig.GetAllSourceFiles(), "");

            return LoadPackSize(rig, "CorePack.Game.engl.fotxt-bin", "Game");
        }};

        CHECK(bake(true) == 1);
        CHECK_THROWS_AS(bake(false), TextBakerException);
    }

    SECTION("LeavesOutTextsOfExcludedPrototypes")
    {
        auto bake {[](bool proto_text_requested) {
            TestRig rig {};
            rig.AddSourceFile("Game.engl.fotxt", "[Game engl]\n1 = \"Hello wasteland\"\nItem Gone = \"Excluded\"\n", 7);

            auto excluded {safe_alloc::make_shared<ExcludedContent>()};
            excluded->Protos.emplace(pair {string("Item"), string("Gone")}, "CorePack/Items/Gone.fopro");

            auto options {rig.MakeContextOptions("CorePack")};

            if (proto_text_requested) {
                options.RequestedBakers.emplace_back(ProtoTextBaker::NAME);
            }

            auto ctx {safe_alloc::make_shared<BakingContext>(std::move(options))};
            SetTypedProtoTextBinder(*ctx);
            TextBaker baker {ctx};
            baker.SetExcludedContent(excluded);
            baker.BakeFiles(rig.GetAllSourceFiles(), "");

            return LoadPackSize(rig, "CorePack.Game.engl.fotxt-bin", "Game");
        }};

        // The excluded prototype's text is no error even without the ProtoText baker
        CHECK(bake(true) == 1);
        CHECK(bake(false) == 1);
    }

    SECTION("RunsTextFiltersOnEveryWrittenPack")
    {
        TestRig rig {};
        OverrideSetting(rig.Settings.Baking.ClientTextCollections, vector<string> {"Game"});
        rig.AddSourceFile("Game.engl.fotxt", "[Game engl]\nGone Note = \"Kept, the filter keeps Game\"\n", 7);
        rig.AddSourceFile("Quest.engl.fotxt", "[Quest engl]\nGone Stage = \"Left out\"\nGone = \"Left out\"\nKept Stage = \"Kept\"\n", 7);

        auto excluded {safe_alloc::make_shared<ExcludedContent>()};
        excluded->Protos.emplace(pair {string("Quest"), string("Gone")}, "CorePack/Quests/Gone.fopro");
        excluded->ProtoNames.emplace("Gone");

        vector<pair<string, bool>> outputs {};
        auto ctx {rig.MakeContext("CorePack")};
        ctx->GetTextRules().AddTextFilter("ExcludedQuests", [&outputs](const TextPackOutput& output, TextPackKey key, string_view text) {
            ignore_unused(text);
            outputs.emplace_back(string(output.Collection), output.ServerOnly);
            return output.Collection != "Quest" || !IsProtoNameExcluded(*output.Excluded, key.Key1.as_str());
        });

        TextBaker baker {ctx};
        baker.SetExcludedContent(excluded);
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        CHECK(LoadPackSize(rig, "CorePack.Game.engl.fotxt-bin", "Game") == 1);
        CHECK(LoadPackSize(rig, "CorePack.Quest.engl.fotxt-bin-server", "Quest") == 1);
        CHECK(std::ranges::find(outputs, pair<string, bool> {"Game", false}) != outputs.end());
        CHECK(std::ranges::find(outputs, pair<string, bool> {"Quest", true}) != outputs.end());
        CHECK_THROWS_AS(ctx->GetTextRules().AddTextFilter("ExcludedQuests", [](const TextPackOutput&, TextPackKey, string_view) { return true; }), TextBakingRulesException);
    }

    SECTION("KeepsEveryRawEntryInItsPackWithoutBinder")
    {
        TestRig rig {};
        rig.AddSourceFile("Game.engl.fotxt", "[Game engl]\n1 = \"Hello wasteland\"\nItem LaserRifle Desc = \"Plain entry\"\n", 7);

        auto options {rig.MakeContextOptions("CorePack")};
        options.RequestedBakers = {string(TextBaker::NAME)};
        TextBaker baker {safe_alloc::make_shared<BakingContext>(std::move(options))};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        CHECK(LoadPackSize(rig, "CorePack.Game.engl.fotxt-bin", "Game") == 2);
    }

    SECTION("GivesTheBinderTheContextOfTheReadingBaker")
    {
        TestRig rig {};
        rig.AddSourceFile("Game.engl.fotxt", "[Game engl]\n1 = \"Hello wasteland\"\n", 7);

        auto report {safe_alloc::make_shared<BakingReport>(&rig.Settings)};
        auto options {rig.MakeContextOptions("CorePack")};
        options.RequestedBakers = {string(TextBaker::NAME)};
        options.Report = report;
        auto ctx {safe_alloc::make_shared<BakingContext>(std::move(options))};

        // A binder reports a content finding at its entry through the context of the baker reading the file, which
        // the baker derives from the given one and which counts the finding in the same report
        ctx->GetTextRules().SetRawTextBinder([](const FotxtEntry& entry, const RawTextSource& source) {
            REQUIRE(source.Context);
            source.Context->ReportDiagnostic(source.Path, entry.Line, BakingDiagnosticSeverity::Warning, "BinderProbe", "Entry seen by the binder");
            return RawTextBinding {.Kind = RawTextKind::PackText};
        });

        TextBaker baker {ctx};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        CHECK(LoadPackSize(rig, "CorePack.Game.engl.fotxt-bin", "Game") == 1);
        CHECK(report->Serialize().find("Diagnostics.Warnings") != string::npos);
    }

    SECTION("BakesPrototypePackWithoutProtoTextBaker")
    {
        TestRig rig {};
        rig.AddSourceFile("Items.engl.fotxt", "[Items engl]\nLaserRifle = \"Laser rifle\"\n", 7);

        auto options {rig.MakeContextOptions("CorePack")};
        options.RequestedBakers = {string(TextBaker::NAME)};
        TextBaker baker {safe_alloc::make_shared<BakingContext>(std::move(options))};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        REQUIRE(rig.Outputs.size() == 1);
        CHECK(rig.Outputs.contains("CorePack.Items.engl.fotxt-bin"));
    }
}

FO_END_NAMESPACE
