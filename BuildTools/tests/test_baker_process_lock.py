from __future__ import annotations

import contextlib
import hashlib
import os
import subprocess
import time
from pathlib import Path

import pytest


pytestmark = pytest.mark.skipif(
    not os.environ.get('FO_TEST_UNIT_TEST_BINARY') or not os.environ.get('FO_TEST_BAKER_BINARY'),
    reason='Requires configured native unit tests and baker binaries',
)


# Headless batch applications initialize the null renderer from the supplied config
HEADLESS_SETTINGS = "View.ScreenWidth = 1024\nView.ScreenHeight = 768\nCommon.CachePath = Cache\n"


@contextlib.contextmanager
def held_lock(path: Path, directory: Path, *, abrupt: bool = False):
    ready = directory / 'owner.ready'
    release = directory / 'owner.release'
    log = directory / 'owner.log'
    env = os.environ | {
        'FO_LOCK_PROBE_PATH': str(path),
        'FO_LOCK_PROBE_READY': str(ready),
        'FO_LOCK_PROBE_RELEASE': str(release),
    }
    with log.open('w', encoding='utf-8') as stream:
        process = subprocess.Popen(
            [os.environ['FO_TEST_UNIT_TEST_BINARY'], 'ExclusiveFileLockProcessProbe', '--skip-benchmarks'],
            cwd=directory, env=env, stdout=stream, stderr=subprocess.STDOUT,
        )
        try:
            deadline = time.monotonic() + 20
            while not ready.exists():
                assert process.poll() is None, log.read_text(encoding='utf-8', errors='replace')
                assert time.monotonic() < deadline, 'Lock owner did not become ready'
                time.sleep(0.01)
            yield process
        finally:
            if abrupt:
                process.kill()
            else:
                release.write_text('release', encoding='utf-8')
            try:
                code = process.wait(timeout=15)
                if not abrupt:
                    assert code == 0, log.read_text(encoding='utf-8', errors='replace')
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait(timeout=5)


def bake(config: Path, directory: Path, *, force: bool = False) -> subprocess.CompletedProcess:
    return subprocess.run(
        [os.environ['FO_TEST_BAKER_BINARY'], '-ApplyConfig', str(config),
         '-Baking.ForceBaking', str(force)],
        cwd=directory, capture_output=True, text=True, encoding='utf-8', errors='replace', timeout=30,
    )


def snapshot(directory: Path) -> dict[str, str]:
    return {
        path.relative_to(directory).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest()
        for path in directory.rglob('*') if path.is_file()
    }


@pytest.mark.parametrize('abrupt', [False, True])
def test_contending_baker_preserves_completed_outputs_and_retries_after_exit(tmp_path: Path, abrupt: bool):
    output = tmp_path / 'Ресурсы' / 'Baking'
    source = tmp_path / 'input'
    source.mkdir()
    (source / 'data.json').write_text('{"value":42}\n', encoding='utf-8')
    config = tmp_path / 'Lock.fomain'
    config.write_text(HEADLESS_SETTINGS + f'''Baking.BakeOutput = {output.as_posix()}
Baking.SingleThreadBaking = false
Baking.RawCopyFileExtensions = json
[ResourcePack]
Name = Core
InputDirs = input
Bakers = RawCopy
''', encoding='utf-8')
    first = bake(config, tmp_path)
    assert first.returncode == 0, first.stdout + first.stderr
    before = snapshot(output)
    assert 'Resources.build-hash' in before
    assert 'Resources.baking-config-hash' in before
    assert 'Baking.report.json' in before
    assert 'Baking.full.report.json' in before
    lock_path = output.with_name(output.name + '.lock')
    with held_lock(lock_path, tmp_path, abrupt=abrupt):
        for force in [False, True]:
            contender = bake(config, tmp_path, force=force)
            assert contender.returncode != 0
            assert 'Resource baking output lock is unavailable' in contender.stdout + contender.stderr
            assert snapshot(output) == before
    retried = bake(config, tmp_path, force=True)
    assert retried.returncode == 0, retried.stdout + retried.stderr
    assert (output / 'Core/data.json').read_text(encoding='utf-8') == '{"value":42}\n'
    assert lock_path.is_file()


def test_debug_diagnostics_owner_preserves_an_unstarted_output(tmp_path: Path):
    if not os.environ.get('FO_TEST_AS_DEBUG'):
        pytest.skip('Requires an AS_DEBUG baker')
    output = tmp_path / 'separate-output'
    config = tmp_path / 'DebugLock.fomain'
    (tmp_path / 'scripts').mkdir()
    (tmp_path / 'scripts/Test.fos').write_text('namespace DebugLock { void Touch() {} }\n', encoding='utf-8')
    config.write_text(HEADLESS_SETTINGS + f'''Baking.BakeOutput = {output.as_posix()}
[ResourcePack]
Name = Scripts
InputDirs = scripts
Bakers = AngelScript
''', encoding='utf-8')
    with held_lock(tmp_path / 'AS_DEBUG.lock', tmp_path):
        contender = bake(config, tmp_path)
        assert contender.returncode != 0
        assert 'AngelScript debug output lock is unavailable' in contender.stdout + contender.stderr
        assert not output.exists()


@pytest.mark.skipif(not os.environ.get('FO_TEST_MANAGED_BAKER_BINARY'), reason='Requires the standalone Managed baker')
def test_managed_baker_respects_the_lock_and_invalidates_the_selection(tmp_path: Path):
    output = tmp_path / 'Ресурсы' / 'Baking'
    source = tmp_path / 'scripts'
    source.mkdir()
    (source / 'Game.cs').write_text('namespace Game;\n', encoding='utf-8')
    config = tmp_path / 'Managed.fomain'
    config.write_text(HEADLESS_SETTINGS + f'''Baking.BakeOutput = {output.as_posix()}/
[ResourcePack]
Name = Metadata
InputDirs = scripts
Bakers = Metadata
''', encoding='utf-8')

    first = bake(config, tmp_path)
    assert first.returncode == 0, first.stdout + first.stderr
    before = snapshot(output)
    assert 'Resources.usage.json' in before and 'Resources.build-hash' in before
    assert 'Metadata/Metadata.fometa-client' in before

    def compile_metadata():
        return subprocess.run(
            [os.environ['FO_TEST_MANAGED_BAKER_BINARY'], '-ApplyConfig', str(config)],
            cwd=tmp_path, capture_output=True, text=True, encoding='utf-8', errors='replace', timeout=30,
        )

    with held_lock(output.with_name(output.name + '.lock'), tmp_path):
        refused = compile_metadata()
        assert refused.returncode != 0
        assert 'Resource baking output lock is unavailable' in refused.stdout + refused.stderr
        assert snapshot(output) == before

    compiled = compile_metadata()
    assert compiled.returncode == 0, compiled.stdout + compiled.stderr
    assert not (output / 'Resources.build-hash').exists()
    assert not (output / 'Resources.usage.json').exists()
    assert (output / 'Metadata/Metadata.fometa-client').is_file()

    restored = bake(config, tmp_path)
    assert restored.returncode == 0, restored.stdout + restored.stderr
    assert (output / 'Resources.usage.json').is_file()
    assert (output / 'Resources.build-hash').is_file()

    (source / 'Game.cs').write_text('///@ Unknown Tag\n', encoding='utf-8')
    failed = compile_metadata()
    assert failed.returncode != 0
    assert 'unknown tag name' in failed.stdout + failed.stderr
    assert not (output / 'Resources.build-hash').exists()
    assert not (output / 'Resources.usage.json').exists()
