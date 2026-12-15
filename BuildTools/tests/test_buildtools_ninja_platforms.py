from __future__ import annotations

import os
from pathlib import Path
import sys

import pytest


BUILDTOOLS_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BUILDTOOLS_DIR))
import buildtools as _buildtools  # noqa: E402


@pytest.mark.parametrize("platform_name", sorted(_buildtools.ANDROID_ABI_BY_PLATFORM))
def test_android_configures_ninja_with_the_ndk_module_scanner(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, platform_name: str,
) -> None:
    monkeypatch.setattr(_buildtools, "discover_ninja", lambda: "/opt/ninja/ninja")
    ndk_root = tmp_path / "android-ndk"
    env = {"FO_ANDROID_NDK_ROOT": str(ndk_root), "FO_ANDROID_NATIVE_API_LEVEL_NUMBER": "23"}

    command = _buildtools.make_platform_configure_cmd(platform_name, str(tmp_path / "source"), [], env)

    assert command[:4] == ["cmake", "-G", "Ninja Multi-Config", "-DCMAKE_MAKE_PROGRAM=/opt/ninja/ninja"]
    scanner_args = [arg for arg in command if arg.startswith("-DCMAKE_CXX_COMPILER_CLANG_SCAN_DEPS=")]
    assert len(scanner_args) == 1
    scanner = scanner_args[0].split("=", 1)[1]
    assert scanner.startswith(_buildtools.to_cmake_path(str(ndk_root)) + "/toolchains/llvm/prebuilt/")
    assert scanner.rsplit("/", 1)[1] in ("clang-scan-deps", "clang-scan-deps.exe")


def test_web_configures_ninja_multi_config(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(_buildtools, "discover_ninja", lambda: "/opt/ninja/ninja")

    command = _buildtools.make_emsdk_configure_cmd(tmp_path / "Emscripten.cmake")

    assert command[:4] == ["cmake", "-G", "Ninja Multi-Config", "-DCMAKE_MAKE_PROGRAM=/opt/ninja/ninja"]


@pytest.mark.parametrize(("static_roles", "generator"), [("", "Unix Makefiles"), ("Server", "Ninja Multi-Config")])
def test_linux_configures_ninja_only_for_linked_native_script_roles(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, static_roles: str, generator: str,
) -> None:
    monkeypatch.setattr(_buildtools, "discover_ninja", lambda: "/opt/ninja/ninja")
    env = {"FO_NATIVE_SCRIPTING_STATIC_ROLES": static_roles}

    command = _buildtools.make_platform_configure_cmd("linux", str(tmp_path / "source"), [], env)

    assert command[:3] == ["cmake", "-G", generator]


@pytest.mark.skipif(os.name == "nt", reason="Windows resolves the Ninja of Visual Studio")
def test_posix_ninja_discovery_accepts_the_debian_name(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(_buildtools.shutil, "which", lambda name: "/usr/bin/ninja-build" if name == "ninja-build" else None)

    assert _buildtools.discover_ninja() == "/usr/bin/ninja-build"


@pytest.mark.skipif(os.name == "nt", reason="Windows resolves the Ninja of Visual Studio")
def test_posix_ninja_discovery_names_the_host_packages(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(_buildtools.shutil, "which", lambda name: None)

    with pytest.raises(SystemExit, match="common-packages host feature"):
        _buildtools.discover_ninja()
