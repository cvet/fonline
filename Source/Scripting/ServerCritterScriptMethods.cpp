// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Geometry.h"
#include "Movement.h"
#include "ScriptSystem.h"
#include "Server.h"

FO_BEGIN_NAMESPACE

// Run the init callback and store its name as the init script
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_SetupScript(ptr<Critter> self, ScriptFunc<void, ptr<Critter>, bool> initFunc)
{
    if (initFunc.IsDelegate()) {
        throw ScriptException("Init function must not be a delegate");
    }

    // The init script may take the critter away from the holder that covers it
    EnsureEntitySynced(self);

    if (!ScriptHelpers::CallInitScript(self->GetEngine(), self, initFunc.GetName().first, true)) {
        throw ScriptException("Call init failed", initFunc.GetName().first);
    }

    // The init script may have destroyed the critter
    if (!self->IsDestroyed()) {
        self->SetInitScript(initFunc.GetName().first);
    }
}

// Run the named init script and store its name
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_SetupScriptEx(ptr<Critter> self, hstring initFunc)
{
    EnsureEntitySynced(self);

    if (!ScriptHelpers::CallInitScript(self->GetEngine(), self, initFunc, true)) {
        throw ScriptException("Call init failed", initFunc);
    }

    // The init script may have destroyed the critter
    if (!self->IsDestroyed()) {
        self->SetInitScript(initFunc);
    }
}

// Return whether this critter is currently moving
///@ ExportMethod ReadOnly
FO_SCRIPT_API bool Server_Critter_IsMoving(ptr<Critter> self)
{
    return self->IsMoving();
}

// Return a snapshot of the current movement context or of the last retained one when movement has stopped
///@ ExportMethod PassOwnership
FO_SCRIPT_API nptr<MovingContext> Server_Critter_GetMovingContext(ptr<Critter> self)
{
    auto moving {self->GetMovingContext()};

    return moving ? moving->MakeSnapshot().release_ownership() : nullptr;
}

// Return the revision of this critter's movement state, which changes whenever a movement plan starts or stops
///@ ExportMethod
FO_SCRIPT_API uint64_t Server_Critter_GetMovingRevision(ptr<Critter> self)
{
    return self->GetMovingRevision();
}

// Return the movement revision the critter's most recently stopped plan had, or zero when no plan has stopped yet
///@ ExportMethod
FO_SCRIPT_API uint64_t Server_Critter_GetLastMovingRevision(ptr<Critter> self)
{
    return self->GetLastMovingRevision();
}

// Return the player controlling this critter when one is attached
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Player> Server_Critter_GetPlayer(ptr<Critter> self)
{
    auto player {self->GetPlayer()};
    return player;
}

// Releases only self's explicit request; normal return includes an already-released no-op
///@ ApiContract script.method.server.Critter.ReleaseExplicitPersistence experimental Since=2026.1.271-dev
// Releases this critter's explicit persistence request while preserving inherited persistence
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_ReleaseExplicitPersistence(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Map> map)
{
    ValidateEntityAccess(map);

    self->GetEngine()->EntityMngr.ReleaseCritterExplicitPersistence(self, map);
}

// Return the parent map of this critter
///@ ExportMethod PassOwnership
FO_SCRIPT_API FO_RETURNS_PARENT nptr<Map> Server_Critter_GetMap(ptr<Critter> self)
{
    auto map {self->GetParent<Map>()};

    return map ? map.take_not_null().release_ownership() : nullptr;
}

// Return ids of this critter's off-map group and write its membership revision
///@ ExportMethod
FO_SCRIPT_API vector<ident_t> Server_Critter_GetOffMapGroupIds(ptr<Critter> self, uint64_t& revision)
{
    return self->GetOffMapGroupIds(revision);
}

// Send the other members of this critter's off-map group to its player after validating every member
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_SendOffMapGroupInfo(ptr<Critter> self)
{
    if (self->GetMapId()) {
        throw ScriptException("Critter is on a map");
    }

    auto group {self->GetOffMapGroup()};

    // Validate the complete group before the first send so an uncovered member cannot leave the client with a
    // half-delivered group
    for (ptr<Critter> group_cr : group) {
        ValidateEntityAccess(group_cr);
    }

    for (ptr<Critter> group_cr : group) {
        if (group_cr != self) {
            self->Send_AddCritter(group_cr);
        }
    }

    // Every attachment master must exist on the client before a member restores its link
    for (ptr<Critter> group_cr : group) {
        self->Send_Attachments(group_cr);
    }
}

// Return whether transfers between maps are currently locked for this critter
///@ ExportMethod Getter
FO_SCRIPT_API bool Server_Critter_MapTransfersLocked(ptr<Critter> self)
{
    return self->IsMapTransfersLocked();
}

// Move this critter to a valid hex on its current map, keeping its current direction
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_TransferToHex(ptr<Critter> self, mpos hex)
{
    if (self->IsMapTransfersLocked()) {
        throw ScriptException("Transfers locked");
    }

    auto map {self->GetParent<Map>()};
    FO_VERIFY_AND_THROW(map, "Missing map instance");

    ValidateEntityAccess(map);

    if (!map->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hexes args");
    }

    if (hex != self->GetHex()) {
        self->GetEngine()->MapMngr.TransferToMap(self, map, hex, self->GetDir(), 2);
    }
}

// Move this critter to a valid hex on its current map, updating direction and broadcasting a direction-only change
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_TransferToHex(ptr<Critter> self, mpos hex, mdir dir)
{
    if (self->IsMapTransfersLocked()) {
        throw ScriptException("Transfers locked");
    }

    auto map {self->GetParent<Map>()};
    FO_VERIFY_AND_THROW(map, "Missing map instance");

    ValidateEntityAccess(map);

    if (!map->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid hexes args");
    }

    if (hex != self->GetHex()) {
        if (self->GetDir() != dir) {
            self->ChangeDir(dir);
        }

        self->GetEngine()->MapMngr.TransferToMap(self, map, hex, self->GetDir(), 2);
    }
    else if (self->GetDir() != dir) {
        self->ChangeDir(dir);
        self->Send_Dir(self);
        self->Broadcast_Dir();
    }
}

// Transfer this critter to a valid hex on another map, keeping its direction; the destination map's location must also be covered
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_TransferToMap(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Map> map, mpos hex)
{
    if (self->IsMapTransfersLocked()) {
        throw ScriptException("Transfers locked");
    }

    ValidateEntityAccess(map);
    ValidateEntityAccess(self->GetParentRaw());

    // The destination is refused here, before the transfer changes anything
    if (map != self->GetParentRaw()) {
        ValidateEntityAccess(map->GetLocation());
    }

    if (!map->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid target hex arg", hex, map->GetSize());
    }

    self->GetEngine()->MapMngr.TransferToMap(self, map, hex, self->GetDir(), 2);
}

// Transfer this critter with the given direction, using exact placement or a search within radius two; a different map needs its location covered
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_TransferToMap(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Map> map, mpos hex, mdir dir, bool preciseHex = false)
{
    if (self->IsMapTransfersLocked()) {
        throw ScriptException("Transfers locked");
    }

    ValidateEntityAccess(map);
    ValidateEntityAccess(self->GetParentRaw());

    // The destination is refused here, before the transfer changes anything
    if (map != self->GetParentRaw()) {
        ValidateEntityAccess(map->GetLocation());
    }

    if (!map->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid target hex arg", hex, map->GetSize());
    }

    if (preciseHex) {
        self->GetEngine()->MapMngr.TransferToMap(self, map, hex, dir, std::nullopt);
    }
    else {
        self->GetEngine()->MapMngr.TransferToMap(self, map, hex, dir, 2);
    }
}

// Move this critter from its current map into a new off-map group
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_TransferOffMap(ptr<Critter> self)
{
    if (self->IsMapTransfersLocked()) {
        throw ScriptException("Transfers locked");
    }

    if (!self->GetMapId()) {
        return;
    }

    ValidateEntityAccess(self->GetParentRaw());

    self->GetEngine()->MapMngr.TransferOffMap(self, {});
}

// Move this critter off the map into a new group, then move each live non-null group member into it
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_TransferOffMapWithGroup(ptr<Critter> self, FO_LTA_REQUIRES_COVER readonly_vector<nptr<Critter>> group)
{
    if (self->IsMapTransfersLocked()) {
        throw ScriptException("Transfers locked");
    }

    ValidateEntityAccess(self->GetParentRaw());

    self->GetEngine()->MapMngr.TransferOffMap(self, {});

    for (auto cr : group) {
        if (!cr) {
            continue;
        }

        if (!cr->IsDestroyed() && !self->IsDestroyed() && !self->GetMapId()) {
            ValidateEntityAccess(cr);
            ValidateEntityAccess(cr->GetParentRaw());
            self->GetEngine()->MapMngr.TransferOffMap(cr, self->GetId());
        }
    }
}

// Join this critter to an off-map critter's group, transferring it off the map when mapped
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_TransferToOffMapGroup(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> groupCr)
{
    if (self->IsMapTransfersLocked()) {
        throw ScriptException("Transfers locked");
    }

    ValidateEntityAccess(groupCr);

    if (groupCr->GetMapId()) {
        throw ScriptException("Group critter is on a map");
    }
    if (self == groupCr) {
        throw ScriptException("Cannot join own group");
    }

    MapManager& map_mngr {self->GetEngine()->MapMngr};

    if (self->GetMapId()) {
        ValidateEntityAccess(self->GetParentRaw());
        map_mngr.TransferOffMap(self, groupCr->GetId());
        return;
    }

    const auto& self_group {self->GetRawOffMapGroup()};
    const auto& target_group {groupCr->GetRawOffMapGroup()};

    if (self_group && target_group && self_group == target_group) {
        return;
    }

    map_mngr.RegroupOffMap(self, groupCr->GetId());
}

// Recompute this critter's visible critters and items
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_RefreshView(ptr<Critter> self)
{
    ValidateEntityAccess(self->GetParentRaw());

    self->GetEngine()->MapMngr.ProcessVisibleEntities(self);
}

// Change this critter's direction and broadcast it when the direction differs
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_SetDir(ptr<Critter> self, mdir dir)
{
    if (dir == self->GetDir()) {
        return;
    }

    self->ChangeDir(dir);
    self->Send_Dir(self);
    self->Broadcast_Dir();
}

// Return a critter visible to this critter by id and visibility type
///@ ExportMethod PassOwnership
FO_SCRIPT_API nptr<Critter> Server_Critter_GetCritter(ptr<Critter> self, ident_t id, CritterSeeType seeType)
{
    auto cr {self->GetCritter(id, seeType)};
    return cr ? cr.take_not_null().release_ownership() : nullptr;
}

// Return critters visible to this critter, sorted by distance when it is on a map
///@ ExportMethod
FO_SCRIPT_API vector<refcount_ptr<Critter>> Server_Critter_GetCritters(ptr<Critter> self, CritterSeeType seeType, CritterFindType findType)
{
    if (self->GetParent()) {
        auto map {self->GetParent<Map>()};
        FO_VERIFY_AND_THROW(map, "Missing map instance");
        ValidateEntityAccess(map);

        vector<ptr<Critter>> critters {self->GetCrittersOnMap(seeType, findType)};

        std::ranges::stable_sort(critters, [hex = self->GetHex()](ptr<const Critter> cr1, ptr<const Critter> cr2) {
            int32_t dist1 {GeometryHelper::GetDistance(hex, cr1->GetHex()) - cr1->GetMultihex()};
            int32_t dist2 {GeometryHelper::GetDistance(hex, cr2->GetHex()) - cr2->GetMultihex()};
            return dist1 < dist2;
        });

        return vec_transform(critters, [](ptr<Critter> cr) { return cr.hold_ref(); });
    }

    return self->GetCritters(seeType, findType);
}

// Return whether this critter sees the critter, true for itself
///@ ExportMethod
FO_SCRIPT_API bool Server_Critter_IsSee(ptr<Critter> self, ptr<Critter> cr)
{
    if (self == cr) {
        return true;
    }

    return self->IsSeeCritter(cr->GetId());
}

// Return whether the critter sees this critter, true for itself
///@ ExportMethod
FO_SCRIPT_API bool Server_Critter_IsSeenBy(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> cr)
{
    if (self == cr) {
        return true;
    }

    ValidateEntityAccess(cr);

    return cr->IsSeeCritter(self->GetId());
}

// Return this critter's visibility mode for the critter, full for itself
///@ ExportMethod
FO_SCRIPT_API CritterVisibilityMode Server_Critter_GetVisibilityMode(ptr<Critter> self, ptr<Critter> cr)
{
    if (self == cr) {
        return CritterVisibilityMode::Full;
    }

    return self->GetVisibleCritterMode(cr->GetId());
}

// Return whether this critter's visible-item cache contains the item
///@ ExportMethod
FO_SCRIPT_API bool Server_Critter_IsSee(ptr<Critter> self, ptr<Item> item)
{
    return self->CheckVisibleItem(item->GetId());
}

// Creation events may destroy the critter, and the new item would then stay without a holder
static auto AddCreatedItemToCritter(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr, ptr<Item> item) -> ptr<Item>
{
    if (cr->IsDestroying()) {
        cr->GetEngine()->ItemMngr.DestroyItem(item);
        throw ScriptException("Critter was destroyed while its item was being created", cr->GetId());
    }

    return cr->GetEngine()->CrMngr.AddItemToCritter(cr, item, true);
}

// Create an inventory item from a prototype id and attach it to a critter
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Server_Critter_AddItem(ptr<Critter> self, hstring pid)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot add an item to a critter that is being destroyed", self->GetId());
    }
    if (!pid) {
        throw ScriptException("Proto id arg is zero");
    }
    if (!self->GetEngine()->GetProtoItem(pid)) {
        throw ScriptException("Invalid proto", pid);
    }

    EnsureEntitySynced(self);

    return AddCreatedItemToCritter(self, self->GetEngine()->ItemMngr.CreateItem(pid, nullptr));
}

// Create an inventory item from a prototype descriptor and attach it to a critter
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Server_Critter_AddItem(ptr<Critter> self, ptr<ProtoItem> proto)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot add an item to a critter that is being destroyed", self->GetId());
    }

    EnsureEntitySynced(self);

    return AddCreatedItemToCritter(self, self->GetEngine()->ItemMngr.CreateItem(proto->GetProtoId(), nullptr));
}

// Return an inventory item by id, or null when it is absent or the id is zero
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Server_Critter_GetItem(ptr<Critter> self, ident_t itemId)
{
    if (!itemId) {
        return nullptr;
    }

    auto item {self->GetInvItem(itemId)};
    return item;
}

// Return the highest-priority inventory item with the given prototype id
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Server_Critter_GetItem(ptr<Critter> self, hstring protoId)
{
    return self->GetItemByPidInvPriority(protoId);
}

// Return the highest-priority inventory item with the given prototype descriptor
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Server_Critter_GetItem(ptr<Critter> self, ptr<ProtoItem> proto)
{
    return self->GetItemByPidInvPriority(proto->GetProtoId());
}

// Return the first inventory item whose integer property equals the value
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Server_Critter_GetItem(ptr<Critter> self, ItemProperty property, int32_t propertyValue)
{
    auto prop {ScriptHelpers::GetIntConvertibleEntityProperty<Item>(self->GetEngine(), property)};

    for (auto item : self->GetInvItems()) {
        if (item->GetValueAsInt(prop) == propertyValue) {
            return item;
        }
    }

    return nullptr;
}

// Return all inventory items of this critter
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Item>> Server_Critter_GetItems(ptr<Critter> self)
{
    vector<ptr<Item>> items {self->GetInvItems()};
    return items;
}

// Return inventory items whose integer property equals the value
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Item>> Server_Critter_GetItems(ptr<Critter> self, ItemProperty property, int32_t propertyValue)
{
    auto prop {ScriptHelpers::GetIntConvertibleEntityProperty<Item>(self->GetEngine(), property)};
    vector<ptr<Item>> items {self->GetInvItems()};

    vector<ptr<Item>> result {};
    result.reserve(items.size());

    for (auto item : items) {
        if (item->GetValueAsInt(prop) == propertyValue) {
            result.push_back(item);
        }
    }

    return result;
}

// Return inventory items with the given prototype id
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Item>> Server_Critter_GetItems(ptr<Critter> self, hstring protoId)
{
    vector<ptr<Item>> items {self->GetInvItems()};

    vector<ptr<Item>> result {};
    result.reserve(items.size());

    for (auto item : items) {
        if (item->GetProtoId() == protoId) {
            result.push_back(item);
        }
    }

    return result;
}

// Return inventory items with the given prototype descriptor
///@ ExportMethod
FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Item>> Server_Critter_GetItems(ptr<Critter> self, ptr<ProtoItem> proto)
{
    vector<ptr<Item>> items {self->GetInvItems()};

    vector<ptr<Item>> result {};
    result.reserve(items.size());

    for (auto item : items) {
        if (item->GetProtoId() == proto->GetProtoId()) {
            result.push_back(item);
        }
    }

    return result;
}

// Move an inventory item to an enabled critter slot, swapping the occupant and firing item-moved events
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_ChangeItemSlot(ptr<Critter> self, ident_t itemId, CritterItemSlot slot)
{
    if (!itemId) {
        throw ScriptException("Item id arg is zero");
    }

    auto self_holder {self.hold_ref()};
    ignore_unused(self_holder);

    auto item {self->GetInvItem(itemId)};

    if (!item) {
        throw ScriptException("Item not found");
    }

    refcount_ptr item_holder {item.hold_ref()};
    ignore_unused(item_holder);

    // To slot arg is equal of current item slot
    if (item->GetCritterSlot() == slot) {
        return;
    }

    if (static_cast<size_t>(slot) >= self->GetEngine()->Settings->Critter.CritterSlotEnabled.size() || !self->GetEngine()->Settings->Critter.CritterSlotEnabled[static_cast<size_t>(slot)]) {
        throw ScriptException("Slot is not allowed");
    }

    bool is_multi_item_allowed {static_cast<size_t>(slot) < self->GetEngine()->Settings->Critter.CritterSlotMultiItem.size() && self->GetEngine()->Settings->Critter.CritterSlotMultiItem[static_cast<size_t>(slot)]};

    if (is_multi_item_allowed) {
        auto from_slot {item->GetCritterSlot()};

        item->SetCritterSlot(slot);

        self->SendAndBroadcast_MoveItem(item, from_slot);
        self->GetEngine()->OnCritterItemMoved.Fire(self, item, from_slot);
    }
    else {
        auto item_swap {self->GetInvItemBySlot(slot)};
        auto from_slot {item->GetCritterSlot()};

        item->SetCritterSlot(slot);

        if (item_swap) {
            item_swap->SetCritterSlot(from_slot);
        }

        self->SendAndBroadcast_MoveItem(item, from_slot);

        if (item_swap) {
            refcount_ptr item_swap_holder {item_swap.hold_ref()};
            ignore_unused(item_swap_holder);

            self->GetEngine()->OnCritterItemMoved.Fire(self, item_swap, slot);
        }

        // Event dispatch tolerates destroyed arguments, so only the cover is asked for
        self->ValidateAccess();
        item->ValidateAccess();
        self->GetEngine()->OnCritterItemMoved.Fire(self, item, from_slot);
    }
}

// Send the listed live items to this critter's player with ownership and inner-entity flags
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_SendItems(ptr<Critter> self, FO_LTA_REQUIRES_COVER readonly_vector<nptr<Item>> items, bool owned = false, bool withInnerEntities = false, any_t contextParam = any_t {})
{
    vector<ptr<const Item>> send_items {};
    send_items.reserve(items.size());

    for (nptr<const Item> item : items) {
        if (item && !item->IsDestroyed()) {
            ValidateEntityAccess(item);
            send_items.emplace_back(item);
        }
    }

    self->Send_SomeItems(send_items, owned, withInnerEntities, contextParam);
}

// Request graceful disconnection of the player controlling this critter
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_Disconnect(ptr<Critter> self)
{
    if (!self->GetControlledByPlayer()) {
        throw ScriptException("Critter is not player");
    }

    if (auto player {self->GetPlayer()}) {
        player->GetConnection()->GracefulDisconnect();
    }
}

// Mark or unmark this critter as player-controllable, detaching its player when disabling
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_MakeControllable(ptr<Critter> self, bool controllable)
{
    if (controllable == self->GetControlledByPlayer()) {
        return;
    }

    // Refused before the player is taken away
    if (self->GetParent()) {
        auto map {self->GetParent<Map>()};
        FO_VERIFY_AND_THROW(map, "Missing map instance");
        ValidateEntityAccess(map);
    }

    if (controllable) {
        if (self->IsDestroying()) {
            throw ScriptException("Cannot prepare a critter that is being destroyed for a player", self->GetId());
        }

        self->MarkIsForPlayer();
    }
    else {
        if (self->GetPlayer()) {
            self->DetachPlayer();
        }

        self->UnmarkIsForPlayer();
    }
}

// Return whether this player-controlled critter has a live player
///@ ExportMethod
FO_SCRIPT_API bool Server_Critter_IsOnline(ptr<Critter> self)
{
    if (!self->GetControlledByPlayer()) {
        throw ScriptException("Critter is not player");
    }

    return !!self->GetPlayer();
}

static auto StartCritterMoveToHex(ptr<Critter> self, mpos hex, int32_t cut, ipos16 end_hex_offset, int32_t max_path_length, int32_t speed, ScriptFunc<bool, ptr<Critter>, ptr<Item>> gag_callback_func) -> refcount_ptr<MovingContext>
{
    auto engine {self->GetEngine()};
    auto map {self->GetParent<Map>()};
    ValidateEntityAccess(map);
    EnsureEntitySynced(self);

    if (!map) {
        throw ScriptException("Critter is not on map");
    }

    if (!map->GetSize().is_valid_pos(hex)) {
        throw ScriptException("Invalid target hex arg", hex, map->GetSize());
    }
    if (speed < 0 || speed > std::numeric_limits<uint16_t>::max()) {
        throw ScriptException("Speed arg out of range", speed);
    }
    if (max_path_length < 0) {
        throw ScriptException("Max path length arg out of range", max_path_length);
    }

    // A refused request still ends the route in progress, and through StopCritterMoving: a bare Critter::StopMoving
    // tells no observer, so every client keeps walking the critter to the end of the route the server abandoned
    if (speed == 0) {
        auto failed_moving {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), numeric_cast<uint16_t>(speed), vector<mdir> {}, vector<uint16_t> {}, nanotime {}, timespan::zero, self->GetHex(), self->GetHexOffset(), self->GetHexOffset())};
        failed_moving->Complete(MovingState::CantMove);
        engine->StopCritterMoving(self, MovingState::Stopped);
        return failed_moving;
    }

    function<bool(ptr<const Item>)> gag_callback {};

    if (gag_callback_func) {
        gag_callback = [gag_cb = safe_alloc::make_shared<ScriptFunc<bool, ptr<Critter>, ptr<Item>>>(std::move(gag_callback_func)), self](ptr<const Item> gag) mutable {
            WorldChangeBan change_ban {};
            return gag_cb->Call(self, make_ptr(const_cast<Item*>(std::addressof(*gag)))) && gag_cb->GetResult();
        };
    }

    int16_t clamped_ox {std::clamp(end_hex_offset.x, numeric_cast<int16_t>(-GameSettings::MAP_HEX_WIDTH / 2), numeric_cast<int16_t>(GameSettings::MAP_HEX_WIDTH / 2))};
    int16_t clamped_oy {std::clamp(end_hex_offset.y, numeric_cast<int16_t>(-GameSettings::MAP_HEX_HEIGHT / 2), numeric_cast<int16_t>(GameSettings::MAP_HEX_HEIGHT / 2))};
    ipos16 clamped_offset {clamped_ox, clamped_oy};
    auto find_path {engine->MapMngr.FindPath(map, self, self->GetHex(), hex, self->GetMultihex(), cut, clamped_offset, std::move(gag_callback), max_path_length)};

    if (find_path.Result != FindPathOutput::ResultType::Ok) {
        auto state {MovingState::GenericError};

        switch (find_path.Result) {
        case FindPathOutput::ResultType::AlreadyHere:
            state = MovingState::Success;
            break;
        case FindPathOutput::ResultType::TooFar:
            state = MovingState::HexTooFar;
            break;
        case FindPathOutput::ResultType::HexBusy:
            state = MovingState::HexBusy;
            break;
        case FindPathOutput::ResultType::NoWay:
            state = MovingState::Deadlock;
            break;
        case FindPathOutput::ResultType::TraceFailed:
            state = MovingState::TraceFailed;
            break;
        default:
            break;
        }

        auto failed_moving {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), numeric_cast<uint16_t>(speed), vector<mdir> {}, vector<uint16_t> {}, nanotime {}, timespan::zero, self->GetHex(), self->GetHexOffset(), self->GetHexOffset())};

        if (state == MovingState::HexBusy) {
            failed_moving->SetBlockHexes(self->GetHex(), hex);
        }

        failed_moving->Complete(state);
        engine->StopCritterMoving(self, MovingState::Stopped);
        return failed_moving;
    }

    if (self->IsDestroying()) {
        throw ScriptException("Cannot move a critter that is being destroyed", self->GetId());
    }

    // A route in progress is replaced by StartCritterMoving itself, so its observers get one CritterMove and no stop
    auto moving {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), numeric_cast<uint16_t>(speed), find_path.Steps, find_path.ControlSteps, engine->GameTime.GetFrameTime(), timespan::zero, self->GetHex(), self->GetHexOffset(), find_path.EndHexOffset)};

    // This is the answer when a reaction to the start has destroyed the critter or has started others after it
    auto stopped_moving {moving->MakeSnapshot()};
    stopped_moving->Complete(MovingState::Stopped);

    engine->StartCritterMoving(self, moving, nullptr);

    if (!self->IsDestroyed()) {
        auto last_moving {self->GetMovingContext()};

        if (last_moving == moving.get()) {
            return last_moving->MakeSnapshot();
        }
    }

    return stopped_moving;
}

// Start path movement to a hex and return a snapshot of the new movement context
///@ ExportMethod PassOwnership
FO_SCRIPT_API ptr<MovingContext> Server_Critter_MoveToHex(ptr<Critter> self, mpos hex, int32_t cut, int32_t speed, ScriptFunc<bool, ptr<Critter>, ptr<Item>> gagCallabck)
{
    auto moving {StartCritterMoveToHex(self, hex, cut, ipos16 {}, 0, speed, std::move(gagCallabck))};

    return moving.release_ownership();
}

// Start path movement with an end hex offset and return a snapshot of the new movement context
///@ ExportMethod PassOwnership
FO_SCRIPT_API ptr<MovingContext> Server_Critter_MoveToHex(ptr<Critter> self, mpos hex, int32_t cut, ipos16 endHexOffset, int32_t speed, ScriptFunc<bool, ptr<Critter>, ptr<Item>> gagCallabck)
{
    auto moving {StartCritterMoveToHex(self, hex, cut, endHexOffset, 0, speed, std::move(gagCallabck))};

    return moving.release_ownership();
}

// A request whose route would be longer than maxPathLength steps is refused as HexTooFar, and the refusal costs
// no more than a search of that depth; 0 keeps Geometry.MaxPathFindLength
///@ ExportMethod PassOwnership
FO_SCRIPT_API ptr<MovingContext> Server_Critter_MoveToHex(ptr<Critter> self, mpos hex, int32_t cut, ipos16 endHexOffset, int32_t maxPathLength, int32_t speed, ScriptFunc<bool, ptr<Critter>, ptr<Item>> gagCallabck)
{
    auto moving {StartCritterMoveToHex(self, hex, cut, endHexOffset, maxPathLength, speed, std::move(gagCallabck))};

    return moving.release_ownership();
}

// Return the current movement state of this critter
///@ ExportMethod
FO_SCRIPT_API MovingState Server_Critter_GetMovingState(ptr<Critter> self)
{
    return self->GetMovingState();
}

// Stop this critter's current movement
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_StopMoving(ptr<Critter> self)
{
    self->GetEngine()->StopCritterMoving(self, MovingState::Stopped);
}

///@ ApiContract script.method.server.Critter.ReserveMoveDestination experimental Since=2026.1.215-dev
// Reserve a hex as this critter's move destination until cleared; Map.IsMoveDestination reports it on whichever map the critter is on
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_ReserveMoveDestination(ptr<Critter> self, mpos hex)
{
    self->SetReservedMoveDestination(hex);
}

///@ ApiContract script.method.server.Critter.ClearMoveDestinationReservation experimental Since=2026.1.215-dev
// Clear this critter's move destination reservation
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_ClearMoveDestinationReservation(ptr<Critter> self)
{
    self->SetReservedMoveDestination(std::nullopt);
}

// Change this critter's movement speed within the uint16_t range
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_ChangeMovingSpeed(ptr<Critter> self, int32_t speed)
{
    if (speed < 0 || speed > std::numeric_limits<uint16_t>::max()) {
        throw ScriptException("Speed arg out of range", speed);
    }

    self->GetEngine()->ChangeCritterMovingSpeed(self, numeric_cast<uint16_t>(speed));
}

// Attach this critter to a critter on the same map, detaching it from a previous master first
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_AttachToCritter(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> cr)
{
    if (self->IsDestroying()) {
        throw ScriptException("Cannot attach a critter that is being destroyed", self->GetId());
    }
    if (cr->IsDestroying()) {
        throw ScriptException("Cannot attach to a critter that is being destroyed", cr->GetId());
    }

    ValidateEntityAccess(cr);

    if (cr == self) {
        throw ScriptException("Critter can't attach to itself");
    }
    if (cr->GetMapId() != self->GetMapId()) {
        throw ScriptException("Different maps with attached critter");
    }
    if (cr->GetIsAttached()) {
        throw ScriptException("Can't attach to attached critter");
    }
    if (self->HasAttachedCritters()) {
        throw ScriptException("Can't attach with attachments");
    }

    auto map {self->GetParent<Map>()};
    ValidateEntityAccess(map);

    if (self->GetIsAttached()) {
        if (self->GetAttachMaster() == cr->GetId()) {
            return;
        }

        // Auto detach from previous critter
        self->DetachFromCritter();
    }

    self->AttachToCritter(cr);
    self->GetEngine()->MapMngr.ProcessVisibleCritters(self);

    // Off a map there is no hex to bring the riders to
    if (map && !map->IsDestroyed() && map->GetCritter(cr->GetId()) == cr) {
        cr->MoveAttachedCritters();
    }
}

// Detach this critter from its master and refresh visibility
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_DetachFromCritter(ptr<Critter> self)
{
    if (!self->GetIsAttached()) {
        return;
    }

    ValidateEntityAccess(self->GetParentRaw());

    self->DetachFromCritter();
    self->GetEngine()->MapMngr.ProcessVisibleCritters(self);
}

// Detach all critters attached to this critter and refresh visibility
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_DetachAllCritters(ptr<Critter> self)
{
    ValidateEntityAccess(self->GetParentRaw());

    for (auto cr : copy_hold_ref(self->GetAttachedCritters())) {
        ValidateEntityAccess(cr);
        cr->DetachFromCritter();
    }

    self->GetEngine()->MapMngr.ProcessVisibleCritters(self);
}

// Return critters attached to this critter
///@ ExportMethod
FO_SCRIPT_API vector<refcount_ptr<Critter>> Server_Critter_GetAttachedCritters(ptr<Critter> self)
{
    auto attached_critters {self->GetAttachedCritters()};
    return vector<refcount_ptr<Critter>>(attached_critters.begin(), attached_critters.end());
}

// Return the offline duration of this critter's player link
///@ ExportMethod
FO_SCRIPT_API timespan Server_Critter_GetPlayerOfflineTime(ptr<Critter> self)
{
    return self->GetOfflineTime();
}

// Recompute this critter's visible critters and items
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_RefreshVisibility(ptr<Critter> self)
{
    ValidateEntityAccess(self->GetParentRaw());

    self->GetEngine()->MapMngr.ProcessVisibleEntities(self);
}

// Move this off-map critter into a new group of its own unless it is already alone
///@ ExportMethod
FO_SCRIPT_API void Server_Critter_LeaveOffMapGroup(ptr<Critter> self)
{
    if (self->GetMapId()) {
        throw ScriptException("Critter is on a map");
    }

    if (self->IsMapTransfersLocked()) {
        throw ScriptException("Transfers locked");
    }

    auto members {self->GetOffMapGroup()};

    if (members.size() == 1) {
        return;
    }

    for (ptr<Critter> member : members) {
        ValidateEntityAccess(member);
    }

    self->GetEngine()->MapMngr.RegroupOffMap(self, {});
}

FO_END_NAMESPACE
