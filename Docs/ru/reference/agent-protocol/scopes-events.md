---
title: Scopes, операции и события Agent Protocol
document_id: generated-agent-protocol-scopes-events
locale: ru
generated: true
---

<!-- docs-translation: {"document_id":"generated-agent-protocol-scopes-events","locale":"ru","source_path":"Docs/en/reference/agent-protocol/scopes-events.md","source_sha256":"bd11b8b17e5d816a6e8c43dba097a1f09648089013ee4b3ea137a02957f62907"} -->

# Scopes, операции и события Agent Protocol

> Сгенерированный справочник. Не редактируйте его напрямую. Измените `BuildTools/AgentProtocol.json`, затем запустите `python BuildTools/docs_agent_protocol.py --write`.

[Обзор](index.md) | [Wire-контракт](wire.md) | [Методы](methods.md) | [Scopes и события](scopes-events.md) | [Безопасность](security.md) | [Интеграция и проверка](integration-validation.md) | [Канонический JSON](../../../generated/agent-protocol.json) | [Руководство](../../how-to/agent-protocol.md)

## Scopes

| Стабильный ID | Scope | Разрешает | Обоснование | Источник |
| --- | --- | --- | --- | --- |
| <a id="entry-agent-protocol-scope-observe-320deecae8"></a><code>agent-protocol.scope.observe</code> | <code>observe</code> | Tools только для чтения, resources и события; этот scope сохраняется в любой выдаче. | Наблюдение — минимальное полезное и самое безопасное разрешение. | [Source/Common/AgentHost.h](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.h) |
| <a id="entry-agent-protocol-scope-control-0c66d56bd1"></a><code>agent-protocol.scope.control</code> | <code>control</code> | Tools, которые действуют внутри приложения так, как действовал бы его пользователь, например перемещают персонажа или нажимают элемент управления. | Управление игрой отделено от изменения того, как она работает. | [Source/Common/AgentHost.h](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.h) |
| <a id="entry-agent-protocol-scope-develop-7deebe0a5f"></a><code>agent-protocol.scope.develop</code> | <code>develop</code> | Инструменты разработки сверх возможностей игрока, например создание контента или просмотр внутреннего состояния; вызовы аудируются. | Возможности разработчика не попадают в выпускаемые сборки и права эксплуатации. | [Source/Common/AgentHost.h](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.h) |
| <a id="entry-agent-protocol-scope-operate-9873a75e10"></a><code>agent-protocol.scope.operate</code> | <code>operate</code> | Tools эксплуатации, которые меняют работающий сервис, например обслуживание или остановку; вызовам нужна причина, и они аудируются. | Действия эксплуатации должны быть атрибутируемыми и обоснованными. | [Source/Common/AgentHost.h](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.h), [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |

## Жизненный цикл операции

Каждый принятый вызов становится операцией с одним из статусов `queued`, `running`, `completed`, `failed`, `cancelled`. Статус `cancelled` получает только операция из очереди; выполняющаяся видит `cancelRequested` и завершается сама, обычно как `failed`. Принятие вызова никогда не означает успех.

## Темы событий

| Стабильный ID | Тема | Контракт | Обоснование | Источник |
| --- | --- | --- | --- | --- |
| <a id="entry-agent-protocol-event-app-lifecycle-c750d9de0b"></a><code>agent-protocol.event.app-lifecycle</code> | <code>app.lifecycle</code> | Публикуется при запуске host и при каждой установке готовности приложением, с состоянием started, ready или notReady. | Ожидание готовности может следовать за событиями вместо опроса. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
| <a id="entry-agent-protocol-event-app-log-f44a4279fa"></a><code>agent-protocol.event.app-log</code> | <code>app.log</code> | Несёт предупреждения и ошибки приложения из журнала движка вместе с их классификацией. | Агенты видят сбои, не читая файлы журналов. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
| <a id="entry-agent-protocol-event-app-audit-9831330705"></a><code>agent-protocol.event.app-audit</code> | <code>app.audit</code> | Несёт записи аудита вызовов и их результатов; видят её только сессии с develop или operate. | Содержимое аудита остаётся у тех, кто отвечает за аудируемые действия. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
| <a id="entry-agent-protocol-event-operation-progress-4c04f1e5e6"></a><code>agent-protocol.event.operation-progress</code> | <code>operation.progress</code> | Публикуется, когда выполняющаяся операция сообщает прогресс. | Клиенты следят за долгими вызовами, не опрашивая каждую операцию. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
| <a id="entry-agent-protocol-event-operation-completed-f57d5cbd3a"></a><code>agent-protocol.event.operation-completed</code> | <code>operation.completed</code> | Публикуется один раз, когда операция достигает completed, failed или cancelled. | Ожидающий клиент узнаёт результат из потока событий. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
