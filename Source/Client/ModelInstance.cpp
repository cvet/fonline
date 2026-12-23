// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ModelInstance.h"

#if FO_ENABLE_3D

#include "Application.h"
#include "EngineBase.h"
#include "ModelAnimation.h"
#include "ModelHierarchy.h"
#include "ModelInformation.h"
#include "ModelManager.h"
#include "Settings.h"
#include "WorkScheduler.h"

#include <glm/gtc/matrix_inverse.hpp>

FO_BEGIN_NAMESPACE

static constexpr int32_t SPRITE_BOUNDS_GUARD_PADDING {2};
static constexpr timespan ANIMATION_END_EXCLUSION {std::chrono::nanoseconds {1}};
static constexpr timespan MOVE_TRACK_TRANSITION_TIME {std::chrono::milliseconds {1}};
static constexpr float32_t JOINT_AXIS_TIP_LENGTH {0.3f};
static constexpr float32_t CUT_GROUND_CLIP_TOLERANCE {0.04f}; // Model units below the ground plane that a cut model still draws

// The body reaches a new heading within a few hundredths of a second, so steering follows that turn quickly and
// lets the wheel come back slowly; seconds of the exponential approach
static constexpr float32_t STEER_ATTACK_TIME {0.06f};
static constexpr float32_t STEER_RELEASE_TIME {0.35f};

ModelInstance::ModelInstance(ptr<ModelManager> model_mngr, ptr<ModelInformation> info) :
    _modelMngr {model_mngr},
    _modelInfo {info}
{
    _speedAdjustBase = 1.0f;
    _speedAdjustCur = 1.0f;
    _speedAdjustLink = 1.0f;
    _lookDirAngle = GameSettings::HEXAGONAL_GEOMETRY ? 150.0f : 135.0f;
    _moveDirAngle = _lookDirAngle;
    _targetMoveDirAngle = _moveDirAngle;
    _childChecker = true;
    _matRot = glm::rotate(mat44 {1.0f}, _modelMngr->_settings->Geometry.MapCameraAngle * DEG_TO_RAD_FLOAT, vec3 {1.0f, 0.0f, 0.0f});
    _worldMatrices.assign(_modelInfo->_poseJointRuntimeNames.size(), mat44 {1.0f});

    RequestRedraw();
    _lastDrawTime = GetTime();
    SetupFrame({4, 4}, {2, 2});
    _frameLayoutDirty = true;
}

ModelInstance::~ModelInstance()
{
    InvalidateCombinedMeshes();

    // Children reach the combined-mesh root by walking _parent, so they cannot be left to implicit member
    // teardown — by then the members that walk reads are already gone
    for (auto& child : _children) {
        child->_parent = nullptr;
    }

    _children.clear();
    _modelParticles.clear();
}

auto ModelInstance::GetRoot() -> ptr<ModelInstance>
{
    ptr<ModelInstance> root {this};

    while (root->_parent) {
        root = root->_parent;
    }

    return root;
}

auto ModelInstance::GetRoot() const -> ptr<const ModelInstance>
{
    ptr<const ModelInstance> root {this};

    while (root->_parent) {
        root = root->_parent;
    }

    return root;
}

void ModelInstance::StartMeshGeneration()
{
    if (_parent) {
        GetRoot()->StartMeshGeneration();
        return;
    }

    if (!_allowMeshGeneration) {
        _allowMeshGeneration = true;

        auto restore_generation {scope_fail([this]() noexcept {
            _allowMeshGeneration = false;
            InvalidateCombinedMeshes();
        })};

        GenerateCombinedMeshes();
    }
}

void ModelInstance::PrewarmParticles()
{
    if (_parent) {
        GetRoot()->PrewarmParticles();
        return;
    }

    if (!HasParticlesInTree()) {
        return;
    }

    // World-space particles keep their birth position, so the attachment bones must be posed before warming
    PrepareFrameLayout();
    PoseSpriteFrame(false);

    // Reset on the next animation advance, not here: a prepared model may wait off-screen, and feeding that wall
    // time to the emitters as one frame would expire the warmed distribution into a detached clump
    _resetDrawTimeOnNextAnimationAdvance = true;

    auto prewarm_particles {[](ptr<ModelInstance> model, const auto& recurse) -> void {
        for (auto& model_particle : model->_modelParticles) {
            model_particle.Particle->Prewarm();
        }

        for (auto& child : model->_children) {
            recurse(child.as_ptr(), recurse);
        }
    }};

    prewarm_particles(this, prewarm_particles);
}

void ModelInstance::AddMoveOffset(ipos32 offset)
{
    vec3 pos_zero {Convert2dTo3d({0, 0})};
    vec3 pos {Convert2dTo3d(offset)};
    vec3 diff {pos - pos_zero};

    _moveOffset += diff;

    // The map already moves the sprite, and its scheduler refreshes the pose. Only the fixed mode, which has no
    // scheduler, and world-space particles, which must compensate for the motion, need a new image at every step
    if (_modelMngr->_settings->Render.ModelQuality == MODEL_QUALITY_FIXED || HasParticlesInTree()) {
        RequestRedraw();
    }
}

void ModelInstance::SetAnimData(ModelAnimationData& data, bool clear)
{
    // Transformations
    if (clear) {
        _matScaleBase = mat44 {1.0f};
        _matRotBase = mat44 {1.0f};
        _matTransBase = mat44 {1.0f};
    }

    if (data.ScaleX != 0.0f) {
        _matScaleBase *= glm::scale(mat44 {1.0f}, vec3 {data.ScaleX, 1.0f, 1.0f});
    }
    if (data.ScaleY != 0.0f) {
        _matScaleBase *= glm::scale(mat44 {1.0f}, vec3 {1.0f, data.ScaleY, 1.0f});
    }
    if (data.ScaleZ != 0.0f) {
        _matScaleBase *= glm::scale(mat44 {1.0f}, vec3 {1.0f, 1.0f, data.ScaleZ});
    }
    if (data.RotX != 0.0f) {
        _matRotBase *= glm::rotate(mat44 {1.0f}, -data.RotX * DEG_TO_RAD_FLOAT, vec3 {1.0f, 0.0f, 0.0f});
    }
    if (data.RotY != 0.0f) {
        _matRotBase *= glm::rotate(mat44 {1.0f}, data.RotY * DEG_TO_RAD_FLOAT, vec3 {0.0f, 1.0f, 0.0f});
    }
    if (data.RotZ != 0.0f) {
        _matRotBase *= glm::rotate(mat44 {1.0f}, data.RotZ * DEG_TO_RAD_FLOAT, vec3 {0.0f, 0.0f, 1.0f});
    }
    if (data.MoveX != 0.0f) {
        _matTransBase *= glm::translate(mat44 {1.0f}, vec3 {data.MoveX, 0.0f, 0.0f});
    }
    if (data.MoveY != 0.0f) {
        _matTransBase *= glm::translate(mat44 {1.0f}, vec3 {0.0f, data.MoveY, 0.0f});
    }
    if (data.MoveZ != 0.0f) {
        _matTransBase *= glm::translate(mat44 {1.0f}, vec3 {0.0f, 0.0f, -data.MoveZ});
    }

    // Speed
    if (clear) {
        _speedAdjustLink = 1.0f;
    }
    if (data.SpeedAjust != 0.0f) {
        _speedAdjustLink *= data.SpeedAjust;
    }

    // Textures
    if (clear) {
        // Enable all meshes, set default texture
        for (size_t mesh_index {0}; mesh_index != _allMeshes.size(); ++mesh_index) {
            auto mesh {_allMeshes[mesh_index].as_ptr()};

            mesh->Disabled = false;

            for (size_t i {0}; i < MODEL_MAX_TEXTURES; i++) {
                mesh->LastTexures[i] = mesh->CurTexures[i];
                mesh->CurTexures[i] = mesh->DefaultTexures[i];
            }
        }
    }

    if (!data.TextureInfo.empty()) {
        for (auto&& [tex_name, mesh_name, tex_num] : data.TextureInfo) {
            nptr<const MeshTexture> texture {nullptr};
            FO_VERIFY_AND_THROW(tex_num >= 0 && tex_num < numeric_cast<int32_t>(MODEL_MAX_TEXTURES), "Texture index is out of range", tex_num);

            // Evaluate texture
            if (strex(tex_name).starts_with("Parent")) { // Parent_MeshName
                FO_VERIFY_AND_THROW(_parent, "Parent texture was requested without a parent model", tex_name);

                string_view parent_mesh_name {static_cast<string_view>(tex_name)};
                parent_mesh_name.remove_prefix(6);

                if (!parent_mesh_name.empty() && parent_mesh_name.front() == '_') {
                    parent_mesh_name.remove_prefix(1);
                }

                hstring parent_mesh_name_hashed {!parent_mesh_name.empty() ? _modelMngr->GetBoneHashedString(parent_mesh_name) : hstring()};

                for (size_t mesh_index {0}; mesh_index != _parent->_allMeshes.size(); ++mesh_index) {
                    auto mesh {_parent->_allMeshes[mesh_index].as_ptr()};

                    if (!parent_mesh_name_hashed || parent_mesh_name_hashed == mesh->Mesh->Owner->Name) {
                        _parent->ResolveDefaultTexture(mesh, numeric_cast<size_t>(tex_num));
                        texture = mesh->CurTexures[tex_num];
                        break;
                    }
                }

                FO_VERIFY_AND_THROW(texture, "Parent texture was not found", tex_name);
            }
            else {
                texture = _modelInfo->_hierarchy->GetTexture(tex_name);
            }

            FO_VERIFY_AND_THROW(texture, "Texture was not loaded", tex_name);

            // Assign it
            size_t assigned_meshes {0};

            for (size_t mesh_index {0}; mesh_index != _allMeshes.size(); ++mesh_index) {
                auto mesh {_allMeshes[mesh_index].as_ptr()};

                if (!mesh_name || mesh_name == mesh->Mesh->Owner->Name) {
                    mesh->CurTexures[tex_num] = texture;
                    assigned_meshes++;
                }
            }

            FO_VERIFY_AND_THROW(assigned_meshes != 0, "Texture target mesh was not found", tex_name, mesh_name);
        }
    }

    // Effects
    if (clear) {
        for (size_t mesh_index {0}; mesh_index != _allMeshes.size(); ++mesh_index) {
            auto mesh {_allMeshes[mesh_index].as_ptr()};

            mesh->LastEffect = mesh->CurEffect;
            mesh->CurEffect = mesh->DefaultEffect;
        }
    }

    if (!data.EffectInfo.empty()) {
        for (const auto& eff_info : data.EffectInfo) {
            nptr<RenderEffect> effect {nullptr};

            // Get effect
            if (strex(std::get<0>(eff_info)).starts_with("Parent")) { // Parent_MeshName
                FO_VERIFY_AND_THROW(_parent, "Parent effect was requested without a parent model", std::get<0>(eff_info));

                string_view parent_mesh_name {static_cast<string_view>(std::get<0>(eff_info))};
                parent_mesh_name.remove_prefix(6);

                if (!parent_mesh_name.empty() && parent_mesh_name.front() == '_') {
                    parent_mesh_name.remove_prefix(1);
                }

                hstring mesh_name_hashed {!parent_mesh_name.empty() ? _modelMngr->GetBoneHashedString(parent_mesh_name) : hstring()};

                for (size_t mesh_index {0}; mesh_index != _parent->_allMeshes.size(); ++mesh_index) {
                    auto mesh {_parent->_allMeshes[mesh_index].as_ptr()};

                    if (!mesh_name_hashed || mesh_name_hashed == mesh->Mesh->Owner->Name) {
                        effect = mesh->CurEffect;
                        break;
                    }
                }

                FO_VERIFY_AND_THROW(effect, "Parent effect was not found", std::get<0>(eff_info));
            }
            else {
                effect = _modelInfo->_hierarchy->GetEffect(std::get<0>(eff_info));
            }

            FO_VERIFY_AND_THROW(effect, "Effect was not loaded", std::get<0>(eff_info));

            // Assign it
            auto mesh_name {std::get<1>(eff_info)};
            size_t assigned_meshes {0};

            for (size_t mesh_index {0}; mesh_index != _allMeshes.size(); ++mesh_index) {
                auto mesh {_allMeshes[mesh_index].as_ptr()};

                if (!mesh_name || mesh_name == mesh->Mesh->Owner->Name) {
                    mesh->CurEffect = effect;
                    assigned_meshes++;
                }
            }

            FO_VERIFY_AND_THROW(assigned_meshes != 0, "Effect target mesh was not found", std::get<0>(eff_info), mesh_name);
        }
    }

    // Cuts
    if (clear) {
        _allCutVolumes.clear();
        _allSevers.clear();
    }

    _allCutVolumes.insert(_allCutVolumes.end(), data.CutVolumes.begin(), data.CutVolumes.end());
    _allSevers.insert(_allSevers.end(), data.Severs.begin(), data.Severs.end());
}

void ModelInstance::ApplyDisabledMeshes(const vector<hstring>& disabled_meshes)
{
    // An empty name stands for every mesh of the model, which is how a link hides the whole base body
    for (hstring disabled_mesh_name : disabled_meshes) {
        for (size_t mesh_index {0}; mesh_index != _allMeshes.size(); ++mesh_index) {
            auto mesh {_allMeshes[mesh_index].as_ptr()};

            if (!disabled_mesh_name || disabled_mesh_name == mesh->Mesh->Owner->Name) {
                mesh->Disabled = true;
            }
        }
    }
}

void ModelInstance::SetDir(mdir dir, bool smooth_rotation)
{
    SetMoveDir(dir, smooth_rotation);
    SetLookDir(dir);
}

void ModelInstance::SetLookDir(mdir dir)
{
    float32_t new_angle {numeric_cast<float32_t>(180 - dir.angle())};

    if (!_noRotate) {
        if (!is_float_equal(new_angle, _lookDirAngle)) {
            _lookDirAngle = new_angle;
            RefreshMoveAnimation();
        }
    }
    else {
        _deferredLookDirAngle = new_angle;
    }
}

void ModelInstance::SetMoveDir(mdir dir, bool smooth_rotation)
{
    float32_t new_angle {numeric_cast<float32_t>(180 - dir.angle())};

    if (!is_float_equal(new_angle, _targetMoveDirAngle) || (!smooth_rotation && !is_float_equal(new_angle, _moveDirAngle))) {
        _targetMoveDirAngle = new_angle;

        if (!smooth_rotation) {
            _moveDirAngle = _targetMoveDirAngle;
            _turnAnimPlaying = false;
        }

        RefreshMoveAnimation();
    }

    if (!_modelInfo->_rotationBone || _modelInfo->_disableBackwardAnim) {
        SetLookDir(dir);
    }
}

void ModelInstance::SetRotation(float32_t rx, float32_t ry, float32_t rz)
{
    mat44 mx {glm::rotate(mat44 {1.0f}, rx, vec3 {1.0f, 0.0f, 0.0f})};
    mat44 my {glm::rotate(mat44 {1.0f}, ry, vec3 {0.0f, 1.0f, 0.0f})};
    mat44 mz {glm::rotate(mat44 {1.0f}, rz, vec3 {0.0f, 0.0f, 1.0f})};

    _matRot = mx * my * mz;
    RefreshFrameLayout();
}

void ModelInstance::SetScale(float32_t sx, float32_t sy, float32_t sz)
{
    _matScale = glm::scale(mat44 {1.0f}, vec3 {sx, sy, sz});
    RefreshFrameLayout();
}

void ModelInstance::EnableShadow(bool enabled)
{
    bool shadow_disabled {!enabled};

    if (_shadowDisabled == shadow_disabled) {
        return;
    }

    _shadowDisabled = shadow_disabled;
    RefreshFrameLayout();
    RequestRedraw();
}

void ModelInstance::SetSpeed(float32_t speed)
{
    _speedAdjustBase = speed;
}

auto ModelInstance::FindBone(hstring bone_name) const noexcept -> nptr<const ModelBone>
{
    auto binding {FindPoseJoint(bone_name)};
    return binding ? binding->SourceBone : nullptr;
}

auto ModelInstance::FindPoseJoint(hstring bone_name) const noexcept -> optional<PoseJointBinding>
{
    if (auto joint_it {_modelInfo->_poseJointIndexes.find(bone_name)}; joint_it != _modelInfo->_poseJointIndexes.end()) {
        FO_STRONG_ASSERT(joint_it->second < _modelInfo->_poseBones.size(), "Resolved model pose joint index is outside the physical bone map", _modelInfo->_fileName, joint_it->second, _modelInfo->_poseBones.size());
        return PoseJointBinding {this, joint_it->second, _modelInfo->_poseBones[joint_it->second]};
    }

    for (size_t i {0}; i < _children.size(); i++) {
        auto child {_children[i].as_ptr()};

        if (auto joint_it {child->_modelInfo->_poseJointIndexes.find(bone_name)}; joint_it != child->_modelInfo->_poseJointIndexes.end()) {
            FO_STRONG_ASSERT(joint_it->second < child->_modelInfo->_poseBones.size(), "Resolved child model pose joint index is outside the physical bone map", child->_modelInfo->_fileName, joint_it->second, child->_modelInfo->_poseBones.size());
            return PoseJointBinding {child, joint_it->second, child->_modelInfo->_poseBones[joint_it->second]};
        }
    }

    return std::nullopt;
}

auto ModelInstance::GetParticleCpuUpdateDiagnostics() const -> CpuUpdateDiagnostics
{
    CpuUpdateDiagnostics result;
    auto accumulate = [&result](CpuUpdateDiagnostics value) {
        result.OwnerKernelCalls += value.OwnerKernelCalls;
        result.WorkerKernelCalls += value.WorkerKernelCalls;
        result.UpdatedInstances += value.UpdatedInstances;
    };

    for (const auto& particle : _modelParticles) {
        accumulate(particle.Particle->GetRuntimeSystem()->GetCpuUpdateDiagnostics());
    }

    for (const auto& child : _children) {
        accumulate(child->GetParticleCpuUpdateDiagnostics());
    }

    return result;
}

void ModelInstance::RunParticle(string_view particle_name, hstring bone_name, vec3 move)
{
    if (auto target_joint {FindPoseJoint(bone_name)}; target_joint) {
        if (optional<ParticleSystem> particle {_modelMngr->_particleMngr.CreateParticle(particle_name)}; particle) {
            _modelParticles.emplace_back(ModelParticleSystem {
                .Id = 0,
                .Particle = safe_alloc::make_unique<ParticleSystem>(std::move(*particle)),
                .Owner = target_joint->Owner,
                .JointIndex = target_joint->JointIndex,
                .Move = move,
                .Rot = _lookDirAngle,
                .EffectName = string(particle_name),
                .BoneName = bone_name,
            });

            RequestRedraw();
        }
    }
}

auto ModelInstance::PlayAnim(CritterStateAnim state_anim, CritterActionAnim action_anim, nptr<const int32_t> layers, float32_t ntime, ModelAnimFlags flags, float32_t playback_speed) -> bool
{
    FO_TRACE_ZONE(Model);

    FO_VERIFY_AND_THROW(std::isfinite(ntime) && ntime >= 0.0f && ntime <= 1.0f, "Invalid normalized model animation time", ntime);
    FO_VERIFY_AND_THROW(std::isfinite(playback_speed) && playback_speed > 0.0f, "Invalid model playback speed", playback_speed);

    auto prev_state_anim {_curStateAnim};
    auto prev_action_anim {_curActionAnim};

    _curStateAnim = state_anim;
    _curActionAnim = action_anim;

    // Restore rotation
    if (bool no_rotate {is_enum_set(flags, ModelAnimFlags::NoRotate)}; no_rotate != _noRotate) {
        _noRotate = no_rotate;

        if (_noRotate) {
            _deferredLookDirAngle = _lookDirAngle;
        }
        else if (!is_float_equal(_deferredLookDirAngle, _lookDirAngle)) {
            _lookDirAngle = _deferredLookDirAngle;
            RefreshMoveAnimation();
        }
    }

    // Get animation index
    auto anim_pair {std::make_pair(state_anim, action_anim)};
    float32_t speed {1.0f};
    int32_t anim_index {0};

    if (!is_enum_set(flags, ModelAnimFlags::Init)) {
        anim_index = _modelInfo->GetAnimationIndex(state_anim, action_anim, &speed);
    }

    // Check animation changes
    int32_t new_layers[MODEL_LAYERS_COUNT] {};

    if (layers) {
        memory::copy(new_layers, layers, sizeof(_curLayers));
    }
    else {
        memory::copy(new_layers, _curLayers, sizeof(_curLayers));
    }

    // Animation layers
    if (auto it {_modelInfo->_animLayerValues.find(anim_pair)}; it != _modelInfo->_animLayerValues.end()) {
        for (auto&& [layer_index, value] : it->second) {
            new_layers[layer_index] = value;
        }
    }

    bool layers_changed {!memory::compare(new_layers, _curLayers, sizeof(new_layers))};

    // Try skip redundant calls
    bool may_skip_redundant {!is_enum_set(flags, ModelAnimFlags::Init) && !is_enum_set(flags, ModelAnimFlags::PlayOnce)};

    if (may_skip_redundant && prev_state_anim == _curStateAnim && prev_action_anim == _curActionAnim && !layers_changed && flags == _playbackFlags && is_float_equal(ntime, _normalizedTime)) {
        if (!is_float_equal(playback_speed, _playbackSpeed)) {
            _playbackSpeed = playback_speed;
            _speedAdjustCur = speed * playback_speed;
            RequestRedraw();

            for (auto& child : _children) {
                if (!child->_mounted) {
                    (void)child->PlayAnim(state_anim, action_anim, layers, ntime, flags, playback_speed);
                }
            }
        }

        return false;
    }

    _playbackFlags = flags;
    _normalizedTime = ntime;
    _playbackSpeed = playback_speed;

    speed *= playback_speed;

    memory::copy(_curLayers, new_layers, sizeof(_curLayers));

    bool mesh_changed {false};
    vector<hstring> fast_transition_bones {};

    if (layers_changed || is_enum_set(flags, ModelAnimFlags::Init)) {
        // Store data to compare later
        auto old_cut_volumes {_allCutVolumes};
        auto old_severs {_allSevers};

        for (size_t i {0}; i < _allMeshes.size(); i++) {
            _allMeshesDisabled[i] = _allMeshes[i]->Disabled;
        }

        // The default link disables meshes like any layer or child link, and baked bounds already exclude them, so
        // leaving them enabled makes the runtime sprite frame disagree with the frame the bounds were baked for
        SetAnimData(_modelInfo->_animDataDefault, true);
        ApplyDisabledMeshes(_modelInfo->_animDataDefault.DisabledMesh);

        if (_parent) {
            SetAnimData(_animLink, false);
        }

        // Mark animations as unused
        for (size_t i {0}; i != _children.size(); ++i) {
            _children[i]->_childChecker = _children[i]->_mounted;
        }

        // Get unused layers and meshes
        bool unused_layers[MODEL_LAYERS_COUNT] {};

        for (int32_t i {0}; i < numeric_cast<int32_t>(MODEL_LAYERS_COUNT); i++) {
            if (new_layers[i] == 0) {
                continue;
            }

            for (const auto& link : _modelInfo->_animData) {
                if (link.Layer == i && link.LayerValue == new_layers[i] && link.ChildName.empty()) {
                    for (auto j : link.DisabledLayer) {
                        unused_layers[j] = true;
                    }

                    ApplyDisabledMeshes(link.DisabledMesh);
                }
            }
        }

        if (_parent) {
            for (auto j : _animLink.DisabledLayer) {
                unused_layers[j] = true;
            }

            ApplyDisabledMeshes(_animLink.DisabledMesh);
        }

        // Append animations
        set<uint32_t> keep_alive_particles {};

        for (int32_t i {0}; i < numeric_cast<int32_t>(MODEL_LAYERS_COUNT); i++) {
            if (unused_layers[i] || new_layers[i] == 0) {
                continue;
            }

            for (auto& link : _modelInfo->_animData) {
                if (link.Layer == i && link.LayerValue == new_layers[i]) {
                    if (link.ChildName.empty()) {
                        SetAnimData(link, false);
                        continue;
                    }

                    if (link.IsParticles) {
                        bool available {false};

                        for (const auto& model_particle : _modelParticles) {
                            if (model_particle.Id == link.Id) {
                                available = true;
                                break;
                            }
                        }

                        if (!available) {
                            FO_VERIFY_AND_THROW(link.LinkBone, "Particle model link has no target bone");
                            auto target_joint {FindPoseJoint(link.LinkBone)};
                            FO_VERIFY_AND_THROW(target_joint, "Particle model link target bone not found");

                            optional<ParticleSystem> particle {_modelMngr->_particleMngr.CreateParticle(link.ChildName)};
                            FO_VERIFY_AND_THROW(particle, "Particle was not found for a model link", link.ChildName);
                            _modelParticles.emplace_back(ModelParticleSystem {
                                .Id = link.Id,
                                .Particle = safe_alloc::make_unique<ParticleSystem>(std::move(*particle)),
                                .Owner = target_joint->Owner,
                                .JointIndex = target_joint->JointIndex,
                                .Move = vec3 {link.MoveX, link.MoveY, link.MoveZ},
                                .Rot = link.RotY,
                                .EffectName = link.ChildName,
                                .BoneName = link.LinkBone,
                            });
                        }

                        keep_alive_particles.insert(link.Id);
                    }
                    else {
                        bool available {false};

                        for (size_t child_index {0}; child_index != _children.size(); ++child_index) {
                            auto child {_children[child_index].as_ptr()};

                            if (child->_animLink.Id == link.Id) {
                                child->_childChecker = true;
                                available = true;
                                break;
                            }
                        }

                        if (!available) {
                            auto create_child_model {[this, &link]() -> unique_ptr<ModelInstance> {
                                auto model {_modelMngr->CreateModel(link.ChildName)};
                                FO_VERIFY_AND_THROW(model, "Child model was not found for a model link", link.ChildName);
                                return model.take_not_null();
                            }};

                            // Link to main bone
                            if (link.LinkBone) {
                                auto target_joint {_modelInfo->_poseJointIndexes.find(link.LinkBone)};
                                FO_VERIFY_AND_THROW(target_joint != _modelInfo->_poseJointIndexes.end(), "Model link target joint not found", link.LinkBone, _modelInfo->_fileName);

                                auto model {create_child_model()};

                                mesh_changed = true;
                                model->_parent = this;
                                model->_parentJointIndex = target_joint->second;
                                model->_animLink = link;
                                model->SetAnimData(link, false);
                                _children.emplace_back(std::move(model));

                                if (_modelInfo->_fastTransitionBones.count(link.LinkBone) != 0) {
                                    fast_transition_bones.emplace_back(link.LinkBone);
                                }
                            }
                            // Link all bones
                            else {
                                auto model {create_child_model()};
                                model->_linkJoints = ResolveModelPoseJointLinks(_modelInfo->_poseJointIndexes, model->_modelInfo->_poseJointRuntimeNames);

                                FO_VERIFY_AND_THROW(!model->_linkJoints.empty(), "Child model has no common bones for a model link", link.ChildName);

                                mesh_changed = true;
                                model->_parent = this;
                                model->_parentJointIndex = GetPoseJointIndex(_modelInfo->_hierarchy->_rootBone);
                                model->_animLink = link;
                                model->SetAnimData(link, false);
                                _children.emplace_back(std::move(model));
                            }
                        }
                    }
                }
            }
        }

        // Erase unused stuff
        for (auto it {_children.begin()}; it != _children.end();) {
            auto child {it->as_ptr()};

            if (!child->_childChecker) {
                mesh_changed = true;
                InvalidateCombinedMeshes();

                std::erase_if(_modelParticles, [child](const ModelParticleSystem& particle) { return particle.Owner == child; });
                it = _children.erase(it);
            }
            else {
                ++it;
            }
        }

        for (auto it {_modelParticles.begin()}; it != _modelParticles.end();) {
            if (it->Id != 0 && keep_alive_particles.count(it->Id) == 0) {
                it = _modelParticles.erase(it);
            }
            else {
                ++it;
            }
        }

        // Check for mesh changes
        if (!mesh_changed) {
            for (size_t i {0}; i < _allMeshes.size() && !mesh_changed; i++) {
                mesh_changed = _allMeshes[i]->LastEffect != _allMeshes[i]->CurEffect;
            }
        }
        if (!mesh_changed) {
            for (size_t i {0}; i < _allMeshes.size() && !mesh_changed; i++) {
                for (size_t k {0}; k < MODEL_MAX_TEXTURES && !mesh_changed; k++) {
                    mesh_changed = _allMeshes[i]->LastTexures[k] != _allMeshes[i]->CurTexures[k];
                }
            }
        }
        if (!mesh_changed) {
            for (size_t i {0}; i < _allMeshes.size() && !mesh_changed; i++) {
                mesh_changed = _allMeshesDisabled[i] != _allMeshes[i]->Disabled;
            }
        }

        // Affect cuts
        if (!mesh_changed) {
            mesh_changed = _allCutVolumes != old_cut_volumes || _allSevers != old_severs;
        }
    }

    if (_bodyAnimController && anim_index >= 0) {
        _playOnceAnimPlaying = is_enum_set(flags, ModelAnimFlags::PlayOnce);
    }
    else if (_bodyAnimController) {
        _bodyAnimController->ResetEvents();
        _bodyAnimController->SetTrackEnable(0, false);
        _bodyAnimController->SetTrackEnable(1, false);
        _playOnceAnimPlaying = false;
    }

    RefreshMoveAnimation();

    if (_bodyAnimController && anim_index >= 0) {
        int32_t new_track {_curTrack == 0 ? 1 : 0};
        _animDuration = _bodyAnimController->GetAnimDuration(anim_index);

        // Turn off fast transition bones on other tracks
        if (!fast_transition_bones.empty()) {
            _bodyAnimController->ResetBonesTransition(new_track, fast_transition_bones);
            _animationBodyJointMasks[numeric_cast<size_t>(_curTrack)].clear();
        }

        _bodyAnimController->ResetEvents();

        bool no_smooth {is_enum_set(flags, ModelAnimFlags::NoSmooth) || is_enum_set(flags, ModelAnimFlags::Freeze) || is_enum_set(flags, ModelAnimFlags::Init)};
        bool looping {!is_enum_set(flags, ModelAnimFlags::PlayOnce) && !is_enum_set(flags, ModelAnimFlags::Freeze) && !is_enum_set(flags, ModelAnimFlags::Init)};
        timespan smooth_time {no_smooth ? timespan::zero : _modelMngr->_moveTransitionTime};
        timespan anim_start_time {ScaleModelAnimationTime(_animDuration, ntime)};

        if (looping) {
            anim_start_time = std::min(anim_start_time, std::max(_animDuration - ANIMATION_END_EXCLUSION, timespan::zero));
        }

        timespan anim_duration {is_enum_set(flags, ModelAnimFlags::Freeze) || is_enum_set(flags, ModelAnimFlags::Init) ? timespan::zero : _animDuration - anim_start_time};

        // Disable current track
        if (no_smooth) {
            _bodyAnimController->SetTrackEnable(_curTrack, false);
        }
        else {
            _bodyAnimController->AddEventEnable(_curTrack, false, smooth_time);
            _bodyAnimController->AddEventSpeed(_curTrack, 0.0f, {}, smooth_time);
            _bodyAnimController->AddEventWeight(_curTrack, 0.0f, {}, smooth_time);
        }

        // Enable the new track
        _curTrack = new_track;
        _speedAdjustCur = speed;

        _bodyAnimController->SetTrackEnable(new_track, true);
        _bodyAnimController->SetTrackAnimation(new_track, anim_index, nullptr);
        _animationBodyJointMasks[numeric_cast<size_t>(new_track)].clear();
        _bodyAnimController->SetTrackLooping(new_track, looping);
        _bodyAnimController->SetTrackPosition(new_track, anim_start_time);
        _bodyAnimController->AddEventSpeed(new_track, 1.0f, {}, {});

        if (!looping) {
            _bodyAnimController->AddEventSpeed(new_track, 0.0f, anim_duration, {});
        }

        _bodyAnimController->AddEventWeight(new_track, 1.0f, {}, smooth_time);
        _bodyAnimController->AdvanceTimeline({});

        if ((_isMoving || _turnAnimPlaying) && _moveAnimController) {
            _moveAnimController->AdvanceTimeline({});
        }

        // Force redraw
        RequestRedraw();
    }

    // Set animation for children
    for (size_t i {0}; i != _children.size(); ++i) {
        if (!_children[i]->_mounted && _children[i]->PlayAnim(state_anim, action_anim, layers, ntime, flags, playback_speed)) {
            mesh_changed = true;
        }
    }

    // Regenerate mesh for drawing
    if (!_parent && mesh_changed) {
        GenerateCombinedMeshes();
    }

    // Nothing above a mounted model plays it, so it brings its own mesh and frame changes to the drawing root
    if (_mounted && !is_enum_set(flags, ModelAnimFlags::Init)) {
        ptr<ModelInstance> root {GetRoot()};

        if (mesh_changed) {
            root->GenerateCombinedMeshes();
        }

        root->RefreshFrameLayout();
        root->RequestRedraw();
    }

    // The Init pass runs before the caller assigns _parent, so an attachment would be laid out as a root: its
    // bounds and shadow start at the joint it hangs from. A real root gets the layout the constructor left dirty
    if (!_parent && !is_enum_set(flags, ModelAnimFlags::Init)) {
        RefreshFrameLayout();
    }

    return mesh_changed;
}

void ModelInstance::SetMovementState(bool movement_enabled, bool moving, int32_t moving_speed)
{
    FO_VERIFY_AND_THROW(moving_speed >= 0, "Invalid movement speed", moving_speed);

    _movementEnabled = movement_enabled;
    _isMoving = movement_enabled && moving;

    _movingSpeed = moving_speed;

    if (!_movementEnabled) {
        if (_moveAnimController && (_curMovingAnimIndex != -1 || _moveAnimController->GetTrackEnable(0) || _moveAnimController->GetTrackEnable(1))) {
            _moveAnimController->ResetEvents();
            _moveAnimController->SetTrackEnable(0, false);
            _moveAnimController->SetTrackEnable(1, false);
            _curMovingAnimIndex = -1;
            RequestRedraw();
        }

        _turnAnimPlaying = false;
        _movingContext = CritterAnimationContext::Default;
    }

    RefreshMoveAnimation();
}

void ModelInstance::RefreshMoveAnimation()
{
    FO_TRACE_ZONE(Model);

    // Every input of the selection changes only through a nested refresh, so a newer request supersedes this one
    uint32_t request {++_moveAnimationRequest};

    if (!_moveAnimController) {
        return;
    }

    if (!_movementEnabled) {
        return;
    }

    // Frozen body poses own the whole skeleton. A standing one-shot also releases the movement layer until it ends
    if (is_enum_set(_playbackFlags, ModelAnimFlags::Freeze) || (!_isMoving && _playOnceAnimPlaying)) {
        _moveAnimController->ResetEvents();
        _moveAnimController->SetTrackEnable(0, false);
        _moveAnimController->SetTrackEnable(1, false);
        _curMovingAnimIndex = -1;
        _turnAnimPlaying = false;
        _movingContext = CritterAnimationContext::Default;

        return;
    }

    auto state_anim {CritterStateAnim::None};
    auto action_anim {CritterActionAnim::None};
    auto context {CritterAnimationContext::Default};
    bool moving_back {_isMovingBack};
    bool turning {_turnAnimPlaying};
    float32_t move_angle {_moveDirAngle};
    float32_t target_angle {_targetMoveDirAngle};

    if (_isMoving) {
        context = GetMovingContext();
        moving_back = context == CritterAnimationContext::MovingBack;
        turning = false;
    }
    else {
        if (moving_back) {
            move_angle = target_angle = _lookDirAngle;
        }

        state_anim = _curStateAnim;
        moving_back = false;

        float32_t angle_diff {GeometryHelper::GetDirAngleDiffSided(target_angle, _lookDirAngle)};

        if (std::abs(angle_diff) > _modelMngr->_settings->Render.CritterTurnAngle) {
            target_angle = _lookDirAngle;
            context = angle_diff < 0.0f ? CritterAnimationContext::TurnRight : CritterAnimationContext::TurnLeft;
            turning = true;
        }
        else if (turning) {
            context = _movingContext;
        }
    }

    auto flags {CritterAnimationFlags::None};
    float32_t normalized_time {0.0f};
    float32_t playback_speed {1.0f};

    if (_animInitCallback) {
        _animInitCallback(context, _movingSpeed, state_anim, action_anim, flags, normalized_time, playback_speed);
    }

    if (_moveAnimationRequest != request) {
        return;
    }

    FO_VERIFY_AND_THROW(std::isfinite(normalized_time) && normalized_time >= 0.0f && normalized_time <= 1.0f, "Invalid normalized movement animation time", normalized_time);
    FO_VERIFY_AND_THROW(std::isfinite(playback_speed) && playback_speed > 0.0f, "Invalid movement playback speed", playback_speed);

    bool context_changed {_movingContext != context};
    float32_t speed {1.0f};
    int32_t anim_index {_modelInfo->GetAnimationIndex(state_anim, action_anim, &speed)};

    speed *= playback_speed;

    bool frozen {is_enum_set(flags, CritterAnimationFlags::Freeze)};

    if (frozen) {
        speed = 0.0f;
    }

    if (anim_index != -1) {
        FO_VERIFY_AND_THROW(std::isfinite(speed), "Effective movement animation speed is not finite", speed);
    }

    bool same_selection {!context_changed && anim_index == _curMovingAnimIndex && flags == _movementFlags && is_float_equal(normalized_time, _movementNormalizedTime)};
    bool retime {same_selection && anim_index != -1 && !is_float_equal(_moveAnimController->GetTrackSpeed(_curMoveTrack), speed)};
    timespan smooth_time {frozen ? timespan::zero : MOVE_TRACK_TRANSITION_TIME};
    timespan start_time {};
    optional<timespan> completion_time {};

    if (retime && turning && !frozen) {
        timespan remaining {std::max(_moveAnimController->GetAnimDuration(anim_index) - _moveAnimController->GetTrackPosition(_curMoveTrack), timespan::zero)};
        completion_time = ScaleModelAnimationTime(remaining, 1.0 / speed);
    }
    else if (!same_selection && anim_index != -1) {
        timespan duration {_moveAnimController->GetAnimDuration(anim_index)};
        start_time = ScaleModelAnimationTime(duration, normalized_time);

        if (!frozen && !turning) {
            start_time = std::min(start_time, std::max(duration - ANIMATION_END_EXCLUSION, timespan::zero));
        }

        if (turning && !frozen) {
            completion_time = ScaleModelAnimationTime(duration - start_time, 1.0 / speed);
        }
    }

    if (completion_time) {
        FO_VERIFY_AND_THROW(*completion_time >= timespan::zero, "Movement animation completion time is negative", *completion_time);
    }

    _isMovingBack = moving_back;
    _turnAnimPlaying = turning;
    _moveDirAngle = move_angle;
    _targetMoveDirAngle = target_angle;
    _movingContext = context;

    if (same_selection) {
        if (retime) {
            // Retiming must not seek, and pending speed/completion events must not restore the previous selection
            _moveAnimController->ResetEvents();

            int32_t previous_track {_curMoveTrack == 0 ? 1 : 0};

            _moveAnimController->AddEventEnable(previous_track, false, MOVE_TRACK_TRANSITION_TIME);
            _moveAnimController->AddEventSpeed(previous_track, 0.0f, {}, MOVE_TRACK_TRANSITION_TIME);
            _moveAnimController->AddEventWeight(previous_track, 0.0f, {}, MOVE_TRACK_TRANSITION_TIME);
            _moveAnimController->AddEventWeight(_curMoveTrack, 1.0f, {}, MOVE_TRACK_TRANSITION_TIME);
            _moveAnimController->SetTrackSpeed(_curMoveTrack, speed);

            if (completion_time) {
                _moveAnimController->AddEventEnable(_curMoveTrack, false, *completion_time);
            }

            RequestRedraw();
        }

        return;
    }

    _movementFlags = flags;
    _movementNormalizedTime = normalized_time;
    _curMovingAnimIndex = anim_index;
    _frameLayoutDirty = true;
    RequestRedraw();

    if (anim_index != -1) {
        int32_t new_track {_curMoveTrack == 0 ? 1 : 0};

        _moveAnimController->ResetEvents();

        _moveAnimController->AddEventEnable(_curMoveTrack, false, smooth_time);
        _moveAnimController->AddEventSpeed(_curMoveTrack, 0.0f, {}, smooth_time);
        _moveAnimController->AddEventWeight(_curMoveTrack, 0.0f, {}, smooth_time);

        _moveAnimController->SetTrackEnable(new_track, true);
        _moveAnimController->SetTrackAnimation(new_track, anim_index, &_modelMngr->_legBones);
        _animationMovementJointMasks[numeric_cast<size_t>(new_track)].clear();
        _moveAnimController->SetTrackLooping(new_track, !frozen && !turning);
        _moveAnimController->SetTrackPosition(new_track, start_time);

        _moveAnimController->AddEventSpeed(new_track, speed, {}, smooth_time);
        _moveAnimController->AddEventWeight(new_track, 1.0f, {}, smooth_time);

        if (completion_time) {
            _moveAnimController->AddEventEnable(new_track, false, *completion_time);
        }

        _curMoveTrack = new_track;
    }
    else {
        _moveAnimController->ResetEvents();

        _moveAnimController->AddEventEnable(_curMoveTrack, false, smooth_time);
        _moveAnimController->AddEventSpeed(_curMoveTrack, 0.0f, {}, smooth_time);
        _moveAnimController->AddEventWeight(_curMoveTrack, 0.0f, {}, smooth_time);
    }
}

void ModelInstance::SetAnimInitCallback(function<void(CritterAnimationContext, int32_t, CritterStateAnim&, CritterActionAnim&, CritterAnimationFlags&, float32_t&, float32_t&)> anim_init)
{
    _animInitCallback = std::move(anim_init);
}

void ModelInstance::SetAnimationEventCallback(function<void(hstring, hstring)> anim_event)
{
    _animEventCallback = std::move(anim_event);
}

auto ModelInstance::HasAnimation(CritterStateAnim state_anim, CritterActionAnim action_anim) const noexcept -> bool
{
    auto index {std::make_pair(state_anim, action_anim)};
    auto it {_modelInfo->_animIndexes.find(index)};

    return it != _modelInfo->_animIndexes.end();
}

auto ModelInstance::ResolveAnimation(CritterStateAnim& state_anim, CritterActionAnim& action_anim) -> bool
{
    return _modelInfo->GetAnimationIndex(state_anim, action_anim, nullptr) != -1;
}

auto ModelInstance::GetMovingContext() const noexcept -> CritterAnimationContext
{
    if (!_moveAnimController) {
        return _isMoving ? CritterAnimationContext::Moving : CritterAnimationContext::Default;
    }

    if (_isMoving) {
        float32_t angle_diff {GeometryHelper::GetDirAngleDiff(_targetMoveDirAngle, _lookDirAngle)};
        bool forward {_modelInfo->_disableBackwardAnim || (!_isMovingBack && angle_diff <= 95.0f) || (_isMovingBack && angle_diff <= 85.0f)};

        return forward ? CritterAnimationContext::Moving : CritterAnimationContext::MovingBack;
    }

    return _movingContext;
}

auto ModelInstance::IsAnimationPlaying() const -> bool
{
    if (_bodyAnimController) {
        bool track0_playing {_bodyAnimController->GetTrackEnable(0) && _bodyAnimController->GetTrackSpeed(0) > 0.0f};
        bool track1_playing {_bodyAnimController->GetTrackEnable(1) && _bodyAnimController->GetTrackSpeed(1) > 0.0f};
        return track0_playing || track1_playing;
    }
    else {
        return false;
    }
}

auto ModelInstance::GetDrawSize() const -> isize32
{
    FO_VERIFY_AND_THROW(_frameSize.width % FRAME_SCALE == 0, "3D model frame width is not aligned to the frame scale", _frameSize.width, FRAME_SCALE);
    FO_VERIFY_AND_THROW(_frameSize.height % FRAME_SCALE == 0, "3D model frame height is not aligned to the frame scale", _frameSize.height, FRAME_SCALE);

    return {_frameSize.width / FRAME_SCALE, _frameSize.height / FRAME_SCALE};
}

auto ModelInstance::GetShadowBlur() const noexcept -> float32_t
{
    if (!IsSpriteShadowEnabled()) {
        return 0.0f;
    }

    return ResolveModelShadowBlur(_modelMngr->_settings->Render.ModelShadowBlur);
}

auto ModelInstance::GetSpriteBounds() const -> optional<ModelSpriteBounds>
{
    FO_TRACE_ZONE(Model);

    return CalculateSpriteBounds(_spriteBoundsPoseReady, true);
}

auto ModelInstance::PredictSpriteBounds() const -> optional<ModelSpriteBounds>
{
    FO_TRACE_ZONE(Model);

    // Live particles still sit where the previous pose left them, so only the pose itself can account for them
    return CalculateSpriteBounds(false, false);
}

auto ModelInstance::CalculateSpriteBounds(bool posed, bool live_particles) const -> optional<ModelSpriteBounds>
{
    if (_frameSize.width <= 0 || _frameSize.height <= 0 || _frameSize.width % FRAME_SCALE != 0 || _frameSize.height % FRAME_SCALE != 0) {
        return std::nullopt;
    }

    bool force_full_frame {_modelMngr->_effectMngr->Effects.SkinnedModel != _modelMngr->_effectMngr->Effects.SkinnedModelDefault};
    int32_t frame_width {_frameSize.width / FRAME_SCALE};
    int32_t frame_height {_frameSize.height / FRAME_SCALE};
    ipos32 root_pos {_framePivot};
    mat44 root_transformation {posed ? _parentMatrix : MakeRootTransformation(root_pos, const_numeric_cast<float32_t>(FRAME_SCALE))};
    vec3 ground_pos {posed ? _groundPos : vec3 {root_transformation[3][0], root_transformation[3][1], root_transformation[3][2]}};
    bool include_shadow {IsSpriteShadowEnabled()};
    float32_t shadow_margin {GetModelShadowBlurMargin(GetShadowBlur())};

    if (include_shadow && (!std::isfinite(ground_pos.x) || !std::isfinite(ground_pos.y) || !std::isfinite(ground_pos.z))) {
        return std::nullopt;
    }

    const int32_t viewport[4] {0, 0, _frameSize.width, _frameSize.height};
    mat44 identity {1.0f};
    // The model matrix is the identity here, so the clip matrix is the frame projection itself. Combining once
    // keeps each baked-envelope corner projection below to a single matrix-vector product
    mat44 frame_clip_matrix {_frameProj * identity};
    float32_t frame_scale {const_numeric_cast<float32_t>(FRAME_SCALE)};

    // Every clip matrix here is affine, so the perspective divide is a division by one; proving it once lets each
    // projection below drop three divisions, and a non-affine matrix is an engine defect rather than bad content
    auto is_affine_clip_matrix {[](const mat44& matrix) noexcept { //
        return matrix[0][3] == 0.0f && matrix[1][3] == 0.0f && matrix[2][3] == 0.0f && matrix[3][3] == 1.0f;
    }};

    float32_t viewport_offset_x {numeric_cast<float32_t>(viewport[0])};
    float32_t viewport_offset_y {numeric_cast<float32_t>(viewport[1])};
    float32_t viewport_width {numeric_cast<float32_t>(viewport[2])};
    float32_t viewport_height {numeric_cast<float32_t>(viewport[3])};
    // Sums in the same order as the general matrix-vector product it replaces, so the result is bit-identical
    auto project_affine {[&](vec3 obj_pos, const mat44& clip_matrix) noexcept -> fpos32 {
        float32_t clip_x {(clip_matrix[0][0] * obj_pos.x + clip_matrix[1][0] * obj_pos.y) + (clip_matrix[2][0] * obj_pos.z + clip_matrix[3][0])};
        float32_t clip_y {(clip_matrix[0][1] * obj_pos.x + clip_matrix[1][1] * obj_pos.y) + (clip_matrix[2][1] * obj_pos.z + clip_matrix[3][1])};

        return fpos32 {(clip_x * 0.5f + 0.5f) * viewport_width + viewport_offset_x, (clip_y * 0.5f + 0.5f) * viewport_height + viewport_offset_y};
    }};

    FO_STRONG_ASSERT(is_affine_clip_matrix(frame_clip_matrix), "Model sprite frame clip matrix is not affine", _modelInfo->_fileName);
    bool has_projected_point {false};
    float32_t min_x {};
    float32_t min_y {};
    float32_t max_x {};
    float32_t max_y {};

    // Sprite-pixel length of a world-space extent under the frame projection. The projection is orthographic, so the
    // difference between two projected points is exact and independent of where they sit in the frame
    auto project_sprite_length {[&](float32_t world_length) -> optional<float32_t> {
        fpos32 projected_origin {project_affine(vec3 {}, frame_clip_matrix)};
        fpos32 projected_offset {project_affine(vec3 {world_length, 0.0f, 0.0f}, frame_clip_matrix)};

        if (!std::isfinite(projected_origin.x) || !std::isfinite(projected_offset.x)) {
            return std::nullopt;
        }

        return std::abs(projected_offset.x - projected_origin.x) / frame_scale;
    }};

    // The padding carries a particle's camera-facing billboard radius, a screen-space disc around the position
    // rather than another world point; mesh geometry passes zero
    fpos32 last_projected_point {};
    auto include_projected_point {[&](vec3 world_pos, float32_t padding) -> bool {
        fpos32 projected_pos {project_affine(world_pos, frame_clip_matrix)};

        if (!std::isfinite(projected_pos.x) || !std::isfinite(projected_pos.y)) {
            return false;
        }

        last_projected_point = projected_pos;

        float32_t sprite_x {projected_pos.x / frame_scale};
        float32_t sprite_y {(numeric_cast<float32_t>(_frameSize.height) - projected_pos.y) / frame_scale};

        if (!has_projected_point) {
            min_x = sprite_x - padding;
            max_x = sprite_x + padding;
            min_y = sprite_y - padding;
            max_y = sprite_y + padding;
            has_projected_point = true;
        }
        else {
            min_x = std::min(min_x, sprite_x - padding);
            min_y = std::min(min_y, sprite_y - padding);
            max_x = std::max(max_x, sprite_x + padding);
            max_y = std::max(max_y, sprite_y + padding);
        }

        return true;
    }};

    // The facing-0 projection of the world point, captured before the shadow projection below overwrites
    // last_projected_point, so the all-facings sweep can reuse it
    fpos32 world_point_projection {};
    auto include_world_point {[&](vec3 world_pos) -> bool {
        if (!include_projected_point(world_pos, 0.0f)) {
            return false;
        }

        world_point_projection = last_projected_point;

        if (include_shadow) {
            vec3 shadow_pos {world_pos};
            float32_t shadow_distance {(shadow_pos.y - ground_pos.y) * SHADOW_CAMERA_ANGLE_COS};
            shadow_distance -= (ground_pos.z - shadow_pos.z) * SHADOW_CAMERA_ANGLE_SIN;
            shadow_pos.y -= shadow_distance * SHADOW_CAMERA_ANGLE_COS;
            shadow_distance *= SHADOW_ANGLE_TAN;
            shadow_pos.y += shadow_distance * SHADOW_CAMERA_ANGLE_SIN;
            shadow_pos.z -= 10.0f;

            if (!include_projected_point(shadow_pos, shadow_margin)) {
                return false;
            }
        }

        return true;
    }};

    // The sprite frame must stay fixed while the model turns. The bake has already reduced both the root mesh and
    // every selectable model link to conservative 3D envelopes, so only their corners need the facing sweep here
    mat44 facing_prefix {glm::translate(mat44 {1.0f}, Convert2dTo3d(_framePivot)) * _matTransBase * _matRot};
    FO_STRONG_ASSERT(is_affine_clip_matrix(facing_prefix), "Model sprite facing prefix matrix is not affine", _modelInfo->_fileName);

    // Preserve the exact homogeneous row required by the division-free orthographic projection
    mat44 facing_prefix_inverse {glm::affineInverse(facing_prefix)};
    auto facing_delta_matrix {[&](float32_t degrees) -> mat44 { //
        return facing_prefix * glm::rotate(mat44 {1.0f}, degrees * DEG_TO_RAD_FLOAT, vec3 {0.0f, 1.0f, 0.0f}) * facing_prefix_inverse;
    }};

    mat44 facing_rotation_90 {facing_delta_matrix(90.0f)};
    mat44 facing_rotation_180 {facing_delta_matrix(180.0f)};
    // Matrix product is associative, so Proj*(R*v) == (Proj*R)*v: folding each facing rotation into the clip
    // matrix once per call turns every sample into one matrix-vector product instead of two
    mat44 clip_matrix_facing_90 {frame_clip_matrix * facing_rotation_90};
    mat44 clip_matrix_facing_180 {frame_clip_matrix * facing_rotation_180};

    FO_STRONG_ASSERT(is_affine_clip_matrix(clip_matrix_facing_90) && is_affine_clip_matrix(clip_matrix_facing_180), "Model sprite facing clip matrix is not affine", _modelInfo->_fileName);

    // A projected coordinate traces a sinusoid as the model turns, so three samples give its continuous min/max over
    // every facing, where four discrete ones would give a facing-dependent union
    auto harmonic_range {[](float32_t value_0, float32_t value_90, float32_t value_180) -> pair<float32_t, float32_t> {
        float64_t center {(numeric_cast<float64_t>(value_0) + numeric_cast<float64_t>(value_180)) * 0.5};
        float64_t cosine {(numeric_cast<float64_t>(value_0) - numeric_cast<float64_t>(value_180)) * 0.5};
        float64_t sine {numeric_cast<float64_t>(value_90) - center};
        // Plain sqrt rather than std::hypot: sprite-pixel half-differences square to ~1e8 against a float64 range
        // of ~1e308, so the overflow-safe scaling only costs, twice per vertex
        float64_t radius {std::sqrt(cosine * cosine + sine * sine)};
        return {numeric_cast<float32_t>(center - radius), numeric_cast<float32_t>(center + radius)};
    }};

    bool has_all_facings_point {false};
    float32_t all_facings_min_x {};
    float32_t all_facings_min_y {};
    float32_t all_facings_max_x {};
    float32_t all_facings_max_y {};
    // Takes the facing-0 projection from the caller: include_world_point already projected this exact point
    // through the same clip matrix, so recomputing it doubled one of the three corner projections
    auto include_mesh_all_facings {[&](vec3 world_pos, fpos32 projected_0, float32_t padding) {
        fpos32 projected_90 {project_affine(world_pos, clip_matrix_facing_90)};
        fpos32 projected_180 {project_affine(world_pos, clip_matrix_facing_180)};

        if (!std::isfinite(projected_0.x) || !std::isfinite(projected_0.y) || !std::isfinite(projected_90.x) || !std::isfinite(projected_90.y) || !std::isfinite(projected_180.x) || !std::isfinite(projected_180.y)) {
            return;
        }

        float32_t frame_height_sprite {numeric_cast<float32_t>(_frameSize.height)};
        auto [swept_x_min, swept_x_max] {harmonic_range(projected_0.x / frame_scale, projected_90.x / frame_scale, projected_180.x / frame_scale)};
        auto [swept_y_min, swept_y_max] {harmonic_range((frame_height_sprite - projected_0.y) / frame_scale, (frame_height_sprite - projected_90.y) / frame_scale, (frame_height_sprite - projected_180.y) / frame_scale)};
        float32_t x_min {swept_x_min - padding};
        float32_t x_max {swept_x_max + padding};
        float32_t y_min {swept_y_min - padding};
        float32_t y_max {swept_y_max + padding};

        if (!has_all_facings_point) {
            all_facings_min_x = x_min;
            all_facings_max_x = x_max;
            all_facings_min_y = y_min;
            all_facings_max_y = y_max;
            has_all_facings_point = true;
        }
        else {
            all_facings_min_x = std::min(all_facings_min_x, x_min);
            all_facings_max_x = std::max(all_facings_max_x, x_max);
            all_facings_min_y = std::min(all_facings_min_y, y_min);
            all_facings_max_y = std::max(all_facings_max_y, y_max);
        }
    }};

    if (posed) {
        for (size_t mesh_index {0}; mesh_index < _actualCombinedMeshesCount; mesh_index++) {
            force_full_frame = force_full_frame || _combinedMeshes[mesh_index]->DrawEffect;
        }
    }

    ModelBounds3D baked_bounds {CollectActiveAnimationBounds(posed)};

    for (uint32_t corner_index {0}; corner_index < 8; corner_index++) {
        vec3 root_pos_3d {
            (corner_index & 1U) != 0 ? baked_bounds.Max.x : baked_bounds.Min.x,
            (corner_index & 2U) != 0 ? baked_bounds.Max.y : baked_bounds.Min.y,
            (corner_index & 4U) != 0 ? baked_bounds.Max.z : baked_bounds.Min.z,
        };
        glm::vec4 transformed_pos {root_transformation * glm::vec4 {root_pos_3d, 1.0f}};

        if (!std::isfinite(transformed_pos.x) || !std::isfinite(transformed_pos.y) || !std::isfinite(transformed_pos.z) || !is_float_equal(transformed_pos.w, 1.0f) || !include_world_point(vec3 {transformed_pos})) {
            return std::nullopt;
        }

        include_mesh_all_facings(vec3 {transformed_pos}, world_point_projection, 0.0f);
    }

    auto include_particle_bounds {[&](ptr<const ModelInstance> model, const auto& recurse) -> bool {
        for (const auto& model_particle : model->_modelParticles) {
            if (!model_particle.Initialized) {
                continue;
            }

            // A dormant system reserves nothing, or every model with an occasional effect would carry an inflated
            // frame; once it emits, the render's frame-expansion pass grows the frame to fit
            optional<ParticleBounds3D> live_bounds {model_particle.Particle->GetLiveBounds()};

            if (!live_bounds) {
                continue;
            }

            // Added as padding rather than fed in as another world point, which the all-facings sweep would rotate,
            // reserving far more than a camera-facing quad covers
            optional<float32_t> billboard_padding {project_sprite_length(live_bounds->BillboardRadius)};

            if (!billboard_padding) {
                return false;
            }

            for (uint32_t corner_index {0}; corner_index < 8; corner_index++) {
                vec3 corner {
                    (corner_index & 1U) != 0 ? live_bounds->PositionMax.x : live_bounds->PositionMin.x,
                    (corner_index & 2U) != 0 ? live_bounds->PositionMax.y : live_bounds->PositionMin.y,
                    (corner_index & 4U) != 0 ? live_bounds->PositionMax.z : live_bounds->PositionMin.z,
                };

                if (!include_projected_point(corner, *billboard_padding)) {
                    return false;
                }

                // Swept over all facings like the mesh geometry so a turn cannot clip the effect; only the position
                // is swept, since the quad faces the camera at every facing
                include_mesh_all_facings(corner, last_projected_point, *billboard_padding);
            }

            force_full_frame = true;
        }

        for (const auto& child : model->_children) {
            if (!recurse(child.as_ptr(), recurse)) {
                return false;
            }
        }

        return true;
    }};

    if ((live_particles && !include_particle_bounds(this, include_particle_bounds)) || !has_projected_point) {
        return std::nullopt;
    }

    float32_t frame_width_float {numeric_cast<float32_t>(frame_width)};
    float32_t frame_height_float {numeric_cast<float32_t>(frame_height)};
    float32_t guard_padding {const_numeric_cast<float32_t>(SPRITE_BOUNDS_GUARD_PADDING)};

    // The frame must contain the current-facing crop (min_x..max_x, which also carries the shadow and any live
    // particles) and the mesh geometry across all facings, so it stays a fixed size while the critter turns
    float32_t frame_min_x {min_x};
    float32_t frame_min_y {min_y};
    float32_t frame_max_x {max_x};
    float32_t frame_max_y {max_y};

    if (has_all_facings_point) {
        frame_min_x = std::min(frame_min_x, all_facings_min_x);
        frame_min_y = std::min(frame_min_y, all_facings_min_y);
        frame_max_x = std::max(frame_max_x, all_facings_max_x);
        frame_max_y = std::max(frame_max_y, all_facings_max_y);
    }

    auto required_frame {CalculateModelSpriteFramePlacement(frame_min_x, frame_min_y, frame_max_x, frame_max_y, root_pos, guard_padding, _layoutDrawSize)};

    if (!required_frame) {
        return std::nullopt;
    }

    int32_t left {force_full_frame ? 0 : iround<int32_t>(std::clamp(std::floor(min_x) - guard_padding, 0.0f, frame_width_float))};
    int32_t top {force_full_frame ? 0 : iround<int32_t>(std::clamp(std::floor(min_y) - guard_padding, 0.0f, frame_height_float))};
    int32_t right {force_full_frame ? frame_width : iround<int32_t>(std::clamp(std::ceil(max_x) + guard_padding, 0.0f, frame_width_float))};
    int32_t bottom {force_full_frame ? frame_height : iround<int32_t>(std::clamp(std::ceil(max_y) + guard_padding, 0.0f, frame_height_float))};

    if (right <= left || bottom <= top) {
        return std::nullopt;
    }

    auto collect_enabled_clip_indices {[](const optional<ModelAnimationController>& controller) -> pair<array<int32_t, 2>, uint8_t> {
        array<int32_t, 2> clip_indices {-1, -1};
        uint8_t clip_count {0};

        if (controller) {
            for (int32_t track {0}; track < 2; track++) {
                ModelAnimationController::TrackState state {controller->GetTrackState(track)};

                if (!state.Enabled || (clip_count != 0 && clip_indices[0] == state.ClipIndex)) {
                    continue;
                }

                clip_indices[clip_count++] = state.ClipIndex;
            }
        }

        if (clip_count == 2 && clip_indices[1] < clip_indices[0]) {
            std::swap(clip_indices[0], clip_indices[1]);
        }

        return {clip_indices, clip_count};
    }};

    auto [body_animation_indices, body_animation_count] {collect_enabled_clip_indices(_bodyAnimController)};
    auto [move_animation_indices, move_animation_count] {collect_enabled_clip_indices(_moveAnimController)};

    return ModelSpriteBounds {
        .Rect = {left, top, right - left, bottom - top},
        .RequiredFrameSize = required_frame->Size,
        .Pivot = required_frame->Pivot,
        .EnvelopeId =
            {
                .BodyAnimationIndices = body_animation_indices,
                .MoveAnimationIndices = move_animation_indices,
                .CombinedMeshGenerationRevision = _combinedMeshGenerationRevision,
                .BodyAnimationCount = body_animation_count,
                .MoveAnimationCount = move_animation_count,
                .ShadowEnabled = include_shadow,
                .FullFrame = force_full_frame,
            },
    };
}

auto ModelInstance::GetViewRect() const -> irect32
{
    return _viewRect;
}

auto ModelInstance::GetSpeed() const -> float32_t
{
    return _speedAdjustCur * _speedAdjustBase * _speedAdjustLink * _modelMngr->_globalSpeedAdjust;
}

auto ModelInstance::GetMovementSpeed() const -> float32_t
{
    return _speedAdjustBase * _speedAdjustLink * _modelMngr->_globalSpeedAdjust;
}

auto ModelInstance::GetTime() const -> nanotime
{
    return _modelMngr->_gameTime->GetFrameTime();
}

auto ModelInstance::GetPoseJointIndex(ptr<const ModelBone> bone) const -> uint32_t
{
    auto it {_modelInfo->_poseBoneJointIndexes.find(bone)};
    FO_VERIFY_AND_THROW(it != _modelInfo->_poseBoneJointIndexes.end(), "Model bone is absent from the canonical pose", _modelInfo->_fileName, bone->Name);
    return it->second;
}

auto ModelInstance::GetWorldMatrix(uint32_t joint_index) const -> const mat44&
{
    FO_VERIFY_AND_THROW(joint_index < _worldMatrices.size(), "Model pose joint index is outside the instance world-matrix snapshot", _modelInfo->_fileName, joint_index, _worldMatrices.size());
    return _worldMatrices[joint_index];
}

auto ModelInstance::GetProceduralJointRotationAngle(uint32_t joint_index) const noexcept -> optional<float32_t>
{
    if (!_modelInfo->_rotationBone || is_float_equal(_lookDirAngle, _moveDirAngle)) {
        return std::nullopt;
    }
    if (_modelInfo->_bodyRotationJointIndex && joint_index == *_modelInfo->_bodyRotationJointIndex) {
        return (GeometryHelper::GetDirAngleDiffSided(_lookDirAngle + (_isMovingBack ? 180.0f : 0.0f), _moveDirAngle) * -_modelMngr->_settings->Render.CritterBodyTurnFactor) * DEG_TO_RAD_FLOAT;
    }
    if (_modelInfo->_headRotationJointIndex && joint_index == *_modelInfo->_headRotationJointIndex) {
        return (GeometryHelper::GetDirAngleDiffSided(_lookDirAngle + (_isMovingBack ? 180.0f : 0.0f), _moveDirAngle) * -_modelMngr->_settings->Render.CritterHeadTurnFactor) * DEG_TO_RAD_FLOAT;
    }

    return std::nullopt;
}

auto ModelInstance::FillAnimationProceduralRotations(array<ModelAnimationRuntimePose::ProceduralLocalRotation, ModelAnimationRuntimePose::MAX_PROCEDURAL_ROTATIONS>& procedural_rotations) const -> size_t
{
    size_t procedural_rotation_count {0};
    auto append_rotation {[this, &procedural_rotations, &procedural_rotation_count](uint32_t joint_index) {
        auto angle {GetProceduralJointRotationAngle(joint_index)};

        if (!angle) {
            return;
        }

        FO_VERIFY_AND_THROW(procedural_rotation_count < procedural_rotations.size(), "Model pose resolves more procedural body/head joints than the animation runtime supports", _modelInfo->_fileName, procedural_rotation_count + 1, procedural_rotations.size());
        procedural_rotations[procedural_rotation_count] = ModelAnimationRuntimePose::ProceduralLocalRotation {
            .JointIndex = joint_index,
            .Rotation = glm::angleAxis(*angle, vec3 {1.0f, 0.0f, 0.0f}),
        };
        procedural_rotation_count++;
    }};

    if (_modelInfo->_bodyRotationJointIndex) {
        append_rotation(*_modelInfo->_bodyRotationJointIndex);
    }
    if (_modelInfo->_headRotationJointIndex && _modelInfo->_headRotationJointIndex != _modelInfo->_bodyRotationJointIndex) {
        append_rotation(*_modelInfo->_headRotationJointIndex);
    }

    for (const ModelSteerJoint& steer_joint : _modelInfo->_steerJoints) {
        FO_VERIFY_AND_THROW(procedural_rotation_count < procedural_rotations.size(), "Model pose resolves more procedural joints than the animation runtime supports", _modelInfo->_fileName, procedural_rotation_count + 1, procedural_rotations.size());
        procedural_rotations[procedural_rotation_count] = ModelAnimationRuntimePose::ProceduralLocalRotation {
            .JointIndex = steer_joint.JointIndex,
            .Rotation = GetSteerJointRotation(steer_joint),
            .JointSpace = true,
        };
        procedural_rotation_count++;
    }

    return procedural_rotation_count;
}

auto ModelInstance::GetSteerJointRotation(const ModelSteerJoint& steer_joint) const noexcept -> quaternion
{
    float32_t angle {std::clamp(_steerAngle, -steer_joint.MaxAngle, steer_joint.MaxAngle)};
    return glm::angleAxis(angle * DEG_TO_RAD_FLOAT, steer_joint.Axis);
}

void ModelInstance::UpdateSteering(timespan elapsed)
{
    if (_modelInfo->_steerJoints.empty() || elapsed <= timespan::zero) {
        return;
    }

    // The heading still to turn stands for the wheel angle: a sharp corner of the path saturates every steer joint
    float32_t turn {GeometryHelper::GetDirAngleDiffSided(_moveDirAngle, _targetMoveDirAngle)};
    bool attack {std::abs(turn) > std::abs(_steerAngle) || turn * _steerAngle < 0.0f};
    float32_t time_constant {attack ? STEER_ATTACK_TIME : STEER_RELEASE_TIME};
    float32_t blend {1.0f - std::exp(-elapsed.to_sec<float32_t>() / time_constant)};

    _steerAngle += (turn - _steerAngle) * blend;
}

void ModelInstance::ApplyMountIk()
{
    FO_VERIFY_AND_THROW(_parent, "Mounted model has no seat owner", _modelInfo->_fileName);
    nptr<const ModelSeatInfo> seat {_parent->_modelInfo->FindSeat(_mountSeat)};
    FO_VERIFY_AND_THROW(seat, "Mounted model seat is no longer declared by its owner", _modelInfo->_fileName, _mountSeat, _parent->_modelInfo->_fileName);

    // A limb the rider does not declare stays where its own animation puts it
    for (const ModelSeatIkTarget& target : seat->IkTargets) {
        nptr<const ModelIkChainInfo> chain {_modelInfo->FindIkChain(target.ChainName)};

        if (!chain) {
            continue;
        }

        vec3 target_pos {_parent->GetWorldMatrix(target.TargetJoint)[3]};
        (void)_animationRuntimePose->SolveTwoBoneIk({.StartJoint = chain->StartJoint, .MidJoint = chain->MidJoint, .EndJoint = chain->EndJoint}, target_pos);
    }
}

auto ModelInstance::GetMountedBoundsTransform(ptr<const ModelInstance> mounted, const optional<mat44>& root_inverse) const -> mat44
{
    // Before its first pose a mounted model stands where the seat stood in this model's latest pose
    if (root_inverse && mounted->_worldPoseReady) {
        return *root_inverse * mounted->_parentMatrix;
    }
    if (root_inverse && _worldPoseReady) {
        return *root_inverse * GetWorldMatrix(mounted->_parentJointIndex) * mounted->_matScale;
    }

    return mounted->_matScale;
}

auto ModelInstance::MountModel(hstring model_name, hstring seat_bone) -> ptr<ModelInstance>
{
    FO_TRACE_ZONE(Model);

    nptr<const ModelSeatInfo> seat {_modelInfo->FindSeat(seat_bone)};

    if (!seat) {
        throw GenericException("Model does not declare the requested seat", _modelInfo->_fileName, seat_bone);
    }

    auto model {_modelMngr->CreateModel(model_name)};

    if (!model) {
        throw GenericException("Mounted model was not found", model_name);
    }

    ptr<ModelInstance> mounted {model.get()};
    mounted->_parent = this;
    mounted->_parentJointIndex = seat->SeatJoint;
    mounted->_mounted = true;
    mounted->_mountSeat = seat_bone;
    mounted->_childChecker = true;
    _children.emplace_back(model.take_not_null());

    ptr<ModelInstance> root {GetRoot()};
    root->GenerateCombinedMeshes();
    root->_frameLayoutDirty = true;
    root->RequestRedraw();

    return mounted;
}

void ModelInstance::UnmountModel(ptr<ModelInstance> mounted)
{
    FO_TRACE_ZONE(Model);

    auto it {std::ranges::find_if(_children, [mounted](const unique_ptr<ModelInstance>& child) { return child.as_ptr() == mounted; })};
    FO_VERIFY_AND_THROW(it != _children.end() && mounted->_mounted, "Model is not mounted on this model", _modelInfo->_fileName, mounted->_modelInfo->_fileName);

    InvalidateCombinedMeshes();
    std::erase_if(_modelParticles, [mounted](const ModelParticleSystem& particle) { return particle.Owner == mounted; });
    _children.erase(it);

    ptr<ModelInstance> root {GetRoot()};
    root->GenerateCombinedMeshes();
    root->_frameLayoutDirty = true;
    root->RequestRedraw();
}

auto ModelInstance::SetPreviewRider(hstring model_name, hstring seat_bone) -> nptr<ModelInstance>
{
    FO_TRACE_ZONE(Model);

    _fitPreviewRider = static_cast<bool>(model_name);
    auto it {std::ranges::find_if(_children, [](const unique_ptr<ModelInstance>& child) { return child->_mounted; })};

    if (it != _children.end()) {
        auto rider {it->as_ptr()};

        if (rider->_mountSeat == seat_bone && rider->_modelInfo->_fileName == model_name.as_str()) {
            return rider;
        }

        UnmountModel(rider);
    }

    if (!model_name) {
        return nullptr;
    }

    return MountModel(model_name, seat_bone);
}

void ModelInstance::FillAnimationTrackInputs(nptr<const ModelAnimationController> controller, bool active, array<vector<uint8_t>, 2>& joint_masks, array<ModelAnimationRuntimePose::TrackInput, 2>& track_inputs) const
{
    if (!controller) {
        return;
    }

    for (size_t track_index {0}; track_index < track_inputs.size(); track_index++) {
        int32_t track {numeric_cast<int32_t>(track_index)};
        ModelAnimationController::TrackState state {controller->GetTrackState(track)};
        ModelAnimationRuntimePose::TrackInput& input {track_inputs[track_index]};
        input.ClipIndex = state.ClipIndex;
        input.Enabled = active && state.Enabled;
        input.Reversed = state.Reversed;
        input.Position = state.Position.to_sec<float64_t>();
        input.Weight = state.Weight;
        input.Looping = state.Looping;

        if (!input.Enabled || input.ClipIndex < 0 || input.Weight <= 0.0f) {
            continue;
        }

        // Only a new track binding or fast-transition suppression changes membership. Use runtime names
        // because the model root can differ from its authored source name
        vector<uint8_t>& joint_mask {joint_masks[track_index]};

        if (joint_mask.size() != _modelInfo->_poseJointRuntimeNames.size()) {
            joint_mask.clear();
            joint_mask.reserve(_modelInfo->_poseJointRuntimeNames.size());

            for (hstring name : _modelInfo->_poseJointRuntimeNames) {
                joint_mask.emplace_back(controller->IsTrackBoneEnabled(track, name) ? uint8_t {1} : uint8_t {});
            }
        }

        input.JointMask = joint_mask;
    }
}

void ModelInstance::PrepareAnimationPose(timespan elapsed, ipos32 pos)
{
    FO_TRACE_ZONE(Model);

    // Update world matrix, only for root
    if (!_parent) {
        _parentMatrix = MakeRootTransformation(pos, const_numeric_cast<float32_t>(FRAME_SCALE));
        _groundPos = vec3 {_parentMatrix[3][0], _parentMatrix[3][1], _parentMatrix[3][2]};
    }

    UpdateSteering(elapsed);

    // Rotate body
    if (!is_float_equal(_moveDirAngle, _targetMoveDirAngle)) {
        float32_t diff {GeometryHelper::GetDirAngleDiffSided(_moveDirAngle, _targetMoveDirAngle)};
        float32_t turn {std::clamp(diff * elapsed.to_sec<float32_t>() * 10.0f, -std::abs(diff), std::abs(diff))};

        // A turn that completes lands on the target itself, so laps in one direction never grow the angle
        _moveDirAngle = std::abs(turn) >= std::abs(diff) ? _targetMoveDirAngle : _moveDirAngle + turn;
    }

    // Advance animation time. The track positions and clips the events compare are kept on the instance, because the
    // events themselves fire in the finalize phase, back on the owner
    _poseElapsed = elapsed;
    _posePrevTrackPos = {};
    _poseBodyEventTrack = -1;
    _poseBodyEventAnim = -1;
    _poseMoveEventTrack = -1;
    _poseMoveEventAnim = -1;
    _posePrevMoveTrackPos = {};
    timespan new_track_pos {};
    bool looping {true};

    if (_bodyAnimController && elapsed >= timespan::zero) {
        _posePrevTrackPos = _bodyAnimController->GetTrackPosition(_curTrack);
        _poseBodyEventTrack = _curTrack;
        _poseBodyEventAnim = _bodyAnimController->GetTrackAnimation(_curTrack);

        _bodyAnimController->AdvanceTimeline(ScaleModelAnimationTime(elapsed, GetSpeed()));

        if ((_isMoving || _turnAnimPlaying) && _moveAnimController) {
            if (_moveAnimController->GetTrackEnable(_curMoveTrack)) {
                _poseMoveEventTrack = _curMoveTrack;
                _poseMoveEventAnim = _moveAnimController->GetTrackAnimation(_curMoveTrack);
                _posePrevMoveTrackPos = _moveAnimController->GetTrackPosition(_curMoveTrack);
            }

            _moveAnimController->AdvanceTimeline(ScaleModelAnimationTime(elapsed, GetMovementSpeed()));

            if (_turnAnimPlaying && !_moveAnimController->GetTrackEnable(_curMoveTrack)) {
                _turnAnimPlaying = false;
                RefreshMoveAnimation();
            }
        }

        ModelAnimationController::TrackState body_track {_bodyAnimController->GetTrackState(_curTrack)};
        new_track_pos = body_track.Position;
        looping = body_track.Looping;

        if (_animDuration > timespan::zero) {
            _animPosTime = new_track_pos;

            if (looping && _animPosTime >= _animDuration) {
                _animPosTime = timespan {_animPosTime.nanoseconds() % _animDuration.nanoseconds()};
            }
            else if (!looping) {
                _animPosTime = std::min(_animPosTime, _animDuration);
            }

            _animPosProc = _animPosTime.div<float32_t>(_animDuration);
        }
    }

    // Everything the evaluation reads is settled here, while the controllers, the animation resolver callbacks and
    // the shared model information are still the owner own; the evaluation then touches only this pose buffers
    if (_animationRuntimePose) {
        _poseBodyTracks = {};
        _poseMovementTracks = {};

        if (_bodyAnimController) {
            FillAnimationTrackInputs(&*_bodyAnimController, true, _animationBodyJointMasks, _poseBodyTracks);
            FillAnimationTrackInputs(_moveAnimController ? make_nptr(&*_moveAnimController) : nullptr, _isMoving || _turnAnimPlaying, _animationMovementJointMasks, _poseMovementTracks);
        }

        _poseProceduralRotations = {};
        _poseProceduralRotationCount = FillAnimationProceduralRotations(_poseProceduralRotations);
    }

    // The ground position travels down before the evaluation, because it comes from the root transformation and not
    // from any posed joint
    for (size_t i = 0; i != _children.size(); ++i) {
        auto child = _children[i].as_ptr();

        child->_groundPos = _groundPos;
        child->PrepareAnimationPose(elapsed, pos);
    }
}

void ModelInstance::EvaluateAnimationPose()
{
    FO_TRACE_ZONE(Model);

    // Pure CPU work over this hierarchy own buffers and the immutable rig behind them: no controller, no callback,
    // no particle, no manager and no GPU object is reached from here, which is what lets a worker run it
    bool apply_links {_parent && !_linkJoints.empty()};

    if (_animationRuntimePose) {
        _animationRuntimePose->Evaluate(_poseBodyTracks, _poseMovementTracks, _parentMatrix, const_span<ModelAnimationRuntimePose::ProceduralLocalRotation> {_poseProceduralRotations.data(), _poseProceduralRotationCount});

        // The seat joints the limbs reach for belong to the parent, which this same evaluation has already posed
        if (_mounted) {
            ApplyMountIk();
        }

        if (!apply_links) {
            SnapshotAnimationWorldMatrices();
        }
    }
    else if (apply_links && !_modelInfo->_rotationBone && _modelInfo->_steerJoints.empty()) {
        BuildModelRestWorldMatrices(_modelInfo->_restPoseJoints, _parentMatrix, _worldMatrices, _linkJoints, _parent->_worldMatrices);
        apply_links = false;
    }
    else {
        BuildRestWorldMatrices();
    }

    // Update linked matrices
    if (apply_links) {
        size_t link_index {0};

        for (size_t joint_index {0}; joint_index < _worldMatrices.size(); joint_index++) {
            mat44 world_matrix;

            if (link_index < _linkJoints.size() && _linkJoints[link_index].ChildJointIndex == joint_index) {
                world_matrix = _parent->GetWorldMatrix(_linkJoints[link_index].ParentJointIndex);
                link_index++;
            }
            else {
                int32_t parent_index {_animationRuntimePose ? _modelInfo->_animationRuntimeRig->GetJointParentIndex(joint_index) : _modelInfo->_restPoseJoints[joint_index].ParentIndex};
                const mat44& parent_matrix {parent_index >= 0 ? _worldMatrices[numeric_cast<size_t>(parent_index)] : _parentMatrix};
                mat44 local_matrix;

                if (_animationRuntimePose) {
                    ModelAnimationRuntimeTransform local {_animationRuntimePose->GetFinalLocalTransform(joint_index)};
                    local_matrix = glm::translate(mat44 {1.0f}, local.Translation) * glm::mat4_cast(local.Rotation) * glm::scale(mat44 {1.0f}, local.Scale);
                }
                else {
                    local_matrix = _modelInfo->_restPoseJoints[joint_index].RestLocalTransform;

                    if (auto angle {GetProceduralJointRotationAngle(numeric_cast<uint32_t>(joint_index))}; angle) {
                        local_matrix = glm::rotate(mat44 {1.0f}, *angle, vec3 {1.0f, 0.0f, 0.0f}) * local_matrix;
                    }
                }

                world_matrix = parent_matrix * local_matrix;
            }

            if (_animationRuntimePose) {
                _animationRuntimePose->OverrideWorldMatrix(joint_index, world_matrix);
            }

            _worldMatrices[joint_index] = world_matrix;
        }

        FO_STRONG_ASSERT(link_index == _linkJoints.size(), "Linked model child joint index is outside its world-matrix snapshot", _modelInfo->_fileName, link_index, _linkJoints.size());
    }

    _worldPoseReady = true;

    // Update world matrices for children
    for (size_t i {0}; i != _children.size(); ++i) {
        auto child {_children[i].as_ptr()};

        child->_parentMatrix = GetWorldMatrix(child->_parentJointIndex) * child->_matTransBase * child->_matRotBase * child->_matScaleBase;

        // A mounted model keeps the scale its own critter gives it
        if (child->_mounted) {
            child->_parentMatrix = child->_parentMatrix * child->_matScale;
        }
    }

    // A child reads the joint its parent has just posed, so one evaluation owns the whole hierarchy instead of one
    // job per node
    for (size_t i = 0; i != _children.size(); ++i) {
        _children[i]->EvaluateAnimationPose();
    }
}

auto ModelInstance::SetupParticle(ModelParticleSystem& model_particle) -> bool
{
    FO_VERIFY_AND_THROW(model_particle.Owner, "Model particle has no pose owner", model_particle.Id);

    // A callback can replace a child or the atlas layout; its next pose supplies the new attachment transform
    if (!_worldPoseReady || !model_particle.Owner->_worldPoseReady) {
        RequestRedraw();
        return false;
    }

    ptr<ModelInstance> root {GetRoot()};
    const mat44& bone_world_matrix {model_particle.Owner->GetWorldMatrix(model_particle.JointIndex)};
    float32_t rotation {model_particle.Id == 0 ? model_particle.Rot : model_particle.Rot + _lookDirAngle};

    // Particles drift in the root's posed space, which carries the camera tilt and the atlas supersample
    float32_t frame_scale {const_numeric_cast<float32_t>(FRAME_SCALE)};
    mat44 wind_scale {glm::scale(mat44 {1.0f}, vec3 {frame_scale, frame_scale, frame_scale})};
    model_particle.Particle->SetWindTransform(root->_matRot * wind_scale);

    // The bone transform already includes camera tilt; applying it again makes frame sizing chase a growing box
    model_particle.Particle->Setup(root->_frameProj, bone_world_matrix, model_particle.Move, rotation, root->_moveOffset, true);
    return true;
}

auto ModelInstance::TryUpdateParticleCpuSpan(size_t begin, timespan elapsed) -> size_t
{
    size_t end {begin};

    while (end < _modelParticles.size() && _modelParticles[end].Particle->CanUpdateCpu()) {
        end++;
    }

    size_t count {end - begin};

    if (!_modelMngr->_workScheduler->ShouldRunParallel(count, 2)) {
        return 0;
    }

    struct ParticleUpdateJob
    {
        ptr<ModelParticleSystem> Attachment;
        timespan Elapsed {};
        CpuUpdateDiagnostics Result {};
    };

    vector<ParticleUpdateJob> jobs {};
    jobs.reserve(count);
    size_t particle_count {};
    auto retire_on_failure {scope_fail([this, begin, end]() noexcept {
        for (size_t index = begin; index < end; index++) {
            _modelParticles[index].Particle->GetRuntimeSystem()->RetireCpuUpdate();
        }
    })};

    for (size_t index = begin; index < end; index++) {
        auto& attachment {_modelParticles[index]};

        if (!SetupParticle(attachment)) {
            continue;
        }

        // A newborn emits without inheriting time before its request; later atlas re-poses also keep a zero delta
        timespan particle_elapsed {attachment.Initialized ? elapsed : timespan::zero};
        (void)attachment.Particle->PrepareCpuUpdate(particle_elapsed);
        jobs.emplace_back(ParticleUpdateJob {&attachment, particle_elapsed, {}});
        particle_count += attachment.Particle->GetRuntimeSystem()->EstimateCpuUpdateParticles();
    }

    if (jobs.empty()) {
        return count;
    }

    std::thread::id owner_thread {std::this_thread::get_id()};
    _modelMngr->_workScheduler->RunBatch("ModelParticleCpuUpdate", jobs.size(), ChooseParticleChunkSize(jobs.size(), particle_count), [&jobs, owner_thread](size_t index) {
        auto& job {jobs[index]};
        job.Attachment->Particle->GetRuntimeSystem()->UpdateCpu(job.Elapsed.to_sec<float32_t>(), std::this_thread::get_id() != owner_thread, job.Result);
    });

    for (auto& job : jobs) {
        job.Attachment->Particle->CommitCpuUpdate(job.Elapsed, job.Result);
        job.Attachment->Initialized = true;
    }

    return count;
}

void ModelInstance::FinalizeAnimationPose()
{
    FO_TRACE_ZONE(Model);

    // Children finalize first, exactly where the recursive traversal used to leave them
    for (size_t i = 0; i != _children.size(); ++i) {
        _children[i]->FinalizeAnimationPose();
    }

    // Placed only after the whole hierarchy is posed: a child-joint effect left one pose behind is a harmless lag
    // while drawing, but makes the frame-sizing loop chase a stale box and never converge
    for (size_t index = 0; index < _modelParticles.size();) {
        timespan elapsed {std::max(_poseElapsed, timespan::zero)};

        if (elapsed > timespan::zero && _modelMngr->_workScheduler && _modelMngr->_workScheduler->IsParallel()) {
            if (size_t count {TryUpdateParticleCpuSpan(index, elapsed)}; count != 0) {
                index += count;
                continue;
            }
        }

        UpdateModelParticle(_modelParticles[index], elapsed);
        index++;
    }

    for (auto it {_modelParticles.begin()}; it != _modelParticles.end();) {
        if (!it->Particle->IsActive()) {
            it = _modelParticles.erase(it);
        }
        else {
            ++it;
        }
    }

    // Authored clip events. While the movement layer plays, a leg event comes from it, as the legs follow its pose
    if (_animEventCallback) {
        bool movement_layer {_poseMoveEventAnim != -1};

        if (_poseBodyEventAnim != -1) {
            EmitAnimationEvents(*_bodyAnimController, _poseBodyEventTrack, _poseBodyEventAnim, _posePrevTrackPos, false, movement_layer);
        }
        if (movement_layer) {
            EmitAnimationEvents(*_moveAnimController, _poseMoveEventTrack, _poseMoveEventAnim, _posePrevMoveTrackPos, true, true);
        }
    }

    // A callback may add particles anywhere in the posed hierarchy, after its ordinary update has finished
    if (!_parent) {
        InitializePendingParticles();
    }
}

void ModelInstance::EmitAnimationEvents(const ModelAnimationController& controller, int32_t track, int32_t anim_index, timespan previous, bool movement_track, bool movement_layer)
{
    // A restarted or replaced track has no continuous window from the previous update
    if (controller.GetTrackAnimation(track) != anim_index) {
        return;
    }

    ModelAnimationController::TrackState state {controller.GetTrackState(track)};
    timespan duration {controller.GetAnimDuration(anim_index)};
    const_span<ModelAnimationPlaybackEvent> events {controller.GetAnimEvents(anim_index)};

    // Callbacks run scripts that may replay this model, so the reached events are chosen before the first one fires
    vector<ModelAnimationPlaybackEvent> reached {};

    for (const ModelAnimationPlaybackEvent& event : events) {
        bool leg_event {event.Bone && _modelMngr->_legBones.count(event.Bone) != 0};

        if (movement_layer && leg_event != movement_track) {
            continue;
        }

        if (IsModelAnimationTimeReached(previous, state.Position, duration, event.Time, state.Looping)) {
            reached.emplace_back(event);
        }
    }

    for (const ModelAnimationPlaybackEvent& event : reached) {
        if (_animEventCallback) {
            _animEventCallback(event.Name, event.Bone);
        }
    }
}

auto ModelInstance::IsSpriteShadowEnabled() const noexcept -> bool
{
    return !_shadowDisabled && !_modelInfo->_shadowDisabled && !_modelMngr->_settings->Render.ModelDisableShadows;
}

auto ModelInstance::HasParticlesInTree() const noexcept -> bool
{
    return !_modelParticles.empty() || std::ranges::any_of(_children, [](const auto& child) noexcept { return child->HasParticlesInTree(); });
}

void ModelInstance::InitializePendingParticles()
{
    for (auto& model_particle : _modelParticles) {
        if (!model_particle.Initialized) {
            UpdateModelParticle(model_particle, timespan::zero);
        }
    }

    for (auto& child : _children) {
        child->InitializePendingParticles();
    }
}

void ModelInstance::UpdateModelParticle(ModelParticleSystem& model_particle, timespan elapsed)
{
    if (!SetupParticle(model_particle)) {
        return;
    }

    // A newborn emits without inheriting time before its request; later atlas re-poses also keep a zero delta
    timespan particle_elapsed {model_particle.Initialized ? std::max(elapsed, timespan::zero) : timespan::zero};
    model_particle.Particle->Update(particle_elapsed);
    model_particle.Initialized = true;
}

void ModelInstance::SnapshotAnimationWorldMatrices()
{
    FO_VERIFY_AND_THROW(_animationRuntimePose, "Model instance has no animation runtime pose to snapshot", _modelInfo->_fileName);
    const_span<mat44> animation_world_matrices {_animationRuntimePose->GetWorldMatrices()};
    FO_STRONG_ASSERT(animation_world_matrices.size() == _worldMatrices.size(), "Animation world-matrix count does not match the model instance snapshot", _modelInfo->_fileName, animation_world_matrices.size(), _worldMatrices.size());
    std::ranges::copy(animation_world_matrices, _worldMatrices.begin());
}

void ModelInstance::BuildRestWorldMatrices()
{
    FO_TRACE_ZONE(Model);

    FO_STRONG_ASSERT(!_animationRuntimePose, "Runtime-animated model entered the direct-model rest-pose path", _modelInfo->_fileName);
    BuildModelRestWorldMatrices(const_span<ModelPoseJoint> {_modelInfo->_restPoseJoints}, _parentMatrix, span<mat44> {_worldMatrices});

    bool body_rotation {_modelInfo->_rotationBone && !is_float_equal(_lookDirAngle, _moveDirAngle)};
    bool steering {!_modelInfo->_steerJoints.empty() && !is_float_equal(_steerAngle, 0.0f)};

    if (!body_rotation && !steering) {
        return;
    }

    // The validated helper establishes the base rest pose, and this parent-ordered pass adapts the optional
    // procedural joints that static models still rotate
    for (size_t joint_index {0}; joint_index < _worldMatrices.size(); joint_index++) {
        const ModelPoseJoint& joint {_modelInfo->_restPoseJoints[joint_index]};
        const mat44& parent_matrix {joint.ParentIndex >= 0 ? _worldMatrices[numeric_cast<size_t>(joint.ParentIndex)] : _parentMatrix};
        mat44 local_matrix {joint.RestLocalTransform};

        if (auto procedural_rotation_angle {GetProceduralJointRotationAngle(numeric_cast<uint32_t>(joint_index))}; procedural_rotation_angle) {
            local_matrix = glm::rotate(mat44 {1.0f}, *procedural_rotation_angle, vec3 {1.0f, 0.0f, 0.0f}) * local_matrix;
        }

        for (const ModelSteerJoint& steer_joint : _modelInfo->_steerJoints) {
            if (steer_joint.JointIndex == joint_index) {
                local_matrix = local_matrix * glm::mat4_cast(GetSteerJointRotation(steer_joint));
            }
        }

        _worldMatrices[joint_index] = parent_matrix * local_matrix;
    }
}

auto ModelInstance::GetAnimDuration() const -> timespan
{
    return _animDuration;
}

auto ModelInstance::GetAnimDuration(CritterStateAnim state_anim, CritterActionAnim action_anim) -> timespan
{
    if (!_bodyAnimController) {
        return {};
    }

    float32_t speed {1.0f};
    int32_t anim_index {_modelInfo->GetAnimationIndex(state_anim, action_anim, &speed)};

    if (anim_index < 0) {
        return {};
    }

    timespan duration {_bodyAnimController->GetAnimDuration(anim_index)};

    if (speed > 0.0f) {
        duration = ScaleModelAnimationTime(duration, 1.0 / speed);
    }

    return duration;
}

void ModelInstance::GenerateCombinedMeshes()
{
    FO_TRACE_ZONE(Model);

    _spriteBoundsPoseReady = false;

    // Generation disabled
    if (!_allowMeshGeneration) {
        return;
    }

    auto discard_failed_generation {scope_fail([this]() noexcept {
        _allowMeshGeneration = false;
        InvalidateCombinedMeshes();
    })};

    // Clean up buffers
    for (size_t i {0}; i != _combinedMeshes.size(); ++i) {
        auto combined_mesh {_combinedMeshes[i].as_ptr()};

        combined_mesh->EncapsulatedMeshCount = 0;
        combined_mesh->CurBoneMatrix = 0;
        combined_mesh->TwoSided = false;
        combined_mesh->MeshBuf->Vertices3D.clear();
        combined_mesh->MeshBuf->VertCount = 0;
        combined_mesh->MeshBuf->Indices.clear();
        combined_mesh->MeshBuf->IndCount = 0;
        std::ranges::fill(combined_mesh->SkinBindings, SkinBinding {});
    }

    _actualCombinedMeshesCount = 0;

    // Combine meshes recursively; cuts declared anywhere in the tree open every mesh of their layers
    ActiveCuts cuts {};
    CollectActiveCuts(this, cuts);
    _clipBelowGround = !cuts.Volumes.empty() || !cuts.Severs.empty();
    FillCombinedMeshes(this, cuts, 0, mat44 {1.0f});

    // Finalize meshes
    for (size_t i {0}; i < _actualCombinedMeshesCount; i++) {
        auto combined_mesh {_combinedMeshes[i].as_ptr()};
        combined_mesh->MeshBuf->StaticDataChanged = true;
    }

    _combinedMeshGenerationRevision++;
}

void ModelInstance::InvalidateCombinedMeshes() noexcept
{
    ModelInstance* root {this};

    while (root->_parent) {
        root = root->_parent.get();
    }

    root->_actualCombinedMeshesCount = 0;

    for (auto& combined_mesh : root->_combinedMeshes) {
        combined_mesh->CurBoneMatrix = 0;
        std::ranges::fill(combined_mesh->SkinBindings, SkinBinding {});
    }
}

void ModelInstance::ResolveDefaultTexture(ptr<MeshInstance> mesh, size_t slot)
{
    if (slot != 0 || mesh->CurTexures[0] || mesh->Mesh->DiffuseTexture.empty()) {
        return;
    }

    if (!mesh->DefaultTexures[0]) {
        mesh->DefaultTexures[0] = _modelInfo->_hierarchy->GetTexture(mesh->Mesh->DiffuseTexture);
    }

    mesh->CurTexures[0] = mesh->DefaultTexures[0];
}

void ModelInstance::CollectActiveCuts(ptr<const ModelInstance> cur, ActiveCuts& cuts) const
{
    cuts.Volumes.insert(cuts.Volumes.end(), cur->_allCutVolumes.begin(), cur->_allCutVolumes.end());
    cuts.Severs.insert(cuts.Severs.end(), cur->_allSevers.begin(), cur->_allSevers.end());

    for (size_t i {0}; i < cur->_children.size(); i++) {
        CollectActiveCuts(cur->_children[i], cuts);
    }
}

// The layer of a mesh is the root-level link that brought it in, and cut volumes are placed in the root bind space
void ModelInstance::FillCombinedMeshes(ptr<ModelInstance> cur, const ActiveCuts& cuts, int32_t anim_layer, const mat44& bind_to_model)
{
    // Combine meshes
    for (size_t i {0}; i < cur->_allMeshes.size(); i++) {
        if (!cur->_allMeshes[i]->Disabled) {
            cur->ResolveDefaultTexture(cur->_allMeshes[i], 0);
        }

        CombineMesh(cur, cur->_allMeshes[i], cuts, anim_layer, bind_to_model);
    }

    // Fill child
    for (size_t i {0}; i < cur->_children.size(); i++) {
        auto child {cur->_children[i].as_ptr()};
        int32_t child_layer {cur == this ? child->_animLink.Layer : anim_layer};
        mat44 child_bind_to_model {bind_to_model};

        // A shared-skeleton child is authored in its parent's bind space; a bone-linked one sits on that bone
        if (child->_linkJoints.empty()) {
            nptr<const ModelBone> parent_bone {cur->_modelInfo->_poseBones[numeric_cast<size_t>(child->_parentJointIndex)]};
            FO_VERIFY_AND_THROW(parent_bone, "Bone-linked model attachment has no physical parent bone", child->_modelInfo->_fileName, cur->_modelInfo->_fileName);
            child_bind_to_model = bind_to_model * parent_bone->GlobalTransformationMatrix * child->_matTransBase * child->_matRotBase * child->_matScaleBase;
        }

        FillCombinedMeshes(child, cuts, child_layer, child_bind_to_model);
    }
}

auto ModelInstance::CreateCombinedMesh() -> unique_ptr<CombinedMesh>
{
    return safe_alloc::make_unique<CombinedMesh>(CombinedMesh {
        .MeshBuf = _modelMngr->_render->CreateDrawBuffer(true),
        .SkinBindings = vector<SkinBinding>(MODEL_MAX_BONES),
    });
}

static constexpr size_t MAX_MODEL_VERTEX_INDEX {numeric_cast<size_t>(std::numeric_limits<vindex_t>::max())};

// Both the base offset and the last rebased index must fit the draw buffer's index type
static constexpr auto FitsCombinedMeshIndices(size_t base, size_t count) -> bool
{
    return base <= MAX_MODEL_VERTEX_INDEX && (count == 0 || count - 1 <= MAX_MODEL_VERTEX_INDEX - base);
}

static_assert(FitsCombinedMeshIndices(MAX_MODEL_VERTEX_INDEX, 1));
static_assert(!FitsCombinedMeshIndices(MAX_MODEL_VERTEX_INDEX, 2));
static_assert(!FitsCombinedMeshIndices(2, MAX_MODEL_VERTEX_INDEX));

void ModelInstance::CombineMesh(ptr<const ModelInstance> owner, ptr<const MeshInstance> mesh_instance, const ActiveCuts& cuts, int32_t anim_layer, const mat44& bind_to_model)
{
    // Skip disabled meshes
    if (mesh_instance->Disabled) {
        return;
    }

    // Open the mesh with the cuts of its layer; the result is shared by every instance of the same composition
    ptr<const MeshData> mesh_data {mesh_instance->Mesh};
    ptr<const vector<Vertex3D>> source_vertices {&mesh_data->Vertices};
    ptr<const vector<vindex_t>> source_indices {&mesh_data->Indices};
    bool two_sided {false};
    vector<ptr<const ModelCutVolumeData>> mesh_volumes {};
    vector<ptr<const ModelSeverData>> mesh_severs {};

    for (ptr<const ModelCutVolumeData> volume : cuts.Volumes) {
        if (std::ranges::find(volume->Layers, anim_layer) != volume->Layers.end()) {
            mesh_volumes.emplace_back(volume);
        }
    }
    for (ptr<const ModelSeverData> sever : cuts.Severs) {
        if (std::ranges::find(sever->Layers, anim_layer) != sever->Layers.end()) {
            mesh_severs.emplace_back(sever);
        }
    }

    if (!mesh_volumes.empty() || !mesh_severs.empty()) {
        mat44 mesh_to_model {bind_to_model * mesh_data->Owner->GlobalTransformationMatrix};
        ptr<const ModelCutCacheEntry> entry {_modelMngr->GetCutGeometry(mesh_data, std::move(mesh_volumes), std::move(mesh_severs), mesh_to_model)};

        if (entry->Changed) {
            source_vertices = &entry->Geometry.Vertices;
            source_indices = &entry->Geometry.Indices;
            two_sided = true;
        }
    }

    // A cut has its own topology. Otherwise each level reuses the original material and binding palette
    if (!two_sided && _spriteQuality == MODEL_SPRITE_LEVEL_DETAIL && !mesh_data->DetailIndices.empty()) {
        source_vertices = &mesh_data->DetailVertices;
        source_indices = &mesh_data->DetailIndices;
    }
    else if (!two_sided && _spriteQuality >= MODEL_SPRITE_LEVEL_MEDIUM) {
        for (int32_t level {_spriteQuality}; level >= MODEL_SPRITE_LEVEL_MEDIUM; level--) {
            const auto& indices {mesh_data->ReducedIndices[numeric_cast<size_t>(level - MODEL_SPRITE_LEVEL_MEDIUM)]};

            if (!indices.empty()) {
                source_indices = &indices;
                break;
            }
        }
    }

    // A cut may have removed all triangles or changed the number of addressable vertices
    if (source_indices->empty()) {
        return;
    }

    auto resolved {ResolveSkinBindings(owner, mesh_instance)};
    const_span<SkinBinding> bindings {resolved.data(), resolved.size()};

    for (size_t i {0}; i < _actualCombinedMeshesCount; i++) {
        if (_combinedMeshes[i]->TwoSided != two_sided || !CanBatchCombinedMesh(_combinedMeshes[i], mesh_instance)) {
            continue;
        }

        if (TryBatchCombinedMesh(_combinedMeshes[i], mesh_instance, bindings, *source_vertices, *source_indices, two_sided)) {
            return;
        }
    }

    // Create new combined mesh
    if (_actualCombinedMeshesCount >= _combinedMeshes.size()) {
        _combinedMeshes.emplace_back(CreateCombinedMesh());
    }

    bool batched {TryBatchCombinedMesh(_combinedMeshes[_actualCombinedMeshesCount], mesh_instance, bindings, *source_vertices, *source_indices, two_sided)};
    FO_VERIFY_AND_THROW(batched, "Mesh exceeds an empty draw batch", owner->_modelInfo->_fileName, mesh_data->Owner->Name);
    _actualCombinedMeshesCount++;
}

auto ModelInstance::CanBatchCombinedMesh(ptr<const CombinedMesh> combined_mesh, ptr<const MeshInstance> mesh_instance) const -> bool
{
    if (combined_mesh->DrawEffect != mesh_instance->CurEffect) {
        return false;
    }

    for (size_t i {0}; i < MODEL_MAX_TEXTURES; i++) {
        auto current {combined_mesh->Textures[i]};
        auto incoming {mesh_instance->CurTexures[i]};

        if (!current && !incoming) {
            continue;
        }

        if (!current || !incoming || current->MainTex != incoming->MainTex) {
            return false;
        }

        // Diffuse UVs are baked per vertex; auxiliary slots use one atlas rectangle per batch
        if (i != 0 && current->AtlasOffsetData != incoming->AtlasOffsetData) {
            return false;
        }
    }

    return true;
}

auto ModelInstance::ResolveSkinBindings(ptr<const ModelInstance> owner, ptr<const MeshInstance> mesh_instance) const -> small_vector<SkinBinding, MODEL_MAX_BONES>
{
    FO_TRACE_ZONE(Model);

    ptr<const MeshData> mesh_data {mesh_instance->Mesh};
    FO_VERIFY_AND_THROW(mesh_data->SkinBones.size() == mesh_data->SkinBoneOffsets.size(), "Mesh skin bones and offsets count mismatch", owner->_modelInfo->_fileName, mesh_data->Owner->Name, mesh_data->SkinBones.size(), mesh_data->SkinBoneOffsets.size());
    FO_VERIFY_AND_THROW(mesh_data->SkinBones.size() <= MODEL_MAX_BONES, "Mesh skin bindings exceed capacity", owner->_modelInfo->_fileName, mesh_data->Owner->Name, mesh_data->SkinBones.size());

    small_vector<SkinBinding, MODEL_MAX_BONES> skin_bindings {};

    for (size_t i {0}; i < mesh_data->SkinBones.size(); i++) {
        auto source_bone {mesh_data->SkinBones[i]};
        FO_VERIFY_AND_THROW(source_bone, "Mesh skin binding has no source bone", owner->_modelInfo->_fileName, mesh_data->Owner->Name, i);

        SkinBinding binding {owner, owner->GetPoseJointIndex(source_bone), mesh_data->SkinBoneOffsets[i]};

        // Only a linked joint copies its parent's world matrix verbatim. Independent poses can share bone names
        while (!mesh_instance->CurEffect && binding.Owner->_parent) {
            const auto& links {binding.Owner->_linkJoints};
            auto link {std::ranges::lower_bound(links, binding.JointIndex, {}, &ModelPoseJointLink::ChildJointIndex)};

            if (link == links.end() || link->ChildJointIndex != binding.JointIndex) {
                break;
            }

            binding.JointIndex = link->ParentJointIndex;
            binding.Owner = binding.Owner->_parent;
        }

        skin_bindings.emplace_back(binding);
    }

    return skin_bindings;
}

auto ModelInstance::TryBatchCombinedMesh(ptr<CombinedMesh> combined_mesh, ptr<const MeshInstance> mesh_instance, const_span<SkinBinding> bindings, const vector<Vertex3D>& source_vertices, const vector<vindex_t>& source_indices, bool two_sided) -> bool
{
    FO_TRACE_ZONE(Model);

    auto& vertices {combined_mesh->MeshBuf->Vertices3D};
    auto& indices {combined_mesh->MeshBuf->Indices};
    size_t vertices_old_size {vertices.size()};

    if (source_vertices.empty() || !FitsCombinedMeshIndices(vertices_old_size, source_vertices.size())) {
        return false;
    }

    bool replace_combined_mesh {combined_mesh->EncapsulatedMeshCount == 0};
    vindex_t index_offset {numeric_cast<vindex_t>(vertices_old_size)};
    size_t first_skin_binding {combined_mesh->CurBoneMatrix};
    size_t next_slot {first_skin_binding};
    array<size_t, MODEL_MAX_BONES> slots {};

    // Plan the entire append before mutation. Custom effects may depend on the original palette order
    for (size_t i {0}; i < bindings.size(); i++) {
        const SkinBinding& binding {bindings[i]};
        size_t slot {first_skin_binding};

        if (!mesh_instance->CurEffect) {
            for (slot = 0; slot < first_skin_binding; slot++) {
                const SkinBinding& other {combined_mesh->SkinBindings[slot]};

                if (binding.Owner == other.Owner && binding.JointIndex == other.JointIndex && memory::compare(&binding.InverseBindMatrix, &other.InverseBindMatrix, sizeof(mat44))) {
                    break;
                }
            }
        }

        if (slot == first_skin_binding) {
            if (next_slot == combined_mesh->SkinBindings.size()) {
                return false;
            }

            slot = next_slot++;
        }

        slots[i] = slot;
    }

    // Set or add data
    if (replace_combined_mesh) {
        vertices = source_vertices;
        indices = source_indices;
        combined_mesh->DrawEffect = mesh_instance->CurEffect;
        std::ranges::fill(combined_mesh->SkinBindings, SkinBinding {});

        for (size_t i {0}; i < MODEL_MAX_TEXTURES; i++) {
            combined_mesh->Textures[i] = mesh_instance->CurTexures[i];
        }
    }
    else {
        vertices.insert(vertices.end(), source_vertices.begin(), source_vertices.end());
        indices.insert(indices.end(), source_indices.begin(), source_indices.end());

        // Add indices offset
        auto start_index {indices.size() - source_indices.size()};

        for (auto i {start_index}, j {indices.size()}; i < j; i++) {
            indices[i] += index_offset;
        }

        bool contiguous {next_slot - first_skin_binding == bindings.size()};
        float32_t offset {numeric_cast<float32_t>(first_skin_binding)};

        for (size_t i {vertices_old_size}; i < vertices.size(); i++) {
            auto& vertex {vertices[i]};

            if (contiguous) {
                for (auto& index : vertex.BlendIndices) {
                    index += offset;
                }

                continue;
            }

            for (size_t k {0}; k < MODEL_BONES_PER_VERTEX; k++) {
                float32_t& index {vertex.BlendIndices[k]};

                if (vertex.BlendWeights[k] != 0.0f) {
                    size_t source_slot {numeric_cast<size_t>(iround<int32_t>(index))};
                    FO_VERIFY_AND_THROW(source_slot < bindings.size(), "Mesh influence exceeds skin bindings", source_slot, bindings.size());
                    index = numeric_cast<float32_t>(slots[source_slot]);
                }
                else {
                    index = 0.0f;
                }
            }
        }
    }

    combined_mesh->TwoSided = two_sided;

    // Add bones matrices
    for (size_t i {0}; i < bindings.size(); i++) {
        if (slots[i] >= first_skin_binding) {
            combined_mesh->SkinBindings[slots[i]] = bindings[i];
        }
    }

    combined_mesh->CurBoneMatrix = next_slot;

    // Fix texture coords
    if (mesh_instance->CurTexures[0]) {
        auto mesh_tex {mesh_instance->CurTexures[0]};

        for (auto i {vertices_old_size}, j {vertices.size()}; i < j; i++) {
            vertices[i].TexCoord[0] = (vertices[i].TexCoord[0] * mesh_tex->AtlasOffsetData.width) + mesh_tex->AtlasOffsetData.x;
            vertices[i].TexCoord[1] = (vertices[i].TexCoord[1] * mesh_tex->AtlasOffsetData.height) + mesh_tex->AtlasOffsetData.y;
        }
    }

    // Increment mesh count
    combined_mesh->EncapsulatedMeshCount++;

    combined_mesh->MeshBuf->VertCount = combined_mesh->MeshBuf->Vertices3D.size();
    combined_mesh->MeshBuf->IndCount = combined_mesh->MeshBuf->Indices.size();
    return true;
}

void ModelInstance::SetupFrame(isize32 draw_size, ipos32 frame_pivot)
{
    // Rejected here, where the model that produced the size is still known, instead of failing later as an opaque
    // invalid-argument deep inside the atlas draw
    int32_t max_draw_width {AppRender::MAX_ATLAS_WIDTH / FRAME_SCALE};
    int32_t max_draw_height {AppRender::MAX_ATLAS_HEIGHT / FRAME_SCALE};

    FO_VERIFY_AND_THROW(draw_size.width > 0 && draw_size.width <= max_draw_width, "3D model frame width is out of range", _modelInfo->_fileName, draw_size.width, max_draw_width);
    FO_VERIFY_AND_THROW(draw_size.height > 0 && draw_size.height <= max_draw_height, "3D model frame height is out of range", _modelInfo->_fileName, draw_size.height, max_draw_height);

    isize32 frame_size {draw_size.width * FRAME_SCALE, draw_size.height * FRAME_SCALE};

    // Resolve each root against its own layout, because the committed projection remains authoritative on failure
    auto unproject_frame_pos {[this](ipos32 pos, isize32 viewport_size, const mat44& frame_proj) -> vec3 {
        const int32_t viewport[4] {0, 0, viewport_size.width, viewport_size.height};
        float32_t xf {numeric_cast<float32_t>(pos.x) * const_numeric_cast<float32_t>(FRAME_SCALE)};
        float32_t yf {numeric_cast<float32_t>(pos.y) * const_numeric_cast<float32_t>(FRAME_SCALE)};
        vec3 out {};
        mat44 identity {1.0f};

        if (!UnprojectPoint(vec3 {xf, numeric_cast<float32_t>(viewport_size.height) - yf, 0.0f}, identity, frame_proj, viewport, out)) {
            return {};
        }

        out.z = 0.0f;
        return out;
    }};

    optional<vec3> old_root_pos {};

    if (_frameSize.width > 0 && _frameSize.height > 0 && _frameSize.width % FRAME_SCALE == 0 && _frameSize.height % FRAME_SCALE == 0) {
        old_root_pos = unproject_frame_pos(_framePivot, _frameSize, _frameProj);
    }

    // Projection
    float32_t frame_ratio {numeric_cast<float32_t>(frame_size.width) / numeric_cast<float32_t>(frame_size.height)};
    float32_t proj_height {numeric_cast<float32_t>(frame_size.height) * (1.0f / _modelMngr->_settings->Render.ModelProjFactor)};
    float32_t proj_width {proj_height * frame_ratio};
    mat44 frame_proj {_modelMngr->_render->CreateOrthoMatrix(0.0f, proj_width, 0.0f, proj_height, -10.0f, 10.0f)};

    vec3 new_root_pos {};

    if (old_root_pos) {
        new_root_pos = unproject_frame_pos(frame_pivot, frame_size, frame_proj);
    }

    _spriteBoundsPoseReady = false;
    _worldPoseReady = false;
    _frameSize = frame_size;
    _frameProj = frame_proj;
    _framePivot = frame_pivot;

    if (old_root_pos) {
        vec3 rebase_delta {new_root_pos - *old_root_pos};
        auto rebase_particles {[&rebase_delta](ptr<ModelInstance> model, const auto& recurse) noexcept -> void {
            for (auto& model_particle : model->_modelParticles) {
                model_particle.Particle->RebaseWorldParticles(rebase_delta);
            }

            for (auto& child : model->_children) {
                recurse(child.as_ptr(), recurse);
            }
        }};

        rebase_particles(this, rebase_particles);
    }
}

void ModelInstance::PrepareFrameLayout()
{
    if (_frameLayoutDirty) {
        RefreshFrameLayout();
    }
}

void ModelInstance::RequestRedraw() noexcept
{
    _forceDraw = true;

    // A mounted model is drawn by the root it rides on
    if (_mounted) {
        GetRoot()->_forceDraw = true;
    }
}

void ModelInstance::RefreshFrameLayout()
{
    FO_TRACE_ZONE(Model);

    // Keep recovery pending through every fallible step, so ordinary PrepareFrameLayout can retry a failed layout
    _frameLayoutDirty = true;

    mat44 post_direction_transform {_matTransBase * _matRot};
    mat44 pre_direction_transform {_matRotBase * _matScale * _matScaleBase};
    isize32 max_logical_frame {ResolveModelSpriteMaxLogicalFrame(_modelMngr->_settings->Render.ModelSpriteMaxTextureWidth, _modelMngr->_settings->Render.ModelSpriteMaxTextureHeight, AppRender::MAX_ATLAS_WIDTH, AppRender::MAX_ATLAS_HEIGHT)};
    ModelBounds3D draw_bounds {CollectActiveAnimationBounds(_spriteBoundsPoseReady)};
    optional<ModelSpriteLayout> draw_layout {CalculateModelSpriteLayout(draw_bounds, post_direction_transform, pre_direction_transform, _modelMngr->_settings->Render.ModelProjFactor, IsSpriteShadowEnabled(), true, max_logical_frame, GetShadowBlur())};
    FO_STRONG_ASSERT(draw_layout, "Model sprite layout could not be calculated", _modelInfo->_fileName, draw_bounds.Min.x, draw_bounds.Min.y, draw_bounds.Min.z, draw_bounds.Max.x, draw_bounds.Max.y, draw_bounds.Max.z);
    isize32 layout_draw_size {draw_layout->DrawSize};
    irect32 draw_rect {draw_layout->DrawRect};

    // Lighting uses the aggregate envelope, not the current clip. A zoom that misses the texture cap is cropped to
    // that cap rather than terminating, so what is left here is bounds the bake gate already rejects
    const ModelBounds3D& lighting_bounds {_modelInfo->_modelBounds};
    optional<ModelSpriteLayout> lighting_layout {CalculateModelSpriteLayout(lighting_bounds, post_direction_transform, pre_direction_transform, _modelMngr->_settings->Render.ModelProjFactor, false, true, max_logical_frame)};
    FO_STRONG_ASSERT(lighting_layout, "Model sprite lighting layout could not be calculated", _modelInfo->_fileName, lighting_bounds.Min.x, lighting_bounds.Min.y, lighting_bounds.Min.z, lighting_bounds.Max.x, lighting_bounds.Max.y, lighting_bounds.Max.z);
    isize32 lighting_draw_size {lighting_layout->DrawSize};

    // Origin is the projected root inside the tight frame. A tight frame may legitimately lie entirely on one side of
    // that root, so the anchor stays signed; only a texture-cap crop pulls it back onto the smaller scratch RT
    ipos32 frame_pivot {-draw_rect.x, -draw_rect.y};

    if (layout_draw_size.width < draw_rect.width || layout_draw_size.height < draw_rect.height) {
        frame_pivot.x = std::clamp(frame_pivot.x, 0, layout_draw_size.width);
        frame_pivot.y = std::clamp(frame_pivot.y, 0, layout_draw_size.height);
    }

    if (_frameSize.width != layout_draw_size.width * FRAME_SCALE || _frameSize.height != layout_draw_size.height * FRAME_SCALE) {
        SetupFrame(layout_draw_size, frame_pivot);
        RequestRedraw();
    }

    _layoutDrawSize = layout_draw_size;
    _drawRect = draw_rect;
    _lightingDrawSize = lighting_draw_size;
    _framePivot = frame_pivot;
    _frameLayoutDirty = false;
    _frameLayoutReset = true;
}

auto ModelInstance::TakeFrameLayoutReset() noexcept -> bool
{
    return std::exchange(_frameLayoutReset, false);
}

void ModelInstance::RefreshConfigurationLayout()
{
    FO_TRACE_ZONE(Model);

    if (_parent) {
        return;
    }

    ModelBounds3D current_model_bounds {CollectActiveAnimationBounds(false)};

    // The drawing frame must cover everything the configuration rasterizes, attachments included, and must not shrink
    // mid-animation - the frame-sizing pass would then chase a moving target - so it grows until the meshes change
    if (_configurationLayoutRevision != _combinedMeshGenerationRevision || !_configurationModelBounds) {
        _configurationModelBounds = current_model_bounds;
        _configurationLayoutRevision = _combinedMeshGenerationRevision;
    }
    else if (!IncludeModelBounds(_configurationModelBounds, current_model_bounds)) {
        return;
    }

    mat44 post_direction_transform {_matTransBase * _matRot};
    mat44 pre_direction_transform {_matRotBase * _matScale * _matScaleBase};
    isize32 max_logical_frame {ResolveModelSpriteMaxLogicalFrame(_modelMngr->_settings->Render.ModelSpriteMaxTextureWidth, _modelMngr->_settings->Render.ModelSpriteMaxTextureHeight, AppRender::MAX_ATLAS_WIDTH, AppRender::MAX_ATLAS_HEIGHT)};
    optional<ModelSpriteLayout> lighting_layout {CalculateModelSpriteLayout(*_configurationModelBounds, post_direction_transform, pre_direction_transform, _modelMngr->_settings->Render.ModelProjFactor, false, true, max_logical_frame)};

    ModelBounds3D view_bounds {SelectModelViewBounds(_modelInfo->_viewBounds, current_model_bounds, post_direction_transform, pre_direction_transform, _modelMngr->_settings->Render.ModelProjFactor, max_logical_frame)};

    // Fit both logical silhouettes in the same model space after posing the seat. The full draw bounds
    // reserve room for moving attachments and can dwarf the preview. World nameplates keep their usual anchor
    if (_fitPreviewRider) {
        optional<ModelBounds3D> combined {view_bounds};

        for (const auto& child : _children) {
            if (child->_mounted) {
                mat44 seat_transform {glm::inverse(_parentMatrix) * child->_parentMatrix};

                if (!IncludeTransformedModelBounds(combined, child->_modelInfo->_viewBounds, seat_transform)) {
                    return;
                }
            }
        }

        view_bounds = *combined;
    }

    optional<ModelSpriteLayout> view_layout {CalculateModelSpriteLayout(view_bounds, post_direction_transform, pre_direction_transform, _modelMngr->_settings->Render.ModelProjFactor, false, true, max_logical_frame)};

    if (!lighting_layout || !view_layout) {
        return;
    }

    _lightingDrawSize = lighting_layout->DrawSize;

    constexpr int32_t view_ground_margin {8};
    irect32 view_rect {view_layout->ViewRect};
    int64_t computed_bottom {numeric_cast<int64_t>(view_rect.y) + view_rect.height};
    int64_t view_bottom {std::max(computed_bottom, numeric_cast<int64_t>(view_ground_margin))};
    int64_t view_height {view_bottom - view_rect.y};

    if (view_height <= 0 || view_height > std::numeric_limits<int32_t>::max()) {
        return;
    }

    view_rect.height = numeric_cast<int32_t>(view_height);
    _viewRect = view_rect;
}

auto ModelInstance::Convert3dTo2d(vec3 pos) const -> ipos32
{
    const int32_t viewport[4] {0, 0, _frameSize.width, _frameSize.height};
    vec3 out {};
    mat44 identity {1.0f};

    if (!ProjectPoint(pos, identity, _frameProj, viewport, out)) {
        return {};
    }

    return {iround<int32_t>(out.x / const_numeric_cast<float32_t>(FRAME_SCALE)), iround<int32_t>(out.y / const_numeric_cast<float32_t>(FRAME_SCALE))};
}

auto ModelInstance::Convert2dTo3d(ipos32 pos) const -> vec3
{
    const int32_t viewport[4] {0, 0, _frameSize.width, _frameSize.height};
    float32_t xf {numeric_cast<float32_t>(pos.x) * numeric_cast<float32_t>(FRAME_SCALE)};
    float32_t yf {numeric_cast<float32_t>(pos.y) * numeric_cast<float32_t>(FRAME_SCALE)};
    vec3 out {};
    mat44 identity {1.0f};

    if (!UnprojectPoint(vec3 {xf, numeric_cast<float32_t>(_frameSize.height) - yf, 0.0f}, identity, _frameProj, viewport, out)) {
        return {};
    }

    out.z = 0.0f;
    return out;
}

auto ModelInstance::ProjectPoint(vec3 obj_pos, const mat44& model_matrix, const mat44& proj_matrix, const int32_t viewport[4], vec3& out_pos) const -> bool
{
    return ProjectPointClip(obj_pos, proj_matrix * model_matrix, viewport, out_pos);
}

// Combining once is exact, so this matches the two-matrix overload while sparing the 4x4 product per point for
// callers like the bounds projection, which projects each envelope corner through several facings
auto ModelInstance::ProjectPointClip(vec3 obj_pos, const mat44& clip_matrix, const int32_t viewport[4], vec3& out_pos) const -> bool
{
    glm::vec<4, float32_t, glm::defaultp> clip_pos {clip_matrix * glm::vec<4, float32_t, glm::defaultp> {obj_pos.x, obj_pos.y, obj_pos.z, 1.0f}};

    if (clip_pos.w == 0.0f) {
        return false;
    }

    vec3 ndc_pos {clip_pos.x / clip_pos.w, clip_pos.y / clip_pos.w, clip_pos.z / clip_pos.w};

    out_pos.x = (ndc_pos.x * 0.5f + 0.5f) * numeric_cast<float32_t>(viewport[2]) + numeric_cast<float32_t>(viewport[0]);
    out_pos.y = (ndc_pos.y * 0.5f + 0.5f) * numeric_cast<float32_t>(viewport[3]) + numeric_cast<float32_t>(viewport[1]);
    out_pos.z = ndc_pos.z * 0.5f + 0.5f;
    return true;
}

auto ModelInstance::UnprojectPoint(vec3 win_pos, const mat44& model_matrix, const mat44& proj_matrix, const int32_t viewport[4], vec3& out_pos) const -> bool
{
    float32_t ndc_x {(win_pos.x - numeric_cast<float32_t>(viewport[0])) / numeric_cast<float32_t>(viewport[2]) * 2.0f - 1.0f};
    float32_t ndc_y {(win_pos.y - numeric_cast<float32_t>(viewport[1])) / numeric_cast<float32_t>(viewport[3]) * 2.0f - 1.0f};
    float32_t ndc_z {win_pos.z * 2.0f - 1.0f};
    mat44 clip_to_model {glm::inverse(proj_matrix * model_matrix)};
    glm::vec<4, float32_t, glm::defaultp> obj_pos {clip_to_model * glm::vec<4, float32_t, glm::defaultp> {ndc_x, ndc_y, ndc_z, 1.0f}};

    if (obj_pos.w == 0.0f) {
        return false;
    }

    out_pos = vec3 {obj_pos.x / obj_pos.w, obj_pos.y / obj_pos.w, obj_pos.z / obj_pos.w};
    return true;
}

auto ModelInstance::MakeRootTransformation(ipos32 pos, float32_t scale) const -> mat44
{
    mat44 mat_scale {glm::scale(mat44 {1.0f}, vec3 {scale, scale, scale})};
    mat44 mat_rot_y {glm::rotate(mat44 {1.0f}, GetBodyDirAngle() * DEG_TO_RAD_FLOAT, vec3 {0.0f, 1.0f, 0.0f})};
    mat44 mat_trans {glm::translate(mat44 {1.0f}, Convert2dTo3d(pos))};
    return mat_trans * _matTransBase * _matRot * mat_rot_y * _matRotBase * mat_scale * _matScale * _matScaleBase;
}

auto ModelInstance::NeedDraw() const -> bool
{
    return _scheduledRefresh.value_or(GetTime() - _lastDrawTime >= _modelMngr->_animUpdateThreshold);
}

void ModelInstance::ScheduleSprite(int32_t quality, bool refresh) noexcept
{
    _scheduledQuality = quality;
    _scheduledRefresh = refresh;
}

void ModelInstance::ApplySpriteQuality()
{
    if (_scheduledQuality != _spriteQuality) {
        // Baked bounds do not depend on the geometry level, so a level switch keeps the accumulated layout and crop
        uint64_t configuration_revision {_combinedMeshGenerationRevision};
        _spriteQuality = _scheduledQuality;
        GenerateCombinedMeshes();
        _combinedMeshGenerationRevision = configuration_revision;
    }

    _scheduledRefresh.reset();
}

auto ModelInstance::MatchSpritePose(ModelSpritePose& pose) const -> bool
{
    // Only the built-in shader on a single uncut mesh has a closed set of per-instance inputs
    const auto& effects {_modelMngr->_effectMngr->Effects};

    if (_spriteQuality < MODEL_SPRITE_LEVEL_MEDIUM || !_worldPoseReady || _parent || !_children.empty() || !_modelParticles.empty() || //
        _clipBelowGround || _allMeshes.size() != 1 || _actualCombinedMeshesCount != 1 || _combinedMeshes[0]->DrawEffect || //
        effects.SkinnedModel != effects.SkinnedModelDefault || !effects.SkinnedModel || effects.SkinnedModel->IsNeedModelAnimBuf()) {
        pose.Model = nullptr;
        return false;
    }

    bool disabled {!IsSpriteShadowEnabled()};
    const auto& textures {_combinedMeshes[0]->Textures};

    if (pose.Model == _modelInfo && pose.Time == GetTime() && pose.Quality == _spriteQuality && //
        pose.ShadowDisabled == disabled && pose.Projection == _frameProj && pose.Ground == _groundPos && //
        pose.Light == _modelMngr->_lightColor && std::ranges::equal(pose.Textures, textures) && pose.World == _worldMatrices) {
        return true;
    }

    pose.Model = nullptr;
    pose.World = _worldMatrices;
    std::ranges::copy(textures, pose.Textures.begin());
    pose.Time = GetTime();
    pose.Quality = _spriteQuality;
    pose.Projection = _frameProj;
    pose.Ground = _groundPos;
    pose.Light = _modelMngr->_lightColor;
    pose.ShadowDisabled = disabled;
    pose.Model = _modelInfo;
    return false;
}

void ModelInstance::PoseSpriteFrame(bool advance_animation)
{
    PrepareSpriteFramePose(advance_animation);
    EvaluateFramePose();
    FinalizeFramePose();
}

void ModelInstance::PrepareSpriteFramePose(bool advance_animation)
{
    // GetSpriteBounds derives the extent from the posed skeleton and the baked particle box rather than from pixels,
    // so the atlas path sizes the frame from this pose and draws only once, at the final size
    PrepareFramePose(advance_animation);
}

// A frame pose runs in three phases so the middle one can be spread across worker threads: the owner settles
// the inputs, a worker evaluates, the owner finishes. Run back to back, the three phases give the serial pose

void ModelInstance::PrepareFramePose(bool advance_animation)
{
    _spriteBoundsPoseReady = false;

    // The atlas frame-sizing loop re-poses the model several times to converge, and those re-poses must not step the
    // animation, so time advances once per displayed frame
    timespan elapsed {};

    if (advance_animation) {
        nanotime time {GetTime()};

        // Full-resolution delta, because truncating to whole milliseconds drops sub-millisecond frames and freezes
        // the animation on an uncapped high-frame-rate viewer
        if (!_resetDrawTimeOnNextAnimationAdvance) {
            elapsed = time - _lastDrawTime;
        }

        _resetDrawTimeOnNextAnimationAdvance = false;
        _lastDrawTime = time;
    }

    _forceDraw = false;

    // Move animation
    PrepareAnimationPose(elapsed, _framePivot);
}

void ModelInstance::EvaluateFramePose()
{
    EvaluateAnimationPose();

    // Reads the settled tracks, the seats posed above and immutable baked bounds, so it stays on the same worker
    RefreshConfigurationLayout();
}

void ModelInstance::FinalizeFramePose()
{
    FinalizeAnimationPose();

    _spriteBoundsPoseReady = true;
}

void ModelInstance::DrawSpriteFrame(ModelSpritePasses passes)
{
    // Draw the pose established by the preceding PoseSpriteFrame into the currently bound sprite render target
    if (_actualCombinedMeshesCount != 0) {
        for (size_t i {0}; i < _actualCombinedMeshesCount; i++) {
            DrawCombinedMesh(_combinedMeshes[i], !IsSpriteShadowEnabled(), passes);
        }
    }

    // Particles belong to the body only: the shadow mask carries the mesh silhouette alone
    if (passes != ModelSpritePasses::Shadow) {
        DrawAllParticles();
    }
}

auto ModelInstance::GetMeshTexture(size_t mesh_index, size_t slot) const -> nptr<const MeshTexture>
{
    FO_VERIFY_AND_THROW(slot < MODEL_MAX_TEXTURES, "Model texture slot is out of range", slot);

    return _allMeshes.at(mesh_index)->CurTexures[slot];
}

void ModelInstance::DrawCombinedMesh(ptr<CombinedMesh> combined_mesh, bool shadow_disabled, ModelSpritePasses passes)
{
    FO_TRACE_ZONE(Model);

    auto effect {combined_mesh->DrawEffect ? combined_mesh->DrawEffect : _modelMngr->_effectMngr->Effects.SkinnedModel};
    FO_VERIFY_AND_THROW(effect, "Combined mesh has no draw effect");

    auto& proj_buf {effect->ProjBuf = RenderEffect::ProjBuffer()};
    ptr<float32_t> proj_matrix {proj_buf->ProjMatrix};
    auto draw_projection_values {make_ptr(glm::value_ptr(_frameProj))};
    memory::copy(proj_matrix, draw_projection_values, 16 * sizeof(float32_t));

    if (combined_mesh->Textures[0]) {
        effect->MainTex = combined_mesh->Textures[0]->MainTex;
    }
    else {
        effect->MainTex = nullptr;
    }

    auto& model_buf {effect->ModelBuf = RenderEffect::ModelBuffer()};
    constexpr size_t MATRIX_VALUE_COUNT {16};
    constexpr size_t WORLD_MATRIX_VALUE_COUNT {MODEL_MAX_BONES * MATRIX_VALUE_COUNT};
    ptr<float32_t> world_matrices_values {model_buf->WorldMatrices};
    span<float32_t> world_matrices {make_span(world_matrices_values, WORLD_MATRIX_VALUE_COUNT)};

    for (size_t i {0}; i < combined_mesh->CurBoneMatrix; i++) {
        const SkinBinding& binding {combined_mesh->SkinBindings[i]};
        FO_VERIFY_AND_THROW(binding.Owner, "Combined mesh contains an incomplete skin binding", i, combined_mesh->CurBoneMatrix);
        auto m {binding.Owner->GetWorldMatrix(binding.JointIndex) * binding.InverseBindMatrix};
        size_t matrix_offset {i * MATRIX_VALUE_COUNT};
        span<float32_t> world_matrix {world_matrices.subspan(matrix_offset, MATRIX_VALUE_COUNT)};
        auto source_matrix_values {make_ptr(glm::value_ptr(m))};
        const_span<float32_t> source_matrix {make_span(source_matrix_values, MATRIX_VALUE_COUNT)};
        std::ranges::copy(source_matrix, world_matrix.begin());
    }

    effect->MatrixCount = combined_mesh->CurBoneMatrix;

    ptr<float32_t> ground_position {model_buf->GroundPosition};
    auto ground_position_values {make_ptr(glm::value_ptr(_groundPos))};
    memory::copy(ground_position, ground_position_values, 3 * sizeof(float32_t));
    model_buf->GroundPosition[3] = _clipBelowGround ? CUT_GROUND_CLIP_TOLERANCE * glm::length(vec3 {_parentMatrix[1]}) : 0.0f;

    ptr<float32_t> light_color {model_buf->LightColor};
    auto light_color_values {make_ptr(glm::value_ptr(_modelMngr->_lightColor))};
    memory::copy(light_color, light_color_values, 4 * sizeof(float32_t));

    if (effect->IsNeedModelTexBuf()) {
        auto& custom_tex_buf {effect->ModelTexBuf = RenderEffect::ModelTexBuffer()};

        for (size_t i {0}; i < MODEL_MAX_TEXTURES; i++) {
            if (combined_mesh->Textures[i]) {
                effect->ModelTex[i] = combined_mesh->Textures[i]->MainTex;
                size_t texture_uniform_offset {i * 4};
                memory::copy(&custom_tex_buf->TexAtlasOffset[texture_uniform_offset], &combined_mesh->Textures[i]->AtlasOffsetData, 4 * sizeof(float32_t));

                auto texture_size {make_ptr(&custom_tex_buf->TexSize[texture_uniform_offset])};
                ptr<const float32_t> texture_size_data {combined_mesh->Textures[i]->MainTex->SizeData};
                memory::copy(texture_size, texture_size_data, 4 * sizeof(float32_t));
            }
            else {
                effect->ModelTex[i] = nullptr;
            }
        }
    }

    if (effect->IsNeedModelAnimBuf()) {
        auto& anim_buf {effect->ModelAnimBuf = RenderEffect::ModelAnimBuffer()};

        anim_buf->AnimNormalizedTime[0] = _animPosProc;
        anim_buf->AnimAbsoluteTime[0] = _animPosTime.to_sec<float32_t>();
    }

    // An opened mesh shows its inner side through the cut, and the effect shades those back faces as the interior
    effect->CullMode = combined_mesh->TwoSided ? CullModeType::None : CullModeType::Back;
    effect->DisableShadow = shadow_disabled || passes == ModelSpritePasses::Body;
    effect->ShadowPassesOnly = passes == ModelSpritePasses::Shadow;

    combined_mesh->MeshBuf->Upload(effect->GetUsage());
    effect->DrawBuffer(combined_mesh->MeshBuf);
}

void ModelInstance::DrawAllParticles()
{
    for (auto& model_particle : _modelParticles) {
        if (model_particle.Initialized) {
            model_particle.Particle->Draw();
        }
    }

    for (size_t i {0}; i != _children.size(); ++i) {
        _children[i]->DrawAllParticles();
    }
}

auto ModelInstance::GetBonePos(hstring bone_name, vec3 local_offset) const -> optional<ipos32>
{
    return GetBonePos(bone_name, local_offset, nullptr);
}

auto ModelInstance::GetBonePos(hstring bone_name, vec3 local_offset, nptr<float32_t> view_depth) const -> optional<ipos32>
{
    if (view_depth) {
        *view_depth = 0.0f;
    }

    if (!std::isfinite(local_offset.x) || !std::isfinite(local_offset.y) || !std::isfinite(local_offset.z)) {
        return std::nullopt;
    }

    auto binding {FindPoseJoint(bone_name)};

    if (!binding) {
        return std::nullopt;
    }

    FO_VERIFY_AND_THROW(binding->Owner, "Resolved model pose joint has no owner", bone_name);

    // A mounted model is drawn into its owner's frame
    ptr<const ModelInstance> root {GetRoot()};
    auto frame_pos {binding->Owner->GetWorldMatrix(binding->JointIndex) * glm::vec4 {local_offset, 1.0f}};
    vec3 pos {frame_pos.x, frame_pos.y, frame_pos.z};

    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) {
        return std::nullopt;
    }

    const int32_t viewport[4] {0, 0, root->_frameSize.width, root->_frameSize.height};
    vec3 screen_pos {};

    if (!ProjectPoint(pos, mat44 {1.0f}, root->_frameProj, viewport, screen_pos) || !std::isfinite(screen_pos.x) || !std::isfinite(screen_pos.y)) {
        return std::nullopt;
    }

    // Match Convert3dTo2d's rounding before applying the integer pivot, while rejecting unrepresentable points
    int32_t frame_height {root->_frameSize.height / FRAME_SCALE};
    float64_t x {std::round(numeric_cast<float64_t>(screen_pos.x / const_numeric_cast<float32_t>(FRAME_SCALE))) - root->_framePivot.x};
    float64_t y {frame_height - root->_framePivot.y - std::round(numeric_cast<float64_t>(screen_pos.y / const_numeric_cast<float32_t>(FRAME_SCALE)))};

    if (x < std::numeric_limits<int32_t>::min() || x > std::numeric_limits<int32_t>::max() || y < std::numeric_limits<int32_t>::min() || y > std::numeric_limits<int32_t>::max()) {
        return std::nullopt;
    }

    if (view_depth) {
        float32_t depth {pos.z * _modelMngr->_settings->Render.ModelProjFactor / const_numeric_cast<float32_t>(FRAME_SCALE)};

        if (!std::isfinite(depth)) {
            return std::nullopt;
        }

        *view_depth = depth;
    }

    return ipos32 {iround<int32_t>(x), iround<int32_t>(y)};
}

auto ModelInstance::GetBoneSpritePos(hstring bone_name) const -> optional<ipos32>
{
    auto binding {FindPoseJoint(bone_name)};

    if (!binding) {
        return std::nullopt;
    }

    FO_VERIFY_AND_THROW(binding->Owner, "Resolved model pose joint has no owner", bone_name);
    const mat44& world {binding->Owner->GetWorldMatrix(binding->JointIndex)};

    return ProjectWorldToSpritePos(vec3 {world[3][0], world[3][1], world[3][2]});
}

auto ModelInstance::GetBoneSpriteAxes(hstring bone_name) const -> optional<ModelAxisTips>
{
    auto binding {FindPoseJoint(bone_name)};

    if (!binding) {
        return std::nullopt;
    }

    FO_VERIFY_AND_THROW(binding->Owner, "Resolved model pose joint has no owner", bone_name);

    return ProjectWorldAxesToSprite(binding->Owner->GetWorldMatrix(binding->JointIndex));
}

auto ModelInstance::ProjectWorldAxesToSprite(const mat44& world) const -> optional<ModelAxisTips>
{
    vec3 origin {world[3][0], world[3][1], world[3][2]};
    optional<ipos32> origin_pos {ProjectWorldToSpritePos(origin)};

    if (!origin_pos.has_value()) {
        return std::nullopt;
    }

    array<ipos32, 3> tips {};

    for (int32_t axis {0}; axis < 3; axis++) {
        vec3 direction {world[axis][0], world[axis][1], world[axis][2]};
        float32_t length {glm::length(direction)};

        // A joint matrix carries its model scale; the axis is shown as a unit direction of a fixed length
        if (!std::isfinite(length) || length < std::numeric_limits<float32_t>::epsilon()) {
            return std::nullopt;
        }

        optional<ipos32> tip {ProjectWorldToSpritePos(origin + direction / length * JOINT_AXIS_TIP_LENGTH)};

        if (!tip.has_value()) {
            return std::nullopt;
        }

        tips[numeric_cast<size_t>(axis)] = *tip;
    }

    return ModelAxisTips {.Origin = *origin_pos, .X = tips[0], .Y = tips[1], .Z = tips[2]};
}

auto ModelInstance::GetAttachPoints() const -> vector<ModelAttachPoint>
{
    FO_TRACE_ZONE(Model);

    vector<ModelAttachPoint> points {};

    CollectAttachPoints(this, -1, points);

    return points;
}

void ModelInstance::CollectAttachPoints(ptr<const ModelInstance> projector, int32_t parent_index, vector<ModelAttachPoint>& points) const
{
    // Every point in the hierarchy is projected through the projector - the root model, the only one that owns a frame
    for (const auto& model_particle : _modelParticles) {
        FO_VERIFY_AND_THROW(model_particle.Owner, "Model particle has no pose owner", model_particle.Id);

        const mat44& bone_world {model_particle.Owner->GetWorldMatrix(model_particle.JointIndex)};
        mat44 attach_world {bone_world * glm::translate(mat44 {1.0f}, model_particle.Move)};
        optional<ipos32> sprite_pos {projector->ProjectWorldToSpritePos(vec3 {attach_world[3][0], attach_world[3][1], attach_world[3][2]})};
        optional<ModelAxisTips> sprite_axes {projector->ProjectWorldAxesToSprite(attach_world)};

        points.emplace_back(ModelAttachPoint {.Kind = ModelAttachKind::Particle, .Name = model_particle.EffectName, .BoneName = model_particle.BoneName, .Move = model_particle.Move, .SpritePos = sprite_pos, .SpriteAxes = sprite_axes, .ParentIndex = parent_index});
    }

    for (const auto& child : _children) {
        int32_t child_parent_index {parent_index};

        if (child->_linkJoints.empty()) {
            const mat44& attach_world {child->_parentMatrix};
            optional<ipos32> sprite_pos {projector->ProjectWorldToSpritePos(vec3 {attach_world[3][0], attach_world[3][1], attach_world[3][2]})};
            optional<ModelAxisTips> sprite_axes {projector->ProjectWorldAxesToSprite(attach_world)};
            const ModelAnimationData& link {child->_animLink};

            points.emplace_back(ModelAttachPoint {.Kind = ModelAttachKind::Model, .Name = link.ChildName, .BoneName = link.LinkBone, .Move = vec3 {link.MoveX, link.MoveY, link.MoveZ}, .SpritePos = sprite_pos, .SpriteAxes = sprite_axes, .ParentIndex = parent_index});
            child_parent_index = numeric_cast<int32_t>(points.size()) - 1;
        }

        child->CollectAttachPoints(projector, child_parent_index, points);
    }
}

auto ModelInstance::CollectActiveAnimationBounds(bool posed) const -> ModelBounds3D
{
    optional<ModelBounds3D> active_bounds {};
    small_vector<int32_t, 4> active_clips {};
    auto include_active_tracks {[this, &active_bounds, &active_clips](const optional<ModelAnimationController>& controller) {
        if (!controller) {
            return;
        }

        for (int32_t track {0}; track < 2; track++) {
            ModelAnimationController::TrackState state {controller->GetTrackState(track)};

            if (!state.Enabled) {
                continue;
            }

            FO_STRONG_ASSERT(state.ClipIndex >= 0 && numeric_cast<size_t>(state.ClipIndex) < _modelInfo->_animationBounds.size() && _modelInfo->_animationBounds[numeric_cast<size_t>(state.ClipIndex)], "Active animation has no baked bounds", _modelInfo->_fileName, state.ClipIndex);

            const ModelBounds3D& bounds {*_modelInfo->_animationBounds[numeric_cast<size_t>(state.ClipIndex)]};
            bool bounds_included {IncludeModelBounds(active_bounds, bounds)};
            FO_STRONG_ASSERT(bounds_included, "Active animation bounds are invalid", _modelInfo->_fileName, state.ClipIndex);
            active_clips.emplace_back(state.ClipIndex);
        }
    }};

    include_active_tracks(_bodyAnimController);
    include_active_tracks(_moveAnimController);

    if (!active_bounds) {
        bool bounds_included {IncludeModelBounds(active_bounds, _modelInfo->_modelBounds)};
        FO_STRONG_ASSERT(bounds_included, "Aggregate model bounds are invalid", _modelInfo->_fileName);
    }

    optional<mat44> root_inverse {};

    if (posed) {
        mat44 inverse {glm::inverse(_parentMatrix)};
        ptr<const float32_t> values {glm::value_ptr(inverse)};
        bool finite {true};

        for (size_t i {0}; i < 16; i++) {
            finite = finite && std::isfinite(values[i]);
        }

        if (finite) {
            root_inverse = inverse;
        }
    }

    // A rigid attachment's baked box envelops everywhere its bone travels across every parent clip, so a cap
    // claims metres. Cover the playing clip's own box instead, and keep the envelope only when none is running
    auto select_link_bounds {[&active_clips](const ModelAnimationData& link) -> ModelBounds3D {
        optional<ModelBounds3D> selected {};

        for (int32_t clip_index : active_clips) {
            if (clip_index >= 0 && numeric_cast<size_t>(clip_index) < link.ClipBounds.size() && link.ClipBounds[numeric_cast<size_t>(clip_index)]) {
                bool bounds_included {IncludeModelBounds(selected, *link.ClipBounds[numeric_cast<size_t>(clip_index)])};
                FO_STRONG_ASSERT(bounds_included, "Model link clip bounds are invalid", link.ChildName, clip_index);
            }
        }

        return selected ? *selected : *link.Bounds;
    }};

    auto include_active_links {[this, &active_bounds, &root_inverse, &select_link_bounds](ptr<const ModelInstance> parent, const auto& recurse) -> bool {
        for (const auto& child : parent->_children) {
            if (child->_animLink.Bounds) {
                bool included {false};

                // Only a direct child's clip indices share the rig the active tracks are numbered in; a nested
                // link is keyed against its own parent's rig, so it keeps the envelope rather than misreading
                ModelBounds3D link_bounds {parent.get() == this ? select_link_bounds(child->_animLink) : *child->_animLink.Bounds};

                if (parent.get() == this) {
                    included = IncludeModelBounds(active_bounds, link_bounds);
                }
                else if (root_inverse) {
                    mat44 relative_transform {*root_inverse * parent->_parentMatrix};
                    included = IncludeTransformedModelBounds(active_bounds, link_bounds, relative_transform);
                }
                else {
                    // Before the first pose only direct links have a resolved parent transform. The rendered bounds
                    // pass runs after posing and will add a transformed nested link before any pixels are cropped
                    included = IncludeModelBounds(active_bounds, link_bounds);
                }

                if (!included) {
                    return false;
                }
            }

            if (!recurse(child.as_ptr(), recurse)) {
                return false;
            }
        }

        return true;
    }};

    bool links_included {include_active_links(this, include_active_links)};
    FO_STRONG_ASSERT(links_included, "Active model link bounds are invalid", _modelInfo->_fileName);

    // A mounted model has no baked link box: it brings the box of its own playing clips and links
    for (const auto& child : _children) {
        if (child->_mounted) {
            bool mounted_included {IncludeTransformedModelBounds(active_bounds, child->CollectActiveAnimationBounds(child->_spriteBoundsPoseReady), GetMountedBoundsTransform(child.as_ptr(), root_inverse))};
            FO_STRONG_ASSERT(mounted_included, "Mounted model bounds are invalid", _modelInfo->_fileName, child->_modelInfo->_fileName);
        }
    }

    return *active_bounds;
}

auto ModelInstance::ProjectWorldToSpritePos(vec3 world_pos) const -> optional<ipos32>
{
    if (_frameSize.width <= 0 || _frameSize.height <= 0 || _frameSize.width % FRAME_SCALE != 0 || _frameSize.height % FRAME_SCALE != 0) {
        return std::nullopt;
    }

    auto bounds {GetSpriteBounds()};

    if (!bounds) {
        return std::nullopt;
    }

    const int32_t viewport[4] {0, 0, _frameSize.width, _frameSize.height};
    mat44 identity {1.0f};
    vec3 projected {};

    if (!ProjectPoint(world_pos, identity, _frameProj, viewport, projected) || !std::isfinite(projected.x) || !std::isfinite(projected.y)) {
        return std::nullopt;
    }

    // Matches GetSpriteBounds' sprite space — Y from the frame bottom, divided by the render supersample — so the
    // point lands in the same logical frame the crop rect comes from
    float32_t frame_scale {const_numeric_cast<float32_t>(FRAME_SCALE)};
    int32_t sprite_x {iround<int32_t>(projected.x / frame_scale)};
    int32_t sprite_y {iround<int32_t>((numeric_cast<float32_t>(_frameSize.height) - projected.y) / frame_scale)};

    return ipos32 {sprite_x - bounds->Rect.x, sprite_y - bounds->Rect.y};
}

FO_END_NAMESPACE

#endif
