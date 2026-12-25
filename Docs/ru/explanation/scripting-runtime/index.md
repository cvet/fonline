---
layout: default
title: Скриптовый runtime
locale: ru
document_id: scripting-runtime
permalink: /Docs/ru/explanation/scripting-runtime/
---

# Скриптовый runtime

<!-- docs-translation: {"document_id":"scripting-runtime","locale":"ru","source_path":"Docs/en/explanation/scripting-runtime/index.md","source_sha256":"5cfd04c2b19f469bb0ac9737f38f2225c41145acd1466b75c8a2b61c6460d151"} -->
> Документация движка. Эта страница описывает переиспользуемое поведение скриптового runtime в `Source/Common/ScriptSystem.*` и `Source/Scripting/`; конкретные игровые скрипты, квесты, правила и политика контента принадлежат подключающему проекту.

## Назначение

Скриптовый слой является контрактом между C++ runtime движка и поведением, созданным авторами игры. Он предоставляет скриптам сущности движка, глобальные сервисы, события, remote calls, value types, коллекции, reflection helpers и helpers инструментов/frontend, при этом владение C++, метаданные, nullability, персистентность, сеть и валидация остаются в движке.

Читайте эту страницу вместе со следующими материалами:

- [Скрипты Managed C#](../../how-to/scripting/managed-csharp.md) — полный контракт managed-authoring, generated project, async, синхронизации, runtime, packaging, платформ, диагностики и миграции.
- [Стиль AngelScript и рефакторинг](../../how-to/scripting/style-and-refactoring.md) — построение модуля, layout исходного кода, поведение formatter, дисциплина сгенерированных файлов, пакеты рефакторинга и validation gates.
- [GeneratedApiAndMetadata.md](../../reference/metadata/index.md) — сгенерированные метаданные, аннотации `///@` и результат codegen.
- [Жизненный цикл и конкурентность скриптов](../../how-to/scripting/lifecycle-and-concurrency.md) — инициализация модулей, владение callback, `[[Async]]`, `Yield`, серверные synchronization cover, владение изменяемым состоянием и правила завершения.
- [Удалённые вызовы](../../reference/scripting/remote-calls.md) — грамматика, направление, обработчики, авторитетность, генерация проектного каталога и проверка remote calls.
- [Nullability.md](../../../Nullability.md) — контракты `T?` в скриптах и `ptr<T>`·`nptr<T>` в нативном коде на границе script/native.
- [Модель сущностей](../entity-and-property-model/) — сущности, прототипы, свойства и holder, доступные скриптам.
- [Серверный runtime](../runtime/server.md) и [клиентский runtime](../runtime/client.md) — runtime events и владение script callback.
- [Инструменты Mapper](../../how-to/tools/mapper.md) для специфичных скриптовых помощников Mapper.
- [Карта методов скриптового API](../../reference/script-api/method-ownership.md) — карта файлов нативных script methods.
- [Текст и локализация](../../how-to/content/text-and-localization.md) — `TextPackKey`, `LanguageName`, `Game.GetText`, переключение языка и граница проектного lexem formatting.

## Проверенные пути исходного кода

- `Source/Common/ScriptSystem.h`
- `Source/Common/ScriptSystem.cpp`
- `Source/Scripting/AngelScript/AngelScriptScripting.h`
- `Source/Scripting/AngelScript/AngelScriptScripting.cpp`
- `Source/Scripting/AngelScript/AngelScriptBackend.h`
- `Source/Scripting/AngelScript/AngelScriptBackend.cpp`
- `Source/Scripting/AngelScript/AngelScriptAttributes.cpp`
- `Source/Scripting/AngelScript/AngelScriptCall.cpp`
- `Source/Scripting/AngelScript/AngelScriptEntity.cpp`
- `Source/Scripting/AngelScript/AngelScriptGlobals.cpp`
- `Source/Scripting/AngelScript/AngelScriptRemoteCalls.cpp`
- `Source/Scripting/AngelScript/AngelScriptReflection.cpp`
- `ThirdParty/AngelScript/sdk/angelscript/source/as_compiler.cpp`
- `Source/Scripting/*ScriptMethods.cpp`
- `Source/Scripting/Managed/CoreScripts/*.cs`
- `Source/Scripting/Managed/ManagedScripting.*`
- `Source/Scripting/Managed/ManagedScriptBackend.*`
- `Source/Scripting/Managed/ManagedInteropAbi.*`
- `Source/Scripting/Managed/ManagedRuntime.*`
- `Source/Scripting/Managed/ManagedHost/ManagedLoadContextHost.cs`
- `Source/Tools/ManagedScriptBaker.*`
- `Source/Scripting/Native/Sdk/NativeScriptAbi.h`
- `Source/Scripting/Native/Sdk/NativeScriptSdk.h`
- `Source/Scripting/Native/NativeScriptManifest.*`
- `Source/Scripting/Native/NativeScriptHost.*`
- `Source/Scripting/Native/NativeScriptValues.*`
- `Source/Scripting/Native/NativeScriptBackend.*`
- `Source/Scripting/Native/NativeScripting.*`
- `Source/Tools/NativeScriptBaker.*`
- `BuildTools/cmake/stages/ScriptsAndBaking.cmake`
- `Source/Tests/Test_AngelScriptAttributes.cpp`
- `Source/Tests/Test_AngelScriptBaker.cpp`
- `Source/Tests/Test_AngelScriptBytecode.cpp`
- `Source/Tests/Test_AngelScriptCall.cpp`
- `Source/Tests/Test_ManagedScriptBaker.cpp`
- `Source/Tests/Test_ManagedScriptRuntime.cpp`
- `Source/Tests/Test_NativeScripting.cpp`
- `Source/Tests/Test_ClientDataValidation.cpp`
- `Source/Tests/Test_AngelScriptCommonScriptMethods.cpp`
- `Source/Tests/Test_EntityLifecycle.cpp`
- `Source/Tests/Test_AngelScriptEntityLifecycle.cpp`
- `Source/Tests/Test_EntitySync.cpp`
- `Source/Tests/Test_MetadataBaker.cpp`
- `Source/Tests/Test_NetBuffer.cpp`
- `Source/Tests/Test_AngelScriptBuiltins.cpp`
- `Source/Tests/Test_AngelScriptEntityOps.cpp`
- `Source/Tests/Test_AngelScriptServerScriptMethods.cpp`

## Карта слоёв

Скриптовая подсистема состоит из четырёх слоёв:

1. **Общий runtime facade** — `Source/Common/ScriptSystem.h` и `.cpp` определяют независимые от backend `ScriptSystem`, `ScriptFuncDesc`, `ScriptFunc`, `FuncCallData`, `DataAccessor`, адаптеры нативных вызовов, init functions, loop callbacks и карты типов.
2. **Реализации backend** — `Source/Scripting/AngelScript/` предоставляет compiler/runtime AngelScript, а `Source/Scripting/Managed/` — bridge Managed C# на встроенном Mono. `Source/Scripting/Native/` реализует опциональный backend на модулях C++20. У каждого backend свой build gate и индекс; несколько backend могут работать вместе.
3. **Видимые скриптам нативные методы** — файлы `Source/Scripting/*ScriptMethods.cpp` содержат функции `///@ ExportMethod`, сгруппированные по стороне runtime и типу receiver. Codegen читает эти аннотации и создаёт descriptors и wrappers методов.
4. **Core library и игровые скрипты** — `Source/Scripting/Managed/CoreScripts/*.cs` предоставляет переиспользуемую managed bridge library. Высокоуровневые gameplay-, GUI- и другие проектные библиотеки принадлежат подключающему проекту для обоих языков; Engine больше не содержит AngelScript `CoreScripts`. Проекты выбирают `.cs` и/или `.fos` через конфигурацию и baking скриптов/ресурсов.

Движок владеет переиспользуемым bridge. Подключающий проект владеет игровыми скриптами и выбирает включённые возможности через конфигурацию проекта, build presets и входы `.fomain`.

## `ScriptSystem`: независимая от backend диспетчеризация

`ScriptSystem` — C++ facade runtime, который используют клиент, сервер, Mapper, тесты и инструменты со скриптами. Основные обязанности:

- регистрация одного или нескольких `ScriptSystemBackend` через `RegisterBackend()`;
- сопоставление C++-типов с descriptors метаданных через `MapScriptTypes()` и `MapEngineType()` / `MapEngineDictType()`;
- инициализация модулей через `InitModules()`;
- поиск и вызов глобальных функций через `FindFunc()`, `CheckFunc()`, `CallFunc()` и `CallAdminFunc()`;
- хранение полученных от backend записей `ScriptFuncDesc` через `AddGlobalScriptFunc()`;
- запуск зарегистрированных init functions и loop callbacks через `AddInitFunc()`, `AddLoopCallback()` и `ProcessScriptEvents()`.

`ScriptFunc<TRet, Args...>` нормализует нативные аргументы в `FuncCallData` и перехватывает script exceptions, чтобы вызывающий мог продолжить работу после ошибки callback. Состояние очистки результата хранится только для возвращаемых типов, отличных от `void`; у void callback нет return storage, которое требовалось бы освобождать при перемещении или уничтожении отложенного callback во время teardown сущности. `NativeDataProvider` и `NativeDataCaller` адаптируют к общему представлению вызова C++-массивы, словари, сущности, callbacks, value types и mutable references.

На этой границе также вставляются сгенерированные проверки nullability. `NativeDataProvider::CheckArgNotNull()` и `CheckReturnNotNull()` вызываются созданными codegen lambda `MethodDesc::Call`, а не только AngelScript-адаптером. Полный контракт описан в [Nullability.md](../../../Nullability.md).

Общие native-методы скриптов проверяют важную целочисленную арифметику до использования результата. `Game.DivRem` проверяет частное до вычисления или записи остатка: нулевой делитель даёт native `DivisionByZeroException`, а знаковое `min / -1` — native `OverflowException`. `Game.RotateDirAngle` вычисляет угол в 32 битах, чтобы корректно нормализовать весь диапазон знакового 16-битного шага. Целочисленные смещения мыши, точки привязки спрайтов, отрицательные размеры текста, границы 2D-персонажа и offscreen-прямоугольники используют проверяемую арифметику. Проверки offscreen-прямоугольника выполняются до извлечения активной поверхности: при арифметической ошибке она остаётся доступной для следующего корректного вывода. Каждый backend сохраняет обычный путь сообщения об исключениях native-кода.

## Путь AngelScript runtime

`InitAngelScriptScripting()` в `Source/Scripting/AngelScript/AngelScriptScripting.cpp` подготавливает AngelScript runtime, создаёт `AngelScriptBackend`, регистрирует его в `ScriptSystemBackend::ANGELSCRIPT_BACKEND_INDEX` и загружает бинарные скрипты из ресурсов.

`CompileAngelScript()` является compiler-side entry point для инструментов и тестов. Он создаёт автономный `ScriptSystem`, регистрирует метаданные, компилирует текстовые script files и возвращает bytecode.

`AngelScriptBackend` владеет конкретным экземпляром движка и жизненным циклом модулей:

- `RegisterMetadata()` привязывает метаданные движка и регистрирует типы C++ и script-visible.
- `BindRequiredStuff()` регистрирует массивы, словари, строки, математические и value types, globals, entity wrappers, remote callers, reflection helpers и helpers backend.
- `CompileTextScripts()` препроцессит исходный код, добавляет script sections в модуль, разрешает includes, собирает модуль и сериализует bytecode.
- `LoadBinaryScripts()` загружает скомпилированный bytecode из ресурсов во время выполнения.
- `SetMessageCallback()` / `SendMessage()` направляют диагностику compiler/runtime вызывающему. Диагностические позиции AngelScript сохраняют исходную строку скрипта, но форматируют только имя файла без полного пути, поэтому журналы стабильны между локальной и CI workspace.
- cleanup и post-cleanup callbacks освобождают ресурсы backend в контролируемом порядке.

Таким образом, AngelScript используется в двух режимах: tooling mode во время компиляции и runtime mode. Одинаковый код метаданных и регистрации типов должен оставаться совместимым с обоими.

Диагностика превышений времени использует `AngelScript.OverrunReportTime` как независимый порог для двух измерений. `Script execution overrun` сообщает wall time за вычетом накопленного ожидания entity-lock в серверном контексте синхронизации, а `Script lock wait overrun` — саму составляющую contention. Оба сообщения содержат длительности исполнения, ожидания блокировок и полного wall time, поэтому вычислительно тяжёлая и ожидающая функции остаются раздельно искомыми и не теряют общую картину задержки. Не-серверные движки возвращают нулевое ожидание блокировок. Значение ноль по-прежнему отключает обе диагностики, а подключённый отладчик по-прежнему их подавляет.

Managed entries используют соответствующий порог `ManagedScript.OverrunReportTime` и те же две формы сообщений. Оба backend подавляют эту диагностику, пока `BaseEngine::IsStartingUp()` возвращает true. Каждый Engine изначально находится в этом состоянии и ровно один раз вызывает `FinishStartingUp()`, когда начинает обслуживание: server — в конце `InitDoneJob`, client — в конце конструктора `ClientEngine`, а Mapper — в конце конструктора `MapperEngine`, поскольку продолжает инициализацию после общего client constructor. Setter и переход обратно в start-up отсутствуют; повторное завершение означает дублированный start path и бросает exception. Поэтому одноразовая загрузка shader, font, GUI, model и подобных ресурсов во время construction не выдаётся за responsiveness failure до того, как кто-либо вообще может ждать frame.

Если во время managed entry сборщик Mono останавливал потоки скриптов, в строки добавляется `, gc pause: <длительность>`, а сводка несёт самую долгую такую паузу. Значение охватывает сборки, завершившиеся во время entry на любом потоке. Оно входит в полное время, а не добавляется к нему, и учитывает сборку во время ожидания entity-lock, поэтому пауза может превышать время исполнения.

Первое превышение entry записывается сразу. Его повторы подсчитываются и попадают в лог одной строкой `Script overrun repeats: <entry> (repeats: <n> in <window>, execution overruns: <n>, lock wait overruns: <n>, execution: <max>, lock wait: <max>, total: <max>)`, когда закрывается их окно; окно начинается с одной минуты и удваивается после каждой сводки entry, которое продолжает превышать порог, до пятнадцати минут, а окно без повторов возвращает entry к немедленной записи. Сводка несёт максимумы учтённых повторов, поэтому строки вокруг entry, превышающего порог в каждом кадре, остаются читаемыми.

Журнал отслеживает до 256 разных обработчиков на экземпляр движка. Каждую минуту он освобождает места обработчиков без ожидающих записи повторов. Пока таблица заполнена, превышения остальных обработчиков записываются по отдельности. При штатном завершении движок один раз выводит оставшиеся сводки и указывает, сколько полных секунд прошло в каждом незавершённом окне. Окна журнала не зависят от буфера клиентских событий.

Profiling-сборки также показывают зоны методов Managed C# и JIT через Mono. Контракт инструментации описан в [диагностике Managed C#](../../how-to/scripting/managed-csharp.md#диагностика-и-debugging), а чтение capture — в [профилировании](../../how-to/quality/profiling.md#зоны-managed-скриптов).

AngelScript назначает IDs зарегистрированных object types лениво. Разные script contexts могут одновременно запросить один новый type, поэтому vendored runtime читает и инициализирует `asCTypeInfo::typeId` под reader/writer lock Engine и повторно читает значение после получения exclusive access. `AngelScriptTypeIdsAreLazilyAssignedAcrossThreads` запускает 16 native workers для 128 новых типов через публичный `asITypeInfo::GetTypeId()` и требует один одинаковый валидный ID для каждого типа.

Нативные методы, зарегистрированные через сгенерированные descriptors `MethodDesc`, вызываются через `ScriptGenericCall()`. Унифицированный slot `FuncCallData` для изменяемого простого аргумента является **адресом переменной вызывающего**: адресом значения для primitives, enums и value types (`int32&`, `mpos&`, `string&`) и адресом ячейки handle для object handles (`Critter@&`). Все producers со стороны AngelScript соблюдают этот контракт: `ScriptGenericCall()` классифицирует аргумент по регистрационным descriptors `MethodDesc` / `EntityEventDesc`, из которых создана декларация `&` или `@&`; он и семейство `Invoke` разрешают mutable arguments через `asIScriptGeneric::GetArgAddress()`, то есть pointer из стека, тогда как обычные input arguments используют `GetAddressOfArg()`. Consumers работают симметрично: `NativeDataCaller::ConvertArg` / `ReturnArg` читают и записывают через slot, а AngelScript-to-AngelScript ветвь `ScriptFuncCall()` передаёт slot напрямую в `asIScriptContext::SetArgAddress()`. Это относится к событиям с by-ref arguments и к `Invoke`, нацеленному на script function. Regression coverage: `Test_AngelScriptCommonScriptMethods.cpp` (`TimePackingOperations`, `GameInvokeOperations/ByNameWithRefArgs`) и `Test_AngelScriptEntityOps.cpp` (`AdvancedServerOperations/CustomEntityEventRefArgs`).

Когда включён `asEP_ALLOW_UNSAFE_REFERENCES`, AngelScript может откладывать освобождение receiver метода и аргументов до безопасной точки выражения. Компиляция short-circuit boolean обрабатывает отложенные параметры левого операнда после материализации его primitive-результата `bool` и до объединения branch bytecode. Иначе правый операнд может повторно использовать временный object slot и перезаписать сохранённый receiver без освобождения. `ScriptBuiltinsDeferredReceiverTemporaryIsReleased` покрывает сочетание property accessor и method call, которое проявило проблему при завершении GUI.

### Завершение AngelScript backend

`~AngelScriptBackend()` завершает runtime в фиксированном порядке: останавливает debugger endpoint, выполняет зарегистрированные cleanup callbacks, сбрасывает context manager, затем вызывает `asIScriptEngine::ShutDownAndRelease()`, пока script modules, object types, behaviours и backend links ещё существуют. Путь shutdown AngelScript вызывает `CallExit()` каждого модуля, деинициализирует globals, повторяет полные проходы GC до опустошения live set или прекращения прогресса, удаляет модули и сообщает об объектах, которые всё ещё нельзя уничтожить. Фиксированного предела проходов нет: script destructors могут создать ещё один конечный собираемый граф, которому потребуется следующий проход. После освобождения engine backend сбрасывает `_meta`, `_scriptSys`, `_engine` и `_entityMngr`, затем выполняет post-cleanup callbacks.

Globals, delegates, script object handles, массивы, словари и GUI object graphs должны очищаться shutdown модулей, destructors, `ReleaseAllHandles` и AngelScript GC. Проектным скриптам не следует добавлять очистку `Game.OnFinish` / `EngineCallback_Finish` только для подавления shutdown diagnostics; если граф переживает shutdown, исправьте release или GC-enumeration владельца в нативном коде.

Удаление или выгрузка сущности очищает её callbacks событий и time events из `Entity::MarkAsDestroyed()`, поэтому проектным скриптам не нужен центральный реестр unsubscribe / `StopTimeEvent` для обычного lifetime сущности. Mutators сущности и entry points событий и time events assert или verify при вызове после `MarkAsDestroyed()`, чтобы попытка заново наполнить уничтоженную сущность показывала stack trace места ошибки. Во время `ServerEngine::Shutdown` / `ClientEngine::Shutdown` движок также выполняет `UnsubscribeAllEvents()` и `ClearAllTimeEvents()` для глобальной сущности engine и всех живых сущностей до `DestroyAllEntities()`. Проектные скрипты не должны вручную вести unsubscribe, global-clear или `StopTimeEvent` cleanup в `Game.OnFinish` только ради тишины GC; там нужен только функциональный teardown.

Destroyed entities также отклоняются на script-to-native boundary. `NativeDataCaller::ConvertArg` сначала проверяет доступ, затем отвергает destroyed entity для любого обычного `///@ ExportMethod`. На сервере uncovered destroyed handle поэтому сообщает actionable fault отсутствующего cover, а всё ещё covered handle, который caller уничтожил и продолжил использовать, сообщает fault destroyed argument. На клиенте cover validation отсутствует и возможен только второй вариант.

Единственное исключение — `///@ ExportMethod ... AllowDestroyedEntityArgs`, которое codegen превращает в compile-time call-policy flag. Оно существует для явных synchronization primitives вроде `Game.Sync`: concurrent destroy всегда может произойти между script liveness check и вызовом синхронизации, а wrapper обязан вернуть `false`, а не завершиться на conversion аргумента. Единственный export вне synchronization primitives с этим flag — read-only проба coverage `Game.IsEntityLocked`: она сообщает, покрыт ли ещё удерживаемый handle уничтоженной сущности, включая ещё удерживаемый cover уничтожающего, чтобы managed-проверка `Sync.IsUnavailable` могла заметить гонку с destroy; проба не получает cover и не меняет проверку остальных вызовов. Не применяйте flag к обычным exports. Эти контракты закреплены `ServerEngineDestroyedEntityArgumentReportsMissingCoverFirst` и `SyncAcceptsDestroyedEntity`; второй тест также проверяет пробу на handle уничтоженной сущности.

## Атрибуты, объявления и метаданные

`Source/Scripting/AngelScript/AngelScriptAttributes.cpp` разбирает специфичные для движка script attributes и declaration tags. Важные контракты:

- удаление nullable-суффикса `T?` и перенос признака в метаданные;
- объявления `///@ Event` и соответствующие обработчики `[[Event]]`;
- объявления `///@ RemoteCall`, пределы аргументов вроде `[MaxCount N, Item.MaxBytes N]`, значения которых могут называть целочисленную настройку, и соответствующие реализации `[[ServerRemoteCall]]` или `[[ClientRemoteCall]]`;
- отдельный entry point административных команд `[[AdminRemoteCall]]`;
- приоритеты модулей и init functions;
- правила проверки callback attributes;
- `[[InvokeEntry]]` для функций, вызываемых только по имени через глобальный helper `Invoke(...)`. Атрибут запрещает обычные прямые вызовы, сохраняя возможность передать ссылку на функцию для регистрации `NameOf(...)`.

Эти атрибуты являются контрактами исходного кода. После preprocessing AngelScript видит нормализованные объявления, а метаданные и analyzers движка сохраняют высокоуровневый смысл FOnline.

Полная модель authoring и runtime для `[[ModuleInit]]`, callback-only attributes, транзитивного `[[Async]]`, `Yield`, серверных `Game.Sync` / `Game.Lock`, владения состоянием и teardown callback находится в разделе [Жизненный цикл и конкурентность скриптов](../../how-to/scripting/lifecycle-and-concurrency.md). Эта страница должна оставаться описанием состава подсистемы; при проектировании lifecycle-sensitive scripts используйте специализированное руководство.

## Сущности и свойства в скриптах

`Source/Scripting/AngelScript/AngelScriptEntity.cpp` регистрирует script object types для сущностей движка, singleton-like components, property accessors, типов entity events и dispatch методов. Он соединяет сгенерированные метаданные с регистрационными вызовами AngelScript, чтобы скрипты работали с critters, items, maps, locations, players, prototypes, abstracts, statics, holders и property-backed components через видимые скриптам имена.

Lifetime сущностей всё равно принадлежит runtime движка:

- серверные скрипты работают с авторитетными сущностями, которыми владеют `ServerEngine` и managers;
- клиентские скрипты работают с view/client entities, которыми владеет `ClientEngine`;
- mapper-скрипты работают с editor state, которым владеет Mapper;
- script handles нельзя считать владением персистентностью.

Владение сущностями, свойствами и прототипами описано в [модели сущностей](../entity-and-property-model/), а границы базы данных — в [персистентности](../persistence/).

## Удалённые вызовы и callbacks событий

`Source/Scripting/AngelScript/AngelScriptRemoteCalls.cpp` регистрирует object types отправителей, включая `RemoteCaller` и `CritterRemoteCaller`. Объявления remote call опираются на метаданные, а runtime-обработка разделена по сторонам:

- серверная обработка команд проверяет пришедшие от клиента удалённые вызовы до запуска server script handlers;
- клиентский runtime получает пришедшие от сервера вызовы и dispatch клиентских script handlers;
- административные вызовы используют путь `CallAdminFunc()` и требуют атрибут `AdminRemoteCall`.

Для недоверенного вызова клиент-сервер задавайте `MaxCount` как максимальное корректное число элементов каждой коллекции, а `MaxBytes` — как максимальный корректный сериализованный размер каждого значения-строки или ref type, с префиксом `Key.`, `Value.`, `Item.` или `Value.Item.`, когда предел относится к каждому ключу, значению или элементу. Сервер разрешает descriptor до allocation тела; native validation и AngelScript decoding применяют каждый предел количества до `Reserve()` или создания контейнера, включая вложенные массивы словаря. Общая настройка `ServerNetwork.MaxRemoteCallPayloadSize` остаётся отдельным пределом для враждебного input. Полный контракт декларации, baked metadata и совместимости описан в разделе [Удалённые вызовы](../../reference/scripting/remote-calls.md).

Events и remote calls являются разными понятиями. Events описывают lifecycle движка/runtime и gameplay notifications; remote calls описывают доступные по сети script entry points. Оба механизма опираются на сигнатуры метаданных, nullable-контракты и сгенерированные descriptors.

Полный контракт authoring, caller surface, namespace, безопасности, запечённого каталога и совместимости находится в разделе [Удалённые вызовы](../../reference/scripting/remote-calls.md).

## Экспорт нативных script methods

Нативные script API группируются по имени файла:

- `Common*ScriptMethods.cpp` — API, общие для нескольких сторон, включая global helpers и обёртки ImGui.
- `Server*ScriptMethods.cpp` — авторитетные серверные API для создания игры, персистентности, движения, изменения сущностей и операций player/critter/map/item/location.
- `Client*ScriptMethods.cpp` — client/view API для UI, ресурсов, связанных с rendering операций карты, видимых critters/items, audio/video, input и локального состояния.
- `Mapper*ScriptMethods.cpp` — API Mapper и редактора для создания, перемещения, выбора, сохранения и организации сущностей карты.

Каждая экспортируемая функция помечена `///@ ExportMethod` и обычно начинается с префикса стороны и типа, например `Server_Map_`, `Client_Game_`, `Common_ImGui_` или `Mapper_Game_`. Codegen преобразует объявления в видимые скриптам descriptors и backend call wrappers. Завершающие C++-параметры по умолчанию сохраняются в метаданных и восстанавливаются в регистрационных объявлениях AngelScript; значения C++ value types вроде `fpos32 {}` нормализуются в script expressions вроде `fpos()`. Предпочитайте один экспортируемый метод с default arguments нескольким перегрузкам, которые только добавляют необязательные аргументы. Карта файлов и обязанностей приведена в [карте методов скриптового API](../../reference/script-api/method-ownership.md).

`///@ ExportMethod ReadOnly` помечает запрос, который не меняет состояния, например `Critter.IsMoving` или `Map.TraceShootableLine`; codegen выставляет `MethodDesc::ReadOnly`, и нативный скриптовый хук, который работает только на чтение, может вызывать лишь такие методы. Флаг входит в хеш совместимости, как и остальные флаги методов.

Для instance methods сущности dispatch AngelScript проверяет receiver до входа в тело нативного метода. `Entity_MethodCall` вызывает `CheckScriptEntityAccessAndNonDestroyed`, который проверяет серверный synchronization cover и destroyed state сущности `self`. Не добавляйте entry-only `ValidateEntityAccess(self)` и не повторяйте проверку receiver перед обычным чтением. Далее в теле проверяйте сущности только на реальных границах доступа или assert, например при event dispatch либо продолжении после re-entry. Если покрытая сущность должна сохранить собственный lock при detach или reparent, используйте сохраняющий cover и идемпотентный `EnsureEntitySynced(...)`: он сохраняет уже имеющийся caller cover, никогда не освобождает и не паркуется на нём и не может получить пропущенную dependency.

Dispatch Managed C# также проверяет доступ к entity receiver до входа в нативный код через обе ABI методов и событий. Подписка на событие проверяет и свою целевую сущность. Поэтому uncovered server receiver сообщает ошибку на границе скрипта, прежде чем `noexcept` accessor свойства мог бы завершить процесс; cover за вызывающего не приобретается. См. [серверную синхронизацию Managed C#](../../how-to/scripting/managed-csharp.md#серверная-синхронизация-сущностей).

При добавлении метода размещайте его на стороне, владеющей изменяемым состоянием. Например, авторитетное создание предмета относится к серверным методам, а sprite/UI helpers — к клиентским или общим frontend methods.

AngelScript хранит значение `bool` в одном байте четырёхбайтового stack slot VM, верхние байты которого могут содержать прежние данные. Исправленные пути native-call marshalling для x64 GCC, x64 MSVC и ARM64 обнуляют destination argument slot и копируют только байты значения по его типу. Поэтому native callee может полагаться, что входной регистр `bool` нормализован к `0` или `1`; эту ABI boundary закрепляет `AngelScriptNativeCallNormalizesBoolArgument` в `Source/Tests/Test_AngelScriptAlignment.cpp`.

`Gui::RegisterScreen` прекеширует каждый экран внутри try/catch, поэтому одно окно,
которое не удалось построить, больше не стоит регистраций, идущих за ним: у неудачного
экрана остаётся его creator, остальные регистрируются как обычно, а
`Gui::VerifyScreensInitialized()` затем поднимает один `verify`, называющий все окна,
которые не собрались. `Gui::IsScreenRegistered` отвечает, сохранён ли creator, а
`verify` в `CreateScreen` передаёт имя элемента перечисления экрана как контекст.
Важно, чего `catch` в AngelScript не даёт: он не связывает объект исключения, поэтому
`GetExceptionInfo()` возвращает сообщение того исключения, которое обрабатывает текущий
блок catch, и этот контекст сбрасывается только при повторной подготовке контекста
скрипта.

Lookup текста следует той же модели владения. Клиентские и mapper-скрипты могут получать строки и менять язык; серверные скрипты предоставляют только проверку наличия текста и число вариантов. Полный поведенческий контракт и семантика отсутствующих данных находятся в [руководстве по тексту и локализации](../../how-to/content/text-and-localization.md).

Client render helpers `Game.DrawSprite`, `Game.DrawSpritePattern` и `Game.DrawSpriteRegion` допустимы только в render-facing callbacks (`RenderIface` и GUI draw callbacks). `Game.DrawSpriteRegion(sprId, uv0, uv1, pos, size, color)` рисует нормализованный подпрямоугольник `[0, 1]` исходного логического изображения sprite в destination rectangle; polygon-cropped atlas frames преобразуются через исходный offset, а прозрачные обрезанные поля остаются прозрачными в результате. `Game.DrawSpritePattern` использует тот же контракт логического изображения для каждой полной или частичной tile. Region drawing предназначен для переиспользуемой GUI composition, например script-side 9-slice panels, и возвращает `false`, когда sprite не поддерживает atlas-region drawing.

## Паритет backend и владение

Независимые от backend метаданные и поверхность нативных export общие, но синтаксис языков и механика runtime не взаимозаменяемы:

| Контракт | AngelScript | Managed C# |
|---|---|---|
| Включение | `FO_ANGELSCRIPT_SCRIPTING` | `FO_MANAGED_SCRIPTING` |
| Миграции документов | `Rename`/`Transform`/`Remove`, глобальный callback с атрибутом и `bool`, `T&inout`, `const DatabaseDocument&inout` | те же общие правила, статический callback с атрибутом и `bool`, `ref T`, `DatabaseDocument` |
| Исходники проекта | проектные модули `.fos` | проектные модули `.cs` |
| Результат компиляции | запечённый bytecode AngelScript | target assemblies и generated `.gen.cs`, `.gen.csproj`, `.gen.sln` |
| Инициализация | `[[ModuleInit]] void` | static `void` или `Task` с `[ModuleInit]` |
| Приостановка | транзитивный `[[Async]]` и `Game.Yield` | `Task`, `await` и `ScriptTask.Delay` в synchronization context backend |
| Доказательство синхронизации | runtime cover operations и validation атрибутов AngelScript | `[RequiresCover]`, `[ProvidesCover]`, `[PreservesCover]`, `CoverReach`, runtime checks и Roslyn-диагностики `FOSYNC` |
| Владение runtime | движок AngelScript, модули, contexts и GC | один Mono runtime процесса плюс load contexts backend, scheduler queues, handles и managed GC roots |
| Native interop | зарегистрированные AngelScript calls и contexts VM | единый generated indexed ABI для scalar/value hot paths и boxed fallback для complex values |

Managed C# — не переименование удалённого экспериментального пути `Source/Scripting/Mono/`. Это полноценный backend со своим baker, generated bindings, load-context host, analyzers, runtime payload и платформенной интеграцией. Полный контракт приведён в [Скриптах Managed C#](../../how-to/scripting/managed-csharp.md). Native scripting является опциональным compile-in backend на модулях C++20.

Hot path Managed один раз связывается по общему manifest `ManagedInteropAbi`.
Methods, events, settings и inner-entity operations используют dense ids и
packed frames; entity-like arguments занимают nullable pointer slots, а plain
fixed values копируются по layout. Callback adapters, wrapper factories,
reflection lookups и list factories подготавливаются при bind. Complex strings
и collections сохраняют boxed path. Event subscriptions принадлежат native
entity, поэтому равная подписка idempotent и может быть снята через другой
wrapper той же entity.

## Владение core scripts

Принадлежащая Engine script-side library теперь находится в `Source/Scripting/Managed/CoreScripts/` и содержит managed native bridge, attributes, initialization, invocation, remote-call, synchronization, async, verification, item-holder, enum и value-type helpers, необходимые backend. Это инфраструктура, а не игровая политика.

Её атрибут `[TemporaryCompat("Id", "YYYY-MM-DD")]` помечает managed-код для старых сборок или данных и подчиняется тому же [сроку удаления](../../reference/native/essentials.md#временная-совместимость), что и native `FO_TEMPORARY_COMPAT`.

Прежняя высокоуровневая AngelScript library движка удалена. Подключающий проект с AngelScript сам владеет `.fos` helpers, реализацией GUI, порядком модулей и gameplay-модулями. Не переносите проектные GUI/gameplay-контракты обратно в переиспользуемую документацию Engine.

## Поток сборки и запекания

`BuildTools/cmake/stages/ScriptsAndBaking.cmake` подключает компиляцию скриптов к сборке проекта:

- `FO_ANGELSCRIPT_SCRIPTING` включает command target `CompileAngelScript`.
- Target запускает AS compiler app проекта (`${FO_DEV_NAME}_ASCompiler`) с аргументами основной конфигурации.
- `CompileAngelScript` зависит от `ForceCodeGeneration`, поэтому видимые скриптам сгенерированные метаданные актуальны до компиляции.
- `FO_MANAGED_SCRIPTING` создаёт standalone `${FO_DEV_NAME}_ManagedScriptBaker`, интеграции `CompileManagedScripts`, `SetupManagedRuntime` и `PrepareManagedRuntimePayload`. `CompileManagedScripts` зависит от `ForceCodeGeneration` и компилирует assemblies каждого настроенного resource pack/target из `ManagedScriptSourceDirs`, `ManagedScriptExtraSources`, references и analyzers.
- `BakeResources` и `ForceBakeResources` также зависят от code generation и запускают baker app проекта.

Компиляция скриптов и запекание ресурсов находятся рядом, но не тождественны. Компиляция создаёт bytecode и runtime inputs; baking упаковывает ресурсы и метаданные для runtime. Запекание ресурсов описано в [Baking Pipeline](../content-pipeline/baking.md).

## Корни Managed и native scripting

`Source/Scripting/Managed/` — реализованный backend C#; его полный operational contract описан в [Скриптах Managed C#](../../how-to/scripting/managed-csharp.md). Устаревшие интерфейсы `Source/Scripting/Mono/`, `FO_MONO_SCRIPTING`, `CompileMonoScripts` и `BuildTools/compile-mono-scripts.py` больше не существуют.

`Source/Scripting/Native/` реализует опциональный backend на модулях C++20 под `FO_NATIVE_SCRIPTING` по модели Managed: бейкер собирает модули проекта в библиотеку на роль, а движок загружает эту библиотеку, а не содержит скрипты в себе.

- **Граница.** `Sdk/NativeScriptAbi.h` — самостоятельный C-заголовок: таблица функций хоста `FONativeScriptHostApi`, описание библиотеки `FONativeScriptModuleInfo` и точка входа `FONativeScriptGetModuleInfo`. Значения пересекают её в формате провода remote calls, сущности — как дескрипторы со счётчиком ссылок. Библиотека не включает заголовков Engine и не зависит от его раскладок. `FO_NATIVE_SCRIPT_ABI_VERSION` входит в хеш `FO_COMPATIBILITY_VERSION`.
- **Значения.** Закодированные списки значений используют формат провода remote calls: примитивы little-endian, `bool` одним байтом, перечисления — своим базовым целым, `hstring` — хешем `uint64`, строки — длиной `int32` и байтами, value types — полями в порядке объявления, массивы — счётчиком `int32` и элементами, словари — счётчиком `int32` и парами ключ/значение. Сущности, прототипы и ссылки на fixed types передаются дескрипторами сущностей `uint64` в вызовах и хешами имён в свойствах; script functions — дескрипторами `uint64`; объекты RefType движка — дескрипторами объектов `uint64`. Дескриптор сущности или объекта, который хост пишет в приёмник результата, несёт ссылку, которую библиотека принимает на себя; дескриптор в аргументах обратного вызова заимствован на время вызова. Скалярное свойство, которое манифест помечает простым (число, `bool`, перечисление, `hstring` или имя прототипа либо fixed type), обходится без кодирования: `GetPlainProperty` и `SetPlainProperty` копируют его хранимые байты в переменную библиотеки или из неё, и сгенерированные аксессоры идут этим путём. Встроенные буферы с обеих сторон держат значения обычного вызова вне кучи: писатели и приёмники результата SDK вмещают до 128 байт, хост держит скаляры и дескрипторы сущностей вызова в фиксированных ячейках.
- **Манифест.** `BuildNativeScriptManifest(meta, role)` в детерминированном порядке перечисляет сущности, свойства, методы, события, remote calls, настройки, перечисления и value types, доступные библиотеке роли, и хеширует их имена и сигнатуры. Через границу каждый член, включая remote call, называется своим индексом в манифесте. Fixed types идут после типов сущностей со свойствами только для чтения; их записи и прототипы типов сущностей находятся через `GetProto` и `GetProtos`. Записи держателей называют внутренние сущности, которые держит сущность; до них доходят `GetInnerEntities`, `GetInnerEntity` и, на сервере, `CreateInnerEntity`. Свойство доступно для записи, только если оно изменяемое, поэтому идентификаторы записи держателя и связь пользовательской сущности с держателем остаются за движком. Настройки, объявленные в скриптах, как и настройки Engine, — конфигурация только для чтения. Роль Baker получает только перечисления и value types, потому что у бейкера нет `BaseEngine`.
- **Сторона библиотеки.** `Sdk/NativeScriptSdk.h` зависит только от стандартной библиотеки и реализует кодирование значений, ссылки на сущности, события, script functions, remote calls и контекст модуля. На стороне Engine таблицу обслуживает `NativeScriptHost` через `NativeScriptValues`. Сгенерированный класс `Settings` содержит только геттеры; типизированный геттер разбирает текст конфигурации своей настройки один раз на движок.
- **Сгенерированный API.** `NativeApi` даёт имя каждому члену своего манифеста, иначе запекание проваливается. У `NativeApi::Entity` остаются только запросы идентичности `GetId`, `GetName`, `GetProtoId`, `GetTypeName`, `IsDestroying` и `IsDestroyed`; механика ссылок живёт в `Detail::EntityAccess`. Методы и события сохраняют имена движка. Аксессор свойства, чьё имя уже занято запросом идентичности, методом или событием его класса, получает суффикс `Property`, поэтому `Critter::SetDir()` остаётся методом движка, а свойство пишет `SetDirProperty()`. Маркер компонента читается как `Has<Component>()`, члены компонента — как `Get<Component>_<Property>()`. Векторные типы движка `ipos`, `ipos16`, `ipos8`, `isize`, `fpos` и `fsize` и типы времени `timespan`, `nanotime` и `synctime` несут арифметику своих аналогов в движке; `ToTimespan()` и `ToDuration()` переводят в `std::chrono` и обратно. `std::hash` покрывает `HString` и обёртки сущностей, которые хешируются по сущности так же, как их сравнивает равенство.
- **Обратные вызовы свойств.** Пока библиотека инициализируется, `ModuleContext::SetPropertyGetter<Prop>(fn)`, `AddPropertySetter<Prop>(fn)` и `AddPropertyPostSetter<Prop>(fn)` добавляют обратные вызовы свойств движка через одноимённые функции хоста; движок хранит эти обратные вызовы без синхронизации, поэтому позже хост их отклоняет. Сгенерированный тег `<Owner>Props::<Property>` называет свойство типа сущности вместе с владельцем, типом значения и идентификатором в манифесте; у fixed types и маркеров компонентов тегов нет. Геттер при каждом чтении вычисляет виртуальное свойство, у которого ещё нет геттера, сеттер получает сущность и входящее значение по ссылке и может изменить его до сохранения, а пост-сеттер выполняется после сохранения. Свойство движка принимает только пост-сеттеры, как и в остальных backend. Обратный вызов выполняется внутри того доступа к свойству, который его вызвал.
- **Изменяемые аргументы событий.** Изменяемый аргумент события в сгенерированном типе события — неконстантная ссылка, например `GlobalEvent<int32_t, std::string&>`. Обработчик библиотеки меняет его на месте, а результат обратного вызова несёт изменённые значения после результата цепочки; хост записывает их в переменные кода, запустившего событие. `FireEvent` возвращает изменяемые аргументы такими, какими их оставили обработчики всех backend, поэтому `Fire` библиотеки читает их в переданные по ссылке переменные.
- **Объекты RefType.** Манифест перечисляет RefType движка со счётчиком ссылок (`NativeScriptManifestRefType`) и добавляет их методы в список методов. Сгенерированный класс RefType наследует `NativeApi::RefObject`, который держит ссылку через `AddRefObjectRef` и `ReleaseRefObjectRef`, и вызывает свои методы через `CallRefObjectMethod`; поле выходит как `Get<Field>()` и `Set<Field>(value)`, а RefType с фабрикой получает `ModuleContext::Create<Type>()` через `CreateRefObject`. Объект передаётся только одиночным аргументом или результатом: массивы, словари, изменяемые аргументы, свойства, remote calls и результат функции библиотеки его не принимают, потому что ни один из них не владел бы ссылкой. Результат `PassOwnership` передаёт ссылку, созданную движком; любой другой результат и каждый объект в аргументах обратного вызова получает собственную ссылку.
- **Значения RefType скриптов.** RefType скрипта с полями, который движок хранит в `DynamicRefTypeInstance`, пересекает границу копией: поля в порядке регистратора, каждое в кодировке свойства своего типа, поэтому вложенный RefType снова даёт свои поля, а пустой экземпляр уходит с полями по умолчанию. Манифест перечисляет RefType скриптов, все поля которых пересекают границу (`NativeScriptManifest::ValueRefTypes`, по имени, поля и их типы входят в хеш), а сгенерированный API получает для каждого структуру — вложенные типы первыми — с полями, `==` и парой `EncodeValue`/`DecodeValue`. Такое значение передаётся одиночным или в массивах и словарях через вызовы, события, script functions, свойства и remote calls; изменяемый аргумент и результат функции библиотеки его не принимают, потому что копии пришлось бы заменить экземпляр, которым владеет другой бэкенд. Провод remote calls хранит RefType сериализованными сырыми данными, поэтому хост перекодирует аргументы remote call с таким значением на выходе и на входе, а вызов без него проходит без изменений. Общий код значений живёт в `NativeScriptPropertyCodec`.
- **Обратные вызовы.** События, script functions, обратные вызовы свойств и входящие remote calls библиотеки выполняются как входы в скрипты: движок запускает каждый через `BaseEngine::RunScriptContext()`, который на сервере даёт ему вложенный контекст синхронизации, внутри зоны трассировки `Script` и сообщает о превышении `NativeScript.OverrunReportTime` временем выполнения или ожиданием блокировки сущностей как `native <kind> <name>` — так же, как остальные backend. Сбой входящего обработчика уходит в `BaseEngine::ReportRemoteCallHandlerFault()`: сервер пишет его в журнал и продолжает работу, клиент сообщает о нём. Обратные вызовы приходят в том потоке движка, который их запустил; общее для них состояние модуль синхронизирует сам.
- **Состояние модуля.** Одна библиотека обслуживает все движки своего процесса, например несколько тестовых движков в одном процессе, поэтому состояние принадлежит движку, а не глобальным переменным: `ModuleContext::GetModuleState<T>()` возвращает один `T` на движок, создаёт его при первом обращении и освобождает при остановке движка после script functions. `ModuleContext::Hash()` регистрирует строку в resolver этого движка, поэтому хешированные константы получают через контекст каждого движка. Функция, созданная `MakeScriptFunc`, живёт, пока жива копия её `ScriptFunc`: последняя копия возвращает её через `ReleaseScriptFunc`, а движок, который её хранит, как таймер или инициализатор модуля, держит свою долю и вызывает её, пока не отпустит. Вызов удерживает свою копию `ScriptFunc` до конца декодирования результата, поэтому обработчик может безопасно удалить последнюю сохранённую копию. Функция, созданная `MakeGlobalScriptFunc`, остаётся зарегистрированной до остановки движка. Копии `ScriptFunc`, как и обёртки сущностей, живут в локальных переменных, захватах и состояниях модулей, но не в статической памяти.
- **Инициализация.** Библиотека инициализируется после загрузки остальных backend и до того, как движок запускает инициализаторы модулей. Пока она инициализируется, `ModuleContext::AddInitFunc(name, priority, fn)` добавляет к ним `fn` по возрастанию приоритета; у Managed `Initialize` каждой сборки, который запускает её методы `[ModuleInit]`, приоритет 0, поэтому отрицательный приоритет выполняется до него, а положительный — после. Хост отклоняет инициализатор, добавленный позже, — он никогда бы не выполнился, — и инициализатор с аргументами или результатом.
- **Игровые хуки.** Библиотека роли Server может владеть игровыми хуками `ServerEngine::Hooks`, которые каталог хуков относит к её роли (`GetNativeScriptHooks()`, `FO_NATIVE_HOOK_*` в ABI): видимостью существ и предметов на карте и в обзоре карты. Пока библиотека инициализируется, сгенерированный `ModuleContext::Set<Name>Hook(fn)` занимает хук через `SetHook`; у хука один владелец, повторный захват или захват хука другой роли проваливается, а после инициализации сервер устанавливает занятые хуки и запечатывает таблицу до запуска инициализаторов модулей. Движок вызывает хук на горячих путях с типизированными аргументами (`FONativeHookArgs`: до четырёх сущностей, которые он одалживает на время вызова без ссылки, и простые целые, например гекс) и получает 64-битный результат, поэтому вызов ничего не кодирует. `fn` получает `const`-ссылки на сущности, действительные до возврата; копия держит собственную ссылку. Хук только читает: внутри него хост отклоняет любую запись, создание сущности, событие, remote call и script function, а также любой метод, не экспортированный как `ReadOnly`. `NativeApi::Geometry` даёт гексовое или квадратное расстояние и углы направления сборки движка, поэтому правило считает их без вызовов хоста, а `NativeApi::ReadProperties<Props...>(entity)` читает несколько простых свойств одной сущности одним вызовом хоста (`GetPlainProperties`, упакованных в порядке тегов). Чтение одолженных сущностей пропускает проверку доступа на каждое чтение, потому что движок покрывает их на весь вызов.
- **Бейкер.** `NativeScriptBaker` (порядок 3, после Metadata) собирает файлы `*.cppm` и `*.ixx` своего пакета (это может быть пакет скриптов Managed, ведь сборка без backend бейкер пропускает) в любых каталогах. По запечённым метаданным каждой роли он генерирует `<Role>/NativeApi.cppm` (модуль `NativeApi`), `<Role>/NativeScriptEntry.cpp` и общий `CMakeLists.txt`, собирает библиотеки toolchain сборки Engine с её уровнем предупреждений, считая, как и сборка Managed, любое предупреждение ошибкой, и пишет `NativeScripts/NativeScripts-<role>/<Pack>.<Role>.<Target>.<dll|so|dylib>`, где `<Target>` — `<Platform>-<Arch>` сборки бейкера в именовании пакетов, например `Windows-win64`, `Windows-win32` или `Linux-x64`. Каждая конфигурация сгенерированного проекта оставляет символы библиотеки: PDB у MSVC и GNU build id у остальных; PDB клиентской библиотеки Windows уходит в `NativeScripts/ClientSymbols-server/`, который упаковка не кладёт ни в один пак ресурсов, а переносит в `ClientSymbols` серверного пакета. Сгенерированный проект разрешает пути модулей и SDK относительно `FO_NATIVE_SCRIPT_SOURCE_DIR`, по умолчанию корня запечённого проекта, поэтому сборка проекта, перенесённого на другой хост, задаёт его равным checkout исходников; разделяемая библиотека называется по `FO_NATIVE_SCRIPT_TARGET`, который выводится из цели компилятора, если не задан. Если генератор сборки Engine не умеет собирать модули C++, как Unix Makefiles или NMake Makefiles, библиотеки собирает Ninja тем же компилятором. Группа настроек `NativeScript` переопределяет команду CMake, аргументы configure, конфигурацию и каталоги. Рядом с исходниками каждой роли бейкер пишет её ключ входов, `<Role>/NativeScriptInputs.txt`: хеш сгенерированных API и точки входа, текстов модулей по именам модулей и текстов SDK по именам файлов, с нормализованными окончаниями строк, без путей и тулчейна. С заданным `NativeScript.PrebuiltDir` устаревшая роль, чья библиотека в этом каталоге, разложенном так, как раскладывает `native-scripts-build`, имеет тот же ключ в `<library>.inputs`, берёт эту библиотеку вместо сборки, а остальные роли собираются. Модуль `<Stem>.cppm` экспортирует `void <Stem>Init(NativeApi::ModuleContext&)` одной строкой, а библиотека каждой роли компилирует его с макросом роли `SERVER`, `CLIENT`, `MAPPER` или `BAKER`, равным 1, как бейкер Managed определяет символы своих ролей. Модуль входит в каждую роль, для которой активна строка его инициализатора: бейкер вычисляет охватывающие условия `#if`, `#ifdef`, `#ifndef`, `#elif` и `#else`, зная только макросы ролей, поэтому инициализатор вне условий входит в Server, Client и Mapper, а библиотека Baker берёт только инициализатор под условием, называющим `BAKER`. Инициализатор под условием на другой макрос, модуль, чей инициализатор не активен ни для одной роли, `#define` или `#undef` макроса роли и несбалансированное условие проваливают запекание; прочие макросы могут охранять остальной код. Инициализаторы роли выполняются в порядке имён модулей. Runtime-роль получает библиотеку только для активных в ней модулей, поэтому код одной стороны никогда не заставляет другую сторону нести или требовать библиотеку; клиентская версия метаданных хеширует каждый клиентский модуль без строк неактивных ветвей, сохраняя все строки внешних директив, поэтому правка серверной ветви не делает статически слинкованный клиент устаревшим; метаданные каждой runtime-цели записывают библиотеку собранной роли в секции `NativeScript`.
- **Загрузка.** Server, Client и Mapper вызывают `InitNativeScripting` после остальных backend; бейкер загружает библиотеку Baker после прохода порядка 3. Загрузчик выбирает библиотеку своей платформы. Если в метаданных нет отметки о библиотеке для игровой роли, он игнорирует оставшуюся в пакете или слинкованную библиотеку. Перед чтением строк версий и роли он проверяет размер дескриптора и версию ABI. Роль, для которой метаданные записали библиотеку, без неё не стартует, поэтому библиотека, потерянная между bake и процессом, не оставляет роль молча без скриптов; роль без библиотеки работает без native scripts, а сборка без backend отказывается от ресурсов, которым нужна библиотека. Библиотека копируется в `<cache>/NativeScripts/<content hash>/`, чтобы работающий процесс не блокировал следующий bake, загружается через `platform::load_module` и не выгружается. Поэтому движок, пересозданный в процессе с библиотекой того же содержимого, переиспользует загруженный модуль и заводит в нём новое состояние модуля, а каждое загруженное отличающееся содержимое остаётся в памяти до выхода из процесса. `NativeScriptBackend::Start` отклоняет другую версию ABI, версию совместимости, роль, хеш манифеста или запекание — версию метаданных, в которой сгенерирована библиотека, — до запуска кода модулей.
- **Статически слинкованные роли.** `FO_NATIVE_SCRIPTING_STATIC_ROLES` перечисляет роли (`Client`, `Server`, `Mapper`), чьи библиотеки из сгенерированного проекта линкуются в исполняемые файлы этой роли вместо загрузки из ресурсов; Web, iOS и Android библиотек не загружают, поэтому там `Client` включается принудительно. `FO_NATIVE_SCRIPTS_GENERATED_DIR` указывает этот проект, по умолчанию `GeneratedSource/NativeScripts` сборки; его модули компилируются из рабочей копии, которую конфигурирует сборка, поэтому линкуется и проект, экспортированный из bake на другом хосте. Сначала bake, затем сборка исполняемых файлов; на Linux BuildTools конфигурирует такую сборку с Ninja Multi-Config, потому что Unix Makefiles не собирает модули C++. Библиотека роли входит только в приложения своей роли: хосты клиента, модули клиентского рантайма и их безголовые варианты, серверы, маппер. Два модуля `NativeApi` не уживаются в одном исполняемом файле, поэтому любая другая роль процесса (встроенные клиенты сервера, клиент маппера, юнит-тесты) загружает свою библиотеку из ресурсов, а бейкер всегда загружает свою. Инициализаторы модулей сохраняют видимость по умолчанию, и исполняемый файл Linux экспортирует инициализаторы слинкованной роли, поэтому библиотека Linux линкуется с `-Bsymbolic` и связывает свои ссылки со своими определениями. Каждое приложение компилирует `Source/Applications/NativeScriptLinkedLibrary.cpp`, чья `GetLinkedNativeScriptLibrary` передаёт слинкованную точку входа в `InitNativeScripting`. Сгенерированный проект без модулей роли не определяет её библиотеки, и эта роль тогда нативных скриптов не выполняет. Проверки совместимости те же: исполняемый файл без библиотеки, которая нужна его ресурсам, не стартует, а слинкованная библиотека из другого bake отвергается так же, как устаревшая запечённая, поэтому после нового bake эти исполняемые файлы пересобираются. Модули Server и Mapper в версию метаданных не входят, поэтому линкующие сервер или маппер собираются из сгенерированного проекта того же bake. Указанный `FO_NATIVE_SCRIPTS_GENERATED_DIR` без сгенерированного проекта проваливает configure. Бинарь, слинковавший роль, записывает её рядом с собой в `<target>.native-scripts`, и упаковка не кладёт запечённую библиотеку этой роли ни в его пакет, ни в клиентские нагрузки под `PlatformBinaries`. Текст модулей `Common` и `Client` входит в версию метаданных, поэтому рукопожатие признаёт устаревшим клиент, чья слинкованная библиотека запечена не вместе с метаданными сервера (`IsNativeScriptLibraryOutdated`): desktop-клиент заменяет модуль рантайма через апдейтер, Web просит игрока перезагрузить страницу, Android и iOS — обновить приложение.
- **Другие цели.** Пакет, который загружает библиотеки на цели, отличной от хоста bake, собирает их из сгенерированного проекта этого bake: `buildtools.py native-scripts-export` копирует его исходники, `native-scripts-build <platform>` собирает библиотеки runtime-ролей тулчейном этой платформы на её хосте, а `native-scripts-install` добавляет их в выпечку и её манифест использования ресурсов до упаковки ([BuildTools](../../../../BuildTools/README.ru.md#нативные-библиотеки-скриптов-других-целей)). Пересобранная так библиотека несёт хеш манифеста и версию метаданных этого bake, поэтому загружается как запечённая. `native-scripts-build --sanitizer address|undefined` инструментирует библиотеки для сервера, собранного с этим санитайзером, так что прогон под санитайзером покрывает и код модулей.

Native и языковые backend используют общие реестры событий и global functions. Remote handler, зарегистрированный как `Fallback`, можно занять через `BaseEngine::RemoteCallHandlerMode::OverrideFallback`; повторная authoritative claim завершается ошибкой. Remote call, объявленный в нативном модуле, принадлежит библиотеке принимающей роли: `NativeScriptBackend::Start` отклоняет Server- или Client-библиотеку, оставившую такой входящий вызов без handler, а Managed backend отклоняет attributed method для него ([Удалённые вызовы](../../reference/scripting/remote-calls.md#контракт-binding-нативных-модулей)). Native-модули объявляют metadata обычными script tags без префикса, и Metadata baker читает их из `.cppm` и `.ixx` как любой исходник скриптов; `Export*` остаётся зарезервированным для исходников Engine.

Библиотекам скриптов нужны CMake 3.28+ и поддерживаемое сканирование named modules: MSVC с Visual Studio, Clang с Ninja или GCC 14+ с Ninja. Toolchain разделяемой библиотеки проверяет собственный шаг configure бейкера, статически слинкованных ролей — configure Engine. Сборка Ninja с MSVC запускает бейкер в том же окружении разработчика, что и сборку, или задаёт свои аргументы в `NativeScript.ConfigureArgs`. Принадлежащий Engine `Test_NativeScripting.cpp` проверяет манифест, генератор, SDK против хоста в одном процессе и отказ несовместимым библиотекам. Подключающий проект отвечает за gameplay interop acceptance.

## Тесты для изучения

Поведение скриптов покрывают специализированные тесты:

- `Source/Tests/Test_AngelScriptAttributes.cpp` — разбор атрибутов, nullable-суффиксы, events, remote calls и правила callback.
- `Source/Tests/Test_AngelScriptBaker.cpp` — путь запекания bytecode и ресурсов AngelScript.
- `Source/Tests/Test_AngelScriptBytecode.cpp` — компиляция и загрузка bytecode.
- `Source/Tests/Test_AngelScriptCall.cpp` — ABI вызовов native/script и lifetime возвращаемых объектов.
- `Source/Tests/Test_ManagedScriptBaker.cpp` — generated C# API и indexed ABI, packed frames/adapters, построение project/assembly, attributes, values, properties, remotes и diagnostics.
- `Source/Scripting/Managed/Tests/` — bootstrap managed core library и fixtures generated API.
- `Source/Scripting/Managed/Analyzers/Tests/` — diagnostics analyzer synchronization cover.
- `Source/Tests/Test_ManagedScriptRuntime.cpp` — настоящие server/client/mapper assemblies, инициализация модулей, события, передача аргументов и результатов native-вызовов, исключения и изоляция движков.
- `Source/Tests/Test_ClientDataValidation.cpp` и `Test_NetBuffer.cpp` — проверка входящего payload remote calls и framing.
- `Source/Tests/Test_AngelScriptCommonScriptMethods.cpp` — общие экспортируемые методы.
- `Source/Tests/Test_EntityLifecycle.cpp` и `Test_EntitySync.cpp` — границы жизненного цикла и серверной синхронизации.
- `Source/Tests/Test_MetadataBaker.cpp` — грамматика запечённых метаданных events и remote calls.
- `Source/Tests/Test_AngelScriptServerScriptMethods.cpp` — экспортируемые серверные методы.
- `Source/Tests/Test_AngelScriptBuiltins.cpp` — встроенные script helpers и types.
- `Source/Tests/Test_AngelScriptEntityOps.cpp` — взаимодействия script/entity.

Используйте эти тесты как исполняемую документацию при изменении регистрации скриптов, сгенерированных wrappers, сигнатур методов, nullability, объявлений событий или dispatch remote calls.

## Маршрутизация изменений

- Независимый от backend call ABI: `Source/Common/ScriptSystem.*`.
- Lifecycle compiler/runtime AngelScript: `Source/Scripting/AngelScript/AngelScriptScripting.*` и `AngelScriptBackend.*`.
- Compiler/runtime/lifecycle Managed: `Source/Tools/ManagedScriptBaker.*`, `Source/Scripting/Managed/` и [Скрипты Managed C#](../../how-to/scripting/managed-csharp.md).
- Построение script module, соглашения исходного кода, formatting, владение сгенерированными файлами и gates рефакторинга: [Стиль AngelScript и рефакторинг](../../how-to/scripting/style-and-refactoring.md).
- Синтаксис атрибутов и nullable preprocessing: `Source/Scripting/AngelScript/AngelScriptAttributes.*` и [Nullability.md](../../../Nullability.md).
- Регистрация сущностей и свойств: `Source/Scripting/AngelScript/AngelScriptEntity.*` и [модель сущностей](../entity-and-property-model/).
- Регистрация и dispatch remote caller: `Source/Scripting/AngelScript/AngelScriptRemoteCalls.*`, [удалённые вызовы](../../reference/scripting/remote-calls.md) и [сеть](../authority-and-networking/).
- Reflection helpers: `Source/Scripting/AngelScript/AngelScriptReflection.*`.
- Нативные экспортируемые методы: `Source/Scripting/*ScriptMethods.cpp` и [карта методов скриптового API](../../reference/script-api/method-ownership.md).
- Подключение build targets: `BuildTools/cmake/stages/ScriptsAndBaking.cmake` и [конвейер BuildTools](../../reference/cmake-and-buildtools/pipeline.md).
- Сгенерированные метаданные и codegen: [GeneratedApiAndMetadata.md](../../reference/metadata/index.md).

## Контрольный список проверки

1. Если изменились сигнатуры или аннотации, перегенерируйте код и проверьте diff сгенерированных метаданных и wrappers.
2. Скомпилируйте каждый включённый backend: `CompileAngelScript` для AngelScript и `CompileManagedScripts` для Managed C#.
3. Запустите самые узкие затронутые script tests. Для AngelScript начинайте с `Test_AngelScriptAttributes`, `Test_AngelScriptBaker` и `Test_AngelScriptCall`; для Managed C# — с `Test_ManagedScriptBaker`, managed core/analyzer tests и затронутых `BuildTools/tests/test_managed_*.py`. Для независимых от backend изменений запускайте общие method/entity tests.
4. Для nullable-изменений выполните analyzers, описанные в [Nullability.md](../../../Nullability.md).
5. Для изменений server/client/mapper methods проверьте runtime-путь стороны-владельца; одной компиляции недостаточно.
6. Обновляйте [карту методов скриптового API](../../reference/script-api/method-ownership.md) при добавлении, удалении или содержательной перегруппировке файлов экспортируемых методов.
