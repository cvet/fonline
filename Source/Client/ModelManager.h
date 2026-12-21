// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_ENABLE_3D

#include "EffectManager.h"
#include "FileSystem.h"
#include "Geometry.h"
#include "ModelCut.h"
#include "Settings.h"
#include "VisualParticles.h"

FO_BEGIN_NAMESPACE

inline constexpr timespan MODEL_DEFAULT_MOVE_TRANSITION_TIME {std::chrono::milliseconds {250}};

class IAppRender;
class EngineMetadata;
struct MeshData;
struct ModelBone;
struct ModelCutVolumeData;
struct ModelSeverData;
class ModelHierarchy;
class ModelInformation;
class ModelInstance;

// One mesh opened by one set of cuts placed by one bind transform; the geometry is meaningful only when Changed
struct ModelCutCacheEntry
{
    vector<ptr<const ModelCutVolumeData>> Volumes {};
    vector<ptr<const ModelSeverData>> Severs {};
    mat44 MeshToModel {};
    bool Changed {};
    ModelCutGeometry Geometry {};
};

auto ResolveModelParticleSceneBackground(bool direct_scene_draw, bool direct_model_draw, const ParticleSceneBackgroundProvider& scene_background_provider) -> ParticleSceneBackgroundResult;

class ModelManager final
{
    friend class ModelInstance;
    friend class ModelInformation;
    friend class ModelHierarchy;

public:
    using TextureLoader = copyable_function<pair<nptr<RenderTexture>, frect32>(string_view)>;

    ModelManager() = delete;
    ModelManager(ptr<RenderSettings> settings, ptr<FileSystem> resources, ptr<const EngineMetadata> engine_metadata, ptr<EffectManager> effect_mngr, ptr<IAppRender> render, ptr<GameTimer> game_time, ptr<AnimationResolver> anim_name_resolver, TextureLoader tex_loader, ParticleWireframeQuery draw_wireframe, ParticleSceneBackgroundProvider scene_background_provider = {}, nptr<WorkScheduler> scheduler = nullptr);
    ModelManager(const ModelManager&) = delete;
    ModelManager(ModelManager&&) noexcept = delete;
    auto operator=(const ModelManager&) = delete;
    auto operator=(ModelManager&&) noexcept = delete;
    ~ModelManager();

    [[nodiscard]] auto GetBoneHashedString(string_view name) const -> hstring;
    [[nodiscard]] auto GetParticleMngr() -> ptr<ParticleManager> { return &_particleMngr; }

    auto CreateModel(string_view name) -> unique_nptr<ModelInstance>;
    void PreloadModel(string_view name);

private:
    auto LoadModel(string_view fname) -> nptr<ModelBone>;
    auto GetInformation(string_view name) -> nptr<ModelInformation>;
    auto GetHierarchy(string_view name) -> nptr<ModelHierarchy>;
    auto GetCutGeometry(ptr<const MeshData> mesh, vector<ptr<const ModelCutVolumeData>> volumes, vector<ptr<const ModelSeverData>> severs, const mat44& mesh_to_model) -> ptr<const ModelCutCacheEntry>;

    ptr<RenderSettings> _settings;
    ptr<FileSystem> _resources;
    ptr<const EngineMetadata> _engineMetadata;
    ptr<EffectManager> _effectMngr;
    ptr<IAppRender> _render;
    ptr<GameTimer> _gameTime;
    ptr<AnimationResolver> _animNameResolver;
    TextureLoader _textureLoader {};
    ParticleSceneBackgroundProvider _sceneBackgroundProvider {};
    nptr<WorkScheduler> _workScheduler;
    bool _directSceneDraw {};
    ParticleManager _particleMngr;
    set<hstring> _processedFiles {};
    vector<unique_ptr<ModelBone>> _loadedModels {};
    vector<unique_ptr<ModelInformation>> _allModelInfos {};
    vector<unique_ptr<ModelHierarchy>> _hierarchyFiles {};
    unordered_map<ptr<const MeshData>, vector<unique_ptr<ModelCutCacheEntry>>> _cutGeometryCache {}; // Meshes and cut data live as long as the manager
    timespan _moveTransitionTime {MODEL_DEFAULT_MOVE_TRANSITION_TIME};
    float32_t _globalSpeedAdjust {1.0f};
    timespan _animUpdateThreshold {};
    color4 _lightColor {};
    hstring _headBone {};
    unordered_set<hstring> _legBones {};
    uint32_t _linkId {};
};

FO_END_NAMESPACE

#endif
