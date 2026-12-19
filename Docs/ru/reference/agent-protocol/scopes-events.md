---
title: Scopes, операции и события Agent Protocol
document_id: generated-agent-protocol-scopes-events
locale: ru
generated: true
---

<!-- docs-translation: {"document_id":"generated-agent-protocol-scopes-events","locale":"ru","source_path":"Docs/en/reference/agent-protocol/scopes-events.md","source_sha256":"fb7f465a125495d173bb249156cb97638f4752c131caccaeea81971fc550e5b4"} -->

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
| <a id="entry-agent-protocol-event-baker-progress-d5af9bbc1b"></a><code>agent-protocol.event.baker-progress</code> | <code>baker.progress</code> | Публикуется Baker при каждой смене этапа и порядка запекания со stage, order, packsDone, packsTotal и elapsedMs. | За долгим запеканием следят, не опрашивая его состояние. | [Source/Tools/BatchAppAgent.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/BatchAppAgent.cpp) |
| <a id="entry-agent-protocol-event-baker-finished-386734d513"></a><code>agent-protocol.event.baker-finished</code> | <code>baker.finished</code> | Публикуется один раз по окончании пакетного запуска с success, status и summary из строки result отчёта о запуске. | Наблюдатели узнают итог до выхода процесса. | [Source/Tools/BatchAppAgent.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/BatchAppAgent.cpp) |
| <a id="entry-agent-protocol-event-server-script-overrun-e31d7a7636"></a><code>agent-protocol.event.server-script-overrun</code> | <code>server.script_overrun</code> | Публикуется сервером для каждой точки входа скриптов, превысившей бюджет выполнения со времени предыдущей точки синхронизации, с entry, count, maxExecutionMs, maxLockWaitMs и uptimeMs; server.status хранит последние из них в recentScriptOverruns. | Агенты видят медленный код скриптов сразу, не читая журнал сервера. | [Source/Server/Server-Agent.cpp](https://github.com/cvet/fonline/blob/master/Source/Server/Server-Agent.cpp) |
| <a id="entry-agent-protocol-event-diagnostic-7e3a1bd1c9"></a><code>agent-protocol.event.diagnostic</code> | <code>diagnostic</code> | Несёт каждую отдельную диагностику компилятора или запекателя вида file(line[,column]): error&#124;warning [code]: text один раз, в виде severity, file, line, column, code и message; нативные запекатели, в том числе проектные, сообщают свои через BakingContext::ReportDiagnostic. | Агенты переходят к строке исходника с ошибкой, не разбирая вывод компилятора. | [Source/Common/AgentHost.h](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.h), [Source/Tools/BakingContext.h](https://github.com/cvet/fonline/blob/master/Source/Tools/BakingContext.h) |
