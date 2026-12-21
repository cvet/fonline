// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "Application.h"
#include "EffectManager.h"
#include "EffekseerCompiler.h"
#include "EffekseerExtension.h"
#include "FileSystem.h"
#if FO_ENABLE_3D
#include "ModelManager.h"
#include "Test_ClientEngineHelpers.h"
#endif
#include "Rendering.h"
#include "Test_BakerHelpers.h"
#include "Test_ParticleCpuUpdates.h"
#include "Test_ParticleFixtures.h"
#include "VisualParticles.h"
#include "WorkScheduler.h"

#if FO_EFFEKSEER_PARTICLES
FO_DISABLE_WARNINGS_PUSH()
#include "Effekseer.h"
#include "Effekseer/Effekseer.EffectImplemented.h"
#include "Effekseer/Effekseer.EffectNode.h"
#include "Effekseer/Effekseer.ManagerImplemented.h"
FO_DISABLE_WARNINGS_POP()
#endif

#if FO_EFFEKSEER_PARTICLES
FO_DISABLE_WARNINGS_PUSH()
#include "Effekseer/Effekseer.InstanceGlobal.h"
#include "Effekseer/SIMD/Mat43f.h"
#include "Effekseer/Utils/Effekseer.CustomAllocator.h"
FO_DISABLE_WARNINGS_POP()
#endif

FO_BEGIN_NAMESPACE

#if FO_EFFEKSEER_PARTICLES

static constexpr string_view EffekseerFixturePath {"Particles/Effekseer01/Simple_Sprite_FixedYAxis.efk"};
static constexpr string_view EffekseerZSortFixturePath {"Particles/EffekseerTests/ZSort_Sprite.efk"};
static constexpr string_view EffekseerRingFixturePath {"Particles/EffekseerTests/Modern_Ring.efk"};
static constexpr string_view EffekseerStripFixturePath {"Particles/EffekseerTests/Strip.efk"};
static constexpr string_view EffekseerModelFixturePath {"Particles/EffekseerTests/Mesh.efk"};
static constexpr string_view EffekseerDistortionFixturePath {"Particles/EffekseerTests/Refraction.efk"};
static constexpr frect32 EffekseerFixtureAtlasRect {0.125f, 0.25f, 0.5f, 0.375f};

using CapturedEffekseerDraw = ParticleCpuTests::CapturedDraw;

struct EffekseerDrawCapture
{
    vector<CapturedEffekseerDraw> Draws {};
};

enum class TestSceneBackgroundMode : uint8_t
{
    Available,
    Deferred,
    Unavailable,
};

class CapturingRenderEffect final : public RenderEffect
{
public:
    CapturingRenderEffect(EffectUsage usage, string_view name, const RenderEffectLoader& loader, shared_ptr<EffekseerDrawCapture> capture);

    void DrawBuffer(ptr<RenderDrawBuffer> dbuf, size_t start_index, optional<size_t> indices_to_draw, nptr<const RenderTexture> custom_tex) override;

private:
    shared_ptr<EffekseerDrawCapture> _capture;
};

class CapturingAppRender final : public IAppRender
{
public:
    explicit CapturingAppRender(ptr<GlobalSettings> settings);

    [[nodiscard]] auto GetRenderTarget() -> nptr<RenderTexture> override;
    [[nodiscard]] auto IsRenderTargetFlipped() const -> bool override;
    [[nodiscard]] auto GetProjMatrix() const -> mat44 override;
    [[nodiscard]] auto GetDraws() const -> const vector<CapturedEffekseerDraw>&;

    auto CreateTexture(isize32 size, bool linear_filtered, bool with_depth) -> unique_ptr<RenderTexture> override;
    auto CreateDrawBuffer(bool is_static) -> unique_ptr<RenderDrawBuffer> override;
    auto CreateEffect(EffectUsage usage, string_view name, const RenderEffectLoader& loader) -> unique_ptr<RenderEffect> override;
    auto CreateOrthoMatrix(float32_t left, float32_t right, float32_t bottom, float32_t top, float32_t nearp, float32_t farp) const -> mat44 override;

    void SetRenderTarget(nptr<RenderTexture> tex) override;
    void SetOrthoDepthRange(float32_t nearp, float32_t farp) noexcept override;
    void ClearRenderTarget(optional<ucolor> color, bool depth, bool stencil) override;
    void EnableScissor(irect32 rect) override;
    void DisableScissor() override;

    void ClearDraws();

private:
    Null_Renderer _renderer {};
    AppScreenState _screen {};
    shared_ptr<EffekseerDrawCapture> _capture;
    nptr<RenderTexture> _renderTarget {};
};

class EffekseerRuntimeTestSettings final : public GlobalSettings
{
public:
    EffekseerRuntimeTestSettings();
};

class EffekseerRuntimeTestRig final
{
public:
    explicit EffekseerRuntimeTestRig(bool provide_texture = true);
    EffekseerRuntimeTestRig(string_view effect_path, vector<uint8_t> effect_data, bool provide_texture = true, nptr<WorkScheduler> scheduler = nullptr);
    // Extra resources an effect loads by itself, such as the .efkmodel payloads a model node references
    EffekseerRuntimeTestRig(string_view effect_path, vector<uint8_t> effect_data, const map<string, vector<uint8_t>>& dependencies, bool provide_texture = true, nptr<WorkScheduler> scheduler = nullptr);

    [[nodiscard]] auto CanCreateSystem() -> bool;
    [[nodiscard]] auto GetDraws() const -> const vector<CapturedEffekseerDraw>&;
    [[nodiscard]] auto GetTextureRequests() const -> const vector<string>&;
    [[nodiscard]] auto GetSceneBackground() const -> nptr<const RenderTexture>;

    [[nodiscard]] auto GetParticleManager() -> ptr<ParticleManager>;

    auto CreateSystem() -> unique_ptr<ParticleRuntimeSystem>;
    auto CreateManagedSystem() -> optional<ParticleSystem>;
    // Rebuilds the facade, which reads its wind responses once at construction
    void SetParticleWindResponses(vector<string> entries);
    auto TryCreateSystem() -> unique_nptr<ParticleRuntimeSystem>;
    void SetSceneBackgroundMode(TestSceneBackgroundMode mode);
    void ClearDraws();

private:
    auto ProvideSceneBackground() const -> ParticleSceneBackgroundResult;
    auto MakeParticleManager() -> unique_ptr<ParticleManager>;

    EffekseerRuntimeTestSettings _settings {};
    string _effectPath {};
    FileSystem _resources {};
    unique_ptr<ParticleCpuTests::CapturingAppRender> _render;
    unique_ptr<EffectManager> _effectManager;
    unique_ptr<RenderTexture> _texture;
    unique_ptr<RenderTexture> _sceneBackground;
    vector<string> _textureRequests {};
    bool _provideTexture {};
    TestSceneBackgroundMode _sceneBackgroundMode {TestSceneBackgroundMode::Available};
    unique_ptr<GameTimer> _gameTimer;
    unique_ptr<ParticleManager> _particleManager;
    unique_ptr<EffekseerParticleRuntimeBackend> _backend;
};

EffekseerRuntimeTestSettings::EffekseerRuntimeTestSettings() :
    GlobalSettings {false}
{
    SetupDefaultSettings();
    BakerTests::ApplySelfContainedClientSettings(*this);
}

CapturingRenderEffect::CapturingRenderEffect(EffectUsage usage, string_view name, const RenderEffectLoader& loader, shared_ptr<EffekseerDrawCapture> capture) :
    RenderEffect(usage, name, loader),
    _capture {std::move(capture)}
{
    FO_VERIFY_AND_THROW(_capture, "Capturing render effect requires capture storage");
}

void CapturingRenderEffect::DrawBuffer(ptr<RenderDrawBuffer> dbuf, size_t start_index, optional<size_t> indices_to_draw, nptr<const RenderTexture> custom_tex)
{
    ignore_unused(custom_tex);
    FO_VERIFY_AND_THROW(start_index <= dbuf->IndCount, "Captured draw starts outside the index buffer", start_index, dbuf->IndCount);

    size_t draw_index_count {indices_to_draw.value_or(dbuf->IndCount - start_index)};
    FO_VERIFY_AND_THROW(draw_index_count <= dbuf->IndCount - start_index, "Captured draw exceeds the index buffer", start_index, draw_index_count, dbuf->IndCount);
    FO_VERIFY_AND_THROW(dbuf->IndCount <= dbuf->Indices.size(), "Captured draw exceeds the allocated index buffer", dbuf->IndCount, dbuf->Indices.size());

    // A draw carries either the 2D vertex layout or the model one, never both
    bool model_layout {dbuf->Vertices.empty()};

    if (model_layout) {
        FO_VERIFY_AND_THROW(dbuf->VertCount <= dbuf->Vertices3D.size(), "Captured draw exceeds the model vertex buffer", dbuf->VertCount, dbuf->Vertices3D.size());
    }
    else {
        FO_VERIFY_AND_THROW(dbuf->VertCount <= dbuf->Vertices.size(), "Captured draw exceeds the vertex buffer", dbuf->VertCount, dbuf->Vertices.size());
    }

    const_span<Vertex2D> vertices {dbuf->Vertices.data(), model_layout ? 0 : dbuf->VertCount};
    const_span<Vertex3D> vertices_3d {dbuf->Vertices3D.data(), model_layout ? dbuf->VertCount : 0};
    const_span<vindex_t> indices {dbuf->Indices.data() + start_index, draw_index_count};
    vector<Vertex2D> captured_vertices {vector<Vertex2D>(vertices.begin(), vertices.end())};
    vector<Vertex3D> captured_vertices_3d {vector<Vertex3D>(vertices_3d.begin(), vertices_3d.end())};
    vector<vindex_t> captured_indices(indices.begin(), indices.end());
    optional<array<float32_t, 4>> captured_sub_rect {};
    optional<array<float32_t, 4>> captured_sampling {};
    optional<array<float32_t, 16>> captured_projection {};

    if (ProjBuf.has_value()) {
        static_assert(sizeof(RenderEffect::ProjBuffer {}.ProjMatrix) == sizeof(array<float32_t, 16>));
        captured_projection.emplace();
        std::copy_n(ProjBuf->ProjMatrix, captured_projection->size(), captured_projection->begin());
    }

    if (SpriteBorderBuf.has_value()) {
        captured_sub_rect = array<float32_t, 4> {SpriteBorderBuf->SpriteBorder[0], SpriteBorderBuf->SpriteBorder[1], SpriteBorderBuf->SpriteBorder[2], SpriteBorderBuf->SpriteBorder[3]};
    }
    if (ParticleSamplingBuf.has_value()) {
        captured_sampling = array<float32_t, 4> {ParticleSamplingBuf->ParticleSampling[0], ParticleSamplingBuf->ParticleSampling[1], ParticleSamplingBuf->ParticleSampling[2], ParticleSamplingBuf->ParticleSampling[3]};
    }

    _capture->Draws.emplace_back(CapturedEffekseerDraw {
        .EffectName = _name,
        .Vertices = std::move(captured_vertices),
        .Vertices3D = std::move(captured_vertices_3d),
        .HasBackgroundTexture = !!BackgroundTex,
        .Indices = std::move(captured_indices),
        .PrimitiveType = dbuf->PrimType,
        .HasMainTexture = !!MainTex,
        .HasProjection = ProjBuf.has_value(),
        .Projection = captured_projection,
        .AtlasSubRect = captured_sub_rect,
        .Sampling = captured_sampling,
        .CullMode = CullMode,
    });
}

CapturingAppRender::CapturingAppRender(ptr<GlobalSettings> settings) :
    _capture {safe_alloc::make_shared<EffekseerDrawCapture>()}
{
    _screen.Size = {settings->View.ScreenWidth, settings->View.ScreenHeight};
    _screen.Fullscreen = settings->Render.Fullscreen;
    _renderer.Init(*settings, &_screen, nullptr);
}

auto CapturingAppRender::GetRenderTarget() -> nptr<RenderTexture>
{
    return _renderTarget;
}

auto CapturingAppRender::CreateTexture(isize32 size, bool linear_filtered, bool with_depth) -> unique_ptr<RenderTexture>
{
    return _renderer.CreateTexture(size, linear_filtered, with_depth);
}

auto CapturingAppRender::CreateDrawBuffer(bool is_static) -> unique_ptr<RenderDrawBuffer>
{
    return _renderer.CreateDrawBuffer(is_static);
}

auto CapturingAppRender::CreateEffect(EffectUsage usage, string_view name, const RenderEffectLoader& loader) -> unique_ptr<RenderEffect>
{
    return safe_alloc::make_unique<CapturingRenderEffect>(usage, name, loader, _capture);
}

auto CapturingAppRender::CreateOrthoMatrix(float32_t left, float32_t right, float32_t bottom, float32_t top, float32_t nearp, float32_t farp) const -> mat44
{
    return _renderer.CreateOrthoMatrix(left, right, bottom, top, nearp, farp);
}

auto CapturingAppRender::IsRenderTargetFlipped() const -> bool
{
    return _renderer.IsRenderTargetFlipped();
}

auto CapturingAppRender::GetProjMatrix() const -> mat44
{
    return _renderer.GetProjMatrix();
}

void CapturingAppRender::SetRenderTarget(nptr<RenderTexture> tex)
{
    _renderTarget = tex;
    _renderer.SetRenderTarget(tex);
}

void CapturingAppRender::SetOrthoDepthRange(float32_t nearp, float32_t farp) noexcept
{
    _renderer.SetOrthoDepthRange(nearp, farp);
}

void CapturingAppRender::ClearRenderTarget(optional<ucolor> color, bool depth, bool stencil)
{
    _renderer.ClearRenderTarget(color, depth, stencil);
}

void CapturingAppRender::EnableScissor(irect32 rect)
{
    _renderer.EnableScissor(rect);
}

void CapturingAppRender::DisableScissor()
{
    _renderer.DisableScissor();
}

void CapturingAppRender::ClearDraws()
{
    _capture->Draws.clear();
}

auto CapturingAppRender::GetDraws() const -> const vector<CapturedEffekseerDraw>&
{
    return _capture->Draws;
}

static void AddEffekseerRuntimeTestResources(BakerTests::MemoryDataSource& source, string_view effect_path, vector<uint8_t> effect_data)
{
    static constexpr string_view effect_config {"[Effect]\nPasses = 1\n"};
    static constexpr string_view effect_info {"[EffectInfo]\nMainTex = 0\nProjBuf = 1\n"};

    // The runtime throws on a binary without the mandatory bounds trailer, and the cooked fixtures are raw Effekseer
    // payloads, so a representative trailer is appended here
    AppendEffekseerBoundsTrailer(effect_data, vec3 {-1.0f, -1.0f, -1.0f}, vec3 {1.0f, 1.0f, 1.0f}, 0.5f);
    source.AddFile(effect_path, std::move(effect_data));
    source.AddFile("Effects/Particles_ColorMul.fofx", effect_config);
    source.AddFile("Effects/Particles_ColorMul.fofx-1-info", effect_info);
    source.AddFile("Effects/Particles_ColorAdd.fofx", effect_config);
    source.AddFile("Effects/Particles_ColorAdd.fofx-1-info", effect_info);
    source.AddFile("Effects/Particles_ColorSub.fofx", effect_config);
    source.AddFile("Effects/Particles_ColorSub.fofx-1-info", effect_info);

    // The atlas-mapping variants additionally read the sub-rectangle and the sampling flags, so their reflected info
    // declares those buffers
    static constexpr string_view atlas_effect_info {"[EffectInfo]\nMainTex = 0\nProjBuf = 0\nSpriteBorderBuf = 1\nParticleSamplingBuf = 2\nMainTexBuf = 3\n"};

    for (string_view atlas_effect : {"Effects/Particles_ColorMulAtlas.fofx", "Effects/Particles_ColorAddAtlas.fofx", "Effects/Particles_ColorSubAtlas.fofx"}) {
        source.AddFile(atlas_effect, effect_config);
        source.AddFile(strex("{}-1-info", atlas_effect), atlas_effect_info);
    }

    // The distortion variants read the same buffers plus the scene copy they refract
    static constexpr string_view distortion_effect_info {"[EffectInfo]\nMainTex = 0\nBackgroundTex = 1\nProjBuf = 0\nSpriteBorderBuf = 1\nParticleSamplingBuf = 2\nMainTexBuf = 3\n"};

    for (string_view distortion_effect : {"Effects/Particles_DistortionAtlas.fofx", "Effects/Particles_DistortionAddAtlas.fofx"}) {
        source.AddFile(distortion_effect, effect_config);
        source.AddFile(strex("{}-1-info", distortion_effect), distortion_effect_info);
    }
}

static auto MakeEffekseerRuntimeTestResources(string_view effect_path, vector<uint8_t> effect_data, const map<string, vector<uint8_t>>& dependencies) -> FileSystem
{
    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("EffekseerRuntimeTests")};
    AddEffekseerRuntimeTestResources(*source, effect_path, std::move(effect_data));

    for (const auto& [path, data] : dependencies) {
        source->AddFile(path, data);
    }

    FileSystem resources {};
    resources.AddCustomSource(std::move(source));
    return resources;
}

EffekseerRuntimeTestRig::EffekseerRuntimeTestRig(bool provide_texture) :
    EffekseerRuntimeTestRig {EffekseerFixturePath, ParticleTests::MakeSimpleSpriteFixedYAxisEffect(), provide_texture}
{
}

EffekseerRuntimeTestRig::EffekseerRuntimeTestRig(string_view effect_path, vector<uint8_t> effect_data, bool provide_texture, nptr<WorkScheduler> scheduler) :
    EffekseerRuntimeTestRig {effect_path, std::move(effect_data), map<string, vector<uint8_t>> {}, provide_texture, scheduler}
{
}

EffekseerRuntimeTestRig::EffekseerRuntimeTestRig(string_view effect_path, vector<uint8_t> effect_data, const map<string, vector<uint8_t>>& dependencies, bool provide_texture, nptr<WorkScheduler> scheduler) :
    _effectPath {effect_path},
    _resources {MakeEffekseerRuntimeTestResources(effect_path, std::move(effect_data), dependencies)},
    _render {safe_alloc::make_unique<ParticleCpuTests::CapturingAppRender>(&_settings)},
    _effectManager {safe_alloc::make_unique<EffectManager>(&_settings, &_resources, _render)},
    _texture {_render->CreateTexture({8, 8}, true, false)},
    _sceneBackground {_render->CreateTexture({16, 16}, true, false)},
    _provideTexture {provide_texture},
    _gameTimer {safe_alloc::make_unique<GameTimer>(&_settings)},
    _particleManager {MakeParticleManager()},
    _backend {safe_alloc::make_unique<EffekseerParticleRuntimeBackend>(ParticleRuntimeServices {
        .EffectMngr = _effectManager.as_ptr(),
        .Render = _render.as_ptr(),
        .Resources = &_resources,
        .TextureLoader = [this](string_view path) -> pair<nptr<RenderTexture>, frect32> {
            _textureRequests.emplace_back(path);

            if (!_provideTexture) {
                return {nullptr, {}};
            }

            return {_texture.as_nptr(), EffekseerFixtureAtlasRect};
        },
        // A refracting draw needs a scene to refract; the rig stands in for the sprite manager's snapshot with a
        // texture of its own, so a distortion effect is measured on its renderer rather than on a missing background
        .SceneBackgroundProvider = [this]() { return ProvideSceneBackground(); },
        .Settings = &_settings,
        .DrawWireframe = [this]() { return _settings.Render.DrawWireframe; },
        .Scheduler = scheduler,
    })}
{
}

auto EffekseerRuntimeTestRig::CreateSystem() -> unique_ptr<ParticleRuntimeSystem>
{
    auto system {_backend->Create(_effectPath)};
    FO_VERIFY_AND_THROW(system, "Effekseer runtime test fixture failed to create");
    return system.take_not_null();
}

auto EffekseerRuntimeTestRig::GetParticleManager() -> ptr<ParticleManager>
{
    return _particleManager;
}

auto EffekseerRuntimeTestRig::CreateManagedSystem() -> optional<ParticleSystem>
{
    return _particleManager->CreateParticle(_effectPath);
}

void EffekseerRuntimeTestRig::SetParticleWindResponses(vector<string> entries)
{
    BakerTests::OverrideSetting(_settings.Render.ParticleWindResponses, std::move(entries));
    _particleManager = MakeParticleManager();
}

auto EffekseerRuntimeTestRig::MakeParticleManager() -> unique_ptr<ParticleManager>
{
    return safe_alloc::make_unique<ParticleManager>(
        &_settings, _effectManager.as_ptr(), _render.as_ptr(), &_resources, _gameTimer.as_ptr(),
        [this](string_view path) -> pair<nptr<RenderTexture>, frect32> {
            _textureRequests.emplace_back(path);

            if (!_provideTexture) {
                return {nullptr, {}};
            }

            return {_texture.as_nptr(), EffekseerFixtureAtlasRect};
        },
        [this]() { return _settings.Render.DrawWireframe; }, [this]() { return ProvideSceneBackground(); });
}

auto EffekseerRuntimeTestRig::CanCreateSystem() -> bool
{
    return !!_backend->Create(_effectPath);
}

auto EffekseerRuntimeTestRig::TryCreateSystem() -> unique_nptr<ParticleRuntimeSystem>
{
    return _backend->Create(_effectPath);
}

auto EffekseerRuntimeTestRig::GetDraws() const -> const vector<ParticleCpuTests::CapturedDraw>&
{
    return _render->GetDraws();
}

auto EffekseerRuntimeTestRig::GetTextureRequests() const -> const vector<string>&
{
    return _textureRequests;
}

auto EffekseerRuntimeTestRig::GetSceneBackground() const -> nptr<const RenderTexture>
{
    return _sceneBackground.as_nptr();
}

void EffekseerRuntimeTestRig::SetSceneBackgroundMode(TestSceneBackgroundMode mode)
{
    _sceneBackgroundMode = mode;
}

auto EffekseerRuntimeTestRig::ProvideSceneBackground() const -> ParticleSceneBackgroundResult
{
    switch (_sceneBackgroundMode) {
    case TestSceneBackgroundMode::Available:
        return {.State = ParticleSceneBackgroundState::Available, .Texture = _sceneBackground.as_nptr()};
    case TestSceneBackgroundMode::Deferred:
        return {.State = ParticleSceneBackgroundState::Deferred};
    case TestSceneBackgroundMode::Unavailable:
        return {};
    }

    throw GenericException("Unexpected test scene-background mode");
}

void EffekseerRuntimeTestRig::ClearDraws()
{
    _render->ClearDraws();
}

static auto MakeEffekseerIdentitySetup() -> ParticleRuntimeSetup
{
    return ParticleRuntimeSetup {
        .Projection = mat44 {1.0f},
        .World = mat44 {1.0f},
        .Scale = 1.0f,
    };
}

static auto DrawEffekseerFixture(EffekseerRuntimeTestRig& rig, int32_t seed, int32_t frame_count = 1) -> vector<ParticleCpuTests::CapturedDraw>
{
    FO_VERIFY_AND_THROW(frame_count > 0, "Effekseer runtime test requires a positive frame count", frame_count);
    unique_ptr<ParticleRuntimeSystem> system {rig.CreateSystem()};

    system->Setup(MakeEffekseerIdentitySetup());
    system->Respawn(seed);
    REQUIRE(system->IsActive());

    for (int32_t frame {0}; frame < frame_count; frame++) {
        system->Update(1.0f / 60.0f);
    }

    rig.ClearDraws();
    system->Draw();
    return rig.GetDraws();
}

static void CheckEffekseerDrawsEqual(const vector<ParticleCpuTests::CapturedDraw>& left, const vector<ParticleCpuTests::CapturedDraw>& right)
{
    REQUIRE(left.size() == right.size());

    for (size_t draw_index = 0; draw_index < left.size(); draw_index++) {
        const ParticleCpuTests::CapturedDraw& left_draw = left[draw_index];
        const ParticleCpuTests::CapturedDraw& right_draw = right[draw_index];
        CAPTURE(draw_index);
        CHECK(left_draw.EffectName == right_draw.EffectName);
        CHECK(left_draw.Indices == right_draw.Indices);
        CHECK(left_draw.PrimitiveType == right_draw.PrimitiveType);
        CHECK(left_draw.HasMainTexture == right_draw.HasMainTexture);
        CHECK(left_draw.HasProjection == right_draw.HasProjection);
        REQUIRE(left_draw.Vertices.size() == right_draw.Vertices.size());

        for (size_t vertex_index {0}; vertex_index < left_draw.Vertices.size(); vertex_index++) {
            const Vertex2D& left_vertex {left_draw.Vertices[vertex_index]};
            const Vertex2D& right_vertex {right_draw.Vertices[vertex_index]};
            CAPTURE(vertex_index);
            CHECK(left_vertex.PosX == right_vertex.PosX);
            CHECK(left_vertex.PosY == right_vertex.PosY);
            CHECK(left_vertex.PosZ == right_vertex.PosZ);
            CHECK(left_vertex.Color == right_vertex.Color);
            CHECK(left_vertex.TexU == right_vertex.TexU);
            CHECK(left_vertex.TexV == right_vertex.TexV);
            CHECK(left_vertex.EggFlags[0] == right_vertex.EggFlags[0]);
            CHECK(left_vertex.EggFlags[1] == right_vertex.EggFlags[1]);
        }
    }
}

static void CheckEffekseerFixtureGeometry(const vector<ParticleCpuTests::CapturedDraw>& draws)
{
    REQUIRE(draws.size() == 1);
    const ParticleCpuTests::CapturedDraw& draw = draws.front();
    CHECK(draw.EffectName == "Effects/Particles_ColorAddAtlas.fofx");
    CHECK(draw.PrimitiveType == RenderPrimitiveType::TriangleList);
    CHECK(draw.HasMainTexture);
    CHECK(draw.HasProjection);
    REQUIRE(draw.Vertices.size() == 4);
    CHECK(draw.Indices == vector<vindex_t> {0, 1, 2, 2, 1, 3});

    // The vertex carries the emitter's raw coordinate and the shader maps it into the atlas entry, so the fixture's
    // full-sprite UV rectangle stays [0,1] here while the entry travels in the sub-rectangle below
    const float32_t expected_u[4] {0.0f, 1.0f, 0.0f, 1.0f};
    const float32_t expected_v[4] {1.0f, 1.0f, 0.0f, 0.0f};

    REQUIRE(draw.AtlasSubRect.has_value());
    CHECK((*draw.AtlasSubRect)[0] == Catch::Approx(EffekseerFixtureAtlasRect.x));
    CHECK((*draw.AtlasSubRect)[1] == Catch::Approx(EffekseerFixtureAtlasRect.y));
    CHECK((*draw.AtlasSubRect)[2] == Catch::Approx(EffekseerFixtureAtlasRect.x + EffekseerFixtureAtlasRect.width));
    CHECK((*draw.AtlasSubRect)[3] == Catch::Approx(EffekseerFixtureAtlasRect.y + EffekseerFixtureAtlasRect.height));

    // The fixture clamps and asks for the atlas's own filtering, so the shader clamps and does not snap
    REQUIRE(draw.Sampling.has_value());
    CHECK((*draw.Sampling)[0] == 0.0f);
    CHECK((*draw.Sampling)[1] == 1.0f);

    for (size_t vertex_index {0}; vertex_index < draw.Vertices.size(); vertex_index++) {
        const Vertex2D& vertex {draw.Vertices[vertex_index]};
        CAPTURE(vertex_index);
        CHECK(std::isfinite(vertex.PosX));
        CHECK(std::isfinite(vertex.PosY));
        CHECK(std::isfinite(vertex.PosZ));
        CHECK(vertex.TexU == Catch::Approx(expected_u[vertex_index]));
        CHECK(vertex.TexV == Catch::Approx(expected_v[vertex_index]));
        CHECK(vertex.EggFlags[0] == 0.0f);
        CHECK(vertex.EggFlags[1] == 0.0f);
    }

    CHECK(draw.Vertices[0].PosX == Catch::Approx(draw.Vertices[2].PosX));
    CHECK(draw.Vertices[1].PosX == Catch::Approx(draw.Vertices[3].PosX));
    CHECK(draw.Vertices[0].PosY == Catch::Approx(draw.Vertices[1].PosY));
    CHECK(draw.Vertices[2].PosY == Catch::Approx(draw.Vertices[3].PosY));
    CHECK(draw.Vertices[0].PosZ == Catch::Approx(draw.Vertices[1].PosZ));
    CHECK(draw.Vertices[0].PosZ == Catch::Approx(draw.Vertices[2].PosZ));
    CHECK(draw.Vertices[0].PosZ == Catch::Approx(draw.Vertices[3].PosZ));
    CHECK(draw.Vertices[1].PosX - draw.Vertices[0].PosX == Catch::Approx(1.0f).margin(0.001f));
    CHECK(draw.Vertices[2].PosY - draw.Vertices[0].PosY == Catch::Approx(16.0f).margin(0.01f));
    CHECK((draw.Vertices[0].PosY + draw.Vertices[2].PosY) * 0.5f == Catch::Approx(0.0f).margin(0.001f));
}

static void CheckEffekseerMultiInstanceTopology(const vector<ParticleCpuTests::CapturedDraw>& draws, size_t expected_instance_count)
{
    REQUIRE(draws.size() == 1);
    const ParticleCpuTests::CapturedDraw& draw = draws.front();
    REQUIRE(draw.Vertices.size() == expected_instance_count * 4);
    REQUIRE(draw.Indices.size() == expected_instance_count * 6);

    for (size_t instance_index {0}; instance_index < expected_instance_count; instance_index++) {
        vindex_t vertex_base {numeric_cast<vindex_t>(instance_index * 4)};
        size_t index_base {instance_index * 6};
        CAPTURE(instance_index);
        CHECK(draw.Indices[index_base + 0] == vertex_base + 0);
        CHECK(draw.Indices[index_base + 1] == vertex_base + 1);
        CHECK(draw.Indices[index_base + 2] == vertex_base + 2);
        CHECK(draw.Indices[index_base + 3] == vertex_base + 2);
        CHECK(draw.Indices[index_base + 4] == vertex_base + 1);
        CHECK(draw.Indices[index_base + 5] == vertex_base + 3);
    }
}

static void CheckEffekseerRingGeometry(const vector<ParticleCpuTests::CapturedDraw>& draws)
{
    constexpr size_t segment_count {16};
    constexpr size_t vertices_per_segment {8};
    constexpr size_t indices_per_segment {12};

    REQUIRE(draws.size() == 1);
    const ParticleCpuTests::CapturedDraw& draw = draws.front();
    CHECK(draw.PrimitiveType == RenderPrimitiveType::TriangleList);
    CHECK(draw.HasMainTexture);
    CHECK(draw.HasProjection);
    REQUIRE(draw.Vertices.size() == segment_count * vertices_per_segment);
    REQUIRE(draw.Indices.size() == segment_count * indices_per_segment);

    vec3 ring_center {};

    for (const Vertex2D& vertex : draw.Vertices) {
        CHECK(std::isfinite(vertex.PosX));
        CHECK(std::isfinite(vertex.PosY));
        CHECK(std::isfinite(vertex.PosZ));
        CHECK(vertex.TexU >= 0.0f);
        CHECK(vertex.TexU <= 1.0f);
        CHECK(vertex.TexV >= 0.0f);
        CHECK(vertex.TexV <= 1.0f);
        CHECK(vertex.EggFlags[0] == 0.0f);
        CHECK(vertex.EggFlags[1] == 0.0f);
        ring_center += vec3 {vertex.PosX, vertex.PosY, vertex.PosZ};
    }

    ring_center /= numeric_cast<float32_t>(draw.Vertices.size());

    const float32_t expected_radii[vertices_per_segment] {2.0f, 1.5f, 2.0f, 1.5f, 1.5f, 1.0f, 1.5f, 1.0f};
    const float32_t expected_v[vertices_per_segment] {0.0f, 0.5f, 0.0f, 0.5f, 0.5f, 1.0f, 0.5f, 1.0f};
    const vindex_t local_indices[indices_per_segment] {0, 1, 2, 2, 1, 3, 4, 5, 6, 6, 5, 7};

    for (size_t segment_index {0}; segment_index < segment_count; segment_index++) {
        size_t vertex_base {segment_index * vertices_per_segment};
        size_t index_base {segment_index * indices_per_segment};
        float32_t expected_u {numeric_cast<float32_t>(segment_index) / numeric_cast<float32_t>(segment_count)};
        float32_t expected_next_u {numeric_cast<float32_t>(segment_index + 1) / numeric_cast<float32_t>(segment_count)};

        for (size_t vertex_offset {0}; vertex_offset < vertices_per_segment; vertex_offset++) {
            const Vertex2D& vertex {draw.Vertices[vertex_base + vertex_offset]};
            vec3 position {vertex.PosX, vertex.PosY, vertex.PosZ};
            CAPTURE(segment_index, vertex_offset);
            CHECK(glm::length(position - ring_center) == Catch::Approx(expected_radii[vertex_offset]).margin(0.001f));
            CHECK(vertex.TexU == Catch::Approx(vertex_offset < 2 || vertex_offset == 4 || vertex_offset == 5 ? expected_u : expected_next_u));
            CHECK(vertex.TexV == Catch::Approx(expected_v[vertex_offset]));
        }

        for (size_t index_offset {0}; index_offset < indices_per_segment; index_offset++) {
            CAPTURE(segment_index, index_offset);
            CHECK(draw.Indices[index_base + index_offset] == numeric_cast<vindex_t>(vertex_base) + local_indices[index_offset]);
        }
    }
}

static auto GetEffekseerRingDepths(const vector<ParticleCpuTests::CapturedDraw>& draws) -> vector<float32_t>
{
    constexpr size_t vertices_per_ring {16 * 8};

    REQUIRE(draws.size() == 1);
    const vector<Vertex2D>& vertices {draws.front().Vertices};
    REQUIRE(vertices.size() % vertices_per_ring == 0);

    vector<float32_t> depths {};
    depths.reserve(vertices.size() / vertices_per_ring);

    for (size_t vertex_base {0}; vertex_base < vertices.size(); vertex_base += vertices_per_ring) {
        float32_t depth {0.0f};

        for (size_t vertex_offset {0}; vertex_offset < vertices_per_ring; vertex_offset++) {
            depth += vertices[vertex_base + vertex_offset].PosZ;
        }

        depths.emplace_back(depth / numeric_cast<float32_t>(vertices_per_ring));
    }

    return depths;
}

static auto GetEffekseerQuadDepths(const vector<ParticleCpuTests::CapturedDraw>& draws) -> vector<float32_t>
{
    REQUIRE(draws.size() == 1);
    const vector<Vertex2D>& vertices {draws.front().Vertices};
    REQUIRE(vertices.size() % 4 == 0);

    vector<float32_t> depths {};
    depths.reserve(vertices.size() / 4);

    for (size_t vertex_base {0}; vertex_base < vertices.size(); vertex_base += 4) {
        float32_t depth {vertices[vertex_base].PosZ};
        CHECK(vertices[vertex_base + 1].PosZ == Catch::Approx(depth));
        CHECK(vertices[vertex_base + 2].PosZ == Catch::Approx(depth));
        CHECK(vertices[vertex_base + 3].PosZ == Catch::Approx(depth));
        depths.emplace_back(depth);
    }

    return depths;
}

TEST_CASE("Effekseer particle runtime produces deterministic FOnline callback geometry", "[particle][effekseer-runtime]")
{
    EffekseerRuntimeTestRig first_rig {};
    EffekseerRuntimeTestRig second_rig {};

    vector<ParticleCpuTests::CapturedDraw> first_draws = DrawEffekseerFixture(first_rig, 173);
    vector<ParticleCpuTests::CapturedDraw> second_draws = DrawEffekseerFixture(second_rig, 173);

    CheckEffekseerDrawsEqual(first_draws, second_draws);
    CheckEffekseerFixtureGeometry(first_draws);
    REQUIRE(first_rig.GetTextureRequests().size() == 1);
    CHECK(first_rig.GetTextureRequests().front() == "Particles/Effekseer01/Texture/Particle01.png");
}

TEST_CASE("Effekseer particle runtime produces deterministic modern Ring geometry", "[particle][effekseer-runtime]")
{
    EffekseerRuntimeTestRig first_rig {EffekseerRingFixturePath, ParticleTests::MakeModernRingEffect()};
    EffekseerRuntimeTestRig second_rig {EffekseerRingFixturePath, ParticleTests::MakeModernRingEffect()};

    vector<ParticleCpuTests::CapturedDraw> first_draws = DrawEffekseerFixture(first_rig, 307);
    vector<ParticleCpuTests::CapturedDraw> second_draws = DrawEffekseerFixture(second_rig, 307);

    CheckEffekseerDrawsEqual(first_draws, second_draws);
    CheckEffekseerRingGeometry(first_draws);
    CHECK(first_rig.GetTextureRequests().empty());
}

TEST_CASE("Effekseer particle runtime chunks Ring geometry within the index budget", "[particle][effekseer-runtime]")
{
    constexpr int32_t instance_count {501};
    constexpr size_t segment_count {16};
    constexpr size_t instances_in_full_chunk {500};

    EffekseerRuntimeTestRig rig {EffekseerRingFixturePath, ParticleTests::MakeModernRingEffect(instance_count)};
    vector<ParticleCpuTests::CapturedDraw> draws = DrawEffekseerFixture(rig, 313);

    REQUIRE(draws.size() == 2);
    CHECK(draws[0].Vertices.size() == instances_in_full_chunk * segment_count * 8);
    CHECK(draws[0].Indices.size() == instances_in_full_chunk * segment_count * 12);
    CHECK(draws[1].Vertices.size() == segment_count * 8);
    CHECK(draws[1].Indices.size() == segment_count * 12);
    CHECK(*std::max_element(draws[0].Indices.begin(), draws[0].Indices.end()) == numeric_cast<vindex_t>(draws[0].Vertices.size() - 1));
    CHECK(*std::max_element(draws[1].Indices.begin(), draws[1].Indices.end()) == numeric_cast<vindex_t>(draws[1].Vertices.size() - 1));
}

TEST_CASE("Effekseer particle runtime honors cooked Ring Z-sort modes", "[particle][effekseer-runtime]")
{
    constexpr int32_t none {0};
    constexpr int32_t normal_order {1};
    constexpr int32_t reverse_order {2};
    constexpr int32_t seed {317};
    constexpr int32_t instance_count {6};

    EffekseerRuntimeTestRig none_rig {EffekseerRingFixturePath, ParticleTests::MakeModernRingEffect(instance_count, none)};
    EffekseerRuntimeTestRig normal_rig {EffekseerRingFixturePath, ParticleTests::MakeModernRingEffect(instance_count, normal_order)};
    EffekseerRuntimeTestRig reverse_rig {EffekseerRingFixturePath, ParticleTests::MakeModernRingEffect(instance_count, reverse_order)};

    vector<float32_t> none_depths {GetEffekseerRingDepths(DrawEffekseerFixture(none_rig, seed))};
    vector<float32_t> normal_depths {GetEffekseerRingDepths(DrawEffekseerFixture(normal_rig, seed))};
    vector<float32_t> reverse_depths {GetEffekseerRingDepths(DrawEffekseerFixture(reverse_rig, seed))};

    vector<float32_t> sorted_depths {none_depths};
    std::sort(sorted_depths.begin(), sorted_depths.end());
    REQUIRE(sorted_depths.size() == numeric_cast<size_t>(instance_count));

    for (size_t depth_index {1}; depth_index < sorted_depths.size(); depth_index++) {
        CHECK(sorted_depths[depth_index - 1] < sorted_depths[depth_index]);
    }

    CHECK(normal_depths == sorted_depths);
    std::reverse(sorted_depths.begin(), sorted_depths.end());
    CHECK(reverse_depths == sorted_depths);
}

TEST_CASE("Effekseer particle runtime batches multiple callback instances deterministically", "[particle][effekseer-runtime]")
{
    EffekseerRuntimeTestRig first_rig {};
    EffekseerRuntimeTestRig second_rig {};

    vector<ParticleCpuTests::CapturedDraw> first_draws = DrawEffekseerFixture(first_rig, 419, 6);
    vector<ParticleCpuTests::CapturedDraw> second_draws = DrawEffekseerFixture(second_rig, 419, 6);

    CheckEffekseerDrawsEqual(first_draws, second_draws);
    CheckEffekseerMultiInstanceTopology(first_draws, 6);
}

TEST_CASE("Effekseer particle runtime honors cooked sprite Z-sort modes", "[particle][effekseer-runtime]")
{
    constexpr int32_t none {0};
    constexpr int32_t normal_order {1};
    constexpr int32_t reverse_order {2};
    constexpr int32_t seed {503};
    constexpr int32_t frame_count {6};
    constexpr size_t instance_count {6};

    EffekseerRuntimeTestRig none_rig {EffekseerZSortFixturePath, ParticleTests::MakeZSortSpriteEffect(none)};
    EffekseerRuntimeTestRig normal_rig {EffekseerZSortFixturePath, ParticleTests::MakeZSortSpriteEffect(normal_order)};
    EffekseerRuntimeTestRig reverse_rig {EffekseerZSortFixturePath, ParticleTests::MakeZSortSpriteEffect(reverse_order)};

    vector<ParticleCpuTests::CapturedDraw> none_draws = DrawEffekseerFixture(none_rig, seed, frame_count);
    vector<ParticleCpuTests::CapturedDraw> normal_draws = DrawEffekseerFixture(normal_rig, seed, frame_count);
    vector<ParticleCpuTests::CapturedDraw> reverse_draws = DrawEffekseerFixture(reverse_rig, seed, frame_count);

    CheckEffekseerMultiInstanceTopology(none_draws, instance_count);
    CheckEffekseerMultiInstanceTopology(normal_draws, instance_count);
    CheckEffekseerMultiInstanceTopology(reverse_draws, instance_count);
    CHECK(normal_draws.front().EffectName == "Effects/Particles_ColorMulAtlas.fofx");

    vector<float32_t> none_depths {GetEffekseerQuadDepths(none_draws)};
    vector<float32_t> normal_depths {GetEffekseerQuadDepths(normal_draws)};
    vector<float32_t> reverse_depths {GetEffekseerQuadDepths(reverse_draws)};

    vector<float32_t> sorted_depths {none_depths};
    std::sort(sorted_depths.begin(), sorted_depths.end());
    REQUIRE(sorted_depths.size() == instance_count);

    for (size_t depth_index {1}; depth_index < sorted_depths.size(); depth_index++) {
        CHECK(sorted_depths[depth_index - 1] < sorted_depths[depth_index]);
    }

    CHECK(normal_depths == sorted_depths);
    std::reverse(sorted_depths.begin(), sorted_depths.end());
    CHECK(reverse_depths == sorted_depths);
}

TEST_CASE("Effekseer particle runtime repeats draw and seeded respawn packets", "[particle][effekseer-runtime]")
{
    EffekseerRuntimeTestRig rig {};
    unique_ptr<ParticleRuntimeSystem> system {rig.CreateSystem()};

    system->Setup(MakeEffekseerIdentitySetup());
    system->Respawn(811);
    system->Update(1.0f / 60.0f);
    REQUIRE(system->IsActive());

    rig.ClearDraws();
    system->Draw();
    vector<ParticleCpuTests::CapturedDraw> first_draws = rig.GetDraws();
    CheckEffekseerFixtureGeometry(first_draws);

    rig.ClearDraws();
    system->Draw();
    vector<ParticleCpuTests::CapturedDraw> repeated_draws = rig.GetDraws();
    CheckEffekseerDrawsEqual(first_draws, repeated_draws);

    system->Respawn(811);
    system->Update(1.0f / 60.0f);
    rig.ClearDraws();
    system->Draw();
    vector<ParticleCpuTests::CapturedDraw> respawned_draws = rig.GetDraws();
    CheckEffekseerDrawsEqual(first_draws, respawned_draws);
}

TEST_CASE("Particle facade reapplies scale to an active Effekseer runtime", "[particle][effekseer-runtime]")
{
    EffekseerRuntimeTestRig rig {};
    optional<ParticleSystem> created_system {rig.CreateManagedSystem()};
    REQUIRE(created_system);

    ParticleSystem& system {*created_system};
    ParticleRuntimeSetup setup {MakeEffekseerIdentitySetup()};
    system.Setup(setup.Projection, setup.World, setup.PositionOffset, setup.LookDirectionAngle, setup.ViewOffset, setup.TiltInProjection);
    REQUIRE(system.Respawn(977));
    system.Update();
    REQUIRE(system.GetElapsedTime() > timespan::zero);

    rig.ClearDraws();
    system.Draw();
    vector<ParticleCpuTests::CapturedDraw> unscaled_draws = rig.GetDraws();
    CheckEffekseerFixtureGeometry(unscaled_draws);
    CHECK_FALSE(system.NeedForceDraw());

    timespan elapsed_before_scale {system.GetElapsedTime()};
    system.SetScale(2.0f);
    CHECK(system.NeedForceDraw());
    CHECK(system.GetElapsedTime() == elapsed_before_scale);

    rig.ClearDraws();
    system.Draw();
    vector<ParticleCpuTests::CapturedDraw> scaled_draws = rig.GetDraws();
    REQUIRE(scaled_draws.size() == unscaled_draws.size());

    for (size_t draw_index {0}; draw_index < unscaled_draws.size(); draw_index++) {
        const vector<Vertex2D>& unscaled_vertices {unscaled_draws[draw_index].Vertices};
        const vector<Vertex2D>& scaled_vertices {scaled_draws[draw_index].Vertices};
        REQUIRE(scaled_vertices.size() == unscaled_vertices.size());

        for (size_t vertex_index {0}; vertex_index < unscaled_vertices.size(); vertex_index++) {
            CAPTURE(draw_index, vertex_index);
            CHECK(scaled_vertices[vertex_index].PosX == Catch::Approx(unscaled_vertices[vertex_index].PosX * 2.0f).margin(0.001f));
            CHECK(scaled_vertices[vertex_index].PosY == Catch::Approx(unscaled_vertices[vertex_index].PosY * 2.0f).margin(0.001f));
            CHECK(scaled_vertices[vertex_index].PosZ == Catch::Approx(unscaled_vertices[vertex_index].PosZ * 2.0f).margin(0.001f));
        }
    }
}

TEST_CASE("Particle facade advances a model-attached effect from an explicit frame delta", "[particle][effekseer-runtime]")
{
    EffekseerRuntimeTestRig rig {};
    optional<ParticleSystem> created_system {rig.CreateManagedSystem()};
    REQUIRE(created_system);

    ParticleSystem& system {*created_system};
    ParticleRuntimeSetup setup {MakeEffekseerIdentitySetup()};
    system.Setup(setup.Projection, setup.World, setup.PositionOffset, setup.LookDirectionAngle, setup.ViewOffset, setup.TiltInProjection);
    REQUIRE(system.Respawn(977));

    constexpr timespan frame_delta {std::chrono::nanoseconds {33333333}};
    system.Update(frame_delta);

    CHECK(system.GetElapsedTime() == frame_delta);
    CHECK(system.IsActive());

    rig.ClearDraws();
    system.Draw();
    CheckEffekseerFixtureGeometry(rig.GetDraws());
}

TEST_CASE("Particle facade preserves fractional elapsed time", "[particle][effekseer-runtime]")
{
    EffekseerRuntimeTestRig rig {};
    optional<ParticleSystem> created_system {rig.CreateManagedSystem()};
    REQUIRE(created_system);

    ParticleSystem& system {*created_system};
    REQUIRE(system.Respawn(977));

    system.Update(timespan {500001});
    system.Update(timespan {1});
    CHECK(system.GetElapsedTime() == timespan {500002});
    CHECK_THROWS(system.Update(timespan {-1}));
    CHECK(system.GetElapsedTime() == timespan {500002});
}

TEST_CASE("Effekseer particle runtime rejects a missing color texture", "[particle][effekseer-runtime]")
{
    EffekseerRuntimeTestRig rig {false};

    CHECK_FALSE(rig.CanCreateSystem());
    REQUIRE(rig.GetTextureRequests().size() == 1);
    CHECK(rig.GetTextureRequests().front() == "Particles/Effekseer01/Texture/Particle01.png");
}

// A strip is delivered as one draw per instance group, so these fixtures are compiled from source here: the geometry only
// exists once several instances of one group are alive together, which a cooked single-instance fixture cannot express
static auto MakeStripFixtureRig(string_view project) -> unique_ptr<EffekseerRuntimeTestRig>
{
    EffekseerCompilerOutput compiled {CompileEffekseerProject("Particles/EffekseerTests/Strip.efkproj", {reinterpret_cast<const uint8_t*>(project.data()), project.size()})};

    return safe_alloc::make_unique<EffekseerRuntimeTestRig>(EffekseerStripFixturePath, std::move(compiled.Binary));
}

static auto DrawStripFixture(EffekseerRuntimeTestRig& rig, const ParticleRuntimeSetup& setup) -> vector<ParticleCpuTests::CapturedDraw>
{
    unique_ptr<ParticleRuntimeSystem> system {rig.CreateSystem()};

    system->Setup(setup);
    system->Respawn(4711);
    REQUIRE(system->IsActive());

    // Long enough for every generation of the group to exist, short enough that none of them has expired
    for (int32_t frame {0}; frame < 8; frame++) {
        system->Update(1.0f / 60.0f);
    }

    rig.ClearDraws();
    system->Draw();
    REQUIRE(system->IsActive());
    return rig.GetDraws();
}

// The structure a strip draw must have whatever produced it: two quads per segment sharing the band centre line, the
// far edge of one segment being the near edge of the next, and the texture stretched across the whole chain
static void CheckStripGeometry(const ParticleCpuTests::CapturedDraw& draw, size_t segment_count)
{
    REQUIRE(draw.EffectName == "Effects/Particles_ColorAddAtlas.fofx");
    REQUIRE(draw.PrimitiveType == RenderPrimitiveType::TriangleList);
    REQUIRE(draw.HasMainTexture);
    REQUIRE(draw.HasProjection);
    REQUIRE(draw.Vertices.size() == segment_count * 8);
    REQUIRE(draw.Indices.size() == segment_count * 12);
    // An untextured node draws through the renderer's white pixel, whose whole area is the sampled rectangle and which
    // never needs the point-sampling snap
    REQUIRE(draw.AtlasSubRect);
    CHECK((*draw.AtlasSubRect)[0] == Catch::Approx(0.0f));
    CHECK((*draw.AtlasSubRect)[1] == Catch::Approx(0.0f));
    CHECK((*draw.AtlasSubRect)[2] == Catch::Approx(1.0f));
    CHECK((*draw.AtlasSubRect)[3] == Catch::Approx(1.0f));
    REQUIRE(draw.Sampling);
    CHECK((*draw.Sampling)[0] == Catch::Approx(0.0f));

    for (size_t segment_index {0}; segment_index < segment_count; segment_index++) {
        size_t vertex_base {segment_index * 8};
        size_t index_base {segment_index * 12};
        const vector<Vertex2D>& vertices {draw.Vertices};

        // Two quads per segment, wound exactly like every other particle quad the renderer emits
        const size_t expected_indices[12] {0, 1, 2, 2, 1, 3, 4, 5, 6, 6, 5, 7};

        for (size_t offset {0}; offset < 12; offset++) {
            CHECK(numeric_cast<size_t>(draw.Indices[index_base + offset]) == vertex_base + expected_indices[offset]);
        }

        // The two quads meet on the centre line, so the inner corners are shared
        CHECK(vertices[vertex_base + 1].PosX == vertices[vertex_base + 4].PosX);
        CHECK(vertices[vertex_base + 1].PosY == vertices[vertex_base + 4].PosY);
        CHECK(vertices[vertex_base + 1].PosZ == vertices[vertex_base + 4].PosZ);
        CHECK(vertices[vertex_base + 3].PosX == vertices[vertex_base + 6].PosX);
        CHECK(vertices[vertex_base + 3].PosY == vertices[vertex_base + 6].PosY);
        CHECK(vertices[vertex_base + 3].PosZ == vertices[vertex_base + 6].PosZ);

        // The centre of a cross-section sits halfway between its edges
        CHECK(vertices[vertex_base + 1].PosX == Catch::Approx((vertices[vertex_base + 0].PosX + vertices[vertex_base + 5].PosX) * 0.5f));
        CHECK(vertices[vertex_base + 1].PosY == Catch::Approx((vertices[vertex_base + 0].PosY + vertices[vertex_base + 5].PosY) * 0.5f));
        CHECK(vertices[vertex_base + 1].PosZ == Catch::Approx((vertices[vertex_base + 0].PosZ + vertices[vertex_base + 5].PosZ) * 0.5f));

        // Effekseer stretches the texture across the strip: half the width per quad, and the V range of the segment
        float32_t v_near {numeric_cast<float32_t>(segment_index) / numeric_cast<float32_t>(segment_count)};
        float32_t v_far {numeric_cast<float32_t>(segment_index + 1) / numeric_cast<float32_t>(segment_count)};
        const float32_t expected_u[8] {0.0f, 0.5f, 0.0f, 0.5f, 0.5f, 1.0f, 0.5f, 1.0f};
        const float32_t expected_v[8] {v_near, v_near, v_far, v_far, v_near, v_near, v_far, v_far};

        for (size_t offset {0}; offset < 8; offset++) {
            CHECK(vertices[vertex_base + offset].TexU == Catch::Approx(expected_u[offset]));
            CHECK(vertices[vertex_base + offset].TexV == Catch::Approx(expected_v[offset]));
        }

        // A segment continues the previous one instead of starting a new band
        if (segment_index != 0) {
            for (size_t offset : {size_t {0}, size_t {1}, size_t {5}}) {
                size_t previous_offset {offset == 5 ? 7 : offset + 2};
                CHECK(vertices[vertex_base + offset].PosX == vertices[vertex_base - 8 + previous_offset].PosX);
                CHECK(vertices[vertex_base + offset].PosY == vertices[vertex_base - 8 + previous_offset].PosY);
                CHECK(vertices[vertex_base + offset].PosZ == vertices[vertex_base - 8 + previous_offset].PosZ);
            }
        }
    }
}

// A band whose orientation comes from a normalized axis inherits the precision of the engine's - and upstream
// Effekseer's - fast reciprocal square root, so widths are compared with a tolerance rather than bit-exactly
static constexpr float32_t StripWidthTolerance {0.001f};

static auto GetStripWidthVector(const ParticleCpuTests::CapturedDraw& draw, size_t segment_index) -> vec3
{
    const Vertex2D& left {draw.Vertices[segment_index * 8 + 0]};
    const Vertex2D& right {draw.Vertices[segment_index * 8 + 5]};

    return vec3 {left.PosX - right.PosX, left.PosY - right.PosY, left.PosZ - right.PosZ};
}

TEST_CASE("Effekseer particle runtime builds ribbon strip geometry", "[particle][effekseer-runtime]")
{
    unique_ptr<EffekseerRuntimeTestRig> rig = MakeStripFixtureRig(ParticleTests::MakeSimpleRibbonProject(false));
    vector<ParticleCpuTests::CapturedDraw> draws = DrawStripFixture(*rig, MakeEffekseerIdentitySetup());

    REQUIRE(draws.size() == 1);
    CheckStripGeometry(draws.front(), 3);

    // The authored edge offsets are -0.5 and 0.5, so an unrotated, unscaled band is one unit wide along its own X axis.
    // No normalization is involved on this path, so the width is exact
    for (size_t segment_index {0}; segment_index < 3; segment_index++) {
        vec3 width {GetStripWidthVector(draws.front(), segment_index)};
        CHECK(glm::length(width) == Catch::Approx(1.0f));
        CHECK(width.x == Catch::Approx(-1.0f));
    }
}

TEST_CASE("Effekseer particle runtime orients a viewpoint-dependent ribbon toward the camera", "[particle][effekseer-runtime]")
{
    // A quarter turn aims the emitter's X axis at the camera, the one placement where the two ribbon orientations
    // disagree: an ordinary band collapses to a line, a viewpoint-dependent one keeps its width
    ParticleRuntimeSetup setup {MakeEffekseerIdentitySetup()};
    setup.World = glm::rotate(mat44 {1.0f}, 90.0f * DEG_TO_RAD_FLOAT, vec3 {0.0f, 1.0f, 0.0f});

    unique_ptr<EffekseerRuntimeTestRig> plain_rig = MakeStripFixtureRig(ParticleTests::MakeSimpleRibbonProject(false));
    vector<ParticleCpuTests::CapturedDraw> plain_draws = DrawStripFixture(*plain_rig, setup);

    REQUIRE(plain_draws.size() == 1);
    CheckStripGeometry(plain_draws.front(), 3);
    vec3 plain_width {GetStripWidthVector(plain_draws.front(), 0)};
    CHECK(glm::length(plain_width) == Catch::Approx(1.0f).margin(StripWidthTolerance));
    CHECK(std::abs(plain_width.z) == Catch::Approx(1.0f).margin(StripWidthTolerance));

    unique_ptr<EffekseerRuntimeTestRig> facing_rig = MakeStripFixtureRig(ParticleTests::MakeSimpleRibbonProject(true));
    vector<ParticleCpuTests::CapturedDraw> facing_draws = DrawStripFixture(*facing_rig, setup);

    REQUIRE(facing_draws.size() == 1);
    CheckStripGeometry(facing_draws.front(), 3);
    vec3 facing_width {GetStripWidthVector(facing_draws.front(), 0)};
    CHECK(glm::length(facing_width) == Catch::Approx(1.0f).margin(StripWidthTolerance));
    CHECK(facing_width.z == Catch::Approx(0.0f).margin(StripWidthTolerance));
}

TEST_CASE("Effekseer particle runtime builds track strip geometry", "[particle][effekseer-runtime]")
{
    unique_ptr<EffekseerRuntimeTestRig> rig = MakeStripFixtureRig(ParticleTests::MakeSimpleTrackProject());
    vector<ParticleCpuTests::CapturedDraw> draws = DrawStripFixture(*rig, MakeEffekseerIdentitySetup());

    REQUIRE(draws.size() == 1);
    CheckStripGeometry(draws.front(), 3);

    for (size_t segment_index {0}; segment_index < 3; segment_index++) {
        vec3 width {GetStripWidthVector(draws.front(), segment_index)};
        const Vertex2D& near_center {draws.front().Vertices[segment_index * 8 + 1]};
        const Vertex2D& far_center {draws.front().Vertices[segment_index * 8 + 3]};
        vec3 trail {far_center.PosX - near_center.PosX, far_center.PosY - near_center.PosY, far_center.PosZ - near_center.PosZ};

        // The authored widths are all 1, so every cross-section is one unit wide however far along the trail it sits
        CHECK(glm::length(width) == Catch::Approx(1.0f).margin(StripWidthTolerance));

        // A track cross-section faces the camera across the direction of travel, so it is perpendicular to both
        CHECK(glm::dot(width, vec3 {0.0f, 0.0f, 1.0f}) == Catch::Approx(0.0f).margin(StripWidthTolerance));
        CHECK(glm::dot(glm::normalize(width), glm::normalize(trail)) == Catch::Approx(0.0f).margin(StripWidthTolerance));
    }
}

// A model node draws its mesh once per instance, so the fixture pairs a compiled project with the .efkmodel payload it
// references - four vertices, two faces, a distinct red channel per corner so the vertex mapping is visible
static auto MakeModelFixtureRig(int32_t culling, vector<uint8_t> model_payload) -> unique_ptr<EffekseerRuntimeTestRig>
{
    string project {ParticleTests::MakeModelProject(culling)};
    EffekseerCompilerOutput compiled {CompileEffekseerProject("Particles/EffekseerTests/Mesh.efkproj", {reinterpret_cast<const uint8_t*>(project.data()), project.size()})};
    map<string, vector<uint8_t>> dependencies {};
    dependencies.emplace("Particles/EffekseerTests/Model/Fixture.efkmodel", std::move(model_payload));

    return safe_alloc::make_unique<EffekseerRuntimeTestRig>(EffekseerModelFixturePath, std::move(compiled.Binary), dependencies);
}

static auto MakeModelFixtureRig(int32_t culling) -> unique_ptr<EffekseerRuntimeTestRig>
{
    return MakeModelFixtureRig(culling, ParticleTests::MakeFixtureModelPayload());
}

TEST_CASE("Effekseer particle runtime rejects malformed model payloads", "[particle][effekseer-runtime]")
{
    vector<uint8_t> truncated {ParticleTests::MakeFixtureModelPayload()};
    truncated.resize(5 * sizeof(int32_t));
    unique_ptr<EffekseerRuntimeTestRig> rig {MakeModelFixtureRig(2, std::move(truncated))};

    CHECK_FALSE(rig->CanCreateSystem());
}

TEST_CASE("Effekseer particle runtime draws model node meshes", "[particle][effekseer-runtime]")
{
    unique_ptr<EffekseerRuntimeTestRig> rig {MakeModelFixtureRig(2)};
    unique_ptr<ParticleRuntimeSystem> system {rig->CreateSystem()};

    system->Setup(MakeEffekseerIdentitySetup());
    system->Respawn(913);
    REQUIRE(system->IsActive());

    for (int32_t frame {0}; frame < 4; frame++) {
        system->Update(1.0f / 60.0f);
    }

    rig->ClearDraws();
    system->Draw();
    REQUIRE(system->IsActive());

    const vector<ParticleCpuTests::CapturedDraw>& draws = rig->GetDraws();
    REQUIRE(draws.size() == 1);

    const ParticleCpuTests::CapturedDraw& draw = draws.front();
    CHECK(draw.EffectName == "Effects/Particles_ColorAddAtlas.fofx");
    CHECK(draw.PrimitiveType == RenderPrimitiveType::TriangleList);

    // Two generations are alive, and each contributes the mesh's two faces as three vertices apiece
    constexpr size_t mesh_vertices {6};
    REQUIRE(draw.Vertices.size() % mesh_vertices == 0);
    REQUIRE(draw.Vertices.size() / mesh_vertices >= 2);
    REQUIRE(draw.Indices.size() == draw.Vertices.size());

    // The mesh is emitted as a plain triangle list, so the indices run straight through the vertices
    for (size_t index {0}; index < draw.Indices.size(); index++) {
        CHECK(numeric_cast<size_t>(draw.Indices[index]) == index);
    }

    // The face indices pin both winding and vertex mapping, and the expected reds follow Effekseer's colour multiply,
    // a shift by 8 rather than a divide by 255, so even white scales by 255/256
    array<uint8_t, mesh_vertices> expected_red {9, 19, 29, 29, 19, 39};
    array<float32_t, mesh_vertices> expected_u {0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f};
    array<float32_t, mesh_vertices> expected_v {1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f};

    for (size_t corner {0}; corner < mesh_vertices; corner++) {
        CHECK(draw.Vertices[corner].Color.comp.r == expected_red[corner]);
        CHECK(draw.Vertices[corner].TexU == Catch::Approx(expected_u[corner]));
        CHECK(draw.Vertices[corner].TexV == Catch::Approx(expected_v[corner]));
    }

    // Every instance draws the same mesh, so the second copy repeats the first one's colours and texture coordinates
    for (size_t corner {0}; corner < mesh_vertices; corner++) {
        CHECK(draw.Vertices[mesh_vertices + corner].Color.comp.r == expected_red[corner]);
        CHECK(draw.Vertices[mesh_vertices + corner].TexU == Catch::Approx(expected_u[corner]));
        CHECK(draw.Vertices[mesh_vertices + corner].TexV == Catch::Approx(expected_v[corner]));
    }

    // An untextured mesh draws through the white pixel, whose whole area is the sampled rectangle
    REQUIRE(draw.AtlasSubRect);
    CHECK((*draw.AtlasSubRect)[2] == Catch::Approx(1.0f));
    CHECK((*draw.AtlasSubRect)[3] == Catch::Approx(1.0f));
}

TEST_CASE("Effekseer particle runtime carries the model node culling mode into the draw", "[particle][effekseer-runtime]")
{
    // Effekseer chooses which faces to discard per node, and the renderer has to ask for that mode per draw rather than
    // relying on the effect's own state
    array<pair<int32_t, CullModeType>, 3> cases {
        pair {0, CullModeType::Front},
        pair {1, CullModeType::Back},
        pair {2, CullModeType::None},
    };

    for (const auto& [culling, expected] : cases) {
        unique_ptr<EffekseerRuntimeTestRig> rig {MakeModelFixtureRig(culling)};
        unique_ptr<ParticleRuntimeSystem> system {rig->CreateSystem()};

        system->Setup(MakeEffekseerIdentitySetup());
        system->Respawn(913);
        REQUIRE(system->IsActive());

        for (int32_t frame {0}; frame < 4; frame++) {
            system->Update(1.0f / 60.0f);
        }

        rig->ClearDraws();
        system->Draw();

        const vector<ParticleCpuTests::CapturedDraw>& draws = rig->GetDraws();
        REQUIRE(draws.size() == 1);
        CHECK(draws.front().CullMode == expected);
    }
}

// A distortion fixture has to be compiled from a real directory: the compiler assigns a texture index only for an image
// whose size it can read, and a refracting node without a texture is rejected by design
static auto MakeDistortionFixtureRig(float32_t intensity, int32_t alpha_blend) -> unique_ptr<EffekseerRuntimeTestRig>
{
    std::filesystem::path temp_dir {std::filesystem::temp_directory_path() / std::format("fo_effekseer_distortion_{}", std::chrono::steady_clock::now().time_since_epoch().count())};
    string project_path {fs::path_to_string(temp_dir / "Refraction.efkproj")};
    string texture_path {fs::path_to_string(temp_dir / "Texture" / "Distortion.png")};
    auto cleanup {scope_exit([&temp_dir]() noexcept { (void)fs::remove_dir_tree(fs::path_to_string(temp_dir)); })};

    string project {ParticleTests::MakeDistortionProject(intensity, alpha_blend)};
    vector<uint8_t> image {ParticleTests::MakeFixtureImageHeader(8, 8)};
    REQUIRE(fs::write_file(project_path, project));
    REQUIRE(fs::write_file(texture_path, string_view {reinterpret_cast<const char*>(image.data()), image.size()}));

    EffekseerCompilerOutput compiled {CompileEffekseerProject(project_path, {reinterpret_cast<const uint8_t*>(project.data()), project.size()})};

    return safe_alloc::make_unique<EffekseerRuntimeTestRig>(EffekseerDistortionFixturePath, std::move(compiled.Binary));
}

#if FO_ENABLE_3D
static auto DrawDistortionFixture(EffekseerRuntimeTestRig& rig) -> vector<ParticleCpuTests::CapturedDraw>
{
    unique_ptr<ParticleRuntimeSystem> system {rig.CreateSystem()};

    system->Setup(MakeEffekseerIdentitySetup());
    system->Respawn(5501);
    REQUIRE(system->IsActive());

    for (int32_t frame {0}; frame < 4; frame++) {
        system->Update(1.0f / 60.0f);
    }

    rig.ClearDraws();
    system->Draw();
    REQUIRE(system->IsActive());
    return rig.GetDraws();
}

TEST_CASE("Effekseer particle runtime refracts the scene through distortion nodes", "[particle][effekseer-runtime]")
{
    constexpr float32_t intensity = 0.25f;
    unique_ptr<EffekseerRuntimeTestRig> rig = MakeDistortionFixtureRig(intensity, 2);
    vector<ParticleCpuTests::CapturedDraw> draws = DrawDistortionFixture(*rig);

    REQUIRE(draws.size() == 1);

    const ParticleCpuTests::CapturedDraw& draw = draws.front();
    CHECK(draw.EffectName == "Effects/Particles_DistortionAddAtlas.fofx");

    // A refracting draw carries the model vertex layout, the scene copy it samples, and the intensity that scales the
    // displacement its texture describes
    CHECK(draw.Vertices.empty());
    CHECK(draw.HasBackgroundTexture);
    REQUIRE(draw.Sampling);
    CHECK((*draw.Sampling)[2] == Catch::Approx(intensity));

    // Two generations are alive, and each contributes one quad
    REQUIRE(draw.Vertices3D.size() % 4 == 0);
    REQUIRE(draw.Vertices3D.size() / 4 >= 2);
    REQUIRE(draw.Indices.size() == draw.Vertices3D.size() / 4 * 6);

    for (size_t quad {0}; quad < draw.Vertices3D.size() / 4; quad++) {
        const Vertex3D& first {draw.Vertices3D[quad * 4]};

        // The particle's own plane travels per vertex: two unit axes, perpendicular to each other, shared by the quad
        CHECK(glm::length(first.Tangent) == Catch::Approx(1.0f).margin(0.001f));
        CHECK(glm::length(first.Bitangent) == Catch::Approx(1.0f).margin(0.001f));
        CHECK(glm::dot(first.Tangent, first.Bitangent) == Catch::Approx(0.0f).margin(0.001f));

        for (size_t corner {1}; corner < 4; corner++) {
            const Vertex3D& vertex {draw.Vertices3D[quad * 4 + corner]};
            CHECK(vertex.Tangent == first.Tangent);
            CHECK(vertex.Bitangent == first.Bitangent);
        }
    }
}

TEST_CASE("Effekseer direct-model distortion survives its atlas preview", "[particle][effekseer-runtime]")
{
    unique_ptr<EffekseerRuntimeTestRig> rig {MakeDistortionFixtureRig(1.0f, 1)};
    unique_ptr<ParticleRuntimeSystem> system {rig->CreateSystem()};

    system->Setup(MakeEffekseerIdentitySetup());
    system->Respawn(5501);
    REQUIRE(system->IsActive());

    for (int32_t frame {0}; frame < 4; frame++) {
        system->Update(1.0f / 60.0f);
    }

    // ModelDirectDraw keeps one auxiliary atlas frame for preview/hit testing. The ModelManager provider marks only
    // that offscreen draw as deferred, so its live distortion attachment must remain available for the scene replay
    rig->SetSceneBackgroundMode(TestSceneBackgroundMode::Deferred);
    rig->ClearDraws();
    system->Draw();
    CHECK(system->IsActive());
    CHECK(rig->GetDraws().empty());

    rig->SetSceneBackgroundMode(TestSceneBackgroundMode::Available);
    system->Draw();
    REQUIRE(system->IsActive());
    REQUIRE(rig->GetDraws().size() == 1);
    CHECK(rig->GetDraws().front().HasBackgroundTexture);

    // The deferred state is explicit. A normal runtime with no scene background retains the fail-closed contract
    rig->SetSceneBackgroundMode(TestSceneBackgroundMode::Unavailable);
    system->Draw();
    CHECK_FALSE(system->IsActive());
}

TEST_CASE("Model particle background policy defers atlas preview then supplies scene replay", "[particle][effekseer-runtime]")
{
    unique_ptr<EffekseerRuntimeTestRig> rig {MakeDistortionFixtureRig(1.0f, 1)};
    int32_t provider_calls {0};
    ParticleSceneBackgroundProvider provider {[&provider_calls, &rig]() -> ParticleSceneBackgroundResult {
        provider_calls++;
        return {.State = ParticleSceneBackgroundState::Available, .Texture = rig->GetSceneBackground()};
    }};

    ParticleSceneBackgroundResult atlas_preview {ResolveModelParticleSceneBackground(false, true, provider)};
    CHECK(atlas_preview.State == ParticleSceneBackgroundState::Deferred);
    CHECK(provider_calls == 0);

    ParticleSceneBackgroundResult scene_replay {ResolveModelParticleSceneBackground(true, true, provider)};
    CHECK(scene_replay.State == ParticleSceneBackgroundState::Available);
    CHECK(scene_replay.Texture == rig->GetSceneBackground());
    CHECK(provider_calls == 1);

    CHECK(ResolveModelParticleSceneBackground(false, false, provider).State == ParticleSceneBackgroundState::Unavailable);
    CHECK(ResolveModelParticleSceneBackground(false, true, {}).State == ParticleSceneBackgroundState::Unavailable);
    CHECK(ResolveModelParticleSceneBackground(true, true, {}).State == ParticleSceneBackgroundState::Unavailable);
}

TEST_CASE("Effekseer particle runtime picks the distortion blend the node asks for", "[particle][effekseer-runtime]")
{
    unique_ptr<EffekseerRuntimeTestRig> blended_rig = MakeDistortionFixtureRig(1.0f, 1);
    vector<ParticleCpuTests::CapturedDraw> blended_draws = DrawDistortionFixture(*blended_rig);

    REQUIRE(blended_draws.size() == 1);
    CHECK(blended_draws.front().EffectName == "Effects/Particles_DistortionAtlas.fofx");

    unique_ptr<EffekseerRuntimeTestRig> added_rig = MakeDistortionFixtureRig(1.0f, 2);
    vector<ParticleCpuTests::CapturedDraw> added_draws = DrawDistortionFixture(*added_rig);

    REQUIRE(added_draws.size() == 1);
    CHECK(added_draws.front().EffectName == "Effects/Particles_DistortionAddAtlas.fofx");
}
#else
TEST_CASE("Effekseer distortion is rejected at draw time without the model vertex layout", "[particle][effekseer-runtime]")
{
    auto rig = MakeDistortionFixtureRig(1.0f, 1);
    unique_ptr<ParticleRuntimeSystem> system = rig->CreateSystem();

    system->Setup(MakeEffekseerIdentitySetup());
    system->Respawn(5501);
    REQUIRE(system->IsActive());

    for (int32_t frame = 0; frame < 4; frame++) {
        system->Update(1.0f / 60.0f);
    }

    REQUIRE(system->IsActive());
    rig->ClearDraws();
    system->Draw();
    CHECK_FALSE(system->IsActive());
    CHECK(rig->GetDraws().empty());

    system->Draw();
    CHECK_FALSE(system->IsActive());
    CHECK(rig->GetDraws().empty());
}
#endif

// The callback signature belongs to the vendored API. Clearing this stateless function makes the later cleanup
// exercise the original removal path without raising the same failure again
static void ThrowFromEffekseerRemoval(Effekseer::Manager* manager, Effekseer::Handle handle, bool removing_manager)
{
    ignore_unused(removing_manager);
    manager->SetRemovingCallback(handle, nullptr);
    throw std::runtime_error("Effekseer removal fixture failure");
}

class EffekseerCpuTimeSnapshot final : public Effekseer::RingRenderer
{
public:
    void Rendering(const NodeParameter& parameter, const InstanceParameter& instance, void* user_data) override
    {
        ignore_unused(parameter, user_data);
        Times.emplace_back(instance.ParticleTimes[1]);
    }

    vector<float32_t> Times;
};

class EffekseerCpuFixtureException final : public std::runtime_error
{
public:
    explicit EffekseerCpuFixtureException(ptr<const uint8_t> identity) :
        std::runtime_error {"Effekseer partial CPU fixture failure"},
        Identity {identity}
    {
    }

    ptr<const uint8_t> Identity;
};

static auto MakeCpuEquationEffect(bool local, int32_t particle_count) -> vector<uint8_t>
{
    // The compiler deliberately excludes equation authoring. Build a normal version-1800 effect, then encode
    // the documented vendored InternalScript records before either validation or the runtime loads the payload
    string project = strex(R"XML(<EffekseerProject><Root><Children><Node><Name>Equation</Name>
<CommonValues><MaxGeneration><Value>{}</Value></MaxGeneration><Life><Max>600</Max><Min>600</Min></Life>
<Generation><GenerationTime><Max>0</Max><Min>0</Min></GenerationTime></Generation></CommonValues>
<LocationValues><Type>0</Type><Fixed><Location><X>123.25</X><Y>456.5</Y><Z>789.75</Z></Location></Fixed></LocationValues>
<RendererCommonValues><ColorTexture>Texture/Cpu.png</ColorTexture></RendererCommonValues>
<DrawingValues><Type>2</Type></DrawingValues><Children/></Node></Children></Root>
<Dynamic><Inputs/><Equations/></Dynamic><ToolVersion>1.80.5</ToolVersion><Version>3</Version></EffekseerProject>)XML",
        particle_count)
                         .str();

    vector<uint8_t> source(project.begin(), project.end());
    auto payload = CompileEffekseerProject("Particles/Equation.efkproj", source).Binary;

    vector<uint8_t> program;
    const auto append = [](vector<uint8_t>& bytes, int32_t value) {
        auto record = std::bit_cast<array<uint8_t, 4>>(value);
        bytes.insert(bytes.end(), record.begin(), record.end());
    };

    // x = global seconds * 10; y, z, w = 0. Local and global phases produce the same numeric result,
    // but only the global program may share its immutable result across worker instances
    for (int32_t word : {0, local ? 1 : 0, 3, 3, 2, 1, 1, 1, 0, 0, 1, 1, 0, std::bit_cast<int32_t>(10.0f), 0, 0, 1, 1, 1, std::bit_cast<int32_t>(0.0f), 3, 2, 1, 0, 0x1100, 0, 2}) {
        append(program, word);
    }

    Effekseer::InternalScript script;
    REQUIRE(script.Load(program.data(), numeric_cast<int32_t>(program.size())));
    CHECK(script.GetRunningPhase() == (local ? Effekseer::InternalScript::RunningPhaseType::Local : Effekseer::InternalScript::RunningPhaseType::Global));
    auto result = script.Execute({}, {0.375f}, {}, nullptr, nullptr, nullptr);
    CHECK(result[0] == 3.75f);
    CHECK(result[1] == 0.0f);
    CHECK(result[2] == 0.0f);

    size_t offset = 8;
    const auto read = [&payload, &offset]() {
        REQUIRE(offset + 4 <= payload.size());
        int32_t value;
        std::memcpy(&value, payload.data() + offset, 4);
        offset += 4;
        return value;
    };

    for (size_t table = 0; table < 7; table++) {
        int32_t count = read();
        REQUIRE(count >= 0);

        for (int32_t resource = 0; resource < count; resource++) {
            int32_t characters = read();
            REQUIRE(characters > 0);
            offset += numeric_cast<size_t>(characters) * 2;
            REQUIRE(offset <= payload.size());
        }
    }

    REQUIRE(read() == 0); // Procedural model count
    REQUIRE(read() == 0); // Dynamic input count
    size_t equation_offset = offset;
    REQUIRE(read() == 0);
    vector<uint8_t> equations;
    append(equations, 1);
    append(equations, numeric_cast<int32_t>(program.size()));
    equations.insert(equations.end(), program.begin(), program.end());
    payload.erase(payload.begin() + numeric_cast<ptrdiff_t>(equation_offset), payload.begin() + numeric_cast<ptrdiff_t>(offset));
    payload.insert(payload.begin() + numeric_cast<ptrdiff_t>(equation_offset), equations.begin(), equations.end());
    vector<uint8_t> marker;

    for (int32_t word : {0, 16, -1, std::bit_cast<int32_t>(123.25f), std::bit_cast<int32_t>(456.5f), std::bit_cast<int32_t>(789.75f)}) {
        append(marker, word);
    }

    auto location = std::search(payload.begin(), payload.end(), marker.begin(), marker.end());
    REQUIRE(location != payload.end());
    REQUIRE(std::search(location + numeric_cast<ptrdiff_t>(marker.size()), payload.end(), marker.begin(), marker.end()) == payload.end());
    std::fill(location + 8, location + 12, uint8_t {0}); // TranslationFixed.RefEq = equation zero
    return payload;
}

static auto CountCpuVertices(const vector<ParticleCpuTests::CapturedDraw>& draws) -> size_t
{
    size_t count = 0;

    for (const auto& draw : draws) {
        count += draw.Vertices.size();
    }

    return count;
}

struct EffekseerEquationWorkerEvidence
{
    uint64_t GlobalWorkerKernelCalls {};
    uint64_t LocalWorkerKernelCalls {};
};

static auto RunEffekseerEquationGeometryScenario(int32_t particle_count) -> EffekseerEquationWorkerEvidence;

TEST_CASE("Effekseer serialized local and global equations change actual particle geometry", "[particle][effekseer][particle-cpu-dynamics]")
{
    (void)RunEffekseerEquationGeometryScenario(128);
}

TEST_CASE("Effekseer equation CPU worker participation qualification", "[.][particle-worker-qualification][particle-cpu-dynamics]")
{
    // Keep the default oracle small; qualification needs enough independent instances for helper work
    constexpr int32_t particle_count = 4096;

    EffekseerEquationWorkerEvidence total_evidence;
    size_t attempts = 0;
    bool witness_present = false;

    for (size_t attempt = 0; attempt < 4; attempt++) {
        EffekseerEquationWorkerEvidence attempt_evidence = RunEffekseerEquationGeometryScenario(particle_count);
        attempts++;

        logging::write("EFFEKSEEREQUATIONWORKERQUALIFY attempt={} globalWorkerCalls={} localWorkerCalls={}", attempt, attempt_evidence.GlobalWorkerKernelCalls, attempt_evidence.LocalWorkerKernelCalls);

        total_evidence.GlobalWorkerKernelCalls += attempt_evidence.GlobalWorkerKernelCalls;
        total_evidence.LocalWorkerKernelCalls += attempt_evidence.LocalWorkerKernelCalls;
        witness_present = total_evidence.GlobalWorkerKernelCalls > 0;

        if (witness_present) {
            break;
        }
    }

    logging::write("EFFEKSEEREQUATIONWORKERQUALIFYRESULT attempts={} globalWorkerCalls={} localWorkerCalls={}", attempts, total_evidence.GlobalWorkerKernelCalls, total_evidence.LocalWorkerKernelCalls);
    CHECK(total_evidence.GlobalWorkerKernelCalls > 0);
}

static auto RunEffekseerEquationGeometryScenario(int32_t particle_count) -> EffekseerEquationWorkerEvidence
{
    InitializeEffekseerMemory();
    WorkScheduler zero {"EquationZero", 0};
    WorkScheduler parallel {"EquationWorkers", 2};
    REQUIRE(parallel.IsParallel());
    EffekseerEquationWorkerEvidence evidence;

    for (bool local : {false, true}) {
        CAPTURE(local);
        auto payload = MakeCpuEquationEffect(local, particle_count);
        auto manager = Effekseer::Manager::Create(16384);
        auto effect = Effekseer::Effect::Create(manager, payload.data(), numeric_cast<int32_t>(payload.size()));
        REQUIRE(effect);
        auto& implementation = static_cast<Effekseer::EffectImplemented&>(*effect.Get());
        REQUIRE(implementation.GetDynamicEquation().size() == 1);
        CHECK(implementation.GetDynamicEquation()[0].GetRunningPhase() == (local ? Effekseer::InternalScript::RunningPhaseType::Local : Effekseer::InternalScript::RunningPhaseType::Global));
        auto& node = static_cast<Effekseer::EffectNodeImplemented&>(*effect->GetRoot()->GetChild(0));
        CHECK(node.TranslationParam.TranslationFixed.RefEq == 0);
        CHECK(EffekseerParticleRuntimeSystem::IsCpuEffectSafe(effect.Get()) == !local);
        vector<vector<ParticleCpuTests::CapturedDraw>> reference;

        for (size_t mode = 0; mode < 3; mode++) {
            CAPTURE(mode);
            nptr<WorkScheduler> scheduler = mode == 0 ? nullptr : mode == 1 ? &zero : &parallel;
            EffekseerRuntimeTestRig rig {"Particles/Equation.efk", payload, true, scheduler};
            auto system = rig.CreateSystem();
            system->Setup(MakeEffekseerIdentitySetup());
            system->Respawn(977);
            // UpdateHandle refreshes the global equation cache after instances, and Instance integrates translation as velocity
            // with (frames + 1) / 2 above one frame; these rational positions pin that order, including the zero-step refresh
            constexpr array<float32_t, 6> global_centers {0.0f, 0.0f, 0.0f, 1.0f, 135.0f / 128.0f, 901.0f / 384.0f};
            constexpr array<float32_t, 6> local_centers {0.0f, 17.0f / 48.0f, 17.0f / 48.0f, 77.0f / 48.0f, 683.0f / 192.0f, 2213.0f / 96.0f};
            size_t step = 0;
            bool changed = false;
            float32_t previous_center = 0.0f;

            for (float32_t delta : {0.0625f, 0.125f, 0.0f, 0.25f, 0.03125f, 0.5f}) {
                CAPTURE(step, delta);
                system->Update(delta);
                rig.ClearDraws();
                system->Draw();
                const auto& draws = rig.GetDraws();
                REQUIRE(CountCpuVertices(draws) == numeric_cast<size_t>(particle_count) * 4);
                REQUIRE(draws.front().Vertices.size() >= 4);
                float32_t center = 0.0f;

                for (size_t vertex = 0; vertex < 4; vertex++) {
                    center += draws.front().Vertices[vertex].PosX * 0.25f;
                }

                float32_t expected_center = local ? local_centers[step] : global_centers[step];
                CHECK(center == Catch::Approx(expected_center).margin(0.00001f));
                changed = changed || center != previous_center;
                previous_center = center;

                if (mode == 0) {
                    reference.emplace_back(draws);
                }
                else {
                    CheckEffekseerDrawsEqual(draws, reference[step]);
                }

                step++;
            }

            CHECK(changed);
            auto diagnostics = system->GetCpuUpdateDiagnostics();

            if (mode == 2) {
                if (local) {
                    evidence.LocalWorkerKernelCalls += diagnostics.WorkerKernelCalls;
                }
                else {
                    evidence.GlobalWorkerKernelCalls += diagnostics.WorkerKernelCalls;
                }
            }

            if (local) {
                CHECK(diagnostics.WorkerKernelCalls == 0);
            }
            else if (mode == 2) {
                INFO("Missing completed owner or worker kernel work is incomplete execution evidence, separate from the geometry oracle");
                CHECK(diagnostics.OwnerKernelCalls + diagnostics.WorkerKernelCalls > 0);
            }
            else {
                CHECK(diagnostics.OwnerKernelCalls > 0);
                CHECK(diagnostics.WorkerKernelCalls == 0);
            }
        }
    }

    return evidence;
}

TEST_CASE("Effekseer generations preserve random geometry through parent expiry across handles", "[particle][effekseer][particle-cpu-dynamics]")
{
    WorkScheduler zero {"GenerationZero", 0};
    WorkScheduler parallel {"GenerationWorkers", 2};
    REQUIRE(parallel.IsParallel());
    auto payload = ParticleCpuTests::MakeGenerationalEffekseerEffect(6, 24);
    vector<vector<ParticleCpuTests::CapturedDraw>> reference;

    for (size_t mode = 0; mode < 3; mode++) {
        CAPTURE(mode);
        nptr<WorkScheduler> scheduler = mode == 0 ? nullptr : mode == 1 ? &zero : &parallel;
        EffekseerRuntimeTestRig rig {"Particles/Generations.efk", payload, true, scheduler};
        vector<unique_ptr<ParticleRuntimeSystem>> systems;

        for (int32_t seed : {977, 977, 123, 241}) {
            auto system = rig.CreateSystem();
            system->Setup(MakeEffekseerIdentitySetup());
            system->Respawn(seed);
            systems.emplace_back(std::move(system));
        }

        size_t state = 0;
        size_t step = 0;
        bool parent_expired_with_children = false;
        bool colors_changed = false;
        bool positions_changed = false;
        vector<ParticleCpuTests::CapturedDraw> previous;

        // Exact seconds, independent of GameTimer and machine speed: staggered child births, zero delta,
        // parent expiry, surviving children, and finally expiry of the complete effect
        for (float32_t delta : {1.0f / 60.0f, 2.0f / 60.0f, 0.0f, 4.0f / 60.0f, 3.0f / 60.0f, 0.25f, 0.25f}) {
            CAPTURE(step, delta);
            vector<ParticleCpuTests::CapturedDraw> repeated_seed;
            float32_t first_x = 0.0f;

            for (size_t index = 0; index < systems.size(); index++) {
                CAPTURE(index);
                systems[index]->Update(delta);
                rig.ClearDraws();
                systems[index]->Draw();
                const auto& draws = rig.GetDraws();

                if (step < 5) {
                    REQUIRE(!draws.empty());
                    REQUIRE(!draws.front().Vertices.empty());
                }

                if (mode == 0) {
                    reference.emplace_back(draws);
                }
                else {
                    CheckEffekseerDrawsEqual(draws, reference[state]);
                }

                if (index == 0) {
                    repeated_seed = draws;
                    size_t red = 0;
                    size_t green = 0;

                    for (const auto& draw : draws) {
                        for (const auto& vertex : draw.Vertices) {
                            red += vertex.Color.comp.r > vertex.Color.comp.g;
                            green += vertex.Color.comp.g > vertex.Color.comp.r;
                        }
                    }

                    if (step == 0) {
                        CHECK(red == 128 * 4);
                    }

                    parent_expired_with_children = parent_expired_with_children || (red == 0 && green > 0);

                    if (!draws.empty()) {
                        first_x = draws.front().Vertices.front().PosX;
                    }

                    if (!previous.empty() && !draws.empty()) {
                        positions_changed = positions_changed || previous.front().Vertices.front().PosX != first_x;
                        colors_changed = colors_changed || previous.front().Vertices.front().Color != draws.front().Vertices.front().Color;

                        if (delta == 0.0f) {
                            CheckEffekseerDrawsEqual(draws, previous);
                        }
                    }

                    previous = draws;
                }
                else if (index == 1) {
                    CheckEffekseerDrawsEqual(draws, repeated_seed);
                }
                else if (step == 0) {
                    CHECK(draws.front().Vertices.front().PosX != first_x);
                }

                if (step == 6) {
                    CHECK(CountCpuVertices(draws) == 0);
                }

                state++;
            }

            step++;
        }

        CHECK(parent_expired_with_children);
        CHECK(positions_changed);
        CHECK(colors_changed);
        uint64_t workers = 0;

        for (const auto& system : systems) {
            workers += system->GetCpuUpdateDiagnostics().WorkerKernelCalls;
        }

        if (mode == 2) {
            INFO("Missing actual worker participation is incomplete execution evidence, separate from the generation and RNG oracle");
            CHECK(workers > 0);
        }
        else {
            CHECK(workers == 0);
        }
    }
}

class CountingEffekseerCpuExecutor final : public Effekseer::CpuUpdateExecutor
{
public:
    void Execute(size_t count, void* context, Job job) override
    {
        Calls++;

        for (size_t index = 0; index < count; index++) {
            UpdatedInstances += job(context, index, false);
        }
    }

    size_t Calls {};
    uint64_t UpdatedInstances {};
};

TEST_CASE("Effekseer CPU admission excludes mutable VM and external node work", "[particle][effekseer][particle-cpu-admission]")
{
    InitializeEffekseerMemory();
    auto manager = Effekseer::Manager::Create(16384);
    auto payload = ParticleTests::MakeModernRingEffect(64);
    auto effect = Effekseer::Effect::Create(manager, payload.data(), numeric_cast<int32_t>(payload.size()));
    REQUIRE(effect);
    CHECK(EffekseerParticleRuntimeSystem::IsCpuEffectSafe(effect.Get()));
    auto& implementation = static_cast<Effekseer::EffectImplemented&>(*effect.Get());
    implementation.GetDynamicEquation().emplace_back();
    CHECK(implementation.GetDynamicEquation().back().GetRunningPhase() == Effekseer::InternalScript::RunningPhaseType::Local);
    CHECK_FALSE(EffekseerParticleRuntimeSystem::IsCpuEffectSafe(effect.Get()));
    implementation.GetDynamicEquation().clear();
    REQUIRE(effect->GetRoot()->GetChildrenCount() > 0);
    auto& node = static_cast<Effekseer::EffectNodeImplemented&>(*effect->GetRoot()->GetChild(0));
    node.Collisions.IsSceneCollisionWithExternal = true;
    CHECK_FALSE(EffekseerParticleRuntimeSystem::IsCpuEffectSafe(effect.Get()));
    node.Collisions.IsSceneCollisionWithExternal = false;
    node.Sound.SoundType = Effekseer::ParameterSoundType_Use;
    CHECK_FALSE(EffekseerParticleRuntimeSystem::IsCpuEffectSafe(effect.Get()));
    node.Sound.SoundType = Effekseer::ParameterSoundType_None;
    CHECK(EffekseerParticleRuntimeSystem::IsCpuEffectSafe(effect.Get()));
}

TEST_CASE("Effekseer fresh callback and one useful chunk retain direct execution", "[particle][effekseer][particle-cpu-fallback]")
{
    InitializeEffekseerMemory();
    auto manager = Effekseer::Manager::Create(16384);
    auto payload = ParticleTests::MakeModernRingEffect(64);
    auto effect = Effekseer::Effect::Create(manager, payload.data(), numeric_cast<int32_t>(payload.size()));
    REQUIRE(effect);
    int32_t handle = manager->Play(effect, 0.0f, 0.0f, 0.0f);
    REQUIRE(handle >= 0);
    Effekseer::Matrix43 matrix;
    matrix.Indentity();
    Effekseer::CpuUpdateResult result;
    UpdateEffekseerParticleHandle(manager.Get(), handle, matrix, 0.0f, nullptr, result);
    UpdateEffekseerParticleHandle(manager.Get(), handle, matrix, 0.0f, nullptr, result);
    CountingEffekseerCpuExecutor executor;
    UpdateEffekseerParticleHandle(manager.Get(), handle, matrix, 1.0f / 60.0f, &executor, result);
    REQUIRE(executor.Calls > 0);
    CHECK(executor.UpdatedInstances > 0);
    size_t before_callback = executor.Calls;
    manager->SetCollisionCallback([](const Effekseer::Vector3D&, const Effekseer::Vector3D&, Effekseer::Vector3D&, Effekseer::Vector3D&) { return false; });
    UpdateEffekseerParticleHandle(manager.Get(), handle, matrix, 1.0f / 60.0f, &executor, result);
    CHECK(executor.Calls == before_callback);
    CHECK(result.OwnerKernelCalls > 0);
    CHECK(result.WorkerKernelCalls == 0);
    manager->SetCollisionCallback({});
    UpdateEffekseerParticleHandle(manager.Get(), handle, matrix, 1.0f / 60.0f, &executor, result);
    CHECK(executor.Calls > before_callback);

    auto small_payload = ParticleTests::MakeModernRingEffect(1);
    auto small_effect = Effekseer::Effect::Create(manager, small_payload.data(), numeric_cast<int32_t>(small_payload.size()));
    REQUIRE(small_effect);
    int32_t small_handle = manager->Play(small_effect, 0.0f, 0.0f, 0.0f);
    REQUIRE(small_handle >= 0);
    UpdateEffekseerParticleHandle(manager.Get(), small_handle, matrix, 0.0f, nullptr, result);
    UpdateEffekseerParticleHandle(manager.Get(), small_handle, matrix, 0.0f, nullptr, result);
    CountingEffekseerCpuExecutor small_executor;
    UpdateEffekseerParticleHandle(manager.Get(), small_handle, matrix, 1.0f / 60.0f, &small_executor, result);
    CHECK(small_executor.Calls == 0);
    CHECK(result.OwnerKernelCalls > 0);
    CHECK(result.WorkerKernelCalls == 0);
    CHECK(manager->Exists(handle));
}

class FailingEffekseerCpuExecutor final : public Effekseer::CpuUpdateExecutor
{
public:
    FailingEffekseerCpuExecutor(ptr<WorkScheduler> scheduler, ptr<Effekseer::Manager> manager, Effekseer::Handle handle, ptr<EffekseerCpuTimeSnapshot> snapshot) :
        _scheduler {scheduler},
        _manager {manager},
        _handle {handle},
        _snapshot {snapshot}
    {
    }

    // The raw context and function pointer are the synchronous vendored executor ABI, never retained past Execute
    void Execute(size_t count, void* context, Job job) override
    {
        FO_VERIFY_AND_THROW(count >= 2, "Effekseer fault fixture requires two useful chunks", count);
        auto owner = std::this_thread::get_id();
        std::promise<void> entered;
        auto entered_future = entered.get_future();
        std::promise<void> release;
        auto release_future = release.get_future();

        _scheduler->RunBatch("effekseer-fault-fixture", 2, 1, [&](size_t index) {
            if (std::this_thread::get_id() != owner) {
                auto mark_exit = scope_exit([this]() noexcept { WorkerExited.store(true); });

                {
                    auto signal_entry = scope_exit([&entered]() noexcept { entered.set_value(); });
                    WorkerInstances = job(context, index, true);
                }

                release_future.wait();
                return;
            }

            auto release_worker = scope_exit([&release]() noexcept { release.set_value(); });
            OwnerInstances = job(context, index, false);
            entered_future.wait();
            WorkerWasPending = !WorkerExited.load();
            _snapshot->Times.clear();
            _manager->DrawHandle(_handle, Effekseer::Manager::DrawParameter {});
            std::rethrow_exception(ExpectedFailure);
        });
    }

    uint8_t IdentityToken {};
    std::exception_ptr ExpectedFailure {std::make_exception_ptr(EffekseerCpuFixtureException {&IdentityToken})};
    uint32_t WorkerInstances {};
    uint32_t OwnerInstances {};
    std::atomic<bool> WorkerExited {};
    bool WorkerWasPending {};

private:
    ptr<WorkScheduler> _scheduler;
    ptr<Effekseer::Manager> _manager;
    Effekseer::Handle _handle;
    ptr<EffekseerCpuTimeSnapshot> _snapshot;
};

TEST_CASE("Effekseer owner lifecycle drains partial chunk work and retires only the failed handle", "[particle][effekseer][particle-cpu-fault]")
{
    InitializeEffekseerMemory();
    WorkScheduler scheduler {"effekseer-fault", 1};
    auto manager = Effekseer::Manager::Create(16384);
    REQUIRE(manager != nullptr);
    auto snapshot = Effekseer::MakeRefPtr<EffekseerCpuTimeSnapshot>();
    manager->SetRingRenderer(snapshot);
    auto payload = ParticleTests::MakeModernRingEffect(64);
    auto effect = Effekseer::Effect::Create(manager, payload.data(), numeric_cast<int32_t>(payload.size()));
    REQUIRE(effect != nullptr);
    int32_t initial_budget = manager->GetRestInstancesCount();
    int32_t unrelated = manager->Play(effect, 0.0f, 0.0f, 0.0f);
    REQUIRE(unrelated >= 0);
    Effekseer::Matrix43 matrix;
    matrix.Indentity();
    Effekseer::CpuUpdateResult result;
    UpdateEffekseerParticleHandle(manager.Get(), unrelated, matrix, 0.0f, nullptr, result);
    int32_t unrelated_instances = manager->GetInstanceCount(unrelated);
    int32_t unrelated_budget = manager->GetRestInstancesCount();
    REQUIRE(unrelated_instances > 0);
    int32_t affected = manager->Play(effect, 0.0f, 0.0f, 0.0f);
    REQUIRE(affected >= 0);
    UpdateEffekseerParticleHandle(manager.Get(), affected, matrix, 0.0f, nullptr, result);
    UpdateEffekseerParticleHandle(manager.Get(), affected, matrix, 0.0f, nullptr, result);
    int32_t before_invalid_budget = manager->GetRestInstancesCount();
    int32_t before_invalid_handle = affected;
    auto invalid_matrix = matrix;
    invalid_matrix.Value[3][0] = 100.0f;
    result = {7, 11, 13};

    for (float32_t delta : {-1.0f, std::numeric_limits<float32_t>::quiet_NaN()}) {
        CHECK_THROWS(UpdateEffekseerParticleHandle(manager.Get(), affected, invalid_matrix, delta, nullptr, result));
        CHECK(affected == before_invalid_handle);
        CHECK(manager->GetRestInstancesCount() == before_invalid_budget);
        CHECK(manager->GetMatrix(affected).Value[3][0] == 0.0f);
        CHECK(result.OwnerKernelCalls == 7);
        CHECK(result.WorkerKernelCalls == 11);
        CHECK(result.UpdatedInstances == 13);
    }

    manager->DrawHandle(affected, Effekseer::Manager::DrawParameter {});
    REQUIRE(snapshot->Times.size() == 64);
    CHECK(std::all_of(snapshot->Times.begin(), snapshot->Times.end(), [](float32_t time) { return time == 0.0f; }));
    FailingEffekseerCpuExecutor executor {&scheduler, manager.Get(), affected, snapshot.Get()};
    result = {};
    bool caught = false;

    try {
        UpdateEffekseerParticleHandle(manager.Get(), affected, matrix, 0.25f, &executor, result);
    }
    catch (const EffekseerCpuFixtureException& exception) {
        caught = true;
        CHECK(exception.Identity == &executor.IdentityToken);
        CHECK(string_view {exception.what()} == "Effekseer partial CPU fixture failure");
        CHECK(executor.WorkerExited.load());
    }
    catch (const std::exception& exception) {
        FAIL_CHECK(exception.what());
    }

    CHECK(caught);
    CHECK(executor.WorkerInstances > 0);
    CHECK(executor.OwnerInstances > 0);
    CHECK(executor.WorkerWasPending);
    CHECK(std::count(snapshot->Times.begin(), snapshot->Times.end(), 0.25f) == executor.WorkerInstances + executor.OwnerInstances);
    CHECK(std::count(snapshot->Times.begin(), snapshot->Times.end(), 0.0f) > 0);
    CHECK(affected == -1);
    CHECK_FALSE(static_cast<Effekseer::ManagerImplemented&>(*manager.Get()).IsUpdateInProgress());
    CHECK(result.OwnerKernelCalls == 0);
    CHECK(result.WorkerKernelCalls == 0);
    CHECK(result.UpdatedInstances == 0);
    CHECK(manager->Exists(unrelated));
    CHECK(manager->GetInstanceCount(unrelated) == unrelated_instances);
    CHECK(manager->GetRestInstancesCount() == unrelated_budget);

    // The direct RED scaffold never invokes the executor; clean its still-live handle after observing the failure
    if (affected >= 0) {
        manager->StopEffect(affected);
    }
    manager->StopEffect(unrelated);

    for (size_t frame = 0; frame < 3; frame++) {
        manager->BeginUpdate();
        manager->EndUpdate();
    }

    CHECK(manager->GetRestInstancesCount() == initial_budget);
    size_t recovered_jobs = 0;
    scheduler.RunBatch("effekseer-fault-recovery", 1, 1, [&](size_t) { recovered_jobs++; });
    CHECK(recovered_jobs == 1);
}

TEST_CASE("Effekseer owner lifecycle retires its handle after BeginUpdate fails", "[particle][effekseer][particle-cpu-fault]")
{
    InitializeEffekseerMemory();
    auto manager = Effekseer::Manager::Create(16384);
    REQUIRE(manager != nullptr);
    auto payload = ParticleTests::MakeModernRingEffect(64);
    auto effect = Effekseer::Effect::Create(manager, payload.data(), numeric_cast<int32_t>(payload.size()));
    REQUIRE(effect != nullptr);
    int32_t initial_budget = manager->GetRestInstancesCount();
    Effekseer::Matrix43 matrix;
    matrix.Indentity();
    Effekseer::CpuUpdateResult result;
    int32_t unrelated = manager->Play(effect, 0.0f, 0.0f, 0.0f);
    REQUIRE(unrelated >= 0);
    UpdateEffekseerParticleHandle(manager.Get(), unrelated, matrix, 0.0f, nullptr, result);
    int32_t unrelated_instances = manager->GetInstanceCount(unrelated);
    int32_t unrelated_budget = manager->GetRestInstancesCount();
    int32_t affected = manager->Play(effect, 0.0f, 0.0f, 0.0f);
    REQUIRE(affected >= 0);
    UpdateEffekseerParticleHandle(manager.Get(), affected, matrix, 0.0f, nullptr, result);
    int32_t removing = manager->Play(effect, 0.0f, 0.0f, 0.0f);
    REQUIRE(removing >= 0);
    manager->SetRemovingCallback(removing, ThrowFromEffekseerRemoval);
    manager->StopEffect(removing);
    result = {};
    CHECK_THROWS_WITH(UpdateEffekseerParticleHandle(manager.Get(), affected, matrix, 0.25f, nullptr, result), "Effekseer removal fixture failure");
    CHECK_FALSE(static_cast<Effekseer::ManagerImplemented&>(*manager.Get()).IsUpdateInProgress());
    CHECK(affected == -1);
    CHECK_FALSE(manager->Exists(removing));
    CHECK(manager->Exists(unrelated));
    CHECK(manager->GetInstanceCount(unrelated) == unrelated_instances);
    CHECK(manager->GetRestInstancesCount() == unrelated_budget);
    CHECK(result.OwnerKernelCalls == 0);
    CHECK(result.WorkerKernelCalls == 0);
    CHECK(result.UpdatedInstances == 0);

    if (affected >= 0) {
        manager->StopEffect(affected);
    }
    manager->StopEffect(unrelated);

    for (size_t frame = 0; frame < 3; frame++) {
        manager->BeginUpdate();
        manager->EndUpdate();
    }

    CHECK(manager->GetRestInstancesCount() == initial_budget);
}

TEST_CASE("Effekseer BeginUpdate releases its transaction after a removal callback fails", "[particle][effekseer][particle-cpu-begin-failure]")
{
    InitializeEffekseerMemory();
    auto manager = Effekseer::Manager::Create(16384);
    REQUIRE(manager != nullptr);
    auto& implementation = static_cast<Effekseer::ManagerImplemented&>(*manager.Get());
    auto payload = ParticleTests::MakeModernRingEffect(64);
    auto effect = Effekseer::Effect::Create(manager, payload.data(), numeric_cast<int32_t>(payload.size()));
    REQUIRE(effect != nullptr);
    int32_t initial_budget = manager->GetRestInstancesCount();
    int32_t unrelated = manager->Play(effect, 0.0f, 0.0f, 0.0f);
    REQUIRE(unrelated >= 0);
    manager->BeginUpdate();
    manager->UpdateHandle(unrelated, 0.0f);
    manager->EndUpdate();
    int32_t unrelated_instances = manager->GetInstanceCount(unrelated);
    int32_t unrelated_budget = manager->GetRestInstancesCount();
    REQUIRE(unrelated_instances > 0);

    int32_t affected = manager->Play(effect, 0.0f, 0.0f, 0.0f);
    REQUIRE(affected >= 0);
    manager->BeginUpdate();
    manager->UpdateHandle(affected, 0.0f);
    manager->EndUpdate();
    REQUIRE(manager->GetInstanceCount(affected) > 0);
    manager->SetRemovingCallback(affected, ThrowFromEffekseerRemoval);
    manager->StopEffect(affected);
    CHECK_THROWS_WITH(manager->BeginUpdate(), "Effekseer removal fixture failure");
    CHECK_FALSE(implementation.IsUpdateInProgress());

    // Keep the old broken implementation safe to test: this repair is skipped once BeginUpdate unwinds itself
    if (implementation.IsUpdateInProgress()) {
        manager->EndUpdate();
    }

    for (size_t frame = 0; frame < 3; frame++) {
        manager->BeginUpdate();
        CHECK(implementation.IsUpdateInProgress());
        manager->UpdateHandle(unrelated, 0.0f);
        manager->EndUpdate();
        CHECK_FALSE(implementation.IsUpdateInProgress());
    }

    CHECK_FALSE(manager->Exists(affected));
    CHECK(manager->Exists(unrelated));
    CHECK(manager->GetInstanceCount(unrelated) == unrelated_instances);
    CHECK(manager->GetRestInstancesCount() == unrelated_budget);
    manager->StopEffect(unrelated);

    for (size_t frame = 0; frame < 3; frame++) {
        manager->BeginUpdate();
        manager->EndUpdate();
    }

    CHECK(manager->GetRestInstancesCount() == initial_budget);
}

TEST_CASE("Effekseer chunk initialization baseline", "[particle][effekseer][.cpu-baseline]")
{
    EffekseerRuntimeTestRig rig {EffekseerRingFixturePath, ParticleTests::MakeModernRingEffect(128)};
    auto system = rig.CreateSystem();
    system->Setup(MakeEffekseerIdentitySetup());
    system->Respawn(977);

    for (float32_t delta : {0.0f, 0.0625f, 0.125f, 0.25f, 0.03125f, 0.5f}) {
        system->Update(delta);
        rig.ClearDraws();
        system->Draw();
        size_t vertices = 0;
        size_t indices = 0;

        for (const auto& draw : rig.GetDraws()) {
            vertices += draw.Vertices.size();
            indices += draw.Indices.size();
        }

        logging::write("EFFEKSEERBASE delta={} active={} draws={} vertices={} indices={}", delta, system->IsActive(), rig.GetDraws().size(), vertices, indices);
        REQUIRE(rig.GetDraws().size() == 1);
        CHECK(vertices == 16384);
        CHECK(indices == 24576);

        if (!rig.GetDraws().empty() && !rig.GetDraws().front().Vertices.empty()) {
            const auto& vertex = rig.GetDraws().front().Vertices.front();
            logging::write("EFFEKSEERSTATE first=({},{},{})", vertex.PosX, vertex.PosY, vertex.PosZ);
            CHECK(vertex.PosX == Catch::Approx(3.372399f));
            CHECK(vertex.PosY == Catch::Approx(-6.815235f));
            CHECK(vertex.PosZ == Catch::Approx(-1.1981936f));
        }
    }

    CHECK(system->IsActive());
}

// A diagnostic census, never a normative assertion: it measures whatever corpus the working tree holds, and it draws
// what it accepts because a node's renderer parameters only arrive at draw time
TEST_CASE("Effekseer capability census", "[.census]")
{
    std::filesystem::path corpus {"Baking/Visual/Particles"};

    if (!std::filesystem::is_directory(corpus)) {
        WARN("baked particle corpus is absent");
        return;
    }

    static constexpr int32_t census_seed {977};
    static constexpr int32_t census_frames {4};
    static constexpr float32_t census_frame_delta {1.0f / 30.0f};

    // The mesh loads through the runtime's own loader, so the payloads must be reachable exactly as in a resource
    // pack, or the census measures a missing file instead of the renderer
    map<string, vector<uint8_t>> dependencies {};

    for (const auto& entry : std::filesystem::recursive_directory_iterator(corpus)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".efkmodel") {
            continue;
        }

        auto file {std::ifstream {entry.path(), std::ios::binary}};
        string relative {static_cast<string&&>(strex(fs::path_to_string(std::filesystem::relative(entry.path(), corpus))).normalize_path_slashes())};
        dependencies.emplace(strex("Particles/{}", relative), vector<uint8_t> {std::istreambuf_iterator<char> {file}, std::istreambuf_iterator<char> {}});
    }

    size_t walked {0};
    size_t accepted {0};
    size_t drawn {0};
    size_t retired_while_drawing {0};

    for (const auto& entry : std::filesystem::recursive_directory_iterator(corpus)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".efk") {
            continue;
        }

        string relative_path {static_cast<string&&>(strex(fs::path_to_string(std::filesystem::relative(entry.path(), corpus))).normalize_path_slashes())};
        vector<uint8_t> data {};

        {
            auto file {std::ifstream {entry.path(), std::ios::binary}};
            data.assign(std::istreambuf_iterator<char> {file}, std::istreambuf_iterator<char> {});
        }

        // The rig appends its own mandatory bounds trailer, so hand it the bare payload
        EffekseerBoundsTrailer trailer {ReadEffekseerBoundsTrailer(data)};
        data.resize(trailer.PayloadSize);

        auto decoded = Effekseer::Effect::Create(Effekseer::Setting::Create(), data.data(), numeric_cast<int32_t>(data.size()));
        REQUIRE(decoded != nullptr);
        const auto& implementation = static_cast<const Effekseer::EffectImplemented&>(*decoded.Get());
        size_t local_equations = 0;
        size_t global_equations = 0;

        for (const auto& equation : implementation.GetDynamicEquation()) {
            if (equation.GetRunningPhase() == Effekseer::InternalScript::RunningPhaseType::Local) {
                local_equations++;
            }
            else {
                global_equations++;
            }
        }

        size_t nodes = 0;
        int32_t maximum_generation = 0;
        size_t external_collisions = 0;
        size_t file_model_spawns = 0;
        size_t other_model_spawns = 0;
        auto visit = [&](auto&& self, const Effekseer::EffectNode& node) -> void {
            const auto& implementation_node = static_cast<const Effekseer::EffectNodeImplemented&>(node);
            nodes++;
            maximum_generation = std::max(maximum_generation, node.GetGeneration());
            external_collisions += implementation_node.Collisions.IsSceneCollisionWithExternal;

            if (implementation_node.GenerationLocation.type == Effekseer::ParameterGenerationLocation::TYPE_MODEL) {
                if (implementation_node.GenerationLocation.model.Reference == Effekseer::ModelReferenceType::File) {
                    file_model_spawns++;
                }
                else {
                    other_model_spawns++;
                }
            }

            for (int32_t index = 0; index < node.GetChildrenCount(); index++) {
                self(self, *node.GetChild(index));
            }
        };
        visit(visit, *decoded->GetRoot());
        logging::write("EFFEKSEERDECODED path=Particles/{} nodes={} maximumGeneration={} localEquations={} globalEquations={} externalCollisions={} fileModelSpawns={} otherModelSpawns={}", relative_path, nodes, maximum_generation, local_equations, global_equations, external_collisions, file_model_spawns, other_model_spawns);

        EffekseerRuntimeTestRig rig {strex("Particles/{}", relative_path), std::move(data), dependencies};
        walked++;
        unique_nptr<ParticleRuntimeSystem> created {rig.TryCreateSystem()};

        if (!created) {
            continue;
        }

        accepted++;
        logging::write("CENSUSPASS\tParticles/{}", relative_path);

        // Play it for a few frames so the node renderers run: a rejection that only a real draw can reach retires the
        // handle, which the runtime reports as the system going inactive
        unique_ptr<ParticleRuntimeSystem> system {created.take_not_null()};
        system->Setup(MakeEffekseerIdentitySetup());
        system->Respawn(census_seed);

        for (int32_t frame {0}; frame < census_frames && system->IsActive(); frame++) {
            system->Update(census_frame_delta);
            system->Draw();
        }

        if (system->IsActive()) {
            drawn++;
        }
        else {
            retired_while_drawing++;
            logging::write("CENSUSRETIRED\tParticles/{}", relative_path);
        }
    }

    logging::write("CENSUSDONE\twalked={}\taccepted={}\tdrewToCompletion={}\tretiredWhileDrawing={}", walked, accepted, drawn, retired_while_drawing);
    CHECK(walked != 0);
}

#endif

#if FO_EFFEKSEER_PARTICLES

// The compiler writes a distinct section per authored value type, so these cases walk the type switches directly
// with a caller-supplied node body, one node per type compiled as a whole project
static auto MakeEffekseerNodeBodyProject(string_view node_body) -> string
{
    return strex(R"EFFEKSEER(<?xml version="1.0" encoding="utf-8"?>
<EffekseerProject>
  <Root>
    <Name>Root</Name>
    <Children>
      <Node>
        <CommonValues>
          <MaxGeneration>
            <Value>1</Value>
          </MaxGeneration>
          <Life>
            <Center>30</Center>
            <Max>30</Max>
            <Min>30</Min>
          </Life>
          <Generation>
            <GenerationTime>
              <Center>1</Center>
              <Max>1</Max>
              <Min>1</Min>
            </GenerationTime>
          </Generation>
        </CommonValues>
        <RendererCommonValues>
          <AlphaBlend>2</AlphaBlend>
        </RendererCommonValues>
{}
        <Name>NodeBody</Name>
        <Children />
      </Node>
    </Children>
  </Root>
  <Dynamic>
    <Inputs>
      <DynamicInput>
        <Input>0</Input>
      </DynamicInput>
      <DynamicInput>
        <Input>0</Input>
      </DynamicInput>
      <DynamicInput>
        <Input>0</Input>
      </DynamicInput>
      <DynamicInput>
        <Input>0</Input>
      </DynamicInput>
    </Inputs>
    <Equations />
  </Dynamic>
  <ProceduralModel>
    <ProceduralModels />
  </ProceduralModel>
  <ToolVersion>1.80.5</ToolVersion>
  <Version>3</Version>
  <StartFrame>0</StartFrame>
  <EndFrame>60</EndFrame>
  <IsLoop>False</IsLoop>
</EffekseerProject>
)EFFEKSEER",
        node_body)
        .str();
}

static auto CompileEffekseerNodeBody(string_view node_body) -> EffekseerCompilerOutput
{
    string project {MakeEffekseerNodeBodyProject(node_body)};
    return CompileEffekseerProject("Particles/EffekseerTests/NodeBody.efkproj", {reinterpret_cast<const uint8_t*>(project.data()), project.size()});
}

static auto MakeEffekseerTypeSweepProject(string_view location_values, string_view rotation_values, string_view scaling_values) -> string
{
    return strex(R"EFFEKSEER(<?xml version="1.0" encoding="utf-8"?>
<EffekseerProject>
  <Root>
    <Name>Root</Name>
    <Children>
      <Node>
        <CommonValues>
          <MaxGeneration>
            <Value>1</Value>
          </MaxGeneration>
          <Life>
            <Center>30</Center>
            <Max>30</Max>
            <Min>30</Min>
          </Life>
          <Generation>
            <GenerationTime>
              <Center>1</Center>
              <Max>1</Max>
              <Min>1</Min>
            </GenerationTime>
          </Generation>
        </CommonValues>
{}
{}
{}
        <RendererCommonValues>
          <AlphaBlend>2</AlphaBlend>
        </RendererCommonValues>
        <DrawingValues>
          <Type>2</Type>
          <Sprite />
        </DrawingValues>
        <Name>TypeSweep</Name>
        <Children />
      </Node>
    </Children>
  </Root>
  <Dynamic>
    <Inputs>
      <DynamicInput>
        <Input>0</Input>
      </DynamicInput>
      <DynamicInput>
        <Input>0</Input>
      </DynamicInput>
      <DynamicInput>
        <Input>0</Input>
      </DynamicInput>
      <DynamicInput>
        <Input>0</Input>
      </DynamicInput>
    </Inputs>
    <Equations />
  </Dynamic>
  <ProceduralModel>
    <ProceduralModels />
  </ProceduralModel>
  <ToolVersion>1.80.5</ToolVersion>
  <Version>3</Version>
  <StartFrame>0</StartFrame>
  <EndFrame>60</EndFrame>
  <IsLoop>False</IsLoop>
</EffekseerProject>
)EFFEKSEER",
        location_values, rotation_values, scaling_values)
        .str();
}

static auto CompileEffekseerTypeSweep(string_view location_values, string_view rotation_values, string_view scaling_values) -> EffekseerCompilerOutput
{
    string project {MakeEffekseerTypeSweepProject(location_values, rotation_values, scaling_values)};
    return CompileEffekseerProject("Particles/EffekseerTests/TypeSweep.efkproj", {reinterpret_cast<const uint8_t*>(project.data()), project.size()});
}

TEST_CASE("Effekseer compiler writes every authored location type", "[particle][effekseer-compiler]")
{
    vector<string> location_variants {
        "<LocationValues><Type>0</Type><Fixed><Location><X>1</X><Y>2</Y><Z>3</Z></Location></Fixed></LocationValues>",
        "<LocationValues><Type>1</Type><PVA><Location><X><Center>1</Center><Max>2</Max><Min>0</Min></X></Location></PVA></LocationValues>",
        "<LocationValues><Type>2</Type><Easing><End><Y><Center>4</Center><Max>4</Max><Min>4</Min></Y></End></Easing></LocationValues>",
        "<LocationValues><Type>3</Type><LocationFCurve><FCurve /></LocationFCurve></LocationValues>",
        "<LocationValues><Type>5</Type><ViewOffset><Distance><Center>3</Center><Max>3</Max><Min>3</Min></Distance></ViewOffset></LocationValues>",
    };

    for (const string& location : location_variants) {
        INFO(location);
        EffekseerCompilerOutput compiled {CompileEffekseerTypeSweep(location, "", "")};
        CHECK_FALSE(compiled.Binary.empty());
    }

    // An unknown type is rejected rather than silently written as garbage
    CHECK_THROWS_AS(CompileEffekseerTypeSweep("<LocationValues><Type>99</Type></LocationValues>", "", ""), EffekseerCompilerException);
}

TEST_CASE("Effekseer compiler writes every authored rotation and scale type", "[particle][effekseer-compiler]")
{
    for (int32_t type {0}; type <= 7; type++) {
        string rotation {strex("<RotationValues><Type>{}</Type></RotationValues>", type).str()};
        INFO(rotation);
        EffekseerCompilerOutput compiled {CompileEffekseerTypeSweep("", rotation, "")};
        CHECK_FALSE(compiled.Binary.empty());
    }

    for (int32_t type {0}; type <= 6; type++) {
        string scaling {strex("<ScalingValues><Type>{}</Type></ScalingValues>", type).str()};
        INFO(scaling);
        EffekseerCompilerOutput compiled {CompileEffekseerTypeSweep("", "", scaling)};
        CHECK_FALSE(compiled.Binary.empty());
    }

    CHECK_THROWS_AS(CompileEffekseerTypeSweep("", "<RotationValues><Type>99</Type></RotationValues>", ""), EffekseerCompilerException);
    CHECK_THROWS_AS(CompileEffekseerTypeSweep("", "", "<ScalingValues><Type>99</Type></ScalingValues>"), EffekseerCompilerException);
}

TEST_CASE("EffekseerCompilerWritesOptionalNodeSections", "[effekseer-compiler]")
{
    SECTION("RingRendererShapesAndColours")
    {
        // Renderer type 4 is the ring. Its shape, per-ring locations and per-ring colours are all selected by
        // plain integers on the Ring node, with the payload in sibling <Name>_Fixed / _Random / _Easing nodes
        for (int32_t shape_type : {0, 1, 2, 3}) {
            string body {strex(R"(        <DrawingValues>
          <Type>4</Type>
          <Ring>
            <RingShape>
              <Type>{}</Type>
              <Crescent>
                <StartingFade>0</StartingFade>
                <EndingFade>0</EndingFade>
                <StartingAngle>0</StartingAngle>
                <StartingAngle_Fixed>0</StartingAngle_Fixed>
                <EndingAngle>1</EndingAngle>
                <EndingAngle_Random><Max>360</Max><Min>0</Min></EndingAngle_Random>
              </Crescent>
            </RingShape>
            <VertexCount>8</VertexCount>
            <ViewingAngle>0</ViewingAngle>
            <ViewingAngle_Fixed>360</ViewingAngle_Fixed>
            <OuterColor>0</OuterColor>
            <OuterColor_Fixed><R>255</R><G>255</G><B>255</B><A>255</A></OuterColor_Fixed>
            <CenterColor>1</CenterColor>
            <CenterColor_Random><R><Max>255</Max><Min>0</Min></R><G><Max>255</Max><Min>0</Min></G><B><Max>255</Max><Min>0</Min></B><A><Max>255</Max><Min>0</Min></A></CenterColor_Random>
            <InnerColor>2</InnerColor>
            <InnerColor_Easing><Start><Max><R>255</R><G>255</G><B>255</B><A>255</A></Max><Min><R>0</R><G>0</G><B>0</B><A>0</A></Min></Start><End><Max><R>255</R><G>255</G><B>255</B><A>255</A></Max><Min><R>0</R><G>0</G><B>0</B><A>0</A></Min></End></InnerColor_Easing>
          </Ring>
        </DrawingValues>)",
                shape_type)
                    .str()};

            INFO(body);
            EffekseerCompilerOutput compiled {CompileEffekseerNodeBody(body)};
            CHECK_FALSE(compiled.Binary.empty());
        }
    }

    SECTION("RibbonAndTrackRenderers")
    {
        // Renderer types 3 and 6 are the ribbon and the track. Their colour selectors are plain integers on
        // the renderer node, not nested colour blocks, so the defaults are enough to run both writers
        for (int32_t renderer_type : {3, 6}) {
            string body {strex(R"(        <DrawingValues>
          <Type>{}</Type>
          <Ribbon>
            <ViewpointDependent>false</ViewpointDependent>
            <ColorAll>0</ColorAll>
            <ColorAll_Fixed><R>255</R><G>255</G><B>255</B><A>255</A></ColorAll_Fixed>
          </Ribbon>
          <Track>
            <TrackSizeFor>0</TrackSizeFor>
            <TrackSizeFor_Fixed>1</TrackSizeFor_Fixed>
            <SplineDivision>2</SplineDivision>
          </Track>
        </DrawingValues>)",
                renderer_type)
                    .str()};

            INFO(body);
            EffekseerCompilerOutput compiled {CompileEffekseerNodeBody(body)};
            CHECK_FALSE(compiled.Binary.empty());
        }

        // The ribbon colour selector also has random and easing variants
        for (int32_t color_all : {1, 2}) {
            string body {strex(R"(        <DrawingValues>
          <Type>3</Type>
          <Ribbon>
            <ColorAll>{}</ColorAll>
            <ColorAll_Random><R><Max>255</Max><Min>0</Min></R><G><Max>255</Max><Min>0</Min></G><B><Max>255</Max><Min>0</Min></B><A><Max>255</Max><Min>0</Min></A></ColorAll_Random>
          </Ribbon>
        </DrawingValues>)",
                color_all)
                    .str()};

            INFO(body);
            CHECK_FALSE(CompileEffekseerNodeBody(body).Binary.empty());
        }

        CHECK_THROWS_AS(CompileEffekseerNodeBody("        <DrawingValues>\n          <Type>9</Type>\n        </DrawingValues>"), EffekseerCompilerException);
    }

    SECTION("EveryStandardColourType")
    {
        // 0 fixed, 1 random, 2 easing, 3 f-curve, 4 gradient
        string curve_colour {R"(        <DrawingValues>
          <Type>2</Type>
          <Sprite />
          <ColorAll>
              <Type>3</Type>
              <FCurve>
                <FCurve>
                  <Timeline>0</Timeline>
                  <Keys>
                    <R><StartType>0</StartType><EndType>0</EndType><OffsetMax>0</OffsetMax><OffsetMin>0</OffsetMin><Keys>
                      <Key><Frame>0</Frame><Value>0</Value><LeftX>0</LeftX><LeftY>0</LeftY><RightX>1</RightX><RightY>0</RightY><InterpolationType>1</InterpolationType></Key>
                      <Key><Frame>30</Frame><Value>255</Value><LeftX>29</LeftX><LeftY>255</LeftY><RightX>31</RightX><RightY>255</RightY><InterpolationType>1</InterpolationType></Key>
                    </Keys></R>
                    <G><StartType>0</StartType><EndType>0</EndType><Keys>
                      <Key><Frame>0</Frame><Value>128</Value><InterpolationType>0</InterpolationType></Key>
                    </Keys></G>
                    <B><StartType>0</StartType><EndType>0</EndType><Keys /></B>
                    <A><StartType>0</StartType><EndType>0</EndType><Keys>
                      <Key><Frame>0</Frame><Value>255</Value><InterpolationType>2</InterpolationType></Key>
                      <Key><Frame>60</Frame><Value>0</Value><InterpolationType>2</InterpolationType></Key>
                    </Keys></A>
                  </Keys>
                </FCurve>
              </FCurve>
          </ColorAll>
        </DrawingValues>)"};
        CHECK_FALSE(CompileEffekseerNodeBody(curve_colour).Binary.empty());

        string easing_colour {R"(        <DrawingValues>
          <Type>2</Type>
          <Sprite />
          <ColorAll><Type>2</Type><Easing><Start><Max><R>255</R><G>255</G><B>255</B><A>255</A></Max><Min><R>0</R><G>0</G><B>0</B><A>0</A></Min></Start><End><Max><R>255</R><G>255</G><B>255</B><A>255</A></Max><Min><R>0</R><G>0</G><B>0</B><A>0</A></Min></End></Easing></ColorAll>
        </DrawingValues>)"};
        CHECK_FALSE(CompileEffekseerNodeBody(easing_colour).Binary.empty());

        string gradient_colour {R"(        <DrawingValues>
          <Type>2</Type>
          <Sprite />
          <ColorAll>
              <Type>4</Type>
              <Gradient>
                <ColorMarkers>
                  <ColorMarker><Position>0</Position><ColorR>1</ColorR><ColorG>0</ColorG><ColorB>0</ColorB><Intensity>1</Intensity></ColorMarker>
                  <ColorMarker><Position>1</Position><ColorR>0</ColorR><ColorG>0</ColorG><ColorB>1</ColorB><Intensity>1</Intensity></ColorMarker>
                </ColorMarkers>
                <AlphaMarkers>
                  <AlphaMarker><Position>0</Position><Alpha>1</Alpha></AlphaMarker>
                </AlphaMarkers>
              </Gradient>
          </ColorAll>
        </DrawingValues>)"};
        CHECK_FALSE(CompileEffekseerNodeBody(gradient_colour).Binary.empty());

        CHECK_THROWS_AS(CompileEffekseerNodeBody(R"(        <DrawingValues>
          <Type>2</Type>
          <Sprite />
          <ColorAll><Type>9</Type></ColorAll>
        </DrawingValues>)"),
            EffekseerCompilerException);
    }

    SECTION("CurveDrivenLocationSamplesTheCurveSolver")
    {
        // Location type 3 is the f-curve, which is the only path that runs the cubic curve solver
        string body {R"(        <DrawingValues>
          <Type>2</Type>
          <Sprite />
        </DrawingValues>
        <LocationValues>
          <Type>3</Type>
          <LocationFCurve>
            <FCurve>
              <Timeline>0</Timeline>
              <Keys>
                <X><StartType>0</StartType><EndType>0</EndType><OffsetMax>0</OffsetMax><OffsetMin>0</OffsetMin><Keys>
                  <Key><Frame>0</Frame><Value>0</Value><LeftX>-1</LeftX><LeftY>0</LeftY><RightX>5</RightX><RightY>2</RightY><InterpolationType>1</InterpolationType></Key>
                  <Key><Frame>30</Frame><Value>10</Value><LeftX>25</LeftX><LeftY>8</LeftY><RightX>35</RightX><RightY>12</RightY><InterpolationType>1</InterpolationType></Key>
                  <Key><Frame>60</Frame><Value>0</Value><LeftX>55</LeftX><LeftY>2</LeftY><RightX>65</RightX><RightY>0</RightY><InterpolationType>1</InterpolationType></Key>
                </Keys></X>
                <Y><StartType>1</StartType><EndType>1</EndType><Keys>
                  <Key><Frame>0</Frame><Value>0</Value><InterpolationType>0</InterpolationType></Key>
                  <Key><Frame>60</Frame><Value>5</Value><InterpolationType>0</InterpolationType></Key>
                </Keys></Y>
                <Z><StartType>2</StartType><EndType>2</EndType><Keys>
                  <Key><Frame>0</Frame><Value>1</Value><InterpolationType>2</InterpolationType></Key>
                </Keys></Z>
              </Keys>
            </FCurve>
          </LocationFCurve>
        </LocationValues>)"};
        CHECK_FALSE(CompileEffekseerNodeBody(body).Binary.empty());

        // Type 5 is the view-offset variant, and an unknown type must be rejected
        CHECK_FALSE(CompileEffekseerNodeBody(R"(        <DrawingValues>
          <Type>2</Type>
          <Sprite />
        </DrawingValues>
        <LocationValues>
          <Type>5</Type>
          <ViewOffset><Distance><Max>5</Max><Min>1</Min></Distance></ViewOffset>
        </LocationValues>)")
                .Binary.empty());
    }

    SECTION("AbsoluteLocationFields")
    {
        // The location-abs section carries the external force fields
        for (int32_t field_type : {0, 1, 2}) {
            string body {strex(R"(        <DrawingValues>
          <Type>2</Type>
          <Sprite />
        </DrawingValues>
        <LocationAbsValues>
          <Type>{}</Type>
          <Position><X>0</X><Y>0</Y><Z>0</Z></Position>
          <Rotation><X>0</X><Y>0</Y><Z>0</Z></Rotation>
        </LocationAbsValues>)",
                field_type)
                    .str()};

            INFO(body);
            CHECK_FALSE(CompileEffekseerNodeBody(body).Binary.empty());
        }
    }

    SECTION("KillRuleShapes")
    {
        // 0 none, 1 box, 2 plane, 3 sphere - each writes a different payload
        for (int32_t rule_type : {0, 1, 2, 3}) {
            string body {strex(R"(        <DrawingValues>
          <Type>2</Type>
          <Sprite />
        </DrawingValues>
        <KillRulesValues>
          <Type>{}</Type>
          <BoxCenter><X>0</X><Y>0</Y><Z>0</Z></BoxCenter>
          <BoxSize><X>2</X><Y>2</Y><Z>2</Z></BoxSize>
          <PlaneAxis>2</PlaneAxis>
          <PlaneOffset>3</PlaneOffset>
          <SphereCenter><X>0</X><Y>0</Y><Z>0</Z></SphereCenter>
          <SphereRadius>4</SphereRadius>
        </KillRulesValues>)",
                rule_type)
                    .str()};

            INFO(body);
            EffekseerCompilerOutput compiled {CompileEffekseerNodeBody(body)};
            CHECK_FALSE(compiled.Binary.empty());
        }

        // An out-of-range plane axis has no normal to write, so it must be rejected
        CHECK_THROWS_AS(CompileEffekseerNodeBody(R"(        <DrawingValues>
          <Type>2</Type>
          <Sprite />
        </DrawingValues>
        <KillRulesValues>
          <Type>2</Type>
          <PlaneAxis>9</PlaneAxis>
        </KillRulesValues>)"),
            EffekseerCompilerException);
    }

    SECTION("RotationAndScaleEasingAndCurves")
    {
        // The easing and f-curve variants of rotation and scale are separate writers from the fixed ones
        string rotation_easing {R"(        <DrawingValues>
          <Type>2</Type>
          <Sprite />
        </DrawingValues>
        <RotationValues>
          <Type>2</Type>
          <Easing>
            <Start><Max><X>0</X><Y>0</Y><Z>0</Z></Max><Min><X>0</X><Y>0</Y><Z>0</Z></Min></Start>
            <End><Max><X>360</X><Y>360</Y><Z>360</Z></Max><Min><X>0</X><Y>0</Y><Z>0</Z></Min></End>
          </Easing>
        </RotationValues>)"};
        CHECK_FALSE(CompileEffekseerNodeBody(rotation_easing).Binary.empty());

        string scale_easing {R"(        <DrawingValues>
          <Type>2</Type>
          <Sprite />
        </DrawingValues>
        <ScalingValues>
          <Type>2</Type>
          <Easing>
            <Start><Max><X>1</X><Y>1</Y><Z>1</Z></Max><Min><X>1</X><Y>1</Y><Z>1</Z></Min></Start>
            <End><Max><X>2</X><Y>2</Y><Z>2</Z></Max><Min><X>2</X><Y>2</Y><Z>2</Z></Min></End>
          </Easing>
        </ScalingValues>)"};
        CHECK_FALSE(CompileEffekseerNodeBody(scale_easing).Binary.empty());

        string location_easing {R"(        <DrawingValues>
          <Type>2</Type>
          <Sprite />
        </DrawingValues>
        <LocationValues>
          <Type>2</Type>
          <Easing>
            <Start><Max><X>0</X><Y>0</Y><Z>0</Z></Max><Min><X>0</X><Y>0</Y><Z>0</Z></Min></Start>
            <End><Max><X>5</X><Y>5</Y><Z>5</Z></Max><Min><X>0</X><Y>0</Y><Z>0</Z></Min></End>
          </Easing>
        </LocationValues>)"};
        CHECK_FALSE(CompileEffekseerNodeBody(location_easing).Binary.empty());
    }

    SECTION("DepthAndTextureSections")
    {
        // Depth ordering and the texture UV modes are written for every node
        for (int32_t uv_type : {0, 1, 2, 3}) {
            string body {strex(R"(        <DrawingValues>
          <Type>2</Type>
          <Sprite />
          <TextureUVType>
            <Type>{}</Type>
            <Strech><Start>0</Start><End>1</End></Strech>
            <Tile><FrameLength>1</FrameLength><FrameCountX>1</FrameCountX><FrameCountY>1</FrameCountY><LoopType>0</LoopType></Tile>
            <Animation><FrameLength>1</FrameLength><FrameCountX>1</FrameCountX><FrameCountY>1</FrameCountY><LoopType>0</LoopType><StartSheet><Max>0</Max><Min>0</Min></StartSheet></Animation>
            <Scroll><Speed><Max><X>0</X><Y>0</Y></Max><Min><X>0</X><Y>0</Y></Min></Speed></Scroll>
            <FCurve><Start><X /><Y /></Start><Size><X /><Y /></Size></FCurve>
          </TextureUVType>
        </DrawingValues>
        <DepthValues>
          <DepthOffset>1</DepthOffset>
          <ZSort>1</ZSort>
          <DrawingPriority>2</DrawingPriority>
        </DepthValues>)",
                uv_type)
                    .str()};

            INFO(body);
            CHECK_FALSE(CompileEffekseerNodeBody(body).Binary.empty());
        }
    }

    SECTION("SoundSectionIsWrittenWhenEnabled")
    {
        for (int32_t sound_type : {0, 1}) {
            string body {strex(R"(        <DrawingValues>
          <Type>2</Type>
          <Sprite />
        </DrawingValues>
        <SoundValues>
          <Type>{}</Type>
          <Sound>
            <Wave>NoSuchWave.wav</Wave>
            <Volume><Max>1</Max><Min>1</Min></Volume>
            <Pitch><Max>0</Max><Min>0</Min></Pitch>
            <PanType>0</PanType>
            <Pan><Max>0</Max><Min>0</Min></Pan>
            <Distance>10</Distance>
            <Delay><Max>0</Max><Min>0</Min></Delay>
          </Sound>
        </SoundValues>)",
                sound_type)
                    .str()};

            INFO(body);
            EffekseerCompilerOutput compiled {CompileEffekseerNodeBody(body)};
            CHECK_FALSE(compiled.Binary.empty());
        }
    }

    SECTION("SpriteColourTypes")
    {
        // Fixed, random and gradient colours each take their own writer
        string fixed_colour {R"(        <DrawingValues>
          <Type>2</Type>
          <Sprite />
          <ColorAll><Type>0</Type><Fixed><R>10</R><G>20</G><B>30</B><A>255</A></Fixed></ColorAll>
        </DrawingValues>)"};
        CHECK_FALSE(CompileEffekseerNodeBody(fixed_colour).Binary.empty());

        string random_colour {R"(        <DrawingValues>
          <Type>2</Type>
          <Sprite />
          <ColorAll><Type>1</Type><Random><R><Max>255</Max><Min>0</Min></R><G><Max>255</Max><Min>0</Min></G><B><Max>255</Max><Min>0</Min></B><A><Max>255</Max><Min>0</Min></A></Random></ColorAll>
        </DrawingValues>)"};
        CHECK_FALSE(CompileEffekseerNodeBody(random_colour).Binary.empty());
    }
}

static auto MakeModelTrailFixture(int32_t life, int32_t count, float32_t interval, string_view location = "<X>0</X><Y>0</Y><Z>0</Z>", int32_t binding = 1, string_view node_values = {}) -> unique_ptr<EffekseerRuntimeTestRig>
{
    string project {strex(R"EFFEKSEER(<?xml version="1.0" encoding="utf-8"?>
<EffekseerProject>
  <Root><Name>Root</Name><Children><Node>
    <CommonValues>
      <MaxGeneration><Value>{}</Value></MaxGeneration>
      <Life><Max>{}</Max><Min>{}</Min></Life>
      <Generation><GenerationTime><Max>{}</Max><Min>{}</Min></GenerationTime></Generation>
      <LocationEffectType>{}</LocationEffectType>
      <RotationEffectType>{}</RotationEffectType>
      <ScaleEffectType>{}</ScaleEffectType>
    </CommonValues>
    <LocationValues><Type>0</Type><Fixed><Location>{}</Location></Fixed></LocationValues>
    <RendererCommonValues><AlphaBlend>1</AlphaBlend></RendererCommonValues>
    <DrawingValues><Type>2</Type><Sprite>
      <Billboard>2</Billboard><Position>1</Position>
      <Position_Fixed_LL><X>-0.25</X><Y>-0.25</Y></Position_Fixed_LL>
      <Position_Fixed_LR><X>0.25</X><Y>-0.25</Y></Position_Fixed_LR>
      <Position_Fixed_UL><X>-0.25</X><Y>0.25</Y></Position_Fixed_UL>
      <Position_Fixed_UR><X>0.25</X><Y>0.25</Y></Position_Fixed_UR>
    </Sprite></DrawingValues>
    <Name>ModelTrail</Name><Children />
  </Node></Children></Root>
  <ToolVersion>1.80.5</ToolVersion><Version>3</Version>
  <StartFrame>0</StartFrame><EndFrame>60</EndFrame><IsLoop>False</IsLoop>
</EffekseerProject>
)EFFEKSEER",
        count, life, life, interval, interval, binding, binding, binding, location)
            .str()};

    if (!node_values.empty()) {
        size_t drawing_position {project.find("<DrawingValues>")};
        REQUIRE(drawing_position != string::npos);
        project.insert(drawing_position, node_values);
    }

    EffekseerCompilerOutput compiled {CompileEffekseerProject("Particles/EffekseerTests/ModelTrail.efkproj", {reinterpret_cast<const uint8_t*>(project.data()), project.size()})};

    return safe_alloc::make_unique<EffekseerRuntimeTestRig>("Particles/EffekseerTests/ModelTrail.efk", std::move(compiled.Binary));
}

static auto DrawModelTrail(EffekseerRuntimeTestRig& rig, ParticleRuntimeSystem& system) -> vector<CapturedEffekseerDraw>
{
    rig.ClearDraws();
    system.Draw();

    return rig.GetDraws();
}

static void CheckLiveBoundsContainDraws(const ParticleBounds3D& bounds, const vector<CapturedEffekseerDraw>& draws)
{
    REQUIRE(!draws.empty());

    for (const CapturedEffekseerDraw& draw : draws) {
        for (const Vertex2D& vertex : draw.Vertices) {
            CHECK(vertex.PosX >= bounds.PositionMin.x - bounds.BillboardRadius - 0.001f);
            CHECK(vertex.PosX <= bounds.PositionMax.x + bounds.BillboardRadius + 0.001f);
            CHECK(vertex.PosY >= bounds.PositionMin.y - bounds.BillboardRadius - 0.001f);
            CHECK(vertex.PosY <= bounds.PositionMax.y + bounds.BillboardRadius + 0.001f);
            CHECK(vertex.PosZ >= bounds.PositionMin.z - bounds.BillboardRadius - 0.001f);
            CHECK(vertex.PosZ <= bounds.PositionMax.z + bounds.BillboardRadius + 0.001f);
        }
    }
}

TEST_CASE("Effekseer model placement accepts facing hints without rotating the bone pose twice", "[particle][effekseer-runtime][model-particle-integration]")
{
    for (float32_t facing : {0.0f, 60.0f, 120.0f, 180.0f, 240.0f, 300.0f}) {
        for (float32_t scale : {1.0f, 2.0f}) {
            CAPTURE(facing, scale);

            unique_ptr<EffekseerRuntimeTestRig> rig {MakeModelTrailFixture(30, 1, 1.0f, "<X>2</X><Y>3</Y><Z>4</Z>")};
            unique_ptr<ParticleRuntimeSystem> system {rig->CreateSystem()};
            ParticleRuntimeSetup setup {MakeEffekseerIdentitySetup()};
            setup.World = glm::translate(mat44 {1.0f}, vec3 {7.0f, 11.0f, 13.0f}) * glm::rotate(mat44 {1.0f}, 90.0f * DEG_TO_RAD_FLOAT, vec3 {0.0f, 1.0f, 0.0f});
            setup.PositionOffset = {0.25f, 0.5f, 0.75f};
            setup.LookDirectionAngle = facing;
            setup.Scale = scale;
            system->Setup(setup);
            system->Respawn(541);

            REQUIRE(system->IsActive());

            system->Update(1.0f / 60.0f);
            vector<CapturedEffekseerDraw> draws {DrawModelTrail(*rig, *system)};
            REQUIRE(draws.size() == 1);
            REQUIRE(draws.front().Vertices.size() == 4);

            vec3 center {};

            for (const Vertex2D& vertex : draws.front().Vertices) {
                center += vec3 {vertex.PosX, vertex.PosY, vertex.PosZ} / 4.0f;
            }

            vec3 expected {scale == 1.0f ? vec3 {11.75f, 14.5f, 10.75f} : vec3 {15.75f, 17.5f, 8.75f}};
            CHECK(center.x == Catch::Approx(expected.x).margin(0.001f));
            CHECK(center.y == Catch::Approx(expected.y).margin(0.001f));
            CHECK(center.z == Catch::Approx(expected.z).margin(0.001f));
        }
    }
}

TEST_CASE("Effekseer model bounds include old world particles and release their expired envelope", "[particle][effekseer-runtime][model-particle-integration]")
{
    unique_ptr<EffekseerRuntimeTestRig> rig {MakeModelTrailFixture(6, 2, 4.0f)};
    unique_ptr<ParticleRuntimeSystem> system {rig->CreateSystem()};
    ParticleRuntimeSetup setup {MakeEffekseerIdentitySetup()};
    setup.Scale = 4.0f;
    system->Setup(setup);
    system->Respawn(541);
    system->Update(1.0f / 60.0f);
    vector<CapturedEffekseerDraw> first {DrawModelTrail(*rig, *system)};
    REQUIRE(first.size() == 1);
    REQUIRE(first.front().Vertices.size() == 4);

    setup.World = glm::translate(mat44 {1.0f}, vec3 {100.0f, 0.0f, 0.0f});
    setup.Scale = 0.25f;
    system->Setup(setup);
    system->Update(4.0f / 60.0f);
    vector<CapturedEffekseerDraw> both {DrawModelTrail(*rig, *system)};
    REQUIRE(both.size() == 1);
    REQUIRE(both.front().Vertices.size() == 8);

    bool near_origin {false};
    bool near_moved {false};

    for (const Vertex2D& vertex : both.front().Vertices) {
        near_origin |= std::abs(vertex.PosX) < 2.0f;
        near_moved |= std::abs(vertex.PosX - 100.0f) < 2.0f;
    }

    REQUIRE(near_origin);
    REQUIRE(near_moved);

    rig->ClearDraws();
    optional<ParticleBounds3D> live {system->GetLiveBounds()};
    REQUIRE(live);
    CHECK(rig->GetDraws().empty());

    CheckLiveBoundsContainDraws(*live, both);

    CHECK(live->BillboardRadius >= 1.4f);
    CHECK(live->BillboardRadius < 2.1f);

    system->Update(3.0f / 60.0f);
    vector<CapturedEffekseerDraw> last {DrawModelTrail(*rig, *system)};
    REQUIRE(last.size() == 1);
    REQUIRE(last.front().Vertices.size() == 4);

    live = system->GetLiveBounds();

    REQUIRE(live);
    CHECK(live->PositionMin.x - live->BillboardRadius > 50.0f);

    for (int32_t frame {0}; frame < 20; frame++) {
        system->Update(1.0f / 60.0f);
    }

    CHECK_FALSE(system->GetLiveBounds());
}

TEST_CASE("Effekseer atlas rebases move each live particle once without advancing generation", "[particle][effekseer-runtime][model-particle-integration]")
{
    unique_ptr<EffekseerRuntimeTestRig> rig {MakeModelTrailFixture(30, 2, 4.0f)};
    unique_ptr<ParticleRuntimeSystem> system {rig->CreateSystem()};
    ParticleRuntimeSetup setup {MakeEffekseerIdentitySetup()};
    system->Setup(setup);
    system->Respawn(541);
    system->Update(1.0f / 60.0f);
    vec3 total {};

    for (vec3 delta : {vec3 {10.0f, 20.0f, 30.0f}, vec3 {-3.0f, 4.0f, 7.0f}, vec3 {1.0f, -2.0f, 3.0f}, vec3 {-1.0f, 2.0f, -3.0f}}) {
        total += delta;
        system->RebaseWorldParticles(delta);
        setup.World = glm::translate(mat44 {1.0f}, total);
        system->Setup(setup);
        system->RefreshRenderTransform();
        vector<CapturedEffekseerDraw> draws {DrawModelTrail(*rig, *system)};
        REQUIRE(draws.size() == 1);
        REQUIRE(draws.front().Vertices.size() == 4);

        vec3 center {};

        for (const Vertex2D& vertex : draws.front().Vertices) {
            center += vec3 {vertex.PosX, vertex.PosY, vertex.PosZ} / 4.0f;
        }

        CHECK(center.x == Catch::Approx(total.x).margin(0.001f));
        CHECK(center.y == Catch::Approx(total.y).margin(0.001f));
        CHECK(center.z == Catch::Approx(total.z).margin(0.001f));

        optional<ParticleBounds3D> live {system->GetLiveBounds()};
        REQUIRE(live);

        CheckLiveBoundsContainDraws(*live, draws);
        system->Setup(setup);
        system->RefreshRenderTransform();
        CheckEffekseerDrawsEqual(draws, DrawModelTrail(*rig, *system));
    }

    system->Respawn(541);
    system->Update(1.0f / 60.0f);
    vector<CapturedEffekseerDraw> restarted {DrawModelTrail(*rig, *system)};
    REQUIRE(restarted.size() == 1);
    REQUIRE(restarted.front().Vertices.size() == 4);

    vec3 center {};

    for (const Vertex2D& vertex : restarted.front().Vertices) {
        center += vec3 {vertex.PosX, vertex.PosY, vertex.PosZ} / 4.0f;
    }

    CHECK(center.x == Catch::Approx(total.x).margin(0.001f));
    CHECK(center.y == Catch::Approx(total.y).margin(0.001f));
    CHECK(center.z == Catch::Approx(total.z).margin(0.001f));
}

static auto DrawModelTrailCenter(EffekseerRuntimeTestRig& rig, ParticleRuntimeSystem& system) -> vec3
{
    vector<CapturedEffekseerDraw> draws {DrawModelTrail(rig, system)};
    REQUIRE(draws.size() == 1);
    REQUIRE(draws.front().Vertices.size() == 4);

    vec3 center {};

    for (const Vertex2D& vertex : draws.front().Vertices) {
        center += vec3 {vertex.PosX, vertex.PosY, vertex.PosZ} / 4.0f;
    }

    return center;
}

static void CheckVec3Near(const vec3& actual, const vec3& expected)
{
    CHECK(actual.x == Catch::Approx(expected.x).margin(0.001f));
    CHECK(actual.y == Catch::Approx(expected.y).margin(0.001f));
    CHECK(actual.z == Catch::Approx(expected.z).margin(0.001f));
}

TEST_CASE("Effekseer external velocity drifts world particles and keeps their offset", "[particle][effekseer-runtime][particle-wind]")
{
    unique_ptr<EffekseerRuntimeTestRig> rig {MakeModelTrailFixture(120, 1, 1.0f)};
    unique_ptr<ParticleRuntimeSystem> system {rig->CreateSystem()};
    system->Setup(MakeEffekseerIdentitySetup());
    system->Respawn(541);
    system->Update(1.0f / 60.0f);
    vec3 born {DrawModelTrailCenter(*rig, *system)};

    system->SetExternalVelocity(vec3 {6.0f, -3.0f, 1.5f});

    for (int32_t frame {0}; frame < 30; frame++) {
        system->Update(1.0f / 60.0f);
    }

    CheckVec3Near(DrawModelTrailCenter(*rig, *system), born + vec3 {3.0f, -1.5f, 0.75f});

    // Calm air stops the drift without pulling particles back to where they were born
    system->SetExternalVelocity(vec3 {});

    for (int32_t frame {0}; frame < 10; frame++) {
        system->Update(1.0f / 60.0f);
    }

    CheckVec3Near(DrawModelTrailCenter(*rig, *system), born + vec3 {3.0f, -1.5f, 0.75f});

    // A zero-time refresh redraws the same placement
    system->RefreshRenderTransform();

    CheckVec3Near(DrawModelTrailCenter(*rig, *system), born + vec3 {3.0f, -1.5f, 0.75f});

    // The velocity belongs to the system, so a restarted effect drifts as well
    system->SetExternalVelocity(vec3 {6.0f, 0.0f, 0.0f});
    system->Respawn(541);
    system->Update(1.0f / 60.0f);
    vec3 reborn {DrawModelTrailCenter(*rig, *system)};

    for (int32_t frame {0}; frame < 10; frame++) {
        system->Update(1.0f / 60.0f);
    }

    CheckVec3Near(DrawModelTrailCenter(*rig, *system), reborn + vec3 {1.0f, 0.0f, 0.0f});
    CHECK_THROWS(system->SetExternalVelocity(vec3 {std::numeric_limits<float32_t>::quiet_NaN(), 0.0f, 0.0f}));
}

TEST_CASE("Effekseer external velocity leaves particles bound to their emitter in place", "[particle][effekseer-runtime][particle-wind]")
{
    unique_ptr<EffekseerRuntimeTestRig> rig {MakeModelTrailFixture(120, 1, 1.0f, "<X>0</X><Y>0</Y><Z>0</Z>", 2)};
    unique_ptr<ParticleRuntimeSystem> system {rig->CreateSystem()};
    system->Setup(MakeEffekseerIdentitySetup());
    system->Respawn(541);
    system->Update(1.0f / 60.0f);
    vec3 born {DrawModelTrailCenter(*rig, *system)};

    system->SetExternalVelocity(vec3 {6.0f, 0.0f, 0.0f});

    for (int32_t frame {0}; frame < 30; frame++) {
        system->Update(1.0f / 60.0f);
    }

    CheckVec3Near(DrawModelTrailCenter(*rig, *system), born);
}

TEST_CASE("Particle wind drifts only listed effects by their response through the placement mapping", "[particle][effekseer-runtime][particle-wind]")
{
    unique_ptr<EffekseerRuntimeTestRig> rig_owner {MakeModelTrailFixture(120, 1, 1.0f)};
    EffekseerRuntimeTestRig& rig {*rig_owner};

    auto drift_after_half_second {[&rig](const mat44& wind_transform) -> vec3 {
        optional<ParticleSystem> system {rig.CreateManagedSystem()};
        REQUIRE(system);

        system->SetWindTransform(wind_transform);
        system->Setup(mat44 {1.0f}, mat44 {1.0f}, {}, 0.0f, {});
        system->Respawn(541);
        system->Update(std::chrono::milliseconds {16});
        vec3 born {DrawModelTrailCenter(rig, *system->GetRuntimeSystem())};

        for (int32_t frame {0}; frame < 30; frame++) {
            system->Update(timespan {std::chrono::nanoseconds {16666667}});
        }

        return DrawModelTrailCenter(rig, *system->GetRuntimeSystem()) - born;
    }};

    rig.GetParticleManager()->SetWind(vec3 {4.0f, 0.0f, -2.0f});

    // Unlisted effects ignore the wind
    CheckVec3Near(drift_after_half_second(mat44 {1.0f}), vec3 {});

    rig.SetParticleWindResponses({"Particles/EffekseerTests/ModelTrail.efk,0.5"});
    rig.GetParticleManager()->SetWind(vec3 {4.0f, 0.0f, -2.0f});

    CHECK(rig.GetParticleManager()->GetWindResponse("Particles/EffekseerTests/ModelTrail.efk") == Catch::Approx(0.5f));
    CheckVec3Near(drift_after_half_second(mat44 {1.0f}), vec3 {1.0f, 0.0f, -0.5f});
    CheckVec3Near(drift_after_half_second(glm::scale(mat44 {1.0f}, vec3 {2.0f, 2.0f, 2.0f})), vec3 {2.0f, 0.0f, -1.0f});

    CHECK_THROWS(rig.GetParticleManager()->SetWind(vec3 {0.0f, std::numeric_limits<float32_t>::infinity(), 0.0f}));
    CHECK(rig.GetParticleManager()->GetWind() == vec3 {4.0f, 0.0f, -2.0f});

    for (string_view entry : {"Particles/EffekseerTests/ModelTrail.efk", "Particles/EffekseerTests/ModelTrail.efk,fast", "Particles/EffekseerTests/ModelTrail.efk,-1", ",1", "Particles/EffekseerTests/ModelTrail.efk,1,2"}) {
        CAPTURE(entry);
        CHECK_THROWS(rig.SetParticleWindResponses({string {entry}}));
    }

    CHECK_THROWS(rig.SetParticleWindResponses({"Particles/EffekseerTests/ModelTrail.efk,1", "Particles/EffekseerTests/ModelTrail.efk,2"}));
}

TEST_CASE("Effekseer live bounds preserve a valid static envelope and shared draw renderers", "[particle][effekseer-runtime][model-particle-integration]")
{
    unique_ptr<EffekseerRuntimeTestRig> rig {MakeModelTrailFixture(30, 1, 1.0f)};
    unique_ptr<ParticleRuntimeSystem> first {rig->CreateSystem()};
    unique_ptr<ParticleRuntimeSystem> second {rig->CreateSystem()};
    ParticleRuntimeSetup setup {MakeEffekseerIdentitySetup()};
    setup.World = glm::translate(mat44 {1.0f}, vec3 {3.0f, 4.0f, 5.0f});
    setup.Scale = 2.0f;
    first->Setup(setup);
    first->Respawn(541);
    first->Update(1.0f / 60.0f);
    setup.World = glm::translate(mat44 {1.0f}, vec3 {100.0f, 0.0f, 0.0f});
    second->Setup(setup);
    second->Respawn(542);
    second->Update(1.0f / 60.0f);
    vector<CapturedEffekseerDraw> second_before {DrawModelTrail(*rig, *second)};
    REQUIRE(!second_before.empty());

    rig->ClearDraws();
    optional<ParticleBounds3D> live {first->GetLiveBounds()};
    REQUIRE(live);
    CHECK(live->PositionMin == vec3 {1.0f, 2.0f, 3.0f});
    CHECK(live->PositionMax == vec3 {5.0f, 6.0f, 7.0f});
    CHECK(live->BillboardRadius == Catch::Approx(1.0f));

    optional<ParticleBounds3D> baked {first->GetBakedBounds()};
    REQUIRE(baked);
    CHECK(baked->PositionMin == vec3 {-1.0f, -1.0f, -1.0f});
    CHECK(baked->PositionMax == vec3 {1.0f, 1.0f, 1.0f});
    CHECK(baked->BillboardRadius == Catch::Approx(0.5f));
    CHECK(rig->GetDraws().empty());

    CheckEffekseerDrawsEqual(second_before, DrawModelTrail(*rig, *second));
}

TEST_CASE("Effekseer rejects nonfinite hints and ignores invalid rebases without mutation", "[particle][effekseer-runtime][model-particle-integration]")
{
    for (float32_t hint : {std::numeric_limits<float32_t>::quiet_NaN(), std::numeric_limits<float32_t>::infinity()}) {
        unique_ptr<EffekseerRuntimeTestRig> rig {MakeModelTrailFixture(30, 1, 1.0f)};
        unique_ptr<ParticleRuntimeSystem> system {rig->CreateSystem()};
        ParticleRuntimeSetup setup {MakeEffekseerIdentitySetup()};
        setup.LookDirectionAngle = hint;
        system->Setup(setup);
        system->Respawn(541);

        CHECK_FALSE(system->IsActive());
    }

    unique_ptr<EffekseerRuntimeTestRig> rig {MakeModelTrailFixture(30, 2, 4.0f)};
    unique_ptr<ParticleRuntimeSystem> system {rig->CreateSystem()};
    system->Setup(MakeEffekseerIdentitySetup());
    system->Respawn(541);
    system->Update(1.0f / 60.0f);
    vector<CapturedEffekseerDraw> before {DrawModelTrail(*rig, *system)};
    REQUIRE(before.size() == 1);
    REQUIRE(before.front().Vertices.size() == 4);

    for (vec3 delta : {vec3 {std::numeric_limits<float32_t>::quiet_NaN(), 0.0f, 0.0f}, vec3 {0.0f, std::numeric_limits<float32_t>::infinity(), 0.0f}}) {
        system->RebaseWorldParticles(delta);
        system->RefreshRenderTransform();

        REQUIRE(system->IsActive());

        CheckEffekseerDrawsEqual(before, DrawModelTrail(*rig, *system));
    }
}

TEST_CASE("Effekseer bounds queries do not acquire a distortion scene background", "[particle][effekseer-runtime][model-particle-integration]")
{
    unique_ptr<EffekseerRuntimeTestRig> rig {MakeDistortionFixtureRig(1.0f, 1)};
    rig->SetSceneBackgroundMode(TestSceneBackgroundMode::Unavailable);
    unique_ptr<ParticleRuntimeSystem> system {rig->CreateSystem()};
    system->Setup(MakeEffekseerIdentitySetup());
    system->Respawn(541);
    system->Update(1.0f / 60.0f);
    optional<ParticleBounds3D> live {system->GetLiveBounds()};
    REQUIRE(live);
    REQUIRE(system->IsActive());
    CHECK(rig->GetDraws().empty());

    live = system->GetLiveBounds();

    REQUIRE(live);

    rig->SetSceneBackgroundMode(TestSceneBackgroundMode::Available);
    vector<CapturedEffekseerDraw> draws {DrawModelTrail(*rig, *system)};
    REQUIRE(!draws.empty());
    CHECK(draws.front().HasBackgroundTexture);
}

TEST_CASE("Effekseer live bounds measure each supported renderer family", "[particle][effekseer-runtime][model-particle-integration]")
{
    for (int32_t type : {2, 3, 4, 5, 6}) {
        CAPTURE(type);

        string drawing {};

        switch (type) {
        case 2:
            drawing = "<Type>2</Type><Sprite />";
            break;
        case 3:
            drawing = "<Type>3</Type><Ribbon><ViewpointDependent>False</ViewpointDependent></Ribbon>";
            break;
        case 4:
            drawing = "<Type>4</Type><Ring><Billboard>2</Billboard><VertexCount>16</VertexCount></Ring>";
            break;
        case 5:
            drawing = "<Type>5</Type><Model><Model>Model/Fixture.efkmodel</Model><Billboard>2</Billboard><Culling>2</Culling></Model>";
            break;
        case 6:
            drawing = "<Type>6</Type><TrailSmoothing>0</TrailSmoothing><Track />";
            break;
        }

        string project {strex(ParticleTests::StripProjectTemplate, drawing).str()};
        size_t drawing_position {project.find("<DrawingValues>")};

        REQUIRE(drawing_position != string::npos);

        project.insert(drawing_position, "<ScalingValues><Type>0</Type><Fixed><Scale><X>16</X><Y>16</Y><Z>16</Z></Scale></Fixed></ScalingValues>");
        EffekseerCompilerOutput compiled {CompileEffekseerProject("Particles/EffekseerTests/ShapeBounds.efkproj", {reinterpret_cast<const uint8_t*>(project.data()), project.size()})};
        map<string, vector<uint8_t>> dependencies {};
        dependencies.emplace("Particles/EffekseerTests/Model/Fixture.efkmodel", ParticleTests::MakeFixtureModelPayload());
        EffekseerRuntimeTestRig rig {"Particles/EffekseerTests/ShapeBounds.efk", std::move(compiled.Binary), dependencies};
        unique_ptr<ParticleRuntimeSystem> system {rig.CreateSystem()};
        ParticleRuntimeSetup setup {MakeEffekseerIdentitySetup()};
        setup.Scale = 0.25f;
        system->Setup(setup);
        system->Respawn(541);

        for (int32_t frame {0}; frame < 6; frame++) {
            system->Update(1.0f / 60.0f);
        }

        optional<ParticleBounds3D> live {system->GetLiveBounds()};
        REQUIRE(live);
        CHECK(rig.GetDraws().empty());

        vector<CapturedEffekseerDraw> draws {DrawModelTrail(rig, *system)};
        REQUIRE(!draws.empty());
        REQUIRE(!draws.front().Vertices.empty());

        CheckLiveBoundsContainDraws(*live, draws);

        CHECK(live->BillboardRadius > 1.0f);
    }
}

TEST_CASE("Effekseer bounds queries preserve future seeded generations", "[particle][effekseer-runtime][model-particle-integration]")
{
    EffekseerRuntimeTestRig queried_rig {};
    EffekseerRuntimeTestRig control_rig {};
    unique_ptr<ParticleRuntimeSystem> queried {queried_rig.CreateSystem()};
    unique_ptr<ParticleRuntimeSystem> control {control_rig.CreateSystem()};
    queried->Setup(MakeEffekseerIdentitySetup());
    control->Setup(MakeEffekseerIdentitySetup());
    queried->Respawn(173);
    control->Respawn(173);

    for (int32_t frame {0}; frame < 12; frame++) {
        queried->Update(1.0f / 60.0f);
        control->Update(1.0f / 60.0f);
        optional<ParticleBounds3D> first_query {queried->GetLiveBounds()};
        optional<ParticleBounds3D> second_query {queried->GetLiveBounds()};
        REQUIRE(first_query);
        REQUIRE(second_query);
        CHECK(queried_rig.GetDraws().empty());
    }

    vector<CapturedEffekseerDraw> queried_draws {DrawModelTrail(queried_rig, *queried)};
    vector<CapturedEffekseerDraw> control_draws {DrawModelTrail(control_rig, *control)};
    REQUIRE(!queried_draws.empty());

    CheckEffekseerDrawsEqual(queried_draws, control_draws);
}

static void ApplyEffekseerRefreshOrZero(ParticleRuntimeSystem& system, const ParticleRuntimeSetup& setup, bool use_refresh)
{
    system.Setup(setup);

    if (use_refresh) {
        system.RefreshRenderTransform();
    }
    else {
        system.Update(0.0f);
    }
}

static auto DrawAndCompareEffekseerPair(EffekseerRuntimeTestRig& queried_rig, EffekseerRuntimeTestRig& control_rig, ParticleRuntimeSystem& queried, ParticleRuntimeSystem& control) -> vector<CapturedEffekseerDraw>
{
    vector<CapturedEffekseerDraw> queried_draws {DrawModelTrail(queried_rig, queried)};
    vector<CapturedEffekseerDraw> control_draws {DrawModelTrail(control_rig, control)};
    REQUIRE(!queried_draws.empty());
    CheckEffekseerDrawsEqual(queried_draws, control_draws);
    return queried_draws;
}

TEST_CASE("Effekseer render refresh publishes exact projection without advancing age", "[particle][effekseer-runtime][effekseer-projection-contract]")
{
    unique_ptr<EffekseerRuntimeTestRig> rig {MakeModelTrailFixture(6, 4, 2.0f)};
    optional<ParticleSystem> system {rig->CreateManagedSystem()};
    REQUIRE(system);

    ParticleRuntimeSetup setup {MakeEffekseerIdentitySetup()};
    setup.TiltInProjection = true;
    system->Setup(setup.Projection, setup.World, setup.PositionOffset, setup.LookDirectionAngle, setup.ViewOffset, setup.TiltInProjection);
    REQUIRE(system->Respawn(733));
    system->Update(timespan {std::chrono::milliseconds {17}});

    timespan elapsed {system->GetElapsedTime()};
    optional<array<float32_t, 16>> previous_projection {};

    for (mat44 projection : {mat44 {1.0f}, glm::translate(mat44 {1.0f}, vec3 {12.0f, -4.0f, 7.0f}) * glm::scale(mat44 {1.0f}, vec3 {1.5f, 0.5f, 2.0f})}) {
        array<float32_t, 16> expected {};
        std::copy_n(glm::value_ptr(projection), expected.size(), expected.begin());

        system->Setup(projection, setup.World, setup.PositionOffset, setup.LookDirectionAngle, setup.ViewOffset, true);
        system->RefreshRenderTransform();
        rig->ClearDraws();
        system->Draw();

        const auto& draws {rig->GetDraws()};
        REQUIRE(!draws.empty());

        for (const CapturedEffekseerDraw& draw : draws) {
            REQUIRE(draw.Projection);
            CHECK(draw.Projection.value() == expected);

            if (previous_projection) {
                CHECK(draw.Projection.value() != previous_projection.value());
            }
        }

        CHECK(system->GetElapsedTime() == elapsed);
        previous_projection = expected;
    }
}

TEST_CASE("Effekseer unchanged repeated refresh preserves seeded draws and expiration", "[particle][effekseer-runtime][model-particle-integration][effekseer-refresh-contract]")
{
    unique_ptr<EffekseerRuntimeTestRig> queried_rig {MakeModelTrailFixture(6, 4, 2.0f)};
    unique_ptr<EffekseerRuntimeTestRig> control_rig {MakeModelTrailFixture(6, 4, 2.0f)};
    unique_ptr<ParticleRuntimeSystem> queried {queried_rig->CreateSystem()};
    unique_ptr<ParticleRuntimeSystem> control {control_rig->CreateSystem()};
    ParticleRuntimeSetup setup {MakeEffekseerIdentitySetup()};
    queried->Setup(setup);
    control->Setup(setup);
    queried->Respawn(901);
    control->Respawn(901);

    for (int32_t frame {0}; frame < 8; frame++) {
        queried->Update(1.0f / 60.0f);
        control->Update(1.0f / 60.0f);

        for (int32_t repeat {0}; repeat < 3; repeat++) {
            ApplyEffekseerRefreshOrZero(*queried, setup, true);
            ApplyEffekseerRefreshOrZero(*control, setup, false);
        }

        DrawAndCompareEffekseerPair(*queried_rig, *control_rig, *queried, *control);
    }

    bool both_went_inactive {false};

    for (int32_t frame {0}; frame < 30; frame++) {
        queried->Update(1.0f / 60.0f);
        control->Update(1.0f / 60.0f);
        queried->RefreshRenderTransform();
        control->Update(0.0f);
        CHECK(queried->IsActive() == control->IsActive());

        if (!queried->IsActive()) {
            both_went_inactive = true;
            break;
        }
    }

    REQUIRE(both_went_inactive);
    CHECK_FALSE(queried->IsActive());
    CHECK_FALSE(control->IsActive());

    // A clean flag retained across a new handle would skip the zero-time work these first-draw packets prove
    queried->Respawn(902);
    control->Respawn(902);
    ApplyEffekseerRefreshOrZero(*queried, setup, true);
    ApplyEffekseerRefreshOrZero(*control, setup, false);
    DrawAndCompareEffekseerPair(*queried_rig, *control_rig, *queried, *control);
}

TEST_CASE("Effekseer transform and rebase refresh match explicit-zero control packets", "[particle][effekseer-runtime][model-particle-integration][effekseer-refresh-contract]")
{
    unique_ptr<EffekseerRuntimeTestRig> queried_rig {MakeModelTrailFixture(6, 4, 2.0f, "<X>0</X><Y>0</Y><Z>0</Z>", 0)};
    unique_ptr<EffekseerRuntimeTestRig> control_rig {MakeModelTrailFixture(6, 4, 2.0f, "<X>0</X><Y>0</Y><Z>0</Z>", 0)};
    unique_ptr<ParticleRuntimeSystem> queried {queried_rig->CreateSystem()};
    unique_ptr<ParticleRuntimeSystem> control {control_rig->CreateSystem()};
    ParticleRuntimeSetup setup {MakeEffekseerIdentitySetup()};
    queried->Setup(setup);
    control->Setup(setup);
    queried->Respawn(733);
    control->Respawn(733);
    queried->Update(1.0f / 60.0f);
    control->Update(1.0f / 60.0f);

    setup.World = glm::translate(mat44 {1.0f}, vec3 {12.0f, -4.0f, 7.0f});
    ApplyEffekseerRefreshOrZero(*queried, setup, true);
    ApplyEffekseerRefreshOrZero(*control, setup, false);
    DrawAndCompareEffekseerPair(*queried_rig, *control_rig, *queried, *control);

    setup.Scale = 1.75f;
    ApplyEffekseerRefreshOrZero(*queried, setup, true);
    ApplyEffekseerRefreshOrZero(*control, setup, false);
    DrawAndCompareEffekseerPair(*queried_rig, *control_rig, *queried, *control);

    setup.PositionOffset = {0.5f, -0.25f, 0.75f};
    ApplyEffekseerRefreshOrZero(*queried, setup, true);
    ApplyEffekseerRefreshOrZero(*control, setup, false);
    DrawAndCompareEffekseerPair(*queried_rig, *control_rig, *queried, *control);

    setup.ViewOffset = {-1.5f, 0.5f, 0.25f};
    ApplyEffekseerRefreshOrZero(*queried, setup, true);
    ApplyEffekseerRefreshOrZero(*control, setup, false);
    DrawAndCompareEffekseerPair(*queried_rig, *control_rig, *queried, *control);

    // Projection matrix contents are not part of the captured packet; this stage only keeps the refresh path
    // equivalent when a camera-only field changes
    setup.Projection = glm::scale(mat44 {1.0f}, vec3 {1.5f, 0.5f, 2.0f});
    ApplyEffekseerRefreshOrZero(*queried, setup, true);
    ApplyEffekseerRefreshOrZero(*control, setup, false);
    DrawAndCompareEffekseerPair(*queried_rig, *control_rig, *queried, *control);

    setup.ViewOffset = {};
    setup.Projection = mat44 {1.0f};
    vec3 rebase_total {};

    for (vec3 delta : {vec3 {10.0f, 20.0f, 30.0f}, vec3 {-3.0f, 4.0f, 7.0f}, vec3 {1.0f, -2.0f, 3.0f}}) {
        rebase_total += delta;
        queried->RebaseWorldParticles(delta);
        control->RebaseWorldParticles(delta);
        setup.World = glm::translate(mat44 {1.0f}, rebase_total);
        ApplyEffekseerRefreshOrZero(*queried, setup, true);
        ApplyEffekseerRefreshOrZero(*control, setup, false);
        vector<CapturedEffekseerDraw> draws {DrawAndCompareEffekseerPair(*queried_rig, *control_rig, *queried, *control)};

        // Bounds and captured vertices use the same view space in this stage
        optional<ParticleBounds3D> live {queried->GetLiveBounds()};
        REQUIRE(live);
        CheckLiveBoundsContainDraws(*live, draws);

        ApplyEffekseerRefreshOrZero(*queried, setup, true);
        ApplyEffekseerRefreshOrZero(*control, setup, false);
        CheckEffekseerDrawsEqual(draws, DrawModelTrail(*queried_rig, *queried));
    }
}

TEST_CASE("Effekseer shared-manager identities track their own refresh controls", "[particle][effekseer-runtime][model-particle-integration][effekseer-refresh-contract]")
{
    unique_ptr<EffekseerRuntimeTestRig> queried_rig {MakeModelTrailFixture(6, 4, 2.0f)};
    unique_ptr<EffekseerRuntimeTestRig> control_rig {MakeModelTrailFixture(6, 4, 2.0f)};
    unique_nptr<ParticleRuntimeSystem> queried_first {queried_rig->CreateSystem()};
    unique_ptr<ParticleRuntimeSystem> queried_second {queried_rig->CreateSystem()};
    unique_nptr<ParticleRuntimeSystem> control_first {control_rig->CreateSystem()};
    unique_ptr<ParticleRuntimeSystem> control_second {control_rig->CreateSystem()};
    ParticleRuntimeSetup first_setup {MakeEffekseerIdentitySetup()};
    first_setup.World = glm::translate(mat44 {1.0f}, vec3 {3.0f, 0.0f, -2.0f});
    ParticleRuntimeSetup second_setup {MakeEffekseerIdentitySetup()};
    second_setup.World = glm::translate(mat44 {1.0f}, vec3 {40.0f, 5.0f, 8.0f});
    queried_first->Setup(first_setup);
    control_first->Setup(first_setup);
    queried_first->Respawn(541);
    control_first->Respawn(541);
    queried_second->Setup(second_setup);
    control_second->Setup(second_setup);
    queried_second->Respawn(542);
    control_second->Respawn(542);

    for (int32_t frame {0}; frame < 8; frame++) {
        bool first_turn {frame % 2 == 0};

        if (first_turn) {
            ApplyEffekseerRefreshOrZero(*queried_first, first_setup, true);
            ApplyEffekseerRefreshOrZero(*control_first, first_setup, false);
            ApplyEffekseerRefreshOrZero(*queried_second, second_setup, true);
            ApplyEffekseerRefreshOrZero(*control_second, second_setup, false);
        }
        else {
            ApplyEffekseerRefreshOrZero(*queried_second, second_setup, true);
            ApplyEffekseerRefreshOrZero(*control_second, second_setup, false);
            ApplyEffekseerRefreshOrZero(*queried_first, first_setup, true);
            ApplyEffekseerRefreshOrZero(*control_first, first_setup, false);
        }

        queried_first->Update(1.0f / 60.0f);
        control_first->Update(1.0f / 60.0f);
        queried_second->Update(1.0f / 60.0f);
        control_second->Update(1.0f / 60.0f);

        vector<CapturedEffekseerDraw> queried_first_draws {};
        vector<CapturedEffekseerDraw> queried_second_draws {};

        if (first_turn) {
            queried_first_draws = DrawAndCompareEffekseerPair(*queried_rig, *control_rig, *queried_first, *control_first);
            queried_second_draws = DrawAndCompareEffekseerPair(*queried_rig, *control_rig, *queried_second, *control_second);
        }
        else {
            queried_second_draws = DrawAndCompareEffekseerPair(*queried_rig, *control_rig, *queried_second, *control_second);
            queried_first_draws = DrawAndCompareEffekseerPair(*queried_rig, *control_rig, *queried_first, *control_first);
        }

        // Distinct world placements keep the two identities' packets apart on the shared manager
        REQUIRE(!queried_first_draws.front().Vertices.empty());
        REQUIRE(!queried_second_draws.front().Vertices.empty());
        CHECK(queried_first_draws.front().Vertices.front().PosX != queried_second_draws.front().Vertices.front().PosX);
    }

    queried_first.reset();
    control_first.reset();
    DrawAndCompareEffekseerPair(*queried_rig, *control_rig, *queried_second, *control_second);

    {
        unique_ptr<ParticleRuntimeSystem> pending {queried_rig->CreateSystem()};
        unique_ptr<ParticleRuntimeSystem> control_pending {control_rig->CreateSystem()};
        pending->Setup(first_setup);
        control_pending->Setup(first_setup);
        pending->Respawn(903);
        control_pending->Respawn(903);

        // A neighbour's refresh publishes the new root and its bounds before the handle's own first update
        queried_second->RefreshRenderTransform();
        control_second->Update(0.0f);
        optional<ParticleBounds3D> control_pending_bounds {control_pending->GetLiveBounds()};
        optional<ParticleBounds3D> pending_bounds {pending->GetLiveBounds()};
        REQUIRE(control_pending_bounds);
        REQUIRE(pending_bounds);
        CHECK(pending_bounds->PositionMin == control_pending_bounds->PositionMin);
        CHECK(pending_bounds->PositionMax == control_pending_bounds->PositionMax);
        CHECK(pending_bounds->BillboardRadius == control_pending_bounds->BillboardRadius);

        pending->RefreshRenderTransform();
        control_pending->Update(0.0f);
        DrawAndCompareEffekseerPair(*queried_rig, *control_rig, *pending, *control_pending);
    }

    bool second_expired {false};

    for (int32_t frame {0}; frame < 30; frame++) {
        queried_second->Update(1.0f / 60.0f);
        control_second->Update(1.0f / 60.0f);
        queried_second->RefreshRenderTransform();
        control_second->Update(0.0f);
        CHECK(queried_second->IsActive() == control_second->IsActive());

        if (!queried_second->IsActive()) {
            second_expired = true;
            break;
        }
    }

    REQUIRE(second_expired);
    CHECK_FALSE(control_second->IsActive());

    // A new owner for the first identity must produce first-draw geometry before any nonzero tick
    unique_ptr<ParticleRuntimeSystem> respawned_first {queried_rig->CreateSystem()};
    unique_ptr<ParticleRuntimeSystem> control_respawned_first {control_rig->CreateSystem()};
    respawned_first->Setup(first_setup);
    control_respawned_first->Setup(first_setup);
    respawned_first->Respawn(777);
    control_respawned_first->Respawn(777);
    ApplyEffekseerRefreshOrZero(*respawned_first, first_setup, true);
    ApplyEffekseerRefreshOrZero(*control_respawned_first, first_setup, false);
    DrawAndCompareEffekseerPair(*queried_rig, *control_rig, *respawned_first, *control_respawned_first);
}

TEST_CASE("Effekseer expired prewarm retires on its first render refresh", "[particle][effekseer-runtime][effekseer-refresh-contract]")
{
    unique_ptr<EffekseerRuntimeTestRig> queried_rig {MakeModelTrailFixture(6, 4, 2.0f)};
    unique_ptr<EffekseerRuntimeTestRig> control_rig {MakeModelTrailFixture(6, 4, 2.0f)};
    unique_ptr<ParticleRuntimeSystem> queried {queried_rig->CreateSystem()};
    unique_ptr<ParticleRuntimeSystem> control {control_rig->CreateSystem()};
    ParticleRuntimeSetup setup {MakeEffekseerIdentitySetup()};
    queried->Setup(setup);
    control->Setup(setup);
    queried->Respawn(904);
    control->Respawn(904);
    CHECK(queried->Prewarm() == control->Prewarm());

    queried->RefreshRenderTransform();
    control->Update(0.0f);
    CHECK_FALSE(control->IsActive());
    CHECK_FALSE(queried->IsActive());
}

TEST_CASE("Effekseer neighbour refresh publishes rebased kill-rule coordinates", "[particle][effekseer-runtime][model-particle-integration][effekseer-refresh-contract]")
{
    for (bool transformed_rules : {false, true}) {
        CAPTURE(transformed_rules);
        string rules {strex(R"(<RotationValues><Type>6</Type></RotationValues>
<KillRulesValues><Type>3</Type>
<IsScaleAndRotationApplied>{}</IsScaleAndRotationApplied>
<SphereRadius>1</SphereRadius><SphereIsKillInside>False</SphereIsKillInside>
</KillRulesValues>)",
            transformed_rules ? "True" : "False")
                .str()};
        unique_ptr<EffekseerRuntimeTestRig> queried_rig {MakeModelTrailFixture(30, 1, 1.0f, "<X>0.25</X><Y>0</Y><Z>0</Z>", 1, rules)};
        unique_ptr<EffekseerRuntimeTestRig> control_rig {MakeModelTrailFixture(30, 1, 1.0f, "<X>0.25</X><Y>0</Y><Z>0</Z>", 1, rules)};
        unique_ptr<ParticleRuntimeSystem> queried {queried_rig->CreateSystem()};
        unique_ptr<ParticleRuntimeSystem> neighbour {queried_rig->CreateSystem()};
        unique_ptr<ParticleRuntimeSystem> control {control_rig->CreateSystem()};
        unique_ptr<ParticleRuntimeSystem> control_neighbour {control_rig->CreateSystem()};
        ParticleRuntimeSetup setup {MakeEffekseerIdentitySetup()};
        setup.World = glm::translate(mat44 {1.0f}, vec3 {0.0f, 0.0f, -5.0f});

        array<ptr<ParticleRuntimeSystem>, 4> systems {queried, neighbour, control, control_neighbour};

        for (ptr<ParticleRuntimeSystem> system : systems) {
            system->Setup(setup);
            system->Respawn(905);
            system->Update(1.0f / 60.0f);
        }

        DrawAndCompareEffekseerPair(*queried_rig, *control_rig, *queried, *control);

        vec3 delta {10.0f, 0.0f, 0.0f};
        queried->RebaseWorldParticles(delta);
        control->RebaseWorldParticles(delta);
        neighbour->RefreshRenderTransform();
        control_neighbour->Update(0.0f);

        setup.World = glm::translate(mat44 {1.0f}, delta) * setup.World;
        queried->Setup(setup);
        control->Setup(setup);
        queried->RefreshRenderTransform();
        control->Update(0.0f);

        vector<CapturedEffekseerDraw> control_draws {DrawModelTrail(*control_rig, *control)};
        vector<CapturedEffekseerDraw> queried_draws {DrawModelTrail(*queried_rig, *queried)};

        // The SDK's inverse matrix stays in compensated simulation space; translation-only rules use the rendered origin
        if (transformed_rules) {
            REQUIRE(!control_draws.empty());
            CheckEffekseerDrawsEqual(queried_draws, control_draws);
        }
        else {
            REQUIRE(control_draws.empty());
            CHECK(queried_draws.empty());
        }
    }
}

TEST_CASE("Effekseer decomposes collapsed diagonal scales into finite canonical frames", "[particle][effekseer-runtime][effekseer-singular-transform]")
{
    array<vec3, 8> scales {
        vec3 {0.0f, 2.0f, 3.0f},
        vec3 {1.0f, 0.0f, 3.0f},
        vec3 {1.0f, 2.0f, 0.0f},
        vec3 {0.0f, 0.0f, 3.0f},
        vec3 {0.0f, 2.0f, 0.0f},
        vec3 {1.0f, 0.0f, 0.0f},
        vec3 {0.0f, 0.0f, 0.0f},
        vec3 {1.0f, 2.0f, 3.0f},
    };
    array<float32_t, 12> identity {
        1.0f,
        0.0f,
        0.0f,
        0.0f,
        0.0f,
        1.0f,
        0.0f,
        0.0f,
        0.0f,
        0.0f,
        1.0f,
        0.0f,
    };

    auto check_identity {[&](const Effekseer::SIMD::Mat43f& rotation) {
        array<float32_t, 12> values {
            rotation.X.GetX(),
            rotation.X.GetY(),
            rotation.X.GetZ(),
            rotation.X.GetW(),
            rotation.Y.GetX(),
            rotation.Y.GetY(),
            rotation.Y.GetZ(),
            rotation.Y.GetW(),
            rotation.Z.GetX(),
            rotation.Z.GetY(),
            rotation.Z.GetZ(),
            rotation.Z.GetW(),
        };

        for (size_t index {0}; index < values.size(); index++) {
            CHECK(std::isfinite(values[index]));
            CHECK(values[index] == Catch::Approx(identity[index]).margin(StripWidthTolerance));
        }
    }};

    for (const vec3& scale : scales) {
        CAPTURE(scale.x, scale.y, scale.z);

        Effekseer::SIMD::Mat43f matrix {
            scale.x,
            0.0f,
            0.0f,
            0.0f,
            scale.y,
            0.0f,
            0.0f,
            0.0f,
            scale.z,
            3.0f,
            4.0f,
            5.0f,
        };
        Effekseer::SIMD::Vec3f extracted_scale {};
        Effekseer::SIMD::Mat43f rotation {};
        Effekseer::SIMD::Vec3f translation {};
        matrix.GetSRT(extracted_scale, rotation, translation);

        CHECK(extracted_scale.GetX() == Catch::Approx(scale.x).margin(StripWidthTolerance));
        CHECK(extracted_scale.GetY() == Catch::Approx(scale.y).margin(StripWidthTolerance));
        CHECK(extracted_scale.GetZ() == Catch::Approx(scale.z).margin(StripWidthTolerance));
        CHECK(translation.GetX() == Catch::Approx(3.0f));
        CHECK(translation.GetY() == Catch::Approx(4.0f));
        CHECK(translation.GetZ() == Catch::Approx(5.0f));

        check_identity(rotation);
        check_identity(matrix.GetRotation());
    }
}

TEST_CASE("Effekseer singular SRT decomposition preserves surviving rotated axes", "[particle][effekseer-runtime][effekseer-singular-transform]")
{
    array<vec3, 12> scales {
        vec3 {0.0f, 2.0f, 3.0f},
        vec3 {1.0f, 0.0f, 3.0f},
        vec3 {1.0f, 2.0f, 0.0f},
        vec3 {0.0f, 0.0f, 3.0f},
        vec3 {0.0f, 2.0f, 0.0f},
        vec3 {1.0f, 0.0f, 0.0f},
        vec3 {0.0f, 0.0f, 0.0f},
        vec3 {1.0f, 2.0f, 3.0f},
        vec3 {-1.0f, 2.0f, 3.0f},
        vec3 {1.0f, -2.0f, 3.0f},
        vec3 {0.0f, -2.0f, 3.0f},
        vec3 {-1.0f, 0.0f, 0.0f},
    };

    for (const vec3& scale : scales) {
        CAPTURE(scale.x, scale.y, scale.z);

        Effekseer::SIMD::Mat43f matrix {
            0.0f,
            scale.x,
            0.0f,
            -scale.y,
            0.0f,
            0.0f,
            0.0f,
            0.0f,
            scale.z,
            3.0f,
            4.0f,
            5.0f,
        };
        Effekseer::SIMD::Vec3f extracted_scale {};
        Effekseer::SIMD::Mat43f rotation {};
        Effekseer::SIMD::Vec3f translation {};
        matrix.GetSRT(extracted_scale, rotation, translation);

        CHECK(extracted_scale.GetX() == Catch::Approx(std::abs(scale.x)).margin(StripWidthTolerance));
        CHECK(extracted_scale.GetY() == Catch::Approx(std::abs(scale.y)).margin(StripWidthTolerance));
        CHECK(extracted_scale.GetZ() == Catch::Approx(std::abs(scale.z)).margin(StripWidthTolerance));

        auto check_rotation {[](const Effekseer::SIMD::Mat43f& value) {
            array<vec3, 3> axes {
                vec3 {value.X.GetX(), value.Y.GetX(), value.Z.GetX()},
                vec3 {value.X.GetY(), value.Y.GetY(), value.Z.GetY()},
                vec3 {value.X.GetZ(), value.Y.GetZ(), value.Z.GetZ()},
            };

            for (const vec3& axis : axes) {
                CHECK(std::isfinite(axis.x));
                CHECK(std::isfinite(axis.y));
                CHECK(std::isfinite(axis.z));
                CHECK(glm::dot(axis, axis) == Catch::Approx(1.0f).margin(StripWidthTolerance));
            }

            CHECK(glm::dot(axes[0], axes[1]) == Catch::Approx(0.0f).margin(StripWidthTolerance));
            CHECK(glm::dot(axes[0], axes[2]) == Catch::Approx(0.0f).margin(StripWidthTolerance));
            CHECK(glm::dot(axes[1], axes[2]) == Catch::Approx(0.0f).margin(StripWidthTolerance));
        }};

        check_rotation(rotation);
        check_rotation(matrix.GetRotation());

        Effekseer::SIMD::Mat43f reconstructed {Effekseer::SIMD::Mat43f::SRT(extracted_scale, rotation, translation)};
        CHECK(reconstructed.X.GetX() == Catch::Approx(0.0f).margin(StripWidthTolerance));
        CHECK(reconstructed.X.GetY() == Catch::Approx(-scale.y).margin(StripWidthTolerance));
        CHECK(reconstructed.X.GetZ() == Catch::Approx(0.0f).margin(StripWidthTolerance));
        CHECK(reconstructed.Y.GetX() == Catch::Approx(scale.x).margin(StripWidthTolerance));
        CHECK(reconstructed.Y.GetY() == Catch::Approx(0.0f).margin(StripWidthTolerance));
        CHECK(reconstructed.Y.GetZ() == Catch::Approx(0.0f).margin(StripWidthTolerance));
        CHECK(reconstructed.Z.GetX() == Catch::Approx(0.0f).margin(StripWidthTolerance));
        CHECK(reconstructed.Z.GetY() == Catch::Approx(0.0f).margin(StripWidthTolerance));
        CHECK(reconstructed.Z.GetZ() == Catch::Approx(scale.z).margin(StripWidthTolerance));
        CHECK(reconstructed.X.GetW() == Catch::Approx(3.0f));
        CHECK(reconstructed.Y.GetW() == Catch::Approx(4.0f));
        CHECK(reconstructed.Z.GetW() == Catch::Approx(5.0f));
    }
}

TEST_CASE("Effekseer singular SRT decomposition preserves an independent 3D basis", "[particle][effekseer-runtime][effekseer-singular-transform]")
{
    // Independent orthonormal, right-handed basis: each row has unit length, the rows are pairwise perpendicular,
    // and cross(a, b) == c. Every coordinate is nonzero, unlike the identity and axis-aligned fixtures above
    array<vec3, 3> authored_basis {
        vec3 {1.0f / 3.0f, 2.0f / 3.0f, 2.0f / 3.0f},
        vec3 {2.0f / 3.0f, 1.0f / 3.0f, -2.0f / 3.0f},
        vec3 {-2.0f / 3.0f, 2.0f / 3.0f, -1.0f / 3.0f},
    };

    // The constructor takes each authored row as one argument triplet, so these are exactly the scaled source rows
    auto make_matrix {[](const vec3& scale) {
        return Effekseer::SIMD::Mat43f {
            scale.x * (1.0f / 3.0f),
            scale.x * (2.0f / 3.0f),
            scale.x * (2.0f / 3.0f),
            scale.y * (2.0f / 3.0f),
            scale.y * (1.0f / 3.0f),
            scale.y * (-2.0f / 3.0f),
            scale.z * (-2.0f / 3.0f),
            scale.z * (2.0f / 3.0f),
            scale.z * (-1.0f / 3.0f),
            3.0f,
            4.0f,
            5.0f,
        };
    }};

    auto get_basis_rows {[](const Effekseer::SIMD::Mat43f& rotation) {
        return array<vec3, 3> {
            vec3 {rotation.X.GetX(), rotation.Y.GetX(), rotation.Z.GetX()},
            vec3 {rotation.X.GetY(), rotation.Y.GetY(), rotation.Z.GetY()},
            vec3 {rotation.X.GetZ(), rotation.Y.GetZ(), rotation.Z.GetZ()},
        };
    }};

    auto check_frame {[](const array<vec3, 3>& axes, bool require_right_handed) {
        for (const vec3& axis : axes) {
            CHECK(std::isfinite(axis.x));
            CHECK(std::isfinite(axis.y));
            CHECK(std::isfinite(axis.z));
            CHECK(glm::dot(axis, axis) == Catch::Approx(1.0f).margin(StripWidthTolerance));
        }

        CHECK(glm::dot(axes[0], axes[1]) == Catch::Approx(0.0f).margin(StripWidthTolerance));
        CHECK(glm::dot(axes[0], axes[2]) == Catch::Approx(0.0f).margin(StripWidthTolerance));
        CHECK(glm::dot(axes[1], axes[2]) == Catch::Approx(0.0f).margin(StripWidthTolerance));

        // A singular input leaves missing axes underdetermined, so only their completion order is pinned
        if (require_right_handed) {
            CHECK(glm::dot(glm::cross(axes[0], axes[1]), axes[2]) == Catch::Approx(1.0f).margin(StripWidthTolerance));
        }
    }};

    struct ScaleCase final
    {
        vec3 Scale {};
        bool Singular {};
    };

    // All seven singular zero/nonzero patterns, then fully nonzero positive and reflected controls. Negative
    // survivors cover every single-survivor axis and both positive and negative two-survivor scales
    array<ScaleCase, 10> cases {
        ScaleCase {vec3 {0.0f, 0.0f, 0.0f}, true},
        ScaleCase {vec3 {0.0f, 0.0f, -3.0f}, true},
        ScaleCase {vec3 {0.0f, 2.0f, 0.0f}, true},
        ScaleCase {vec3 {-1.0f, 0.0f, 0.0f}, true},
        ScaleCase {vec3 {0.0f, -2.0f, 3.0f}, true},
        ScaleCase {vec3 {-1.0f, 0.0f, 3.0f}, true},
        ScaleCase {vec3 {1.0f, 2.0f, 0.0f}, true},
        ScaleCase {vec3 {1.0f, 2.0f, 3.0f}, false},
        ScaleCase {vec3 {-1.0f, 2.0f, 3.0f}, false},
        ScaleCase {vec3 {1.0f, -2.0f, -3.0f}, false},
    };

    for (const ScaleCase& scale_case : cases) {
        const vec3& scale {scale_case.Scale};
        CAPTURE(scale.x, scale.y, scale.z);
        CAPTURE(scale_case.Singular);

        Effekseer::SIMD::Mat43f matrix {make_matrix(scale)};
        Effekseer::SIMD::Vec3f extracted_scale {};
        Effekseer::SIMD::Mat43f decomposed_rotation {};
        Effekseer::SIMD::Vec3f extracted_translation {};
        matrix.GetSRT(extracted_scale, decomposed_rotation, extracted_translation);

        Effekseer::SIMD::Mat43f direct_rotation {matrix.GetRotation()};
        array<vec3, 3> decomposed_axes {get_basis_rows(decomposed_rotation)};
        array<vec3, 3> direct_axes {get_basis_rows(direct_rotation)};

        CHECK(extracted_scale.GetX() == Catch::Approx(std::abs(scale.x)).margin(StripWidthTolerance));
        CHECK(extracted_scale.GetY() == Catch::Approx(std::abs(scale.y)).margin(StripWidthTolerance));
        CHECK(extracted_scale.GetZ() == Catch::Approx(std::abs(scale.z)).margin(StripWidthTolerance));

        check_frame(decomposed_axes, scale_case.Singular);
        check_frame(direct_axes, scale_case.Singular);

        array<float32_t, 3> scale_components {scale.x, scale.y, scale.z};

        for (size_t axis_index {0}; axis_index < scale_components.size(); axis_index++) {
            if (scale_components[axis_index] == 0.0f) {
                continue;
            }

            float32_t expected_sign {scale_components[axis_index] < 0.0f ? -1.0f : 1.0f};
            vec3 expected_axis {authored_basis[axis_index] * expected_sign};
            const vec3& decomposed_axis {decomposed_axes[axis_index]};
            const vec3& direct_axis {direct_axes[axis_index]};

            CHECK(decomposed_axis.x == Catch::Approx(expected_axis.x).margin(StripWidthTolerance));
            CHECK(decomposed_axis.y == Catch::Approx(expected_axis.y).margin(StripWidthTolerance));
            CHECK(decomposed_axis.z == Catch::Approx(expected_axis.z).margin(StripWidthTolerance));
            CHECK(direct_axis.x == Catch::Approx(expected_axis.x).margin(StripWidthTolerance));
            CHECK(direct_axis.y == Catch::Approx(expected_axis.y).margin(StripWidthTolerance));
            CHECK(direct_axis.z == Catch::Approx(expected_axis.z).margin(StripWidthTolerance));
        }

        Effekseer::SIMD::Mat43f reconstructed {Effekseer::SIMD::Mat43f::SRT(extracted_scale, decomposed_rotation, extracted_translation)};

        // Every field of the source matrix is pinned literally, including the rows whose scale collapsed to zero
        CHECK(reconstructed.X.GetX() == Catch::Approx(scale.x * (1.0f / 3.0f)).margin(StripWidthTolerance));
        CHECK(reconstructed.X.GetY() == Catch::Approx(scale.y * (2.0f / 3.0f)).margin(StripWidthTolerance));
        CHECK(reconstructed.X.GetZ() == Catch::Approx(scale.z * (-2.0f / 3.0f)).margin(StripWidthTolerance));
        CHECK(reconstructed.Y.GetX() == Catch::Approx(scale.x * (2.0f / 3.0f)).margin(StripWidthTolerance));
        CHECK(reconstructed.Y.GetY() == Catch::Approx(scale.y * (1.0f / 3.0f)).margin(StripWidthTolerance));
        CHECK(reconstructed.Y.GetZ() == Catch::Approx(scale.z * (2.0f / 3.0f)).margin(StripWidthTolerance));
        CHECK(reconstructed.Z.GetX() == Catch::Approx(scale.x * (2.0f / 3.0f)).margin(StripWidthTolerance));
        CHECK(reconstructed.Z.GetY() == Catch::Approx(scale.y * (-2.0f / 3.0f)).margin(StripWidthTolerance));
        CHECK(reconstructed.Z.GetZ() == Catch::Approx(scale.z * (-1.0f / 3.0f)).margin(StripWidthTolerance));
        CHECK(reconstructed.X.GetW() == Catch::Approx(3.0f).margin(StripWidthTolerance));
        CHECK(reconstructed.Y.GetW() == Catch::Approx(4.0f).margin(StripWidthTolerance));
        CHECK(reconstructed.Z.GetW() == Catch::Approx(5.0f).margin(StripWidthTolerance));
    }
}

TEST_CASE("Effekseer singular SRT decomposition retains invalid surviving basis components", "[particle][effekseer-runtime][effekseer-singular-transform]")
{
    array<float32_t, 2> invalid_components {
        std::numeric_limits<float32_t>::quiet_NaN(),
        std::numeric_limits<float32_t>::infinity(),
    };

    for (float32_t invalid_component : invalid_components) {
        CAPTURE(invalid_component);

        // X is collapsed while Y survives with a nonfinite component. A repair that substitutes a finite
        // canonical identity for any singular matrix would erase the invalid input instead of propagating it
        Effekseer::SIMD::Mat43f matrix {
            0.0f,
            0.0f,
            0.0f,
            invalid_component,
            1.0f / 3.0f,
            -2.0f / 3.0f,
            -2.0f / 3.0f,
            2.0f / 3.0f,
            -1.0f / 3.0f,
            3.0f,
            4.0f,
            5.0f,
        };

        Effekseer::SIMD::Vec3f extracted_scale {};
        Effekseer::SIMD::Mat43f decomposed_rotation {};
        Effekseer::SIMD::Vec3f extracted_translation {};
        matrix.GetSRT(extracted_scale, decomposed_rotation, extracted_translation);

        Effekseer::SIMD::Mat43f direct_rotation {matrix.GetRotation()};

        auto has_nonfinite_component {[](const Effekseer::SIMD::Mat43f& rotation) { return !std::isfinite(rotation.X.GetX()) || !std::isfinite(rotation.X.GetY()) || !std::isfinite(rotation.X.GetZ()) || !std::isfinite(rotation.Y.GetX()) || !std::isfinite(rotation.Y.GetY()) || !std::isfinite(rotation.Y.GetZ()) || !std::isfinite(rotation.Z.GetX()) || !std::isfinite(rotation.Z.GetY()) || !std::isfinite(rotation.Z.GetZ()); }};

        // Only at least one nonfinite basis component is required; the routines need not fill every lane with NaN
        CHECK(has_nonfinite_component(decomposed_rotation));
        CHECK(has_nonfinite_component(direct_rotation));
    }
}

#endif

#if FO_ENABLE_3D && FO_EFFEKSEER_PARTICLES

static constexpr string_view ModelChildPoseParticleMeshPath {"Models/ChildProjection.fbx"};
static constexpr string_view ModelChildPoseParticleChildMeshPath {"Models/ChildProjectionEquipment.fbx"};
static constexpr string_view ModelChildPoseParticleModelPath {"Models/ChildProjection.fo3d"};
static constexpr string_view ModelChildPoseParticleParticlePath {"Particles/ChildProjection.efk"};
static constexpr string_view ModelChildPoseParticleParticleShader {"Effects/Particles_ColorMulAtlas.fofx"};
// The fixture clip lasts one second and carries this event at a quarter of it
static constexpr string_view ModelChildPoseParticleCallbackEvent {"TestQuarter"};
static constexpr std::chrono::milliseconds ModelChildPoseParticleAdvanceInterval {400};

struct ModelChildPoseParticlePacketFrame
{
    vec3 Center {};
    vec3 Right {};
    vec3 Up {};
};

struct ModelChildPoseParticleDrawSnapshot
{
    vector<CapturedEffekseerDraw> Draws {};
    vector<CapturedEffekseerDraw> Particles {};
    vector<CapturedEffekseerDraw> Meshes {};
    vector<ModelAttachPoint> AttachPoints {};
    optional<ModelAttachPoint> ParticleAttachment {};
    optional<ipos32> Anchor {};
    vec3 PacketCenter {};
    vec3 PacketRight {};
    vec3 PacketUp {};
    float32_t ModelDirection {};
    float32_t AnimAbsoluteTime {};
    float32_t AnimNormalizedTime {};
    size_t MeshVertexCount {};
    size_t MeshIndexCount {};
    int32_t ParticleAttachmentCount {};
    int32_t CallbackCount {};
};

static auto GetModelChildPoseParticlePacketFrame(const CapturedEffekseerDraw& draw) -> ModelChildPoseParticlePacketFrame
{
    REQUIRE(draw.Vertices.size() == 4);
    REQUIRE(draw.Indices.size() == 6);

    ModelChildPoseParticlePacketFrame frame {};

    for (const Vertex2D& vertex : draw.Vertices) {
        frame.Center += vec3 {vertex.PosX, vertex.PosY, vertex.PosZ};
    }

    frame.Center /= 4.0f;
    frame.Right = vec3 {draw.Vertices[1].PosX, draw.Vertices[1].PosY, draw.Vertices[1].PosZ} - vec3 {draw.Vertices[0].PosX, draw.Vertices[0].PosY, draw.Vertices[0].PosZ};
    frame.Up = vec3 {draw.Vertices[2].PosX, draw.Vertices[2].PosY, draw.Vertices[2].PosZ} - vec3 {draw.Vertices[0].PosX, draw.Vertices[0].PosY, draw.Vertices[0].PosZ};
    return frame;
}

static void CheckModelChildPoseParticlePacketFramesEqual(const ModelChildPoseParticlePacketFrame& left, const ModelChildPoseParticlePacketFrame& right)
{
    CHECK(left.Center.x == right.Center.x);
    CHECK(left.Center.y == right.Center.y);
    CHECK(left.Center.z == right.Center.z);
    CHECK(left.Right.x == right.Right.x);
    CHECK(left.Right.y == right.Right.y);
    CHECK(left.Right.z == right.Right.z);
    CHECK(left.Up.x == right.Up.x);
    CHECK(left.Up.y == right.Up.y);
    CHECK(left.Up.z == right.Up.z);
}

static auto CountModelChildPoseParticleParticleAttachments(const ModelInstance& instance) -> int32_t
{
    int32_t count {0};

    for (const ModelAttachPoint& attach : instance.GetAttachPoints()) {
        if (attach.Kind == ModelAttachKind::Particle) {
            count++;
        }
    }

    return count;
}

static void AddModelChildPoseParticleFixtureResources(BakerTests::MemoryDataSource& source, vector<pair<string, vector<uint8_t>>>& resources)
{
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
    EffekseerCompilerOutput particle {CompileEffekseerProject("Particles/ChildProjection.efkproj", project_bytes)};
    REQUIRE(particle.Dependencies.empty());
    AddEffekseerRuntimeTestResources(source, ModelChildPoseParticleParticlePath, std::move(particle.Binary));

    // Real baked skinned meshes, the Layer3 child link and the explicit model clock reflection stay in one fixture
    vector<uint8_t> mesh {ClientEngineTests::MakeSkinnedRuntimeModelMesh()};
    vector<uint8_t> child_mesh {ClientEngineTests::MakeSkinnedRuntimeModelMesh()};
    vector<uint8_t> animation_info {};
    resources.emplace_back(string {ModelChildPoseParticleMeshPath}, mesh);
    resources.emplace_back(string {ModelChildPoseParticleChildMeshPath}, child_mesh);
    resources.emplace_back(string {ModelChildPoseParticleModelPath}, ClientEngineTests::MakeRuntimeModelDescription(ModelChildPoseParticleModelPath, ModelChildPoseParticleMeshPath, mesh, {}, ModelChildPoseParticleChildMeshPath, &child_mesh, true, {}, 2.0f, &animation_info, "Model ChildProjection.fbx\nAnim 1 1 ModelFile Base\nLayer 3\nValue 1 Attach ChildProjectionEquipment.fbx MoveX 3\n"));
    resources.emplace_back("ModelAnimationInfo.foinfo", std::move(animation_info));
    source.AddFile("Effects/3D_Skinned.fofx-1-info", "[EffectInfo]\nProjBuf = 0\nModelBuf = 1\nModelAnimBuf = 2\n");
}

static auto CaptureModelChildPoseParticleDraw(CapturingAppRender& render, EffectManager& effects, string_view model_shader, ptr<ModelInstance> instance, const mat44& projection, hstring anchor_bone, vec3 anchor_offset, int32_t callback_count) -> ModelChildPoseParticleDrawSnapshot
{
    array<float32_t, 16> expected {};

    for (size_t i {0}; i < expected.size(); i++) {
        expected[i] = glm::value_ptr(projection)[i];
    }

    ModelChildPoseParticleDrawSnapshot snapshot {};
    render.ClearDraws();
    instance->DrawPreparedInScene(projection);
    snapshot.Draws = render.GetDraws();

    for (const CapturedEffekseerDraw& draw : snapshot.Draws) {
        REQUIRE(draw.HasProjection);
        REQUIRE(draw.Projection);

        for (size_t i {0}; i < expected.size(); i++) {
            CHECK((*draw.Projection)[i] == expected[i]);
        }

        if (draw.EffectName == ModelChildPoseParticleParticleShader) {
            snapshot.Particles.emplace_back(draw);
        }
        else if (draw.EffectName == model_shader) {
            snapshot.Meshes.emplace_back(draw);
        }
    }

    CHECK(snapshot.Draws.size() == snapshot.Particles.size() + snapshot.Meshes.size());
    REQUIRE(!snapshot.Meshes.empty());

    for (const CapturedEffekseerDraw& mesh : snapshot.Meshes) {
        snapshot.MeshVertexCount += mesh.Vertices3D.size();
        snapshot.MeshIndexCount += mesh.Indices.size();
    }

    REQUIRE(snapshot.MeshVertexCount != 0);
    REQUIRE(snapshot.MeshIndexCount != 0);

    if (!snapshot.Particles.empty()) {
        ModelChildPoseParticlePacketFrame packet_frame {GetModelChildPoseParticlePacketFrame(snapshot.Particles.front())};
        snapshot.PacketCenter = packet_frame.Center;
        snapshot.PacketRight = packet_frame.Right;
        snapshot.PacketUp = packet_frame.Up;
    }

    snapshot.AttachPoints = instance->GetAttachPoints();

    for (const ModelAttachPoint& attach : snapshot.AttachPoints) {
        if (attach.Kind == ModelAttachKind::Particle) {
            snapshot.ParticleAttachmentCount++;

            if (!snapshot.ParticleAttachment) {
                snapshot.ParticleAttachment = attach;
            }
        }
    }

    snapshot.Anchor = instance->GetBonePos(anchor_bone, anchor_offset);
    snapshot.ModelDirection = instance->GetMoveDirAngle();

    REQUIRE(effects.Effects.SkinnedModel);
    REQUIRE(effects.Effects.SkinnedModel->ModelAnimBuf);
    snapshot.AnimAbsoluteTime = effects.Effects.SkinnedModel->ModelAnimBuf->AnimAbsoluteTime[0];
    snapshot.AnimNormalizedTime = effects.Effects.SkinnedModel->ModelAnimBuf->AnimNormalizedTime[0];
    snapshot.CallbackCount = callback_count;
    return snapshot;
}

TEST_CASE("NestedModelParticleUsesRootAtlasProjection", "[model-child-pose-particles]")
{
    using namespace ClientEngineTests;
    constexpr string_view mesh_path {"Models/NestedParticle.fbx"};
    constexpr string_view parent_path {"Models/NestedParticleParent.fo3d"};
    constexpr string_view child_path {"Models/NestedParticleChild.fo3d"};
    constexpr string_view particle_path {"Particles/NestedParticle.efk"};
    bool prewarm {GENERATE(false, true)};
    CAPTURE(prewarm);
    string project {R"EFK(<?xml version="1.0" encoding="utf-8"?>
<EffekseerProject><Root><Name>Root</Name><Children><Node><Name>Instant</Name><CommonValues><MaxGeneration><Value>1</Value><Infinite>False</Infinite></MaxGeneration><Life><Min>60</Min><Max>60</Max></Life><Generation><GenerationTime><Min>0</Min><Max>0</Max></GenerationTime></Generation></CommonValues><RendererCommonValues><AlphaBlend>1</AlphaBlend><ZTest>False</ZTest><ZWrite>False</ZWrite></RendererCommonValues><DrawingValues><ColorAll><Fixed><R>255</R><G>255</G><B>255</B><A>255</A></Fixed></ColorAll><Sprite><Billboard>0</Billboard></Sprite></DrawingValues><Children /></Node></Children></Root><ToolVersion>1.80.5</ToolVersion><Version>3</Version><StartFrame>0</StartFrame><EndFrame>60</EndFrame><IsLoop>False</IsLoop></EffekseerProject>)EFK"};
    if (prewarm) {
        // The nested effect births a particle during prewarm, before the first animation advance
        size_t generation_end {project.find("</Generation>")};
        REQUIRE(generation_end != string::npos);
        project.insert(generation_end, "<GenerationTimeOffset><Min>12</Min><Max>12</Max></GenerationTimeOffset>");
    }

    auto project_bytes {const_span<uint8_t> {reinterpret_cast<const uint8_t*>(project.data()), project.size()}};
    EffekseerCompilerOutput particle {CompileEffekseerProject("Particles/NestedParticle.efkproj", project_bytes)};
    vector<uint8_t> raw_particle {particle.Binary};
    AppendEffekseerBoundsTrailer(particle.Binary, vec3 {-1.0f}, vec3 {1.0f}, 0.5f);

    vector<uint8_t> mesh {MakeSkinnedRuntimeModelMesh()};
    vector<pair<string, vector<uint8_t>>> particle_bake_resources {};
    particle_bake_resources.emplace_back(string {particle_path}, particle.Binary);
    vector<uint8_t> child {MakeRuntimeModelDescription(child_path, mesh_path, mesh, {}, {}, nullptr, true, {}, 0.0f, nullptr, "Model NestedParticle.fbx\nLayer 3\nValue 1 AttachParticles Particles/NestedParticle.efk Link Limb\n", particle_bake_resources)};
    vector<uint8_t> animation_info {};
    vector<uint8_t> parent {MakeRuntimeModelDescription(parent_path, mesh_path, mesh, {}, child_path, &child, true, {}, 0.0f, &animation_info, "Model NestedParticle.fbx\nAnim 1 1 ModelFile Base\nLayer 3\nValue 1 Attach NestedParticleChild.fo3d\n", particle_bake_resources, "Model NestedParticle.fbx\nLayer 3\nValue 1 AttachParticles Particles/NestedParticle.efk Link Limb\n")};

    auto settings {MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Render.ModelProjFactor, 32.0f);
    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("NestedParticleProjection")};
    AddEffekseerRuntimeTestResources(*source, particle_path, std::move(raw_particle));
    source->AddFile("Effects/3D_Skinned.fofx-1-info", "[EffectInfo]\nProjBuf = 0\nModelBuf = 1\nModelAnimBuf = 2\n");
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back(string {mesh_path}, mesh);
    resources.emplace_back(string {child_path}, std::move(child));
    resources.emplace_back(string {parent_path}, std::move(parent));
    resources.emplace_back("ModelAnimationInfo.foinfo", std::move(animation_info));
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    client->Resources.AddCustomSource(std::move(source));
    CapturingAppRender render {&settings};
    EffectManager effects {&settings, &client->Resources, &render};
    effects.LoadDefaultEffects();
    auto texture {render.CreateTexture({8, 8}, true, false)};
    ModelManager manager {&settings, &client->Resources, client.get(), &effects, &render, &client->GameTime, client.get(), [&texture](string_view) -> pair<nptr<RenderTexture>, frect32> { return {texture.as_nptr(), EffekseerFixtureAtlasRect}; }, []() { return false; }};
    auto model {manager.CreateModel(parent_path)};
    REQUIRE(model);
    ptr<ModelInstance> model_view {model};
    CHECK(model->GetRoot() == model_view);
    CHECK_FALSE(model->GetParent());
    const ModelInstance& const_model {*model};
    ptr<const ModelInstance> const_model_view {model_view};
    CHECK(const_model.GetRoot() == const_model_view);
    CHECK_FALSE(const_model.GetParent());
    model->StartMeshGeneration();
    model->PrepareFrameLayout();
    array<int32_t, MODEL_LAYERS_COUNT> layers {};
    layers[3] = 1;
    (void)model->PlayAnim(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(1), layers.data(), 0.0f, ModelAnimFlags::Freeze);
    model->SetupFrame(isize32 {512, 512}, ipos32 {256, 384});
    if (prewarm) {
        model->PrewarmParticles();
    }

    model->PoseSpriteFrame(false);
    REQUIRE(CountModelChildPoseParticleParticleAttachments(*model) == 1);
    render.ClearDraws();
    model->DrawSpriteFrame();
    optional<array<float32_t, 16>> particle_proj {};
    optional<array<float32_t, 16>> model_proj {};
    for (const CapturedEffekseerDraw& draw : render.GetDraws()) {
        if (draw.EffectName == ModelChildPoseParticleParticleShader) {
            particle_proj = draw.Projection;
        }
        if (draw.EffectName == effects.Effects.SkinnedModel->GetName()) {
            model_proj = draw.Projection;
        }
    }
    REQUIRE(particle_proj);
    REQUIRE(model_proj);
    CHECK(*particle_proj == *model_proj);
}

TEST_CASE("LinkedChildNozzleFollowsParentJoint", "[model-child-pose-particles]")
{
    using namespace ClientEngineTests;
    constexpr string_view mesh_path {"Models/NestedParticle.fbx"};
    constexpr string_view child_mesh_path {"Models/NestedParticleEquipment.fbx"};
    constexpr string_view parent_path {"Models/NestedParticleParent.fo3d"};
    constexpr string_view particle_path {"Particles/NestedParticle.efk"};
    constexpr string_view project {R"EFK(<?xml version="1.0" encoding="utf-8"?>
<EffekseerProject><Root><Name>Root</Name><Children><Node><Name>Instant</Name><CommonValues><MaxGeneration><Value>1</Value><Infinite>False</Infinite></MaxGeneration><Life><Min>60</Min><Max>60</Max></Life><Generation><GenerationTime><Min>0</Min><Max>0</Max></GenerationTime></Generation></CommonValues><RendererCommonValues><AlphaBlend>1</AlphaBlend><ZTest>False</ZTest><ZWrite>False</ZWrite></RendererCommonValues><DrawingValues><ColorAll><Fixed><R>255</R><G>255</G><B>255</B><A>255</A></Fixed></ColorAll><Sprite><Billboard>0</Billboard></Sprite></DrawingValues><Children /></Node></Children></Root><ToolVersion>1.80.5</ToolVersion><Version>3</Version><StartFrame>0</StartFrame><EndFrame>60</EndFrame><IsLoop>False</IsLoop></EffekseerProject>)EFK"};
    auto project_bytes {const_span<uint8_t> {reinterpret_cast<const uint8_t*>(project.data()), project.size()}};
    EffekseerCompilerOutput particle {CompileEffekseerProject("Particles/NestedParticle.efkproj", project_bytes)};
    vector<uint8_t> raw_particle {particle.Binary};
    AppendEffekseerBoundsTrailer(particle.Binary, vec3 {-1.0f}, vec3 {1.0f}, 0.5f);

    vector<uint8_t> mesh {MakeSkinnedRuntimeModelMesh()};
    vector<uint8_t> child_mesh {MakeSkinnedRuntimeModelMesh(true)};
    vector<pair<string, vector<uint8_t>>> particle_bake_resources {};
    particle_bake_resources.emplace_back(string {particle_path}, particle.Binary);
    vector<uint8_t> animation_info {};
    vector<uint8_t> parent {MakeRuntimeModelDescription(parent_path, mesh_path, mesh, {}, child_mesh_path, &child_mesh, true, {}, 0.0f, &animation_info, "Model NestedParticle.fbx\nAnim 1 1 ModelFile Base\nLayer 3\nValue 1 Attach NestedParticleEquipment.fbx\n", particle_bake_resources)};

    auto settings {MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Render.ModelProjFactor, 32.0f);
    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("NestedParticleProjection")};
    AddEffekseerRuntimeTestResources(*source, particle_path, std::move(raw_particle));
    source->AddFile("Effects/3D_Skinned.fofx-1-info", "[EffectInfo]\nProjBuf = 0\nModelBuf = 1\nModelAnimBuf = 2\n");
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back(string {mesh_path}, mesh);
    resources.emplace_back(string {child_mesh_path}, child_mesh);
    resources.emplace_back(string {parent_path}, std::move(parent));
    resources.emplace_back("ModelAnimationInfo.foinfo", std::move(animation_info));
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    client->Resources.AddCustomSource(std::move(source));
    CapturingAppRender render {&settings};
    EffectManager effects {&settings, &client->Resources, &render};
    effects.LoadDefaultEffects();
    auto texture {render.CreateTexture({8, 8}, true, false)};
    ModelManager manager {&settings, &client->Resources, client.get(), &effects, &render, &client->GameTime, client.get(), [&texture](string_view) -> pair<nptr<RenderTexture>, frect32> { return {texture.as_nptr(), EffekseerFixtureAtlasRect}; }, []() { return false; }};
    auto model {manager.CreateModel(parent_path)};
    REQUIRE(model);
    ptr<ModelInstance> model_view {model};
    CHECK(model->GetRoot() == model_view);
    CHECK_FALSE(model->GetParent());
    const ModelInstance& const_model {*model};
    ptr<const ModelInstance> const_model_view {model_view};
    CHECK(const_model.GetRoot() == const_model_view);
    CHECK_FALSE(const_model.GetParent());
    model->StartMeshGeneration();
    model->PrepareFrameLayout();
    array<int32_t, MODEL_LAYERS_COUNT> layers {};
    layers[3] = 1;
    (void)model->PlayAnim(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(1), layers.data(), 0.0f, ModelAnimFlags::Freeze);
    model->SetupFrame(isize32 {512, 512}, ipos32 {256, 384});
    model->PoseSpriteFrame(false);
    auto limb_pos {model->GetBonePos(client->Hashes.to_hashed_string("Limb"), vec3 {0.2f, 0.4f, 0.0f})};
    auto nozzle_pos {model->GetBonePos(client->Hashes.to_hashed_string("Nozzle"))};
    REQUIRE(limb_pos);
    REQUIRE(nozzle_pos);
    CHECK(*nozzle_pos == *limb_pos);

    model->SetRotation(1.5707963f, 0.0f, 0.0f);
    model->PoseSpriteFrame(false);
    auto moved_limb_pos {model->GetBonePos(client->Hashes.to_hashed_string("Limb"), vec3 {0.2f, 0.4f, 0.0f})};
    auto moved_nozzle_pos {model->GetBonePos(client->Hashes.to_hashed_string("Nozzle"))};
    REQUIRE(moved_limb_pos);
    REQUIRE(moved_nozzle_pos);
    CHECK(*moved_limb_pos != *limb_pos);
    CHECK(*moved_nozzle_pos == *moved_limb_pos);
}

TEST_CASE("ModelPrewarmPlacesWorldParticlesAtTheirAttachmentBone", "[model-child-pose-particles]")
{
    using namespace ClientEngineTests;
    constexpr string_view mesh_path {"Models/PrewarmParticle.fbx"};
    constexpr string_view parent_path {"Models/PrewarmParticleParent.fo3d"};
    constexpr string_view particle_path {"Particles/PrewarmParticle.efk"};

    // A long-lived particle that is not bound to its emitter, so it keeps the position it was born at
    constexpr string_view project {R"EFK(<?xml version="1.0" encoding="utf-8"?>
<EffekseerProject><Root><Name>Root</Name><Children><Node><Name>Instant</Name><CommonValues><MaxGeneration><Value>1</Value><Infinite>False</Infinite></MaxGeneration><Life><Min>600</Min><Max>600</Max></Life><Generation><GenerationTime><Min>0</Min><Max>0</Max></GenerationTime></Generation><LocationEffectType>1</LocationEffectType><RotationEffectType>1</RotationEffectType><ScaleEffectType>1</ScaleEffectType></CommonValues><RendererCommonValues><AlphaBlend>1</AlphaBlend><ZTest>False</ZTest><ZWrite>False</ZWrite></RendererCommonValues><DrawingValues><ColorAll><Fixed><R>255</R><G>255</G><B>255</B><A>255</A></Fixed></ColorAll><Sprite><Billboard>0</Billboard></Sprite></DrawingValues><Children /></Node></Children></Root><ToolVersion>1.80.5</ToolVersion><Version>3</Version><StartFrame>0</StartFrame><EndFrame>600</EndFrame><IsLoop>False</IsLoop></EffekseerProject>)EFK"};
    auto project_bytes {const_span<uint8_t> {reinterpret_cast<const uint8_t*>(project.data()), project.size()}};
    EffekseerCompilerOutput particle {CompileEffekseerProject("Particles/PrewarmParticle.efkproj", project_bytes)};
    vector<uint8_t> raw_particle {particle.Binary};
    AppendEffekseerBoundsTrailer(particle.Binary, vec3 {-1.0f}, vec3 {1.0f}, 0.5f);

    vector<uint8_t> mesh {MakeSkinnedRuntimeModelMesh()};
    vector<pair<string, vector<uint8_t>>> particle_bake_resources {};
    particle_bake_resources.emplace_back(string {particle_path}, particle.Binary);
    vector<uint8_t> animation_info {};
    vector<uint8_t> parent {MakeRuntimeModelDescription(parent_path, mesh_path, mesh, {}, {}, nullptr, true, {}, 0.0f, &animation_info, "Model PrewarmParticle.fbx\nAnim 1 1 ModelFile Base\nLayer 3\nValue 1 AttachParticles Particles/PrewarmParticle.efk Link Limb\n", particle_bake_resources)};

    auto settings {MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Render.ModelProjFactor, 32.0f);
    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("PrewarmParticlePlacement")};
    AddEffekseerRuntimeTestResources(*source, particle_path, std::move(raw_particle));
    source->AddFile("Effects/3D_Skinned.fofx-1-info", "[EffectInfo]\nProjBuf = 0\nModelBuf = 1\nModelAnimBuf = 2\n");
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back(string {mesh_path}, mesh);
    resources.emplace_back(string {parent_path}, std::move(parent));
    resources.emplace_back("ModelAnimationInfo.foinfo", std::move(animation_info));
    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    client->Resources.AddCustomSource(std::move(source));
    CapturingAppRender render {&settings};
    EffectManager effects {&settings, &client->Resources, &render};
    effects.LoadDefaultEffects();
    auto texture {render.CreateTexture({8, 8}, true, false)};
    ModelManager manager {&settings, &client->Resources, client.get(), &effects, &render, &client->GameTime, client.get(), [&texture](string_view) -> pair<nptr<RenderTexture>, frect32> { return {texture.as_nptr(), EffekseerFixtureAtlasRect}; }, []() { return false; }};

    array<int32_t, MODEL_LAYERS_COUNT> layers {};
    layers[3] = 1;

    auto make_model {[&]() {
        auto model {manager.CreateModel(parent_path)};
        REQUIRE(model);
        model->StartMeshGeneration();
        model->PrepareFrameLayout();
        (void)model->PlayAnim(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(1), layers.data(), 0.0f, ModelAnimFlags::Freeze);
        model->SetupFrame(isize32 {512, 512}, ipos32 {256, 384});
        return model;
    }};

    auto draw_particles {[&](ptr<ModelInstance> model) {
        vector<CapturedEffekseerDraw> particles {};
        render.ClearDraws();
        model->DrawSpriteFrame();

        for (const CapturedEffekseerDraw& draw : render.GetDraws()) {
            if (draw.EffectName == ModelChildPoseParticleParticleShader) {
                particles.emplace_back(draw);
            }
        }

        return particles;
    }};

    // The reference is posed before warming, as the sprite path always did
    auto posed {make_model()};
    posed->PoseSpriteFrame(false);
    REQUIRE(CountModelChildPoseParticleParticleAttachments(*posed) == 1);
    posed->PrewarmParticles();
    posed->PoseSpriteFrame(false);
    vector<CapturedEffekseerDraw> expected {draw_particles(posed)};
    REQUIRE(expected.size() == 1);
    REQUIRE_FALSE(expected.front().Vertices.empty());

    // A critter entering a map warms its model straight after PlayAnim, before any pose
    auto fresh {make_model()};
    fresh->PrewarmParticles();
    fresh->PoseSpriteFrame(false);
    vector<CapturedEffekseerDraw> actual {draw_particles(fresh)};
    REQUIRE(actual.size() == 1);
    REQUIRE(actual.front().Vertices.size() == expected.front().Vertices.size());

    for (size_t i {0}; i < actual.front().Vertices.size(); i++) {
        CHECK(actual.front().Vertices[i].PosX == Catch::Approx(expected.front().Vertices[i].PosX).margin(0.001f));
        CHECK(actual.front().Vertices[i].PosY == Catch::Approx(expected.front().Vertices[i].PosY).margin(0.001f));
        CHECK(actual.front().Vertices[i].PosZ == Catch::Approx(expected.front().Vertices[i].PosZ).margin(0.001f));
    }
}

TEST_CASE("ModelChildPoseParticleRegressionCallbackBirthReplayAndFiniteRetirement", "[model-child-pose-particles]")
{
    using namespace ClientEngineTests;

    auto settings {MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Render.ModelProjFactor, 32.0f);

    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("ChildProjectionRegressionLifecycle")};
    vector<pair<string, vector<uint8_t>>> resources {};
    AddModelChildPoseParticleFixtureResources(*source, resources);

    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    client->Resources.AddCustomSource(std::move(source));

    CapturingAppRender render {&settings};
    EffectManager effects {&settings, &client->Resources, &render};
    effects.LoadDefaultEffects();
    REQUIRE(effects.Effects.SkinnedModel);
    REQUIRE(effects.Effects.SkinnedModel->IsNeedProjBuf());
    REQUIRE(effects.Effects.SkinnedModel->IsNeedModelBuf());
    REQUIRE(effects.Effects.SkinnedModel->IsNeedModelAnimBuf());

    auto texture {render.CreateTexture({8, 8}, true, false)};
    ModelManager manager {&settings, &client->Resources, client.get(), &effects, &render, &client->GameTime, client.get(), [&texture](string_view) -> pair<nptr<RenderTexture>, frect32> { return {texture.as_nptr(), EffekseerFixtureAtlasRect}; }, []() { return false; }};

    hstring parent_bone {client->Hashes.to_hashed_string(ModelChildPoseParticleMeshPath)};
    hstring child_bone {client->Hashes.to_hashed_string(ModelChildPoseParticleChildMeshPath)};
    auto state {static_cast<CritterStateAnim>(1)};
    auto action {static_cast<CritterActionAnim>(1)};
    vec3 offset {4.0f, 0.0f, 0.0f};
    array<int32_t, MODEL_LAYERS_COUNT> child_layers {};
    child_layers[3] = 1;

    int32_t child_callbacks {0};
    int32_t control_callbacks {0};
    int32_t parent_control_callbacks {0};
    auto model {manager.CreateModel(ModelChildPoseParticleModelPath)};
    auto control {manager.CreateModel(ModelChildPoseParticleModelPath)};
    auto parent_control {manager.CreateModel(ModelChildPoseParticleModelPath)};
    REQUIRE(model);
    REQUIRE(control);
    REQUIRE(parent_control);

    auto prepare_fixture_model {[&](ptr<ModelInstance> instance) {
        instance->StartMeshGeneration();
        instance->PrepareFrameLayout();
        REQUIRE_FALSE(instance->FindBone(child_bone));
        (void)instance->PlayAnim(state, action, child_layers.data(), 0.0f, ModelAnimFlags::Freeze);
        instance->SetupFrame(isize32 {512, 512}, ipos32 {256, 384});
        instance->PoseSpriteFrame(false);
        REQUIRE(instance->FindBone(child_bone));

        auto parent_point {instance->GetBonePos(parent_bone, offset)};
        auto child_point {instance->GetBonePos(child_bone, offset)};
        REQUIRE(parent_point);
        REQUIRE(child_point);
        CAPTURE(parent_point->x, parent_point->y, child_point->x, child_point->y);
        REQUIRE(child_point != parent_point);
    }};

    prepare_fixture_model(model.get());
    prepare_fixture_model(control.get());
    prepare_fixture_model(parent_control.get());

    // All instances consume their construction interval on the same real timer frame
    client->GameTime.FrameAdvance(false);
    model->PoseSpriteFrame(true);
    control->PoseSpriteFrame(true);
    parent_control->PoseSpriteFrame(true);

    hstring callback_event {client->Hashes.to_hashed_string(ModelChildPoseParticleCallbackEvent)};
    model->SetAnimationEventCallback([&model, &child_callbacks, child_bone, offset, callback_event](hstring event_name, hstring event_bone) {
        ignore_unused(event_bone);

        if (event_name == callback_event) {
            child_callbacks++;

            model->RunParticle(ModelChildPoseParticleParticlePath, child_bone, offset);
        }
    });
    control->SetAnimationEventCallback([&control, &control_callbacks, child_bone, offset, callback_event](hstring event_name, hstring event_bone) {
        ignore_unused(event_bone);

        if (event_name == callback_event) {
            control_callbacks++;

            control->RunParticle(ModelChildPoseParticleParticlePath, child_bone, offset);
        }
    });
    parent_control->SetAnimationEventCallback([&parent_control, &parent_control_callbacks, parent_bone, offset, callback_event](hstring event_name, hstring event_bone) {
        ignore_unused(event_bone);

        if (event_name == callback_event) {
            parent_control_callbacks++;

            parent_control->RunParticle(ModelChildPoseParticleParticlePath, parent_bone, offset);
        }
    });

    auto play_once {[&](ptr<ModelInstance> instance) {
        (void)instance->PlayAnim(state, action, child_layers.data(), 0.0f, combine_enum(ModelAnimFlags::PlayOnce, ModelAnimFlags::NoSmooth), 1.0f);
        instance->SetupFrame(isize32 {512, 512}, ipos32 {256, 384});
        instance->PoseSpriteFrame(true);
    }};
    play_once(model.get());
    play_once(control.get());
    play_once(parent_control.get());

    // The pre-birth interval is longer than the five-frame effect life; the callback still births at zero age
    coarse_sleep(ModelChildPoseParticleAdvanceInterval);
    client->GameTime.FrameAdvance(false);
    REQUIRE(model->PrepareSceneFrame(1.0f));
    REQUIRE(control->PrepareSceneFrame(1.0f));
    REQUIRE(parent_control->PrepareSceneFrame(1.0f));
    REQUIRE(child_callbacks == 1);
    REQUIRE(control_callbacks == 1);
    REQUIRE(parent_control_callbacks == 1);

    string model_shader {effects.Effects.SkinnedModel->GetName()};
    mat44 first_projection {render.CreateOrthoMatrix(-50.0f, 200.0f, -75.0f, 175.0f, -10.0f, 10.0f)};
    mat44 second_projection {render.CreateOrthoMatrix(-20.0f, 300.0f, -35.0f, 225.0f, -15.0f, 20.0f)};

    auto first {CaptureModelChildPoseParticleDraw(render, effects, model_shader, model.get(), first_projection, child_bone, offset, child_callbacks)};
    auto control_first {CaptureModelChildPoseParticleDraw(render, effects, model_shader, control.get(), first_projection, child_bone, offset, control_callbacks)};
    auto parent_control_first {CaptureModelChildPoseParticleDraw(render, effects, model_shader, parent_control.get(), first_projection, parent_bone, offset, parent_control_callbacks)};
    REQUIRE(first.Particles.size() == 1);
    REQUIRE(control_first.Particles.size() == 1);
    REQUIRE(parent_control_first.Particles.size() == 1);
    CHECK(first.ParticleAttachmentCount == 1);
    CHECK(control_first.ParticleAttachmentCount == 1);
    CHECK(parent_control_first.ParticleAttachmentCount == 1);
    CHECK(first.CallbackCount == 1);
    CHECK(control_first.CallbackCount == 1);
    CHECK(parent_control_first.CallbackCount == 1);
    REQUIRE(first.ParticleAttachment);
    REQUIRE(control_first.ParticleAttachment);
    REQUIRE(parent_control_first.ParticleAttachment);
    CHECK(first.ParticleAttachment->Name == ModelChildPoseParticleParticlePath);
    CHECK(control_first.ParticleAttachment->Name == ModelChildPoseParticleParticlePath);
    CHECK(parent_control_first.ParticleAttachment->Name == ModelChildPoseParticleParticlePath);
    CHECK(first.ParticleAttachment->BoneName == child_bone);
    CHECK(control_first.ParticleAttachment->BoneName == child_bone);
    CHECK(parent_control_first.ParticleAttachment->BoneName == parent_bone);
    CHECK(first.ParticleAttachment->Move.x == offset.x);
    CHECK(control_first.ParticleAttachment->Move.x == offset.x);
    CHECK(parent_control_first.ParticleAttachment->Move.x == offset.x);
    REQUIRE(first.Anchor);
    REQUIRE(control_first.Anchor);
    REQUIRE(parent_control_first.Anchor);
    CAPTURE(first.PacketCenter.x, first.PacketCenter.y, first.PacketCenter.z, parent_control_first.PacketCenter.x, parent_control_first.PacketCenter.y, parent_control_first.PacketCenter.z);
    REQUIRE(glm::length(first.PacketCenter - parent_control_first.PacketCenter) > 0.01f);

    REQUIRE(first.Particles.front().Projection);
    bool first_matches_second {true};

    for (size_t i {0}; i < first.Particles.front().Projection->size(); i++) {
        first_matches_second = first_matches_second && (*first.Particles.front().Projection)[i] == glm::value_ptr(second_projection)[i];
    }

    CHECK_FALSE(first_matches_second);

    float32_t animation_duration {model->GetAnimDuration().to_sec<float32_t>()};
    REQUIRE(animation_duration > 0.0f);
    CHECK(animation_duration == Catch::Approx(1.0f));
    CHECK(control->GetAnimDuration() == model->GetAnimDuration());
    CHECK(parent_control->GetAnimDuration() == model->GetAnimDuration());
    CHECK(first.AnimAbsoluteTime > 0.0f);
    CHECK(first.AnimAbsoluteTime < animation_duration);
    CHECK(first.AnimNormalizedTime > 0.0f);
    CHECK(first.AnimNormalizedTime < 1.0f);
    CHECK(first.AnimAbsoluteTime == control_first.AnimAbsoluteTime);
    CHECK(first.AnimNormalizedTime == control_first.AnimNormalizedTime);
    CHECK(first.AnimAbsoluteTime == parent_control_first.AnimAbsoluteTime);
    CHECK(first.AnimNormalizedTime == parent_control_first.AnimNormalizedTime);

    auto second {CaptureModelChildPoseParticleDraw(render, effects, model_shader, model.get(), second_projection, child_bone, offset, child_callbacks)};
    auto third {CaptureModelChildPoseParticleDraw(render, effects, model_shader, model.get(), first_projection, child_bone, offset, child_callbacks)};
    REQUIRE(second.Particles.size() == 1);
    REQUIRE(third.Particles.size() == 1);
    CheckEffekseerDrawsEqual(first.Particles, second.Particles);
    CheckEffekseerDrawsEqual(first.Particles, third.Particles);
    CHECK(first.Particles.front().AtlasSubRect == second.Particles.front().AtlasSubRect);
    CHECK(first.Particles.front().AtlasSubRect == third.Particles.front().AtlasSubRect);
    CHECK(first.Particles.front().Sampling == second.Particles.front().Sampling);
    CHECK(first.Particles.front().Sampling == third.Particles.front().Sampling);
    CHECK(first.Particles.front().CullMode == second.Particles.front().CullMode);
    CHECK(first.Particles.front().CullMode == third.Particles.front().CullMode);
    CheckModelChildPoseParticlePacketFramesEqual(ModelChildPoseParticlePacketFrame {.Center = first.PacketCenter, .Right = first.PacketRight, .Up = first.PacketUp}, ModelChildPoseParticlePacketFrame {.Center = second.PacketCenter, .Right = second.PacketRight, .Up = second.PacketUp});
    CheckModelChildPoseParticlePacketFramesEqual(ModelChildPoseParticlePacketFrame {.Center = first.PacketCenter, .Right = first.PacketRight, .Up = first.PacketUp}, ModelChildPoseParticlePacketFrame {.Center = third.PacketCenter, .Right = third.PacketRight, .Up = third.PacketUp});
    CHECK(first.Particles.front().Projection.value() != second.Particles.front().Projection.value());
    CHECK(first.Particles.front().Projection.value() == third.Particles.front().Projection.value());
    CHECK(second.AnimAbsoluteTime == first.AnimAbsoluteTime);
    CHECK(second.AnimNormalizedTime == first.AnimNormalizedTime);
    CHECK(third.AnimAbsoluteTime == first.AnimAbsoluteTime);
    CHECK(third.AnimNormalizedTime == first.AnimNormalizedTime);
    CHECK(second.ParticleAttachmentCount == 1);
    CHECK(third.ParticleAttachmentCount == 1);
    CHECK(second.CallbackCount == 1);
    CHECK(third.CallbackCount == 1);
    CHECK(second.Anchor == first.Anchor);
    CHECK(third.Anchor == first.Anchor);
    CHECK(second.ModelDirection == first.ModelDirection);
    CHECK(third.ModelDirection == first.ModelDirection);
    CHECK(second.MeshVertexCount == first.MeshVertexCount);
    CHECK(third.MeshVertexCount == first.MeshVertexCount);
    CHECK(second.MeshIndexCount == first.MeshIndexCount);
    CHECK(third.MeshIndexCount == first.MeshIndexCount);
    REQUIRE(second.ParticleAttachment);
    REQUIRE(third.ParticleAttachment);
    CHECK(second.ParticleAttachment->BoneName == child_bone);
    CHECK(third.ParticleAttachment->BoneName == child_bone);

    // The attached numeric age has no public getter; a later advancing preparation retires the repeated and control effects
    coarse_sleep(ModelChildPoseParticleAdvanceInterval);
    client->GameTime.FrameAdvance(false);
    REQUIRE(model->PrepareSceneFrame(1.0f));
    REQUIRE(control->PrepareSceneFrame(1.0f));
    REQUIRE(parent_control->PrepareSceneFrame(1.0f));
    auto retired {CaptureModelChildPoseParticleDraw(render, effects, model_shader, model.get(), first_projection, child_bone, offset, child_callbacks)};
    auto control_retired {CaptureModelChildPoseParticleDraw(render, effects, model_shader, control.get(), first_projection, child_bone, offset, control_callbacks)};
    auto parent_control_retired {CaptureModelChildPoseParticleDraw(render, effects, model_shader, parent_control.get(), first_projection, parent_bone, offset, parent_control_callbacks)};
    REQUIRE(retired.Particles.empty());
    REQUIRE(control_retired.Particles.empty());
    REQUIRE(parent_control_retired.Particles.empty());
    CHECK(retired.ParticleAttachmentCount == 0);
    CHECK(control_retired.ParticleAttachmentCount == 0);
    CHECK(parent_control_retired.ParticleAttachmentCount == 0);
    CHECK(retired.CallbackCount == 1);
    CHECK(control_retired.CallbackCount == 1);
    CHECK(parent_control_retired.CallbackCount == 1);
    CHECK(retired.AnimAbsoluteTime > first.AnimAbsoluteTime);
    CHECK(control_retired.AnimAbsoluteTime > control_first.AnimAbsoluteTime);
    CHECK(parent_control_retired.AnimAbsoluteTime > parent_control_first.AnimAbsoluteTime);
    CHECK(retired.AnimNormalizedTime > first.AnimNormalizedTime);
    CHECK(retired.AnimAbsoluteTime <= animation_duration);
    CHECK(retired.AnimAbsoluteTime == control_retired.AnimAbsoluteTime);
    CHECK(retired.AnimAbsoluteTime == parent_control_retired.AnimAbsoluteTime);
    CHECK(retired.AnimNormalizedTime == control_retired.AnimNormalizedTime);
    CHECK(retired.AnimNormalizedTime == parent_control_retired.AnimNormalizedTime);
    CHECK(retired.MeshVertexCount == first.MeshVertexCount);
    CHECK(control_retired.MeshVertexCount == control_first.MeshVertexCount);
    CHECK(parent_control_retired.MeshVertexCount == parent_control_first.MeshVertexCount);
    REQUIRE(retired.Anchor);
    REQUIRE(control_retired.Anchor);
    REQUIRE(parent_control_retired.Anchor);
    REQUIRE(model->FindBone(parent_bone));
    REQUIRE(model->FindBone(child_bone));
    REQUIRE(control->FindBone(parent_bone));
    REQUIRE(control->FindBone(child_bone));
    REQUIRE(parent_control->FindBone(parent_bone));
    REQUIRE(parent_control->FindBone(child_bone));

    model->SetAnimationEventCallback({});
    control->SetAnimationEventCallback({});
    parent_control->SetAnimationEventCallback({});
}

TEST_CASE("ModelChildPoseParticleRegressionChildRemovalAndParentReuse", "[model-child-pose-particles]")
{
    using namespace ClientEngineTests;

    auto settings {MakeClientTestSettings()};
    BakerTests::OverrideSetting(settings.Render.ModelProjFactor, 32.0f);

    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("ChildProjectionRegressionRemoval")};
    vector<pair<string, vector<uint8_t>>> resources {};
    AddModelChildPoseParticleFixtureResources(*source, resources);

    auto client {MakeClientEngine(settings, MakeClientTestResources(std::move(resources)))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    client->Resources.AddCustomSource(std::move(source));

    CapturingAppRender render {&settings};
    EffectManager effects {&settings, &client->Resources, &render};
    effects.LoadDefaultEffects();
    REQUIRE(effects.Effects.SkinnedModel);
    REQUIRE(effects.Effects.SkinnedModel->IsNeedProjBuf());
    REQUIRE(effects.Effects.SkinnedModel->IsNeedModelBuf());
    REQUIRE(effects.Effects.SkinnedModel->IsNeedModelAnimBuf());

    auto texture {render.CreateTexture({8, 8}, true, false)};
    ModelManager manager {&settings, &client->Resources, client.get(), &effects, &render, &client->GameTime, client.get(), [&texture](string_view) -> pair<nptr<RenderTexture>, frect32> { return {texture.as_nptr(), EffekseerFixtureAtlasRect}; }, []() { return false; }};

    hstring parent_bone {client->Hashes.to_hashed_string(ModelChildPoseParticleMeshPath)};
    hstring child_bone {client->Hashes.to_hashed_string(ModelChildPoseParticleChildMeshPath)};
    auto state {static_cast<CritterStateAnim>(1)};
    auto action {static_cast<CritterActionAnim>(1)};
    vec3 offset {4.0f, 0.0f, 0.0f};
    array<int32_t, MODEL_LAYERS_COUNT> child_layers {};
    array<int32_t, MODEL_LAYERS_COUNT> no_layers {};
    child_layers[3] = 1;

    int32_t callbacks {0};
    auto model {manager.CreateModel(ModelChildPoseParticleModelPath)};
    REQUIRE(model);
    model->StartMeshGeneration();
    model->PrepareFrameLayout();
    REQUIRE_FALSE(model->FindBone(child_bone));
    (void)model->PlayAnim(state, action, child_layers.data(), 0.0f, ModelAnimFlags::Freeze);
    model->SetupFrame(isize32 {512, 512}, ipos32 {256, 384});
    model->PoseSpriteFrame(false);
    REQUIRE(model->FindBone(child_bone));
    auto parent_point {model->GetBonePos(parent_bone, offset)};
    auto child_point {model->GetBonePos(child_bone, offset)};
    REQUIRE(parent_point);
    REQUIRE(child_point);
    REQUIRE(child_point != parent_point);

    client->GameTime.FrameAdvance(false);
    model->PoseSpriteFrame(true);

    string model_shader {effects.Effects.SkinnedModel->GetName()};
    mat44 first_projection {render.CreateOrthoMatrix(-50.0f, 200.0f, -75.0f, 175.0f, -10.0f, 10.0f)};

    CHECK(CountModelChildPoseParticleParticleAttachments(*model) == 0);
    model->RunParticle(ModelChildPoseParticleParticlePath, client->Hashes.to_hashed_string("MissingChildProjectionBone"), offset);
    CHECK(CountModelChildPoseParticleParticleAttachments(*model) == 0);

    REQUIRE(model->PrepareSceneFrame(1.0f));
    auto missing {CaptureModelChildPoseParticleDraw(render, effects, model_shader, model.get(), first_projection, child_bone, offset, callbacks)};
    CHECK(missing.ParticleAttachmentCount == 0);
    CHECK(missing.Particles.empty());

    // The next ordinary RunParticle is the one-shot callback below and must add exactly the accepted child effect
    hstring callback_event {client->Hashes.to_hashed_string(ModelChildPoseParticleCallbackEvent)};
    model->SetAnimationEventCallback([&model, &callbacks, child_bone, offset, callback_event](hstring event_name, hstring event_bone) {
        ignore_unused(event_bone);

        if (event_name == callback_event) {
            callbacks++;

            model->RunParticle(ModelChildPoseParticleParticlePath, child_bone, offset);
        }
    });
    (void)model->PlayAnim(state, action, child_layers.data(), 0.0f, combine_enum(ModelAnimFlags::PlayOnce, ModelAnimFlags::NoSmooth), 1.0f);
    model->SetupFrame(isize32 {512, 512}, ipos32 {256, 384});
    model->PoseSpriteFrame(true);

    coarse_sleep(ModelChildPoseParticleAdvanceInterval);
    client->GameTime.FrameAdvance(false);
    REQUIRE(model->PrepareSceneFrame(1.0f));
    REQUIRE(callbacks == 1);

    auto live {CaptureModelChildPoseParticleDraw(render, effects, model_shader, model.get(), first_projection, child_bone, offset, callbacks)};
    REQUIRE(live.Particles.size() == 1);
    CHECK(live.ParticleAttachmentCount == 1);
    CHECK(live.CallbackCount == 1);
    REQUIRE(live.ParticleAttachment);
    CHECK(live.ParticleAttachment->Name == ModelChildPoseParticleParticlePath);
    CHECK(live.ParticleAttachment->BoneName == child_bone);

    // Drop the one-shot callback before the intentional layer switch so it cannot create a second effect
    model->SetAnimationEventCallback({});
    (void)model->PlayAnim(state, action, no_layers.data(), 0.0f, ModelAnimFlags::Freeze);
    model->SetupFrame(isize32 {512, 512}, ipos32 {256, 384});
    REQUIRE(model->PrepareSceneFrame(1.0f));
    auto removed {CaptureModelChildPoseParticleDraw(render, effects, model_shader, model.get(), first_projection, parent_bone, offset, callbacks)};
    CHECK_FALSE(model->FindBone(child_bone));
    CHECK_FALSE(model->GetBonePos(child_bone, offset));
    CHECK(removed.AttachPoints.empty());
    CHECK(removed.ParticleAttachmentCount == 0);
    CHECK(removed.Particles.empty());
    CHECK(removed.CallbackCount == 1);
    REQUIRE(removed.Anchor);
    REQUIRE(model->FindBone(parent_bone));

    model->RunParticle(ModelChildPoseParticleParticlePath, parent_bone, offset);
    REQUIRE(model->PrepareSceneFrame(1.0f));
    auto reused {CaptureModelChildPoseParticleDraw(render, effects, model_shader, model.get(), first_projection, parent_bone, offset, callbacks)};
    REQUIRE(reused.Particles.size() == 1);
    CHECK(reused.ParticleAttachmentCount == 1);
    CHECK(reused.CallbackCount == 1);
    REQUIRE(reused.ParticleAttachment);
    CHECK(reused.ParticleAttachment->Name == ModelChildPoseParticleParticlePath);
    CHECK(reused.ParticleAttachment->BoneName == parent_bone);
    CHECK(reused.ParticleAttachment->Move.x == offset.x);
    REQUIRE(reused.Anchor);
    CHECK_FALSE(model->FindBone(child_bone));
    CHECK_FALSE(model->GetBonePos(child_bone, offset));
    CHECK(reused.MeshVertexCount != 0);
    CHECK(reused.MeshIndexCount != 0);

    // Direct child-target control on an independent instance; no callback is armed on this probe
    auto child_probe {manager.CreateModel(ModelChildPoseParticleModelPath)};
    REQUIRE(child_probe);
    child_probe->StartMeshGeneration();
    child_probe->PrepareFrameLayout();
    REQUIRE_FALSE(child_probe->FindBone(child_bone));
    (void)child_probe->PlayAnim(state, action, child_layers.data(), 0.0f, ModelAnimFlags::Freeze);
    child_probe->SetupFrame(isize32 {512, 512}, ipos32 {256, 384});
    child_probe->PoseSpriteFrame(false);
    REQUIRE(child_probe->FindBone(child_bone));
    CHECK(CountModelChildPoseParticleParticleAttachments(*child_probe) == 0);
    child_probe->RunParticle(ModelChildPoseParticleParticlePath, client->Hashes.to_hashed_string("MissingChildProjectionBone"), offset);
    CHECK(CountModelChildPoseParticleParticleAttachments(*child_probe) == 0);
    REQUIRE(child_probe->PrepareSceneFrame(1.0f));
    auto empty_probe {CaptureModelChildPoseParticleDraw(render, effects, model_shader, child_probe.get(), first_projection, child_bone, offset, 0)};
    CHECK(empty_probe.ParticleAttachmentCount == 0);
    CHECK(empty_probe.Particles.empty());

    child_probe->RunParticle(ModelChildPoseParticleParticlePath, child_bone, offset);
    REQUIRE(child_probe->PrepareSceneFrame(1.0f));
    auto child_live {CaptureModelChildPoseParticleDraw(render, effects, model_shader, child_probe.get(), first_projection, child_bone, offset, 0)};
    CHECK(child_live.ParticleAttachmentCount == 1);
    REQUIRE(child_live.Particles.size() == 1);
    REQUIRE(child_live.ParticleAttachment);
    CHECK(child_live.ParticleAttachment->BoneName == child_bone);
}

enum class EffekseerManagerFailureMode
{
    Observe,
    WrongAlignment,
    BadAlloc,
    Unexpected,
};

static void RunEffekseerManagerFailureCase(EffekseerManagerFailureMode mode, const char* label)
{
    EffekseerRuntimeTestRig rig {};
    unique_ptr<ParticleRuntimeSystem> system {rig.CreateSystem()};
    system->Setup(MakeEffekseerIdentitySetup());
    system->Update(1.0f / 60.0f);
    REQUIRE(system->IsActive());
    rig.ClearDraws();
    system->Draw();
    REQUIRE_FALSE(rig.GetDraws().empty());

    using AlignedFunction = void* (*)(uint32_t, uint32_t);
    Effekseer::AlignedMallocFunc original {Effekseer::GetAlignedMallocFunc()};
    auto original_target {original.target<AlignedFunction>()};
    REQUIRE(original_target != nullptr);
    AlignedFunction original_function {*original_target};
    uint32_t target_size {numeric_cast<uint32_t>(sizeof(Effekseer::InstanceGlobal))};
    uint32_t target_alignment {mode == EffekseerManagerFailureMode::WrongAlignment ? 17u : 16u};
    uint32_t size_calls {0};
    uint32_t matched_calls {0};
    uint32_t throws {0};

    std::fprintf(stderr, "EFFEKSEER_MANAGER_FAILURE ready mode=%s active=1 draws=%zu size=%u target_align=%u\n", label, rig.GetDraws().size(), target_size, target_alignment);
    std::fflush(stderr);

    {
        auto restore {scope_exit([original_function, label, &size_calls, &matched_calls, &throws]() noexcept {
            Effekseer::SetAlignedMallocFunc(original_function);
            Effekseer::AlignedMallocFunc restored {Effekseer::GetAlignedMallocFunc()};
            auto restored_target {restored.target<AlignedFunction>()};
            bool same {restored_target != nullptr && *restored_target == original_function};
            std::fprintf(stderr, "EFFEKSEER_MANAGER_FAILURE restore mode=%s same=%u size_calls=%u matched=%u throws=%u\n", label, same ? 1u : 0u, size_calls, matched_calls, throws);
            std::fflush(stderr);
        })};

        Effekseer::SetAlignedMallocFunc([&](uint32_t size, uint32_t alignment) -> void* {
            if (size == target_size) {
                size_calls++;
                std::fprintf(stderr, "EFFEKSEER_MANAGER_FAILURE hook mode=%s size=%u align=%u ordinal=%u\n", label, size, alignment, size_calls);
                std::fflush(stderr);

                if (alignment == target_alignment) {
                    matched_calls++;

                    if (mode == EffekseerManagerFailureMode::BadAlloc || mode == EffekseerManagerFailureMode::Unexpected) {
                        throws++;
                        std::fprintf(stderr, "EFFEKSEER_MANAGER_FAILURE throwing mode=%s matched=%u throws=%u\n", label, matched_calls, throws);
                        std::fflush(stderr);

                        if (mode == EffekseerManagerFailureMode::BadAlloc) {
                            throw std::bad_alloc {};
                        }

                        throw std::runtime_error {"Controlled Effekseer manager failure"};
                    }
                }
            }

            return original_function(size, alignment);
        });

        std::fprintf(stderr, "EFFEKSEER_MANAGER_FAILURE before_respawn mode=%s\n", label);
        std::fflush(stderr);
        system->Respawn(811);
        std::fprintf(stderr, "EFFEKSEER_MANAGER_FAILURE after_respawn mode=%s\n", label);
        std::fflush(stderr);
    }

    REQUIRE(size_calls == 1);
    REQUIRE(throws == 0);
    REQUIRE(matched_calls == (mode == EffekseerManagerFailureMode::WrongAlignment ? 0u : 1u));
    REQUIRE((mode == EffekseerManagerFailureMode::Observe || mode == EffekseerManagerFailureMode::WrongAlignment));

    Effekseer::AlignedMallocFunc restored {Effekseer::GetAlignedMallocFunc()};
    auto restored_target {restored.target<AlignedFunction>()};
    REQUIRE(restored_target != nullptr);
    REQUIRE(*restored_target == original_function);
    REQUIRE(system->IsActive());
    system->Update(1.0f / 60.0f);
    rig.ClearDraws();
    system->Draw();
    REQUIRE_FALSE(rig.GetDraws().empty());
    std::fprintf(stderr, "EFFEKSEER_MANAGER_FAILURE completed mode=%s active=1 draws=%zu restored=1\n", label, rig.GetDraws().size());
    std::fflush(stderr);
}

TEST_CASE("EffekseerManagerFailurePolicy", "[.effekseer-manager-failure]")
{
    SECTION("ordinary_respawn")
    {
        RunEffekseerManagerFailureCase(EffekseerManagerFailureMode::Observe, "ordinary");
    }

    SECTION("wrong_alignment_control")
    {
        RunEffekseerManagerFailureCase(EffekseerManagerFailureMode::WrongAlignment, "wrong_alignment");
    }

    SECTION("throw_bad_alloc")
    {
        RunEffekseerManagerFailureCase(EffekseerManagerFailureMode::BadAlloc, "bad_alloc");
    }

    SECTION("throw_unexpected")
    {
        RunEffekseerManagerFailureCase(EffekseerManagerFailureMode::Unexpected, "unexpected");
    }
}

#endif

FO_END_NAMESPACE
