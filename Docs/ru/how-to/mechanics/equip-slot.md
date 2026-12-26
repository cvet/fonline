---
layout: default
title: Экипировка в слот по одному общему правилу
locale: ru
document_id: recipe-equip-slot
permalink: /Docs/ru/how-to/mechanics/equip-slot.html
recipe_kind: primitive
---

# Экипировка в слот по одному общему правилу
<!-- docs-translation: {"document_id":"recipe-equip-slot","locale":"ru","source_path":"Docs/en/how-to/mechanics/equip-slot.md","source_sha256":"4256ec90ae65f2a7102e25d62613d1a86ae284b3618f2b5d111b512cc72c2e8f"} -->
Игрок перетаскивает новый доспех на занятый слот. Проект проверяет запрос, возвращает прежний доспех в инвентарь и передаёт обе изменённые вещи вместе. То же правило позволяет клиенту сразу отклонить неподходящую вещь.

| Backend | Статус |
| --- | --- |
| AngelScript | `runtime-verified` |
| Managed C# | `shape` |

Сценарий `equip-slot` проверяет серверные правила. В `equip-slot-client` клиент без окна запрашивает изменения и сообщает серверу, что оказалось в его инвентаре. Сценарии запускаются в Windows. В их охват не входят локальная запись предсказанного состояния и восстановление экипировки после перезапуска.

## Проверенные исходные пути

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

## Задача

Доспех подходит в `Armor`, меч — в `Main`, камень — никуда. Любую вещь можно вернуть в инвентарь. Экипировать её вправе только владелец. В этом примере вещь подходит максимум к одному слоту, поэтому прежняя вещь из занятого слота всегда возвращается в инвентарь.

## Используемые примитивы движка

| Символ | Сторона | Роль в рецепте |
| --- | --- | --- |
| `script.property.Item.CritterId` | общая | Владеющий персонаж; правило отказывает для предмета, который не принадлежит действующему персонажу |
| `script.method.server.Player.GetControlledCritter` | сервер | Действующий персонаж берётся у вызвавшего игрока |
| `script.method.server.Critter.GetItem#3e4a8f273e418d3b` | сервер | Разрешает заявленный идентификатор только в инвентаре действующего персонажа |
| `script.method.client.Game.Chosen` | клиент | Собственный персонаж клиента для общего правила |
| `script.method.server.Critter.GetItem#20907df3571a66a9` | сервер | Ищет предмет по целочисленному свойству |
| `script.method.server.Critter.RefreshInventory` | сервер | Передаёт итоговые данные всех изменённых вещей |
| `script.event.server.Game.OnItemInvOut` | сервер | Позволяет сбросить экипировку, когда вещь покидает инвентарь |

Скрипт объявляет `Game.OnEquipmentChanged`. Оба бэкенда предоставляют атрибуты событий и удалённых вызовов, `Player.ServerCall` и `Player.ClientCall`. См. [удалённые вызовы](../../reference/scripting/remote-calls.md).

## Минимальный пример

В `Examples/MechanicsSandbox` читайте `Scripts/Recipes/EquipSlot.fos` вместе с `Content/EquipSlot.fopro`. Правило проверяет `Scripts/Tests/Test_EquipSlot.fos`. Вариант на C# приведён в `Managed/Recipes/EquipSlot.cs`.

## Пошагово

### 1. Объявите слот, данные предмета и вызовы

`EquipSlot` задаёт прототип. `EquippedAt` хранит текущее положение. Ноль означает обычный инвентарь. `InventoryData` передаёт значение вместе с вещью и при явном обновлении. `Persistent` записывает его при сохранении вещи.

```angelscript
///@ Enum EquipmentSlot Inventory = 0
///@ Enum EquipmentSlot Main = 1
///@ Enum EquipmentSlot Armor = 2

///@ Property Item Common EquipmentSlot EquipSlot
///@ Property Item Common EquipmentSlot EquippedAt Mutable NoSync Persistent InventoryData

///@ Event Server Game OnEquipmentChanged(Critter cr, Item item, EquipmentSlot previous)

///@ RemoteCall Server EquipItem(ident itemId, EquipmentSlot slot)
///@ RemoteCall Client EquipResult(ident itemId, bool accepted)
```

### 2. Задайте, к какому слоту подходит предмет

```ini
# Armor goes to the Armor slot, a sword to Main, a rock to no equipment slot at all
[ProtoItem]
$Name = EquipSlot_Armor
$Text engl = "Leather armor"
$Text russ = "Кожаная броня"
EquipSlot = Armor
```

В прототипе меча задано `EquipSlot = Main`; у камня не задано ничего, и его значение — по умолчанию `0`, обычный инвентарь.

### 3. Напишите правило один раз

Обе стороны читают `Item.CritterId` и `EquipSlot`. Поэтому клиент может проверить то же условие перед отправкой запроса.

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

### 4. Примените его в обработчике запроса

Ищите вещь у управляемого персонажа. Проверка выполняется и при прямом вызове `TryEquip` из серверного скрипта.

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

void Refuse(Player player, ident itemId, string reason)
{
    Game.Log("equip_slot_refused reason=" + reason + " player=" + player.Id.value + " item=" + itemId.value);
    player.ClientCall.EquipResult(itemId, false);
}
```

### 5. Передайте результат обмена целиком

Операция отклоняет неверный запрос до первой записи. Повторный запрос текущего положения успешен и не вызывает обновления. Когда оба значения записаны, проект вызывает одно событие. При передаче вещи от живого персонажа прежнее состояние сбрасывает `OnItemInvOut`. При передаче из `OnCritterFinish` движок пропускает этот обработчик и обнуляет `EquippedAt` до получения вещи новым владельцем. Ноль соответствует `Inventory`.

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

    Item[] changed = {item};

    // Each prototype fits only one equipment slot, so an occupant always goes back to the inventory
    if (slot != EquipmentSlot::Inventory) {
        Item? occupant = cr.GetItem(ItemProperty::EquippedAt, int(slot));
        if (occupant != null) {
            changed.insertLast(occupant);
            occupant.EquippedAt = EquipmentSlot::Inventory;
        }
    }

    item.EquippedAt = slot;
    cr.RefreshInventory(changed);

    Game.OnEquipmentChanged.Fire(cr, item, previous);
    return true;
}

[[Event]]
void OnItemInvOut(Critter cr, Item item)
{
    item.EquippedAt = EquipmentSlot::Inventory;
}
```

### 6. Предскажите на клиенте

Клиент до отправки выполняет то же правило для своего выбранного персонажа, затем отправляет запрос и ждёт ответ; сам предмет он не перемещает:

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

## Полномочия и синхронизация

Сервер получает персонажа через `Player.GetControlledCritter()` и ищет предмет по `Critter.GetItem(itemId)`. На входе в обработчик есть покрытие игрока, управляемого персонажа и его инвентаря. Для обращения к другой сущности может понадобиться [расширить покрытие](cover-transactions.md).

`RefreshInventory` передаёт владельцу итоговые данные каждого изменённого предмета по его идентификатору. Песочница не регистрирует хук `SetInventoryItemVisibility`, поэтому наблюдатели получают пустой снимок инвентаря. `OnEquipmentChanged` — локальное серверное событие. Клиент получает актуальные значения при передаче инвентаря.

## Сохранение и миграция

Сохраняйте имена и значения `EquipmentSlot`. При переименовании сохранённого значения добавьте правило `Enum`. Перед удалением положения перенесите все сохранённые вещи, которые его используют. См. [миграцию данных и контента](../project/data-migrations.md).

## Ловушки и антипаттерны

- Проводите все изменения через `TryEquip`. Прямая запись пропускает правило, обновление инвентаря и `OnEquipmentChanged`.
- Повторите проверку на сервере. Для камня и брони в неподходящем слоте сервер возвращает `slot_rule`, для чужой вещи — `not_owned`.
- Включите вытесненную вещь в `changed`. Если передать только новый доспех, прежний на клиенте останется надетым.
- Для эффектов, которым нужна итоговая пара, используйте событие проекта. Обработчики свойств срабатывают на отдельные записи.

## Маршрут проверки

Запустите `python validate.py` в `Examples/MechanicsSandbox` на Windows или `python3 validate.py` на Linux. `equip-slot` проверяет отказ, повтор запроса, передачу вещи и оба значения в обработчике события. После `equip_slot_waiting_for_client` сценарий `equip-slot-client` отправляет три неверных и два верных запроса и проверяет итоговый инвентарь владельца. Сервер дожидается `EquipmentChecked` перед завершением теста. Среди обязательных маркеров есть следующие строки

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

Проверка `shape` сравнивает объявления метаданных с AngelScript. Компиляция и запуск C# в неё не входят. В управляемом коде список `List<Item>` собирает обе вещи под покрытием вызывающего кода.

```csharp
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
```

## Как это расширяет крупный проект

Если вещь подходит к нескольким позициям, до первой записи проверьте, куда переместится вытесненная вещь. Бонусы вычисляйте по итоговой экипировке как [производные значения](derived-stats.md).

## См. также

- [Создание игровых механик](index.md)
- [Проверяемый запрос действия](validated-action.md)
- [Производные характеристики с геттерами и сеттерами](derived-stats.md)
- [Удалённые вызовы](../../reference/scripting/remote-calls.md)
- [Жизненный цикл и конкурентность скриптов](../scripting/lifecycle-and-concurrency.md)
- [Скрипты Managed C#](../scripting/managed-csharp.md)
- [Миграция сохранённых данных и контента в игровом проекте](../project/data-migrations.md)
