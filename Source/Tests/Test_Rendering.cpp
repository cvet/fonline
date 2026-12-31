// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "ModelSpriteLayout.h"
#include "ModelSprites.h"
#include "Rendering.h"

FO_BEGIN_NAMESPACE

static auto MakeTestEffectLoader() -> RenderEffectLoader
{
    return [](string_view name) -> string {
        if (name == "Effects/Test_Default.fofx") {
            return R"([Effect]
Passes = 1
)";
        }

        if (name == "Effects/Test_Default.fofx-1-info") {
            return R"([EffectInfo]
MainTex = 0
MainTexBuf = 1
ProjBuf = 2
)";
        }

        if (name == "Effects/Test_DepthVariants.fofx") {
            return R"([Effect]
Passes = 1
DepthVariants = True
)";
        }

        if (name == "Effects/Test_DepthVariants.fofx-1-info") {
            return "[EffectInfo]\n";
        }

        throw GenericException("Unexpected test effect request", name);
    };
}

TEST_CASE("RenderBackendIsResolvedByItsName")
{
    using Catch::Matchers::ContainsSubstring;
    using Catch::Matchers::MessageMatches;

    static constexpr RenderType every_type[] {RenderType::Null, RenderType::OpenGL, RenderType::Direct3D, RenderType::Vulkan, RenderType::SDLGpu};

    SECTION("NameSelectsItsBackend")
    {
        CHECK(ResolveRenderType("OpenGL", every_type) == RenderType::OpenGL);
        CHECK(ResolveRenderType("Direct3D", every_type) == RenderType::Direct3D);
        CHECK(ResolveRenderType("Vulkan", every_type) == RenderType::Vulkan);
        CHECK(ResolveRenderType("SDLGpu", every_type) == RenderType::SDLGpu);
    }

    SECTION("EveryNameThatTheBakerAcceptsSelectsItsOwnBackend")
    {
        // The baker checks a configuration against this list, so the two may not disagree
        const_span<string_view> words {GlobalSettings::GetSettingWords(SettingNames::Render_Backend)};
        set<RenderType> selected_types {};

        for (string_view word : words) {
            CAPTURE(word);
            selected_types.emplace(ResolveRenderType(word, every_type));
        }

        CHECK(selected_types == set<RenderType> {RenderType::OpenGL, RenderType::Direct3D, RenderType::Vulkan, RenderType::SDLGpu});
        CHECK(words.size() == selected_types.size());
    }

    SECTION("EmptyNameTakesThePreferredBackendOfTheBuild")
    {
        CHECK(ResolveRenderType("", every_type) == RenderType::Direct3D);
        CHECK(ResolveRenderType("", vector<RenderType> {RenderType::Null, RenderType::OpenGL, RenderType::Direct3D}) == RenderType::Direct3D);
        CHECK(ResolveRenderType("", vector<RenderType> {RenderType::Null, RenderType::OpenGL, RenderType::Vulkan, RenderType::SDLGpu}) == RenderType::Vulkan);
        CHECK(ResolveRenderType("", vector<RenderType> {RenderType::Null, RenderType::OpenGL, RenderType::SDLGpu}) == RenderType::OpenGL);
        CHECK(ResolveRenderType("", vector<RenderType> {RenderType::Null, RenderType::OpenGL}) == RenderType::OpenGL);

        // Nothing is started in silence when only a backend that has to be named is left
        CHECK_THROWS_MATCHES(ResolveRenderType("", vector<RenderType> {RenderType::Null, RenderType::SDLGpu}), SettingsException, MessageMatches(ContainsSubstring("Render.Backend")));
    }

    SECTION("UnknownNameIsRefusedWithTheAllowedOnes")
    {
        for (string_view word : {"Metal", "Null", "opengl", "False", "OpenGL Vulkan"}) {
            CAPTURE(word);
            CHECK_THROWS_MATCHES(ResolveRenderType(word, every_type), SettingsException, MessageMatches(ContainsSubstring("expected OpenGL, Direct3D, Vulkan or SDLGpu") && ContainsSubstring("Render.Backend") && ContainsSubstring(std::string {word})));
        }
    }

    SECTION("BackendMissingFromTheBuildIsRefusedInsteadOfAnotherOne")
    {
        vector<RenderType> web_types {RenderType::Null, RenderType::OpenGL};

        CHECK(ResolveRenderType("OpenGL", web_types) == RenderType::OpenGL);

        for (string_view word : {"Direct3D", "Vulkan", "SDLGpu"}) {
            CAPTURE(word);
            CHECK_THROWS_MATCHES(ResolveRenderType(word, web_types), SettingsException, MessageMatches(ContainsSubstring("not part of this build") && ContainsSubstring("Render.Backend") && ContainsSubstring(std::string {word})));
        }
    }
}

TEST_CASE("NullRenderer")
{
    Null_Renderer renderer {};
    GlobalSettings settings {false};
    AppScreenState screen {.Size = {320, 200}, .Fullscreen = false};
    renderer.Init(settings, &screen, nullptr);

    SECTION("ScissorMayCrossTheRenderTargetEdges")
    {
        CHECK_NOTHROW(renderer.EnableScissor({-24, 10, 80, 40}));
        CHECK_NOTHROW(renderer.EnableScissor({10, -24, 80, 40}));
        CHECK_NOTHROW(renderer.EnableScissor({-24, -24, 400, 300}));
        CHECK_NOTHROW(renderer.EnableScissor({400, 300, 20, 20}));
        CHECK_NOTHROW(renderer.DisableScissor());
    }

    SECTION("ScissorStillRejectsNegativeExtents")
    {
        CHECK_THROWS(renderer.EnableScissor({0, 0, -1, 20}));
        CHECK_THROWS(renderer.EnableScissor({0, 0, 20, -1}));
        CHECK_NOTHROW(renderer.EnableScissor({-24, -24, 0, 0}));
    }

    SECTION("TextureReadWriteAndClear")
    {
        auto tex {renderer.CreateTexture({4, 4}, false, false)};

        array<ucolor, 4> row_data {{ucolor {1, 2, 3, 4}, ucolor {5, 6, 7, 8}, ucolor {9, 10, 11, 12}, ucolor {13, 14, 15, 16}}};
        tex->UpdateTextureRegion({0, 0}, {4, 1}, row_data);

        CHECK(tex->GetTextureRegion({0, 0}, {1, 1}).front() == row_data[0]);
        CHECK(tex->GetTextureRegion({3, 0}, {1, 1}).front() == row_data[3]);

        renderer.SetRenderTarget(tex);
        renderer.ClearRenderTarget(ucolor {20, 30, 40, 50});

        CHECK(tex->GetTextureRegion({1, 1}, {1, 1}).front() == ucolor {20, 30, 40, 50});

        // A partial update after a clear leaves the clear color around the updated pixels
        tex->UpdateTextureRegion({0, 0}, {4, 1}, row_data);
        CHECK(tex->GetTextureRegion({2, 0}, {1, 1}).front() == row_data[2]);
        CHECK(tex->GetTextureRegion({0, 1}, {4, 3}) == vector<ucolor>(12, ucolor {20, 30, 40, 50}));
    }

    SECTION("RequestedRegionMatchesTheBlockingReadAndIsHandedOverOnce")
    {
        auto tex {renderer.CreateTexture({4, 3}, false, false)};
        vector<ucolor> pixels {};

        for (uint8_t i {0}; i < 12; i++) {
            pixels.emplace_back(ucolor {i, numeric_cast<uint8_t>(i + 1), numeric_cast<uint8_t>(i + 2), numeric_cast<uint8_t>(255 - i)});
        }

        tex->UpdateTextureRegion({0, 0}, {4, 3}, pixels);

        auto readback {tex->RequestTextureRegion({1, 1}, {3, 2})};
        optional<vector<ucolor>> taken {readback->TakePixels()};

        // The null backend has no GPU to wait for, so its readback is ready at once, row by row like the blocking read
        REQUIRE(taken.has_value());
        CHECK(taken.value() == tex->GetTextureRegion({1, 1}, {3, 2}));
        CHECK(taken.value().front() == pixels[5]);
        CHECK(taken.value().back() == pixels[11]);
        CHECK_THROWS(readback->TakePixels());
    }

    SECTION("RequestedRegionShowsTheTextureAsOfTheRequest")
    {
        auto tex {renderer.CreateTexture({2, 2}, false, false)};
        renderer.SetRenderTarget(tex);
        renderer.ClearRenderTarget(ucolor {1, 2, 3, 4});

        auto readback {tex->RequestTextureRegion({0, 0}, {2, 2})};
        renderer.ClearRenderTarget(ucolor {9, 9, 9, 9});

        optional<vector<ucolor>> taken {readback->TakePixels()};
        REQUIRE(taken.has_value());
        CHECK(taken.value() == vector<ucolor>(4, ucolor {1, 2, 3, 4}));
    }

    SECTION("RequestedRegionOutsideTheTextureIsRefused")
    {
        auto tex {renderer.CreateTexture({4, 4}, false, false)};

        CHECK_THROWS(tex->RequestTextureRegion({3, 0}, {2, 1}));
        CHECK_THROWS(tex->RequestTextureRegion({0, 0}, {0, 1}));
    }

    SECTION("DrawBufferUploadAndEffectDraw")
    {
        auto tex {renderer.CreateTexture({2, 2}, false, false)};
        auto dbuf {renderer.CreateDrawBuffer(false)};
        auto effect {renderer.CreateEffect(EffectUsage::QuadSprite, "Effects/Test_Default.fofx", MakeTestEffectLoader())};

        dbuf->Vertices.resize(4);
        dbuf->VertCount = 4;
        dbuf->Indices = {0, 1, 2, 2, 3, 0};
        dbuf->IndCount = dbuf->Indices.size();

        REQUIRE_NOTHROW(dbuf->Upload(EffectUsage::QuadSprite));

        effect->MainTex = tex.get();
        REQUIRE_NOTHROW(effect->DrawBuffer(dbuf));
        CHECK(effect->MainTexBuf.has_value());
        CHECK(effect->ProjBuf.has_value());
    }

    SECTION("DepthVariantRequiresBuiltState")
    {
        auto dbuf {renderer.CreateDrawBuffer(false)};
        auto fixed_effect {renderer.CreateEffect(EffectUsage::QuadSprite, "Effects/Test_Default.fofx", MakeTestEffectLoader())};
        auto variant_effect {renderer.CreateEffect(EffectUsage::QuadSprite, "Effects/Test_DepthVariants.fofx", MakeTestEffectLoader())};

        CHECK(fixed_effect->ResolveDepthVariantSlot(0) == 3);

        fixed_effect->DepthVariant = DepthVariantType::TestNoWrite;
        CHECK_THROWS_WITH(fixed_effect->DrawBuffer(dbuf), Catch::Matchers::ContainsSubstring("depth state the effect did not build"));

        variant_effect->DepthVariant = DepthVariantType::TestNoWrite;
        CHECK(variant_effect->ResolveDepthVariantSlot(0) == 2);
        CHECK_NOTHROW(variant_effect->DrawBuffer(dbuf));
    }
}

#if FO_ENABLE_3D

struct HitMaskTestState
{
    vector<ucolor> Pixels {};
    size_t Requests {};
    size_t Readers {};
    bool FailNext {};
};

class HitMaskTestReadback final : public RenderTextureReadback
{
public:
    explicit HitMaskTestReadback(ptr<HitMaskTestState> state) :
        _state {state},
        _pixels {state->Pixels},
        _failed {std::exchange(state->FailNext, false)}
    {
        _state->Readers++;
    }

    ~HitMaskTestReadback() override { _state->Readers--; }

    auto TakePixels() -> optional<vector<ucolor>> override
    {
        if (std::exchange(_pending, false)) {
            return std::nullopt;
        }

        FO_VERIFY_AND_THROW(!_failed, "Injected texture readback failure");
        FO_VERIFY_AND_THROW(_pixels.has_value(), "Texture readback was already taken");
        return std::exchange(_pixels, std::nullopt);
    }

private:
    ptr<HitMaskTestState> _state;
    optional<vector<ucolor>> _pixels;
    bool _failed;
    bool _pending {true};
};

class HitMaskTestTexture final : public RenderTexture
{
public:
    explicit HitMaskTestTexture(ptr<HitMaskTestState> state) :
        RenderTexture({2, 1}, false, false),
        _state {state}
    {
    }

    auto RequestTextureRegion(ipos32 pos, isize32 size) const -> unique_ptr<RenderTextureReadback> override
    {
        REQUIRE(pos == ipos32 {0, 0});
        REQUIRE(size == Size);
        _state->Requests++;
        return safe_alloc::make_unique<HitMaskTestReadback>(_state);
    }

    auto GetTextureRegion(ipos32, isize32) const -> vector<ucolor> override { throw GenericException("Hit mask must not use blocking texture reads"); }

    void UpdateTextureRegion(ipos32, isize32, const_span<ucolor>, bool) override { throw GenericException("Unexpected texture write"); }

private:
    mutable ptr<HitMaskTestState> _state;
};

TEST_CASE("ModelSpriteHitMaskRetriesFailedReadback")
{
    HitMaskTestState state {.Pixels = {ucolor {0, 0, 0, 255}, ucolor {0, 0, 0, 0}}};
    HitMaskTestTexture texture {&state};
    ModelSpriteHitMask mask {};
    function<bool(int32_t)> check_hit {[](int32_t value) { return value > 127; }};
    bool had_mask {false};
    nanotime now {};
    auto refresh {[&] {
        mask.Refresh(&texture, {}, texture.Size, check_hit, now);
        now += std::chrono::milliseconds {100};
    }};

    SECTION("BeforeTheFirstMask")
    {
        REQUIRE_FALSE(mask.IsHitTest({0, 0}));
        REQUIRE_FALSE(mask.IsHitTest({1, 0}));
    }
    SECTION("ReplacingACompletedMask")
    {
        refresh();
        refresh();
        had_mask = true;
        REQUIRE(mask.IsHitTest({0, 0}));
        REQUIRE_FALSE(mask.IsHitTest({1, 0}));
    }

    state.Pixels = {ucolor {0, 0, 0, 0}, ucolor {0, 0, 0, 255}};
    state.FailNext = true;
    mask.MarkStale();
    mask.RequestRefresh();
    size_t previous_requests {state.Requests};

    refresh();
    CHECK(state.Requests == previous_requests + 1);
    CHECK(state.Readers == 1);
    CHECK(mask.IsHitTest({0, 0}) == had_mask);
    CHECK_FALSE(mask.IsHitTest({1, 0}));

    REQUIRE_THROWS_WITH(refresh(), Catch::Matchers::ContainsSubstring("Injected texture readback failure"));
    CHECK(state.Readers == 0);
    CHECK(mask.IsHitTest({0, 0}) == had_mask);
    CHECK_FALSE(mask.IsHitTest({1, 0}));

    refresh();
    CHECK(state.Requests == previous_requests + 2);
    CHECK(state.Readers == 1);
    CHECK(mask.IsHitTest({0, 0}) == had_mask);
    CHECK_FALSE(mask.IsHitTest({1, 0}));

    refresh();
    CHECK(state.Readers == 0);
    CHECK_FALSE(mask.IsHitTest({0, 0}));
    CHECK(mask.IsHitTest({1, 0}));
    CHECK_FALSE(mask.IsHitTest({-1, 0}));
    CHECK_FALSE(mask.IsHitTest({2, 0}));
    refresh();
    CHECK(state.Requests == previous_requests + 2);
}

TEST_CASE("ModelSpriteHitMaskKeepsRedrawsWhileReadbackIsPending")
{
    HitMaskTestState state {.Pixels = {ucolor {0, 0, 0, 255}, ucolor {0, 0, 0, 0}}};
    HitMaskTestTexture texture {&state};
    ModelSpriteHitMask mask {};
    function<bool(int32_t)> check_hit {[](int32_t value) { return value > 127; }};
    auto update {[&](int64_t milliseconds) { mask.Refresh(&texture, {}, texture.Size, check_hit, nanotime {timespan {std::chrono::milliseconds {milliseconds}}}); }};
    update(0);
    state.Pixels = {ucolor {0, 0, 0, 0}, ucolor {0, 0, 0, 255}};
    mask.MarkStale();
    mask.RequestRefresh();
    update(1);
    REQUIRE(mask.IsHitTest({0, 0}));
    REQUIRE_FALSE(mask.IsHitTest({1, 0}));

    update(100);
    update(101);
    CHECK(state.Requests == 2);
    CHECK(state.Readers == 0);
    CHECK_FALSE(mask.IsHitTest({0, 0}));
    CHECK(mask.IsHitTest({1, 0}));
}

TEST_CASE("ModelSpriteHitMaskThrottlesRequestedCopiesButPollsPendingPixels")
{
    HitMaskTestState state {.Pixels = {ucolor {0, 0, 0, 255}, ucolor {0, 0, 0, 0}}};
    HitMaskTestTexture texture {&state};
    ModelSpriteHitMask mask {};
    auto update {[&](int64_t milliseconds) { mask.Refresh(&texture, {}, texture.Size, [](int32_t alpha) { return alpha > 127; }, nanotime {timespan {std::chrono::milliseconds {milliseconds}}}); }};

    // The initial copy needs no hover. Completion polling is independent of the new-copy interval
    update(0);
    REQUIRE(state.Requests == 1);
    REQUIRE(state.Readers == 1);
    update(1);
    REQUIRE(state.Readers == 0);
    REQUIRE(mask.IsHitTest({0, 0}));

    state.Pixels = {ucolor {0, 0, 0, 0}, ucolor {0, 0, 0, 255}};
    mask.MarkStale();
    mask.RequestRefresh();

    for (int64_t now {2}; now < 100; now++) {
        mask.RequestRefresh();
        update(now);
    }

    CHECK(state.Requests == 1);
    CHECK(mask.IsHitTest({0, 0}));
    update(100);
    REQUIRE(state.Requests == 2);
    REQUIRE(state.Readers == 1);
    mask.MarkStale();
    update(101);
    CHECK(state.Readers == 0);
    CHECK_FALSE(mask.IsHitTest({0, 0}));
    CHECK(mask.IsHitTest({1, 0}));

    // Animation alone must not keep copying after picking stops
    update(1000);
    CHECK(state.Requests == 2);
    mask.RequestRefresh();
    update(1000);
    CHECK(state.Requests == 3);
    update(1001);
    CHECK(state.Readers == 0);
}

TEST_CASE("ModelSpriteFrameSizeIsBounded")
{
    float32_t maximum {const_numeric_cast<float32_t>(MODEL_SPRITE_MAX_LOGICAL_FRAME_DIMENSION)};

    optional<isize32> maximum_frame {CalculateModelSpriteFrameSize(-maximum * 0.5f, -maximum * 0.75f, maximum * 0.5f, maximum * 0.25f)};
    REQUIRE(maximum_frame);
    CHECK(*maximum_frame == isize32 {MODEL_SPRITE_MAX_LOGICAL_FRAME_DIMENSION, MODEL_SPRITE_MAX_LOGICAL_FRAME_DIMENSION});

    CHECK_FALSE(CalculateModelSpriteFrameSize(-maximum, -maximum, maximum, maximum));
}

#endif

FO_END_NAMESPACE
