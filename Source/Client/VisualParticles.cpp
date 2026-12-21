// FOnline Engine
// SPDX-License-Identifier: MIT

#include "VisualParticles.h"

FO_BEGIN_NAMESPACE

static constexpr timespan FORCED_PARTICLE_UPDATE_MIN_TIME {std::chrono::milliseconds {1}};

class ParticleManager::Impl
{
public:
    explicit Impl(const ParticleRuntimeServices& services);

    [[nodiscard]] auto FindBackend(string_view ext) -> nptr<ParticleRuntimeBackend>;
    [[nodiscard]] auto FindBackend(string_view ext) const -> nptr<const ParticleRuntimeBackend>;
    [[nodiscard]] auto GetExtensions() const -> vector<string>;

    void InvalidateResource(string_view name);

private:
    vector<unique_ptr<ParticleRuntimeBackend>> _backends;
};

ParticleManager::Impl::Impl(const ParticleRuntimeServices& services) :
    _backends {CreateParticleRuntimeBackends(services)}
{
    unordered_set<string> registered_exts {};

    for (const auto& backend : _backends) {
        vector<string> exts {backend->GetExtensions()};

        FO_VERIFY_AND_THROW(!exts.empty(), "Particle runtime backend does not declare any resource extensions");

        for (const string& ext : exts) {
            FO_VERIFY_AND_THROW(!ext.empty(), "Particle runtime backend declares an empty resource extension");

            auto [it, inserted] {registered_exts.emplace(ext)};
            ignore_unused(it);
            FO_VERIFY_AND_THROW(inserted, "Particle resource extension is handled by more than one runtime backend", ext);
        }
    }
}

auto ParticleManager::Impl::FindBackend(string_view ext) -> nptr<ParticleRuntimeBackend>
{
    for (auto& backend_owner : _backends) {
        auto backend {backend_owner.as_ptr()};
        vector<string> exts {backend->GetExtensions()};

        if (std::ranges::find(exts, ext) != exts.end()) {
            return backend;
        }
    }

    return nullptr;
}

auto ParticleManager::Impl::FindBackend(string_view ext) const -> nptr<const ParticleRuntimeBackend>
{
    for (const auto& backend_owner : _backends) {
        auto backend {backend_owner.as_ptr()};
        vector<string> exts {backend->GetExtensions()};

        if (std::ranges::find(exts, ext) != exts.end()) {
            return backend;
        }
    }

    return nullptr;
}

auto ParticleManager::Impl::GetExtensions() const -> vector<string>
{
    vector<string> exts {};

    for (const auto& backend_owner : _backends) {
        vector<string> backend_exts {backend_owner->GetExtensions()};
        exts.insert(exts.end(), backend_exts.begin(), backend_exts.end());
    }

    return exts;
}

void ParticleManager::Impl::InvalidateResource(string_view name)
{
    for (auto& backend_owner : _backends) {
        backend_owner->InvalidateResource(name);
    }
}

ParticleManager::ParticleManager(ptr<RenderSettings> settings, ptr<EffectManager> effect_mngr, ptr<IAppRender> render, ptr<FileSystem> resources, ptr<GameTimer> game_time, ParticleTextureLoader tex_loader, ParticleWireframeQuery draw_wireframe, ParticleSceneBackgroundProvider scene_background_provider, nptr<WorkScheduler> work_scheduler) :
    _impl {safe_alloc::make_unique<Impl>(ParticleRuntimeServices {.EffectMngr = effect_mngr, .Render = render, .Resources = resources, .TextureLoader = std::move(tex_loader), .SceneBackgroundProvider = std::move(scene_background_provider), .Settings = settings, .DrawWireframe = std::move(draw_wireframe), .Scheduler = work_scheduler})},
    _settings {settings},
    _gameTime {game_time}
{
    if (_settings->Render.Animation3dFPS != 0) {
        _animUpdateThreshold = std::chrono::milliseconds {iround<int32_t>(1000.0f / numeric_cast<float32_t>(_settings->Render.Animation3dFPS))};
    }

    for (const string& entry : _settings->Render.ParticleWindResponses) {
        vector<string_view> parts {strvex(entry).split(',')};
        FO_VERIFY_AND_THROW(parts.size() == 2, "Particle wind response entry must be 'path,response'", entry);

        string path {strvex(parts[0]).trim().str()};
        strvex response_text {parts[1]};
        response_text.trim();
        FO_VERIFY_AND_THROW(!path.empty(), "Particle wind response path is empty", entry);
        FO_VERIFY_AND_THROW(response_text.is_number(), "Particle wind response is not a number", entry);

        float32_t response {response_text.to_float32()};
        FO_VERIFY_AND_THROW(std::isfinite(response) && response >= 0.0f, "Particle wind response must be finite and non-negative", entry, response);

        auto [it, inserted] {_windResponses.emplace(path, response)};
        ignore_unused(it);
        FO_VERIFY_AND_THROW(inserted, "Particle wind response is listed more than once", path);
    }
}

ParticleManager::~ParticleManager()
{
}

auto ParticleManager::GetExtensions() const -> vector<string>
{
    return _impl->GetExtensions();
}

auto ParticleManager::GetWindResponse(string_view name) const -> float32_t
{
    auto it {_windResponses.find(name)};

    return it != _windResponses.end() ? it->second : 0.0f;
}

void ParticleManager::InvalidateResource(string_view name)
{
    _impl->InvalidateResource(name);
}

void ParticleManager::SetWind(vec3 velocity)
{
    FO_VERIFY_AND_THROW(std::isfinite(velocity.x) && std::isfinite(velocity.y) && std::isfinite(velocity.z), "Particle wind must be finite", velocity.x, velocity.y, velocity.z);

    // Systems pick the new velocity up at their next update, so the wind never moves particles retroactively
    _wind = velocity;
}

auto ParticleManager::CreateParticle(string_view name) -> optional<ParticleSystem>
{
    string ext {static_cast<string&&>(strex(name).get_file_extension())};
    auto backend {_impl->FindBackend(ext)};

    if (!backend) {
        logging::write(logging::type::warning, "Particle resource '{}' has an unsupported extension", name);
        return {};
    }

    auto runtime_system {backend->Create(name)};

    if (!runtime_system) {
        return {};
    }

    ParticleSystem particles {this, runtime_system.take_not_null(), GetWindResponse(name)};
    return std::move(particles);
}

ParticleSystem::ParticleSystem(ptr<ParticleManager> particle_mngr, unique_ptr<ParticleRuntimeSystem>&& runtime_system, float32_t wind_response) :
    _runtimeSystem {std::move(runtime_system)},
    _particleMngr {particle_mngr},
    _windResponse {wind_response}
{
    ResetTiming();
}

ParticleSystem::ParticleSystem(ParticleSystem&&) noexcept = default;

ParticleSystem::~ParticleSystem()
{
}

auto ParticleSystem::GetRuntimeSystem() -> ptr<ParticleRuntimeSystem>
{
    return _runtimeSystem;
}

auto ParticleSystem::GetRuntimeSystem() const -> ptr<const ParticleRuntimeSystem>
{
    return _runtimeSystem;
}

auto ParticleSystem::IsActive() const -> bool
{
    return _runtimeSystem->IsActive();
}

auto ParticleSystem::GetElapsedTime() const -> timespan
{
    return _elapsedTime;
}

auto ParticleSystem::GetDrawInScene() const -> bool
{
    return _runtimeSystem->GetDrawInScene();
}

auto ParticleSystem::GetBakedBounds() const -> optional<ParticleBounds3D>
{
    return _runtimeSystem->GetBakedBounds();
}

auto ParticleSystem::GetLiveBounds() const noexcept -> optional<ParticleBounds3D>
{
    return _runtimeSystem->GetLiveBounds();
}

auto ParticleSystem::ComputeSpriteFrame(const RenderSettings& settings) const -> ParticleSpriteFrame
{
    // The box corners are projected through the map camera tilt and then grown by the billboard radius, which is a
    // view-plane length the tilt must not touch; an effect that showed no particle falls back to a default square
    optional<ParticleBounds3D> baked {GetBakedBounds()};
    float32_t proj_factor {settings.Render.ModelProjFactor};
    ParticleSpriteFrame layout {};

    if (!baked) {
        layout.DrawSize = {settings.Render.DefaultParticleDrawWidth, settings.Render.DefaultParticleDrawHeight};
        layout.Offset = {0, settings.Render.DefaultParticleDrawHeight / 4};
        layout.ProjHeight = numeric_cast<float32_t>(layout.DrawSize.height) / proj_factor;
        layout.ProjWidth = numeric_cast<float32_t>(layout.DrawSize.width) / proj_factor;
        layout.World = glm::translate(mat44 {1.0f}, vec3 {layout.ProjWidth / 2.0f, layout.ProjHeight / 4.0f, 0.0f});
        return layout;
    }

    float32_t cos_a {std::cos(settings.Geometry.MapCameraAngle * DEG_TO_RAD_FLOAT)};
    float32_t sin_a {std::sin(settings.Geometry.MapCameraAngle * DEG_TO_RAD_FLOAT)};
    float32_t min_x {std::numeric_limits<float32_t>::max()};
    float32_t max_x {std::numeric_limits<float32_t>::lowest()};
    float32_t min_y {std::numeric_limits<float32_t>::max()};
    float32_t max_y {std::numeric_limits<float32_t>::lowest()};

    for (uint32_t corner_index {0}; corner_index < 8; corner_index++) {
        float32_t cx {(corner_index & 1U) != 0 ? baked->PositionMax.x : baked->PositionMin.x};
        float32_t cy {(corner_index & 2U) != 0 ? baked->PositionMax.y : baked->PositionMin.y};
        float32_t cz {(corner_index & 4U) != 0 ? baked->PositionMax.z : baked->PositionMin.z};
        float32_t view_y {cy * cos_a - cz * sin_a};
        min_x = std::min(min_x, cx);
        max_x = std::max(max_x, cx);
        min_y = std::min(min_y, view_y);
        max_y = std::max(max_y, view_y);
    }

    // A small margin so anti-aliased edges are not clipped by the tight frame, plus the billboard radius: the quad
    // faces the camera, so its half-extent applies to both frame axes and is added once, after the tilt
    float32_t margin {2.0f / proj_factor + baked->BillboardRadius};
    min_x -= margin;
    max_x += margin;
    min_y -= margin;
    max_y += margin;

    layout.ProjWidth = max_x - min_x;
    layout.ProjHeight = max_y - min_y;
    layout.DrawSize = {std::max(2, iround<int32_t>(layout.ProjWidth * proj_factor)), std::max(2, iround<int32_t>(layout.ProjHeight * proj_factor))};

    // tilt(translate(T)).xy = (T.x, T.y*cos - T.z*sin); with T.z = 0 the box min corner maps to the frame origin
    layout.World = glm::translate(mat44 {1.0f}, vec3 {-min_x, -min_y / cos_a, 0.0f});

    // Root convention is root = (width/2 - offset.x, height - offset.y) from the top-left; the emitter projects to
    // (-min_x, -min_y) world units from the box origin, i.e. those pixels from the frame's left and bottom
    int32_t emitter_px_x {iround<int32_t>(-min_x * proj_factor)};
    int32_t emitter_px_y {iround<int32_t>(-min_y * proj_factor)};
    layout.Offset = {layout.DrawSize.width / 2 - emitter_px_x, emitter_px_y};

    return layout;
}

void ParticleSystem::RebaseWorldParticles(vec3 delta) noexcept
{
    _runtimeSystem->RebaseWorldParticles(delta);
}

void ParticleSystem::SetWindTransform(const mat44& wind_to_placement)
{
    _windTransform = wind_to_placement;
}

auto ParticleSystem::GetTime() const -> nanotime
{
    return _particleMngr->_gameTime->GetFrameTime();
}

auto ParticleSystem::NeedDraw() const -> bool
{
    return _renderPending && (!IsActive() || GetTime() - _lastRenderTime >= _particleMngr->_animUpdateThreshold);
}

void ParticleSystem::Setup(const mat44& proj, const mat44& world, const vec3& pos_offset, float32_t look_dir_angle, const vec3& view_offset, bool tilt_in_proj)
{
    _runtimeSetup = ParticleRuntimeSetup {
        .Projection = proj,
        .World = world,
        .PositionOffset = pos_offset,
        .ViewOffset = view_offset,
        .LookDirectionAngle = look_dir_angle,
        .Scale = _scale,
        .MapCameraAngle = _particleMngr->_settings->Geometry.MapCameraAngle,
        .TiltInProjection = tilt_in_proj,
    };

    if (IsActive()) {
        ApplyRuntimeSetup();
    }
}

void ParticleSystem::Prewarm()
{
    if (!IsActive()) {
        return;
    }

    ApplyWind();

    float32_t elapsed_seconds {_runtimeSystem->Prewarm()};
    float64_t elapsed_nanoseconds {numeric_cast<float64_t>(elapsed_seconds) * 1e9};
    FO_STRONG_ASSERT(std::isfinite(elapsed_nanoseconds) && elapsed_nanoseconds >= 0.0 && elapsed_nanoseconds < numeric_cast<float64_t>(std::numeric_limits<int64_t>::max()), "Particle runtime returned an invalid prewarm duration", elapsed_seconds);

    timespan elapsed {numeric_cast<int64_t>(std::llround(elapsed_nanoseconds))};
    FO_STRONG_ASSERT(elapsed.nanoseconds() <= std::numeric_limits<int64_t>::max() - _elapsedTime.nanoseconds(), "Particle prewarm duration exceeds the elapsed-time range");

    _elapsedTime += elapsed;
    _forceDraw = true;
    _renderPending = true;
    _lastUpdateTime = GetTime();
}

void ParticleSystem::Respawn()
{
    _runtimeSystem->Respawn(std::nullopt);

    if (IsActive() && _runtimeSetup) {
        ApplyRuntimeSetup();
    }

    ResetTiming();
}

auto ParticleSystem::Respawn(int32_t seed) -> bool
{
    _runtimeSystem->Respawn(seed);

    if (IsActive() && _runtimeSetup) {
        ApplyRuntimeSetup();
    }

    ResetTiming();
    return IsActive();
}

void ParticleSystem::Update()
{
    Update(GetUpdateDelta());
}

auto ParticleSystem::CanUpdateCpu() const noexcept -> bool
{
    return _runtimeSystem->CanUpdateCpu();
}

auto ParticleSystem::PrepareCpuUpdate() -> timespan
{
    return GetUpdateDelta();
}

auto ParticleSystem::PrepareCpuUpdate(timespan elapsed) -> timespan
{
    FO_VERIFY_AND_THROW(elapsed >= timespan::zero, "Particle update duration must be non-negative", elapsed);

    if (IsActive()) {
        (void)checked_add(_elapsedTime.nanoseconds(), elapsed.nanoseconds());

        // The external velocity is runtime state, so the owner sets it before a worker advances the particles
        ApplyWind();
    }

    return elapsed;
}

auto ParticleSystem::GetUpdateDelta() -> timespan
{
    nanotime time = GetTime();
    timespan elapsed = time - _lastUpdateTime;

    if (_forceDraw && elapsed <= timespan::zero) {
        elapsed = std::max(_particleMngr->_animUpdateThreshold, FORCED_PARTICLE_UPDATE_MIN_TIME);
    }

    elapsed = PrepareCpuUpdate(elapsed);
    _lastUpdateTime = time;

    return elapsed;
}

void ParticleSystem::Update(timespan elapsed)
{
    elapsed = PrepareCpuUpdate(elapsed);

    if (!IsActive()) {
        return;
    }

    _runtimeSystem->Update(elapsed.to_sec<float32_t>());
    CommitUpdate(elapsed);
}

void ParticleSystem::CommitCpuUpdate(timespan elapsed, const CpuUpdateDiagnostics& result)
{
    _runtimeSystem->CommitCpuUpdate(result);
    CommitUpdate(elapsed);
}

void ParticleSystem::CommitUpdate(timespan elapsed)
{
    bool is_active = _runtimeSystem->IsActive();

    if (elapsed > timespan::zero || !is_active) {
        _renderPending = true;
    }

    _elapsedTime = timespan {checked_add(_elapsedTime.nanoseconds(), elapsed.nanoseconds())};
}

void ParticleSystem::RefreshRenderTransform()
{
    _runtimeSystem->RefreshRenderTransform();
}

void ParticleSystem::Draw()
{
    _lastRenderTime = GetTime();
    _forceDraw = false;
    _renderPending = false;
    _runtimeSystem->Draw();
}

void ParticleSystem::SetScale(float32_t scale)
{
    FO_VERIFY_AND_THROW(std::isfinite(scale) && scale > 0.0f, "Particle scale must be finite and positive", scale);

    _scale = scale;

    if (_runtimeSetup) {
        _runtimeSetup->Scale = scale;

        if (IsActive()) {
            ApplyRuntimeSetup();
            _runtimeSystem->RefreshRenderTransform();
            _forceDraw = true;
            _renderPending = true;
        }
    }
}

void ParticleSystem::ApplyRuntimeSetup()
{
    FO_VERIFY_AND_THROW(_runtimeSetup, "Particle runtime setup is missing");
    _runtimeSystem->Setup(*_runtimeSetup);
}

void ParticleSystem::ApplyWind()
{
    vec3 velocity {};

    if (_windResponse != 0.0f) {
        velocity = vec3 {_windTransform * glm::vec4 {_particleMngr->_wind * _windResponse, 0.0f}};
    }

    _runtimeSystem->SetExternalVelocity(velocity);
}

void ParticleSystem::ResetTiming()
{
    _elapsedTime = {};
    _forceDraw = true;
    _renderPending = true;
    _lastUpdateTime = GetTime();
    _lastRenderTime = _lastUpdateTime;
}

FO_END_NAMESPACE
