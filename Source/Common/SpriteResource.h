// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "AnimationInfo.h"

FO_BEGIN_NAMESPACE

constexpr uint8_t SPRITE_RESOURCE_MAGIC {43};
constexpr uint8_t SPRITE_RESOURCE_VERSION {5};
// Highest number of frame pixels a sprite can declare per map unit along each axis
constexpr int32_t SPRITE_RESOURCE_MAX_DENSITY {4};

enum class SpriteMeshKind : uint8_t
{
    Quad = 0,
    Empty = 1,
    Mesh = 2,
};

struct SpriteMeshData
{
    isize32 SourceSize {};
    ipos32 SourceOffset {};
    vector<ipos32> Vertices {};
    vector<uint16_t> Indices {};
};

// Sizes, mesh points and Offset are in frame pixels, NextOffset is in map units
struct SpriteResourceFrameData
{
    optional<int32_t> SharedFrameIndex {};
    ipos32 Offset {};
    isize32 Size {};
    ipos32 NextOffset {};
    timespan Duration {};
    vector<ucolor> Pixels {};
    optional<SpriteMeshData> Mesh {};
};

struct SpriteResourceDirectionData
{
    vector<SpriteResourceFrameData> Frames {};
};

struct SpriteResourceData
{
    AnimationInfo Animation {};
    // Frame pixels per map unit along each axis, the same for every frame
    int32_t Density {1};
    // Render effect resource path declared by the source FOFRM; empty when the image carries none
    string Effect {};
    vector<SpriteResourceDirectionData> Directions {};
};

struct SpriteResourceImageData
{
    isize32 Size {};
    vector<ucolor> Pixels {};
};

auto ReadSpriteResource(const_span<uint8_t> data) -> SpriteResourceData;
// Validates the whole container but decodes only one direction; the result then holds that direction alone
auto ReadSpriteResourceDirection(const_span<uint8_t> data, int32_t direction) -> SpriteResourceData;
auto ExtractSpriteResourceFrameImage(SpriteResourceFrameData frame) -> SpriteResourceImageData;

FO_END_NAMESPACE
