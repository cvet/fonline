// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "ConfigFile.h"
#include "SpriteGeometry.h"

FO_BEGIN_NAMESPACE

struct ImageRecipe
{
    ConfigFile Values;
    map<string, vector<string>> References {};
    string Source {};
    optional<SpriteGeometryBox> Box {};
    vector<pair<int16_t, string>> AngleSections {};
    // Render effect resource path baked into the image; empty when the root section declares none
    string Effect {};
    // Frame pixels per map unit declared by the root section
    optional<int32_t> Density {};
};

auto ParseImageRecipe(string_view descriptor_path, string_view text) -> ImageRecipe;

FO_END_NAMESPACE
