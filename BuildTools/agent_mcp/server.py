"""MCP request dispatch, cancellation, progress, list-change notifications and the stdio serve loop.

A reader thread takes messages from stdin and the dispatcher handles notifications and ping at once, so
notifications/cancelled reaches a running tool. Other requests run one at a time, in arrival order, on an
executor thread; every stdout write is one whole message.
"""

from __future__ import annotations

import json
import queue
import sys
import threading
import time
from dataclasses import dataclass
from typing import Any, BinaryIO, Callable

from agent_client import AgentError, RemoteError
from agent_mcp.app_tools import build_app_tools, list_app_resources, read_app_resource
from agent_mcp.context import ToolContext
from agent_mcp.control import REQUEST_CANCELLED, CallCancelled, CallControl, progress_token_of
from agent_mcp.registry import CallRecord, InvalidArguments, Tool, ToolFailure, ToolResult, ToolRegistry, validate_arguments
from agent_mcp.session import PROBE_TIMEOUT_SECONDS
from agent_mcp.stdio import (
    INTERNAL_ERROR,
    INVALID_PARAMS,
    INVALID_REQUEST,
    JSONRPC_VERSION,
    METHOD_NOT_FOUND,
    FrameError,
    FrameWriter,
    decode_frame,
    error_message,
    read_frame,
    result_message,
)


SUPPORTED_PROTOCOL_VERSIONS = ("2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05")
# The dispatcher wakes this often so a termination signal is handled while it waits for input
DISPATCH_POLL_SECONDS = 0.2
SHUTDOWN_CANCEL_GRACE_SECONDS = 5.0
METHODS = ("initialize", "ping", "tools/list", "tools/call", "resources/list", "resources/templates/list", "resources/read", "prompts/list", "prompts/get")


class ShutdownRequested(BaseException):
    """Raised from a signal handler; a BaseException so per-request error handling cannot swallow it."""


@dataclass
class PendingRequest:
    """A valid request accepted for execution, with the control a cancellation reaches."""

    request_id: Any
    method: str
    params: dict[str, Any]
    control: CallControl
    context: ToolContext | None = None
    started_at: float = 0.0
    started_monotonic: float = 0.0
    tool_name: str | None = None


class McpServer:
    def __init__(self, registry: ToolRegistry, context: ToolContext, *, name: str, version: str) -> None:
        self.registry = registry
        self.context = context
        self.name = name
        self.version = version
        self.initialized = False
        # Receives progress notifications of running calls; the serve loop points it at stdout
        self.notify: Callable[[dict[str, Any]], None] | None = None
        self._listed_tools: str | None = None
        self._listed_resources: tuple[Any, ...] | None = None
        self._calls: dict[Any, CallControl] = {}
        self._calls_lock = threading.Lock()

    # Catalog

    def tools(self, *, fetch: bool) -> list[Tool]:
        """Gateway and project tools of the active profile, then one tool per application tool."""
        if fetch:
            self.context.session.ensure_catalogs()

        static = self.registry.tools()
        reserved = {tool.name for tool in self.registry.all_tools()}
        return static + build_app_tools(self.context, reserved)

    def _known_tool_annotations(self, name: str) -> dict[str, Any]:
        """Annotations of a static or already generated tool; an observer never triggers a catalog fetch."""
        tool = self.registry.get_tool(name)

        if tool is None:
            tool = next((candidate for candidate in self.tools(fetch=False) if candidate.name == name), None)

        return dict(tool.annotations or {}) if tool is not None else {}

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
        """Handle one message synchronously; a request cancelled while it runs gets no response."""
        accepted = self.accept(message)

        if not isinstance(accepted, PendingRequest):
            return accepted

        response = self.execute(accepted)
        self.observe(accepted, response)
        return response

    def accept(self, message: Any) -> dict[str, Any] | PendingRequest | None:
        """Validate a message: an immediate error response, None for a notification, or a request to execute."""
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
            self._notification(method, message.get("params"))
            return None

        if isinstance(request_id, bool) or not isinstance(request_id, (str, int)):
            return error_message(None, INVALID_REQUEST, "request id must be a string or an integer")

        params = message.get("params", {})

        if not isinstance(params, dict):
            return error_message(request_id, INVALID_PARAMS, "params must be an object")

        if method not in METHODS:
            return error_message(request_id, METHOD_NOT_FOUND, f"unknown method: {method}")

        control = CallControl(request_id=request_id, method=method, progress_token=progress_token_of(params), notify=self._emit)

        with self._calls_lock:
            self._calls[request_id] = control

        return PendingRequest(request_id, method, params, control)

    def execute(self, pending: PendingRequest) -> dict[str, Any] | None:
        """Run an accepted request; None when the client cancelled it before or while it ran."""
        pending.context = self.context.for_call(pending.control)
        pending.started_at = time.time()
        pending.started_monotonic = time.monotonic()

        try:
            if pending.control.cancelled:
                return None

            response = self._run(pending)
        finally:
            with self._calls_lock:
                if self._calls.get(pending.request_id) is pending.control:
                    del self._calls[pending.request_id]

        return None if pending.control.cancelled else response

    def observe(self, pending: PendingRequest, response: dict[str, Any] | None) -> None:
        """Report a finished tools/call to the registry's call observers; an observer failure is logged only."""
        if pending.method != "tools/call" or pending.tool_name is None:
            return

        arguments = pending.params.get("arguments")
        record = CallRecord(
            request_id=pending.request_id,
            tool=pending.tool_name,
            arguments=dict(arguments) if isinstance(arguments, dict) else {},
            response=response,
            endpoint_ids=tuple(pending.context.endpoint_ids if pending.context is not None else ()),
            started_at=pending.started_at,
            duration_ms=int((time.monotonic() - pending.started_monotonic) * 1000),
            cancelled=pending.control.cancelled,
            annotations=self._known_tool_annotations(pending.tool_name),
        )

        for observer in self.registry.call_observers():
            try:
                observer(record)
            except Exception as exception:  # noqa: BLE001 - an observer must not change or lose the response
                log(f"call observer failed for {record.tool}: {type(exception).__name__}: {exception}")

    def cancel_all(self, reason: str) -> None:
        with self._calls_lock:
            controls = list(self._calls.values())

        for control in controls:
            if control.method != "initialize":
                control.cancel(reason)

    def _run(self, pending: PendingRequest) -> dict[str, Any]:
        handler = {
            "initialize": self._initialize,
            "ping": lambda params, context: {},
            "tools/list": self._list_tools,
            "tools/call": self._call_tool,
            "resources/list": self._list_resources,
            "resources/templates/list": lambda params, context: {"resourceTemplates": []},
            "resources/read": self._read_resource,
            "prompts/list": lambda params, context: {"prompts": [prompt.to_mcp() for prompt in self.registry.prompts()]},
            "prompts/get": self._get_prompt,
        }[pending.method]

        if pending.method == "tools/call" and isinstance(pending.params.get("name"), str):
            pending.tool_name = pending.params["name"]

        assert pending.context is not None

        try:
            return result_message(pending.request_id, handler(pending.params, pending.context))
        except CallCancelled as cancelled:
            return error_message(pending.request_id, REQUEST_CANCELLED, str(cancelled) or "request cancelled")
        except InvalidArguments as exception:
            return error_message(pending.request_id, INVALID_PARAMS, str(exception))
        except Exception as exception:  # noqa: BLE001 - one failing request must not end the stdio session
            return error_message(pending.request_id, INTERNAL_ERROR, f"{type(exception).__name__}: {exception}")

    def _notification(self, method: str, params: Any) -> None:
        if method == "notifications/initialized":
            self.initialized = True
            return

        if method == "notifications/cancelled" and isinstance(params, dict):
            with self._calls_lock:
                control = self._calls.get(params.get("requestId"))

            # MCP forbids cancelling initialize; an unknown or finished id is ignored
            if control is not None and control.method != "initialize":
                control.cancel(str(params.get("reason") or "request cancelled"))

    def _emit(self, message: dict[str, Any]) -> None:
        notify = self.notify

        if notify is not None:
            notify(message)

    def _initialize(self, params: dict[str, Any], context: ToolContext) -> dict[str, Any]:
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

    def _list_tools(self, params: dict[str, Any], context: ToolContext) -> dict[str, Any]:
        tools = self.tools(fetch=True)
        self._listed_tools = json.dumps([tool.to_mcp() for tool in tools], sort_keys=True)
        return {"tools": [tool.to_mcp() for tool in tools]}

    def _call_tool(self, params: dict[str, Any], context: ToolContext) -> dict[str, Any]:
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

        if tool.timeout_ms is not None:
            context.limit_deadline(tool.timeout_ms)

        try:
            outcome = tool.handler(context, arguments)
        except ToolFailure as failure:
            return ToolResult.json(failure.payload, is_error=True).to_mcp()
        except RemoteError as error:
            return ToolResult.json({"error": {"code": error.code, "message": error.message}}, is_error=True).to_mcp()
        except (AgentError, OSError) as error:
            return ToolResult.json({"error": {"type": type(error).__name__, "message": str(error)}}, is_error=True).to_mcp()

        if isinstance(outcome, ToolResult):
            return outcome.to_mcp()

        return ToolResult.json(outcome).to_mcp()

    def _list_resources(self, params: dict[str, Any], context: ToolContext) -> dict[str, Any]:
        resources = [resource.to_mcp() for resource in self.registry.resources()]
        resources.extend(list_app_resources(context, PROBE_TIMEOUT_SECONDS))
        self._listed_resources = self.context.session.catalog_signature()
        return {"resources": resources}

    def _read_resource(self, params: dict[str, Any], context: ToolContext) -> dict[str, Any]:
        uri = params.get("uri")

        if not isinstance(uri, str):
            raise InvalidArguments("resources/read needs a uri")

        resource = self.registry.get_resource(uri)

        if resource is not None:
            return {"contents": [{"uri": resource.uri, "mimeType": resource.mime_type, "text": resource.reader(context)}]}

        try:
            content = read_app_resource(context, uri)
        except RemoteError as error:
            raise InvalidArguments(f"resource {uri} cannot be read: {error.message}") from error

        if content is None:
            raise InvalidArguments(f"unknown resource uri: {uri}")

        return {"contents": [content]}

    def _get_prompt(self, params: dict[str, Any], context: ToolContext) -> dict[str, Any]:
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
        """Serve until end of input, then finish the requests already received.

        A signal (ShutdownRequested) or another failure cancels the running and queued requests and is re-raised;
        the caller owns process cleanup after this returns or raises.
        """
        writer = FrameWriter(output_stream)
        inbound: queue.Queue[Any] = queue.Queue()
        executor = RequestExecutor(self, writer)
        reader = threading.Thread(target=_read_input, args=(input_stream, max_message_bytes, inbound), name="agent-mcp-stdin", daemon=True)
        self.notify = writer.write
        executor.start()
        reader.start()

        try:
            while True:
                try:
                    item = inbound.get(timeout=DISPATCH_POLL_SECONDS)
                except queue.Empty:
                    continue

                if item is _END_OF_INPUT:
                    break

                if isinstance(item, _ReaderFailure):
                    raise item.error

                self._dispatch(item, writer, executor)

            executor.close()

            while executor.is_alive():
                executor.join(DISPATCH_POLL_SECONDS)
        except BaseException:
            self.cancel_all("gateway shutting down")
            executor.abort()
            executor.join(SHUTDOWN_CANCEL_GRACE_SECONDS)
            raise

    def _dispatch(self, item: Any, writer: FrameWriter, executor: RequestExecutor) -> None:
        if isinstance(item, FrameError):
            writer.write(error_message(None, item.code, item.message))
            return

        accepted = self.accept(item)

        if isinstance(accepted, PendingRequest):
            # Liveness checks are answered even while a long tool call runs
            if accepted.method == "ping":
                response = self.execute(accepted)

                if response is not None:
                    writer.write(response)
            else:
                executor.submit(accepted)
        elif accepted is not None:
            writer.write(accepted)


class RequestExecutor(threading.Thread):
    """Runs accepted requests one at a time in arrival order and writes their responses."""

    def __init__(self, server: McpServer, writer: FrameWriter) -> None:
        super().__init__(name="agent-mcp-executor", daemon=True)
        self._server = server
        self._writer = writer
        self._queue: queue.Queue[PendingRequest | None] = queue.Queue()

    def submit(self, pending: PendingRequest) -> None:
        self._queue.put(pending)

    def close(self) -> None:
        """Stop after the requests submitted so far."""
        self._queue.put(None)

    def abort(self) -> None:
        """Drop the queued requests; the caller cancels the running one."""
        while True:
            try:
                pending = self._queue.get_nowait()
            except queue.Empty:
                break

            if pending is not None:
                pending.control.cancel("gateway shutting down")

        self._queue.put(None)

    def run(self) -> None:
        while True:
            pending = self._queue.get()

            if pending is None:
                return

            try:
                response = self._server.execute(pending)

                if response is not None:
                    self._writer.write(response)

                self._server.observe(pending, response)

                # A tool call may connect, launch or observe a restart, which changes the generated catalog
                for notification in self._server.pending_notifications():
                    self._writer.write(notification)
            except Exception as exception:  # noqa: BLE001 - a broken stream or catalog must not stop later requests
                log(f"request {pending.request_id} could not be completed: {type(exception).__name__}: {exception}")


class _ReaderFailure:
    def __init__(self, error: BaseException) -> None:
        self.error = error


_END_OF_INPUT = object()


def _read_input(stream: BinaryIO, max_message_bytes: int, inbound: queue.Queue[Any]) -> None:
    try:
        while True:
            try:
                frame = read_frame(stream, max_message_bytes)

                if frame is None:
                    break

                if not frame.strip():
                    continue

                inbound.put(decode_frame(frame))
            except FrameError as error:
                inbound.put(error)
    except BaseException as exception:  # noqa: BLE001 - the dispatcher re-raises it on the main thread
        inbound.put(_ReaderFailure(exception))
        return

    inbound.put(_END_OF_INPUT)


def _safe_id(value: Any) -> Any:
    if isinstance(value, bool) or not isinstance(value, (str, int)):
        return None

    return value


def log(message: str) -> None:
    sys.stderr.write(message + "\n")
    sys.stderr.flush()
