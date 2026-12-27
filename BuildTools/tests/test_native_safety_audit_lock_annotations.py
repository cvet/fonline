"""Regression tests for the native lock annotation audit."""

from __future__ import annotations

import subprocess
import sys
import tempfile
from pathlib import Path


BUILDTOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BUILDTOOLS))

from native_safety_audit import lock_annotations as audit  # noqa: E402
from native_safety_audit import scope  # noqa: E402


CLI = BUILDTOOLS / "native_safety_audit.py"
ENGINE_ROOT = BUILDTOOLS.parent


def findings(files: dict[str, str]) -> list[str]:
    with tempfile.TemporaryDirectory() as temp_dir:
        root = Path(temp_dir).resolve()

        for relative, text in {"Engine/Source/Common/Empty.h": "", **files}.items():
            path = root / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8")

        scopes = ["SourceExt"] if (root / "SourceExt").is_dir() else []
        context = scope.create_context(root, root / "Engine", scopes, None)
        sources, stale = audit.source_files(context)
        assert stale == []

        return [f"{finding.file}:{finding.line}: {finding.message.split(';')[0]}" for finding in audit.analyze(sources)[0]]


def test_mutex_without_an_attribute_is_reported() -> None:
    source = "class Cache\n{\n    mutable mutex _locker {};\n    int32_t _count {}; // FO_TSA_GUARDED_BY(_locker)\n};\n"

    assert findings({"Engine/Source/Common/Cache.h": source}) == ["Engine/Source/Common/Cache.h:3: no FO_TSA_* attribute names mutex _locker"]


def test_guarded_data_and_locked_functions_satisfy_the_audit() -> None:
    source = (
        "class Cache\n{\n"
        "    void Refill() FO_TSA_REQUIRES(_fillLocker);\n"
        "    mutex _countLocker {};\n"
        "    int32_t _count FO_TSA_GUARDED_BY(_countLocker) {};\n"
        "    shared_mutex _fillLocker FO_TSA_ACQUIRED_BEFORE(_countLocker) {};\n"
        "};\n"
    )

    assert findings({"Engine/Source/Common/Cache.h": source}) == []


def test_the_paired_source_file_counts() -> None:
    files = {
        "Engine/Source/Common/Cache.h": "class Cache\n{\n    static mutex _locker;\n};\n",
        "Engine/Source/Common/Cache.cpp": "mutex Cache::_locker {};\nstatic void Fill() FO_TSA_REQUIRES(Cache::_locker);\n",
    }

    assert findings(files) == []


def test_every_engine_mutex_type_is_audited() -> None:
    for mutex_type in ("mutex", "recursive_mutex", "shared_mutex", "atomic_mutex"):
        assert findings({"Engine/Source/Common/Cache.cpp": f"static {mutex_type} Locker {{}};\n"}) == [
            f"Engine/Source/Common/Cache.cpp:1: no FO_TSA_* attribute names {mutex_type} Locker"]


def test_standard_locks_are_allowed_only_below_the_wrappers() -> None:
    source = "static std::mutex Locker {};\nstatic void Fill()\n{\n    std::scoped_lock locker {Locker};\n}\n"

    assert findings({
        "Engine/Source/Common/Cache.cpp": source,
        "Engine/Source/Essentials/Log.cpp": source,
        "Engine/Source/Scripting/Native/Sdk/Sdk.h": source,
        "Engine/Source/Tests/Test_Cache.cpp": source,
        "SourceExt/Cache.cpp": source,
        "SourceExt/Test_Cache.cpp": source,
    }) == [
        "Engine/Source/Common/Cache.cpp:1: std::mutex is invisible to the thread safety analysis",
        "Engine/Source/Common/Cache.cpp:4: std::scoped_lock is invisible to the thread safety analysis",
        "SourceExt/Cache.cpp:1: std::mutex is invisible to the thread safety analysis",
        "SourceExt/Cache.cpp:4: std::scoped_lock is invisible to the thread safety analysis",
    ]


def test_names_in_comments_strings_and_parameters_are_not_declarations() -> None:
    source = 'static void Fill(mutex& locker);\n// mutex Locker {};\nstatic const char* TEXT {"std::mutex Locker {};"};\n'

    assert findings({"Engine/Source/Common/Cache.cpp": source}) == []


def test_engine_sources_pass() -> None:
    result = subprocess.run([sys.executable, str(CLI), "lock-annotations"], cwd=ENGINE_ROOT, capture_output=True, check=False, text=True)

    assert result.returncode == 0, result.stdout + result.stderr
    assert "0 violation(s), 0 error(s)" in result.stdout
