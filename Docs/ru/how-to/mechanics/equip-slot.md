---
layout: default
title: Экипировка в слот по одному общему правилу
locale: ru
document_id: recipe-equip-slot
permalink: /Docs/ru/how-to/mechanics/equip-slot.html
recipe_kind: pattern
---

# Экипировка в слот по одному общему правилу
<!-- docs-translation: {"document_id":"recipe-equip-slot","locale":"ru","source_path":"Docs/en/how-to/mechanics/equip-slot.md","source_sha256":"35cb138421c1f9d1d58928d0ff926cbaa8e245196d6ec9066294785171a9cb6c"} -->
Игрок перетаскивает новый доспех на занятый слот. Проект проверяет запрос, возвращает прежний доспех в инвентарь и сообщает об одном изменении с обеими вещами. То же правило позволяет клиенту сразу отклонить неподходящую вещь.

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
- `Source/Server/Server.cpp`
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
| `script.event.server.Game.OnItemInvOut` | сервер | Очищает положение экипировки, когда вещь покидает инвентарь |

Скрипт объявляет `Game.OnEquipmentChanged`. Оба бэкенда предоставляют атрибуты событий и удалённых вызовов, `Player.ServerCall` и `Player.ClientCall`. См. [удалённые вызовы](../../reference/scripting/remote-calls.md#грамматика-объявления).

## Минимальный пример

В `Examples/MechanicsSandbox` читайте `Scripts/Recipes/EquipSlot.fos` вместе с `Content/EquipSlot.fopro`. Правило проверяет `Scripts/Tests/Test_EquipSlot.fos`. Вариант на C# приведён в `Managed/Recipes/EquipSlot.cs`.

## Пошагово

### 1. Объявите слот, данные предмета и вызовы

`EquipSlot` задаёт прототип. `EquippedAt` хранит текущее положение. Ноль означает обычный инвентарь. `OwnerSync` передаёт каждую запись владельцу и никому больше. `Persistent` записывает значение при сохранении вещи.

```angelscript
///@ Enum EquipmentSlot Inventory = 0
///@ Enum EquipmentSlot Main = 1
///@ Enum EquipmentSlot Armor = 2

///@ Property Item Common EquipmentSlot EquipSlot
///@ Property Item Common EquipmentSlot EquippedAt Mutable OwnerSync Persistent

///@ Event Server Game OnEquipmentChanged(Critter cr, EquipmentSlot slot, Item? removed, Item? equipped)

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

Ищите вещь у управляемого персонажа. Проверка выполняется и при прямом вызове `TryEquip` из серверного скрипта. `Refuse` записывает причину в журнал и отвечает `EquipResult(itemId, false)`.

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

### 5. Измените обе вещи и сообщите об этом один раз

Операция отклоняет неверный запрос до первой записи. Повторный запрос текущего положения успешен и не вызывает обновления. Владелец получает записи в том порядке, в каком их делает сервер, поэтому первой идёт прежняя вещь. Когда оба значения записаны, проект вызывает одно событие. В нём указаны вещь, которая освободила слот, и вещь, которая его заняла.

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
        Game.OnEquipmentChanged.Fire(cr, previous, item, null);
        return true;
    }

    // Each prototype fits only one equipment slot, so an occupant always goes back to the inventory
    Item? occupant = cr.GetItem(ItemProperty::EquippedAt, int(slot));
    if (occupant != null) {
        occupant.EquippedAt = EquipmentSlot::Inventory;
    }

    // The owner receives the writes in this order, so the slot is empty before the new item takes it
    item.EquippedAt = slot;

    Game.OnEquipmentChanged.Fire(cr, slot, occupant, item);
    return true;
}
```

Надетая вещь освобождает слот и тогда, когда покидает инвентарь. Обработчик `OnItemInvOut` читает её последнее положение, очищает его и вызывает то же событие.

```angelscript
[[ModuleInit]]
void InitEquipSlot()
{
    Game.OnItemInvOut.Subscribe(OnItemInvOut);
}

// Worn equipment can also leave with its item, for example in a transfer. The value stays on the item until
// the project clears it, and the next owner would receive the item as equipped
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

Движок не знает, что `EquippedAt` относится к инвентарю, и никогда его не меняет. Пока прежний владелец уничтожается, движок к тому же пропускает `OnItemInvOut`: если обработчик `OnCritterFinish` передаёт надетые вещи другому персонажу, очищайте положение в нём.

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

Обычное обновление свойства передаёт владельцу каждое новое значение `EquippedAt`. Песочница не показывает экипировку другим игрокам. Чтобы показать её, объявите свойство `PublicSync`, допустите надетые вещи в [правиле видимости инвентаря](../../explanation/runtime/server.md#ограниченный-обзор-карты) и один раз вызовите `item.RefreshVisibility()` после обеих записей, потому что они изменили ответ правила. `OnEquipmentChanged` — локальное серверное событие.

## Сохранение и миграция

Сохраняйте имена и значения `EquipmentSlot`. При переименовании сохранённого значения добавьте правило `Enum`. Перед удалением положения перенесите все сохранённые вещи, которые его используют. См. [миграцию данных и контента](../project/data-migrations.md).

## Ловушки и антипаттерны

- Проводите все изменения через `TryEquip`. Прямая запись пропускает правило и `OnEquipmentChanged`.
- Повторите проверку на сервере. Для камня и брони в неподходящем слоте сервер возвращает `slot_rule`, для чужой вещи — `not_owned`.
- Записывайте вытесненную вещь раньше новой. При обратном порядке клиент на мгновение увидит в одном слоте два доспеха.
- `Game.CloneItem` копирует `EquippedAt` вместе с остальными свойствами. Если проект клонирует надетые вещи, очищайте значение в `OnItemInit`, когда `firstTime` равен true.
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

Проверка `shape` сравнивает объявления метаданных с AngelScript. Компиляция и запуск C# в неё не входят. Управляемый файл содержит те же функции и работает под покрытием вызывающего кода.

```csharp
        // Each prototype fits only one equipment slot, so an occupant always goes back to the inventory
        Item? occupant = cr.GetItem(ItemProperty.EquippedAt, (int)slot);
        if (occupant != null) {
            occupant.EquippedAt = EquipmentSlot.Inventory;
        }

        // The owner receives the writes in this order, so the slot is empty before the new item takes it
        item.EquippedAt = slot;

        Game.OnEquipmentChanged.Fire(cr, slot, occupant, item);
        return true;
```

## Как это расширяет крупный проект

Если вещь подходит к нескольким позициям, до первой записи проверьте, куда переместится вытесненная вещь. Перемещение между двумя позициями экипировки меняет обе, поэтому вызовите событие для каждой. Бонусы вычисляйте по итоговой экипировке как [производные значения](derived-stats.md).

## См. также

- [Создание игровых механик](index.md)
- [Проверяемый запрос действия](validated-action.md)
- [Производные характеристики с геттерами и сеттерами](derived-stats.md)
- [Удалённые вызовы](../../reference/scripting/remote-calls.md)
- [Жизненный цикл и конкурентность скриптов](../scripting/lifecycle-and-concurrency.md)
- [Скрипты Managed C#](../scripting/managed-csharp.md)
- [Миграция сохранённых данных и контента в игровом проекте](../project/data-migrations.md)
