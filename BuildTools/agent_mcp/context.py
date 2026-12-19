"""State and helpers handed to every tool handler, including project composite tools."""

from __future__ import annotations

import dataclasses
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import TYPE_CHECKING, Any

from agent_client import MAX_WAIT_MS as HOST_MAX_WAIT_MS, is_terminal
from agent_mcp.control import CallCancelled, CallControl, DeadlineExceeded
from agent_mcp.registry import InvalidArguments, ToolFailure, ToolRegistry
from agent_mcp.session import MAX_WAIT_MS, Endpoint, Session, clamp

if TYPE_CHECKING:
    from agent_mcp.launch import Orchestrator


DEFAULT_RESULT_TIMEOUT_MS = 60000
DEFAULT_CALL_WAIT_MS = 10000
# Host-side waits are cut into slices so a cancellation or deadline is noticed and progress forwarded
OPERATION_POLL_SLICE_MS = 1000


@dataclass
class ToolContext:
    registry: ToolRegistry
    session: Session
    orchestrator: Orchestrator
    project_root: Path
    actor_base: dict[str, Any] = field(default_factory=dict)
    client_info: dict[str, Any] = field(default_factory=dict)
    control: CallControl = field(default_factory=CallControl)
    endpoint_ids: list[str] = field(default_factory=list)

    def for_call(self, control: CallControl) -> ToolContext:
        """A context for one MCP request: shared gateway state, its own control and endpoint record."""
        return dataclasses.replace(self, control=control, endpoint_ids=[])

    @property
    def actor(self) -> dict[str, Any]:
        """The declared initiator sent with every call: gateway identity, MCP client name and project fields."""
        actor: dict[str, Any] = {"via": "agent_mcp"}

        if self.client_info.get("name"):
            actor["client"] = str(self.client_info["name"])[:128]

        return {**actor, **self.registry.actor, **self.actor_base}

    # Cancellation, deadline and progress

    @property
    def cancelled(self) -> bool:
        """The MCP client cancelled this request; a handler stops and its result is never sent."""
        return self.control.cancelled

    @property
    def cancel_event(self) -> Any:
        """threading.Event set when the request is cancelled; wait on it instead of sleeping."""
        return self.control.cancel_event

    @property
    def deadline(self) -> float | None:
        """time.monotonic() value at which this call expires, or None."""
        return self.control.deadline

    def remaining_ms(self, default: int | None = None) -> int | None:
        """Milliseconds left before the deadline, or default without one."""
        remaining = self.control.remaining_seconds()
        return default if remaining is None else int(remaining * 1000)

    def limit_deadline(self, timeout_ms: int) -> None:
        """Bring the call deadline forward, for example to a timeoutMs argument; never extends it."""
        self.control.limit_deadline(timeout_ms)

    def raise_if_cancelled(self) -> None:
        """Raise CallCancelled after a cancellation and DeadlineExceeded after the deadline."""
        self.control.raise_if_stopped()

    def sleep(self, seconds: float) -> None:
        """Sleep up to seconds; raises as raise_if_cancelled when the call is cancelled or expires meanwhile."""
        self.control.wait(seconds)
        self.control.raise_if_stopped()

    def report_progress(self, progress: float, total: float | None = None, message: str | None = None) -> bool:
        """Send MCP notifications/progress when the client asked for progress; values must increase."""
        return self.control.report_progress(progress, total, message)

    # Endpoints and requests

    def endpoint(self, arguments: dict[str, Any], *, tool: str | None = None) -> Endpoint:
        """The endpoint named by endpointId, else the selected one or the only one offering the tool."""
        endpoint = self.session.resolve(arguments, tool=tool)

        if endpoint.endpoint_id not in self.endpoint_ids:
            self.endpoint_ids.append(endpoint.endpoint_id)

        return endpoint

    def request(self, arguments: dict[str, Any], method: str, params: dict[str, Any] | None = None) -> Any:
        return self.session.request(self.endpoint(arguments), method, params)

    # Application tools and operations

    def call(
        self,
        arguments: dict[str, Any],
        tool: str,
        tool_arguments: dict[str, Any] | None = None,
        *,
        reason: str | None = None,
        dry_run: bool = False,
        wait_ms: int | None = None,
        timeout_ms: int | None = None,
    ) -> dict[str, Any]:
        """Call an application tool and return its operation with the endpoint id.

        wait_ms (default 10000) returns the operation as it stands when the wait ends; timeout_ms waits up to
        600000 and adds timedOut. Progress is forwarded; a cancellation cancels the operation on the host.
        """
        if wait_ms is not None and timeout_ms is not None:
            raise InvalidArguments("pass at most one of waitMs and timeoutMs")

        endpoint = self.endpoint(arguments, tool=tool)
        total_ms = DEFAULT_CALL_WAIT_MS if wait_ms is None and timeout_ms is None else int(timeout_ms if wait_ms is None else wait_ms)
        total_ms = clamp(total_ms, 0, HOST_MAX_WAIT_MS if timeout_ms is None else MAX_WAIT_MS)
        started = time.monotonic()
        operation = self.start_operation(endpoint, tool, tool_arguments, reason=reason, dry_run=dry_run, wait_ms=total_ms)
        operation = self.await_operation(endpoint, operation, total_ms - _elapsed_ms(started))

        if timeout_ms is None:
            operation.pop("timedOut", None)

        return {"endpointId": endpoint.endpoint_id, **operation}

    def call_result(
        self,
        arguments: dict[str, Any],
        tool: str,
        tool_arguments: dict[str, Any] | None = None,
        *,
        reason: str | None = None,
        dry_run: bool = False,
        timeout_ms: int = DEFAULT_RESULT_TIMEOUT_MS,
        cancel_on_timeout: bool = True,
        forward_progress: bool = True,
    ) -> Any:
        """Call an application tool, wait for its end and return its result; any other outcome is a ToolFailure.

        The wait ends at timeout_ms or the call deadline, whichever comes first; the operation is then cancelled
        on the host unless cancel_on_timeout is false. A cancellation of the MCP request always cancels it.
        """
        endpoint = self.endpoint(arguments, tool=tool)
        timeout_ms = clamp(timeout_ms, 0, MAX_WAIT_MS)
        started = time.monotonic()
        operation = self.start_operation(endpoint, tool, tool_arguments, reason=reason, dry_run=dry_run, wait_ms=timeout_ms)
        operation = self.await_operation(endpoint, operation, timeout_ms - _elapsed_ms(started), forward_progress=forward_progress)

        if operation.get("timedOut") and cancel_on_timeout:
            operation = {**self.session.cancel_operation(endpoint, int(operation["operationId"])), "timedOut": True}

        if operation.get("status") != "completed":
            raise ToolFailure(f"{tool} did not complete", {"endpointId": endpoint.endpoint_id, "operation": operation})

        return operation.get("result")

    def start_operation(
        self,
        endpoint: Endpoint,
        tool: str,
        tool_arguments: dict[str, Any] | None,
        *,
        reason: str | None = None,
        dry_run: bool = False,
        wait_ms: int = DEFAULT_CALL_WAIT_MS,
    ) -> dict[str, Any]:
        """Start an application tool; the host waits for its end up to one poll slice of wait_ms."""
        self.raise_if_cancelled()
        first_wait = min(max(wait_ms, 0), OPERATION_POLL_SLICE_MS, self._slice_ms())
        return self.session.call_tool(
            endpoint, tool, tool_arguments, actor=self.actor, reason=reason, dry_run=dry_run, wait_ms=first_wait
        )

    def await_operation(
        self,
        endpoint: Endpoint,
        operation: dict[str, Any],
        timeout_ms: int,
        *,
        forward_progress: bool = True,
        cancel_on_abort: bool = True,
    ) -> dict[str, Any]:
        """Wait up to timeout_ms for a terminal status in short host-side polls; the result carries timedOut.

        A cancellation of the MCP request raises CallCancelled and the call deadline raises DeadlineExceeded;
        both first cancel the operation on the host unless cancel_on_abort is false.
        """
        operation_id = int(operation["operationId"])
        wait_end = time.monotonic() + clamp(timeout_ms, 0, MAX_WAIT_MS) / 1000.0

        while True:
            if forward_progress:
                self._forward_operation_progress(operation)

            if is_terminal(operation):
                return {**operation, "timedOut": False}

            if self.control.cancelled or self.control.expired:
                self._abort_operation(endpoint, operation, cancel_on_abort)

            remaining_ms = int((wait_end - time.monotonic()) * 1000)

            if remaining_ms <= 0:
                return {**operation, "timedOut": True}

            operation = self.session.get_operation(endpoint, operation_id, min(remaining_ms, OPERATION_POLL_SLICE_MS, self._slice_ms()))

    def _slice_ms(self) -> int:
        remaining = self.remaining_ms()
        return OPERATION_POLL_SLICE_MS if remaining is None else remaining

    def _abort_operation(self, endpoint: Endpoint, operation: dict[str, Any], cancel_on_abort: bool) -> None:
        if cancel_on_abort:
            operation = self.session.cancel_operation(endpoint, int(operation["operationId"]))

        if self.control.cancelled:
            raise CallCancelled(self.control.cancel_reason or "request cancelled")

        raise DeadlineExceeded("call deadline exceeded", {"error": "call deadline exceeded", "endpointId": endpoint.endpoint_id, "operation": operation})

    def _forward_operation_progress(self, operation: dict[str, Any]) -> None:
        progress = operation.get("progress")

        if isinstance(progress, (int, float)) and not isinstance(progress, bool) and operation.get("status") == "running":
            self.control.report_progress(float(progress), 1.0, str(operation.get("message") or "") or None)

    # Resources and events

    def read_resource(self, arguments: dict[str, Any], uri: str) -> Any:
        """JSON document of an application resource."""
        return self.session.read_resource(self.endpoint(arguments), uri)["json"]

    def wait_resource(self, arguments: dict[str, Any], uri: str, after_seq: int, timeout_ms: int) -> dict[str, Any]:
        """Wait up to timeout_ms for a version of a resource newer than after_seq; returns {uri, seq, json, timedOut}.

        Needs a host that announces the resourceWait capability. Waits in short host-side polls, so a cancellation
        raises CallCancelled and the call deadline DeadlineExceeded.
        """
        endpoint = self.endpoint(arguments)
        wait_end = time.monotonic() + clamp(timeout_ms, 0, MAX_WAIT_MS) / 1000.0

        while True:
            self.raise_if_cancelled()
            remaining_ms = max(int((wait_end - time.monotonic()) * 1000), 0)
            document = self.session.read_resource(endpoint, uri, after_seq=after_seq, wait_ms=min(remaining_ms, OPERATION_POLL_SLICE_MS, self._slice_ms()))

            if int(document["seq"]) > after_seq:
                return {**document, "timedOut": False}

            if time.monotonic() >= wait_end:
                return {**document, "timedOut": True}

    def events(self, arguments: dict[str, Any], after_seq: int = 0, **options: Any) -> dict[str, Any]:
        return self.session.events(self.endpoint(arguments), after_seq, **options)

    def next_events(
        self,
        arguments: dict[str, Any],
        cursor: str,
        *,
        topics: list[str] | None = None,
        limit: int = 100,
        wait_ms: int = 0,
        reset: bool = False,
        seek_latest: bool = False,
    ) -> dict[str, Any]:
        """Events after a named cursor this tool owns on the endpoint; the gateway cursor does not move.

        The cursor survives between calls, restarts at zero with historyReset after an application restart, and
        reports eventsDropped like the gateway's next_events.
        """
        endpoint = self.endpoint(arguments)
        result = self.session.next_events(
            endpoint, limit=limit, topics=topics, wait_ms=wait_ms, reset=reset, seek_latest=seek_latest, cursor_name=cursor
        )
        return {"endpointId": endpoint.endpoint_id, **result}

    # Processes

    def launch(self, arguments: dict[str, Any]) -> dict[str, Any]:
        """Launch through the orchestrator; a cancellation stops the launched tree."""
        return self.orchestrator.launch(arguments, stop=self.control.cancel_event)

    def run_command(
        self,
        command: list[str],
        *,
        cwd: str | Path | None = None,
        env: dict[str, str] | None = None,
        timeout_ms: int | None = None,
        output: str | Path | None = None,
        background: bool = False,
        max_output_bytes: int | None = None,
        label: str = "command",
    ) -> dict[str, Any]:
        """Run a project command under process ownership with its output captured to a file.

        A foreground run waits for exit, timeout_ms or the call deadline (the tree is killed and timedOut set) and
        returns the exit code and the output tail; a cancellation kills the tree. A background run returns at once
        with a processId for the processes, logs and stop_process tools.
        """
        self.raise_if_cancelled()
        remaining = self.remaining_ms()
        deadline_bound = remaining is not None and not background and (timeout_ms is None or remaining < timeout_ms)
        effective_timeout = remaining if deadline_bound else timeout_ms
        result = self.orchestrator.run_command(
            command,
            cwd=cwd,
            env=env,
            timeout_ms=effective_timeout,
            output=output,
            background=background,
            max_output_bytes=max_output_bytes,
            label=label,
            stop=None if background else self.control.cancel_event,
        )

        if result.get("cancelled"):
            raise CallCancelled(self.control.cancel_reason or "request cancelled")

        if deadline_bound and result.get("timedOut"):
            raise DeadlineExceeded("call deadline exceeded", {"error": "call deadline exceeded", "command": result})

        return result

    # Readiness

    def readiness_missing(self, endpoint: Endpoint, arguments: dict[str, Any]) -> list[str]:
        """Names of the readiness conditions an endpoint does not meet yet."""
        gate = self.registry.readiness

        if gate.check is not None:
            return list(gate.check(self, endpoint, arguments))

        requested = arguments.get("requireFields")
        fields = list(gate.fields) if requested is None else [str(name) for name in requested]

        if gate.resource is not None:
            document = self.session.read_resource(endpoint, gate.resource)["json"]
        else:
            document = self.session.object_request(endpoint, "status")
            fields = fields or ["ready"]

        if not isinstance(document, dict):
            return list(fields) or ["document"]

        return [name for name in fields if not document.get(name)]


def _elapsed_ms(started: float) -> int:
    return int((time.monotonic() - started) * 1000)
