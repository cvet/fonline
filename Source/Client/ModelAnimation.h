// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_ENABLE_3D

#include "ModelAnimationData.h"

FO_BEGIN_NAMESPACE

enum class ModelAnimFlags : uint8_t
{
    None = 0x00,
    Init = 0x01,
    Freeze = 0x02,
    PlayOnce = 0x04,
    NoSmooth = 0x08,
    NoRotate = 0x10,
};

// Clip event as one registered animation plays it: hashed identity and the track position that reaches it
struct ModelAnimationPlaybackEvent
{
    hstring Name {};
    hstring Bone {};
    timespan Time {};
};

auto BuildModelAnimationBoundBones(const_span<hstring> canonical_joint_names, const_span<hstring> runtime_joint_names, const_span<uint8_t> canonical_joint_present, string_view context) -> unordered_set<hstring>;
auto ScaleModelAnimationTime(timespan time, float64_t factor) -> timespan;
auto IsModelAnimationTimeReached(timespan previous, timespan current, timespan duration, timespan time, bool looping = true) -> bool;

class ModelAnimationController final
{
public:
    struct TrackState
    {
        bool Enabled {};
        float32_t Speed {};
        float32_t Weight {};
        timespan Position {};
        int32_t ClipIndex {-1};
        bool Reversed {};
        bool Looping {true};
        // Moves with every change of the bones IsTrackBoneEnabled reports; zero is never used
        uint64_t BonesRevision {};
    };

    explicit ModelAnimationController(int32_t track_count);
    ModelAnimationController(const ModelAnimationController&) = delete;
    ModelAnimationController(ModelAnimationController&&) noexcept = default;
    auto operator=(const ModelAnimationController&) = delete;
    auto operator=(ModelAnimationController&&) noexcept = delete;
    ~ModelAnimationController() = default;

    [[nodiscard]] auto GetAnimDuration(int32_t index) const -> timespan;
    [[nodiscard]] auto GetAnimEvents(int32_t index) const -> const_span<ModelAnimationPlaybackEvent>;
    [[nodiscard]] auto GetTrackAnimation(int32_t track) const -> int32_t;
    [[nodiscard]] auto GetTrackEnable(int32_t track) const -> bool;
    [[nodiscard]] auto GetTrackPosition(int32_t track) const -> timespan;
    [[nodiscard]] auto GetTrackSpeed(int32_t track) const -> float32_t;
    [[nodiscard]] auto GetTrackState(int32_t track) const -> TrackState;
    [[nodiscard]] auto IsTrackBoneEnabled(int32_t track, hstring bone_name) const -> bool;
    [[nodiscard]] auto GetAnimationsCount() const -> int32_t;

    auto Copy() const -> ModelAnimationController;
    auto RegisterAnimation(uint32_t clip_index, timespan duration, bool reversed, unordered_set<hstring> bound_bones, vector<ModelAnimationPlaybackEvent> events = {}) -> int32_t;
    void SetTrackAnimation(int32_t track, int32_t anim_index, nptr<const unordered_set<hstring>> allowed_bones);
    void ResetBonesTransition(int32_t skip_track, const vector<hstring>& bone_names);
    void ResetEvents();
    void AddEventEnable(int32_t track, bool enable, timespan start_time);
    void AddEventSpeed(int32_t track, float32_t speed, timespan start_time, timespan smooth_time);
    void AddEventWeight(int32_t track, float32_t weight, timespan start_time, timespan smooth_time);
    void SetTrackEnable(int32_t track, bool enable);
    void SetTrackLooping(int32_t track, bool looping);
    void SetTrackPosition(int32_t track, timespan position);
    void SetTrackSpeed(int32_t track, float32_t speed);
    void AdvanceTimeline(timespan elapsed);

private:
    struct AnimationBinding
    {
        uint32_t ClipIndex {};
        timespan Duration {};
        bool Reversed {};
        unordered_set<hstring> BoundBones {};
        vector<ModelAnimationPlaybackEvent> Events {};
    };

    struct Track
    {
        enum class EventType : uint8_t
        {
            Enable,
            Speed,
            Weight
        };

        struct Event
        {
            EventType Type {};
            float32_t ValueTo {};
            timespan StartTime {};
            timespan SmoothTime {};
            optional<float32_t> ValueFrom {};
        };

        bool Enabled {};
        bool Looping {true};
        float32_t Speed {};
        float32_t Weight {};
        timespan Position {};
        int32_t AnimationIndex {-1};
        optional<unordered_set<hstring>> AllowedBones {};
        unordered_set<hstring> SuppressedBones {};
        uint64_t BonesRevision {1};
        vector<Event> Events {};
    };

    struct TimelineState
    {
        bool Enabled {};
        float32_t Speed {};
        float32_t Weight {};
        timespan Position {};
        vector<Track::Event> Events {};
    };

    void ApplyTrackEvents(TimelineState& track, timespan time);

    shared_ptr<vector<AnimationBinding>> _animationBindings {};
    vector<Track> _tracks {};
    timespan _eventsTime {};
};

FO_DECLARE_EXCEPTION(ModelAnimationRuntimeException);

struct ModelAnimationRuntimeJoint
{
    string Name {};
    int32_t ParentIndex {-1};
    mat44 RestLocalTransform {1.0f};
};

struct ModelAnimationRuntimeBinding
{
    int32_t StateAnim {};
    int32_t ActionAnim {};
    uint32_t ClipIndex {};
    bool Reversed {};
};

struct ModelAnimationRuntimeTransform
{
    vec3 Translation {};
    quaternion Rotation {1.0f, 0.0f, 0.0f, 0.0f};
    vec3 Scale {1.0f, 1.0f, 1.0f};
};

struct ModelPoseJoint
{
    int32_t ParentIndex {-1};
    mat44 RestLocalTransform {1.0f};
};

struct ModelPoseJointLink
{
    uint32_t ParentJointIndex {};
    uint32_t ChildJointIndex {};
};

class ModelAnimationRuntimeClip final
{
    friend class ModelAnimationRuntimeAccess;
    friend class safe_alloc;

public:
    ModelAnimationRuntimeClip() = delete;
    ModelAnimationRuntimeClip(const ModelAnimationRuntimeClip&) = delete;
    ModelAnimationRuntimeClip(ModelAnimationRuntimeClip&&) noexcept;
    auto operator=(const ModelAnimationRuntimeClip&) = delete;
    auto operator=(ModelAnimationRuntimeClip&&) noexcept = delete;
    ~ModelAnimationRuntimeClip();

    [[nodiscard]] auto GetSourceFile() const noexcept -> string_view;
    [[nodiscard]] auto GetClipName() const noexcept -> string_view;
    [[nodiscard]] auto GetSourceSignature() const noexcept -> uint64_t;
    [[nodiscard]] auto GetDuration() const noexcept -> float32_t;
    [[nodiscard]] auto GetJointPresence() const noexcept -> const_span<uint8_t>;
    [[nodiscard]] auto GetEvents() const noexcept -> const_span<ModelAnimationEvent>;

private:
    class Impl;
    explicit ModelAnimationRuntimeClip(unique_ptr<Impl> impl);

    unique_ptr<Impl> _impl;
};

class ModelAnimationRuntimeRig final
{
    friend class ModelAnimationRuntimeAccess;
    friend class safe_alloc;

public:
    ModelAnimationRuntimeRig() = delete;
    ModelAnimationRuntimeRig(const ModelAnimationRuntimeRig&) = delete;
    ModelAnimationRuntimeRig(ModelAnimationRuntimeRig&&) noexcept;
    auto operator=(const ModelAnimationRuntimeRig&) = delete;
    auto operator=(ModelAnimationRuntimeRig&&) noexcept = delete;
    ~ModelAnimationRuntimeRig();

    [[nodiscard]] auto GetRigSignature() const noexcept -> uint64_t;
    [[nodiscard]] auto GetCacheSignature() const noexcept -> uint64_t;
    [[nodiscard]] auto GetJointCount() const noexcept -> size_t;
    [[nodiscard]] auto GetJointName(size_t index) const -> string_view;
    [[nodiscard]] auto GetJointParentIndex(size_t index) const -> int32_t;
    [[nodiscard]] auto GetBaseJointMapping() const noexcept -> const_span<uint32_t>;
    [[nodiscard]] auto GetBaseJointPresence() const noexcept -> const_span<uint8_t>;
    [[nodiscard]] auto GetClipCount() const noexcept -> size_t;
    [[nodiscard]] auto GetClip(size_t index) const -> const ModelAnimationRuntimeClip&;
    [[nodiscard]] auto FindClip(string_view source_file, string_view clip_name) const noexcept -> nptr<const ModelAnimationRuntimeClip>;
    [[nodiscard]] auto GetBindings() const noexcept -> const_span<ModelAnimationRuntimeBinding>;
    [[nodiscard]] auto FindBinding(int32_t state_anim, int32_t action_anim) const noexcept -> nptr<const ModelAnimationRuntimeBinding>;

private:
    class Impl;
    explicit ModelAnimationRuntimeRig(unique_ptr<Impl> impl);

    unique_ptr<Impl> _impl;
};

class ModelAnimationRuntimePose final
{
public:
    static constexpr size_t MAX_PROCEDURAL_ROTATIONS {8};

    struct TrackInput
    {
        int32_t ClipIndex {-1};
        bool Enabled {};
        bool Reversed {};
        float64_t Position {};
        float32_t Weight {};
        const_span<uint8_t> JointMask {};
        bool Looping {true};
    };

    // A parent-space rotation turns the joint with its offset about the parent origin; a joint-space one spins
    // the joint about its own axes and keeps its position
    struct ProceduralLocalRotation
    {
        size_t JointIndex {};
        quaternion Rotation {1.0f, 0.0f, 0.0f, 0.0f};
        bool JointSpace {};
    };

    struct TwoBoneIkChain
    {
        size_t StartJoint {};
        size_t MidJoint {};
        size_t EndJoint {};
    };

    ModelAnimationRuntimePose() = delete;
    explicit ModelAnimationRuntimePose(ptr<const ModelAnimationRuntimeRig> rig);
    ModelAnimationRuntimePose(const ModelAnimationRuntimePose&) = delete;
    ModelAnimationRuntimePose(ModelAnimationRuntimePose&&) noexcept = delete;
    auto operator=(const ModelAnimationRuntimePose&) = delete;
    auto operator=(ModelAnimationRuntimePose&&) noexcept = delete;
    ~ModelAnimationRuntimePose();

    [[nodiscard]] auto GetJointCount() const noexcept -> size_t;
    [[nodiscard]] auto GetBodyLocalTransform(size_t joint_index) const -> ModelAnimationRuntimeTransform;
    [[nodiscard]] auto GetFinalLocalTransform(size_t joint_index) const -> ModelAnimationRuntimeTransform;
    [[nodiscard]] auto GetWorldMatrices() const noexcept -> const_span<mat44>;

    void BuildModelMatrices(const mat44& root_matrix);
    void Evaluate(const array<TrackInput, 2>& body_tracks, const array<TrackInput, 2>& movement_tracks, const mat44& root_matrix, const_span<ProceduralLocalRotation> procedural_rotations = {});
    // Bends the chain so its end joint origin reaches the world-space target, keeping the bend plane of the evaluated pose; returns whether the target was in reach
    auto SolveTwoBoneIk(const TwoBoneIkChain& chain, vec3 target) -> bool;
    void OverrideWorldMatrix(size_t joint_index, const mat44& world_matrix);

private:
    class Impl;
    void ResetLocalsToRestPose();

    unique_ptr<Impl> _impl;
};

auto LoadModelAnimationRuntimeRig(const_span<uint8_t> data, string_view model_description, string_view base_model, bool nearest_sampling) -> unique_ptr<ModelAnimationRuntimeRig>;
void ValidateModelAnimationRuntimeBaseJoints(const ModelAnimationRuntimeRig& rig, const_span<ModelAnimationRuntimeJoint> source_joints, string_view context);
auto ResolveModelAnimationRuntimeCanonicalJoints(const ModelAnimationRuntimeRig& rig, const_span<ModelAnimationRuntimeJoint> hierarchy_joints, string_view context) -> vector<uint32_t>;
auto BuildModelPoseJointNameIndex(const_span<hstring> runtime_names, string_view context) -> unordered_map<hstring, uint32_t>;
auto ResolveModelPoseJointLinks(const unordered_map<hstring, uint32_t>& parent_joint_indexes, const_span<hstring> child_runtime_names) -> vector<ModelPoseJointLink>;
void BuildModelRestWorldMatrices(const_span<ModelPoseJoint> joints, const mat44& root_matrix, span<mat44> world_matrices);

FO_END_NAMESPACE

#endif
