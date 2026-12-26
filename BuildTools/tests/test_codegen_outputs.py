from __future__ import annotations

from argparse import Namespace
import os
from pathlib import Path
import stat
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import codegen  # noqa: E402


@pytest.fixture
def output(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> codegen.GeneratedOutput:
    monkeypatch.setattr(codegen, 'args', Namespace(verbose=False))
    monkeypatch.setattr(codegen, 'generated_file_list', ['Example.gen.cpp'])
    result = codegen.GeneratedOutput()
    result.create_file('Example.gen.cpp', str(tmp_path))
    result.write_line('// Reserved')
    result.write_line('int value;')
    return result


def test_line_boundary_changes_are_visible_to_consumers(tmp_path: Path, output: codegen.GeneratedOutput) -> None:
    path = tmp_path / 'Example.gen.cpp'
    path.write_text('// Reservedint value;\n', encoding='utf-8')
    if os.name == 'posix':
        path.chmod(0o640)
    original_mode = stat.S_IMODE(path.stat().st_mode)

    output.flush()
    assert path.read_text(encoding='utf-8') == '// Reserved\nint value;\n'
    assert stat.S_IMODE(path.stat().st_mode) == original_mode

    path.write_bytes(b'// Reserved\r\nint value;\r\n')
    os.utime(path, (1_600_000_000, 1_600_000_000))
    before = path.stat()
    output.flush()
    assert path.stat().st_mtime_ns == before.st_mtime_ns
    assert path.read_bytes() == b'// Reserved\r\nint value;\r\n'


def test_atomic_replace_failure_preserves_previous_file(
    tmp_path: Path, output: codegen.GeneratedOutput, monkeypatch: pytest.MonkeyPatch,
) -> None:
    path = tmp_path / 'Example.gen.cpp'
    path.write_bytes(b'previous\n')

    def reject(source: Path, destination: Path) -> None:
        assert source.parent == destination.parent == tmp_path
        assert source.read_text(encoding='utf-8') == '// Reserved\nint value;\n'
        assert destination.read_bytes() == b'previous\n'
        raise OSError('replace failed')

    monkeypatch.setattr(Path, 'replace', reject)
    with pytest.raises(OSError, match='replace failed'):
        output.flush()
    assert path.read_bytes() == b'previous\n'
    assert list(tmp_path.iterdir()) == [path]
