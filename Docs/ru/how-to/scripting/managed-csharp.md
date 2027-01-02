---
layout: default
title: Скрипты Managed C#
locale: ru
document_id: managed-csharp-scripting
permalink: /Docs/ru/how-to/scripting/managed-csharp.html
---

# Скрипты Managed C#
<!-- docs-translation: {"document_id":"managed-csharp-scripting","locale":"ru","source_path":"Docs/en/how-to/scripting/managed-csharp.md","source_sha256":"da021de63af262bbac1ecd1beb9267add970755d476c0468dcc352328a072162"} -->
> Принадлежащее движку руководство Managed C#; игровые модули и политика принадлежат подключающему проекту.

## Статус контракта

Managed C# встраивает Mono и компилирует скрипты настроенным .NET SDK для сервера, клиента, Mapper, bakers и тестов. Он использует общие backend-neutral метаданные с AngelScript и с опциональным backend [нативных скриптов C++](native-cpp.md), который добавляет к скриптам C# модули C++20.

Подключающий проект выбирает скриптовый backend при конфигурации. Для полностью managed-проекта включите `FO_MANAGED_SCRIPTING` и отключите `FO_ANGELSCRIPT_SCRIPTING`. Наличие каталога исходников само по себе не включает backend: project configuration, resource packs, generated metadata, script sources, packages и tests должны совпадать.

Используйте это руководство вместе со следующими страницами:

- [Скриптовый runtime](../../explanation/scripting-runtime/) — backend-neutral façade и сравнение с AngelScript;
- [Жизненный цикл и конкурентность скриптов](lifecycle-and-concurrency.md) — общие правила lifecycle для всех backend;
- [Удалённые вызовы](../../reference/scripting/remote-calls.md) — wire contract;
- [Сгенерированный API и метаданные](../../reference/metadata/) — граф зависимостей от исходника до generated output;
- [Упаковка](../release/packaging.md) и [Client Updater](../../explanation/runtime/client-updater.md) — доставка.

## Владение и layout исходников

Движок владеет следующими поверхностями:

- `Source/Scripting/Managed/ManagedRuntime.*` — process-wide запуск Mono и подключение native threads;
- `ManagedScriptBackend.*` — экземпляр backend, assembly load context, marshalling, callbacks, events, remote calls, exceptions и shutdown;
- `ManagedPInvokeTable.*` и `BuildTools/generate_pinvoke_table.py` — регистрация native interop shims;
- `CoreScripts/*.cs` — переиспользуемое пространство имён `FOnline`, attributes, helpers синхронизации, async scheduler, invoke/remote-call bridge, verify и helpers value types;
- `ManagedHost/ManagedLoadContextHost.cs` — изоляция assemblies для каждого backend;
- `Analyzers/FOnline.Analyzers.csproj` — compile-time анализ synchronization cover сущностей;
- `Source/Tools/ManagedScriptBaker.*` — генерация project/API и assemblies.

Проект владеет игровыми скриптами/пространством имён, своими attributes/registrars, высокоуровневыми библиотеками (включая GUI), выбором пакетов, analyzers, tests и release qualification. Прежняя высокоуровневая AngelScript CoreScripts принадлежит проекту; не возвращайте её в Engine в виде C#.

## Настройка backend

`FO_MANAGED_SCRIPTING` включает runtime, backend, baker, тесты CoreScripts и wiring приложений. Он независим от `FO_NATIVE_SCRIPTING` и `FO_ANGELSCRIPT_SCRIPTING`. Обычно проект поставляет один языковой backend и при необходимости добавляет рядом нативные модули; оба языковых backend включают для постепенного переноса и тестов cross-backend invocation.

Настройки группы `ManagedScript` определяют generated project. Группа `Script` содержит переключатели работающих скриптов:

| Настройка | Контракт |
| --- | --- |
| `ManagedScript.ProjectName` | Базовое имя generated solution и project. |
| `ManagedScript.MsBuild` | Команда сборки generated project. |
| `ManagedScript.Dirs` | Source roots для top-level `.cs`; обычно Engine CoreScripts и проектные скрипты. |
| `ManagedScript.GeneratedDir` | Необязательный каталог generated project; пустое значение выбирает `GeneratedSource/Managed` в build tree. |
| `ManagedScript.ExtraSources` | Дополнительные inputs вида `target,path`. Target — `Server`, `Client`, `Mapper` или `*` для всех трёх; запись другого вида останавливает baking. |
| `ManagedScript.ExtraReferences` | Дополнительные references вида `target,reference` с теми же targets. |
| `ManagedScript.Analyzers` | Проекты Roslyn analyzer, включённые в generated build. |
| `ManagedScript.AnalyzerPackages` | NuGet packages Roslyn analyzer в виде точных пар `name,version`. |
| `ManagedScript.AdditionalFiles` | Файлы конфигурации analyzer, передаваемые как MSBuild `AdditionalFiles`. |
| `ManagedScript.AnalysisLevel` / `AnalysisMode` | Необязательные overrides analysis level/mode SDK. |
| `ManagedScript.DisableAnalyzers` | По умолчанию `False`. `True` добавляет `RunAnalyzers=false` в проект скриптов: ни один Roslyn-анализатор не запускается, и диагностики не гейтят сборку; это обмен гейта на время сборки, managed host он не затрагивает. Смена значения перегенерирует проект и перекомпилирует скрипты. |
| `ManagedScript.DataSectionStringLength` | По умолчанию `0`: все строковые литералы остаются в куче строк. Положительное значение переносит литералы длиннее этого числа знаков в секцию данных, см. [строковые литералы и предел кучи](#строковые-литералы-и-предел-кучи). Смена значения перегенерирует проект и перекомпилирует скрипты. |
| `ManagedScript.PatchPointWeaver` | Необязательный путь к Engine-проекту weaver точек подмены. При заданном значении методы серверных и клиентских скриптов обрабатываются при компиляции; Mapper не обрабатывается. |
| `Script.ManagedServerPatchesEnabled` / `Script.ManagedClientPatchesEnabled` | Разрешение применять патчи отдельно на сервере и клиенте; оба значения по умолчанию `false`. Каждый клиент читает собственный переключатель. Стоимость вплетённых точек от них не зависит. |
| `Script.ManagedDeepTrackEntityWrappers` | Opt-in shutdown diagnostics с именами живых entity wrappers; обычный счётчик активен всегда. |

Пакеты `Managed` включают Engine `CoreScripts`, игровые исходники и их `///@` metadata. Выбор assembly, target, pack и metadata образует один контракт; отдельный project с другими входами его не проверяет.

## Generated project и assemblies

`ManagedScriptBaker` создаёт target API, один SDK-style project и solution в настроенном generated directory. Файлы содержат `.gen`, generated banner и nullable directive; устаревшие удаляются. Не правьте/коммитьте outputs, если проект явно не считает их авторскими inputs.

Generated project включает nullable analysis, warnings as errors, стиль движка, настроенные analyzers и sources/references выбранных assembly и runtime target. Генерация API покрывает:

- Engine settings, доступные target, enums, value types, entities, prototypes, fixed types и dynamic ref types;
- scalar, array, list, dictionary и поддерживаемые dict-of-list формы properties;
- methods, overload identities, mutable arguments, callback delegates и events;
- sender facades remote calls и регистрацию inbound handlers;
- native ref-type wrappers с явным управлением ссылкой, когда borrow живёт дольше вызова.

Неподдерживаемые types/members останавливают baking через `ManagedScriptBakerException` до gameplay.

`Domain.Name` создаёт `Settings.Domain.Name`; ключи вроде `Android.GradleDependency.Sample` добавляют вложенные классы с read-only свойствами. Runtime keys не меняются. Пустые сегменты или коллизии после C# escaping останавливают baking; одинаковый ключ создаёт одно свойство.

### Проверки компилятора

Generated script projects всегда задают `Nullable=enable`, `CheckForOverflowUnderflow=true`,
`TreatWarningsAsErrors=true` и `EnforceCodeStyleInBuild=true`. Managed host и принадлежащие движку
C#-проекты также включают проверку переполнения. Необязательные настройки analysis level/mode,
analyzers и additional files расширяют базовый профиль script project.

Целочисленная арифметика и сужающие приведения за пределами диапазона назначения бросают
`OverflowException`. Runtime compiler использует тот же checked по умолчанию для fragments и live
patches. Ограничивайте `unchecked` выражениями, чей контракт намеренно включает оборачивание или
усечение битов, например хеш или упакованный битовый шаблон RGBA. Конструктор `ucolor` упаковывает
маскированные байты сразу беззнаковой арифметикой, сохраняя младший байт каждого компонента.
Арифметика floating point сохраняет правила IEEE 754 и может давать NaN или infinity; проверяйте
конечность числа на соответствующей границе инварианта.

У каждой роли одна assembly: `<Pack>.Server.dll`, `<Pack>.Client.dll` и `<Pack>.Mapper.dll`. Все они собираются для `net10.0`, framework поставляемого runtime. MSBuild intermediates находятся в `Assemblies/<Target>Assemblies/`; опубликованные entry assemblies и соседние зависимости — в ресурсах пакета `Assemblies/Assemblies-<target>/` (`server`, `client`, `mapper`). Runtime/packaging читает эти ресурсы; очистка устаревших outputs удаляет intermediates.

Каждая цель компилируется с `TRACE` и символом своей роли, `SERVER`, `CLIENT` или `MAPPER`, поэтому `#if SERVER` не пускает серверный код в клиентскую assembly. `ManagedScript.DefineConstants` перечисляет символы проекта, которые каждая цель определяет дополнительно. Поставочный sub-config может очистить такой символ, например охраняющий инструменты разработки, и тогда охраняемый код не попадёт ни в одну из трёх assemblies. Запись должна быть идентификатором C# и не может повторять `TRACE` или символ роли; managed host этих символов не получает.

Каждая цель встраивает свой portable PDB, поэтому кадры скриптов несут файл и строку. Клиентская assembly попадает к игрокам, поэтому её цель никогда не несёт ссылок SourceLink на репозиторий, встроенных неотслеживаемых исходников и ревизии исходников в informational version. `ManagedScript.ClientDebugSymbols = False` дополнительно собирает её с отдельным portable PDB, который не попадает ни в один resource pack, и в поставляемом клиенте не остаётся путей к исходникам, имён локальных переменных и номеров строк; сервер и маппер свои символы сохраняют. Тогда её кадры выглядят как `<pack>.Client!0x<token>+IL_0x<offset>`, а MVID сборки попадает в таблицу `Modules:` trace. Bake пишет PDB и копию assembly в `Assemblies/ClientSymbols-server/`, server package хранит их в `ClientSymbols/Managed/`, а [`symbolize_stack.py`](../../reference/helper-cli/commands.md#entry-helper-cli-symbolize-stack-3fc5a73901) разрешает кадры до метода, файла и строки.

`ManagedScript.PatchPointWeaver` запускает Engine Mono.Cecil tool на промежуточных server/client assemblies после компиляции, до копирования/упаковки. Исходники и inputs weaver вызывают перекомпиляцию и повторную обработку; уже обработанные assemblies пропускаются. Инструмент не поставляется как script dependency.

Компоненты свойств создают Has и доступ к полям для сущностей и их прототипов; см. [авторинг и миграцию компонентов](../content/prototype-format.md#компоненты-свойств). Механизм не ограничен предметами.

### Строковые литералы и предел кучи

Куча строк одной сборки .NET вмещает не больше 16 МБ. Литералы лежат в ней в UTF-16, и сборка скриптов, которой нужно больше, не компилируется с ошибкой `CS8103`. Пути, которые компилятор подставляет в аргументы `[CallerFilePath]`, тоже занимают место, поэтому одни и те же скрипты собираются в рабочей копии с коротким путём и не собираются с длинным. `ManagedScript.DataSectionStringLength` включает для всех целей скриптов возможность компилятора `experimental-data-section-string-literals`: литералы длиннее заданного числа знаков хранятся в UTF-8 в секции данных.

Каждому перенесённому литералу компилятор создаёт отдельный вложенный тип внутри `<PrivateImplementationDetails>`, а строку декодирует при первом чтении. Поэтому низкий порог добавляет в сборку много типов. Выбирайте самый высокий, при котором в куче остаётся достаточно места, а в сборке, которой перенос не нужен, оставляйте `0`. Перенесённые литералы не интернируются, сравнивайте строки по значению.

CoreScripts перебирает типы скриптов через `ScriptTypes.GetAll`, который эти хранилища пропускает. Запуск не декодирует литералы, а очистка статических полей не сообщает о них. Код проекта, который обходит `Assembly.GetTypes()`, видит типы-хранилища и должен их учитывать.

## Форма авторского кода

Используйте пространство имён проекта и импортируйте `FOnline` для сгенерированных типов. CoreScripts используют file-scoped `namespace FOnline;`; игровые domain types принадлежат другому пространству.

Сгенерированные reference/entity API различают nullable значения как часть script/native контракта. Ожидаемое отсутствие обрабатывайте веткой; нарушение инварианта — через `Invariant.Verify` или `Invariant.VerifyNotNull`. Managed-ссылки на сущности не владеют их persistence или lifetime.

Написанные вручную managed-члены используют PascalCase при любом уровне доступа,
включая private fields (`Continuations`, а не `_continuations`). Подчёркивания
могут разделять сегменты с заглавной буквы или цифры, но не начинать и не завершать
имя. Поле, необходимое рядом со свойством, получает самостоятельное осмысленное
имя, например `RecordedGlobally` за `GlobalCount`, вместо маркера доступа.
Локальные переменные и параметры сохраняют установленные camelCase conventions.

Две принадлежащие Engine поверхности сохраняют другое написание: видимые скриптам
value types повторяют native API (`ipos.x`, `hstr()`, `timespan.milliseconds`), а
`ManagedScriptBaker` генерирует служебные имена с `_` (`_entityPtr`,
`__event_OnStart`), чтобы избежать коллизий со свойствами embedding project.
Не применяйте правило написанных вручную членов к этим генерируемым именам.

Для аргумента `place` конструкторов `timespan` и `synctime` используйте
`TimePlace.Nanoseconds`, `TimePlace.Microseconds`, `TimePlace.Milliseconds`
или `TimePlace.Seconds`, например `new timespan(100, TimePlace.Milliseconds)`.
Константы сохраняют native-коды единиц `0`, `1`, `2` и `3`; конструкторы с одним
аргументом по-прежнему принимают наносекунды для `timespan` и миллисекунды для `synctime`.

Методы, которые native backend разрешает через `[CallableByEngine]`, имеют доступ
`internal`, хотя Mono lookup умеет находить непубличные методы. Это входы
dispatcher, а не обычные вспомогательные методы для прямого вызова; изменения
учитывают контракт владельца dispatcher, синхронизации и времени жизни callback.
`FOENTRY002` анализаторов движка сообщает о таком методе и любом другом методе,
который движок вызывает или регистрирует через attribute, если он не `internal`;
`FOENTRY001` отдельно сообщает о прямых вызовах entry points, привязанных к
dispatcher, например handlers `[Event]`. См.
[Анализаторы контрактов движка для проектов на Managed C#](../project/engine-contract-analyzers.md).

У каждого backend изолированный load context, но gameplay state требует явного per-engine owner: `Game`, entity, property или ref type. Static constants и immutable type metadata допустимы; mutable caches, registries, timer gates и collections не получают владение от C# static fields.

Используйте фиксированные сообщения и динамический context в Engine verification helpers. Локализуйте в проекте весь player-visible текст исключений и логов.

## Инициализация и attributes

До module initialization `Initializator.InitializeEarly` отвергает объявленные `async void`, регистрирует Engine attributed functions и remote calls, затем запускает проектные методы `[ScriptFuncRegistrar]`. Registrars статические, без аргументов и возвращают `void`; их проектные attributes должны разрешаться через bake-time reflection.

`ScriptFuncRegistration.RegisterAttributedScriptFuncs(attributeType, attributeName)` возвращает зарегистрированные функции с их именами вида `Type::Method`. Проект, который сам запускает такие функции, например названные в свойствах предметов, может сохранить делегаты и вызывать `ScriptFunc.InvokeEntry(func, args)`. Такому вызову не нужен поиск по имени. Функция выполняется как отдельный вход в скрипт, так же как при вызове из Engine: на сервере блокировки, которые она берёт или отпускает, не меняют покрытие вызывающего кода. Завершения `Task<T>` вызов дожидается и возвращает его значение. `Task` после первого незавершённого `await` продолжается сам. Исключение функции доходит до вызывающего кода без изменений.

`Initializator.Initialize` запускает static constructors, затем статические методы `[ModuleInit(priority)]` без аргументов по возрастанию priority. Они возвращают `void` или `Task`; задачи ожидаются в private synchronous continuation context. Null task является ошибкой.

Managed marker attributes соответствуют ролям Engine dispatcher, а не обычным direct calls:

- `[Event]` для event handlers;
- `[TimeEvent]` для callbacks time events;
- `[PropertyGetter]` и `[PropertySetter]`;
- `[ServerRemoteCall]`, `[ClientRemoteCall]` и `[AdminRemoteCall]`;
- `[ItemInit]`, `[CritterInit]`, `[MapInit]` и `[LocationInit]`;
- зарегистрированные проектом markers;
- `[CallableByName]` для functions, намеренно доступных named invocation.

Чтобы вызывать статические вспомогательные методы через экземпляр, используйте обычные extension methods языка C#; отдельный маркер движка не требуется. Анализатор sync-cover применяет атрибуты покрытия объявления, включая атрибуты параметра `this` и возвращаемого значения, и к форме `receiver.Method()` ([два атрибута](https://github.com/cvet/fonline/blob/master/Docs/SyncCoverAnalysis.md#the-two-attributes)).

Generated event wrappers отвергают handler без `[Event]` до создания native subscription. Named calls также закрыты по умолчанию: `Game.Invoke` и administrative dispatch принимают только явно отмеченные functions и подходящий allowlist.

Component callbacks восстанавливают имена metadata с точкой; плоские имена сохраняют подчёркивания.
Фазы следуют [контракту lifecycle](lifecycle-and-concurrency.md).

## Events, callbacks, timers и named calls

Только движок может вызвать событие с пометкой `ExportEvent`, например `Game.OnStart`. Сгенерированная обёртка C# даёт доступ только к управлению подписками. Движок отклоняет попытку вызвать такое событие из скрипта как при передаче аргументов через кадр, так и при их упаковке в объекты. Проект может объявить собственное событие через `///@ Event`. Например, [система запуска тестов](../project/script-test-harness.md) подписывается на запуск сервера через `Game.OnStart.Subscribe(StartTesting)`, объявляет `///@ Event Server Game OnTestingInit()` и вызывает `Game.OnTestingInit.Fire()`, когда можно регистрировать тесты.

Подписки хранит нативная сущность. Повторная подписка с равным делегатом сохраняет одну регистрацию. Вызвать `Unsubscribe(handler)` можно через любую обёртку той же сущности. Используйте этот вариант для снятия отдельного обработчика модуля. Вызов `UnsubscribeAll()` снимает **все** подписки данного экземпляра Managed на это событие этой сущности, включая подписки из других модулей C#. Подписки AngelScript, нативных скриптов C++ и самого движка сохраняются. Перед каждым вызовом события движок делает снимок подписок, поэтому изменения из обработчика вступают в силу при следующем вызове. При уничтожении сущности движок удаляет все её подписки.

Сгенерированные обёртки событий принимают обработчики, которые возвращают `void`, `Task`, `EventResult` или `Task<EventResult>`. Если `Task` ещё выполняется, диспетчер включает наблюдение за ошибками задачи и переходит к следующему подписчику. В случае `Task<EventResult>` он дожидается результата, чтобы решить, продолжать ли вызов подписчиков. Используйте `Task<EventResult>`, если после `await` обработчик может использовать или уничтожить переданный ему объект так, что последующие подписчики уже не должны его получить.

Синхронные обработчики изменяемых списков и словарей следуют [контракту обратной записи коллекций](#изменяемые-коллекции-событий).

Time-event API принимают synchronous delegates и generated async delegates, возвращающие `Task`. Identity delegate является частью регистрации: остановка time event отдельно созданным delegate не находит существующий callback. Незавершённый callback task сохраняет событие зарегистрированным и приостановленным до окончательного завершения, исключая пересечение с собственным следующим запуском. Интервал повтора начинается после завершения; интервал и payload можно менять во время await. Изменения TimeEventContext после await применяются при завершении. Repeat/cancel меняет будущее расписание и не отменяет уже запущенный task.

Entity-only post-set реакции могут возвращать `Task`; value-transforming setters с `ref` arguments и property getters остаются synchronous, потому что native caller нужен результат до возврата.

Inbound remote-call handlers могут возвращать `void`, `Task` или `Task<T>`. У remote call нет wire result, поэтому незавершённые tasks наблюдаются без блокировки network/client pump; значение `Task<T>` игнорируется. Named script function с non-generic `Task` использует ту же async boundary. `Task<T>` named function остаётся synchronous, когда native code нужен `T`.

RPC dispatch и ожидающие временные события используют единое владение `FuncCallData::Completion` и реестр backend. Прямой Task-returning RPC-делегат передаёт фактическую Task; `Task<T>` регистрируется с объявленным результатом Task, поскольку RPC не возвращает wire-результат. Асинхронный делегат обходит Action-adapter и без владельца мониторинга; синхронный сохраняет typed-путь. По умолчанию completion выполняется в скриптовом контексте. Включать `CompletionOnAnyThread` можно только для callback с detached-состоянием; учёт RPC использует это разрешение, чтобы завершённая Task не оставалась pending из-за занятого script pump. Локальный gate backend закрывает фоновый вход при `BeginBackendTeardown` до освобождения native-состояния. Временные события сохраняют завершение в контексте и собственную политику Stop/Repeat/count.

Мониторинг входящих серверных RPC удерживает владельца завершения до фактического окончания возвращённой task, включая успех, ошибку и отмену. Незавершённые tasks не блокируют dispatch. Backend teardown явно освобождает оставшихся владельцев; конкурентное или позднее завершение освобождает каждого не более одного раза. [Политика RPC](../../reference/scripting/remote-calls.md#мониторинг-времени-выполнения-и-отключение) задаёт пороги возраста/количества и разрыв транспорта; она не отменяет task и не откатывает её эффекты.

Аргументы callback и remote call сохраняют форму metadata: native `any[]` поступает как `List<any>`, а `string=>any` — как `Dictionary<string, any>`. Bridge не превращает их в `List<object>` или строковый словарь; указывайте точные generated types.

Методы `[CallableFromNative]` регистрируются под именем `TypeName::MethodName`. Обработчики `[TimeEvent]` регистрируются под тем же именем для native-поиска именованных таймеров и восстановления снимков. Аргументы и результаты `List<T>` и `Dictionary<K,V>` используют Engine descriptors массивов и словарей, когда типы элементов, ключей и значений относятся к поддерживаемым простым типам Engine. Native-регистрация разрешает `K=>V` до синтаксиса массива; словари со значениями-коллекциями остаются за пределами этого callback bridge. Регистрация аргументов по ссылке сейчас поддерживает встроенные delegates `(Critter, Critter, ref string)`. `Test_ManagedScriptRuntime.cpp` проверяет эти вызовы через настоящие скомпилированные assemblies, включая аргументы и возвращаемые значения словарей.

## Async и планирование continuations

`ScriptTask.Delay(milliseconds)` (или `ScriptTask.Delay(timespan)`) из `CoreScripts/ScriptTask.cs` — managed-аналог приостановки скрипта. Он завершается через Engine time event и продолжается через принадлежащий backend `ScriptSynchronizationContext`. Не используйте `async void`; возвращайте `Task` или `Task<T>`, чтобы движок мог наблюдать completion и faults.

Каждый backend владеет отдельной очередью continuation. `BaseEngine::FrameAdvance` обрабатывает только свои backend после освобождения frame-property lock. Каждая продолженная continuation снова входит в свой Engine через `RunScriptContext`; на сервере это создаёт новый synchronization context. Новая continuation ждёт следующего frame, поэтому yielding loop не может занять весь текущий frame.

`Post` поднимает atomic ready flag backend, пока scheduler открыт; idle frame не входит в managed code ради проверки пустой очереди. Частично прерванный pump повторно сигнализирует об оставшейся работе для следующего frame. При shutdown scheduler закрывается до unbind, поэтому поздний post не обращается к освобождённому backend. `Native.GetAndResetContinuationPumps` даёт interop tests счётчик входов в pump.

Synchronous native-result callbacks и module initialization используют private continuation queue и обрабатывают только continuations собственного await. `ScriptTask.Delay` в таком контексте запрещён, потому что заблокированный caller не может продвинуть timer pump. Уже completed tasks остаются допустимыми.

`ScriptTask.Delay(timespan)` сохраняет наносекунды; `Delay(int)` переводит миллисекунды.
Обе перегрузки запрещают синхронный callback. Масштабирование единиц использует checked-арифметику.

`ConfigureAwait(false)`, `Task.Run`, `Task.Factory`, `Parallel` и ручная отправка работы в ThreadPool намеренно обходят Engine synchronization context. Там можно выполнять изолированные вычисления, но нельзя вызывать Engine API. Привязка entry assembly к backend всё ещё позволяет определить Engine из такого thread, поэтому ошибка не обязана проявляться на каждом native call; надёжно её отклоняют только чувствительные к синхронизации маршруты, например server entity access. Подключающий проект должен статически запрещать эти escape API и возвращаться в захваченный Engine context до обращения к состоянию движка.

## Серверная синхронизация сущностей

Контракт server cover не зависит от backend: script caller должен покрыть все существующие сущности, которые native call graph может читать или изменять. `await` завершает прежний cover; перед повторным использованием заново найдите или проверьте сохранённую сущность и снова получите cover.

Нативный bridge проверяет managed entity receiver до вызова экспортированного instance method или события через оба ABI; подписка на событие также проверяет target. Поэтому uncovered receiver сообщает ошибку cover на границе скрипта: нативный код за ней полагается на cover и сам ничего не проверяет. Проверка не приобретает cover: caller по-прежнему должен выполнить объявленные требования.

`Game.IsEntityLocked` принимает удерживаемые уничтоженные handle через bridge, сохраняя `Sync.IsUnavailable` при гонке без приобретения cover. Обычные native-вызовы отклоняют уничтоженные скалярные сущности.

Managed scripts объявляют и доказывают этот контракт через:

- `[RequiresCover]` на parameter или receiver method;
- `[ProvidesCover]` на parameter или return value, устанавливающем cover;
- `[PreservesCover]` на awaitable helper, восстанавливающем cover caller;
- `CoverReach.Parent`, `Ancestors` и `DestroyGraph` для transitive requirements;
- CoreScript helpers `Sync` как единственные обычные wrappers над raw `Game.Sync`, `SyncRelease`, `Lock` и `Unlock`.

Roslyn analyzer сообщает invalid annotations (`FOSYNC001`), неудовлетворённый transitive cover (`FOSYNC002`), отсутствующие declarations entry point (`FOSYNC003`), probing вместо acquisition (`FOSYNC004`), raw synchronization calls вне helper (`FOSYNC005`) и использование cover без нового доказательства после `await` (`FOSYNC009`). `FOSYNC006` и `FOSYNC007` удалены: используйте `using GameLock scope = GameLock.Acquire();`; его `ref struct` scope освобождает lock на любом пути и не может пережить `await`. Подключите analyzer через `ManagedScript.Analyzers` или `ManagedScript.AnalyzerPackages` и считайте warnings ошибками сборки.

Provider inference сначала доказывает, что candidate call выполняется на каждом
returning path, и лишь затем обходит его callees. Call внутри conditional branch
не может доказать cover; такой порядок также не позволяет dense conditional call
cycles разрастаться экспоненциально. Analyzer self-tests ограничивают этот graph
по времени и по-прежнему требуют `FOSYNC009` для uncovered use после `await`.

`Sync.Widen` расширяет cover через `Game.SyncWiden`: движок запрашивает уже удерживаемые владельцы вместе с новыми сущностями и следует отношениям `[SyncWiden]`. Сущность, уже покрытая собственной цепочкой родителей, сохраняется на месте, и нативный cover остаётся непрерывным. Для любой другой сущности движок освобождает удерживаемые блокировки и захватывает расширенный набор одним упорядоченным шагом, поэтому в этот промежуток другие потоки могут изменить ранее удерживаемые сущности: всё, что было прочитано до расширения с новой сущностью, нужно перепроверить.

`FOSYNC010` запрещает отбрасывать boolean результат acquisition, включая отдельный вызов или присваивание `_`: отказ должен влиять на control flow. `FOSYNC011` требует, чтобы helper `Sync`, меняющий удерживаемый cover напрямую либо через другой effectful helper, объявил собственный `[CoverEffect]`. Analyzer считает эти findings ошибками сборки, а не advisory warnings; предложенные redundancy diagnostics `FOSYNC012`–`FOSYNC014` были отозваны.

`FOSYNC015` отвергает пустое расширение `[CoversOnlyArguments]`: аргументы `[ProvidesCover]` уже покрыты, cover не освобождён, поздний `Sync.Snapshot` не требует собственной блокировки. Лишняя приостановка может нарушить синхронный handler. Подробности — в [Sync-Cover Analysis](https://github.com/cvet/fonline/blob/master/Docs/SyncCoverAnalysis.md).

При изменении связи `Sync.Yield()` передаёт все блокировки через `Game.SyncYield()`; связь нужно перечитать. Недоступная сущность требует `ScriptTask.Delay(0)` до следующего кадра для удаления. `Sync.OnRetry` и `Sync.ReportRetry(reason)` сообщают о попытках, не отказах.

Attributes являются доказательством, а не операцией блокировки. Entry point отмечает entity, которую Engine уже синхронизировал. Обычный helper получает нужный cover или распространяет `[RequiresCover]` на caller.

Собственный dispatcher может пометить свой marker attribute как `EntryPointMarker`, чтобы analyzer считал handlers entry points. `FOSYNC009` требует актуального cover после `await`: lock прежней переменной `map = cr.GetMap()` не доказывает заново cover `cr`; нужен текущий прямой alias, целая покрытая collection либо явная связь `PassesCover`/`RestoreCallerCover`. Отозванные правила избыточности `FOSYNC012`–`FOSYNC014` не входят в действующий контракт. Неуспешные приобретения `Sync` доступны подписчикам `Sync.OnFailure` как неизменяемые snapshots caller, причины, entities и stack; результат helper остаётся `false`. Без подписчиков snapshot не создаётся.

## Значения, коллекции, properties и lifetime

Bridge преобразует поддерживаемые primitives, enums, strings, `hstring`, value types, entities, ref types, lists, dictionaries, delegates, mutable arguments и return values через Engine metadata. Зарегистрированный value type является plain packed data: каждое поле — primitive, enum, `hstring` или single-field value type; offset каждого поля выровнен по его размеру; полный размер не содержит tail padding; native twin trivially copyable и имеет тот же размер. Metadata registration отклоняет остальные формы. Generated C# structs используют sequential layout, а backend проверяет Mono value size до копирования байтов.

Managed `FOnline.any` — value type с текстовым представлением Engine `any_t`, не `object` и не `string`. Преобразование в него неявно для поддерживаемых primitives, strings, enums и generated value structs; обратное преобразование явно и отклоняет неверный или выходящий за диапазон текст. Пустой текст читается как zero/false/empty text, числовое значение enum проверяется по диапазону базового типа, а numeric read принимает суффикс `f` в нижнем регистре. `ToEnum<T>()` принимает qualified member, простое имя или число. Equality сравнивает текст; `IsEmpty` проверяет пустоту. Используйте explicit operators, а не `System.Convert`/`IConvertible`. Collections используют `List<any>` и `Dictionary<K, any>`, а generated `GetAsAny`/`SetAsAny` обслуживают properties. Изменение этого представления требует совместного обновления native ABI и baked assemblies.

Каждая запись свойства из managed-скрипта проходит одни и те же шаги. Bridge преобразует значение, а затем на сервере проверяет, что поток покрывает сущность. Engine проверяет значение, приводит его к допустимому диапазону и на этом останавливается, если оно равно хранимому. Изменившееся значение проходит через преобразующие setters и записывается. Затем Engine сохраняет и отправляет его согласно флагам свойства, и выполняются скриптовые реакции после записи; их порядок описан в разделе [«Преобразование свойства и реакция после записи»](lifecycle-and-concurrency.md#преобразование-свойства-и-реакция-после-записи). У виртуального свойства нет хранимого значения, поэтому каждая запись вызывает его setters. `SetValueFromData` служит для применения полученных по сети данных, не для script assignment.

Преобразование значения и описание исключения могут выполнить скриптовый код, например класс коллекции или `ToString`. На сервере такой код [не может менять мир](lifecycle-and-concurrency.md#обработчики-свойств-которым-нельзя-менять-мир): создавать, перемещать и уничтожать сущности и ждать их блокировок.

Типизированные getter/setter callbacks отображают `ItemProperty.Weapon_UseMode` в `Weapon.UseMode`, сохраняя обычные подчёркивания, значения enum и хранимые IDs. Не выводите имена заменой подчёркиваний в `ToString()`.

Generated entity properties имеют native backing. Dynamic ref types — managed DTO, значения которых материализуются из native property storage или присваиваются туда. Getter возвращает detached structured state; сохраняйте изменение через read-modify-reassign, если generated member сам не является live wrapper.

Native RefTypes с фабрикой без аргументов имеют конструктор `new MapSpriteHolder()`. Типы без фабрики (`VideoPlayback`, `TimeEventContext`, `MovingContext`) выдаются создающими API; dynamic RefTypes остаются DTO.

Refcounted-обёртки реализуют `IDisposable` и владеют одной ссылкой. Результат factory/`PassOwnership` принимает её; остальные результаты, callback и элементы коллекций приобретают её. Независимые обёртки владеют независимыми leases; aliases разделяют одну обёртку. Конструктор разделяет lease временной обёртки без ещё одного приобретения. Публичные `__Factory`/`__AddRef`/`__Release` скрыты: используйте конструктор, создающий API, `using` и `Dispose`.

`Dispose` закрывает обёртку на разрешённом скриптовом потоке и подавляет финализацию; повтор и освобождение после shutdown безвредны. Обращение к закрытому pointer, включая boxed/packed аргументы и элементы коллекций, вызывает исключение; не совмещайте вызовы с освобождением. Native cleanup без аргументов предшествует освобождению: сначала вызывается `Dispose()`, который экспортирует сам native-тип. Ошибка cleanup сохраняет владение для повтора; завершённый cleanup не повторяется. Non-refcounted-обёртки/DTO не имеют этого интерфейса.

Недостижимые leases ставят cleanup в очередь и будят backend; следующий `Process` очищает на потоке Engine до continuations. Финализатор не вызывает native-деструкторы; момент GC не определён. Native-вызов удерживает receiver/packed RefType arguments. `Map.DrawMapSprite` заимствует поля holder на время отрисовки: удерживайте владельца до последнего кадра, затем `StopDraw` и `Dispose`; область `using` должна охватывать это использование.

Реестр entry assembly удерживает записи владения, а не обёртки. Shutdown закрывает его и очищает
очередь и живые объекты до финальной сборки сущностей/unbind; поздние финализаторы ничего не делают.

`hstring` — восьмибайтовый blittable указатель на native intern entry. Frames/value types копируют его без изменений; property/RPC storage преобразует его в 64-bit hash и обратно. Interning и поиск текста используют точные Engine metadata entry assembly, без process-wide hash table. Static fields инициализируются отдельно в каждом load context.

Хранимые массивы примитивов, перечислений, `hstring` и зарегистрированных типов значений передаются блоком байтов через `GetPropertyList<T>`. Если массив не помещается в буфер на стеке, чтение повторяется прямо в память итогового списка при том же покрытии сущности. Для виртуального массива сгенерированный геттер использует `GetPropertyCollection`. Обработчик вызывается ровно один раз за чтение, даже если длина массива меняется при каждом вызове. Результат — отдельная копия списка. Сохраните её в локальной переменной, чтобы проверить длину и прочитать элементы одного снимка. Запись массивов с такими элементами фиксированного размера по-прежнему идёт через `SetPropertyList<T>`.

Мост преобразования находит свойство по индексу в реестре. Через него проходят строки, словари, динамические RefType, ссылки на прототипы и фиксированные типы с поддержкой `null` и другие структурированные значения. Если мост вернул `null` для коллекции, сгенерированный геттер создаёт пустой список или словарь. При чтении непустого хранимого списка `string` или `any` движок входит в managed-код один раз. То же относится к хранимым словарям с ключами фиксированного размера, если значениями служат элементы фиксированного размера, списки таких элементов, `List<string>` или `List<any>`. Ключи и значения типа прототипа или фиксированного типа, а также списки динамических RefType требуют поэлементного преобразования.

Когда C# передаёт словарь движку как аргумент метода или события, результат обратного вызова или значение записываемого свойства, `Native.GetDictionaryEntries` за один проход собирает пары ключей и значений в порядке перечисления. Движок удерживает снимок через корень GC. Доступ к каждому элементу идёт через этот корень, поскольку при преобразовании ключа сборщик мусора может переместить массив. Для преобразования отдельных значений, в том числе вложенных списков в свойствах, могут понадобиться дополнительные вызовы managed-кода. Каждый новый обход читает актуальные записи.

Обычные аргументы и результаты `List<T>` пересекают native/managed границу одним блоком байтов для `byte`, `sbyte`, `short`, `ushort`, `int`, `uint`, `long`, `ulong`, `float` и `double`. Список сущностей, прототипов или fixed types одного конкретного типа проходит одним блоком нативных указателей, в том числе в аргументах событий, поэтому его длина не умножает число вызовов между движком и скриптами; элементы абстрактного типа по-прежнему оборачиваются по одному, потому что каждый получает обёртку своего типа. Другие типы элементов сохраняют поэлементное преобразование. Коллекция, которую вернул метод движка, создаётся один раз и передаётся как есть. Принимающая сторона отклоняет блок, длина которого не кратна размеру элемента; порядок списка и сигнатура метода не меняются.

Запись блока байтов требует GC root списка назначения и удерживает временный byte[] своим root.
Нативные указатели перечитываются из этих владельцев после выделения byte[],
перед вызовом Managed helper копирования. GC handle вызывающей стороны сохраняет
владение, но прежний заимствованный указатель может устареть при перемещении GC.
Proxy writeback удерживает root нового списка до передачи владения; старый список
остаётся в bridge до полного заполнения его замены.

### Фабрики ref-type и создание предметов

Managed-обёртки native ref-type с `HasFactory` имеют открытый пустой конструктор, вызывающий native-фабрику; у типов без фабрики доступно только внутреннее создание по указателю. Поэтому `new MapSpriteHolder()` возвращает действительный native-держатель до обращения к полям. Сохраняйте держатель до последнего отрисованного кадра, затем вызовите `StopDraw()` и `Dispose()` в клиентском потоке. Текущий Managed-механизм владения также позволяет сборке мусора освобождать native-ссылку, но время этого освобождения не определено; детерминированная очистка отрисовки использует `Dispose()` или правильно ограниченный `using`. Его `Elevation` применяется при прикреплении спрайта независимо от `Offset`.

`Game.CreateItem(protoId, properties)` принимает `Dictionary<ItemProperty, any>` и применяет переопределения к копии прототипа через `Properties::SetValueAsAnyProps` до `OnItemInit` и `InitScript`. Каждый ключ должен обозначать включённое хранимое свойство с Mutable; неизменяемые, отключённые и виртуальные свойства отклоняются до регистрации предмета. Значения разбираются существующим текстовым парсером свойств, включая составные значения вроде `Offset`. Создание сбрасывает native-поля размещения и владения; разместите предмет через `MoveItem`. Прежние целочисленные перегрузки сохраняют семантику. Для выбора перегрузки указывайте тип значения словаря явно.

Начальный снимок предмета соблюдает обычный объявленный фильтр синхронизации. `PicMap` и `Offset` имеют Mutable PublicSync и приходят до создания спрайта. Неизменяемые Common, Common NoSync и серверные значения не передаются; OwnerSync остаётся только владельцу. `CreateItem` не меняет эти правила: синхронизируемые значения экземпляра задаются при создании, а общая несинхронизируемая структура — в прототипе предмета.

### Изменяемые коллекции событий

Синхронный обработчик `[Event]` может изменить или заменить аргумент `ref List<T>` либо `ref Dictionary<K, V>`, если мост поддерживает типы элементов, ключей и значений. После возврата обработчика backend преобразует и проверяет все изменяемые аргументы вызова и только потом очищает коллекции вызывающей стороны и записывает результат через её `DataAccessor`. Поэтому правки одного обработчика применяются вместе или не применяются вовсе. Обработчик ничего не меняет, если он бросил исключение или оставил null вместо коллекции. Пустая запись в списке сущностей передаётся как есть, и что с ней делать, решает код, который вызвал событие. Пустой результат очищает коллекцию. Следующий подписчик видит полученные записи; порядок списка и правила вставки и обхода нативного словаря сохраняются.

Нативные прокси коллекций заимствуют контейнер вызывающей стороны, а не временные значения преобразования. Доступ к массиву следует за актуальным хранилищем вектора после роста. Чтение размера словаря обновляет представление записей из текущего контейнера перед обходом; добавление и очистка через прокси инвалидируют это представление. Для const-контейнера обе операции отклоняются без изменения представления. Преобразование коллекции не меняет ABI scalar event frame и не приобретает отсутствующий cover сущностей.

### Миграция свойств документа

Общие правила также поддерживают [миграции документов AngelScript](style-and-refactoring.md#миграции-документов); синтаксис callback и контекста отличается.

Мигратор значения объявляется как `///@ MigrationRule Property Critter Transform MyProp GameMigrations.RewriteMyProp`. Свойство должно существовать и иметь `Persistent`; Managed backend связывает одну статическую синхронную функцию с `[PropertyMigrator]` и точной сигнатурой `bool RewriteMyProp(ref T value, DatabaseDocument document)`. `T` — сгенерированный тип свойства. До загрузки БД отклоняются неоднозначные, generic, асинхронные, неатрибутированные функции и несовпадающие сигнатуры. Связывание кэшируется; при вызове reflection не выполняется. Отсутствующий метод останавливает запуск сервера, если функцию не определяет AngelScript, который тоже включён; см. [Миграции данных](../project/data-migrations.md).

Функция выполняется при загрузке сохранённого документа: она меняет отделённое значение до того, как документ декодируется в свойства сущности, и до того, как восстановленную сущность увидит любое событие или скрипт. Возврат `true` сериализует результат, `false` сохраняет исходное представление точно. `DatabaseDocument.EntityType`, `Read<T>(property)` и `ReadEncoded(field)` дают исходный контекст документа. Типизированное чтение декодирует объявленные свойства и использует базовые значения прототипа при отсутствии поля; encoded-чтение предоставляет произвольное поле без предположения о его смысловом типе. Контекст заканчивается при возврате и не должен сохраняться. Все функции одного документа видят одинаковый исходный контекст, даже когда другая функция меняет соседнее свойство. Декодированные коллекции являются отделёнными копиями.

Все результаты подготавливаются до изменения документа. Исключение оставляет документ и очередь записи БД нетронутыми. Успешный перенос ставит только изменённые канонические поля в штатный путь коммита БД. Эта граница применяется к Game, Player, обычным сущностям, пакетной загрузке предметов и постоянным пользовательским сущностям до загрузки свойств. Это атомарная подготовка одного документа, не транзакция всей БД. Проект определяет типы ссылок, условия, коллизии и идемпотентность; движок не угадывает тип прототипа по произвольному `hstring` или `any`.

Переименование имени свойства объявляется как `///@ MigrationRule Property Critter Rename MyPropOld MyPropNew`. Новое имя обязано существовать. Исторические источники указывают на текущее имя; его `Transform`, если задан, обрабатывает и значение под старым именем. Текущий ключ выигрывает у старых. Устаревшие top-level ключи могут оставаться в хранилище, поскольку коммит обновляет отдельные поля. Кроме `Property` и `Proto`, runtime учитывает только `///@ MigrationRule Enum <EnumName> <OldValueName> <NewValueName>`, которое переименовывает сохранённое имя значения enum при декодировании persisted data; правило `Version` из четырёх частей в `Source/Common/Common.h` — ручной маркер совместимости Engine, и как переименование оно никогда не используется. Других видов правил с runtime-потребителем нет. Пользовательские сущности только серверной роли и их правила не включаются в другие роли метаданных. Автоматическое связывание `Transform` реализовано в обоих действующих backend; несвязанная функция отвергает перенос документа, а не пропускается молча. Для удалённого свойства задайте `///@ MigrationRule Property Critter Remove MyPropOld` без замены. Финализация метаданных и bake отклоняют свойство, всё ещё объявленное под этим именем у того же владельца, включая поля RefType. Загрузка документа и текста свойств пропускает его старое значение; исторический ключ верхнего уровня может оставаться в БД. Правило сохраняется как постоянный запрет имени. Property и Proto имеют общую грамматику действий: Rename/Transform содержат пять частей, Remove — четыре; лишний аргумент Remove отклоняется.

Для изолированных фикстур используется собственный `DatabaseDocument(entityType, originalValues)` и `Migrate<T>(property, ref value)`. Это вызывает зарегистрированную типизированную функцию без создания сущности; метод не коммитит документ и не имитирует запись в БД. Постоянное сохранение проверяется отдельно настоящей загрузкой БД и перезапуском процесса.

Правила прототипов имеют формы `///@ MigrationRule Proto Item Rename Old New`, `Proto Item Remove Old` и `Proto Item Transform Old GameMigrations.RewriteProto`. `Remove` не принимает замену и заменяет прежний токен `__remove__`. Legacy source-идентификатор с whitespace записывается в двойных кавычках, например `Proto Modifier Rename "Local knowledge" LocalKnowledge`; quoted source также работает в `Transform` и `Remove`. Голая последовательность слов и replacement с whitespace отклоняются. Статическая синхронная функция с `[ProtoMigrator]` имеет сигнатуру `bool RewriteProto(ref hstring value, DatabaseDocument document)`. Источник может быть уже удалён; владелец должен поддерживать прототипы. Функция выполняется только на документе перед поиском прототипа и переносом свойств. Все callbacks читают исходный документ, включая прежний `_Proto`; новое имя добавляется к подготовленным изменениям свойств. `false` сохраняет имя, а `true` с пустым именем намеренно пропускает сущность без миграторов её свойств. Цепочки переименований и функций проверяются на циклы; у источника допускается одно действие. Обычный поиск прототипов и baker не вызывают функции, зависящие от контекста документа: вложенные ссылки требуют отдельных условных проектных путей. `DatabaseDocument.MigrateProto(ref value)` вызывает зарегистрированную функцию в автономной фикстуре без имитации цепочки или записи БД.

### Indexed native interop ABI

Пересоберите нативные компоненты вместе и повторите запекание для всех ролей Managed с идентификатором генератора ABI `11`. Совместимость среды выполнения определяет общий маркер `MigrationRule Version` в [`Common.h`](../../../../Source/Common/Common.h).

`ManagedScriptBaker` и нативная часть Managed используют общий манифест `ManagedInteropAbi` с хешем содержимого и последовательными идентификаторами методов, событий, настроек и вложенных сущностей. Сгенерированные привязки из `*Abi.gen.cs` вызывают `Native.BindAbi` во время `Initializator.InitializeEarly`. Несовпадение хеша или количества записей прерывает загрузку до запуска скриптов. Сгенерированные файлы ABI входят в число исходных данных для инкрементального запекания, поэтому изменение привязок приводит и к пересборке скриптов.

В хеш входят объявленные сигнатуры методов и событий, включая упакованные в объекты аргументы, типы коллекций и обратных вызовов, порядок аргументов, их изменяемость и допустимость `null`. Для результата метода учитываются тип, допустимость `null` и передача владения. Для события учитывается, глобальное ли оно и экспортирует ли его движок. Замена параметра события `List<int>` на `ref List<int>` меняет хеш, хотя в обоих случаях список передаётся как объект.

Indexed path покрывает primitives, enums, `hstring`, зарегистрированные value types и by-value handles entity/proto/fixed/ref types. Methods используют `CallMethodIndexed`, а если в сигнатуре есть до двух `string` по значению или метод возвращает `string`, — `CallMethodTexts`: строки остаются рядом с frame, потому что packed frame не может нести reference, за которым следит сборщик мусора. Подходящие events — `FireEventIndexed`, numeric/bool settings — `GetSettingValue<T>`, а inner entities собираются одним snapshot `FillInnerEntities` вместо `Count` и серии indexed lookups. Complex signatures используют соответствующий boxed path с тем же плотным id. Nullability входит в manifest: non-nullable handle slot отклоняет zero, nullable handle может нести zero, а dynamic ref types, by-ref handles и results abstract/base entity остаются boxed там, где нужен runtime type.

Managed frames являются compact packed buffers, но native code не разыменовывает unaligned slot. `BuildManagedAbiNativeFrame` копирует inputs/result slots в aligned stack storage, native dispatch работает с ним, а `CopyBackManagedAbiNativeFrame` возвращает только mutable arguments и result. Event adapter возвращает `EventResult` через trailing `ref int`, копирует by-ref arguments после вызова и не boxing-ит result.

Обратные вызовы из нативного кода в C#, сигнатура которых содержит только значения фиксированного размера и ссылки на сущности или RefType, используют сгенерированные методы `CallbackAdapters.Adapt_<key>`. При регистрации `ManagedCallbackPlan` находит адаптер. При связывании ABI движок регистрирует фабрики обёрток и кэширует классы обёрток на нативной стороне. Это позволяет обходиться без повторной рефлексии и поиска конструктора при каждом вызове. Для остальных сигнатур аргументы упаковываются в объекты и передаются через `MonoArray` и `DynamicInvoke`.

Каждый сгенерированный тип обёртки сущности принадлежит одному контексту загрузки backend. Внутри этого типа для сравнения и хеширования достаточно нативного указателя. У обёрток разных экземпляров движка типы различаются. Backend считает обёртки каждой сущности на самой сущности, оставляя managed-объекты доступными для сборки мусора, и удерживает для всех них одну нативную ссылку. Создание или финализация обёртки сущности, которую уже удерживают другие обёртки, стоит одного атомарного обновления этого счёта и не трогает общий счётчик ссылок сущности; блокировку backend и эту одну нативную ссылку берут только первая обёртка и последняя финализация. Сгенерированные вызовы удерживают обёртки аргументов до последнего использования их нативных указателей. После отвязки entry assembly доступ к указателю бросает `ObjectDisposedException`. Поздний финализатор обновляет только диагностику, поскольку backend возвращает нативную ссылку при остановке.

Клиентские скрипты читают одни и те же немногие сущности много раз за кадр, поэтому на клиенте для каждого типа обёртки хранится ограниченное число недавних обёрток, и доступ к такой сущности ничего не создаёт. Обёртка в кэше удерживает нативную ссылку, поэтому память уничтоженной сущности может вернуться, только когда её место займёт другая; состояние сущности и `IsDestroyed` остаются актуальными, потому что копии в обёртке нет. Перед остановкой кэш очищается до подсчёта живых обёрток. Сервер создаёт обёртку на каждый доступ: его потоки соперничали бы за ячейки. У обёрток компонентов, как и у остальных, есть сгенерированные фабрики, поэтому доступ к компоненту не проходит через reflection. Не полагайтесь на идентичность обёрток ни на одной из сторон: сравнивайте сущности через `==`, а не через `ReferenceEquals`.

Скрипт клиента или Mapper, который читает виртуальное свойство скалярного типа, `hstring` или value type, вызывает зарегистрированный через `Game.SetPropertyGetter` getter напрямую: этот делегат хранит сгенерированный accessor, а нативный код получает ту же регистрацию для собственных чтений. Поэтому исключение getter доходит до читающего скрипта в исходном виде. Через нативный getter идут nullable-свойства, списки, словари, строки и сущности, свойства абстрактных типов сущностей и `Game`, а также все чтения на сервере, где он ещё берёт блокировку свойства и проверяет cover сущности.

Backend-owned caches строятся до hot-path use: managed helper methods, classes по metadata name, accessors dynamic ref type, wrapper constructors, callback adapters, list factories и per-event adapters. Typed custom setting хранит parsed cell за `GlobalSettings::GetCustomSettingsGeneration()`; каждый writer custom settings увеличивает generation, а warmed read выполняет только сравнение generation и копирование value. `ScriptSynchronizationContext` так же создаёт continuation queue только при первом post.

## Runtime loading, изоляция и shutdown

Mono инициализируется один раз на процесс. Первый managed entry на native worker Engine присоединяет thread к root domain и кэширует attachment на весь lifetime thread. Последующие entries только переводят attachment в GC-unsafe на время managed execution и снова паркуют его GC-safe во время native work или ожидания locks; reentrant entries наследуют attachment. Thread, инициализирующий Mono, является исключением: `mono_jit_init_version` присоединяет его неявно, а initialization scope освобождает принятый attachment. Затем backend создаёт собственный non-collectible `AssemblyLoadContext`; это граница per-engine isolation, потому что embedded runtime не предоставляет пригодный unload classic AppDomain.

Однократное присоединение избавляет от повторного создания managed `Thread`,
но отсоединение worker не удаляет его native registration из preemptive
stop-the-world Mono. На Windows подготовленный исходник Mono повторяет
вызовы `SuspendThread` и `GetThreadContext` при отказах, пока поток жив.
Если контекст прочитать не удалось, Mono снимает свою приостановку, уступает
процессор и вновь приостанавливает поток перед повторным чтением. Так поток
может пройти проблемную точку до начала сканирования стеков. На все повторы
после первого отказа чтения отведено пять секунд. Пропустить поток можно
только после его завершения. Если живой поток отказывает в течение пяти
секунд, среда выводит в stderr его идентификатор, имя и ошибку Windows
и завершает процесс для защиты управляемой памяти. Об успешном
повторе она тоже сообщает. Маркер патча сбрасывает старый кеш среды Windows.
Готовая среда уже должна содержать этот патч.

До выполнения кода или type initializer из entry assembly backend вызывает `Native.BindBackend` со своим pointer. Каждый internal call, которому нужно состояние Engine, явно передаёт этот bound pointer, поэтому static constructors, marshalling constructors, callbacks и continuations определяют правильный Engine без thread-local caller state. Binding определяет только владельца; он не создаёт script synchronization context или server entity cover.

При запуске baked assemblies восстанавливаются в content-hashed подкаталоги writable `Cache/ManagedAssemblies/`. Уже совпадающие по байтам файлы переиспользуются, поэтому параллельные in-process Engine instances не перезаписывают загруженную Mono assembly. Отсутствие managed assemblies допустимо для tests/tools без baked scripts; настроенный gameplay project должен считать его ошибкой package или resource selection.

Готовые файлы опубликованного кэша `ManagedAssemblies` записываются через `fs::write_file`: другой engine, открывающий тот же кэш с ключом по содержимому, не увидит частичную сборку. Файлы `ManagedRuntime` используют тот же атомарный helper внутри неопубликованного staging-каталога; каталог проверяется и переименовывается до выбора читателями.

`DynamicAssemblies.Load(image, symbols)` загружает post-bake PE image в non-collectible load context данного backend. Имя assembly должно быть новым `FOnline.Dynamic.*`; код разделяет script types и statics backend и остаётся загруженным до конца процесса. `RunEntryAsync(MethodInfo)` принимает static метод без параметров, возвращающий значение, `Task` или `Task<T>`, и запускает его как отдельный script entry с собственным server synchronization context; `async void` запрещён, reflection wrapper исключения снимается. `ScriptsVersionId` — MVID entry assembly. На сервере `ReadClientScriptsImage()` возвращает клиентскую entry image из updater (либо локального bake), чтобы компилировать fragment против соответствующей версии клиента. Dynamic assemblies участвуют в очистке script statics.

Опциональная engine library `FOnline.ScriptCompiler` компилирует live fragments через Roslyn. Проект добавляет её `.csproj` через `ManagedScript.ExtraReferences` только в компилирующие targets; она и dependencies упаковываются рядом с их entry assemblies. `DynamicScriptCompiler.CompileAsync` работает вне Engine thread, создаёт уникальное имя `FOnline.Dynamic.*`, принимает body statements или expression, usings и symbols и привязывает diagnostics к строке/колонке fragment. Можно компилировать против текущих scripts или переданной image другого target. Компиляция допускает private/internal члены scripts, поэтому авторизация отправителя кода полностью принадлежит подключающему проекту. Компилятор выдаёт portable PDB в `DynamicCompileResult.Symbols` вместе с image; загрузка обоих streams сохраняет source locations в runtime frames. Roslyn нужна cryptography уже при привязке strong-named references. На Linux linked shim `System.Security.Cryptography.Native.OpenSsl` открывает системную библиотеку OpenSSL во время работы, поэтому host, компилирующий fragments, должен её иметь. Engine исключает статическую LibreSSL из dynamic symbol table executable, чтобы системная библиотека не связалась с несовместимыми symbols. Горячей выгрузки этих assemblies нет.

### Горячие патчи скриптов

Fragment запускается как новый entry и не заменяет тело метода, который уже вызывают скрипты. Если включён patch-point weaving, `DynamicScriptCompiler` может вместо этого скомпилировать C# compilation unit с `Kind = DynamicCompileKind.Patch`. Его статические методы с `[ReplacesMethod(typeof(TargetType), "MethodName")]` заменяют подходящие методы скриптов. Replacement возвращает тот же тип и принимает те же параметры с теми же `ref`/`out`; для instance-метода первым параметром служит объект (`ref` для value type). Допускаются private replacement и private члены целевого типа. Исходные usings становятся global usings; доступны символы компиляции server/client и члены скриптов, а diagnostics указывают `patch(line,column)`.

Weaver создаёт точки в методах скриптов с телом вне пространства имён Engine `FOnline`. Исключены конструкторы, generic-методы и generic-типы, varargs, compiler-generated тела (в том числе lambda, local function и `MoveNext` state machine), а также методы с `[NoPatchPoint]`. Для lambda либо async/iterator state machine патчите создающий её метод; уже начатый или приостановленный вызов заканчивает прежнее тело. `[NoPatchPoint]` оставляйте только для измеренного горячего метода, неисправность которого можно исправить патчем вызывающего метода. Компилятор отклоняет патч без замен (`FOPATCH001`) или с неверной, неоднозначной, чужой, не обработанной weaver либо несовместимой по сигнатуре целью (`FOPATCH002`) до применения. Патч может содержать собственные helpers и static state, но изменение layout существующего типа, сигнатур методов или generated metadata требует обычного deploy.

`ScriptPatches.Apply(assembly)` проверяет все замены и публикует одну таблицу для целого патча: новые вызовы видят все его методы либо ни одного. Поздний патч того же метода имеет приоритет; `Revert(set)` восстанавливает предыдущий патч или исходное тело, `RevertAll()` снимает все наборы. `IsAvailable`, `PatchPointCount`, `HasPatchPoint(method)` и `Applied` показывают доступность и состояние. Применение запрещено, когда переключатель `Script.ManagedServerPatchesEnabled` или `Script.ManagedClientPatchesEnabled` соответствующей стороны выключен; Mapper патчи не применяет. Каждая опубликованная таблица остаётся в памяти до конца процесса, поскольку конкурентный вызов ещё может держать её; загруженные patch assemblies также не выгружаются. Вплетённый быстрый путь проверяет static active flag и обращается к слоту метода только при наличии патчей. Он остаётся и при отключённом разрешении на применение. Движок предоставляет механизм, а не удалённую авторизацию, хранение, доставку, аудит или политику deploy: эти границы принадлежат подключающему проекту.

Weaver записывает в каждую обработанную assembly манифест `FOnline.PatchPoints.Table`. Компилятор по нему проверяет допустимость цели, в том числе при компиляции против image другой стороны. Манифест замен содержит методы и их function pointers. Redirect разделяется методами с одинаковой упрощённой сигнатурой; на JIT runtime он вызывает native code, а Web interpreter использует method handle. Если конкурентный revert оставил redirect с пустым слотом, он вызывает исходный метод, а не устаревшую замену. Стоимость на desktop JIT и расход памяти зависят от подключающего проекта и нагрузки; Web и Android требуют отдельных измерений.

Движок прекращает возврат нативных ссылок на сущности из финализаторов и дожидается возвратов, которые уже начали выполняться. Сервер делает это после остановки сети и скриптовых workers, до взятия блокировок всего мира. Обработчики завершения всё ещё могут создавать обёртки. Хост, встраивающий движок, должен завершить собственные вызовы до его остановки.

В начале закрытия backend вызывает `Native.BeginBackendTeardown` для каждой ещё привязанной entry assembly. Это отмечает фазу закрытия для финализаторов ресурсов с привязкой к потоку и прекращает доступ отсоединённых continuations к нативному backend. Backend закрывает планировщики continuations, очищает статики скриптов и постоянные корни обратных вызовов и возвращает ссылки RefType на потоке движка. Затем он выполняет ограниченное число проходов сборки и сообщает о живых managed-обёртках. Глубокая диагностика добавляет их managed-тип, имя сущности и id. На нативных платформах ожидание финализаторов выполняется в пуле с бюджетом пять секунд.

Backend отвязывает все entry assemblies, возвращает нативную ссылку, которую держит для каждой сущности с живыми обёртками, и освобождает контекст загрузки. Так нативные ссылки возвращаются и в случае, когда Mono удерживает managed-обёртки через консервативные корни. Тайм-аут сборки и живые обёртки остаются диагностикой. Нативные проверки сущностей и ссылок на движок обязательны. Для установки вызовов учёта ссылок и методов закрытия пересоберите managed-сборки соответствующим Baker.

В однопоточном браузерном runtime `GC.WaitForPendingFinalizers()` возвращает сразу, а Mono ставит финализаторы в очередь основного потока. Нативное закрытие чередует один проход managed-сборки с вызовом `mono_background_exec()` после возврата из managed-кода. Backend читает счётчик обёрток после обработки очереди и останавливается при нуле или после восьми проходов. Лимит проходов не прерывает уже выполняющийся финализатор. Браузер использует тот же возврат ссылок из реестров и нативные проверки времени жизни.

Общий обработчик скриптовых исключений учитывает и записывает managed-исключения. Ошибка отложенной задачи наблюдается один раз. Managed-кадры и вложенные причины входят в общий нативный стек. Нативные исключения при проходе через managed-код сохраняют идентичность через GC handles.

## Сборка и baking

`FO_DOTNET_DIR` выбирает рабочий каталог runtime toolchain: непустое значение CMake имеет приоритет перед окружением, затем используется `dotnet` в дереве сборки. На Windows CMake нормализует разделители пути из окружения до вычисления путей runtime, payload и stamp; пробелы и выбранный каталог сохраняются. На других хостах символы пути не меняются. Смена рабочего каталога не меняет контракт runtime.

Generated CMake target `CompileManagedScripts` запускает standalone `<ProjectDevName>_ManagedScriptBaker`. Он зависит от `CodeGeneration`, загружает project configuration, готовит metadata, генерирует managed API/project, включая `*Abi.gen.cs`, и компилирует target assemblies без полного resource bake. Generated API files входят в assembly stamp.

Отдельный компилятор и полный конвейер используют общую исключительную блокировку каталога `Baking.BakeOutput`. Компиляция скриптов записывает лишь часть результатов и аннулирует манифест поставки и маркер успеха. Перед упаковкой повторите выпечку с нужным профилем.

При проверке времени сборки учитываются файлы рядом с проектами зависимостей. Это соседние исходники `.cs` вспомогательных проектов, анализаторов и инструмента внедрения точек патча, а для анализаторов ещё и `AnalyzerReleases.*.md`. Внедрение точек патча затрагивает только Server и Client. MSBuild собирает проекты анализаторов даже при `RunAnalyzers=false`. Проверка не обходит вложенные каталоги, включая `bin`, `obj` и отдельные тестовые проекты. После изменения внешних или вложенных входов за пределами этого соглашения нужна принудительная выпечка.

`.csproj` в `ManagedScript.ExtraReferences` строится как project reference, а package dependencies копируются для этого target. Каждый packed helper assembly объявляется bake output, в том числе если target актуален; freshness проверяется по pack output, не по временному MSBuild output directory, который может удалить outdated sweep.

`BakeResources` и `ForceBakeResources` запускают baker `Managed` внутри выбранного resource pack. Используйте compile target для быстрой проверки source/API, а bake target — для реального контракта resources, assemblies, runtime payload и metadata. После force bake выполните обычный incremental bake и потребуйте clean settle.

`SetupManagedRuntime` готовит toolchain; `PrepareManagedRuntimePayload` публикует subset и `runtime.manifest`. Setup изолирует `DOTNET_*`, NuGet и SDK state. POSIX source build задаёт дочернему процессу `LC_ALL=C` для согласованного порядка `sort`/`comm`, сохраняя локаль родителя. Source build отключает live NuGet audit, сохраняя pinned dependencies. Перед каждым runtime build BuildTools удаляет target-dependent repo-local tasks semaphore dotnet, предотвращая переиспользование неполных tasks между desktop/Android targets. Workspace cache хранит проверенные published trees под target/toolchain-specific ключами, исключает source checkouts, пересобирает неполные hits и удаляет SDK bootstrap без соответствующего shared runtime перед повтором. Изменение build code инвалидирует ключи workspace cache.

Setup проверяет непустые заголовки, включаемые managed backend, `System.Private.CoreLib.dll` и `System.Runtime.dll`, а также все архивы платформы из CMake: component stubs, `minipal`, системные shims и Web interpreter archives. Архивы Windows имеют расширение `.lib`, остальных платформ — имена `lib*.a` независимо от ОС runner. Браузерному дереву дополнительно нужен непустой glue `lib/es6/dotnet.es6.*.js`. Это устанавливает комплектность входов; компиляция, линковка и baking проверяют их при использовании.

Существующий маркер READY используется только с комплектным деревом. Отсутствующие или пустые обязательные файлы снимают маркер и запускают обычное восстановление кэша либо повторную публикацию исходной сборки; без настроенного кэша действующие маркеры исходников/объектов сохраняют уже собранные выходы Mono. Кандидаты кэша проверяются до установки, prebuilt — до копирования и записи READY. Свежий результат проверяется до публикации в кэш; неполный результат завершает setup с ошибкой и лишается READY. Комплектные деревья сохраняют прежний ключ кэша и имена маркеров.

## Packaging и updating

Приоритет `FO_DOTNET_DIR`: непустой CMake cache, окружение, `<build>/dotnet`.
Пути окружения Windows нормализуются к записи CMake; эквивалентные разделители
задают тот же корень. Короткие корни Windows обходят ограничения длины путей
при сборке исходников.

Prepared runtime содержит только managed class libraries, на которые реально ссылаются target assemblies, включая `System.Private.CoreLib.dll`; native runtime libraries, JIT binaries, headers, import libraries и symbols исключены из resource payload. Mono и generated native interop table остаются linked в application. Target-specific class libraries берутся из published runtime этой цели, а не из host SDK.

Managed baker помещает prepared runtime под `ManagedRuntime/` в тот же resource pack, что игровые assemblies. Client packaging пересобирает этот pack из runtime payload точного application target. Server packaging размещает одну target-specific copy для каждого распространяемого client target под `PlatformBinaries/<target>/`; updater подменяет ею common pack для этого target. Несколько native variants могут разделять один updater target, хотя их независимо собранные эквивалентные CoreLib payloads различаются побайтно, поэтому packaging детерминированно выбирает наименее квалифицированную подходящую binary entry — обычно default Release build — вместо требования byte-identical payloads.

Runtime startup атомарно восстанавливает выбранный payload в `<CacheDir>/ManagedRuntime/<content-hash>/`, добавляет каталог class libraries в search path Mono и использует cached payload как source of truth. Unpackaged native development binaries также получают prepared payload рядом с executable; packaged native, Web и Android applications используют resource-pack copy.

Embedded payload по умолчанию использует invariant globalization, потому что `System.Globalization.Native` не поставляется. Проект со своей проверенной globalization native library может изменить environment до startup runtime.

## Платформы и sanitizers

Managed scripting подключён к build paths Windows, Linux, Android, WebAssembly, macOS и iOS, но Engine source-capable path не является project release claim. Проверяйте каждый shipping target с точным project resource pack, assemblies, runtime payload, startup, callbacks, async work, shutdown, packaging и update route.

Web использует Mono interpreter и Engine JavaScript glue планирования/entropy; interpreter thread остаётся attached до teardown. Поскольку interpreter не компилирует native entry points, managed callbacks используют `mono_runtime_invoke`; probe modes thunk и `UnmanagedCallersOnly` пропускаются, когда `RuntimeFeature.IsDynamicCodeCompiled` равен false. При наличии загружаются script PDB resources, чтобы managed stack traces сохраняли source information. Android и Apple targets используют target-specific runtime archives и class libraries. Нельзя переиспользовать prepared payload одного target для другого target или architecture.

Конфигурации MemorySanitizer и ThreadSanitizer запрещены с `FO_MANAGED_SCRIPTING`: embedded Mono и generated/JIT code не могут удовлетворить этим инструментам и иначе дают ложные failures. AddressSanitizer и поддерживаемые undefined/data-flow combinations всё равно требуют реальных managed build/runtime checks проекта.

## Диагностика и debugging

Исключение C++ не должно проходить сквозь кадр internal call Mono: иначе обходятся managed `catch`/`finally`, а после продолжения с `await` может остаться активной вложенная запись скрипта. Поэтому `RegisterInternalCalls` принимает только указатели на `noexcept` функции. Потенциально ошибочная операция сохраняет native failure через `CaptureNativeError`, возвращает его в `CoreScripts/Native.cs` и выбрасывает `NativeCallException` уже после возврата в managed-код. Ошибку можно поймать в C# в том числе после `await`; действительно неошибающиеся вызовы остаются `noexcept` и при нарушении контракта детерминированно завершают процесс.

Managed backend передаёт фиксированный native context, managed exception text и stack information в общий script error path. `ScriptExceptions.GlobalCount` считает ошибки всего процесса; тестовый harness может вызвать `ScriptExceptions.OpenScope()` и прочитать `Count` закрытого scope для ошибок своего логического async-потока, включая продолжения на другом OS thread. Вложенные scope учитывают ошибку также в родительских. Отложенные ошибки Task при наблюдении учитываются глобально, но не как синхронные ошибки scope. Факт создания assemblies не доказывает startup или callback dispatch. Для qualification client/device/browser, где нельзя запустить native test suite, задайте `Script.ManagedInteropProbeOnStart = True`: startup логирует строку `INTEROP-TRANSPORT` для каждого условия и финальный summary.

Managed-обработчик события, который бросает исключение, один раз регистрируется в `Native.InvokeEvent` или сгенерированном `AdaptInvoke`, а его [правки аргументов-коллекций](#изменяемые-коллекции-событий) отбрасываются. Обработчик, возвращающий `EventResult`, после этого останавливает цепочку через `StopChain`. Обработчик без результата возвращает `ContinueChain`, поэтому все подписчики с меньшим приоритетом выполняются, а сбой не меняет результат события; обработчик, который должен уметь отказать событию, возвращает `EventResult`.

`ScriptExceptions.OpenCaptureScope()` позволяет harness проверять намеренно зарегистрированные ошибки без native-уведомления и завершения unattended-приложения. Текст исключения по-прежнему записывается в лог; все охватывающие scope и `GlobalCount` учитывают ошибку. Harness обязан проверить и подтвердить точное число наблюдаемых ошибок. Перехват действует только в своём логическом async-потоке, прекращается при Dispose даже у сохранившего его дочернего потока и не перехватывает отложенные ошибки Task. Обычный `OpenScope()` и регистрация вне перехвата сохраняют поведение.

Оба script backend хранят не более 32 разных имён overrun entry на каждый Engine, считают повторы и независимо сохраняют максимальные execution и lock-wait times. `TakeScriptOverruns()` забирает буфер. Клиент забирает его перед `OnLoop` и отправляет `OnScriptOverrun(entry, execution, lockWait, count)` вне lock буфера; server забирает буфер на каждом такте синхронизации и, если есть agent host, публикует каждую запись agent-событием `server.script_overrun` (см. [agent host](../project/agent-host.md)) вместо script event; mapper буфер не забирает. Overrun из subscriber попадёт в следующую отправку. Ниже порога `Script.OverrunReportMs`, общего для всех backends, и под отладчиком сообщений нет. Лог сообщает о превышении так же: первое превышение entry записывается сразу, а его повторы становятся одной строкой сводки на окно.

Управляемая среда запрашивает имя обработчика через Mono только при достижении порога времени выполнения или ожидания блокировки.

`InteropProbe` сравнивает runtime invoke, classic thunk и `UnmanagedCallersOnly` transports там, где runtime их предоставляет, затем измеряет production dispatch и его части synchronization, attachment и overrun reporting. Каждая серия проверяет delivery/arguments и сообщает GC handles, metadata lookups, managed objects, wrapper construction и — под Tracy — native allocations per call. Counters thread-local и выключены вне measured stretch. Latency служит evidence для сравнения на quiet host, а не shared-CI threshold; allocation и delivery counts остаются hard assertions.

Оба `UnmanagedCallersOnly` entry создаются вместе; их одноразовая стоимость сохраняется в отчёте, даже если сначала их создал benchmark.

Когда включён `FO_TRACE_ENABLED` и категория `Script`, backend устанавливает Mono profiler сразу после инициализации runtime и до выполнения любой entry assembly. Инструментация вызовов методов ограничена зарегистрированными images игровых assemblies и методами с metadata token; runtime plumbing и generated wrappers не попадают в call tree. JIT zones не фильтруются по image, потому что первое выполнение handler оплачивает компиляцию каждого достигнутого метода. Hook запрашивает `ENTER | LEAVE | EXCEPTION_LEAVE`, намеренно без `TAIL_CALL`: Mono может устранить self tail call без парного enter event, поэтому обработка такого уведомления как обычного leave закрыла бы зону caller. Exceptional или inlined leave закрывает per-thread stack зон до метода, названного Mono.

Имена методов и source locations один раз разрешаются в process-wide table, общую для всех managed backend, а затем читаются под shared lock. В именах зон нет parameter lists и запятых, потому что Tracy CSV hotspot exporter не заключает это поле в кавычки. Callbacks Mono profiler являются `noexcept` C-ABI boundaries и не должны разворачивать стек через JIT-generated code. Как читать эти зоны под entry `Script execution overrun`, описано в [профилировании](../quality/profiling.md#зоны-managed-скриптов).

`Script.ManagedInterpreterOnly = True` заставляет desktop-приложение выполнять скрипты интерпретатором Mono — единственным режимом, доступным в браузере. Снимите профиль одной и той же сцены с этой настройкой и без неё, чтобы обычными native-инструментами увидеть, за какой код скриптов и связки платит цель без JIT. Режим закрепляет первый script backend процесса, baker настройку не читает, а абсолютное время не равно браузерному: сам интерпретатор в WebAssembly работает медленнее native-сборки.

Используйте generated solution/project для IDE navigation и Roslyn diagnostics. `buildtools.py managed-project-path <main>.fomain --build-dir <build-dir>` печатает, куда `ManagedScriptBaker` их записал, а `--open` открывает solution; см. [Поиск сгенерированного управляемого проекта](../project/content-and-diagnostics-tools.md#поиск-сгенерированного-управляемого-проекта). Native startup и P/Invoke отлаживайте на границе host process; managed behavior — через runtime logs и focused callbacks, если подключающий проект не поддерживает проверенный managed debugger attach. UDP debugger AngelScript не отлаживает C#, и его settings нельзя выдавать за managed debugger.

Первичные маршруты диагностики:

| Симптом | Что проверить сначала |
| --- | --- |
| Нет generated type/member | Metadata input, target selection и diagnostic `ManagedScriptBaker`. |
| Build видит старый API | Выбор generated directory и dependency `CompileManagedScripts`. |
| Assembly собрана, но runtime ничего не загрузил | Выбор baked pack и опубликованные ресурсы `Assemblies/Assemblies-<target>/`. |
| Работает native, но не Web/Android | Target-specific runtime payload и platform build, а не output host SDK. |
| Continuation не продолжается | Захваченный `ScriptSynchronizationContext`, frame pump и уход в ThreadPool. |
| Native API падает после `await` | Liveness entity и заново полученный synchronization cover. |
| Callback не регистрируется | Обязательный marker attribute и точная generated delegate signature. |
| Package не находит framework type | `ManagedRuntime/runtime.manifest` и target-specific замена pack. |
| Компиляция скриптов останавливается на `CS8103` | Литералы не помещаются в кучу строк на 16 МБ: задайте или понизьте `ManagedScript.DataSectionStringLength`. |
| ABI bind падает до module initialization | Stale generated `*Abi.gen.cs`, несовпадение native manifest/hash или пропущенная managed rebuild. |
| Unsubscribe через wrapper оставляет callback активным | Ownership subscription на native entity и delegate equality; wrapper-local event state запрещён. |
| `FOENTRY*`, `FOVERIFY*` или `FOSTATIC001` ломает сборку | Контракт правила и уровень серьёзности в `.editorconfig` в [Анализаторах контрактов движка](../project/engine-contract-analyzers.md). |

## Снимки сессии

Native-снимок сервера блокируется, пока остаются незавершённые Managed `Task`, переданные через диспетчер движка, или скриптовые продолжения. Завершение, ошибка и отмена снимают учёт Task; продолжения блокируют снимок до обработки очереди. Пауза симуляции удерживает кадровые продолжения, продолжая публиковать замороженное кадровое/синхронизированное время. Статические поля C#, графы объектов и самостоятельная фоновая работа не сериализуются: контроллер проекта должен сохранить это состояние либо отвергнуть его собственной проверкой допустимости. См. [паузу и снимки сервера](../../explanation/runtime/server.md).

## Матрица проверки

| Изменение | Обязательные доказательства |
| --- | --- |
| Managed CoreScripts или backend | C#-стиль из `Source/.clang-format` (включая фикстуры), CoreScripts tests, generated project build и native unit tests. |
| Динамические сборки или live compiler | `test_managed_dynamic_assemblies.py`, `test_managed_script_compiler.py`, проверка target package/closure и проектная runtime-проверка авторизации и выполнения. |
| Patch-point weaving или live patches | `test_managed_patch_points.py`, входы managed baker/incremental build, bake точного target и проектные проверки применения, отката и авторизации каждой включённой стороны; производительность каждого runtime измеряется отдельно. |
| Ошибки синхронизации | `FOnline.Sync.Tests.csproj`, тесты анализатора и поведение проектных подписчиков/журналов. |
| Изменение сгенерированного API или нативного экспорта | Генерация кода, запекание Managed, сравнение сгенерированных файлов и контрактов API и тесты каждого backend, который использует общий контракт. |
| Attribute, event, callback, timer или named call | Managed reflection/registration test и owning native/runtime dispatch. |
| Изменяемые коллекции аргументов событий | `test_managed_event_collections.py` с настоящими native-входами, unit-тесты нативных прокси коллекций и затронутое событие инструмента/игры. |
| Async scheduler | `test_managed_async_callbacks.py`, tests isolation/frame pump и awaited gameplay path подключающего проекта. |
| Entity-cover contract | Tests Roslyn analyzer, warning-free managed build и owning synchronized server behavior. |
| Runtime/cache/thread attachment | Native tests baker/backend и повторный multi-instance startup/shutdown. |
| Владение нативными RefType или финализация | `test_managed_ref_type_lifetime.py`, сгенерированные конструкторы и адаптеры ссылок в `Test_ManagedScriptBaker`, компиляция каждой роли и runtime-приёмка holder с остановкой backend. |
| Indexed ABI, callback adapters или wrapper caches | `Test_ManagedScriptBaker`, aligned-frame/native backend tests, `InteropProbe.VerifyTransports`, allocation counters и runtime точного target. |
| Package или updater | Tests runtime payload/packaging, проверка точного target package, startup из artifact и update replacement. |
| Platform claim | Configure/build, target payload, process/device/browser smoke и project acceptance этой платформы. |

Необязательная проба `test_managed_event_collections.py` собирает обе сборки, entry и host, из исходников Engine и компилирует полный production backend на входах существующей unit-сборки GCC/Clang с генератором Ninja. Задайте `FO_MANAGED_EVENT_BUILD` для этой сборки с включённым Managed и `FO_MANAGED_EVENT_RUNTIME` для её подготовленного runtime хоста, включая `runtime.manifest`; `FO_MANAGED_EVENT_CONFIG` выбирает конфигурацию multi-config сборки, по умолчанию `RelWithDebInfo`. Запустите `python -m pytest -q BuildTools/tests/test_managed_event_collections.py` из корня Engine. Без выбранной сборки native-тесты пропускаются; неполные явно заданные входы сборки/runtime не проходят квалификацию. Один поведенческий тест проверяет замену списков и словарей, следующего подписчика, очистку, нативный порядок, запрет записи в const, принудительный GC, внешний context `BaseEngine` и чистый shutdown. Временная копия backend без обратной записи коллекций обязана дать отказ. Проба покрывает целочисленные списки и словари строк/целых чисел; entity payload, серверная синхронизация и другие платформенные toolchain требуют своих runtime-тестов.

Как минимум запустите focused Python suites `BuildTools/tests/test_managed_*.py`, test project analyzer, CoreScripts tests, `Test_ManagedScriptBaker.cpp`, generated unit-test target подключающего проекта, `CompileManagedScripts` и затронутый bake/package/runtime path. Dry-run marker baker, успешный `dotnet build` и native process-start smoke доказывают разные слои и должны отчитываться отдельно.

## Миграция с AngelScript

Source port завершён только тогда, когда перенесены declarations, generated API use, lifecycle, callbacks, named calls, synchronization, tests, resource inputs, packages и runtime evidence. Удаление `.fos` без удаления AngelScript baker или добавления Managed pack оставляет проект без активных gameplay scripts.

Сохраняйте public metadata names, declarations remote-call wire, property layouts, persisted identifiers и behavior, если migration намеренно их не меняет. Backend-neutral metadata не должна меняться только из-за нового синтаксиса. Запускайте оба backend во временном сравнительном lane только по явному плану проекта; не допускайте случайно двух handlers одного event или remote call.

Замените AngelScript `[[ModuleInit]]`, `[[Event]]`, `[[Async]]`/`Yield` и динамические комментарии синхронизации на managed `[ModuleInit]`, `[Event]`, `Task`/`ScriptTask.Delay` и contracts cover attributes/analyzer. Портируйте Engine helpers по семантике, а не транслитерацией синтаксиса или сохранением no-op compatibility shims.

## Граница документации проекта

Каждый managed embedding project должен документировать:

- выбранные backend options, pin SDK/runtime, source roots, дополнительные references, analyzers и generated directory;
- project namespace/layout, generated inputs, formatter/style gates и открытие generated project;
- module catalog, authority boundaries, project attributes, higher-level libraries и owners mutable state;
- точные команды compile, bake, test, package, launch, browser/device и update;
- migration status, намеренно unsupported shapes, platform qualification и operational rollback.

Engine guide задаёт reusable behavior; документация проекта должна объяснять, как оно настроено и доказано в этом repository.

## Триггеры сопровождения

Сверяйте эту страницу и английский оригинал в том же изменении, когда меняются:

- `FO_MANAGED_SCRIPTING`, managed CMake targets, toolchain setup или структура generated project;
- настройки `ManagedScript.*` и `Script.Managed*` либо discovery/output `ManagedScriptBaker`;
- CoreScript attributes, marshalling shapes, generated wrappers, events, remote calls или named invocation;
- continuation scheduling, thread attachment, load-context isolation, exception accounting или shutdown;
- synchronization-cover attributes или diagnostics analyzer;
- состав runtime payload, cache restoration, packaging, updater substitution или platform support.

Также перегенерируйте затронутые CMake, helper-CLI, package, API, public-contract, translation, site, search и agent-delivery artifacts в документированном порядке зависимостей.

## Проверенные пути исходников

- `Source/Common/ScriptSystem.*`
- `Source/Common/Settings.inc`
- `Source/Scripting/Managed/`
- `Source/Scripting/Managed/CoreScripts/NativeRefTypeLifetime.cs`
- `Source/Tools/ManagedScriptBaker.*`
- `Source/Applications/ManagedScriptBakerApp.cpp`
- `BuildTools/cmake/stages/Init.cmake`
- `BuildTools/cmake/stages/Applications.cmake`
- `BuildTools/cmake/stages/ScriptsAndBaking.cmake`
- `BuildTools/cmake/stages/ThirdParty.cmake`
- `BuildTools/cmake/stages/Packages.cmake`
- `BuildTools/managed_runtime_payload.py`
- `BuildTools/package.py`
- `BuildTools/tests/test_managed_*.py`
- `Source/Tests/Test_ManagedScriptBaker.cpp`
