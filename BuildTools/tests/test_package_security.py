from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock


ENGINE_ROOT = Path(__file__).resolve().parents[2]
BUILDTOOLS_DIR = ENGINE_ROOT / "BuildTools"
sys.path.insert(0, str(BUILDTOOLS_DIR))

import foconfig  # noqa: E402
import package as package_tool  # noqa: E402


def _config(lines: list[str]) -> foconfig.ConfigParser:
    config = foconfig.ConfigParser()
    config.loadFromLines(lines)
    return config


class PackageSecurityTests(unittest.TestCase):
    def test_windows_signing_hook_is_a_non_secret_project_path(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            hook = root / "sign-hook"
            hook.write_text("fixture", encoding="utf-8")
            binary = root / "Fixture.dll"
            binary.write_bytes(b"fixture")

            config = _config(["Packaging.CodeSigningHook = sign-hook"])
            packager = package_tool.Packager.__new__(package_tool.Packager)
            packager.settings = package_tool.PackageSettings(config, str(root / "Fixture.fomain"), "")
            packager.args = SimpleNamespace(platform="Windows", maincfg=str(root / "Fixture.fomain"))
            packager.target_output_path = str(root)

            with mock.patch.object(package_tool.subprocess, "call", return_value=0) as call:
                packager.sign_windows_binaries()

            # The hook resolves against the real main config directory; a temporary directory may be an unresolved 8.3 alias
            call.assert_called_once_with([str(hook.resolve()), str(binary)])


if __name__ == "__main__":
    unittest.main()
