from __future__ import annotations

import errno
import io
import json
import os
import sys
import warnings
import zipfile
import zlib
from pathlib import Path

import pytest


BUILDTOOLS_DIR = Path(__file__).resolve().parents[1]

sys.path.insert(0, str(BUILDTOOLS_DIR))
import package as _package  # noqa: E402


def test_resource_pack_validation_rejects_corrupted_entry(tmp_path: Path) -> None:
    base_path = tmp_path / "Pack"
    base_path.mkdir()
    source_path = base_path / "payload.txt"
    source_path.write_bytes(b"resource payload" * 64)
    archive_path = tmp_path / "resources.zip"

    packager = _package.Packager.__new__(_package.Packager)
    packager.resource_pack_compress_level = 6

    with zipfile.ZipFile(archive_path, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
        packager.write_stable_zip_entry(archive, str(source_path), "payload.txt")

    with zipfile.ZipFile(archive_path) as archive:
        info = archive.getinfo("payload.txt")
        with archive_path.open("r+b") as archive_file:
            archive_file.seek(info.header_offset)
            local_header = archive_file.read(30)
            name_length = int.from_bytes(local_header[26:28], "little")
            extra_length = int.from_bytes(local_header[28:30], "little")
            corrupt_offset = info.header_offset + 30 + name_length + extra_length + info.compress_size // 2
            archive_file.seek(corrupt_offset)
            original = archive_file.read(1)
            archive_file.seek(corrupt_offset)
            archive_file.write(bytes([original[0] ^ 0xFF]))

    with pytest.raises(AssertionError, match="Resource pack validation failed.*payload.txt"):
        _package.validate_resource_zip(archive_path, ["payload.txt"])


def _make_resource_packager() -> _package.Packager:
    packager = _package.Packager.__new__(_package.Packager)
    packager.resource_pack_compress_level = 6
    packager.resource_pack_min_compress_gain = 5
    packager.resource_archive_paths = {}
    return packager


def test_resource_pack_write_validates_finished_archive(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    base_path = tmp_path / "Pack"
    base_path.mkdir()
    source_path = base_path / "payload.txt"
    source_path.write_text("payload", encoding="utf-8")
    archive_path = tmp_path / "resources.fores"
    validated: list[tuple[Path, list[str]]] = []

    def record_validation(path: str | Path, entries: list[str]) -> None:
        validated.append((Path(path), entries))

    monkeypatch.setattr(_package, "validate_resource_pack", record_validation)

    packager = _make_resource_packager()
    packager.write_resource_pack_files(str(archive_path), str(base_path), [str(source_path)])

    assert validated == [(archive_path, ["payload.txt"])]


def test_resource_archive_cache_key_uses_names_content_and_compression(tmp_path: Path) -> None:
    source = tmp_path / "payload.txt"
    source.write_bytes(b"payload")
    packager = _make_resource_packager()

    baseline = packager.resource_archive_cache_key([("payload.txt", str(source))])
    os.utime(source, (1_900_000_000, 1_900_000_000))
    assert packager.resource_archive_cache_key([("payload.txt", str(source))]) == baseline
    assert packager.resource_archive_cache_key([("renamed.txt", str(source))]) != baseline

    packager.resource_pack_compress_level = 7
    assert packager.resource_archive_cache_key([("payload.txt", str(source))]) != baseline

    packager.resource_pack_compress_level = 6
    packager.resource_pack_min_compress_gain = 6
    assert packager.resource_archive_cache_key([("payload.txt", str(source))]) != baseline

    packager.resource_pack_min_compress_gain = 5
    source.write_bytes(b"changed")
    assert packager.resource_archive_cache_key([("payload.txt", str(source))]) != baseline


def test_resource_archive_cache_hit_skips_compression(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    base_path = tmp_path / "Pack"
    base_path.mkdir()
    source = base_path / "payload.txt"
    source.write_bytes(b"payload")
    output = tmp_path / "cached.fores"
    packager = _make_resource_packager()
    real_write = _package.write_resource_pack

    def helper(action: str, _key: str, archive_path: str) -> int:
        assert action == "restore"
        real_write(archive_path, [("payload.txt", str(source))], 6, 5)
        return 0

    monkeypatch.setattr(packager, "run_resource_archive_cache_helper", helper)
    monkeypatch.setattr(
        _package, "write_resource_pack",
        lambda *_: pytest.fail("a cache hit must not compress the resource files"))

    packager.write_resource_pack_files(str(output), str(base_path), [str(source)])

    _package.validate_resource_pack(output, ["payload.txt"])


def test_resource_archive_cache_miss_is_stored_after_validation(
        tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    base_path = tmp_path / "Pack"
    base_path.mkdir()
    source = base_path / "payload.txt"
    source.write_bytes(b"payload")
    output = tmp_path / "created.fores"
    packager = _make_resource_packager()
    actions: list[str] = []

    def helper(action: str, _key: str, archive_path: str) -> int:
        actions.append(action)
        assert Path(archive_path) == output
        return _package.RESOURCE_ARCHIVE_CACHE_MISS if action == "restore" else 0

    monkeypatch.setattr(packager, "run_resource_archive_cache_helper", helper)
    packager.write_resource_pack_files(str(output), str(base_path), [str(source)])

    assert actions == ["restore", "store"]
    _package.validate_resource_pack(output, ["payload.txt"])


def test_resource_archive_cache_helper_receives_the_generic_protocol(
        tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    helper = tmp_path / "helper.py"
    report = tmp_path / "argv.json"
    helper.write_text(
        "import json, os, sys\n"
        "open(os.environ['HELPER_REPORT'], 'w', encoding='utf-8').write(json.dumps(sys.argv[1:]))\n"
        "raise SystemExit(2)\n",
        encoding="utf-8")
    monkeypatch.setenv(_package.RESOURCE_ARCHIVE_CACHE_HELPER_ENV, str(helper))
    monkeypatch.setenv("HELPER_REPORT", str(report))
    packager = _package.Packager.__new__(_package.Packager)

    status = packager.run_resource_archive_cache_helper("restore", "a" * 64, str(tmp_path / "pack.fores"))

    assert status == _package.RESOURCE_ARCHIVE_CACHE_MISS
    assert json.loads(report.read_text(encoding="utf-8")) == [
        "restore", "--key", "a" * 64, "--archive", str(tmp_path / "pack.fores")]


def test_unavailable_resource_archive_cache_is_not_probed_again(
        tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    helper = tmp_path / "helper.py"
    helper.write_text("raise SystemExit(3)\n", encoding="utf-8")
    monkeypatch.setenv(_package.RESOURCE_ARCHIVE_CACHE_HELPER_ENV, str(helper))
    packager = _package.Packager.__new__(_package.Packager)

    first_status = packager.run_resource_archive_cache_helper(
        "restore", "a" * 64, str(tmp_path / "first.fores"))
    second_status = packager.run_resource_archive_cache_helper(
        "restore", "b" * 64, str(tmp_path / "second.fores"))

    assert first_status == _package.RESOURCE_ARCHIVE_CACHE_UNAVAILABLE
    assert second_status is None


def test_unavailable_resource_archive_cache_falls_back_to_compression(
        tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    base_path = tmp_path / "Pack"
    base_path.mkdir()
    source = base_path / "payload.txt"
    source.write_bytes(b"payload")
    output = tmp_path / "created.fores"
    helper = tmp_path / "helper.py"
    helper.write_text("raise SystemExit(3)\n", encoding="utf-8")
    monkeypatch.setenv(_package.RESOURCE_ARCHIVE_CACHE_HELPER_ENV, str(helper))
    packager = _make_resource_packager()

    packager.write_resource_pack_files(str(output), str(base_path), [str(source)])

    _package.validate_resource_pack(output, ["payload.txt"])


def test_repeated_resource_archive_in_one_package_is_copied_locally(
        tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    base_path = tmp_path / "Pack"
    base_path.mkdir()
    source = base_path / "payload.txt"
    source.write_bytes(b"payload")
    first = tmp_path / "first.fores"
    second = tmp_path / "second.fores"
    packager = _make_resource_packager()

    packager.write_resource_pack_files(str(first), str(base_path), [str(source)])
    monkeypatch.setattr(
        _package, "write_resource_pack",
        lambda *_: pytest.fail("an identical archive in one package must be copied locally"))
    packager.write_resource_pack_files(str(second), str(base_path), [str(source)])

    assert second.read_bytes() == first.read_bytes()


def test_overwritten_resource_archive_does_not_leave_a_stale_local_key(tmp_path: Path) -> None:
    base_path = tmp_path / "Pack"
    base_path.mkdir()
    source = base_path / "payload.txt"
    source.write_bytes(b"first")
    output = tmp_path / "resources.fores"
    packager = _make_resource_packager()
    first_key = packager.resource_archive_cache_key([("payload.txt", str(source))])

    packager.write_resource_pack_files(str(output), str(base_path), [str(source)])
    source.write_bytes(b"second")
    second_key = packager.resource_archive_cache_key([("payload.txt", str(source))])
    packager.write_resource_pack_files(str(output), str(base_path), [str(source)])

    assert first_key not in packager.resource_archive_paths
    assert packager.resource_archive_paths == {second_key: str(output)}


def test_embedded_pack_is_validated_before_it_is_embedded(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    base_path = tmp_path / "Pack"
    nested_path = base_path / "nested"
    nested_path.mkdir(parents=True)
    first_file = base_path / "z.txt"
    second_file = nested_path / "b.txt"
    first_file.write_text("embedded payload", encoding="utf-8")
    second_file.write_text("nested payload", encoding="utf-8")
    validated: list[list[str]] = []

    packager = _package.Packager.__new__(_package.Packager)
    packager.bundle_compress_level = 6

    real_validate = _package.validate_resource_zip

    def record_validation(source: object, entries: list[str], description: str | None = None) -> None:
        validated.append(entries)
        real_validate(source, entries, description)

    monkeypatch.setattr(_package, "validate_resource_zip", record_validation)

    data = packager.make_embedded_pack([str(second_file), str(first_file)], str(base_path))

    assert validated == [["nested/b.txt", "z.txt"]]

    with zipfile.ZipFile(io.BytesIO(data[4:])) as archive:
        assert [info.filename for info in archive.infolist()] == ["nested/b.txt", "z.txt"]


def test_embedded_pack_does_not_take_the_level_of_the_outer_bundles(tmp_path: Path) -> None:
    # The pack goes into a field of a fixed size, so a fast level of the bundles must not make it larger
    source = tmp_path / "Pack" / "payload.txt"
    source.parent.mkdir()
    source.write_text("".join(f"line {index % 97} of {index}\n" for index in range(4000)), encoding="utf-8")
    packs: set[bytes] = set()

    for level in (0, 1, 9):
        packager = _package.Packager.__new__(_package.Packager)
        packager.bundle_compress_level = level
        packs.add(packager.make_embedded_pack([str(source)], str(source.parent)))

    assert len(packs) == 1

    with zipfile.ZipFile(io.BytesIO(packs.pop()[4:])) as archive:
        assert archive.read("payload.txt") == source.read_bytes()
        assert archive.getinfo("payload.txt").compress_size < len(zlib.compress(source.read_bytes(), 1))


def test_embedded_pack_ignores_input_mtime(tmp_path: Path) -> None:
    # The bundled runtime must stay byte-identical to the PlatformBinaries payload, or the updater sees a change
    # that is not there, so file times and attributes never reach the archive
    base_path = tmp_path / "Pack"
    nested_path = base_path / "nested"
    nested_path.mkdir(parents=True)
    first_file = base_path / "z.txt"
    second_file = nested_path / "b.txt"
    first_file.write_text("same content\n", encoding="utf-8")
    second_file.write_text("more content\n", encoding="utf-8")

    packager = _package.Packager.__new__(_package.Packager)
    packager.bundle_compress_level = 6
    files = [str(second_file), str(first_file)]

    first_bytes = packager.make_embedded_pack(files, str(base_path))
    os.utime(first_file, (1_800_000_000, 1_800_000_000))
    os.utime(second_file, (1_900_000_000, 1_900_000_000))
    second_bytes = packager.make_embedded_pack(files, str(base_path))

    assert second_bytes == first_bytes

    with zipfile.ZipFile(io.BytesIO(second_bytes[4:])) as archive:
        infos = archive.infolist()
        assert {info.date_time for info in infos} == {(1980, 1, 1, 0, 0, 0)}
        assert {info.create_system for info in infos} == {3}
        assert {info.external_attr for info in infos} == {0o644 << 16}


def test_single_zip_merge_coalesces_identical_package_entries(tmp_path: Path) -> None:
    first_part = tmp_path / "first"
    second_part = tmp_path / "second"
    first_part.mkdir()
    second_part.mkdir()

    (first_part / "shared.dll").write_bytes(b"same runtime")
    (first_part / "first.exe").write_bytes(b"first")
    (second_part / "shared.dll").write_bytes(b"same runtime")
    (second_part / "second.exe").write_bytes(b"second")

    archive_path = tmp_path / "package.zip"
    _package.make_zip(archive_path, first_part, 6)
    with warnings.catch_warnings():
        warnings.simplefilter("error")
        _package.make_zip(archive_path, second_part, 6, "a")

    with zipfile.ZipFile(archive_path) as archive:
        archive_names = [info.filename for info in archive.infolist()]
        assert len(archive_names) == len(set(archive_names)) == 3
        assert set(archive_names) == {"shared.dll", "first.exe", "second.exe"}
        assert archive.read("shared.dll") == b"same runtime"


def test_single_zip_merge_rejects_conflicting_package_entries(tmp_path: Path) -> None:
    first_part = tmp_path / "first"
    second_part = tmp_path / "second"
    first_part.mkdir()
    second_part.mkdir()

    (first_part / "shared.dll").write_bytes(b"first runtime")
    (second_part / "shared.dll").write_bytes(b"second runtime")

    archive_path = tmp_path / "package.zip"
    _package.make_zip(archive_path, first_part, 6)

    with pytest.raises(AssertionError, match="Conflicting zip entry while merging package parts: shared.dll"):
        _package.make_zip(archive_path, second_part, 6, "a")


def _distribution_packager(tmp_path: Path, packs: set[str]) -> _package.Packager:
    import argparse

    packager = _package.Packager.__new__(_package.Packager)
    packager.args = argparse.Namespace(target="Client", config="Cleanup", platform="Windows")
    packager.pack_args = packs | {"NoRes", "Raw"}
    packager.output_path = str(tmp_path / "output")
    Path(packager.output_path).mkdir()
    packager.target_output_path = str(Path(packager.output_path) / "FO-Client-Cleanup")
    packager.bundle_compress_level = 6
    packager.logical_file_modes = {}

    def populate() -> None:
        (Path(packager.target_output_path) / "payload.txt").write_bytes(b"package payload")

    packager.select_platform_packager = lambda: populate
    packager.sign_windows_binaries = lambda: None
    packager.persist_logical_file_modes = lambda: None
    return packager


def test_failed_bundle_cleanup_removes_partial_zip(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    packager = _distribution_packager(tmp_path, {"Zip"})
    archive_path = Path(packager.target_output_path + ".zip")
    disk_full = OSError(errno.ENOSPC, "injected disk exhaustion")
    real_write = zipfile.ZipFile.write
    wrote_payload = []

    def write_then_fail(archive, *args, **kwargs):
        real_write(archive, *args, **kwargs)
        wrote_payload.append(archive_path.is_file())
        raise disk_full

    monkeypatch.setattr(zipfile.ZipFile, "write", write_then_fail)
    with pytest.raises(OSError) as raised:
        packager.run()

    assert raised.value is disk_full
    assert wrote_payload == [True]
    assert not Path(packager.target_output_path).exists()
    assert not archive_path.exists()


def test_failed_bundle_cleanup_removes_zip_after_later_installer_error(tmp_path: Path) -> None:
    packager = _distribution_packager(tmp_path, {"Zip", "Wix"})
    archive_path = Path(packager.target_output_path + ".zip")
    installer_error = RuntimeError("injected installer error")

    def fail_installer():
        assert archive_path.is_file()
        raise installer_error

    packager.make_wix_installer = fail_installer
    with pytest.raises(RuntimeError) as raised:
        packager.run()

    assert raised.value is installer_error
    assert not archive_path.exists()


def test_failed_bundle_cleanup_keeps_primary_error_if_zip_removal_fails(
        tmp_path: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]) -> None:
    packager = _distribution_packager(tmp_path, {"Zip", "Wix"})
    archive_path = Path(packager.target_output_path + ".zip")
    primary_error = RuntimeError("injected installer error")
    real_remove = os.remove

    def fail_installer():
        raise primary_error

    def deny_archive_removal(path, *args, **kwargs):
        if str(path) == str(archive_path):
            raise PermissionError(errno.EACCES, "injected locked archive")
        return real_remove(path, *args, **kwargs)

    packager.make_wix_installer = fail_installer
    monkeypatch.setattr(_package.os, "remove", deny_archive_removal)
    with pytest.raises(RuntimeError) as raised:
        packager.run()

    assert raised.value is primary_error
    assert archive_path.is_file()
    assert "injected locked archive" in capsys.readouterr().out


def test_failed_bundle_before_zip_creation_keeps_primary_error(tmp_path: Path) -> None:
    packager = _distribution_packager(tmp_path, {"Zip"})
    primary_error = RuntimeError("injected platform error")

    def fail_platform():
        raise primary_error

    packager.select_platform_packager = lambda: fail_platform
    with pytest.raises(RuntimeError) as raised:
        packager.run()

    assert raised.value is primary_error
    assert not Path(packager.target_output_path + ".zip").exists()


def test_failed_bundle_cleanup_keeps_primary_error_and_continues_past_denied_portable_artifact(
        tmp_path: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]) -> None:
    artifacts_path = tmp_path / "portable-artifacts"
    artifacts_path.mkdir()
    denied_path = artifacts_path / "FO-Client-Denied.AppImage"
    missing_path = artifacts_path / "FO-Client-Missing.AppImage"
    later_path = artifacts_path / "FO-Client-Later.AppImage"
    unowned_path = artifacts_path / "unowned-neighbor.AppImage"
    denied_path.write_bytes(b"denied artifact")
    later_path.write_bytes(b"later artifact")
    unowned_path.write_bytes(b"unowned artifact")

    packager = _distribution_packager(tmp_path, set())
    packager.portable_artifacts = [str(denied_path), str(missing_path), str(later_path)]
    primary_error = RuntimeError("injected primary packaging error")
    real_unlink = Path.unlink

    def fail_platform() -> None:
        raise primary_error

    def deny_owned_artifact(path: Path, *args: object, **kwargs: object) -> None:
        if path == denied_path:
            raise PermissionError(errno.EACCES, "injected portable artifact denial")
        real_unlink(path, *args, **kwargs)

    packager.select_platform_packager = lambda: fail_platform
    monkeypatch.setattr(Path, "unlink", deny_owned_artifact)

    with pytest.raises(RuntimeError) as raised:
        packager.run()

    assert raised.value is primary_error
    assert not Path(packager.target_output_path).exists()
    assert denied_path.is_file()
    assert denied_path.read_bytes() == b"denied artifact"
    assert not missing_path.exists()
    assert not later_path.exists()
    assert unowned_path.read_bytes() == b"unowned artifact"

    output = capsys.readouterr().out
    assert "[Package] Failed to clean portable package artifact after packaging error:" in output
    assert str(denied_path) in output
    assert "injected portable artifact denial" in output
    assert str(missing_path) not in output


def test_failed_bundle_cleanup_ignores_missing_portable_artifact(
        tmp_path: Path, capsys: pytest.CaptureFixture[str]) -> None:
    artifacts_path = tmp_path / "portable-artifacts"
    artifacts_path.mkdir()
    missing_path = artifacts_path / "FO-Client-Missing.AppImage"
    removed_path = artifacts_path / "FO-Client-Removed.AppImage"
    removed_path.write_bytes(b"removed artifact")

    packager = _distribution_packager(tmp_path, set())
    packager.portable_artifacts = [str(missing_path), str(removed_path)]
    primary_error = RuntimeError("injected primary packaging error")

    def fail_platform() -> None:
        raise primary_error

    packager.select_platform_packager = lambda: fail_platform
    with pytest.raises(RuntimeError) as raised:
        packager.run()

    assert raised.value is primary_error
    assert not missing_path.exists()
    assert not removed_path.exists()
    assert str(missing_path) not in capsys.readouterr().out


def test_failed_bundle_cleanup_keeps_single_zip_aggregate(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    packager = _distribution_packager(tmp_path, {"SingleZip"})
    aggregate = Path(packager.output_path) / (Path(packager.output_path).name + ".zip")
    with zipfile.ZipFile(aggregate, "w") as archive:
        archive.writestr("previous-part.txt", b"previous successful part")
    real_write = zipfile.ZipFile.write

    def write_then_fail(archive, *args, **kwargs):
        real_write(archive, *args, **kwargs)
        raise OSError(errno.ENOSPC, "injected disk exhaustion")

    monkeypatch.setattr(zipfile.ZipFile, "write", write_then_fail)
    with pytest.raises(OSError, match="injected disk exhaustion"):
        packager.run()

    with zipfile.ZipFile(aggregate) as archive:
        assert archive.read("previous-part.txt") == b"previous successful part"


def test_successful_bundle_keeps_dedicated_zip(tmp_path: Path) -> None:
    packager = _distribution_packager(tmp_path, {"Zip"})
    packager.run()

    with zipfile.ZipFile(packager.target_output_path + ".zip") as archive:
        assert archive.read("payload.txt") == b"package payload"
