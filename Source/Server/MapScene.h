// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "Geometry.h"

FO_BEGIN_NAMESPACE

class Map;

struct MapSceneCritter
{
    ident_t Id {};
    hstring Proto {};
    mpos Hex {};
    mdir Dir {};
    ipos16 HexOffset {};
    bool ControlledByPlayer {};
    hstring ModelName {};
    int16_t Elevation {};
    int32_t ScaleFactor {};
    bool HideSprite {};
    int32_t MovingSpeed {};
};

struct MapSceneItem
{
    ident_t Id {};
    hstring Proto {};
    mpos Hex {};
    mdir Dir {};
    bool Hidden {};
    bool RuntimeStatic {};
    hstring PicMap {};
    ipos16 Offset {};
    bool HideSprite {};
    bool AlwaysHideSprite {};
};

struct MapSceneFrame
{
    nanotime Time {};
    ident_t MapId {};
    hstring MapProto {};
    ident_t LocationId {};
    vector<MapSceneCritter> Critters {};
    vector<MapSceneItem> Items {};
    vector<ident_t> RemovedStaticItems {};
};

// The caller covers the live map. The frame holds no entities, but its hashes belong to the server's hash pool
auto CaptureMapScene(ptr<const Map> map) -> MapSceneFrame;

FO_END_NAMESPACE
