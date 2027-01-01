// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "CritterPreviewSprite.h"
#include "EffekseerCompiler.h"
#include "EffekseerExtension.h"
#include "ItemHexView.h"
#include "MapView.h"
#include "ParticleSprites.h"
#include "SpriteGeometry.h"
#include "Test_ClientEngineHelpers.h"

FO_BEGIN_NAMESPACE

using namespace ClientEngineTests;

void Client_Game_SetUserConfig(ptr<ClientEngine> client, readonly_vector<string> keyValues);
void Client_Game_SetUserConfig(ptr<ClientEngine> client, readonly_map<string, string> keyValues);

void Client_Map_DrawMapSprite(ptr<MapView> self, ptr<MapSpriteHolder> mapSpr);
uint32_t Client_Game_LoadMapSprite(ptr<ClientEngine> client, hstring nameHash);
uint32_t Client_Game_LoadMapSprite(ptr<ClientEngine> client, hstring nameHash, mdir dir);
bool Client_Critter_GetBoneMapAnchor(ptr<CritterView> self, hstring boneName, float32_t moveX, float32_t moveY, float32_t moveZ, ipos32& boneOffset, float32_t& depthOffset);
bool Client_Critter_GetBoneSpriteMapAnchor(ptr<CritterView> self, hstring boneName, float32_t moveX, float32_t moveY, float32_t moveZ, ipos32& boneOffset, float32_t& depthOffset);

static auto ReadRecordedLayerQuad(const RecordedQuadDraw& draw) -> vector<Vertex2D>
{
    REQUIRE(draw.IndicesToDraw.has_value());
    REQUIRE(*draw.IndicesToDraw == 6);
    REQUIRE(draw.StartIndex + 6 <= draw.Indices.size());

    size_t vertex_start {numeric_cast<size_t>(draw.Indices[draw.StartIndex])};

    REQUIRE(vertex_start + 4 <= draw.Vertices.size());
    REQUIRE(draw.Indices[draw.StartIndex + 0] == numeric_cast<vindex_t>(vertex_start + 0));
    REQUIRE(draw.Indices[draw.StartIndex + 1] == numeric_cast<vindex_t>(vertex_start + 1));
    REQUIRE(draw.Indices[draw.StartIndex + 2] == numeric_cast<vindex_t>(vertex_start + 3));
    REQUIRE(draw.Indices[draw.StartIndex + 3] == numeric_cast<vindex_t>(vertex_start + 1));
    REQUIRE(draw.Indices[draw.StartIndex + 4] == numeric_cast<vindex_t>(vertex_start + 2));
    REQUIRE(draw.Indices[draw.StartIndex + 5] == numeric_cast<vindex_t>(vertex_start + 3));

    vector<Vertex2D> vertices {};
    vertices.reserve(4);

    for (size_t i {0}; i < 4; i++) {
        vertices.emplace_back(draw.Vertices[vertex_start + i]);
    }

    return vertices;
}

TEST_CASE("SpriteResourceEffectBindsBetweenOverrideAndRoleEffects")
{
    auto settings {MakeClientTestSettings()};
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back("Plain.png", BakerTests::MakeMinimalBakedSprite(8, 8));
    resources.emplace_back("Water.png", BakerTests::MakeMinimalBakedSprite(8, 8, SpriteMeshKind::Quad, {}, "Effects/Test_Water.fofx"));
    string effect_text {"[Effect]\nPasses = 1\n"};
    string effect_info {"[EffectInfo]\n"};
    resources.emplace_back("Effects/Test_Water.fofx", vector<uint8_t>(effect_text.begin(), effect_text.end()));
    resources.emplace_back("Effects/Test_Water.fofx-1-info", vector<uint8_t>(effect_info.begin(), effect_info.end()));
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    auto plain {client->ResMngr.LoadSprite(client->Hashes.to_hashed_string("Plain.png"), AtlasType::MapSprites)};
    auto water {client->ResMngr.LoadSprite(client->Hashes.to_hashed_string("Water.png"), AtlasType::MapSprites)};
    REQUIRE(plain);
    REQUIRE(water);
    CHECK_FALSE(plain->GetDrawEffect());
    REQUIRE(water->GetDrawEffect());
    CHECK(water->GetDrawEffect() == client->EffectMngr.LoadEffect(EffectUsage::QuadSprite, "Effects/Test_Water.fofx"));

    RecordingQuadEffect pass_effect {};
    RecordingQuadEffect role_effect {};
    RecordingQuadEffect resource_effect {};
    RecordingQuadEffect override_effect {};
    nptr<RenderEffect> role_slot {&role_effect};
    nptr<RenderEffect> override_slot {};
    ipos32 field_offset {100, 100};

    // The recording effect stands in for the loaded one so its draws can be observed
    water->SetDrawEffect(make_nptr(&resource_effect));

    auto draw {[&](nptr<const Sprite> visual, nptr<RenderEffect*> role) {
        pass_effect.Draws.clear();
        role_effect.Draws.clear();
        resource_effect.Draws.clear();
        override_effect.Draws.clear();

        MapSpriteList list {};
        auto sprite {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, ipos32 {12, -17}, &field_offset, visual, nullptr, nullptr, nullptr, nullptr, role, nullptr, 0)};
        sprite->SetDrawEffectOverride(override_slot.get_pp());
        client->SprMngr.DrawSprites(list, irect32 {0, 0, 320, 200}, 0, false, DrawOrderType::Item, DrawOrderType::Item, ucolor {255, 255, 255}, &pass_effect);
    }};

    draw(plain.get(), nullptr);
    CHECK(pass_effect.Draws.size() == 1);

    draw(plain.get(), role_slot.get_pp());
    CHECK(role_effect.Draws.size() == 1);
    CHECK(pass_effect.Draws.empty());

    draw(water.get(), role_slot.get_pp());
    CHECK(resource_effect.Draws.size() == 1);
    CHECK(role_effect.Draws.empty());

    override_slot = make_nptr(&override_effect);
    draw(water.get(), role_slot.get_pp());
    CHECK(override_effect.Draws.size() == 1);
    CHECK(resource_effect.Draws.empty());

    water->SetDrawEffect(nullptr);
}

TEST_CASE("MapSpriteDepthOffsetReachesBothRenderPaths")
{
    class RecordingSceneSprite final : public Sprite
    {
    public:
        explicit RecordingSceneSprite(ptr<SpriteManager> manager) :
            Sprite(manager, isize32 {8, 8}, ipos32 {})
        {
        }

        auto IsDirectDraw() const -> bool override { return true; }

        auto FillData(ptr<RenderDrawBuffer> buffer, const frect32& position, const tuple<ucolor, ucolor>& colors) const -> size_t override
        {
            ignore_unused(buffer, position, colors);
            return 0;
        }

        void DrawInScene(fpos32 position, float32_t depth, ucolor tint) const override
        {
            Calls.emplace_back(position, depth);
            Tints.emplace_back(tint);
        }

        mutable vector<pair<fpos32, float32_t>> Calls {};
        mutable vector<ucolor> Tints {};
    };

    auto settings {MakeClientTestSettings()};
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back("DepthSprite.png", BakerTests::MakeMinimalBakedSprite(8, 8));
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    RecordingQuadEffect effect {};
    ipos32 field_offset {100, 100};

    SECTION("DirectSceneReceivesTheDepthWithoutMovingItsAnchor")
    {
        RecordingSceneSprite visual {&client->SprMngr};
        MapSpriteList list {};
        auto sprite {list.AddSprite(DrawOrderType::Particles, mpos {3, 3}, ipos32 {12, -17}, &field_offset, &visual, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};

        for (float32_t delta : {0.0f, 12.5f, -9.25f}) {
            sprite->SetDepthOffset(delta);
            client->SprMngr.DrawSprites(list, irect32 {0, 0, 320, 200}, 0, false, DrawOrderType::Particles, DrawOrderType::Particles, ucolor {255, 255, 255}, &effect);
            REQUIRE(visual.Calls.size() > 0);
            const auto& baseline {visual.Calls.front()};
            const auto& actual {visual.Calls.back()};
            CHECK(actual.first == baseline.first);
            CHECK(is_float_equal(actual.second, baseline.second + delta));
        }

        REQUIRE(visual.Calls.size() == 3);
    }

    SECTION("DirectSceneTakesTheMapLightOnlyOnRequest")
    {
        RecordingSceneSprite visual {&client->SprMngr};
        MapSpriteList list {};
        auto sprite {list.AddSprite(DrawOrderType::Particles, mpos {3, 3}, ipos32 {12, -17}, &field_offset, &visual, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        ucolor light {10, 20, 200};
        ucolor night {40, 40, 60};
        auto draw {[&] {
            visual.Tints.clear();
            client->SprMngr.DrawSprites(list, irect32 {0, 0, 320, 200}, 0, false, DrawOrderType::Particles, DrawOrderType::Particles, night, &effect);
            REQUIRE(visual.Tints.size() == 1);
            return visual.Tints.front();
        }};

        sprite->SetLight(&light, nullptr, nullptr);
        CHECK(draw() == ucolor {255, 255, 255});

        // Twice the night color plus the light, as the sprite shaders show an ordinary picture on the same hex
        sprite->SetLitParticle(true);
        CHECK(draw() == ucolor {100, 120, 255});

        sprite->SetLight(nullptr, nullptr, nullptr);
        CHECK(draw() == ucolor {80, 80, 120});
    }

    SECTION("StandingSpriteVerticesReceiveTheSameDepthAdjustment")
    {
        auto visual {client->ResMngr.LoadSprite(client->Hashes.to_hashed_string("DepthSprite.png"), AtlasType::MapSprites)};
        REQUIRE(visual);
        MapSpriteList list {};
        auto sprite {list.AddSprite(DrawOrderType::Particles, mpos {3, 3}, ipos32 {12, -17}, &field_offset, visual.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        vector<Vertex2D> baseline {};

        for (float32_t delta : {0.0f, 12.5f, -9.25f}) {
            sprite->SetDepthOffset(delta);
            effect.Draws.clear();
            client->SprMngr.DrawSprites(list, irect32 {0, 0, 320, 200}, 0, false, DrawOrderType::Particles, DrawOrderType::Particles, ucolor {255, 255, 255}, &effect);
            REQUIRE(effect.Draws.size() == 1);
            const auto& vertices {effect.Draws.front().Vertices};
            REQUIRE(vertices.size() == 4);

            if (baseline.empty()) {
                baseline = vertices;
            }

            for (size_t index {0}; index < vertices.size(); index++) {
                CHECK(is_float_equal(vertices[index].PosX, baseline[index].PosX));
                CHECK(is_float_equal(vertices[index].PosY, baseline[index].PosY));
                CHECK(is_float_equal(vertices[index].PosZ, baseline[index].PosZ + delta));
            }
        }
    }

    SECTION("PointAnchorRejectsInvalidHiddenAndDirectSceneSprites")
    {
        auto visual {client->ResMngr.LoadSprite(client->Hashes.to_hashed_string("DepthSprite.png"), AtlasType::MapSprites)};
        REQUIRE(visual);
        MapSpriteList list {};
        auto sprite {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, ipos32 {12, -17}, &field_offset, visual.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        CHECK(client->SprMngr.GetMapSpritePointAnchor(sprite, ipos32 {}).has_value());

        sprite->SetHidden(true);
        CHECK_FALSE(client->SprMngr.GetMapSpritePointAnchor(sprite, ipos32 {}).has_value());
        sprite->SetHidden(false);
        sprite->Invalidate();
        CHECK_FALSE(client->SprMngr.GetMapSpritePointAnchor(sprite, ipos32 {}).has_value());

        auto unavailable {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, ipos32 {12, -17}, &field_offset, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        CHECK_FALSE(client->SprMngr.GetMapSpritePointAnchor(unavailable, ipos32 {}).has_value());

        RecordingSceneSprite direct {&client->SprMngr};
        auto scene {list.AddSprite(DrawOrderType::Particles, mpos {3, 3}, ipos32 {12, -17}, &field_offset, &direct, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        CHECK_FALSE(client->SprMngr.GetMapSpritePointAnchor(scene, ipos32 {}).has_value());
    }

    SECTION("PointAnchorRejectsNonFiniteDepthAndUnrepresentableSums")
    {
        auto visual {client->ResMngr.LoadSprite(client->Hashes.to_hashed_string("DepthSprite.png"), AtlasType::MapSprites)};
        REQUIRE(visual);
        MapSpriteList list {};
        auto sprite {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, ipos32 {12, -17}, &field_offset, visual.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        optional<pair<ipos32, float32_t>> anchor {};

        for (float32_t invalid : {std::numeric_limits<float32_t>::quiet_NaN(), std::numeric_limits<float32_t>::infinity(), -std::numeric_limits<float32_t>::infinity()}) {
            sprite->SetDepthOffset(invalid);
            CHECK_NOTHROW(anchor = client->SprMngr.GetMapSpritePointAnchor(sprite, ipos32 {}));
            CHECK_FALSE(anchor.has_value());
        }

        sprite->SetDepthOffset(0.0f);
        CHECK(client->SprMngr.GetMapSpritePointAnchor(sprite, ipos32 {}).has_value());

        ipos32 safe_base {std::numeric_limits<int32_t>::max() - 1024, std::numeric_limits<int32_t>::min() + 1024};
        auto large {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, safe_base, &field_offset, visual.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        ipos32 safe_local {123, -456};
        CHECK_NOTHROW(anchor = client->SprMngr.GetMapSpritePointAnchor(large, safe_local));
        REQUIRE(anchor.has_value());
        CHECK(anchor->first == ipos32 {safe_base.x + safe_local.x - GameSettings::MAP_HEX_WIDTH / 2, safe_base.y + safe_local.y - GameSettings::MAP_HEX_HEIGHT / 2});

        // The identity path must preserve integers above float32's exact range
        ipos32 exact_local {16777217, -16777219};
        auto exact {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, ipos32 {}, &field_offset, visual.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        CHECK_NOTHROW(anchor = client->SprMngr.GetMapSpritePointAnchor(exact, exact_local));
        REQUIRE(anchor.has_value());
        CHECK(anchor->first == ipos32 {exact_local.x - GameSettings::MAP_HEX_WIDTH / 2, exact_local.y - GameSettings::MAP_HEX_HEIGHT / 2});

        auto overflow {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, ipos32 {std::numeric_limits<int32_t>::max() - 4, 0}, &field_offset, visual.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        CHECK_NOTHROW(anchor = client->SprMngr.GetMapSpritePointAnchor(overflow, ipos32 {100, 0}));
        CHECK_FALSE(anchor.has_value());

        auto center_overflow {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, ipos32 {std::numeric_limits<int32_t>::max() - 2, 0}, &field_offset, visual.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        CHECK_NOTHROW(anchor = client->SprMngr.GetMapSpritePointAnchor(center_overflow, ipos32 {4, 0}));
        CHECK_FALSE(anchor.has_value());

        auto underflow {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, ipos32 {std::numeric_limits<int32_t>::min() + 4, 0}, &field_offset, visual.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        CHECK_NOTHROW(anchor = client->SprMngr.GetMapSpritePointAnchor(underflow, ipos32 {-100, 0}));
        CHECK_FALSE(anchor.has_value());

        auto rotated {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, ipos32 {}, &field_offset, visual.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        rotated->SetAngle(45);
        CHECK_NOTHROW(anchor = client->SprMngr.GetMapSpritePointAnchor(rotated, ipos32 {std::numeric_limits<int32_t>::max(), std::numeric_limits<int32_t>::max()}));
        CHECK_FALSE(anchor.has_value());
    }
}

TEST_CASE("MapSpriteClipDrawsOnlyItsColumns")
{
    class RecordingSceneSprite final : public Sprite
    {
    public:
        explicit RecordingSceneSprite(ptr<SpriteManager> manager) :
            Sprite(manager, isize32 {8, 8}, ipos32 {})
        {
        }

        auto IsDirectDraw() const -> bool override { return true; }

        auto FillData(ptr<RenderDrawBuffer> buffer, const frect32& position, const tuple<ucolor, ucolor>& colors) const -> size_t override
        {
            ignore_unused(buffer, position, colors);
            return 0;
        }

        void DrawInScene(fpos32 position, float32_t depth, ucolor tint) const override
        {
            ignore_unused(depth, tint);
            Calls.emplace_back(position);
        }

        mutable vector<fpos32> Calls {};
    };

    auto settings {MakeClientTestSettings()};
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back("ClipWide.png", BakerTests::MakeMinimalBakedSprite(64, 32));
    resources.emplace_back("ClipOdd.png", BakerTests::MakeMinimalBakedSprite(63, 32));
    resources.emplace_back("ClipFrameA.png", BakerTests::MakeMinimalBakedSprite(32, 16));
    resources.emplace_back("ClipFrameB.png", BakerTests::MakeMinimalBakedSprite(48, 16));
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    RecordingQuadEffect effect {};
    constexpr irect32 draw_area {0, 0, 320, 200};
    constexpr ipos32 hex_offset {12, -17};
    ipos32 field_offset {100, 100};
    constexpr int32_t hex_center_x {112};
    constexpr float32_t margin {1.0e-4f};

    auto draw {[&](MapSpriteList& list) {
        effect.Draws.clear();
        client->SprMngr.DrawSprites(list, draw_area, 0, false, DrawOrderType::Item, DrawOrderType::Item, ucolor {10, 10, 10}, &effect);
    }};
    auto load_atlas {[&](string_view name) {
        auto sprite {client->ResMngr.LoadSpriteAsQuad(client->Hashes.to_hashed_string(name), AtlasType::MapSprites)};
        REQUIRE(sprite);
        return sprite;
    }};

    SECTION("TheRangeAroundTheHexCenterBecomesOneQuadWithTheSameDepth")
    {
        auto sprite {load_atlas("ClipWide.png")};
        frect32 atlas {sprite->GetAtlasRect()};
        MapSpriteList plain_list {};
        plain_list.AddSprite(DrawOrderType::Item, mpos {3, 3}, hex_offset, &field_offset, sprite.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0);
        draw(plain_list);
        REQUIRE(effect.Draws.size() == 1);
        auto baseline {ReadRecordedLayerQuad(effect.Draws.front())};
        CHECK(baseline[1].PosX == Catch::Approx(80.0f).margin(margin));
        CHECK(baseline[2].PosX == Catch::Approx(144.0f).margin(margin));

        MapSpriteList list {};
        auto mspr {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, hex_offset, &field_offset, sprite.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        mspr->SetClipX(-8, 8);
        draw(list);
        REQUIRE(effect.Draws.size() == 1);
        auto quad {ReadRecordedLayerQuad(effect.Draws.front())};

        CHECK(quad[1].PosX == Catch::Approx(numeric_cast<float32_t>(hex_center_x - 8)).margin(margin));
        CHECK(quad[0].PosX == Catch::Approx(numeric_cast<float32_t>(hex_center_x - 8)).margin(margin));
        CHECK(quad[2].PosX == Catch::Approx(numeric_cast<float32_t>(hex_center_x + 8)).margin(margin));
        CHECK(quad[3].PosX == Catch::Approx(numeric_cast<float32_t>(hex_center_x + 8)).margin(margin));
        CHECK(quad[1].TexU == Catch::Approx(atlas.x + atlas.width * 0.375f).margin(margin));
        CHECK(quad[2].TexU == Catch::Approx(atlas.x + atlas.width * 0.625f).margin(margin));

        for (size_t index {0}; index < quad.size(); index++) {
            CHECK(quad[index].PosY == Catch::Approx(baseline[index].PosY).margin(margin));
            CHECK(quad[index].TexV == Catch::Approx(baseline[index].TexV).margin(margin));
            CHECK(quad[index].PosZ == Catch::Approx(baseline[index].PosZ).margin(margin));
        }
    }

    SECTION("ColorsBelongToTheEdgesOfTheDrawnColumns")
    {
        auto sprite {load_atlas("ClipWide.png")};
        ucolor light {};
        ucolor light_right {100, 100, 100};
        ucolor light_left {};
        MapSpriteList list {};
        auto mspr {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, hex_offset, &field_offset, sprite.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        mspr->SetLight(&light, &light_right, &light_left);
        mspr->SetClipX(-8, 8);
        draw(list);
        REQUIRE(effect.Draws.size() == 1);
        auto quad {ReadRecordedLayerQuad(effect.Draws.front())};

        CHECK(quad[0].Color == ucolor {10, 10, 10});
        CHECK(quad[1].Color == ucolor {10, 10, 10});
        CHECK(quad[2].Color == ucolor {60, 60, 60});
        CHECK(quad[3].Color == ucolor {60, 60, 60});
    }

    SECTION("AdjacentItemStripsKeepTheirCommonVertexColorWhenLightChanges")
    {
        auto sprite {load_atlas("ClipWide.png")};
        ucolor first {90, 15, 20};
        ucolor second {21, 60, 10};
        MapSpriteList list {};
        auto left {list.AddSprite(DrawOrderType::Item, mpos {4, 3}, hex_offset, &field_offset, sprite.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        auto right {list.AddSprite(DrawOrderType::Item, mpos {4, 4}, hex_offset, &field_offset, sprite.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        left->SetClipX(std::numeric_limits<int32_t>::min(), 0);
        right->SetClipX(0, std::numeric_limits<int32_t>::max());
        left->SetLight(&first, &second, nullptr);
        right->SetLight(&second, nullptr, &first);

        auto check_edge {[&](ucolor expected) {
            draw(list);
            REQUIRE(effect.Draws.size() == 1);
            const auto& vertices {effect.Draws.front().Vertices};
            REQUIRE(vertices.size() == 8);
            CHECK(vertices[2].PosX == vertices[5].PosX);
            CHECK(vertices[2].Color == expected);
            CHECK(vertices[5].Color == expected);
            CHECK(vertices[3].Color == vertices[4].Color);
            CHECK(vertices[0].Color != vertices[6].Color);
        }};

        check_edge(ucolor {65, 47, 25});
        second = ucolor {10, 5, 120};
        check_edge(ucolor {60, 20, 80});
    }

    SECTION("WidePicturesOfOneRowShareTheLightOfTheirCommonEdge")
    {
        auto sprite {load_atlas("ClipWide.png")};
        constexpr int32_t column {GameSettings::MAP_HEX_WIDTH};
        array<ucolor, 6> lights {ucolor {}, ucolor {}, ucolor {}, ucolor {64, 32, 0}, ucolor {128, 64, 0}, ucolor {}};
        auto row_from {[&lights](size_t first) {
            vector<ptr<const ucolor>> row {};

            for (size_t i {first}; i < first + 4; i++) {
                row.emplace_back(&lights[i]);
            }

            return row;
        }};

        // The pictures are two columns wide and shifted by half a column from the hex centers
        ipos32 left_field {100 + column / 2, 100};
        ipos32 right_field {left_field.x + column * 2, 100};
        ipos32 shift {column / 2, 0};
        MapSpriteList list {};
        auto left {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, hex_offset, &left_field, sprite.get(), nullptr, &shift, nullptr, nullptr, nullptr, nullptr, 0)};
        auto right {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, hex_offset, &right_field, sprite.get(), nullptr, &shift, nullptr, nullptr, nullptr, nullptr, 0)};
        left->SetLight(&lights[0], nullptr, nullptr);
        right->SetLight(&lights[0], nullptr, nullptr);
        left->SetLightRow(row_from(0), -1);
        right->SetLightRow(row_from(2), -1);
        draw(list);
        REQUIRE(effect.Draws.size() == 1);

        // Three regions each: half a column, a column, half a column
        const auto& vertices {effect.Draws.front().Vertices};
        REQUIRE(vertices.size() == 24);
        CHECK(vertices[10].PosX == vertices[13].PosX);
        CHECK(vertices[10].Color == vertices[13].Color);
        CHECK(vertices[10].Color == ucolor {42, 26, 10});
        CHECK(vertices[1].Color == ucolor {10, 10, 10});
        CHECK(vertices[14].Color == ucolor {74, 42, 10});
        CHECK(vertices[18].Color == ucolor {138, 74, 10});
        CHECK(vertices[1].TexU == Catch::Approx(sprite->GetAtlasRect().x).margin(margin));
        CHECK(vertices[10].TexU == Catch::Approx(sprite->GetAtlasRect().x + sprite->GetAtlasRect().width).margin(margin));

        // A new light of one hex drops the row until it is set again
        left->SetLight(&lights[0], nullptr, nullptr);
        CHECK(left->GetLightRow().empty());
    }

    SECTION("NeighbouringRangesShareTheirEdgeExactly")
    {
        for (string_view name : {"ClipWide.png", "ClipOdd.png"}) {
            auto sprite {load_atlas(name)};
            int32_t width {sprite->GetSize().width};

            for (int32_t shift {0}; shift < 4; shift++) {
                CAPTURE(name, shift);
                ipos32 shifted_field {100 + shift, 100};
                MapSpriteList list {};
                auto left {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, hex_offset, &shifted_field, sprite.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
                auto right {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, hex_offset, &shifted_field, sprite.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
                left->SetClipX(std::numeric_limits<int32_t>::min(), 0);
                right->SetClipX(0, std::numeric_limits<int32_t>::max());
                draw(list);
                REQUIRE(effect.Draws.size() == 1);

                const auto& vertices {effect.Draws.front().Vertices};
                REQUIRE(vertices.size() == 8);
                float32_t sprite_left {numeric_cast<float32_t>(hex_center_x + shift - width / 2)};

                CHECK(vertices[2].PosX == vertices[5].PosX);
                CHECK(vertices[3].PosX == vertices[4].PosX);
                CHECK(vertices[1].PosX == Catch::Approx(sprite_left).margin(margin));
                CHECK(vertices[6].PosX == Catch::Approx(sprite_left + numeric_cast<float32_t>(width)).margin(margin));
                CHECK(vertices[2].PosX == Catch::Approx(numeric_cast<float32_t>(hex_center_x + shift)).margin(margin));
            }
        }
    }

    SECTION("RotationStillTurnsAroundTheWholeSprite")
    {
        auto sprite {load_atlas("ClipWide.png")};
        MapSpriteList list {};
        auto mspr {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, hex_offset, &field_offset, sprite.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        mspr->SetClipX(-8, 24);
        mspr->SetAngle(180);
        draw(list);
        REQUIRE(effect.Draws.size() == 1);
        auto quad {ReadRecordedLayerQuad(effect.Draws.front())};

        // Columns [104, 136) turned half a circle around the sprite center 112 occupy [88, 120)
        CHECK(quad[1].PosX == Catch::Approx(120.0f).margin(1.0e-3f));
        CHECK(quad[2].PosX == Catch::Approx(88.0f).margin(1.0e-3f));
    }

    SECTION("AnimatedFrameCutsItsOwnColumnsAndBatchesOnItsOwnTexture")
    {
        auto frame_a {load_atlas("ClipFrameA.png")};
        auto frame_b {load_atlas("ClipFrameB.png")};
        auto sheet {safe_alloc::make_shared<SpriteSheet>(&client->SprMngr, 2, timespan::zero, 1)};
        sheet->SetFrame(0, frame_a, ipos32 {}, ipos32 {});
        sheet->SetFrame(1, frame_b, ipos32 {}, ipos32 {});
        MapSpriteList list {};
        auto mspr {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, hex_offset, &field_offset, sheet.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        mspr->SetClipX(-8, 8);

        sheet->SetPhase(0.0f);
        draw(list);
        REQUIRE(effect.Draws.size() == 1);
        auto quad_a {ReadRecordedLayerQuad(effect.Draws.front())};
        frect32 atlas_a {frame_a->GetAtlasRect()};
        CHECK(effect.Draws.front().CustomTexture == frame_a->GetBatchTexture());
        CHECK(quad_a[1].PosX == Catch::Approx(numeric_cast<float32_t>(hex_center_x - 8)).margin(margin));
        CHECK(quad_a[2].PosX == Catch::Approx(numeric_cast<float32_t>(hex_center_x + 8)).margin(margin));
        CHECK(quad_a[1].TexU == Catch::Approx(atlas_a.x + atlas_a.width * 0.25f).margin(margin));
        CHECK(quad_a[2].TexU == Catch::Approx(atlas_a.x + atlas_a.width * 0.75f).margin(margin));

        sheet->SetPhase(1.0f);
        draw(list);
        REQUIRE(effect.Draws.size() == 1);
        auto quad_b {ReadRecordedLayerQuad(effect.Draws.front())};
        frect32 atlas_b {frame_b->GetAtlasRect()};
        CHECK(effect.Draws.front().CustomTexture == frame_b->GetBatchTexture());
        CHECK(quad_b[1].PosX == Catch::Approx(numeric_cast<float32_t>(hex_center_x - 8)).margin(margin));
        CHECK(quad_b[2].PosX == Catch::Approx(numeric_cast<float32_t>(hex_center_x + 8)).margin(margin));
        CHECK(quad_b[1].TexU == Catch::Approx(atlas_b.x + atlas_b.width * (16.0f / 48.0f)).margin(margin));
        CHECK(quad_b[2].TexU == Catch::Approx(atlas_b.x + atlas_b.width * (32.0f / 48.0f)).margin(margin));
    }

    SECTION("RangeOutsideTheSpriteDrawsNothing")
    {
        auto sprite {load_atlas("ClipWide.png")};

        for (auto [left, right] : {pair<int32_t, int32_t> {100, 140}, pair<int32_t, int32_t> {-140, -100}, pair<int32_t, int32_t> {8, 8}, pair<int32_t, int32_t> {8, -8}}) {
            CAPTURE(left, right);
            MapSpriteList list {};
            auto mspr {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, hex_offset, &field_offset, sprite.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
            mspr->SetClipX(left, right);
            draw(list);
            CHECK(effect.Draws.empty());
        }
    }

    SECTION("DirectSceneSpriteIsDrawnWholeOnlyByTheRangeAtTheHexCenter")
    {
        RecordingSceneSprite visual {&client->SprMngr};
        MapSpriteList list {};
        auto mspr {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, hex_offset, &field_offset, &visual, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        draw(list);
        REQUIRE(visual.Calls.size() == 1);

        mspr->SetClipX(-1000, 1);
        draw(list);
        REQUIRE(visual.Calls.size() == 2);
        CHECK(visual.Calls.back() == visual.Calls.front());

        for (auto [left, right] : {pair<int32_t, int32_t> {1000, 2000}, pair<int32_t, int32_t> {-8, 0}, pair<int32_t, int32_t> {1, 8}}) {
            CAPTURE(left, right);
            mspr->SetClipX(left, right);
            draw(list);
            CHECK(visual.Calls.size() == 2);
        }
    }

    SECTION("DirectSceneSpriteCutIntoStripsIsDrawnOnce")
    {
        RecordingSceneSprite visual {&client->SprMngr};
        MapSpriteList list {};

        for (auto [left, right] : {pair<int32_t, int32_t> {std::numeric_limits<int32_t>::min(), -16}, pair<int32_t, int32_t> {-16, 16}, pair<int32_t, int32_t> {16, std::numeric_limits<int32_t>::max()}}) {
            auto strip {list.AddSprite(DrawOrderType::Item, mpos {3, 3}, hex_offset, &field_offset, &visual, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
            strip->SetClipX(left, right);
        }

        draw(list);
        CHECK(visual.Calls.size() == 1);
    }
}

TEST_CASE("MapSpriteGroundBandsDrawOnlyTheirRows")
{
    class RecordingSceneSprite final : public Sprite
    {
    public:
        explicit RecordingSceneSprite(ptr<SpriteManager> manager) :
            Sprite(manager, isize32 {8, 8}, ipos32 {})
        {
        }

        auto IsDirectDraw() const -> bool override { return true; }

        auto FillData(ptr<RenderDrawBuffer> buffer, const frect32& position, const tuple<ucolor, ucolor>& colors) const -> size_t override
        {
            ignore_unused(buffer, position, colors);
            return 0;
        }

        void DrawInScene(fpos32 position, float32_t depth, ucolor tint) const override
        {
            ignore_unused(position, depth, tint);
            Calls++;
        }

        mutable int32_t Calls {};
    };

    // An atlas frame that renders straight into the scene, as a scene particle does
    class RecordingSceneAtlasSprite final : public AtlasSprite
    {
    public:
        explicit RecordingSceneAtlasSprite(ptr<SpriteManager> manager) :
            AtlasSprite(manager, isize32 {8, 8}, ipos32 {}, nullptr, nullptr, frect32 {0.0f, 0.0f, 1.0f, 1.0f}, vector<bool> {})
        {
        }

        auto IsDirectDraw() const -> bool override { return true; }

        void DrawInScene(fpos32 position, float32_t depth, ucolor tint) const override
        {
            ignore_unused(position, depth, tint);
            Calls++;
        }

        mutable int32_t Calls {};
    };

    auto settings {MakeClientTestSettings()};
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back("GroundBody.png", BakerTests::MakeMinimalBakedSprite(64, 32));
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    RecordingQuadEffect effect {};
    constexpr irect32 draw_area {0, 0, 320, 200};
    constexpr ipos32 hex_offset {12, -17};
    constexpr mpos hex {3, 3};
    constexpr msize map_size {20, 20};
    ipos32 field_offset {100, 100};
    constexpr int32_t center_y {83};
    constexpr float32_t margin {1.0e-4f};

    auto draw {[&](MapSpriteList& list) {
        effect.Draws.clear();
        client->SprMngr.DrawSprites(list, draw_area, 0, false, DrawOrderType::NormalBegin, DrawOrderType::NormalEnd, ucolor {10, 10, 10}, &effect);
    }};
    auto add_bands {[&](MapSpriteList& list, nptr<const Sprite> sprite) {
        auto origin {list.AddSprite(DrawOrderType::GroundCritter, hex, hex_offset, &field_offset, sprite, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        auto [first_shift, last_shift] {origin->GetGroundBandShifts(map_size)};
        origin->SetGroundBand(0, first_shift, last_shift, 0);

        for (int32_t row_shift {first_shift}; row_shift <= last_shift; row_shift++) {
            if (row_shift != 0) {
                auto band {list.AddSprite(DrawOrderType::GroundCritter, hex, hex_offset, &field_offset, sprite, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
                band->SetGroundBand(row_shift, first_shift, last_shift, row_shift);
            }
        }

        return pair<int32_t, int32_t> {first_shift, last_shift};
    }};

    SECTION("BandsJoinIntoTheWholeSpriteWithoutADepthSlope")
    {
        auto sprite {client->ResMngr.LoadSpriteAsQuad(client->Hashes.to_hashed_string("GroundBody.png"), AtlasType::MapSprites)};
        REQUIRE(sprite);
        MapSpriteList list {};
        auto [first_shift, last_shift] {add_bands(list, sprite.get())};

        // The picture stands on the hex center and is 32 pixels tall, so it reaches three rows up
        CHECK(first_shift == -3);
        CHECK(last_shift == 0);

        draw(list);
        REQUIRE(effect.Draws.size() == 1);
        const auto& vertices {effect.Draws.front().Vertices};
        REQUIRE(vertices.size() == 16);

        float32_t depth {vertices.front().PosZ};
        float32_t expected_top {numeric_cast<float32_t>(center_y - 32)};

        // Bands come farthest first and each starts where the previous one ended
        for (size_t band {0}; band < 4; band++) {
            CAPTURE(band);
            float32_t top {std::numeric_limits<float32_t>::max()};
            float32_t bottom {std::numeric_limits<float32_t>::lowest()};

            for (size_t index {band * 4}; index < band * 4 + 4; index++) {
                top = std::min(top, vertices[index].PosY);
                bottom = std::max(bottom, vertices[index].PosY);
                CHECK(vertices[index].PosZ == Catch::Approx(depth).margin(margin));
            }

            CHECK(top == Catch::Approx(expected_top).margin(margin));
            expected_top = bottom;
        }

        CHECK(expected_top == Catch::Approx(numeric_cast<float32_t>(center_y)).margin(margin));
    }

    SECTION("UncuttableSpriteIsDrawnOnceByTheBandAtTheHexCenter")
    {
        RecordingSceneSprite visual {&client->SprMngr};
        MapSpriteList list {};
        auto origin {list.AddSprite(DrawOrderType::GroundCritter, hex, hex_offset, &field_offset, &visual, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        origin->SetGroundBand(0, -1, 1, 0);

        for (int32_t row_shift : {-1, 1}) {
            auto band {list.AddSprite(DrawOrderType::GroundCritter, hex, hex_offset, &field_offset, &visual, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
            band->SetGroundBand(row_shift, -1, 1, row_shift);
        }

        draw(list);
        CHECK(visual.Calls == 1);
    }

    SECTION("DirectDrawAtlasFrameIsDrawnOnceByTheBandAtTheHexCenter")
    {
        RecordingSceneAtlasSprite visual {&client->SprMngr};
        MapSpriteList list {};
        auto origin {list.AddSprite(DrawOrderType::GroundCritter, hex, hex_offset, &field_offset, &visual, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
        origin->SetGroundBand(0, -1, 1, 0);

        for (int32_t row_shift : {-1, 1}) {
            auto band {list.AddSprite(DrawOrderType::GroundCritter, hex, hex_offset, &field_offset, &visual, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
            band->SetGroundBand(row_shift, -1, 1, row_shift);
        }

        draw(list);
        CHECK(visual.Calls == 1);
        CHECK(effect.Draws.empty());
    }
}

TEST_CASE("AtlasSpriteRegionColorsFollowTheRequestedRectangle")
{
    auto settings {MakeClientTestSettings()};
    auto client {ClientEngineTests::MakeClientEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    frect32 atlas_rect {0.25f, 0.5f, 0.5f, 0.25f};
    frect32 pos {100.0f, 200.0f, 100.0f, 40.0f};
    ucolor color_left {0, 0, 0, 0};
    ucolor color_right {100, 200, 250, 255};

    SECTION("WholeRegionKeepsTheEdgeColors")
    {
        auto sprite {safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {10, 10}, ipos32 {}, nullptr, nullptr, atlas_rect, vector<bool> {})};
        auto draw_buf {client->SprMngr.GetRender().CreateDrawBuffer(false)};

        REQUIRE(sprite->FillRegionData(draw_buf, {0.0f, 0.0f}, {1.0f, 1.0f}, pos, tuple<ucolor, ucolor> {color_left, color_right}) == 6);
        REQUIRE(draw_buf->VertCount == 4);
        CHECK(draw_buf->Vertices[0].Color == color_left);
        CHECK(draw_buf->Vertices[1].Color == color_left);
        CHECK(draw_buf->Vertices[2].Color == color_right);
        CHECK(draw_buf->Vertices[3].Color == color_right);
    }

    SECTION("FrameCropInterpolatesAcrossTheRequestedRectangle")
    {
        SpriteMeshData mesh {};
        mesh.SourceSize = {10, 10};
        mesh.SourceOffset = {2, 0};
        mesh.Vertices = {{0, 0}, {6, 0}, {6, 10}, {0, 10}};
        mesh.Indices = {0, 1, 2, 0, 2, 3};
        auto sprite {safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {6, 10}, ipos32 {}, nullptr, nullptr, atlas_rect, vector<bool> {}, optional<SpriteMeshData> {std::move(mesh)})};
        auto draw_buf {client->SprMngr.GetRender().CreateDrawBuffer(false)};

        REQUIRE(sprite->FillRegionData(draw_buf, {0.0f, 0.0f}, {1.0f, 1.0f}, pos, tuple<ucolor, ucolor> {color_left, color_right}) == 6);
        REQUIRE(draw_buf->VertCount == 4);

        // The crop covers columns 2..8 of 10, that is a fifth in from each side
        CHECK(draw_buf->Vertices[1].PosX == Catch::Approx(120.0f));
        CHECK(draw_buf->Vertices[2].PosX == Catch::Approx(180.0f));
        CHECK(draw_buf->Vertices[1].Color == ucolor {20, 40, 50, 51});
        CHECK(draw_buf->Vertices[2].Color == ucolor {80, 160, 200, 204});
    }
}

TEST_CASE("MapSpriteStandingPointAnchorOracle")
{
    struct PointTransform
    {
        int16_t Angle {};
        bool Flat {};
        bool MapProjected {};
    };

    auto settings {MakeClientTestSettings()};
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back("StandingAnchor.png", BakerTests::MakeMinimalBakedSprite(32, 96));
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto visual {client->ResMngr.LoadSprite(client->Hashes.to_hashed_string("StandingAnchor.png"), AtlasType::MapSprites)};
    REQUIRE(visual);
    REQUIRE(visual->GetSize() == isize32 {32, 96});

    visual->SetOffset(ipos32 {4, -3});
    RecordingQuadEffect effect {};
    ipos32 center {GameSettings::MAP_HEX_WIDTH / 2, GameSettings::MAP_HEX_HEIGHT / 2};
    ipos32 sprite_offset {12, -9};
    ipos32 root_offset {7, -11};
    ipos32 local_point {3, -36};
    array<PointTransform, 6> transforms {{{0, false, false}, {37, false, false}, {-23, false, true}, {0, true, false}, {37, true, false}, {-23, true, true}}};

    for (mpos contact : {mpos {8, 8}, mpos {10, 8}}) {
        ipos32 field_offset {ipos32 {180, 160} + GeometryHelper::GetHexOffset(mpos {8, 8}, contact)};

        for (int16_t elevation : {int16_t {0}, int16_t {18}, int16_t {-13}}) {
            for (auto transform : transforms) {
                DrawOrderType order {transform.Flat ? DrawOrderType::FlatItemAfterLight : DrawOrderType::Item};
                MapSpriteList walls {};
                auto wall {walls.AddSprite(order, contact, center, &field_offset, visual.get(), nullptr, &sprite_offset, &root_offset, nullptr, nullptr, nullptr, 0)};
                wall->SetElevation(elevation);
                wall->SetDepthOffset(7.5f);
                wall->SetAngle(transform.Angle);
                wall->SetMapProjected(transform.MapProjected);
                effect.Draws.clear();
                client->SprMngr.DrawSprites(walls, irect32 {0, 0, 640, 400}, 0, false, order, order, ucolor {255, 255, 255}, &effect);
                REQUIRE(effect.Draws.size() == 1);
                vector<Vertex2D> vertices {ReadRecordedLayerQuad(effect.Draws.front())};
                REQUIRE(vertices[1].TexU == vertices[0].TexU);
                REQUIRE(vertices[1].TexU < vertices[2].TexU);
                REQUIRE(vertices[1].TexV == vertices[2].TexV);
                REQUIRE(vertices[1].TexV < vertices[0].TexV);
                REQUIRE(wall->GetSpriteRootOffset() == ipos32 {12, 99});

                // Texture coordinates identify the original corners after the renderer transforms their positions
                float32_t u {15.0f / 32.0f};
                float32_t v {63.0f / 96.0f};
                fpos32 precise {vertices[1].PosX + u * (vertices[2].PosX - vertices[1].PosX) + v * (vertices[0].PosX - vertices[1].PosX), vertices[1].PosY + u * (vertices[2].PosY - vertices[1].PosY) + v * (vertices[0].PosY - vertices[1].PosY)};
                float32_t precise_depth {vertices[1].PosZ + u * (vertices[2].PosZ - vertices[1].PosZ) + v * (vertices[0].PosZ - vertices[1].PosZ)};
                auto top {std::ranges::min_element(vertices, {}, &Vertex2D::PosY)};
                auto bottom {std::ranges::max_element(vertices, {}, &Vertex2D::PosY)};
                REQUIRE(top->PosY < bottom->PosY);
                float32_t slope {(bottom->PosZ - top->PosZ) / (bottom->PosY - top->PosY)};

                ipos32 draw_root {wall->GetDrawRootPos()};
                ipos32 point {draw_root + ipos32 {iround<int32_t>(precise.x - numeric_cast<float32_t>(draw_root.x)), iround<int32_t>(precise.y - numeric_cast<float32_t>(draw_root.y))}};
                float32_t target_depth {precise_depth + (numeric_cast<float32_t>(point.y) - precise.y) * slope};
                REQUIRE(std::isfinite(target_depth));

                ipos32 offset {point - field_offset - center};
                MapSpriteList points {};
                auto marker {points.AddSprite(DrawOrderType::Particles, contact, center, &field_offset, visual.get(), nullptr, &offset, nullptr, nullptr, nullptr, nullptr, 0)};
                CHECK(marker->GetDrawRootPos() == point);
                vec3 ground_projection {marker->GetMapRootProjection()};
                REQUIRE(std::abs(ground_projection.z - target_depth) > 1.0f);

                float32_t correction {target_depth - ground_projection.z};
                marker->SetDepthOffset(correction);
                CHECK(std::abs(marker->GetMapRootProjection().z - target_depth) < 0.002f);
                CHECK(marker->GetDrawRootPos() == point);

                optional<pair<ipos32, float32_t>> native_anchor {client->SprMngr.GetMapSpritePointAnchor(wall, local_point)};
                REQUIRE(native_anchor.has_value());
                CHECK(native_anchor->first == offset);
                CHECK(field_offset + center + native_anchor->first == point);
                CHECK(std::abs(native_anchor->second - correction) < 0.002f);
                CHECK(std::abs(ground_projection.z + native_anchor->second - target_depth) < 0.002f);

                vec3 carrier_projection {wall->GetMapRootProjection()};

                if (transform.Flat) {
                    CHECK(std::abs(target_depth - carrier_projection.z) < 0.002f);
                }
                else if (transform.Angle == 0 && !transform.MapProjected) {
                    float32_t without_root {GeometryHelper::ProjectMapYToVerticalDepth(carrier_projection.y + numeric_cast<float32_t>(local_point.y), carrier_projection.y, carrier_projection.z)};
                    REQUIRE(std::abs(without_root - target_depth) > 1.0f);

                    if (elevation != 0) {
                        ipos32 old_offset {sprite_offset + local_point};
                        CHECK(field_offset + center + old_offset != point);
                        float32_t without_rounding {GeometryHelper::ProjectMapYToVerticalDepth(ground_projection.y, carrier_projection.y, carrier_projection.z)};
                        REQUIRE(std::abs(without_rounding - target_depth) > 0.02f);
                    }
                }

                if (transform.Angle != 0 || transform.MapProjected) {
                    CHECK(point != draw_root + local_point);
                }

                string quad {};

                for (auto&& vertex : vertices) {
                    quad += strex("|v={:.9g},{:.9g},{:.9g}", vertex.PosX, vertex.PosY, vertex.PosZ).str();
                }

                INFO(strex("POINT_MATRIX|hex={},{}|elevation={}|angle={}|flat={}|projected={}|x={}|y={}|depth={:.9g}|correction={:.9g}{}", contact.x, contact.y, elevation, transform.Angle, transform.Flat ? 1 : 0, transform.MapProjected ? 1 : 0, point.x, point.y, target_depth, correction, quad).str());
                CHECK(std::isfinite(correction));
            }
        }
    }
}

TEST_CASE("MapSpriteDepthOffsetIsCopiedAndValidatedBeforeAttachment")
{
    auto settings {MakeClientTestSettings()};
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back("DepthSprite.png", BakerTests::MakeMinimalBakedSprite(8, 8));
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    ProtoMap proto {client->Hashes.to_hashed_string("DepthMap"), client->GetPropertyRegistrar(MapView::ENTITY_TYPE_NAME)};
    proto.SetSize(msize {16, 16});
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, make_ptr(&proto), isize32 {320, 200}, nullptr)};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->InstantScrollTo(mpos {8, 8});
    map->RebuildMap();
    REQUIRE(map->IsHexToDraw(mpos {8, 8}));

    MapSpriteHolder holder {};
    holder.SprId = client->AnimLoad(client->Hashes.to_hashed_string("DepthSprite.png"), AtlasType::MapSprites);
    holder.Hex = mpos {8, 8};
    holder.Elevation = 18;
    holder.DepthOffset = 12.5f;
    REQUIRE(holder.SprId != 0);

    REQUIRE_NOTHROW(Client_Map_DrawMapSprite(map, &holder));
    REQUIRE(holder.Valid);
    REQUIRE(holder.MSpr);

    auto original_sprite {holder.MSpr};

    CHECK(holder.MSpr->GetElevation() == 18);
    CHECK(holder.MSpr->GetDepthOffset() == 12.5f);

    for (float32_t invalid : {std::numeric_limits<float32_t>::quiet_NaN(), std::numeric_limits<float32_t>::infinity(), -std::numeric_limits<float32_t>::infinity()}) {
        holder.DepthOffset = invalid;
        CHECK_THROWS_AS(Client_Map_DrawMapSprite(map, &holder), ScriptException);
        CHECK(holder.Valid);
        CHECK(holder.MSpr == original_sprite);
        CHECK(holder.MSpr->GetElevation() == 18);
        CHECK(holder.MSpr->GetDepthOffset() == 12.5f);

        // Validation must also reject non-finite input before the invalid-hex/missing-sprite early returns
        MapSpriteHolder invalid_holder {};
        invalid_holder.Hex = mpos {100, 100};
        invalid_holder.DepthOffset = invalid;
        CHECK_THROWS_AS(Client_Map_DrawMapSprite(map, &invalid_holder), ScriptException);
        CHECK_FALSE(invalid_holder.Valid);
        CHECK_FALSE(invalid_holder.MSpr);
    }

    holder.StopDraw();
    CHECK_FALSE(holder.Valid);
}

template<typename T>
concept client_animation_playback_init = requires(T& client) { client.OnCritterAnimationPlaybackInit; };

template<typename T>
concept client_legacy_animation_init = requires(T& client) { client.OnCritterAnimationInit; };

static_assert(client_animation_playback_init<ClientEngine>);
static_assert(!client_legacy_animation_init<ClientEngine>);

FO_SCRIPT_API vector<ident_t> Client_Critter_GetAttachedCritterIds(ptr<CritterView> self);

void Client_Game_DrawText(ptr<ClientEngine> client, string_view text, ipos32 pos, isize32 size, ucolor color, TextFormat format);
void Client_Game_ActivateOffscreenSurface(ptr<ClientEngine> client, bool forceClear);
void Client_Game_PresentOffscreenSurface(ptr<ClientEngine> client, int32_t effectSubtype, ipos32 pos, isize32 size);
void Client_Game_PresentOffscreenSurface(ptr<ClientEngine> client, int32_t effectSubtype, ipos32 pos, isize32 size, float32_t scriptValue0, float32_t scriptValue1, float32_t scriptValue2, float32_t scriptValue3);
void Client_Game_PresentOffscreenSurface(ptr<ClientEngine> client, int32_t effectSubtype, int32_t fromX, int32_t fromY, int32_t fromW, int32_t fromH, int32_t toX, int32_t toY, int32_t toW, int32_t toH);
void Client_Game_SetEffect(ptr<ClientEngine> client, EffectType effectType, int64_t effectSubtype, string_view effectPath);
void Client_Game_SetSpritePhase(ptr<ClientEngine> client, uint32_t sprId, float32_t normalizedPhase);
void Client_Game_SetMouseGrab(ptr<ClientEngine> client, bool enable);

TEST_CASE("ClientScriptTextRejectsArithmeticOverflow")
{
    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(MakeUnitTestFontResources()))};

    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    client->CanDrawInScripts = true;

    CHECK_THROWS_AS(Client_Game_DrawText(client, "x", {}, {std::numeric_limits<int32_t>::min(), 1}, {}, {}), OverflowException);
    CHECK_THROWS_AS(Client_Game_DrawText(client, "x", {}, {1, std::numeric_limits<int32_t>::min()}, {}, {}), OverflowException);
    CHECK_THROWS_AS(Client_Game_DrawText(client, "x", {std::numeric_limits<int32_t>::min(), 0}, {-1, 1}, {}, {}), OverflowException);
    CHECK_THROWS_AS(Client_Game_DrawText(client, "x", {0, std::numeric_limits<int32_t>::min()}, {1, -1}, {}, {}), OverflowException);
    CHECK_NOTHROW(Client_Game_DrawText(client, "x", {10, 10}, {-1, -1}, {}, {}));
}

TEST_CASE("ClientScriptOffscreenOverflowPreservesActiveSurface")
{
    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(MakeBakedEffectResources("Effects/UnitTestOffscreen.fofx")))};

    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    client->CanDrawInScripts = true;
    Client_Game_SetEffect(client, EffectType::Offscreen, 0, "Effects/UnitTestOffscreen.fofx");
    client->SprMngr.BeginScene();

    auto abort_scene {scope_exit([&client]() noexcept { client->SprMngr.AbortScene(); })};
    Client_Game_ActivateOffscreenSurface(client, true);
    REQUIRE(client->ActiveOffscreenSurfaces.size() == 1);
    auto surface {client->ActiveOffscreenSurfaces.back()};

    SECTION("Rectangle")
    {
        CHECK_THROWS_AS(Client_Game_PresentOffscreenSurface(client, 0, {std::numeric_limits<int32_t>::max(), 0}, {1, 1}), OverflowException);
    }

    SECTION("RectangleWithScriptValues")
    {
        CHECK_THROWS_AS(Client_Game_PresentOffscreenSurface(client, 0, {0, std::numeric_limits<int32_t>::max()}, {1, 1}, 0.0f, 0.0f, 0.0f, 0.0f), OverflowException);
    }

    SECTION("IndependentRectangles")
    {
        CHECK_THROWS_AS(Client_Game_PresentOffscreenSurface(client, 0, std::numeric_limits<int32_t>::min(), 0, 1, 1, 0, 0, 1, 1), OverflowException);
    }

    REQUIRE(client->ActiveOffscreenSurfaces.size() == 1);
    CHECK(client->ActiveOffscreenSurfaces.back() == surface);
    CHECK(client->SprMngr.GetRtMngr().GetCurrentRenderTarget() == surface);

    Client_Game_PresentOffscreenSurface(client, 0, {0, 0}, {1, 1});
    CHECK(client->ActiveOffscreenSurfaces.empty());
    client->SprMngr.EndScene();
}

TEST_CASE("ClientResourcesRecoverOutdatedInstalledMetadataFromWritableBase")
{
    string unique_name {strex("lf_client_metadata_mount_{}", std::chrono::steady_clock::now().time_since_epoch().count()).str()};
    string writable_root {MakeTempClientResourceDir("writable_overlay")};
    bool removed_base_before {fs::remove_dir_tree(unique_name)};
    bool removed_writable_before {fs::remove_dir_tree(writable_root)};
    ignore_unused(removed_base_before);
    ignore_unused(removed_writable_before);

    auto cleanup {scope_exit([&unique_name, &writable_root]() noexcept {
        (void)fs::remove_dir_tree(unique_name);
        (void)fs::remove_dir_tree(writable_root);
    })};

    string pack_name {"ClientPack"};
    string metadata_file {"Metadata.fometa-client"};
    string writable_resources {fs::make_writable_path(writable_root, unique_name)};

    STATIC_REQUIRE(METADATA_FILE_VERSION > 1);
    constexpr uint16_t outdated_file_version {METADATA_FILE_VERSION - 1};
    vector<uint8_t> outdated_metadata {};
    data_writer outdated_writer {outdated_metadata};
    outdated_writer.write<uint32_t>(METADATA_FILE_MAGIC);
    outdated_writer.write<uint16_t>(outdated_file_version);
    outdated_writer.write<uint16_t>(numeric_cast<uint16_t>(BakerTests::TEST_METADATA_VERSION.length()));
    outdated_writer.write_string_bytes(BakerTests::TEST_METADATA_VERSION);
    outdated_writer.write<uint16_t>(uint16_t {0});

    vector<uint8_t> current_metadata {BakerTests::MakeEmptyMetadataBlob()};
    WriteClientTestPack(unique_name, pack_name, {{metadata_file, string(outdated_metadata.begin(), outdated_metadata.end())}});
    WriteClientTestPack(writable_resources, pack_name, {{metadata_file, string(current_metadata.begin(), current_metadata.end())}});

    FileSystem install_resources {};
    install_resources.AddCustomSource(safe_alloc::make_unique<ResourcePackSource>(strex(unique_name).combine_path(strex("{}.fores", pack_name)).str()));
    vector<uint8_t> installed_metadata {ReadMetadataBin(&install_resources, "Client")};
    CHECK_THROWS_AS(ReadMetadataVersion(installed_metadata), MetadataOutdatedException);

    GlobalSettings settings {MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Common.Packaged, true);
    BakerTests::OverrideSetting(settings.Common.ResourcesPath, unique_name);
    auto pack_config {ConfigFile(strex("[ResourcePack]\nName = {}\nClientOnly = True\n", pack_name).str())};
    settings.ApplyConfigFile(pack_config, "");
    settings.ApplyWritableRoot(writable_root);

    FileSystem resources {GetClientResources(settings)};
    vector<uint8_t> recovered_metadata {ReadMetadataBin(&resources, "Client")};

    CHECK(ReadMetadataVersion(recovered_metadata) == BakerTests::TEST_METADATA_VERSION);

    EngineMetadata metadata {[] { }};
    metadata.RegisterSide(EngineSideKind::ClientSide);
    CHECK_NOTHROW(RegisterDynamicMetadata(&metadata, recovered_metadata));
}

TEST_CASE("ClientResourceIndexPreservesBootstrapPacksAndWritablePrecedence")
{
    string dir {MakeTempClientResourceDir("merged_index")};
    string install {strex("lf_client_index_{}", std::chrono::steady_clock::now().time_since_epoch().count()).str()};
    auto cleanup {scope_exit([&dir, &install]() noexcept {
        (void)fs::remove_dir_tree(dir);
        (void)fs::remove_dir_tree(install);
    })};

    string writable {strex(dir).combine_path("Writable").str()};
    string overlay {fs::make_writable_path(writable, install)};

    WriteClientTestPack(install, "Before", {{"Shared.txt", "before"}, {"Bootstrap.txt", "bootstrap"}});
    REQUIRE(fs::write_file(strex(install).combine_path("Embedded/Shared.txt").str(), string_view {"embedded"}));
    REQUIRE(fs::write_file(strex(install).combine_path("Embedded/Bootstrap.txt").str(), string_view {"wrong-directory-bootstrap"}));
    WriteClientTestPack(overlay, "Before", {{"Shared.txt", "before"}, {"Bootstrap.txt", "bootstrap"}, {"Overlay.txt", "writable"}});

    {
        ResourcePackWriter writer {strex(install).combine_path("Art.fores").str()};
        string payload {"art"};
        writer.AddFile("Shared.txt", {reinterpret_cast<const uint8_t*>(payload.data()), payload.size()});
        writer.AddFile("Overlay.txt", {reinterpret_cast<const uint8_t*>(payload.data()), payload.size()});
        writer.Finish();
    }

    GlobalSettings settings {MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Common.Packaged, true);
    BakerTests::OverrideSetting(settings.Common.ResourcesPath, install);
    auto pack_config {ConfigFile("[ResourcePack]\nName = Before\nClientOnly = True\n[ResourcePack]\nName = Embedded\nClientOnly = True\n[ResourcePack]\nName = Art\nClientOnly = True\n")};
    settings.ApplyConfigFile(pack_config, "");
    settings.ApplyWritableRoot(writable);

    vector<ResourceIndexPack> packs {};
    vector<string> pack_paths {};
    vector<string> indexed_names {GetResourceIndexPackNames(settings.GetClientResourcePacks())};
    REQUIRE(ResolveResourceIndexPacks({install}, indexed_names, packs, pack_paths));
    string index_path {GetClientResourceIndexPath(settings)};
    REQUIRE(fs::create_directories(strex(index_path).extract_dir().str()));
    BuildResourceIndex(index_path, pack_paths, packs, ResourcePackWriteSettings {0, 100});

    SECTION("MountsTheIndexWithoutDroppingBootstrapOrOverlayFiles")
    {
        FileSystem resources {GetClientResources(settings)};
        CHECK(resources.ReadFileText("Shared.txt") == "art");
        CHECK(resources.ReadFileText("Bootstrap.txt") == "bootstrap");
        CHECK_FALSE(resources.ReadFileHeader("Bootstrap.txt").GetDataSource()->IsDiskDir());
        CHECK(resources.ReadFileText("Overlay.txt") == "art");
        CHECK(resources.ReadFileHeader("Shared.txt").GetDataSource()->GetPackName() == index_path);
    }

    SECTION("DiscardsACorruptDerivedIndexAndMountsThePacks")
    {
        auto original {fs::read_file(index_path)};
        REQUIRE(original.has_value());
        vector<uint8_t> bytes {vector<uint8_t>(original->begin(), original->end())};
        span_write_uint32(bytes, RESOURCE_INDEX_HEADER_SIZE + RESOURCE_INDEX_PACK_SIZE, std::numeric_limits<uint32_t>::max());
        REQUIRE(fs::write_file(index_path, bytes));

        FileSystem resources {GetClientResources(settings)};
        CHECK(resources.ReadFileText("Shared.txt") == "art");
        CHECK(resources.ReadFileText("Bootstrap.txt") == "bootstrap");
        CHECK_FALSE(resources.ReadFileHeader("Bootstrap.txt").GetDataSource()->IsDiskDir());
        CHECK_FALSE(fs::exists(index_path));
    }
}

TEST_CASE("InstalledClientResourcesSelectWritableBaseWithoutOldCatalogLayering")
{
    string unique_name {strex("lf_client_pack_mount_{}", std::chrono::steady_clock::now().time_since_epoch().count()).str()};
    string writable_root {MakeTempClientResourceDir("writable_overlay")};
    bool removed_base_before {fs::remove_dir_tree(unique_name)};
    bool removed_writable_before {fs::remove_dir_tree(writable_root)};
    ignore_unused(removed_base_before);
    ignore_unused(removed_writable_before);

    auto cleanup {scope_exit([&unique_name, &writable_root]() noexcept {
        (void)fs::remove_dir_tree(unique_name);
        (void)fs::remove_dir_tree(writable_root);
    })};

    string writable_resources {fs::make_writable_path(writable_root, unique_name)};
    WriteClientTestPack(unique_name, "Main", {{"shared.txt", "install-base"}, {"base-only.txt", "base-only"}});
    WriteClientTestPack(unique_name, "Fallback", {{"fallback.txt", "base-fallback"}});
    WriteClientTestPack(writable_resources, "Main", {{"shared.txt", "writable-base"}, {"overlay-only.txt", "overlay-only"}});

    GlobalSettings settings {MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Common.Packaged, true);
    BakerTests::OverrideSetting(settings.Common.ResourcesPath, unique_name);
    auto pack_config {ConfigFile("[ResourcePack]\nName = Main\nClientOnly = True\n[ResourcePack]\nName = Fallback\nClientOnly = True\n")};
    settings.ApplyConfigFile(pack_config, "");
    settings.ApplyWritableRoot(writable_root);

    FileSystem resources {GetClientResources(settings)};
    CHECK(resources.ReadFileText("shared.txt") == "writable-base");
    CHECK_FALSE(resources.IsFileExists("base-only.txt"));
    CHECK(resources.ReadFileText("overlay-only.txt") == "overlay-only");
    CHECK(resources.ReadFileText("fallback.txt") == "base-fallback");

    SECTION("MissingBaseDoesNotMountLooseFiles")
    {
        resources.CleanDataSources();
        REQUIRE(fs::remove_file(strex(unique_name).combine_path("Fallback.fores").str()));
        REQUIRE(fs::write_file(strex(unique_name).combine_path("Fallback/fallback.txt").str(), string_view {"loose"}));
        CHECK_THROWS(GetClientResources(settings));
    }
}

#if FO_EFFEKSEER_PARTICLES
TEST_CASE("ParticleSpriteInitialSimulationUsesSceneSpace", "[particles][effekseer][particle-sprites]")
{
    constexpr string_view particle_path {"Particles/SceneBirth.efk"};
    constexpr string_view particle_project {R"EFK(<?xml version="1.0" encoding="utf-8"?>
<EffekseerProject>
  <Root>
    <Name>Root</Name>
    <Children>
      <Node>
        <Name>Stationary</Name>
        <CommonValues>
          <MaxGeneration>
            <Value>1</Value>
            <Infinite>False</Infinite>
          </MaxGeneration>
          <Life>
            <Min>30</Min>
            <Max>30</Max>
          </Life>
          <Generation>
            <GenerationTime>
              <Min>0</Min>
              <Max>0</Max>
            </GenerationTime>
          </Generation>
          <LocationEffectType>1</LocationEffectType>
        </CommonValues>
        <LocationValues>
          <Type>0</Type>
          <Fixed>
            <Location>
              <X>3</X>
              <Y>0</Y>
              <Z>0</Z>
            </Location>
          </Fixed>
        </LocationValues>
        <RendererCommonValues>
          <AlphaBlend>1</AlphaBlend>
          <ZTest>False</ZTest>
          <ZWrite>False</ZWrite>
        </RendererCommonValues>
        <DrawingValues>
          <ColorAll>
            <Fixed>
              <R>255</R>
              <G>255</G>
              <B>255</B>
              <A>255</A>
            </Fixed>
          </ColorAll>
          <Sprite>
            <Billboard>0</Billboard>
          </Sprite>
        </DrawingValues>
        <Children />
      </Node>
    </Children>
  </Root>
  <ToolVersion>1.80.5</ToolVersion>
  <Version>3</Version>
  <StartFrame>0</StartFrame>
  <EndFrame>30</EndFrame>
  <IsLoop>False</IsLoop>
</EffekseerProject>
)EFK"};

    auto project_bytes {const_span<uint8_t> {reinterpret_cast<const uint8_t*>(particle_project.data()), particle_project.size()}};
    EffekseerCompilerOutput particle {CompileEffekseerProject("Particles/SceneBirth.efkproj", project_bytes)};
    REQUIRE(particle.Dependencies.empty());

    AppendEffekseerBoundsTrailer(particle.Binary, vec3 {3.0f, 0.0f, 0.0f}, vec3 {3.0f, 0.0f, 0.0f}, 0.75f);

    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back(string {particle_path}, std::move(particle.Binary));

    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    float32_t scale {GENERATE(1.0f, 2.0f)};
    bool switch_from_atlas {GENERATE(false, true)};
    CAPTURE(scale, switch_from_atlas);

    auto actual {client->ResMngr.LoadSprite(particle_path, AtlasType::MapSprites).dyn_cast<ParticleSprite>()};
    REQUIRE(actual);
    REQUIRE(actual->IsDirectDraw());

    auto reference {client->ResMngr.LoadSprite(particle_path, AtlasType::MapSprites).dyn_cast<ParticleSprite>()};
    REQUIRE(reference);

    auto wrong {client->ResMngr.LoadSprite(particle_path, AtlasType::MapSprites).dyn_cast<ParticleSprite>()};
    REQUIRE(wrong);

    auto atlas {client->ResMngr.LoadSprite(particle_path, AtlasType::MapSprites).dyn_cast<ParticleSprite>()};
    REQUIRE(atlas);

    mat44 projection {1.0f};
    mat44 scene_world {1.0f};

    for (int32_t replay {0}; replay < 2; replay++) {
        CAPTURE(replay);

        if (switch_from_atlas) {
            actual->SetDrawInScene(false);
            actual->SetDrawInScene(true);
        }

        reference->GetParticle()->Setup(projection, scene_world, {}, 0.0f, {}, true);
        wrong->GetParticle()->Setup(projection, glm::translate(scene_world, vec3 {8.0f, 0.0f, 0.0f}), {}, 0.0f, {}, true);

        atlas->SetDrawInScene(true);
        atlas->SetDrawInScene(false);

        // Only the atlas picture of a particle can be cut into strips or ground bands
        CHECK_FALSE(static_cast<bool>(AtlasSprite::FindRegionDrawable(actual)));
        CHECK(static_cast<bool>(AtlasSprite::FindRegionDrawable(atlas)));

        for (auto sprite : {actual, reference, wrong, atlas}) {
            auto system {sprite->GetParticle()};
            system->SetScale(scale);

            bool played {sprite->PlayWithSeed(1337)};
            REQUIRE(played);

            system->Update(timespan {std::chrono::nanoseconds {16'666'667}});
            system->Setup(projection, scene_world, {}, 0.0f, {}, true);
            system->RefreshRenderTransform();
        }

        auto actual_bounds {actual->GetParticle()->GetLiveBounds()};
        auto reference_bounds {reference->GetParticle()->GetLiveBounds()};
        auto wrong_bounds {wrong->GetParticle()->GetLiveBounds()};
        REQUIRE(actual_bounds);
        REQUIRE(reference_bounds);
        REQUIRE(wrong_bounds);

        auto atlas_bounds {atlas->GetParticle()->GetLiveBounds()};
        REQUIRE(atlas_bounds);

        CAPTURE(actual_bounds->PositionMin.x, actual_bounds->PositionMax.x, reference_bounds->PositionMin.x, reference_bounds->PositionMax.x, wrong_bounds->PositionMin.x, wrong_bounds->PositionMax.x);
        REQUIRE(wrong_bounds->PositionMax.x > reference_bounds->PositionMax.x + 1.0f);
        CHECK(atlas_bounds->PositionMin.x < reference_bounds->PositionMin.x - 1.0f);

        for (int32_t axis {0}; axis < 3; axis++) {
            CAPTURE(axis);
            CHECK(is_float_equal(actual_bounds->PositionMin[axis], reference_bounds->PositionMin[axis]));
            CHECK(is_float_equal(actual_bounds->PositionMax[axis], reference_bounds->PositionMax[axis]));
        }
    }
}
#endif

#if (FO_ENABLE_3D)
TEST_CASE("ClientEngineLoadsModelTexturesOntoTheMeshPage")
{
    constexpr string_view model_path {"Models/Atlas.fo3d"};
    constexpr string_view mesh_path {"Models/Atlas.fbx"};
    auto mesh {MakeRuntimeModelTriangleMesh()};
    vector<pair<string, vector<uint8_t>>> resources {{"Models/Large.png", BakerTests::MakeMinimalBakedSprite(512, 512)}};
    auto description {MakeRuntimeModelDescription(model_path, mesh_path, mesh, "Texture 0 Large.png\n", {}, nullptr, false, resources)};
    resources.emplace_back(string {mesh_path}, std::move(mesh));
    resources.emplace_back(string {model_path}, std::move(description));
    resources.emplace_back("ModelAnimationInfo.foinfo", MakeUnitTestModelAnimationInfo(model_path));

    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    // A one-pixel probe exposes the live page before the first model load. Each image owns a one-pixel border
    auto [atlas, probe, pos] {client->SprMngr.GetAtlasMngr()->FindAtlasPlace(AtlasType::MeshTextures, {1, 1})};
    ignore_unused(pos);
    REQUIRE(probe->GetSize() == isize32 {3, 3});
    constexpr size_t probe_area {3 * 3};
    constexpr size_t large_area {514 * 514};
    CHECK(atlas->GetLayout()->GetUsedArea() == probe_area);

    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);

    // The second model reuses the placement of the first one
    for (int32_t i {0}; i < 2; i++) {
        auto model {factory->GetModelMngr()->CreateModel(model_path)};
        REQUIRE(model);
        model->StartMeshGeneration();

        auto texture {model->GetMeshTexture(0, 0)};
        REQUIRE(texture);
        CHECK(texture->MainTex == atlas->GetTexture());
        CHECK(is_float_equal(texture->AtlasOffsetData.width, 512.0f / numeric_cast<float32_t>(atlas->GetSize().width)));
        CHECK(is_float_equal(texture->AtlasOffsetData.height, 512.0f / numeric_cast<float32_t>(atlas->GetSize().height)));
        CHECK(atlas->GetLayout()->GetUsedArea() == probe_area + large_area);
    }
}

TEST_CASE("ClientEngineRejectsMultiFrameModelTextures")
{
    constexpr string_view model_path {"Models/MultiFrameTexture.fo3d"};
    constexpr string_view mesh_path {"Models/MultiFrameTexture.fbx"};
    vector<pair<string, vector<uint8_t>>> resources {{"Models/Cycle.fofrm", BakerTests::MakeMinimalBakedSprite()}};
    auto mesh {MakeRuntimeModelTriangleMesh()};
    auto description {MakeRuntimeModelDescription(model_path, mesh_path, mesh, "Texture 0 Cycle.fofrm\n", {}, nullptr, false, resources)};

    // The baker saw a one-frame resource, so the description is valid; only the mounted bytes become multi-frame
    resources.front().second = BakerTests::MakeMultiFrameBakedSprite(2, 1, 1, 200);
    resources.emplace_back(string {mesh_path}, std::move(mesh));
    resources.emplace_back(string {model_path}, std::move(description));
    resources.emplace_back("ModelAnimationInfo.foinfo", MakeUnitTestModelAnimationInfo(model_path));
    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);
    REQUIRE_THROWS_WITH(factory->GetModelMngr()->CreateModel(model_path), Catch::Matchers::ContainsSubstring("Image resource must contain exactly one frame"));
}

TEST_CASE("ClientEngineOverridesConsumedImportedDiffuse")
{
#if FO_ENABLE_3D
    constexpr string_view model_path {"Models/EffectiveTexture.fo3d"};
    constexpr string_view mesh_path {"Models/EffectiveTexture.fbx"};
    auto mesh {MakeRuntimeModelTriangleMesh({}, "Consumed.png")};
    vector<pair<string, vector<uint8_t>>> resources {{"Models/Effective.fofrm", BakerTests::MakeMinimalBakedSprite()}};
    auto description {MakeRuntimeModelDescription(model_path, mesh_path, mesh, "Texture 0 Effective.fofrm\n", {}, nullptr, false, resources)};
    resources.emplace_back(string {mesh_path}, std::move(mesh));
    resources.emplace_back(string {model_path}, std::move(description));
    resources.emplace_back("ModelAnimationInfo.foinfo", MakeUnitTestModelAnimationInfo(model_path));
    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);
    auto model {factory->GetModelMngr()->CreateModel(model_path)};
    REQUIRE(model);
    model->StartMeshGeneration();
    REQUIRE(model->GetMeshTexture(0, 0));
    CHECK(model->GetMeshTexture(0, 0)->MainTex->Size.width > 0);
#endif
}

TEST_CASE("ClientEngineLoadsLargeFofrmModelTextures")
{
#if FO_ENABLE_3D
    constexpr string_view model_path {"Models/LargeTexture.fo3d"};
    constexpr string_view mesh_path {"Models/LargeTexture.fbx"};
    auto mesh {MakeRuntimeModelTriangleMesh()};
    vector<pair<string, vector<uint8_t>>> resources {{"Models/Large.fofrm", BakerTests::MakeMinimalBakedSprite(1024, 1024)}};
    auto description {MakeRuntimeModelDescription(model_path, mesh_path, mesh, "Texture 0 Large.fofrm\n", {}, nullptr, false, resources)};
    resources.emplace_back(string {mesh_path}, std::move(mesh));
    resources.emplace_back(string {model_path}, std::move(description));
    resources.emplace_back("ModelAnimationInfo.foinfo", MakeUnitTestModelAnimationInfo(model_path));
    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);
    auto model {factory->GetModelMngr()->CreateModel(model_path)};
    REQUIRE(model);
    model->StartMeshGeneration();
    auto texture {model->GetMeshTexture(0, 0)};
    REQUIRE(texture);
    CHECK(texture->MainTex->Size.width >= 1026);
    CHECK(texture->MainTex->Size.height >= 1026);
#endif
}

TEST_CASE("ClientEngineRetriesMissingImportedDiffuse")
{
#if FO_ENABLE_3D
    constexpr string_view model_path {"Models/MissingTexture.fo3d"};
    constexpr string_view mesh_path {"Models/MissingTexture.fbx"};
    auto mesh {MakeRuntimeModelTriangleMesh({}, "Missing.png")};
    vector<pair<string, vector<uint8_t>>> bake_resources {{"Models/Missing.png", BakerTests::MakeMinimalBakedSprite()}};
    auto description {MakeRuntimeModelDescription(model_path, mesh_path, mesh, "", {}, nullptr, false, bake_resources)};
    vector<pair<string, vector<uint8_t>>> resources {{string {mesh_path}, std::move(mesh)}, {string {model_path}, std::move(description)}, {"ModelAnimationInfo.foinfo", MakeUnitTestModelAnimationInfo(model_path)}};
    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);
    auto model {factory->GetModelMngr()->CreateModel(model_path)};
    REQUIRE(model);
    REQUIRE_THROWS_WITH(model->StartMeshGeneration(), Catch::Matchers::ContainsSubstring("Model texture could not be loaded"));
    REQUIRE_THROWS_WITH(model->StartMeshGeneration(), Catch::Matchers::ContainsSubstring("Model texture could not be loaded"));
#endif
}

TEST_CASE("ClientEngineLoadsModelMeshBakerOutputThroughRuntimeParser")
{
    constexpr string_view model_path {"Models/RuntimeParserTriangle.obj"};

    BakerTests::TestRig rig {};
    rig.AddSourceFile(model_path, R"(o RuntimeParserTriangle
v 0 0 0
v 1 0 0
v 0 1 0
f 1 2 3
)");

    ModelMeshBaker baker {rig.MakeContext()};
    baker.BakeFiles(rig.GetAllSourceFiles(), model_path);

    auto output_it {rig.Outputs.find(string(model_path))};
    REQUIRE(output_it != rig.Outputs.end());

    auto resources {MakeClientTestResources({{string {model_path}, output_it->second}})};
    REQUIRE(resources.IsFileExists(model_path));

    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, std::move(resources))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);
    CHECK_NOTHROW(factory->GetModelMngr()->PreloadModel(model_path));
}
#endif

#if (FO_ENABLE_3D)
TEST_CASE("ClientEngineRejectsMalformedBakedModelCountsAndBounds")
{
    static_assert(MODEL_DESCRIPTION_SCHEMA_VERSION == 7);

    vector<pair<string, vector<uint8_t>>> malformed_resources {};

    malformed_resources.emplace_back("Models/VertexCountBomb.fbx", MakeRuntimeModelMesh([](data_writer& writer) {
        WriteRuntimeModelBoneHeader(writer, "Root", true);
        writer.write<uint32_t>(std::numeric_limits<uint32_t>::max());
    }));

    malformed_resources.emplace_back("Models/IndexCountBomb.fbx", MakeRuntimeModelMesh([](data_writer& writer) {
        WriteRuntimeModelBoneHeader(writer, "Root", true);
        writer.write<uint32_t>(uint32_t {0});
        writer.write<uint32_t>(std::numeric_limits<uint32_t>::max());
    }));

    malformed_resources.emplace_back("Models/IndexOutOfBounds.fbx", MakeRuntimeModelMesh([](data_writer& writer) {
        WriteRuntimeModelBoneHeader(writer, "Root", true);
        array<Vertex3D, 1> vertices {};
        writer.write<uint32_t>(numeric_cast<uint32_t>(vertices.size()));
        writer.write_object_array(const_span<Vertex3D> {vertices});
        array<vindex_t, 1> indices {vindex_t {1}};
        writer.write<uint32_t>(numeric_cast<uint32_t>(indices.size()));
        writer.write_object_array(const_span<vindex_t> {indices});
        writer.write_string({});
        writer.write<uint32_t>(uint32_t {1});
        writer.write_string({});
        writer.write<uint32_t>(uint32_t {1});
        writer.write<mat44>(mat44 {1.0f});
        writer.write<uint32_t>(uint32_t {0});
    }));

    malformed_resources.emplace_back("Models/SkinCountBomb.fbx", MakeRuntimeModelMesh([](data_writer& writer) {
        WriteRuntimeModelBoneHeader(writer, "Root", true);
        writer.write<uint32_t>(uint32_t {0});
        writer.write<uint32_t>(uint32_t {0});
        writer.write_string({});
        writer.write<uint32_t>(numeric_cast<uint32_t>(MODEL_MAX_BONES + 1));
    }));

    malformed_resources.emplace_back("Models/SkinOffsetMismatch.fbx", MakeRuntimeModelMesh([](data_writer& writer) {
        WriteRuntimeModelBoneHeader(writer, "Root", true);
        writer.write<uint32_t>(uint32_t {0});
        writer.write<uint32_t>(uint32_t {0});
        writer.write_string({});
        writer.write<uint32_t>(uint32_t {1});
        writer.write_string({});
        writer.write<uint32_t>(uint32_t {0});
    }));

    Vertex3D valid_skin_vertex {};
    valid_skin_vertex.BlendWeights[0] = 1.0f;

    Vertex3D non_finite_skin_weight {valid_skin_vertex};
    non_finite_skin_weight.BlendWeights[0] = std::numeric_limits<float32_t>::quiet_NaN();
    malformed_resources.emplace_back("Models/NonFiniteSkinWeight.fbx", MakeRuntimeModelMeshWithVertex(non_finite_skin_weight));

    Vertex3D out_of_range_skin_weight {valid_skin_vertex};
    out_of_range_skin_weight.BlendWeights[0] = -0.25f;
    malformed_resources.emplace_back("Models/OutOfRangeSkinWeight.fbx", MakeRuntimeModelMeshWithVertex(out_of_range_skin_weight));

    Vertex3D non_finite_skin_index {valid_skin_vertex};
    non_finite_skin_index.BlendIndices[0] = std::numeric_limits<float32_t>::infinity();
    malformed_resources.emplace_back("Models/NonFiniteSkinIndex.fbx", MakeRuntimeModelMeshWithVertex(non_finite_skin_index));

    Vertex3D non_integral_skin_index {valid_skin_vertex};
    non_integral_skin_index.BlendIndices[0] = 0.5f;
    malformed_resources.emplace_back("Models/NonIntegralSkinIndex.fbx", MakeRuntimeModelMeshWithVertex(non_integral_skin_index));

    Vertex3D out_of_range_skin_index {valid_skin_vertex};
    out_of_range_skin_index.BlendIndices[0] = 1.0f;
    malformed_resources.emplace_back("Models/OutOfRangeSkinIndex.fbx", MakeRuntimeModelMeshWithVertex(out_of_range_skin_index));

    Vertex3D invalid_skin_weight_sum {valid_skin_vertex};
    invalid_skin_weight_sum.BlendWeights[0] = 0.5f;
    malformed_resources.emplace_back("Models/InvalidSkinWeightSum.fbx", MakeRuntimeModelMeshWithVertex(invalid_skin_weight_sum));

    malformed_resources.emplace_back("Models/ChildCountBomb.fbx", MakeRuntimeModelMesh([](data_writer& writer) {
        WriteRuntimeModelBoneHeader(writer, "Root", false);
        writer.write<uint32_t>(std::numeric_limits<uint32_t>::max());
    }));

    malformed_resources.emplace_back("Models/HierarchyDepthBomb.fbx", MakeRuntimeModelMesh([](data_writer& writer) {
        for (uint32_t depth {0}; depth <= MODEL_MESH_MAX_HIERARCHY_DEPTH; depth++) {
            WriteRuntimeModelBoneHeader(writer, "Bone", false);
            writer.write<uint32_t>(depth < MODEL_MESH_MAX_HIERARCHY_DEPTH ? uint32_t {1} : uint32_t {0});
        }
    }));

    {
        vector<uint8_t> data {};
        data_writer writer {data};
        writer.write_bytes({MODEL_DESCRIPTION_MAGIC.data(), MODEL_DESCRIPTION_MAGIC.size()});
        writer.write<uint16_t>(numeric_cast<uint16_t>(MODEL_DESCRIPTION_SCHEMA_VERSION + 1));
        writer.write<uint16_t>(MODEL_DESCRIPTION_SUPPORTED_FLAGS);
        malformed_resources.emplace_back("Models/DescriptionUnknownSchema.fo3d", std::move(data));
    }

    {
        vector<uint8_t> data {};
        data_writer writer {data};
        writer.write_bytes({MODEL_DESCRIPTION_MAGIC.data(), MODEL_DESCRIPTION_MAGIC.size()});
        writer.write<uint16_t>(MODEL_DESCRIPTION_SCHEMA_VERSION);
        writer.write<uint16_t>(MODEL_DESCRIPTION_SUPPORTED_FLAGS);
        writer.write<uint32_t>(std::numeric_limits<uint32_t>::max());
        malformed_resources.emplace_back("Models/DescriptionStringBomb.fo3d", std::move(data));
    }

    {
        vector<uint8_t> data {};
        data_writer writer {data};
        WriteRuntimeModelDescriptionPrefix(writer);
        WriteRuntimeModelDescriptionLink(writer);
        writer.write<uint32_t>(std::numeric_limits<uint32_t>::max());
        malformed_resources.emplace_back("Models/DescriptionLinksBomb.fo3d", std::move(data));
    }

    {
        vector<uint8_t> data {};
        data_writer writer {data};
        WriteRuntimeModelDescriptionPrefix(writer);
        WriteRuntimeModelDescriptionLinkPrefix(writer);
        writer.write<uint32_t>(std::numeric_limits<uint32_t>::max());
        malformed_resources.emplace_back("Models/DescriptionNestedCountBomb.fo3d", std::move(data));
    }

    {
        vector<uint8_t> data {};
        data_writer writer {data};
        WriteRuntimeModelDescriptionPrefix(writer);
        WriteRuntimeModelDescriptionLinkPrefix(writer);
        writer.write<uint32_t>(uint32_t {0});
        writer.write<uint32_t>(uint32_t {0});
        writer.write<uint32_t>(uint32_t {0});
        writer.write<uint32_t>(uint32_t {0});
        writer.write<uint32_t>(uint32_t {0});
        writer.write<uint8_t>(uint8_t {1});
        malformed_resources.emplace_back("Models/DescriptionGeometryFlagMismatch.fo3d", std::move(data));
    }

    {
        vector<uint8_t> data {};
        data_writer writer {data};
        WriteRuntimeModelDescriptionPrefix(writer);
        WriteRuntimeModelDescriptionLinkPrefix(writer);
        writer.write<uint32_t>(uint32_t {0});
        writer.write<uint32_t>(uint32_t {0});
        writer.write<uint32_t>(uint32_t {0});
        writer.write<uint32_t>(uint32_t {0});
        writer.write<uint32_t>(uint32_t {0});
        writer.write<uint8_t>(uint8_t {2});
        malformed_resources.emplace_back("Models/DescriptionGeometryFlagOutOfRange.fo3d", std::move(data));
    }

    // Rotation and driven bones follow ten lists that stay empty here
    auto add_procedural_bones {[&malformed_resources](string_view path, const function<void(data_writer&)>& write_bones) {
        vector<uint8_t> data {};
        data_writer writer {data};
        WriteRuntimeModelDescriptionPrefix(writer);
        WriteRuntimeModelDescriptionLink(writer);

        for (int32_t i {0}; i < 10; i++) {
            writer.write<uint32_t>(uint32_t {0});
        }

        write_bones(writer);
        malformed_resources.emplace_back(path, std::move(data));
    }};

    auto write_driven_bone {[](data_writer& writer, float32_t axis_z, float32_t max_angle) {
        writer.write_string("Root");
        writer.write<float32_t>(0.0f);
        writer.write<float32_t>(0.0f);
        writer.write<float32_t>(axis_z);
        writer.write<float32_t>(max_angle);
    }};

    add_procedural_bones("Models/DescriptionRotationBonesBomb.fo3d", [](data_writer& writer) { //
        writer.write<uint32_t>(std::numeric_limits<uint32_t>::max());
    });
    add_procedural_bones("Models/DescriptionRotationBoneShare.fo3d", [](data_writer& writer) {
        writer.write<uint32_t>(uint32_t {1});
        writer.write_string("Root");
        writer.write<float32_t>(1.5f);
    });
    add_procedural_bones("Models/DescriptionDrivenBoneLimit.fo3d", [&write_driven_bone](data_writer& writer) {
        writer.write<uint32_t>(uint32_t {0});
        writer.write<uint32_t>(uint32_t {1});
        write_driven_bone(writer, 1.0f, 181.0f);
    });
    add_procedural_bones("Models/DescriptionDrivenBoneAxis.fo3d", [&write_driven_bone](data_writer& writer) {
        writer.write<uint32_t>(uint32_t {0});
        writer.write<uint32_t>(uint32_t {1});
        write_driven_bone(writer, 2.0f, 30.0f);
    });
    add_procedural_bones("Models/DescriptionProceduralBonesOverflow.fo3d", [&write_driven_bone](data_writer& writer) {
        writer.write<uint32_t>(uint32_t {0});
        writer.write<uint32_t>(numeric_cast<uint32_t>(MODEL_MAX_PROCEDURAL_JOINTS + 1));

        for (size_t i {0}; i <= MODEL_MAX_PROCEDURAL_JOINTS; i++) {
            write_driven_bone(writer, 1.0f, 30.0f);
        }
    });

    array<pair<string_view, string_view>, 24> expected_failures {{
        {"Models/VertexCountBomb.fbx", "vertex count exceeds maximum addressable count"},
        {"Models/IndexCountBomb.fbx", "mesh indices"},
        {"Models/IndexOutOfBounds.fbx", "outside vertex count"},
        {"Models/SkinCountBomb.fbx", "skin bone count exceeds maximum"},
        {"Models/SkinOffsetMismatch.fbx", "skin bone offset count mismatch"},
        {"Models/NonFiniteSkinWeight.fbx", "non-finite skin weight"},
        {"Models/OutOfRangeSkinWeight.fbx", "skin weight outside [0, 1]"},
        {"Models/NonFiniteSkinIndex.fbx", "non-finite skin index"},
        {"Models/NonIntegralSkinIndex.fbx", "non-integral skin index"},
        {"Models/OutOfRangeSkinIndex.fbx", "skin index outside valid range"},
        {"Models/InvalidSkinWeightSum.fbx", "skin-weight sum"},
        {"Models/ChildCountBomb.fbx", "child count exceeds maximum"},
        {"Models/HierarchyDepthBomb.fbx", "hierarchy depth"},
        {"Models/DescriptionUnknownSchema.fo3d", "Unsupported baked model description schema"},
        {"Models/DescriptionStringBomb.fo3d", "String length exceeds remaining buffer"},
        {"Models/DescriptionLinksBomb.fo3d", "links"},
        {"Models/DescriptionNestedCountBomb.fo3d", "disabled meshes"},
        {"Models/DescriptionGeometryFlagMismatch.fo3d", "geometry flag does not match"},
        {"Models/DescriptionGeometryFlagOutOfRange.fo3d", "geometry flag is not 0 or 1"},
        {"Models/DescriptionRotationBonesBomb.fo3d", "rotation bones"},
        {"Models/DescriptionRotationBoneShare.fo3d", "rotation bone has an invalid share"},
        {"Models/DescriptionDrivenBoneLimit.fo3d", "driven bone has an invalid maximum angle"},
        {"Models/DescriptionDrivenBoneAxis.fo3d", "driven bone axis is not normalized"},
        {"Models/DescriptionProceduralBonesOverflow.fo3d", "too many rotation and driven bones"},
    }};

    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(malformed_resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);
    auto model_mngr {factory->GetModelMngr()};

    for (const auto& [model_path, expected_failure] : expected_failures) {
        INFO(model_path);
        CHECK_THROWS_WITH(model_mngr->PreloadModel(model_path), Catch::Matchers::ContainsSubstring(std::string {expected_failure}));
    }
}
#endif

#if (FO_ENABLE_3D)
TEST_CASE("ModelSpriteBoundsFollowEveryStateChangeThatMovesTheEnvelope")
{
    // Pinned differentially against a fresh instance rather than hardcoded rectangles, because the frame is derived
    // through per-instance state that can go stale, and a stale rectangle clips the model with nothing logged
    constexpr string_view model_path {"Models/SkinnedSpriteBounds.fbx"};

    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources({{string {model_path}, MakeSkinnedRuntimeModelMesh()}}))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);
    auto model_mngr {factory->GetModelMngr()};

    struct SpriteBoundsStep
    {
        string_view Name {};
        void (*Apply)(ptr<ModelInstance>) {};
    };

    vector<SpriteBoundsStep> steps {
        {"rest pose", [](ptr<ModelInstance>) {}},
        {"scaled up", [](ptr<ModelInstance> model) { model->SetScale(1.7f, 1.7f, 1.7f); }},
        {"camera tilt", [](ptr<ModelInstance> model) { model->SetRotation(0.4f, 0.0f, 0.25f); }},
        {"turned", [](ptr<ModelInstance> model) { model->SetDir(mdir {120}, false); }},
        {"shadow off", [](ptr<ModelInstance> model) { model->EnableShadow(false); }},
        {"scaled back down", [](ptr<ModelInstance> model) { model->SetScale(0.6f, 0.6f, 0.6f); }},
    };

    // model_path is a constexpr string_view, but passing it by value and by reference odr-uses it, so it
    // has to be captured rather than relied on as a constant expression
    auto make_model {[&model_mngr, model_path]() {
        auto model {model_mngr->CreateModel(model_path)};
        FO_VERIFY_AND_THROW(model, "Skinned test model was not created", model_path);

        model->StartMeshGeneration();
        model->PrepareFrameLayout();
        model->SetupFrame(model->GetDrawSize(), model->GetFramePivot());
        return model;
    }};

    auto measure {[](ptr<ModelInstance> model) -> optional<ModelSpriteBounds> {
        model->PoseSpriteFrame(false);
        return model->GetSpriteBounds();
    }};

    auto same_bounds {[](const ModelSpriteBounds& first, const ModelSpriteBounds& second) { //
        return first.Rect == second.Rect && first.RequiredFrameSize == second.RequiredFrameSize && first.Pivot == second.Pivot;
    }};

    auto warm_model {make_model()};

    // The hit path on its own: measuring twice without touching anything must reproduce the first answer exactly
    optional<ModelSpriteBounds> first_bounds {measure(warm_model.as_ptr())};
    optional<ModelSpriteBounds> repeated_bounds {measure(warm_model.as_ptr())};

    REQUIRE(first_bounds);
    REQUIRE(repeated_bounds);
    CHECK(same_bounds(*first_bounds, *repeated_bounds));

    // A plain preview requires no seat, and a bad seat must leave the bare model drawable
    CHECK_FALSE(warm_model->SetPreviewRider({}, {}));
    hstring rider_name {client->Hashes.to_hashed_string(model_path)};
    hstring missing_seat {client->Hashes.to_hashed_string("MissingSeat")};
    CHECK_THROWS_WITH(warm_model->SetPreviewRider(rider_name, missing_seat), Catch::Matchers::ContainsSubstring("Model does not declare the requested seat"));
    CHECK_FALSE(warm_model->SetPreviewRider({}, {}));

    optional<ModelSpriteBounds> bare_bounds {measure(warm_model.as_ptr())};
    REQUIRE(bare_bounds);
    CHECK(same_bounds(*first_bounds, *bare_bounds));

    optional<ModelSpriteBounds> previous_bounds {};
    size_t moved_steps {0};

    for (size_t step_index {0}; step_index < steps.size(); step_index++) {
        INFO("step " << step_index << " (" << steps[step_index].Name << ")");

        steps[step_index].Apply(warm_model);
        optional<ModelSpriteBounds> warm_bounds {measure(warm_model.as_ptr())};
        auto cold_model {make_model()};

        for (size_t applied_index {0}; applied_index <= step_index; applied_index++) {
            steps[applied_index].Apply(cold_model);
        }

        optional<ModelSpriteBounds> cold_bounds {measure(cold_model.as_ptr())};

        REQUIRE(warm_bounds);
        REQUIRE(cold_bounds);
        CHECK(same_bounds(*warm_bounds, *cold_bounds));

        if (previous_bounds && !same_bounds(*cold_bounds, *previous_bounds)) {
            moved_steps++;
        }

        previous_bounds = cold_bounds;
    }

    // Guard the guard: a step that leaves the envelope where it was cannot tell a stale cache from a correct one, so
    // the sequence above only tests anything as long as it keeps moving the rectangle
    CHECK(moved_steps + 1 >= steps.size() - 1);
}
#endif

#if (FO_ENABLE_3D)
TEST_CASE("PreviewRiderRaisesTheViewUntilTheSeatIsCleared")
{
    constexpr string_view mesh_path {"Models/PreviewMount.fbx"};
    constexpr string_view model_path {"Models/PreviewMount.fo3d"};
    constexpr string_view description {"Model PreviewMount.fbx\nSeat Limb\nAnim 1 1 PreviewMount.fbx Base\n"};
    auto mesh_blob {MakeSkinnedRuntimeModelMesh()};
    vector<pair<string, vector<uint8_t>>> model_resources {};
    model_resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, MakeUnitTestModelAnimationInfo(model_path));
    model_resources.emplace_back(string {mesh_path}, mesh_blob);
    model_resources.emplace_back(string {model_path}, MakeRuntimeModelDescription(model_path, mesh_path, mesh_blob, {}, {}, nullptr, true, {}, 0.0f, nullptr, description));

    auto settings {MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Geometry.WorldUnitPixels, 32.0f);
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(model_resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);

    auto make_model {[&factory, model_path]() {
        auto model {factory->GetModelMngr()->CreateModel(model_path)};
        FO_VERIFY_AND_THROW(model, "Preview test model was not created", model_path);

        model->StartMeshGeneration();
        (void)model->PlayAnim(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(1), nullptr, 0.0f, ModelAnimFlags::Freeze);
        return model;
    }};

    auto measure_view {[](ptr<ModelInstance> model) -> irect32 {
        model->PrepareFrameLayout();
        model->SetupFrame(model->GetDrawSize(), model->GetFramePivot());
        model->PoseSpriteFrame(false);
        return model->GetViewRect();
    }};

    hstring seat {client->Hashes.to_hashed_string("Limb")};
    hstring rider_name {client->Hashes.to_hashed_string(mesh_path)};
    auto preview {make_model()};
    irect32 bare_view {measure_view(preview.as_ptr())};
    REQUIRE(bare_view.height > 0);

    // The rider stands taller than the authored envelope of the mount, so only a combined view can reach its head
    auto rider {preview->SetPreviewRider(rider_name, seat)};
    REQUIRE(rider);
    irect32 mounted_view {measure_view(preview.as_ptr())};
    CHECK(mounted_view.y < bare_view.y);
    CHECK(mounted_view.y + mounted_view.height >= bare_view.y + bare_view.height);
    CHECK(mounted_view.x <= bare_view.x);
    CHECK(mounted_view.x + mounted_view.width >= bare_view.x + bare_view.width);
    CHECK(preview->SetPreviewRider(rider_name, seat) == rider);

    // A rider mounted in the world leaves the view rectangle of its carrier alone
    auto world_model {make_model()};
    (void)world_model->MountModel(rider_name, seat);
    CHECK(measure_view(world_model.as_ptr()) == bare_view);

    CHECK_FALSE(preview->SetPreviewRider({}, {}));
    CHECK(measure_view(preview.as_ptr()) == bare_view);
}
#endif

#if (FO_ENABLE_3D)
TEST_CASE("MountedRiderReservesItsAttachmentsForThePlayingClipOnly")
{
    // The attachment bone rests away from where the only clip keeps it, so the envelope of the link is wider than the clip box
    constexpr string_view mesh_path {"Models/MountedAttachment.fbx"};
    constexpr string_view attached_path {"Models/MountedAttachmentItem.fbx"};
    constexpr string_view model_path {"Models/MountedAttachment.fo3d"};
    constexpr string_view description {"Model MountedAttachment.fbx\nSeat Limb\nLayer 3\nValue 1 Attach MountedAttachmentItem.fbx Link Limb MoveX 2\nAnim 1 1 MountedAttachment.fbx Base\n"};
    auto mesh_blob {MakeSkinnedRuntimeModelMesh()};
    auto attached_blob {MakeSkinnedRuntimeModelMesh()};
    vector<pair<string, vector<uint8_t>>> model_resources {};
    model_resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, MakeUnitTestModelAnimationInfo(model_path));
    model_resources.emplace_back(string {mesh_path}, mesh_blob);
    model_resources.emplace_back(string {attached_path}, attached_blob);
    model_resources.emplace_back(string {model_path}, MakeRuntimeModelDescription(model_path, mesh_path, mesh_blob, {}, attached_path, &attached_blob, true, {}, 0.0f, nullptr, description));

    auto settings {MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Geometry.WorldUnitPixels, 64.0f);
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(model_resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);

    auto play {[](ptr<ModelInstance> model, bool with_attachment) {
        int32_t layers[MODEL_LAYERS_COUNT] {};
        layers[3] = with_attachment ? 1 : 0;
        (void)model->PlayAnim(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(1), layers, 0.0f, ModelAnimFlags::Freeze);
    }};

    auto make_model {[&factory, &play, model_path](bool with_attachment) {
        auto model {factory->GetModelMngr()->CreateModel(model_path)};
        FO_VERIFY_AND_THROW(model, "Mounted attachment test model was not created", model_path);

        model->StartMeshGeneration();
        play(model.as_ptr(), with_attachment);
        return model;
    }};

    // The frame is required for a posed model, when the rider's place on the seat is known
    auto measure_frame {[](ptr<ModelInstance> model) -> isize32 {
        model->PrepareFrameLayout();
        model->SetupFrame(model->GetDrawSize(), model->GetFramePivot());
        model->PoseSpriteFrame(false);

        optional<ModelSpriteBounds> bounds {model->GetSpriteBounds()};
        FO_VERIFY_AND_THROW(bounds, "Mounted attachment test model has no sprite bounds");

        return bounds->RequiredFrameSize;
    }};

    auto bare {make_model(false)};
    auto alone {make_model(true)};
    isize32 bare_frame {measure_frame(bare.as_ptr())};
    isize32 alone_frame {measure_frame(alone.as_ptr())};
    REQUIRE(alone_frame.width > bare_frame.width);

    // The clip keeps the seat of an equal model at its root, so the rider needs exactly the frame it needs on its own
    auto mount {make_model(false)};
    auto rider {mount->MountModel(client->Hashes.to_hashed_string(model_path), client->Hashes.to_hashed_string("Limb"))};
    play(rider, true);
    CHECK(measure_frame(mount.as_ptr()) == alone_frame);
}
#endif

#if (FO_ENABLE_3D)
TEST_CASE("ModelSpriteBoundsGrowWithTheShadowBlurAndTheBlurredShadowDraws")
{
    // A blurred shadow spreads past the hard silhouette, so the sprite crop must reserve the blur margin or the fade
    // is cut at the frame edge; a disabled shadow reserves nothing
    constexpr string_view mesh_path {"Models/BlurredShadow.fbx"};
    constexpr string_view model_path {"Models/BlurredShadow.fo3d"};
    // The default model effect gains its shadow pass, so the mask draw has a pass to submit alone
    constexpr string_view shadow_effect {"[Effect]\nPasses = 2\nShadowPass = 1\n"};
    constexpr string_view effect_info {"[EffectInfo]\n"};

    auto mesh_blob {MakeSkinnedRuntimeModelMesh()};
    vector<pair<string, vector<uint8_t>>> model_resources {};
    model_resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, MakeUnitTestModelAnimationInfo(model_path));
    model_resources.emplace_back(string {mesh_path}, mesh_blob);
    model_resources.emplace_back(string {model_path}, MakeRuntimeModelDescription(model_path, mesh_path, mesh_blob));
    model_resources.emplace_back(string {"Effects/3D_Skinned.fofx"}, vector<uint8_t> {shadow_effect.begin(), shadow_effect.end()});
    model_resources.emplace_back(string {"Effects/3D_Skinned.fofx-2-info"}, vector<uint8_t> {effect_info.begin(), effect_info.end()});

    auto settings {MakeClientTestSettings()};

    // model_path is a constexpr string_view, but a verification message binds it by reference, so it is captured
    auto make_model {[model_path](ptr<ModelSpriteFactory> factory) -> shared_ptr<ModelInstance> {
        auto model {factory->GetModelMngr()->CreateModel(model_path)};
        FO_VERIFY_AND_THROW(model, "Skinned test model was not created", model_path);

        model->StartMeshGeneration();
        model->PrepareFrameLayout();
        model->SetupFrame(model->GetDrawSize(), model->GetFramePivot());
        return model;
    }};

    auto measure {[](ptr<ModelInstance> model) -> optional<ModelSpriteBounds> {
        model->PoseSpriteFrame(false);
        return model->GetSpriteBounds();
    }};

    // A crop is frame-relative and the blurred frame starts further out too, so crops compare from the root
    auto left_of {[](const ModelSpriteBounds& bounds) { return bounds.Rect.x - bounds.Pivot.x; }};
    auto right_of {[](const ModelSpriteBounds& bounds) { return bounds.Rect.x + bounds.Rect.width - bounds.Pivot.x; }};
    auto top_of {[](const ModelSpriteBounds& bounds) { return bounds.Rect.y - bounds.Pivot.y; }};
    auto bottom_of {[](const ModelSpriteBounds& bounds) { return bounds.Rect.y + bounds.Rect.height - bounds.Pivot.y; }};

    optional<ModelSpriteBounds> hard_bounds {};
    optional<ModelSpriteBounds> shadowless_bounds {};

    {
        auto client {MakeClientEngine(settings, MakeClientTestResources(model_resources))};
        auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
        auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
        REQUIRE(factory);
        auto model {make_model(factory)};

        CHECK(model->GetShadowBlur() == 0.0f);
        hard_bounds = measure(model.as_ptr());

        model->EnableShadow(false);
        CHECK(model->GetShadowBlur() == 0.0f);
        shadowless_bounds = measure(model.as_ptr());
    }

    REQUIRE(hard_bounds);
    REQUIRE(shadowless_bounds);

    constexpr float32_t blur {6.0f};
    BakerTests::OverrideSetting(settings.Model.ShadowBlur, blur);

    // The project-wide switch reserves nothing for the shadow either, blur margin included
    {
        BakerTests::OverrideSetting(settings.Model.DisableShadows, true);
        auto client {MakeClientEngine(settings, MakeClientTestResources(model_resources))};
        auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
        auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
        REQUIRE(factory);
        auto model {make_model(factory)};

        CHECK(model->GetShadowBlur() == 0.0f);
        optional<ModelSpriteBounds> disabled_bounds {measure(model.as_ptr())};
        REQUIRE(disabled_bounds);
        CHECK_FALSE(disabled_bounds->EnvelopeId.ShadowEnabled);
        CHECK(disabled_bounds->Rect == shadowless_bounds->Rect);
        CHECK(disabled_bounds->RequiredFrameSize == shadowless_bounds->RequiredFrameSize);
        CHECK(disabled_bounds->Pivot == shadowless_bounds->Pivot);
    }

    BakerTests::OverrideSetting(settings.Model.DisableShadows, false);
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(model_resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);
    auto model {make_model(factory)};

    CHECK(model->GetShadowBlur() == blur);
    optional<ModelSpriteBounds> blurred_bounds {measure(model.as_ptr())};
    REQUIRE(blurred_bounds);

    // The shadow keeps the body's x range, so measured from the root both side edges of the crop move out by the
    // blur margin, give or take the guard and the integer rounding of the frame
    int32_t margin {iround<int32_t>(blur * MODEL_SHADOW_BLUR_MARGIN_FACTOR)};
    constexpr int32_t rounding {2};

    INFO("hard rect " << hard_bounds->Rect.x << "," << hard_bounds->Rect.y << " " << hard_bounds->Rect.width << "x" << hard_bounds->Rect.height << " frame " << hard_bounds->RequiredFrameSize.width << "x" << hard_bounds->RequiredFrameSize.height << " pivot " << hard_bounds->Pivot.x << "," << hard_bounds->Pivot.y);
    INFO("blurred rect " << blurred_bounds->Rect.x << "," << blurred_bounds->Rect.y << " " << blurred_bounds->Rect.width << "x" << blurred_bounds->Rect.height << " frame " << blurred_bounds->RequiredFrameSize.width << "x" << blurred_bounds->RequiredFrameSize.height << " pivot " << blurred_bounds->Pivot.x << "," << blurred_bounds->Pivot.y);
    CHECK(left_of(*hard_bounds) - left_of(*blurred_bounds) <= margin + rounding);
    CHECK(left_of(*hard_bounds) - left_of(*blurred_bounds) >= margin - rounding);
    CHECK(right_of(*blurred_bounds) - right_of(*hard_bounds) <= margin + rounding);
    CHECK(right_of(*blurred_bounds) - right_of(*hard_bounds) >= margin - rounding);

    // The test mesh reaches below the ground, so the body and not the shadow bounds the top and bottom edges
    CHECK(top_of(*blurred_bounds) == top_of(*hard_bounds));
    CHECK(bottom_of(*blurred_bounds) == bottom_of(*hard_bounds));
    CHECK(blurred_bounds->RequiredFrameSize.width >= hard_bounds->RequiredFrameSize.width);
    CHECK(blurred_bounds->RequiredFrameSize.height >= hard_bounds->RequiredFrameSize.height);

    // The blur is not a reason to grow anything once the shadow is off
    model->EnableShadow(false);
    CHECK(model->GetShadowBlur() == 0.0f);
    optional<ModelSpriteBounds> blurred_shadowless_bounds {measure(model.as_ptr())};
    REQUIRE(blurred_shadowless_bounds);
    CHECK(blurred_shadowless_bounds->Rect == shadowless_bounds->Rect);
    CHECK(blurred_shadowless_bounds->RequiredFrameSize == shadowless_bounds->RequiredFrameSize);
    CHECK(blurred_shadowless_bounds->Pivot == shadowless_bounds->Pivot);
    CHECK(shadowless_bounds->Rect.width < blurred_bounds->Rect.width);
    model->EnableShadow(true);

    // The sprite path runs the whole soft pipeline: a downscaled mask, the blurred composite and the body
    shared_ptr<Sprite> sprite {client->ResMngr.LoadSprite(client->Hashes.to_hashed_string(model_path), AtlasType::MapSprites, true)};
    auto model_spr {sprite.dyn_cast<ModelSprite>()};
    REQUIRE(static_cast<bool>(model_spr));
    REQUIRE(model_spr->Update());
    REQUIRE_NOTHROW(model_spr->DrawToAtlas());

    // A draw cannot both drop the shadow passes and request only them
    nptr<RenderEffect> model_effect {client->EffectMngr.Effects.SkinnedModel};
    REQUIRE(static_cast<bool>(model_effect));
    unique_ptr<RenderDrawBuffer> draw_buf {client->SprMngr.GetRender().CreateDrawBuffer(false)};
    model_effect->DisableShadow = true;
    model_effect->ShadowPassesOnly = true;
    REQUIRE_THROWS(model_effect->DrawBuffer(draw_buf));
    model_effect->ShadowPassesOnly = false;
    REQUIRE_NOTHROW(model_effect->DrawBuffer(draw_buf));
}
#endif

TEST_CASE("SpriteManagerTextureCopiesSubmitOneQuadPerCopy")
{
    // Rendered frames reach their atlas place as one batch of quads, so every copy must map its own source region to
    // its own target rect in one draw
    auto settings {MakeClientTestSettings()};
    auto client {ClientEngineTests::MakeClientEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    constexpr isize32 TEXTURE_SIZE {32, 24};
    unique_ptr<RenderTexture> texture {client->SprMngr.GetRender().CreateTexture(TEXTURE_SIZE, true, true)};
    ptr<const RenderTexture> texture_ptr {texture.as_nptr()};
    RecordingQuadEffect effect {};
    isize32 target {client->SprMngr.GetScreenSize()};

    // The regions a submitted quad maps, read from its corners in the order top-left, bottom-left, bottom-right; the
    // texture coordinates come back in texels
    auto quad_of {[&effect](size_t draw, size_t quad) -> TextureCopy {
        REQUIRE(draw < effect.Draws.size());
        const RecordedQuadDraw& recorded {effect.Draws[draw]};
        REQUIRE((quad + 1) * 4 <= recorded.Vertices.size());

        float32_t texel_width {numeric_cast<float32_t>(TEXTURE_SIZE.width)};
        float32_t texel_height {numeric_cast<float32_t>(TEXTURE_SIZE.height)};
        const Vertex2D& top_left {recorded.Vertices[quad * 4]};
        const Vertex2D& bottom_left {recorded.Vertices[quad * 4 + 1]};
        const Vertex2D& bottom_right {recorded.Vertices[quad * 4 + 2]};
        return {
            .From = {top_left.TexU * texel_width, top_left.TexV * texel_height, (bottom_right.TexU - top_left.TexU) * texel_width, (bottom_left.TexV - top_left.TexV) * texel_height},
            .To = {iround<int32_t>(top_left.PosX), iround<int32_t>(top_left.PosY), iround<int32_t>(bottom_right.PosX - top_left.PosX), iround<int32_t>(bottom_left.PosY - top_left.PosY)},
        };
    }};

    SECTION("Regions map one to one and an empty one covers the whole source or target")
    {
        array<TextureCopy, 3> copies {
            TextureCopy {.From = {1.0f, 2.0f, 4.0f, 3.0f}, .To = {10, 20, 4, 3}},
            TextureCopy {},
            TextureCopy {.From = {16.0f, 0.0f, 8.0f, 24.0f}, .To = {-2, 30, 2, 6}},
        };
        array<TextureCopy, 3> resolved {copies[0], TextureCopy {.From = {0.0f, 0.0f, 32.0f, 24.0f}, .To = {0, 0, target.width, target.height}}, copies[2]};

        client->SprMngr.DrawTextureCopies(texture_ptr, false, copies, &effect);

        REQUIRE(effect.Draws.size() == 1);
        CHECK(effect.Draws[0].MainTexture == texture_ptr);
        CHECK(effect.Draws[0].BlendingDisabled);
        CHECK(effect.Draws[0].Vertices.size() == copies.size() * 4);
        REQUIRE(effect.Draws[0].Indices.size() == copies.size() * 6);

        for (size_t quad {0}; quad < copies.size(); quad++) {
            INFO("copy " << quad);
            CHECK(quad_of(0, quad).From == resolved[quad].From);
            CHECK(quad_of(0, quad).To == resolved[quad].To);

            // Six indices address the four vertices of their own quad
            for (size_t index {0}; index < 6; index++) {
                CHECK(numeric_cast<size_t>(effect.Draws[0].Indices[quad * 6 + index]) / 4 == quad);
            }
        }
    }

    SECTION("An atlas place is written by the sprite and the replicated edge of its padding")
    {
        array<TextureCopy, 9> copies {MakeAtlasPlaceCopies({4, 5}, {8, 6}, {16.0f, 12.0f, 16.0f, 12.0f})};

        client->SprMngr.DrawTextureCopies(texture_ptr, false, copies, &effect);

        REQUIRE(effect.Draws.size() == 1);
        CHECK(effect.Draws[0].Vertices.size() == copies.size() * 4);
        CHECK(effect.Draws[0].Indices.size() == copies.size() * 6);

        for (size_t quad {0}; quad < copies.size(); quad++) {
            INFO("copy " << quad);
            CHECK(quad_of(0, quad).From == copies[quad].From);
            CHECK(quad_of(0, quad).To == copies[quad].To);
        }
    }

    SECTION("A single copy keeps its own quad after a batch")
    {
        client->SprMngr.DrawTextureCopies(texture_ptr, false, MakeAtlasPlaceCopies({4, 5}, {8, 6}, {16.0f, 12.0f, 16.0f, 12.0f}), &effect);
        frect32 region_from {2.0f, 3.0f, 6.0f, 5.0f};
        irect32 region_to {7, 9, 6, 5};
        client->SprMngr.DrawTexture(texture_ptr, true, &region_from, &region_to, &effect);
        // An empty batch submits nothing
        client->SprMngr.DrawTextureCopies(texture_ptr, false, {}, &effect);

        REQUIRE(effect.Draws.size() == 2);
        CHECK_FALSE(effect.Draws[1].BlendingDisabled);
        CHECK(effect.Draws[1].Vertices.size() == 4);
        CHECK(effect.Draws[1].Indices == vector<vindex_t> {0, 1, 3, 1, 2, 3});
        CHECK(quad_of(1, 0).From == region_from);
        CHECK(quad_of(1, 0).To == region_to);
        CHECK_FALSE(effect.DisableBlending);
    }
}

TEST_CASE("SpriteManagerDrawsAnUnblendedSpriteAndRestoresItsEffect")
{
    // A target that a consumer blends itself needs the sprite's own alpha, so the sprite replaces the target's pixels instead of blending over them
    auto settings {MakeClientTestSettings()};
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back("DepthSprite.png", BakerTests::MakeMinimalBakedSprite(8, 8));
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto sprite {client->ResMngr.LoadSprite(client->Hashes.to_hashed_string("DepthSprite.png"), AtlasType::MapSprites)};
    REQUIRE(sprite);
    RecordingQuadEffect effect {};
    sprite->SetDrawEffect(&effect);

    client->SprMngr.DrawSpriteSizeUnblended(sprite.get(), {10, 20}, {32, 32}, Color::Neutral);

    REQUIRE(effect.Draws.size() == 1);
    CHECK(effect.Draws[0].BlendingDisabled);
    CHECK(effect.Draws[0].CustomTexture == sprite->GetBatchTexture());

    // The quad is the sprite fitted into the requested size
    REQUIRE(effect.Draws[0].Vertices.size() == 4);
    CHECK(iround<int32_t>(effect.Draws[0].Vertices[1].PosX) == 10);
    CHECK(iround<int32_t>(effect.Draws[0].Vertices[1].PosY) == 20);
    CHECK(iround<int32_t>(effect.Draws[0].Vertices[2].PosX) == 42);
    CHECK(iround<int32_t>(effect.Draws[0].Vertices[0].PosY) == 52);
    CHECK_FALSE(effect.DisableBlending);

    // A sprite queued earlier through the same effect keeps its blending instead of joining the unblended batch
    effect.Draws.clear();
    client->SprMngr.DrawSpriteSize(sprite.get(), {0, 0}, {8, 8}, true, false, Color::Neutral);
    client->SprMngr.DrawSpriteSizeUnblended(sprite.get(), {10, 20}, {32, 32}, Color::Neutral);

    REQUIRE(effect.Draws.size() == 2);
    CHECK_FALSE(effect.Draws[0].BlendingDisabled);
    CHECK(effect.Draws[0].Vertices.size() == 4);
    CHECK(effect.Draws[1].BlendingDisabled);
    CHECK(effect.Draws[1].Vertices.size() == 4);
    CHECK_FALSE(effect.DisableBlending);
}

#if (FO_ENABLE_3D)
TEST_CASE("ModelDefaultLinkDisablesItsOwnMeshes")
{
    // Baked model and animation bounds are calculated with the default link's disabled meshes excluded, so the
    // runtime model state must agree with the geometry the bake budgeted for
    constexpr string_view MESH_PATH {"Models/DefaultLinkDisabled.fbx"};
    constexpr string_view MODEL_PATH {"Models/DefaultLinkDisabled.fo3d"};

    // Far outside the declared bounds; the test is about applying the authored disable state, not measuring vertices
    vector<uint8_t> mesh_blob {MakeRuntimeModelTriangleMesh(vec3 {12.0f, 12.0f, 0.0f})};

    vector<pair<string, vector<uint8_t>>> model_resources {};
    model_resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, MakeUnitTestModelAnimationInfo(MODEL_PATH));
    model_resources.emplace_back(string {MESH_PATH}, mesh_blob);
    model_resources.emplace_back(string {MODEL_PATH}, MakeRuntimeModelDescription(MODEL_PATH, MESH_PATH, mesh_blob, "DisableMesh All\n"));

    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(model_resources)))};

    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);

    auto model_mngr {factory->GetModelMngr()};

    REQUIRE_NOTHROW(model_mngr->PreloadModel(MODEL_PATH));

    auto model {model_mngr->CreateModel(MODEL_PATH)};
    REQUIRE(static_cast<bool>(model));

    // Creation leaves the root layout pending: _parent is assigned only after CreateModel returns, and an
    // attachment laid out as a root measures the joint it hangs from plus its shadow, past any frame it can hold
    CHECK(model->GetDrawSize() == isize32 {4, 4});

    model->StartMeshGeneration();
    model->PrepareFrameLayout();

    // Guard the fixture: the layout must come from the declared +/-1 bounds, or the far triangle is already
    // inside the frame and the check below would pass without proving anything
    isize32 layout_size {model->GetDrawSize()};
    int32_t bounds_span_limit {iround<int32_t>(6.0f * client->Settings->Geometry.WorldUnitPixels)};
    REQUIRE(layout_size.width <= bounds_span_limit);
    REQUIRE(layout_size.height <= bounds_span_limit);

    model->SetupFrame(layout_size, model->GetFramePivot());
    model->PoseSpriteFrame(true);

    auto bounds {model->GetSpriteBounds()};
    REQUIRE(bounds);
    CHECK(bounds->RequiredFrameSize == layout_size);
}
#endif

#if (FO_ENABLE_3D)
TEST_CASE("ModelSpriteBoundsUseBakedBoundsForTheActiveGeometryLink")
{
    constexpr string_view BASE_MESH_PATH {"Models/BakedLinkBase.fbx"};
    constexpr string_view LINK_MESH_PATH {"Models/BakedLinkEquipment.fbx"};
    constexpr string_view MODEL_PATH {"Models/BakedLink.fo3d"};
    vector<uint8_t> base_mesh_blob {MakeSkinnedRuntimeModelMesh()};
    vector<uint8_t> link_mesh_blob {MakeSkinnedRuntimeModelMesh()};
    vector<uint8_t> model_blob {MakeRuntimeModelDescription(MODEL_PATH, BASE_MESH_PATH, base_mesh_blob, "Layer 3\n Value 1 Attach BakedLinkEquipment.fbx MoveX 3\n", LINK_MESH_PATH, &link_mesh_blob, true)};
    vector<pair<string, vector<uint8_t>>> model_resources {};
    model_resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, MakeUnitTestModelAnimationInfo(MODEL_PATH));
    model_resources.emplace_back(string {BASE_MESH_PATH}, base_mesh_blob);
    model_resources.emplace_back(string {LINK_MESH_PATH}, link_mesh_blob);
    model_resources.emplace_back(string {MODEL_PATH}, std::move(model_blob));

    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(model_resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);
    auto model {factory->GetModelMngr()->CreateModel(MODEL_PATH)};
    REQUIRE(static_cast<bool>(model));

    model->StartMeshGeneration();
    model->PrepareFrameLayout();
    isize32 base_size {model->GetDrawSize()};
    array<int32_t, MODEL_LAYERS_COUNT> layers {};
    layers[3] = 1;
    REQUIRE(model->PlayAnim(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(1), layers.data(), 0.0f, ModelAnimFlags::None));
    isize32 equipped_size {model->GetDrawSize()};
    CHECK(equipped_size.width > base_size.width);

    model->SetupFrame(equipped_size, model->GetFramePivot());
    model->PoseSpriteFrame(true);
    optional<ModelSpriteBounds> bounds {model->GetSpriteBounds()};
    REQUIRE(bounds);
    CHECK(bounds->RequiredFrameSize == equipped_size);

    layers[3] = 0;
    REQUIRE(model->PlayAnim(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(1), layers.data(), 0.0f, ModelAnimFlags::None));
    isize32 unequipped_size {model->GetDrawSize()};
    CHECK(unequipped_size.width < equipped_size.width);
    CHECK(unequipped_size.height < equipped_size.height);
}
#endif

#if (FO_ENABLE_3D)
TEST_CASE("BoneMapAnchorPreservesTheCarrierAndModelDepth")
{
    constexpr string_view MESH_PATH {"Models/BoneAnchor.fbx"};
    constexpr string_view MODEL_PATH {"Models/RuntimeInstance.fo3d"};
    constexpr string_view DESCRIPTION {"Model BoneAnchor.fbx\nScale 1.25\nAnim 1 1 BoneAnchor.fbx Base\n"};
    auto mesh {MakeRuntimeModelTriangleMesh()};
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, MakeUnitTestModelAnimationInfo(MODEL_PATH));
    resources.emplace_back(string {MESH_PATH}, mesh);
    resources.emplace_back(string {MODEL_PATH}, MakeRuntimeModelDescription(MODEL_PATH, MESH_PATH, mesh, {}, {}, nullptr, false, {}, 0.0f, nullptr, DESCRIPTION));
    resources.emplace_back("AnchorSprite.png", BakerTests::MakeMinimalBakedSprite(8, 8));
    auto settings {MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Geometry.WorldUnitPixels, 32.0f);
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    ProtoMap proto {client->Hashes.to_hashed_string("BoneAnchorMap"), client->GetPropertyRegistrar(MapView::ENTITY_TYPE_NAME)};
    proto.SetSize(msize {16, 16});
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, make_ptr(&proto), isize32 {320, 200}, nullptr)};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();
    map->InstantScrollTo(mpos {8, 8});
    auto cr {map->AddMapperCritter(client->Hashes.to_hashed_string("UnitTestModelCritter"), mpos {8, 8}, mdir {int16_t {180}}, nullptr)};
    REQUIRE(cr->IsMapSpriteValid());
    auto model {cr->GetModel()};
    REQUIRE(model);
    cr->SetHexOffset(ipos16 {13, -7});
    cr->RefreshOffs();
    model->SetupFrame(isize32 {128, 128}, ipos32 {64, 96});
    hstring bone {client->Hashes.to_hashed_string(MESH_PATH)};
    float32_t angle {GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT};

    SECTION("AHolderReconstructsThePhysicalPointAtEachElevationAndFacing")
    {
        MapSpriteHolder holder {};
        holder.SprId = client->AnimLoad(client->Hashes.to_hashed_string("AnchorSprite.png"), AtlasType::MapSprites);
        holder.Hex = cr->GetHex();
        REQUIRE(holder.SprId != 0);
        auto stop_holder {scope_exit([&holder]() noexcept { holder.StopDraw(); })};
        vec3 local {0.7f, 0.4f, 0.3f};

        for (int16_t elevation : {int16_t {0}, int16_t {18}, int16_t {-12}}) {
            cr->SetElevation(elevation);
            cr->RefreshSprite();

            for (int16_t direction : {int16_t {180}, int16_t {90}, int16_t {0}}) {
                model->SetDir(mdir {direction}, false);
                model->PoseSpriteFrame(false);
                float32_t yaw {numeric_cast<float32_t>(180 - direction) * DEG_TO_RAD_FLOAT};
                vec3 local_world {
                    (std::cos(yaw) * local.x + std::sin(yaw) * local.z) * 40.0f,
                    local.y * 40.0f,
                    (-std::sin(yaw) * local.x + std::cos(yaw) * local.z) * 40.0f,
                };
                ipos32 sprite_offset {cr->GetSpriteOffset()};
                ipos32 center {GameSettings::MAP_HEX_WIDTH / 2, GameSettings::MAP_HEX_HEIGHT / 2};
                vec3 carrier_world {GeometryHelper::GetHexWorldPos(cr->GetHex(), center + sprite_offset, numeric_cast<float32_t>(elevation))};
                vec3 expected {GeometryHelper::ProjectWorldToMap(carrier_world + local_world)};
                ipos32 offset {};
                float32_t depth {0.0f};
                REQUIRE(Client_Critter_GetBoneMapAnchor(cr, bone, local.x, local.y, local.z, offset, depth));
                vec3 local_screen {GeometryHelper::ProjectWorldToMap(local_world)};
                CHECK(offset.x == sprite_offset.x + iround<int32_t>(local_screen.x));
                CHECK(offset.y == sprite_offset.y + iround<int32_t>(local_screen.y) - iround<int32_t>(std::cos(angle) * elevation));
                holder.StopDraw();
                holder.Offset = offset;
                holder.DepthOffset = depth;
                Client_Map_DrawMapSprite(map, &holder);
                REQUIRE(holder.Valid);
                REQUIRE(holder.MSpr);
                CHECK(is_float_equal(holder.MSpr->GetMapRootProjection().z, expected.z));
            }
        }
    }

    SECTION("IndependentSpritesFollowTheSubmittedCarrierDepth")
    {
        cr->RestoreAlpha();
        MapSpriteHolder holder {};
        holder.SprId = client->AnimLoad(client->Hashes.to_hashed_string("AnchorSprite.png"), AtlasType::MapSprites);
        holder.Hex = cr->GetHex();
        REQUIRE(holder.SprId != 0);
        auto stop_holder {scope_exit([&holder]() noexcept { holder.StopDraw(); })};
        vec3 local {0.7f, 0.4f, 0.3f};
        RecordingQuadEffect effect {};

        for (ipos16 movement : {ipos16 {13, -7}, ipos16 {-18, 11}}) {
            cr->SetHexOffset(movement);
            cr->RefreshOffs();

            for (int16_t elevation : {int16_t {0}, int16_t {18}, int16_t {-12}}) {
                cr->SetElevation(elevation);
                cr->RefreshSprite();

                for (int16_t direction : {int16_t {180}, int16_t {90}, int16_t {0}}) {
                    model->SetDir(mdir {direction}, false);
                    model->PoseSpriteFrame(false);

                    client->SprMngr.BeginScene();
                    client->SprMngr.EndScene();

                    ipos32 offset {};
                    float32_t depth {0.0f};
                    REQUIRE(Client_Critter_GetBoneSpriteMapAnchor(cr, bone, local.x, local.y, local.z, offset, depth));

                    ipos32 physical_offset {};
                    float32_t physical_depth {0.0f};
                    REQUIRE(Client_Critter_GetBoneMapAnchor(cr, bone, local.x, local.y, local.z, physical_offset, physical_depth));
                    CHECK(offset == physical_offset);

                    holder.StopDraw();
                    holder.Offset = offset;
                    holder.DepthOffset = depth;
                    Client_Map_DrawMapSprite(map, &holder);
                    REQUIRE(holder.Valid);
                    REQUIRE(holder.MSpr);

                    auto carrier {cr->GetMapSprite()};
                    auto local_point {model->GetBonePos(bone, local)};
                    REQUIRE(local_point);
                    ipos32 field_offset {320, 240};
                    ipos32 root_offset {carrier->GetRootOffset()};
                    MapSpriteList carriers {};
                    auto submitted {carriers.AddSprite(DrawOrderType::Critter, cr->GetHex(), carrier->GetHexOffset(), &field_offset, carrier->GetSprite(), nullptr, carrier->GetPSprOffset(), &root_offset, nullptr, nullptr, nullptr, 0)};
                    submitted->SetElevation(elevation);
                    submitted->SetDepthOffset(carrier->GetDepthOffset());
                    CHECK(submitted->GetSpriteRootOffset() == carrier->GetSpriteRootOffset());

                    effect.Draws.clear();
                    client->SprMngr.DrawSprites(carriers, irect32 {0, 0, 1280, 960}, 0, false, DrawOrderType::Critter, DrawOrderType::Critter, ucolor {255, 255, 255}, &effect);
                    REQUIRE(effect.Draws.size() == 1);

                    vector<Vertex2D> vertices {ReadRecordedLayerQuad(effect.Draws.front())};
                    auto top {std::ranges::min_element(vertices, {}, &Vertex2D::PosY)};
                    auto bottom {std::ranges::max_element(vertices, {}, &Vertex2D::PosY)};
                    REQUIRE(top->PosY < bottom->PosY);

                    // The submitted vertices are the oracle, independent of the anchor helper's projection formula
                    ipos32 point {submitted->GetDrawRootPos() + *local_point};
                    float32_t fraction {(numeric_cast<float32_t>(point.y) - top->PosY) / (bottom->PosY - top->PosY)};
                    float32_t expected_depth {top->PosZ + fraction * (bottom->PosZ - top->PosZ)};
                    CHECK(std::abs(holder.MSpr->GetMapRootProjection().z - expected_depth) < 0.002f);
                    CHECK(std::abs(physical_depth - depth) > 1.0f);
                    CHECK(holder.MSpr->GetDrawRootPos() - *holder.MSpr->GetPHexOffset() == point - field_offset);
                }
            }
        }
    }

    SECTION("HiddenSpritesHaveNoRenderedAnchor")
    {
        cr->RestoreAlpha();
        model->PoseSpriteFrame(false);

        client->SprMngr.BeginScene();
        client->SprMngr.EndScene();

        ipos32 offset {};
        float32_t depth {0.0f};
        REQUIRE(Client_Critter_GetBoneSpriteMapAnchor(cr, bone, 0.0f, 0.0f, 0.0f, offset, depth));

        cr->GetMapSprite()->SetHidden(true);
        offset = ipos32 {123, 456};
        depth = 123.0f;
        CHECK_FALSE(Client_Critter_GetBoneSpriteMapAnchor(cr, bone, 0.0f, 0.0f, 0.0f, offset, depth));
        CHECK(offset == cr->GetSpriteOffset());
        CHECK(depth == 0.0f);
    }

    SECTION("RenderedInvalidAndDetachedPointsLeaveDeterministicOutputs")
    {
        cr->RestoreAlpha();
        model->PoseSpriteFrame(false);

        client->SprMngr.BeginScene();
        client->SprMngr.EndScene();

        ipos32 offset {};
        float32_t depth {0.0f};
        REQUIRE(Client_Critter_GetBoneSpriteMapAnchor(cr, bone, 0.0f, 0.0f, 0.0f, offset, depth));

        offset = ipos32 {123, 456};
        depth = 123.0f;
        CHECK_FALSE(Client_Critter_GetBoneSpriteMapAnchor(cr, client->Hashes.to_hashed_string("MissingBone"), 0.0f, 0.0f, 0.0f, offset, depth));
        CHECK(offset == cr->GetSpriteOffset());
        CHECK(depth == 0.0f);

        for (float32_t invalid : {std::numeric_limits<float32_t>::quiet_NaN(), std::numeric_limits<float32_t>::infinity(), std::numeric_limits<float32_t>::max()}) {
            offset = ipos32 {123, 456};
            depth = 123.0f;
            CHECK_FALSE(Client_Critter_GetBoneSpriteMapAnchor(cr, bone, invalid, 0.0f, 0.0f, offset, depth));
            CHECK(offset == cr->GetSpriteOffset());
            CHECK(depth == 0.0f);
        }

        cr->InvalidateSprite();
        depth = 123.0f;
        CHECK_FALSE(Client_Critter_GetBoneSpriteMapAnchor(cr, bone, 0.0f, 0.0f, 0.0f, offset, depth));
        CHECK(offset == cr->GetSpriteOffset());
        CHECK(depth == 0.0f);

        auto flat {map->AddMapperCritter(client->Hashes.to_hashed_string("UnitTestClientCritter"), mpos {9, 8}, mdir {}, nullptr)};
        depth = 123.0f;
        CHECK_FALSE(Client_Critter_GetBoneSpriteMapAnchor(flat, bone, 0.0f, 0.0f, 0.0f, offset, depth));
        CHECK(offset == flat->GetSpriteOffset());
        CHECK(depth == 0.0f);

        auto off_map {safe_alloc::make_refcounted<CritterView>(client, ident_t {2002}, client->GetProtoCritter(client->Hashes.to_hashed_string("UnitTestClientCritter")), nullptr)};
        auto destroy_off_map {scope_exit([&off_map]() noexcept { safe_call([&off_map] { off_map->DestroySelf(); }); })};
        offset = ipos32 {123, 456};
        depth = 123.0f;
        CHECK_THROWS_AS(Client_Critter_GetBoneSpriteMapAnchor(off_map, bone, 0.0f, 0.0f, 0.0f, offset, depth), ScriptException);
        CHECK(offset == ipos32 {123, 456});
        CHECK(depth == 123.0f);
    }

    SECTION("InvalidAndDetachedPointsLeaveDeterministicOutputs")
    {
        model->PoseSpriteFrame(false);
        ipos32 offset {123, 456};
        float32_t depth {123.0f};
        CHECK_FALSE(Client_Critter_GetBoneMapAnchor(cr, client->Hashes.to_hashed_string("MissingBone"), 0.0f, 0.0f, 0.0f, offset, depth));
        CHECK(offset == cr->GetSpriteOffset());
        CHECK(depth == 0.0f);

        for (float32_t invalid : {std::numeric_limits<float32_t>::quiet_NaN(), std::numeric_limits<float32_t>::infinity()}) {
            offset = ipos32 {123, 456};
            depth = 123.0f;
            CHECK_FALSE(Client_Critter_GetBoneMapAnchor(cr, bone, invalid, 0.0f, 0.0f, offset, depth));
            CHECK(offset == cr->GetSpriteOffset());
            CHECK(depth == 0.0f);
        }

        cr->InvalidateSprite();
        offset = ipos32 {123, 456};
        depth = 123.0f;
        CHECK_FALSE(Client_Critter_GetBoneMapAnchor(cr, bone, 0.0f, 0.0f, 0.0f, offset, depth));
        CHECK(offset == cr->GetSpriteOffset());
        CHECK(depth == 0.0f);

        auto flat {map->AddMapperCritter(client->Hashes.to_hashed_string("UnitTestClientCritter"), mpos {9, 8}, mdir {}, nullptr)};
        depth = 123.0f;
        CHECK_FALSE(Client_Critter_GetBoneMapAnchor(flat, bone, 0.0f, 0.0f, 0.0f, offset, depth));
        CHECK(offset == flat->GetSpriteOffset());
        CHECK(depth == 0.0f);

        auto off_map {safe_alloc::make_refcounted<CritterView>(client, ident_t {2002}, client->GetProtoCritter(client->Hashes.to_hashed_string("UnitTestClientCritter")), nullptr)};
        auto destroy_off_map {scope_exit([&off_map]() noexcept { safe_call([&off_map] { off_map->DestroySelf(); }); })};
        CHECK_THROWS_AS(Client_Critter_GetBoneMapAnchor(off_map, bone, 0.0f, 0.0f, 0.0f, offset, depth), ScriptException);
    }
}

TEST_CASE("ModelBoneDepthKeepsThePosedPoint")
{
    constexpr string_view MESH_PATH {"Models/BoneDepth.fbx"};
    constexpr string_view MODEL_PATH {"Models/BoneDepth.fo3d"};
    constexpr string_view DESCRIPTION {"Model BoneDepth.fbx\nScale 1.25\nAnim 1 1 BoneDepth.fbx Base\n"};
    auto mesh {MakeRuntimeModelTriangleMesh()};
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, MakeUnitTestModelAnimationInfo(MODEL_PATH));
    resources.emplace_back(string {MESH_PATH}, mesh);
    resources.emplace_back(string {MODEL_PATH}, MakeRuntimeModelDescription(MODEL_PATH, MESH_PATH, mesh, {}, {}, nullptr, false, {}, 0.0f, nullptr, DESCRIPTION));
    auto settings {MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Geometry.WorldUnitPixels, 32.0f);
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);
    auto model {factory->GetModelMngr()->CreateModel(MODEL_PATH)};
    REQUIRE(model);
    model->StartMeshGeneration();
    REQUIRE(model->HasAnimation(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(1)));
    ignore_unused(model->PlayAnim(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(1), nullptr, 0.0f, ModelAnimFlags::Freeze));
    CHECK(model->GetStateAnim() == static_cast<CritterStateAnim>(1));
    CHECK(model->GetActionAnim() == static_cast<CritterActionAnim>(1));
    hstring bone {client->Hashes.to_hashed_string(MESH_PATH)};
    float32_t angle {GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT};

    SECTION("OneScreenPointCanHaveDifferentPhysicalDepths")
    {
        model->SetDir(mdir {int16_t {180}}, false);
        model->SetupFrame(isize32 {128, 128}, ipos32 {64, 96});
        model->PoseSpriteFrame(false);
        float32_t near_depth {-1.0f};
        float32_t far_depth {-1.0f};
        auto far {model->GetBonePos(bone, vec3 {}, make_ptr(&far_depth))};
        auto near {model->GetBonePos(bone, vec3 {0.0f, std::sin(angle), std::cos(angle)}, make_ptr(&near_depth))};
        REQUIRE(far);
        REQUIRE(near);
        CHECK(*far == *near);
        CHECK(is_float_equal(far_depth, 0.0f));
        CHECK(is_float_equal(near_depth, 40.0f));
    }

    SECTION("WorldProjectionIsIndependentOfPivot")
    {
        vec3 local {0.7f, 0.4f, 0.3f};

        for (int16_t direction : {int16_t {180}, int16_t {90}, int16_t {0}}) {
            float32_t yaw {numeric_cast<float32_t>(180 - direction) * DEG_TO_RAD_FLOAT};
            vec3 world {
                (std::cos(yaw) * local.x + std::sin(yaw) * local.z) * 40.0f,
                local.y * 40.0f,
                (-std::sin(yaw) * local.x + std::cos(yaw) * local.z) * 40.0f,
            };
            vec3 expected {GeometryHelper::ProjectWorldToMap(world)};

            for (ipos32 pivot : {ipos32 {64, 96}, ipos32 {23, 71}}) {
                model->SetDir(mdir {direction}, false);
                model->SetupFrame(isize32 {128, 128}, pivot);
                model->PoseSpriteFrame(false);
                float32_t depth {-1.0f};
                auto offset {model->GetBonePos(bone, local, make_ptr(&depth))};
                REQUIRE(offset);
                CHECK(offset == model->GetBonePos(bone, local));
                CHECK(offset->x == iround<int32_t>(expected.x));
                CHECK(offset->y == iround<int32_t>(expected.y));
                CHECK(is_float_equal(depth, expected.z));
            }
        }
    }

    SECTION("InvalidPointsClearTheRequestedDepth")
    {
        model->SetupFrame(isize32 {128, 128}, ipos32 {64, 96});
        model->PoseSpriteFrame(false);
        float32_t depth {123.0f};
        CHECK_FALSE(model->GetBonePos(client->Hashes.to_hashed_string("MissingBone"), vec3 {}, make_ptr(&depth)));
        CHECK(depth == 0.0f);

        for (float32_t invalid : {std::numeric_limits<float32_t>::quiet_NaN(), std::numeric_limits<float32_t>::infinity(), std::numeric_limits<float32_t>::max()}) {
            depth = 123.0f;
            CHECK_FALSE(model->GetBonePos(bone, vec3 {invalid, 0.0f, 0.0f}, make_ptr(&depth)));
            CHECK(depth == 0.0f);
        }
    }
}

#if FO_EFFEKSEER_PARTICLES
TEST_CASE("ModelParticleEmitsAtItsBoneBeforeAnotherPose")
{
    constexpr string_view mesh_path {"Models/ImmediateParticle.fbx"};
    constexpr string_view model_path {"Models/ImmediateParticle.fo3d"};
    constexpr string_view particle_path {"Particles/Immediate.efk"};
    constexpr string_view particle_project {R"EFK(<?xml version="1.0" encoding="utf-8"?>
<EffekseerProject>
  <Root>
    <Name>Root</Name>
    <Children>
      <Node>
        <Name>Instant</Name>
        <CommonValues>
          <MaxGeneration>
            <Value>1</Value>
            <Infinite>False</Infinite>
          </MaxGeneration>
          <Life>
            <Min>5</Min>
            <Max>5</Max>
          </Life>
          <Generation>
            <GenerationTime>
              <Min>0</Min>
              <Max>0</Max>
            </GenerationTime>
          </Generation>
        </CommonValues>
        <RendererCommonValues>
          <AlphaBlend>1</AlphaBlend>
          <ZTest>False</ZTest>
          <ZWrite>False</ZWrite>
        </RendererCommonValues>
        <DrawingValues>
          <ColorAll>
            <Fixed>
              <R>255</R>
              <G>255</G>
              <B>255</B>
              <A>255</A>
            </Fixed>
          </ColorAll>
          <Sprite>
            <Billboard>0</Billboard>
          </Sprite>
        </DrawingValues>
        <Children />
      </Node>
    </Children>
  </Root>
  <ToolVersion>1.80.5</ToolVersion>
  <Version>3</Version>
  <StartFrame>0</StartFrame>
  <EndFrame>5</EndFrame>
  <IsLoop>False</IsLoop>
</EffekseerProject>
)EFK"};

    auto project_bytes {const_span<uint8_t> {reinterpret_cast<const uint8_t*>(particle_project.data()), particle_project.size()}};
    EffekseerCompilerOutput particle {CompileEffekseerProject("Particles/Immediate.efkproj", project_bytes)};
    REQUIRE(particle.Dependencies.empty());

    AppendEffekseerBoundsTrailer(particle.Binary, vec3 {-0.5f}, vec3 {0.5f}, 0.75f);

    vector<uint8_t> mesh {MakeSkinnedRuntimeModelMesh()};
    vector<uint8_t> animation_info {};
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back(string {mesh_path}, mesh);
    resources.emplace_back(string {model_path}, MakeRuntimeModelDescription(model_path, mesh_path, mesh, {}, {}, nullptr, true, {}, 2.0f, &animation_info, "Model ImmediateParticle.fbx\nAnim 1 1 ModelFile Base\n"));
    resources.emplace_back("ModelAnimationInfo.foinfo", std::move(animation_info));
    resources.emplace_back(string {particle_path}, std::move(particle.Binary));

    auto settings {MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Geometry.WorldUnitPixels, 32.0f);

    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);

    auto model {factory->GetModelMngr()->CreateModel(model_path)};
    REQUIRE(model);

    model->StartMeshGeneration();
    model->PrepareFrameLayout();
    hstring bone {client->Hashes.to_hashed_string(mesh_path)};
    auto state {static_cast<CritterStateAnim>(1)};
    auto action {static_cast<CritterActionAnim>(1)};
    (void)model->PlayAnim(state, action, nullptr, 0.0f, ModelAnimFlags::Freeze);
    model->SetupFrame(isize32 {512, 512}, ipos32 {256, 384});
    model->PoseSpriteFrame(false);

    auto before {model->GetSpriteBounds()};
    REQUIRE(before);
    REQUIRE(before->Rect.width < 512);

    auto particle_attach_count {[](const auto& instance) -> int32_t {
        int32_t count {0};

        for (const ModelAttachPoint& attach : instance->GetAttachPoints()) {
            if (attach.Kind == ModelAttachKind::Particle) {
                count++;
            }
        }

        return count;
    }};

    SECTION("CallbackBirthIsReadyBeforeTheNextPose")
    {
        vec3 offset {4.0f, 0.0f, 0.0f};
        int32_t callbacks {0};

        // Consume the construction interval before arming the callback, so only the explicit 200 ms crosses it
        client->GameTime.FrameAdvance(false);
        model->PoseSpriteFrame(true);

        hstring middle_event {client->Hashes.to_hashed_string("TestMiddle")};
        model->SetAnimationEventCallback([&model, particle_path, bone, offset, &callbacks, middle_event](hstring event_name, hstring event_bone) {
            ignore_unused(event_bone);

            if (event_name == middle_event) {
                callbacks++;

                model->RunParticle(particle_path, bone, offset);
            }
        });
        model->SetSpeed(10.0f);
        (void)model->PlayAnim(state, action, nullptr, 0.0f, combine_enum(ModelAnimFlags::PlayOnce, ModelAnimFlags::NoSmooth));
        model->SetupFrame(isize32 {512, 512}, ipos32 {256, 384});
        model->PoseSpriteFrame(true);

        coarse_sleep(std::chrono::milliseconds {200});
        client->GameTime.FrameAdvance(false);
        model->PoseSpriteFrame(true);
        REQUIRE(callbacks == 1);

        // The callback runs after the particle loop; the first observation must contain the zero-time effect itself
        CHECK(particle_attach_count(model) == 1);

        // The viewer draws an attached effect's frame: its origin is the attach point and an axis leaves it
        for (const ModelAttachPoint& attach : model->GetAttachPoints()) {
            if (attach.Kind != ModelAttachKind::Particle) {
                continue;
            }

            REQUIRE(attach.SpritePos.has_value());
            REQUIRE(attach.SpriteAxes.has_value());
            CHECK(attach.SpriteAxes->Origin == *attach.SpritePos);
            CHECK((attach.SpriteAxes->X != attach.SpriteAxes->Origin || attach.SpriteAxes->Y != attach.SpriteAxes->Origin || attach.SpriteAxes->Z != attach.SpriteAxes->Origin));
        }
        auto first {model->GetSpriteBounds()};
        REQUIRE(first);
        CAPTURE(first->Rect.x, first->Rect.y, first->Rect.width, first->Rect.height, first->RequiredFrameSize.width, first->RequiredFrameSize.height);
        CHECK(model->GetDrawSize() == isize32 {512, 512});

        auto relative {model->GetBonePos(bone, offset)};
        REQUIRE(relative);

        ipos32 point {*relative + model->GetFramePivot()};
        REQUIRE((point.x < before->Rect.x || point.x >= before->Rect.x + before->Rect.width || point.y < before->Rect.y || point.y >= before->Rect.y + before->Rect.height));
        CHECK(point.x >= first->Rect.x);
        CHECK(point.x < first->Rect.x + first->Rect.width);
        CHECK(point.y >= first->Rect.y);
        CHECK(point.y < first->Rect.y + first->Rect.height);
        CHECK(first->RequiredFrameSize.width <= 512);
        CHECK(first->RequiredFrameSize.height <= 512);

        // A zero-time re-pose is the independent resource control and must reveal the same live particle
        model->PoseSpriteFrame(false);
        auto after_repose {model->GetSpriteBounds()};
        REQUIRE(after_repose);
        CHECK(particle_attach_count(model) == 1);

        auto after_relative {model->GetBonePos(bone, offset)};
        REQUIRE(after_relative);

        ipos32 after_point {*after_relative + model->GetFramePivot()};
        CHECK(after_point.x >= after_repose->Rect.x);
        CHECK(after_point.x < after_repose->Rect.x + after_repose->Rect.width);
        CHECK(after_point.y >= after_repose->Rect.y);
        CHECK(after_point.y < after_repose->Rect.y + after_repose->Rect.height);
        CHECK(after_repose->RequiredFrameSize.width <= 512);
        CHECK(after_repose->RequiredFrameSize.height <= 512);
    }

    SECTION("DirectBirthUsesThePosedBoneAndIgnoresPreBirthTime")
    {
        vec3 offset {4.0f, 0.0f, 0.0f};

        // The unconsumed interval reaches the first pose after the request; birth must not inherit it
        coarse_sleep(std::chrono::milliseconds {200});
        client->GameTime.FrameAdvance(false);
        model->RunParticle(particle_path, bone, offset);
        model->PoseSpriteFrame(true);

        CHECK(particle_attach_count(model) == 1);
        auto first {model->GetSpriteBounds()};
        REQUIRE(first);
        CAPTURE(first->Rect.x, first->Rect.y, first->Rect.width, first->Rect.height, first->RequiredFrameSize.width, first->RequiredFrameSize.height);
        CHECK(model->GetDrawSize() == isize32 {512, 512});

        auto relative {model->GetBonePos(bone, offset)};
        REQUIRE(relative);

        ipos32 point {*relative + model->GetFramePivot()};
        REQUIRE((point.x < before->Rect.x || point.x >= before->Rect.x + before->Rect.width || point.y < before->Rect.y || point.y >= before->Rect.y + before->Rect.height));
        CHECK(point.x >= first->Rect.x);
        CHECK(point.x < first->Rect.x + first->Rect.width);
        CHECK(point.y >= first->Rect.y);
        CHECK(point.y < first->Rect.y + first->Rect.height);
        CHECK(first->RequiredFrameSize.width <= 512);
        CHECK(first->RequiredFrameSize.height <= 512);
    }

    SECTION("DirectBirthKeepsTheRequestedOffset")
    {
        vec3 offset {6.0f, 0.0f, 0.0f};

        coarse_sleep(std::chrono::milliseconds {200});
        client->GameTime.FrameAdvance(false);
        model->RunParticle(particle_path, bone, offset);
        model->PoseSpriteFrame(true);

        CHECK(particle_attach_count(model) == 1);
        auto first {model->GetSpriteBounds()};
        REQUIRE(first);
        CAPTURE(first->Rect.x, first->Rect.y, first->Rect.width, first->Rect.height, first->RequiredFrameSize.width, first->RequiredFrameSize.height);
        CHECK(model->GetDrawSize() == isize32 {512, 512});

        auto relative {model->GetBonePos(bone, offset)};
        REQUIRE(relative);

        ipos32 point {*relative + model->GetFramePivot()};
        CHECK(point.x >= first->Rect.x);
        CHECK(point.x < first->Rect.x + first->Rect.width);
        CHECK(point.y >= first->Rect.y);
        CHECK(point.y < first->Rect.y + first->Rect.height);

        // Six authored units need more than 320 pixels; dropping the request offset cannot reach that width
        CHECK(first->RequiredFrameSize.width > 320);
        CHECK(first->RequiredFrameSize.width <= 512);
        CHECK(first->RequiredFrameSize.height <= 512);
    }

    SECTION("DirectBirthAtZeroTimeIsAValidResourceControl")
    {
        vec3 offset {4.0f, 0.0f, 0.0f};
        CHECK_FALSE(model->NeedForceDraw());

        model->RunParticle(particle_path, bone, offset);
        CHECK(model->NeedForceDraw());

        model->PoseSpriteFrame(false);

        CHECK(particle_attach_count(model) == 1);
        auto control {model->GetSpriteBounds()};
        REQUIRE(control);
        CAPTURE(control->Rect.x, control->Rect.y, control->Rect.width, control->Rect.height, control->RequiredFrameSize.width, control->RequiredFrameSize.height);
        CHECK(model->GetDrawSize() == isize32 {512, 512});

        auto relative {model->GetBonePos(bone, offset)};
        REQUIRE(relative);

        ipos32 point {*relative + model->GetFramePivot()};
        REQUIRE((point.x < before->Rect.x || point.x >= before->Rect.x + before->Rect.width || point.y < before->Rect.y || point.y >= before->Rect.y + before->Rect.height));
        CHECK(point.x >= control->Rect.x);
        CHECK(point.x < control->Rect.x + control->Rect.width);
        CHECK(point.y >= control->Rect.y);
        CHECK(point.y < control->Rect.y + control->Rect.height);
        CHECK(control->RequiredFrameSize.width <= 512);
        CHECK(control->RequiredFrameSize.height <= 512);

        model->ScheduleSprite(MODEL_SPRITE_LEVEL_MEDIUM, false);
        REQUIRE_FALSE(model->NeedForceDraw());
        model->AddMoveOffset(ipos32 {4, 2});
        CHECK(model->NeedForceDraw());
    }

    SECTION("UnposedRequestWaitsForTheFirstPoseAndThenExpires")
    {
        vec3 offset {4.0f, 0.0f, 0.0f};
        auto fresh_model {factory->GetModelMngr()->CreateModel(model_path)};
        REQUIRE(fresh_model);

        fresh_model->StartMeshGeneration();
        fresh_model->PrepareFrameLayout();
        (void)fresh_model->PlayAnim(state, action, nullptr, 0.0f, ModelAnimFlags::Freeze);
        fresh_model->SetupFrame(isize32 {512, 512}, ipos32 {256, 384});

        auto mesh_bounds {fresh_model->GetSpriteBounds()};
        REQUIRE(mesh_bounds);
        REQUIRE(mesh_bounds->Rect.width < 512);

        fresh_model->RunParticle(particle_path, bone, offset);

        // A request without a valid pose must not reserve an identity-origin envelope
        auto pending_bounds {fresh_model->GetSpriteBounds()};
        REQUIRE(pending_bounds);
        CHECK(pending_bounds->Rect == mesh_bounds->Rect);
        CHECK(pending_bounds->RequiredFrameSize == mesh_bounds->RequiredFrameSize);

        fresh_model->PoseSpriteFrame(false);
        auto placed {fresh_model->GetSpriteBounds()};
        REQUIRE(placed);
        CAPTURE(placed->Rect.x, placed->Rect.y, placed->Rect.width, placed->Rect.height, placed->RequiredFrameSize.width, placed->RequiredFrameSize.height);
        CHECK(particle_attach_count(fresh_model) == 1);
        CHECK(fresh_model->GetDrawSize() == isize32 {512, 512});

        auto relative {fresh_model->GetBonePos(bone, offset)};
        REQUIRE(relative);

        ipos32 point {*relative + fresh_model->GetFramePivot()};
        REQUIRE((point.x < before->Rect.x || point.x >= before->Rect.x + before->Rect.width || point.y < before->Rect.y || point.y >= before->Rect.y + before->Rect.height));
        CHECK(point.x >= placed->Rect.x);
        CHECK(point.x < placed->Rect.x + placed->Rect.width);
        CHECK(point.y >= placed->Rect.y);
        CHECK(point.y < placed->Rect.y + placed->Rect.height);

        // A ghost left at the identity world origin would demand more than the allocated 512-pixel frame
        CHECK(placed->RequiredFrameSize.width <= 512);
        CHECK(placed->RequiredFrameSize.height <= 512);

        // A live particle advances with positive time and must disappear from both consumers after its short life
        coarse_sleep(std::chrono::milliseconds {200});
        client->GameTime.FrameAdvance(false);
        fresh_model->PoseSpriteFrame(true);

        auto finished {fresh_model->GetSpriteBounds()};
        REQUIRE(finished);

        int32_t retirement_poses {0};

        while (particle_attach_count(fresh_model) != 0 && retirement_poses < 3) {
            fresh_model->PoseSpriteFrame(false);
            finished = fresh_model->GetSpriteBounds();
            REQUIRE(finished);
            retirement_poses++;
        }

        CHECK(particle_attach_count(fresh_model) == 0);
        REQUIRE(finished);
        CHECK((point.x < finished->Rect.x || point.x >= finished->Rect.x + finished->Rect.width || point.y < finished->Rect.y || point.y >= finished->Rect.y + finished->Rect.height));
    }

    SECTION("MissingBoneCreatesNoParticleAndLeavesTheModelUsable")
    {
        vec3 offset {4.0f, 0.0f, 0.0f};
        CHECK(particle_attach_count(model) == 0);

        model->RunParticle(particle_path, client->Hashes.to_hashed_string("MissingParticleBone"), offset);

        auto rejected {model->GetSpriteBounds()};
        REQUIRE(rejected);
        CHECK(rejected->Rect == before->Rect);
        CHECK(rejected->RequiredFrameSize == before->RequiredFrameSize);
        CHECK(particle_attach_count(model) == 0);

        model->RunParticle(particle_path, bone, offset);
        model->PoseSpriteFrame(false);

        auto accepted {model->GetSpriteBounds()};
        REQUIRE(accepted);
        CHECK(particle_attach_count(model) == 1);

        auto relative {model->GetBonePos(bone, offset)};
        REQUIRE(relative);

        ipos32 point {*relative + model->GetFramePivot()};
        CHECK(point.x >= accepted->Rect.x);
        CHECK(point.x < accepted->Rect.x + accepted->Rect.width);
        CHECK(point.y >= accepted->Rect.y);
        CHECK(point.y < accepted->Rect.y + accepted->Rect.height);
        CHECK(accepted->RequiredFrameSize.width <= 512);
        CHECK(accepted->RequiredFrameSize.height <= 512);
    }
}
#endif

TEST_CASE("ModelManagerInstantiatesABakedModel")
{
    // The 3D instance surface was assumed to need a GPU, but the headless Null renderer serves it: with a
    // baked mesh and a valid baked description the manager builds a real ModelInstance
    constexpr string_view MESH_PATH {"Models/RuntimeInstance.fbx"};
    constexpr string_view MODEL_PATH {"Models/RuntimeInstance.fo3d"};

    Vertex3D vertex {};
    vertex.BlendWeights[0] = 1.0f;
    vertex.BlendIndices[0] = 0.0f;

    vector<pair<string, vector<uint8_t>>> model_resources {};
    ignore_unused(vertex);
    vector<uint8_t> mesh_blob {MakeRuntimeModelTriangleMesh()};

    model_resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, MakeUnitTestModelAnimationInfo(MODEL_PATH));
    model_resources.emplace_back(string {MESH_PATH}, mesh_blob);
    model_resources.emplace_back(string {MODEL_PATH}, MakeRuntimeModelDescription(MODEL_PATH, MESH_PATH, mesh_blob));

    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(model_resources)))};

    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);

    auto model_mngr {factory->GetModelMngr()};

    REQUIRE_NOTHROW(model_mngr->PreloadModel(MODEL_PATH));

    auto model {model_mngr->CreateModel(MODEL_PATH)};
    REQUIRE(static_cast<bool>(model));

    SECTION("TheInstanceAnswersItsGeometryAndAnimationState")
    {
        ignore_unused(model->GetInformation());
        ignore_unused(model->GetStateAnim());
        ignore_unused(model->GetActionAnim());
        ignore_unused(model->GetMovingContext());
        ignore_unused(model->GetDrawSize());
        ignore_unused(model->GetLightingSize());
        ignore_unused(model->GetSpriteBounds());
        ignore_unused(model->GetDrawRect());
        ignore_unused(model->GetFramePivot());
        ignore_unused(model->NeedForceDraw());
        ignore_unused(model->NeedDraw());
        ignore_unused(model->HasAnimation(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(1)));

        ipos32 screen_pos {model->Convert3dTo2d(vec3 {0.0f, 0.0f, 0.0f})};
        vec3 world_pos {model->Convert2dTo3d(screen_pos)};
        CHECK(std::isfinite(world_pos.x));
        CHECK(std::isfinite(world_pos.y));
        CHECK(std::isfinite(world_pos.z));

        auto state_anim {static_cast<CritterStateAnim>(1)};
        auto action_anim {static_cast<CritterActionAnim>(1)};
        ignore_unused(model->ResolveAnimation(state_anim, action_anim));
    }

    SECTION("TheInstanceAcceptsOrientationScaleAndMovementState")
    {
        REQUIRE_NOTHROW(model->SetupFrame(isize32 {128, 128}, ipos32 {64, 96}));
        REQUIRE_NOTHROW(model->PrepareFrameLayout());
        REQUIRE_NOTHROW(model->RequestRedraw());

        for (int32_t dir {0}; dir < 6; dir++) {
            REQUIRE_NOTHROW(model->SetDir(mdir {numeric_cast<uint8_t>(dir)}, false));
            REQUIRE_NOTHROW(model->SetLookDir(mdir {numeric_cast<uint8_t>(dir)}));
            REQUIRE_NOTHROW(model->SetMoveDir(mdir {numeric_cast<uint8_t>(dir)}, true));
        }

        REQUIRE_NOTHROW(model->SetRotation(0.0f, 30.0f, 0.0f));
        REQUIRE_NOTHROW(model->SetScale(1.0f, 1.0f, 1.0f));
        REQUIRE_NOTHROW(model->SetSpeed(2.0f));
        REQUIRE_NOTHROW(model->EnableShadow(true));
        REQUIRE_NOTHROW(model->EnableShadow(false));
        REQUIRE_NOTHROW(model->AddMoveOffset(ipos32 {4, 4}));
        REQUIRE_NOTHROW(model->SetMovementState(false, true, 10));
        REQUIRE_NOTHROW(model->SetMovementState(true, false, 0));

        ignore_unused(model->GetMoveDirAngle());
        ignore_unused(model->HasBodyRotation());
        ignore_unused(model->GetViewRect());
        ignore_unused(model->GetAttachPoints());
        ignore_unused(model->GetAnimDuration());
        ignore_unused(model->GetAnimDuration(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(1)));
        ignore_unused(model->IsAnimationPlaying());

        hstring root_bone {client->Hashes.to_hashed_string("Root")};
        ignore_unused(model->FindBone(root_bone));
        ignore_unused(model->GetBonePos(root_bone));
        ignore_unused(model->GetBoneSpritePos(root_bone));

        auto root_pos {model->GetBoneSpritePos(root_bone)};
        auto root_axes {model->GetBoneSpriteAxes(root_bone)};
        CHECK(root_axes.has_value() == root_pos.has_value());

        if (root_axes.has_value() && root_pos.has_value()) {
            CHECK(root_axes->Origin == *root_pos);
        }

        REQUIRE_NOTHROW(model->SetAnimationEventCallback({}));
        REQUIRE_NOTHROW(model->SetAnimInitCallback([](CritterAnimationContext, int32_t, CritterStateAnim&, CritterActionAnim&, CritterAnimationFlags&, float32_t&, float32_t&) { }));
    }

    SECTION("AFrameLargerThanTheMaximumRenderTextureIsRejected")
    {
        // Rejected while the model is still identifiable, instead of reaching the graphics API and failing there as
        // an anonymous invalid argument
        int32_t max_draw_width {AppRender::MAX_ATLAS_WIDTH / ModelInstance::FRAME_SCALE};
        int32_t max_draw_height {AppRender::MAX_ATLAS_HEIGHT / ModelInstance::FRAME_SCALE};

        REQUIRE(max_draw_width > 0);
        REQUIRE(max_draw_height > 0);
        REQUIRE_NOTHROW(model->SetupFrame(isize32 {max_draw_width, max_draw_height}, ipos32 {}));
        REQUIRE_THROWS(model->SetupFrame(isize32 {max_draw_width + 1, max_draw_height}, ipos32 {}));
        REQUIRE_THROWS(model->SetupFrame(isize32 {max_draw_width, max_draw_height + 1}, ipos32 {}));
    }

    SECTION("LayerValuesDriveTheAnimationDataAndLinkTransforms")
    {
        // Each link block applies only when its layer value is requested, so nothing under SetAnimData runs until
        // an animation plays with layers set
        model->SetupFrame(isize32 {128, 128}, ipos32 {64, 96});

        auto state_anim {static_cast<CritterStateAnim>(1)};
        auto action_anim {static_cast<CritterActionAnim>(1)};

        std::array<int32_t, MODEL_LAYERS_COUNT> layers {};

        auto play_with_layers {[&](ModelAnimFlags flags) {
            REQUIRE_NOTHROW(ignore_unused(model->PlayAnim(state_anim, action_anim, layers.data(), 0.0f, flags)));

            for (int32_t frame {0}; frame < 3; frame++) {
                REQUIRE_NOTHROW(model->PoseSpriteFrame(true));
            }
        }};

        // Layer 1 / value 1 is the block that links a bone and scales, rotates and moves it
        layers[1] = 1;
        play_with_layers(ModelAnimFlags::Init);

        // Layer 1 / value 2 disables the second layer and every mesh under it
        layers[1] = 2;
        layers[2] = 1;
        play_with_layers(ModelAnimFlags::None);

        // The same walk again with the smoothing and rotation paths switched off
        layers[1] = 1;
        layers[2] = 1;
        play_with_layers(ModelAnimFlags::NoSmooth);
        play_with_layers(ModelAnimFlags::NoRotate);
        play_with_layers(ModelAnimFlags::PlayOnce);
        play_with_layers(ModelAnimFlags::Freeze);

        // Clearing the layers takes the removal side of the same walk
        layers[1] = 0;
        layers[2] = 0;
        play_with_layers(ModelAnimFlags::None);

        // A speed override and a missing animation are the two remaining arms of PlayAnim
        REQUIRE_NOTHROW(ignore_unused(model->PlayAnim(state_anim, action_anim, layers.data(), 0.5f, ModelAnimFlags::None)));
        CHECK_FALSE(model->PlayAnim(static_cast<CritterStateAnim>(9), static_cast<CritterActionAnim>(9), layers.data(), 0.0f, ModelAnimFlags::None));

        // Switching between the authored animations is what runs the cross-fade and the per-animation
        // speed and layer-value overrides, none of which a single-animation model can reach
        for (CritterActionAnim authored : {static_cast<CritterActionAnim>(1), static_cast<CritterActionAnim>(3), static_cast<CritterActionAnim>(5), static_cast<CritterActionAnim>(17), static_cast<CritterActionAnim>(3), static_cast<CritterActionAnim>(1)}) {
            CHECK(model->HasAnimation(state_anim, authored));
            REQUIRE_NOTHROW(ignore_unused(model->PlayAnim(state_anim, authored, layers.data(), 0.0f, ModelAnimFlags::None)));

            for (int32_t frame {0}; frame < 3; frame++) {
                REQUIRE_NOTHROW(model->PoseSpriteFrame(true));
            }

            ignore_unused(model->GetAnimDuration(state_anim, authored));
        }

        // Movement animations are chosen from the authored walk/run pair rather than played by name
        for (int32_t speed : {0, 5, 20}) {
            REQUIRE_NOTHROW(model->SetMovementState(true, speed != 0, speed));
            REQUIRE_NOTHROW(model->PoseSpriteFrame(true));
        }

        REQUIRE_NOTHROW(model->SetMovementState(false, false, 0));

        ignore_unused(model->GetSpriteBounds());
        ignore_unused(model->GetAttachPoints());
    }

    SECTION("PosingAdvancesTheAnimationAndBuildsTheFrame")
    {
        model->SetupFrame(isize32 {128, 128}, ipos32 {64, 96});

        for (int32_t frame {0}; frame < 4; frame++) {
            REQUIRE_NOTHROW(model->PoseSpriteFrame(true));
            std::this_thread::sleep_for(std::chrono::milliseconds {8});
        }

        ignore_unused(model->GetSpriteBounds());
        ignore_unused(model->GetDrawSize());
        ignore_unused(model->NeedDraw());
    }

    SECTION("BoneLocalPointsRotateWithTheModel")
    {
        hstring root_bone {client->Hashes.to_hashed_string(MESH_PATH)};
        model->SetupFrame(isize32 {128, 128}, ipos32 {64, 96});
        model->StartMeshGeneration();
        vec3 point {0.7f, 0.4f, 0.3f};
        optional<ipos32> previous {};

        for (int16_t angle : {int16_t {0}, int16_t {90}, int16_t {180}}) {
            model->SetDir(mdir {angle}, false);
            model->PoseSpriteFrame(false);
            auto origin {model->GetBonePos(root_bone)};
            auto shifted {model->GetBonePos(root_bone, point)};
            REQUIRE(origin);
            REQUIRE(shifted);
            CHECK(shifted != origin);
            CHECK(model->GetBonePos(root_bone, vec3 {0.0f}) == origin);

            if (previous) {
                CHECK(shifted != previous);
            }

            previous = shifted;
        }

        CHECK_FALSE(model->GetBonePos(client->Hashes.to_hashed_string("MissingBone"), point));
        CHECK_FALSE(model->GetBonePos(root_bone, vec3 {std::numeric_limits<float32_t>::quiet_NaN(), 0.0f, 0.0f}));
        CHECK_FALSE(model->GetBonePos(root_bone, vec3 {0.0f, std::numeric_limits<float32_t>::infinity(), 0.0f}));
        CHECK_FALSE(model->GetBonePos(root_bone, vec3 {1.0e20f, 0.0f, 0.0f}));
        CHECK_FALSE(model->GetBonePos(root_bone, vec3 {-1.0e20f, 0.0f, 0.0f}));
    }

    SECTION("TheInstanceDrawsThroughTheHeadlessRenderer")
    {
        model->SetupFrame(isize32 {128, 128}, ipos32 {64, 96});
        model->StartMeshGeneration();
        model->PoseSpriteFrame(true);

        // The Null renderer accepts the draw calls, so the mesh combine and submit paths run for real
        REQUIRE_NOTHROW(model->DrawSpriteFrame());
        REQUIRE_NOTHROW(model->DrawSpriteFrame(ModelSpritePasses::Shadow));
        REQUIRE_NOTHROW(model->DrawSpriteFrame(ModelSpritePasses::Body));

        REQUIRE_NOTHROW(model->PrewarmParticles());
        REQUIRE_NOTHROW(model->PoseSpriteFrame(false));
        REQUIRE_NOTHROW(model->DrawSpriteFrame());
    }

    SECTION("TheAnimationViewerPreviewsAModelBackedCritter")
    {
        // The viewer selects through a list click or through its persisted "last critter" setting, so the
        // setting is seeded and restored around the run
        string saved_selected_proto {};

        {
            SettingsStorage viewer_settings {"AnimationViewer"};
            saved_selected_proto = viewer_settings.GetString("SelectedProto");
            viewer_settings.SetString("SelectedProto", "UnitTestModelCritter");
        }

        auto restore_viewer_settings {scope_exit([&saved_selected_proto]() noexcept {
            safe_call([&saved_selected_proto] {
                SettingsStorage viewer_settings {"AnimationViewer"};
                viewer_settings.SetString("SelectedProto", saved_selected_proto);
            });
        })};

        REQUIRE(ImGui::GetCurrentContext() == nullptr);
        ImGuiExt::Init();

        auto destroy_context {scope_exit([]() noexcept {
            safe_call([] {
                if (ImGui::GetCurrentContext() != nullptr) {
                    ImGui::DestroyContext();
                }
            });
        })};

        ImGuiIO& io {ImGui::GetIO()};
        io.DisplaySize = ImVec2 {1280.0f, 720.0f};
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

        AnimationViewer viewer {client.as_ptr(), &client->SprMngr, &client->ResMngr, &client->CritterFrames, &client->GameTime};
        viewer.SetVisible(true);
        viewer.SetFillViewport(true);

        for (int32_t frame {0}; frame < 4; frame++) {
            ImGui::NewFrame();
            ImGui::LogToBuffer(12);
            REQUIRE_NOTHROW(viewer.Draw());
            ImGui::LogFinish();
            ImGui::Render();
            std::this_thread::sleep_for(std::chrono::milliseconds {8});
        }

        CHECK(viewer.IsVisible());
    }

    SECTION("TheSpriteFactoryWrapsTheModelAsASprite")
    {
        // Going through the resource manager takes the model down the model-sprite path instead of the raw
        // instance one: atlas placement, per-frame update and the sprite-side draw
        shared_ptr<Sprite> sprite {client->ResMngr.LoadSprite(client->Hashes.to_hashed_string(MODEL_PATH), AtlasType::MapSprites, true)};
        REQUIRE(static_cast<bool>(sprite));

        CHECK(sprite->GetSize().width > 0);
        CHECK(sprite->GetSize().height > 0);

        REQUIRE_NOTHROW(sprite->Prewarm());
        REQUIRE_NOTHROW(sprite->PlayDefault());

        for (int32_t frame {0}; frame < 4; frame++) {
            REQUIRE_NOTHROW(sprite->Update());
            std::this_thread::sleep_for(std::chrono::milliseconds {8});
        }

        ignore_unused(sprite->IsHitTest(ipos32 {0, 0}));
        ignore_unused(sprite->IsPlaying());
        REQUIRE_NOTHROW(sprite->Stop());
    }
}
#endif

#if (FO_ENABLE_3D)
TEST_CASE("ModelSpritePreparesItsHitMaskDuringRenderUpdate")
{
    constexpr string_view MESH_PATH {"Models/InitialHitMask.fbx"};
    constexpr string_view MODEL_PATH {"Models/InitialHitMask.fo3d"};

    vector<uint8_t> mesh_blob {MakeRuntimeModelTriangleMesh()};
    vector<pair<string, vector<uint8_t>>> model_resources {};
    model_resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, MakeUnitTestModelAnimationInfo(MODEL_PATH));
    model_resources.emplace_back(string {MESH_PATH}, mesh_blob);
    model_resources.emplace_back(string {MODEL_PATH}, MakeRuntimeModelDescription(MODEL_PATH, MESH_PATH, mesh_blob));

    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(model_resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    shared_ptr<Sprite> sprite {client->ResMngr.LoadSprite(client->Hashes.to_hashed_string(MODEL_PATH), AtlasType::MapSprites, true)};
    auto model_spr {sprite.dyn_cast<ModelSprite>()};
    REQUIRE(static_cast<bool>(model_spr));
    REQUIRE(model_spr->Update());

    SECTION("FirstPictureIsPreparedBeforePicking")
    {
    }
    SECTION("PickingARedrawnPictureDoesNotStartAReadback")
    {
        model_spr->DrawToAtlas();
    }

    // Picking must use the completed mask even after a redraw. GPU work belongs to the render update
    ptr<RenderTexture> atlas_tex {model_spr->GetAtlas()->GetTexture()};
    ipos32 origin {iround<int32_t>(atlas_tex->SizeData[0] * model_spr->GetAtlasRect().x), iround<int32_t>(atlas_tex->SizeData[1] * model_spr->GetAtlasRect().y)};
    atlas_tex->UpdateTextureRegion(origin, {1, 1}, vector<ucolor>(1, ucolor {255, 255, 255, 255}));

    CHECK_FALSE(model_spr->IsHitTest({0, 0}));
}
#endif

#if (FO_ENABLE_3D)
TEST_CASE("MapSpriteClipCutsAnAtlasModelSprite")
{
    constexpr string_view MESH_PATH {"Models/ClipModel.fbx"};
    constexpr string_view MODEL_PATH {"Models/ClipModel.fo3d"};

    vector<uint8_t> mesh_blob {MakeRuntimeModelTriangleMesh()};
    vector<pair<string, vector<uint8_t>>> model_resources {};
    model_resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, MakeUnitTestModelAnimationInfo(MODEL_PATH));
    model_resources.emplace_back(string {MESH_PATH}, mesh_blob);
    model_resources.emplace_back(string {MODEL_PATH}, MakeRuntimeModelDescription(MODEL_PATH, MESH_PATH, mesh_blob));

    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(model_resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    shared_ptr<Sprite> sprite {client->ResMngr.LoadSprite(client->Hashes.to_hashed_string(MODEL_PATH), AtlasType::MapSprites, true)};
    auto model_spr {sprite.dyn_cast<ModelSprite>()};
    REQUIRE(static_cast<bool>(model_spr));
    REQUIRE(model_spr->Update());
    REQUIRE_FALSE(model_spr->IsDirectDraw());
    CHECK(model_spr->IsRegionDrawable());

    RecordingQuadEffect effect {};
    ipos32 field_offset {100, 100};
    constexpr ipos32 hex_offset {12, -17};
    constexpr int32_t hex_center_x {112};
    constexpr int32_t open_left {std::numeric_limits<int32_t>::min()};
    constexpr int32_t open_right {std::numeric_limits<int32_t>::max()};
    ucolor light {};
    ucolor light_right {120, 80, 40};

    // Without parts the picture is drawn whole; body parts sort with the hex, other parts are item footprint strips
    auto draw_parts {[&](DrawOrderType draw_order, const vector<pair<int32_t, int32_t>>& parts, bool body) {
        MapSpriteList list {};
        size_t sprites_count {std::max<size_t>(parts.size(), 1)};

        for (size_t index {0}; index < sprites_count; index++) {
            auto mspr {list.AddSprite(draw_order, mpos {3, 3}, hex_offset, &field_offset, sprite.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};
            mspr->SetLight(&light, &light_right, &light);

            if (parts.empty()) {
                continue;
            }

            if (body) {
                mspr->SetBodyStrip(parts[index].first, parts[index].second, mpos {3, 3});
            }
            else {
                mspr->SetClipX(parts[index].first, parts[index].second);
            }
        }

        effect.Draws.clear();
        client->SprMngr.DrawSprites(list, irect32 {0, 0, 640, 480}, 0, false, draw_order, draw_order, ucolor {10, 10, 10}, &effect);
        REQUIRE(effect.Draws.size() == 1);
        return effect.Draws.front().Vertices;
    }};

    SECTION("ColumnsAroundTheHexCenterBecomeOneQuad")
    {
        vector<Vertex2D> whole {draw_parts(DrawOrderType::Item, {}, false)};
        REQUIRE(whole.size() == 4);
        float32_t whole_left {whole[1].PosX};
        float32_t whole_right {whole[2].PosX};
        REQUIRE(whole_right - whole_left > 2.0f);

        int32_t left {iround<int32_t>(whole_left) + 1};
        int32_t right {left + 1};
        vector<Vertex2D> clipped {draw_parts(DrawOrderType::Item, {{left - hex_center_x, right - hex_center_x}}, false)};
        REQUIRE(clipped.size() == 4);
        float32_t u_per_pixel {(whole[2].TexU - whole[1].TexU) / (whole_right - whole_left)};

        CHECK(clipped[1].PosX == Catch::Approx(numeric_cast<float32_t>(left)));
        CHECK(clipped[2].PosX == Catch::Approx(numeric_cast<float32_t>(right)));
        CHECK(clipped[1].TexU == Catch::Approx(whole[1].TexU + (numeric_cast<float32_t>(left) - whole_left) * u_per_pixel));
        CHECK(clipped[2].TexU == Catch::Approx(whole[1].TexU + (numeric_cast<float32_t>(right) - whole_left) * u_per_pixel));

        for (size_t index {0}; index < clipped.size(); index++) {
            CHECK(clipped[index].PosY == Catch::Approx(whole[index].PosY));
            CHECK(clipped[index].TexV == Catch::Approx(whole[index].TexV));
            CHECK(clipped[index].PosZ == Catch::Approx(whole[index].PosZ));
        }
    }

    SECTION("BodyStripsShareTheLightOfTheWholePicture")
    {
        vector<Vertex2D> whole {draw_parts(DrawOrderType::Critter, {}, false)};
        REQUIRE(whole.size() == 4);
        float32_t whole_left {whole[1].PosX};
        float32_t whole_right {whole[2].PosX};
        int32_t cut {iround<int32_t>((whole_left + whole_right) * 0.5f)};
        REQUIRE(numeric_cast<float32_t>(cut) > whole_left);
        REQUIRE(numeric_cast<float32_t>(cut) < whole_right);

        vector<Vertex2D> strips {draw_parts(DrawOrderType::Critter, {{open_left, cut - hex_center_x}, {cut - hex_center_x, open_right}}, true)};
        REQUIRE(strips.size() == 8);

        CHECK(strips[1].PosX == Catch::Approx(whole_left));
        CHECK(strips[2].PosX == Catch::Approx(numeric_cast<float32_t>(cut)));
        CHECK(strips[5].PosX == Catch::Approx(numeric_cast<float32_t>(cut)));
        CHECK(strips[6].PosX == Catch::Approx(whole_right));
        CHECK(strips[1].Color == whole[1].Color);
        CHECK(strips[6].Color == whole[2].Color);
        CHECK(strips[2].Color == strips[5].Color);

        // The light runs across the whole picture, so the cut takes the color the whole picture has at that column
        float32_t fraction {(numeric_cast<float32_t>(cut) - whole_left) / (whole_right - whole_left)};
        auto expected_channel {[fraction](uint8_t left, uint8_t right) { return numeric_cast<float32_t>(left) + (numeric_cast<float32_t>(right) - numeric_cast<float32_t>(left)) * fraction; }};
        CHECK(numeric_cast<float32_t>(strips[2].Color.comp.r) == Catch::Approx(expected_channel(whole[1].Color.comp.r, whole[2].Color.comp.r)).margin(1.0f));
        CHECK(numeric_cast<float32_t>(strips[2].Color.comp.g) == Catch::Approx(expected_channel(whole[1].Color.comp.g, whole[2].Color.comp.g)).margin(1.0f));
        CHECK(numeric_cast<float32_t>(strips[2].Color.comp.b) == Catch::Approx(expected_channel(whole[1].Color.comp.b, whole[2].Color.comp.b)).margin(1.0f));

        // A footprint strip of an item is lit by its own hex instead
        vector<Vertex2D> item_strips {draw_parts(DrawOrderType::Critter, {{open_left, cut - hex_center_x}, {cut - hex_center_x, open_right}}, false)};
        REQUIRE(item_strips.size() == 8);
        CHECK(item_strips[2].Color == ucolor {70, 50, 30});
        CHECK(item_strips[5].Color == ucolor {10, 10, 10});
    }

    SECTION("GroundBandsSplitTheCachedModelAtTheRowBoundary")
    {
        int32_t height {sprite->GetSize().height};
        REQUIRE(height >= 2);

        // Put the boundary between the far and center rows inside even a tightly cropped frame
        constexpr int32_t boundary {GameSettings::MAP_HEX_HEIGHT / 2 - GameSettings::MAP_HEX_LINE_HEIGHT};
        ipos32 offset {0, boundary + height / 2 - sprite->GetOffset().y};
        auto draw_ground {[&](int32_t first_shift) {
            MapSpriteList list {};
            for (int32_t shift {0}; shift >= first_shift; shift--) {
                auto band {list.AddSprite(DrawOrderType::GroundCritter, mpos {3, 3}, ipos32 {}, &field_offset, sprite.get(), nullptr, &offset, nullptr, nullptr, nullptr, nullptr, 0)};
                band->SetLight(&light, &light_right, &light);

                if (first_shift < 0) {
                    band->SetGroundBand(shift, first_shift, 0, shift);
                }
            }

            effect.Draws.clear();
            client->SprMngr.DrawSprites(list, irect32 {0, 0, 640, 480}, 0, false, DrawOrderType::NormalBegin, DrawOrderType::NormalEnd, ucolor {10, 10, 10}, &effect);
            REQUIRE(effect.Draws.size() == 1);
            return effect.Draws.front().Vertices;
        }};

        auto reference {draw_ground(0)};
        auto bands {draw_ground(-1)};
        REQUIRE(reference.size() == 4);
        REQUIRE(bands.size() == 8);

        CHECK(bands[1].PosY == Catch::Approx(reference[1].PosY));
        CHECK(bands[1].TexV == Catch::Approx(reference[1].TexV));
        CHECK(bands[0].PosY == Catch::Approx(numeric_cast<float32_t>(field_offset.y + boundary)));
        CHECK(bands[0].PosY == Catch::Approx(bands[5].PosY));
        CHECK(bands[0].TexV == Catch::Approx(bands[5].TexV));
        CHECK(bands[4].PosY == Catch::Approx(reference[0].PosY));
        CHECK(bands[4].TexV == Catch::Approx(reference[0].TexV));

        for (size_t index {0}; index < bands.size(); index++) {
            const auto& original {reference[index % 4]};
            CHECK(bands[index].PosX == Catch::Approx(original.PosX));
            CHECK(bands[index].TexU == Catch::Approx(original.TexU));
            CHECK(bands[index].PosZ == Catch::Approx(original.PosZ));
            CHECK(bands[index].Color == original.Color);
        }
    }
}
#endif

#if (FO_ENABLE_3D)
TEST_CASE("SpriteRegionDrawingCutsAnAtlasModelSprite")
{
    constexpr string_view MESH_PATH {"Models/RegionModel.fbx"};
    constexpr string_view MODEL_PATH {"Models/RegionModel.fo3d"};

    vector<uint8_t> mesh_blob {MakeRuntimeModelTriangleMesh()};
    vector<pair<string, vector<uint8_t>>> model_resources {};
    model_resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, MakeUnitTestModelAnimationInfo(MODEL_PATH));
    model_resources.emplace_back(string {MESH_PATH}, mesh_blob);
    model_resources.emplace_back(string {MODEL_PATH}, MakeRuntimeModelDescription(MODEL_PATH, MESH_PATH, mesh_blob));

    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(model_resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    shared_ptr<Sprite> sprite {client->ResMngr.LoadSprite(client->Hashes.to_hashed_string(MODEL_PATH), AtlasType::MapSprites, true)};
    auto model_spr {sprite.dyn_cast<ModelSprite>()};
    REQUIRE(static_cast<bool>(model_spr));
    REQUIRE(model_spr->Update());
    REQUIRE_FALSE(model_spr->IsDirectDraw());
    REQUIRE(model_spr->IsRegionDrawable());

    RecordingQuadEffect effect {};
    sprite->SetDrawEffect(make_nptr(&effect));

    CHECK(client->SprMngr.DrawSpriteRegion(sprite, {0.0f, 0.0f}, {1.0f, 1.0f}, {50.0f, 60.0f}, {4.0f, 3.0f}, ucolor {255, 255, 255, 255}));
    client->SprMngr.Flush();

    CHECK_FALSE(effect.Draws.empty());

    // The cached model frame is cut like any atlas frame, also through a sheet
    nptr<const AtlasSprite> model_frame {model_spr};
    CHECK(AtlasSprite::FindRegionDrawable(sprite) == model_frame);

    auto sheet {safe_alloc::make_shared<SpriteSheet>(&client->SprMngr, 1, timespan::zero, 1)};
    sheet->SetFrame(0, sprite, ipos32 {}, ipos32 {});

    CHECK(AtlasSprite::FindRegionDrawable(sheet) == model_frame);
}
#endif

TEST_CASE("AtlasSpriteFindsTheFrameThatCanDrawRegions")
{
    // A sprite that is not an atlas frame at all
    class PlainSprite final : public Sprite
    {
    public:
        explicit PlainSprite(ptr<SpriteManager> spr_mngr) :
            Sprite(spr_mngr, isize32 {4, 4}, ipos32 {})
        {
        }

        auto FillData(ptr<RenderDrawBuffer> dbuf, const frect32& pos, const tuple<ucolor, ucolor>& colors) const -> size_t override
        {
            ignore_unused(dbuf, pos, colors);

            return 0;
        }
    };

    // An atlas frame drawn straight into the scene, as a scene particle is
    class SceneFrame final : public AtlasSprite
    {
    public:
        explicit SceneFrame(ptr<SpriteManager> spr_mngr) :
            AtlasSprite(spr_mngr, isize32 {4, 4}, ipos32 {}, nullptr, nullptr, frect32 {0.0f, 0.0f, 1.0f, 1.0f}, vector<bool> {})
        {
        }

        auto IsDirectDraw() const -> bool override { return true; }
    };

    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(BakerTests::MakeAngleSpriteResources()))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    auto sprite {client->ResMngr.LoadSprite(client->Hashes.to_hashed_string(BakerTests::ANGLE_SPRITE_PATH), AtlasType::MapSprites, mdir {30})};
    REQUIRE(sprite);

    auto frame {AtlasSprite::FindRegionDrawable(sprite)};
    REQUIRE(frame);
    CHECK(frame->IsRegionDrawable());

    // A sheet resolves to its current atlas frame
    if (auto sheet {sprite.dyn_cast<SpriteSheet>()}) {
        auto current {sheet->GetCurrentSprite().dyn_cast<const AtlasSprite>()};
        REQUIRE(current);
        CHECK((frame.as_ptr() == current.as_ptr()));
    }
    else {
        auto atlas {sprite.dyn_cast<AtlasSprite>()};
        REQUIRE(atlas);
        CHECK((frame.as_ptr() == make_ptr(atlas.get())));
    }

    // A sprite that is not an atlas frame, or no sprite at all, has nothing to cut
    auto empty_sheet {safe_alloc::make_shared<SpriteSheet>(&client->SprMngr, 1, timespan::zero, 1)};
    auto plain_sprite {safe_alloc::make_shared<PlainSprite>(&client->SprMngr)};
    empty_sheet->SetFrame(0, plain_sprite, ipos32 {}, ipos32 {});

    CHECK_FALSE(static_cast<bool>(AtlasSprite::FindAtlasFrame(plain_sprite)));
    CHECK_FALSE(static_cast<bool>(AtlasSprite::FindAtlasFrame(empty_sheet)));
    CHECK(static_cast<bool>(AtlasSprite::FindAtlasFrame(sprite)));
    CHECK_FALSE(static_cast<bool>(AtlasSprite::FindRegionDrawable(plain_sprite)));
    CHECK_FALSE(static_cast<bool>(AtlasSprite::FindRegionDrawable(empty_sheet)));
    CHECK_FALSE(static_cast<bool>(AtlasSprite::FindRegionDrawable(nptr<const Sprite> {})));

    // An atlas frame drawn straight into the scene is still found, but it has no atlas picture to cut
    auto scene_sheet {safe_alloc::make_shared<SpriteSheet>(&client->SprMngr, 1, timespan::zero, 1)};
    auto scene_frame {safe_alloc::make_shared<SceneFrame>(&client->SprMngr)};
    scene_sheet->SetFrame(0, scene_frame, ipos32 {}, ipos32 {});

    CHECK_FALSE(scene_frame->IsRegionDrawable());
    CHECK(static_cast<bool>(AtlasSprite::FindAtlasFrame(scene_sheet)));
    CHECK_FALSE(static_cast<bool>(AtlasSprite::FindRegionDrawable(scene_frame)));
    CHECK_FALSE(static_cast<bool>(AtlasSprite::FindRegionDrawable(scene_sheet)));
}

#if (FO_ENABLE_3D)
TEST_CASE("ModelSpriteHitTestReadsItsMaskFromTheAtlas")
{
    // A model sprite has no pixels on the CPU until its atlas picture comes back from the GPU. The null renderer reads
    // at once, which pins what the mask holds and when it is refreshed; the non-blocking backends only delay the answer
    constexpr string_view MESH_PATH {"Models/HitMask.fbx"};
    constexpr string_view MODEL_PATH {"Models/HitMask.fo3d"};

    vector<uint8_t> mesh_blob {MakeRuntimeModelTriangleMesh()};
    vector<pair<string, vector<uint8_t>>> model_resources {};
    model_resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, MakeUnitTestModelAnimationInfo(MODEL_PATH));
    model_resources.emplace_back(string {MESH_PATH}, mesh_blob);
    model_resources.emplace_back(string {MODEL_PATH}, MakeRuntimeModelDescription(MODEL_PATH, MESH_PATH, mesh_blob));

    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(model_resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    shared_ptr<Sprite> sprite {client->ResMngr.LoadSprite(client->Hashes.to_hashed_string(MODEL_PATH), AtlasType::MapSprites, true)};
    auto model_spr {sprite.dyn_cast<ModelSprite>()};
    REQUIRE(static_cast<bool>(model_spr));

    // The null renderer draws nothing, so each picture is painted into the atlas right after the draw that claims it
    auto draw_with_opaque_pixel {[&model_spr](ipos32 opaque_pos) {
        model_spr->DrawToAtlas();

        isize32 size {model_spr->GetSize()};
        REQUIRE(size.width >= 2);
        REQUIRE(size.height >= 2);

        ptr<RenderTexture> atlas_tex {model_spr->GetAtlas()->GetTexture()};
        ipos32 origin {iround<int32_t>(atlas_tex->SizeData[0] * model_spr->GetAtlasRect().x), iround<int32_t>(atlas_tex->SizeData[1] * model_spr->GetAtlasRect().y)};
        vector<ucolor> pixels {vector<ucolor>(size.square<size_t>(), ucolor {0, 0, 0, 0})};
        pixels[numeric_cast<size_t>(opaque_pos.y) * numeric_cast<size_t>(size.width) + numeric_cast<size_t>(opaque_pos.x)] = ucolor {255, 255, 255, 255};
        atlas_tex->UpdateTextureRegion(origin, size, pixels);

        return origin;
    }};

    ipos32 first {0, 0};
    ipos32 second {1, 1};
    ipos32 origin {draw_with_opaque_pixel(first)};

    CHECK_FALSE(model_spr->IsHitTest(first));
    REQUIRE(model_spr->Update());
    CHECK(model_spr->IsHitTest(first));
    CHECK_FALSE(model_spr->IsHitTest(second));

    // Without a new picture the mask stands, so picking again reads nothing back, whatever the atlas holds now
    ptr<RenderTexture> atlas_tex {model_spr->GetAtlas()->GetTexture()};
    atlas_tex->UpdateTextureRegion(origin + second, {1, 1}, vector<ucolor>(1, ucolor {255, 255, 255, 255}));

    CHECK(model_spr->IsHitTest(first));
    CHECK_FALSE(model_spr->IsHitTest(second));

    // A redraw leaves the mask stale; picking only requests a copy for the next render update
    coarse_sleep(std::chrono::milliseconds {110});
    client->GameTime.FrameAdvance(false);
    draw_with_opaque_pixel(second);

    CHECK(model_spr->IsHitTest(first));
    CHECK_FALSE(model_spr->IsHitTest(second));
    REQUIRE(model_spr->Update());
    CHECK_FALSE(model_spr->IsHitTest(first));
    CHECK(model_spr->IsHitTest(second));
    CHECK_FALSE(model_spr->IsHitTest({-1, 0}));
    CHECK_FALSE(model_spr->IsHitTest({model_spr->GetSize().width, 0}));
}

// Counts the indices of each combined mesh the model effect draws, which is the only public trace of the geometry
class RecordingModelEffect final : public RenderEffect
{
public:
    RecordingModelEffect() :
        RenderEffect(EffectUsage::Model, "Effects/Test_RecordingModel.fofx", [](string_view name) -> string { return name.ends_with("-info") ? "[EffectInfo]\n" : "[Effect]\nPasses = 1\n"; })
    {
    }

    void DrawBuffer(ptr<RenderDrawBuffer> dbuf, size_t, optional<size_t>, nptr<const RenderTexture>) override { IndexCounts.emplace_back(dbuf->IndCount); }

    vector<size_t> IndexCounts {};
};

TEST_CASE("ModelSpriteSwitchesQualityWithoutMovingTheAtlasCrop")
{
    struct GeometryCase
    {
        size_t Medium {};
        size_t Low {};
        array<size_t, 4> Drawn {}; // Indices drawn at levels 0-3
    };

    constexpr size_t detail_indices {36};
    constexpr size_t base_indices {24};
    // An empty reduced stream falls back to the next finer level
    GeometryCase geometry {GENERATE(GeometryCase {12, 6, {36, 24, 12, 6}}, GeometryCase {12, 0, {36, 24, 12, 12}}, GeometryCase {0, 0, {36, 24, 24, 24}})};
    CAPTURE(geometry.Medium, geometry.Low);

    auto make_mesh {[](size_t indices, size_t medium, size_t low) -> vector<uint8_t> {
        auto source_blob {MakeSkinnedRuntimeModelMesh()};
        data_reader reader {source_blob};
        ModelMeshData data {ReadModelMeshData(reader, "Adaptive")};
        auto& mesh {*data.RootBone->AttachedMesh};
        REQUIRE(mesh.Indices.size() >= indices);
        mesh.Indices.resize(indices);
        mesh.ReducedIndices[0] = mesh.Indices;
        mesh.ReducedIndices[0].resize(medium);
        mesh.ReducedIndices[1] = mesh.Indices;
        mesh.ReducedIndices[1].resize(low);

        vector<uint8_t> blob {};
        data_writer writer {blob};
        WriteModelMeshData(writer, data, "Adaptive");
        return blob;
    }};

    constexpr string_view mesh_path {"Models/Adaptive.fbx"};
    constexpr string_view model_path {"Models/Adaptive.fo3d"};
    auto mesh_blob {make_mesh(base_indices, geometry.Medium, geometry.Low)};
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, MakeUnitTestModelAnimationInfo(model_path));
    resources.emplace_back(string {mesh_path}, mesh_blob);
    resources.emplace_back(string {"Models/Adaptive_Lod0.fbx"}, make_mesh(detail_indices, 0, 0));
    resources.emplace_back(string {model_path}, MakeRuntimeModelDescription(model_path, mesh_path, mesh_blob));

    auto settings {MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Model.Quality, "Automatic");
    BakerTests::OverrideSetting(settings.Model.DisableShadows, true);
    RecordingModelEffect effect {};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    client->EffectMngr.Effects.SkinnedModel = &effect;
    client->EffectMngr.Effects.SkinnedModelDefault = &effect;

    hstring name {client->Hashes.to_hashed_string(model_path)};
    auto preview {client->ResMngr.LoadSprite(name, AtlasType::IfaceSprites, true).dyn_cast<ModelSprite>()};
    REQUIRE(preview);
    CHECK(preview->GetModel()->GetSpriteQuality() == MODEL_SPRITE_LEVEL_DETAIL);

    auto sprite {client->ResMngr.LoadSprite(name, AtlasType::MapSprites, true).dyn_cast<ModelSprite>()};
    REQUIRE(sprite);
    auto model {sprite->GetModel()};
    model->StartMeshGeneration();
    sprite->DrawToAtlas();
    isize32 size {sprite->GetSize()};
    ipos32 pivot {model->GetFramePivot()};

    for (int32_t level : {MODEL_SPRITE_LEVEL_LOW, MODEL_SPRITE_LEVEL_MEDIUM, MODEL_SPRITE_LEVEL_DETAIL, MODEL_SPRITE_LEVEL_FULL}) {
        int32_t previous_quality {model->GetSpriteQuality()};
        model->ScheduleSprite(level, false);
        CHECK_FALSE(model->NeedDraw());
        model->AddMoveOffset(ipos32 {4, 2});
        CHECK_FALSE(model->NeedForceDraw());
        REQUIRE_NOTHROW(sprite->Update());
        CHECK(model->GetSpriteQuality() == previous_quality);

        model->RequestRedraw();
        model->AddMoveOffset(ipos32 {-4, -2});
        REQUIRE(model->NeedForceDraw());
        REQUIRE_NOTHROW(sprite->Update());
        CHECK(model->GetSpriteQuality() == level);
        REQUIRE_FALSE(effect.IndexCounts.empty());
        CHECK(effect.IndexCounts.back() == geometry.Drawn[numeric_cast<size_t>(level)]);
        CHECK(sprite->GetSize() == size);
        CHECK(model->GetFramePivot() == pivot);
    }
}

TEST_CASE("ModelSpriteQualitySwitchKeepsTheAccumulatedLightingFrame")
{
    // The lighting frame grows with the clips a configuration has played. Only the drawn geometry depends on the level,
    // so switching it while a compact clip plays must not shrink that frame and shift the light across the picture
    constexpr string_view mesh_path {"Models/Envelope.fbx"};
    constexpr string_view model_path {"Models/Envelope.fo3d"};
    constexpr string_view description {"Model Envelope.fbx\nAnim 1 1 Envelope.fbx Base\nAnim 1 3 Envelope.fbx Second\n"};
    auto mesh_blob {MakeSkinnedRuntimeModelMesh()};
    auto default_info {MakeUnitTestModelAnimationInfo(model_path)};
    string animation_info {default_info.begin(), default_info.end()};

    for (auto [from, to] : {pair<string_view, string_view> {"BoundsMinX = -1 -1 -1 -1", "BoundsMinX = -1 -3 -1 -1"}, {"BoundsMaxX = 1 1 1 1", "BoundsMaxX = 1 3 1 1"}}) {
        size_t pos {animation_info.find(from)};
        REQUIRE(pos != string::npos);
        animation_info.replace(pos, from.size(), to);
    }

    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, vector<uint8_t> {animation_info.begin(), animation_info.end()});
    resources.emplace_back(string {mesh_path}, mesh_blob);
    resources.emplace_back(string {model_path}, MakeRuntimeModelDescription(model_path, mesh_path, mesh_blob, {}, {}, nullptr, true, {}, 0.0f, nullptr, description));

    auto settings {MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Model.Quality, "Automatic");
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto sprite {client->ResMngr.LoadSprite(client->Hashes.to_hashed_string(model_path), AtlasType::MapSprites, true).dyn_cast<ModelSprite>()};
    REQUIRE(sprite);
    auto model {sprite->GetModel()};
    model->StartMeshGeneration();

    auto play {[&](int32_t action) {
        (void)model->PlayAnim(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(action), nullptr, 0.0f, ModelAnimFlags::NoSmooth);
        sprite->DrawToAtlas();
    }};

    play(1);
    isize32 compact_lighting {model->GetLightingSize()};
    play(3);
    isize32 wide_lighting {model->GetLightingSize()};
    REQUIRE(wide_lighting.width > compact_lighting.width);

    play(1);
    REQUIRE(model->GetLightingSize() == wide_lighting);
    isize32 size {sprite->GetSize()};

    for (int32_t level : {MODEL_SPRITE_LEVEL_MEDIUM, MODEL_SPRITE_LEVEL_DETAIL, MODEL_SPRITE_LEVEL_LOW, MODEL_SPRITE_LEVEL_FULL}) {
        model->ScheduleSprite(level, true);
        REQUIRE_NOTHROW(sprite->Update());
        CHECK(model->GetSpriteQuality() == level);
        CHECK(model->GetLightingSize() == wide_lighting);
        CHECK(sprite->GetSize() == size);
    }
}

TEST_CASE("ModelQualityModesWithoutCloseUpsIgnoreTheDetailFile")
{
    // Neither the fixed nor the performance mode ever draws the detail level, so an unreadable detail file cannot affect them
    string_view quality {GENERATE(as<string_view> {}, "Fixed", "Performance")};
    CAPTURE(quality);

    constexpr string_view mesh_path {"Models/NoDetail.fbx"};
    constexpr string_view model_path {"Models/NoDetail.fo3d"};
    auto mesh_blob {MakeSkinnedRuntimeModelMesh()};
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, MakeUnitTestModelAnimationInfo(model_path));
    resources.emplace_back(string {mesh_path}, mesh_blob);
    resources.emplace_back(string {"Models/NoDetail_Lod0.fbx"}, vector<uint8_t> {1, 2, 3});
    resources.emplace_back(string {model_path}, MakeRuntimeModelDescription(model_path, mesh_path, mesh_blob));

    auto settings {MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Model.Quality, quality);
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto sprite {client->ResMngr.LoadSprite(client->Hashes.to_hashed_string(model_path), AtlasType::MapSprites, true).dyn_cast<ModelSprite>()};
    REQUIRE(sprite);
    auto model {sprite->GetModel()};
    model->StartMeshGeneration();
    REQUIRE(sprite->Update());
    REQUIRE_FALSE(model->NeedForceDraw());

    // The fixed mode has no scheduler, so every movement step still brings a new pose
    model->AddMoveOffset(ipos32 {4, 2});
    CHECK(model->NeedForceDraw() == (quality == "Fixed"));
}

TEST_CASE("ModelQualityIsSelectedByItsWord")
{
    using Catch::Matchers::ContainsSubstring;
    using Catch::Matchers::MessageMatches;

    auto settings {MakeClientTestSettings()};
    auto client {ClientEngineTests::MakeClientEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    auto resolve {[&](string_view word) -> int32_t {
        BakerTests::OverrideSetting(settings.Model.Quality, word);
        ModelSpriteFactory factory {&client->SprMngr, &client->ResMngr, client->Settings, client, &client->EffectMngr, &client->GameTime, client};
        return factory.GetModelMngr()->GetQuality();
    }};

    SECTION("EveryWordThatTheBakerAcceptsSelectsItsOwnMode")
    {
        // The baker checks a configuration against this list, so the two may not disagree
        const_span<string_view> words {GlobalSettings::GetSettingWords(SettingNames::Model_Quality)};
        map<string_view, int32_t> modes {};

        for (string_view word : words) {
            CAPTURE(word);
            modes.emplace(word, resolve(word));
        }

        CHECK(modes == map<string_view, int32_t> {{"Fixed", MODEL_QUALITY_FIXED}, {"Automatic", MODEL_QUALITY_AUTOMATIC}, {"Maximum", MODEL_QUALITY_MAXIMUM}, {"Balanced", MODEL_QUALITY_BALANCED}, {"Performance", MODEL_QUALITY_PERFORMANCE}});
    }

    SECTION("EmptyWordIsTheFixedMode")
    {
        CHECK(resolve("") == MODEL_QUALITY_FIXED);
    }

    SECTION("UnknownWordIsRefusedWithTheAllowedOnes")
    {
        for (string_view word : {"1", "automatic", "Fixed Balanced"}) {
            CAPTURE(word);
            CHECK_THROWS_MATCHES(resolve(word), SettingsException, MessageMatches(ContainsSubstring("expected Fixed, Automatic, Maximum, Balanced or Performance") && ContainsSubstring("Model.Quality") && ContainsSubstring(std::string {word})));
        }
    }
}

TEST_CASE("CritterPreviewRestsInTheFirstClipOfItsModel")
{
    constexpr string_view mesh_path {"Models/RuntimeInstance.fbx"};
    constexpr string_view model_path {"Models/RuntimeInstance.fo3d"};
    constexpr string_view ordered_clips {"BoundsActionAnimations = 1 3 5 17"};
    auto mesh_blob {MakeRuntimeModelTriangleMesh()};
    auto default_info {MakeUnitTestModelAnimationInfo(model_path)};
    string animation_info {default_info.begin(), default_info.end()};
    size_t clips_pos {animation_info.find(ordered_clips)};
    REQUIRE(clips_pos != string::npos);
    animation_info.replace(clips_pos, ordered_clips.size(), "BoundsActionAnimations = 3 1 5 17");

    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, vector<uint8_t> {animation_info.begin(), animation_info.end()});
    resources.emplace_back(string {mesh_path}, mesh_blob);
    resources.emplace_back(string {model_path}, MakeRuntimeModelDescription(model_path, mesh_path, mesh_blob));

    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto proto {client->GetProtoCritter(client->Hashes.to_hashed_string("UnitTestModelCritter"))};
    REQUIRE(proto);

    auto preview {CritterPreviewSprite::LoadIdle(*client, client->ResMngr, client->CritterFrames, *proto, mdir {int16_t {210}}).dyn_cast<ModelSprite>()};
    REQUIRE(preview);
    CHECK(preview->GetModel()->GetStateAnim() == static_cast<CritterStateAnim>(1));
    CHECK(preview->GetModel()->GetActionAnim() == static_cast<CritterActionAnim>(3));

    // Only a model description orders its clips, so a critter of sprite frames rests in the empty pair
    CHECK(CritterPreviewSprite::GetRestingAnimation(*client, client->Hashes.to_hashed_string("Critters/Frames.fofrm")) == std::make_pair(CritterStateAnim::None, CritterActionAnim::None));
}

TEST_CASE("MapperModeStartsTheModelOfEveryAddedCritter")
{
    constexpr string_view mesh_path {"Models/RuntimeInstance.fbx"};
    constexpr string_view model_path {"Models/RuntimeInstance.fo3d"};
    auto mesh_blob {MakeRuntimeModelTriangleMesh()};
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, MakeUnitTestModelAnimationInfo(model_path));
    resources.emplace_back(string {mesh_path}, mesh_blob);
    resources.emplace_back(string {model_path}, MakeRuntimeModelDescription(model_path, mesh_path, mesh_blob));

    auto settings {MakeClientTestSettings()};
    RecordingModelEffect effect {};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    client->EffectMngr.Effects.SkinnedModel = &effect;
    client->EffectMngr.Effects.SkinnedModelDefault = &effect;
    ProtoMap proto {client->Hashes.to_hashed_string("StartMap"), client->GetPropertyRegistrar(MapView::ENTITY_TYPE_NAME)};
    proto.SetSize(msize {16, 16});
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, make_ptr(&proto), isize32 {320, 200}, nullptr)};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();

    SECTION("CritterOfAMapFile")
    {
        map->LoadFromFile("StartMap", "StartMap.fomap", "[ProtoMap]\nSize = 16 16\n\n[$Name/Critter]\n$Id = 1\n$Proto = UnitTestModelCritter\nDir = 0\nHex = 8 8\n");
    }
    SECTION("CritterPlacedByTheUser")
    {
        (void)map->AddMapperCritter(client->Hashes.to_hashed_string("UnitTestModelCritter"), mpos {8, 8}, mdir {0}, nullptr);
    }

    REQUIRE(map->GetCritters().size() == 1);
    auto model {map->GetCritters().front()->GetModel()};
    REQUIRE(model);

    // A model draws nothing until its meshes are generated
    model->SetupFrame(isize32 {128, 128}, ipos32 {64, 96});
    model->PoseSpriteFrame(true);
    model->DrawSpriteFrame(ModelSpritePasses::Body);
    CHECK_FALSE(effect.IndexCounts.empty());
}

TEST_CASE("MapSchedulesModelSpritesByWhatTheirCrittersDo")
{
    constexpr string_view mesh_path {"Models/Scheduled.fbx"};
    constexpr string_view model_path {"Models/RuntimeInstance.fo3d"};
    constexpr string_view description {"Model Scheduled.fbx\nSeat Limb\nAnim 1 1 Scheduled.fbx Base\n"};
    auto mesh_blob {MakeSkinnedRuntimeModelMesh()};
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, MakeUnitTestModelAnimationInfo(model_path));
    resources.emplace_back(string {mesh_path}, mesh_blob);
    resources.emplace_back(string {model_path}, MakeRuntimeModelDescription(model_path, mesh_path, mesh_blob, {}, {}, nullptr, true, {}, 0.0f, nullptr, description));

    auto settings {MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Geometry.WorldUnitPixels, 32.0f);
    BakerTests::OverrideSetting(settings.View.MapZoomEnabled, true);

    auto make_map {[](ptr<ClientEngine> client, ptr<const ProtoMap> proto) -> refcount_ptr<MapView> {
        auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, proto, isize32 {640, 480}, nullptr)};
        map->EnableMapperMode();
        map->InstantScrollTo(mpos {50, 50});
        return map;
    }};

    auto add_critter {[](ptr<MapView> map, mpos hex) -> ptr<CritterHexView> { //
        return map->AddMapperCritter(map->GetEngine()->Hashes.to_hashed_string("UnitTestModelCritter"), hex, mdir {int16_t {180}}, nullptr);
    }};

    auto walk {[](ptr<MapView> map, ptr<CritterHexView> cr) {
        cr->SetMoving(safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {1}, vector<mdir> {mdir {0}}, vector<uint16_t> {1}, map->GetEngine()->GameTime.GetFrameTime(), timespan {}, cr->GetHex(), ipos16 {}, ipos16 {}));
        cr->RefreshView();
    }};

    // Draws every pending sprite, which applies the scheduled level
    auto draw {[](ptr<ClientEngine> client) {
        client->SprMngr.BeginScene();
        client->SprMngr.EndScene();
    }};

    auto make_client {[&] { return MakeClientEngine(settings, MakeClientTestResources(std::move(resources))); }};

    SECTION("EachGroupHasItsOwnLevelAndRate")
    {
        // The performance mode fixes the level and target rate of every group whatever the population is.
        // Walkers on screen share both with actors, and walkers off screen with idle critters on screen
        BakerTests::OverrideSetting(settings.Model.Quality, "Performance");
        // A capped step advances the game by 40 ms and a fraction, so 25 of them cover one second on a machine of any speed
        BakerTests::OverrideSetting(settings.Common.DebugFrameTimeCapMs, 40);
        constexpr int32_t steps {25};

        auto client {make_client()};
        auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
        ProtoMap proto {client->Hashes.to_hashed_string("ScheduleMap"), client->GetPropertyRegistrar(MapView::ENTITY_TYPE_NAME)};
        proto.SetSize(msize {100, 100});
        auto map {make_map(client, &proto)};
        auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};

        struct Actor
        {
            string_view Name {};
            ptr<CritterHexView> Cr;
            int32_t Level {};
            int32_t Rate {};
            int32_t Refreshes {};
        };

        auto act {[](ptr<CritterHexView> cr) { cr->AppendAnim(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(1)); }};

        auto board {[&](ptr<CritterHexView> vehicle) -> ptr<CritterHexView> {
            auto rider {add_critter(map, vehicle->GetHex())};
            rider->SetIsAttached(true);
            rider->SetAttachMaster(vehicle->GetId());
            vehicle->SetAttachedCritters({rider->GetId()});
            vehicle->MountCritter(rider, client->Hashes.to_hashed_string("Limb"));
            REQUIRE(rider->IsMounted());
            return rider;
        }};

        vector<Actor> actors {
            {.Name = "chosen", .Cr = add_critter(map, mpos {44, 44}), .Level = MODEL_SPRITE_LEVEL_FULL, .Rate = 25},
            {.Name = "hovered", .Cr = add_critter(map, mpos {48, 44}), .Level = MODEL_SPRITE_LEVEL_FULL, .Rate = 25},
            {.Name = "acting", .Cr = add_critter(map, mpos {52, 44}), .Level = MODEL_SPRITE_LEVEL_MEDIUM, .Rate = 24},
            {.Name = "walking", .Cr = add_critter(map, mpos {56, 44}), .Level = MODEL_SPRITE_LEVEL_MEDIUM, .Rate = 24},
            {.Name = "idle", .Cr = add_critter(map, mpos {44, 56}), .Level = MODEL_SPRITE_LEVEL_LOW, .Rate = 12},
            {.Name = "vehicle of the chosen critter", .Cr = add_critter(map, mpos {48, 56}), .Level = MODEL_SPRITE_LEVEL_FULL, .Rate = 25},
            {.Name = "vehicle of an acting rider", .Cr = add_critter(map, mpos {52, 56}), .Level = MODEL_SPRITE_LEVEL_MEDIUM, .Rate = 24},
            {.Name = "chosen off screen", .Cr = add_critter(map, mpos {90, 90}), .Level = MODEL_SPRITE_LEVEL_FULL, .Rate = 25},
            {.Name = "acting off screen", .Cr = add_critter(map, mpos {10, 90}), .Level = MODEL_SPRITE_LEVEL_MEDIUM, .Rate = 24},
            {.Name = "walking off screen", .Cr = add_critter(map, mpos {90, 10}), .Level = MODEL_SPRITE_LEVEL_LOW, .Rate = 12},
            {.Name = "idle off screen", .Cr = add_critter(map, mpos {10, 10}), .Level = MODEL_SPRITE_LEVEL_LOW, .Rate = 4},
        };

        actors[0].Cr->SetIsChosen(true);
        act(actors[2].Cr);
        walk(map, actors[3].Cr);
        board(actors[5].Cr)->SetIsChosen(true);
        act(board(actors[6].Cr));
        actors[7].Cr->SetIsChosen(true);
        act(actors[8].Cr);
        walk(map, actors[9].Cr);

        // The view rectangle under the mouse is known after the first picture
        client->GameTime.FrameAdvance(true);
        draw(client);
        irect32 hovered_rect {actors[1].Cr->GetMapSprite()->GetViewRect()};
        REQUIRE(hovered_rect.width > 0);
        client->MousePos = map->MapToScreenPos({hovered_rect.x + hovered_rect.width / 2, hovered_rect.y + hovered_rect.height / 2});

        for (size_t i {0}; i < actors.size(); i++) {
            INFO(actors[i].Name);
            REQUIRE(actors[i].Cr->IsMapSpriteVisible() == (i < 7));
        }

        for (int32_t step {0}; step < steps; step++) {
            coarse_sleep(std::chrono::milliseconds {42});
            client->GameTime.FrameAdvance(true);
            map->Process();

            for (Actor& actor : actors) {
                actor.Refreshes += actor.Cr->GetModel()->NeedDraw() ? 1 : 0;
            }
        }

        for (Actor& actor : actors) {
            actor.Cr->GetModel()->RequestRedraw();
        }

        draw(client);

        for (const Actor& actor : actors) {
            INFO(actor.Name);
            CHECK(actor.Cr->GetModel()->GetSpriteQuality() == actor.Level);
            // Actors of one group take turns, and a step runs a fraction of a millisecond long
            CHECK(actor.Refreshes >= actor.Rate);
            CHECK(actor.Refreshes <= actor.Rate + 1);
        }
    }

    SECTION("OnlyVisibleCrittersCountAndACloseViewGainsALevel")
    {
        BakerTests::OverrideSetting(settings.Model.Quality, "Automatic");
        BakerTests::OverrideSetting(settings.Common.DebugFrameTimeCapMs, 10);

        auto client {make_client()};
        auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
        ProtoMap proto {client->Hashes.to_hashed_string("ScheduleMap"), client->GetPropertyRegistrar(MapView::ENTITY_TYPE_NAME)};
        proto.SetSize(msize {100, 100});
        client->MousePos = {-1000, -1000};

        for (auto [zoom, expected_level] : {pair<float32_t, int32_t> {1.0f, MODEL_SPRITE_LEVEL_FULL}, {2.0f, MODEL_SPRITE_LEVEL_DETAIL}}) {
            INFO("zoom " << zoom);
            auto map {make_map(client, &proto)};
            auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
            map->InstantZoom(zoom, {0.5f, 0.5f});
            map->InstantScrollTo(mpos {50, 50});
            vector<ptr<CritterHexView>> visible {};

            for (int16_t i {0}; i < 9; i++) {
                visible.emplace_back(add_critter(map, mpos {numeric_cast<int16_t>(48 + i % 3 * 2), numeric_cast<int16_t>(48 + i / 3 * 2)}));
            }

            // Counted together with the nine on screen, these would lower everyone to the medium level
            for (int16_t i {0}; i < 20; i++) {
                (void)add_critter(map, mpos {numeric_cast<int16_t>(5 + i), 90});
            }

            visible.front()->SetIsChosen(true);
            coarse_sleep(std::chrono::milliseconds {12});
            client->GameTime.FrameAdvance(true);
            map->Process();
            draw(client);

            for (size_t i {0}; i < visible.size(); i++) {
                INFO("critter " << i);
                REQUIRE(visible[i]->IsMapSpriteVisible());
                CHECK(visible[i]->GetModel()->GetSpriteQuality() == (i == 0 ? MODEL_SPRITE_LEVEL_DETAIL : expected_level));
            }
        }
    }

    SECTION("OffScreenCrittersDoNotFollowTheRateOfAQuietView")
    {
        BakerTests::OverrideSetting(settings.Model.Quality, "Automatic");
        BakerTests::OverrideSetting(settings.Common.DebugFrameTimeCapMs, 10);

        auto client {make_client()};
        auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
        ProtoMap proto {client->Hashes.to_hashed_string("ScheduleMap"), client->GetPropertyRegistrar(MapView::ENTITY_TYPE_NAME)};
        proto.SetSize(msize {100, 100});
        client->MousePos = {-1000, -1000};
        auto map {make_map(client, &proto)};
        auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
        auto on_screen {add_critter(map, mpos {50, 50})};
        auto off_screen {add_critter(map, mpos {10, 90})};
        auto off_screen_walker {add_critter(map, mpos {90, 10})};
        on_screen->AppendAnim(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(1));
        off_screen->AppendAnim(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(1));
        walk(map, off_screen_walker);
        client->GameTime.FrameAdvance(true);
        draw(client);
        REQUIRE(on_screen->IsMapSpriteVisible());
        REQUIRE_FALSE(off_screen->IsMapSpriteVisible());
        REQUIRE_FALSE(off_screen_walker->IsMapSpriteVisible());
        int32_t on_screen_refreshes {0};
        int32_t off_screen_refreshes {0};
        int32_t off_screen_walker_refreshes {0};

        // The cap drops whole milliseconds only, so a hundred steps of 10 ms cover from 1 to 1.1 seconds
        for (int32_t step {0}; step < 100; step++) {
            coarse_sleep(std::chrono::milliseconds {12});
            client->GameTime.FrameAdvance(true);
            map->Process();
            on_screen_refreshes += on_screen->GetModel()->NeedDraw() ? 1 : 0;
            off_screen_refreshes += off_screen->GetModel()->NeedDraw() ? 1 : 0;
            off_screen_walker_refreshes += off_screen_walker->GetModel()->NeedDraw() ? 1 : 0;
        }

        CHECK(on_screen_refreshes >= 60);
        CHECK(off_screen_refreshes >= 24);
        CHECK(off_screen_refreshes <= 27);
        CHECK(off_screen_walker_refreshes >= 12);
        CHECK(off_screen_walker_refreshes <= 14);
    }

    SECTION("AKnownFrameCapIsNotLoad")
    {
        BakerTests::OverrideSetting(settings.Model.Quality, "Automatic");
        BakerTests::OverrideSetting(settings.Common.DebugFrameTimeCapMs, 40);

        // A script changes the cap of the running application, while the setting keeps the value of the start
        int32_t start_cap {GetApp()->GetFrameRateCap()};
        auto restore_cap {scope_exit([start_cap]() noexcept { GetApp()->SetFrameRateCap(start_cap); })};
        GetApp()->SetFrameRateCap(30);
        REQUIRE(settings.Render.FrameRateCap != 30);

        auto client {make_client()};
        auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
        ProtoMap proto {client->Hashes.to_hashed_string("ScheduleMap"), client->GetPropertyRegistrar(MapView::ENTITY_TYPE_NAME)};
        proto.SetSize(msize {100, 100});
        client->MousePos = {-1000, -1000};

        // Vertical sync turns the loop's own pacing off, so the same slow frames mean load again
        for (auto [vsync, expected_level] : {pair<bool, int32_t> {false, MODEL_SPRITE_LEVEL_FULL}, {true, MODEL_SPRITE_LEVEL_LOW}}) {
            INFO("vsync " << vsync);
            BakerTests::OverrideSetting(client->Settings->Render.VSync, vsync);
            auto map {make_map(client, &proto)};
            auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
            vector<ptr<CritterHexView>> visible {};

            for (int16_t i {0}; i < 9; i++) {
                visible.emplace_back(add_critter(map, mpos {numeric_cast<int16_t>(48 + i % 3 * 2), numeric_cast<int16_t>(48 + i / 3 * 2)}));
            }

            for (int32_t step {0}; step < 40; step++) {
                coarse_sleep(std::chrono::milliseconds {42});
                client->GameTime.FrameAdvance(true);
                map->Process();
            }

            for (ptr<CritterHexView> cr : visible) {
                cr->GetModel()->RequestRedraw();
            }

            draw(client);

            for (ptr<CritterHexView> cr : visible) {
                REQUIRE(cr->IsMapSpriteVisible());
                CHECK(cr->GetModel()->GetSpriteQuality() == expected_level);
            }
        }
    }
}
#endif

TEST_CASE("ClientEngineStartsAndRegistersEntities")
{
    auto settings {MakeClientTestSettings()};
    auto client {ClientEngineTests::MakeClientEngine(settings)};

    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    CHECK_FALSE(client->IsConnecting());
    CHECK_FALSE(client->IsConnected());
    CHECK_FALSE(static_cast<bool>(client->GetCurPlayer()));
    CHECK_FALSE(static_cast<bool>(client->GetCurLocation()));
    CHECK_FALSE(static_cast<bool>(client->GetCurMap()));

    hstring critter_pid {client->Hashes.to_hashed_string("UnitTestClientCritter")};
    auto critter_proto {client->GetProtoCritter(critter_pid)};
    REQUIRE(static_cast<bool>(critter_proto));

    auto player {safe_alloc::make_refcounted<PlayerView>(client, ident_t {1001})};
    auto critter {safe_alloc::make_refcounted<CritterView>(client, ident_t {1002}, critter_proto)};

    REQUIRE(client->GetEntity(player->GetId()) == player);
    REQUIRE(client->GetEntity(critter->GetId()) == critter);
    CHECK(critter->GetProtoId() == critter_pid);
    CHECK(critter->GetName() == "UnitTestClientCritter_1002");

    critter->DestroySelf();
    player->DestroySelf();

    CHECK_FALSE(static_cast<bool>(client->GetEntity(ident_t {1002})));
    CHECK_FALSE(static_cast<bool>(client->GetEntity(ident_t {1001})));
}

TEST_CASE("ClientScriptMouseGrabRequestPersistsUntilWithdrawn")
{
    auto settings {MakeClientTestSettings()};
    auto client {ClientEngineTests::MakeClientEngine(settings)};

    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    CHECK_FALSE(client->MouseGrabRequested);

    Client_Game_SetMouseGrab(client, true);
    CHECK(client->MouseGrabRequested);

    // Unlike the grab during manual scrolling, the request is not recomputed per frame
    client->MainLoop();
    client->MainLoop();
    CHECK(client->MouseGrabRequested);

    Client_Game_SetMouseGrab(client, false);
    CHECK_FALSE(client->MouseGrabRequested);
}

TEST_CASE("ClientCritterAttachedIdsSnapshotIncludesUnloadedIdsAndSurvivesListChanges")
{
    auto settings {MakeClientTestSettings()};
    auto client {ClientEngineTests::MakeClientEngine(settings)};

    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    hstring critter_pid {client->Hashes.to_hashed_string("UnitTestClientCritter")};
    auto critter_proto {client->GetProtoCritter(critter_pid)};
    REQUIRE(static_cast<bool>(critter_proto));

    auto vehicle {safe_alloc::make_refcounted<CritterView>(client, ident_t {1002}, critter_proto)};
    auto driver {safe_alloc::make_refcounted<CritterView>(client, ident_t {11}, critter_proto)};

    CHECK(Client_Critter_GetAttachedCritterIds(vehicle).empty());

    // The passenger id replicates as a bare id, so its critter is deliberately never created on this client
    vehicle->SetAttachedCritters({driver->GetId(), ident_t {22}});
    CHECK_FALSE(static_cast<bool>(client->GetEntity(ident_t {22})));

    vector<ident_t> snapshot {Client_Critter_GetAttachedCritterIds(vehicle)};
    REQUIRE(snapshot.size() == 2);
    CHECK(snapshot[0] == driver->GetId());
    CHECK(snapshot[1] == ident_t {22});

    // Caller mutations leave the critter intact, and replacing its native list must preserve the old snapshot
    snapshot[0] = ident_t {9999};
    CHECK(vehicle->GetAttachedCritters()[0] == driver->GetId());

    vehicle->SetAttachedCritters({driver->GetId()});
    CHECK(snapshot[0] == ident_t {9999});
    CHECK(snapshot[1] == ident_t {22});
    CHECK(Client_Critter_GetAttachedCritterIds(vehicle).size() == 1);

    vehicle->SetAttachedCritters({});
    CHECK(snapshot.size() == 2);
    CHECK(Client_Critter_GetAttachedCritterIds(vehicle).empty());

    vehicle->DestroySelf();
    driver->DestroySelf();

    CHECK_FALSE(static_cast<bool>(client->GetEntity(ident_t {1002})));
    CHECK_FALSE(static_cast<bool>(client->GetEntity(ident_t {11})));
}

TEST_CASE("ClientDirectMoveHoldPreservesPlaybackUntilTheNextFrame", "[client][movement]")
{
    auto settings {MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Common.DebugFrameTimeCapMs, 5);
    BakerTests::OverrideSetting(settings.ClientMovement.CatchUpRate, 2.0f);
    auto client {ClientEngineTests::MakeClientEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    ProtoMap proto {client->Hashes.to_hashed_string("PlaybackMap"), client->GetPropertyRegistrar(MapView::ENTITY_TYPE_NAME)};
    proto.SetSize(msize {40, 40});
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, make_ptr(&proto), isize32 {320, 200}, nullptr)};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();
    auto cr {map->AddMapperCritter(client->Hashes.to_hashed_string("UnitTestClientCritter"), mpos {20, 20}, mdir {0}, nullptr)};

    auto make_plan {[&] { return safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {120}, vector<mdir> {mdir {0}}, vector<uint16_t> {1}, client->GameTime.GetFrameTime(), timespan::zero, cr->GetHex(), cr->GetHexOffset(), ipos16 {}); }};
    auto advance_frame {[&] {
        coarse_sleep(std::chrono::milliseconds {7});
        client->GameTime.FrameAdvance(true);
    }};

    // A path without a held direction keeps playing even if the script asks to hold it
    nanotime start {client->GameTime.GetFrameTime()};
    auto plan {make_plan()};
    cr->SetMoving(plan);
    advance_frame();
    client->HoldDirectMove(cr);
    cr->SynchronizeMoving();
    timespan played {client->GameTime.GetFrameTime() - start};
    REQUIRE(played > timespan::zero);
    REQUIRE(plan->GetElapsedTime() == played);
    mpos hex {cr->GetHex()};
    ipos16 offset {cr->GetHexOffset()};

    // Exercise the playback side of a direct hold without sending a plan on a disconnected client
    for (int32_t frame {0}; frame < 2; frame++) {
        advance_frame();
        cr->HoldMovingForFrame();
        cr->HoldMovingForFrame();
        cr->SynchronizeMoving();

        REQUIRE(cr->GetMoving() == plan.as_nptr());
        CHECK_FALSE(plan->IsCompleted());
        CHECK(plan->GetElapsedTime() == played);
        CHECK(cr->GetHex() == hex);
        CHECK(cr->GetHexOffset() == offset);
    }

    SECTION("PlaybackMakesUpEachHeldFrameExactlyOnce")
    {
        advance_frame();
        cr->SynchronizeMoving();
        timespan delta {client->GameTime.GetFrameDeltaTime()};
        CHECK(plan->GetElapsedTime() == played + delta + delta);
        CHECK(plan->GetElapsedTime() < client->GameTime.GetFrameTime() - start);

        // Three capped frames cover the two deferred frames including any fractional milliseconds
        for (int32_t frame {0}; frame < 2; frame++) {
            advance_frame();
            cr->SynchronizeMoving();
        }

        CHECK(plan->GetElapsedTime() == client->GameTime.GetFrameTime() - start);
    }

    SECTION("AReplacementServerPlanInheritsNeitherTheHoldNorTheCatchUp")
    {
        auto replacement {make_plan()};
        cr->SetMoving(replacement);
        cr->SetMovingServerPlan(42, 0.0f);
        CHECK(plan->GetCompleteReason() == MovingState::Stopped);

        advance_frame();
        client->HoldDirectMove(cr);
        cr->SynchronizeMoving();
        CHECK(cr->GetMoving() == replacement.as_nptr());
        CHECK(cr->GetMovingServerRevision() == 42);
        CHECK(replacement->GetElapsedTime() == client->GameTime.GetFrameDeltaTime());
    }
}

TEST_CASE("ClientEngineScheduledCallbacksDoNotRunNestedZeroDelayInSamePass")
{
    auto settings {MakeClientTestSettings()};
    auto client {ClientEngineTests::MakeClientEngine(settings)};

    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    int32_t callback_count {0};

    client->ScheduleDelayedCallback(timespan::zero, [&client, &callback_count] {
        callback_count++;

        client->ScheduleDelayedCallback(timespan::zero, [&callback_count] { callback_count++; });
    });

    client->ProcessScheduledCallbacks();
    CHECK(callback_count == 1);

    client->ProcessScheduledCallbacks();
    CHECK(callback_count == 2);
}

TEST_CASE("FontManagerMeasuresAndSplitsText")
{
    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(MakeUnitTestFontResources()))};

    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    // The client binds the engine default font on its own, so metrics answer before any script binds a font
    SECTION("MetricsAnswerForABoundFont")
    {
        CHECK(client->FontMngr.GetLineHeight(FontType::Default) > 0);
        CHECK(client->FontMngr.GetLinesHeight({200, 100}, "one line", FontType::Default) > 0);
        CHECK(client->FontMngr.GetLinesCount({200, 100}, "one line", FontType::Default) == 1);
        CHECK(client->FontMngr.GetLinesCount({40, 200}, "a sentence long enough to wrap over several lines", FontType::Default) > 1);

        CHECK(client->FontMngr.HaveLetter(FontType::Default, uint32_t {'A'}));
        CHECK_FALSE(client->FontMngr.HaveLetter(FontType::Default, uint32_t {0x4E2D}));
    }

    SECTION("SplittingPaginatesWhatDoesNotFitTheRect")
    {
        // Splitting yields rect-sized pages, not individual lines, so text that fits comes back as one entry
        vector<string> single {client->FontMngr.SplitLines(irect32 {0, 0, 200, 100}, "one line", FontType::Default)};
        CHECK(single.size() == 1);

        vector<string> explicit_breaks {client->FontMngr.SplitLines(irect32 {0, 0, 200, 10}, "first\nsecond\nthird", FontType::Default)};
        CHECK(explicit_breaks.size() > 1);

        vector<string> wrapped {client->FontMngr.SplitLines(irect32 {0, 0, 40, 10}, "a sentence long enough to wrap over several lines", FontType::Default)};
        CHECK(wrapped.size() > 1);

        vector<string> empty {client->FontMngr.SplitLines(irect32 {0, 0, 200, 100}, "", FontType::Default)};
        CHECK(empty.empty());
    }

    SECTION("TrailingSkipsPrecedeVerticalClipping")
    {
        RecordingQuadEffect effect {};
        client->FontMngr.BindTrueTypeFont(FontType::Default, {"UnitTestFont.ttf"}, 20, FontOptions {}, {}, AtlasType::IfaceSprites);
        client->FontMngr.SetFontEffect(FontType::Default, make_nptr(&effect));
        auto restore_effect {scope_exit([&client]() noexcept { safe_call([&client] { client->FontMngr.SetFontEffect(FontType::Default, nullptr); }); })};

        TextFormat format {};
        format.Flags = FontFlag::AlignBottom;
        format.SkipLines = 1;
        auto check_line {[&](string_view text, int32_t height, size_t glyphs) {
            isize32 size {};
            int32_t lines {};
            REQUIRE(client->FontMngr.GetTextInfo({200, height}, text, format, size, lines));
            CHECK(lines == 1);
            CHECK(size.height == 20);

            client->FontMngr.DrawText({0, 0, 200, height}, text, ucolor {255, 255, 255, 255}, format);
            client->SprMngr.Flush();
            REQUIRE(effect.Draws.size() == 1);
            CHECK(effect.Draws.front().Vertices.size() == glyphs * 4);
            effect.Draws.clear();
        }};

        check_line("A\nAA", 20, 1);
        check_line("A\nAA\nAAA", 20, 1);
        format.Flags = combine_enum(FontFlag::AlignBottom, FontFlag::KeepTail);
        check_line("A\nAA\nAAA", 20, 2);
        format.SkipLines = 2;
        check_line("A\nAA\nAAA", 40, 1);
        CHECK_THROWS(client->FontMngr.DrawText({0, 0, 200, 20}, "A\nAA", ucolor {255, 255, 255, 255}, format));
    }

    SECTION("RebindingASlotReplacesItsFont")
    {
        int32_t default_height {client->FontMngr.GetLineHeight(FontType::Default)};

        client->FontMngr.BindTrueTypeFont(FontType::Default, {"UnitTestFont.ttf"}, 40, FontOptions {}, {}, AtlasType::IfaceSprites);

        CHECK(client->FontMngr.GetLineHeight(FontType::Default) > default_height);
        CHECK(client->FontMngr.HaveLetter(FontType::Default, uint32_t {'A'}));
        CHECK(client->FontMngr.GetLinesCount({2000, 100}, "rebound line", FontType::Default) == 1);
    }

    SECTION("UnboundSlotsAndMissingFilesAreRejected")
    {
        CHECK_THROWS_AS(client->FontMngr.GetLineHeight(static_cast<FontType>(7)), FontManagerException);
        CHECK_THROWS_AS(client->FontMngr.BindTrueTypeFont(FontType::Default, {"NoSuchFont.ttf"}, 10, FontOptions {}, {}, AtlasType::IfaceSprites), FontManagerException);

        // Skip-if-loaded keeps the font the client bound on startup instead of binding it again
        CHECK_NOTHROW(client->FontMngr.BindDefaultFont(true));
        CHECK(client->FontMngr.GetLineHeight(FontType::Default) > 0);
    }

    SECTION("EffectOverrideAndTeardownAreAddressable")
    {
        CHECK_NOTHROW(client->FontMngr.SetFontEffect(FontType::Default, nullptr));
        CHECK_NOTHROW(client->FontMngr.ClearFonts());
        CHECK_THROWS_AS(client->FontMngr.GetLineHeight(FontType::Default), FontManagerException);
    }
}

TEST_CASE("MultiFrameSpritesPlayAndCopy")
{
    // A single-frame sprite resolves to an atlas sprite, so sheet playback has nothing to run on until the fixture
    // serves a real multi-frame one
    auto settings {MakeClientTestSettings()};

    vector<pair<string, vector<uint8_t>>> sprite_resources {};
    sprite_resources.emplace_back(string {"AnimSheet.png"}, BakerTests::MakeMultiFrameBakedSprite(4, 2, 2, 40));

    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(sprite_resources)))};

    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    auto sheet {client->ResMngr.LoadSprite(client->Hashes.to_hashed_string("AnimSheet.png"), AtlasType::IfaceSprites)};
    REQUIRE(sheet);
    CHECK(sheet->GetSize() == isize32 {2, 2});

    SECTION("PlaybackAdvancesThroughTheFramesAndWrapsWhenLooped")
    {
        REQUIRE_NOTHROW(sheet->PlayDefault());
        CHECK(sheet->IsPlaying());

        // The frame clock is driven by the game time, so the update is run over enough frames to wrap
        for (int32_t frame {0}; frame < 24; frame++) {
            client->GameTime.FrameAdvance(false);
            ignore_unused(sheet->Update());
        }

        CHECK(sheet->IsPlaying());

        // Seeking addresses a frame directly rather than waiting for the clock
        for (float32_t phase : {0.0f, 0.25f, 0.5f, 0.99f, 1.0f}) {
            REQUIRE_NOTHROW(sheet->SetPhase(phase));
            ignore_unused(sheet->Update());
        }

        // A one-shot run stops at the end instead of wrapping
        REQUIRE_NOTHROW(sheet->Play({}, false, false));

        for (int32_t frame {0}; frame < 24; frame++) {
            client->GameTime.FrameAdvance(false);
            ignore_unused(sheet->Update());
        }

        // Reversed playback walks the same frames the other way
        REQUIRE_NOTHROW(sheet->Play({}, true, true));

        for (int32_t frame {0}; frame < 12; frame++) {
            client->GameTime.FrameAdvance(false);
            ignore_unused(sheet->Update());
        }

        REQUIRE_NOTHROW(sheet->Stop());
        CHECK_FALSE(sheet->IsPlaying());
    }

    SECTION("ACopyPlaysIndependentlyOfTheSpriteItWasMadeFrom")
    {
        auto copy {sheet->MakeCopy()};
        REQUIRE(copy);
        CHECK(copy != sheet);

        copy->PlayDefault();
        CHECK(copy->IsPlaying());
        CHECK_FALSE(sheet->IsPlaying());

        for (int32_t frame {0}; frame < 12; frame++) {
            client->GameTime.FrameAdvance(false);
            ignore_unused(copy->Update());
        }

        CHECK(copy->IsPlaying());
    }
}

TEST_CASE("ClientLoadsOneSpriteAngle")
{
    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(BakerTests::MakeAngleSpriteResources()))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    hstring path {client->Hashes.to_hashed_string(BakerTests::ANGLE_SPRITE_PATH)};
    size_t initial_cache_size {client->ResMngr.GetCachedSpriteCount()};

    SECTION("LoadsTheNearestAngleOnly")
    {
        auto angle_90 {client->ResMngr.LoadSprite(path, AtlasType::MapSprites, mdir {95})};
        REQUIRE(angle_90);
        CHECK(angle_90->GetSize() == isize32 {6, 3});
        CHECK(client->ResMngr.GetCachedSpriteCount() == initial_cache_size + 1);

        auto angle_150 {client->ResMngr.LoadSprite(path, AtlasType::MapSprites, mdir {150})};
        REQUIRE(angle_150);
        CHECK(angle_150->GetSize() == isize32 {8, 4});
        CHECK(client->ResMngr.GetCachedSpriteCount() == initial_cache_size + 2);

        // The same angle is served from the cache
        auto angle_90_again {client->ResMngr.LoadSprite(path, AtlasType::MapSprites, mdir {100})};
        REQUIRE(angle_90_again);
        CHECK(angle_90_again->GetSize() == isize32 {6, 3});
        CHECK(client->ResMngr.GetCachedSpriteCount() == initial_cache_size + 2);
    }

    SECTION("PlainLoadResolvesTheAngleNearestToZero")
    {
        auto sprite {client->ResMngr.LoadSprite(path, AtlasType::MapSprites)};
        REQUIRE(sprite);
        CHECK(sprite->GetSize() == isize32 {4, 2});

        // The angle distance is circular, so 350 degrees is closest to 30
        auto wrapped {client->ResMngr.LoadSprite(path, AtlasType::MapSprites, mdir {350})};
        REQUIRE(wrapped);
        CHECK(wrapped->GetSize() == isize32 {4, 2});
        CHECK(client->ResMngr.GetCachedSpriteCount() == initial_cache_size + 1);
    }

    SECTION("SpriteWithoutGeometryIgnoresTheDirection")
    {
        hstring plain_path {client->Hashes.to_hashed_string("gfx/plain.png")};
        auto plain {client->ResMngr.LoadSprite(plain_path, AtlasType::MapSprites)};
        REQUIRE(plain);
        CHECK(plain->GetSize() == isize32 {5, 3});
        CHECK(client->ResMngr.GetCachedSpriteCount() == initial_cache_size + 1);

        auto with_direction {client->ResMngr.LoadSprite(plain_path, AtlasType::MapSprites, mdir {})};
        REQUIRE(with_direction);
        CHECK(with_direction->GetSize() == isize32 {5, 3});

        auto other_direction {client->ResMngr.LoadSprite(plain_path, AtlasType::MapSprites, mdir {150})};
        REQUIRE(other_direction);
        CHECK(other_direction->GetSize() == isize32 {5, 3});
        CHECK(client->ResMngr.GetCachedSpriteCount() == initial_cache_size + 1);
    }

    SECTION("MapItemUsesItsDirectionAndScreenShift")
    {
        auto map_proto {safe_alloc::make_refcounted<ProtoMap>(client->Hashes.to_hashed_string("AngleSpriteMap"), client->GetPropertyRegistrar("Map"))};
        map_proto->SetSize(msize {32, 32});
        auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {9001}, map_proto.as_ptr(), isize32 {320, 200})};
        auto destroy_map {scope_exit([&map]() noexcept {
            safe_call([&map] {
                if (!map->IsDestroyed()) {
                    map->DestroySelf();
                }
            });
        })};

        auto item_proto {safe_alloc::make_refcounted<ProtoItem>(client->Hashes.to_hashed_string("AngleSpriteItem"), client->GetPropertyRegistrar("Item"))};
        item_proto->SetPicMap(path);
        item_proto->SetDir(mdir {150});
        item_proto->SetOffset(ipos16 {10, 20});

        auto item {safe_alloc::make_refcounted<ItemHexView>(map, ident_t {}, item_proto.as_ptr())};
        item->Init();

        REQUIRE(item->GetSprite());
        CHECK(item->GetSprite()->GetSize() == isize32 {8, 4});
        CHECK(item->GetSpriteOffset() == ipos32 {10 - 4, 20 + 6});

        item->DestroySelf();
    }

    SECTION("DirectedAnimationLoadSelectsTheAngleOfTheDirection")
    {
        uint32_t angle_90_id {client->AnimLoad(path, AtlasType::MapSprites, mdir {95})};
        REQUIRE(angle_90_id != 0);
        REQUIRE(client->AnimGetSpr(angle_90_id));
        CHECK(client->AnimGetSpr(angle_90_id)->GetSize() == isize32 {6, 3});
        CHECK(client->AnimGetScreenShift(angle_90_id) == ipos32 {5, 3});

        uint32_t angle_150_id {client->AnimLoad(path, AtlasType::MapSprites, mdir {150})};
        REQUIRE(angle_150_id != 0);
        CHECK(client->AnimGetSpr(angle_150_id)->GetSize() == isize32 {8, 4});
        CHECK(client->AnimGetScreenShift(angle_150_id) == ipos32 {-4, 6});

        // The angle distance is circular, so 350 degrees is closest to 30
        uint32_t wrapped_id {client->AnimLoad(path, AtlasType::MapSprites, mdir {350})};
        REQUIRE(wrapped_id != 0);
        CHECK(client->AnimGetSpr(wrapped_id)->GetSize() == isize32 {4, 2});
        CHECK(client->AnimGetScreenShift(wrapped_id) == ipos32 {2, -1});

        // Each handle owns its own sprite copy
        CHECK(client->AnimGetSpr(angle_90_id) != client->AnimGetSpr(angle_150_id));
    }

    SECTION("DirectedAnimationCacheKeepsTheAnglesApart")
    {
        uint32_t first_id {client->AnimLoad(path, AtlasType::MapSprites, mdir {95})};
        REQUIRE(first_id != 0);
        client->AnimFree(first_id);
        CHECK_FALSE(client->AnimGetSpr(first_id));

        // A freed handle is reused only for the angle it was loaded for
        uint32_t other_id {client->AnimLoad(path, AtlasType::MapSprites, mdir {150})};
        REQUIRE(other_id != 0);
        CHECK(client->AnimGetSpr(other_id)->GetSize() == isize32 {8, 4});
        CHECK(client->AnimGetScreenShift(other_id) == ipos32 {-4, 6});
        client->AnimFree(other_id);

        uint32_t again_id {client->AnimLoad(path, AtlasType::MapSprites, mdir {100})};
        REQUIRE(again_id != 0);
        CHECK(client->AnimGetSpr(again_id)->GetSize() == isize32 {6, 3});
        CHECK(client->AnimGetScreenShift(again_id) == ipos32 {5, 3});
    }

    SECTION("UndirectedAndPlainAnimationLoadsKeepTheirMeaning")
    {
        // Without a direction the angle nearest to zero is shown and no screen shift is carried
        uint32_t undirected_id {client->AnimLoad(path, AtlasType::MapSprites)};
        REQUIRE(undirected_id != 0);
        CHECK(client->AnimGetSpr(undirected_id)->GetSize() == isize32 {4, 2});
        CHECK(client->AnimGetScreenShift(undirected_id) == ipos32 {});

        // A picture without geometry ignores the direction
        hstring plain_path {client->Hashes.to_hashed_string("gfx/plain.png")};
        uint32_t plain_id {client->AnimLoad(plain_path, AtlasType::MapSprites, mdir {150})};
        REQUIRE(plain_id != 0);
        CHECK(client->AnimGetSpr(plain_id)->GetSize() == isize32 {5, 3});
        CHECK(client->AnimGetScreenShift(plain_id) == ipos32 {});

        CHECK(client->AnimGetScreenShift(0) == ipos32 {});
        CHECK(client->AnimGetScreenShift(plain_id + 1000) == ipos32 {});
    }

    SECTION("ScriptLoadMapSpriteTakesTheDirection")
    {
        uint32_t directed_id {Client_Game_LoadMapSprite(client, path, mdir {150})};
        REQUIRE(directed_id != 0);
        CHECK(client->AnimGetSpr(directed_id)->GetSize() == isize32 {8, 4});
        CHECK(client->AnimGetScreenShift(directed_id) == ipos32 {-4, 6});

        uint32_t undirected_id {Client_Game_LoadMapSprite(client, path)};
        REQUIRE(undirected_id != 0);
        CHECK(client->AnimGetSpr(undirected_id)->GetSize() == isize32 {4, 2});

        CHECK(Client_Game_LoadMapSprite(client, client->Hashes.to_hashed_string("gfx/missing.fofrm"), mdir {150}) == 0);
    }

    SECTION("DrawnDirectedSpriteLinesUpWithAPlacedItem")
    {
        auto map_proto {safe_alloc::make_refcounted<ProtoMap>(client->Hashes.to_hashed_string("AngleGhostMap"), client->GetPropertyRegistrar("Map"))};
        map_proto->SetSize(msize {32, 32});
        auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {9002}, map_proto.as_ptr(), isize32 {320, 200})};
        auto destroy_map {scope_exit([&map]() noexcept {
            safe_call([&map] {
                if (!map->IsDestroyed()) {
                    map->DestroySelf();
                }
            });
        })};

        map->InstantScrollTo(mpos {16, 16});
        map->RebuildMap();
        REQUIRE(map->IsHexToDraw(mpos {16, 16}));

        auto item_proto {safe_alloc::make_refcounted<ProtoItem>(client->Hashes.to_hashed_string("AngleGhostItem"), client->GetPropertyRegistrar("Item"))};
        item_proto->SetPicMap(path);
        item_proto->SetDir(mdir {150});
        item_proto->SetOffset(ipos16 {10, 20});

        auto item {safe_alloc::make_refcounted<ItemHexView>(map, ident_t {}, item_proto.as_ptr())};
        item->Init();
        REQUIRE(item->GetSpriteOffset() == ipos32 {10 - 4, 20 + 6});

        // The ghost is drawn with the offset of the placed item, and its sprite carries the shift of the angle
        MapSpriteHolder ghost {};
        ghost.SprId = client->AnimLoad(path, AtlasType::MapSprites, mdir {150});
        ghost.Hex = mpos {16, 16};
        ghost.Offset = ipos32 {10, 20};
        REQUIRE(ghost.SprId != 0);

        REQUIRE_NOTHROW(Client_Map_DrawMapSprite(map, &ghost));
        REQUIRE(ghost.MSpr);

        ipos32 hex_center {GameSettings::MAP_HEX_WIDTH / 2, GameSettings::MAP_HEX_HEIGHT / 2};
        CHECK(ghost.MSpr->GetHexOffset() == hex_center + item->GetSpriteOffset());

        // A handle loaded without a direction is drawn exactly where the script put it
        MapSpriteHolder plain_ghost {};
        plain_ghost.SprId = client->AnimLoad(path, AtlasType::MapSprites);
        plain_ghost.Hex = mpos {16, 16};
        plain_ghost.Offset = ipos32 {10, 20};
        REQUIRE(plain_ghost.SprId != 0);

        REQUIRE_NOTHROW(Client_Map_DrawMapSprite(map, &plain_ghost));
        REQUIRE(plain_ghost.MSpr);
        CHECK(plain_ghost.MSpr->GetHexOffset() == hex_center + ipos32 {10, 20});

        ghost.StopDraw();
        plain_ghost.StopDraw();
        item->DestroySelf();
    }
}

TEST_CASE("AtlasSpriteFillDataSupportsBakedMeshes")
{
    auto settings {MakeClientTestSettings()};
    auto client {ClientEngineTests::MakeClientEngine(settings)};

    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    frect32 atlas_rect {0.25f, 0.5f, 0.5f, 0.25f};
    frect32 draw_rect {100.0f, 200.0f, 20.0f, 40.0f};
    ucolor color_left {10, 20, 30, 40};
    ucolor color_right {110, 120, 130, 140};

    SECTION("Absent mesh keeps the legacy quad")
    {
        auto sprite {safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {10, 10}, ipos32 {}, nullptr, nullptr, atlas_rect, vector<bool> {})};
        auto draw_buf {client->SprMngr.GetRender().CreateDrawBuffer(false)};

        size_t index_count {sprite->FillData(draw_buf, draw_rect, {color_left, color_right})};

        REQUIRE(index_count == 6);
        REQUIRE(draw_buf->VertCount == 4);
        REQUIRE(draw_buf->IndCount == 6);
        CHECK(draw_buf->Indices[0] == 0);
        CHECK(draw_buf->Indices[1] == 1);
        CHECK(draw_buf->Indices[2] == 3);
        CHECK(draw_buf->Indices[3] == 1);
        CHECK(draw_buf->Indices[4] == 2);
        CHECK(draw_buf->Indices[5] == 3);
        CHECK(draw_buf->Vertices[0].Color == color_left);
        CHECK(draw_buf->Vertices[1].Color == color_left);
        CHECK(draw_buf->Vertices[2].Color == color_right);
        CHECK(draw_buf->Vertices[3].Color == color_right);
    }

    SECTION("Explicit empty mesh emits no draw data")
    {
        auto sprite {safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {10, 10}, ipos32 {}, nullptr, nullptr, atlas_rect, vector<bool> {}, SpriteMeshData {})};
        auto draw_buf {client->SprMngr.GetRender().CreateDrawBuffer(false)};

        size_t index_count {sprite->FillData(draw_buf, draw_rect, {color_left, color_right})};

        CHECK(index_count == 0);
        CHECK_FALSE(sprite->ResolveRegion({0.0f, 0.0f}, {1.0f, 1.0f}, draw_rect).has_value());
        CHECK(draw_buf->VertCount == 0);
        CHECK(draw_buf->IndCount == 0);
    }

    SECTION("Mesh maps positions UVs indices and horizontal light colors")
    {
        SpriteMeshData mesh {};
        mesh.SourceSize = {10, 10};
        mesh.Vertices = {{0, 0}, {5, 10}, {10, 0}};
        mesh.Indices = {0, 1, 2};

        auto sprite {safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {10, 10}, ipos32 {}, nullptr, nullptr, atlas_rect, vector<bool> {}, optional<SpriteMeshData> {std::move(mesh)})};
        auto draw_buf {client->SprMngr.GetRender().CreateDrawBuffer(false)};
        draw_buf->Vertices.resize(2);
        draw_buf->VertCount = 2;
        draw_buf->Indices.resize(1);
        draw_buf->Indices[0] = 0;
        draw_buf->IndCount = 1;

        size_t index_count {sprite->FillData(draw_buf, draw_rect, {color_left, color_right})};

        REQUIRE(index_count == 3);
        REQUIRE(draw_buf->VertCount == 5);
        REQUIRE(draw_buf->IndCount == 4);
        CHECK(draw_buf->Indices[1] == 2);
        CHECK(draw_buf->Indices[2] == 3);
        CHECK(draw_buf->Indices[3] == 4);

        const Vertex2D& left {draw_buf->Vertices[2]};
        const Vertex2D& center {draw_buf->Vertices[3]};
        const Vertex2D& right {draw_buf->Vertices[4]};
        CHECK(left.PosX == Catch::Approx(100.0f));
        CHECK(left.PosY == Catch::Approx(200.0f));
        CHECK(left.TexU == Catch::Approx(0.25f));
        CHECK(left.TexV == Catch::Approx(0.5f));
        CHECK(left.Color == color_left);
        CHECK(center.PosX == Catch::Approx(110.0f));
        CHECK(center.PosY == Catch::Approx(240.0f));
        CHECK(center.TexU == Catch::Approx(0.5f));
        CHECK(center.TexV == Catch::Approx(0.75f));
        CHECK(center.Color == (ucolor {60, 70, 80, 90}));
        CHECK(right.PosX == Catch::Approx(120.0f));
        CHECK(right.PosY == Catch::Approx(200.0f));
        CHECK(right.TexU == Catch::Approx(0.75f));
        CHECK(right.TexV == Catch::Approx(0.5f));
        CHECK(right.Color == color_right);
    }

    SECTION("Cropped mesh preserves source-relative horizontal light colors")
    {
        SpriteMeshData mesh {};
        mesh.SourceSize = {10, 10};
        mesh.SourceOffset = {2, 0};
        mesh.Vertices = {{0, 0}, {3, 10}, {6, 0}};
        mesh.Indices = {0, 1, 2};

        auto sprite {safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {6, 10}, ipos32 {}, nullptr, nullptr, atlas_rect, vector<bool> {}, optional<SpriteMeshData> {std::move(mesh)})};
        auto draw_buf {client->SprMngr.GetRender().CreateDrawBuffer(false)};

        CHECK(sprite->GetSize() == isize32 {10, 10});
        CHECK(sprite->GetOffset() == ipos32 {});
        REQUIRE(sprite->FillData(draw_buf, draw_rect, {color_left, color_right}) == 3);
        REQUIRE(draw_buf->VertCount == 3);
        CHECK(draw_buf->Vertices[0].PosX == Catch::Approx(104.0f));
        CHECK(draw_buf->Vertices[1].PosX == Catch::Approx(110.0f));
        CHECK(draw_buf->Vertices[2].PosX == Catch::Approx(116.0f));
        CHECK(draw_buf->Vertices[0].TexU == Catch::Approx(0.25f));
        CHECK(draw_buf->Vertices[1].TexU == Catch::Approx(0.5f));
        CHECK(draw_buf->Vertices[2].TexU == Catch::Approx(0.75f));
        CHECK(draw_buf->Vertices[0].Color == (ucolor {30, 40, 50, 60}));
        CHECK(draw_buf->Vertices[1].Color == (ucolor {60, 70, 80, 90}));
        CHECK(draw_buf->Vertices[2].Color == (ucolor {90, 100, 110, 120}));
    }

    SECTION("Cropped mesh region preserves logical source coordinates")
    {
        SpriteMeshData mesh {};
        mesh.SourceSize = {10, 10};
        mesh.SourceOffset = {2, 3};
        mesh.Vertices = {{0, 0}, {6, 0}, {0, 5}};
        mesh.Indices = {0, 1, 2};

        auto sprite {safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {6, 5}, ipos32 {}, nullptr, nullptr, atlas_rect, vector<bool> {}, optional<SpriteMeshData> {std::move(mesh)})};
        auto draw_buf {client->SprMngr.GetRender().CreateDrawBuffer(false)};
        optional<AtlasSpriteRegion> region {sprite->ResolveRegion({0.0f, 0.0f}, {1.0f, 1.0f}, draw_rect)};

        REQUIRE(region.has_value());
        CHECK(region->DrawRect.x == Catch::Approx(104.0f));
        CHECK(region->DrawRect.y == Catch::Approx(212.0f));
        CHECK(region->DrawRect.width == Catch::Approx(12.0f));
        CHECK(region->DrawRect.height == Catch::Approx(20.0f));
        CHECK(region->TextureRect.x == Catch::Approx(0.25f));
        CHECK(region->TextureRect.y == Catch::Approx(0.5f));
        CHECK(region->TextureRect.width == Catch::Approx(0.5f));
        CHECK(region->TextureRect.height == Catch::Approx(0.25f));
        REQUIRE(sprite->FillRegionData(draw_buf, {0.0f, 0.0f}, {1.0f, 1.0f}, draw_rect, color_left) == 6);
        REQUIRE(draw_buf->VertCount == 4);
        CHECK(draw_buf->Vertices[0].PosX == Catch::Approx(104.0f));
        CHECK(draw_buf->Vertices[0].PosY == Catch::Approx(232.0f));
        CHECK(draw_buf->Vertices[0].TexU == Catch::Approx(0.25f));
        CHECK(draw_buf->Vertices[0].TexV == Catch::Approx(0.75f));
        CHECK(draw_buf->Vertices[1].PosX == Catch::Approx(104.0f));
        CHECK(draw_buf->Vertices[1].PosY == Catch::Approx(212.0f));
        CHECK(draw_buf->Vertices[1].TexU == Catch::Approx(0.25f));
        CHECK(draw_buf->Vertices[1].TexV == Catch::Approx(0.5f));
        CHECK(draw_buf->Vertices[2].PosX == Catch::Approx(116.0f));
        CHECK(draw_buf->Vertices[2].PosY == Catch::Approx(212.0f));
        CHECK(draw_buf->Vertices[2].TexU == Catch::Approx(0.75f));
        CHECK(draw_buf->Vertices[2].TexV == Catch::Approx(0.5f));
    }

    SECTION("Expanded mesh region clips atlas padding outside the logical source")
    {
        SpriteMeshData mesh {};
        mesh.SourceSize = {10, 10};
        mesh.SourceOffset = {-2, -1};
        mesh.Vertices = {{0, 0}, {14, 0}, {0, 13}};
        mesh.Indices = {0, 1, 2};

        auto sprite {safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {14, 13}, ipos32 {}, nullptr, nullptr, atlas_rect, vector<bool> {}, optional<SpriteMeshData> {std::move(mesh)})};
        auto draw_buf {client->SprMngr.GetRender().CreateDrawBuffer(false)};
        optional<AtlasSpriteRegion> region {sprite->ResolveRegion({0.0f, 0.0f}, {1.0f, 1.0f}, draw_rect)};

        REQUIRE(region.has_value());
        CHECK(region->DrawRect.x == Catch::Approx(100.0f));
        CHECK(region->DrawRect.y == Catch::Approx(200.0f));
        CHECK(region->DrawRect.width == Catch::Approx(20.0f));
        CHECK(region->DrawRect.height == Catch::Approx(40.0f));
        CHECK(region->TextureRect.x == Catch::Approx(0.25f + 0.5f * 2.0f / 14.0f));
        CHECK(region->TextureRect.y == Catch::Approx(0.5f + 0.25f / 13.0f));
        CHECK(region->TextureRect.width == Catch::Approx(0.5f * 10.0f / 14.0f));
        CHECK(region->TextureRect.height == Catch::Approx(0.25f * 10.0f / 13.0f));
        REQUIRE(sprite->FillRegionData(draw_buf, {0.0f, 0.0f}, {1.0f, 1.0f}, draw_rect, color_left) == 6);
        REQUIRE(draw_buf->VertCount == 4);
        CHECK(draw_buf->Vertices[0].PosX == Catch::Approx(100.0f));
        CHECK(draw_buf->Vertices[0].PosY == Catch::Approx(240.0f));
        CHECK(draw_buf->Vertices[0].TexU == Catch::Approx(0.25f + 0.5f * 2.0f / 14.0f));
        CHECK(draw_buf->Vertices[0].TexV == Catch::Approx(0.5f + 0.25f * 11.0f / 13.0f));
        CHECK(draw_buf->Vertices[2].PosX == Catch::Approx(120.0f));
        CHECK(draw_buf->Vertices[2].PosY == Catch::Approx(200.0f));
        CHECK(draw_buf->Vertices[2].TexU == Catch::Approx(0.25f + 0.5f * 12.0f / 14.0f));
        CHECK(draw_buf->Vertices[2].TexV == Catch::Approx(0.5f + 0.25f / 13.0f));
    }

    SECTION("Partial logical region intersects the cropped atlas frame")
    {
        SpriteMeshData mesh {};
        mesh.SourceSize = {10, 10};
        mesh.SourceOffset = {2, 3};
        mesh.Vertices = {{0, 0}, {6, 0}, {0, 5}};
        mesh.Indices = {0, 1, 2};

        auto sprite {safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {6, 5}, ipos32 {}, nullptr, nullptr, atlas_rect, vector<bool> {}, optional<SpriteMeshData> {std::move(mesh)})};
        optional<AtlasSpriteRegion> region {sprite->ResolveRegion({0.1f, 0.2f}, {0.5f, 0.6f}, draw_rect)};

        REQUIRE(region.has_value());
        CHECK(region->DrawRect.x == Catch::Approx(105.0f));
        CHECK(region->DrawRect.y == Catch::Approx(210.0f));
        CHECK(region->DrawRect.width == Catch::Approx(15.0f));
        CHECK(region->DrawRect.height == Catch::Approx(30.0f));
        CHECK(region->TextureRect.x == Catch::Approx(0.25f));
        CHECK(region->TextureRect.y == Catch::Approx(0.5f));
        CHECK(region->TextureRect.width == Catch::Approx(0.25f));
        CHECK(region->TextureRect.height == Catch::Approx(0.15f));
    }

    SECTION("Live atlas allocation observes sprite mesh metadata for dump lifetime")
    {
        TextureAtlasLayout layout {{12, 12}};
        auto atlas_allocation {layout.Allocate({12, 12})};
        REQUIRE(atlas_allocation);
        nptr<TextureAtlasLayout::Allocation> allocation_observer {atlas_allocation.as_nptr()};
        SpriteMeshData mesh {};
        mesh.SourceSize = {10, 10};
        mesh.Vertices = {{0, 0}, {5, 5}, {10, 0}};
        mesh.Indices = {0, 1, 2};

        {
            auto sprite {safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {10, 10}, ipos32 {}, nullptr, std::move(atlas_allocation), atlas_rect, vector<bool> {}, optional<SpriteMeshData> {std::move(mesh)})};
            auto draw_buf {client->SprMngr.GetRender().CreateDrawBuffer(false)};

            REQUIRE(allocation_observer->GetSpriteMesh());
            CHECK(allocation_observer->GetSpriteMesh()->Vertices.size() == 3);
            CHECK(sprite->FillData(draw_buf, draw_rect, {color_left, color_right}) == 3);
        }

        CHECK_FALSE(allocation_observer->IsActive());
        CHECK_FALSE(allocation_observer->GetSpriteMesh());
    }

    SECTION("Moving an atlas sprite rebinds the allocation mesh observer")
    {
        TextureAtlasLayout layout {{12, 12}};
        auto atlas_allocation {layout.Allocate({12, 12})};
        REQUIRE(atlas_allocation);
        nptr<TextureAtlasLayout::Allocation> allocation_observer {atlas_allocation.as_nptr()};
        SpriteMeshData mesh {};
        mesh.SourceSize = {10, 10};
        mesh.Vertices = {{0, 0}, {5, 5}, {10, 0}};
        mesh.Indices = {0, 1, 2};

        {
            AtlasSprite source {&client->SprMngr, isize32 {10, 10}, ipos32 {}, nullptr, std::move(atlas_allocation), atlas_rect, vector<bool> {}, optional<SpriteMeshData> {std::move(mesh)}};
            nptr<const SpriteMeshData> source_mesh {allocation_observer->GetSpriteMesh()};
            AtlasSprite moved {std::move(source)};

            REQUIRE(allocation_observer->GetSpriteMesh());
            CHECK(allocation_observer->GetSpriteMesh() != source_mesh);
            auto draw_buf {client->SprMngr.GetRender().CreateDrawBuffer(false)};
            CHECK(moved.FillData(draw_buf, draw_rect, {color_left, color_right}) == 3);
        }

        CHECK_FALSE(allocation_observer->IsActive());
        CHECK_FALSE(allocation_observer->GetSpriteMesh());
    }
}

TEST_CASE("DefaultSpriteFactoryValidatesBakedMeshPayload")
{
    auto settings {MakeClientTestSettings()};
    auto client {ClientEngineTests::MakeClientEngine(settings)};

    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    SpriteMeshData mesh {};
    mesh.SourceSize = {2, 2};
    mesh.Vertices = {{0, 0}, {2, 0}, {0, 2}};
    mesh.Indices = {0, 1, 2};

    vector<uint8_t> valid_blob {BakerTests::MakeMinimalBakedSprite(2, 2, SpriteMeshKind::Mesh, mesh)};
    SpriteMeshData cropped_mesh {};
    cropped_mesh.SourceSize = {4, 3};
    cropped_mesh.SourceOffset = {1, -1};
    cropped_mesh.Vertices = {{0, 0}, {3, 0}, {0, 3}};
    cropped_mesh.Indices = {0, 1, 2};
    static_assert(SPRITE_RESOURCE_VERSION == 4);
    constexpr size_t mesh_kind_offset {32 + 2 * 2 * sizeof(ucolor)};
    constexpr size_t mesh_vertex_count_offset {mesh_kind_offset + 1};
    constexpr size_t mesh_index_count_offset {mesh_vertex_count_offset + sizeof(uint16_t)};
    constexpr size_t mesh_source_size_offset {mesh_index_count_offset + sizeof(uint32_t)};
    constexpr size_t mesh_source_offset_offset {mesh_source_size_offset + sizeof(uint16_t) * 2};
    constexpr size_t mesh_vertices_offset {mesh_source_offset_offset + sizeof(int32_t) * 2};
    constexpr size_t mesh_indices_offset {mesh_vertices_offset + 3 * sizeof(uint16_t) * 2};

    auto write_u16 {[](vector<uint8_t>& data, size_t offset, uint16_t value) {
        data[offset] = numeric_cast<uint8_t>(value & 0xFF);
        data[offset + 1] = numeric_cast<uint8_t>(value >> 8);
    }};

    auto write_u32 {[](vector<uint8_t>& data, size_t offset, uint32_t value) {
        data[offset] = numeric_cast<uint8_t>(value & 0xFF);
        data[offset + 1] = numeric_cast<uint8_t>((value >> 8) & 0xFF);
        data[offset + 2] = numeric_cast<uint8_t>((value >> 16) & 0xFF);
        data[offset + 3] = numeric_cast<uint8_t>(value >> 24);
    }};

    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("PolygonSpriteResources")};
    source->AddFile("Quad.png", BakerTests::MakeMinimalBakedSprite(2, 2));
    source->AddFile("Empty.png", BakerTests::MakeMinimalBakedSprite(2, 2, SpriteMeshKind::Empty));
    source->AddFile("ValidMesh.png", valid_blob);
    source->AddFile("CroppedMesh.png", BakerTests::MakeMinimalBakedSprite(3, 3, SpriteMeshKind::Mesh, cropped_mesh));

    vector<uint8_t> bad_version {valid_blob};
    bad_version[1]++;
    source->AddFile("BadVersion.png", std::move(bad_version));

    vector<uint8_t> bad_kind {valid_blob};
    bad_kind[mesh_kind_offset] = 0xFF;
    source->AddFile("BadKind.png", std::move(bad_kind));

    vector<uint8_t> bad_vertex_count {valid_blob};
    write_u16(bad_vertex_count, mesh_vertex_count_offset, uint16_t {2});
    source->AddFile("BadVertexCount.png", std::move(bad_vertex_count));

    vector<uint8_t> bad_index_count {valid_blob};
    write_u32(bad_index_count, mesh_index_count_offset, uint32_t {4});
    source->AddFile("BadIndexCount.png", std::move(bad_index_count));

    vector<uint8_t> implausible_index_count {valid_blob};
    write_u32(implausible_index_count, mesh_index_count_offset, uint32_t {21});
    source->AddFile("ImplausibleIndexCount.png", std::move(implausible_index_count));

    vector<uint8_t> bad_source_size {valid_blob};
    write_u16(bad_source_size, mesh_source_size_offset, uint16_t {0});
    source->AddFile("BadSourceSize.png", std::move(bad_source_size));

    vector<uint8_t> bad_source_offset {valid_blob};
    write_u32(bad_source_offset, mesh_source_offset_offset, uint32_t {2});
    source->AddFile("BadSourceOffset.png", std::move(bad_source_offset));

    vector<uint8_t> bad_coordinate {valid_blob};
    write_u16(bad_coordinate, mesh_vertices_offset, uint16_t {3});
    source->AddFile("BadCoordinate.png", std::move(bad_coordinate));

    vector<uint8_t> bad_index {valid_blob};
    write_u16(bad_index, mesh_indices_offset, uint16_t {3});
    source->AddFile("BadIndex.png", std::move(bad_index));

    vector<uint8_t> degenerate_triangle {valid_blob};
    write_u16(degenerate_triangle, mesh_vertices_offset + 2 * sizeof(uint16_t) * 2, uint16_t {1});
    write_u16(degenerate_triangle, mesh_vertices_offset + 2 * sizeof(uint16_t) * 2 + sizeof(uint16_t), uint16_t {0});
    source->AddFile("DegenerateTriangle.png", std::move(degenerate_triangle));

    SpriteMeshData inconsistent_winding_mesh {};
    inconsistent_winding_mesh.Vertices = {{0, 0}, {2, 0}, {0, 2}, {2, 2}};
    inconsistent_winding_mesh.Indices = {0, 1, 2, 1, 2, 3};
    source->AddFile("InconsistentWinding.png", BakerTests::MakeMinimalBakedSprite(2, 2, SpriteMeshKind::Mesh, inconsistent_winding_mesh));

    vector<uint8_t> trailing_data {valid_blob};
    trailing_data.emplace_back(uint8_t {0});
    source->AddFile("TrailingData.png", std::move(trailing_data));

    vector<uint8_t> truncated_payload {valid_blob};
    truncated_payload.resize(mesh_indices_offset);
    source->AddFile("TruncatedPayload.png", std::move(truncated_payload));

    client->ResMngr.GetResources()->AddCustomSource(std::move(source));
    DefaultSpriteFactory factory {&client->SprMngr, &client->ResMngr};
    auto load {[&client, &factory](string_view path) { return factory.LoadSprite(client->Hashes.to_hashed_string(path), AtlasType::MapSprites); }};

    auto valid_sprite {load("ValidMesh.png")};
    REQUIRE(static_cast<bool>(valid_sprite));
    auto valid_draw_buf {client->SprMngr.GetRender().CreateDrawBuffer(false)};
    CHECK(valid_sprite->FillData(valid_draw_buf, frect32 {0.0f, 0.0f, 2.0f, 2.0f}, {ucolor {0, 0, 0}, ucolor {255, 255, 255}}) == 3);

    auto cropped_sprite {load("CroppedMesh.png")};
    REQUIRE(cropped_sprite);
    CHECK(cropped_sprite->GetSize() == cropped_mesh.SourceSize);
    CHECK(cropped_sprite->GetOffset() == ipos32 {0, 1});
    CHECK_FALSE(cropped_sprite->IsHitTest({0, 0}));
    CHECK(cropped_sprite->IsHitTest({1, 0}));
    CHECK(cropped_sprite->IsHitTest({3, 1}));
    CHECK_FALSE(cropped_sprite->IsHitTest({3, 2}));
    auto cropped_draw_buf {client->SprMngr.GetRender().CreateDrawBuffer(false)};
    REQUIRE(cropped_sprite->FillData(cropped_draw_buf, frect32 {0.0f, 0.0f, 4.0f, 3.0f}, {ucolor {0, 0, 0}, ucolor {255, 255, 255}}) == 3);
    REQUIRE(cropped_draw_buf->VertCount == 3);
    CHECK(cropped_draw_buf->Vertices[0].PosX == Catch::Approx(1.0f));
    CHECK(cropped_draw_buf->Vertices[0].PosY == Catch::Approx(-1.0f));
    CHECK(cropped_draw_buf->Vertices[1].PosX == Catch::Approx(4.0f));
    CHECK(cropped_draw_buf->Vertices[1].PosY == Catch::Approx(-1.0f));
    CHECK(cropped_draw_buf->Vertices[2].PosX == Catch::Approx(1.0f));
    CHECK(cropped_draw_buf->Vertices[2].PosY == Catch::Approx(2.0f));

    auto restored_image {client->ResMngr.LoadSpriteAsQuad(client->Hashes.to_hashed_string("CroppedMesh.png"), AtlasType::IfaceSprites)};
    REQUIRE(restored_image);
    CHECK(restored_image->GetSize() == cropped_mesh.SourceSize);
    CHECK(restored_image->GetAtlasRect().width * restored_image->GetAtlas()->GetTexture()->SizeData[0] == Catch::Approx(4.0f));
    CHECK(restored_image->GetAtlasRect().height * restored_image->GetAtlas()->GetTexture()->SizeData[1] == Catch::Approx(3.0f));
    optional<AtlasSpriteRegion> restored_region {restored_image->ResolveRegion({0.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 0.0f, 4.0f, 3.0f})};
    REQUIRE(restored_region.has_value());
    CHECK(restored_region->DrawRect == frect32 {0.0f, 0.0f, 4.0f, 3.0f});
    CHECK(restored_region->TextureRect == restored_image->GetAtlasRect());
    auto restored_draw_buf {client->SprMngr.GetRender().CreateDrawBuffer(false)};
    CHECK(restored_image->FillData(restored_draw_buf, frect32 {0.0f, 0.0f, 4.0f, 3.0f}, {ucolor {0, 0, 0}, ucolor {255, 255, 255}}) == 6);

    auto quad_sprite {load("Quad.png")};
    REQUIRE(static_cast<bool>(quad_sprite));
    auto quad_draw_buf {client->SprMngr.GetRender().CreateDrawBuffer(false)};
    CHECK(quad_sprite->FillData(quad_draw_buf, frect32 {0.0f, 0.0f, 2.0f, 2.0f}, {ucolor {0, 0, 0}, ucolor {255, 255, 255}}) == 6);

    auto empty_sprite {load("Empty.png")};
    REQUIRE(static_cast<bool>(empty_sprite));
    auto empty_draw_buf {client->SprMngr.GetRender().CreateDrawBuffer(false)};
    CHECK(empty_sprite->FillData(empty_draw_buf, frect32 {0.0f, 0.0f, 2.0f, 2.0f}, {ucolor {0, 0, 0}, ucolor {255, 255, 255}}) == 0);

    CHECK_THROWS(load("BadVersion.png"));
    CHECK_THROWS(load("BadKind.png"));
    CHECK_THROWS(load("BadVertexCount.png"));
    CHECK_THROWS(load("BadIndexCount.png"));
    CHECK_THROWS(load("ImplausibleIndexCount.png"));
    CHECK_THROWS(load("BadSourceSize.png"));
    CHECK_THROWS(load("BadSourceOffset.png"));
    CHECK_THROWS(load("BadCoordinate.png"));
    CHECK_THROWS(load("BadIndex.png"));
    CHECK_THROWS(load("DegenerateTriangle.png"));
    CHECK_THROWS(load("InconsistentWinding.png"));
    CHECK_THROWS(load("TrailingData.png"));
    CHECK_THROWS(load("TruncatedPayload.png"));
}

TEST_CASE("SpriteManagerTilesTheCurrentSheetFrameWithTheSheetEffect")
{
    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources({{"Pattern.png", BakerTests::MakeMultiFrameBakedSprite(2, 4, 3)}}))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    RecordingQuadEffect effect {};
    auto sprite {client->ResMngr.LoadSprite("Pattern.png", AtlasType::IfaceSprites)};
    REQUIRE(sprite);
    auto sheet {sprite.dyn_cast<SpriteSheet>()};
    REQUIRE(sheet);
    sheet->SetDrawEffect(make_nptr(&effect));

    for (float32_t phase : {0.0f, 1.0f}) {
        CAPTURE(phase);
        sheet->SetPhase(phase);
        auto frame {sheet->GetCurrentSprite().dyn_cast<const AtlasSprite>()};
        REQUIRE(frame);
        frect32 uv {frame->GetAtlasRect()};

        client->SprMngr.DrawSpritePattern(sprite, {10, 20}, {7, 5}, {4, 3}, ucolor {255, 255, 255, 255});
        client->SprMngr.Flush();
        REQUIRE(effect.Draws.size() == 1);
        const auto& draw {effect.Draws.front()};
        REQUIRE(draw.Vertices.size() == 16);
        CHECK(draw.Indices.size() == 24);
        CHECK(draw.CustomTexture == frame->GetBatchTexture());
        CHECK(draw.Vertices[1].TexU == Catch::Approx(uv.x));
        CHECK(draw.Vertices[1].TexV == Catch::Approx(uv.y));
        CHECK(draw.Vertices[15].TexU == Catch::Approx(uv.x + uv.width * 0.75f));
        CHECK(draw.Vertices[15].TexV == Catch::Approx(uv.y + uv.height * 2.0f / 3.0f));
        effect.Draws.clear();
    }
}

TEST_CASE("SpriteManagerMapsPolygonAtlasPatternsAndPaddedEffects")
{
    SpriteMeshData mesh {};
    mesh.SourceSize = {4, 3};
    mesh.SourceOffset = {1, 0};
    mesh.Vertices = {{0, 0}, {3, 0}, {0, 3}};
    mesh.Indices = {0, 1, 2};

    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources({{"PatternMesh.png", BakerTests::MakeMinimalBakedSprite(3, 3, SpriteMeshKind::Mesh, mesh)}}))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    RecordingQuadEffect effect {};

    auto sprite {client->ResMngr.LoadSprite("PatternMesh.png", AtlasType::IfaceSprites)};
    REQUIRE(sprite);
    auto atlas_sprite {sprite.dyn_cast<AtlasSprite>()};
    REQUIRE(atlas_sprite);
    sprite->SetDrawEffect(make_nptr(&effect));

    client->SprMngr.DrawSpritePattern(sprite, {10, 20}, {7, 5}, {4, 3}, ucolor {255, 255, 255, 255});
    client->SprMngr.Flush();

    REQUIRE(effect.Draws.size() == 1);
    const RecordedQuadDraw& pattern_draw {effect.Draws.front()};
    REQUIRE(pattern_draw.Vertices.size() == 16);
    REQUIRE(pattern_draw.Indices.size() == 24);
    CHECK(pattern_draw.StartIndex == 0);
    REQUIRE(pattern_draw.IndicesToDraw.has_value());
    CHECK(*pattern_draw.IndicesToDraw == 24);
    CHECK(pattern_draw.CustomTexture == atlas_sprite->GetBatchTexture());

    frect32 atlas_rect {atlas_sprite->GetAtlasRect()};
    auto check_quad {[](const RecordedQuadDraw& draw, size_t vertex, frect32 draw_rect, frect32 texture_rect) {
        REQUIRE(vertex + 3 < draw.Vertices.size());
        CHECK(draw.Vertices[vertex + 0].PosX == Catch::Approx(draw_rect.x));
        CHECK(draw.Vertices[vertex + 0].PosY == Catch::Approx(draw_rect.y + draw_rect.height));
        CHECK(draw.Vertices[vertex + 0].TexU == Catch::Approx(texture_rect.x));
        CHECK(draw.Vertices[vertex + 0].TexV == Catch::Approx(texture_rect.y + texture_rect.height));
        CHECK(draw.Vertices[vertex + 1].PosX == Catch::Approx(draw_rect.x));
        CHECK(draw.Vertices[vertex + 1].PosY == Catch::Approx(draw_rect.y));
        CHECK(draw.Vertices[vertex + 1].TexU == Catch::Approx(texture_rect.x));
        CHECK(draw.Vertices[vertex + 1].TexV == Catch::Approx(texture_rect.y));
        CHECK(draw.Vertices[vertex + 2].PosX == Catch::Approx(draw_rect.x + draw_rect.width));
        CHECK(draw.Vertices[vertex + 2].PosY == Catch::Approx(draw_rect.y));
        CHECK(draw.Vertices[vertex + 2].TexU == Catch::Approx(texture_rect.x + texture_rect.width));
        CHECK(draw.Vertices[vertex + 2].TexV == Catch::Approx(texture_rect.y));
        CHECK(draw.Vertices[vertex + 3].PosX == Catch::Approx(draw_rect.x + draw_rect.width));
        CHECK(draw.Vertices[vertex + 3].PosY == Catch::Approx(draw_rect.y + draw_rect.height));
        CHECK(draw.Vertices[vertex + 3].TexU == Catch::Approx(texture_rect.x + texture_rect.width));
        CHECK(draw.Vertices[vertex + 3].TexV == Catch::Approx(texture_rect.y + texture_rect.height));
    }};

    check_quad(pattern_draw, 0, {11.0f, 20.0f, 3.0f, 3.0f}, atlas_rect);
    check_quad(pattern_draw, 4, {15.0f, 20.0f, 2.0f, 3.0f}, {atlas_rect.x, atlas_rect.y, atlas_rect.width * 2.0f / 3.0f, atlas_rect.height});
    check_quad(pattern_draw, 8, {11.0f, 23.0f, 3.0f, 2.0f}, {atlas_rect.x, atlas_rect.y, atlas_rect.width, atlas_rect.height * 2.0f / 3.0f});
    check_quad(pattern_draw, 12, {15.0f, 23.0f, 2.0f, 2.0f}, {atlas_rect.x, atlas_rect.y, atlas_rect.width * 2.0f / 3.0f, atlas_rect.height * 2.0f / 3.0f});

    effect.Draws.clear();
    REQUIRE(client->SprMngr.DrawSpriteRegion(sprite, {0.0f, 0.0f}, {1.0f, 1.0f}, {50.0f, 60.0f}, {4.0f, 3.0f}, ucolor {255, 255, 255, 255}));
    client->SprMngr.Flush();
    REQUIRE(effect.Draws.size() == 1);
    const RecordedQuadDraw& region_draw {effect.Draws.front()};
    REQUIRE(region_draw.Vertices.size() == 4);
    REQUIRE(region_draw.Indices.size() == 6);
    check_quad(region_draw, 0, {51.0f, 60.0f, 3.0f, 3.0f}, atlas_rect);

    effect.Draws.clear();
    effect.SpriteBorderBuf.reset();
    constexpr int32_t padding {2};
    client->SprMngr.DrawSpriteWithEffect(sprite, {100, 200}, ucolor {255, 255, 255, 255}, make_ptr(&effect), padding);

    REQUIRE(effect.Draws.size() == 1);
    const RecordedQuadDraw& effect_draw {effect.Draws.front()};
    REQUIRE(effect_draw.Vertices.size() == 4);
    REQUIRE(effect_draw.Indices.size() == 6);
    CHECK(effect_draw.StartIndex == 0);
    CHECK_FALSE(effect_draw.IndicesToDraw.has_value());
    CHECK(effect_draw.CustomTexture == atlas_sprite->GetBatchTexture());

    float32_t texture_padding_x {atlas_sprite->GetAtlas()->GetTexture()->SizeData[2] * numeric_cast<float32_t>(padding)};
    float32_t texture_padding_y {atlas_sprite->GetAtlas()->GetTexture()->SizeData[3] * numeric_cast<float32_t>(padding)};
    frect32 effect_draw_rect {99.0f, 198.0f, 7.0f, 7.0f};
    frect32 effect_texture_rect {atlas_rect.x - texture_padding_x, atlas_rect.y - texture_padding_y, atlas_rect.width + texture_padding_x * 2.0f, atlas_rect.height + texture_padding_y * 2.0f};

    CHECK(effect_draw.Vertices[0].PosX == Catch::Approx(effect_draw_rect.x));
    CHECK(effect_draw.Vertices[0].PosY == Catch::Approx(effect_draw_rect.y + effect_draw_rect.height));
    CHECK(effect_draw.Vertices[0].TexU == Catch::Approx(effect_texture_rect.x));
    CHECK(effect_draw.Vertices[0].TexV == Catch::Approx(effect_texture_rect.y + effect_texture_rect.height));
    CHECK(effect_draw.Vertices[1].PosX == Catch::Approx(effect_draw_rect.x));
    CHECK(effect_draw.Vertices[1].PosY == Catch::Approx(effect_draw_rect.y));
    CHECK(effect_draw.Vertices[1].TexU == Catch::Approx(effect_texture_rect.x));
    CHECK(effect_draw.Vertices[1].TexV == Catch::Approx(effect_texture_rect.y));
    CHECK(effect_draw.Vertices[2].PosX == Catch::Approx(effect_draw_rect.x + effect_draw_rect.width));
    CHECK(effect_draw.Vertices[2].PosY == Catch::Approx(effect_draw_rect.y));
    CHECK(effect_draw.Vertices[2].TexU == Catch::Approx(effect_texture_rect.x + effect_texture_rect.width));
    CHECK(effect_draw.Vertices[2].TexV == Catch::Approx(effect_texture_rect.y));
    CHECK(effect_draw.Vertices[3].PosX == Catch::Approx(effect_draw_rect.x + effect_draw_rect.width));
    CHECK(effect_draw.Vertices[3].PosY == Catch::Approx(effect_draw_rect.y + effect_draw_rect.height));
    CHECK(effect_draw.Vertices[3].TexU == Catch::Approx(effect_texture_rect.x + effect_texture_rect.width));
    CHECK(effect_draw.Vertices[3].TexV == Catch::Approx(effect_texture_rect.y + effect_texture_rect.height));

    REQUIRE(effect.SpriteBorderBuf.has_value());
    CHECK(effect.SpriteBorderBuf->SpriteBorder[0] == Catch::Approx(atlas_rect.x));
    CHECK(effect.SpriteBorderBuf->SpriteBorder[1] == Catch::Approx(atlas_rect.y));
    CHECK(effect.SpriteBorderBuf->SpriteBorder[2] == Catch::Approx(atlas_rect.x + atlas_rect.width));
    CHECK(effect.SpriteBorderBuf->SpriteBorder[3] == Catch::Approx(atlas_rect.y + atlas_rect.height));
    sprite->SetDrawEffect(nullptr);
}

TEST_CASE("SpriteWireframeRendersThroughPrimitiveOverlay")
{
    auto settings {MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Render.DrawWireframe, true);
    auto client {ClientEngineTests::MakeClientEngine(settings)};

    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    SpriteMeshData mesh {};
    mesh.SourceSize = {10, 10};
    mesh.Vertices = {{0, 0}, {5, 10}, {10, 0}};
    mesh.Indices = {0, 1, 2};

    auto [atlas, atlas_allocation, atlas_pos] {client->SprMngr.GetAtlasMngr()->FindAtlasPlace(AtlasType::OneImage, {10, 10})};
    CHECK(atlas->GetSize() == isize32 {12, 12});
    CHECK(atlas_pos == ipos32 {1, 1});
    CHECK(atlas_allocation->GetPosition() == ipos32 {0, 0});
    CHECK(atlas_allocation->GetSize() == isize32 {12, 12});
    frect32 sprite_atlas_rect {
        numeric_cast<float32_t>(atlas_pos.x) / numeric_cast<float32_t>(atlas->GetSize().width),
        numeric_cast<float32_t>(atlas_pos.y) / numeric_cast<float32_t>(atlas->GetSize().height),
        10.0f / numeric_cast<float32_t>(atlas->GetSize().width),
        10.0f / numeric_cast<float32_t>(atlas->GetSize().height),
    };
    auto sprite {safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {10, 10}, ipos32 {}, atlas, std::move(atlas_allocation), sprite_atlas_rect, vector<bool> {}, optional<SpriteMeshData> {std::move(mesh)})};

    client->SprMngr.DrawSprite(sprite, {2, 3}, ucolor {255, 255, 255});
    CHECK_NOTHROW(client->SprMngr.Flush());
}

TEST_CASE("ClientEngineAnimationResolverReportsCleanupExceptions")
{
    class ThrowingStopSprite final : public Sprite
    {
    public:
        ThrowingStopSprite(ptr<SpriteManager> spr_mngr, shared_ptr<Sprite> copy) :
            Sprite(spr_mngr, copy->GetSize(), copy->GetOffset()),
            Copy {std::move(copy)}
        {
        }

        auto MakeCopy() const -> shared_ptr<Sprite> override
        {
            if (ThrowOnCopy) {
                throw InvalidCallException("Animation copy failed");
            }

            return Copy->MakeCopy();
        }

        auto FillData(ptr<RenderDrawBuffer> dbuf, const frect32& pos, const tuple<ucolor, ucolor>& colors) const -> size_t override { return Copy->FillData(dbuf, pos, colors); }

        void Stop() override
        {
            StopCalls++;

            if (ThrowOnStop) {
                throw InvalidCallException("Animation stop failed");
            }
        }

        shared_ptr<Sprite> Copy;
        bool ThrowOnCopy {};
        bool ThrowOnStop {true};
        int32_t StopCalls {};
    };

    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources({{"Sequence.fofrm", BakerTests::MakeMultiFrameBakedSprite(3, 2, 2, 120)}}))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto source {safe_alloc::make_shared<ThrowingStopSprite>(&client->SprMngr, client->ResMngr.LoadSprite("Sequence.fofrm", AtlasType::MapSprites))};
    uint32_t spr_id {client->AnimAdd(source)};
    bool resolved {true};
    Entity::EventCallbackData callback {};
    callback.Callback = [&spr_id, &resolved](FuncCallData& call) {
        *cast_from_void<uint32_t*>(call.ArgsData[3]) = spr_id;
        return resolved ? Entity::EventResult::ContinueChain : Entity::EventResult::StopChain;
    };

    callback.SubscriptionPtr = reinterpret_cast<uintptr_t>(&spr_id);
    callback.HasExplicitResult = true;
    client->OnCritterAnimationSprite.Subscribe(std::move(callback));
    auto unsubscribe {scope_exit([&client, &spr_id]() noexcept { client->OnCritterAnimationSprite.Unsubscribe(reinterpret_cast<uintptr_t>(&spr_id)); })};
    auto resolve {[&] { return client->ResolveCritterAnimationSprite(client->Hashes.to_hashed_string("ThrowingStop"), CritterStateAnim {}, CritterActionAnim {}); }};

    SECTION("SuccessfulResolution")
    {
        auto sprite {resolve()};
        REQUIRE(sprite);
        CHECK(sprite->GetFramesCount() == 3);
    }

    SECTION("CopyFailurePreservesTheOriginalException")
    {
        source->ThrowOnCopy = true;
        CHECK_THROWS_MATCHES(resolve(), InvalidCallException, Catch::Matchers::MessageMatches(Catch::Matchers::ContainsSubstring("Animation copy failed")));
    }

    SECTION("StoppedEventStillCleansUp")
    {
        resolved = false;
        CHECK_FALSE(resolve());
    }

    SECTION("DirectFreeReleasesTheHandleWhenStopThrows")
    {
        CHECK_THROWS_MATCHES(client->AnimFree(spr_id), InvalidCallException, Catch::Matchers::MessageMatches(Catch::Matchers::ContainsSubstring("Animation stop failed")));
    }

    CHECK(source->StopCalls == 1);
    CHECK_FALSE(client->AnimGetSpr(spr_id));

    source->ThrowOnStop = false;
    client->AnimFree(spr_id);
    CHECK_FALSE(client->AnimGetSpr(spr_id));
}

TEST_CASE("ClientEngineSpriteCleanupReleasesUnusedFrames")
{
    class SpriteCleanupClient final : public ClientEngine
    {
    public:
        using ClientEngine::CleanupSpriteCache;
        using ClientEngine::ClientEngine;
    };

    auto settings {MakeClientTestSettings()};
    auto client {safe_alloc::make_refcounted<SpriteCleanupClient>(&settings,
        MakeClientTestResources({
            {"Released.fofrm", BakerTests::MakeMultiFrameBakedSprite(3, 2, 2, 120)},
            {"Active.fofrm", BakerTests::MakeMultiFrameBakedSprite(3, 2, 2, 120)},
        }),
        &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    uint32_t released_id {client->AnimLoad(client->Hashes.to_hashed_string("Released.fofrm"), AtlasType::MapSprites)};
    auto released {client->AnimGetSpr(released_id).dyn_cast<SpriteSheet>()};
    REQUIRE(released);
    auto frame_owner {released->GetSprite(0)->weak_from_this()};
    client->AnimFree(released_id);
    CHECK(frame_owner.lock());

    uint32_t active_id {client->AnimLoad(client->Hashes.to_hashed_string("Active.fofrm"), AtlasType::MapSprites)};
    client->CleanupSpriteCache();
    CHECK_FALSE(frame_owner.lock());
    REQUIRE(client->AnimGetSpr(active_id));
    CHECK(client->AnimGetSpr(active_id)->GetSize() == isize32 {2, 2});
    client->AnimFree(active_id);
}

TEST_CASE("CritterFramesCacheReentrantResolutionUsesCachedResult")
{
    class ObservedCopySprite final : public Sprite
    {
    public:
        ObservedCopySprite(ptr<SpriteManager> spr_mngr, shared_ptr<Sprite> source, ptr<shared_ptr<Sprite>> observed_copy) :
            Sprite(spr_mngr, source->GetSize(), source->GetOffset()),
            _source {std::move(source)},
            _observedCopy {observed_copy}
        {
        }

        auto MakeCopy() const -> shared_ptr<Sprite> override
        {
            auto copy {_source->MakeCopy()};
            *_observedCopy = copy;
            return copy;
        }

        auto FillData(ptr<RenderDrawBuffer> dbuf, const frect32& pos, const tuple<ucolor, ucolor>& colors) const -> size_t override { return _source->FillData(dbuf, pos, colors); }

    private:
        shared_ptr<Sprite> _source;

        // Const copies still publish their result to the test observer slot
        mutable ptr<shared_ptr<Sprite>> _observedCopy;
    };

    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings,
        MakeClientTestResources({
            {"Inner.fofrm", BakerTests::MakeMultiFrameBakedSprite(2, 2, 2, 120)},
            {"Outer.fofrm", BakerTests::MakeMultiFrameBakedSprite(3, 2, 2, 180)},
        }))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    bool nested_missing {false};

    SECTION("AnAlreadyCachedSheetWins")
    {
    }

    SECTION("AnAlreadyCachedMissingResultWins")
    {
        nested_missing = true;
    }

    hstring model_name {client->Hashes.to_hashed_string("ReentrantResolution")};
    CritterStateAnim state_anim {static_cast<CritterStateAnim>(401)};
    CritterActionAnim action_anim {static_cast<CritterActionAnim>(509)};
    auto inner_source {client->ResMngr.LoadSprite("Inner.fofrm", AtlasType::MapSprites)};
    REQUIRE(inner_source);
    shared_ptr<Sprite> observed_outer_copy {};
    auto outer_source {safe_alloc::make_shared<ObservedCopySprite>(&client->SprMngr, client->ResMngr.LoadSprite("Outer.fofrm", AtlasType::MapSprites), make_ptr(&observed_outer_copy))};
    nptr<const SpriteSheet> nested {};
    bool resolving {false};
    client->OnCritterAnimationSprite.UnsubscribeAll();
    Entity::EventCallbackData callback {};
    callback.Callback = [&](FuncCallData& call) {
        if (resolving) {
            *cast_from_void<uint32_t*>(call.ArgsData[3]) = nested_missing ? 0 : client->AnimAdd(inner_source);
        }
        else {
            resolving = true;
            nested = client->CritterFrames.GetCritterAnimFrames(model_name, state_anim, action_anim, mdir {0});
            resolving = false;
            *cast_from_void<uint32_t*>(call.ArgsData[3]) = client->AnimAdd(outer_source);
        }

        return Entity::EventResult::ContinueChain;
    };

    client->OnCritterAnimationSprite.Subscribe(std::move(callback));
    auto unsubscribe {scope_exit([&client]() noexcept { client->OnCritterAnimationSprite.UnsubscribeAll(); })};
    auto result {client->CritterFrames.GetCritterAnimFrames(model_name, state_anim, action_anim, mdir {0})};

    // Keep the rejected outer copy alive so the wrong implementation fails without dereferencing freed memory
    REQUIRE(observed_outer_copy);
    CHECK(result == nested);
    CHECK(client->CritterFrames.GetCritterAnimFrames(model_name, state_anim, action_anim, mdir {0}) == nested);

    if (nested_missing) {
        CHECK_FALSE(result);
    }
    else {
        REQUIRE(result);
        CHECK(result->GetFramesCount() == 2);
    }
}

#if FO_ENABLE_3D

// Models of one chain of three bones (Root, Limb, Nozzle) by path and description lines, and a map for critters that wear them
static auto MakeBoneChainModelResources(const vector<pair<string, string>>& models) -> vector<pair<string, vector<uint8_t>>>
{
    constexpr string_view mesh_path {"Models/RuntimeInstance.fbx"};
    vector<uint8_t> mesh {MakeSkinnedRuntimeModelMesh(true)};
    vector<uint8_t> animation_infos {};
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back(string {mesh_path}, mesh);

    for (const auto& [model_path, description_lines] : models) {
        vector<uint8_t> animation_info {};
        resources.emplace_back(model_path, MakeRuntimeModelDescription(model_path, mesh_path, mesh, description_lines, {}, nullptr, true, {}, 2.0f, &animation_info));
        animation_infos.insert(animation_infos.end(), animation_info.begin(), animation_info.end());
    }

    resources.emplace_back("ModelAnimationInfo.foinfo", std::move(animation_infos));

    auto proto_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("PolicyMapMetadata")};
    proto_source->AddFile("Metadata.fometa-client", BakerTests::MakeEmptyMetadataBlob());
    FileSystem proto_resources {};
    proto_resources.AddCustomSource(std::move(proto_source));
    BakerClientEngine proto_engine {proto_resources};
    vector<pair<string, function<void(ProtoMap&)>>> maps {};
    maps.emplace_back("PolicyMap", [](ProtoMap& proto) { proto.SetSize(msize {20, 20}); });
    resources.emplace_back("PolicyMap.fopro-bin-client", BakerTests::MakeMultiProtoResourceBlob<ProtoMap>(proto_engine, proto_engine.Hashes.to_hashed_string("Map"), maps));

    return resources;
}

TEST_CASE("ModelAnimationUsesProjectLocomotionAndFrozenPose")
{
    constexpr string_view model_path {"Models/RuntimeInstance.fo3d"};
    auto resources {MakeBoneChainModelResources({{string {model_path}, "RotationBone Nozzle 0.6\nSeat Limb\nAnim 401 509 ModelFile Base\n"}})};
    auto settings {MakeClientTestSettings()};
    constexpr int32_t frame_cap {650};
    BakerTests::OverrideSetting(settings.Common.DebugFrameTimeCapMs, frame_cap);

    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);
    auto model {factory->GetModelMngr()->CreateModel(model_path)};
    REQUIRE(model);
    model->SetupFrame(isize32 {128, 128}, ipos32 {64, 96});
    auto state {static_cast<CritterStateAnim>(401)};
    auto action {static_cast<CritterActionAnim>(509)};
    REQUIRE(model->HasAnimation(state, action));
    hstring root {client->Hashes.to_hashed_string("Limb")};

    // A stalled machine must not move the animations past the compared poses
    auto advance_short_frame {[&](int32_t max_frame_ms) {
        BakerTests::OverrideSetting(settings.Common.DebugFrameTimeCapMs, max_frame_ms);
        client->GameTime.FrameAdvance(true);
        BakerTests::OverrideSetting(settings.Common.DebugFrameTimeCapMs, frame_cap);
    }};
    auto pose {[&] {
        coarse_sleep(std::chrono::milliseconds {5});
        advance_short_frame(10);
        model->PoseSpriteFrame(true);
    }};

    SECTION("ActionContextIsRetainedAndDeliveredToBothAnimationEvents")
    {
        auto context_proto {safe_alloc::make_refcounted<ProtoItem>(client->Hashes.to_hashed_string("AnimationContextItem"), client->GetPropertyRegistrar("Item"))};
        int32_t initial_refs {context_proto->GetRefCount()};
        nptr<Entity> playback_context {};
        nptr<Entity> process_context {};

        Entity::EventCallbackData playback {};
        playback.Callback = [&](FuncCallData& call) {
            if (*cast_from_void<CritterAnimationContext*>(call.ArgsData[4]) == CritterAnimationContext::Action) {
                playback_context = *cast_from_void<Entity**>(call.ArgsData[3]);
                *cast_from_void<CritterAnimationFlags*>(call.ArgsData[6]) = CritterAnimationFlags::Freeze;
            }

            return Entity::EventResult::ContinueChain;
        };

        Entity::EventCallbackData processing {};
        processing.Callback = [&](FuncCallData& call) {
            nptr<Entity> context {*cast_from_void<Entity**>(call.ArgsData[3])};

            if (context) {
                process_context = context;
            }

            return Entity::EventResult::ContinueChain;
        };

        client->OnCritterAnimationPlaybackInit.Subscribe(std::move(playback));
        client->OnCritterAnimationProcess.Subscribe(std::move(processing));
        auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("PolicyMap")), isize32 {320, 200})};
        auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
        map->EnableMapperMode();
        auto critter {map->AddMapperCritter(client->Hashes.to_hashed_string("UnitTestModelCritter"), mpos {6, 6}, mdir {0}, nullptr)};

        critter->AppendAnim(state, action, context_proto);
        CHECK(playback_context == context_proto.get());
        CHECK(process_context == context_proto.get());
        CHECK(context_proto->GetRefCount() == initial_refs + 1);

        critter->StopAnim();
        CHECK(context_proto->GetRefCount() == initial_refs);
    }

    SECTION("CancelQueuedActionDuringPlaybackSelection")
    {
        auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("PolicyMap")), isize32 {320, 200})};
        auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
        map->EnableMapperMode();
        auto critter {map->AddMapperCritter(client->Hashes.to_hashed_string("UnitTestModelCritter"), mpos {6, 6}, mdir {0}, nullptr)};
        auto context_proto {safe_alloc::make_refcounted<ProtoItem>(client->Hashes.to_hashed_string("CanceledSelectionContext"), client->GetPropertyRegistrar("Item"))};
        int32_t initial_refs {context_proto->GetRefCount()};
        int32_t refs_after_cancel {0};
        int32_t selection_count {0};
        int32_t action_process_count {0};

        Entity::EventCallbackData selection {};
        selection.Callback = [&](FuncCallData& call) {
            if (*cast_from_void<CritterAnimationContext*>(call.ArgsData[4]) == CritterAnimationContext::Action) {
                selection_count++;
                critter->StopAnim();
                refs_after_cancel = context_proto->GetRefCount();
            }

            return Entity::EventResult::ContinueChain;
        };

        Entity::EventCallbackData processing {};
        processing.Callback = [&](FuncCallData& call) {
            if (!*cast_from_void<bool*>(call.ArgsData[4])) {
                action_process_count++;
            }

            return Entity::EventResult::ContinueChain;
        };

        client->OnCritterAnimationPlaybackInit.Subscribe(std::move(selection));
        client->OnCritterAnimationProcess.Subscribe(std::move(processing));
        auto unsubscribe {scope_exit([&client]() noexcept {
            client->OnCritterAnimationPlaybackInit.UnsubscribeAll();
            client->OnCritterAnimationProcess.UnsubscribeAll();
        })};

        critter->AppendAnim(state, action, context_proto);

        CHECK(selection_count == 1);
        CHECK(refs_after_cancel > initial_refs);
        CHECK(context_proto->GetRefCount() == initial_refs);
        CHECK_FALSE(critter->IsAnimPlaying());
        CHECK(action_process_count == 0);
    }

    SECTION("CancelQueuedActionDuringProcess")
    {
        auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("PolicyMap")), isize32 {320, 200})};
        auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
        map->EnableMapperMode();
        auto critter {map->AddMapperCritter(client->Hashes.to_hashed_string("UnitTestModelCritter"), mpos {6, 6}, mdir {0}, nullptr)};
        auto actor_model {critter->GetModel()};
        REQUIRE(actor_model);
        auto context_proto {safe_alloc::make_refcounted<ProtoItem>(client->Hashes.to_hashed_string("CanceledProcessContext"), client->GetPropertyRegistrar("Item"))};
        int32_t initial_refs {context_proto->GetRefCount()};
        int32_t refs_after_cancel {0};
        int32_t action_process_count {0};
        CritterStateAnim stopped_state {};
        CritterActionAnim stopped_action {};

        Entity::EventCallbackData processing {};
        processing.Callback = [&](FuncCallData& call) {
            if (!*cast_from_void<bool*>(call.ArgsData[4])) {
                action_process_count++;
                critter->StopAnim();
                refs_after_cancel = context_proto->GetRefCount();
                stopped_state = actor_model->GetStateAnim();
                stopped_action = actor_model->GetActionAnim();
            }

            return Entity::EventResult::ContinueChain;
        };
        client->OnCritterAnimationProcess.Subscribe(std::move(processing));
        auto unsubscribe {scope_exit([&client]() noexcept { client->OnCritterAnimationProcess.UnsubscribeAll(); })};

        critter->AppendAnim(state, action, context_proto);

        CHECK(action_process_count == 1);
        CHECK(refs_after_cancel > initial_refs);
        CHECK(context_proto->GetRefCount() == initial_refs);
        CHECK_FALSE(critter->IsAnimPlaying());
        CHECK(actor_model->GetStateAnim() == stopped_state);
        CHECK(actor_model->GetActionAnim() == stopped_action);
    }

    SECTION("ReplacementActionSurvivesOuterSelection")
    {
        bool invalidate_outer {GENERATE(false, true)};
        CAPTURE(invalidate_outer);
        auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("PolicyMap")), isize32 {320, 200})};
        auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
        map->EnableMapperMode();
        auto critter {map->AddMapperCritter(client->Hashes.to_hashed_string("UnitTestModelCritter"), mpos {6, 6}, mdir {0}, nullptr)};
        int32_t selection_count {0};
        int32_t action_process_count {0};

        Entity::EventCallbackData selection {};
        selection.Callback = [&](FuncCallData& call) {
            if (*cast_from_void<CritterAnimationContext*>(call.ArgsData[4]) == CritterAnimationContext::Action) {
                selection_count++;

                if (selection_count == 1) {
                    critter->StopAnim();
                    critter->AppendAnim(state, action);

                    if (invalidate_outer) {
                        *cast_from_void<float32_t*>(call.ArgsData[8]) = 0.0f;
                    }
                }
            }

            return Entity::EventResult::ContinueChain;
        };
        Entity::EventCallbackData processing {};
        processing.Callback = [&](FuncCallData& call) {
            if (!*cast_from_void<bool*>(call.ArgsData[4])) {
                action_process_count++;
            }

            return Entity::EventResult::ContinueChain;
        };
        client->OnCritterAnimationPlaybackInit.Subscribe(std::move(selection));
        client->OnCritterAnimationProcess.Subscribe(std::move(processing));
        auto unsubscribe {scope_exit([&client]() noexcept {
            client->OnCritterAnimationPlaybackInit.UnsubscribeAll();
            client->OnCritterAnimationProcess.UnsubscribeAll();
        })};

        if (invalidate_outer) {
            CHECK_THROWS_AS(critter->AppendAnim(state, action), VerificationException);
        }
        else {
            CHECK_NOTHROW(critter->AppendAnim(state, action));
        }

        CHECK(selection_count == 2);
        CHECK(action_process_count == 1);
        CHECK(critter->IsAnimPlaying());
        REQUIRE(critter->GetModel());
        CHECK(critter->GetModel()->GetStateAnim() == state);
        CHECK(critter->GetModel()->GetActionAnim() == action);
    }

    SECTION("ModelOutlivesItsOwnMovementSelection")
    {
        bool look_dir {GENERATE(false, true)};
        string_view change {GENERATE(as<string_view> {}, "model change", "leaving the seat", "model change of the vehicle")};
        CAPTURE(look_dir, change);
        auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("PolicyMap")), isize32 {320, 200})};
        auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
        map->EnableMapperMode();
        hstring critter_proto {client->Hashes.to_hashed_string("UnitTestModelCritter")};
        auto vehicle {map->AddMapperCritter(critter_proto, mpos {6, 6}, mdir {0}, nullptr)};
        auto critter {map->AddMapperCritter(critter_proto, mpos {6, 6}, mdir {0}, nullptr)};
        bool mounted {change == "leaving the seat" || change == "model change of the vehicle"};

        if (mounted) {
            critter->SetIsAttached(true);
            critter->SetAttachMaster(vehicle->GetId());
            vehicle->SetAttachedCritters({critter->GetId()});
            vehicle->MountCritter(critter, root);
            REQUIRE(critter->IsMounted());
        }

        critter->SetMoving(safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {137}, vector<mdir> {mdir {0}}, vector<uint16_t> {1}, client->GameTime.GetFrameTime(), timespan {}, critter->GetHex(), ipos16 {}, ipos16 {}));
        bool change_on_selection {false};
        int32_t change_count {0};
        bool alive_in_its_call {false};
        weak_ptr<ModelInstance> calling_model {};

        Entity::EventCallbackData selection {};
        selection.Callback = [&](FuncCallData& call) {
            if (*cast_from_void<CritterAnimationContext*>(call.ArgsData[4]) == CritterAnimationContext::Moving) {
                *cast_from_void<CritterStateAnim*>(call.ArgsData[1]) = state;
                *cast_from_void<CritterActionAnim*>(call.ArgsData[2]) = action;

                if (change_on_selection) {
                    change_on_selection = false;
                    change_count++;

                    if (change == "model change") {
                        critter->SetModelName(client->Hashes.to_hashed_string("UnitTestSpriteCritter"));
                    }
                    else if (change == "leaving the seat") {
                        vehicle->UnmountCritter(critter);
                    }
                    else {
                        vehicle->RefreshModel();
                    }

                    alive_in_its_call = !!calling_model.lock();
                }
            }

            return Entity::EventResult::ContinueChain;
        };
        client->OnCritterAnimationPlaybackInit.Subscribe(std::move(selection));
        auto unsubscribe {scope_exit([&client]() noexcept { client->OnCritterAnimationPlaybackInit.UnsubscribeAll(); })};

        critter->RefreshView();
        REQUIRE(critter->IsModel());
        calling_model = critter->GetModel()->shared_from_this();
        change_on_selection = true;

        if (look_dir) {
            CHECK_NOTHROW(critter->ChangeLookDir(mdir {1}));
        }
        else {
            CHECK_NOTHROW(critter->ChangeMoveDir(mdir {1}));
        }

        CHECK(change_count == 1);
        CHECK(alive_in_its_call);
        CHECK_FALSE(calling_model.lock());
        CHECK(critter->IsModel() == mounted);
        CHECK(critter->IsMounted() == (change == "model change of the vehicle"));
    }

    SECTION("ModelChangeEndsTheCurrentAction")
    {
        string_view moment {GENERATE(as<string_view> {}, "selection", "process", "playback")};
        CAPTURE(moment);
        auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("PolicyMap")), isize32 {320, 200})};
        auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
        map->EnableMapperMode();
        auto critter {map->AddMapperCritter(client->Hashes.to_hashed_string("UnitTestModelCritter"), mpos {6, 6}, mdir {0}, nullptr)};

        // A sprite critter without frames of its own shows the dummy ones
        auto change_model {[&] { critter->SetModelName(client->Hashes.to_hashed_string("UnitTestSpriteCritter")); }};

        Entity::EventCallbackData selection {};
        selection.Callback = [&](FuncCallData& call) {
            if (moment == "selection" && *cast_from_void<CritterAnimationContext*>(call.ArgsData[4]) == CritterAnimationContext::Action) {
                change_model();
            }

            return Entity::EventResult::ContinueChain;
        };
        Entity::EventCallbackData processing {};
        processing.Callback = [&](FuncCallData& call) {
            if (moment == "process" && !*cast_from_void<bool*>(call.ArgsData[4])) {
                change_model();
            }

            return Entity::EventResult::ContinueChain;
        };
        client->OnCritterAnimationPlaybackInit.Subscribe(std::move(selection));
        client->OnCritterAnimationProcess.Subscribe(std::move(processing));
        auto unsubscribe {scope_exit([&client]() noexcept {
            client->OnCritterAnimationPlaybackInit.UnsubscribeAll();
            client->OnCritterAnimationProcess.UnsubscribeAll();
        })};

        CHECK_NOTHROW(critter->AppendAnim(state, action));

        if (moment == "playback") {
            REQUIRE(critter->IsAnimPlaying());
            CHECK_NOTHROW(change_model());
        }

        CHECK_FALSE(critter->IsModel());
        CHECK_FALSE(critter->IsAnimPlaying());
        CHECK_NOTHROW(critter->Process());
    }

    SECTION("NestedMovementDisableWinsOverOuterSelection")
    {
        int32_t moving_selections {0};
        model->SetAnimInitCallback([&](CritterAnimationContext context, int32_t, CritterStateAnim& selected_state, CritterActionAnim& selected_action, CritterAnimationFlags&, float32_t&, float32_t&) {
            if (context == CritterAnimationContext::Moving) {
                moving_selections++;
                model->SetMovementState(false, false, 0);
                selected_state = state;
                selected_action = action;
            }
        });

        model->SetMovementState(true, true, 137);

        CHECK(moving_selections == 1);
        CHECK(model->GetMovingContext() == CritterAnimationContext::Default);
    }

    SECTION("MovementCallbackSurvivesReplacementAndDiscardsOldSelection")
    {
        auto token {safe_alloc::make_shared<int32_t>(1)};
        weak_ptr<int32_t> weak_token {token};
        bool callback_called {false};
        bool alive_after_replacement {false};
        model->SetAnimInitCallback([&, retained = token](CritterAnimationContext context, int32_t, CritterStateAnim&, CritterActionAnim&, CritterAnimationFlags&, float32_t& normalized_time, float32_t&) {
            ignore_unused(retained);
            if (context == CritterAnimationContext::Moving) {
                callback_called = true;
                model->SetAnimInitCallback({});
                alive_after_replacement = !!weak_token.lock();
                normalized_time = std::numeric_limits<float32_t>::quiet_NaN();
            }
        });
        token.reset();

        CHECK_NOTHROW(model->SetMovementState(true, true, 137));
        CHECK(callback_called);
        CHECK(alive_after_replacement);
        CHECK_FALSE(weak_token.lock());
    }

    SECTION("SamePairCanChangeItsFrozenTime")
    {
        (void)model->PlayAnim(state, action, nullptr, 0.0f, ModelAnimFlags::Freeze);
        pose();
        auto initial {model->GetBonePos(root)};
        REQUIRE(initial);
        (void)model->PlayAnim(state, action, nullptr, 0.5f, ModelAnimFlags::Freeze);
        pose();
        auto middle {model->GetBonePos(root)};
        REQUIRE(middle);
        CHECK(*initial != *middle);
        pose();
        CHECK(model->GetBonePos(root) == middle);
        CHECK(model->GetStateAnim() == state);
        CHECK(model->GetActionAnim() == action);
    }

    SECTION("MovementMaskDoesNotLeakAcrossStopsAndTrackReuse")
    {
        auto reference {factory->GetModelMngr()->CreateModel(model_path)};
        REQUIRE(reference);
        reference->SetupFrame(isize32 {128, 128}, ipos32 {64, 96});
        (void)reference->PlayAnim(state, action, nullptr, 0.0f, ModelAnimFlags::NoSmooth);

        float32_t time {0.0f};
        model->SetAnimInitCallback([&](CritterAnimationContext, int32_t, CritterStateAnim& selected_state, CritterActionAnim& selected_action, CritterAnimationFlags& flags, float32_t& normalized_time, float32_t&) {
            selected_state = state;
            selected_action = action;
            flags = CritterAnimationFlags::Freeze;
            normalized_time = time;
        });

        (void)model->PlayAnim(state, action, nullptr, 0.0f, ModelAnimFlags::NoSmooth);
        pose();
        auto standing {model->GetBonePos(root)};
        REQUIRE(standing);
        time = 0.5f;

        for (int32_t pass {0}; pass < 3; pass++) {
            model->SetMovementState(true, true, 137);
            pose();
            auto moving {model->GetBonePos(root)};
            REQUIRE(moving);
            CHECK(*moving != *standing);
            pose();
            CHECK(model->GetBonePos(root) == moving);

            model->SetMovementState(false, false, 0);
            pose();
            reference->PoseSpriteFrame(true);
            CHECK(model->GetBonePos(root) == reference->GetBonePos(root));
        }
    }

    SECTION("FrozenMovementEndpointDoesNotWrap")
    {
        float32_t time {0.999f};
        model->SetAnimInitCallback([&](CritterAnimationContext, int32_t, CritterStateAnim& selected_state, CritterActionAnim& selected_action, CritterAnimationFlags& flags, float32_t& normalized_time, float32_t&) {
            selected_state = state;
            selected_action = action;
            flags = CritterAnimationFlags::Freeze;
            normalized_time = time;
        });

        (void)model->PlayAnim(state, action, nullptr, 0.0f, ModelAnimFlags::NoSmooth);
        pose();
        auto first {model->GetBonePos(root)};
        REQUIRE(first);
        model->SetMovementState(true, true, 137);
        pose();
        auto near_end {model->GetBonePos(root)};
        REQUIRE(near_end);
        CHECK(*near_end != *first);
        time = 1.0f;
        model->SetMovementState(true, true, 137);
        pose();
        CHECK(model->GetBonePos(root) == near_end);
        model->SetMoveDir(mdir {180}, false);
        pose();
        auto turned_end {model->GetBonePos(root)};
        time = 0.999f;
        model->SetMovementState(true, true, 137);
        pose();
        CHECK(model->GetBonePos(root) == turned_end);
    }

    SECTION("FrozenTurnCanBeReselected")
    {
        float32_t time {0.0f};
        model->SetAnimInitCallback([&](CritterAnimationContext, int32_t, CritterStateAnim& selected_state, CritterActionAnim& selected_action, CritterAnimationFlags& flags, float32_t& normalized_time, float32_t&) {
            selected_state = state;
            selected_action = action;
            flags = CritterAnimationFlags::Freeze;
            normalized_time = time;
        });

        (void)model->PlayAnim(state, action, nullptr, 0.0f, ModelAnimFlags::NoSmooth);
        model->SetDir(mdir {0}, false);
        model->SetMovementState(true, false, 0);
        pose();
        model->SetLookDir(mdir {120});
        nanotime turn_deadline {client->GameTime.GetFrameTime() + std::chrono::seconds {3}};

        // Bone positions include world facing; settle the turn before comparing frozen animation samples
        while (!is_float_equal(model->GetMoveDirAngle(), 60.0f) && client->GameTime.GetFrameTime() < turn_deadline) {
            pose();
        }

        REQUIRE(is_float_equal(model->GetMoveDirAngle(), 60.0f));
        pose();
        float32_t turn_angle {model->GetMoveDirAngle()};
        auto first {model->GetBonePos(root)};
        REQUIRE(first);
        REQUIRE(model->GetMovingContext() == CritterAnimationContext::TurnRight);
        time = 0.5f;
        model->SetMovementState(true, false, 0);
        pose();
        auto middle {model->GetBonePos(root)};
        REQUIRE(middle);
        CHECK(middle != first);
        pose();
        CHECK(model->GetMoveDirAngle() == turn_angle);
        CHECK(model->GetMovingContext() == CritterAnimationContext::TurnRight);
        CHECK(model->GetBonePos(root) == middle);
    }

    SECTION("SelectionSpeedMultipliesInstanceSpeedAndPreservesPhase")
    {
        auto reference {factory->GetModelMngr()->CreateModel(model_path)};
        REQUIRE(reference);
        reference->SetupFrame(isize32 {128, 128}, ipos32 {64, 96});
        (void)reference->PlayAnim(state, action, nullptr, 0.25f, ModelAnimFlags::NoSmooth);
        model->SetSpeed(2.0f);
        (void)model->PlayAnim(state, action, nullptr, 0.25f, ModelAnimFlags::NoSmooth, 0.5f);
        model->PoseSpriteFrame(true);
        reference->PoseSpriteFrame(true);
        coarse_sleep(std::chrono::milliseconds {60});
        client->GameTime.FrameAdvance(false);
        model->PoseSpriteFrame(true);
        reference->PoseSpriteFrame(true);
        CHECK(model->GetBonePos(root) == reference->GetBonePos(root));
        auto previous {model->GetBonePos(root)};
        REQUIRE(previous);
        (void)model->PlayAnim(state, action, nullptr, 0.25f, ModelAnimFlags::NoSmooth, 0.25f);
        model->PoseSpriteFrame(true);
        auto current {model->GetBonePos(root)};
        REQUIRE(current);
        CHECK(current == previous);
    }

    SECTION("OneShotLongFrameCallbacksAndFinalPoseHold")
    {
        float32_t start_time {0.0f};
        int32_t expected_middle_callbacks {1};

        SECTION("StartAtZeroFiresMiddleAndEnd")
        {
            start_time = 0.0f;
            expected_middle_callbacks = 1;
        }

        SECTION("StartPastMiddleSkipsEarlierPhase")
        {
            start_time = 0.75f;
            expected_middle_callbacks = 0;
        }

        // Keep the authored endpoint on a separate instance so the one-shot result cannot define its own expectation
        auto endpoint_model {factory->GetModelMngr()->CreateModel(model_path)};
        REQUIRE(endpoint_model);
        endpoint_model->SetupFrame(isize32 {128, 128}, ipos32 {64, 96});
        (void)endpoint_model->PlayAnim(state, action, nullptr, 1.0f, ModelAnimFlags::Freeze);
        endpoint_model->PoseSpriteFrame(true);
        auto endpoint {endpoint_model->GetBonePos(root)};
        REQUIRE(endpoint);

        int32_t zero_callbacks {0};
        int32_t middle_callbacks {0};
        int32_t end_callbacks {0};

        hstring start_event {client->Hashes.to_hashed_string("TestStart")};
        hstring middle_event {client->Hashes.to_hashed_string("TestMiddle")};
        hstring end_event {client->Hashes.to_hashed_string("TestEnd")};
        hstring root_bone {client->Hashes.to_hashed_string("Root")};
        model->SetAnimationEventCallback([&](hstring event_name, hstring event_bone) {
            if (event_name == start_event) {
                zero_callbacks++;
            }
            else if (event_name == middle_event) {
                // The authored point travels with its event
                CHECK(event_bone == root_bone);
                middle_callbacks++;
            }
            else if (event_name == end_event) {
                CHECK_FALSE(event_bone);
                end_callbacks++;
            }
        });

        model->SetSpeed(10.0f);
        (void)model->PlayAnim(state, action, nullptr, start_time, combine_enum(ModelAnimFlags::PlayOnce, ModelAnimFlags::NoSmooth));

        // This pose observes the initial position; only the next displayed frame may complete the clip
        model->PoseSpriteFrame(true);
        REQUIRE(model->IsAnimationPlaying());
        CHECK(zero_callbacks == 0);
        CHECK(middle_callbacks == 0);
        CHECK(end_callbacks == 0);

        coarse_sleep(std::chrono::milliseconds {200});
        client->GameTime.FrameAdvance(false);
        model->PoseSpriteFrame(true);
        auto finished {model->GetBonePos(root)};
        REQUIRE(finished);
        CHECK(*finished == *endpoint);
        CHECK_FALSE(model->IsAnimationPlaying());
        CHECK(zero_callbacks == 0);
        CHECK(middle_callbacks == expected_middle_callbacks);
        CHECK(end_callbacks == 1);

        pose();
        CHECK(model->GetBonePos(root) == finished);
        CHECK(zero_callbacks == 0);
        CHECK(middle_callbacks == expected_middle_callbacks);
        CHECK(end_callbacks == 1);

        model->SetAnimationEventCallback({});
    }

    SECTION("TurnSelectionExceptionRecoveryMatchesCleanModel")
    {
        auto reference {factory->GetModelMngr()->CreateModel(model_path)};
        REQUIRE(reference);
        REQUIRE(reference.as_ptr() != model.as_ptr());
        reference->SetupFrame(isize32 {128, 128}, ipos32 {64, 96});
        REQUIRE(reference->HasAnimation(state, action));
        REQUIRE(reference->FindBone(root));

        constexpr float32_t tiny_speed {1.0e-12f};
        constexpr float32_t normal_speed {2.0f};
        REQUIRE(std::isfinite(tiny_speed));
        REQUIRE(tiny_speed > std::numeric_limits<float32_t>::min());

        timespan duration {model->GetAnimDuration(state, action)};
        REQUIRE(duration == timespan {std::chrono::seconds {1}});
        REQUIRE(reference->GetAnimDuration(state, action) == duration);
        timespan remaining {duration.nanoseconds() / 2};
        float64_t completion_nanoseconds {numeric_cast<float64_t>(remaining.nanoseconds()) / numeric_cast<float64_t>(tiny_speed)};
        REQUIRE(std::isfinite(completion_nanoseconds));
        REQUIRE(completion_nanoseconds >= numeric_cast<float64_t>(std::numeric_limits<int64_t>::max()));
        REQUIRE_THROWS_AS(ScaleModelAnimationTime(remaining, 1.0 / numeric_cast<float64_t>(tiny_speed)), OverflowException);
        CHECK(ScaleModelAnimationTime(remaining, 1.0 / numeric_cast<float64_t>(normal_speed)) == timespan {std::chrono::milliseconds {250}});

        float32_t selected_speed {normal_speed};
        int32_t turn_callbacks {0};
        int32_t reference_turn_callbacks {0};
        model->SetAnimInitCallback([&](CritterAnimationContext context, int32_t, CritterStateAnim& selected_state, CritterActionAnim& selected_action, CritterAnimationFlags& flags, float32_t& normalized_time, float32_t& playback_speed) {
            selected_state = state;
            selected_action = action;
            flags = CritterAnimationFlags::None;
            normalized_time = context == CritterAnimationContext::TurnRight ? 0.5f : 0.0f;
            playback_speed = context == CritterAnimationContext::TurnRight ? selected_speed : 1.0f;

            if (context == CritterAnimationContext::TurnRight) {
                turn_callbacks++;
            }
        });
        reference->SetAnimInitCallback([&](CritterAnimationContext context, int32_t, CritterStateAnim& selected_state, CritterActionAnim& selected_action, CritterAnimationFlags& flags, float32_t& normalized_time, float32_t& playback_speed) {
            selected_state = state;
            selected_action = action;
            flags = CritterAnimationFlags::None;
            normalized_time = context == CritterAnimationContext::TurnRight ? 0.5f : 0.0f;
            playback_speed = context == CritterAnimationContext::TurnRight ? normal_speed : 1.0f;

            if (context == CritterAnimationContext::TurnRight) {
                reference_turn_callbacks++;
            }
        });

        client->GameTime.FrameAdvance(false);
        client->GameTime.Pause();
        auto resume_clock {scope_exit([&]() noexcept {
            if (client->GameTime.IsPaused()) {
                safe_call([&]() { client->GameTime.Resume(); });
            }
        })};

        (void)model->PlayAnim(state, action, nullptr, 0.0f, ModelAnimFlags::NoSmooth);
        (void)reference->PlayAnim(state, action, nullptr, 0.0f, ModelAnimFlags::NoSmooth);
        model->SetDir(mdir {0}, false);
        reference->SetDir(mdir {0}, false);
        model->SetMovementState(true, false, 0);
        reference->SetMovementState(true, false, 0);
        model->PoseSpriteFrame(true);
        reference->PoseSpriteFrame(true);

        REQUIRE(model->GetMovingContext() == CritterAnimationContext::Default);
        REQUIRE(reference->GetMovingContext() == CritterAnimationContext::Default);
        REQUIRE(turn_callbacks == 0);
        REQUIRE(reference_turn_callbacks == 0);
        auto initial {model->GetBonePos(root)};
        auto reference_initial {reference->GetBonePos(root)};
        REQUIRE(initial);
        REQUIRE(reference_initial);
        REQUIRE(initial == reference_initial);

        selected_speed = tiny_speed;
        REQUIRE_THROWS_MATCHES(model->SetLookDir(mdir {120}), OverflowException, Catch::Matchers::MessageMatches(Catch::Matchers::ContainsSubstring("Floating point rounding received value out of integer range")));
        REQUIRE(turn_callbacks == 1);
        CHECK(model->GetMovingContext() == CritterAnimationContext::Default);
        REQUIRE_NOTHROW(reference->SetLookDir(mdir {120}));
        REQUIRE(reference_turn_callbacks == 1);

        // Evaluate the partial selection without advancing its clock, then retry through the ordinary caller
        REQUIRE_NOTHROW(model->PoseSpriteFrame(false));
        REQUIRE_NOTHROW(reference->PoseSpriteFrame(false));
        auto after_throw {model->GetBonePos(root)};
        REQUIRE(after_throw);

        selected_speed = normal_speed;
        REQUIRE_NOTHROW(model->SetMovementState(true, false, 0));
        REQUIRE_NOTHROW(reference->SetMovementState(true, false, 0));
        REQUIRE(turn_callbacks == 2);
        REQUIRE(reference_turn_callbacks == 2);
        model->PoseSpriteFrame(false);
        reference->PoseSpriteFrame(false);

        nanotime recovery_start {client->GameTime.GetFrameTime()};
        client->GameTime.Resume();
        coarse_sleep(std::chrono::milliseconds {20});
        advance_short_frame(40);
        client->GameTime.Pause();
        timespan recovery_elapsed {client->GameTime.GetFrameTime() - recovery_start};
        INFO("RETIMING_RECOVERY_ELAPSED_NS=" << recovery_elapsed.nanoseconds());
        REQUIRE(recovery_elapsed > timespan {std::chrono::milliseconds {1}});
        REQUIRE(recovery_elapsed < timespan {std::chrono::milliseconds {100}});
        REQUIRE_NOTHROW(model->PoseSpriteFrame(true));
        REQUIRE_NOTHROW(reference->PoseSpriteFrame(true));

        auto recovered {model->GetBonePos(root)};
        auto reference_recovered {reference->GetBonePos(root)};
        REQUIRE(recovered);
        REQUIRE(reference_recovered);
        CAPTURE(initial->x, initial->y, after_throw->x, after_throw->y, recovered->x, recovered->y, reference_recovered->x, reference_recovered->y);
        CHECK(model->GetStateAnim() == reference->GetStateAnim());
        CHECK(model->GetActionAnim() == reference->GetActionAnim());
        CHECK(model->GetMoveDirAngle() == reference->GetMoveDirAngle());
        CHECK(model->GetMovingContext() == CritterAnimationContext::TurnRight);
        CHECK(reference->GetMovingContext() == CritterAnimationContext::TurnRight);
        CHECK(recovered == reference_recovered);

        // A deliberate context reset distinguishes a failed retry from an unusable model
        model->SetMovementState(false, false, 0);
        reference->SetMovementState(false, false, 0);
        model->SetDir(mdir {0}, false);
        reference->SetDir(mdir {0}, false);
        model->SetMovementState(true, false, 0);
        reference->SetMovementState(true, false, 0);
        model->SetLookDir(mdir {120});
        reference->SetLookDir(mdir {120});

        nanotime reset_start {client->GameTime.GetFrameTime()};
        client->GameTime.Resume();
        coarse_sleep(std::chrono::milliseconds {20});
        advance_short_frame(40);
        client->GameTime.Pause();
        timespan reset_elapsed {client->GameTime.GetFrameTime() - reset_start};
        INFO("RETIMING_RESET_ELAPSED_NS=" << reset_elapsed.nanoseconds());
        REQUIRE(reset_elapsed > timespan {std::chrono::milliseconds {1}});
        REQUIRE(reset_elapsed < timespan {std::chrono::milliseconds {100}});
        REQUIRE_NOTHROW(model->PoseSpriteFrame(true));
        REQUIRE_NOTHROW(reference->PoseSpriteFrame(true));

        auto reset {model->GetBonePos(root)};
        auto reference_reset {reference->GetBonePos(root)};
        REQUIRE(reset);
        REQUIRE(reference_reset);
        CAPTURE(reset->x, reset->y, reference_reset->x, reference_reset->y);
        CHECK(model->GetMovingContext() == CritterAnimationContext::TurnRight);
        CHECK(reference->GetMovingContext() == CritterAnimationContext::TurnRight);
        CHECK(model->GetMoveDirAngle() == reference->GetMoveDirAngle());
        CHECK(reset == reference_reset);
    }

    SECTION("SameTurnRetimingFailurePreservesPhaseAndCompletionBeforeRetry")
    {
        auto reference {factory->GetModelMngr()->CreateModel(model_path)};
        REQUIRE(reference);
        REQUIRE(reference.as_ptr() != model.as_ptr());
        reference->SetupFrame(isize32 {128, 128}, ipos32 {64, 96});
        REQUIRE(reference->HasAnimation(state, action));
        REQUIRE(model->HasBodyRotation());
        REQUIRE(reference->HasBodyRotation());
        REQUIRE(reference->FindBone(root));

        constexpr float32_t normal_speed {0.125f};
        constexpr float32_t tiny_speed {1.0e-12f};
        REQUIRE(std::isfinite(tiny_speed));
        REQUIRE(tiny_speed > std::numeric_limits<float32_t>::min());
        REQUIRE(model->GetAnimDuration(state, action) == timespan {std::chrono::seconds {1}});
        REQUIRE(reference->GetAnimDuration(state, action) == timespan {std::chrono::seconds {1}});
        float32_t selected_speed {normal_speed};
        int32_t turn_callbacks {0};
        int32_t reference_turn_callbacks {0};
        model->SetAnimInitCallback([&](CritterAnimationContext context, int32_t, CritterStateAnim& selected_state, CritterActionAnim& selected_action, CritterAnimationFlags& flags, float32_t& normalized_time, float32_t& playback_speed) {
            selected_state = state;
            selected_action = action;
            flags = CritterAnimationFlags::None;
            normalized_time = context == CritterAnimationContext::TurnRight ? 0.5f : 0.0f;
            playback_speed = context == CritterAnimationContext::TurnRight ? selected_speed : 1.0f;

            if (context == CritterAnimationContext::TurnRight) {
                turn_callbacks++;
            }
        });
        reference->SetAnimInitCallback([&](CritterAnimationContext context, int32_t, CritterStateAnim& selected_state, CritterActionAnim& selected_action, CritterAnimationFlags& flags, float32_t& normalized_time, float32_t& playback_speed) {
            selected_state = state;
            selected_action = action;
            flags = CritterAnimationFlags::None;
            normalized_time = context == CritterAnimationContext::TurnRight ? 0.5f : 0.0f;
            playback_speed = context == CritterAnimationContext::TurnRight ? normal_speed : 1.0f;

            if (context == CritterAnimationContext::TurnRight) {
                reference_turn_callbacks++;
            }
        });

        client->GameTime.FrameAdvance(false);
        client->GameTime.Pause();
        auto resume_clock {scope_exit([&]() noexcept {
            if (client->GameTime.IsPaused()) {
                safe_call([&]() { client->GameTime.Resume(); });
            }
        })};
        auto advance_pair {[&](std::chrono::milliseconds wait) -> timespan {
            nanotime before {client->GameTime.GetFrameTime()};
            client->GameTime.Resume();
            coarse_sleep(wait);
            client->GameTime.FrameAdvance(true);
            client->GameTime.Pause();
            timespan elapsed {client->GameTime.GetFrameTime() - before};
            INFO("SAME_TURN_FRAME_NS=" << elapsed.nanoseconds());
            REQUIRE(elapsed > timespan {std::chrono::milliseconds {1}});
            REQUIRE(elapsed < timespan {std::chrono::milliseconds {700}});
            REQUIRE_NOTHROW(model->PoseSpriteFrame(true));
            REQUIRE_NOTHROW(reference->PoseSpriteFrame(true));
            model->PoseSpriteFrame(false);
            reference->PoseSpriteFrame(false);
            return elapsed;
        }};

        (void)model->PlayAnim(state, action, nullptr, 0.0f, ModelAnimFlags::NoSmooth);
        (void)reference->PlayAnim(state, action, nullptr, 0.0f, ModelAnimFlags::NoSmooth);
        model->SetDir(mdir {0}, false);
        reference->SetDir(mdir {0}, false);
        model->SetMovementState(true, false, 0);
        reference->SetMovementState(true, false, 0);
        model->PoseSpriteFrame(true);
        reference->PoseSpriteFrame(true);
        model->SetLookDir(mdir {120});
        reference->SetLookDir(mdir {120});
        nanotime selected_at {client->GameTime.GetFrameTime()};
        REQUIRE(turn_callbacks == 1);
        REQUIRE(reference_turn_callbacks == 1);

        // Finish the speed ramp and settle facing before measuring translation on the offset limb point
        advance_pair(std::chrono::milliseconds {100});
        REQUIRE(is_float_equal(model->GetMoveDirAngle(), 60.0f));
        REQUIRE(model->GetMoveDirAngle() == reference->GetMoveDirAngle());
        vec3 local_offset {4.0f, 2.0f, 1.0f};
        auto settled {model->GetBonePos(root, local_offset)};
        auto reference_settled {reference->GetBonePos(root, local_offset)};
        auto zero_offset {model->GetBonePos(root)};
        REQUIRE(settled);
        REQUIRE(reference_settled);
        REQUIRE(zero_offset);
        REQUIRE(settled == reference_settled);
        REQUIRE(settled != zero_offset);

        advance_pair(std::chrono::milliseconds {500});
        advance_pair(std::chrono::milliseconds {500});
        auto before_failure {model->GetBonePos(root, local_offset)};
        auto reference_before_failure {reference->GetBonePos(root, local_offset)};
        REQUIRE(before_failure);
        REQUIRE(reference_before_failure);
        REQUIRE(before_failure == reference_before_failure);
        REQUIRE(reference_before_failure != reference_settled);
        REQUIRE(model->GetMoveDirAngle() == 60.0f);
        REQUIRE(model->GetMovingContext() == CritterAnimationContext::TurnRight);
        REQUIRE(reference->GetMovingContext() == CritterAnimationContext::TurnRight);

        selected_speed = tiny_speed;
        REQUIRE_THROWS_MATCHES(model->SetMovementState(true, false, 0), OverflowException, Catch::Matchers::MessageMatches(Catch::Matchers::ContainsSubstring("Floating point rounding received value out of integer range")));
        REQUIRE(turn_callbacks == 2);
        REQUIRE(reference_turn_callbacks == 1);
        CHECK(model->GetMovingContext() == CritterAnimationContext::TurnRight);
        model->PoseSpriteFrame(false);
        reference->PoseSpriteFrame(false);
        CHECK(model->GetBonePos(root, local_offset) == reference->GetBonePos(root, local_offset));

        // Observe the prior speed and its original completion event before making any successful retry
        advance_pair(std::chrono::milliseconds {500});
        advance_pair(std::chrono::milliseconds {500});
        auto after_failure {model->GetBonePos(root, local_offset)};
        auto reference_after_failure {reference->GetBonePos(root, local_offset)};
        REQUIRE(after_failure);
        REQUIRE(reference_after_failure);
        REQUIRE(reference_after_failure != reference_before_failure);
        CAPTURE(before_failure->x, before_failure->y, after_failure->x, after_failure->y, reference_after_failure->x, reference_after_failure->y);
        CHECK(after_failure == reference_after_failure);
        CHECK(model->GetMoveDirAngle() == reference->GetMoveDirAngle());
        CHECK(model->GetStateAnim() == reference->GetStateAnim());
        CHECK(model->GetActionAnim() == reference->GetActionAnim());
        CHECK(model->GetMovingContext() == CritterAnimationContext::TurnRight);
        CHECK(reference->GetMovingContext() == CritterAnimationContext::TurnRight);
        CHECK(turn_callbacks == 2);
        CHECK(reference_turn_callbacks == 1);

        timespan completion {std::chrono::seconds {4}};
        int32_t completion_frames {0};

        while (client->GameTime.GetFrameTime() - selected_at < completion + std::chrono::milliseconds {200}) {
            REQUIRE(completion_frames < 8);
            advance_pair(std::chrono::milliseconds {500});
            completion_frames++;
        }

        CAPTURE(completion_frames, turn_callbacks, reference_turn_callbacks);
        CHECK(reference->GetMovingContext() == CritterAnimationContext::Default);
        CHECK(model->GetMovingContext() == CritterAnimationContext::Default);
        CHECK(model->GetMoveDirAngle() == reference->GetMoveDirAngle());
        auto completed {model->GetBonePos(root, local_offset)};
        auto reference_completed {reference->GetBonePos(root, local_offset)};
        REQUIRE(completed);
        REQUIRE(reference_completed);
        CHECK(completed == reference_completed);
        CHECK(turn_callbacks == 2);
        CHECK(reference_turn_callbacks == 1);

        selected_speed = normal_speed;
        REQUIRE_NOTHROW(model->SetMovementState(true, false, 0));
        REQUIRE_NOTHROW(reference->SetMovementState(true, false, 0));
        model->PoseSpriteFrame(false);
        reference->PoseSpriteFrame(false);
        CHECK(model->GetMovingContext() == reference->GetMovingContext());
        CHECK(model->GetBonePos(root, local_offset) == reference->GetBonePos(root, local_offset));
    }

    SECTION("NestedInitializerDirectionWinsOverTheOuterSelection")
    {
        float32_t turn_threshold {client->Settings->Model.BodyTurnThreshold};
        CAPTURE(turn_threshold);
        REQUIRE(std::isfinite(turn_threshold));
        REQUIRE(turn_threshold >= 0.0f);
        REQUIRE(turn_threshold < 120.0f);

        auto reference {factory->GetModelMngr()->CreateModel(model_path)};
        REQUIRE(reference);
        REQUIRE(reference.as_ptr() != model.as_ptr());
        reference->SetupFrame(isize32 {128, 128}, ipos32 {64, 96});
        REQUIRE(reference->HasAnimation(state, action));
        REQUIRE(reference->FindBone(root));

        bool arm_reentry {false};
        bool reentry_requested {false};
        bool inside_reentry {false};
        int32_t outer_callbacks {0};
        int32_t nested_callbacks {0};
        int32_t reference_turn_callbacks {0};
        model->SetAnimInitCallback([&](CritterAnimationContext context, int32_t, CritterStateAnim& selected_state, CritterActionAnim& selected_action, CritterAnimationFlags& flags, float32_t& normalized_time, float32_t& playback_speed) {
            selected_state = state;
            selected_action = action;
            flags = CritterAnimationFlags::None;
            normalized_time = context == CritterAnimationContext::TurnRight ? 0.25f : 0.0f;
            playback_speed = context == CritterAnimationContext::TurnRight ? 0.125f : 1.0f;

            if (context == CritterAnimationContext::TurnRight && inside_reentry) {
                nested_callbacks++;
            }

            if (context == CritterAnimationContext::TurnRight && arm_reentry && !reentry_requested) {
                outer_callbacks++;
                reentry_requested = true;
                inside_reentry = true;
                model->SetLookDir(mdir {150});
                inside_reentry = false;

                // This valid stale result must not replace the nested target and its quarter-clip selection
                normalized_time = 0.75f;
            }
        });
        reference->SetAnimInitCallback([&](CritterAnimationContext context, int32_t, CritterStateAnim& selected_state, CritterActionAnim& selected_action, CritterAnimationFlags& flags, float32_t& normalized_time, float32_t& playback_speed) {
            selected_state = state;
            selected_action = action;
            flags = CritterAnimationFlags::None;
            normalized_time = context == CritterAnimationContext::TurnRight ? 0.25f : 0.0f;
            playback_speed = context == CritterAnimationContext::TurnRight ? 0.125f : 1.0f;

            if (context == CritterAnimationContext::TurnRight) {
                reference_turn_callbacks++;
            }
        });

        client->GameTime.FrameAdvance(false);
        client->GameTime.Pause();
        auto resume_clock {scope_exit([&]() noexcept {
            if (client->GameTime.IsPaused()) {
                safe_call([&]() { client->GameTime.Resume(); });
            }
        })};
        (void)model->PlayAnim(state, action, nullptr, 0.0f, ModelAnimFlags::NoSmooth);
        (void)reference->PlayAnim(state, action, nullptr, 0.0f, ModelAnimFlags::NoSmooth);
        model->SetDir(mdir {0}, false);
        reference->SetDir(mdir {0}, false);
        model->SetMovementState(true, false, 0);
        reference->SetMovementState(true, false, 0);
        model->PoseSpriteFrame(true);
        reference->PoseSpriteFrame(true);
        vec3 local_offset {4.0f, 2.0f, 1.0f};
        auto initial {model->GetBonePos(root, local_offset)};
        auto reference_initial {reference->GetBonePos(root, local_offset)};
        REQUIRE(initial);
        REQUIRE(reference_initial);
        REQUIRE(initial == reference_initial);

        arm_reentry = true;
        REQUIRE_NOTHROW(model->SetLookDir(mdir {120}));
        REQUIRE_NOTHROW(reference->SetLookDir(mdir {150}));
        REQUIRE(reentry_requested);
        REQUIRE_FALSE(inside_reentry);
        REQUIRE(outer_callbacks == 1);
        REQUIRE(nested_callbacks == 1);
        REQUIRE(reference_turn_callbacks == 1);
        CHECK(model->GetMovingContext() == CritterAnimationContext::TurnRight);
        CHECK(model->GetMovingContext() == reference->GetMovingContext());

        nanotime selected_at {client->GameTime.GetFrameTime()};
        client->GameTime.Resume();
        coarse_sleep(std::chrono::milliseconds {150});
        client->GameTime.FrameAdvance(true);
        client->GameTime.Pause();
        timespan elapsed {client->GameTime.GetFrameTime() - selected_at};
        INFO("INITIALIZER_REENTRY_FRAME_NS=" << elapsed.nanoseconds());
        REQUIRE(elapsed > timespan {std::chrono::milliseconds {100}});
        REQUIRE(elapsed < timespan {std::chrono::milliseconds {700}});
        REQUIRE_NOTHROW(model->PoseSpriteFrame(true));
        REQUIRE_NOTHROW(reference->PoseSpriteFrame(true));
        model->PoseSpriteFrame(false);
        reference->PoseSpriteFrame(false);

        auto nested_pose {model->GetBonePos(root, local_offset)};
        auto reference_pose {reference->GetBonePos(root, local_offset)};
        auto zero_offset {model->GetBonePos(root)};
        REQUIRE(nested_pose);
        REQUIRE(reference_pose);
        REQUIRE(zero_offset);
        REQUIRE(nested_pose != zero_offset);
        REQUIRE(reference_pose != reference_initial);
        CAPTURE(nested_pose->x, nested_pose->y, reference_pose->x, reference_pose->y, outer_callbacks, nested_callbacks);
        CHECK(model->GetMoveDirAngle() == reference->GetMoveDirAngle());
        CHECK(is_float_equal(model->GetMoveDirAngle(), 30.0f));
        CHECK(model->GetMovingContext() == reference->GetMovingContext());
        CHECK(model->GetStateAnim() == reference->GetStateAnim());
        CHECK(model->GetActionAnim() == reference->GetActionAnim());
        CHECK(nested_pose == reference_pose);
        CHECK(outer_callbacks == 1);
        CHECK(nested_callbacks == 1);
        CHECK(reference_turn_callbacks == 1);
    }

    SECTION("TurnLifetimeUsesRemainingClipTimeAndCurrentSpeed")
    {
        float32_t start_time {0.8f};
        float32_t speed {1.0f};
        float32_t updated_speed {1.0f};
        bool expect_still_turning {false};
        SECTION("NormalizedStartUsesRemainingDuration")
        {
        }
        SECTION("FasterSelectionReschedulesCompletion")
        {
            start_time = 0.2f;
            updated_speed = 4.0f;
        }
        SECTION("SlowerSelectionReschedulesCompletion")
        {
            start_time = 0.5f;
            speed = 2.0f;
            updated_speed = 0.5f;
            expect_still_turning = true;
        }
        model->SetAnimInitCallback([&](CritterAnimationContext, int32_t, CritterStateAnim& selected_state, CritterActionAnim& selected_action, CritterAnimationFlags&, float32_t& normalized_time, float32_t& playback_speed) {
            selected_state = state;
            selected_action = action;
            normalized_time = start_time;
            playback_speed = speed;
        });

        (void)model->PlayAnim(state, action, nullptr, 0.0f, ModelAnimFlags::NoSmooth);
        client->GameTime.FrameAdvance(false);
        client->GameTime.Pause();
        auto resume_clock {scope_exit([&]() noexcept {
            if (client->GameTime.IsPaused()) {
                safe_call([&]() { client->GameTime.Resume(); });
            }
        })};

        model->PoseSpriteFrame(true);
        model->SetDir(mdir {0}, false);
        model->SetMovementState(true, false, 0);
        model->SetLookDir(mdir {120});
        nanotime selected_at {client->GameTime.GetFrameTime()};
        pose();
        INFO("Initial pose elapsed: " << (client->GameTime.GetFrameTime() - selected_at).milliseconds());
        INFO("Selected clip duration: " << model->GetAnimDuration(state, action).milliseconds());
        REQUIRE(model->GetMovingContext() == CritterAnimationContext::TurnRight);
        model->PoseSpriteFrame(false);
        auto before_speed_change {model->GetBonePos(root)};
        speed = updated_speed;
        model->SetMovementState(true, false, 0);
        model->PoseSpriteFrame(false);
        CHECK(model->GetBonePos(root) == before_speed_change);
        client->GameTime.Resume();

        nanotime retimed_at {client->GameTime.GetFrameTime()};

        // Cap logical frames so scheduler stalls cannot skip the intermediate turn state
        nanotime timed_frame_start {client->GameTime.GetFrameTime()};
        coarse_sleep(std::chrono::milliseconds {1100});
        client->GameTime.FrameAdvance(true);

        int64_t timed_delta_ms {(client->GameTime.GetFrameTime() - timed_frame_start).to_ms<int64_t>()};
        INFO("MODEL_TURN_LOGICAL_FRAME|elapsed_ms=" << timed_delta_ms);
        CHECK(timed_delta_ms == 650);

        model->PoseSpriteFrame(true);
        INFO("Time since retiming: " << (client->GameTime.GetFrameTime() - retimed_at).milliseconds());
        INFO("Clip duration: " << model->GetAnimDuration(state, action).milliseconds());
        CHECK(model->GetMovingContext() == (expect_still_turning ? CritterAnimationContext::TurnRight : CritterAnimationContext::Default));

        if (expect_still_turning) {
            coarse_sleep(std::chrono::milliseconds {650});
            client->GameTime.FrameAdvance(true);

            model->PoseSpriteFrame(true);
            CHECK(model->GetMovingContext() == CritterAnimationContext::Default);
        }
    }

    SECTION("FrozenBodyOwnsTheSkeletonWhileMoving")
    {
        (void)model->PlayAnim(state, action, nullptr, 0.5f, ModelAnimFlags::Freeze);
        pose();
        auto frozen {model->GetBonePos(root)};
        REQUIRE(frozen);
        model->SetAnimInitCallback([&](CritterAnimationContext, int32_t, CritterStateAnim& selected_state, CritterActionAnim& selected_action, CritterAnimationFlags& flags, float32_t& normalized_time, float32_t&) {
            selected_state = state;
            selected_action = action;
            flags = CritterAnimationFlags::Freeze;
            normalized_time = 0.0f;
        });

        model->SetMovementState(true, true, 137);
        pose();
        CHECK(model->GetBonePos(root) == frozen);
    }

    SECTION("MovingSelectionCanFreezeWithoutBeingReplacedByDefaultContext")
    {
        int32_t observed_speed {0};
        Entity::EventCallbackData selection {};
        selection.Callback = [&](FuncCallData& call) {
            if (*cast_from_void<CritterAnimationContext*>(call.ArgsData[4]) == CritterAnimationContext::Moving) {
                observed_speed = *cast_from_void<int32_t*>(call.ArgsData[5]);
                *cast_from_void<CritterStateAnim*>(call.ArgsData[1]) = state;
                *cast_from_void<CritterActionAnim*>(call.ArgsData[2]) = action;
                *cast_from_void<CritterAnimationFlags*>(call.ArgsData[6]) = CritterAnimationFlags::Freeze;
                *cast_from_void<float32_t*>(call.ArgsData[7]) = 0.5f;
            }

            return Entity::EventResult::ContinueChain;
        };

        client->OnCritterAnimationPlaybackInit.Subscribe(std::move(selection));
        auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("PolicyMap")), isize32 {320, 200})};
        auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
        map->EnableMapperMode();
        auto critter {map->AddMapperCritter(client->Hashes.to_hashed_string("UnitTestModelCritter"), mpos {6, 6}, mdir {0}, nullptr)};
        critter->SetScaleFactor(2000);
        critter->SetMoving(safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {137}, vector<mdir> {mdir {0}}, vector<uint16_t> {1}, client->GameTime.GetFrameTime(), timespan {}, critter->GetHex(), ipos16 {}, ipos16 {}));
        critter->RefreshView();
        auto actor_model {critter->GetModel()};
        REQUIRE(actor_model);
        CHECK(actor_model->GetStateAnim() == state);
        CHECK(actor_model->GetActionAnim() == action);
        CHECK(observed_speed == 69);
    }

    SECTION("FrozenDefaultSelectionDisablesLocomotionDuringAdvancingAction")
    {
        Entity::EventCallbackData selection {};
        selection.Callback = [&](FuncCallData& call) {
            *cast_from_void<CritterStateAnim*>(call.ArgsData[1]) = state;
            *cast_from_void<CritterActionAnim*>(call.ArgsData[2]) = action;

            if (*cast_from_void<CritterAnimationContext*>(call.ArgsData[4]) != CritterAnimationContext::Action) {
                *cast_from_void<CritterAnimationFlags*>(call.ArgsData[6]) = CritterAnimationFlags::Freeze;
                *cast_from_void<float32_t*>(call.ArgsData[7]) = 1.0f;
            }

            return Entity::EventResult::ContinueChain;
        };
        client->OnCritterAnimationPlaybackInit.Subscribe(std::move(selection));

        auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("PolicyMap")), isize32 {320, 200})};
        auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};

        map->EnableMapperMode();

        auto critter {map->AddMapperCritter(client->Hashes.to_hashed_string("UnitTestModelCritter"), mpos {6, 6}, mdir {0}, nullptr)};
        auto actor_model {critter->GetModel()};
        REQUIRE(actor_model);

        critter->AppendAnim(state, action);
        critter->SetMoving(safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {137}, vector<mdir> {mdir {0}}, vector<uint16_t> {1}, client->GameTime.GetFrameTime(), timespan {}, critter->GetHex(), ipos16 {}, ipos16 {}));
        critter->RefreshView();

        CHECK(actor_model->GetMovingContext() == CritterAnimationContext::Default);
        CHECK(critter->IsAnimPlaying());
        CHECK(actor_model->GetActionAnim() == action);
    }

    SECTION("QueuedFrozenActionOwnsMovingCritterLegs")
    {
        int32_t action_speed {-1};
        Entity::EventCallbackData selection {};
        selection.Callback = [&](FuncCallData& call) {
            *cast_from_void<CritterStateAnim*>(call.ArgsData[1]) = state;
            *cast_from_void<CritterActionAnim*>(call.ArgsData[2]) = action;

            if (*cast_from_void<CritterAnimationContext*>(call.ArgsData[4]) == CritterAnimationContext::Action) {
                action_speed = *cast_from_void<int32_t*>(call.ArgsData[5]);
                *cast_from_void<CritterAnimationFlags*>(call.ArgsData[6]) = CritterAnimationFlags::Freeze;
                *cast_from_void<float32_t*>(call.ArgsData[7]) = 0.5f;
            }

            return Entity::EventResult::ContinueChain;
        };
        client->OnCritterAnimationPlaybackInit.Subscribe(std::move(selection));
        auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("PolicyMap")), isize32 {320, 200})};
        auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
        map->EnableMapperMode();
        auto critter {map->AddMapperCritter(client->Hashes.to_hashed_string("UnitTestModelCritter"), mpos {6, 6}, mdir {0}, nullptr)};
        auto actor_model {critter->GetModel()};
        REQUIRE(actor_model);
        critter->AppendAnim(state, action);
        CHECK(action_speed == 0);
        actor_model->PoseSpriteFrame(true);
        auto frozen {actor_model->GetBonePos(root)};
        REQUIRE(frozen);
        critter->SetMoving(safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {137}, vector<mdir> {mdir {0}}, vector<uint16_t> {1}, client->GameTime.GetFrameTime(), timespan {}, critter->GetHex(), ipos16 {}, ipos16 {}));
        critter->RefreshView();
        coarse_sleep(std::chrono::milliseconds {20});
        advance_short_frame(40);
        actor_model->PoseSpriteFrame(true);
        CHECK(actor_model->GetBonePos(root) == frozen);
        CHECK(critter->IsAnimPlaying());
        critter->StopAnim();
        coarse_sleep(std::chrono::milliseconds {20});
        advance_short_frame(40);
        actor_model->PoseSpriteFrame(true);
        CHECK_FALSE(critter->IsAnimPlaying());
        CHECK(actor_model->GetBonePos(root) != frozen);
        critter->SetScaleFactor(2000);
        critter->AppendAnim(state, action);
        CHECK(action_speed == 69);
    }

    SECTION("LocomotionCallbackReceivesDirectionAndSpeed")
    {
        vector<CritterAnimationContext> contexts {};
        int32_t effective_speed {0};
        model->SetAnimInitCallback([&](CritterAnimationContext context, int32_t moving_speed, CritterStateAnim& selected_state, CritterActionAnim& selected_action, CritterAnimationFlags&, float32_t&, float32_t& speed) {
            contexts.emplace_back(context);
            effective_speed = moving_speed;
            selected_state = state;
            selected_action = action;
            speed = 0.73f;
        });

        model->SetDir(mdir {0}, false);
        model->SetMovementState(true, true, 137);
        CHECK(effective_speed == 137);
        CHECK(model->GetMovingContext() == CritterAnimationContext::Moving);
        model->SetMoveDir(mdir {180}, true);
        CHECK(model->GetMovingContext() == CritterAnimationContext::MovingBack);
        model->SetMovementState(true, false, 0);
        model->SetLookDir(mdir {120});
        CHECK(std::ranges::find(contexts, CritterAnimationContext::TurnRight) != contexts.end());
        model->SetMoveDir(mdir {120}, false);
        model->SetLookDir(mdir {0});
        CHECK(std::ranges::find(contexts, CritterAnimationContext::TurnLeft) != contexts.end());
        coarse_sleep(std::chrono::milliseconds {1500});
        client->GameTime.FrameAdvance(false);
        model->PoseSpriteFrame(true);
        CHECK(model->GetMovingContext() == CritterAnimationContext::Default);
        (void)model->PlayAnim(state, action, nullptr, 0.0f, ModelAnimFlags::PlayOnce);
        pose();
        CHECK(model->GetActionAnim() == action);
    }
}

TEST_CASE("DrivenBoneEventServesEveryAdvancedPose")
{
    auto resources {MakeBoneChainModelResources({{"Models/RuntimeInstance.fo3d", "DrivenBone Nozzle Z 30\nDrivenBone Limb Z 30\nSeat Limb\nAnim 401 509 ModelFile Base\n"}})};
    auto settings {MakeClientTestSettings()};
    constexpr int32_t frame_cap {10};
    BakerTests::OverrideSetting(settings.Common.DebugFrameTimeCapMs, frame_cap);

    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("PolicyMap")), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();
    hstring critter_proto {client->Hashes.to_hashed_string("UnitTestModelCritter")};
    hstring limb {client->Hashes.to_hashed_string("Limb")};
    hstring nozzle {client->Hashes.to_hashed_string("Nozzle")};
    auto critter {map->AddMapperCritter(critter_proto, mpos {6, 6}, mdir {0}, nullptr)};
    ident_t critter_id {critter->GetId()};
    REQUIRE(critter->IsModel());

    // The sprite manager holds a drawn model the same way while its pose runs scripts
    auto model {critter->GetModel()->shared_from_this()};

    auto next_frame {[&] {
        coarse_sleep(std::chrono::milliseconds {5});
        client->GameTime.FrameAdvance(true);
    }};

    next_frame();
    model->PoseSpriteFrame(true);

    struct DrivenBoneCall
    {
        ident_t CritterId {};
        hstring BoneName {};
        timespan Elapsed {};
        float32_t BodyTurn {};
        float32_t Angle {};
    };

    vector<DrivenBoneCall> calls {};
    bool replace_model {false};

    Entity::EventCallbackData driven_bone {};
    driven_bone.Callback = [&](FuncCallData& call) {
        nptr<Entity> entity {*cast_from_void<Entity**>(call.ArgsData[0])};
        auto cr {entity.dyn_cast<CritterHexView>()};
        hstring bone_name {*cast_from_void<hstring*>(call.ArgsData[1])};
        float32_t& angle {*cast_from_void<float32_t*>(call.ArgsData[4])};
        calls.emplace_back(DrivenBoneCall {
            .CritterId = cr ? cr->GetId() : ident_t {},
            .BoneName = bone_name,
            .Elapsed = *cast_from_void<timespan*>(call.ArgsData[2]),
            .BodyTurn = *cast_from_void<float32_t*>(call.ArgsData[3]),
            .Angle = angle,
        });

        angle += bone_name == nozzle ? 1.0f : 2.0f;

        if (replace_model) {
            replace_model = false;
            critter->RefreshModel();
        }

        return Entity::EventResult::ContinueChain;
    };
    client->OnCritterAnimationDrivenBone.Subscribe(std::move(driven_bone));
    auto unsubscribe {scope_exit([&client]() noexcept { client->OnCritterAnimationDrivenBone.UnsubscribeAll(); })};

    SECTION("EveryBoneIsAskedInItsOrderWithTheTurnStillToMake")
    {
        nanotime pose_time {client->GameTime.GetFrameTime()};
        model->SetMoveDir(mdir {90}, true);

        for (int32_t pose_index {0}; pose_index < 3; pose_index++) {
            CAPTURE(pose_index);
            float32_t body_angle {model->GetMoveDirAngle()};
            float32_t body_turn {GeometryHelper::GetDirAngleDiffSided(body_angle, 90.0f)};
            REQUIRE(body_turn < -1.0f);

            next_frame();
            timespan elapsed {client->GameTime.GetFrameTime() - pose_time};
            pose_time = client->GameTime.GetFrameTime();
            calls.clear();
            model->PoseSpriteFrame(true);

            REQUIRE(calls.size() == 2);
            CHECK(calls[0].BoneName == nozzle);
            CHECK(calls[1].BoneName == limb);

            // The angle left by the previous pose comes back
            CHECK(calls[0].Angle == 1.0f * numeric_cast<float32_t>(pose_index));
            CHECK(calls[1].Angle == 2.0f * numeric_cast<float32_t>(pose_index));

            for (const DrivenBoneCall& call : calls) {
                CHECK(call.CritterId == critter_id);
                CHECK(call.Elapsed == elapsed);
                CHECK(call.BodyTurn == body_turn);
            }

            CHECK(model->GetMoveDirAngle() != body_angle);
        }
    }

    SECTION("PoseWithoutElapsedTimeAsksNothing")
    {
        next_frame();
        model->PoseSpriteFrame(false);
        CHECK(calls.empty());

        model->PoseSpriteFrame(true);
        CHECK(calls.size() == 2);

        calls.clear();
        model->PoseSpriteFrame(true);
        CHECK(calls.empty());
    }

    SECTION("NewModelStartsFromZeroAndTheOldOneFallsSilent")
    {
        next_frame();
        model->PoseSpriteFrame(true);
        REQUIRE(calls.size() == 2);

        critter->RefreshModel();
        auto new_model {critter->GetModel()};
        REQUIRE(new_model);
        REQUIRE(new_model != model.get());

        next_frame();
        calls.clear();
        model->PoseSpriteFrame(true);
        CHECK(calls.empty());

        new_model->PoseSpriteFrame(true);
        REQUIRE(calls.size() == 2);
        CHECK(calls[0].Angle == 0.0f);
        CHECK(calls[1].Angle == 0.0f);
    }

    SECTION("DestroyedCritterIsNotReported")
    {
        map->DestroyCritter(critter);

        next_frame();
        model->PoseSpriteFrame(true);
        CHECK(calls.empty());
    }

    SECTION("MountedModelReportsItsOwnCritter")
    {
        auto rider {map->AddMapperCritter(critter_proto, mpos {6, 6}, mdir {0}, nullptr)};
        rider->SetIsAttached(true);
        rider->SetAttachMaster(critter->GetId());
        critter->SetAttachedCritters({rider->GetId()});
        critter->MountCritter(rider, limb);
        REQUIRE(rider->IsMounted());

        next_frame();
        calls.clear();
        model->PoseSpriteFrame(true);

        REQUIRE(calls.size() == 4);
        CHECK(calls[0].CritterId == critter_id);
        CHECK(calls[1].CritterId == critter_id);
        CHECK(calls[2].CritterId == rider->GetId());
        CHECK(calls[3].CritterId == rider->GetId());
        CHECK(calls[2].BoneName == nozzle);
        CHECK(calls[3].BoneName == limb);
    }

    SECTION("HandlerMayReplaceTheModelItIsAskedAbout")
    {
        replace_model = true;
        next_frame();
        CHECK_NOTHROW(model->PoseSpriteFrame(true));
        CHECK(calls.size() == 1);
        CHECK(critter->GetModel() != model.get());

        next_frame();
        calls.clear();
        model->PoseSpriteFrame(true);
        CHECK(calls.empty());
    }
}

TEST_CASE("DrivenBoneAngleIsLimitedOnlyInThePose")
{
    constexpr string_view driven_path {"Models/Driven.fo3d"};
    constexpr string_view plain_path {"Models/Plain.fo3d"};
    auto resources {MakeBoneChainModelResources({
        {string {driven_path}, "DrivenBone Limb Z 30\nAnim 401 509 ModelFile Base\n"},
        {string {plain_path}, "Anim 401 509 ModelFile Base\n"},
    })};
    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);
    hstring limb {client->Hashes.to_hashed_string("Limb")};

    auto make_model {[&](string_view path) {
        auto model {factory->GetModelMngr()->CreateModel(path)};
        REQUIRE(model);
        model->SetupFrame(isize32 {128, 128}, ipos32 {64, 96});
        (void)model->PlayAnim(static_cast<CritterStateAnim>(401), static_cast<CritterActionAnim>(509), nullptr, 0.0f, ModelAnimFlags::Freeze);
        return model;
    }};

    auto next_frame {[&] {
        coarse_sleep(std::chrono::milliseconds {5});
        client->GameTime.FrameAdvance(true);
    }};

    SECTION("PoseStopsAtTheDeclaredAngle")
    {
        // The far point turns a tenth of a degree into a visible shift
        auto limb_tip {[&](float32_t given) -> ipos32 {
            auto model {make_model(driven_path)};
            model->SetDrivenAngleCallback([given](hstring, timespan, float32_t, float32_t& angle) { angle = given; });
            next_frame();
            model->PoseSpriteFrame(true);
            auto pos {model->GetBonePos(limb, vec3 {0.0f, 100.0f, 0.0f})};
            REQUIRE(pos);
            return *pos;
        }};

        CHECK(limb_tip(45.0f) == limb_tip(30.0f));
        CHECK(limb_tip(-45.0f) == limb_tip(-30.0f));
        CHECK(limb_tip(29.0f) != limb_tip(30.0f));
        CHECK(limb_tip(-30.0f) != limb_tip(30.0f));
        CHECK(limb_tip(0.0f) != limb_tip(29.0f));
    }

    SECTION("HandlerReadsTheAngleItLeft")
    {
        auto model {make_model(driven_path)};
        float32_t received {-1.0f};
        model->SetDrivenAngleCallback([&received](hstring, timespan, float32_t, float32_t& angle) {
            received = angle;
            angle = 45.0f;
        });

        next_frame();
        model->PoseSpriteFrame(true);
        CHECK(received == 0.0f);

        next_frame();
        model->PoseSpriteFrame(true);
        CHECK(received == 45.0f);
    }

    SECTION("NonFiniteAngleIsRefused")
    {
        float32_t bad_angle {GENERATE(std::numeric_limits<float32_t>::quiet_NaN(), std::numeric_limits<float32_t>::infinity())};
        auto model {make_model(driven_path)};
        float32_t received {-1.0f};
        float32_t given {5.0f};
        model->SetDrivenAngleCallback([&received, &given](hstring, timespan, float32_t, float32_t& angle) {
            received = angle;
            angle = given;
        });

        next_frame();
        model->PoseSpriteFrame(true);

        given = bad_angle;
        next_frame();
        CHECK_THROWS_WITH(model->PoseSpriteFrame(true), Catch::Matchers::ContainsSubstring("Driven bone angle is not finite"));

        given = 6.0f;
        next_frame();
        CHECK_NOTHROW(model->PoseSpriteFrame(true));
        CHECK(received == 5.0f);
    }

    SECTION("ModelWithoutDrivenBonesAsksNothing")
    {
        auto model {make_model(plain_path)};
        int32_t calls {0};
        model->SetDrivenAngleCallback([&calls](hstring, timespan, float32_t, float32_t&) { calls++; });

        next_frame();
        model->PoseSpriteFrame(true);
        CHECK(calls == 0);
    }
}

TEST_CASE("RotationBonesShareTheTurnBetweenTheLookAndTheBody")
{
    constexpr string_view turned_path {"Models/Turned.fo3d"};
    constexpr string_view driven_path {"Models/Driven.fo3d"};
    auto resources {MakeBoneChainModelResources({
        {string {turned_path}, "RotationBone Limb 0.6\nRotationBone Nozzle 0.4\nAnim 401 509 ModelFile Base\n"},
        {string {driven_path}, "DrivenBone Limb X 180\nDrivenBone Nozzle X 180\nAnim 401 509 ModelFile Base\n"},
    })};
    auto settings {MakeClientTestSettings()};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);
    hstring limb {client->Hashes.to_hashed_string("Limb")};
    hstring nozzle {client->Hashes.to_hashed_string("Nozzle")};
    auto state {static_cast<CritterStateAnim>(401)};
    auto action {static_cast<CritterActionAnim>(509)};

    auto make_model {[&](string_view path) {
        auto model {factory->GetModelMngr()->CreateModel(path)};
        REQUIRE(model);
        model->SetupFrame(isize32 {128, 128}, ipos32 {64, 96});
        (void)model->PlayAnim(state, action, nullptr, 0.0f, ModelAnimFlags::NoSmooth);
        return model;
    }};

    int32_t look_dir {50};
    int32_t move_dir {0};
    bool moving {false};
    float32_t turn {50.0f};
    auto context {CritterAnimationContext::Default};

    SECTION("Standing")
    {
        // The values above: the body faces direction zero and the look is turned away from it
    }

    SECTION("WalkingForward")
    {
        moving = true;
        context = CritterAnimationContext::Moving;
    }

    SECTION("WalkingBack")
    {
        // The body shows its back to the movement, so only the rest of the half turn stays for the bones
        look_dir = 10;
        move_dir = 180;
        moving = true;
        turn = 10.0f;
        context = CritterAnimationContext::MovingBack;
    }

    auto turned {make_model(turned_path)};
    turned->SetAnimInitCallback([&](CritterAnimationContext, int32_t, CritterStateAnim& selected_state, CritterActionAnim& selected_action, CritterAnimationFlags&, float32_t&, float32_t&) {
        selected_state = state;
        selected_action = action;
    });
    turned->SetMoveDir(mdir {move_dir}, false);
    turned->SetLookDir(mdir {look_dir});
    turned->SetMovementState(moving, moving, moving ? 137 : 0);
    REQUIRE(turned->GetMovingContext() == context);

    // Driven bones around the same axis take the expected angles as they are; the body faces the same side in every case
    auto driven {make_model(driven_path)};
    driven->SetMoveDir(mdir {0}, false);
    driven->SetDrivenAngleCallback([limb, turn](hstring bone_name, timespan, float32_t, float32_t& angle) { angle = turn * (bone_name == limb ? -0.6f : -0.4f); });
    auto straight {make_model(driven_path)};
    straight->SetMoveDir(mdir {0}, false);

    coarse_sleep(std::chrono::milliseconds {5});
    client->GameTime.FrameAdvance(true);
    turned->PoseSpriteFrame(true);
    driven->PoseSpriteFrame(true);
    straight->PoseSpriteFrame(true);

    // A bone's own axis as the screen sees it: a rotation bone also moves around its parent, a driven one stays in place
    auto bone_axis {[](const auto& model, hstring bone) -> ipos32 {
        auto start {model->GetBonePos(bone)};
        auto end {model->GetBonePos(bone, vec3 {0.0f, 100.0f, 0.0f})};
        REQUIRE(start);
        REQUIRE(end);
        return *end - *start;
    }};

    for (hstring bone : {limb, nozzle}) {
        CAPTURE(bone.as_str());
        ipos32 turned_axis {bone_axis(turned, bone)};
        ipos32 driven_axis {bone_axis(driven, bone)};
        ipos32 straight_axis {bone_axis(straight, bone)};
        CAPTURE(turned_axis.x, turned_axis.y, driven_axis.x, driven_axis.y, straight_axis.x, straight_axis.y);

        // Every end of an axis is rounded to a pixel, and one degree moves this axis by dozens of them
        CHECK(std::abs(turned_axis.x - driven_axis.x) <= 2);
        CHECK(std::abs(turned_axis.y - driven_axis.y) <= 2);
        CHECK(std::abs(turned_axis.y - straight_axis.y) > 20);
    }
}

TEST_CASE("MovementClipOwnsTheBonesOutsideTheTurnedPart")
{
    constexpr string_view limb_path {"Models/TurnedLimb.fo3d"};
    constexpr string_view nozzle_path {"Models/TurnedNozzle.fo3d"};
    auto resources {MakeBoneChainModelResources({
        {string {limb_path}, "RotationBone Limb 0.6\nAnim 401 509 ModelFile Base\n"},
        {string {nozzle_path}, "RotationBone Nozzle 0.6\nAnim 401 509 ModelFile Base\n"},
    })};
    auto settings {MakeClientTestSettings()};
    constexpr int32_t frame_cap {250};
    BakerTests::OverrideSetting(settings.Common.DebugFrameTimeCapMs, frame_cap);
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);
    hstring limb {client->Hashes.to_hashed_string("Limb")};
    auto state {static_cast<CritterStateAnim>(401)};
    auto action {static_cast<CritterActionAnim>(509)};
    float32_t movement_start {0.0f};
    auto movement_flags {CritterAnimationFlags::None};

    auto make_model {[&](string_view path) {
        auto model {factory->GetModelMngr()->CreateModel(path)};
        REQUIRE(model);
        model->SetupFrame(isize32 {128, 128}, ipos32 {64, 96});
        model->SetAnimInitCallback([&](CritterAnimationContext, int32_t, CritterStateAnim& selected_state, CritterActionAnim& selected_action, CritterAnimationFlags& flags, float32_t& normalized_time, float32_t&) {
            selected_state = state;
            selected_action = action;
            flags = movement_flags;
            normalized_time = movement_start;
        });
        return model;
    }};

    SECTION("MovementClipDoesNotPoseTheTurnedPart")
    {
        bool limb_is_turned {GENERATE(false, true)};
        CAPTURE(limb_is_turned);
        auto walking {make_model(limb_is_turned ? limb_path : nozzle_path)};
        auto standing {make_model(limb_is_turned ? limb_path : nozzle_path)};
        movement_start = 0.5f;
        movement_flags = CritterAnimationFlags::Freeze;

        (void)walking->PlayAnim(state, action, nullptr, 0.0f, ModelAnimFlags::NoSmooth);
        (void)standing->PlayAnim(state, action, nullptr, 0.0f, ModelAnimFlags::NoSmooth);
        walking->SetMovementState(true, true, 137);
        coarse_sleep(std::chrono::milliseconds {5});
        client->GameTime.FrameAdvance(true);
        walking->PoseSpriteFrame(true);
        standing->PoseSpriteFrame(true);

        auto walking_pos {walking->GetBonePos(limb)};
        auto standing_pos {standing->GetBonePos(limb)};
        REQUIRE(walking_pos);
        REQUIRE(standing_pos);
        CHECK((*walking_pos == *standing_pos) == limb_is_turned);
    }

    SECTION("EventsComeFromTheClipThatPosesTheirBone")
    {
        float32_t body_start {0.2f};
        float32_t body_speed {1.0f};
        bool moving {true};
        int32_t expected_limb_events {0};
        int32_t expected_plain_events {0};

        // The frame carries a clip over both events of its first half: the plain one and the one of the limb
        SECTION("MovementClip")
        {
            body_start = 0.0f;
            body_speed = 0.1f;
            movement_start = 0.2f;
            expected_limb_events = 1;
        }

        SECTION("BodyClipUnderMovement")
        {
            movement_flags = CritterAnimationFlags::Freeze;
            expected_plain_events = 1;
        }

        SECTION("BodyClipAlone")
        {
            moving = false;
            expected_limb_events = 1;
            expected_plain_events = 1;
        }

        auto model {make_model(nozzle_path)};
        hstring limb_event {client->Hashes.to_hashed_string("TestLimb")};
        hstring plain_event {client->Hashes.to_hashed_string("TestQuarter")};
        int32_t limb_events {0};
        int32_t plain_events {0};
        int32_t other_events {0};
        model->SetAnimationEventCallback([&](hstring event_name, hstring bone_name) {
            if (event_name == limb_event) {
                CHECK(bone_name == limb);
                limb_events++;
            }
            else if (event_name == plain_event) {
                CHECK_FALSE(bone_name);
                plain_events++;
            }
            else {
                other_events++;
            }
        });

        (void)model->PlayAnim(state, action, nullptr, body_start, ModelAnimFlags::NoSmooth, body_speed);
        model->SetMovementState(moving, moving, moving ? 137 : 0);
        model->PoseSpriteFrame(true);
        CHECK(limb_events + plain_events + other_events == 0);

        coarse_sleep(std::chrono::milliseconds {220});
        client->GameTime.FrameAdvance(true);
        model->PoseSpriteFrame(true);
        CHECK(limb_events == expected_limb_events);
        CHECK(plain_events == expected_plain_events);
        CHECK(other_events == 0);
    }
}

TEST_CASE("MountedModelMayLeaveItsSeatDuringItsOwnPose")
{
    auto resources {MakeBoneChainModelResources({{"Models/RuntimeInstance.fo3d", "RotationBone Nozzle 0.6\nDrivenBone Limb Z 30\nSeat Limb\nAnim 401 509 ModelFile Base\n"}})};
    auto settings {MakeClientTestSettings()};
    constexpr int32_t frame_cap {80};
    BakerTests::OverrideSetting(settings.Common.DebugFrameTimeCapMs, frame_cap);

    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("PolicyMap")), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();
    hstring critter_proto {client->Hashes.to_hashed_string("UnitTestModelCritter")};
    hstring seat {client->Hashes.to_hashed_string("Limb")};
    auto state {static_cast<CritterStateAnim>(401)};
    auto action {static_cast<CritterActionAnim>(509)};

    string_view moment {GENERATE(as<string_view> {}, "driven bone", "end of a turn", "clip event")};
    string_view change {GENERATE(as<string_view> {}, "leaving the seat", "model change", "model change of the vehicle")};
    CAPTURE(moment, change);

    auto vehicle {map->AddMapperCritter(critter_proto, mpos {6, 6}, mdir {0}, nullptr)};
    auto rider {map->AddMapperCritter(critter_proto, mpos {6, 6}, mdir {0}, nullptr)};
    auto passenger {map->AddMapperCritter(critter_proto, mpos {6, 6}, mdir {0}, nullptr)};
    vehicle->SetAttachedCritters({rider->GetId(), passenger->GetId()});

    for (ptr<CritterHexView> cr : {rider, passenger}) {
        cr->SetIsAttached(true);
        cr->SetAttachMaster(vehicle->GetId());
        vehicle->MountCritter(cr, seat);
        REQUIRE(cr->IsMounted());
    }

    // The sprite manager holds only the drawn model of the vehicle while its pose runs scripts
    auto vehicle_model {vehicle->GetModel()->shared_from_this()};
    weak_ptr<ModelInstance> rider_model {rider->GetModel()->shared_from_this()};
    bool armed {false};
    int32_t change_count {0};
    int32_t late_calls {0};
    int32_t passenger_poses {0};
    bool alive_in_its_call {false};

    auto report {[&](FuncCallData& call, string_view source) {
        nptr<Entity> entity {*cast_from_void<Entity**>(call.ArgsData[0])};
        auto cr {entity.dyn_cast<CritterHexView>()};

        if (cr == passenger && source == "driven bone") {
            passenger_poses++;
        }
        if (cr != rider) {
            return;
        }
        if (change_count != 0 && source != "end of a turn") {
            late_calls++;
        }
        if (!armed || source != moment) {
            return;
        }

        armed = false;
        change_count++;

        if (change == "leaving the seat") {
            vehicle->UnmountCritter(rider);
        }
        else if (change == "model change") {
            rider->RefreshModel();
        }
        else {
            vehicle->RefreshModel();
        }

        alive_in_its_call = !!rider_model.lock();
    }};

    Entity::EventCallbackData driven_bone {};
    driven_bone.Callback = [&](FuncCallData& call) {
        report(call, "driven bone");
        return Entity::EventResult::ContinueChain;
    };
    Entity::EventCallbackData clip_event {};
    clip_event.Callback = [&](FuncCallData& call) {
        report(call, "clip event");
        return Entity::EventResult::ContinueChain;
    };
    Entity::EventCallbackData selection {};
    selection.Callback = [&](FuncCallData& call) {
        auto context {*cast_from_void<CritterAnimationContext*>(call.ArgsData[4])};

        if (context == CritterAnimationContext::TurnLeft || context == CritterAnimationContext::TurnRight) {
            *cast_from_void<CritterStateAnim*>(call.ArgsData[1]) = state;
            *cast_from_void<CritterActionAnim*>(call.ArgsData[2]) = action;
        }
        else {
            report(call, "end of a turn");
        }

        return Entity::EventResult::ContinueChain;
    };
    client->OnCritterAnimationDrivenBone.Subscribe(std::move(driven_bone));
    client->OnCritterAnimationEvent.Subscribe(std::move(clip_event));
    client->OnCritterAnimationPlaybackInit.Subscribe(std::move(selection));
    auto unsubscribe {scope_exit([&client]() noexcept {
        client->OnCritterAnimationDrivenBone.UnsubscribeAll();
        client->OnCritterAnimationEvent.UnsubscribeAll();
        client->OnCritterAnimationPlaybackInit.UnsubscribeAll();
    })};

    {
        // One frame carries the clip over its events and past the end of the turn
        auto model {rider->GetModel()};
        REQUIRE(model);
        model->SetSpeed(20.0f);
        (void)model->PlayAnim(state, action, nullptr, 0.0f, ModelAnimFlags::NoSmooth);

        if (moment == "end of a turn") {
            model->SetDir(mdir {0}, false);
            model->SetMovementState(true, false, 0);
            model->SetLookDir(mdir {120});
            REQUIRE(model->GetMovingContext() == CritterAnimationContext::TurnRight);
        }
    }

    vehicle_model->PoseSpriteFrame(true);
    coarse_sleep(std::chrono::milliseconds {60});
    client->GameTime.FrameAdvance(true);
    armed = true;
    passenger_poses = 0;
    CHECK_NOTHROW(vehicle_model->PoseSpriteFrame(true));

    CHECK(change_count == 1);
    CHECK(alive_in_its_call);
    CHECK(late_calls == 0);
    CHECK(rider->IsMounted() == (change != "leaving the seat"));

    // The passenger behind the rider keeps its turn in this pose; only a replaced vehicle model falls silent as a whole
    CHECK(passenger->IsMounted());
    CHECK(passenger_poses == (change == "model change of the vehicle" ? 0 : 1));

    // The old model of the rider ends with its seat or with the vehicle model that still carries it
    vehicle_model.reset();
    CHECK_FALSE(rider_model.lock());

    coarse_sleep(std::chrono::milliseconds {5});
    client->GameTime.FrameAdvance(true);
    REQUIRE(vehicle->GetModel());
    REQUIRE(rider->GetModel());
    CHECK_NOTHROW(vehicle->GetModel()->PoseSpriteFrame(true));
    CHECK_NOTHROW(rider->GetModel()->GetRoot()->PoseSpriteFrame(true));
}

TEST_CASE("AttachmentMayLeaveItsCarrierDuringThePoseOfARider")
{
    constexpr string_view mesh_path {"Models/CarrierAttachment.fbx"};
    constexpr string_view attached_path {"Models/CarrierAttachmentItem.fbx"};
    constexpr string_view model_path {"Models/CarrierAttachment.fo3d"};
    constexpr string_view description {"Model CarrierAttachment.fbx\nSeat Limb\nDrivenBone Limb Z 30\nLayer 3\nValue 1 Attach CarrierAttachmentItem.fbx Link Limb\nAnim 1 1 CarrierAttachment.fbx Base\n"};
    auto mesh_blob {MakeSkinnedRuntimeModelMesh()};
    auto attached_blob {MakeSkinnedRuntimeModelMesh()};
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, MakeUnitTestModelAnimationInfo(model_path));
    resources.emplace_back(string {mesh_path}, mesh_blob);
    resources.emplace_back(string {attached_path}, attached_blob);
    resources.emplace_back(string {model_path}, MakeRuntimeModelDescription(model_path, mesh_path, mesh_blob, {}, attached_path, &attached_blob, true, {}, 0.0f, nullptr, description));

    auto settings {MakeClientTestSettings()};
    RecordingModelEffect effect {};
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    client->EffectMngr.Effects.SkinnedModel = &effect;
    client->EffectMngr.Effects.SkinnedModelDefault = &effect;
    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);

    auto play {[](ptr<ModelInstance> model, bool with_attachment) {
        int32_t layers[MODEL_LAYERS_COUNT] {};
        layers[3] = with_attachment ? 1 : 0;
        (void)model->PlayAnim(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(1), layers, 0.0f, ModelAnimFlags::None);
    }};

    // The rider joins first, so the pose of the carrier reaches the attachment after it
    auto carrier {factory->GetModelMngr()->CreateModel(model_path)};
    REQUIRE(carrier);
    carrier->StartMeshGeneration();
    carrier->SetupFrame(isize32 {128, 128}, ipos32 {64, 96});
    auto rider {carrier->MountModel(client->Hashes.to_hashed_string(model_path), client->Hashes.to_hashed_string("Limb"))};
    play(rider, false);
    play(carrier.as_ptr(), true);

    auto count_drawn_indices {[&]() -> size_t {
        effect.IndexCounts.clear();
        carrier->DrawSpriteFrame(ModelSpritePasses::Body);
        return std::accumulate(effect.IndexCounts.begin(), effect.IndexCounts.end(), size_t {0});
    }};

    carrier->PoseSpriteFrame(true);
    size_t indices_with_attachment {count_drawn_indices()};

    bool armed {true};
    rider->SetDrivenAngleCallback([&](hstring, timespan, float32_t, float32_t&) {
        if (std::exchange(armed, false)) {
            play(carrier.as_ptr(), false);
        }
    });

    coarse_sleep(std::chrono::milliseconds {5});
    client->GameTime.FrameAdvance(true);
    carrier->PoseSpriteFrame(true);
    CHECK_FALSE(armed);

    // The dropped model is released after the pose and leaves the meshes of the carrier alone
    size_t indices_without_attachment {count_drawn_indices()};
    CHECK(indices_without_attachment > 0);
    CHECK(indices_without_attachment < indices_with_attachment);
}

#endif

TEST_CASE("ClientUserConfigUsesTheLoadedLocalSettingsSource", "[client][settings]")
{
    bool map_options {GENERATE(false, true)};
    string root {MakeTempClientResourceDir("local_settings_source")};
    auto cleanup {scope_exit([&root]() noexcept { (void)fs::remove_dir_tree(root); })};
    string config_path {strex(root).combine_path("Startup.fomain").str()};
    // The saved languages must be baked, or the saved-language fallback replaces them
    REQUIRE(fs::write_file(config_path, "Common.CachePath = CacheA\nClient.Language = russ\nCommon.Languages = russ engl ru18:russ en18:engl\n"));
    CacheStorage original_cache {fs::make_writable_path(root, "CacheA")};
    original_cache.SetString(LOCAL_CONFIG_NAME, "Common.CachePath = CacheB\nClient.Language = ru18\n");

    auto settings {MakeClientTestSettings()};
    settings.ApplyWritableRoot(root);
    settings.SetSettingValue(SettingNames::Common_CachePath, "CacheA");
    settings.SetSettingValue(SettingNames::Common_Languages, "russ engl ru18:russ en18:engl");
    char program[] {"client_settings_test"};
    vector<CommandLineArg> local_args {program};
    ApplyAppSettingsOverrides(settings, CommandLineArgs {local_args});
    REQUIRE(settings.Client.Language == "ru18");
    REQUIRE(settings.Common.CachePath == "CacheB");

    {
        auto client {ClientEngineTests::MakeClientEngine(settings)};
        auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
        client->Cache.SetString("other-entry", "kept-in-cache-b");
        if (map_options) {
            map<string, string> options {{"Client.Language", "en18"}};
            Client_Game_SetUserConfig(client, options);
        }
        else {
            vector<string> options {"Client.Language", "en18"};
            Client_Game_SetUserConfig(client, options);
        }
    }

    CacheStorage other_cache {fs::make_writable_path(root, "CacheB")};
    CHECK(other_cache.GetString("other-entry") == "kept-in-cache-b");
    char apply_config[] {"--ApplyConfig"};
    char writable_root[] {"--Common.UserWritablePath"};
    vector<CommandLineArg> restart_args {program, apply_config, config_path.data(), writable_root, root.data()};
    auto restarted {LoadAppSettings(CommandLineArgs {restart_args})};
    CHECK(restarted.Client.Language == "en18");
}

TEST_CASE("ClientUserConfigKeepsExistingCachePaths", "[client][settings]")
{
    int32_t mode {GENERATE(0, 1, 2)};
    string root {MakeTempClientResourceDir("user_config_cache")};
    auto cleanup {scope_exit([&root]() noexcept { (void)fs::remove_dir_tree(root); })};
    auto settings {MakeClientTestSettings()};
    settings.ApplyWritableRoot(root);
    settings.SetSettingValue(SettingNames::Common_CachePath, "CacheA");
    char program[] {"client_settings_test"};
    char cache_option[] {"--Common.CachePath"};
    char cache_value[] {"CacheA"};
    vector<CommandLineArg> args {program};

    if (mode == 1) {
        args.emplace_back(cache_option);
        args.emplace_back(cache_value);
    }
    if (mode != 2) {
        ApplyAppSettingsOverrides(settings, CommandLineArgs {args});
        REQUIRE(settings.GetLocalConfigCachePath().has_value());
    }
    else {
        REQUIRE_FALSE(settings.GetLocalConfigCachePath().has_value());
    }

    {
        auto client {ClientEngineTests::MakeClientEngine(settings)};
        auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
        vector<string> options {"Client.Language", "en18"};
        Client_Game_SetUserConfig(client, options);
    }

    CacheStorage cache {fs::make_writable_path(root, "CacheA")};
    CHECK(cache.GetString(LOCAL_CONFIG_NAME) == "Client.Language = en18\n");
}

TEST_CASE("ClientUserConfigReportsFailedWrites", "[client][settings]")
{
    int32_t mode {GENERATE(0, 1, 2, 3)};
    bool map_options {mode % 2 != 0};
    string root {MakeTempClientResourceDir("user_config_write_failure")};
    auto cleanup {scope_exit([&root]() noexcept { (void)fs::remove_dir_tree(root); })};
    string cache_path {fs::make_writable_path(root, "CacheA")};
    REQUIRE(fs::create_directories(strex(cache_path).combine_path(LOCAL_CONFIG_NAME).str()));

    auto settings {MakeClientTestSettings()};
    settings.ApplyWritableRoot(root);
    settings.SetSettingValue(SettingNames::Common_CachePath, "CacheA");

    if (mode < 2) {
        settings.SetLocalConfigCachePath(cache_path);
    }
    auto client {ClientEngineTests::MakeClientEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    if (map_options) {
        map<string, string> options {{"Client.Language", "en18"}};
        CHECK_THROWS_AS(Client_Game_SetUserConfig(client, options), SettingsException);
    }
    else {
        vector<string> options {"Client.Language", "en18"};
        CHECK_THROWS_AS(Client_Game_SetUserConfig(client, options), SettingsException);
    }

    CHECK(fs::is_dir(strex(cache_path).combine_path(LOCAL_CONFIG_NAME).str()));
}

TEST_CASE("ClientUserConfigRefusesRetiredNames", "[client][settings]")
{
    FO_TEMPORARY_COMPAT(RetiredSettingNames, "2027-12-31");

    constexpr auto refusal {"View.ScreenWidth is retired: write Window.Width"};
    bool map_options {GENERATE(false, true)};
    string root {MakeTempClientResourceDir("user_config_retired_name")};
    auto cleanup {scope_exit([&root]() noexcept { (void)fs::remove_dir_tree(root); })};
    auto settings {MakeClientTestSettings()};
    settings.ApplyWritableRoot(root);
    settings.SetSettingValue(SettingNames::Common_CachePath, "CacheA");

    CacheStorage cache {fs::make_writable_path(root, "CacheA")};
    cache.SetString(LOCAL_CONFIG_NAME, "Client.Language = engl\n");

    auto client {ClientEngineTests::MakeClientEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    if (map_options) {
        map<string, string> options {{"Client.Language", "russ"}, {"View.ScreenWidth", "1024"}};
        CHECK_THROWS_WITH(Client_Game_SetUserConfig(client, options), Catch::Matchers::ContainsSubstring(refusal));
    }
    else {
        vector<string> options {"Client.Language", "russ", "View.ScreenWidth", "1024"};
        CHECK_THROWS_WITH(Client_Game_SetUserConfig(client, options), Catch::Matchers::ContainsSubstring(refusal));
    }

    CHECK(cache.GetString(LOCAL_CONFIG_NAME) == "Client.Language = engl\n");
}

TEST_CASE("ClientQueued2DActionCanBeCanceledDuringFrameResolution")
{
    auto settings {MakeClientTestSettings()};
    auto client {ClientEngineTests::MakeClientEngine(settings, MakeClientTestResources({{"Action.fofrm", BakerTests::MakeMultiFrameBakedSprite(2, 2, 2, 120)}}))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto sprite {client->ResMngr.LoadSprite("Action.fofrm", AtlasType::MapSprites)};
    REQUIRE(sprite);
    nptr<CritterHexView> target {};
    int32_t canceled_resolutions {0};
    int32_t canceled_process_events {0};
    auto canceled_action {static_cast<CritterActionAnim>(509)};

    Entity::EventCallbackData resolver {};
    resolver.Callback = [&](FuncCallData& call) {
        auto action {*cast_from_void<CritterActionAnim*>(call.ArgsData[2])};

        if (target && action == canceled_action) {
            canceled_resolutions++;
            target->StopAnim();
        }

        *cast_from_void<uint32_t*>(call.ArgsData[3]) = client->AnimAdd(sprite);
        return Entity::EventResult::ContinueChain;
    };
    Entity::EventCallbackData processing {};
    processing.Callback = [&](FuncCallData& call) {
        auto action {*cast_from_void<CritterActionAnim*>(call.ArgsData[2])};

        if (!*cast_from_void<bool*>(call.ArgsData[4]) && action == canceled_action) {
            canceled_process_events++;
        }

        return Entity::EventResult::ContinueChain;
    };
    auto proto {safe_alloc::make_refcounted<ProtoMap>(client->Hashes.to_hashed_string("TwoDAnimationMap"), client->GetPropertyRegistrar("Map"))};
    proto->SetSize(msize {20, 20});
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, proto, isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();

    client->OnCritterAnimationSprite.Subscribe(std::move(resolver));
    client->OnCritterAnimationProcess.Subscribe(std::move(processing));
    auto unsubscribe {scope_exit([&client]() noexcept {
        client->OnCritterAnimationSprite.UnsubscribeAll();
        client->OnCritterAnimationProcess.UnsubscribeAll();
    })};

    target = map->AddMapperCritter(client->Hashes.to_hashed_string("UnitTestClientCritter"), mpos {6, 6}, mdir {0}, nullptr);

    target->AppendAnim(static_cast<CritterStateAnim>(401), canceled_action);

    CHECK(canceled_resolutions == 1);
    CHECK(canceled_process_events == 0);
    CHECK_FALSE(target->IsAnimPlaying());
    CHECK_NOTHROW(target->AppendAnim(static_cast<CritterStateAnim>(401), static_cast<CritterActionAnim>(510)));
    CHECK(target->IsAnimPlaying());
}

FO_END_NAMESPACE
