#!/usr/bin/python3
"""Run every libFuzzer target of the fuzzing application for a fixed time.

The targets run side by side, each with its own corpus directory that later runs
continue from. An input that breaks a target is written to the artifact directory;
replay it with ``<binary> --target=<name> <input>``.
Exit codes: 0 no findings, 1 a target failed, 2 invalid command line or binary.
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path


TARGET_NAME_RE = re.compile(r"[A-Za-z][A-Za-z0-9]*")
# A parser that needs seconds or gigabytes for a few kilobytes is a denial of service, so both limits are findings
MAX_INPUT_BYTES = 4096
INPUT_TIMEOUT_SECONDS = 10
MEMORY_LIMIT_MB = 2048
# Loading the corpus and shutting down come on top of the fuzzing time
PROCESS_GRACE_SECONDS = 300
REPORT_TAIL_LINES = 60
# By default the undefined behavior sanitizer prints a report and lets the process succeed
SANITIZER_ENVIRONMENT = {"UBSAN_OPTIONS": "halt_on_error=1:print_stacktrace=1"}


def list_targets(binary: Path) -> list[str]:
    result = subprocess.run([str(binary), "--list-targets"], capture_output=True, check=True, text=True, timeout=60)
    targets = result.stdout.split()

    if not targets or not all(TARGET_NAME_RE.fullmatch(target) for target in targets):
        raise ValueError(f"unexpected target list from {binary}: {result.stdout!r}")

    return targets


def build_command(binary: Path, target: str, corpus: Path, artifacts: Path, seconds: int) -> list[str]:
    return [
        str(binary),
        f"--target={target}",
        f"-max_total_time={seconds}",
        f"-max_len={MAX_INPUT_BYTES}",
        f"-timeout={INPUT_TIMEOUT_SECONDS}",
        f"-rss_limit_mb={MEMORY_LIMIT_MB}",
        f"-artifact_prefix={artifacts}/{target}-",
        "-print_final_stats=1",
        # Naming new functions resolves symbols, and one lookup in a sanitizer build takes most of a minute
        "-print_funcs=0",
        str(corpus),
    ]


def run_target(binary: Path, target: str, work_dir: Path, seconds: int) -> tuple[str, int, str]:
    corpus = work_dir / "Corpus" / target
    artifacts = work_dir / "Artifacts"
    corpus.mkdir(parents=True, exist_ok=True)
    artifacts.mkdir(parents=True, exist_ok=True)

    try:
        result = subprocess.run(build_command(binary, target, corpus, artifacts, seconds), env={**SANITIZER_ENVIRONMENT, **os.environ},
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False, text=True, errors="replace",
                                timeout=seconds + PROCESS_GRACE_SECONDS)
    except subprocess.TimeoutExpired:
        return target, 1, f"the process did not stop {PROCESS_GRACE_SECONDS} seconds after its fuzzing time"

    return target, result.returncode, result.stdout


def create_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="run_fuzzing.py", description="Run every libFuzzer target of the fuzzing application for a fixed time.")
    parser.add_argument("--binary", type=Path, required=True, help="fuzzing application")
    parser.add_argument("--work-dir", type=Path, required=True, help="directory for the corpora, the logs and the inputs that break a target")
    parser.add_argument("--seconds", type=int, default=60, help="fuzzing time of each target (default: 60)")
    parser.add_argument("--target", action="append", default=[], help="run only this target (repeatable)")
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = create_parser()
    args = parser.parse_args(argv)

    if args.seconds <= 0:
        parser.error("--seconds must be positive")

    binary = args.binary.resolve()
    work_dir = args.work_dir.resolve()

    try:
        targets = list_targets(binary)
    except (OSError, subprocess.SubprocessError, ValueError) as exception:
        print(f"error: {exception}", file=sys.stderr)
        return 2

    unknown = sorted(set(args.target) - set(targets))

    if unknown:
        parser.error(f"unknown target: {', '.join(unknown)} (known: {', '.join(targets)})")

    selected = args.target or targets
    failed = []

    with ThreadPoolExecutor(max_workers=len(selected)) as executor:
        for target, code, output in executor.map(lambda target: run_target(binary, target, work_dir, args.seconds), selected):
            log = work_dir / f"{target}.log"
            log.write_text(output, encoding="utf-8")
            executed = re.search(r"stat::number_of_executed_units:\s*(\d+)", output)

            # A run that executed nothing proves nothing, whatever its exit code
            if code != 0 or executed is None or int(executed.group(1)) == 0:
                failed.append(target)
                print("\n".join(output.splitlines()[-REPORT_TAIL_LINES:]))
                print(f"{target}: FAILED with exit code {code}. Full output: {log}")
            else:
                print(f"{target}: {executed.group(1)} inputs, no findings")

    if failed:
        print(f"Fuzzing failed: {', '.join(failed)}. Inputs: {work_dir / 'Artifacts'}")
        return 1

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
