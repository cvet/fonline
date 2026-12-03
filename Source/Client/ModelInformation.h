// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_ENABLE_3D

#include "ModelAnimation.h"
#include "ModelBounds.h"

FO_BEGIN_NAMESPACE

struct ModelCutData
{
    struct Shape
    {
        mat44 GlobalTransformationMatrix {};
        bool IsSphere {};
        float32_t SphereRadius {};
        vec3 BBoxMin {};
        vec3 BBoxMax {};
    };

    vector<Shape> Shapes {};
    vector<int32_t> Layers {};
    hstring UnskinBone1 {};
    hstring UnskinBone2 {};
    Shape UnskinShape {};
    bool RevertUnskinShape {};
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
    vector<ptr<ModelCutData>> CutInfo {};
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

struct ModelSteerJoint
{
    uint32_t JointIndex {};
    vec3 Axis {};
    float32_t MaxAngle {};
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
    [[nodiscard]] auto GetSteerJoints() const noexcept -> const_span<ModelSteerJoint> { return _steerJoints; }

private:
    struct BakedModelDescriptionCutInfo
    {
        string FileName {};
        vector<int32_t> Layers {};
        vector<string> Shapes {};
        string UnskinBone1 {};
        string UnskinBone2 {};
        string UnskinShape {};
        bool RevertUnskinShape {};
    };

    struct BakedModelDescriptionLink
    {
        ModelAnimationData Data {};
        vector<BakedModelDescriptionCutInfo> CutInfo {};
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
        vector<tuple<string, vec3, float32_t>> SteerBones {}; // Bone, axis, max angle
    };

    auto Load(string_view name) -> bool;
    auto LoadBaked(string_view name, data_reader& reader) -> bool;
    auto ReadBakedModelDescriptionLink(data_reader& reader, string_view context) const -> BakedModelDescriptionLink;
    auto ReadBakedModelDescriptionCutInfo(data_reader& reader) const -> BakedModelDescriptionCutInfo;
    auto ReadBakedModelDescriptionAnimationEntry(data_reader& reader) const -> BakedModelDescriptionAnimationEntry;
    auto ReadBakedModelDescriptionAnimLayerValue(data_reader& reader) const -> BakedModelDescriptionAnimLayerValue;
    auto ReadBakedModelDescriptionMounting(data_reader& reader, string_view context) const -> BakedModelDescriptionMounting;
    void ResolveMounting(const BakedModelDescriptionMounting& mounting, const ModelAnimationRuntimeRig& rig);

    void IndexDirectPoseJoints();
    void IndexAnimationPoseJoints(const ModelAnimationRuntimeRig& rig);
    void IndexPoseJointLookups();
    auto CalculateHierarchyBounds() const -> optional<ModelBounds3D>;
    auto CreateCutShape(ptr<const MeshData> mesh) const -> ModelCutData::Shape;
    auto GetAnimationIndex(CritterStateAnim& state_anim, CritterActionAnim& action_anim, nptr<float32_t> speed) -> int32_t;
    auto GetAnimationIndexEx(CritterStateAnim state_anim, CritterActionAnim action_anim, nptr<float32_t> speed) const -> int32_t;
    auto CreateInstance() -> unique_ptr<ModelInstance>;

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
    optional<uint32_t> _bodyRotationJointIndex {};
    optional<uint32_t> _headRotationJointIndex {};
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
    vector<unique_ptr<ModelCutData>> _cutData {};
    bool _shadowDisabled {};
    bool _disableBackwardAnim {};
    hstring _rotationBone {};
    unordered_map<hstring, ModelIkChainInfo> _ikChains {};
    unordered_map<hstring, ModelSeatInfo> _seats {};
    vector<ModelSteerJoint> _steerJoints {};
};

FO_END_NAMESPACE

#endif
