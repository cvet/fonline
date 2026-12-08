---
title: Generated Agent Protocol Reference
document_id: generated-agent-protocol-index
locale: en
generated: true
---

# Generated Agent Protocol Reference

> Generated reference. Do not edit directly. Update `BuildTools/AgentProtocol.json`, then run `python BuildTools/docs_agent_protocol.py --write`.

[Index](index.md) | [Wire](wire.md) | [Methods](methods.md) | [Scopes and events](scopes-events.md) | [Security](security.md) | [Integration and validation](integration-validation.md) | [Canonical JSON](../../../generated/agent-protocol.json) | [Guide](../../how-to/agent-protocol.md)

This reference defines the FOnline Agent Protocol that the Engine agent host serves to development and operations tools. Projects register their own tools, resources, and events on top of it; those names are not part of this contract.

## Contract status

| Field | Value |
| --- | --- |
| Stability | <code>experimental</code> |
| Support policy | The protocol is versioned as fonline-agent/1 but experimental; tool, resource, and event names registered by a project belong to that project and are not part of this contract. |
| Protocol version | <code>fonline-agent/1</code> |
| JSON-RPC marker | <code>2.0</code> |
| Default bind address | <code>127.0.0.1</code> |
| Maximum line | <code>1048576</code> |
| Call wait | <code>10000 / 60000 ms</code> |
| Event page | <code>100 / 500</code> |
| Entries | 61 |
| Source manifest | [BuildTools/AgentProtocol.json](https://github.com/cvet/fonline/blob/master/BuildTools/AgentProtocol.json) |
| Contract digest | <code>8fb2b3bef068108cebee28c34b8d939475cb4215a16e1cf3c0d12d679f4c8fb9</code> |

| Reference | Purpose |
| --- | --- |
| [Wire](wire.md) | Framing, envelopes, connection errors, and error codes. |
| [Methods](methods.md) | The protocol methods and the shapes they exchange. |
| [Scopes and events](scopes-events.md) | Permission scopes, operation statuses, and event topics. |
| [Security](security.md) | Build opt-in, loopback, tokens, scopes, and audit. |
| [Integration and validation](integration-validation.md) | Application roles, scripts, the gateway, and executable evidence. |

## Boundary

Included:

- UTF-8 newline-delimited JSON-RPC 2.0 over a TCP byte stream
- the initialize handshake, token authorization, and scope grants
- tool discovery, tool calls, and the operation lifecycle
- published resources and the event journal
- endpoint files, build and runtime scope caps, and the audit trail
- the reference client, the sample host, and the MCP gateway contract

Excluded:

- an agent host compiled into a role that FO_AGENT_INTERFACE_ROLES does not list
- project tool names, argument schemas, resource documents, and event topics
- game-playing policies, model prompts, and MCP client configuration
- server authority bypasses, TLS, internet exposure without tokens, and service discovery beyond endpoint files
