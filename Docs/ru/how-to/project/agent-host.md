---
layout: default
title: Встраивание agent host в приложения движка
locale: ru
document_id: project-agent-host
permalink: /Docs/ru/how-to/project/agent-host.html
---

# Встраивание agent host в приложения движка
<!-- docs-translation: {"document_id":"project-agent-host","locale":"ru","source_path":"Docs/en/how-to/project/agent-host.md","source_sha256":"f70b7f51e0274363172ff52a04c928f5e6b4507462ae1feae340811da1bcc4b7"} -->
Каждая роль приложения, которую сборка включила, несёт agent host, принадлежащий
движку: endpoint [Agent Protocol](../agent-protocol.md)
внутри этого процесса. Эта страница — руководство по встраиванию для игровых
проектов и native-расширений. Она описывает параметр сборки и его определения
компиляции, настройки `Agent.*`, какое приложение владеет host и когда он
запускается и останавливается, контексты выполнения вызовов tools, native-регистрацию,
скриптовый API `Game.Agent*`, managed-объявления `[AgentTool]`, встроенные клиенты, токены, аудит и то, как не допустить
host в поставляемые клиенты. Сам wire-контракт описан в
[сгенерированном справочнике Agent Protocol](../../reference/agent-protocol/index.md);
ИИ-клиенты подключаются через [MCP gateway агентов](agent-mcp.md).

## Проверенные исходные пути

- `Source/Common/AgentHost.h`
- `Source/Common/AgentHost.cpp`
- `Source/Common/Settings.inc`
- `Source/Client/Client.h`
- `Source/Client/Client.cpp`
- `Source/Client/Client-Agent.cpp`
- `Source/Server/Server.h`
- `Source/Server/Server.cpp`
- `Source/Server/Server-Agent.cpp`
- `Source/Server/WorkerPool.h`
- `Source/Tools/Mapper.cpp`
- `Source/Tools/Baker.h`
- `Source/Tools/BatchAppAgent.h`
- `Source/Tools/BatchAppAgent.cpp`
- `Source/Applications/BakerApp.cpp`
- `Source/Applications/ASCompilerApp.cpp`
- `Source/Applications/ManagedScriptBakerApp.cpp`
- `Source/Applications/ServerApp.cpp`
- `Source/Applications/ServerHeadlessApp.cpp`
- `Source/Scripting/ClientGlobalScriptMethods.cpp`
- `Source/Scripting/ServerGlobalScriptMethods.cpp`
- `Source/Scripting/Managed/CoreScripts/AgentTools.cs`
- `Source/Scripting/Managed/CoreScripts/Initializator.cs`
- `Source/Tests/Test_AgentHost.cpp`
- `Source/Tests/Test_AngelScriptAgentTools.cpp`
- `BuildTools/cmake/stages/Init.cmake`
- `BuildTools/cmake/stages/CoreLibs.cmake`
- `BuildTools/cmake/stages/EngineSources.cmake`
- `BuildTools/cmake/ProjectInterface.json`

## Компиляция host в выбранные роли

`FO_AGENT_INTERFACE_ROLES` (по умолчанию пуст, см.
[справочник параметров CMake](../../reference/cmake/options.md)) перечисляет роли,
в которые компилируется host, записями `Role[:scopes]`, разделёнными пробелами или
точками с запятой:

```cmake
# Development builds; release and package jobs configure with an empty list
SetOption(FO_AGENT_INTERFACE_ROLES "Client:observe,control Server:observe,operate Mapper")
```

| Правило | Поведение |
| --- | --- |
| Роли | `Client`, `Server`, `Mapper`, `Viewers` и `Baker`. Неизвестная роль, неизвестный scope или роль, указанная дважды, прерывают конфигурацию. |
| Scopes | `observe`, `control`, `develop` и `operate` через запятую. Запись без scopes получает все четыре. `observe` добавляется всегда, потому что он нужен для идентификации, статуса и событий. |
| Зависимости | `Mapper` и `Viewers` построены на клиентской библиотеке, чей agent-код относится к роли `Client`; любая из них без `Client` прерывает конфигурацию. |
| Платформы | Только Windows, Linux и macOS. На остальных конфигурация печатает `Agent interface: disabled on this platform`, и все определения остаются `0`. |
| Пустой список | Определения не устанавливаются, код host не линкуется. |

Конфигурация устанавливает `FO_HAVE_AGENT_INTERFACE`, `FO_HAVE_AGENT_<ROLE>` (`0` или `1`)
и `FO_AGENT_<ROLE>_SCOPES` (битовая маска scopes: observe `1`, control `2`, develop `4`,
operate `8`) для `CLIENT`, `SERVER`, `MAPPER`, `VIEWERS` и `BAKER`. Native-код проверяет
определение роли, а не параметр. `AgentLib` (`Source/Common/AgentHost.*`) линкуется в
клиентскую, серверную и baker-библиотеки только для перечисленных ролей.

Ограничение сборки — гарантия для релиза: роль не регистрирует tool или resource,
чей scope выходит за её скомпилированную маску, а настройки времени выполнения могут
её только сузить. `Mapper` и `Viewers` требуют роли `Client`, чья библиотека несёт host.
Запись `Baker` устанавливает свои определения и линкует библиотеку в пакетные
приложения, см. [Пакетные приложения](#пакетные-приложения).

## Настройка через `Agent.*`

Группа настроек `Agent` входит в наборы настроек клиента и сервера. Главный конфиг
проекта, который перечисляет настройки, должен явно объявить всю группу, иначе config
baker пишет `Uninitialized server setting Agent.<Name>` и
`Uninitialized client setting Agent.<Name>` и завершается ошибкой `Main config baking error`:

```ini
Agent.Enabled = False
Agent.Host = 127.0.0.1
Agent.Port = 0
Agent.PortStride = 1
Agent.EmbeddedIndex = 0
Agent.EndpointDir =
Agent.Tokens =
Agent.Scopes = observe control develop operate
Agent.AuditFile =
Agent.AuditEveryCall = False
Agent.OperateCallsPerMinute = 30
Agent.MaxConnections = 4
Agent.MaxQueuedOperations = 64
Agent.MaxRunningOperations = 32
Agent.MaxEvents = 2048
Agent.ReportFile =
```

| Настройка | Значение |
| --- | --- |
| `Agent.Enabled` | Запускает host, если сборка скомпилировала роль. |
| `Agent.Host` | Адрес привязки. Любой адрес за пределами loopback требует `Agent.Tokens`. |
| `Agent.Port`, `Agent.PortStride` | `0` выбирает свободный порт, о котором сообщает endpoint-файл; фиксированный порт смещается для встроенных клиентов. |
| `Agent.EmbeddedIndex` | Только для чтения. Сервер задаёт его своим встроенным клиентам; в остальных приложениях `0`. |
| `Agent.EndpointDir` | Каталог для `<role>-<pid>.json` (`client-<pid>-<index>.json` у встроенных клиентов) с адресом и идентификацией; пустое значение не пишет файл. |
| `Agent.Tokens` | Токены доступа, см. ниже. Пустое значение допускает loopback-пиров со всем ограничением. |
| `Agent.Scopes` | Ограничение scopes времени выполнения; должно сохранять `observe` и только сужает ограничение сборки. Допускается `all`. |
| `Agent.AuditFile` | Журнал аудируемых вызовов в формате JSON lines, только дозапись. |
| `Agent.AuditEveryCall` | Аудировать каждый вызов tool, а не только вызовы `develop` и `operate`. |
| `Agent.OperateCallsPerMinute` | Сколько вызовов `operate` одна метка токена может начать за минуту, включая пробные запуски; `0` снимает ограничение. |
| `Agent.MaxConnections` | Положительный лимит открытых соединений. Соединение, закрытое пиром, сразу освобождает место; на лимите host до 500 мс ждёт закрывающееся соединение и лишь затем отклоняет новое с `-32002` (`Too many agent connections`). |
| `Agent.MaxQueuedOperations`, `Agent.MaxEvents` | Положительные лимиты host. |
| `Agent.MaxRunningOperations` | Положительный лимит начатых и незавершённых операций, например асинхронных tools скриптов. На лимите новый вызов `MainLoop` или `Worker` завершается ошибкой `-32002` (`Too many running operations`), а tools `Immediate`, такие как `app.status` и `app.log`, остаются доступны. |
| `Agent.ReportFile` | Отчёт о запуске пакетных приложений роли `Baker`; пустое значение ничего не пишет. См. [Пакетные приложения](#пакетные-приложения). |

Относительные пути `Agent.EndpointDir`, `Agent.AuditFile` и `Agent.ReportFile` разрешаются от
`Common.UserWritablePath`. Сгенерированные описания находятся в
[справочнике настроек](../../reference/script-api/settings.md).

## Владение host в каждом приложении

| Приложение | Создаётся | Запускается | Останавливается и освобождается |
| --- | --- | --- | --- |
| Клиент (`ClientEngine`) | До инициализации модулей, чтобы `ClientInitHook` и инициализация модулей регистрировали свои tools | После модулей, непосредственно перед тем, как клиент сообщает о запуске | Освобождается в `ClientEngine::Shutdown` после `OnFinish` и прохода отложенного разрушения |
| Mapper (`MapperEngine`) | В конструкторе `ClientEngine` для mapper, с ролью `Mapper` и её маской scopes | В конце конструктора `MapperEngine` | Вместе с клиентским движком |
| Viewers анимаций, частиц и геометрии | После создания viewer, через `ClientEngine::StartViewerAgentHost`, который также получает цель предпросмотра viewer как источник `frontend.capture`, с ролью `Viewers`; движок создаётся с `ClientAgentRole::Viewer`, поэтому его скрипты не видят host и ничего не регистрируют | Сразу после регистрации tools viewer; host сообщает о готовности с `Viewer is running` | Вместе с клиентским движком; кадр viewer обслуживает вызовы main loop до отрисовки |
| Сервер (`ServerEngine`), в каждом серверном приложении | В конструкторе | В `InitDoneJob`, после возобновления пула воркеров; host сообщает о готовности с `Server is running` | Останавливается в `Shutdown` вместе с сетевыми слушателями, до `OnFinish`; освобождается после `OnFinish`, до разрушения скриптов |
| Клиент, встроенный в процесс сервера | Как клиент, с `Agent.EmbeddedIndex`, заданным сервером | Как клиент | Как клиент |
| Baker | `BatchAppAgent` после загрузки настроек, с ролью `Baker`, только при установленном `Agent.Enabled` | Сразу после регистрации своих tools, до запекания; готовность — `Baking` | В `BatchAppAgent::Finish` после события `baker.finished`, до `exit_app` |

Встроенные tools по host:

| Tools | Host | Scope | Назначение |
| --- | --- | --- | --- |
| `app.info`, `app.status` | Каждый host | `observe` | Идентичность, готовность, очереди и последний номер события. |
| `app.log` | Каждый host | `observe` | До 256 последних строк лога с запуска host; `limit` и минимальный `level` (`info`, `warning`, `error`). |
| `app.settings` | Host каждого приложения движка | `observe` | Текущие значения настроек, все или по `prefix` либо `names`; `Server.DbStorage` и имена, содержащие запись `Common.SecretSettingTokens`, читаются как `***`. |
| `app.quit` | Клиент, mapper и viewers (`control`, кроме встроенных клиентов); сервер (`operate`) | `control`/`operate` | Запрашивает обычное завершение; деструктивный и поддерживает `dryRun`. Роль, чья маска сборки не содержит scope, не получает tool. |
| `frontend.capture` | Клиент, mapper и viewers | `observe` | Последний завершённый кадр цели отрисовки сцены в PNG (во viewers — цель предпросмотра; панели ImGui в снимок не входят), усреднённый до `maxSide` (по умолчанию 1024, `0` сохраняет размер); inline как `dataBase64` до 600 KiB или в относительный `.png` `path` под `Common.UserWritablePath`. Отказывает при null-рендерере (`Render.NullRenderer`, его headless-сервер задаёт своим встроенным клиентам): его цели остаются пустыми. |
| `frontend.window`, `frontend.window_set` | Клиент, mapper и viewers | `observe`, `control` | Размер окна и экрана, позиция, фокус и полноэкранный режим; изменение размера, перемещение, полноэкранный режим или сворачивание. |
| `frontend.input` | Роли клиента, включая встроенные клиенты | `control` | До 64 событий `mouseMove`, `mouseDown`, `mouseUp`, `click`, `wheel`, `keyDown`, `keyUp`, `key` (имя `KeyCode`) и `text`, по порядку переданных в `ClientEngine::ProcessInputEvent`, поэтому они работают в окнах без фокуса и во встроенных клиентах. Ввод во встроенный клиент сначала делает его окно активным, как щелчок игрока по его вкладке; иначе клиент на следующем кадре сбросил бы фокус GUI и удерживаемый ввод. |
| `client.state` | Клиент и mapper | `observe` | Соединение, текущая карта, выбранный криттер и экран. |
| `client.render_scene` | Отдельный клиент с `ClientNetwork.RequireInterthreadTransport` | `develop` | Отрисовать изолированную сцену из запечённых ресурсов без подключения, входа на карту и отрисовки интерфейса. |
| `mapper.maps`, `mapper.open`, `mapper.select`, `mapper.place`, `mapper.delete`, `mapper.save`, `mapper.export` | Mapper | `observe`, `control` (`save`, `export`: `develop`) | Загруженные карты и выделение (`includeFiles` перечисляет все объявленные карты); показать или загрузить карту по имени; задать, расширить, сузить или снять выделение по id; поставить предмет, криттера или тайл из proto; удалить по id или выделение; сохранить показанную карту, при необходимости под новым именем; выгрузить текст показанной карты, нормализованный так же, как при сохранении, в относительный `path` с расширением файла карт под `Common.UserWritablePath`, не меняя файл карты, её имя и признак несохранённых изменений. |
| `viewer.state`, `viewer.select` | Viewers анимаций, частиц и геометрии | `observe`, `control` | Выбор и параметры отображения viewer; выбрать криттера и анимацию, ресурс частиц или картинку либо proto с индексом направления карты (`dir`, меньше числа направлений карты) и индексом угла; состояние viewer геометрии сообщает направление в градусах. |
| `server.status`, `server.players`, `server.maps`, `server.entity` | Сервер | `observe` | См. ниже. |
| `baker.status`, `baker.cancel` | Baker | `observe`, `control` | Состояние запуска (`running`, `succeeded`, `failed`, `cancelled`), этап, порядок запекания, готовые пакеты и файл отчёта; отмена останавливает запекание с ошибкой на ближайшей границе этапа или порядка запекания, разрушительна и поддерживает `dryRun`. |

Для `client.render_scene` запустите отдельный клиент с полноценным рендерером,
собственным закрытым каталогом `Common.UserWritablePath` и без автоматического
входа. Инструмент отклоняет вызов, если клиент подключается или уже подключён,
если загружен мир или включён нулевой рендерер. Он принимает номер кадра
`frame` (0–999999) и объект `scene`. Главный цикл отрисовывает сцену, записывает
`scene-<frame>.png` в каталог для записи и возвращает `frame`, `width`, `height`
и `path`. Используйте новый номер
для каждого кадра. До завершения вызова клиент уничтожает временное представление.

- В `proto` передайте имя запечённой карты, в `center` пару координат гекса,
  в `zoom` масштаб от 600 до 5000 в тысячных долях. В `removed` перечислите
  идентификаторы удалённых статических предметов. Клиент загружает оставшуюся
  статику и скрывает крыши и элементы редактора.
- В необязательном объекте `lighting` передайте массивы `map` и `global`.
  В каждом укажите красную, зелёную и синюю составляющие (0–255), затем
  световую ёмкость (0–100), как для `MapView::SetDayColors`.
- Передайте массивы видимых предметов `items` и персонажей `critters`. В каждой
  записи укажите имя прототипа `proto`, пару координат `hex`, пару смещений
  в пикселях `offset` и угол направления `dir` в целых градусах от 0 до 359. Для предметов добавьте
  логический признак `static` и имя изображения `pic`. Для спрайтового листа
  необязательное поле `phase` задаёт позицию в анимации выбранного направления
  в тысячных долях (0–999). Другие типы спрайтов это поле не принимают.
- Для персонажей добавьте `model`, логический признак `player`, высоту `elevation`,
  масштаб `scale` в тысячных (ноль для стандартного масштаба), скорость в координатах
  модели `speed` (отрицательную при движении назад) и фазу анимации `phase` в
  тысячных долях цикла (0–999). Штатный обработчик анимации выбирает позу и может
  зафиксировать собственную фазу. Пустое имя изображения или модели оставляет
  значение прототипа. Для замены подходят только ресурсы запечённых прототипов.
- У движущегося игрока оставьте направление взгляда в `dir`. Направление движения
  можно задать отдельно в `moveDir` (целое число градусов от 0 до 359). Для этого
  укажите `player` со значением true и ненулевую скорость `speed`, опустите
  `animation`. У трёхмерных моделей с независимым поворотом корпуса и поддержкой
  движения назад отрицательная скорость разворачивает корпус на 180° относительно
  направления движения. Остальные модели сохраняют обычную ориентацию. Если у
  любого персонажа задано `moveDir`, проверьте наличие `sampledMoveDir: true` в
  ответе. Это подтверждает поддержку поля даже для модели без независимого поворота.
- Чтобы показать разовое действие в фазе `phase`, передайте в необязательном
  объекте `animation` существа номер `CritterStateAnim` в поле `state` (при нуле
  стойку выбирает проект) и ненулевой номер `CritterActionAnim` в поле `action`.
  Действие имеет приоритет над позой движения. Неизвестный номер перечисления
  прерывает вызов с ошибкой.
- Проект может назначить `ClientEngine::ApplySceneAppearance` при инициализации
  клиента. До добавления существа во временное представление обработчик получает
  отдельную копию свойств после применения `traits` и список слотов экипировки
  с найденными прототипами. Используйте только публичные свойства внешности.
  При несовместимых данных выбросьте `SceneAppearanceException`. Операция
  завершится ошибкой, а клиент продолжит работу.
  Необязательный массив `visualLayers` содержит ровно
  `MODEL_LAYERS_COUNT` целых чисел от 0 до 65535. Необязательная строка
  `visualStyle` содержит от 1 до 128 байт. При отсутствии поля обработчик получает
  пустой вектор или строку. Сверяйте сочетания и названия стилей с данными
  проекта. Без обработчика инструмент отклоняет любое из этих полей. При их
  использовании требуйте `sampledAppearance: true` в ответе.
- Для седока добавьте объект `mount` ровно с двумя целочисленными полями,
  например `{"row":0,"seat":2}`. Укажите в `row` индекс носителя в итоговом
  массиве `critters` после фильтрации, начиная с нуля. Порядок участников
  произвольный. В `seat` укажите номер места от 0 до 255, уникальный для
  этого носителя. Сам носитель не может быть седоком. Для седока задайте
  `speed` равным нулю и опустите `moveDir`. Явно заданная `animation` позволяет
  показать фазу действия и после посадки.
- Оба участника должны иметь трёхмерные модели. Для носителя используйте модель
  его прототипа. Закрепление седока и скрытие спрайта выполняет инструмент.
  Значения `traits` должны согласовываться с `player`. Клиент с поддержкой 3D
  отклоняет одиночный признак `IsAttached` даже в сцене без заявленных посадок.
- Зарегистрируйте `ClientEngine::ApplySceneMount`. Для каждого участника
  обработчик получает прототип, отдельную копию свойств после выбора внешности,
  необязательный номер места седока и список занятых мест. У носителя
  необязательное значение отсутствует. Верните по имени кости для каждого
  занятого места в порядке возрастания номеров из списка. Каждому имени должны
  соответствовать место и кость модели носителя. У каждого места должен быть
  свой сустав. Для седока обработчик получает номер его места, в том числе
  нулевой, и пустой список. Задайте свойства посадки по правилам проекта
  и верните пустой вектор. Сверяйте роли, прототипы и рассадку с данными
  проекта. При отсутствии поддержки или неверном креплении вызов завершается
  ошибкой.
- После отрисовки перед записью PNG клиент проверяет связи, дочерние модели
  и кости мест. Каждый успешный ответ содержит целое число закреплённых
  седоков `sampledMounts`. Если седоков нет, оно равно нулю. Старые клиенты
  могут пропустить указание о посадке. При запросе посадок принимайте изображение
  только при точном совпадении числа с количеством переданных седоков. Счётчик
  не выявляет пропущенных при запросе седоков и не подтверждает попадание
  участника в поле зрения камеры.
- Массив экипировки `equipment` содержит пары `slot` и `proto`. В объекте `traits`
  сопоставьте имена свойств с целыми значениями. Допустимы публично синхронизируемые
  или неизменяемые общие свойства перечислимого и логического типа.
  Для перечислений укажите число от 0 до 65535, для логических свойств — 0 или 1.
  Передавайте только данные, разрешённые для показа. Вызовы с правами разработчика
  попадают в журнал. Исключите данные аккаунтов и скрытую часть инвентаря.

Mapper и viewers дают редактирование через свои смысловые tools вместо
`frontend.input`, потому что их панели ImGui читают ввод платформы напрямую.

Три серверных tools сущностей выполняются в задаче агента, сами берут покрытие
каждой сущности и пропускают сущности, уничтоженные после снимка реестра.
`server.players` и `server.maps` принимают необязательный `limit` (по умолчанию 200,
не больше 5000) и сообщают `total` и `truncated`. `server.players` не возвращает
сетевых адресов. `server.entity {id}` возвращает тип, имя, proto и нестандартные
текстовые свойства одной сущности; значения свойств, в имени которых есть запись
`Common.SecretSettingTokens`, заменяются на `***`; неизвестная или уничтоженная
сущность завершает операцию ошибкой. Между остановкой и освобождением
серверный host не принимает вызовы, но обработчики `OnFinish` ещё могут публиковать
в него resources и события.

`server.status` возвращает `sessionState`, `simulationPaused`, `stats` (обновляются раз в
секунду, `null` до первой точки синхронизации) и `recentScriptOverruns`. В каждой точке
синхронизации сервер забирает превышения бюджета скриптов, записанные его бэкендами,
и, если host есть, публикует событие `server.script_overrun` с `entry`, `count`,
`maxExecutionMs`, `maxLockWaitMs` и `uptimeMs`. Лог сообщает о тех же превышениях
независимо, сводя повторы в одну строку за окно
(см. [Managed C#](../scripting/managed-csharp.md)). `recentScriptOverruns` хранит последние
16 таких объектов, от старых к новым.

Если `Agent.Enabled` установлен, а сборка не содержит роли, клиент и mapper выбрасывают
`AgentInterfaceException` при запуске
(`Agent.Enabled is set, but this build does not compile the agent interface into the client role`
или `... into the mapper role`), потому что иначе агент ждал бы endpoint, который
никогда не появится. Сервер пишет в лог
`Agent.Enabled is set, but this build does not compile the agent interface into the server role`
и продолжает работу, потому что настройка может относиться к host его встроенных клиентов.
Viewers анимаций, частиц и геометрии выбрасывают `AgentInterfaceException` (`Agent.Enabled is set, but this build does not compile the agent interface into the viewers role`),
если установлен `Agent.Enabled`, а сборка не содержит роли `Viewers`.

## Пакетные приложения

Baker, ASCompiler и ManagedScriptBaker относятся к роли `Baker`. Каждое создаёт
`BatchAppAgent` после `InitApp` и вызывает `BatchAppAgent::Finish` перед каждым
`exit_app`, потому что `exit_app` не запускает деструкторы:

- При заданном `Agent.ReportFile` приложение пишет отчёт о запуске в формате JSON lines:
  заголовок `report` с идентичностью приложения, строки `event` в форме событий host и
  одну строку `result` с `success`, `status` (`succeeded`, `failed` или `cancelled`),
  счётчиками диагностик и `summary` (`application`, `failure`, `bakeOutput`, а у Baker —
  путь `bakingReport` его подробного отчёта о запекании). Каждая строка сбрасывается на
  диск при записи; отчёт без строки `result` принадлежит запуску, который ещё идёт, или
  процессу, завершившемуся аварийно.
- Строки лога вида `file(line[,column]): error|warning [code]: text`, которые печатают
  компиляторы скриптов и компилятор C#, становятся событиями `diagnostic`, каждая
  отдельная диагностика — один раз; остальные предупреждения и ошибки становятся
  событиями `app.log`.
- Нативный запекатель, в том числе проектный, созданный в `SetupBakersHook`, сообщает
  собственную находку через `BakingContext::ReportDiagnostic(file, line, severity, code, text)`
  (`BaseBaker::ReportDiagnostic` в классе запекателя). Метод пишет строку этого вида в лог
  с уровнем `warning` или `error`, поэтому она становится событием `diagnostic` и входит
  в счётчики результата, и добавляет к отчёту о запекании счётчик запекателя
  `Diagnostics.Warnings` или `Diagnostics.Errors`. `line`, равный `0`, обозначает весь файл,
  `code` может быть пустым; файл или текст с переводом строки, отрицательная строка или
  код с пробелами или двоеточиями выбрасывают исключение. Сообщённая ошибка не
  останавливает запекание: запекатель по-прежнему выбрасывает исключение, если не может
  создать свой результат.
- Baker с `Agent.Enabled` также поднимает живой host с `baker.status`, `baker.cancel`,
  `app.log` и `app.settings`, публикует `baker.progress` на каждом этапе (`prepare`,
  `bake` для каждого порядка, `validate`, `finalize`) и `baker.finished` в конце.
  `MasterBaker::SetProgressCallback` сообщает этапы и примерно каждые 100 мс опрашивает
  владельца, пока асинхронные пакеты запекаются, поэтому вызовы главного цикла продолжают
  исполняться; отменённое запекание падает до записи `Resources.build-hash`, поэтому
  следующее запекание повторяет работу.
- Компиляторы скриптов только пишут отчёт. ManagedScriptBaker, чья компиляция занимает
  минуты, записывает туда свои этапы как `baker.progress` через
  `BatchAppAgent::ReportProgress`: `metadata` и `scripts` для каждого пакета, затем
  `compile Server`, `compile Client` и `compile Mapper` для каждой пересобираемой цели.
  Запекатель называет такой долгий шаг через `BakingContext::ReportStep(step)`; контекст
  передаёт его функции `Step` из `BakingContextOptions`, а без неё пропускает.
- Сборка без роли `Baker` выбрасывает `AgentInterfaceException`, если задан
  `Agent.ReportFile`, а в Baker — и если установлен `Agent.Enabled`.

Шлюз читает отчёт инструментом `fo_report`, а его роль запуска `baker` запускает Baker
с включённым host; см. [MCP-шлюз агентов](agent-mcp.md). Тестовые прогоны
`<ProjectDevName>_UnitTests` пишут машиночитаемый отчёт JSON-репортёром Catch2
(`--reporter JSON::out=<file>`) вместо отчёта о запуске.

## Контексты выполнения

Каждый tool объявляет, где выполняется его обработчик:

| Execution | Выполняется | Для чего |
| --- | --- | --- |
| `Immediate` | В потоке соединения | Только потокобезопасное чтение состояния, которым владеет host или которое опубликовано. |
| `MainLoop` | В потоке владельца внутри `AgentHost::DispatchMainLoop` | Всё, что касается состояния движка или скриптов. Здесь выполняется каждый скриптовый tool. |
| `Worker` | В рабочем потоке host | Долгая native-работа, не касающаяся состояния движка. |

На клиенте `ClientEngine::MainLoop` вызывает `DispatchMainLoop` раз в кадр перед
`OnLoop`, между вызовами скриптов; mapper делает то же в
`MapperEngine::MapperMainLoop` после прохода отложенного разрушения. На сервере вызовы main loop выполняются в задаче пула
воркеров типа `WorkerJobType::Agent`. `AgentHost::SetMainLoopWakeup` будит эту задачу,
когда в очередь попадает вызов или запись аудита, поэтому опрос не нужен; задача
выполняется внутри контекста синхронизации пула, как другие серверные задачи, и пул её
никогда не удерживает, поэтому агенты продолжают работать, пока симуляция на паузе.
Главный воркер сервера не используется, потому что он ведёт handshake синхронизации,
которого ждали бы вызовы main loop.

<a id="register-tools-natively"></a>

## Native-регистрация tools

Native-расширение получает host через `ClientEngine::GetAgentHost()` или
`ServerEngine::GetAgentHost()`; они существуют только при определении роли `1` и
возвращают null, пока host выключен. Регистрируйте из `ClientInitHook` или
`ServerInitHook` (см. [hooks native-расширений](../../reference/native-extension/hooks.md)):

```cpp
#include "Common.h"

#include "Client.h"

FO_BEGIN_NAMESPACE

///@ EngineHook
FO_SCRIPT_API void ClientInitHook(ptr<ClientEngine> client);

void ClientInitHook(ptr<ClientEngine> client)
{
#if FO_HAVE_AGENT_CLIENT
    nptr<AgentHost> host {client->GetAgentHost()};

    if (host) {
        AgentToolDesc desc {};
        desc.Name = "project.connected";
        desc.Title = "Connection state";
        desc.Description = "Whether this client is connected to its server";
        desc.Group = "project";
        desc.Scope = AgentScope::Observe;
        desc.Execution = AgentExecution::MainLoop;
        desc.ReadOnly = true;
        desc.Idempotent = true;

        host->RegisterTool(std::move(desc), [client](const AgentCall&) -> optional<AgentToolResult> {
            return AgentToolResult {.Success = true, .ResultJson = client->IsConnected() ? "true" : "false", .Error = {}};
        });
    }
#else
    ignore_unused(client);
#endif
}

FO_END_NAMESPACE
```

| Метод `AgentHost` | Контракт |
| --- | --- |
| `RegisterTool(desc, handler)` | Корректное имя, ровно один scope в пределах ограничения сборки, схема входа — объект (пустая принимает любой объект). Повторное имя выбрасывает исключение. Обработчик, вернувший пустой результат, оставляет операцию выполняющейся. Tools остаются зарегистрированными до освобождения host. |
| `RegisterResource(desc)` | Объявляет URI, читаемый через `resources/read`; `PublishResource(uri, json)` заменяет его содержимое. |
| `PushEvent(topic, dataJson)` | Добавляет в журнал одно событие с JSON-данными. |
| `ReportProgress(operationId, progress, message)` | Обновляет выполняющуюся операцию. |
| `CompleteOperation(operationId, result)` | Завершает выполняющуюся операцию ровно один раз; повторное завершение выбрасывает исключение. |
| `CancelOperation(operationId, message)` | Завершает выполняющуюся операцию как `cancelled` с сообщением в качестве ошибки. Так может завершиться только операция, которую peer попросил отменить; без такого запроса метод выбрасывает исключение, а обработчик, бросивший работу сам, завершает операцию ошибкой. |
| `IsCancelRequested(operationId)`, `GetCallInfoJson(operationId)` | Позволяют долгому обработчику остановиться раньше и прочитать обслуживаемый вызов. |
| `SetReady(ready, detail)` | Сообщается через `app.status` и события `app.lifecycle`. |
| `SetAuditHandler(handler)`, `SetCallPolicy(policy)`, `SetMainLoopWakeup(wakeup)` | Только до `Start`; после него каждый выбрасывает исключение. Обработчик аудита получает каждую запись аудита в потоке владельца. Политика вызовов выполняется в потоке соединения для каждого проверенного вызова и возвращает пустую строку, чтобы допустить его, или причину отказа, см. [Токены и аудит](#токены-и-аудит). |

Регистрация выбрасывает `AgentInterfaceException` с проблемным именем. Каждый
обработчик должен захватывать только состояние, которое живёт не меньше host.

<a id="register-tools-from-scripts"></a>

## Регистрация tools из скриптов

Роли клиента и сервера экспортируют одинаковые методы. Серверные варианты принимают
`ptr<ServerEngine> server` вместо `ptr<ClientEngine> client`:

```cpp
bool Client_Game_AgentAvailable(ptr<ClientEngine> client); // ///@ ExportMethod GlobalGetter: Game.AgentAvailable
void Client_Game_AgentRegisterTool(ptr<ClientEngine> client, string_view name, string_view descriptorJson, ScriptFunc<void, uint64_t, string> handler);
void Client_Game_AgentRegisterResource(ptr<ClientEngine> client, string_view uri, string_view descriptorJson);
void Client_Game_AgentPublishResource(ptr<ClientEngine> client, string_view uri, string_view json);
void Client_Game_AgentPushEvent(ptr<ClientEngine> client, string_view topic, string_view dataJson);
void Client_Game_AgentReportProgress(ptr<ClientEngine> client, uint64_t operationId, float32_t progress, string_view message);
void Client_Game_AgentCompleteOperation(ptr<ClientEngine> client, uint64_t operationId, string_view resultJson);
void Client_Game_AgentFailOperation(ptr<ClientEngine> client, uint64_t operationId, string_view error);
void Client_Game_AgentCancelOperation(ptr<ClientEngine> client, uint64_t operationId, string_view message);
bool Client_Game_AgentIsCancelRequested(ptr<ClientEngine> client, uint64_t operationId);
string Client_Game_AgentGetCallInfo(ptr<ClientEngine> client, uint64_t operationId);
void Client_Game_AgentSetReady(ptr<ClientEngine> client, bool ready, string_view detail);
string Client_Game_AgentGetStatus(ptr<ClientEngine> client);
```

- `Game.AgentAvailable` равно `true`, только если роль скомпилирована и host существует;
  AngelScript читает этот глобальный getter как `AgentAvailable`. Каждый другой метод выбрасывает `AgentInterfaceException`: с
  `Agent interface is not compiled into the client role of this build` (или `server`),
  если роли нет, и с
  `Agent host is not enabled in this application (Agent.Enabled) or is already released by client shutdown`
  (или `server shutdown`), если нет host.
- Скриптовые tools всегда выполняются как `MainLoop`. Дескриптор — JSON-объект с ключами
  `title`, `description`, `group`, `inputSchema`, `scope`, `readOnly`, `destructive`,
  `idempotent` и `supportsDryRun`; дескрипторы resources принимают `name`,
  `description` и `scope`. Неизвестные ключи выбрасывают исключение.
- Обработчик получает id операции и проверенный объект аргументов как JSON-текст и
  должен завершить операцию через `Game.AgentCompleteOperation` или
  `Game.AgentFailOperation` в том же вызове или позже. Обработчик, выбросивший
  исключение, завершает операцию ошибкой `Script tool handler failed`.
- Обработчик, который увидел `Game.AgentIsCancelRequested` и остановился из-за этого,
  завершает операцию через `Game.AgentCancelOperation`, и peer видит `cancelled`. Для
  операции без запроса отмены метод выбрасывает исключение, поэтому ошибка никогда не
  выдаётся за отмену.
- `Game.AgentGetCallInfo` возвращает `operationId`, `tool`, `arguments`, `actor`,
  `reason`, `token` (метку) и `dryRun`.
- Сервер сообщает о готовности сам при запуске. Клиентские скрипты вызывают
  `Game.AgentSetReady`, когда выполнены их собственные условия.

```angelscript
#if SERVER

[[ModuleInit]]
void InitAgentTools()
{
    if (!AgentAvailable) {
        return;
    }

    Game.AgentRegisterTool("project.ping", "{\"title\":\"Project ping\",\"scope\":\"observe\",\"readOnly\":true,\"idempotent\":true}", OnAgentPing);
}

void OnAgentPing(uint64 operationId, string argumentsJson)
{
    Game.AgentCompleteOperation(operationId, "{\"pong\":true}");
}

#endif
```

## Объявление tools атрибутами в Managed C#

Статический метод managed-сборки роли становится tool через `[AgentTool]`. Роль —
это сборка, в которую компилируется метод, поэтому её выбирают `#if CLIENT`,
`#if MAPPER` или `#if SERVER`; объявление вне этих блоков становится tool каждой роли,
у которой запущен host. `Initializator.Initialize` проверяет каждое объявление до запуска
инициализаторов модулей, в том числе в сборках без host, и регистрирует tools после
них, если `Game.AgentAvailable` равно `true`.

```csharp
#if SERVER

public static class ProjectAgentTools
{
    [AgentTool("project.online", Title = "Online players", Group = "project", ReadOnly = true, Idempotent = true)]
    internal static int Online() => Game.GetOnlinePlayers().Count;

    [AgentTool("project.log", AgentToolScope.Develop, Group = "project")]
    internal static void Log([AgentToolArg("Line written to the server log")] string text) => Game.Log(text);

    [AgentTool("project.disconnect_all", AgentToolScope.Operate, Destructive = true, SupportsDryRun = true)]
    internal static int DisconnectAll(AgentToolCall call)
    {
        List<Player> players = Game.GetOnlinePlayers();

        if (!call.DryRun) {
            foreach (Player player in players) {
                player.Disconnect();
            }
        }

        return players.Count;
    }
}

#endif
```

- `AgentToolAttribute(name, scope)` задаёт scope, по умолчанию `Observe`, и поля
  дескриптора `Title`, `Description`, `Group`, `ReadOnly`, `Destructive`,
  `Idempotent` и `SupportsDryRun`.
- Параметры образуют схему входа: `bool`, `string`, перечисления (их имена),
  `float`/`double` и целые типы, диапазон которых становится `minimum`/`maximum`;
  64-битные диапазоны ограничены `2^53 - 1`. Параметр со значением по умолчанию
  необязателен, прочие аргументы отклоняются. `[AgentToolArg(description)]` добавляет
  описание и может сузить `Minimum`/`Maximum` внутри диапазона типа.
- Параметр типа `AgentToolCall` получает вызов вместо аргумента: `OperationId`,
  `Reason`, `TokenLabel`, `DryRun`, `ActorJson`, `IsCancelRequested`,
  `ReportProgress`, `CancellationToken`, `ThrowIfCancelRequested` и `WaitUntilAsync`.
- `AgentToolCall.CreateDetached(dryRun, reason)` создаёт вызов, за которым нет операции
  host, поэтому игровой тест или tool, составленный из других tools, запускает метод
  tool в процессе, в том числе там, где host не работает. `RequestCancel()` просит его
  остановиться, как это делает запрос отмены от собеседника, и сразу сигналит его
  `CancellationToken`; принимает его только отсоединённый вызов. Его `ReportProgress`
  лишь записывает `Progress` и `ProgressMessage`, которые хранит каждый вызов, а
  `IsDetached` различает эти два вида.
- Возвращаемое значение сериализуется через `System.Text.Json` с именами членов в
  camelCase, как во всём протоколе; `void` даёт `null`.
  `Task` или `Task<T>` держит операцию выполняющейся до своего завершения, а каждый
  уступающий `await` продолжается на одном из следующих кадров движка.
- `AgentToolException` завершает операцию ошибкой с её сообщением как ожидаемый
  исход. `OperationCanceledException` после запроса отмены завершает её как
  `cancelled`. Любое другое исключение, в том числе выброшенное при сериализации
  результата, тоже завершает её своим сообщением и один раз попадает в отчёт об ошибках
  скриптов — и в синхронном, и в асинхронном пути.
- `CancellationToken` срабатывает на первом кадре, который видит запрос отмены, поэтому
  `await task.WaitAsync(call.CancellationToken)` останавливает вместе с ним ожидание
  события движка. `ThrowIfCancelRequested()` проверяет запрос сразу.
- `WaitUntilAsync(condition, timeoutMs, progressMessage)` проверяет условие сразу, а затем
  раз в кадр — одинаково на клиенте, в mapper и на сервере. Он выбрасывает
  `OperationCanceledException` при запросе отмены и `AgentToolException`
  (`Timed out after <timeoutMs> ms[: <progressMessage>]`) по истечении времени, а пока ждёт,
  сообщает сообщение прогресса не чаще раза в секунду. Внутри синхронного обратного
  вызова скрипта он работать не может.
- Состояние игры может измениться во время любого `await`: tool заново читает свои цели
  после каждого `await` и завершается `AgentToolException`, если цель исчезла или
  изменилась, вместо того чтобы действовать с устаревшей или уничтоженной сущностью.
- Объявления у экземплярных, обобщённых методов и с параметрами по ссылке, другие
  типы параметров, `ValueTask`, границы вне диапазона типа и повторные имена
  останавливают инициализацию с `InvalidOperationException`, называющим метод.

## Встроенные клиенты

Серверное приложение, запускающее клиенты в своём процессе, даёт каждому из них
`Agent.EmbeddedIndex`, начиная с единицы, до `ClientStartupSettingsHook`. С фиксированным
`Agent.Port` клиент `N` слушает `Agent.Port + N * Agent.PortStride`; сервер сохраняет
`Agent.Port`. С `Agent.Port = 0` каждый host берёт свободный порт и пишет собственный
endpoint-файл. Это назначение принадлежит движку, поэтому startup hook проекта не
вычисляет порты агентов.

## Токены и аудит

- Запись `Agent.Tokens` имеет вид `label:scope,scope:secret`. Секрет — последнее поле
  и может содержать двоеточия; ошибки называют только метку. Храните секреты в
  `$TARGET_ENV{NAME}` или `$TARGET_FILE{path}`, которые разрешаются только на целевом
  хосте (см. [Безопасность и секреты](../release/security-and-secrets.md)).
- Сессия получает пересечение scopes токена с `Agent.Scopes`, ограничением сборки и
  запрошенными scopes.
- Вызовы `develop` и `operate` всегда аудируются до выполнения; с
  `Agent.AuditEveryCall` аудируется каждый вызов. Записи попадают в лог, `Agent.AuditFile`,
  тему событий `app.audit` и native-обработчик аудита. Аргументы, чьи ключи совпадают с
  `Common.SecretSettingTokens`, маскируются.
- Если файл аудита записать не удалось, вызов завершается ошибкой `-32005`
  (`Audit record could not be written; call cancelled`) и не выполняется.
- Нативная политика вызовов, установленная через `AgentHost::SetCallPolicy` до `Start`,
  видит каждый вызов после проверки его аргументов по схеме вместе с дескриптором tool
  и может отклонить его с причиной: вызов завершается ошибкой `-32003`
  (`Call denied by policy: <reason>`) и не выполняется. Политика работает в потоке
  соединения, поэтому читает только состояние, которое синхронизирует сама. Исключение
  из политики закрывает соединение, и вызов не выполняется. Серверный проект
  устанавливает политику из `ServerInitHook` через `ServerEngine::GetAgentHost`.
- Каждая метка токена может начать `Agent.OperateCallsPerMinute` вызовов `operate` за
  минуту; следующий вызов завершается ошибкой `-32006`
  (`Operate rate limit of <n> calls per minute reached`). Вызовы без токена делят
  пустую метку. Вызов, отклонённый затем с `-32005` или `-32002`, не выполнялся и
  возвращает своё место.
- Отклонённый вызов, который аудировался бы, оставляет запись `denied` с ошибкой вместо
  записи `call`.

## Host вне поставляемых клиентов

Настраивайте релизные, store- и package-сборки значением `FO_AGENT_INTERFACE_ROLES`
без `Client` или пустым значением. Одного `Agent.Enabled` недостаточно: транспорт
останется в бинарнике. Сервер может сохранить свою роль с узким ограничением вроде
`Server:observe,operate`, токенами и `Agent.AuditEveryCall = True`.

Каждый бинарник, который линкует host, несёт маркер сборки
`FONLINE-AGENT-INTERFACE roles=<Role>=<mask>+...;` с настроенными ролями и их масками
scope (observe `1`, control `2`, develop `4`, operate `8`); host также сообщает его как
`buildMarker` в своей идентичности. `BuildTools/agent_release_guard.py` проверяет оба
конца релизного задания:

```bash
# Before the build: the configuration may carry at most these roles
python BuildTools/agent_release_guard.py config --cmake-cache Build/Release/CMakeCache.txt --allow none
python BuildTools/agent_release_guard.py config --cmake-cache Build/Server/CMakeCache.txt --allow "Server:observe,operate"

# After packaging: no host in a shipping client, exactly the declared roles on the server
python BuildTools/agent_release_guard.py binaries Packages/Client --expect none
python BuildTools/agent_release_guard.py binaries Packages/Server --expect "Server:observe,operate"
```

`binaries` просматривает исполняемые файлы и разделяемые библиотеки (`.exe`, `.dll`, `.so`,
`.dylib`, `.wasm` и ELF- или Mach-O-файлы без расширения) под каждым путём. С
`--expect none` он также падает на тексте протокола `fonline-agent/1` без маркера. Пути,
под которыми нет ни одного бинарника, тоже не проходят проверку: опечатка в каталоге пакета
не даёт ложного успеха. Код
выхода `0` — проверка пройдена, `1` — найдены проблемы, `2` — неверный вызов; `--json`
печатает результат.

Бейк и бинарник согласуются при запуске: host отвергает каждый tool, который скрипт
объявляет выше маски сборки, поэтому бейк с tools `develop` срывает запуск сервера,
собранного с `Server:observe,operate`. Бинарник без host принимает любой бейк, потому что
без host объявления никому не видны; держите исходники tools вне поставочных бейков
профилем запекания проекта.

## Контрольный список проверки

- Конфигурации разработки перечисляют нужные роли; конфигурации поставляемых клиентов
  не содержат `Client`, а их сборки сообщают `Game.AgentAvailable == false`.
- Каждый главный конфиг, перечисляющий настройки, объявляет группу `Agent`.
- Tools проекта используют самый узкий scope, проверяют аргументы через схему входа,
  действуют через обычные игровые пути и завершают каждую начатую операцию.
- Host не на loopback имеет токены, секреты которых берутся из target-директив.
- Модульные тесты движка в `Source/Tests/Test_AgentHost.cpp` проходят, тесты AngelScript
  в `Source/Tests/Test_AngelScriptAgentTools.cpp` проходят там, где собран этот бэкенд, и
  `python BuildTools/agent_client.py --endpoint-dir <dir> call app.status` достигает
  каждой включённой роли работающей сборки.
