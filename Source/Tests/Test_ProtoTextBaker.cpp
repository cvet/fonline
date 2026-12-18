// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "ProtoTextBaker.h"
#include "Test_BakerHelpers.h"
#include "TextPack.h"

FO_BEGIN_NAMESPACE

static auto LoadOutputTextPack(const BakerTests::TestRig& rig, string_view path, hash_storage& hashes) -> TextPack
{
    auto it {rig.Outputs.find(string(path))};
    REQUIRE(it != rig.Outputs.end());

    TextPack pack {&hashes};
    REQUIRE(pack.LoadFromBinaryData(it->second));
    return pack;
}

static auto MakeTextKey(hash_storage& hashes, string_view pack_name, string_view proto_name, string_view key2 = {}, string_view key3 = {}) -> TextPackKey
{
    return TextPackKey::FromPack(hashes, pack_name, proto_name, key2, key3);
}

TEST_CASE("ProtoTextBaker")
{
    using namespace BakerTests;

    TestRig rig {};
    auto bakers {MakeRequestedBakers({string(ProtoTextBaker::NAME)}, rig)};

    REQUIRE(bakers.size() == 1);
    CHECK(bakers.front()->GetName() == ProtoTextBaker::NAME);
    CHECK(bakers.front()->GetOrder() == 6);
    CHECK_NOTHROW(bakers.front()->BakeFiles(TestRig::MakeEmptyFiles(), "skip.bin"));

    SECTION("IgnoresNonProtoSourceFiles")
    {
        TestRig local_rig {};
        local_rig.AddSourceFile("Data/Readme.txt", "not a proto");

        ProtoTextBaker baker {local_rig.MakeContext("ProtoTextIgnored")};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));
        CHECK(local_rig.Outputs.empty());
    }

    SECTION("SkipsUnsupportedTargetPath")
    {
        TestRig local_rig {};
        local_rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
        local_rig.AddSourceFile("Items/Ignored.fopro", R"([ProtoItem]
$Name = IgnoredItem
$Text engl Name = Ignored
)");

        ProtoTextBaker baker {local_rig.MakeContext("ProtoTextPack")};
        baker.BakeFiles(local_rig.GetAllSourceFiles(), "skip.bin");

        CHECK(local_rig.Outputs.empty());
    }

    SECTION("BakesProtoTextPacksByTypeLanguageAndInheritedParents")
    {
        TestRig local_rig {};
        OverrideSetting(local_rig.Settings.Baking.BakeLanguages, vector<string> {"engl", "russ"});
        OverrideSetting(local_rig.Settings.Baking.ProtoFileExtensions, vector<string> {"fopro", "fomap"});
        local_rig.AddBakedFile("Metadata.fometa-server", BakerTests::MakeMetadataBlob({{"Entity", {{"Gizmo", "HasProtos"}}}}));
        local_rig.AddSourceFile("Items/TextItems.fopro", R"([ProtoItem]
$Name = BaseItem
$Text engl Name = Base item name
$Text engl Desc = Base item description

[ProtoItem]
$Name = ChildItem
$Parent = BaseItem
$Text engl Desc = Child item description
$Text engl Long = Line\nBreak
$Text russ Desc = Child item ru
$Text span Name = Nombre ignorado
)");
        local_rig.AddSourceFile("Critters/TextCritter.fopro", R"([ProtoCritter]
$Name = TextCritter
$Text engl Name = Critter name
)");
        local_rig.AddSourceFile("Maps/TextMap.fomap", R"([ProtoMap]
$Name = TextMap
$Text engl Name = Map name
)");
        local_rig.AddSourceFile("Locations/TextLocation.fopro", R"([ProtoLocation]
$Name = TextLocation
$Text engl Name = Location name
)");
        local_rig.AddSourceFile("Custom/TextGizmo.fopro", R"([ProtoGizmo]
$Name = TextGizmo
$Text engl Name = Custom gizmo name
)");

        ProtoTextBaker baker {local_rig.MakeContext("ProtoTextPack")};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));

        CHECK(local_rig.Outputs.size() == 10);
        CHECK_FALSE(local_rig.Outputs.contains("ProtoTextPack.Items.span.fotxt-bin"));

        hash_storage hashes {};
        auto items_engl {LoadOutputTextPack(local_rig, "ProtoTextPack.Items.engl.fotxt-bin", hashes)};
        auto items_russ {LoadOutputTextPack(local_rig, "ProtoTextPack.Items.russ.fotxt-bin", hashes)};
        auto critters_engl {LoadOutputTextPack(local_rig, "ProtoTextPack.Critters.engl.fotxt-bin", hashes)};
        auto maps_engl {LoadOutputTextPack(local_rig, "ProtoTextPack.Maps.engl.fotxt-bin", hashes)};
        auto locations_engl {LoadOutputTextPack(local_rig, "ProtoTextPack.Locations.engl.fotxt-bin", hashes)};
        auto protos_engl {LoadOutputTextPack(local_rig, "ProtoTextPack.Protos.engl.fotxt-bin", hashes)};
        auto protos_russ {LoadOutputTextPack(local_rig, "ProtoTextPack.Protos.russ.fotxt-bin", hashes)};

        CHECK(items_engl.GetStr(MakeTextKey(hashes, "Items", "BaseItem", "Name"), 0) == "Base item name");
        CHECK(items_engl.GetStr(MakeTextKey(hashes, "Items", "ChildItem", "Name"), 0) == "Base item name");
        CHECK(items_engl.GetStr(MakeTextKey(hashes, "Items", "ChildItem", "Desc"), 0) == "Child item description");
        CHECK(items_engl.GetStr(MakeTextKey(hashes, "Items", "ChildItem", "Long"), 0) == "Line\nBreak");
        CHECK(items_russ.GetStr(MakeTextKey(hashes, "Items", "ChildItem", "Name"), 0) == "Base item name");
        CHECK(items_russ.GetStr(MakeTextKey(hashes, "Items", "ChildItem", "Desc"), 0) == "Child item ru");
        CHECK(critters_engl.GetStr(MakeTextKey(hashes, "Critters", "TextCritter", "Name"), 0) == "Critter name");
        CHECK(maps_engl.GetStr(MakeTextKey(hashes, "Maps", "TextMap", "Name"), 0) == "Map name");
        CHECK(locations_engl.GetStr(MakeTextKey(hashes, "Locations", "TextLocation", "Name"), 0) == "Location name");
        CHECK(protos_engl.GetStr(MakeTextKey(hashes, "Protos", "TextGizmo", "Name"), 0) == "Custom gizmo name");
        CHECK(protos_russ.GetStr(MakeTextKey(hashes, "Protos", "TextGizmo", "Name"), 0) == "Custom gizmo name");
    }

    SECTION("NearestLevelWithTextAlongFallbackChainSuppliesValue")
    {
        TestRig local_rig {};
        OverrideSetting(local_rig.Settings.Baking.BakeLanguages, vector<string> {"russ", "engl", "ru18:russ", "en18:engl"});
        local_rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
        local_rig.AddSourceFile("Critters/Raiders.fopro", R"([ProtoCritter]
$Name = Gunner
$Text russ = Gunner ru
$Text engl = Gunner en
$Text ru18 = Gunner ru18
$Text russ Desc = Gunner desc ru
$Text engl Desc = Gunner desc en
$Text ru18 Desc = Gunner desc ru18
$Text en18 Desc = Gunner desc en18

[ProtoCritter]
$Name = Sapper
$Parent = Gunner
$Text russ Desc = Sapper desc ru
$Text engl Desc = Sapper desc en

[ProtoCritter]
$Name = GunnerClone
$Parent = Gunner

[ProtoCritter]
$Name = SapperRecruit
$Parent = Sapper

[ProtoCritter]
$Name = Veteran
$Parent = Gunner
$Text russ Desc = Veteran desc ru
$Text ru18 Desc = Veteran desc ru18

[ProtoCritter]
$Name = VeteranRecruit
$Parent = Veteran

[ProtoCritter]
$Name = Scout
$Parent = Gunner
$Text russ Desc = Scout desc ru
)");

        ProtoTextBaker baker {local_rig.MakeContext("ProtoTextFallbackChain")};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));

        hash_storage hashes {};
        map<string, TextPack> packs {};

        for (string_view lang : {"russ", "engl", "ru18", "en18"}) {
            packs.emplace(lang, LoadOutputTextPack(local_rig, strex("ProtoTextFallbackChain.Critters.{}.fotxt-bin", lang).str(), hashes));
        }

        auto text {[&](string_view lang, string_view proto_name, string_view key2 = {}) { return string(packs.at(string(lang)).GetStr(MakeTextKey(hashes, "Critters", proto_name, key2), 0)); }};

        // Own base text without an overlay hides the parent's overlay of the same key only
        CHECK(text("ru18", "Sapper", "Desc") == "Sapper desc ru");
        CHECK(text("en18", "Sapper", "Desc") == "Sapper desc en");
        CHECK(text("ru18", "Sapper") == "Gunner ru18");
        CHECK(text("en18", "Sapper") == "Gunner en");

        // A child without own text still inherits the parent's overlay
        CHECK(text("ru18", "GunnerClone", "Desc") == "Gunner desc ru18");
        CHECK(text("en18", "GunnerClone", "Desc") == "Gunner desc en18");

        // Across three levels the middle level's base text is the nearest one
        CHECK(text("ru18", "SapperRecruit", "Desc") == "Sapper desc ru");
        CHECK(text("en18", "SapperRecruit", "Desc") == "Sapper desc en");
        CHECK(text("russ", "SapperRecruit", "Desc") == "Sapper desc ru");

        // An own overlay wins over its own base text on the same level and is inherited below it
        CHECK(text("ru18", "Veteran", "Desc") == "Veteran desc ru18");
        CHECK(text("ru18", "VeteranRecruit", "Desc") == "Veteran desc ru18");

        // The bare second language falls back to the base language, so its inherited value is hidden as well
        CHECK(text("engl", "Veteran", "Desc") == "Veteran desc ru");
        CHECK(text("en18", "Veteran", "Desc") == "Veteran desc ru");
        CHECK(text("engl", "Scout", "Desc") == "Scout desc ru");
        CHECK(text("ru18", "Scout", "Desc") == "Scout desc ru");
        CHECK(text("en18", "Scout", "Desc") == "Scout desc ru");
    }

    // The text baker walks parents through its own implementation, so it is pinned separately: otherwise
    // a display name can silently disagree with the properties beside it
    auto bake_text_diamond {[](string_view child_parents, bool allow_repeated) {
        auto local_rig {safe_alloc::make_unique<TestRig>()};
        OverrideSetting(local_rig->Settings.Baking.BakeLanguages, vector<string> {"engl"});
        OverrideSetting(local_rig->Settings.Baking.AllowRepeatedProtoParents, allow_repeated);
        local_rig->AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
        local_rig->AddSourceFile("Items/TextDiamond.fopro",
            string(R"([ProtoItem]
$Name = TextBase
$Text engl Name = base

[ProtoItem]
$Name = TextVariant
$Parent = TextBase
$Text engl Name = variant

[ProtoItem]
$Name = TextOther
$Parent = TextBase

[ProtoItem]
$Name = TextChild
$Parent = )")
                .append(child_parents));

        ProtoTextBaker baker {local_rig->MakeContext("ProtoTextDiamond")};
        baker.BakeFiles(local_rig->GetAllSourceFiles(), "");
        return local_rig;
    }};

    auto resolved_child_name {[&](string_view child_parents, bool allow_repeated) {
        auto local_rig {bake_text_diamond(child_parents, allow_repeated)};
        hash_storage hashes {};
        auto pack {LoadOutputTextPack(*local_rig, "ProtoTextDiamond.Items.engl.fotxt-bin", hashes)};
        return string(pack.GetStr(MakeTextKey(hashes, "Items", "TextChild", "Name"), 0));
    }};

    SECTION("RejectsRepeatedProtoParentWhenNotAllowed")
    {
        CHECK_THROWS_AS(bake_text_diamond("TextVariant TextOther", false), ProtoTextBakerException);
        CHECK_NOTHROW(bake_text_diamond("TextVariant", false));
    }

    SECTION("AppliesRepeatedProtoParentOnce")
    {
        // First reach keeps its position, so the variant's own name survives the second walk of the base
        CHECK(resolved_child_name("TextVariant TextOther", true) == "variant");
        CHECK(resolved_child_name("TextVariant", true) == "variant");
        CHECK(resolved_child_name("TextOther", true) == "base");
    }

    SECTION("RejectsProtoTextParentCycle")
    {
        auto bake_cycle {[](bool allow_repeated) {
            TestRig local_rig {};
            OverrideSetting(local_rig.Settings.Baking.BakeLanguages, vector<string> {"engl"});
            OverrideSetting(local_rig.Settings.Baking.AllowRepeatedProtoParents, allow_repeated);
            local_rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
            local_rig.AddSourceFile("Items/TextCycle.fopro", R"([ProtoItem]
$Name = TextCycleA
$Parent = TextCycleB
$Text engl Name = a

[ProtoItem]
$Name = TextCycleB
$Parent = TextCycleA
)");

            ProtoTextBaker baker {local_rig.MakeContext("ProtoTextCycle")};
            baker.BakeFiles(local_rig.GetAllSourceFiles(), "");
        }};

        for (bool allow_repeated : {true, false}) {
            CHECK_THROWS_AS(bake_cycle(allow_repeated), ProtoTextBakerException);
        }
    }

    SECTION("AcceptsFixedTypeSections")
    {
        TestRig local_rig {};
        OverrideSetting(local_rig.Settings.Baking.BakeLanguages, vector<string> {"engl"});
        local_rig.AddBakedFile("Metadata.fometa-server", BakerTests::MakeMetadataBlob({{"FixedType", {{"Blueprint"}}}}));
        local_rig.AddSourceFile("Protos/Blueprint.fopro", R"([Blueprint]
$Name = VaultDoorBlueprint
$Text engl Name = Blueprint name
)");

        ProtoTextBaker baker {local_rig.MakeContext("ProtoTextFixed")};
        REQUIRE_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));

        CHECK(local_rig.Outputs.size() == 5);
        CHECK(local_rig.Outputs.contains("ProtoTextFixed.Protos.engl.fotxt-bin"));
    }

    SECTION("BakeCheckerCanSkipAllProtoTextTargets")
    {
        TestRig local_rig {};
        OverrideSetting(local_rig.Settings.Baking.BakeLanguages, vector<string> {"engl", "russ"});
        local_rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
        local_rig.AddSourceFile("Items/Checked.fopro", R"([ProtoItem]
$Name = CheckedItem
$Text engl Name = Checked
)",
            77);

        vector<pair<string, uint64_t>> checks {};
        ProtoTextBaker baker {local_rig.MakeContext("ProtoTextSkip", [&checks](string_view path, uint64_t write_time) {
            checks.emplace_back(string(path), write_time);
            return false;
        })};
        baker.BakeFiles(local_rig.GetAllSourceFiles(), "");

        CHECK(local_rig.Outputs.empty());
        REQUIRE(checks.size() == 10);
        CHECK(checks.front().second == 77);
        CHECK(std::ranges::any_of(checks, [](const auto& check) { return check.first == "ProtoTextSkip.Items.engl.fotxt-bin"; }));
        CHECK(std::ranges::any_of(checks, [](const auto& check) { return check.first == "ProtoTextSkip.Protos.russ.fotxt-bin"; }));
    }

    SECTION("RejectsInvalidProtoTextInputs")
    {
        {
            // A section no side declares still fails once every side's metadata has been consulted
            TestRig local_rig {};
            local_rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
            local_rig.AddBakedFile("Metadata.fometa-client", MakeEmptyMetadataBlob());
            local_rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());
            local_rig.AddSourceFile("Items/BrokenSection.fopro", R"([BrokenSection]
$Name = Broken
$Text engl Name = Broken
)");

            ProtoTextBaker baker {local_rig.MakeContext("ProtoTextBrokenSection")};
            CHECK_THROWS_AS(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""), ProtoTextBakerException);
        }
        {
            // Rows of a type only the client declares carry no server texts and do not fail the shared text bake
            TestRig local_rig {};
            local_rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
            local_rig.AddBakedFile("Metadata.fometa-client", BakerTests::MakeMetadataBlob({{"FixedType", {{"ClientLayout"}}}}));
            local_rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());
            local_rig.AddSourceFile("Gui/Layout.fopro", R"([ClientLayout]
$Name = MainLayout
$Text engl Name = Main layout
)");

            ProtoTextBaker baker {local_rig.MakeContext("ProtoTextClientOnly")};
            CHECK_NOTHROW(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));
        }

        {
            TestRig local_rig {};
            local_rig.AddBakedFile("Metadata.fometa-server", BakerTests::MakeMetadataBlob({{"Entity", {{"AuditLog"}}}}));
            local_rig.AddSourceFile("Custom/AuditLog.fopro", R"([ProtoAuditLog]
$Name = AuditLogEntry
$Text engl Name = Audit
)");

            ProtoTextBaker baker {local_rig.MakeContext("ProtoTextNoProtos")};
            CHECK_THROWS_AS(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""), ProtoTextBakerException);
        }

        {
            TestRig local_rig {};
            local_rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
            local_rig.AddSourceFile("Custom/Unknown.fopro", R"([ProtoUnknownEntity]
$Name = UnknownProto
$Text engl Name = Unknown
)");

            ProtoTextBaker baker {local_rig.MakeContext("ProtoTextUnknownType")};
            CHECK_THROWS_AS(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""), ProtoTextBakerException);
        }

        {
            TestRig local_rig {};
            local_rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
            local_rig.AddSourceFile("Items/DuplicateOne.fopro", R"([ProtoItem]
$Name = DuplicateItem
$Text engl Name = One
)");
            local_rig.AddSourceFile("Items/DuplicateTwo.fopro", R"([ProtoItem]
$Name = DuplicateItem
$Text engl Name = Two
)");

            ProtoTextBaker baker {local_rig.MakeContext("ProtoTextDuplicate")};
            CHECK_THROWS_AS(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""), ProtoTextBakerException);
        }

        {
            TestRig local_rig {};
            local_rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
            local_rig.AddSourceFile("Items/MissingParent.fopro", R"([ProtoItem]
$Name = OrphanItem
$Parent = MissingItem
$Text engl Name = Orphan
)");

            ProtoTextBaker baker {local_rig.MakeContext("ProtoTextMissingParent")};
            CHECK_THROWS_AS(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""), ProtoTextBakerException);
        }

        {
            TestRig local_rig {};
            local_rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
            local_rig.AddSourceFile("Items/TooManyTextTokens.fopro", R"([ProtoItem]
$Name = VerboseItem
$Text engl Name Extra Overflow = Too many
)");

            ProtoTextBaker baker {local_rig.MakeContext("ProtoTextTooManyTokens")};
            CHECK_THROWS(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""));
        }

        {
            TestRig local_rig {};
            OverrideSetting(local_rig.Settings.Baking.BakeLanguages, vector<string> {});
            local_rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
            local_rig.AddSourceFile("Items/NoLanguages.fopro", R"([ProtoItem]
$Name = NoLanguagesItem
$Text = No default language
)");

            CHECK_THROWS_AS(ProtoTextBaker(local_rig.MakeContext("ProtoTextNoLanguages")), ProtoTextBakerException);
        }

        {
            TestRig local_rig {};
            local_rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
            local_rig.AddSourceFile("Items/NestedMissingParent.fopro", R"([ProtoItem]
$Name = ParentWithMissingBase
$Parent = MissingGrandParent
$Text engl Name = Parent

[ProtoItem]
$Name = ChildWithBrokenParent
$Parent = ParentWithMissingBase
$Text engl Name = Child
)");

            ProtoTextBaker baker {local_rig.MakeContext("ProtoTextNestedMissingParent")};
            CHECK_THROWS_AS(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""), ProtoTextBakerException);
        }

        {
            TestRig local_rig {};
            OverrideSetting(local_rig.Settings.Baking.BakeLanguages, vector<string> {"engl"});
            local_rig.AddBakedFile("Metadata.fometa-server", BakerTests::MakeMetadataBlob({{"Entity", {{"Gizmo", "HasProtos"}, {"Widget", "HasProtos"}}}}));
            local_rig.AddSourceFile("Custom/Intersections.fopro", R"([ProtoGizmo]
$Name = SharedCustomProto
$Text engl Name = Gizmo name

[ProtoWidget]
$Name = SharedCustomProto
$Text engl Name = Widget name
)");

            ProtoTextBaker baker {local_rig.MakeContext("ProtoTextIntersection")};
            CHECK_THROWS_AS(baker.BakeFiles(local_rig.GetAllSourceFiles(), ""), ProtoTextBakerException);
        }
    }
}

FO_END_NAMESPACE
