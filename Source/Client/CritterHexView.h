// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "CritterView.h"
#include "DefaultSprites.h"
#include "EntityProtos.h"
#include "Geometry.h"
#include "HexView.h"
#include "Movement.h"
#include "SpriteManager.h"

#if FO_ENABLE_3D
#include "ModelAnimation.h"
#endif

FO_BEGIN_NAMESPACE

class ItemView;
#if FO_ENABLE_3D
class ModelInstance;
class ModelSprite;
#endif

class CritterHexView final : public CritterView, public HexView
{
public:
    CritterHexView() = delete;
    CritterHexView(ptr<MapView> map, ident_t id, ptr<const ProtoCritter> proto, nptr<const Properties> props = nullptr);
    CritterHexView(const CritterHexView&) = delete;
    CritterHexView(CritterHexView&&) noexcept = delete;
    auto operator=(const CritterHexView&) = delete;
    auto operator=(CritterHexView&&) noexcept = delete;
    ~CritterHexView() override = default;

    [[nodiscard]] auto IsMoving() const noexcept -> bool { return !!_moving; }
    [[nodiscard]] auto GetMoving() noexcept -> nptr<MovingContext> { return _moving; }
    [[nodiscard]] auto GetMoving() const noexcept -> nptr<const MovingContext> { return _moving; }
    [[nodiscard]] auto GetMovingServerRevision() const noexcept -> uint64_t { return _movingServerRevision; }
    [[nodiscard]] auto GetMovingServerDistanceShift() const noexcept -> float32_t { return _movingServerDistanceShift; }
    [[nodiscard]] auto GetMovingCatchUpLeft() const noexcept -> timespan { return _movingCatchUpLeft; }
    // The critter this one walks through although it is in the way, see ClientEngine::FindLocalWay
    [[nodiscard]] auto GetPassingCritterId() const noexcept -> ident_t { return _passingCritterId; }
    [[nodiscard]] auto IsAnimAvailable(CritterStateAnim state_anim, CritterActionAnim action_anim) -> bool;
    [[nodiscard]] auto IsAnimPlaying() const noexcept -> bool { return _curAnim.has_value(); }
    [[nodiscard]] auto GetViewRect() const -> irect32;
#if FO_ENABLE_3D
    [[nodiscard]] auto IsModel() const noexcept -> bool { return !!_model; }
    [[nodiscard]] auto GetModel() noexcept -> nptr<ModelInstance> { return _model; }
    [[nodiscard]] auto GetModel() const noexcept -> nptr<const ModelInstance> { return _model; }
    [[nodiscard]] auto IsMounted() const noexcept -> bool { return !!_mountMaster; }
    [[nodiscard]] auto GetMountMaster() const noexcept -> ident_t { return _mountMaster; }
    [[nodiscard]] auto GetMountSeat() const noexcept -> hstring { return _mountSeat; }
    [[nodiscard]] auto GetMountedCritters() const noexcept -> const_span<ident_t> { return _mountedCritters; }
#endif
    [[nodiscard]] auto GetNameTextPos(ipos32& pos) const -> bool;

    void Init();
    void ChangeDir(mdir dir);
    void ChangeLookDir(mdir dir);
    void ChangeMoveDir(mdir dir);
    void AppendAnim(CritterStateAnim state_anim, CritterActionAnim action_anim, nptr<Entity> context_item = nullptr);
    void StopAnim();
    void RefreshView(bool no_smooth = false);
    void Process();
    void SynchronizeMoving();
    // Leaves a critter that stopped short of a hex closed to it inside its own one, where the server has it
    void PullOffsetIntoHex();
    void AddExtraOffs(ipos32 offset);
    void RefreshOffs();
    void SetMoving(refcount_ptr<MovingContext> moving);
    // The current plan runs faster than its speed until it has made up the given time
    void SetMovingCatchUp(timespan time);
    void SetMovingServerPlan(uint64_t server_revision, float32_t distance_shift) noexcept;
    void SetPassingCritterId(ident_t cr_id) noexcept { _passingCritterId = cr_id; }
    void StopMoving();
    void MoveAttachedCritters();
#if FO_ENABLE_3D
    void RefreshModel();
    // Draws an attached critter's own model on a seat bone of this critter's model until the attachment ends
    void MountCritter(ptr<CritterHexView> rider, hstring seat_bone);
    void UnmountCritter(ptr<CritterHexView> rider);
#endif

private:
    struct CritterAnim
    {
        CritterStateAnim StateAnim {};
        CritterActionAnim ActionAnim {};
        CritterAnimationFlags Flags {};
        float32_t NormalizedPosition {};
        float32_t Speed {1.0f};
        refcount_nptr<Entity> ContextItem {};
        nptr<const SpriteSheet> Frames {};
        int32_t FrameIndex {};
        timespan FramesDuration {};
    };

#if FO_ENABLE_3D
    auto GetModelLayersData() const -> ptr<const int32_t>;
    void ReleaseMountedModel();
    void DetachMountedRiders();
    void RestoreMountedRiders();
    void RefreshMountedSpriteVisibility();
    void RefreshUnmountedModel();
#endif
    void OnDestroySelf() override;
    void SetupSprite(ptr<MapSprite> mspr) override;
    void ProcessMoving();
    void NormalizeHexOffset();
    void NextAnim();
    void PrepareAnim(CritterAnim& anim, CritterAnimationContext context, int32_t moving_speed);
    void UpdateAnimFrame(CritterAnim& anim);
    void SetAnimSpr(ptr<const SpriteSheet> anim, int32_t frm_index);

    void RefreshAnimOffset(CritterAnim& anim);

    // Integer-pixel displacement from the current MovingContext start to the linear position.
    // Hex snaps preserve it by shifting cur_hex and hex_offset in opposite directions
    auto EvaluateMovementDisplacement() const -> ipos32;

    refcount_nptr<MovingContext> _moving {};
    timespan _movingCatchUpLeft {};
    nanotime _movingCatchUpTime {};
    uint64_t _movingServerRevision {};
    float32_t _movingServerDistanceShift {};
    // A plan waiting at its lease is drawn standing, not walking in place
    bool _movingHeld {};
    ident_t _passingCritterId {};

    nanotime _animStartTime {};
    CritterAnim _idle2dAnim {};
    vector<CritterAnim> _animSequence {};
    optional<CritterAnim> _curAnim {};

    ipos32 _offsAnim {};
    fpos32 _offsExt {};
    fpos32 _offsExtSpeed {};
    nanotime _offsExtNextTime {};

    // Align visual frames with distance along the path; sprite draw anchors stay separate.
    // Direction changes preserve phase; SetMoving and StopMoving reset it
    nptr<const SpriteSheet> _walkAnchorAnim {};
    ipos32 _walkAnchorDisp {};

#if FO_ENABLE_3D
    shared_ptr<ModelSprite> _modelSpr {};
    nptr<ModelInstance> _model {};

    // A mounted rider's model is owned by its master's model; both sides keep ids, never pointers
    ident_t _mountMaster {};
    hstring _mountSeat {};
    vector<ident_t> _mountedCritters {};
#endif
};

FO_END_NAMESPACE
