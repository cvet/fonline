from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET
from pathlib import Path
from types import SimpleNamespace

import pytest


BUILDTOOLS_DIR = Path(__file__).resolve().parents[1]

sys.path.insert(0, str(BUILDTOOLS_DIR))
sys.path.insert(0, str(BUILDTOOLS_DIR / "msicreator"))
import package as _package  # noqa: E402
import foconfig  # noqa: E402
import createmsi  # noqa: E402


def _make_packager(
    tmp_path: Path,
    fomain_lines: list[str],
    *,
    nicename: str = "LastFrontier",
    platform: str = "Windows",
    target: str = "Client",
    arch: str = "win64",
    binary_output_postfix: str = "",
) -> _package.Packager:
    maincfg = tmp_path / "Main.fomain"
    maincfg.write_text("\n".join(fomain_lines) + "\n", encoding="utf-8")
    fomain = foconfig.ConfigParser()
    fomain.loadFromLines(fomain_lines)
    packager = _package.Packager.__new__(_package.Packager)
    packager.settings = _package.PackageSettings(fomain, str(maincfg), "")
    packager.args = SimpleNamespace(
        maincfg=str(maincfg),
        nicename=nicename,
        platform=platform,
        target=target,
        arch=arch,
        binary_output_postfix=binary_output_postfix,
        input=[str(tmp_path / "output")],
    )
    return packager


def _installer_lines(**packaging: str) -> list[str]:
    values = {
        "MsiIcon": "",
        "MsiUpgradeCode": "B6A1F2C0-3D4E-4A5B-9C7D-0E1F2A3B4C5D",
        "MsiUriScheme": "lastfrontier",
        **packaging,
    }
    return ["Common.GameName = Last Frontier", "Common.GameVersion = $FILE{VERSION}",
            *(f"Packaging.{name} = {value}" for name, value in values.items())]


def test_ensure_msi_toolset_requires_wixl_on_posix(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    if os.name == "nt":
        pytest.skip("wixl is the POSIX toolset; Windows uses candle/light")
    packager = _make_packager(tmp_path, ["Common.GameVersion = 1.0.0"])

    monkeypatch.setattr(_package.shutil, "which", lambda name: None)
    with pytest.raises(AssertionError, match="wixl"):
        packager.ensure_msi_toolset()

    monkeypatch.setattr(_package.shutil, "which", lambda name: "/usr/bin/" + name)
    monkeypatch.setattr(_package.subprocess, "check_output", lambda *args, **kwargs: "wixl 0.105.11")
    packager.ensure_msi_toolset()

    monkeypatch.setattr(_package.subprocess, "check_output", lambda *args, **kwargs: "wixl 0.101")
    with pytest.raises(AssertionError, match="0.102 or newer"):
        packager.ensure_msi_toolset()


def test_ensure_msi_toolset_finds_workspace_local_wix_on_windows(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    if os.name != "nt":
        pytest.skip("workspace-local WiX binaries are Windows executables")
    wix_root = tmp_path / "wix3"
    wix_root.mkdir()
    (wix_root / "candle.exe").write_bytes(b"candle")
    (wix_root / "light.exe").write_bytes(b"light")
    packager = _make_packager(tmp_path, ["Common.GameVersion = 1.0.0"])
    monkeypatch.delenv("FO_WIX_ROOT", raising=False)
    monkeypatch.setattr(_package.shutil, "which", lambda name: None)

    assert packager.ensure_msi_toolset() == str(wix_root)


def _staged_client(output_dir: Path) -> Path:
    (output_dir.parent / "VERSION").write_text("0.3.422\n", encoding="utf-8")
    staged = output_dir / "LF-Client"
    (staged / "Resources").mkdir(parents=True)
    (staged / "LastFrontier.exe").write_text("exe", encoding="utf-8")
    (staged / "Resources" / "pack.zip").write_text("data", encoding="utf-8")
    return staged


def test_make_wix_installer_builds_config_and_xml(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    output_dir = tmp_path / "output"
    staged = _staged_client(output_dir)
    (tmp_path / "app.ico").write_bytes(b"\x00\x00\x01\x00")

    packager = _make_packager(tmp_path, _installer_lines(MsiIcon="app.ico"))
    packager.target_output_path = str(staged)
    workspace_wix = tmp_path / "WiX Toolset"
    monkeypatch.setattr(packager, "ensure_msi_toolset", lambda: str(workspace_wix))
    monkeypatch.setattr(createmsi.platform, "system", lambda: "Windows")

    captured: dict[str, object] = {}

    def capture_build(generator: createmsi.PackageGenerator, wixdir: str = "") -> None:
        captured["wixdir"] = wixdir

    monkeypatch.setattr(createmsi.PackageGenerator, "build_package", capture_build)

    def fake_run(cmd: list[str], cwd: str | None = None, check: bool = False, env: dict[str, str] | None = None) -> SimpleNamespace:
        captured["cmd"] = cmd
        captured["cwd"] = cwd
        captured["env"] = env
        # The writable-data marker must exist inside the staged payload at MSI build time
        installed_marker = Path(cwd) / "LF-Client" / "INSTALLED"
        assert installed_marker.is_file()
        assert installed_marker.read_text(encoding="utf-8") == "FONLINE_INSTALLED_CLIENT_V1\nLast Frontier\n"
        # Run the packaging CLI through XML generation; only the external WiX tools are replaced
        previous = os.getcwd()
        os.chdir(cwd)
        try:
            with monkeypatch.context() as cli_patch:
                cli_patch.setattr(sys, "argv", cmd[1:])
                createmsi.main()
        finally:
            os.chdir(previous)
        return SimpleNamespace(returncode=0)

    monkeypatch.setattr(_package.subprocess, "run", fake_run)

    packager.make_wix_installer()

    # createmsi resolves a bare JSON filename against work_dir
    assert captured["cmd"][-1] == "LastFrontier.wix.json"
    assert captured["cmd"][-3:-1] == ["--wix-dir", str(workspace_wix)]
    assert captured["wixdir"] == str(workspace_wix)
    assert "/" not in str(captured["cmd"][-1]) and "\\" not in str(captured["cmd"][-1])
    assert captured["cwd"] == str(output_dir)

    # Add the marker only for MSI and remove it before portable Raw or Zip packaging
    assert not (staged / "INSTALLED").exists()

    config = json.loads((output_dir / "LastFrontier.wix.json").read_text(encoding="utf-8"))
    assert config["version"] == "0.3.422"
    assert config["upgrade_guid"] == "B6A1F2C0-3D4E-4A5B-9C7D-0E1F2A3B4C5D"
    assert config["product_name"] == "Last Frontier"
    # The install directory is the writable root the client resolves by the project name
    assert config["installdir"] == "LastFrontier"
    assert config["startmenu_shortcut"] == "LastFrontier.exe"
    assert config["desktop_shortcut"] == "LastFrontier.exe"
    assert os.path.basename(str(config["addremove_icon"])) == "app.ico"
    assert config["install_location_registry"] == {
        "root": "HKCU",
        "key": "Software\\LastFrontier",
        "name": "InstallLocation",
        "win64": "yes",
    }
    assert "install_root_registry_searches" not in config

    wxs = (output_dir / "LastFrontier.wxs").read_text(encoding="utf-8")
    assert "Software\\Classes\\lastfrontier" in wxs
    assert "--DeepLinkUri" in wxs
    assert "Shortcut" in wxs
    assert "ARPPRODUCTICON" in wxs
    assert 'Version="0.3.422"' in wxs
    assert 'UIRef Id="FOnlineInstallDirUI"' in wxs
    assert 'Dialog Id="FOnlineInstallDirDlg"' in wxs
    assert 'Type="PathEdit"' in wxs and 'Property="INSTALLDIR"' in wxs
    assert 'Dialog Id="FOnlineBrowseDlg"' in wxs
    assert 'Type="DirectoryList"' in wxs
    assert 'Show Dialog="FOnlineInstallDirDlg" After="CostFinalize"' in wxs
    assert 'Name="InstallLocation"' in wxs and 'Value="[INSTALLDIR]"' in wxs
    assert 'ForceCreateOnInstall="yes" ForceDeleteOnUninstall="yes"' in wxs
    assert 'Action="createAndRemoveOnUninstall"' not in wxs
    assert 'Property Id="PREVIOUSINSTALLDIR"' in wxs
    assert r'Value="[PREVIOUSINSTALLDIR]"' in wxs
    assert "NOT Installed AND NOT INSTALLDIR AND PREVIOUSINSTALLDIR" in wxs
    assert 'Directory Id="LocalAppDataFolder"' in wxs
    assert 'Directory Id="INSTALLDIR" Name="LastFrontier"' in wxs
    assert 'Directory Id="ProgramFiles64Folder"' not in wxs
    assert "Valve\\Steam" not in wxs
    assert "STEAMINSTALLROOT" not in wxs
    assert 'Indirect="yes"' not in wxs
    assert 'Remote="yes"' not in wxs
    assert 'Directory Id="LF_Client_Resources"' in wxs
    assert 'InstallScope="perUser"' in wxs
    assert 'Name="ApplicationFiles0" Type="integer" Value="1" KeyPath="yes"' in wxs
    assert 'Name="ApplicationFiles1" Type="integer" Value="1" KeyPath="yes"' in wxs
    assert 'RemoveFolder Id="Remove_INSTALLDIR" Directory="INSTALLDIR" On="uninstall"' in wxs
    assert 'RemoveFolder Id="Remove_LF_Client_Resources" Directory="LF_Client_Resources" On="uninstall"' in wxs
    assert 'System="no"' in wxs
    assert "WixUI_FeatureTree" not in wxs


def test_make_wix_installer_rejects_an_unset_upgrade_code(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    staged = _staged_client(tmp_path / "output")
    packager = _make_packager(tmp_path, _installer_lines(MsiUpgradeCode=""))
    packager.target_output_path = str(staged)
    monkeypatch.setattr(packager, "ensure_msi_toolset", lambda: None)

    with pytest.raises(AssertionError, match="Packaging.MsiUpgradeCode to be a stable GUID"):
        packager.make_wix_installer()


@pytest.mark.parametrize("scheme", ["lastfrontier", ""])
def test_make_wix_installer_registers_a_link_only_for_a_named_scheme(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, scheme: str,
) -> None:
    staged = _staged_client(tmp_path / "output")
    packager = _make_packager(tmp_path, _installer_lines(MsiUriScheme=scheme))
    packager.target_output_path = str(staged)
    monkeypatch.setattr(packager, "ensure_msi_toolset", lambda: None)
    monkeypatch.setattr(createmsi.platform, "system", lambda: "Windows")

    def generate_xml(cmd: list[str], cwd: str, check: bool) -> SimpleNamespace:
        with monkeypatch.context() as directory:
            directory.chdir(cwd)
            createmsi.PackageGenerator(cmd[-1]).generate_files()
        return SimpleNamespace(returncode=0)

    monkeypatch.setattr(_package.subprocess, "run", generate_xml)

    packager.make_wix_installer()

    root = ET.parse(tmp_path / "output" / "LastFrontier.wxs").getroot()
    component = next(node for node in root.iter(WIX_NAMESPACE + "Component") if node.get("Id") == "RegistryEntries")
    link_keys = [key for key in component.iter(WIX_NAMESPACE + "RegistryKey") if "Software\\Classes" in key.get("Key", "")]
    values = list(component.iter(WIX_NAMESPACE + "RegistryValue"))
    commands = [value.get("Value") for value in values if "--DeepLinkUri" in value.get("Value", "")]
    assert len(link_keys) == (3 if scheme else 0)
    assert commands == (['"[INSTALLDIR]LastFrontier.exe" --DeepLinkUri "%1"'] if scheme else [])
    # WiX refuses a component without a key path or with two of them
    assert [value.get("KeyPath") for value in values].count("yes") == 1
    assert "InstallLocation" in [value.get("Name") for value in values]


def test_workspace_wix_builds_a_real_msi_when_requested(tmp_path: Path) -> None:
    wix_root = os.environ.get("FO_WIX_ROOT", "")
    if os.name != "nt" or not (Path(wix_root) / "candle.exe").is_file():
        pytest.skip("set FO_WIX_ROOT to a prepared WiX v3 directory for the integration check")

    output_dir = tmp_path / "output"
    staged = _staged_client(output_dir)
    packager = _make_packager(tmp_path, _installer_lines())
    packager.target_output_path = str(staged)

    packager.make_wix_installer()

    installers = list(output_dir.glob("LastFrontier-0.3.422-64.msi"))
    assert len(installers) == 1 and installers[0].stat().st_size > 0
    assert not (staged / "INSTALLED").exists()


def test_make_wix_installer_uses_distinct_legacy_x86_artifact_names(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    output_dir = tmp_path / "output"
    staged = output_dir / "LF-Client-Win7"
    staged.mkdir(parents=True)
    (staged / "LastFrontier_Win7.exe").write_text("exe", encoding="utf-8")
    (tmp_path / "VERSION").write_text("0.3.422\n", encoding="utf-8")
    packager = _make_packager(tmp_path, _installer_lines(), arch="win32-win7", binary_output_postfix="Win7")
    packager.target_output_path = str(staged)
    monkeypatch.setattr(packager, "ensure_msi_toolset", lambda: None)
    monkeypatch.setattr(createmsi.platform, "system", lambda: "Windows")

    captured: dict[str, object] = {}

    def fake_run(cmd: list[str], cwd: str | None = None, check: bool = False, env: dict[str, str] | None = None) -> SimpleNamespace:
        captured["cmd"] = cmd
        captured["cwd"] = cwd
        captured["env"] = env
        assert (staged / "INSTALLED").is_file()
        previous = os.getcwd()
        os.chdir(cwd)
        try:
            createmsi.PackageGenerator(cmd[-1]).generate_files()
        finally:
            os.chdir(previous)
        return SimpleNamespace(returncode=0)

    monkeypatch.setattr(_package.subprocess, "run", fake_run)

    packager.make_wix_installer()

    assert captured["cmd"][-1] == "LastFrontier_Win7.wix.json"
    config = json.loads((output_dir / "LastFrontier_Win7.wix.json").read_text(encoding="utf-8"))
    assert config["name_base"] == "LastFrontier_Win7"
    # The install directory is the writable root the client resolves by the project name
    assert config["installdir"] == "LastFrontier"
    assert config["arch"] == 32
    assert config["startmenu_shortcut"] == "LastFrontier_Win7.exe"
    wxs = (output_dir / "LastFrontier_Win7.wxs").read_text(encoding="utf-8")
    assert 'Directory Id="LocalAppDataFolder"' in wxs
    assert 'Directory Id="INSTALLDIR" Name="LastFrontier"' in wxs
    assert 'Directory Id="ProgramFilesFolder"' not in wxs


@pytest.mark.parametrize(
    "game_name",
    [
        "../Unsafe",
        "CON",
        "NUL.txt",
        "COM\u00b9",
        "COM\u00b2.txt",
        "COM\u00b3",
        "LPT\u00b9",
        "LPT\u00b2.txt",
        "LPT\u00b3",
        "Bad|Name",
        "Bad*Name",
        "Trailing.",
        "x" * 129,
    ],
)
def test_make_wix_installer_rejects_unsafe_game_name(tmp_path: Path, monkeypatch: pytest.MonkeyPatch, game_name: str) -> None:
    output_dir = tmp_path / "output"
    staged = _staged_client(output_dir)
    fomain_lines = [
        f"Common.GameName = {game_name}",
        "Common.GameVersion = 0.3.422",
        "Auth.UriScheme = lastfrontier",
        "Packaging.MsiUpgradeCode = B6A1F2C0-3D4E-4A5B-9C7D-0E1F2A3B4C5D",
    ]
    packager = _make_packager(tmp_path, fomain_lines)
    packager.target_output_path = str(staged)
    monkeypatch.setattr(packager, "ensure_msi_toolset", lambda: None)

    with pytest.raises(AssertionError, match="safe writable-directory name"):
        packager.make_wix_installer()


def _make_createmsi_generator(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, **extra: object,
) -> createmsi.PackageGenerator:
    config_path = tmp_path / "sample.json"
    config_path.write_text(json.dumps({
        "product_name": "Sample",
        "manufacturer": "Sample",
        "version": "1.0.0",
        "comments": "Sample installer",
        "installdir": "Sample",
        "license_file": "",
        "name": "Sample",
        "name_base": "sample",
        "upgrade_guid": "B6A1F2C0-3D4E-4A5B-9C7D-0E1F2A3B4C5D",
        "major_upgrade": {"AllowSameVersionUpgrades": "yes"},
        "arch": 64,
        "parts": [],
        **extra,
    }), encoding="utf-8")
    monkeypatch.chdir(tmp_path)
    monkeypatch.setattr(createmsi.platform, "system", lambda: "Windows")
    generator = createmsi.PackageGenerator(config_path.name)
    generator.generate_files()
    return generator


WIX_NAMESPACE = "{http://schemas.microsoft.com/wix/2006/wi}"
# WiX v3 Compiler.ParseControlElement: types outside the tab loop unless TabSkip="no"
WIX_UNTABBABLE_TYPES = {"Billboard", "Bitmap", "GroupBox", "Icon", "Line", "ProgressBar", "Text", "VolumeCostList"}
# wixl builder.vala visit_dialog: the only types it chains, and Control_First is the first child whatever its type
WIXL_TABBABLE_TYPES = {"Bitmap", "CheckBox", "Edit", "PushButton", "RadioButtonGroup"}


def _tab_order(dialog: ET.Element, toolchain: str) -> tuple[str, dict[str, str | None]]:
    controls = dialog.findall(WIX_NAMESPACE + "Control")
    if toolchain == "wix":
        tab = [c.get("Id") for c in controls if c.get("TabSkip") == "no"
               or (c.get("TabSkip") != "yes" and c.get("Type") not in WIX_UNTABBABLE_TYPES)]
        first = tab[0]
    else:
        tab = [c.get("Id") for c in controls if c.get("TabSkip") != "yes" and c.get("Type") in WIXL_TABBABLE_TYPES]
        first = controls[0].get("Id")
    nexts: dict[str, str | None] = {c.get("Id"): None for c in controls}
    for current, following in zip(tab, tab[1:] + tab[:1]):
        if current != following:
            nexts[current] = following
    return first, nexts


@pytest.mark.parametrize("toolchain", ["wix", "wixl"])
def test_createmsi_dialog_tab_order_forms_one_loop_through_first_control(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, toolchain: str,
) -> None:
    generator = _make_createmsi_generator(tmp_path, monkeypatch)
    dialogs = list(ET.parse(generator.main_xml).getroot().iter(WIX_NAMESPACE + "Dialog"))
    assert {d.get("Id") for d in dialogs} == {"FOnlineInstallDirDlg", "FOnlineBrowseDlg"}

    # msiexec walks Control_Next from Control_First and fails the dialog with error 2834 unless it returns there
    for dialog in dialogs:
        first, nexts = _tab_order(dialog, toolchain)
        walk = [first]
        while nexts[walk[-1]] is not None and nexts[walk[-1]] not in walk:
            walk.append(nexts[walk[-1]])
        assert nexts[walk[-1]] == first, (dialog.get("Id"), walk)
        assert set(walk) == {c for c, n in nexts.items() if n is not None}, (dialog.get("Id"), walk)


# Standard InstallUISequence numbers of the actions both linkers add for these packages
UI_SEQUENCE_DEFAULTS = {
    "FindRelatedProducts": 25, "AppSearch": 50, "LaunchConditions": 100, "ValidateProductID": 700,
    "CostInitialize": 800, "FileCost": 900, "CostFinalize": 1000, "MigrateFeatureStates": 1200, "ExecuteAction": 1300,
}
# wixl msi-default.vala also numbers ProgressDlg itself; WixUI ProgressDlg.wxs shows it Before="ExecuteAction"
WIXL_NAMED_SEQUENCES = {**UI_SEQUENCE_DEFAULTS, "ProgressDlg": 1299}
WIXUI_PROGRESS_SHOW = ("ProgressDlg", {"Before": "ExecuteAction"})


def _ui_sequence_entries(main_xml: str) -> list[tuple[str, dict[str, str]]]:
    entries = []
    for sequence in ET.parse(main_xml).getroot().iter(WIX_NAMESPACE + "InstallUISequence"):
        for action in sequence:
            name = action.get("Dialog") if action.tag == WIX_NAMESPACE + "Show" else action.get("Action")
            entries.append((name, {k: v for k, v in action.attrib.items() if k in ("Before", "After", "Sequence")}))
    return entries + [WIXUI_PROGRESS_SHOW]


def _wix_ui_sequence(entries: list[tuple[str, dict[str, str]]]) -> dict[str, int]:
    sequence = dict(UI_SEQUENCE_DEFAULTS)
    pending = list(entries)
    while pending:
        resolved = [(name, attrs) for name, attrs in pending
                    if "Sequence" in attrs or attrs.get("After") in sequence or attrs.get("Before") in sequence]
        assert resolved, pending
        for name, attrs in resolved:
            if "Sequence" in attrs:
                sequence[name] = int(attrs["Sequence"])
            elif "After" in attrs:
                sequence[name] = sequence[attrs["After"]] + 1
            else:
                sequence[name] = sequence[attrs["Before"]] - 1
            pending.remove((name, attrs))
    return sequence


def _wixl_ui_sequence(entries: list[tuple[str, dict[str, str]]], reverse_dependencies: bool) -> dict[str, int]:
    # msi.vala MsiTableSequence.add_sorted_actions: dependencies sit in a pointer-hashed table, so the order a node's
    # dependencies are visited in differs between runs of the same build; both orders are modelled
    unset = -999
    sequence: dict[str, int] = {}
    depends: dict[str, list[str]] = {}
    depended: set[str] = set()

    def action(name: str) -> str:
        if name not in sequence:
            sequence[name] = WIXL_NAMED_SEQUENCES.get(name, unset)
            depends[name] = []
        return name

    def add_dependency(node: str, dependency: str) -> None:
        if dependency not in depends[node]:
            depends[node].append(dependency)
        depended.add(dependency)

    for name, attrs in entries:
        action(name)
        if "Sequence" in attrs:
            sequence[name] = int(attrs["Sequence"])
        if "After" in attrs:
            add_dependency(name, action(attrs["After"]))
        if "Before" in attrs:
            add_dependency(action(attrs["Before"]), name)

    for name in UI_SEQUENCE_DEFAULTS:
        action(name)

    def sorted_actions() -> list[str]:
        def dependency_max(name: str) -> int:
            return max((sequence[d] for d in depends[name]), default=-1)
        return sorted(sequence, key=lambda name: (sequence[name], dependency_max(name)))

    numbered = [name for name in sorted_actions() if sequence[name] != unset]
    for previous, current in zip(numbered, numbered[1:]):
        add_dependency(current, previous)

    ordered: list[str] = []
    visited: set[str] = set()

    def visit(name: str) -> None:
        if name in visited:
            return
        visited.add(name)
        for dependency in reversed(depends[name]) if reverse_dependencies else depends[name]:
            visit(dependency)
        ordered.append(name)

    for name in sorted_actions():
        if name not in depended:
            visit(name)

    last = 0
    for name in ordered:
        if sequence[name] == unset:
            sequence[name] = last + 1
        last = sequence[name]
    return sequence


@pytest.mark.parametrize("toolchain", ["wix", "wixl", "wixl-reversed"])
def test_createmsi_install_dir_dialog_runs_after_costing(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, toolchain: str,
) -> None:
    generator = _make_createmsi_generator(tmp_path, monkeypatch, install_location_registry={
        "root": "HKCU", "key": "Software\\Sample", "name": "InstallLocation", "win64": "yes",
    })
    entries = _ui_sequence_entries(generator.main_xml)
    if toolchain == "wix":
        sequence = _wix_ui_sequence(entries)
    else:
        sequence = _wixl_ui_sequence(entries, reverse_dependencies=toolchain == "wixl-reversed")

    # CostFinalize resolves INSTALLDIR from the remembered location; the dialog before it has an empty path (error 2343)
    assert sequence["AppSearch"] < sequence["SetInstallDirFromPreviousInstall"] < sequence["CostFinalize"], sequence
    assert sequence["CostFinalize"] < sequence["FOnlineInstallDirDlg"] < sequence["ProgressDlg"], sequence
    assert sequence["ProgressDlg"] < sequence["ExecuteAction"], sequence


def test_wixl_links_install_dir_dialog_after_costing_every_time(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    if shutil.which("wixl") is None or shutil.which("msiinfo") is None:
        pytest.skip("wixl and msiinfo (msitools) are needed to link and read a real MSI")

    (tmp_path / "payload").mkdir()
    (tmp_path / "payload" / "Sample.exe").write_text("exe", encoding="utf-8")
    generator = _make_createmsi_generator(tmp_path, monkeypatch, parts=[
        {"id": "MainProgram", "title": "Sample", "description": "Sample", "staged_dir": "payload"},
    ], install_location_registry={"root": "HKCU", "key": "Software\\Sample", "name": "InstallLocation"})
    monkeypatch.setattr(createmsi.platform, "system", lambda: "Linux")
    generator.generate_files()

    # The misplaced order depended on hash order inside one wixl run, so a single link proves little
    for _ in range(5):
        generator.build_package()
        table = subprocess.run(["msiinfo", "export", generator.final_output, "InstallUISequence"],
                               check=True, capture_output=True, text=True).stdout.splitlines()[3:]
        sequence = {row.split("\t")[0]: int(row.split("\t")[2]) for row in table if row}
        assert sequence["CostFinalize"] < sequence["FOnlineInstallDirDlg"] < sequence["ProgressDlg"], sequence


def test_createmsi_streaming_capture_tees_merged_output(capsys: pytest.CaptureFixture[str]) -> None:
    command = [sys.executable, "-c", "import sys; print('stdout'); print('stderr', file=sys.stderr); sys.exit(7)"]

    result = createmsi._run_streaming_capture(command)

    assert result.returncode == 7
    assert sorted(result.stdout.splitlines()) == ["stderr", "stdout"]
    assert sorted(capsys.readouterr().out.splitlines()) == ["stderr", "stdout"]


def test_createmsi_uses_ui_extension_with_wixl(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str],
) -> None:
    generator = _make_createmsi_generator(tmp_path, monkeypatch)
    monkeypatch.setattr(createmsi.platform, "system", lambda: "Linux")
    captured: list[list[str]] = []

    def capture_run(cmd: list[str], *, check: bool) -> None:
        assert check is True
        captured.append(cmd)

    monkeypatch.setattr(createmsi.subprocess, "run", capture_run)

    generator.build_package()

    assert captured == [["wixl", "--ext", "ui", "-o", "sample-1.0.0-64.msi", "sample.wxs"]]

    captured.clear()
    monkeypatch.setattr(createmsi.platform, "system", lambda: "Windows")
    streamed: list[list[str]] = []

    def capture_stream(cmd: list[str], *, stream: bool = True) -> createmsi.subprocess.CompletedProcess[str]:
        streamed.append(cmd)
        assert stream is False
        return createmsi.subprocess.CompletedProcess(cmd, 0, "link succeeded\n")

    monkeypatch.setattr(createmsi, "_run_streaming_capture", capture_stream)
    generator.build_package("wix")

    assert captured[0][-1] == "sample.wxs"
    assert captured[0][0].endswith("candle")
    assert "-wx" in captured[0]
    assert len(captured) == 1
    assert streamed[0][0].endswith("light")
    assert "WixUIExtension" in streamed[0]
    assert "-wx" in streamed[0]
    assert "-sice:ICE91" in streamed[0]
    assert "-sice:ICE61" in streamed[0]
    assert capsys.readouterr().out == "link succeeded\n"


def test_createmsi_retries_without_validation_only_when_installer_service_is_unavailable(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str],
) -> None:
    generator = _make_createmsi_generator(tmp_path, monkeypatch)
    runs: list[list[str]] = []

    def capture_run(cmd: list[str], *, check: bool) -> None:
        assert check is True
        runs.append(cmd)

    def fail_validation(cmd: list[str], *, stream: bool = True) -> createmsi.subprocess.CompletedProcess[str]:
        assert stream is False
        return createmsi.subprocess.CompletedProcess(
            cmd,
            216,
            "error LGHT0217: The Windows Installer Service could not be accessed.\n",
        )

    monkeypatch.setattr(createmsi.subprocess, "run", capture_run)
    monkeypatch.setattr(createmsi, "_run_streaming_capture", fail_validation)

    generator.build_package("wix")

    assert len(runs) == 2
    assert runs[0][0].endswith("candle")
    assert runs[1][0].endswith("light")
    assert runs[1][1] == "-sval"
    output = capsys.readouterr().out
    assert "retrying the same MSI link with validation disabled" in output
    assert "error LGHT0217" not in output


def test_createmsi_does_not_suppress_unrelated_linker_failure(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str],
) -> None:
    generator = _make_createmsi_generator(tmp_path, monkeypatch)
    runs: list[list[str]] = []

    def capture_run(cmd: list[str], *, check: bool) -> None:
        assert check is True
        runs.append(cmd)

    def fail_link(cmd: list[str], *, stream: bool = True) -> createmsi.subprocess.CompletedProcess[str]:
        assert stream is False
        return createmsi.subprocess.CompletedProcess(cmd, 216, "error LGHT0204: Unresolved reference.\n")

    monkeypatch.setattr(createmsi.subprocess, "run", capture_run)
    monkeypatch.setattr(createmsi, "_run_streaming_capture", fail_link)

    with pytest.raises(createmsi.subprocess.CalledProcessError) as excinfo:
        generator.build_package("wix")

    assert excinfo.value.returncode == 216
    assert len(runs) == 1
    assert runs[0][0].endswith("candle")
    assert capsys.readouterr().out == "error LGHT0204: Unresolved reference.\n"


def test_createmsi_propagates_unvalidated_retry_failure(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch,
) -> None:
    generator = _make_createmsi_generator(tmp_path, monkeypatch)

    def capture_run(cmd: list[str], *, check: bool) -> None:
        assert check is True
        if "-sval" in cmd:
            raise createmsi.subprocess.CalledProcessError(5, cmd)

    def fail_validation(cmd: list[str], *, stream: bool = True) -> createmsi.subprocess.CompletedProcess[str]:
        assert stream is False
        return createmsi.subprocess.CompletedProcess(
            cmd,
            216,
            createmsi.WINDOWS_INSTALLER_SERVICE_UNAVAILABLE,
        )

    monkeypatch.setattr(createmsi.subprocess, "run", capture_run)
    monkeypatch.setattr(createmsi, "_run_streaming_capture", fail_validation)

    with pytest.raises(createmsi.subprocess.CalledProcessError) as excinfo:
        generator.build_package("wix")

    assert excinfo.value.returncode == 5
