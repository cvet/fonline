from __future__ import annotations

import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

import pytest


BUILDTOOLS_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BUILDTOOLS_DIR))
import buildtools  # noqa: E402

NATIVE_LIBS = "src/native/libs/CMakeLists.txt"
ANCHOR = (
    "        check_c_compiler_flag(-Wpre-c11-compat COMPILER_SUPPORTS_W_PRE_C11_COMPAT)\n"
    "        if (COMPILER_SUPPORTS_W_PRE_C11_COMPAT)\n"
    "            add_compile_options(-Wno-pre-c11-compat)\n"
    "        endif()\n"
)
MARKER = "        # (FOnline Patch) Newer Clang reports C++-compatibility advice for these C shims\n"
ADVICE = ("implicit-void-ptr-cast", "implicit-int-enum-cast", "jump-bypasses-init")
PROBE = """enum Color { RED, GREEN };
static int numbers[4];
int paint(int raw)
{
    enum Color color = raw;
    void *storage = numbers;
    int *values = storage;
    if (raw) goto done;
    int late = 1;
    raw += late;
done:
    return raw + color + *values;
}
"""


@pytest.fixture
def runtime(tmp_path: Path) -> Path:
    path = tmp_path / NATIVE_LIBS
    path.parent.mkdir(parents=True)
    path.write_text(
        "cmake_minimum_required(VERSION 3.14)\n"
        "include(CheckCCompilerFlag)\n"
        "project(NativeLibs C)\n"
        "if (CMAKE_C_COMPILER_ID MATCHES \"Clang\")\n"
        "    add_compile_options(-Weverything)\n"
        "    add_compile_options(-Wno-c11-extensions)\n"
        "\n" + ANCHOR + "endif ()\n"
        "\n"
        "add_subdirectory(System.Native)\n",
        encoding="utf-8",
    )
    return tmp_path


def exemptions_of(runtime: Path) -> list[str]:
    return re.findall(r"add_compile_options\((-Wno-[\w-]+)\)", (runtime / NATIVE_LIBS).read_text(encoding="utf-8"))


def test_android_shims_exempt_the_newer_clang_advice_through_checked_options(runtime: Path) -> None:
    before = (runtime / NATIVE_LIBS).read_text(encoding="utf-8")
    upstream_exemptions = ["-Wno-c11-extensions", "-Wno-pre-c11-compat"]
    assert exemptions_of(runtime) == upstream_exemptions

    buildtools.patch_runtime_android_shim_warnings(runtime)
    patched = (runtime / NATIVE_LIBS).read_bytes()
    buildtools.patch_runtime_android_shim_warnings(runtime)

    source = (runtime / NATIVE_LIBS).read_text(encoding="utf-8")
    assert (runtime / NATIVE_LIBS).read_bytes() == patched
    assert exemptions_of(runtime) == [*upstream_exemptions, *("-Wno-" + advice for advice in ADVICE)]
    assert source.count(MARKER) == 1

    # Only the block after the upstream exemptions changes, with one checked exemption per kind of advice
    head, tail = before.split(ANCHOR)
    start, end = source.index(ANCHOR) + len(ANCHOR), source.index(tail)
    assert source[:start] == head + ANCHOR
    block = source[start:end]
    checks = re.findall(r"check_c_compiler_flag\((-Wno-[\w-]+) (COMPILER_SUPPORTS_WNO_[A-Z_]+)\)\n\s*if \((COMPILER_SUPPORTS_WNO_[A-Z_]+)\)\n\s*add_compile_options\((-Wno-[\w-]+)\)\n\s*endif\(\)\n", block)
    variables = ("COMPILER_SUPPORTS_WNO_IMPLICIT_VOID_PTR_CAST", "COMPILER_SUPPORTS_WNO_IMPLICIT_INT_ENUM_CAST", "COMPILER_SUPPORTS_WNO_JUMP_BYPASSES_INIT")
    assert checks == [("-Wno-" + advice, variable, variable, "-Wno-" + advice) for advice, variable in zip(ADVICE, variables)]
    assert block.count("endif()") == len(ADVICE)


@pytest.mark.parametrize("contents", ["project(NativeLibs C)\n", ANCHOR * 2])
def test_android_shim_warning_patch_rejects_changed_or_ambiguous_source(runtime: Path, contents: str) -> None:
    source = runtime / NATIVE_LIBS
    source.write_text(contents)

    with pytest.raises(SystemExit, match="unique anchor not found"):
        buildtools.patch_runtime_android_shim_warnings(runtime)

    assert source.read_text(encoding="utf-8") == contents


def prepared_ndk() -> tuple[Path, Path] | None:
    # The workspace part that prepare-workspace android-ndk extracts under the embedding project, or an explicit root
    for root in (os.environ.get("FO_ANDROID_NDK_ROOT"), BUILDTOOLS_DIR.parents[1] / "Workspace/android-ndk"):
        if not root:
            continue

        prebuilt = Path(root) / "toolchains/llvm/prebuilt/linux-x86_64"
        if (prebuilt / "bin/clang").is_file() and (prebuilt / "sysroot/usr/include/stdio.h").is_file():
            return prebuilt / "bin/clang", prebuilt / "sysroot"

    return None


@pytest.mark.skipif(prepared_ndk() is None, reason="A prepared Android NDK is required")
def test_exempted_advice_is_what_the_prepared_ndk_clang_reports(runtime: Path) -> None:
    compiler, sysroot = prepared_ndk()
    probe = runtime / "probe.c"
    probe.write_text(PROBE, encoding="utf-8")
    command = [str(compiler), "--target=aarch64-linux-android21", f"--sysroot={sysroot}", "-fsyntax-only", str(probe)]

    reported = subprocess.run([*command, *("-W" + advice for advice in ADVICE)], capture_output=True, text=True)
    kinds = sorted(set(re.findall(r"\[(-W[\w-]+)\]", reported.stderr)))
    assert reported.returncode == 0 and kinds == sorted("-W" + advice for advice in ADVICE), reported.stderr[-800:]

    buildtools.patch_runtime_android_shim_warnings(runtime)
    exempted = subprocess.run([*command, *exemptions_of(runtime)], capture_output=True, text=True)
    assert exempted.returncode == 0 and not exempted.stderr, exempted.stderr[-800:]


@pytest.mark.skipif(prepared_ndk() is None or not (shutil.which("cmake") and shutil.which("ninja")), reason="A prepared Android NDK, CMake and Ninja are required")
def test_checked_exemptions_are_supported_by_the_prepared_ndk_compiler(runtime: Path) -> None:
    compiler, sysroot = prepared_ndk()
    names = ("COMPILER_SUPPORTS_WNO_IMPLICIT_VOID_PTR_CAST", "COMPILER_SUPPORTS_WNO_IMPLICIT_INT_ENUM_CAST", "COMPILER_SUPPORTS_WNO_JUMP_BYPASSES_INIT")

    buildtools.patch_runtime_android_shim_warnings(runtime)

    source = (runtime / NATIVE_LIBS).read_text(encoding="utf-8")
    block = source[source.index(MARKER):source.rindex("endif ()\n\nadd_subdirectory")]
    project = runtime / "check"
    project.mkdir()
    (project / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.20)\n"
        "include(CheckCCompilerFlag)\n"
        "project(WarningChecks C)\n"
        "add_executable(probe main.c)\n" + block + "".join(f'message(STATUS "{name}=${{{name}}}")\n' for name in names),
        encoding="utf-8",
    )
    (project / "main.c").write_text("int main(void)\n{\n    return 0;\n}\n", encoding="utf-8")
    # The NDK compiler with its own sysroot and target, as the runtime's Android build configures it
    result = subprocess.run(
        ["cmake", "-S", str(project), "-B", str(project / "build"), "-G", "Ninja", "-DCMAKE_SYSTEM_NAME=Generic", f"-DCMAKE_C_COMPILER={compiler}", f"-DCMAKE_SYSROOT={sysroot}", "-DCMAKE_C_FLAGS=--target=aarch64-linux-android21", "-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY"],
        capture_output=True, text=True,
    )
    assert result.returncode == 0, result.stdout[-1500:] + result.stderr[-1500:]
    for name in names:
        assert f"-- {name}=1" in result.stdout, result.stdout[-1500:] + result.stderr[-1500:]
