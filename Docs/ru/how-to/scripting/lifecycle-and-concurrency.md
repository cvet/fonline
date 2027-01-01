---
layout: default
title: Жизненный цикл и конкурентность скриптов
locale: ru
document_id: script-lifecycle-concurrency
permalink: /Docs/ru/how-to/scripting/lifecycle-and-concurrency.html
---

# Жизненный цикл и конкурентность скриптов
<!-- docs-translation: {"document_id":"script-lifecycle-concurrency","locale":"ru","source_path":"Docs/en/how-to/scripting/lifecycle-and-concurrency.md","source_sha256":"6e6735fcc358ef86df00d0700e585ec97a27fcbcec47a0bb5ce719add12c8267"} -->
> Документация движка. Это руководство описывает переиспользуемое поведение lifecycle и concurrency, общее для всех скриптовых backend, а затем явно называет правила каждого: AngelScript — в основном тексте, Managed C# и Native C++ — в отдельных разделах. Модули проекта, gameplay policies и проектные synchronization helpers принадлежат подключающей игре.

## Назначение

Используйте это руководство, когда скрипту нужно инициализировать модуль, подписать callback, подождать через `Yield`, изменить серверные сущности, владеть runtime-состоянием или корректно завершить работу. Перед написанием кода явно ответьте на четыре вопроса:

1. Кто вызывает эту функцию и в какой фазе runtime?
2. Может ли эта цепочка вызовов приостановиться или продолжиться на другом server worker?
3. Какой объект владеет изменяемым состоянием и его lifetime?
4. Какой synchronization cover сущностей действителен именно в этой точке?

Примеры должны сохранять тот же контракт. Когда документированный lookup может
не вернуть сущность, храните результат как `T?` и сужайте его перед
использованием. Вызывайте `Yield` только из транзитивной `[[Async]]`-цепочки, а
после возобновления заново разрешайте и сужайте сущность и получайте cover. Если
точной сигнатуры lookup или callback нет в справочнике-владельце, объясняйте
lifecycle без выдуманного сокращённого кода.
Native entry cover зависит от dispatcher: правило inbound remote call ниже не
доказывает, что другой event, setter, callback или direct script entry начинает
с пустым или тем же cover. Перед утверждением initial cover проверяйте его
native dispatcher-владелец.

Для каждой server entry point, обращающейся к entity, используйте следующее
решение:

`ServerEngine::RunScriptContext()` создаёт вложенный `SyncContext`, который
может хранить entity cover; сам по себе он не покрывает ни одной entity. Initial
entity cover внутри этого context может установить native dispatcher-владелец.

1. Полагайтесь на initial synchronization cover только тогда, когда native
   dispatcher-владелец этой entry point доказывает точный покрытый набор.
2. Если требуемая entity находится вне доказанного набора или initial set не
   документирован, до чтения или изменения вызовите `Game.Sync(...)` с полным
   требуемым набором. Не заполняйте пробел в evidence утверждением, что
   посторонний event, setter, callback или direct entry начинает с пустым cover.
3. После `Yield` заново получите полный cover до обращения к entity: cover
   предыдущего выполнения не переживает suspension.

Не перефразируйте это как «events, setters или callbacks не создают
дополнительный sync scope». Это то же неподтверждённое обобщение между
dispatchers в другой форме. Указывайте только доказанный dispatcher cover и
явный cover `Game.Sync(...)`, используемый скриптом.

Читайте руководство вместе со следующими материалами:

- [Скриптовый runtime](../../explanation/scripting-runtime/) — полная скриптовая подсистема и путь нативной привязки.
- [Скрипты Managed C#](managed-csharp.md) — managed-конфигурация, generated assemblies, attributes, async scheduling, analyzers, runtime loading, packaging и поддержка платформ.
- [Нативные скрипты C++](native-cpp.md) — модули скриптов C++20, их сгенерированный API и сборка библиотек.
- [Модель сущностей](../../explanation/entity-and-property-model/) — владение сущностями, свойствами, holder и destruction.
- [Серверный runtime](../../explanation/runtime/server.md) и [клиентский runtime](../../explanation/runtime/client.md) — side-specific loops и managers.
- [Удалённые вызовы](../../reference/scripting/remote-calls.md) — сетевые entry points и границы авторитетности.
- [Nullability.md](../../../Nullability.md) — handles, которые могут исчезнуть до возобновления continuation.
- [сгенерированный справочник API](../../../generated/api/index.md) — текущие сигнатуры методов, атрибуты, настройки и ссылки на исходный код.

Миграции документов — синхронные callbacks своего dispatcher, выполняемые до загрузки свойств сущности. Оба языковых backend передают отделённые значения и исходный документ только для чтения; `false` сохраняет сериализованное значение. Нельзя приостанавливать выполнение, сохранять контекст документа или изменять сущности. AngelScript блокирует прямые вызовы `[[PropertyMigrator]]` и `[[ProtoMigrator]]`. Точные сигнатуры и связывание описаны в [AngelScript](style-and-refactoring.md#миграции-документов) и [Managed C#](managed-csharp.md#миграция-свойств-документа).

## Проверенные пути исходного кода

- `Source/Common/ScriptSystem.h`
- `Source/Common/ScriptSystem.cpp`
- `Source/Common/EntityProperties.h`
- `Source/Common/Entity.h`
- `Source/Common/Entity.cpp`
- `Source/Client/Client.cpp`
- `Source/Server/EntityManager.cpp`
- `Source/Server/Server.cpp`
- `Source/Server/CritterManager.cpp`
- `Source/Server/Critter.h`
- `Source/Server/Map.h`
- `Source/Server/Player.h`
- `Source/Common/TimeEvents.h`
- `Source/Common/TimeEvents.cpp`
- `Source/Tools/ManagedScriptBaker.cpp`
- `BuildTools/codegen.py`
- `Source/Server/WorkerPool.cpp`
- `Source/Tools/Baker.cpp`
- `Source/Server/EntitySync.h`
- `Source/Server/EntitySync.cpp`
- `Source/Scripting/ServerGlobalScriptMethods.cpp`
- `Source/Scripting/ServerCritterScriptMethods.cpp`
- `Source/Scripting/ServerItemScriptMethods.cpp`
- `Source/Scripting/ServerLocationScriptMethods.cpp`
- `Source/Scripting/ServerMapScriptMethods.cpp`
- `Source/Scripting/AngelScript/AngelScriptAttributes.cpp`
- `Source/Scripting/AngelScript/AngelScriptBackend.cpp`
- `Source/Scripting/AngelScript/AngelScriptCall.cpp`
- `Source/Scripting/AngelScript/AngelScriptContext.cpp`
- `Source/Scripting/AngelScript/AngelScriptEntity.cpp`
- `Source/Scripting/AngelScript/AngelScriptGlobals.cpp`
- `Source/Scripting/AngelScript/AngelScriptRemoteCalls.cpp`
- `Source/Scripting/Managed/CoreScripts/Initializator.cs`
- `Source/Scripting/Managed/CoreScripts/ScriptSynchronizationContext.cs`
- `Source/Scripting/Managed/CoreScripts/Sync.cs`
- `Source/Scripting/Managed/ManagedScriptBackend.cpp`
- `Source/Scripting/Managed/ManagedRuntime.cpp`
- `Source/Scripting/Native/NativeScriptHost.cpp`
- `Source/Scripting/Native/NativeScriptBackend.cpp`
- `Source/Scripting/Native/Sdk/NativeScriptSdk.h`
- `ThirdParty/AngelScript/sdk/angelscript/source/as_compiler.cpp`
- `ThirdParty/AngelScript/sdk/angelscript/source/as_scriptengine.cpp`
- `Source/Tests/Test_AngelScriptCall.cpp`
- `Source/Tests/Test_AngelScriptAttributes.cpp`
- `Source/Tests/Test_AngelScriptBaker.cpp`
- `Source/Tests/Test_ManagedScriptBaker.cpp`
- `Source/Tests/Test_EntityLifecycle.cpp`
- `Source/Tests/Test_AngelScriptEntityLifecycle.cpp`
- `Source/Tests/Test_EntitySync.cpp`
- `Source/Tests/Test_ServerMapOperations.cpp`
- `Source/Tests/Test_AngelScriptServerMapOperations.cpp`
- `Source/Tests/Test_AngelScriptEntityOps.cpp`
- `Source/Tests/Test_AngelScriptBuiltins.cpp`

## Модель runtime

Выполнение скриптов состоит из ограниченных входов, а не происходит в одном сериализованном потоке всей игры:

| Фаза | Владелец | Важная граница |
|---|---|---|
| Компиляция и bake | Компилятор AngelScript, Managed C# baker/Roslyn и сборка нативных модулей | Атрибуты, использование callbacks, nullable values, generated bindings и synchronization contracts проверяются до runtime. |
| Инициализация модуля | `ScriptSystem::InitModules()` | Init functions выполняются по возрастанию приоритета, пока присваивание globals временно разрешено. |
| Инициализация сущности | `EntityManager::CallInit()` | Сущность отмечается инициализированной, срабатывает её событие `On*Init`, затем выполняется необязательный сохранённый callback `InitScript`. |
| Dispatch callback | Client loop или server worker job | Events, time events, remote calls и native re-entry вызывают атрибутированные функции через принадлежащий им API. |
| Приостановка | Менеджер contexts AngelScript или managed synchronization context | `Yield` или `await ScriptTask.Delay(...)` сохраняет continuation, но текущий native execution scope возвращается. |
| Возобновление | Client scheduled-callback pass или server worker pool | Continuation выполняется позже; на сервере она может работать на другом worker под новым synchronization context. |
| Уничтожение сущности | Владелец entity/manager | Callbacks событий и storage time event очищаются; серверные dispatch jobs отменяются владеющим manager. |
| Завершение runtime | Client/server и scripting backend | Global events/time events, сущности, script globals, contexts и backend освобождаются в порядке, заданном владельцами. |

Из этой модели следуют два практических правила:

- живой script handle не доказывает, что сущность всё ещё валидна или синхронизирована;
- код после любой точки приостановки является новым наблюдением изменяемого мира, а не продолжением атомарной транзакции.

## Инициализация модуля

Объявите глобальную функцию без аргументов, возвращающую `void`, с атрибутом `[[ModuleInit]]`. Атрибут принимает необязательный знаковый целочисленный приоритет:

```angelscript
[[ModuleInit(100)]]
void InitializeInventoryRules()
{
    Game.OnSomeEvent.Subscribe(OnSomeEvent);
}
```

Имя события выше приведено для примера; используйте сгенерированное событие из текущего справочника API.

Runtime индексирует валидные init functions, сохраняет их приоритеты и применяет стабильную сортировку по возрастанию. `[[ModuleInit]]` без аргумента имеет приоритет `0`. Меньшие значения выполняются раньше. Равные приоритеты сохраняют порядок регистрации, но межмодульные зависимости всё равно следует задавать явными приоритетами, а не полагаться на порядок обнаружения файлов или bytecode.

`ScriptSystem::InitModules()` выполняет последовательность:

1. размораживает script globals;
2. вызывает все зарегистрированные init functions;
3. прерывает запуск при ошибке любого вызова;
4. замораживает globals после завершения всех функций.

Следовательно, `Game.SetConstGlobalVar(...)` допустим только при инициализации. После границы freeze он выбрасывает исключение. Baker также отклоняет изменяемые globals уровня модуля, если их namespace явно не разрешён в `AngelScript.MutableGlobalsAllowedNamespaces`.

Используйте module init для регистрации и построения неизменяемых lookup. Не запускайте gameplay work, предполагающий, что world, current player, map или network session уже существуют. Клиент вызывает `Game.OnStart` после инициализации модулей; сервер запускает свои initialization lifecycle events после `InitModules()` в последовательности старта сервера.

## События и владение callback

Event handler должен иметь `[[Event]]` и передаваться через `Subscribe` или `Unsubscribe`. Прямые вызовы event handler запрещены проверкой атрибутов. То же правило владения применяется к другим callback attributes:

- функции `[[TimeEvent]]` принадлежат API `StartTimeEvent`, `StopTimeEvent`, `CountTimeEvent`, `RepeatTimeEvent` и `SetTimeEventData`;
- handlers remote call принадлежат dispatcher, описанному в [удалённых вызовах](../../reference/scripting/remote-calls.md);
- callbacks анимации и свойств принадлежат соответствующим registration APIs.

Такое разделение делает контекст вызова видимым. Помещайте переиспользуемую логику в обычный helper, а атрибутированный callback пусть адаптирует к нему аргументы события.

```angelscript
[[Event]]
void OnSomeEvent(Critter critter)
{
    ApplyImmediateRule(critter);
}

void ApplyImmediateRule(Critter critter)
{
    // Ordinary logic that may also be called from another ordinary function.
}
```

Подписки хранятся на сущности, владеющей событием. `Entity::MarkAsDestroyed()` сначала помечает сущность уничтоженной, чтобы она не принимала новых подписок, а затем очищает все её callbacks событий и записи time event. Server managers дополнительно отменяют запланированные jobs time event до окончательного уничтожения сущности.

Явно отписывайтесь, когда поведение должно прекратиться до уничтожения владельца, при замене callback или когда долгоживущий global owner должен освободить проектный объект. Не ведите второй глобальный реестр проекта только ради отписки обычных entity callbacks при destruction: он дублирует владение lifetime движка и создаёт дополнительный источник stale handles.

Event dispatch может запускать пользовательские callbacks, изменяющие подписки, поэтому движок обходит snapshot callback. Не рассчитывайте, что подписка, добавленная во время dispatch, будет вызвана в том же dispatch.

У каждого события, которое объявляет движок, есть источник в движке. Хук для проектной механики, например диалога, торговли или правила видимости, является событием проекта: объявите его через `///@ Event` и вызывайте из кода, которому принадлежит действие.

### Завершение time event

Time event остаётся зарегистрированным, пока выполняется его callback, в том числе во время AngelScript `Yield` и managed `await`. Запись приостановлена для dispatcher: следующий запуск того же события не может пересечься с текущим вызовом. `CountTimeEvent`, `RepeatTimeEvent`, `SetTimeEventData` и `StopTimeEvent` по-прежнему обращаются к ней по существующей identity. Overloads `CountTimeEvent` по callback и ID принимают `bool excludeExecuting = false`: по умолчанию считаются все подходящие зарегистрированные записи; `true` считает только ожидающие запуска, исключая выполняющийся callback во время приостановки и ожидания финализации. Флаг только фильтрует подсчёт; регистрация, изменение, отмена и планирование повторов не меняются.

Именно завершение скриптового вызова, а не возврат его первого native execution scope, применяет изменения `TimeEventContext` и определяет возможность повтора. Следующий интервал отсчитывается от frame, в котором backend наблюдает окончательное завершение на engine pump, и использует актуальную длительность повтора. Task с асинхронным планированием продолжений может быть обработан в более позднем frame; повтор до завершения исключён. Серверная финализация вновь получает блокировку владельца и сохраняет это наблюдаемое время завершения. Одноразовое событие видно до завершения; вызов с ошибкой без явного `TimeEventContext.Repeat` удаляет событие. Явный `Repeat`, как и прежде, сохраняется при ошибке; `Stop` имеет приоритет при любом исходе. Остановка ожидающего события исключает будущие запуски, не прерывая уже начатое продолжение. Уничтожение сущности, явная очистка и shutdown не позволяют позднему завершению восстановить запись.

### Преобразование свойства и реакция после записи

Преобразующий setter выполняется до записи: он получает предлагаемое значение по ссылке, а чтение свойства сущности ещё видит старое значение. Используйте его для проверки или изменения этого значения, а не для перестройки UI cache по новому состоянию сущности. Reaction-only callbacks выполняются после записи. В AngelScript `Game.AddPropertySetter` выбирает post-set путь для handler только с сущностью; handler со значением по ссылке выбирает преобразование до записи. В Managed C# атрибут `[PropertySetter]` отмечает handler, а generated `Game.AddPropertyDeferredSetter(property, handler)` явно выбирает entity-only post-set путь; entity-only overload `AddPropertySetter` эквивалентен ему. Overload с `ref T` остаётся pre-set. Последующее событие, случайно обновляющее cache, не заменяет выбор правильной фазы.

Свойства движка принимают только реакции после записи. Движок записывает их вместе с производным состоянием движка, например клетку существа вместе с полем карты, поэтому регистрация преобразующего setter для такого свойства бросает `Engine property accepts post-setters only`. Реакция, которой нужен переход, читает новое значение в post-set handler; свойства, объявленные проектом, сохраняют преобразующие setters.

На сервере движок сохраняет новое значение до скриптовых реакций. Клиентам он отправляет его тоже до них; только значение свойства предмета уходит после реакций. Поэтому для любой сущности, кроме предмета, в реакции уже поздно исправлять значение или скрывать сущность: первое значение уже отправлено клиентам. Исправляйте значение в преобразующем setter, а сущность скрывайте до записи свойства с флагом `PublicSync`. На клиенте реакции движка тоже выполняются первыми, раньше тех, которые скрипты добавляют при инициализации модулей.

Callbacks одного свойства выполняются от последней регистрации к первой. Если один из них уничтожил сущность, следующие не выполняются. Если это был преобразующий setter, значение не сохраняется, а запись бросает `Property setter destroyed the entity before the value was stored`; запись виртуального свойства завершается без ошибки, потому что она ничего не хранит. Если это была реакция после записи, значение остаётся записанным и писавший код ошибки не получает.

Списки ID, которые ведёт сам движок, не принимают скриптовых callback вовсе: `Location.MapIds`, `Map.CritterIds`, `Map.ItemIds`, `Map.RemovedStaticItemIds`, `Critter.ItemIds`, `Item.InnerItemIds` и список `<Entry>Ids` пользовательской записи держателя. Движок записывает их посреди перемещения, смены персистентности или уничтожения, где callback мог бы переместить или уничтожить те же сущности. Подписка бросает `Property does not accept post-setters`. Реагируйте на событие самого изменения, например `Game.OnMapCritterIn`, `Game.OnMapCritterOut`, `Game.OnCritterItemMoved`, `Game.OnItemInit` или `Game.OnItemFinish`.

Managed callbacks разрешают enum-идентификаторы компонентов в точные имена с точкой: `ItemProperty.Component_Value` выбирает `Component.Value`. Правило общее для getters, преобразующих setters и sync/async post-set callbacks. Подчёркивания плоских имён сохраняются.

### Обработчики свойств, которым нельзя менять мир

Обработчик, который движок запускает внутри своей операции, не меняет мир. К таким обработчикам относятся

- setters свойства, которое пишет нативный код, и реакции на его запись;
- геттеры виртуальных свойств;
- миграторы свойств и прототипов;
- серверные обработчики видимости и функции `gag` в поиске пути и в поиске предмета на гексе;
- скриптовый код, который движок вызывает, когда преобразует значение или составляет текст исключения, например
  `ToString` или класс коллекции;
- деструкторы классов AngelScript, потому что такой деструктор выполняется там, где исчезает последний handle объекта;
- `opCmp` и `opEquals` классов AngelScript, когда свои элементы сравнивает `array` или `dict`;
- деструкторы объектов, захваченных нативным C++ callback, и состояния нативного модуля.

Такой обработчик может читать и писать свойства, начинать и останавливать движение, вызывать клиентов и брать
`Game.Lock()`, но не может

- создавать, загружать, выгружать, перемещать и уничтожать серверные сущности, прикреплять существ и соединять игрока с
  существом;
- добавлять, удалять, загружать и выгружать статические предметы карты и генерировать её содержимое;
- брать блокировку сущности, которую не покрыл вызвавший его код, и отдавать блокировки потока через `Game.SyncYield()`.

Такая попытка бросает в обработчик `WorldChangeBanException`, и к этому моменту ещё ничего не изменено. Выполняйте эту
работу из события или запустите time event и выполните её в нём.

У setters и реакций свойства, которое пишет скрипт или клиент, такого ограничения нет, если только сам этот скрипт не
выполняется в одном из перечисленных обработчиков. Они могут уничтожить владельца, поэтому скрипт, записавший свойство,
проверяет сущность заново, прежде чем продолжить.

Когда скрипт пишет свойство `Game`, setters и реакции этого свойства выполняются под блокировкой `Game`. Ждать блокировок
сущностей они не могут: `Game.Sync`, `Game.SyncWiden` и `Game.SyncYield` бросают исключение. По той же причине они не могут
уничтожить или выгрузить существо, уничтожить или пересоздать карту и уничтожить локацию. Запустите time event и сделайте
это в нём.

Исключение из setter или реакции доходит до скрипта, который пишет свойство. Если свойство пишет клиент, сервер только
сообщает об исключении: после сбоя setter значение не сохраняется, а после сбоя реакции следующие реакции не выполняются.
Если свойство пишет сам движок, об исключении сообщается, значение сохраняется, и операция движка продолжается.

### Callback свойств персистентности

`MakePersistent` изменяет `ExplicitlyPersistent` через обычный setter свойства
перед рекурсивным обновлением персистентности графа сущностей. Запись идёт из нативного
кода, поэтому реакция после записи не может ни переместить, ни уничтожить саму
сущность, её содержимое или её карту.

Явный запрос для сущности, которая уже уничтожается или выгружается, например из
`Game.OnCritterFinish` или `Game.OnCritterUnload`, вызывает исключение до изменения
`ExplicitlyPersistent`. Меняйте персистентность до уничтожения или выгрузки сущности.

Об исключении из такой реакции сообщается, и операцию оно не останавливает. Незавершённой её
оставляет сбой базы данных. Это гарантия исключений `Basic`: свойство сохраняет новое
значение, а уже записанные или удалённые записи такими и остаются. Вызовите `MakePersistent`
ещё раз с нужным состоянием: выполненная часть работы не повторяется.

### Граница preload персистентности

`Game.OnCritterPreLoad` является серверным migration hook для существующего сохранённого существа. Он срабатывает один раз после восстановления свойств существа, инвентаря и вложенных сущностей и после регистрации существа, но до входа на карту или в группу вне карты, обработки видимости, `OnCritterInit(critter, false)` и `OnCritterLoad`. Новые существа это событие не получают.

Callback выполняется при заблокированных map transfers. Ограничьте его нормализацией собственных сохранённых свойств и инвентаря существа: остальной мир может быть восстановлен лишь частично, а разрешение, загрузка или перемещение других сохранённых сущностей на этой фазе не поддерживаются. Handler может явно уничтожить существо, чтобы отбросить устаревший сохранённый граф. Исключение или остановка цепочки событий вместо этого помечает загрузку неуспешной и оставляет сохранённую запись для диагностики. Полный порядок загрузки и поведение player-bound описаны в [серверном runtime](../../explanation/runtime/server.md).

### Персистентность при выгрузке криттера

`ServerEngine::UnloadCritter` требует отсоединить криттера от его игрока
и вызывает `ServerEntity::MarkAsUnloading()` перед `Game.OnCritterUnload`.
Выгрузка — это состояние жизненного цикла любой серверной сущности, которая
покидает память и сохраняет свою запись: `IsDestroying` уже равен `true`,
поэтому действуют все проверки, запрещающие начинать с ней новую работу, но
изменения её собственных persistent properties по-прежнему записываются в БД
и переживают последующую загрузку. `MarkAsDestroying()` завершает это
состояние сразу после возврата из события, поэтому продолжение после
приостановки ничего не сохраняет.

Нативное удаление с карты и остальные этапы выгрузки не сохраняют свои
временные изменения свойств: поля карты и гекса в БД остаются такими,
какими были до разборки тела. Обычная загрузка по-прежнему очищает `MapId`
перед preload и начинает через вход на глобальную карту; сохранение полей
в БД не меняет эту политику. Обычное уничтожение и запись после
`IsDestroyed` не обновляют и не создают запись заново. Выход из учётной
записи и фактическая выгрузка криттера остаются разными событиями;
момент выгрузки оставшегося в мире тела определяет игра.

Engine-owned проверки `ServerCritterUnloadPersistsCallbackChanges` и
`ServerCritterFinishDoesNotPersistChangesOrRecreateRecords` в
`Source/Tests/Test_ServerEntityLifetime.cpp` проверяют границу callback
и разборки тела, возврат свойства к значению по умолчанию, настоящую
загрузку и обычное завершение сущности.

### Time events после перезагрузки из базы данных

Time events являются состоянием среды выполнения. Сохраняемые свойства записываются в базу данных, time events нет, и обычная перезагрузка их не восстанавливает:

- восстановление мира при запуске (`EntityManager::LoadEntities()`, затем `EntityManager::InitLoadedEntities()`) и `Game.LoadCritter` пересоздают сущности из сохранённых записей и вызывают `OnCritterInit(critter, false)` и соответствующие события инициализации предметов, карт и локаций, но ни один из этих путей не запускает time event;
- `Game.UnloadCritter` заканчивается вызовом `MarkAsDestroyed()`, который очищает time events существа, а уничтожение сущности отменяет её запланированные jobs time event;
- остановка сервера очищает все time events до освобождения сущностей.

Именованные time events возвращает только восстановление серверного snapshot, функция нативного встраивающего кода, описанная в [серверном runtime](../../explanation/runtime/server.md#инициализация-и-серверные-задания).

Engine намеренно не сохраняет time events в базе данных: сохранённое имя callback может перестать разрешаться между двумя запусками после переименования или удаления, и Engine не может решить, что делать с таким таймером. Это решение принадлежит проекту, который ведёт собственный менеджер долговременных таймеров: хранит в свойствах дедлайн и вид таймера, сопоставляет каждому виду актуальный callback, заново взводит таймеры из них на пути восстановления и явно удаляет или переносит вид, когда его callback исчезает.

Поэтому игровой таймер, который должен пережить перезапуск или выгрузку, состоит из трёх частей:

1. Сохраняемое свойство с абсолютным сроком окончания, например `synctime`, сравниваемое с `Game.SynchronizedTime`. Сервер сохраняет синхронизированное время и продолжает его при запуске, поэтому время простоя не расходует срок.
2. Повторный запуск на пути восстановления. `Game.OnCritterInit` (или `InitScript` сущности) с `firstTime == false` выполняется и при восстановлении на запуске, и после `Game.LoadCritter`; он запускает time event с оставшейся задержкой или сразу применяет окончание эффекта, если срок уже прошёл.
3. Проверка `CountTimeEvent(callback) == 0` перед каждым `StartTimeEvent`, чтобы второй путь запуска, например обновление эффекта или повторная инициализация, не запланировал дубликат.

`Game.OnCritterLoad` выполняется только после `Game.LoadCritter`, а не для существ, восстановленных вместе с картами при запуске, поэтому он не может быть единственной точкой повторного запуска. Восстановление snapshot перезапускает сохранённые в нём time events раньше событий инициализации, которые могли бы их перезапустить (глобальный таймер до `Game.OnInit`, таймер сущности до её собственного события инициализации), поэтому проверка из шага 3 видит сохранённый таймер и повторный запуск его не дублирует.

## Callbacks `InitScript` сущности

`Item`, `Critter`, `Map` и `Location` имеют серверное persistent property `InitScript`. Оно называет глобальный callback с соответствующей сущностью и `bool firstTime`; авторские значения проверяются на сигнатуру при server baking. Точные сигнатуры и правила авторинга прототипов находятся в [Формате прототипов](../content/prototype-format.md#init-scripts).

При обычной инициализации сущности `EntityManager::CallInit()`:

1. проверяет сущность и возвращается, если инициализация уже выполнялась;
2. удерживает сущность живой и устанавливает initialized flag;
3. запускает соответствующее событие `Game.OnItemInit`, `OnCritterInit`, `OnMapInit` или `OnLocationInit`;
4. вызывает именованный `InitScript`, только если событие не уничтожило сущность;
5. рекурсивно инициализирует оставшихся живыми owned children.

`firstTime` равен `true` для новых сущностей и `false` для восстановленного состояния мира. Новая location инициализирует дочерние maps до callback location, тогда как загрузка мира начинается с location и проходит вниз через maps, critters и items. Не кодируйте предположения о межсущностном порядке в init callback.

Неразрешённое имя или несовпадающая сигнатура выбрасывают `ScriptException`. Поскольку initialized flag и dispatch события предшествуют разрешению функции, это fail-loud гарантия lifecycle уровня `Basic`, а не транзакционный rollback. Исключение в script body проходит другой путь: `ScriptFunc::Call()` имеет `noexcept`, сообщает об исключении и возвращает `false`. Обычный `CallInit()` считает его уже зарегистрированным; runtime `SetupScript` / `SetupScriptEx` преобразуют результат в `ScriptException("Call init failed", ...)`.

`SetupScript(typedFunction)` и `SetupScriptEx(name)` сразу выполняют callback с `firstTime = true`, а имя функции сохраняют только после успеха. Typed overload отклоняет delegates, потому что persisted callback должен глобально разрешаться. Пустое property означает отсутствие entity-specific callback; проекты могут использовать соответствующее глобальное событие `Game.On*Init`, когда один subscriber владеет поведением для множества prototypes.

Callback входит с cover своей сущности. Доступ к другой сущности требует обычного полного cover или проверенного расширения. Callback не является неявно async, и ни один cover не переживает `Yield`.

## Распространение Async и `Yield`

`Yield(int durationMs)` зарегистрирован с атрибутом функции `Async`. `Async` является транзитивным marker: каждая script function, непосредственно вызывающая функцию `[[Async]]`, также должна иметь `[[Async]]`. Callback может одновременно иметь атрибут вызова и marker:

```angelscript
[[TimeEvent]] [[Async]]
void RefreshLater(Critter critter)
{
    Yield(10);
    // This is a later observation. Revalidate before accessing mutable state.
}
```

При `Yield` AngelScript приостанавливает активный context и планирует `ResumeSpecificContext()` на указанное время игрового кадра. Script stack и local handles остаются в этом context. Нативный вызов, выполнявший context, возвращается с результатом suspended.

У возобновлённого вызова больше нет вызывающего кода на стеке. Стек вызовов, снятый после возобновления, по-прежнему показывает вызывавшие функции в том виде, в каком они были при первом `Yield`, но не больше 32 ближайших скриптовых кадров. Команда отладчика «шаг с выходом» в возобновлённой функции действует только до конца этого вызова и не возвращает в функцию, из которой он был сделан.

Стороны runtime возобновляют работу по-разному:

- **Клиент:** delayed callbacks обрабатываются из snapshot callback, срок которых уже наступил в начале текущего прохода main loop. Поэтому `Yield(0)` возобновляется на следующем проходе, после того как loop может обработать сеть и input.
- **Сервер:** delayed callbacks передаются worker pool. Каждая worker job имеет synchronization context, а каждое script execution создаёт вложенный synchronization context. Continuation может возобновиться на другом worker thread.

Context manager не позволяет двум workers одновременно выполнять один suspended AngelScript context. Это защищает сам объект continuation, но не сериализует несвязанные callbacks и не делает состояние проекта thread-safe.

### Правило приостановки

Считайте каждый `Yield` и каждый способный приостановиться helper границей транзакции:

1. Завершите или отмените текущую мутацию до suspension.
2. Не переносите ожидание `Game.Lock` через suspension.
3. После resumption заново получите требуемый entity cover.
4. Заново разрешите или проверьте сущности, которые могли быть уничтожены, detached или reparented.
5. Перед записью повторно прочитайте свойства, коллекции, parent links и другие изменяемые решения.

Идентификаторы часто безопаснее как состояние continuation, чем предположительно валидный snapshot сущности. Разрешение идентификатора после resumption всё равно требует обработки null/destroyed и синхронизации до доступа.

## Серверная синхронизация сущностей

Server callbacks могут выполняться конкурентно. Движок проверяет доступ к авторитетной сущности против `SyncContext` текущего потока; непокрытое чтение или запись является ошибкой контракта, а не безобидной гонкой.

`Game.Sync(...)` является видимой скриптам границей получения cover:

- заменяет текущий entity cover переданными non-null сущностями и определёнными движком auto-widen partners;
- перегрузки принимают одну, две, три сущности или массив;
- перегрузка массива отклоняет null entries;
- каждая перегрузка пропускает сущность, уничтоженную после того, как вызывающий её разрешил, а не отклоняет аргумент, поэтому запрос только из уничтоженных сущностей не оставляет cover;
- следующий `Game.Sync(...)` не расширяет прежний cover, поэтому запрашивайте полный набор для следующей операции;
- `Game.GetHeldSyncEntities()` сообщает владельцев текущего entity cover для диагностики;
- `Game.IsEntityLocked(entity)` проверяет coverage без диагностического сообщения о непокрытом доступе;
- проба принимает удерживаемый handle уничтоженной сущности и сообщает фактический
  cover, включая ещё удерживаемый cover уничтожающего, вместо отказа на аргументе;
- `Game.SyncRelease()` освобождает entity cover и все singleton lock entries текущей script execution scope.

`Game.Sync(...)` несёт `[[Async]]`, поэтому marker распространяется на непосредственных script callers даже тогда, когда получение завершается без suspension AngelScript context.

Вызов, которому приходится ждать блокировку, на время ожидания отдаёт все блокировки текущего потока, в том числе взятые скриптом или кодом движка, который вызвал обработчик. `Game.SyncYield()` делает это всегда. Когда вызов возвращается, блокировки вызвавшего кода снова на месте, но за это время другой поток мог изменить, переместить или уничтожить любую из этих сущностей. После `Game.Sync`, `Game.SyncWiden` и `Game.SyncYield` заново проверяйте все сущности, известные до вызова. Делайте то же после операции, которая запускает обработчики, например после события, записи свойства или перемещения: обработчик мог ждать блокировку или сам изменить мир.

Чтобы записать свойство предмета в инвентаре или контейнере, достаточно cover самого предмета. В двух случаях нужно больше. Возьмите ещё и cover существа, если предмет лежит в слоте, который видят другие игроки, а свойство имеет флаг `PublicSync` или это `Hidden`. Возьмите ещё и cover карты, если предмет лежит на клетке, а свойство имеет флаг `PublicSync` или это `Hidden`, `NoBlock`, `ShootThru`, `IsGag`, `IsTrigger`, `PicMap` либо `MultihexLines`. Без этого cover запись бросает исключение, но новое значение уже записано и сохранено.

`Critter.IsSee`, `Critter.GetVisibilityMode` и `Game.DbHasEntity` не требуют cover своего аргумента.

### Handles реестра и фильтрованные scans криттеров

`Game.GetCritters(CritterFindType.Any)` получает snapshot handles зарегистрированных
криттеров, не читая их mutable properties и не получая entity cover. Возвращённый
handle не разрешает последующее чтение или изменение. Получите полный необходимый
cover, затем повторно проверьте lifetime, membership и используемые операцией
свойства после каждого acquisition, который может приостановиться.

Native export возвращает `vector<refcount_ptr<Critter>>`. Владельцы snapshot
остаются в native call frame до вставки всех результатов в массив backend;
исключение при вставке освобождает оставшихся native-владельцев при раскрутке
стека. Это сохраняет native storage, допуская логическое уничтожение: к началу
acquisition возвращённый handle уже может относиться к уничтоженному криттеру.
Ссылки backend и entity cover вызывающего имеют отдельные сроки жизни.

Та же native-граница владения действует для всех перегрузок, читающих реестр:
`Game.GetMaps`, `Game.GetLocations`, `Game.GetAllItems` и
`Game.GetOnlinePlayers`. Их результаты `vector<refcount_ptr<T>>` удерживают каждую
сущность до вставки в массив backend. Это владение не добавляет entity cover
и не меняет существующих требований доступа у фильтров.

Другие фильтры `Game.GetCritters` и все перегрузки `Game.GetAllNpc` читают mutable
состояние кандидатов. Вызывающий должен заранее покрыть каждого криттера в snapshot
реестра, включая исключённых фильтром принадлежности игроку или prototype кандидатов.
Отсутствие cover вызывает обычное script exception до защищённого native property
read; scan не получает отсутствующий lock. Для выборочной работы начните с `Any`,
явно получите cover нужных сущностей и фильтруйте только при удержании необходимого
им cover.

### Cover нативного входа

Каждое серверное выполнение скрипта в любом backend входит через `ServerEngine::RunScriptContext()` и получает собственный вложенный `SyncContext`; event, setter или remote-call dispatcher не создаёт ещё одну script scope вокруг handler. Native entry points могут установить начальный cover внутри активного context до dispatch.

Для входящего server remote call `Process_RemoteCall()` синхронизирует аргумент `Player` непосредственно перед вызовом script handler. Entity widening включает контролируемого игроком `Critter` и обратную связь critter-to-player, поэтому handler может читать эту связанную пару без дополнительного `Game.Sync(...)`. Независимо разрешённые сущности всё ещё требуют явного полного cover. Последующий `Game.Sync(...)` заменяет entry cover, поэтому снова включите player или controlled critter, если они нужны следующей операции.

### Повторное подключение существующего игрока

`Game.LoginPlayerToExistentRecord(unloginedPlayer, playerId)` сохраняет текущий cover вызывающего. При live reconnect вызывающий должен заранее получить полный граф:

- входящий unlogined `Player`;
- существующий live `Player`;
- его controlled `Critter`, если он есть;
- текущие `Map` и `Location`, если critter находится на карте;
- каждого участника текущей группы вне карты, если critter находится вне карты.

Auto-widen пары Player/Critter не покрывает parent map существа или parent location карты. Аналогично, cover лидера группы не покрывает остальных участников группы вне карты. Полный граф нужен, потому что reconnect вызывает `OnPlayerLogin` и отправляет initial information существа без сужения caller cover; initial info локальной карты читает map/location, а initial info вне карты сериализует участников группы.

Типичный проектный поток сначала разрешает необязательного live player через `Game.GetPlayer(playerId)`, синхронизирует входящего и live players, обнаруживает covered controlled critter, затем получает и повторно проверяет map/location или global-group graph. Каждый последующий `Game.Sync(...)` заменяет предыдущий набор, поэтому все требуемые сущности должны присутствовать в финальном запросе. Helper и каждый прямой caller должны иметь `[[Async]]`.

Вход в offline stored record не имеет существующего runtime player. Он начинается с покрытым unlogined player и строит восстановленный character graph через обычный проектный bootstrap `OnPlayerLogin`.

### Перемещение существа на другую карту

`Critter.TransferToMap(...)` проверяет cover всего, чего касается перемещение: самого существа, его текущей карты, карты назначения и, если назначение - другая карта, location карты назначения (`MapManager::Transfer`). Для перехода между картами `Game.Sync({critter, source, dest})` недостаточно: location нужно захватить после этого вызовом `Game.SyncWiden({dest.GetLocation()})`, потому что location карты доступна для чтения только пока эта карта покрыта. Без этого вызов завершается ошибкой `Entity access without sync`.

Callback триггера статического предмета выполняется синхронно внутри шага ходьбы существа, где покрыты существо и карта, по которой оно идёт, но не location назначения. Не вызывайте `TransferToMap` из самого триггера: запустите из него `[[Async]]` time event существа и выполните перемещение в нём под cover, собранным как описано выше.

До перемещения существа вызываются события ухода, а после него события входа. Если обработчик уничтожил или выгрузил существо, вызов завершается без исключения, поэтому проверьте существо, прежде чем продолжить. Перевести существо ещё раз обработчик не может: до конца вызова `Critter.MapTransfersLocked` равно true, и новый перевод бросает исключение. Запустите time event и выполните перевод в нём.

### `Game.Lock` является отдельным механизмом

`Game.Lock()` получает глобальный singleton lock `Game` в отдельном recursive bucket. Сопоставляйте его с `Game.Unlock()` и держите critical section короткой. `Game.Unlock()` не меняет entity cover.

Эта блокировка защищает сущности, которые держит сам `Game`. Берите её до того, как скрипт создаёт, перебирает, читает, меняет или уничтожает их; без неё вызов бросает `Game data access without the Game lock`. Для свойства `Game` блокировка в скрипте не нужна: движок берёт её вокруг каждого чтения и каждой записи. Возьмите её, если несколько свойств должны быть согласованы.

Не вызывайте `Game.Sync(...)`, пока удерживается `Game.Lock()`. Движок отклоняет такой порядок, предотвращая цикл singleton/entity lock. `Game.SyncRelease()` опустошает оба bucket, включая несбалансированные recursive singleton entries, но это поведение teardown является защитной границей, а не рекомендуемой заменой парным `Lock`/`Unlock`.

### Cover не переживает приостановку

`ServerEngine::RunScriptContext()` создаёт вложенный `ScopedSyncContext` вокруг каждого вызова `ctx->Execute()`. Destructor scope освобождает все entity и singleton locks при возврате `ctx->Execute()`, включая возврат из-за `Yield`. Resumption снова вызывает `ctx->Execute()` под новым вложенным context.

Поэтому следующее рассуждение неверно:

```text
Game.Sync(entity) -> read state -> Yield(...) -> write using the old cover and decision
```

Правильная форма:

```text
resolve entity -> Game.Sync(entity) -> read/mutate -> Yield(...)
resolve or revalidate entity -> Game.Sync(entity) -> re-read -> decide/mutate
```

### Нативное удержание покрытых сущностей

Перед обычным серверным script export вызывающий код покрывает все существующие
сущности, доступные нативному графу вызовов: map/location, holder, управляемого
персонажа и зависимости группы. `ValidateEntityAccess` проверяет этот набор;
`EnsureEntitySynced` идемпотентно удерживает собственный lock уже покрытой сущности.
Повторные вызовы, циклы, catch-обработчики и рекурсия не ограничены числом вызовов.

Удержание добавляет собственный lock, lock auto-widen partner и необходимые ancestor marks одной
атомарной транзакцией state mutex в порядке адресов. Покрытие вызывающего кода
не освобождается и не захватывается заново; ожидания на entity lock нет.
Временное окно acquire/release повторяет весь набор через `BackoffBeforeSyncRetry`,
не удерживая частичный набор между попытками. Текущая реализация ограничивает
попытки через `MAX_SYNC_RETRIES`; исчерпание выбрасывает `EntitySyncException`,
сохраняя покрытие вызывающего кода. Ни описание одной попытки, ни безусловное
обещание отсутствия отказа не описывают эту реализацию.

Обычное удержание не обнаруживает и не захватывает пропущенную существующую
зависимость. Новые parentless-сущности используют отдельный приватный trusted
capture до публикации; он не разрешает обнаружение существующих зависимостей.
Нативный callee не исправляет пропущенное покрытие через `SyncEntity` /
`SyncEntities`. Явные script primitives `Game.Sync`, `Game.SyncRelease`, `Game.Lock`
и `Game.Unlock` — исключения, поскольку синхронизация является их видимым
назначением. Зрителей уничтожаемой карты движок блокирует сам, поэтому вызывающий код
их не покрывает. `Server.SingleThreadedLogic` обходит модель покрытия на единственном
logic worker. Контракт общий для backends, а не проектный workaround или правило
только для AngelScript. `BuildTools/native_safety_audit.py sync-scope` сообщает о
script export, native call graph которого восстанавливает недостающее покрытие
через `SyncEntity` / `SyncEntities` или другое запрещённое получение, для движка
и для native-каталогов проекта; см.
[Аудит покрытия сущностей, блокировок и безопасности исключений в игровом проекте](../project/native-safety-audits.md).

## Владение изменяемым состоянием

Выбирайте самого узкого владельца, lifetime которого соответствует состоянию:

| Состояние | Предпочтительный владелец |
|---|---|
| На сущность, persistent или replicated | Объявленное property сущности с правильными persistence/sync flags. |
| На сущность, только runtime | Неперсистентное property сущности или component движка/проекта, которым владеет сущность. |
| На экземпляр движка | Manager или component, доступный через `ServerEngine`, `ClientEngine` или другого явного владельца. |
| Неизменяемые данные модуля | `const` global, инициализированный напрямую или через `Game.SetConstGlobalVar` во время module init. |
| Короткое состояние continuation | Local values в функции `[[Async]]` с повторной проверкой изменяемых данных мира после suspension. |

Избегайте изменяемых script-global dictionaries с ключом entity id для обычного состояния сущности. Они отделяют данные от lifetime, могут утекать при повторном использовании id или между тестами, требуют независимой очистки и становятся общей concurrency boundary. Если состояние принадлежит сущности, хранение на ней оставляет явными правила synchronization, destruction, persistence и replication.

Разрешённый namespace mutable globals является escape hatch для прошедшей review подсистемы, а не архитектурой по умолчанию. Его владелец должен определить synchronization, reset behavior, изоляцию экземпляров и shutdown cleanup.

## Эквиваленты Managed C#

Managed C# входит в те же независимые от backend контракты `ScriptSystem`, сущностей, properties, events, remote calls и синхронизации, но выражает lifecycle средствами C# и `Task`:

- `[ModuleInit(priority)]` отмечает static parameterless method с возвратом `void` или `Task`. `ScriptSystem::InitModules()` по-прежнему упорядочивает инициализаторы по возрастанию priority; возвращённый task ожидается внутри synchronization context backend до перехода к следующей инициализации.
- Event-, timer-, remote-call-, property- и другие dispatch handlers используют managed attributes из `CoreScripts/Attributes.cs`. Метод с dispatcher-owned attribute входит через свой dispatcher, а не вызывается напрямую только потому, что C# позволяет назвать его.
- `async void` запрещён. Awaitable handlers и named calls возвращают `Task`; используйте `Task<T>` только когда caller contract потребляет результат. Возвращаемое значение inbound remote call игнорируется wire даже для awaitable managed handler.
- `ScriptTask.Delay(milliseconds)` (или `Delay(timespan)`) планирует continuation в `ScriptSynchronizationContext` backend. У каждого backend своя очередь, которую прокачивают кадры движка. Работа, перенесённая в `ThreadPool` или продолженная через `ConfigureAwait(false)`, находится вне этого context и не должна вызывать Engine API.
- Server cover объявляется и проверяется через `[RequiresCover]`, `[ProvidesCover]`, `[PreservesCover]` и `CoverReach`. Roslyn-диагностики `FOSYNC001`–`FOSYNC005` и `FOSYNC009`–`FOSYNC011` находят неверные targets, пропущенное распространение, entry declarations, probe вместо захвата cover, покрытые collections и cover, не подтверждённый заново после `await`; `FOSYNC006` и `FOSYNC007` выведены из употребления, потому что область lock — ref struct, и компилятор запрещает удерживать её через `await`.
- Cover обычно не переживает `await`. Сохраняйте его только через явный `[PreservesCover]` contract поддерживаемой операции; иначе после resumption заново разрешите mutable state и получите полный cover.
- Named invocation требует `[CallableByName]`. Allowlist административных и внутренних named calls — разные границы; не расширяйте одну ради другой.
- Delegates, сохраняемые после вызова, являются GC roots managed backend. Для отписки timer нужна та же identity delegate. Обёртки native objects с подсчётом ссылок автоматически получают или принимают lease на generated-границе. Сохраняйте обёртку между вызовами и используйте `using` / `Dispose()` для детерминированного освобождения; `__AddRef` / `__Release` — закрытые детали реализации, а не script-вызовы управления владением.

Полные детали generated project, marshalling значений, runtime isolation, packaging, платформ и миграции находятся в [Скриптах Managed C#](managed-csharp.md). Этот раздел является lifecycle crosswalk, а не вторым конкурирующим руководством C#.

## Эквиваленты Native C++

Нативные модули входят в те же контракты через сгенерированный модуль `NativeApi`:

- `<Stem>Init(NativeApi::ModuleContext&)` выполняется, пока библиотека инициализируется, до инициализаторов модулей движка. `ModuleContext::AddInitFunc(name, priority, fn)` добавляет работу к этим инициализаторам по тому же возрастанию приоритета.
- Место атрибутов занимают вызовы регистрации: `Subscribe` для событий, `Bind_<Name>` для remote calls, `SetPropertyGetter` и родственные методы для свойств, `MakeScriptFunc` для callback, который передаётся в API движка, например в time event.
- Callback не может приостановиться. Работу, которую нужно продолжить позже, запускают как time event; там она заново разрешает сущности и получает cover.
- Каждый callback входит через `RunScriptContext()` с собственным вложенным synchronization context. Cover нативного кода не доказывает ни один анализатор, поэтому единственная защита — проверка доступа во время выполнения.
- Обёртка сущности удерживает объект в памяти, но не сохраняет его живым в игре. Проверяйте `IsDestroyed()` после любого вызова, который может уничтожить сущность, и не храните обёртки в статических переменных.
- Состояние принадлежит `ModuleContext::GetModuleState<T>()`: по одному объекту на движок.

Полный контракт описывает руководство [Нативные скрипты C++](native-cpp.md).

## Уничтожение и завершение

Уничтожение сущности и shutdown runtime связаны, но различаются:

- `Entity::MarkAsDestroyed()` очищает callbacks сущности и записи time event.
- Server entity managers отменяют dispatcher jobs до окончательного уничтожения.
- Client и server shutdown очищают global events/time events и по порядку освобождают owned runtime entities. Server teardown сохраняет постоянные документы custom entities и свойства ID держателей; явное игровое уничтожение остаётся отдельной удаляющей операцией.
- `AngelScriptBackend` уничтожает context manager, затем вызывает `asIScriptEngine::ShutDownAndRelease()`, пока modules, types, behaviours и backend links ещё доступны. Исправленный shutdown AngelScript вызывает exits модулей, освобождает globals, выполняет полные проходы garbage collection до опустошения или стабилизации live set, удаляет modules, повторяет collection и сообщает о неосвобождаемых survivors до сброса backend links.
- `ManagedScriptBackend` прекращает приём работы, в порядке владельца опустошает или отклоняет ожидающие scheduler entries, освобождает managed handles и свой backend load scope, оставляя shutdown общего Mono runtime владельцу `ManagedRuntime`. Backend assemblies изолированы `ManagedLoadContextHost`; не используйте process-global static state вместо владельца экземпляра движка.
- `NativeScriptBackend` вызывает точку завершения своей библиотеки, которая освобождает состояние модулей и захваченные ссылки этого движка. Сама библиотека остаётся загруженной до выхода из процесса.

Пока сервер работает, AngelScript ищет циклический мусор только в одном месте. Поиск читает то, что может менять любой скрипт, поэтому задание синхронизации сервера на это время приостанавливает рабочие потоки. Оно делает это, когда сборщик следит за вдвое большим числом объектов, чем после прошлого поиска, но не раньше чем их наберётся 1000, или когда скрипт вызвал `RunScriptGC()`; этот вызов возвращается до поиска. Объекты без циклов ничего не ждут: они заканчиваются вместе со своим последним handle. На клиенте и во время запуска библиотека ищет мусор в конце скриптовых вызовов.

Условие остановки garbage collection — **опустошение или стабилизация**, а не обязательное опустошение. Стабильный live set может содержать неосвобождаемых survivors; shutdown сообщает о них для диагностики и продолжает упорядоченный teardown.

Эти пункты не задают единый полный порядок, объединяющий очистку client/server entities с внутренними стадиями modules и garbage collection backend. Следуйте каждой принадлежащей владельцу последовательности shutdown независимо, пока runtime source не задаёт межвладельческую границу порядка.

Не используйте `Game.OnFinish` только для повторения этих действий владельцев. Используйте его для функционального project teardown: сброса project service, завершения external session или отмены работы, которая принадлежит внешнему относительно обычного entity lifetime владельцу.

Script expression temporaries, возвращаемые object handles, delegates, arrays и dictionaries принадлежат runtime согласно зарегистрированным behaviours AngelScript. Unsafe-reference expressions могут отложить очистку receiver и arguments до безопасной точки выражения; native/script call bridges удерживают скопированный результат и освобождают заменённые объекты и объекты exception path. Проектные скрипты не должны добавлять ручные reference-count или shutdown registries для компенсации этих деталей. Сохранившийся object graph указывает на отсутствующий owner release или GC-enumeration contract в типе-владельце.

`ScriptFunc` записывает handle результата в собственный nullable slot отдельно от нормализованных аргументов. `GetResult()` восстанавливает объявленный тип, создавая non-nullable pointer при чтении. Результат — borrow без cover. AngelScript удерживает cached reference до замены/cleanup через тот же slot; move переносит cleanup. Managed wrappers сохраняют прежний lifetime без дополнительной native-ссылки.

Suspended continuation может пережить gameplay assumptions, при которых началась. После resumption destroyed handle следует считать невалидным, даже если local variable остаётся non-null на уровне языка скриптов; обычная защита entity access должна отклонить destroyed access. Когда destruction является нормальным исходом, предпочитайте явное разрешение и nullable narrowing.

Существо игрока переживает свою карту: при её уничтожении оно переводится с карты. Пока это существо переводится или обновляет видимость (`Critter.MapTransfersLocked`), сдвинуть его нельзя, поэтому `Game.DestroyMap`, `Game.DestroyLocation` и `Map.Regenerate` бросают исключение до любых изменений. В обработчике вроде `OnMapCritterIn` запустите time event и уничтожьте карту в нём.

`Game.MoveItem` бросает исключение до любых изменений, если предмет или его новый держатель уничтожается. Во время перемещения выполняются обработчики, и они могут уничтожить предмет или нового держателя либо поместить предмет в другое место. Тогда вызов возвращает null, но если это сделал обработчик события `Game.OnCritterItemMoved` о поступлении предмета к новому существу, вызов бросает исключение. Если новый держатель уничтожен раньше, чем предмет к нему попал, предмет остаётся без держателя: переместите его в другое место или уничтожьте. Вызов, создающий предмет, бросает `Item destroyed during init`, если обработчик уничтожил предмет в событиях его инициализации.

### На клиенте уничтожение происходит между вызовами скриптов

На клиенте сущность, доступная скрипту, никогда не уничтожается во время выполнения скриптового вызова. Сетевые сообщения, загрузка и выгрузка карт, завершённые виды на карте, отключение и shutdown уничтожают сущности только в фазах движка главного цикла, между вызовами скриптов. Клиентский script API, удаляющий сущность, сразу отсоединяет её и передаёт уничтожение в `ClientEngine::DeferTeardown`; `ClientEngine::ProcessDeferredTeardown` выполняет его в начале следующего кадра клиента или маппера и при shutdown:

- `Critter.MoveItemLocally(..., CritterItemSlot.Outside)` убирает предмет из инвентаря с `Ownership = Nowhere` и уничтожает его в этом проходе;
- `Map.UnloadRuntimeStaticItems` сразу освобождает id и убирает их виды с карты в этом проходе;
- `Game.Disconnect` закрывает транспорт и разбирает сессию в этом проходе, поэтому `Game.IsConnected()` до него остаётся true, а `OnDisconnected` срабатывает там же.

Отсюда следуют правила для кода, выполняемого внутри скриптового вызова: тел скриптов, обработчиков событий, property callbacks и вызывающего их нативного клиентского кода.

- Не проверяйте `IsDestroyed` у сущности, полученной ранее в том же вызове или переданной в callback: сущность, живая в момент обращения к ней, не может стать уничтоженной до возврата из вызова.
- Перепроверяйте то, что скрипты ещё могут изменить: принадлежность инвентарю и карте, владельца, слоты и другие свойства. Нативный клиентский код, продолжающий работу после script callback, перепроверяет принадлежность, а не уничтожение, как это делает `CritterView::ApplyAuthoritativeItemSlotMove`.
- Граница времени жизни — кадр. `Yield`, `await`, time events, delayed callbacks и сущности, хранимые между кадрами в полях, статиках или кешах, по-прежнему требуют обработки уничтоженного handle.
- Движок может вызвать property callback для сущности, которую он уже разбирает. Такая сущность сообщает `IsDestroying`, другие сущности того же разбора могут быть уже уничтожены, и callback, которому нельзя действовать при разборе, проверяет это.
- Редактирующий API Mapper, например `Game.DeleteEntity` и `Game.UnloadMap`, уничтожает синхронно. Скрипты Mapper после этих вызовов перепроверяют удерживаемые сущности. Клиентский код отображения, общий с Mapper, уничтожение не проверяет, поэтому не удаляйте существо и не выгружайте его карту изнутри callback анимации или поиска пути этого существа или карты: сделайте это после возврата из callback.

Новый клиентский script API, удаляющий сущности, следует тому же контракту: синхронно отсоединяет и уничтожает через `DeferTeardown`.

## Рекомендуемый процесс

При добавлении или изменении callback:

1. Определите API-владельца и примените требуемый callback attribute.
2. Добавьте `[[Async]]` ко всей прямой цепочке вызовов, если она достигает `Yield`, `Game.Sync` или другой async-marked функции.
3. Перечислите все авторитетные сущности, которые читаются или изменяются между точками suspension.
4. Получите один полный cover для операции и не удерживайте `Game.Lock` во время его получения.
5. Разместите mutable state на владельце его lifecycle; документируйте любое исключение mutable-global.
6. После suspension или re-entry повторно проверяйте состояние и получайте cover.
7. Добавьте узкий script/compiler/runtime test и выполните script bake подключающего проекта.

## Маршруты проверки

Выбирайте самый узкий gate, доказывающий изменённый контракт:

| Изменение | Минимальная проверка |
|---|---|
| Callback attribute или правило прямого вызова AngelScript | `Test_AngelScriptAttributes` и project `CompileAngelScript`/bake. |
| Managed callback, named call или async signature | `Test_ManagedScriptBaker`, managed core tests и project `CompileManagedScripts`/bake. |
| Callback, привязка или состояние нативного модуля | `Test_NativeScripting`, bake модулей проекта и запуск каждой затронутой роли. |
| Политика mutable global/static | `Test_AngelScriptBaker` для AngelScript; managed owner/isolation tests и project compile для C#. |
| `Yield` / `ScriptTask.Delay` или планирование context | Затронутый AngelScript context test или managed async/callback-context tests плюс затронутый client/server runtime test. |
| Server cover, singleton lock или access validation | `Test_EntitySync`, затронутые script-method/entity tests и runtime-путь проекта. |
| Cover входящего server remote call | Server runtime/remote-call tests и handler, читающий controlled critter вызывающего. |
| Миграция persisted critter preload | `Test_EntityLifecycle`, migration и bake tests подключающего проекта. |
| Authoring или runtime resolution `InitScript` | `Test_AngelScriptServerMapOperations`, специализированные baker tests и bake подключающего проекта. |
| Lifetime callback/time event сущности | Entity/time-event tests и smoke path destruction либо shutdown. |
| Отложенный клиентский teardown или клиентский script API, удаляющий сущности | Случаи deferred teardown, slot move, runtime static unload и requested disconnect в `Test_ClientEntityLifetime` и embedded-client путь проекта. |
| Lifetime script object или shutdown GC | AngelScript: `Test_AngelScriptCall` и engine shutdown smoke; Managed: callback-GC/load-context tests и managed runtime shutdown smoke. |
| Только поведение проектного скрипта | Bake подключающего проекта и самый узкий gameplay/scene test. |

Для всех изменений документации движка также выполняйте standalone gate из [регламента сопровождения документации](../../contributing/documentation/).

## Контрольный список review

- Callback входит через принадлежащий ему API, а не вызывается напрямую.
- Каждый async caller имеет `[[Async]]`.
- Каждый managed async entry возвращает `Task` (никогда не `async void`), остаётся в synchronization context backend при вызове Engine API и заново устанавливает cover после `await`, если операция явно его не сохраняет.
- Ни entity cover, ни snapshot состояния не считаются сохранившимися после `Yield`.
- `Game.Lock` сбалансирован и освобождён до `Game.Sync`.
- Один вызов `Game.Sync` называет полный набор сущностей следующей операции.
- Preload migration изменяет только поддерживаемое на этой фазе состояние восстановленного существа.
- Mutable state находится на явном владельце lifecycle.
- Destruction cleanup не дублируется в project-global registry без функциональной причины.
- Таймер, который должен пережить перезагрузку, хранит срок окончания в сохраняемом свойстве и перезапускается на пути восстановления.
- Клиентский script API, удаляющий сущности, откладывает уничтожение через `DeferTeardown`, а клиентский код не перепроверяет уничтожение в пределах одного скриптового вызова.
- Выбранный тест выполняет настоящую границу compile, scheduling, synchronization или teardown.
