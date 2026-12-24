"""Check that every native lock takes part in the Clang Thread Safety Analysis.

The analysis reports nothing about a mutex that no declaration mentions, and the
standard locks carry no annotations at all, so both silently leave their data
unchecked. The audit rejects a mutex that no ``FO_TSA_*`` attribute names in its
own file or the paired header or source, and every ``std::`` mutex and lock
outside the layers that cannot use the Engine wrappers.
"""

from __future__ import annotations

import dataclasses
import re
from pathlib import Path

from .cpp_parser import build_masks, line_offsets, offset_to_line
from .scope import ENGINE_ORIGIN, AuditContext, SourceFile, engine_files, project_files


SUFFIXES = (".h", ".hpp", ".inl", ".cpp")
ENGINE_DIRECTORIES = (("Source", SUFFIXES),)
# Essentials holds the wrappers and the code below them; the SDK header compiles inside script modules without the Engine
STANDARD_LOCK_DIRECTORIES = ("Source/Essentials/", "Source/Scripting/Native/Sdk/")

STANDARD_LOCK_RE = re.compile(
    r"\bstd\s*::\s*((?:recursive_|shared_|timed_|recursive_timed_|shared_timed_)?mutex|lock_guard|unique_lock|scoped_lock|shared_lock)\b")
MUTEX_RE = re.compile(
    r"(?:^|(?<=[;{}\n]))[ \t]*(?:(?:static|mutable|inline|thread_local)\s+)*(?:fo\s*::\s*)?"
    r"(?P<type>(?:recursive_|shared_|atomic_)?mutex)\s+(?P<name>[A-Za-z_]\w*)\s*(?=[;{=]|FO_TSA_)", re.MULTILINE)
ATTRIBUTE_RE = re.compile(r"\bFO_TSA_[A-Z_]+\s*\(")
IDENTIFIER_RE = re.compile(r"[A-Za-z_]\w*")


@dataclasses.dataclass(frozen=True)
class Finding:
    file: str
    line: int
    message: str


def is_test(unit_path: str) -> bool:
    return unit_path.startswith("Source/Tests/") or unit_path.rsplit("/", 1)[-1].startswith("Test_")


def source_files(context: AuditContext) -> tuple[list[SourceFile], list[str]]:
    files = engine_files(context, ENGINE_DIRECTORIES, is_test)
    extra, stale = project_files(context, SUFFIXES, is_test)

    return files + extra, stale


def attribute_names(code: str) -> set[str]:
    """Return every identifier written in the arguments of a thread-safety attribute."""

    names: set[str] = set()

    for match in ATTRIBUTE_RE.finditer(code):
        depth = 1
        end = match.end()

        while end < len(code) and depth > 0:
            depth += {"(": 1, ")": -1}.get(code[end], 0)
            end += 1

        names.update(IDENTIFIER_RE.findall(code[match.end():end - 1]))

    return names


def companions(path: Path) -> list[Path]:
    return [path.with_suffix(suffix) for suffix in SUFFIXES if suffix != path.suffix and path.with_suffix(suffix).is_file()]


def analyze(files: list[SourceFile]) -> tuple[list[Finding], int]:
    """Return the findings and the number of audited mutexes."""

    code_by_path: dict[Path, str] = {}

    def code_of(path: Path) -> str:
        if path not in code_by_path:
            code_by_path[path] = build_masks(path.read_text(encoding="utf-8"))[0]

        return code_by_path[path]

    findings: list[Finding] = []
    mutexes = 0

    for source in files:
        code = code_of(source.path)
        offsets = line_offsets(code)

        if source.origin != ENGINE_ORIGIN or not source.unit_path.startswith(STANDARD_LOCK_DIRECTORIES):
            for match in STANDARD_LOCK_RE.finditer(code):
                findings.append(Finding(source.display, offset_to_line(offsets, match.start()) + 1,
                                        f"std::{match.group(1)} is invisible to the thread safety analysis; use the Engine wrapper from Threading.h"))

        declarations = list(MUTEX_RE.finditer(code))

        if not declarations:
            continue

        names = attribute_names(code).union(*(attribute_names(code_of(path)) for path in companions(source.path)))
        mutexes += len(declarations)

        for match in declarations:
            if match.group("name") not in names:
                findings.append(Finding(source.display, offset_to_line(offsets, match.start("name")) + 1,
                                        f"no FO_TSA_* attribute names {match.group('type')} {match.group('name')}; annotate the data or the functions it protects"))

    return sorted(findings, key=lambda finding: (finding.file, finding.line)), mutexes


def run(context: AuditContext) -> int:
    """Audit the Engine scope plus the project scopes; return the process exit code."""

    files, errors = source_files(context)
    findings, mutexes = analyze(files)

    for finding in findings:
        print(f"{finding.file}:{finding.line}: error: {finding.message}")

    for message in errors:
        print(f"error: {message}")

    print(f"lock-annotations audit: {len(files)} files, {mutexes} mutexes, {len(findings)} violation(s), {len(errors)} error(s)")

    return 1 if findings or errors else 0
