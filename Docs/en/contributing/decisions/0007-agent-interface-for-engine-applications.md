---
layout: default
title: "ADR-0007: Agent Interface for Engine Applications"
locale: en
document_id: adr-agent-interface-for-engine-applications
permalink: /Docs/en/contributing/decisions/0007-agent-interface-for-engine-applications.html
---

# ADR-0007: Agent Interface for Engine Applications

- Status: accepted
- Date: 2026-12-07
- Owners: runtime, tooling, networking

## Context

Development tools, automated QA, AI agents and operations tooling need to observe and
drive running FOnline applications. The Engine previously offered only the AiControl
listener: a client-only loopback endpoint with a fixed line protocol
(`auth`/`ping`/`status`/`observe`/`events`/`act`), a single observation document, a
command queue that scripts drained, a single shared token, and no reach into servers,
mappers or other roles. Projects added their own settings, port arithmetic for embedded
clients and MCP adapters around it, and a server could not be observed or operated
through the same route at all.

A replacement must work in every application role, keep shipping clients free of any
control surface, separate reading from acting and from privileged operations, leave a
durable trail of privileged calls, and run project handlers where engine state is safe
to touch.

## Decision

1. Every opted-in application role carries an Engine-owned agent host
   (`Source/Common/AgentHost.*`). Clients, embedded clients, the mapper and every server
   application create, start, stop and release it at defined points of their lifetime.
2. The host speaks the FOnline Agent Protocol `fonline-agent/1`: NDJSON JSON-RPC 2.0
   over TCP, loopback by default, with an `initialize` handshake, tools, operations,
   resources and an event journal. `BuildTools/AgentProtocol.json` is its canonical
   contract. The client-only AiControl listener and its line protocol are removed.
3. The build decides which roles carry a host and with which scopes:
   `FO_AGENT_INTERFACE_ROLES` lists `Role[:scopes]` entries, and a role left out
   compiles no transport, registry or role tools. Shipping clients are built without
   the `Client` role. The runtime settings (`Agent.*`) can only narrow the build cap.
4. Access is divided into four scopes: `observe` reads, `control` acts as a user would,
   `develop` reaches beyond player capabilities, and `operate` changes a running
   service. Every tool requires exactly one scope. A session gets the intersection of
   its token scopes, the runtime cap, the build cap and its request. `develop` and
   `operate` calls are always audited before they run, and a failed audit write
   cancels the call.
5. Agents are external processes. The Engine embeds no language model and makes no
   model calls; AI clients connect through the MCP gateway `BuildTools/agent_mcp` or
   any client of the protocol.
6. The replacement is a single step without aliases: the AiControl option, defines,
   settings, script methods, wire methods and tools are removed, and unmigrated
   consumers fail at configuration, compilation or connection time.
7. Projects register tools, resources and events through the imperative `Game.Agent*`
   script API and the native `AgentHost` interface. A declarative `///@ AgentTool`
   registration through codegen is deferred until the imperative surface has settled.
8. On the server, main-loop calls run in a worker pool job of type
   `WorkerJobType::Agent`, woken by the host, rather than on the main worker. The main
   worker drives the synchronization handshake that such calls would wait on, and the
   pool never holds the agent job type, so agents keep working while the simulation is
   paused.

## Consequences

- One protocol, one reference client and one gateway serve clients, servers and the
  mapper; servers can be observed and operated with audit.
- Release safety is a build property that can be checked on artifacts, not a runtime
  setting that a config can flip.
- Projects drop their own listener settings, port arithmetic and adapters, and must
  declare the `Agent` settings group in every main config that lists settings.
- The scope and audit model adds work for every project tool: choosing a scope,
  describing an input schema and finishing every operation.
- Embedded clients get distinct ports or endpoint files from the Engine instead of
  project hooks.
- The protocol stays experimental; a wire change updates the canonical contract and
  its generated reference in the same change.

## Rejected alternatives

### Extend the AiControl listener

Rejected because its single-role design, document-and-queue model and single token
could not grow into server operation, per-call scopes or audit without breaking every
consumer anyway.

### Gate the host only with a runtime setting

Rejected because a shipped binary would still contain the transport, and one config
change would expose it.

### Embed a model or agent runtime in the Engine

Rejected because model choice, prompts, credentials and policy belong to tools and
projects; the Engine provides the controlled surface only.

### Keep compatibility aliases for AiControl names

Rejected by [ADR-0002](0002-public-api-stability-contract.md): replacements get
distinct names and the old surface is removed.

### Run server main-loop calls on the main worker

Rejected because the main worker drives the synchronization handshake, so a call that
needs synchronized engine state would wait on itself.

## Verification

- `Source/Tests/Test_AgentHost.cpp` through the project unit-test target
- `python BuildTools/tests/test_agent_protocol.py`
- `python -m pytest BuildTools/tests/test_agent_mcp.py`
- `python BuildTools/docs_agent_protocol.py --check`
- `python Examples/AgentSample/run_smoke.py`

## Related documents

- [Agent Protocol](../../how-to/agent-protocol.md)
- [Embed the Agent Host in Engine Applications](../../how-to/project/agent-host.md)
- [Connect AI Clients with the Agent MCP Gateway](../../how-to/project/agent-mcp.md)
- [Generated Agent Protocol Reference](../../reference/agent-protocol/index.md)
- [ADR-0002](0002-public-api-stability-contract.md)
