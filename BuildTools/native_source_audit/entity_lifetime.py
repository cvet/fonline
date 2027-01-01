"""Compile-time proof that server code uses an entity only in a state that allows it.

The audit parses every native file that handles server entities with libclang (``entity_lifetime_ast.py``, one process
per file), derives who can run scripts, and follows each function path by path.  It proves four things in turn: that the
lock of an entity is held whenever its data are used (``entity_lifetime_locks.py``), that the entity is not destroyed then
(``entity_lifetime_flow.py``), that nothing new is given to one that is being destroyed
(``entity_lifetime_destruction.py``), and that nobody goes on along a reference into the data of an entity after they may
have changed (``entity_lifetime_views.py``).

These proofs rely on others.  The lock of an entity covers what its lists name, so ``entity_lifetime_holders.py`` compares
the lists with the holders that the locks go by.  An entity can only be asked whether it has ended while it is in memory,
which ``entity_lifetime_memory.py`` checks for whatever names it for long.  Scripts that the engine runs in the middle of
its own work change nothing (``entity_lifetime_bans.py``), and a callback that promises to run none keeps its word
(``entity_lifetime_promises.py``).

What no proof follows says so in the code: ``entity_lifetime_trust.py`` checks the marks of the functions that the proofs take
at their word, and allows nobody else to count references by hand.  A file that cannot be parsed fails the audit: an unread
file would look like a clean one.  So does code inside a file that no proof can follow, which ``entity_lifetime_unfollowed.py``
reports.  Whether the proofs would miss the code that they rely on tells ``entity_lifetime_self_check.py``.

The audit has no list of exceptions.  Whatever stays against its advice has a comment with the reason at its place.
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
from typing import Callable, Collection, Iterable, Mapping, NamedTuple, Sequence

from native_source_audit.clang_support import MINIMUM_CLANG_MAJOR, ToolMissing
from native_source_audit.common import PROJECT_KEY_PREFIX, AuditContext, Finding, normalize_code
from native_source_audit.entity_lifetime_bans import ban_findings
from native_source_audit.entity_lifetime_callbacks import callback_mark_findings, settle_callbacks
from native_source_audit.entity_lifetime_cover import cover_findings
from native_source_audit.entity_lifetime_destruction import DestructionProof, destruction_findings
from native_source_audit.entity_lifetime_flow import FUNCTION_OBJECTS, Flow, Program, Use
from native_source_audit.entity_lifetime_holders import holder_findings
from native_source_audit.entity_lifetime_lock_findings import lock_findings
from native_source_audit.entity_lifetime_locks import LockProof
from native_source_audit.entity_lifetime_memory import is_outside, memory_findings
from native_source_audit.entity_lifetime_promises import QUIET_CALLBACK, promise_findings
from native_source_audit.entity_lifetime_trust import named_assumptions, trust_findings, unfounded_findings
from native_source_audit.entity_lifetime_unfollowed import unfollowed_findings
from native_source_audit.entity_lifetime_views import view_findings


NAME = "entity-lifetime"
SUPPRESSION_MARKER = "FO_LTA_SUPPRESS:"
MARK = "FO_LTA_RUNS_SCRIPTS"
ANALYSIS_DEFINE = "FO_LTA_ENABLED"
CONFIGURATION = "RelWithDebInfo"

UNCHECKED_ENTITY = "UncheckedEntityAfterScripts"
MISSING_MARK = "MissingRunsScriptsMark"
REDUNDANT_MARK = "RedundantRunsScriptsMark"
INVALID_SUPPRESSION = "InvalidLifetimeSuppression"
UNUSED_SUPPRESSION = "UnusedLifetimeSuppression"
STRAY_LAMBDA = "LambdaOutsideFunction"

MARKS_HEADER = "Source/Common/Common.h"  # Where the marks are defined
WORKER = Path(__file__).resolve().parent / "entity_lifetime_ast.py"
INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]+"([^"]+)"', re.MULTILINE)
SERVES_ENTITY_CODE = re.compile(rf"\bFO_LTA_ENTITY_STORAGE\b|\b(?:{'|'.join(sorted(FUNCTION_OBJECTS))})\s*<")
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
    unbuilt: list[str]
    partial: bool
    findings: list[Finding] = field(default_factory=list)
    suppressed: list[Finding] = field(default_factory=list)
    destruction: DestructionProof | None = None
    assumptions: set[str] = field(default_factory=set)  # Those that the marks in the sources of the Engine name
    marks_header: str = MARKS_HEADER


class Note(NamedTuple):
    """A comment that gives the reason for a line of code."""

    line: int
    covers: int
    reason: str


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
            if key.count("/") == 2 and ("Entity.h" in _reach(includes, path.name) or _serves_entity_code(path)):
                result.append(path)
        elif not key.startswith("Source/Tests/") and ("ServerEntity.h" in _reach(includes, path.name) or (key.startswith(PROJECT_KEY_PREFIX) and _knows_entities(_reach(includes, path.name)))):
            result.append(path)
        elif not key.startswith(("Source/", PROJECT_KEY_PREFIX)):
            raise RuntimeError(f"Unknown location of a native source: {key}")

    return result


def _knows_entities(headers: Collection[str]) -> bool:
    """Whether a file of the project can get entities of the server although it knows none of their classes."""

    return "Entity.h" in headers and "ClientEntity.h" not in headers


def _serves_entity_code(path: Path) -> bool:
    """Whether a file that knows nothing of entities keeps their data in a class or decides when the callbacks of its callers run."""

    header = path.with_suffix(".h")
    return header.is_file() and SERVES_ENTITY_CODE.search(header.read_text(encoding="utf-8-sig")) is not None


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
    units, unbuilt = without_unbuilt_units(context, select_units(context), commands)
    selected = [path for path in units if unit_pattern is None or re.search(unit_pattern, context.display_path(path))]

    if not selected:
        raise RuntimeError(f"No source that handles entities matches {unit_pattern!r}" if units else "No source that handles entities in the scopes")

    responses = parse_units(context, selected, commands, libclang=libclang, jobs=jobs, timeout=timeout)
    analysis = build_analysis(responses, partial=len(selected) != len(units))
    analysis.unbuilt = unbuilt
    analysis.marks_header = context.display_path(context.engine_root / MARKS_HEADER)

    # A build may leave code with a mark out
    for path in (context.engine_root / "Source").rglob("*"):
        if path.suffix in (".h", ".cpp"):
            analysis.assumptions |= named_assumptions(path.read_text(encoding="utf-8-sig", errors="replace"))

    return analysis


def build_analysis(responses: dict[str, dict], *, partial: bool) -> Analysis:
    sys.setrecursionlimit(max(sys.getrecursionlimit(), 10000))
    program = Program()

    for path in sorted(responses):
        program.add(path, responses[path])

    program.finish()

    # Only the bodies of the callees tell which callbacks run at once, so a run over some files has to believe the marks
    if not partial:
        settle_callbacks(program)

    program.compute_effects()
    program.find_record_fields()
    program.derive(LockProof(program), partial=partial)
    analysis = Analysis(program, sorted(responses), [], partial)

    if not partial:
        analysis.destruction = DestructionProof(program)

    return analysis


def check(analysis: Analysis, read_lines: Callable[[str], list[str]]) -> None:
    """Fill ``analysis.findings`` with every rule and apply the suppressions written in the sources."""

    program = analysis.program
    uses = entity_findings(program)
    findings = [
        *mark_findings(program, analysis.partial, analysis.unbuilt), *promise_findings(program), *callback_mark_findings(program),
        *stray_findings(program), *uses, *cover_findings(program, analysis.partial), *memory_findings(program),
        *trust_findings(program, read_lines), *unfollowed_findings(program, analysis.partial),
    ]

    # Locks are taken and states are asked in one file and needed in another, so only the whole program can prove them
    if analysis.destruction is not None:
        findings.extend((*lock_findings(program), *holder_findings(program), *ban_findings(program), *destruction_findings(analysis.destruction), *view_findings(program)))

    # Instances of a template repeat what is said about its source
    paths = {item["path"] for item in program.functions.values()} | {item.path for item in findings}
    findings, analysis.suppressed = apply_suppressions(list(dict.fromkeys(findings)), sorted(paths), read_lines)
    analysis.findings = first_uses(findings, uses)
    analysis.findings = [
        item if item.code else replace(item, code=_source_line(read_lines(item.path), item.line)) for item in analysis.findings
    ]
    analysis.findings.extend(unfounded_findings(analysis.assumptions, analysis.marks_header))


def required_marks(program: Program) -> dict[str, list[dict]]:
    """Header declarations that must carry the mark: overrides take it from the declaration they override, and code outside the proofs has none."""

    return {
        usr: declarations
        for usr in program.effects
        if not program.bases.get(usr) and (declarations := [item for item in program.header_declarations(usr) if not is_outside(item["path"])])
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


def stray_findings(program: Program) -> list[Finding]:
    """The analysis starts at functions, so nobody would read a lambda that initializes a field or a global variable."""

    message = "a lambda outside a function is not analyzed; create it in a function or a constructor"
    return [Finding(path, line, "error", STRAY_LAMBDA, message) for path, line in sorted(program.stray_lambdas)]


def entity_findings(program: Program) -> dict[Finding, tuple]:
    """Every use of an entity that may be destroyed, with the function, the entity and the launch that one question would do for."""

    findings = {}

    for function in program.functions.values():
        for use in sorted((use for flow in function_flows(program, function) for use in flow.uses), key=lambda item: item.line):
            finding = Finding(function["path"], use.line, "error", UNCHECKED_ENTITY, describe_use(program, function, use))
            findings.setdefault(finding, (function["usr"], use.root, use.launch.line))

    return findings


def first_uses(findings: list[Finding], uses: Mapping[Finding, tuple]) -> list[Finding]:
    """Findings without the later uses of an entity whose first one is among them: one question makes all of them right."""

    first: dict[tuple, Finding] = {}

    for finding in findings:
        if finding in uses:
            known = first.setdefault(uses[finding], finding)
            first[uses[finding]] = finding if finding.line < known.line else known

    return [finding for finding in findings if finding not in uses or first[uses[finding]] is finding]


def function_flows(program: Program, function: dict) -> list[Flow]:
    """The passes over a function and over the lambdas it stores for later, which start with nothing known about their captures."""

    unit = program.units[function["unit"]]
    flows = [program.flow(function).run()]
    visited = flows[0].visited_lambdas

    for key in unit.later(function, visited):
        flows.append(program.flow(function).run_deferred(key))
        visited |= flows[-1].visited_lambdas | {key}

    return flows


def describe_use(program: Program, function: dict, use: Use) -> str:
    entity = use.root.split("@")[0]

    if use.root.endswith("[]"):
        entity = f"an element of {entity}"
    elif "." in use.root:
        entity = f"{entity}.{use.root.rsplit('.', maxsplit=1)[-1]}"

    if use.launch.is_place:
        return f"{function['name']}: {entity} comes from {use.launch.name}, which may lead to a destroyed entity, and is used by {use.what} without a check"
    if use.launch.line == 0:
        origin = use.launch.name
    else:
        path = program.launch_path(use.launch.usr) if use.launch.usr else ""
        origin = f"{path if path and path != use.launch.name else use.launch.name} at line {use.launch.line}"

    return f"{function['name']}: {entity} may be destroyed meanwhile ({origin}) and is used by {use.what} without a check"


# Suppressions

def apply_suppressions(findings: list[Finding], paths: Iterable[str], read_lines: Callable[[str], list[str]]) -> tuple[list[Finding], list[Finding]]:
    """Drop findings with a written reason after their code, or on a line of its own before it; a reason nobody needs is a finding too."""

    remaining: list[Finding] = []
    suppressed: list[Finding] = []
    notes = {path: read_notes(read_lines(path), SUPPRESSION_MARKER) for path in paths}
    reasons: dict[str, dict[int, str]] = defaultdict(dict, {path: {item.line: item.reason for item in items} for path, items in notes.items()})
    places: dict[str, dict[int, int]] = defaultdict(dict, {path: {item.covers: item.line for item in items} for path, items in notes.items()})  # Lines of code with the lines of their reasons
    used: set[tuple[str, int]] = set()
    refused: dict[tuple[str, int], str] = {}  # Reasons for findings that nobody can suppress, with the rule

    for finding in findings:
        line = places[finding.path].get(finding.line)

        if line is None or finding.rule not in (UNCHECKED_ENTITY, QUIET_CALLBACK):
            remaining.append(finding)
            refused.setdefault((finding.path, line or 0), finding.rule)
            continue

        used.add((finding.path, line))
        suppressed.append(replace(finding, message=f"{finding.message}; reason: {reasons[finding.path][line]}"))

    for path, lines in sorted(reasons.items()):
        for line, reason in sorted(lines.items()):
            if len(reason) < MINIMUM_REASON:
                remaining.append(Finding(path, line, "error", INVALID_SUPPRESSION, f"{SUPPRESSION_MARKER} needs a reason of at least {MINIMUM_REASON} characters"))
            elif (path, line) not in used:
                rule = refused.get((path, line))
                problem = f"has no effect on {rule}; change the code instead and" if rule else "covers no finding;"
                remaining.append(Finding(path, line, "error", UNUSED_SUPPRESSION, f"{SUPPRESSION_MARKER} {problem} remove it"))

    return remaining, suppressed


def read_notes(lines: list[str], marker: str) -> list[Note]:
    """The comments with a marker: each stands after its code, or on a line of its own before it."""

    found = [(index, line, line.find(marker)) for index, line in enumerate(lines, start=1)]
    return [
        Note(index, index if line[:position].strip(" \t/") else _next_code(lines, index), line[position + len(marker):].strip())
        for index, line, position in found if position >= 0
    ]


def _next_code(lines: list[str], index: int) -> int:
    """The number of the first line after another one that is neither empty nor a comment."""

    return next((number for number, line in enumerate(lines[index:], start=index + 1) if line.strip() and not line.strip().startswith("//")), index)


def _source_line(lines: list[str], line: int) -> str:
    return normalize_code(lines[line - 1]) if 0 < line <= len(lines) else ""


# Placement of FO_LTA_RUNS_SCRIPTS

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
