---
layout: default
title: Скриптовый runtime
locale: ru
document_id: scripting-runtime
permalink: /Docs/ru/explanation/scripting-runtime/
---

# Скриптовый runtime

<!-- docs-translation: {"document_id":"scripting-runtime","locale":"ru","source_path":"Docs/en/explanation/scripting-runtime/index.md","source_sha256":"371295b05de02b5f53e3b31c65d8894366e5f4718bfaf323d6884f09e6a8ae0d"} -->
> Документация движка. Эта страница описывает переиспользуемое поведение скриптового runtime в `Source/Common/ScriptSystem.*` и `Source/Scripting/`; конкретные игровые скрипты, квесты, правила и политика контента принадлежат подключающему проекту.

## Назначение

Скриптовый слой является контрактом между C++ runtime движка и поведением, созданным авторами игры. Он предоставляет скриптам сущности движка, глобальные сервисы, события, remote calls, value types, коллекции, reflection helpers и helpers инструментов/frontend, при этом владение C++, метаданные, nullability, персистентность, сеть и валидация остаются в движке.

Читайте эту страницу вместе со следующими материалами:

- [Скрипты Managed C#](../../how-to/scripting/managed-csharp.md) — полный контракт managed-authoring, generated project, async, синхронизации, runtime, packaging, платформ, диагностики и миграции.
- [Нативные скрипты C++](../../how-to/scripting/native-cpp.md) — модули скриптов C++20: сгенерированный API, сборка библиотек, загрузка, статическая линковка и упаковка.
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

## Почему одна сторона находит сущность, а другая нет

В [указателе API](../../reference/script-api/index.md) откройте группы методов `Game`
для `client` и `server`. В обеих есть `Critter? Game.GetCritter(ident crId)`.
Из сигнатуры видно, что метод может вернуть null. Область поиска зависит от того,
какие сущности доступны получателю вызова.

| Где выполняется вызов | Где идёт поиск | Как использовать результат |
|---|---|---|
| Сервер | `Server_Game_GetCritter` обращается к менеджеру сущностей. При нулевом ID, отсутствии или уничтожении персонажа возвращается null. | Отдельно проверьте полномочия инициатора. Получите [необходимые блокировки](../../how-to/scripting/lifecycle-and-concurrency.md) и ещё раз проверьте условия действия. |
| Клиент или Mapper | `Client_Game_GetCritter` ищет на текущей локальной карте. Только при отсутствии карты поиск идёт в группе вне карты. | Персонаж мог выйти из поля зрения клиента. Скройте метку до тех пор, пока представление персонажа снова не появится. |

Для действия с целью передайте её ID в [запросе](../../reference/scripting/remote-calls.md).
Клиентское представление существует в пределах одного экземпляра движка. Даже если
сервер нашёл персонажа, видимость, расстояние и право на действие нужно проверить
отдельно. Место для этих проверок показано в [примере действия](../../how-to/mechanics/validated-action.md).

В столбце **Runtime** указаны доступные роли, а в столбце **Исходник** есть ссылка
на нативную реализацию. В этом примере сравните `Source/Scripting/ClientGlobalScriptMethods.cpp`
и `Source/Scripting/ServerGlobalScriptMethods.cpp`. Точную запись вызова на выбранном
языке смотрите в API, сгенерированном для нужной роли при сборке игры. Метаданные
и расширения вашего проекта в справочник движка не входят.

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

1. **Общий runtime facade** — `Source/Common/ScriptSystem.h` и `.cpp` определяют независимые от backend `ScriptSystem`, `ScriptFuncDesc`, `ScriptFunc`, `FuncCallData`, `DataAccessor`, адаптеры нативных вызовов, init functions и карты типов.
2. **Реализации backend** — `Source/Scripting/AngelScript/` предоставляет compiler/runtime AngelScript, а `Source/Scripting/Managed/` — bridge Managed C# на встроенном Mono. `Source/Scripting/Native/` реализует опциональный backend на модулях C++20. У каждого backend свой build gate и индекс; несколько backend могут работать вместе.
3. **Видимые скриптам нативные методы** — файлы `Source/Scripting/*ScriptMethods.cpp` содержат функции `///@ ExportMethod`, сгруппированные по стороне runtime и типу receiver. Codegen читает эти аннотации и создаёт descriptors и wrappers методов.
4. **Core library и игровые скрипты** — `Source/Scripting/Managed/CoreScripts/*.cs` предоставляет переиспользуемую managed bridge library. Высокоуровневые gameplay-, GUI- и другие проектные библиотеки принадлежат подключающему проекту для любого backend; Engine больше не содержит AngelScript `CoreScripts`. Проекты выбирают исходники `.cs`, `.fos` и `.cppm`/`.ixx` через конфигурацию и baking скриптов/ресурсов.

Движок владеет переиспользуемым bridge. Подключающий проект владеет игровыми скриптами и выбирает включённые возможности через конфигурацию проекта, build presets и входы `.fomain`.

## `ScriptSystem`: независимая от backend диспетчеризация

`ScriptSystem` — C++ facade runtime, который используют клиент, сервер, Mapper, тесты и инструменты со скриптами. Основные обязанности:

- регистрация одного или нескольких `ScriptSystemBackend` через `RegisterBackend()`;
- сопоставление C++-типов с descriptors метаданных через `MapScriptTypes()` и `MapEngineType()` / `MapEngineDictType()`;
- инициализация модулей через `InitModules()`;
- поиск и вызов глобальных функций через `FindFunc()`, `CheckFunc()`, `CallFunc()` и `CallAdminFunc()`;
- хранение полученных от backend записей `ScriptFuncDesc` через `AddGlobalScriptFunc()`;
- запуск init functions, зарегистрированных через `AddInitFunc()`, по возрастанию приоритета внутри `InitModules()`;
- покадровая работа backend через `ProcessBackends()`.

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

Входы Managed и Native используют соответствующие пороги `ManagedScript.OverrunReportTime` и `NativeScript.OverrunReportTime` и те же две формы сообщений. Все backend подавляют эту диагностику, пока `BaseEngine::IsStartingUp()` возвращает true. Каждый Engine изначально находится в этом состоянии и ровно один раз вызывает `FinishStartingUp()`, когда начинает обслуживание: server — в конце `InitDoneJob`, client — в конце конструктора `ClientEngine`, а Mapper — в конце конструктора `MapperEngine`, поскольку продолжает инициализацию после общего client constructor. Setter и переход обратно в start-up отсутствуют; повторное завершение означает дублированный start path и бросает exception. Поэтому одноразовая загрузка shader, font, GUI, model и подобных ресурсов во время construction не выдаётся за responsiveness failure до того, как кто-либо вообще может ждать frame.

Первое превышение entry записывается сразу. Его повторы подсчитываются и попадают в лог одной строкой `Script overrun repeats: <entry> (repeats: <n> in <window>, execution overruns: <n>, lock wait overruns: <n>, execution: <max>, lock wait: <max>, total: <max>)`, когда закрывается их окно; окно начинается с одной минуты и удваивается после каждой сводки entry, которое продолжает превышать порог, до пятнадцати минут, а окно без повторов возвращает entry к немедленной записи. Сводка несёт максимумы учтённых повторов, поэтому строки вокруг entry, превышающего порог в каждом кадре, остаются читаемыми.

Журнал отслеживает до 256 разных обработчиков на экземпляр движка. Каждую минуту он освобождает места обработчиков без ожидающих записи повторов. Пока таблица заполнена, превышения остальных обработчиков записываются по отдельности. При штатном завершении движок один раз выводит оставшиеся сводки и указывает, сколько полных секунд прошло в каждом незавершённом окне. Окна журнала не зависят от буфера клиентских событий.

Profiling-сборки также показывают зоны методов Managed C# и JIT через Mono. Контракт инструментации описан в [диагностике Managed C#](../../how-to/scripting/managed-csharp.md#диагностика-и-debugging), а чтение capture — в [профилировании](../../how-to/quality/profiling.md#зоны-managed-скриптов).

AngelScript назначает IDs зарегистрированных object types лениво. Разные script contexts могут одновременно запросить один новый type, поэтому vendored runtime читает и инициализирует `asCTypeInfo::typeId` под reader/writer lock Engine и повторно читает значение после получения exclusive access. `AngelScriptTypeIdsAreLazilyAssignedAcrossThreads` запускает 16 native workers для 128 новых типов через публичный `asITypeInfo::GetTypeId()` и требует один одинаковый валидный ID для каждого типа.

Методы из `MethodDesc` вызываются через `ScriptGenericCall()`. Для изменяемого аргумента AngelScript передаёт в `FuncCallData` адрес переменной вызывающего кода. У `int32&` это адрес числа, у `Critter@&`, `int[]&` и `dict<int, int>&` — адрес ячейки, которая хранит дескриптор объекта. `ScriptGenericCall()` и семейство `Invoke` используют `GetArgAddress()` для изменяемых аргументов и `GetAddressOfArg()` для входных. При вызове из AngelScript в AngelScript `ScriptFuncCall()` передаёт адрес ячейки прямо в `SetArgAddress()`. Так следующий обработчик видит и замену всей коллекции.

При входе из другой среды `ScriptFuncCall()` владеет временной ячейкой коллекции до конца вызова. После успешного выполнения он копирует итоговое содержимое через `DataAccessor` тем же способом, что и результат функции. Если скрипт заменит коллекцию и выбросит исключение, временный дескриптор освободится без обратного копирования. Это правило касается преобразованных коллекций. Изменения по прямым ссылкам и побочные эффекты обработчика сохраняются. См. `AngelScriptCallShapes`, `GameInvokeOperations/ByNameWithRefArgs` и `AdvancedServerOperations/CustomEntityEventRefArgs`.

Когда включён `asEP_ALLOW_UNSAFE_REFERENCES`, AngelScript может откладывать освобождение receiver метода и аргументов до безопасной точки выражения. Компиляция short-circuit boolean обрабатывает отложенные параметры левого операнда после материализации его primitive-результата `bool` и до объединения branch bytecode. Иначе правый операнд может повторно использовать временный object slot и перезаписать сохранённый receiver без освобождения. `ScriptBuiltinsDeferredReceiverTemporaryIsReleased` покрывает сочетание property accessor и method call, которое проявило проблему при завершении GUI.

### Завершение AngelScript backend

`~AngelScriptBackend()` завершает runtime в фиксированном порядке: останавливает debugger endpoint, выполняет зарегистрированные cleanup callbacks, сбрасывает context manager, затем вызывает `asIScriptEngine::ShutDownAndRelease()`, пока script modules, object types, behaviours и backend links ещё существуют. Путь shutdown AngelScript вызывает `CallExit()` каждого модуля, деинициализирует globals, повторяет полные проходы GC до опустошения live set или прекращения прогресса, удаляет модули и сообщает об объектах, которые всё ещё нельзя уничтожить. Фиксированного предела проходов нет: script destructors могут создать ещё один конечный собираемый граф, которому потребуется следующий проход. Ничто из выполняемого здесь [не может менять мир](../../how-to/scripting/lifecycle-and-concurrency.md#обработчики-свойств-которым-нельзя-менять-мир). После освобождения engine backend сбрасывает `_meta`, `_scriptSys`, `_engine` и `_entityMngr`, затем выполняет post-cleanup callbacks.

Globals, delegates, script object handles, массивы, словари и GUI object graphs должны очищаться shutdown модулей, destructors, `ReleaseAllHandles` и AngelScript GC. Проектным скриптам не следует добавлять очистку `Game.OnFinish` / `EngineCallback_Finish` только для подавления shutdown diagnostics; если граф переживает shutdown, исправьте release или GC-enumeration владельца в нативном коде.

Удаление или выгрузка сущности очищает её callbacks событий и time events из `Entity::MarkAsDestroyed()`, поэтому проектным скриптам не нужен центральный реестр unsubscribe / `StopTimeEvent` для обычного lifetime сущности. Mutators сущности и entry points событий и time events assert или verify при вызове после `MarkAsDestroyed()`, чтобы попытка заново наполнить уничтоженную сущность показывала stack trace места ошибки. Во время `ServerEngine::Shutdown` / `ClientEngine::Shutdown` движок также выполняет `UnsubscribeAllEvents()` и `ClearAllTimeEvents()` для глобальной сущности engine и всех живых сущностей до `DestroyAllEntities()`. Проектные скрипты не должны вручную вести unsubscribe, global-clear или `StopTimeEvent` cleanup в `Game.OnFinish` только ради тишины GC; там нужен только функциональный teardown.

Destroyed entities также отклоняются на script-to-native boundary. `NativeDataCaller::ConvertArg` отвергает destroyed entity, переданную аргументом в любой обычный `///@ ExportMethod`, а перед этим проверяет её cover. На сервере uncovered destroyed handle поэтому сообщает actionable fault отсутствующего cover, а всё ещё covered handle, который caller уничтожил и продолжил использовать, сообщает fault destroyed argument. На клиенте cover validation отсутствует и возможен только второй вариант. Cover живого аргумента `ConvertArg` не проверяет: это делает сам нативный метод, если cover ему нужен. Destroyed entities внутри массива или словаря он тоже не отвергает: их должен пропустить сам нативный метод.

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

`Source/Scripting/AngelScript/AngelScriptEntity.cpp` регистрирует script object types для сущностей движка, components, property accessors, типов entity events и dispatch методов. Он соединяет сгенерированные метаданные с регистрационными вызовами AngelScript, чтобы скрипты работали с critters, items, maps, locations, players, prototypes, abstracts, statics, holders и property-backed components через видимые скриптам имена. Handle компонента или события удерживает свою сущность в памяти так же, как handle самой сущности; без подсчёта ссылок обходятся только handles `Game`.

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

Для instance methods сущности dispatch AngelScript проверяет receiver до входа в тело нативного метода. `Entity_MethodCall` вызывает `CheckScriptEntityReceiver`, который проверяет серверный synchronization cover и destroyed state сущности `self`. Для `Game` в роли receiver cover не нужен: её методы сами берут блокировку `Game`, когда она им нужна. Не добавляйте entry-only `ValidateEntityAccess(self)` и не повторяйте проверку receiver перед обычным чтением. Далее в теле проверяйте cover только у сущности, которая пришла извне, например у аргумента или держателя, а после вызова, запускающего скрипты, снова спрашивайте `IsDestroyed()` ([время жизни и покрытие сущностей](../../contributing/coding-contracts/entity-lifetime.md)). Если покрытая сущность должна сохранить собственный lock при detach или reparent, используйте сохраняющий cover и идемпотентный `EnsureEntitySynced(...)`: он сохраняет уже имеющийся caller cover, никогда не освобождает и не паркуется на нём и не может получить пропущенную dependency.

Dispatch Managed C# также проверяет доступ к entity receiver до входа в нативный код через обе ABI методов и событий. Подписка на событие проверяет и свою целевую сущность. Поэтому uncovered server receiver сообщает ошибку на границе скрипта: нативный код за ней полагается на cover и сам ничего не проверяет; cover за вызывающего не приобретается. Для `Game` в роли receiver, как и в AngelScript, cover не нужен. См. [серверную синхронизацию Managed C#](../../how-to/scripting/managed-csharp.md#серверная-синхронизация-сущностей).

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

При отрисовке части изображения и при заполнении области повторяющимся рисунком
из `SpriteSheet` движок берёт текущий кадр из атласа и эффект самого `SpriteSheet`.
За один вызов все плитки используют один и тот же кадр.

`Game.GetTextLines` считает полные строки. Для первой нужна высота строки шрифта,
для каждой следующей — шаг строки с учётом межстрочного интервала, который может
быть отрицательным. При `FontFlag::AlignBottom` параметр `TextFormat.SkipLines`
убирает последние строки после переноса текста, до обрезки по высоте. Если
оставшийся текст не помещается, с флагом `FontFlag::KeepTail` видны его последние
строки, а по умолчанию — первые.

## Паритет backend и владение

Независимые от backend метаданные и поверхность нативных export общие, но синтаксис языков и механика runtime не взаимозаменяемы:

| Контракт | AngelScript | Managed C# | Native C++ |
|---|---|---|---|
| Включение | `FO_ANGELSCRIPT_SCRIPTING` | `FO_MANAGED_SCRIPTING` | `FO_NATIVE_SCRIPTING` |
| Миграции документов | `Rename`/`Transform`/`Remove`, глобальный callback с атрибутом и `bool`, `T&inout`, `const DatabaseDocument&inout` | те же общие правила, статический callback с атрибутом и `bool`, `ref T`, `DatabaseDocument` | нет; ими владеет языковой backend |
| Исходники проекта | проектные модули `.fos` | проектные модули `.cs` | проектные модули `.cppm` и `.ixx` |
| Результат компиляции | запечённый bytecode AngelScript | target assemblies и generated `.gen.cs`, `.gen.csproj`, `.gen.sln` | разделяемая библиотека на роль и цель или библиотека, слинкованная в исполняемый файл |
| Инициализация | `[[ModuleInit]] void` | static `void` или `Task` с `[ModuleInit]` | экспортируемая `<Stem>Init(ModuleContext&)` и `ModuleContext::AddInitFunc` |
| Свойство типа `int32[]` | `int[]` | `List<int>` | `std::vector<int32_t>` |
| Изменяемый аргумент `int32=>int32&` | `dict<int, int>&` | `ref Dictionary<int, int>` | `std::map<int32_t, int32_t>&` |
| Результат `Fire` у скриптового события | `EventResult` | `EventResult` | `bool`, где `true` означает `StopChain` |
| Снятие подписки | Функция внутри экземпляра AngelScript | Равный делегат в той же среде | Идентификатор, выданный хостом при подписке |
| Приостановка | транзитивный `[[Async]]` и `Game.Yield` | `Task`, `await` и `ScriptTask.Delay` в synchronization context backend | нет; обратный вызов выполняется до конца |
| Доказательство синхронизации | runtime cover operations и validation атрибутов AngelScript | `[RequiresCover]`, `[ProvidesCover]`, `[PreservesCover]`, `CoverReach`, runtime checks и Roslyn-диагностики `FOSYNC` | runtime-проверки cover |
| Владение runtime | движок AngelScript, модули, contexts и GC | один Mono runtime процесса плюс load contexts backend, scheduler queues, handles и managed GC roots | библиотека, загруженная один раз на процесс, с состоянием модулей на каждый движок |
| Native interop | зарегистрированные AngelScript calls и contexts VM | единый generated indexed ABI для scalar/value hot paths и boxed fallback для complex values | таблица C-функций с индексами по манифесту роли, закодированные значения и прямое чтение простых свойств |

У события из `///@ Event` владелец, аргументы и их изменяемость попадают в `EntityEventDesc`. AngelScript регистрирует объявления при привязке метаданных. `ManagedScriptBaker` и `NativeScriptBaker` строят обёртки по манифестам соответствующей роли. Оба манифеста включают в хеш сигнатуры методов и событий из `MakeScriptTypeSignature` и `MakeScriptArgsSignature`, включая вложенные сигнатуры обратных вызовов. Отдельно учитываются допустимость пустого результата, передача владения и признак `Exported`. Событие с этим признаком порождает только движок.

Чтение хранимой коллекции даёт отдельное значение. Чтобы сохранить изменения, присвойте его обратно изменяемому свойству. При вызове события с изменяемым аргументом каждый обработчик получает результат предыдущего, а вызвавший код получает итог даже при `StopChain`. Обновление свойства, из которого когда-то прочитали коллекцию, остаётся отдельной операцией.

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
- `CompileAngelScript` зависит от `CodeGeneration`, поэтому видимые скриптам сгенерированные метаданные актуальны до компиляции.
- `FO_MANAGED_SCRIPTING` создаёт standalone `${FO_DEV_NAME}_ManagedScriptBaker`, интеграции `CompileManagedScripts`, `SetupManagedRuntime` и `PrepareManagedRuntimePayload`. `CompileManagedScripts` зависит от `CodeGeneration` и компилирует assemblies каждого настроенного resource pack/target из `ManagedScript.Dirs`, `ManagedScript.ExtraSources`, references и analyzers.
- `FO_NATIVE_SCRIPTING` не добавляет цели компиляции: библиотеки ролей собирает baker `NativeScript` внутри `BakeResources`. Библиотека статически слинкованной роли собирается ещё и вместе с исполняемыми файлами.
- `BakeResources` и `ForceBakeResources` также зависят от code generation и запускают baker app проекта.

Компиляция скриптов и запекание ресурсов находятся рядом, но не тождественны. Компиляция создаёт bytecode и runtime inputs; baking упаковывает ресурсы и метаданные для runtime. Запекание ресурсов описано в [Baking Pipeline](../content-pipeline/baking.md).

## Корни Managed и native scripting

`Source/Scripting/Managed/` — реализованный backend C#; его полный operational contract описан в [Скриптах Managed C#](../../how-to/scripting/managed-csharp.md). Устаревшие интерфейсы `Source/Scripting/Mono/`, `FO_MONO_SCRIPTING`, `CompileMonoScripts` и `BuildTools/compile-mono-scripts.py` больше не существуют.

`Source/Scripting/Native/` реализует опциональный backend на модулях C++20 под `FO_NATIVE_SCRIPTING`. Написание модулей, сборку, загрузку, упаковку и устройство границы описывает руководство [Нативные скрипты C++](../../how-to/scripting/native-cpp.md). Место backend в скриптовом слое:

- `NativeScriptBaker` работает после Metadata baker. Он генерирует модуль `NativeApi` каждой роли по запечённым метаданным, компилирует модули `.cppm` и `.ixx` своего пакета и записывает в запечённые ресурсы по одной библиотеке на роль.
- Server, Client и Mapper загружают библиотеку своей роли через `InitNativeScripting` после остальных backend и до инициализаторов модулей. Роль может и слинковать свою библиотеку статически.
- Библиотека обращается к движку только через таблицу C-функций из `Sdk/NativeScriptAbi.h`. Она не включает заголовков движка и не зависит от его layout. `NativeScriptBackend::Start` отклоняет библиотеку с другими ABI, версией совместимости, ролью, манифестом или запеканием до запуска кода модулей.
- События, script functions, обратные вызовы свойств и обработчики remote calls библиотеки — это входы в скрипты: `BaseEngine::RunScriptContext()` даёт каждому на сервере вложенный контекст синхронизации и сообщает о превышении `NativeScript.OverrunReportTime`.
- Библиотека роли Server может также владеть хуками видимости `ServerEngine::Hooks`, которые только читают состояние.

Native и языковые backend используют общие реестры событий и global functions. Remote handler, зарегистрированный как `Fallback`, можно занять через `BaseEngine::RemoteCallHandlerMode::OverrideFallback`; повторная authoritative claim завершается ошибкой. Remote call, объявленный в нативном модуле, принадлежит библиотеке принимающей роли: `NativeScriptBackend::Start` отклоняет Server- или Client-библиотеку, оставившую такой входящий вызов без handler, а Managed backend отклоняет attributed method для него ([Удалённые вызовы](../../reference/scripting/remote-calls.md#контракт-binding-нативных-модулей)). Native-модули объявляют metadata обычными script tags без префикса, и Metadata baker читает их из `.cppm` и `.ixx` как любой исходник скриптов; `Export*` остаётся зарезервированным для исходников Engine.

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
- `Source/Tests/Test_NativeScripting.cpp` — нативный манифест, генератор, SDK против хоста в одном процессе и отказ несовместимым библиотекам.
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
- Baker, библиотека и граница Native: `Source/Tools/NativeScriptBaker.*`, `Source/Scripting/Native/` и [Нативные скрипты C++](../../how-to/scripting/native-cpp.md).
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
2. Скомпилируйте каждый включённый backend: `CompileAngelScript` для AngelScript, `CompileManagedScripts` для Managed C# и `BakeResources` для нативных модулей.
3. Запустите самые узкие затронутые script tests. Для AngelScript начинайте с `Test_AngelScriptAttributes`, `Test_AngelScriptBaker` и `Test_AngelScriptCall`; для Managed C# — с `Test_ManagedScriptBaker`, managed core/analyzer tests и затронутых `BuildTools/tests/test_managed_*.py`; для нативных скриптов — с `Test_NativeScripting`. Для независимых от backend изменений запускайте общие method/entity tests.
4. Для nullable-изменений выполните analyzers, описанные в [Nullability.md](../../../Nullability.md).
5. Для изменений server/client/mapper methods проверьте runtime-путь стороны-владельца; одной компиляции недостаточно.
6. Обновляйте [карту методов скриптового API](../../reference/script-api/method-ownership.md) при добавлении, удалении или содержательной перегруппировке файлов экспортируемых методов.
