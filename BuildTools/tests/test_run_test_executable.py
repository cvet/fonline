from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess

import pytest

from _timeouts import CMAKE_TIMEOUT_SECONDS


ENGINE = Path(__file__).resolve().parents[2]
CMAKE = shutil.which('cmake')
pytestmark = pytest.mark.skipif(CMAKE is None, reason='CMake is required')
SKIPPED_SUMMARY = (
    'test cases:     856 |     855 passed | 1 skipped\n'
    'assertions: 1739404 | 1739404 passed\n\n'
)


def run_runner(tmp_path: Path, executable: Path, shard_count: str | None) -> subprocess.CompletedProcess[str]:
    env = dict(os.environ)
    env.pop('FO_TEST_SHARD_COUNT', None)

    if shard_count is not None:
        env['FO_TEST_SHARD_COUNT'] = shard_count

    return subprocess.run(
        [
            CMAKE,
            f'-DTEST_EXECUTABLE={executable.as_posix()}',
            f'-DTEST_WORKING_DIRECTORY={tmp_path.as_posix()}',
            f'-DTEST_LOG={(tmp_path / "test.log").as_posix()}',
            '-P',
            (ENGINE / 'BuildTools/cmake/RunTestExecutable.cmake').as_posix(),
        ],
        capture_output=True,
        text=True,
        encoding='utf-8',
        errors='replace',
        timeout=CMAKE_TIMEOUT_SECONDS,
        env=env,
    )


@pytest.mark.parametrize(('output', 'exit_code', 'accepted'), [
    ('All tests passed (1 assertion in 1 test case)\n', 0, True),
    (SKIPPED_SUMMARY, 0, True),
    ('test cases:    770 |    769 passed | 1 skipped\nassertions: 745228 | 745228 passed\n', 0, True),
    (SKIPPED_SUMMARY.replace('\n', '\r\n'), 0, True),
    ('test cases: 2 | 1 passed | 1 failed\nassertions: 2 | 1 passed | 1 failed\n', 0, False),
    ('test cases: 2 | 2 skipped\nassertions: - none -\n', 0, False),
    (SKIPPED_SUMMARY.replace('855 passed', '854 passed'), 0, False),
    (SKIPPED_SUMMARY.replace('1739404 passed', '1739403 passed'), 0, False),
    ('No tests ran\n', 0, False),
    ('', 0, False),
    ('All tests passed (1 assertion in 1 test case)\n', 42, False),
])
def test_runner_requires_successful_exit_and_complete_catch_summary(
    tmp_path: Path, output: str, exit_code: int, accepted: bool,
) -> None:
    output_file = tmp_path / 'stdout.txt'
    output_file.write_bytes(output.encode('utf-8'))

    if os.name == 'nt':
        executable = tmp_path / 'producer.cmd'
        executable.write_text(f'@echo off\ntype stdout.txt\nexit /b {exit_code}\n', encoding='utf-8')
    else:
        executable = tmp_path / 'producer.sh'
        executable.write_text(f'#!/bin/sh\ncat stdout.txt\nexit {exit_code}\n', encoding='utf-8')
        executable.chmod(0o700)

    result = run_runner(tmp_path, executable, None)

    assert (result.returncode == 0) is accepted, result.stdout + result.stderr
    assert (tmp_path / 'test.log').read_bytes() == output_file.read_bytes()


@pytest.mark.skipif(os.name == 'nt', reason='The fake test executable is a POSIX shell script')
def test_shard_count_runs_every_shard_in_a_process_of_its_own(tmp_path: Path) -> None:
    executable = tmp_path / 'sharded.sh'
    executable.write_text(
        '#!/bin/sh\n'
        'echo "$@" >> invocations.txt\n'
        "printf '%s\\n' \"All tests passed (1 assertion in 1 test case) shard $4\"\n",
        encoding='utf-8',
    )
    executable.chmod(0o755)

    result = run_runner(tmp_path, executable, '3')

    output = result.stdout + result.stderr
    assert result.returncode == 0, output
    invocations = (tmp_path / 'invocations.txt').read_text(encoding='utf-8').splitlines()
    seed = invocations[0].rpartition(' ')[2]
    assert seed.isdigit() and 0 < int(seed) < 2 ** 32
    # Shards that shuffle with different seeds overlap and leave tests out
    assert invocations == [
        f'--shard-count 3 --shard-index 0 --rng-seed {seed}',
        f'--shard-count 3 --shard-index 1 --rng-seed {seed}',
        f'--shard-count 3 --shard-index 2 --rng-seed {seed}',
    ]
    for shard_index in range(3):
        assert (tmp_path / f'test-shard{shard_index}.log').is_file()
        assert f'shard {shard_index}' in output


@pytest.mark.skipif(os.name == 'nt', reason='The fake test executable is a POSIX shell script')
def test_a_shard_without_a_catch2_summary_fails_the_run(tmp_path: Path) -> None:
    executable = tmp_path / 'partial.sh'
    executable.write_text(
        '#!/bin/sh\n'
        'if [ "$4" = "1" ]; then echo "no summary"; exit 0; fi\n'
        "printf '%s\\n' 'All tests passed (1 assertion in 1 test case)'\n",
        encoding='utf-8',
    )
    executable.chmod(0o755)

    result = run_runner(tmp_path, executable, '2')

    output = result.stdout + result.stderr
    assert result.returncode != 0, output
    assert 'without a Catch2 summary' in output
    assert 'test-shard1.log' in output


def test_invalid_shard_count_is_rejected(tmp_path: Path) -> None:
    result = run_runner(tmp_path, tmp_path / 'never-started', '0')

    assert result.returncode != 0
    assert 'FO_TEST_SHARD_COUNT must be a positive integer' in result.stdout + result.stderr
