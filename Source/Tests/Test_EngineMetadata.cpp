// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "AnimationInfo.h"
#include "EngineBase.h"
#include "EntityProtos.h"
#include "Test_BakerHelpers.h"
#include "TextPack.h"

FO_BEGIN_NAMESPACE

using MigrationRulesMap = unordered_map<hstring, unordered_map<hstring, unordered_map<hstring, hstring>>>;

static auto MakeSpriteAnimationInfoResources() -> FileSystem
{
    SpriteInfoFileEntry entry {
        .SourcePath = "Art/Test.png",
        .ResourcePath = "Art/Test.png",
        .Info =
            {
                .Directions =
                    {
                        SpriteDirInfo {
                            .Frames =
                                {
                                    SpriteFrameInfo {.Offset = {-3, 4}, .Size = {2, 1}, .NextOffset = {5, -6}, .Duration = std::chrono::milliseconds {37}},
                                    SpriteFrameInfo {.SharedFrameIndex = 0, .Offset = {-3, 4}, .Size = {2, 1}, .NextOffset = {5, -6}, .Duration = std::chrono::milliseconds {38}},
                                },
                        },
                    },
            },
    };

    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("SpriteInfoTestPack")};
    source->AddFile("SpriteInfo/TestPack.foinfo", WriteSpriteInfoFile({entry}));

    FileSystem resources {};
    resources.AddCustomSource(std::move(source));
    return resources;
}

static void CheckSpriteAnimationInfoRejected(string_view content)
{
    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("InvalidSpriteInfoTestPack")};
    source->AddFile("SpriteInfo/TestPack.foinfo", content);

    FileSystem resources {};
    resources.AddCustomSource(std::move(source));

    EngineMetadata meta {[] { }};
    CHECK_THROWS_AS(meta.RegisterAnimationInfo(resources), VerificationException);
}

#if FO_ENABLE_3D

static constexpr string_view VALID_ANIMATION_DURATIONS {R"(StateAnimations = 1
ActionAnimations = 3
DurationsMs = 500
)"};

static constexpr string_view VALID_ANIMATION_BOUNDS {R"(BoundsStateAnimations = 1
BoundsActionAnimations = 1
BoundsMinX = -1
BoundsMinY = -1
BoundsMinZ = 0
BoundsMaxX = 1
BoundsMaxY = 1
BoundsMaxZ = 2
)"};

static constexpr string_view VALID_MODEL_ANIMATION_INFO {R"([Critters/Test.fo3d]
BoundsVersion = 2
ModelBoundsMinX = -2
ModelBoundsMinY = -1
ModelBoundsMinZ = 0
ModelBoundsMaxX = 2
ModelBoundsMaxY = 1
ModelBoundsMaxZ = 4
ViewBoundsMinX = -1
ViewBoundsMinY = -0.5
ViewBoundsMinZ = 0
ViewBoundsMaxX = 1
ViewBoundsMaxY = 0.5
ViewBoundsMaxZ = 3
StateAnimations = 1 1
ActionAnimations = 3 5
DurationsMs = 500 250
Events = 1|3|0.25|FootstepL|L_Toes 1|3|0.75|FootstepR|R_Toes 1|5|0.5|Shot|
BoundsStateAnimations = 1
BoundsActionAnimations = 1
BoundsMinX = -1.5
BoundsMinY = -0.75
BoundsMinZ = 0.25
BoundsMaxX = 1.5
BoundsMaxY = 0.75
BoundsMaxZ = 3.5

[Critters/Static.fo3d]
BoundsVersion = 2
ModelBoundsMinX = -4
ModelBoundsMinY = -3
ModelBoundsMinZ = -2
ModelBoundsMaxX = 4
ModelBoundsMaxY = 3
ModelBoundsMaxZ = 2
ViewBoundsMinX = -2
ViewBoundsMinY = -1
ViewBoundsMinZ = -0.5
ViewBoundsMaxX = 2
ViewBoundsMaxY = 1
ViewBoundsMaxZ = 1.5

)"};

static auto MakeModelAnimationInfoResources(string_view content) -> FileSystem
{
    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("AnimationInfoTestPack")};
    source->AddFile("ModelAnimationInfo.foinfo", content);

    FileSystem resources {};
    resources.AddCustomSource(std::move(source));
    return resources;
}

static auto MakeModelAnimationInfoDocument(string_view animation_fields, string_view bounds_version = "2", string_view model_bounds_max_x = "2") -> string
{
    return strex(R"([Critters/Test.fo3d]
BoundsVersion = {}
ModelBoundsMinX = -2
ModelBoundsMinY = -1
ModelBoundsMinZ = 0
ModelBoundsMaxX = {}
ModelBoundsMaxY = 1
ModelBoundsMaxZ = 4
ViewBoundsMinX = -1
ViewBoundsMinY = -0.5
ViewBoundsMinZ = 0
ViewBoundsMaxX = 1
ViewBoundsMaxY = 0.5
ViewBoundsMaxZ = 3
{}
)",
        bounds_version, model_bounds_max_x, animation_fields);
}

static void CheckModelAnimationInfoRejected(string_view content)
{
    EngineMetadata meta {[] { }};
    FileSystem resources {MakeModelAnimationInfoResources(content)};
    CHECK_THROWS_AS(meta.RegisterAnimationInfo(resources), VerificationException);
}

#endif

static void AddTestMigrationRule(EngineMetadata& meta, string_view target, string_view replacement)
{
    meta.RegisterPropertyMigrationRule("Item", "Rename", target, replacement);
}

static auto HashTestMigrationToken(EngineMetadata& meta, string_view value) -> hstring
{
    return meta.Hashes.to_hashed_string(value);
}

TEST_CASE("PropertyMigrationActionsValidateSchema")
{
    EngineMetadata meta {[] { }};
    meta.RegisterSide(EngineSideKind::ServerSide);
    auto registrar {meta.RegisterEntityType("Item", true, false, true, true, true)};
    auto stored {registrar->RegisterProperty({"Server", "hstring", "Stored", "Mutable", "Persistent"})};
    (void)registrar->RegisterProperty({"Server", "hstring", "Transient", "Mutable"});

    CHECK_THROWS_AS(meta.RegisterPropertyMigrationRule("MissingOwner", "Transform", "Stored", "Migrate"), VerificationException);
    CHECK_THROWS_AS(meta.RegisterPropertyMigrationRule("Item", "Transform", "Missing", "Migrate"), VerificationException);
    CHECK_THROWS_AS(meta.RegisterPropertyMigrationRule("Item", "Transform", "Transient", "Migrate"), VerificationException);
    CHECK_THROWS_AS(meta.RegisterPropertyMigrationRule("Item", "Guess", "Stored", "Migrate"), VerificationException);
    CHECK_NOTHROW(meta.RegisterPropertyMigrationRule("Item", "Transform", "Stored", "Migrate"));
    CHECK(stored->GetMigratorName() == "Migrate");
    CHECK_THROWS_AS(meta.RegisterPropertyMigrationRule("Item", "Transform", "Stored", "Again"), VerificationException);

    SECTION("ExistingRenameDestination")
    {
        meta.RegisterPropertyMigrationRule("Item", "Rename", "Old", "Stored");

        CHECK_NOTHROW(meta.FinalizeRegistration());
    }

    SECTION("MissingRenameDestination")
    {
        meta.RegisterPropertyMigrationRule("Item", "Rename", "Old", "Missing");

        CHECK_THROWS_AS(meta.FinalizeRegistration(), VerificationException);
    }

    SECTION("TransformRequiresBoundFunction")
    {
        CHECK_THROWS_WITH(meta.VerifyDocumentMigrators(), Catch::Matchers::ContainsSubstring("Property migrator function is missing"));

        stored->SetMigrator([](const AnyData::Value&, const AnyData::Document&) -> optional<AnyData::Value> { return std::nullopt; });

        CHECK_NOTHROW(meta.VerifyDocumentMigrators());
    }
}

static auto ResolveTestMigrationRule(EngineMetadata& meta, string_view target) -> optional<hstring>
{
    return meta.CheckMigrationRule(HashTestMigrationToken(meta, "Property"), HashTestMigrationToken(meta, "Item"), HashTestMigrationToken(meta, target));
}

TEST_CASE("EngineMetadata")
{
    SECTION("RefTypeRejectsVirtualFieldsBeforePublishingLayout")
    {
        EngineMetadata meta {[] { }};
        meta.RegisterSide(EngineSideKind::ServerSide);
        meta.RegisterRefType("StoredRecord");
        CHECK_THROWS(meta.RegisterRefTypeLayout("StoredRecord", {{"Value", "int32", "Virtual"}}));
        CHECK_NOTHROW(meta.RegisterRefTypeLayout("StoredRecord", {{"Value", "int32"}}));
    }

    SECTION("NativeValueSizeMismatchDoesNotPublishLayout")
    {
        EngineMetadata meta {[] { }};
        meta.RegisterValueType("NativeValue", sizeof(int64_t));
        CHECK_THROWS(meta.RegisterValueTypeLayout("NativeValue", {{"Value", "int32"}}));
        CHECK_NOTHROW(meta.RegisterValueTypeLayout("NativeValue", {{"Value", "int64"}}));
    }

    SECTION("ValueTypeIsAlwaysPlainPackedData")
    {
        EngineMetadata meta {[] { }};
        meta.RegisterSide(EngineSideKind::ServerSide);
        meta.RegisterRefType("ComplexRecord");
        meta.RegisterEntityType("Map", true, false, true, true, true);

        // Nothing but primitives, enums, hashed strings and single-field structs gets into a value type
        meta.RegisterValueType("HoldsString");
        CHECK_THROWS(meta.RegisterValueTypeLayout("HoldsString", {{"Text", "string"}}));
        meta.RegisterValueType("HoldsRefType");
        CHECK_THROWS(meta.RegisterValueTypeLayout("HoldsRefType", {{"Record", "ComplexRecord"}}));
        meta.RegisterValueType("HoldsEntity");
        CHECK_THROWS(meta.RegisterValueTypeLayout("HoldsEntity", {{"Owner", "Map"}}));

        // A field that would need padding is rejected, and so is a tail both compilers would pad
        meta.RegisterValueType("NeedsPadding");
        CHECK_THROWS(meta.RegisterValueTypeLayout("NeedsPadding", {{"Small", "int8"}, {"Wide", "int32"}}));
        meta.RegisterValueType("NeedsTailPadding");
        CHECK_THROWS(meta.RegisterValueTypeLayout("NeedsTailPadding", {{"Wide", "int32"}, {"Small", "bool"}}));

        meta.RegisterValueType("Wrapper");
        meta.RegisterValueTypeLayout("Wrapper", {{"Value", "hstring"}});
        meta.RegisterValueType("Pair");
        meta.RegisterValueTypeLayout("Pair", {{"First", "int32"}, {"Second", "int32"}});

        // A struct of several fields cannot nest, so a value type never grows a layout of its own inside another
        meta.RegisterValueType("HoldsPair");
        CHECK_THROWS(meta.RegisterValueTypeLayout("HoldsPair", {{"Inner", "Pair"}, {"Tail", "int64"}}));

        meta.RegisterValueType("Plain");
        meta.RegisterValueTypeLayout("Plain", {{"Tag", "Wrapper"}, {"Name", "hstring"}, {"Count", "int64"}});

        const BaseTypeDesc& plain_type {meta.GetBaseType("Plain")};
        REQUIRE(plain_type.StructLayout);
        CHECK(plain_type.IsStruct);
        CHECK_FALSE(plain_type.IsRefType);

        size_t packed_size {0};

        for (const FieldDesc& field : plain_type.StructLayout->Fields) {
            CHECK(field.Offset == packed_size);
            packed_size += field.Type.Size;
        }

        CHECK(plain_type.Size == packed_size);
        CHECK(meta.GetBaseType("ComplexRecord").IsRefType);
        CHECK_FALSE(meta.GetBaseType("ComplexRecord").IsStruct);
    }

    SECTION("BuiltinProtoEntityTypesUseDedicatedProtoFlag")
    {
        EngineMetadata meta {[] { }};
        meta.RegisterSide(EngineSideKind::ServerSide);
        meta.RegisterEntityType("Map", true, false, true, true, true);

        CHECK_FALSE(meta.IsFixedType("ProtoMap"));
        CHECK_FALSE(meta.IsFixedType("StaticMap"));
        CHECK_FALSE(meta.IsFixedType("AbstractMap"));

        const auto& proto_map_type {meta.GetBaseType("ProtoMap")};
        CHECK(proto_map_type.IsEntity);
        CHECK(proto_map_type.IsEntityProto);
        CHECK_FALSE(proto_map_type.IsFixedType);
        CHECK(proto_map_type.Size == sizeof(hstring::hash_t));
    }

    SECTION("ValueTypeLayoutMatchesNativeTextPackKey")
    {
        EngineMetadata meta {[] { }};
        static_assert(std::is_trivially_copyable_v<TextPackKey>);
        meta.RegisterValueType("TextPackName", sizeof(TextPackName));
        meta.RegisterValueType("TextPackKey", sizeof(TextPackKey));
        meta.RegisterValueTypeLayout("TextPackName", {{"Name", "hstring"}});
        meta.RegisterValueTypeLayout("TextPackKey", {{"Collection", "TextPackName"}, {"Key1", "hstring"}, {"Key2", "hstring"}, {"Key3", "hstring"}});

        const BaseTypeDesc& hstring_type {meta.GetBaseType("hstring")};
        CHECK(hstring_type.Size == sizeof(hstring::hash_t));
        CHECK(hstring_type.Size == sizeof(hstring));

        const BaseTypeDesc& text_key_type {meta.GetBaseType("TextPackKey")};
        REQUIRE(text_key_type.StructLayout);
        CHECK(text_key_type.Size == sizeof(hstring::hash_t) * 4);
        CHECK(text_key_type.Size == sizeof(TextPackKey));

        // A value type is plain data: the native twin copies byte for byte into storage laid out by the metadata
        CHECK(text_key_type.StructLayout->NativeSize == sizeof(TextPackKey));
        TextPackKey source {meta.Hashes.to_hashed_string("native-value-key")};
        array<uint8_t, sizeof(TextPackKey)> storage {};
        memory::copy(storage.data(), &source, text_key_type.Size);
        TextPackKey copy {};
        memory::copy(&copy, storage.data(), text_key_type.Size);
        CHECK(copy == source);

        const auto& fields {text_key_type.StructLayout->Fields};
        REQUIRE(fields.size() == 4);
        CHECK(fields[0].Offset == 0);
        CHECK(fields[1].Offset == sizeof(hstring::hash_t));
        CHECK(fields[2].Offset == sizeof(hstring::hash_t) * 2);
        CHECK(fields[3].Offset == sizeof(hstring::hash_t) * 3);
        CHECK(fields[0].Offset == offsetof(TextPackKey, Collection));
        CHECK(fields[1].Offset == offsetof(TextPackKey, Key1));
        CHECK(fields[2].Offset == offsetof(TextPackKey, Key2));
        CHECK(fields[3].Offset == offsetof(TextPackKey, Key3));
    }

    SECTION("MissingMigrationRuleReturnsEmpty")
    {
        EngineMetadata meta {[] { }};

        CHECK_FALSE(ResolveTestMigrationRule(meta, "OldField").has_value());
    }

    SECTION("MigrationRuleChainsResolveToFinalTarget")
    {
        EngineMetadata meta {[] { }};
        AddTestMigrationRule(meta, "OldField", "MiddleField");
        AddTestMigrationRule(meta, "MiddleField", "NewField");

        optional<hstring> resolved {ResolveTestMigrationRule(meta, "OldField")};
        REQUIRE(resolved.has_value());
        CHECK(resolved.value() == HashTestMigrationToken(meta, "NewField"));
    }

    SECTION("DuplicateMigrationRuleTargetRejected")
    {
        EngineMetadata meta {[] { }};
        AddTestMigrationRule(meta, "OldField", "MiddleField");

        CHECK_THROWS_AS(AddTestMigrationRule(meta, "OldField", "NewField"), VerificationException);
    }

    SECTION("SelfReferencingMigrationRuleRejected")
    {
        EngineMetadata meta {[] { }};

        CHECK_THROWS_AS(AddTestMigrationRule(meta, "OldField", "OldField"), VerificationException);
    }

    SECTION("CyclicMigrationRuleChainRejected")
    {
        EngineMetadata meta {[] { }};
        AddTestMigrationRule(meta, "OldField", "MiddleField");
        AddTestMigrationRule(meta, "MiddleField", "NewField");

        CHECK_THROWS_AS(AddTestMigrationRule(meta, "NewField", "OldField"), VerificationException);
    }

    SECTION("BulkMigrationRulesWithCycleRejected")
    {
        EngineMetadata meta {[] { }};
        MigrationRulesMap migration_rules {};
        hstring rule_name {HashTestMigrationToken(meta, "Property")};
        hstring extra_info {HashTestMigrationToken(meta, "Item")};

        migration_rules[rule_name][extra_info].emplace(HashTestMigrationToken(meta, "OldField"), HashTestMigrationToken(meta, "MiddleField"));
        migration_rules[rule_name][extra_info].emplace(HashTestMigrationToken(meta, "MiddleField"), HashTestMigrationToken(meta, "OldField"));

        CHECK_THROWS_AS(meta.RegisterMigrationRules(std::move(migration_rules)), VerificationException);
    }

    SECTION("PropertyMigrationRuleRetiringRegisteredPropertyRejected")
    {
        EngineMetadata meta {[] { }};
        meta.RegisterSide(EngineSideKind::ServerSide);
        auto registrar {meta.RegisterEntityType("Item", true, false, true, true, true)};
        (void)registrar->RegisterProperty({"Common", "int32", "Step", "Mutable", "Persistent", "PublicSync"});
        (void)registrar->RegisterProperty({"Common", "int32", "LegacyStep", "Mutable", "Persistent", "PublicSync"});
        AddTestMigrationRule(meta, "OldStep", "Step");
        CHECK_NOTHROW(meta.FinalizeRegistration());

        EngineMetadata reuse_meta {[] { }};
        reuse_meta.RegisterSide(EngineSideKind::ServerSide);
        auto reuse_registrar {reuse_meta.RegisterEntityType("Item", true, false, true, true, true)};
        (void)reuse_registrar->RegisterProperty({"Common", "int32", "Step", "Mutable", "Persistent", "PublicSync"});
        (void)reuse_registrar->RegisterProperty({"Common", "int32", "LegacyStep", "Mutable", "Persistent", "PublicSync"});
        AddTestMigrationRule(reuse_meta, "Step", "LegacyStep");
        CHECK_THROWS_AS(reuse_meta.FinalizeRegistration(), VerificationException);
    }

    SECTION("ProtoMigrationRuleRetiringRegisteredPrototypeRejected")
    {
        EngineMetadata meta {[] { }};
        meta.RegisterSide(EngineSideKind::ServerSide);
        auto registrar {meta.RegisterEntityType("Item", true, false, true, true, true)};
        meta.RegisterProto(meta.Hashes.to_hashed_string("Item"), safe_alloc::make_refcounted<ProtoItem>(meta.Hashes.to_hashed_string("Rifle"), registrar));
        meta.RegisterProtoMigrationRule("Item", "Rename", "OldRifle", "Rifle");
        CHECK_NOTHROW(meta.FinalizeRegistration());

        EngineMetadata reuse_meta {[] { }};
        reuse_meta.RegisterSide(EngineSideKind::ServerSide);
        auto reuse_registrar {reuse_meta.RegisterEntityType("Item", true, false, true, true, true)};
        reuse_meta.RegisterProto(reuse_meta.Hashes.to_hashed_string("Item"), safe_alloc::make_refcounted<ProtoItem>(reuse_meta.Hashes.to_hashed_string("Rifle"), reuse_registrar));
        reuse_meta.RegisterProto(reuse_meta.Hashes.to_hashed_string("Item"), safe_alloc::make_refcounted<ProtoItem>(reuse_meta.Hashes.to_hashed_string("Carbine"), reuse_registrar));
        reuse_meta.RegisterProtoMigrationRule("Item", "Rename", "Carbine", "Rifle");
        CHECK_THROWS_AS(reuse_meta.FinalizeRegistration(), VerificationException);
    }

    SECTION("EnumMigrationRuleRetiringRegisteredEntryRejected")
    {
        EngineMetadata meta {[] { }};
        meta.RegisterEnumGroup("TestBody", "int32", {{"Men", 0}, {"Dog", 1}});
        meta.RegisterMigrationRule("Enum", "TestBody", "Raider", "Men");
        CHECK_NOTHROW(meta.FinalizeRegistration());

        EngineMetadata reuse_meta {[] { }};
        reuse_meta.RegisterEnumGroup("TestBody", "int32", {{"Men", 0}, {"Dog", 1}, {"Raider", 2}});
        reuse_meta.RegisterMigrationRule("Enum", "TestBody", "Raider", "Men");
        CHECK_THROWS_AS(reuse_meta.FinalizeRegistration(), VerificationException);
    }
}

TEST_CASE("EngineMetadataSpriteAnimationInfo")
{
    SECTION("ParsesSpritePayloadWithout3DDependency")
    {
        EngineMetadata meta {[] { }};
        FileSystem resources {MakeSpriteAnimationInfoResources()};
        meta.RegisterAnimationInfo(resources);

        auto info {meta.GetAnimationInfo(meta.Hashes.to_hashed_string("Art/Test.png"))};
        REQUIRE(static_cast<bool>(info));
        REQUIRE(info->Sprite.has_value());
        const SpriteInfo& sprite_info {*info->Sprite};
        CHECK(sprite_info.Directions[0].Frames.size() == 2);
        CHECK(GetSpriteDirDuration(sprite_info.Directions[0]) == std::chrono::milliseconds {75});
        REQUIRE(sprite_info.Directions.size() == 1);
        REQUIRE(sprite_info.Directions.front().Frames.size() == 2);
        CHECK(sprite_info.Directions.front().Frames.front().Offset == ipos32 {-3, 4});
        REQUIRE(sprite_info.Directions.front().Frames.back().SharedFrameIndex.has_value());
        CHECK(*sprite_info.Directions.front().Frames.back().SharedFrameIndex == 0);
        CHECK_FALSE(static_cast<bool>(meta.GetAnimationInfo(meta.Hashes.to_hashed_string("Art/Missing.png"))));
    }

    SECTION("RejectsUnsupportedSpriteInfoVersion")
    {
        FileSystem resources {MakeSpriteAnimationInfoResources()};
        File info_file {resources.ReadFile("SpriteInfo/TestPack.foinfo")};
        string invalid_info {info_file.GetStr()};
        invalid_info = strex(invalid_info).replace(strex("InfoVersion = {}", SPRITE_INFO_VERSION).str(), strex("InfoVersion = {}", SPRITE_INFO_VERSION + 1).str()).str();

        CheckSpriteAnimationInfoRejected(invalid_info);
    }

    SECTION("RejectsNegativeFrameCount")
    {
        FileSystem resources {MakeSpriteAnimationInfoResources()};
        File info_file {resources.ReadFile("SpriteInfo/TestPack.foinfo")};
        string invalid_info {info_file.GetStr()};
        invalid_info = strex(invalid_info).replace("DirectionFrameCounts = 2", "DirectionFrameCounts = -1").str();

        CheckSpriteAnimationInfoRejected(invalid_info);
    }

    SECTION("RejectsOversizedFrameCount")
    {
        FileSystem resources {MakeSpriteAnimationInfoResources()};
        File info_file {resources.ReadFile("SpriteInfo/TestPack.foinfo")};
        string invalid_info {info_file.GetStr()};
        invalid_info = strex(invalid_info).replace("DirectionFrameCounts = 2", "DirectionFrameCounts = 65536").str();

        CheckSpriteAnimationInfoRejected(invalid_info);
    }

    SECTION("RejectsNegativeSharedFrameIndex")
    {
        FileSystem resources {MakeSpriteAnimationInfoResources()};
        File info_file {resources.ReadFile("SpriteInfo/TestPack.foinfo")};
        string invalid_info {info_file.GetStr()};
        invalid_info = strex(invalid_info).replace("SharedFrameIndices = -1 0", "SharedFrameIndices = -1 -2").str();

        CheckSpriteAnimationInfoRejected(invalid_info);
    }

    SECTION("AcceptsMaximumFrameCountAndSharedFrameIndexes")
    {
        constexpr int32_t frame_count {65535};
        SpriteFrameInfo first_frame {.Offset = {-3, 4}, .Size = {2, 1}, .NextOffset = {5, -6}, .Duration = std::chrono::milliseconds {1}};
        SpriteDirInfo direction {};
        direction.Frames.resize(numeric_cast<size_t>(frame_count));
        direction.Frames.front() = first_frame;

        for (int32_t frame_index {1}; frame_index < frame_count; frame_index++) {
            SpriteFrameInfo& frame {direction.Frames[numeric_cast<size_t>(frame_index)]};
            frame = first_frame;
            frame.SharedFrameIndex = frame_index - 1;
        }

        SpriteInfoFileEntry entry {
            .SourcePath = "Art/Max.png",
            .ResourcePath = "Art/Max.png",
            .Info = {},
        };
        entry.Info.Directions.emplace_back(std::move(direction));

        vector<SpriteInfoFileEntry> entries {};
        entries.emplace_back(std::move(entry));
        string content {WriteSpriteInfoFile(entries)};
        vector<SpriteInfoFileEntry> parsed_entries {ReadSpriteInfoFile("SpriteInfo/Max.foinfo", content)};

        REQUIRE(parsed_entries.size() == 1);
        const SpriteInfo& parsed_info {parsed_entries.front().Info};
        CHECK(GetSpriteDirDuration(parsed_info.Directions.front()) == std::chrono::milliseconds {frame_count});
        REQUIRE(parsed_info.Directions.size() == 1);
        REQUIRE(parsed_info.Directions.front().Frames.size() == numeric_cast<size_t>(frame_count));
        CHECK(parsed_info.Directions.front().Frames.front().Offset == ipos32 {-3, 4});
        REQUIRE(parsed_info.Directions.front().Frames[40000].SharedFrameIndex.has_value());
        CHECK(*parsed_info.Directions.front().Frames[40000].SharedFrameIndex == 39999);
        REQUIRE(parsed_info.Directions.front().Frames.back().SharedFrameIndex.has_value());
        CHECK(*parsed_info.Directions.front().Frames.back().SharedFrameIndex == 65533);
    }

    SECTION("WriterRejectsEmptyFrameSequence")
    {
        SpriteInfoFileEntry entry {
            .SourcePath = "Art/Negative.png",
            .ResourcePath = "Art/Negative.png",
            .Info =
                {
                    .Directions =
                        {
                            SpriteDirInfo {
                                .Frames =
                                    {
                                        SpriteFrameInfo {.Offset = {-3, 4}, .Size = {2, 1}, .NextOffset = {5, -6}, .Duration = std::chrono::milliseconds {1}},
                                    },
                            },
                        },
                },
        };

        entry.Info.Directions.front().Frames.clear();
        CHECK_THROWS_AS(WriteSpriteInfoFile({entry}), VerificationException);
    }

    SECTION("WriterRejectsOversizedFrameCount")
    {
        SpriteInfoFileEntry entry {
            .SourcePath = "Art/Oversized.png",
            .ResourcePath = "Art/Oversized.png",
            .Info =
                {
                    .Directions =
                        {
                            SpriteDirInfo {
                                .Frames =
                                    {
                                        SpriteFrameInfo {.Offset = {-3, 4}, .Size = {2, 1}, .NextOffset = {5, -6}, .Duration = std::chrono::milliseconds {1}},
                                    },
                            },
                        },
                },
        };

        entry.Info.Directions.front().Frames.resize(65536, entry.Info.Directions.front().Frames.front());
        CHECK_THROWS_AS(WriteSpriteInfoFile({entry}), VerificationException);
    }

    SECTION("WriterRejectsNegativeSharedFrameIndex")
    {
        SpriteInfoFileEntry entry {
            .SourcePath = "Art/Shared.png",
            .ResourcePath = "Art/Shared.png",
            .Info =
                {
                    .Directions =
                        {
                            SpriteDirInfo {
                                .Frames =
                                    {
                                        SpriteFrameInfo {.Offset = {-3, 4}, .Size = {2, 1}, .NextOffset = {5, -6}, .Duration = std::chrono::milliseconds {1}},
                                        SpriteFrameInfo {.SharedFrameIndex = -2, .Offset = {-3, 4}, .Size = {2, 1}, .NextOffset = {5, -6}, .Duration = std::chrono::milliseconds {1}},
                                    },
                            },
                        },
                },
        };

        CHECK_THROWS_AS(WriteSpriteInfoFile({entry}), VerificationException);
    }
}

#if FO_ENABLE_3D

TEST_CASE("EngineMetadataModelAnimationInfo")
{
    SECTION("ParsesCompleteModelAndKeepsDurationAndBoundsDomainsIndependent")
    {
        EngineMetadata meta {[] { }};
        FileSystem resources {MakeModelAnimationInfoResources(VALID_MODEL_ANIMATION_INFO)};
        meta.RegisterAnimationInfo(resources);

        hstring model_name {meta.Hashes.to_hashed_string("Critters/Test.fo3d")};
        auto info {meta.GetAnimationInfo(model_name)};
        REQUIRE(static_cast<bool>(info));
        REQUIRE(info->Model.has_value());
        const ModelAnimationInfo& model_info {*info->Model};

        CHECK(model_info.ModelBounds.Min.x == -2.0f);
        CHECK(model_info.ModelBounds.Min.y == -1.0f);
        CHECK(model_info.ModelBounds.Min.z == 0.0f);
        CHECK(model_info.ModelBounds.Max.x == 2.0f);
        CHECK(model_info.ModelBounds.Max.y == 1.0f);
        CHECK(model_info.ModelBounds.Max.z == 4.0f);
        CHECK(model_info.ViewBounds.Min.x == -1.0f);
        CHECK(model_info.ViewBounds.Min.y == -0.5f);
        CHECK(model_info.ViewBounds.Min.z == 0.0f);
        CHECK(model_info.ViewBounds.Max.x == 1.0f);
        CHECK(model_info.ViewBounds.Max.y == 0.5f);
        CHECK(model_info.ViewBounds.Max.z == 3.0f);

        auto walk_key {std::make_pair(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(3))};
        auto run_key {std::make_pair(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(5))};
        auto idle_key {std::make_pair(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(1))};
        auto walk_duration {model_info.AnimationDurations.find(walk_key)};
        auto run_duration {model_info.AnimationDurations.find(run_key)};
        REQUIRE(walk_duration != model_info.AnimationDurations.end());
        REQUIRE(run_duration != model_info.AnimationDurations.end());
        CHECK(walk_duration->second.milliseconds() == 500);
        CHECK(run_duration->second.milliseconds() == 250);

        CHECK_FALSE(model_info.AnimationBounds.contains(walk_key));
        CHECK_FALSE(model_info.AnimationBounds.contains(run_key));
        CHECK_FALSE(model_info.AnimationDurations.contains(idle_key));

        auto walk_events {model_info.AnimationEvents.find(walk_key)};
        auto run_events {model_info.AnimationEvents.find(run_key)};
        REQUIRE(walk_events != model_info.AnimationEvents.end());
        REQUIRE(run_events != model_info.AnimationEvents.end());
        REQUIRE(walk_events->second.size() == 2);
        CHECK(walk_events->second[0].Name == meta.Hashes.to_hashed_string("FootstepL"));
        CHECK(walk_events->second[0].Bone == meta.Hashes.to_hashed_string("L_Toes"));
        CHECK(walk_events->second[0].Phase == 0.25f);
        CHECK(walk_events->second[1].Phase == 0.75f);
        REQUIRE(run_events->second.size() == 1);
        CHECK_FALSE(run_events->second[0].Bone);
        CHECK_FALSE(model_info.AnimationEvents.contains(idle_key));

        auto idle_bounds {model_info.AnimationBounds.find(idle_key)};
        REQUIRE(idle_bounds != model_info.AnimationBounds.end());
        CHECK(idle_bounds->second.Min.x == -1.5f);
        CHECK(idle_bounds->second.Min.y == -0.75f);
        CHECK(idle_bounds->second.Min.z == 0.25f);
        CHECK(idle_bounds->second.Max.x == 1.5f);
        CHECK(idle_bounds->second.Max.y == 0.75f);
        CHECK(idle_bounds->second.Max.z == 3.5f);
    }

    SECTION("AcceptsStaticModelAndReturnsNullForMissingModel")
    {
        EngineMetadata meta {[] { }};
        FileSystem resources {MakeModelAnimationInfoResources(VALID_MODEL_ANIMATION_INFO)};
        meta.RegisterAnimationInfo(resources);

        auto static_info {meta.GetAnimationInfo(meta.Hashes.to_hashed_string("Critters/Static.fo3d"))};
        REQUIRE(static_cast<bool>(static_info));
        REQUIRE(static_info->Model.has_value());
        const ModelAnimationInfo& static_model_info {*static_info->Model};
        CHECK(static_model_info.AnimationDurations.empty());
        CHECK(static_model_info.AnimationBounds.empty());
        CHECK(static_model_info.ModelBounds.Min.x == -4.0f);
        CHECK(static_model_info.ViewBounds.Max.z == 1.5f);

        CHECK_FALSE(static_cast<bool>(meta.GetAnimationInfo(meta.Hashes.to_hashed_string("Critters/Missing.fo3d"))));
    }

    SECTION("MissingResourceLeavesLookupEmpty")
    {
        EngineMetadata meta {[] { }};
        FileSystem resources {};
        CHECK_NOTHROW(meta.RegisterAnimationInfo(resources));
        CHECK_FALSE(static_cast<bool>(meta.GetAnimationInfo(meta.Hashes.to_hashed_string("Critters/Test.fo3d"))));
    }

    SECTION("RejectsPresentEmptyResource")
    {
        CheckModelAnimationInfoRejected({});
    }

    SECTION("RejectsUnsupportedBoundsVersion")
    {
        CheckModelAnimationInfoRejected(MakeModelAnimationInfoDocument({}, "1"));
    }

    SECTION("RejectsInvalidAggregateBounds")
    {
        CheckModelAnimationInfoRejected(MakeModelAnimationInfoDocument({}, "2", "-3"));
    }

    SECTION("RejectsMismatchedDurationArrays")
    {
        CheckModelAnimationInfoRejected(MakeModelAnimationInfoDocument(strex("{}{}", R"(StateAnimations = 1 1
ActionAnimations = 3
DurationsMs = 500 250
)",
            VALID_ANIMATION_BOUNDS)));
    }

    SECTION("RejectsNonPositiveAnimationDuration")
    {
        CheckModelAnimationInfoRejected(MakeModelAnimationInfoDocument(strex("{}{}", R"(StateAnimations = 1
ActionAnimations = 3
DurationsMs = 0
)",
            VALID_ANIMATION_BOUNDS)));
    }

    SECTION("RejectsDuplicateDurationPair")
    {
        CheckModelAnimationInfoRejected(MakeModelAnimationInfoDocument(strex("{}{}", R"(StateAnimations = 1 1
ActionAnimations = 3 3
DurationsMs = 500 250
)",
            VALID_ANIMATION_BOUNDS)));
    }

    SECTION("RejectsPartialAnimationBoundsArrays")
    {
        CheckModelAnimationInfoRejected(MakeModelAnimationInfoDocument(strex("{}{}", VALID_ANIMATION_DURATIONS, R"(BoundsStateAnimations = 1
BoundsActionAnimations = 1
BoundsMinX = -1
)")));
    }

    SECTION("RejectsDuplicateAnimationBoundsPair")
    {
        CheckModelAnimationInfoRejected(MakeModelAnimationInfoDocument(strex("{}{}", VALID_ANIMATION_DURATIONS, R"(BoundsStateAnimations = 1 1
BoundsActionAnimations = 1 1
BoundsMinX = -1 -1
BoundsMinY = -1 -1
BoundsMinZ = 0 0
BoundsMaxX = 1 1
BoundsMaxY = 1 1
BoundsMaxZ = 2 2
)")));
    }

    SECTION("AcceptsAnimationDurationsWithoutAnimationBounds")
    {
        EngineMetadata meta {[] { }};
        FileSystem resources {MakeModelAnimationInfoResources(MakeModelAnimationInfoDocument(VALID_ANIMATION_DURATIONS))};
        meta.RegisterAnimationInfo(resources);

        auto info {meta.GetAnimationInfo(meta.Hashes.to_hashed_string("Critters/Test.fo3d"))};
        REQUIRE(static_cast<bool>(info));
        REQUIRE(info->Model.has_value());
        const ModelAnimationInfo& model_info {*info->Model};
        REQUIRE(model_info.AnimationDurations.size() == 1);
        CHECK(model_info.AnimationDurations.at({static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(3)}).milliseconds() == 500);
        CHECK(model_info.AnimationBounds.empty());
    }

    SECTION("AcceptsAnimationBoundsWithoutAnimationDurations")
    {
        EngineMetadata meta {[] { }};
        FileSystem resources {MakeModelAnimationInfoResources(MakeModelAnimationInfoDocument(VALID_ANIMATION_BOUNDS))};
        meta.RegisterAnimationInfo(resources);

        auto info {meta.GetAnimationInfo(meta.Hashes.to_hashed_string("Critters/Test.fo3d"))};
        REQUIRE(static_cast<bool>(info));
        REQUIRE(info->Model.has_value());
        const ModelAnimationInfo& model_info {*info->Model};
        CHECK(model_info.AnimationDurations.empty());
        REQUIRE(model_info.AnimationBounds.size() == 1);

        const ModelBounds3D& bounds {model_info.AnimationBounds.at({static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(1)})};
        CHECK(bounds.Min.x == -1.0f);
        CHECK(bounds.Min.y == -1.0f);
        CHECK(bounds.Min.z == 0.0f);
        CHECK(bounds.Max.x == 1.0f);
        CHECK(bounds.Max.y == 1.0f);
        CHECK(bounds.Max.z == 2.0f);
    }

    SECTION("RejectsEntriesOutsideModelSection")
    {
        CheckModelAnimationInfoRejected(strex("Unexpected = value\n{}", MakeModelAnimationInfoDocument({})));
    }
}

#endif

TEST_CASE("GameValuesOfTheEngineBelongToTheNode")
{
    BakerTests::TestRig rig {};
    rig.AddBakedFile("Metadata.fometa-server", BakerTests::MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-client", BakerTests::MakeEmptyMetadataBlob());
    BakerServerEngine server {rig.BakedFiles};
    BakerClientEngine client {rig.BakedFiles};

    for (ptr<const EngineMetadata> meta : {ptr<const EngineMetadata> {&server}, ptr<const EngineMetadata> {&client}}) {
        auto game_registrar {meta->GetPropertyRegistrar("Game")};
        REQUIRE(game_registrar);

        // A new property of the engine without a scope would stop every node of every project at its start
        for (size_t i {1}; i < game_registrar->GetPropertiesCount(); i++) {
            auto prop {game_registrar->GetPropertyByIndexUnsafe(i)};
            CAPTURE(prop->GetName());
            CHECK(prop->HasScope() != prop->IsEntityProperty());
            CHECK(prop->GetScopeRole().empty());
            CHECK_FALSE(prop->IsUnavailable());
        }

        for (string_view name : {"SynchronizedTime", "LastEntityId", "HistoryRecordsId", "FrameTime", "FrameDeltaTime", "FramesPerSecond"}) {
            CAPTURE(name);
            REQUIRE(game_registrar->FindProperty(name));
            CHECK(game_registrar->FindProperty(name)->HasScope());
        }

        // What every entity type has carries no scope anywhere, not even at Game
        for (string_view type_name : {"Game", "Player", "Location", "Map", "Critter", "Item"}) {
            CAPTURE(type_name);
            auto registrar {meta->GetPropertyRegistrar(type_name)};
            REQUIRE(registrar);
            REQUIRE(registrar->FindProperty("CustomHolderId"));
            CHECK(registrar->FindProperty("CustomHolderId")->IsEntityProperty());
            CHECK_FALSE(registrar->FindProperty("CustomHolderId")->HasScope());
        }
    }
}

TEST_CASE("HolderEntryOfGameCarriesItsScope")
{
    BakerTests::TestRig rig {};
    rig.AddBakedFile("Metadata.fometa-server",
        BakerTests::MakeMetadataBlob({
            {"Entity", {{"ScopeRecord"}}},
            {"EntityHolder",
                {
                    {"Server", "Game", "ScopeRecord", "RoleRecords", "Persistent", "Scope", "=", "Keeper"},
                    {"Server", "Game", "ScopeRecord", "NodeRecords", "Scope", "=", "Node"},
                    {"Server", "Game", "ScopeRecord", "FlagRecords", "Scope", "=", "Persistent"},
                    {"Common", "Game", "ScopeRecord", "SharedRecords", "Scope", "=", "OwnerSync", "PublicSync"},
                    {"Server", "Game", "ScopeRecord", "PlainRecords", "Persistent"},
                    {"Server", "Critter", "ScopeRecord", "HeldRecords", "Persistent"},
                    {"Common", "Critter", "ScopeRecord", "OwnRecords", "OwnerSync"},
                    {"Stub", "Game", "", "ClientRecords"},
                    {"Stub", "Critter", "", "ClientHeldRecords"},
                }},
        }));
    rig.AddBakedFile("Metadata.fometa-client",
        BakerTests::MakeMetadataBlob({
            {"Entity", {{"ScopeRecord"}}},
            {"EntityHolder",
                {
                    {"Stub", "Game", "", "RoleRecords", "Persistent"},
                    {"Common", "Game", "ScopeRecord", "SharedRecords", "PublicSync"},
                    {"Client", "Game", "ScopeRecord", "ClientRecords", "NoSync"},
                }},
        }));
    BakerServerEngine server {rig.BakedFiles};
    BakerClientEngine client {rig.BakedFiles};

    auto check_entry {[](const EngineMetadata& meta, string_view holder, string_view entry, optional<string_view> role, bool persistent, EntityHolderEntrySync sync) {
        CAPTURE(holder, entry);
        const auto& entries {meta.GetEntityType(meta.Hashes.to_hashed_string(holder)).HolderEntries};
        REQUIRE(entries.contains(meta.Hashes.to_hashed_string(entry)));
        const auto& desc {entries.at(meta.Hashes.to_hashed_string(entry))};
        REQUIRE(desc.IdsProperty);
        CHECK(desc.IdsProperty == meta.GetPropertyRegistrar(holder)->FindProperty(strex("{}Ids", entry)));
        CHECK(desc.IdsProperty->HasScope() == role.has_value());
        CHECK(desc.IdsProperty->GetScopeRole() == role.value_or(string_view {}));
        CHECK(desc.Persistent == persistent);
        CHECK(desc.IdsProperty->IsPersistent() == persistent);
        CHECK(desc.Sync == sync);
        CHECK(meta.ResolveEnumValue(strex("{}Property", holder), strex("{}Ids", entry)) == desc.IdsProperty->GetRegIndex());
    }};

    // A role named like a flag changes no flag of its entry
    check_entry(server, "Game", "RoleRecords", "Keeper", true, EntityHolderEntrySync::NoSync);
    check_entry(server, "Game", "NodeRecords", "", false, EntityHolderEntrySync::NoSync);
    check_entry(server, "Game", "FlagRecords", "Persistent", false, EntityHolderEntrySync::NoSync);
    check_entry(server, "Game", "SharedRecords", "OwnerSync", false, EntityHolderEntrySync::PublicSync);
    check_entry(server, "Game", "PlainRecords", std::nullopt, true, EntityHolderEntrySync::NoSync);
    check_entry(server, "Critter", "HeldRecords", std::nullopt, true, EntityHolderEntrySync::NoSync);
    check_entry(server, "Critter", "OwnRecords", std::nullopt, false, EntityHolderEntrySync::OwnerSync);
    check_entry(client, "Game", "SharedRecords", std::nullopt, false, EntityHolderEntrySync::PublicSync);
    check_entry(client, "Game", "ClientRecords", std::nullopt, false, EntityHolderEntrySync::NoSync);

    // An entry of the client leaves only an empty list on the server, which every node has for itself
    auto server_game {server.GetPropertyRegistrar("Game")};
    REQUIRE(server_game->FindProperty("ClientRecordsIds"));
    CHECK(server_game->FindProperty("ClientRecordsIds")->HasScope());
    CHECK(server_game->FindProperty("ClientRecordsIds")->GetScopeRole().empty());
    CHECK(server.ResolveEnumValue("GameProperty", "ClientRecordsIds") == server_game->FindProperty("ClientRecordsIds")->GetRegIndex());
    CHECK_FALSE(server.GetEntityType(server.Hashes.to_hashed_string("Game")).HolderEntries.contains(server.Hashes.to_hashed_string("ClientRecords")));
    REQUIRE(server.GetPropertyRegistrar("Critter")->FindProperty("ClientHeldRecordsIds"));
    CHECK_FALSE(server.GetPropertyRegistrar("Critter")->FindProperty("ClientHeldRecordsIds")->HasScope());
    REQUIRE(client.GetPropertyRegistrar("Game")->FindProperty("RoleRecordsIds"));
    CHECK_FALSE(client.GetPropertyRegistrar("Game")->FindProperty("RoleRecordsIds")->HasScope());

    for (const vector<string_view>& broken_entry : {
             vector<string_view> {"Server", "Game", "ScopeRecord", "BrokenRecords", "Scope"},
             vector<string_view> {"Server", "Game", "ScopeRecord", "BrokenRecords", "Persistent", "Scope", "="},
             vector<string_view> {"Server", "Game", "ScopeRecord", "BrokenRecords", "Scope", "Node", "Persistent"},
         }) {
        BakerTests::TestRig broken_rig {};
        broken_rig.AddBakedFile("Metadata.fometa-server", BakerTests::MakeMetadataBlob({{"Entity", {{"ScopeRecord"}}}, {"EntityHolder", {broken_entry}}}));
        CHECK_THROWS_WITH(BakerServerEngine {broken_rig.BakedFiles}, Catch::Matchers::ContainsSubstring("EntityHolder metadata record has a scope without a value"));
    }
}

TEST_CASE("PropertyRemovePermanentlyRetiresTheName")
{
    EngineMetadata meta {[] { }};
    meta.RegisterSide(EngineSideKind::ServerSide);
    auto registrar {meta.RegisterEntityType("Critter", true, false, true, true, true)};
    registrar->RegisterProperty({"Server", "int32", "Current", "Mutable", "Persistent"});
    meta.RegisterPropertyMigrationRule("Critter", "Remove", "Retired");

    CHECK_THROWS(meta.RegisterPropertyMigrationRule("Critter", "Remove", "Retired", "Current"));
    CHECK_THROWS(meta.RegisterPropertyMigrationRule("Critter", "Rename", "Retired", "Current"));
    CHECK_THROWS(meta.RegisterPropertyMigrationRule("Critter", "Rename", "OtherRetired", ""));
    CHECK_THROWS(meta.RegisterPropertyMigrationRule("Critter", "Rename", "OtherRetired", "__remove__"));

    SECTION("AbsentSourceNeedsNoDestination")
    {
        CHECK_NOTHROW(meta.FinalizeRegistration());
        auto rule {meta.CheckMigrationRule(meta.Hashes.to_hashed_string("Property"), meta.Hashes.to_hashed_string("Critter"), meta.Hashes.to_hashed_string("Retired"))};

        REQUIRE(rule.has_value());
        CHECK_FALSE(*rule);
    }

    SECTION("ReintroducedPropertyRejectsMetadata")
    {
        registrar->RegisterProperty({"Server", "bool", "Retired", "Mutable", "Persistent"});

        CHECK_THROWS_AS(meta.FinalizeRegistration(), VerificationException);
    }

    SECTION("RefTypeFieldsAreAlsoRetired")
    {
        meta.RegisterRefType("StoredRecord");
        meta.RegisterRefTypeLayout("StoredRecord", {{"Current", "int32"}});
        meta.RegisterPropertyMigrationRule("StoredRecordRefType", "Remove", "Retired");

        CHECK_NOTHROW(meta.FinalizeRegistration());
    }

    SECTION("ReintroducedRefTypeFieldRejectsMetadata")
    {
        meta.RegisterRefType("StoredRecord");
        meta.RegisterRefTypeLayout("StoredRecord", {{"Retired", "bool"}});
        meta.RegisterPropertyMigrationRule("StoredRecordRefType", "Remove", "Retired");

        CHECK_THROWS_AS(meta.FinalizeRegistration(), VerificationException);
    }

    SECTION("UnknownOwnerRejectsMetadata")
    {
        meta.RegisterPropertyMigrationRule("Missing", "Remove", "Retired");

        CHECK_THROWS_AS(meta.FinalizeRegistration(), VerificationException);
    }
}

TEST_CASE("ProtoMigrationActionsUseDocumentContext")
{
    EngineMetadata meta {[] { }};
    meta.RegisterSide(EngineSideKind::ServerSide);
    meta.RegisterEntityType("Item", true, false, true, true, true);
    meta.RegisterEntityType("Player", true, false, false, false, true);
    hstring type {meta.Hashes.to_hashed_string("Item")};
    hstring legacy {meta.Hashes.to_hashed_string("Legacy")};
    hstring replacement {meta.Hashes.to_hashed_string("Replacement")};
    AnyData::Document original {};
    original.Emplace("_Proto", string {"Legacy"});
    original.Emplace("Kind", string {"medical"});

    CHECK_THROWS(meta.RegisterProtoMigrationRule("Player", "Transform", "Legacy", "Migrate"));
    CHECK_THROWS(meta.RegisterProtoMigrationRule("Missing", "Transform", "Legacy", "Migrate"));
    CHECK_THROWS(meta.RegisterProtoMigrationRule("Item", "Unknown", "Legacy", "Migrate"));
    CHECK_THROWS(meta.RegisterProtoMigrationRule("Item", "Remove", "Legacy", "Replacement"));
    CHECK_THROWS(meta.RegisterProtoMigrationRule("Item", "Rename", "Legacy", "__remove__"));
    meta.RegisterProtoMigrationRule("Item", "Rename", "BeforeLegacy", "Legacy");
    meta.RegisterProtoMigrationRule("Item", "Transform", "Legacy", "Migrate");

    CHECK_THROWS(meta.ResolveDocumentProto(type, legacy, original));
    CHECK_THROWS_WITH(meta.VerifyDocumentMigrators(), Catch::Matchers::ContainsSubstring("Proto migrator function is missing"));
    CHECK_THROWS(meta.RegisterProtoMigrationRule("Item", "Rename", "Legacy", "Replacement"));
    CHECK_THROWS(meta.RegisterProtoMigrationRule("Item", "Transform", "BeforeLegacy", "Migrate"));
    meta.BindProtoMigrator(type, legacy, [&](hstring value, const AnyData::Document& document) -> optional<hstring> {
        CHECK(value == legacy);
        CHECK(document["_Proto"].AsString() == "Legacy");
        CHECK(document["Kind"].AsString() == "medical");

        return replacement;
    });

    CHECK_NOTHROW(meta.VerifyDocumentMigrators());
    CHECK(meta.ResolveDocumentProto(type, meta.Hashes.to_hashed_string("BeforeLegacy"), original) == replacement);
    CHECK(original["_Proto"].AsString() == "Legacy");
    CHECK_THROWS(meta.BindProtoMigrator(type, legacy, [](hstring, const AnyData::Document&) -> optional<hstring> { return std::nullopt; }));
    meta.RegisterProtoMigrationRule("Item", "Remove", "Replacement");

    CHECK_FALSE(meta.ResolveDocumentProto(type, legacy, original));
    CHECK_FALSE(meta.GetProtoMigrators().empty());

    SECTION("UnchangedFunctionStops")
    {
        hstring unchanged {meta.Hashes.to_hashed_string("Unchanged")};
        meta.RegisterProtoMigrationRule("Item", "Transform", "Unchanged", "Keep");
        meta.BindProtoMigrator(type, unchanged, [](hstring, const AnyData::Document&) -> optional<hstring> { return std::nullopt; });

        CHECK(meta.ResolveDocumentProto(type, unchanged, original) == unchanged);
    }

    SECTION("ConditionalCyclesReject")
    {
        hstring cycle {meta.Hashes.to_hashed_string("Cycle")};
        meta.RegisterProtoMigrationRule("Item", "Transform", "Cycle", "CycleFunc");
        meta.RegisterProtoMigrationRule("Item", "Rename", "CycleAlias", "Cycle");
        meta.BindProtoMigrator(type, cycle, [&](hstring, const AnyData::Document&) -> optional<hstring> { return meta.Hashes.to_hashed_string("CycleAlias"); });

        CHECK_THROWS(meta.ResolveDocumentProto(type, cycle, original));
    }
}

TEST_CASE("Native array proxies retain container-owned values after mutation")
{
    vector<string> values {"original"};
    NativeDataProvider::ArrayDataProxy proxy {values};
    string temporary {"copied"};
    proxy.Add(&temporary);
    temporary = "changed";

    REQUIRE(proxy.Size() == 2);
    CHECK(*proxy.Get(1).reinterpret_as<string>() == "copied");
    CHECK(proxy.Get(1) == make_ptr(&values[1]).void_cast());

    values.reserve(values.capacity() + 100);
    values.emplace_back("native");

    REQUIRE(proxy.Size() == 3);
    CHECK(proxy.Get(0) == make_ptr(&values[0]).void_cast());
    CHECK(*proxy.Get(2).reinterpret_as<string>() == "native");

    proxy.Clear();

    CHECK(values.empty());
    CHECK(proxy.Size() == 0);

    proxy.Add(&temporary);

    REQUIRE(proxy.Size() == 1);
    CHECK(*proxy.Get(0).reinterpret_as<string>() == "changed");
}

TEST_CASE("Native dictionary proxies expose stored keys and current iteration order")
{
    map<string, string> values {{"z", "original"}};
    NativeDataProvider::DictDataProxy proxy {values};
    string key {"a"};
    string value {"copied"};
    proxy.Add(&key, &value);
    key = "temporary";
    value = "changed";

    REQUIRE(proxy.Size() == 2);
    auto [first_key, first_value] {proxy.Get(0)};
    CHECK(first_key == make_ptr(&values.begin()->first).void_cast());
    CHECK(first_value == make_ptr(&values.begin()->second).void_cast());
    CHECK(*first_key.reinterpret_as<string>() == "a");
    CHECK(*first_value.reinterpret_as<string>() == "copied");

    key = "a";
    proxy.Add(&key, &value);

    CHECK(proxy.Size() == 2);
    CHECK(values.at("a") == "copied");

    values.erase("a");
    values.emplace("b", "native");

    REQUIRE(proxy.Size() == 2);
    CHECK(*proxy.Get(0).first.reinterpret_as<string>() == "b");
    CHECK(*proxy.Get(0).second.reinterpret_as<string>() == "native");

    proxy.Clear();

    CHECK(values.empty());
    CHECK(proxy.Size() == 0);

    proxy.Add(&key, &value);

    CHECK(*proxy.Get(0).first.reinterpret_as<string>() == "a");
    CHECK(*proxy.Get(0).second.reinterpret_as<string>() == "changed");
}

TEST_CASE("Const native collection proxies reject writes without changing their views")
{
    const vector<int32_t> array {7}; // FO_REDUNDANT_CONST_SUPPRESS: const container selects the read-only proxy constructor
    const map<int32_t, int32_t> dict {{7, 9}}; // FO_REDUNDANT_CONST_SUPPRESS: const container selects the read-only proxy constructor
    NativeDataProvider::ArrayDataProxy array_proxy {array};
    NativeDataProvider::DictDataProxy dict_proxy {dict};
    int32_t replacement {42};

    CHECK_THROWS_AS(array_proxy.Clear(), InvalidCallException);
    CHECK_THROWS_AS(array_proxy.Add(&replacement), InvalidCallException);
    CHECK_THROWS_AS(dict_proxy.Clear(), InvalidCallException);
    CHECK_THROWS_AS(dict_proxy.Add(&replacement, &replacement), InvalidCallException);
    CHECK(array_proxy.Size() == 1);
    CHECK(*array_proxy.Get(0).reinterpret_as<int32_t>() == 7);
    CHECK(dict_proxy.Size() == 1);
    CHECK(*dict_proxy.Get(0).second.reinterpret_as<int32_t>() == 9);
}

FO_END_NAMESPACE
