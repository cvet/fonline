// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "Geometry.h"
#include "HexView.h"
#include "ItemFootprint.h"
#include "ItemView.h"
#include "SpriteManager.h"

FO_BEGIN_NAMESPACE

class ItemHexView final : public ItemView, public HexView
{
public:
    ItemHexView() = delete;
    ItemHexView(ptr<MapView> map, ident_t id, ptr<const ProtoItem> proto, nptr<const Properties> props = nullptr);
    ItemHexView(const ItemHexView&) = delete;
    ItemHexView(ItemHexView&&) noexcept = delete;
    auto operator=(const ItemHexView&) = delete;
    auto operator=(ItemHexView&&) noexcept = delete;
    ~ItemHexView() override = default;

    [[nodiscard]] auto GetEggType() const noexcept -> EggAppearenceType;
    [[nodiscard]] auto IsNeedProcess() const -> bool { return _isMoving || IsFading(); }
    [[nodiscard]] auto GetAnim() const -> ptr<const Sprite>;
    [[nodiscard]] auto IsMoving() const noexcept -> bool { return _isMoving; }
    [[nodiscard]] auto IsPictureMissing() const noexcept -> bool { return _pictureMissing; }
    [[nodiscard]] auto HasMultihexEntries() const noexcept -> bool { return !!_multihexEntries; }
    [[nodiscard]] auto GetMultihexEntries() const noexcept -> nptr<const vector<mpos>> { return _multihexEntries ? nptr<const vector<mpos>> {&*_multihexEntries} : nullptr; }
    [[nodiscard]] auto GetFootprintHexes() const -> vector<mpos>;
    // Strips the item is drawn as at the hex: only standing items with a region-drawable sprite are cut
    [[nodiscard]] auto GetStrips(mpos hex) const -> vector<ItemStrip>;
    [[nodiscard]] auto GetDrawElevation() const -> int16_t;

    void Init();
    void Process();
    void RefreshAlpha();
    void PlayAnim(hstring anim_name, bool looped, bool reversed);
    void StopAnim();
    void SetAnimPhase(float32_t normalized_phase);
    void SetAnimDir(mdir dir);
    void SetAnimSpeed(float32_t speed);
    void SetAnimWeight(float32_t weight);
    void RefreshAnim();
    void RefreshDrawEffect();
    void MoveToHex(mpos hex, float32_t speed);
    void RefreshOffs();
    void SetMultihexEntries(vector<mpos> entries);

private:
    void OnDestroySelf() override;
    void SetupSprite(ptr<MapSprite> mspr) override;
    auto GetGeometryScreenShift() const -> ipos32;

    shared_ptr<Sprite> _anim {};
    bool _pictureMissing {}; // The stub stands in for a picture that could not be loaded
    bool _animControlled {}; // Scripts have already played or stopped it, so the default animation does not start by itself
    hstring _animName {};
    bool _animLooped {};
    bool _animReversed {};
    bool _animStopped {};
    optional<float32_t> _animPhase {};
    optional<mdir> _animDir {};
    float32_t _animSpeed {1.0f};
    float32_t _animWeight {1.0f};

    bool _isMoving {};
    float32_t _moveSpeed {};
    fpos32 _moveStepOffset {};
    fpos32 _moveStartOffset {};
    fpos32 _moveCurOffset {};
    float32_t _moveWholeDist {};
    nanotime _moveUpdateLastTime {};
    mdir _moveDir {};
    vector<mpos> _moveSteps {};

    optional<vector<mpos>> _multihexEntries {};
};

FO_END_NAMESPACE
