---
title: Интеграция и проверка Agent Protocol
document_id: generated-agent-protocol-integration-validation
locale: ru
generated: true
---

<!-- docs-translation: {"document_id":"generated-agent-protocol-integration-validation","locale":"ru","source_path":"Docs/en/reference/agent-protocol/integration-validation.md","source_sha256":"a142cc39fc45e203179923fb11a702cf45100dd03e0518e99a384e3a6edcc105"} -->

# Интеграция и проверка Agent Protocol

> Сгенерированный справочник. Не редактируйте его напрямую. Измените `BuildTools/AgentProtocol.json`, затем запустите `python BuildTools/docs_agent_protocol.py --write`.

[Обзор](index.md) | [Wire-контракт](wire.md) | [Методы](methods.md) | [Scopes и события](scopes-events.md) | [Безопасность](security.md) | [Интеграция и проверка](integration-validation.md) | [Канонический JSON](../../../generated/agent-protocol.json) | [Руководство](../../how-to/agent-protocol.md)

## Правила интеграции

| Стабильный ID | Правило | Требование | Обоснование | Источник |
| --- | --- | --- | --- | --- |
| <a id="entry-agent-protocol-integration-role-tools-5eab960add"></a><code>agent-protocol.integration.role-tools</code> | Встроенные tools | Каждый host предоставляет app.info, app.status и app.log; host каждого приложения добавляет app.settings, который маскирует секретные настройки, и app.quit, если его scope завершения укладывается в маску сборки, — деструктивный, с dryRun; host клиента, mapper и viewers добавляют frontend.capture, frontend.window и frontend.window_set; роли клиента и mapper добавляют client.state, а роль клиента — frontend.input; роль mapper добавляет mapper.maps, mapper.open, mapper.select, mapper.place, mapper.delete и mapper.save; роль viewers добавляет viewer.state и viewer.select; роль сервера добавляет server.status, server.players, server.maps и server.entity, которые никогда не возвращают адреса соединений и маскируют свойства с именами, подходящими под Common.SecretSettingTokens. | Общие инструменты работают ещё до того, как проект что-либо зарегистрирует. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp), [Source/Client/Client-Agent.cpp](https://github.com/cvet/fonline/blob/master/Source/Client/Client-Agent.cpp), [Source/Tools/Mapper-Agent.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/Mapper-Agent.cpp), [Source/Tools/AnimationViewer.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/AnimationViewer.cpp), [Source/Server/Server-Agent.cpp](https://github.com/cvet/fonline/blob/master/Source/Server/Server-Agent.cpp) |
| <a id="entry-agent-protocol-integration-script-api-506b17c842"></a><code>agent-protocol.integration.script-api</code> | Регистрация из скриптов | Скрипты клиента и сервера регистрируют tools и resources, публикуют состояние, отправляют события, сообщают прогресс, завершают операции успешно или с ошибкой и устанавливают готовность через методы Game.Agent*. | Проекты владеют собственным словарём tools без нативного кода. | [Source/Scripting/ClientGlobalScriptMethods.cpp](https://github.com/cvet/fonline/blob/master/Source/Scripting/ClientGlobalScriptMethods.cpp), [Source/Scripting/ServerGlobalScriptMethods.cpp](https://github.com/cvet/fonline/blob/master/Source/Scripting/ServerGlobalScriptMethods.cpp) |
| <a id="entry-agent-protocol-integration-execution-a5af7bf2ce"></a><code>agent-protocol.integration.execution</code> | Контексты выполнения | Immediate tools выполняются в потоке соединения и читают только потокобезопасное состояние, main-loop tools выполняются в потоке-владельце между кадрами клиента или в задании сервера, а worker tools выполняются в worker-потоке host. | Игровое состояние затрагивается только там, где им владеет приложение. | [Source/Common/AgentHost.h](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.h) |
| <a id="entry-agent-protocol-integration-readiness-2dcae0df58"></a><code>agent-protocol.integration.readiness</code> | Готовность приложения | status.ready сообщает то, что приложение установило последним: сервер устанавливает готовность после запуска и снимает её перед остановкой, а скрипты клиента устанавливают её, когда выполнены их собственные условия. | Средства запуска ждут осмысленного состояния, а не только открытого порта. | [Source/Server/Server-Agent.cpp](https://github.com/cvet/fonline/blob/master/Source/Server/Server-Agent.cpp) |
| <a id="entry-agent-protocol-integration-embedded-clients-cc199c5af1"></a><code>agent-protocol.integration.embedded-clients</code> | Host встроенных клиентов | Каждый встроенный клиент сервера запускает собственный host с Agent.EmbeddedIndex, равным его индексу от единицы; фиксированный Agent.Port смещается на индекс, умноженный на Agent.PortStride. | Сервер и клиенты одного процесса остаются адресуемыми по отдельности. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
| <a id="entry-agent-protocol-integration-input-schemas-48f3bcfa36"></a><code>agent-protocol.integration.input-schemas</code> | Проверенные аргументы | Host проверяет аргументы tool по объявленному подмножеству input schema до постановки в очередь, поэтому обработчики получают только корректные аргументы. | Каждый проект получает единообразные ошибки аргументов без собственной проверки. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
| <a id="entry-agent-protocol-integration-gateway-c4c1b198c9"></a><code>agent-protocol.integration.gateway</code> | Gateway для MCP | BuildTools/agent_mcp предоставляет hosts MCP-клиентам: tools, сгенерированные из tools/list, tools операций, событий и resources, обнаружение endpoints и запуски, настроенные через параметры Agent. | ИИ-клиенты используют протокол без проектных адаптеров. | [BuildTools/agent_mcp/cli.py](https://github.com/cvet/fonline/blob/master/BuildTools/agent_mcp/cli.py) |

## Правила проверки

| Стабильный ID | Правило | Требование | Обоснование | Источник |
| --- | --- | --- | --- | --- |
| <a id="entry-agent-protocol-validation-native-tests-2b9bea2124"></a><code>agent-protocol.validation.native-tests</code> | Нативные тесты host | Модульные тесты движка проверяют конфигурацию, рукопожатие, tokens и scopes, проверку аргументов, лимиты и каждый контекст выполнения host. | Host — источник истины для wire-контракта. | [Source/Tests/Test_AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_AgentHost.cpp) |
| <a id="entry-agent-protocol-validation-reference-tests-c08feff9b3"></a><code>agent-protocol.validation.reference-tests</code> | Тесты эталонного клиента и образца | Python-тесты проверяют клиент, обнаружение endpoints и образец host и сравнивают константы протокола и scopes с нативными исходниками. | Python-реализации не могут незаметно разойтись с нативным host. | [BuildTools/tests/test_agent_protocol.py](https://github.com/cvet/fonline/blob/master/BuildTools/tests/test_agent_protocol.py) |
| <a id="entry-agent-protocol-validation-sample-smoke-bbbda177fc"></a><code>agent-protocol.validation.sample-smoke</code> | Smoke образца | Smoke образца запускает образец host, проводит его через клиент и MCP gateway и сообщает каждую пройденную проверку. | Одна команда доказывает работу всей цепочки инструментов. | [Examples/AgentSample/run_smoke.py](https://github.com/cvet/fonline/blob/master/Examples/AgentSample/run_smoke.py) |
| <a id="entry-agent-protocol-validation-gateway-tests-89e09709f1"></a><code>agent-protocol.validation.gateway-tests</code> | Тесты gateway | Тесты gateway проверяют сгенерированные tools, профили, уведомления, обнаружение, запуски и владение процессами на образце host. | Большинство агентов работает через gateway. | [BuildTools/tests/test_agent_mcp.py](https://github.com/cvet/fonline/blob/master/BuildTools/tests/test_agent_mcp.py) |
| <a id="entry-agent-protocol-validation-generated-reference-5aa617fb38"></a><code>agent-protocol.validation.generated-reference</code> | Сгенерированный справочник | Этот справочник генерируется из BuildTools/AgentProtocol.json, outputs которого должны совпадать с константами клиента и нативного host. | Документация ломает сборку, когда перестаёт описывать код. | [BuildTools/docs_agent_protocol.py](https://github.com/cvet/fonline/blob/master/BuildTools/docs_agent_protocol.py) |

## Команды проверки

```powershell
python Examples\AgentSample\run_smoke.py
python BuildTools\tests\test_agent_protocol.py
python -m pytest BuildTools\tests\test_agent_mcp.py
python BuildTools\docs_agent_protocol.py --check
```
