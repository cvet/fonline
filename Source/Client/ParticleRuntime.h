// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

FO_BEGIN_NAMESPACE

class EffectManager;
class FileSystem;
class IAppRender;
class RenderDrawBuffer;
class RenderTexture;
class WorkScheduler;
struct RenderSettings;

using ParticleTextureLoader = copyable_function<pair<nptr<RenderTexture>, frect32>(string_view)>;

// Whether the particle triangles are re-drawn as a line list. Asked per draw rather than read from a setting:
// the particle viewer turns the overlay on for one preview and off again, which is live state, not a knob
using ParticleWireframeQuery = copyable_function<bool()>;

enum class ParticleSceneBackgroundState : uint8_t
{
    Unavailable,
    Available,
};

struct ParticleSceneBackgroundResult
{
    ParticleSceneBackgroundState State {};
    nptr<const RenderTexture> Texture {};
};

// Unavailable means there is nothing to refract and fails the particle closed; called solely by a draw that needs it
using ParticleSceneBackgroundProvider = copyable_function<ParticleSceneBackgroundResult()>;

// Two quantities because they do not transform alike: the position box follows the world placement in full,
// while the billboard radius follows only its scale and is added in the view plane, never rotated or swept
struct ParticleBounds3D
{
    vec3 PositionMin {};
    vec3 PositionMax {};
    float32_t BillboardRadius {};
};

// Validate a measured bake-time extent. An inverted or non-finite box and a negative radius mean the baked data cannot
// frame anything, so the caller reserves no space instead of trusting it
auto MakeParticleBounds(const vec3& position_min, const vec3& position_max, float32_t billboard_radius) noexcept -> optional<ParticleBounds3D>;

// The position box follows the matrix outright while the billboard radius follows only its scale, because a
// camera-facing quad keeps the same screen footprint at every facing
auto TransformParticleBounds(const ParticleBounds3D& bounds, const mat44& matrix) noexcept -> optional<ParticleBounds3D>;

struct ParticleRuntimeSetup
{
    mat44 Projection {};
    mat44 World {};
    vec3 PositionOffset {};
    vec3 ViewOffset {};
    float32_t LookDirectionAngle {};
    float32_t Scale {1.0f};
    float32_t MapCameraAngle {};
    bool TiltInProjection {};
};

struct ParticleRuntimeServices
{
    ptr<EffectManager> EffectMngr;
    ptr<IAppRender> Render;
    ptr<FileSystem> Resources;
    ParticleTextureLoader TextureLoader {};
    ParticleSceneBackgroundProvider SceneBackgroundProvider {};
    ptr<RenderSettings> Settings;
    ParticleWireframeQuery DrawWireframe {};
    nptr<WorkScheduler> Scheduler {};
};

struct CpuUpdateDiagnostics
{
    uint64_t OwnerKernelCalls {};
    uint64_t WorkerKernelCalls {};
    uint64_t UpdatedInstances {};
};

class ParticleRuntimeSystem
{
public:
    ParticleRuntimeSystem() = default;
    ParticleRuntimeSystem(const ParticleRuntimeSystem&) = delete;
    ParticleRuntimeSystem(ParticleRuntimeSystem&&) noexcept = delete;
    auto operator=(const ParticleRuntimeSystem&) -> ParticleRuntimeSystem& = delete;
    auto operator=(ParticleRuntimeSystem&&) noexcept -> ParticleRuntimeSystem& = delete;
    virtual ~ParticleRuntimeSystem() = default;

    [[nodiscard]] virtual auto IsActive() const -> bool = 0;
    [[nodiscard]] virtual auto GetDrawInScene() const -> bool = 0;
    [[nodiscard]] virtual auto GetBakedBounds() const noexcept -> optional<ParticleBounds3D>;
    [[nodiscard]] virtual auto GetLiveBounds() const noexcept -> optional<ParticleBounds3D>;
    [[nodiscard]] virtual auto GetCpuUpdateDiagnostics() const noexcept -> CpuUpdateDiagnostics;

    // Only an isolated, audited backend opts into an outer owner-prepared CPU batch
    [[nodiscard]] virtual auto CanUpdateCpu() const noexcept -> bool;
    // How many particles the next isolated update works on, the measure of its cost
    [[nodiscard]] virtual auto EstimateCpuUpdateParticles() const noexcept -> size_t;
    virtual void UpdateCpu(float32_t delta_seconds, bool worker, CpuUpdateDiagnostics& result);
    virtual void CommitCpuUpdate(const CpuUpdateDiagnostics& result) noexcept;
    virtual void RetireCpuUpdate() noexcept;

    virtual void RebaseWorldParticles(vec3 delta) noexcept;
    virtual void SetExternalVelocity(vec3 velocity) = 0;
    virtual void Setup(const ParticleRuntimeSetup& setup) = 0;
    virtual auto Prewarm() -> float32_t = 0;
    virtual void Respawn(optional<int32_t> seed) = 0;
    virtual void Update(float32_t delta_seconds) = 0;
    virtual void RefreshRenderTransform() = 0;
    virtual void Draw() = 0;
};

// How many of the systems of a CPU batch one chunk has to hold to be worth waking a worker
auto ChooseParticleChunkSize(size_t system_count, size_t particle_count) -> size_t;

class ParticleRuntimeBackend
{
public:
    ParticleRuntimeBackend() = default;
    ParticleRuntimeBackend(const ParticleRuntimeBackend&) = delete;
    ParticleRuntimeBackend(ParticleRuntimeBackend&&) noexcept = delete;
    auto operator=(const ParticleRuntimeBackend&) -> ParticleRuntimeBackend& = delete;
    auto operator=(ParticleRuntimeBackend&&) noexcept -> ParticleRuntimeBackend& = delete;
    virtual ~ParticleRuntimeBackend() = default;

    [[nodiscard]] virtual auto GetExtensions() const -> vector<string> = 0;

    virtual auto Create(string_view path) -> unique_nptr<ParticleRuntimeSystem> = 0;
    virtual void InvalidateResource(string_view path) = 0;
};

// Create particle runtime backends for all available particle systems.
// The returned vector is sorted by backend priority, with the first backend being the most preferred
auto CreateParticleRuntimeBackends(const ParticleRuntimeServices& services) -> vector<unique_ptr<ParticleRuntimeBackend>>;

// Mirrors the sprite-batch wireframe by re-drawing the triangles as a line list; the
// overlay buffer is created lazily and reused
void DrawParticleBufferWireframe(ptr<EffectManager> effect_mngr, ptr<IAppRender> render, unique_nptr<RenderDrawBuffer>& overlay_buf, const RenderDrawBuffer& source_buf, size_t index_count, const mat44& proj_matrix);

FO_END_NAMESPACE
