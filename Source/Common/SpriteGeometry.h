// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "Geometry.h"

FO_BEGIN_NAMESPACE

class FileSystem;

constexpr string_view SPRITE_GEOMETRY_DIRECTORY {"SpriteGeometry"};
constexpr int32_t SPRITE_GEOMETRY_VERSION {1};

// Object box in map world units: width lies along ground X, depth along ground Z, height is in elevation units;
// Yaw is the constant turn of the base in degrees, clockwise as mdir, added to every angle and kept within 0..360
struct SpriteGeometryBox
{
    float32_t Width {};
    float32_t Depth {};
    float32_t Height {};
    float32_t Yaw {};
};

// Placement of the box at one angle relative to the main hex; StripCuts are ascending screen X offsets
// and StripHexes index footprint hexes in MultihexLines first-visit order, 0 being the main hex
struct SpriteGeometryAngle
{
    int16_t Angle {};
    fpos32 GroundShift {};
    ipos32 ScreenShift {};
    vector<uint8_t> MultihexLines {};
    vector<int32_t> StripCuts {};
    vector<int32_t> StripHexes {};
};

// Vertical strips of a picture standing on footprint hexes: Cuts are ascending screen X offsets from the first hex,
// and Hexes index the footprint hexes, one per strip, the strip lying between its neighbouring cuts
struct SpriteGeometryStrips
{
    vector<int32_t> Cuts {};
    vector<int32_t> Hexes {};
};

// Angles are ascending
struct SpriteGeometry
{
    SpriteGeometryBox Box {};
    int32_t FootprintCoverage {};
    vector<SpriteGeometryAngle> Angles {};
};

// Candidate box placement inside the main hex cell; Hexes are the claimed raw hexes, the main hex first,
// and Margin is the distance to the threshold of the most contested hex that the base touches
struct SpriteGeometryPlacement
{
    fpos32 Shift {};
    float32_t ShiftLength {};
    vector<ipos32> Hexes {};
    float32_t Iou {};
    float32_t Margin {};
};

struct SpriteGeometryFileEntry
{
    string SourcePath {};
    string ResourcePath {};
    SpriteGeometry Geometry {};
};

// Ground plane: fpos32.x is screen X, fpos32.y is the ground Z of GeometryHelper::GetHexWorldPos (+Z points to the camera)
namespace SpriteGeometryHelper
{
    auto ComputeAngle(const SpriteGeometryBox& box, int16_t angle, int32_t coverage_percent) -> SpriteGeometryAngle;
    // Column k spans [k * C, (k + 1) * C) of screen X from the first hex, C being half a hex width, and belongs to the
    // covering hex nearest to the camera, which is the front edge of the footprint
    auto ComputeStrips(const_span<ipos32> raw_hexes) -> SpriteGeometryStrips;
    // Index of the connected placement that ComputeAngle keeps: each criterion in turn (largest IoU, largest margin,
    // shortest shift) keeps the candidates near its best value, and candidate order breaks the final tie
    auto SelectPlacement(const SpriteGeometryBox& box, int16_t angle, const vector<SpriteGeometryPlacement>& placements) -> size_t;
    auto ResolveAngleIndex(const SpriteGeometry& geometry, mdir dir) -> size_t;
    auto GetHexGroundPos(ipos32 raw_hex) -> fpos32;
    auto GetCellPolygon() -> vector<fpos32>;
    auto GetPolygonArea(const_span<fpos32> polygon) -> float32_t;
    // Folds a finite yaw into 0..360, where 360 itself is 0
    auto NormalizeBoxYaw(float32_t yaw) -> float32_t;
    // Empty when the baker accepts the box: positive finite sizes and a finite yaw that NormalizeBoxYaw can fold
    auto GetBoxError(const SpriteGeometryBox& box) -> string_view;
    // The base is turned by the angle plus the box yaw
    auto GetBoxBasePolygon(const SpriteGeometryBox& box, int16_t angle, fpos32 shift) -> vector<fpos32>;
    auto GetCellCoverage(const_span<fpos32> base, ipos32 raw_hex) -> float32_t;
    auto GetCellCoverage(const_span<fpos32> base, const_span<fpos32> cell, ipos32 raw_hex) -> float32_t;
    auto EncodeMultihexLines(const_span<ipos32> raw_hexes, ipos32 raw_origin) -> vector<uint8_t>;
    // Raw hexes in the order consumers first reach them when they replay the lines from the origin; the origin is first
    auto GetWalkOrder(const_span<uint8_t> lines, ipos32 raw_origin) -> vector<ipos32>;

    // Per-pack index document; entries are written sorted by resource path, and on a resource clash
    // the highest-priority (most recently mounted) pack wins, as for SpriteInfo
    auto WriteFile(const vector<SpriteGeometryFileEntry>& entries) -> string;
    auto ReadFile(string_view file_name, string_view content) -> vector<SpriteGeometryFileEntry>;
    auto ReadAll(const FileSystem& resources, hash_resolver& hashes) -> unordered_map<hstring, SpriteGeometry>;
}

FO_END_NAMESPACE
