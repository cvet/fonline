from __future__ import annotations

import os
from pathlib import Path
import re
import subprocess
import sys

import pytest


BUILDTOOLS_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BUILDTOOLS_DIR))
import buildtools  # noqa: E402

OFFSETS_TOOL = "src/mono/mono/offsets/offsets-tool.py"
UPSTREAM_TARGETS = ["--target=i386---android", "--target=x86_64---android", "--target=arm---androideabi", "--target=aarch64---android"]
PATCHED_TARGETS = ["--target=i686-linux-android21", "--target=x86_64-linux-android21", "--target=armv7a-linux-androideabi21", "--target=aarch64-linux-android21"]
SYSROOT_LINE = '\t\t\tself.target_args += ["-isysroot", args.sysroot]\n'
INCLUDE_ROOT_LINE = '\t\t\tself.target_args += ["-nostdinc", "-isystem", args.sysroot + "/usr/include"]\n'


@pytest.fixture
def runtime(tmp_path: Path) -> Path:
    path = tmp_path / OFFSETS_TOOL
    path.parent.mkdir(parents=True)
    lines = ["import sys\n", "\n", "class OffsetsTool:\n", "\tdef __init__(self, args):\n", '\t\tself.target_args = []\n', '\t\tandroid_api_level = "-D__ANDROID_API=21"\n', '\t\tif "wasm" in args.abi:\n', "\t\t\tpass\n"]
    # Other systems pass the same sysroot argument, so the Android block is told by its API level argument
    for abi, target in (("aarch64-linux-gnu", "--target=aarch64-linux-gnu"), ("arm-linux-gnueabihf", "--target=arm---gnueabihf")):
        lines += [f'\t\telif "{abi}" == args.abi:\n', f'\t\t\tself.target_args += ["{target}"]\n', SYSROOT_LINE]
    lines += ["\t\t# Android\n"]
    for abi, target in zip(("i686-none-linux-android", "x86_64-none-linux-android", "armv7-none-linux-androideabi", "aarch64-v8a-linux-android"), UPSTREAM_TARGETS):
        lines += [f'\t\telif "{abi}" == args.abi:\n', f'\t\t\tself.target_args += ["{target}"]\n', f'\t\t\tself.target_args += ["-I", args.sysroot + "/usr/include/{abi}"]\n']
    lines += ['\t\tif self.target.platform_define == "TARGET_ANDROID":\n', "\t\t\tself.target_args += [android_api_level]\n", SYSROOT_LINE]
    path.write_text("".join(lines))
    return tmp_path


def targets_of(runtime: Path) -> list[str]:
    source = runtime / OFFSETS_TOOL
    compiled = subprocess.run([sys.executable, "-m", "py_compile", str(source)], capture_output=True, text=True)
    assert compiled.returncode == 0, compiled.stderr

    return re.findall(r'"(--target=[^"]*android[^"]*)"', source.read_text(encoding="utf-8"))


def test_android_offsets_name_the_ndk_wrapper_triples_with_an_api_level(runtime: Path) -> None:
    # NDK r30 headers fail without __ANDROID_MIN_SDK_VERSION__, which only a versioned triple defines
    assert targets_of(runtime) == UPSTREAM_TARGETS

    buildtools.patch_runtime_android_offsets_tool(runtime)
    patched = (runtime / OFFSETS_TOOL).read_bytes()
    buildtools.patch_runtime_android_offsets_tool(runtime)

    assert targets_of(runtime) == PATCHED_TARGETS
    assert (runtime / OFFSETS_TOOL).read_bytes() == patched


def test_android_offsets_search_the_sysroot_and_no_other_include_root(runtime: Path) -> None:
    # An Android target adds no default include roots, so without them the host headers would be parsed
    assert INCLUDE_ROOT_LINE not in (runtime / OFFSETS_TOOL).read_text(encoding="utf-8")

    buildtools.patch_runtime_android_offsets_tool(runtime)

    lines = (runtime / OFFSETS_TOOL).read_text(encoding="utf-8").splitlines(keepends=True)
    android_block = lines.index('\t\t\tself.target_args += [android_api_level]\n')
    assert lines[android_block + 1:] == [SYSROOT_LINE, '\t\t\t# (FOnline Patch) Android targets carry the API level the NDK headers require\n', INCLUDE_ROOT_LINE]


def test_android_offsets_patch_changes_only_the_target_and_include_root_lines(runtime: Path) -> None:
    before = (runtime / OFFSETS_TOOL).read_text(encoding="utf-8").splitlines(keepends=True)
    replacements = dict(zip(UPSTREAM_TARGETS, PATCHED_TARGETS))
    pattern = "|".join(re.escape(target) for target in UPSTREAM_TARGETS)

    buildtools.patch_runtime_android_offsets_tool(runtime)

    after = (runtime / OFFSETS_TOOL).read_text(encoding="utf-8").splitlines(keepends=True)
    without_roots = [line for line in after if "(FOnline Patch)" not in line and line != INCLUDE_ROOT_LINE]
    assert without_roots == [re.sub(pattern, lambda match: replacements[match[0]], line) for line in before]
    assert after.count(INCLUDE_ROOT_LINE) == 1


@pytest.mark.parametrize("contents", [
    "import sys\n",
    f'self.target_args += ["{UPSTREAM_TARGETS[0]}"]\n' * 2,
    SYSROOT_LINE * 2,
])
def test_android_offsets_patch_rejects_changed_or_ambiguous_source(runtime: Path, contents: str) -> None:
    source = runtime / OFFSETS_TOOL
    source.write_text(contents)

    with pytest.raises(SystemExit, match="unique anchor not found"):
        buildtools.patch_runtime_android_offsets_tool(runtime)

    assert source.read_text(encoding="utf-8") == contents


def prepared_ndk() -> tuple[Path, Path] | None:
    # The workspace part that prepare-workspace android-ndk extracts under the embedding project, or an explicit root
    for root in (os.environ.get("FO_ANDROID_NDK_ROOT"), BUILDTOOLS_DIR.parents[1] / "Workspace/android-ndk"):
        if not root:
            continue

        prebuilt = Path(root) / "toolchains/llvm/prebuilt/linux-x86_64"
        if (prebuilt / "bin/clang").is_file() and (prebuilt / "sysroot/usr/include/jni.h").is_file():
            return prebuilt / "bin/clang", prebuilt / "sysroot"

    return None


@pytest.mark.skipif(prepared_ndk() is None or not sys.platform.startswith("linux"), reason="A prepared Android NDK on Linux is required")
def test_patched_arguments_parse_the_prepared_ndk_headers(runtime: Path) -> None:
    compiler, sysroot = prepared_ndk()
    probe = runtime / "probe.c"
    probe.write_text("#include <sys/cdefs.h>\n#include <jni.h>\n#include <stdio.h>\nint probe;\n", encoding="utf-8")
    # The tool names the compiler's own headers itself, as -nostdinc drops them from the defaults
    resource = subprocess.run([str(compiler), "-print-resource-dir"], capture_output=True, text=True, check=True).stdout.strip()

    def compile_for(target: str, arguments: list[str]) -> subprocess.CompletedProcess:
        return subprocess.run([str(compiler), f"--target={target.removeprefix('--target=')}", "-D__ANDROID_API=21", *arguments, "-c", str(probe), "-o", str(runtime / "probe.o")], capture_output=True, text=True)

    for target, arch_include in zip(PATCHED_TARGETS, ("i686-linux-android", "x86_64-linux-android", "arm-linux-androideabi", "aarch64-linux-android")):
        # What the tool passes: the per-architecture directory, the compiler's own headers and the sysroot's
        # common headers, because an Android target adds no include roots of its own
        result = compile_for(target, ["-I", str(sysroot / "usr/include" / arch_include), "-isysroot", str(sysroot), "-nostdinc", "-isystem", str(Path(resource) / "include"), "-isystem", str(sysroot / "usr/include")])
        assert result.returncode == 0, f"{target}: {result.stderr[-800:]}"
