"""MCP tools and resources generated from the catalogs application agent hosts publish.

Every tool a host lists becomes one MCP tool, whatever number of endpoints offer it: the endpointId
argument picks the instance. The application's input schema is advertised as the ``arguments`` property
and enforced by the host, which owns it.
"""

from __future__ import annotations

import copy
from typing import Any
from urllib.parse import quote, unquote

from agent_client import MAX_WAIT_MS as HOST_MAX_WAIT_MS
from agent_mcp.context import ToolContext
from agent_mcp.registry import InvalidArguments, Tool, ToolRegistry, ToolResult
from agent_mcp.session import Endpoint


APP_TOOL_GROUP = "app"
RESOURCE_SCHEME = "fonline-agent"
FAILED_STATUSES = ("failed", "cancelled")


def build_app_tools(context: ToolContext, reserved: set[str]) -> list[Tool]:
    """One MCP tool per distinct application tool across the known endpoint catalogs."""
    registry = context.registry
    profile = registry.active_profile

    if not profile.app_tools:
        return []

    offers: dict[str, list[tuple[Endpoint, dict[str, Any]]]] = {}

    for endpoint in context.session.endpoints():
        for descriptor in context.session.cached_tools(endpoint):
            name = descriptor.get("name")

            if not isinstance(name, str):
                continue
            if profile.app_groups is not None and descriptor.get("group") not in profile.app_groups:
                continue

            offers.setdefault(name, []).append((endpoint, descriptor))

    tools: list[Tool] = []
    used = set(reserved)

    for app_name in sorted(offers):
        mcp_name = registry.app_tool_name(app_name)

        # A gateway, project or earlier app tool keeps its name; the generic call tool still reaches this one
        if mcp_name is None or mcp_name in used:
            continue

        used.add(mcp_name)
        tools.append(_app_tool(registry, app_name, mcp_name, offers[app_name]))

    return tools


def _app_tool(registry: ToolRegistry, app_name: str, mcp_name: str, offers: list[tuple[Endpoint, dict[str, Any]]]) -> Tool:
    descriptor = offers[0][1]
    app_schema = descriptor.get("inputSchema") if isinstance(descriptor.get("inputSchema"), dict) else {"type": "object"}
    scope = str(descriptor.get("scope", ""))
    supports_dry_run = bool(descriptor.get("supportsDryRun", False))
    annotations_raw = descriptor.get("annotations") if isinstance(descriptor.get("annotations"), dict) else {}
    endpoint_ids = [endpoint.endpoint_id for endpoint, _ in offers]

    properties: dict[str, Any] = {
        "arguments": {**copy.deepcopy(app_schema), "description": f"Arguments of the application tool {app_name}."},
        "endpointId": {
            "type": "string",
            "minLength": 1,
            "description": "Endpoint to call; default is the selected endpoint or the only one offering the tool. Offered by: "
            + ", ".join(endpoint_ids),
        },
        "reason": {"type": "string", "maxLength": 1024, "description": "Recorded in the audit" + ("; required." if scope == "operate" else ".")},
        "waitMs": {
            "type": "integer",
            "minimum": 0,
            "maximum": HOST_MAX_WAIT_MS,
            "description": "Host-side wait for a terminal status; default 10000. A running operation is returned as is.",
        },
    }
    validation: dict[str, Any] = {
        "arguments": {"type": "object"},
        "endpointId": properties["endpointId"],
        "reason": properties["reason"],
        "waitMs": properties["waitMs"],
    }
    required: list[str] = []

    if supports_dry_run:
        properties["dryRun"] = {"type": "boolean", "description": "Only report what the tool would do."}
        validation["dryRun"] = properties["dryRun"]

    if app_schema.get("required"):
        required.append("arguments")

    if scope == "operate":
        required.append("reason")

    input_schema: dict[str, Any] = {"type": "object", "properties": properties, "additionalProperties": False}
    validation_schema: dict[str, Any] = {"type": "object", "properties": validation, "additionalProperties": False}

    if required:
        input_schema["required"] = required
        validation_schema["required"] = list(required)

    title = str(descriptor.get("title") or app_name)
    text = str(descriptor.get("description") or title)
    execution = str(descriptor.get("execution", ""))
    description = f"{text} [app tool {app_name}; scope {scope}; runs {execution}; returns its operation]"
    annotations = {
        "title": title,
        "readOnlyHint": bool(annotations_raw.get("readOnly", False)),
        "destructiveHint": bool(annotations_raw.get("destructive", False)),
        "idempotentHint": bool(annotations_raw.get("idempotent", False)),
        "openWorldHint": False,
    }

    def handler(context: ToolContext, arguments: dict[str, Any]) -> ToolResult:
        endpoint = context.endpoint(arguments, tool=app_name)
        operation = context.session.call_tool(
            endpoint,
            app_name,
            arguments.get("arguments"),
            actor=context.actor,
            reason=arguments.get("reason"),
            dry_run=bool(arguments.get("dryRun", False)),
            wait_ms=arguments.get("waitMs"),
        )
        return ToolResult.json({"endpointId": endpoint.endpoint_id, **operation}, is_error=operation.get("status") in FAILED_STATUSES)

    return Tool(mcp_name, description, input_schema, handler, annotations, APP_TOOL_GROUP, title, validation_schema)


def resource_uri(endpoint_id: str, app_uri: str) -> str:
    return f"{RESOURCE_SCHEME}://{quote(endpoint_id, safe='')}/{quote(app_uri, safe='')}"


def parse_resource_uri(uri: str) -> tuple[str, str] | None:
    prefix = f"{RESOURCE_SCHEME}://"

    if not uri.startswith(prefix):
        return None

    endpoint_part, separator, app_part = uri[len(prefix) :].partition("/")

    if not separator or not endpoint_part or not app_part:
        raise InvalidArguments(f"resource uri must be {prefix}<endpointId>/<encoded application uri>: {uri}")

    return unquote(endpoint_part), unquote(app_part)


def list_app_resources(context: ToolContext, timeout: float) -> list[dict[str, Any]]:
    """MCP resources for the application resources of every reachable endpoint."""
    resources: list[dict[str, Any]] = []

    for endpoint in context.session.endpoints():
        try:
            entries = context.session.list_resources(endpoint, timeout)
        except Exception:  # noqa: BLE001 - an unreachable endpoint only contributes no resources
            continue

        for entry in entries:
            app_uri = str(entry.get("uri", ""))
            resources.append(
                {
                    "uri": resource_uri(endpoint.endpoint_id, app_uri),
                    "name": f"{endpoint.endpoint_id}: {entry.get('name') or app_uri}",
                    "description": str(entry.get("description", "")),
                    "mimeType": "application/json",
                    "_meta": {"endpointId": endpoint.endpoint_id, "appUri": app_uri, "scope": entry.get("scope"), "seq": entry.get("seq")},
                }
            )

    return resources


def read_app_resource(context: ToolContext, uri: str) -> dict[str, Any] | None:
    parsed = parse_resource_uri(uri)

    if parsed is None:
        return None

    endpoint_id, app_uri = parsed
    document = context.session.read_resource(context.session.endpoint(endpoint_id), app_uri)
    text = ToolResult.json(document["json"]).content[0]["text"]
    return {"uri": uri, "mimeType": "application/json", "text": text, "_meta": {"seq": document["seq"]}}
