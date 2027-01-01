// FOnline Engine
// SPDX-License-Identifier: MIT

#include "CritterPreviewSprite.h"

#include "DefaultSprites.h"

#if FO_ENABLE_3D
#include "ModelAnimation.h"
#include "ModelInformation.h"
#include "ModelInstance.h"
#include "ModelSprites.h"
#endif

FO_BEGIN_NAMESPACE

auto CritterPreviewSprite::GetRestingAnimation(const BaseEngine& engine, hstring model_name) -> pair<CritterStateAnim, CritterActionAnim>
{
#if FO_ENABLE_3D
    if (auto anim_info {engine.GetAnimationInfo(model_name)}; anim_info && anim_info->Model) {
        return anim_info->Model->RestingAnimation;
    }
#else
    ignore_unused(engine, model_name);
#endif

    return {CritterStateAnim::None, CritterActionAnim::None};
}

auto CritterPreviewSprite::GetModelLayers(const BaseEngine& engine, const ProtoCritter& proto) -> vector<int32_t>
{
    // Which critter property feeds which model layer is game-specific, so `Mapper.CritterLayerProperties`
    // declares the mapping and a prototype is dressed here without game knowledge in the engine
    const auto& mapping {engine.Settings->Mapper.CritterLayerProperties};
    vector<int32_t> layers {};

    if (mapping.empty()) {
        return layers;
    }

    // The model reads a whole layer set, so a partial one would be read past its end
    layers.resize(MODEL_LAYERS_COUNT);

    auto registrar {proto.GetProperties()->GetRegistrar()};

    for (const auto& pair_text : mapping) {
        auto sep {pair_text.find('=')};

        if (sep == string::npos) {
            logging::write("Critter preview: bad Mapper.CritterLayerProperties entry, expected <PropertyName>=<LayerIndex>: {}", pair_text);
            continue;
        }

        string prop_name {string(strvex(string_view(pair_text).substr(0, sep)).trim())};
        string index_text {string(strvex(string_view(pair_text).substr(sep + 1)).trim())};
        auto prop {registrar->FindProperty(prop_name)};

        if (!prop || prop->IsDisabled()) {
            continue;
        }

        if (!strex(index_text).is_number()) {
            logging::write("Critter preview: bad layer index in Mapper.CritterLayerProperties: {}", pair_text);
            continue;
        }

        int32_t layer_index {strex(index_text).to_int32()};

        if (layer_index < 0) {
            continue;
        }

        if (numeric_cast<size_t>(layer_index) >= layers.size()) {
            logging::write("Critter preview: layer index is outside the model layers in Mapper.CritterLayerProperties: {}", pair_text);
            continue;
        }

        layers[numeric_cast<size_t>(layer_index)] = proto.GetValueAsInt(prop.get());
    }

    return layers;
}

auto CritterPreviewSprite::LoadIdle(BaseEngine& engine, ResourceManager& res_mngr, CritterFramesCache& critter_frames, const ProtoCritter& proto, mdir dir) -> shared_ptr<Sprite>
{
    FO_TRACE_ZONE(Editor);

    hstring model_name {proto.GetModelName()};

    if (!model_name) {
        return nullptr;
    }

    shared_ptr<Sprite> sprite {res_mngr.LoadSprite(model_name, AtlasType::MapSprites, true)};

    if (!sprite) {
        return nullptr;
    }

    auto [state_anim, action_anim] {GetRestingAnimation(engine, model_name)};

    sprite->SetDirection(dir);

#if FO_ENABLE_3D
    if (auto model_spr {sprite.dyn_cast<ModelSprite>()}) {
        auto model {model_spr->GetModel()};

        // Sprite::SetDirection starts a smooth turn that converges only while frames advance, but a preview
        // wants the pose at once, so the directions are snapped and a redraw forced
        model->SetLookDir(dir);
        model->SetMoveDir(dir, false);
        model->RequestRedraw();

        vector<int32_t> layers {GetModelLayers(engine, proto)};
        auto layers_data {layers.empty() ? nptr<const int32_t> {} : nptr<const int32_t> {layers.data()}};

        // No cross-fade, so the first frame is the resting pose and not a blend from the bind pose
        (void)model->PlayAnim(state_anim, action_anim, layers_data, 0.0f, ModelAnimFlags::NoSmooth);
        model->StartMeshGeneration();
        sprite->Prewarm();

        return sprite;
    }
#endif

    // A sprite-sheet critter has no clip table, and the frames that resolve for the empty pair are its idle
    auto frames {critter_frames.GetCritterAnimFrames(model_name, state_anim, action_anim, dir)};

    if (frames) {
        sprite = frames->MakeCopy();
        sprite->PlayDefault();
    }

    sprite->Prewarm();

    return sprite;
}

FO_END_NAMESPACE
