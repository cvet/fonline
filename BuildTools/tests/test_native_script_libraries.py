from __future__ import annotations

import json
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import native_script_libraries
from test_managed_runtime_packaging import add_managed_runtime_pack, make_packager
from test_native_script_packaging import native_entries, set_package

PROJECT_TEMPLATE = '''if(NOT FO_NATIVE_SCRIPT_STATIC)
add_library(NativeScripts_Baker ${{FO_NATIVE_SCRIPT_LIBRARY_TYPE}})
    set_target_properties(NativeScripts_Baker PROPERTIES
        OUTPUT_NAME "{pack}.Baker.${{FO_NATIVE_SCRIPT_TARGET}}"
endif()
{roles}'''
ROLE_TEMPLATE = '''add_library(NativeScripts_{role} ${{FO_NATIVE_SCRIPT_LIBRARY_TYPE}})
    set_target_properties(NativeScripts_{role} PROPERTIES
        OUTPUT_NAME "{pack}.{role}.${{FO_NATIVE_SCRIPT_TARGET}}"
'''


def write_project(project_dir: Path, roles: tuple[str, ...], pack: str = 'Scripts') -> None:
    project_dir.mkdir(parents=True, exist_ok=True)
    role_text = ''.join(ROLE_TEMPLATE.format(role=role, pack=pack) for role in roles)
    (project_dir / 'CMakeLists.txt').write_text(PROJECT_TEMPLATE.format(pack=pack, roles=role_text), encoding='utf-8')
    write_inputs(project_dir, (*roles, 'Baker'))


def write_inputs(project_dir: Path, roles: tuple[str, ...]) -> None:
    for role in roles:
        (project_dir / role).mkdir(parents=True, exist_ok=True)
        (project_dir / role / 'NativeScriptInputs.txt').write_text(f'{role.lower()}-key\n', encoding='utf-8')


def test_a_project_names_its_pack_and_runtime_roles_apart_from_its_baker_library(tmp_path: Path) -> None:
    write_project(tmp_path, ('Server',), pack='Game.Scripts')

    assert native_script_libraries.read_project(tmp_path) == native_script_libraries.NativeScriptProject('Game.Scripts', ('Server',), True)


def test_a_missing_project_fails(tmp_path: Path) -> None:
    with pytest.raises(SystemExit, match='Native script project not found'):
        native_script_libraries.read_project(tmp_path)


def test_built_libraries_take_the_resource_paths_of_the_bake(tmp_path: Path) -> None:
    project = native_script_libraries.NativeScriptProject('Scripts', ('Server', 'Client'))
    write_inputs(tmp_path, project.roles)
    for name in ('Scripts.Server.Windows-win64.dll', 'Scripts.Client.Windows-win64.dll', 'Scripts.Client.Windows-win64.pdb'):
        (tmp_path / name).write_bytes(b'MZ')

    files = native_script_libraries.collect_built_libraries(tmp_path, tmp_path, project, 'Windows-win64')

    assert [file.resource_path for file in files] == [
        'NativeScripts/NativeScripts-server/Scripts.Server.Windows-win64.dll',
        'NativeScripts/NativeScripts-server/Scripts.Server.Windows-win64.dll.inputs',
        'NativeScripts/NativeScripts-client/Scripts.Client.Windows-win64.dll',
        'NativeScripts/NativeScripts-client/Scripts.Client.Windows-win64.dll.inputs',
        'NativeScripts/ClientSymbols-server/Scripts.Client.Windows-win64.pdb',
    ]
    assert files[1].source == tmp_path / 'Server' / 'NativeScriptInputs.txt'


def test_a_project_without_the_inputs_key_of_a_role_fails(tmp_path: Path) -> None:
    project = native_script_libraries.NativeScriptProject('Scripts', ('Server',))
    (tmp_path / 'Scripts.Server.Linux-x64.so').write_bytes(b'ELF')

    with pytest.raises(SystemExit, match='has no inputs key of its Server sources'):
        native_script_libraries.collect_built_libraries(tmp_path, tmp_path, project, 'Linux-x64')


def test_an_export_carries_the_inputs_keys(tmp_path: Path) -> None:
    write_project(tmp_path / 'project', ('Server',))
    (tmp_path / 'project' / 'Server' / 'NativeApi.cppm').write_text('api', encoding='utf-8')

    native_script_libraries.export_project(tmp_path / 'project', tmp_path / 'export')

    assert (tmp_path / 'export' / 'Server' / 'NativeScriptInputs.txt').read_text(encoding='utf-8') == 'server-key\n'


def test_a_windows_client_library_without_its_pdb_fails(tmp_path: Path) -> None:
    project = native_script_libraries.NativeScriptProject('Scripts', ('Client',))
    (tmp_path / 'Scripts.Client.Windows-win64.dll').write_bytes(b'MZ')

    write_inputs(tmp_path, project.roles)

    with pytest.raises(SystemExit, match='linked without its PDB'):
        native_script_libraries.collect_built_libraries(tmp_path, tmp_path, project, 'Windows-win64')


def test_a_role_library_that_was_not_built_fails(tmp_path: Path) -> None:
    project = native_script_libraries.NativeScriptProject('Scripts', ('Server',))

    with pytest.raises(SystemExit, match='was not produced'):
        native_script_libraries.collect_built_libraries(tmp_path, tmp_path, project, 'Linux-x64')


def stage_linux_server(tmp_path: Path) -> Path:
    build_output = tmp_path / 'build'
    build_output.mkdir()
    (build_output / 'Scripts.Server.Linux-x64.so').write_bytes(b'\x7fELF server Linux-x64')
    project = native_script_libraries.NativeScriptProject('Scripts', ('Server',))
    write_inputs(build_output, project.roles)
    staged = tmp_path / 'staged'
    native_script_libraries.stage_libraries(project, native_script_libraries.collect_built_libraries(build_output, build_output, project, 'Linux-x64'), staged)
    return staged


def test_installed_libraries_are_packaged_as_baked_ones(tmp_path: Path) -> None:
    packager = make_packager(tmp_path)
    scripts_dir = add_managed_runtime_pack(packager, tmp_path, target='Server')
    staged = stage_linux_server(tmp_path)

    native_script_libraries.install_libraries(staged, tmp_path / 'Baking')
    set_package(packager, 'Server', 'Linux', 'x64')
    files = packager.collect_resource_files('Scripts', 'Server')

    assert native_entries(Path(file_path).relative_to(scripts_dir).as_posix() for file_path in files) == {
        'NativeScripts/NativeScripts-server/Scripts.Server.Linux-x64.so'}
    assert (staged / 'Scripts' / 'NativeScripts' / 'NativeScripts-server' / 'Scripts.Server.Linux-x64.so.inputs').is_file()
    assert not (tmp_path / 'Baking' / 'Scripts' / 'NativeScripts' / 'NativeScripts-server' / 'Scripts.Server.Linux-x64.so.inputs').exists()


def test_installing_a_library_again_lists_it_once(tmp_path: Path) -> None:
    packager = make_packager(tmp_path)
    add_managed_runtime_pack(packager, tmp_path, target='Server')
    staged = stage_linux_server(tmp_path)

    native_script_libraries.install_libraries(staged, tmp_path / 'Baking')
    native_script_libraries.install_libraries(staged, tmp_path / 'Baking')
    usage = json.loads((tmp_path / 'Baking' / 'Resources.usage.json').read_text(encoding='utf-8'))

    assert usage['Packs']['Scripts'].count('NativeScripts/NativeScripts-server/Scripts.Server.Linux-x64.so') == 1


def test_a_staged_baker_library_stays_out_of_the_baked_output(tmp_path: Path) -> None:
    packager = make_packager(tmp_path)
    add_managed_runtime_pack(packager, tmp_path, target='Server')
    staged = stage_linux_server(tmp_path)
    baker_dir = staged / 'Scripts' / 'NativeScripts' / 'NativeScripts-baker'
    baker_dir.mkdir(parents=True)
    (baker_dir / 'Scripts.Baker.Linux-x64.so').write_bytes(b'\x7fELF baker')
    (baker_dir / 'Scripts.Baker.Linux-x64.so.inputs').write_text('baker-key\n', encoding='utf-8')

    installed = native_script_libraries.install_libraries(staged, tmp_path / 'Baking')

    assert installed == ['Scripts/NativeScripts/NativeScripts-server/Scripts.Server.Linux-x64.so']
    assert not (tmp_path / 'Baking' / 'Scripts' / 'NativeScripts' / 'NativeScripts-baker').exists()


def test_a_file_outside_the_library_layout_is_refused_before_any_copy(tmp_path: Path) -> None:
    packager = make_packager(tmp_path)
    add_managed_runtime_pack(packager, tmp_path, target='Server')
    staged = stage_linux_server(tmp_path)
    (staged / 'Scripts' / 'Other.txt').write_text('other', encoding='utf-8')

    with pytest.raises(SystemExit, match='Not a native script library resource: Scripts/Other.txt'):
        native_script_libraries.install_libraries(staged, tmp_path / 'Baking')

    assert not (tmp_path / 'Baking' / 'Scripts' / 'NativeScripts').exists()


def test_a_library_of_a_pack_the_bake_did_not_produce_is_refused(tmp_path: Path) -> None:
    packager = make_packager(tmp_path)
    add_managed_runtime_pack(packager, tmp_path, target='Server')
    staged = stage_linux_server(tmp_path)
    (staged / 'Scripts').rename(staged / 'Other')

    with pytest.raises(SystemExit, match='a pack the bake did not produce'):
        native_script_libraries.install_libraries(staged, tmp_path / 'Baking')


def run_build(tmp_path: Path, monkeypatch: pytest.MonkeyPatch, platform_name: str, target_file: str, sanitizer: str | None = None, baker_file: str | None = None) -> list[list[str]]:
    import buildtools

    commands: list[list[str]] = []

    def run(command, cwd=None, env=None) -> None:
        commands.append([str(part) for part in command])
        if '--build' in commands[-1]:
            output = tmp_path / 'Workspace' / (f'build-{platform_name}-native-scripts' + (f'-san-{sanitizer}' if sanitizer else '')) / 'Output'
            output.mkdir(parents=True, exist_ok=True)
            for name in (target_file, baker_file):
                if name:
                    (output / name).write_bytes(b'library')

    monkeypatch.setattr(buildtools, 'run', run)
    monkeypatch.setattr(buildtools, 'discover_ninja', lambda: '/usr/bin/ninja')
    write_project(tmp_path / 'project', ('Server',))
    env = {'FO_WORKSPACE': str(tmp_path / 'Workspace'), 'FO_PROJECT_ROOT': str(tmp_path / 'checkout')}

    buildtools.build_native_script_libraries(platform_name, tmp_path / 'project', tmp_path / 'staged', 'RelWithDebInfo', env, sanitizer, baker_file is not None)

    return commands


@pytest.mark.skipif(not sys.platform.startswith('linux'), reason='a Linux library needs a Linux host')
def test_a_linux_build_configures_ninja_for_its_target(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr('platform.machine', lambda: 'x86_64')

    configure, build = run_build(tmp_path, monkeypatch, 'linux', 'Scripts.Server.Linux-x64.so')

    assert configure[:4] == ['cmake', '-G', 'Ninja', '-DCMAKE_MAKE_PROGRAM=/usr/bin/ninja']
    assert '-DFO_NATIVE_SCRIPT_TARGET=Linux-x64' in configure
    assert build[-2:] == ['--target', 'NativeScripts_Server']
    assert (tmp_path / 'staged' / 'Scripts' / 'NativeScripts' / 'NativeScripts-server' / 'Scripts.Server.Linux-x64.so').is_file()


@pytest.mark.skipif(sys.platform != 'win32', reason='a Windows library needs an MSVC host')
def test_a_windows_build_configures_the_platform_of_its_target(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    configure, build = run_build(tmp_path, monkeypatch, 'win64', 'Scripts.Server.Windows-win64.dll')

    assert configure[:3] == ['cmake', '-A', 'x64']
    assert f'-DFO_NATIVE_SCRIPT_SOURCE_DIR={(tmp_path / "checkout").as_posix()}' in configure
    assert '-DFO_NATIVE_SCRIPT_TARGET=Windows-win64' in configure
    assert build[-2:] == ['--target', 'NativeScripts_Server']


@pytest.mark.skipif(sys.platform != 'win32', reason='a Windows library needs an MSVC host')
def test_a_windows_7_library_with_a_later_import_fails(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    import check_windows7_imports

    monkeypatch.setattr(check_windows7_imports, 'check_binary', lambda binary: [check_windows7_imports.ImportedSymbol('kernel32.dll', 'CreateFile2')])

    with pytest.raises(SystemExit, match='imports functions Windows 7 lacks: kernel32.dll!CreateFile2'):
        run_build(tmp_path, monkeypatch, 'win32-win7', 'Scripts.Server.Windows-win32.dll')

    assert not (tmp_path / 'staged').exists()


HOST_BUILD = ('win64', 'Scripts.Server.Windows-win64.dll') if sys.platform == 'win32' else ('linux', 'Scripts.Server.Linux-x64.so')


@pytest.mark.skipif(sys.platform != 'win32' and not sys.platform.startswith('linux'), reason='libraries build on Windows and Linux hosts')
@pytest.mark.parametrize(('cached_project', 'kept'), [('project', True), ('another-project', False)])
def test_the_build_dir_of_another_project_starts_over(tmp_path: Path, monkeypatch: pytest.MonkeyPatch, cached_project: str, kept: bool) -> None:
    monkeypatch.setattr('platform.machine', lambda: 'x86_64')
    build_dir = tmp_path / 'Workspace' / f'build-{HOST_BUILD[0]}-native-scripts'
    build_dir.mkdir(parents=True)
    (build_dir / 'CMakeCache.txt').write_text(f'CMAKE_HOME_DIRECTORY:INTERNAL={(tmp_path / cached_project).as_posix()}\n', encoding='utf-8')

    run_build(tmp_path, monkeypatch, *HOST_BUILD)

    assert (build_dir / 'CMakeCache.txt').is_file() == kept


@pytest.mark.skipif(sys.platform != 'win32' and not sys.platform.startswith('linux'), reason='libraries build on Windows and Linux hosts')
def test_an_instrumented_build_keeps_its_own_build_dir(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr('platform.machine', lambda: 'x86_64')

    configure, _ = run_build(tmp_path, monkeypatch, *HOST_BUILD, sanitizer='address')

    assert any(arg.startswith('-DCMAKE_CXX_FLAGS_INIT=') and 'fsanitize=address' in arg for arg in configure)
    assert (tmp_path / 'Workspace' / f'build-{HOST_BUILD[0]}-native-scripts-san-address').is_dir()
    assert not (tmp_path / 'Workspace' / f'build-{HOST_BUILD[0]}-native-scripts').exists()


@pytest.mark.skipif(sys.platform != 'win32' and not sys.platform.startswith('linux'), reason='libraries build on Windows and Linux hosts')
@pytest.mark.parametrize('baker', [False, True])
def test_a_baker_library_is_built_on_request(tmp_path: Path, monkeypatch: pytest.MonkeyPatch, baker: bool) -> None:
    monkeypatch.setattr('platform.machine', lambda: 'x86_64')
    baker_file = HOST_BUILD[1].replace('.Server.', '.Baker.')

    _, build = run_build(tmp_path, monkeypatch, *HOST_BUILD, baker_file=baker_file if baker else None)

    baker_library = tmp_path / 'staged' / 'Scripts' / 'NativeScripts' / 'NativeScripts-baker' / baker_file
    assert ('NativeScripts_Baker' in build) == baker
    assert baker_library.is_file() == baker
    assert Path(f'{baker_library}.inputs').is_file() == baker


@pytest.mark.parametrize(('platform_name', 'sanitizer', 'expected'), [
    ('linux', 'address', ['-DCMAKE_CXX_FLAGS_INIT=-fsanitize=address -fno-omit-frame-pointer -fsanitize-address-use-after-return=never', '-DCMAKE_SHARED_LINKER_FLAGS_INIT=-fsanitize=address']),
    ('linux', 'undefined', ['-DCMAKE_CXX_FLAGS_INIT=-fsanitize=undefined -fno-omit-frame-pointer', '-DCMAKE_SHARED_LINKER_FLAGS_INIT=-fsanitize=undefined']),
    ('win64', 'address', ['-DCMAKE_CXX_FLAGS_INIT=/fsanitize=address', '-DCMAKE_CXX_FLAGS_DEBUG=/Ob0 /Od',
                          '-DCMAKE_SHARED_LINKER_FLAGS_DEBUG=/debug /INCREMENTAL:NO',
                          '-DCMAKE_SHARED_LINKER_FLAGS_RELWITHDEBINFO=/debug /INCREMENTAL:NO']),
])
def test_a_sanitizer_extends_the_toolchain_flags(platform_name: str, sanitizer: str, expected: list[str]) -> None:
    import buildtools

    assert buildtools.make_native_script_sanitizer_args(platform_name, sanitizer) == expected


def test_msvc_builds_no_undefined_behavior_sanitizer() -> None:
    import buildtools

    with pytest.raises(SystemExit, match='MSVC builds no undefined sanitizer'):
        buildtools.make_native_script_sanitizer_args('win64', 'undefined')


def test_a_statically_linked_platform_builds_no_library(tmp_path: Path) -> None:
    import buildtools

    with pytest.raises(SystemExit, match='are not built for web'):
        buildtools.build_native_script_libraries('web', tmp_path, tmp_path, 'RelWithDebInfo', {})


@pytest.mark.parametrize(('setting', 'expected'), [
    ('', ('Workspace', 'build-win64-toolset' if sys.platform == 'win32' else 'build-linux-toolset', 'GeneratedSource', 'NativeScripts')),
    ('Generated/Native', ('checkout', 'Generated', 'Native')),
])
def test_the_exported_project_defaults_to_the_one_the_baker_writes(tmp_path: Path, setting: str, expected: tuple[str, ...]) -> None:
    import buildtools

    (tmp_path / 'checkout').mkdir()
    (tmp_path / 'checkout' / 'Game.fomain').write_text(f'Common.GameName = Game\nNativeScript.GeneratedDir = {setting}\n', encoding='utf-8')
    env = {'FO_WORKSPACE': str(tmp_path / 'Workspace'), 'FO_PROJECT_ROOT': str(tmp_path / 'checkout')}

    assert buildtools.resolve_native_script_project_dir(env) == tmp_path.joinpath(*expected).resolve()


def test_an_appended_generated_dir_needs_an_explicit_project(tmp_path: Path) -> None:
    import buildtools

    (tmp_path / 'Game.fomain').write_text('Common.GameName = Game\nNativeScript.GeneratedDir += Native\n', encoding='utf-8')

    with pytest.raises(SystemExit, match='pass --project'):
        buildtools.resolve_native_script_project_dir({'FO_WORKSPACE': str(tmp_path), 'FO_PROJECT_ROOT': str(tmp_path)})
