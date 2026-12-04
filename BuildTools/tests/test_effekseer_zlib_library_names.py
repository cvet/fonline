from __future__ import annotations

from pathlib import Path
import re


ENGINE = Path(__file__).resolve().parents[2]
EFFEKSEER_CMAKE = ENGINE / "ThirdParty/Effekseer/CMakeLists.txt"
ZLIB_CMAKE = ENGINE / "ThirdParty/zlib/CMakeLists.txt"
# A comment may stand between a condition and the statement it guards
GUARDED = r"\s*(?:#[^\n]*\n\s*)*"


def cmake_variable(text: str, name: str) -> str:
    values = re.findall(r"^\s*set\(\s*" + re.escape(name) + r'\s+"([^"]*)"', text, re.M)

    assert len(values) == 1, f"expected one set({name}) in the CMake file, found {len(values)}"

    return values[0]


def effekseer_names(condition: str) -> tuple[str, str]:
    """Debug and release file names the Effekseer editor links zlib under the given condition."""
    text = EFFEKSEER_CMAKE.read_text(encoding="utf-8")
    match = re.search(condition + GUARDED + r'set\(ZLIB_LIB_DEBUG "([^"]+)"\)' + r'\s*set\(ZLIB_LIB_RELEASE "([^"]+)"\)',
                      text)

    assert match is not None, f"the Effekseer editor no longer names zlib right under {condition}"

    return match.group(1), match.group(2)


def zlib_static_output() -> tuple[str, str, str, str]:
    """Windows and other static output bases of zlib, its static suffix and its debug postfix."""
    text = ZLIB_CMAKE.read_text(encoding="utf-8")
    bases = re.findall(r"ARCHIVE_OUTPUT_NAME\s+(\S+?)\$\{zlib_static_suffix\}", text)

    assert len(bases) == 2, f"expected the Windows and the other static output name of zlib, found {bases}"

    return bases[0], bases[1], cmake_variable(text, "zlib_static_suffix"), cmake_variable(text, "CMAKE_DEBUG_POSTFIX")


def test_windows_names_follow_zlib_static_output() -> None:
    windows, _, suffix, debug_postfix = zlib_static_output()
    release = windows + suffix

    assert effekseer_names(r"if\(MSVC\)") == (release + debug_postfix, release)


def test_unix_names_follow_zlib_static_output() -> None:
    _, others, _, _ = zlib_static_output()
    archive = "lib" + others + ".a"

    assert effekseer_names(r"elseif\(APPLE\)") == (archive, archive)
    assert effekseer_names(r"elseif\(UNIX\)") == (archive, archive)
