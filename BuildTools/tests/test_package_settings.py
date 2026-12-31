from __future__ import annotations

import sys
from pathlib import Path
from types import SimpleNamespace

import pytest


BUILDTOOLS_DIR = Path(__file__).resolve().parents[1]

sys.path.insert(0, str(BUILDTOOLS_DIR))
import foconfig  # noqa: E402
import package as _package  # noqa: E402


def package_settings(tmp_path: Path, lines: list[str], config: str = "") -> _package.PackageSettings:
    parser = foconfig.ConfigParser()
    parser.loadFromLines(lines)
    return _package.PackageSettings(parser, str(tmp_path / "Game.fomain"), config)


def test_selected_sub_config_overrides_the_root(tmp_path: Path) -> None:
    lines = [
        "Packaging.BundleCompressLevel = 9",
        "Packaging.WebBackgroundColor = root",
        "Android.PackageName = com.fixture.root",
        "[SubConfig]",
        "Name = Base",
        "Packaging.BundleCompressLevel = 3",
        "[SubConfig]",
        "Name = Release",
        "Parent = Base",
        "Android.PackageName = com.fixture.release",
    ]

    root = package_settings(tmp_path, lines)
    release = package_settings(tmp_path, lines, "Release")

    assert (root.get_int("Packaging.BundleCompressLevel"), release.get_int("Packaging.BundleCompressLevel")) == (9, 3)
    assert (root.get_str("Android.PackageName"), release.get_str("Android.PackageName")) == ("com.fixture.root", "com.fixture.release")
    assert release.get_str("Packaging.WebBackgroundColor") == "root"
    with pytest.raises(KeyError, match="Absent"):
        package_settings(tmp_path, lines, "Absent")


@pytest.mark.parametrize("reference", ["$ENV{FIXTURE_VALUE}", "$TARGET_ENV{FIXTURE_VALUE}", "$FILE{Value.txt}", "$TARGET_FILE{Value.txt}"])
def test_packaging_host_is_the_target_of_every_reference(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, reference: str,
) -> None:
    monkeypatch.setenv("FIXTURE_VALUE", "resolved")
    (tmp_path / "Value.txt").write_text("resolved\n", encoding="utf-8")
    settings = package_settings(tmp_path, [
        f"Android.KeystorePassword = {reference}",
        f"Android.ManifestMetaData.com.fixture.KEY = <{reference}>",
    ])

    assert settings.get_str("Android.KeystorePassword") == "resolved"
    assert settings.get_family("Android.ManifestMetaData.") == [("com.fixture.KEY", "<resolved>")]


@pytest.mark.parametrize("reference", ["$TARGET_ENV{FIXTURE_ABSENT}", "$TARGET_FILE{FIXTURE_ABSENT}"])
def test_missing_reference_stops_only_the_package_that_reads_it(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, reference: str,
) -> None:
    monkeypatch.delenv("FIXTURE_ABSENT", raising=False)
    settings = package_settings(tmp_path, [
        f"Android.KeyPassword = clear-prefix-{reference}",
        "Packaging.CodeSigningHook =",
    ])

    assert settings.get_str("Packaging.CodeSigningHook") == ""
    with pytest.raises(AssertionError, match="FIXTURE_ABSENT for setting Android.KeyPassword is not found") as failure:
        settings.get_str("Android.KeyPassword")
    assert "clear-prefix" not in str(failure.value)


def test_setting_missing_from_the_config_is_named(tmp_path: Path) -> None:
    settings = package_settings(tmp_path, ["Common.GameName = Fixture"])

    with pytest.raises(AssertionError, match="Setting Android.PackageName is missing in .*Game.fomain"):
        settings.get_str("Android.PackageName")


def test_value_added_to_the_root_is_refused_by_name(tmp_path: Path) -> None:
    settings = package_settings(tmp_path, [
        "Android.VersionCode = 10",
        "Android.KeyPassword = root",
        "[SubConfig]",
        "Name = Release",
        "Android.VersionCode = +1",
        "Android.KeyPassword = +canary",
    ], "Release")

    with pytest.raises(AssertionError, match=r"Setting Android.VersionCode begins with \+.* write the whole value in .*Game.fomain"):
        settings.get_int("Android.VersionCode")
    with pytest.raises(AssertionError, match="Setting Android.KeyPassword") as failure:
        settings.get_str("Android.KeyPassword")
    assert "canary" not in str(failure.value)


def android_packager(tmp_path: Path, monkeypatch: pytest.MonkeyPatch, **signing: str) -> _package.Packager:
    (tmp_path / "libGame_Client.so").write_bytes(b"library")
    packager = _package.Packager.__new__(_package.Packager)
    packager.settings = package_settings(tmp_path, [
        "Android.PackageName = com.fixture.root",
        "Android.VersionCode = 1",
        "Android.MinSdk = 24",
        "Android.TargetSdk = 34",
        "Android.CompileSdk = 35",
        "Android.ScreenOrientation = portrait",
        "Android.Icon =",
        *(f"Android.{name} = {signing.get(name, '')}" for name in ("Keystore", "KeystorePassword", "KeyAlias", "KeyPassword")),
        "Android.ManifestMetaData.com.fixture.CHANNEL = release",
        "[SubConfig]",
        "Name = Release",
        "Android.PackageName = com.fixture.release",
        "Android.VersionCode = 7",
    ], "Release")
    packager.args = SimpleNamespace(
        maincfg=str(tmp_path / "Game.fomain"), config="Release", devname="Game", nicename="Fixture",
        target="Client", platform="Android", arch="arm64", buildhash="0123456789")
    packager.pack_args = {"Raw", "Apk"}
    packager.build_tools_path = str(BUILDTOOLS_DIR)
    packager.output_path = str(tmp_path / "packages" / "output")
    packager.target_output_path = str(tmp_path / "packages" / "output" / "Game-Client-Release-Android")
    packager.resources_dir = "Resources"
    monkeypatch.setattr(packager, "resolve_binary_input_dir", lambda *_: str(tmp_path))
    monkeypatch.setattr(packager, "patch_packaged_binary", lambda *_: None)
    monkeypatch.setattr(_package, "strip_elf_symbols", lambda _: None)
    monkeypatch.setattr(_package.buildtools, "resolve_env", lambda: {})
    return packager


def test_android_project_takes_the_selected_config_and_keeps_passwords_out_of_files(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch,
) -> None:
    store_password = "canary-store-password"
    key_password = "canary-key-password"
    monkeypatch.setenv("FIXTURE_STORE_PASSWORD", store_password)
    (tmp_path / "Key.secret").write_text(key_password + "\n", encoding="utf-8")
    (tmp_path / "Release.keystore").write_bytes(b"keystore")
    packager = android_packager(
        tmp_path, monkeypatch, Keystore="Release.keystore", KeystorePassword="$TARGET_ENV{FIXTURE_STORE_PASSWORD}",
        KeyAlias="upload", KeyPassword="$TARGET_FILE{Key.secret}")
    gradle: dict[str, str] = {}

    def build_apk(_command: list[str], cwd: str, env: dict[str, str]) -> int:
        gradle.update(env)
        apk = Path(cwd) / "app/build/outputs/apk/release/app-release.apk"
        apk.parent.mkdir(parents=True)
        apk.write_bytes(b"apk")
        return 0

    monkeypatch.setattr(_package.subprocess, "call", build_apk)

    packager.package_android()

    project = Path(packager.target_output_path)
    build_gradle = (project / "app/build.gradle").read_text(encoding="utf-8")
    for line in ('applicationId = "com.fixture.release"', "versionCode = 7", "minSdk = 24", "targetSdk = 34",
                 "compileSdk = 35", "def releaseKeyAlias = 'upload'"):
        assert line in build_gradle
    manifest = (project / "app/src/main/AndroidManifest.xml").read_text(encoding="utf-8")
    assert 'android:screenOrientation="portrait"' in manifest
    assert 'android:name="com.fixture.CHANNEL"' in manifest
    assert (project / "app/src/main/java/com/fixture/release/FOnlineActivity.java").is_file()
    assert (gradle[_package.ANDROID_RELEASE_STORE_PASSWORD_ENV], gradle[_package.ANDROID_RELEASE_KEY_PASSWORD_ENV]) == (store_password, key_password)
    written = b"".join(path.read_bytes() for path in project.rglob("*") if path.is_file())
    assert store_password.encode() not in written
    assert key_password.encode() not in written


def test_android_release_signing_needs_all_four_settings(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    (tmp_path / "Release.keystore").write_bytes(b"keystore")
    packager = android_packager(tmp_path, monkeypatch, Keystore="Release.keystore", KeyAlias="upload")

    with pytest.raises(AssertionError, match="Android release signing requires Android.Keystore, Android.KeystorePassword"):
        packager.package_android()
