"""State and helpers handed to every tool handler, including project composite tools."""

from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path
from typing import TYPE_CHECKING, Any

from agent_client import is_terminal
from agent_mcp.registry import ToolFailure, ToolRegistry
from agent_mcp.session import Endpoint, Session

if TYPE_CHECKING:
    from agent_mcp.launch import Orchestrator


DEFAULT_RESULT_TIMEOUT_MS = 60000


@dataclass
class ToolContext:
    registry: ToolRegistry
    session: Session
    orchestrator: Orchestrator
    project_root: Path
    actor_base: dict[str, Any] = field(default_factory=dict)
    client_info: dict[str, Any] = field(default_factory=dict)

    @property
    def actor(self) -> dict[str, Any]:
        """The declared initiator sent with every call: gateway identity, MCP client name and project fields."""
        actor: dict[str, Any] = {"via": "agent_mcp"}

        if self.client_info.get("name"):
            actor["client"] = str(self.client_info["name"])[:128]

        return {**actor, **self.registry.actor, **self.actor_base}

    def endpoint(self, arguments: dict[str, Any], *, tool: str | None = None) -> Endpoint:
        """The endpoint named by endpointId, else the selected one or the only one offering the tool."""
        return self.session.resolve(arguments, tool=tool)

    def request(self, arguments: dict[str, Any], method: str, params: dict[str, Any] | None = None) -> Any:
        return self.session.request(self.endpoint(arguments), method, params)

    def call(
        self,
        arguments: dict[str, Any],
        tool: str,
        tool_arguments: dict[str, Any] | None = None,
        *,
        reason: str | None = None,
        dry_run: bool = False,
        wait_ms: int | None = None,
    ) -> dict[str, Any]:
        """Call an application tool and return its operation as the host reports it, with the endpoint id."""
        endpoint = self.endpoint(arguments, tool=tool)
        operation = self.session.call_tool(
            endpoint, tool, tool_arguments, actor=self.actor, reason=reason, dry_run=dry_run, wait_ms=wait_ms
        )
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
    ) -> Any:
        """Call an application tool, wait for its end and return its result; any other outcome is a ToolFailure."""
        endpoint = self.endpoint(arguments, tool=tool)
        operation = self.session.call_tool(endpoint, tool, tool_arguments, actor=self.actor, reason=reason, dry_run=dry_run)

        if not is_terminal(operation):
            operation = self.session.wait_operation(endpoint, int(operation["operationId"]), timeout_ms)

        if operation.get("status") != "completed":
            raise ToolFailure(f"{tool} did not complete", {"endpointId": endpoint.endpoint_id, "operation": operation})

        return operation.get("result")

    def read_resource(self, arguments: dict[str, Any], uri: str) -> Any:
        """JSON document of an application resource."""
        return self.session.read_resource(self.endpoint(arguments), uri)["json"]

    def events(self, arguments: dict[str, Any], after_seq: int = 0, **options: Any) -> dict[str, Any]:
        return self.session.events(self.endpoint(arguments), after_seq, **options)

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
