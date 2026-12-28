from __future__ import annotations

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

import pytest


BUILDTOOLS_DIR = Path(__file__).resolve().parents[1]

sys.path.insert(0, str(BUILDTOOLS_DIR))
import buildtools as _buildtools  # noqa: E402
from managed_runtime_fixtures import write_published_runtime


@pytest.fixture(autouse=True)
def no_workspace_cache(monkeypatch: pytest.MonkeyPatch) -> None:
    # CI jobs configure the cache for the whole job, and these tests exercise the build it would otherwise replace
    monkeypatch.delenv(_buildtools.WORKSPACE_CACHE_VAR, raising=False)


def make_published_tree(root: Path, triplet: str) -> Path:
    tree = root / triplet
    write_published_runtime(tree, triplet.split(".")[0], "archive")
    return tree


def setup_mono_env(tmp_path: Path, prebuilt: Path | str) -> dict[str, str]:
    return {
        "FO_WORKSPACE": str(tmp_path / "workspace"),
        "FO_DOTNET_RUNTIME": "v10.0.11",
        "FO_MANAGED_RUNTIME_PREBUILT": str(prebuilt),
    }


def test_prebuilt_runtime_is_adopted_instead_of_being_built(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    prebuilt_root = tmp_path / "prebuilt"
    make_published_tree(prebuilt_root, "windows.x64.Release")

    def fail_clone(*args: object, **kwargs: object) -> None:
        raise AssertionError("a prebuilt runtime must not clone dotnet/runtime")

    monkeypatch.setattr(_buildtools, "clone_git_repo", fail_clone)
    _buildtools.setup_mono("windows", "x64", "Release", setup_mono_env(tmp_path, prebuilt_root))

    workspace = tmp_path / "workspace"
    assert (workspace / "output" / "mono" / "windows.x64.Release" / "lib" / "monosgen-2.0.lib").is_file()
    assert (workspace / f"READY_v10.0.11_windows.x64.Release{_buildtools.MONO_WINDOWS_SOURCE_MARKER_SUFFIX}").is_file()


def test_prebuilt_runtime_accepts_a_single_triplet_tree(tmp_path: Path) -> None:
    tree = make_published_tree(tmp_path / "prebuilt", "windows.x64.Release")

    _buildtools.setup_mono("windows", "x64", "Release", setup_mono_env(tmp_path, tree))

    assert (tmp_path / "workspace" / "output" / "mono" / "windows.x64.Release" / "include" / "mono-2.0").is_dir()


def test_prebuilt_runtime_must_be_a_published_tree(tmp_path: Path) -> None:
    empty = tmp_path / "prebuilt"
    empty.mkdir()

    with pytest.raises(SystemExit, match="not a published runtime tree"):
        _buildtools.setup_mono("windows", "x64", "Release", setup_mono_env(tmp_path, empty))


def test_windows_target_without_a_prebuilt_runtime_is_refused_off_windows(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(_buildtools.os, "name", "posix")
    env = setup_mono_env(tmp_path, "")
    env["FO_MANAGED_RUNTIME_PREBUILT"] = ""

    with pytest.raises(SystemExit, match="no Windows cross-target"):
        _buildtools.setup_mono("windows", "x64", "Release", env)


def test_mono_cmake_args_enable_overridable_allocators(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(_buildtools.os, "name", "nt")
    assert _buildtools.resolve_mono_cmake_args() == [f"/p:CMakeArgs={_buildtools.MONO_OVERRIDABLE_ALLOCATORS_CMAKE}"]
    monkeypatch.setattr(_buildtools.os, "name", "posix")
    assert _buildtools.resolve_mono_cmake_args() == [f"-p:CMakeArgs={_buildtools.MONO_OVERRIDABLE_ALLOCATORS_CMAKE}"]
    assert _buildtools.MONO_OVERRIDABLE_ALLOCATORS_CMAKE == "-DENABLE_OVERRIDABLE_ALLOCATORS=1"


def test_ready_marker_suffixes_match_the_cmake_stage() -> None:
    # The suffix is the cache key for an already-prepared host, so a rename that reaches only one of
    # the two places leaves runners serving a runtime built the old way
    stage = (BUILDTOOLS_DIR / "cmake" / "stages" / "ThirdParty.cmake").read_text(encoding="utf-8")

    for suffix in (
        _buildtools.MONO_BROWSER_SUBSET_MARKER_SUFFIX,
        _buildtools.MONO_ANDROID_SOURCE_MARKER_SUFFIX,
        _buildtools.MONO_APPLE_SOURCE_MARKER_SUFFIX,
        _buildtools.MONO_LINUX_SOURCE_MARKER_SUFFIX,
        _buildtools.MONO_WINDOWS_SOURCE_MARKER_SUFFIX,
        _buildtools.MONO_SUBSET_MARKER_SUFFIX,
    ):
        assert f"READY_${{FO_MONO_RUNTIME_VERSION}}_${{FO_MONO_TRIPLET}}{suffix})" in stage, suffix


@pytest.mark.skipif(shutil.which("cmake") is None, reason="CMake is required")
@pytest.mark.parametrize("target,flags", [
    ("linux", ["FO_LINUX"]), ("windows", ["FO_WINDOWS"]), ("browser", ["FO_WEB"]), ("android", ["FO_ANDROID"]),
    ("osx", ["FO_MAC"]), ("ios", ["FO_IOS"]), ("iossimulator", ["FO_IOS"]),
])
def test_cmake_selects_the_same_platform_cache_key(tmp_path: Path, target: str, flags: list[str]) -> None:
    stage = (BUILDTOOLS_DIR / "cmake/stages/ThirdParty.cmake").read_text(encoding="utf-8")
    start = stage.index("    if(FO_WEB)\n", stage.index("# Managed scripting runtime (Mono)"))
    end = stage.index("    endif()", start) + len("    endif()")
    script = tmp_path / "marker.cmake"
    script.write_text(
        "macro(SetValue name)\n  set(${name} ${ARGN})\nendmacro()\n"
        "macro(TemporaryCompat)\nendmacro()\n"
        "set(FO_MONO_RUNTIME_VERSION v10.0.11)\n"
        f"set(FO_MONO_TRIPLET {target}.x64.Release)\n"
        + "".join(f"set({flag} ON)\n" for flag in flags)
        + stage[start:end]
        + f'\nfile(WRITE "{(tmp_path / "marker.txt").as_posix()}" "${{FO_MONO_READY_MARKER}}")\n',
        encoding="utf-8",
    )
    result = subprocess.run([shutil.which("cmake"), "-P", str(script)], capture_output=True, text=True)
    assert result.returncode == 0 and not result.stderr, result.stdout + result.stderr
    assert (tmp_path / "marker.txt").read_text() == f"READY_v10.0.11_{target}.x64.Release{_buildtools.resolve_mono_marker_suffix(target)}"


@pytest.mark.parametrize("target,legacy_apple_patch", [
    ("linux", False),
    pytest.param("windows", False, marks=pytest.mark.skipif(os.name != "nt", reason="setup-mono refuses a Windows runtime on another host")),
    ("browser", False),
    ("android", False), ("osx", False), ("ios", False), ("iossimulator", False),
    ("osx", True), ("ios", True), ("iossimulator", True),
])
def test_source_patch_cache_rebuilds_and_republishes_once(tmp_path: Path, monkeypatch: pytest.MonkeyPatch, target: str, legacy_apple_patch: bool) -> None:
    env = setup_mono_env(tmp_path, "")
    workspace = Path(env["FO_WORKSPACE"])
    runtime = workspace / "runtime"
    runtime.mkdir(parents=True)
    triplet = f"{target}.x64.Release"
    if target == "browser":
        previous_suffix = _buildtools.MONO_SUBSET_MARKER_SUFFIX + "_wasmglue_asm_id_zlib_dispatch_o0"
    elif target == "windows":
        previous_suffix = _buildtools.MONO_SUBSET_MARKER_SUFFIX + "_embedded_debug_info_isa_fallback_suspend_retry_win7_stack_bounds"
    elif legacy_apple_patch:
        previous_suffix = _buildtools.MONO_SUBSET_MARKER_SUFFIX + "_apple_sources"
    else:
        previous_suffix = _buildtools.MONO_SUBSET_MARKER_SUFFIX
    (workspace / "CLONED_v10.0.11").touch()
    for phase in ("BUILT", "READY"):
        (workspace / f"{phase}_v10.0.11_{triplet}{previous_suffix}").touch()
    published = make_published_tree(workspace / "output/mono", triplet)
    archive = published / "lib" / ("monosgen-2.0.lib" if target == "windows" else "libmonosgen-2.0.a")
    calls = []

    def reject_clone(*args, **kwargs):
        raise AssertionError("source patch invalidation must retain the cloned source")

    def build(command, path, **kwargs):
        calls.append("build")
        assert path == runtime and kwargs["target_os"] == target
        assert f"{'/p:' if os.name == 'nt' else '-p:'}CMakeArgs={_buildtools.MONO_OVERRIDABLE_ALLOCATORS_CMAKE}" in command
        out = runtime / "artifacts/obj/mono" / triplet / "out/lib"
        out.mkdir(parents=True)
        write_published_runtime(out.parent, target, "patched runtime")
        rid = f"{'win' if target == 'windows' else target}-x64"
        framework = runtime / "artifacts/bin" / f"microsoft.netcore.app.runtime.{rid}" / "Release/runtimes" / rid / "lib/net10.0"
        framework.mkdir(parents=True)
        (framework / "System.Runtime.dll").write_text("framework", encoding="utf-8")
        corelib = runtime / "artifacts/bin/mono" / triplet / "IL/System.Private.CoreLib.dll"
        corelib.parent.mkdir(parents=True)
        corelib.write_text("patched corelib", encoding="utf-8")

    monkeypatch.setattr(_buildtools, "clone_git_repo", reject_clone)
    patch_names = (
        "patch_runtime_zlib_warning_level",
        "patch_runtime_browser_asm_compiler",
        "patch_runtime_browser_host_compile_options",
        "patch_runtime_browser_zlib_dispatch",
        "patch_runtime_linux_signal_actions",
        "patch_runtime_apple_sources",
        "patch_runtime_ios_sources",
        "patch_runtime_android_sources",
        "patch_runtime_android_x86_atomics",
        "patch_runtime_android_offsets_tool",
        "patch_runtime_android_shim_warnings",
        "patch_runtime_windows_embedded_debug_info",
        "patch_runtime_windows_7_stack_bounds",
        "patch_runtime_windows_suspend_retry",
        "patch_runtime_isa_is_supported_fallback",
    )
    for name in patch_names:
        monkeypatch.setattr(_buildtools, name, lambda path, name=name: calls.append(name))
    monkeypatch.setattr(_buildtools, "run_runtime_build", build)
    monkeypatch.setattr(_buildtools, "copy_interop_shim_libraries", lambda *args: calls.append("publish"))
    monkeypatch.setattr(_buildtools, "copy_browser_runtime_glue", lambda *args: None)
    resolve = _buildtools.resolve_mono_marker_suffix
    with monkeypatch.context() as old_markers:
        old_markers.setattr(_buildtools, "resolve_mono_marker_suffix", lambda _target: previous_suffix)
        _buildtools.setup_mono(target, "x64", "Release", env)
    assert calls == [] and archive.read_text() == "archive"
    _buildtools.setup_mono(target, "x64", "Release", env)
    assert archive.read_text() == "patched runtime"
    expected_patch = (["patch_runtime_browser_asm_compiler", "patch_runtime_browser_host_compile_options",
                       "patch_runtime_browser_zlib_dispatch"] if target == "browser" else
                      ["patch_runtime_linux_signal_actions"] if target == "linux" else
                      ["patch_runtime_android_sources", "patch_runtime_android_x86_atomics",
                       "patch_runtime_android_offsets_tool", "patch_runtime_android_shim_warnings",
                       "patch_runtime_isa_is_supported_fallback"] if target == "android" else
                      ["patch_runtime_windows_embedded_debug_info", "patch_runtime_windows_7_stack_bounds",
                       "patch_runtime_windows_suspend_retry", "patch_runtime_isa_is_supported_fallback"]
                      if target == "windows" else
                      ["patch_runtime_apple_sources"])
    if target in ("ios", "iossimulator"):
        expected_patch.append("patch_runtime_ios_sources")
    assert calls == ["patch_runtime_zlib_warning_level", *expected_patch, "build", "publish"]
    for phase in ("BUILT", "READY"):
        assert (workspace / f"{phase}_v10.0.11_{triplet}{resolve(target)}").is_file()
    calls.clear()
    _buildtools.setup_mono(target, "x64", "Release", env)
    assert calls == []


def test_isa_is_supported_fallback_answers_false_once(tmp_path: Path) -> None:
    # Without it an ISA class the JIT does not implement runs CoreLib's recursive IsSupported body
    intrinsics = tmp_path / "src" / "mono" / "mono" / "mini" / "intrinsics.c"
    intrinsics.parent.mkdir(parents=True)
    intrinsics.write_text("\tins = mono_emit_simd_intrinsics (cfg, cmethod, fsig, args);\n"
                          "\t/* Fallback if SIMD is disabled */\n\tif (in_corlib) {}\n", encoding="utf-8")
    _buildtools.patch_runtime_isa_is_supported_fallback(tmp_path)
    _buildtools.patch_runtime_isa_is_supported_fallback(tmp_path)
    text = intrinsics.read_text(encoding="utf-8")
    assert text.count(_buildtools.MONO_ISA_FALLBACK_PATCH_MARKER) == 1
    assert text.index("System.Runtime.Intrinsics.X86") < text.index("/* Fallback if SIMD is disabled */")
    assert "m_class_get_nested_in (isa_klass)" in text


WINDOWS_SUSPEND_SOURCE = (
    "void\nmono_threads_suspend_init (void)\n{\n}\n\n"
    "gboolean\nmono_threads_suspend_begin_async_suspend (MonoThreadInfo *info, gboolean interrupt_kernel)\n{\n"
    "\tresult = SuspendThread (handle);\n"
    "\tTHREADS_SUSPEND_DEBUG (\"SUSPEND %p -> %u\\n\", GUINT_TO_POINTER (id), result);\n"
    "\tif (result == (DWORD)-1) {\n\t}\n"
    "\tif (!GetThreadContext (handle, context)) {\n\t\tresult = ResumeThread (handle);\n\t\tg_assert (result == 1);\n\t}\n}\n"
)


def write_windows_suspend_source(root: Path, text: str) -> Path:
    source = root / "src" / "mono" / "mono" / "utils" / "mono-threads-windows.c"
    source.parent.mkdir(parents=True)
    source.write_text(text, encoding="utf-8")
    return source


def test_windows_suspend_retry_replaces_both_refusals_once(tmp_path: Path) -> None:
    # A stop-the-world that skips a running thread leaves the heap corrupt, so neither refusal may reach the skip unretried
    source = write_windows_suspend_source(tmp_path, WINDOWS_SUSPEND_SOURCE)
    _buildtools.patch_runtime_windows_suspend_retry(tmp_path)
    _buildtools.patch_runtime_windows_suspend_retry(tmp_path)
    text = source.read_text(encoding="utf-8")
    assert text.count(_buildtools.MONO_WINDOWS_SUSPEND_RETRY_PATCH_MARKER) == 1
    assert "result = SuspendThread (handle);" not in text.split("mono_threads_suspend_begin_async_suspend (")[1]
    assert "result = fo_suspend_thread_retrying (handle, id, 0);" in text
    assert "if (!fo_get_thread_context_retrying (handle, id, context)) {" in text
    assert "result = ResumeThread (handle);" not in text.split("mono_threads_suspend_begin_async_suspend (")[1]
    assert text.index("fo_thread_is_alive (HANDLE handle)") < text.index("mono_threads_suspend_begin_async_suspend (")
    assert text.count("mono_threads_suspend_init (void)") == 1


def test_windows_context_retry_upgrades_an_already_patched_clone(tmp_path: Path) -> None:
    old = WINDOWS_SUSPEND_SOURCE.replace(
        "void\nmono_threads_suspend_init",
        "/* (FOnline Patch) A thread the OS refuses to stop is retried while it lives */\nvoid\nmono_threads_suspend_init",
    ).replace("SuspendThread (handle)", "fo_suspend_thread_retrying (handle, id)").replace(
        "GetThreadContext (handle, context)", "fo_get_thread_context_retrying (handle, id, context)"
    )
    warm = write_windows_suspend_source(tmp_path / "warm", old)
    clean = write_windows_suspend_source(tmp_path / "clean", WINDOWS_SUSPEND_SOURCE)
    _buildtools.patch_runtime_windows_suspend_retry(tmp_path / "warm")
    _buildtools.patch_runtime_windows_suspend_retry(tmp_path / "clean")
    assert warm.read_bytes() == clean.read_bytes()


@pytest.mark.skipif(sys.platform != "win32" or not shutil.which("clang"), reason="Needs Windows headers and clang")
def test_windows_context_retry_allows_progress_before_resuspending(tmp_path: Path) -> None:
    source = write_windows_suspend_source(tmp_path, WINDOWS_SUSPEND_SOURCE)
    _buildtools.patch_runtime_windows_suspend_retry(tmp_path)
    helpers = source.read_text(encoding="utf-8").split("gboolean\nmono_threads_suspend_begin_async_suspend")[0]
    # The first stop cannot be inspected. Repeating the read at the same stop must never make this test pass
    probe = tmp_path / "context.c"
    probe.write_text(r"""
#include <windows.h>
#include <stdlib.h>
typedef int gboolean;
enum { NORMAL, NEEDS_PROGRESS, EXITED, CANNOT_STOP, CANNOT_READ, CANNOT_RESUME, WAIT_ERROR };
static int scenario, stops = 1, resumes, reads, yields;
static DWORD depth = 1;
static ULONGLONG ticks;
static BOOL read_context(PCONTEXT context) {
    if (depth != 1 || context->ContextFlags != CONTEXT_FULL) ExitProcess(10);
    ++reads;
    if (scenario == NORMAL || (scenario == NEEDS_PROGRESS && yields && stops == 2)) return TRUE;
    if (scenario == CANNOT_READ) context->ContextFlags = 0;
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}
static DWORD resume(void) {
    if (depth != 1) ExitProcess(11);
    if (scenario == CANNOT_RESUME) return (DWORD)-1;
    ++resumes;
    return depth--;
}
static DWORD suspend(void) {
    if (depth != 0) ExitProcess(12);
    if (scenario == EXITED || scenario == CANNOT_STOP) return (DWORD)-1;
    ++stops;
    return depth++;
}
#define GetThreadContext(h,c) read_context(c)
#define SuspendThread(h) suspend()
#define ResumeThread(h) resume()
#define WaitForSingleObject(h,t) (scenario == WAIT_ERROR ? WAIT_FAILED : (scenario == EXITED && resumes) ? WAIT_OBJECT_0 : WAIT_TIMEOUT)
#define SwitchToThread() (yields += depth == 0)
#define GetTickCount64() (ticks += 100)
#define abort() ExitProcess(ticks >= 5100 && ticks <= 5200 ? 77 : 14)
""" + helpers + r"""
int main(int argc, char **argv) {
    CONTEXT context = {0};
    context.ContextFlags = CONTEXT_FULL;
    scenario = atoi(argv[1]);
    BOOL ok = fo_get_thread_context_retrying(NULL, 1, &context);
    if (scenario == NORMAL) return !(ok && reads == 1 && !resumes && depth == 1);
    if (scenario == NEEDS_PROGRESS) return !(ok && reads == 2 && resumes == 1 && depth == 1);
    if (scenario == EXITED) return !(!ok && resumes == 1 && depth == 0);
    return 13;
}
""", encoding="utf-8")
    program = tmp_path / "context.exe"
    subprocess.run(["clang", str(probe), "-o", str(program)], cwd=tmp_path, check=True)
    for scenario, expected in enumerate((0, 0, 0, 77, 77, 77, 77)):
        result = subprocess.run([str(program), str(scenario)], capture_output=True, timeout=10)
        assert result.returncode == expected, (scenario, result.stderr)
        assert (b"corrupt the managed heap" in result.stderr) == (expected == 77)


def test_windows_suspend_retry_reports_without_heap_or_locks(tmp_path: Path) -> None:
    # A thread already stopped may hold the heap, a stdio or the loader lock, so a report that took one would hang the collection
    source = write_windows_suspend_source(tmp_path, WINDOWS_SUSPEND_SOURCE)
    _buildtools.patch_runtime_windows_suspend_retry(tmp_path)
    text = source.read_text(encoding="utf-8")
    helpers = text.split("mono_threads_suspend_begin_async_suspend (")[0]
    retrying = helpers.split("fo_thread_is_alive (HANDLE handle)")[1]
    assert "WriteFile (GetStdHandle (STD_ERROR_HANDLE)" in retrying
    assert "GetProcAddress" not in retrying
    for call in ("g_error", "g_warning", "g_strdup", "printf", "malloc", "GetThreadDescription", "LocalFree"):
        assert call not in retrying


@pytest.mark.parametrize(
    ("needle", "moved"),
    [
        ("result = SuspendThread (handle);", "result = SuspendThreadEx (handle);"),
        ("mono_threads_suspend_init (void)\n{\n}", "mono_threads_suspend_init (void)\n{\n\tinit ();\n}"),
    ],
)
def test_windows_suspend_retry_refuses_a_moved_anchor(tmp_path: Path, needle: str, moved: str) -> None:
    write_windows_suspend_source(tmp_path, WINDOWS_SUSPEND_SOURCE.replace(needle, moved))
    with pytest.raises(SystemExit, match="Mono Windows thread suspension"):
        _buildtools.patch_runtime_windows_suspend_retry(tmp_path)


WINDOWS_STACK_BOUNDS_SOURCE = (
    "void\nmono_threads_platform_get_stack_bounds (guint8 **staddr, size_t *stsize)\n{\n"
    "#if _WIN32_WINNT >= 0x0602 // Windows 8 or newer and very fast, just a few instructions, no syscall.\n"
    "\tULONG_PTR low;\n\tULONG_PTR high;\n\tGetCurrentThreadStackLimits (&low, &high);\n"
    "#else // Win7 and older (or newer, still works, but much slower).\n"
    "\tMEMORY_BASIC_INFORMATION info;\n\tVirtualQuery (&info, &info, sizeof (info));\n"
    "#endif\n}\n"
)


def test_windows_stack_bounds_never_import_get_current_thread_stack_limits(tmp_path: Path) -> None:
    # The runtime is linked statically, so a Windows 8 import there makes Windows 7 refuse the whole executable
    source = write_windows_suspend_source(tmp_path, WINDOWS_STACK_BOUNDS_SOURCE)
    _buildtools.patch_runtime_windows_7_stack_bounds(tmp_path)
    _buildtools.patch_runtime_windows_7_stack_bounds(tmp_path)
    text = source.read_text(encoding="utf-8")
    assert text.count(_buildtools.MONO_WINDOWS_7_STACK_BOUNDS_PATCH_MARKER) == 1
    assert "_WIN32_WINNT >= 0x0602" not in text
    assert text.index("#if 0") < text.index("GetCurrentThreadStackLimits (&low, &high);") < text.index("#else") < text.index("VirtualQuery (")


def test_windows_stack_bounds_refuse_a_moved_anchor(tmp_path: Path) -> None:
    moved = WINDOWS_STACK_BOUNDS_SOURCE.replace("#if _WIN32_WINNT >= 0x0602", "#if _WIN32_WINNT >= 0x0A00")
    source = write_windows_suspend_source(tmp_path, moved)
    with pytest.raises(SystemExit, match="Mono Windows stack bounds"):
        _buildtools.patch_runtime_windows_7_stack_bounds(tmp_path)
    assert source.read_text(encoding="utf-8") == moved


def test_local_tasks_mark_is_discarded_for_every_configuration(tmp_path: Path) -> None:
    # A mark left by a build for another target keeps the target's own task projects out of the set
    tasks = tmp_path / "artifacts" / "obj" / "tasks"
    for config in ("Debug", "Release"):
        (tasks / config).mkdir(parents=True)
        (tasks / config / "build-semaphore.txt").write_text("done", encoding="utf-8")
    (tasks / "Release" / "keep.txt").write_text("other", encoding="utf-8")
    _buildtools.discard_runtime_local_tasks_semaphore(tmp_path)
    _buildtools.discard_runtime_local_tasks_semaphore(tmp_path)
    assert not list(tasks.glob("*/build-semaphore.txt"))
    assert (tasks / "Release" / "keep.txt").is_file()


def test_isa_is_supported_fallback_refuses_a_moved_anchor(tmp_path: Path) -> None:
    intrinsics = tmp_path / "src" / "mono" / "mono" / "mini" / "intrinsics.c"
    intrinsics.parent.mkdir(parents=True)
    intrinsics.write_text("\t/* moved */\n", encoding="utf-8")
    with pytest.raises(SystemExit):
        _buildtools.patch_runtime_isa_is_supported_fallback(tmp_path)
    assert intrinsics.read_text(encoding="utf-8") == "\t/* moved */\n"


def test_mono_whole_program_optimization_is_dropped(tmp_path: Path) -> None:
    # A published archive carrying MSVC whole-program IL is linkable by exactly one linker build:
    # link.exe rejects IL from another toolset and lld-link cannot read it at all
    cmake_lists = tmp_path / "src" / "mono" / "CMakeLists.txt"
    cmake_lists.parent.mkdir(parents=True)
    cmake_lists.write_text(
        "  if(CMAKE_BUILD_TYPE STREQUAL \"Release\")\n"
        "    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/GL>) # whole program optimization\n"
        "    add_link_options(/LTCG)    # link-time code generation\n"
        "  endif()\n",
        encoding="utf-8",
    )

    _buildtools.patch_runtime_sources(tmp_path)
    patched = cmake_lists.read_text(encoding="utf-8")

    assert "/GL>" not in patched
    assert "/LTCG" not in patched
    assert _buildtools.PATCH_MARKER in patched

    # Re-running over an already patched tree must not abort the build on the missing anchor
    _buildtools.patch_runtime_sources(tmp_path)
    assert cmake_lists.read_text(encoding="utf-8") == patched


def test_mono_patch_fails_loudly_when_the_anchor_moves(tmp_path: Path) -> None:
    cmake_lists = tmp_path / "src" / "mono" / "CMakeLists.txt"
    cmake_lists.parent.mkdir(parents=True)
    cmake_lists.write_text("  add_link_options(/LTCG)    # link-time code generation\n", encoding="utf-8")

    with pytest.raises(SystemExit):
        _buildtools.patch_runtime_sources(tmp_path)


def test_browser_mono_inherits_the_identified_c_compiler_for_asm(tmp_path: Path) -> None:
    cmake_lists = tmp_path / "src/mono/mono/utils/CMakeLists.txt"
    cmake_lists.parent.mkdir(parents=True)
    cmake_lists.write_text(
        "elseif(HOST_WASM)\n"
        '    set (CMAKE_ASM_COMPILER_VERSION "${CMAKE_C_COMPILER_VERSION}")\n'
        '    set (CMAKE_ASM_COMPILER_TARGET "${CMAKE_C_COMPILER_TARGET}")\n'
        "    enable_language(ASM)\n"
        "endif()\n",
        encoding="utf-8",
    )

    _buildtools.patch_runtime_browser_asm_compiler(tmp_path)
    patched = cmake_lists.read_text(encoding="utf-8")

    assert 'set (CMAKE_ASM_COMPILER_ID "${CMAKE_C_COMPILER_ID}")' in patched
    assert "(FOnline Patch) Generic ASM uses the already identified Emscripten C compiler" in patched
    assert patched.index("CMAKE_ASM_COMPILER_ID") < patched.index("enable_language(ASM)")

    _buildtools.patch_runtime_browser_asm_compiler(tmp_path)
    assert cmake_lists.read_text(encoding="utf-8") == patched


def test_browser_mono_uses_host_appropriate_compile_options(tmp_path: Path) -> None:
    cmake_lists = tmp_path / "src/mono/CMakeLists.txt"
    cmake_lists.parent.mkdir(parents=True)
    cmake_lists.write_text(
        'elseif(TARGET_SYSTEM_NAME STREQUAL "emscripten")\n'
        '  set(TARGET_BROWSER 1)\n'
        '  if (CMAKE_BUILD_TYPE STREQUAL "Release")\n'
        '    add_compile_options(-Os)\n'
        '  endif()\n'
        'elseif(TARGET_SYSTEM_NAME STREQUAL "wasi")\n'
        '  if (HOST_BROWSER)\n'
        '    set(llvm_cxxflags "-I${LLVM_PREFIX}/include ${MONO_cxx_include} ${MONO_cxx_std_version} ${MONO_stdlib} -fno-rtti -D__STDC_CONSTANT_MACROS -D__STD_FORMAT_MACROS -D__STDC_LIMIT_MACROS")\n'
        '  else()\n'
        '    set(llvm_cxxflags "-I${LLVM_PREFIX}/include ${MONO_cxx_include} ${MONO_cxx_std_version} ${MONO_stdlib} -fno-exceptions -fno-rtti -D__STDC_CONSTANT_MACROS -D__STD_FORMAT_MACROS -D__STDC_LIMIT_MACROS")\n'
        '  endif()\n', encoding="utf-8")

    _buildtools.patch_runtime_browser_host_compile_options(tmp_path)
    patched = cmake_lists.read_text(encoding="utf-8")
    assert '$<$<COMPILE_LANGUAGE:C,CXX>:-Os>' in patched
    windows = patched.split('  elseif(HOST_WIN32)\n', 1)[1].split('  else()\n', 1)[0]
    assert '-fno-exceptions' not in windows and '-fno-rtti' not in windows
    assert '-fno-exceptions -fno-rtti' in patched.split('  else()\n', 1)[1]
    _buildtools.patch_runtime_browser_host_compile_options(tmp_path)
    assert cmake_lists.read_text(encoding="utf-8") == patched


def test_browser_mono_host_patch_does_not_write_if_anchor_is_missing(tmp_path: Path) -> None:
    cmake_lists = tmp_path / "src/mono/CMakeLists.txt"
    cmake_lists.parent.mkdir(parents=True)
    original = ('elseif(TARGET_SYSTEM_NAME STREQUAL "emscripten")\n'
                '  set(TARGET_BROWSER 1)\n'
                '  if (CMAKE_BUILD_TYPE STREQUAL "Release")\n'
                '    add_compile_options(-Os)\n'
                '  endif()\n')
    cmake_lists.write_text(original, encoding="utf-8")

    with pytest.raises(SystemExit, match="unique anchors not found"):
        _buildtools.patch_runtime_browser_host_compile_options(tmp_path)

    assert cmake_lists.read_text(encoding="utf-8") == original


def test_browser_mono_host_patch_rejects_incomplete_previous_patch(tmp_path: Path) -> None:
    cmake_lists = tmp_path / "src/mono/CMakeLists.txt"
    cmake_lists.parent.mkdir(parents=True)
    original = '# (FOnline Patch) Keep browser target options compatible with the host compiler\n'
    cmake_lists.write_text(original, encoding="utf-8")

    with pytest.raises(SystemExit, match="patched anchors not found"):
        _buildtools.patch_runtime_browser_host_compile_options(tmp_path)

    assert cmake_lists.read_text(encoding="utf-8") == original


@pytest.mark.parametrize("anchor_count", [0, 2])
def test_browser_mono_asm_patch_requires_a_unique_anchor(tmp_path: Path, anchor_count: int) -> None:
    cmake_lists = tmp_path / "src/mono/mono/utils/CMakeLists.txt"
    cmake_lists.parent.mkdir(parents=True)
    anchor = 'elseif(HOST_WASM)\n    set (CMAKE_ASM_COMPILER_VERSION "${CMAKE_C_COMPILER_VERSION}")\n'
    original = anchor * anchor_count
    cmake_lists.write_text(original, encoding="utf-8")

    with pytest.raises(SystemExit, match="unique anchor not found"):
        _buildtools.patch_runtime_browser_asm_compiler(tmp_path)

    assert cmake_lists.read_text(encoding="utf-8") == original


def test_mono_linux_signal_actions_are_initialized_for_msan(tmp_path: Path) -> None:
    source = tmp_path / "src/mono/mono/mini/mini-posix.c"
    source.parent.mkdir(parents=True)
    source.write_text(
        "static GHashTable *mono_saved_signal_handlers = NULL;\n"
        "struct sigaction *handler_to_save = (struct sigaction *)g_malloc (sizeof (struct sigaction));\n"
        "\tstruct sigaction previous_sa;\n\n#ifdef MONO_ARCH_USE_SIGACTION\n"
        "\tstruct sigaction *saved_action = get_saved_signal_handler (signo);\n\n\tif (!saved_action) {\n",
        encoding="utf-8",
    )

    _buildtools.patch_runtime_linux_signal_actions(tmp_path)
    patched = source.read_text(encoding="utf-8")

    assert _buildtools.MONO_LINUX_SIGNAL_ACTION_PATCH_MARKER in patched
    assert "memset (action, 0, sizeof (*action));" in patched
    assert "__msan_unpoison (action, sizeof (*action));" in patched
    assert patched.count("initialize_signal_action (") == 4

    _buildtools.patch_runtime_linux_signal_actions(tmp_path)
    assert source.read_text(encoding="utf-8") == patched


def test_mono_linux_signal_patch_fails_loudly_when_an_anchor_moves(tmp_path: Path) -> None:
    source = tmp_path / "src/mono/mono/mini/mini-posix.c"
    source.parent.mkdir(parents=True)
    source.write_text("static GHashTable *mono_saved_signal_handlers = NULL;\n", encoding="utf-8")

    with pytest.raises(SystemExit, match="unique anchor not found"):
        _buildtools.patch_runtime_linux_signal_actions(tmp_path)


@pytest.mark.skipif(shutil.which("cmake") is None or shutil.which("ninja") is None, reason="CMake and Ninja are required")
@pytest.mark.parametrize("msvc", [False, True])
def test_mono_zlib_keeps_its_own_warning_level_without_changing_siblings(tmp_path: Path, msvc: bool) -> None:
    external = tmp_path / "src" / "native" / "external"
    zlib = external / "zlib-ng"
    zlib.mkdir(parents=True)
    (zlib / "zlib.c").write_text("int zlib_probe;\n", encoding="utf-8")
    (zlib / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.22)\n"
        "if(MSVC)\n  add_compile_options(/W3 /w34242 /WX)\nendif()\n"
        "add_library(zlib STATIC zlib.c)\n",
        encoding="utf-8",
    )
    wrapper = external / "zlib-ng.cmake"
    wrapper.write_text(
        "include(FetchContent)\n"
        'FetchContent_Declare(fetchzlibng SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/zlib-ng")\n'
        "FetchContent_MakeAvailable(fetchzlibng)\n",
        encoding="utf-8",
    )
    (tmp_path / "mono.c").write_text("int mono_probe;\n", encoding="utf-8")
    (tmp_path / "sibling.c").write_text("int sibling_probe;\n", encoding="utf-8")
    (tmp_path / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.22)\nproject(WarningLevels LANGUAGES C)\n"
        'set(CMAKE_C_FLAGS "")\n'
        f"set(MSVC {'ON' if msvc else 'OFF'})\n"
        "if(MSVC)\n  add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/W4> /WX)\nendif()\n"
        "add_library(mono STATIC mono.c)\n"
        'include("src/native/external/zlib-ng.cmake")\n'
        "add_library(sibling STATIC sibling.c)\n",
        encoding="utf-8",
    )
    def configure(name: str) -> dict[str, list[str]]:
        build = tmp_path / name
        result = subprocess.run(
            ["cmake", "-S", str(tmp_path), "-B", str(build), "-G", "Ninja", "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"],
            capture_output=True, text=True, check=True,
        )
        assert "warning" not in result.stderr.lower(), result.stderr
        return {Path(entry["file"]).name: entry["command"].split() for entry in json.loads((build / "compile_commands.json").read_text())}

    original_commands = configure("original-build")
    assert original_commands["zlib.c"].count("/W4") == int(msvc)
    assert original_commands["zlib.c"].count("/W3") == int(msvc)

    _buildtools.patch_runtime_zlib_warning_level(tmp_path)
    patched = wrapper.read_text(encoding="utf-8")
    _buildtools.patch_runtime_zlib_warning_level(tmp_path)
    assert wrapper.read_text(encoding="utf-8") == patched

    commands = configure("patched-build")
    assert "/W4" not in commands["zlib.c"]
    assert commands["zlib.c"].count("/W3") == int(msvc)
    assert commands["zlib.c"].count("/w34242") == int(msvc)
    for source in ("mono.c", "sibling.c"):
        assert commands[source].count("/W4") == int(msvc)
        assert "/W3" not in commands[source]
    for command in commands.values():
        assert command.count("/WX") == int(msvc)


@pytest.mark.parametrize("anchor_count", [0, 2])
def test_zlib_warning_patch_requires_a_unique_anchor(tmp_path: Path, anchor_count: int) -> None:
    wrapper = tmp_path / "src" / "native" / "external" / "zlib-ng.cmake"
    wrapper.parent.mkdir(parents=True)
    original = "FetchContent_MakeAvailable(fetchzlibng)\n" * anchor_count
    wrapper.write_text(original, encoding="utf-8")
    with pytest.raises(SystemExit, match="unique anchor not found"):
        _buildtools.patch_runtime_zlib_warning_level(tmp_path)
    assert wrapper.read_text(encoding="utf-8") == original


WINDOWS_CONFIGURE_COMPILER = (
    "if (MSVC)\n"
    "  add_compile_options($<$<COMPILE_LANGUAGE:C,CXX,ASM_MASM>:/Zi>) # enable debugging information\n"
    "endif (MSVC)\n"
)
WINDOWS_MONO_CMAKE_LISTS = (
    "cmake_minimum_required(VERSION 3.20)\nproject(mono C)\n"
    'set(CMAKE_C_FLAGS "")\nset(CMAKE_C_FLAGS_DEBUG "/Zi /Ob0 /Od /RTC1")\nset(MSVC ON)\n'
    "if(MSVC)\n"
    '  if(CMAKE_BUILD_TYPE STREQUAL "Release")\n'
    "    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/Zi>) # enable debugging information\n"
    "  endif()\n"
    "endif()\n"
    "add_library(mono STATIC mono.c)\n"
)


def write_windows_runtime_debug_info_fixture(root: Path) -> None:
    native = root / "eng" / "native"
    native.mkdir(parents=True)
    (native / "configurecompiler.cmake").write_text(WINDOWS_CONFIGURE_COMPILER, encoding="utf-8")
    mono = root / "src" / "mono"
    mono.mkdir(parents=True)
    (mono / "CMakeLists.txt").write_text(WINDOWS_MONO_CMAKE_LISTS, encoding="utf-8")
    (mono / "mono.c").write_text("int mono_probe;\n", encoding="utf-8")
    libs = root / "src" / "native" / "libs"
    libs.mkdir(parents=True)
    (libs / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.20)\nproject(LibsNative C)\n"
        'set(CMAKE_C_FLAGS "")\nset(CMAKE_C_FLAGS_DEBUG "/Zi /Ob0 /Od /RTC1")\nset(MSVC ON)\n'
        'include("${CMAKE_CURRENT_LIST_DIR}/../../../eng/native/configurecompiler.cmake")\n'
        "add_library(native STATIC native.c)\n",
        encoding="utf-8",
    )
    (libs / "native.c").write_text("int native_probe;\n", encoding="utf-8")
    (root / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.20)\nproject(RuntimeDebugInfo C)\n"
        "add_subdirectory(src/mono)\nadd_subdirectory(src/native/libs)\n",
        encoding="utf-8",
    )


def runtime_debug_info_sources(root: Path) -> dict[Path, str]:
    paths = (root / "eng/native/configurecompiler.cmake", root / "src/mono/CMakeLists.txt")
    return {path: path.read_text(encoding="utf-8") for path in paths}


@pytest.mark.skipif(shutil.which("cmake") is None or shutil.which("ninja") is None, reason="CMake and Ninja are required")
def test_windows_runtime_objects_embed_their_debug_info_in_every_configuration(tmp_path: Path) -> None:
    # A /Zi object keeps its debug info in a compiler PDB the published archive does not carry, so each
    # consumer link reports LNK4099 for it; /Z7 is the format that survives the archive
    write_windows_runtime_debug_info_fixture(tmp_path)

    def debug_info_flags(name: str, config: str) -> dict[str, list[str]]:
        build = tmp_path / f"{name}-{config}"
        result = subprocess.run(
            ["cmake", "-S", str(tmp_path), "-B", str(build), "-G", "Ninja", f"-DCMAKE_BUILD_TYPE={config}", "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"],
            capture_output=True, text=True, check=True,
        )
        assert "warning" not in result.stderr.lower(), result.stderr
        commands = json.loads((build / "compile_commands.json").read_text())
        return {Path(entry["file"]).name: [flag for flag in entry["command"].split() if flag in ("/Zi", "/Z7")] for entry in commands}

    for config in ("Debug", "Release"):
        for source, flags in debug_info_flags("original", config).items():
            assert "/Zi" in flags, (source, config, flags)

    _buildtools.patch_runtime_windows_embedded_debug_info(tmp_path)
    patched = runtime_debug_info_sources(tmp_path)
    _buildtools.patch_runtime_windows_embedded_debug_info(tmp_path)
    assert runtime_debug_info_sources(tmp_path) == patched
    assert "$<$<COMPILE_LANGUAGE:ASM_MASM>:/Zi>" in patched[tmp_path / "eng/native/configurecompiler.cmake"]

    for config in ("Debug", "Release"):
        flags = debug_info_flags("patched", config)
        assert set(flags) == {"mono.c", "native.c"}
        for source, source_flags in flags.items():
            assert source_flags and set(source_flags) == {"/Z7"}, (source, config, source_flags)


@pytest.mark.parametrize("moved", ["configurecompiler", "mono-release", "mono-debug"])
def test_windows_debug_info_patch_requires_every_anchor_before_writing(tmp_path: Path, moved: str) -> None:
    write_windows_runtime_debug_info_fixture(tmp_path)
    configure_compiler = tmp_path / "eng/native/configurecompiler.cmake"
    mono = tmp_path / "src/mono/CMakeLists.txt"

    if moved == "configurecompiler":
        configure_compiler.write_text(WINDOWS_CONFIGURE_COMPILER.replace("C,CXX,ASM_MASM", "C,CXX"), encoding="utf-8")
    elif moved == "mono-release":
        mono.write_text(WINDOWS_MONO_CMAKE_LISTS.replace(":/Zi>", ":/Z7>"), encoding="utf-8")
    else:
        mono.write_text(WINDOWS_MONO_CMAKE_LISTS.replace('if(CMAKE_BUILD_TYPE STREQUAL "Release")', 'if(CMAKE_BUILD_TYPE MATCHES "Release")'), encoding="utf-8")

    originals = runtime_debug_info_sources(tmp_path)
    with pytest.raises(SystemExit, match="unique anchor not found"):
        _buildtools.patch_runtime_windows_embedded_debug_info(tmp_path)
    assert runtime_debug_info_sources(tmp_path) == originals


def test_runtime_rebuild_patches_an_existing_clone_before_compilation(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    env = setup_mono_env(tmp_path, "")
    runtime = Path(env["FO_WORKSPACE"]) / "runtime"
    wrapper = runtime / "src" / "native" / "external" / "zlib-ng.cmake"
    wrapper.parent.mkdir(parents=True)
    wrapper.write_text("FetchContent_MakeAvailable(fetchzlibng)\n", encoding="utf-8")
    calls = []

    def run_build_only(marker: Path, label: str, action: object) -> None:
        if label == "Build runtime":
            action()

    def check_patched_before_build(args: list[str], runtime_root: Path, *, target_os: str) -> None:
        assert runtime_root == runtime
        assert target_os == "linux"
        assert "list(REMOVE_ITEM fo_zlib_compile_options" in wrapper.read_text(encoding="utf-8")
        assert f"{'/p:' if os.name == 'nt' else '-p:'}CMakeArgs={_buildtools.MONO_OVERRIDABLE_ALLOCATORS_CMAKE}" in args
        calls.append(args)

    monkeypatch.setattr(_buildtools, "run_marker_step", run_build_only)
    monkeypatch.setattr(_buildtools, "run_runtime_build", check_patched_before_build)
    monkeypatch.setattr(_buildtools, "patch_runtime_linux_signal_actions", lambda path: None)
    _buildtools.build_mono("linux", "x64", "Release", env)
    assert len(calls) == 1


def test_runtime_revision_uses_a_distinct_ready_marker(tmp_path: Path) -> None:
    tree = make_published_tree(tmp_path / "prebuilt", "windows.x64.Release")
    env = setup_mono_env(tmp_path, tree)
    _buildtools.setup_mono("windows", "x64", "Release", env)
    env["FO_DOTNET_RUNTIME"] = "v10.0.12"
    _buildtools.setup_mono("windows", "x64", "Release", env)
    suffix = _buildtools.MONO_WINDOWS_SOURCE_MARKER_SUFFIX
    workspace = tmp_path / "workspace"

    # The published tree now holds the second revision; a marker of the first one left behind would make
    # a later build of it report the runtime ready and link the other revision
    assert [path.name for path in workspace.glob("READY_*")] == [f"READY_v10.0.12_windows.x64.Release{suffix}"]

    write_published_runtime(tree, "windows", "first revision again")
    env["FO_DOTNET_RUNTIME"] = "v10.0.11"
    _buildtools.setup_mono("windows", "x64", "Release", env)
    assert [path.name for path in workspace.glob("READY_*")] == [f"READY_v10.0.11_windows.x64.Release{suffix}"]
    assert (workspace / "output" / "mono" / "windows.x64.Release" / "lib" / "netcoreapp" / "System.Runtime.dll").read_text(encoding="utf-8") == "first revision again"


@pytest.mark.parametrize("runtime, other", [("v10.0.11", "v10.0.1"), ("v10.0.1", "v10.0.11")])
def test_setup_drops_markers_of_other_runtime_versions(tmp_path: Path, monkeypatch: pytest.MonkeyPatch, runtime: str, other: str) -> None:
    tree = make_published_tree(tmp_path / "prebuilt", "windows.x64.Release")
    env = setup_mono_env(tmp_path, tree)
    env["FO_DOTNET_RUNTIME"] = runtime
    _buildtools.setup_mono("windows", "x64", "Release", env)
    workspace = tmp_path / "workspace"
    suffix = _buildtools.MONO_WINDOWS_SOURCE_MARKER_SUFFIX
    for name in (f"CLONED_{other}", f"BUILT_{other}_windows.x64.Release{suffix}", f"READY_{other}_windows.x64.Release{suffix}"):
        (workspace / name).write_text("", encoding="utf-8")

    (workspace / f"CLONED_{runtime}").write_text("", encoding="utf-8")
    (workspace / "READY_notes.txt").write_text("keep", encoding="utf-8")

    def refuse_build(*args: object, **kwargs: object) -> None:
        raise AssertionError("a ready runtime must not be rebuilt")

    monkeypatch.setattr(_buildtools, "build_mono", refuse_build)
    _buildtools.setup_mono("windows", "x64", "Release", env)

    expected = sorted(("output", "READY_notes.txt", f"CLONED_{runtime}", f"READY_{runtime}_windows.x64.Release{suffix}"))
    assert sorted(path.name for path in workspace.iterdir()) == expected


def test_setup_drops_markers_of_a_retired_source_patch_set(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    tree = make_published_tree(tmp_path / "prebuilt", "windows.x64.Release")
    env = setup_mono_env(tmp_path, tree)
    _buildtools.setup_mono("windows", "x64", "Release", env)
    workspace = tmp_path / "workspace"
    # A marker written before a source patch changed names a runtime the next rebuild of that patch set replaces
    retired = workspace / f"READY_v10.0.11_windows.x64.Release{_buildtools.MONO_SUBSET_MARKER_SUFFIX}_embedded_debug_info"
    retired.write_text("", encoding="utf-8")
    other_target = workspace / f"READY_v10.0.11_linux.x64.Release{_buildtools.MONO_LINUX_SOURCE_MARKER_SUFFIX}"
    other_target.write_text("", encoding="utf-8")

    def refuse_build(*args: object, **kwargs: object) -> None:
        raise AssertionError("a ready runtime must not be rebuilt")

    monkeypatch.setattr(_buildtools, "build_mono", refuse_build)
    _buildtools.setup_mono("windows", "x64", "Release", env)

    names = sorted(path.name for path in workspace.glob("READY_*"))
    assert names == sorted((other_target.name, f"READY_v10.0.11_windows.x64.Release{_buildtools.MONO_WINDOWS_SOURCE_MARKER_SUFFIX}"))


@pytest.mark.parametrize("missing", [None, "corelib", "class_libraries"])
@pytest.mark.parametrize("target,rid", [("linux", "linux-x64"), ("browser", "browser-wasm"), ("android", "android-arm64")])
def test_publish_takes_target_class_libraries_and_replaces_old_files_only_after_input_validation(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, missing: str | None, target: str, rid: str,
) -> None:
    env = setup_mono_env(tmp_path, "")
    workspace = Path(env["FO_WORKSPACE"])
    runtime = workspace / "runtime"
    arch = rid.split("-", 1)[1]
    triplet = f"{target}.{arch}.Release"
    output = workspace / "output" / "mono" / triplet
    output.mkdir(parents=True)
    (output / "removed-library.so").write_text("stale", encoding="utf-8")
    inputs = runtime / "artifacts" / "obj" / "mono" / triplet / "out"
    inputs.mkdir(parents=True)
    (inputs / "current-library.so").write_text("current", encoding="utf-8")
    write_published_runtime(inputs, target)
    # The SDK dotnet/runtime builds itself with carries a host-OS shared framework that must never be published
    sdk_framework = runtime / ".dotnet" / "shared" / "Microsoft.NETCore.App" / "10.0.9"
    sdk_framework.mkdir(parents=True)
    (sdk_framework / "System.Runtime.dll").write_text("host sdk", encoding="utf-8")
    (sdk_framework / "System.Net.Http.dll").write_text("host sdk", encoding="utf-8")
    if missing != "class_libraries":
        pack = runtime / "artifacts" / "bin" / f"microsoft.netcore.app.runtime.{rid}" / "Release" / "runtimes" / rid / "lib" / "net10.0"
        pack.mkdir(parents=True)
        (pack / "System.Runtime.dll").write_text("target", encoding="utf-8")
    corelib = runtime / "artifacts" / "bin" / "mono" / triplet / "IL" / "System.Private.CoreLib.dll"
    if missing != "corelib":
        corelib.parent.mkdir(parents=True)
        corelib.write_text("mono corelib", encoding="utf-8")

    def run_publish_only(marker: Path, label: str, action: object) -> None:
        if label.startswith("Publish runtime"):
            action()

    monkeypatch.setattr(_buildtools, "run_marker_step", run_publish_only)
    monkeypatch.setattr(_buildtools, "copy_interop_shim_libraries", lambda *args: None)
    monkeypatch.setattr(_buildtools, "copy_browser_runtime_glue", lambda *args: None)
    if missing is not None:
        match = "System.Private.CoreLib not found" if missing == "corelib" else f"{rid} runtime pack"
        with pytest.raises(SystemExit, match=match):
            _buildtools.setup_mono(target, arch, "Release", env)
        assert (output / "removed-library.so").is_file()
    else:
        _buildtools.setup_mono(target, arch, "Release", env)
        netcoreapp = output / "lib" / "netcoreapp"
        assert not (output / "removed-library.so").exists()
        assert (output / "current-library.so").is_file()
        assert sorted(path.name for path in netcoreapp.iterdir()) == ["System.Private.CoreLib.dll", "System.Runtime.dll"]
        assert (netcoreapp / "System.Runtime.dll").read_text() == "target"
        assert (netcoreapp / "System.Private.CoreLib.dll").read_text() == "mono corelib"
