//      __________        ___               ______            _
//     / ____/ __ \____  / (_)___  ___     / ____/___  ____ _(_)___  ___
//    / /_  / / / / __ \/ / / __ \/ _ \   / __/ / __ \/ __ `/ / __ \/ _ `
//   / __/ / /_/ / / / / / / / / /  __/  / /___/ / / / /_/ / / / / /  __/
//  /_/    \____/_/ /_/_/_/_/ /_/\___/  /_____/_/ /_/\__, /_/_/ /_/\___/
//                                                  /____/
// FOnline Engine
// https://fonline.ru
// https://github.com/cvet/fonline
//
// MIT License
//
// Copyright (c) 2006 - 2026, Anton Tsvetinskiy aka cvet <aka.cvet@gmail.com>
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
//

#include "Common.h"

#include "Test_ClientEngineHelpers.h"

FO_BEGIN_NAMESPACE

using namespace ClientEngineTests;

static void CheckSpriteVertex(const Vertex2D& actual, const Vertex2D& expected)
{
    CHECK(actual.PosX == Catch::Approx(expected.PosX));
    CHECK(actual.PosY == Catch::Approx(expected.PosY));
    CHECK(actual.PosZ == Catch::Approx(expected.PosZ));
    CHECK(actual.Color == expected.Color);
    CHECK(actual.TexU == Catch::Approx(expected.TexU));
    CHECK(actual.TexV == Catch::Approx(expected.TexV));
    CHECK(actual.EggFlags[0] == expected.EggFlags[0]);
    CHECK(actual.EggFlags[1] == expected.EggFlags[1]);
}

// Unhinted outlines keep every fixture metric on the exact pixel its font units give
static void BindDrawingTestFont(FontManager& fonts)
{
    FontOptions options {};
    options.Hinting = FontHinting::Unhinted;
    fonts.BindTrueTypeFont(FontType::Default, {"UnitTestFont.ttf"}, 20, options, {}, AtlasType::OneImage);
}

TEST_CASE("DrawnGlyphsKeepColorPositionsAndOrder")
{
    CheckMinimalClientDiagnostics([&] {
        auto settings = MakeClientTestSettings();
        auto client = MakeClientEngine(settings, MakeClientTestResources(MakeUnitTestFontResources()));
        auto shutdown = scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); });
        BindDrawingTestFont(client->FontMngr);
        RecordingQuadEffect effect;
        client->FontMngr.SetFontEffect(FontType::Default, &effect);
        auto clear_effect = scope_exit([&client]() noexcept { client->FontMngr.SetFontEffect(FontType::Default, nullptr); });
        ucolor color {26, 52, 78, 130};
        string text(512, 'A');
        client->FontMngr.DrawText({10, 20, 7000, 30}, text, color, {});
        client->SprMngr.Flush();
        REQUIRE(effect.Draws.size() == 1);
        REQUIRE(effect.Draws[0].Vertices.size() == 2048);
        REQUIRE(effect.Draws[0].Indices.size() == 3072);
        REQUIRE(effect.Draws[0].CustomTexture);

        // Every A shares one sheet cell: its 10x14 px bitmap plus a pixel on every side
        const auto& v = effect.Draws[0].Vertices;
        float32_t u0 = v[1].TexU;
        float32_t v0 = v[1].TexV;
        float32_t u1 = v[3].TexU;
        float32_t v1 = v[3].TexV;
        CHECK((u1 - u0) * numeric_cast<float32_t>(effect.Draws[0].CustomTexture->Size.width) == Catch::Approx(12));
        CHECK((v1 - v0) * numeric_cast<float32_t>(effect.Draws[0].CustomTexture->Size.height) == Catch::Approx(16));

        // At 20 px an A advances 12 px, its cell starts on the pen and its top sits 2 px below the 16 px ascender
        for (size_t i = 0; i < 512; i++) {
            float32_t x = 10 + numeric_cast<float32_t>(i * 12);
            CHECK(v[i * 4].PosX == x);
            CHECK(v[i * 4].PosY == 37);
            CHECK(v[i * 4 + 1].PosY == 21);
            CHECK(v[i * 4 + 2].PosX == x + 12);
            CHECK(v[i * 4 + 3].PosY == 37);

            for (size_t corner = 0; corner < 4; corner++) {
                CHECK(v[i * 4 + corner].Color == color);
                CHECK(v[i * 4 + corner].PosZ == 0);
                CHECK(v[i * 4 + corner].EggFlags[0] == 0);
                CHECK(v[i * 4 + corner].EggFlags[1] == 0);
            }

            const Vertex2D expected[] {
                {x, 37, 0, color, u0, v1, {}},
                {x, 21, 0, color, u0, v0, {}},
                {x + 12, 21, 0, color, u1, v0, {}},
                {x + 12, 37, 0, color, u1, v1, {}},
            };
            const size_t local_indices[] {0, 1, 3, 1, 2, 3};

            for (size_t corner = 0; corner < 4; corner++) {
                CheckSpriteVertex(v[i * 4 + corner], expected[corner]);
            }

            for (size_t index = 0; index < 6; index++) {
                CHECK(effect.Draws[0].Indices[i * 6 + index] == i * 4 + local_indices[index]);
            }
        }
    });
}

TEST_CASE("DrawnMeshAndRegionSurviveSpriteRelease")
{
    CheckMinimalClientDiagnostics([&] {
        auto settings = MakeClientTestSettings();
        auto client = MakeClientEngine(settings);
        auto shutdown = scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); });
        auto [atlas, allocation, atlas_pos] = client->SprMngr.GetAtlasMngr()->FindAtlasPlace(AtlasType::OneImage, {6, 6});
        ignore_unused(atlas_pos);
        SpriteMeshData mesh {{10, 20}, {2, 4}, {{0, 0}, {3, 6}, {6, 0}}, {2, 0, 1}};
        auto sprite = safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {6, 6}, ipos32 {}, atlas, std::move(allocation), frect32 {0.25f, 0.5f, 0.5f, 0.25f}, vector<bool> {}, optional<SpriteMeshData> {std::move(mesh)});
        RecordingQuadEffect effect;
        sprite->SetDrawEffect(&effect);
        client->SprMngr.DrawSpriteSizeExt(sprite, {100, 200}, {20, 40}, false, false, true, ucolor {20, 40, 60, 80});
        REQUIRE(client->SprMngr.DrawSpriteRegion(sprite, {0.1f, 0.1f}, {0.5f, 0.4f}, {10, 20}, {40, 60}, ucolor {10, 20, 30, 40}));
        sprite->SetDrawEffect(nullptr);
        sprite.reset();
        client->SprMngr.Flush();
        REQUIRE(effect.Draws.size() == 1);
        REQUIRE(effect.Draws[0].Vertices.size() == 7);
        REQUIRE(effect.Draws[0].Indices.size() == 9);
        const auto& vertices = effect.Draws[0].Vertices;
        CheckSpriteVertex(vertices[0], {104, 208, 0, ucolor {20, 40, 60, 80}, 0.25f, 0.5f, {}});
        CheckSpriteVertex(vertices[1], {110, 220, 0, ucolor {20, 40, 60, 80}, 0.5f, 0.75f, {}});
        CheckSpriteVertex(vertices[2], {116, 208, 0, ucolor {20, 40, 60, 80}, 0.75f, 0.5f, {}});
        CheckSpriteVertex(vertices[3], {20, 80, 0, ucolor {10, 20, 30, 40}, 0.25f, 2.0f / 3.0f, {}});
        CheckSpriteVertex(vertices[4], {20, 40, 0, ucolor {10, 20, 30, 40}, 0.25f, 0.5f, {}});
        CheckSpriteVertex(vertices[5], {50, 40, 0, ucolor {10, 20, 30, 40}, 0.5f, 0.5f, {}});
        CheckSpriteVertex(vertices[6], {50, 80, 0, ucolor {10, 20, 30, 40}, 0.5f, 2.0f / 3.0f, {}});
        CHECK(effect.Draws[0].Indices == vector<vindex_t> {2, 0, 1, 3, 4, 6, 4, 5, 6});
    });
}

TEST_CASE("DrawnSheetKeepsTheFrameSelectedAtTheCall")
{
    CheckMinimalClientDiagnostics([&] {
        auto settings = MakeClientTestSettings();
        auto client = MakeClientEngine(settings, MakeClientTestResources({{"Sheet.png", BakerTests::MakeMultiFrameBakedSprite(4, 2, 2, 40)}}));
        auto shutdown = scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); });
        auto sprite = client->ResMngr.LoadSprite("Sheet.png", AtlasType::IfaceSprites);
        auto sheet = sprite.dyn_cast<SpriteSheet>();
        REQUIRE(sheet);
        sheet->SetPhase(0);
        auto first = sheet->GetCurrentSprite().dyn_cast<const AtlasSprite>();
        REQUIRE(first);
        frect32 first_uv = first->GetAtlasRect();
        RecordingQuadEffect effect;
        sheet->SetDrawEffect(&effect);
        client->SprMngr.DrawSprite(sheet, {10, 20}, ucolor {1, 2, 3, 4});
        sheet->SetPhase(1);
        auto second = sheet->GetCurrentSprite().dyn_cast<const AtlasSprite>();
        REQUIRE(second);
        frect32 second_uv = second->GetAtlasRect();
        REQUIRE(first_uv != second_uv);
        client->SprMngr.DrawSprite(sheet, {30, 40}, ucolor {5, 6, 7, 8});
        sheet->SetDrawEffect(nullptr);
        sheet.reset();
        sprite.reset();
        client->SprMngr.Flush();
        REQUIRE(effect.Draws.size() == 1);
        REQUIRE(effect.Draws[0].Vertices.size() == 8);
        const auto& vertices = effect.Draws[0].Vertices;
        CheckSpriteVertex(vertices[1], {10, 20, 0, ucolor {1, 2, 3, 4}, first_uv.x, first_uv.y, {}});
        CheckSpriteVertex(vertices[5], {30, 40, 0, ucolor {5, 6, 7, 8}, second_uv.x, second_uv.y, {}});
    });
}

class EggDataSprite final : public Sprite
{
public:
    EggDataSprite(ptr<SpriteManager> manager, ptr<const Sprite> delegate) :
        Sprite(manager, delegate->GetSize(), {}),
        _delegate {delegate}
    {
    }

    [[nodiscard]] auto GetBatchTexture() const -> nptr<const RenderTexture> override { return _delegate->GetBatchTexture(); }

    auto FillData(ptr<RenderDrawBuffer> buffer, const frect32& pos, const tuple<ucolor, ucolor>& colors) const -> size_t override
    {
        size_t start_vertex = buffer->VertCount;
        size_t index_count = _delegate->FillData(buffer, pos, colors);
        REQUIRE(buffer->VertCount == start_vertex + 4);

        const fpos32 flags[] {{0.25f, 0.5f}, {0.75f, 1.25f}, {1.5f, 1.75f}, {2.25f, 2.5f}};

        for (size_t corner = 0; corner < 4; corner++) {
            auto& vertex = buffer->Vertices[start_vertex + corner];
            vertex.EggFlags[0] = flags[corner].x;
            vertex.EggFlags[1] = flags[corner].y;
        }

        return index_count;
    }

private:
    ptr<const Sprite> _delegate;
};

TEST_CASE("MapDrawKeepsSpriteEggDataUnlessAnEggApplies")
{
    uint8_t egg_case = GENERATE(uint8_t {0}, uint8_t {1}, uint8_t {2}, uint8_t {3}, uint8_t {4});
    INFO("egg_case=" << numeric_cast<uint32_t>(egg_case));

    CheckMinimalClientDiagnostics([&] {
        auto settings = MakeClientTestSettings();
        auto client = MakeClientEngine(settings);
        auto shutdown = scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); });

        auto [atlas, allocation, atlas_pos] = client->SprMngr.GetAtlasMngr()->FindAtlasPlace(AtlasType::OneImage, {4, 8});
        ignore_unused(atlas_pos);
        auto sprite = safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {4, 8}, ipos32 {}, atlas, std::move(allocation), frect32 {}, vector<bool> {});
        auto external = safe_alloc::make_shared<EggDataSprite>(&client->SprMngr, sprite);

        RecordingQuadEffect effect;
        MapSpriteList sprites;
        ipos32 screen_offset {40, 60};
        EggAppearenceType appearance = egg_case == 1 ? EggAppearenceType::None : EggAppearenceType::Always;

        for (size_t index = 0; index < 128; index++) {
            auto map_sprite = sprites.AddSprite(DrawOrderType::Item, {0, 0}, {}, &screen_offset, sprite, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0);
            map_sprite->SetEggAppearence(appearance);
        }

        auto external_map_sprite = sprites.AddSprite(DrawOrderType::Item, {0, 0}, {}, &screen_offset, external, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0);
        external_map_sprite->SetEggAppearence(appearance);
        client->SprMngr.SetEgg(TransparentEggSlot::Primary, {0, 0}, {40, 60}, {20, 30}, egg_case == 3 ? TransparentEggTarget::Structure : TransparentEggTarget::AnyOccluder);
        client->SprMngr.SetEgg(TransparentEggSlot::Secondary, {0, 0}, {40, 60}, {20, 30}, egg_case == 2 ? TransparentEggTarget::Structure : TransparentEggTarget::AnyOccluder);

        client->SprMngr.DrawSprites(sprites, {0, 0, 100, 100}, 0, egg_case != 0, DrawOrderType::Item, DrawOrderType::Item, ucolor {26, 52, 78, 130}, &effect);
        REQUIRE(effect.Draws.size() == 1);
        REQUIRE(effect.Draws[0].Vertices.size() == 129 * 4);
        REQUIRE(effect.Draws[0].Indices.size() == 129 * 6);

        float32_t primary = egg_case == 2 || egg_case == 4 ? 1.0f : 0.0f;
        float32_t secondary = egg_case == 3 || egg_case == 4 ? 1.0f : 0.0f;
        const fpos32 original_flags[] {{0.25f, 0.5f}, {0.75f, 1.25f}, {1.5f, 1.75f}, {2.25f, 2.5f}};

        for (size_t corner = 0; corner < 4; corner++) {
            CHECK(effect.Draws[0].Vertices[corner].EggFlags[0] == primary);
            CHECK(effect.Draws[0].Vertices[corner].EggFlags[1] == secondary);

            const auto& vertex = effect.Draws[0].Vertices[128 * 4 + corner];
            CHECK(vertex.EggFlags[0] == (egg_case < 2 ? original_flags[corner].x : primary));
            CHECK(vertex.EggFlags[1] == (egg_case < 2 ? original_flags[corner].y : secondary));
        }
    });
}

TEST_CASE("MapDrawAppliesAlphaRotationDepthAndTwoEggs")
{
    CheckMinimalClientDiagnostics([&] {
        auto settings = MakeClientTestSettings();
        BakerTests::OverrideSetting(settings.Geometry.MapCameraAngle, 60.0f);
        auto client = MakeClientEngine(settings);
        auto shutdown = scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); });
        auto [atlas, allocation, atlas_pos] = client->SprMngr.GetAtlasMngr()->FindAtlasPlace(AtlasType::OneImage, {4, 8});
        ignore_unused(atlas_pos);
        auto sprite = safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {4, 8}, ipos32 {}, atlas, std::move(allocation), frect32 {0.25f, 0.5f, 0.5f, 0.25f}, vector<bool> {});
        RecordingQuadEffect effect;
        sprite->SetDrawEffect(&effect);
        auto clear_effect = scope_exit([&sprite]() noexcept { sprite->SetDrawEffect(nullptr); });
        MapSpriteList sprites;
        ipos32 screen_offset {40, 60};
        uint8_t alpha = 130;

        for (size_t i = 0; i < 128; i++) {
            auto map_sprite = sprites.AddSprite(DrawOrderType::Item, {0, 0}, {}, &screen_offset, sprite, nullptr, nullptr, nullptr, &alpha, nullptr, nullptr, 0);
            map_sprite->SetAngle(90);
            map_sprite->SetMapProjected(true);
            map_sprite->SetEggAppearence(EggAppearenceType::Always);
            map_sprite->SetEggStructure(true);
        }

        client->SprMngr.SetEgg(TransparentEggSlot::Primary, {0, 0}, {40, 60}, {20, 30}, TransparentEggTarget::AnyOccluder);
        client->SprMngr.SetEgg(TransparentEggSlot::Secondary, {0, 0}, {40, 60}, {20, 30}, TransparentEggTarget::Structure);
        client->SprMngr.DrawSprites(sprites, {0, 0, 100, 100}, 0, true, DrawOrderType::Item, DrawOrderType::Item, ucolor {26, 52, 78, 255}, &effect);
        REQUIRE(effect.Draws.size() == 1);
        REQUIRE(effect.Draws[0].Vertices.size() == 512);
        REQUIRE(effect.Draws[0].Indices.size() == 768);
        float32_t depth_slope = std::tan(GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT);
        const Vertex2D expected[] {
            {36, 55, 5 * depth_slope, ucolor {26, 52, 78, 130}, 0.25f, 0.75f, {1, 1}},
            {44, 55, 5 * depth_slope, ucolor {26, 52, 78, 130}, 0.25f, 0.5f, {1, 1}},
            {44, 57, 3 * depth_slope, ucolor {26, 52, 78, 130}, 0.75f, 0.5f, {1, 1}},
            {36, 57, 3 * depth_slope, ucolor {26, 52, 78, 130}, 0.75f, 0.75f, {1, 1}},
        };

        for (size_t i = 0; i < 128; i++) {
            for (size_t corner = 0; corner < 4; corner++) {
                CheckSpriteVertex(effect.Draws[0].Vertices[i * 4 + corner], expected[corner]);
            }
        }
    });
}

// Keeps the scene positions it was drawn at, so the order of the deferred pass can be compared
class DirectDrawRecordingSprite final : public Sprite
{
public:
    DirectDrawRecordingSprite(ptr<SpriteManager> spr_mngr, ptr<vector<pair<fpos32, float32_t>>> draws) :
        Sprite(spr_mngr, isize32 {4, 4}, ipos32 {}),
        _draws {draws}
    {
    }

    [[nodiscard]] auto IsDirectDraw() const -> bool override { return true; }

    auto FillData(ptr<RenderDrawBuffer> dbuf, const frect32& pos, const tuple<ucolor, ucolor>& colors) const -> size_t override
    {
        ignore_unused(dbuf, pos, colors);
        return 0;
    }

    void DrawInScene(fpos32 scene_pos, float32_t depth) const override { _draws->emplace_back(scene_pos, depth); }

private:
    mutable ptr<vector<pair<fpos32, float32_t>>> _draws;
};

// The drawn triangles without the batch boundaries, which may differ between the two modes
static auto FlattenRecordedDraws(const RecordingQuadEffect& effect) -> vector<Vertex2D>
{
    vector<Vertex2D> vertices;

    for (const auto& draw : effect.Draws) {
        REQUIRE(draw.IndicesToDraw.has_value());

        for (size_t index = draw.StartIndex; index < draw.StartIndex + *draw.IndicesToDraw; index++) {
            vertices.emplace_back(draw.Vertices[draw.Indices[index]]);
        }
    }

    return vertices;
}

TEST_CASE("MapDrawInSpansMatchesTheSinglePass")
{
    // Large meshes fill a span buffer before its run of sprites ends, and the owner has to draw the rest itself
    size_t mesh_vertices = GENERATE(size_t {3}, size_t {300});
    INFO("mesh_vertices=" << mesh_vertices);

    struct DrawResult
    {
        vector<Vertex2D> FirstEffect {};
        vector<Vertex2D> SecondEffect {};
        vector<pair<fpos32, float32_t>> DirectDraws {};
        uint64_t ParallelItems {};
        bool Parallel {};
    };

    auto draw = [mesh_vertices](bool multithreading) -> DrawResult {
        auto settings = MakeClientTestSettings();
        BakerTests::OverrideSetting(settings.Client.Multithreading, multithreading);
        auto client = MakeClientEngine(settings);
        auto shutdown = scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); });
        DrawResult result {};
        RecordingQuadEffect first_effect;
        RecordingQuadEffect second_effect;

        auto [quad_atlas, quad_allocation, quad_pos] = client->SprMngr.GetAtlasMngr()->FindAtlasPlace(AtlasType::OneImage, {4, 8});
        auto [mesh_atlas, mesh_allocation, mesh_pos] = client->SprMngr.GetAtlasMngr()->FindAtlasPlace(AtlasType::OneImage, {6, 6});
        ignore_unused(quad_pos, mesh_pos);
        SpriteMeshData mesh {{6, 6}, {}, {}, {}};

        // The first three vertices form a real triangle, so even the small mesh has a size on both axes
        for (size_t i = 0; i < mesh_vertices; i++) {
            mesh.Vertices.emplace_back(numeric_cast<int32_t>(i % 7), numeric_cast<int32_t>((i * 3 + i / 7) % 7));
            mesh.Indices.emplace_back(numeric_cast<uint16_t>(i));
        }

        auto quad = safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {4, 8}, ipos32 {}, quad_atlas, std::move(quad_allocation), frect32 {0.25f, 0.5f, 0.5f, 0.25f}, vector<bool> {});
        auto meshed = safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {6, 6}, ipos32 {}, mesh_atlas, std::move(mesh_allocation), frect32 {0.125f, 0.25f, 0.5f, 0.5f}, vector<bool> {}, optional<SpriteMeshData> {std::move(mesh)});
        auto direct = safe_alloc::make_shared<DirectDrawRecordingSprite>(&client->SprMngr, &result.DirectDraws);
        meshed->SetDrawEffect(&second_effect);
        auto clear_effect = scope_exit([&meshed]() noexcept { meshed->SetDrawEffect(nullptr); });

        constexpr size_t SPRITE_COUNT = 1500;
        MapSpriteList sprites;
        ipos32 screen_offset {40, 60};
        vector<uint8_t> alphas(SPRITE_COUNT);

        for (size_t i = 0; i < SPRITE_COUNT; i++) {
            alphas[i] = numeric_cast<uint8_t>(i % 256);
            nptr<const Sprite> sprite = i % 11 == 0 ? nptr<const Sprite> {direct.get()} : i % 3 == 0 ? nptr<const Sprite> {meshed.get()} : nptr<const Sprite> {quad.get()};
            mpos hex {numeric_cast<mcoord_t>(i % 40), numeric_cast<mcoord_t>(i / 40)};
            ipos32 hex_offset {numeric_cast<int32_t>(i % 90), numeric_cast<int32_t>(i % 70)};
            auto map_sprite = sprites.AddSprite(i % 5 == 0 ? DrawOrderType::GroundItem : DrawOrderType::Item, hex, hex_offset, &screen_offset, sprite, nullptr, nullptr, nullptr, &alphas[i], nullptr, nullptr, 0);
            map_sprite->SetHidden(i % 17 == 0);
            map_sprite->SetElevation(numeric_cast<int16_t>(i % 9));
            map_sprite->SetAngle(numeric_cast<int16_t>(i % 4 * 30));
            map_sprite->SetEggAppearence(i % 2 == 0 ? EggAppearenceType::Always : EggAppearenceType::None);
        }

        client->SprMngr.SetEgg(TransparentEggSlot::Primary, {0, 0}, {40, 60}, {20, 30}, TransparentEggTarget::AnyOccluder);

        // The second draw reuses the span buffers of the first one
        for (int32_t pass = 0; pass < 2; pass++) {
            client->SprMngr.DrawSprites(sprites, {0, 0, 110, 120}, 7, true, DrawOrderType::GroundItem, DrawOrderType::Item, ucolor {26, 52, 78, 255}, &first_effect);
        }

        result.FirstEffect = FlattenRecordedDraws(first_effect);
        result.SecondEffect = FlattenRecordedDraws(second_effect);
        result.ParallelItems = client->WorkSched.GetDiagnostics().ParallelItems;
        result.Parallel = client->WorkSched.IsParallel();
        return result;
    };

    DrawResult serial = draw(false);
    CHECK(serial.ParallelItems == 0);
    REQUIRE(serial.FirstEffect.size() > 1000);
    REQUIRE(serial.SecondEffect.size() > 1000);
    REQUIRE(serial.DirectDraws.size() > 100);

    DrawResult parallel = draw(true);

    if (!parallel.Parallel) {
        SKIP("This host leaves no core for a client worker, so the client stays serial with multithreading on");
    }

    // Fifteen hundred sprites make twelve spans of up to 128, twice
    CHECK(parallel.ParallelItems == 24);

    auto same_vertices = [](const vector<Vertex2D>& left, const vector<Vertex2D>& right) -> bool { return left.size() == right.size() && std::memcmp(left.data(), right.data(), left.size() * sizeof(Vertex2D)) == 0; };
    CHECK(same_vertices(parallel.FirstEffect, serial.FirstEffect));
    CHECK(same_vertices(parallel.SecondEffect, serial.SecondEffect));
    CHECK(parallel.DirectDraws == serial.DirectDraws);
}

TEST_CASE("SpriteDrawsSplitAtEffectScissorAndRenderTargetBoundaries")
{
    CheckMinimalClientDiagnostics([&] {
        auto settings = MakeClientTestSettings();
        auto client = MakeClientEngine(settings);
        auto shutdown = scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); });
        auto [atlas, allocation, atlas_pos] = client->SprMngr.GetAtlasMngr()->FindAtlasPlace(AtlasType::OneImage, {5, 7});
        ignore_unused(atlas_pos);
        auto sprite = safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {5, 7}, ipos32 {}, atlas, std::move(allocation), frect32 {}, vector<bool> {});
        RecordingQuadEffect first;
        RecordingQuadEffect second;
        auto clear_effect = scope_exit([&sprite]() noexcept { sprite->SetDrawEffect(nullptr); });
        sprite->SetDrawEffect(&first);
        client->SprMngr.DrawSprite(sprite, {10, 0}, ucolor {1, 2, 3, 4});
        sprite->SetDrawEffect(&second);
        client->SprMngr.DrawSprite(sprite, {20, 0}, ucolor {1, 2, 3, 4});
        client->SprMngr.PushScissor({0, 0, 100, 100});
        REQUIRE(first.Draws.size() == 1);
        REQUIRE(second.Draws.size() == 1);
        CHECK(first.Draws[0].StartIndex == 0);
        CHECK(second.Draws[0].StartIndex == 6);
        CHECK(first.Draws[0].IndicesToDraw == optional<size_t> {6});
        CHECK(second.Draws[0].IndicesToDraw == optional<size_t> {6});
        CHECK(second.Draws[0].Vertices[4].PosX == 20);
        client->SprMngr.DrawSprite(sprite, {30, 0}, ucolor {1, 2, 3, 4});
        client->SprMngr.PopScissor();
        REQUIRE(second.Draws.size() == 2);
        CHECK(second.Draws[1].Vertices[0].PosX == 30);
        auto& targets = client->SprMngr.GetRtMngr();
        auto first_target = targets.CreateRenderTarget(false, {80, 80}, false);
        auto second_target = targets.CreateRenderTarget(false, {90, 90}, false);
        targets.PushRenderTarget(first_target);
        client->SprMngr.DrawSprite(sprite, {40, 0}, ucolor {1, 2, 3, 4});
        targets.PushRenderTarget(second_target);
        REQUIRE(second.Draws.size() == 3);
        CHECK(second.Draws[2].Vertices[0].PosX == 40);
        client->SprMngr.DrawSprite(sprite, {50, 0}, ucolor {1, 2, 3, 4});
        targets.PopRenderTarget();
        REQUIRE(second.Draws.size() == 4);
        CHECK(second.Draws[3].Vertices[0].PosX == 50);
        targets.PopRenderTarget();
        targets.DeleteRenderTarget(second_target);
        targets.DeleteRenderTarget(first_target);
    });
}

class RecordingPrimitiveEffect final : public RenderEffect
{
public:
    RecordingPrimitiveEffect() :
        RenderEffect(EffectUsage::Primitive, "Effects/Test_Recording.fofx", MakeRecordingQuadEffectLoader())
    {
    }

    void DrawBuffer(ptr<RenderDrawBuffer> buffer, size_t start_index, optional<size_t> indices_to_draw, nptr<const RenderTexture> custom_texture) override
    {
        ignore_unused(start_index, indices_to_draw, custom_texture);
        Vertices.assign(buffer->Vertices.begin(), buffer->Vertices.begin() + numeric_cast<ptrdiff_t>(buffer->VertCount));
    }

    vector<Vertex2D> Vertices {};
};

TEST_CASE("WireframeFollowsTheDrawnSprite")
{
    CheckMinimalClientDiagnostics([&] {
        auto settings = MakeClientTestSettings();
        BakerTests::OverrideSetting(settings.Render.DrawWireframe, true);
        auto client = MakeClientEngine(settings);
        auto shutdown = scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); });
        auto [atlas, allocation, atlas_pos] = client->SprMngr.GetAtlasMngr()->FindAtlasPlace(AtlasType::OneImage, {5, 7});
        ignore_unused(atlas_pos);
        auto sprite = safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {5, 7}, ipos32 {}, atlas, std::move(allocation), frect32 {0.25f, 0.5f, 0.5f, 0.25f}, vector<bool> {});
        RecordingQuadEffect effect;
        RecordingPrimitiveEffect primitive;
        auto original_primitive = client->EffectMngr.Effects.Primitive;
        client->EffectMngr.Effects.Primitive = &primitive;
        auto restore_primitive = scope_exit([&client, original_primitive]() noexcept { client->EffectMngr.Effects.Primitive = original_primitive; });
        sprite->SetDrawEffect(&effect);
        auto clear_effect = scope_exit([&sprite]() noexcept { sprite->SetDrawEffect(nullptr); });
        client->SprMngr.DrawSprite(sprite, {10, 20}, ucolor {1, 2, 3, 4});
        client->SprMngr.Flush();
        REQUIRE(primitive.Vertices.size() == 12);
        CheckSpriteVertex(primitive.Vertices[0], {10, 27, 0, ucolor {255, 0, 255, 255}, 0, 0, {}});
        CheckSpriteVertex(primitive.Vertices[1], {10, 20, 0, ucolor {255, 0, 255, 255}, 0, 0, {}});
        CheckSpriteVertex(primitive.Vertices[3], {15, 27, 0, ucolor {255, 0, 255, 255}, 0, 0, {}});
        REQUIRE(effect.Draws.size() == 1);
        REQUIRE(effect.Draws[0].Vertices.size() == 4);
        CheckSpriteVertex(effect.Draws[0].Vertices[0], {10, 27, 0, ucolor {1, 2, 3, 4}, 0.25f, 0.75f, {}});
    });
}

TEST_CASE("DrawnMeshRoundsColorComponents")
{
    CheckMinimalClientDiagnostics([&] {
        auto settings = MakeClientTestSettings();
        auto client = MakeClientEngine(settings);
        auto shutdown = scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); });
        auto [atlas, allocation, atlas_pos] = client->SprMngr.GetAtlasMngr()->FindAtlasPlace(AtlasType::OneImage, {3, 3});
        ignore_unused(atlas_pos);
        SpriteMeshData mesh {{3, 3}, {}, {{1, 1}, {2, 2}, {3, 0}}, {0, 1, 2}};
        auto sprite = safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {3, 3}, ipos32 {}, atlas, std::move(allocation), frect32 {}, vector<bool> {}, optional<SpriteMeshData> {std::move(mesh)});
        auto buffer = client->SprMngr.GetRender().CreateDrawBuffer(false);

        REQUIRE(sprite->FillData(buffer, {0, 0, 3, 3}, {ucolor {0, 10, 0, 10}, ucolor {10, 0, 5, 5}}) == 3);
        REQUIRE(buffer->VertCount == 3);
        CHECK(buffer->Vertices[0].Color == ucolor {3, 7, 2, 8});
        CHECK(buffer->Vertices[1].Color == ucolor {7, 3, 3, 7});
        CHECK(buffer->Vertices[2].Color == ucolor {10, 0, 5, 5});
    });
}

TEST_CASE("DrawnTextAndSpritesSurviveBufferGrowth")
{
    CheckMinimalClientDiagnostics([&] {
        auto settings = MakeClientTestSettings();
        auto client = MakeClientEngine(settings, MakeClientTestResources(MakeUnitTestFontResources()));
        auto shutdown = scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); });
        BindDrawingTestFont(client->FontMngr);
        RecordingQuadEffect glyph_effect;
        client->FontMngr.SetFontEffect(FontType::Default, &glyph_effect);
        auto clear_font_effect = scope_exit([&client]() noexcept { client->FontMngr.SetFontEffect(FontType::Default, nullptr); });
        auto [atlas, allocation, atlas_pos] = client->SprMngr.GetAtlasMngr()->FindAtlasPlace(AtlasType::OneImage, {5, 7});
        ignore_unused(atlas_pos);
        auto sprite = safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {5, 7}, ipos32 {}, atlas, std::move(allocation), frect32 {0.25f, 0.5f, 0.5f, 0.25f}, vector<bool> {});
        RecordingQuadEffect sprite_effect;
        sprite->SetDrawEffect(&sprite_effect);
        auto clear_sprite_effect = scope_exit([&sprite]() noexcept { sprite->SetDrawEffect(nullptr); });
        ucolor color {26, 52, 78, 130};
        client->SprMngr.DrawSprite(sprite, {10, 20}, color);
        client->FontMngr.DrawText({10, 20, 30000, 30}, string(2048, 'A'), color, {});
        client->SprMngr.Flush();
        REQUIRE(sprite_effect.Draws.size() == 1);
        REQUIRE(glyph_effect.Draws.size() == 1);
        CHECK(sprite_effect.Draws[0].StartIndex == 0);
        CHECK(sprite_effect.Draws[0].IndicesToDraw == optional<size_t> {6});
        CHECK(glyph_effect.Draws[0].StartIndex == 6);
        CHECK(glyph_effect.Draws[0].IndicesToDraw == optional<size_t> {2048 * 6});
        REQUIRE(glyph_effect.Draws[0].Vertices.size() == 2049 * 4);
        REQUIRE(glyph_effect.Draws[0].Indices.size() == 2049 * 6);
        CheckSpriteVertex(sprite_effect.Draws[0].Vertices[0], {10, 27, 0, color, 0.25f, 0.75f, {}});

        // The first and the last of the 2048 A cells, 12 px apart on the pen and sharing one sheet cell
        const auto& glyphs = glyph_effect.Draws[0].Vertices;
        CheckSpriteVertex(glyphs[4], {10, 37, 0, color, glyphs[5].TexU, glyphs[7].TexV, {}});
        CheckSpriteVertex(glyphs[8195], {10 + 2047 * 12 + 12, 37, 0, color, glyphs[7].TexU, glyphs[7].TexV, {}});
        CHECK(glyphs[7].TexU > glyphs[5].TexU);
        CHECK(glyphs[7].TexV > glyphs[5].TexV);
        CHECK(glyph_effect.Draws[0].Indices.back() == 8195);
    });
}

class ShiftedAtlasSprite final : public AtlasSprite
{
public:
    using AtlasSprite::AtlasSprite;

    auto FillData(ptr<RenderDrawBuffer> buffer, const frect32& pos, const tuple<ucolor, ucolor>& colors) const -> size_t override
    {
        ignore_unused(colors);
        Calls++;
        ObservedVertex = buffer->Vertices[0];
        frect32 adjusted = pos;
        adjusted.x += 100;
        return AtlasSprite::FillData(buffer, adjusted, {ucolor {21, 22, 23, 24}, ucolor {31, 32, 33, 34}});
    }

    mutable size_t Calls {};
    mutable Vertex2D ObservedVertex {};
};

TEST_CASE("AtlasSubclassKeepsItsFillDataOverride")
{
    CheckMinimalClientDiagnostics([&] {
        auto settings = MakeClientTestSettings();
        auto client = MakeClientEngine(settings);
        auto shutdown = scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); });
        auto [atlas, allocation, atlas_pos] = client->SprMngr.GetAtlasMngr()->FindAtlasPlace(AtlasType::OneImage, {5, 7});
        ignore_unused(atlas_pos);
        auto sprite = safe_alloc::make_shared<AtlasSprite>(&client->SprMngr, isize32 {5, 7}, ipos32 {}, atlas, std::move(allocation), frect32 {}, vector<bool> {});
        ShiftedAtlasSprite external {&client->SprMngr, {5, 7}, {}, atlas, nullptr, {0.25f, 0.5f, 0.5f, 0.25f}, {}};
        RecordingQuadEffect effect;
        sprite->SetDrawEffect(&effect);
        external.SetDrawEffect(&effect);
        auto clear_effect = scope_exit([&sprite]() noexcept { sprite->SetDrawEffect(nullptr); });
        client->SprMngr.DrawSprite(sprite, {10, 20}, ucolor {1, 2, 3, 4});
        client->SprMngr.DrawSprite(&external, {30, 40}, ucolor {5, 6, 7, 8});
        client->SprMngr.Flush();
        CHECK(external.Calls == 1);
        CheckSpriteVertex(external.ObservedVertex, {10, 27, 0, ucolor {1, 2, 3, 4}, 0, 0, {}});
        REQUIRE(effect.Draws.size() == 1);
        REQUIRE(effect.Draws[0].Vertices.size() == 8);
        CheckSpriteVertex(effect.Draws[0].Vertices[4], {130, 47, 0, ucolor {21, 22, 23, 24}, 0.25f, 0.75f, {}});
        CheckSpriteVertex(effect.Draws[0].Vertices[6], {135, 40, 0, ucolor {31, 32, 33, 34}, 0.75f, 0.5f, {}});
    });
}

#if FO_ENABLE_3D
TEST_CASE("ModelCropKeepsLightingThroughMapDraw")
{
    constexpr string_view model_path = "Models/DrawingLighting.fo3d";
    constexpr string_view mesh_path = "Models/DrawingLighting.fbx";
    auto mesh_blob = MakeRuntimeModelTriangleMesh();
    vector<pair<string, vector<uint8_t>>> resources;
    resources.emplace_back(string {"ModelAnimationInfo.foinfo"}, MakeUnitTestModelAnimationInfo(model_path));
    resources.emplace_back(string {mesh_path}, mesh_blob);
    resources.emplace_back(string {model_path}, MakeRuntimeModelDescription(model_path, mesh_path, mesh_blob));

    CheckMinimalClientDiagnostics(
        [&] {
            auto settings = MakeClientTestSettings();
            auto client = MakeClientEngine(settings, MakeClientTestResources(std::move(resources)));
            auto shutdown = scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); });
            auto sprite = client->ResMngr.LoadSprite(client->Hashes.to_hashed_string(model_path), AtlasType::MapSprites, true);
            auto model_sprite = sprite.dyn_cast<ModelSprite>();
            REQUIRE(model_sprite);
            model_sprite->DrawToAtlas();
            ucolor left {10, 20, 30, 130};
            ucolor right {110, 120, 130, 130};
            auto direct = client->SprMngr.GetRender().CreateDrawBuffer(false);
            REQUIRE(model_sprite->FillData(direct, {0, 0, 10, 20}, {left, right}) == 6);
            ucolor expected_left = direct->Vertices[0].Color;
            ucolor expected_right = direct->Vertices[2].Color;
            INFO("crop=" << model_sprite->GetSize().width << ", lighting=" << model_sprite->GetModel()->GetLightingSize().width);
            REQUIRE((expected_left != left || expected_right != right));
            RecordingQuadEffect effect;
            model_sprite->SetDrawEffect(&effect);
            auto clear_effect = scope_exit([&model_sprite]() noexcept { model_sprite->SetDrawEffect(nullptr); });
            MapSpriteList sprites;
            ipos32 screen_offset {200, 200};
            uint8_t alpha = 130;
            ucolor light {40, 40, 40, 0};
            ucolor light_right {200, 200, 200, 0};
            ucolor light_left {0, 0, 0, 0};

            for (size_t i = 0; i < 128; i++) {
                auto map_sprite = sprites.AddSprite(DrawOrderType::Item, {1, 1}, {}, &screen_offset, model_sprite, nullptr, nullptr, nullptr, &alpha, nullptr, nullptr, 0);
                map_sprite->SetLight(&light, &light_right, &light_left);
            }

            // Each side takes the half sum of the hex light and its own one, and the crop shows only a part of that slope
            ucolor lit_left {30, 40, 50, 130};
            ucolor lit_right {130, 140, 150, 130};
            auto lit = client->SprMngr.GetRender().CreateDrawBuffer(false);
            REQUIRE(model_sprite->FillData(lit, {0, 0, 10, 20}, {lit_left, lit_right}) == 6);
            expected_left = lit->Vertices[0].Color;
            expected_right = lit->Vertices[2].Color;
            REQUIRE(expected_left != expected_right);
            REQUIRE((expected_left != lit_left || expected_right != lit_right));

            client->SprMngr.DrawSprites(sprites, {0, 0, 1000, 1000}, 0, false, DrawOrderType::Item, DrawOrderType::Item, left, &effect);
            REQUIRE(effect.Draws.size() == 1);
            REQUIRE(effect.Draws[0].Vertices.size() == 512);

            for (size_t i = 0; i < 128; i++) {
                CHECK(effect.Draws[0].Vertices[i * 4].Color == expected_left);
                CHECK(effect.Draws[0].Vertices[i * 4 + 1].Color == expected_left);
                CHECK(effect.Draws[0].Vertices[i * 4 + 2].Color == expected_right);
                CHECK(effect.Draws[0].Vertices[i * 4 + 3].Color == expected_right);
            }
        },
        true);
}
#endif

FO_END_NAMESPACE
