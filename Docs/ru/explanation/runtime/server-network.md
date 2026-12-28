---
layout: default
title: Сеть серверов
locale: ru
document_id: server-network
permalink: /Docs/ru/explanation/runtime/server-network.html
---

# Сеть серверов
<!-- docs-translation: {"document_id":"server-network","locale":"ru","source_path":"Docs/en/explanation/runtime/server-network.md","source_sha256":"b455fc08e07c7435e19e2fe1d58cb0b8b67a524f2a5f5abf956df98d3fde46ea"} -->
Несколько серверов одной игры могут работать на одной общей базе. Каждый из них, *узел*, держит в памяти свою часть мира. Движок записывает, какой узел чем владеет, и никогда не даёт двум узлам одно и то же. Кто что держит и когда передаёт другому, решает проект.

Эта страница описывает то, что уже есть: владение частями мира и ролями, загрузку и выгрузку локаций, значения `Game`, которые принадлежат узлу или роли, и правила работы узлов. Узлы пока не обмениваются сообщениями, игрока нельзя передать с одного узла на другой, а упавший узел сохраняет за собой всё, чем владел, до своего следующего старта. Полное устройство и порядок следующих шагов описывает [ADR-0008](../../contributing/decisions/0008-server-network-foundation.md).

Сервер без имени узла — *одиночный сервер*. Он выполняет тот же код, хранит владение в памяти и не посылает базе ни одного лишнего запроса. Ничего из описанного здесь для него делать не нужно.

Читайте эту страницу вместе со следующими:

- [Серверная среда выполнения](server.md) — старт, остановка и события сервера;
- [Сохранение данных](../persistence/) — требования к хранилищу, на которых построено владение;
- [Сохраняемое состояние](../../how-to/mechanics/persistent-state.md) — что такое сохраняемая сущность и когда она возвращается;
- [Жизненный цикл и конкурентность скриптов](../../how-to/scripting/lifecycle-and-concurrency.md) — покрытие сущностей в callbacks;
- [Эксплуатация релиза](../../how-to/release/operations.md) — процесс, его файл здоровья и остановка.

<a id="source-paths-inspected"></a>
## Проверенные пути исходного кода

- `Source/Server/ServerNode.h`
- `Source/Server/ServerNode.cpp`
- `Source/Server/NodeProtocol.h`
- `Source/Server/NodeProtocol.cpp`
- `Source/Server/NodeDirectory.h`
- `Source/Server/NodeDirectory.cpp`
- `Source/Server/Server.h`
- `Source/Server/Server.cpp`
- `Source/Server/EntityManager.h`
- `Source/Server/EntityManager.cpp`
- `Source/Server/MapManager.cpp`
- `Source/Server/Critter.cpp`
- `Source/Scripting/ServerGlobalScriptMethods.cpp`
- `Source/Scripting/Managed/CoreScripts/ScriptTask.cs`
- `Source/Common/Settings.inc`
- `Source/Tests/Test_NodeProtocol.cpp`
- `Source/Tests/Test_NodeDirectory.cpp`
- `Source/Tests/Test_ServerNetwork.cpp`
- `Source/Tests/Test_ServerOwnershipScripts.cpp`
- `Source/Tests/Fixtures/NetworkExample/Duties.cs`

<a id="parts-of-the-world"></a>
## Части мира

Мир делится на части. Часть загружается, выгружается и имеет владельца только целиком:

| Часть | Что к ней относится |
| --- | --- |
| Сохраняемая локация | Её карты с предметами и NPC и всё, что внутри них |
| Сохраняемое существо, которое не возвращается вместе с сохранённой локацией | Его предметы и другие внутренние сущности. Такой частью всегда бывает персонаж игрока, даже когда он стоит на карте локации |
| Запись игрока | Только сама запись |

Часть находится в памяти узла, только пока общая база называет этот узел её владельцем:

- **Загрузка** сначала захватывает часть и только потом читает её записи. Захват — одно условное изменение, поэтому, если два узла просят одну часть в один момент, её получает один из них, а другой получает ответ `OtherNode`.
- **Выгрузка** сохраняет часть и затем возвращает её. Узел в фоне ждёт, пока все изменения части окажутся в базе, и только после этого запись о владении исчезает. Поэтому следующий владелец всегда читает последнее состояние, а сразу после выгрузки часть ещё недолго числится за узлом, который её выгрузил. Части возвращаются в том порядке, в котором их выгружали.
- **Новая часть** принадлежит узлу, который её создал. Запись о владении попадает в базу вместе с её первой записью.
- **Штатная остановка** возвращает всё сразу.

NPC сохранённой локации принадлежит ей, и по своему идентификатору его загрузить нельзя. Когда сохраняемый NPC уходит из сохранённой локации, он становится отдельной частью, и узел захватывает его раньше, чем что-либо о нём меняется. Если база не отвечает, перевод выбрасывает исключение, а NPC остаётся на месте. К какому из двух видов относится существо, говорит [его запись](../persistence/#where-a-critter-comes-back).

Несохраняемые сущности ни к какой части не относятся. Они живут и исчезают вместе с узлом, который их создал.

<a id="choosing-what-a-node-loads"></a>
## Что загружает узел

При старте сервер спрашивает скрипты о каждой сохранённой локации событием `Game.OnLocationStartupLoad(locId, locPid, load)`. Чтобы оставить локацию в базе, обработчик ставит `load` в `false`. Он может и сам загружать, менять и уничтожать сохранённые локации: старт продолжится с тем, что найдёт после него. Локацию, которой владеет другой узел, сервер пропускает, ничего у того узла не спрашивая, и старт продолжается. В конце восстановления строка журнала сообщает, сколько локаций осталось в базе и сколько из них принадлежат другим узлам.

Без обработчика узел берёт все свободные локации. Событие есть и на одиночном сервере: оставленную локацию можно загрузить позже. Одна сохранённая локация, которую нельзя восстановить, останавливает весь старт; если обработчик поставит для неё `load` в `false`, сервер запустится без неё.

Во время работы части перемещают скрипты:

| Метод | Что делает |
| --- | --- |
| `Game.LoadLocation(locId, result)` | Захватывает и загружает сохранённую локацию со всем содержимым |
| `Game.UnloadLocation(loc)` | Сохраняет локацию с содержимым, убирает её из памяти и возвращает |
| `Game.LoadCritter(crId, forPlayer, result)` | Захватывает и загружает сохранённое существо |
| `Game.UnloadCritter(cr)` | Сохраняет существо, убирает его из памяти и возвращает |
| `Game.GetPartOwner(id)` | Имя узла, который владеет локацией, существом или игроком; пусто, когда часть свободна, и всегда пусто на одиночном сервере |
| `Game.LoadLocationAsync`, `Game.LoadCritterAsync` | Та же работа в задании сервера с ответом в callback. В C# вместо него можно ждать `ScriptTask.LoadLocation` и `ScriptTask.LoadCritter` |
| `Game.LoadCritter(crId, forPlayer)` | Прежняя форма без `result`: возвращает существо, а при любом отказе выбрасывает исключение |

`Game.UnloadLocation` отказывает исключением и ничего не меняет, если локация не сохраняется, ещё не инициализирована, уничтожается или если на одной из её карт стоит персонаж игрока, даже когда игрок не в сети. Таких персонажей сначала нужно увести. С той минуты, когда выполняется `Game.OnLocationUnload`, в локацию никто не войдёт, но его обработчики ещё могут забрать из неё то, что должно остаться в игре. Остановить выгрузку они не могут, а просьба уничтожить локацию там ничего не делает. В `Game.OnCritterUnload` забирать NPC уже поздно: перевод выбросит исключение.

Запись игрока захватывает вход и возвращает выход. Когда она принадлежит другому узлу, `Game.LoginPlayerToExistentRecord` выбрасывает исключение, а соединение остаётся рабочим, поэтому проект может предложить клиенту повторить попытку или подключиться к другому узлу.

<a id="answers"></a>
## Ответы

Каждый метод, который что-то захватывает, возвращает `OwnershipResult`:

| Ответ | Что он значит | Что делать |
| --- | --- | --- |
| `Granted` | Часть загружена этим вызовом или роль принадлежит этому узлу | Продолжать |
| `AlreadyLoaded` | Сущность уже в памяти этого узла | Найти её по идентификатору |
| `OtherNode` | Владеет другой узел | Оставить работу ему или спросить позже |
| `NotFound` | Такой сущности в базе нет, идентификатор принадлежит чему-то другого вида или скрипты уничтожили сущность во время загрузки | Забыть идентификатор |
| `Rejected` | Сохранённую сущность нельзя восстановить, её отклонил скрипт или это NPC сохранённой локации | Смотреть журнал |
| `Busy` | С ней прямо сейчас работает другое задание этого узла | Спросить чуть позже. Асинхронные формы повторяют сами и такого ответа не дают |
| `Unavailable` | База не дала пригодного ответа | В памяти ничего не изменилось, позже попытка может удаться |

Хороший ответ не только `Granted`: после `AlreadyLoaded` сущность тоже здесь. В обоих случаях найдите её по идентификатору, синхронизируйте и будьте готовы к тому, что её уже снова нет.

Захват стоит нескольких запросов к базе, один за другим: загрузка на узле — от шести до восьми, отказ — двух или трёх. Синхронные формы на это время занимают задание, из которого вызваны, со всем его покрытием сущностей. Берите асинхронные формы, если тех же сущностей могут ждать многие игроки, а в C# — всегда после `await`: такой код выполняется в главном рабочем потоке сервера. Callback выполняется один раз и без покрытия сущностей. После `await` заблокируйте то, что вам нужно: прежнее покрытие могло пропасть, а могло и остаться.

Асинхронный запрос занимает поток сервера, пока база молчит. Если сущностей много, запросите несколько, а следующие — из callback. О том, что другой узел что-то вернул, скриптам никто не сообщает: после `OtherNode` спрашивайте снова с паузой в секунду или больше, потому что каждая попытка — это строка в журнале.

Когда сервер останавливается, незаконченные запросы ответа не получают. Метод C#, который ждёт ответа, дальше не пойдёт, и даже его блок `finally` не выполнится.

<a id="roles"></a>
## Роли

Роль — это имя, которое держит не больше одного узла. Она нужна для работы, которую должны делать в одном месте: аукцион, часы мира, единственное появление босса.

- `Game.ClaimRole(role)` возвращает `Granted`, когда роль принадлежит этому узлу, в том числе если он держал её и раньше. То же самое в задании сервера делает `Game.ClaimRoleAsync`, а в C# ещё и `ScriptTask.ClaimRole`.
- `Game.HasRole(role)` без запроса к базе говорит, держит ли роль этот узел. `Game.GetRoleOwner(role)` называет узел, который её держит, и на одиночном сервере всегда пуст. Не сравнивайте его с именем узла, чтобы узнать, здесь ли роль: на одиночном сервере оба пусты, и ответ будет «да» для любой роли.
- `Game.ReleaseRole(role)` возвращает роль, когда сделанные до этого изменения окажутся в базе. Для роли, которую узел не держит, и внутри двух событий ниже он выбрасывает исключение.
- `Game.OnRoleClaim(role)` выполняется, когда узел получает роль, то есть и при каждом его старте: прежде чем создавать то, что относится к роли, проверьте, нет ли этого уже. Для роли, захваченной во время старта, событие выполняется после `Game.OnStart`, когда всё содержимое узла уже загружено. Если роль приходит позже, её содержимое может ещё лежать в базе: сначала загрузите его по идентификатору. Если обработчик выбросит исключение, роль останется у узла, а её работу не будет делать никто: верните такую роль из события времени. `Game.OnRoleRelease(role)` выполняется до возврата роли, и `HasRole` внутри него ещё истинен.

Роль принадлежит узлу, пока он её не вернёт или штатно не остановится. Это не аренда на срок: медленный узел и узел, который на время потерял базу, свои роли сохраняют. Имя занимает не больше 128 байт, не начинается с `_` и не равно `Node`. Какие роли есть в проекте, движок не знает, поэтому имя с опечаткой станет ещё одной ролью, и никто этого не заметит: держите каждое имя в одной константе.

На одиночном сервере любой захват удаётся, поэтому скриптам с ролями второй вариант не нужен.

<a id="events-on-each-path"></a>
## События на каждом пути

| Путь | События по порядку |
| --- | --- |
| Старт сервера, локация загружается | `OnLocationStartupLoad`, `OnCritterPreLoad` для каждого NPC, `OnLocationInit` и события инициализации её карт, NPC и предметов с `firstTime == false` |
| Старт сервера, локация остаётся в базе | `OnLocationStartupLoad` |
| `Game.LoadLocation` | `OnCritterPreLoad` для каждого NPC, те же события инициализации, `OnLocationLoad` |
| `Game.UnloadLocation` | `OnLocationUnload`, затем `OnCritterUnload` для каждого NPC. Событий `...Finish` нет, потому что ничего не уничтожается |
| `Game.ClaimRole` во время работы | `OnRoleClaim` до возврата из вызова; для роли, которую узел уже держит, события нет |
| `Game.ReleaseRole` | `OnRoleRelease` |
| Штатная остановка | `OnFinish`, ни одного из событий выше |

NPC локации не получают `OnCritterLoad`. Код, который что-то восстанавливает, должен жить в событиях инициализации с `firstTime == false`: они выполняются на каждом пути. Если скрипт держит собственные данные о картах или предметах локации, он убирает их в `OnLocationUnload`.

Обработчику `OnLocationStartupLoad` на C# стоит возвращать `EventResult`. Ошибка в обработчике без результата попадает в журнал, а старт продолжается с тем значением `load`, которое было, и может загрузить локацию, которой здесь не место.

<a id="values-of-game"></a>
## Значения `Game`

На одиночном сервере у свойства `Game` одно значение. В сети за него кто-то должен отвечать, поэтому каждое свойство `Game` видов `Server` и `Common` объявляет область действия, даже если оно не сохраняется:

```text
///@ Property Game Server int32 DayNumber Mutable Persistent Scope = World
///@ Property Game Server int32 VisitsToday Mutable Scope = Node
///@ EntityHolder Server Game TradeRoute TradeRoute Persistent Scope = World
```

| Область | Что она значит |
| --- | --- |
| `Scope = Node` | У каждого узла своё значение и своя запись |
| `Scope = <Role>` | Значение есть у узла, который держит роль. На остальных чтение и запись выбрасывают исключение с именами свойства и роли, а их клиенты видят у синхронизируемого свойства значение по умолчанию |

Тот же флаг ставится на записи держателей `Game`, и сущности, которые в них лежат, следуют за ним. У свойств `Client` и `Virtual` и у свойств других сущностей области нет. Пока хоть одна область не указана, узел не стартует, а журнал называет каждое такое свойство. Одиночный сервер принимает свойства без области и никогда не отказывает в доступе к значению.

Роль, именем которой названа область, особая. Её нужно захватить до конца `Game.OnInit`, и узел держит её до остановки, потому что её значения и сущности загружаются вместе с миром. Сущности доступны начиная с `Game.OnStart`, там обработчик и создаёт недостающие: сущность, добавленная в сохранённый список `Game` ещё в `Game.OnInit`, срывает старт. Захватывайте такую роль методом `Game.ClaimRole`: асинхронный захват выполнится уже после старта, а для неё это поздно. Правило действует и на одиночном сервере, поэтому проект заметит поздний захват раньше, чем у него появится сеть.

База одиночного сервера становится базой сети, когда на ней впервые стартует узел. Значения роли переходят от одиночного сервера, когда роль захватывают в первый раз. Значения с `Scope = Node` на каждом узле начинаются со своих значений по умолчанию, и списки сущностей в таких записях держателей тоже: если какой-то список больше никто не загружает, предупреждение при первом старте его назовёт. Синхронизированное время нового узла продолжается с самого позднего из сохранённых. Если область сохраняемого свойства позже изменится, его значение останется в другой записи, и проект должен перенести его миграцией, пока ни один узел не работает. Мигратор документа `Game` в сети видит значения только одной записи: записи узла или записи одной роли.

<a id="generating-the-world"></a>
## Создание мира

`Game.OnGenerateWorld` выполняется один раз для базы. В сети мир создаёт первый узел, а старт любого другого отклоняется с текстом `World is being generated by another node, start again when it is ready`, пока всё не сохранится. Если создать мир может только один из узлов, например потому, что для этого нужна определённая роль, на остальных обработчик возвращает `StopChain`: их старт не удаётся и ничего после себя не оставляет, а право создать мир снова свободно.

Узел, который погиб, пока созданный мир сохранялся, оставляет в базе только его часть. При следующем старте он это обнаруживает и отказывает с текстом `Database has only a part of the generated world`, а остальным узлам отказывают по-прежнему. В этом мире ещё никто не играл, поэтому удалите базу и начните заново.

<a id="example"></a>
## Пример

Одну игру ведут два узла: у Alpha весь мир, у Beta гавань, с которой связана отдельная роль. Конфигурация проекта описывает сервер, который держит всё:

```ini
Server.DbStorage = SQLite /srv/sample/world
Sample.KeepsWorld = True
Sample.KeepsHarbor = True
```

Все узлы запускаются из одного пакета, и что достаётся каждому, говорит командная строка:

```bash
./Sample_ServerHeadless --Server.NodeName Alpha --Common.UserWritablePath /srv/sample/alpha --Sample.KeepsHarbor False
./Sample_ServerHeadless --Server.NodeName Beta --Common.UserWritablePath /srv/sample/beta --Sample.KeepsWorld False --Network.ServerPort 4001
```

Скрипты на C#:

```csharp
///@ Setting Server bool Sample.KeepsWorld
///@ Setting Server bool Sample.KeepsHarbor
///@ Property Game Server int32 DayNumber Mutable Scope = World Persistent

namespace Sample;

using System.Threading.Tasks;
using FOnline;

#if SERVER

public static class Duties
{
    private const string World = "World";
    private const string Harbor = "Location/Harbor";

    [ModuleInit]
    internal static void InitDuties()
    {
        Game.OnInit.Subscribe(ClaimDuties, EventPriority.High);
        Game.OnGenerateWorld.Subscribe(AllowNewWorld, EventPriority.High);
        Game.OnLocationStartupLoad.Subscribe(ChooseLocation);
        Game.OnRoleClaim.Subscribe(StartDuty);
    }

    [Event]
    internal static EventResult ClaimDuties()
    {
        bool ready = (!Settings.Sample.KeepsWorld || Game.ClaimRole(World) == OwnershipResult.Granted) &&
                     (!Settings.Sample.KeepsHarbor || Game.ClaimRole(Harbor) == OwnershipResult.Granted);
        return ready ? EventResult.ContinueChain : EventResult.StopChain;
    }

    // Another node would create its own content only, and nobody generates a world twice
    [Event]
    internal static EventResult AllowNewWorld()
    {
        return Game.HasRole(World) ? EventResult.ContinueChain : EventResult.StopChain;
    }

    [Event]
    internal static EventResult ChooseLocation(ident locId, hstring locPid, ref bool load)
    {
        load = Game.HasRole(locPid == "Harbor".hstr() ? Harbor : World);
        return EventResult.ContinueChain;
    }

    // Runs after OnStart, so everything that belongs to this node is loaded
    [Event]
    internal static void StartDuty(string role)
    {
        if (role == World) {
            Game.StartTimeEvent(new timespan(1800, TimePlace.Seconds), new timespan(1800, TimePlace.Seconds), NextDay);
        }
        else if (role == Harbor && Game.GetLocation("Harbor".hstr()) == null) {
            Game.CreateLocation("Harbor".hstr()).MakePersistent(true);
        }
    }

    [TimeEvent]
    internal static void NextDay()
    {
        Game.DayNumber++;
    }

    // A travelling NPC is in the memory of one node only
    public static async Task WelcomeGuest(ident guestId)
    {
        if (await ScriptTask.LoadCritter(guestId, false) == OwnershipResult.OtherNode) {
            Game.Log($"Guest {guestId} is with another node");
            return;
        }

        Critter? guest = Game.GetCritter(guestId);

        if (guest != null && await Sync.Lock(guest)) {
            Game.Log($"Guest {guest.Name} is here");
        }
    }
}

#endif
```

То же на AngelScript:

```angelscript
///@ Setting Server bool Sample.KeepsWorld
///@ Setting Server bool Sample.KeepsHarbor
///@ Property Game Server int32 DayNumber Mutable Scope = World Persistent

const string World = "World";
const string Harbor = "Location/Harbor";
const hstring HarborPid = "Harbor".hstr();

[[ModuleInit]]
void InitDuties()
{
    Game.OnInit.Subscribe(ClaimDuties, EventPriority::High);
    Game.OnGenerateWorld.Subscribe(AllowNewWorld, EventPriority::High);
    Game.OnLocationStartupLoad.Subscribe(ChooseLocation);
    Game.OnRoleClaim.Subscribe(StartDuty);
}

[[Event]]
EventResult ClaimDuties()
{
    bool ready = (!Settings.Sample.KeepsWorld || Game.ClaimRole(World) == OwnershipResult::Granted) &&
                 (!Settings.Sample.KeepsHarbor || Game.ClaimRole(Harbor) == OwnershipResult::Granted);
    return ready ? EventResult::ContinueChain : EventResult::StopChain;
}

// Another node would create its own content only, and nobody generates a world twice
[[Event]]
EventResult AllowNewWorld()
{
    return Game.HasRole(World) ? EventResult::ContinueChain : EventResult::StopChain;
}

[[Event]]
EventResult ChooseLocation(ident locId, hstring locPid, bool& load)
{
    load = Game.HasRole(locPid == HarborPid ? Harbor : World);
    return EventResult::ContinueChain;
}

// Runs after OnStart, so everything that belongs to this node is loaded
[[Event]]
void StartDuty(string role)
{
    if (role == World) {
        Game.StartTimeEvent(timespan(1800, 3), timespan(1800, 3), NextDay); // The unit 3 is a second
    }
    else if (role == Harbor && Game.GetLocation(HarborPid) == null) {
        Game.CreateLocation(HarborPid).MakePersistent(true);
    }
}

[[TimeEvent]]
void NextDay()
{
    Game.DayNumber = Game.DayNumber + 1;
}

// A travelling NPC is in the memory of one node only
void WelcomeGuest(ident guestId)
{
    Game.LoadCritterAsync(guestId, false, OnGuestLoaded);
}

[[Async]]
void OnGuestLoaded(ident guestId, OwnershipResult result)
{
    if (result == OwnershipResult::OtherNode) {
        Game.Log("Guest " + guestId + " is with node " + Game.GetPartOwner(guestId));
        return;
    }

    Critter? guest = Game.GetCritter(guestId);

    if (guest != null && Game.TrySyncEntity(guestId)) {
        Game.Log("Guest " + guest.Name + " is here");
    }
}
```

Проект добавляет прототипы и второй обработчик `OnGenerateWorld`, который создаёт остальные локации мира. Дальше происходит вот что:

1. **Пустая база.** Первым запускайте узел Alpha: мир создаёт он. Если первым придёт узел Beta, его остановит `AllowNewWorld`: старт закончится ошибкой `Generate world script failed` и ничего после себя не оставит. Пока Alpha создаёт мир, узлу Beta тоже отказывают.
2. **Первый старт Beta.** Узел спрашивают о каждой локации, и он не берёт ни одной. Затем `StartDuty` создаёт гавань, и она становится новой частью мира за узлом Beta. `Game.GetLocation` ищет только в памяти этого узла. Здесь этого достаточно: без роли гавань никто не загружает и не создаёт. Узел, который захватит роль позже, должен сначала загрузить сохранённую гавань.
3. **Перезапуски.** Alpha оставляет гавань в базе, работает Beta или нет. Beta загружает гавань, и больше ничего. `OnRoleClaim` приходит при каждом старте, поэтому `StartDuty` сначала ищет гавань и только потом создаёт её.
4. **Значения.** Скрипт на узле Beta, который читает `Game.DayNumber`, получает исключение с именами `DayNumber` и `World`.

Без этих аргументов те же скрипты работают как одиночный сервер с обеими обязанностями. Когда его база становится базой сети, узлы делят локации между собой, а Alpha продолжает с сохранённого дня.

Обработчик ответа на AngelScript называет и узел, у которого находится гость. В C# код после `await` идёт на главном рабочем потоке, и этот дополнительный запрос задержал бы весь сервер.

<a id="running-a-network"></a>
## Как запускать сеть

Настройки узла:

| Настройка | Что она значит |
| --- | --- |
| `Server.NodeName` | Имя узла: латинские буквы, цифры, `-` и `_`, не больше 64 знаков. Пусто у одиночного сервера |
| `Server.BuildNumber` | Номер сборки. Номер меньше того, что записан в базе, отклоняется |
| `Server.DbStorage` | Одна и та же база для всех узлов. Для SQLite нужен абсолютный путь, и работает она только для узлов одной машины |
| `Common.UserWritablePath` | Каталог узла. В нём лежат журнал восстановления и доказательство того, что прежний запуск этого узла окончен |

Правила:

1. **Одна сборка на всех узлах.** Нужны один и тот же исполняемый файл сервера и одни и те же ресурсы: при старте сравнивается их отпечаток. Поэтому все узлы сети работают на одной платформе. Узел другой сборки не стартует, пока хотя бы у одного другого узла открыт запуск нынешней. Чтобы обновиться, штатно остановите все узлы и запустите новую сборку с большим `Server.BuildNumber`.
2. **Свой каталог у каждого узла.** Двум процессам в одном каталоге отказывают. Каталог должен оставаться при узле; никогда не копируйте его на другую машину, пока узел может работать. `Alpha` и `alpha` — два разных узла, но в Windows и macOS их файлы называются одинаково, поэтому имена должны различаться не только регистром.
3. **Упавший узел запускают снова с тем же именем и в том же каталоге.** Он продолжает прежний запуск: применяет журнал восстановления, берёт части, которые скрипты загружают снова, а остальные возвращает в конце старта. На MongoDB он перед этим ждёт 36 секунд, потому что запись погибшего процесса может дойти с таким опозданием.
4. **На базе сети нет места одиночному серверу.** После первого старта узла сервер без `Server.NodeName` на этой базе не стартует.
5. **Снимки мира есть только у одиночного сервера.** Узел их не создаёт и не восстанавливает.

Если узел обнаружил, что его запуск окончен, потому что кто-то удалил или заменил запись сети, он сразу завершает процесс без сохранения: его части могли уже достаться другому узлу.

<a id="when-a-start-is-refused"></a>
### Когда старт отклонён

| Последняя ошибка в журнале | Причина и выход |
| --- | --- |
| `Server network needs a scope of every Game property` | Свойства названы в строках перед ней |
| `Node of a network needs a database that several servers can open, SQLite by an absolute path` | Выберите такую базу, см. [требования к хранилищу](../persistence/#storage-contract) |
| `Lock file of the node is held by another process or can't be opened` | В этом каталоге работает другой процесс, или у сервера нет к нему доступа. Остановите другой процесс, дайте узлу отдельный каталог или откройте серверу доступ |
| `Token file of the node is damaged` | Если строка кончается словами `Can't read the file`, откройте серверу доступ к файлу. Иначе файл кто-то изменил: сохраните копию, удалите файл и повторите старт. Если старт затем отклонён из-за открытого запуска, действуйте как при потерянном каталоге |
| `Another server runs with this Server.NodeName or has crashed in another directory` | У двух серверов одно имя: дайте этому собственное. Или узел перенесли либо он потерял свой каталог: запустите его в прежнем каталоге, а если каталога больше нет, смотрите ниже |
| `Nodes of another build still have open runs` | Штатно остановите названные узлы или запустите этот узел в их сборке. Если строка перед ней говорит, что запуск остаётся открытым ради изменений в журнале восстановления, сначала ещё раз запустите этот узел в прежней сборке |
| `Nodes with the same build number but another executable or other resources still have open runs` | То же самое. Два отпечатка в сообщении показывают, что сборки разные, хотя номера у них одинаковые |
| `Network runs a newer build` | Установите нынешнюю сборку. Чтобы вернуть сеть к более старой, штатно остановите все узлы и дайте старой сборке `Server.BuildNumber` больше нынешнего. Сервер без окна и дочерний процесс daemon завершаются с кодом 78, поэтому тот, кто следит за самим процессом, отличит этот случай от сбоя |
| `Recovery log was left by a server without Server.NodeName` | До сих пор каталог принадлежал одиночному серверу, и изменений из его журнала в базе нет. Запустите сервер ещё раз без `Server.NodeName`, штатно остановите и только потом запускайте узел |
| `Recovery log belongs to a run that is over or to a single server, set the file aside to start without its changes` | Сеть ушла вперёд без изменений из этого журнала, поэтому в базе их нет и добавить их уже нельзя. Сначала отложите журнал и разберите его |
| `Recovery log has changes of an earlier start, but DataBase.OpLogEnabled is off` | Запустите узел один раз с включённой настройкой |
| `World is being generated by another node, start again when it is ready` | Повторите старт, когда другой узел закончит |
| `Run of the node is not opened, the database or the token file has failed` и `World can't be generated, the database has not answered` | Сбой назван в ошибках перед ней. Повторите старт, когда он устранён |
| `Network record is broken or has an unknown format` | Запись `Network` кто-то изменил, или её записал более новый движок. Если новый движок ни при чём, действуйте как при потерянном каталоге |
| `Database has only a part of the generated world` | См. [Создание мира](#generating-the-world) |
| `Database belongs to a server network, Server.NodeName is required` | На базе сети запустили одиночный сервер |

Если каталог упавшего узла потерян навсегда, его части остаются за ним. Пока принудительного освобождения нет, выход такой: штатно остановите все остальные узлы, подождите минуту, удалите запись `Network` в коллекции `NetworkState` и больше ничего, затем снова запустите узлы. Изменения, которые были только в потерянном журнале восстановления, пропадут. То же самое сделайте после восстановления из [резервной копии](../../how-to/release/backup-and-recovery.md). Никогда не удаляйте коллекцию `NetworkCounters`: номера сущностей начали бы выдаваться повторно.

<a id="what-an-operator-sees"></a>
### Что видит оператор

У узла в файле здоровья есть строки `Node name`, `Network`, `Node run`, `Node build`, `Owned parts`, `Owned roles` и `Waiting releases`, у одиночного сервера их нет. Те же значения возвращает инструмент агента `server.status` в `stats.node`. Если `Waiting releases` несколько минут не уменьшается, значит, база не принимает изменения.

<a id="collections-in-the-database"></a>
## Коллекции в базе

| Коллекция | Содержимое | Пишут ли в неё скрипты |
| --- | --- | --- |
| `NetworkState` | Одна запись со всеми узлами, их запусками и сборкой | Нет |
| `NetworkParts` | По одной записи на каждую занятую часть: узел и запуск | Нет |
| `NetworkRoles` | По одной записи на каждую занятую роль: узел и запуск | Нет |
| `NetworkCounters` | Номера сущностей, записей истории и запусков | Нет |
| `NetworkNodeValues` | Значения `Game` с `Scope = Node`, по одной записи на узел | Как в `Game` |
| `NetworkRoleValues` | Значения `Game` с `Scope = <Role>`, по одной записи на роль | Как в `Game` |

Методы `Game.Db*` отказываются писать в первые четыре коллекции, в том числе на одиночном сервере; читать их можно. Прочитать запись части, которой владеет другой узел, тоже можно, но в ней последнее сохранённое состояние, и оно может отставать от памяти владельца. Писать в такую запись — ошибка, которую движок пока не замечает.

<a id="limits"></a>
## Чего пока нет

- Упавший узел никто не заменяет. Его части и роли ждут его следующего старта.
- Игрок меняет узел, только выйдя с одного и войдя на другом.
- Часы у каждого узла свои. Синхронизированное время двух узлов может расходиться на несколько секунд, поэтому время, сохранённое в части мира, для узла, который загрузит её следующим, может оказаться в будущем.
- Узлы не делят ничего, кроме базы. Проекту, которому нужны сообщения между узлами, придётся подождать связи узлов или сделать свою.

<a id="tests"></a>
## Тесты

- `Test_NodeProtocol.cpp` перебирает все порядки шагов нескольких узлов с падениями и потерянными ответами и ищет часть с двумя владельцами.
- `Test_ServerNode.cpp` проверяет владение одного процесса на базе, которая отказывает в выбранные моменты.
- `Test_ServerNetwork*.cpp` запускают несколько полных серверов на одной базе, передают части между ними и убивают их. `Test_ServerPartOwnership.cpp` делает это в случайном порядке.
- `Test_ServerOwnershipScripts.cpp` и `Test_ManagedScriptOwnership.cpp` вызывают методы этой страницы из AngelScript и из C# и выполняют пример.
- `test_server_node_crash.py` убивает настоящие процессы на общей базе. У каждого из них есть владение, каталог и журнал восстановления, как у узла. Базу он убивает тоже.

Как их запускать, рассказано на странице [«Тестирование»](../../contributing/testing/).
