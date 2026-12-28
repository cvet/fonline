---
layout: default
title: Agent Protocol
document_id: agent-protocol-guide
locale: en
permalink: /Docs/en/how-to/agent-protocol.html
---

# Agent Protocol

The FOnline Agent Protocol lets development tools, automated QA, AI agents, and
operations tooling observe and drive a running application. Every application
role that a build opts in to carries an Engine-owned agent host; projects add
their own tools, resources, and events to it from scripts. This page explains
the boundary and the workflow. The exact machine contract is the
[generated Agent Protocol reference](../reference/agent-protocol/index.md), the
runnable example is [Examples/AgentSample](../../../Examples/AgentSample/README.md),
and AI clients connect through the [MCP gateway](project/agent-mcp.md).

The contract is **experimental**, versioned as `fonline-agent/1`. Pin an Engine
revision and treat every enabled host as a security-sensitive surface.

## What the Engine owns

- The agent host in `Source/Common/AgentHost.*`: NDJSON JSON-RPC 2.0 over TCP,
  the `initialize` handshake, tokens and scopes, input-schema validation,
  operations, resources, the event journal, endpoint files, and the audit trail.
- The `FO_AGENT_INTERFACE_ROLES` build option that compiles the host into chosen
  roles with a scope cap per role, and the `Agent.*` settings that enable and
  configure it at runtime.
- Built-in tools: `app.info`, `app.status`, and `app.log` on every host;
  `app.settings` with secret values masked and, where the build cap allows it,
  the destructive `app.quit` with `dryRun` on every application host;
  `frontend.capture`, `frontend.window`, and `frontend.window_set` on client,
  mapper, and viewer hosts; `client.state` on clients and the mapper;
  `frontend.input` on clients and `client.render_scene` on isolated standalone
  clients with the `develop` scope and `ClientNetwork.RequireInterthreadTransport`
  enabled. The mapper offers `mapper.*` map editing.
  Viewers offer `viewer.state` and `viewer.select`. On the server, `server.status` returns
  `sessionState`, `simulationPaused`, and `stats` (online and peak connections,
  entity counts, job throughput, database load, and CPU), sampled once a second.
  `server.players`, `server.maps`, and `server.entity` read players, maps, and one
  entity's properties in the agent job, without connection addresses and with
  secret-looking property values masked.
- The `Game.Agent*` script methods of the client and server roles.
- The standard-library reference client `BuildTools/agent_client.py`, the sample
  host, the MCP gateway `BuildTools/agent_mcp`, the generated contract, and their
  tests.

## What the project owns

- Which roles compile the host and with which scopes, and whether shipping
  clients carry it at all (they should not).
- Tool names, descriptors, input schemas, and handlers; resource URIs and their
  JSON documents; event topics beyond the built-in ones.
- When the application is ready: the server reports readiness itself, while
  client scripts call `Game.AgentSetReady` when their own conditions hold.
- Information policy: a tool or resource must not reveal more than its scope
  allows, and control tools act through the ordinary authoritative game paths.
- Gateway project modules, launch recipes, prompts, and playtest scenarios.

## Enable a host

1. Compile it in. List the roles and their scope caps in
   `FO_AGENT_INTERFACE_ROLES`, for example `Client:observe,control Server:observe,operate`.
   A role left out carries no transport, registry, or role tools.
2. Enable it at runtime with `Agent.Enabled = True`. Without tokens the host binds
   `Agent.Host` (loopback by default) and admits only local peers.
3. Choose discovery. `Agent.Port = 0` selects a free port; set `Agent.EndpointDir`
   so the host writes `<role>-<pid>.json` with its address and identity. Embedded
   clients of a server write `client-<pid>-<index>.json`; with a fixed port each
   one listens on `Agent.Port + index * Agent.PortStride`.
4. For anything beyond loopback, add `Agent.Tokens` entries of the form
   `label:scope,scope:secret` and keep the secret in `$TARGET_ENV{NAME}` or
   `$TARGET_FILE{path}`. Narrow the runtime cap with `Agent.Scopes` and audit
   every call on production servers with `Agent.AuditEveryCall`.
5. Register project tools from scripts with `Game.AgentRegisterTool` and publish
   state with `Game.AgentPublishResource`. The [agent host guide](project/agent-host.md)
   covers the script API, execution contexts, and native registration.

Check a running host from the Engine root:

```powershell
python BuildTools\agent_client.py --endpoint-dir <Agent.EndpointDir> info
python BuildTools\agent_client.py --endpoint-dir <Agent.EndpointDir> call app.status
```

## Wire protocol

Each request and response is one UTF-8 JSON object followed by LF, at most
1 MiB. The first request on a connection must be `initialize`:

```json
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"fonline-agent/1","scopes":["observe"]}}
```

The result carries the application identity (role, name, `instanceId`, pid,
embedded index, versions, scope caps), the granted scopes, the token label, and
the limits. The token travels in `params.token`; the reference client reads it
from `FONLINE_AGENT_TOKEN` and never from the command line. Errors that belong
to no request, such as a parse error or `Too many agent connections`, carry a
null id.

| Method | Purpose |
|--------|---------|
| `ping`, `status` | Liveness, readiness, queues, and the newest event sequence |
| `tools/list`, `tools/call` | Discover the tools the session may call and call one |
| `operations/get`, `operations/cancel` | Follow, wait for, or cancel a call |
| `resources/list`, `resources/read` | Read published JSON documents; `resources/read` with `afterSeq` and `waitMs` waits for a newer version |
| `events/read` | Read the event journal after a cursor, with topic filters and long polling |

The generated [methods reference](../reference/agent-protocol/methods.md) has the
exact parameters, results, and shapes, and the [wire reference](../reference/agent-protocol/wire.md)
the error codes.

## Operations and events

`tools/call` validates the arguments against the tool's input schema, audits the
call when required, queues it, and waits up to `waitMs` (default 10 seconds, at
most 60) for the outcome. The result is always an operation:

```json
{"operationId":7,"tool":"sample.count","status":"running","success":false,"progress":0.4,"message":"Counted 20 of 50","cancelRequested":false}
```

A tool declares where it runs: `immediate` on the connection thread for
thread-safe reads, `mainLoop` on the owner thread between client frames or inside
a server worker job, or `worker` on the host worker for long native work. A
long call continues after `tools/call` returns; follow it with
`operations/get` and `waitMs`, or wait for `operation.completed` events.
`operations/cancel` ends a queued call at once and sets `cancelRequested` on a
running one, whose handler then ends itself. Acceptance never implies success.

`events/read` returns events after `afterSeq` in ascending order. Topics match
exactly or as a dotted prefix, so `operation` matches `operation.progress`. The
journal keeps the newest `Agent.MaxEvents` events; `oldestSeq` tells a reader
what it missed, and a changed `instanceId` means the application restarted and
cursors start over.

## Security boundary

- A role not listed in `FO_AGENT_INTERFACE_ROLES` has no host; leave `Client` out
  of shipping clients.
- A host starts only with `Agent.Enabled`, and without tokens it refuses any
  non-loopback bind address.
- Each session gets the token scopes intersected with `Agent.Scopes`, the build
  cap of the role, and the scopes it requested. `observe` reads, `control` acts
  as a user would, `develop` reaches beyond player capabilities, and `operate`
  changes a running service.
- `develop` and `operate` calls are audited before they run, with the declared
  actor, the reason, the token label, and arguments whose secret-looking keys are
  masked. `operate` calls must carry a reason, and each token label may start
  only `Agent.OperateCallsPerMinute` of them per minute (`-32006` beyond that).
  Only `develop` and `operate` sessions see `app.audit` events.
- An application may install a native call policy that refuses calls with a
  reason (`-32003`) before they are audited or run; a refused audited call leaves
  a `denied` record.
- Endpoint files and audit records never hold token secrets. Keep secrets out of
  configs, command lines, logs, screenshots, and reports.
- The transport has no TLS. Reach a remote server through an authenticated
  tunnel; the reference client and the gateway refuse remote hosts without an
  explicit allow flag and a token, and the gateway asks them only for `observe`
  and `operate`.

## Validation

Run the project-neutral proof from the Engine root:

```powershell
python Examples\AgentSample\run_smoke.py
python BuildTools\tests\test_agent_protocol.py
python -m pytest BuildTools\tests\test_agent_mcp.py
python BuildTools\tests\test_docs_agent_protocol.py
python BuildTools\docs_agent_protocol.py --check
```

The Engine unit tests in `Source/Tests/Test_AgentHost.cpp` cover the native host.
A project integration additionally proves its own tools against a real
application: build every role that includes or excludes the host, call each
project tool through the ordinary path, and confirm that release artifacts of
shipping clients contain no host.

## Maintenance

`BuildTools/AgentProtocol.json` is the canonical structured contract. Update it in
the same change as any wire, method, scope, shape, event, security, integration,
or validation behavior; its outputs must match `BuildTools/agent_client.py` and
the native host constants. Then run:

```powershell
python BuildTools\docs_agent_protocol.py --write
python BuildTools\docs_helper_cli.py --write
python BuildTools\docs_contract_diff.py --baseline-git-ref origin/master --allow-missing-baseline --write --enforce
python BuildTools\docs_public_api.py --write
```

A baseline-public removal or restriction needs an entry in
`Docs/contract-change-dispositions.json` under
[Generated Contract Change Management](../contributing/contract-change-management.md).
Project tool vocabularies belong in project documentation and tests unless the
shared protocol itself changes.
