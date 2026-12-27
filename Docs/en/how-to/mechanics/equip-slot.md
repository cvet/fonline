---
layout: default
title: Equip into a slot with one shared rule
locale: en
document_id: recipe-equip-slot
permalink: /Docs/en/how-to/mechanics/equip-slot.html
recipe_kind: pattern
---

# Equip into a slot with one shared rule

A player drags a second suit of armor onto an occupied slot. The project validates the request, puts the first suit back in the inventory and sends both changed items together. The same rule lets the client decline a bad drop immediately.

| Backend | Status |
| --- | --- |
| AngelScript | `runtime-verified` |
| Managed C# | `shape` |

`equip-slot` exercises the server rules. In `equip-slot-client` a headless client requests changes and reports the resulting inventory back to the server. These scenarios run on Windows. Local prediction that writes state and restoring equipment across a restart are outside their scope.

## Source paths inspected

- `Examples/MechanicsSandbox/Scripts/Recipes/EquipSlot.fos`
- `Examples/MechanicsSandbox/Scripts/Sandbox.fos`
- `Examples/MechanicsSandbox/Scripts/Tests/Test_EquipSlot.fos`
- `Examples/MechanicsSandbox/Managed/Recipes/EquipSlot.cs`
- `Examples/MechanicsSandbox/Content/EquipSlot.fopro`
- `Examples/MechanicsSandbox/FOnlineMechanicsSandbox.fomain`
- `Examples/MechanicsSandbox/mechanics-smoke.json`
- `Source/Scripting/ServerCritterScriptMethods.cpp`
- `Source/Server/CritterManager.cpp`
- `Source/Server/Item.cpp`
- `Source/Common/Properties.cpp`
- `Source/Server/ServerHooks.h`
- `Docs/generated/api.json`

## Problem

The armor fits `Armor` and the sword fits `Main`. A rock fits neither. Every item can go back into the inventory. Only the owner may equip it. For this recipe each item fits at most one equipment slot, so an exchange always sends the previous occupant back to the inventory.

## Engine primitives used

| Symbol | Side | Role in the recipe |
| --- | --- | --- |
| `script.property.Item.CritterId` | common | The owning critter; the rule refuses an item that is not the actor's |
| `script.method.server.Player.GetControlledCritter` | server | The actor comes from the calling player |
| `script.method.server.Critter.GetItem#3e4a8f273e418d3b` | server | Resolves the claimed id only inside the actor's inventory |
| `script.method.client.Game.Chosen` | client | The client's own critter for the shared rule |
| `script.method.server.Critter.GetItem#20907df3571a66a9` | server | Looks up the current occupant by an integer property |
| `script.method.server.Critter.RefreshInventory` | server | Sends the final inventory data for all changed items |
| `script.event.server.Game.OnItemInvOut` | server | Reports equipment that leaves the inventory together with its item |

The script declares `Game.OnEquipmentChanged`. Both backends provide the event and remote-call attributes, `Player.ServerCall` and `Player.ClientCall`. See [Remote Calls](../../reference/scripting/remote-calls.md#declaration-grammar).

## Minimal example

Under `Examples/MechanicsSandbox`, read `Scripts/Recipes/EquipSlot.fos` with `Content/EquipSlot.fopro`. `Scripts/Tests/Test_EquipSlot.fos` exercises the rule and `Managed/Recipes/EquipSlot.cs` shows its C# counterpart.

## Step by step

### 1. Declare the slot, the item data and the calls

`EquipSlot` comes from the prototype. `EquippedAt` holds the current position. Its zero value means plain inventory. `InventoryData` delivers the value with the item and on explicit refresh. `Persistent` saves it with a persistent item.

```angelscript
///@ Enum EquipmentSlot Inventory = 0
///@ Enum EquipmentSlot Main = 1
///@ Enum EquipmentSlot Armor = 2

///@ Property Item Common EquipmentSlot EquipSlot
///@ Property Item Common EquipmentSlot EquippedAt Mutable Persistent InventoryData

///@ Event Server Game OnEquipmentChanged(Critter cr, EquipmentSlot slot, Item? removed, Item? equipped)

///@ RemoteCall Server EquipItem(ident itemId, EquipmentSlot slot)
///@ RemoteCall Client EquipResult(ident itemId, bool accepted)
```

### 2. Author which slot an item fits

```ini
# Armor goes to the Armor slot, a sword to Main, a rock to no equipment slot at all
[ProtoItem]
$Name = EquipSlot_Armor
$Text engl = "Leather armor"
$Text russ = "Кожаная броня"
EquipSlot = Armor
```

The sword prototype sets `EquipSlot = Main`; the rock sets nothing, and its value is the default `0`, the plain inventory.

### 3. Write the rule once

Both sides can read `Item.CritterId` and `EquipSlot`. The client can therefore check the same condition before sending a request.

```angelscript
// The one rule, compiled for both sides: the UI predicts exactly what the server will decide
bool CanEquip(Critter cr, Item item, EquipmentSlot slot)
{
    if (item.CritterId != cr.Id) {
        return false;
    }

    // Putting an item back in the plain inventory is always allowed
    if (slot == EquipmentSlot::Inventory) {
        return true;
    }

    return item.EquipSlot == slot;
}
```

### 4. Enforce it in the request handler

Resolve the item through the controlled critter. Even a direct server caller of `TryEquip` goes through the same check. `Refuse` logs the reason and replies with `EquipResult(itemId, false)`.

```angelscript
// The only request path: the engine supplies the player, the critter and its inventory are derived from it
[[ServerRemoteCall]]
void EquipItem(Player player, ident itemId, EquipmentSlot slot)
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

    Game.Log("equip_slot_accepted item=" + itemId.value + " slot=" + int(slot));
    player.ClientCall.EquipResult(itemId, true);
}
```

### 5. Publish the entire exchange

The operation refuses invalid moves before writing anything. A repeated request for the current position succeeds without another update. The client applies the listed items in order, so the occupant comes first. After both values are final the project fires one event with the item that left the slot and the item that took it.

```angelscript
bool TryEquip(Critter cr, Item item, EquipmentSlot slot)
{
    if (!CanEquip(cr, item, slot)) {
        return false;
    }

    EquipmentSlot previous = item.EquippedAt;
    if (previous == slot) {
        return true;
    }

    if (slot == EquipmentSlot::Inventory) {
        item.EquippedAt = slot;
        cr.RefreshInventory({item});
        Game.OnEquipmentChanged.Fire(cr, previous, item, null);
        return true;
    }

    // Each prototype fits only one equipment slot, so an occupant always goes back to the inventory
    Item? occupant = cr.GetItem(ItemProperty::EquippedAt, int(slot));
    Item[] changed = {};
    if (occupant != null) {
        occupant.EquippedAt = EquipmentSlot::Inventory;
        changed.insertLast(occupant);
    }

    // The client applies the list in order, so the slot is empty before the new item takes it
    item.EquippedAt = slot;
    changed.insertLast(item);
    cr.RefreshInventory(changed);

    Game.OnEquipmentChanged.Fire(cr, slot, occupant, item);
    return true;
}
```

Worn equipment also leaves the slot when its item leaves the inventory. `OnItemInvOut` still reads the last position there and fires the same event.

```angelscript
[[ModuleInit]]
void InitEquipSlot()
{
    Game.OnItemInvOut.Subscribe(OnItemInvOut);
}

// Worn equipment can also leave with its item, for example in a transfer
[[Event]]
void OnItemInvOut(Critter cr, Item item)
{
    EquipmentSlot previous = item.EquippedAt;
    if (previous != EquipmentSlot::Inventory) {
        item.EquippedAt = EquipmentSlot::Inventory;
        Game.OnEquipmentChanged.Fire(cr, previous, item, null);
    }
}
```

The Engine resets `EquippedAt` to zero (`Inventory`) after this handler and before any other critter receives the item. While the previous owner is being destroyed it skips `OnItemInvOut`, so the project event does not fire.

### 6. Predict on the client

The client runs the same rule against its chosen critter before it sends anything, then sends the request and waits for the reply; it does not move the item itself:

```angelscript
// The client asks only for what the shared rule allows; the server repeats the check
void RequestEquip(Item item, EquipmentSlot slot)
{
    if (!CanEquip(Chosen, item, slot)) {
        Game.Log("equip_slot_client_refused item=" + item.Id.value);
        return;
    }

    CurPlayer.ServerCall.EquipItem(item.Id, slot);
}

[[ClientRemoteCall]]
void EquipResult(ident itemId, bool accepted)
{
    Game.Log("equip_slot_result item=" + itemId.value + " accepted=" + (accepted ? "true" : "false"));
}
```

## Authority and sync

The server derives the actor with `Player.GetControlledCritter()` and resolves the id with `Critter.GetItem(itemId)`. The player, controlled critter and inventory are covered at handler entry. A rule that reads another entity may need [additional cover](cover-transactions.md).

`RefreshInventory` sends the owner the final data for each changed id. This sandbox leaves the [inventory visibility rule](../../explanation/runtime/server.md#bounded-map-views) without an owner, so observers receive an empty inventory snapshot. `OnEquipmentChanged` is a local server event. A client sees authoritative values through inventory delivery.

## Persistence and migration

Keep `EquipmentSlot` names and values stable. Use an `Enum` migration rule when renaming a saved value. When retiring a position, migrate every stored item that uses it before removing its declaration. See [saved data and content](../project/data-migrations.md).

## Pitfalls and anti-patterns

- Keep every equip path in `TryEquip`. Direct assignment skips the rule, the inventory refresh and `OnEquipmentChanged`.
- Repeat the rule on the server. The server refuses the rock and the misplaced armor with `slot_rule` and another actor’s item with `not_owned`.
- Put the displaced item in `changed` before the new one. Sending the new armor alone leaves the old one equipped on the client.
- Use the project event for effects that need the final pair. Individual property callbacks run per write.

## Test route

Run `python validate.py` from `Examples/MechanicsSandbox` on Windows or `python3 validate.py` on Linux. `equip-slot` checks refusal, idempotency, transfer and both values visible to the event handler. `equip-slot-client` starts after `equip_slot_waiting_for_client`, sends three invalid and two valid requests and checks the owner’s resulting inventory. The server waits for `EquipmentChecked` before passing the test. Required markers include

```text
[Testing] PASS equip_slot.exchange_publishes_the_complete_result
[Testing] PASS equip_slot.refusal_and_transfer_preserve_ownership_rules
equip_slot_client_refused item=
equip_slot_refused reason=slot_rule
equip_slot_refused reason=not_owned
equip_slot_accepted item=
[Testing] PASS equip_slot_client.client_requests_are_enforced_on_the_server
```

## Managed C#

The `shape` check compares the metadata declarations with AngelScript. It does not compile or run C#. The managed file contains the same functions. Its exchange collects both affected items in a `List<Item>` under the caller’s cover.

```csharp
        // Each prototype fits only one equipment slot, so an occupant always goes back to the inventory
        Item? occupant = cr.GetItem(ItemProperty.EquippedAt, (int)slot);
        List<Item> changed = [];
        if (occupant != null) {
            occupant.EquippedAt = EquipmentSlot.Inventory;
            changed.Add(occupant);
        }

        // The client applies the list in order, so the slot is empty before the new item takes it
        item.EquippedAt = slot;
        changed.Add(item);
        cr.RefreshInventory(changed);

        Game.OnEquipmentChanged.Fire(cr, slot, occupant, item);
        return true;
```

## How a larger project extends it

When an item fits more than one position, validate where the displaced item goes before the first write. A move between two equipment positions changes both, so fire the event for each one. Keep bonuses as [derived values](derived-stats.md) computed from the resulting equipment.

## See also

- [Build Game Mechanics](index.md)
- [Validated action request](validated-action.md)
- [Derived stats with getters and setters](derived-stats.md)
- [Remote Calls](../../reference/scripting/remote-calls.md)
- [Script Lifecycle and Concurrency](../scripting/lifecycle-and-concurrency.md)
- [Managed C# Scripting](../scripting/managed-csharp.md)
- [Migrate Saved Data and Content in a Game Project](../project/data-migrations.md)
