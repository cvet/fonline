---
layout: default
title: Удалённые вызовы
locale: ru
document_id: remote-calls
permalink: /Docs/ru/reference/scripting/remote-calls.html
---

# Удалённые вызовы
<!-- docs-translation: {"document_id":"remote-calls","locale":"ru","source_path":"Docs/en/reference/scripting/remote-calls.md","source_sha256":"f48a6c4ccc2dccbbb4ea4ba156ceaaf417f610bb52f61f135d5b5c083634a774"} -->
> Документация движка. Эта страница определяет переиспользуемый контракт удалённых вызовов FOnline. Каждый подключающий проект владеет конкретными вызовами, правилами авторизации, сгенерированным каталогом вызовов и политикой совместимости.

## Назначение

Используйте удалённые вызовы для односторонних сообщений между аутентифицированным клиентским runtime и сервером либо от сервера клиенту подключённого игрока. Удалённый вызов состоит из четырёх частей:

1. одного общего объявления `///@ RemoteCall`;
2. исходящего метода, сгенерированного на отправляющей стороне;
3. обработчика принимающей стороны с AngelScript `[[ServerRemoteCall]]` / `[[ClientRemoteCall]]` либо Managed C# `[ServerRemoteCall]` / `[ClientRemoteCall]`, а с `FO_NATIVE_SCRIPTING` — обработчика `Bind_<Name>` нативной библиотеки;
4. запечённых метаданных, которые задают обоим runtime одинаковые имя, порядок аргументов, типы, nullable-признаки и подсказку имени исходного файла.

Удалённые вызовы не являются событиями движка, обычными вызовами функций или функциями «запрос-ответ». Они возвращают `void`; ответ оформляется как другой явно объявленный удалённый вызов.

Исходящий клиентский RPC требует завершённого handshake Engine, включая вход до аутентификации учётной записи. До handshake/после отключения `ClientEngine::HandleOutboundRemoteCall` выбрасывает `VerificationException` (`Remote call requires an established client connection`, имя вызова) до записи в буфер; вызов не ждёт и не повторяется в другой сессии. AngelScript получает исключение скрипта; Managed — `NativeCallException : InvalidOperationException`.

Исходящий RPC проверяет размер payload до начала frame. При ошибке записи нового frame незавершённый frame отбрасывается, а готовые сообщения сохраняются; уже начатый frame остаётся нетронутым при отказе начать следующий.

## Проверенные пути исходного кода

- `Source/Tools/MetadataBaker.cpp`
- `Source/Common/EngineBase.cpp`
- `Source/Common/MetadataRegistration.cpp`
- `Source/Common/Common.cpp`
- `Source/Common/Settings.inc`
- `Source/Common/NetBuffer.cpp`
- `Source/Common/ClientDataValidation.h`
- `Source/Common/ClientDataValidation.cpp`
- `Source/Server/Server.cpp`
- `Source/Scripting/AngelScript/AngelScriptRemoteCalls.cpp`
- `Source/Scripting/AngelScript/AngelScriptAttributes.cpp`
- `Source/Scripting/Managed/ManagedScriptBackend.cpp`
- `Source/Scripting/Managed/CoreScripts/RemoteCall.cs`
- `Source/Scripting/Managed/CoreScripts/RemoteCallScriptFuncs.cs`
- `Source/Tools/ManagedScriptBaker.cpp`
- `Source/Scripting/Native/NativeScriptHost.cpp`
- `Source/Tools/NativeScriptBaker.cpp`
- `Source/Tests/Test_MetadataBaker.cpp`
- `Source/Tests/Test_AngelScriptAttributes.cpp`
- `Source/Tests/Test_ManagedScriptBaker.cpp`
- `Source/Tests/Test_NativeScripting.cpp`
- `Source/Scripting/Managed/Tests/BootstrapScenarios.cs`
- `Source/Tests/Test_ClientDataValidation.cpp`
- `Source/Tests/Test_NetBuffer.cpp`
- `BuildTools/docs_metadata.py`
- `BuildTools/tests/test_docs_metadata.py`
- `Examples/MinimalProject/Scripts/Starter.fos`
- `Examples/MinimalProject/run_starter_smoke.py`

## Направление и runtime-интерфейс

Цель в объявлении называет принимающую сторону.

| Цель | Отправляющая сторона | Исходящий интерфейс | Принимающий обработчик |
| --- | --- | --- | --- |
| `Server` | клиент | `player.ServerCall.Name(args...)` | `[[ServerRemoteCall]] void Namespace::Name(Player player, args...)` |
| `Client` | сервер | `player.ClientCall.Name(args...)`, `cr.PlayerClientCall.Name(args...)` или `cr.ObserversClientCall.Name(args...)` | `[[ClientRemoteCall]] void Namespace::Name(args...)` |

Для цели `Server` принимающий обработчик получает вызывающего `Player` первым аргументом. Этот аргумент предоставляет движок; в объявлении `///@ RemoteCall` его не пишут. Обработчик цели `Client` получает только объявленные аргументы.

`Player.ClientCall` адресует вызов клиенту этого игрока. `Critter.PlayerClientCall` маршрутизирует его через игрока, связанного с существом. `Critter.ObserversClientCall` отправляет по одному вызову каждому наблюдателю существа: игрокам, чьи существа сейчас его видят, и зрителям его карты. Собственный игрок существа никогда не считается наблюдателем, участники группы вне карты, в которой находится существо, наблюдателями не являются, а существо без наблюдателей ничего не отправляет. Объект вызывающей стороны участвует в маршрутизации и не сериализуется как объявленный аргумент.

Сервер маршрутизирует `PlayerClientCall` и `ClientCall` с аудиторией владельца, а `ObserversClientCall` — с аудиторией наблюдателей; аудитория наблюдателей требует существа в роли вызывающей стороны и иначе выбрасывает `Observer remote call requires a critter caller`. Движок не фильтрует payload для наблюдателей: вызов, называющий предмет или другое состояние, должен передавать только то, что может узнать каждый наблюдатель, например предмет, для которого `Item.IsPublic()` истинно.

`ClientCall` и `PlayerClientCall` не требуют блокировки игрока или существа: на время вызова движок удерживает игрока и обращается только к его соединению. Существо без игрока ничего не отправляет. `ObserversClientCall` читает, кто видит существо, поэтому требует cover этого существа и отклоняет существо, которое уже уничтожается.

Mapper не поддерживает удалённые вызовы. `[[AdminRemoteCall]]` относится к отдельному пути административных команд: его не объявляют как `///@ RemoteCall Admin` и не включают в проектные каталоги удалённых вызовов.

Transport contract общий, а authoring syntax и текущее покрытие типов различаются. Таблица сравнивает языковые backend; модули C++ описаны в разделе [Контракт binding нативных модулей](#контракт-binding-нативных-модулей):

| Аспект | AngelScript | Managed C# |
| --- | --- | --- |
| Inbound marker | `[[ServerRemoteCall]]` / `[[ClientRemoteCall]]` | `[ServerRemoteCall]` / `[ClientRemoteCall]` |
| Outbound call | generated `player.ServerCall.Name(...)`, `player.ClientCall.Name(...)`, `cr.PlayerClientCall.Name(...)` или `cr.ObserversClientCall.Name(...)` | те же generated property и typed method names |
| Поиск handler | stem файла объявления выбирает совпадающий namespace | assembly discovery выбирает attributed static method по имени call; file-stem namespace rule отсутствует |
| Возврат handler | `void`; `[[Async]]` использует AngelScript suspension | `void`, `Task` или `Task<T>`; completion/fault наблюдается, значение `Task<T>` игнорируется, потому что wire result отсутствует |
| Текущее покрытие collections | arrays, dictionaries и dictionaries of arrays поддерживаются AngelScript serializer | только scalars и arrays; dictionaries отклоняются до расширения Managed bridge |

Все backend используют один baked `RemoteCallDesc`, native hostile-input validation, byte format, пределы аргументов, routing и authority boundary. Parity здесь означает единый network contract с явно описанными различиями возможностей, а не два несовместимых протокола.

## Грамматика объявления

Объявите каждый контракт один раз в исходном скрипте, видимом при запекании метаданных:

```angelscript
///@ RemoteCall Server RequestRename([MaxBytes 256] string name)
///@ RemoteCall Client RenameResult(bool accepted, [MaxBytes 512] string reason)
```

Грамматика:

```text
///@ RemoteCall (Server|Client) Name([Argument [, ...]])

Argument := [ '[' Limit [, Limit ...] ']' ] Type[?] argument
Limit    := [Node '.'] (MaxBytes | MaxCount) (N | Group.Name)
Node     := Key | Value | Item | Value.Item
```

Предел без узла относится к самому аргументу. Узел называет значения, к каждому из которых предел применяется отдельно:

| Тип аргумента | `MaxCount` | `MaxBytes` |
| --- | --- | --- |
| `T` (строка или ref type) | - | `MaxBytes`: значение |
| `T[]` | `MaxCount`: массив | `MaxBytes`: весь массив; `Item.MaxBytes`: каждый элемент |
| `K=>V` | `MaxCount`: словарь | `MaxBytes`: весь словарь; `Key.MaxBytes`: каждый ключ; `Value.MaxBytes`: каждое значение |
| `K=>V[]` | `MaxCount`: словарь; `Value.MaxCount`: каждый вложенный массив | `MaxBytes`: весь словарь; `Key.MaxBytes`: каждый ключ; `Value.MaxBytes`: каждый вложенный массив; `Value.Item.MaxBytes`: каждый элемент вложенного массива |

`MaxBytes` — сериализованный размер в байтах вместе с 4-байтовым префиксом длины или количества этого значения; для строки это длина в UTF-8 плюс 4. `MaxCount` — число элементов. Пределы `Key.`, `Value.` и `Item.` применяются только к строке или ref type: значение фиксированного размера уже ограничено своим типом.

```angelscript
///@ RemoteCall Server SubmitLines([MaxCount 200, Item.MaxBytes 4096] string[] lines)
///@ RemoteCall Server SubmitTags([MaxCount 16, Key.MaxBytes 64, Value.MaxCount 8, Value.Item.MaxBytes 128] string=>string[] tags)
```

Правила, которые проверяет `MetadataBaker`:

- цель должна быть ровно `Server` или `Client`;
- после имени должны идти круглые скобки;
- тип каждого аргумента должен разрешаться через метаданные движка;
- каждый аргумент должен иметь имя;
- аргументы разделяются запятыми;
- `?` записывается отдельно от разрешённого типа.
- аргумент может начинаться со списка собственных пределов в квадратных скобках; каждый предел должен называть узел, который есть у типа аргумента, как в таблице выше, и указывается у аргумента не более одного раза. `MaxCollectionSize` и пределы вроде `Item.MaxCount` неизвестны и приводят к ошибке запекания;
- значение предела — положительное целое число или `Group.Name` целочисленной настройки: настройки движка или `///@ Setting` с целью `Common` либо принимающей стороной вызова; если конфигурация запекания задаёт эту настройку, её значение тоже должно быть положительным целым;
- `0` отклоняется, а отсутствие предела оставляет узел без собственного предела;
- вызов `Server` должен ограничивать каждый уровень каждого аргумента: каждая коллекция объявляет `MaxCount`, вложенный массив — ещё и `Value.MaxCount`, а каждое значение-строка или ref type — `MaxBytes` у своего узла, например `Item.MaxBytes` у элементов `string[]`. `MaxBytes` всего аргумента их не заменяет; у коллекции он только сужает предел, который они дают. Оставить узел без предела может только вызов `Client`, который отправляет доверенный сервер;
- после закрывающей скобки ничего быть не может. Пределы, записанные там до появления пределов аргументов, приводят к ошибке запекания с сообщением, которое называет новую форму.

Имена регистрируются в картах входящих и исходящих вызовов и должны быть уникальны внутри каждого направления на одной стороне runtime. Считайте имя вызова, цель, порядок аргументов, типы и nullable-признаки единым сетевым контрактом.

## Контракт файла и пространства имён AngelScript

Для объявления AngelScript baker сохраняет в качестве подсказки подсистемы только имя исходного файла, например `AccountUi.fos`. AngelScript binder удаляет расширение и ищет принимающую функцию в одноимённом пространстве имён. Объявление Managed C# связывается по имени, поэтому его подсказка — просто `cs`, и имя исходного файла не попадает в metadata ни одной стороны:

```angelscript
// AccountUi.fos
namespace AccountUi
{

///@ RemoteCall Server RequestRename([MaxBytes 256] string name)
///@ RemoteCall Client RenameResult(bool accepted, string reason)

#if SERVER

[[ServerRemoteCall]]
void RequestRename(Player player, string name)
{
    // Authorize and validate before changing server state.
}

#endif

#if CLIENT

[[ClientRemoteCall]]
void RenameResult(bool accepted, string reason)
{
    // Update client presentation only.
}

#endif

}
```

Для этого файла требуется пространство имён `AccountUi`. Переименование или перемещение скрипта без согласованного изменения основы имени файла, пространства имён, объявлений и обработчиков приводит к ошибке привязки. Если входящий обработчик отсутствует, runtime сообщает ожидаемую декларацию.

Обработчики должны использовать атрибут своей принимающей стороны. Валидатор отклоняет обработчик с атрибутом противоположной стороны, атрибутированную функцию без соответствующего входящего объявления и обычный прямой вызов обработчика remote call. Отправляйте вызов через сгенерированный интерфейс:

```angelscript
// Client to server.
player.ServerCall.RequestRename("Ranger");

// Server to one player's client.
player.ClientCall.RenameResult(true, "");
```

## Контракт binding Managed C#

Разместите тот же declaration tag в `.cs` source, входящем в Managed resource pack. Managed baker создаёт typed method `RemoteCaller` для каждой outbound metadata record и добавляет соответствующее property `ServerCall`, `ClientCall`, `PlayerClientCall` или `ObserversClientCall` generated entity types. `ObserversClientCall` создаёт свой `RemoteCaller` с аудиторией наблюдателей, остальные properties используют аудиторию владельца. Inbound methods обнаруживаются по всей project assembly; они должны быть static, иметь attribute принимающей стороны, точное имя и arguments call, а на server первым принимать предоставленный движком `Player`:

```csharp
namespace Game.Scripts;

using System.Threading.Tasks;
using FOnline;

///@ RemoteCall Server RequestRename([MaxBytes 256] string name)
///@ RemoteCall Client RenameResult(bool accepted, [MaxBytes 512] string reason)

public static class AccountUi
{
    [ServerRemoteCall]
    public static async Task RequestRename(Player player, string name)
    {
        // Authorize, validate, and reacquire cover after every await.
        await ScriptTask.Delay(1);
    }

    [ClientRemoteCall]
    public static void RenameResult(bool accepted, string reason)
    {
        // Update client presentation only.
    }
}
```

Отправляйте через generated typed surface:

```csharp
player.ServerCall.RequestRename("Ranger");
player.ClientCall.RenameResult(true, "");
```

`FOnline.RemoteCall.Send(...)` остаётся низкоуровневым named entry point для generated surface и диагностики; gameplay code следует предпочитать generated method, чтобы C# compiler проверял список arguments. `RemoteCall.Loopback(...)` предназначен только для diagnostic/tests и не доказывает real peer, authentication или transport path.

## Контракт binding нативных модулей

С `FO_NATIVE_SCRIPTING` объявление может находиться в нативном модуле (`.cppm` или `.ixx`, см. [Нативные скрипты C++](../../how-to/scripting/native-cpp.md)). Сгенерированный `NativeApi::ModuleContext` каждой роли содержит `Send_<Name>(target, args...)` для исходящего вызова, где первый аргумент — игрок или, на сервере, существо, через которых вызов маршрутизируется, а для входящего — `Bind_<Name>(fn)` и `Loopback_<Name>(caller, args...)`; `fn` получает nullable caller entity, затем объявленные аргументы. `Send_<Name>` отправляет с аудиторией владельца. Серверный модуль для каждого клиентского вызова также получает `SendToObservers_<Name>(critter, args...)` — аналог `ObserversClientCall` с тем же набором наблюдателей и тем же правилом для payload. Нативное объявление принимает те же пределы аргументов, что и другие бэкенды: сервер проверяет каждый входящий payload по ним до обработчика библиотеки, а клиент проверяет входящие вызовы, объявляющие пределы.

Вызов, объявленный в нативном модуле, получает handler из нативной библиотеки принимающей роли, которая привязывает его во время инициализации. Server- или Client-библиотека, оставившая такой входящий вызов без handler, не проходит `NativeScriptBackend::Start`, иначе первый вызов от peer завершился бы ошибкой при получении. Managed backend отклоняет метод `[ServerRemoteCall]` или `[ClientRemoteCall]` для такого вызова, потому что он никогда бы не выполнился. Handler вызова, объявленного в `.fos` или `.cs`, библиотека по-прежнему может занять через `Bind_<Name>`: оба языковых backend регистрируют свои handlers как fallback. Это возможно, только пока инициализаторы модулей не отработали; более поздний `Bind_<Name>` выбрасывает исключение.

## Аргументы и сериализация

Общий wire format поддерживает разрешённые metadata primitives, integer-backed enums, `string`, `hstring`, зарегистрированные reference types, fixed-layout structs, arrays, dictionaries и dictionaries of arrays. AngelScript bridge покрывает весь этот список. Текущий Managed bridge принимает scalar values и arrays, а из ref types — только dynamic managed ref types; dictionaries, dictionary-of-array shapes и native-only ref wrappers отклоняются. Нативный bridge принимает скалярные значения, массивы и словари, а из ref types — только скриптовые с полями. Вызов, который принимает словарь массивов или ref type движка, в сгенерированный `NativeApi` не попадает: модуль не может ни отправить, ни привязать его. Поэтому известность типа metadata ещё не является полноценным backend/transport test: скомпилируйте и запеките обе стороны, затем выполните call через каждый поставляемый scripting backend и целевой network path.

Правила `T?` описаны в [Nullability.md](../../../Nullability.md). Объявление является авторитетным: принимающий обработчик должен точно повторять тип и nullable-признак каждого аргумента. Не используйте nullable-синтаксис вместо необязательного поля с предметным смыслом; определите этот смысл в протоколе явно.

Делайте payload ограниченным и предназначенным для одной задачи. В частности:

- предпочитайте компактные идентификаторы и заново разрешайте серверные сущности на принимающей стороне;
- задавайте проектные пределы длины строк и количества элементов коллекций;
- не передавайте большие снимки состояния, когда достаточно идентификатора и ревизии;
- добавляйте явный идентификатор запроса или корреляции, если одновременно могут ожидаться несколько ответов;
- вводите новый вызов или версионированный payload, если старые и новые клиенты не могут одинаково интерпретировать сигнатуру.

Для каждого недоверенного вызова клиент-сервер ограничивайте каждый уровень каждого аргумента: `MaxCount` — максимальное корректное число элементов коллекции, а `MaxBytes` — максимальный корректный сериализованный размер значения-строки или ref type вместе с префиксом длины. Каждый узел ограничен только своим объявлением: `Item.MaxBytes` ограничивает каждый элемент отдельно, поэтому длинный элемент отклоняется, даже если остальной массив короткий, а `Value.MaxCount` словаря массивов не зависит от собственного `MaxCount` словаря.

Указывайте имя настройки вместо числа, когда предел уже задан конфигурацией проекта, например `[MaxCount ClientLogs.BatchMaxEntries, Item.MaxBytes 16384] string[] entries`. Принимающая сторона читает текущее значение из своих настроек, поэтому подконфигурации и переопределения из командной строки действуют. Сервер проверяет пределы-настройки всех входящих вызовов при запуске сети, клиент — при создании движка; значение, которое не является положительным целым, останавливает запуск, а не отключает пиров, отправивших вызов. Настройки — неизменяемая конфигурация, поэтому стартовая проверка покрывает и каждое последующее чтение.

Запекание отклоняет вызов `Server` с неограниченным узлом, поэтому у каждого вызова, который может отправить клиент, есть структурный предел тела. Узел `Client` без объявленного предела не ограничен; принимающий клиент всё равно проверяет форму прочитанных данных.

```angelscript
///@ RemoteCall Server SubmitBatch(int64 sessionId, [MaxCount Batch.MaxEntries, Item.MaxBytes 4096, MaxBytes 65536] string[] entries)
```

## Авторитет и обработка ошибок

Удалённый вызов с клиента на сервер является запросом, а не доказательством разрешённости действия. Серверный обработчик должен получить личность вызывающего из предоставленного движком `Player`, а затем до изменения состояния проверить аутентификацию, владение, валидность сущностей, текущее игровое состояние, стоимость ресурсов, ограничения частоты и все проектные правила авторизации.

Не принимайте идентификатор игрока или владельца из payload как замену вызывающему `Player`. Разрешайте идентификаторы payload по обычному контракту синхронизации и доступа к сущностям, а после любого yield повторно проверяйте состояние перед использованием захваченных сущностей. Клиентские обработчики должны отвечать за представление; авторитетное состояние остаётся на сервере.

На сервере `ServerEngine::Process_RemoteCall()` отклоняет отрицательный размер payload или размер, превышающий остаток текущего frame, и разрешает объявленный вызов до allocation или копирования его тела. Поэтому неизвестный вызов не может принудить сервер выделить память под тело. Неизвестный вызов, неверный размер, payload сверх любого из пределов и payload, который validator отклоняет, вызывают `ClientDataValidationException`; job игрока считает это нарушением формата кадра: пишет одно предупреждение, жёстко отключает это соединение с `ProtocolError` и не вызывает exception reporter, который завершил бы headless-сервер для всех остальных игроков (`ServerRejectsForgedRemoteCallWithoutExceptionReport`). Структурный предел тела вызова сервер выводит из аргументов: значение фиксированного размера даёт свой размер на проводе, значение-строка или ref type — свой `MaxBytes`, а коллекция — префикс количества плюс `MaxCount`, умноженный на наибольшую запись; запись словаря массивов — это ключ плюс вложенный массив, ограниченный так же через `Value.MaxCount` и `Value.MaxBytes`. Объявленный `MaxBytes` всей коллекции или вложенного массива сужает подсчитанный размер. Запечённые метаданные всегда ограничивают вызов `Server`; без структурного предела тела вызов остаётся только у собранного вручную дескриптора с неограниченным узлом. Эффективный предел байтов — меньшее из выведенного значения и общей настройки `ServerNetwork.MaxRemoteCallPayloadSize` (по умолчанию 1 МиБ, `0` её отключает); оба проверяются до выделения памяти под тело. Выведенное значение определяет допустимую форму протокола, а global value остаётся защитным пределом для враждебного input.

Затем сервер выполняет `ValidateInboundRemoteCallData()` до получения cover вызывающего `Player` и запуска handler. Validator сначала разрешает пределы всех аргументов, чтобы ошибка конфигурации никогда не приписывалась пиру, затем проходит metadata shape, проверяет enum/hash/reference data, отклоняет отрицательное или превышающее предел число элементов collections, доказывает наличие минимально требуемых bytes до обхода collection, отклоняет ключ, значение, элемент, вложенный массив или аргумент, сериализованный размер которого превышает его `MaxBytes`, и требует полного потребления payload. AngelScript decoder независимо применяет каждый предел количества до `Reserve()` или создания container, включая nested dictionary arrays, а каждый предел размера — после чтения своего узла. Managed decoder использует общий reader `RemoteCall::ReadSimple`, повторяет проверку количества массива до создания managed `List<T>`, проверку размера элемента после каждого элемента и проверку размера аргумента после каждого аргумента, требует полного потребления и вызывает attributed handler внутри backend context. Нативная библиотека декодирует payload в своём сгенерированном коде, поэтому на клиенте хост выполняет `ValidateInboundRemoteCallData()` для вызова, объявляющего пределы, до обработчика библиотеки. На сервере сбой внутри самого handler, например script exception, спровоцированное payload, записывается в log как ошибка с именем вызова и вызывающей стороной и не передаётся reporter, поэтому один пир не может им завершить headless-сервер; следующий вызов обслуживается как обычно (`AngelScriptServerSurvivesRemoteCallHandlerFaultWithoutExceptionReport`). Клиент по-прежнему сообщает о сбое handler. Записи свойств, сообщения движения и прочие игровые сообщения подчиняются тому же правилу для поддельных значений: отправителя отключают, и ничего не сообщается ([Сеть и авторитетность](../../explanation/authority-and-networking/)). Эти transport checks не заменяют domain validation. Записывайте в log достаточно call/caller context для диагностики, не журналируя secrets или полный untrusted payload.

## Мониторинг времени выполнения и отключение

Сервер наблюдает каждое соединение независимо через настройки `ServerNetwork`:

| Настройка | По умолчанию | Значение |
| --- | --- | --- |
| `RemoteCallWarningTimeMs` | `1000` | Предупреждать, когда незавершённый входящий RPC или полный ожидающий входной фрейм достигает этого возраста. |
| `RemoteCallDisconnectTimeMs` | `30000` | Отключать этого клиента, когда любой из двух возрастов достигает порога. |
| `RemoteCallWarningIntervalMs` | `10000` | Минимальный интервал предупреждений на соединение; `0` означает одно предупреждение на непрерывный эпизод превышения. |
| `MaxPendingRemoteCalls` | `256` | Максимум принятых незавершённых обработчиков на соединение; следующий вызов отвергается с отключением до входа в обработчик. |

Ноль независимо отключает соответствующую реакцию по возрасту или предел
количества. Оба нулевых порога возраста вместе с нулевым пределом отключают учёт.
Отрицательные значения отвергаются при запуске сервера. Порог предупреждения
не обязан быть ниже порога отключения; отключение имеет приоритет.

Независимый watchdog проверяет монотонное время примерно каждые 100 мс. Ему
не нужны entity cover или свободный script worker. После проверки фрейма и размера
payload учёт вызова начинается до проверки аргументов и получения cover вызывающего игрока, а заканчивается при
фактическом завершении обработчика: синхронно, после успеха, ошибки или отмены
Managed `Task` либо возврата приостановленного AngelScript-контекста.
Диагностические идентификаторы локальны для соединения и не заменяют прикладные
request ID. Завершение по-прежнему ничего не доказывает о доставке отдельного ответа.

Нативный мониторинг использует отдельный `RpcRuntimeCallId` для исполнения RPC
и существующий `ident_t` игрока для `CallerId`; эти ID нельзя неявно смешивать.
Нулевой ID исполнения означает отсутствие учитываемого вызова.

Возраст очереди отсчитывается с прихода **последнего байта**, делающего старейший
ожидающий входной фрейм полным. Частичная доставка сама по себе не является
готовой работой. Решение принадлежит читателю фреймов; наблюдение не потребляет
вход. Учитываются все виды сообщений верхнего уровня, включая ожидающие за
выполняющимся RPC. История прихода ограничена 4096 сегментами; при объединении
сохраняется более новая отметка, поэтому сообщение может задержаться, но возраст
не завышается.

Предупреждения содержат peer, известного вызывающего, имя/ID вызова, причину,
возраст, число pending, байты буфера, общие и пометодные счётчики начала/завершения.
Для очереди `queued_call_hash` обозначает ожидающий RPC, если он известен;
`last_dispatch` и `stats_call` относятся к уже запущенной работе, их нельзя
считать именем ожидающего метода. Аргументы и учётные данные не записываются.
При выборе порогов учитывайте легитимные долгие обработчики наряду со злоупотреблениями.

Отключение записывает `DisconnectReason::RpcRuntimeLimit` и закрывает транспорт.
Оно использует `NetworkServerConnection::RequestDisconnect()` без ожидания
send/receive callbacks, которые сами могут ждать блокировку игрового потока.
Обычные `Disconnect()` / `DropAsyncCallbacks()` по-прежнему дожидаются callbacks
до уничтожения владельца. Закрытие только транспорта может отложить уведомление
об отключении, в том числе для interthread; учёт watchdog останавливается сразу.
Оно не прерывает исполняемый код, не отменяет произвольные tasks и не откатывает
игровые изменения. Владельцы завершения удерживают отдельное состояние соединения
и слабую ссылку на транспорт; disconnect/teardown очищает pending как покинутые,
позднее завершение безопасно освобождает владельца. Новое соединение получает
новое состояние.

## Запечённые метаданные

`MetadataBaker` создаёт по одному бинарному файлу метаданных для каждой цели. Запись remote call содержит:

```text
name, source-file hint, In|Out, type, nullable marker, argument name, limit count, selector, value, ..., ...
```

Для цели `Server` серверные метаданные записывают `In`, а клиентские — `Out`. Для цели `Client` направления меняются местами. Каждый аргумент — его тип, nullable-признак и имя, затем число объявленных пределов и пара selector/value для каждого, например `Item.MaxBytes 4096`. Пары идут в порядке таблицы грамматики, пределы всего аргумента первыми. Значение — положительное десятичное число или настройка `Group.Name`, которую принимающая сторона разрешает при выполнении. Регистрация отклоняет selector, которого нет у типа аргумента. Эту раскладку обозначает версия файла метаданных, поэтому файлы, запечённые с прежним trailer `Limits` уровня вызова, отклоняются как устаревшие до регистрации. Допустимые записи превращаются в `RemoteCallDesc`. AngelScript регистрирует caller methods и связывает file/namespace handlers; Managed baker генерирует typed caller methods, а Managed runtime связывает attributed assembly methods по имени.

Запечённый формат сохраняет имя исходного файла AngelScript или `cs` для объявления Managed, но не путь относительно репозитория и не строку объявления. Поэтому документация, созданная из `.fometa`, должна показывать это поле как подсказку исходного файла, а не выдумывать полное происхождение.

## Создание проектного каталога

Генератор движка читает файлы, которыми владеет parser. Он не разбирает `.fos` или `.cs` второй грамматикой:

```bash
python Engine/BuildTools/docs_metadata.py \
  --root . \
  --metadata Baking/Metadata/Metadata.fometa-server \
  --metadata Baking/Metadata/Metadata.fometa-client \
  --write
```

По умолчанию он создаёт принадлежащие проекту артефакты:

- `Docs/generated/project-remote-calls.json` для инструментов и AI-поиска;
- `Docs/generated/project-remote-calls.md` для GitHub Pages и чтения человеком.

Каждый вызов получает стабильный ID вида `script.remote-call.<target>.<name>` и статус `project-owned`. Этот статус определяет границу владения, а не обещает, что игра сохраняет обратную совместимость вызова.

Генератор строго декодирует бинарный контейнер, проверяет UTF-8 и токены пределов каждого аргумента, отклоняет дублирующиеся входы и вызовы и требует совпадения сигнатур и пределов аргументов на серверной и клиентской сторонах. Каждый аргумент в JSON содержит `limits` — объект из каждого объявленного selector, например `Item.MaxBytes`, в целое число или имя настройки; объявление в model и Markdown table записывает их обратно как пределы аргументов в квадратных скобках. Оба также показывают выбранный scripting backend и корректный для него синтаксис handler attribute. Managed handler показан неквалифицированной lookup signature, потому что baked metadata не сохраняет его declaring C# type и не сообщает, возвращает ли реализация `void` или `Task`; source hint остаётся указателем для проверки объявления. Генератор также записывает SHA-256 входных файлов. После запекания используйте те же входные пути с `--check` в CI проекта:

```bash
python Engine/BuildTools/docs_metadata.py \
  --root . \
  --metadata Baking/Metadata/Metadata.fometa-server \
  --metadata Baking/Metadata/Metadata.fometa-client \
  --check
```

Флаг `--allow-unpaired` предназначен для диагностики, когда доступна только одна сторона. Не используйте его для публикуемого production-каталога: одиночная запись не доказывает согласованность отправителя и получателя.

## Совместимость и выпуск

Проектные remote calls являются запечёнными проектными метаданными и намеренно не входят в [сгенерированную модель API движка](../../../generated/api.json). Игра должна хранить сгенерированный каталог в репозитории, сравнивать его при review и развёртывать согласованные клиентскую и серверную ревизии проекта.

Переименование вызова, изменение его цели, перестановка аргументов, изменение типа или nullable-признака аргумента либо изменение предела аргумента, включая названную в нём настройку, является изменением сетевого контракта. Изменение значения настройки, которую называет предел, меняет контракт без перезапекания, поэтому такие изменения конфигурации проверяйте так же. Зафиксируйте его в release notes и политике совместимости подключающего проекта. Изменения транспорта, формы метаданных или регистрации remote calls на уровне движка также должны соблюдать правило версии совместимости из [AGENTS.md](../../../../AGENTS.md#validation-routing).

## Диагностика

- `Remote call function not found`: в AngelScript проверьте stem файла и namespace, side guards, имя handler и точную signature; в Managed C# проверьте, что source попал в target assembly и найден matching attributed static method.
- `Remote call declared in a native module has no handler in the library`: привяжите вызов через `Bind_<Name>` в модуле принимающей роли. `Remote call declared in a native module takes its handler from the native library, not a managed method`: удалите Managed handler этого вызова.
- Ошибка проверки атрибута: используйте только marker принимающей стороны — `[[ServerRemoteCall]]` / `[[ClientRemoteCall]]` либо `[ServerRemoteCall]` / `[ClientRemoteCall]`.
- Managed rejection collection/ref type: сократите declaration до scalars, arrays и dynamic managed ref types либо оставьте этот call на AngelScript до расширения Managed bridge.
- Дублирующаяся регистрация: имена вызовов пересекаются внутри одного входящего или исходящего направления; переименуйте один контракт.
- Одиночная запись документации: серверные и клиентские метаданные получены из разных или неполных bake либо один файл устарел.
- Отсутствующие или несовпадающие пределы аргументов: заново запеките обе цели на одной revision Engine/project; запись каждого аргумента должна содержать число пределов и пары selector/value, и обе стороны должны совпадать.
- `unexpected tokens after ')'`: перенесите каждый `MaxBytes`/`MaxCollectionSize` уровня вызова на узлы, которые он должен был ограничивать, в виде `[MaxBytes N] string text` или `[MaxCount N, Item.MaxBytes N] string[] lines`.
- `unknown argument limit`: `MaxCollectionSize` теперь называется `MaxCount`; предел ключей, значений или элементов пишется с префиксом `Key.`, `Value.`, `Item.` или `Value.Item.`.
- `names no value of variable size or collection`: узла нет в типе аргумента или у него фиксированный размер, например `Item.MaxBytes` у `int32[]` или `MaxCount` у `string`.
- `needs MaxCount on every collection level`: добавьте количество или размер узла, которых не хватает; `MaxBytes` всего аргумента не ограничивает элементы вызова `Server`.
- `Remote call limit setting must hold a positive integer` при запуске: названной настройки нет в конфигурации выполнения или в ней ноль, отрицательное число либо текст.
- Нет ссылки на исходный код в сгенерированном результате: `.fometa` хранит только подсказку имени файла; исследуйте инвентарь исходного кода проекта вместо угадывания пути.
- Ошибка сериализации runtime: сократите контракт до заведомо поддерживаемых типов и добавьте узкий сквозной транспортный тест.

## Контрольный список проверки

1. Держите каждое объявление общим для входных метаданных обеих сторон.
2. Реализуйте точную входящую сигнатуру на правильной стороне и с правильным атрибутом.
3. Выполните обычное запекание ресурсов проекта; для каждого включённого backend требуются AngelScript compile без warnings и/или чистые Managed C# compile плюс analyzer pass.
4. Создайте и проверьте парный JSON/Markdown-каталог из этого bake.
5. Выполняйте `BuildTools/docs_metadata.py --check` с теми же входами в CI.
6. Проверьте авторизацию client-to-server и представление server-to-client через реальную сеть или интеграционный тест проекта.
7. Проверьте отклонение прав, устаревших идентификаторов, некорректных предметных значений, global/per-argument пределов payload, а также пределов внешних и вложенных коллекций.
8. Для каждого несовместимого изменения вызова задайте явное решение по выпуску и совместимости.

Принадлежащий движку AngelScript [минимальный проект](../../../../Examples/MinimalProject/README.ru.md) доказывает разбор declarations, обе inbound binding, paired baked metadata, stable catalog IDs и server lifecycle startup. `Test_ManagedScriptBaker` вместе с Managed CoreScripts tests доказывают generated caller shape и managed handler registration/loopback. Ни один из этих уровней не заменяет реальные multiplayer transport/authorization tests игры.

## См. также

- [Скриптовый runtime](../../explanation/scripting-runtime/) — устройство скриптовой подсистемы и владение callback.
- [Nullability.md](../../../Nullability.md) — nullable-контракт скриптов и совпадение сигнатур remote call.
- [GeneratedApiAndMetadata.md](../metadata/index.md) — граница владения codegen и запечённых метаданных.
- [Сеть и авторитетность](../../explanation/authority-and-networking/) — модель транспорта и соединений.
- [Baking Pipeline](../../explanation/content-pipeline/baking.md) — пакеты ресурсов и выполнение baker.
