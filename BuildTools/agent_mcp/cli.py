from __future__ import annotations

import argparse
import json
import os
import re
import signal
import sys
from pathlib import Path
from typing import Any

BUILD_TOOLS = Path(__file__).resolve().parents[1]

# Run as a file, the package directory itself would shadow top-level imports with its own modules
if __name__ == "__main__" and Path(sys.path[0] or ".").resolve() == Path(__file__).resolve().parent:
    sys.path.pop(0)

if str(BUILD_TOOLS) not in sys.path:
    sys.path.insert(0, str(BUILD_TOOLS))

from agent_client import DEFAULT_HOST, DEFAULT_TOKEN_ENV, EndpointFileError, parse_scope_list, read_endpoint_file  # noqa: E402
from agent_mcp import GATEWAY_VERSION  # noqa: E402
from agent_mcp.context import ToolContext  # noqa: E402
from agent_mcp.core_tools import register_core_tools  # noqa: E402
from agent_mcp.launch import LaunchProfileError, Orchestrator, load_launch_profile, parse_launch_profile  # noqa: E402
from agent_mcp.registry import (  # noqa: E402
    DEFAULT_PROFILE,
    InvalidArguments,
    ProjectModuleError,
    ToolRegistry,
    load_project_module,
    register_project_module,
)
from agent_mcp.server import McpServer, ShutdownRequested, log  # noqa: E402
from agent_mcp.session import Session  # noqa: E402
from agent_mcp.stdio import DEFAULT_MAX_MESSAGE_BYTES, MIN_MESSAGE_BYTES  # noqa: E402


EXIT_OK = 0
EXIT_CONFIGURATION = 2
TOKEN_ENV_PATTERN = "^[A-Za-z_][A-Za-z0-9_]*$"


def create_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="agent_mcp",
        description="Serve FOnline application agent hosts to an MCP client over stdio; a development and operations tool, never shipped.",
        allow_abbrev=False,
    )
    endpoints = parser.add_argument_group("endpoints")
    endpoints.add_argument("--host", default=DEFAULT_HOST, help="Host of the endpoint registered by --port.")
    endpoints.add_argument("--port", type=int, help="Register the agent host at --host:PORT as endpoint 'default'.")
    endpoints.add_argument("--endpoint-file", action="append", default=[], help="Register the host an endpoint file describes; repeatable.")
    endpoints.add_argument(
        "--discover", action="append", default=[], help="Register the running hosts of an Agent.EndpointDir at startup; repeatable."
    )
    endpoints.add_argument("--timeout", type=float, default=5.0, help="Agent socket timeout in seconds, added to every host-side wait.")
    endpoints.add_argument(
        "--token-env", default=DEFAULT_TOKEN_ENV, help="Environment variable containing the agent token secret."
    )
    endpoints.add_argument(
        "--allow-remote", action="store_true", help="Permit non-loopback endpoints; they also need a token and get observe and operate only."
    )
    exposure = parser.add_argument_group("exposure")
    exposure.add_argument("--profile", default=DEFAULT_PROFILE, help="Tool profile: full, operations or a project profile.")
    exposure.add_argument("--groups", help="Comma-separated gateway tool groups; overrides the profile's groups.")
    exposure.add_argument("--scopes", help="Comma-separated scopes requested at initialize; overrides the profile's scopes.")
    exposure.add_argument("--tool-prefix", default="fo_", help="Prefix of the gateway tool names.")
    exposure.add_argument("--app-tool-prefix", help="Prefix of the tools generated from application catalogs; default is --tool-prefix.")
    exposure.add_argument("--actor-json", help="JSON object merged into the actor declared on every tool call.")
    exposure.add_argument("--server-name", default="fonline-agent", help="MCP serverInfo name.")
    project = parser.add_argument_group("project")
    project.add_argument("--project-root", default=".", help="Root for launch paths, binaries and logs.")
    project.add_argument(
        "--project-module",
        action="append",
        default=[],
        help="Dotted module name or .py file whose register(registry) adds project tools; repeatable.",
    )
    project.add_argument(
        "--module-path", action="append", default=[], help="Directory added to the import path for dotted project modules."
    )
    project.add_argument("--launch-profile", help="JSON launch profile; overrides a profile set by a project module.")
    project.add_argument("--endpoint-root", help="Directory for per-launch Agent.EndpointDir folders; default is a temporary one.")
    project.add_argument(
        "--keep-processes-on-exit",
        action="store_true",
        help="Leave launched processes running after the gateway exits; their trees must then be stopped manually.",
    )
    parser.add_argument(
        "--max-message-bytes", type=int, default=DEFAULT_MAX_MESSAGE_BYTES, help="Largest accepted MCP message line."
    )
    parser.add_argument(
        "--list-tools", action="store_true", help="Print the tool names and descriptions of the active profile as JSON, then exit."
    )
    return parser


def build_server(args: argparse.Namespace, token: str) -> tuple[McpServer, Orchestrator]:
    project_root = Path(args.project_root).resolve()

    if not project_root.is_dir():
        raise ValueError(f"project root is not a directory: {project_root}")

    registry = ToolRegistry(prefix=args.tool_prefix, app_prefix=args.app_tool_prefix, project_root=project_root)
    register_core_tools(registry)
    search_paths = [Path(path) for path in args.module_path]

    for spec in args.project_module:
        register_project_module(registry, load_project_module(spec, search_paths))

    groups = None if args.groups is None else [name.strip() for name in args.groups.split(",") if name.strip()]
    scopes = None if args.scopes is None else list(parse_scope_list(args.scopes))
    profile = registry.activate(args.profile, groups=groups, scopes=scopes)
    actor = _actor(args.actor_json)
    session = Session(token=token, timeout=args.timeout, allow_remote=args.allow_remote, scopes=profile.scopes)

    if args.port is not None:
        session.add_endpoint(args.host, args.port, endpoint_id="default")

    for path in args.endpoint_file:
        try:
            info = read_endpoint_file(Path(path))
        except EndpointFileError as error:
            raise ValueError(str(error)) from error

        session.add_endpoint_info(info, endpoint_id=Path(path).stem, source="endpoint-file")

    for directory in args.discover:
        session.discover(Path(directory))

    if args.launch_profile:
        launch_profile = load_launch_profile(Path(args.launch_profile))
    elif registry.launch_profile is not None:
        launch_profile = parse_launch_profile(registry.launch_profile)
    else:
        launch_profile = None

    endpoint_root = None if args.endpoint_root is None else Path(args.endpoint_root)
    orchestrator = Orchestrator(
        project_root,
        session,
        launch_profile,
        registry,
        token_env=args.token_env,
        endpoint_root=endpoint_root,
        keep_processes_on_exit=args.keep_processes_on_exit,
    )
    context = ToolContext(registry, session, orchestrator, project_root, actor)
    server = McpServer(registry, context, name=args.server_name, version=GATEWAY_VERSION)
    return server, orchestrator


def _actor(text: str | None) -> dict[str, Any]:
    if text is None:
        return {}

    try:
        value = json.loads(text)
    except json.JSONDecodeError as error:
        raise ValueError(f"--actor-json is not valid JSON: {error}") from error

    if not isinstance(value, dict):
        raise ValueError("--actor-json must be a JSON object")

    return value


def main(argv: list[str] | None = None) -> int:
    configure_stderr()
    args = create_parser().parse_args(argv)

    if args.max_message_bytes < MIN_MESSAGE_BYTES:
        print(f"--max-message-bytes must be at least {MIN_MESSAGE_BYTES}", file=sys.stderr)
        return EXIT_CONFIGURATION

    if not re.fullmatch(TOKEN_ENV_PATTERN, args.token_env):
        print("--token-env must be an environment variable name", file=sys.stderr)
        return EXIT_CONFIGURATION

    token = os.environ.get(args.token_env, "")

    try:
        server, orchestrator = build_server(args, token)
    except (InvalidArguments, LaunchProfileError, ProjectModuleError, ValueError) as error:
        print(f"Agent MCP gateway configuration failed: {error}", file=sys.stderr)
        return EXIT_CONFIGURATION

    if args.list_tools:
        tools: list[dict[str, Any]] = [{"name": tool.name, "description": tool.description} for tool in server.tools(fetch=True)]
        print(json.dumps(tools, ensure_ascii=False, indent=2))
        return EXIT_OK

    install_shutdown_handlers()

    try:
        server.serve(sys.stdin.buffer, sys.stdout.buffer, args.max_message_bytes)
    except ShutdownRequested:
        # A signal takes the same ownership route as end of input
        pass
    finally:
        stop_owned_processes(orchestrator)

    return EXIT_OK


def configure_stderr() -> None:
    """Diagnostics may quote non-ASCII tool names, paths and host messages; a legacy console code page must not fail them."""
    reconfigure = getattr(sys.stderr, "reconfigure", None)

    if reconfigure is not None:
        reconfigure(encoding="utf-8", errors="backslashreplace")


def install_shutdown_handlers() -> None:
    def request_shutdown(signum: int, frame: Any) -> None:
        raise ShutdownRequested(signum)

    for name in ("SIGTERM", "SIGINT", "SIGBREAK"):
        number = getattr(signal, name, None)

        if number is not None:
            signal.signal(number, request_shutdown)


def stop_owned_processes(orchestrator: Orchestrator) -> None:
    try:
        stopped = orchestrator.stop_all_for_exit()
    except Exception as error:  # noqa: BLE001 - exit cleanup reports a failure but keeps the original exit route
        log(f"gateway exit process cleanup failed: {error}")
        return

    if stopped is not None:
        log("gateway exit stopped owned processes: " + json.dumps(stopped["stopped"], ensure_ascii=False))


if __name__ == "__main__":
    raise SystemExit(main())
