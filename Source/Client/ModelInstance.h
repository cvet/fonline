// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_ENABLE_3D

#include "ModelAnimation.h"
#include "ModelBounds.h"
#include "ModelHierarchy.h"
#include "ModelInformation.h"
#include "ModelSpriteLayout.h"
#include "VisualParticles.h"

FO_BEGIN_NAMESPACE

class ModelInstance;
class ModelManager;

struct ModelParticleSystem
{
    uint32_t Id {};
    unique_ptr<ParticleSystem> Particle;
    nptr<const ModelInstance> Owner {};
    uint32_t JointIndex {};
    vec3 Move {};
    float32_t Rot {};
    string EffectName {};
    hstring BoneName {};
    bool Initialized {};
};

enum class ModelAttachKind : uint8_t
{
    Particle,
    Model,
};

// Which passes of the model effects a sprite-frame draw submits; the blurred shadow is drawn alone, before the body
enum class ModelSpritePasses : uint8_t
{
    All,
    Shadow,
    Body,
};

// A joint frame in sprite pixels: the origin and the tips of its unit X, Y and Z axes drawn at a fixed model-space length
struct ModelAxisTips
{
    ipos32 Origin {};
    ipos32 X {};
    ipos32 Y {};
    ipos32 Z {};
};

struct ModelAttachPoint
{
    ModelAttachKind Kind {};
    string Name {};
    hstring BoneName {};
    vec3 Move {};
    optional<ipos32> SpritePos {};
    optional<ModelAxisTips> SpriteAxes {};
    int32_t ParentIndex {-1};
};

struct ModelSpritePose
{
    nptr<const ModelInformation> Model {};
    nanotime Time {};
    mat44 Projection {};
    vec3 Ground {};
    color4 Light {};
    int32_t Quality {};
    bool ShadowDisabled {};
    array<nptr<const MeshTexture>, MODEL_MAX_TEXTURES> Textures {};
    vector<mat44> World {};
};

class ModelInstance final
{
    friend class ModelManager;
    friend class ModelInformation;
    friend class ModelHierarchy;

public:
    constexpr static int32_t FRAME_SCALE {MODEL_SPRITE_FRAME_SCALE};

    ModelInstance() = delete;
    ModelInstance(ptr<ModelManager> model_mngr, ptr<ModelInformation> info);
    ModelInstance(const ModelInstance&) = delete;
    ModelInstance(ModelInstance&&) noexcept = delete;
    auto operator=(const ModelInstance&) = delete;
    auto operator=(ModelInstance&&) noexcept = delete;
    ~ModelInstance();

    [[nodiscard]] auto GetRoot() -> ptr<ModelInstance>;
    [[nodiscard]] auto GetRoot() const -> ptr<const ModelInstance>;
    [[nodiscard]] auto GetParent() -> nptr<ModelInstance> { return _parent; }
    [[nodiscard]] auto GetParent() const -> nptr<const ModelInstance> { return _parent; }
    [[nodiscard]] auto Convert2dTo3d(ipos32 pos) const -> vec3;
    [[nodiscard]] auto Convert3dTo2d(vec3 pos) const -> ipos32;
    [[nodiscard]] auto HasAnimation(CritterStateAnim state_anim, CritterActionAnim action_anim) const noexcept -> bool;
    [[nodiscard]] auto GetInformation() const noexcept -> ptr<ModelInformation> { return _modelInfo; }
    [[nodiscard]] auto GetStateAnim() const noexcept -> CritterStateAnim { return _curStateAnim; }
    [[nodiscard]] auto GetActionAnim() const noexcept -> CritterActionAnim { return _curActionAnim; }
    [[nodiscard]] auto GetMovingContext() const noexcept -> CritterAnimationContext;
    [[nodiscard]] auto ResolveAnimation(CritterStateAnim& state_anim, CritterActionAnim& action_anim) -> bool;
    [[nodiscard]] auto NeedForceDraw() const noexcept -> bool { return _forceDraw; }
    [[nodiscard]] auto NeedDraw() const -> bool;
    [[nodiscard]] auto GetSpriteQuality() const noexcept -> int32_t { return _spriteQuality; }
    [[nodiscard]] auto IsAnimationPlaying() const -> bool;
    [[nodiscard]] auto GetDrawSize() const -> isize32;
    [[nodiscard]] auto GetLightingSize() const noexcept -> isize32 { return _lightingDrawSize; }
    [[nodiscard]] auto GetShadowBlur() const noexcept -> float32_t;
    [[nodiscard]] auto GetSpriteBounds() const -> optional<ModelSpriteBounds>;
    [[nodiscard]] auto PredictSpriteBounds() const -> optional<ModelSpriteBounds>;
    [[nodiscard]] auto GetDrawRect() const noexcept -> irect32 { return _drawRect; }
    [[nodiscard]] auto GetFramePivot() const noexcept -> ipos32 { return _framePivot; }
    [[nodiscard]] auto GetViewRect() const -> irect32;
    [[nodiscard]] auto FindBone(hstring bone_name) const noexcept -> nptr<const ModelBone>;
    [[nodiscard]] auto GetBonePos(hstring bone_name, vec3 local_offset = vec3 {0.0f}) const -> optional<ipos32>;
    [[nodiscard]] auto GetBonePos(hstring bone_name, vec3 local_offset, nptr<float32_t> view_depth) const -> optional<ipos32>;
    [[nodiscard]] auto GetBoneSpritePos(hstring bone_name) const -> optional<ipos32>;
    [[nodiscard]] auto GetBoneSpriteAxes(hstring bone_name) const -> optional<ModelAxisTips>;
    [[nodiscard]] auto GetAttachPoints() const -> vector<ModelAttachPoint>;
    [[nodiscard]] auto GetParticleCpuUpdateDiagnostics() const -> CpuUpdateDiagnostics;
    [[nodiscard]] auto GetAnimDuration() const -> timespan;
    [[nodiscard]] auto GetAnimDuration(CritterStateAnim state_anim, CritterActionAnim action_anim) -> timespan;
    [[nodiscard]] auto HasBodyRotation() const { return !!_moveAnimController; }
    [[nodiscard]] auto GetMoveDirAngle() const noexcept -> float32_t { return _moveDirAngle; }
    [[nodiscard]] auto IsMounted() const noexcept -> bool { return _mounted; }
    [[nodiscard]] auto GetMountSeat() const noexcept -> hstring { return _mountSeat; }
    [[nodiscard]] auto GetSteerAngle() const noexcept -> float32_t { return _steerAngle; }
    [[nodiscard]] auto GetBodyDirAngle() const noexcept -> float32_t { return _moveDirAngle + (_isMovingBack ? 180.0f : 0.0f); }
    [[nodiscard]] auto GetMeshTexture(size_t mesh_index, size_t slot) const -> nptr<const MeshTexture>;

    void SetupFrame(isize32 draw_size, ipos32 frame_pivot);
    void PrepareFrameLayout();
    auto TakeFrameLayoutReset() noexcept -> bool;
    void RequestRedraw() noexcept;
    void ScheduleSprite(int32_t quality, bool refresh) noexcept;
    void ApplySpriteQuality();
    auto MatchSpritePose(ModelSpritePose& pose) const -> bool;
    void StartMeshGeneration();
    void PrewarmParticles();
    auto PlayAnim(CritterStateAnim state_anim, CritterActionAnim action_anim, nptr<const int32_t> layers, float32_t ntime, ModelAnimFlags flags, float32_t playback_speed = 1.0f) -> bool;
    void SetDir(mdir dir, bool smooth_rotation);
    void SetLookDir(mdir dir);
    void SetMoveDir(mdir dir, bool smooth_rotation);
    void SetRotation(float32_t rx, float32_t ry, float32_t rz);
    void SetScale(float32_t sx, float32_t sy, float32_t sz);
    void SetSpeed(float32_t speed);
    void EnableShadow(bool enabled);
    void PoseSpriteFrame(bool advance_animation);
    void PrepareSpriteFramePose(bool advance_animation);
    void EvaluateFramePose();
    void FinalizeFramePose();
    void DrawSpriteFrame(ModelSpritePasses passes = ModelSpritePasses::All);
    void AddMoveOffset(ipos32 offset);
    void SetMovementState(bool movement_enabled, bool moving, int32_t moving_speed);
    void SetAnimInitCallback(function<void(CritterAnimationContext, int32_t, CritterStateAnim&, CritterActionAnim&, CritterAnimationFlags&, float32_t&, float32_t&)> anim_init);
    void SetAnimationEventCallback(function<void(hstring, hstring)> anim_event);
    void RunParticle(string_view particle_name, hstring bone_name, vec3 move);
    // A mounted model is posed and drawn by this model on its seat bone but animated by its own caller
    auto MountModel(hstring model_name, hstring seat_bone) -> ptr<ModelInstance>;
    void UnmountModel(ptr<ModelInstance> mounted);
    // A standalone preview has at most one rider. Empty names clear it when the same slot shows a bare model
    auto SetPreviewRider(hstring model_name, hstring seat_bone) -> nptr<ModelInstance>;

private:
    struct PoseJointBinding
    {
        nptr<const ModelInstance> Owner {};
        uint32_t JointIndex {};
        nptr<const ModelBone> SourceBone {};
    };

    struct SkinBinding
    {
        nptr<const ModelInstance> Owner {};
        uint32_t JointIndex {};
        mat44 InverseBindMatrix {1.0f};
    };

    struct CombinedMesh
    {
        nptr<RenderEffect> DrawEffect {};
        unique_ptr<RenderDrawBuffer> MeshBuf;
        size_t EncapsulatedMeshCount {};
        bool TwoSided {}; // Some batched mesh was opened by a cut, so its inner side is visible
        size_t CurBoneMatrix {};
        vector<SkinBinding> SkinBindings {};
        nptr<const MeshTexture> Textures[MODEL_MAX_TEXTURES] {};
    };

    struct ActiveCuts
    {
        vector<ptr<const ModelCutVolumeData>> Volumes {};
        vector<ptr<const ModelSeverData>> Severs {};
    };

    auto CreateCombinedMesh() -> unique_ptr<CombinedMesh>;
    auto CanBatchCombinedMesh(ptr<const CombinedMesh> combined_mesh, ptr<const MeshInstance> mesh_instance) const -> bool;
    auto ResolveSkinBindings(ptr<const ModelInstance> owner, ptr<const MeshInstance> mesh_instance) const -> small_vector<SkinBinding, MODEL_MAX_BONES>;
    auto ProjectPoint(vec3 obj_pos, const mat44& model_matrix, const mat44& proj_matrix, const int32_t viewport[4], vec3& out_pos) const -> bool;
    auto ProjectPointClip(vec3 obj_pos, const mat44& clip_matrix, const int32_t viewport[4], vec3& out_pos) const -> bool;
    auto ProjectWorldToSpritePos(vec3 world_pos) const -> optional<ipos32>;
    auto ProjectWorldAxesToSprite(const mat44& world) const -> optional<ModelAxisTips>;
    void CollectAttachPoints(ptr<const ModelInstance> projector, int32_t parent_index, vector<ModelAttachPoint>& points) const;
    auto CalculateSpriteBounds(bool posed, bool live_particles) const -> optional<ModelSpriteBounds>;
    auto CollectActiveAnimationBounds(bool posed) const -> ModelBounds3D;
    auto UnprojectPoint(vec3 win_pos, const mat44& model_matrix, const mat44& proj_matrix, const int32_t viewport[4], vec3& out_pos) const -> bool;
    auto GetSpeed() const -> float32_t;
    auto GetMovementSpeed() const -> float32_t;
    auto GetTime() const -> nanotime;
    auto FindPoseJoint(hstring bone_name) const noexcept -> optional<PoseJointBinding>;
    auto GetPoseJointIndex(ptr<const ModelBone> bone) const -> uint32_t;
    auto GetWorldMatrix(uint32_t joint_index) const -> const mat44&;
    auto GetProceduralJointRotationAngle(uint32_t joint_index) const noexcept -> optional<float32_t>;
    auto FillAnimationProceduralRotations(array<ModelAnimationRuntimePose::ProceduralLocalRotation, ModelAnimationRuntimePose::MAX_PROCEDURAL_ROTATIONS>& procedural_rotations) const -> size_t;
    auto GetSteerJointRotation(const ModelSteerJoint& steer_joint) const noexcept -> quaternion;
    void UpdateSteering(timespan elapsed);
    void ApplyMountIk();
    auto GetMountedBoundsTransform(ptr<const ModelInstance> mounted, const optional<mat44>& root_inverse) const -> mat44;
    auto MakeRootTransformation(ipos32 pos, float32_t scale) const -> mat44;
    void GenerateCombinedMeshes();
    void InvalidateCombinedMeshes() noexcept;
    void CollectActiveCuts(ptr<const ModelInstance> cur, ActiveCuts& cuts) const;
    void FillCombinedMeshes(ptr<ModelInstance> cur, const ActiveCuts& cuts, int32_t anim_layer, const mat44& bind_to_model);
    void ResolveDefaultTexture(ptr<MeshInstance> mesh, size_t slot);
    void CombineMesh(ptr<const ModelInstance> owner, ptr<const MeshInstance> mesh_instance, const ActiveCuts& cuts, int32_t anim_layer, const mat44& bind_to_model);
    auto TryBatchCombinedMesh(ptr<CombinedMesh> combined_mesh, ptr<const MeshInstance> mesh_instance, const_span<SkinBinding> bindings, const vector<Vertex3D>& source_vertices, const vector<vindex_t>& source_indices, bool two_sided) -> bool;
    void PrepareAnimationPose(timespan elapsed, ipos32 pos);
    void EvaluateAnimationPose();
    void FinalizeAnimationPose();
    void EmitAnimationEvents(const ModelAnimationController& controller, int32_t track, int32_t anim_index, timespan previous, bool movement_track, bool movement_layer);
    auto IsSpriteShadowEnabled() const noexcept -> bool;
    auto HasParticlesInTree() const noexcept -> bool;
    [[nodiscard]] auto SetupParticle(ModelParticleSystem& model_particle) -> bool;
    auto TryUpdateParticleCpuSpan(size_t begin, timespan elapsed) -> size_t;
    void InitializePendingParticles();
    void UpdateModelParticle(ModelParticleSystem& model_particle, timespan elapsed);
    void PrepareFramePose(bool advance_animation);
    void FillAnimationTrackInputs(nptr<const ModelAnimationController> controller, bool active, array<vector<uint8_t>, 2>& joint_masks, array<ModelAnimationRuntimePose::TrackInput, 2>& track_inputs) const;
    void SnapshotAnimationWorldMatrices();
    void BuildRestWorldMatrices();
    void DrawCombinedMesh(ptr<CombinedMesh> combined_mesh, bool shadow_disabled, ModelSpritePasses passes);
    void DrawAllParticles();
    void SetAnimData(ModelAnimationData& data, bool clear);
    void ApplyDisabledMeshes(const vector<hstring>& disabled_meshes);
    void RefreshMoveAnimation();
    void RefreshFrameLayout();
    void RefreshConfigurationLayout();

    ptr<ModelManager> _modelMngr;
    isize32 _frameSize {};
    isize32 _layoutDrawSize {};
    irect32 _drawRect {};
    ipos32 _framePivot {};
    isize32 _lightingDrawSize {};
    irect32 _viewRect {};
    bool _fitPreviewRider {};
    optional<ModelBounds3D> _configurationModelBounds {};
    optional<ModelBounds3D> _configurationViewBounds {};
    uint64_t _configurationLayoutRevision {};
    mat44 _frameProj {};
    CritterStateAnim _curStateAnim {};
    CritterActionAnim _curActionAnim {};
    vector<unique_ptr<CombinedMesh>> _combinedMeshes {};
    size_t _actualCombinedMeshesCount {};
    uint64_t _combinedMeshGenerationRevision {};
    bool _clipBelowGround {}; // A cut or sever is active, so flying parts must not draw below the ground
    vector<unique_ptr<MeshInstance>> _allMeshes {};
    vector<bool> _allMeshesDisabled {};
    ptr<ModelInformation> _modelInfo;
    optional<ModelAnimationController> _bodyAnimController {};
    optional<ModelAnimationController> _moveAnimController {};
    unique_nptr<ModelAnimationRuntimePose> _animationRuntimePose {};
    vector<mat44> _worldMatrices {};
    bool _worldPoseReady {};
    array<vector<uint8_t>, 2> _animationBodyJointMasks {};
    array<vector<uint8_t>, 2> _animationMovementJointMasks {};
    // Pose inputs the owner settles before an evaluation and the results the finalize phase still needs. They live
    // on the instance rather than on the stack because the three phases can be separated by a worker batch
    array<ModelAnimationRuntimePose::TrackInput, 2> _poseBodyTracks {};
    array<ModelAnimationRuntimePose::TrackInput, 2> _poseMovementTracks {};
    array<ModelAnimationRuntimePose::ProceduralLocalRotation, ModelAnimationRuntimePose::MAX_PROCEDURAL_ROTATIONS> _poseProceduralRotations {};
    size_t _poseProceduralRotationCount {};
    timespan _poseElapsed {};
    timespan _posePrevTrackPos {};
    int32_t _poseBodyEventTrack {-1};
    int32_t _poseBodyEventAnim {-1};
    int32_t _poseMoveEventTrack {-1};
    int32_t _poseMoveEventAnim {-1};
    timespan _posePrevMoveTrackPos {};
    int32_t _curLayers[MODEL_LAYERS_COUNT] {};
    int32_t _curTrack {};
    nanotime _lastDrawTime {};
    int32_t _spriteQuality {MODEL_SPRITE_LEVEL_FULL};
    int32_t _scheduledQuality {MODEL_SPRITE_LEVEL_FULL};
    optional<bool> _scheduledRefresh {};
    bool _resetDrawTimeOnNextAnimationAdvance {};
    mat44 _matRot {};
    mat44 _matScale {1.0f};
    mat44 _matScaleBase {};
    mat44 _matRotBase {};
    mat44 _matTransBase {};
    float32_t _speedAdjustBase {};
    float32_t _speedAdjustCur {};
    float32_t _speedAdjustLink {};
    bool _shadowDisabled {};
    float32_t _lookDirAngle {};
    float32_t _moveDirAngle {};
    float32_t _targetMoveDirAngle {};
    float32_t _steerAngle {};
    vec3 _groundPos {};
    float32_t _animPosProc {};
    timespan _animPosTime {};
    timespan _animDuration {};
    bool _allowMeshGeneration {};
    vector<ptr<const ModelCutVolumeData>> _allCutVolumes {};
    vector<ptr<const ModelSeverData>> _allSevers {};
    function<void(CritterAnimationContext, int32_t, CritterStateAnim&, CritterActionAnim&, CritterAnimationFlags&, float32_t&, float32_t&)> _animInitCallback {};
    function<void(hstring, hstring)> _animEventCallback {};
    bool _movementEnabled {};
    bool _isMoving {};
    bool _isMovingBack {};
    int32_t _curMovingAnimIndex {-1};
    bool _turnAnimPlaying {};
    bool _playOnceAnimPlaying {};
    int32_t _curMoveTrack {};
    int32_t _movingSpeed {};
    CritterAnimationContext _movingContext {};
    uint32_t _moveAnimationRequest {};
    float32_t _playbackSpeed {1.0f};
    float32_t _normalizedTime {};
    ModelAnimFlags _playbackFlags {};
    CritterAnimationFlags _movementFlags {};
    float32_t _movementNormalizedTime {};
    bool _noRotate {};
    float32_t _deferredLookDirAngle {};
    vector<ModelParticleSystem> _modelParticles {};
    vec3 _moveOffset {};
    bool _forceDraw {};
    bool _frameLayoutDirty {};
    bool _frameLayoutReset {};
    bool _spriteBoundsPoseReady {};

    // Derived animations
    vector<unique_ptr<ModelInstance>> _children {};
    nptr<ModelInstance> _parent {};
    uint32_t _parentJointIndex {std::numeric_limits<uint32_t>::max()};
    mat44 _parentMatrix {};
    vector<ModelPoseJointLink> _linkJoints {};
    ModelAnimationData _animLink {};
    bool _childChecker {};
    bool _mounted {};
    hstring _mountSeat {};
};

FO_END_NAMESPACE

#endif
