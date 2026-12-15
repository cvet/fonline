---
layout: default
title: Образец Agent Protocol
document_id: agent-sample-readme
locale: ru
permalink: /Examples/AgentSample/README.ru.html
---

# Образец Agent Protocol
<!-- docs-translation: {"document_id":"agent-sample-readme","locale":"ru","source_path":"Examples/AgentSample/README.md","source_sha256":"a79009279842c3b3b44b4344cffc9f9b7dd05ab624e1ee9669c37a0f7ddc3638"} -->
Этот запускаемый пример — host FOnline Agent Protocol на стандартной библиотеке
Python. Он повторяет сообщения, лимиты и семантику операций agent host движка,
поэтому эталонный клиент и MCP gateway можно проверить без сборки и запуска игры.
Это не игра, и FOnline в него не встроен.

Образец доказывает:

- framing JSON-RPC 2.0 с разделением строк и рукопожатие `initialize`;
- tokens с метками, выдачу scopes и сужение запрошенными scopes;
- tools immediate, main-loop и worker с проверкой по input schema;
- прогресс, ожидание и отмену операций;
- публикуемые resources и журнал событий с фильтрами тем и long polling;
- operate tools, которым нужна причина и которые поддерживают `dryRun`, вместе с записями аудита;
- endpoint file, который создаётся при запуске, удаляется при остановке и никогда не содержит token;
- tools, которые gateway `agent_mcp` генерирует из каталога host.

Полный smoke запускается из корня Engine; он стартует образец, проводит его
через `BuildTools/agent_client.py` и gateway и печатает каждую проверку:

```powershell
python Examples\AgentSample\run_smoke.py
python Examples\AgentSample\validate.py
```

Чтобы исследовать host вручную, запустите его с каталогом endpoint files и
обращайтесь к нему через клиент. Без tokens host принимает только loopback-клиентов:

```powershell
python Examples\AgentSample\agent_sample.py --endpoint-dir Workspace\agent-sample
python BuildTools\agent_client.py --endpoint-dir Workspace\agent-sample tools
python BuildTools\agent_client.py --endpoint-dir Workspace\agent-sample call sample.move --arguments '{"x": 7, "y": 9}'
python BuildTools\agent_client.py --endpoint-dir Workspace\agent-sample read fo://sample/state
python BuildTools\agent_client.py --endpoint-dir Workspace\agent-sample events --topic sample
```

Чтобы потребовать token, передайте host имя переменной окружения с одной записью
`Agent.Tokens`, а клиенту — только секрет:

```powershell
$env:SAMPLE_HOST_TOKEN = 'local:all:local-development-token'
$env:FONLINE_AGENT_TOKEN = 'local-development-token'
python Examples\AgentSample\agent_sample.py --endpoint-dir Workspace\agent-sample --token-env SAMPLE_HOST_TOKEN
```

Тот же каталог обслуживает gateway:
`python BuildTools/agent_mcp --discover Workspace/agent-sample`.

Перед адаптацией образца прочитайте [руководство по Agent Protocol](../../Docs/ru/how-to/agent-protocol.md),
а для подключения ИИ-клиента — [руководство по MCP gateway](../../Docs/ru/how-to/project/agent-mcp.md).
Настоящее приложение получает host от движка: укажите его роль в
`FO_AGENT_INTERFACE_ROLES`, включите `Agent.Enabled` и регистрируйте tools проекта
из скриптов, как описано в [руководстве по agent host](../../Docs/ru/how-to/project/agent-host.md).
