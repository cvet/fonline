// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ItemHexView.h"

#include "Client.h"
#include "DefaultSprites.h"
#include "EffectManager.h"
#include "ItemFootprint.h"
#include "MapSprite.h"
#include "MapView.h"

FO_BEGIN_NAMESPACE

ItemHexView::ItemHexView(ptr<MapView> map, ident_t id, ptr<const ProtoItem> proto, nptr<const Properties> props) :
    ItemView(map->GetEngine(), id, proto, props),
    HexView(map)
{
}

void ItemHexView::OnDestroySelf()
{
    ItemView::OnDestroySelf();

    // Release atlas-backed sprites at logical destroy: a wrapper-retained entity must reach a memory-only final
    // destructor, because its dtor can run after the SpriteManager is gone
    _spr = nullptr;
    _anim = nullptr;
}

void ItemHexView::Init()
{
    if (GetIsTile()) {
        SetDrawEffect(GetIsRoofTile() ? _engine->EffectMngr.Effects.Roof : _engine->EffectMngr.Effects.Tile);
    }
    else if (GetDrawFlatten()) {
        SetDrawEffect(_engine->EffectMngr.Effects.Flat.get());
    }
    else {
        SetDrawEffect(_engine->EffectMngr.Effects.Generic);
    }

    RefreshDrawEffect();
    RefreshAnim();
    RefreshAlpha();
}

void ItemHexView::RefreshDrawEffect()
{
    hstring sprite_effect {GetSpriteEffect()};

    // The map sprites borrow the override slot, so a changed effect reaches them without rebuilding the sprite
    SetDrawEffectOverride(sprite_effect ? nptr<RenderEffect> {_engine->EffectMngr.ResolveEffect(GetDrawEffect(), sprite_effect.as_str())} : nptr<RenderEffect> {});
}

void ItemHexView::SetupSprite(ptr<MapSprite> mspr)
{
    HexView::SetupSprite(mspr);

    mspr->SetElevation(GetDrawElevation());
    mspr->SetColor(GetColorize() ? GetColorizeColor() : ucolor::clear);
    mspr->SetEggAppearence(GetEggType());
    mspr->SetEggStructure(GetIsWall() || (GetIsTile() && GetIsRoofTile()));

    // Sprites below the light pass are lit by the light render target, so vertex light would count twice
    if (!GetNoLightInfluence() && mspr->GetDrawOrder() >= DrawOrderType::PreLight) {
        _map->SetupSpriteLight(mspr, GetCorner());
    }

    if (!mspr->IsHidden() && GetHideSprite()) {
        mspr->SetHidden(true);
    }
}

auto ItemHexView::GetAnim() const -> ptr<const Sprite>
{
    FO_VERIFY_AND_THROW(_anim, "Item has no animation sprite");
    return _anim;
}

void ItemHexView::Process()
{
    if (IsFading()) {
        ProcessFading();
    }

    if (_isMoving) {
        nanotime time {_engine->GameTime.GetFrameTime()};
        timespan elapsed {time - _moveUpdateLastTime};
        _moveUpdateLastTime = time;

        _moveCurOffset += _moveStepOffset * _moveSpeed * elapsed.to_ms<float32_t>();
        RefreshOffs();

        float32_t dist {(_moveCurOffset - _moveStartOffset).dist()};

        if (dist >= _moveWholeDist) {
            _moveCurOffset = _moveStartOffset + _moveStepOffset * _moveWholeDist;
            _isMoving = false;
        }

        int32_t proc {_moveWholeDist > 0.0f ? iround<int32_t>(dist / _moveWholeDist * 100.0f) : 100};
        auto step_hex {_moveSteps[_moveSteps.size() * numeric_cast<size_t>(std::min(proc, 99)) / 100]};

        if (auto hex {GetHex()}; hex != step_hex) {
            const auto [x, y] {GeometryHelper::GetHexOffset(hex, step_hex)};

            _moveStartOffset.x -= numeric_cast<float32_t>(x);
            _moveStartOffset.y -= numeric_cast<float32_t>(y);
            _moveCurOffset.x -= numeric_cast<float32_t>(x);
            _moveCurOffset.y -= numeric_cast<float32_t>(y);
            RefreshOffs();

            _map->MoveItem(this, step_hex);
        }
    }
}

void ItemHexView::MoveToHex(mpos hex, float32_t speed)
{
    auto cur_hex {GetHex()};

    if (cur_hex == hex) {
        _isMoving = false;
        return;
    }

    _isMoving = true;
    _moveSpeed = speed;

    _moveSteps.clear();
    _moveSteps.emplace_back(cur_hex);
    _map->TraceBullet(cur_hex, hex, 0, 0.0f, nullptr, CritterFindType::Any, nullptr, nullptr, &_moveSteps, false);

    ipos32 pos_offset {GeometryHelper::GetHexOffset(cur_hex, hex)};
    pos_offset.y += _engine->Random(5, 25); // Center of body

    _moveStepOffset = GeometryHelper::GetStepsCoords({}, pos_offset);
    _moveWholeDist = fpos32(pos_offset).dist();

    // The authored screen shift is re-applied by every offset refresh, so the movement starts without it
    ipos32 screen_shift {GetGeometryScreenShift()};
    _moveStartOffset = fpos32(ipos32 {_sprOffset.x - screen_shift.x, _sprOffset.y - screen_shift.y});
    _moveCurOffset = _moveStartOffset;
    _moveDir = mdir(iround<int32_t>(GeometryHelper::GetDirAngle(cur_hex, hex)));
    _moveUpdateLastTime = _engine->GameTime.GetFrameTime();
}

void ItemHexView::RefreshAlpha()
{
    SetDefaultAlpha(GetColorize() ? GetColorizeColor().comp.a : 0xFF);
}

void ItemHexView::PlayAnim(hstring anim_name, bool looped, bool reversed)
{
    _animName = anim_name;
    _animLooped = looped;
    _animReversed = reversed;
    _animStopped = false;
    _animControlled = true;
    _animPhase = reversed ? 0.0f : 1.0f;

    if (_anim) {
        _anim->Play(_animName, _animLooped, _animReversed);
    }
}

void ItemHexView::StopAnim()
{
    _animStopped = true;
    _animControlled = true;

    if (_anim) {
        _anim->Stop();
    }
}

void ItemHexView::SetAnimPhase(float32_t normalized_phase)
{
    FO_VERIFY_AND_THROW(std::isfinite(normalized_phase), "Item animation phase must be finite");

    _animPhase = normalized_phase;

    if (_anim) {
        _anim->SetPhase(normalized_phase);
    }
}

void ItemHexView::SetAnimDir(mdir dir)
{
    _animDir = dir;

    if (_anim) {
        _anim->SetDirection(dir);
    }
}

void ItemHexView::SetAnimSpeed(float32_t speed)
{
    _animSpeed = speed;

    if (_anim) {
        _anim->SetSpeed(_animSpeed);
    }
}

void ItemHexView::SetAnimWeight(float32_t weight)
{
    _animWeight = weight;

    if (_anim) {
        _anim->SetWeight(_animWeight);
    }
}

void ItemHexView::RefreshAnim()
{
    bool is_anim_init {!_anim || (_pictureMissing && !_animControlled)};
    auto pic_name {GetPicMap()};
    shared_ptr<Sprite> anim {};
    bool picture_missing {false};

    if (pic_name) {
        anim = _engine->ResMngr.LoadSprite(pic_name, AtlasType::MapSprites, GetDir());
    }

    if (anim) {
        if (_map->IsMapperMode()) {
            anim->Stop();
            anim->SetPhase(0.0f);
        }
        else if (is_anim_init) {
            anim->SetSpeed(_animSpeed);
            anim->SetWeight(_animWeight);
            anim->PlayDefault();

            // What scripts have asked of the stub, which could not show it
            if (_animPhase.has_value()) {
                anim->SetPhase(*_animPhase);
            }
            if (_animDir.has_value()) {
                anim->SetDirection(*_animDir);
            }
        }
        else {
            anim->SetSpeed(_animSpeed);
            anim->SetWeight(_animWeight);
            anim->SetPhase(_animPhase.value_or(0.0f));
            anim->SetDirection(_animDir.value_or(mdir {}));

            if (!_animStopped && _animLooped) {
                anim->Play(_animName, _animLooped, _animReversed);
            }
        }
    }
    else {
        anim = _engine->ResMngr.GetItemDefaultSpr();
        picture_missing = !!pic_name;
    }

    std::swap(_anim, anim);
    _spr = _anim;
    _pictureMissing = picture_missing;
    RefreshOffs();
}

auto ItemHexView::GetEggType() const noexcept -> EggAppearenceType
{
    if (GetDisableEgg() || GetDrawFlatten()) {
        return EggAppearenceType::None;
    }

    switch (GetCorner()) {
    case CornerType::South:
        return EggAppearenceType::ByXOrY;
    case CornerType::North:
        return EggAppearenceType::ByXAndY;
    case CornerType::EastWest:
    case CornerType::West:
        return EggAppearenceType::ByY;
    case CornerType::East:
    case CornerType::NorthSouth:
        return EggAppearenceType::ByX;
    }

    return EggAppearenceType::None;
}

void ItemHexView::RefreshOffs()
{
    auto offset {GetOffset()};
    _sprOffset = ipos32 {offset.x, offset.y};
    _rootOffset = ipos32 {offset.x, offset.y};

    // The shift places the visual only: the root offset stays on the logical root of the object for depth sorting
    ipos32 screen_shift {GetGeometryScreenShift()};
    _sprOffset = ipos32 {_sprOffset.x + screen_shift.x, _sprOffset.y + screen_shift.y};

    if (_isMoving) {
        _sprOffset.x += iround<int32_t>(_moveCurOffset.x);
        _sprOffset.y += iround<int32_t>(_moveCurOffset.y);
    }
}

auto ItemHexView::GetGeometryScreenShift() const -> ipos32
{
    auto angle {ItemFootprint::GetAngle(*_engine, GetPicMap(), GetDir())};

    return angle ? angle->ScreenShift : ipos32 {};
}

auto ItemHexView::GetStrips(mpos hex) const -> vector<ItemStrip>
{
    // A sprite that cannot draw a region stays whole and sorts by its own hex
    if (!ItemFootprint::IsCutIntoStrips(*this) || !AtlasSprite::FindRegionDrawable(GetSprite())) {
        return {};
    }

    return ItemFootprint::GetStrips(*_engine, GetPicMap(), hex, GetDir(), _map->GetSize());
}

auto ItemHexView::GetDrawElevation() const -> int16_t
{
    return GetIsTile() && GetIsRoofTile() ? numeric_cast<int16_t>(_engine->Settings->Geometry.MapRoofElevation) : GetElevation();
}

auto ItemHexView::GetFootprintHexes() const -> vector<mpos>
{
    vector<mpos> hexes {GetHex()};

    if (_multihexEntries) {
        hexes.insert(hexes.end(), _multihexEntries->begin(), _multihexEntries->end());
    }

    return hexes;
}

void ItemHexView::SetMultihexEntries(vector<mpos> entries)
{
    if (!entries.empty()) {
        if (!_multihexEntries) {
            _multihexEntries.emplace();
        }

        *_multihexEntries = std::move(entries);
    }
    else {
        _multihexEntries.reset();
    }
}

FO_END_NAMESPACE
