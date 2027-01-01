// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ModelInformation.h"

#if FO_ENABLE_3D

#include "Application.h"
#include "EngineBase.h"
#include "ModelAnimation.h"
#include "ModelAnimationData.h"
#include "ModelBakedData.h"
#include "ModelHierarchy.h"
#include "ModelInstance.h"
#include "ModelManager.h"
#include "ModelMeshData.h"
#include "ResourceDefaults.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

static constexpr size_t BAKED_STRING_MIN_SIZE {sizeof(uint32_t)};
static constexpr size_t BAKED_MODEL_DESCRIPTION_LINK_MIN_SIZE {2 * sizeof(int32_t) + 2 * BAKED_STRING_MIN_SIZE + 2 * sizeof(uint8_t) + 10 * sizeof(float32_t) + 6 * sizeof(uint32_t)};
static constexpr size_t BAKED_MODEL_DESCRIPTION_CUT_VOLUME_MIN_SIZE {2 * sizeof(uint32_t)};
static constexpr size_t BAKED_MODEL_DESCRIPTION_CUT_SHAPE_SIZE {sizeof(uint8_t) + sizeof(mat44)};
static constexpr size_t BAKED_MODEL_DESCRIPTION_SEVER_MIN_SIZE {BAKED_STRING_MIN_SIZE + sizeof(uint32_t)};
static constexpr size_t BAKED_MODEL_DESCRIPTION_ANIM_ENTRY_MIN_SIZE {2 * sizeof(int32_t) + 2 * BAKED_STRING_MIN_SIZE};
static constexpr size_t BAKED_MODEL_LINK_ANIMATION_BOUNDS_SIZE {2 * sizeof(int32_t) + 6 * sizeof(float32_t)};

static void CollectModelSubtreeBoneNames(ptr<const ModelBone> bone, unordered_set<hstring>& names);

ModelInformation::ModelInformation(ptr<ModelManager> model_mngr) :
    _modelMngr {model_mngr}
{
}

ModelInformation::ModelInformation(ModelInformation&&) noexcept = default;
ModelInformation::~ModelInformation() = default;

auto ModelInformation::Load(string_view name) -> bool
{
    FO_TRACE_ZONE(Model);

    string ext {static_cast<string&&>(strex(name).get_file_extension())};

    if (ext.empty()) {
        return false;
    }

    // Load fonline 3d file
    if (ext == ResourceExtensions::Fo3d) {
        // Load main fo3d file
        auto fo3d {_modelMngr->_resources->ReadFile(name)};

        if (!fo3d) {
            return false;
        }

        data_reader reader {fo3d.GetDataSpan()};

        try {
            bool loaded {LoadBaked(name, reader)};
            FO_VERIFY_AND_THROW(loaded, "Failed to load baked 3D asset");
        }
        catch (const DataReadingException& ex) {
            throw DataReadingException("Invalid baked model description", name, ex.what());
        }

        return true;
    }

    // Load just model
    auto hierarchy {_modelMngr->GetHierarchy(name)};

    if (!hierarchy) {
        return false;
    }

    // Create animation
    _fileName = name;
    _hierarchy = hierarchy;
    IndexDirectPoseJoints();

    optional<ModelBounds3D> hierarchy_bounds {CalculateHierarchyBounds()};
    FO_VERIFY_AND_THROW(hierarchy_bounds, "Direct model hierarchy has no valid drawable bounds", name);
    _modelBounds = *hierarchy_bounds;
    _viewBounds = *hierarchy_bounds;

    return true;
}

auto ModelInformation::LoadBaked(string_view name, data_reader& reader) -> bool
{
    FO_TRACE_ZONE(Model);

    const_span<uint8_t> magic {reader.read_bytes(MODEL_DESCRIPTION_MAGIC.size())};
    FO_VERIFY_AND_THROW(std::equal(magic.begin(), magic.end(), MODEL_DESCRIPTION_MAGIC.begin()), "Invalid baked model description magic", name);
    uint16_t schema {reader.read<uint16_t>()};
    uint16_t flags {reader.read<uint16_t>()};
    FO_VERIFY_AND_THROW(schema == MODEL_DESCRIPTION_SCHEMA_VERSION, "Unsupported baked model description schema", name, schema, MODEL_DESCRIPTION_SCHEMA_VERSION);
    FO_VERIFY_AND_THROW((flags & ~MODEL_DESCRIPTION_SUPPORTED_FLAGS) == 0, "Baked model description contains unsupported flags", name, flags);

    string model {reader.read_string()};
    bool disable_animation_interpolation {reader.read<uint8_t>() != 0};
    _disableBackwardAnim = reader.read<uint8_t>() != 0;
    _shadowDisabled = reader.read<uint8_t>() != 0;

    int32_t draw_width {reader.read<int32_t>()};
    int32_t draw_height {reader.read<int32_t>()};
    int32_t view_width {reader.read<int32_t>()};
    int32_t view_height {reader.read<int32_t>()};

    FO_VERIFY_AND_THROW(draw_width == 0 && draw_height == 0 && view_width == 0 && view_height == 0, "Baked model description contains obsolete explicit sprite dimensions", name, draw_width, draw_height, view_width, view_height);

    BakedModelDescriptionLink default_link {ReadBakedModelDescriptionLink(reader, name)};

    uint32_t links_count {reader.read<uint32_t>()};
    VerifyModelBakedCountFitsData(reader, links_count, BAKED_MODEL_DESCRIPTION_LINK_MIN_SIZE, "links", name);
    vector<BakedModelDescriptionLink> links {};
    links.reserve(links_count);

    for (uint32_t i {0}; i < links_count; i++) {
        BakedModelDescriptionLink link {ReadBakedModelDescriptionLink(reader, name)};
        FO_VERIFY_AND_THROW(link.Data.Layer >= 0 && link.Data.Layer < numeric_cast<int32_t>(MODEL_LAYERS_COUNT), "Baked model description contains a model link layer out of range", link.Data.Layer, name);
        FO_VERIFY_AND_THROW(link.Data.LayerValue != 0, "Baked model description contains a model link with zero layer value", name);
        links.emplace_back(std::move(link));
    }

    uint32_t anim_entries_count {reader.read<uint32_t>()};
    VerifyModelBakedCountFitsData(reader, anim_entries_count, BAKED_MODEL_DESCRIPTION_ANIM_ENTRY_MIN_SIZE, "animation entries", name);
    vector<BakedModelDescriptionAnimationEntry> anim_entries {};
    anim_entries.reserve(anim_entries_count);

    for (uint32_t i {0}; i < anim_entries_count; i++) {
        anim_entries.emplace_back(ReadBakedModelDescriptionAnimationEntry(reader));
    }

    uint32_t anim_speed_count {reader.read<uint32_t>()};
    VerifyModelBakedCountFitsData(reader, anim_speed_count, 2 * sizeof(int32_t) + sizeof(float32_t), "animation speeds", name);

    for (uint32_t i {0}; i < anim_speed_count; i++) {
        int32_t state_anim {reader.read<int32_t>()};
        int32_t action_anim {reader.read<int32_t>()};
        float32_t speed {reader.read<float32_t>()};
        FO_VERIFY_AND_THROW(speed > 0.0f, "Baked model description contains a non-positive animation speed", state_anim, action_anim, name, speed);
        _animSpeed.emplace(std::make_pair(static_cast<CritterStateAnim>(state_anim), static_cast<CritterActionAnim>(action_anim)), speed);
    }

    uint32_t anim_layer_values_count {reader.read<uint32_t>()};
    VerifyModelBakedCountFitsData(reader, anim_layer_values_count, 4 * sizeof(int32_t), "animation layer values", name);

    for (uint32_t i {0}; i < anim_layer_values_count; i++) {
        BakedModelDescriptionAnimLayerValue value {ReadBakedModelDescriptionAnimLayerValue(reader)};
        auto index {std::make_pair(static_cast<CritterStateAnim>(value.StateAnim), static_cast<CritterActionAnim>(value.ActionAnim))};
        FO_VERIFY_AND_THROW(value.Layer >= 0 && value.Layer < numeric_cast<int32_t>(MODEL_LAYERS_COUNT), "Baked model description contains an animation layer out of range", value.Layer, name);

        if (_animLayerValues.count(index) == 0) {
            _animLayerValues.emplace(index, vector<pair<int32_t, int32_t>>());
        }

        _animLayerValues[index].emplace_back(value.Layer, value.LayerValue);
    }

    uint32_t fast_transition_bones_count {reader.read<uint32_t>()};
    VerifyModelBakedCountFitsData(reader, fast_transition_bones_count, BAKED_STRING_MIN_SIZE, "fast-transition bones", name);

    for (uint32_t i {0}; i < fast_transition_bones_count; i++) {
        string bone_name {reader.read_string()};
        _fastTransitionBones.insert(_modelMngr->GetBoneHashedString(bone_name));
    }

    uint32_t state_anim_equals_count {reader.read<uint32_t>()};
    VerifyModelBakedCountFitsData(reader, state_anim_equals_count, 2 * sizeof(int32_t), "state-animation aliases", name);

    for (uint32_t i {0}; i < state_anim_equals_count; i++) {
        int32_t from {reader.read<int32_t>()};
        int32_t to {reader.read<int32_t>()};
        _stateAnimEquals.emplace(static_cast<CritterStateAnim>(from), static_cast<CritterStateAnim>(to));
    }

    uint32_t action_anim_equals_count {reader.read<uint32_t>()};
    VerifyModelBakedCountFitsData(reader, action_anim_equals_count, 2 * sizeof(int32_t), "action-animation aliases", name);

    for (uint32_t i {0}; i < action_anim_equals_count; i++) {
        int32_t from {reader.read<int32_t>()};
        int32_t to {reader.read<int32_t>()};
        _actionAnimEquals.emplace(static_cast<CritterActionAnim>(from), static_cast<CritterActionAnim>(to));
    }

    BakedModelDescriptionMounting mounting {ReadBakedModelDescriptionMounting(reader, name)};
    BakedModelDescriptionProceduralBones procedural_bones {ReadBakedModelDescriptionProceduralBones(reader, name)};

    uint64_t animation_rig_data_size {reader.read<uint64_t>()};
    FO_VERIFY_AND_THROW(animation_rig_data_size != 0 && animation_rig_data_size <= std::numeric_limits<size_t>::max(), "Baked model description contains invalid animation rig-data size", name, animation_rig_data_size);
    VerifyModelBakedCountFitsData(reader, static_cast<size_t>(animation_rig_data_size), sizeof(uint8_t), "animation rig data", name);
    unique_ptr<ModelAnimationRuntimeRig> animation_runtime_rig {LoadModelAnimationRuntimeRig(reader.read_bytes(static_cast<size_t>(animation_rig_data_size)), name, model, disable_animation_interpolation)};

    reader.verify_end();

    FO_VERIFY_AND_THROW(!model.empty(), "Baked model description has no Model section", name);

    auto hierarchy {_modelMngr->GetHierarchy(model)};
    FO_VERIFY_AND_THROW(hierarchy, "Model hierarchy was not found for a baked model description", model, name);
    FO_VERIFY_AND_THROW(!hierarchy->_allDrawBones.empty(), "Model hierarchy has no drawable meshes for a baked model description", model, name);

    _fileName = name;
    _hierarchy = hierarchy;
    IndexAnimationPoseJoints(*animation_runtime_rig);
    ResolveMounting(mounting, *animation_runtime_rig);
    ResolveProceduralBones(procedural_bones, *animation_runtime_rig);

    auto anim_info {_modelMngr->_engineMetadata->GetAnimationInfo(_modelMngr->_engineMetadata->Hashes.to_hashed_string(name))};
    FO_VERIFY_AND_THROW(anim_info && anim_info->Model, "Baked model animation information was not found", name);
    _modelBounds = anim_info->Model->ModelBounds;
    _viewBounds = anim_info->Model->ViewBounds;
    FO_VERIFY_AND_THROW(IsValidModelBounds(_modelBounds) && IsValidModelBounds(_viewBounds), "Baked model contains invalid model or view bounds", name);
    _animationBounds.resize(animation_runtime_rig->GetClipCount());

    for (const hstring& bone_name : _fastTransitionBones) {
        FO_VERIFY_AND_THROW(FindModelBone(_hierarchy->_rootBone, bone_name), "Fast transition bone was not found in a baked model description", bone_name, name);
    }

    // Cut volumes arrive baked; a sever resolves its subtree against this description's own skeleton
    auto append_cuts {[this](ModelAnimationData& data, BakedModelDescriptionLink& link) {
        for (ModelCutVolumeData& volume : link.CutVolumes) {
            auto volume_holder {safe_alloc::make_unique<ModelCutVolumeData>(std::move(volume))};
            data.CutVolumes.emplace_back(volume_holder);
            _cutVolumes.emplace_back(std::move(volume_holder));
        }

        for (const BakedModelDescriptionSever& raw_sever : link.Severs) {
            hstring bone_name {_modelMngr->GetBoneHashedString(raw_sever.Bone)};
            nptr<const ModelBone> bone {FindModelBone(_hierarchy->_rootBone, bone_name)};
            FO_VERIFY_AND_THROW(bone, "Sever bone was not found in the model hierarchy", raw_sever.Bone, _fileName);

            auto sever_holder {safe_alloc::make_unique<ModelSeverData>()};
            sever_holder->Layers = raw_sever.Layers;
            sever_holder->Bone = bone_name;
            CollectModelSubtreeBoneNames(bone, sever_holder->SubtreeBones);
            data.Severs.emplace_back(sever_holder);
            _severs.emplace_back(std::move(sever_holder));
        }
    }};

    _animDataDefault = std::move(default_link.Data);

    append_cuts(_animDataDefault, default_link);

    _animData.reserve(links.size());

    for (BakedModelDescriptionLink& link : links) {
        link.Data.Id = ++_modelMngr->_linkId;

        append_cuts(link.Data, link);

        // Attachment boxes arrive keyed by state/action and are re-keyed to the clip index the runtime asks with,
        // the same way the model's own animation bounds are, so a pose can claim its own box instead of the union
        if (!link.AnimationBounds.empty()) {
            link.Data.ClipBounds.resize(_animationBounds.size());

            for (const auto& [state_anim, action_anim, clip_bounds] : link.AnimationBounds) {
                nptr<const ModelAnimationRuntimeBinding> binding {animation_runtime_rig->FindBinding(state_anim, action_anim)};

                // Skipping an unresolved entry would silently restore the whole-animation envelope this indexing
                // exists to avoid, so a baker/rig divergence is reported like the model's own bounds report it
                FO_VERIFY_AND_THROW(binding, "Model link animation bounds name an animation the runtime rig has no binding for", name, link.Data.ChildName, state_anim, action_anim);
                FO_VERIFY_AND_THROW(numeric_cast<size_t>(binding->ClipIndex) < link.Data.ClipBounds.size(), "Model link animation clip index is outside the bounds table", name, link.Data.ChildName, binding->ClipIndex, link.Data.ClipBounds.size());
                bool bounds_included {IncludeModelBounds(link.Data.ClipBounds[numeric_cast<size_t>(binding->ClipIndex)], clip_bounds)};
                FO_VERIFY_AND_THROW(bounds_included, "Model link animation bounds are invalid", name, link.Data.ChildName, state_anim, action_anim);
            }
        }

        _animData.emplace_back(std::move(link.Data));
    }

    for (size_t link_index {0}; link_index < _animData.size(); link_index++) {
        const ModelAnimationData& link {_animData[link_index]};

        if (!link.ChildName.empty() && !link.IsParticles) {
            FO_VERIFY_AND_THROW(link.Bounds, "Baked model geometry link has no bounds", name, link_index, link.ChildName);
        }
    }

    if (!anim_entries.empty()) {
        _animController.emplace(2);
    }

    set<pair<int32_t, int32_t>> expected_runtime_bindings {};

    for (const BakedModelDescriptionAnimationEntry& anim_entry : anim_entries) {
        pair<int32_t, int32_t> anim_pair {anim_entry.StateAnim, anim_entry.ActionAnim};

        if (!expected_runtime_bindings.emplace(anim_pair).second) {
            continue;
        }

        auto binding {animation_runtime_rig->FindBinding(anim_entry.StateAnim, anim_entry.ActionAnim)};
        FO_VERIFY_AND_THROW(binding, "Animation runtime rig is missing a baked animation binding", name, anim_entry.StateAnim, anim_entry.ActionAnim);
        FO_VERIFY_AND_THROW(binding->Reversed == anim_entry.Name.starts_with('~'), "Animation runtime rig binding has a reverse flag mismatch", name, anim_entry.StateAnim, anim_entry.ActionAnim, anim_entry.Name);

        auto bounds_it {anim_info->Model->AnimationBounds.find({static_cast<CritterStateAnim>(anim_entry.StateAnim), static_cast<CritterActionAnim>(anim_entry.ActionAnim)})};
        FO_VERIFY_AND_THROW(bounds_it != anim_info->Model->AnimationBounds.end(), "Animation bounds are missing for a baked model binding", name, anim_entry.StateAnim, anim_entry.ActionAnim);
        FO_VERIFY_AND_THROW(binding->ClipIndex < _animationBounds.size(), "Animation runtime clip index is outside the bounds table", name, binding->ClipIndex, _animationBounds.size());
        bool bounds_included {IncludeModelBounds(_animationBounds[binding->ClipIndex], bounds_it->second)};
        FO_VERIFY_AND_THROW(bounds_included, "Animation bounds are invalid", name, anim_entry.StateAnim, anim_entry.ActionAnim);
    }

    FO_VERIFY_AND_THROW(expected_runtime_bindings.size() == animation_runtime_rig->GetBindings().size(), "Animation runtime rig binding count does not match the baked model description", name, expected_runtime_bindings.size(), animation_runtime_rig->GetBindings().size());

    if (_animController) {
        for (const BakedModelDescriptionAnimationEntry& anim_entry : anim_entries) {
            auto anim_pair {std::make_pair(static_cast<CritterStateAnim>(anim_entry.StateAnim), static_cast<CritterActionAnim>(anim_entry.ActionAnim))};

            if (_animIndexes.count(anim_pair) != 0) {
                continue;
            }

            string anim_path {};

            if (anim_entry.FileName == "ModelFile") {
                anim_path = model;
            }
            else {
                anim_path = strex(name).extract_dir().combine_path(anim_entry.FileName);
            }

            bool reversed {anim_entry.Name.starts_with('~')};
            string anim_name {reversed ? anim_entry.Name.substr(1) : anim_entry.Name};

            auto binding {animation_runtime_rig->FindBinding(anim_entry.StateAnim, anim_entry.ActionAnim)};
            FO_VERIFY_AND_THROW(binding, "Animation runtime rig is missing a resolved animation binding", name, anim_entry.StateAnim, anim_entry.ActionAnim);
            const ModelAnimationRuntimeClip& runtime_clip {animation_runtime_rig->GetClip(binding->ClipIndex)};
            bool source_matches {strex(runtime_clip.GetSourceFile()).compare_ignore_case(anim_path)};
            bool clip_matches {anim_name == "Base" || strex(runtime_clip.GetClipName()).compare_ignore_case(anim_name)};
            FO_VERIFY_AND_THROW(source_matches && clip_matches, "Animation identity does not match its baked model-description entry", name, anim_entry.StateAnim, anim_entry.ActionAnim, anim_path, anim_name, runtime_clip.GetSourceFile(), runtime_clip.GetClipName());
            FO_VERIFY_AND_THROW(binding->Reversed == reversed, "Animation reverse flag does not match its baked model-description entry", name, anim_entry.StateAnim, anim_entry.ActionAnim, anim_entry.Name);

            unordered_set<hstring> bound_bones {BuildModelAnimationBoundBones(_poseJointCanonicalNames, _poseJointRuntimeNames, runtime_clip.GetJointPresence(), name)};
            timespan duration {iround<int64_t>(numeric_cast<float64_t>(runtime_clip.GetDuration()) * 1e9)};
            vector<ModelAnimationPlaybackEvent> playback_events {};

            for (const ModelAnimationEvent& event : GetModelAnimationPlaybackEvents(runtime_clip.GetEvents(), runtime_clip.GetDuration(), reversed)) {
                timespan event_time {iround<int64_t>(numeric_cast<float64_t>(event.Time) * 1e9)};
                hstring event_bone {!event.Bone.empty() ? _modelMngr->GetBoneHashedString(event.Bone) : hstring {}};
                playback_events.emplace_back(ModelAnimationPlaybackEvent {.Name = _modelMngr->GetBoneHashedString(event.Name), .Bone = event_bone, .Time = event_time});
            }

            int32_t anim_index {_animController->RegisterAnimation(binding->ClipIndex, duration, reversed, std::move(bound_bones), std::move(playback_events))};
            _animIndexes.emplace(anim_pair, anim_index);
        }

        int32_t anim_count {_animController->GetAnimationsCount()};
        FO_VERIFY_AND_THROW(anim_count != 0, "No animations registered for a baked model description", name);
        FO_STRONG_ASSERT(numeric_cast<size_t>(anim_count) == _animIndexes.size(), "Animation controller metadata count differs from its state/action index", name, anim_count, _animIndexes.size());
    }

    _animationRuntimeRig = std::move(animation_runtime_rig);

    return true;
}

static void IndexModelRestPoseJoints(ptr<const ModelBone> bone, int32_t parent_joint_index, const unordered_map<ptr<const ModelBone>, uint32_t>& pose_joint_indexes, span<ModelPoseJoint> rest_pose_joints, span<uint8_t> indexed_joints, string_view context)
{
    int32_t child_parent_joint_index {parent_joint_index};

    if (auto joint_it {pose_joint_indexes.find(bone)}; joint_it != pose_joint_indexes.end()) {
        uint32_t joint_index {joint_it->second};
        FO_STRONG_ASSERT(joint_index < rest_pose_joints.size() && joint_index < indexed_joints.size(), "Model pose joint index is outside rest-pose metadata", context, joint_index, rest_pose_joints.size(), indexed_joints.size());
        FO_VERIFY_AND_THROW(indexed_joints[joint_index] == 0, "Model pose hierarchy resolves a canonical joint more than once", context, joint_index, bone->Name);
        FO_VERIFY_AND_THROW(parent_joint_index < 0 || numeric_cast<uint32_t>(parent_joint_index) < joint_index, "Model canonical pose is not in parent-before-child order", context, joint_index, parent_joint_index, bone->Name);
        rest_pose_joints[joint_index] = ModelPoseJoint {parent_joint_index, bone->RestLocalTransform};
        indexed_joints[joint_index] = 1;
        child_parent_joint_index = numeric_cast<int32_t>(joint_index);
    }

    for (const auto& child : bone->Children) {
        IndexModelRestPoseJoints(child, child_parent_joint_index, pose_joint_indexes, rest_pose_joints, indexed_joints, context);
    }
}

void ModelInformation::IndexDirectPoseJoints()
{
    FO_TRACE_ZONE(Model);

    _poseBones.assign(_hierarchy->_sourceBones.begin(), _hierarchy->_sourceBones.end());
    _poseJointCanonicalNames.clear();
    _poseJointRuntimeNames.clear();
    _poseJointCanonicalNames.reserve(_poseBones.size());
    _poseJointRuntimeNames.reserve(_poseBones.size());

    for (ptr<const ModelBone> bone : _hierarchy->_sourceBones) {
        _poseJointCanonicalNames.emplace_back(bone->SourceName);
        _poseJointRuntimeNames.emplace_back(bone->Name);
    }

    IndexPoseJointLookups();

    vector<ModelPoseJoint> rest_pose_joints {vector<ModelPoseJoint>(_poseBones.size())};
    vector<uint8_t> indexed_joints {vector<uint8_t>(_poseBones.size())};
    IndexModelRestPoseJoints(_hierarchy->_rootBone, -1, _poseBoneJointIndexes, rest_pose_joints, indexed_joints, _fileName);

    for (size_t joint_index {0}; joint_index < indexed_joints.size(); joint_index++) {
        FO_VERIFY_AND_THROW(indexed_joints[joint_index] != 0, "Direct model pose bone is absent from the source hierarchy", _fileName, joint_index, _poseJointRuntimeNames[joint_index]);
    }

    _restPoseJoints = std::move(rest_pose_joints);
}

void ModelInformation::IndexAnimationPoseJoints(const ModelAnimationRuntimeRig& rig)
{
    FO_TRACE_ZONE(Model);

    ValidateModelAnimationRuntimeBaseJoints(rig, _hierarchy->_sourceJoints, _fileName);
    size_t canonical_joint_count {rig.GetJointCount()};
    const_span<uint32_t> base_joint_mapping {rig.GetBaseJointMapping()};
    _poseBones.assign(canonical_joint_count, nullptr);
    _poseJointCanonicalNames.resize(canonical_joint_count);
    _poseJointRuntimeNames.resize(canonical_joint_count);

    for (size_t joint_index {0}; joint_index < canonical_joint_count; joint_index++) {
        hstring canonical_name {_modelMngr->GetBoneHashedString(rig.GetJointName(joint_index))};
        _poseJointCanonicalNames[joint_index] = canonical_name;
        _poseJointRuntimeNames[joint_index] = canonical_name;
    }

    FO_STRONG_ASSERT(base_joint_mapping.size() == _hierarchy->_sourceBones.size(), "Animation base-joint mapping does not match the physical source-bone map", _fileName, base_joint_mapping.size(), _hierarchy->_sourceBones.size());

    for (size_t source_index {0}; source_index < _hierarchy->_sourceBones.size(); source_index++) {
        uint32_t canonical_index {base_joint_mapping[source_index]};
        FO_STRONG_ASSERT(canonical_index < _poseBones.size(), "Animation base-joint mapping index is outside the canonical pose", _fileName, source_index, canonical_index, _poseBones.size());
        FO_STRONG_ASSERT(!_poseBones[canonical_index], "Animation base-joint mapping resolves more than one physical bone to a canonical joint", _fileName, source_index, canonical_index);
        auto source_bone {_hierarchy->_sourceBones[source_index]};
        _poseBones[canonical_index] = source_bone;
        _poseJointRuntimeNames[canonical_index] = source_bone->Name;
    }

    IndexPoseJointLookups();
    _restPoseJoints.clear();
}

void ModelInformation::IndexPoseJointLookups()
{
    FO_TRACE_ZONE(Model);

    FO_VERIFY_AND_THROW(_poseBones.size() == _poseJointCanonicalNames.size() && _poseBones.size() == _poseJointRuntimeNames.size(), "Model pose metadata sizes differ", _fileName, _poseBones.size(), _poseJointCanonicalNames.size(), _poseJointRuntimeNames.size());
    auto pose_joint_indexes {BuildModelPoseJointNameIndex(_poseJointRuntimeNames, _fileName)};
    unordered_map<ptr<const ModelBone>, uint32_t> pose_bone_joint_indexes {};
    pose_bone_joint_indexes.reserve(_hierarchy->_sourceBones.size());

    for (size_t joint_index {0}; joint_index < _poseBones.size(); joint_index++) {
        auto source_bone {_poseBones[joint_index]};

        if (!source_bone) {
            continue;
        }

        FO_VERIFY_AND_THROW(source_bone->Name == _poseJointRuntimeNames[joint_index], "Physical model bone runtime name differs from canonical pose lookup metadata", _fileName, joint_index, source_bone->Name, _poseJointRuntimeNames[joint_index]);
        auto [it, inserted] {pose_bone_joint_indexes.emplace(source_bone, numeric_cast<uint32_t>(joint_index))};
        ignore_unused(it);
        FO_VERIFY_AND_THROW(inserted, "Model pose contains the same physical bone more than once", _fileName, source_bone->Name, joint_index);
    }

    _poseJointIndexes = std::move(pose_joint_indexes);
    _poseBoneJointIndexes = std::move(pose_bone_joint_indexes);
}

auto ModelInformation::ReadBakedModelDescriptionMounting(data_reader& reader, string_view context) const -> ModelInformation::BakedModelDescriptionMounting
{
    BakedModelDescriptionMounting mounting {};

    uint32_t ik_chains_count {reader.read<uint32_t>()};
    VerifyModelBakedCountFitsData(reader, ik_chains_count, 4 * BAKED_STRING_MIN_SIZE, "IK chains", context);

    for (uint32_t i {0}; i < ik_chains_count; i++) {
        string chain_name {reader.read_string()};
        string start_bone {reader.read_string()};
        string mid_bone {reader.read_string()};
        string end_bone {reader.read_string()};
        mounting.IkChains.emplace_back(array<string, 4> {std::move(chain_name), std::move(start_bone), std::move(mid_bone), std::move(end_bone)});
    }

    uint32_t seats_count {reader.read<uint32_t>()};
    VerifyModelBakedCountFitsData(reader, seats_count, BAKED_STRING_MIN_SIZE, "seats", context);

    for (uint32_t i {0}; i < seats_count; i++) {
        mounting.Seats.emplace_back(reader.read_string());
    }

    uint32_t seat_iks_count {reader.read<uint32_t>()};
    VerifyModelBakedCountFitsData(reader, seat_iks_count, 3 * BAKED_STRING_MIN_SIZE, "seat IK targets", context);

    for (uint32_t i {0}; i < seat_iks_count; i++) {
        string seat_bone {reader.read_string()};
        string chain_name {reader.read_string()};
        string target_bone {reader.read_string()};
        mounting.SeatIks.emplace_back(array<string, 3> {std::move(seat_bone), std::move(chain_name), std::move(target_bone)});
    }

    return mounting;
}

auto ModelInformation::ReadBakedModelDescriptionProceduralBones(data_reader& reader, string_view context) const -> ModelInformation::BakedModelDescriptionProceduralBones
{
    BakedModelDescriptionProceduralBones bones {};

    uint32_t rotation_bones_count {reader.read<uint32_t>()};
    VerifyModelBakedCountFitsData(reader, rotation_bones_count, BAKED_STRING_MIN_SIZE + sizeof(float32_t), "rotation bones", context);

    for (uint32_t i {0}; i < rotation_bones_count; i++) {
        string bone_name {reader.read_string()};
        float32_t share {reader.read<float32_t>()};
        FO_VERIFY_AND_THROW(std::isfinite(share) && share > 0.0f && share <= 1.0f, "Baked model rotation bone has an invalid share", context, bone_name, share);
        bones.RotationBones.emplace_back(std::move(bone_name), share);
    }

    uint32_t driven_bones_count {reader.read<uint32_t>()};
    VerifyModelBakedCountFitsData(reader, driven_bones_count, BAKED_STRING_MIN_SIZE + 4 * sizeof(float32_t), "driven bones", context);

    for (uint32_t i {0}; i < driven_bones_count; i++) {
        string bone_name {reader.read_string()};
        float32_t axis_x {reader.read<float32_t>()};
        float32_t axis_y {reader.read<float32_t>()};
        float32_t axis_z {reader.read<float32_t>()};
        float32_t max_angle {reader.read<float32_t>()};
        vec3 axis {axis_x, axis_y, axis_z};
        FO_VERIFY_AND_THROW(std::isfinite(max_angle) && max_angle > 0.0f && max_angle <= 180.0f, "Baked model driven bone has an invalid maximum angle", context, bone_name, max_angle);
        FO_VERIFY_AND_THROW(float_abs(glm::length(axis) - 1.0f) < 1.0e-4f, "Baked model driven bone axis is not normalized", context, bone_name);
        bones.DrivenBones.emplace_back(std::move(bone_name), axis, max_angle);
    }

    size_t bones_count {bones.RotationBones.size() + bones.DrivenBones.size()};
    FO_VERIFY_AND_THROW(bones_count <= MODEL_MAX_PROCEDURAL_JOINTS, "Baked model description declares too many rotation and driven bones", context, bones_count, MODEL_MAX_PROCEDURAL_JOINTS);

    return bones;
}

auto ModelInformation::ResolvePoseJoint(string_view bone_name, string_view token) const -> uint32_t
{
    hstring bone {_modelMngr->GetBoneHashedString(bone_name)};
    auto it {_poseJointIndexes.find(bone)};
    FO_VERIFY_AND_THROW(it != _poseJointIndexes.end(), "Model description bone was not found in the pose", _fileName, token, bone_name);
    return it->second;
}

void ModelInformation::ResolveMounting(const BakedModelDescriptionMounting& mounting, const ModelAnimationRuntimeRig& rig)
{
    auto is_ancestor {[&rig](uint32_t ancestor, uint32_t joint) -> bool {
        for (int32_t current {rig.GetJointParentIndex(joint)}; current >= 0; current = rig.GetJointParentIndex(numeric_cast<size_t>(current))) {
            if (numeric_cast<uint32_t>(current) == ancestor) {
                return true;
            }
        }

        return false;
    }};

    for (const auto& [chain_name, start_bone, mid_bone, end_bone] : mounting.IkChains) {
        ModelIkChainInfo chain {
            .StartJoint = ResolvePoseJoint(start_bone, "IkChain"),
            .MidJoint = ResolvePoseJoint(mid_bone, "IkChain"),
            .EndJoint = ResolvePoseJoint(end_bone, "IkChain"),
        };

        FO_VERIFY_AND_THROW(is_ancestor(chain.StartJoint, chain.MidJoint) && is_ancestor(chain.MidJoint, chain.EndJoint), "IK chain bones must descend from start to mid to end", _fileName, chain_name, start_bone, mid_bone, end_bone);
        _ikChains.emplace(_modelMngr->GetBoneHashedString(chain_name), chain);
    }

    for (const string& seat_bone : mounting.Seats) {
        _seats.emplace(_modelMngr->GetBoneHashedString(seat_bone), ModelSeatInfo {.SeatJoint = ResolvePoseJoint(seat_bone, "Seat")});
    }

    for (const auto& [seat_bone, chain_name, target_bone] : mounting.SeatIks) {
        auto seat_it {_seats.find(_modelMngr->GetBoneHashedString(seat_bone))};
        FO_VERIFY_AND_THROW(seat_it != _seats.end(), "Seat IK target refers to an undeclared seat", _fileName, seat_bone, chain_name);
        seat_it->second.IkTargets.emplace_back(ModelSeatIkTarget {.ChainName = _modelMngr->GetBoneHashedString(chain_name), .TargetJoint = ResolvePoseJoint(target_bone, "SeatIk")});
    }
}

void ModelInformation::ResolveProceduralBones(const BakedModelDescriptionProceduralBones& bones, const ModelAnimationRuntimeRig& rig)
{
    vector<uint8_t> turned_joints {vector<uint8_t>(_poseJointRuntimeNames.size())};

    for (const auto& [bone_name, share] : bones.RotationBones) {
        uint32_t joint_index {ResolvePoseJoint(bone_name, "RotationBone")};
        FO_VERIFY_AND_THROW(turned_joints[joint_index] == 0, "Rotation or driven bone is declared twice", _fileName, bone_name);
        turned_joints[joint_index] = 1;
        _rotationJoints.emplace_back(ModelRotationJoint {.JointIndex = joint_index, .Share = share});
    }

    for (const auto& [bone_name, axis, max_angle] : bones.DrivenBones) {
        uint32_t joint_index {ResolvePoseJoint(bone_name, "DrivenBone")};
        bool declared {turned_joints[joint_index] != 0 || std::ranges::any_of(_drivenJoints, [joint_index](const ModelDrivenJoint& joint) { return joint.JointIndex == joint_index; })};
        FO_VERIFY_AND_THROW(!declared, "Rotation or driven bone is declared twice", _fileName, bone_name);
        _drivenJoints.emplace_back(ModelDrivenJoint {.JointIndex = joint_index, .Axis = axis, .MaxAngle = max_angle});
    }

    if (_rotationJoints.empty()) {
        return;
    }

    // A parent precedes its children in the pose, so one pass carries the mark through the turned part
    for (size_t joint_index {0}; joint_index < turned_joints.size(); joint_index++) {
        int32_t parent_index {rig.GetJointParentIndex(joint_index)};

        if (parent_index >= 0 && turned_joints[numeric_cast<size_t>(parent_index)] != 0) {
            turned_joints[joint_index] = 1;
        }
        if (turned_joints[joint_index] == 0) {
            _movementBones.emplace(_poseJointRuntimeNames[joint_index]);
        }
    }
}

auto ModelInformation::FindSeat(hstring seat_bone) const noexcept -> nptr<const ModelSeatInfo>
{
    auto it {_seats.find(seat_bone)};
    return it != _seats.end() ? make_nptr(&it->second) : nullptr;
}

auto ModelInformation::FindIkChain(hstring chain_name) const noexcept -> nptr<const ModelIkChainInfo>
{
    auto it {_ikChains.find(chain_name)};
    return it != _ikChains.end() ? make_nptr(&it->second) : nullptr;
}

auto ModelInformation::ReadBakedModelDescriptionLink(data_reader& reader, string_view context) const -> ModelInformation::BakedModelDescriptionLink
{
    BakedModelDescriptionLink link {};
    link.Data.Layer = reader.read<int32_t>();
    link.Data.LayerValue = reader.read<int32_t>();
    FO_VERIFY_AND_THROW(link.Data.Layer >= 0 && link.Data.Layer < numeric_cast<int32_t>(MODEL_LAYERS_COUNT), "Model link layer is out of range", link.Data.Layer);

    string link_bone {reader.read_string()};
    link.Data.LinkBone = !link_bone.empty() ? _modelMngr->GetBoneHashedString(link_bone) : hstring {};
    link.Data.ChildName = reader.read_string();
    link.Data.IsParticles = reader.read<uint8_t>() != 0;
    link.Data.RotX = reader.read<float32_t>();
    link.Data.RotY = reader.read<float32_t>();
    link.Data.RotZ = reader.read<float32_t>();
    link.Data.MoveX = reader.read<float32_t>();
    link.Data.MoveY = reader.read<float32_t>();
    link.Data.MoveZ = reader.read<float32_t>();
    link.Data.ScaleX = reader.read<float32_t>();
    link.Data.ScaleY = reader.read<float32_t>();
    link.Data.ScaleZ = reader.read<float32_t>();
    link.Data.SpeedAjust = reader.read<float32_t>();
    FO_VERIFY_AND_THROW(link.Data.SpeedAjust >= 0.0f, "Model link speed adjust is negative");
    link.Data.DisabledLayer = reader.read_sized_object_vector<int32_t>();

    for (int32_t disabled_layer : link.Data.DisabledLayer) {
        FO_VERIFY_AND_THROW(disabled_layer >= 0 && disabled_layer < numeric_cast<int32_t>(MODEL_LAYERS_COUNT), "Disabled model layer is out of range", disabled_layer);
    }

    uint32_t disabled_mesh_count {reader.read<uint32_t>()};
    VerifyModelBakedCountFitsData(reader, disabled_mesh_count, BAKED_STRING_MIN_SIZE, "disabled meshes", context);
    link.Data.DisabledMesh.reserve(disabled_mesh_count);

    for (uint32_t i {0}; i < disabled_mesh_count; i++) {
        string mesh_name {reader.read_string()};
        link.Data.DisabledMesh.emplace_back(!mesh_name.empty() ? _modelMngr->GetBoneHashedString(mesh_name) : hstring {});
    }

    uint32_t texture_count {reader.read<uint32_t>()};
    VerifyModelBakedCountFitsData(reader, texture_count, 2 * BAKED_STRING_MIN_SIZE + sizeof(int32_t), "texture overrides", context);
    link.Data.TextureInfo.reserve(texture_count);

    for (uint32_t i {0}; i < texture_count; i++) {
        string texture_name {reader.read_string()};
        string mesh_name {reader.read_string()};
        int32_t texture_index {reader.read<int32_t>()};
        FO_VERIFY_AND_THROW(texture_index >= 0 && texture_index < numeric_cast<int32_t>(MODEL_MAX_TEXTURES), "Texture index is out of range", texture_index);
        link.Data.TextureInfo.emplace_back(std::move(texture_name), !mesh_name.empty() ? _modelMngr->GetBoneHashedString(mesh_name) : hstring {}, texture_index);
    }

    uint32_t effect_count {reader.read<uint32_t>()};
    VerifyModelBakedCountFitsData(reader, effect_count, 2 * BAKED_STRING_MIN_SIZE, "effect overrides", context);
    link.Data.EffectInfo.reserve(effect_count);

    for (uint32_t i {0}; i < effect_count; i++) {
        string effect_name {reader.read_string()};
        string mesh_name {reader.read_string()};
        link.Data.EffectInfo.emplace_back(std::move(effect_name), !mesh_name.empty() ? _modelMngr->GetBoneHashedString(mesh_name) : hstring {});
    }

    uint32_t cut_volume_count {reader.read<uint32_t>()};
    VerifyModelBakedCountFitsData(reader, cut_volume_count, BAKED_MODEL_DESCRIPTION_CUT_VOLUME_MIN_SIZE, "cut volumes", context);
    link.CutVolumes.reserve(cut_volume_count);

    for (uint32_t i {0}; i < cut_volume_count; i++) {
        link.CutVolumes.emplace_back(ReadBakedModelDescriptionCutVolume(reader, context));
    }

    uint32_t sever_count {reader.read<uint32_t>()};
    VerifyModelBakedCountFitsData(reader, sever_count, BAKED_MODEL_DESCRIPTION_SEVER_MIN_SIZE, "severs", context);
    link.Severs.reserve(sever_count);

    for (uint32_t i {0}; i < sever_count; i++) {
        link.Severs.emplace_back(ReadBakedModelDescriptionSever(reader, context));
    }

    uint8_t has_geometry_value {reader.read<uint8_t>()};
    FO_VERIFY_AND_THROW(has_geometry_value <= uint8_t {1}, "Baked model link geometry flag is not 0 or 1", context, link.Data.ChildName, has_geometry_value);
    bool has_geometry {has_geometry_value != 0};
    bool expected_geometry {!link.Data.ChildName.empty() && !link.Data.IsParticles};
    FO_VERIFY_AND_THROW(has_geometry == expected_geometry, "Baked model link geometry flag does not match its child type", context, link.Data.ChildName, link.Data.IsParticles, has_geometry);

    if (has_geometry) {
        ModelBounds3D bounds {
            .Min = reader.read<vec3>(),
            .Max = reader.read<vec3>(),
        };
        FO_VERIFY_AND_THROW(IsValidModelBounds(bounds), "Model link bounds minimum exceeds maximum or contains a non-finite coordinate", context, link.Data.ChildName, bounds.Min.x, bounds.Min.y, bounds.Min.z, bounds.Max.x, bounds.Max.y, bounds.Max.z);
        FO_VERIFY_AND_THROW(HasModelBoundsExtent(bounds), "Model link bounds are degenerate", context, link.Data.ChildName);
        link.Data.Bounds = bounds;

        uint32_t animation_bounds_count {reader.read<uint32_t>()};
        VerifyModelBakedCountFitsData(reader, animation_bounds_count, BAKED_MODEL_LINK_ANIMATION_BOUNDS_SIZE, "link animation bounds", context);
        link.AnimationBounds.reserve(animation_bounds_count);

        for (uint32_t i {0}; i < animation_bounds_count; i++) {
            int32_t state_anim {reader.read<int32_t>()};
            int32_t action_anim {reader.read<int32_t>()};
            ModelBounds3D clip_bounds {.Min = reader.read<vec3>(), .Max = reader.read<vec3>()};
            FO_VERIFY_AND_THROW(IsValidModelBounds(clip_bounds), "Model link animation bounds minimum exceeds maximum or contains a non-finite coordinate", context, link.Data.ChildName, state_anim, action_anim);
            FO_VERIFY_AND_THROW(HasModelBoundsExtent(clip_bounds), "Model link animation bounds are degenerate", context, link.Data.ChildName, state_anim, action_anim);
            link.AnimationBounds.emplace_back(state_anim, action_anim, clip_bounds);
        }
    }

    return link;
}

auto ModelInformation::ReadBakedModelDescriptionCutVolume(data_reader& reader, string_view context) const -> ModelCutVolumeData
{
    ModelCutVolumeData volume {};
    volume.Layers = reader.read_sized_object_vector<int32_t>();
    FO_VERIFY_AND_THROW(!volume.Layers.empty(), "Baked cut volume has no layers", context);

    for (int32_t layer : volume.Layers) {
        FO_VERIFY_AND_THROW(layer >= 0 && layer < numeric_cast<int32_t>(MODEL_LAYERS_COUNT), "Baked cut volume layer is out of range", context, layer);
    }

    uint32_t shape_count {reader.read<uint32_t>()};
    FO_VERIFY_AND_THROW(shape_count != 0, "Baked cut volume has no shapes", context);
    VerifyModelBakedCountFitsData(reader, shape_count, BAKED_MODEL_DESCRIPTION_CUT_SHAPE_SIZE, "cut shapes", context);
    volume.Shapes.reserve(shape_count);

    for (uint32_t i {0}; i < shape_count; i++) {
        uint8_t kind {reader.read<uint8_t>()};
        FO_VERIFY_AND_THROW(kind <= static_cast<uint8_t>(ModelCutShapeKind::Box), "Baked cut shape kind is unknown", context, kind);

        mat44 model_to_unit {reader.read<mat44>()};
        bool finite {true};

        for (int32_t column {0}; column < 4; column++) {
            for (int32_t row {0}; row < 4; row++) {
                finite = finite && std::isfinite(model_to_unit[column][row]);
            }
        }

        FO_VERIFY_AND_THROW(finite, "Baked cut shape transform is not finite", context);

        volume.Shapes.emplace_back(ModelCutShape {.Kind = static_cast<ModelCutShapeKind>(kind), .ModelToUnit = model_to_unit});
    }

    return volume;
}

auto ModelInformation::ReadBakedModelDescriptionSever(data_reader& reader, string_view context) const -> BakedModelDescriptionSever
{
    BakedModelDescriptionSever sever {};
    sever.Bone = reader.read_string();
    sever.Layers = reader.read_sized_object_vector<int32_t>();
    FO_VERIFY_AND_THROW(!sever.Bone.empty(), "Baked sever has no bone", context);
    FO_VERIFY_AND_THROW(!sever.Layers.empty(), "Baked sever has no layers", context, sever.Bone);

    for (int32_t layer : sever.Layers) {
        FO_VERIFY_AND_THROW(layer >= 0 && layer < numeric_cast<int32_t>(MODEL_LAYERS_COUNT), "Baked sever layer is out of range", context, sever.Bone, layer);
    }

    return sever;
}

auto ModelInformation::ReadBakedModelDescriptionAnimationEntry(data_reader& reader) const -> ModelInformation::BakedModelDescriptionAnimationEntry
{
    BakedModelDescriptionAnimationEntry anim_entry {};
    anim_entry.StateAnim = reader.read<int32_t>();
    anim_entry.ActionAnim = reader.read<int32_t>();
    anim_entry.FileName = reader.read_string();
    anim_entry.Name = reader.read_string();
    return anim_entry;
}

auto ModelInformation::ReadBakedModelDescriptionAnimLayerValue(data_reader& reader) const -> ModelInformation::BakedModelDescriptionAnimLayerValue
{
    BakedModelDescriptionAnimLayerValue value {};
    value.StateAnim = reader.read<int32_t>();
    value.ActionAnim = reader.read<int32_t>();
    value.Layer = reader.read<int32_t>();
    value.LayerValue = reader.read<int32_t>();
    FO_VERIFY_AND_THROW(value.Layer >= 0 && value.Layer < numeric_cast<int32_t>(MODEL_LAYERS_COUNT), "Animation layer is out of range", value.Layer);
    return value;
}

auto ModelInformation::GetAnimationIndex(CritterStateAnim& state_anim, CritterActionAnim& action_anim, nptr<float32_t> speed) -> int32_t
{
    int32_t anim_index {GetAnimationIndexEx(state_anim, action_anim, speed)};

    if (anim_index != -1) {
        return anim_index;
    }

    // Find substitute animation
    hstring base_model_name {_modelMngr->_engineMetadata->Hashes.to_hashed_string(_fileName)};
    auto base_state_anim {state_anim};
    auto base_action_anim {action_anim};

    while (anim_index == -1) {
        hstring model_name {base_model_name};
        auto state_anim_ {state_anim};
        auto action_anim_ {action_anim};

        if (_modelMngr->_animNameResolver->ResolveCritterAnimationSubstitute(base_model_name, base_state_anim, base_action_anim, model_name, state_anim, action_anim) && (state_anim != state_anim_ || action_anim != action_anim_)) {
            anim_index = GetAnimationIndexEx(state_anim, action_anim, speed);
        }
        else {
            break;
        }
    }

    return anim_index;
}

auto ModelInformation::GetAvailableAnimations() const -> vector<pair<CritterStateAnim, CritterActionAnim>>
{
    FO_TRACE_ZONE(Model);

    vector<pair<CritterStateAnim, CritterActionAnim>> result {};
    result.reserve(_animIndexes.size());

    for (const auto& [anim_pair, anim_index] : _animIndexes) {
        result.emplace_back(anim_pair);
    }

    std::sort(result.begin(), result.end(), [](const auto& lhs, const auto& rhs) {
        if (lhs.first != rhs.first) {
            return lhs.first < rhs.first;
        }

        return lhs.second < rhs.second;
    });

    return result;
}

auto ModelInformation::GetRootBone() const -> ptr<const ModelBone>
{
    // A loaded model always has a hierarchy (both load paths reject a missing
    // one) and its root bone is a non-null ptr, so absence is an invariant break
    FO_VERIFY_AND_THROW(_hierarchy, "Model information has no hierarchy", _fileName);
    return _hierarchy->_rootBone;
}

auto ModelInformation::GetAnimationIndexEx(CritterStateAnim state_anim, CritterActionAnim action_anim, nptr<float32_t> speed) const -> int32_t
{
    if (auto it1 {_stateAnimEquals.find(state_anim)}; it1 != _stateAnimEquals.end()) {
        state_anim = it1->second;
    }
    if (auto it2 {_actionAnimEquals.find(action_anim)}; it2 != _actionAnimEquals.end()) {
        action_anim = it2->second;
    }

    auto index {std::make_pair(state_anim, action_anim)};

    if (speed) {
        auto it {_animSpeed.find(index)};

        if (it != _animSpeed.end()) {
            *speed = it->second;
        }
        else {
            *speed = 1.0f;
        }
    }

    if (auto it {_animIndexes.find(index)}; it != _animIndexes.end()) {
        return it->second;
    }

    return -1;
}

auto ModelInformation::CalculateHierarchyBounds() const -> optional<ModelBounds3D>
{
    FO_TRACE_ZONE(Model);

    FO_VERIFY_AND_THROW(_hierarchy, "Missing model hierarchy while calculating bounds", _fileName);

    optional<ModelBounds3D> bounds {};

    for (ptr<ModelBone> bone : _hierarchy->_allDrawBones) {
        FO_VERIFY_AND_THROW(bone->AttachedMesh, "Drawable model bone has no mesh", bone->Name, _fileName);
        const MeshData& mesh {*bone->AttachedMesh};
        vector<bool> referenced_vertices {vector<bool>(mesh.Vertices.size())};

        for (vindex_t vertex_index : mesh.Indices) {
            FO_VERIFY_AND_THROW(numeric_cast<size_t>(vertex_index) < mesh.Vertices.size(), "Model mesh index is out of range while calculating bounds", vertex_index, mesh.Vertices.size(), _fileName);
            referenced_vertices[numeric_cast<size_t>(vertex_index)] = true;
        }

        FO_VERIFY_AND_THROW(mesh.SkinBones.size() == mesh.SkinBoneOffsets.size(), "Model skin bone and offset counts differ while calculating bounds", mesh.SkinBones.size(), mesh.SkinBoneOffsets.size(), _fileName);

        for (size_t vertex_index {0}; vertex_index < mesh.Vertices.size(); vertex_index++) {
            if (!referenced_vertices[vertex_index]) {
                continue;
            }

            const Vertex3D& vertex {mesh.Vertices[vertex_index]};
            vec3 transformed_point {};

            if (mesh.SkinBones.empty()) {
                glm::vec4 transformed {bone->GlobalTransformationMatrix * glm::vec4 {vertex.Position, 1.0f}};
                FO_VERIFY_AND_THROW(is_float_equal(transformed.w, 1.0f), "Unskinned model vertex has invalid homogeneous coordinate", transformed.w, _fileName);
                transformed_point = vec3 {transformed};
            }
            else {
                glm::vec4 transformed {};
                float64_t weight_sum {0.0};

                for (size_t influence {0}; influence < MODEL_BONES_PER_VERTEX; influence++) {
                    float32_t weight {vertex.BlendWeights[influence]};

                    if (weight == 0.0f) {
                        continue;
                    }

                    float32_t raw_index {vertex.BlendIndices[influence]};
                    int32_t index {iround<int32_t>(raw_index)};
                    FO_VERIFY_AND_THROW(std::isfinite(weight) && weight > 0.0f && std::isfinite(raw_index) && index >= 0 && numeric_cast<size_t>(index) < mesh.SkinBones.size() && is_float_equal(raw_index, numeric_cast<float32_t>(index)), "Model vertex has invalid skin influence while calculating bounds", weight, raw_index, mesh.SkinBones.size(), _fileName);
                    nptr<ModelBone> skin_bone {mesh.SkinBones[numeric_cast<size_t>(index)]};
                    FO_VERIFY_AND_THROW(skin_bone, "Model vertex references a missing skin bone while calculating bounds", index, _fileName);
                    transformed += skin_bone->GlobalTransformationMatrix * mesh.SkinBoneOffsets[numeric_cast<size_t>(index)] * glm::vec4 {vertex.Position, 1.0f} * weight;
                    weight_sum += weight;
                }

                FO_VERIFY_AND_THROW(std::abs(weight_sum - 1.0) <= MODEL_MESH_SKIN_WEIGHT_SUM_TOLERANCE, "Model vertex skin weights do not sum to one while calculating bounds", weight_sum, _fileName);
                FO_VERIFY_AND_THROW(is_float_equal(transformed.w, 1.0f), "Skinned model vertex has invalid homogeneous coordinate", transformed.w, _fileName);
                transformed_point = vec3 {transformed};
            }

            if (!IncludeModelBoundsPoint(bounds, transformed_point)) {
                return std::nullopt;
            }
        }
    }

    if (!bounds) {
        return std::nullopt;
    }

    return CalculateGuardedModelBounds(*bounds);
}

auto ModelInformation::CreateInstance() -> shared_ptr<ModelInstance>
{
    FO_TRACE_ZONE(Model);

    FO_VERIFY_AND_THROW(_hierarchy, "Missing required hierarchy");
    FO_VERIFY_AND_THROW(IsValidModelBounds(_modelBounds), "Model has invalid bounds", _fileName, _modelBounds.Min.x, _modelBounds.Min.y, _modelBounds.Min.z, _modelBounds.Max.x, _modelBounds.Max.y, _modelBounds.Max.z);
    FO_VERIFY_AND_THROW(IsValidModelBounds(_viewBounds), "Model has invalid view bounds", _fileName, _viewBounds.Min.x, _viewBounds.Min.y, _viewBounds.Min.z, _viewBounds.Max.x, _viewBounds.Max.y, _viewBounds.Max.z);
    FO_VERIFY_AND_THROW(!_poseJointRuntimeNames.empty() && _poseJointRuntimeNames.size() == _poseJointCanonicalNames.size() && _poseJointRuntimeNames.size() == _poseBones.size(), "Model canonical pose metadata is incomplete", _fileName, _poseJointRuntimeNames.size(), _poseJointCanonicalNames.size(), _poseBones.size());
    FO_VERIFY_AND_THROW(_animationRuntimeRig || _restPoseJoints.size() == _poseJointRuntimeNames.size(), "Direct model rest-pose metadata count differs from its canonical pose", _fileName, _restPoseJoints.size(), _poseJointRuntimeNames.size());
    FO_VERIFY_AND_THROW(!_animController || _animationRuntimeRig, "Animated model has no animation runtime rig", _fileName);
    FO_VERIFY_AND_THROW(!_animController || _animIndexes.size() == numeric_cast<size_t>(_animController->GetAnimationsCount()), "Animation controller metadata count differs from its state/action index", _fileName, _animIndexes.size(), _animController ? _animController->GetAnimationsCount() : 0);

    auto model {safe_alloc::make_shared<ModelInstance>(_modelMngr, this)};

    if (_animationRuntimeRig) {
        model->_animationRuntimePose = safe_alloc::make_unique<ModelAnimationRuntimePose>(_animationRuntimeRig);
    }

    if (_animController) {
        model->_bodyAnimController.emplace(_animController->Copy());

        if (!_rotationJoints.empty()) {
            model->_moveAnimController.emplace(_animController->Copy());
        }
    }

    return model;
}

static void CollectModelSubtreeBoneNames(ptr<const ModelBone> bone, unordered_set<hstring>& names)
{
    names.emplace(bone->Name);

    for (size_t i {0}; i < bone->Children.size(); i++) {
        CollectModelSubtreeBoneNames(ptr<const ModelBone>(bone->Children[i]), names);
    }
}

FO_END_NAMESPACE

#endif
