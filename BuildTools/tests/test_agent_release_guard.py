"""Tests of the agent release guard: role parsing, CMake cache checks and the binary build marker scan."""

from __future__ import annotations

import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import agent_release_guard as guard  # noqa: E402

ALL = 15


def write_binary(path: Path, *payloads: bytes) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(b"MZ" + b"\0" * 64 + b"\0".join(payloads) + b"\0" * 64)
    return path


def marker(roles: str) -> bytes:
    return guard.MARKER_PREFIX + roles.encode() + b";"


def test_roles_parse_like_the_cmake_option() -> None:
    assert guard.parse_roles("") == {}
    assert guard.parse_roles("none") == {}
    assert guard.parse_roles("Client Server:operate") == {"Client": ALL, "Server": 9}
    assert guard.parse_roles("Server:observe,operate;Baker:control") == {"Server": 9, "Baker": 3}
    assert guard.format_roles({"Server": 9}) == "Server:observe,operate"

    for wrong, message in (("Tester", "not one of"), ("Server:admin", "scope"), ("Client Client", "twice"), ("Server:", "must be")):
        with pytest.raises(guard.GuardError, match=message):
            guard.parse_roles(wrong)


def test_shipping_client_rejects_any_host(tmp_path: Path) -> None:
    clean = write_binary(tmp_path / "clean" / "Game_Client.exe", b"just code")
    hosted = write_binary(tmp_path / "hosted" / "Game_Client.exe", marker("Client=15"), guard.PROTOCOL_TEXT)
    legacy = write_binary(tmp_path / "legacy" / "Game_Client", guard.PROTOCOL_TEXT)
    (tmp_path / "clean" / "Resources.zip").write_bytes(marker("Client=15"))

    passed = guard.check_binaries([clean.parent], {})
    failed = guard.check_binaries([hosted.parent], {})
    unmarked = guard.check_binaries([legacy], {})

    assert passed["passed"] and passed["scanned"] == 1
    assert not failed["passed"] and "carries agent roles Client:observe,control,develop,operate" in failed["problems"][0]
    assert not unmarked["passed"] and "protocol text" in unmarked["problems"][0]


def test_server_package_carries_exactly_the_expected_roles(tmp_path: Path) -> None:
    exact = write_binary(tmp_path / "exact" / "Game_Server.exe", marker("Server=9"))
    wider = write_binary(tmp_path / "wider" / "libGame_Server.so", marker("Client=15+Server=15"))
    missing = write_binary(tmp_path / "missing" / "Game_Server.exe", b"no host")
    expected = guard.parse_roles("Server:observe,operate")

    assert guard.check_binaries([exact], expected)["passed"]
    assert "expected Server:observe,operate" in guard.check_binaries([wider], expected)["problems"][0]
    assert "no binary carries the agent host" in guard.check_binaries([missing], expected)["problems"][0]


def test_marker_split_across_read_chunks_is_found(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(guard, "CHUNK_SIZE", 7)
    binary = write_binary(tmp_path / "Game.dll", marker("Baker=3"))

    assert guard.scan_file(binary).markers == [{"Baker": 3}]


def test_paths_without_binaries_fail(tmp_path: Path) -> None:
    (tmp_path / "package").mkdir()
    (tmp_path / "package" / "readme.txt").write_text("not a binary", encoding="utf-8")

    result = guard.check_binaries([tmp_path / "package"], {})

    assert not result["passed"]
    assert result["scanned"] == 0
    assert "no executables" in result["problems"][0]


def test_config_allows_only_listed_roles_and_scopes(tmp_path: Path) -> None:
    cache = tmp_path / "CMakeCache.txt"
    cache.write_text("FO_DEV_NAME:STRING=Game\nFO_AGENT_INTERFACE_ROLES:STRING=Server:observe,operate\n", encoding="utf-8")
    empty = tmp_path / "Empty.txt"
    empty.write_text("FO_AGENT_INTERFACE_ROLES:STRING=\n", encoding="utf-8")

    assert guard.check_config(cache, guard.parse_roles("Server:observe,operate"))["passed"]
    assert guard.check_config(empty, {})["passed"]
    assert "not allowed" in guard.check_config(cache, {})["problems"][0]
    assert "beyond the allowed" in guard.check_config(cache, guard.parse_roles("Server:observe"))["problems"][0]


def test_cli_exit_codes(tmp_path: Path, capsys: pytest.CaptureFixture[str]) -> None:
    binary = write_binary(tmp_path / "Game_Client.exe", marker("Client=15"))

    assert guard.main(["binaries", str(binary), "--expect", "Client"]) == 0
    assert guard.main(["binaries", str(binary), "--expect", "none"]) == 1
    assert guard.main(["binaries", str(tmp_path / "absent"), "--expect", "none"]) == 2
    assert guard.main(["binaries", str(binary), "--expect", "Tester"]) == 2
    assert '"passed": true' in (guard.main(["binaries", str(binary), "--expect", "Client", "--json"]) == 0 and capsys.readouterr().out)
