// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ModelAnimation.h"

#if FO_ENABLE_3D

// Ozz's SimdFloat4 is an attributed GCC vector type. GCC warns that the attribute is ignored when the
// type is named as a span/vector template argument even though its intrinsic vector alignment is retained
FO_GCC_IGNORE_WARNINGS_PUSH("-Wignored-attributes")

#include "ModelAnimationData.h"
#include "ModelBakedData.h"

#include "ozz/animation/runtime/animation.h"
#include "ozz/animation/runtime/blending_job.h"
#include "ozz/animation/runtime/ik_two_bone_job.h"
#include "ozz/animation/runtime/local_to_model_job.h"
#include "ozz/animation/runtime/sampling_job.h"
#include "ozz/animation/runtime/skeleton.h"
#include "ozz/animation/runtime/skeleton_utils.h"
#include "ozz/base/containers/vector.h"
#include "ozz/base/io/archive.h"
#include "ozz/base/io/stream.h"
#include "ozz/base/maths/simd_math.h"
#include "ozz/base/maths/simd_quaternion.h"
#include "ozz/base/maths/soa_transform.h"
#include "ozz/base/maths/transform.h"
#include "ozz/base/span.h"

FO_BEGIN_NAMESPACE

auto BuildModelAnimationBoundBones(const_span<hstring> canonical_joint_names, const_span<hstring> runtime_joint_names, const_span<uint8_t> canonical_joint_present, string_view context) -> unordered_set<hstring>
{
    FO_VERIFY_AND_THROW(canonical_joint_names.size() == runtime_joint_names.size() && canonical_joint_names.size() == canonical_joint_present.size(), "Animation joint metadata counts differ", context, canonical_joint_names.size(), runtime_joint_names.size(), canonical_joint_present.size());

    unordered_set<hstring> bound_bones {};
    bound_bones.reserve(canonical_joint_names.size());

    for (size_t joint_index {0}; joint_index < canonical_joint_names.size(); joint_index++) {
        if (canonical_joint_present[joint_index] != 0 && canonical_joint_names[joint_index] == runtime_joint_names[joint_index]) {
            bound_bones.emplace(runtime_joint_names[joint_index]);
        }
    }

    return bound_bones;
}

auto ScaleModelAnimationTime(timespan time, float64_t factor) -> timespan
{
    FO_VERIFY_AND_THROW(std::isfinite(factor), "Animation time factor is not finite", factor);

    if (factor == 1.0) {
        return time;
    }
    if (factor == 0.0) {
        return {};
    }

    return timespan {iround<int64_t>(numeric_cast<float64_t>(time.nanoseconds()) * factor)};
}

auto IsModelAnimationTimeReached(timespan previous, timespan current, timespan duration, timespan time, bool looping) -> bool
{
    FO_VERIFY_AND_THROW(duration > timespan::zero && time >= timespan::zero && time <= duration, "Animation event time or duration is invalid", time, duration);

    if (current <= previous) {
        return false;
    }

    int64_t cycle {duration.nanoseconds()};
    int64_t phase {time.nanoseconds()};

    if (!looping) {
        return previous.nanoseconds() < phase && current.nanoseconds() >= phase;
    }

    int64_t previous_phase {previous.nanoseconds() % cycle};

    if (previous_phase < 0) {
        previous_phase += cycle;
    }

    int64_t next_distance {phase > previous_phase ? phase - previous_phase : cycle - (previous_phase - phase)};
    uint64_t distance {static_cast<uint64_t>(current.nanoseconds()) - static_cast<uint64_t>(previous.nanoseconds())};
    return distance >= numeric_cast<uint64_t>(next_distance);
}

ModelAnimationController::ModelAnimationController(int32_t track_count)
{
    FO_VERIFY_AND_THROW(track_count >= 0, "Track count is negative", track_count);

    if (track_count != 0) {
        _animationBindings = safe_alloc::make_shared<vector<AnimationBinding>>();
        _tracks.resize(numeric_cast<size_t>(track_count));
    }
}

auto ModelAnimationController::Copy() const -> ModelAnimationController
{
    ModelAnimationController clone {0};
    clone._animationBindings = _animationBindings;
    clone._tracks.resize(_tracks.size());
    clone._eventsTime = {};
    return clone;
}

auto ModelAnimationController::RegisterAnimation(uint32_t clip_index, timespan duration, bool reversed, unordered_set<hstring> bound_bones, vector<ModelAnimationPlaybackEvent> events) -> int32_t
{
    FO_VERIFY_AND_THROW(_animationBindings, "Animation controller has no tracks");
    FO_VERIFY_AND_THROW(clip_index <= numeric_cast<uint32_t>(std::numeric_limits<int32_t>::max()), "Animation clip index exceeds controller range", clip_index);
    FO_VERIFY_AND_THROW(duration > timespan::zero, "Animation duration is invalid", duration);
    FO_VERIFY_AND_THROW(_animationBindings->size() < numeric_cast<size_t>(std::numeric_limits<int32_t>::max()), "Animation controller table is full", _animationBindings->size());

    for (size_t i {0}; i < events.size(); i++) {
        FO_VERIFY_AND_THROW(events[i].Name && events[i].Time >= timespan::zero && events[i].Time <= duration, "Animation event is outside its animation", clip_index, i, events[i].Name, events[i].Time, duration);
        FO_VERIFY_AND_THROW(i == 0 || events[i - 1].Time <= events[i].Time, "Animation events are not in playback order", clip_index, i, events[i].Name);
    }

    int32_t animation_index {numeric_cast<int32_t>(_animationBindings->size())};
    _animationBindings->emplace_back(AnimationBinding {.ClipIndex = clip_index, .Duration = duration, .Reversed = reversed, .BoundBones = std::move(bound_bones), .Events = std::move(events)});
    return animation_index;
}

auto ModelAnimationController::GetAnimDuration(int32_t index) const -> timespan
{
    FO_VERIFY_AND_THROW(_animationBindings, "Animation controller has no tracks");
    FO_VERIFY_AND_THROW(index >= 0, "Index is negative", index);
    FO_VERIFY_AND_THROW(index < numeric_cast<int32_t>(_animationBindings->size()), "Animation index is outside animation table bounds", index, _animationBindings->size());

    return (*_animationBindings)[numeric_cast<size_t>(index)].Duration;
}

auto ModelAnimationController::GetAnimEvents(int32_t index) const -> const_span<ModelAnimationPlaybackEvent>
{
    FO_VERIFY_AND_THROW(_animationBindings, "Animation controller has no tracks");
    FO_VERIFY_AND_THROW(index >= 0, "Index is negative", index);
    FO_VERIFY_AND_THROW(index < numeric_cast<int32_t>(_animationBindings->size()), "Animation index is outside animation table bounds", index, _animationBindings->size());

    return (*_animationBindings)[numeric_cast<size_t>(index)].Events;
}

auto ModelAnimationController::GetTrackAnimation(int32_t track) const -> int32_t
{
    FO_VERIFY_AND_THROW(track >= 0, "Track is negative", track);
    FO_VERIFY_AND_THROW(track < numeric_cast<int32_t>(_tracks.size()), "Animation track index is outside track table bounds", track, _tracks.size());

    return _tracks[numeric_cast<size_t>(track)].AnimationIndex;
}

auto ModelAnimationController::GetTrackEnable(int32_t track) const -> bool
{
    FO_VERIFY_AND_THROW(track >= 0, "Track is negative", track);
    FO_VERIFY_AND_THROW(track < numeric_cast<int32_t>(_tracks.size()), "Animation track index is outside track table bounds", track, _tracks.size());

    return _tracks[numeric_cast<size_t>(track)].Enabled;
}

auto ModelAnimationController::GetTrackSpeed(int32_t track) const -> float32_t
{
    FO_VERIFY_AND_THROW(track >= 0, "Track is negative", track);
    FO_VERIFY_AND_THROW(track < numeric_cast<int32_t>(_tracks.size()), "Animation track index is outside track table bounds", track, _tracks.size());

    return _tracks[numeric_cast<size_t>(track)].Speed;
}

auto ModelAnimationController::GetTrackPosition(int32_t track) const -> timespan
{
    FO_VERIFY_AND_THROW(track >= 0, "Track is negative", track);
    FO_VERIFY_AND_THROW(track < numeric_cast<int32_t>(_tracks.size()), "Animation track index is outside track table bounds", track, _tracks.size());

    return _tracks[numeric_cast<size_t>(track)].Position;
}

auto ModelAnimationController::GetTrackState(int32_t track) const -> TrackState
{
    FO_VERIFY_AND_THROW(track >= 0, "Track is negative", track);
    FO_VERIFY_AND_THROW(track < numeric_cast<int32_t>(_tracks.size()), "Animation track index is outside track table bounds", track, _tracks.size());

    const Track& track_data {_tracks[numeric_cast<size_t>(track)]};
    int32_t clip_index {-1};
    bool reversed {false};

    if (track_data.AnimationIndex >= 0) {
        FO_STRONG_ASSERT(_animationBindings && track_data.AnimationIndex < numeric_cast<int32_t>(_animationBindings->size()), "Animation track references invalid controller metadata", track, track_data.AnimationIndex, _animationBindings ? _animationBindings->size() : 0);
        const AnimationBinding& animation {(*_animationBindings)[numeric_cast<size_t>(track_data.AnimationIndex)]};
        clip_index = numeric_cast<int32_t>(animation.ClipIndex);
        reversed = animation.Reversed;
    }

    return TrackState {
        .Enabled = track_data.Enabled,
        .Speed = track_data.Speed,
        .Weight = track_data.Weight,
        .Position = track_data.Position,
        .ClipIndex = clip_index,
        .Reversed = reversed,
        .Looping = track_data.Looping,
    };
}

auto ModelAnimationController::IsTrackBoneEnabled(int32_t track, hstring bone_name) const -> bool
{
    FO_VERIFY_AND_THROW(track >= 0, "Track is negative", track);
    FO_VERIFY_AND_THROW(track < numeric_cast<int32_t>(_tracks.size()), "Animation track index is outside track table bounds", track, _tracks.size());

    const Track& track_data {_tracks[numeric_cast<size_t>(track)]};

    if (track_data.AnimationIndex < 0) {
        return false;
    }

    FO_STRONG_ASSERT(_animationBindings && track_data.AnimationIndex < numeric_cast<int32_t>(_animationBindings->size()), "Animation track references invalid controller metadata", track, track_data.AnimationIndex, _animationBindings ? _animationBindings->size() : 0);
    const AnimationBinding& animation {(*_animationBindings)[numeric_cast<size_t>(track_data.AnimationIndex)]};
    return animation.BoundBones.count(bone_name) != 0 && (!track_data.AllowedBones || track_data.AllowedBones->count(bone_name) != 0) && track_data.SuppressedBones.count(bone_name) == 0;
}

auto ModelAnimationController::GetAnimationsCount() const -> int32_t
{
    return _animationBindings ? numeric_cast<int32_t>(_animationBindings->size()) : 0;
}

void ModelAnimationController::SetTrackAnimation(int32_t track, int32_t anim_index, nptr<const unordered_set<hstring>> allowed_bones)
{
    FO_VERIFY_AND_THROW(track >= 0, "Track is negative", track);
    FO_VERIFY_AND_THROW(track < numeric_cast<int32_t>(_tracks.size()), "Animation track index is outside track table bounds", track, _tracks.size());
    FO_VERIFY_AND_THROW(_animationBindings, "Animation controller has no tracks");
    FO_VERIFY_AND_THROW(anim_index >= 0, "Animation index is negative", anim_index);
    FO_VERIFY_AND_THROW(anim_index < numeric_cast<int32_t>(_animationBindings->size()), "Animation index is outside animation table bounds", anim_index, _animationBindings->size());

    optional<unordered_set<hstring>> filtered_allowed_bones {};

    if (allowed_bones) {
        const AnimationBinding& animation {(*_animationBindings)[numeric_cast<size_t>(anim_index)]};
        filtered_allowed_bones.emplace();
        filtered_allowed_bones->reserve(std::min(animation.BoundBones.size(), allowed_bones->size()));

        for (hstring bone_name : animation.BoundBones) {
            if (allowed_bones->count(bone_name) != 0) {
                filtered_allowed_bones->emplace(bone_name);
            }
        }
    }

    Track& track_data {_tracks[numeric_cast<size_t>(track)]};
    track_data.AllowedBones = std::move(filtered_allowed_bones);
    track_data.SuppressedBones.clear();
    track_data.AnimationIndex = anim_index;
}

void ModelAnimationController::ResetBonesTransition(int32_t skip_track, const vector<hstring>& bone_names)
{
    FO_VERIFY_AND_THROW(skip_track >= 0, "Skip track is negative", skip_track);
    FO_VERIFY_AND_THROW(skip_track < numeric_cast<int32_t>(_tracks.size()), "Skipped animation track index is outside track table bounds", skip_track, _tracks.size());

    vector<unordered_set<hstring>> suppressed_bones {};
    suppressed_bones.reserve(_tracks.size());

    for (const Track& track : _tracks) {
        suppressed_bones.emplace_back(track.SuppressedBones);
    }

    size_t skipped_track {numeric_cast<size_t>(skip_track)};

    for (size_t i {0}; i < _tracks.size(); i++) {
        if (i == skipped_track) {
            continue;
        }

        for (hstring bone_name : bone_names) {
            suppressed_bones[i].emplace(bone_name);
        }
    }

    for (size_t i {0}; i < _tracks.size(); i++) {
        if (i != skipped_track) {
            _tracks[i].SuppressedBones = std::move(suppressed_bones[i]);
        }
    }
}

void ModelAnimationController::ResetEvents()
{
    _eventsTime = {};

    for (auto& t : _tracks) {
        t.Events.clear();
    }
}

void ModelAnimationController::AddEventEnable(int32_t track, bool enable, timespan start_time)
{
    FO_VERIFY_AND_THROW(track >= 0, "Track is negative", track);
    FO_VERIFY_AND_THROW(track < numeric_cast<int32_t>(_tracks.size()), "Animation track index is outside track table bounds", track, _tracks.size());

    FO_VERIFY_AND_THROW(start_time >= timespan::zero, "Animation event start time is negative", start_time);

    _tracks[numeric_cast<size_t>(track)].Events.emplace_back(Track::Event {.Type = Track::EventType::Enable, .ValueTo = enable ? 1.0f : -1.0f, .StartTime = start_time, .SmoothTime = {}});
}

void ModelAnimationController::AddEventSpeed(int32_t track, float32_t speed, timespan start_time, timespan smooth_time)
{
    FO_VERIFY_AND_THROW(track >= 0, "Track is negative", track);
    FO_VERIFY_AND_THROW(track < numeric_cast<int32_t>(_tracks.size()), "Animation track index is outside track table bounds", track, _tracks.size());

    FO_VERIFY_AND_THROW(start_time >= timespan::zero, "Animation event start time is negative", start_time);

    FO_VERIFY_AND_THROW(smooth_time >= timespan::zero && std::isfinite(speed), "Animation event value or smoothing is invalid");

    _tracks[numeric_cast<size_t>(track)].Events.emplace_back(Track::Event {.Type = Track::EventType::Speed, .ValueTo = speed, .StartTime = start_time, .SmoothTime = smooth_time});
}

void ModelAnimationController::AddEventWeight(int32_t track, float32_t weight, timespan start_time, timespan smooth_time)
{
    FO_VERIFY_AND_THROW(track >= 0, "Track is negative", track);
    FO_VERIFY_AND_THROW(track < numeric_cast<int32_t>(_tracks.size()), "Animation track index is outside track table bounds", track, _tracks.size());

    FO_VERIFY_AND_THROW(start_time >= timespan::zero, "Animation event start time is negative", start_time);

    FO_VERIFY_AND_THROW(smooth_time >= timespan::zero && std::isfinite(weight), "Animation event value or smoothing is invalid");

    _tracks[numeric_cast<size_t>(track)].Events.emplace_back(Track::Event {.Type = Track::EventType::Weight, .ValueTo = weight, .StartTime = start_time, .SmoothTime = smooth_time});
}

void ModelAnimationController::SetTrackEnable(int32_t track, bool enable)
{
    FO_VERIFY_AND_THROW(track >= 0, "Track is negative", track);
    FO_VERIFY_AND_THROW(track < numeric_cast<int32_t>(_tracks.size()), "Animation track index is outside track table bounds", track, _tracks.size());

    _tracks[numeric_cast<size_t>(track)].Enabled = enable;
}

void ModelAnimationController::SetTrackLooping(int32_t track, bool looping)
{
    FO_VERIFY_AND_THROW(track >= 0, "Track is negative", track);
    FO_VERIFY_AND_THROW(track < numeric_cast<int32_t>(_tracks.size()), "Animation track index is outside track table bounds", track, _tracks.size());

    _tracks[numeric_cast<size_t>(track)].Looping = looping;
}

void ModelAnimationController::SetTrackPosition(int32_t track, timespan position)
{
    FO_VERIFY_AND_THROW(track >= 0, "Track is negative", track);
    FO_VERIFY_AND_THROW(track < numeric_cast<int32_t>(_tracks.size()), "Animation track index is outside track table bounds", track, _tracks.size());

    _tracks[numeric_cast<size_t>(track)].Position = position;
}

void ModelAnimationController::SetTrackSpeed(int32_t track, float32_t speed)
{
    FO_VERIFY_AND_THROW(track >= 0, "Track is negative", track);
    FO_VERIFY_AND_THROW(track < numeric_cast<int32_t>(_tracks.size()), "Animation track index is outside track table bounds", track, _tracks.size());

    _tracks[numeric_cast<size_t>(track)].Speed = speed;
}

void ModelAnimationController::AdvanceTimeline(timespan elapsed)
{
    timespan next_events_time {checked_add(_eventsTime.nanoseconds(), elapsed.nanoseconds())};
    small_vector<TimelineState, 2> pending {};
    pending.reserve(_tracks.size());

    for (const Track& track : _tracks) {
        pending.emplace_back(TimelineState {.Enabled = track.Enabled, .Speed = track.Speed, .Weight = track.Weight, .Position = track.Position, .Events = track.Events});
    }

    for (TimelineState& track : pending) {
        if (elapsed < timespan::zero) {
            for (auto it {track.Events.begin()}; it != track.Events.end();) {
                if (next_events_time < it->StartTime) {
                    ++it;
                    continue;
                }

                timespan event_elapsed {next_events_time - it->StartTime};
                bool finished {event_elapsed >= it->SmoothTime};
                float32_t value {it->ValueTo};

                if (!finished) {
                    float32_t from {it->ValueFrom.value_or(it->Type == Track::EventType::Speed ? track.Speed : it->Type == Track::EventType::Weight ? track.Weight : 0.0f)};
                    it->ValueFrom = from;
                    value = lerp(from, it->ValueTo, event_elapsed.div<float32_t>(it->SmoothTime));
                }

                if (it->Type == Track::EventType::Enable) {
                    track.Enabled = value > 0.0f;
                }
                else if (it->Type == Track::EventType::Speed) {
                    track.Speed = value;
                }
                else {
                    track.Weight = value;
                }

                if (finished) {
                    it = track.Events.erase(it);
                }
                else {
                    ++it;
                }
            }

            FO_VERIFY_AND_THROW(std::isfinite(track.Speed) && std::isfinite(track.Weight), "Animation track resolved non-finite values", track.Speed, track.Weight);
            timespan advance {track.Enabled ? ScaleModelAnimationTime(elapsed, track.Speed) : timespan::zero};
            track.Position = timespan {checked_add(track.Position.nanoseconds(), advance.nanoseconds())};
            continue;
        }

        timespan track_time {_eventsTime};
        ApplyTrackEvents(track, track_time);

        while (track_time < next_events_time) {
            timespan next_time {next_events_time};

            for (const Track::Event& event : track.Events) {
                timespan boundary {event.StartTime};

                if (event.ValueFrom.has_value() && track_time >= event.StartTime) {
                    if (next_time < event.StartTime || event.SmoothTime > next_time - event.StartTime) {
                        continue;
                    }

                    boundary = event.StartTime + event.SmoothTime;
                }

                if (boundary > track_time) {
                    next_time = std::min(next_time, boundary);
                }
            }

            float32_t next_speed {track.Speed};

            for (const Track::Event& event : track.Events) {
                if (event.Type == Track::EventType::Speed && event.ValueFrom.has_value() && track_time >= event.StartTime) {
                    float32_t progress {next_time <= event.StartTime ? 0.0f : std::clamp((next_time - event.StartTime).div<float32_t>(event.SmoothTime), 0.0f, 1.0f)};
                    next_speed = lerp(event.ValueFrom.value(), event.ValueTo, progress);
                }
            }

            FO_VERIFY_AND_THROW(std::isfinite(track.Speed) && std::isfinite(next_speed) && std::isfinite(track.Weight), "Animation track resolved non-finite values", track.Speed, next_speed, track.Weight);

            if (track.Enabled) {
                float64_t average_speed {(numeric_cast<float64_t>(track.Speed) + numeric_cast<float64_t>(next_speed)) * 0.5};
                timespan advance {ScaleModelAnimationTime(next_time - track_time, average_speed)};
                track.Position = timespan {checked_add(track.Position.nanoseconds(), advance.nanoseconds())};
            }

            track_time = next_time;
            ApplyTrackEvents(track, track_time);
        }

        FO_VERIFY_AND_THROW(std::isfinite(track.Speed) && std::isfinite(track.Weight), "Animation track resolved non-finite values", track.Speed, track.Weight);
    }

    // Commit only after every track has advanced without overflow or invalid values
    _eventsTime = next_events_time;

    for (size_t index {0}; index < _tracks.size(); index++) {
        _tracks[index].Enabled = pending[index].Enabled;
        _tracks[index].Speed = pending[index].Speed;
        _tracks[index].Weight = pending[index].Weight;
        _tracks[index].Position = pending[index].Position;
        _tracks[index].Events = std::move(pending[index].Events);
    }
}

void ModelAnimationController::ApplyTrackEvents(TimelineState& track, timespan time)
{
    for (auto it {track.Events.begin()}; it != track.Events.end();) {
        if (!it->ValueFrom.has_value()) {
            ++it;
            continue;
        }

        if (time < it->StartTime) {
            ++it;
            continue;
        }

        timespan event_elapsed {time <= it->StartTime ? timespan::zero : time - it->StartTime};
        float32_t progress {std::clamp(event_elapsed.div<float32_t>(it->SmoothTime), 0.0f, 1.0f)};
        float32_t value {lerp(it->ValueFrom.value(), it->ValueTo, progress)};

        if (it->Type == Track::EventType::Speed) {
            track.Speed = value;
        }
        else if (it->Type == Track::EventType::Weight) {
            track.Weight = value;
        }

        if (event_elapsed >= it->SmoothTime) {
            it = track.Events.erase(it);
        }
        else {
            ++it;
        }
    }

    while (true) {
        size_t next_index {track.Events.size()};

        for (size_t index {0}; index < track.Events.size(); index++) {
            const Track::Event& event {track.Events[index]};

            if (!event.ValueFrom.has_value() && event.StartTime <= time && (next_index == track.Events.size() || event.StartTime < track.Events[next_index].StartTime)) {
                next_index = index;
            }
        }

        if (next_index == track.Events.size()) {
            break;
        }

        Track::Event event {std::move(track.Events[next_index])};
        track.Events.erase(track.Events.begin() + numeric_cast<ptrdiff_t>(next_index));

        std::erase_if(track.Events, [&](const Track::Event& active) { return active.ValueFrom.has_value() && active.Type == event.Type; });

        if (event.Type == Track::EventType::Enable) {
            track.Enabled = event.ValueTo > 0.0f;
        }
        else if (event.SmoothTime > timespan::zero && time - event.StartTime < event.SmoothTime) {
            event.ValueFrom = event.Type == Track::EventType::Speed ? track.Speed : track.Weight;
            track.Events.emplace_back(std::move(event));
        }
        else if (event.Type == Track::EventType::Speed) {
            track.Speed = event.ValueTo;
        }
        else if (event.Type == Track::EventType::Weight) {
            track.Weight = event.ValueTo;
        }
    }
}

static_assert(MODEL_ANIMATION_MAX_JOINTS == MODEL_ANIMATION_RIG_MAX_JOINTS);

template<typename T>
static auto DeserializeModelAnimationRuntimeObject(const_span<uint8_t> payload, string_view context) -> T;
static void ValidateModelAnimationRuntimeSkeleton(const ozz::animation::Skeleton& skeleton, string_view context);
static void ValidateModelAnimationRuntimeTransform(const ozz::math::Transform& transform, size_t joint_index, string_view context);
static void ValidateModelAnimationRuntimeJointList(const_span<ModelAnimationRuntimeJoint> joints, string_view context);
static void ValidateModelAnimationRuntimeRestPose(const ModelAnimationRuntimeJoint& joint, const ozz::animation::Skeleton& skeleton, uint32_t canonical_index, string_view context);
static auto ComposeModelAnimationRuntimeTransform(const ozz::math::Transform& transform) noexcept -> mat44;
static auto ConvertModelAnimationRuntimeMatrix(const mat44& matrix) noexcept -> ozz::math::Float4x4;
static auto ConvertModelAnimationRuntimeMatrix(const ozz::math::Float4x4& matrix) noexcept -> mat44;
static auto ExtractModelAnimationRuntimeTransform(ozz::span<const ozz::math::SoaTransform> locals, size_t joint_index) noexcept -> ModelAnimationRuntimeTransform;
static void ValidateModelAnimationRuntimePoseRig(const ModelAnimationRuntimeRig& rig);
static void ValidateModelAnimationRuntimeMatrix(const mat44& matrix, string_view context);
static void ValidateModelAnimationRuntimeJointMatrix(const mat44& matrix, string_view context, size_t joint_index);
static auto FindNonFiniteMatrixComponent(const mat44& matrix) noexcept -> std::optional<std::pair<mat44::length_type, mat44::length_type>>;
static void ValidateModelAnimationRuntimeProceduralRotations(const_span<ModelAnimationRuntimePose::ProceduralLocalRotation> procedural_rotations, size_t joint_count);
static void ApplyModelAnimationRuntimeProceduralRotations(const_span<ModelAnimationRuntimePose::ProceduralLocalRotation> procedural_rotations, ozz::span<ozz::math::SoaTransform> locals) noexcept;

struct ModelAnimationRuntimeResolvedTrackInput
{
    nptr<const ModelAnimationRuntimeClip> Clip {};
    bool Active {};
    bool Nearest {};
    float32_t SampleRatio {};
    float32_t Weight {};
    const_span<uint8_t> JointMask {};
};

static auto ResolveModelAnimationRuntimeTrackInput(const ModelAnimationRuntimeRig& rig, const ModelAnimationRuntimePose::TrackInput& input, size_t joint_count, string_view context) -> ModelAnimationRuntimeResolvedTrackInput;
static auto SnapModelAnimationRuntimeSampleTime(float32_t source_time, const_span<float32_t> sample_times) noexcept -> float32_t;
static auto IsModelAnimationRuntimeJointPresent(const ModelAnimationRuntimeResolvedTrackInput& track, size_t joint) noexcept -> bool;
static void SampleModelAnimationRuntimeTrack(const ModelAnimationRuntimeResolvedTrackInput& track, ozz::animation::SamplingJob::Context& context, ozz::span<ozz::math::SoaTransform> locals);
static void BlendModelAnimationRuntimeTracks(const array<ModelAnimationRuntimeResolvedTrackInput, 2>& tracks, size_t joint_count, ozz::span<const ozz::math::SoaTransform> rest_pose, ozz::span<const ozz::math::SoaTransform> track_locals0, ozz::span<const ozz::math::SoaTransform> track_locals1, ozz::span<ozz::math::SimdFloat4> joint_weights0, ozz::span<ozz::math::SimdFloat4> joint_weights1, ozz::span<ozz::math::SoaTransform> output);
static void SelectModelAnimationRuntimeJoints(const array<ModelAnimationRuntimeResolvedTrackInput, 2>& tracks, size_t joint_count, ozz::span<const ozz::math::SoaTransform> fallback, ozz::span<const ozz::math::SoaTransform> source, ozz::span<ozz::math::SoaTransform> output);

class ModelAnimationRuntimeClip::Impl final
{
public:
    Impl(string source_file, string clip_name, uint64_t source_signature, ozz::animation::Animation animation, ModelAnimationJointRemap joint_remap, vector<ModelAnimationEvent> events) :
        SourceFile {std::move(source_file)},
        ClipName {std::move(clip_name)},
        SourceSignature {source_signature},
        Duration {animation.duration()},
        Animation {std::move(animation)},
        JointRemap {std::move(joint_remap)},
        Events {std::move(events)}
    {
    }

    string SourceFile {};
    string ClipName {};
    uint64_t SourceSignature {};
    float32_t Duration {};
    ozz::animation::Animation Animation {};
    ModelAnimationJointRemap JointRemap {};
    vector<ModelAnimationEvent> Events {};
};

class ModelAnimationRuntimeRig::Impl final
{
public:
    Impl(uint64_t rig_signature, uint64_t cache_signature, ozz::animation::Skeleton skeleton, ModelAnimationJointRemap base_joint_remap, vector<ModelAnimationRuntimeClip> clips, vector<ModelAnimationRigBinding> bindings) :
        RigSignature {rig_signature},
        CacheSignature {cache_signature},
        JointCount {numeric_cast<size_t>(skeleton.num_joints())},
        Skeleton {std::move(skeleton)},
        BaseJointRemap {std::move(base_joint_remap)},
        Clips {std::move(clips)}
    {
        Bindings.reserve(bindings.size());

        for (const ModelAnimationRigBinding& binding : bindings) {
            Bindings.emplace_back(ModelAnimationRuntimeBinding {binding.StateAnim, binding.ActionAnim, binding.ClipIndex, binding.Reversed});
        }
    }

    uint64_t RigSignature {};
    uint64_t CacheSignature {};
    size_t JointCount {};
    ozz::animation::Skeleton Skeleton {};
    ModelAnimationJointRemap BaseJointRemap {};
    vector<ModelAnimationRuntimeClip> Clips {};
    vector<ModelAnimationRuntimeBinding> Bindings {};
};

class ModelAnimationRuntimeAccess final
{
public:
    static auto CreateClip(string source_file, string clip_name, uint64_t source_signature, ozz::animation::Animation animation, ModelAnimationJointRemap joint_remap, vector<ModelAnimationEvent> events) -> ModelAnimationRuntimeClip { return ModelAnimationRuntimeClip {safe_alloc::make_unique<ModelAnimationRuntimeClip::Impl>(std::move(source_file), std::move(clip_name), source_signature, std::move(animation), std::move(joint_remap), std::move(events))}; }

    static auto CreateRig(uint64_t rig_signature, uint64_t cache_signature, ozz::animation::Skeleton skeleton, ModelAnimationJointRemap base_joint_remap, vector<ModelAnimationRuntimeClip> clips, vector<ModelAnimationRigBinding> bindings) -> unique_ptr<ModelAnimationRuntimeRig>
    {
        ValidateModelAnimationRuntimeSkeleton(skeleton, "runtime rig");
        auto rig {safe_alloc::make_unique<ModelAnimationRuntimeRig>(safe_alloc::make_unique<ModelAnimationRuntimeRig::Impl>(rig_signature, cache_signature, std::move(skeleton), std::move(base_joint_remap), std::move(clips), std::move(bindings)))};
        ValidateModelAnimationRuntimePoseRig(*rig);
        return rig;
    }

    static auto GetAnimation(const ModelAnimationRuntimeClip& clip) noexcept -> const ozz::animation::Animation& { return clip._impl->Animation; }

    static auto GetJointRemap(const ModelAnimationRuntimeClip& clip) noexcept -> const ModelAnimationJointRemap& { return clip._impl->JointRemap; }

    static auto GetSkeleton(const ModelAnimationRuntimeRig& rig) noexcept -> const ozz::animation::Skeleton& { return rig._impl->Skeleton; }

    static auto GetBaseJointRemap(const ModelAnimationRuntimeRig& rig) noexcept -> const ModelAnimationJointRemap& { return rig._impl->BaseJointRemap; }
};

class ModelAnimationRuntimePose::Impl final
{
    friend class ModelAnimationRuntimePose;

public:
    explicit Impl(ptr<const ModelAnimationRuntimeRig> rig);
    Impl(const Impl&) = delete;
    Impl(Impl&&) noexcept = delete;
    auto operator=(const Impl&) = delete;
    auto operator=(Impl&&) noexcept = delete;
    ~Impl() = default;

private:
    ptr<const ModelAnimationRuntimeRig> _rig;
    ozz::animation::SamplingJob::Context _bodyContext0 {};
    ozz::animation::SamplingJob::Context _bodyContext1 {};
    ozz::animation::SamplingJob::Context _movementContext0 {};
    ozz::animation::SamplingJob::Context _movementContext1 {};
    ozz::vector<ozz::math::SoaTransform> _bodyTrackLocals0 {};
    ozz::vector<ozz::math::SoaTransform> _bodyTrackLocals1 {};
    ozz::vector<ozz::math::SoaTransform> _movementTrackLocals0 {};
    ozz::vector<ozz::math::SoaTransform> _movementTrackLocals1 {};
    ozz::vector<ozz::math::SoaTransform> _bodyLocals {};
    ozz::vector<ozz::math::SoaTransform> _movementLocals {};
    ozz::vector<ozz::math::SoaTransform> _finalLocals {};
    ozz::vector<ozz::math::SimdFloat4> _jointWeights0 {};
    ozz::vector<ozz::math::SimdFloat4> _jointWeights1 {};
    ozz::vector<ozz::math::Float4x4> _modelMatrices {};
    ozz::math::Float4x4 _rootMatrix {ozz::math::Float4x4::identity()};
    vector<mat44> _worldMatrices {};
};

ModelAnimationRuntimePose::Impl::Impl(ptr<const ModelAnimationRuntimeRig> rig) :
    _rig {rig}
{
    InitializeModelAnimationMemory();
    const ozz::animation::Skeleton& skeleton {ModelAnimationRuntimeAccess::GetSkeleton(*rig)};
    size_t joint_count {numeric_cast<size_t>(skeleton.num_joints())};
    size_t soa_joint_count {numeric_cast<size_t>(skeleton.num_soa_joints())};
    _bodyContext0.Resize(skeleton.num_joints());
    _bodyContext1.Resize(skeleton.num_joints());
    _movementContext0.Resize(skeleton.num_joints());
    _movementContext1.Resize(skeleton.num_joints());
    _bodyTrackLocals0.resize(soa_joint_count);
    _bodyTrackLocals1.resize(soa_joint_count);
    _movementTrackLocals0.resize(soa_joint_count);
    _movementTrackLocals1.resize(soa_joint_count);
    _bodyLocals.resize(soa_joint_count);
    _movementLocals.resize(soa_joint_count);
    _finalLocals.resize(soa_joint_count);
    _jointWeights0.resize(soa_joint_count);
    _jointWeights1.resize(soa_joint_count);
    _modelMatrices.resize(joint_count);
    _worldMatrices.resize(joint_count);
}

auto BuildModelPoseJointNameIndex(const_span<hstring> runtime_names, string_view context) -> unordered_map<hstring, uint32_t>
{
    unordered_map<hstring, uint32_t> joint_indexes {};
    joint_indexes.reserve(runtime_names.size());

    for (size_t joint_index {0}; joint_index < runtime_names.size(); joint_index++) {
        hstring runtime_name {runtime_names[joint_index]};

        if (runtime_name && !joint_indexes.emplace(runtime_name, numeric_cast<uint32_t>(joint_index)).second) {
            throw ModelAnimationRuntimeException("Model has duplicate runtime lookup name", context, runtime_name);
        }
    }

    return joint_indexes;
}

auto ResolveModelPoseJointLinks(const unordered_map<hstring, uint32_t>& parent_joint_indexes, const_span<hstring> child_runtime_names) -> vector<ModelPoseJointLink>
{
    vector<ModelPoseJointLink> links {};
    links.reserve(child_runtime_names.size());

    for (size_t child_joint_index {0}; child_joint_index < child_runtime_names.size(); child_joint_index++) {
        auto parent_joint_it {parent_joint_indexes.find(child_runtime_names[child_joint_index])};

        if (parent_joint_it != parent_joint_indexes.end()) {
            links.emplace_back(ModelPoseJointLink {parent_joint_it->second, numeric_cast<uint32_t>(child_joint_index)});
        }
    }

    return links;
}

void BuildModelRestWorldMatrices(const_span<ModelPoseJoint> joints, const mat44& root_matrix, span<mat44> world_matrices, const_span<ModelPoseJointLink> links, const_span<mat44> parent_world)
{
    if (joints.empty()) {
        throw ModelAnimationRuntimeException("Rest-pose hierarchy has no joints");
    }
    if (world_matrices.size() != joints.size()) {
        throw ModelAnimationRuntimeException("Rest-pose output matrix count does not match joint count", world_matrices.size(), joints.size());
    }

    ValidateModelAnimationRuntimeMatrix(root_matrix, "rest-pose root matrix");

    for (size_t joint_index {0}; joint_index < joints.size(); joint_index++) {
        const ModelPoseJoint& joint {joints[joint_index]};
        ValidateModelAnimationRuntimeJointMatrix(joint.RestLocalTransform, "rest-pose local matrix at joint", joint_index);

        if ((joint_index == 0 && joint.ParentIndex != -1) || (joint_index != 0 && (joint.ParentIndex < 0 || numeric_cast<size_t>(joint.ParentIndex) >= joint_index))) {
            throw ModelAnimationRuntimeException("Rest-pose joint has invalid parent; joints must be in parent-before-child order", joint_index, joint.ParentIndex);
        }
    }

    for (size_t i {0}; i < links.size(); i++) {
        if (links[i].ParentJointIndex >= parent_world.size() || links[i].ChildJointIndex >= joints.size() || (i != 0 && links[i - 1].ChildJointIndex >= links[i].ChildJointIndex)) {
            throw ModelAnimationRuntimeException("Invalid rest-pose joint link", i, links[i].ParentJointIndex, links[i].ChildJointIndex);
        }
    }

    // A linked joint already has its final transform. Its unlinked descendants inherit it in this same pass
    size_t link_index {0};

    for (size_t joint_index {0}; joint_index < joints.size(); joint_index++) {
        mat44 world_matrix;

        if (link_index < links.size() && links[link_index].ChildJointIndex == joint_index) {
            world_matrix = parent_world[numeric_cast<size_t>(links[link_index].ParentJointIndex)];
            link_index++;
        }
        else {
            const ModelPoseJoint& joint {joints[joint_index]};
            const mat44& parent_matrix {joint.ParentIndex >= 0 ? world_matrices[numeric_cast<size_t>(joint.ParentIndex)] : root_matrix};
            world_matrix = parent_matrix * joint.RestLocalTransform;
        }

        ValidateModelAnimationRuntimeJointMatrix(world_matrix, "rest-pose world matrix at joint", joint_index);
        world_matrices[joint_index] = world_matrix;
    }
}

ModelAnimationRuntimeClip::ModelAnimationRuntimeClip(unique_ptr<Impl> impl) :
    _impl {std::move(impl)}
{
}

ModelAnimationRuntimeClip::ModelAnimationRuntimeClip(ModelAnimationRuntimeClip&&) noexcept = default;
ModelAnimationRuntimeClip::~ModelAnimationRuntimeClip() = default;

auto ModelAnimationRuntimeClip::GetSourceFile() const noexcept -> string_view
{
    return _impl->SourceFile;
}

auto ModelAnimationRuntimeClip::GetClipName() const noexcept -> string_view
{
    return _impl->ClipName;
}

auto ModelAnimationRuntimeClip::GetSourceSignature() const noexcept -> uint64_t
{
    return _impl->SourceSignature;
}

auto ModelAnimationRuntimeClip::GetDuration() const noexcept -> float32_t
{
    return _impl->Duration;
}

auto ModelAnimationRuntimeClip::GetJointPresence() const noexcept -> const_span<uint8_t>
{
    return _impl->JointRemap.CanonicalJointPresent;
}

auto ModelAnimationRuntimeClip::GetEvents() const noexcept -> const_span<ModelAnimationEvent>
{
    return _impl->Events;
}

ModelAnimationRuntimeRig::ModelAnimationRuntimeRig(unique_ptr<Impl> impl) :
    _impl {std::move(impl)}
{
}

ModelAnimationRuntimeRig::ModelAnimationRuntimeRig(ModelAnimationRuntimeRig&&) noexcept = default;
ModelAnimationRuntimeRig::~ModelAnimationRuntimeRig() = default;

auto ModelAnimationRuntimeRig::GetRigSignature() const noexcept -> uint64_t
{
    return _impl->RigSignature;
}

auto ModelAnimationRuntimeRig::GetCacheSignature() const noexcept -> uint64_t
{
    return _impl->CacheSignature;
}

auto ModelAnimationRuntimeRig::GetJointCount() const noexcept -> size_t
{
    return _impl->JointCount;
}

auto ModelAnimationRuntimeRig::GetJointName(size_t index) const -> string_view
{
    auto joint_names {_impl->Skeleton.joint_names()};
    FO_VERIFY_AND_THROW(index < joint_names.size(), "Model animation runtime joint index is outside the rig", index, joint_names.size());
    return joint_names[index];
}

auto ModelAnimationRuntimeRig::GetJointParentIndex(size_t index) const -> int32_t
{
    auto joint_parents {_impl->Skeleton.joint_parents()};
    FO_VERIFY_AND_THROW(index < joint_parents.size(), "Model animation runtime joint index is outside the rig", index, joint_parents.size());
    return joint_parents[index];
}

auto ModelAnimationRuntimeRig::GetBaseJointMapping() const noexcept -> const_span<uint32_t>
{
    return _impl->BaseJointRemap.SourceToCanonicalJointIndices;
}

auto ModelAnimationRuntimeRig::GetBaseJointPresence() const noexcept -> const_span<uint8_t>
{
    return _impl->BaseJointRemap.CanonicalJointPresent;
}

auto ModelAnimationRuntimeRig::GetClipCount() const noexcept -> size_t
{
    return _impl->Clips.size();
}

auto ModelAnimationRuntimeRig::GetClip(size_t index) const -> const ModelAnimationRuntimeClip&
{
    FO_VERIFY_AND_THROW(index < _impl->Clips.size(), "Animation runtime clip index is outside the rig", index, _impl->Clips.size());
    return _impl->Clips[index];
}

auto ModelAnimationRuntimeRig::FindClip(string_view source_file, string_view clip_name) const noexcept -> nptr<const ModelAnimationRuntimeClip>
{
    for (const ModelAnimationRuntimeClip& clip : _impl->Clips) {
        if (clip.GetSourceFile() == source_file && clip.GetClipName() == clip_name) {
            return &clip;
        }
    }

    return nullptr;
}

auto ModelAnimationRuntimeRig::GetBindings() const noexcept -> const_span<ModelAnimationRuntimeBinding>
{
    return _impl->Bindings;
}

auto ModelAnimationRuntimeRig::FindBinding(int32_t state_anim, int32_t action_anim) const noexcept -> nptr<const ModelAnimationRuntimeBinding>
{
    for (const ModelAnimationRuntimeBinding& binding : _impl->Bindings) {
        if (binding.StateAnim == state_anim && binding.ActionAnim == action_anim) {
            return &binding;
        }
    }

    return nullptr;
}

ModelAnimationRuntimePose::ModelAnimationRuntimePose(ptr<const ModelAnimationRuntimeRig> rig) :
    _impl {safe_alloc::make_unique<Impl>(rig)}
{
    ResetLocalsToRestPose();
    BuildModelMatrices(mat44 {1.0f});
}

ModelAnimationRuntimePose::~ModelAnimationRuntimePose() = default;

auto ModelAnimationRuntimePose::GetJointCount() const noexcept -> size_t
{
    return _impl->_worldMatrices.size();
}

auto ModelAnimationRuntimePose::GetBodyLocalTransform(size_t joint_index) const -> ModelAnimationRuntimeTransform
{
    FO_VERIFY_AND_THROW(joint_index < GetJointCount(), "Body-local animation joint index is outside the pose", joint_index, GetJointCount());
    return ExtractModelAnimationRuntimeTransform(ozz::make_span(_impl->_bodyLocals), joint_index);
}

auto ModelAnimationRuntimePose::GetFinalLocalTransform(size_t joint_index) const -> ModelAnimationRuntimeTransform
{
    FO_VERIFY_AND_THROW(joint_index < GetJointCount(), "Final-local animation joint index is outside the pose", joint_index, GetJointCount());
    return ExtractModelAnimationRuntimeTransform(ozz::make_span(_impl->_finalLocals), joint_index);
}

auto ModelAnimationRuntimePose::GetWorldMatrices() const noexcept -> const_span<mat44>
{
    return _impl->_worldMatrices;
}

void ModelAnimationRuntimePose::ResetLocalsToRestPose()
{
    ozz::span<const ozz::math::SoaTransform> rest_poses {ModelAnimationRuntimeAccess::GetSkeleton(*_impl->_rig).joint_rest_poses()};
    auto reset_locals {[rest_poses](ozz::vector<ozz::math::SoaTransform>& locals) { std::copy(rest_poses.begin(), rest_poses.end(), locals.begin()); }};
    reset_locals(_impl->_bodyTrackLocals0);
    reset_locals(_impl->_bodyTrackLocals1);
    reset_locals(_impl->_movementTrackLocals0);
    reset_locals(_impl->_movementTrackLocals1);
    reset_locals(_impl->_bodyLocals);
    reset_locals(_impl->_movementLocals);
    reset_locals(_impl->_finalLocals);
    _impl->_bodyContext0.Invalidate();
    _impl->_bodyContext1.Invalidate();
    _impl->_movementContext0.Invalidate();
    _impl->_movementContext1.Invalidate();
}

void ModelAnimationRuntimePose::BuildModelMatrices(const mat44& root_matrix)
{
    ValidateModelAnimationRuntimeMatrix(root_matrix, "root matrix");

    _impl->_rootMatrix = ConvertModelAnimationRuntimeMatrix(root_matrix);
    ozz::animation::LocalToModelJob local_to_model_job {};
    local_to_model_job.skeleton = &ModelAnimationRuntimeAccess::GetSkeleton(*_impl->_rig);
    local_to_model_job.root = &_impl->_rootMatrix;
    local_to_model_job.input = ozz::make_span(_impl->_finalLocals);
    local_to_model_job.output = ozz::make_span(_impl->_modelMatrices);
    bool local_to_model_done {local_to_model_job.Run()};
    FO_STRONG_ASSERT(local_to_model_done, "Invalid animation runtime pose local-to-model job");

    for (size_t joint {0}; joint < _impl->_modelMatrices.size(); joint++) {
        _impl->_worldMatrices[joint] = ConvertModelAnimationRuntimeMatrix(_impl->_modelMatrices[joint]);
    }
}

void ModelAnimationRuntimePose::Evaluate(const array<TrackInput, 2>& body_tracks, const array<TrackInput, 2>& movement_tracks, const mat44& root_matrix, const_span<ProceduralLocalRotation> procedural_rotations)
{
    FO_TRACE_ZONE(Model);

    ValidateModelAnimationRuntimeMatrix(root_matrix, "root matrix");
    size_t joint_count {GetJointCount()};
    ValidateModelAnimationRuntimeProceduralRotations(procedural_rotations, joint_count);
    array<ModelAnimationRuntimeResolvedTrackInput, 2> resolved_body {
        ResolveModelAnimationRuntimeTrackInput(*_impl->_rig, body_tracks[0], joint_count, "body track 0"),
        ResolveModelAnimationRuntimeTrackInput(*_impl->_rig, body_tracks[1], joint_count, "body track 1"),
    };
    array<ModelAnimationRuntimeResolvedTrackInput, 2> resolved_movement {
        ResolveModelAnimationRuntimeTrackInput(*_impl->_rig, movement_tracks[0], joint_count, "movement track 0"),
        ResolveModelAnimationRuntimeTrackInput(*_impl->_rig, movement_tracks[1], joint_count, "movement track 1"),
    };

    SampleModelAnimationRuntimeTrack(resolved_body[0], _impl->_bodyContext0, ozz::make_span(_impl->_bodyTrackLocals0));
    SampleModelAnimationRuntimeTrack(resolved_body[1], _impl->_bodyContext1, ozz::make_span(_impl->_bodyTrackLocals1));
    BlendModelAnimationRuntimeTracks(resolved_body, joint_count, ModelAnimationRuntimeAccess::GetSkeleton(*_impl->_rig).joint_rest_poses(), ozz::make_span(_impl->_bodyTrackLocals0), ozz::make_span(_impl->_bodyTrackLocals1), ozz::make_span(_impl->_jointWeights0), ozz::make_span(_impl->_jointWeights1), ozz::make_span(_impl->_bodyLocals));

    SampleModelAnimationRuntimeTrack(resolved_movement[0], _impl->_movementContext0, ozz::make_span(_impl->_movementTrackLocals0));
    SampleModelAnimationRuntimeTrack(resolved_movement[1], _impl->_movementContext1, ozz::make_span(_impl->_movementTrackLocals1));
    auto movement {ozz::make_span(resolved_movement[0].Active ? _impl->_movementTrackLocals0 : _impl->_movementTrackLocals1)};

    if (resolved_movement[0].Active && resolved_movement[1].Active) {
        BlendModelAnimationRuntimeTracks(resolved_movement, joint_count, ModelAnimationRuntimeAccess::GetSkeleton(*_impl->_rig).joint_rest_poses(), ozz::make_span(_impl->_movementTrackLocals0), ozz::make_span(_impl->_movementTrackLocals1), ozz::make_span(_impl->_jointWeights0), ozz::make_span(_impl->_jointWeights1), ozz::make_span(_impl->_movementLocals));
        movement = ozz::make_span(_impl->_movementLocals);
    }

    SelectModelAnimationRuntimeJoints(resolved_movement, joint_count, ozz::make_span(_impl->_bodyLocals), movement, ozz::make_span(_impl->_finalLocals));

    // Keep the final blend normalization even for joints without a movement channel
    for (auto& local : _impl->_finalLocals) {
        local.rotation = ozz::math::NormalizeEst(local.rotation);
    }

    ApplyModelAnimationRuntimeProceduralRotations(procedural_rotations, ozz::make_span(_impl->_finalLocals));
    BuildModelMatrices(root_matrix);
}

auto ModelAnimationRuntimePose::SolveTwoBoneIk(const TwoBoneIkChain& chain, vec3 target) -> bool
{
    FO_TRACE_ZONE(Model);

    size_t joint_count {GetJointCount()};

    if (chain.StartJoint >= joint_count || chain.MidJoint >= joint_count || chain.EndJoint >= joint_count) {
        throw ModelAnimationRuntimeException("Animation runtime pose IK chain joint is outside joint range", chain.StartJoint, chain.MidJoint, chain.EndJoint, joint_count);
    }
    if (!std::isfinite(target.x) || !std::isfinite(target.y) || !std::isfinite(target.z)) {
        throw ModelAnimationRuntimeException("Animation runtime pose IK target is not finite", chain.EndJoint);
    }

    // The root carries the frame scale and camera tilt; solving in the skeleton's own space keeps the chain orthonormal
    mat44 root_matrix {ConvertModelAnimationRuntimeMatrix(_impl->_rootMatrix)};
    mat44 root_inverse {glm::inverse(root_matrix)};
    mat44 start_matrix {root_inverse * _impl->_worldMatrices[chain.StartJoint]};
    mat44 mid_matrix {root_inverse * _impl->_worldMatrices[chain.MidJoint]};
    mat44 end_matrix {root_inverse * _impl->_worldMatrices[chain.EndJoint]};
    vec3 start_pos {start_matrix[3]};
    vec3 mid_pos {mid_matrix[3]};
    vec3 end_pos {end_matrix[3]};
    vec3 local_target {root_inverse * glm::vec4 {target, 1.0f}};

    // The evaluated pose defines the bend: its plane normal is the hinge axis and the elbow side is the pole
    vec3 bend_normal {glm::cross(mid_pos - start_pos, end_pos - mid_pos)};
    vec3 start_to_end {end_pos - start_pos};
    float32_t start_to_end_length_sq {glm::dot(start_to_end, start_to_end)};

    if (glm::dot(bend_normal, bend_normal) < 1.0e-12f || start_to_end_length_sq < 1.0e-12f) {
        return false;
    }

    vec3 mid_on_line {start_pos + start_to_end * (glm::dot(mid_pos - start_pos, start_to_end) / start_to_end_length_sq)};
    vec3 pole {glm::normalize(mid_pos - mid_on_line)};
    vec3 mid_axis {glm::normalize(vec3 {glm::inverse(mid_matrix) * glm::vec4 {-glm::normalize(bend_normal), 0.0f}})};

    ozz::math::Float4x4 ozz_start {ConvertModelAnimationRuntimeMatrix(start_matrix)};
    ozz::math::Float4x4 ozz_mid {ConvertModelAnimationRuntimeMatrix(mid_matrix)};
    ozz::math::Float4x4 ozz_end {ConvertModelAnimationRuntimeMatrix(end_matrix)};
    ozz::math::SimdQuaternion start_correction {};
    ozz::math::SimdQuaternion mid_correction {};
    bool reached {false};

    ozz::animation::IKTwoBoneJob ik_job {};
    ik_job.target = ozz::math::simd_float4::Load(local_target.x, local_target.y, local_target.z, 1.0f);
    ik_job.mid_axis = ozz::math::simd_float4::Load(mid_axis.x, mid_axis.y, mid_axis.z, 0.0f);
    ik_job.pole_vector = ozz::math::simd_float4::Load(pole.x, pole.y, pole.z, 0.0f);
    ik_job.start_joint = &ozz_start;
    ik_job.mid_joint = &ozz_mid;
    ik_job.end_joint = &ozz_end;
    ik_job.start_joint_correction = &start_correction;
    ik_job.mid_joint_correction = &mid_correction;
    ik_job.reached = &reached;
    bool ik_done {ik_job.Run()};
    FO_STRONG_ASSERT(ik_done, "Invalid animation runtime two-bone IK job", chain.StartJoint, chain.MidJoint, chain.EndJoint);

    auto apply_correction {[this](size_t joint_index, const ozz::math::SimdQuaternion& correction) {
        ozz::math::SoaTransform& local {_impl->_finalLocals[joint_index / 4]};
        size_t lane {joint_index % 4};
        array<float32_t, 4> correction_xyzw {};
        array<float32_t, 4> rotation_x {};
        array<float32_t, 4> rotation_y {};
        array<float32_t, 4> rotation_z {};
        array<float32_t, 4> rotation_w {};
        ozz::math::StorePtrU(correction.xyzw, correction_xyzw.data());
        ozz::math::StorePtrU(local.rotation.x, rotation_x.data());
        ozz::math::StorePtrU(local.rotation.y, rotation_y.data());
        ozz::math::StorePtrU(local.rotation.z, rotation_z.data());
        ozz::math::StorePtrU(local.rotation.w, rotation_w.data());

        quaternion sampled_rotation {rotation_w[lane], rotation_x[lane], rotation_y[lane], rotation_z[lane]};
        quaternion local_correction {correction_xyzw[3], correction_xyzw[0], correction_xyzw[1], correction_xyzw[2]};
        quaternion corrected_rotation {glm::normalize(sampled_rotation * local_correction)};
        rotation_x[lane] = corrected_rotation.x;
        rotation_y[lane] = corrected_rotation.y;
        rotation_z[lane] = corrected_rotation.z;
        rotation_w[lane] = corrected_rotation.w;

        local.rotation.x = ozz::math::simd_float4::LoadPtrU(rotation_x.data());
        local.rotation.y = ozz::math::simd_float4::LoadPtrU(rotation_y.data());
        local.rotation.z = ozz::math::simd_float4::LoadPtrU(rotation_z.data());
        local.rotation.w = ozz::math::simd_float4::LoadPtrU(rotation_w.data());
    }};

    apply_correction(chain.StartJoint, start_correction);
    apply_correction(chain.MidJoint, mid_correction);

    // Only the chain's subtree moved; its ancestors keep the matrices of the evaluated pose
    ozz::animation::LocalToModelJob local_to_model_job {};
    local_to_model_job.skeleton = &ModelAnimationRuntimeAccess::GetSkeleton(*_impl->_rig);
    local_to_model_job.root = &_impl->_rootMatrix;
    local_to_model_job.input = ozz::make_span(_impl->_finalLocals);
    local_to_model_job.output = ozz::make_span(_impl->_modelMatrices);
    local_to_model_job.from = numeric_cast<int32_t>(chain.StartJoint);
    bool local_to_model_done {local_to_model_job.Run()};
    FO_STRONG_ASSERT(local_to_model_done, "Invalid animation runtime IK local-to-model job", chain.StartJoint);

    for (size_t joint {0}; joint < _impl->_modelMatrices.size(); joint++) {
        _impl->_worldMatrices[joint] = ConvertModelAnimationRuntimeMatrix(_impl->_modelMatrices[joint]);
    }

    return reached;
}

void ModelAnimationRuntimePose::OverrideWorldMatrix(size_t joint_index, const mat44& world_matrix)
{
    if (joint_index >= GetJointCount()) {
        throw ModelAnimationRuntimeException("Animation runtime pose world override joint is outside joint range", joint_index, GetJointCount());
    }

    ValidateModelAnimationRuntimeMatrix(world_matrix, "world override matrix");
    ozz::math::Float4x4 ozz_world_matrix {ConvertModelAnimationRuntimeMatrix(world_matrix)};
    _impl->_modelMatrices[joint_index] = ozz_world_matrix;
    _impl->_worldMatrices[joint_index] = world_matrix;
}

auto LoadModelAnimationRuntimeRig(const_span<uint8_t> data, string_view model_description, string_view base_model, bool nearest_sampling) -> unique_ptr<ModelAnimationRuntimeRig>
{
    FO_TRACE_ZONE(Model);

    InitializeModelAnimationMemory();
    ModelAnimationRigData rig_data {};

    try {
        rig_data = ReadModelAnimationRigData(data, model_description);
    }
    catch (const ModelAnimationRigDataException& ex) {
        throw ModelAnimationRuntimeException("Can't load animation rig data", model_description, ex.what());
    }

    if (rig_data.Skeleton.Metadata.SourceAsset != model_description) {
        throw ModelAnimationRuntimeException("Animation rig skeleton source does not match model description", rig_data.Skeleton.Metadata.SourceAsset, model_description);
    }
    if (rig_data.BaseJointRemap.Metadata.SourceAsset != base_model) {
        throw ModelAnimationRuntimeException("Animation rig base-remap source does not match model", rig_data.BaseJointRemap.Metadata.SourceAsset, base_model, model_description);
    }

    ozz::animation::Skeleton skeleton {DeserializeModelAnimationRuntimeObject<ozz::animation::Skeleton>(rig_data.Skeleton.Payload, strex("canonical skeleton for '{}'", model_description))};
    uint32_t canonical_joint_count {numeric_cast<uint32_t>(skeleton.num_joints())};
    ModelAnimationJointRemap base_joint_remap {};

    try {
        base_joint_remap = ReadModelAnimationJointRemapPayload(rig_data.BaseJointRemap.Payload, strex("base joint remap for '{}'", model_description));
    }
    catch (const ModelAnimationRigDataException& ex) {
        throw ModelAnimationRuntimeException("Can't load base joint remap", model_description, ex.what());
    }

    if (base_joint_remap.CanonicalJointCount != canonical_joint_count || base_joint_remap.Duration != 0.0f || !base_joint_remap.NearestSampleTimes.empty()) {
        throw ModelAnimationRuntimeException("Invalid base joint remap: joint count, duration, or nearest-time set does not match the skeleton", model_description, base_joint_remap.CanonicalJointCount, base_joint_remap.Duration, base_joint_remap.NearestSampleTimes.size(), canonical_joint_count);
    }

    vector<ModelAnimationRuntimeClip> clips {};
    clips.reserve(rig_data.Clips.size());

    for (ModelAnimationRigClipData& clip_data : rig_data.Clips) {
        const string& source_file {clip_data.Animation.Metadata.SourceAsset};
        const string& clip_name {clip_data.Animation.Metadata.ObjectName};
        string clip_context {static_cast<string&&>(strex("animation '{}#{}' for '{}'", source_file, clip_name, model_description))};
        ozz::animation::Animation animation {DeserializeModelAnimationRuntimeObject<ozz::animation::Animation>(clip_data.Animation.Payload, clip_context)};
        ModelAnimationJointRemap joint_remap {};

        try {
            joint_remap = ReadModelAnimationJointRemapPayload(clip_data.JointRemap.Payload, clip_context);
        }
        catch (const ModelAnimationRigDataException& ex) {
            throw ModelAnimationRuntimeException("Can't load joint remap", clip_context, ex.what());
        }

        if (animation.num_tracks() != skeleton.num_joints()) {
            throw ModelAnimationRuntimeException("Ozz animation track count does not match canonical skeleton joint count", clip_context, animation.num_tracks(), skeleton.num_joints());
        }
        if (!std::isfinite(animation.duration()) || animation.duration() <= 0.0f || !std::isfinite(1.0f / animation.duration())) {
            throw ModelAnimationRuntimeException("Ozz animation has invalid duration", clip_context, animation.duration());
        }
        if (animation.name() == nullptr || string_view {animation.name()} != clip_name) {
            throw ModelAnimationRuntimeException("Ozz animation contains an unexpected object name", clip_context, animation.name() != nullptr ? animation.name() : "<null>");
        }
        if (joint_remap.CanonicalJointCount != canonical_joint_count || joint_remap.Duration != animation.duration()) {
            throw ModelAnimationRuntimeException("Ozz animation remap canonical joint count and duration do not match expected values", clip_context, joint_remap.CanonicalJointCount, joint_remap.Duration, canonical_joint_count, animation.duration());
        }

        bool has_nearest_timeline {!joint_remap.NearestSampleTimes.empty()};

        if (has_nearest_timeline != nearest_sampling) {
            throw ModelAnimationRuntimeException("Ozz animation nearest-sampling timeline does not match the model interpolation policy", clip_context);
        }

        clips.emplace_back(ModelAnimationRuntimeAccess::CreateClip(source_file, clip_name, clip_data.Animation.Metadata.SourceSignature, std::move(animation), std::move(joint_remap), std::move(clip_data.Events)));
    }

    return ModelAnimationRuntimeAccess::CreateRig(rig_data.RigSignature, rig_data.CacheSignature, std::move(skeleton), std::move(base_joint_remap), std::move(clips), std::move(rig_data.Bindings));
}

void ValidateModelAnimationRuntimeBaseJoints(const ModelAnimationRuntimeRig& rig, const_span<ModelAnimationRuntimeJoint> source_joints, string_view context)
{
    FO_TRACE_ZONE(Model);

    ValidateModelAnimationRuntimeJointList(source_joints, context);
    const ModelAnimationJointRemap& remap {ModelAnimationRuntimeAccess::GetBaseJointRemap(rig)};

    if (source_joints.size() != remap.SourceToCanonicalJointIndices.size()) {
        throw ModelAnimationRuntimeException("Animation base-joint remap count does not match source hierarchy count", remap.SourceToCanonicalJointIndices.size(), source_joints.size(), context);
    }

    const ozz::animation::Skeleton& skeleton {ModelAnimationRuntimeAccess::GetSkeleton(rig)};
    ozz::span<const char* const> canonical_names {skeleton.joint_names()};
    ozz::span<const int16_t> canonical_parents {skeleton.joint_parents()};

    for (size_t source_index {0}; source_index < source_joints.size(); source_index++) {
        const ModelAnimationRuntimeJoint& source_joint {source_joints[source_index]};
        uint32_t canonical_index {remap.SourceToCanonicalJointIndices[source_index]};

        if (source_joint.Name != canonical_names[canonical_index]) {
            throw ModelAnimationRuntimeException("Animation base-joint name mismatch between source and canonical joint", source_index, context, source_joint.Name, canonical_names[canonical_index], canonical_index);
        }

        int16_t canonical_parent {canonical_parents[canonical_index]};

        if (source_joint.ParentIndex < 0) {
            if (canonical_parent != ozz::animation::Skeleton::kNoParent) {
                throw ModelAnimationRuntimeException("Animation base root maps to a canonical joint that has a parent", source_joint.Name, context, canonical_index, canonical_parent);
            }
        }
        else {
            uint32_t mapped_parent {remap.SourceToCanonicalJointIndices[numeric_cast<size_t>(source_joint.ParentIndex)]};

            if (canonical_parent < 0 || mapped_parent != numeric_cast<uint32_t>(canonical_parent)) {
                throw ModelAnimationRuntimeException("Animation base-joint parent mismatch between mapped source parent and canonical parent", source_joint.Name, source_index, context, source_joint.ParentIndex, mapped_parent, canonical_parent);
            }
        }

        ValidateModelAnimationRuntimeRestPose(source_joint, skeleton, canonical_index, context);
    }
}

auto ResolveModelAnimationRuntimeCanonicalJoints(const ModelAnimationRuntimeRig& rig, const_span<ModelAnimationRuntimeJoint> hierarchy_joints, string_view context) -> vector<uint32_t>
{
    FO_TRACE_ZONE(Model);

    ValidateModelAnimationRuntimeJointList(hierarchy_joints, context);
    map<pair<int32_t, string_view>, uint32_t> hierarchy_index_by_parent_and_name {};

    for (size_t hierarchy_index {0}; hierarchy_index < hierarchy_joints.size(); hierarchy_index++) {
        const ModelAnimationRuntimeJoint& hierarchy_joint {hierarchy_joints[hierarchy_index]};
        pair<int32_t, string_view> joint_key {hierarchy_joint.ParentIndex, hierarchy_joint.Name};

        if (!hierarchy_index_by_parent_and_name.emplace(joint_key, numeric_cast<uint32_t>(hierarchy_index)).second) {
            throw ModelAnimationRuntimeException("Runtime model hierarchy contains a duplicate direct child under a joint", context, hierarchy_joint.Name, hierarchy_joint.ParentIndex);
        }
    }

    const ozz::animation::Skeleton& skeleton {ModelAnimationRuntimeAccess::GetSkeleton(rig)};
    ozz::span<const char* const> canonical_names {skeleton.joint_names()};
    ozz::span<const int16_t> canonical_parents {skeleton.joint_parents()};
    vector<uint32_t> canonical_to_hierarchy {};
    canonical_to_hierarchy.reserve(numeric_cast<size_t>(skeleton.num_joints()));

    for (int canonical_index {0}; canonical_index < skeleton.num_joints(); canonical_index++) {
        string_view canonical_name {canonical_names[numeric_cast<size_t>(canonical_index)]};
        int16_t canonical_parent {canonical_parents[numeric_cast<size_t>(canonical_index)]};
        int32_t hierarchy_parent {-1};

        if (canonical_parent != ozz::animation::Skeleton::kNoParent) {
            FO_STRONG_ASSERT(canonical_parent >= 0 && numeric_cast<size_t>(canonical_parent) < canonical_to_hierarchy.size(), "Canonical animation skeleton parent order is invalid", context, canonical_index, canonical_parent);
            hierarchy_parent = numeric_cast<int32_t>(canonical_to_hierarchy[numeric_cast<size_t>(canonical_parent)]);
        }

        auto hierarchy_it {hierarchy_index_by_parent_and_name.find(pair<int32_t, string_view> {hierarchy_parent, canonical_name})};

        if (hierarchy_it == hierarchy_index_by_parent_and_name.end()) {
            throw ModelAnimationRuntimeException("Canonical animation joint is absent from the runtime model hierarchy", canonical_name, canonical_index, hierarchy_parent, context);
        }

        uint32_t hierarchy_index {hierarchy_it->second};
        const ModelAnimationRuntimeJoint& hierarchy_joint {hierarchy_joints[hierarchy_index]};
        FO_STRONG_ASSERT(hierarchy_joint.ParentIndex == hierarchy_parent, "Resolved animation canonical joint has an unexpected runtime parent", context, canonical_index, hierarchy_index, hierarchy_joint.ParentIndex, hierarchy_parent);

        ValidateModelAnimationRuntimeRestPose(hierarchy_joint, skeleton, numeric_cast<uint32_t>(canonical_index), context);
        canonical_to_hierarchy.emplace_back(hierarchy_index);
    }

    return canonical_to_hierarchy;
}

template<typename T>
static auto DeserializeModelAnimationRuntimeObject(const_span<uint8_t> payload, string_view context) -> T
{
    FO_TRACE_ZONE(Model);

    if (payload.empty() || payload.size() > numeric_cast<size_t>(std::numeric_limits<int>::max())) {
        throw ModelAnimationRuntimeException("Invalid serialized ozz payload size", payload.size(), context);
    }

    ozz::io::MemoryStream stream {};

    if (stream.Write(payload.data(), payload.size()) != payload.size() || stream.Seek(0, ozz::io::Stream::kSet) != 0) {
        throw ModelAnimationRuntimeException("Can't stage serialized ozz payload", context);
    }

    T result {};

    {
        ozz::io::IArchive archive {&stream};

        if (!archive.TestTag<T>()) {
            throw ModelAnimationRuntimeException("Serialized ozz payload has the wrong type tag", context);
        }

        archive >> result;
    }

    if (stream.Tell() < 0 || numeric_cast<size_t>(stream.Tell()) != payload.size()) {
        throw ModelAnimationRuntimeException("Serialized ozz payload was not consumed exactly", context, stream.Tell(), payload.size());
    }

    return result;
}

static void ValidateModelAnimationRuntimeSkeleton(const ozz::animation::Skeleton& skeleton, string_view context)
{
    FO_TRACE_ZONE(Model);

    if (skeleton.num_joints() <= 0 || skeleton.num_joints() > numeric_cast<int>(MODEL_ANIMATION_MAX_JOINTS)) {
        throw ModelAnimationRuntimeException("Ozz skeleton has invalid joint count", context, skeleton.num_joints());
    }

    ozz::span<const int16_t> parents {skeleton.joint_parents()};
    ozz::span<const char* const> names {skeleton.joint_names()};

    if (parents.size() != numeric_cast<size_t>(skeleton.num_joints()) || names.size() != numeric_cast<size_t>(skeleton.num_joints())) {
        throw ModelAnimationRuntimeException("Ozz skeleton has inconsistent parent/name arrays", context);
    }

    for (int joint {0}; joint < skeleton.num_joints(); joint++) {
        int16_t parent {parents[numeric_cast<size_t>(joint)]};

        if ((joint == 0 && parent != ozz::animation::Skeleton::kNoParent) || (joint != 0 && (parent < 0 || parent >= joint))) {
            throw ModelAnimationRuntimeException("Ozz skeleton has invalid parent for joint", context, parent, joint);
        }
        if (names[numeric_cast<size_t>(joint)] == nullptr) {
            throw ModelAnimationRuntimeException("Ozz skeleton has a null name for joint", context, joint);
        }

        string_view name {names[numeric_cast<size_t>(joint)]};

        if ((joint != 0 && name.empty()) || !strvex(name).is_valid_utf8()) {
            throw ModelAnimationRuntimeException("Ozz skeleton has an invalid name for joint", context, joint);
        }

        ValidateModelAnimationRuntimeTransform(ozz::animation::GetJointRestPoseLocalSpace(skeleton, joint), numeric_cast<size_t>(joint), context);
    }
}

static void ValidateModelAnimationRuntimeTransform(const ozz::math::Transform& transform, size_t joint_index, string_view context)
{
    bool finite {std::isfinite(transform.translation.x) && std::isfinite(transform.translation.y) && std::isfinite(transform.translation.z) && std::isfinite(transform.rotation.x) && std::isfinite(transform.rotation.y) && std::isfinite(transform.rotation.z) && std::isfinite(transform.rotation.w) && std::isfinite(transform.scale.x) && std::isfinite(transform.scale.y) && std::isfinite(transform.scale.z)};

    float32_t rotation_norm_squared {transform.rotation.x * transform.rotation.x + transform.rotation.y * transform.rotation.y + transform.rotation.z * transform.rotation.z + transform.rotation.w * transform.rotation.w};
    bool valid_scale {float_abs(transform.scale.x) > std::numeric_limits<float32_t>::epsilon() && float_abs(transform.scale.y) > std::numeric_limits<float32_t>::epsilon() && float_abs(transform.scale.z) > std::numeric_limits<float32_t>::epsilon()};

    if (!finite || !valid_scale || !std::isfinite(rotation_norm_squared) || float_abs(rotation_norm_squared - 1.0f) > 1.0e-4f) {
        throw ModelAnimationRuntimeException("Ozz skeleton has an invalid rest transform at joint", context, joint_index);
    }
}

static void ValidateModelAnimationRuntimeJointList(const_span<ModelAnimationRuntimeJoint> joints, string_view context)
{
    if (joints.empty() || joints.size() > numeric_cast<size_t>(std::numeric_limits<int32_t>::max())) {
        throw ModelAnimationRuntimeException("Runtime model hierarchy has invalid joint count", context, joints.size());
    }

    for (size_t i {0}; i < joints.size(); i++) {
        const ModelAnimationRuntimeJoint& joint {joints[i]};

        if (!strvex(joint.Name).is_valid_utf8() || joint.Name.find('\0') != string_view::npos || (i != 0 && joint.Name.empty())) {
            throw ModelAnimationRuntimeException("Runtime model hierarchy has invalid joint name", context, i);
        }
        if ((i == 0 && joint.ParentIndex != -1) || (i != 0 && (joint.ParentIndex < 0 || numeric_cast<size_t>(joint.ParentIndex) >= i))) {
            throw ModelAnimationRuntimeException("Runtime model hierarchy has invalid parent at joint", context, joint.ParentIndex, i, joint.Name);
        }
    }
}

static void ValidateModelAnimationRuntimeRestPose(const ModelAnimationRuntimeJoint& joint, const ozz::animation::Skeleton& skeleton, uint32_t canonical_index, string_view context)
{
    mat44 canonical_rest {ComposeModelAnimationRuntimeTransform(ozz::animation::GetJointRestPoseLocalSpace(skeleton, numeric_cast<int>(canonical_index)))};

    for (mat44::length_type column {0}; column < 4; column++) {
        for (mat44::length_type row {0}; row < 4; row++) {
            float32_t source_value {joint.RestLocalTransform[column][row]};
            float32_t canonical_value {canonical_rest[column][row]};

            if (!std::isfinite(source_value) || !std::isfinite(canonical_value)) {
                throw ModelAnimationRuntimeException("Runtime/Ozz rest pose contains a non-finite matrix component", joint.Name, canonical_index, context);
            }

            float32_t difference {float_abs(source_value - canonical_value)};
            float32_t tolerance {MODEL_ANIMATION_RIG_MATRIX_ABSOLUTE_TOLERANCE + MODEL_ANIMATION_RIG_MATRIX_RELATIVE_TOLERANCE * std::max(float_abs(source_value), float_abs(canonical_value))};

            if (difference > tolerance) {
                throw ModelAnimationRuntimeException("Runtime/Ozz rest-pose matrix component mismatch beyond tolerance", joint.Name, canonical_index, context, column, row, source_value, canonical_value, difference, tolerance);
            }
        }
    }
}

static void ValidateModelAnimationRuntimePoseRig(const ModelAnimationRuntimeRig& rig)
{
    FO_TRACE_ZONE(Model);

    size_t joint_count {rig.GetJointCount()};

    if (rig.GetClipCount() > numeric_cast<size_t>(std::numeric_limits<int32_t>::max())) {
        throw ModelAnimationRuntimeException("Animation runtime pose rig has too many clips", rig.GetClipCount());
    }

    for (size_t clip_index {0}; clip_index < rig.GetClipCount(); clip_index++) {
        const ModelAnimationRuntimeClip& clip {rig.GetClip(clip_index)};
        const ozz::animation::Animation& animation {ModelAnimationRuntimeAccess::GetAnimation(clip)};
        const ModelAnimationJointRemap& remap {ModelAnimationRuntimeAccess::GetJointRemap(clip)};
        string context {static_cast<string&&>(strex("runtime pose clip {} ('{}#{}')", clip_index, clip.GetSourceFile(), clip.GetClipName()))};

        if (animation.num_tracks() != numeric_cast<int>(joint_count) || !std::isfinite(animation.duration()) || animation.duration() <= 0.0f || !std::isfinite(1.0f / animation.duration())) {
            throw ModelAnimationRuntimeException("Invalid animation track count or duration", context, animation.num_tracks(), animation.duration());
        }

        try {
            ValidateModelAnimationJointRemap(remap, context);
        }
        catch (const ModelAnimationRigDataException& ex) {
            throw ModelAnimationRuntimeException("Invalid animation remap", context, ex.what());
        }

        if (remap.CanonicalJointCount != joint_count || remap.Duration != animation.duration()) {
            throw ModelAnimationRuntimeException("Invalid animation remap joint count or duration", context, remap.CanonicalJointCount, joint_count, remap.Duration, animation.duration());
        }
    }
}

static void ValidateModelAnimationRuntimeMatrix(const mat44& matrix, string_view context)
{
    if (auto bad_component {FindNonFiniteMatrixComponent(matrix)}) {
        throw ModelAnimationRuntimeException("Animation runtime pose matrix contains a non-finite component", context, bad_component->first, bad_component->second);
    }
}

// The index travels as a context argument rather than a formatted message, because this runs per joint per
// model per frame and an eager label would build strings only a throw would read
static void ValidateModelAnimationRuntimeJointMatrix(const mat44& matrix, string_view context, size_t joint_index)
{
    if (auto bad_component {FindNonFiniteMatrixComponent(matrix)}) {
        throw ModelAnimationRuntimeException("Animation runtime pose matrix contains a non-finite component", context, joint_index, bad_component->first, bad_component->second);
    }
}

static auto FindNonFiniteMatrixComponent(const mat44& matrix) noexcept -> std::optional<std::pair<mat44::length_type, mat44::length_type>>
{
    for (mat44::length_type column {0}; column < 4; column++) {
        for (mat44::length_type row {0}; row < 4; row++) {
            if (!std::isfinite(matrix[column][row])) {
                return std::pair {column, row};
            }
        }
    }

    return std::nullopt;
}

static void ValidateModelAnimationRuntimeProceduralRotations(const_span<ModelAnimationRuntimePose::ProceduralLocalRotation> procedural_rotations, size_t joint_count)
{
    if (procedural_rotations.size() > ModelAnimationRuntimePose::MAX_PROCEDURAL_ROTATIONS) {
        throw ModelAnimationRuntimeException("Animation runtime pose has too many procedural rotations", procedural_rotations.size(), ModelAnimationRuntimePose::MAX_PROCEDURAL_ROTATIONS);
    }

    for (size_t i {0}; i < procedural_rotations.size(); i++) {
        const ModelAnimationRuntimePose::ProceduralLocalRotation& procedural_rotation {procedural_rotations[i]};

        if (procedural_rotation.JointIndex >= joint_count) {
            throw ModelAnimationRuntimeException("Animation runtime pose procedural rotation joint is outside joint range", procedural_rotation.JointIndex, i, joint_count);
        }

        const quaternion& rotation {procedural_rotation.Rotation};

        if (!std::isfinite(rotation.w) || !std::isfinite(rotation.x) || !std::isfinite(rotation.y) || !std::isfinite(rotation.z)) {
            throw ModelAnimationRuntimeException("Animation runtime pose procedural rotation contains a non-finite quaternion", i);
        }

        float32_t length_squared {glm::dot(rotation, rotation)};

        if (float_abs(length_squared - 1.0f) > 1.0e-4f) {
            throw ModelAnimationRuntimeException("Animation runtime pose procedural rotation is not normalized", i, length_squared);
        }

        for (size_t previous {0}; previous < i; previous++) {
            if (procedural_rotations[previous].JointIndex == procedural_rotation.JointIndex) {
                throw ModelAnimationRuntimeException("Animation runtime pose has a duplicate procedural rotation joint", procedural_rotation.JointIndex, previous, i);
            }
        }
    }
}

static void ApplyModelAnimationRuntimeProceduralRotations(const_span<ModelAnimationRuntimePose::ProceduralLocalRotation> procedural_rotations, ozz::span<ozz::math::SoaTransform> locals) noexcept
{
    for (const ModelAnimationRuntimePose::ProceduralLocalRotation& procedural_rotation : procedural_rotations) {
        size_t soa_joint {procedural_rotation.JointIndex / 4};
        size_t lane {procedural_rotation.JointIndex % 4};
        ozz::math::SoaTransform& local {locals[soa_joint]};
        array<float32_t, 4> translation_x {};
        array<float32_t, 4> translation_y {};
        array<float32_t, 4> translation_z {};
        array<float32_t, 4> rotation_x {};
        array<float32_t, 4> rotation_y {};
        array<float32_t, 4> rotation_z {};
        array<float32_t, 4> rotation_w {};
        ozz::math::StorePtrU(local.translation.x, translation_x.data());
        ozz::math::StorePtrU(local.translation.y, translation_y.data());
        ozz::math::StorePtrU(local.translation.z, translation_z.data());
        ozz::math::StorePtrU(local.rotation.x, rotation_x.data());
        ozz::math::StorePtrU(local.rotation.y, rotation_y.data());
        ozz::math::StorePtrU(local.rotation.z, rotation_z.data());
        ozz::math::StorePtrU(local.rotation.w, rotation_w.data());

        vec3 sampled_translation {translation_x[lane], translation_y[lane], translation_z[lane]};
        quaternion sampled_rotation {rotation_w[lane], rotation_x[lane], rotation_y[lane], rotation_z[lane]};
        vec3 rotated_translation {procedural_rotation.JointSpace ? sampled_translation : procedural_rotation.Rotation * sampled_translation};
        quaternion rotated_rotation {procedural_rotation.JointSpace ? sampled_rotation * procedural_rotation.Rotation : procedural_rotation.Rotation * sampled_rotation};
        translation_x[lane] = rotated_translation.x;
        translation_y[lane] = rotated_translation.y;
        translation_z[lane] = rotated_translation.z;
        rotation_x[lane] = rotated_rotation.x;
        rotation_y[lane] = rotated_rotation.y;
        rotation_z[lane] = rotated_rotation.z;
        rotation_w[lane] = rotated_rotation.w;
        local.translation.x = ozz::math::simd_float4::LoadPtrU(translation_x.data());
        local.translation.y = ozz::math::simd_float4::LoadPtrU(translation_y.data());
        local.translation.z = ozz::math::simd_float4::LoadPtrU(translation_z.data());
        local.rotation.x = ozz::math::simd_float4::LoadPtrU(rotation_x.data());
        local.rotation.y = ozz::math::simd_float4::LoadPtrU(rotation_y.data());
        local.rotation.z = ozz::math::simd_float4::LoadPtrU(rotation_z.data());
        local.rotation.w = ozz::math::simd_float4::LoadPtrU(rotation_w.data());
    }
}

static auto ResolveModelAnimationRuntimeTrackInput(const ModelAnimationRuntimeRig& rig, const ModelAnimationRuntimePose::TrackInput& input, size_t joint_count, string_view context) -> ModelAnimationRuntimeResolvedTrackInput
{
    if (!std::isfinite(input.Position) || input.Position < 0.0f) {
        throw ModelAnimationRuntimeException("Animation runtime pose track has invalid position", context, input.Position);
    }
    if (!std::isfinite(input.Weight) || input.Weight < 0.0f || input.Weight > 1.0f) {
        throw ModelAnimationRuntimeException("Animation runtime pose track has invalid weight", context, input.Weight);
    }
    if (input.ClipIndex < -1 || (input.ClipIndex >= 0 && numeric_cast<size_t>(input.ClipIndex) >= rig.GetClipCount())) {
        throw ModelAnimationRuntimeException("Animation runtime pose track clip index is outside valid range", context, input.ClipIndex, rig.GetClipCount());
    }
    if (!input.JointMask.empty() && input.JointMask.size() != joint_count) {
        throw ModelAnimationRuntimeException("Animation runtime pose track joint mask has an unexpected entry count", context, input.JointMask.size(), joint_count);
    }

    for (size_t joint {0}; joint < input.JointMask.size(); joint++) {
        if (input.JointMask[joint] > 1) {
            throw ModelAnimationRuntimeException("Animation runtime pose track joint mask has an invalid value", context, input.JointMask[joint], joint);
        }
    }

    ModelAnimationRuntimeResolvedTrackInput result {};
    result.Weight = input.Weight;
    result.JointMask = input.JointMask;

    if (input.ClipIndex < 0) {
        return result;
    }

    const ModelAnimationRuntimeClip& clip {rig.GetClip(numeric_cast<size_t>(input.ClipIndex))};
    result.Clip = &clip;
    result.Active = input.Enabled && input.Weight > 0.0f;
    const ModelAnimationJointRemap& joint_remap {ModelAnimationRuntimeAccess::GetJointRemap(clip)};
    result.Nearest = !joint_remap.NearestSampleTimes.empty();

    if (result.Active) {
        float32_t duration {clip.GetDuration()};
        float64_t playback_position {input.Looping ? std::fmod(input.Position, numeric_cast<float64_t>(duration)) : std::min(input.Position, numeric_cast<float64_t>(duration))};
        float32_t source_time {numeric_cast<float32_t>(input.Reversed ? duration - playback_position : playback_position)};

        if (result.Nearest) {
            source_time = SnapModelAnimationRuntimeSampleTime(source_time, joint_remap.NearestSampleTimes);
        }

        result.SampleRatio = source_time / duration;
        FO_STRONG_ASSERT(std::isfinite(result.SampleRatio) && result.SampleRatio >= 0.0f && result.SampleRatio <= 1.0f, "Resolved animation runtime sample ratio is invalid", context, input.Position, duration, source_time, result.SampleRatio);
    }

    return result;
}

static auto SnapModelAnimationRuntimeSampleTime(float32_t source_time, const_span<float32_t> sample_times) noexcept -> float32_t
{
    auto next {std::lower_bound(sample_times.begin(), sample_times.end(), source_time)};

    if (next == sample_times.begin()) {
        return sample_times.front();
    }
    if (next == sample_times.end()) {
        return sample_times.back();
    }

    float32_t previous_time {*(next - 1)};
    return source_time - previous_time < *next - source_time ? previous_time : *next;
}

static auto IsModelAnimationRuntimeJointPresent(const ModelAnimationRuntimeResolvedTrackInput& track, size_t joint) noexcept -> bool
{
    return track.Active && ModelAnimationRuntimeAccess::GetJointRemap(*track.Clip).CanonicalJointPresent[joint] != 0 && (track.JointMask.empty() || track.JointMask[joint] != 0);
}

static void SampleModelAnimationRuntimeTrack(const ModelAnimationRuntimeResolvedTrackInput& track, ozz::animation::SamplingJob::Context& context, ozz::span<ozz::math::SoaTransform> locals)
{
    if (!track.Active) {
        return;
    }

    ozz::animation::SamplingJob sampling_job {};
    sampling_job.animation = &ModelAnimationRuntimeAccess::GetAnimation(*track.Clip);
    sampling_job.context = &context;
    sampling_job.ratio = track.SampleRatio;
    sampling_job.output = locals;
    bool sampled {sampling_job.Run()};
    FO_STRONG_ASSERT(sampled, "Invalid animation runtime pose sampling job", track.Clip->GetSourceFile(), track.Clip->GetClipName(), track.SampleRatio);
}

static void BlendModelAnimationRuntimeTracks(const array<ModelAnimationRuntimeResolvedTrackInput, 2>& tracks, size_t joint_count, ozz::span<const ozz::math::SoaTransform> rest_pose, ozz::span<const ozz::math::SoaTransform> track_locals0, ozz::span<const ozz::math::SoaTransform> track_locals1, ozz::span<ozz::math::SimdFloat4> joint_weights0, ozz::span<ozz::math::SimdFloat4> joint_weights1, ozz::span<ozz::math::SoaTransform> output)
{
    FO_STRONG_ASSERT(joint_weights0.size() == rest_pose.size() && joint_weights1.size() == rest_pose.size(), "Animation runtime pose blend-weight buffers have invalid sizes");

    // A sole contributor has full weight wherever its clip and mask provide the joint
    if (!tracks[0].Active || !tracks[1].Active) {
        SelectModelAnimationRuntimeJoints(tracks, joint_count, rest_pose, tracks[0].Active ? track_locals0 : track_locals1, output);
        return;
    }

    bool nearest_transition {tracks[0].Nearest || tracks[1].Nearest};

    for (size_t soa_joint {0}; soa_joint < rest_pose.size(); soa_joint++) {
        array<float32_t, 4> weights0 {};
        array<float32_t, 4> weights1 {};

        for (size_t lane {0}; lane < 4; lane++) {
            size_t joint {soa_joint * 4 + lane};

            if (joint >= joint_count) {
                continue;
            }

            bool present0 {IsModelAnimationRuntimeJointPresent(tracks[0], joint)};
            bool present1 {IsModelAnimationRuntimeJointPresent(tracks[1], joint)};

            if (present0 && present1) {
                if (nearest_transition) {
                    weights1[lane] = tracks[1].Weight >= 0.5f ? 1.0f : 0.0f;
                    weights0[lane] = 1.0f - weights1[lane];
                }
                else {
                    weights1[lane] = tracks[1].Weight;
                    weights0[lane] = 1.0f - weights1[lane];
                }
            }
            else if (present0) {
                weights0[lane] = 1.0f;
            }
            else if (present1) {
                weights1[lane] = 1.0f;
            }
        }

        joint_weights0[soa_joint] = ozz::math::simd_float4::LoadPtrU(weights0.data());
        joint_weights1[soa_joint] = ozz::math::simd_float4::LoadPtrU(weights1.data());
    }

    array<ozz::animation::BlendingJob::Layer, 2> layers {};
    layers[0].weight = 1.0f;
    layers[0].transform = track_locals0;
    layers[0].joint_weights = joint_weights0;
    layers[1].weight = 1.0f;
    layers[1].transform = track_locals1;
    layers[1].joint_weights = joint_weights1;
    ozz::animation::BlendingJob blending_job {};
    blending_job.layers = ozz::make_span(layers);
    blending_job.rest_pose = rest_pose;
    blending_job.output = output;
    bool blended {blending_job.Run()};
    FO_STRONG_ASSERT(blended, "Invalid animation runtime pose blending job");

    auto unpack_rotations {[](const ozz::math::SoaTransform& transform) {
        array<float32_t, 4> x {};
        array<float32_t, 4> y {};
        array<float32_t, 4> z {};
        array<float32_t, 4> w {};
        ozz::math::StorePtrU(transform.rotation.x, x.data());
        ozz::math::StorePtrU(transform.rotation.y, y.data());
        ozz::math::StorePtrU(transform.rotation.z, z.data());
        ozz::math::StorePtrU(transform.rotation.w, w.data());
        array<quaternion, 4> result {};

        for (size_t lane {0}; lane < 4; lane++) {
            result[lane] = quaternion {w[lane], x[lane], y[lane], z[lane]};
        }

        return result;
    }};

    auto pack_rotations {[](const array<quaternion, 4>& rotations, ozz::math::SoaTransform& transform) {
        array<float32_t, 4> x {};
        array<float32_t, 4> y {};
        array<float32_t, 4> z {};
        array<float32_t, 4> w {};

        for (size_t lane {0}; lane < 4; lane++) {
            x[lane] = rotations[lane].x;
            y[lane] = rotations[lane].y;
            z[lane] = rotations[lane].z;
            w[lane] = rotations[lane].w;
        }

        transform.rotation.x = ozz::math::simd_float4::LoadPtrU(x.data());
        transform.rotation.y = ozz::math::simd_float4::LoadPtrU(y.data());
        transform.rotation.z = ozz::math::simd_float4::LoadPtrU(z.data());
        transform.rotation.w = ozz::math::simd_float4::LoadPtrU(w.data());
    }};

    for (size_t soa_joint {0}; soa_joint < output.size(); soa_joint++) {
        array<quaternion, 4> rest_rotations {unpack_rotations(rest_pose[soa_joint])};
        array<quaternion, 4> rotations0 {unpack_rotations(track_locals0[soa_joint])};
        array<quaternion, 4> rotations1 {unpack_rotations(track_locals1[soa_joint])};
        array<quaternion, 4> blended_rotations {rest_rotations};

        for (size_t lane {0}; lane < 4; lane++) {
            size_t joint {soa_joint * 4 + lane};

            if (joint >= joint_count) {
                continue;
            }

            bool present0 {IsModelAnimationRuntimeJointPresent(tracks[0], joint)};
            bool present1 {IsModelAnimationRuntimeJointPresent(tracks[1], joint)};

            if (present0 && present1) {
                blended_rotations[lane] = nearest_transition ? (tracks[1].Weight >= 0.5f ? rotations1[lane] : rotations0[lane]) : glm::normalize(glm::slerp(rotations0[lane], rotations1[lane], tracks[1].Weight));
            }
            else if (present0) {
                blended_rotations[lane] = rotations0[lane];
            }
            else if (present1) {
                blended_rotations[lane] = rotations1[lane];
            }
        }

        pack_rotations(blended_rotations, output[soa_joint]);
    }
}

static void SelectModelAnimationRuntimeJoints(const array<ModelAnimationRuntimeResolvedTrackInput, 2>& tracks, size_t joint_count, ozz::span<const ozz::math::SoaTransform> fallback, ozz::span<const ozz::math::SoaTransform> source, ozz::span<ozz::math::SoaTransform> output)
{
    FO_STRONG_ASSERT(output.size() == fallback.size() && output.size() == source.size(), "Animation runtime pose selection buffers have invalid sizes");

    if (!tracks[0].Active && !tracks[1].Active) {
        std::copy(fallback.begin(), fallback.end(), output.begin());
        return;
    }

    // The overlay is binary per joint. Select complete transforms and leave padding lanes at the fallback
    for (size_t block {0}; block < output.size(); block++) {
        array<int32_t, 4> lanes {};

        for (size_t lane {0}; lane < lanes.size(); lane++) {
            size_t joint {block * 4 + lane};

            if (joint < joint_count && (IsModelAnimationRuntimeJointPresent(tracks[0], joint) || IsModelAnimationRuntimeJointPresent(tracks[1], joint))) {
                lanes[lane] = -1;
            }
        }

        auto mask {ozz::math::simd_int4::LoadPtrU(lanes.data())};
        const auto& src {source[block]};
        const auto& base {fallback[block]};
        auto& dst {output[block]};
        dst.translation.x = ozz::math::Select(mask, src.translation.x, base.translation.x);
        dst.translation.y = ozz::math::Select(mask, src.translation.y, base.translation.y);
        dst.translation.z = ozz::math::Select(mask, src.translation.z, base.translation.z);
        dst.rotation.x = ozz::math::Select(mask, src.rotation.x, base.rotation.x);
        dst.rotation.y = ozz::math::Select(mask, src.rotation.y, base.rotation.y);
        dst.rotation.z = ozz::math::Select(mask, src.rotation.z, base.rotation.z);
        dst.rotation.w = ozz::math::Select(mask, src.rotation.w, base.rotation.w);
        dst.scale.x = ozz::math::Select(mask, src.scale.x, base.scale.x);
        dst.scale.y = ozz::math::Select(mask, src.scale.y, base.scale.y);
        dst.scale.z = ozz::math::Select(mask, src.scale.z, base.scale.z);
    }
}

static auto ComposeModelAnimationRuntimeTransform(const ozz::math::Transform& transform) noexcept -> mat44
{
    vec3 translation {transform.translation.x, transform.translation.y, transform.translation.z};
    quaternion rotation {transform.rotation.w, transform.rotation.x, transform.rotation.y, transform.rotation.z};
    vec3 scale {transform.scale.x, transform.scale.y, transform.scale.z};
    return glm::translate(mat44 {1.0f}, translation) * glm::mat4_cast(rotation) * glm::scale(mat44 {1.0f}, scale);
}

static auto ExtractModelAnimationRuntimeTransform(ozz::span<const ozz::math::SoaTransform> locals, size_t joint_index) noexcept -> ModelAnimationRuntimeTransform
{
    size_t soa_joint {joint_index / 4};
    size_t lane {joint_index % 4};
    const ozz::math::SoaTransform& local {locals[soa_joint]};
    array<float32_t, 4> translation_x {};
    array<float32_t, 4> translation_y {};
    array<float32_t, 4> translation_z {};
    array<float32_t, 4> rotation_x {};
    array<float32_t, 4> rotation_y {};
    array<float32_t, 4> rotation_z {};
    array<float32_t, 4> rotation_w {};
    array<float32_t, 4> scale_x {};
    array<float32_t, 4> scale_y {};
    array<float32_t, 4> scale_z {};
    ozz::math::StorePtrU(local.translation.x, translation_x.data());
    ozz::math::StorePtrU(local.translation.y, translation_y.data());
    ozz::math::StorePtrU(local.translation.z, translation_z.data());
    ozz::math::StorePtrU(local.rotation.x, rotation_x.data());
    ozz::math::StorePtrU(local.rotation.y, rotation_y.data());
    ozz::math::StorePtrU(local.rotation.z, rotation_z.data());
    ozz::math::StorePtrU(local.rotation.w, rotation_w.data());
    ozz::math::StorePtrU(local.scale.x, scale_x.data());
    ozz::math::StorePtrU(local.scale.y, scale_y.data());
    ozz::math::StorePtrU(local.scale.z, scale_z.data());
    return ModelAnimationRuntimeTransform {
        vec3 {translation_x[lane], translation_y[lane], translation_z[lane]},
        glm::normalize(quaternion {rotation_w[lane], rotation_x[lane], rotation_y[lane], rotation_z[lane]}),
        vec3 {scale_x[lane], scale_y[lane], scale_z[lane]},
    };
}

static auto ConvertModelAnimationRuntimeMatrix(const mat44& matrix) noexcept -> ozz::math::Float4x4
{
    ozz::math::Float4x4 result {};

    for (mat44::length_type column {0}; column < 4; column++) {
        array<float32_t, 4> values {};

        for (mat44::length_type row {0}; row < 4; row++) {
            values[numeric_cast<size_t>(row)] = matrix[column][row];
        }

        result.cols[column] = ozz::math::simd_float4::LoadPtrU(values.data());
    }

    return result;
}

static auto ConvertModelAnimationRuntimeMatrix(const ozz::math::Float4x4& matrix) noexcept -> mat44
{
    mat44 result {1.0f};

    for (mat44::length_type column {0}; column < 4; column++) {
        array<float32_t, 4> values {};
        ozz::math::StorePtrU(matrix.cols[column], values.data());

        for (mat44::length_type row {0}; row < 4; row++) {
            result[column][row] = values[numeric_cast<size_t>(row)];
        }
    }

    return result;
}

FO_END_NAMESPACE

FO_GCC_IGNORE_WARNINGS_POP()

#endif
