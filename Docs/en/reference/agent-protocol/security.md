---
title: Agent Protocol Security Boundary
document_id: generated-agent-protocol-security
locale: en
generated: true
---

# Agent Protocol Security Boundary

> Generated reference. Do not edit directly. Update `BuildTools/AgentProtocol.json`, then run `python BuildTools/docs_agent_protocol.py --write`.

[Index](index.md) | [Wire](wire.md) | [Methods](methods.md) | [Scopes and events](scopes-events.md) | [Security](security.md) | [Integration and validation](integration-validation.md) | [Canonical JSON](../../../generated/agent-protocol.json) | [Guide](../../how-to/agent-protocol.md)

## Security rules

| Stable ID | Rule | Requirement | Why | Source |
| --- | --- | --- | --- | --- |
| <a id="entry-agent-protocol-security-build-opt-in-2c1356ccec"></a><code>agent-protocol.security.build-opt-in</code> | Compiled in per role | Only roles listed in FO_AGENT_INTERFACE_ROLES compile the host, each capped at its listed scopes; shipping clients leave Client out. | A surface that is not compiled in cannot be enabled by configuration. | [Source/Common/AgentHost.h](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.h) |
| <a id="entry-agent-protocol-security-disabled-by-default-2bee8e0ea1"></a><code>agent-protocol.security.disabled-by-default</code> | Disabled by default | A compiled-in host starts only when Agent.Enabled is true. | Enabling the channel is an explicit decision of whoever configures the instance. | [Source/Common/Settings.inc](https://github.com/cvet/fonline/blob/master/Source/Common/Settings.inc) |
| <a id="entry-agent-protocol-security-loopback-981296cfe0"></a><code>agent-protocol.security.loopback</code> | Loopback without tokens | Without Agent.Tokens the host binds only a loopback address and grants every peer the whole runtime cap; a non-loopback address requires tokens. | An unauthenticated channel never leaves the machine. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
| <a id="entry-agent-protocol-security-tokens-52b5a59518"></a><code>agent-protocol.security.tokens</code> | Labelled tokens | Agent.Tokens entries are label:scopes:secret; the secret comes from $TARGET_ENV or $TARGET_FILE, every token is compared in constant time, and audit records name only the label. | Secrets stay out of configs, logs, endpoint files, and audit records. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
| <a id="entry-agent-protocol-security-scope-intersection-16ce1cffea"></a><code>agent-protocol.security.scope-intersection</code> | Scope intersection | A session receives the token scopes intersected with Agent.Scopes, the build cap of the role, and the scopes requested at initialize. | Every layer can only narrow, never widen, what a peer may do. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp) |
| <a id="entry-agent-protocol-security-audit-fa019fb945"></a><code>agent-protocol.security.audit</code> | Audit before execution | Develop and operate calls, and every call with Agent.AuditEveryCall, are recorded with actor, reason, token label, and masked arguments before they run, then with their outcome. | Accountability needs the record even when the action crashes the application. | [Source/Common/AgentHost.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/AgentHost.cpp), [Source/Common/Settings.inc](https://github.com/cvet/fonline/blob/master/Source/Common/Settings.inc) |
| <a id="entry-agent-protocol-security-endpoint-files-fcfa2968af"></a><code>agent-protocol.security.endpoint-files</code> | Endpoint files hold no secrets | Endpoint files describe identity and address only; clients take tokens from the environment, never from files or command arguments. | Discovery must not distribute credentials. | [BuildTools/agent_client.py](https://github.com/cvet/fonline/blob/master/BuildTools/agent_client.py) |
| <a id="entry-agent-protocol-security-remote-gateway-1204356935"></a><code>agent-protocol.security.remote-gateway</code> | Remote operations only | The reference client and the gateway refuse non-loopback hosts without an explicit allow flag and a token, and the gateway requests only observe and operate from them. | Remote access serves operations, not development control of production instances. | [BuildTools/agent_client.py](https://github.com/cvet/fonline/blob/master/BuildTools/agent_client.py), [BuildTools/agent_mcp/session.py](https://github.com/cvet/fonline/blob/master/BuildTools/agent_mcp/session.py) |
