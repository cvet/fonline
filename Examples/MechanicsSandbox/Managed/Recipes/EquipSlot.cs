// Recipe: equip an item into a slot under one shared rule, Managed C# shape of Scripts/Recipes/EquipSlot.fos
// Parsed by Engine tests for declaration parity; not compiled by Engine CI
namespace MechanicsSandbox;

using System.Collections.Generic;
using FOnline;

///@ Enum EquipmentSlot Inventory = 0
///@ Enum EquipmentSlot Main = 1
///@ Enum EquipmentSlot Armor = 2

///@ Property Item Common EquipmentSlot EquipSlot
///@ Property Item Common EquipmentSlot EquippedAt Mutable NoSync Persistent InventoryData

///@ Event Server Game OnEquipmentChanged(Critter cr, Item item, EquipmentSlot previous)

///@ RemoteCall Server EquipItem(ident itemId, EquipmentSlot slot)
///@ RemoteCall Client EquipResult(ident itemId, bool accepted)

public static class EquipSlot
{
    // The one rule, compiled for both sides: the UI predicts exactly what the server will decide
    public static bool CanEquip([RequiresCover] Critter cr, [RequiresCover] Item item, EquipmentSlot slot)
    {
        if (item.CritterId != cr.Id) {
            return false;
        }

        // Putting an item back in the plain inventory is always allowed
        if (slot == EquipmentSlot.Inventory) {
            return true;
        }

        return item.EquipSlot == slot;
    }

#if SERVER
    [ModuleInit]
    internal static void InitEquipSlot()
    {
        Game.OnItemInvOut.Subscribe(OnItemInvOut);
    }

    // The only request path: the engine supplies the player, the critter and its inventory are derived from it
    [ServerRemoteCall]
    internal static void EquipItem([RequiresCover] Player player, ident itemId, EquipmentSlot slot)
    {
        Critter? cr = player.GetControlledCritter();
        if (cr == null) {
            Refuse(player, itemId, "no_actor");
            return;
        }

        // Only the actor's own inventory resolves; any other id is not an item the actor may move
        Item? item = cr.GetItem(itemId);
        if (item == null) {
            Refuse(player, itemId, "not_owned");
            return;
        }

        if (!TryEquip(cr, item, slot)) {
            Refuse(player, itemId, "slot_rule");
            return;
        }

        Game.Log("equip_slot_accepted item=" + itemId + " slot=" + (int)slot);
        player.ClientCall.EquipResult(itemId, true);
    }

    private static void Refuse([RequiresCover] Player player, ident itemId, string reason)
    {
        Game.Log("equip_slot_refused reason=" + reason + " player=" + player.Id + " item=" + itemId);
        player.ClientCall.EquipResult(itemId, false);
    }

    public static bool TryEquip([RequiresCover] Critter cr, [RequiresCover] Item item, EquipmentSlot slot)
    {
        if (!CanEquip(cr, item, slot)) {
            return false;
        }

        EquipmentSlot previous = item.EquippedAt;
        if (previous == slot) {
            return true;
        }

        List<Item> changed = new() { item };

        // Each prototype fits only one equipment slot, so an occupant always goes back to the inventory
        if (slot != EquipmentSlot.Inventory) {
            Item? occupant = cr.GetItem(ItemProperty.EquippedAt, (int)slot);
            if (occupant != null) {
                changed.Add(occupant);
                occupant.EquippedAt = EquipmentSlot.Inventory;
            }
        }

        item.EquippedAt = slot;
        cr.RefreshInventory(changed);

        Game.OnEquipmentChanged.Fire(cr, item, previous);
        return true;
    }

    [Event]
    internal static void OnItemInvOut([RequiresCover] Critter cr, [RequiresCover] Item item)
    {
        item.EquippedAt = EquipmentSlot.Inventory;
    }
#endif

#if CLIENT
    // The client asks only for what the shared rule allows; the server repeats the check
    public static void RequestEquip(Item item, EquipmentSlot slot)
    {
        if (!CanEquip(Game.Chosen, item, slot)) {
            Game.Log("equip_slot_client_refused item=" + item.Id);
            return;
        }

        Game.CurPlayer.ServerCall.EquipItem(item.Id, slot);
    }

    [ClientRemoteCall]
    internal static void EquipResult(ident itemId, bool accepted)
    {
        Game.Log("equip_slot_result item=" + itemId + " accepted=" + (accepted ? "true" : "false"));
    }
#endif
}
