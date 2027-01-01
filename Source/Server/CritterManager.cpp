// FOnline Engine
// SPDX-License-Identifier: MIT

#include "CritterManager.h"

#include "EntityManager.h"
#include "ItemManager.h"
#include "MapManager.h"
#include "ProtoManager.h"
#include "Server.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

CritterManager::CritterManager(ptr<ServerEngine> engine) :
    _engine {engine}
{
}

auto CritterManager::AddItemToCritter(ptr<Critter> cr, ptr<Item> item, bool send) -> ptr<Item>
{
    FO_TRACE_ZONE(Entity);

    FO_VERIFY_AND_THROW(!cr->IsDestroyed(), "Cannot add an item to an already destroyed critter", cr->GetId());
    FO_VERIFY_AND_THROW(!cr->IsDestroying(), "Cannot add an item to a critter that is being destroyed", cr->GetId());
    auto cr_holder {cr.hold_ref()};
    auto item_holder {item.hold_ref()};
    ignore_unused(cr_holder);
    ignore_unused(item_holder);
    EnsureEntitySynced(cr);
    EnsureEntitySynced(item);

    // The new holder refuses such an item too, but only after the placement is written
    FO_VERIFY_AND_THROW(!item->GetParent(), "Item has not left its holder yet", cr->GetId(), item->GetId());

    if (item->GetOwnership() != ItemOwnership::CritterInventory) {
        item->SetCritterSlot(CritterItemSlot::Inventory);
    }

    item->SetOwnership(ItemOwnership::CritterInventory);
    item->SetCritterId(cr->GetId());

    cr->SetItem(item);

    // The restore index lists items that have their own records; promotion lists a temporary one
    if (item->IsPersistent()) {
        auto item_ids {cr->GetItemIds()};
        vec_add_unique_value(item_ids, item->GetId());
        cr->SetItemIds(item_ids);
    }

    if (cr->IsPersistent()) {
        _engine->EntityMngr.MakePersistent(item, true);
    }

    if (send && !item->GetHidden()) {
        cr->Send_ChosenAddItem(item);

        if (item->GetCritterSlot() != CritterItemSlot::Inventory) {
            cr->SendAndBroadcast_MoveItem(item, item->GetCritterSlot());
        }
    }

    _engine->OnCritterItemMoved.Fire(cr, item, CritterItemSlot::Outside);

    if (cr->IsDestroyed() || item->IsDestroyed()) {
        throw CritterManagerException("Critter item add event destroyed the committed entity", cr->GetId(), item->GetId());
    }
    if (item->GetOwnership() != ItemOwnership::CritterInventory || item->GetCritterId() != cr->GetId() || cr->GetInvItem(item->GetId()) != item) {
        throw CritterManagerException("Critter item add event moved the committed item", cr->GetId(), item->GetId());
    }

    return item;
}

void CritterManager::RemoveItemFromCritter(ptr<Critter> cr, ptr<Item> item, bool send)
{
    FO_TRACE_ZONE(Entity);

    cr->RemoveItem(item);

    if (item->IsPersistent()) {
        auto item_ids {cr->GetItemIds()};
        vec_remove_unique_value(item_ids, item->GetId());
        cr->SetItemIds(item_ids);
    }

    item->SetOwnership(ItemOwnership::Nowhere);

    if (send) {
        cr->Send_ChosenRemoveItem(item);
    }
    if (item->GetCritterSlot() != CritterItemSlot::Inventory) {
        cr->SendAndBroadcast_MoveItem(item, item->GetCritterSlot());
    }

    auto prev_slot {item->GetCritterSlot()};

    item->SetCritterId(ident_t {});
    item->SetCritterSlot(CritterItemSlot::Inventory);

    if (item->IsPersistent() && !item->IsExplicitlyPersistent()) {
        _engine->EntityMngr.MakePersistent(item, false);
    }

    if (!cr->IsDestroying()) {
        _engine->OnCritterItemMoved.Fire(cr, item, prev_slot);
    }
}

auto CritterManager::CreateCritterOnMap(hstring proto_id, nptr<const Properties> props, ptr<Map> map, mpos hex, mdir dir) -> ptr<Critter>
{
    FO_TRACE_ZONE(Entity);

    auto map_holder {map.hold_ref()};
    ignore_unused(map_holder);
    FO_VERIFY_AND_THROW(map->GetSize().is_valid_pos(hex), "Critter creation hex is outside target map bounds", proto_id, map->GetId(), hex, map->GetSize());

    auto proto {_engine->GetProtoCritter(proto_id)};

    if (!proto) {
        throw CritterManagerException("Critter proto not found", proto_id);
    }

    WorldChangeBan::VerifyInactive();

    int32_t multihex {};

    if (props) {
        auto props_copy {props->Copy()};
        auto cr_props {CritterProperties(props_copy)};
        multihex = cr_props.GetMultihex();
    }
    else {
        multihex = proto->GetMultihex();
    }

    // Find better place if target hex busy
    mpos final_hex {hex};

    if (!map->IsHexesMovable(hex, multihex)) {
        int32_t hexes_around {GeometryHelper::HexesInRadius(2)};
        auto map_size {map->GetSize()};

        for (int32_t i {1}; i <= hexes_around; i++) {
            mpos check_hex {hex};

            if (!GeometryHelper::MoveHexAroundAway(check_hex, i, map_size)) {
                continue;
            }
            if (!map->IsHexesMovable(check_hex, multihex)) {
                continue;
            }

            final_hex = check_hex;
            break;
        }
    }

    // Create critter
    auto cr {safe_alloc::make_refcounted<Critter>(_engine, ident_t {}, proto, props)};

    _engine->EntityMngr.RegisterCritter(cr);

    auto loc {map->GetLocation()};
    FO_VERIFY_AND_THROW(loc, "Missing location instance");

    ident_t target_map_id {map->GetId()};

    _engine->MapMngr.AddCritterToMap(cr, map, final_hex, dir, ident_t {});

    if (!cr->IsDestroyed()) {
        _engine->OnMapCritterIn.Fire(map, cr);

        if (!cr->IsDestroyed()) {
            _engine->EntityMngr.CallInit(cr, true);
        }
        if (!map->IsDestroyed() && map->GetCritter(cr->GetId()) == cr) {
            _engine->MapMngr.ProcessVisibleEntities(cr);
        }
    }

    if (cr->IsDestroyed()) {
        throw CritterManagerException("Critter destroyed during init");
    }
    if (map->IsDestroyed()) {
        throw CritterManagerException("Critter map add event destroyed the target map", proto_id);
    }

    auto map_cr {map->GetCritter(cr->GetId())};

    if (cr->GetMapId() != target_map_id || cr->GetHex() != final_hex || !(map_cr == cr)) {
        throw CritterManagerException("Critter map add event moved the committed critter", proto_id);
    }

    return cr;
}

void CritterManager::DestroyCritter(ptr<Critter> cr)
{
    FO_TRACE_ZONE(Entity);

    auto cr_holder {cr.hold_ref()};
    ignore_unused(cr_holder);

    EnsureEntitySynced(cr);

    // Skip redundant calls
    if (cr->IsDestroying() || cr->IsDestroyed()) {
        return;
    }

    FO_VERIFY_AND_THROW(!cr->GetControlledByPlayer(), "Critter is controlled by a player in an NPC-only operation");
    WorldChangeBan::VerifyInactive();
    SyncContext::VerifyWaitAllowed(cr);
    cr->EnsureAttachmentSynced();
    cr->MarkAsDestroying();

    // Finish event
    _engine->OnCritterFinish.Fire(cr);
    FO_VERIFY_AND_THROW(!cr->IsDestroyed(), "Critter is already destroyed");

    // Tear off from environment
    {
        cr->LockMapTransfers();
        auto restore_transfers {scope_exit([cr]() mutable noexcept { cr->UnlockMapTransfers(); })};

        // The handlers may have left the critter on a map that the caller does not cover. What it leaves behind there stays covered
        ScopedSyncContext map_context {};
        map_context.SyncHolder(cr);

        for (size_t prev_deps {std::numeric_limits<size_t>::max()}; cr->GetMapId() || cr->GetRawOffMapGroup() || cr->HasItems() || cr->HasInnerEntities() || cr->GetIsAttached() || cr->HasAttachedCritters();) {
            try {
                // A pass that fails in a wait gives its own locks up, so every pass takes them anew
                ScopedSyncContext pass_context {};
                pass_context.SyncHolder(cr);

                DestroyInventory(cr);

                if (cr->HasInnerEntities()) {
                    _engine->EntityMngr.DestroyInnerEntities(cr);
                }

                if (cr->GetIsAttached()) {
                    cr->DetachFromCritter();
                }

                if (cr->HasAttachedCritters()) {
                    for (ptr<Critter> attached_cr : copy_hold_ref(cr->GetAttachedCritters())) {
                        ValidateEntityAccess(attached_cr);
                        attached_cr->DetachFromCritter();
                    }
                }

                if (cr->GetMapId()) {
                    auto map {require_refcount_ptr(cr->GetParent<Map>())};
                    ValidateEntityAccess(map);
                    _engine->MapMngr.RemoveCritterFromMap(cr, map);
                }
                else if (cr->GetRawOffMapGroup()) {
                    _engine->MapMngr.RemoveCritterFromMap(cr, nullptr);
                }
            }
            catch (const std::exception& ex) {
                exceptions::report_and_continue(ex);
            }

            // A pass that does not strictly reduce the remaining dependencies can never converge, so this exits
            // deterministically rather than leaving an undead critter in the registry
            size_t remaining_deps {(cr->GetMapId() ? 1 : 0) + (cr->GetRawOffMapGroup() ? 1 : 0) + cr->GetInvItems().size() + cr->GetInnerEntitiesCount() + (cr->GetIsAttached() ? 1 : 0) + cr->GetAttachedCritters().size()};
            FO_STRONG_ASSERT(remaining_deps < prev_deps, "Critter destruction made no progress", cr->GetId(), remaining_deps, prev_deps);
            prev_deps = remaining_deps;
        }
    }

    FO_STRONG_ASSERT(!cr->GetParentRaw(), "Destroyed critter still has a holder", cr->GetId());
    cr->MarkAsDestroyed();
    _engine->EntityMngr.UnregisterCritter(cr, true);
}

void CritterManager::DestroyInventory(ptr<Critter> cr)
{
    FO_TRACE_ZONE(Entity);

    for (size_t prev_deps {std::numeric_limits<size_t>::max()}; cr->HasItems();) {
        ptr<Item> item {cr->GetInvItems().front()};
        _engine->ItemMngr.DestroyHeldItem(item);

        size_t remaining_deps {cr->GetInvItems().size()};
        FO_STRONG_ASSERT(remaining_deps < prev_deps, "Critter inventory destruction made no progress", cr->GetId(), remaining_deps, prev_deps);
        prev_deps = remaining_deps;
    }
}

auto CritterManager::GetNonPlayerCritters() -> vector<refcount_ptr<Critter>>
{
    vector<refcount_ptr<Critter>> all_critters {_engine->EntityMngr.GetCritters()};
    vector<refcount_ptr<Critter>> result {};
    result.reserve(all_critters.size());

    for (auto& cr : all_critters) {
        ValidateEntityAccess(cr);

        if (!cr->GetControlledByPlayer()) {
            result.emplace_back(cr);
        }
    }

    return result;
}

auto CritterManager::GetPlayerCritters() -> vector<refcount_ptr<Critter>>
{
    vector<refcount_ptr<Critter>> all_critters {_engine->EntityMngr.GetCritters()};

    vector<refcount_ptr<Critter>> result {};
    result.reserve(all_critters.size());

    for (auto& cr : all_critters) {
        ValidateEntityAccess(cr);

        if (cr->GetControlledByPlayer()) {
            result.emplace_back(cr);
        }
    }

    return result;
}

FO_END_NAMESPACE
