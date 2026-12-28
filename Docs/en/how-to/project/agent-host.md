---
layout: default
title: Embed the Agent Host in Engine Applications
locale: en
document_id: project-agent-host
permalink: /Docs/en/how-to/project/agent-host.html
---

# Embed the Agent Host in Engine Applications

Every application role that a build opts in to carries an Engine-owned agent host:
the endpoint of the [Agent Protocol](../agent-protocol.md) inside that process. This
page is the embedding guide for game projects and native extensions. It covers the
build option and its compile definitions, the `Agent.*` settings, which application
owns the host and when it starts and stops, the execution contexts of tool calls,
native registration, the `Game.Agent*` script API, managed `[AgentTool]`
declarations, embedded clients, tokens, audit,
and how to keep the host out of shipping clients. The wire contract itself is the
[generated Agent Protocol reference](../../reference/agent-protocol/index.md); AI
clients connect through the [agent MCP gateway](agent-mcp.md).

## Source paths inspected

- `Source/Common/AgentHost.h`
- `Source/Common/AgentHost.cpp`
- `Source/Common/Settings.inc`
- `Source/Client/Client.h`
- `Source/Client/Client.cpp`
- `Source/Client/Client-Agent.cpp`
- `Source/Server/Server.h`
- `Source/Server/Server.cpp`
- `Source/Server/Server-Agent.cpp`
- `Source/Server/WorkerPool.h`
- `Source/Tools/Mapper.cpp`
- `Source/Tools/Baker.h`
- `Source/Tools/BatchAppAgent.h`
- `Source/Tools/BatchAppAgent.cpp`
- `Source/Applications/BakerApp.cpp`
- `Source/Applications/ASCompilerApp.cpp`
- `Source/Applications/ManagedScriptBakerApp.cpp`
- `Source/Applications/ServerApp.cpp`
- `Source/Applications/ServerHeadlessApp.cpp`
- `Source/Scripting/ClientGlobalScriptMethods.cpp`
- `Source/Scripting/ServerGlobalScriptMethods.cpp`
- `Source/Scripting/Managed/CoreScripts/AgentTools.cs`
- `Source/Scripting/Managed/CoreScripts/Initializator.cs`
- `Source/Tests/Test_AgentHost.cpp`
- `Source/Tests/Test_AngelScriptAgentTools.cpp`
- `BuildTools/cmake/stages/Init.cmake`
- `BuildTools/cmake/stages/CoreLibs.cmake`
- `BuildTools/cmake/stages/EngineSources.cmake`
- `BuildTools/cmake/ProjectInterface.json`

## Compile the host into chosen roles

`FO_AGENT_INTERFACE_ROLES` (default empty, see the
[CMake option reference](../../reference/cmake/options.md)) lists the roles that
compile the host in, as space- or semicolon-separated `Role[:scopes]` entries:

```cmake
# Development builds; release and package jobs configure with an empty list
SetOption(FO_AGENT_INTERFACE_ROLES "Client:observe,control Server:observe,operate Mapper")
```

| Rule | Behavior |
| --- | --- |
| Roles | `Client`, `Server`, `Mapper`, `Viewers` and `Baker`. An unknown role, an unknown scope or a role listed twice aborts configuration. |
| Scopes | `observe`, `control`, `develop` and `operate`, comma-separated. An entry without scopes gets all four. `observe` is always added, because identity, status and events need it. |
| Dependencies | `Mapper` and `Viewers` are built on the client library, whose agent code is the `Client` role; listing either without `Client` aborts configuration. |
| Platforms | Windows, Linux and macOS only. Elsewhere configuration prints `Agent interface: disabled on this platform` and every define stays `0`. |
| Empty list | No define is set and no host code is linked. |

Configuration sets `FO_HAVE_AGENT_INTERFACE`, `FO_HAVE_AGENT_<ROLE>` (`0` or `1`) and
`FO_AGENT_<ROLE>_SCOPES` (the scope bit mask: observe `1`, control `2`, develop `4`,
operate `8`) for `CLIENT`, `SERVER`, `MAPPER`, `VIEWERS` and `BAKER`. Native code tests
the role define, never the option. `AgentLib` (`Source/Common/AgentHost.*`) is linked
into the client, server and baker libraries only for their listed roles.

The build cap is the release guarantee: a role registers no tool and no resource whose
scope exceeds its compiled mask, and the runtime settings can only narrow it. `Mapper`
and `Viewers` require the `Client` role, whose library carries the host. The `Baker` entry
sets its defines and links the library into the batch applications, see
[Batch applications](#batch-applications).

## Configure it with the `Agent.*` settings

The `Agent` settings group belongs to the client and server setting sets. A project
main config that lists settings must declare the whole group explicitly, otherwise the
config baker logs `Uninitialized server setting Agent.<Name>` and
`Uninitialized client setting Agent.<Name>` and fails with `Main config baking error`:

```ini
Agent.Enabled = False
Agent.Host = 127.0.0.1
Agent.Port = 0
Agent.PortStride = 1
Agent.EmbeddedIndex = 0
Agent.EndpointDir =
Agent.Tokens =
Agent.Scopes = observe control develop operate
Agent.AuditFile =
Agent.AuditEveryCall = False
Agent.OperateCallsPerMinute = 30
Agent.MaxConnections = 4
Agent.MaxQueuedOperations = 64
Agent.MaxRunningOperations = 32
Agent.MaxEvents = 2048
Agent.ReportFile =
```

| Setting | Meaning |
| --- | --- |
| `Agent.Enabled` | Starts the host when the build compiled the role in. |
| `Agent.Host` | Bind address. Any address beyond loopback requires `Agent.Tokens`. |
| `Agent.Port`, `Agent.PortStride` | `0` selects a free port reported through the endpoint file; a fixed port is offset for embedded clients. |
| `Agent.EmbeddedIndex` | Read only. The server sets it for its embedded clients; `0` elsewhere. |
| `Agent.EndpointDir` | Directory for `<role>-<pid>.json` (`client-<pid>-<index>.json` for embedded clients) with the address and identity; empty writes none. |
| `Agent.Tokens` | Access tokens, see below. Empty admits loopback peers with the whole cap. |
| `Agent.Scopes` | Runtime scope cap; must keep `observe`, and only narrows the build cap. `all` is accepted. |
| `Agent.AuditFile` | Append-only JSON lines journal of audited calls. |
| `Agent.AuditEveryCall` | Audit every tool call, not only `develop` and `operate` calls. |
| `Agent.OperateCallsPerMinute` | `operate` calls one token label may start per minute, dry runs included; `0` removes the limit. |
| `Agent.MaxConnections` | Positive limit of open connections. A connection closed by its peer frees its slot at once; at the limit the host waits up to 500 ms for a closing connection before it refuses a new one with `-32002` (`Too many agent connections`). |
| `Agent.MaxQueuedOperations`, `Agent.MaxEvents` | Positive host limits. |
| `Agent.MaxRunningOperations` | Positive limit of started and unfinished operations, such as asynchronous script tools. At the limit a new `MainLoop` or `Worker` call fails with `-32002` (`Too many running operations`), while `Immediate` tools such as `app.status` and `app.log` stay callable. |
| `Agent.ReportFile` | Run report of the batch applications of the `Baker` role; empty writes none. See [Batch applications](#batch-applications). |

Relative `Agent.EndpointDir`, `Agent.AuditFile` and `Agent.ReportFile` paths resolve against
`Common.UserWritablePath`. The [settings reference](../../reference/script-api/settings.md)
has the generated descriptions.

## Host ownership per application

| Application | Created | Started | Stopped and released |
| --- | --- | --- | --- |
| Client (`ClientEngine`) | Before the modules initialize, so `ClientInitHook` and module initialization register their tools | After the modules, right before the client reports itself started | Released in `ClientEngine::Shutdown` after `OnFinish` and the deferred teardown pass |
| Mapper (`MapperEngine`) | In the mapper constructor of `ClientEngine`, with the `Mapper` role and its scope mask | At the end of the `MapperEngine` constructor | With the client engine |
| Animation, particle and geometry viewers | After the viewer is created, through `ClientEngine::StartViewerAgentHost`, which also takes the viewer's preview target as the `frontend.capture` source, with the `Viewers` role; the engine is constructed with `ClientAgentRole::Viewer`, so its scripts see no host and register nothing | Right after the viewer registers its tools; the host reports itself ready with `Viewer is running` | With the client engine; the viewer frame dispatches main-loop calls before drawing |
| Server (`ServerEngine`), in every server application | In the constructor | In `InitDoneJob`, after the worker pool resumes; the host reports itself ready with `Server is running` | Stopped in `Shutdown` with the network listeners, before `OnFinish`; released after `OnFinish`, before the script teardown |
| Client embedded into a server process | Like a client, with `Agent.EmbeddedIndex` set by the server | Like a client | Like a client |
| Baker | By `BatchAppAgent` after the settings load, with the `Baker` role, only when `Agent.Enabled` is set | Right after its tools, before the bake; ready with `Baking` | In `BatchAppAgent::Finish` after the `baker.finished` event, before `exit_app` |

Built-in tools by host:

| Tools | Hosts | Scope | Meaning |
| --- | --- | --- | --- |
| `app.info`, `app.status` | Every host | `observe` | Identity, readiness, queues and the latest event sequence. |
| `app.log` | Every host | `observe` | Up to 256 latest log lines since the host started; `limit` and a minimum `level` (`info`, `warning`, `error`). |
| `app.settings` | Every engine application host | `observe` | Current setting values, all or by `prefix` or `names`; `Server.DbStorage` and names containing a `Common.SecretSettingTokens` entry read `***`. |
| `app.quit` | Client, mapper and viewers (`control`, not embedded clients); server (`operate`) | `control`/`operate` | Requests the ordinary shutdown; destructive and supports `dryRun`. A role whose build cap lacks the scope has no such tool. |
| `frontend.capture` | Client, mapper and viewers | `observe` | Last complete frame of the scene render target as PNG (the preview target in the viewers; ImGui panels are never included), averaged down to `maxSide` (default 1024, `0` keeps the size); inline as `dataBase64` up to 600 KiB, or written to a relative `.png` `path` under `Common.UserWritablePath`. Fails under the null renderer (`Render.NullRenderer`, which a headless server sets for its embedded clients), whose targets stay blank. |
| `frontend.window`, `frontend.window_set` | Client, mapper and viewers | `observe`, `control` | Window size, screen size, position, focus and fullscreen state; resize, move, fullscreen or minimize. |
| `frontend.input` | Client roles, embedded clients included | `control` | Up to 64 `mouseMove`, `mouseDown`, `mouseUp`, `click`, `wheel`, `keyDown`, `keyUp`, `key` (a `KeyCode` name) and `text` events fed in order to `ClientEngine::ProcessInputEvent`, so they work in unfocused and embedded windows. Input to an embedded client first makes its window the active one, as a player's click on its tab does; otherwise the client would drop its GUI focus and held input on the next frame. |
| `client.state` | Client and mapper | `observe` | Connection, current map, chosen critter and screen. |
| `client.render_scene` | Standalone client with `ClientNetwork.RequireInterthreadTransport` | `develop` | Draw a detached scene from baked resources without connecting, entering a map or drawing the interface. |
| `mapper.maps`, `mapper.open`, `mapper.select`, `mapper.place`, `mapper.delete`, `mapper.save`, `mapper.export` | Mapper | `observe`, `control` (`save`, `export`: `develop`) | Loaded maps and selection (`includeFiles` lists every declared map); show or load a map by name; set, extend, reduce or clear the selection by ids; place an item, critter or tile from a prototype; delete by ids or the selection; save the shown map, optionally under a new name; export the shown map's text, normalized as a save writes it, to a relative `path` with a map file extension under `Common.UserWritablePath`, leaving the map's file, name and unsaved state unchanged. |
| `viewer.state`, `viewer.select` | Animation, particle and geometry viewers | `observe`, `control` | The viewer's selection and view options; select a critter and an animation, a particle resource, or a picture, or a prototype with a map direction index (`dir`, below the map's direction count) and an angle index; the geometry viewer's state reports the direction in degrees. |
| `server.status`, `server.players`, `server.maps`, `server.entity` | Server | `observe` | See below. |
| `baker.status`, `baker.cancel` | Baker | `observe`, `control` | State of the run (`running`, `succeeded`, `failed`, `cancelled`), stage, bake order, finished packs and report file; cancel stops the bake with a failure at the next stage or bake order boundary, is destructive and supports `dryRun`. |

For `client.render_scene`, start a separate client with a real renderer, a private
`Common.UserWritablePath` and no automatic login. The tool refuses to render if a connection
is pending or active, a world is loaded or the null renderer is enabled. It accepts
a `frame` number (0–999999) and a `scene` object. The main loop draws the scene,
writes `scene-<frame>.png` under the writable directory and returns `frame`,
`width`, `height` and `path`. Use a new number per capture. The detached view is
destroyed before the call completes.

- Set `proto` to a baked map name, `center` to a pair of hex coordinates and `zoom`
  to 600–5000 per mille. Supply the removed static item IDs in `removed`. The client
  loads the remaining static objects and hides roofs and editor overlays.
- Optional `lighting` contains `map` and `global` arrays. Each holds red, green and
  blue (0–255) followed by light capacity (0–100), as passed to `MapView::SetDayColors`.
- Supply visible `items` and `critters` as arrays. Each entry has a prototype name
  `proto`, a `hex` pair, an `offset` pair in pixels and a facing `dir` in whole degrees
  from 0 to 359.
  Items add the boolean `static` and the picture name `pic`. For an animated sprite
  sheet, an optional `phase` selects a position in thousandths (0–999) for its
  direction. Other sprite types reject this field.
- Critters add `model`, boolean `player`, `elevation`, `scale` in per mille (zero uses
  the default), `speed` in model space (negative for backward motion) and `phase`
  in thousandths of the animation cycle (0–999). The usual animation resolver selects
  the pose and may prescribe a fixed position of its own. Use an empty image or model
  name for the prototype default. Overrides must already occur on baked prototypes.
- For a moving player, keep the gaze in `dir` and optionally give the direction
  of travel in `moveDir` (integer degrees from 0 to 359). This requires `player`
  set to true, a nonzero `speed` and no `animation`. On 3D models with independent
  body rotation and backward motion, a negative speed turns the body 180° away
  from the direction of travel. Other models keep their usual facing. If any
  critter supplies `moveDir`, check for `sampledMoveDir: true` in the response.
  This confirms support for the field even when a model cannot turn independently.
- Set a critter's optional `animation` object to sample a one-shot action at `phase`.
  Use the project's `CritterStateAnim` number for `state` (zero lets the project select
  it) and a nonzero `CritterActionAnim` number for `action`. This takes priority over
  the movement pose. Unknown enum values fail the call.
- A project can set `ClientEngine::ApplySceneAppearance` during client initialization.
  The handler receives a detached copy of the properties after `traits` and a list
  of resolved equipment slots and prototypes before the critter enters the view.
  Use only public presentation properties. Reject incompatible input with
  `SceneAppearanceException` to return a failed operation without stopping the client.
  Optional `visualLayers` contains exactly `MODEL_LAYERS_COUNT` integers from 0 to
  65535. Optional `visualStyle` is a nonempty string of up to 128 bytes. Missing
  fields arrive as an empty vector or string. Validate combinations and style
  names against project content. The tool rejects either field without a handler.
  When using these fields, require `sampledAppearance: true` in the response.
- For a rider, add a `mount` object with exactly two integer fields, for example
  `{"row":0,"seat":2}`. Set `row` to the carrier's zero-based index in the final
  `critters` array after filtering. Either order is valid. Set `seat` to a number
  from 0 to 255, unique on that carrier. The carrier cannot itself have a mount.
  Give the rider zero `speed` and omit `moveDir`. An explicit `animation` can still
  sample an action after mounting.
- Use 3D models for both participants and the prototype's own model for the carrier.
  Leave attachment and sprite hiding to the tool. Keep `traits` consistent with
  `player`. A 3D client rejects an isolated `IsAttached` flag even in a scene
  without declared mounts.
- Register `ClientEngine::ApplySceneMount` to handle these requests. For each
  participant it receives the prototype, detached properties after appearance
  selection, an optional rider seat and a list of occupied seats. For the carrier
  the optional is empty. Return one bone name per occupied seat in the supplied
  ascending order. Each must resolve to a seat and a bone on the carrier model,
  with a distinct joint per seat. For a rider the optional contains its seat,
  including zero, and the list is empty. Apply the project's seating properties
  and return an empty vector. Validate roles, prototypes and seat assignments
  against project data. Missing support or an invalid attachment fails the call.
- After drawing and before writing the PNG, the client checks the links, child
  models and seat bones. Every successful response includes `sampledMounts`,
  the integer count of mounted riders, zero for an unmounted scene. Older clients
  may ignore the mount field. When requesting mounts, discard the image unless the
  count matches the number of submitted riders exactly. This count cannot reveal
  an omitted rider or prove that a participant is in the camera's view.
- A critter's `equipment` array contains `slot` and `proto` pairs. Its `traits` object
  maps public synchronized or immutable common enum and boolean property names to
  integers (0 or 1 for booleans and 0–65535 for enum values). Send only the data authorized for the picture.
  Development calls are audited. Do not pass account information or private inventory.

The mapper and the viewers expose editing through their semantic tools instead of
`frontend.input`, because their ImGui panels read the platform input directly.

The three server entity tools run in the agent job,
take each entity's cover themselves and skip entities destroyed after the registry
snapshot. `server.players` and `server.maps` accept an optional `limit` (default 200,
at most 5000) and report `total` and `truncated`. `server.players` returns no
connection addresses. `server.entity {id}` returns the type, name, proto and
non-default text properties of one entity, with values of properties whose names
contain a `Common.SecretSettingTokens` entry replaced by `***`; an unknown or
destroyed entity fails the operation. Between stop and
release a server host accepts no calls, but `OnFinish` handlers may still publish
resources and events into it.

`server.status` returns `sessionState`, `simulationPaused`, `stats` (sampled every second,
`null` before the first sync point) and `recentScriptOverruns`. At every sync point the
server takes the script overruns its backends recorded and, with a host, publishes a
`server.script_overrun` event with `entry`, `count`, `maxExecutionMs`, `maxLockWaitMs` and
`uptimeMs`. The log reports the same overruns independently, with repeats summarized per window
(see [Managed C#](../scripting/managed-csharp.md)). `recentScriptOverruns` keeps the latest
16 of these objects, oldest first.

When `Agent.Enabled` is set but the build lacks the role, the client and the mapper
throw `AgentInterfaceException` at startup
(`Agent.Enabled is set, but this build does not compile the agent interface into the client role`,
or `... into the mapper role`), because an agent would otherwise wait for an endpoint
that never appears. The server logs
`Agent.Enabled is set, but this build does not compile the agent interface into the server role`
and continues, because the setting may target the hosts of its embedded clients. The
animation, particle and geometry viewers throw `AgentInterfaceException` (`Agent.Enabled is set, but this build does not compile the agent interface into the viewers role`)
when `Agent.Enabled` is set but the build lacks the `Viewers` role.

## Batch applications

The Baker, ASCompiler and ManagedScriptBaker belong to the `Baker` role. Each creates a
`BatchAppAgent` after `InitApp` and calls `BatchAppAgent::Finish` before every
`exit_app`, because `exit_app` runs no destructors:

- With `Agent.ReportFile` set, the application writes a run report in JSON lines: a
  `report` header with the application identity, `event` lines shaped like host events,
  and one `result` line with `success`, `status` (`succeeded`, `failed` or `cancelled`),
  the diagnostic counts and a `summary` (`application`, `failure`, `bakeOutput` and, for
  the Baker, the `bakingReport` path of its detailed baking report). Every line is flushed
  when written; a report without a `result` line belongs to a run that is still going or
  a process that ended abnormally.
- Log lines of the form `file(line[,column]): error|warning [code]: text`, which the
  script compilers and the C# compiler print, become `diagnostic` events, each distinct
  diagnostic once; other warnings and errors become `app.log` events.
- A native baker, a project baker created in `SetupBakersHook` included, reports a
  finding of its own with `BakingContext::ReportDiagnostic(file, line, severity, code, text)`
  (`BaseBaker::ReportDiagnostic` in a baker class). It logs the line in that form at the
  `warning` or `error` level, so it becomes a `diagnostic` event and enters the result
  counts, and adds the `Diagnostics.Warnings` or `Diagnostics.Errors` counter of the baker
  to the baking report. `line` `0` names the whole file and `code` may be empty; a file
  or text with a line break, a negative line or a code with spaces or colons throws.
  Reporting an error does not stop the bake: the baker still throws when it cannot
  produce its output.
- The Baker with `Agent.Enabled` also serves a live host with `baker.status`,
  `baker.cancel`, `app.log` and `app.settings`, and publishes `baker.progress` at every
  stage (`prepare`, `bake` per order, `validate`, `finalize`) and `baker.finished` at the
  end. `MasterBaker::SetProgressCallback` reports the stages and polls about every
  100 ms while asynchronous packs bake, so main-loop calls keep running; a cancelled
  bake fails before it writes `Resources.build-hash`, so the next bake redoes the work.
- The script compilers only write the report. ManagedScriptBaker, whose compilation takes
  minutes, records its stages there as `baker.progress` with `BatchAppAgent::ReportProgress`:
  `metadata` and `scripts` for each pack, then `compile Server`, `compile Client` and
  `compile Mapper` for each target it rebuilds. A baker names such a long step with
  `BakingContext::ReportStep(step)`; the context passes it to the `Step` callback of
  `BakingContextOptions` and ignores it without one.
- A build without the `Baker` role throws `AgentInterfaceException` when `Agent.ReportFile`
  is set, and in the Baker also when `Agent.Enabled` is set.

The gateway reads a report with `fo_report`, and its `baker` launch role starts the Baker
with the host enabled; see [Agent MCP gateway](agent-mcp.md). Test runs of
`<ProjectDevName>_UnitTests` write their machine-readable report with the Catch2 JSON
reporter (`--reporter JSON::out=<file>`) instead of a run report.

## Execution contexts

Each tool declares where its handler runs:

| Execution | Runs on | Use for |
| --- | --- | --- |
| `Immediate` | The connection thread | Thread-safe reads of host-owned or published state only. |
| `MainLoop` | The owner thread inside `AgentHost::DispatchMainLoop` | Anything that touches engine state or scripts. Every script tool runs here. |
| `Worker` | The host worker thread | Long native work that touches no engine state. |

On the client, `ClientEngine::MainLoop` calls `DispatchMainLoop` once per frame
before `OnLoop`, between script calls; the mapper does the same in
`MapperEngine::MapperMainLoop`, after its deferred teardown pass. On the server, main-loop calls run in a worker
pool job of type `WorkerJobType::Agent`. `AgentHost::SetMainLoopWakeup` wakes that job
when a call or an audit record is queued, so it needs no polling; the job runs inside
the pool's synchronization context like other server jobs, and the pool never holds
it, so agents keep working while the simulation is paused. The server's main worker is
not used, because it drives the synchronization handshake that main-loop calls would
wait on.

## Register tools natively

A native extension reaches the host through `ClientEngine::GetAgentHost()` or
`ServerEngine::GetAgentHost()`, which exist only when the role define is `1` and return
null while the host is disabled. Register from `ClientInitHook` or `ServerInitHook`
(see [native extension hooks](../../reference/native-extension/hooks.md)):

```cpp
#include "Common.h"

#include "Client.h"

FO_BEGIN_NAMESPACE

///@ EngineHook
FO_SCRIPT_API void ClientInitHook(ptr<ClientEngine> client);

void ClientInitHook(ptr<ClientEngine> client)
{
#if FO_HAVE_AGENT_CLIENT
    nptr<AgentHost> host {client->GetAgentHost()};

    if (host) {
        AgentToolDesc desc {};
        desc.Name = "project.connected";
        desc.Title = "Connection state";
        desc.Description = "Whether this client is connected to its server";
        desc.Group = "project";
        desc.Scope = AgentScope::Observe;
        desc.Execution = AgentExecution::MainLoop;
        desc.ReadOnly = true;
        desc.Idempotent = true;

        host->RegisterTool(std::move(desc), [client](const AgentCall&) -> optional<AgentToolResult> {
            return AgentToolResult {.Success = true, .ResultJson = client->IsConnected() ? "true" : "false", .Error = {}};
        });
    }
#else
    ignore_unused(client);
#endif
}

FO_END_NAMESPACE
```

| `AgentHost` method | Contract |
| --- | --- |
| `RegisterTool(desc, handler)` | Valid name, exactly one scope within the build cap, an object input schema (empty accepts any object). A duplicate name throws. A handler that returns an empty result leaves the operation running. Tools stay registered until the host is released. |
| `RegisterResource(desc)` | Declares a URI readable through `resources/read`; `PublishResource(uri, json)` replaces its content. |
| `PushEvent(topic, dataJson)` | Appends one event with a JSON payload to the journal. |
| `ReportProgress(operationId, progress, message)` | Updates a running operation. |
| `CompleteOperation(operationId, result)` | Ends a running operation exactly once; a second completion throws. |
| `CancelOperation(operationId, message)` | Ends a running operation as `cancelled` with the message as its error. Only an operation the peer asked to cancel may end so; without the request it throws, and a handler that gives up by itself fails the operation instead. |
| `IsCancelRequested(operationId)`, `GetCallInfoJson(operationId)` | Let a long handler stop early and read the call it serves. |
| `SetReady(ready, detail)` | Reported by `app.status` and `app.lifecycle` events. |
| `SetAuditHandler(handler)`, `SetCallPolicy(policy)`, `SetMainLoopWakeup(wakeup)` | Only before `Start`; each throws afterwards. The audit handler receives each audit record on the owner thread. The call policy runs on a connection thread for every validated call and returns an empty string to admit it or the reason to refuse it, see [Tokens and audit](#tokens-and-audit). |

Registration throws `AgentInterfaceException` with the offending name. Every handler
must capture only state that lives as long as the host.

## Register tools from scripts

The client and server roles export the same methods. The server forms take
`ptr<ServerEngine> server` instead of `ptr<ClientEngine> client`:

```cpp
bool Client_Game_AgentAvailable(ptr<ClientEngine> client); // ///@ ExportMethod GlobalGetter: Game.AgentAvailable
void Client_Game_AgentRegisterTool(ptr<ClientEngine> client, string_view name, string_view descriptorJson, ScriptFunc<void, uint64_t, string> handler);
void Client_Game_AgentRegisterResource(ptr<ClientEngine> client, string_view uri, string_view descriptorJson);
void Client_Game_AgentPublishResource(ptr<ClientEngine> client, string_view uri, string_view json);
void Client_Game_AgentPushEvent(ptr<ClientEngine> client, string_view topic, string_view dataJson);
void Client_Game_AgentReportProgress(ptr<ClientEngine> client, uint64_t operationId, float32_t progress, string_view message);
void Client_Game_AgentCompleteOperation(ptr<ClientEngine> client, uint64_t operationId, string_view resultJson);
void Client_Game_AgentFailOperation(ptr<ClientEngine> client, uint64_t operationId, string_view error);
void Client_Game_AgentCancelOperation(ptr<ClientEngine> client, uint64_t operationId, string_view message);
bool Client_Game_AgentIsCancelRequested(ptr<ClientEngine> client, uint64_t operationId);
string Client_Game_AgentGetCallInfo(ptr<ClientEngine> client, uint64_t operationId);
void Client_Game_AgentSetReady(ptr<ClientEngine> client, bool ready, string_view detail);
string Client_Game_AgentGetStatus(ptr<ClientEngine> client);
```

- `Game.AgentAvailable` is `true` only when the role is compiled in and the host
  exists; AngelScript reads this global getter as `AgentAvailable`. Every other method throws `AgentInterfaceException`: with
  `Agent interface is not compiled into the client role of this build` (or `server`)
  when the role is absent, and with
  `Agent host is not enabled in this application (Agent.Enabled) or is already released by client shutdown`
  (or `server shutdown`) when the host is not there.
- Script tools always run as `MainLoop`. The descriptor is a JSON object with the keys
  `title`, `description`, `group`, `inputSchema`, `scope`, `readOnly`, `destructive`,
  `idempotent` and `supportsDryRun`; resource descriptors accept `name`,
  `description` and `scope`. Unknown keys throw.
- The handler receives the operation id and the validated arguments object as JSON
  text, and must finish the operation with `Game.AgentCompleteOperation` or
  `Game.AgentFailOperation`, in the same call or later. A handler that throws fails
  its operation with `Script tool handler failed`.
- A handler that sees `Game.AgentIsCancelRequested` and stops because of it ends the
  operation with `Game.AgentCancelOperation`, which the peer reads as `cancelled`. The
  method throws for an operation without a cancel request, so a failure is never
  reported as a cancellation.
- `Game.AgentGetCallInfo` returns `operationId`, `tool`, `arguments`, `actor`,
  `reason`, `token` (the label) and `dryRun`.
- The server reports itself ready when it starts. Client scripts call
  `Game.AgentSetReady` when their own conditions hold.

```angelscript
#if SERVER

[[ModuleInit]]
void InitAgentTools()
{
    if (!AgentAvailable) {
        return;
    }

    Game.AgentRegisterTool("project.ping", "{\"title\":\"Project ping\",\"scope\":\"observe\",\"readOnly\":true,\"idempotent\":true}", OnAgentPing);
}

void OnAgentPing(uint64 operationId, string argumentsJson)
{
    Game.AgentCompleteOperation(operationId, "{\"pong\":true}");
}

#endif
```

## Declare tools with attributes in Managed C#

A static method of a managed role assembly becomes a tool through `[AgentTool]`.
The role is the assembly the method compiles into, so `#if CLIENT`, `#if MAPPER` or
`#if SERVER` chooses it; a declaration outside these blocks becomes a tool of every role
whose host is running. `Initializator.Initialize` validates every declaration before the module
initializers run, also in builds without the host, and registers the tools after
them when `Game.AgentAvailable` is `true`.

```csharp
#if SERVER

public static class ProjectAgentTools
{
    [AgentTool("project.online", Title = "Online players", Group = "project", ReadOnly = true, Idempotent = true)]
    internal static int Online() => Game.GetOnlinePlayers().Count;

    [AgentTool("project.log", AgentToolScope.Develop, Group = "project")]
    internal static void Log([AgentToolArg("Line written to the server log")] string text) => Game.Log(text);

    [AgentTool("project.disconnect_all", AgentToolScope.Operate, Destructive = true, SupportsDryRun = true)]
    internal static int DisconnectAll(AgentToolCall call)
    {
        List<Player> players = Game.GetOnlinePlayers();

        if (!call.DryRun) {
            foreach (Player player in players) {
                player.Disconnect();
            }
        }

        return players.Count;
    }
}

#endif
```

- `AgentToolAttribute(name, scope)` sets the scope, `Observe` by default, and the
  descriptor fields `Title`, `Description`, `Group`, `ReadOnly`, `Destructive`,
  `Idempotent` and `SupportsDryRun`.
- Parameters build the input schema: `bool`, `string`, enums (their names),
  `float`/`double` and integer types, whose range becomes `minimum`/`maximum`;
  64-bit ranges stop at `2^53 - 1`. A parameter with a default value is optional,
  and other arguments are refused. `[AgentToolArg(description)]` adds a description
  and may narrow `Minimum`/`Maximum` inside the type range.
- A parameter of type `AgentToolCall` receives the call instead of an argument:
  `OperationId`, `Reason`, `TokenLabel`, `DryRun`, `ActorJson`,
  `IsCancelRequested`, `ReportProgress`, `CancellationToken`, `ThrowIfCancelRequested`
  and `WaitUntilAsync`.
- `AgentToolCall.CreateDetached(dryRun, reason)` makes a call that serves no host
  operation, so a gameplay test or a tool composing other tools runs a tool method
  in-process, also where no host runs. `RequestCancel()` asks it to stop as a peer's
  cancel request does and signals its `CancellationToken` at once; only a detached call
  accepts it. Its `ReportProgress` only records `Progress` and `ProgressMessage`, which
  every call keeps, and `IsDetached` tells the two kinds apart.
- The return value is serialized with `System.Text.Json` and camelCase member names,
  like the rest of the protocol; `void` gives `null`. A
  `Task` or `Task<T>` keeps the operation running until it finishes, and every `await`
  that yields resumes on a later engine frame.
- `AgentToolException` fails the operation with its message as an expected outcome.
  An `OperationCanceledException` after a cancel request ends it as `cancelled`. Any
  other exception, one thrown while the result is serialized included, fails it with
  its message and still reaches the script error report once, on both the synchronous
  and the asynchronous path.
- `CancellationToken` is signalled on the first frame that sees the cancel request, so
  `await task.WaitAsync(call.CancellationToken)` stops an awaited engine event with it.
  `ThrowIfCancelRequested()` checks the request at once.
- `WaitUntilAsync(condition, timeoutMs, progressMessage)` checks the condition at once
  and then once per frame, on the client, the mapper and the server alike. It throws
  `OperationCanceledException` on a cancel request and `AgentToolException`
  (`Timed out after <timeoutMs> ms[: <progressMessage>]`) at the timeout, and reports the
  progress message at most once per second while it waits. It cannot run inside a
  synchronous script callback.
- Game state may change during any `await`: a tool reads its targets again after every
  `await` and ends with `AgentToolException` when one is gone or changed, instead of
  acting on a stale or destroyed entity.
- Instance, generic and by-reference declarations, other parameter types,
  `ValueTask`, bounds outside the type and duplicate names stop initialization with
  `InvalidOperationException` naming the method.

## Embedded clients

A server application that runs clients in its own process gives each of them a
one-based `Agent.EmbeddedIndex` before `ClientStartupSettingsHook`. With a fixed
`Agent.Port`, client `N` listens on `Agent.Port + N * Agent.PortStride`; the server keeps
`Agent.Port`. With `Agent.Port = 0` every host takes a free port and writes its own
endpoint file. The Engine owns this assignment, so a project startup hook does not
compute agent ports.

## Tokens and audit

- An `Agent.Tokens` entry is `label:scope,scope:secret`. The secret is the last field
  and may contain colons; errors name only the label. Keep secrets in
  `$TARGET_ENV{NAME}` or `$TARGET_FILE{path}`, which resolve only on the target host
  (see [Security and Secrets](../release/security-and-secrets.md)).
- A session gets the token scopes intersected with `Agent.Scopes`, the build cap, and
  the scopes it requested.
- `develop` and `operate` calls are always audited before they run; with
  `Agent.AuditEveryCall` every call is. Records reach the log, `Agent.AuditFile`, the
  `app.audit` event topic, and the native audit handler. Arguments whose keys match
  `Common.SecretSettingTokens` are masked.
- If the audit file cannot be written, the call fails with error `-32005`
  (`Audit record could not be written; call cancelled`) and never runs.
- A native call policy installed with `AgentHost::SetCallPolicy` before `Start` sees
  each call after its arguments pass the schema, together with the tool descriptor,
  and may refuse it with a reason: the call fails with `-32003`
  (`Call denied by policy: <reason>`) and never runs. The policy runs on a connection
  thread, so it reads only state it synchronizes itself. An exception thrown by the
  policy closes the connection and the call does not run. A server project installs
  the policy from `ServerInitHook` through `ServerEngine::GetAgentHost`.
- Each token label may start `Agent.OperateCallsPerMinute` `operate` calls per minute;
  a further call fails with `-32006` (`Operate rate limit of <n> calls per minute reached`).
  Calls without a token share the empty label. A call that is later refused with
  `-32005` or `-32002` never ran and gives its slot back.
- A refused call that would be audited leaves a `denied` record with the error instead
  of a `call` record.

## Keep the host out of shipping clients

Configure release, store and package builds with a `FO_AGENT_INTERFACE_ROLES` value
that omits `Client`, or with an empty value. `Agent.Enabled` alone is not enough: it
leaves the transport in the binary. A server may keep its role with a narrow cap
such as `Server:observe,operate`, tokens and `Agent.AuditEveryCall = True`.

Every binary that links the host carries the build marker
`FONLINE-AGENT-INTERFACE roles=<Role>=<mask>+...;` with the configured roles and their
scope masks (observe `1`, control `2`, develop `4`, operate `8`); the host also reports
it as `buildMarker` in its identity. `BuildTools/agent_release_guard.py` checks both
ends of a release job:

```bash
# Before the build: the configuration may carry at most these roles
python BuildTools/agent_release_guard.py config --cmake-cache Build/Release/CMakeCache.txt --allow none
python BuildTools/agent_release_guard.py config --cmake-cache Build/Server/CMakeCache.txt --allow "Server:observe,operate"

# After packaging: no host in a shipping client, exactly the declared roles on the server
python BuildTools/agent_release_guard.py binaries Packages/Client --expect none
python BuildTools/agent_release_guard.py binaries Packages/Server --expect "Server:observe,operate"
```

`binaries` scans executables and shared libraries (`.exe`, `.dll`, `.so`, `.dylib`,
`.wasm` and extensionless ELF or Mach-O files) below each path. With `--expect none` it
also fails on the protocol text `fonline-agent/1` without a marker. Paths that hold no
binary at all fail too, so a mistyped package directory cannot pass. Exit code `0` passes,
`1` reports problems, `2` is an invalid invocation; `--json` prints the result.

The bake and the binary stay consistent at start: a host refuses every tool a script
declares above its build cap, so a bake with `develop` tools fails the start of a server
built with `Server:observe,operate`. A binary without a host accepts any bake, because
without a host the declarations reach nobody; keep tool sources out of shipping bakes
with the project baking profile.

## Validation checklist

- Development configurations list the intended roles; shipping client configurations
  omit `Client`, and their builds report `Game.AgentAvailable == false`.
- Every main config that lists settings declares the `Agent` group.
- Project tools use the narrowest scope, validate their arguments through the input
  schema, act through ordinary game paths, and finish every operation they start.
- Non-loopback hosts have tokens whose secrets come from target directives.
- The Engine unit tests in `Source/Tests/Test_AgentHost.cpp` pass, the AngelScript
  ones in `Source/Tests/Test_AngelScriptAgentTools.cpp` pass where that backend is built, and
  `python BuildTools/agent_client.py --endpoint-dir <dir> call app.status` reaches each
  enabled role of a running build.
