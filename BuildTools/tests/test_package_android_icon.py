from __future__ import annotations

import sys
from pathlib import Path
from types import SimpleNamespace

BUILDTOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BUILDTOOLS))
import foconfig
import package


def make_packager(tmp_path: Path, icon: str) -> package.Packager:
    maincfg = str(tmp_path / "Game.fomain")
    config = foconfig.ConfigParser()
    config.loadFromLines([f"Android.Icon = {icon}"])
    packager = package.Packager.__new__(package.Packager)
    packager.settings = package.PackageSettings(config, maincfg, "")
    packager.args = SimpleNamespace(maincfg=maincfg, target="Client")
    packager.target_output_path = str(tmp_path / "Output")
    return packager


def test_empty_icon_preserves_platform_launcher(tmp_path: Path) -> None:
    packager = make_packager(tmp_path, "")
    launcher = Path(packager.target_output_path) / "app/src/main/res/mipmap-mdpi/ic_launcher.png"
    launcher.parent.mkdir(parents=True)
    launcher.write_bytes(b"platform launcher")
    packager.patch_android_icon()
    assert launcher.read_bytes() == b"platform launcher"
    assert len(list(launcher.parents[1].rglob("ic_launcher.png"))) == 1


def test_explicit_icon_is_copied_to_all_launcher_densities(tmp_path: Path) -> None:
    png = bytes.fromhex("89504e470d0a1a0a") + b"project icon"
    (tmp_path / "Project.png").write_bytes(png)
    packager = make_packager(tmp_path, "Project.png")
    packager.patch_android_icon()
    for density in package.ANDROID_ICON_DENSITY_DIRS:
        launcher = Path(packager.target_output_path) / f"app/src/main/res/{density}/ic_launcher.png"
        assert launcher.read_bytes() == png

