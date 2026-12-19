---
title: Agent Protocol Scopes, Operations, and Events
document_id: generated-agent-protocol-scopes-events
locale: en
generated: true
---

# Agent Protocol Scopes, Operations, and Events

> Generated reference. Do not edit directly. Update `BuildTools/AgentProtocol.json`, then run `python BuildTools/docs_agent_protocol.py --write`.

[Index](index.md) | [Wire](wire.md) | [Methods](methods.md) | [Scopes and events](scopes-events.md) | [Security](security.md) | [Integration and validation](integration-validation.md) | [Canonical JSON](../../../generated/agent-protocol.json) | [Guide](../../how-to/agent-protocol.md)

## Scopes

| Stable ID | Scope | Grants | Why | Source |
| --- | --- | --- | --- | --- |
| <a id="entry-agent-protocol-scope-observe-320deecae8"></a><code>agent-protocol.scope.observe</code> | <code>observe</code> | Read-only tools, resources, and events; every grant keeps it. | Observation is the minimum useful and safest permission. | [Source/Common/AgentHost.h](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.h) |
| <a id="entry-agent-protocol-scope-control-0c66d56bd1"></a><code>agent-protocol.scope.control</code> | <code>control</code> | Tools that act inside the application as its user would, such as moving a character or pressing a control. | Driving a game is separate from changing how it runs. | [Source/Common/AgentHost.h](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.h) |
| <a id="entry-agent-protocol-scope-develop-7deebe0a5f"></a><code>agent-protocol.scope.develop</code> | <code>develop</code> | Development tools beyond player capabilities, such as spawning content or inspecting internals; calls are audited. | Developer power stays out of shipping and operations grants. | [Source/Common/AgentHost.h](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.h) |
| <a id="entry-agent-protocol-scope-operate-9873a75e10"></a><code>agent-protocol.scope.operate</code> | <code>operate</code> | Operations tools that change a running service, such as maintenance or shutdown; calls need a reason and are audited. | Operations actions must be attributable and justified. | [Source/Common/AgentHost.h](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.h), [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |

## Operation lifecycle

Every accepted call becomes an operation with one of the statuses `queued`, `running`, `completed`, `failed`, `cancelled`. Only a queued operation becomes `cancelled`; a running one sees `cancelRequested` and ends itself, normally as `failed`. Acceptance never implies success.

## Event topics

| Stable ID | Topic | Contract | Why | Source |
| --- | --- | --- | --- | --- |
| <a id="entry-agent-protocol-event-app-lifecycle-c750d9de0b"></a><code>agent-protocol.event.app-lifecycle</code> | <code>app.lifecycle</code> | Published when the host starts and whenever the application sets its readiness, with state started, ready, or notReady. | Readiness waits can follow events instead of polling. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
| <a id="entry-agent-protocol-event-app-log-f44a4279fa"></a><code>agent-protocol.event.app-log</code> | <code>app.log</code> | Carries application warnings and errors from the Engine log with their classification. | Agents see failures without reading log files. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
| <a id="entry-agent-protocol-event-app-audit-9831330705"></a><code>agent-protocol.event.app-audit</code> | <code>app.audit</code> | Carries audit records of calls and their outcomes; only sessions with develop or operate see it. | Audit content stays with the people accountable for audited actions. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
| <a id="entry-agent-protocol-event-operation-progress-4c04f1e5e6"></a><code>agent-protocol.event.operation-progress</code> | <code>operation.progress</code> | Published when a running operation reports progress. | Clients follow long calls without polling each operation. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
| <a id="entry-agent-protocol-event-operation-completed-f57d5cbd3a"></a><code>agent-protocol.event.operation-completed</code> | <code>operation.completed</code> | Published once when an operation reaches completed, failed, or cancelled. | A waiting client learns the outcome from the event stream. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
| <a id="entry-agent-protocol-event-baker-progress-d5af9bbc1b"></a><code>agent-protocol.event.baker-progress</code> | <code>baker.progress</code> | Published by the Baker at every stage change and bake order with stage, order, packsDone, packsTotal, and elapsedMs. | A long bake is followed without polling its status. | [Source/Tools/BatchAppAgent.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/BatchAppAgent.cpp) |
| <a id="entry-agent-protocol-event-baker-finished-386734d513"></a><code>agent-protocol.event.baker-finished</code> | <code>baker.finished</code> | Published once when a batch run ends, with success, status, and the summary of the run report result. | Watchers learn the outcome before the process exits. | [Source/Tools/BatchAppAgent.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/BatchAppAgent.cpp) |
| <a id="entry-agent-protocol-event-server-script-overrun-e31d7a7636"></a><code>agent-protocol.event.server-script-overrun</code> | <code>server.script_overrun</code> | Published by a server for each script entry that overran its execution budget since the previous sync point, with entry, count, maxExecutionMs, maxLockWaitMs, and uptimeMs; server.status keeps the latest ones in recentScriptOverruns. | Agents see slow script code as it happens instead of reading the server log. | [Source/Server/Server-Agent.cpp](https://github.com/cvet/fonline/blob/master/Source/Server/Server-Agent.cpp) |
| <a id="entry-agent-protocol-event-diagnostic-7e3a1bd1c9"></a><code>agent-protocol.event.diagnostic</code> | <code>diagnostic</code> | Carries each distinct compiler or baker diagnostic of the form file(line[,column]): error&#124;warning [code]: text once, as severity, file, line, column, code, and message; native bakers, project bakers included, report theirs through BakingContext::ReportDiagnostic. | Agents go to the failing source line without parsing compiler output. | [Source/Common/AgentHost.h](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.h), [Source/Tools/BakingContext.h](https://github.com/cvet/fonline/blob/master/Source/Tools/BakingContext.h) |
