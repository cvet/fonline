// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "EffectManager.h"
#include "FileSystem.h"
#include "ParticleRuntime.h"
#include "Rendering.h"
#include "Settings.h"
#include "Timer.h"

FO_BEGIN_NAMESPACE

class ParticleManager;

// Sprite-frame layout derived from a particle's baked bounds: the atlas frame size in pixels, the root offset within
// it, the ortho extent in world units, and the world transform that seats the effect inside the frame
struct ParticleSpriteFrame
{
    isize32 DrawSize {};
    ipos32 Offset {};
    float32_t ProjWidth {};
    float32_t ProjHeight {};
    mat44 World {1.0f};
};

class ParticleSystem final
{
    friend class ParticleManager;
    friend class safe_alloc;

public:
    ParticleSystem(const ParticleSystem&) = delete;
    ParticleSystem(ParticleSystem&&) noexcept;
    auto operator=(const ParticleSystem&) = delete;
    auto operator=(ParticleSystem&&) noexcept = delete;
    ~ParticleSystem();

    [[nodiscard]] auto GetRuntimeSystem() -> ptr<ParticleRuntimeSystem>;
    [[nodiscard]] auto GetRuntimeSystem() const -> ptr<const ParticleRuntimeSystem>;
    [[nodiscard]] auto IsActive() const -> bool;
    [[nodiscard]] auto GetElapsedTime() const -> timespan;
    [[nodiscard]] auto GetDrawInScene() const -> bool;
    [[nodiscard]] auto GetBakedBounds() const -> optional<ParticleBounds3D>;
    [[nodiscard]] auto GetLiveBounds() const noexcept -> optional<ParticleBounds3D>;
    [[nodiscard]] auto ComputeSpriteFrame(const RenderSettings& settings) const -> ParticleSpriteFrame;
    [[nodiscard]] auto NeedForceDraw() const -> bool { return _forceDraw; }
    [[nodiscard]] auto NeedDraw() const -> bool;
    [[nodiscard]] auto GetWindResponse() const noexcept -> float32_t { return _windResponse; }

    void RebaseWorldParticles(vec3 delta) noexcept;
    void SetWindTransform(const mat44& wind_to_placement);
    void Setup(const mat44& proj, const mat44& world, const vec3& pos_offset, float32_t look_dir_angle, const vec3& view_offset, bool tilt_in_proj = false);
    void Prewarm();
    void Respawn();
    auto Respawn(int32_t seed) -> bool;
    void Update();
    void Update(timespan elapsed);
    [[nodiscard]] auto CanUpdateCpu() const noexcept -> bool;
    auto PrepareCpuUpdate() -> timespan;
    auto PrepareCpuUpdate(timespan elapsed) -> timespan;
    void CommitCpuUpdate(timespan elapsed, const CpuUpdateDiagnostics& result);
    void RefreshRenderTransform();
    void Draw();
    void SetScale(float32_t scale);

private:
    explicit ParticleSystem(ptr<ParticleManager> particle_mngr, unique_ptr<ParticleRuntimeSystem>&& runtime_system, float32_t wind_response);

    [[nodiscard]] auto GetTime() const -> nanotime;
    auto GetUpdateDelta() -> timespan;
    void ApplyRuntimeSetup();
    void ApplyWind();
    void ResetTiming();
    void CommitUpdate(timespan elapsed);

    unique_ptr<ParticleRuntimeSystem> _runtimeSystem;
    ptr<ParticleManager> _particleMngr;
    optional<ParticleRuntimeSetup> _runtimeSetup {};
    timespan _elapsedTime {};
    float32_t _scale {1.0f};
    float32_t _windResponse {};
    // The wind is given in map world units; an owner whose placement space is tilted or scaled supplies the mapping
    mat44 _windTransform {1.0f};
    bool _forceDraw {};
    bool _renderPending {};
    nanotime _lastUpdateTime {};
    nanotime _lastRenderTime {};
};

class ParticleManager final
{
    friend class ParticleSystem;

public:
    explicit ParticleManager(ptr<RenderSettings> settings, ptr<EffectManager> effect_mngr, ptr<IAppRender> render, ptr<FileSystem> resources, ptr<GameTimer> game_time, ParticleTextureLoader tex_loader, ParticleWireframeQuery draw_wireframe, ParticleSceneBackgroundProvider scene_background_provider = nullptr, nptr<WorkScheduler> work_scheduler = nullptr);
    ParticleManager(const ParticleManager&) = delete;
    ParticleManager(ParticleManager&&) noexcept = delete;
    auto operator=(const ParticleManager&) = delete;
    auto operator=(ParticleManager&&) noexcept = delete;
    ~ParticleManager();

    [[nodiscard]] auto GetExtensions() const -> vector<string>;
    [[nodiscard]] auto GetWind() const noexcept -> vec3 { return _wind; }
    [[nodiscard]] auto GetWindResponse(string_view name) const -> float32_t;

    void InvalidateResource(string_view name);
    auto CreateParticle(string_view name) -> optional<ParticleSystem>;
    void SetWind(vec3 velocity);

private:
    class Impl;

    unique_ptr<Impl> _impl;
    ptr<RenderSettings> _settings;
    ptr<GameTimer> _gameTime;
    timespan _animUpdateThreshold {};
    unordered_map<string, float32_t> _windResponses {};
    // Map world units per second: +X screen right, +Y up, +Z toward the camera
    vec3 _wind {};
};

FO_END_NAMESPACE
