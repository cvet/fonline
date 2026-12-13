---
title: Agent Protocol Integration and Validation
document_id: generated-agent-protocol-integration-validation
locale: en
generated: true
---

# Agent Protocol Integration and Validation

> Generated reference. Do not edit directly. Update `BuildTools/AgentProtocol.json`, then run `python BuildTools/docs_agent_protocol.py --write`.

[Index](index.md) | [Wire](wire.md) | [Methods](methods.md) | [Scopes and events](scopes-events.md) | [Security](security.md) | [Integration and validation](integration-validation.md) | [Canonical JSON](../../../generated/agent-protocol.json) | [Guide](../../how-to/agent-protocol.md)

## Integration rules

| Stable ID | Rule | Requirement | Why | Source |
| --- | --- | --- | --- | --- |
| <a id="entry-agent-protocol-integration-role-tools-5eab960add"></a><code>agent-protocol.integration.role-tools</code> | Built-in tools | Every host offers app.info, app.status, and app.log; every application host adds app.settings, which masks secret settings, and app.quit when its quit scope fits the build cap, destructive with dryRun; client, mapper, and viewer hosts add frontend.capture, frontend.window, and frontend.window_set; the client and mapper roles add client.state and the client role frontend.input; the mapper role adds mapper.maps, mapper.open, mapper.select, mapper.place, mapper.delete, and mapper.save; the viewers role adds viewer.state and viewer.select; the server role adds server.status, server.players, server.maps, and server.entity, which never return connection addresses and mask properties named like Common.SecretSettingTokens. | Generic tooling works before a project registers anything. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp), [Source/Client/Client-Agent.cpp](https://github.com/cvet/fonline/blob/master/Source/Client/Client-Agent.cpp), [Source/Tools/Mapper-Agent.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/Mapper-Agent.cpp), [Source/Tools/AnimationViewer.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/AnimationViewer.cpp), [Source/Server/Server-Agent.cpp](https://github.com/cvet/fonline/blob/master/Source/Server/Server-Agent.cpp) |
| <a id="entry-agent-protocol-integration-script-api-506b17c842"></a><code>agent-protocol.integration.script-api</code> | Script registration | Client and server scripts register tools and resources, publish state, push events, report progress, complete or fail operations, and set readiness through the Game.Agent* methods. | Projects own their tool vocabulary without native code. | [Source/Scripting/ClientGlobalScriptMethods.cpp](https://github.com/cvet/fonline/blob/master/Source/Scripting/ClientGlobalScriptMethods.cpp), [Source/Scripting/ServerGlobalScriptMethods.cpp](https://github.com/cvet/fonline/blob/master/Source/Scripting/ServerGlobalScriptMethods.cpp) |
| <a id="entry-agent-protocol-integration-execution-a5af7bf2ce"></a><code>agent-protocol.integration.execution</code> | Execution contexts | Immediate tools run on the connection thread and read only thread-safe state, main-loop tools run on the owner thread between client frames or in a server job, and worker tools run on the host worker. | Game state is touched only where the application owns it. | [Source/Common/AgentHost.h](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.h) |
| <a id="entry-agent-protocol-integration-readiness-2dcae0df58"></a><code>agent-protocol.integration.readiness</code> | Application readiness | status.ready reports what the application last set: the server sets it after start and clears it before stop, and client scripts set it when their own readiness holds. | Launchers wait for a meaningful state, not just an open port. | [Source/Server/Server-Agent.cpp](https://github.com/cvet/fonline/blob/master/Source/Server/Server-Agent.cpp) |
| <a id="entry-agent-protocol-integration-embedded-clients-cc199c5af1"></a><code>agent-protocol.integration.embedded-clients</code> | Embedded client hosts | Each embedded client of a server runs its own host with Agent.EmbeddedIndex set to its one-based index; a fixed Agent.Port is offset by index times Agent.PortStride. | Server and clients of one process stay individually addressable. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
| <a id="entry-agent-protocol-integration-input-schemas-48f3bcfa36"></a><code>agent-protocol.integration.input-schemas</code> | Validated arguments | The host validates tool arguments against the declared input schema subset before queueing, so handlers receive only well-formed arguments. | Every project gets consistent argument errors without its own validation. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
| <a id="entry-agent-protocol-integration-gateway-c4c1b198c9"></a><code>agent-protocol.integration.gateway</code> | MCP gateway | BuildTools/agent_mcp exposes hosts to MCP clients with tools generated from tools/list, operation, event, and resource tools, endpoint discovery, and launches configured through Agent settings. | AI clients use the protocol without project adapters. | [BuildTools/agent_mcp/cli.py](https://github.com/cvet/fonline/blob/master/BuildTools/agent_mcp/cli.py) |

## Validation rules

| Stable ID | Rule | Requirement | Why | Source |
| --- | --- | --- | --- | --- |
| <a id="entry-agent-protocol-validation-native-tests-2b9bea2124"></a><code>agent-protocol.validation.native-tests</code> | Native host tests | Engine unit tests cover configuration, the handshake, tokens and scopes, argument validation, limits, and every execution context of the host. | The host is the source of truth for the wire contract. | [Source/Tests/Test_AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_AgentHost.cpp) |
| <a id="entry-agent-protocol-validation-reference-tests-c08feff9b3"></a><code>agent-protocol.validation.reference-tests</code> | Reference client and sample tests | Python tests exercise the client, endpoint discovery, and the sample host, and compare protocol constants and scopes with the native sources. | The Python implementations cannot drift from the native host unnoticed. | [BuildTools/tests/test_agent_protocol.py](https://github.com/cvet/fonline/blob/master/BuildTools/tests/test_agent_protocol.py) |
| <a id="entry-agent-protocol-validation-sample-smoke-bbbda177fc"></a><code>agent-protocol.validation.sample-smoke</code> | Sample smoke | The sample smoke starts the sample host, drives it through the client and the MCP gateway, and reports every check it passed. | One command proves the whole tool chain end to end. | [Examples/AgentSample/run_smoke.py](https://github.com/cvet/fonline/blob/master/Examples/AgentSample/run_smoke.py) |
| <a id="entry-agent-protocol-validation-gateway-tests-89e09709f1"></a><code>agent-protocol.validation.gateway-tests</code> | Gateway tests | Gateway tests cover generated tools, profiles, notifications, discovery, launches, and process ownership against the sample host. | The gateway is the path most agents use. | [BuildTools/tests/test_agent_mcp.py](https://github.com/cvet/fonline/blob/master/BuildTools/tests/test_agent_mcp.py) |
| <a id="entry-agent-protocol-validation-generated-reference-5aa617fb38"></a><code>agent-protocol.validation.generated-reference</code> | Generated reference | This reference is generated from BuildTools/AgentProtocol.json, whose outputs must match the client and the native host constants. | Documentation fails the build when it no longer describes the code. | [BuildTools/docs_agent_protocol.py](https://github.com/cvet/fonline/blob/master/BuildTools/docs_agent_protocol.py) |

## Validation commands

```powershell
python Examples\AgentSample\run_smoke.py
python BuildTools\tests\test_agent_protocol.py
python -m pytest BuildTools\tests\test_agent_mcp.py
python BuildTools\docs_agent_protocol.py --check
```
