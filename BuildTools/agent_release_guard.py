#!/usr/bin/env python3
"""Release guard of the agent interface: which roles a configuration or a set of binaries carries.

`config` checks the FO_AGENT_INTERFACE_ROLES value of a CMake cache against the roles a release may carry;
`binaries` finds the build marker the agent host compiles into every binary that links it and compares the
roles and scope caps it names with the expected ones. A shipping client expects `none`.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

MARKER_PREFIX = b"FONLINE-AGENT-INTERFACE roles="
PROTOCOL_TEXT = b"fonline-agent/1"
ROLE_NAMES = ("Client", "Server", "Mapper", "Viewers", "Baker")
SCOPE_NAMES = ("observe", "control", "develop", "operate")
BINARY_SUFFIXES = {".exe", ".dll", ".so", ".dylib", ".wasm"}
EXECUTABLE_MAGIC = (b"\x7fELF", b"\xcf\xfa\xed\xfe", b"\xce\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"MZ")
CHUNK_SIZE = 8 * 1024 * 1024


class GuardError(ValueError):
    pass


@dataclass
class BinaryFinding:
    path: str
    markers: list[dict[str, int]] = field(default_factory=list)
    protocol_text: bool = False


def parse_roles(text: str) -> dict[str, int]:
    """Parse Role[:scope,scope] entries like FO_AGENT_INTERFACE_ROLES; `none` and empty mean no roles."""
    roles: dict[str, int] = {}

    if text.strip().lower() in ("", "none"):
        return roles

    for entry in re.split(r"[\s;]+", text.strip()):
        match = re.fullmatch(r"([A-Za-z]+)(?::([a-z,]+))?", entry)

        if match is None:
            raise GuardError(f"role entry {entry!r} must be Role or Role:scope,scope")
        if match.group(1) not in ROLE_NAMES:
            raise GuardError(f"role {match.group(1)!r} is not one of {', '.join(ROLE_NAMES)}")
        if match.group(1) in roles:
            raise GuardError(f"role {match.group(1)!r} is listed twice")

        mask = 1

        for scope in (match.group(2) or ",".join(SCOPE_NAMES)).split(","):
            if scope not in SCOPE_NAMES:
                raise GuardError(f"scope {scope!r} is not one of {', '.join(SCOPE_NAMES)}")
            mask |= 1 << SCOPE_NAMES.index(scope)

        roles[match.group(1)] = mask

    return roles


def format_roles(roles: dict[str, int]) -> str:
    if not roles:
        return "none"

    return " ".join(f"{role}:{','.join(s for i, s in enumerate(SCOPE_NAMES) if mask >> i & 1)}" for role, mask in roles.items())


def parse_marker(payload: bytes) -> dict[str, int]:
    roles: dict[str, int] = {}

    for pair in payload.decode("ascii").split("+"):
        role, _, mask = pair.partition("=")

        if role not in ROLE_NAMES or not mask.isdigit():
            raise GuardError(f"malformed agent build marker roles {payload!r}")

        roles[role] = int(mask)

    return roles


def scan_file(path: Path) -> BinaryFinding:
    finding = BinaryFinding(str(path))
    tail = b""
    seen: set[bytes] = set()
    keep = max(len(MARKER_PREFIX) + 256, len(PROTOCOL_TEXT))

    with path.open("rb") as stream:
        while True:
            chunk = stream.read(CHUNK_SIZE)

            if not chunk:
                break

            data = tail + chunk
            start = data.find(MARKER_PREFIX)

            while start != -1:
                end = data.find(b";", start + len(MARKER_PREFIX), start + len(MARKER_PREFIX) + 256)

                if end != -1:
                    seen.add(data[start + len(MARKER_PREFIX):end])

                start = data.find(MARKER_PREFIX, start + 1)

            finding.protocol_text = finding.protocol_text or PROTOCOL_TEXT in data
            tail = data[-keep:]

    finding.markers = [parse_marker(payload) for payload in sorted(seen)]
    return finding


def is_binary(path: Path) -> bool:
    if path.suffix.lower() in BINARY_SUFFIXES:
        return True
    if path.suffix:
        return False

    with path.open("rb") as stream:
        head = stream.read(4)

    return any(head.startswith(magic) for magic in EXECUTABLE_MAGIC)


def collect_binaries(paths: list[Path]) -> list[Path]:
    files: list[Path] = []

    for path in paths:
        if path.is_file():
            files.append(path)
        elif path.is_dir():
            files.extend(sorted(item for item in path.rglob("*") if item.is_file() and is_binary(item)))
        else:
            raise GuardError(f"path does not exist: {path}")

    return files


def check_binaries(paths: list[Path], expected: dict[str, int]) -> dict[str, object]:
    files = collect_binaries(paths)
    findings = [scan_file(path) for path in files]
    problems: list[str] = []

    # A path that holds no binary proves nothing, so a mistyped package directory must not pass
    if not files:
        problems.append("no executables or libraries found under the given paths")

    for finding in findings:
        for marker in finding.markers:
            if marker != expected:
                problems.append(f"{finding.path}: carries agent roles {format_roles(marker)}, expected {format_roles(expected)}")

        # Without a marker the protocol text means host code from a build that predates the marker
        if not expected and finding.protocol_text and not finding.markers:
            problems.append(f"{finding.path}: contains the agent protocol text {PROTOCOL_TEXT.decode()}")

    if expected and not any(finding.markers for finding in findings):
        problems.append(f"no binary carries the agent host, expected {format_roles(expected)}")

    return {
        "expected": format_roles(expected),
        "scanned": len(files),
        "withHost": [{"path": f.path, "roles": [format_roles(m) for m in f.markers]} for f in findings if f.markers],
        "problems": problems,
        "passed": not problems,
    }


def read_cache_roles(cache: Path) -> str:
    for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
        match = re.match(r"FO_AGENT_INTERFACE_ROLES(?::[A-Z]+)?=(.*)$", line)

        if match is not None:
            return match.group(1)

    return ""


def check_config(cache: Path, allowed: dict[str, int]) -> dict[str, object]:
    configured = parse_roles(read_cache_roles(cache))
    problems: list[str] = []

    for role, mask in configured.items():
        if role not in allowed:
            problems.append(f"role {role} is configured but not allowed")
        elif mask & ~allowed[role]:
            problems.append(f"role {role} is configured as {format_roles({role: mask})}, beyond the allowed {format_roles({role: allowed[role]})}")

    return {"cache": str(cache), "configured": format_roles(configured), "allowed": format_roles(allowed), "problems": problems,
            "passed": not problems}


def create_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="agent_release_guard.py", description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest="command", required=True)
    config = commands.add_parser("config", help="check FO_AGENT_INTERFACE_ROLES of a CMake cache against the allowed roles")
    config.add_argument("--cmake-cache", type=Path, required=True, help="CMakeCache.txt of the configured build")
    config.add_argument("--allow", required=True, help="Role[:scopes] entries a release may carry, or none")
    binaries = commands.add_parser("binaries", help="compare the agent build marker of binaries with the expected roles")
    binaries.add_argument("paths", type=Path, nargs="+", help="binaries or directories scanned for executables and libraries")
    binaries.add_argument("--expect", required=True, help="Role[:scopes] entries every host binary carries exactly, or none")

    for command in (config, binaries):
        command.add_argument("--json", action="store_true", help="print the result as JSON")

    return parser


def main(argv: list[str] | None = None) -> int:
    args = create_parser().parse_args(argv)

    try:
        if args.command == "config":
            result = check_config(args.cmake_cache, parse_roles(args.allow))
        else:
            result = check_binaries(args.paths, parse_roles(args.expect))
    except (GuardError, OSError) as error:
        print(f"agent_release_guard: {error}", file=sys.stderr)
        return 2

    if args.json:
        print(json.dumps(result, indent=2))
    else:
        for problem in result["problems"]:
            print(f"error: {problem}")

        print(f"agent_release_guard {args.command}: {'passed' if result['passed'] else 'failed'}")

    return 0 if result["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
