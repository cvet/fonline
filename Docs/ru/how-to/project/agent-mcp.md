---
layout: default
title: Подключение ИИ-клиентов через MCP gateway агентов
locale: ru
document_id: project-agent-mcp
permalink: /Docs/ru/how-to/project/agent-mcp.html
---

# Подключение ИИ-клиентов через MCP gateway агентов
<!-- docs-translation: {"document_id":"project-agent-mcp","locale":"ru","source_path":"Docs/en/how-to/project/agent-mcp.md","source_sha256":"a760edd6c445bd43c70376a603b9bd56384243bf4610f80d56d5cc14dc6e37d6"} -->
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
| MCP stdio | Одно сообщение JSON-RPC 2.0 на строку: `initialize`, `ping`, `tools/*`, `resources/*`, `prompts/*`; `notifications/tools/list_changed` и `notifications/resources/list_changed` при изменении каталогов |
| Tools приложений | Один MCP tool на каждый tool приложения, сгенерированный из `tools/list` с его input schema, scope и аннотациями |
| Tools gateway | Endpoints и готовность, общие вызовы и операции, события, resources, запуски |
| Сессия | Реестр endpoints, выбор, курсор событий для каждого endpoint, обнаружение перезапуска, кэш каталогов |
| Процессы | Профиль запуска, поиск бинарников, параметры `Agent.*`, независимые владельцы процессов, хвосты журналов |
| Проектный модуль | Составные tools, проверка готовности, профили, рецепты запуска, промпты, инструкции |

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

## Tools приложений

После регистрации host gateway выводит по одному MCP tool на каждое различное
имя tool приложения. `sample.move` становится `fo_sample_move`; его input schema
имеет вид `{arguments, endpointId, reason, waitMs, dryRun}`, где `arguments` —
input schema приложения, `reason` обязателен для tools с `operate`, а `dryRun`
появляется, только если tool его поддерживает. Аннотации переносят
`readOnlyHint`, `destructiveHint` и `idempotentHint` из дескриптора. Результат —
операция вместе с её `endpointId`; неудачная или отменённая операция
устанавливает `isError`.

Если tool предлагают несколько hosts, gateway вызывает endpoint из `endpointId`,
иначе выбранный endpoint, если он предлагает tool, иначе единственный endpoint,
который его предлагает, а в остальных случаях сообщает о неоднозначности. Клиент
получает `notifications/tools/list_changed`, когда подключение, запуск,
обнаружение или перезапуск меняют сгенерированный набор.

`fo_call` вызывает любой tool приложения по его собственному имени, включая
tools, которые профиль или проект скрывает из списка.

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

- `wait_operation` ждёт до `timeoutMs` и сообщает `timedOut`.
- `next_events` ждёт через long polling с `waitMs`, сообщает `historyReset`, если
  host перезапустился (изменился его `instanceId`), и `eventsDropped`, если журнал
  вытеснил события, которые курсор ещё не прочитал.
- `wait_ready` опрашивает, пока проверка готовности не пройдёт для каждого
  запрошенного endpoint, запущенный процесс не завершится или не истечёт
  `timeoutMs`; каждый endpoint сообщает свои невыполненные условия в `missing`.
- `report {path}` читает отчёт о запуске, который пакетное приложение записало в
  `Agent.ReportFile` внутри корня проекта: идентичность приложения, `complete` (записана
  ли строка `result`), `result`, `diagnostics`, число событий по темам и `limit` новейших
  событий (по умолчанию 200), при необходимости только из `topics`.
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
| `add_tool(name, handler, ...)` или `@registry.tool(...)` | Составной или локальный tool в группе `project`, если `group=` не указывает другую |
| `map_app_tool(app_name, mcp_name)`, `hide_app_tool(app_name)` | Переименовать или скрыть сгенерированный tool приложения; скрытый остаётся доступным через `call` |
| `add_profile(name, description=, groups=, scopes=, app_tools=, app_groups=)` | Профиль проекта, выбираемый через `--profile` |
| `set_readiness(check=None, fields=(), resource=None)` | Проверка готовности: `check(context, endpoint, arguments)` возвращает невыполненные условия, либо поля `fields` должны быть истинными в `resource` или по умолчанию в `status` |
| `add_launch_recipe(name, description=, arguments=)`, `set_launch_profile(profile)` | Именованные аргументы запуска, поверх которых применяются аргументы вызова, и профиль запуска |
| `add_resource`, `add_prompt`, `set_instructions`, `set_actor` | MCP resources, промпты, инструкции `initialize` и поля инициатора |

Обработчик получает `ToolContext`: `endpoint`, `request`, `call` (возвращает
операцию), `call_result` (ждёт и завершает tool ошибкой, если операция не
выполнена успешно), `read_resource`, `events` и `orchestrator` для запусков.
Вызывайте `InvalidArguments` для ошибок вызывающего и `ToolFailure` для tool,
который выполнился неудачно; ошибки host автоматически становятся ошибками tool.
Input schemas используют проверяемое подмножество JSON Schema; схема с
неподдерживаемым ключевым словом отклоняется при регистрации.

Каждый вызов объявляет инициатора: `{"via": "agent_mcp", "client": <MCP client name>}`
вместе с полями из `set_actor` и `--actor-json`. Hosts записывают его в журнал
аудита.

## Сценарные прогоны

`agent_mcp.runner` управляет gateway из тестового скрипта и атомарно записывает
отчёты:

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
5. Gateway и проектные модули отсутствуют в выпускных пакетах.
