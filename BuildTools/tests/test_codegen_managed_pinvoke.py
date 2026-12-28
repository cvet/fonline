from __future__ import annotations

from pathlib import Path
import shutil
import subprocess
import sys

import pytest

from _timeouts import CMAKE_TIMEOUT_SECONDS

TOOLS = Path(__file__).resolve().parents[1]


@pytest.mark.skipif(sys.platform != 'linux', reason='Uses ELF archives and nm')
@pytest.mark.parametrize('generator', ('Unix Makefiles', 'Ninja Multi-Config'))
def test_managed_pinvoke_tracks_archives_without_repeating_runtime_setup(tmp_path: Path, generator: str) -> None:
    for tool in ('cc', 'c++', 'ar', 'nm', 'cmake', 'ninja' if generator.startswith('Ninja') else 'make'):
        if not shutil.which(tool):
            pytest.skip(f'{tool} is required')

    def run(*command: str) -> str:
        return subprocess.check_output(command, cwd=tmp_path, stderr=subprocess.STDOUT, text=True,
                                       timeout=CMAKE_TIMEOUT_SECONDS)

    def build(config: str, expected: str, *, first: bool = False) -> None:
        log = run('cmake', '--build', 'build', '--config', config, '--target', 'Consumer', '--parallel', '4')
        assert log.count('Prepare test runtime') == int(first), log
        assert run(f'build/bin/{config}/Consumer') == expected

    def archive(config: str, symbol: str) -> None:
        (tmp_path / 'shim.c').write_text(f'void Entry_{symbol}(void) {{}}\n')
        run('cc', '-c', 'shim.c', '-o', 'shim.o')
        run('ar', 'rcs', f'{config}.a', 'shim.o')

    (tmp_path / 'Engine/BuildTools').mkdir(parents=True)
    for name in ('engine_version.py', 'generate_pinvoke_table.py'):
        shutil.copyfile(TOOLS / name, tmp_path / 'Engine/BuildTools' / name)
    (tmp_path / 'Engine/VERSION').write_text('2026.1.1-dev\n')
    (tmp_path / 'ManagedPInvokeTable.h').write_text('''#include <cstddef>
#define FO_BEGIN_NAMESPACE
#define FO_END_NAMESPACE
struct ManagedPInvokeEntry { const char* library; const char* name; const void* address; };
extern const ManagedPInvokeEntry ManagedPInvokeEntries[];
''')
    (tmp_path / 'main.cpp').write_text('''#include "ManagedPInvokeTable.h"
#include <cstdio>
int main() { std::printf("%s", ManagedPInvokeEntries[0].name); }
''')
    (tmp_path / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.22)
project(PInvoke CXX)
include("@TOOLS@/Init.cmake")
set(FO_ENGINE_ROOT Engine)
set(FO_MANAGED_SCRIPTING ON)
set(FO_CODEGEN_SCRIPT "@TOOLS@/codegen.py")
set(FO_MONO_CONFIGURATION $<IF:$<CONFIG:Debug>,Debug,Release>)
set(FO_MANAGED_SHIM_ARCHIVES "${CMAKE_CURRENT_BINARY_DIR}/runtime/${FO_MONO_CONFIGURATION}.a")
set(FO_MANAGED_PINVOKE_ARGS --library "Demo=Entry_=${FO_MANAGED_SHIM_ARCHIVES}")
set(marker "${CMAKE_CURRENT_BINARY_DIR}/runtime/${FO_MONO_CONFIGURATION}.ready")
add_custom_command(OUTPUT "${marker}" BYPRODUCTS ${FO_MANAGED_SHIM_ARCHIVES}
    COMMAND ${CMAKE_COMMAND} -E make_directory runtime
    COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/${FO_MONO_CONFIGURATION}.a" "${FO_MANAGED_SHIM_ARCHIVES}"
    COMMAND ${CMAKE_COMMAND} -E touch "${marker}"
    COMMENT "Prepare test runtime"
    VERBATIM)
add_custom_target(SetupManagedRuntime DEPENDS "${marker}")
include("@TOOLS@/cmake/stages/Codegen.cmake")
add_executable(Consumer main.cpp "${CMAKE_CURRENT_BINARY_DIR}/GeneratedSource/ManagedPInvokeTable.gen.cpp")
add_dependencies(Consumer ManagedPInvokeTable)
target_include_directories(Consumer PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(Consumer PRIVATE FO_DEBUG=$<CONFIG:Debug>)
target_link_libraries(Consumer PRIVATE ${FO_MANAGED_SHIM_ARCHIVES})
set_target_properties(Consumer PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/$<CONFIG>")
'''.replace('@TOOLS@', TOOLS.as_posix()), encoding='utf-8')

    archive('Debug', 'First')
    archive('Release', 'Release')
    run('cmake', '-G', generator, '-DCMAKE_BUILD_TYPE=Debug', '-S', '.', '-B', 'build')
    build('Debug', 'Entry_First', first=True)
    marker = tmp_path / 'build/runtime/Debug.ready'
    setup_time = marker.stat().st_mtime_ns
    archive('Debug', 'Updated')
    shutil.copyfile(tmp_path / 'Debug.a', tmp_path / 'build/runtime/Debug.a')
    build('Debug', 'Entry_Updated')
    debug_table = tmp_path / 'build/GeneratedSource/ManagedPInvokeTable.Debug.gen.inc'
    table_time = debug_table.stat().st_mtime_ns
    if generator == 'Ninja Multi-Config':
        build('Release', 'Entry_Release', first=True)
    (debug_table.parent / 'ManagedPInvokeTable.gen.cpp').unlink()
    build('Debug', 'Entry_Updated')
    assert debug_table.stat().st_mtime_ns == table_time
    debug_table.unlink()
    build('Debug', 'Entry_Updated')
    assert marker.stat().st_mtime_ns == setup_time
