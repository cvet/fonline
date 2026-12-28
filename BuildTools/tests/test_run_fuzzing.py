"""Regression tests for the fuzzing runner with a scripted stand-in for the fuzzing application."""

from __future__ import annotations

import sys
from pathlib import Path

import pytest


BUILDTOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BUILDTOOLS))

import run_fuzzing  # noqa: E402


APPLICATION = """#!{python}
import os, sys
from pathlib import Path
arguments = sys.argv[1:]
if "--list-targets" in arguments:
    print({targets!r})
    sys.exit(0)
target = next(argument[len("--target="):] for argument in arguments if argument.startswith("--target="))
Path(arguments[-1], "input").write_text(" ".join(arguments[:-1]) + " " + os.environ["UBSAN_OPTIONS"])
print("stat::number_of_executed_units: " + {executed}[target])
sys.exit({codes}.get(target, 0))
"""


@pytest.fixture
def make_application(tmp_path: Path):
    if sys.platform == "win32":
        pytest.skip("the stand-in application is a script with an interpreter line")

    def make(targets: str = "Parser\nReader", executed: dict[str, str] | None = None, codes: dict[str, int] | None = None) -> Path:
        path = tmp_path / "Fuzzing"
        path.write_text(APPLICATION.format(python=sys.executable, targets=targets, executed=executed or {"Parser": "10", "Reader": "20"}, codes=codes or {}))
        path.chmod(0o755)
        return path

    return make


def run(application: Path, tmp_path: Path, *arguments: str) -> int:
    return run_fuzzing.main(["--binary", str(application), "--work-dir", str(tmp_path / "Work"), "--seconds", "5", *arguments])


def test_every_target_runs_with_its_own_corpus(make_application, tmp_path, monkeypatch, capsys) -> None:
    monkeypatch.delenv("UBSAN_OPTIONS", raising=False)

    assert run(make_application(), tmp_path) == 0
    assert capsys.readouterr().out == "Parser: 10 inputs, no findings\nReader: 20 inputs, no findings\n"

    for target in ("Parser", "Reader"):
        used = (tmp_path / "Work" / "Corpus" / target / "input").read_text()
        assert f"--target={target} " in used
        assert "-max_total_time=5" in used
        assert "halt_on_error=1" in used


def test_a_finding_fails_the_run_and_names_the_target(make_application, tmp_path, capsys) -> None:
    assert run(make_application(codes={"Reader": 77}), tmp_path) == 1

    output = capsys.readouterr().out
    assert "Parser: 10 inputs, no findings" in output
    assert "Reader: FAILED with exit code 77" in output
    assert "Fuzzing failed: Reader." in output


def test_a_run_without_inputs_fails(make_application, tmp_path, capsys) -> None:
    assert run(make_application(executed={"Parser": "0", "Reader": "20"}), tmp_path) == 1
    assert "Fuzzing failed: Parser." in capsys.readouterr().out


def test_only_the_named_target_runs(make_application, tmp_path, capsys) -> None:
    assert run(make_application(), tmp_path, "--target", "Reader") == 0
    assert capsys.readouterr().out == "Reader: 20 inputs, no findings\n"


def test_unknown_target_and_unusable_binary_are_usage_errors(make_application, tmp_path) -> None:
    with pytest.raises(SystemExit) as error:
        run(make_application(), tmp_path, "--target", "Missing")

    assert error.value.code == 2
    assert run(tmp_path / "Missing", tmp_path) == 2
    assert run(make_application(targets=""), tmp_path) == 2
