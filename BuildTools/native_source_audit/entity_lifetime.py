"""Compile-time proof that server code does not use an entity a script may have destroyed.

The audit parses every native file that handles server entities with libclang (``entity_lifetime_ast.py``, one process
per file), derives who can run scripts, and follows each function path by path (``entity_lifetime_flow.py``).  A file it
cannot parse fails the audit: an unread file would look like a clean one.
"""

from __future__ import annotations

import importlib.util
import json
import os
import pickle
import re
import shlex
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ElementTree
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, field, replace
from pathlib import Path
from typing import Callable, Iterable, Sequence

from native_source_audit.clang_support import MINIMUM_CLANG_MAJOR, ToolMissing
from native_source_audit.common import PROJECT_KEY_PREFIX, AuditContext, Finding, normalize_code
from native_source_audit.entity_lifetime_cover import cover_findings
from native_source_audit.entity_lifetime_flow import Flow, Program, Use, walk


NAME = "entity-lifetime"
SELF_CHECK_NAME = "entity-lifetime-self-check"
SUPPRESSION_MARKER = "FO_ENTITY_LIFETIME_SUPPRESS:"
MARK = "FO_RUNS_SCRIPTS"
ANALYSIS_DEFINE = "FO_ENTITY_LIFETIME_ANALYSIS"
CONFIGURATION = "RelWithDebInfo"

UNCHECKED_ENTITY = "UncheckedEntityAfterScripts"
MISSING_MARK = "MissingRunsScriptsMark"
REDUNDANT_MARK = "RedundantRunsScriptsMark"
QUIET_CALLBACK = "ScriptsInNoScriptsCallback"
INVALID_SUPPRESSION = "InvalidLifetimeSuppression"
UNUSED_SUPPRESSION = "UnusedLifetimeSuppression"
UNNOTICED_REMOVAL = "UnnoticedCheckRemoval"

WORKER = Path(__file__).resolve().parent / "entity_lifetime_ast.py"
INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]+"([^"]+)"', re.MULTILINE)
MSBUILD = {"m": "http://schemas.microsoft.com/developer/msbuild/2003"}
MINIMUM_REASON = 8
PROGRESS_STEP = 10
# Applications that CMake builds only for one operating system: `sys.platform` value by policy key
SINGLE_PLATFORM_UNITS = {"Source/Applications/ServerServiceApp.cpp": "win32"}


@dataclass(frozen=True)
class CompileCommand:
    source: Path
    arguments: tuple[str, ...]


@dataclass
class Analysis:
    program: Program
    units: list[str]
    unread: list[str]
    unbuilt: list[str]
    partial: bool
    findings: list[Finding] = field(default_factory=list)
    suppressed: list[Finding] = field(default_factory=list)


# Tooling

def find_libclang(explicit: str | None) -> Path:
    configured = explicit or os.environ.get("FO_LIBCLANG")
    candidates = [Path(configured)] if configured else []

    if not configured:
        if os.name == "nt":
            candidates.append(Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "LLVM" / "bin" / "libclang.dll")
        else:
            versions = sorted(Path("/usr/lib").glob("llvm-*/lib/libclang*.so*"), key=lambda item: (_llvm_major(item) != MINIMUM_CLANG_MAJOR, -_llvm_major(item), item.name))
            candidates.extend(item for item in versions if item.name.startswith(("libclang.so", "libclang-")) and "-cpp" not in item.name)

    for candidate in candidates:
        if candidate.is_file():
            return candidate.resolve()

    raise ToolMissing(f"libclang not found; install Clang {MINIMUM_CLANG_MAJOR}+ with its Python bindings or set FO_LIBCLANG")


def _llvm_major(path: Path) -> int:
    match = re.search(r"llvm-(\d+)", path.as_posix())
    return int(match.group(1)) if match else 0


def require_bindings() -> None:
    if importlib.util.find_spec("clang") is None or importlib.util.find_spec("clang.cindex") is None:
        raise ToolMissing(f"Python module clang.cindex not found for {sys.executable}; install python3-clang-{MINIMUM_CLANG_MAJOR}")


# Compile commands

def load_commands(directory: Path) -> dict[str, CompileCommand]:
    """Compile command of every source by lowercase path, from a compilation database or Visual Studio projects."""

    if (directory / "compile_commands.json").is_file():
        return _database_commands(directory / "compile_commands.json")
    if any(directory.glob("*.vcxproj")):
        return _project_commands(directory)

    raise ToolMissing(f"neither compile_commands.json nor *.vcxproj found in {directory}")


def _key(path: Path) -> str:
    """One name per file: a validation project reaches the Engine through a directory link."""

    return os.path.normcase(os.path.realpath(path))


def _database_commands(database: Path) -> dict[str, CompileCommand]:
    chosen: dict[Path, tuple[int, dict]] = {}

    # A multi-configuration database repeats every source, so commands are split only for the chosen entries
    for entry in json.loads(database.read_text(encoding="utf-8")):
        source = Path(entry["directory"]) / entry["file"]
        text = entry.get("command") or " ".join(entry.get("arguments", []))
        priority = 2 if CONFIGURATION in text else 1 if "Release" in text else 0
        known = chosen.get(source)

        if known is None or priority > known[0]:
            chosen[source] = (priority, entry)

    commands: dict[str, CompileCommand] = {}

    for source, (_priority, entry) in chosen.items():
        arguments = entry.get("arguments") or shlex.split(entry["command"])
        commands.setdefault(_key(source), CompileCommand(source, _database_arguments(arguments, source, Path(entry["directory"]))))

    return commands


def _database_arguments(arguments: Sequence[str], source: Path, directory: Path) -> tuple[str, ...]:
    """Keep what affects parsing: no compiler, output, dependency files or the source itself."""

    result = [f"-working-directory={directory}"]
    index = 1

    while index < len(arguments):
        argument = arguments[index]
        index += 1

        if argument in ("-o", "-MF", "-MT", "-MQ"):
            index += 1
        elif argument in ("-c", "-MD", "-MMD", "--") or (argument.endswith(source.name) and _key(directory / argument) == _key(source)):
            continue
        else:
            result.append(argument)

    return (*result, "-w", f"-D{ANALYSIS_DEFINE}")


def _project_commands(directory: Path) -> dict[str, CompileCommand]:
    commands: dict[str, CompileCommand] = {}

    for project in sorted(directory.glob("*.vcxproj")):
        root = ElementTree.parse(project).getroot()
        sources = [item.get("Include") for item in root.iter(f"{{{MSBUILD['m']}}}ClCompile") if item.get("Include")]
        group = next((item for item in root.findall("m:ItemDefinitionGroup", MSBUILD) if CONFIGURATION in item.get("Condition", "")), None)
        settings = group.find("m:ClCompile", MSBUILD) if group is not None else None

        if settings is None:
            continue

        arguments = _project_arguments(settings)

        for name in sources:
            source = directory / name
            commands.setdefault(_key(source), CompileCommand(source, arguments))

    return commands


def _project_arguments(settings: ElementTree.Element) -> tuple[str, ...]:
    def values(tag: str) -> list[str]:
        return [item for item in settings.findtext(f"m:{tag}", "", MSBUILD).split(";") if item and not item.startswith("%(")]

    options = settings.findtext("m:AdditionalOptions", "", MSBUILD)
    system = [item.strip('"') for item in re.findall(r'[/-]external:I\s*("[^"]+"|\S+)', options)]
    return (
        "--driver-mode=cl", "/std:c++20", "/EHsc", "/MD", "/Zc:__cplusplus", "/utf-8", "/bigobj",
        *(f"/I{item}" for item in values("AdditionalIncludeDirectories")),
        *(f"-imsvc{item}" for item in system),
        *(f"/D{item}" for item in values("PreprocessorDefinitions")),
        "-w", f"/D{ANALYSIS_DEFINE}",
    )


# Files to read

def select_units(context: AuditContext) -> list[Path]:
    """Native files that can hold a server entity: by layer for the Engine, by what they include for a project."""

    files = context.iter_files()
    includes = _include_graph([*files, *(context.engine_root / "Source").rglob("*.h")])
    result = []

    for path in files:
        if path.suffix != ".cpp" or path.name.startswith("Test_") or path.name.endswith(".template.cpp"):
            continue

        key = context.policy_key(path)

        if key.startswith("Source/Server/"):
            result.append(path)
        elif key.startswith("Source/Scripting/"):
            if key.count("/") > 2 or path.name.startswith(("Server", "Common")):
                result.append(path)
        elif key.startswith("Source/Common/"):
            if key.count("/") == 2 and "Entity.h" in _reach(includes, path.name):
                result.append(path)
        elif not key.startswith("Source/Tests/") and "ServerEntity.h" in _reach(includes, path.name):
            result.append(path)
        elif not key.startswith(("Source/", PROJECT_KEY_PREFIX)):
            raise RuntimeError(f"Unknown location of a native source: {key}")

    return result


def without_unbuilt_units(context: AuditContext, units: Sequence[Path], commands: dict[str, CompileCommand]) -> tuple[list[Path], list[str]]:
    """Drop what this build cannot contain: a script backend the project disables as a whole and foreign applications.

    Returns the remaining files and the names of the dropped backends.
    """

    built = {path.parent for path in units if _key(path) in commands}
    result = []
    backends = set()
    applications = set()

    for path in units:
        key = context.policy_key(path)

        if path.parent not in built and re.fullmatch(r"Source/Scripting/\w+/[^/]+", key):
            backends.add(path.parent.name)
        elif SINGLE_PLATFORM_UNITS.get(key, sys.platform) != sys.platform:
            applications.add(path.name)
        else:
            result.append(path)

    if backends or applications:
        print(f"[native-source-audit] {NAME}: outside this build: {', '.join(sorted(backends | applications))}", file=sys.stderr, flush=True)

    return result, sorted(backends)


def _include_graph(files: Iterable[Path]) -> dict[str, set[str]]:
    graph: dict[str, set[str]] = {}

    for path in files:
        if path.name not in graph:
            text = path.read_text(encoding="utf-8-sig", errors="replace")
            graph[path.name] = {item.rsplit("/", maxsplit=1)[-1] for item in INCLUDE.findall(text)}

    return graph


def _reach(graph: dict[str, set[str]], name: str) -> set[str]:
    seen: set[str] = set()
    stack = [name]

    while stack:
        for item in graph.get(stack.pop(), ()):
            if item not in seen:
                seen.add(item)
                stack.append(item)

    return seen


# Parsing

def parse_units(context: AuditContext, units: Sequence[Path], commands: dict[str, CompileCommand], *, libclang: Path, jobs: int, timeout: int) -> dict[str, dict]:
    missing = [context.display_path(path) for path in units if _key(path) not in commands]

    if missing:
        raise RuntimeError("No compile command for sources that handle entities:\n  " + "\n  ".join(missing))

    roots = [[os.path.realpath(context.root if scope == "." else context.root / scope), "" if scope == "." else scope] for scope in context.scopes]
    engine_source = Path(os.path.realpath(context.engine_root / "Source"))

    # Declarations carry the marks, so Engine headers are read even when only project files are audited
    if not any(_key(engine_source).startswith(_key(Path(root))) for root, _display in roots):
        roots.append([str(engine_source), context.display_path(engine_source)])

    request = {"libclang": str(libclang), "roots": roots, "neutral_roots": [str(engine_source / "Essentials")]}
    results: dict[str, dict] = {}

    with tempfile.TemporaryDirectory(prefix="entity-lifetime-") as directory:
        def parse(index: int) -> tuple[str, dict]:
            path = units[index]
            command = commands[_key(path)]
            payload = {**request, "source": str(command.source), "arguments": list(command.arguments)}
            return context.display_path(path), _run_worker(payload, Path(directory) / f"{index}", timeout)

        with ThreadPoolExecutor(max_workers=max(1, min(jobs, len(units)))) as executor:
            for done, (display, response) in enumerate(executor.map(parse, range(len(units))), start=1):
                results[display] = response

                if done % PROGRESS_STEP == 0 or done == len(units):
                    print(f"[native-source-audit] {NAME}: {done}/{len(units)} files", file=sys.stderr, flush=True)

    failed = {display: response["errors"] for display, response in results.items() if response["errors"]}

    if failed:
        details = "\n".join(f"  {display}: {errors[0]}" + (f" (and {len(errors) - 1} more)" if len(errors) > 1 else "") for display, errors in sorted(failed.items()))
        raise RuntimeError(f"Unable to parse {len(failed)} of {len(units)} files:\n{details}")

    return results


def _run_worker(payload: dict, base: Path, timeout: int) -> dict:
    request, response = base.with_suffix(".json"), base.with_suffix(".pickle")
    request.write_text(json.dumps(payload), encoding="utf-8")

    try:
        process = subprocess.run(
            [sys.executable, str(WORKER), str(request), str(response)], capture_output=True, text=True, encoding="utf-8", errors="replace",
            timeout=timeout, check=False,
        )
    except subprocess.TimeoutExpired:
        return {"errors": [f"the parser did not finish in {timeout} s"]}

    if process.returncode != 0 or not response.is_file():
        output = (process.stderr or process.stdout).strip().splitlines()
        return {"errors": [f"the parser failed with exit code {process.returncode}: {output[-1] if output else 'no output'}"]}

    return pickle.loads(response.read_bytes())


# Analysis

def analyze(context: AuditContext, *, database: Path, libclang: Path, unit_pattern: str | None, jobs: int, timeout: int) -> Analysis:
    commands = load_commands(database)
    every = select_units(context)
    units, unbuilt = without_unbuilt_units(context, every, commands)
    selected = [path for path in units if unit_pattern is None or re.search(unit_pattern, context.display_path(path))]

    if not selected:
        raise RuntimeError(f"No source that handles entities matches {unit_pattern!r}" if units else "No source that handles entities in the scopes")

    responses = parse_units(context, selected, commands, libclang=libclang, jobs=jobs, timeout=timeout)
    analysis = build_analysis(responses, partial=len(selected) != len(units))
    analysis.unread = [context.display_path(path) for path in every if path not in set(selected)]
    analysis.unbuilt = unbuilt
    return analysis


def build_analysis(responses: dict[str, dict], *, partial: bool) -> Analysis:
    sys.setrecursionlimit(max(sys.getrecursionlimit(), 10000))
    program = Program()

    for path in sorted(responses):
        program.add(path, responses[path])

    program.finish()
    program.compute_effects()
    program.derive()
    return Analysis(program, sorted(responses), [], [], partial)


def check(analysis: Analysis, read_lines: Callable[[str], list[str]]) -> None:
    """Fill ``analysis.findings`` with every rule and apply the suppressions written in the sources."""

    program = analysis.program
    findings = [
        *mark_findings(program, analysis.partial, analysis.unbuilt), *callback_findings(program), *entity_findings(program),
        *cover_findings(program, analysis.partial),
    ]
    analysis.findings, analysis.suppressed = apply_suppressions(findings, sorted({item["path"] for item in program.functions.values()}), read_lines)
    analysis.findings = [
        item if item.code else replace(item, code=_source_line(read_lines(item.path), item.line)) for item in analysis.findings
    ]


def required_marks(program: Program) -> dict[str, list[dict]]:
    """Header declarations that must carry the mark: overrides take it from the declaration they override."""

    return {
        usr: declarations
        for usr in program.effects
        if not program.bases.get(usr) and (declarations := program.header_declarations(usr))
    }


def redundant_marks(program: Program) -> list[tuple[str, dict]]:
    """Marks on functions whose every body was read and runs no script; a template body cannot be judged."""

    result = []

    for usr, declarations in program.declarations.items():
        if usr in program.effects or usr not in program.functions or program.is_template(usr):
            continue

        # A definition inherits the mark of its declaration, which is the place that spells it
        marked = [item for item in declarations.values() if item["runs_scripts"]]
        result.extend((usr, item) for item in marked if not item["definition"] or len(marked) == 1)

    return result


def mark_findings(program: Program, partial: bool, unbuilt: Sequence[str] = ()) -> list[Finding]:
    """Missing and redundant marks; a backend outside this build may be what a mark serves, so it is only a note then."""

    findings = []

    for usr, declarations in required_marks(program).items():
        if not any(item["runs_scripts"] for item in declarations):
            item = min(declarations, key=lambda value: (value["path"], value["line"]))
            message = f"{item['name']} can run scripts ({program.launch_path(usr)}) and needs {MARK} on its declaration"
            findings.append(Finding(item["path"], item["line"], "error", MISSING_MARK, message, item["name"]))

    if not partial:
        for _usr, item in redundant_marks(program):
            advice = f"in this build; remove {MARK} from its declaration unless {' or '.join(unbuilt)} needs it" if unbuilt else f"; remove {MARK} from its declaration"
            message = f"{item['name']} runs no script{' ' if unbuilt else ''}{advice}"
            findings.append(Finding(item["path"], item["line"], "info" if unbuilt else "error", REDUNDANT_MARK, message, item["name"]))

    return findings


def callback_findings(program: Program) -> list[Finding]:
    """A callback declared ``FO_NO_SCRIPTS`` must get code that cannot run scripts."""

    findings = []

    for function in program.functions.values():
        unit = program.units[function["unit"]]
        trees = [function["body"], *(unit.lambdas[key]["body"] for key, owner in unit.owners.items() if owner is function)]

        for node in (item for tree in trees for item in walk(tree)):
            for line, target, value in _quiet_assignments(program, node, function["line"]):
                reason = program.loud_callback(unit, value)

                if reason:
                    message = f"{target} is FO_NO_SCRIPTS, but the callback given to it can run scripts ({reason})"
                    findings.append(Finding(function["path"], line, "error", QUIET_CALLBACK, message))

    return sorted(set(findings), key=lambda item: (item.path, item.line, item.message))


def _quiet_assignments(program: Program, node: tuple, line: int) -> list[tuple[int, str, tuple]]:
    if node[0] == "assign" and isinstance(node[1], tuple) and node[1][0] == "member" and node[1][3]:
        return [(line, node[1][1], node[2])]
    if node[0] != "call":
        return []
    if node[2] == "operator=" and isinstance(node[4], tuple) and node[4][0] == "member" and node[4][3] and node[5]:
        return [(node[6], node[4][1], node[5][0])]

    marks = program.parameter_marks(node[1], "no_scripts")
    return [(node[6], f"argument {index + 1} of {node[2]}", node[5][index]) for index in sorted(marks) if index < len(node[5]) and node[5][index] is not None]


def entity_findings(program: Program) -> list[Finding]:
    findings = []

    for function in program.functions.values():
        first: dict[tuple[str, int], Use] = {}

        for use in function_uses(program, function):
            key = (use.root, use.launch.line)

            if key not in first or use.line < first[key].line:
                first[key] = use

        for use in first.values():
            findings.append(Finding(function["path"], use.line, "error", UNCHECKED_ENTITY, describe_use(program, function, use)))

    return findings


def function_uses(program: Program, function: dict) -> list[Use]:
    """Uses in a function and in the lambdas it stores for later, which start with nothing known about their captures."""

    unit = program.units[function["unit"]]
    flow = Flow(program, function).run()
    uses = list(flow.uses)
    visited = flow.visited_lambdas

    for key, owner in unit.owners.items():
        if owner is function and key not in visited:
            deferred = Flow(program, function).run_deferred(key)
            uses.extend(deferred.uses)
            visited |= deferred.visited_lambdas | {key}

    return uses


def describe_use(program: Program, function: dict, use: Use) -> str:
    entity = use.root.split("@")[0]

    if use.root.endswith("[]"):
        entity = f"an element of {entity}"
    elif "." in use.root:
        entity = f"{entity}.{use.root.rsplit('.', maxsplit=1)[-1]}"

    if use.launch.line == 0:
        origin = use.launch.name
    else:
        path = program.launch_path(use.launch.usr) if use.launch.usr else ""
        origin = f"{path if path and path != use.launch.name else use.launch.name} at line {use.launch.line}"

    return f"{function['name']}: {entity} may be destroyed by scripts ({origin}) and is used by {use.what} without a check"


# Suppressions

def apply_suppressions(findings: list[Finding], paths: Iterable[str], read_lines: Callable[[str], list[str]]) -> tuple[list[Finding], list[Finding]]:
    """Drop findings with a written reason on their line or the line above; a reason nobody needs is a finding too."""

    remaining: list[Finding] = []
    suppressed: list[Finding] = []
    reasons: dict[str, dict[int, str]] = defaultdict(dict)
    used: set[tuple[str, int]] = set()

    for path in paths:
        for index, line in enumerate(read_lines(path), start=1):
            position = line.find(SUPPRESSION_MARKER)

            if position >= 0:
                reasons[path][index] = line[position + len(SUPPRESSION_MARKER):].strip()

    for finding in findings:
        line = next((item for item in (finding.line, finding.line - 1) if item in reasons[finding.path]), None)

        if line is None or finding.rule not in (UNCHECKED_ENTITY, QUIET_CALLBACK):
            remaining.append(finding)
            continue

        used.add((finding.path, line))
        suppressed.append(replace(finding, message=f"{finding.message}; reason: {reasons[finding.path][line]}"))

    for path, lines in sorted(reasons.items()):
        for line, reason in sorted(lines.items()):
            if len(reason) < MINIMUM_REASON:
                remaining.append(Finding(path, line, "error", INVALID_SUPPRESSION, f"{SUPPRESSION_MARKER} needs a reason of at least {MINIMUM_REASON} characters"))
            elif (path, line) not in used:
                remaining.append(Finding(path, line, "error", UNUSED_SUPPRESSION, f"{SUPPRESSION_MARKER} covers no finding; remove it"))

    return remaining, suppressed


def _source_line(lines: list[str], line: int) -> str:
    return normalize_code(lines[line - 1]) if 0 < line <= len(lines) else ""


# Placement of FO_RUNS_SCRIPTS

def apply_marks(analysis: Analysis, resolve: Callable[[str], Path]) -> tuple[int, int]:
    """Write the marks that ``mark_findings`` asks for; returns the numbers of added and removed marks."""

    if analysis.partial:
        raise RuntimeError("--mode apply needs every file; drop --unit-pattern")

    edits: dict[str, set[tuple[int, int, bool]]] = defaultdict(set)
    by_hand = []

    for declarations in required_marks(analysis.program).values():
        if not any(item["runs_scripts"] for item in declarations):
            item = min(declarations, key=lambda value: (value["definition"], value["path"], value["line"]))
            edits[item["path"]].add((item["line"], item["column"], True))

            # An attribute cannot stand before a template header
            if item["column"] == 0:
                by_hand.append(f"{item['path']}:{item['line']}: {item['name']}")

    if by_hand:
        raise RuntimeError(f"Write {MARK} before the return type of these templates by hand and repeat:\n  " + "\n  ".join(sorted(by_hand)))

    # A backend outside this build may be what the mark serves
    if not analysis.unbuilt:
        for _usr, item in redundant_marks(analysis.program):
            edits[item["path"]].add((item["line"], item["column"], False))

    added = removed = 0

    for display, places in edits.items():
        path = resolve(display)
        lines = path.read_bytes().split(b"\n")
        mark = MARK.encode() + b" "

        for line, column, insert in sorted(places, reverse=True):
            text = lines[line - 1]

            if insert:
                lines[line - 1] = text[:column - 1] + mark + text[column - 1:]
                added += 1
            else:
                if text.count(mark) != 1:
                    raise RuntimeError(f"Expected one {MARK} at {display}:{line}")
                lines[line - 1] = text.replace(mark, b"")
                removed += 1

        path.write_bytes(b"\n".join(lines))

    return added, removed


# Self-check

def self_check(program: Program, read_lines: Callable[[str], list[str]]) -> tuple[int, list[Finding]]:
    """Remove the checks after script launches one at a time and report the ones nobody would miss."""

    total = 0
    findings = []

    for function in program.functions.values():
        launches = [node[6] for node in program.immediate_calls(program.units[function["unit"]], function["body"]) if program.is_launch(program.units[function["unit"]], node)]
        checks = [item for item in _checks(function["body"], ()) if any(line <= item[1] for line in launches)]

        if not checks:
            continue

        known = {(use.root, use.launch.line) for use in function_uses(program, function)}
        seen: dict[str, int] = defaultdict(int)

        for path, line in checks:
            total += 1
            text = _source_line(read_lines(function["path"]), line)
            seen[text] += 1
            mutant = {**function, "body": _without(function["body"], path)}

            if {(use.root, use.launch.line) for use in Flow(program, mutant).run().uses} <= known:
                ordinal = f" #{seen[text]}" if seen[text] > 1 else ""
                message = f"{function['name']}: removing this check changes nothing for the analyzer; remove the check or record why it stays"
                findings.append(Finding(function["path"], line, "error", UNNOTICED_REMOVAL, message, f"{function['name']}{ordinal}: {text}"))

    return total, findings


def _checks(node, path: tuple) -> list[tuple[tuple, int]]:
    """Paths of ``if (...IsDestroyed...) leave;`` statements that are not strong assertions."""

    result = []

    if isinstance(node, tuple) and node:
        if node[0] == "if" and node[3] is None and _leaves(node[2]):
            names = {item[2] for item in walk(node[1]) if item[0] == "call"}

            if names & {"IsDestroyed", "IsDestroying"}:
                result.append((path, node[4]))

        for index, child in enumerate(node):
            if isinstance(child, (tuple, list)):
                result.extend(_checks(child, (*path, index)))
    elif isinstance(node, list):
        for index, child in enumerate(node):
            result.extend(_checks(child, (*path, index)))

    return result


def _leaves(node) -> bool:
    if any(item[0] == "call" and item[2] == "report_and_exit" for item in walk(node)):
        return False

    while isinstance(node, tuple) and node[0] == "seq" and node[1]:
        node = node[1][-1]

    if not isinstance(node, tuple):
        return False

    return node[0] in ("ret", "continue", "break") or (node[0] == "expr" and isinstance(node[1], tuple) and node[1][0] == "throw")


def _without(node, path: tuple):
    if not path:
        return ("seq", [])

    copy = list(node)
    copy[path[0]] = _without(node[path[0]], path[1:])
    return tuple(copy) if isinstance(node, tuple) else copy
