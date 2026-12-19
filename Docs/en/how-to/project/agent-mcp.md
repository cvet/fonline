---
layout: default
title: Connect AI Clients with the Agent MCP Gateway
locale: en
document_id: project-agent-mcp
permalink: /Docs/en/how-to/project/agent-mcp.html
---

# Connect AI Clients with the Agent MCP Gateway

`BuildTools/agent_mcp` is the Engine's Model Context Protocol gateway. It speaks
MCP over stdio to an AI client and the [Agent Protocol](../agent-protocol.md) over
TCP to running application hosts. It turns every application tool into a typed MCP
tool, follows operations and events, exposes published resources, discovers hosts
through endpoint files, and launches applications with their agent host enabled.
A project adds composite tools, readiness gates, profiles, and launch recipes
through a project module.

The gateway is a development and operations tool. It is never part of a shipped
game.

## Source paths inspected

- `BuildTools/agent_mcp/cli.py`
- `BuildTools/agent_mcp/server.py`
- `BuildTools/agent_mcp/registry.py`
- `BuildTools/agent_mcp/app_tools.py`
- `BuildTools/agent_mcp/core_tools.py`
- `BuildTools/agent_mcp/session.py`
- `BuildTools/agent_mcp/context.py`
- `BuildTools/agent_mcp/control.py`
- `BuildTools/agent_mcp/stdio.py`
- `BuildTools/agent_mcp/launch.py`
- `BuildTools/agent_mcp/process_owner.py`
- `BuildTools/agent_mcp/runner.py`
- `BuildTools/agent_client.py`
- `BuildTools/tests/test_agent_mcp.py`
- `Source/Common/AgentHost.cpp`
- `Source/Common/Settings.inc`
- `Examples/AgentSample/agent_sample.py`

## What it does

| Layer | Content |
|---|---|
| MCP stdio | One JSON-RPC 2.0 message per line: `initialize`, `ping`, `tools/*`, `resources/*`, `prompts/*`; `notifications/cancelled` from the client; `notifications/progress`, `notifications/tools/list_changed` and `notifications/resources/list_changed` to it |
| Application tools | One MCP tool per application tool, generated from `tools/list` with its input schema, scope, and annotations |
| Gateway tools | Endpoints and readiness, generic calls and operations, events, resources, launches |
| Session | Endpoint registry, selection, one event cursor per endpoint, restart detection, catalog cache |
| Processes | Launch profile, binary resolution, `Agent.*` settings, independent process owners, project commands, log tails |
| Project module | Composite tools, readiness gate, profiles, launch recipes, prompts, instructions, call observers |

Every result is compact JSON text.

## Connect an MCP client

Start the gateway from the project root. `--discover` registers every running host
that wrote an endpoint file into a directory; `--endpoint-file` registers one host;
`--port` registers a host at a known address. Without any of them, the client
connects or launches hosts through tools.

```powershell
$env:FONLINE_AGENT_TOKEN = "<agent token secret>"
py -3 Engine\BuildTools\agent_mcp --project-root . --discover Workspace\agent-endpoints --list-tools
```

```bash
export FONLINE_AGENT_TOKEN='<agent token secret>'
python3 Engine/BuildTools/agent_mcp --project-root . --discover Workspace/agent-endpoints --list-tools
```

`--list-tools` prints the tools of the active profile, including the generated
ones of reachable hosts, and exits. Without it the gateway serves MCP until the
client closes stdin. A typical client entry:

```json
{
  "mcpServers": {
    "mygame": {
      "command": "python3",
      "args": [
        "Engine/BuildTools/agent_mcp",
        "--project-root", ".",
        "--project-module", "Tools/Agent/mygame_mcp.py",
        "--launch-profile", "Tools/Agent/launch-profile.json",
        "--tool-prefix", "mygame_"
      ]
    }
  }
}
```

Set the token variable in the environment the client inherits, never in this
file. A host without tokens accepts loopback peers without one. To try the gateway
without a game, start the [sample host](../../../../Examples/AgentSample/README.md)
with `--endpoint-dir` and pass the same directory to `--discover`.

### Options

| Option | Purpose |
|---|---|
| `--host`, `--port` | Register the host at `--host:PORT` as endpoint `default` |
| `--endpoint-file FILE` | Register the host an endpoint file describes; repeatable |
| `--discover DIR` | Register the running hosts of an `Agent.EndpointDir` at startup; repeatable |
| `--timeout` | Socket timeout in seconds, added to every host-side wait; default `5.0` |
| `--token-env NAME` | Environment variable holding the token secret; default `FONLINE_AGENT_TOKEN`. No option takes a raw token |
| `--allow-remote` | Permit non-loopback hosts; they also need a token and get `observe` and `operate` only |
| `--profile NAME` | Tool profile: `full`, `operations`, or a project profile; default `full` |
| `--groups`, `--scopes` | Override the profile's gateway tool groups or requested scopes |
| `--tool-prefix TEXT` | Prefix of gateway tool names; default `fo_` |
| `--app-tool-prefix TEXT` | Prefix of generated application tools; default the tool prefix |
| `--actor-json JSON` | Object merged into the actor declared on every call, for example an operator name |
| `--project-root DIR` | Root for launch paths, binaries, and logs |
| `--project-module SPEC`, `--module-path DIR` | Project modules to load; repeatable |
| `--launch-profile FILE` | JSON launch profile; overrides one set by a project module |
| `--endpoint-root DIR` | Parent of per-launch endpoint directories; default a temporary directory |
| `--keep-processes-on-exit` | Leave launched processes running after the gateway exits |
| `--server-name`, `--max-message-bytes` | MCP `serverInfo.name` (default `fonline-agent`) and the largest accepted MCP line (default 4 MiB) |
| `--list-tools` | Print tool names and descriptions as JSON and exit |

Exit code `0` means stdin ended or a termination signal arrived, and owned
processes were stopped unless `--keep-processes-on-exit` was given. Exit code `2`
reports invalid configuration: an unknown profile or scope, a broken project
module, a duplicate tool name, an invalid launch profile, or a remote host without
`--allow-remote` or a token. A failing tool call never ends the process: invalid
arguments return `-32602`, a host error or an unreachable host returns a tool
result with `isError: true`, and an unexpected handler exception returns `-32603`.
The [helper CLI reference](../../reference/helper-cli/commands.md) records the
exact help text.

## Requests, progress, and cancellation

A reader thread takes messages from stdin while requests execute, so the gateway
answers `ping` and handles notifications during a long tool call. Every other
request runs on one executor thread, one at a time and in arrival order; each
stdout write is one whole message.

| Message | Behavior |
|---|---|
| `notifications/cancelled {requestId}` | A queued request is dropped; a running one is stopped and gets no response, as MCP requires. A generated application tool or `call` first cancels its host operation; `launch` stops the tree it started; a project command is killed with its tree; a project tool sees `context.cancelled`. Cancelling `initialize` or an unknown id is ignored |
| `params._meta.progressToken` on `tools/call` | The call sends `notifications/progress {progressToken, progress, total?, message?}`. While the gateway waits for an operation it polls the host about once per second and forwards the operation's `progress` (`total` is `1.0`) and `message`; a project tool reports its own progress. Values only increase: a value that does not exceed the last one sent is dropped |
| End of input | The gateway finishes the requests it has already received, then stops owned processes |
| Termination signal | The running request and the queued ones are cancelled, then owned processes are stopped |

Gateway-side waits for an operation, readiness, a launch's endpoints, a command,
or a resource version check for cancellation between their polls; operation and
resource polls last at most a second. A single host-side long poll of
`operation` or `events` (`waitMs` up to `60000`) ends first. `wait_operation` only abandons its wait: the operation belongs to the
request that started it.

## Application tools

After a host is registered, the gateway lists one MCP tool per distinct
application tool name. `sample.move` becomes `fo_sample_move`; its input schema is
`{arguments, endpointId, reason, waitMs, timeoutMs, dryRun}`, where `arguments` is the
application input schema, `reason` is required for `operate` tools, and `dryRun`
appears only when the tool supports it. Annotations carry `readOnlyHint`,
`destructiveHint`, and `idempotentHint` from the descriptor. The result is the
operation with its `endpointId`; a failed or cancelled operation sets `isError`.

A call waits for its operation in one of two ways, and passing both is an
invalid-arguments error:

| Argument | Wait |
|---|---|
| `waitMs` (default `10000`, at most `60000`) | Returns the operation as it stands when the wait ends; a running one keeps `status: "running"` |
| `timeoutMs` (at most `600000`) | Waits for a terminal status, forwarding progress. The result adds `timedOut`; on timeout it is `true`, the operation is still `running` and its `operationId` continues with `wait_operation` or `cancel_operation` |

Either way a cancelled MCP request cancels the operation on the host.

When several hosts offer a tool, the gateway calls the endpoint named by
`endpointId`, otherwise the selected endpoint if it offers the tool, otherwise the
only endpoint that offers it, and otherwise reports the ambiguity. The client is
told `notifications/tools/list_changed` after a connect, launch, discovery, or
restart changes the generated set.

`fo_call` calls any application tool by its own name, including tools a profile
or a project hides from the list. It accepts the same `waitMs` or `timeoutMs`.

## Gateway tools

Names omit the prefix. Every endpoint-targeting tool accepts `endpointId`.

| Group | Tools |
|---|---|
| `gateway` | `endpoints`, `connect`, `discover`, `info`, `ping`, `status`, `tools`, `wait_ready` |
| `operations` | `call`, `operation`, `wait_operation`, `cancel_operation` |
| `events` | `events` with an explicit `afterSeq`; `next_events` with the endpoint cursor, `reset`, and `seekLatest` |
| `resources` | `resources`, `read_resource` |
| `launch` | `launch_options`, `launch`, `processes`, `stop_process`, `logs`, `report` |

- `wait_operation` waits up to `timeoutMs`, forwards progress, and reports `timedOut`.
- `next_events` long-polls with `waitMs`, reports `historyReset` when the host
  restarted (its `instanceId` changed) and `eventsDropped` when the journal
  evicted events the cursor had not read.
- `wait_ready` polls until the readiness gate passes for every requested endpoint,
  a launched process exits, or `timeoutMs` ends; each endpoint reports its
  `missing` conditions. With `processId` it first waits, within the same
  `timeoutMs`, for the endpoints that launch has not published yet, so a slow
  start (for example a resource prebake) outlasting the `launch` wait still
  becomes ready; endpoints never published are listed in `missingEndpoints`.
- `report {path}` reads a run report that a batch application wrote to
  `Agent.ReportFile` inside the project root: the application identity, `complete`
  (whether the `result` line was written), the `result`, the `diagnostics`, event counts
  per topic and the newest `limit` events (default 200), optionally of some `topics`.
- `read_resource` with `afterSeq` returns once the resource `seq` exceeds it, or
  after `waitMs` (default `0`, at most `600000`) with `timedOut: true`. It needs a
  host whose `initialize` result announces `capabilities.resourceWait`; with an
  older host, and for `waitMs` without `afterSeq`, it is an invalid-arguments
  error rather than a silent immediate read. `info` shows the host's `capabilities`.
- `logs {processId}` reads `<binary>.log` from the directory the native log uses:
  the first non-empty `Common.UserWritablePath` on the process command line, else
  its working directory. The per-user directory chosen by `*` or by an
  `INSTALLED` file beside the binary is reported as an error; pass an explicit
  path to read that log. For a project command it reads the captured output.
- `stop_process` returns each stopped process's `finalLog` tail; `logLines`
  (default `50`, `0` omits it) bounds it.
- MCP `resources/list` also lists every application resource as
  `fonline-agent://<endpointId>/<uri>`, readable through `resources/read`.

## Profiles

A profile chooses gateway tool groups, the scopes the gateway requests at
`initialize`, and optionally which application tools or groups are generated.

| Profile | Content |
|---|---|
| `full` | Every gateway group and every scope the token grants |
| `operations` | `gateway`, `operations`, `events`, and `resources` groups with `observe` and `operate` scopes; no launch tools |

Use `operations` for running servers: `--profile operations --allow-remote --host <server> --port <port>`
with a token whose label identifies the operator. Remote hosts never receive more
than `observe` and `operate`, whatever the profile asks for.

## Launch applications

`launch` starts a role with the agent host enabled and registers the endpoints it
publishes. It needs a launch profile:

```json
{
  "schemaVersion": 1,
  "devName": "MyGame",
  "config": "MyGame.fomain",
  "defaultRole": "server_headless",
  "binarySearchDirs": ["Binaries", "Build"],
  "binaryEnvTemplate": "MYGAME_AGENT_{ROLE}_EXE",
  "roles": {
    "server_headless": {"target": "ServerHeadless", "endpoints": "app-and-embedded-clients", "defaultClientCount": 1},
    "client": {"target": "Client", "endpoints": "app"}
  }
}
```

| Key | Meaning |
|---|---|
| `devName` | The project's `FO_DEV_NAME`; a role `target` becomes the binary `<devName>_<target>` |
| `config`, `defaultSubConfigs` | `-ApplyConfig` file and sub-configs applied before the call's `subConfigs` |
| `roles` | `binary` or `target`, `endpoints` (`none`, `app`, `embedded-clients`, `app-and-embedded-clients`), `defaultClientCount`, fixed `settings`. Omitted: the standard roles `server`, `server_headless`, `client`, `client_headless`, `mapper`, `animation_viewer`, `particle_viewer`, `geometry_viewer` and `baker`; server roles expect their own host plus embedded clients |
| `binarySearchDirs`, `binaryEnvTemplate` | Where the newest matching binary is found, and an optional variable that names one explicitly |
| `nonInteractive` | Set `Common.NonInteractive` and `Common.FatalOnReportedError`; default `true` |

The gateway owns `Agent.Enabled`, `Agent.Host`, `Agent.Port 0`, a fresh
`Agent.EndpointDir` per launch, and `Agent.Tokens`. With a token configured, the
command line carries `--Agent.Tokens agent-mcp:all:$TARGET_ENV{<token variable>}`,
so the secret reaches the application only through its environment. Profiles and
call `settings` cannot set `Agent.Tokens`, `Agent.EndpointDir`, or
`Agent.EmbeddedIndex`. A server role sets `Server.AutoStartClientOnServer` to
`clientCount` and expects one endpoint per embedded client; endpoints are named
`p<processId>.server` and `p<processId>.client.<index>`. If a build compiles the
host into clients only, set the server roles' `endpoints` to `embedded-clients`.
A launch selects its first endpoint for calls without `endpointId`;
`selectEndpoint` names an application role, such as `client`, whose first
endpoint is selected instead, and `selectFirstEndpoint: false` selects none.
A recipe for a client scenario sets `selectEndpoint`, so host tools that the
server and its clients both offer reach the client by default.

Process ownership uses an independent guardian per launch: a kill-on-close job
object on Windows and a child subreaper on Linux. End of input, a termination
signal, or a hard kill of the gateway stops every owned tree. Other platforms
reject owned launches; use `--keep-processes-on-exit` there.

## Project modules

A project module defines `register(registry)`:

```python
"""MyGame tools for the Engine agent MCP gateway."""

from agent_mcp.registry import object_schema
from agent_mcp.schemas import endpoint_property


def register(registry):
    registry.set_instructions("Call mygame_wait_ready first, then mygame_walk_to.")
    registry.set_readiness(fields=["inGame"], resource="fo://mygame/state")
    registry.add_launch_recipe("smoke", description="Server with one client", arguments={"role": "server_headless", "subConfigs": ["Smoke"]})
    registry.add_profile("playtest", description="Playing tools", groups=["gateway", "events", "project"], scopes=["observe", "control"])
    registry.hide_app_tool("mygame.debug_teleport")

    @registry.tool(
        "mygame_walk_to",
        description="Walk the chosen critter to a hex and return the published state.",
        input_schema=object_schema({**endpoint_property(), "x": {"type": "integer"}, "y": {"type": "integer"}}, ["x", "y"]),
    )
    def walk_to(context, arguments):
        context.call_result(arguments, "mygame.move", {"x": arguments["x"], "y": arguments["y"]})
        return context.read_resource(arguments, "fo://mygame/state")
```

| Call | Effect |
|---|---|
| `add_tool(name, handler, ...)` or `@registry.tool(...)` | Composite or local tool in group `project` unless `group=` says otherwise; `timeout_ms=` sets the time limit of every call |
| `map_app_tool(app_name, mcp_name)`, `hide_app_tool(app_name)` | Rename or hide a generated application tool; a hidden one stays callable through `call` |
| `set_app_tool_namer(namer)` | Name generated application tools by a rule: `namer(app_name)` returns the MCP name or `None` for the default name; explicit mappings and hidden tools take precedence, and an invalid returned name fails the catalog |
| `registry.project_root` | The `--project-root` directory, set before `register(registry)` runs |
| `add_profile(name, description=, groups=, scopes=, app_tools=, app_groups=)` | Project profile selected with `--profile` |
| `set_readiness(check=None, fields=(), resource=None)` | Readiness gate: `check(context, endpoint, arguments)` returns unmet conditions, or `fields` must be truthy in `resource`, or in `status` by default |
| `add_launch_recipe(name, description=, arguments=)`, `set_launch_profile(profile)` | Named launch arguments merged under the call's own (`settings` merge by key, the call's `subConfigs` follow the recipe's), and the launch profile |
| `add_resource`, `add_prompt`, `set_instructions`, `set_actor` | MCP resources, prompts, `initialize` instructions, and actor fields |
| `add_call_observer(observer)` | `observer(record)` after every `tools/call`, for example to keep a session journal |

Registration happens before the gateway serves; afterwards the registry is only
read. Raise `InvalidArguments` for caller mistakes and `ToolFailure` for a tool
that ran and failed; host errors become tool errors automatically. Input schemas
use a validated JSON Schema subset; a schema with an unsupported keyword fails at
registration.

### Tool context

A handler receives a `ToolContext` for its own request:

| Member | Purpose |
|---|---|
| `endpoint(arguments, tool=)`, `request(arguments, method, params)` | Resolve the target endpoint; send a raw protocol request |
| `call(arguments, tool, tool_arguments, reason=, dry_run=, wait_ms=, timeout_ms=)` | Start an application tool and return its operation, waiting as the generated tools do |
| `call_result(arguments, tool, tool_arguments, timeout_ms=60000, cancel_on_timeout=True, forward_progress=True)` | Wait for the result; any other outcome is a `ToolFailure`. At `timeout_ms` the operation is cancelled on the host unless `cancel_on_timeout` is false |
| `start_operation(endpoint, tool, ...)`, `await_operation(endpoint, operation, timeout_ms, forward_progress=, cancel_on_abort=)` | The two halves of `call` for tools that interleave other work |
| `read_resource(arguments, uri)`, `wait_resource(arguments, uri, after_seq, timeout_ms)` | A resource document; a version newer than `after_seq`, reported as `{uri, seq, json, timedOut}` |
| `events(arguments, after_seq, ...)`, `next_events(arguments, cursor, topics=, limit=, wait_ms=, reset=, seek_latest=)` | Events after an explicit sequence; events after a named cursor the tool owns |
| `launch(arguments)`, `run_command(command, ...)`, `orchestrator` | Launch with cancellation; run a project command; the launch and process table |
| `cancelled`, `cancel_event`, `raise_if_cancelled()`, `sleep(seconds)` | Observe a cancellation: a flag, a `threading.Event` to wait on, and checks that raise |
| `deadline`, `remaining_ms(default=)`, `limit_deadline(timeout_ms)` | The call time limit from `timeout_ms=` or brought forward by the tool, for example to its own `timeoutMs` argument |
| `report_progress(progress, total=None, message=None)` | `notifications/progress` when the client asked for progress; returns whether it was sent |

Cancellation and time limits are cooperative. `raise_if_cancelled` and `sleep`
raise `CallCancelled` after a cancellation, which the gateway answers with no
response, and `DeadlineExceeded` once the time limit passes, a `ToolFailure` whose
payload is `{"error": "call deadline exceeded", ...}`. Every wait helper above
checks both and first cancels what it waits for: the host operation, or the
command's process tree.

`next_events` with a cursor name keeps one cursor per endpoint and name. It
starts at the oldest retained event, never moves the gateway cursor of
`next_events`, restarts at zero with `historyReset` after an application
restart, and reports `eventsDropped`. `endpoints` lists the named cursors as
`namedCursors`.

### Project commands

`run_command(command, cwd=None, env=None, timeout_ms=None, output=None,
background=False, max_output_bytes=None, label="command")` runs a list of
arguments under the same independent process owner as launches, with stdout and
stderr captured to one file:

- `cwd` and `output` must stay inside the project root; the default output file
  is in a gateway temporary directory that is removed when the gateway exits.
  `env` entries are added to the gateway environment.
- The output is read as UTF-8. The command environment sets `PYTHONUTF8=1` and
  `PYTHONIOENCODING=utf-8` unless `env` gives them, because a Python child on
  Windows otherwise writes redirected output in the locale code page; UTF-8 mode
  keeps the pipes of its own children on UTF-8 too. Other programs must write
  UTF-8 themselves.
- A foreground run waits for exit, `timeout_ms` (default `600000`), or the call
  time limit. A timeout kills the tree and sets `timedOut`; the call limit raises
  `DeadlineExceeded`, and a cancellation kills the tree and raises
  `CallCancelled`. The result carries `returnCode`, `timedOut`, `durationMs`,
  `outputPath`, and the UTF-8 `output` tail of at most `max_output_bytes`
  (default 64 KiB).
- A background run returns at once with its `processId`. It is listed by
  `processes` with its `label` as `role` and its `outputPath`, read by `logs`,
  and stopped by `stop_process`, or with the other owned trees when the gateway
  exits.

The gateway exposes no MCP tool that runs arbitrary commands: a project tool
decides which command it runs.

### Call observers

An observer receives a `CallRecord`: `request_id`, `tool`, `arguments`, the
JSON-RPC `response` (`None` for a cancelled request), the `endpoint_ids` the
call resolved, `started_at` (Unix time), `duration_ms`, `cancelled`, `annotations`
(the MCP annotations of a known tool, empty for an unknown one), `is_error`
(a JSON-RPC error or a tool result with `isError`), `error` (the JSON-RPC error),
and `payload()`, the decoded JSON of the first text content. Observers run after
the response is written; an exception in one is reported on stderr and never
changes the response.

```python
def register(registry):
    journal = []
    registry.add_call_observer(lambda record: journal.append({"tool": record.tool, "error": record.is_error, "ms": record.duration_ms}))

    @registry.tool("mygame_unit_tests", description="Run the unit tests and return their exit code and output tail.", timeout_ms=1800000)
    def unit_tests(context, arguments):
        result = context.run_command([str(context.project_root / "Binaries" / "MyGame_UnitTests")], output="Workspace/agent/unit-tests.log")
        return {"passed": result["returnCode"] == 0, "output": result["output"]}
```

Every call declares an actor: `{"via": "agent_mcp", "client": <MCP client name>}`
merged with `set_actor` and `--actor-json`. Hosts record it in their audit trail.

## Scripted runs

`agent_mcp.runner` drives the gateway from a test script and writes reports
atomically. `McpProcess.request` and `call_tool` accept `progress=callback`: the
request carries a progress token and the callback receives the parameters of
each matching `notifications/progress`. When a request times out on the client
side, the runner sends `notifications/cancelled` for it, so the gateway stops the
call. `call_args` accepts `timeout_ms`:

```python
import sys
from pathlib import Path

sys.path.insert(0, str(Path("Engine/BuildTools").resolve()))

from agent_mcp import runner

client = runner.McpProcess(runner.build_gateway_command(["--project-root", ".", "--launch-profile", "Tools/Agent/launch-profile.json"]))

try:
    runner.initialize_client(client, "mygame-smoke")
    launched = runner.call_tool(client, "fo_launch", {"recipe": "smoke"})
    endpoint = launched["endpoints"][1]
    runner.wait_ready(client, endpoint, timeout_ms=240000)
    moved = runner.call_tool(client, "fo_mygame_move", runner.call_args(endpoint, {"x": 10, "y": 12}))
    runner.verify_operation(moved, "move")
    runner.write_json_report(Path("Workspace/mygame-smoke/report.json"), {"status": "passed"})
finally:
    client.close()
```

## Validation checklist

1. `--list-tools` with the project module and profile exits `0`.
2. Against the sample host, generated tools, `wait_operation`, `next_events`, and
   MCP resources work; a wrong token yields an `Unauthorized` tool error.
3. `launch` of each role starts the newest build, its command line carries
   `$TARGET_ENV{...}` instead of the token, and `wait_ready` passes the project gate.
4. Closing stdin stops every launched tree; `processes` is empty afterwards.
5. During a long call, `ping` is answered; `notifications/cancelled` stops the call
   without a response and cancels its host operation; a call with a progress token
   receives increasing `notifications/progress`.
6. The gateway and project modules are absent from release packages.
