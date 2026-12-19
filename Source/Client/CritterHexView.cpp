// FOnline Engine
// SPDX-License-Identifier: MIT

#include "CritterHexView.h"

#include "AnimationMovement.h"
#include "Client.h"
#include "EffectManager.h"
#include "ItemView.h"
#include "MapView.h"
#include "ModelAnimation.h"
#include "ModelInstance.h"
#include "ModelSprites.h"
#include "Movement.h"
#include "ResourceDefaults.h"
#include "ResourceManager.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

static constexpr timespan EXTRA_OFFSET_STEP_INTERVAL {std::chrono::milliseconds {30}};

CritterHexView::CritterHexView(ptr<MapView> map, ident_t id, ptr<const ProtoCritter> proto, nptr<const Properties> props) :
    CritterView(map->GetEngine(), id, proto, props),
    HexView(map)
{
}

void CritterHexView::Init()
{
#if FO_ENABLE_3D
    RefreshModel();
#endif

    RefreshView(true);
    RefreshOffs();

    SetDrawEffect(_engine->EffectMngr.Effects.Critter);
}

void CritterHexView::OnDestroySelf()
{
#if FO_ENABLE_3D
    // A leaving rider takes its model off the seat without building a sprite of its own
    if (_mountMaster) {
        if (auto master {_map->GetCritter(_mountMaster)}) {
            std::erase(master->_mountedCritters, GetId());

            if (master->_model && _model && _model->IsMounted()) {
                _model->SetAnimationEventCallback({});
                _model->SetAnimInitCallback({});
                master->_model->UnmountModel(_model);
            }
        }

        _model = nullptr;
    }

    for (ident_t rider_id : copy(_mountedCritters)) {
        if (auto rider {_map->GetCritter(rider_id)}) {
            UnmountCritter(rider);
        }
    }

    _mountMaster = {};
    _mountedCritters.clear();
#endif

    CritterView::OnDestroySelf();

    _spr = nullptr;

#if FO_ENABLE_3D
    if (_model) {
        _model->SetAnimationEventCallback({});
        _model->SetAnimInitCallback({});
    }

    _modelSpr.reset();
    _model.reset();
#endif
}

void CritterHexView::SetupSprite(ptr<MapSprite> mspr)
{
    HexView::SetupSprite(mspr);

    mspr->SetElevation(GetElevation());
    _map->SetupSpriteLight(mspr, CornerType::EastWest);

#if FO_ENABLE_3D
    bool mounted {IsMounted()};
#else
    bool mounted {false};
#endif

    if (!mspr->IsHidden() && (GetHideSprite() || mounted)) {
        mspr->SetHidden(true);
    }
}

void CritterHexView::SetMoving(refcount_ptr<MovingContext> moving)
{
    if (_moving) {
        _moving->Complete(MovingState::Stopped);
    }

    _moving = std::move(moving);
    _movingCatchUpLeft = {};
    _movingServerRevision = 0;
    _movingServerDistanceShift = 0.0f;
    _movingHeld = false;
    _walkAnchorAnim = nullptr;
    _walkAnchorDisp = {};
}

void CritterHexView::SetMovingServerPlan(uint64_t server_revision, float32_t distance_shift) noexcept
{
    _movingServerRevision = server_revision;
    _movingServerDistanceShift = distance_shift;
}

void CritterHexView::SetMovingCatchUp(timespan time)
{
    FO_VERIFY_AND_THROW(_moving, "Catch-up needs a plan to run", GetId());

    _movingCatchUpLeft = time;
    _movingCatchUpTime = _engine->GameTime.GetFrameTime();
}

void CritterHexView::StopMoving()
{
    if (_moving) {
        _moving->Complete(MovingState::Stopped);
    }

    _moving.reset();
    _movingCatchUpLeft = {};
    _movingServerRevision = 0;
    _movingServerDistanceShift = 0.0f;
    _movingHeld = false;
    _walkAnchorAnim.reset();
    _walkAnchorDisp = {};

    // Rapid stop/start restarts the step index while inheriting HexOffset, so progress piles up as an offset
    // that strands the sprite from its logical hex; the re-split is invariant, so nothing jumps visually
    NormalizeHexOffset();
}

void CritterHexView::MoveAttachedCritters()
{
    auto hex {GetHex()};
    auto hex_offset {GetHexOffset()};

    for (ident_t cr_id : _attachedCritters) {
        if (auto cr {_map->GetCritter(cr_id)}) {
            if (cr->GetHex() != hex) {
                _map->MoveCritter(cr, hex, false);
            }

            if (cr->GetHexOffset() != hex_offset) {
                cr->SetHexOffset(hex_offset);
                cr->RefreshOffs();
            }
        }
    }
}

void CritterHexView::NextAnim()
{
    FO_STRONG_ASSERT(_animRevision != std::numeric_limits<uint64_t>::max(), "Critter animation revision overflow");
    uint64_t revision {++_animRevision};
    _curAnim.reset();

    if (_animSequence.empty()) {
        return;
    }

    _animStartTime = _engine->GameTime.GetFrameTime();

    _curAnim = std::move(_animSequence.front());
    _animSequence.erase(_animSequence.begin());
    auto discard_invalid_animation {scope_fail([this, revision]() noexcept {
        if (_animRevision == revision) {
            _curAnim.reset();
        }
    })};

    int32_t moving_speed {IsMoving() ? numeric_cast<int32_t>(GetMoving()->GetSpeed()) : 0};

#if FO_ENABLE_3D
    if (_model) {
        int32_t scale_factor {GetScaleFactor()};
        float32_t scale {scale_factor != 0 ? numeric_cast<float32_t>(scale_factor) / 1000.0f : 1.0f};
        moving_speed = iround<int32_t>(numeric_cast<float32_t>(moving_speed) / scale);
    }
#endif

    CritterAnim selection {*_curAnim};
    PrepareAnim(selection, CritterAnimationContext::Action, moving_speed);

    if (_animRevision != revision) {
        return;
    }

    *_curAnim = std::move(selection);

#if FO_ENABLE_3D
    if (_model) {
        if (!_model->ResolveAnimation(_curAnim->StateAnim, _curAnim->ActionAnim)) {
            NextAnim();
            return;
        }
    }
    else
#endif
    {
        auto frames {_engine->CritterFrames.GetCritterAnimFrames(GetModelName(), _curAnim->StateAnim, _curAnim->ActionAnim, GetDir())};

        if (_animRevision != revision) {
            return;
        }

        if (!frames) {
            NextAnim();
            return;
        }

        _curAnim->Frames = frames;
        _curAnim->FramesDuration = frames->GetDuration();
        UpdateAnimFrame(*_curAnim);
    }

    refcount_nptr<Entity> context_holder {_curAnim->ContextItem};
    _engine->OnCritterAnimationProcess.Fire(this, _curAnim->StateAnim, _curAnim->ActionAnim, context_holder, false);

    if (_animRevision != revision) {
        return;
    }

#if FO_ENABLE_3D
    if (_model) {
        auto anim_flags {combine_enum(ModelAnimFlags::PlayOnce, ModelAnimFlags::NoRotate)};

        if (is_enum_set(_curAnim->Flags, CritterAnimationFlags::Freeze)) {
            anim_flags = combine_enum(anim_flags, ModelAnimFlags::Freeze);
        }

        auto model_holder {_model->shared_from_this()};
        _model->PlayAnim(_curAnim->StateAnim, _curAnim->ActionAnim, GetModelLayersData(), _curAnim->NormalizedPosition, anim_flags, _curAnim->Speed);
    }
    else
#endif
    {
        RefreshAnimOffset(*_curAnim);
        SetAnimSpr(_curAnim->Frames, _curAnim->FrameIndex);
    }
}

void CritterHexView::AppendAnim(CritterStateAnim state_anim, CritterActionAnim action_anim, nptr<Entity> context_item)
{
    refcount_nptr<Entity> resolved_context_item {};

    if (context_item) {
        if (auto item {context_item.dyn_cast<ItemView>()}) {
            resolved_context_item = item->CreateRefClone();
        }
        else if (auto proto {context_item.dyn_cast<ProtoItem>()}) {
            resolved_context_item = proto.hold_ref();
        }
        else {
            FO_UNREACHABLE_PLACE();
        }
    }

    _animSequence.emplace_back(CritterAnim {.StateAnim = state_anim, .ActionAnim = action_anim, .ContextItem = std::move(resolved_context_item)});

    if (!_curAnim.has_value()) {
        NextAnim();
    }
}

void CritterHexView::StopAnim()
{
    FO_STRONG_ASSERT(_animRevision != std::numeric_limits<uint64_t>::max(), "Critter animation revision overflow");
    _animRevision++;
    _animSequence.clear();
    _curAnim.reset();
    RefreshView();
}

void CritterHexView::PrepareAnim(CritterAnim& anim, CritterAnimationContext context, int32_t moving_speed)
{
    _engine->OnCritterAnimationPlaybackInit.Fire(this, anim.StateAnim, anim.ActionAnim, anim.ContextItem, context, moving_speed, anim.Flags, anim.NormalizedPosition, anim.Speed);
    FO_VERIFY_AND_THROW(std::isfinite(anim.NormalizedPosition) && anim.NormalizedPosition >= 0.0f && anim.NormalizedPosition <= 1.0f, "Invalid normalized critter animation position", anim.NormalizedPosition);
    FO_VERIFY_AND_THROW(std::isfinite(anim.Speed) && anim.Speed > 0.0f, "Invalid critter animation speed", anim.Speed);
}

void CritterHexView::UpdateAnimFrame(CritterAnim& anim)
{
    bool frozen {is_enum_set(anim.Flags, CritterAnimationFlags::Freeze)};
    bool movement_drives_frame {!frozen && IsMoving() && is_enum_set(anim.Flags, CritterAnimationFlags::Movement)};

    if (frozen) {
        anim.FrameIndex = lerp(0, anim.Frames->GetFramesCount() - 1, anim.NormalizedPosition);
        return;
    }

    // Movement frames come from RefreshAnimOffset's world displacement
    if (movement_drives_frame) {
        return;
    }

    if (anim.FramesDuration > timespan::zero) {
        float64_t phase {anim.NormalizedPosition + std::max(0.0, (_engine->GameTime.GetFrameTime() - _animStartTime).div<float64_t>(anim.FramesDuration)) * anim.Speed};
        phase = _curAnim.has_value() ? std::min(phase, 1.0) : phase - std::floor(phase);

        anim.FrameIndex = anim.Frames->GetFrameIndexAtPhase(phase);
    }
    else {
        anim.FrameIndex = lerp(0, anim.Frames->GetFramesCount() - 1, anim.NormalizedPosition);
    }
}

void CritterHexView::RefreshView(bool no_smooth, optional<float32_t> fixed_phase, int32_t signed_speed, CritterStateAnim state, CritterActionAnim action)
{
    FO_STRONG_ASSERT(_viewRevision != std::numeric_limits<uint64_t>::max(), "Critter view revision overflow");
    uint64_t view_revision {++_viewRevision};
    uint64_t anim_revision {_animRevision};
#if FO_ENABLE_3D
    shared_ptr<ModelInstance> model_holder {};

    if (_model) {
        model_holder = _model->shared_from_this();
    }

    auto is_current {[this, view_revision, anim_revision, &model_holder]() -> bool { return _viewRevision == view_revision && _animRevision == anim_revision && _model == model_holder.get(); }};
#else
    auto is_current {[this, view_revision, anim_revision]() -> bool { return _viewRevision == view_revision && _animRevision == anim_revision; }};
#endif
    int32_t moving_speed {IsMoving() ? numeric_cast<int32_t>(GetMoving()->GetSpeed()) : 0};
    bool moving {IsMoving() && !_movingHeld};
    auto context {moving ? CritterAnimationContext::Moving : CritterAnimationContext::Default};

#if FO_ENABLE_3D
    if (_model) {
        int32_t scale_factor {GetScaleFactor()};
        float32_t scale {scale_factor != 0 ? numeric_cast<float32_t>(scale_factor) / 1000.0f : 1.0f};
        _model->SetScale(scale, scale, scale);
        moving_speed = iround<int32_t>(numeric_cast<float32_t>(moving_speed) / scale);
    }
#endif

    // Sampled playback supplies speed in model space. Let the usual resolver select the pose and injury variants
    if (fixed_phase.has_value() && signed_speed != 0) {
        moving_speed = std::abs(signed_speed);
        context = signed_speed < 0 ? CritterAnimationContext::MovingBack : CritterAnimationContext::Moving;
    }

    CritterAnim selection {};

    // Sample one-shot actions in their normal playback context, including hits and falls after a condition change
    if (fixed_phase.has_value() && action != CritterActionAnim::None) {
        context = CritterAnimationContext::Action;
        selection.StateAnim = state;
        selection.ActionAnim = action;
    }

    PrepareAnim(selection, context, moving_speed);

    if (!is_current()) {
        return;
    }

    if (fixed_phase.has_value() && !is_enum_set(selection.Flags, CritterAnimationFlags::Freeze)) {
        selection.Flags = combine_enum(selection.Flags, CritterAnimationFlags::Freeze);
        selection.NormalizedPosition = fixed_phase.value();
    }

#if FO_ENABLE_3D
    if (_model) {
        bool frozen {is_enum_set(selection.Flags, CritterAnimationFlags::Freeze) || (_curAnim && is_enum_set(_curAnim->Flags, CritterAnimationFlags::Freeze))};
        _model->SetMovementState(!frozen, moving, moving_speed);

        if (!is_current()) {
            return;
        }

        auto model_context {_model->GetMovingContext()};

        if (moving && !frozen && model_context != context) {
            selection = {};
            PrepareAnim(selection, model_context, moving_speed);

            if (!is_current()) {
                return;
            }
        }
    }
#endif

    if (!_curAnim.has_value()) {
        auto state_anim {selection.StateAnim};
        auto action_anim {selection.ActionAnim};

#if FO_ENABLE_3D
        if (_model) {
            _engine->OnCritterAnimationProcess.Fire(this, state_anim, action_anim, nullptr, true);

            if (!is_current()) {
                return;
            }

            auto anim_flags {no_smooth ? ModelAnimFlags::NoSmooth : ModelAnimFlags::None};

            if (is_enum_set(selection.Flags, CritterAnimationFlags::Freeze)) {
                anim_flags = combine_enum(anim_flags, ModelAnimFlags::Freeze);
            }

            _model->PlayAnim(state_anim, action_anim, GetModelLayersData(), selection.NormalizedPosition, anim_flags, selection.Speed);
        }
        else
#endif
        {
            ignore_unused(no_smooth);

            auto frames {_engine->CritterFrames.GetCritterAnimFrames(GetModelName(), state_anim, action_anim, GetDir())};

            if (!is_current()) {
                return;
            }

            if (!frames) {
                frames = _engine->ResMngr.GetCritterDummyFrames();
            }

            FO_VERIFY_AND_THROW(frames, "Critter animation frames are missing");

            selection.Frames = frames;
            selection.FramesDuration = frames->GetDuration();

            bool changed {_idle2dAnim.Frames != frames || _idle2dAnim.StateAnim != state_anim || _idle2dAnim.ActionAnim != action_anim || _idle2dAnim.Flags != selection.Flags || !is_float_equal(_idle2dAnim.NormalizedPosition, selection.NormalizedPosition) || !is_float_equal(_idle2dAnim.Speed, selection.Speed)};
            int32_t frame_index {_idle2dAnim.FrameIndex};

            if (changed) {
                _animStartTime = _engine->GameTime.GetFrameTime();

                _engine->OnCritterAnimationProcess.Fire(this, state_anim, action_anim, nullptr, true);

                if (!is_current()) {
                    return;
                }

                UpdateAnimFrame(selection);
                frame_index = selection.FrameIndex;
            }

            _idle2dAnim = std::move(selection);
            _idle2dAnim.FrameIndex = frame_index;

            RefreshAnimOffset(_idle2dAnim);
            SetAnimSpr(_idle2dAnim.Frames, _idle2dAnim.FrameIndex);
        }
    }
}

auto CritterHexView::IsAnimAvailable(CritterStateAnim state_anim, CritterActionAnim action_anim) -> bool
{
#if FO_ENABLE_3D
    if (_model) {
        return _model->HasAnimation(state_anim, action_anim);
    }
#endif

    return !!_engine->CritterFrames.GetCritterAnimFrames(GetModelName(), state_anim, action_anim, GetDir());
}

#if FO_ENABLE_3D
auto CritterHexView::GetModelLayersData() const -> ptr<const int32_t>
{
    auto prop_raw_data {GetProperties()->GetRawData(GetPropertyModelLayers())};
    FO_VERIFY_AND_THROW(prop_raw_data.size() == sizeof(int32_t) * MODEL_LAYERS_COUNT, "Model layer property raw data size does not match layer count", prop_raw_data.size(), MODEL_LAYERS_COUNT, sizeof(int32_t));
    auto data {make_nptr(prop_raw_data.data())};
    return data.reinterpret_as<int32_t>();
}

void CritterHexView::RefreshModel()
{
    FO_TRACE_ZONE(Model);

    DetachMountedRiders();

    // A mounted model belongs to the master's model and leaves it explicitly
    if (_model && _model->IsMounted()) {
        auto mount_owner {_model->GetParent()};
        FO_VERIFY_AND_THROW(mount_owner, "Mounted critter model has no owner model", GetId());
        _model->SetAnimInitCallback({});
        mount_owner->UnmountModel(_model);
    }

    _spr = nullptr;
    _sprOffsetOverride.reset();
    _walkAnchorAnim = nullptr;
    _walkAnchorDisp = {};
    _offsAnim = {};
    RefreshOffs();

    _modelSpr.reset();
    _model.reset();

    hstring model_name {GetModelName()};
    string ext {static_cast<string&&>(strex(model_name).get_file_extension())};
    auto mount_master {_mountMaster ? _map->GetCritter(_mountMaster) : nullptr};

    if (ext == ResourceExtensions::Fo3d && mount_master && mount_master->_model) {
        _model = mount_master->_model->MountModel(model_name, _mountSeat);
        _spr = _engine->ResMngr.GetCritterDummyFrames();

        _model->SetAnimationEventCallback([this](hstring event_name, hstring bone_name) FO_DEFERRED { //
            _engine->OnCritterAnimationEvent.Fire(this, event_name, bone_name);
        });
        _model->SetAnimInitCallback([this](CritterAnimationContext context, int32_t moving_speed, CritterStateAnim& state_anim, CritterActionAnim& action_anim, CritterAnimationFlags& flags, float32_t& normalized_position, float32_t& speed) FO_DEFERRED { //
            _engine->OnCritterAnimationPlaybackInit.Fire(this, state_anim, action_anim, nullptr, context, moving_speed, flags, normalized_position, speed);
        });
    }
    else if (ext == ResourceExtensions::Fo3d) {
        _modelSpr = _engine->ResMngr.LoadSprite(model_name, AtlasType::MapSprites).dyn_cast<ModelSprite>();

        if (_modelSpr) {
            _modelSpr->PlayDefault();

            _spr = _modelSpr;

            _model = _modelSpr->GetModel();
            FO_VERIFY_AND_THROW(_model, "Model sprite is missing its model instance");

            _model->SetAnimationEventCallback([this](hstring event_name, hstring bone_name) FO_DEFERRED { //
                _engine->OnCritterAnimationEvent.Fire(this, event_name, bone_name);
            });
            _model->SetAnimInitCallback([this](CritterAnimationContext context, int32_t moving_speed, CritterStateAnim& state_anim, CritterActionAnim& action_anim, CritterAnimationFlags& flags, float32_t& normalized_position, float32_t& speed) FO_DEFERRED { //
                _engine->OnCritterAnimationPlaybackInit.Fire(this, state_anim, action_anim, nullptr, context, moving_speed, flags, normalized_position, speed);
            });

            _model->SetLookDir(GetDir());
            _model->SetMoveDir(GetDir(), false);

            if (_map->IsMapperMode()) {
                _model->PlayAnim(_engine->Settings->Animation.PreviewStateAnim, _engine->Settings->Animation.PreviewActionAnim, GetModelLayersData(), 0.0f, ModelAnimFlags::None);
                _model->PrewarmParticles();
                _model->StartMeshGeneration();
            }
        }
        else {
            break_into_debugger();

            _spr = _engine->ResMngr.GetCritterDummyFrames();
        }
    }

    RestoreMountedRiders();

    // The current action was chosen for the previous model, and this one may have no frames for it
    if (_curAnim.has_value()) {
        NextAnim();
    }
}

void CritterHexView::MountCritter(ptr<CritterHexView> rider, hstring seat_bone)
{
    FO_TRACE_ZONE(Model);

    if (rider.get() == this) {
        throw GenericException("Critter cannot mount itself", GetId());
    }
    if (rider->GetAttachMaster() != GetId()) {
        throw GenericException("Only a critter attached to this critter can be mounted on it", GetId(), rider->GetId());
    }
    if (!_model) {
        throw GenericException("Critter without a model cannot carry a mounted model", GetId());
    }
    if (!_model->GetInformation()->FindSeat(seat_bone)) {
        throw GenericException("Critter model does not declare the requested seat", GetId(), seat_bone);
    }
    if (rider->_mountMaster == GetId() && rider->_mountSeat == seat_bone) {
        return;
    }
    if (rider->_mountMaster) {
        if (auto previous_master {_map->GetCritter(rider->_mountMaster)}) {
            previous_master->UnmountCritter(rider);
        }
    }

    rider->_mountMaster = GetId();
    rider->_mountSeat = seat_bone;
    _mountedCritters.emplace_back(rider->GetId());

    rider->RefreshModel();
    rider->RefreshMountedSpriteVisibility();
    rider->RefreshView(true);
}

void CritterHexView::UnmountCritter(ptr<CritterHexView> rider)
{
    FO_TRACE_ZONE(Model);

    if (rider->_mountMaster != GetId()) {
        return;
    }

    std::erase(_mountedCritters, rider->GetId());
    rider->_mountMaster = {};
    rider->_mountSeat = {};

    rider->RefreshUnmountedModel();
    rider->RefreshMountedSpriteVisibility();
    rider->RefreshView(true);
}

void CritterHexView::ReleaseMountedModel()
{
    // The owner's model is about to go away together with this mounted model
    if (_model && _model->IsMounted()) {
        _model->SetAnimationEventCallback({});
        _model->SetAnimInitCallback({});
        _model = nullptr;
    }
}

void CritterHexView::DetachMountedRiders()
{
    for (ident_t rider_id : _mountedCritters) {
        if (auto rider {_map->GetCritter(rider_id)}) {
            rider->ReleaseMountedModel();
        }
    }
}

void CritterHexView::RestoreMountedRiders()
{
    for (ident_t rider_id : copy(_mountedCritters)) {
        auto rider {_map->GetCritter(rider_id)};

        if (!rider || rider->_mountMaster != GetId()) {
            std::erase(_mountedCritters, rider_id);
            continue;
        }

        if (!_model || !_model->GetInformation()->FindSeat(rider->_mountSeat)) {
            UnmountCritter(rider);
            continue;
        }

        rider->RefreshModel();
        rider->RefreshView(true);
    }
}

void CritterHexView::RefreshMountedSpriteVisibility()
{
    SetSpriteVisiblity(!GetHideSprite() && !IsMounted());
}

void CritterHexView::RefreshUnmountedModel()
{
    // A rider leaving its seat gets a standalone model that no arrival path will generate meshes for
    RefreshModel();

    if (_model && !_model->IsMounted()) {
        _model->PrewarmParticles();
        _model->StartMeshGeneration();
    }
}
#endif

void CritterHexView::ChangeDir(mdir dir)
{
    ChangeLookDir(dir);

    if (GetDir() != dir) {
        return;
    }

    ChangeMoveDir(dir);
}

void CritterHexView::ChangeLookDir(mdir dir)
{
    if (dir == GetDir()) {
        return;
    }

    SetDir(dir);

#if FO_ENABLE_3D
    if (_model) {
        auto model_holder {_model->shared_from_this()};

        if (!_model->HasBodyRotation()) {
            _model->SetMoveDir(dir, true);

            if (_model != model_holder.get() || GetDir() != dir) {
                return;
            }
        }

        _model->SetLookDir(dir);

        if (_model != model_holder.get() || GetDir() != dir) {
            return;
        }
    }
#endif

    RefreshView();
}

void CritterHexView::ChangeMoveDir(mdir dir)
{
#if FO_ENABLE_3D
    if (_model) {
        auto model_holder {_model->shared_from_this()};

        _model->SetMoveDir(dir, true);
    }
    else
#endif
    {
        ignore_unused(dir);
    }
}

void CritterHexView::Process()
{
    if (IsFading()) {
        ProcessFading();
    }

    if (IsMoving()) {
        ProcessMoving();
    }

    // Extra offsets
    if (_offsExtNextTime && _engine->GameTime.GetFrameTime() >= _offsExtNextTime) {
        _offsExtNextTime = _engine->GameTime.GetFrameTime() + EXTRA_OFFSET_STEP_INTERVAL;

        float32_t dist {_offsExt.dist()};
        int32_t dist_div {iround<int32_t>(dist) / 10};
        float32_t mul {std::max(numeric_cast<float32_t>(dist_div), 1.0f)};

        _offsExt.x += _offsExtSpeed.x * mul;
        _offsExt.y += _offsExtSpeed.y * mul;

        if (_offsExt.dist() > dist) {
            _offsExtNextTime = {};
            _offsExt = {};
        }

        RefreshOffs();
    }

    // Attachments
    if (HasAttachedCritters()) {
        MoveAttachedCritters();
    }

#if FO_ENABLE_3D
    // A seat holds only an attached rider, except that a master fading out of the map takes its riders along
    if (_mountMaster && GetAttachMaster() != _mountMaster) {
        if (auto master {_map->GetCritter(_mountMaster)}) {
            if (!master->IsFinishing() || IsMoving()) {
                master->UnmountCritter(this);
            }
        }
        else {
            _mountMaster = {};
            _mountSeat = {};
            RefreshUnmountedModel();
            RefreshMountedSpriteVisibility();
            RefreshView(true);
        }
    }
#endif

    // Animation
#if FO_ENABLE_3D
    if (!_model)
#endif
    {
        auto& cur_anim {_curAnim.has_value() ? _curAnim.value() : _idle2dAnim};
        int32_t prev_frm_index {cur_anim.FrameIndex};
        ipos32 prev_anim_offset {_offsAnim};
        auto prev_walk_anchor {_walkAnchorAnim};
        ipos32 prev_walk_anchor_disp {_walkAnchorDisp};
        auto prev_sprite {_spr};
        ipos32 prev_sprite_offset {_sprOffset};
        auto prev_sprite_offset_override {_sprOffsetOverride};

        // A failed motion or sprite update must not make the next frame appear already applied
        auto restore_frame {scope_fail([&]() noexcept {
            cur_anim.FrameIndex = prev_frm_index;
            _offsAnim = prev_anim_offset;
            _walkAnchorAnim = prev_walk_anchor;
            _walkAnchorDisp = prev_walk_anchor_disp;
            _spr = prev_sprite;
            _sprOffset = prev_sprite_offset;
            _sprOffsetOverride = prev_sprite_offset_override;
        })};

        UpdateAnimFrame(cur_anim);

        // Motion selects its pose and recomputes compensation even within the same frame
        RefreshAnimOffset(cur_anim);

        if (cur_anim.FrameIndex != prev_frm_index) {
            SetAnimSpr(cur_anim.Frames, cur_anim.FrameIndex);
        }
    }

    if (_curAnim.has_value()) {
        bool anim_complete {false};

#if FO_ENABLE_3D
        if (_model) {
            anim_complete = !is_enum_set(_curAnim->Flags, CritterAnimationFlags::Freeze) && !_model->IsAnimationPlaying();
        }
        else
#endif
        {
            anim_complete = !is_enum_set(_curAnim->Flags, CritterAnimationFlags::Freeze) && (_curAnim->FramesDuration == timespan::zero || (_engine->GameTime.GetFrameTime() - _animStartTime).div<float64_t>(_curAnim->FramesDuration) * _curAnim->Speed >= 1.0 - _curAnim->NormalizedPosition);
        }

        if (anim_complete) {
            NextAnim();
        }

        RefreshView();
    }
}

void CritterHexView::SynchronizeMoving()
{
    if (IsMoving()) {
        ProcessMoving();
    }
}

void CritterHexView::NormalizeHexOffset()
{
    mpos hex {GetHex()};
    ipos16 hex_offset {GetHexOffset()};

    // The server reconciles a move by pathing to the reported hex, so a blocked one fails every later request;
    // declining leaves the offset in place, where the sprite already draws
    auto is_movable {[this](mpos check_hex) { return !GetMap()->GetField(check_hex).MoveBlocked; }};

    if (!GeometryHelper::NormalizeHexOffset(hex, hex_offset, GetMap()->GetSize(), is_movable)) {
        return;
    }

    if (GetHex() != hex) {
        GetMap()->MoveCritter(this, hex, false);
    }

    if (GetHexOffset() != hex_offset) {
        SetHexOffset(hex_offset);
        RefreshOffs();
    }
}

void CritterHexView::ProcessMoving()
{
    auto moving {GetMoving()};
    FO_VERIFY_AND_THROW(moving, "Missing active movement state");
    moving->ValidateRuntimeState();

    // A late plan runs faster until it has made up the time it lost on the way, so the critter sprints to where it
    // would be instead of appearing there
    if (_movingCatchUpLeft > timespan::zero) {
        nanotime frame_time {_engine->GameTime.GetFrameTime()};
        float32_t extra_rate {std::max(_engine->Settings->Client.MoveCatchUpRate, 1.0f) - 1.0f};
        timespan frame_extra {std::chrono::nanoseconds {iround<int64_t>(numeric_cast<float64_t>((frame_time - _movingCatchUpTime).nanoseconds()) * extra_rate)}};
        timespan extra {std::min(_movingCatchUpLeft, frame_extra)};
        _movingCatchUpTime = frame_time;
        moving->FastForward(extra);
        _movingCatchUpLeft -= extra;
    }

    moving->UpdateCurrentTime(_engine->GameTime.GetFrameTime());
    auto progress {moving->EvaluateProgress()};
    auto prev_hex {GetHex()};

    _map->MoveCritter(this, progress.Hex, false);

    auto cur_hex {GetHex()};
    bool moved {cur_hex != prev_hex};
    auto hex_offset {GetHexOffset()};

    if (moved && _engine->Settings->Network.MoveSyncTrace) {
        _engine->TraceMoveSync("step", strex("cr={} own={} hex={},{} elapsed_ms={}", GetId(), GetIsChosen() ? 1 : 0, cur_hex.x, cur_hex.y, iround<int32_t>(moving->GetElapsedTime().to_ms<float64_t>())).strv());
    }

    if (moved || hex_offset != progress.HexOffset) {
#if FO_ENABLE_3D
        if (_model) {
            ipos32 model_offset {};

            if (moved) {
                model_offset = GeometryHelper::GetHexOffset(prev_hex, cur_hex);
            }

            model_offset.x -= hex_offset.x - progress.HexOffset.x;
            model_offset.y -= hex_offset.y - progress.HexOffset.y;

            _model->AddMoveOffset(model_offset);
        }
#endif

        SetHexOffset(progress.HexOffset);
        RefreshOffs();
    }

#if FO_ENABLE_3D
    if (_model) {
        if (GetControlledByPlayer()) {
            ChangeMoveDir(progress.Dir);
        }
        else {
            ChangeDir(progress.Dir);
        }
    }
    else
#endif
    {
        ChangeDir(progress.Dir);
    }

    // Another player's held direction waits at its lease while their renewal is on the way; the critter stands there
    if (moving->IsHeldByLease() != _movingHeld) {
        _movingHeld = !_movingHeld;
        RefreshView();

        if (_engine->Settings->Network.MoveSyncTrace) {
            _engine->TraceMoveSync("hold", strex("cr={} own={} on={} elapsed_ms={}", GetId(), GetIsChosen() ? 1 : 0, _movingHeld ? 1 : 0, iround<int32_t>(moving->GetElapsedTime().to_ms<float64_t>())).strv());
        }
    }

    if (progress.Completed && GetHex() == moving->GetEndHex()) {
        mpos end_hex {moving->GetEndHex()};

        // Preserve chosen arrivals and local indirect predictions before StopMoving clears the server UID
        bool report_arrival {GetIsChosen() || GetMovingServerRevision() == 0};
        ipos16 arrive_offset {GetHexOffset()};

        StopMoving();
        RefreshView();

        if (_engine->Settings->Network.MoveSyncTrace) {
            mpos stop_hex {GetHex()};
            ipos16 stop_offset {GetHexOffset()};

            _engine->TraceMoveSync("arrive", strex("cr={} own={} end={},{} off_before={},{} hex={},{} off_after={},{}", GetId(), GetIsChosen() ? 1 : 0, end_hex.x, end_hex.y, arrive_offset.x, arrive_offset.y, stop_hex.x, stop_hex.y, stop_offset.x, stop_offset.y).strv());
        }

        // Reported after the stop, so the position sent is the one the player is now looking at: StopMoving
        // re-splits the accumulated offset and may settle the logical hex differently
        if (report_arrival) {
            _engine->CritterMovingFinished(this, end_hex);
        }
    }
}

auto CritterHexView::GetViewRect() const -> irect32
{
    FO_VERIFY_AND_THROW(IsMapSpriteValid(), "Critter map sprite is not valid");

    return GetMapSprite()->GetViewRect();
}

void CritterHexView::SetAnimSpr(ptr<const SpriteSheet> anim, int32_t frm_index)
{
    int32_t cur_index {frm_index % anim->GetFramesCount()};

    _spr = anim->GetSprite(cur_index);
    _sprOffsetOverride = anim->GetSpriteOffset(cur_index);
}

void CritterHexView::RefreshAnimOffset(CritterAnim& anim)
{
    const_span<ipos32> offsets {anim.Frames->GetSpriteMotion()};
    _offsAnim = {};

    if (is_enum_set(anim.Flags, CritterAnimationFlags::Movement) && !is_enum_set(anim.Flags, CritterAnimationFlags::Freeze)) {
        if (IsMoving()) {
            ipos32 pos {EvaluateMovementDisplacement()};
            ipos32 total {AnimationMovement::AccumulateFrameOffsets(offsets, anim.Frames->GetFramesCount() - 1)};

            if (_walkAnchorAnim != anim.Frames) {
                ipos32 phase_offset {};

                if (_walkAnchorAnim) {
                    phase_offset = AnimationMovement::TransferWalkPhase(_walkAnchorAnim->GetSpriteMotion(), pos, _walkAnchorDisp, total);
                }

                _walkAnchorAnim = anim.Frames;
                _walkAnchorDisp = pos - phase_offset;
            }

            AnimationMovement::EvaluateWalkFrame(offsets, total, pos, _walkAnchorDisp, anim.FrameIndex, _offsAnim);
        }
    }
    else {
        _offsAnim = AnimationMovement::AccumulateFrameOffsets(offsets, anim.FrameIndex);
    }

    RefreshOffs();
}

auto CritterHexView::EvaluateMovementDisplacement() const -> ipos32
{
    FO_VERIFY_AND_THROW(IsMoving(), "Critter is not currently moving");

    auto moving {GetMoving()};
    FO_VERIFY_AND_THROW(moving, "Critter movement state is missing");

    mpos start_hex {moving->GetStartHex()};
    ipos16 start_hex_offset {moving->GetStartHexOffset()};
    auto cur_hex {GetHex()};
    auto hex_offset {GetHexOffset()};

    ipos32 cur_from_start {GeometryHelper::GetHexOffset(start_hex, cur_hex)};

    return ipos32 {
        cur_from_start.x + numeric_cast<int32_t>(hex_offset.x) - numeric_cast<int32_t>(start_hex_offset.x),
        cur_from_start.y + numeric_cast<int32_t>(hex_offset.y) - numeric_cast<int32_t>(start_hex_offset.y),
    };
}

void CritterHexView::AddExtraOffs(ipos32 offset)
{
    _offsExt.x += numeric_cast<float32_t>(offset.x);
    _offsExt.y += numeric_cast<float32_t>(offset.y);

    _offsExtSpeed = GeometryHelper::GetStepsCoords({}, {iround<int32_t>(_offsExt.x), iround<int32_t>(_offsExt.y)});
    _offsExtSpeed.x = -_offsExtSpeed.x;
    _offsExtSpeed.y = -_offsExtSpeed.y;

    _offsExtNextTime = _engine->GameTime.GetFrameTime() + EXTRA_OFFSET_STEP_INTERVAL;

    RefreshOffs();
}

void CritterHexView::RefreshOffs()
{
    auto hex_offset {GetHexOffset()};
    // Logical interpolation, extra smoothing, the animation correction and the script offset share the same pixel space.
    // The selected frame's absolute draw anchor is applied separately by MapSprite
    _sprOffset = ipos32(hex_offset) + _offsExt.round<int32_t>() + _offsAnim + GetVisualOffset();
}

auto CritterHexView::GetNameTextPos(ipos32& pos) const -> bool
{
    if (IsMapSpriteValid()) {
        irect32 rect {GetViewRect()};
        pos = _map->MapToScreenPos({rect.x + rect.width / 2, rect.y});
        pos.y += _engine->Settings->CritterView.NameOffset + GetNameOffset();
        return true;
    }

    return false;
}

FO_END_NAMESPACE
