// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_ENABLE_3D

#include "ModelAnimation.h"
#include "ModelAnimationData.h"
#include "ModelBounds.h"

FO_BEGIN_NAMESPACE

// One baked cut primitive; ModelToUnit maps the base model bind space into the unit sphere or the -1..1 cube
struct ModelCutShape
{
    ModelCutShapeKind Kind {};
    mat44 ModelToUnit {};
};

struct ModelCutVolumeData
{
    vector<int32_t> Layers {};
    vector<ModelCutShape> Shapes {};
};

struct ModelSeverData
{
    vector<int32_t> Layers {};
    hstring Bone {};
    unordered_set<hstring> SubtreeBones {}; // The severed bone and every descendant in the declaring hierarchy
};

struct ModelAnimationData
{
    uint32_t Id {};
    int32_t Layer {};
    int32_t LayerValue {};
    hstring LinkBone {};
    string ChildName {};
    bool IsParticles {};
    float32_t RotX {};
    float32_t RotY {};
    float32_t RotZ {};
    float32_t MoveX {};
    float32_t MoveY {};
    float32_t MoveZ {};
    float32_t ScaleX {};
    float32_t ScaleY {};
    float32_t ScaleZ {};
    float32_t SpeedAjust {};
    vector<int32_t> DisabledLayer {};
    vector<hstring> DisabledMesh {};
    vector<tuple<string, hstring, int32_t>> TextureInfo {}; // Name, mesh, slot
    vector<tuple<string, hstring>> EffectInfo {}; // Name, mesh
    vector<ptr<const ModelCutVolumeData>> CutVolumes {};
    vector<ptr<const ModelSeverData>> Severs {};
    optional<ModelBounds3D> Bounds {};
    vector<optional<ModelBounds3D>> ClipBounds {}; // Indexed by animation clip, empty entries fall back to Bounds
};

// Two-bone limb of a mounted model that a seat may pull to its targets
struct ModelIkChainInfo
{
    uint32_t StartJoint {};
    uint32_t MidJoint {};
    uint32_t EndJoint {};
};

struct ModelSeatIkTarget
{
    hstring ChainName {};
    uint32_t TargetJoint {};
};

struct ModelSeatInfo
{
    uint32_t SeatJoint {};
    vector<ModelSeatIkTarget> IkTargets {};
};

// Takes a share of the angle between the look and the movement direction, about the X axis of its parent joint
struct ModelRotationJoint
{
    uint32_t JointIndex {};
    float32_t Share {};
};

// Turned by scripts about its own axis on top of the playing clip
struct ModelDrivenJoint
{
    uint32_t JointIndex {};
    vec3 Axis {};
    float32_t MaxAngle {}; // Degrees
};

struct MeshData;
struct ModelBone;
class ModelHierarchy;
class ModelInstance;
class ModelManager;

class ModelInformation final
{
    friend class ModelManager;
    friend class ModelInstance;
    friend class ModelHierarchy;

public:
    ModelInformation() = delete;
    explicit ModelInformation(ptr<ModelManager> model_mngr);
    ModelInformation(const ModelInformation&) = delete;
    ModelInformation(ModelInformation&&) noexcept;
    auto operator=(const ModelInformation&) = delete;
    auto operator=(ModelInformation&&) noexcept = delete;
    ~ModelInformation();

    [[nodiscard]] auto GetAvailableAnimations() const -> vector<pair<CritterStateAnim, CritterActionAnim>>;
    [[nodiscard]] auto GetRootBone() const -> ptr<const ModelBone>;
    [[nodiscard]] auto FindSeat(hstring seat_bone) const noexcept -> nptr<const ModelSeatInfo>;
    [[nodiscard]] auto FindIkChain(hstring chain_name) const noexcept -> nptr<const ModelIkChainInfo>;

private:
    struct BakedModelDescriptionSever
    {
        vector<int32_t> Layers {};
        string Bone {};
    };

    struct BakedModelDescriptionLink
    {
        ModelAnimationData Data {};
        vector<ModelCutVolumeData> CutVolumes {};
        vector<BakedModelDescriptionSever> Severs {};
        vector<tuple<int32_t, int32_t, ModelBounds3D>> AnimationBounds {};
    };

    struct BakedModelDescriptionAnimationEntry
    {
        int32_t StateAnim {};
        int32_t ActionAnim {};
        string FileName {};
        string Name {};
    };

    struct BakedModelDescriptionAnimLayerValue
    {
        int32_t StateAnim {};
        int32_t ActionAnim {};
        int32_t Layer {};
        int32_t LayerValue {};
    };

    struct BakedModelDescriptionMounting
    {
        vector<array<string, 4>> IkChains {}; // Name, start, mid, end
        vector<string> Seats {};
        vector<array<string, 3>> SeatIks {}; // Seat, chain, target
    };

    struct BakedModelDescriptionProceduralBones
    {
        vector<pair<string, float32_t>> RotationBones {}; // Bone, share
        vector<tuple<string, vec3, float32_t>> DrivenBones {}; // Bone, axis, max angle
    };

    auto Load(string_view name) -> bool;
    auto LoadBaked(string_view name, data_reader& reader) -> bool;
    auto ReadBakedModelDescriptionLink(data_reader& reader, string_view context) const -> BakedModelDescriptionLink;
    auto ReadBakedModelDescriptionCutVolume(data_reader& reader, string_view context) const -> ModelCutVolumeData;
    auto ReadBakedModelDescriptionSever(data_reader& reader, string_view context) const -> BakedModelDescriptionSever;
    auto ReadBakedModelDescriptionAnimationEntry(data_reader& reader) const -> BakedModelDescriptionAnimationEntry;
    auto ReadBakedModelDescriptionAnimLayerValue(data_reader& reader) const -> BakedModelDescriptionAnimLayerValue;
    auto ReadBakedModelDescriptionMounting(data_reader& reader, string_view context) const -> BakedModelDescriptionMounting;
    auto ReadBakedModelDescriptionProceduralBones(data_reader& reader, string_view context) const -> BakedModelDescriptionProceduralBones;
    auto ResolvePoseJoint(string_view bone_name, string_view token) const -> uint32_t;
    void ResolveMounting(const BakedModelDescriptionMounting& mounting, const ModelAnimationRuntimeRig& rig);
    void ResolveProceduralBones(const BakedModelDescriptionProceduralBones& bones, const ModelAnimationRuntimeRig& rig);

    void IndexDirectPoseJoints();
    void IndexAnimationPoseJoints(const ModelAnimationRuntimeRig& rig);
    void IndexPoseJointLookups();
    auto CalculateHierarchyBounds() const -> optional<ModelBounds3D>;
    auto GetAnimationIndex(CritterStateAnim& state_anim, CritterActionAnim& action_anim, nptr<float32_t> speed) -> int32_t;
    auto GetAnimationIndexEx(CritterStateAnim state_anim, CritterActionAnim action_anim, nptr<float32_t> speed) const -> int32_t;
    auto CreateInstance() -> shared_ptr<ModelInstance>;

    ptr<ModelManager> _modelMngr;
    string _fileName {};
    string _pathName {};
    nptr<ModelHierarchy> _hierarchy {};
    optional<ModelAnimationController> _animController {};
    unique_nptr<ModelAnimationRuntimeRig> _animationRuntimeRig {};
    vector<nptr<const ModelBone>> _poseBones {}; // Physical base bones; null for animation-contributed canonical joints
    vector<hstring> _poseJointCanonicalNames {}; // Immutable canonical source identity
    vector<hstring> _poseJointRuntimeNames {}; // Exact legacy lookup identity; the base root uses its file alias
    unordered_map<hstring, uint32_t> _poseJointIndexes {};
    unordered_map<ptr<const ModelBone>, uint32_t> _poseBoneJointIndexes {};
    vector<ModelPoseJoint> _restPoseJoints {};
    unordered_map<CritterStateAnim, CritterStateAnim> _stateAnimEquals {};
    unordered_map<CritterActionAnim, CritterActionAnim> _actionAnimEquals {};
    unordered_map<pair<CritterStateAnim, CritterActionAnim>, int32_t> _animIndexes {};
    vector<optional<ModelBounds3D>> _animationBounds {};
    ModelBounds3D _modelBounds {};
    ModelBounds3D _viewBounds {};
    unordered_map<pair<CritterStateAnim, CritterActionAnim>, float32_t> _animSpeed {};
    unordered_map<pair<CritterStateAnim, CritterActionAnim>, vector<pair<int32_t, int32_t>>> _animLayerValues {};
    unordered_set<hstring> _fastTransitionBones {};
    ModelAnimationData _animDataDefault {};
    vector<ModelAnimationData> _animData {};
    vector<unique_ptr<ModelCutVolumeData>> _cutVolumes {};
    vector<unique_ptr<ModelSeverData>> _severs {};
    bool _shadowDisabled {};
    bool _disableBackwardAnim {};
    unordered_map<hstring, ModelIkChainInfo> _ikChains {};
    unordered_map<hstring, ModelSeatInfo> _seats {};
    vector<ModelRotationJoint> _rotationJoints {};
    unordered_set<hstring> _movementBones {}; // Runtime names of the joints that no rotation joint carries
    vector<ModelDrivenJoint> _drivenJoints {};
};

FO_END_NAMESPACE

#endif
