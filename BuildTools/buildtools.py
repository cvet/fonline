#!/usr/bin/python3

from __future__ import annotations

import argparse
import ast
import hashlib
import io
import json
import os
import platform
import re
import shlex
import shutil
import ssl
import stat
import subprocess
import sys
import tarfile
import tempfile
import time
import tokenize
import urllib.parse
import urllib.request
import zipfile
from pathlib import Path

# BuildTools passes onexc= to shutil.rmtree, which exists from Python 3.12. The check precedes the typing import
# so that an older Python 3 stops with this message instead of an ImportError
MIN_PYTHON_VERSION = (3, 12)

if sys.version_info < MIN_PYTHON_VERSION:
	raise SystemExit(f'BuildTools requires Python {MIN_PYTHON_VERSION[0]}.{MIN_PYTHON_VERSION[1]} or newer, but {sys.executable} is Python {".".join(str(part) for part in sys.version_info[:3])}')

from typing import Callable, Iterable, Mapping, NamedTuple, NotRequired, Sequence, TypedDict


EnvMap = dict[str, str]
FlagMap = dict[str, int]


class ValidationTarget(TypedDict):
	platform: str
	target: str
	config: str
	compiler: NotRequired[str]
	run_target: NotRequired[str]
	build_target: NotRequired[str]
	source_audit: NotRequired[tuple[str, ...]]
	workspace_parts: NotRequired[tuple[str, ...]]
	msan_libcxx: NotRequired[bool]
	cmake_args: NotRequired[tuple[str, ...]]


def make_flag_map(*enabled_flag_names: str) -> FlagMap:
	return {flag_name: 1 for flag_name in enabled_flag_names}


def make_validation_target(
	platform_name: str,
	target_name: str,
	config_name: str,
	compiler_name: str | None = None,
	run_target_name: str | None = None,
	workspace_parts: Sequence[str] = (),
	msan_libcxx: bool = False,
	cmake_args: Sequence[str] = (),
	build_target_name: str | None = None,
	source_audit: Sequence[str] = (),
) -> ValidationTarget:
	validation_target: ValidationTarget = {
		'platform': platform_name,
		'target': target_name,
		'config': config_name,
	}
	if compiler_name is not None:
		validation_target['compiler'] = compiler_name
	if run_target_name is not None:
		validation_target['run_target'] = run_target_name
	if workspace_parts:
		validation_target['workspace_parts'] = tuple(workspace_parts)
	if msan_libcxx:
		validation_target['msan_libcxx'] = True
	if cmake_args:
		validation_target['cmake_args'] = tuple(cmake_args)
	if build_target_name is not None:
		validation_target['build_target'] = build_target_name
	if source_audit:
		validation_target['source_audit'] = tuple(source_audit)
	return validation_target


def make_validation_target_set(
	name_prefix: str,
	platform_name: str,
	target_names: Sequence[str],
	config_name: str = 'Debug',
	compiler_name: str | None = None,
) -> dict[str, ValidationTarget]:
	return {
		f'{name_prefix}-{target_name}': make_validation_target(
			platform_name,
			target_name,
			config_name,
			compiler_name=compiler_name,
		)
		for target_name in target_names
	}


FLAG_NAMES = [
	'FO_BUILD_CLIENT',
	'FO_BUILD_SERVER',
	'FO_BUILD_MAPPER',
	'FO_BUILD_ASCOMPILER',
	'FO_BUILD_BAKER',
	'FO_UNIT_TESTS',
	'FO_CODE_COVERAGE',
	'FO_FUZZING',
]

COMMON_VALIDATION_TARGET_NAMES = ('client', 'server', 'mapper', 'ascompiler', 'baker')
WIN64_CLANG_VALIDATION_TARGET_NAMES = ('client', 'server', 'ascompiler', 'baker')

SINGLE_FLAG_BUILD_TARGETS = {
	'client': 'FO_BUILD_CLIENT',
	'server': 'FO_BUILD_SERVER',
	'mapper': 'FO_BUILD_MAPPER',
	'ascompiler': 'FO_BUILD_ASCOMPILER',
	'baker': 'FO_BUILD_BAKER',
	'unit-tests': 'FO_UNIT_TESTS',
	'code-coverage': 'FO_CODE_COVERAGE',
	'fuzzing': 'FO_FUZZING',
}

SINGLE_CLIENT_VALIDATION_PLATFORMS = {
	'android-arm32': 'android-arm32',
	'android-arm64': 'android-arm64',
	'android-x86': 'android-x86',
	'web': 'web',
	'mac': 'mac',
	'ios': 'ios',
	'win32': 'win32',
}

BUILD_TARGETS: dict[str, FlagMap] = {
	**{target_name: make_flag_map(flag_name) for target_name, flag_name in SINGLE_FLAG_BUILD_TARGETS.items()},
	'toolset': make_flag_map('FO_BUILD_ASCOMPILER', 'FO_BUILD_BAKER'),
	'full': make_flag_map(
		'FO_BUILD_CLIENT',
		'FO_BUILD_SERVER',
		'FO_BUILD_MAPPER',
		'FO_BUILD_ASCOMPILER',
		'FO_BUILD_BAKER',
	),
	'full-unit-tests': make_flag_map(
		'FO_BUILD_CLIENT',
		'FO_BUILD_SERVER',
		'FO_BUILD_MAPPER',
		'FO_BUILD_ASCOMPILER',
		'FO_BUILD_BAKER',
		'FO_UNIT_TESTS',
	),
}

# Aggregate builds leave the AngelScript compiler to the embedding project's scripting backend selection
AGGREGATE_BUILD_TARGETS = ('full', 'full-unit-tests', 'toolset')

AUXILIARY_BUILD_TARGETS = ('effekseer-editor',)
# Platforms that load native script libraries from resources; Web, Android and iOS link the client library statically
NATIVE_SCRIPT_GENERATED_DIR_SETTING = 'NativeScript.GeneratedDir'
NATIVE_SCRIPT_LIBRARY_PLATFORMS = ('linux', 'win32', 'win32-win7', 'win64', 'win64-win7')
# The sanitizers the engine builds a server with on each host, so a library joins an instrumented process
NATIVE_SCRIPT_LIBRARY_SANITIZERS = ('address', 'undefined')
NATIVE_SCRIPT_LIBRARY_CONFIGS = ('Debug', 'RelWithDebInfo', 'Release', 'MinSizeRel')

MANAGED_VALIDATION_CMAKE_ARGS = ('-DFO_MANAGED_SCRIPTING=ON', '-DFO_ANGELSCRIPT_SCRIPTING=OFF')

# An embedder that ships the native backend disabled still needs its host side compiled somewhere, or the loader,
# manifest and baker rot unnoticed. Script libraries are C++20 modules the baker builds in its own CMake project
NATIVE_SCRIPTING_VALIDATION_CMAKE_ARGS = ('-DFO_NATIVE_SCRIPTING=ON',)

# One worker of a source audit takes up to 700 MB
MAX_SOURCE_AUDIT_JOBS = 8

VALIDATION_TARGETS: dict[str, ValidationTarget] = {
	**make_validation_target_set('linux', 'linux', COMMON_VALIDATION_TARGET_NAMES),
	**make_validation_target_set('linux-gcc', 'linux', COMMON_VALIDATION_TARGET_NAMES, compiler_name='gcc'),
	'linux-newest-clang': make_validation_target('linux', 'full-unit-tests', 'Release', compiler_name='newest-clang', run_target_name='RunUnitTests'),
	**{
		f'{name_prefix}-client': make_validation_target(platform_name, 'client', 'Debug')
		for name_prefix, platform_name in SINGLE_CLIENT_VALIDATION_PLATFORMS.items()
	},
	**make_validation_target_set('win64', 'win64', COMMON_VALIDATION_TARGET_NAMES),
	**make_validation_target_set('win64-clang', 'win64-clang', WIN64_CLANG_VALIDATION_TARGET_NAMES),
	'unit-tests': make_validation_target('native', 'unit-tests', 'Release', run_target_name='RunUnitTests'),
	'unit-tests-san-address': make_validation_target('linux', 'unit-tests', 'San_Address', run_target_name='RunUnitTests'),
	'unit-tests-san-memory': make_validation_target('linux', 'unit-tests', 'San_Memory', run_target_name='RunUnitTests', workspace_parts=('msan-libcxx',), msan_libcxx=True),
	'unit-tests-san-memory-with-origins': make_validation_target('linux', 'unit-tests', 'San_MemoryWithOrigins', run_target_name='RunUnitTests', workspace_parts=('msan-libcxx',), msan_libcxx=True),
	'unit-tests-san-undefined': make_validation_target('linux', 'unit-tests', 'San_Undefined', run_target_name='RunUnitTests'),
	'unit-tests-san-thread': make_validation_target('linux', 'unit-tests', 'San_Thread', run_target_name='RunUnitTests'),
	'win64-unit-tests-san-address': make_validation_target('win64', 'unit-tests', 'San_Address', run_target_name='RunUnitTests'),
	'code-coverage': make_validation_target('linux', 'code-coverage', 'Debug', compiler_name='gcc', run_target_name='RunCodeCoverage'),
	'fuzzing': make_validation_target('linux', 'fuzzing', 'San_Address_Undefined', run_target_name='RunFuzzing'),
	# Reads the server sources with the generated code in place; nothing is compiled
	'entity-lifetime': make_validation_target(
		'linux',
		'server',
		'Debug',
		cmake_args=NATIVE_SCRIPTING_VALIDATION_CMAKE_ARGS,
		build_target_name='CodeGeneration',
		source_audit=('entity-lifetime', '--self-check'),
	),
	'native-scripting-server': make_validation_target('linux', 'server', 'Debug', cmake_args=NATIVE_SCRIPTING_VALIDATION_CMAKE_ARGS),
	'native-scripting-client': make_validation_target('linux', 'client', 'Debug', cmake_args=NATIVE_SCRIPTING_VALIDATION_CMAKE_ARGS),
	'managed-mac-client': make_validation_target('mac', 'client', 'Release', cmake_args=MANAGED_VALIDATION_CMAKE_ARGS),
	'managed-ios-simulator-client': make_validation_target('ios', 'client', 'Release', cmake_args=MANAGED_VALIDATION_CMAKE_ARGS),
	'managed-ios-device-client': make_validation_target('ios', 'client', 'Release', cmake_args=(*MANAGED_VALIDATION_CMAKE_ARGS, '-DPLATFORM=OS64', '-DCMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED=NO')),
}

ANDROID_PLATFORMS = ('android-arm32', 'android-arm64', 'android-x86')
APPLE_PLATFORMS = ('mac', 'ios')

ANDROID_ABI_BY_PLATFORM = {
	'android-arm32': 'armeabi-v7a',
	'android-arm64': 'arm64-v8a',
	'android-x86': 'x86',
}


class WindowsBuildSpec(NamedTuple):
	cmake_arch: str
	toolset: str | None
	binary_arch: str


WINDOWS_BUILD_BY_PLATFORM = {
	'win32': WindowsBuildSpec('Win32', None, 'win32'),
	'win32-clang': WindowsBuildSpec('Win32', 'ClangCL', 'win32'),
	'win32-win7': WindowsBuildSpec('Win32', 'v143,version=14.44', 'win32'),
	'win64': WindowsBuildSpec('x64', None, 'win64'),
	'win64-clang': WindowsBuildSpec('x64', 'ClangCL', 'win64'),
	'win64-win7': WindowsBuildSpec('x64', 'v143,version=14.44', 'win64'),
}

FORMAT_PATTERNS = [
	'**/*.cpp',
	'**/*.h',
	'**/*.cs',
]
FORMAT_BUILD_DIRECTORIES = {'bin', 'obj'}
UTF8_BOM = b'\xef\xbb\xbf'
CLANG_FORMAT_VERSION_RE = re.compile(r'clang-format version (\d+)(?:\.|\b)')
CLANG_VERSION_RE = re.compile(r'\bversion\s+(\d+\.\d+\.\d+)\b')
XWIN_SPLAT_ARCHES = ('x86', 'x86_64')
XWIN_ARCH_LIB_PARENT_DIRS = (Path('crt/lib'), Path('sdk/lib/um'), Path('sdk/lib/ucrt'))
XWIN_HTTP_RETRY_COUNT = '5'

DOWNLOAD_RETRY_COUNT = 5
DOWNLOAD_RETRY_DELAY_SEC = 3
DOWNLOAD_TIMEOUT_SEC = 900

# Every archive here comes from a machine somebody else runs, and a dropped connection costs the job that
# is waiting on it. A deployment may put a host of its own in front of them all; the engine only needs to
# know where it is, so the addresses stay out of the engine and travel in the environment.
# `FO_DOWNLOAD_MIRROR` mirrors an upstream file as `<mirror>/<host>/<path>`; `FO_WORKSPACE_CACHE` holds
# prepared workspaces, which are built once and then downloaded whole
DOWNLOAD_MIRROR_VAR = 'FO_DOWNLOAD_MIRROR'
WORKSPACE_CACHE_VAR = 'FO_WORKSPACE_CACHE'
WORKSPACE_CACHE_GZIP_LEVEL = 1
CI_TOKEN_VAR = 'FO_CI_TOKEN'
CI_CA_VAR = 'FO_CI_CA'

# clang-format treats `?` as a binary operator and inserts whitespace around
# it: `Critter? cr` becomes `Critter ? cr`. AngelScript uses `T?` as a
# nullable type suffix (parsed natively by the engine since the
# `asBC_RefCpyChk` change) and the style is to keep `?` attached to the type.
# The type token is a template instance such as `array<Critter>` or
# `dict<string, any>` (one nested level) or an identifier with optional
# namespace and optional `[]` (covers `Critter`, `Critter[]`,
# `TutorialSystem::Point`, funcdef names such as `callback_void`, `hstring[]`).
# A ternary never ends its true branch at `,`, `)` or `;`; when the candidate is
# followed by `=` or a call, a lone `:` later in the same statement marks the
# ternary and the text is left alone. A literal keyword (`null ? new[] {..} : ..`)
# never names a type
_FOS_NULLABLE_GENERIC = r'[A-Za-z][\w:]*<[^<>;?]*(?:<[^<>;?]*>[^<>;?]*)?>'
_FOS_NULLABLE_TYPE = r'(?!(?:null|true|false|default)\b)(?:' + _FOS_NULLABLE_GENERIC + r'(?:\[\])?|[A-Za-z_][\w:]*(?:\[\])?)'
FOS_NULLABLE_SUFFIX_RE = re.compile(
	r'(?<![.\w])(' + _FOS_NULLABLE_TYPE + r')\s+\?\s+([A-Za-z_]\w*)(\s*(?:[(,)=;]|\[\]))'
)
# Inside function bodies only the local-declaration forms `Critter ? target;`
# and `Critter ? target = value` are repaired; calls and arguments there are
# expressions
FOS_NULLABLE_SUFFIX_BODY_RE = re.compile(
	r'(?<![.\w])(' + _FOS_NULLABLE_TYPE + r')\s+\?\s+([A-Za-z_]\w*)(\s*[=;])'
)

# clang-format also mangles the nullable marker inside template / cast angle
# brackets (`cast<MovePlan?>(x)` -> `cast < MovePlan ? > (x)`), the bracket
# nullable-element array (`Item?[]` -> `Item ? []`), and named call arguments
# (`foo(name: v)` -> `foo(name : v)`). A `?` immediately before `>` or an empty
# `[]`, and a `:` whose left side is an argument-position identifier, are all
# unambiguous markers, so the inserted spacing is collapsed back. String / char
# literals and comments are masked first so literal text is never rewritten
_FOS_ANGLE_NAME = r'(?:cast|[A-Za-z_]\w*)'
_FOS_ANGLE_SUBTYPE = r'[\w:]+(?:\s*\[\s*\])?'
FOS_NULLABLE_ANGLE_CALL_RE = re.compile(
	r'\b(' + _FOS_ANGLE_NAME + r')\s*<\s*(' + _FOS_ANGLE_SUBTYPE + r')\s*\?\s*>\s*\('
)
FOS_NULLABLE_ANGLE_RE = re.compile(
	r'\b(' + _FOS_ANGLE_NAME + r')\s*<\s*(' + _FOS_ANGLE_SUBTYPE + r')\s*\?\s*>'
)
FOS_NULLABLE_BRACKET_RE = re.compile(r'\b([A-Z][\w:]*)\s*\?\s*\[\s*\]')
FOS_NAMED_ARG_RE = re.compile(r'([(,]\s*[A-Za-z_]\w*)\s+:(?!:)')
FOS_LITERAL_OR_COMMENT_RE = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|//[^\n]*|/\*.*?\*/', re.DOTALL)
FOS_STASH_RE = re.compile('\x00(\\d+)\x00')


def _fos_collapse_nullable_angle(match: 're.Match[str]', suffix: str) -> str:
	return match.group(1) + '<' + re.sub(r'\s+', '', match.group(2)) + '?>' + suffix


# Shipped Linux binaries are built with the first one. The second only checks the sources: its diagnostics show what the
# next compiler update would bring
CLANG_MAJOR = 20
NEWEST_CLANG_MAJOR = 23

LINUX_PACKAGE_GROUPS = {
	'common-packages': (
		'14',
		[
			f'clang-{CLANG_MAJOR}',
			f'clang-format-{CLANG_MAJOR}',
			f'clang-tools-{CLANG_MAJOR}',
			f'clang-tidy-{CLANG_MAJOR}',
			f'llvm-{CLANG_MAJOR}',
			'build-essential',
			'git',
			'cmake',
			'python3',
			'python3-pytest',
			'php-cli',
			'wget',
			'unzip',
			# The baker hands native script modules to Ninja whenever the configured generator cannot build them
			'ninja-build',
		],
	),
	'linux-packages': (
		'7',
		['libc++-dev', 'libc++abi-dev', 'libx11-dev', 'libxcursor-dev', 'libxrandr-dev', 'libxss-dev', 'libxtst-dev', 'libjack-dev', 'libpulse-dev', 'libasound-dev', 'freeglut3-dev', 'libssl-dev', 'libevent-dev', 'libxi-dev', 'libzstd-dev'],
	),
	'web-packages': (
		'3',
		['nodejs', 'default-jre', 'ninja-build'],
	),
	'android-packages': (
		'4',
		['openjdk-17-jdk', 'ninja-build'],
	),
	'windows-cross-packages': (
		'3',
		[f'lld-{CLANG_MAJOR}', f'llvm-{CLANG_MAJOR}', f'clang-tools-{CLANG_MAJOR}', 'cabextract'],
	),
	'msi-packages': (
		'1',
		# wixl builds the Windows MSI installer (Wix pack) on the Linux package runner. On
		# Debian/Ubuntu it ships in its own "wixl" package — the "msitools" package only carries
		# msiinfo/msibuild/msidiff/msiextract and does NOT include wixl
		['wixl'],
	),
	'newest-clang-packages': (
		f'{NEWEST_CLANG_MAJOR}-1',
		[f'clang-{NEWEST_CLANG_MAJOR}', f'clang-tools-{NEWEST_CLANG_MAJOR}'],
	),
}

ANDROID_REQUIRED_SDK_PACKAGES = (
	'platform-tools',
	'build-tools/36.0.0',
	'platforms/android-35',
)


MSBUILD_DIAGNOSTIC_SHAPE = re.compile(r'\b(error|warning)((?:\s+[^:\s]*)?)\s*:', re.IGNORECASE)


def log(*parts: object) -> None:
	print('[BuildTools]', *parts, flush=True)


def describe_failure(ex: BaseException) -> str:
	# MSBuild fails a custom build step on any output line shaped '... error <code>: ...' whatever the command returns, and
	# urllib renders a missing cache entry exactly so ('HTTP Error 404: Not Found'), so that colon is never printed
	return MSBUILD_DIAGNOSTIC_SHAPE.sub(r'\1\2 -', f'{type(ex).__name__} - {ex}')


class TerminalProgress:
	def __init__(self, prefix: str) -> None:
		self._prefix = prefix
		self._last_len = 0

	def update(self, message: str) -> None:
		line = f'[{self._prefix}] {message}'
		padding = ' ' * max(0, self._last_len - len(line))
		print('\r' + line + padding, end='', flush=True)
		self._last_len = len(line)

	def clear(self) -> None:
		if self._last_len == 0:
			return

		print('\r' + ' ' * self._last_len + '\r', end='', flush=True)
		self._last_len = 0

	def finish(self, message: str) -> None:
		self.clear()
		print(f'[{self._prefix}] {message}', flush=True)


def read_first_line(path: Path) -> str:
	if not path.is_file():
		return ''
	with path.open('r', encoding='utf-8-sig') as file:
		return file.readline().strip()


def resolve_buildtools_path(env: Mapping[str, str], *parts: str) -> Path:
	return Path(env['FO_ENGINE_ROOT']) / 'BuildTools' / Path(*parts)


def resolve_buildtools_cmake_path(env: Mapping[str, str], file_name: str) -> Path:
	return resolve_buildtools_path(env, 'cmake', file_name)


def resolve_validation_project_source(env: Mapping[str, str]) -> Path:
	return resolve_buildtools_path(env, 'validation-project')


def resolve_workspace_path(env: Mapping[str, str], *parts: str) -> Path:
	return Path(env['FO_WORKSPACE']) / Path(*parts)


def resolve_msan_libcxx_root(env: Mapping[str, str]) -> Path:
	return resolve_workspace_path(env, 'msan-libcxx')


def resolve_toolset_build_dir(env: Mapping[str, str]) -> Path:
	build_dir_name = 'build-win64-toolset' if os.name == 'nt' else 'build-linux-toolset'
	return resolve_workspace_path(env, build_dir_name)


def resolve_web_debug_root(env: Mapping[str, str]) -> Path:
	return resolve_workspace_path(env, 'web-debug')


def resolve_web_package_dir(env: Mapping[str, str], devname: str, config: str) -> Path:
	return resolve_web_debug_root(env) / f'{devname}-Client-{config}-Web'


def resolve_configure_build_dir(env: Mapping[str, str], platform_name: str, target_name: str, config: str) -> Path:
	return resolve_workspace_path(env, f'build-{platform_name}-{target_name}-{config}')


def resolve_validation_project_workspace(env: Mapping[str, str]) -> Path:
	return resolve_workspace_path(env, 'validation-project')


def resolve_validation_build_dir(env: Mapping[str, str], name: str) -> Path:
	return resolve_workspace_path(env, f'validate-{name}')


def resolve_workspace_emsdk_root(workspace: Path) -> str:
	emsdk_root = workspace / 'emsdk'
	return str(emsdk_root) if emsdk_root.is_dir() else ''


def resolve_workspace_android_sdk_root(workspace: Path) -> str:
	android_sdk_root = workspace / 'android-sdk'
	return str(android_sdk_root) if android_sdk_root.is_dir() else ''


def resolve_android_sdk_host_tag() -> str:
	if os.name == 'nt':
		return 'win'
	# The command-line tools archive is published once per macOS architecture
	if sys.platform == 'darwin':
		return 'mac_arm64' if platform.machine() == 'arm64' else 'mac_x86_64'
	return 'linux'


def resolve_android_ndk_host_tag() -> str:
	if os.name == 'nt':
		return 'windows'
	if sys.platform == 'darwin':
		return 'darwin'
	return 'linux'


def resolve_emscripten_toolchain(env: Mapping[str, str]) -> Path:
	return Path(env['FO_EMSDK']) / 'upstream' / 'emscripten' / 'cmake' / 'Modules' / 'Platform' / 'Emscripten.cmake'


def resolve_apple_cmake() -> str:
	return shutil.which('cmake') or '/Applications/CMake.app/Contents/bin/cmake'


def make_cmake_build_cmd(
	config: str,
	target_name: str | None = None,
	cmake_bin: str = 'cmake',
	env: Mapping[str, str] | None = None,
) -> list[str]:
	command = [cmake_bin, '--build', '.', '--config', config]
	if target_name is not None:
		command.extend(['--target', target_name])
	# CMake `--parallel` without a value translates to `make -j` (unbounded) for the Unix Makefiles
	# generator and ignores CMAKE_BUILD_PARALLEL_LEVEL. Always pick an explicit number so callers
	# that need a memory-safe cap (e.g. GCC Debug on small CI runners) can set it via env
	env_for_lookup = env if env is not None else os.environ
	parallel_jobs = env_for_lookup.get('CMAKE_BUILD_PARALLEL_LEVEL')
	if not parallel_jobs:
		parallel_jobs = str(os.cpu_count() or 1)
	command.extend(['--parallel', parallel_jobs])
	return command


def run_cmake_build(build_dir: Path, config: str, env: Mapping[str, str] | None = None) -> None:
	run(make_cmake_build_cmd(config, env=env), cwd=build_dir, env=env)


def run_cmake_target(build_dir: Path, config: str, target_name: str, env: Mapping[str, str] | None = None) -> None:
	run(make_cmake_build_cmd(config, target_name=target_name, env=env), cwd=build_dir, env=env)


def run_emsdk_cmake_build(workspace: Path, build_dir: Path, config: str) -> None:
	run_in_emsdk_env(make_cmake_build_cmd(config), workspace, cwd=build_dir)


def stringify_args(*args: object) -> list[str]:
	return [str(arg) for arg in args]


def to_cmake_path(path: str | Path) -> str:
	return str(path).replace('\\', '/')


def make_unix_makefiles_configure_cmd(*args: object) -> list[str]:
	return ['cmake', '-G', 'Unix Makefiles', *stringify_args(*args)]


# A Linux build that links native script roles compiles their C++ modules, which Makefile generators cannot build
def make_ninja_configure_cmd(*args: object) -> list[str]:
	return ['cmake', '-G', 'Ninja Multi-Config', f'-DCMAKE_MAKE_PROGRAM={discover_ninja()}', *stringify_args(*args)]


# Web and Android build with Ninja on every host: a statically linked native script library needs C++ modules,
# which Makefile generators cannot build
def make_emsdk_configure_cmd(toolchain_file: Path, *args: object) -> list[str]:
	return ['cmake', '-G', 'Ninja Multi-Config', f'-DCMAKE_MAKE_PROGRAM={discover_ninja()}', '-DCMAKE_TOOLCHAIN_FILE=' + to_cmake_path(toolchain_file), *stringify_args(*args)]


def make_android_configure_cmd(toolchain_file: str, toolchain_settings: Sequence[str], *args: object) -> list[str]:
	return ['cmake', '-G', 'Ninja Multi-Config', f'-DCMAKE_MAKE_PROGRAM={discover_ninja()}', f'-DCMAKE_TOOLCHAIN_FILE={to_cmake_path(toolchain_file)}', *toolchain_settings, *stringify_args(*args)]


def make_xcode_configure_cmd(cmake_bin: str, *args: object) -> list[str]:
	return [cmake_bin, '-G', 'Xcode', *stringify_args(*args)]


def make_windows_configure_cmd(platform_name: str, *args: object) -> list[str]:
	arch, toolset = resolve_windows_build(platform_name)
	configure_cmd = ['cmake', '-A', arch]
	if toolset:
		configure_cmd += ['-T', toolset]
	configure_cmd += stringify_args(*args)
	return configure_cmd


WINDOWS_CROSS_ARCH_BY_PLATFORM = {
	'win32': 'x86',
	'win64': 'x86_64',
	'winarm64': 'aarch64',
}


def resolve_windows_cross_toolchain(env: Mapping[str, str]) -> Path:
	return resolve_buildtools_path(env, 'cmake', 'toolchains', 'windows-cross.cmake')


def make_windows_cross_configure_cmd(platform_name: str, env: Mapping[str, str], *args: object) -> list[str]:
	system_processor = WINDOWS_CROSS_ARCH_BY_PLATFORM.get(platform_name)
	if system_processor is None:
		raise SystemExit(f'Unsupported windows-cross platform: {platform_name}')
	if not env.get('FO_XWIN_ROOT'):
		raise SystemExit('FO_XWIN_ROOT is not set. Run prepare-workspace.sh windows-cross to splat the Windows SDK.')
	toolchain = resolve_windows_cross_toolchain(env)
	return [
		'cmake',
		'-G', 'Ninja',
		f'-DCMAKE_TOOLCHAIN_FILE={to_cmake_path(toolchain)}',
		f'-DCMAKE_SYSTEM_PROCESSOR={system_processor}',
		*stringify_args(*args),
	]


def resolve_env() -> EnvMap:
	script_dir = Path(__file__).resolve().parent
	project_root = Path(os.environ.get('FO_PROJECT_ROOT') or Path.cwd()).resolve()
	engine_root = Path(os.environ.get('FO_ENGINE_ROOT') or (script_dir / '..')).resolve()
	workspace = Path(os.environ.get('FO_WORKSPACE') or (Path.cwd() / 'Workspace')).resolve()
	output = Path(os.environ.get('FO_OUTPUT') or (workspace / 'output')).resolve()
	binary_output_postfix = os.environ.get('FO_BINARY_OUTPUT_POSTFIX', '')
	third_party = engine_root / 'ThirdParty'

	env: EnvMap = {
		'FO_PROJECT_ROOT': str(project_root),
		'FO_ENGINE_ROOT': str(engine_root),
		'FO_WORKSPACE': str(workspace),
		'FO_OUTPUT': str(output),
		'FO_BINARY_OUTPUT_POSTFIX': binary_output_postfix,
		'FO_NATIVE_SCRIPTING_STATIC_ROLES': os.environ.get('FO_NATIVE_SCRIPTING_STATIC_ROLES', ''),
		'FO_EMSDK': resolve_workspace_emsdk_root(workspace),
		'FO_EMSCRIPTEN_VERSION': read_first_line(third_party / 'emscripten'),
		'FO_ANDROID_NDK_VERSION': read_first_line(third_party / 'android-ndk'),
		'FO_ANDROID_SDK_VERSION': read_first_line(third_party / 'android-sdk'),
		'FO_ANDROID_NATIVE_API_LEVEL_NUMBER': read_first_line(third_party / 'android-api'),
		'FO_DOTNET_RUNTIME': read_first_line(third_party / 'dotnet-runtime'),
		'FO_IOS_SDK': read_first_line(third_party / 'iOS-sdk'),
		'FO_XWIN_VERSION': read_first_line(third_party / 'xwin'),
		'FO_WIX_VERSION': read_first_line(third_party / 'wix'),
	}

	xwin_root = workspace / 'xwin'
	env['FO_XWIN_ROOT'] = str(xwin_root) if xwin_root.is_dir() else os.environ.get('FO_XWIN_ROOT', '')

	workspace_android_sdk = resolve_workspace_android_sdk_root(workspace)
	if workspace_android_sdk:
		env['FO_ANDROID_HOME'] = workspace_android_sdk
		env['FO_ANDROID_SDK_ROOT'] = workspace_android_sdk
	elif 'FO_ANDROID_HOME' not in os.environ and 'FO_ANDROID_SDK_ROOT' not in os.environ and Path('/usr/lib/android-sdk').is_dir():
		env['FO_ANDROID_HOME'] = '/usr/lib/android-sdk'
		env['FO_ANDROID_SDK_ROOT'] = '/usr/lib/android-sdk'
	else:
		env['FO_ANDROID_HOME'] = os.environ.get('FO_ANDROID_HOME', '')
		env['FO_ANDROID_SDK_ROOT'] = os.environ.get('FO_ANDROID_SDK_ROOT', '')

	ndk_root = workspace / 'android-ndk'
	dotnet_runtime_root = workspace / 'dotnet' / 'runtime'
	env['FO_ANDROID_NDK_ROOT'] = str(ndk_root) if ndk_root.is_dir() else os.environ.get('FO_ANDROID_NDK_ROOT', '')
	env['FO_DOTNET_RUNTIME_ROOT'] = os.environ.get('FO_DOTNET_RUNTIME_ROOT') or (str(dotnet_runtime_root) if dotnet_runtime_root.is_dir() else '')
	env['FO_MANAGED_RUNTIME_PREBUILT'] = os.environ.get('FO_MANAGED_RUNTIME_PREBUILT', '')
	return env


def discover_fomain(project_root: Path) -> Path:
	"""Find the single *.fomain file in the project root."""
	candidates = list(project_root.glob('*.fomain'))
	assert len(candidates) == 1, f'Expected exactly one .fomain file in {project_root}, found {len(candidates)}'
	return candidates[0]


def apply_env(env: Mapping[str, str]) -> None:
	for key, value in env.items():
		if value:
			os.environ[key] = value


def print_env_summary(env: Mapping[str, str]) -> None:
	log('Setup environment')
	for key in [
		'FO_PROJECT_ROOT',
		'FO_ENGINE_ROOT',
		'FO_WORKSPACE',
		'FO_OUTPUT',
		'FO_BINARY_OUTPUT_POSTFIX',
		'FO_EMSDK',
		'FO_EMSCRIPTEN_VERSION',
		'FO_ANDROID_HOME',
		'FO_ANDROID_SDK_ROOT',
		'FO_ANDROID_NDK_VERSION',
		'FO_ANDROID_SDK_VERSION',
		'FO_ANDROID_NATIVE_API_LEVEL_NUMBER',
		'FO_ANDROID_NDK_ROOT',
		'FO_DOTNET_RUNTIME',
		'FO_DOTNET_RUNTIME_ROOT',
		'FO_MANAGED_RUNTIME_PREBUILT',
		'FO_IOS_SDK',
		'FO_XWIN_VERSION',
		'FO_XWIN_ROOT',
		'FO_WIX_VERSION',
	]:
		log('-', f'{key}={env.get(key, "")}')


def emit_shell_env(env: Mapping[str, str], shell_name: str) -> None:
	for key, value in env.items():
		value = value.replace('\n', ' ')
		if shell_name == 'bash':
			escaped = value.replace('\\', '\\\\').replace('"', '\\"')
			print(f'export {key}="{escaped}"')
		elif shell_name == 'cmd':
			escaped = value.replace('"', '""')
			print(f'set "{key}={escaped}"')
		else:
			print(f'{key}={value}')


def resolve_macos_cmake() -> str:
	path = shutil.which('cmake')
	if path:
		return path

	bundle_path = Path('/Applications/CMake.app/Contents/bin/cmake')
	return str(bundle_path) if bundle_path.is_file() else ''


def resolve_vswhere() -> str:
	roots = [
		Path(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)')),
		Path(os.environ.get('ProgramFiles', r'C:\Program Files')),
	]
	for root in roots:
		candidate = root / 'Microsoft Visual Studio' / 'Installer' / 'vswhere.exe'
		if candidate.is_file():
			return str(candidate)
	return ''


def has_windows_build_tools() -> bool:
	vswhere = resolve_vswhere()
	if not vswhere:
		return False
	try:
		output = run_capture_text([
			vswhere,
			'-latest',
			'-products',
			'*',
			'-requires',
			'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
			'-property',
			'installationPath',
		])
		return bool(output)
	except Exception:
		return False


def check_linux_host_tools() -> list[str]:
	issues: list[str] = []
	if not shutil.which('cmake'):
		issues.append('Please install CMake')
	return issues


def check_macos_host_tools() -> list[str]:
	issues: list[str] = []
	try:
		run_capture_text(['xcode-select', '-p'])
	except Exception:
		issues.append('Please install Xcode from AppStore')

	if not resolve_macos_cmake():
		issues.append('Please install CMake from https://cmake.org')
	return issues


def check_windows_host_tools() -> list[str]:
	issues: list[str] = []
	if not has_windows_build_tools():
		issues.append('Please install Visual Studio with C++ Build Tools or Build Tools for Visual Studio')
	if not shutil.which('cmake'):
		issues.append('Please install CMake from https://cmake.org')
	return issues


HOST_TOOL_CHECKERS: dict[str, Callable[[], list[str]]] = {
	'linux': check_linux_host_tools,
	'macos': check_macos_host_tools,
	'windows': check_windows_host_tools,
}


def check_host_tools(host_name: str) -> list[str]:
	host_checker = HOST_TOOL_CHECKERS.get(host_name)
	if host_checker is None:
		raise SystemExit(f'Unsupported host tools check: {host_name}')
	return host_checker()


def build_flag_args(target_name: str, config: str | None = None) -> list[str]:
	if target_name not in BUILD_TARGETS:
		raise SystemExit(f'Unknown build target: {target_name}')
	flags = {name: 0 for name in FLAG_NAMES}
	flags.update(BUILD_TARGETS[target_name])
	if target_name in AGGREGATE_BUILD_TARGETS:
		flags.pop('FO_BUILD_ASCOMPILER')
	args = [f'-D{name}={value}' for name, value in flags.items()]
	if config:
		args.append(f'-DCMAKE_BUILD_TYPE={config}')
	return args


def ensure_dir(path: str | Path) -> None:
	Path(path).mkdir(parents=True, exist_ok=True)


def is_running_as_root() -> bool:
	geteuid = getattr(os, 'geteuid', None)
	return bool(geteuid and geteuid() == 0)


def remove_tree(path: str | Path) -> None:
	def handle_remove_readonly(func: object, target: str, excinfo: object) -> None:
		_ = func, excinfo
		os.chmod(target, stat.S_IWRITE)
		os.unlink(target)

	shutil.rmtree(path, onexc=handle_remove_readonly)


def remove_path_if_exists(path: Path) -> None:
	if path.is_dir() and not path.is_symlink():
		remove_tree(path)
	elif path.exists() or path.is_symlink():
		path.unlink()


def ensure_empty_dir(path: Path) -> None:
	remove_path_if_exists(path)
	ensure_dir(path)


def copy_directory(source_path: str | Path, target_path: str | Path, dirs_exist_ok: bool = False) -> None:
	shutil.copytree(source_path, target_path, dirs_exist_ok=dirs_exist_ok)


def download_mirror() -> str:
	return os.environ.get(DOWNLOAD_MIRROR_VAR, '').rstrip('/')


def http_origin(url: str) -> tuple[str, str, int] | None:
	parts = urllib.parse.urlsplit(url)
	scheme = parts.scheme.lower()

	if scheme not in ('http', 'https') or parts.hostname is None:
		return None

	port = parts.port
	if port is None:
		port = 443 if scheme == 'https' else 80

	return scheme, parts.hostname.lower(), port


def mirrored_url(url: str) -> str:
	"""The same file behind the configured mirror, or the URL unchanged when no mirror is configured.

	A query is passed through rather than dropped: none of these downloads carry one, and a mirror that
	refuses it is a visible failure, while silently fetching upstream instead would hide the day one appears.
	"""
	mirror = download_mirror()
	if not mirror:
		return url

	parts = urllib.parse.urlsplit(url)
	if parts.scheme not in ('http', 'https') or not parts.hostname:
		return url

	query = f'?{parts.query}' if parts.query else ''
	return f'{mirror}/{parts.hostname}{parts.path}{query}'


def ci_origins() -> set[tuple[str, str, int]]:
	"""The normalized origin of every configured CI address; nothing else may be handed the credential."""
	found = set()

	for name in (DOWNLOAD_MIRROR_VAR, WORKSPACE_CACHE_VAR):
		origin = http_origin(os.environ.get(name, ''))

		if origin is not None:
			found.add(origin)

	return found


def ci_request(url: str, data=None, method: str | None = None) -> urllib.request.Request:
	request = urllib.request.Request(url, data=data, method=method)
	token = os.environ.get(CI_TOKEN_VAR, '')

	# The credential belongs to our own host; an upstream address must never be handed it, whether it
	# arrived by configuration or by a redirect
	if token and http_origin(url) in ci_origins():
		request.add_unredirected_header('Authorization', f'Bearer {token}')

	return request


class CiRedirectHandler(urllib.request.HTTPRedirectHandler):
	def redirect_request(
		self,
		request: urllib.request.Request,
		response: object,
		code: int,
		message: str,
		headers: Mapping[str, str],
		new_url: str,
	) -> urllib.request.Request | None:
		redirected_request = super().redirect_request(request, response, code, message, headers, new_url)
		authorization = request.get_header('Authorization')

		if redirected_request is None:
			return None

		redirected_request.remove_header('Authorization')
		source_origin = http_origin(request.full_url)
		destination_origin = http_origin(redirected_request.full_url)

		if authorization and source_origin is not None and source_origin == destination_origin:
			redirected_request.add_unredirected_header('Authorization', authorization)

		return redirected_request


def ci_ssl_context() -> ssl.SSLContext | None:
	bundle = os.environ.get(CI_CA_VAR, '')

	# Repairing a runner's own root store needs rights a build machine does not always grant, so a
	# deployment may ship the anchors its host chains to. They are added to the system store, not swapped in
	if not bundle or not Path(bundle).is_file():
		return None

	context = ssl.create_default_context()
	context.load_verify_locations(cafile=bundle)
	return context


def ci_opener() -> urllib.request.OpenerDirector:
	return urllib.request.build_opener(
		CiRedirectHandler(),
		urllib.request.HTTPSHandler(context=ci_ssl_context()),
	)


def fetch_url(url: str, target_path: Path) -> None:
	request = ci_request(url)

	with ci_opener().open(request, timeout=DOWNLOAD_TIMEOUT_SEC) as response:
		declared = response.headers.get('Content-Length')
		written = 0

		with target_path.open('wb') as handle:
			while True:
				chunk = response.read(1024 * 1024)
				if not chunk:
					break

				handle.write(chunk)
				written += len(chunk)

		# A dropped connection ends the read instead of raising, and an archive cut in half unpacks into a
		# failure far from its cause
		if declared is not None and declared.isdigit() and written != int(declared):
			raise OSError(f'received {written} of {declared} bytes')


def file_digest(path: Path) -> str:
	digest = hashlib.sha256()

	with path.open('rb') as handle:
		for chunk in iter(lambda: handle.read(1024 * 1024), b''):
			digest.update(chunk)

	return digest.hexdigest()


def upload_url(url: str, source_path: Path) -> None:
	"""Send a file with its length and digest, so a store that checks them refuses a truncated upload."""
	checksum = file_digest(source_path)

	# The body streams from the open file, so it has to be passed at construction: a `data` attached to a
	# finished request is not read, and the upload silently stores nothing
	with source_path.open('rb') as handle:
		request = ci_request(url, data=handle, method='PUT')
		request.add_header('Content-Type', 'application/octet-stream')
		request.add_header('Content-Length', str(source_path.stat().st_size))
		request.add_header('X-Content-SHA256', checksum)
		ci_opener().open(request, timeout=DOWNLOAD_TIMEOUT_SEC).close()


def workspace_cache_url(name: str) -> str:
	base = os.environ.get(WORKSPACE_CACHE_VAR, '').rstrip('/')
	return f'{base}/{name}' if base else ''


def workspace_cache_fetch(name: str, target_path: Path) -> bool:
	"""Take a prepared workspace from the cache, or report that it has to be built.

	A cache that is empty, unreachable or refusing must not fail the job: it exists to make the build
	faster and independent of other people's servers, not to become another way for it to die.
	"""
	url = workspace_cache_url(name)

	if not url:
		return False

	try:
		fetch_url(url, target_path)
		log('Workspace cache hit:', name)
		return True
	except OSError as ex:
		log(f'Workspace cache miss for {name} ({describe_failure(ex)})')
		remove_path_if_exists(target_path)
		return False


def workspace_cache_store(name: str, source_path: Path) -> None:
	url = workspace_cache_url(name)

	if not url:
		return

	try:
		upload_url(url, source_path)
		log('Workspace cache filled:', name)
	except OSError as ex:
		log(f'Workspace cache store failed for {name} ({describe_failure(ex)})')


def workspace_cache_store_tree(name: str, archive_path: Path, source_path: Path, label: str) -> None:
	if not workspace_cache_url(name):
		return

	try:
		log(f'Pack {label} for the workspace cache:', archive_path)
		with tarfile.open(archive_path, 'w:gz', compresslevel=WORKSPACE_CACHE_GZIP_LEVEL) as archive:
			archive.add(source_path, arcname=source_path.name)
		workspace_cache_store(name, archive_path)
	except (OSError, tarfile.TarError) as ex:
		log(f'Workspace cache pack failed for {name} ({describe_failure(ex)})')
	finally:
		remove_path_if_exists(archive_path)


def download_file(url: str, target_path: Path, label: str) -> None:
	source = mirrored_url(url)
	log(f'Download {label}:', source)

	# Release CDNs drop connections when several jobs start at once and every caller here fetches an archive the
	# rest of the job depends on; xwin retries its own downloads, this covers fetching xwin and the Android archives
	for attempt in range(1, DOWNLOAD_RETRY_COUNT + 1):
		try:
			fetch_url(source, target_path)
			return
		except OSError as ex:
			if attempt == DOWNLOAD_RETRY_COUNT:
				raise

			delay = DOWNLOAD_RETRY_DELAY_SEC * attempt
			log(f'Download {label} failed ({describe_failure(ex)}), attempt {attempt}/{DOWNLOAD_RETRY_COUNT}, retry in {delay}s')
			remove_path_if_exists(target_path)
			time.sleep(delay)


def clone_git_repo(target_path: Path, repo_url: str, branch_name: str | None = None, depth: int | None = None, long_paths: bool = False) -> None:
	command: list[object] = ['git']
	if long_paths:
		command.extend(['-c', 'core.longpaths=true'])
	command.extend(['clone', repo_url])
	if depth is not None:
		command.extend(['--depth', str(depth)])
	if branch_name is not None:
		command.extend(['--branch', branch_name])
	command.append(str(target_path))
	# A reset connection mid-clone leaves a partial checkout that git refuses to clone into, so drop it before retrying
	run_with_retry(command, label=f'Clone {repo_url}', on_retry=lambda: remove_path_if_exists(target_path))


def resolve_visual_studio_2022_dev_cmd() -> Path | None:
	if os.name != 'nt':
		return None

	program_files_x86 = os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)')
	vswhere = Path(program_files_x86) / 'Microsoft Visual Studio' / 'Installer' / 'vswhere.exe'
	if not vswhere.exists():
		return None

	try:
		output = subprocess.check_output(
			[
				str(vswhere),
				'-latest',
				'-products',
				'*',
				'-version',
				'[17.0,18.0)',
				'-requires',
				'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
				'-property',
				'installationPath',
			],
			text=True,
			encoding='utf-8',
			errors='replace',
		).strip()
	except (OSError, subprocess.CalledProcessError):
		return None

	if not output:
		return None

	dev_cmd = Path(output) / 'Common7' / 'Tools' / 'VsDevCmd.bat'
	return dev_cmd if dev_cmd.exists() else None


def run_runtime_build(build_args: list[str], runtime_root: Path, *, target_os: str) -> None:
	# Private compilers avoid generator dependency paths retained from deleted runtime checkouts.
	# PowerShell treats -p as an ambiguous script parameter; /p passes through to MSBuild
	property_prefix = '/p:' if os.name == 'nt' else '-p:'
	# Analyzers and generator translations change nothing the runtime publishes, which builds byte-identical without
	# them, and they are much of the library compile time; the runtime's own source build turns analyzers off the same way
	# NuGet audit reads a live advisory feed, so an advisory published after a tag was cut fails the restore of that
	# tag for ever; a pinned tag cannot change the package it names, and the published tree holds CLR assemblies only
	build_args = [*build_args, f'{property_prefix}UseSharedCompilation=false', f'{property_prefix}RunAnalyzers=false', f'{property_prefix}EnableXlfLocalization=false', f'{property_prefix}NuGetAudit=false']
	# Xcode exports TARGETNAME for SetupManagedRuntime; MSBuild reads it as TargetName and gives
	# unrelated runtime projects the same output filename, breaking generators and task publishing
	# The nested runtime selects its own host toolchain. Outer MSBuild search paths may name optional
	# components absent from that toolchain, and Roslyn rejects invalid LIB entries
	# An outer ArtifactsPath makes the SDK collapse the runtime's per-framework output directories
	outer_build_variables = {'artifactspath', 'include', 'lib', 'libpath', 'makeflags', 'mflags', 'targetname'}
	build_env = {name: value for name, value in os.environ.items() if name.casefold() not in outer_build_variables}
	processor_limits = []
	for variable in ('CMAKE_BUILD_PARALLEL_LEVEL', 'DOTNET_PROCESSOR_COUNT'):
		value = build_env.get(variable)
		if not value:
			continue
		try:
			limit = int(value)
		except ValueError:
			raise SystemExit(f'{variable} must be a decimal integer between 1 and 65535') from None
		if not 1 <= limit <= 65535:
			raise SystemExit(f'{variable} must be a decimal integer between 1 and 65535')
		processor_limits.append(limit)
	if processor_limits:
		# Windows MSBuild's default node count ignores the runtime processor override.
		# Its explicit node count accepts no more than 1024
		processor_limit = min(processor_limits)
		build_env['DOTNET_PROCESSOR_COUNT'] = str(processor_limit)
		build_args.append(f'/maxcpucount:{min(processor_limit, 1024)}')
	if target_os in ('ios', 'iossimulator'):
		# Mono supplies the target SDK explicitly; its macOS cross-AOT tools must not inherit that SDK
		build_env.pop('SDKROOT', None)

	if os.name != 'nt':
		# Runtime argument intersections need byte ordering shared by sort and comm
		build_env['LC_ALL'] = 'C'
		# The outer CMake build passes down a make jobserver its nested make cannot join, and the browser
		# subset turns that into a hard error, so the inherited job-control flags are dropped here
		run(['./build.sh', *build_args], cwd=runtime_root, env=build_env)
		return

	wrapper = runtime_root / 'fo-build-runtime.cmd'
	wrapper_lines = ['@echo off']
	vs_dev_cmd = resolve_visual_studio_2022_dev_cmd()
	if vs_dev_cmd is not None:
		wrapper_lines.extend([
			f'call "{vs_dev_cmd}" -no_logo',
			'if errorlevel 1 exit /b %ERRORLEVEL%',
		])
	wrapper_lines.extend([
		f'call "{runtime_root / "build.cmd"}" %*',
		'if errorlevel 1 exit /b %ERRORLEVEL%',
	])
	wrapper.write_text('\n'.join(wrapper_lines) + '\n', encoding='utf-8')

	# Absolute paths, not bare names resolved against the current directory: cmd.exe drops the implicit
	# leading "." from its search path when NoDefaultCurrentDirectoryInExePath is set in the environment
	# (a common Windows hardening setting), and the bare name then fails with "not recognized as an
	# internal or external command" even though cwd is correct
	run(['cmd', '/d', '/c', str(wrapper), *build_args], cwd=runtime_root, env=build_env)


def extract_zip_with_permissions(archive_path: Path, output_dir: Path) -> None:
	with zipfile.ZipFile(archive_path) as archive:
		for member in archive.infolist():
			mode = member.external_attr >> 16
			extracted_path = output_dir / member.filename

			if member.is_dir():
				extracted_path.mkdir(parents=True, exist_ok=True)
				if mode:
					extracted_path.chmod(mode)
				continue

			extracted_path.parent.mkdir(parents=True, exist_ok=True)

			if stat.S_ISLNK(mode) and hasattr(os, 'symlink'):
				if extracted_path.exists() or extracted_path.is_symlink():
					extracted_path.unlink()
				link_target = archive.read(member).decode('utf-8')
				os.symlink(link_target, extracted_path)
				continue

			with archive.open(member) as source, extracted_path.open('wb') as destination:
				shutil.copyfileobj(source, destination)

			if mode:
				extracted_path.chmod(mode)


def extract_tar_safely(archive_path: Path, output_dir: Path) -> None:
	output_root = output_dir.resolve()
	with tarfile.open(archive_path, 'r:*') as archive:
		for member in archive.getmembers():
			member_path = (output_dir / member.name).resolve()
			if member_path != output_root and output_root not in member_path.parents:
				raise tarfile.ExtractError(f'Archive member escapes output directory: {member.name}')
		if hasattr(tarfile, 'data_filter'):
			archive.extractall(output_dir, filter='data')
		else:
			archive.extractall(output_dir)


def restore_workspace_cache_tree(
	cached_path: Path,
	workspace: Path,
	directory_name: str,
	label: str,
	is_complete: Callable[[Path], bool],
) -> bool:
	"""Extract one cache tree in isolation and promote only its expected complete directory."""
	ensure_dir(workspace)
	staging = Path(tempfile.mkdtemp(prefix=f'.{directory_name}-cache-', dir=workspace))
	destination = workspace / directory_name

	try:
		extract_tar_safely(cached_path, staging)
		source = staging / directory_name
		if source.is_symlink() or not is_complete(source):
			log(f'Cached {label} tree is incomplete; preparing it locally')
			return False
		remove_path_if_exists(destination)
		shutil.move(str(source), str(destination))
		return True
	except (OSError, tarfile.TarError) as ex:
		log(f'Cached {label} archive is unusable ({describe_failure(ex)})')
		remove_path_if_exists(destination)
		return False
	finally:
		remove_path_if_exists(cached_path)
		remove_path_if_exists(staging)


def run(cmd: Sequence[object], cwd: str | Path | None = None, env: Mapping[str, str] | None = None) -> None:
	log('Run:', ' '.join(str(part) for part in cmd))
	subprocess.check_call([str(part) for part in cmd], cwd=cwd, env=dict(env) if env is not None else None)


def run_with_retry(
	cmd: Sequence[object],
	cwd: str | Path | None = None,
	env: Mapping[str, str] | None = None,
	*,
	label: str,
	on_retry: Callable[[], None] | None = None,
) -> None:
	# The Android CLI fetches platform zips from the same CDN as download_file and has no retry of its own
	for attempt in range(1, DOWNLOAD_RETRY_COUNT + 1):
		try:
			run(cmd, cwd=cwd, env=env)
			return
		except subprocess.CalledProcessError as ex:
			if attempt == DOWNLOAD_RETRY_COUNT:
				raise

			delay = DOWNLOAD_RETRY_DELAY_SEC * attempt
			log(f'{label} failed (exit {ex.returncode}), attempt {attempt}/{DOWNLOAD_RETRY_COUNT}, retry in {delay}s')
			if on_retry is not None:
				on_retry()
			time.sleep(delay)


def run_capture_text(
	cmd: Sequence[object],
	cwd: str | Path | None = None,
	env: Mapping[str, str] | None = None,
	*,
	log_command: bool = True,
) -> str:
	if log_command:
		log('Run:', ' '.join(str(part) for part in cmd))
	return subprocess.check_output(
		[str(part) for part in cmd],
		cwd=cwd,
		env=dict(env) if env is not None else None,
		text=True,
		encoding='utf-8',
		stderr=subprocess.STDOUT,
	).strip()


def run_with_input(cmd: Sequence[object], input_text: str, cwd: str | Path | None = None, env: Mapping[str, str] | None = None) -> None:
	log('Run:', ' '.join(str(part) for part in cmd))
	subprocess.run(
		[str(part) for part in cmd],
		input=input_text,
		text=True,
		encoding='utf-8',
		cwd=cwd,
		env=dict(env) if env is not None else None,
		stdout=subprocess.DEVNULL,
		check=True,
	)


def run_bash(command: str, cwd: str | Path | None = None, env: Mapping[str, str] | None = None) -> None:
	log('Run:', command)
	subprocess.check_call(['bash', '-lc', command], cwd=cwd, env=dict(env) if env is not None else None)


def resolve_windows_build(platform_name: str) -> tuple[str, str | None]:
	build = WINDOWS_BUILD_BY_PLATFORM.get(platform_name)
	if build is None:
		raise SystemExit(f'Invalid Windows build platform: {platform_name}')
	return build.cmake_arch, build.toolset


def resolve_windows_binary_arch(platform_name: str) -> str:
	build = WINDOWS_BUILD_BY_PLATFORM.get(platform_name)
	return build.binary_arch if build is not None else platform_name


def join_shell_args(args: Iterable[str]) -> str:
	return ' '.join(shlex.quote(arg) for arg in args)


def join_windows_args(args: Iterable[str]) -> str:
	return subprocess.list2cmdline([str(arg) for arg in args])


def discover_windows_ninja() -> str:
	path = shutil.which('ninja')
	if path:
		return path

	program_files_roots = [
		Path(os.environ.get('ProgramFiles', r'C:\Program Files')),
		Path(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)')),
	]

	for root in program_files_roots:
		for candidate in root.glob('Microsoft Visual Studio/*/*/Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja/ninja.exe'):
			if candidate.is_file():
				return str(candidate)

	raise SystemExit('ninja not found; install Ninja or Visual Studio CMake tools')


def discover_ninja() -> str:
	if os.name == 'nt':
		return discover_windows_ninja()

	for name in ('ninja', 'ninja-build'):
		path = shutil.which(name)
		if path:
			return path

	raise SystemExit('ninja not found; install Ninja (the common-packages host feature installs it)')


def run_in_emsdk_env(command: Sequence[str], workspace: Path, cwd: str | Path | None = None, env: Mapping[str, str] | None = None) -> None:
	emscripten_root = workspace / 'emsdk'
	if not emscripten_root.is_dir():
		raise SystemExit(f'Workspace EMSDK is not prepared: {emscripten_root}')

	if os.name == 'nt':
		emscripten_env = emscripten_root / 'emsdk_env.bat'
		if not emscripten_env.is_file():
			raise SystemExit(f'Emscripten environment script not found: {emscripten_env}')
		with tempfile.NamedTemporaryFile('w', suffix='.cmd', delete=False, encoding='utf-8') as script_file:
			script_file.write('@echo off\n')
			script_file.write(f'call "{emscripten_env}" >nul\n')
			script_file.write('if errorlevel 1 exit /b %errorlevel%\n')
			script_file.write(f'{join_windows_args(command)}\n')
			temp_script = Path(script_file.name)
		try:
			run(['cmd', '/d', '/c', str(temp_script)], cwd=cwd, env=env)
		finally:
			temp_script.unlink(missing_ok=True)
	else:
		emscripten_env = emscripten_root / 'emsdk_env.sh'
		if not emscripten_env.is_file():
			raise SystemExit(f'Emscripten environment script not found: {emscripten_env}')
		full_command = f'source "{emscripten_env}" >/dev/null && {join_shell_args(str(part) for part in command)}'
		run_bash(full_command, cwd=cwd, env=env)


def build_toolset_version() -> str:
	# Derived from the configure flags so a tree prepared before a flag change is invalidated: a stale
	# cache value the project no longer produces (FO_BUILD_ASCOMPILER before the managed switch) breaks configure
	digest = hashlib.sha256('\n'.join(toolset_flag_args()).encode('utf-8')).hexdigest()[:8]
	return f'v2-{os.name}-{digest}'


def build_emscripten_version(env: Mapping[str, str]) -> str:
	version = env.get('FO_EMSCRIPTEN_VERSION', '')
	if not version:
		raise SystemExit('FO_EMSCRIPTEN_VERSION is not configured')
	return version


def build_emscripten_workspace_cache_name(env: Mapping[str, str]) -> str:
	identity = f'{build_emscripten_version(env)}-{sys.platform}-{platform.machine()}'.lower()
	safe_identity = re.sub(r'[^a-z0-9._-]+', '-', identity)
	return f'emscripten-{safe_identity}.tar.gz'


def build_android_ndk_version(env: Mapping[str, str]) -> str:
	version = env.get('FO_ANDROID_NDK_VERSION', '')
	if not version:
		raise SystemExit('FO_ANDROID_NDK_VERSION is not configured')
	return version


def build_android_ndk_workspace_version(env: Mapping[str, str]) -> str:
	return f'{build_android_ndk_version(env)}-{resolve_android_ndk_host_tag()}'


def build_android_ndk_archive_name(env: Mapping[str, str]) -> str:
	return f'{build_android_ndk_version(env)}-{resolve_android_ndk_host_tag()}.zip'


def build_android_sdk_version(env: Mapping[str, str]) -> str:
	version = env.get('FO_ANDROID_SDK_VERSION', '')
	if not version:
		raise SystemExit('FO_ANDROID_SDK_VERSION is not configured')
	return version


def build_android_sdk_archive_name(env: Mapping[str, str]) -> str:
	version = build_android_sdk_version(env)
	return f'commandlinetools-{resolve_android_sdk_host_tag()}-{version}_latest.zip'


def build_dotnet_version(env: Mapping[str, str]) -> str:
	version = env.get('FO_DOTNET_RUNTIME', '')
	if not version:
		raise SystemExit('FO_DOTNET_RUNTIME is not configured')
	return version


def build_xwin_version(env: Mapping[str, str]) -> str:
	version = env.get('FO_XWIN_VERSION', '')
	if not version:
		raise SystemExit('FO_XWIN_VERSION is not configured (Engine/ThirdParty/xwin missing?)')
	return version


def build_xwin_workspace_version(env: Mapping[str, str]) -> str:
	return f'{build_xwin_version(env)}-{"-".join(XWIN_SPLAT_ARCHES)}'


def build_wix_version(env: Mapping[str, str]) -> str:
	version = env.get('FO_WIX_VERSION', '')
	if not re.fullmatch(r'\d+\.\d+\.\d+', version):
		raise SystemExit('FO_WIX_VERSION is not configured (Engine/ThirdParty/wix missing or invalid)')
	return version


def build_wix_workspace_version(env: Mapping[str, str]) -> str:
	return build_wix_version(env)


def build_wix_download_spec(env: Mapping[str, str]) -> tuple[str, str]:
	version = build_wix_version(env)
	major, minor, patch = version.split('.')
	tag = f'wix{major}{minor}{patch}rtm'
	archive_name = f'wix{major}{minor}-binaries.zip'
	return archive_name, f'https://github.com/wixtoolset/wix3/releases/download/{tag}/{archive_name}'


def discover_clang_version(executable: str = f'clang++-{CLANG_MAJOR}') -> str:
	clang = shutil.which(executable) or f'/usr/bin/{executable}'
	try:
		output = run_capture_text([clang, '--version'])
	except (FileNotFoundError, subprocess.CalledProcessError) as ex:
		raise SystemExit(f'{executable} not found; install clang-{CLANG_MAJOR} before preparing MSan libc++') from ex

	match = CLANG_VERSION_RE.search(output)
	if not match:
		raise SystemExit(f'Unable to parse {executable} version from: {output.splitlines()[0] if output else "<empty>"}')
	return match.group(1)


def build_msan_libcxx_version(env: Mapping[str, str]) -> str:
	_ = env
	return f'clang-{discover_clang_version()}-msan-libcxx-v2'


def workspace_version_marker(workspace: Path, part_name: str) -> Path:
	return workspace / f'{part_name}-version.txt'


def is_workspace_part_ready(workspace: Path, part_name: str, version: str) -> bool:
	return read_first_line(workspace_version_marker(workspace, part_name)) == version


def mark_workspace_part_ready(workspace: Path, part_name: str, version: str) -> None:
	workspace_version_marker(workspace, part_name).write_text(version + '\n', encoding='utf-8')


def ensure_workspace_part(
	workspace: Path,
	part_name: str,
	version: str,
	check_only: bool,
	action: Callable[[Mapping[str, str]], None],
	env: Mapping[str, str],
	) -> None:
	if is_workspace_part_ready(workspace, part_name, version):
		log(f'Workspace part {part_name} is ready ({version})')
		return

	if check_only:
		raise SystemExit(f'Workspace part {part_name} is not ready ({version})')

	log(f'Prepare workspace part {part_name} ({version})')
	action(env)
	mark_workspace_part_ready(workspace, part_name, version)


def run_marker_step(marker_path: Path, action_name: str, action: Callable[[], None]) -> None:
	if marker_path.exists():
		return
	log(action_name)
	action()
	marker_path.touch()


def reset_marker(marker_path: Path) -> None:
	remove_path_if_exists(marker_path)


def ensure_directory_link(link_path: Path, target_path: str | Path) -> None:
	if link_path.exists():
		return
	if os.name == 'nt':
		run(['cmd', '/c', 'mklink', '/d', str(link_path), str(target_path)])
	else:
		link_path.symlink_to(Path(target_path), target_is_directory=True)


def upload_codecov(build_dir: Path, token: str) -> None:
	codecov_path = build_dir / 'codecov'
	reset_marker(codecov_path)
	run(['curl', '-Os', 'https://uploader.codecov.io/latest/linux/codecov'], cwd=build_dir)
	codecov_path.chmod(codecov_path.stat().st_mode | 0o111)
	run([str(codecov_path), '-t', token, '--gcov'], cwd=build_dir)


def ensure_llvm_apt_source(workspace: Path, major: int, check_only: bool) -> None:
	# apt.llvm.org keeps one repository per Clang major. Idempotent — llvm.sh detects an
	# existing sources.list entry and reuses it
	part_name = f'llvm-apt-source-{major}'
	marker_version = '1'
	if is_workspace_part_ready(workspace, part_name, marker_version):
		return
	if check_only:
		raise SystemExit(f'Workspace part {part_name} is not ready ({marker_version})')

	ensure_dir(workspace)
	# The installer lists the majors it knows, so a copy kept from an earlier major may reject a later one
	llvm_sh = workspace / f'llvm-installer-{major}.sh'
	if not llvm_sh.exists():
		download_file('https://apt.llvm.org/llvm.sh', llvm_sh, 'LLVM installer')
		llvm_sh.chmod(llvm_sh.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)

	sudo_prefix = [] if is_running_as_root() else ['sudo']
	run([*sudo_prefix, 'bash', str(llvm_sh), str(major)])
	mark_workspace_part_ready(workspace, part_name, marker_version)


def install_linux_packages(group_name: str, workspace: Path, check_only: bool) -> None:
	version, packages = LINUX_PACKAGE_GROUPS[group_name]
	if is_workspace_part_ready(workspace, group_name, version):
		log(f'Workspace part {group_name} is ready ({version})')
		return

	if check_only:
		raise SystemExit(f'Workspace part {group_name} is not ready ({version})')

	if not shutil.which('apt-get'):
		raise SystemExit('Please use a Debian/Ubuntu host with apt-get available')
	if not is_running_as_root() and not shutil.which('sudo'):
		raise SystemExit('Please install sudo or run the preparation script as root')

	for major in sorted({major for major in map(resolve_llvm_apt_source_major, packages) if major is not None}):
		ensure_llvm_apt_source(workspace, major, check_only)

	package_manager = ['apt-get', '-qq', '-y', '-o', 'DPkg::Lock::Timeout=-1']
	if not is_running_as_root():
		package_manager.insert(0, 'sudo')
	log(f'Install Linux package group {group_name}')
	run([*package_manager, 'update'])
	for package_name in packages:
		log('Install', package_name)
		run([*package_manager, 'install', package_name])
	mark_workspace_part_ready(workspace, group_name, version)


_LLVM_VERSIONED_RE = re.compile(r'-(\d+)$')


def resolve_llvm_apt_source_major(package_name: str) -> int | None:
	# Any package ending in -<digits> coming from LLVM-versioned apt set
	# (clang-20, llvm-20, lld-20, clang-tools-20, ...) needs apt.llvm.org
	match = _LLVM_VERSIONED_RE.search(package_name)
	if not match:
		return None
	major = int(match.group(1))
	if major < 19 or package_name[:match.start()] not in {'clang', 'clang-format', 'clang-tools', 'clang-tidy', 'lld', 'lldb', 'llvm'}:
		return None
	return major


def reset_build_dir(build_dir: Path) -> None:
	if build_dir.exists():
		remove_tree(build_dir)
	ensure_dir(build_dir)


def make_output_path_cmake_args(output_path: str, binary_output_postfix: str = '') -> list[str]:
	args = [f'-DFO_OUTPUT_PATH={to_cmake_path(output_path)}']
	if binary_output_postfix:
		args.append(f'-DFO_BINARY_OUTPUT_POSTFIX={binary_output_postfix}')
	return args


def toolset_flag_args(config_name: str | None = None) -> list[str]:
	return build_flag_args('toolset', config=config_name)


def make_toolset_cmake_args(output_path: str, config_name: str | None = None, binary_output_postfix: str = '') -> list[str]:
	return [*make_output_path_cmake_args(output_path, binary_output_postfix), *toolset_flag_args(config_name)]


def prepare_toolset_workspace(env: Mapping[str, str]) -> None:
	output = env['FO_OUTPUT']
	binary_output_postfix = env.get('FO_BINARY_OUTPUT_POSTFIX', '')
	project_root = env['FO_PROJECT_ROOT']
	build_dir = resolve_toolset_build_dir(env)
	reset_build_dir(build_dir)

	if os.name == 'nt':
		# No explicit -G: let CMake pick the newest installed Visual Studio (same as
		# make_windows_configure_cmd), so the toolset workspace follows the box's VS version
		run([
			'cmake',
			'-A',
			'x64',
			*make_toolset_cmake_args(output, binary_output_postfix=binary_output_postfix),
			to_cmake_path(project_root),
		], cwd=build_dir)
		return

	build_env = make_linux_build_env()
	configure_cmd = make_unix_makefiles_configure_cmd(*make_toolset_cmake_args(output, config_name='Release', binary_output_postfix=binary_output_postfix), project_root)
	run(configure_cmd, cwd=build_dir, env=build_env)


def run_emsdk_command(emsdk_root: Path, *args: str) -> None:
	if os.name == 'nt':
		command = [sys.executable, emsdk_root / 'emsdk.py', *args]
		run(command, cwd=emsdk_root)
	else:
		run([emsdk_root / 'emsdk', *args], cwd=emsdk_root)


def is_emscripten_workspace_complete(emsdk_root: Path) -> bool:
	environment_script = 'emsdk_env.bat' if os.name == 'nt' else 'emsdk_env.sh'
	return all(path.is_file() for path in (
		emsdk_root / '.emscripten',
		emsdk_root / environment_script,
		emsdk_root / 'upstream' / 'emscripten' / 'emcc.py',
	))


def restore_emscripten_workspace_cache(cached_path: Path, workspace: Path, emsdk_root: Path) -> bool:
	return restore_workspace_cache_tree(
		cached_path,
		workspace,
		emsdk_root.name,
		'Emscripten SDK',
		is_emscripten_workspace_complete,
	)


def prepare_emscripten_workspace(env: Mapping[str, str]) -> None:
	workspace = Path(env['FO_WORKSPACE'])
	emsdk_root = workspace / 'emsdk'
	remove_path_if_exists(emsdk_root)
	ensure_dir(workspace)
	cached_name = build_emscripten_workspace_cache_name(env)
	cached_path = workspace / cached_name

	if workspace_cache_fetch(cached_name, cached_path):
		log('Unpack cached Emscripten SDK:', cached_path)
		if restore_emscripten_workspace_cache(cached_path, workspace, emsdk_root):
			return

	clone_git_repo(emsdk_root, 'https://github.com/emscripten-core/emsdk.git')
	run_emsdk_command(emsdk_root, 'list')
	version = build_emscripten_version(env)
	run_emsdk_command(emsdk_root, 'install', '--build=Release', '--shallow', version)
	run_emsdk_command(emsdk_root, 'activate', '--build=Release', version)
	if not is_emscripten_workspace_complete(emsdk_root):
		raise SystemExit(f'Emscripten workspace is incomplete after activation: {emsdk_root}')
	workspace_cache_store_tree(cached_name, cached_path, emsdk_root, 'Emscripten SDK')


def prepare_android_ndk_workspace(env: Mapping[str, str]) -> None:
	workspace = Path(env['FO_WORKSPACE'])
	version = build_android_ndk_version(env)
	archive_name = build_android_ndk_archive_name(env)
	archive_path = workspace / archive_name
	ndk_source_dir = workspace / version
	ndk_target_dir = workspace / 'android-ndk'

	remove_path_if_exists(archive_path)
	remove_path_if_exists(ndk_source_dir)
	remove_path_if_exists(ndk_target_dir)

	url = f'https://dl.google.com/android/repository/{archive_name}'
	download_file(url, archive_path, 'Android NDK')
	log('Unpack Android NDK:', archive_path)
	extract_zip_with_permissions(archive_path, workspace)
	shutil.move(str(ndk_source_dir), str(ndk_target_dir))
	remove_path_if_exists(archive_path)


def prepare_android_sdk_workspace(env: Mapping[str, str]) -> None:
	workspace = Path(env['FO_WORKSPACE'])
	archive_name = build_android_sdk_archive_name(env)
	archive_path = workspace / archive_name
	android_sdk_root = workspace / 'android-sdk'
	extract_root = workspace / 'android-sdk-extract'
	cmdline_tools_root = android_sdk_root / 'cmdline-tools'
	cmdline_tools_latest = cmdline_tools_root / 'latest'

	remove_path_if_exists(archive_path)
	remove_path_if_exists(extract_root)
	remove_path_if_exists(android_sdk_root)
	ensure_dir(cmdline_tools_root)

	url = f'https://dl.google.com/android/repository/{archive_name}'
	download_file(url, archive_path, 'Android SDK Command-line Tools')
	log('Unpack Android SDK Command-line Tools:', archive_path)
	extract_zip_with_permissions(archive_path, extract_root)

	shutil.move(str(extract_root / 'cmdline-tools'), str(cmdline_tools_latest))
	remove_path_if_exists(extract_root)
	remove_path_if_exists(archive_path)

	android_cli = resolve_android_cli(cmdline_tools_latest)

	sdk_env = os.environ.copy()
	sdk_env['ANDROID_HOME'] = str(android_sdk_root)
	sdk_env['ANDROID_SDK_ROOT'] = str(android_sdk_root)

	run_with_retry(
		[
			android_cli,
			'--no-metrics',
			f'--sdk={android_sdk_root}',
			'sdk',
			'install',
			*ANDROID_REQUIRED_SDK_PACKAGES,
		],
		env=sdk_env,
		label='Android SDK packages',
		on_retry=lambda: remove_path_if_exists(android_sdk_root / '.temp'),
	)


def resolve_android_cli(cmdline_tools_latest: Path) -> Path:
	bin_dir = cmdline_tools_latest / 'bin'
	candidates = [bin_dir / 'android']
	if os.name == 'nt':
		candidates.insert(0, bin_dir / 'android.exe')
	for candidate in candidates:
		if candidate.is_file():
			return candidate
	raise SystemExit('Android CLI not found after extraction: ' + ', '.join(str(candidate) for candidate in candidates))


def prepare_dotnet_workspace(env: Mapping[str, str]) -> None:
	workspace = Path(env['FO_WORKSPACE'])
	dotnet_root = workspace / 'dotnet'
	ensure_empty_dir(dotnet_root)
	clone_git_repo(dotnet_root / 'runtime', 'https://github.com/dotnet/runtime.git', branch_name=build_dotnet_version(env), depth=1)


def run_xwin_splat(xwin_binary: Path, arch: str, output_dir: Path) -> None:
	log(f'Splat MSVC SDK with xwin ({arch}) into:', output_dir)
	run([
		str(xwin_binary),
		'--accept-license',
		'--http-retry', XWIN_HTTP_RETRY_COUNT,
		'--arch', arch,
		'splat',
		'--output', str(output_dir),
	])


def copy_xwin_arch_libraries(source_root: Path, target_root: Path, arch: str) -> None:
	for lib_parent_dir in XWIN_ARCH_LIB_PARENT_DIRS:
		source_dir = source_root / lib_parent_dir / arch
		if not source_dir.is_dir():
			raise SystemExit(f'xwin splat output for {arch} is missing {source_dir.relative_to(source_root)}')

		target_dir = target_root / lib_parent_dir / arch
		remove_path_if_exists(target_dir)
		ensure_dir(target_dir.parent)
		shutil.copytree(source_dir, target_dir, symlinks=True)


def is_xwin_workspace_complete(xwin_root: Path) -> bool:
	return (xwin_root / 'crt').is_dir() and (xwin_root / 'sdk').is_dir()


def prepare_xwin_workspace(env: Mapping[str, str]) -> None:
	workspace = Path(env['FO_WORKSPACE'])
	version = build_xwin_version(env)
	archive_name = f'xwin-{version}-x86_64-unknown-linux-musl.tar.gz'
	archive_path = workspace / archive_name
	extract_root = workspace / 'xwin-extract'
	xwin_tool_dir = workspace / 'xwin-tool'
	xwin_splat_dir = workspace / 'xwin'
	xwin_extra_splat_dir = workspace / 'xwin-extra'

	remove_path_if_exists(archive_path)
	remove_path_if_exists(extract_root)
	remove_path_if_exists(xwin_tool_dir)
	remove_path_if_exists(xwin_splat_dir)
	remove_path_if_exists(xwin_extra_splat_dir)
	ensure_dir(workspace)

	# xwin fetches the SDK packages from Microsoft itself, so mirroring our own downloads does not cover it.
	# What is cached instead is its result: the splat tree, keyed by the tool version and the arches in it
	cached_name = f'xwin-{build_xwin_workspace_version(env)}.tar.gz'
	cached_path = workspace / cached_name

	if workspace_cache_fetch(cached_name, cached_path):
		log('Unpack cached MSVC SDK:', cached_path)
		if restore_workspace_cache_tree(
			cached_path,
			workspace,
			xwin_splat_dir.name,
			'MSVC SDK',
			is_xwin_workspace_complete,
		):
			return

	url = f'https://github.com/Jake-Shadle/xwin/releases/download/{version}/{archive_name}'
	download_file(url, archive_path, 'xwin')
	log('Unpack xwin:', archive_path)
	with tarfile.open(archive_path, 'r:gz') as archive:
		archive.extractall(extract_root)
	remove_path_if_exists(archive_path)

	extracted_subdirs = [child for child in extract_root.iterdir() if child.is_dir()]
	if len(extracted_subdirs) != 1:
		raise SystemExit(f'Unexpected xwin archive layout: {extracted_subdirs}')
	shutil.move(str(extracted_subdirs[0]), str(xwin_tool_dir))
	remove_path_if_exists(extract_root)
	xwin_binary = xwin_tool_dir / 'xwin'
	xwin_binary.chmod(xwin_binary.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)

	run_xwin_splat(xwin_binary, XWIN_SPLAT_ARCHES[0], xwin_splat_dir)
	for arch in XWIN_SPLAT_ARCHES[1:]:
		arch_splat_dir = xwin_extra_splat_dir / arch
		run_xwin_splat(xwin_binary, arch, arch_splat_dir)
		copy_xwin_arch_libraries(arch_splat_dir, xwin_splat_dir, arch)
	remove_path_if_exists(xwin_extra_splat_dir)

	workspace_cache_store_tree(cached_name, cached_path, xwin_splat_dir, 'MSVC SDK')


def prepare_wix_workspace(env: Mapping[str, str]) -> None:
	if os.name != 'nt':
		raise SystemExit('The workspace-local WiX v3 toolset is only used on Windows hosts; POSIX packaging uses wixl')

	workspace = Path(env['FO_WORKSPACE'])
	wix_root = workspace / 'wix3'
	archive_name, url = build_wix_download_spec(env)
	archive_path = workspace / archive_name

	remove_path_if_exists(archive_path)
	remove_path_if_exists(wix_root)
	ensure_dir(workspace)
	download_file(url, archive_path, 'WiX Toolset v3')

	log('Unpack WiX Toolset v3:', archive_path)
	extract_zip_with_permissions(archive_path, wix_root)
	remove_path_if_exists(archive_path)

	missing = [name for name in ('candle.exe', 'light.exe', 'WixUIExtension.dll') if not (wix_root / name).is_file()]
	if missing:
		remove_path_if_exists(wix_root)
		raise SystemExit('Unexpected WiX Toolset archive layout; missing: ' + ', '.join(missing))


def prepare_msan_libcxx_workspace(env: Mapping[str, str]) -> None:
	if os.name == 'nt':
		raise SystemExit('MSan libc++ can only be prepared on Linux/Clang hosts')

	workspace = Path(env['FO_WORKSPACE'])
	clang_version = discover_clang_version()
	archive_name = f'llvm-project-{clang_version}.src.tar.xz'
	archive_path = workspace / archive_name
	source_dir = workspace / f'llvm-project-{clang_version}.src'
	build_dir = workspace / f'msan-libcxx-build-{clang_version}'
	install_dir = resolve_msan_libcxx_root(env)
	runtime_ignorelist = Path(env['FO_ENGINE_ROOT']) / 'BuildTools' / 'sanitizers' / 'msan-runtime-ignorelist.txt'

	ensure_dir(workspace)
	if not archive_path.is_file():
		url = f'https://github.com/llvm/llvm-project/releases/download/llvmorg-{clang_version}/{archive_name}'
		download_file(url, archive_path, 'LLVM project sources')

	if not source_dir.is_dir():
		remove_path_if_exists(source_dir)
		log('Unpack LLVM project sources:', archive_path)
		extract_tar_safely(archive_path, workspace)
	if not (source_dir / 'runtimes').is_dir():
		raise SystemExit(f'Unexpected LLVM source archive layout: {source_dir / "runtimes"} not found')

	ensure_empty_dir(build_dir)
	ensure_empty_dir(install_dir)

	build_env = make_linux_build_env('clang')
	configure_cmd = [
		'cmake',
		'-G', 'Unix Makefiles',
		'-S', to_cmake_path(source_dir / 'runtimes'),
		'-B', to_cmake_path(build_dir),
		f'-DCMAKE_C_COMPILER=/usr/bin/clang-{CLANG_MAJOR}',
		f'-DCMAKE_CXX_COMPILER=/usr/bin/clang++-{CLANG_MAJOR}',
		'-DCMAKE_BUILD_TYPE=Release',
		f'-DCMAKE_C_FLAGS=-fsanitize-ignorelist={to_cmake_path(runtime_ignorelist)}',
		f'-DCMAKE_CXX_FLAGS=-fsanitize-ignorelist={to_cmake_path(runtime_ignorelist)}',
		f'-DCMAKE_INSTALL_PREFIX={to_cmake_path(install_dir)}',
		'-DLLVM_ENABLE_RUNTIMES=libcxx;libcxxabi;libunwind',
		'-DLLVM_USE_SANITIZER=Memory',
		'-DLLVM_ENABLE_ASSERTIONS=OFF',
		'-DLLVM_INCLUDE_DOCS=OFF',
		'-DLLVM_INCLUDE_TESTS=OFF',
		'-DLIBCXX_ENABLE_SHARED=ON',
		'-DLIBCXX_ENABLE_STATIC=ON',
		'-DLIBCXX_ENABLE_WERROR=OFF',
		'-DLIBCXXABI_ENABLE_SHARED=ON',
		'-DLIBCXXABI_ENABLE_STATIC=ON',
		'-DLIBCXXABI_ENABLE_WERROR=OFF',
		'-DLIBCXXABI_USE_LLVM_UNWINDER=ON',
		'-DLIBUNWIND_ENABLE_SHARED=ON',
		'-DLIBUNWIND_ENABLE_STATIC=ON',
		'-DLIBUNWIND_ENABLE_WERROR=OFF',
	]
	run(configure_cmd, env=build_env)
	run_cmake_target(build_dir, 'Release', 'install', env=build_env)


def prepare_workspace(parts: Sequence[str], check_only: bool, env: Mapping[str, str]) -> None:
	workspace = Path(env['FO_WORKSPACE'])
	output = Path(env['FO_OUTPUT'])
	ensure_dir(workspace)
	ensure_dir(output)

	part_versions: dict[str, Callable[[], str]] = {
		'toolset': build_toolset_version,
		'emscripten': lambda: build_emscripten_version(env),
		'android-sdk': lambda: build_android_sdk_version(env),
		'android-ndk': lambda: build_android_ndk_workspace_version(env),
		'dotnet': lambda: build_dotnet_version(env),
		'xwin': lambda: build_xwin_workspace_version(env),
		'wix': lambda: build_wix_workspace_version(env),
		'msan-libcxx': lambda: build_msan_libcxx_version(env),
	}
	part_actions = {
		'toolset': prepare_toolset_workspace,
		'emscripten': prepare_emscripten_workspace,
		'android-sdk': prepare_android_sdk_workspace,
		'android-ndk': prepare_android_ndk_workspace,
		'dotnet': prepare_dotnet_workspace,
		'xwin': prepare_xwin_workspace,
		'wix': prepare_wix_workspace,
		'msan-libcxx': prepare_msan_libcxx_workspace,
	}

	for part_name in parts:
		ensure_workspace_part(workspace, part_name, part_versions[part_name](), check_only, part_actions[part_name], env)


def has_feature(features: Sequence[str], *names: str) -> bool:
	return any(feature in names for feature in features)


HOST_DEFAULT_FEATURES = {
	'linux': ['all'],
	'windows': ['toolset'],
	'macos': [],
}

LINUX_FEATURE_PACKAGE_GROUPS = {
	'common-packages': ['common-packages'],
	'linux-packages': ['linux-packages'],
	'web-packages': ['web-packages'],
	'android-packages': ['android-packages'],
	'windows-cross-packages': ['windows-cross-packages'],
	'msi-packages': ['msi-packages'],
	'newest-clang-packages': ['newest-clang-packages'],
	'all-packages': ['linux-packages', 'web-packages', 'android-packages', 'windows-cross-packages', 'msi-packages'],
}

HOST_FEATURE_WORKSPACE_PARTS = {
	'linux': {
		'toolset': ['toolset'],
		'web': ['emscripten'],
		'android-arm32': ['android-sdk', 'android-ndk'],
		'android-arm64': ['android-sdk', 'android-ndk'],
		'android-x86': ['android-sdk', 'android-ndk'],
		'dotnet': ['dotnet'],
		'windows-cross': ['xwin'],
		'msan-libcxx': ['msan-libcxx'],
		'all': ['toolset', 'emscripten', 'android-sdk', 'android-ndk', 'dotnet', 'xwin'],
	},
	'windows': {
		'toolset': ['toolset'],
		'web': ['emscripten'],
		'wix': ['wix'],
		'all': ['toolset', 'emscripten', 'wix'],
	},
	'macos': {},
}

HOST_FEATURE_PACKAGE_GROUPS: dict[str, Mapping[str, Sequence[str]]] = {
	'linux': LINUX_FEATURE_PACKAGE_GROUPS,
	'windows': {},
	'macos': {},
}


def list_host_features(host_name: str) -> list[str]:
	return [*HOST_FEATURE_PACKAGE_GROUPS[host_name], *HOST_FEATURE_WORKSPACE_PARTS[host_name]]


def list_all_host_features() -> list[str]:
	features: list[str] = []
	for host_name in HOST_FEATURE_WORKSPACE_PARTS:
		extend_unique(features, list_host_features(host_name))
	return features


def describe_host_features(host_name: str) -> str:
	features = list_host_features(host_name)
	if not features:
		return f'{host_name} accepts no features; prepare-host-workspace {host_name} only runs the host check'
	return f'{host_name} accepts {", ".join(features)} (default: {", ".join(HOST_DEFAULT_FEATURES[host_name])})'


def describe_unsupported_host_features(host_name: str, features: Sequence[str]) -> str:
	host_features = list_host_features(host_name)
	unsupported = [feature for feature in features if feature not in host_features]
	if not unsupported:
		return ''
	return f'prepare-host-workspace {host_name} does not support {", ".join(unsupported)}: {describe_host_features(host_name)}'


def resolve_selected_features(host_name: str, features: Sequence[str]) -> list[str]:
	selected = list(features)
	if selected:
		return selected
	default_features = HOST_DEFAULT_FEATURES.get(host_name)
	if default_features is None:
		raise SystemExit(f'Unsupported host workspace preparation: {host_name}')
	return list(default_features)


def extend_unique(values: list[str], new_values: Sequence[str]) -> None:
	for value in new_values:
		if value not in values:
			values.append(value)


def resolve_feature_values(selected: Sequence[str], feature_map: Mapping[str, Sequence[str]]) -> list[str]:
	resolved: list[str] = []
	for feature_name, values in feature_map.items():
		if has_feature(selected, feature_name):
			extend_unique(resolved, values)
	return resolved


def prepare_linux_host_workspace(selected: Sequence[str], workspace: Path, check_only: bool, env: Mapping[str, str]) -> None:
	package_groups = resolve_feature_values(selected, LINUX_FEATURE_PACKAGE_GROUPS)
	if package_groups:
		install_linux_packages('common-packages', workspace, check_only)
		for package_group in package_groups:
			if package_group != 'common-packages':
				install_linux_packages(package_group, workspace, check_only)

	parts = resolve_feature_values(selected, HOST_FEATURE_WORKSPACE_PARTS['linux'])
	if parts:
		prepare_workspace(parts, check_only, env)


def prepare_windows_host_workspace(selected: Sequence[str], workspace: Path, check_only: bool, env: Mapping[str, str]) -> None:
	_ = workspace
	parts = resolve_feature_values(selected, HOST_FEATURE_WORKSPACE_PARTS['windows'])
	if parts:
		prepare_workspace(parts, check_only, env)


def prepare_macos_host_workspace(selected: Sequence[str], workspace: Path, check_only: bool, env: Mapping[str, str]) -> None:
	_ = selected, workspace, check_only, env


HOST_WORKSPACE_PREPARERS: dict[str, Callable[[Sequence[str], Path, bool, Mapping[str, str]], None]] = {
	'linux': prepare_linux_host_workspace,
	'windows': prepare_windows_host_workspace,
	'macos': prepare_macos_host_workspace,
}


def prepare_host_workspace(host_name: str, features: Sequence[str], check_only: bool, env: Mapping[str, str]) -> None:
	workspace = Path(env['FO_WORKSPACE'])
	output = Path(env['FO_OUTPUT'])
	ensure_dir(workspace)
	ensure_dir(output)

	issues = check_host_tools(host_name)
	if issues:
		for issue in issues:
			print(issue, flush=True)
		raise SystemExit(1)

	selected = resolve_selected_features(host_name, features)
	host_preparer = HOST_WORKSPACE_PREPARERS.get(host_name)
	if host_preparer is None:
		raise SystemExit(f'Unsupported host workspace preparation: {host_name}')
	host_preparer(selected, workspace, check_only, env)


def repair_checkout_case(check_only: bool, env: Mapping[str, str]) -> None:
	"""Realign working-tree entry names with the names git tracks.

	A case-only rename is recorded correctly in the index, but on a case-insensitive filesystem git
	only rewrites file names - an already existing directory keeps its old spelling forever. Every
	reused checkout therefore serves the stale name, while resource and include lookups are
	case-sensitive, so the drift surfaces much later as a file that sits on disk yet is reported as
	missing. Long-lived checkouts on self-hosted Windows runners are the usual victim; a fresh clone
	never reproduces it.
	"""
	project_root = Path(env['FO_PROJECT_ROOT'])
	expected_names, conflicts = collect_tracked_entry_names(list_git_tracked_paths(project_root))

	if conflicts:
		for conflict in conflicts:
			log('Tracked path is checked in under more than one spelling:', conflict)

		raise SystemExit('Case-conflicting tracked paths have to be fixed in the repository')

	drifted = realign_entry_names(project_root, expected_names, check_only)

	if drifted == 0:
		log('Checkout entry names match the git index')
		return

	if check_only:
		raise SystemExit(f'Checkout case drifted from the git index in {drifted} entries')

	log(f'Realigned {drifted} checkout entries with the git index')


def list_git_tracked_paths(repo_root: Path) -> list[str]:
	output = run_capture_text(['git', 'ls-files', '-z', '--recurse-submodules'], cwd=repo_root, log_command=False)
	return [tracked_path for tracked_path in output.split('\0') if tracked_path]


def collect_tracked_entry_names(tracked_paths: Sequence[str]) -> tuple[dict[str, dict[str, str]], list[str]]:
	expected_names: dict[str, dict[str, str]] = {}
	conflicts: list[str] = []

	for tracked_path in tracked_paths:
		parts = tracked_path.split('/')

		for index, part in enumerate(parts):
			parent = '/'.join(parts[:index])
			siblings = expected_names.setdefault(parent, {})
			tracked_name = siblings.setdefault(part.lower(), part)

			if tracked_name != part:
				conflict = f'{parent}/{tracked_name} and {parent}/{part}' if parent else f'{tracked_name} and {part}'

				if conflict not in conflicts:
					conflicts.append(conflict)

	return expected_names, conflicts


def realign_entry_names(repo_root: Path, expected_names: Mapping[str, Mapping[str, str]], check_only: bool) -> int:
	drifted = 0

	for parent in sorted(expected_names, key=lambda path: (path.count('/'), path)):
		parent_dir = repo_root / parent if parent else repo_root

		if not parent_dir.is_dir():
			continue

		siblings = expected_names[parent]

		for entry_name in sorted(os.listdir(parent_dir)):
			tracked_name = siblings.get(entry_name.lower())

			if tracked_name is None or tracked_name == entry_name:
				continue

			log('Checkout case drift:', f'{parent}/{entry_name}' if parent else entry_name, '->', tracked_name)
			drifted += 1

			if not check_only:
				os.rename(parent_dir / entry_name, parent_dir / tracked_name)

	return drifted


def resolve_build_hash(env: Mapping[str, str]) -> str:
	project_root = Path(env['FO_PROJECT_ROOT'])
	build_hash = run_capture_text(['git', 'rev-parse', 'HEAD'], cwd=project_root)
	assert build_hash, 'git rev-parse HEAD returned empty hash'
	return build_hash


def package_web_debug(env: Mapping[str, str], devname: str, configs: Sequence[str]) -> None:
	for config in configs:
		_package_web_debug_config(env, devname, config)


def _package_web_debug_config(env: Mapping[str, str], devname: str, config: str) -> None:
	import foconfig

	project_root = Path(env['FO_PROJECT_ROOT'])
	output_root_input = Path(env['FO_OUTPUT'])
	output_root = resolve_web_debug_root(env)
	package_script = resolve_buildtools_path(env, 'package.py')
	build_hash = resolve_build_hash(env)
	input_roots = [output_root_input, project_root]

	fomain_path = discover_fomain(project_root)
	fomain = foconfig.ConfigParser()
	fomain.loadFromFile(fomain_path)
	nicename = fomain.mainSection().getStr('Common.GameName')

	command = [
		sys.executable,
		str(package_script),
		'-maincfg',
		str(fomain_path),
		'-buildhash',
		build_hash,
		'-devname',
		devname,
		'-nicename',
		nicename,
		'-target',
		'Client',
		'-platform',
		'Web',
		'-arch',
		'wasm',
		'-pack',
		'Raw+WebServer',
		'-config',
		config,
		'-resource-pack-compress-level',
		'1',
		'-output',
		str(output_root),
	]
	for input_root in input_roots:
		command.extend(['-input', str(input_root)])

	run(command)


def web_package_dir(env: Mapping[str, str], devname: str, config: str) -> Path:
	return resolve_web_package_dir(env, devname, config)


def resolve_android_debug_root(env: Mapping[str, str]) -> Path:
	return resolve_workspace_path(env, 'android-debug')


def resolve_android_package_dir(env: Mapping[str, str], devname: str, config: str) -> Path:
	return resolve_android_debug_root(env) / f'{devname}-Client-{config}-Android'


def package_android_debug(env: Mapping[str, str], devname: str, platform_name: str, configs: Sequence[str]) -> None:
	for config in configs:
		_package_android_debug_config(env, devname, platform_name, config)


def _package_android_debug_config(env: Mapping[str, str], devname: str, platform_name: str, config: str) -> None:
	import foconfig

	project_root = Path(env['FO_PROJECT_ROOT'])
	output_root_input = Path(env['FO_OUTPUT'])
	output_root = resolve_android_debug_root(env)
	package_script = resolve_buildtools_path(env, 'package.py')
	build_hash = resolve_build_hash(env)
	input_roots = [output_root_input, project_root]

	fomain_path = discover_fomain(project_root)
	fomain = foconfig.ConfigParser()
	fomain.loadFromFile(fomain_path)
	nicename = fomain.mainSection().getStr('Common.GameName')
	android_abi = resolve_android_abi(platform_name)

	command = [
		sys.executable,
		str(package_script),
		'-maincfg',
		str(fomain_path),
		'-buildhash',
		build_hash,
		'-devname',
		devname,
		'-nicename',
		nicename,
		'-target',
		'Client',
		'-platform',
		'Android',
		'-arch',
		android_abi,
		'-pack',
		'Raw',
		'-config',
		config,
		'-resource-pack-compress-level',
		'1',
		'-output',
		str(output_root),
	]
	for input_root in input_roots:
		command.extend(['-input', str(input_root)])

	run(command)


def resolve_android_abi(platform_name: str) -> str:
	android_abi = ANDROID_ABI_BY_PLATFORM.get(platform_name)
	if android_abi is None:
		raise SystemExit(f'Invalid Android platform: {platform_name}')
	return android_abi


def resolve_validation_platform(platform_name: str) -> str:
	if platform_name != 'native':
		return platform_name
	if os.name == 'nt':
		return 'win64'
	if sys.platform == 'darwin':
		return 'mac'
	if sys.platform.startswith('linux'):
		return 'linux'
	raise SystemExit(f'Unsupported native validation host: {sys.platform}')


def make_linux_build_env(compiler_name: str = 'clang') -> EnvMap:
	build_env = os.environ.copy()
	if compiler_name == 'gcc':
		build_env['CC'] = '/usr/bin/gcc'
		build_env['CXX'] = '/usr/bin/g++'
	else:
		clang_major = NEWEST_CLANG_MAJOR if compiler_name == 'newest-clang' else CLANG_MAJOR
		build_env['CC'] = f'/usr/bin/clang-{clang_major}'
		build_env['CXX'] = f'/usr/bin/clang++-{clang_major}'
	# Debug builds of the engine peak at ~3-4 GB resident per cc1plus/clang++ instance plus a
	# multi-GB link step; on the GitHub-hosted Linux runner (4 vCPU, 16 GB RAM) the full-parallel
	# value trips the cgroup OOM killer for the heavier targets (all linux-gcc-*
	# heavy variants, code-coverage). Cap concurrency on GitHub Actions only — local boxes have
	# plenty of headroom and benefit from full parallelism
	if build_env.get('GITHUB_ACTIONS') == 'true':
		build_env.setdefault('CMAKE_BUILD_PARALLEL_LEVEL', '2')
	return build_env


def make_android_toolchain_settings(platform_name: str, env: Mapping[str, str]) -> list[str]:
	android_abi = resolve_android_abi(platform_name)
	return [
		f'-DANDROID_ABI={android_abi}',
		f'-DANDROID_PLATFORM=android-{env["FO_ANDROID_NATIVE_API_LEVEL_NUMBER"]}',
		'-DANDROID_STL=c++_static',
		f'-DCMAKE_CXX_COMPILER_CLANG_SCAN_DEPS={resolve_android_clang_scan_deps(env)}',
	]


# The NDK toolchain leaves the module scanner to CMake, which prefers a versioned host clang-scan-deps on PATH to the
# one beside the NDK compiler; a host scanner of another LLVM build cannot read the precompiled headers of the NDK clang
def resolve_android_clang_scan_deps(env: Mapping[str, str]) -> str:
	if os.name == 'nt':
		host_bin = 'windows-x86_64/bin/clang-scan-deps.exe'
	elif sys.platform == 'darwin':
		host_bin = 'darwin-x86_64/bin/clang-scan-deps'
	else:
		host_bin = 'linux-x86_64/bin/clang-scan-deps'
	return to_cmake_path(f'{env["FO_ANDROID_NDK_ROOT"]}/toolchains/llvm/prebuilt/{host_bin}')


def make_ios_toolchain_settings(env: Mapping[str, str]) -> list[str]:
	return [
		'-DPLATFORM=SIMULATOR64',
		f'-DDEPLOYMENT_TARGET={env["FO_IOS_SDK"]}',
		'-DENABLE_BITCODE=0',
		'-DENABLE_ARC=0',
		'-DENABLE_VISIBILITY=0',
		'-DENABLE_STRICT_TRY_COMPILE=0',
	]


def run_apple_cmake_build(cmake_bin: str, build_dir: Path, config: str) -> None:
	run(make_cmake_build_cmd(config, cmake_bin=cmake_bin), cwd=build_dir)


def make_platform_build_flag_args(platform_name: str, target_name: str, config: str) -> list[str]:
	if platform_name in ('linux', 'web', *ANDROID_PLATFORMS):
		return build_flag_args(target_name, config=config)
	if platform_name.startswith('win') and os.name != 'nt':
		# Cross-compile path uses the Ninja single-config generator; CMAKE_BUILD_TYPE
		# must be set at configure time
		return build_flag_args(target_name, config=config)
	return build_flag_args(target_name)


def make_platform_configure_env(platform_name: str, compiler_name: str) -> EnvMap | None:
	if platform_name == 'linux':
		return make_linux_build_env(compiler_name)
	return None


def resolve_platform_configure_runner(platform_name: str) -> str:
	return 'emsdk' if platform_name == 'web' else 'direct'


def resolve_platform_build_runner(platform_name: str) -> str:
	if platform_name == 'web':
		return 'emsdk'
	if platform_name in APPLE_PLATFORMS:
		return 'apple'
	return 'direct'


def make_platform_configure_cmd(
	platform_name: str,
	source_path: str,
	configure_args: Sequence[str],
	env: Mapping[str, str],
) -> list[str]:
	if platform_name == 'linux':
		if env.get('FO_NATIVE_SCRIPTING_STATIC_ROLES'):
			return make_ninja_configure_cmd(*configure_args, to_cmake_path(source_path))
		return make_unix_makefiles_configure_cmd(*configure_args, to_cmake_path(source_path))
	if platform_name == 'web':
		toolchain_file = resolve_emscripten_toolchain(env)
		configure_cmd = make_emsdk_configure_cmd(toolchain_file, *configure_args)
		configure_cmd.append(to_cmake_path(source_path))
		return configure_cmd
	if platform_name in ANDROID_PLATFORMS:
		toolchain_file = to_cmake_path(f'{env["FO_ANDROID_NDK_ROOT"]}/build/cmake/android.toolchain.cmake')
		toolchain_settings = make_android_toolchain_settings(platform_name, env)
		return make_android_configure_cmd(toolchain_file, toolchain_settings, *configure_args, to_cmake_path(source_path))
	if platform_name in APPLE_PLATFORMS:
		cmake_bin = resolve_apple_cmake()
		if platform_name == 'mac':
			return make_xcode_configure_cmd(cmake_bin, *configure_args, to_cmake_path(source_path))
		toolchain_settings = make_ios_toolchain_settings(env)
		ios_toolchain = resolve_buildtools_path(env, 'cmake', 'toolchains', 'ios.toolchain.cmake')
		return make_xcode_configure_cmd(cmake_bin, f'-DCMAKE_TOOLCHAIN_FILE={to_cmake_path(ios_toolchain)}', *toolchain_settings, *configure_args, to_cmake_path(source_path))
	if platform_name.startswith('win'):
		if platform_name.endswith('-win7') and os.name != 'nt':
			raise SystemExit(f'The {platform_name} platform requires a native Windows MSVC build host')
		if os.name != 'nt':
			return make_windows_cross_configure_cmd(platform_name, env, *configure_args, to_cmake_path(source_path))
		return make_windows_configure_cmd(platform_name, *configure_args, to_cmake_path(source_path))
	raise SystemExit(f'Unsupported platform: {platform_name}')


def run_platform_build_step(
	platform_name: str,
	build_dir: Path,
	config: str,
	env: Mapping[str, str],
	build_env: Mapping[str, str] | None,
) -> None:
	build_runner = resolve_platform_build_runner(platform_name)
	if build_runner == 'emsdk':
		workspace = Path(env['FO_WORKSPACE'])
		run_emsdk_cmake_build(workspace, build_dir, config)
	elif build_runner == 'apple':
		cmake_bin = resolve_apple_cmake()
		run_apple_cmake_build(cmake_bin, build_dir, config)
	else:
		run_cmake_build(build_dir, config, env=build_env)


def run_platform_configure_step(
	platform_name: str,
	configure_cmd: Sequence[str],
	build_dir: Path,
	env: Mapping[str, str],
	build_env: Mapping[str, str] | None,
) -> None:
	configure_runner = resolve_platform_configure_runner(platform_name)
	if configure_runner == 'emsdk':
		workspace = Path(env['FO_WORKSPACE'])
		run_in_emsdk_env(configure_cmd, workspace, cwd=build_dir)
	else:
		run(configure_cmd, cwd=build_dir, env=build_env)


def run_platform_configure_build(
	platform_name: str,
	target_name: str,
	source_path: str,
	build_dir: Path,
	config: str,
	env: Mapping[str, str],
	extra_cmake_args: Sequence[str] = (),
	compiler_name: str = 'clang',
	build_target_name: str | None = None,
) -> None:
	cmake_args = make_platform_build_flag_args(platform_name, target_name, config)
	configure_args = [*extra_cmake_args, *cmake_args]
	build_env = make_platform_configure_env(platform_name, compiler_name)
	configure_cmd = make_platform_configure_cmd(platform_name, source_path, configure_args, env)
	if _cached_generator_mismatch(build_dir, configure_cmd):
		log(f'Reset stale build dir {build_dir} (cached generator differs from current configure command)')
		reset_build_dir(build_dir)

	run_platform_configure_step(platform_name, configure_cmd, build_dir, env, build_env)

	if build_target_name is not None:
		run_cmake_target(build_dir, config, build_target_name, env=build_env)
	else:
		run_platform_build_step(platform_name, build_dir, config, env, build_env)


def configure_build(platform_name: str, target_name: str, config: str, env: Mapping[str, str]) -> None:
	workspace = Path(env['FO_WORKSPACE'])
	output = env['FO_OUTPUT']
	binary_output_postfix = env.get('FO_BINARY_OUTPUT_POSTFIX', '')
	project_root = env['FO_PROJECT_ROOT']
	build_dir = resolve_configure_build_dir(env, platform_name, target_name, config)
	ensure_dir(workspace)
	ensure_dir(output)
	ensure_dir(build_dir)

	# Wipe stale CMake state when the cached compiler no longer matches what
	# make_platform_configure_env wants to inject; otherwise CMake silently keeps
	# the old compiler (e.g. a previously-cached clang-18 after the project bumps
	# to clang-20) and the version gate trips at configure time
	build_env = make_platform_configure_env(platform_name, 'clang')
	if _cached_compiler_mismatch(build_dir, build_env):
		log(f'Reset stale build dir {build_dir} (cached compiler differs from current toolchain)')
		reset_build_dir(build_dir)

	extra_cmake_args = make_output_path_cmake_args(output, binary_output_postfix)

	# San_Memory needs the MSan-instrumented libc++ prefix at configure time (the build embeds an
	# rpath to it, so the resulting binary needs no runtime LD_LIBRARY_PATH). The workspace part is
	# prepared separately (prepare-workspace msan-libcxx); mirror what run_validation() passes so
	# `build <platform> <target> San_Memory*` works the same as the validate path
	if config.startswith('San_Memory'):
		extra_cmake_args.append(f'-DFO_MSAN_LIBCXX_ROOT={to_cmake_path(resolve_msan_libcxx_root(env))}')

	ready_path = build_dir / 'READY'
	reset_marker(ready_path)

	run_platform_configure_build(
		platform_name,
		target_name,
		project_root,
		build_dir,
		config,
		env,
		extra_cmake_args=extra_cmake_args,
	)

	ready_path.touch()


_CMAKE_CACHE_COMPILER_RE = re.compile(r'^(CMAKE_(?:C|CXX)_COMPILER):FILEPATH=(.+)$', re.MULTILINE)
_CMAKE_CACHE_GENERATOR_RE = re.compile(r'^CMAKE_GENERATOR:INTERNAL=(.+)$', re.MULTILINE)
_CMAKE_CACHE_HOME_RE = re.compile(r'^CMAKE_HOME_DIRECTORY:INTERNAL=(.+)$', re.MULTILINE)


def _cached_compiler_mismatch(build_dir: Path, build_env: Mapping[str, str] | None) -> bool:
	if not build_env:
		return False
	cache_file = build_dir / 'CMakeCache.txt'
	if not cache_file.exists():
		return False
	try:
		text = cache_file.read_text(encoding='utf-8', errors='replace')
	except OSError:
		return False
	cached: dict[str, str] = {}
	for match in _CMAKE_CACHE_COMPILER_RE.finditer(text):
		cached[match.group(1)] = match.group(2).strip()
	for cmake_var, env_var in (('CMAKE_C_COMPILER', 'CC'), ('CMAKE_CXX_COMPILER', 'CXX')):
		expected = build_env.get(env_var)
		if not expected:
			continue
		actual = cached.get(cmake_var)
		if actual and actual != expected:
			return True
	return False


def _cached_source_mismatch(build_dir: Path, source_dir: Path) -> bool:
	cache_file = build_dir / 'CMakeCache.txt'
	if not cache_file.exists():
		return False
	match = _CMAKE_CACHE_HOME_RE.search(cache_file.read_text(encoding='utf-8', errors='replace'))
	if match is None:
		return False
	return os.path.normcase(Path(match.group(1).strip()).resolve()) != os.path.normcase(source_dir.resolve())


def _cached_generator_mismatch(build_dir: Path, configure_cmd: Sequence[str]) -> bool:
	expected_generator: str | None = None
	for index, part in enumerate(configure_cmd):
		if part == '-G' and index + 1 < len(configure_cmd):
			expected_generator = configure_cmd[index + 1]
			break
	requires_visual_studio = expected_generator is None and '-A' in configure_cmd
	if expected_generator is None and not requires_visual_studio:
		return False

	cache_file = build_dir / 'CMakeCache.txt'
	if not cache_file.exists():
		return False
	try:
		text = cache_file.read_text(encoding='utf-8', errors='replace')
	except OSError:
		return False
	match = _CMAKE_CACHE_GENERATOR_RE.search(text)
	if match is None:
		return False
	cached_generator = match.group(1).strip()
	if expected_generator is not None:
		return cached_generator != expected_generator
	return not cached_generator.startswith('Visual Studio ')


def prepare_validation_project(env: Mapping[str, str]) -> Path:
	workspace = Path(env['FO_WORKSPACE'])
	validation_root = resolve_validation_project_workspace(env)
	source_root = resolve_validation_project_source(env)
	ensure_dir(workspace)
	copy_directory(source_root, validation_root, dirs_exist_ok=True)
	engine_link = validation_root / 'Engine'
	ensure_directory_link(engine_link, env['FO_ENGINE_ROOT'])
	return validation_root


def run_validation(name: str, env: Mapping[str, str]) -> None:
	if name not in VALIDATION_TARGETS:
		raise SystemExit(f'Invalid validation target: {name}')
	validation = VALIDATION_TARGETS[name]
	workspace_parts = validation.get('workspace_parts', ())
	if workspace_parts:
		prepare_workspace(workspace_parts, False, env)

	validation_root = prepare_validation_project(env)
	platform_name = resolve_validation_platform(validation['platform'])
	target_name = validation['target']
	config = validation['config']
	compiler_name = validation.get('compiler', 'clang')
	extra_cmake_args = list(validation.get('cmake_args', ()))
	run_env = make_platform_configure_env(platform_name, compiler_name)

	if validation.get('msan_libcxx'):
		msan_libcxx_root = resolve_msan_libcxx_root(env)
		msan_libcxx_lib = msan_libcxx_root / 'lib'
		extra_cmake_args.append(f'-DFO_MSAN_LIBCXX_ROOT={to_cmake_path(msan_libcxx_root)}')
		if run_env is None:
			run_env = os.environ.copy()
		ld_library_path = run_env.get('LD_LIBRARY_PATH')
		run_env['LD_LIBRARY_PATH'] = str(msan_libcxx_lib) if not ld_library_path else f'{msan_libcxx_lib}:{ld_library_path}'

	build_dir = resolve_validation_build_dir(env, name)
	ensure_dir(build_dir)

	run_platform_configure_build(
		platform_name,
		target_name,
		str(validation_root),
		build_dir,
		config,
		env,
		extra_cmake_args=extra_cmake_args,
		compiler_name=compiler_name,
		build_target_name=validation.get('build_target'),
	)

	source_audit = validation.get('source_audit')
	if source_audit:
		log('Audit', source_audit[0])
		audit_tool = resolve_buildtools_path(env, 'native_source_audit.py')
		audit_jobs = min(os.cpu_count() or 1, MAX_SOURCE_AUDIT_JOBS)
		engine_root = env['FO_ENGINE_ROOT']
		# The engine calls hooks that a project defines, and code generation writes stubs for the ones it leaves out
		hook_stubs = Path(build_dir) / 'GeneratedSource' / 'GenericCode-Common.gen.cpp'
		scopes = [Path(engine_root) / 'Source', hook_stubs, *sorted(Path(validation_root).glob('*.cpp'))]
		run([
			sys.executable, str(audit_tool), *source_audit, '--root', os.path.commonpath([engine_root, validation_root]), '--engine-root', engine_root,
			*(f'--scope={scope}' for scope in scopes), '--require-tooling', '--compilation-database', str(build_dir), '--jobs', str(audit_jobs),
		])

	run_target = validation.get('run_target')
	if run_target:
		log('Run', run_target)
		run_cmake_target(build_dir, config, run_target, env=run_env)

		if name == 'code-coverage' and os.environ.get('CODECOV_TOKEN'):
			upload_codecov(build_dir, os.environ['CODECOV_TOKEN'])


# CoreLib reaches the OS through libs.native on every non-Windows platform, and libs.sfx builds the class libraries
# for the target from CoreLib's revision: the SDK's own shared framework matches the build host and another release
MONO_RUNTIME_SUBSET = 'mono.runtime+mono.corelib+libs.native+libs.sfx'

# Marker files of a workspace root name the version, and for a built or ready marker the dotted triplet and the subset
MONO_MARKER_NAME = re.compile(r'CLONED_.+|(?:BUILT|READY)_.+\.[^.]+\.[^.]+_.+')

# Keep in sync with FO_MONO_READY_MARKER in cmake/stages/ThirdParty.cmake, and change both whenever the
# subset, cmake args, or source patches change: an unchanged marker leaves a prepared host on the old runtime
MONO_SUBSET_MARKER_SUFFIX = '_mono_runtime_corelib_libs_native_sfx_nogl_overridable_allocators'
MONO_BROWSER_SUBSET_MARKER_SUFFIX = f'{MONO_SUBSET_MARKER_SUFFIX}_wasmglue_asm_id_host_flags_zlib_dispatch_o0'
MONO_ANDROID_SOURCE_MARKER_SUFFIX = f'{MONO_SUBSET_MARKER_SUFFIX}_android_sources_isa_fallback_versioned_offsets_tool_shim_warnings'
MONO_APPLE_SOURCE_MARKER_SUFFIX = f'{MONO_SUBSET_MARKER_SUFFIX}_apple_sources_v2'
MONO_LINUX_SOURCE_MARKER_SUFFIX = f'{MONO_SUBSET_MARKER_SUFFIX}_linux_signal_actions'
MONO_WINDOWS_SOURCE_MARKER_SUFFIX = f'{MONO_SUBSET_MARKER_SUFFIX}_embedded_debug_info_isa_fallback_suspend_retry_win7_stack_bounds_context_retry'
MONO_OVERRIDABLE_ALLOCATORS_CMAKE = '-DENABLE_OVERRIDABLE_ALLOCATORS=1'

# Bump when the layout of a cached runtime archive changes; what the tree is built from is in the cache key itself
MONO_WORKSPACE_CACHE_FORMAT = 1

# Target toolchains the runtime build compiles the published archives with, beyond the host's own
MONO_TARGET_TOOLCHAIN_PINS = {
	'browser': ('FO_EMSCRIPTEN_VERSION',),
	'android': ('FO_ANDROID_NDK_VERSION', 'FO_ANDROID_SDK_VERSION', 'FO_ANDROID_NATIVE_API_LEVEL_NUMBER'),
	'ios': ('FO_IOS_SDK',),
	'iossimulator': ('FO_IOS_SDK',),
}


class MonoLayout(NamedTuple):
	dotnet_runtime_arch: str
	runtime_version: str
	runtime_triplet: str
	publish_triplet: str
	workspace: Path
	runtime_root: Path
	output_dir: Path
	clone_marker: Path
	built_marker: Path
	ready_marker: Path


def resolve_mono_runtime_subset(os_name: str) -> str:
	# Passing an explicit subset overrides the dotnet default, which for browser carries mono.wasmruntime
	# — the piece that builds the JavaScript glue Mono imports (scheduling, crypto, startup)
	if os_name == 'browser':
		return f'{MONO_RUNTIME_SUBSET}+mono.wasmruntime'

	return MONO_RUNTIME_SUBSET


def resolve_mono_marker_suffix(os_name: str) -> str:
	if os_name == 'browser':
		return MONO_BROWSER_SUBSET_MARKER_SUFFIX

	if os_name == 'android':
		return MONO_ANDROID_SOURCE_MARKER_SUFFIX

	if os_name in ('osx', 'ios', 'iossimulator'):
		return MONO_APPLE_SOURCE_MARKER_SUFFIX

	if os_name == 'linux':
		return MONO_LINUX_SOURCE_MARKER_SUFFIX

	if os_name == 'windows':
		return MONO_WINDOWS_SOURCE_MARKER_SUFFIX

	return MONO_SUBSET_MARKER_SUFFIX


def resolve_mono_cmake_args() -> list[str]:
	# Without ENABLE_OVERRIDABLE_ALLOCATORS, mono_set_allocator_vtable still returns TRUE and is a no-op
	property_prefix = '/p:' if os.name == 'nt' else '-p:'
	return [f'{property_prefix}CMakeArgs={MONO_OVERRIDABLE_ALLOCATORS_CMAKE}']


PATCH_MARKER = '(FOnline Patch) /GL dropped: the published archive is linked by other toolsets and by lld-link'
MONO_LINUX_SIGNAL_ACTION_PATCH_MARKER = '(FOnline Patch) Keep signal actions initialized across an uninstrumented sanitizer boundary'


def patch_runtime_sources(runtime_root: Path) -> None:
	# dotnet/runtime builds the Windows mono runtime with /GL, and a static archive carrying MSVC
	# whole-program IL can be consumed by exactly one linker build: link.exe rejects IL produced by a
	# different toolset (C1900) and lld-link cannot read it at all ("is not a native COFF file").
	# This archive is published and linked on other machines and by clang-cl, so the flag is dropped
	# at the source rather than worked around per consumer
	path = runtime_root / 'src' / 'mono' / 'CMakeLists.txt'
	text = path.read_text(encoding='utf-8')

	if PATCH_MARKER in text:
		log('Already patched', path)
		return

	patches = (
		('    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/GL>) # whole program optimization\n', f'    # {PATCH_MARKER}\n'),
		('    add_link_options(/LTCG)    # link-time code generation\n', ''),
	)

	for needle, replacement in patches:
		if needle not in text:
			raise SystemExit(f'Cannot patch the mono whole-program-optimization flags, anchor not found in {path}: {needle.strip()}')

		text = text.replace(needle, replacement, 1)

	path.write_text(text, encoding='utf-8')
	log('Patched', path, '- dropped /GL and /LTCG')


def patch_runtime_linux_signal_actions(runtime_root: Path) -> None:
	path = runtime_root / 'src' / 'mono' / 'mono' / 'mini' / 'mini-posix.c'
	text = path.read_text(encoding='utf-8')

	if MONO_LINUX_SIGNAL_ACTION_PATCH_MARKER in text:
		log('Already patched', path)
		return

	helper_anchor = 'static GHashTable *mono_saved_signal_handlers = NULL;\n'
	helper = f'''#if defined(__GNUC__)
/* {MONO_LINUX_SIGNAL_ACTION_PATCH_MARKER} */
extern void __msan_unpoison (const volatile void *address, size_t size) __attribute__((weak));
#endif

static void
initialize_signal_action (struct sigaction *action)
{{
	memset (action, 0, sizeof (*action));
#if defined(__GNUC__)
	if (__msan_unpoison)
		__msan_unpoison (action, sizeof (*action));
#endif
}}

{helper_anchor}'''
	initialization_anchors = (
		(
			'struct sigaction *handler_to_save = (struct sigaction *)g_malloc (sizeof (struct sigaction));\n',
			'struct sigaction *handler_to_save = (struct sigaction *)g_malloc (sizeof (struct sigaction));\n\n'
			'\tinitialize_signal_action (handler_to_save);\n',
		),
		(
			'\tstruct sigaction previous_sa;\n\n#ifdef MONO_ARCH_USE_SIGACTION\n',
			'\tstruct sigaction previous_sa;\n\n\tinitialize_signal_action (&sa);\n\n#ifdef MONO_ARCH_USE_SIGACTION\n',
		),
		(
			'\tstruct sigaction *saved_action = get_saved_signal_handler (signo);\n\n\tif (!saved_action) {\n',
			'\tstruct sigaction *saved_action = get_saved_signal_handler (signo);\n\n'
			'\tinitialize_signal_action (&sa);\n\n\tif (!saved_action) {\n',
		),
	)
	patches = ((helper_anchor, helper), *initialization_anchors)

	for needle, replacement in patches:
		if text.count(needle) != 1:
			raise SystemExit(f'Cannot patch Mono POSIX signal actions, unique anchor not found in {path}: {needle.splitlines()[0]}')

		text = text.replace(needle, replacement, 1)

	path.write_text(text, encoding='utf-8')
	log('Patched Linux Mono POSIX signal actions:', path)


def patch_runtime_zlib_warning_level(runtime_root: Path) -> None:
	path = runtime_root / 'src' / 'native' / 'external' / 'zlib-ng.cmake'
	text = path.read_text(encoding='utf-8')
	marker = '(FOnline Patch) Keep zlib-ng /W3 without the inherited Mono /W4'

	if marker in text:
		log('Already patched', path)
		return

	anchor = 'FetchContent_MakeAvailable(fetchzlibng)\n'
	if text.count(anchor) != 1:
		raise SystemExit(f'Cannot patch the zlib-ng warning level, unique anchor not found in {path}: {anchor.strip()}')

	patch = (
		f'\n# {marker}\n'
		'if(MSVC)\n'
		'  get_target_property(fo_zlib_compile_options zlib COMPILE_OPTIONS)\n'
		'  list(REMOVE_ITEM fo_zlib_compile_options "$<$<COMPILE_LANGUAGE:C,CXX>:/W4>")\n'
		'  set_property(TARGET zlib PROPERTY COMPILE_OPTIONS "${fo_zlib_compile_options}")\n'
		'endif()\n'
	)
	path.write_text(text.replace(anchor, anchor + patch, 1), encoding='utf-8')
	log('Patched', path, '- preserved the zlib-ng warning level')


MONO_WINDOWS_DEBUG_INFO_PATCH_MARKER = '(FOnline Patch) C and C++ objects embed their debug info (/Z7)'


def patch_runtime_windows_embedded_debug_info(runtime_root: Path) -> None:
	# /Zi leaves debug info in a compiler PDB that the published static archives do not carry, so every consumer
	# link reports LNK4099 per object and loses the runtime's symbols. MASM keeps /Zi, which embeds it already
	marker = MONO_WINDOWS_DEBUG_INFO_PATCH_MARKER
	config_flags = (
		f'  # {marker}\n'
		'  foreach(fo_flags_var CMAKE_C_FLAGS_DEBUG CMAKE_CXX_FLAGS_DEBUG CMAKE_C_FLAGS_RELWITHDEBINFO CMAKE_CXX_FLAGS_RELWITHDEBINFO)\n'
		'    string(REPLACE "/Zi" "/Z7" ${fo_flags_var} "${${fo_flags_var}}")\n'
		'  endforeach()\n'
	)
	patches = (
		(runtime_root / 'eng' / 'native' / 'configurecompiler.cmake', (
			(
				'  add_compile_options($<$<COMPILE_LANGUAGE:C,CXX,ASM_MASM>:/Zi>) # enable debugging information\n',
				config_flags
				+ '  add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/Z7>) # enable debugging information\n'
				'  add_compile_options($<$<COMPILE_LANGUAGE:ASM_MASM>:/Zi>)\n',
			),
		)),
		(runtime_root / 'src' / 'mono' / 'CMakeLists.txt', (
			('  if(CMAKE_BUILD_TYPE STREQUAL "Release")\n', config_flags + '  if(CMAKE_BUILD_TYPE STREQUAL "Release")\n'),
			(
				'    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/Zi>) # enable debugging information\n',
				'    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/Z7>) # enable debugging information\n',
			),
		)),
	)
	patched_texts = []

	# Every anchor is proven before any file is written, so a moved upstream source leaves both files untouched
	for path, replacements in patches:
		text = path.read_text(encoding='utf-8')

		if marker in text:
			log('Already patched', path)
			continue

		for needle, replacement in replacements:
			if text.count(needle) != 1:
				raise SystemExit(f'Cannot patch the Windows runtime debug information format, unique anchor not found in {path}: {needle.strip()}')

			text = text.replace(needle, replacement, 1)

		patched_texts.append((path, text))

	for path, text in patched_texts:
		path.write_text(text, encoding='utf-8')
		log('Patched', path, '- C and C++ objects embed their debug info')


MONO_WINDOWS_7_STACK_BOUNDS_PATCH_MARKER = '(FOnline Patch) Stack bounds come from VirtualQuery, which Windows 7 has'


def patch_runtime_windows_7_stack_bounds(runtime_root: Path) -> None:
	# Mono compiles for Windows 8, and this branch is its one GetCurrentThreadStackLimits import: linked statically, it lands
	# in the executable, which Windows 7 then refuses to load. The VirtualQuery branch beside it works on every version
	path = runtime_root / 'src' / 'mono' / 'mono' / 'utils' / 'mono-threads-windows.c'
	text = path.read_text(encoding='utf-8')
	marker = MONO_WINDOWS_7_STACK_BOUNDS_PATCH_MARKER

	if marker in text:
		log('Already patched', path)
		return

	anchor = '#if _WIN32_WINNT >= 0x0602 // Windows 8 or newer and very fast, just a few instructions, no syscall.\n'

	if text.count(anchor) != 1:
		raise SystemExit(f'Cannot patch the Mono Windows stack bounds, unique anchor not found in {path}: {anchor.strip()}')

	path.write_text(text.replace(anchor, f'/* {marker} */\n#if 0 // Windows 8 or newer: GetCurrentThreadStackLimits\n', 1), encoding='utf-8')
	log('Patched', path, '- thread stack bounds no longer import GetCurrentThreadStackLimits')


MONO_ISA_FALLBACK_PATCH_MARKER = '(FOnline Patch) An ISA class the JIT does not implement reports IsSupported as false'


def patch_runtime_isa_is_supported_fallback(runtime_root: Path) -> None:
	# The JIT emits ISA classes only on AMD64, ARM64 and WASM; elsewhere CoreLib's recursive `IsSupported => IsSupported`
	# body runs and overflows the stack on the first vectorized call, which killed the Windows x86 client at startup
	path = runtime_root / 'src' / 'mono' / 'mono' / 'mini' / 'intrinsics.c'
	text = path.read_text(encoding='utf-8')
	marker = MONO_ISA_FALLBACK_PATCH_MARKER

	if marker in text:
		log('Already patched', path)
		return

	anchor = '\t/* Fallback if SIMD is disabled */\n'
	patch = (
		f'\t/* {marker} */\n'
		'\tif (in_corlib && !strcmp (cmethod->name, "get_IsSupported")) {\n'
		'\t\tMonoClass *isa_klass = cmethod->klass;\n'
		'\t\twhile (m_class_get_nested_in (isa_klass))\n'
		'\t\t\tisa_klass = m_class_get_nested_in (isa_klass);\n'
		'\t\tconst char *isa_ns = m_class_get_name_space (isa_klass);\n'
		'\t\tif (!strcmp (isa_ns, "System.Runtime.Intrinsics.X86") || !strcmp (isa_ns, "System.Runtime.Intrinsics.Arm") || !strcmp (isa_ns, "System.Runtime.Intrinsics.Wasm")) {\n'
		'\t\t\tEMIT_NEW_ICONST (cfg, ins, 0);\n'
		'\t\t\tins->type = STACK_I4;\n'
		'\t\t\treturn ins;\n'
		'\t\t}\n'
		'\t}\n'
		'\n'
	)

	if text.count(anchor) != 1:
		raise SystemExit(f'Cannot patch the ISA IsSupported fallback, unique anchor not found in {path}: {anchor.strip()}')

	path.write_text(text.replace(anchor, patch + anchor, 1), encoding='utf-8')
	log('Patched', path, '- unimplemented ISA classes report IsSupported as false')


MONO_WINDOWS_SUSPEND_RETRY_PATCH_MARKER = '(FOnline Patch) Retry a refused context at a new suspension point'


def patch_runtime_windows_suspend_retry(runtime_root: Path) -> None:
	# The preemptive stop-the-world stops every thread with SuspendThread and GetThreadContext, and when either call fails
	# it skips the thread: its stack and handles go unscanned. A skipped thread that keeps running then holds references
	# the collection moved or freed, and the corruption surfaces anywhere later - in a card-table scan, in finalization,
	# as a boxed value of the wrong type. A refusal is only safe to accept from a thread that has exited and never runs
	# again, so a live thread is retried, and one that stays unstoppable ends the process naming the thread and the error.
	# A live thread stopped only after refusals is reported as well, because that refusal would have been a skip before.
	# A thread inside its kernel exit refuses too until it is scheduled to finish; a ready thread starves for at most
	# about four seconds before the balance-set manager boosts it, so the budget is five
	path = runtime_root / 'src' / 'mono' / 'mono' / 'utils' / 'mono-threads-windows.c'
	text = path.read_text(encoding='utf-8')
	marker = MONO_WINDOWS_SUSPEND_RETRY_PATCH_MARKER

	if marker in text:
		log('Already patched', path)
		return

	# The world is partly stopped while these run, and a thread already stopped may hold the heap, a stdio or the loader
	# lock, so the report allocates nothing, formats by hand and writes straight to the handle, and the one export it
	# needs is resolved at runtime initialization
	init_anchor = 'void\nmono_threads_suspend_init (void)\n{\n}\n'
	helpers = f'''/* {marker} */
#define FO_SUSPEND_RETRY_MS 5000

typedef LONG (WINAPI *fo_query_thread_fn) (HANDLE, ULONG, PVOID, ULONG, PULONG);
static fo_query_thread_fn fo_query_thread;

void
mono_threads_suspend_init (void)
{{
	fo_query_thread = (fo_query_thread_fn) GetProcAddress (GetModuleHandleW (L"ntdll.dll"), "NtQueryInformationThread");
}}

static gboolean
fo_thread_is_alive (HANDLE handle)
{{
	return WaitForSingleObject (handle, 0) != WAIT_OBJECT_0;
}}

static char *
fo_append_text (char *out, char *end, const char *text)
{{
	while (*text && out < end)
		*out++ = *text++;

	return out;
}}

static char *
fo_append_number (char *out, char *end, ULONGLONG value)
{{
	char digits [24];
	int count = 0;

	do {{
		digits [count++] = (char) ('0' + value % 10);
		value /= 10;
	}} while (value);

	while (count && out < end)
		*out++ = digits [--count];

	return out;
}}

static char *
fo_append_thread_name (char *out, char *end, HANDLE handle)
{{
	/* THREAD_NAME_INFORMATION: a UNICODE_STRING whose buffer follows it */
	typedef struct {{ USHORT length; USHORT maximum_length; PWSTR buffer; }} fo_thread_name;
	ULONGLONG storage [72];
	fo_thread_name *name = (fo_thread_name *) storage;
	ULONG size = 0;
	int count;

	if (!fo_query_thread || fo_query_thread (handle, 38 /* ThreadNameInformation */, storage, (ULONG) sizeof (storage), &size) < 0)
		return out;

	count = name->length / 2;
	for (int i = 0; i < count && out < end; i++)
		*out++ = name->buffer [i] < 0x80 ? (char) name->buffer [i] : '?';

	return out;
}}

static void
fo_report_refusals (HANDLE handle, DWORD id, const char *what, DWORD error, ULONGLONG elapsed, gboolean fatal)
{{
	char message [512];
	char *out = message;
	char *end = message + sizeof (message) - 1;
	DWORD written = 0;

	if (fatal) {{
		out = fo_append_text (out, end, "* Cannot ");
		out = fo_append_text (out, end, what);
		out = fo_append_text (out, end, " running thread ");
	}} else {{
		out = fo_append_text (out, end, "* Stopped running thread ");
	}}

	out = fo_append_number (out, end, id);
	out = fo_append_text (out, end, " ('");
	out = fo_append_thread_name (out, end, handle);
	out = fo_append_text (out, end, fatal ? "') after " : "') only after ");
	out = fo_append_number (out, end, elapsed);
	out = fo_append_text (out, end, " ms of refusals");

	if (!fatal) {{
		out = fo_append_text (out, end, " to ");
		out = fo_append_text (out, end, what);
		out = fo_append_text (out, end, " it");
	}}

	out = fo_append_text (out, end, " (Windows error ");
	out = fo_append_number (out, end, error);
	out = fo_append_text (out, end, fatal ? "); skipping a running thread would corrupt the managed heap" : ")");
	*out++ = '\\n';
	WriteFile (GetStdHandle (STD_ERROR_HANDLE), message, (DWORD) (out - message), &written, NULL);

	if (fatal)
		abort ();
}}

static DWORD
fo_suspend_thread_retrying (HANDLE handle, DWORD id, ULONGLONG started)
{{
	DWORD result = SuspendThread (handle);
	gboolean refused = result == (DWORD)-1;
	DWORD error = 0;

	while (result == (DWORD)-1) {{
		error = GetLastError ();

		if (!fo_thread_is_alive (handle))
			return result;

		if (!started)
			started = GetTickCount64 ();
		else if (GetTickCount64 () - started >= FO_SUSPEND_RETRY_MS)
			fo_report_refusals (handle, id, "suspend", error, GetTickCount64 () - started, TRUE);

		SwitchToThread ();
		result = SuspendThread (handle);
	}}

	if (refused)
		fo_report_refusals (handle, id, "suspend", error, GetTickCount64 () - started, FALSE);

	return result;
}}

static BOOL
fo_get_thread_context_retrying (HANDLE handle, DWORD id, PCONTEXT context)
{{
	ULONGLONG started = 0;
	DWORD error = 0;
	DWORD flags = context->ContextFlags;

	while (!GetThreadContext (handle, context)) {{
		error = GetLastError ();

		if (!fo_thread_is_alive (handle))
			return FALSE;

		if (!started)
			started = GetTickCount64 ();
		else if (GetTickCount64 () - started >= FO_SUSPEND_RETRY_MS)
			fo_report_refusals (handle, id, "read the context of", error, GetTickCount64 () - started, TRUE);

		/* A frozen thread cannot leave a point where its context is unreadable. Release only our
		 * suspension and acquire it again before Mono commits the stop. Keep one retry budget */
		while (ResumeThread (handle) == (DWORD)-1) {{
			DWORD resume_error = GetLastError ();

			if (!fo_thread_is_alive (handle))
				return FALSE;

			if (GetTickCount64 () - started >= FO_SUSPEND_RETRY_MS)
				fo_report_refusals (handle, id, "resume", resume_error, GetTickCount64 () - started, TRUE);

			SwitchToThread ();
		}}

		SwitchToThread ();

		if (fo_suspend_thread_retrying (handle, id, started) == (DWORD)-1)
			return FALSE;

		context->ContextFlags = flags;
	}}

	if (started)
		fo_report_refusals (handle, id, "read the context of", error, GetTickCount64 () - started, FALSE);

	return TRUE;
}}
'''
	# A new ready marker rebuilds from the existing clone, which may already contain the previous patch
	previous = '/* (FOnline Patch) A thread the OS refuses to stop is retried while it lives */'
	suspend = 'SuspendThread (handle)'
	read = 'GetThreadContext (handle, context)'
	if previous in text:
		end = '\ngboolean\nmono_threads_suspend_begin_async_suspend ('
		if text.count(previous) != 1 or text.count(end) != 1 or text.index(previous) >= text.index(end):
			raise SystemExit(f'Cannot locate the previous Mono Windows suspension patch in {path}')
		init_anchor = text[text.index(previous):text.index(end)]
		suspend = 'fo_suspend_thread_retrying (handle, id)'
		read = 'fo_get_thread_context_retrying (handle, id, context)'

	debug = '\tTHREADS_SUSPEND_DEBUG ("SUSPEND %p -> %u\\n", GUINT_TO_POINTER (id), result);\n'
	patches = (
		(init_anchor, helpers),
		(f'\tresult = {suspend};\n' + debug, '\tresult = fo_suspend_thread_retrying (handle, id, 0);\n' + debug),
		(f'\tif (!{read}) {{\n\t\tresult = ResumeThread (handle);\n\t\tg_assert (result == 1);\n',
		 '\tif (!fo_get_thread_context_retrying (handle, id, context)) {\n'),
	)

	for needle, replacement in patches:
		if text.count(needle) != 1:
			raise SystemExit(f'Cannot patch the Mono Windows thread suspension, unique anchor not found in {path}: {needle.splitlines()[0]}')

		text = text.replace(needle, replacement, 1)

	path.write_text(text, encoding='utf-8')
	log('Patched', path, '- a live thread is never skipped by the stop-the-world')


def discard_runtime_local_tasks_semaphore(runtime_root: Path) -> None:
	# dotnet's Build.proj builds the repo-local MSBuild tasks once per tree and marks them done with this file, but
	# which task projects the set holds depends on the target: one tree built for Linux first never got AndroidAppBuilder,
	# and the Android native build then failed with MSB4062. Without the mark the tasks rebuild incrementally
	for semaphore in (runtime_root / 'artifacts' / 'obj' / 'tasks').glob('*/build-semaphore.txt'):
		semaphore.unlink()
		log('Discarded local tasks mark', semaphore)


def patch_runtime_browser_asm_compiler(runtime_root: Path) -> None:
	path = runtime_root / 'src' / 'mono' / 'mono' / 'utils' / 'CMakeLists.txt'
	text = path.read_text(encoding='utf-8')
	marker = '(FOnline Patch) Generic ASM uses the already identified Emscripten C compiler'

	if marker in text:
		log('Already patched', path)
		return

	anchor = 'elseif(HOST_WASM)\n    set (CMAKE_ASM_COMPILER_VERSION "${CMAKE_C_COMPILER_VERSION}")\n'
	patch = (
		'elseif(HOST_WASM)\n'
		f'    # {marker}\n'
		'    set (CMAKE_ASM_COMPILER_ID "${CMAKE_C_COMPILER_ID}")\n'
		'    set (CMAKE_ASM_COMPILER_VERSION "${CMAKE_C_COMPILER_VERSION}")\n'
	)
	if text.count(anchor) != 1:
		raise SystemExit(f'Cannot patch the browser Mono ASM compiler ID, unique anchor not found in {path}')

	path.write_text(text.replace(anchor, patch, 1), encoding='utf-8')
	log('Patched', path, '- inherited the Emscripten C compiler ID for ASM')


def patch_runtime_browser_host_compile_options(runtime_root: Path) -> None:
	path = runtime_root / 'src' / 'mono' / 'CMakeLists.txt'
	text = path.read_text(encoding='utf-8')
	marker = '(FOnline Patch) Keep browser target options compatible with the host compiler'

	optimization = (
		'elseif(TARGET_SYSTEM_NAME STREQUAL "emscripten")\n'
		'  set(TARGET_BROWSER 1)\n'
		'  if (CMAKE_BUILD_TYPE STREQUAL "Release")\n'
		'    add_compile_options(-Os)\n'
		'  endif()\n'
	)
	optimized = optimization.replace('    add_compile_options(-Os)\n', f'    # {marker}\n    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-Os>)\n')
	browser_flags = (
		'  if (HOST_BROWSER)\n'
		'    set(llvm_cxxflags "-I${LLVM_PREFIX}/include ${MONO_cxx_include} ${MONO_cxx_std_version} ${MONO_stdlib} -fno-rtti -D__STDC_CONSTANT_MACROS -D__STD_FORMAT_MACROS -D__STDC_LIMIT_MACROS")\n'
		'  else()\n'
	)
	windows_flags = browser_flags.replace(
		'  else()\n',
		'  elseif(HOST_WIN32)\n'
		'    set(llvm_cxxflags "-I${LLVM_PREFIX}/include ${MONO_cxx_include} ${MONO_cxx_std_version} ${MONO_stdlib} -D__STDC_CONSTANT_MACROS -D__STD_FORMAT_MACROS -D__STDC_LIMIT_MACROS")\n'
		'  else()\n',
	)

	if marker in text:
		if text.count(optimized) != 1 or text.count(windows_flags) != 1:
			raise SystemExit(f'Cannot verify browser runtime host options, patched anchors not found in {path}')
		log('Already patched', path)
		return

	if text.count(optimization) != 1 or text.count(browser_flags) != 1:
		raise SystemExit(f'Cannot patch browser runtime host options, unique anchors not found in {path}')

	text = text.replace(optimization, optimized, 1).replace(browser_flags, windows_flags, 1)
	path.write_text(text, encoding='utf-8')
	log('Patched', path, '- corrected browser runtime host compiler options')


def patch_runtime_browser_zlib_dispatch(runtime_root: Path) -> None:
	path = runtime_root / 'src' / 'native' / 'external' / 'zlib-ng.cmake'
	text = path.read_text(encoding='utf-8')
	marker = '(FOnline Patch) Browser zlib dispatch avoids LLVM PIC call miscompilation'

	anchor = 'FetchContent_MakeAvailable(fetchzlibng)\n'
	# TemporaryCompat: review BrowserMonoZlibPicDispatch by 2027-01-20.
	# Only initial-dispatch stubs lose optimization; selected compression implementations stay optimized
	patch = (
		f'\n# {marker}\n'
		'if(CLR_CMAKE_TARGET_BROWSER)\n'
		'  set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/zlib-ng/functable.c"\n'
		'    TARGET_DIRECTORY zlib APPEND PROPERTY COMPILE_OPTIONS -O0)\n'
		'endif()\n'
	)

	if marker in text:
		if text.count(marker) != 1 or text.count(anchor) != 1 or text.count(anchor + patch) != 1:
			raise SystemExit(f'Cannot verify browser zlib dispatch optimization, patched block is incomplete or ambiguous in {path}')
		log('Already patched', path)
		return

	if 'set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/zlib-ng/functable.c"' in text:
		raise SystemExit(f'Cannot verify browser zlib dispatch optimization, unmarked patch block found in {path}')

	if text.count(anchor) != 1:
		raise SystemExit(f'Cannot patch browser zlib dispatch optimization, unique anchor not found in {path}')

	path.write_text(text.replace(anchor, anchor + patch, 1), encoding='utf-8')
	log('Patched', path, '- disabled optimization only for browser zlib dispatch')


def patch_runtime_android_sources(runtime_root: Path) -> None:
	path = runtime_root / 'src/native/libs/System.Security.Cryptography.Native.Android/pal_ecc_import_export.c'
	text = path.read_text(encoding='utf-8')
	original = 'LOG_ERROR("Unuspported curve type specified: %d", curveType);'
	replacement = ('// (FOnline Patch) Match the enum argument to the unsigned variadic format\n'
		'        LOG_ERROR("Unuspported curve type specified: %u", (unsigned int)curveType);')

	if replacement in text:
		return

	if text.count(original) != 1:
		raise SystemExit(f'Cannot patch Android runtime enum format, unique anchor not found in {path}')

	path.write_text(text.replace(original, replacement, 1), encoding='utf-8')
	log('Patched Android runtime enum format:', path)


def patch_runtime_apple_sources(runtime_root: Path) -> None:
	patches = {
		'src/mono/CMakeLists.txt': (
			('cmake_minimum_required(VERSION 3.20)\n',
			 'cmake_minimum_required(VERSION 3.20)\n\n'
			 '# (FOnline Patch) Apple linkers rescan static archives; emit each dependency once\n'
			 'if(POLICY CMP0156)\n  cmake_policy(SET CMP0156 NEW)\nendif()\n'
			 'if(POLICY CMP0179)\n  cmake_policy(SET CMP0179 NEW)\nendif()\n'),
		),
		'src/mono/mono/mini/mini-generic-sharing.c': (
			('\tgint16 pindex;\n\tint args_start;\n\tstatic GHashTable *cache;',
			 '\tgint16 pindex;\n#ifndef DISABLE_JIT // (FOnline Patch) The argument offset is only consumed by JIT emission\n\tint args_start;\n#endif\n\tstatic GHashTable *cache;'),
			('\targs_start = pindex;\n\tif (sig->hasthis)\n\t\targs_start ++;',
			 '#ifndef DISABLE_JIT\n\targs_start = pindex;\n\tif (sig->hasthis)\n\t\targs_start ++;\n#endif'),
		),
		'src/mono/mono/mini/mini-arm64.c': (
			('static char opcode_simd_status[OP_LAST - OP_START];',
			 '#ifndef DISABLE_JIT // (FOnline Patch) The SIMD opcode table is only used by the JIT\nstatic char opcode_simd_status[OP_LAST - OP_START];\n#endif'),
		),
		'src/native/eventpipe/ep-session.c': (
			('const int max_static_io_capacity = 30;',
			 'enum { max_static_io_capacity = 30 }; // (FOnline Patch) A C array bound requires an integer constant expression'),
			('const int extension_activity_ids_max_len = 2 * (1 + EP_ACTIVITY_ID_SIZE);',
			 'enum { extension_activity_ids_max_len = 2 * (1 + EP_ACTIVITY_ID_SIZE) }; // (FOnline Patch) Keep the activity buffer a fixed-size C array'),
		),
		'src/native/libs/System.Native/pal_interfaceaddresses.c': (
			('uint8_t* buffer = malloc(byteCount);',
			 'uint8_t* buffer = (uint8_t*)malloc(byteCount); // (FOnline Patch) Explicit C/C++ pointer conversion'),
			('        buffer = malloc(byteCount);',
			 '        buffer = (uint8_t*)malloc(byteCount); // (FOnline Patch) Explicit C/C++ pointer conversion'),
		),
		'src/native/libs/System.Native/pal_process.c': (
			('getGroupsBuffer = malloc(sizeof(uint32_t) * Int32ToSizeT(groupsLength));',
			 'getGroupsBuffer = (uint32_t*)malloc(sizeof(uint32_t) * Int32ToSizeT(groupsLength)); // (FOnline Patch) Explicit C/C++ pointer conversion'),
		),
		'src/native/libs/System.Native/pal_signal.c': (
			('*posixSignal = signalCode;',
			 '*posixSignal = (PosixSignal)signalCode; // (FOnline Patch) Preserve the unrecognized native signal in the enum storage'),
		),
		'src/native/libs/System.Net.Security.Native/pal_gssapi.c': (
			("char* ptrSlash = memchr(inputName, '/', inputNameLen);",
			 "char* ptrSlash = (char*)memchr(inputName, '/', inputNameLen); // (FOnline Patch) Explicit C/C++ pointer conversion"),
		),
		'src/native/libs/System.Native/pal_networking.c': (
			('    struct ifaddrs* addrs = NULL;\n#endif',
			 '    struct ifaddrs* addrs = NULL;\n'
			 '    // (FOnline Patch) Declare cleanup-scope locals before any jump to cleanup\n'
			 '    char name[_POSIX_HOST_NAME_MAX];\n    bool includeIPv4Loopback = true;\n    bool includeIPv6Loopback = true;\n#endif'),
			('    char name[_POSIX_HOST_NAME_MAX];\n    result = gethostname((char*)name, _POSIX_HOST_NAME_MAX);\n\n    bool includeIPv4Loopback = true;\n    bool includeIPv6Loopback = true;',
			 '    // (FOnline Patch) Loopback flags are initialized before cleanup jumps\n    result = gethostname((char*)name, _POSIX_HOST_NAME_MAX);'),
		),
		'src/native/libs/configure.cmake': (
			('        int dummy = getdomainname(name, namelen);',
			 '        // (FOnline Patch) A signature mismatch must fail even when warnings are disabled\n'
			 '        char signature_matches[__builtin_types_compatible_p(__typeof__(&getdomainname), int (*)(char*, size_t)) ? 1 : -1];\n'
			 '        int dummy = getdomainname(name, namelen);\n'
			 '        (void)signature_matches;'),
			('HAVE_GETDOMAINNAME_SIZET)',
			 'HAVE_GETDOMAINNAME_SIZET_EXACT)\n'
			 '# (FOnline Patch) Recheck caches populated by the former warning-based probe\n'
			 'set(HAVE_GETDOMAINNAME_SIZET "${HAVE_GETDOMAINNAME_SIZET_EXACT}")'),
		),
	}

	for relative, replacements in patches.items():
		path = runtime_root / relative
		text = path.read_text(encoding='utf-8')
		if relative == 'src/native/libs/configure.cmake':
			legacy_probe = ('        // (FOnline Patch) Compare the parameter type; a constant length can hide narrowing\n'
				'        int (*getdomainname_sizet)(char*, size_t) = getdomainname;\n'
				'        int dummy = getdomainname_sizet(name, namelen);')
			if legacy_probe in text:
				if text.count(legacy_probe) != 1:
					raise SystemExit(f'Cannot upgrade the Apple runtime signature probe, unique anchor not found in {path}')

				text = text.replace(legacy_probe, '        int dummy = getdomainname(name, namelen);', 1)

		for anchor, replacement in replacements:
			if replacement in text:
				continue

			if text.count(anchor) != 1:
				raise SystemExit(f'Cannot patch the Apple runtime source, unique anchor not found in {path}: {anchor.strip()}')

			text = text.replace(anchor, replacement, 1)

		path.write_text(text, encoding='utf-8')
		log('Patched Apple runtime source:', path)


def patch_runtime_ios_sources(runtime_root: Path) -> None:
	path = runtime_root / 'src/native/libs/System.Globalization.Native/pal_collation.m'
	text = path.read_text(encoding='utf-8')
	marker = '// (FOnline Patch) Collation helpers consume signed option masks without an enum round trip'
	if marker not in text:
		if text.count('(CompareOptions)comparisonOptions') != 9 or text.count('(CompareOptions)options') != 2:
			raise SystemExit(f'Cannot patch iOS collation option casts, expected anchors not found in {path}')

		text = text.replace('(CompareOptions)comparisonOptions', 'comparisonOptions').replace('(CompareOptions)options', 'options')
		text = text.replace('        if (!IsComparisonOptionSupported(', '        ' + marker + '\n        if (!IsComparisonOptionSupported(')
		path.write_text(text, encoding='utf-8')
		log('Patched iOS collation option casts:', path)

	path = runtime_root / 'src/native/libs/System.Native/pal_networking.c'
	text = path.read_text(encoding='utf-8')
	original = '    size_t bufferLength = Min((size_t)count, 80 * 1024 * sizeof(char));'
	replacement = '    // (FOnline Patch) The buffer bound is initialized before any jump to error'
	if replacement not in text:
		anchor = '    char* buffer = NULL;\n\n    // Save the original input file position'
		if text.count(anchor) != 1 or text.count(original) != 1:
			raise SystemExit(f'Cannot patch iOS sendfile cleanup, unique anchors not found in {path}')

		text = text.replace(original, replacement, 1)
		text = text.replace(anchor, '    char* buffer = NULL;\n' + original + '\n\n    // Save the original input file position', 1)
		path.write_text(text, encoding='utf-8')
		log('Patched iOS sendfile cleanup:', path)

	path = runtime_root / 'src/native/libs/System.Native/pal_io.c'
	text = path.read_text(encoding='utf-8')
	marker = '// (FOnline Patch) SDK declarations do not guarantee availability on the running Apple OS'
	for operation in ('Read', 'Write'):
		signature = f'int64_t SystemNative_P{operation}V('
		if text.count(signature) != 1:
			raise SystemExit(f'Cannot patch iOS vector I/O, unique signature not found in {path}: {signature}')

		start = text.index(signature)
		end = text.index('\n}\n', start) + len('\n}\n')
		original = text[start:end]
		if marker in original:
			continue

		condition = f'#if HAVE_P{operation.upper()}V && !defined(TARGET_WASM)'
		parts = original.split(condition, 1)
		if len(parts) != 2 or parts[1].count('\n#else\n') != 1 or parts[1].count('\n#endif\n') != 1:
			raise SystemExit(f'Cannot patch iOS vector I/O, expected native/fallback branches not found in {path}: {signature}')

		branch, remainder = parts[1].split('\n#else\n', 1)
		fallback, footer = remainder.split('\n#endif\n', 1)
		branch_comment, branch = branch.split('\n', 1)
		indent = lambda block: '\n'.join('    ' + line if line else '' for line in block.split('\n'))
		replacement = (parts[0] + condition + branch_comment + '\n'
			'#if defined(TARGET_APPLE)\n    ' + marker + '\n'
			'    if (__builtin_available(macOS 11.0, iOS 14.0, tvOS 14.0, watchOS 7.0, *))\n#endif\n'
			'    {\n' + indent(branch) + '\n    }\n'
			'#if defined(TARGET_APPLE)\n    else\n#endif\n#endif\n'
			f'#if !HAVE_P{operation.upper()}V || defined(TARGET_WASM) || defined(TARGET_APPLE)\n'
			'    {\n' + indent(fallback) + '\n    }\n#endif\n' + footer)
		text = text.replace(original, replacement, 1)

	path.write_text(text, encoding='utf-8')
	log('Patched iOS vector I/O availability:', path)


def patch_runtime_android_x86_atomics(runtime_root: Path) -> None:
	path = runtime_root / 'src' / 'mono' / 'mono' / 'utils' / 'atomic.h'
	text = path.read_text(encoding='utf-8')
	anchor = '#if !defined (BROKEN_64BIT_ATOMICS_INTRINSIC)\n'
	atomics = '''#if defined (HOST_ANDROID) && defined (HOST_X86)
/* (FOnline Patch) Android x86 permits four-byte-aligned gint64 storage; cmpxchg8b preserves that ABI without a GC-unsafe library lock */
static inline gint64 mono_atomic_cas_i64(volatile gint64 *dest, gint64 exch, gint64 comp)
{
	__asm__ __volatile__ ("lock; cmpxchg8b %1"
		: "+A" (comp), "+m" (*dest)
		: "b" ((guint32)exch), "c" ((guint32)((guint64)exch >> 32))
		: "memory", "cc");
	return comp;
}

static inline gint64 mono_atomic_fetch_add_i64(volatile gint64 *dest, gint64 add)
{
	gint64 old_val = 0, expected;
	do {
		expected = old_val;
		old_val = mono_atomic_cas_i64 (dest, (gint64)((guint64)expected + (guint64)add), expected);
	} while (old_val != expected);
	return old_val;
}

static inline gint64 mono_atomic_add_i64(volatile gint64 *dest, gint64 add)
{
	return (gint64)((guint64)mono_atomic_fetch_add_i64 (dest, add) + (guint64)add);
}

static inline gint64 mono_atomic_inc_i64(volatile gint64 *dest)
{
	return mono_atomic_add_i64 (dest, 1);
}

static inline gint64 mono_atomic_dec_i64(volatile gint64 *dest)
{
	return mono_atomic_add_i64 (dest, -1);
}

static inline gint64 mono_atomic_load_i64(volatile gint64 *src)
{
	return mono_atomic_cas_i64 (src, 0, 0);
}

#elif !defined (BROKEN_64BIT_ATOMICS_INTRINSIC)
'''
	exchange_anchor = '''static inline gint64 mono_atomic_xchg_i64(volatile gint64 *val, gint64 new_val)
{
	gint64 old_val;
	do {
		old_val = *val;
	} while (mono_atomic_cas_i64 (val, new_val, old_val) != old_val);
	return old_val;
}'''
	exchange = '''static inline gint64 mono_atomic_xchg_i64(volatile gint64 *val, gint64 new_val)
{
#if defined (HOST_ANDROID) && defined (HOST_X86)
	/* (FOnline Patch) Seed retries from CAS observations instead of a potentially torn plain load */
	gint64 old_val = 0, expected;
	do {
		expected = old_val;
		old_val = mono_atomic_cas_i64 (val, new_val, expected);
	} while (old_val != expected);
#else
	gint64 old_val;
	do {
		old_val = *val;
	} while (mono_atomic_cas_i64 (val, new_val, old_val) != old_val);
#endif
	return old_val;
}'''

	for original, replacement in ((anchor, atomics), (exchange_anchor, exchange)):
		if replacement in text:
			continue

		if text.count(original) != 1:
			raise SystemExit(f'Cannot patch Android x86 Mono atomics, unique anchor not found in {path}: {original.splitlines()[0]}')

		text = text.replace(original, replacement, 1)

	path.write_text(text, encoding='utf-8')
	log('Patched Android x86 runtime atomics:', path)


# The targets the NDK's own compiler wrappers name; r30 rejects the unversioned ones Mono's offsets tool uses
MONO_ANDROID_OFFSETS_TOOL_TARGETS = {
	'--target=i386---android': '--target=i686-linux-android21',
	'--target=x86_64---android': '--target=x86_64-linux-android21',
	'--target=arm---androideabi': '--target=armv7a-linux-androideabi21',
	'--target=aarch64---android': '--target=aarch64-linux-android21',
}

# An Android target adds no include roots of its own, so the sysroot is named where the unversioned triple had
# the sysroot's headers added for it. The API level argument precedes the sysroot only in the Android block
MONO_ANDROID_OFFSETS_TOOL_INCLUDE_ROOTS = (
	'\t\t\tself.target_args += [android_api_level]\n\t\t\tself.target_args += ["-isysroot", args.sysroot]\n',
	'\t\t\tself.target_args += [android_api_level]\n\t\t\tself.target_args += ["-isysroot", args.sysroot]\n'
	'\t\t\t# (FOnline Patch) Android targets carry the API level the NDK headers require\n'
	'\t\t\tself.target_args += ["-nostdinc", "-isystem", args.sysroot + "/usr/include"]\n',
)


def patch_runtime_android_offsets_tool(runtime_root: Path) -> None:
	# Only a triple with an API level defines the minimum SDK version the NDK headers require, and they fail
	# the target outright without it
	path = runtime_root / 'src' / 'mono' / 'mono' / 'offsets' / 'offsets-tool.py'
	text = path.read_text(encoding='utf-8')
	anchor, include_roots = MONO_ANDROID_OFFSETS_TOOL_INCLUDE_ROOTS

	if include_roots in text:
		return

	for needle in (*MONO_ANDROID_OFFSETS_TOOL_TARGETS, anchor):
		if text.count(needle) != 1:
			raise SystemExit(f'Cannot patch the Android runtime offsets tool, unique anchor not found in {path}: {needle.splitlines()[0]}')

	patched = text.replace(anchor, include_roots, 1)
	for needle, replacement in MONO_ANDROID_OFFSETS_TOOL_TARGETS.items():
		patched = patched.replace(needle, replacement, 1)

	path.write_text(patched, encoding='utf-8')
	log('Patched Android runtime offsets tool:', path, '- targets with an API level and the sysroot include root')


# Clang's C++-compatibility advice that the runtime's native shims draw; the shims stay C
MONO_ANDROID_SHIM_WARNINGS = ('implicit-void-ptr-cast', 'implicit-int-enum-cast', 'jump-bypasses-init')
MONO_ANDROID_SHIM_WARNING_LIST_ANCHOR = (
	'        check_c_compiler_flag(-Wpre-c11-compat COMPILER_SUPPORTS_W_PRE_C11_COMPAT)\n'
	'        if (COMPILER_SUPPORTS_W_PRE_C11_COMPAT)\n'
	'            add_compile_options(-Wno-pre-c11-compat)\n'
	'        endif()\n'
)
MONO_ANDROID_SHIM_WARNING_LIST_MARKER = '        # (FOnline Patch) Newer Clang reports C++-compatibility advice for these C shims\n'


def patch_runtime_android_shim_warnings(runtime_root: Path) -> None:
	# Upstream compiles the shims with -Weverything and exempts what it does not act on through checked options;
	# a newer NDK Clang reports three more kinds than the pinned list knows
	path = runtime_root / 'src' / 'native' / 'libs' / 'CMakeLists.txt'
	text = path.read_text(encoding='utf-8')

	if MONO_ANDROID_SHIM_WARNING_LIST_MARKER in text:
		return

	if text.count(MONO_ANDROID_SHIM_WARNING_LIST_ANCHOR) != 1:
		raise SystemExit(f'Cannot patch the Android runtime shim warning list, unique anchor not found in {path}')

	patch = '\n' + MONO_ANDROID_SHIM_WARNING_LIST_MARKER
	for warning in MONO_ANDROID_SHIM_WARNINGS:
		variable = f'COMPILER_SUPPORTS_WNO_{warning.upper().replace("-", "_")}'
		patch += (
			f'        check_c_compiler_flag(-Wno-{warning} {variable})\n'
			f'        if ({variable})\n'
			f'            add_compile_options(-Wno-{warning})\n'
			'        endif()\n'
		)

	path.write_text(text.replace(MONO_ANDROID_SHIM_WARNING_LIST_ANCHOR, MONO_ANDROID_SHIM_WARNING_LIST_ANCHOR + patch, 1), encoding='utf-8')
	log('Patched Android runtime shim warnings:', path, '- C++-compatibility advice exempted like the upstream list')


def resolve_interop_shim_dir(runtime_root: Path, os_name: str, arch: str, config: str) -> Path:
	native_root = runtime_root / 'artifacts' / 'bin' / 'native'
	candidates = sorted(native_root.glob(f'*-{os_name}-{config}-{arch}'))

	if not candidates:
		raise SystemExit(f'Interop shim libraries not found: {native_root}/*-{os_name}-{config}-{arch}')

	return candidates[-1]


def resolve_minipal_libraries(runtime_root: Path, os_name: str, arch: str, config: str) -> list[Path]:
	# The shims call into minipal (SystemNative_GetTimestamp needs minipal_hires_ticks), and it is only
	# ever produced under the intermediate obj tree, so it is picked up separately from the shims.
	# The file name follows the target toolchain rather than the host: libminipal.a where CMake applies
	# the Unix prefix, minipal.lib on MSVC. aotminipal is a different library and stays out
	obj_root = runtime_root / 'artifacts' / 'obj' / 'native'
	return sorted(path
		for parent in obj_root.glob(f'*-{os_name}-{config}-{arch}')
		for path in (parent / 'minipal').rglob('*')
		if path.suffix.lower() in ('.a', '.lib') and path.stem.lower() in ('minipal', 'libminipal'))


def copy_browser_runtime_glue(runtime_root: Path, output_lib_dir: Path, os_name: str, arch: str, config: str) -> None:
	# Mono's browser runtime imports its scheduler, crypto and startup helpers from JavaScript, so the
	# Emscripten link needs these next to the archives; the rsp files carry dotnet's own link options
	native_dir = resolve_interop_shim_dir(runtime_root, os_name, arch, config)
	glue_dir = native_dir / 'src' / 'es6'
	glue_paths = sorted(glue_dir.glob('dotnet.es6.*.js'))

	if not glue_paths:
		raise SystemExit(f'Browser runtime glue not found: {glue_dir}')

	target_dir = output_lib_dir / 'es6'
	ensure_dir(target_dir)

	for glue_path in glue_paths:
		log('Copy browser runtime glue', glue_path.name)
		shutil.copy2(glue_path, target_dir / glue_path.name)

	for rsp_path in sorted((native_dir / 'src').glob('emcc-*.rsp')):
		log('Copy browser link options', rsp_path.name)
		shutil.copy2(rsp_path, output_lib_dir / rsp_path.name)


def copy_interop_shim_libraries(runtime_root: Path, output_lib_dir: Path, os_name: str, arch: str, config: str) -> None:
	shim_dir = resolve_interop_shim_dir(runtime_root, os_name, arch, config)
	# Static archives only: the shims are linked into the host binary and reached through the engine's
	# Mono dl fallback, because Windows and WebAssembly cannot resolve them as shared libraries
	shim_paths = sorted(path for pattern in ('*.a', '*.lib') for path in shim_dir.glob(pattern))

	if not shim_paths:
		raise SystemExit(f'Interop shim libraries not found: {shim_dir}')

	minipal_paths = resolve_minipal_libraries(runtime_root, os_name, arch, config)

	if not minipal_paths:
		obj_root = runtime_root / 'artifacts' / 'obj' / 'native'
		seen = sorted(str(path.relative_to(obj_root)) for parent in obj_root.glob(f'*-{os_name}-{config}-{arch}') for path in (parent / 'minipal').rglob('*') if path.is_file())
		raise SystemExit(f'Interop shim dependency minipal not found under: {obj_root}/*-{os_name}-{config}-{arch}/minipal (found: {", ".join(seen) if seen else "nothing"})')

	shim_paths.extend(minipal_paths)

	ensure_dir(output_lib_dir)

	for shim_path in shim_paths:
		log('Copy interop shim', shim_path.name)
		shutil.copy2(shim_path, output_lib_dir / shim_path.name)


def setup_mono(os_name: str, arch: str, config: str, env: Mapping[str, str]) -> None:
	# A published runtime tree stands in for the source build. It is what makes a Windows target
	# reachable from a Linux host at all: dotnet/runtime builds with the host's own toolchain and has
	# no Windows cross-target, so that combination has to be produced on Windows and carried over
	prebuilt_root = env.get('FO_MANAGED_RUNTIME_PREBUILT', '')

	if os_name == 'windows' and os.name != 'nt' and not prebuilt_root:
		raise SystemExit(
			'Managed runtime for the requested Windows target cannot be built on this host: dotnet/runtime has no Windows cross-target. '
			'Build it on Windows and point FO_MANAGED_RUNTIME_PREBUILT at the published output/mono/<triplet> tree')

	layout = resolve_mono_layout(os_name, arch, config, env)
	remove_other_runtime_markers(layout.workspace, layout.runtime_version)

	if prebuilt_root:
		adopt_prebuilt_mono(Path(prebuilt_root), layout.workspace, layout.publish_triplet, layout.ready_marker)
		log(f'Runtime {layout.publish_triplet} is ready (prebuilt)!')
		return

	# The published tree is the product; the clone and build markers only make an unfinished build resumable, so a tree
	# restored from the cache has neither, and a second build directory sharing the workspace must not rebuild beneath it
	if layout.ready_marker.exists():
		if is_published_mono_tree(layout.output_dir, os_name):
			log(f'Runtime {layout.publish_triplet} is ready!')
			return

		log('Recover incomplete managed runtime:', layout.output_dir)
		reset_marker(layout.ready_marker)

	# The runtime build takes most of a CI build job and nothing the cache name leaves out changes its output, so a job
	# takes a tree another job published. A local FO_DOTNET_RUNTIME_ROOT is not the pinned source and is never shared
	cache_name = ''

	if os.environ.get(WORKSPACE_CACHE_VAR) and not env.get('FO_DOTNET_RUNTIME_ROOT'):
		cache_name = build_mono_workspace_cache_name(os_name, arch, config, env)

		if restore_mono_workspace_cache(cache_name, layout):
			layout.ready_marker.touch()
			log(f'Runtime {layout.publish_triplet} is ready (cached)!')
			return

		# What is published to the cache comes from a fresh clone and build, never from a source or object tree an
		# earlier build left under markers that do not record the current build code
		reset_marker(layout.clone_marker)
		reset_marker(layout.built_marker)

	remove_incomplete_runtime_bootstrap(layout.runtime_root)
	build_mono(os_name, arch, config, env)

	missing = missing_mono_runtime_files(layout.output_dir, os_name)
	if missing:
		reset_marker(layout.ready_marker)
		raise SystemExit(f'Incomplete published managed runtime for {layout.publish_triplet}: {", ".join(missing)}')

	if cache_name:
		workspace_cache_store_tree(cache_name, layout.workspace / cache_name, layout.output_dir, 'managed runtime')

	log(f'Runtime {layout.publish_triplet} is ready!')


def remove_other_runtime_markers(workspace: Path, runtime_version: str) -> None:
	# One workspace holds one runtime source tree and one published tree per triplet, so a marker of another
	# version or source patch set describes files that no longer exist; kept, it makes a later build skip the runtime
	if not workspace.is_dir():
		return

	for path in workspace.iterdir():
		if path.is_file() and MONO_MARKER_NAME.fullmatch(path.name) and not is_current_runtime_marker(path.name, runtime_version):
			remove_path_if_exists(path)
			log('Removed runtime marker of another version:', path)


def is_current_runtime_marker(name: str, runtime_version: str) -> bool:
	# A marker of the current version ends with the suffix a target resolves to, which a marker written before
	# one of its source patches changed does not
	if name == f'CLONED_{runtime_version}':
		return True

	if not name.startswith((f'BUILT_{runtime_version}_', f'READY_{runtime_version}_')):
		return False

	return any(name.endswith(resolve_mono_marker_suffix(target)) for target in ('', 'browser', 'android', 'osx', 'linux', 'windows'))


def remove_incomplete_runtime_bootstrap(runtime_root: Path) -> None:
	# Arcade installs its bootstrap SDK only while .dotnet/sdk/<version> is absent, so an install a cancelled job cut
	# short - the SDK directory there, the shared runtime it needs missing - would fail every build on this tree
	bootstrap_root = runtime_root / '.dotnet'
	sdk_dir = bootstrap_root / 'sdk'
	shared_dir = bootstrap_root / 'shared' / 'Microsoft.NETCore.App'

	if not sdk_dir.is_dir() or not any(path.is_dir() for path in sdk_dir.iterdir()):
		return

	if shared_dir.is_dir() and any(path.is_dir() for path in shared_dir.iterdir()):
		return

	log('Remove incomplete runtime bootstrap SDK:', bootstrap_root)
	remove_path_if_exists(bootstrap_root)


def resolve_mono_layout(os_name: str, arch: str, config: str, env: Mapping[str, str]) -> MonoLayout:
	# dotnet/runtime build expects ARMv7 32-bit as 'arm', but our project-wide arch
	# convention uses 'arm32' to make bit-width explicit (Common.h GetCurrentBinaryUpdateTargetName,
	# packager mapping). Translate at this single boundary so the rest of the codebase stays consistent
	dotnet_runtime_arch = 'arm' if arch == 'arm32' else arch
	runtime_triplet = f'{os_name}.{dotnet_runtime_arch}.{config}'
	publish_triplet = f'{os_name}.{arch}.{config}'
	workspace = Path(env['FO_WORKSPACE'])
	runtime_version = env['FO_DOTNET_RUNTIME'].replace('/', '_').replace('\\', '_')
	marker_suffix = resolve_mono_marker_suffix(os_name)

	return MonoLayout(
		dotnet_runtime_arch=dotnet_runtime_arch,
		runtime_version=runtime_version,
		runtime_triplet=runtime_triplet,
		publish_triplet=publish_triplet,
		workspace=workspace,
		runtime_root=workspace / 'runtime',
		output_dir=workspace / 'output' / 'mono' / publish_triplet,
		clone_marker=workspace / f'CLONED_{runtime_version}',
		built_marker=workspace / f'BUILT_{runtime_version}_{runtime_triplet}{marker_suffix}',
		ready_marker=workspace / f'READY_{runtime_version}_{publish_triplet}{marker_suffix}',
	)


def build_mono(os_name: str, arch: str, config: str, env: Mapping[str, str]) -> None:
	# Everything reachable from here is part of the workspace cache key (resolve_mono_workspace_cache_identity), so
	# code that shapes the published tree belongs here and code that does not stays out
	layout = resolve_mono_layout(os_name, arch, config, env)
	runtime_root = layout.runtime_root

	def clone_runtime() -> None:
		if runtime_root.exists():
			log('Remove previous repository')
			remove_path_if_exists(runtime_root)
		dotnet_runtime_root = env.get('FO_DOTNET_RUNTIME_ROOT', '')
		if dotnet_runtime_root:
			log('Copy runtime')
			copy_directory(dotnet_runtime_root, runtime_root)
		else:
			log('Clone runtime')
			clone_git_repo(runtime_root, 'https://github.com/dotnet/runtime.git', branch_name=env['FO_DOTNET_RUNTIME'], depth=1, long_paths=True)

		patch_runtime_sources(runtime_root)

	run_marker_step(layout.clone_marker, 'Prepare runtime source', clone_runtime)

	def build_runtime() -> None:
		patch_runtime_zlib_warning_level(runtime_root)

		if os_name == 'browser':
			patch_runtime_browser_asm_compiler(runtime_root)
			patch_runtime_browser_host_compile_options(runtime_root)
			patch_runtime_browser_zlib_dispatch(runtime_root)

		if os_name == 'linux':
			patch_runtime_linux_signal_actions(runtime_root)

		if os_name in ('osx', 'ios', 'iossimulator'):
			patch_runtime_apple_sources(runtime_root)

		if os_name in ('ios', 'iossimulator'):
			patch_runtime_ios_sources(runtime_root)

		if os_name == 'android':
			patch_runtime_android_sources(runtime_root)
			patch_runtime_android_x86_atomics(runtime_root)
			patch_runtime_android_offsets_tool(runtime_root)
			patch_runtime_android_shim_warnings(runtime_root)

		if os_name == 'windows':
			patch_runtime_windows_embedded_debug_info(runtime_root)
			patch_runtime_windows_7_stack_bounds(runtime_root)
			patch_runtime_windows_suspend_retry(runtime_root)

		# The targets with a 32-bit architecture, where the JIT implements no hardware intrinsic class
		if os_name in ('windows', 'android'):
			patch_runtime_isa_is_supported_fallback(runtime_root)

		discard_runtime_local_tasks_semaphore(runtime_root)
		run_runtime_build(['-os', os_name, '-arch', layout.dotnet_runtime_arch, '-c', config, '-subset', resolve_mono_runtime_subset(os_name), *resolve_mono_cmake_args()], runtime_root, target_os=os_name)

	run_marker_step(layout.built_marker, 'Build runtime', build_runtime)

	def publish_runtime() -> None:
		output_dir = layout.output_dir
		input_dir = runtime_root / 'artifacts' / 'obj' / 'mono' / layout.runtime_triplet / 'out'
		if not input_dir.is_dir():
			raise SystemExit(f'Files not found: {input_dir}')
		class_library_dir = resolve_runtime_pack_class_library_dir(runtime_root, os_name, layout.dotnet_runtime_arch, config)
		class_libraries = sorted(path for path in class_library_dir.glob('*.dll') if path.name != 'System.Private.CoreLib.dll')
		if not class_libraries:
			raise SystemExit(f'Target class libraries not found: {class_library_dir}')
		corelib_path = runtime_root / 'artifacts' / 'bin' / 'mono' / layout.runtime_triplet / 'IL' / 'System.Private.CoreLib.dll'
		if not corelib_path.is_file():
			raise SystemExit(f'Mono System.Private.CoreLib not found: {corelib_path}')

		ensure_empty_dir(output_dir)
		log('Copy from', input_dir, 'to', output_dir)
		copy_directory(input_dir, output_dir, dirs_exist_ok=True)

		netcoreapp_dir = output_dir / 'lib' / 'netcoreapp'
		ensure_empty_dir(netcoreapp_dir)
		log('Copy class libraries from', class_library_dir)
		for assembly_path in class_libraries:
			shutil.copy2(assembly_path, netcoreapp_dir / assembly_path.name)
		shutil.copy2(corelib_path, netcoreapp_dir / corelib_path.name)

		copy_interop_shim_libraries(runtime_root, output_dir / 'lib', os_name, layout.dotnet_runtime_arch, config)

		if os_name == 'browser':
			copy_browser_runtime_glue(runtime_root, output_dir / 'lib', os_name, layout.dotnet_runtime_arch, config)

	run_marker_step(layout.ready_marker, f'Publish runtime {layout.publish_triplet}', publish_runtime)


def resolve_runtime_pack_class_library_dir(runtime_root: Path, os_name: str, arch: str, config: str) -> Path:
	# libs.sfx places the target's class libraries in its runtime pack, named by dotnet's portable RID
	# (eng/RuntimeIdentifier.props spells the Windows OS 'win'); the target framework folder is the only one
	rid = f'{"win" if os_name == "windows" else os_name}-{arch}'
	lib_root = runtime_root / 'artifacts' / 'bin' / f'microsoft.netcore.app.runtime.{rid}' / config / 'runtimes' / rid / 'lib'
	framework_dirs = sorted(path for path in lib_root.glob('net*') if path.is_dir()) if lib_root.is_dir() else []
	if len(framework_dirs) != 1:
		raise SystemExit(f'Expected one target framework folder of the {rid} runtime pack, found {len(framework_dirs)}: {lib_root}')
	return framework_dirs[0]


def adopt_prebuilt_mono(prebuilt_root: Path, workspace: Path, publish_triplet: str, ready_marker: Path) -> None:
	# The tree is named by its triplet so one published archive can hold several; a caller that points
	# straight at a single triplet's directory is accepted as well
	source_dir = prebuilt_root / publish_triplet if (prebuilt_root / publish_triplet).is_dir() else prebuilt_root

	os_name = publish_triplet.split('.')[0]
	missing = missing_mono_runtime_files(source_dir, os_name)
	if missing:
		raise SystemExit(f'Prebuilt managed runtime for {publish_triplet} is not a published runtime tree: {source_dir} (missing or empty: {", ".join(missing)})')

	output_dir = workspace / 'output' / 'mono' / publish_triplet
	log('Copy prebuilt runtime from', source_dir, 'to', output_dir)
	copy_directory(source_dir, output_dir, dirs_exist_ok=True)
	missing = missing_mono_runtime_files(output_dir, os_name)
	if missing:
		reset_marker(ready_marker)
		raise SystemExit(f'Incomplete published managed runtime for {publish_triplet}: {", ".join(missing)}')
	ready_marker.touch()


def build_mono_workspace_cache_name(os_name: str, arch: str, config: str, env: Mapping[str, str]) -> str:
	identity = resolve_mono_workspace_cache_identity(os_name, arch, config, env)

	# Printed because a key that differs between two jobs otherwise shows up only as a silent rebuild
	for part in identity:
		log('- managed runtime cache key part:', part)

	digest = hashlib.sha256('\n'.join(identity).encode('utf-8')).hexdigest()
	runtime_version = re.sub(r'[^A-Za-z0-9._-]+', '-', env['FO_DOTNET_RUNTIME'])
	return f'managed-runtime-{runtime_version}-{os_name}.{arch}.{config}-{digest[:32]}.tar.gz'


def resolve_mono_workspace_cache_identity(os_name: str, arch: str, config: str, env: Mapping[str, str]) -> list[str]:
	# Anything that might change the published tree is a part: a spurious miss costs one runtime build, while a stale
	# hit ships a runtime built some other way
	build_code = fingerprint_module_functions(Path(__file__).read_text(encoding='utf-8'), ('build_mono',))
	identity = [
		f'format={MONO_WORKSPACE_CACHE_FORMAT}',
		f'runtime={env["FO_DOTNET_RUNTIME"]}',
		f'target={os_name}.{arch}.{config}',
		f'subset={resolve_mono_runtime_subset(os_name)}',
		f'marker={resolve_mono_marker_suffix(os_name)}',
		f'build-code={build_code}',
	]
	identity.extend(f'{name}={env.get(name, "")}' for name in MONO_TARGET_TOOLCHAIN_PINS.get(os_name, ()))
	identity.extend(describe_mono_host_toolchain())
	return identity


def describe_mono_host_toolchain() -> list[str]:
	# dotnet/runtime compiles the archives with the host's toolchain and an engine link consumes them with its own:
	# MSVC's linker has to be at least as new as the compiler, and a Linux archive references its glibc's symbol versions
	identity = [f'host={sys.platform}-{platform.machine().lower()}']

	if os.name == 'nt':
		identity.append(f'msvc={resolve_msvc_tools_version()}')
		identity.append(f'windows-sdk={resolve_windows_sdk_version()}')
		return identity

	if sys.platform.startswith('linux'):
		try:
			os_release = platform.freedesktop_os_release()
			identity.append(f'os={os_release.get("ID", "")}-{os_release.get("VERSION_ID", "")}')
		except OSError:
			identity.append('os=unknown')

		identity.append('libc=' + '-'.join(platform.libc_ver()))

	if sys.platform == 'darwin':
		identity.append(f'xcode={describe_host_command(["xcodebuild", "-version"])}')

	identity.extend(f'{name}={os.environ[name]}' for name in ('CC', 'CXX', 'CLR_CC', 'CLR_CXX') if os.environ.get(name))

	# The runtime's init-compiler picks a clang by version among those on PATH, so every candidate is recorded
	identity.extend(f'{compiler}={describe_host_command([compiler, "--version"])}' for compiler in find_host_clang_compilers())
	return identity


def resolve_msvc_tools_version() -> str:
	# Which installation compiles the runtime depends on the VS 2022 environment and on the runtime's own vswhere query,
	# so the default toolset of every installation with C++ tools is recorded
	program_files_x86 = os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)')
	vswhere = Path(program_files_x86) / 'Microsoft Visual Studio' / 'Installer' / 'vswhere.exe'
	query = [str(vswhere), '-all', '-prerelease', '-products', '*', '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-format', 'json']

	try:
		installations = json.loads(subprocess.run(query, capture_output=True, text=True, encoding='utf-8', errors='replace', timeout=60, check=True).stdout)
	except (OSError, subprocess.SubprocessError, ValueError):
		return 'unknown'

	toolsets = sorted(
		f'{installation.get("installationVersion", "")}:'
		f'{read_first_line(Path(installation.get("installationPath", "")) / "VC" / "Auxiliary" / "Build" / "Microsoft.VCToolsVersion.default.txt")}'
		for installation in installations if isinstance(installation, dict))
	return ','.join(toolsets) or 'unknown'


def resolve_windows_sdk_version() -> str:
	include_root = Path(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)')) / 'Windows Kits' / '10' / 'Include'
	versions = [path.name for path in include_root.glob('10.*') if path.is_dir()] if include_root.is_dir() else []
	return max(versions, key=lambda name: tuple(int(part) for part in name.split('.') if part.isdigit()), default='unknown')


def find_host_clang_compilers() -> list[str]:
	names: set[str] = set()

	for directory in os.environ.get('PATH', '').split(os.pathsep):
		try:
			entries = os.listdir(directory) if directory else []
		except OSError:
			continue

		names.update(entry for entry in entries if re.fullmatch(r'clang(-\d+)?', entry) and shutil.which(entry))

	return sorted(names)


def describe_host_command(command: Sequence[str]) -> str:
	try:
		result = subprocess.run(list(command), capture_output=True, text=True, encoding='utf-8', errors='replace', timeout=60, check=False)
	except (OSError, subprocess.SubprocessError):
		return 'unavailable'

	lines = result.stdout.strip().splitlines()
	return lines[0].strip() if result.returncode == 0 and lines else 'unavailable'


def fingerprint_module_functions(source: str, roots: Sequence[str]) -> str:
	digest = hashlib.sha256()

	for name, code in collect_module_dependencies(source, roots).items():
		digest.update(name.encode('utf-8') + b'\0' + code.encode('utf-8') + b'\0')

	return digest.hexdigest()


def collect_module_dependencies(source: str, roots: Sequence[str]) -> dict[str, str]:
	# Every module-level function, class and constant the roots reach by name, with its code: an edit there changes the
	# result and an edit anywhere else in the module does not. Comments are dropped, since they change no behaviour
	module = ast.parse(source)
	definitions: dict[str, ast.stmt] = {}

	for node in module.body:
		if isinstance(node, (ast.FunctionDef, ast.ClassDef)):
			definitions[node.name] = node
		elif isinstance(node, ast.Assign):
			definitions.update((target.id, node) for target in node.targets if isinstance(target, ast.Name))
		elif isinstance(node, ast.AnnAssign) and isinstance(node.target, ast.Name):
			definitions[node.target.id] = node

	missing = [root for root in roots if root not in definitions]
	assert not missing, f'Module does not define {missing}'

	reached: set[str] = set()
	pending = list(roots)

	while pending:
		name = pending.pop()

		if name in reached or name not in definitions:
			continue

		reached.add(name)
		pending.extend(child.id for child in ast.walk(definitions[name]) if isinstance(child, ast.Name))

	comment_columns = {
		token.start[0]: token.start[1]
		for token in tokenize.generate_tokens(io.StringIO(source).readline)
		if token.type == tokenize.COMMENT
	}
	lines = source.splitlines()
	result: dict[str, str] = {}

	for name in sorted(reached):
		node = definitions[name]
		decorators = getattr(node, 'decorator_list', [])
		first_row = min([node.lineno, *(decorator.lineno for decorator in decorators)])
		code_lines = []

		for row in range(first_row, (node.end_lineno or node.lineno) + 1):
			line = lines[row - 1]

			if row in comment_columns:
				line = line[:comment_columns[row]]

				if not line.strip():
					continue

			code_lines.append(line.rstrip())

		result[name] = '\n'.join(code_lines)

	return result


def restore_mono_workspace_cache(cache_name: str, layout: MonoLayout) -> bool:
	cached_path = layout.workspace / cache_name
	ensure_dir(layout.workspace)

	if not workspace_cache_fetch(cache_name, cached_path):
		return False

	log('Unpack cached managed runtime:', cached_path)
	os_name = layout.publish_triplet.split('.')[0]
	return restore_workspace_cache_tree(cached_path, layout.output_dir.parent, layout.output_dir.name, 'managed runtime', lambda tree: is_published_mono_tree(tree, os_name))


def missing_mono_runtime_files(tree: Path, os_name: str) -> list[str]:
	# Match the embedding headers and target archives consumed by the native backend and CMake
	headers = (
		'jit/jit.h', 'metadata/appdomain.h', 'metadata/assembly.h', 'metadata/class.h',
		'metadata/debug-helpers.h', 'metadata/loader.h', 'metadata/mono-config.h',
		'metadata/mono-debug.h', 'metadata/mono-gc.h', 'metadata/object.h',
		'metadata/reflection.h', 'metadata/threads.h', 'metadata/profiler.h',
		'utils/mono-publib.h', 'utils/mono-dl-fallback.h')
	archives = [
		'monosgen-2.0', 'mono-component-debugger-stub-static',
		'mono-component-diagnostics_tracing-stub-static', 'mono-component-hot_reload-stub-static',
		'mono-component-marshal-ilgen-stub-static', 'minipal']
	if os_name != 'windows':
		archives.append('System.Native')
		if os_name != 'browser':
			archives.append('System.Globalization.Native')
		if os_name == 'linux':
			archives.append('System.Security.Cryptography.Native.OpenSsl')
		if os_name == 'browser':
			archives.extend(('mono-ee-interp', 'mono-icall-table', 'mono-wasm-simd'))
	prefix, suffix = ('', '.lib') if os_name == 'windows' else ('lib', '.a')
	required = [f'include/mono-2.0/mono/{header}' for header in headers]
	required.extend(f'lib/{prefix}{archive}{suffix}' for archive in archives)
	required.extend(('lib/netcoreapp/System.Private.CoreLib.dll', 'lib/netcoreapp/System.Runtime.dll'))

	def present(relative: str) -> bool:
		path = tree / relative
		try:
			return path.is_file() and path.stat().st_size > 0
		except OSError:
			return False

	missing = [relative for relative in required if not present(relative)]
	if os_name == 'browser' and not any(present(path.relative_to(tree).as_posix()) for path in (tree / 'lib' / 'es6').glob('dotnet.es6.*.js')):
		missing.append('lib/es6/dotnet.es6.*.js')
	return missing


def is_published_mono_tree(tree: Path, os_name: str) -> bool:
	return not missing_mono_runtime_files(tree, os_name)


def discover_clang_format() -> str:
	# An embedding project can point BuildTools at a specific clang-format binary
	# (e.g. a bundled one) through FO_CLANG_FORMAT; it still has to satisfy the
	# version-20 gate below. When unset, fall back to the system PATH lookup
	override = os.environ.get('FO_CLANG_FORMAT', '').strip()
	candidates = [override] if override else []
	candidates.extend(shutil.which(executable) for executable in ('clang-format-20', 'clang-format'))

	for path in candidates:
		if not path:
			continue

		try:
			version_output = subprocess.check_output([path, '--version'], text=True, encoding='utf-8', errors='replace')
		except (OSError, subprocess.CalledProcessError):
			continue

		match = CLANG_FORMAT_VERSION_RE.search(version_output)
		if match is not None and int(match.group(1)) == 20:
			return path

	raise SystemExit('clang-format version 20 not found (set FO_CLANG_FORMAT or install clang-format-20 on PATH)')


def read_text_strip_bom(path: Path) -> tuple[str, bool]:
	data = path.read_bytes()
	has_bom = data.startswith(UTF8_BOM)
	return data.decode('utf-8-sig'), has_bom


def detect_line_ending(content: str) -> str:
	return '\r\n' if '\r\n' in content else '\n'


def normalize_line_endings(content: str, line_ending: str) -> str:
	return content.replace('\r\n', '\n').replace('\r', '\n').replace('\n', line_ending)


def normalize_for_comparison(content: str) -> str:
	return content.replace('\r\n', '\n').replace('\r', '\n')


def differs_beyond_line_endings(original: str, formatted: str) -> bool:
	return normalize_for_comparison(original) != normalize_for_comparison(formatted)


def ensure_trailing_newline(content: str, line_ending: str) -> str:
	return content.rstrip('\r\n') + line_ending


def write_text_utf8(path: Path, content: str) -> None:
	path.write_bytes(content.encode('utf-8'))


def strip_text_bom(content: str) -> str:
	return content[1:] if content.startswith('\ufeff') else content


def _split_outside_function_bodies(text: str) -> list[tuple[int, int, bool]]:
	"""Return list of (start, end, inside_body) spans. A `{` is a function-body
	brace when the previous significant char is `)` or one of
	`else`/`do`/`try`/`catch`."""
	n = len(text)
	spans: list[tuple[int, int, bool]] = []
	body_depth = 0
	region_start = 0
	i = 0
	in_string = False
	in_char = False
	in_line_comment = False
	in_block_comment = False
	while i < n:
		c = text[i]
		nxt = text[i + 1] if i + 1 < n else ''
		if in_line_comment:
			if c == '\n':
				in_line_comment = False
			i += 1
			continue
		if in_block_comment:
			if c == '*' and nxt == '/':
				in_block_comment = False
				i += 2
				continue
			i += 1
			continue
		if in_string:
			if c == '\\':
				i += 2
				continue
			if c == '"':
				in_string = False
			i += 1
			continue
		if in_char:
			if c == '\\':
				i += 2
				continue
			if c == "'":
				in_char = False
			i += 1
			continue
		if c == '/' and nxt == '/':
			in_line_comment = True
			i += 2
			continue
		if c == '/' and nxt == '*':
			in_block_comment = True
			i += 2
			continue
		if c == '"':
			in_string = True
			i += 1
			continue
		if c == "'":
			in_char = True
			i += 1
			continue
		if c == '{':
			j = i - 1
			while j >= 0 and text[j] in ' \t\r\n':
				j -= 1
			is_body = False
			if j >= 0 and text[j] == ')':
				is_body = True
			elif j >= 0:
				end_word = j + 1
				wstart = j
				while wstart > 0 and (text[wstart - 1].isalnum() or text[wstart - 1] == '_'):
					wstart -= 1
				word = text[wstart:end_word]
				if word in ('else', 'do', 'try', 'catch'):
					is_body = True
			if is_body:
				if body_depth == 0:
					spans.append((region_start, i + 1, False))
					region_start = i + 1
				body_depth += 1
			i += 1
			continue
		if c == '}':
			if body_depth > 0:
				body_depth -= 1
				if body_depth == 0:
					spans.append((region_start, i, True))
					region_start = i
			i += 1
			continue
		i += 1
	spans.append((region_start, n, body_depth > 0))
	return spans


def fix_fos_nullable_suffix(text: str) -> str:
	# Mask string/char literals and comments so none of the repairs below touch
	# literal text (e.g. a UI string that happens to contain `(name : value)`)
	stash: list[str] = []

	def _stash(match: 're.Match[str]') -> str:
		stash.append(match.group(0))
		return f'\x00{len(stash) - 1}\x00'

	text = FOS_LITERAL_OR_COMMENT_RE.sub(_stash, text)

	spans = _split_outside_function_bodies(text)
	out: list[str] = []
	for start, end, inside_body in spans:
		chunk = text[start:end]
		if inside_body:
			chunk = FOS_NULLABLE_SUFFIX_BODY_RE.sub(_fos_repair_nullable_declaration, chunk)
		else:
			chunk = FOS_NULLABLE_SUFFIX_RE.sub(_fos_repair_nullable_declaration, chunk)
		out.append(chunk)
	result = ''.join(out)
	# Repair nullable markers inside template / cast angle brackets (call form first
	# so the space before a call's `(` is removed, then the bare declaration form)
	result = FOS_NULLABLE_ANGLE_CALL_RE.sub(lambda m: _fos_collapse_nullable_angle(m, '('), result)
	result = FOS_NULLABLE_ANGLE_RE.sub(lambda m: _fos_collapse_nullable_angle(m, ''), result)
	# Reattach the bracket nullable-element array marker (`Item ? []` -> `Item?[]`)
	result = FOS_NULLABLE_BRACKET_RE.sub(r'\1?[]', result)
	# Drop the space clang-format inserts before a named call argument's `:`
	result = FOS_NAMED_ARG_RE.sub(r'\1:', result)
	# Restore the masked literals/comments
	result = FOS_STASH_RE.sub(lambda m: stash[int(m.group(1))], result)
	return result


def _fos_repair_nullable_declaration(match: 're.Match[str]') -> str:
	boundary = match.group(3).strip()
	if boundary in ('=', '(') and _fos_statement_continues_as_ternary(match.string, match.end(), 1 if boundary == '(' else 0):
		return match.group(0)
	return f'{match.group(1)}? {match.group(2)}{match.group(3)}'


def _fos_statement_continues_as_ternary(text: str, position: int, depth: int) -> bool:
	# The rest of a ternary's true branch holds one `:` more than `?`; an initializer's own ternaries are balanced
	balance = 0
	while position < len(text):
		char = text[position]
		if char == '(':
			depth += 1
		elif char == ')':
			depth -= 1
			if depth < 0:
				break
		elif depth <= 0 and char in ';{}':
			break
		elif char == ':' and text.startswith('::', position):
			position += 1
		elif depth == 0 and char == ':':
			balance += 1
		elif depth == 0 and char == '?':
			balance -= 1
		position += 1
	return balance > 0


def format_source_text(clang_format: str, path: Path, original: str) -> str:
	# The result keeps the original line-ending convention and has no BOM; callers decide how to write it
	formatted = strip_text_bom(run_capture_text([clang_format, str(path)], log_command=False))
	formatted = ensure_trailing_newline(normalize_line_endings(formatted, detect_line_ending(original)), detect_line_ending(original))
	# clang-format takes a nullable suffix for a ternary and tears it off its type. The repair predates
	# the managed switch, so it kept the FOS name, but the syntax it fixes is the same in C#
	if path.suffix in {'.cs', '.fos'}:
		formatted = fix_fos_nullable_suffix(formatted)
	return formatted


def format_files(clang_format: str, root: Path, patterns: Sequence[str]) -> int:
	files: list[Path] = []
	for pattern in patterns:
		files.extend(sorted(root.glob(pattern)))

	changed = 0
	seen: set[Path] = set()
	unique_files: list[Path] = []
	for path in files:
		if path in seen or FORMAT_BUILD_DIRECTORIES.intersection(path.relative_to(root).parts[:-1]):
			continue
		seen.add(path)
		unique_files.append(path)
	if not unique_files:
		log('No files matched format patterns in', root)
		return 0

	progress = TerminalProgress('BuildTools')
	total = len(unique_files)

	for index, path in enumerate(unique_files, start=1):
		rel_path = path.relative_to(root).as_posix()
		progress.update(f'Formatting {index}/{total}: {rel_path}')

		original, has_bom = read_text_strip_bom(path)
		formatted = format_source_text(clang_format, path, original)
		if not differs_beyond_line_endings(original, formatted) and not has_bom:
			continue

		changed += 1
		write_text_utf8(path, formatted)
		progress.clear()
		log('Formatted:', rel_path)

	progress.finish(f'Completed, changed {changed} file(s)')
	return changed


def format_source(env: Mapping[str, str]) -> None:
	clang_format = discover_clang_format()
	format_files(clang_format, Path(env['FO_ENGINE_ROOT']) / 'Source', FORMAT_PATTERNS)


def build_toolset(target: str, env: Mapping[str, str]) -> None:
	build_dir = resolve_toolset_build_dir(env)
	if not build_dir.is_dir():
		raise SystemExit(f'Toolset build directory not found: {build_dir}')
	run_cmake_target(build_dir, 'Release', target)


def build_auxiliary(target: str, config: str, env: Mapping[str, str]) -> None:
	if target != 'effekseer-editor':
		raise SystemExit(f'Unsupported auxiliary build target: {target}')
	if os.name != 'nt':
		raise SystemExit('The Effekseer Editor auxiliary build requires Windows')

	powershell = shutil.which('pwsh') or shutil.which('powershell')
	if powershell is None:
		raise SystemExit('PowerShell was not found')

	engine_root = Path(env['FO_ENGINE_ROOT'])
	workspace = Path(env['FO_WORKSPACE'])
	output = Path(env['FO_OUTPUT'])
	run(
		[
			powershell,
			'-NoLogo',
			'-NoProfile',
			'-ExecutionPolicy',
			'Bypass',
			'-File',
			engine_root / 'BuildTools' / 'EffekseerEditor' / 'build.ps1',
			'-SourceRoot',
			engine_root / 'ThirdParty' / 'Effekseer',
			'-BuildRoot',
			# Kept deliberately short: Effekseer nests its own ExternalProject trees (ThirdParty/Build/<lib>/src/
			# ExternalProject_<lib>-build/CMakeFiles/CMakeScratch/TryCompile-*/...) under this root, and with a
			# descriptive name the deepest MSBuild tracker log exceeded the 260-character Windows path limit
			workspace / 'aux-builds' / 'efk',
			'-OutputPath',
			output / 'Binaries' / 'EffekseerEditor-Windows-win64',
			'-Configuration',
			config,
		],
		cwd=env['FO_PROJECT_ROOT'],
	)



def resolve_native_script_target(platform_name: str) -> str:
	# The `<Platform>-<Arch>` packages and the loader name a library by
	if platform_name == 'linux':
		machine = platform.machine().lower()
		if machine in ('x86_64', 'amd64'):
			return 'Linux-x64'
		if machine in ('aarch64', 'arm64'):
			return 'Linux-arm64'
		raise SystemExit(f'Native script libraries have no Linux target for this host architecture: {machine}')
	return f'Windows-{resolve_windows_binary_arch(platform_name)}'


def resolve_native_script_project_dir(env: Mapping[str, str]) -> Path:
	"""Where NativeScriptBaker writes the generated project for the project's main config."""
	import foconfig

	config_path = discover_fomain(Path(env['FO_PROJECT_ROOT']))
	parser = foconfig.ConfigParser()
	parser.loadFromFile(config_path)
	value = parser.resolveSettings(None).get(NATIVE_SCRIPT_GENERATED_DIR_SETTING, '')

	if NATIVE_SCRIPT_GENERATED_DIR_SETTING in appended_config_keys(config_path) or value.startswith('+') or '$' in value:
		raise SystemExit(f'{NATIVE_SCRIPT_GENERATED_DIR_SETTING} uses += or a $ substitution, which native-scripts-export does not resolve; pass --project')

	# A relative directory is rooted at the main config; an empty one is GeneratedSource of the toolset build that bakes
	if not value:
		return resolve_toolset_build_dir(env) / 'GeneratedSource' / 'NativeScripts'

	generated_dir = Path(value)
	if not generated_dir.is_absolute():
		generated_dir = config_path.resolve().parent / generated_dir
	return generated_dir.resolve()


def make_native_script_sanitizer_args(platform_name: str, sanitizer: str) -> list[str]:
	# The flags extend the toolchain defaults rather than replace them, as the engine's San_* configurations do
	if platform_name.startswith('win'):
		if sanitizer != 'address':
			raise SystemExit(f'MSVC builds no {sanitizer} sanitizer; Windows libraries take address only')
		# MSVC AddressSanitizer rejects /RTC1 and warns on incremental linking, so those defaults give way
		return [
			'-DCMAKE_CXX_FLAGS_INIT=/fsanitize=address',
			'-DCMAKE_CXX_FLAGS_DEBUG=/Ob0 /Od',
			'-DCMAKE_SHARED_LINKER_FLAGS_DEBUG=/debug /INCREMENTAL:NO',
			'-DCMAKE_SHARED_LINKER_FLAGS_RELWITHDEBINFO=/debug /INCREMENTAL:NO',
		]

	flags = f'-fsanitize={sanitizer} -fno-omit-frame-pointer'
	if sanitizer == 'address':
		flags += ' -fsanitize-address-use-after-return=never'
	return [f'-DCMAKE_CXX_FLAGS_INIT={flags}', f'-DCMAKE_SHARED_LINKER_FLAGS_INIT=-fsanitize={sanitizer}']


def build_native_script_libraries(platform_name: str, project_dir: Path, output_dir: Path, config: str, env: Mapping[str, str], sanitizer: str | None = None, baker: bool = False) -> None:
	import native_script_libraries

	if platform_name not in NATIVE_SCRIPT_LIBRARY_PLATFORMS:
		raise SystemExit(f'Native script libraries are not built for {platform_name}: {", ".join(NATIVE_SCRIPT_LIBRARY_PLATFORMS)} load them')
	if platform_name.startswith('win') and os.name != 'nt':
		raise SystemExit(f'Native script libraries for {platform_name} need a Windows MSVC build host')
	if platform_name == 'linux' and not sys.platform.startswith('linux'):
		raise SystemExit('Native script libraries for linux need a Linux build host')

	project = native_script_libraries.read_project(project_dir)
	target = resolve_native_script_target(platform_name)

	if not project.roles and not (baker and project.has_baker):
		raise SystemExit(f'Native script project {project_dir} has no runtime role libraries')

	# A baker of the same sources takes a staged Baker library too, so it bakes without the C++ toolchain
	if baker and project.has_baker:
		project = project._replace(roles=(*project.roles, native_script_libraries.BAKER_ROLE))

	# An instrumented build keeps its own tree, because initial flags apply only to a fresh cache
	build_dir = resolve_workspace_path(env, f'build-{platform_name}-native-scripts' + (f'-san-{sanitizer}' if sanitizer else ''))
	ensure_dir(build_dir)

	# The modules and the SDK come from this checkout, which holds the sources of the bake that generated the project
	configure_args = [
		'-S', to_cmake_path(project_dir),
		'-B', to_cmake_path(build_dir),
		'--no-warn-unused-cli',
		f'-DCMAKE_BUILD_TYPE={config}',
		f'-DFO_NATIVE_SCRIPT_SOURCE_DIR={to_cmake_path(env["FO_PROJECT_ROOT"])}',
		f'-DFO_NATIVE_SCRIPT_TARGET={target}',
		*(make_native_script_sanitizer_args(platform_name, sanitizer) if sanitizer else []),
	]

	# C++ modules build with Visual Studio and Ninja generators only; Linux uses the compiler of the engine build
	build_env: EnvMap | None = None
	if platform_name == 'linux':
		build_env = make_linux_build_env()
		configure_cmd = ['cmake', '-G', 'Ninja', f'-DCMAKE_MAKE_PROGRAM={to_cmake_path(discover_ninja())}', *configure_args]
	else:
		configure_cmd = make_windows_configure_cmd(platform_name, *configure_args)

	if _cached_generator_mismatch(build_dir, configure_cmd) or _cached_compiler_mismatch(build_dir, build_env):
		log(f'Reset stale build dir {build_dir} (cached toolchain differs from current configure command)')
		reset_build_dir(build_dir)

	# One build directory serves every project of the platform, so another project starts it over
	if _cached_source_mismatch(build_dir, project_dir):
		log(f'Reset build dir {build_dir} (it was configured for another native script project)')
		reset_build_dir(build_dir)

	run(configure_cmd, env=build_env)
	run(['cmake', '--build', build_dir, '--config', config, '--parallel', '--target', *(f'NativeScripts_{role}' for role in project.roles)], env=build_env)

	files = native_script_libraries.collect_built_libraries(build_dir / native_script_libraries.BUILD_OUTPUT_DIRECTORY, project_dir, project, target)

	# A Windows 7 package loads the library into a process that must start there, as the client binaries are checked
	if platform_name.endswith('-win7'):
		import check_windows7_imports

		for file in files:
			if file.source.suffix == '.dll' and (unavailable := check_windows7_imports.check_binary(file.source)):
				raise SystemExit(f'{file.source} imports functions Windows 7 lacks: ' + ', '.join(f'{item.library}!{item.name}' for item in unavailable))

	native_script_libraries.stage_libraries(project, files, output_dir)


MANAGED_PROJECT_NAME_SETTING = 'ManagedScript.ProjectName'
MANAGED_GENERATED_DIR_SETTING = 'ManagedScript.GeneratedDir'
# Defaults of Source/Common/Settings.inc and the host project name of Source/Tools/ManagedScriptBaker.cpp
MANAGED_DEFAULT_PROJECT_NAME = 'FOnline'
MANAGED_HOST_PROJECT_NAME = 'FOnline.ManagedHost'


class ManagedProjectPaths(NamedTuple):
	generated_dir: Path
	project: Path
	solution: Path
	host_project: Path


def resolve_managed_project_paths(config_path: Path, sub_config: str | None, build_dir: Path | None) -> ManagedProjectPaths:
	"""Where ManagedScriptBaker writes the generated project for this config, from the settings it reads."""
	import foconfig

	parser = foconfig.ConfigParser()
	parser.loadFromFile(config_path)
	settings = parser.resolveSettings(sub_config)
	appended = appended_config_keys(config_path)

	# The parser folds `+=` into the value and SetValue appends a value led by `+`, so both are found here
	for name in (MANAGED_PROJECT_NAME_SETTING, MANAGED_GENERATED_DIR_SETTING):
		value = settings.get(name, '')
		if name in appended or value.startswith('+') or '$' in value:
			raise ValueError(f'{name} uses += or a $ substitution, which managed-project-path does not resolve')

	project_name = settings.get(MANAGED_PROJECT_NAME_SETTING, MANAGED_DEFAULT_PROJECT_NAME)
	if not project_name:
		raise ValueError(f'{MANAGED_PROJECT_NAME_SETTING} setting is empty')

	# A relative directory is rooted at the applied main config, an empty one at the build tree's GeneratedSource
	generated_value = settings.get(MANAGED_GENERATED_DIR_SETTING, '')
	if generated_value:
		generated_dir = Path(generated_value)
		if not generated_dir.is_absolute():
			generated_dir = config_path.resolve().parent / generated_dir
	elif build_dir is not None:
		generated_dir = build_dir / 'GeneratedSource' / 'Managed'
	else:
		raise ValueError(f'{MANAGED_GENERATED_DIR_SETTING} is empty, so the baker writes into <build-dir>/GeneratedSource/Managed; pass --build-dir')

	generated_dir = generated_dir.resolve()
	return ManagedProjectPaths(
		generated_dir,
		generated_dir / f'{project_name}.gen.csproj',
		generated_dir / f'{project_name}.gen.sln',
		generated_dir / f'{MANAGED_HOST_PROJECT_NAME}.gen.csproj',
	)


def appended_config_keys(config_path: Path) -> set[str]:
	"""Keys any section of the config assigns with `+=`, read with the ConfigFile line grammar."""
	import foconfig

	text = config_path.read_bytes().decode('utf-8-sig')
	appended: set[str] = set()

	for logical in foconfig.iter_logical_lines(foconfig.split_physical_lines(text)):
		if not logical.text or logical.text[0] == '[':
			continue

		entry = foconfig.parse_key_value(logical.text)
		if entry is not None and entry.append:
			appended.add(entry.key)

	return appended


def open_with_desktop_association(path: Path) -> None:
	if os.name == 'nt':
		os.startfile(str(path))
	elif sys.platform == 'darwin':
		subprocess.run(['open', str(path)], check=True)
	else:
		subprocess.run(['xdg-open', str(path)], check=True)


def managed_project_path(args: argparse.Namespace, launch: Callable[[Path], None] = open_with_desktop_association) -> int:
	try:
		paths = resolve_managed_project_paths(args.config, args.sub_config, args.build_dir)
	except (OSError, KeyError, ValueError) as exception:
		message = exception.args[0] if isinstance(exception, KeyError) and exception.args else exception
		print(f'managed-project-path: {message}', file=sys.stderr, flush=True)
		return 2

	if args.json:
		print(json.dumps({
			'generatedDir': str(paths.generated_dir),
			'project': str(paths.project),
			'solution': str(paths.solution),
			'hostProject': str(paths.host_project),
			'projectExists': paths.project.is_file(),
			'solutionExists': paths.solution.is_file(),
		}, indent=2), flush=True)
	else:
		print(f'generated-dir: {paths.generated_dir}', flush=True)
		print(f'project: {paths.project}', flush=True)
		print(f'solution: {paths.solution}', flush=True)
		print(f'host-project: {paths.host_project}', flush=True)

	if args.require_existing or args.open:
		missing = [str(path) for path in (paths.project, paths.solution) if not path.is_file()]
		if missing:
			print(f'managed-project-path: missing {", ".join(missing)}; run CompileManagedScripts or BakeResources first', file=sys.stderr, flush=True)
			return 1

	if args.open:
		try:
			launch(paths.solution)
		except (OSError, subprocess.CalledProcessError) as exception:
			print(f'managed-project-path: cannot open {paths.solution}: {exception}', file=sys.stderr, flush=True)
			return 1

	return 0


def create_parser() -> argparse.ArgumentParser:
	parser = argparse.ArgumentParser(prog='buildtools.py', description='Shared BuildTools helpers')
	subparsers = parser.add_subparsers(dest='command', required=True)

	env_parser = subparsers.add_parser('env', help='resolve BuildTools environment')
	env_parser.add_argument('--shell', choices=['bash', 'cmd', 'plain'], default='plain', help='environment output syntax')
	env_parser.add_argument('--summary', action='store_true', help='append the resolved environment summary')
	env_parser.add_argument('--summary-only', action='store_true', help='print only the resolved environment summary')

	build_parser = subparsers.add_parser('build', help='configure and build a target')
	build_parser.add_argument('platform', help='engine platform key, such as linux, win64, web, or android-arm64')
	build_parser.add_argument('target', help='BuildTools target profile, such as client, server, baker, or unit-tests')
	build_parser.add_argument('config', nargs='?', default='Release', help='CMake build configuration')

	validate_parser = subparsers.add_parser('validate', help='configure and validate scenarios')
	validate_parser.add_argument('names', nargs='+', help='one or more named validation scenarios')

	mono_parser = subparsers.add_parser('setup-mono', help='prepare mono runtime')
	mono_parser.add_argument('os_name', help='runtime operating-system key')
	mono_parser.add_argument('arch', help='runtime architecture key')
	mono_parser.add_argument('config', help='runtime build configuration')

	format_parser = subparsers.add_parser('format-source', help='format engine source files')
	format_parser.set_defaults(no_args=True)

	import format_content

	format_content_parser = subparsers.add_parser('format-content', help='format project .fomain, prototype and optional AngelScript files')
	format_content.add_arguments(format_content_parser)

	toolset_parser = subparsers.add_parser('toolset', help='build an existing toolset target')
	toolset_parser.add_argument('target', help='target from the configured toolset build tree')

	auxiliary_parser = subparsers.add_parser('build-auxiliary', help='build a separately packaged auxiliary tool')
	auxiliary_parser.add_argument('target', choices=AUXILIARY_BUILD_TARGETS, help='auxiliary tool to build')
	auxiliary_parser.add_argument('config', nargs='?', choices=['Debug', 'Release'], default='Release', help='build configuration (default: Release)')

	native_scripts_build_parser = subparsers.add_parser('native-scripts-build', help='build the native script libraries of a package target from a generated project of the bake')
	native_scripts_build_parser.add_argument('platform', choices=NATIVE_SCRIPT_LIBRARY_PLATFORMS, help='engine platform key of the package target')
	native_scripts_build_parser.add_argument('--project', required=True, type=Path, help='generated native script project of the bake')
	native_scripts_build_parser.add_argument('--output', required=True, type=Path, help='directory that receives <Pack>/NativeScripts/ as the bake lays it out')
	native_scripts_build_parser.add_argument('--config', choices=NATIVE_SCRIPT_LIBRARY_CONFIGS, default='RelWithDebInfo', help='CMake build configuration (default: RelWithDebInfo)')
	native_scripts_build_parser.add_argument('--sanitizer', choices=NATIVE_SCRIPT_LIBRARY_SANITIZERS, help='instrument the libraries for a server built with this sanitizer (Windows: address only)')
	native_scripts_build_parser.add_argument('--baker', action='store_true', help='also build the Baker library for a baker that takes staged libraries; packages carry none')

	native_scripts_export_parser = subparsers.add_parser('native-scripts-export', help='copy the generated sources of a native script project for a build on another host')
	native_scripts_export_parser.add_argument('--project', type=Path, help='generated native script project (default: NativeScript.GeneratedDir of the main config, else the one of the toolset build)')
	native_scripts_export_parser.add_argument('--output', required=True, type=Path, help='directory that receives the project sources')

	native_scripts_install_parser = subparsers.add_parser('native-scripts-install', help='add built native script libraries to a baked output and its resource usage manifest')
	native_scripts_install_parser.add_argument('--libraries', required=True, action='append', type=Path, help='output directory of native-scripts-build; repeatable')
	native_scripts_install_parser.add_argument('--baking', required=True, type=Path, help='baked output that holds Resources.usage.json')

	prepare_parser = subparsers.add_parser('prepare-workspace', help='prepare shared workspace parts')
	prepare_parser.add_argument(
		'parts',
		nargs='+',
		choices=['toolset', 'emscripten', 'android-sdk', 'android-ndk', 'dotnet', 'xwin', 'wix', 'msan-libcxx'],
		help='workspace components to prepare',
	)
	prepare_parser.add_argument('--check', action='store_true', help='check availability without installing or building')

	repair_case_parser = subparsers.add_parser('repair-checkout-case', help='realign working-tree entry names with the git index')
	repair_case_parser.add_argument('--check', action='store_true', help='check for case drift without renaming entries')

	package_web_parser = subparsers.add_parser('package-web-debug', help='package the local web debug client')
	package_web_parser.add_argument('devname', help='short project name for binary/directory naming (e.g. LF)')
	package_web_parser.add_argument('configs', nargs='+', help='config names to package (e.g. RemoteSceneLaunch LocalTest)')

	package_android_parser = subparsers.add_parser('package-android-debug', help='package the local android debug client')
	package_android_parser.add_argument('devname', help='short project name for binary/directory naming (e.g. LF)')
	package_android_parser.add_argument('platform', choices=ANDROID_PLATFORMS, help='Android target platform (e.g. android-arm64)')
	package_android_parser.add_argument('configs', nargs='+', help='config names to package (e.g. LocalTest)')

	managed_project_parser = subparsers.add_parser('managed-project-path', help='print the generated managed C# project and solution paths')
	managed_project_parser.add_argument('config', type=Path, help='main .fomain config the managed script baker applies')
	managed_project_parser.add_argument('--sub-config', help='sub-config applied over the main section (default: none, as CompileManagedScripts)')
	managed_project_parser.add_argument('--build-dir', type=Path, help='CMake build directory; required when ManagedScript.GeneratedDir is empty')
	managed_project_parser.add_argument('--json', action='store_true', help='print the paths and whether the project and solution exist as JSON')
	managed_project_parser.add_argument('--require-existing', action='store_true', help='exit 1 when the generated project or solution is missing')
	managed_project_parser.add_argument('--open', action='store_true', help='open the generated solution with its desktop file association')

	host_check_parser = subparsers.add_parser('host-check', help='check host prerequisites')
	host_check_parser.add_argument('host', choices=['linux', 'macos', 'windows'], help='host platform to inspect')

	prepare_host_parser = subparsers.add_parser('prepare-host-workspace', help='prepare host workspace and prerequisites')
	prepare_host_parser.add_argument('host', choices=list(HOST_FEATURE_WORKSPACE_PARTS), help='host platform to prepare')
	prepare_host_parser.add_argument(
		'features',
		nargs='*',
		choices=list_all_host_features(),
		help=(
			'feature groups to prepare; omit to use the host defaults; a name the host does not support is an error: '
			+ '; '.join(describe_host_features(host_name) for host_name in HOST_FEATURE_WORKSPACE_PARTS)
		),
	)
	prepare_host_parser.add_argument('--check', action='store_true', help='check availability without installing or building')

	return parser


def main() -> None:
	parser = create_parser()
	args = parser.parse_args()

	if args.command == 'prepare-host-workspace':
		feature_error = describe_unsupported_host_features(args.host, args.features)
		if feature_error:
			parser.error(feature_error)

	if args.command == 'managed-project-path':
		raise SystemExit(managed_project_path(args))

	env = resolve_env()
	apply_env(env)

	if args.command == 'env':
		if not args.summary_only:
			emit_shell_env(env, args.shell)
		if args.summary or args.summary_only:
			print_env_summary(env)
		return

	if args.command not in ('format-source', 'format-content'):
		print_env_summary(env)

	if args.command == 'build':
		configure_build(args.platform, args.target, args.config, env)
		return
	if args.command == 'validate':
		for name in args.names:
			run_validation(name, env)
		return
	if args.command == 'setup-mono':
		setup_mono(args.os_name, args.arch, args.config, env)
		return
	if args.command == 'format-source':
		format_source(env)
		return
	if args.command == 'format-content':
		import format_content

		raise SystemExit(format_content.run(args))
	if args.command == 'toolset':
		build_toolset(args.target, env)
		return
	if args.command == 'build-auxiliary':
		build_auxiliary(args.target, args.config, env)
		return
	if args.command == 'native-scripts-build':
		build_native_script_libraries(args.platform, args.project.resolve(), args.output.resolve(), args.config, env, args.sanitizer, args.baker)
		return
	if args.command == 'native-scripts-export':
		import native_script_libraries

		project_dir = args.project.resolve() if args.project else resolve_native_script_project_dir(env)
		native_script_libraries.export_project(project_dir, args.output.resolve())
		return
	if args.command == 'native-scripts-install':
		import native_script_libraries

		for libraries_dir in args.libraries:
			native_script_libraries.install_libraries(libraries_dir.resolve(), args.baking.resolve())
		return
	if args.command == 'prepare-workspace':
		prepare_workspace(args.parts, args.check, env)
		return
	if args.command == 'repair-checkout-case':
		repair_checkout_case(args.check, env)
		return
	if args.command == 'package-web-debug':
		package_web_debug(env, args.devname, args.configs)
		return
	if args.command == 'package-android-debug':
		package_android_debug(env, args.devname, args.platform, args.configs)
		return
	if args.command == 'host-check':
		issues = check_host_tools(args.host)
		if issues:
			for issue in issues:
				print(issue, flush=True)
			raise SystemExit(1)
		print('Host is ready!', flush=True)
		return
	if args.command == 'prepare-host-workspace':
		prepare_host_workspace(args.host, args.features, args.check, env)
		print('Workspace is ready!', flush=True)
		return
	raise SystemExit(f'Unsupported command: {args.command}')


if __name__ == '__main__':
	main()
