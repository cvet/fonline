// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "AnimationInfo.h"

FO_BEGIN_NAMESPACE

constexpr uint8_t SPRITE_RESOURCE_MAGIC {43};
constexpr uint8_t SPRITE_RESOURCE_VERSION {4};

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

// Pixels a hit test accepts: those with alpha above the threshold
struct SpriteHitMask
{
    int32_t Threshold {};
    vector<bool> Pixels {};
};

struct SpriteResourceFrameData
{
    optional<int32_t> SharedFrameIndex {};
    ipos32 Offset {};
    isize32 Size {};
    ipos32 NextOffset {};
    timespan Duration {};
    vector<ucolor> Pixels {};
    optional<SpriteMeshData> Mesh {};
    // Built apart from decoding, by whoever knows the threshold
    optional<SpriteHitMask> HitMask {};
};

struct SpriteResourceDirectionData
{
    vector<SpriteResourceFrameData> Frames {};
};

struct SpriteResourceData
{
    AnimationInfo Animation {};
    // Render effect resource path declared by the source FOFRM; empty when the image carries none
    string Effect {};
    vector<SpriteResourceDirectionData> Directions {};
};

struct SpriteResourceImageData
{
    isize32 Size {};
    vector<ucolor> Pixels {};
    // Taken over from the frame, and absent when the image is not the frame's own picture
    optional<SpriteHitMask> HitMask {};
};

auto EstimateSpriteResourceStorage(const_span<uint8_t> data, size_t limit) -> optional<size_t>;
auto MeasureSpriteResourceStorage(const SpriteResourceData& resource, size_t limit) -> optional<size_t>;

auto ReadSpriteResource(const_span<uint8_t> data) -> SpriteResourceData;
// Validates the whole container but decodes only one direction; the result then holds that direction alone
auto ReadSpriteResourceDirection(const_span<uint8_t> data, int32_t direction) -> SpriteResourceData;
auto ExtractSpriteResourceFrameImage(SpriteResourceFrameData frame) -> SpriteResourceImageData;

auto MakeSpriteHitMask(const_span<ucolor> pixels, int32_t threshold) -> SpriteHitMask;
void BuildSpriteHitMasks(SpriteResourceData& resource, int32_t threshold);

FO_END_NAMESPACE
