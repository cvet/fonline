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


def run_runner(
    tmp_path: Path, executable: Path, shard_count: str | None, shard_jobs: str | None = None,
) -> subprocess.CompletedProcess[str]:
    env = dict(os.environ)
    env.pop('FO_TEST_SHARD_COUNT', None)
    env.pop('FO_TEST_SHARD_JOBS', None)

    if shard_count is not None:
        env['FO_TEST_SHARD_COUNT'] = shard_count
    if shard_jobs is not None:
        env['FO_TEST_SHARD_JOBS'] = shard_jobs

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


def test_catch2_summary_with_skipped_tests_is_accepted(tmp_path: Path) -> None:
    if os.name == 'nt':
        executable = tmp_path / 'success.bat'
        executable.write_text(
            '@echo off\r\n'
            'echo test cases:    770 ^|    769 passed ^| 1 skipped\r\n'
            'echo assertions: 745228 ^| 745228 passed\r\n',
            encoding='utf-8',
        )
    else:
        executable = tmp_path / 'success.sh'
        executable.write_text(
            '#!/bin/sh\n'
            "printf '%s\\n' 'test cases:    770 |    769 passed | 1 skipped'\n"
            "printf '%s\\n' 'assertions: 745228 | 745228 passed'\n",
            encoding='utf-8',
        )
        executable.chmod(0o755)

    result = run_runner(tmp_path, executable, None)

    output = result.stdout + result.stderr
    assert result.returncode == 0, output
    assert 'test cases:    770 |    769 passed | 1 skipped' in output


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


@pytest.mark.skipif(os.name == 'nt', reason='The fake test executable is a POSIX shell script')
def test_shard_jobs_run_shards_at_the_same_time_in_their_own_user_data(tmp_path: Path) -> None:
    executable = tmp_path / 'parallel.sh'
    # Shards 0 and 1 finish only when both have started, and shard 2 has to wait for the next batch
    executable.write_text(
        '#!/bin/sh\n'
        'touch "started$4"\n'
        'if [ "$4" != "2" ]; then\n'
        '  other=$((1 - $4))\n'
        '  for _ in $(seq 100); do [ -e "started$other" ] && break; sleep 0.1; done\n'
        '  [ -e "started$other" ] || exit 3\n'
        'fi\n'
        'echo "$6 $XDG_DATA_HOME" > "shard$4.txt"\n'
        "printf '%s\\n' \"All tests passed (1 assertion in 1 test case) shard $4\"\n",
        encoding='utf-8',
    )
    executable.chmod(0o755)

    result = run_runner(tmp_path, executable, '3', '2')

    output = result.stdout + result.stderr
    assert result.returncode == 0, output
    shards = [(tmp_path / f'shard{index}.txt').read_text(encoding='utf-8').split() for index in range(3)]
    assert len({seed for seed, _ in shards}) == 1
    assert [Path(user_data) for _, user_data in shards] == [
        tmp_path / 'UserData' / f'shard{index}' for index in range(3)
    ]
    for shard_index in range(3):
        assert (tmp_path / f'test-shard{shard_index}.log').is_file()
        assert f'shard {shard_index}' in output


@pytest.mark.skipif(os.name == 'nt', reason='The fake test executable is a POSIX shell script')
def test_a_failed_parallel_shard_fails_the_run_after_the_others_finish(tmp_path: Path) -> None:
    executable = tmp_path / 'failing.sh'
    executable.write_text(
        '#!/bin/sh\n'
        'if [ "$4" = "0" ]; then echo "broken assertion"; exit 1; fi\n'
        'touch "finished$4"\n'
        "printf '%s\\n' 'All tests passed (1 assertion in 1 test case)'\n",
        encoding='utf-8',
    )
    executable.chmod(0o755)

    result = run_runner(tmp_path, executable, '3', '2')

    output = result.stdout + result.stderr
    assert result.returncode != 0, output
    assert 'broken assertion' in output
    assert 'Failed test shards: 0' in output
    assert (tmp_path / 'finished1').is_file()
    assert (tmp_path / 'finished2').is_file()


def test_invalid_shard_count_is_rejected(tmp_path: Path) -> None:
    result = run_runner(tmp_path, tmp_path / 'never-started', '0')

    assert result.returncode != 0
    assert 'FO_TEST_SHARD_COUNT must be a positive integer' in result.stdout + result.stderr


def test_invalid_shard_jobs_are_rejected(tmp_path: Path) -> None:
    result = run_runner(tmp_path, tmp_path / 'never-started', '2', 'all')

    assert result.returncode != 0
    assert 'FO_TEST_SHARD_JOBS must be a positive integer' in result.stdout + result.stderr
