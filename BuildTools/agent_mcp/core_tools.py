"""Gateway tools: endpoints and readiness, generic calls and operations, events, resources and launches."""

from __future__ import annotations

import time
from pathlib import Path
from typing import Any

from agent_client import read_endpoint_file, EndpointFileError
from agent_mcp.app_tools import FAILED_STATUSES, resource_uri
from agent_mcp.context import ToolContext
from agent_mcp.registry import InvalidArguments, ToolRegistry, ToolResult, object_schema
from agent_mcp.reports import MAX_EVENT_LIMIT, ReportError, read_run_report
from agent_mcp.schemas import call_properties, endpoint_property, event_properties, readiness_properties
from agent_mcp.launch import DEFAULT_FINAL_LOG_LINES
from agent_mcp.session import DEFAULT_READY_TIMEOUT_MS, MAX_POLL_INTERVAL_MS, MAX_WAIT_MS


READ_ONLY = {"readOnlyHint": True, "openWorldHint": False}
OPERATION_ID = {"operationId": {"type": "integer", "minimum": 1, "description": "Operation id returned by a tool call."}}


def register_core_tools(registry: ToolRegistry) -> None:
    target = endpoint_property()

    def add(group: str, base_name: str, handler: Any, description: str, properties: dict[str, Any], required: list[str] | None = None,
            annotations: dict[str, Any] | None = None) -> None:
        registry.add_tool(
            registry.core_name(base_name),
            handler,
            description=description,
            input_schema=object_schema(properties, required),
            annotations=annotations,
            group=group,
        )

    add("gateway", "endpoints", tool_endpoints, "List registered endpoints with identity, selection, cursor and catalog size; tokens are never shown.",
        {"probe": {"type": "boolean", "description": "Initialize every endpoint to check that it answers."}}, annotations=READ_ONLY)
    add("gateway", "connect", tool_connect,
        "Register and select an endpoint by endpoint file or loopback host and port, or select a registered one; returns its identity.",
        {**target, "endpointFile": {"type": "string", "minLength": 1}, "host": {"type": "string", "minLength": 1},
         "port": {"type": "integer", "minimum": 1, "maximum": 65535}, "select": {"type": "boolean", "description": "Default true."}})
    add("gateway", "discover", tool_discover,
        "Register the endpoint files of running hosts in a directory or a launched process; filter by role, pid and embedded index.",
        {"directory": {"type": "string", "minLength": 1}, "processId": {"type": "integer", "minimum": 1},
         "role": {"type": "string", "minLength": 1}, "pid": {"type": "integer", "minimum": 1},
         "embeddedIndex": {"type": "integer", "minimum": 0, "description": "0 selects hosts that are not embedded clients."},
         "includeStale": {"type": "boolean"}, "selectFirst": {"type": "boolean"}})
    add("gateway", "info", tool_info, "Initialize an endpoint and return its identity, granted scopes, token label and limits.",
        target, annotations=READ_ONLY)
    add("gateway", "ping", tool_ping, "Check host liveness; this is transport health, not application readiness.", target, annotations=READ_ONLY)
    add("gateway", "status", tool_status, "Read host readiness, uptime, connections, queues, event sequence and last error.",
        target, annotations=READ_ONLY)
    add("gateway", "tools", tool_tools, "List the application tools of an endpoint with their MCP names; refresh re-reads the catalog.",
        {**target, "group": {"type": "string"}, "refresh": {"type": "boolean"}, "includeSchemas": {"type": "boolean"}},
        annotations=READ_ONLY)
    add("gateway", "wait_ready", tool_wait_ready,
        "Poll endpoints until the readiness gate passes, a launched process exits, or the timeout ends; default all registered. "
        "With processId it first waits for the endpoints that launch has not published yet.",
        {**target, "endpointIds": {"type": "array", "items": {"type": "string", "minLength": 1}, "minItems": 1},
         "processId": {"type": "integer", "minimum": 1}, **readiness_properties()}, annotations=READ_ONLY)
    add("operations", "call", tool_call, "Call any application tool by its own name, including tools a profile hides from the tool list.",
        {**target, "tool": {"type": "string", "minLength": 1, "maxLength": 128}, "arguments": {"type": "object"}, **call_properties()},
        ["tool"])
    add("operations", "operation", tool_operation, "Read one operation; waitMs waits up to 60000 for its terminal status.",
        {**target, **OPERATION_ID, "waitMs": call_properties()["waitMs"]}, ["operationId"], annotations=READ_ONLY)
    add("operations", "wait_operation", tool_wait_operation, "Wait until an operation completes, fails or is cancelled, or timeoutMs ends.",
        {**target, **OPERATION_ID, "timeoutMs": {"type": "integer", "minimum": 0, "maximum": MAX_WAIT_MS, "description": "Default 60000."}},
        ["operationId"], annotations=READ_ONLY)
    add("operations", "cancel_operation", tool_cancel_operation,
        "Request cancellation: a queued operation ends cancelled, a running one sees cancelRequested and ends itself.",
        {**target, **OPERATION_ID}, ["operationId"])
    add("events", "events", tool_events, "Read retained events after an explicit afterSeq without moving the endpoint cursor.",
        {**target, "afterSeq": {"type": "integer", "minimum": 0}, **event_properties()}, annotations=READ_ONLY)
    add("events", "next_events", tool_next_events,
        "Long-poll events after this endpoint's cursor and advance it; reports historyReset after a restart and eventsDropped.",
        {**target, **event_properties(), "reset": {"type": "boolean"}, "seekLatest": {"type": "boolean"}})
    add("resources", "resources", tool_resources, "List the application resources of an endpoint with their MCP resource URIs.",
        target, annotations=READ_ONLY)
    add("resources", "read_resource", tool_read_resource,
        "Read one application resource document and its sequence number; afterSeq with waitMs waits for a newer version.",
        {**target, "uri": {"type": "string", "minLength": 1},
         "afterSeq": {"type": "integer", "minimum": 0, "description": "Return once seq exceeds this; needs a host with the resourceWait capability."},
         "waitMs": {"type": "integer", "minimum": 0, "maximum": MAX_WAIT_MS, "description": "Wait limit for afterSeq; default 0. The result reports timedOut."}},
        ["uri"], annotations=READ_ONLY)
    add("launch", "launch_options", tool_launch_options, "Describe the launch profile: roles, binaries, recipes, sub-configs and agent wiring.",
        {}, annotations=READ_ONLY)
    add("launch", "launch", tool_launch,
        "Start a role or recipe under an independent process owner with the agent host enabled, and register its endpoints.",
        {"role": {"type": "string"}, "recipe": {"type": "string"}, "subConfigs": {"type": "array", "items": {"type": "string", "minLength": 1}},
         "settings": {"type": "object", "additionalProperties": {"type": ["string", "integer", "number", "boolean"]}},
         "clientCount": {"type": "integer", "minimum": 0}, "agent": {"type": "boolean", "description": "Enable the agent host; default true."},
         "agentHost": {"type": "string", "minLength": 1}, "binaryPath": {"type": "string"}, "workingDirectory": {"type": "string"},
         "waitForEndpoints": {"type": "boolean"}, "timeoutMs": {"type": "integer", "minimum": 0, "maximum": MAX_WAIT_MS},
         "probeIntervalMs": {"type": "integer", "minimum": 0, "maximum": MAX_POLL_INTERVAL_MS}, "selectFirstEndpoint": {"type": "boolean"},
         "selectEndpoint": {"type": "string", "minLength": 1,
                            "description": "Select the first launched endpoint of this application role, for example client; default the first endpoint."}})
    add("launch", "processes", tool_processes, "List processes this gateway started and still owns.", {}, annotations=READ_ONLY)
    add("launch", "stop_process", tool_stop_process,
        "Stop one owned process tree, or all of them, and return each final log tail; never touches processes it did not start.",
        {"processId": {"type": "integer", "minimum": 1}, "all": {"type": "boolean"},
         "timeoutMs": {"type": "integer", "minimum": 0, "maximum": MAX_WAIT_MS},
         "logLines": {"type": "integer", "minimum": 0, "maximum": 2000, "description": "Final log lines per process; default 50, 0 omits the log."}},
        annotations={"destructiveHint": True, "openWorldHint": False})
    add("launch", "logs", tool_logs,
        "Read the tail of an owned process log (<binary>.log in its writable root, or a command's captured output) or a named log file in the project root.",
        {"processId": {"type": "integer", "minimum": 1}, "logName": {"type": "string", "minLength": 1},
         "lines": {"type": "integer", "minimum": 1, "maximum": 2000}, "maxBytes": {"type": "integer", "minimum": 1024, "maximum": 1048576}},
        annotations=READ_ONLY)
    add("launch", "report", tool_report,
        "Read the run report a batch application wrote to Agent.ReportFile inside the project root: identity, result, diagnostics and newest events.",
        {"path": {"type": "string", "minLength": 1}, "topics": {"type": "array", "items": {"type": "string", "minLength": 1}},
         "limit": {"type": "integer", "minimum": 0, "maximum": MAX_EVENT_LIMIT, "description": "Newest events and first diagnostics to return; default 200."}},
        ["path"], annotations=READ_ONLY)


# Gateway


def tool_endpoints(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    return context.session.summary(probe=bool(arguments.get("probe", False)))


def tool_connect(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    sources = [key for key in ("endpointId", "endpointFile", "port") if key in arguments]

    if len(sources) != 1 or ("host" in arguments and "port" not in arguments):
        raise InvalidArguments("pass exactly one of endpointId, endpointFile or host with port")

    if "endpointFile" in arguments:
        try:
            info = read_endpoint_file(Path(str(arguments["endpointFile"])))
        except EndpointFileError as error:
            raise InvalidArguments(str(error)) from error

        endpoint_id = Path(str(arguments["endpointFile"])).stem
        endpoint = context.session.add_endpoint_info(info, endpoint_id=endpoint_id, source="endpoint-file")
    elif "port" in arguments:
        endpoint = context.session.add_endpoint(str(arguments.get("host", "127.0.0.1")), int(arguments["port"]))
    else:
        endpoint = context.endpoint(arguments)

    info_result = context.session.initialize(endpoint)

    if arguments.get("select", True):
        context.session.select(endpoint)

    tools = [str(tool.get("name")) for tool in context.session.cached_tools(endpoint)]
    return {"endpoint": endpoint.public(), "selected": context.session.selected_id == endpoint.endpoint_id, **info_result, "tools": tools}


def tool_discover(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    process_id = arguments.get("processId")

    if (process_id is None) == ("directory" not in arguments):
        raise InvalidArguments("pass exactly one of directory or processId")

    if process_id is not None:
        directory = context.orchestrator.process(int(process_id)).endpoint_dir

        if directory is None:
            raise InvalidArguments(f"processId {process_id} was launched without the agent host")
    else:
        directory = Path(str(arguments["directory"]))

        if not directory.is_absolute():
            directory = context.project_root / directory

    result = context.session.discover(
        directory,
        role=arguments.get("role"),
        pid=arguments.get("pid"),
        embedded_index=arguments.get("embeddedIndex"),
        include_stale=bool(arguments.get("includeStale", False)),
        process_id=None if process_id is None else int(process_id),
    )

    if result["endpoints"] and arguments.get("selectFirst", False):
        context.session.select(context.session.endpoint(result["endpoints"][0]["endpointId"]))

    context.session.ensure_catalogs()
    return {"directory": str(directory), **result, "selectedEndpointId": context.session.selected_id}


def tool_info(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    endpoint = context.endpoint(arguments)
    return {"endpointId": endpoint.endpoint_id, **context.session.initialize(endpoint)}


def tool_ping(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    endpoint = context.endpoint(arguments)
    return {"endpointId": endpoint.endpoint_id, **context.session.object_request(endpoint, "ping")}


def tool_status(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    endpoint = context.endpoint(arguments)
    return {"endpointId": endpoint.endpoint_id, **context.session.object_request(endpoint, "status")}


def tool_tools(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    endpoint = context.endpoint(arguments)
    group = arguments.get("group")
    include_schemas = bool(arguments.get("includeSchemas", False))
    entries: list[dict[str, Any]] = []

    for descriptor in context.session.app_tools(endpoint, refresh=bool(arguments.get("refresh", False))):
        if group is not None and descriptor.get("group") != group:
            continue

        entry = {key: value for key, value in descriptor.items() if include_schemas or key != "inputSchema"}
        entry["mcpName"] = context.registry.app_tool_name(str(descriptor.get("name")))
        entries.append(entry)

    return {"endpointId": endpoint.endpoint_id, "tools": entries}


def tool_wait_ready(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    if "endpointIds" in arguments:
        endpoints = [context.session.endpoint(str(endpoint_id)) for endpoint_id in arguments["endpointIds"]]
    elif "processId" in arguments:
        managed = context.orchestrator.process(int(arguments["processId"]))
        timeout_ms = int(arguments.get("timeoutMs", DEFAULT_READY_TIMEOUT_MS))
        started = time.monotonic()

        # An application that prebakes its resources may publish its endpoints after fo_launch stopped waiting for them
        published = context.orchestrator.wait_for_endpoints(managed, timeout_ms, int(arguments.get("pollIntervalMs", 250)), context.cancel_event)
        context.raise_if_cancelled()

        if published["missing"]:
            not_published = {key: value for key, value in published.items() if key not in ("ready", "missing")}
            return {**not_published, "ready": False, "missingEndpoints": published["missing"]}

        endpoints = list(managed.endpoints)
        arguments = {**arguments, "timeoutMs": max(timeout_ms - int((time.monotonic() - started) * 1000), 0)}
    elif "endpointId" in arguments:
        endpoints = [context.endpoint(arguments)]
    else:
        endpoints = context.session.endpoints()

    if not endpoints:
        raise InvalidArguments("no endpoints to wait for")

    result = context.session.wait_ready(
        endpoints, arguments, context.readiness_missing, context.orchestrator.endpoint_process_exit, context.cancel_event
    )
    context.raise_if_cancelled()
    return result


# Operations


def tool_call(context: ToolContext, arguments: dict[str, Any]) -> ToolResult:
    operation = context.call(
        arguments,
        str(arguments["tool"]),
        arguments.get("arguments"),
        reason=arguments.get("reason"),
        dry_run=bool(arguments.get("dryRun", False)),
        wait_ms=arguments.get("waitMs"),
        timeout_ms=arguments.get("timeoutMs"),
    )
    return ToolResult.json(operation, is_error=operation.get("status") in FAILED_STATUSES)


def tool_operation(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    endpoint = context.endpoint(arguments)
    operation = context.session.get_operation(endpoint, int(arguments["operationId"]), int(arguments.get("waitMs", 0)))
    return {"endpointId": endpoint.endpoint_id, **operation}


def tool_wait_operation(context: ToolContext, arguments: dict[str, Any]) -> ToolResult:
    endpoint = context.endpoint(arguments)
    operation = context.session.get_operation(endpoint, int(arguments["operationId"]))
    # Abandoning the wait leaves the operation alone: it was started by another request
    operation = context.await_operation(endpoint, operation, int(arguments.get("timeoutMs", 60000)), cancel_on_abort=False)
    return ToolResult.json({"endpointId": endpoint.endpoint_id, **operation}, is_error=operation.get("status") in FAILED_STATUSES)


def tool_cancel_operation(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    endpoint = context.endpoint(arguments)
    return {"endpointId": endpoint.endpoint_id, **context.session.cancel_operation(endpoint, int(arguments["operationId"]))}


# Events and resources


def tool_events(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    endpoint = context.endpoint(arguments)
    result = context.session.events(
        endpoint,
        int(arguments.get("afterSeq", 0)),
        limit=int(arguments.get("limit", 100)),
        topics=arguments.get("topics"),
        wait_ms=int(arguments.get("waitMs", 0)),
    )
    return {"endpointId": endpoint.endpoint_id, **result}


def tool_next_events(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    endpoint = context.endpoint(arguments)
    result = context.session.next_events(
        endpoint,
        limit=int(arguments.get("limit", 100)),
        topics=arguments.get("topics"),
        wait_ms=int(arguments.get("waitMs", 0)),
        reset=bool(arguments.get("reset", False)),
        seek_latest=bool(arguments.get("seekLatest", False)),
    )
    return {"endpointId": endpoint.endpoint_id, **result}


def tool_resources(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    endpoint = context.endpoint(arguments)
    resources = [
        {**entry, "mcpUri": resource_uri(endpoint.endpoint_id, str(entry.get("uri", "")))} for entry in context.session.list_resources(endpoint)
    ]
    return {"endpointId": endpoint.endpoint_id, "resources": resources}


def tool_read_resource(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    endpoint = context.endpoint(arguments)

    if "afterSeq" in arguments:
        document = context.wait_resource(arguments, str(arguments["uri"]), int(arguments["afterSeq"]), int(arguments.get("waitMs", 0)))
    elif "waitMs" in arguments:
        raise InvalidArguments("waitMs requires afterSeq")
    else:
        document = context.session.read_resource(endpoint, str(arguments["uri"]))

    return {"endpointId": endpoint.endpoint_id, **document}


# Launch


def tool_launch_options(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    return context.orchestrator.launch_options()


def tool_launch(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    return context.launch(arguments)


def tool_processes(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    return {"processes": context.orchestrator.list_processes()}


def tool_stop_process(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    process_id = arguments.get("processId")
    return context.orchestrator.stop(
        None if process_id is None else int(process_id),
        bool(arguments.get("all", False)),
        int(arguments.get("timeoutMs", 5000)),
        log_lines=int(arguments.get("logLines", DEFAULT_FINAL_LOG_LINES)),
    )


def tool_logs(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    return context.orchestrator.log_tail(arguments)


def tool_report(context: ToolContext, arguments: dict[str, Any]) -> dict[str, Any]:
    path = context.orchestrator.resolve_inside_root(arguments.get("path"), "path")

    try:
        return read_run_report(path, arguments.get("topics"), int(arguments.get("limit", 200)))
    except ReportError as error:
        raise InvalidArguments(str(error)) from error
