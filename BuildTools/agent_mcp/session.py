"""Endpoint registry, per-endpoint catalogs and event cursors on top of the reference agent client."""

from __future__ import annotations

import re
import threading
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable

from agent_client import (
    MAX_WAIT_MS as HOST_MAX_WAIT_MS,
    SCOPES,
    AgentClient,
    AgentError,
    AuthorizationError,
    EndpointInfo,
    ProtocolError,
    RemoteError,
    is_loopback_host,
    is_terminal,
    scan_endpoints,
    is_process_running,
)
from agent_mcp.registry import InvalidArguments


MAX_WAIT_MS = 600000
DEFAULT_READY_TIMEOUT_MS = 60000
MAX_POLL_INTERVAL_MS = 5000
MAX_EVENT_PAGE = 500
PROBE_TIMEOUT_SECONDS = 1.0
CATALOG_RETRY_SECONDS = 5.0
REMOTE_SCOPES = ("observe", "operate")
CURSOR_NAME_PATTERN = re.compile(r"^[A-Za-z0-9_.:-]{1,64}$")

ClientFactory = Callable[..., AgentClient]
ProcessExitCheck = Callable[["Endpoint"], "dict[str, Any] | None"]
ReadinessProbe = Callable[["Endpoint", dict[str, Any]], list[str]]


@dataclass(frozen=True)
class Endpoint:
    """Address of one agent host and where the gateway learned it; never holds a token."""

    endpoint_id: str
    host: str
    port: int
    process_id: int | None = None
    role: str = ""
    embedded_index: int | None = None
    pid: int | None = None
    endpoint_file: str | None = None
    source: str = "manual"

    def public(self) -> dict[str, Any]:
        return {
            "endpointId": self.endpoint_id,
            "host": self.host,
            "port": self.port,
            "processId": self.process_id,
            "role": self.role,
            "embeddedIndex": self.embedded_index,
            "pid": self.pid,
            "endpointFile": self.endpoint_file,
            "source": self.source,
        }


@dataclass
class EventCursor:
    """A named event cursor a project tool owns; independent of the gateway cursor."""

    cursor: int = 0
    history_reset: bool = False


@dataclass
class EndpointState:
    cursor: int = 0
    instance_id: str | None = None
    app: dict[str, Any] | None = None
    granted_scopes: tuple[str, ...] = ()
    capabilities: dict[str, Any] = field(default_factory=dict)
    tools: list[dict[str, Any]] | None = None
    catalog_failed_at: float = 0.0
    history_reset: bool = False
    restarts: int = 0
    last_error: str = ""
    named_cursors: dict[str, EventCursor] = field(default_factory=dict)


@dataclass
class Session:
    """Owns the gateway's endpoints, their identities, tool catalogs and event cursors.

    Every request opens its own connection and performs initialize: a host serves a bounded number of
    connections, and a held one would lock out probes, diagnostics and other gateways. The registry, states
    and cursors are guarded by one lock that is never held across network I/O.
    """

    token: str
    timeout: float
    allow_remote: bool
    scopes: tuple[str, ...] | None = None
    client_factory: ClientFactory = AgentClient
    _endpoints: dict[str, Endpoint] = field(default_factory=dict)
    _states: dict[str, EndpointState] = field(default_factory=dict)
    selected_id: str | None = None
    revision: int = 0
    _lock: threading.RLock = field(default_factory=threading.RLock, repr=False, compare=False)

    # Endpoint registry

    def check_host(self, host: str) -> None:
        if is_loopback_host(host):
            return
        if not self.allow_remote:
            raise InvalidArguments(f"non-loopback endpoint {host} requires the gateway's --allow-remote option")
        if not self.token:
            raise InvalidArguments(f"non-loopback endpoint {host} requires a token")

    def add_endpoint(
        self,
        host: str,
        port: int,
        *,
        endpoint_id: str | None = None,
        process_id: int | None = None,
        role: str = "",
        embedded_index: int | None = None,
        pid: int | None = None,
        endpoint_file: str | None = None,
        source: str = "manual",
    ) -> Endpoint:
        if not isinstance(host, str) or not host:
            raise InvalidArguments("endpoint host must be a non-empty string")
        if isinstance(port, bool) or not isinstance(port, int) or not 1 <= port <= 65535:
            raise InvalidArguments("endpoint port must be an integer between 1 and 65535")

        self.check_host(host)
        identifier = endpoint_id or f"{host}:{port}"
        endpoint = Endpoint(identifier, host, port, process_id, role, embedded_index, pid, endpoint_file, source)

        with self._lock:
            if self._endpoints.get(identifier) != endpoint:
                # A new address is a different host: its catalog and cursor do not carry over
                self._states[identifier] = EndpointState()
                self.revision += 1

            self._endpoints[identifier] = endpoint

        return endpoint

    def add_endpoint_info(self, info: EndpointInfo, *, endpoint_id: str, process_id: int | None = None, source: str) -> Endpoint:
        return self.add_endpoint(
            info.host,
            info.port,
            endpoint_id=endpoint_id,
            process_id=process_id,
            role=info.app_role.lower(),
            embedded_index=info.embedded_index,
            pid=info.pid,
            endpoint_file=None if info.path is None else str(info.path),
            source=source,
        )

    def remove_endpoint(self, endpoint_id: str) -> None:
        with self._lock:
            if self._endpoints.pop(endpoint_id, None) is None:
                return

            self._states.pop(endpoint_id, None)
            self.revision += 1

            if self.selected_id == endpoint_id:
                self.selected_id = None

    def remove_process_endpoints(self, process_id: int) -> None:
        with self._lock:
            for endpoint_id in [key for key, value in self._endpoints.items() if value.process_id == process_id]:
                self.remove_endpoint(endpoint_id)

    def endpoints(self) -> list[Endpoint]:
        with self._lock:
            return list(self._endpoints.values())

    def endpoint(self, endpoint_id: str) -> Endpoint:
        with self._lock:
            endpoint = self._endpoints.get(endpoint_id)

            if endpoint is None:
                known = ", ".join(self._endpoints) or "none"
                raise InvalidArguments(f"unknown endpointId: {endpoint_id}; registered: {known}")

            return endpoint

    def state(self, endpoint: Endpoint) -> EndpointState:
        with self._lock:
            return self._states.setdefault(endpoint.endpoint_id, EndpointState())

    def resolve(self, arguments: dict[str, Any], *, tool: str | None = None) -> Endpoint:
        """The named endpoint, else the selected one, else the only one; with a tool, only endpoints offering it."""
        if "endpointId" in arguments:
            return self.endpoint(str(arguments["endpointId"]))

        with self._lock:
            if tool is not None:
                offering = [endpoint for endpoint in self._endpoints.values() if tool in self.cached_tool_names(endpoint)]
                selected = self._endpoints.get(self.selected_id or "")

                if selected is not None and selected in offering:
                    return selected
                if len(offering) == 1:
                    return offering[0]
                if len(offering) > 1:
                    names = ", ".join(endpoint.endpoint_id for endpoint in offering)
                    raise InvalidArguments(f"several endpoints offer {tool}; pass endpointId: {names}")

            if self.selected_id is not None and self.selected_id in self._endpoints:
                return self._endpoints[self.selected_id]
            if len(self._endpoints) == 1:
                return next(iter(self._endpoints.values()))
            if not self._endpoints:
                raise InvalidArguments("no endpoint is registered; connect, discover or launch one first")

            raise InvalidArguments(f"pass endpointId; registered: {', '.join(self._endpoints)}")

    def select(self, endpoint: Endpoint) -> Endpoint:
        with self._lock:
            self.selected_id = endpoint.endpoint_id

        return endpoint

    def summary(self, probe: bool = False) -> dict[str, Any]:
        entries: list[dict[str, Any]] = []

        for endpoint in self.endpoints():
            with self._lock:
                state = self.state(endpoint)
                entry = endpoint.public()
                entry["selected"] = endpoint.endpoint_id == self.selected_id
                entry["cursor"] = state.cursor
                entry["instanceId"] = state.instance_id
                entry["grantedScopes"] = list(state.granted_scopes)
                entry["tools"] = None if state.tools is None else len(state.tools)

                if state.named_cursors:
                    entry["namedCursors"] = {name: named.cursor for name, named in sorted(state.named_cursors.items())}

                if state.last_error:
                    entry["lastError"] = state.last_error

            if probe:
                entry["reachable"] = self.probe(endpoint)

            entries.append(entry)

        return {"selectedEndpointId": self.selected_id, "tokenConfigured": bool(self.token), "endpoints": entries}

    # Transport

    def requested_scopes(self, endpoint: Endpoint) -> tuple[str, ...] | None:
        if is_loopback_host(endpoint.host):
            return self.scopes

        # A remote peer reaches observation and audited operations only, whatever the token would grant
        return tuple(scope for scope in (self.scopes or SCOPES) if scope in REMOTE_SCOPES)

    def client(self, endpoint: Endpoint, timeout: float | None = None) -> AgentClient:
        return self.client_factory(
            endpoint.host,
            endpoint.port,
            timeout=self.timeout if timeout is None else min(timeout, self.timeout),
            allow_remote=self.allow_remote,
            token=self.token,
            scopes=self.requested_scopes(endpoint),
        )

    def request(self, endpoint: Endpoint, method: str, params: dict[str, Any] | None = None, *, wait_ms: int = 0) -> Any:
        client = self.client(endpoint)

        try:
            with client:
                self._observe_session(endpoint, client)
                return client.request(method, params or {}, wait_ms=wait_ms)
        except (AgentError, OSError) as error:
            with self._lock:
                self.state(endpoint).last_error = str(error)

            raise

    def initialize(self, endpoint: Endpoint, timeout: float | None = None) -> dict[str, Any]:
        """Connect, refresh identity and catalog, and return the initialize result."""
        client = self.client(endpoint, timeout)

        try:
            with client:
                self._observe_session(endpoint, client)
                assert client.session is not None
                return dict(client.session)
        except (AgentError, OSError) as error:
            with self._lock:
                self.state(endpoint).last_error = str(error)

            raise

    def probe(self, endpoint: Endpoint, timeout: float = PROBE_TIMEOUT_SECONDS) -> bool:
        try:
            self.initialize(endpoint, timeout)
            return True
        except (AgentError, OSError):
            return False

    def _observe_session(self, endpoint: Endpoint, client: AgentClient) -> None:
        app = client.app
        instance_id = str(app["instanceId"])

        with self._lock:
            state = self.state(endpoint)
            state.last_error = ""

            if state.instance_id != instance_id:
                if state.instance_id is not None:
                    # A restarted application numbers events from one again; an old cursor would hide all of them
                    state.history_reset = True
                    state.restarts += 1

                    for named in state.named_cursors.values():
                        named.cursor = 0
                        named.history_reset = True

                state.instance_id = instance_id
                state.cursor = 0
                state.tools = None

            state.app = app
            state.granted_scopes = client.granted_scopes
            state.capabilities = client.capabilities

            if state.tools is not None:
                return

        tools = client.list_tools()

        with self._lock:
            # Another thread may have stored the catalog or seen a newer instance meanwhile
            if state.instance_id == instance_id and state.tools is None:
                state.tools = tools
                state.catalog_failed_at = 0.0
                self.revision += 1

    # Catalogs

    def cached_tools(self, endpoint: Endpoint) -> list[dict[str, Any]]:
        with self._lock:
            return list(self.state(endpoint).tools or [])

    def cached_tool_names(self, endpoint: Endpoint) -> set[str]:
        with self._lock:
            return {str(tool.get("name")) for tool in self.state(endpoint).tools or []}

    def app_tools(self, endpoint: Endpoint, *, refresh: bool = False) -> list[dict[str, Any]]:
        with self._lock:
            state = self.state(endpoint)

            if refresh:
                state.tools = None

            missing = state.tools is None

        if missing:
            self.initialize(endpoint)

        return self.cached_tools(endpoint)

    def ensure_catalogs(self) -> None:
        """Fetch the tool catalog of every endpoint that has none; unreachable ones are retried later."""
        now = time.monotonic()

        for endpoint in self.endpoints():
            with self._lock:
                state = self.state(endpoint)

                if state.tools is not None or now - state.catalog_failed_at < CATALOG_RETRY_SECONDS:
                    continue

            try:
                self.initialize(endpoint, PROBE_TIMEOUT_SECONDS)
            except (AgentError, OSError):
                with self._lock:
                    state.catalog_failed_at = now

    def catalog_signature(self) -> tuple[Any, ...]:
        with self._lock:
            return tuple(
                (endpoint.endpoint_id, self.state(endpoint).instance_id, self.state(endpoint).tools is not None) for endpoint in self.endpoints()
            )

    # Protocol methods

    def object_request(self, endpoint: Endpoint, method: str, params: dict[str, Any] | None = None, *, wait_ms: int = 0) -> dict[str, Any]:
        result = self.request(endpoint, method, params, wait_ms=wait_ms)

        if not isinstance(result, dict):
            raise ProtocolError(f"{method} result must be an object")

        return result

    def call_tool(
        self,
        endpoint: Endpoint,
        name: str,
        arguments: dict[str, Any] | None,
        *,
        actor: dict[str, Any] | None,
        reason: str | None = None,
        dry_run: bool = False,
        wait_ms: int | None = None,
    ) -> dict[str, Any]:
        params: dict[str, Any] = {"name": name, "arguments": arguments or {}}

        if actor:
            params["actor"] = actor

        if reason is not None:
            params["reason"] = reason

        if dry_run:
            params["dryRun"] = True

        effective_wait = 10000

        if wait_ms is not None:
            effective_wait = clamp(wait_ms, 0, HOST_MAX_WAIT_MS)
            params["waitMs"] = effective_wait

        return self._operation(self.object_request(endpoint, "tools/call", params, wait_ms=effective_wait))

    def get_operation(self, endpoint: Endpoint, operation_id: int, wait_ms: int = 0) -> dict[str, Any]:
        wait_ms = clamp(wait_ms, 0, HOST_MAX_WAIT_MS)
        params = {"operationId": operation_id, "waitMs": wait_ms}
        return self._operation(self.object_request(endpoint, "operations/get", params, wait_ms=wait_ms))

    def cancel_operation(self, endpoint: Endpoint, operation_id: int) -> dict[str, Any]:
        return self._operation(self.object_request(endpoint, "operations/cancel", {"operationId": operation_id}))

    def wait_operation(self, endpoint: Endpoint, operation_id: int, timeout_ms: int) -> dict[str, Any]:
        """Wait for a terminal status in host-side long polls; the result reports timedOut when it did not end."""
        deadline = time.monotonic() + clamp(timeout_ms, 0, MAX_WAIT_MS) / 1000.0

        while True:
            remaining = max(int((deadline - time.monotonic()) * 1000), 0)
            operation = self.get_operation(endpoint, operation_id, min(remaining, HOST_MAX_WAIT_MS))

            if is_terminal(operation):
                return {**operation, "timedOut": False}
            if time.monotonic() >= deadline:
                return {**operation, "timedOut": True}

    def events(
        self, endpoint: Endpoint, after_seq: int, *, limit: int = 100, topics: list[str] | None = None, wait_ms: int = 0
    ) -> dict[str, Any]:
        params: dict[str, Any] = {"afterSeq": max(after_seq, 0), "limit": clamp(limit, 1, MAX_EVENT_PAGE)}

        if topics:
            params["topics"] = list(topics)

        wait_ms = clamp(wait_ms, 0, HOST_MAX_WAIT_MS)

        if wait_ms:
            params["waitMs"] = wait_ms

        result = self.object_request(endpoint, "events/read", params, wait_ms=wait_ms)
        latest = result.get("latestSeq")
        oldest = result.get("oldestSeq")
        entries = result.get("events")

        if not _is_int(latest) or not _is_int(oldest) or not isinstance(entries, list):
            raise ProtocolError("events/read result must contain integer latestSeq and oldestSeq and an events array")

        previous = params["afterSeq"]

        for entry in entries:
            sequence = entry.get("seq") if isinstance(entry, dict) else None

            if not _is_int(sequence) or not isinstance(entry.get("topic"), str):
                raise ProtocolError("every event must contain an integer seq and a topic")
            if sequence <= previous:
                raise ProtocolError("events must be newer than afterSeq and in ascending order")

            previous = sequence

        return result

    def next_events(
        self,
        endpoint: Endpoint,
        *,
        limit: int = 100,
        topics: list[str] | None = None,
        wait_ms: int = 0,
        reset: bool = False,
        seek_latest: bool = False,
        cursor_name: str | None = None,
    ) -> dict[str, Any]:
        """Events after this endpoint's cursor, or after its named cursor; the cursor moves past every returned event."""
        state = self._cursor_state(endpoint, cursor_name)

        if reset:
            with self._lock:
                state.cursor = 0

        if seek_latest:
            status = self.object_request(endpoint, "status")

            with self._lock:
                history_reset = self._take_history_reset(state)
                state.cursor = int(status.get("latestEventSeq", 0))
                return {"latestSeq": state.cursor, "events": [], "cursor": state.cursor, "historyReset": history_reset}

        with self._lock:
            cursor = state.cursor

        result = self.events(endpoint, cursor, limit=limit, topics=topics, wait_ms=wait_ms)

        with self._lock:
            history_reset = self._take_history_reset(state)

        # The request itself may have observed a restart and moved the cursor to zero
        if history_reset and cursor != 0:
            result = self.events(endpoint, 0, limit=limit, topics=topics)
            cursor = 0

        latest = int(result["latestSeq"])
        oldest = int(result["oldestSeq"])
        entries = result["events"]

        if latest < cursor:
            history_reset = True
            cursor = 0
            result = self.events(endpoint, 0, limit=limit, topics=topics)
            entries = result["events"]

        with self._lock:
            # A partial or filtered page continues after its last event; an empty one has scanned up to latestSeq
            state.cursor = max(cursor, int(entries[-1]["seq"]) if entries else latest)
            new_cursor = state.cursor

        # Events between the cursor and the oldest retained one were evicted before this read
        dropped = max(oldest - cursor - 1, 0) if oldest else 0
        return {
            "latestSeq": latest,
            "oldestSeq": oldest,
            "events": entries,
            "cursor": new_cursor,
            "historyReset": history_reset,
            "eventsDropped": dropped,
        }

    def _cursor_state(self, endpoint: Endpoint, cursor_name: str | None) -> EndpointState | EventCursor:
        if cursor_name is None:
            return self.state(endpoint)

        if not isinstance(cursor_name, str) or not CURSOR_NAME_PATTERN.fullmatch(cursor_name):
            raise InvalidArguments(f"event cursor name must match {CURSOR_NAME_PATTERN.pattern}: {cursor_name!r}")

        with self._lock:
            state = self.state(endpoint)
            named = state.named_cursors.get(cursor_name)

            if named is None:
                # A new cursor starts at the oldest retained event, as the gateway cursor does
                named = state.named_cursors[cursor_name] = EventCursor()

            return named

    def _take_history_reset(self, state: EndpointState | EventCursor) -> bool:
        history_reset = state.history_reset
        state.history_reset = False
        return history_reset

    def list_resources(self, endpoint: Endpoint, timeout: float | None = None) -> list[dict[str, Any]]:
        client = self.client(endpoint, timeout)

        with client:
            self._observe_session(endpoint, client)
            return client.list_resources()

    def read_resource(self, endpoint: Endpoint, uri: str, *, after_seq: int | None = None, wait_ms: int = 0) -> dict[str, Any]:
        """Read a resource; with after_seq the host waits up to wait_ms for a newer seq and reports timedOut."""
        params: dict[str, Any] = {"uri": uri}
        wait_ms = clamp(wait_ms, 0, HOST_MAX_WAIT_MS)

        if after_seq is not None:
            params["afterSeq"] = max(int(after_seq), 0)

            if wait_ms:
                params["waitMs"] = wait_ms

        client = self.client(endpoint)

        try:
            with client:
                self._observe_session(endpoint, client)

                # An older host would ignore the version and answer at once, which a caller would take for an update
                if after_seq is not None and not client.capabilities.get("resourceWait"):
                    raise InvalidArguments(f"endpoint {endpoint.endpoint_id} does not support waiting for a resource version")

                result = client.request("resources/read", params, wait_ms=wait_ms)
        except (AgentError, OSError) as error:
            with self._lock:
                self.state(endpoint).last_error = str(error)

            raise

        if not isinstance(result, dict) or result.get("uri") != uri or not _is_int(result.get("seq")) or "json" not in result:
            raise ProtocolError("resources/read result must echo the uri and carry an integer seq and json")

        return result

    def _operation(self, result: dict[str, Any]) -> dict[str, Any]:
        if not _is_int(result.get("operationId")) or not isinstance(result.get("status"), str):
            raise ProtocolError("operation result must contain an integer operationId and a status")

        return result

    # Discovery

    def discover(
        self,
        directory: Path,
        *,
        role: str | None = None,
        pid: int | None = None,
        embedded_index: int | None = None,
        include_stale: bool = False,
        process_id: int | None = None,
        prune: bool = True,
        source: str = "discovered",
    ) -> dict[str, Any]:
        """Register the endpoint files of running hosts in a directory; drop registered files that are gone."""
        found, problems = scan_endpoints(directory)
        registered: list[Endpoint] = []
        stale: list[str] = []
        seen: set[str] = set()

        for info in found:
            if role is not None and info.app_role.lower() != role.lower():
                continue
            if pid is not None and info.pid != pid:
                continue
            if embedded_index is not None and (info.embedded_index or 0) != embedded_index:
                continue
            if not include_stale and not is_process_running(info.pid):
                stale.append(str(info.path))
                continue

            endpoint_id = endpoint_id_for(info, process_id)
            seen.add(endpoint_id)

            try:
                registered.append(self.add_endpoint_info(info, endpoint_id=endpoint_id, process_id=process_id, source=source))
            except InvalidArguments as error:
                problems.append(str(error))

        if prune:
            root = str(Path(directory).resolve())

            # endpoints() is a snapshot; removing from it while iterating is safe
            for endpoint in self.endpoints():
                in_directory = endpoint.endpoint_file is not None and str(Path(endpoint.endpoint_file).resolve().parent) == root

                if in_directory and endpoint.endpoint_id not in seen and endpoint.process_id == process_id:
                    self.remove_endpoint(endpoint.endpoint_id)

        return {"endpoints": [endpoint.public() for endpoint in registered], "stale": stale, "problems": problems}

    # Readiness

    def wait_ready(
        self,
        endpoints: list[Endpoint],
        arguments: dict[str, Any],
        readiness: ReadinessProbe,
        process_exit: ProcessExitCheck,
        stop: threading.Event | None = None,
    ) -> dict[str, Any]:
        """Poll until every endpoint is ready, one fails, timeoutMs ends or stop is set; stopped reports a set stop."""
        timeout_ms = clamp(int(arguments.get("timeoutMs", DEFAULT_READY_TIMEOUT_MS)), 0, MAX_WAIT_MS)
        poll_interval_ms = clamp(int(arguments.get("pollIntervalMs", 250)), 0, MAX_POLL_INTERVAL_MS)
        deadline = time.monotonic() + timeout_ms / 1000.0
        states = {endpoint.endpoint_id: {"endpoint": endpoint.public(), "ready": False, "attempts": 0} for endpoint in endpoints}

        while True:
            failed = False

            for endpoint in endpoints:
                state = states[endpoint.endpoint_id]

                if state["ready"]:
                    continue

                polled = self.poll_ready(endpoint, arguments, readiness)
                terminal = bool(polled.pop("terminal", False))
                exit_state = None if polled["ready"] else process_exit(endpoint)
                state.update(polled)
                state["attempts"] += 1

                if exit_state is not None:
                    state.update(exit_state)

                failed = failed or terminal or exit_state is not None

            ready = all(state["ready"] for state in states.values())
            stopped = stop is not None and stop.is_set()

            if ready or failed or stopped or time.monotonic() >= deadline:
                result = {"ready": ready, "timedOut": not ready and not failed and not stopped, "endpoints": list(states.values())}

                if stopped and not ready:
                    result["stopped"] = True

                return result

            if poll_interval_ms > 0:
                if stop is not None:
                    stop.wait(poll_interval_ms / 1000.0)
                else:
                    time.sleep(poll_interval_ms / 1000.0)

    def poll_ready(self, endpoint: Endpoint, arguments: dict[str, Any], readiness: ReadinessProbe) -> dict[str, Any]:
        try:
            missing = list(readiness(endpoint, arguments))
        except OSError as exception:
            # The host may simply not listen yet while its application starts
            return {"ready": False, "missing": ["host"], "error": str(exception)}
        except AuthorizationError as exception:
            return {"ready": False, "missing": ["host"], "error": str(exception), "terminal": True}
        except (ProtocolError, RemoteError) as exception:
            return {"ready": False, "missing": ["host"], "error": str(exception)}

        return {"ready": not missing, "missing": missing}


def endpoint_id_for(info: EndpointInfo, process_id: int | None) -> str:
    """Stable id: p<process>.<role>[.<index>] for launched hosts, <role>-<pid>[-<index>] for discovered ones."""
    role = info.app_role.lower()

    if process_id is not None:
        return f"p{process_id}.{role}" + ("" if info.embedded_index is None else f".{info.embedded_index}")

    return f"{role}-{info.pid}" + ("" if info.embedded_index is None else f"-{info.embedded_index}")


def clamp(value: int, minimum: int, maximum: int) -> int:
    return max(minimum, min(int(value), maximum))


def _is_int(value: object) -> bool:
    return isinstance(value, int) and not isinstance(value, bool)
