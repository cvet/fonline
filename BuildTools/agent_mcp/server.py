"""MCP request dispatch, list-change notifications and the stdio serve loop."""

from __future__ import annotations

import json
import sys
from typing import Any, BinaryIO

from agent_client import AgentError, RemoteError
from agent_mcp.app_tools import build_app_tools, list_app_resources, read_app_resource
from agent_mcp.context import ToolContext
from agent_mcp.registry import InvalidArguments, Tool, ToolFailure, ToolResult, ToolRegistry, validate_arguments
from agent_mcp.session import PROBE_TIMEOUT_SECONDS
from agent_mcp.stdio import (
    INTERNAL_ERROR,
    INVALID_PARAMS,
    INVALID_REQUEST,
    JSONRPC_VERSION,
    METHOD_NOT_FOUND,
    FrameError,
    decode_frame,
    error_message,
    read_frame,
    result_message,
    write_frame,
)


SUPPORTED_PROTOCOL_VERSIONS = ("2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05")


class ShutdownRequested(BaseException):
    """Raised from a signal handler; a BaseException so per-request error handling cannot swallow it."""


class McpServer:
    def __init__(self, registry: ToolRegistry, context: ToolContext, *, name: str, version: str) -> None:
        self.registry = registry
        self.context = context
        self.name = name
        self.version = version
        self.initialized = False
        self._listed_tools: str | None = None
        self._listed_resources: tuple[Any, ...] | None = None

    # Catalog

    def tools(self, *, fetch: bool) -> list[Tool]:
        """Gateway and project tools of the active profile, then one tool per application tool."""
        if fetch:
            self.context.session.ensure_catalogs()

        static = self.registry.tools()
        reserved = {tool.name for tool in self.registry.all_tools()}
        return static + build_app_tools(self.context, reserved)

    def find_tool(self, name: str) -> Tool | None:
        tool = self.registry.get_tool(name)

        if tool is not None:
            return tool

        # A client may call a generated tool it listed in an earlier session, before this gateway fetched any catalog
        for fetch in (False, True):
            for candidate in self.tools(fetch=fetch):
                if candidate.name == name:
                    return candidate

        return None

    def _tools_signature(self) -> str:
        return json.dumps([tool.to_mcp() for tool in self.tools(fetch=False)], sort_keys=True)

    def pending_notifications(self) -> list[dict[str, Any]]:
        """List-change notifications for catalogs that changed since the client last listed them."""
        notifications: list[dict[str, Any]] = []

        if not self.initialized:
            return notifications

        if self._listed_tools is not None:
            signature = self._tools_signature()

            if signature != self._listed_tools:
                self._listed_tools = signature
                notifications.append({"jsonrpc": JSONRPC_VERSION, "method": "notifications/tools/list_changed"})

        if self._listed_resources is not None:
            signature = self.context.session.catalog_signature()

            if signature != self._listed_resources:
                self._listed_resources = signature
                notifications.append({"jsonrpc": JSONRPC_VERSION, "method": "notifications/resources/list_changed"})

        return notifications

    # Dispatch

    def handle(self, message: Any) -> dict[str, Any] | None:
        if isinstance(message, list):
            return error_message(None, INVALID_REQUEST, "batch requests are not supported")

        if not isinstance(message, dict):
            return error_message(None, INVALID_REQUEST, "message must be a JSON object")

        if "method" not in message:
            # A response to a server-initiated request; this server sends none
            return None

        is_notification = "id" not in message
        request_id = message.get("id")
        method = message.get("method")

        if message.get("jsonrpc") != JSONRPC_VERSION or not isinstance(method, str) or not method:
            return None if is_notification else error_message(_safe_id(request_id), INVALID_REQUEST, "invalid JSON-RPC request")

        if is_notification:
            if method == "notifications/initialized":
                self.initialized = True

            return None

        if isinstance(request_id, bool) or not isinstance(request_id, (str, int)):
            return error_message(None, INVALID_REQUEST, "request id must be a string or an integer")

        params = message.get("params", {})

        if not isinstance(params, dict):
            return error_message(request_id, INVALID_PARAMS, "params must be an object")

        handler = {
            "initialize": self._initialize,
            "ping": lambda _: {},
            "tools/list": self._list_tools,
            "tools/call": self._call_tool,
            "resources/list": self._list_resources,
            "resources/templates/list": lambda _: {"resourceTemplates": []},
            "resources/read": self._read_resource,
            "prompts/list": lambda _: {"prompts": [prompt.to_mcp() for prompt in self.registry.prompts()]},
            "prompts/get": self._get_prompt,
        }.get(method)

        if handler is None:
            return error_message(request_id, METHOD_NOT_FOUND, f"unknown method: {method}")

        try:
            return result_message(request_id, handler(params))
        except InvalidArguments as exception:
            return error_message(request_id, INVALID_PARAMS, str(exception))
        except Exception as exception:  # noqa: BLE001 - one failing request must not end the stdio session
            return error_message(request_id, INTERNAL_ERROR, f"{type(exception).__name__}: {exception}")

    def _initialize(self, params: dict[str, Any]) -> dict[str, Any]:
        requested = params.get("protocolVersion")
        version = requested if requested in SUPPORTED_PROTOCOL_VERSIONS else SUPPORTED_PROTOCOL_VERSIONS[0]
        client_info = params.get("clientInfo")

        if isinstance(client_info, dict):
            self.context.client_info = {key: value for key, value in client_info.items() if key in ("name", "version")}

        capabilities: dict[str, Any] = {
            "tools": {"listChanged": True},
            "resources": {"subscribe": False, "listChanged": True},
        }

        if self.registry.prompts():
            capabilities["prompts"] = {"listChanged": False}

        result: dict[str, Any] = {
            "protocolVersion": version,
            "capabilities": capabilities,
            "serverInfo": {"name": self.name, "version": self.version},
        }

        if self.registry.instructions:
            result["instructions"] = self.registry.instructions

        return result

    def _list_tools(self, params: dict[str, Any]) -> dict[str, Any]:
        tools = self.tools(fetch=True)
        self._listed_tools = json.dumps([tool.to_mcp() for tool in tools], sort_keys=True)
        return {"tools": [tool.to_mcp() for tool in tools]}

    def _call_tool(self, params: dict[str, Any]) -> dict[str, Any]:
        name = params.get("name")
        arguments = params.get("arguments", {})

        if not isinstance(name, str):
            raise InvalidArguments("tools/call needs a tool name")

        if arguments is None:
            arguments = {}

        if not isinstance(arguments, dict):
            raise InvalidArguments("tool arguments must be an object")

        tool = self.find_tool(name)

        if tool is None:
            raise InvalidArguments(f"unknown tool: {name}")

        validate_arguments(tool.enforced_schema(), arguments)

        try:
            outcome = tool.handler(self.context, arguments)
        except ToolFailure as failure:
            return ToolResult.json(failure.payload, is_error=True).to_mcp()
        except RemoteError as error:
            return ToolResult.json({"error": {"code": error.code, "message": error.message}}, is_error=True).to_mcp()
        except (AgentError, OSError) as error:
            return ToolResult.json({"error": {"type": type(error).__name__, "message": str(error)}}, is_error=True).to_mcp()

        if isinstance(outcome, ToolResult):
            return outcome.to_mcp()

        return ToolResult.json(outcome).to_mcp()

    def _list_resources(self, params: dict[str, Any]) -> dict[str, Any]:
        resources = [resource.to_mcp() for resource in self.registry.resources()]
        resources.extend(list_app_resources(self.context, PROBE_TIMEOUT_SECONDS))
        self._listed_resources = self.context.session.catalog_signature()
        return {"resources": resources}

    def _read_resource(self, params: dict[str, Any]) -> dict[str, Any]:
        uri = params.get("uri")

        if not isinstance(uri, str):
            raise InvalidArguments("resources/read needs a uri")

        resource = self.registry.get_resource(uri)

        if resource is not None:
            return {"contents": [{"uri": resource.uri, "mimeType": resource.mime_type, "text": resource.reader(self.context)}]}

        try:
            content = read_app_resource(self.context, uri)
        except RemoteError as error:
            raise InvalidArguments(f"resource {uri} cannot be read: {error.message}") from error

        if content is None:
            raise InvalidArguments(f"unknown resource uri: {uri}")

        return {"contents": [content]}

    def _get_prompt(self, params: dict[str, Any]) -> dict[str, Any]:
        name = params.get("name")
        prompt = self.registry.get_prompt(name) if isinstance(name, str) else None

        if prompt is None:
            raise InvalidArguments(f"unknown prompt: {name}")

        arguments = params.get("arguments") or {}

        if not isinstance(arguments, dict) or any(not isinstance(value, str) for value in arguments.values()):
            raise InvalidArguments("prompt arguments must be an object of strings")

        for argument in prompt.arguments:
            if argument.get("required") and argument.get("name") not in arguments:
                raise InvalidArguments(f"prompt argument {argument.get('name')} is required")

        text = prompt.render(arguments)
        return {"description": prompt.description, "messages": [{"role": "user", "content": {"type": "text", "text": text}}]}

    def serve(self, input_stream: BinaryIO, output_stream: BinaryIO, max_message_bytes: int) -> None:
        """Serve until end of input; the caller owns process cleanup after this returns or raises."""
        while True:
            try:
                frame = read_frame(input_stream, max_message_bytes)

                if frame is None:
                    return

                if not frame.strip():
                    continue

                response = self.handle(decode_frame(frame))
            except FrameError as error:
                response = error_message(None, error.code, error.message)

            if response is not None:
                write_frame(output_stream, response)

            # A tool call may connect, launch or observe a restart, which changes the generated catalog
            for notification in self.pending_notifications():
                write_frame(output_stream, notification)


def _safe_id(value: Any) -> Any:
    if isinstance(value, bool) or not isinstance(value, (str, int)):
        return None

    return value


def log(message: str) -> None:
    sys.stderr.write(message + "\n")
    sys.stderr.flush()
