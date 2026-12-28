---
layout: default
title: Agent Protocol
document_id: agent-protocol-guide
locale: ru
permalink: /Docs/ru/how-to/agent-protocol.html
---

# Agent Protocol
<!-- docs-translation: {"document_id":"agent-protocol-guide","locale":"ru","source_path":"Docs/en/how-to/agent-protocol.md","source_sha256":"c4d084dbf2aaf0bb51a024a2b1a0d91601bed4733fbecd1471a07e4e6e6a7e58"} -->
FOnline Agent Protocol позволяет инструментам разработки, автоматизированному QA,
ИИ-агентам и средствам эксплуатации наблюдать за работающим приложением и
управлять им. Каждая роль приложения, включённая сборкой, несёт принадлежащий
движку agent host; проекты добавляют в него собственные tools, resources и events
из скриптов. Эта страница описывает границу и порядок работы. Точный машинный
контракт — [сгенерированный справочник Agent Protocol](../reference/agent-protocol/index.md),
запускаемый пример — [Examples/AgentSample](../../../Examples/AgentSample/README.ru.md),
а ИИ-клиенты подключаются через [MCP gateway](project/agent-mcp.md).

Контракт **экспериментальный**, его версия — `fonline-agent/1`. Закрепляйте
ревизию Engine и считайте каждый включённый host поверхностью, чувствительной
к безопасности.

## За что отвечает Engine

Движку принадлежат:

- agent host в `Source/Common/AgentHost.*`: NDJSON JSON-RPC 2.0 поверх TCP,
  рукопожатие `initialize`, tokens и scopes, проверка по input schema,
  операции, resources, журнал событий, endpoint files и журнал аудита;
- параметр сборки `FO_AGENT_INTERFACE_ROLES`, который компилирует host в выбранные
  роли с ограничением scopes для каждой, и параметры `Agent.*`, которые включают
  и настраивают его во время работы;
- встроенные tools: `app.info`, `app.status` и `app.log` в каждом host;
  `app.settings` с замаскированными секретами и, если позволяет маска сборки,
  деструктивный `app.quit` с `dryRun` в host каждого приложения;
  `frontend.capture`, `frontend.window` и `frontend.window_set` у клиента,
  mapper и viewers; `client.state` у клиентов и mapper; `frontend.input` у
  клиентов и `client.render_scene` у изолированных самостоятельных клиентов
  с правами `develop` и включённым `ClientNetwork.RequireInterthreadTransport`.
  Для редактирования карт mapper предоставляет `mapper.*`.
  В viewers доступны `viewer.state` и `viewer.select`. На сервере `server.status` возвращает
  `sessionState`, `simulationPaused` и `stats` (текущие и пиковые соединения,
  число сущностей, пропускную способность заданий, нагрузку на базу данных и CPU),
  которые обновляются раз в секунду. `server.players`, `server.maps` и
  `server.entity` читают игроков, карты и свойства одной сущности в задаче агента,
  без сетевых адресов и с замаскированными значениями свойств, похожих на секреты;
- script-методы `Game.Agent*` ролей клиента и сервера;
- эталонный клиент на стандартной библиотеке `BuildTools/agent_client.py`, образец
  host, MCP gateway `BuildTools/agent_mcp`, сгенерированный контракт и их тесты.

## За что отвечает проект

Проекту принадлежат:

- выбор ролей, в которые компилируется host, и их scopes, а также решение, несут
  ли его выпускаемые клиенты (не должны);
- имена tools, дескрипторы, input schemas и обработчики; URI resources и их
  JSON-документы; темы событий сверх встроенных;
- момент готовности приложения: сервер сообщает готовность сам, а скрипты клиента
  вызывают `Game.AgentSetReady`, когда выполнены их собственные условия;
- политика информации: tool или resource не должен раскрывать больше, чем
  позволяет его scope, а управляющие tools действуют через обычные авторитетные
  игровые пути;
- проектные модули gateway, рецепты запуска, промпты и сценарии плейтестов.

## Включение host

1. Скомпилируйте host. Перечислите роли и их ограничения scopes в
   `FO_AGENT_INTERFACE_ROLES`, например `Client:observe,control Server:observe,operate`.
   Роль, которой нет в списке, не несёт ни транспорта, ни реестра, ни tools роли.
2. Включите его во время работы через `Agent.Enabled = True`. Без tokens host
   привязывается к `Agent.Host` (по умолчанию loopback) и принимает только
   локальных клиентов.
3. Выберите способ обнаружения. `Agent.Port = 0` выбирает свободный порт; задайте
   `Agent.EndpointDir`, чтобы host записал `<role>-<pid>.json` со своим адресом и
   идентичностью. Встроенные клиенты сервера записывают `client-<pid>-<index>.json`;
   при фиксированном порте каждый слушает `Agent.Port + index * Agent.PortStride`.
4. Для всего, что выходит за loopback, добавьте записи `Agent.Tokens` вида
   `label:scope,scope:secret` и храните секрет в `$TARGET_ENV{NAME}` или
   `$TARGET_FILE{path}`. Сузьте runtime-ограничение через `Agent.Scopes` и на
   боевых серверах аудируйте каждый вызов через `Agent.AuditEveryCall`.
5. Регистрируйте tools проекта из скриптов через `Game.AgentRegisterTool` и
   публикуйте состояние через `Game.AgentPublishResource`. [Руководство по agent host](project/agent-host.md)
   описывает script API, контексты выполнения и нативную регистрацию.

Проверьте работающий host из корня Engine:

```powershell
python BuildTools\agent_client.py --endpoint-dir <Agent.EndpointDir> info
python BuildTools\agent_client.py --endpoint-dir <Agent.EndpointDir> call app.status
```

## Wire-протокол

Каждый запрос и ответ — один JSON-объект в UTF-8, за которым следует LF, размером
не более 1 MiB. Первым запросом в соединении должен быть `initialize`:

```json
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"fonline-agent/1","scopes":["observe"]}}
```

Результат содержит идентичность приложения (роль, имя, `instanceId`, pid, индекс
встроенного клиента, версии, ограничения scopes), выданные scopes, метку token и
лимиты. Token передаётся в `params.token`; эталонный клиент читает его из
`FONLINE_AGENT_TOKEN` и никогда не принимает в командной строке. Ошибки, не
относящиеся к запросу, например ошибка разбора или `Too many agent connections`,
несут id null.

| Метод | Назначение |
|-------|------------|
| `ping`, `status` | Живость, готовность, очереди и номер новейшего события |
| `tools/list`, `tools/call` | Найти tools, доступные сессии, и вызвать один из них |
| `operations/get`, `operations/cancel` | Следить за вызовом, ждать его или отменить |
| `resources/list`, `resources/read` | Читать опубликованные JSON-документы; `resources/read` с `afterSeq` и `waitMs` ждёт более новую версию |
| `events/read` | Читать журнал событий после курсора с фильтрами тем и long polling |

Точные параметры, результаты и структуры приведены в сгенерированном
[справочнике методов](../reference/agent-protocol/methods.md), коды ошибок — в
[wire-справочнике](../reference/agent-protocol/wire.md).

## Операции и события

`tools/call` проверяет аргументы по input schema tool, записывает аудит, если он
требуется, ставит вызов в очередь и ждёт результата до `waitMs` (по умолчанию
10 секунд, не более 60). Результат всегда является операцией:

```json
{"operationId":7,"tool":"sample.count","status":"running","success":false,"progress":0.4,"message":"Counted 20 of 50","cancelRequested":false}
```

Tool объявляет, где он выполняется: `immediate` в потоке соединения для
потокобезопасного чтения, `mainLoop` в потоке-владельце между кадрами клиента
или внутри worker-задания сервера, `worker` в worker-потоке host для долгой
нативной работы. Долгий вызов продолжается после возврата `tools/call`; следите
за ним через `operations/get` с `waitMs` или ждите событий `operation.completed`.
`operations/cancel` сразу завершает вызов в очереди и устанавливает
`cancelRequested` выполняющемуся, обработчик которого затем завершается сам.
Принятие вызова никогда не означает успех.

`events/read` возвращает события после `afterSeq` по возрастанию. Темы совпадают
точно или как префикс с точкой, поэтому `operation` совпадает с
`operation.progress`. Журнал хранит новейшие `Agent.MaxEvents` событий; `oldestSeq`
сообщает читателю, что он пропустил, а изменившийся `instanceId` означает
перезапуск приложения, после которого курсоры начинаются заново.

## Граница безопасности

- Роль, которой нет в `FO_AGENT_INTERFACE_ROLES`, не имеет host; не включайте
  `Client` в выпускаемые клиенты.
- Host запускается только с `Agent.Enabled`, а без tokens отказывается от любого
  адреса привязки вне loopback.
- Каждая сессия получает scopes token, пересечённые с `Agent.Scopes`,
  ограничением сборки для роли и запрошенными scopes. `observe` читает, `control`
  действует как пользователь, `develop` выходит за возможности игрока, а `operate`
  меняет работающий сервис.
- Вызовы `develop` и `operate` аудируются до выполнения с объявленным
  инициатором, причиной, меткой token и аргументами, в которых значения ключей,
  похожих на секреты, замаскированы. Вызовы `operate` обязаны нести причину, и
  каждая метка token может начать не больше `Agent.OperateCallsPerMinute` таких
  вызовов за минуту (дальше — `-32006`). События `app.audit` видят только сессии
  с `develop` и `operate`.
- Приложение может установить нативную политику вызовов, которая отклоняет вызовы
  с причиной (`-32003`) до аудита и выполнения; отклонённый аудируемый вызов
  оставляет запись `denied`.
- Endpoint files и записи аудита никогда не содержат секреты tokens. Не
  помещайте секреты в конфигурации, командные строки, журналы, снимки экрана и
  отчёты.
- У транспорта нет TLS. Подключайтесь к удалённому серверу через
  аутентифицированный туннель; эталонный клиент и gateway отказываются работать
  с удалёнными hosts без явного флага разрешения и token, а gateway запрашивает у
  них только `observe` и `operate`.

## Проверка

Запустите независимую от проекта проверку из корня Engine:

```powershell
python Examples\AgentSample\run_smoke.py
python BuildTools\tests\test_agent_protocol.py
python -m pytest BuildTools\tests\test_agent_mcp.py
python BuildTools\tests\test_docs_agent_protocol.py
python BuildTools\docs_agent_protocol.py --check
```

Модульные тесты движка в `Source/Tests/Test_AgentHost.cpp` проверяют нативный
host. Интеграция проекта дополнительно проверяет собственные tools на настоящем
приложении: соберите каждую роль, которая включает или исключает host, вызовите
каждый tool проекта обычным путём и убедитесь, что выпускные артефакты клиентов
не содержат host.

## Сопровождение

`BuildTools/AgentProtocol.json` — канонический структурированный контракт.
Обновляйте его в том же изменении, что и любое поведение wire-уровня, методов,
scopes, структур, событий, безопасности, интеграции или проверки; его outputs
должны совпадать с `BuildTools/agent_client.py` и константами нативного host.
Затем запустите:

```powershell
python BuildTools\docs_agent_protocol.py --write
python BuildTools\docs_helper_cli.py --write
python BuildTools\docs_contract_diff.py --baseline-git-ref origin/master --allow-missing-baseline --write --enforce
python BuildTools\docs_public_api.py --write
```

Удаление или ограничение публичного в baseline элемента требует записи в
`Docs/contract-change-dispositions.json` по правилам
[управления изменениями сгенерированных контрактов](../contributing/contract-change-management.md).
Словари tools проектов относятся к документации и тестам проектов, пока не
меняется сам общий протокол.
