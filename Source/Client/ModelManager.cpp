// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ModelManager.h"

#if FO_ENABLE_3D

#include "Application.h"
#include "EngineBase.h"
#include "ModelAnimation.h"
#include "ModelHierarchy.h"
#include "ModelInformation.h"
#include "ModelInstance.h"
#include "ModelMeshData.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

static auto ConvertModelMeshBone(ModelMeshBoneData&& source, hash_resolver& hashes) -> unique_ptr<ModelBone>;
static void FixModelBoneAfterLoad(ptr<ModelBone> bone, ptr<ModelBone> root_bone);

static_assert(std::same_as<ModelMeshIndexData, vindex_t>);
static_assert(MODEL_MESH_BONES_PER_VERTEX == MODEL_BONES_PER_VERTEX);
static_assert(sizeof(ModelMeshVertexData) == sizeof(Vertex3D));
static_assert(alignof(ModelMeshVertexData) == alignof(Vertex3D));
static_assert(offsetof(ModelMeshVertexData, Position) == offsetof(Vertex3D, Position));
static_assert(offsetof(ModelMeshVertexData, Normal) == offsetof(Vertex3D, Normal));
static_assert(offsetof(ModelMeshVertexData, TexCoord) == offsetof(Vertex3D, TexCoord));
static_assert(offsetof(ModelMeshVertexData, TexCoordBase) == offsetof(Vertex3D, TexCoordBase));
static_assert(offsetof(ModelMeshVertexData, Tangent) == offsetof(Vertex3D, Tangent));
static_assert(offsetof(ModelMeshVertexData, Bitangent) == offsetof(Vertex3D, Bitangent));
static_assert(offsetof(ModelMeshVertexData, BlendWeights) == offsetof(Vertex3D, BlendWeights));
static_assert(offsetof(ModelMeshVertexData, BlendIndices) == offsetof(Vertex3D, BlendIndices));
static_assert(offsetof(ModelMeshVertexData, Color) == offsetof(Vertex3D, Color));

auto ResolveModelParticleSceneBackground(bool direct_scene_draw, bool direct_model_draw, const ParticleSceneBackgroundProvider& scene_background_provider) -> ParticleSceneBackgroundResult
{
    if (!direct_scene_draw) {
        // A direct model still renders an auxiliary atlas frame for preview/hit testing. Its distortion attachments
        // must survive that offscreen pass and retry when the real scene draw follows
        return direct_model_draw && scene_background_provider ? ParticleSceneBackgroundResult {.State = ParticleSceneBackgroundState::Deferred} : ParticleSceneBackgroundResult {};
    }

    return scene_background_provider ? scene_background_provider() : ParticleSceneBackgroundResult {};
}

ModelManager::ModelManager(ptr<RenderSettings> settings, ptr<FileSystem> resources, ptr<const EngineMetadata> engine_metadata, ptr<EffectManager> effect_mngr, ptr<IAppRender> render, ptr<GameTimer> game_time, ptr<AnimationResolver> anim_name_resolver, TextureLoader tex_loader, ParticleWireframeQuery draw_wireframe, ParticleSceneBackgroundProvider scene_background_provider) :
    _settings {settings},
    _resources {resources},
    _engineMetadata {engine_metadata},
    _effectMngr {effect_mngr},
    _render {render},
    _gameTime {game_time},
    _animNameResolver {anim_name_resolver},
    _textureLoader {tex_loader},
    _sceneBackgroundProvider {std::move(scene_background_provider)},
    _particleMngr(settings, effect_mngr, render, resources, game_time, std::move(tex_loader), std::move(draw_wireframe), [this]() FO_DEFERRED { return ResolveModelParticleSceneBackground(_directSceneDraw, _settings->Render.ModelDirectDraw, _sceneBackgroundProvider); })
{
    FO_VERIFY_AND_THROW(settings->Render.ModelQuality >= 0 && settings->Render.ModelQuality <= 4, "Invalid Render.ModelQuality", settings->Render.ModelQuality);
    _moveTransitionTime = std::chrono::milliseconds {std::max(_settings->Render.Animation3dSmoothTime, 1)};

    if (_settings->Render.Animation3dFPS != 0) {
        _animUpdateThreshold = std::chrono::milliseconds {iround<int32_t>(1000.0f / numeric_cast<float32_t>(_settings->Render.Animation3dFPS))};
    }

    _headBone = GetBoneHashedString(settings->Render.HeadBone);

    for (const auto& bone_name : settings->Render.LegBones) {
        _legBones.emplace(GetBoneHashedString(bone_name));
    }
}

ModelManager::~ModelManager() = default;

auto ModelManager::GetBoneHashedString(string_view name) const -> hstring
{
    return _engineMetadata->Hashes.to_hashed_string(name);
}

static void AttachModelDetail(ptr<ModelBone> base, ptr<ModelBone> detail, string_view path)
{
    FO_VERIFY_AND_THROW(base->Name == detail->Name && base->Children.size() == detail->Children.size() && base->AttachedMesh.has_value() == detail->AttachedMesh.has_value(), "Model detail hierarchy mismatch", path, base->Name);

    if (base->AttachedMesh) {
        auto& mesh {*base->AttachedMesh};
        auto& high {*detail->AttachedMesh};
        FO_VERIFY_AND_THROW(mesh.SkinBoneNames == high.SkinBoneNames && mesh.SkinBoneOffsets == high.SkinBoneOffsets && mesh.DiffuseTexture == high.DiffuseTexture, "Model detail skin or material mismatch", path, base->Name);

        mesh.DetailVertices = std::move(high.Vertices);
        mesh.DetailIndices = std::move(high.Indices);
    }

    for (size_t i {0}; i < base->Children.size(); i++) {
        AttachModelDetail(base->Children[i], detail->Children[i], path);
    }
}

auto ModelManager::LoadModel(string_view fname) -> nptr<ModelBone>
{
    FO_TRACE_ZONE(Model);

    // Find already loaded
    hstring name_hashed {_engineMetadata->Hashes.to_hashed_string(fname)};

    for (size_t i {0}; i != _loadedModels.size(); ++i) {
        auto root_bone {_loadedModels[i].as_ptr()};

        if (root_bone->Name == name_hashed) {
            return root_bone;
        }
    }

    // Add to already processed
    if (_processedFiles.count(name_hashed) != 0) {
        return nullptr;
    }

    _processedFiles.emplace(name_hashed);

    // File maybe not exists, it's not an error
    if (!_resources->IsFileExists(fname)) {
        return nullptr;
    }

    // Load file data
    auto file {_resources->ReadFile(fname)};
    FO_VERIFY_AND_THROW(file, "3D model loader could not read model resource", fname);

    // Load bones
    data_reader reader {file.GetDataSpan()};
    auto root_bone {[&]() -> unique_ptr<ModelBone> {
        try {
            ModelMeshData mesh_data {ReadModelMeshData(reader, fname)};
            FO_VERIFY_AND_THROW(mesh_data.RootBone, "Decoded model mesh has no root bone", fname);
            auto loaded_root_bone {ConvertModelMeshBone(std::move(*mesh_data.RootBone), _engineMetadata->Hashes)};
            FixModelBoneAfterLoad(loaded_root_bone, loaded_root_bone);
            return loaded_root_bone;
        }
        catch (const std::exception& ex) {
            throw DataReadingException("Invalid baked model mesh", fname, ex.what());
        }
    }()};

    if (_settings->Render.ModelQuality != 0 && fname.ends_with(".fbx") && !fname.ends_with("_Lod0.fbx")) {
        string path {strex("{}_Lod0.fbx", fname.substr(0, fname.size() - 4)).str()};

        if (_resources->IsFileExists(path)) {
            auto detail_file {_resources->ReadFile(path)};
            FO_VERIFY_AND_THROW(detail_file, "3D model detail could not be read", path);
            data_reader detail_reader {detail_file.GetDataSpan()};
            ModelMeshData detail_data {ReadModelMeshData(detail_reader, path)};
            auto detail {ConvertModelMeshBone(std::move(*detail_data.RootBone), _engineMetadata->Hashes)};
            AttachModelDetail(root_bone, detail, path);
        }
    }

    // Add to collection
    root_bone->Name = name_hashed;
    _loadedModels.emplace_back(std::move(root_bone));
    return _loadedModels.back();
}

auto ModelManager::CreateModel(string_view name) -> unique_nptr<ModelInstance>
{
    FO_TRACE_ZONE(Model);

    auto model_info {GetInformation(name)};

    if (!model_info) {
        return nullptr;
    }

    auto model {model_info->CreateInstance()};

    // Create mesh instances
    model->_allMeshes.reserve(model_info->_hierarchy->_allDrawBones.size());
    model->_allMeshesDisabled.resize(model_info->_hierarchy->_allDrawBones.size());

    for (size_t i {0}, j {model_info->_hierarchy->_allDrawBones.size()}; i < j; i++) {
        auto bone {model_info->_hierarchy->_allDrawBones[i]};
        auto mesh {bone->AttachedMesh ? make_nptr(&*bone->AttachedMesh) : nullptr};
        FO_VERIFY_AND_THROW(mesh, "Mesh is null");
        auto new_mesh_instance {safe_alloc::make_unique<MeshInstance>(mesh)};
        new_mesh_instance->CurEffect = new_mesh_instance->DefaultEffect = !mesh->EffectName.empty() ? nptr<RenderEffect>(model_info->_hierarchy->GetEffect(mesh->EffectName)) : nullptr;
        model->_allMeshes.emplace_back(std::move(new_mesh_instance));
    }

    model->PlayAnim(CritterStateAnim::None, CritterActionAnim::None, nullptr, 0.0f, ModelAnimFlags::Init);

    return model;
}

void ModelManager::PreloadModel(string_view name)
{
    auto model_info {GetInformation(name)};
    ignore_unused(model_info);
}

auto ModelManager::GetInformation(string_view name) -> nptr<ModelInformation>
{
    // Try to find instance
    for (size_t i {0}; i != _allModelInfos.size(); ++i) {
        auto model_info {_allModelInfos[i].as_ptr()};

        if (model_info->_fileName == name) {
            return model_info;
        }
    }

    // Create new instance
    auto model_info {safe_alloc::make_unique<ModelInformation>(this)};

    if (!model_info->Load(name)) {
        return nullptr;
    }

    _allModelInfos.push_back(std::move(model_info));
    return _allModelInfos.back();
}

auto ModelManager::GetHierarchy(string_view name) -> nptr<ModelHierarchy>
{
    for (size_t i {0}; i != _hierarchyFiles.size(); ++i) {
        auto model_hierarchy {_hierarchyFiles[i].as_ptr()};

        if (model_hierarchy->_fileName == name) {
            return model_hierarchy;
        }
    }

    // Load
    auto root_bone {LoadModel(name)};

    if (!root_bone) {
        logging::write(logging::type::warning, "Unable to load model hierarchy file '{}'", name);
        return nullptr;
    }

    auto model_hierarchy {safe_alloc::make_unique<ModelHierarchy>(this, string {name}, root_bone)};
    model_hierarchy->SetupBones();

    _hierarchyFiles.emplace_back(std::move(model_hierarchy));
    return _hierarchyFiles.back();
}

auto ModelManager::GetCutGeometry(ptr<const MeshData> mesh, vector<ptr<const ModelCutVolumeData>> volumes, vector<ptr<const ModelSeverData>> severs, const mat44& mesh_to_model) -> ptr<const ModelCutCacheEntry>
{
    FO_TRACE_ZONE(Model);

    vector<unique_ptr<ModelCutCacheEntry>>& entries {_cutGeometryCache[mesh]};

    for (size_t i {0}; i != entries.size(); ++i) {
        auto entry {entries[i].as_ptr()};

        if (entry->Volumes == volumes && entry->Severs == severs && entry->MeshToModel == mesh_to_model) {
            return entry;
        }
    }

    auto entry {safe_alloc::make_unique<ModelCutCacheEntry>()};
    entry->Geometry.Vertices = mesh->Vertices;
    entry->Geometry.Indices = mesh->Indices;

    for (ptr<const ModelCutVolumeData> volume : volumes) {
        for (const ModelCutShape& shape : volume->Shapes) {
            bool shape_changed {CutModelGeometryVolume(entry->Geometry, shape.Kind, shape.ModelToUnit * mesh_to_model)};
            entry->Changed = entry->Changed || shape_changed;
        }
    }

    // A sever compares skin bones by name, so shared-skeleton attachments split along the same subtree as the body
    for (ptr<const ModelSeverData> sever : severs) {
        vector<bool> subtree_skin_bones {};
        subtree_skin_bones.reserve(mesh->SkinBones.size());

        for (size_t i {0}; i != mesh->SkinBones.size(); ++i) {
            nptr<const ModelBone> skin_bone {mesh->SkinBones[i]};
            FO_VERIFY_AND_THROW(skin_bone, "Severed mesh has an unresolved skin bone", mesh->Owner->Name, i);
            subtree_skin_bones.emplace_back(sever->SubtreeBones.count(skin_bone->Name) != 0);
        }

        bool sever_changed {SeverModelGeometry(entry->Geometry, subtree_skin_bones)};
        entry->Changed = entry->Changed || sever_changed;
    }

    if (entry->Changed) {
        CompactModelCutGeometry(entry->Geometry);
    }
    else {
        entry->Geometry = {};
    }

    entry->Volumes = std::move(volumes);
    entry->Severs = std::move(severs);
    entry->MeshToModel = mesh_to_model;
    entries.emplace_back(std::move(entry));
    return entries.back();
}

static auto ConvertModelMeshGeometry(ModelMeshGeometryData&& source, hash_resolver& hashes, ptr<ModelBone> owner) -> MeshData
{
    FO_TRACE_ZONE(Model);

    auto mesh {MeshData {
        .Owner = owner,
    }};

    mesh.Vertices.reserve(source.Vertices.size());

    for (const ModelMeshVertexData& source_vertex : source.Vertices) {
        auto& vertex {mesh.Vertices.emplace_back()};
        vertex.Position = source_vertex.Position;
        vertex.Normal = source_vertex.Normal;
        std::ranges::copy(source_vertex.TexCoord, vertex.TexCoord);
        std::ranges::copy(source_vertex.TexCoordBase, vertex.TexCoordBase);
        vertex.Tangent = source_vertex.Tangent;
        vertex.Bitangent = source_vertex.Bitangent;
        std::ranges::copy(source_vertex.BlendWeights, vertex.BlendWeights);
        std::ranges::copy(source_vertex.BlendIndices, vertex.BlendIndices);
        vertex.Color = source_vertex.Color;
    }

    mesh.Indices = std::move(source.Indices);
    mesh.ReducedIndices = std::move(source.ReducedIndices);
    mesh.DiffuseTexture = std::move(source.DiffuseTexture);
    mesh.SkinBones.resize(source.SkinBoneNames.size());
    mesh.SkinBoneNames.reserve(source.SkinBoneNames.size());

    for (const string& skin_bone_name : source.SkinBoneNames) {
        mesh.SkinBoneNames.emplace_back(hashes.to_hashed_string(skin_bone_name));
    }

    mesh.SkinBoneOffsets = std::move(source.SkinBoneOffsets);
    return mesh;
}

static auto ConvertModelMeshBone(ModelMeshBoneData&& source, hash_resolver& hashes) -> unique_ptr<ModelBone>
{
    auto bone {safe_alloc::make_unique<ModelBone>()};
    hstring source_name {hashes.to_hashed_string(source.Name)};
    bone->Name = source_name;
    bone->SourceName = source_name;
    bone->RestLocalTransform = source.TransformationMatrix;
    bone->TransformationMatrix = bone->RestLocalTransform;
    bone->GlobalTransformationMatrix = source.GlobalTransformationMatrix;

    if (source.AttachedMesh) {
        bone->AttachedMesh.emplace(ConvertModelMeshGeometry(std::move(*source.AttachedMesh), hashes, bone));
    }

    bone->Children.reserve(source.Children.size());

    for (auto& child : source.Children) {
        bone->Children.emplace_back(ConvertModelMeshBone(std::move(*child), hashes));
    }

    bone->CombinedTransformationMatrix = mat44();
    return bone;
}

static void FixModelBoneAfterLoad(ptr<ModelBone> bone, ptr<ModelBone> root_bone)
{
    if (bone->AttachedMesh) {
        for (size_t i {0}; i < bone->AttachedMesh->SkinBoneNames.size(); i++) {
            if (bone->AttachedMesh->SkinBoneNames[i]) {
                auto skin_bone {FindModelBone(root_bone, bone->AttachedMesh->SkinBoneNames[i])};
                FO_VERIFY_AND_THROW(skin_bone, "Skin bone was not found in a model", bone->AttachedMesh->SkinBoneNames[i], bone->Name);
                bone->AttachedMesh->SkinBones[i] = skin_bone;
            }
            else {
                bone->AttachedMesh->SkinBones[i] = bone->AttachedMesh->Owner;
            }
        }
    }

    for (size_t i {0}; i != bone->Children.size(); ++i) {
        FixModelBoneAfterLoad(bone->Children[i], root_bone);
    }
}

FO_END_NAMESPACE

#endif
