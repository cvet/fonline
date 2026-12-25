// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "Application.h"
#include "DefaultSprites.h"
#include "EffectManager.h"
#include "FontManager.h"
#include "ResourceManager.h"
#include "SpriteManager.h"
#include "Test_BakerHelpers.h"
#include "Test_ClientEngineHelpers.h"
#include "Test_FontFixtures.h"

FO_BEGIN_NAMESPACE

static constexpr string_view MainFontPath = "Fonts/TestSans.ttf";
static constexpr string_view FallbackFontPath = "Fonts/TestFallback.ttf";
static constexpr string_view ColorFontPath = "Fonts/TestColor.ttf";

auto BakerTests::MakeDefaultTestFont() -> vector<uint8_t>
{
    return vector<uint8_t>(FontTests::MainFont.begin(), FontTests::MainFont.end());
}

class FontManagerTestSettings final : public GlobalSettings
{
public:
    FontManagerTestSettings();
};

// The sprite and font managers a client builds, minus the client: enough to bind, measure and upload fonts
class TrueTypeFontRig final
{
public:
    TrueTypeFontRig();
    TrueTypeFontRig(const TrueTypeFontRig&) = delete;
    TrueTypeFontRig(TrueTypeFontRig&&) noexcept = delete;
    auto operator=(const TrueTypeFontRig&) = delete;
    auto operator=(TrueTypeFontRig&&) noexcept = delete;
    ~TrueTypeFontRig() = default;

    [[nodiscard]] auto GetFonts() -> FontManager& { return _fonts; }
    [[nodiscard]] auto GetAssets() -> ResourceManager& { return _assets; }
    [[nodiscard]] auto GetSprites() -> SpriteManager& { return _sprites; }
    [[nodiscard]] auto GetTextWidth(string_view text) -> int32_t;

    void Bind(const vector<string>& faces, int32_t pixel_size, FontOptions options = {}, const vector<int32_t>& preload_ranges = {});

private:
    FontManagerTestSettings _settings {};
    FileSystem _resources;
    hash_storage _hashes {};
    GameTimer _timer;
    EffectManager _effects;
    SpriteManager _sprites;
    ResourceManager _assets;
    FontManager _fonts;
};

static auto MakeFontResources() -> FileSystem
{
    auto source = safe_alloc::make_unique<BakerTests::MemoryDataSource>("FontManagerTests");
    source->AddFile(MainFontPath, vector<uint8_t>(FontTests::MainFont.begin(), FontTests::MainFont.end()));
    source->AddFile(FallbackFontPath, vector<uint8_t>(FontTests::FallbackFont.begin(), FontTests::FallbackFont.end()));
    source->AddFile(ColorFontPath, vector<uint8_t>(FontTests::ColorFont.begin(), FontTests::ColorFont.end()));

    FileSystem resources;
    resources.AddCustomSource(std::move(source));
    return resources;
}

static auto MakeUnhintedOptions() -> FontOptions
{
    // Unhinted outlines keep every fixture coordinate on the exact pixel the font units give
    FontOptions options;
    options.Hinting = FontHinting::Unhinted;
    return options;
}

FontManagerTestSettings::FontManagerTestSettings() :
    GlobalSettings {false}
{
    SetupDefaultSettings();
    BakerTests::ApplySelfContainedClientSettings(*this);
}

TrueTypeFontRig::TrueTypeFontRig() :
    _resources {MakeFontResources()},
    _timer {&_settings},
    _effects {&_settings, &_resources, GetApp()->MainWindow.GetRender()},
    _sprites {&_settings, &GetApp()->MainWindow, &_timer, &_effects, &_hashes},
    _assets {&_resources, &_sprites, nullptr},
    _fonts {&_sprites, &_assets}
{
    _assets.RegisterSpriteFactory(safe_alloc::make_unique<DefaultSpriteFactory>(&_sprites, &_assets));
}

auto TrueTypeFontRig::GetTextWidth(string_view text) -> int32_t
{
    isize32 size;
    int32_t lines = 0;
    TextFormat format;
    format.Font = FontType::Default;
    REQUIRE(_fonts.GetTextInfo({}, text, format, size, lines));
    return size.width;
}

void TrueTypeFontRig::Bind(const vector<string>& faces, int32_t pixel_size, FontOptions options, const vector<int32_t>& preload_ranges)
{
    _fonts.BindTrueTypeFont(FontType::Default, faces, pixel_size, options, preload_ranges, AtlasType::IfaceSprites);
}

TEST_CASE("FontManagerLaysOutTrueTypeText")
{
    // At 20 px the fixture font's ascender is 16 px, its descender 4 px and its line gap zero
    TrueTypeFontRig rig;
    FontManager& fonts = rig.GetFonts();
    rig.Bind({string(MainFontPath)}, 20, MakeUnhintedOptions());

    SECTION("TheLineStepComesFromTheFaceMetrics")
    {
        CHECK(fonts.GetLineHeight(FontType::Default) == 20);
        CHECK(fonts.GetLinesHeight({200, 100}, "A", FontType::Default) == 20);
        CHECK(fonts.GetLinesHeight({200, 100}, "A\nA\nA", FontType::Default) == 60);
    }

    SECTION("LettersAdvanceByTheirOwnWidths")
    {
        CHECK(rig.GetTextWidth("AAA") == 36);
        CHECK(rig.GetTextWidth("A A") == 30);
        CHECK(rig.GetTextWidth("W") == 18);
        CHECK(rig.GetTextWidth("\xD0\x96") == 16);
    }

    SECTION("WrappingUsesTheSameAdvances")
    {
        CHECK(fonts.GetLinesCount({30, 200}, "AA AA", FontType::Default) == 2);
        CHECK(fonts.GetLinesCount({60, 200}, "AA AA", FontType::Default) == 1);
    }

    SECTION("AnOverwideLetterMakesProgress")
    {
        isize32 size;
        int32_t lines = 0;
        TextFormat format;
        format.Font = FontType::Default;

        REQUIRE(fonts.GetTextInfo({1, 200}, "AA", format, size, lines));
        CHECK(size.width == 12);
        CHECK(size.height == 40);
        CHECK(lines == 2);
        CHECK(fonts.GetLinesCount({1, 200}, "AA", FontType::Default) == 2);
        CHECK(fonts.SplitLines({0, 0, 1, 20}, "AA", FontType::Default) == vector<string> {"A", "A"});
    }

    SECTION("ControlCharactersTakeNoRoom")
    {
        CHECK(rig.GetTextWidth("\x01"
                               "A") == 12);
    }

    SECTION("ALetterNoFaceCarriesIsTheMissingGlyphBox")
    {
        // U+2603 and U+2604 are in neither fixture font; each shows the 10 px wide box instead of vanishing
        CHECK(rig.GetTextWidth("\xE2\x98\x83") == 10);
        CHECK(rig.GetTextWidth("\xE2\x98\x83\xE2\x98\x84") == 20);
        CHECK_FALSE(fonts.HaveLetter(FontType::Default, uint32_t {0x2603}));
    }
}

TEST_CASE("FontManagerTrueTypeKerningAndFallback")
{
    TrueTypeFontRig rig;
    FontManager& fonts = rig.GetFonts();

    SECTION("KerningIsOptIn")
    {
        // At 40 px the fixture's -150 unit pair is exactly -6 px, above the size where FreeType damps kerning
        rig.Bind({string(MainFontPath)}, 40, MakeUnhintedOptions());
        CHECK(rig.GetTextWidth("AV") == 48);

        FontOptions kerned = MakeUnhintedOptions();
        kerned.Kerning = true;
        rig.Bind({string(MainFontPath)}, 40, kerned);
        CHECK(rig.GetTextWidth("AV") == 42);
        CHECK(rig.GetTextWidth("VA") == 48);
        CHECK(rig.GetTextWidth("A V") == 60);
        CHECK(fonts.GetLinesCount({42, 200}, "AV", FontType::Default) == 1);
        CHECK(fonts.GetLinesCount({41, 200}, "AV", FontType::Default) == 2);
    }

    SECTION("AFallbackFaceSuppliesWhatTheFirstLacks")
    {
        rig.Bind({string(MainFontPath)}, 20, MakeUnhintedOptions());
        CHECK_FALSE(fonts.HaveLetter(FontType::Default, uint32_t {0x4E2D}));

        rig.Bind({string(MainFontPath), string(FallbackFontPath)}, 20, MakeUnhintedOptions());
        CHECK(fonts.HaveLetter(FontType::Default, uint32_t {0x4E2D}));
        CHECK(rig.GetTextWidth("A\xE4\xB8\xAD") == 32);
    }

    SECTION("LineSpacingAddsToTheFaceGap")
    {
        FontOptions spaced = MakeUnhintedOptions();
        spaced.LineSpacing = 3;
        rig.Bind({string(MainFontPath)}, 20, spaced);
        CHECK(fonts.GetLinesHeight({200, 100}, "A\nA", FontType::Default) == 43);
    }
}

TEST_CASE("FontManagerBindsAColoredFace")
{
    TrueTypeFontRig rig;
    FontManager& fonts = rig.GetFonts();

    SECTION("ColoredGlyphsMeasureLikeOrdinaryOnes")
    {
        rig.Bind({string(ColorFontPath)}, 20, MakeUnhintedOptions());
        CHECK(fonts.HaveLetter(FontType::Default, uint32_t {'A'}));
        CHECK(rig.GetTextWidth("A") == 12);
        CHECK(rig.GetTextWidth("A A") == 12 + 6 + 12);
    }

    SECTION("TheOutlinedVariantBuildsAroundColoredGlyphs")
    {
        FontOptions outlined = MakeUnhintedOptions();
        outlined.OutlineWidth = 1;
        rig.Bind({string(ColorFontPath)}, 20, outlined);

        // The fixture would throw on a sheet without room for the bordered copy of every preloaded letter
        CHECK_NOTHROW(rig.Bind({string(ColorFontPath)}, 20, outlined, {0x20, 0x7E}));
        CHECK(rig.GetTextWidth("A") == 12);
    }
}

TEST_CASE("FontManagerRasterizesGlyphsForTheTargetPixels")
{
    ClientEngineTests::RecordingQuadEffect effect {};
    TrueTypeFontRig rig;
    FontManager& fonts {rig.GetFonts()};
    SpriteManager& sprites {rig.GetSprites()};
    auto& targets {sprites.GetRtMngr()};

    // Draws a text on a target of the scale and returns the recorded quads
    auto draw_text {[&](float32_t pixel_scale, string_view text, irect32 rect = {11, 7, 300, 100}) -> ClientEngineTests::RecordedQuadDraw {
        effect.Draws.clear();

        auto target {targets.CreateRenderTarget(false, {400, 200}, true, pixel_scale)};
        targets.PushRenderTarget(target);

        TextFormat format;
        format.Font = FontType::Default;
        fonts.DrawText(rect, text, ucolor {255, 255, 255}, format);
        sprites.Flush();

        targets.PopRenderTarget();
        targets.DeleteRenderTarget(target);

        REQUIRE(effect.Draws.size() == 1);
        return effect.Draws.front();
    }};

    SECTION("AGlyphPixelMapsToOneTargetPixel")
    {
        rig.Bind({string(MainFontPath)}, 20, MakeUnhintedOptions());
        fonts.SetFontEffect(FontType::Default, &effect);

        float32_t pixel_scale {GENERATE(1.0f, 1.25f, 1.5f, 2.0f, 3.0f)};
        INFO("pixel scale " << pixel_scale);
        auto draw {draw_text(pixel_scale, "AWA")};
        REQUIRE(draw.Vertices.size() == 12);
        REQUIRE(draw.CustomTexture);

        for (size_t quad {0}; quad < 3; quad++) {
            const Vertex2D& bottom_left {draw.Vertices[quad * 4]};
            const Vertex2D& top_right {draw.Vertices[quad * 4 + 2]};
            float32_t pixels_width {(top_right.PosX - bottom_left.PosX) * pixel_scale};
            float32_t pixels_height {(bottom_left.PosY - top_right.PosY) * pixel_scale};
            float32_t texels_width {(top_right.TexU - bottom_left.TexU) * numeric_cast<float32_t>(draw.CustomTexture->Size.width)};
            float32_t texels_height {(bottom_left.TexV - top_right.TexV) * numeric_cast<float32_t>(draw.CustomTexture->Size.height)};

            CHECK(std::abs(pixels_width - texels_width) < 0.01f);
            CHECK(std::abs(pixels_height - texels_height) < 0.01f);
            CHECK(std::abs(bottom_left.PosX * pixel_scale - std::round(bottom_left.PosX * pixel_scale)) < 0.01f);
            CHECK(std::abs(top_right.PosY * pixel_scale - std::round(top_right.PosY * pixel_scale)) < 0.01f);
        }

        // Letters stand where the unscaled layout puts them: A is 12 units wide and W is 18
        CHECK(std::abs(draw.Vertices[8].PosX - draw.Vertices[0].PosX - 30.0f) <= 1.0f / pixel_scale);
        CHECK(rig.GetTextWidth("AWA") == 42);
        CHECK(fonts.GetLineHeight(FontType::Default) == 20);
    }

    SECTION("AHintedPixelFontKeepsItsProportions")
    {
        FontOptions options {};
        options.Hinting = FontHinting::Normal;
        options.Monochrome = true;
        options.OutlineWidth = 1;
        rig.Bind({string(MainFontPath)}, 9, options);
        fonts.SetFontEffect(FontType::Default, &effect);

        float32_t pixel_scale {GENERATE(1.2f, 1.3043f, 1.5f, 1.7978f, 2.6966f)};
        INFO("pixel scale " << pixel_scale);
        auto layout {draw_text(1.0f, "AWpV")};
        auto scaled {draw_text(pixel_scale, "AWpV")};
        REQUIRE(layout.Vertices.size() == 16);
        REQUIRE(scaled.Vertices.size() == 16);

        // A glyph and its padding may take one more pixel on each side for the antialiased edges, and half a pixel is the placement
        for (size_t quad {0}; quad < 4; quad++) {
            float32_t layout_width {layout.Vertices[quad * 4 + 2].PosX - layout.Vertices[quad * 4].PosX};
            float32_t scaled_width {scaled.Vertices[quad * 4 + 2].PosX - scaled.Vertices[quad * 4].PosX};
            CHECK(std::abs(scaled_width - layout_width) <= 2.0f);
            CHECK(std::abs(scaled.Vertices[quad * 4].PosX - layout.Vertices[quad * 4].PosX) <= 1.5f);
        }
    }

    SECTION("AColoredFaceIsRasterizedAtAWholeMultiple")
    {
        rig.Bind({string(ColorFontPath)}, 20);
        fonts.SetFontEffect(FontType::Default, &effect);
        auto layout {draw_text(1.0f, "A")};
        auto scaled {draw_text(1.3f, "A")};
        REQUIRE(scaled.Vertices.size() == 4);
        REQUIRE(scaled.CustomTexture);

        // Twice the texels cover the same place on the layout, whatever the target scale is
        float32_t width {scaled.Vertices[2].PosX - scaled.Vertices[0].PosX};
        float32_t texels_width {(scaled.Vertices[2].TexU - scaled.Vertices[0].TexU) * numeric_cast<float32_t>(scaled.CustomTexture->Size.width)};
        CHECK(std::abs(texels_width - width * 2.0f) < 0.01f);
        CHECK(std::abs(width - (layout.Vertices[2].PosX - layout.Vertices[0].PosX)) < 1.01f);
    }

    SECTION("ATextLargerThanAScaledSheetFallsBackToTheLayoutGlyphs")
    {
        rig.Bind({string(MainFontPath)}, 40, MakeUnhintedOptions());
        fonts.SetFontEffect(FontType::Default, &effect);

        string text {};

        for (uint32_t index {0}; index < FontTests::BulkLetterCount; index++) {
            char encoded[4] {};
            size_t encoded_len {utf8::encode(FontTests::BulkFirstLetter + index, encoded)};
            text.append(encoded, encoded_len);
        }

        irect32 one_line {0, 0, 50000, 100};
        auto layout {draw_text(1.0f, text, one_line)};
        auto scaled {draw_text(6.0f, text, one_line)};
        CHECK(layout.Vertices.size() == numeric_cast<size_t>(FontTests::BulkLetterCount) * 4);
        CHECK(layout.Vertices.size() == scaled.Vertices.size());
        CHECK(layout.CustomTexture == scaled.CustomTexture);
    }

    SECTION("RebindingAFontReplacesItsScaledGlyphs")
    {
        rig.Bind({string(MainFontPath)}, 20, MakeUnhintedOptions());
        fonts.SetFontEffect(FontType::Default, &effect);
        auto small {draw_text(2.0f, "W")};

        rig.Bind({string(MainFontPath)}, 40, MakeUnhintedOptions());
        fonts.SetFontEffect(FontType::Default, &effect);
        auto large {draw_text(2.0f, "W")};

        CHECK(large.Vertices[2].PosX - large.Vertices[0].PosX > (small.Vertices[2].PosX - small.Vertices[0].PosX) * 1.5f);
    }

    SECTION("AFullScaledSheetStartsOverFromTheTextOnScreen")
    {
        // The layout sheet holds every bulk letter, while the same letters at four times the size cannot share one
        rig.Bind({string(MainFontPath)}, 40, MakeUnhintedOptions());
        fonts.SetFontEffect(FontType::Default, &effect);

        size_t drawn_letters {0};

        for (uint32_t index {0}; index < FontTests::BulkLetterCount; index++) {
            char encoded[4] {};
            size_t encoded_len {utf8::encode(FontTests::BulkFirstLetter + index, encoded)};
            drawn_letters += draw_text(4.0f, string_view {encoded, encoded_len}).Vertices.size() / 4;
        }

        CHECK(drawn_letters == FontTests::BulkLetterCount);
        CHECK(draw_text(4.0f, "A").Vertices.size() == 4);
    }
}

TEST_CASE("FontManagerTrueTypeSheetLifetime")
{
    TrueTypeFontRig rig;
    FontManager& fonts = rig.GetFonts();

    SECTION("ASheetGrowsToHoldEveryLetterItMeets")
    {
        // More letters than the first sheet a 40 px font gets; each is measured again after the sheet moved
        rig.Bind({string(MainFontPath)}, 40, MakeUnhintedOptions());

        string bulk;
        int32_t expected_width = 0;

        for (uint32_t index = 0; index < FontTests::BulkLetterCount; index++) {
            char encoded[4] = {};
            size_t encoded_len = utf8::encode(FontTests::BulkFirstLetter + index, encoded);
            bulk.append(encoded, encoded_len);
            expected_width += (600 + numeric_cast<int32_t>(index % 7) * 50) * 40 / 1000;
        }

        CHECK(rig.GetTextWidth(bulk) == expected_width);
        CHECK(rig.GetTextWidth("AAA") == 72);
    }

    SECTION("RebindingReleasesTheOldSheet")
    {
        FontOptions outlined = MakeUnhintedOptions();
        outlined.OutlineWidth = 2;
        rig.Bind({string(MainFontPath)}, 24, outlined);

        vector<ucolor> probe_pixels {ucolor::clear};
        auto probe = rig.GetAssets().CreateQuadSprite(AtlasType::IfaceSprites, {1, 1}, probe_pixels);
        auto atlas = probe->GetAtlas();
        REQUIRE(atlas);
        size_t used_area = atlas->GetLayout()->GetUsedArea();

        for (int32_t attempt = 0; attempt < 20; attempt++) {
            rig.Bind({string(MainFontPath)}, 24, outlined);
            CHECK(rig.GetTextWidth("AV") > 0);
        }

        CHECK(atlas->GetLayout()->GetUsedArea() == used_area);
    }

    SECTION("PreloadSkipsLettersNoFaceCarries")
    {
        CHECK_NOTHROW(rig.Bind({string(MainFontPath)}, 20, MakeUnhintedOptions(), {0x41, 0x5A, 0x2600, 0x2610}));
        CHECK(fonts.HaveLetter(FontType::Default, uint32_t {'A'}));
        CHECK(rig.GetTextWidth("A") == 12);
    }

    SECTION("ARejectedBindingLeavesThePreviousOne")
    {
        rig.Bind({string(MainFontPath)}, 20, MakeUnhintedOptions());

        FontOptions too_thick = MakeUnhintedOptions();
        too_thick.OutlineWidth = 100;

        CHECK_THROWS(rig.Bind({}, 20));
        CHECK_THROWS(rig.Bind({string(MainFontPath)}, 0));
        CHECK_THROWS(rig.Bind({string(MainFontPath)}, 1000));
        CHECK_THROWS(rig.Bind({string(MainFontPath)}, 20, too_thick));
        CHECK_THROWS(rig.Bind({string(MainFontPath)}, 20, {}, {0x41}));
        CHECK_THROWS(rig.Bind({string(MainFontPath)}, 20, {}, {0x5A, 0x41}));
        CHECK_THROWS_AS(rig.Bind({"Fonts/NoSuchFont.ttf"}, 20), FontManagerException);

        CHECK(fonts.GetLineHeight(FontType::Default) == 20);
        CHECK(rig.GetTextWidth("AAA") == 36);
    }
}

FO_END_NAMESPACE
