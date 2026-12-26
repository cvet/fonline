from __future__ import annotations

from pathlib import Path
import json
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import package
from test_managed_runtime_packaging import add_binary_managed_runtime, add_managed_runtime_pack, make_packager, read_resource_pack

CLIENT_LIBRARIES = {
    'Windows-win64': 'Scripts.Client.Windows-win64.dll',
    'Linux-x64': 'Scripts.Client.Linux-x64.so',
}


def add_native_libraries(scripts_dir: Path, client_targets: dict[str, str] = CLIENT_LIBRARIES) -> None:
    # The library content names its role and target, so an archive shows which copy it took
    for role in ('server', 'client', 'mapper', 'baker'):
        role_dir = scripts_dir / 'NativeScripts' / f'NativeScripts-{role}'
        role_dir.mkdir(parents=True, exist_ok=True)

        for target in client_targets:
            extension = '.dll' if target.startswith('Windows-') else '.so'
            magic = b'MZ' if extension == '.dll' else package.ELF_MAGIC
            (role_dir / f'Scripts.{role.capitalize()}.{target}{extension}').write_bytes(magic + f' {role} {target} with symbols'.encode())

    symbols_dir = scripts_dir / 'NativeScripts' / 'ClientSymbols-server'
    symbols_dir.mkdir(parents=True, exist_ok=True)
    (symbols_dir / 'Scripts.Client.Windows-win64.pdb').write_bytes(b'client pdb')
    write_usage(scripts_dir)


def write_usage(scripts_dir: Path) -> None:
    usage_path = scripts_dir.parent / 'Resources.usage.json'
    usage = json.loads(usage_path.read_text(encoding='utf-8'))
    usage['Packs']['Scripts'] = sorted(path.relative_to(scripts_dir).as_posix() for path in scripts_dir.rglob('*') if path.is_file())
    usage_path.write_text(json.dumps(usage), encoding='utf-8')


def native_entries(entries) -> set[str]:
    return {entry for entry in entries if entry.startswith('NativeScripts/')}


def set_package(packager, target: str, platform: str, arch: str) -> None:
    packager.args.target = target
    packager.args.platform = platform
    packager.args.arch = arch
    packager.args.binary_output_postfix = ''


def fake_strip(monkeypatch) -> list[str]:
    stripped: list[str] = []

    def strip(file_path) -> None:
        stripped.append(Path(file_path).name)
        Path(file_path).write_bytes(package.ELF_MAGIC + b' stripped')

    monkeypatch.setattr(package, 'strip_elf_symbols', strip)
    return stripped


def fake_pdb_patch(monkeypatch) -> list[tuple[str, str]]:
    patched: list[tuple[str, str]] = []

    def patch(file_path, new_pdb_name) -> bool:
        patched.append((Path(file_path).name, new_pdb_name))
        Path(file_path).write_bytes(b'MZ patched')
        return True

    monkeypatch.setattr(package, 'patch_pe_pdb_path', patch)
    return patched


@pytest.mark.parametrize(('target', 'platform', 'arch', 'expected'), [
    ('Client', 'Windows', 'win64-win7', {'NativeScripts/NativeScripts-client/Scripts.Client.Windows-win64.dll'}),
    ('Client', 'Linux', 'x64', {'NativeScripts/NativeScripts-client/Scripts.Client.Linux-x64.so'}),
    ('Server', 'Linux', 'x64', {'NativeScripts/NativeScripts-server/Scripts.Server.Linux-x64.so'}),
    ('Client', 'Web', 'wasm', set()),
    ('Client', 'Android', 'arm64', set()),
])
def test_a_package_keeps_the_library_of_its_own_target(tmp_path: Path, target: str, platform: str, arch: str, expected: set[str]) -> None:
    packager = make_packager(tmp_path)
    scripts_dir = add_managed_runtime_pack(packager, tmp_path, target=target)
    add_native_libraries(scripts_dir)
    set_package(packager, target, platform, arch)

    files = packager.collect_resource_files('Scripts', target)

    assert native_entries(Path(file_path).relative_to(scripts_dir).as_posix() for file_path in files) == expected


def test_a_package_without_the_library_of_its_target_fails(tmp_path: Path) -> None:
    packager = make_packager(tmp_path)
    scripts_dir = add_managed_runtime_pack(packager, tmp_path)
    add_native_libraries(scripts_dir, {'Windows-win64': ''})
    set_package(packager, 'Client', 'Linux', 'x64')

    with pytest.raises(AssertionError, match='NativeScripts-client holds 0 native script libraries for Linux-x64'):
        packager.collect_resource_files('Scripts', 'Client')


def test_a_client_package_ships_its_library_without_symbols(tmp_path: Path, monkeypatch) -> None:
    packager = make_packager(tmp_path)
    scripts_dir = add_managed_runtime_pack(packager, tmp_path)
    add_native_libraries(scripts_dir)
    set_package(packager, 'Client', 'Windows', 'win64')
    patched = fake_pdb_patch(monkeypatch)
    output_resources = Path(packager.target_output_path) / packager.resources_dir
    output_resources.mkdir(parents=True)

    packager.package_resource_pack('Scripts', packager.collect_resource_files('Scripts', 'Client'), packager.resources_dir)

    entries = read_resource_pack(output_resources / 'Scripts.fores')
    assert native_entries(entries) == {'NativeScripts/NativeScripts-client/Scripts.Client.Windows-win64.dll'}
    assert entries['NativeScripts/NativeScripts-client/Scripts.Client.Windows-win64.dll'] == b'MZ patched'
    assert patched == [('Scripts.Client.Windows-win64.dll', 'Scripts.Client.Windows-win64.pdb')]
    assert (scripts_dir / 'NativeScripts' / 'NativeScripts-client' / 'Scripts.Client.Windows-win64.dll').read_bytes().endswith(b'with symbols')


def test_a_windows_client_library_is_signed_before_the_pack_seals_it(tmp_path: Path, monkeypatch) -> None:
    packager = make_packager(tmp_path)
    scripts_dir = add_managed_runtime_pack(packager, tmp_path)
    add_native_libraries(scripts_dir)
    set_package(packager, 'Client', 'Windows', 'win64')
    fake_pdb_patch(monkeypatch)
    signed: list[str] = []

    def sign(command) -> int:
        signed.append(Path(command[1]).name)
        Path(command[1]).write_bytes(b'MZ signed')
        return 0

    packager.code_signing_hook = lambda: 'sign-hook'
    monkeypatch.setattr(package.subprocess, 'call', sign)
    output_resources = Path(packager.target_output_path) / packager.resources_dir
    output_resources.mkdir(parents=True)

    packager.package_resource_pack('Scripts', packager.collect_resource_files('Scripts', 'Client'), packager.resources_dir)

    entries = read_resource_pack(output_resources / 'Scripts.fores')
    assert signed == ['Scripts.Client.Windows-win64.dll']
    assert entries['NativeScripts/NativeScripts-client/Scripts.Client.Windows-win64.dll'] == b'MZ signed'


def test_a_client_package_with_managed_runtime_strips_its_elf_library(tmp_path: Path, monkeypatch) -> None:
    packager = make_packager(tmp_path)
    scripts_dir = add_managed_runtime_pack(packager, tmp_path)
    add_native_libraries(scripts_dir)
    binary_dir = tmp_path / 'Binaries' / 'Client-Linux-x64'
    binary_dir.mkdir(parents=True)
    (binary_dir / 'LF_Client.build-hash').write_text('build')
    add_binary_managed_runtime(binary_dir, b'linux corelib')
    set_package(packager, 'Client', 'Linux', 'x64')
    stripped = fake_strip(monkeypatch)
    output_resources = Path(packager.target_output_path) / packager.resources_dir
    output_resources.mkdir(parents=True)

    packager.package_target_managed_runtime_resources('Client')

    entries = read_resource_pack(output_resources / 'Scripts.fores')
    assert native_entries(entries) == {'NativeScripts/NativeScripts-client/Scripts.Client.Linux-x64.so'}
    assert entries['NativeScripts/NativeScripts-client/Scripts.Client.Linux-x64.so'] == package.ELF_MAGIC + b' stripped'
    assert stripped == ['Scripts.Client.Linux-x64.so']


def test_a_server_package_keeps_its_own_library_with_symbols(tmp_path: Path, monkeypatch) -> None:
    packager = make_packager(tmp_path)
    scripts_dir = add_managed_runtime_pack(packager, tmp_path, target='Server')
    add_native_libraries(scripts_dir)
    binary_dir = tmp_path / 'Binaries' / 'Server-Linux-x64'
    binary_dir.mkdir(parents=True)
    (binary_dir / 'LF_Server.build-hash').write_text('build')
    add_binary_managed_runtime(binary_dir, b'linux server corelib')
    set_package(packager, 'Server', 'Linux', 'x64')
    stripped = fake_strip(monkeypatch)
    output_resources = Path(packager.target_output_path) / packager.resources_dir
    output_resources.mkdir(parents=True)

    packager.package_target_managed_runtime_resources('Server')

    entries = read_resource_pack(output_resources / 'Scripts.fores')
    assert native_entries(entries) == {'NativeScripts/NativeScripts-server/Scripts.Server.Linux-x64.so'}
    assert entries['NativeScripts/NativeScripts-server/Scripts.Server.Linux-x64.so'].endswith(b'with symbols')
    assert stripped == []


def test_the_server_files_client_library_symbols_away(tmp_path: Path) -> None:
    packager = make_packager(tmp_path)
    scripts_dir = add_managed_runtime_pack(packager, tmp_path)
    add_native_libraries(scripts_dir)
    set_package(packager, 'Server', 'Linux', 'x64')

    assert native_entries(Path(file_path).relative_to(scripts_dir).as_posix()
                          for file_path in packager.collect_resource_files('Scripts', 'Client', native_targets=set())) == set()
    for target in ('Server', 'Client', 'Mapper'):
        assert not any('ClientSymbols' in file_path for file_path in packager.collect_resource_files('Scripts', target, native_targets=set()))

    packager.package_native_client_symbols()

    symbols = Path(packager.target_output_path) / 'ClientSymbols' / 'NativeScripts'
    assert {path.name: path.read_bytes() for path in symbols.iterdir()} == {
        'Scripts.Client.Windows-win64.dll': b'MZ client Windows-win64 with symbols',
        'Scripts.Client.Windows-win64.pdb': b'client pdb',
        'Scripts.Client.Linux-x64.so': package.ELF_MAGIC + b' client Linux-x64 with symbols',
    }


def add_client_entry(tmp_path: Path, entry_name: str, marker: bytes) -> None:
    binary_dir = tmp_path / 'Binaries' / entry_name
    binary_dir.mkdir(parents=True)
    (binary_dir / 'LF_Client.build-hash').write_text('build')
    add_binary_managed_runtime(binary_dir, marker)


def test_each_client_payload_takes_the_library_of_its_target(tmp_path: Path, monkeypatch) -> None:
    packager = make_packager(tmp_path)
    scripts_dir = add_managed_runtime_pack(packager, tmp_path)
    add_native_libraries(scripts_dir)
    packager.args.expect_client_runtime = ['Windows:win64:', 'Linux:x64:', 'Web:wasm:']
    patched = fake_pdb_patch(monkeypatch)
    stripped = fake_strip(monkeypatch)
    monkeypatch.setattr(packager, 'verify_expected_client_runtime_payloads', lambda *args: None)
    for entry_name in ('Client-Windows-win64', 'Client-Linux-x64', 'Client-Web-wasm'):
        add_client_entry(tmp_path, entry_name, entry_name.encode())

    packager.package_all_client_runtime_update_payloads()

    platform_root = Path(packager.target_output_path) / 'PlatformBinaries'
    windows = read_resource_pack(platform_root / 'Windows-win64' / 'Scripts.fores')
    linux = read_resource_pack(platform_root / 'Linux-x64' / 'Scripts.fores')
    web = read_resource_pack(platform_root / 'Web-wasm' / 'Scripts.fores')
    assert native_entries(windows) == {'NativeScripts/NativeScripts-client/Scripts.Client.Windows-win64.dll'}
    assert windows['NativeScripts/NativeScripts-client/Scripts.Client.Windows-win64.dll'] == b'MZ patched'
    assert native_entries(linux) == {'NativeScripts/NativeScripts-client/Scripts.Client.Linux-x64.so'}
    assert linux['NativeScripts/NativeScripts-client/Scripts.Client.Linux-x64.so'] == package.ELF_MAGIC + b' stripped'
    assert native_entries(web) == set()
    assert patched == [('Scripts.Client.Windows-win64.dll', 'Scripts.Client.Windows-win64.pdb')]
    assert stripped == ['Scripts.Client.Linux-x64.so']


def test_a_client_payload_without_the_library_of_its_target_fails(tmp_path: Path, monkeypatch) -> None:
    packager = make_packager(tmp_path)
    scripts_dir = add_managed_runtime_pack(packager, tmp_path)
    add_native_libraries(scripts_dir, {'Windows-win64': ''})
    fake_strip(monkeypatch)
    add_client_entry(tmp_path, 'Client-Linux-x64', b'linux corelib')

    with pytest.raises(AssertionError, match='holds 0 native script libraries for Linux-x64'):
        packager.package_all_client_runtime_update_payloads()


def make_native_only_pack(packager, tmp_path: Path) -> Path:
    # A project with native scripts only bakes no managed runtime beside the libraries
    scripts_dir = tmp_path / 'Baking' / 'Scripts'
    scripts_dir.mkdir(parents=True)
    (scripts_dir / 'Game.txt').write_bytes(b'game data')
    baking_dir = scripts_dir.parent
    (baking_dir / 'Resources.build-hash').write_text('build', encoding='utf-8')
    (baking_dir / 'Resources.baking-config-hash').write_text('fixture-config', encoding='utf-8')
    (baking_dir / 'Resources.usage.json').write_text(json.dumps({
        'Version': 2, 'BuildHash': 'build', 'BakingConfigHash': 'fixture-config', 'Packs': {'Scripts': []}, 'OnDemand': {},
    }), encoding='utf-8')
    add_native_libraries(scripts_dir)
    packager.get_target_resource_packs = lambda requested_target: ['Scripts'] if requested_target == 'Client' else []
    return scripts_dir


def test_native_libraries_without_managed_runtime_get_payloads_of_their_own(tmp_path: Path, monkeypatch) -> None:
    packager = make_packager(tmp_path)
    make_native_only_pack(packager, tmp_path)
    packager.args.expect_client_runtime = ['Linux:x64:']
    fake_strip(monkeypatch)
    binary_dir = tmp_path / 'Binaries' / 'Client-Linux-x64'
    binary_dir.mkdir(parents=True)
    (binary_dir / 'LF_ClientLib.build-hash').write_text('build')
    (binary_dir / 'LF_ClientLib.so').write_bytes(package.ELF_MAGIC + b' runtime')

    packager.package_all_client_runtime_update_payloads()

    entries = read_resource_pack(Path(packager.target_output_path) / 'PlatformBinaries' / 'Linux-x64' / 'Scripts.fores')
    assert entries['Game.txt'] == b'game data'
    assert native_entries(entries) == {'NativeScripts/NativeScripts-client/Scripts.Client.Linux-x64.so'}


def test_an_expected_client_needs_its_native_script_payload(tmp_path: Path) -> None:
    packager = make_packager(tmp_path)
    make_native_only_pack(packager, tmp_path)
    packager.args.expect_client_runtime = ['Windows:win64:']

    with pytest.raises(AssertionError, match='Client native script payload missing from the server package: expected Scripts.fores under PlatformBinaries/Windows-win64'):
        packager.package_all_client_runtime_update_payloads()


def add_linked_binary(tmp_path: Path, entry_name: str, binary_name: str, role: str) -> Path:
    # The build records the role a binary links beside it, as it records the build hash
    binary_dir = tmp_path / 'Binaries' / entry_name
    binary_dir.mkdir(parents=True, exist_ok=True)
    (binary_dir / f'{binary_name}.build-hash').write_text('build')
    (binary_dir / f'{binary_name}.native-scripts').write_text(role + '\n')
    return binary_dir


@pytest.mark.parametrize(('target', 'platform', 'arch', 'linked_role', 'expected'), [
    ('Client', 'Windows', 'win64', 'Client', set()),
    ('Client', 'Linux', 'x64', 'Client', set()),
    ('Server', 'Linux', 'x64', 'Server', set()),
    ('Server', 'Linux', 'x64', 'Client', {'NativeScripts/NativeScripts-server/Scripts.Server.Linux-x64.so'}),
])
def test_a_package_leaves_out_the_library_its_binary_links(
    tmp_path: Path, target: str, platform: str, arch: str, linked_role: str, expected: set[str],
) -> None:
    packager = make_packager(tmp_path)
    scripts_dir = add_managed_runtime_pack(packager, tmp_path, target=target)
    add_native_libraries(scripts_dir)
    set_package(packager, target, platform, arch)
    add_linked_binary(tmp_path, f'{target}-{platform}-{arch}', f'LF_{target}', linked_role)

    files = packager.collect_resource_files('Scripts', target)

    assert native_entries(Path(file_path).relative_to(scripts_dir).as_posix() for file_path in files) == expected


def test_a_linked_role_needs_no_baked_library_of_its_target(tmp_path: Path) -> None:
    packager = make_packager(tmp_path)
    scripts_dir = add_managed_runtime_pack(packager, tmp_path)
    add_native_libraries(scripts_dir, {'Windows-win64': ''})
    set_package(packager, 'Client', 'Linux', 'x64')
    add_linked_binary(tmp_path, 'Client-Linux-x64', 'LF_Client', 'Client')

    files = packager.collect_resource_files('Scripts', 'Client')

    assert native_entries(Path(file_path).relative_to(scripts_dir).as_posix() for file_path in files) == set()


def test_an_unknown_linked_role_fails(tmp_path: Path) -> None:
    binary_dir = add_linked_binary(tmp_path, 'Client-Linux-x64', 'LF_Client', 'Baker')

    with pytest.raises(AssertionError, match='Unknown linked native script role'):
        package.read_native_script_linked_role(binary_dir, 'LF_Client')

    assert package.read_native_script_linked_role(binary_dir, 'LF_ClientLib') is None


def test_a_client_runtime_that_links_its_library_gets_no_library_payload(tmp_path: Path, monkeypatch) -> None:
    packager = make_packager(tmp_path)
    fake_strip(monkeypatch)
    fake_pdb_patch(monkeypatch)
    make_native_only_pack(packager, tmp_path)
    packager.args.expect_client_runtime = ['Windows:win64:', 'Linux:x64:']
    windows_dir = add_linked_binary(tmp_path, 'Client-Windows-win64', 'LF_ClientLib', 'Client')
    (windows_dir / 'LF_ClientLib.dll').write_bytes(b'MZ runtime')
    linux_dir = tmp_path / 'Binaries' / 'Client-Linux-x64'
    linux_dir.mkdir(parents=True)
    (linux_dir / 'LF_ClientLib.build-hash').write_text('build')
    (linux_dir / 'LF_ClientLib.so').write_bytes(package.ELF_MAGIC + b' runtime')

    packager.package_all_client_runtime_update_payloads()

    platform_root = Path(packager.target_output_path) / 'PlatformBinaries'
    assert (platform_root / 'Windows-win64' / 'Game.dll').is_file()
    assert not (platform_root / 'Windows-win64' / 'Scripts.fores').exists()
    assert native_entries(read_resource_pack(platform_root / 'Linux-x64' / 'Scripts.fores')) == {
        'NativeScripts/NativeScripts-client/Scripts.Client.Linux-x64.so'}


def test_client_variants_of_one_target_agree_on_linking_the_library(tmp_path: Path) -> None:
    packager = make_packager(tmp_path)
    make_native_only_pack(packager, tmp_path)
    add_linked_binary(tmp_path, 'Client-Windows-win64', 'LF_Client', 'Client')
    steam_dir = tmp_path / 'Binaries' / 'Client-Windows-win64-Steam'
    steam_dir.mkdir(parents=True)
    (steam_dir / 'LF_Client.build-hash').write_text('build')

    with pytest.raises(AssertionError, match='disagree on linking the native script library: Windows-win64'):
        packager.package_all_client_runtime_update_payloads()


@pytest.mark.parametrize(('relative_path', 'target'), [
    ('NativeScripts/NativeScripts-client/Scripts.Client.Windows-win64.dll', 'Windows-win64'),
    ('NativeScripts/NativeScripts-server/Game.Pack.Server.Linux-arm64.so', 'Linux-arm64'),
    ('NativeScripts/NativeScripts-mapper/Scripts.Mapper.macOS-arm64.dylib', 'macOS-arm64'),
    ('NativeScripts/ClientSymbols-server/Scripts.Client.Windows-win64.pdb', None),
    ('Assemblies/Assemblies-client/Scripts.Client.dll', None),
])
def test_library_target_comes_from_the_library_name(relative_path: str, target: str | None) -> None:
    assert package.native_script_library_target(relative_path) == target
