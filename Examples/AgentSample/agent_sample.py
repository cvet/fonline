"""Project-neutral host of the FOnline Agent Protocol (fonline-agent/1).

The sample mirrors the Engine agent host closely enough to develop and test clients without building the
Engine: initialize with tokens and scopes, tool descriptors with input schemas, immediate, main-loop and
worker execution, operations with progress and cancellation, resources, events, audit records and the
endpoint file. It uses the standard library and the constants of BuildTools/agent_client.py.
"""

from __future__ import annotations

import argparse
import copy
import hmac
import json
import os
import secrets
import signal
import socket
import socketserver
import sys
import threading
import time
from collections import deque
from dataclasses import dataclass, field
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Callable


ENGINE_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ENGINE_ROOT / "BuildTools"))

from agent_client import (  # noqa: E402
    DEFAULT_CALL_WAIT_MS,
    DEFAULT_EVENT_LIMIT,
    DEFAULT_HOST,
    ERROR_CODES,
    JSONRPC_VERSION,
    MAX_EVENT_LIMIT,
    MAX_LINE_BYTES,
    MAX_WAIT_MS,
    PROTOCOL_VERSION,
    SCOPES,
    is_loopback_host,
    parse_scope_list,
)


READY_MARKER = "AGENT_SAMPLE_READY"
SAMPLE_VERSION = "1"
STATE_URI = "fo://sample/state"
EXECUTIONS = ("immediate", "mainLoop", "worker")
MAX_ID_BYTES = 128
MAX_NAME_BYTES = 128
MAX_ACTOR_BYTES = 4096
MAX_REASON_BYTES = 1024
MAX_TOPIC_FILTERS = 32
MAX_RETAINED_OPERATIONS = 256
SECRET_KEY_TOKENS = ("password", "secret", "token")
AUDIT_TOPIC = "app.audit"

ToolHandler = Callable[["SampleHost", dict[str, Any]], "dict[str, Any] | None"]


class ToolError(Exception):
    """Raised by a tool handler to fail its operation with a message."""


class RpcError(Exception):
    def __init__(self, code: int, message: str) -> None:
        super().__init__(message)
        self.code = code
        self.message = message


@dataclass
class SampleTool:
    name: str
    title: str
    description: str
    group: str
    scope: str
    execution: str
    handler: ToolHandler
    input_schema: dict[str, Any] = field(default_factory=lambda: {"type": "object"})
    read_only: bool = False
    destructive: bool = False
    idempotent: bool = False
    supports_dry_run: bool = False

    def descriptor(self) -> dict[str, Any]:
        return {
            "name": self.name,
            "title": self.title,
            "description": self.description,
            "group": self.group,
            "scope": self.scope,
            "execution": self.execution,
            "supportsDryRun": self.supports_dry_run,
            "annotations": {"readOnly": self.read_only, "destructive": self.destructive, "idempotent": self.idempotent},
            "inputSchema": self.input_schema,
        }


@dataclass
class Operation:
    operation_id: int
    call: dict[str, Any]
    tool: SampleTool
    status: str
    audited: bool
    started: float
    progress: float = 0.0
    message: str = ""
    cancel_requested: bool = False
    error: str = ""
    result: Any = None

    def public(self) -> dict[str, Any]:
        value: dict[str, Any] = {
            "operationId": self.operation_id,
            "tool": self.tool.name,
            "status": self.status,
            "success": self.status == "completed",
        }

        if self.status == "running":
            value.update({"progress": self.progress, "message": self.message, "cancelRequested": self.cancel_requested})

        if self.status in ("failed", "cancelled"):
            value["error"] = self.error

        if self.status == "completed":
            value["result"] = self.result

        return value


@dataclass
class Session:
    initialized: bool = False
    scopes: tuple[str, ...] = ()
    token_label: str = ""


@dataclass(frozen=True)
class Token:
    label: str
    scopes: tuple[str, ...]
    secret: str


def parse_token(entry: str) -> Token:
    """Agent.Tokens entry 'label:scope,scope:secret'; the secret goes last so that it may contain colons."""
    parts = entry.split(":", 2)

    if len(parts) != 3 or not parts[0] or not parts[2]:
        raise ValueError("token entry must be 'label:scope,scope:secret'")

    scopes = parse_scope_list(parts[1])

    if not scopes:
        raise ValueError(f"token {parts[0]} must grant at least one scope")

    return Token(parts[0], scopes, parts[2])


def _ordered_scopes(scopes: set[str] | tuple[str, ...]) -> tuple[str, ...]:
    return tuple(scope for scope in SCOPES if scope in scopes)


def _is_valid_name(name: object) -> bool:
    return (
        isinstance(name, str)
        and 0 < len(name.encode("utf-8")) <= MAX_NAME_BYTES
        and all(character.isascii() and (character.isalnum() or character in "_.-") for character in name)
    )


def _utc_timestamp() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.%f")[:-3] + "Z"


def _compact(value: object) -> str:
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def _type_matches(value: object, type_name: str) -> bool:
    if type_name == "object":
        return isinstance(value, dict)
    if type_name == "array":
        return isinstance(value, list)
    if type_name == "string":
        return isinstance(value, str)
    if type_name == "boolean":
        return isinstance(value, bool)
    if type_name == "null":
        return value is None
    if type_name == "integer":
        return isinstance(value, int) and not isinstance(value, bool)
    if type_name == "number":
        return isinstance(value, (int, float)) and not isinstance(value, bool)

    return False


def validate_value(value: object, schema: object, path: str) -> str:
    """The JSON Schema subset the Engine host enforces; returns an empty string or the first violation."""
    if not isinstance(schema, dict):
        return ""

    schema_type = schema.get("type")

    if isinstance(schema_type, str) and not _type_matches(value, schema_type):
        return f"{path} must be of type {_compact(schema_type)}"
    if isinstance(schema_type, list) and not any(isinstance(name, str) and _type_matches(value, name) for name in schema_type):
        return f"{path} must be of type {_compact(schema_type)}"

    allowed = schema.get("enum")

    if isinstance(allowed, list) and value not in allowed:
        return f"{path} must be one of {_compact(allowed)}"

    if isinstance(value, dict):
        properties = schema.get("properties") if isinstance(schema.get("properties"), dict) else None
        additional = schema.get("additionalProperties")

        for name in schema.get("required", []) if isinstance(schema.get("required"), list) else []:
            if isinstance(name, str) and name not in value:
                return f"{path}.{name} is required"

        for key, item in value.items():
            item_path = f"{path}.{key}"

            if properties is not None and key in properties:
                error = validate_value(item, properties[key], item_path)
            elif additional is False:
                error = f"{item_path} is not an allowed property"
            elif isinstance(additional, dict):
                error = validate_value(item, additional, item_path)
            else:
                error = ""

            if error:
                return error

    if isinstance(value, list):
        minimum_items = schema.get("minItems")
        maximum_items = schema.get("maxItems")

        if isinstance(minimum_items, int) and len(value) < minimum_items:
            return f"{path} needs at least {minimum_items} items"
        if isinstance(maximum_items, int) and len(value) > maximum_items:
            return f"{path} allows at most {maximum_items} items"

        if isinstance(schema.get("items"), dict):
            for index, item in enumerate(value):
                error = validate_value(item, schema["items"], f"{path}[{index}]")

                if error:
                    return error

    if _type_matches(value, "number"):
        if isinstance(schema.get("minimum"), (int, float)) and value < schema["minimum"]:  # type: ignore[operator]
            return f"{path} must be at least {_compact(schema['minimum'])}"
        if isinstance(schema.get("maximum"), (int, float)) and value > schema["maximum"]:  # type: ignore[operator]
            return f"{path} must be at most {_compact(schema['maximum'])}"

    if isinstance(value, str):
        length = len(value.encode("utf-8"))

        if isinstance(schema.get("minLength"), int) and length < schema["minLength"]:
            return f"{path} must be at least {schema['minLength']} bytes long"
        if isinstance(schema.get("maxLength"), int) and length > schema["maxLength"]:
            return f"{path} must be at most {schema['maxLength']} bytes long"

    return ""


def _mask_secrets(value: Any) -> Any:
    if isinstance(value, list):
        return [_mask_secrets(item) for item in value]
    if isinstance(value, dict):
        return {
            key: "***" if any(token in key.lower() for token in SECRET_KEY_TOKENS) else _mask_secrets(item) for key, item in value.items()
        }

    return value


class SampleHost:
    """Agent host with the Engine semantics; tools run immediately, on the main-loop thread or on the worker."""

    def __init__(
        self,
        *,
        app_role: str = "Sample",
        app_name: str = "AgentSample",
        embedded_index: int = 0,
        host: str = DEFAULT_HOST,
        port: int = 0,
        tokens: tuple[Token, ...] = (),
        scope_cap: tuple[str, ...] = SCOPES,
        endpoint_dir: Path | None = None,
        audit_file: Path | None = None,
        audit_every_call: bool = False,
        max_connections: int = 4,
        max_queued_operations: int = 64,
        max_running_operations: int = 32,
        max_events: int = 2048,
    ) -> None:
        if not is_loopback_host(host) and not tokens:
            raise ValueError("Agent host on a non-loopback address requires tokens")
        if min(max_connections, max_queued_operations, max_running_operations, max_events) <= 0:
            raise ValueError("Agent host limits must be positive")
        if "observe" not in scope_cap:
            raise ValueError("Agent runtime scope cap must include observe")

        self.app_role = app_role
        self.app_name = app_name
        self.embedded_index = embedded_index
        self.host = host
        self.requested_port = port
        self.port = 0
        self.tokens = tokens
        self.scope_cap = _ordered_scopes(tuple(scope_cap))
        self.instance_id = secrets.token_hex(8)
        self.audit_file = audit_file
        self.audit_every_call = audit_every_call
        self.max_connections = max_connections
        self.max_queued_operations = max_queued_operations
        self.max_running_operations = max_running_operations
        self.max_events = max_events
        self.endpoint_file: Path | None = None

        if endpoint_dir is not None:
            suffix = f"-{embedded_index}" if embedded_index else ""
            self.endpoint_file = Path(endpoint_dir) / f"{app_role.lower()}-{os.getpid()}{suffix}.json"

        self._lock = threading.Condition()
        self._tools: dict[str, SampleTool] = {}
        self._resources: dict[str, dict[str, Any]] = {}
        self._operations: dict[int, Operation] = {}
        self._finished: deque[int] = deque()
        self._main_queue: deque[int] = deque()
        self._worker_queue: deque[int] = deque()
        self._events: deque[dict[str, Any]] = deque()
        self._next_operation_id = 0
        self._next_event_seq = 0
        self._next_resource_seq = 0
        self._connections = 0
        self._ready = False
        self._ready_detail = ""
        self._last_error = ""
        self._started = 0.0
        self._stop = threading.Event()
        self._server: _SampleServer | None = None
        self._threads: list[threading.Thread] = []

        self._register_builtin_tools()

    # Registration and publication used by tool handlers

    def register_tool(self, tool: SampleTool) -> None:
        if not _is_valid_name(tool.name) or tool.execution not in EXECUTIONS or tool.scope not in SCOPES:
            raise ValueError(f"invalid tool descriptor: {tool.name}")
        if tool.input_schema.get("type") != "object":
            raise ValueError(f"tool input schema must describe an object: {tool.name}")

        with self._lock:
            if tool.name in self._tools:
                raise ValueError(f"tool is already registered: {tool.name}")

            self._tools[tool.name] = tool

    def register_resource(self, uri: str, name: str, description: str, scope: str = "observe") -> None:
        if "://" not in uri or scope not in SCOPES:
            raise ValueError(f"invalid resource descriptor: {uri}")

        with self._lock:
            self._resources[uri] = {"uri": uri, "name": name, "description": description, "scope": scope, "seq": 0, "json": None}

    def publish_resource(self, uri: str, value: Any) -> None:
        with self._lock:
            self._next_resource_seq += 1
            self._resources[uri]["seq"] = self._next_resource_seq
            self._resources[uri]["json"] = copy.deepcopy(value)

    def push_event(self, topic: str, data: Any) -> None:
        if not _is_valid_name(topic):
            raise ValueError(f"invalid event topic: {topic}")

        with self._lock:
            self._append_event_locked(topic, copy.deepcopy(data))
            self._lock.notify_all()

    def set_ready(self, ready: bool, detail: str) -> None:
        with self._lock:
            self._ready = ready
            self._ready_detail = detail
            self._append_event_locked("app.lifecycle", {"state": "ready" if ready else "notReady", "detail": detail})
            self._lock.notify_all()

    def report_progress(self, operation_id: int, progress: float, message: str) -> None:
        with self._lock:
            operation = self._operations.get(operation_id)

            if operation is None or operation.status != "running":
                return

            operation.progress = min(max(float(progress), 0.0), 1.0)
            operation.message = message
            data = {"operationId": operation_id, "tool": operation.tool.name, "progress": operation.progress, "message": message}
            self._append_event_locked("operation.progress", data)
            self._lock.notify_all()

    def is_cancel_requested(self, operation_id: int) -> bool:
        with self._lock:
            operation = self._operations.get(operation_id)
            return self._stop.is_set() or operation is None or operation.cancel_requested or operation.status in ("completed", "failed", "cancelled")

    def complete_operation(self, operation_id: int, result: Any) -> None:
        self._finish(operation_id, True, result, "", False)

    def fail_operation(self, operation_id: int, error: str) -> None:
        self._finish(operation_id, False, None, error, False)

    def status(self) -> dict[str, Any]:
        with self._lock:
            return {
                "running": self._server is not None and not self._stop.is_set(),
                "host": self.host,
                "port": self.port,
                "uptimeMs": int((time.monotonic() - self._started) * 1000) if self._started else 0,
                "ready": self._ready,
                "readyDetail": self._ready_detail,
                "connections": self._connections,
                "maxConnections": self.max_connections,
                "queuedMainLoop": len(self._main_queue),
                "queuedWorker": len(self._worker_queue),
                "runningOperations": self._running_operations(),
                "maxQueuedOperations": self.max_queued_operations,
                "maxRunningOperations": self.max_running_operations,
                "tools": len(self._tools),
                "resources": len(self._resources),
                "latestEventSeq": self._next_event_seq,
                "events": len(self._events),
                "maxEvents": self.max_events,
                "lastError": self._last_error,
            }

    def _running_operations(self) -> int:
        return sum(1 for operation in self._operations.values() if operation.status == "running")

    def identity(self) -> dict[str, Any]:
        return {
            "protocolVersion": PROTOCOL_VERSION,
            "appRole": self.app_role,
            "appName": self.app_name,
            "instanceId": self.instance_id,
            "pid": os.getpid(),
            "embeddedIndex": self.embedded_index or None,
            "engineVersion": "sample",
            "projectVersion": SAMPLE_VERSION,
            "buildScopeCap": list(SCOPES),
            "scopeCap": list(self.scope_cap),
            "tokenRequired": bool(self.tokens),
        }

    # Lifecycle

    def start(self) -> None:
        self._server = _SampleServer((self.host, self.requested_port), self)
        self.port = int(self._server.server_address[1])
        self._started = time.monotonic()
        self._write_endpoint_file()

        for target, name in ((self._server.serve_forever, "AgentAccept"), (self._run_main_loop, "AgentMainLoop"), (self._run_worker, "AgentWorker")):
            thread = threading.Thread(target=target, name=name, daemon=True)
            thread.start()
            self._threads.append(thread)

        with self._lock:
            self._append_event_locked("app.lifecycle", {"state": "started", "port": self.port})
            self._lock.notify_all()

    def stop(self) -> None:
        if self._server is None or self._stop.is_set():
            return

        self._stop.set()

        with self._lock:
            unfinished = sorted(operation_id for operation_id, operation in self._operations.items() if operation.status in ("queued", "running"))
            self._main_queue.clear()
            self._worker_queue.clear()
            self._lock.notify_all()

        for operation_id in unfinished:
            self._finish(operation_id, False, None, "Agent host stopped", False)

        self._server.shutdown()
        self._server.server_close()

        if self.endpoint_file is not None:
            self.endpoint_file.unlink(missing_ok=True)

    # Protocol

    def handle_line(self, line: bytes, session: Session) -> dict[str, Any]:
        try:
            message = json.loads(line.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError):
            return _error(None, ERROR_CODES["parse"], "Parse error")

        if not isinstance(message, dict):
            return _error(None, ERROR_CODES["invalid_request"], "Invalid request")

        request_id = message.get("id")
        valid_id = request_id is None or (isinstance(request_id, int) and not isinstance(request_id, bool))
        valid_id = valid_id or (isinstance(request_id, str) and len(request_id.encode("utf-8")) <= MAX_ID_BYTES)

        if not valid_id:
            return _error(None, ERROR_CODES["invalid_request"], "Invalid request")

        method = message.get("method")
        params = message.get("params", {})

        if message.get("jsonrpc") != JSONRPC_VERSION or not isinstance(method, str) or not method or not isinstance(params, dict):
            return _error(request_id, ERROR_CODES["invalid_request"], "Invalid request")

        try:
            if method == "initialize":
                return _result(request_id, self._initialize(params, session))
            if not session.initialized:
                raise RpcError(ERROR_CODES["unauthorized"], "Not initialized")

            handlers: dict[str, Callable[[dict[str, Any], Session], Any]] = {
                "ping": lambda _, __: {"ok": True},
                "status": lambda _, __: self.status(),
                "tools/list": self._tools_list,
                "tools/call": self._tools_call,
                "operations/get": self._operations_get,
                "operations/cancel": self._operations_cancel,
                "resources/list": self._resources_list,
                "resources/read": self._resources_read,
                "events/read": self._events_read,
            }
            handler = handlers.get(method)

            if handler is None:
                raise RpcError(ERROR_CODES["method_not_found"], "Method not found")

            return _result(request_id, handler(params, session))
        except RpcError as error:
            return _error(request_id, error.code, error.message)

    def _initialize(self, params: dict[str, Any], session: Session) -> dict[str, Any]:
        if params.get("protocolVersion") != PROTOCOL_VERSION:
            raise RpcError(ERROR_CODES["invalid_params"], f"Unsupported protocol version, expected {PROTOCOL_VERSION}")

        granted = set(self.scope_cap)
        label = "loopback"

        if self.tokens:
            supplied = params.get("token") if isinstance(params.get("token"), str) else ""
            matched = None

            # Every token is compared so the reply time does not reveal which one matched
            for token in self.tokens:
                if hmac.compare_digest(supplied.encode("utf-8"), token.secret.encode("utf-8")) and matched is None:
                    matched = token

            if matched is None:
                session.initialized, session.scopes, session.token_label = False, (), ""

                with self._lock:
                    self._last_error = "Agent initialize rejected: invalid token"

                raise RpcError(ERROR_CODES["unauthorized"], "Unauthorized")

            granted &= set(matched.scopes)
            label = matched.label

        requested = params.get("scopes")

        if requested is not None:
            if not isinstance(requested, list) or any(scope not in SCOPES for scope in requested):
                raise RpcError(ERROR_CODES["invalid_params"], "Invalid scopes")

            granted &= set(requested)

        session.initialized = True
        session.scopes = _ordered_scopes(granted)
        session.token_label = label

        return {
            "protocolVersion": PROTOCOL_VERSION,
            "app": self.identity(),
            "grantedScopes": list(session.scopes),
            "tokenLabel": label,
            "limits": {"maxLineBytes": MAX_LINE_BYTES, "maxWaitMs": MAX_WAIT_MS, "maxEventLimit": MAX_EVENT_LIMIT},
        }

    def _tools_list(self, params: dict[str, Any], session: Session) -> dict[str, Any]:
        group = params.get("group")

        if group is not None and not isinstance(group, str):
            raise RpcError(ERROR_CODES["invalid_params"], "Invalid group")

        with self._lock:
            tools = [tool.descriptor() for tool in self._tools.values() if tool.scope in session.scopes and (not group or tool.group == group)]

        return {"tools": tools}

    def _tools_call(self, params: dict[str, Any], session: Session) -> dict[str, Any]:
        name = params.get("name")

        if not isinstance(name, str) or not name:
            raise RpcError(ERROR_CODES["invalid_params"], "Missing tool name")

        arguments = params.get("arguments")
        actor = params.get("actor")
        reason = params.get("reason")
        dry_run = params.get("dryRun")
        arguments = {} if arguments is None else arguments

        if not isinstance(arguments, dict):
            raise RpcError(ERROR_CODES["invalid_params"], "Arguments must be an object")
        if actor is not None and (not isinstance(actor, dict) or len(_compact(actor).encode("utf-8")) > MAX_ACTOR_BYTES):
            raise RpcError(ERROR_CODES["invalid_params"], "Actor must be a small object")
        if reason is not None and (not isinstance(reason, str) or len(reason.encode("utf-8")) > MAX_REASON_BYTES):
            raise RpcError(ERROR_CODES["invalid_params"], "Reason must be a short string")
        if dry_run is not None and not isinstance(dry_run, bool):
            raise RpcError(ERROR_CODES["invalid_params"], "dryRun must be a boolean")

        reason = (reason or "").strip()
        wait_ms = _read_wait(params, DEFAULT_CALL_WAIT_MS)

        with self._lock:
            tool = self._tools.get(name)

        if tool is None:
            raise RpcError(ERROR_CODES["not_found"], f"Tool not found: {name}")
        if tool.scope not in session.scopes:
            raise RpcError(ERROR_CODES["forbidden"], f"Tool {name} requires the {tool.scope} scope")
        if tool.scope == "operate" and not reason:
            raise RpcError(ERROR_CODES["invalid_params"], "Operate tools require a reason")
        if dry_run and not tool.supports_dry_run:
            raise RpcError(ERROR_CODES["invalid_params"], f"Tool {name} does not support dryRun")

        error = validate_value(arguments, tool.input_schema, "arguments")

        if error:
            raise RpcError(ERROR_CODES["invalid_params"], error)

        with self._lock:
            self._next_operation_id += 1
            operation_id = self._next_operation_id

        call = {
            "operationId": operation_id,
            "tool": name,
            "arguments": arguments,
            "actor": actor,
            "reason": reason,
            "token": session.token_label,
            "dryRun": bool(dry_run),
        }
        audited = self.audit_every_call or tool.scope in ("develop", "operate")

        # The record precedes execution, so a call that cannot be audited never runs
        if audited:
            record = {
                "type": "call",
                "time": _utc_timestamp(),
                "appRole": self.app_role,
                "instanceId": self.instance_id,
                "operationId": operation_id,
                "tool": name,
                "scope": tool.scope,
                "token": session.token_label,
                "actor": actor,
                "reason": reason,
                "dryRun": bool(dry_run),
                "arguments": _mask_secrets(arguments),
            }

            if not self._write_audit(record):
                raise RpcError(ERROR_CODES["audit_failed"], "Audit record could not be written; call cancelled")

        queue_error = ""

        with self._lock:
            queue = self._main_queue if tool.execution == "mainLoop" else self._worker_queue

            if tool.execution != "immediate" and len(queue) >= self.max_queued_operations:
                queue_error = "Operation queue full"
            elif tool.execution != "immediate" and self._running_operations() >= self.max_running_operations:
                queue_error = "Too many running operations"
            else:
                status = "running" if tool.execution == "immediate" else "queued"
                self._operations[operation_id] = Operation(operation_id, call, tool, status, audited, time.monotonic())

                if tool.execution != "immediate":
                    queue.append(operation_id)

                self._lock.notify_all()

        if queue_error:
            if audited:
                self._write_audit(
                    {
                        "type": "result",
                        "time": _utc_timestamp(),
                        "appRole": self.app_role,
                        "instanceId": self.instance_id,
                        "operationId": operation_id,
                        "tool": name,
                        "status": "rejected",
                        "error": queue_error,
                    }
                )

            raise RpcError(ERROR_CODES["queue_full"], queue_error)

        if tool.execution == "immediate":
            self._run_operation(operation_id)

        return self._wait_operation(operation_id, wait_ms)

    def _operations_get(self, params: dict[str, Any], session: Session) -> dict[str, Any]:
        operation_id = params.get("operationId")

        if not _is_positive_int(operation_id):
            raise RpcError(ERROR_CODES["invalid_params"], "Invalid operationId or waitMs")

        try:
            wait_ms = _read_wait(params, 0)
        except RpcError:
            raise RpcError(ERROR_CODES["invalid_params"], "Invalid operationId or waitMs") from None

        self._visible_operation(operation_id, session)
        return self._wait_operation(operation_id, wait_ms)

    def _operations_cancel(self, params: dict[str, Any], session: Session) -> dict[str, Any]:
        operation_id = params.get("operationId")

        if not _is_positive_int(operation_id):
            raise RpcError(ERROR_CODES["invalid_params"], "Invalid operationId")

        operation = self._visible_operation(operation_id, session)

        with self._lock:
            operation.cancel_requested = True
            cancel_queued = operation.status == "queued"

        # A queued operation never reaches its handler; a running one sees the request through is_cancel_requested
        if cancel_queued:
            self._finish(operation_id, False, None, "Cancelled before start", True)

        with self._lock:
            return operation.public()

    def _resources_list(self, _: dict[str, Any], session: Session) -> dict[str, Any]:
        with self._lock:
            resources = [
                {key: resource[key] for key in ("uri", "name", "description", "scope", "seq")} | {"mimeType": "application/json"}
                for resource in self._resources.values()
                if resource["scope"] in session.scopes
            ]

        return {"resources": resources}

    def _resources_read(self, params: dict[str, Any], session: Session) -> dict[str, Any]:
        uri = params.get("uri")

        if not isinstance(uri, str):
            raise RpcError(ERROR_CODES["invalid_params"], "Missing uri")

        with self._lock:
            resource = self._resources.get(uri)

            if resource is None or resource["scope"] not in session.scopes:
                raise RpcError(ERROR_CODES["not_found"], f"Resource not found: {uri}")

            return {"uri": uri, "mimeType": "application/json", "seq": resource["seq"], "json": copy.deepcopy(resource["json"])}

    def _events_read(self, params: dict[str, Any], session: Session) -> dict[str, Any]:
        after_seq = params.get("afterSeq", 0)
        limit = params.get("limit")
        topics = params.get("topics")

        if not isinstance(after_seq, int) or isinstance(after_seq, bool) or after_seq < 0:
            raise RpcError(ERROR_CODES["invalid_params"], "Invalid afterSeq")
        if limit is not None and (not isinstance(limit, int) or isinstance(limit, bool)):
            raise RpcError(ERROR_CODES["invalid_params"], "Invalid limit")
        if topics is not None and (not isinstance(topics, list) or len(topics) > MAX_TOPIC_FILTERS or not all(_is_valid_name(topic) for topic in topics)):
            raise RpcError(ERROR_CODES["invalid_params"], "Invalid topics")

        limit = DEFAULT_EVENT_LIMIT if limit is None else min(max(limit, 1), MAX_EVENT_LIMIT)
        filters = tuple(topics or ())
        deadline = time.monotonic() + _read_wait(params, 0) / 1000.0

        with self._lock:
            while not self._stop.is_set() and not self._matching_events_locked(after_seq, filters, session, 1) and time.monotonic() < deadline:
                self._lock.wait(max(deadline - time.monotonic(), 0.0))

            oldest = self._events[0]["seq"] if self._events else 0
            events = self._matching_events_locked(after_seq, filters, session, limit)
            return {"latestSeq": self._next_event_seq, "oldestSeq": oldest, "events": copy.deepcopy(events)}

    # Internals

    def _register_builtin_tools(self) -> None:
        self.register_tool(
            SampleTool(
                "app.info",
                "Application identity",
                "Role, name, instance, process, versions and scope caps of this application instance",
                "app",
                "observe",
                "immediate",
                lambda host, _: host.identity(),
                read_only=True,
                idempotent=True,
            )
        )
        self.register_tool(
            SampleTool(
                "app.status",
                "Host status",
                "Readiness, uptime, connections, queues and the latest event sequence of the agent host",
                "app",
                "observe",
                "immediate",
                lambda host, _: host.status(),
                read_only=True,
            )
        )

    def _write_endpoint_file(self) -> None:
        if self.endpoint_file is None:
            return

        content = self.identity() | {"host": self.host, "port": self.port, "startedAt": _utc_timestamp()}
        self.endpoint_file.parent.mkdir(parents=True, exist_ok=True)
        temporary = self.endpoint_file.with_name(self.endpoint_file.name + ".tmp")
        temporary.write_text(_compact(content) + "\n", encoding="utf-8")
        temporary.replace(self.endpoint_file)

    def _write_audit(self, record: dict[str, Any]) -> bool:
        written = True

        if self.audit_file is not None:
            try:
                with self.audit_file.open("a", encoding="utf-8") as stream:
                    stream.write(_compact(record) + "\n")
            except OSError:
                written = False

        with self._lock:
            self._append_event_locked(AUDIT_TOPIC, record)
            self._lock.notify_all()

        return written

    def _append_event_locked(self, topic: str, data: Any) -> None:
        self._next_event_seq += 1
        uptime = int((time.monotonic() - self._started) * 1000) if self._started else 0
        self._events.append({"seq": self._next_event_seq, "topic": topic, "uptimeMs": uptime, "data": data})

        while len(self._events) > self.max_events:
            self._events.popleft()

    def _matching_events_locked(self, after_seq: int, filters: tuple[str, ...], session: Session, limit: int) -> list[dict[str, Any]]:
        result: list[dict[str, Any]] = []

        for event in self._events:
            topic = event["topic"]

            if event["seq"] <= after_seq:
                continue
            # Audit records name tokens and actors, so only peers that may run audited tools read them
            if topic == AUDIT_TOPIC and "develop" not in session.scopes and "operate" not in session.scopes:
                continue
            if filters and not any(topic == name or topic.startswith(name + ".") for name in filters):
                continue

            result.append(event)

            if len(result) == limit:
                break

        return result

    def _visible_operation(self, operation_id: int, session: Session) -> Operation:
        with self._lock:
            operation = self._operations.get(operation_id)

            if operation is None or operation.tool.scope not in session.scopes:
                raise RpcError(ERROR_CODES["not_found"], "Operation not found")

            return operation

    def _wait_operation(self, operation_id: int, wait_ms: int) -> dict[str, Any]:
        deadline = time.monotonic() + wait_ms / 1000.0

        with self._lock:
            while not self._stop.is_set() and time.monotonic() < deadline:
                operation = self._operations.get(operation_id)

                if operation is None or operation.status in ("completed", "failed", "cancelled"):
                    break

                self._lock.wait(max(deadline - time.monotonic(), 0.0))

            operation = self._operations.get(operation_id)

            if operation is None:
                raise RpcError(ERROR_CODES["not_found"], "Operation not found")

            return copy.deepcopy(operation.public())

    def _take_queued(self, queue: deque[int]) -> int | None:
        with self._lock:
            while queue:
                operation_id = queue.popleft()
                operation = self._operations.get(operation_id)

                # Cancelled entries stay in the queue until they reach its front
                if operation is not None and operation.status == "queued":
                    operation.status = "running"
                    return operation_id

        return None

    def _run_operation(self, operation_id: int) -> None:
        with self._lock:
            operation = self._operations[operation_id]

        try:
            result = operation.tool.handler(self, operation.call)
        except ToolError as error:
            self._finish(operation_id, False, None, str(error), False)
            return
        except Exception as error:  # A failing handler must not take the host thread down with it
            with self._lock:
                self._last_error = f"{type(error).__name__}: {error}"

            self._finish(operation_id, False, None, f"{type(error).__name__}: {error}", False)
            return

        # A handler that returns None completes its operation later through complete_operation or fail_operation
        if result is not None:
            self._finish(operation_id, True, result, "", False)

    def _finish(self, operation_id: int, success: bool, result: Any, error: str, cancelled: bool) -> bool:
        success = success and not cancelled

        if success:
            try:
                encoded = _compact(result)
            except (TypeError, ValueError):
                success, error = False, "Tool result is not valid JSON"
            else:
                if len(encoded.encode("utf-8")) > MAX_LINE_BYTES - 4096:
                    success, error = False, f"Tool result exceeds {MAX_LINE_BYTES - 4096} bytes"
        elif not error:
            error = "Cancelled" if cancelled else "Tool failed without an error message"

        status = "cancelled" if cancelled else ("completed" if success else "failed")

        with self._lock:
            operation = self._operations.get(operation_id)

            if operation is None or operation.status in ("completed", "failed", "cancelled"):
                return False

            operation.status = status
            operation.result = copy.deepcopy(result) if success else None
            operation.error = "" if success else error
            data: dict[str, Any] = {"operationId": operation_id, "tool": operation.tool.name, "status": status, "success": success}

            if not success:
                data["error"] = error

            self._append_event_locked("operation.completed", data)
            self._finished.append(operation_id)

            while len(self._finished) > MAX_RETAINED_OPERATIONS:
                self._operations.pop(self._finished.popleft(), None)

            self._lock.notify_all()
            audited = operation.audited
            tool_name = operation.tool.name
            duration_ms = int((time.monotonic() - operation.started) * 1000)

        if audited:
            self._write_audit(
                {
                    "type": "result",
                    "time": _utc_timestamp(),
                    "appRole": self.app_role,
                    "instanceId": self.instance_id,
                    "operationId": operation_id,
                    "tool": tool_name,
                    "status": status,
                    "error": "" if success else error,
                    "durationMs": duration_ms,
                }
            )

        return True

    def _run_main_loop(self) -> None:
        # Stands in for the application frame: main-loop tools run here between frames
        while not self._stop.wait(0.01):
            while (operation_id := self._take_queued(self._main_queue)) is not None:
                self._run_operation(operation_id)

    def _run_worker(self) -> None:
        while not self._stop.is_set():
            with self._lock:
                while not self._stop.is_set() and not self._worker_queue:
                    self._lock.wait(0.1)

            operation_id = self._take_queued(self._worker_queue)

            if operation_id is not None:
                self._run_operation(operation_id)


def _result(request_id: object, result: object) -> dict[str, Any]:
    return {"jsonrpc": JSONRPC_VERSION, "id": request_id, "result": result}


def _error(request_id: object, code: int, message: str) -> dict[str, Any]:
    return {"jsonrpc": JSONRPC_VERSION, "id": request_id, "error": {"code": code, "message": message}}


def _is_positive_int(value: object) -> bool:
    return isinstance(value, int) and not isinstance(value, bool) and value > 0


def _read_wait(params: dict[str, Any], default_ms: int) -> int:
    value = params.get("waitMs")

    if value is None:
        return default_ms
    if not isinstance(value, int) or isinstance(value, bool):
        raise RpcError(ERROR_CODES["invalid_params"], "Invalid waitMs")

    return min(max(value, 0), MAX_WAIT_MS)


class _ConnectionHandler(socketserver.StreamRequestHandler):
    server: _SampleServer

    def handle(self) -> None:
        host = self.server.host
        self.connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

        with host._lock:
            accepted = host._connections < host.max_connections

            if accepted:
                host._connections += 1

        if not accepted:
            self._write(_error(None, ERROR_CODES["queue_full"], "Too many agent connections"))
            return

        session = Session()

        try:
            while not host._stop.is_set():
                line = self.rfile.readline(MAX_LINE_BYTES + 2)

                if not line:
                    return

                if not line.endswith(b"\n") or len(line) - 1 > MAX_LINE_BYTES:
                    with host._lock:
                        host._last_error = f"Agent request exceeded {MAX_LINE_BYTES} bytes; connection closed"

                    self._write(_error(None, ERROR_CODES["invalid_request"], "Request too large"))
                    return

                self._write(host.handle_line(line.rstrip(b"\n").rstrip(b"\r"), session))
        except OSError:
            return
        finally:
            with host._lock:
                host._connections -= 1

    def _write(self, response: dict[str, Any]) -> None:
        self.wfile.write(_compact(response).encode("utf-8") + b"\n")
        self.wfile.flush()


class _SampleServer(socketserver.ThreadingTCPServer):
    allow_reuse_address = False
    daemon_threads = True

    def __init__(self, address: tuple[str, int], host: SampleHost) -> None:
        self.host = host
        super().__init__(address, _ConnectionHandler)


# Sample tools


SAMPLE_STATE: dict[str, Any] = {"schemaVersion": 1, "agent": {"x": 0, "y": 0}, "moves": 0}


def install_sample_tools(host: SampleHost) -> None:
    """Tools that show every execution mode; projects register theirs the same way through the script API."""
    state = copy.deepcopy(SAMPLE_STATE)
    state_lock = threading.Lock()
    host.register_resource(STATE_URI, "Sample state", "Agent position and move counter of the sample world")
    host.publish_resource(STATE_URI, state)

    def echo(_: SampleHost, call: dict[str, Any]) -> dict[str, Any]:
        return {"text": call["arguments"]["text"]}

    def move(target: SampleHost, call: dict[str, Any]) -> dict[str, Any]:
        with state_lock:
            state["agent"] = {"x": call["arguments"]["x"], "y": call["arguments"]["y"]}
            state["moves"] += 1
            snapshot = copy.deepcopy(state)

        target.publish_resource(STATE_URI, snapshot)
        target.push_event("sample.moved", snapshot["agent"])
        return snapshot

    def count(target: SampleHost, call: dict[str, Any]) -> dict[str, Any]:
        total = call["arguments"]["to"]
        delay = call["arguments"].get("delayMs", 20) / 1000.0

        for value in range(1, total + 1):
            if target.is_cancel_requested(call["operationId"]):
                raise ToolError(f"Cancelled at {value - 1} of {total}")

            time.sleep(delay)
            target.report_progress(call["operationId"], value / total, f"counted {value} of {total}")

        return {"counted": total}

    def fail(_: SampleHost, call: dict[str, Any]) -> dict[str, Any]:
        raise ToolError(call["arguments"].get("message", "sample failure"))

    def reset(target: SampleHost, call: dict[str, Any]) -> dict[str, Any]:
        with state_lock:
            if call["dryRun"]:
                return {"dryRun": True, "wouldReset": copy.deepcopy(state)}

            state.clear()
            state.update(copy.deepcopy(SAMPLE_STATE))
            snapshot = copy.deepcopy(state)

        target.publish_resource(STATE_URI, snapshot)
        target.push_event("sample.reset", {"reason": call["reason"]})
        return {"dryRun": False, "state": snapshot}

    coordinate = {"type": "integer", "minimum": -1000, "maximum": 1000}
    host.register_tool(
        SampleTool(
            "sample.echo",
            "Echo text",
            "Returns the text argument unchanged",
            "sample",
            "observe",
            "immediate",
            echo,
            {"type": "object", "properties": {"text": {"type": "string", "maxLength": 1024}}, "required": ["text"], "additionalProperties": False},
            read_only=True,
            idempotent=True,
        )
    )
    host.register_tool(
        SampleTool(
            "sample.move",
            "Move the agent",
            "Moves the sample agent on the main loop, publishes the state resource and a sample.moved event",
            "sample",
            "control",
            "mainLoop",
            move,
            {"type": "object", "properties": {"x": coordinate, "y": coordinate}, "required": ["x", "y"], "additionalProperties": False},
            idempotent=True,
        )
    )
    host.register_tool(
        SampleTool(
            "sample.count",
            "Count with progress",
            "Counts on the worker thread, reporting progress per step and stopping when cancellation is requested",
            "sample",
            "control",
            "worker",
            count,
            {
                "type": "object",
                "properties": {"to": {"type": "integer", "minimum": 1, "maximum": 1000}, "delayMs": {"type": "integer", "minimum": 0, "maximum": 1000}},
                "required": ["to"],
                "additionalProperties": False,
            },
        )
    )
    host.register_tool(
        SampleTool(
            "sample.fail",
            "Fail on purpose",
            "Fails its operation with the given message",
            "sample",
            "control",
            "immediate",
            fail,
            {"type": "object", "properties": {"message": {"type": "string", "maxLength": 256}}, "additionalProperties": False},
        )
    )
    host.register_tool(
        SampleTool(
            "sample.reset",
            "Reset the world",
            "Restores the initial sample state; dryRun reports the state that would be discarded",
            "maintenance",
            "operate",
            "mainLoop",
            reset,
            {"type": "object", "properties": {}, "additionalProperties": False},
            destructive=True,
            supports_dry_run=True,
        )
    )


# Command line


def create_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="Run the project-neutral FOnline Agent Protocol sample host.", allow_abbrev=False)
    parser.add_argument("--host", default=DEFAULT_HOST, help="Listener host.")
    parser.add_argument("--port", type=int, default=0, help="Listener port; zero selects an ephemeral port.")
    parser.add_argument("--app-role", default="Sample", help="Application role reported in the identity and the endpoint file name.")
    parser.add_argument("--embedded-index", type=int, default=0, help="Embedded client index; zero for a standalone application.")
    parser.add_argument("--endpoint-dir", type=Path, help="Directory receiving the endpoint file, like Agent.EndpointDir.")
    parser.add_argument(
        "--token-env",
        action="append",
        default=[],
        help="Environment variable holding one 'label:scope,scope:secret' token entry, like Agent.Tokens. Repeatable.",
    )
    parser.add_argument("--scopes", default="all", help="Runtime scope cap, like Agent.Scopes.")
    parser.add_argument("--allow-remote", action="store_true", help="Permit a non-loopback listener; it also needs a token.")
    parser.add_argument("--audit-file", type=Path, help="Append audit records to this file, like Agent.AuditFile.")
    parser.add_argument("--audit-every-call", action="store_true", help="Audit observe and control calls too.")
    parser.add_argument("--max-connections", type=int, default=4, help="Simultaneous connection limit.")
    parser.add_argument("--max-queued-operations", type=int, default=64, help="Per-queue operation limit.")
    parser.add_argument("--max-running-operations", type=int, default=32, help="Started and unfinished operation limit.")
    parser.add_argument("--max-events", type=int, default=2048, help="Retained event history.")
    parser.add_argument("--ready-delay-ms", type=int, default=0, help="Report readiness only after this delay.")
    return parser


def _raise_interrupt(*_: object) -> None:
    raise KeyboardInterrupt


def main(argv: list[str] | None = None) -> int:
    args = create_parser().parse_args(argv)

    try:
        tokens = tuple(parse_token(os.environ.get(name, "")) for name in args.token_env)
        scope_cap = parse_scope_list(args.scopes)
    except ValueError as error:
        print(str(error), file=sys.stderr)
        return 2

    if not 0 <= args.port <= 65535 or args.embedded_index < 0 or args.ready_delay_ms < 0:
        print("port, embedded index and ready delay must be in range", file=sys.stderr)
        return 2
    if not is_loopback_host(args.host) and not args.allow_remote:
        print("non-loopback listeners require --allow-remote", file=sys.stderr)
        return 2

    try:
        host = SampleHost(
            app_role=args.app_role,
            embedded_index=args.embedded_index,
            host=args.host,
            port=args.port,
            tokens=tokens,
            scope_cap=scope_cap,
            endpoint_dir=args.endpoint_dir,
            audit_file=args.audit_file,
            audit_every_call=args.audit_every_call,
            max_connections=args.max_connections,
            max_queued_operations=args.max_queued_operations,
            max_running_operations=args.max_running_operations,
            max_events=args.max_events,
        )
        install_sample_tools(host)
        host.start()
    except (OSError, ValueError) as error:
        print(f"Agent sample cannot start: {error}", file=sys.stderr)
        return 2

    # A terminated sample removes its endpoint file like a host that stops normally
    signal.signal(signal.SIGTERM, _raise_interrupt)

    try:
        if args.ready_delay_ms == 0:
            host.set_ready(True, "sample ready")

        marker = {"host": host.host, "port": host.port, "endpointFile": None if host.endpoint_file is None else str(host.endpoint_file)}
        print(f"{READY_MARKER} {_compact(marker)}", flush=True)

        if args.ready_delay_ms:
            time.sleep(args.ready_delay_ms / 1000.0)
            host.set_ready(True, "sample ready")

        while True:
            time.sleep(0.5)
    except KeyboardInterrupt:
        pass
    finally:
        host.stop()

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
