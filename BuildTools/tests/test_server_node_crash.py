"""Kills the processes of a server network, and its database, and checks that no part of the world ever has two owners.

Every process is a probe with a run, claims and records of its own. The proof does not trust the code under test: whoever has
a part in memory keeps a file of this part locked, and the next holder compares the database with what this file says.
"""

from __future__ import annotations

import contextlib
import json
import os
import random
import shlex
import shutil
import socket
import subprocess
import threading
import time
from collections import Counter
from pathlib import Path

import pytest

from test_database_crash import MONGOD, UNIT_TESTS, Mongod


# The same seed repeats every choice of the driver and of the probes, but not the moments at which the system runs them
SEED = int(os.environ.get('FO_TEST_SERVER_NODE_SEED') or random.SystemRandom().randrange(1, 2**31))
SECONDS = float(os.environ.get('FO_TEST_SERVER_NODE_SECONDS') or 15)
NODES = ('Alpha', 'Beta', 'Gamma')
TIMEOUT = 180
# What can become of a write without an answer. A late one lands when its process is dead
FATES = ('done', 'lost', 'late')
# Without it every killed process would leave a file of its MongoDB driver in the shared memory of the system
NO_LEFTOVERS = {'MONGOC_DISABLE_SHM': '1'}
# A whole headless server, for instance the one of Examples/MinimalProject: its binary with -ApplyConfig, where it runs, and
# the storage that it was built with, SQLite or Mongo
SERVER = shlex.split(os.environ.get('FO_TEST_SERVER_COMMAND') or '')
SERVER_DIRECTORY = os.environ.get('FO_TEST_SERVER_DIRECTORY')
SERVER_STORAGE = os.environ.get('FO_TEST_SERVER_STORAGE') or 'SQLite'

pytestmark = pytest.mark.skipif(not UNIT_TESTS, reason='Requires a configured native unit tests binary')


def wait_until(condition, probe: Probe) -> None:
    deadline = time.monotonic() + TIMEOUT
    while not condition():
        assert probe.is_running(), probe.describe()
        assert time.monotonic() < deadline, probe.describe()
        time.sleep(0.005)


def connect_to_mongod(port: int) -> str:
    return f'Mongo mongodb://127.0.0.1:{port} node_crash_test'


class Link:
    """The way of one process to MongoDB. It can lose and hold back writes, and it knows when the last request is over."""

    def __init__(self, database_port: int):
        self.database_port = database_port
        self.losses = 0
        self.doomed: tuple[str, str] | None = None
        self.gate = threading.Event()
        self.gate.set()
        self.landing = threading.Event()
        self.last: tuple[str, int] | None = None
        self.listener = socket.create_server(('127.0.0.1', 0))
        self.port = self.listener.getsockname()[1]
        self.relays: list[threading.Thread] = []
        self.acceptor = threading.Thread(target=self.accept, daemon=True)
        self.acceptor.start()

    def lose_write(self, collections: str, fate: str) -> None:
        """The next write to a collection whose name begins so gets no answer. What has become of it, the process never learns."""
        assert fate in FATES
        self.doomed = (collections, fate)

    def drain(self) -> None:
        """After the end of the process: waits until the database has worked on everything that came from it."""
        self.gate.set()
        self.landing.set()
        if self.last is None:
            with socket.socket() as last:
                # The connections are taken in their order, so nothing is left behind this one
                last.bind(('127.0.0.1', 0))
                self.last = last.getsockname()
                last.connect(('127.0.0.1', self.port))
                self.acceptor.join(TIMEOUT)
            self.listener.close()
        for relay in self.relays:
            relay.join(TIMEOUT)
        assert not self.acceptor.is_alive() and not any(relay.is_alive() for relay in self.relays), 'MongoDB does not answer'

    def accept(self) -> None:
        while True:
            process, address = self.listener.accept()
            if address == self.last:
                process.close()
                return
            relay = threading.Thread(target=self.relay, args=(process,), daemon=True)
            relay.start()
            self.relays.append(relay)

    def relay(self, process: socket.socket) -> None:
        self.gate.wait()
        with process, contextlib.suppress(OSError), socket.create_connection(('127.0.0.1', self.database_port)) as database:
            for connection in (process, database):
                connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            while (request := self.read_message(process)) is not None:
                fate = self.take_fate(request)
                if fate == 'late':
                    # The process learns at once that there is no answer. While it lives, it expects the write for as long as a
                    # server may work on a command, which is 30 seconds
                    process.close()
                    self.landing.wait(20)
                if fate != 'lost':
                    database.sendall(request)
                    answer = self.read_message(database)
                    if answer is None:
                        return
                if fate is not None:
                    self.losses += 1
                    return
                process.sendall(answer)

    def take_fate(self, request: bytes) -> str | None:
        # A header of 16 bytes, flags, the kind of the section and the size of the document come before the first field, which
        # is the name of the command with the name of the collection as its value
        command, _, value = request[26:].partition(b'\0')
        doomed = self.doomed
        if doomed is None or command not in (b'insert', b'update', b'delete') or not value[4:].startswith(doomed[0].encode()):
            return None
        self.doomed = None
        return doomed[1]

    @staticmethod
    def read_message(connection: socket.socket) -> bytes | None:
        """The next message, which begins with its own size, or nothing at the end of the connection."""
        message = b''
        size = 4
        while len(message) < size:
            part = connection.recv(size - len(message))
            if not part:
                return None
            message += part
            if len(message) == 4:
                size = int.from_bytes(message, 'little')
        return message


class World:
    """The database of a network and the files that tell its processes about each other."""

    def __init__(self, directory: Path, connection: str, *, steady: bool = True, linked_port: int = 0):
        self.directory = directory
        self.connection = connection
        # The storage never fails, so whatever goes wrong is a fault
        self.steady = steady
        # Every process gets a way of its own to this port
        self.linked_port = linked_port
        self.loses_writes = linked_port != 0
        self.files = directory / 'files'
        for name in ('keys', 'killed', 'dying', 'quiet', 'freed', 'reports', 'stop', 'logs'):
            (self.files / name).mkdir(parents=True)
        self.probes: list[Probe] = []
        self.counts: Counter[str] = Counter()
        print(f'Seed {SEED}')

    def signal(self, name: str) -> None:
        (self.files / name).touch()

    def records(self) -> dict[str, dict[str, dict]]:
        """What the database has now, read by a process that is no node."""
        name = f'records-{len(self.probes)}'
        Probe(self, '', f'dump {name}', self.directory / 'reader').finish()
        records: dict[str, dict[str, dict]] = {}
        for line in (self.files / name).read_text(encoding='utf-8').splitlines():
            record = json.loads(line)
            records.setdefault(record['collection'], {})[record['key']] = record['fields']
        return records

    def close(self) -> None:
        for probe in self.probes:
            probe.close()


class Probe:
    """One process of a node, from its start to its end."""

    def __init__(self, world: World, node: str, commands: str, directory: Path, *, build: int = 1, seed: int = 1, ballast: int = 0, real_wait: bool = True):
        self.world = world
        self.node = node
        self.number = len(world.probes) + 1
        self.killed = False
        self.buried = False
        self.link = Link(world.linked_port) if world.linked_port and node else None
        directory.mkdir(parents=True, exist_ok=True)
        self.output = world.files / 'logs' / str(self.number)
        self.output.mkdir()
        env = os.environ | {
            'FO_NODE_PROBE_COMMANDS': commands,
            'FO_NODE_PROBE_CONNECTION': connect_to_mongod(self.link.port) if self.link else world.connection,
            'FO_NODE_PROBE_FILES': str(world.files),
            'FO_NODE_PROBE_STEADY': '1' if world.steady else '0',
            'FO_NODE_PROBE_NAME': node,
            'FO_NODE_PROBE_DIRECTORY': str(directory),
            'FO_NODE_PROBE_PROCESS': str(self.number),
            'FO_NODE_PROBE_BUILD': str(build),
            'FO_NODE_PROBE_SEED': str(seed),
            'FO_NODE_PROBE_BALLAST': str(ballast),
            'FO_NODE_PROBE_OLD_WRITES': '' if real_wait else f'quiet/{self.number}',
        } | NO_LEFTOVERS
        with (self.output / 'output.log').open('w', encoding='utf-8') as stream:
            self.process = subprocess.Popen([UNIT_TESTS, 'ServerNodeCrashProcessProbe', '--skip-benchmarks'], cwd=self.output, env=env, stdout=stream, stderr=subprocess.STDOUT)
        world.probes.append(self)

    def log(self) -> str:
        return (self.output / 'output.log').read_text(encoding='utf-8', errors='replace')

    def describe(self) -> str:
        return f'process {self.number} of node {self.node}, seed {SEED}\n' + '\n'.join(self.report()) + '\n' + self.log()[-20000:]

    def report(self) -> list[str]:
        """The finished lines of the report, the last one of a killed process can be cut."""
        path = self.world.files / 'reports' / f'{self.number}.log'
        text = path.read_text(encoding='utf-8') if path.exists() else ''
        return [line[:-2] for line in text.splitlines() if line.endswith(' .')]

    def find(self, *starts: str) -> str | None:
        return next((line for line in self.report() if line.startswith(starts)), None)

    def is_running(self) -> bool:
        return self.process.poll() is None

    def wait(self, *starts: str) -> str:
        """Waits for a line of the report that begins with one of the words."""
        deadline = time.monotonic() + TIMEOUT
        while True:
            is_running = self.is_running()
            line = self.find(*starts)
            if line is not None:
                return line
            assert is_running and time.monotonic() < deadline, f'No {starts} from {self.describe()}'
            time.sleep(0.002)

    def check(self) -> None:
        """A process that has found a fault ends at once."""
        if not self.killed and not self.is_running():
            assert self.process.returncode == 0, self.describe()

    def finish(self, code: int = 0) -> None:
        try:
            self.process.wait(timeout=TIMEOUT)
        except subprocess.TimeoutExpired:
            pytest.fail(f'No end of {self.describe()}')
        assert self.process.returncode == code, self.describe()

    def request_stop(self) -> None:
        (self.world.files / 'stop' / str(self.number)).touch()

    def kill(self) -> None:
        """Ends the process without a warning, and does not wait for its end."""
        self.check()
        self.process.kill()
        self.mark_killed()
        (self.world.files / 'dying' / str(self.number)).touch()
        self.world.counts['kills'] += 1

    def mark_killed(self) -> None:
        # Nobody can claim what the process has held before its node starts again, so the mark is there in time
        self.killed = True
        (self.world.files / 'killed' / str(self.number)).touch()

    def bury(self) -> None:
        """Waits for the end of the process, after which its files are free and all its requests have an answer."""
        self.process.wait(timeout=TIMEOUT)
        if self.link:
            self.link.drain()
        if self.killed and not self.buried:
            (self.world.files / 'dying' / str(self.number)).unlink()
            self.buried = True
            assert self.find('broken') is None, self.describe()

    def end_wait(self) -> None:
        """Tells a process without the real wait that no write of the earlier ones can arrive any more."""
        self.world.signal(f'quiet/{self.number}')

    def close(self) -> None:
        if self.is_running():
            self.process.kill()
        self.process.wait(timeout=TIMEOUT)
        if self.link:
            self.link.drain()


class Node:
    """A name and a directory, in which one process follows the other."""

    def __init__(self, world: World, name: str, choices: random.Random, *, real_wait: bool = False):
        self.world = world
        self.name = name
        self.choices = choices
        self.real_wait = real_wait
        self.directory = world.directory / name
        self.probe: Probe | None = None
        self.stopping = False

    def start(self) -> None:
        """Starts the next process, beside the killed one when that is still dying."""
        earlier = self.probe
        # The more memory a process has, the longer it needs to die
        ballast = self.choices.choice((0, 0, 0, 400))
        self.stopping = False
        self.probe = Probe(self.world, self.name, 'start random; work; stop', self.directory, seed=self.choices.randrange(1, 2**31), ballast=ballast, real_wait=self.real_wait)
        self.world.counts['starts'] += 1
        if self.world.loses_writes and self.choices.random() < 0.3:
            self.probe.link.lose_write('Network', self.choices.choice(FATES))
        if earlier is not None:
            earlier.bury()
        self.probe.end_wait()

    def kill(self) -> None:
        self.probe.kill()

    def request_stop(self) -> None:
        self.stopping = True
        self.probe.request_stop()

    def finish_stop(self) -> None:
        self.probe.finish()
        end = self.probe.find('stopped')
        # Without the answer to its last writes a node can't know whether they are saved
        assert end == 'stopped saved' or (end == 'stopped unsaved' and self.world.loses_writes), self.probe.describe()
        self.world.counts[end] += 1

    def tend(self) -> None:
        """Does what a supervisor does: a start that has not succeeded is repeated."""
        if self.probe.killed or self.probe.is_running() or self.stopping:
            return
        self.probe.check()
        failure = self.probe.find('failed', 'refused') or ''
        if 'Lock file of the node is held' in failure:
            self.world.counts['starts beside a dying process'] += 1
        else:
            assert self.world.linked_port and failure.startswith(('failed', 'refused Failed')), self.probe.describe()
            self.world.counts['starts without an answer'] += 1
        self.start()

    def wait_started(self) -> None:
        while self.probe.wait('started', 'failed', 'refused') != 'started':
            self.probe.finish()
            self.tend()


class KeyHistory:
    """What the file of a part or of a role says about its holders and about the values that the database may have."""

    def __init__(self, path: Path):
        self.name = path.stem
        self.holders: list[int] = []
        # Of every holder after the first one: the holder before it was killed with the key in its memory
        self.left_by_killed: list[bool] = []
        self.values = [0]
        self.given = True
        for line in path.read_text(encoding='utf-8').splitlines():
            words = line.split()
            if len(words) < 3 or words[-1] != '.':
                continue
            if words[0] == 'held':
                if self.holders:
                    self.left_by_killed.append(not self.given)
                self.holders.append(int(words[1]))
                self.given = False
            elif words[0] == 'has':
                self.values = [int(words[1])]
            elif words[0] == 'next':
                self.values.append(int(words[1]))
            elif words[0] == 'given':
                self.given = True


def check_rest(world: World, directories: dict[str, Path]) -> None:
    """After the last clean stop nothing belongs to anybody, and the database has what the last holders have left."""
    records = world.records()
    network = records['NetworkState']['Network']
    assert {field.split('/')[0] for field in network if '/' in field} == directories.keys()

    for name, directory in directories.items():
        assert network[f'{name}/State'] == 'Closed'
        assert (directory / f'Node-{name}.tokens').read_bytes() == b''
        assert (directory / 'DbPendingChanges.oplog').read_bytes() == b''

    for collection in ('NetworkParts', 'NetworkRoles'):
        for key, claim in records.get(collection, {}).items():
            assert claim['Run'] < network[f'{claim["Node"]}/ClaimsFrom'], f'{key} still belongs to {claim}'

    values = {key: record['Value'] for key, record in records.get('probe_parts', {}).items()}
    values |= {f'role-{key}': record['Value'] for key, record in records.get('probe_roles', {}).items()}
    histories = {path.stem: KeyHistory(path) for path in (world.files / 'keys').glob('*.log')}
    assert values.keys() <= histories.keys()

    for name, history in histories.items():
        if not history.holders:
            continue
        killed = (world.files / 'killed' / str(history.holders[-1])).exists()
        assert killed or history.given, f'{name} was not given back'
        assert values.get(name, 0) in (history.values if killed else history.values[-1:]), f'{name} has {values.get(name, 0)}, expected {history.values}'

    for history in histories.values():
        nodes = [world.probes[number - 1].node for number in history.holders]
        changes = [was_killed for earlier, later, was_killed in zip(nodes, nodes[1:], history.left_by_killed) if earlier != later]
        world.counts['claims'] += len(nodes)
        world.counts['claims after a kill'] += sum(history.left_by_killed)
        world.counts['hand-overs'] += len(changes)
        world.counts['hand-overs after a kill'] += sum(changes)
        world.counts['parts'] += not history.name.startswith('role-')

    world.counts['replayed logs'] = sum((probe.find('admitted') or '').endswith(' log') for probe in world.probes)
    world.counts['lost writes'] = sum(probe.link.losses for probe in world.probes if probe.link)


def shake(world: World, nodes: list[Node], seconds: float, choices: random.Random) -> None:
    """Kills, stops and starts the nodes at random moments."""
    deadline = time.monotonic() + seconds
    events = {'kill': 6, 'pause': 3, 'start': 4, 'stop': 4, 'cut stop': 3, 'all': 1, 'lost write': 20 if world.loses_writes else 0}

    while time.monotonic() < deadline:
        time.sleep(choices.uniform(0.0, 0.25))
        node = choices.choice(nodes)
        event = choices.choices(list(events), list(events.values()))[0]
        world.counts[event] += 1

        if event == 'kill':
            node.kill()
            node.start()
        elif event == 'pause':
            node.kill()
            node.probe.bury()
            time.sleep(choices.uniform(0.0, 0.25))
            node.start()
        elif event == 'start':
            for _ in range(choices.randrange(1, 5)):
                node.kill()
                node.start()
                time.sleep(choices.uniform(0.0, 0.08))
        elif event == 'stop':
            node.wait_started()
            node.request_stop()
            node.finish_stop()
            node.start()
        elif event == 'cut stop':
            node.request_stop()
            time.sleep(choices.uniform(0.0, 0.1))
            node.kill()
            node.start()
        elif event == 'all':
            for other in choices.sample(nodes, len(nodes)):
                other.kill()
            for other in choices.sample(nodes, len(nodes)):
                other.start()
        else:
            node.probe.link.lose_write(choices.choice(('', 'Network')), choices.choice(FATES))

        for other in nodes:
            other.tend()


def rest(world: World, nodes: list[Node]) -> None:
    """Every node has to come back, and then all of them end cleanly."""
    if world.loses_writes:
        # After a write without an answer a node waits for half a minute, but the next process begins at once
        world.loses_writes = False
        for node in nodes:
            node.kill()
            node.start()

    for node in nodes:
        node.wait_started()
        if world.linked_port:
            # The first news can be older than the last loss
            lines = len(node.probe.report())
            wait_until(lambda: len(node.probe.report()) > lines + 1, node.probe)
    for node in nodes:
        node.request_stop()
    for node in nodes:
        node.finish_stop()

    check_rest(world, {node.name: node.directory for node in nodes})
    print(dict(world.counts))

    # The threads of a node only report what they can repeat, and with a storage that never fails there is nothing
    if world.steady:
        for probe in world.probes:
            assert 'Exception' not in probe.log(), probe.describe()


def test_nodes_that_are_killed_never_share_a_part(tmp_path: Path):
    choices = random.Random(SEED)
    world = World(tmp_path, f'SQLite {tmp_path / "storage"}')
    nodes = [Node(world, name, choices) for name in NODES]
    try:
        for node in nodes:
            node.start()
        shake(world, nodes, SECONDS, choices)
        rest(world, nodes)
    finally:
        world.close()

    assert world.counts['kills'] and world.counts['stopped saved'] and world.counts['hand-overs']


@pytest.mark.skipif(not MONGOD, reason='Requires a mongod binary')
def test_nodes_that_lose_writes_and_are_killed_never_share_a_part(tmp_path: Path):
    choices = random.Random(SEED)
    mongod = Mongod(tmp_path)
    world = World(tmp_path, connect_to_mongod(mongod.port), steady=False, linked_port=mongod.port)
    nodes = [Node(world, name, choices) for name in NODES]
    try:
        mongod.start()
        for node in nodes:
            node.start()
        shake(world, nodes, SECONDS, choices)
        rest(world, nodes)
    finally:
        mongod.close()
        world.close()

    assert world.counts['kills'] and world.counts['lost writes'] and world.counts['hand-overs']


@pytest.mark.skipif(not MONGOD, reason='Requires a mongod binary')
def test_a_killed_node_waits_for_its_last_writes_before_it_gives_anything_back(tmp_path: Path):
    choices = random.Random(SEED)
    mongod = Mongod(tmp_path)
    world = World(tmp_path, connect_to_mongod(mongod.port))
    nodes = [Node(world, name, choices, real_wait=True) for name in NODES]
    deadline = time.monotonic() + SECONDS
    try:
        mongod.start()
        for node in nodes:
            node.start()

        while time.monotonic() < deadline:
            for node in nodes:
                node.wait_started()

            # Two nodes die and come back, while the third one goes on and tries to get what they have left
            survivor, *victims = choices.sample(nodes, len(nodes))
            for node in victims:
                time.sleep(choices.uniform(0.0, 1.0))
                node.kill()
                node.start()

            while any(node.probe.find('started') is None for node in victims):
                time.sleep(choices.uniform(0.0, 0.5))
                if choices.random() < 0.3:
                    survivor.wait_started()
                    survivor.request_stop()
                    survivor.finish_stop()
                    survivor.start()
                for node in nodes:
                    node.tend()

            # The server works on a command for half a minute at most, and the wait comes before everything else
            for node in victims:
                first, second = node.probe.report()[:2]
                assert first.startswith('waits ') and int(first.split()[1]) > 30000 and second.startswith('admitted '), node.probe.describe()
            time.sleep(choices.uniform(0.0, 1.0))

        rest(world, nodes)
    finally:
        mongod.close()
        world.close()

    assert world.counts['kills'] and world.counts['hand-overs']


@pytest.mark.skipif(not MONGOD, reason='Requires a mongod binary')
def test_nodes_whose_database_is_killed_too_never_share_a_part(tmp_path: Path):
    choices = random.Random(SEED)
    mongod = Mongod(tmp_path)
    world = World(tmp_path, connect_to_mongod(mongod.port), steady=False, linked_port=mongod.port)
    world.loses_writes = False
    nodes = [Node(world, name, choices) for name in NODES]
    deadline = time.monotonic() + SECONDS
    try:
        mongod.start()
        for node in nodes:
            node.start()

        while time.monotonic() < deadline:
            for node in nodes:
                node.wait_started()
            time.sleep(choices.uniform(0.0, 0.5))

            # Some of the nodes die before the database, some after it, and some have to stop without it
            fates = {node: choices.choice(('live', 'die first', 'die later', 'stop')) for node in nodes}
            for node, fate in fates.items():
                if fate == 'die first':
                    node.kill()
                elif choices.random() < 0.5:
                    node.probe.link.lose_write(choices.choice(('', 'Network')), choices.choice(FATES))
            time.sleep(choices.uniform(0.0, 0.05))
            mongod.kill()
            world.counts['database kills'] += 1
            time.sleep(choices.uniform(0.0, 0.3))
            for node, fate in fates.items():
                node.probe.link.doomed = None
                if fate == 'die later':
                    node.kill()
                elif fate == 'stop':
                    node.request_stop()

            for node, fate in fates.items():
                if fate == 'stop':
                    node.probe.finish()
                    assert node.probe.find('stopped') is not None, node.probe.describe()
                    world.counts[node.probe.find('stopped')] += 1
                if fate != 'live':
                    node.probe.bury()

            # Whoever has ended before this server has begun can have no write in it
            mongod.start()
            news = {}
            for node, fate in fates.items():
                if fate == 'live':
                    news[node] = len(node.probe.report())
                else:
                    node.start()
            for node, lines in news.items():
                wait_until(lambda: len(node.probe.report()) > lines, node.probe)

        rest(world, nodes)
    finally:
        mongod.close()
        world.close()

    assert world.counts['database kills'] and world.counts['hand-overs']


@pytest.fixture
def world(tmp_path: Path):
    world = World(tmp_path, f'SQLite {tmp_path / "storage"}')
    yield world
    world.close()


def test_what_a_node_gives_back_reaches_the_others(world: World, tmp_path: Path):
    first = Probe(world, 'Alpha', 'start; new 101; new 102; new 103; claim 104; claim Auction; save; change 101; release 101; wait go; stop', tmp_path / 'Alpha')
    second = Probe(world, 'Beta', 'start; wait taken; take 101; claim 102; wait stopped; take 102; take 103; take Auction; change 102; save; wait never', tmp_path / 'Beta')
    first.wait('waiting go')
    assert first.find('claim 104') == 'claim 104 NotFound'

    # A release
    world.signal('taken')
    second.wait('waiting stopped')
    assert second.find('take 101') == 'take 101 Owned 2'
    assert second.find('claim 102') == 'claim 102 OtherOwner Alpha'
    assert world.records()['NetworkParts'].keys() == {'101', '102', '103'}

    # A clean stop
    world.signal('go')
    first.finish()
    world.signal('stopped')
    second.wait('waiting never')
    assert [second.find('take 102'), second.find('take 103'), second.find('take Auction')] == ['take 102 Owned 1', 'take 103 Owned 1', 'take Auction Owned 0']

    # A start after a kill: the node keeps everything until its world is loaded, then what it has not claimed again is free
    second.kill()
    second.bury()
    claims = 'claim 101; claim 102; claim 103'
    third = Probe(world, 'Gamma', f'start; {claims}; wait loading; {claims}; wait back; take 101; take 103; claim 102; stop', tmp_path / 'Gamma')
    third.wait('waiting loading')
    back = Probe(world, 'Beta', 'open; claim 102; wait loaded; begin; wait end; save; stop', tmp_path / 'Beta')
    back.wait('waiting loaded')
    assert back.find('claim 102') == 'claim 102 Owned 2'
    time.sleep(0.2)
    world.signal('loading')
    third.wait('waiting back')
    assert [line for line in third.report() if line.startswith('claim')] == [f'claim {part} OtherOwner Beta' for part in (101, 102, 103)] * 2
    world.signal('loaded')
    world.signal('back')
    third.finish()
    assert [third.find('take 101'), third.find('take 103')] == ['take 101 Owned 2', 'take 103 Owned 1']
    assert third.report()[-2:] == ['claim 102 OtherOwner Beta', 'stopped saved']
    world.signal('end')
    back.finish()
    check_rest(world, {name: tmp_path / name for name in NODES})


def test_nodes_that_want_the_same_part_at_once_get_it_one_after_the_other(world: World, tmp_path: Path):
    def run_at_once(commands: str) -> list[Probe]:
        begin, end = (f'{mark}-{len(world.probes)}' for mark in ('begin', 'end'))
        probes = [Probe(world, name, f'start; wait {begin}; {commands}; wait {end}; stop', tmp_path / name) for name in NODES]
        # Nobody stops before the others are ready, because then its parts would be free again
        for mark in (begin, end):
            deadline = time.monotonic() + TIMEOUT
            while late := [probe for probe in probes if probe.find(f'waiting {mark}') is None]:
                for probe in probes:
                    probe.check()
                assert time.monotonic() < deadline, late[0].describe()
                time.sleep(0.005)
            world.signal(mark)
        for probe in probes:
            probe.finish()
        return probes

    # The claims of an ended run are still there, so the nodes have to change them. Whoever comes second has to notice it
    parts = range(201, 401)
    Probe(world, 'Alpha', f'start; {"; ".join(f"new {part}" for part in parts)}; save; stop', tmp_path / 'Alpha').finish()
    answers = Counter(line.split()[2] for probe in run_at_once('; '.join(f'claim {part}' for part in parts)) for line in probe.report() if line.startswith('claim '))
    assert answers == {'Owned': len(parts), 'OtherOwner': (len(NODES) - 1) * len(parts)}

    # A released key has no claim any more. Every holder adds one to what the last one has left
    Probe(world, 'Alpha', 'start; new 101; save; stop', tmp_path / 'Alpha').finish()
    run_at_once('race 101 50; race Auction 50')
    records = world.records()
    assert [records['probe_parts']['101'], records['probe_roles']['Auction']] == [{'Value': 151}, {'Value': 150}]
    check_rest(world, {name: tmp_path / name for name in NODES})


@pytest.mark.parametrize('end', ['release', 'stop'])
def test_the_next_owner_gets_the_last_value_of_a_part(world: World, tmp_path: Path, end: str):
    # The changes wait in a long queue, while the next owner already asks for the parts again and again. Most releases come
    # while an earlier one still waits for its part of the queue
    parts = range(101, 107)
    if end == 'release':
        changes = '; '.join(f'fill {10000 if part % 2 == 0 else 30000}; change {part}; release {part}' for part in parts) + '; wait never'
    else:
        changes = f'fill 30000; {"; ".join(f"change {part}" for part in parts)}; stop'

    def for_all(command: str) -> str:
        return '; '.join(f'{command} {part}' for part in reversed(parts))

    first = Probe(world, 'Alpha', f'start; {for_all("new")}; save; wait go; {changes}', tmp_path / 'Alpha')
    first.wait('waiting go')
    second = Probe(world, 'Beta', f'start; {for_all("claim")}; wait go; {for_all("take")}; stop', tmp_path / 'Beta')
    second.wait('waiting go')
    assert all(second.find(f'claim {part}') == f'claim {part} OtherOwner Alpha' for part in parts)
    world.signal('go')
    second.finish()
    assert all(second.find(f'take {part}') == f'take {part} Owned 2' for part in parts), second.describe()


@pytest.mark.parametrize('stage', ['start', 'stop'])
def test_a_node_that_dies_at_any_write_of_its_start_or_stop_comes_back(world: World, tmp_path: Path, stage: str):
    directory = tmp_path / 'Alpha'
    Probe(world, 'Alpha', 'start; new 101; save; stop', directory).finish()
    paths = [directory / 'Node-Alpha.tokens', directory / 'Node-Alpha.tokens.tmp', tmp_path / 'storage' / 'Storage.sqlite-wal']

    def look() -> list[tuple[int, int, int] | None]:
        states = []
        for path in paths:
            try:
                state = os.stat(path)
                states.append((state.st_ino, state.st_size, state.st_mtime_ns))
            except OSError:
                states.append(None)
        return states

    for number in range(24):
        # The tokens and the network record change in turn, and each time the process dies a little later
        if stage == 'start':
            probe = Probe(world, 'Alpha', 'start; claim 101; change 101; save; wait never', directory)
        else:
            probe = Probe(world, 'Alpha', f'start; claim 101; save; wait {number}; change 101; stop; wait never', directory)
            probe.wait(f'waiting {number}')
        states = look()
        world.signal(str(number))
        changes_left = number % 8 + 1
        ends_at = time.monotonic() + TIMEOUT
        while changes_left != 0 and time.monotonic() < ends_at:
            for _ in range(1000):
                new_states = look()
                if new_states != states:
                    states = new_states
                    changes_left -= 1
                    break
            else:
                if probe.find('waiting never', 'refused', 'failed') is not None:
                    break
        probe.kill()
        probe.bury()
        assert probe.find('refused', 'failed') is None, probe.describe()

    back = Probe(world, 'Alpha', 'start; claim 101; save; stop', directory)
    back.finish()
    assert back.find('claim 101').startswith('claim 101 Owned ')
    check_rest(world, {'Alpha': directory})


@pytest.mark.skipif(not MONGOD, reason='Requires a mongod binary')
@pytest.mark.parametrize('fate', ['done', 'lost'])
@pytest.mark.parametrize('step', ['release', 'claim'])
def test_a_request_without_an_answer_harms_nobody(tmp_path: Path, step: str, fate: str):
    mongod = Mongod(tmp_path)
    world = World(tmp_path, connect_to_mongod(mongod.port), steady=False, linked_port=mongod.port)
    is_free = (fate == 'done') == (step == 'release')
    # A node that asks for the part again would give it back because of this request, not because of the first one
    asks_again = is_free or step == 'claim'
    try:
        mongod.start()
        first = Probe(world, 'Alpha', f'start; new 101; save; {"release 101; " if step == "claim" else ""}wait lost; {step} 101; wait storage; {"claim 101; " if asks_again else ""}wait answers; save; wait end; stop', tmp_path / 'Alpha')
        first.wait('waiting lost')
        wait_until(lambda: ('101' in world.records().get('NetworkParts', {})) == (step == 'release'), first)
        first.link.lose_write('NetworkParts', fate)
        world.signal('lost')
        wait_until(lambda: first.link.losses == 1, first)

        # The node can't know whether its request is done, and only a server that has begun later lets it go on at once
        first.link.gate.clear()
        mongod.kill()
        world.signal('storage')
        first.wait('waiting answers')
        assert not asks_again or first.report()[-2] == 'claim 101 Failed'
        mongod.start()
        commands = 'change 101; save; wait repeated; save' if is_free else 'wait repeated; take 101; save'
        second = Probe(world, 'Beta', f'start; claim 101; {commands}; stop', tmp_path / 'Beta')
        second.wait('waiting repeated')
        assert second.find('claim 101') == ('claim 101 Owned 1' if is_free else 'claim 101 OtherOwner Alpha')

        # The first node repeats its release, or it gives back what it has got without knowing it
        first.link.gate.set()
        world.signal('answers')
        first.wait('waiting end')
        time.sleep(0.5)
        world.signal('repeated')
        second.finish()
        assert second.find('take 101') == (None if is_free else 'take 101 Owned 1')
        world.signal('end')
        first.finish()
        check_rest(world, {name: tmp_path / name for name in ('Alpha', 'Beta')})
    finally:
        mongod.close()
        world.close()


@pytest.mark.skipif(not MONGOD, reason='Requires a mongod binary')
def test_a_write_that_lands_after_the_death_of_its_node_harms_nobody(tmp_path: Path):
    mongod = Mongod(tmp_path)
    world = World(tmp_path, connect_to_mongod(mongod.port), steady=False, linked_port=mongod.port)
    directory = tmp_path / 'Alpha'
    try:
        mongod.start()
        killed = Probe(world, 'Alpha', 'start; new 101; save; wait go; change 101; wait never', directory)
        killed.wait('waiting go')
        killed.link.lose_write('probe_parts', 'late')
        world.signal('go')
        wait_until(lambda: killed.link.doomed is None, killed)
        killed.kill()

        # The next process would have loaded and changed the part long ago, if it did not wait for this write
        back = Probe(world, 'Alpha', 'start; claim 101; change 101; save; wait landed; save; stop', directory)
        wait_until(back.report, back)
        time.sleep(2)
        assert back.report() == ['waits 36000'], back.describe()
        killed.bury()
        world.signal('landed')
        back.finish()
        assert back.find('claim 101') == 'claim 101 Owned 2'
        check_rest(world, {'Alpha': directory})
    finally:
        mongod.close()
        world.close()


@pytest.mark.skipif(not MONGOD, reason='Requires a mongod binary')
def test_only_the_next_start_of_a_killed_node_writes_its_recovery_log(tmp_path: Path):
    mongod = Mongod(tmp_path)
    world = World(tmp_path, connect_to_mongod(mongod.port), steady=False)
    directory = tmp_path / 'Alpha'

    # Everybody starts after the death of the server that could still have the writes of the killed node
    def start(node: str, commands: str, directory: Path, build: int = 1) -> Probe:
        probe = Probe(world, node, commands, directory, build=build, real_wait=False)
        probe.end_wait()
        return probe

    def run(*args, **options) -> Probe:
        probe = start(*args, **options)
        probe.finish()
        return probe

    try:
        mongod.start()
        killed = Probe(world, 'Alpha', 'start; new 101; save; wait down; change 101; new 102; wait never', directory)
        killed.wait('waiting down')
        mongod.kill()
        world.signal('down')
        wait_until(lambda: b'probe_parts 102' in (directory / 'DbPendingChanges.oplog').read_bytes(), killed)
        killed.kill()
        killed.bury()
        shutil.copytree(directory, tmp_path / 'Copy', ignore=shutil.ignore_patterns('*.lock'))
        mongod.start()

        # Nobody gets the part without its last value, not even after a new build has tried to begin
        other = start('Beta', 'start; claim 101; wait refused; claim 101; stop', tmp_path / 'Beta')
        other.wait('waiting refused')
        assert run('Alpha', 'start', directory, build=2).find('refused', 'admitted').startswith('refused OtherBuild ')
        world.signal('refused')
        other.finish()
        assert [line for line in other.report() if line.startswith('claim')] == ['claim 101 OtherOwner Alpha'] * 2

        # A start that can't write the log leaves everything as it was, so it can be repeated
        run('', 'forge 102 77', tmp_path / 'hand')
        failed = run('Alpha', 'start', directory)
        assert 'Pending database changes conflict with the stored records' in failed.find('failed'), failed.describe()
        assert failed.find('stopped') == 'stopped unsaved'
        run('', 'forge 102 0', tmp_path / 'hand')
        back = run('Alpha', 'start; claim 101; claim 102; save; stop', directory)
        assert back.find('admitted').endswith(' continued log')
        assert [back.find('claim 101'), back.find('claim 102')] == ['claim 101 Owned 2', 'claim 102 Owned 1']

        # The same log in a copy of the directory would take the changes of the next owner back
        assert run('Beta', 'start; claim 101; change 101; save; stop', tmp_path / 'Beta').find('claim') == 'claim 101 Owned 2'
        records = world.records()
        assert run('Alpha', 'start', tmp_path / 'Copy').find('refused', 'failed', 'admitted') == 'refused ForeignLog 0'
        assert world.records() == records
        check_rest(world, {'Alpha': directory, 'Beta': tmp_path / 'Beta'})
    finally:
        mongod.close()
        world.close()


@pytest.mark.parametrize('next_step', ['claim Auction', 'stop'])
def test_a_second_process_with_a_copy_of_the_directory_ends_the_first_one(world: World, tmp_path: Path, next_step: str):
    first = Probe(world, 'Alpha', f'start; new 101; save; wait go; {next_step}', tmp_path / 'Alpha')
    first.wait('waiting go')
    run = first.find('admitted').split()[1]

    # The locked files are of no use for a copy, and some systems do not let anybody read them
    shutil.copytree(tmp_path / 'Alpha', tmp_path / 'Copy', ignore=shutil.ignore_patterns('*.lock', '*.oplog'))
    second = Probe(world, 'Alpha', 'start; claim Weather; wait end; claim 101; claim Auction; save; stop', tmp_path / 'Copy')
    second.wait('waiting end')
    assert second.find('admitted').endswith(' continued nolog')

    world.signal('go')
    first.finish(code=1)
    messages = [line for line in first.log().partition('FATAL ERROR!')[2].splitlines() if line]
    assert messages[0] == f'Run {run} of node Alpha is over, the network record does not name this process any more', first.describe()

    first.mark_killed()
    world.signal('end')
    second.finish()
    assert second.find('claim 101') == 'claim 101 Owned 1'
    check_rest(world, {'Alpha': tmp_path / 'Copy'})


def test_one_directory_serves_one_process_at_a_time(world: World, tmp_path: Path):
    first = Probe(world, 'Alpha', 'start; new 101; save; wait go; change 101; claim Auction; save; stop', tmp_path / 'Alpha')
    first.wait('waiting go')
    run = first.find('admitted').split()[1]
    records = world.records()

    # The name of the node makes no difference
    for name in ('Alpha', 'Beta'):
        second = Probe(world, name, 'start', tmp_path / 'Alpha')
        second.finish()
        assert "Lock file of the node is held by another process or can't be opened" in second.find('failed')

    elsewhere = Probe(world, 'Alpha', 'start', tmp_path / 'Elsewhere')
    elsewhere.finish()
    assert elsewhere.report() == [f'refused RunsElsewhere {run}', 'stopped unsaved']

    # Nobody of them has left anything, and the first one goes on
    assert world.records() == records
    world.signal('go')
    first.finish()
    assert first.find('claim Auction') == 'claim Auction Owned 0'
    check_rest(world, {'Alpha': tmp_path / 'Alpha'})


def test_only_its_own_directory_proves_that_a_killed_node_is_over(world: World, tmp_path: Path):
    killed = Probe(world, 'Alpha', 'start; new 101; save; wait never', tmp_path / 'Alpha')
    killed.wait('waiting never')
    killed.kill()
    killed.bury()
    run = killed.find('admitted').split()[1]
    records = world.records()
    tokens = tmp_path / 'Alpha' / 'Node-Alpha.tokens'
    proof = tokens.read_bytes()

    for content, answer in ((None, f'refused RunsElsewhere {run}'), (b'', f'refused RunsElsewhere {run}'), (b'0' * 32 + b'\n', f'refused RunsElsewhere {run}'), (proof[:-1], 'Token file of the node is damaged')):
        tokens.unlink(missing_ok=True)
        if content is not None:
            tokens.write_bytes(content)
        refused = Probe(world, 'Alpha', 'start', tmp_path / 'Alpha')
        refused.finish()
        assert answer in refused.find('refused', 'failed'), refused.describe()

    assert world.records() == records

    # Until the node is back, its part belongs to nobody else, and a node with another name takes no proof out of the directory
    tokens.write_bytes(proof)
    other = Probe(world, 'Beta', 'start; claim 101; stop', tmp_path / 'Alpha')
    other.finish()
    assert other.find('claim') == 'claim 101 OtherOwner Alpha'
    assert tokens.read_bytes() == proof

    # The file is replaced and never written over: whoever dies in between still has the old one
    os.link(tokens, tmp_path / 'proof')
    back = Probe(world, 'Alpha', 'start; claim 101; save; stop', tmp_path / 'Alpha')
    back.finish()
    assert back.find('admitted').endswith(' continued nolog')
    assert back.find('claim') == 'claim 101 Owned 1'
    assert (tmp_path / 'proof').read_bytes() == proof

    # A node that has ended cleanly may go on anywhere
    moved = Probe(world, 'Alpha', 'start; claim 101; stop', tmp_path / 'Elsewhere')
    moved.finish()
    assert moved.find('admitted').endswith(' fresh nolog')
    check_rest(world, {'Alpha': tmp_path / 'Elsewhere', 'Beta': tmp_path / 'Alpha'})


def test_a_new_build_begins_when_the_old_one_has_ended(world: World, tmp_path: Path):
    def start(name: str, build: int, commands: str = 'start; stop') -> Probe:
        return Probe(world, name, commands, tmp_path / name, build=build)

    def answer(name: str, build: int) -> str:
        probe = start(name, build)
        probe.finish()
        return probe.find('refused', 'admitted')

    old = start('Beta', 1, 'start; wait go; claim Auction; stop')
    old.wait('waiting go')
    assert answer('Alpha', 2) == 'refused OtherBuild 0'
    world.signal('go')
    old.finish()
    assert answer('Alpha', 2).endswith(' fresh nolog')
    assert answer('Beta', 1) == 'refused OlderBuild 0'

    # Two killed nodes do not keep the new build out for ever: each start ends the run that it can prove to be over
    for name in ('Alpha', 'Beta'):
        probe = start(name, 2, 'start; wait never')
        probe.wait('waiting never')
        probe.kill()
        probe.bury()
    assert answer('Alpha', 3).startswith('refused OtherBuild ')
    assert answer('Beta', 3).endswith(' continued nolog')
    assert answer('Alpha', 3).endswith(' fresh nolog')
    check_rest(world, {name: tmp_path / name for name in ('Alpha', 'Beta')})


def test_a_process_ends_with_the_code_that_it_was_given(world: World, tmp_path: Path):
    # A supervisor has to tell a build that is too old from every other end
    for code in (78, 0, 1):
        Probe(world, 'Alpha', f'start; new {code + 1}; save; exit {code}', tmp_path / 'Alpha').finish(code)
        world.probes[-1].mark_killed()
        assert world.records()['NetworkState']['Network']['Alpha/State'] == 'Open'


@pytest.mark.skipif(not SERVER or os.name == 'nt', reason='Requires the command of a headless server, and a signal that asks it to stop')
def test_a_real_server_ends_with_a_code_that_says_why(tmp_path: Path):
    mongod = Mongod(tmp_path) if SERVER_STORAGE == 'Mongo' else None
    connection = connect_to_mongod(mongod.port) if mongod else f'{SERVER_STORAGE} {tmp_path / "storage"}'
    servers: list[subprocess.Popen] = []

    def read_log(server: subprocess.Popen) -> str:
        return (tmp_path / f'{servers.index(server)}.log').read_text(encoding='utf-8', errors='replace')

    def start(node: str, build: int, directory: str) -> subprocess.Popen:
        command = [
            *SERVER, '--ServerNetwork.DisableNetworking', 'True', '--Server.DbStorage', connection,
            '--Common.UserWritablePath', str(tmp_path / directory), '--Server.NodeName', node, '--Server.BuildNumber', str(build),
        ]
        with (tmp_path / f'{len(servers)}.log').open('w', encoding='utf-8') as stream:
            servers.append(subprocess.Popen(command, cwd=SERVER_DIRECTORY, env=os.environ | NO_LEFTOVERS, stdout=stream, stderr=subprocess.STDOUT))
        return servers[-1]

    def run(node: str, build: int, directory: str) -> subprocess.Popen:
        server = start(node, build, directory)
        deadline = time.monotonic() + TIMEOUT
        while 'Start server complete!' not in read_log(server):
            assert server.poll() is None and time.monotonic() < deadline, read_log(server)
            time.sleep(0.05)
        return server

    def check_end(server: subprocess.Popen, code: int, message: str) -> None:
        assert server.wait(timeout=TIMEOUT) == code, read_log(server)
        assert message in read_log(server), read_log(server)

    try:
        if mongod:
            mongod.start()
        first = run('Alpha', 5, 'Alpha')
        check_end(start('Beta', 4, 'Beta'), 78, 'Network runs a newer build')
        check_end(start('Beta', 6, 'Beta'), 1, 'Nodes of another build still have open runs')
        check_end(start('Beta', 5, 'Alpha'), 1, 'Lock file of the node is held by another process')
        first.kill()
        first.wait(timeout=TIMEOUT)
        check_end(start('Alpha', 5, 'Elsewhere'), 1, 'Another server runs with this Server.NodeName or has crashed in another directory')

        # A copy of the directory proves as much as the directory, so the process that has started last goes on
        first = run('Alpha', 5, 'Alpha')
        shutil.copytree(tmp_path / 'Alpha', tmp_path / 'Copy', ignore=shutil.ignore_patterns('*.lock'))
        second = run('Alpha', 5, 'Copy')
        first.terminate()
        check_end(first, 1, 'of node Alpha is over, the network record does not name this process any more')
        second.terminate()
        check_end(second, 0, 'Node Alpha closed run')

        newer = run('Beta', 6, 'Beta')
        newer.terminate()
        check_end(newer, 0, 'Node Beta closed run')
        check_end(start('Alpha', 5, 'Copy'), 78, 'Network runs a newer build')
    finally:
        for server in servers:
            if server.poll() is None:
                server.kill()
                server.wait(timeout=TIMEOUT)
        if mongod:
            mongod.close()
