from __future__ import annotations

import contextlib
import io
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path
from unittest.mock import patch


ENGINE_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ENGINE_ROOT / "BuildTools"))
sys.path.insert(0, str(ENGINE_ROOT / "Examples/AgentSample"))

import agent_client  # noqa: E402
import agent_sample  # noqa: E402
import run_smoke  # noqa: E402


AGENT_HOST_SOURCE = ENGINE_ROOT / "Source/Common/AgentHost.cpp"
AGENT_HOST_HEADER = ENGINE_ROOT / "Source/Common/AgentHost.h"
SETTINGS_SOURCE = ENGINE_ROOT / "Source/Common/Settings.inc"


class _OneResponsePeer:
    def __init__(self, *responses: bytes) -> None:
        self._responses = list(responses)
        self._listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self._listener.bind(("127.0.0.1", 0))
        self._listener.listen(1)
        self.port = int(self._listener.getsockname()[1])
        self.requests: list[dict[str, object]] = []
        self._thread = threading.Thread(target=self._serve, daemon=True)

    def __enter__(self) -> _OneResponsePeer:
        self._thread.start()
        return self

    def __exit__(self, *_: object) -> None:
        self._listener.close()
        self._thread.join(timeout=2)

    def _serve(self) -> None:
        try:
            connection, _ = self._listener.accept()

            with connection:
                stream = connection.makefile("rb")

                for response in self._responses:
                    line = stream.readline()

                    if not line:
                        return

                    self.requests.append(json.loads(line))
                    connection.sendall(response)
        except OSError:
            return


def _initialize_response(request_id: int = 1) -> bytes:
    app = {
        "protocolVersion": agent_client.PROTOCOL_VERSION,
        "appRole": "Client",
        "appName": "Peer",
        "instanceId": "0123456789abcdef",
        "pid": 1,
        "embeddedIndex": None,
        "engineVersion": "test",
        "projectVersion": "test",
        "buildScopeCap": ["observe"],
        "scopeCap": ["observe"],
        "tokenRequired": False,
    }
    result = {
        "protocolVersion": agent_client.PROTOCOL_VERSION,
        "app": app,
        "grantedScopes": ["observe"],
        "tokenLabel": "loopback",
        "limits": {"maxLineBytes": agent_client.MAX_LINE_BYTES, "maxWaitMs": 60000, "maxEventLimit": 500},
    }
    return json.dumps({"jsonrpc": "2.0", "id": request_id, "result": result}).encode() + b"\n"


class _HostFixture:
    """In-process sample host; every test gets a fresh one and an endpoint directory."""

    def __init__(self, **options: object) -> None:
        self.directory = Path(tempfile.mkdtemp(prefix="agent_protocol_test_"))
        self.host = agent_sample.SampleHost(endpoint_dir=self.directory, **options)  # type: ignore[arg-type]
        agent_sample.install_sample_tools(self.host)
        self.host.start()
        self.host.set_ready(True, "test")

    def client(self, **options: object) -> agent_client.AgentClient:
        return agent_client.AgentClient("127.0.0.1", self.host.port, timeout=5.0, **options)  # type: ignore[arg-type]

    def raw(self, *lines: bytes) -> list[dict[str, object]]:
        with socket.create_connection(("127.0.0.1", self.host.port), timeout=5.0) as connection:
            stream = connection.makefile("rb")
            responses = []

            for line in lines:
                connection.sendall(line)
                responses.append(json.loads(stream.readline()))

            return responses

    def close(self) -> None:
        self.host.stop()
        shutil.rmtree(self.directory, ignore_errors=True)


class AgentClientTests(unittest.TestCase):
    def test_rejects_invalid_timeouts_before_connection(self) -> None:
        for timeout in (float("nan"), float("inf"), float("1e309"), float("-inf"), 0, -1, True, "5", 10**400):
            with self.subTest(timeout=timeout), patch.object(agent_client.socket, "create_connection") as connection:
                with self.assertRaisesRegex(ValueError, "timeout must be a finite positive number"):
                    agent_client.AgentClient(port=1, timeout=timeout)  # type: ignore[arg-type]

                connection.assert_not_called()

    def test_rejects_invalid_ports_scopes_and_tokens(self) -> None:
        for port in (0, 65536, True, "1"):
            with self.subTest(port=port), self.assertRaisesRegex(ValueError, "port must be"):
                agent_client.AgentClient(port=port)  # type: ignore[arg-type]

        with self.assertRaisesRegex(ValueError, "scopes entries"):
            agent_client.AgentClient(port=1, scopes=["observe", "root"])
        with self.assertRaisesRegex(ValueError, "list of scope names"):
            agent_client.AgentClient(port=1, scopes="observe")  # type: ignore[arg-type]
        with self.assertRaisesRegex(ValueError, "token must be a string"):
            agent_client.AgentClient(port=1, token=None)  # type: ignore[arg-type]

        self.assertEqual(agent_client.parse_scope_list("all"), agent_client.SCOPES)
        self.assertEqual(agent_client.parse_scope_list("operate, observe"), ("operate", "observe"))

    def test_remote_endpoints_need_explicit_opt_in_and_a_token(self) -> None:
        with self.assertRaisesRegex(ValueError, "explicit allow_remote"):
            agent_client.AgentClient("192.0.2.10", 1, token="remote-token")

        for host in ("192.0.2.10", "example.invalid"):
            with self.subTest(host=host), self.assertRaisesRegex(ValueError, "non-empty token"):
                agent_client.AgentClient(host, 1, allow_remote=True)

        agent_client.AgentClient("192.0.2.10", 1, allow_remote=True, token="remote-token").close()
        self.assertTrue(agent_client.is_loopback_host("localhost"))
        self.assertTrue(agent_client.is_loopback_host("127.0.0.2"))
        self.assertFalse(agent_client.is_loopback_host("0.0.0.0"))

    def test_session_properties_require_a_connection(self) -> None:
        client = agent_client.AgentClient(port=1)

        with self.assertRaisesRegex(agent_client.AgentError, "not connected"):
            _ = client.app

    def test_cli_reads_the_token_from_the_environment_only(self) -> None:
        help_text = agent_client.create_parser().format_help()

        self.assertIn("--token-env", help_text)
        self.assertNotIn("--token TOKEN", help_text)

        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            agent_client.create_parser().parse_args(["--token", "secret", "ping"])

        stderr = io.StringIO()

        with patch.dict(os.environ, {"FONLINE_AGENT_TOKEN": ""}), contextlib.redirect_stderr(stderr):
            exit_code = agent_client.main(["--host", "192.0.2.10", "--port", "1", "--allow-remote", "ping"])

        self.assertEqual(exit_code, 1)
        self.assertIn("non-empty token", stderr.getvalue())

    def test_cli_needs_exactly_one_endpoint_source(self) -> None:
        stderr = io.StringIO()

        with contextlib.redirect_stderr(stderr):
            self.assertEqual(agent_client.main(["ping"]), 1)

        self.assertIn("exactly one of --endpoint-file, --endpoint-dir or --port", stderr.getvalue())

    def test_initialize_is_sent_first_with_version_token_and_scopes(self) -> None:
        pong = b'{"jsonrpc":"2.0","id":2,"result":{"ok":true}}\n'

        with _OneResponsePeer(_initialize_response(), pong) as peer:
            with agent_client.AgentClient("127.0.0.1", peer.port, token="secret", scopes=["observe"]) as client:
                self.assertEqual(client.ping(), {"ok": True})
                self.assertEqual(client.granted_scopes, ("observe",))
                self.assertEqual(client.app["appRole"], "Client")

        self.assertEqual(peer.requests[0]["method"], "initialize")
        self.assertEqual(peer.requests[0]["params"], {"protocolVersion": "fonline-agent/1", "token": "secret", "scopes": ["observe"]})
        self.assertEqual(peer.requests[1]["method"], "ping")

    def test_rejects_a_host_that_speaks_another_protocol(self) -> None:
        response = b'{"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"other"}}\n'

        with _OneResponsePeer(response) as peer:
            client = agent_client.AgentClient("127.0.0.1", peer.port)

            with self.assertRaisesRegex(agent_client.ProtocolError, "fonline-agent/1"):
                client.connect()

            self.assertIsNone(client._socket)

    def test_drops_the_connection_after_a_failed_exchange(self) -> None:
        cases = (
            (b"not-json\n", "not valid UTF-8 JSON"),
            (b'{"jsonrpc":"2.0","id":99,"result":{}}\n', "id does not match"),
            (b'{"jsonrpc":"2.0","id":2,"result":{},"error":{"code":-1,"message":"bad"}}\n', "exactly one"),
            (b'{"jsonrpc":"1.0","id":2,"result":{}}\n', "unsupported jsonrpc"),
            (b'{"jsonrpc":"2.0","id":2,"error":{"code":"x","message":"bad"}}\n', "invalid shape"),
            (b"{" + b" " * agent_client.MAX_LINE_BYTES + b"}\n", "exceeds"),
        )

        for response, message in cases:
            with self.subTest(message=message), _OneResponsePeer(_initialize_response(), response) as peer:
                client = agent_client.AgentClient("127.0.0.1", peer.port)
                client.connect()

                with self.assertRaisesRegex(agent_client.ProtocolError, message):
                    client.status()

                self.assertIsNone(client._socket)

    def test_connection_errors_with_a_null_id_close_the_client(self) -> None:
        refused = b'{"jsonrpc":"2.0","id":null,"error":{"code":-32002,"message":"Too many agent connections"}}\n'

        with _OneResponsePeer(refused) as peer:
            client = agent_client.AgentClient("127.0.0.1", peer.port)

            with self.assertRaises(agent_client.RemoteError) as raised:
                client.connect()

            self.assertEqual(raised.exception.code, -32002)
            self.assertIsNone(client._socket)

    def test_events_must_be_ordered_and_newer_than_the_cursor(self) -> None:
        response = b'{"jsonrpc":"2.0","id":2,"result":{"latestSeq":5,"oldestSeq":1,"events":[{"seq":4,"topic":"a","data":{}},{"seq":3,"topic":"a","data":{}}]}}\n'

        with _OneResponsePeer(_initialize_response(), response) as peer:
            with agent_client.AgentClient("127.0.0.1", peer.port) as client:
                with self.assertRaisesRegex(agent_client.ProtocolError, "ascending"):
                    client.read_events(2)


class EndpointDiscoveryTests(unittest.TestCase):
    def setUp(self) -> None:
        self.directory = Path(tempfile.mkdtemp(prefix="agent_endpoints_test_"))

    def tearDown(self) -> None:
        shutil.rmtree(self.directory, ignore_errors=True)

    def write(self, name: str, **overrides: object) -> Path:
        content: dict[str, object] = {
            "protocolVersion": "fonline-agent/1",
            "appRole": "Client",
            "appName": "Game",
            "instanceId": "0011223344556677",
            "pid": os.getpid(),
            "embeddedIndex": None,
            "engineVersion": "e",
            "projectVersion": "p",
            "buildScopeCap": ["observe", "control"],
            "scopeCap": ["observe"],
            "tokenRequired": False,
            "host": "127.0.0.1",
            "port": 4000,
            "startedAt": "2026-01-01T00:00:00.000Z",
        }
        content.update(overrides)
        path = self.directory / name
        path.write_text(json.dumps(content), encoding="utf-8")
        return path

    def test_filters_by_role_pid_and_embedded_index(self) -> None:
        pid = os.getpid()
        self.write(f"client-{pid}.json")
        self.write(f"client-{pid}-1.json", embeddedIndex=1, port=4001)
        self.write(f"client-{pid}-2.json", embeddedIndex=2, port=4002)
        self.write(f"server-{pid}.json", appRole="Server", port=4003)

        self.assertEqual(len(agent_client.discover_endpoints(self.directory)), 4)
        self.assertEqual([item.port for item in agent_client.discover_endpoints(self.directory, role="server")], [4003])
        self.assertEqual([item.port for item in agent_client.discover_endpoints(self.directory, embedded_index=2)], [4002])
        self.assertEqual(
            sorted(item.port for item in agent_client.discover_endpoints(self.directory, role="client", embedded_index=0)), [4000]
        )
        self.assertEqual(agent_client.discover_endpoints(self.directory, pid=pid + 1), [])

    def test_stale_files_and_broken_files_are_skipped(self) -> None:
        process = subprocess.Popen([sys.executable, "-c", "pass"])
        process.wait(timeout=30)
        dead = process.pid
        self.write(f"client-{dead}.json", pid=dead)
        self.write("client-77.json", pid=78)
        (self.directory / "client-79.json").write_text("{", encoding="utf-8")
        self.write("client-80.json", pid=80, protocolVersion="other")
        self.write("notes.json")

        endpoints, problems = agent_client.scan_endpoints(self.directory)

        self.assertEqual([item.pid for item in endpoints], [dead])
        self.assertEqual(len(problems), 3)
        self.assertEqual(agent_client.discover_endpoints(self.directory), [])
        self.assertEqual([item.pid for item in agent_client.discover_endpoints(self.directory, include_stale=True)], [dead])
        self.assertTrue(agent_client.is_process_running(os.getpid()))
        self.assertFalse(agent_client.is_process_running(dead))

    def test_endpoint_files_never_carry_tokens(self) -> None:
        info = agent_client.read_endpoint_file(self.write(f"client-{os.getpid()}.json"))

        self.assertNotIn("token", json.dumps(info.public()).lower().replace("tokenrequired", ""))


class SampleHostTests(unittest.TestCase):
    def fixture(self, **options: object) -> _HostFixture:
        fixture = _HostFixture(**options)
        self.addCleanup(fixture.close)
        return fixture

    def test_methods_before_initialize_and_wrong_versions_are_rejected(self) -> None:
        fixture = self.fixture()
        responses = fixture.raw(
            b'{"jsonrpc":"2.0","id":1,"method":"ping"}\n',
            b'{"jsonrpc":"2.0","id":2,"method":"initialize","params":{"protocolVersion":"fonline-agent/0"}}\n',
            b'{"jsonrpc":"2.0","id":3,"method":"initialize","params":{"protocolVersion":"fonline-agent/1"}}\n',
            b'{"jsonrpc":"2.0","id":"x","method":"nope"}\n',
            b'{"jsonrpc":"2.0","id":{"a":1},"method":"ping"}\n',
            b'[1]\n',
            b'{bad\n',
        )

        self.assertEqual(responses[0]["error"], {"code": -32001, "message": "Not initialized"})
        self.assertEqual(responses[1]["error"]["message"], "Unsupported protocol version, expected fonline-agent/1")
        self.assertEqual(responses[2]["result"]["tokenLabel"], "loopback")
        self.assertEqual(responses[3], {"jsonrpc": "2.0", "id": "x", "error": {"code": -32601, "message": "Method not found"}})
        self.assertEqual(responses[4]["id"], None)
        self.assertEqual(responses[5]["error"]["code"], -32600)
        self.assertEqual(responses[6]["error"]["code"], -32700)

    def test_tokens_grant_their_scopes_and_requested_scopes_narrow_them(self) -> None:
        tokens = (agent_sample.parse_token("viewer:observe:view-secret"), agent_sample.parse_token("ops:observe,operate:ops:secret"))
        fixture = self.fixture(tokens=tokens)

        with self.assertRaises(agent_client.AuthorizationError):
            fixture.client().connect()

        with fixture.client(token="view-secret") as viewer:
            self.assertEqual((viewer.token_label, viewer.granted_scopes), ("viewer", ("observe",)))
            self.assertTrue(viewer.app["tokenRequired"])

        with fixture.client(token="ops:secret", scopes=["operate"]) as operator:
            self.assertEqual(operator.granted_scopes, ("operate",))
            self.assertEqual([tool["name"] for tool in operator.list_tools()], ["sample.reset"])

        self.assertEqual(agent_sample.parse_token("a:observe:x:y").secret, "x:y")

        with self.assertRaisesRegex(ValueError, "label:scope"):
            agent_sample.parse_token("missing-secret:observe")

    def test_call_validation_matches_the_host_messages(self) -> None:
        fixture = self.fixture()

        with fixture.client() as client:
            cases = (
                ({"name": ""}, -32602, "Missing tool name"),
                ({"name": "sample.echo", "arguments": []}, -32602, "Arguments must be an object"),
                ({"name": "sample.echo", "arguments": {"text": "a"}, "actor": "me"}, -32602, "Actor must be a small object"),
                ({"name": "sample.echo", "arguments": {"text": "a"}, "reason": "x" * 1025}, -32602, "Reason must be a short string"),
                ({"name": "sample.echo", "arguments": {"text": "a"}, "waitMs": "1"}, -32602, "Invalid waitMs"),
                ({"name": "sample.none"}, -32004, "Tool not found: sample.none"),
                ({"name": "sample.reset"}, -32602, "Operate tools require a reason"),
                ({"name": "sample.echo", "arguments": {"text": "a"}, "dryRun": True}, -32602, "Tool sample.echo does not support dryRun"),
                ({"name": "sample.echo", "arguments": {}}, -32602, "arguments.text is required"),
                ({"name": "sample.echo", "arguments": {"text": 1}}, -32602, 'arguments.text must be of type "string"'),
                ({"name": "sample.echo", "arguments": {"text": "a", "b": 1}}, -32602, "arguments.b is not an allowed property"),
                ({"name": "sample.move", "arguments": {"x": 5000, "y": 0}}, -32602, "arguments.x must be at most 1000"),
            )

            for params, code, message in cases:
                with self.subTest(message=message), self.assertRaises(agent_client.RemoteError) as raised:
                    client.request("tools/call", params)

                self.assertEqual((raised.exception.code, raised.exception.message), (code, message))

    def test_operations_report_progress_cancellation_and_queue_limits(self) -> None:
        fixture = self.fixture(max_queued_operations=1)

        with fixture.client() as client:
            running = client.call_tool("sample.count", {"to": 100, "delayMs": 20}, wait_ms=100)
            queued = client.call_tool("sample.count", {"to": 1}, wait_ms=0)

            with self.assertRaises(agent_client.RemoteError) as raised:
                client.call_tool("sample.count", {"to": 1}, wait_ms=0)

            self.assertEqual((raised.exception.code, raised.exception.message), (-32002, "Operation queue full"))
            self.assertEqual(queued["status"], "queued")
            self.assertEqual(client.cancel_operation(queued["operationId"])["status"], "cancelled")
            self.assertEqual(client.get_operation(queued["operationId"])["error"], "Cancelled before start")

            self.assertEqual(running["status"], "running")
            self.assertGreater(client.get_operation(running["operationId"], wait_ms=100)["progress"], 0)
            self.assertTrue(client.cancel_operation(running["operationId"])["cancelRequested"])
            finished = client.wait_operation(running["operationId"], timeout=10)

            self.assertEqual(finished["status"], "failed")
            self.assertNotIn("result", finished)

            with self.assertRaises(agent_client.RemoteError) as missing:
                client.get_operation(999)

            self.assertEqual(missing.exception.code, -32004)

            events = client.read_events(0, topics=["operation"])
            self.assertIn("operation.progress", {event["topic"] for event in events["events"]})
            self.assertEqual(events["events"][-1]["data"]["status"], "failed")

    def test_running_operations_have_a_limit_apart_from_the_queue(self) -> None:
        fixture = self.fixture(max_running_operations=1)

        with fixture.client() as client:
            running = client.call_tool("sample.count", {"to": 100, "delayMs": 20}, wait_ms=100)

            with self.assertRaises(agent_client.RemoteError) as raised:
                client.call_tool("sample.count", {"to": 1}, wait_ms=0)

            self.assertEqual((raised.exception.code, raised.exception.message), (-32002, "Too many running operations"))

            # An immediate tool stays callable, so the state of the host can still be read
            self.assertEqual(client.call_tool("sample.echo", {"text": "a"})["status"], "completed")
            self.assertEqual(client.status()["runningOperations"], 1)
            client.cancel_operation(running["operationId"])
            client.wait_operation(running["operationId"], timeout=10)

    def test_status_reports_the_limits_of_the_native_host(self) -> None:
        native = dict(re.findall(r"int32_t (Max\w+) \{(\d+)\};", AGENT_HOST_HEADER.read_text(encoding="utf-8")))

        with self.fixture().client() as client:
            status = client.status()

        for name in ("MaxConnections", "MaxQueuedOperations", "MaxRunningOperations", "MaxEvents"):
            self.assertEqual(status[name[0].lower() + name[1:]], int(native[name]), name)

    def test_events_filter_topics_long_poll_and_hide_audit_from_observers(self) -> None:
        fixture = self.fixture(max_events=8)

        with fixture.client() as client:
            client.call_tool("sample.reset", reason="test")
            audit = client.read_events(0, topics=["app.audit"])["events"]

            self.assertEqual([event["data"]["type"] for event in audit], ["call", "result"])
            self.assertEqual(audit[0]["data"]["reason"], "test")

            latest = client.read_events(0)["latestSeq"]
            started = time.monotonic()
            self.assertEqual(client.read_events(latest, wait_ms=200)["events"], [])
            self.assertGreaterEqual(time.monotonic() - started, 0.15)

            for value in range(10):
                client.call_tool("sample.move", {"x": value, "y": 0})

            page = client.read_events(0, limit=2, topics=["sample"])
            self.assertEqual(len(page["events"]), 2)
            self.assertGreater(page["oldestSeq"], 1)

            with self.assertRaises(agent_client.RemoteError) as raised:
                client.read_events(0, topics=["bad topic"])

            self.assertEqual(raised.exception.message, "Invalid topics")

        with fixture.client(scopes=["observe", "control"]) as observer:
            self.assertEqual(observer.read_events(0, topics=["app.audit"])["events"], [])

    def test_connection_and_line_limits_close_the_connection(self) -> None:
        fixture = self.fixture(max_connections=1)

        with fixture.client():
            with self.assertRaises(agent_client.RemoteError) as raised:
                fixture.client().connect()

            self.assertEqual((raised.exception.code, raised.exception.message), (-32002, "Too many agent connections"))

        # One byte over the limit is still read whole. A longer line leaves unread bytes, and the close then resets the
        # connection, which can break the send or lose the answer. A second host answers: the first one frees its only place
        # some time after the client has gone
        oversized = self.fixture().raw(b"{" + b" " * (agent_client.MAX_LINE_BYTES - 1) + b"}\n")[0]
        self.assertEqual(oversized, {"jsonrpc": "2.0", "id": None, "error": {"code": -32600, "message": "Request too large"}})

    def test_endpoint_file_describes_the_host_and_is_removed_on_stop(self) -> None:
        fixture = _HostFixture(embedded_index=2)

        try:
            endpoint = agent_client.discover_endpoints(fixture.directory, embedded_index=2)[0]
            self.assertEqual((endpoint.port, endpoint.embedded_index, endpoint.app_role), (fixture.host.port, 2, "Sample"))
            self.assertEqual(endpoint.path.name if endpoint.path else "", f"sample-{os.getpid()}-2.json")
        finally:
            fixture.close()

        self.assertFalse(any(fixture.directory.glob("*.json")) if fixture.directory.exists() else False)

    def test_cli_drives_a_host_through_its_endpoint_directory(self) -> None:
        fixture = self.fixture()
        command = [sys.executable, str(ENGINE_ROOT / "BuildTools/agent_client.py"), "--endpoint-dir", str(fixture.directory)]

        listed = subprocess.run([*command, "tools", "--group", "sample"], capture_output=True, text=True, timeout=60, check=False)
        called = subprocess.run(
            [*command, "call", "sample.echo", "--arguments", '{"text":"cli"}'], capture_output=True, text=True, timeout=60, check=False
        )
        failed = subprocess.run([*command, "call", "sample.fail"], capture_output=True, text=True, timeout=60, check=False)

        self.assertEqual(listed.returncode, 0, listed.stderr)
        self.assertEqual([tool["name"] for tool in json.loads(listed.stdout)["tools"]][:2], ["sample.echo", "sample.move"])
        self.assertEqual(json.loads(called.stdout)["result"], {"text": "cli"})
        self.assertEqual(failed.returncode, agent_client.EXIT_OPERATION_FAILED)
        self.assertEqual(json.loads(failed.stdout)["error"], "sample failure")


class ProtocolContractTests(unittest.TestCase):
    def test_constants_match_the_engine_host(self) -> None:
        source = AGENT_HOST_SOURCE.read_text(encoding="utf-8")
        header = AGENT_HOST_SOURCE.with_suffix(".h").read_text(encoding="utf-8")

        def constant(name: str, text: str) -> str:
            match = re.search(rf"\b{name}\s*\{{([^}}]+)\}}", text)
            self.assertIsNotNone(match, name)
            assert match is not None
            return match.group(1).strip()

        self.assertEqual(constant("PROTOCOL_VERSION", header), f'"{agent_client.PROTOCOL_VERSION}"')
        self.assertEqual(eval(constant("MAX_LINE_BYTES", header)), agent_client.MAX_LINE_BYTES)  # noqa: S307 - integer literal arithmetic
        self.assertEqual(int(constant("AGENT_MAX_WAIT_MS", source)), agent_client.MAX_WAIT_MS)
        self.assertEqual(int(constant("AGENT_DEFAULT_EVENT_LIMIT", source)), agent_client.DEFAULT_EVENT_LIMIT)
        self.assertEqual(int(constant("AGENT_MAX_EVENT_LIMIT", source)), agent_client.MAX_EVENT_LIMIT)
        self.assertIn("std::chrono::seconds(10)", constant("AGENT_DEFAULT_CALL_WAIT", source) + ")")

        for key, code in agent_client.ERROR_CODES.items():
            with self.subTest(error=key):
                self.assertEqual(int(constant(f"AGENT_ERROR_{key.upper()}", source)), code)

        for method in agent_client.METHODS:
            with self.subTest(method=method):
                self.assertIn(f'method == "{method}"', source)

    def test_scopes_and_settings_match_the_engine(self) -> None:
        settings = SETTINGS_SOURCE.read_text(encoding="utf-8")

        self.assertIn('SETTING(vector<string>, Agent, Scopes, "observe", "control", "develop", "operate")', settings)
        self.assertEqual(agent_client.SCOPES, ("observe", "control", "develop", "operate"))

        for name in ("Enabled", "Host", "Port", "EndpointDir", "Tokens", "Scopes", "EmbeddedIndex"):
            with self.subTest(setting=name):
                self.assertRegex(settings, rf"SETTING\([^,]+, Agent, {name}\b")

    def test_end_to_end_smoke_through_client_and_gateway(self) -> None:
        report = run_smoke.run_smoke(timeout=10.0)

        self.assertTrue(report["ok"])
        self.assertEqual(report["checkCount"], 14)
        self.assertIn("progress-and-cancel", report["checks"])
        self.assertIn("gateway-operation-wait", report["checks"])


if __name__ == "__main__":
    unittest.main()
