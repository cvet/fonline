from __future__ import annotations

from pathlib import Path
import sys
from unittest.mock import ANY

import pytest


BUILDTOOLS_DIR = Path(__file__).resolve().parents[1]

sys.path.insert(0, str(BUILDTOOLS_DIR))
import buildtools as _buildtools  # noqa: E402


def test_android_sdk_workspace_uses_android_cli(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    workspace = tmp_path / "workspace"
    android_cli = workspace / "android-sdk" / "cmdline-tools" / "latest" / "bin" / "android"
    captured: list[tuple[list[object], dict[str, object]]] = []

    monkeypatch.setattr(_buildtools, "download_file", lambda *_args: None)
    monkeypatch.setattr(_buildtools, "extract_zip_with_permissions", lambda *_args: android_cli.parent.mkdir(parents=True))
    monkeypatch.setattr(_buildtools.shutil, "move", lambda *_args: None)
    monkeypatch.setattr(_buildtools, "remove_path_if_exists", lambda *_args: None)
    monkeypatch.setattr(_buildtools, "resolve_android_cli", lambda _path: android_cli)
    monkeypatch.setattr(_buildtools, "run", lambda command, **kwargs: captured.append((command, kwargs)))

    _buildtools.prepare_android_sdk_workspace(
        {
            "FO_WORKSPACE": str(workspace),
            "FO_ANDROID_SDK_VERSION": "15859902",
        }
    )

    assert captured == [
        (
            [
                android_cli,
                "--no-metrics",
                f"--sdk={workspace / 'android-sdk'}",
                "sdk",
                "install",
                "platform-tools",
                "build-tools/36.0.0",
                "platforms/android-35",
            ],
            {"cwd": None, "env": ANY},
        )
    ]


@pytest.mark.parametrize(
    "system, machine, tag",
    [
        ("win32", "AMD64", "win"),
        ("linux", "x86_64", "linux"),
        ("darwin", "arm64", "mac_arm64"),
        ("darwin", "x86_64", "mac_x86_64"),
    ],
)
def test_android_sdk_archive_names_the_host_architecture_on_macos(monkeypatch: pytest.MonkeyPatch, system: str, machine: str, tag: str) -> None:
    # Since command-line tools 22.0 the macOS archive is published once per architecture
    monkeypatch.setattr(_buildtools.os, "name", "nt" if system == "win32" else "posix")
    monkeypatch.setattr(_buildtools.sys, "platform", system)
    monkeypatch.setattr(_buildtools.platform, "machine", lambda: machine)

    assert _buildtools.build_android_sdk_archive_name({"FO_ANDROID_SDK_VERSION": "16111833"}) == f"commandlinetools-{tag}-16111833_latest.zip"
