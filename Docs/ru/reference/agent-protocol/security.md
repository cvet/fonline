---
title: Граница безопасности Agent Protocol
document_id: generated-agent-protocol-security
locale: ru
generated: true
---

<!-- docs-translation: {"document_id":"generated-agent-protocol-security","locale":"ru","source_path":"Docs/en/reference/agent-protocol/security.md","source_sha256":"0ec7fb60e643fcd4d0640198837af982a909a28f9b601b51e68623aca749e4fe"} -->

# Граница безопасности Agent Protocol

> Сгенерированный справочник. Не редактируйте его напрямую. Измените `BuildTools/AgentProtocol.json`, затем запустите `python BuildTools/docs_agent_protocol.py --write`.

[Обзор](index.md) | [Wire-контракт](wire.md) | [Методы](methods.md) | [Scopes и события](scopes-events.md) | [Безопасность](security.md) | [Интеграция и проверка](integration-validation.md) | [Канонический JSON](../../../generated/agent-protocol.json) | [Руководство](../../how-to/agent-protocol.md)

## Правила безопасности

| Стабильный ID | Правило | Требование | Обоснование | Источник |
| --- | --- | --- | --- | --- |
| <a id="entry-agent-protocol-security-build-opt-in-2c1356ccec"></a><code>agent-protocol.security.build-opt-in</code> | Включение в сборку по ролям | Host компилируется только в роли, перечисленные в FO_AGENT_INTERFACE_ROLES, каждая с ограничением указанными scopes; выпускаемые клиенты не включают Client. | Поверхность, которая не скомпилирована, нельзя включить конфигурацией. | [Source/Common/AgentHost.h](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.h) |
| <a id="entry-agent-protocol-security-disabled-by-default-2bee8e0ea1"></a><code>agent-protocol.security.disabled-by-default</code> | Выключен по умолчанию | Скомпилированный host запускается, только если Agent.Enabled равен true. | Включение канала — явное решение того, кто настраивает экземпляр. | [Source/Common/Settings.inc](https://github.com/cvet/fonline/blob/master/Source/Common/Settings.inc) |
| <a id="entry-agent-protocol-security-loopback-981296cfe0"></a><code>agent-protocol.security.loopback</code> | Loopback без tokens | Без Agent.Tokens host привязывается только к loopback-адресу и выдаёт каждому клиенту всё runtime-ограничение; адрес вне loopback требует tokens. | Неаутентифицированный канал никогда не покидает машину. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
| <a id="entry-agent-protocol-security-tokens-52b5a59518"></a><code>agent-protocol.security.tokens</code> | Tokens с метками | Записи Agent.Tokens имеют вид label:scopes:secret; секрет берётся из $TARGET_ENV или $TARGET_FILE, каждый token сравнивается за постоянное время, а записи аудита называют только метку. | Секреты не попадают в конфигурации, журналы, endpoint files и записи аудита. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
| <a id="entry-agent-protocol-security-scope-intersection-16ce1cffea"></a><code>agent-protocol.security.scope-intersection</code> | Пересечение scopes | Сессия получает scopes token, пересечённые с Agent.Scopes, ограничением сборки для роли и scopes, запрошенными в initialize. | Каждый уровень может только сузить, но не расширить то, что разрешено клиенту. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
| <a id="entry-agent-protocol-security-audit-fa019fb945"></a><code>agent-protocol.security.audit</code> | Аудит до выполнения | Вызовы develop и operate, а при Agent.AuditEveryCall и все вызовы, записываются с инициатором, причиной, меткой token и замаскированными аргументами до выполнения, а затем с результатом. | Подотчётности нужна запись, даже если действие обрушит приложение. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp), [Source/Common/Settings.inc](https://github.com/cvet/fonline/blob/master/Source/Common/Settings.inc) |
| <a id="entry-agent-protocol-security-endpoint-files-fcfa2968af"></a><code>agent-protocol.security.endpoint-files</code> | Endpoint files без секретов | Endpoint files описывают только идентичность и адрес; клиенты берут tokens из окружения, а не из файлов или аргументов командной строки. | Обнаружение не должно распространять учётные данные. | [BuildTools/agent_client.py](https://github.com/cvet/fonline/blob/master/BuildTools/agent_client.py) |
| <a id="entry-agent-protocol-security-remote-gateway-1204356935"></a><code>agent-protocol.security.remote-gateway</code> | Удалённо только эксплуатация | Эталонный клиент и gateway отказываются работать с hosts вне loopback без явного флага разрешения и token, а gateway запрашивает у них только observe и operate. | Удалённый доступ служит эксплуатации, а не управлению боевыми экземплярами в целях разработки. | [BuildTools/agent_client.py](https://github.com/cvet/fonline/blob/master/BuildTools/agent_client.py), [BuildTools/agent_mcp/session.py](https://github.com/cvet/fonline/blob/master/BuildTools/agent_mcp/session.py) |
