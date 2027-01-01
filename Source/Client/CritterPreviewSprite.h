// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "CritterFramesCache.h"
#include "EngineBase.h"
#include "ResourceManager.h"
#include "SpriteManager.h"

FO_BEGIN_NAMESPACE

// A critter prototype posed for a preview: the dressed model layers and the resting pose that the tools show
namespace CritterPreviewSprite
{
    // The clip that poses a model outside the game world: the first one its description declares, None for a sprite or a model without clips
    auto GetRestingAnimation(const BaseEngine& engine, hstring model_name) -> pair<CritterStateAnim, CritterActionAnim>;
    // The model layer values the prototype properties feed, as Mapper.CritterLayerProperties maps them; empty without a mapping
    auto GetModelLayers(const BaseEngine& engine, const ProtoCritter& proto) -> vector<int32_t>;
    // The resting sprite of the prototype facing a direction, or null when it declares no model or the model cannot be loaded
    auto LoadIdle(BaseEngine& engine, ResourceManager& res_mngr, CritterFramesCache& critter_frames, const ProtoCritter& proto, mdir dir) -> shared_ptr<Sprite>;
}

FO_END_NAMESPACE
