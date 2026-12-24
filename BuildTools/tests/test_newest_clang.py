from __future__ import annotations

from pathlib import Path
import sys

import pytest


BUILDTOOLS_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BUILDTOOLS_DIR))

import buildtools


def test_only_the_newest_clang_lane_leaves_the_release_compiler() -> None:
    lanes = [name for name, target in buildtools.VALIDATION_TARGETS.items() if target.get("compiler") == "newest-clang"]

    assert lanes == ["linux-newest-clang"]
    assert buildtools.make_linux_build_env()["CXX"] == f"/usr/bin/clang++-{buildtools.CLANG_MAJOR}"
    assert buildtools.make_linux_build_env("newest-clang")["CC"] == f"/usr/bin/clang-{buildtools.NEWEST_CLANG_MAJOR}"
    assert buildtools.make_linux_build_env("newest-clang")["CXX"] == f"/usr/bin/clang++-{buildtools.NEWEST_CLANG_MAJOR}"
    assert buildtools.NEWEST_CLANG_MAJOR > buildtools.CLANG_MAJOR


def test_newest_clang_is_installed_only_on_request() -> None:
    assert "newest-clang-packages" not in buildtools.LINUX_FEATURE_PACKAGE_GROUPS["all-packages"]
    assert "newest-clang-packages" not in buildtools.HOST_DEFAULT_FEATURES["linux"]


@pytest.mark.parametrize(
    ("package", "major"),
    [
        ("clang-23", 23),
        ("clang-format-20", 20),
        ("lld-20", 20),
        ("clang-18", None),
        ("openjdk-17-jdk", None),
        ("python3", None),
        ("gcc-23", None),
    ],
)
def test_llvm_packages_name_their_repository(package: str, major: int | None) -> None:
    assert buildtools.resolve_llvm_apt_source_major(package) == major


def test_each_package_group_adds_the_repository_of_its_own_clang(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    downloads: list[str] = []
    commands: list[list[str]] = []

    def download(_url: str, path: Path, _what: str) -> None:
        downloads.append(path.name)
        path.write_text("", encoding="utf-8")

    monkeypatch.setattr(buildtools, "download_file", download)
    monkeypatch.setattr(buildtools, "run", lambda command, **_kwargs: commands.append(list(command)))
    monkeypatch.setattr(buildtools, "is_running_as_root", lambda: True)
    monkeypatch.setattr(buildtools.shutil, "which", lambda name: f"/usr/bin/{name}")

    buildtools.install_linux_packages("common-packages", tmp_path, False)
    buildtools.install_linux_packages("newest-clang-packages", tmp_path, False)
    buildtools.install_linux_packages("newest-clang-packages", tmp_path, False)

    base, newest = buildtools.CLANG_MAJOR, buildtools.NEWEST_CLANG_MAJOR
    installers = [f"llvm-installer-{base}.sh", f"llvm-installer-{newest}.sh"]
    assert downloads == installers
    assert [command for command in commands if command[0] == "bash"] == [
        ["bash", str(tmp_path / installers[0]), str(base)],
        ["bash", str(tmp_path / installers[1]), str(newest)],
    ]
    assert [command[-1] for command in commands if command[-2:-1] == ["install"]][-2:] == [f"clang-{newest}", f"clang-tools-{newest}"]


def test_missing_repository_is_reported_without_installing(tmp_path: Path) -> None:
    with pytest.raises(SystemExit, match="llvm-apt-source-23 is not ready"):
        buildtools.ensure_llvm_apt_source(tmp_path, 23, True)
