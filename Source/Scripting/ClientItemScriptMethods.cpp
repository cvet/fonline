// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Client.h"
#include "Geometry.h"
#include "ScriptSystem.h"

FO_BEGIN_NAMESPACE

// Returns whether this map item's sprite currently participates in rendering; throws if the item is not on the loaded map
///@ ExportMethod
FO_SCRIPT_API bool Client_Item_IsVisible(ptr<ItemView> self)
{
    auto hex_item {self.dyn_cast<ItemHexView>()};

    if (!hex_item) {
        throw ScriptException("Item is not on map");
    }

    return hex_item->IsMapSpriteVisible();
}

// Returns the current rendered pixel offset of this map item's sprite; throws if the item is not on the loaded map
///@ ExportMethod
FO_SCRIPT_API ipos32 Client_Item_GetSpriteOffset(ptr<ItemView> self)
{
    auto hex_item {self.dyn_cast<ItemHexView>()};

    if (!hex_item) {
        throw ScriptException("Item is not on map");
    }

    return hex_item->GetSpriteOffset();
}

// Returns the hexes covered by this map item, origin first; throws if the item is not on the loaded map
///@ ExportMethod
FO_SCRIPT_API vector<mpos> Client_Item_GetFootprintHexes(ptr<ItemView> self)
{
    auto hex_item {self.dyn_cast<const ItemHexView>()};

    if (!hex_item) {
        throw ScriptException("Item is not on map");
    }

    return hex_item->GetFootprintHexes();
}

// Projects a draw-root-relative local sprite point of the visible copy at the requested hex into holder map pixels and depth correction.
// Returns false with zero outputs when the hex is outside the bounded view or the copy/anchor is unavailable; throws for off-map items or invalid hexes
///@ ExportMethod
FO_SCRIPT_API bool Client_Item_GetSpriteMapAnchor(ptr<ItemView> self, mpos hex, ipos32 localOffset, ipos32& mapOffset, float32_t& depthOffset)
{
    auto hex_item {self.dyn_cast<ItemHexView>()};

    if (!hex_item) {
        throw ScriptException("Item is not on map");
    }

    auto map {hex_item->GetMap()};
    msize map_size {map->GetSize()};

    if (!map_size.is_valid_pos(hex)) {
        throw ScriptException("Invalid hex arg");
    }

    optional<pair<ipos32, float32_t>> anchor {};

    if (map->IsHexInViewArea(hex)) {
        nptr<const MapSprite> visible_spr {hex_item->GetVisibleMapSpriteAtHex(hex)};

        if (visible_spr) {
            anchor = map->GetEngine()->SprMngr.GetMapSpritePointAnchor(visible_spr, localOffset);
        }
    }

    ipos32 result_offset {};
    float32_t result_depth {};

    if (anchor) {
        result_offset = anchor->first;
        result_depth = anchor->second;
    }

    mapOffset = result_offset;
    depthOffset = result_depth;

    return anchor.has_value();
}

// Creates a standalone client-side clone with the same id, prototype, and property values without inserting it into a map or inventory
///@ ExportMethod PassOwnership
FO_SCRIPT_API ptr<ItemView> Client_Item_Clone(ptr<ItemView> self)
{
    auto cloned_item {self->CreateRefClone()};
    cloned_item->AddRef();
    return cloned_item;
}

static void ItemGetMapPos(ptr<ItemView> item, mpos& hex)
{
    auto map {item->GetEngine()->GetCurMap()};

    if (!map) {
        throw ScriptException("Map is not loaded");
    }

    switch (item->GetOwnership()) {
    case ItemOwnership::CritterInventory: {
        auto cr {map->GetCritter(item->GetCritterId())};
        if (!cr) {
            throw ScriptException("Invalid critter ownership, critter not found");
        }

        hex = cr->GetHex();
    } break;
    case ItemOwnership::MapHex: {
        hex = item->GetHex();
    } break;
    case ItemOwnership::ItemContainer: {
        if (item->GetId() == item->GetContainerId()) {
            throw ScriptException("Invalid container ownership, crosslinks");
        }

        auto cont {map->GetItem(item->GetContainerId())};
        if (!cont) {
            throw ScriptException("Invalid container ownership, container not found");
        }

        // Look recursively
        ItemGetMapPos(cont, hex);
    } break;
    default:
        throw ScriptException("Invalid item ownership");
    }
}

// Resolves the item's map hex from direct map ownership, its owning critter, or recursively through containing items; throws when the map or ownership chain is invalid
///@ ExportMethod
FO_SCRIPT_API void Client_Item_GetMapPos(ptr<ItemView> self, mpos& hex)
{
    if (!self->GetEngine()->GetCurMap()) {
        throw ScriptException("Map is not loaded");
    }

    ItemGetMapPos(self, hex);
}

// Reports whether this map item's sprite animation is playing; returns false for items outside the map view
///@ ExportMethod
FO_SCRIPT_API bool Client_Item_IsAnimPlaying(ptr<ItemView> self)
{
    if (auto hex_item {self.dyn_cast<const ItemHexView>()}) {
        return hex_item->GetAnim()->IsPlaying();
    }

    return false;
}

// Starts the named sprite animation for a map item with the requested looping and reverse modes; does nothing for items outside the map view
///@ ExportMethod
FO_SCRIPT_API void Client_Item_PlayAnim(ptr<ItemView> self, hstring animName, bool looped, bool reversed)
{
    if (auto hex_item {self.dyn_cast<ItemHexView>()}) {
        hex_item->PlayAnim(animName, looped, reversed);
    }
}

// Stops the current sprite animation for a map item; does nothing for items outside the map view
///@ ExportMethod
FO_SCRIPT_API void Client_Item_StopAnim(ptr<ItemView> self)
{
    if (auto hex_item {self.dyn_cast<ItemHexView>()}) {
        hex_item->StopAnim();
    }
}

// Sets the normalized playback phase of a map item's sprite animation; does nothing for items outside the map view
///@ ExportMethod
FO_SCRIPT_API void Client_Item_SetAnimPhase(ptr<ItemView> self, float32_t normalizedPhase)
{
    if (auto hex_item {self.dyn_cast<ItemHexView>()}) {
        hex_item->SetAnimPhase(normalizedPhase);
    }
}

// Sets the directional variant used by a map item's sprite animation; does nothing for items outside the map view
///@ ExportMethod
FO_SCRIPT_API void Client_Item_SetAnimDir(ptr<ItemView> self, mdir dir)
{
    if (auto hex_item {self.dyn_cast<ItemHexView>()}) {
        hex_item->SetAnimDir(dir);
    }
}

///@ ApiContract script.method.client.Item.SetAnimSpeed experimental Since=2026.1.205-dev
// Sets the playback rate multiplier of a map item's sprite animation, kept across picture changes; 1 is the authored rate, 0 holds the pose; does nothing for items outside the map view
///@ ExportMethod
FO_SCRIPT_API void Client_Item_SetAnimSpeed(ptr<ItemView> self, float32_t speed)
{
    if (!std::isfinite(speed) || speed < 0.0f) {
        throw ScriptException("Animation speed must be finite and nonnegative", speed);
    }

    if (auto hex_item {self.dyn_cast<ItemHexView>()}) {
        hex_item->SetAnimSpeed(speed);
    }
}

///@ ApiContract script.method.client.Item.SetAnimWeight experimental Since=2026.1.205-dev
// Sets the 0..1 share of a map item's skeletal animation pose over its rest pose, kept across picture changes; sprites without a rest pose ignore it; does nothing for items outside the map view
///@ ExportMethod
FO_SCRIPT_API void Client_Item_SetAnimWeight(ptr<ItemView> self, float32_t weight)
{
    if (!std::isfinite(weight) || weight < 0.0f || weight > 1.0f) {
        throw ScriptException("Animation weight must be within 0..1", weight);
    }

    if (auto hex_item {self.dyn_cast<ItemHexView>()}) {
        hex_item->SetAnimWeight(weight);
    }
}

// Reports whether this map item is undergoing client-side visual movement; returns false for items outside the map view
///@ ExportMethod
FO_SCRIPT_API bool Client_Item_IsMoving(ptr<ItemView> self)
{
    if (auto hex_item {self.dyn_cast<const ItemHexView>()}) {
        return hex_item->IsMoving();
    }

    return false;
}

// Starts client-side visual movement of a map item toward the target hex at the requested speed; does nothing for items outside the map view
///@ ExportMethod
FO_SCRIPT_API void Client_Item_MoveToHex(ptr<ItemView> self, mpos hex, float32_t speed)
{
    if (auto hex_item {self.dyn_cast<ItemHexView>()}) {
        hex_item->MoveToHex(hex, speed);
    }
}

// Returns a snapshot of handles to the item's immediate contained items, without recursively flattening nested containers
///@ ExportMethod
FO_SCRIPT_API vector<ptr<ItemView>> Client_Item_GetInnerItems(ptr<ItemView> self)
{
    span<refcount_ptr<ItemView>> inner_items {self->GetInnerItems()};

    vector<ptr<ItemView>> items {};
    items.reserve(inner_items.size());

    for (size_t i {0}; i < inner_items.size(); i++) {
        items.emplace_back(inner_items[i]);
    }

    return items;
}

// Returns the map sprite's current rendered alpha, or 255 for an item outside the map view
///@ ExportMethod
FO_SCRIPT_API uint8_t Client_Item_GetAlpha(ptr<ItemView> self)
{
    auto hex_item {self.dyn_cast<ItemHexView>()};
    if (!hex_item) {
        return 0xFF;
    }

    return hex_item->GetCurAlpha();
}

// Fades a map item's sprite toward the requested target alpha; does nothing for items outside the map view
///@ ExportMethod
FO_SCRIPT_API void Client_Item_SetAlpha(ptr<ItemView> self, uint8_t alpha)
{
    if (auto hex_item {self.dyn_cast<ItemHexView>()}) {
        hex_item->SetTargetAlpha(alpha);
    }
}

///@ ApiContract script.method.client.Item.CompleteFade experimental Since=2026.1.279-dev
// Completes the map item's current fade at once and shows its target alpha, for example when a received item replaces a broken one; does nothing for a finishing item or an item outside the map view
///@ ExportMethod
FO_SCRIPT_API void Client_Item_CompleteFade(ptr<ItemView> self)
{
    if (auto hex_item {self.dyn_cast<ItemHexView>()}) {
        hex_item->CompleteFade();
    }
}

// Starts the standard fade-out and finish sequence for a map item once; does nothing for items outside the map view
///@ ExportMethod
FO_SCRIPT_API void Client_Item_Finish(ptr<ItemView> self)
{
    if (auto hex_item {self.dyn_cast<ItemHexView>()}) {
        if (!hex_item->IsFinishing()) {
            hex_item->Finish();
        }
    }
}

FO_END_NAMESPACE
