"""Kills a process that writes to a database, and the database itself, and checks what is left of the writes."""

from __future__ import annotations

import os
import random
import signal
import socket
import subprocess
import time
from pathlib import Path

import pytest


UNIT_TESTS = os.environ.get('FO_TEST_UNIT_TEST_BINARY')
MONGOD = os.environ.get('FO_TEST_MONGOD_BINARY')
KILLS = 8

pytestmark = pytest.mark.skipif(not UNIT_TESTS, reason='Requires a configured native unit tests binary')


class Writer:
    """The probe that writes an endless history and checks the stored part of it at every start."""

    def __init__(self, directory: Path, connection: str):
        self.directory = directory
        self.progress = directory / 'writer.progress'
        self.stop = directory / 'writer.stop'
        self.runs = 0
        self.process: subprocess.Popen | None = None
        self.env = os.environ | {
            'FO_DB_PROBE_CONNECTION': connection,
            'FO_DB_PROBE_OPLOG': str(directory / 'Writer.oplog'),
            'FO_DB_PROBE_PROGRESS': str(self.progress),
            'FO_DB_PROBE_STOP': str(self.stop),
        }

    def log(self) -> str:
        return (self.directory / f'writer-{self.runs}.log').read_text(encoding='utf-8', errors='replace')

    def told_steps(self) -> int:
        if not self.progress.exists():
            return 0
        lines = self.progress.read_text(encoding='utf-8').splitlines()
        return max((int(line.split()[1]) for line in lines if line.startswith('step ') and line.endswith(' .')), default=0)

    def told_lines(self) -> int:
        return len(self.progress.read_text(encoding='utf-8').splitlines()) if self.progress.exists() else 0

    def start(self) -> None:
        self.runs += 1
        lines = self.told_lines()
        with (self.directory / f'writer-{self.runs}.log').open('w', encoding='utf-8') as stream:
            self.process = subprocess.Popen(
                [UNIT_TESTS, 'DataBaseCrashProcessProbe', '--skip-benchmarks'],
                cwd=self.directory, env=self.env, stdout=stream, stderr=subprocess.STDOUT,
            )
        # The first line of a run says that it has checked the stored records
        self.wait(lambda: self.told_lines() > lines, 'The writer has not checked the stored records')

    def wait(self, condition, message: str, timeout: float = 180) -> None:
        deadline = time.monotonic() + timeout
        while not condition():
            assert self.process.poll() is None, self.log()
            assert time.monotonic() < deadline, f'{message}\n{self.log()}'
            time.sleep(0.005)

    def kill(self) -> None:
        assert self.process.poll() is None, self.log()
        self.process.kill()
        self.process.wait(timeout=15)

    def finish(self) -> None:
        self.stop.write_text('stop', encoding='utf-8')
        assert self.process.wait(timeout=180) == 0, self.log()

    def close(self) -> None:
        if self.process is not None and self.process.poll() is None:
            self.process.kill()
            self.process.wait(timeout=15)


class Mongod:
    """A MongoDB server of one test."""

    def __init__(self, directory: Path, *options: str):
        self.directory = directory
        self.options = options
        self.data = directory / 'mongo'
        self.data.mkdir()
        with socket.socket() as probe:
            probe.bind(('127.0.0.1', 0))
            self.port = probe.getsockname()[1]
        self.process: subprocess.Popen | None = None

    def start(self) -> None:
        with (self.directory / 'mongod.log').open('a', encoding='utf-8') as stream:
            self.process = subprocess.Popen(
                [MONGOD, '--bind_ip', '127.0.0.1', '--port', str(self.port), '--dbpath', str(self.data), '--wiredTigerCacheSizeGB', '0.25', *self.options],
                stdout=stream, stderr=subprocess.STDOUT,
            )
        deadline = time.monotonic() + 120
        while True:
            assert self.process.poll() is None, 'MongoDB has not started'
            try:
                socket.create_connection(('127.0.0.1', self.port), timeout=1).close()
                return
            except OSError:
                assert time.monotonic() < deadline, 'MongoDB does not listen'
                time.sleep(0.05)

    def freeze(self) -> None:
        self.process.send_signal(signal.SIGSTOP)

    def thaw(self) -> None:
        self.process.send_signal(signal.SIGCONT)

    def kill(self) -> None:
        self.process.kill()
        self.process.wait(timeout=15)

    def close(self) -> None:
        if self.process is not None and self.process.poll() is None:
            self.kill()


@pytest.mark.parametrize('provider', ['SQLite', 'JSON'])
def test_local_storage_keeps_a_beginning_of_the_writes_of_a_killed_server(tmp_path: Path, provider: str):
    writer = Writer(tmp_path, f'{provider} {tmp_path / "storage"}')
    try:
        for _ in range(KILLS):
            writer.start()
            time.sleep(random.uniform(0.0, 0.4))
            writer.kill()
        writer.start()
        steps = writer.told_steps()
        writer.wait(lambda: writer.told_steps() > steps, 'The writer does not go on')
        writer.finish()
    finally:
        writer.close()


@pytest.mark.skipif(not MONGOD, reason='Requires a mongod binary')
def test_mongo_storage_keeps_a_beginning_of_the_writes_when_anything_is_killed(tmp_path: Path):
    mongod = Mongod(tmp_path)
    writer = Writer(tmp_path, f'Mongo mongodb://127.0.0.1:{mongod.port} crash_test')
    try:
        mongod.start()
        writer.start()

        for number in range(KILLS):
            time.sleep(random.uniform(0.0, 0.4))
            database_killed = number % 2 == 0
            writer_killed = number % 4 != 0

            if database_killed:
                mongod.kill()
                time.sleep(random.uniform(0.0, 0.3))
            if writer_killed:
                writer.kill()
            if database_killed:
                mongod.start()
            if writer_killed:
                writer.start()

            # The writer has got its storage back, together with everything it has put aside
            steps = writer.told_steps()
            writer.wait(lambda: writer.told_steps() > steps, 'The writer does not go on')

        writer.finish()
    finally:
        writer.close()
        mongod.close()


@pytest.mark.skipif(not MONGOD, reason='Requires a mongod binary')
def test_mongo_storage_keeps_every_confirmed_write_when_it_is_killed_at_once(tmp_path: Path):
    # On its own the server saves the journal only twice a second, so a write confirmed without the journal would be lost
    mongod = Mongod(tmp_path, '--journalCommitInterval', '500')
    writer = Writer(tmp_path, f'Mongo mongodb://127.0.0.1:{mongod.port} crash_test')
    try:
        mongod.start()
        writer.start()

        for _ in range(KILLS):
            steps = writer.told_steps()
            writer.wait(lambda: writer.told_steps() > steps, 'The writer does not go on')
            mongod.kill()
            writer.kill()
            mongod.start()
            writer.start()

        writer.finish()
    finally:
        writer.close()
        mongod.close()


@pytest.mark.skipif(not MONGOD or not hasattr(signal, 'SIGSTOP'), reason='Requires a mongod binary and a system that can freeze a process')
@pytest.mark.parametrize('restarted', [True, False], ids=['restarted', 'thawed'])
def test_mongo_storage_waits_only_for_the_process_that_may_still_be_writing(tmp_path: Path, restarted: bool):
    mongod = Mongod(tmp_path)
    writer = Writer(tmp_path, f'Mongo mongodb://127.0.0.1:{mongod.port}/?socketTimeoutMS=2000 crash_test')
    try:
        mongod.start()
        writer.start()
        steps = writer.told_steps()
        writer.wait(lambda: writer.told_steps() > steps, 'The writer does not go on')

        # The writer stops waiting for its answers, while the frozen server still has the writes to do
        mongod.freeze()
        time.sleep(4)
        steps = writer.told_steps()

        if restarted:
            mongod.kill()
            mongod.start()
        else:
            mongod.thaw()

        returned_at = time.monotonic()
        writer.wait(lambda: writer.told_steps() > steps, 'The writer does not go on')
        waited = time.monotonic() - returned_at

        # The same process may be writing for half a minute, and a new one knows nothing of the writes
        assert waited < 25 if restarted else waited > 30, f'The storage is back after {waited:.1f} s\n{writer.log()}'
        writer.finish()
    finally:
        writer.close()
        mongod.close()
