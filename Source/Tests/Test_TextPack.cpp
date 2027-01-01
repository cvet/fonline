// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "HashedString.h"
#include "Test_BakerHelpers.h"
#include "TextPack.h"

FO_BEGIN_NAMESPACE

namespace
{
    hash_storage TestHashes {};

    auto MakeKey(string_view collection, string_view key1, string_view key2 = {}) -> TextPackKey
    {
        return TextPackKey::FromParts(TestHashes, collection, key1, key2);
    }

    auto FormatKey(const TextPackKey& key) -> string
    {
        return strex("{}", key).str();
    }

    void LoadFotxt(TextPack& pack, string_view source, string_view source_name)
    {
        pack.LoadFromFotxtEntries(ParseFotxt(source, source_name), source_name);
    }

    auto MakeTruncatedTextPack(TextPackKey first_key) -> vector<uint8_t>
    {
        vector<uint8_t> data {};
        data_writer writer {data};
        writer.write<uint32_t>(uint32_t {2});

        for (hstring part : {first_key.Collection.underlying_value(), first_key.Key1, first_key.Key2, first_key.Key3}) {
            writer.write_string(part.as_str());
        }

        writer.write_string("Accepted prefix");

        for (hstring part : {first_key.Collection.underlying_value(), first_key.Key1, first_key.Key2, first_key.Key3}) {
            writer.write_string(part.as_str());
        }

        writer.write<uint32_t>(uint32_t {3});
        writer.write_string_bytes("x");
        return data;
    }
}

TEST_CASE("TextPackResourceBatchMatchesSequentialLoads", "[text-pack]")
{
    string language {GENERATE(string {"engl"}, string {"russ"}, string {})};
    CAPTURE(language);
    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("TextBatch")};
    TextPackKey duplicate {MakeKey("Shared", "Duplicate")};

    for (int32_t index {0}; index < 64; index++) {
        string pack_name {strex("Pack{:02}", 63 - index).str()};

        for (string_view locale : {string_view {"engl"}, string_view {"russ"}}) {
            TextPack pack {&TestHashes};
            pack.AddStr(duplicate, strex("{} {} first", locale, index).str());
            pack.AddStr(MakeKey("Other", pack_name), strex("{} {} unique", locale, index).str());
            pack.AddStr(duplicate, strex("{} {} second", locale, index).str());
            // Empty serialized collections inherit the text-pack name from the filename
            pack.AddStr(MakeKey("", "Local"), string_view {"Local value"});
            source->AddFile(strex("Texts.{}.{}.fotxt-bin", pack_name, locale).str(), pack.GetBinaryData());
        }
    }

    source->AddFile("unrelated.fotxt", "Ignored");
    FileSystem resources {};
    resources.AddCustomSource(std::move(source));
    TextPack batch {&TestHashes};
    TextPack sequential {&TestHashes};

    for (ptr<TextPack> pack : {make_ptr(&batch), make_ptr(&sequential)}) {
        pack->AddStr(duplicate, string_view {"Existing first"});
        pack->AddStr(MakeKey("Seed", "Unsorted"), string_view {"Existing other"});
        pack->AddStr(duplicate, string_view {"Existing second"});
    }

    for (int32_t pass {0}; pass < 2; pass++) {
        vector<string> expected {"Existing first", "Existing second"};

        for (int32_t repetition {0}; repetition <= pass; repetition++) {
            for (const FileHeader& header : resources.FilterFiles("fotxt-bin")) {
                vector<string_view> parts {strvex(header.GetNameNoExt()).split('.')};
                if (!language.empty() && parts[2] != language) {
                    continue;
                }

                File file {File::Load(header)};

                if (repetition == pass) {
                    REQUIRE(sequential.LoadFromBinaryData(file.GetData(), parts[1]));
                }

                TextPack pack {&TestHashes};
                REQUIRE(pack.LoadFromBinaryData(file.GetData(), parts[1]));
                expected.emplace_back(pack.GetStr(duplicate, 0));
                expected.emplace_back(pack.GetStr(duplicate, 1));
            }
        }

        batch.LoadFromResources(resources, language);
        REQUIRE(batch.GetBinaryData() == sequential.GetBinaryData());
        REQUIRE(batch.GetStrCount(duplicate) == expected.size());

        for (size_t index {0}; index < expected.size(); index++) {
            CHECK(batch.GetStr(duplicate, index) == expected[index]);
        }

        CHECK(batch.GetStr(MakeKey("Pack00", "Local"), 0) == "Local value");
        CHECK(batch.GetStr(MakeKey("Pack63", "Local"), 0) == "Local value");
    }
}

TEST_CASE("TextPackDecodeFailureSkipsSortUntilRetry", "[text-pack]")
{
    TextPackKey lower {MakeKey("Recovery", "One")};
    TextPackKey higher {MakeKey("Recovery", "Two")};
    if (higher < lower) {
        std::swap(lower, higher);
    }

    TextPack pack {&TestHashes};
    pack.AddStr(higher, string_view {"Existing"});
    vector<uint8_t> invalid {MakeTruncatedTextPack(lower)};
    bool resources_route {GENERATE(false, true)};
    CAPTURE(resources_route);

    if (resources_route) {
        auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("TextRecovery")};
        source->AddFile("Texts.Recovery.engl.fotxt-bin", invalid);
        FileSystem resources {};
        resources.AddCustomSource(std::move(source));
        CHECK_THROWS_AS(pack.LoadFromResources(resources, "engl"), DataReadingException);
    }
    else {
        CHECK_THROWS_AS(pack.LoadFromBinaryData(invalid), DataReadingException);
    }

    CHECK(pack.GetSize() == 2);
    CHECK_THROWS_AS(pack.GetStr(higher, 0), VerificationException);
    CHECK_THROWS_AS(pack.GetStr(lower, 0), VerificationException);
    TextPack retry {&TestHashes};
    retry.AddStr(lower, string_view {"Retry"});
    REQUIRE(pack.LoadFromBinaryData(retry.GetBinaryData()));
    CHECK(pack.GetStr(higher, 0) == "Existing");
    CHECK(pack.GetStrCount(lower) == 2);
    CHECK(pack.GetStr(lower, 0) == "Accepted prefix");
    CHECK(pack.GetStr(lower, 1) == "Retry");
}

TEST_CASE("TextPackResourceBatchFailureRetainsEarlierFilesUntilRetry", "[text-pack]")
{
    TextPackKey lower {MakeKey("Recovery", "One")};
    TextPackKey higher {MakeKey("Recovery", "Two")};
    if (higher < lower) {
        std::swap(lower, higher);
    }

    TextPack first {&TestHashes};
    first.AddStr(lower, string_view {"First one"});
    first.AddStr(lower, string_view {"First two"});
    vector<uint8_t> invalid {};
    data_writer writer {invalid};
    writer.write<uint32_t>(uint32_t {1});
    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("TextBatchRecovery")};
    ptr<BakerTests::MemoryDataSource> source_ref {source.get()};
    source->AddFile("Texts.First.engl.fotxt-bin", first.GetBinaryData());
    source->AddFile("Texts.Second.engl.fotxt-bin", invalid);
    FileSystem resources {};
    resources.AddCustomSource(std::move(source));
    auto files {resources.FilterFiles("fotxt-bin")};
    REQUIRE(files.GetFilesCount() == 2);
    REQUIRE(files.GetFileByIndex(0).GetNameNoExt() == "Texts.First.engl");
    REQUIRE(files.GetFileByIndex(1).GetNameNoExt() == "Texts.Second.engl");
    TextPack pack {&TestHashes};
    pack.AddStr(higher, string_view {"Existing"});

    CHECK_THROWS_AS(pack.LoadFromResources(resources, "engl"), DataReadingException);
    CHECK(pack.GetSize() == 3);
    CHECK_THROWS_AS(pack.GetStr(higher, 0), VerificationException);
    CHECK_THROWS_AS(pack.GetStrCount(lower), VerificationException);

    TextPack second {&TestHashes};
    second.AddStr(lower, string_view {"Second"});
    source_ref->AddFile("Texts.Second.engl.fotxt-bin", second.GetBinaryData());
    pack.LoadFromResources(resources, "engl");
    CHECK(pack.GetSize() == 6);
    CHECK(pack.GetStr(higher, 0) == "Existing");
    REQUIRE(pack.GetStrCount(lower) == 5);
    CHECK(pack.GetStr(lower, 0) == "First one");
    CHECK(pack.GetStr(lower, 1) == "First two");
    CHECK(pack.GetStr(lower, 2) == "First one");
    CHECK(pack.GetStr(lower, 3) == "First two");
    CHECK(pack.GetStr(lower, 4) == "Second");
}

TEST_CASE("TextPackResourcesLoadOneExtension", "[text-pack]")
{
    TextPackKey client_key {MakeKey("Game", "Inventory")};
    TextPackKey server_key {MakeKey("Dialogs", "Guard")};

    TextPack client_pack {&TestHashes};
    client_pack.AddStr(client_key, string_view {"Inventory"});
    TextPack server_pack {&TestHashes};
    server_pack.AddStr(server_key, string_view {"Halt"});

    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("TextExtensions")};
    source->AddFile("Texts.Game.engl.fotxt-bin", client_pack.GetBinaryData());
    source->AddFile("Texts.Dialogs.engl.fotxt-bin-server", server_pack.GetBinaryData());
    FileSystem resources {};
    resources.AddCustomSource(std::move(source));

    TextPack client_texts {&TestHashes};
    client_texts.LoadFromResources(resources, "engl");
    CHECK(client_texts.GetStr(client_key, 0) == "Inventory");
    CHECK(client_texts.GetStrCount(server_key) == 0);

    TextPack server_texts {&TestHashes};
    server_texts.LoadFromResources(resources, "engl", ResourceExtensions::FotxtBinServer);
    CHECK(server_texts.GetStr(server_key, 0) == "Halt");
    CHECK(server_texts.GetStrCount(client_key) == 0);
}

// The server keeps one pack for all its jobs, and drawing a variant must not change that pack
TEST_CASE("TextPackDrawsVariantsOnSeveralThreads", "[text-pack]")
{
    static constexpr size_t THREAD_COUNT {4};
    static constexpr size_t DRAW_COUNT {20000};

    TextPack pack {&TestHashes};
    TextPackKey key {MakeKey("Shared", "Reply")};
    pack.AddStr(key, string_view {"First"});
    pack.AddStr(key, string_view {"Second"});
    pack.AddStr(key, string_view {"Third"});
    REQUIRE(pack.GetStrCount(key) == 3);

    const TextPack& shared_pack {pack};
    array<std::atomic<size_t>, 3> drawn_counts {};
    std::atomic<size_t> unknown_count {};
    vector<std::thread> threads {};

    for (size_t thread_index {0}; thread_index != THREAD_COUNT; ++thread_index) {
        threads.emplace_back([&] {
            for (size_t i {0}; i != DRAW_COUNT; ++i) {
                string_view text {shared_pack.GetStr(key)};

                if (text == "First") {
                    ++drawn_counts[0];
                }
                else if (text == "Second") {
                    ++drawn_counts[1];
                }
                else if (text == "Third") {
                    ++drawn_counts[2];
                }
                else {
                    ++unknown_count;
                }
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }

    CHECK(unknown_count == 0);

    for (const std::atomic<size_t>& drawn_count : drawn_counts) {
        CHECK(drawn_count > THREAD_COUNT * DRAW_COUNT / 4);
    }
}

TEST_CASE("TextPackBinaryRejectsImpossibleSizesBeforeAllocation", "[text-pack]")
{
    int32_t invalid_kind {GENERATE(0, 1, 2)};
    CAPTURE(invalid_kind);
    vector<uint8_t> invalid {};
    data_writer writer {invalid};
    writer.write<uint32_t>(invalid_kind == 0 ? std::numeric_limits<uint32_t>::max() : uint32_t {1});

    if (invalid_kind != 0) {
        for (int32_t field {0}; field < 5; field++) {
            writer.write<uint32_t>(field == (invalid_kind == 1 ? 0 : 4) ? std::numeric_limits<uint32_t>::max() : uint32_t {0});
        }
    }

    TextPack pack {&TestHashes};
    pack.AddStr(MakeKey("Existing", "Keep"), string_view {"Existing value"});
    vector<uint8_t> before {pack.GetBinaryData()};
    CHECK_THROWS_AS(pack.LoadFromBinaryData(invalid), DataReadingException);
    CHECK(pack.GetBinaryData() == before);
}

TEST_CASE("TextPackBatchPreservesEmptyAndFilteredInputs", "[text-pack]")
{
    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("TextEmpty")};
    TextPack empty {&TestHashes};
    vector<uint8_t> padded {empty.GetBinaryData()};
    padded.emplace_back(uint8_t {123});
    source->AddFile("Texts.Empty.engl.fotxt-bin", padded);
    TextPack other {&TestHashes};
    other.AddStr(MakeKey("Foreign", "Key"), string_view {"Foreign value"});
    source->AddFile("Texts.Foreign.russ.fotxt-bin", other.GetBinaryData());
    FileSystem resources {};
    resources.AddCustomSource(std::move(source));
    TextPack pack {&TestHashes};
    TextPackKey first {MakeKey("Seed", "One")};
    TextPackKey second {MakeKey("Seed", "Two")};
    if (first < second) {
        std::swap(first, second);
    }

    pack.AddStr(first, string_view {"First"});
    pack.AddStr(second, string_view {"Second"});
    pack.LoadFromResources(resources, "engl");
    CHECK(pack.GetSize() == 2);
    CHECK(pack.GetStr(first, 0) == "First");
    CHECK(pack.GetStr(second, 0) == "Second");
    CHECK(pack.GetStr(MakeKey("Foreign", "Key"), 0).empty());
    FileSystem no_files {};
    pack.LoadFromResources(no_files);
    CHECK(pack.GetSize() == 2);
    REQUIRE(pack.LoadFromBinaryData(padded));
    CHECK(pack.GetSize() == 2);
}

TEST_CASE("TextPack")
{
    SECTION("TextPackKeyFormatsAndParsesStructuredTuple")
    {
        auto key {TextPackKey::FromParts(TestHashes, "Items", "LaserRifle", "Name", "Short")};
        CHECK(FormatKey(key) == "{Items}{LaserRifle}{Name}{Short}");

        TextPackKey parsed {};
        REQUIRE(TextPackKey::Parse(TestHashes, FormatKey(key), parsed));
        CHECK(parsed == key);
    }

    SECTION("LoadFromFotxtParsesKeysEscapedLineBreaksAndContinuations")
    {
        TextPack pack {&TestHashes};

        string input {"# Comment line\n[Dialogs engl]\n100 = \"Hello\"\n\n  200 3 = \"World\"  # trailing comment\r\n300 = \"Line1\\n  Line2 \"\n400 = \"Wrapped   \\\n   text\"\n"};

        LoadFotxt(pack, input, "Dialogs.engl.fotxt");
        CHECK(pack.GetSize() == 4);
        CHECK(pack.GetStr(MakeKey("Dialogs", "100"), 0) == "Hello");
        CHECK(pack.GetStr(MakeKey("Dialogs", "200", "3"), 0) == "World");
        CHECK(pack.GetStr(MakeKey("Dialogs", "300"), 0) == "Line1\n  Line2 ");
        CHECK(pack.GetStr(MakeKey("Dialogs", "400"), 0) == "Wrapped text");
        CHECK(pack.GetStrCount(MakeKey("Dialogs", "300")) == 1);
        CHECK(pack.GetStr(MakeKey("Dialogs", "9999")).empty());
    }

    SECTION("ParseFotxtReportsEntriesInFileOrder")
    {
        string input {"# Header\n[Order engl]\nFirst = \"One\"\n\nSecond Part = \"Two\\nlines \\\n  wrapped\"\nThird A B = Bare\nFirst = \"Again\"\n"};

        vector<FotxtEntry> entries {ParseFotxt(input, "Order.engl.fotxt")};

        REQUIRE(entries.size() == 4);
        CHECK(entries[0].Collection == "Order");
        CHECK(entries[0].Language == "engl");
        CHECK(entries[0].Key1 == "First");
        CHECK(entries[0].Key2.empty());
        CHECK(entries[0].Line == 3);
        CHECK(entries[1].Key2 == "Part");
        CHECK(entries[1].Value == "Two\nlines wrapped");
        CHECK(entries[1].Line == 5);
        CHECK(entries[2].Key3 == "B");
        CHECK(entries[2].Value == "Bare");
        CHECK(entries[2].Line == 7);
        CHECK(entries[3].Value == "Again");
        CHECK(entries[3].Line == 8);
    }

    SECTION("ParseFotxtPrefixesSectionPartsToEntryKeys")
    {
        string input {"Game engl Lone = \"Own key\"\n[Quest russ]\nStage = \"Etap\"\n[Game engl Hint]\nShort = \"Prefix\"\n[Quest russ]\nStage = \"Variant\"\n"};

        vector<FotxtEntry> entries {ParseFotxt(input, "Any.name")};

        REQUIRE(entries.size() == 4);
        CHECK(entries[0].Collection == "Game");
        CHECK(entries[0].Language == "engl");
        CHECK(entries[0].Key1 == "Lone");
        CHECK(entries[1].Collection == "Quest");
        CHECK(entries[1].Language == "russ");
        CHECK(entries[1].Key1 == "Stage");
        CHECK(entries[2].Collection == "Game");
        CHECK(entries[2].Key1 == "Hint");
        CHECK(entries[2].Key2 == "Short");
        CHECK(entries[3].Key1 == "Stage");
        CHECK(entries[3].Value == "Variant");

        for (string_view malformed : {"Lone = \"No collection\"\n", "[Game]\nLone = \"No language\"\n", "[Game engl]\nOne Two Three Four Five = \"Text\"\n", "[Game \"engl]\nKey = \"Text\"\n"}) {
            INFO(malformed);
            CHECK_THROWS_AS(ParseFotxt(malformed, "Game.engl.fotxt"), TextPackException);
        }

        CHECK_THROWS_WITH(ParseFotxt("Key = \"Text\"\n", "Game.engl.fotxt"), Catch::Matchers::ContainsSubstring("Text entry key must name a collection, a language and a key"));
        CHECK(ParseFotxt("[Game engl]\n# A section without entries\n", "Game.engl.fotxt").empty());
    }

    SECTION("ParseFotxtKeepsFourthKeyPartOfPrototypeText")
    {
        vector<FotxtEntry> entries {ParseFotxt("[Game engl]\nLocation Camp Entrance Name = \"Gate\"\n", "Game.engl.fotxt")};

        REQUIRE(entries.size() == 1);
        CHECK(entries[0].Key1 == "Location");
        CHECK(entries[0].Key2 == "Camp");
        CHECK(entries[0].Key3 == "Entrance");
        CHECK(entries[0].Key4 == "Name");
        CHECK(entries[0].Value == "Gate");

        CHECK_THROWS_AS(ParseFotxt("[Game engl]\nOne Two Three Four Five = \"Text\"\n", "Game.engl.fotxt"), TextPackException);
    }

    SECTION("LoadFromFotxtSupportsThreeKeyPartsAndVariants")
    {
        TextPack pack {&TestHashes};

        string input {"[Quest engl]\nQuestEntry = \"Base\"\nQuestEntry Suffix = \"Combined\"\nLaserRifle Desc Short = \"Compact\"\nQuestEntry = \"Second\""};

        LoadFotxt(pack, input, "Quest.engl.fotxt");
        CHECK(pack.GetStrCount(MakeKey("Quest", "QuestEntry")) == 2);
        CHECK(pack.GetStr(MakeKey("Quest", "QuestEntry"), 0) == "Base");
        CHECK(pack.GetStr(MakeKey("Quest", "QuestEntry"), 1) == "Second");
        CHECK(pack.GetStr(MakeKey("Quest", "QuestEntry", "Suffix"), 0) == "Combined");
        CHECK(pack.GetStr(TextPackKey::FromParts(TestHashes, "Quest", "LaserRifle", "Desc", "Short"), 0) == "Compact");
    }

    SECTION("LoadFromFotxtDecodesValuesLikePrototypeText")
    {
        TextPack pack {&TestHashes};

        string input {"\xEF\xBB\xBF[Game engl]\nQuoted = \"Say \\\"hi\\\" # not a comment\\nnext\\\\\"\nUnquoted = a = b \\n c # comment\nEmpty = \"\"\nBare ="};

        LoadFotxt(pack, input, "Game.engl.fotxt");
        CHECK(pack.GetStr(MakeKey("Game", "Quoted"), 0) == "Say \"hi\" # not a comment\nnext\\");
        CHECK(pack.GetStr(MakeKey("Game", "Unquoted"), 0) == "a = b \n c");
        CHECK(pack.GetStrCount(MakeKey("Game", "Empty")) == 1);
        CHECK(pack.GetStr(MakeKey("Game", "Empty"), 0).empty());
        CHECK(pack.GetStrCount(MakeKey("Game", "Bare")) == 1);
    }

    SECTION("BinaryRoundtripPreservesEntries")
    {
        TextPack pack {&TestHashes};
        auto structured_key {TextPackKey::FromParts(TestHashes, "Items", "LaserRifle", "Name")};
        auto dialogs_ten {MakeKey("Dialogs", "10")};
        auto dialogs_twenty {MakeKey("Dialogs", "20")};

        pack.AddStr(structured_key, string_view {"Laser Rifle"});
        pack.AddStr(dialogs_ten, string_view {"Alpha"});
        pack.AddStr(dialogs_twenty, string_view {"Beta"});
        pack.AddStr(dialogs_twenty, string_view {"Gamma"});

        auto data {pack.GetBinaryData()};
        vector<uint8_t> framed {uint8_t {0xA5}};
        framed.insert(framed.end(), data.begin(), data.end());
        framed.emplace_back(uint8_t {0x5A});

        TextPack restored {&TestHashes};
        REQUIRE(restored.LoadFromBinaryData(const_span<uint8_t> {framed}.subspan(1, data.size())));
        std::fill(framed.begin(), framed.end(), uint8_t {});
        CHECK(restored.GetBinaryData() == data);
        CHECK(restored.GetSize() == 4);
        CHECK(restored.GetStr(structured_key, 0) == "Laser Rifle");
        CHECK(restored.GetStrCount(structured_key) == 1);
        CHECK(restored.GetStrCount(dialogs_ten) == 1);
        CHECK(restored.GetStrCount(dialogs_twenty) == 2);
        CHECK(restored.GetStr(dialogs_ten, 0) == "Alpha");
        CHECK(restored.GetStr(dialogs_twenty, 0) == "Beta");
        CHECK(restored.GetStr(dialogs_twenty, 1) == "Gamma");
    }

    SECTION("FixStrAddsMissingAndRemovesUnknownKeys")
    {
        TextPack base_pack {&TestHashes};
        base_pack.AddStr(MakeKey("Dialogs", "1"), string_view {"BaseOne"});
        base_pack.AddStr(MakeKey("Dialogs", "2"), string_view {"BaseTwo"});

        TextPack localized_pack {&TestHashes};
        localized_pack.AddStr(MakeKey("Dialogs", "2"), string_view {"LocalizedTwo"});
        localized_pack.AddStr(MakeKey("Dialogs", "3"), string_view {"Unexpected"});

        localized_pack.FixStr(base_pack);

        CHECK(localized_pack.GetSize() == 2);
        CHECK(localized_pack.GetStr(MakeKey("Dialogs", "1"), 0) == "BaseOne");
        CHECK(localized_pack.GetStr(MakeKey("Dialogs", "2"), 0) == "LocalizedTwo");
        CHECK(localized_pack.GetStr(MakeKey("Dialogs", "3")).empty());
    }

    SECTION("FixStrMatchesStructuredKeysDirectly")
    {
        TextPack base_pack {&TestHashes};
        base_pack.AddStr(TextPackKey::FromParts(TestHashes, "Items", "LaserRifle", "Name"), string_view {"Laser Rifle"});
        base_pack.AddStr(TextPackKey::FromParts(TestHashes, "Items", "LaserRifle", "Desc"), string_view {"Base description"});

        TextPack localized_pack {&TestHashes};
        localized_pack.AddStr(TextPackKey::FromParts(TestHashes, "Items", "LaserRifle", "Name"), string_view {"Лазерная винтовка"});
        localized_pack.AddStr(TextPackKey::FromParts(TestHashes, "Items", "Unused", "Desc"), string_view {"Лишнее"});

        localized_pack.FixStr(base_pack);

        CHECK(localized_pack.GetStr(TextPackKey::FromParts(TestHashes, "Items", "LaserRifle", "Name"), 0) == "Лазерная винтовка");
        CHECK(localized_pack.GetStr(TextPackKey::FromParts(TestHashes, "Items", "LaserRifle", "Desc"), 0) == "Base description");
        CHECK(localized_pack.GetStr(TextPackKey::FromParts(TestHashes, "Items", "Unused", "Desc")).empty());
    }

    SECTION("LoadFromMapAndClearWorkTogether")
    {
        TextPack pack {&TestHashes};
        auto structured_key {TextPackKey::FromParts(TestHashes, "Items", "LaserRifle", "Desc")};
        map<string, string> entries {{"7", "Seven"}, {"11", "Eleven"}, {FormatKey(structured_key), "Description"}};

        pack.LoadFromMap(entries, "Dialogs");

        CHECK(pack.GetSize() == 3);
        CHECK(pack.GetStr(MakeKey("Dialogs", "7"), 0) == "Seven");
        CHECK(pack.GetStr(MakeKey("Dialogs", "11"), 0) == "Eleven");
        CHECK(pack.GetStr(structured_key, 0) == "Description");

        pack.Clear();

        CHECK(pack.GetSize() == 0);
        CHECK(pack.GetStr(MakeKey("Dialogs", "7")).empty());
        CHECK(pack.GetStr(structured_key).empty());
    }

    SECTION("MergeEraseAndIntersectionTrackSharedKeys")
    {
        TextPack base_pack {&TestHashes};
        base_pack.AddStr(MakeKey("Dialogs", "1"), string_view {"BaseOne"});
        base_pack.AddStr(MakeKey("Dialogs", "2"), string_view {"BaseTwo"});

        TextPack incoming_pack {&TestHashes};
        incoming_pack.AddStr(MakeKey("Dialogs", "2"), string_view {"IncomingTwo"});
        incoming_pack.AddStr(MakeKey("Dialogs", "3"), string_view {"IncomingThree"});

        CHECK(base_pack.CheckIntersections(incoming_pack));

        base_pack.Merge(incoming_pack);

        CHECK(base_pack.GetSize() == 4);
        CHECK(base_pack.GetStrCount(MakeKey("Dialogs", "2")) == 2);
        CHECK(base_pack.GetStr(MakeKey("Dialogs", "2"), 0) == "BaseTwo");
        CHECK(base_pack.GetStr(MakeKey("Dialogs", "2"), 1) == "IncomingTwo");
        CHECK(base_pack.GetStr(MakeKey("Dialogs", "3"), 0) == "IncomingThree");

        base_pack.EraseStr(MakeKey("Dialogs", "2"));

        CHECK(base_pack.GetStrCount(MakeKey("Dialogs", "2")) == 0);
        CHECK(base_pack.GetStr(MakeKey("Dialogs", "2")).empty());
        CHECK(base_pack.GetSize() == 2);

        TextPack disjoint_pack {&TestHashes};
        disjoint_pack.AddStr(MakeKey("Dialogs", "99"), string_view {"OnlyHere"});
        CHECK_FALSE(base_pack.CheckIntersections(disjoint_pack));
    }

    SECTION("GetStrSkipOutOfRangeReturnsEmptyString")
    {
        TextPack pack {&TestHashes};
        auto key {MakeKey("Dialogs", "5")};
        pack.AddStr(key, string_view {"Alpha"});
        pack.AddStr(key, string_view {"Beta"});

        CHECK(pack.GetStr(key, 0) == "Alpha");
        CHECK(pack.GetStr(key, 1) == "Beta");
        CHECK(pack.GetStr(key, 2).empty());
        CHECK(pack.GetStr(MakeKey("Dialogs", "42"), 0).empty());
    }

    SECTION("RandomVariantPickIsUniformAcrossTheWholeSet")
    {
        // An off-by-one in the pick gives the first line two of the set's shares, which a player hears
        // as a character repeating one phrase, so the distribution itself is this lookup's contract
        constexpr size_t VARIANT_COUNT {4};
        constexpr size_t SAMPLE_COUNT {20000};
        constexpr size_t EXPECTED {SAMPLE_COUNT / VARIANT_COUNT};
        // Generous enough that a fair generator never trips it, tight enough to catch the doubled first share
        constexpr size_t TOLERANCE {EXPECTED / 2};

        TextPack pack {&TestHashes};
        auto key {MakeKey("Dialogs", "Bark")};
        vector<string> variants {"Alpha", "Beta", "Gamma", "Delta"};

        for (const auto& variant : variants) {
            pack.AddStr(key, string_view {variant});
        }

        REQUIRE(pack.GetStrCount(key) == VARIANT_COUNT);

        map<string, size_t> hits {};

        for (size_t i {0}; i < SAMPLE_COUNT; i++) {
            hits[string(pack.GetStr(key))]++;
        }

        REQUIRE(hits.size() == VARIANT_COUNT);

        for (const auto& variant : variants) {
            size_t count {hits[variant]};
            INFO("variant " << variant << " picked " << count << " times, expected about " << EXPECTED);
            CHECK(count > EXPECTED - TOLERANCE);
            CHECK(count < EXPECTED + TOLERANCE);
        }
    }

    SECTION("MalformedLoadFromFotxtThrowsWithoutAddingEntries")
    {
        vector<string> malformed_inputs {
            "Valid = \"Text\"\nNoSeparator \"Text\"",
            "= \"Empty key\"",
            "One Two Three Four = \"Too many key parts\"",
            "Bad\"Key = \"Text\"",
            "Valid = \"Text\"\nOpen = \"Never closed\nstill open",
            "Valid = \"Text\"\nBroken = \"Literal\nline break\"",
            "Valid = \"Text\"\n[Section]\nKey = \"Text\"",
            "Valid = \"Text\"\n[]\nKey = \"Text\"",
            "Valid = \"Text\"\nValid += \"More\"",
            "Tail = \"Closed\" garbage",
            "Escape = trailing\\",
            "Valid = \"Text\"\n[Dialogs russ]\nOther = \"Second language\"",
        };

        for (const auto& input : malformed_inputs) {
            TextPack pack {&TestHashes};
            pack.AddStr(MakeKey("Dialogs", "Existing"), string_view {"Kept"});

            INFO(input);
            CHECK_THROWS_AS(LoadFotxt(pack, "[Dialogs engl]\n" + input, "Dialogs.engl.fotxt"), TextPackException);
            CHECK(pack.GetSize() == 1);
            CHECK(pack.GetStr(MakeKey("Dialogs", "Valid")).empty());
        }

        TextPack pack {&TestHashes};
        CHECK_THROWS_AS(LoadFotxt(pack, "Key = \"Text\"", "Dialogs.engl.fotxt"), TextPackException);
    }

    SECTION("LoadFromFotxtRejectsRemovedBraceSyntax")
    {
        FO_TEMPORARY_COMPAT(FotxtBraceSyntax, "2027-03-31");

        for (string_view input : {"[Dialogs engl]\nValid = \"Text\"\n{20}{}{Removed brace syntax}", "[Dialogs engl]\nValid = \"Text\"\n{20}{}{Removed = brace syntax}"}) {
            TextPack pack {&TestHashes};

            INFO(input);
            CHECK_THROWS_WITH(LoadFotxt(pack, input, "Dialogs.engl.fotxt"), Catch::Matchers::ContainsSubstring("removed brace syntax"));
            CHECK(pack.GetSize() == 0);
        }
    }

    SECTION("FixPacksAddsMissingLanguagesAndNormalizesAgainstBase")
    {
        BakeLanguageConfig bake_languages {TextPack::ParseBakeLanguages(vector<string> {"engl", "russ", "germ"})};
        vector<pair<string, map<string, TextPack>>> lang_packs {};

        TextPack engl_dialogs {&TestHashes};
        engl_dialogs.AddStr(MakeKey("Dialogs", "1"), string_view {"Hello"});
        engl_dialogs.AddStr(MakeKey("Dialogs", "2"), string_view {"World"});

        TextPack engl_items {&TestHashes};
        engl_items.AddStr(MakeKey("Items", "10"), string_view {"Item"});

        TextPack russ_dialogs {&TestHashes};
        russ_dialogs.AddStr(MakeKey("Dialogs", "2"), string_view {"Mir"});
        russ_dialogs.AddStr(MakeKey("Dialogs", "3"), string_view {"Extra"});

        TextPack unsupported_dialogs {&TestHashes};
        unsupported_dialogs.AddStr(MakeKey("Dialogs", "1"), string_view {"Hola"});

        lang_packs.emplace_back("engl", map<string, TextPack> {});
        lang_packs[0].second.emplace("Dialogs", engl_dialogs);
        lang_packs[0].second.emplace("Items", engl_items);

        lang_packs.emplace_back("russ", map<string, TextPack> {});
        lang_packs[1].second.emplace("Dialogs", russ_dialogs);

        lang_packs.emplace_back("span", map<string, TextPack> {});
        lang_packs[2].second.emplace("Dialogs", unsupported_dialogs);

        TextPack::FixPacks(bake_languages, lang_packs);

        REQUIRE(lang_packs.size() == 3);
        CHECK(lang_packs[0].first == "engl");
        CHECK(lang_packs[1].first == "russ");
        CHECK(lang_packs[2].first == "germ");

        const auto& russ_pack {lang_packs[1].second};
        REQUIRE(russ_pack.size() == 2);
        CHECK(russ_pack.contains("Dialogs"));
        CHECK(russ_pack.contains("Items"));
        CHECK(russ_pack.at("Dialogs").GetStr(MakeKey("Dialogs", "1"), 0) == "Hello");
        CHECK(russ_pack.at("Dialogs").GetStr(MakeKey("Dialogs", "2"), 0) == "Mir");
        CHECK(russ_pack.at("Dialogs").GetStr(MakeKey("Dialogs", "3")).empty());
        CHECK(russ_pack.at("Items").GetStr(MakeKey("Items", "10"), 0) == "Item");

        const auto& germ_pack {lang_packs[2].second};
        REQUIRE(germ_pack.size() == 2);
        CHECK(germ_pack.at("Dialogs").GetStr(MakeKey("Dialogs", "1"), 0) == "Hello");
        CHECK(germ_pack.at("Dialogs").GetStr(MakeKey("Dialogs", "2"), 0) == "World");
        CHECK(germ_pack.at("Items").GetStr(MakeKey("Items", "10"), 0) == "Item");
    }

    SECTION("FixPacksBootstrapsDefaultLanguageWhenInputIsEmpty")
    {
        BakeLanguageConfig bake_languages {TextPack::ParseBakeLanguages(vector<string> {"engl", "russ"})};
        vector<pair<string, map<string, TextPack>>> lang_packs {};

        TextPack::FixPacks(bake_languages, lang_packs);

        REQUIRE(lang_packs.size() == 2);
        CHECK(lang_packs[0].first == "engl");
        CHECK(lang_packs[1].first == "russ");
        CHECK(lang_packs[0].second.empty());
        CHECK(lang_packs[1].second.empty());
    }

    SECTION("FixPacksInheritsMissingTextFromConfiguredLanguageParent")
    {
        BakeLanguageConfig bake_languages {TextPack::ParseBakeLanguages(vector<string> {"russ", "engl", "ru18:russ", "en18:engl"})};
        vector<pair<string, map<string, TextPack>>> lang_packs {};

        TextPack russ_dialogs {&TestHashes};
        russ_dialogs.AddStr(MakeKey("Dialogs", "1"), string_view {"Базовая реплика"});
        russ_dialogs.AddStr(MakeKey("Dialogs", "2"), string_view {"Базовый ответ"});

        TextPack engl_dialogs {&TestHashes};
        engl_dialogs.AddStr(MakeKey("Dialogs", "1"), string_view {"Base line"});
        engl_dialogs.AddStr(MakeKey("Dialogs", "2"), string_view {"Base answer"});

        TextPack en18_dialogs {&TestHashes};
        en18_dialogs.AddStr(MakeKey("Dialogs", "2"), string_view {"Adult answer"});

        lang_packs.emplace_back("russ", map<string, TextPack> {});
        lang_packs[0].second.emplace("Dialogs", russ_dialogs);
        lang_packs.emplace_back("engl", map<string, TextPack> {});
        lang_packs[1].second.emplace("Dialogs", engl_dialogs);
        lang_packs.emplace_back("en18", map<string, TextPack> {});
        lang_packs[2].second.emplace("Dialogs", en18_dialogs);

        TextPack::FixPacks(bake_languages, lang_packs);

        auto en18_it {std::ranges::find_if(lang_packs, [](const auto& lang_pack) { return lang_pack.first == "en18"; })};
        REQUIRE(en18_it != lang_packs.end());
        const auto& en18_pack {en18_it->second.at("Dialogs")};
        CHECK(en18_pack.GetStr(MakeKey("Dialogs", "1"), 0) == "Base line");
        CHECK(en18_pack.GetStr(MakeKey("Dialogs", "2"), 0) == "Adult answer");

        auto ru18_it {std::ranges::find_if(lang_packs, [](const auto& lang_pack) { return lang_pack.first == "ru18"; })};
        REQUIRE(ru18_it != lang_packs.end());
        const auto& ru18_pack {ru18_it->second.at("Dialogs")};
        CHECK(ru18_pack.GetStr(MakeKey("Dialogs", "1"), 0) == "Базовая реплика");
        CHECK(ru18_pack.GetStr(MakeKey("Dialogs", "2"), 0) == "Базовый ответ");
    }

    SECTION("ParseBakeLanguagesNormalizesInlineFallbacks")
    {
        BakeLanguageConfig bake_languages {TextPack::ParseBakeLanguages(vector<string> {"russ", "engl", "ru18:russ", "en18:engl"})};

        CHECK(bake_languages.Languages == vector<string> {"russ", "engl", "ru18", "en18"});
        CHECK(bake_languages.Fallbacks == map<string, string> {{"en18", "engl"}, {"ru18", "russ"}});
    }

    SECTION("GetFallbackLanguageFollowsDeclaredParentThenBaseLanguage")
    {
        BakeLanguageConfig bake_languages {TextPack::ParseBakeLanguages(vector<string> {"russ", "engl", "ru18:russ", "en18:engl"})};

        CHECK(TextPack::GetFallbackLanguage(bake_languages, "russ").empty());
        CHECK(TextPack::GetFallbackLanguage(bake_languages, "engl") == "russ");
        CHECK(TextPack::GetFallbackLanguage(bake_languages, "ru18") == "russ");
        CHECK(TextPack::GetFallbackLanguage(bake_languages, "en18") == "engl");
        CHECK_THROWS(TextPack::GetFallbackLanguage(bake_languages, "span"));
    }

    SECTION("ParseBakeLanguagesRejectsInvalidDeclarations")
    {
        CHECK_THROWS(TextPack::ParseBakeLanguages(vector<string> {}));
        CHECK_THROWS(TextPack::ParseBakeLanguages(vector<string> {"russ", "en18:"}));
        CHECK_THROWS(TextPack::ParseBakeLanguages(vector<string> {"russ", ":russ"}));
        CHECK_THROWS(TextPack::ParseBakeLanguages(vector<string> {"russ", "en18:engl:extra"}));
        CHECK_THROWS(TextPack::ParseBakeLanguages(vector<string> {"russ", "en18:engl"}));
        CHECK_THROWS(TextPack::ParseBakeLanguages(vector<string> {"russ", "engl:en18", "en18"}));
        CHECK_THROWS(TextPack::ParseBakeLanguages(vector<string> {"russ", "engl", "en18:engl", "en18:russ"}));
    }
}

FO_END_NAMESPACE
