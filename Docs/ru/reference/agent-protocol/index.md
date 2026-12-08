---
title: Сгенерированный справочник Agent Protocol
document_id: generated-agent-protocol-index
locale: ru
generated: true
---

<!-- docs-translation: {"document_id":"generated-agent-protocol-index","locale":"ru","source_path":"Docs/en/reference/agent-protocol/index.md","source_sha256":"2f340d0a9e4fa22d918c63527d0f91ca06ad60caa75016631f7d4f0612ce915b"} -->

# Сгенерированный справочник Agent Protocol

> Сгенерированный справочник. Не редактируйте его напрямую. Измените `BuildTools/AgentProtocol.json`, затем запустите `python BuildTools/docs_agent_protocol.py --write`.

[Обзор](index.md) | [Wire-контракт](wire.md) | [Методы](methods.md) | [Scopes и события](scopes-events.md) | [Безопасность](security.md) | [Интеграция и проверка](integration-validation.md) | [Канонический JSON](../../../generated/agent-protocol.json) | [Руководство](../../how-to/agent-protocol.md)

Этот справочник определяет FOnline Agent Protocol, который agent host движка предоставляет инструментам разработки и эксплуатации. Проекты регистрируют поверх него собственные tools, resources и events; их имена не входят в этот контракт.

## Состояние контракта

| Поле | Значение |
| --- | --- |
| Стабильность | <code>experimental</code> |
| Политика поддержки | Протокол имеет версию fonline-agent/1, но остаётся экспериментальным; имена tools, resources и событий, которые регистрирует проект, принадлежат этому проекту и не входят в контракт. |
| Версия протокола | <code>fonline-agent/1</code> |
| Маркер JSON-RPC | <code>2.0</code> |
| Адрес по умолчанию | <code>127.0.0.1</code> |
| Максимальная строка | <code>1048576</code> |
| Ожидание вызова | <code>10000 / 60000 ms</code> |
| Страница событий | <code>100 / 500</code> |
| Элементы | 63 |
| Манифест-источник | [BuildTools/AgentProtocol.json](https://github.com/cvet/fonline/blob/master/BuildTools/AgentProtocol.json) |
| Digest контракта | <code>227eae40494f4ffdfa6a71ca65ef0258a75cb5261a0e352d8e3af68c83f12f1f</code> |

| Справочник | Назначение |
| --- | --- |
| [Wire-контракт](wire.md) | Framing, конверты, ошибки соединения и коды ошибок. |
| [Методы](methods.md) | Методы протокола и структуры, которыми они обмениваются. |
| [Scopes и события](scopes-events.md) | Scopes разрешений, статусы операций и темы событий. |
| [Безопасность](security.md) | Включение в сборку, loopback, tokens, scopes и аудит. |
| [Интеграция и проверка](integration-validation.md) | Роли приложений, скрипты, gateway и исполняемые свидетельства. |

## Граница

Включено:

- UTF-8 JSON-RPC 2.0 с разделением строк поверх потока байтов TCP
- рукопожатие initialize, авторизация по token и выдача scopes
- обнаружение tools, вызовы tools и жизненный цикл операций
- публикуемые resources и журнал событий
- endpoint files, ограничения scopes сборки и runtime, журнал аудита
- эталонный клиент, образец host и контракт MCP gateway

Исключено:

- agent host в роли, которую не перечисляет FO_AGENT_INTERFACE_ROLES
- имена tools проекта, схемы аргументов, документы resources и темы событий
- политики игры, промпты моделей и настройка MCP-клиентов
- обход server authority, TLS, доступ из интернета без tokens и обнаружение сервисов сверх endpoint files
