"""End-to-end smoke of the Agent Protocol sample through agent_client.py and the agent_mcp gateway."""

from __future__ import annotations

import argparse
import json
import os
import queue
import shutil
import subprocess
import sys
import tempfile
import threading
from pathlib import Path
from typing import Any


ENGINE_ROOT = Path(__file__).resolve().parents[2]
SAMPLE = Path(__file__).resolve().with_name("agent_sample.py")
sys.path.insert(0, str(ENGINE_ROOT / "BuildTools"))

from agent_client import AgentClient, AuthorizationError, RemoteError, discover_endpoints  # noqa: E402
from agent_mcp import runner  # noqa: E402


TOKEN_ENV = "FONLINE_AGENT_SAMPLE_TOKEN"
HOST_TOKEN_ENV = "FONLINE_AGENT_SAMPLE_HOST_TOKEN"
READY_PREFIX = "AGENT_SAMPLE_READY "


def _read_ready(process: subprocess.Popen[str], timeout: float) -> dict[str, Any]:
    lines: queue.Queue[str] = queue.Queue()

    def read_line() -> None:
        assert process.stdout is not None
        lines.put(process.stdout.readline())

    threading.Thread(target=read_line, daemon=True).start()

    try:
        line = lines.get(timeout=timeout)
    except queue.Empty as exception:
        raise RuntimeError("sample did not publish its ready marker") from exception

    if not line.startswith(READY_PREFIX):
        raise RuntimeError(f"unexpected sample startup output: {line.rstrip()}")

    value = json.loads(line[len(READY_PREFIX) :])

    if not isinstance(value, dict):
        raise RuntimeError("sample ready marker is not a JSON object")

    return value


def _expect_remote_error(code: int, action: Any) -> RemoteError:
    try:
        action()
    except RemoteError as error:
        if error.code != code:
            raise AssertionError(f"expected error {code}, got {error.code}: {error.message}") from error

        return error

    raise AssertionError(f"expected error {code}, but the request succeeded")


def _check(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def run_client_checks(endpoint_dir: Path, token: str, timeout: float) -> list[str]:
    checks: list[str] = []
    endpoints = discover_endpoints(endpoint_dir, role="sample")
    _check(len(endpoints) == 1 and endpoints[0].token_required, "endpoint file of the running sample was not discovered")
    checks.append("endpoint-discovered")
    endpoint = endpoints[0]

    try:
        AgentClient.from_endpoint(endpoint, timeout=timeout, token="wrong-token").connect()
    except AuthorizationError:
        checks.append("wrong-token-rejected")
    else:
        raise AssertionError("a wrong token was accepted")

    with AgentClient.from_endpoint(endpoint, timeout=timeout, token=token, scopes=["observe"]) as observer:
        _check(observer.granted_scopes == ("observe",), "requested scopes did not narrow the grant")
        _check([tool["scope"] for tool in observer.list_tools()] == ["observe"] * 3, "an observer listed tools beyond its scope")
        _expect_remote_error(-32003, lambda: observer.call_tool("sample.move", {"x": 1, "y": 1}))
        checks.append("scopes-narrowed")

    with AgentClient.from_endpoint(endpoint, timeout=timeout, token=token) as client:
        _check(client.token_label == "smoke" and client.app["instanceId"] == endpoint.instance_id, "identity differs from the endpoint file")
        _check(client.ping() == {"ok": True} and client.status()["ready"] is True, "host is not ready")
        checks.append("initialized")

        echo = client.call_tool("sample.echo", {"text": "hello"})
        _check(echo["status"] == "completed" and echo["result"] == {"text": "hello"}, "immediate tool result differs")
        _expect_remote_error(-32602, lambda: client.call_tool("sample.move", {"x": "far", "y": 0}))
        _expect_remote_error(-32004, lambda: client.call_tool("sample.missing"))
        checks.append("tool-validation")

        moved = client.call_tool("sample.move", {"x": 7, "y": 9}, actor={"via": "smoke"})
        state = client.read_resource("fo://sample/state")
        _check(moved["status"] == "completed" and state["json"]["agent"] == {"x": 7, "y": 9}, "main-loop tool did not publish its state")
        checks.append("main-loop-and-resource")

        counting = client.call_tool("sample.count", {"to": 50, "delayMs": 20}, wait_ms=100)
        _check(counting["status"] == "running" and counting["progress"] > 0, "worker tool did not report progress")
        client.cancel_operation(counting["operationId"])
        cancelled = client.wait_operation(counting["operationId"], timeout=timeout)
        _check(cancelled["status"] == "failed" and "Cancelled" in cancelled["error"], "running tool ignored cancellation")
        checks.append("progress-and-cancel")

        _expect_remote_error(-32602, lambda: client.call_tool("sample.reset"))
        preview = client.call_tool("sample.reset", reason="smoke preview", dry_run=True)
        _check(preview["result"]["dryRun"] is True, "dry run executed the reset")
        checks.append("operate-reason-and-dry-run")

        events = client.read_events(0, topics=["sample", "app.audit"])
        topics = [event["topic"] for event in events["events"]]
        _check("sample.moved" in topics and "app.audit" in topics, "events or audit records are missing")
        empty = client.read_events(events["latestSeq"], topics=["sample.moved"], wait_ms=50)
        _check(empty["events"] == [], "long poll returned an unrelated event")
        checks.append("events-and-audit")

    return checks


def run_gateway_checks(endpoint_dir: Path, token: str, timeout: float) -> list[str]:
    checks: list[str] = []
    command = runner.build_gateway_command(["--discover", str(endpoint_dir), "--token-env", TOKEN_ENV, "--timeout", str(timeout)])
    client = runner.McpProcess(command, request_timeout=60.0, env={**os.environ, TOKEN_ENV: token})

    try:
        runner.initialize_client(client, "agent-sample-smoke")
        tools = {tool["name"] for tool in runner.require_result(client.request("tools/list"), "tools/list")["tools"]}
        _check({"fo_call", "fo_sample_move", "fo_sample_count", "fo_app_status"}.issubset(tools), "generated app tools are missing")
        checks.append("gateway-tools-generated")

        endpoint = runner.call_tool(client, "fo_endpoints")["endpoints"][0]
        moved = runner.call_tool(client, "fo_sample_move", runner.call_args(endpoint, {"x": 3, "y": 4}))
        _check(runner.verify_operation(moved, "sample.move")["agent"] == {"x": 3, "y": 4}, "gateway call result differs")
        checks.append("gateway-app-tool")

        started = runner.call_tool(client, "fo_sample_count", runner.call_args(endpoint, {"to": 5, "delayMs": 20}, wait_ms=0))
        finished = runner.call_tool(client, "fo_wait_operation", {**runner.endpoint_args(endpoint), "operationId": started["operationId"]})
        _check(finished["status"] == "completed" and finished["result"] == {"counted": 5}, "gateway operation wait differs")
        checks.append("gateway-operation-wait")

        resources = runner.require_result(client.request("resources/list"), "resources/list")["resources"]
        content = runner.require_result(client.request("resources/read", {"uri": resources[0]["uri"]}), "resources/read")["contents"][0]
        _check(json.loads(content["text"])["agent"] == {"x": 3, "y": 4}, "gateway resource differs")
        checks.append("gateway-resource")

        events = runner.call_tool(client, "fo_next_events", {**runner.endpoint_args(endpoint), "topics": ["sample.moved"]})
        _check(events["events"] and events["cursor"] == events["events"][-1]["seq"], "gateway event cursor differs")
        checks.append("gateway-events")
    finally:
        exit_code = client.close()

    _check(exit_code == 0, f"gateway exited with {exit_code}: {client.stderr_text()}")
    return checks


def run_smoke(timeout: float = 10.0) -> dict[str, Any]:
    token = "sample-smoke-token"
    endpoint_dir = Path(tempfile.mkdtemp(prefix="agent_sample_"))
    environment = {**os.environ, HOST_TOKEN_ENV: f"smoke:all:{token}"}
    process = subprocess.Popen(
        [sys.executable, str(SAMPLE), "--endpoint-dir", str(endpoint_dir), "--token-env", HOST_TOKEN_ENV],
        cwd=ENGINE_ROOT,
        env=environment,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
    )

    try:
        _read_ready(process, timeout)
        checks = run_client_checks(endpoint_dir, token, timeout)
        checks.extend(run_gateway_checks(endpoint_dir, token, timeout))
    finally:
        process.terminate()

        try:
            process.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=timeout)

        for stream in (process.stdout, process.stderr):
            if stream is not None:
                stream.close()

        shutil.rmtree(endpoint_dir, ignore_errors=True)

    return {"ok": True, "checks": checks, "checkCount": len(checks)}


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Drive the Agent Protocol sample through the client and the MCP gateway.")
    parser.add_argument("--timeout", type=float, default=10.0, help="Startup and socket timeout in seconds.")
    args = parser.parse_args(argv)

    try:
        result = run_smoke(args.timeout)
    except (AssertionError, OSError, RuntimeError, runner.McpRunnerError) as error:
        print(f"Agent sample smoke failed: {error}", file=sys.stderr)
        return 1

    print(json.dumps(result, separators=(",", ":")))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
