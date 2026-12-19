"""Reference client of the FOnline Agent Protocol (fonline-agent/1).

An application started with the Engine Agent settings listens for NDJSON JSON-RPC 2.0 requests on TCP and
describes itself through endpoint files. This module connects to such a host, performs the mandatory
initialize handshake and calls every protocol method. It uses the standard library only.
"""

from __future__ import annotations

import argparse
import ipaddress
import json
import math
import os
import re
import socket
import sys
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any


JSONRPC_VERSION = "2.0"
PROTOCOL_VERSION = "fonline-agent/1"
DEFAULT_HOST = "127.0.0.1"
DEFAULT_TOKEN_ENV = "FONLINE_AGENT_TOKEN"
MAX_LINE_BYTES = 1024 * 1024
DEFAULT_CALL_WAIT_MS = 10000
MAX_WAIT_MS = 60000
DEFAULT_EVENT_LIMIT = 100
MAX_EVENT_LIMIT = 500
METHODS = (
    "initialize",
    "ping",
    "status",
    "tools/list",
    "tools/call",
    "operations/get",
    "operations/cancel",
    "resources/list",
    "resources/read",
    "events/read",
)
SCOPES = ("observe", "control", "develop", "operate")
OPERATION_STATUSES = ("queued", "running", "completed", "failed", "cancelled")
TERMINAL_STATUSES = ("completed", "failed", "cancelled")
ERROR_CODES = {
    "parse": -32700,
    "invalid_request": -32600,
    "method_not_found": -32601,
    "invalid_params": -32602,
    "unauthorized": -32001,
    "queue_full": -32002,
    "forbidden": -32003,
    "not_found": -32004,
    "audit_failed": -32005,
    "rate_limited": -32006,
}
ENDPOINT_FILE_PATTERN = re.compile(r"^(?P<role>[a-z0-9_]+)-(?P<pid>[0-9]+)(?:-(?P<index>[1-9][0-9]*))?\.json$")
TOKEN_ENV_PATTERN = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")

EXIT_OK = 0
EXIT_FAILED = 1
EXIT_OPERATION_FAILED = 3


class AgentError(RuntimeError):
    pass


class ProtocolError(AgentError):
    """The peer broke the wire contract; the connection is closed because its state is unknown."""


class EndpointFileError(AgentError):
    pass


class RemoteError(AgentError):
    def __init__(self, code: int, message: str, data: object = None) -> None:
        super().__init__(f"remote error {code}: {message}")
        self.code = code
        self.message = message
        self.data = data


class AuthorizationError(RemoteError):
    """The host rejected initialize with -32001: wrong or missing token."""


def is_loopback_host(host: str) -> bool:
    if host.lower() == "localhost":
        return True

    try:
        return ipaddress.ip_address(host).is_loopback
    except ValueError:
        return False


def validate_scopes(scopes: object, label: str = "scopes") -> tuple[str, ...]:
    if isinstance(scopes, str) or not isinstance(scopes, (list, tuple)):
        raise ValueError(f"{label} must be a list of scope names")

    result: list[str] = []

    for scope in scopes:
        if scope not in SCOPES:
            raise ValueError(f"{label} entries must be one of {', '.join(SCOPES)}: {scope!r}")

        if scope not in result:
            result.append(scope)

    return tuple(result)


def parse_scope_list(text: str) -> tuple[str, ...]:
    names = [name.strip() for name in text.split(",") if name.strip()]

    if names == ["all"]:
        return SCOPES

    return validate_scopes(names)


def is_terminal(operation: dict[str, Any]) -> bool:
    return operation.get("status") in TERMINAL_STATUSES


def _finite_timeout(timeout: object, label: str) -> float:
    if isinstance(timeout, bool) or not isinstance(timeout, (int, float)):
        raise ValueError(f"{label} must be a finite positive number")

    try:
        value = float(timeout)
    except OverflowError as error:
        raise ValueError(f"{label} must be a finite positive number") from error

    if not math.isfinite(value) or value <= 0:
        raise ValueError(f"{label} must be a finite positive number")

    return value


def _wait_ms(value: object, label: str = "wait_ms") -> int:
    if isinstance(value, bool) or not isinstance(value, int) or value < 0:
        raise ValueError(f"{label} must be a non-negative integer")

    return min(value, MAX_WAIT_MS)


class AgentClient:
    """One connection to an agent host; connect() performs initialize and keeps the granted identity."""

    def __init__(
        self,
        host: str = DEFAULT_HOST,
        port: int = 0,
        *,
        timeout: float = 5.0,
        allow_remote: bool = False,
        token: str = "",
        scopes: list[str] | tuple[str, ...] | None = None,
        max_line_bytes: int = MAX_LINE_BYTES,
    ) -> None:
        if not isinstance(host, str) or not host:
            raise ValueError("host must be a non-empty string")
        if isinstance(port, bool) or not isinstance(port, int) or not 1 <= port <= 65535:
            raise ValueError("port must be between 1 and 65535")
        if isinstance(max_line_bytes, bool) or not isinstance(max_line_bytes, int) or max_line_bytes < 256:
            raise ValueError("max_line_bytes must be at least 256")
        if not isinstance(token, str):
            raise ValueError("token must be a string")

        self.timeout = _finite_timeout(timeout, "timeout")
        self.scopes = None if scopes is None else validate_scopes(scopes)

        if not is_loopback_host(host):
            if not allow_remote:
                raise ValueError("non-loopback agent endpoints require explicit allow_remote=True")
            if not token:
                raise ValueError("non-loopback agent endpoints require a non-empty token")

        self.host = host
        self.port = port
        self.max_line_bytes = max_line_bytes
        self.session: dict[str, Any] | None = None
        self._token = token
        self._socket: socket.socket | None = None
        self._reader: Any = None
        self._writer: Any = None
        self._next_id = 1

    @classmethod
    def from_endpoint(cls, endpoint: EndpointInfo, **kwargs: Any) -> AgentClient:
        return cls(endpoint.host, endpoint.port, **kwargs)

    # Connection

    @property
    def app(self) -> dict[str, Any]:
        return dict(self._require_session()["app"])

    @property
    def granted_scopes(self) -> tuple[str, ...]:
        return tuple(self._require_session()["grantedScopes"])

    @property
    def token_label(self) -> str:
        return str(self._require_session()["tokenLabel"])

    @property
    def limits(self) -> dict[str, Any]:
        return dict(self._require_session()["limits"])

    @property
    def capabilities(self) -> dict[str, Any]:
        """Optional protocol features the host announced at initialize; a host without the field announces none."""
        capabilities = self._require_session().get("capabilities")
        return dict(capabilities) if isinstance(capabilities, dict) else {}

    def connect(self) -> dict[str, Any]:
        if self._socket is not None and self.session is not None:
            return self.session

        connection = socket.create_connection((self.host, self.port), timeout=self.timeout)
        connection.settimeout(self.timeout)
        self._socket = connection
        self._reader = connection.makefile("rb")
        self._writer = connection.makefile("wb")

        # Every connection starts unauthorized; initialize is the only method a host accepts before it
        try:
            self.session = self._initialize()
        except BaseException:
            self.close()
            raise

        return self.session

    def close(self) -> None:
        self.session = None

        for stream_name in ("_reader", "_writer"):
            stream = getattr(self, stream_name)

            if stream is not None:
                try:
                    stream.close()
                except OSError:
                    pass
                finally:
                    setattr(self, stream_name, None)

        if self._socket is not None:
            try:
                self._socket.close()
            finally:
                self._socket = None

    def __enter__(self) -> AgentClient:
        self.connect()
        return self

    def __exit__(self, *_: object) -> None:
        self.close()

    def request(self, method: str, params: dict[str, Any] | None = None, *, wait_ms: int = 0) -> Any:
        """Send one request and return its result; wait_ms extends the socket timeout for a host-side wait."""
        if not isinstance(method, str) or not method:
            raise ValueError("method must be a non-empty string")
        if params is not None and not isinstance(params, dict):
            raise ValueError("params must be an object")

        self.connect()
        return self._checked_exchange(method, params, wait_ms)

    # Protocol methods

    def ping(self) -> dict[str, Any]:
        return self._object_result("ping", {})

    def status(self) -> dict[str, Any]:
        return self._object_result("status", {})

    def list_tools(self, group: str | None = None) -> list[dict[str, Any]]:
        params: dict[str, Any] = {}

        if group is not None:
            params["group"] = group

        return self._list_result("tools/list", params, "tools")

    def call_tool(
        self,
        name: str,
        arguments: dict[str, Any] | None = None,
        *,
        actor: dict[str, Any] | None = None,
        reason: str | None = None,
        dry_run: bool = False,
        wait_ms: int | None = None,
    ) -> dict[str, Any]:
        """Start a tool; the host waits up to wait_ms (default 10000) and returns the operation as it stands."""
        if not isinstance(name, str) or not name:
            raise ValueError("tool name must be a non-empty string")
        if arguments is not None and not isinstance(arguments, dict):
            raise ValueError("tool arguments must be an object")
        if actor is not None and not isinstance(actor, dict):
            raise ValueError("actor must be an object")
        if reason is not None and not isinstance(reason, str):
            raise ValueError("reason must be a string")

        params: dict[str, Any] = {"name": name, "arguments": arguments or {}}

        if actor is not None:
            params["actor"] = actor

        if reason is not None:
            params["reason"] = reason

        if dry_run:
            params["dryRun"] = True

        effective_wait = DEFAULT_CALL_WAIT_MS

        if wait_ms is not None:
            effective_wait = _wait_ms(wait_ms)
            params["waitMs"] = effective_wait

        return self._operation_result("tools/call", params, effective_wait)

    def get_operation(self, operation_id: int, *, wait_ms: int | None = None) -> dict[str, Any]:
        params: dict[str, Any] = {"operationId": _operation_id(operation_id)}
        effective_wait = 0

        if wait_ms is not None:
            effective_wait = _wait_ms(wait_ms)
            params["waitMs"] = effective_wait

        return self._operation_result("operations/get", params, effective_wait)

    def cancel_operation(self, operation_id: int) -> dict[str, Any]:
        return self._operation_result("operations/cancel", {"operationId": _operation_id(operation_id)}, 0)

    def wait_operation(self, operation_id: int, *, timeout: float = 60.0) -> dict[str, Any]:
        """Wait until the operation reaches a terminal status or the timeout elapses; returns its last state."""
        deadline = time.monotonic() + _finite_timeout(timeout, "timeout")

        while True:
            remaining_ms = max(int((deadline - time.monotonic()) * 1000), 0)
            operation = self.get_operation(operation_id, wait_ms=min(remaining_ms, MAX_WAIT_MS))

            if is_terminal(operation) or time.monotonic() >= deadline:
                return operation

    def list_resources(self) -> list[dict[str, Any]]:
        return self._list_result("resources/list", {}, "resources")

    def read_resource(self, uri: str, *, after_seq: int | None = None, wait_ms: int | None = None) -> dict[str, Any]:
        """Read a resource; with after_seq, a host announcing resourceWait waits up to wait_ms for a newer seq."""
        if not isinstance(uri, str) or not uri:
            raise ValueError("resource uri must be a non-empty string")

        params: dict[str, Any] = {"uri": uri}
        effective_wait = 0

        if after_seq is not None:
            if not _is_int(after_seq) or after_seq < 0:
                raise ValueError("after_seq must be a non-negative integer")

            self.connect()

            # An older host would ignore the version and answer at once, which a caller would take for an update
            if not self.capabilities.get("resourceWait"):
                raise ProtocolError("the agent host does not support waiting for a resource version")

            params["afterSeq"] = after_seq

        if wait_ms is not None:
            if after_seq is None:
                raise ValueError("wait_ms requires after_seq")

            effective_wait = _wait_ms(wait_ms)
            params["waitMs"] = effective_wait

        result = self._object_result("resources/read", params, effective_wait)

        if result.get("uri") != uri or not _is_int(result.get("seq")) or "json" not in result:
            raise ProtocolError("resources/read result must echo the uri and carry an integer seq and json")

        return result

    def read_events(
        self,
        after_seq: int = 0,
        *,
        limit: int | None = None,
        topics: list[str] | tuple[str, ...] | None = None,
        wait_ms: int | None = None,
    ) -> dict[str, Any]:
        """Events with seq greater than after_seq; wait_ms long-polls until one matches or the wait elapses."""
        if not _is_int(after_seq) or after_seq < 0:
            raise ValueError("after_seq must be a non-negative integer")

        params: dict[str, Any] = {"afterSeq": after_seq}
        effective_wait = 0

        if limit is not None:
            if not _is_int(limit) or limit <= 0:
                raise ValueError("limit must be a positive integer")

            params["limit"] = limit

        if topics is not None:
            if isinstance(topics, str) or any(not isinstance(topic, str) or not topic for topic in topics):
                raise ValueError("topics must be a list of non-empty strings")

            params["topics"] = list(topics)

        if wait_ms is not None:
            effective_wait = _wait_ms(wait_ms)
            params["waitMs"] = effective_wait

        result = self._object_result("events/read", params, effective_wait)
        latest = result.get("latestSeq")
        oldest = result.get("oldestSeq")
        events = result.get("events")

        if not _is_int(latest) or not _is_int(oldest) or not isinstance(events, list):
            raise ProtocolError("events/read result must contain integer latestSeq and oldestSeq and an events array")

        previous = after_seq

        for event in events:
            sequence = event.get("seq") if isinstance(event, dict) else None

            if not _is_int(sequence) or not isinstance(event.get("topic"), str) or "data" not in event:
                raise ProtocolError("every event must contain an integer seq, a topic and data")
            if sequence <= previous:
                raise ProtocolError("events must be newer than afterSeq and in ascending order")

            previous = sequence

        return result

    # Internals

    def _require_session(self) -> dict[str, Any]:
        if self.session is None:
            raise AgentError("the client is not connected; call connect() first")

        return self.session

    def _initialize(self) -> dict[str, Any]:
        params: dict[str, Any] = {"protocolVersion": PROTOCOL_VERSION}

        if self._token:
            params["token"] = self._token

        if self.scopes is not None:
            params["scopes"] = list(self.scopes)

        try:
            result = self._checked_exchange("initialize", params, 0)
        except RemoteError as error:
            if error.code == ERROR_CODES["unauthorized"]:
                raise AuthorizationError(error.code, error.message, error.data) from error

            raise

        if not isinstance(result, dict) or result.get("protocolVersion") != PROTOCOL_VERSION:
            raise ProtocolError(f"initialize must confirm protocol version {PROTOCOL_VERSION}")

        app = result.get("app")
        granted = result.get("grantedScopes")

        if (
            not isinstance(app, dict)
            or not isinstance(app.get("appRole"), str)
            or not isinstance(app.get("instanceId"), str)
            or not isinstance(granted, list)
            or any(scope not in SCOPES for scope in granted)
            or not isinstance(result.get("tokenLabel"), str)
            or not isinstance(result.get("limits"), dict)
        ):
            raise ProtocolError("initialize result must carry app identity, grantedScopes, tokenLabel and limits")

        return result

    def _checked_exchange(self, method: str, params: dict[str, Any] | None, wait_ms: int) -> Any:
        try:
            return self._exchange(method, params, wait_ms)
        except (OSError, ProtocolError):
            # A timed-out or malformed exchange leaves the stream position unknown; a reused connection
            # could pair the next request with this request's late response
            self.close()
            raise
        except RemoteError as error:
            # A connection-level error carries a null id and the host closes the socket after it
            if error.data == _CONNECTION_ERROR:
                self.close()
                raise RemoteError(error.code, error.message) from None

            raise

    def _exchange(self, method: str, params: dict[str, Any] | None, wait_ms: int) -> Any:
        request_id = self._next_id
        self._next_id += 1
        request = {"jsonrpc": JSONRPC_VERSION, "id": request_id, "method": method, "params": params or {}}
        payload = json.dumps(request, ensure_ascii=False, separators=(",", ":")).encode("utf-8")

        if len(payload) > self.max_line_bytes:
            raise ProtocolError("request exceeds the configured line limit")

        assert self._socket is not None and self._writer is not None and self._reader is not None
        self._socket.settimeout(self.timeout + wait_ms / 1000.0)
        self._writer.write(payload + b"\n")
        self._writer.flush()

        response_line = self._reader.readline(self.max_line_bytes + 2)

        if not response_line:
            raise ProtocolError("agent host closed the connection without a response")
        if not response_line.endswith(b"\n"):
            if len(response_line) > self.max_line_bytes:
                raise ProtocolError("response exceeds the configured line limit")

            raise ProtocolError("response is not newline terminated")
        if len(response_line) - 1 > self.max_line_bytes:
            raise ProtocolError("response exceeds the configured line limit")

        try:
            response = json.loads(response_line[:-1].decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError) as exception:
            raise ProtocolError(f"response is not valid UTF-8 JSON: {exception}") from exception

        if not isinstance(response, dict):
            raise ProtocolError("response must be a JSON object")
        if response.get("jsonrpc") != JSONRPC_VERSION:
            raise ProtocolError("response has an unsupported jsonrpc value")

        has_result = "result" in response
        has_error = "error" in response

        if has_result == has_error:
            raise ProtocolError("response must contain exactly one of result or error")

        if has_error:
            error = response["error"]

            if not isinstance(error, dict) or not _is_int(error.get("code")) or not isinstance(error.get("message"), str):
                raise ProtocolError("response error has an invalid shape")

            # A null id answers a line the host could not attribute: parse failure, size or connection limit
            if response.get("id") is None:
                raise RemoteError(error["code"], error["message"], _CONNECTION_ERROR)
            if response.get("id") != request_id:
                raise ProtocolError("response id does not match the request")

            raise RemoteError(error["code"], error["message"], error.get("data"))

        if response.get("id") != request_id:
            raise ProtocolError("response id does not match the request")

        return response["result"]

    def _object_result(self, method: str, params: dict[str, Any], wait_ms: int = 0) -> dict[str, Any]:
        result = self.request(method, params, wait_ms=wait_ms)

        if not isinstance(result, dict):
            raise ProtocolError(f"{method} result must be an object")

        return result

    def _list_result(self, method: str, params: dict[str, Any], field: str) -> list[dict[str, Any]]:
        result = self._object_result(method, params)
        items = result.get(field)

        if not isinstance(items, list) or any(not isinstance(item, dict) for item in items):
            raise ProtocolError(f"{method} result must contain a {field} array of objects")

        return items

    def _operation_result(self, method: str, params: dict[str, Any], wait_ms: int) -> dict[str, Any]:
        result = self._object_result(method, params, wait_ms)

        if not _is_int(result.get("operationId")) or result.get("status") not in OPERATION_STATUSES:
            raise ProtocolError(f"{method} result must be an operation with an integer operationId and a known status")

        return result


_CONNECTION_ERROR = object()


def _is_int(value: object) -> bool:
    return isinstance(value, int) and not isinstance(value, bool)


def _operation_id(value: object) -> int:
    if not _is_int(value) or value <= 0:  # type: ignore[operator]
        raise ValueError("operation id must be a positive integer")

    return value  # type: ignore[return-value]


# Endpoint files


@dataclass(frozen=True)
class EndpointInfo:
    """Identity and address one running host published in its endpoint file; never holds a token."""

    path: Path | None
    host: str
    port: int
    app_role: str
    app_name: str
    instance_id: str
    pid: int
    embedded_index: int | None
    engine_version: str
    project_version: str
    build_scope_cap: tuple[str, ...]
    scope_cap: tuple[str, ...]
    token_required: bool
    started_at: str

    def public(self) -> dict[str, Any]:
        return {
            "path": None if self.path is None else str(self.path),
            "host": self.host,
            "port": self.port,
            "appRole": self.app_role,
            "appName": self.app_name,
            "instanceId": self.instance_id,
            "pid": self.pid,
            "embeddedIndex": self.embedded_index,
            "engineVersion": self.engine_version,
            "projectVersion": self.project_version,
            "buildScopeCap": list(self.build_scope_cap),
            "scopeCap": list(self.scope_cap),
            "tokenRequired": self.token_required,
            "startedAt": self.started_at,
        }


def parse_endpoint(raw: object, path: Path | None = None) -> EndpointInfo:
    label = "endpoint" if path is None else f"endpoint file {path}"

    if not isinstance(raw, dict):
        raise EndpointFileError(f"{label} must contain a JSON object")
    if raw.get("protocolVersion") != PROTOCOL_VERSION:
        raise EndpointFileError(f"{label} speaks {raw.get('protocolVersion')!r}, expected {PROTOCOL_VERSION}")

    host = raw.get("host")
    port = raw.get("port")
    pid = raw.get("pid")
    embedded_index = raw.get("embeddedIndex")

    if not isinstance(host, str) or not host or not _is_int(port) or not 1 <= port <= 65535:
        raise EndpointFileError(f"{label} must carry a host and a port between 1 and 65535")
    if not _is_int(pid) or pid <= 0:
        raise EndpointFileError(f"{label} must carry a positive pid")
    if embedded_index is not None and (not _is_int(embedded_index) or embedded_index <= 0):
        raise EndpointFileError(f"{label} embeddedIndex must be null or a positive integer")

    for field in ("appRole", "appName", "instanceId", "engineVersion", "projectVersion", "startedAt"):
        if not isinstance(raw.get(field), str):
            raise EndpointFileError(f"{label} must carry a string {field}")

    for field in ("buildScopeCap", "scopeCap"):
        value = raw.get(field)

        if not isinstance(value, list) or any(scope not in SCOPES for scope in value):
            raise EndpointFileError(f"{label} {field} must list known scopes")

    if not isinstance(raw.get("tokenRequired"), bool):
        raise EndpointFileError(f"{label} must carry a boolean tokenRequired")

    return EndpointInfo(
        path=path,
        host=host,
        port=port,
        app_role=raw["appRole"],
        app_name=raw["appName"],
        instance_id=raw["instanceId"],
        pid=pid,
        embedded_index=embedded_index,
        engine_version=raw["engineVersion"],
        project_version=raw["projectVersion"],
        build_scope_cap=tuple(raw["buildScopeCap"]),
        scope_cap=tuple(raw["scopeCap"]),
        token_required=raw["tokenRequired"],
        started_at=raw["startedAt"],
    )


def read_endpoint_file(path: Path) -> EndpointInfo:
    try:
        raw = json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as exception:
        raise EndpointFileError(f"cannot read endpoint file {path}: {exception}") from exception

    return parse_endpoint(raw, Path(path))


def scan_endpoints(directory: Path) -> tuple[list[EndpointInfo], list[str]]:
    """Every endpoint file in a directory plus the problems of files that could not be used."""
    root = Path(directory)
    endpoints: list[EndpointInfo] = []
    problems: list[str] = []

    if not root.is_dir():
        return endpoints, [f"endpoint directory does not exist: {root}"]

    for path in sorted(root.iterdir()):
        match = ENDPOINT_FILE_PATTERN.fullmatch(path.name)

        if match is None or not path.is_file():
            continue

        try:
            endpoint = read_endpoint_file(path)
        except EndpointFileError as error:
            problems.append(str(error))
            continue

        index = int(match["index"]) if match["index"] else None

        if endpoint.app_role.lower() != match["role"] or endpoint.pid != int(match["pid"]) or endpoint.embedded_index != index:
            problems.append(f"endpoint file {path} content does not match its name")
            continue

        endpoints.append(endpoint)

    # Identity order lists each process's own host first, then its embedded clients by index
    endpoints.sort(key=lambda endpoint: (endpoint.pid, endpoint.embedded_index or 0, endpoint.app_role.lower()))
    return endpoints, problems


def discover_endpoints(
    directory: Path,
    *,
    role: str | None = None,
    pid: int | None = None,
    embedded_index: int | None = None,
    include_stale: bool = False,
) -> list[EndpointInfo]:
    """Endpoint files of running hosts; embedded_index 0 selects hosts that are not embedded clients."""
    endpoints, _ = scan_endpoints(directory)
    result: list[EndpointInfo] = []

    for endpoint in endpoints:
        if role is not None and endpoint.app_role.lower() != role.lower():
            continue
        if pid is not None and endpoint.pid != pid:
            continue
        if embedded_index is not None and (endpoint.embedded_index or 0) != embedded_index:
            continue
        # A host removes its file when it stops; a file that outlived a crash names a dead process
        if not include_stale and not is_process_running(endpoint.pid):
            continue

        result.append(endpoint)

    return result


def is_process_running(pid: int) -> bool:
    """Best-effort liveness on Windows and POSIX; other platforms report every pid as running."""
    if pid <= 0:
        return False

    if pid == os.getpid():
        return True

    if sys.platform == "win32":
        return _windows_process_running(pid)

    if os.name == "posix":
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return False
        except PermissionError:
            return True

        return True

    return True


def _windows_process_running(pid: int) -> bool:
    import ctypes
    from ctypes import wintypes

    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.OpenProcess.restype = wintypes.HANDLE
    kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel32.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel32.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION

    if not handle:
        # Access denied still proves that the process exists
        return ctypes.get_last_error() == 5

    try:
        exit_code = wintypes.DWORD()
        return bool(kernel32.GetExitCodeProcess(handle, ctypes.byref(exit_code))) and exit_code.value == 259
    finally:
        kernel32.CloseHandle(handle)


# Command line


def create_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="agent_client.py",
        description="Call an application agent host over the FOnline Agent Protocol (fonline-agent/1).",
        allow_abbrev=False,
    )
    target = parser.add_argument_group("endpoint selection (exactly one source)")
    target.add_argument("--endpoint-file", type=Path, help="Endpoint file a running host wrote into Agent.EndpointDir.")
    target.add_argument("--endpoint-dir", type=Path, help="Agent.EndpointDir to search; the filters must select one running host.")
    target.add_argument("--host", default=DEFAULT_HOST, help="Host address used with --port.")
    target.add_argument("--port", type=int, help="Host port; Agent.Port 0 hosts publish theirs in the endpoint file.")
    target.add_argument("--role", help="With --endpoint-dir: application role, for example client or mapper.")
    target.add_argument("--pid", type=int, help="With --endpoint-dir: process id of the application.")
    target.add_argument("--embedded-index", type=int, help="With --endpoint-dir: embedded client index, 0 for none.")
    target.add_argument("--include-stale", action="store_true", help="With --endpoint-dir: keep files whose process is gone.")
    parser.add_argument("--timeout", type=float, default=5.0, help="Socket timeout in seconds, added to every host-side wait.")
    parser.add_argument(
        "--token-env", default=DEFAULT_TOKEN_ENV, help="Environment variable containing the access token secret."
    )
    parser.add_argument("--scopes", help="Comma-separated scopes to request; default is everything the token allows.")
    parser.add_argument(
        "--allow-remote", action="store_true", help="Permit a non-loopback endpoint; it also needs a token and the transport stays unencrypted."
    )
    parser.add_argument("--pretty", action="store_true", help="Indent the printed JSON instead of the compact form.")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("endpoints", help="List the endpoint files of --endpoint-dir without connecting.")
    commands.add_parser("info", help="Print the initialize result: identity, granted scopes and limits.")
    commands.add_parser("ping", help="Check host liveness.")
    commands.add_parser("status", help="Read host readiness, queues and event occupancy.")
    tools = commands.add_parser("tools", help="List the tools the session may call.")
    tools.add_argument("--group", help="Only tools of this group.")
    call = commands.add_parser("call", help="Call one tool and print its operation.")
    call.add_argument("name", help="Tool name, for example app.status.")
    call_arguments = call.add_mutually_exclusive_group()
    call_arguments.add_argument("--arguments", help="Tool arguments as a JSON object.")
    call_arguments.add_argument("--arguments-file", type=Path, help="File holding the tool arguments as a JSON object.")
    call.add_argument("--actor", help="Declared initiator as a JSON object, recorded in the audit.")
    call.add_argument("--reason", help="Reason recorded in the audit; operate tools require it.")
    call.add_argument("--dry-run", action="store_true", help="Ask a tool that supports it to only report what it would do.")
    call.add_argument("--wait-ms", type=int, help="Host-side wait for the terminal status, at most 60000.")
    call.add_argument("--wait", type=float, help="Keep waiting client-side up to this many seconds for a terminal status.")
    operation = commands.add_parser("operation", help="Read one operation.")
    operation.add_argument("operation_id", type=int, help="Operation id from call.")
    operation.add_argument("--wait-ms", type=int, help="Wait for a terminal status, at most 60000.")
    cancel = commands.add_parser("cancel", help="Request cancellation of one operation.")
    cancel.add_argument("operation_id", type=int, help="Operation id from call.")
    commands.add_parser("resources", help="List the resources the session may read.")
    read = commands.add_parser("read", help="Read one resource document.")
    read.add_argument("uri", help="Resource URI, for example fo://client/state.")
    events = commands.add_parser("events", help="Read events after a sequence cursor.")
    events.add_argument("--after-seq", type=int, default=0, help="Exclusive event cursor.")
    events.add_argument("--limit", type=int, help="Maximum events to return, at most 500.")
    events.add_argument("--topic", action="append", help="Topic filter; matches the topic and its dotted children. Repeatable.")
    events.add_argument("--wait-ms", type=int, help="Long-poll until a matching event arrives, at most 60000.")
    return parser


def _json_object_argument(text: str | None, path: Path | None, label: str) -> dict[str, Any] | None:
    if text is None and path is None:
        return None

    try:
        value = json.loads(path.read_text(encoding="utf-8") if path is not None else str(text))
    except (OSError, json.JSONDecodeError) as exception:
        raise ValueError(f"{label} is not valid JSON: {exception}") from exception

    if not isinstance(value, dict):
        raise ValueError(f"{label} must be a JSON object")

    return value


def _select_endpoint(args: argparse.Namespace) -> tuple[str, int]:
    sources = [args.endpoint_file is not None, args.endpoint_dir is not None, args.port is not None]

    if sources.count(True) != 1:
        raise ValueError("select the endpoint with exactly one of --endpoint-file, --endpoint-dir or --port")

    if args.endpoint_file is not None:
        endpoint = read_endpoint_file(args.endpoint_file)
        return endpoint.host, endpoint.port

    if args.endpoint_dir is not None:
        matches = discover_endpoints(
            args.endpoint_dir, role=args.role, pid=args.pid, embedded_index=args.embedded_index, include_stale=args.include_stale
        )

        if len(matches) != 1:
            names = ", ".join(str(match.path.name if match.path else match.instance_id) for match in matches) or "none"
            raise ValueError(f"--endpoint-dir filters must select exactly one running host; matched: {names}")

        return matches[0].host, matches[0].port

    return args.host, int(args.port)


def _run_command(args: argparse.Namespace, token: str) -> tuple[Any, int]:
    if args.command == "endpoints":
        if args.endpoint_dir is None:
            raise ValueError("endpoints needs --endpoint-dir")

        matches = discover_endpoints(
            args.endpoint_dir, role=args.role, pid=args.pid, embedded_index=args.embedded_index, include_stale=args.include_stale
        )
        return {"endpoints": [match.public() for match in matches]}, EXIT_OK

    host, port = _select_endpoint(args)
    scopes = None if args.scopes is None else parse_scope_list(args.scopes)

    with AgentClient(host, port, timeout=args.timeout, allow_remote=args.allow_remote, token=token, scopes=scopes) as client:
        if args.command == "info":
            return client.session, EXIT_OK
        if args.command == "ping":
            return client.ping(), EXIT_OK
        if args.command == "status":
            return client.status(), EXIT_OK
        if args.command == "tools":
            return {"tools": client.list_tools(args.group)}, EXIT_OK
        if args.command == "call":
            operation = client.call_tool(
                args.name,
                _json_object_argument(args.arguments, args.arguments_file, "--arguments"),
                actor=_json_object_argument(args.actor, None, "--actor"),
                reason=args.reason,
                dry_run=args.dry_run,
                wait_ms=args.wait_ms,
            )

            if args.wait is not None and not is_terminal(operation):
                operation = client.wait_operation(int(operation["operationId"]), timeout=args.wait)

            failed = operation["status"] in ("failed", "cancelled")
            return operation, EXIT_OPERATION_FAILED if failed else EXIT_OK
        if args.command == "operation":
            return client.get_operation(args.operation_id, wait_ms=args.wait_ms), EXIT_OK
        if args.command == "cancel":
            return client.cancel_operation(args.operation_id), EXIT_OK
        if args.command == "resources":
            return {"resources": client.list_resources()}, EXIT_OK
        if args.command == "read":
            return client.read_resource(args.uri), EXIT_OK
        if args.command == "events":
            return client.read_events(args.after_seq, limit=args.limit, topics=args.topic, wait_ms=args.wait_ms), EXIT_OK

    raise AssertionError(f"unsupported command: {args.command}")


def main(argv: list[str] | None = None) -> int:
    args = create_parser().parse_args(argv)

    if not TOKEN_ENV_PATTERN.fullmatch(args.token_env):
        print("--token-env must be an environment variable name", file=sys.stderr)
        return EXIT_FAILED

    token = os.environ.get(args.token_env, "")

    try:
        result, exit_code = _run_command(args, token)
    except (AgentError, OSError, ValueError) as exception:
        print(f"Agent request failed: {exception}", file=sys.stderr)
        return EXIT_FAILED

    if args.pretty:
        print(json.dumps(result, ensure_ascii=False, indent=2))
    else:
        print(json.dumps(result, ensure_ascii=False, separators=(",", ":")))

    return exit_code


if __name__ == "__main__":
    raise SystemExit(main())
