from __future__ import annotations

import io
import json
import os
import queue
import shutil
import socket
import socketserver
import subprocess
import sys
import tempfile
import textwrap
import threading
import time
from pathlib import Path
from typing import Any, Callable, Iterator
from unittest.mock import patch

import pytest


ENGINE_ROOT = Path(__file__).resolve().parents[2]
BUILD_TOOLS = ENGINE_ROOT / "BuildTools"
SAMPLE_DIR = ENGINE_ROOT / "Examples" / "AgentSample"
GATEWAY = BUILD_TOOLS / "agent_mcp"
sys.path.insert(0, str(BUILD_TOOLS))
sys.path.insert(0, str(SAMPLE_DIR))

import agent_sample  # noqa: E402
from agent_mcp import advisory, cli, process_owner, runner  # noqa: E402
from agent_mcp.app_tools import parse_resource_uri, resource_uri  # noqa: E402
from agent_mcp.context import ToolContext  # noqa: E402
from agent_mcp.core_tools import register_core_tools  # noqa: E402
from agent_mcp.launch import (  # noqa: E402
    LaunchProfileError,
    Orchestrator,
    expected_endpoints,
    format_setting_value,
    parse_launch_profile,
)
from agent_mcp.registry import (  # noqa: E402
    InvalidArguments,
    ProjectModuleError,
    ToolRegistry,
    load_project_module,
    object_schema,
    register_project_module,
    validate_arguments,
)
from agent_mcp.server import McpServer  # noqa: E402
from agent_mcp.session import Session  # noqa: E402
from agent_mcp.stdio import read_frame  # noqa: E402

OWNERSHIP_PLATFORM = sys.platform == "win32" or sys.platform.startswith("linux")
CORE_TOOLS = [
    "endpoints", "connect", "discover", "info", "ping", "status", "tools", "wait_ready",
    "call", "operation", "wait_operation", "cancel_operation",
    "events", "next_events", "resources", "read_resource",
    "launch_options", "launch", "processes", "stop_process", "logs", "report",
]
SAMPLE_APP_TOOLS = ["fo_app_info", "fo_app_status", "fo_sample_count", "fo_sample_echo", "fo_sample_fail", "fo_sample_move", "fo_sample_reset"]


# Fixtures and helpers


class SampleHost:
    """An in-process Engine-compatible host with the sample tools and an endpoint directory."""

    def __init__(self, **options: Any) -> None:
        self.directory = Path(tempfile.mkdtemp(prefix="agent_mcp_test_"))
        options.setdefault("endpoint_dir", self.directory)
        self.host = agent_sample.SampleHost(**options)
        agent_sample.install_sample_tools(self.host)
        self.host.start()
        self.host.set_ready(True, "test")
        self.port = self.host.port

    def close(self) -> None:
        self.host.stop()
        shutil.rmtree(self.directory, ignore_errors=True)


class ScriptedPeer:
    """A scripted agent host: initialize is answered with an identity, every other request by responder(request)."""

    def __init__(self, responder: Callable[[dict[str, Any]], bytes | None], instance_id: Callable[[], str] = lambda: "0000000000000001") -> None:
        self.responder = responder
        self.requests: list[dict[str, Any]] = []
        peer = self

        class Handler(socketserver.StreamRequestHandler):
            def handle(self) -> None:
                try:
                    self._serve()
                except OSError:
                    # The client gave up on its connection, which is what a timeout test provokes
                    return

            def _serve(self) -> None:
                while True:
                    line = self.rfile.readline()

                    if not line:
                        return

                    request = json.loads(line)
                    peer.requests.append(request)

                    if request["method"] == "initialize":
                        answer: bytes | None = reply(request, initialize_result(instance_id()))
                    elif request["method"] == "tools/list":
                        answer = reply(request, {"tools": []})
                    else:
                        answer = peer.responder(request)

                    if answer is None:
                        return

                    self.wfile.write(answer)
                    self.wfile.flush()

        class Server(socketserver.ThreadingTCPServer):
            daemon_threads = True
            allow_reuse_address = True

        self.server = Server(("127.0.0.1", 0), Handler)
        self.port = int(self.server.server_address[1])
        self.thread = threading.Thread(target=self.server.serve_forever, kwargs={"poll_interval": 0.05}, daemon=True)
        self.thread.start()

    def close(self) -> None:
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(timeout=5)


def initialize_result(instance_id: str) -> dict[str, Any]:
    return {
        "protocolVersion": "fonline-agent/1",
        "app": {
            "protocolVersion": "fonline-agent/1", "appRole": "Client", "appName": "Peer", "instanceId": instance_id, "pid": 1,
            "embeddedIndex": None, "engineVersion": "t", "projectVersion": "t", "buildScopeCap": ["observe"], "scopeCap": ["observe"],
            "tokenRequired": False,
        },
        "grantedScopes": ["observe"],
        "tokenLabel": "loopback",
        "limits": {"maxLineBytes": 1048576, "maxWaitMs": 60000, "maxEventLimit": 500},
    }


def reply(request: dict[str, Any], result: Any) -> bytes:
    return json.dumps({"jsonrpc": "2.0", "id": request["id"], "result": result}).encode("utf-8") + b"\n"


@pytest.fixture
def host() -> Iterator[SampleHost]:
    sample = SampleHost()
    yield sample
    sample.close()


def make_server(
    tmp_path: Path,
    port: int | None = None,
    *,
    token: str = "",
    allow_remote: bool = False,
    profile: dict[str, Any] | None = None,
    registry: ToolRegistry | None = None,
    timeout: float = 2.0,
    tool_profile: str = "full",
    actor: dict[str, Any] | None = None,
) -> McpServer:
    root = tmp_path.resolve()

    if registry is None:
        registry = ToolRegistry(prefix="fo_")
        register_core_tools(registry)

    active = registry.activate(tool_profile)
    session = Session(token=token, timeout=timeout, allow_remote=allow_remote, scopes=active.scopes)

    if port is not None:
        session.add_endpoint("127.0.0.1", port, endpoint_id="default")

    orchestrator = Orchestrator(
        root, session, parse_launch_profile(profile) if profile else None, registry, token_env="FONLINE_AGENT_TOKEN", endpoint_root=root / "endpoints"
    )
    server = McpServer(registry, ToolContext(registry, session, orchestrator, root, actor or {}), name="test", version="1")
    server.initialized = True
    return server


def rpc(server: McpServer, method: str, params: dict[str, Any] | None = None, request_id: Any = 1) -> dict[str, Any]:
    response = server.handle({"jsonrpc": "2.0", "id": request_id, "method": method, "params": params or {}})
    assert response is not None
    return response


def tool(server: McpServer, name: str, arguments: dict[str, Any] | None = None) -> tuple[dict[str, Any], bool]:
    response = rpc(server, "tools/call", {"name": name, "arguments": arguments or {}})
    assert "result" in response, response
    return json.loads(response["result"]["content"][0]["text"]), bool(response["result"]["isError"])


def tool_ok(server: McpServer, name: str, arguments: dict[str, Any] | None = None) -> dict[str, Any]:
    payload, is_error = tool(server, name, arguments)
    assert not is_error, payload
    return payload


def tool_names(server: McpServer) -> list[str]:
    return [entry["name"] for entry in rpc(server, "tools/list")["result"]["tools"]]


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
        probe.bind(("127.0.0.1", 0))
        return int(probe.getsockname()[1])


# MCP framing and dispatch


def test_initialize_negotiates_the_protocol_version_and_capabilities(tmp_path: Path) -> None:
    server = make_server(tmp_path)

    accepted = rpc(server, "initialize", {"protocolVersion": "2025-06-18", "clientInfo": {"name": "agent-x", "version": "2"}})["result"]
    fallback = rpc(server, "initialize", {"protocolVersion": "1999-01-01"})["result"]

    assert accepted["protocolVersion"] == "2025-06-18"
    assert fallback["protocolVersion"] == "2025-11-25"
    assert accepted["capabilities"] == {"tools": {"listChanged": True}, "resources": {"subscribe": False, "listChanged": True}}
    assert accepted["serverInfo"] == {"name": "test", "version": "1"}
    assert "instructions" not in accepted
    assert server.context.client_info == {"name": "agent-x", "version": "2"}

    server.registry.set_instructions("Read the project guide first.")
    server.registry.add_prompt("game_guide", lambda arguments: "go", description="Guide prompt")
    extended = rpc(server, "initialize", {"protocolVersion": "2025-11-25"})["result"]

    assert extended["instructions"] == "Read the project guide first."
    assert set(extended["capabilities"]) == {"tools", "resources", "prompts"}


@pytest.mark.parametrize(
    ("message", "code"),
    [
        ([{"jsonrpc": "2.0", "id": 1, "method": "ping"}], -32600),
        ("ping", -32600),
        ({"jsonrpc": "1.0", "id": 1, "method": "ping"}, -32600),
        ({"jsonrpc": "2.0", "id": 1, "method": ""}, -32600),
        ({"jsonrpc": "2.0", "id": True, "method": "ping"}, -32600),
        ({"jsonrpc": "2.0", "id": None, "method": "ping"}, -32600),
        ({"jsonrpc": "2.0", "id": 1, "method": "ping", "params": []}, -32602),
        ({"jsonrpc": "2.0", "id": 1, "method": "sampling/createMessage"}, -32601),
    ],
)
def test_malformed_requests_get_json_rpc_errors(tmp_path: Path, message: Any, code: int) -> None:
    response = make_server(tmp_path).handle(message)

    assert response is not None
    assert response["error"]["code"] == code


def test_notifications_and_client_responses_get_no_reply(tmp_path: Path) -> None:
    server = make_server(tmp_path)
    server.initialized = False

    assert server.handle({"jsonrpc": "2.0", "method": "notifications/initialized"}) is None
    assert server.initialized is True
    assert server.handle({"jsonrpc": "2.0", "method": "tools/call", "params": {"name": "fo_launch"}}) is None
    assert server.handle({"jsonrpc": "2.0", "id": 5, "result": {}}) is None


def test_tool_calls_validate_names_and_arguments(tmp_path: Path) -> None:
    server = make_server(tmp_path)

    unknown = rpc(server, "tools/call", {"name": "fo_missing"})
    extra = rpc(server, "tools/call", {"name": "fo_status", "arguments": {"token": "secret"}})
    wrong_type = rpc(server, "tools/call", {"name": "fo_operation", "arguments": {"operationId": "1"}})
    missing = rpc(server, "tools/call", {"name": "fo_call", "arguments": {}})
    bad_arguments = rpc(server, "tools/call", {"name": "fo_status", "arguments": [1]})
    nothing_registered = rpc(server, "tools/call", {"name": "fo_status", "arguments": {}})

    assert unknown["error"]["code"] == -32602
    assert "token" in extra["error"]["message"] and extra["error"]["code"] == -32602
    assert wrong_type["error"]["code"] == -32602
    assert "tool is required" in missing["error"]["message"]
    assert bad_arguments["error"]["code"] == -32602
    assert "no endpoint is registered" in nothing_registered["error"]["message"]


def test_serve_loop_recovers_from_bad_frames(tmp_path: Path) -> None:
    server = make_server(tmp_path)
    oversized = b'{"jsonrpc":"2.0","id":9,"method":"ping","pad":"' + b"x" * 2048 + b'"}\n'
    stream = io.BytesIO(
        b'{"jsonrpc":"2.0","id":1,"method":"ping"}\n'
        + b"\n"
        + b"\xff\xfe\n"
        + oversized
        + b'{"jsonrpc":"2.0","method":"notifications/initialized"}\r\n'
        + b'{"jsonrpc":"2.0","id":2,"method":"ping"}\n'
        + b'{"jsonrpc":"2.0","id":3,"method":"ping"}'
    )
    output = io.BytesIO()

    server.serve(stream, output, 1024)

    responses = [json.loads(line) for line in output.getvalue().splitlines()]
    assert [response.get("id") for response in responses] == [1, None, None, 2, None]
    assert responses[1]["error"]["code"] == -32700
    assert responses[2]["error"]["code"] == -32600
    assert responses[4]["error"]["code"] == -32700
    assert "not newline terminated" in responses[4]["error"]["message"]


def test_read_frame_accepts_exact_limit_and_rejects_one_byte_more() -> None:
    assert read_frame(io.BytesIO(b"a" * 1024 + b"\n"), 1024) == b"a" * 1024

    stream = io.BytesIO(b"a" * 1025 + b"\nnext\n")
    with pytest.raises(Exception, match="exceeds 1024 bytes"):
        read_frame(stream, 1024)
    assert read_frame(stream, 1024) == b"next"
    assert read_frame(stream, 1024) is None


def test_internal_handler_errors_keep_the_session_alive(tmp_path: Path) -> None:
    registry = ToolRegistry(prefix="fo_")
    registry.add_tool("broken", lambda context, arguments: 1 / 0, description="Always fails")
    server = make_server(tmp_path, registry=registry)

    response = rpc(server, "tools/call", {"name": "broken"})

    assert response["error"]["code"] == -32603
    assert "ZeroDivisionError" in response["error"]["message"]
    assert rpc(server, "ping")["result"] == {}


def test_tool_results_are_compact_json(tmp_path: Path, host: SampleHost) -> None:
    server = make_server(tmp_path, host.port)
    text = rpc(server, "tools/call", {"name": "fo_ping", "arguments": {}})["result"]["content"][0]["text"]

    assert text == '{"endpointId":"default","ok":true}'


# Registration, profiles and generated app tools


def test_core_tool_set_groups_and_prefix(tmp_path: Path) -> None:
    server = make_server(tmp_path)

    assert tool_names(server) == ["fo_" + name for name in CORE_TOOLS]
    assert {tool.group for tool in server.registry.tools()} == {"gateway", "operations", "events", "resources", "launch"}

    renamed = ToolRegistry(prefix="game_")
    register_core_tools(renamed)
    assert [entry.name for entry in renamed.tools()][0] == "game_endpoints"

    with pytest.raises(ValueError, match="tool prefix"):
        ToolRegistry(prefix="bad prefix")


def test_registry_rejects_duplicates_and_unsupported_schemas() -> None:
    registry = ToolRegistry(prefix="fo_")
    register_core_tools(registry)

    with pytest.raises(ValueError, match="already registered"):
        registry.add_tool("fo_status", lambda context, arguments: {}, description="Duplicate")
    with pytest.raises(ValueError, match="cannot replace"):
        registry.add_tool("fo_unknown", lambda context, arguments: {}, description="Missing", replace=True)
    with pytest.raises(ValueError, match="unsupported schema keywords: oneOf"):
        registry.add_tool("game_x", lambda context, arguments: {}, description="X", input_schema={"type": "object", "oneOf": []})
    with pytest.raises(ValueError, match="tool name"):
        registry.add_tool("game x", lambda context, arguments: {}, description="X")
    with pytest.raises(ValueError, match="description"):
        registry.add_tool("game_y", lambda context, arguments: {}, description=" ")
    with pytest.raises(ValueError, match="group"):
        registry.add_tool("game_z", lambda context, arguments: {}, description="Z", group="Bad Group")
    with pytest.raises(ValueError, match="unknown profile"):
        registry.activate("missing")
    with pytest.raises(ValueError, match="already registered"):
        registry.add_profile("operations", description="Duplicate")
    with pytest.raises(ValueError, match="scopes"):
        registry.add_profile("viewer", description="Viewer", scopes=["observe", "root"])

    replaced = registry.add_tool("fo_status", lambda context, arguments: {"own": True}, description="Project status", replace=True)
    assert registry.get_tool("fo_status") is replaced


def test_validate_arguments_covers_the_supported_subset() -> None:
    schema = object_schema(
        {
            "count": {"type": "integer", "minimum": 1, "maximum": 3},
            "mode": {"type": "string", "enum": ["a", "b"]},
            "items": {"type": "array", "items": {"type": "string", "minLength": 1}, "maxItems": 2},
            "flag": {"type": "boolean"},
        },
        ["count"],
    )

    validate_arguments(schema, {"count": 2, "mode": "a", "items": ["x"], "flag": False})

    for value, message in [
        ({}, "count is required"),
        ({"count": True}, "count must be integer"),
        ({"count": 4}, "<= 3"),
        ({"count": 1, "mode": "c"}, "one of"),
        ({"count": 1, "items": [""]}, r"items\[0\]"),
        ({"count": 1, "items": ["a", "b", "c"]}, "at most 2 items"),
        ({"count": 1, "other": 1}, "not a known argument"),
    ]:
        with pytest.raises(InvalidArguments, match=message):
            validate_arguments(schema, value)


def test_app_tools_are_generated_from_the_host_catalog(tmp_path: Path, host: SampleHost) -> None:
    server = make_server(tmp_path, host.port)
    tools = {entry["name"]: entry for entry in rpc(server, "tools/list")["result"]["tools"]}
    move = tools["fo_sample_move"]
    reset = tools["fo_sample_reset"]

    assert sorted(name for name in tools if name not in {"fo_" + core for core in CORE_TOOLS}) == SAMPLE_APP_TOOLS
    assert move["inputSchema"]["properties"]["arguments"]["required"] == ["x", "y"]
    assert move["inputSchema"]["required"] == ["arguments"]
    assert "dryRun" not in move["inputSchema"]["properties"]
    assert reset["inputSchema"]["required"] == ["reason"] and "dryRun" in reset["inputSchema"]["properties"]
    assert reset["annotations"]["destructiveHint"] is True and tools["fo_sample_echo"]["annotations"]["readOnlyHint"] is True
    assert "scope operate" in reset["description"]

    moved = tool_ok(server, "fo_sample_move", {"arguments": {"x": 2, "y": 3}})
    failed, failed_error = tool(server, "fo_sample_fail", {"arguments": {"message": "boom"}})
    host_rejected, host_rejected_error = tool(server, "fo_sample_move", {"arguments": {"x": "far", "y": 0}})
    gateway_rejected = rpc(server, "tools/call", {"name": "fo_sample_reset", "arguments": {}})

    assert moved["endpointId"] == "default" and moved["result"]["agent"] == {"x": 2, "y": 3}
    assert failed_error and failed["status"] == "failed" and failed["error"] == "boom"
    assert host_rejected_error and host_rejected["error"] == {"code": -32602, "message": 'arguments.x must be of type "integer"'}
    assert "reason is required" in gateway_rejected["error"]["message"]


def test_app_tools_can_be_mapped_hidden_and_never_shadow_gateway_tools(tmp_path: Path, host: SampleHost) -> None:
    registry = ToolRegistry(prefix="fo_", app_prefix="app_")
    register_core_tools(registry)
    registry.map_app_tool("sample.move", "game_walk")
    registry.hide_app_tool("sample.fail")
    registry.add_tool("app_sample_echo", lambda context, arguments: {"project": True}, description="Project echo")
    server = make_server(tmp_path, host.port, registry=registry)
    names = tool_names(server)

    assert "game_walk" in names and "app_sample_move" not in names
    assert "app_sample_fail" not in names
    assert names.count("app_sample_echo") == 1 and tool_ok(server, "app_sample_echo") == {"project": True}
    hidden, hidden_error = tool(server, "fo_call", {"tool": "sample.fail"})
    assert hidden_error and hidden["error"] == "sample failure"
    assert [entry["mcpName"] for entry in tool_ok(server, "fo_tools", {"group": "sample"})["tools"]][:2] == ["app_sample_echo", "game_walk"]

    with pytest.raises(ValueError, match="already mapped"):
        registry.map_app_tool("sample.count", "game_walk")


def test_profiles_select_groups_scopes_and_app_tools(tmp_path: Path, host: SampleHost) -> None:
    operations = make_server(tmp_path, host.port, tool_profile="operations")
    names = tool_names(operations)

    assert not any(name in names for name in ("fo_launch", "fo_processes", "fo_stop_process"))
    assert "fo_sample_reset" in names and "fo_sample_move" not in names and "fo_app_status" in names
    assert operations.context.session.cached_tools(operations.context.session.endpoint("default"))[0]["name"] == "app.info"
    assert tool_ok(operations, "fo_info")["grantedScopes"] == ["observe", "operate"]
    assert "unknown tool" in rpc(operations, "tools/call", {"name": "fo_launch", "arguments": {}})["error"]["message"]

    registry = ToolRegistry(prefix="fo_")
    register_core_tools(registry)
    registry.add_profile("viewer", description="Read only", groups=["gateway"], scopes=["observe"], app_groups=["app"])
    viewer = make_server(tmp_path, host.port, registry=registry, tool_profile="viewer")

    assert tool_names(viewer) == ["fo_endpoints", "fo_connect", "fo_discover", "fo_info", "fo_ping", "fo_status", "fo_tools", "fo_wait_ready",
                                  "fo_app_info", "fo_app_status"]

    overridden = registry.activate("full", groups=["gateway"], scopes=["observe", "control"])
    assert overridden.groups == ("gateway",) and overridden.scopes == ("observe", "control")
    assert [profile.name for profile in registry.profiles()] == ["full", "operations", "viewer"]


def test_list_changed_notifications_follow_catalog_changes(tmp_path: Path, host: SampleHost) -> None:
    server = make_server(tmp_path)
    rpc(server, "tools/list")
    rpc(server, "resources/list")

    assert server.pending_notifications() == []

    tool_ok(server, "fo_connect", {"port": host.port})
    notified = [message["method"] for message in server.pending_notifications()]

    assert notified == ["notifications/tools/list_changed", "notifications/resources/list_changed"]
    assert server.pending_notifications() == []
    assert "fo_sample_move" in tool_names(server)

    output = io.BytesIO()
    server.serve(io.BytesIO(b'{"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"fo_connect","arguments":{"port":%d}}}\n' % host.port), output, 4096)
    assert [json.loads(line).get("method") for line in output.getvalue().splitlines()] == [None]


def test_actor_and_reason_reach_the_host_audit(tmp_path: Path, host: SampleHost) -> None:
    registry = ToolRegistry(prefix="fo_")
    register_core_tools(registry)
    registry.set_actor({"project": "demo"})
    server = make_server(tmp_path, host.port, registry=registry, actor={"operator": "qa"})
    rpc(server, "initialize", {"protocolVersion": "2025-11-25", "clientInfo": {"name": "agent-x"}})

    tool_ok(server, "fo_sample_reset", {"reason": "nightly reset"})
    audit = tool_ok(server, "fo_events", {"topics": ["app.audit"]})["events"]

    assert audit[0]["data"]["actor"] == {"via": "agent_mcp", "client": "agent-x", "project": "demo", "operator": "qa"}
    assert audit[0]["data"]["reason"] == "nightly reset" and audit[1]["data"]["status"] == "completed"


PROJECT_MODULE = textwrap.dedent(
    '''
    from agent_mcp.registry import object_schema
    from agent_mcp.schemas import endpoint_property


    def register(registry):
        registry.set_readiness(fields=["moves"], resource="fo://sample/state")
        registry.set_instructions("Call game_walk_to to walk.")
        registry.add_resource("game://guide", lambda context: "# Guide", name="guide", description="Operator guide")
        registry.add_launch_recipe("smoke", description="Smoke client", arguments={"role": "client", "subConfigs": ["Smoke"]})
        registry.add_profile("playtest", description="Playtest tools", groups=["gateway", "project"], scopes=["observe", "control"])

        @registry.tool(
            "game_walk_to",
            description="Walk the agent to a grid cell and return the published state.",
            input_schema=object_schema({**endpoint_property(), "x": {"type": "integer"}, "y": {"type": "integer"}}, ["x", "y"]),
        )
        def game_walk_to(context, arguments):
            context.call_result(arguments, "sample.move", {"x": arguments["x"], "y": arguments["y"]})
            return context.read_resource(arguments, "fo://sample/state")
    '''
)


def test_project_module_registers_composite_tools_gates_and_recipes(tmp_path: Path) -> None:
    package = tmp_path / "game_tools"
    package.mkdir()
    (package / "__init__.py").write_text("", encoding="utf-8")
    (package / "mcp_tools.py").write_text(PROJECT_MODULE, encoding="utf-8")
    module_file = tmp_path / "file_tools.py"
    module_file.write_text(PROJECT_MODULE, encoding="utf-8")

    for spec, search in ((str(module_file), []), ("game_tools.mcp_tools", [tmp_path])):
        registry = ToolRegistry(prefix="fo_")
        register_core_tools(registry)
        register_project_module(registry, load_project_module(spec, search))
        host = SampleHost()

        try:
            server = make_server(tmp_path, host.port, registry=registry)
            not_ready = tool_ok(server, "fo_wait_ready", {"timeoutMs": 200, "pollIntervalMs": 50})
            walked = tool_ok(server, "game_walk_to", {"x": 4, "y": 5})
            ready = tool_ok(server, "fo_wait_ready", {"timeoutMs": 1000})
            resource = rpc(server, "resources/read", {"uri": "game://guide"})["result"]
            recipes = tool_ok(server, "fo_launch_options")["recipes"]
        finally:
            host.close()

        assert not_ready["ready"] is False and not_ready["endpoints"][0]["missing"] == ["moves"]
        assert walked["agent"] == {"x": 4, "y": 5}
        assert ready["ready"] is True
        assert resource["contents"][0]["text"] == "# Guide"
        assert recipes == [{"name": "smoke", "description": "Smoke client", "arguments": {"role": "client", "subConfigs": ["Smoke"]}}]
        assert "playtest" in [profile.name for profile in registry.profiles()]


def test_composite_tool_failures_become_tool_errors(tmp_path: Path, host: SampleHost) -> None:
    registry = ToolRegistry(prefix="fo_")
    register_core_tools(registry)
    registry.add_tool("game_fail", lambda context, arguments: context.call_result(arguments, "sample.fail"), description="Fails")
    server = make_server(tmp_path, host.port, registry=registry)

    payload, is_error = tool(server, "game_fail")

    assert is_error and payload["operation"]["status"] == "failed" and payload["endpointId"] == "default"


def test_project_module_errors_are_explicit(tmp_path: Path) -> None:
    no_register = tmp_path / "no_register.py"
    no_register.write_text("VALUE = 1\n", encoding="utf-8")
    registry = ToolRegistry(prefix="fo_")

    with pytest.raises(ProjectModuleError, match="must define register"):
        register_project_module(registry, load_project_module(str(no_register), []))
    with pytest.raises(ProjectModuleError, match="not found"):
        load_project_module(str(tmp_path / "missing.py"), [])
    with pytest.raises(ProjectModuleError, match="was not found"):
        load_project_module("missing_game_tools_package", [tmp_path])
    with pytest.raises(ProjectModuleError, match="dotted module name"):
        load_project_module("bad-name", [])
    with pytest.raises(ValueError, match="readiness resource"):
        registry.set_readiness(resource="state")
    with pytest.raises(ValueError, match="nested recipe"):
        registry.add_launch_recipe("loop", description="Loop", arguments={"recipe": "loop"})


def run_cli(arguments: list[str], env: dict[str, str] | None = None, stdin: str = "") -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, str(GATEWAY), *arguments],
        input=stdin,
        capture_output=True,
        text=True,
        encoding="utf-8",
        timeout=60,
        env={**os.environ, **(env or {})},
    )


def test_cli_lists_project_tools_and_reports_configuration_errors(tmp_path: Path) -> None:
    module_file = tmp_path / "file_tools.py"
    module_file.write_text(PROJECT_MODULE, encoding="utf-8")
    broken = tmp_path / "broken.py"
    broken.write_text("def register(registry):\n    registry.add_tool('fo_status', lambda c, a: {}, description='dup')\n", encoding="utf-8")
    bad_profile = tmp_path / "profile.json"
    bad_profile.write_text('{"schemaVersion": 1}', encoding="utf-8")

    listed = run_cli(["--list-tools", "--project-module", str(module_file), "--project-root", str(tmp_path)])
    playtest = run_cli(["--list-tools", "--project-module", str(module_file), "--profile", "playtest"])
    operations = run_cli(["--list-tools", "--profile", "operations"])
    duplicate = run_cli(["--list-tools", "--project-module", str(broken)])
    remote = run_cli(["--list-tools", "--host", "192.0.2.10", "--port", "4000"])
    remote_without_token = run_cli(["--list-tools", "--host", "192.0.2.10", "--port", "4000", "--allow-remote"], {"FONLINE_AGENT_TOKEN": ""})
    remote_with_token = run_cli(["--list-tools", "--host", "192.0.2.10", "--port", "4000", "--allow-remote", "--timeout", "0.2"],
                                {"FONLINE_AGENT_TOKEN": "secret"})
    profile = run_cli(["--list-tools", "--launch-profile", str(bad_profile)])
    unknown_profile = run_cli(["--list-tools", "--profile", "nope"])
    bad_actor = run_cli(["--list-tools", "--actor-json", "[1]"])
    bad_scopes = run_cli(["--list-tools", "--scopes", "observe,root"])

    assert listed.returncode == 0, listed.stderr
    assert "game_walk_to" in [entry["name"] for entry in json.loads(listed.stdout)]
    assert [entry["name"] for entry in json.loads(playtest.stdout)][-1] == "game_walk_to"
    assert "fo_launch" not in [entry["name"] for entry in json.loads(operations.stdout)]
    assert duplicate.returncode == 2 and "already registered" in duplicate.stderr
    assert remote.returncode == 2 and "--allow-remote" in remote.stderr
    assert remote_without_token.returncode == 2 and "requires a token" in remote_without_token.stderr
    assert remote_with_token.returncode == 0, remote_with_token.stderr
    assert profile.returncode == 2 and "devName or an explicit roles" in profile.stderr
    assert unknown_profile.returncode == 2 and "unknown profile" in unknown_profile.stderr
    assert bad_actor.returncode == 2 and "--actor-json must be a JSON object" in bad_actor.stderr
    assert bad_scopes.returncode == 2 and "scopes entries" in bad_scopes.stderr


def test_cli_never_accepts_a_raw_token_argument() -> None:
    help_text = cli.create_parser().format_help()

    assert "--token-env" in help_text
    assert "--token " not in help_text

    with pytest.raises(SystemExit):
        with patch("sys.stderr", io.StringIO()):
            cli.create_parser().parse_args(["--token", "secret"])
    with pytest.raises(runner.McpRunnerError, match="environment variable"):
        runner.build_gateway_command(["--token=secret"])


def test_cli_serves_stdio_and_discovers_endpoint_files(tmp_path: Path, host: SampleHost) -> None:
    requests = "".join(
        json.dumps(message) + "\n"
        for message in (
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "lf_ping", "arguments": {}}},
            {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "lf_sample_echo", "arguments": {"arguments": {"text": "x"}}}},
        )
    )
    endpoint_file = next(host.directory.glob("*.json"))

    discovered = run_cli(["--discover", str(host.directory), "--tool-prefix", "lf_", "--project-root", str(tmp_path)], stdin=requests)
    from_file = run_cli(["--endpoint-file", str(endpoint_file), "--tool-prefix", "lf_"], stdin=requests)

    for completed in (discovered, from_file):
        responses = [json.loads(line) for line in completed.stdout.splitlines()]

        assert completed.returncode == 0, completed.stderr
        assert [response.get("id") for response in responses] == [1, 2, 3]
        assert json.loads(responses[1]["result"]["content"][0]["text"])["ok"] is True
        assert json.loads(responses[2]["result"]["content"][0]["text"])["result"] == {"text": "x"}


# Session, operations, events and resources against the sample host


def test_gateway_tools_round_trip_through_the_sample(tmp_path: Path, host: SampleHost) -> None:
    server = make_server(tmp_path, host.port)

    assert tool_ok(server, "fo_ping") == {"endpointId": "default", "ok": True}
    assert tool_ok(server, "fo_status")["maxQueuedOperations"] == 64
    info = tool_ok(server, "fo_info")
    assert info["app"]["appRole"] == "Sample" and info["grantedScopes"] == ["observe", "control", "develop", "operate"]
    assert [entry["name"] for entry in tool_ok(server, "fo_tools", {"group": "app"})["tools"]] == ["app.info", "app.status"]
    assert "inputSchema" in tool_ok(server, "fo_tools", {"includeSchemas": True, "refresh": True})["tools"][0]

    called = tool_ok(server, "fo_call", {"tool": "sample.echo", "arguments": {"text": "hi"}})
    started = tool_ok(server, "fo_call", {"tool": "sample.count", "arguments": {"to": 100, "delayMs": 20}, "waitMs": 100})
    observed = tool_ok(server, "fo_operation", {"operationId": started["operationId"], "waitMs": 50})
    cancelled = tool_ok(server, "fo_cancel_operation", {"operationId": started["operationId"]})
    finished, finished_error = tool(server, "fo_wait_operation", {"operationId": started["operationId"], "timeoutMs": 10000})
    preview = tool_ok(server, "fo_call", {"tool": "sample.reset", "reason": "preview", "dryRun": True})

    assert called["result"] == {"text": "hi"}
    assert started["status"] == "running" and observed["progress"] > 0
    assert cancelled["cancelRequested"] is True
    assert finished_error and finished["status"] == "failed" and finished["timedOut"] is False
    assert preview["result"]["dryRun"] is True

    resources = tool_ok(server, "fo_resources")["resources"]
    document = tool_ok(server, "fo_read_resource", {"uri": "fo://sample/state"})

    assert resources[0]["mcpUri"] == resource_uri("default", "fo://sample/state")
    assert document["json"]["schemaVersion"] == 1 and document["seq"] >= 1


def test_wait_operation_reports_a_timeout(tmp_path: Path, host: SampleHost) -> None:
    server = make_server(tmp_path, host.port)
    started = tool_ok(server, "fo_call", {"tool": "sample.count", "arguments": {"to": 100, "delayMs": 50}, "waitMs": 0})

    waited = tool_ok(server, "fo_wait_operation", {"operationId": started["operationId"], "timeoutMs": 200})
    tool_ok(server, "fo_cancel_operation", {"operationId": started["operationId"]})

    assert waited["timedOut"] is True and waited["status"] == "running"


def test_mcp_resources_map_application_resources(tmp_path: Path, host: SampleHost) -> None:
    server = make_server(tmp_path, host.port)
    server.registry.add_resource("game://guide", lambda context: "# Guide", name="guide", description="Guide")
    tool_ok(server, "fo_sample_move", {"arguments": {"x": 1, "y": 1}})

    listed = rpc(server, "resources/list")["result"]["resources"]
    content = rpc(server, "resources/read", {"uri": listed[1]["uri"]})["result"]["contents"][0]
    unknown = rpc(server, "resources/read", {"uri": resource_uri("default", "fo://sample/none")})
    malformed = rpc(server, "resources/read", {"uri": "fonline-agent://default"})

    assert [entry["uri"] for entry in listed] == ["game://guide", "fonline-agent://default/fo%3A%2F%2Fsample%2Fstate"]
    assert listed[1]["_meta"] == {"endpointId": "default", "appUri": "fo://sample/state", "scope": "observe", "seq": content["_meta"]["seq"]}
    assert json.loads(content["text"])["agent"] == {"x": 1, "y": 1}
    assert "Resource not found" in unknown["error"]["message"]
    assert malformed["error"]["code"] == -32602
    assert parse_resource_uri(resource_uri("p1.client.2", "fo://a/b?c")) == ("p1.client.2", "fo://a/b?c")
    assert rpc(server, "resources/templates/list")["result"] == {"resourceTemplates": []}


def test_event_cursor_long_polls_filters_resets_and_seeks(tmp_path: Path, host: SampleHost) -> None:
    server = make_server(tmp_path, host.port)

    for value in range(3):
        tool_ok(server, "fo_sample_move", {"arguments": {"x": value, "y": 0}})

    first = tool_ok(server, "fo_next_events", {"reset": True, "limit": 2, "topics": ["sample"]})
    second = tool_ok(server, "fo_next_events", {"topics": ["sample"]})
    raw = tool_ok(server, "fo_events", {"afterSeq": 0, "topics": ["sample.moved"]})
    started = time.monotonic()
    idle = tool_ok(server, "fo_next_events", {"topics": ["sample"], "waitMs": 200})
    waited = time.monotonic() - started

    def move_later() -> None:
        time.sleep(0.2)
        host.host.push_event("sample.moved", {"late": True})

    threading.Thread(target=move_later, daemon=True).start()
    woken = tool_ok(server, "fo_next_events", {"topics": ["sample"], "waitMs": 5000})
    seek = tool_ok(server, "fo_next_events", {"seekLatest": True})

    assert [entry["data"]["x"] for entry in first["events"]] == [0, 1]
    assert first["cursor"] == first["events"][-1]["seq"]
    assert [entry["data"]["x"] for entry in second["events"]] == [2]
    assert len(raw["events"]) == 3
    assert idle["events"] == [] and waited >= 0.15
    assert woken["events"][0]["data"] == {"late": True}
    assert seek["events"] == [] and seek["cursor"] == seek["latestSeq"]


def test_restarted_host_resets_the_cursor_and_the_catalog(tmp_path: Path) -> None:
    instance = {"id": "0000000000000001"}

    def respond(request: dict[str, Any]) -> bytes:
        after = request["params"].get("afterSeq", 0)
        latest = 9 if instance["id"].endswith("1") else 2
        entries = [{"seq": seq, "topic": "tick", "uptimeMs": 0, "data": {}} for seq in range(after + 1, latest + 1)]
        return reply(request, {"latestSeq": latest, "oldestSeq": 1, "events": entries})

    peer = ScriptedPeer(respond, lambda: instance["id"])

    try:
        server = make_server(tmp_path, peer.port)
        rpc(server, "tools/list")
        before = tool_ok(server, "fo_next_events")
        instance["id"] = "0000000000000002"
        restarted = tool_ok(server, "fo_next_events")
        after = tool_ok(server, "fo_next_events")
    finally:
        peer.close()

    assert before["cursor"] == 9 and before["historyReset"] is False
    assert restarted["historyReset"] is True and [entry["seq"] for entry in restarted["events"]] == [1, 2]
    assert after["events"] == [] and after["cursor"] == 2
    assert server.context.session.state(server.context.session.endpoint("default")).restarts == 1


def test_evicted_events_are_reported(tmp_path: Path) -> None:
    def respond(request: dict[str, Any]) -> bytes:
        return reply(request, {"latestSeq": 30, "oldestSeq": 21, "events": [{"seq": 21, "topic": "t", "uptimeMs": 0, "data": {}}]})

    peer = ScriptedPeer(respond)

    try:
        result = tool_ok(make_server(tmp_path, peer.port), "fo_next_events")
    finally:
        peer.close()

    assert result["eventsDropped"] == 20 and result["cursor"] == 21


@pytest.mark.parametrize(
    ("tool_name", "result", "message"),
    [
        ("fo_events", {"events": []}, "latestSeq"),
        ("fo_events", {"latestSeq": 3, "oldestSeq": 1, "events": [{"seq": 2, "topic": "a"}, {"seq": 1, "topic": "a"}]}, "ascending"),
        ("fo_events", {"latestSeq": 3, "oldestSeq": 1, "events": [{"seq": "1", "topic": "a"}]}, "integer seq"),
        ("fo_call", {"status": "completed"}, "operationId"),
        ("fo_read_resource", {"uri": "other", "seq": 1, "json": {}}, "echo the uri"),
        ("fo_status", [1, 2], "must be an object"),
    ],
)
def test_malformed_peer_results_become_tool_errors(tmp_path: Path, tool_name: str, result: Any, message: str) -> None:
    peer = ScriptedPeer(lambda request: reply(request, result))
    arguments = {"fo_call": {"tool": "x"}, "fo_read_resource": {"uri": "fo://x"}}.get(tool_name, {})

    try:
        payload, is_error = tool(make_server(tmp_path, peer.port), tool_name, arguments)
    finally:
        peer.close()

    assert is_error
    assert payload["error"]["type"] == "ProtocolError"
    assert message in payload["error"]["message"]


def test_silent_peer_times_out_and_the_next_call_reconnects(tmp_path: Path) -> None:
    held = threading.Event()
    release = threading.Event()
    answers: queue.Queue[bool] = queue.Queue()
    answers.put(False)

    def respond(request: dict[str, Any]) -> bytes | None:
        try:
            answer = answers.get_nowait()
        except queue.Empty:
            answer = True

        if not answer:
            held.set()
            release.wait(timeout=30)
            return reply(request, {"ok": "late"})

        return reply(request, {"ok": True})

    peer = ScriptedPeer(respond)

    try:
        server = make_server(tmp_path, peer.port, timeout=0.3)
        timed_out, timed_out_error = tool(server, "fo_ping")
        server.context.session.timeout = 30.0
        release.set()
        recovered = tool_ok(server, "fo_ping")
    finally:
        release.set()
        peer.close()

    assert timed_out_error
    assert timed_out["error"]["type"] == "TimeoutError"
    assert held.is_set()
    assert recovered == {"endpointId": "default", "ok": True}
    assert [request["method"] for request in peer.requests].count("initialize") == 2


def test_remote_errors_and_unreachable_hosts_are_tool_errors(tmp_path: Path) -> None:
    peer = ScriptedPeer(
        lambda request: json.dumps({"jsonrpc": "2.0", "id": request["id"], "error": {"code": -32002, "message": "Operation queue full"}}).encode() + b"\n"
    )

    try:
        full, full_error = tool(make_server(tmp_path, peer.port), "fo_call", {"tool": "x"})
    finally:
        peer.close()

    unreachable, unreachable_error = tool(make_server(tmp_path, free_port(), timeout=0.5), "fo_ping")

    assert full_error and full["error"] == {"code": -32002, "message": "Operation queue full"}
    assert unreachable_error and unreachable["error"]["type"] in {"ConnectionRefusedError", "TimeoutError", "OSError"}


def test_token_authorizes_connections_and_never_appears_in_results(tmp_path: Path) -> None:
    secured = SampleHost(tokens=(agent_sample.parse_token("gateway:all:agent-secret-value"),))

    try:
        good = make_server(tmp_path, secured.port, token="agent-secret-value")
        bad = make_server(tmp_path, secured.port, token="wrong-token")
        anonymous = make_server(tmp_path, secured.port)
        ping = tool_ok(good, "fo_ping")
        listing = tool_ok(good, "fo_endpoints", {"probe": True})
        info = tool_ok(good, "fo_info")
        rejected, rejected_error = tool(bad, "fo_ping")
        unauthorized, unauthorized_error = tool(anonymous, "fo_ping")
    finally:
        secured.close()

    assert ping["ok"] is True and info["tokenLabel"] == "gateway"
    assert listing["tokenConfigured"] is True and listing["endpoints"][0]["reachable"] is True
    assert "agent-secret-value" not in json.dumps([listing, info])
    assert rejected_error and rejected["error"] == {"code": -32001, "message": "Unauthorized"}
    assert unauthorized_error and unauthorized["error"]["code"] == -32001


def test_connect_enforces_loopback_and_remote_rules(tmp_path: Path, host: SampleHost) -> None:
    local = make_server(tmp_path)
    remote_opt_in_without_token = make_server(tmp_path, allow_remote=True)
    endpoint_file = next(host.directory.glob("*.json"))

    connected = tool_ok(local, "fo_connect", {"host": "127.0.0.1", "port": host.port})
    by_file = tool_ok(local, "fo_connect", {"endpointFile": str(endpoint_file), "select": False})
    refused = rpc(local, "tools/call", {"name": "fo_connect", "arguments": {"host": "192.0.2.10", "port": 4000}})
    tokenless = rpc(remote_opt_in_without_token, "tools/call", {"name": "fo_connect", "arguments": {"host": "192.0.2.10", "port": 4000}})
    mixed = rpc(local, "tools/call", {"name": "fo_connect", "arguments": {"port": 1, "endpointId": "default"}})
    host_only = rpc(local, "tools/call", {"name": "fo_connect", "arguments": {"host": "127.0.0.1"}})

    assert connected["endpoint"]["port"] == host.port and connected["selected"] is True and "sample.move" in connected["tools"]
    assert by_file["endpoint"]["endpointId"] == endpoint_file.stem and by_file["selected"] is False
    assert tool_ok(local, "fo_ping")["endpointId"] == f"127.0.0.1:{host.port}"
    assert "--allow-remote" in refused["error"]["message"]
    assert "requires a token" in tokenless["error"]["message"]
    assert mixed["error"]["code"] == -32602 and host_only["error"]["code"] == -32602

    with pytest.raises(InvalidArguments, match="--allow-remote"):
        Session(token="t", timeout=1.0, allow_remote=False).add_endpoint("192.0.2.10", 4000)


def test_remote_sessions_request_only_observe_and_operate() -> None:
    session = Session(token="t", timeout=1.0, allow_remote=True)
    remote = session.add_endpoint("192.0.2.10", 4000)
    local = session.add_endpoint("127.0.0.1", 4000)

    assert session.requested_scopes(remote) == ("observe", "operate")
    assert session.requested_scopes(local) is None

    session.scopes = ("observe",)
    assert session.requested_scopes(remote) == ("observe",)


def test_endpoint_resolution_prefers_selection_then_the_only_offerer(tmp_path: Path) -> None:
    first = SampleHost()
    second = SampleHost(embedded_index=1)

    try:
        server = make_server(tmp_path)
        session = server.context.session
        tool_ok(server, "fo_connect", {"port": first.port, "select": False})
        tool_ok(server, "fo_connect", {"port": second.port, "select": False})
        ambiguous = rpc(server, "tools/call", {"name": "fo_sample_echo", "arguments": {"arguments": {"text": "a"}}})
        session.selected_id = f"127.0.0.1:{second.port}"
        selected = tool_ok(server, "fo_sample_echo", {"arguments": {"text": "a"}})
        explicit = tool_ok(server, "fo_sample_echo", {"arguments": {"text": "a"}, "endpointId": f"127.0.0.1:{first.port}"})
    finally:
        first.close()
        second.close()

    assert "several endpoints offer sample.echo" in ambiguous["error"]["message"]
    assert selected["endpointId"] == f"127.0.0.1:{second.port}"
    assert explicit["endpointId"] == f"127.0.0.1:{first.port}"


def test_discover_registers_running_hosts_and_prunes_stopped_ones(tmp_path: Path) -> None:
    directory = tmp_path / "endpoints"
    first = SampleHost(endpoint_dir=directory)
    second = SampleHost(endpoint_dir=directory, embedded_index=2)
    server = make_server(tmp_path)

    try:
        both = tool_ok(server, "fo_discover", {"directory": str(directory), "selectFirst": True})
        embedded = tool_ok(server, "fo_discover", {"directory": "endpoints", "embeddedIndex": 2, "role": "sample", "pid": os.getpid()})
        second.close()
        pruned = tool_ok(server, "fo_discover", {"directory": str(directory)})
        missing = rpc(server, "tools/call", {"name": "fo_discover", "arguments": {}})
    finally:
        first.close()
        second.close()

    pid = os.getpid()
    assert [entry["endpointId"] for entry in both["endpoints"]] == [f"sample-{pid}", f"sample-{pid}-2"]
    assert both["selectedEndpointId"] == f"sample-{pid}"
    assert [entry["embeddedIndex"] for entry in embedded["endpoints"]] == [2]
    assert [entry["endpointId"] for entry in pruned["endpoints"]] == [f"sample-{pid}"]
    assert [entry["endpointId"] for entry in tool_ok(server, "fo_endpoints")["endpoints"]] == [f"sample-{pid}"]
    assert missing["error"]["code"] == -32602


def test_wait_ready_uses_the_project_gate_and_reports_missing_fields(tmp_path: Path, host: SampleHost) -> None:
    server = make_server(tmp_path, host.port)

    default_gate = tool_ok(server, "fo_wait_ready", {"timeoutMs": 500})
    missing = tool_ok(server, "fo_wait_ready", {"requireFields": ["ready", "notAField"], "timeoutMs": 300, "pollIntervalMs": 50})
    host.host.set_ready(False, "loading")
    not_ready = tool_ok(server, "fo_wait_ready", {"timeoutMs": 200, "pollIntervalMs": 50})
    host.host.set_ready(True, "loaded")
    server.registry.set_readiness(lambda context, endpoint, arguments: [] if context.session.object_request(endpoint, "status")["tools"] > 2 else ["tools"])
    custom = tool_ok(server, "fo_wait_ready", {"endpointIds": ["default"], "timeoutMs": 300})

    assert default_gate["ready"] is True and default_gate["endpoints"][0]["missing"] == []
    assert missing["ready"] is False and missing["timedOut"] is True and missing["endpoints"][0]["missing"] == ["notAField"]
    assert missing["endpoints"][0]["attempts"] >= 2
    assert not_ready["endpoints"][0]["missing"] == ["ready"]
    assert custom["ready"] is True and custom["endpoints"][0]["attempts"] == 1


def test_wait_ready_keeps_polling_while_the_host_is_not_listening(tmp_path: Path) -> None:
    payload = tool_ok(make_server(tmp_path, free_port(), timeout=0.2), "fo_wait_ready", {"timeoutMs": 400, "pollIntervalMs": 50})

    assert payload["ready"] is False and payload["timedOut"] is True
    assert payload["endpoints"][0]["missing"] == ["host"] and payload["endpoints"][0]["attempts"] >= 2


# Launch profiles and orchestration


def test_launch_profile_derives_standard_roles_and_rejects_bad_input() -> None:
    profile = parse_launch_profile({"schemaVersion": 1, "devName": "MyGame", "config": "MyGame.fomain"})

    assert profile.roles["server_headless"].binary == "MyGame_ServerHeadless"
    assert profile.roles["server"].endpoints == "app-and-embedded-clients"
    assert profile.roles["client"].endpoints == "app" and profile.roles["mapper"].endpoints == "app"
    assert profile.default_role == "server"

    for raw, message in [
        ({"schemaVersion": 2, "devName": "G"}, "schemaVersion"),
        ({"schemaVersion": 1, "devName": "G", "extra": 1}, "unknown keys: extra"),
        ({"schemaVersion": 1, "devName": "G", "bridge": {}}, "unknown keys: bridge"),
        ({"schemaVersion": 1, "roles": {"client": {"target": "Client"}}}, "needs the profile devName"),
        ({"schemaVersion": 1, "roles": {"client": {"binary": "a", "target": "b"}}}, "exactly one of"),
        ({"schemaVersion": 1, "roles": {"client": {"binary": "bin/a"}}}, "without directories"),
        ({"schemaVersion": 1, "roles": {"Client": {"binary": "a"}}}, "role name"),
        ({"schemaVersion": 1, "roles": {"client": {"binary": "a", "endpoints": "client"}}}, "endpoints must be"),
        ({"schemaVersion": 1, "devName": "G", "binarySearchDirs": ["../outside"]}, "without '..'"),
        ({"schemaVersion": 1, "devName": "G", "binaryEnvTemplate": "BAD-NAME"}, "binaryEnvTemplate"),
        ({"schemaVersion": 1, "devName": "G", "defaultRole": "editor"}, "defaultRole"),
        ({"schemaVersion": 1, "roles": {"client": {"binary": "a", "settings": {"Bad": 1}}}}, "Group.Name"),
        ({"schemaVersion": 1, "roles": {"client": {"binary": "a", "settings": {"Agent.Tokens": "x"}}}}, "gateway owns it"),
    ]:
        with pytest.raises(LaunchProfileError, match=message):
            parse_launch_profile(raw)


def test_launch_settings_wire_the_agent_host_without_a_raw_token(tmp_path: Path) -> None:
    profile = parse_launch_profile(
        {
            "schemaVersion": 1,
            "devName": "MyGame",
            "roles": {
                "server_headless": {"target": "ServerHeadless", "endpoints": "app-and-embedded-clients", "defaultClientCount": 1},
                "client": {"target": "Client", "endpoints": "app", "settings": {"Game.Profile": "qa"}},
                "baker": {"target": "Baker"},
            },
        }
    )
    session = Session(token="secret-token", timeout=1.0, allow_remote=False)
    registry = ToolRegistry()
    orchestrator = Orchestrator(tmp_path, session, profile, registry, token_env="GAME_AGENT_TOKEN", endpoint_root=tmp_path / "root")

    settings, expected, directory = orchestrator.launch_settings(profile, profile.roles["server_headless"], {"clientCount": 3}, 4)
    client_settings, client_expected, _ = orchestrator.launch_settings(profile, profile.roles["client"], {"settings": {"Game.Profile": "dev"}}, 5)
    no_agent, no_expected, no_directory = orchestrator.launch_settings(profile, profile.roles["client"], {"agent": False}, 6)
    baker, baker_expected, _ = orchestrator.launch_settings(profile, profile.roles["baker"], {}, 7)

    assert settings["Server.AutoStartClientOnServer"] == 3
    assert settings["Agent.Enabled"] is True and settings["Agent.Port"] == 0 and settings["Agent.Host"] == "127.0.0.1"
    assert settings["Agent.EndpointDir"] == str(directory) and directory == (tmp_path / "root" / f"g{os.getpid()}-p4").resolve()
    assert settings["Agent.Tokens"] == "agent-mcp:all:$TARGET_ENV{GAME_AGENT_TOKEN}"
    assert "secret-token" not in json.dumps(settings)
    assert settings["Common.NonInteractive"] is True and settings["Common.FatalOnReportedError"] is True
    assert expected == [None, 1, 2, 3]
    assert client_settings["Game.Profile"] == "dev" and client_expected == [None]
    assert "Agent.Enabled" not in no_agent and no_expected == [] and no_directory is None
    assert "Agent.Enabled" not in baker and baker_expected == []
    assert expected_endpoints("embedded-clients", 2) == [1, 2]

    for arguments, message in [
        ({"settings": {"Agent.Tokens": "raw"}}, "gateway owns it"),
        ({"settings": {"Agent.EndpointDir": "x"}}, "gateway owns it"),
        ({"settings": {"Game.List": [1]}}, "string, number or boolean"),
        ({"agentHost": "192.0.2.10"}, "--allow-remote"),
        ({"clientCount": -1}, "non-negative"),
    ]:
        with pytest.raises(InvalidArguments, match=message):
            orchestrator.launch_settings(profile, profile.roles["server_headless"], arguments, 8)

    tokenless = Orchestrator(tmp_path, Session(token="", timeout=1.0, allow_remote=False), profile, registry, token_env="T")
    assert "Agent.Tokens" not in tokenless.launch_settings(profile, profile.roles["client"], {}, 1)[0]


def test_launch_recipes_merge_with_call_arguments(tmp_path: Path) -> None:
    registry = ToolRegistry()
    registry.add_launch_recipe("qa", description="QA", arguments={"role": "client", "subConfigs": ["Qa"], "settings": {"A.B": 1, "A.C": 2}})
    orchestrator = Orchestrator(tmp_path, Session(token="", timeout=1.0, allow_remote=False), None, registry, token_env="T")

    merged = orchestrator.apply_recipe({"recipe": "qa", "settings": {"A.C": 3}, "clientCount": 2})

    assert merged == {"role": "client", "subConfigs": ["Qa"], "settings": {"A.B": 1, "A.C": 3}, "clientCount": 2}
    with pytest.raises(InvalidArguments, match="unknown launch recipe"):
        orchestrator.apply_recipe({"recipe": "missing"})


def test_format_setting_value_keeps_engine_command_line_semantics() -> None:
    assert format_setting_value(True) == "True"
    assert format_setting_value(False) == "False"
    assert format_setting_value(7) == "7"
    assert format_setting_value("-1") == " -1"
    assert format_setting_value("$TARGET_ENV{X}") == "$TARGET_ENV{X}"


def test_binary_resolution_prefers_the_newest_build_and_stays_inside_the_root(tmp_path: Path) -> None:
    root = tmp_path.resolve()
    suffix = ".exe" if os.name == "nt" else ""
    old = root / "Binaries" / "old" / f"G_Client{suffix}"
    new = root / "Build" / "new" / f"G_Client{suffix}"

    for path, stamp in ((old, 1_000_000), (new, 2_000_000)):
        path.parent.mkdir(parents=True)
        path.write_text("", encoding="utf-8")
        os.utime(path, (stamp, stamp))

    profile = parse_launch_profile({"schemaVersion": 1, "devName": "G", "binaryEnvTemplate": "G_AGENT_{ROLE}_EXE"})
    orchestrator = Orchestrator(root, Session(token="", timeout=1.0, allow_remote=False), profile, ToolRegistry(), token_env="T")

    assert orchestrator.resolve_binary(profile, profile.roles["client"], None) == new
    assert orchestrator.resolve_binary(profile, profile.roles["client"], str(old.relative_to(root))) == old

    with patch.dict(os.environ, {"G_AGENT_CLIENT_EXE": str(old)}):
        assert orchestrator.resolve_binary(profile, profile.roles["client"], None) == old
    with pytest.raises(InvalidArguments, match="inside the project root"):
        orchestrator.resolve_binary(profile, profile.roles["client"], str(root.parent / "elsewhere.exe"))
    with pytest.raises(InvalidArguments, match="no G_Server"):
        orchestrator.resolve_binary(profile, profile.roles["server"], None)


def test_launch_options_lists_roles_recipes_and_sub_configs(tmp_path: Path) -> None:
    (tmp_path / "G.fomain").write_text(
        "Common.Name = G\n\n[SubConfig]\nName = Smoke\n\n[SubConfig]\nName = Qa\nParent = Smoke\n", encoding="utf-8"
    )
    server = make_server(tmp_path, profile={"schemaVersion": 1, "devName": "G", "config": "G.fomain"})
    unconfigured = make_server(tmp_path)

    options = tool_ok(server, "fo_launch_options")
    launch = rpc(unconfigured, "tools/call", {"name": "fo_launch", "arguments": {}})

    assert options["subConfigs"] == [{"name": "Smoke", "parent": ""}, {"name": "Qa", "parent": "Smoke"}]
    assert [role["role"] for role in options["roles"]] == ["server", "server_headless", "client", "client_headless", "mapper", "animation_viewer", "particle_viewer", "geometry_viewer", "baker"]
    assert tool_ok(unconfigured, "fo_launch_options") == {"configured": False, "roles": [], "recipes": []}
    assert "launch profile" in launch["error"]["message"]


def test_logs_read_a_bounded_tail_and_reject_paths(tmp_path: Path) -> None:
    (tmp_path / "Game.log").write_text("".join(f"line {index}\n" for index in range(500)), encoding="utf-8")
    server = make_server(tmp_path, profile={"schemaVersion": 1, "devName": "G"})

    tail = tool_ok(server, "fo_logs", {"logName": "Game.log", "lines": 3})
    window = tool_ok(server, "fo_logs", {"logName": "Game.log", "maxBytes": 1024, "lines": 2000})
    missing = tool_ok(server, "fo_logs", {"logName": "Absent.log"})
    escaped = rpc(server, "tools/call", {"name": "fo_logs", "arguments": {"logName": "..\\secret.log"}})

    assert tail["text"].splitlines() == ["line 497", "line 498", "line 499"]
    assert window["truncatedBytes"] is True and window["text"].splitlines()[0].startswith("line ")
    assert missing["exists"] is False and missing["text"] == ""
    assert "file name" in escaped["error"]["message"]


def test_report_summarizes_a_run_report_inside_the_root(tmp_path: Path) -> None:
    lines = [
        {"type": "report", "protocolVersion": "fonline-agent/1", "app": {"role": "Baker", "name": "ManagedScriptBaker"}, "startedAt": "t"},
        {"type": "event", "seq": 1, "topic": "diagnostic", "uptimeMs": 1,
         "data": {"severity": "error", "file": "A.cs", "line": 3, "column": 1, "code": "CS1002", "message": "; expected"}},
        {"type": "event", "seq": 2, "topic": "app.log", "uptimeMs": 2, "data": {"level": "error", "message": "failed"}},
        {"type": "event", "seq": 3, "topic": "baker.progress", "uptimeMs": 3, "data": {"stage": "bake"}},
    ]
    report = tmp_path / "Reports" / "run.jsonl"
    report.parent.mkdir()
    report.write_text("".join(json.dumps(line) + "\n" for line in lines) + '{"type": "res', encoding="utf-8")
    (tmp_path / "other.json").write_text('{"type": "event"}\n', encoding="utf-8")
    server = make_server(tmp_path, profile={"schemaVersion": 1, "devName": "G"})

    running = tool_ok(server, "fo_report", {"path": "Reports/run.jsonl", "topics": ["app.log", "baker.progress"], "limit": 1})
    report.write_text("".join(json.dumps(line) + "\n" for line in lines) + json.dumps(
        {"type": "result", "success": False, "status": "failed", "diagnostics": {"errors": 1, "warnings": 0}}) + "\n", encoding="utf-8")
    finished = tool_ok(server, "fo_report", {"path": str(report)})
    missing = tool_ok(server, "fo_report", {"path": "Reports/absent.jsonl"})
    foreign = rpc(server, "tools/call", {"name": "fo_report", "arguments": {"path": "other.json"}})
    escaped = rpc(server, "tools/call", {"name": "fo_report", "arguments": {"path": "../outside.jsonl"}})

    assert running["app"]["name"] == "ManagedScriptBaker" and running["complete"] is False
    assert running["malformedLines"] == 1 and running["eventsOmitted"] == 1
    assert [event["topic"] for event in running["events"]] == ["baker.progress"]
    assert running["topicCounts"] == {"diagnostic": 1, "app.log": 1, "baker.progress": 1}
    assert finished["complete"] is True and finished["result"]["status"] == "failed"
    assert finished["diagnostics"] == [lines[1]["data"]] and len(finished["events"]) == 3
    assert missing == {"path": str((tmp_path / "Reports" / "absent.jsonl").resolve()), "exists": False}
    assert "not an agent run report" in foreign["error"]["message"]
    assert "project root" in escaped["error"]["message"]


FAKE_GAME = textwrap.dedent(
    """
    import json, os, re, sys, time
    from pathlib import Path

    sys.path.insert(0, {sample!r})
    sys.path.insert(0, {build_tools!r})
    import agent_sample

    log_stem, arguments = sys.argv[1], sys.argv[2:]
    settings, index = {{}}, 0

    while index < len(arguments):
        if arguments[index].startswith("-Apply"):
            index += 2
            continue

        settings[arguments[index].lstrip("-")] = arguments[index + 1].strip()
        index += 2

    Path(log_stem + ".log").write_text(json.dumps(arguments) + "\\nstarted\\n", encoding="utf-8")
    hosts = []

    if settings.get("Agent.Enabled") == "True":
        tokens = re.sub(r"\\$TARGET_ENV\\{{(\\w+)\\}}", lambda match: os.environ.get(match.group(1), ""), settings.get("Agent.Tokens", ""))
        parsed = (agent_sample.parse_token(tokens),) if tokens else ()
        # Like the engine, a server publishes its own host and one per embedded client; a client publishes one
        if "Server.AutoStartClientOnServer" in settings:
            roles = [("Server", 0)] + [("Client", index) for index in range(1, int(settings["Server.AutoStartClientOnServer"]) + 1)]
        else:
            roles = [("Client", 0)]

        for role, embedded_index in roles:
            host = agent_sample.SampleHost(app_role=role, embedded_index=embedded_index, host=settings["Agent.Host"],
                                           tokens=parsed, endpoint_dir=Path(settings["Agent.EndpointDir"]))

            if role == "Server":
                host.register_tool(agent_sample.SampleTool(
                    name="server.status", title="Server status", description="Fake server status", group="server", scope="observe",
                    execution="immediate", handler=lambda host, arguments: {{"sessionState": "Running"}}, read_only=True, idempotent=True))
            else:
                agent_sample.install_sample_tools(host)

            host.start()
            host.set_ready(True, "fake game")
            hosts.append(host)

    time.sleep(120)
    """
)


def write_fake_game(root: Path, binary: str) -> Path:
    script = root / "fake_game.py"
    script.write_text(FAKE_GAME.format(sample=str(SAMPLE_DIR), build_tools=str(BUILD_TOOLS)), encoding="utf-8")

    if os.name == "nt":
        wrapper = root / "Binaries" / f"{binary}.cmd"
        wrapper.parent.mkdir(parents=True, exist_ok=True)
        wrapper.write_text(f'@echo off\r\n"{sys.executable}" -I "{script}" {binary} %*\r\n', encoding="utf-8")
    else:
        wrapper = root / "Binaries" / binary
        wrapper.parent.mkdir(parents=True, exist_ok=True)
        wrapper.write_text(f'#!/bin/sh\nexec "{sys.executable}" -I "{script}" {binary} "$@"\n', encoding="utf-8")
        wrapper.chmod(0o755)

    return wrapper


@pytest.mark.skipif(not OWNERSHIP_PLATFORM, reason="owned launches are supported on Windows and Linux")
def test_launch_registers_embedded_client_endpoints_and_stops_the_tree(tmp_path: Path) -> None:
    root = tmp_path.resolve()
    wrapper = write_fake_game(root, "G_ServerHeadless")
    profile = {"schemaVersion": 1, "devName": "G", "config": "G.fomain"}

    with patch.dict(os.environ, {"FONLINE_AGENT_TOKEN": "launch-secret"}):
        server = make_server(root, token="launch-secret", profile=profile)
        rpc(server, "tools/list")

        try:
            launched = tool_ok(server, "fo_launch", {"role": "server_headless", "clientCount": 2, "binaryPath": str(wrapper.relative_to(root)),
                                                     "subConfigs": ["Smoke"], "timeoutMs": 30000})
            process_id = launched["processId"]
            notifications = [message["method"] for message in server.pending_notifications()]
            ready = tool_ok(server, "fo_wait_ready", {"processId": process_id, "timeoutMs": 5000})
            moved = tool_ok(server, "fo_sample_move", {"endpointId": f"p{process_id}.client.2", "arguments": {"x": 1, "y": 2}})
            ambiguous = rpc(server, "tools/call", {"name": "fo_sample_echo", "arguments": {"arguments": {"text": "a"}}})
            server_status = tool_ok(server, "fo_server_status")
            rediscovered = tool_ok(server, "fo_discover", {"processId": process_id})
            logs = tool_ok(server, "fo_logs", {"processId": process_id})
            processes = tool_ok(server, "fo_processes")["processes"]
        finally:
            stopped = tool_ok(server, "fo_stop_process", {"all": True})

    endpoint_dir = Path(launched["endpointDir"])
    assert launched["wait"]["ready"] is True, launched
    assert [entry["endpointId"] for entry in launched["endpoints"]] == [f"p{process_id}.server", f"p{process_id}.client.1", f"p{process_id}.client.2"]
    assert launched["selectedEndpoint"]["endpointId"] == f"p{process_id}.server"
    assert "notifications/tools/list_changed" in notifications
    assert "-ApplySubConfig" in launched["command"] and "Smoke" in launched["command"]
    assert "agent-mcp:all:$TARGET_ENV{FONLINE_AGENT_TOKEN}" in launched["command"]
    assert "launch-secret" not in json.dumps(launched)
    assert ready["ready"] is True and len(ready["endpoints"]) == 3
    assert moved["endpointId"] == f"p{process_id}.client.2" and moved["status"] == "completed"
    assert "several endpoints offer sample.echo" in ambiguous["error"]["message"]
    assert server_status["endpointId"] == f"p{process_id}.server" and server_status["result"] == {"sessionState": "Running"}
    assert len(rediscovered["endpoints"]) == 3
    assert logs["exists"] is True and "started" in logs["text"]
    assert processes[0]["running"] is True and processes[0]["expectedEndpoints"] == 3
    assert stopped["stopped"][0]["processId"] == process_id
    assert tool_ok(server, "fo_processes")["processes"] == []
    assert tool_ok(server, "fo_endpoints")["endpoints"] == []
    assert not endpoint_dir.exists()


@pytest.mark.skipif(not OWNERSHIP_PLATFORM, reason="owned launches are supported on Windows and Linux")
def test_launch_reports_a_process_that_exits_before_publishing(tmp_path: Path) -> None:
    root = tmp_path.resolve()
    script = root / "exits.py"
    script.write_text("raise SystemExit(7)\n", encoding="utf-8")
    binary = root / "Binaries" / ("G_Client.cmd" if os.name == "nt" else "G_Client")
    binary.parent.mkdir(parents=True)

    if os.name == "nt":
        binary.write_text(f'@echo off\r\n"{sys.executable}" -I "{script}"\r\nexit /b 7\r\n', encoding="utf-8")
    else:
        binary.write_text(f'#!/bin/sh\nexec "{sys.executable}" -I "{script}"\n', encoding="utf-8")
        binary.chmod(0o755)

    server = make_server(root, profile={"schemaVersion": 1, "devName": "G"})
    launched = tool_ok(server, "fo_launch", {"role": "client", "binaryPath": str(binary), "timeoutMs": 20000})
    tool_ok(server, "fo_stop_process", {"all": True})

    assert launched["wait"]["ready"] is False and launched["wait"]["processExited"] is True
    assert launched["wait"]["returnCode"] == 7 and launched["wait"]["missing"] == ["app"]


# Process ownership through the real gateway


LEAF_SCRIPT = """
import os, sys, time
with open(sys.argv[1], "w", encoding="utf-8") as handle:
    handle.write(str(os.getpid()))
time.sleep(120)
"""


def local_process_alive(pid: int) -> bool:
    if os.name == "posix":
        try:
            os.kill(pid, 0)
            return True
        except ProcessLookupError:
            return False
        except PermissionError:
            return True

    import ctypes
    from ctypes import wintypes

    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.OpenProcess.restype = wintypes.HANDLE
    kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel32.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel32.OpenProcess(0x1000, False, pid)

    if not handle:
        return False

    try:
        exit_code = wintypes.DWORD()
        return bool(kernel32.GetExitCodeProcess(handle, ctypes.byref(exit_code))) and exit_code.value == 259
    finally:
        kernel32.CloseHandle(handle)


def wait_for_exit(pid: int, timeout: float = 15.0) -> bool:
    deadline = time.monotonic() + timeout

    while time.monotonic() < deadline:
        if not local_process_alive(pid):
            return True

        time.sleep(0.1)

    return not local_process_alive(pid)


def kill_by_pid(pid: int) -> None:
    # Test cleanup of one known leaf PID that this test created; never by image name
    if os.name == "posix":
        try:
            os.kill(pid, 9)
        except ProcessLookupError:
            pass
    else:
        subprocess.run(["taskkill", "/PID", str(pid), "/T", "/F"], capture_output=True, check=False)


class OwnershipFixture:
    def __init__(self, root: Path) -> None:
        self.root = root
        self.clients: list[runner.McpProcess] = []
        self.leaves: list[int] = []
        (root / "profile.json").write_text(
            json.dumps({"schemaVersion": 1, "roles": {"client": {"binary": "sleeper", "endpoints": "none"}}}), encoding="utf-8"
        )

    def make_tree(self, tag: str, *, detached: bool = False, parent_exits: bool = False, nested: bool = True) -> tuple[Path, Path]:
        pid_file = self.root / f"leaf_{tag}.pid"
        leaf = self.root / f"leaf_{tag}.py"
        leaf.write_text(LEAF_SCRIPT.replace("sys.argv[1]", repr(str(pid_file))), encoding="utf-8")
        target = leaf

        if nested:
            parent = self.root / f"parent_{tag}.py"
            parent.write_text(
                "import subprocess,sys,time\nfrom pathlib import Path\n"
                f"child=subprocess.Popen([sys.executable,{str(leaf)!r}],start_new_session={detached!r})\n"
                f"pid=Path({str(pid_file)!r})\n"
                "while not pid.exists() or not pid.read_text().strip():time.sleep(0.01)\n"
                + ("" if parent_exits else "child.wait()\n"),
                encoding="utf-8",
            )
            target = parent

        if os.name == "nt":
            wrapper = self.root / f"sleeper_{tag}.cmd"
            wrapper.write_text(f'@echo off\r\n"{sys.executable}" -I "{target}"\r\n', encoding="utf-8")
        else:
            wrapper = self.root / f"sleeper_{tag}"
            wrapper.write_text(f'#!/bin/sh\nexec "{sys.executable}" -I "{target}"\n', encoding="utf-8")
            wrapper.chmod(0o755)

        return wrapper, pid_file

    def spawn(self, extra: list[str] | None = None, guardian_code: str | None = None) -> runner.McpProcess:
        arguments = ["--project-root", str(self.root), "--launch-profile", str(self.root / "profile.json"), *(extra or [])]
        command = runner.build_gateway_command(arguments)

        if guardian_code is not None:
            setup = (
                f"import sys;sys.path.insert(0,{str(BUILD_TOOLS)!r});"
                "from agent_mcp import process_owner as owner;from agent_mcp import cli;"
                f"owner.guardian_command=lambda:[sys.executable,'-u','-c',{guardian_code!r}];"
                "raise SystemExit(cli.main())"
            )
            command = [sys.executable, "-u", "-c", setup, *arguments]

        client = runner.McpProcess(command, request_timeout=30.0, env={**os.environ, "FONLINE_AGENT_TOKEN": ""})
        self.clients.append(client)
        runner.initialize_client(client, "ownership-regression")
        return client

    def launch(self, client: runner.McpProcess, wrapper: Path) -> dict[str, Any]:
        return runner.call_tool(client, "fo_launch", {"role": "client", "binaryPath": str(wrapper), "agent": False})

    def wait_pid(self, pid_file: Path, timeout: float = 15.0) -> int:
        deadline = time.monotonic() + timeout

        while time.monotonic() < deadline:
            if pid_file.exists() and pid_file.read_text(encoding="utf-8").strip():
                pid = int(pid_file.read_text(encoding="utf-8"))
                self.leaves.append(pid)
                return pid

            time.sleep(0.05)

        raise AssertionError(f"leaf did not write {pid_file}")

    def close(self) -> None:
        # Closing also releases the pipes of a gateway that a test already terminated
        for client in self.clients:
            client.close()

        for pid in self.leaves:
            if local_process_alive(pid):
                kill_by_pid(pid)


@pytest.fixture
def ownership(tmp_path: Path) -> Iterator[OwnershipFixture]:
    if not OWNERSHIP_PLATFORM:
        pytest.skip("process ownership is supported on Windows and Linux")

    fixture = OwnershipFixture(tmp_path.resolve())
    yield fixture
    fixture.close()


@pytest.mark.parametrize("mode", ["eof", "terminate", "hard"])
def test_gateway_exit_stops_launched_trees_including_descendants(ownership: OwnershipFixture, mode: str) -> None:
    client = ownership.spawn()
    wrapper, pid_file = ownership.make_tree(mode)
    launched = ownership.launch(client, wrapper)
    leaf = ownership.wait_pid(pid_file)

    assert local_process_alive(leaf)

    if mode == "eof":
        client.close()
    elif mode == "terminate":
        client.process.terminate()
        client.process.wait(timeout=10)
    else:
        client.process.kill()
        client.process.wait(timeout=10)

    assert wait_for_exit(int(launched["osPid"]))
    assert wait_for_exit(leaf), f"descendant survived gateway {mode}"


def test_keep_processes_mode_leaves_the_tree_running(ownership: OwnershipFixture) -> None:
    client = ownership.spawn(["--keep-processes-on-exit"])
    wrapper, pid_file = ownership.make_tree("keep", nested=False)
    ownership.launch(client, wrapper)
    leaf = ownership.wait_pid(pid_file)

    client.close()
    time.sleep(1.0)

    assert local_process_alive(leaf)


def test_stop_one_tree_preserves_the_other(ownership: OwnershipFixture) -> None:
    client = ownership.spawn()
    first, first_file = ownership.make_tree("first")
    second, second_file = ownership.make_tree("second")
    first_launch = ownership.launch(client, first)
    ownership.launch(client, second)
    first_leaf = ownership.wait_pid(first_file)
    second_leaf = ownership.wait_pid(second_file)

    runner.call_tool(client, "fo_stop_process", {"processId": first_launch["processId"]})

    assert wait_for_exit(first_leaf)
    assert local_process_alive(second_leaf)

    runner.call_tool(client, "fo_stop_process", {"all": True})

    assert wait_for_exit(second_leaf)
    assert runner.call_tool(client, "fo_processes")["processes"] == []


def test_owned_process_reports_target_pid_and_exit_code(tmp_path: Path) -> None:
    if not OWNERSHIP_PLATFORM:
        pytest.skip("process ownership is supported on Windows and Linux")

    pid_file = tmp_path / "target.pid"
    code = f"import os;from pathlib import Path;Path({str(pid_file)!r}).write_text(str(os.getpid()));raise SystemExit(23)"
    process = process_owner.spawn_managed_process([sys.executable, "-c", code], str(tmp_path), False)

    assert process.wait(timeout=15) == 23
    assert process.pid == int(pid_file.read_text())
    assert process.poll() == 23


@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="Linux child subreaper")
def test_linux_detached_descendant_is_stopped_after_primary_exit(ownership: OwnershipFixture) -> None:
    wrapper, pid_file = ownership.make_tree("detached", detached=True, parent_exits=True)
    process = process_owner.spawn_managed_process([str(wrapper)], str(ownership.root), False)

    assert process.wait(timeout=15) == 0
    assert wait_for_exit(ownership.wait_pid(pid_file))


def test_owner_initialization_failure_rejects_the_launch(ownership: OwnershipFixture) -> None:
    code = (
        f"import sys;sys.path.insert(0,{str(BUILD_TOOLS)!r});"
        "from agent_mcp import process_owner as owner\n"
        "def fail():raise OSError('injected protection failure')\n"
        "owner.arm_windows_owner=fail;owner.arm_linux_owner=fail\n"
        "raise SystemExit(owner.guardian_main())"
    )
    client = ownership.spawn(guardian_code=code)
    wrapper, pid_file = ownership.make_tree("failure", nested=False)

    with pytest.raises(runner.McpRunnerError, match="injected protection failure"):
        ownership.launch(client, wrapper)

    assert not pid_file.exists()
    assert runner.call_tool(client, "fo_processes")["processes"] == []


def test_unsupported_platform_rejects_ownership_before_starting_the_target() -> None:
    with patch.object(process_owner.sys, "platform", "darwin"), \
            patch.object(process_owner, "report_status") as report, \
            patch.object(process_owner.subprocess, "Popen") as popen:
        process_owner.guardian_main()

    popen.assert_not_called()
    assert "requires Windows or Linux" in report.call_args.args[0]["error"]


def test_keep_mode_spawns_without_an_owner(tmp_path: Path) -> None:
    with patch.object(process_owner, "OwnedProcess") as owner, patch.object(process_owner.subprocess, "Popen") as popen:
        result = process_owner.spawn_managed_process(["fixture"], str(tmp_path), True)

    assert result is popen.return_value
    owner.assert_not_called()


def test_exit_cleanup_reports_a_stop_failure_without_raising(tmp_path: Path) -> None:
    class FailingOrchestrator:
        def stop_all_for_exit(self) -> None:
            raise RuntimeError("registry refuses to stop")

    stderr = io.StringIO()

    with patch("sys.stderr", stderr):
        cli.stop_owned_processes(FailingOrchestrator())  # type: ignore[arg-type]

    assert "gateway exit process cleanup failed" in stderr.getvalue()


# Runner client and advisory helpers


def test_mcp_process_keeps_notifications_and_discards_late_responses() -> None:
    client = runner.McpProcess.__new__(runner.McpProcess)
    client._next_id = 1
    client._request_timeout = 0.001
    client._abandoned_request_ids = set()
    client._stdout_lines = queue.Queue()
    client.notifications = []

    class FakeProcess:
        stdin = io.StringIO()
        returncode = None

        def poll(self) -> None:
            return None

    client._process = FakeProcess()  # type: ignore[assignment]

    with pytest.raises(runner.McpRunnerError, match="response timeout"):
        client.request("tools/call", {"name": "slow"})

    client._stdout_lines.put(json.dumps({"jsonrpc": "2.0", "method": "notifications/tools/list_changed"}) + "\n")
    client._stdout_lines.put(json.dumps({"jsonrpc": "2.0", "id": 1, "result": {"late": True}}) + "\n")
    client._stdout_lines.put(json.dumps({"jsonrpc": "2.0", "id": 2, "result": {"ok": True}}) + "\n")
    response = client.request("tools/call", {"name": "fast"}, timeout=1.0)

    assert response["result"] == {"ok": True}
    assert client._abandoned_request_ids == set()
    assert client.notifications == [{"jsonrpc": "2.0", "method": "notifications/tools/list_changed"}]

    client._stdout_lines.put(json.dumps({"jsonrpc": "2.0", "id": 99, "result": {}}) + "\n")
    with pytest.raises(runner.McpRunnerError, match="unexpected MCP response id"):
        client.request("ping", timeout=1.0)


def test_runner_drives_the_gateway_process_end_to_end(tmp_path: Path, host: SampleHost) -> None:
    command = runner.build_gateway_command(["--port", str(host.port), "--project-root", str(tmp_path)])
    client = runner.McpProcess(command, request_timeout=30.0)

    try:
        info = runner.initialize_client(client, "runner-test")
        endpoint = {"endpointId": "default"}
        payload = runner.call_tool(client, "fo_sample_echo", runner.call_args(endpoint, {"text": "hi"}))
        ready = runner.wait_ready(client, endpoint, require_fields=["ready"], timeout_ms=2000)

        with pytest.raises(runner.McpRunnerError, match="unknown processId"):
            runner.call_tool(client, "fo_stop_process", {"processId": 5})
        with pytest.raises(runner.McpRunnerError, match="tool error"):
            runner.call_tool(client, "fo_sample_fail", runner.call_args(endpoint))
    finally:
        exit_code = client.close()

    assert info["serverInfo"]["name"] == "fonline-agent"
    assert runner.verify_operation(payload, "echo") == {"text": "hi"}
    assert ready["ready"] is True
    assert exit_code == 0


def test_report_writer_replaces_files_atomically(tmp_path: Path) -> None:
    target = tmp_path / "reports" / "run.json"

    runner.write_json_report(target, {"status": "passed", "name": "проверка"})
    runner.write_json_report(target, {"status": "failed"})

    assert json.loads(target.read_text(encoding="utf-8")) == {"status": "failed"}
    assert [path.name for path in target.parent.iterdir()] == ["run.json"]


def test_call_args_and_operation_verification() -> None:
    arguments = runner.call_args({"endpointId": "p1.client", "role": "client"}, {"x": 1}, reason="qa", dry_run=True, wait_ms=0)

    assert arguments == {"endpointId": "p1.client", "arguments": {"x": 1}, "reason": "qa", "dryRun": True, "waitMs": 0}
    assert runner.verify_operation({"status": "completed", "result": {"a": 1}}, "done") == {"a": 1}

    with pytest.raises(runner.McpRunnerError, match="still running"):
        runner.verify_operation({"status": "running", "operationId": 3}, "slow")
    with pytest.raises(runner.McpRunnerError, match="failed: boom"):
        runner.verify_operation({"status": "failed", "error": "boom"}, "broken")


def test_advisory_helpers_rank_and_bound_options() -> None:
    options = [
        advisory.task_option("loot", 140, "near", "game_pick", {"id": 1}),
        advisory.task_option("talk", 50, "quest", "game_talk", {"id": 2}, {"npc": "guard"}),
        advisory.task_option("rest", 50, "safe", "game_rest", {}),
    ]

    assert options[0]["score"] == 100 and options[1]["npc"] == "guard"
    assert [option["kind"] for option in advisory.ranked_options(options, {"maxResults": 2})] == ["loot", "talk"]
    assert advisory.clamp_score("x") == 0 and advisory.clamp_score(-5) == 0
    assert advisory.int_or_default(True, 3) == 3 and advisory.int_or_default("7") == 7
    assert advisory.result_limit({"maxResults": 1000}) == 100 and advisory.result_limit({"maxResults": 0}) == 1
