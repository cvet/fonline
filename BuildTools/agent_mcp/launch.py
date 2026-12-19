"""Launch profiles and the orchestrator that starts, tracks and stops owned FOnline processes and commands.

A launched application gets the Engine agent settings: Agent.Enabled, an ephemeral Agent.Port and a
per-launch Agent.EndpointDir. The gateway registers every endpoint file that appears in that directory,
so embedded clients and fixed ports need no port arithmetic on this side. Project commands run under the
same process owners with their output captured to a file.
"""

from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import tempfile
import threading
import time
from dataclasses import dataclass, field
from pathlib import Path, PurePosixPath, PureWindowsPath
from typing import Any

import foconfig
from agent_client import DEFAULT_HOST, scan_endpoints
from agent_mcp import process_owner
from agent_mcp.control import CallCancelled
from agent_mcp.registry import InvalidArguments, ToolRegistry
from agent_mcp.session import Endpoint, Session, clamp, endpoint_id_for


PROFILE_SCHEMA_VERSION = 1
ENDPOINT_MODES = ("none", "app", "embedded-clients", "app-and-embedded-clients")
SETTING_NAME_PATTERN = re.compile(r"^[A-Za-z][A-Za-z0-9_]*(\.[A-Za-z][A-Za-z0-9_]*)+$")
ENV_NAME_PATTERN = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
ROLE_NAME_PATTERN = re.compile(r"^[a-z][a-z0-9_]*$")
AGENT_ENABLED_SETTING = "Agent.Enabled"
AGENT_HOST_SETTING = "Agent.Host"
AGENT_PORT_SETTING = "Agent.Port"
AGENT_ENDPOINT_DIR_SETTING = "Agent.EndpointDir"
AGENT_TOKENS_SETTING = "Agent.Tokens"
AGENT_TOKEN_LABEL = "agent-mcp"
NON_INTERACTIVE_SETTING = "Common.NonInteractive"
FATAL_ON_REPORTED_ERROR_SETTING = "Common.FatalOnReportedError"
EMBEDDED_CLIENTS_SETTING = "Server.AutoStartClientOnServer"
WRITABLE_ROOT_SETTING = "Common.UserWritablePath"
# Beside an executable, this marker makes the Engine keep its log in a per-user directory
INSTALLED_MARKER_NAME = "INSTALLED"
GATEWAY_OWNED_SETTINGS = (AGENT_TOKENS_SETTING, AGENT_ENDPOINT_DIR_SETTING, "Agent.EmbeddedIndex")
DEFAULT_SEARCH_DIRS = ("Binaries", "Build", "Workspace")
EXIT_STOP_TIMEOUT_MS = 3000
LOG_TAIL_MAX_LINES = 2000
LOG_TAIL_MAX_BYTES = 1024 * 1024
DEFAULT_FINAL_LOG_LINES = 50
FINAL_LOG_MAX_BYTES = 256 * 1024
DEFAULT_COMMAND_TIMEOUT_MS = 600000
MAX_COMMAND_TIMEOUT_MS = 24 * 60 * 60 * 1000
DEFAULT_COMMAND_OUTPUT_BYTES = 64 * 1024
COMMAND_POLL_SECONDS = 0.05
# A Python child writes redirected stdout in the locale code page unless told otherwise, and the captured file is
# read as UTF-8; UTF-8 mode also keeps its own children's pipes on the same encoding
COMMAND_UTF8_ENVIRONMENT = {"PYTHONUTF8": "1", "PYTHONIOENCODING": "utf-8"}

# Standard generated application targets named <FO_DEV_NAME>_<suffix>; a build whose FO_AGENT_INTERFACE_ROLES
# leaves out Server publishes only embedded clients, so its profile sets the server roles to embedded-clients
STANDARD_ROLES: dict[str, dict[str, Any]] = {
    "server": {"target": "Server", "endpoints": "app-and-embedded-clients"},
    "server_headless": {"target": "ServerHeadless", "endpoints": "app-and-embedded-clients"},
    "client": {"target": "Client", "endpoints": "app"},
    "client_headless": {"target": "ClientHeadless", "endpoints": "app"},
    "mapper": {"target": "Mapper", "endpoints": "app"},
    "animation_viewer": {"target": "AnimationViewer", "endpoints": "app"},
    "particle_viewer": {"target": "ParticleViewer", "endpoints": "app"},
    "geometry_viewer": {"target": "GeometryViewer", "endpoints": "app"},
    "baker": {"target": "Baker", "endpoints": "app"},
}


class LaunchProfileError(ValueError):
    pass


@dataclass(frozen=True)
class RoleSpec:
    name: str
    binary: str
    endpoints: str
    default_client_count: int
    settings: dict[str, Any]


@dataclass(frozen=True)
class LaunchProfile:
    config: str | None
    roles: dict[str, RoleSpec]
    default_role: str
    default_sub_configs: tuple[str, ...]
    search_dirs: tuple[str, ...]
    binary_env_template: str | None
    non_interactive: bool


def parse_launch_profile(raw: Any) -> LaunchProfile:
    if not isinstance(raw, dict):
        raise LaunchProfileError("launch profile must be a JSON object")

    known = {
        "schemaVersion", "config", "devName", "roles", "defaultRole", "defaultSubConfigs",
        "binarySearchDirs", "binaryEnvTemplate", "nonInteractive",
    }
    _reject_unknown(raw, known, "launch profile")

    if raw.get("schemaVersion") != PROFILE_SCHEMA_VERSION:
        raise LaunchProfileError(f"launch profile schemaVersion must be {PROFILE_SCHEMA_VERSION}")

    config = _optional_string(raw, "config", "launch profile")
    dev_name = _optional_string(raw, "devName", "launch profile")
    roles_raw = raw.get("roles")

    if roles_raw is None:
        if dev_name is None:
            raise LaunchProfileError("launch profile needs devName or an explicit roles object")
        roles_raw = {name: dict(spec) for name, spec in STANDARD_ROLES.items()}

    if not isinstance(roles_raw, dict) or not roles_raw:
        raise LaunchProfileError("launch profile roles must be a non-empty object")

    roles: dict[str, RoleSpec] = {}

    for name, spec in roles_raw.items():
        roles[name] = _parse_role(name, spec, dev_name)

    default_role = raw.get("defaultRole", next(iter(roles)))

    if default_role not in roles:
        raise LaunchProfileError(f"launch profile defaultRole {default_role!r} is not a declared role")

    sub_configs = _string_list(raw.get("defaultSubConfigs", []), "launch profile defaultSubConfigs")
    search_dirs = _string_list(raw.get("binarySearchDirs", list(DEFAULT_SEARCH_DIRS)), "launch profile binarySearchDirs")

    for directory in search_dirs:
        _require_relative(directory, "launch profile binarySearchDirs entry")

    template = _optional_string(raw, "binaryEnvTemplate", "launch profile")

    if template is not None and not ENV_NAME_PATTERN.fullmatch(template.replace("{ROLE}", "ROLE")):
        raise LaunchProfileError("launch profile binaryEnvTemplate must be an environment variable name with an optional {ROLE}")

    non_interactive = raw.get("nonInteractive", True)

    if not isinstance(non_interactive, bool):
        raise LaunchProfileError("launch profile nonInteractive must be a boolean")

    return LaunchProfile(
        config=config,
        roles=roles,
        default_role=default_role,
        default_sub_configs=tuple(sub_configs),
        search_dirs=tuple(search_dirs),
        binary_env_template=template,
        non_interactive=non_interactive,
    )


def load_launch_profile(path: Path) -> LaunchProfile:
    try:
        raw = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exception:
        raise LaunchProfileError(f"cannot read launch profile {path}: {exception}") from exception

    return parse_launch_profile(raw)


def _parse_role(name: Any, spec: Any, dev_name: str | None) -> RoleSpec:
    if not isinstance(name, str) or not ROLE_NAME_PATTERN.fullmatch(name):
        raise LaunchProfileError(f"launch role name must match {ROLE_NAME_PATTERN.pattern}: {name!r}")
    if not isinstance(spec, dict):
        raise LaunchProfileError(f"launch role {name} must be an object")

    label = f"launch role {name}"
    _reject_unknown(spec, {"binary", "target", "endpoints", "defaultClientCount", "settings"}, label)
    binary = _optional_string(spec, "binary", label)
    target = _optional_string(spec, "target", label)

    if (binary is None) == (target is None):
        raise LaunchProfileError(f"{label} needs exactly one of binary or target")

    if target is not None:
        if dev_name is None:
            raise LaunchProfileError(f"{label} uses target and therefore needs the profile devName")
        binary = f"{dev_name}_{target}"

    assert binary is not None

    if PurePosixPath(binary).name != binary or PureWindowsPath(binary).name != binary:
        raise LaunchProfileError(f"{label} binary must be a file name without directories")

    endpoints = spec.get("endpoints", "none")

    if endpoints not in ENDPOINT_MODES:
        raise LaunchProfileError(f"{label} endpoints must be one of {', '.join(ENDPOINT_MODES)}")

    client_count = spec.get("defaultClientCount", 0)

    if isinstance(client_count, bool) or not isinstance(client_count, int) or client_count < 0:
        raise LaunchProfileError(f"{label} defaultClientCount must be a non-negative integer")

    settings = spec.get("settings", {})

    if not isinstance(settings, dict):
        raise LaunchProfileError(f"{label} settings must be an object")

    for key, value in settings.items():
        _check_setting(key, value, label)

    return RoleSpec(name, binary, endpoints, client_count, dict(settings))


def _reject_unknown(raw: dict[str, Any], known: set[str], label: str) -> None:
    unknown = sorted(set(raw) - known)

    if unknown:
        raise LaunchProfileError(f"{label} has unknown keys: {', '.join(unknown)}")


def _optional_string(raw: dict[str, Any], key: str, label: str) -> str | None:
    value = raw.get(key)

    if value is None:
        return None
    if not isinstance(value, str) or not value:
        raise LaunchProfileError(f"{label} {key} must be a non-empty string")

    return value


def _string_list(value: Any, label: str) -> list[str]:
    if not isinstance(value, list) or any(not isinstance(item, str) or not item for item in value):
        raise LaunchProfileError(f"{label} must be an array of non-empty strings")

    return list(value)


def _require_relative(value: str, label: str) -> None:
    path = PurePosixPath(value.replace("\\", "/"))

    if path.is_absolute() or PureWindowsPath(value).is_absolute() or ".." in path.parts:
        raise LaunchProfileError(f"{label} must be a project-relative path without '..': {value!r}")


def _check_setting(key: Any, value: Any, label: str) -> None:
    if not isinstance(key, str) or not SETTING_NAME_PATTERN.fullmatch(key):
        raise LaunchProfileError(f"{label} setting name must be Group.Name: {key!r}")
    if key in GATEWAY_OWNED_SETTINGS:
        raise LaunchProfileError(f"{label} must not set {key}; the gateway owns it")
    if isinstance(value, (dict, list)) or value is None:
        raise LaunchProfileError(f"{label} setting {key} must be a string, number or boolean")


def format_setting_value(value: Any) -> str:
    if isinstance(value, bool):
        return "True" if value else "False"

    text = str(value)

    # An option-like value keeps its value slot; the engine trims the leading space
    return " " + text if text.startswith("-") else text


def expected_endpoints(mode: str, client_count: int) -> list[int | None]:
    """Embedded indexes of the hosts a launch must publish; None stands for the application itself."""
    expected: list[int | None] = []

    if mode in ("app", "app-and-embedded-clients"):
        expected.append(None)

    if mode in ("embedded-clients", "app-and-embedded-clients"):
        expected.extend(range(1, client_count + 1))

    return expected


def select_launched_endpoint(endpoints: list[Endpoint], role: Any) -> Endpoint:
    """The first launched endpoint of the requested application role, else the first launched endpoint."""
    if role is not None:
        for endpoint in endpoints:
            if endpoint.role == str(role).lower():
                return endpoint

    return endpoints[0]


@dataclass
class ManagedProcess:
    process_id: int
    role: str
    binary: Path
    command: list[str]
    cwd: Path
    process: Any
    started_at: float
    endpoint_dir: Path | None
    expected: list[int | None]
    endpoints: list[Endpoint] = field(default_factory=list)
    # Captured stdout and stderr of a command; launched applications write their own log instead
    output: Path | None = None

    def public(self) -> dict[str, Any]:
        return_code = self.process.poll()
        result = {
            "processId": self.process_id,
            "osPid": self.process.pid,
            "role": self.role,
            "running": return_code is None,
            "returnCode": return_code,
            "startedAt": self.started_at,
            "cwd": str(self.cwd),
            "command": list(self.command),
            "endpointDir": None if self.endpoint_dir is None else str(self.endpoint_dir),
            "expectedEndpoints": len(self.expected),
            "endpoints": [endpoint.public() for endpoint in self.endpoints],
        }

        if self.output is not None:
            result["outputPath"] = str(self.output)

        return result


class Orchestrator:
    """Starts processes under independent owners and stops only the trees it started.

    The process table is guarded by a lock: gateway exit cleanup may stop trees while a request runs.
    """

    def __init__(
        self,
        project_root: Path,
        session: Session,
        profile: LaunchProfile | None,
        registry: ToolRegistry,
        *,
        token_env: str,
        endpoint_root: Path | None = None,
        keep_processes_on_exit: bool = False,
    ) -> None:
        self.project_root = project_root.resolve()
        self.session = session
        self.profile = profile
        self.registry = registry
        self.token_env = token_env
        self.keep_processes_on_exit = keep_processes_on_exit
        self.processes: dict[int, ManagedProcess] = {}
        self._endpoint_root = None if endpoint_root is None else endpoint_root.resolve()
        self._owns_endpoint_root = False
        self._output_root: Path | None = None
        self._next_process_id = 1
        self._lock = threading.RLock()

    def require_profile(self) -> LaunchProfile:
        if self.profile is None:
            raise InvalidArguments("launching needs a launch profile: pass --launch-profile or set one in the project module")

        return self.profile

    def endpoint_root(self) -> Path:
        with self._lock:
            if self._endpoint_root is None:
                self._endpoint_root = Path(tempfile.mkdtemp(prefix="agent_mcp_endpoints_")).resolve()
                self._owns_endpoint_root = True

            return self._endpoint_root

    def output_root(self) -> Path:
        """Gateway-owned directory of command output files; removed when the gateway exits."""
        with self._lock:
            if self._output_root is None:
                self._output_root = Path(tempfile.mkdtemp(prefix="agent_mcp_output_")).resolve()

            return self._output_root

    def launch(self, arguments: dict[str, Any], stop: threading.Event | None = None) -> dict[str, Any]:
        """Launch a role or recipe; a set stop event ends the endpoint wait, stops the tree and raises CallCancelled."""
        profile = self.require_profile()
        arguments = self.apply_recipe(arguments)
        role_name = str(arguments.get("role", profile.default_role))
        role = profile.roles.get(role_name)

        if role is None:
            raise InvalidArguments(f"role must be one of: {', '.join(profile.roles)}")

        binary = self.resolve_binary(profile, role, arguments.get("binaryPath"))
        cwd = self.resolve_inside_root(arguments.get("workingDirectory"), "workingDirectory") if arguments.get("workingDirectory") else self.project_root
        process_id = self._reserve_process_id()
        settings, expected, endpoint_dir = self.launch_settings(profile, role, arguments, process_id)
        command = [str(binary)]

        if profile.config is not None:
            command.extend(["-ApplyConfig", str(self.project_root / profile.config)])

        for sub_config in list(profile.default_sub_configs) + _argument_strings(arguments, "subConfigs"):
            command.extend(["-ApplySubConfig", sub_config])

        for key, value in settings.items():
            command.extend([f"--{key}", format_setting_value(value)])

        if endpoint_dir is not None:
            # A reused directory would hand this launch the endpoint files of an earlier one
            shutil.rmtree(endpoint_dir, ignore_errors=True)
            endpoint_dir.mkdir(parents=True)

        process = process_owner.spawn_managed_process(command, str(cwd), self.keep_processes_on_exit, dict(os.environ))
        managed = self._register(ManagedProcess(process_id, role.name, binary, command, cwd, process, time.time(), endpoint_dir, expected))
        wait_result: dict[str, Any] | None = None

        if expected and bool(arguments.get("waitForEndpoints", True)):
            wait_result = self.wait_for_endpoints(
                managed, int(arguments.get("timeoutMs", 30000)), int(arguments.get("probeIntervalMs", 250)), stop
            )

        if stop is not None and stop.is_set():
            # The client never learns this processId, so the tree must not outlive the cancelled request
            self.stop(process_id, False, EXIT_STOP_TIMEOUT_MS, log_lines=0)
            raise CallCancelled("launch cancelled")

        selected: dict[str, Any] | None = None

        if managed.endpoints and bool(arguments.get("selectFirstEndpoint", True)):
            selected = self.session.select(select_launched_endpoint(managed.endpoints, arguments.get("selectEndpoint"))).public()

        return {**managed.public(), "binary": binary_build_stamp(binary), "selectedEndpoint": selected, "wait": wait_result}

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
        stop: threading.Event | None = None,
    ) -> dict[str, Any]:
        """Run a command under an independent owner with stdout and stderr captured to one UTF-8 file.

        Python children write UTF-8 through COMMAND_UTF8_ENVIRONMENT unless env sets those variables; other programs
        must write UTF-8 themselves. A foreground run waits for exit, timeout_ms (default 600000; the tree is killed
        and timedOut set) or a set stop event (the tree is killed and cancelled set), then forgets the process and
        returns returnCode and the output tail. A background run stays in the process table for processes, logs and
        stop_process.
        """
        if isinstance(command, (str, bytes)) or not command or any(not isinstance(part, str) or not part for part in command):
            raise InvalidArguments("command must be a non-empty list of non-empty strings")
        if env is not None and any(not isinstance(key, str) or not ENV_NAME_PATTERN.fullmatch(key) or not isinstance(value, str) for key, value in env.items()):
            raise InvalidArguments("env must map environment variable names to strings")
        if not isinstance(label, str) or not ROLE_NAME_PATTERN.fullmatch(label):
            raise InvalidArguments(f"command label must match {ROLE_NAME_PATTERN.pattern}")

        timeout = clamp(DEFAULT_COMMAND_TIMEOUT_MS if timeout_ms is None else timeout_ms, 0, MAX_COMMAND_TIMEOUT_MS) / 1000.0
        output_bytes = clamp(DEFAULT_COMMAND_OUTPUT_BYTES if max_output_bytes is None else max_output_bytes, 1024, LOG_TAIL_MAX_BYTES)
        work_dir = self.project_root if cwd is None else self.resolve_inside_root(str(cwd), "cwd")
        process_id = self._reserve_process_id()

        if output is None:
            output_path = self.output_root() / f"g{os.getpid()}-p{process_id}-{label}.log"
        else:
            output_path = self.resolve_inside_root(str(output), "output")

        output_path.parent.mkdir(parents=True, exist_ok=True)
        output_path.write_bytes(b"")
        environment = {**os.environ, **COMMAND_UTF8_ENVIRONMENT, **(env or {})}
        process = process_owner.spawn_managed_process(list(command), str(work_dir), self.keep_processes_on_exit, environment, output=str(output_path))
        started = time.monotonic()
        managed = self._register(ManagedProcess(process_id, label, Path(command[0]), list(command), work_dir, process, time.time(), None, [], output=output_path))

        if background:
            return {**managed.public(), "background": True}

        timed_out = False
        cancelled = False

        while process.poll() is None:
            if stop is not None and stop.is_set():
                cancelled = True
            elif time.monotonic() - started >= timeout:
                timed_out = True

            if timed_out or cancelled:
                process.kill()
                process.wait(timeout=EXIT_STOP_TIMEOUT_MS / 1000.0)
                break

            if stop is not None:
                stop.wait(COMMAND_POLL_SECONDS)
            else:
                time.sleep(COMMAND_POLL_SECONDS)

        self._unregister(process_id)
        text, truncated = read_tail(output_path, output_bytes, LOG_TAIL_MAX_LINES)
        return {
            "processId": process_id,
            "command": list(command),
            "cwd": str(work_dir),
            "returnCode": process.poll(),
            "timedOut": timed_out,
            "cancelled": cancelled,
            "durationMs": int((time.monotonic() - started) * 1000),
            "outputPath": str(output_path),
            "output": text,
            "outputTruncated": truncated,
        }

    def _reserve_process_id(self) -> int:
        with self._lock:
            process_id = self._next_process_id
            self._next_process_id += 1
            return process_id

    def _register(self, managed: ManagedProcess) -> ManagedProcess:
        try:
            with self._lock:
                self.processes[managed.process_id] = managed
        except BaseException:
            # The tree already belongs to an owner; registration failure must not leave it running
            managed.process.kill()
            managed.process.wait(timeout=EXIT_STOP_TIMEOUT_MS / 1000.0)
            raise

        return managed

    def _unregister(self, process_id: int) -> ManagedProcess | None:
        with self._lock:
            return self.processes.pop(process_id, None)

    def apply_recipe(self, arguments: dict[str, Any]) -> dict[str, Any]:
        name = arguments.get("recipe")

        if name is None:
            return arguments

        recipe = self.registry.launch_recipe(str(name))

        if recipe is None:
            known = ", ".join(item.name for item in self.registry.launch_recipes()) or "none"
            raise InvalidArguments(f"unknown launch recipe {name!r}; known: {known}")

        merged = {**recipe.arguments, **{key: value for key, value in arguments.items() if key != "recipe"}}

        if "settings" in recipe.arguments and "settings" in arguments:
            merged["settings"] = {**recipe.arguments["settings"], **arguments["settings"]}

        # Sub-configs of the call apply after the recipe's own, so a later one overrides an earlier one
        if "subConfigs" in recipe.arguments and "subConfigs" in arguments:
            merged["subConfigs"] = list(dict.fromkeys([*recipe.arguments["subConfigs"], *arguments["subConfigs"]]))

        return merged

    def launch_settings(
        self, profile: LaunchProfile, role: RoleSpec, arguments: dict[str, Any], process_id: int
    ) -> tuple[dict[str, Any], list[int | None], Path | None]:
        overrides = arguments.get("settings") or {}

        if not isinstance(overrides, dict):
            raise InvalidArguments("settings must be an object")

        for key, value in overrides.items():
            try:
                _check_setting(key, value, "launch")
            except LaunchProfileError as exception:
                raise InvalidArguments(str(exception)) from exception

        settings: dict[str, Any] = dict(role.settings)
        client_count = arguments.get("clientCount", role.default_client_count)

        if isinstance(client_count, bool) or not isinstance(client_count, int) or client_count < 0:
            raise InvalidArguments("clientCount must be a non-negative integer")

        if role.endpoints in ("embedded-clients", "app-and-embedded-clients"):
            settings[EMBEDDED_CLIENTS_SETTING] = client_count

        expected = expected_endpoints(role.endpoints, client_count) if bool(arguments.get("agent", True)) else []
        endpoint_dir: Path | None = None

        if expected:
            host = str(arguments.get("agentHost", DEFAULT_HOST))
            self.session.check_host(host)
            # The gateway pid keeps launches of gateways that share one --endpoint-root apart
            endpoint_dir = self.endpoint_root() / f"g{os.getpid()}-p{process_id}"
            settings[AGENT_ENABLED_SETTING] = True
            settings[AGENT_HOST_SETTING] = host
            settings[AGENT_PORT_SETTING] = 0
            settings[AGENT_ENDPOINT_DIR_SETTING] = str(endpoint_dir)

            if self.session.token:
                # A target-time directive: the secret itself never appears on a command line
                settings[AGENT_TOKENS_SETTING] = f"{AGENT_TOKEN_LABEL}:all:$TARGET_ENV{{{self.token_env}}}"

            if profile.non_interactive:
                settings[NON_INTERACTIVE_SETTING] = True
                settings[FATAL_ON_REPORTED_ERROR_SETTING] = True

        settings.update(overrides)
        return settings, expected, endpoint_dir

    def resolve_binary(self, profile: LaunchProfile, role: RoleSpec, requested: Any) -> Path:
        if requested:
            path = self.resolve_inside_root(requested, "binaryPath")

            if not path.is_file():
                raise InvalidArguments(f"binaryPath does not name a file: {path}")

            return path

        name = role.binary + (".exe" if os.name == "nt" else "")

        if profile.binary_env_template is not None:
            variable = profile.binary_env_template.replace("{ROLE}", role.name.upper())
            value = os.environ.get(variable)

            if value:
                path = Path(value)
                path = path if path.is_absolute() else self.project_root / path

                if not path.is_file():
                    raise InvalidArguments(f"{variable} does not name a file: {path}")

                return path.resolve()

        found: list[Path] = []

        for directory in profile.search_dirs:
            root = self.project_root / directory

            if root.is_dir():
                found.extend(candidate for candidate in root.rglob(name) if candidate.is_file())

        if not found:
            raise InvalidArguments(f"no {name} under {', '.join(profile.search_dirs)}; build the target or pass binaryPath")

        # The newest build wins: a stale copy elsewhere must never silently run instead of a fresh one
        return max(found, key=lambda candidate: (candidate.stat().st_mtime, str(candidate))).resolve()

    def resolve_inside_root(self, value: Any, label: str) -> Path:
        if not isinstance(value, str) or not value:
            raise InvalidArguments(f"{label} must be a non-empty string")

        path = Path(value)
        path = (path if path.is_absolute() else self.project_root / path).resolve()

        if not path.is_relative_to(self.project_root):
            raise InvalidArguments(f"{label} must stay inside the project root {self.project_root}")

        return path

    def refresh_endpoints(self, managed: ManagedProcess) -> list[str]:
        """Register the endpoint files the process has written so far; returns the unusable ones."""
        if managed.endpoint_dir is None:
            return []

        found, problems = scan_endpoints(managed.endpoint_dir)

        for info in found:
            endpoint_id = endpoint_id_for(info, managed.process_id)

            if any(endpoint.endpoint_id == endpoint_id for endpoint in managed.endpoints):
                continue

            endpoint = self.session.add_endpoint_info(info, endpoint_id=endpoint_id, process_id=managed.process_id, source="launch")
            managed.endpoints.append(endpoint)

        managed.endpoints.sort(key=lambda endpoint: (endpoint.embedded_index or 0, endpoint.endpoint_id))
        return problems

    def wait_for_endpoints(
        self, managed: ManagedProcess, timeout_ms: int, probe_interval_ms: int, stop: threading.Event | None = None
    ) -> dict[str, Any]:
        deadline = time.monotonic() + clamp(timeout_ms, 0, 600000) / 1000.0
        interval = max(clamp(probe_interval_ms, 0, 5000), 50) / 1000.0
        reachable: set[str] = set()

        while True:
            problems = self.refresh_endpoints(managed)

            for endpoint in managed.endpoints:
                if endpoint.endpoint_id not in reachable and self.session.probe(endpoint):
                    reachable.add(endpoint.endpoint_id)

            published = {endpoint.embedded_index for endpoint in managed.endpoints}
            missing = [index for index in managed.expected if index not in published]
            states = [{**endpoint.public(), "reachable": endpoint.endpoint_id in reachable} for endpoint in managed.endpoints]
            result: dict[str, Any] = {"endpoints": states, "missing": ["app" if index is None else f"embedded-{index}" for index in missing]}

            if problems:
                result["problems"] = problems

            if not missing and len(reachable) == len(managed.endpoints):
                return {"ready": True, "timedOut": False, **result}

            return_code = managed.process.poll()

            if return_code is not None:
                return {"ready": False, "timedOut": False, "processExited": True, "returnCode": return_code, **result}

            if time.monotonic() >= deadline:
                return {"ready": False, "timedOut": True, **result}

            if stop is None:
                time.sleep(interval)
            elif stop.wait(interval):
                return {"ready": False, "timedOut": False, "stopped": True, **result}

    def list_processes(self) -> list[dict[str, Any]]:
        with self._lock:
            managed_list = list(self.processes.values())

        return [managed.public() for managed in managed_list]

    def process(self, process_id: int) -> ManagedProcess:
        with self._lock:
            managed = self.processes.get(process_id)

        if managed is None:
            raise InvalidArguments(f"unknown processId: {process_id}")

        return managed

    def endpoint_process_exit(self, endpoint: Endpoint) -> dict[str, Any] | None:
        with self._lock:
            managed = None if endpoint.process_id is None else self.processes.get(endpoint.process_id)

        if managed is None:
            return None

        return_code = managed.process.poll()

        if return_code is None:
            return None

        return {"processExited": True, "processId": endpoint.process_id, "returnCode": return_code}

    def stop(self, process_id: int | None, all_processes: bool, timeout_ms: int, *, log_lines: int = 0) -> dict[str, Any]:
        """Stop owned trees; with log_lines each entry carries finalLog, the tail of the process log after exit."""
        if all_processes:
            with self._lock:
                targets = list(self.processes.values())
        elif process_id is not None:
            targets = [self.process(process_id)]
        else:
            raise InvalidArguments("pass processId or all=true")

        timeout = clamp(timeout_ms, 0, 600000) / 1000.0
        stopped: list[dict[str, Any]] = []

        for managed in targets:
            if managed.process.poll() is None:
                managed.process.terminate()

                try:
                    managed.process.wait(timeout=timeout)
                except subprocess.TimeoutExpired:
                    managed.process.kill()
                    managed.process.wait(timeout=timeout if timeout > 0 else 5.0)

            entry: dict[str, Any] = {"processId": managed.process_id, "osPid": managed.process.pid, "returnCode": managed.process.poll()}

            if log_lines > 0:
                entry["finalLog"] = self.final_log(managed, clamp(log_lines, 1, LOG_TAIL_MAX_LINES))

            stopped.append(entry)
            self._unregister(managed.process_id)
            self.session.remove_process_endpoints(managed.process_id)

            # A terminated host cannot remove its own endpoint file; the directory belongs to this launch
            if managed.endpoint_dir is not None:
                shutil.rmtree(managed.endpoint_dir, ignore_errors=True)

        return {"stopped": stopped}

    def final_log(self, managed: ManagedProcess, lines: int) -> dict[str, Any]:
        try:
            path = self.log_path(managed, None)
        except InvalidArguments as error:
            return {"error": str(error)}

        text, truncated = read_tail(path, FINAL_LOG_MAX_BYTES, lines)
        return {"path": str(path), "exists": path.is_file(), "text": text, "truncatedBytes": truncated}

    def stop_all_for_exit(self) -> dict[str, Any] | None:
        stopped = None

        with self._lock:
            has_processes = bool(self.processes)

        if not self.keep_processes_on_exit and has_processes:
            stopped = self.stop(None, True, EXIT_STOP_TIMEOUT_MS)

        with self._lock:
            has_processes = bool(self.processes)

        if self._owns_endpoint_root and self._endpoint_root is not None and not has_processes:
            shutil.rmtree(self._endpoint_root, ignore_errors=True)

        if self._output_root is not None and not has_processes:
            shutil.rmtree(self._output_root, ignore_errors=True)

        return stopped

    def launch_options(self) -> dict[str, Any]:
        profile = self.profile
        recipes = [{"name": recipe.name, "description": recipe.description, "arguments": recipe.arguments} for recipe in self.registry.launch_recipes()]

        if profile is None:
            return {"configured": False, "roles": [], "recipes": recipes}

        result: dict[str, Any] = {
            "configured": True,
            "projectRoot": str(self.project_root),
            "config": profile.config,
            "defaultRole": profile.default_role,
            "defaultSubConfigs": list(profile.default_sub_configs),
            "endpointRoot": None if self._endpoint_root is None else str(self._endpoint_root),
            "tokenConfigured": bool(self.session.token),
            "keepProcessesOnExit": self.keep_processes_on_exit,
            "roles": [
                {"role": role.name, "binary": role.binary, "endpoints": role.endpoints, "defaultClientCount": role.default_client_count}
                for role in profile.roles.values()
            ],
            "recipes": recipes,
            "subConfigs": [],
        }

        if profile.config is not None:
            config_path = self.project_root / profile.config

            if config_path.is_file():
                parser = foconfig.ConfigParser()
                parser.load_from_file(config_path)
                result["subConfigs"] = [
                    {"name": section.content.get("Name", ""), "parent": section.content.get("Parent", "")}
                    for section in parser.get_sections("SubConfig")
                ]
            else:
                result["configMissing"] = True

        return result

    def log_tail(self, arguments: dict[str, Any]) -> dict[str, Any]:
        managed: ManagedProcess | None = None
        log_name = arguments.get("logName")

        if "processId" in arguments:
            managed = self.process(int(arguments["processId"]))
            path = self.log_path(managed, log_name)
        else:
            if not isinstance(log_name, str) or not log_name:
                raise InvalidArguments("pass processId or logName")

            path = self._named_log(self.project_root, [self.project_root], log_name)

        lines = clamp(int(arguments.get("lines", 200)), 1, LOG_TAIL_MAX_LINES)
        max_bytes = clamp(int(arguments.get("maxBytes", 262144)), 1024, LOG_TAIL_MAX_BYTES)
        text, truncated = read_tail(path, max_bytes, lines)
        result: dict[str, Any] = {"path": str(path), "exists": path.is_file(), "text": text, "truncatedBytes": truncated}

        if managed is not None:
            result["process"] = managed.public()

        return result

    def log_path(self, managed: ManagedProcess, log_name: Any) -> Path:
        """A command's captured output, or a log file in the application's writable root (by default <binary>.log)."""
        if managed.output is not None and not log_name:
            return managed.output

        directory = log_directory(managed.command, managed.cwd, managed.binary)
        return self._named_log(directory, [self.project_root, managed.cwd.resolve(), directory], log_name or managed.binary.stem + ".log")

    def _named_log(self, directory: Path, allowed: list[Path], log_name: Any) -> Path:
        if not isinstance(log_name, str) or not log_name:
            raise InvalidArguments("logName must be a non-empty file name")
        if PureWindowsPath(log_name).name != log_name or PurePosixPath(log_name).name != log_name:
            raise InvalidArguments("logName must be a file name, not a path")

        path = (directory / log_name).resolve()

        if not any(path.is_relative_to(root) for root in allowed):
            raise InvalidArguments("resolved log path is outside the project root, the process working directory and its writable root")

        return path


def log_directory(command: list[str], cwd: Path, binary: Path) -> Path:
    """Where an Engine application writes its log: the first non-empty Common.UserWritablePath on its command line.

    Mirrors the native writable-root rule, which reads only the command line. The per-user directory that "*" or
    an INSTALLED marker beside the binary selects has no portable path, so it is rejected explicitly.
    """
    root = ""

    for index, argument in enumerate(command[1:], start=1):
        if not _is_engine_option(argument):
            continue

        name = argument[2:] if argument.startswith("--") else argument[1:]

        if name.strip() != WRITABLE_ROOT_SETTING or index + 1 >= len(command) or _is_engine_option(command[index + 1]):
            continue

        value = command[index + 1].strip()

        if value and not _is_engine_option(value):
            root = value
            break

    if not root and (binary.parent / INSTALLED_MARKER_NAME).is_file():
        root = "*"

    if root == "*":
        raise InvalidArguments(f"the process logs to the per-user writable directory; pass an explicit {WRITABLE_ROOT_SETTING} to read its log")

    if not root:
        return cwd.resolve()

    path = Path(root)
    return (path if path.is_absolute() else cwd / path).resolve()


def _is_engine_option(argument: str) -> bool:
    name = argument[2:] if argument.startswith("--") else argument[1:]
    return argument.startswith("-") and bool(name) and name[0].isascii() and name[0].isalpha()


def read_tail(path: Path, max_bytes: int, lines: int) -> tuple[str, bool]:
    if not path.is_file():
        return "", False

    with path.open("rb") as stream:
        stream.seek(0, os.SEEK_END)
        size = stream.tell()
        start = max(size - max_bytes, 0)
        stream.seek(start)
        data = stream.read()

    text = data.decode("utf-8", errors="replace")

    if start > 0:
        # Drop the partial first line cut by the byte window
        text = text.split("\n", 1)[1] if "\n" in text else ""

    return "\n".join(text.splitlines()[-lines:]), start > 0


def binary_build_stamp(path: Path) -> dict[str, Any]:
    stamp: dict[str, Any] = {"path": str(path), "modifiedAt": int(path.stat().st_mtime)}
    marker = path.with_name(f"{path.stem}.build-hash")

    # The build writes <target>.build-hash beside the executable; it identifies the exact build that ran
    try:
        stamp["buildHash"] = marker.read_text(encoding="utf-8", errors="replace").strip()[:64]
    except OSError:
        stamp["buildHash"] = None

    return stamp


def _argument_strings(arguments: dict[str, Any], key: str) -> list[str]:
    value = arguments.get(key, [])

    if not isinstance(value, list) or any(not isinstance(item, str) or not item for item in value):
        raise InvalidArguments(f"{key} must be an array of non-empty strings")

    return list(value)
