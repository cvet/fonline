---
layout: default
title: Подключение ИИ-клиентов через MCP gateway агентов
locale: ru
document_id: project-agent-mcp
permalink: /Docs/ru/how-to/project/agent-mcp.html
---

# Подключение ИИ-клиентов через MCP gateway агентов
<!-- docs-translation: {"document_id":"project-agent-mcp","locale":"ru","source_path":"Docs/en/how-to/project/agent-mcp.md","source_sha256":"02138af29a9f20480f0f92585614236ca98407c2951c83ce5860b78d83df248b"} -->
`BuildTools/agent_mcp` — gateway движка для Model Context Protocol. Он общается
с ИИ-клиентом по MCP через stdio, а с hosts работающих приложений — по
[Agent Protocol](../agent-protocol.md) через TCP. Он превращает каждый tool
приложения в типизированный MCP tool, следит за операциями и событиями,
предоставляет опубликованные resources, находит hosts через endpoint files и
запускает приложения с включённым agent host. Проект добавляет составные tools,
проверки готовности, профили и рецепты запуска через проектный модуль.

Gateway — инструмент разработки и эксплуатации. Он никогда не входит в
выпускаемую игру.

## Просмотренные исходники

- `BuildTools/agent_mcp/cli.py`
- `BuildTools/agent_mcp/server.py`
- `BuildTools/agent_mcp/registry.py`
- `BuildTools/agent_mcp/app_tools.py`
- `BuildTools/agent_mcp/core_tools.py`
- `BuildTools/agent_mcp/session.py`
- `BuildTools/agent_mcp/context.py`
- `BuildTools/agent_mcp/control.py`
- `BuildTools/agent_mcp/stdio.py`
- `BuildTools/agent_mcp/launch.py`
- `BuildTools/agent_mcp/process_owner.py`
- `BuildTools/agent_mcp/runner.py`
- `BuildTools/agent_client.py`
- `BuildTools/tests/test_agent_mcp.py`
- `Source/Common/AgentHost.cpp`
- `Source/Common/Settings.inc`
- `Examples/AgentSample/agent_sample.py`

## Что он делает

| Уровень | Содержание |
|---|---|
| MCP stdio | Одно сообщение JSON-RPC 2.0 на строку: `initialize`, `ping`, `tools/*`, `resources/*`, `prompts/*`; `notifications/cancelled` от клиента; `notifications/progress`, `notifications/tools/list_changed` и `notifications/resources/list_changed` клиенту |
| Tools приложений | Один MCP tool на каждый tool приложения, сгенерированный из `tools/list` с его input schema, scope и аннотациями |
| Tools gateway | Endpoints и готовность, общие вызовы и операции, события, resources, запуски |
| Сессия | Реестр endpoints, выбор, курсор событий для каждого endpoint, обнаружение перезапуска, кэш каталогов |
| Процессы | Профиль запуска, поиск бинарников, параметры `Agent.*`, независимые владельцы процессов, команды проекта, хвосты журналов |
| Проектный модуль | Составные tools, проверка готовности, профили, рецепты запуска, промпты, инструкции, наблюдатели вызовов |

Каждый результат — компактный JSON-текст.

## Подключение MCP-клиента

Запустите gateway из корня проекта. `--discover` регистрирует каждый работающий
host, записавший endpoint file в каталог; `--endpoint-file` регистрирует один
host; `--port` регистрирует host по известному адресу. Без них клиент
подключается к hosts или запускает их через tools.

```powershell
$env:FONLINE_AGENT_TOKEN = "<agent token secret>"
py -3 Engine\BuildTools\agent_mcp --project-root . --discover Workspace\agent-endpoints --list-tools
```

```bash
export FONLINE_AGENT_TOKEN='<agent token secret>'
python3 Engine/BuildTools/agent_mcp --project-root . --discover Workspace/agent-endpoints --list-tools
```

`--list-tools` печатает tools активного профиля, включая сгенерированные tools
доступных hosts, и завершается. Без него gateway обслуживает MCP, пока клиент не
закроет stdin. Типичная запись клиента:

```json
{
  "mcpServers": {
    "mygame": {
      "command": "python3",
      "args": [
        "Engine/BuildTools/agent_mcp",
        "--project-root", ".",
        "--project-module", "Tools/Agent/mygame_mcp.py",
        "--launch-profile", "Tools/Agent/launch-profile.json",
        "--tool-prefix", "mygame_"
      ]
    }
  }
}
```

Задавайте переменную с token в окружении, которое наследует клиент, и никогда в
этом файле. Host без tokens принимает loopback-клиентов без него. Чтобы
попробовать gateway без игры, запустите [образец host](../../../../Examples/AgentSample/README.ru.md)
с `--endpoint-dir` и передайте тот же каталог в `--discover`.

### Параметры

| Параметр | Назначение |
|---|---|
| `--host`, `--port` | Зарегистрировать host по адресу `--host:PORT` как endpoint `default` |
| `--endpoint-file FILE` | Зарегистрировать host, описанный endpoint file; можно повторять |
| `--discover DIR` | Зарегистрировать при запуске работающие hosts из `Agent.EndpointDir`; можно повторять |
| `--timeout` | Тайм-аут сокета в секундах, добавляемый к каждому ожиданию на стороне host; по умолчанию `5.0` |
| `--token-env NAME` | Переменная окружения с секретом token; по умолчанию `FONLINE_AGENT_TOKEN`. Ни один параметр не принимает token напрямую |
| `--allow-remote` | Разрешить hosts вне loopback; им также нужен token, и они получают только `observe` и `operate` |
| `--profile NAME` | Профиль tools: `full`, `operations` или профиль проекта; по умолчанию `full` |
| `--groups`, `--scopes` | Переопределить группы tools gateway или запрашиваемые scopes профиля |
| `--tool-prefix TEXT` | Префикс имён tools gateway; по умолчанию `fo_` |
| `--app-tool-prefix TEXT` | Префикс сгенерированных tools приложений; по умолчанию совпадает с префиксом tools |
| `--actor-json JSON` | Объект, добавляемый к инициатору каждого вызова, например имя оператора |
| `--project-root DIR` | Корень для путей запуска, бинарников и журналов |
| `--project-module SPEC`, `--module-path DIR` | Загружаемые проектные модули; можно повторять |
| `--launch-profile FILE` | JSON-профиль запуска; переопределяет профиль из проектного модуля |
| `--endpoint-root DIR` | Родительский каталог для каталогов endpoints каждого запуска; по умолчанию временный |
| `--keep-processes-on-exit` | Оставить запущенные процессы после выхода gateway |
| `--server-name`, `--max-message-bytes` | `serverInfo.name` для MCP (по умолчанию `fonline-agent`) и наибольшая принимаемая строка MCP (по умолчанию 4 MiB) |
| `--list-tools` | Напечатать имена и описания tools в JSON и завершиться |

Код выхода `0` означает, что stdin закончился или пришёл сигнал завершения, и
собственные процессы остановлены, если не задан `--keep-processes-on-exit`. Код
выхода `2` сообщает о неверной конфигурации: неизвестный профиль или scope,
сломанный проектный модуль, повторяющееся имя tool, неверный профиль запуска или
удалённый host без `--allow-remote` либо без token. Неудачный вызов tool никогда
не завершает процесс: неверные аргументы возвращают `-32602`, ошибка host или
недоступный host возвращают результат tool с `isError: true`, а неожиданное
исключение обработчика возвращает `-32603`. Точный текст справки записан в
[справочнике helper CLI](../../reference/helper-cli/commands.md).

## Запросы, ход и отмена

Отдельный поток читает сообщения из stdin, пока выполняются запросы, поэтому
gateway отвечает на `ping` и обрабатывает уведомления во время долгого вызова
tool. Все остальные запросы выполняются в одном потоке-исполнителе, по одному и
в порядке поступления; каждая запись в stdout — одно сообщение целиком.

| Сообщение | Поведение |
|---|---|
| `notifications/cancelled {requestId}` | Запрос в очереди отбрасывается; выполняющийся останавливается и, как требует MCP, не получает ответа. Сгенерированный tool приложения или `call` сначала отменяет свою операцию на host; `launch` останавливает запущенное им дерево; команда проекта завершается вместе со своим деревом; tool проекта видит `context.cancelled`. Отмена `initialize` или неизвестного id игнорируется |
| `params._meta.progressToken` в `tools/call` | Вызов шлёт `notifications/progress {progressToken, progress, total?, message?}`. Пока gateway ждёт операцию, он опрашивает host примерно раз в секунду и передаёт `progress` операции (`total` равен `1.0`) и её `message`; tool проекта сообщает свой ход сам. Значения только растут: значение, не превышающее последнее отправленное, отбрасывается |
| Конец ввода | Gateway доделывает уже полученные запросы, затем останавливает собственные процессы |
| Сигнал завершения | Выполняющийся запрос и запросы в очереди отменяются, затем собственные процессы останавливаются |

Ожидания на стороне gateway — операции, готовности, endpoints запуска, команды
или версии resource — проверяют отмену между опросами; опрос операции и
resource длится не больше секунды. Одиночный long poll на стороне host у
`operation` или `events` (`waitMs` до `60000`) сначала завершается.
`wait_operation` только прекращает своё ожидание: операция принадлежит
запросу, который её запустил.

## Tools приложений

После регистрации host gateway выводит по одному MCP tool на каждое различное
имя tool приложения. `sample.move` становится `fo_sample_move`; его input schema
имеет вид `{arguments, endpointId, reason, waitMs, timeoutMs, dryRun}`, где `arguments` —
input schema приложения, `reason` обязателен для tools с `operate`, а `dryRun`
появляется, только если tool его поддерживает. Аннотации переносят
`readOnlyHint`, `destructiveHint` и `idempotentHint` из дескриптора. Результат —
операция вместе с её `endpointId`; неудачная или отменённая операция
устанавливает `isError`.

Вызов ждёт свою операцию одним из двух способов; передать оба — ошибка
неверных аргументов:

| Аргумент | Ожидание |
|---|---|
| `waitMs` (по умолчанию `10000`, не больше `60000`) | Возвращает операцию в том состоянии, в котором она была к концу ожидания; выполняющаяся сохраняет `status: "running"` |
| `timeoutMs` (не больше `600000`) | Ждёт конечного статуса и передаёт ход. Результат дополняется `timedOut`; по истечении срока он равен `true`, операция всё ещё `running`, и её `operationId` можно продолжить через `wait_operation` или `cancel_operation` |

В обоих случаях отмена запроса MCP отменяет операцию на host.

Если tool предлагают несколько hosts, gateway вызывает endpoint из `endpointId`,
иначе выбранный endpoint, если он предлагает tool, иначе единственный endpoint,
который его предлагает, а в остальных случаях сообщает о неоднозначности. Клиент
получает `notifications/tools/list_changed`, когда подключение, запуск,
обнаружение или перезапуск меняют сгенерированный набор.

`fo_call` вызывает любой tool приложения по его собственному имени, включая
tools, которые профиль или проект скрывает из списка. Он принимает те же `waitMs`
или `timeoutMs`.

## Tools gateway

Имена указаны без префикса. Каждый tool, нацеленный на endpoint, принимает
`endpointId`.

| Группа | Tools |
|---|---|
| `gateway` | `endpoints`, `connect`, `discover`, `info`, `ping`, `status`, `tools`, `wait_ready` |
| `operations` | `call`, `operation`, `wait_operation`, `cancel_operation` |
| `events` | `events` с явным `afterSeq`; `next_events` с курсором endpoint, `reset` и `seekLatest` |
| `resources` | `resources`, `read_resource` |
| `launch` | `launch_options`, `launch`, `processes`, `stop_process`, `logs`, `report` |

- `wait_operation` ждёт до `timeoutMs`, передаёт ход и сообщает `timedOut`.
- `next_events` ждёт через long polling с `waitMs`, сообщает `historyReset`, если
  host перезапустился (изменился его `instanceId`), и `eventsDropped`, если журнал
  вытеснил события, которые курсор ещё не прочитал.
- `wait_ready` опрашивает, пока проверка готовности не пройдёт для каждого
  запрошенного endpoint, запущенный процесс не завершится или не истечёт
  `timeoutMs`; каждый endpoint сообщает свои невыполненные условия в `missing`.
  С `processId` он сначала ждёт в пределах того же `timeoutMs` endpoint, которые
  запуск ещё не опубликовал, поэтому медленный старт (например, предварительное
  запекание ресурсов), переживший ожидание `launch`, тоже доходит до готовности;
  так и не опубликованные endpoint перечисляются в `missingEndpoints`.
- `report {path}` читает отчёт о запуске, который пакетное приложение записало в
  `Agent.ReportFile` внутри корня проекта: идентичность приложения, `complete` (записана
  ли строка `result`), `result`, `diagnostics`, число событий по темам и `limit` новейших
  событий (по умолчанию 200), при необходимости только из `topics`.
- `read_resource` с `afterSeq` возвращается, как только `seq` resource превысит
  его, или через `waitMs` (по умолчанию `0`, не больше `600000`) с `timedOut: true`.
  Ему нужен host, результат `initialize` которого объявляет
  `capabilities.resourceWait`; со старым host, а также для `waitMs` без `afterSeq`
  это ошибка неверных аргументов, а не молчаливое немедленное чтение. `info`
  показывает `capabilities` host.
- `logs {processId}` читает `<binary>.log` из каталога, который использует
  нативный журнал: первый непустой `Common.UserWritablePath` в командной строке
  процесса, иначе его рабочий каталог. Пользовательский каталог, который выбирают
  `*` или маркер `INSTALLED` рядом с бинарником, даёт ошибку; чтобы прочитать
  такой журнал, передайте явный путь. Для команды проекта читается её
  захваченный вывод.
- `stop_process` возвращает для каждого остановленного процесса хвост
  `finalLog`; его ограничивает `logLines` (по умолчанию `50`, `0` его опускает).
- MCP `resources/list` также перечисляет каждый resource приложения как
  `fonline-agent://<endpointId>/<uri>`, доступный для чтения через `resources/read`.

## Профили

Профиль выбирает группы tools gateway, scopes, которые gateway запрашивает в
`initialize`, и при необходимости tools или группы приложений, которые будут
сгенерированы.

| Профиль | Содержание |
|---|---|
| `full` | Все группы gateway и все scopes, которые разрешает token |
| `operations` | Группы `gateway`, `operations`, `events` и `resources` со scopes `observe` и `operate`; без tools запуска |

Используйте `operations` для работающих серверов: `--profile operations --allow-remote --host <server> --port <port>`
с token, метка которого указывает оператора. Удалённые hosts никогда не получают
больше `observe` и `operate`, что бы ни запрашивал профиль.

## Запуск приложений

`launch` запускает роль с включённым agent host и регистрирует endpoints, которые
она публикует. Ему нужен профиль запуска:

```json
{
  "schemaVersion": 1,
  "devName": "MyGame",
  "config": "MyGame.fomain",
  "defaultRole": "server_headless",
  "binarySearchDirs": ["Binaries", "Build"],
  "binaryEnvTemplate": "MYGAME_AGENT_{ROLE}_EXE",
  "roles": {
    "server_headless": {"target": "ServerHeadless", "endpoints": "app-and-embedded-clients", "defaultClientCount": 1},
    "client": {"target": "Client", "endpoints": "app"}
  }
}
```

| Ключ | Значение |
|---|---|
| `devName` | `FO_DEV_NAME` проекта; `target` роли превращается в бинарник `<devName>_<target>` |
| `config`, `defaultSubConfigs` | Файл для `-ApplyConfig` и sub-configs, применяемые до `subConfigs` вызова |
| `roles` | `binary` или `target`, `endpoints` (`none`, `app`, `embedded-clients`, `app-and-embedded-clients`), `defaultClientCount`, фиксированные `settings`. Если ключ не задан, используются стандартные роли `server`, `server_headless`, `client`, `client_headless`, `mapper`, `animation_viewer`, `particle_viewer`, `geometry_viewer` и `baker`; серверные роли ожидают собственный host и встроенных клиентов |
| `binarySearchDirs`, `binaryEnvTemplate` | Где ищется самый новый подходящий бинарник и необязательная переменная, явно указывающая его |
| `nonInteractive` | Устанавливает `Common.NonInteractive` и `Common.FatalOnReportedError`; по умолчанию `true` |

Gateway сам задаёт `Agent.Enabled`, `Agent.Host`, `Agent.Port 0`, новый
`Agent.EndpointDir` для каждого запуска и `Agent.Tokens`. Если token задан,
командная строка содержит `--Agent.Tokens agent-mcp:all:$TARGET_ENV{<token variable>}`,
поэтому секрет попадает в приложение только через окружение. Профили и
`settings` вызова не могут задавать `Agent.Tokens`, `Agent.EndpointDir` и
`Agent.EmbeddedIndex`. Серверная роль устанавливает `Server.AutoStartClientOnServer`
равным `clientCount` и ожидает по одному endpoint на каждого встроенного клиента;
endpoints называются `p<processId>.server` и `p<processId>.client.<index>`. Если
сборка компилирует host только в клиентов, задайте серверным ролям `endpoints`
равным `embedded-clients`.
Запуск выбирает свой первый endpoint для вызовов без `endpointId`;
`selectEndpoint` называет роль приложения, например `client`, и тогда выбирается
её первый endpoint, а `selectFirstEndpoint: false` не выбирает ничего. Рецепт
клиентского сценария задаёт `selectEndpoint`, чтобы хостовые инструменты, которые
есть и у сервера, и у его клиентов, по умолчанию доходили до клиента.

Владение процессами обеспечивает независимый guardian для каждого запуска:
job object с kill-on-close в Windows и child subreaper в Linux. Конец ввода,
сигнал завершения или жёсткое завершение gateway останавливают каждое
собственное дерево процессов. Другие платформы отклоняют такие запуски;
используйте там `--keep-processes-on-exit`.

## Проектные модули

Проектный модуль определяет `register(registry)`:

```python
"""MyGame tools for the Engine agent MCP gateway."""

from agent_mcp.registry import object_schema
from agent_mcp.schemas import endpoint_property


def register(registry):
    registry.set_instructions("Call mygame_wait_ready first, then mygame_walk_to.")
    registry.set_readiness(fields=["inGame"], resource="fo://mygame/state")
    registry.add_launch_recipe("smoke", description="Server with one client", arguments={"role": "server_headless", "subConfigs": ["Smoke"]})
    registry.add_profile("playtest", description="Playing tools", groups=["gateway", "events", "project"], scopes=["observe", "control"])
    registry.hide_app_tool("mygame.debug_teleport")

    @registry.tool(
        "mygame_walk_to",
        description="Walk the chosen critter to a hex and return the published state.",
        input_schema=object_schema({**endpoint_property(), "x": {"type": "integer"}, "y": {"type": "integer"}}, ["x", "y"]),
    )
    def walk_to(context, arguments):
        context.call_result(arguments, "mygame.move", {"x": arguments["x"], "y": arguments["y"]})
        return context.read_resource(arguments, "fo://mygame/state")
```

| Вызов | Действие |
|---|---|
| `add_tool(name, handler, ...)` или `@registry.tool(...)` | Составной или локальный tool в группе `project`, если `group=` не указывает другую; `timeout_ms=` задаёт срок каждого вызова |
| `map_app_tool(app_name, mcp_name)`, `hide_app_tool(app_name)` | Переименовать или скрыть сгенерированный tool приложения; скрытый остаётся доступным через `call` |
| `set_app_tool_namer(namer)` | Называть сгенерированные tools приложений по правилу: `namer(app_name)` возвращает имя MCP или `None` для имени по умолчанию; явные сопоставления и скрытые tools важнее правила, а недопустимое возвращённое имя проваливает каталог |
| `registry.project_root` | Каталог `--project-root`, заданный до вызова `register(registry)` |
| `add_profile(name, description=, groups=, scopes=, app_tools=, app_groups=)` | Профиль проекта, выбираемый через `--profile` |
| `set_readiness(check=None, fields=(), resource=None)` | Проверка готовности: `check(context, endpoint, arguments)` возвращает невыполненные условия, либо поля `fields` должны быть истинными в `resource` или по умолчанию в `status` |
| `add_launch_recipe(name, description=, arguments=)`, `set_launch_profile(profile)` | Именованные аргументы запуска, поверх которых применяются аргументы вызова (`settings` объединяются по ключам, `subConfigs` вызова идут после подконфигов рецепта), и профиль запуска |
| `add_resource`, `add_prompt`, `set_instructions`, `set_actor` | MCP resources, промпты, инструкции `initialize` и поля инициатора |
| `add_call_observer(observer)` | `observer(record)` после каждого `tools/call`, например для журнала сеанса |

Регистрация происходит до того, как gateway начинает обслуживание; после этого
реестр только читается. Вызывайте `InvalidArguments` для ошибок вызывающего и
`ToolFailure` для tool, который выполнился неудачно; ошибки host автоматически
становятся ошибками tool. Input schemas используют проверяемое подмножество JSON
Schema; схема с неподдерживаемым ключевым словом отклоняется при регистрации.

### Контекст tool

Обработчик получает `ToolContext` своего запроса:

| Член | Назначение |
|---|---|
| `endpoint(arguments, tool=)`, `request(arguments, method, params)` | Определить целевой endpoint; отправить запрос протокола как есть |
| `call(arguments, tool, tool_arguments, reason=, dry_run=, wait_ms=, timeout_ms=)` | Запустить tool приложения и вернуть его операцию, ожидая так же, как сгенерированные tools |
| `call_result(arguments, tool, tool_arguments, timeout_ms=60000, cancel_on_timeout=True, forward_progress=True)` | Дождаться результата; любой другой исход — `ToolFailure`. По истечении `timeout_ms` операция отменяется на host, если `cancel_on_timeout` не равен false |
| `start_operation(endpoint, tool, ...)`, `await_operation(endpoint, operation, timeout_ms, forward_progress=, cancel_on_abort=)` | Две половины `call` для tools, которые чередуют её с другой работой |
| `read_resource(arguments, uri)`, `wait_resource(arguments, uri, after_seq, timeout_ms)` | Документ resource; версия новее `after_seq` в виде `{uri, seq, json, timedOut}` |
| `events(arguments, after_seq, ...)`, `next_events(arguments, cursor, topics=, limit=, wait_ms=, reset=, seek_latest=)` | События после явного номера; события после именованного курсора, которым владеет tool |
| `launch(arguments)`, `run_command(command, ...)`, `orchestrator` | Запуск с отменой; запуск команды проекта; таблица запусков и процессов |
| `cancelled`, `cancel_event`, `raise_if_cancelled()`, `sleep(seconds)` | Наблюдение за отменой: флаг, `threading.Event` для ожидания и проверки, которые бросают исключение |
| `deadline`, `remaining_ms(default=)`, `limit_deadline(timeout_ms)` | Срок вызова из `timeout_ms=` или приближенный самим tool, например к его собственному аргументу `timeoutMs` |
| `report_progress(progress, total=None, message=None)` | `notifications/progress`, если клиент запросил ход; возвращает, было ли уведомление отправлено |

Отмена и сроки кооперативны. `raise_if_cancelled` и `sleep` бросают
`CallCancelled` после отмены — на такой запрос gateway не отвечает — и
`DeadlineExceeded` после истечения срока; это `ToolFailure` с полезной нагрузкой
`{"error": "call deadline exceeded", ...}`. Каждый помощник ожидания выше
проверяет и то и другое и сначала отменяет то, чего ждёт: операцию на host или
дерево процессов команды.

`next_events` с именем курсора хранит по одному курсору на endpoint и имя. Он
начинается с самого старого сохранённого события, никогда не сдвигает курсор
gateway у `next_events`, после перезапуска приложения начинается с нуля и
сообщает `historyReset`, а также сообщает `eventsDropped`. `endpoints` выводит
именованные курсоры как `namedCursors`.

### Команды проекта

`run_command(command, cwd=None, env=None, timeout_ms=None, output=None,
background=False, max_output_bytes=None, label="command")` выполняет список
аргументов под тем же независимым владельцем процессов, что и запуски, и
захватывает stdout и stderr в один файл:

- `cwd` и `output` должны оставаться внутри корня проекта; файл вывода по
  умолчанию лежит во временном каталоге gateway, который удаляется при выходе
  gateway. Записи `env` добавляются к окружению gateway.
- Вывод читается как UTF-8. Окружение команды задаёт `PYTHONUTF8=1` и
  `PYTHONIOENCODING=utf-8`, если `env` их не задаёт: иначе дочерний Python в
  Windows пишет перенаправленный вывод в кодовой странице локали. Режим UTF-8
  держит в UTF-8 и каналы его собственных дочерних процессов. Остальные программы
  должны писать UTF-8 сами.
- Выполнение на переднем плане ждёт завершения, `timeout_ms` (по умолчанию
  `600000`) или срока вызова. Истечение `timeout_ms` завершает дерево и
  устанавливает `timedOut`; истечение срока бросает `DeadlineExceeded`, а отмена
  завершает дерево и бросает `CallCancelled`. Результат содержит `returnCode`,
  `timedOut`, `durationMs`, `outputPath` и хвост `output` в UTF-8 не больше
  `max_output_bytes` (по умолчанию 64 KiB).
- Фоновое выполнение сразу возвращает `processId`. Процесс выводится в
  `processes` с `label` в качестве `role` и своим `outputPath`, читается через
  `logs` и останавливается через `stop_process` или вместе с остальными
  собственными деревьями при выходе gateway.

Gateway не предоставляет MCP tool, который выполнял бы произвольные команды:
какую команду выполнить, решает tool проекта.

### Наблюдатели вызовов

Наблюдатель получает `CallRecord`: `request_id`, `tool`, `arguments`, ответ
JSON-RPC `response` (`None` для отменённого запроса), `endpoint_ids`, которые
определил вызов, `started_at` (время Unix), `duration_ms`, `cancelled`,
`annotations` (аннотации MCP известного tool, пустые для неизвестного), `is_error` (ошибка JSON-RPC или результат tool с `isError`), `error` (ошибка
JSON-RPC) и `payload()` — разобранный JSON первого текстового содержимого.
Наблюдатели выполняются после записи ответа; исключение в одном из них
сообщается в stderr и никогда не меняет ответ.

```python
def register(registry):
    journal = []
    registry.add_call_observer(lambda record: journal.append({"tool": record.tool, "error": record.is_error, "ms": record.duration_ms}))

    @registry.tool("mygame_unit_tests", description="Run the unit tests and return their exit code and output tail.", timeout_ms=1800000)
    def unit_tests(context, arguments):
        result = context.run_command([str(context.project_root / "Binaries" / "MyGame_UnitTests")], output="Workspace/agent/unit-tests.log")
        return {"passed": result["returnCode"] == 0, "output": result["output"]}
```

Каждый вызов объявляет инициатора: `{"via": "agent_mcp", "client": <MCP client name>}`
вместе с полями из `set_actor` и `--actor-json`. Hosts записывают его в журнал
аудита.

## Сценарные прогоны

`agent_mcp.runner` управляет gateway из тестового скрипта и атомарно записывает
отчёты. `McpProcess.request` и `call_tool` принимают `progress=callback`: запрос
несёт токен хода, а callback получает параметры каждого подходящего
`notifications/progress`. Когда у запроса истекает срок на стороне клиента,
runner отправляет для него `notifications/cancelled`, и gateway останавливает
вызов. `call_args` принимает `timeout_ms`:

```python
import sys
from pathlib import Path

sys.path.insert(0, str(Path("Engine/BuildTools").resolve()))

from agent_mcp import runner

client = runner.McpProcess(runner.build_gateway_command(["--project-root", ".", "--launch-profile", "Tools/Agent/launch-profile.json"]))

try:
    runner.initialize_client(client, "mygame-smoke")
    launched = runner.call_tool(client, "fo_launch", {"recipe": "smoke"})
    endpoint = launched["endpoints"][1]
    runner.wait_ready(client, endpoint, timeout_ms=240000)
    moved = runner.call_tool(client, "fo_mygame_move", runner.call_args(endpoint, {"x": 10, "y": 12}))
    runner.verify_operation(moved, "move")
    runner.write_json_report(Path("Workspace/mygame-smoke/report.json"), {"status": "passed"})
finally:
    client.close()
```

## Контрольный список проверки

1. `--list-tools` с проектным модулем и профилем завершается с кодом `0`.
2. С образцом host работают сгенерированные tools, `wait_operation`,
   `next_events` и MCP resources; неверный token даёт ошибку tool `Unauthorized`.
3. `launch` каждой роли запускает самую новую сборку, её командная строка
   содержит `$TARGET_ENV{...}` вместо token, а `wait_ready` проходит проверку
   проекта.
4. Закрытие stdin останавливает каждое запущенное дерево; после этого
   `processes` пуст.
5. Во время долгого вызова gateway отвечает на `ping`; `notifications/cancelled`
   останавливает вызов без ответа и отменяет его операцию на host; вызов с токеном
   хода получает растущие `notifications/progress`.
6. Gateway и проектные модули отсутствуют в выпускных пакетах.
