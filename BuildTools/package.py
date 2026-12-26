#!/usr/bin/python3

from __future__ import annotations

import argparse
import copy
import glob
import hashlib
import io
import json
import multiprocessing
import os
import re
import shlex
import shutil
import stat
import struct
import subprocess
import sys
import tarfile
import tempfile
import zipfile
import zlib
from concurrent.futures import ProcessPoolExecutor
from dataclasses import dataclass, field
from pathlib import Path, PurePosixPath, PureWindowsPath
from typing import IO, Callable, Iterable, Literal, Mapping, Sequence

import buildtools
import foconfig
import managed_runtime_payload
import linux_portable
import resource_pack_hash
import resource_usage


TARGET_CHOICES = ['Server', 'Client', 'Mapper', 'Baker', 'AnimationViewer', 'ParticleViewer', 'GeometryViewer']
PLATFORM_CHOICES = ['Windows', 'Linux', 'Android', 'macOS', 'iOS', 'Web']
# Mirrors CanSelfUpdateNativeModules() in Source/Client/Updater.cpp: only these clients fetch native
# modules from the server. Every platform still receives its target-specific managed class libraries
# as an ordinary resource pack; this list controls only native client modules
SELF_UPDATING_CLIENT_PLATFORMS = ('Windows', 'Linux', 'macOS')
PNG_FILE_SIGNATURE = b'\x89PNG\r\n\x1a\n'
ANDROID_ICON_DENSITY_DIRS = ('mipmap-mdpi', 'mipmap-hdpi', 'mipmap-xhdpi', 'mipmap-xxhdpi', 'mipmap-xxxhdpi')
INTERNAL_CONFIG_MARKER = b'###InternalConfig###1234'
INTERNAL_CONFIG_END_MARKER = b'###InternalConfigEnd###'
ANDROID_RELEASE_STORE_PASSWORD_ENV = 'FO_ANDROID_RELEASE_STORE_PASSWORD'
ANDROID_RELEASE_KEY_PASSWORD_ENV = 'FO_ANDROID_RELEASE_KEY_PASSWORD'
ANDROID_MANIFEST_METADATA_CONFIG_PREFIX = 'Android.ManifestMetaData.'
ANDROID_GRADLE_MAVEN_REPOSITORY_CONFIG_PREFIX = 'Android.GradleMavenRepository.'
ANDROID_GRADLE_DEPENDENCY_CONFIG_PREFIX = 'Android.GradleDependency.'
ANDROID_JAVA_SOURCE_CONFIG_PREFIX = 'Android.JavaSource.'
ANDROID_ARCH_ALIASES = {
	'arm': 'arm32',
	'arm32': 'arm32',
	'armeabi-v7a': 'arm32',
	'arm64': 'arm64',
	'arm64-v8a': 'arm64',
	'x86': 'x86',
}
ANDROID_ABI_BY_ARCH = {
	'arm32': 'armeabi-v7a',
	'arm64': 'arm64-v8a',
	'x86': 'x86',
}
ANDROID_ACTIVITY_CLASS = 'FOnlineActivity'
RUNTIME_COMPANION_EXTENSIONS = ('.dll', '.so', '.dylib')
MANAGED_RUNTIME_DIRECTORY = 'ManagedRuntime'
MANAGED_ASSEMBLIES_DIRECTORY = 'Assemblies'
MANAGED_RUNTIME_MANIFEST = 'runtime.manifest'
# Client symbols travel only with the server package: players receive stripped binaries and report module offsets,
# which the unstripped binaries and PDBs of the same build resolve
CLIENT_SYMBOLS_DIRECTORY = 'ClientSymbols'
MANAGED_CLIENT_SYMBOLS_DIRECTORY = MANAGED_ASSEMBLIES_DIRECTORY + '/ClientSymbols-server'
MANAGED_CLIENT_SYMBOLS_ENTRY = 'Managed'
CLIENT_SYMBOL_SOURCE_EXTENSIONS = ('.exe', '.dll', '.pdb', '.so', '.dylib')
ELF_MAGIC = b'\x7fELF'
STRIP_TOOL_ENV = 'FO_STRIP'
MANAGED_CORELIB_RELATIVE_PATH = os.path.join('lib', 'netcoreapp', 'System.Private.CoreLib.dll')
# Mirror MakeNativeScriptResourceDir() and the client symbols directory of Source/Tools/NativeScriptBaker.cpp
NATIVE_SCRIPTS_DIRECTORY = 'NativeScripts'
NATIVE_SCRIPT_ROLE_DIRECTORY_PREFIX = NATIVE_SCRIPTS_DIRECTORY + '/NativeScripts-'
NATIVE_SCRIPT_LIBRARY_EXTENSIONS = ('.dll', '.so', '.dylib')
NATIVE_CLIENT_SYMBOLS_DIRECTORY = NATIVE_SCRIPTS_DIRECTORY + '/ClientSymbols-server'
NATIVE_CLIENT_SYMBOLS_ENTRY = 'NativeScripts'
# Only these platforms load a native script library from resources; the others link it into the executable
NATIVE_SCRIPT_DYNAMIC_PLATFORMS = ('Windows', 'Linux', 'macOS')
# Mirror WriteNativeScriptRole() of BuildTools/cmake/helpers/Build.cmake: a binary that links a role records it beside itself
NATIVE_SCRIPT_LINKED_ROLE_SUFFIX = '.native-scripts'
NATIVE_SCRIPT_LINKABLE_ROLES = ('Client', 'Server', 'Mapper')
# A role-suffixed resource directory serves one role only; the native script library of the baker runs where baking does
RESOURCE_TARGET_EXCLUDED_SUFFIXES = {
	'Server': ('-client', '-mapper', '-baker'),
	'Client': ('-server', '-mapper', '-baker'),
	'Mapper': ('-server',),
}
CLIENT_RESOURCE_DIRECTORY = 'Client'
# Client resources a server delivers while the game runs; mirrors the names in Source/Common/OnDemandResources.h
ON_DEMAND_RESOURCE_DIRECTORY = 'OnDemand'
ON_DEMAND_INDEX_NAME = 'Resources.ondemand'
ON_DEMAND_DIGESTS_NAME = 'Resources.ondemand-digests'
PACKAGED_BUILD_NAME_MARKER = b'###NotPackaged###'
PACKAGED_BUILD_NAME_CAPACITY = 128
WEB_ASSET_BUNDLE_LIMIT = 256 * 1024 * 1024
PACKAGE_MODE_MANIFEST = '.lf-package-modes.json'
PACKAGE_MODE_MANIFEST_VERSION = 1
PACKAGE_FILE_MODES = frozenset({0o644, 0o755})
RESOURCE_ARCHIVE_CACHE_FORMAT = 2
RESOURCE_ARCHIVE_CACHE_HELPER_ENV = 'FO_RESOURCE_ARCHIVE_CACHE_HELPER'
RESOURCE_ARCHIVE_CACHE_MISS = 2
RESOURCE_ARCHIVE_CACHE_UNAVAILABLE = 3
RESOURCE_ARCHIVE_HASH_CHUNK_BYTES = 1024 * 1024
RESOURCE_PACK_JOBS_ENV = 'FO_RESOURCE_PACK_JOBS'

# Maps the (platform, arch-in-binary-entry-directory) pair used by the packager
# to the C++ binary target arch reported by GetCurrentBinaryUpdateTargetName()
# in Engine/Source/Common/Common.h. Most platforms match directly; Android
# binaries are staged with the Android ABI name (armeabi-v7a, arm64-v8a) while
# the C++ side reports the canonical arch (arm32, arm64). Keep this table in sync
# with GetCurrentBinaryUpdateTargetName so the server-side updater payload
# directory and the client request name agree per platform
PACKAGER_TO_CXX_BINARY_TARGET_ARCH = {
	('Windows', 'win32'): 'win32',
	('Windows', 'win64'): 'win64',
	('Windows', 'arm64'): 'arm64',
	('Linux', 'x64'): 'x64',
	('Linux', 'arm64'): 'arm64',
	('Linux', 'x86'): 'x86',
	('Linux', 'arm'): 'arm',
	('Android', 'armeabi-v7a'): 'arm32',
	('Android', 'arm64-v8a'): 'arm64',
	('Android', 'x86'): 'x86',
	('macOS', 'arm64'): 'arm64',
	('macOS', 'x64'): 'x64',
	('iOS', 'arm64'): 'arm64',
	('iOS', 'simulator'): 'simulator',
	('Web', 'wasm'): 'wasm',
}

def resource_path_matches_target(target: str, resource_path: str) -> bool:
	"""Check the suffix of each component, including the pack and role directories."""
	excluded_suffixes = RESOURCE_TARGET_EXCLUDED_SUFFIXES.get(target, ())
	return not any(part.endswith(excluded_suffixes) for part in Path(resource_path).parts)


def is_client_symbol_path(relative_path: str) -> bool:
	# The server keeps client symbols outside its resource packs
	return relative_path.startswith((MANAGED_CLIENT_SYMBOLS_DIRECTORY + '/', NATIVE_CLIENT_SYMBOLS_DIRECTORY + '/'))


def positive_job_count(value: str) -> int:
	try:
		jobs = int(value)
	except ValueError:
		raise argparse.ArgumentTypeError('Resource pack jobs must be a positive integer') from None
	if jobs < 1:
		raise argparse.ArgumentTypeError('Resource pack jobs must be a positive integer')
	return jobs


def create_parser() -> argparse.ArgumentParser:
	parser = argparse.ArgumentParser(prog='package.py', description='FOnline packager')
	parser.add_argument('-maincfg', dest='maincfg', required=True, help='Main config path')
	parser.add_argument('-buildhash', dest='buildhash', required=True, help='build hash')
	parser.add_argument('-devname', dest='devname', required=True, help='Dev game name')
	parser.add_argument('-nicename', dest='nicename', required=True, help='Representable game name')
	parser.add_argument('-target', dest='target', required=True, choices=TARGET_CHOICES, help='package target type')
	parser.add_argument('-platform', dest='platform', required=True, choices=PLATFORM_CHOICES, help='platform type')
	parser.add_argument('-arch', dest='arch', required=True, help='architectures to include (divided by +)')
	parser.add_argument('-expect-client-runtime', dest='expect_client_runtime', action='append', default=[],
		help='Client variant whose runtime payload this server package must distribute, as Platform:arch[:postfix]. Repeatable')
	# Windows: win32 win64 win32-win7 win64-win7
	# Linux: x64
	# Android: arm32 arm64 x86
	# macOS: x64
	# iOS: arm64
	# Web: wasm
	parser.add_argument('-pack', dest='pack', required=True, help='package type')
	# Windows: Raw Zip Wix Headless Service
	# Linux: Raw Tar TarGz Zip AppImage
	# Android: Raw Apk
	# macOS: Raw Bundle Zip
	# iOS: Raw Bundle
	# Web: Raw Zip
	parser.add_argument('-config', dest='config', required=True, help='config name')
	parser.add_argument('-input', dest='input', required=True, action='append', default=[], help='input dir (from FO_OUTPUT_PATH)')
	parser.add_argument('-binary-output-postfix', dest='binary_output_postfix', default='', help='suffix appended to binary output dir names')
	parser.add_argument('-output', dest='output', required=True, help='output dir')
	parser.add_argument('-resource-pack-compress-level', dest='resource_pack_compress_level', type=int, choices=range(0, 10), help='override the resource pack compression level (zlib scale: 0 stores, 9 is the strongest)')
	parser.add_argument('-resource-pack-jobs', type=positive_job_count, default=os.environ.get(RESOURCE_PACK_JOBS_ENV, '1'), help='maximum concurrent resource archives (default: FO_RESOURCE_PACK_JOBS or 1)')
	parser.add_argument('-resource-pack-hash-library', help='explicit host FNV-1a library; otherwise discover it under input Binaries/BuildTools-*')
	parser.add_argument('-bundle-compress-level', dest='bundle_compress_level', type=int, choices=range(0, 10), help='override the bundle compression level (zlib scale: 0 stores, 9 is the strongest)')
	parser.add_argument('-linux-portable-tools', default=os.environ.get('FO_LINUX_PORTABLE_TOOLS', ''),
		help='SHA256-verified Portable/AppImage tool cache (default: user cache directory)')
	parser.add_argument('-linux-extra-library', action='append', default=[],
		help='Explicit Linux dlopen library path or SONAME to bundle; repeatable')
	parser.add_argument('-linux-ca-setting', default=os.environ.get('FO_LINUX_CA_SETTING', ''),
		help='Optional application setting that receives the bundled CA path, for native TLS consumers')
	parser.add_argument('-linux-ca-bundle', type=Path, default=os.environ.get('FO_LINUX_CA_BUNDLE') or None,
		help='CA certificate bundle to include (default: packaging environment system trust bundle)')
	return parser


def parse_args() -> argparse.Namespace:
	return create_parser().parse_args()


def validate_package_request(args: argparse.Namespace) -> None:
	packs = set(args.pack.split('+'))
	if not packs.intersection({'Portable', 'AppImage'}):
		return
	catalog = json.loads((Path(__file__).parent / 'PackageInterface.json').read_text(encoding='utf-8'))
	definitions = {item['name']: item for item in catalog['packs']}
	for name in packs:
		item = definitions.get(name)
		if item is None:
			raise ValueError(f'Unknown package token: {name}')
		if args.platform not in item['platforms'] or args.target not in item['targets']:
			raise ValueError(f'{name} is not supported for {args.target}/{args.platform}')
	if args.platform != 'Linux':
		raise ValueError('Portable/AppImage requires Linux package inputs')
	if not any(definitions[name]['artifact'] for name in packs):
		raise ValueError('Portable requires an artifact token such as Raw, TarGz, Zip or AppImage')
	target = next(item for item in catalog['targets'] if item['name'] == args.target)
	if not set(target['required_packs']).issubset(packs):
		raise ValueError(f'{args.target} requires package tokens: {target["required_packs"]}')
	if not set(args.arch.split('+')).issubset(linux_portable.APPIMAGE_ARCHITECTURES):
		raise ValueError(f'Unknown portable Linux architecture: {args.arch}')


def parse_include_args(arguments: Sequence[str]) -> argparse.Namespace:
	parser = argparse.ArgumentParser(description='Include external files in an assembled FOnline package')
	parser.add_argument('-maincfg', dest='maincfg', required=True, help='Main config path')
	parser.add_argument('-input', dest='input', required=True, type=Path, help='root used to resolve the source glob')
	parser.add_argument('-source', dest='source', required=True, help='source path glob relative to the input root')
	parser.add_argument('-output', dest='output', required=True, type=Path, help='assembled package root')
	parser.add_argument('-target', dest='target', required=True, help='target directory relative to the package root')
	parser.add_argument('-singlezip', dest='singlezip', required=True, type=Path, help='package SingleZip path; updated only when it exists')
	return parser.parse_args(arguments)


def log(*text: object) -> None:
	print('[Package]', *text, flush=True)


def patch_data(file_path: str | Path, mark: bytes, data: bytes, max_size: int) -> None:
	assert len(data) <= max_size, 'Data size is too big ' + str(len(data)) + ' but maximum is ' + str(max_size)
	with open(file_path, 'r+b') as file:
		content = file.read()
		file_size = len(content)
		pos = content.find(mark)
		assert pos != -1
		assert pos + max_size <= file_size, 'Reserved binary field is truncated: ' + str(file_path)
		padding = b'#' * (max_size - len(data))
		file.seek(pos)
		file.write(data + padding)
	assert file_size == os.path.getsize(file_path)


def patch_file(file_path: str | Path, text_from: str, text_to: str) -> None:
	with open(file_path, 'rb') as file:
		content = file.read()
	content = content.replace(text_from.encode('utf-8'), text_to.encode('utf-8'))
	with open(file_path, 'wb') as file:
		file.write(content)


def find_internal_config_capacity(content: bytes) -> int:
	pos = content.find(INTERNAL_CONFIG_MARKER)
	assert pos != -1, 'Internal config marker not found'
	end_pos = content.find(INTERNAL_CONFIG_END_MARKER, pos + len(INTERNAL_CONFIG_MARKER))
	assert end_pos != -1, 'Internal config end marker not found'
	return end_pos + len(INTERNAL_CONFIG_END_MARKER) - pos


def patch_pe_pdb_path(file_path: str | Path, new_pdb_name: str) -> bool:
	with open(file_path, 'rb') as file:
		content = bytearray(file.read())
	if content[:2] != b'MZ':
		return False
	pe_offset = struct.unpack_from('<I', content, 0x3C)[0]
	if content[pe_offset:pe_offset + 4] != b'PE\x00\x00':
		return False
	coff_offset = pe_offset + 4
	num_sections = struct.unpack_from('<H', content, coff_offset + 2)[0]
	opt_header_size = struct.unpack_from('<H', content, coff_offset + 16)[0]
	opt_header_offset = coff_offset + 20
	magic = struct.unpack_from('<H', content, opt_header_offset)[0]
	if magic == 0x10b:
		data_dir_offset = opt_header_offset + 96
	elif magic == 0x20b:
		data_dir_offset = opt_header_offset + 112
	else:
		return False
	debug_rva, debug_size = struct.unpack_from('<II', content, data_dir_offset + 6 * 8)
	if debug_rva == 0 or debug_size == 0:
		return False
	section_table_offset = opt_header_offset + opt_header_size
	debug_offset: int | None = None
	for i in range(num_sections):
		section_offset = section_table_offset + i * 40
		vsize, vaddr, _, raw_data_ptr = struct.unpack_from('<IIII', content, section_offset + 8)
		if vaddr <= debug_rva < vaddr + vsize:
			debug_offset = raw_data_ptr + (debug_rva - vaddr)
			break
	if debug_offset is None:
		return False
	new_path_bytes = new_pdb_name.encode('utf-8')
	IMAGE_DEBUG_TYPE_CODEVIEW = 2
	num_entries = debug_size // 28
	for i in range(num_entries):
		entry_offset = debug_offset + i * 28
		debug_type, raw_data_size, _, raw_data_ptr = struct.unpack_from('<IIII', content, entry_offset + 12)
		if debug_type != IMAGE_DEBUG_TYPE_CODEVIEW:
			continue
		if content[raw_data_ptr:raw_data_ptr + 4] != b'RSDS':
			continue
		path_start = raw_data_ptr + 4 + 16 + 4
		path_end = content.find(b'\x00', path_start, raw_data_ptr + raw_data_size)
		if path_end == -1:
			return False
		available = path_end - path_start
		if len(new_path_bytes) > available:
			return False
		content[path_start:path_end + 1] = new_path_bytes + b'\x00' * (available - len(new_path_bytes) + 1)
		with open(file_path, 'wb') as file:
			file.write(bytes(content))
		return True
	return False


def resolve_strip_tool() -> str:
	# llvm-strip first: it strips foreign-architecture ELF (Android) as well as the host one
	for candidate in (os.environ.get(STRIP_TOOL_ENV, ''), 'llvm-strip-20', 'llvm-strip', 'strip'):
		resolved = shutil.which(candidate) if candidate else None
		if resolved:
			return resolved
	raise AssertionError('No strip tool for client ELF binaries: set ' + STRIP_TOOL_ENV + ' or install llvm-strip')


def is_elf_file(file_path: str | Path) -> bool:
	with open(file_path, 'rb') as file:
		return file.read(len(ELF_MAGIC)) == ELF_MAGIC


def strip_elf_symbols(file_path: str | Path) -> None:
	assert is_elf_file(file_path), 'Client binary to strip is not an ELF file: ' + str(file_path)
	subprocess.run([resolve_strip_tool(), '--strip-all', str(file_path)], check=True)


def native_script_library_target(relative_path: str) -> str | None:
	"""`<Platform>-<Arch>` of a baked `<Pack>.<Role>.<Platform>-<Arch>.<ext>` library, None for any other resource."""
	path = PurePosixPath(relative_path)
	if not relative_path.startswith(NATIVE_SCRIPT_ROLE_DIRECTORY_PREFIX) or path.suffix.lower() not in NATIVE_SCRIPT_LIBRARY_EXTENSIONS:
		return None
	return path.stem.rsplit('.', 1)[-1]


def native_script_target_names(platform: str, entry_arches: Iterable[str]) -> set[str]:
	"""Library targets a package of these binary entry architectures loads; a statically linked platform loads none."""
	if platform not in NATIVE_SCRIPT_DYNAMIC_PLATFORMS:
		return set()
	names: set[str] = set()
	for entry_arch in entry_arches:
		cxx_arch = PACKAGER_TO_CXX_BINARY_TARGET_ARCH.get((platform, entry_arch))
		assert cxx_arch is not None, 'Native script libraries have no target for ' + platform + ' ' + entry_arch
		names.add(platform + '-' + cxx_arch)
	return names


def read_native_script_linked_role(binary_dir: str | Path, binary_name: str) -> str | None:
	"""Role whose native script library the binary links, None for a binary that loads every role from resources."""
	marker_path = Path(binary_dir) / (binary_name + NATIVE_SCRIPT_LINKED_ROLE_SUFFIX)
	if not marker_path.is_file():
		return None
	role = marker_path.read_text(encoding='utf-8-sig').strip()
	assert role in NATIVE_SCRIPT_LINKABLE_ROLES, 'Unknown linked native script role in ' + str(marker_path) + ': ' + role
	return role


def is_native_client_symbol_resource(relative_path: str) -> bool:
	# The PDB of a PE client library, or the unstripped ELF client library itself, resolves the frames of the shipped copy
	if relative_path.startswith(NATIVE_CLIENT_SYMBOLS_DIRECTORY + '/'):
		return True
	return relative_path.startswith(NATIVE_SCRIPT_ROLE_DIRECTORY_PREFIX + 'client/') and native_script_library_target(relative_path) is not None


def is_client_symbol_source(file_path: str | Path) -> bool:
	name = os.path.basename(file_path)
	if os.path.splitext(name)[1].lower() in CLIENT_SYMBOL_SOURCE_EXTENSIONS or re.search(r'\.so\.\d+(?:\.\d+)*$', name):
		return True
	return '.' not in name and is_elf_file(file_path)


def escape_groovy_string(value: str) -> str:
	return value.replace('\\', '\\\\').replace("'", "\\'").replace('\r', '\\r').replace('\n', '\\n')


def escape_android_manifest_attribute(value: str) -> str:
	return value.replace('&', '&amp;').replace('"', '&quot;').replace("'", '&apos;').replace('<', '&lt;').replace('>', '&gt;')


def build_android_manifest_meta_data(config: foconfig.ConfigSection) -> str:
	entries: list[str] = []

	for key, value in sorted(config.content.items()):
		if not key.startswith(ANDROID_MANIFEST_METADATA_CONFIG_PREFIX):
			continue

		name = key[len(ANDROID_MANIFEST_METADATA_CONFIG_PREFIX):].strip()
		assert name, 'Android.ManifestMetaData.* key must include a manifest meta-data name'
		assert value, 'Android.ManifestMetaData.' + name + ' must not be empty'

		entries.append(
			'        <meta-data\n'
			'            android:name="' + escape_android_manifest_attribute(name) + '"\n'
			'            android:value="' + escape_android_manifest_attribute(value) + '" />'
		)

	return '\n'.join(entries)


def build_android_gradle_maven_repositories(config: foconfig.ConfigSection) -> str:
	entries: list[str] = []

	for key, value in sorted(config.content.items()):
		if not key.startswith(ANDROID_GRADLE_MAVEN_REPOSITORY_CONFIG_PREFIX):
			continue

		name = key[len(ANDROID_GRADLE_MAVEN_REPOSITORY_CONFIG_PREFIX):].strip()
		assert name, 'Android.GradleMavenRepository.* key must include a repository name'
		if not value:
			continue

		entries.append("        maven { url = uri('" + escape_groovy_string(value) + "') }")

	return '\n'.join(entries)


def build_android_gradle_dependencies(config: foconfig.ConfigSection) -> str:
	entries: list[str] = []

	for key, value in sorted(config.content.items()):
		if not key.startswith(ANDROID_GRADLE_DEPENDENCY_CONFIG_PREFIX):
			continue

		name = key[len(ANDROID_GRADLE_DEPENDENCY_CONFIG_PREFIX):].strip()
		assert name, 'Android.GradleDependency.* key must include a dependency name'
		if not value:
			continue

		entries.append('    ' + value)

	return '\n'.join(entries)


def read_android_ndk_revision(android_ndk_root: str) -> str:
	if not android_ndk_root:
		return ''

	source_properties = Path(android_ndk_root) / 'source.properties'
	try:
		lines = source_properties.read_text(encoding='utf-8').splitlines()
	except OSError:
		return ''

	for line in lines:
		key, separator, value = line.partition('=')
		if separator and key.strip() == 'Pkg.Revision':
			return value.strip()

	return ''


def load_config_from_data(config_data: bytes) -> foconfig.ConfigParser:
	config = foconfig.ConfigParser()
	config.loadFromText(config_data.decode('utf-8-sig'))
	return config


def load_package_pack_names(build_tools_path: str) -> frozenset[str]:
	with open(os.path.join(build_tools_path, 'PackageInterface.json'), 'r', encoding='utf-8') as file:
		package_interface = json.load(file)
	return frozenset(pack['name'] for pack in package_interface['packs'])


def is_png_data(data: bytes) -> bool:
	return data.startswith(PNG_FILE_SIGNATURE)


def normalize_android_arch(arch: str) -> str:
	canonical_arch = ANDROID_ARCH_ALIASES.get(arch)
	assert canonical_arch is not None, 'Unknown Android architecture ' + arch
	return canonical_arch


def resolve_binary_entry_arch(platform: str, arch: str) -> str:
	if platform == 'Android':
		return resolve_android_abi(arch)
	if platform == 'Windows':
		return buildtools.resolve_windows_binary_arch(arch)
	return arch


def resolve_android_abi(arch: str) -> str:
	return ANDROID_ABI_BY_ARCH[normalize_android_arch(arch)]


# Compiled into the executable rather than shipped as a pack; DataSource.h owns the same name
EMBEDDED_PACK_NAME = 'Embedded'
# Carries the baked metadata and the packaged full/embedded application configs; DataSource.h owns the same name
METADATA_PACK_NAME = 'Metadata'

RESOURCE_PACK_MAGIC = 0x53524F46
RESOURCE_PACK_VERSION_MAJOR = 2
RESOURCE_PACK_VERSION_MINOR = 0
RESOURCE_PACK_HEADER_SIZE = 80
RESOURCE_PACK_ENTRY_SIZE = 48
RESOURCE_PACK_CODEC_STORED = 0
RESOURCE_PACK_CODEC_DEFLATE = 1
RESOURCE_PACK_MIN_COMPRESSED_SIZE = 64

FNV_OFFSET = 0xCBF29CE484222325
FNV_PRIME = 0x100000001B3


def fnv1a_64(data: bytes, seed: int = FNV_OFFSET) -> int:
	# The digest the pack header carries and the updater already computes over whole files
	value = seed
	for byte in data:
		value = ((value ^ byte) * FNV_PRIME) & 0xFFFFFFFFFFFFFFFF
	return value


def encode_resource_pack_blob(data: bytes, compress_level: int, min_gain_percent: int) -> tuple[int, bytes]:
	# Deflate is kept only when it gives back the configured minimum, so data that will not shrink is stored
	# as it is and costs nothing to read back
	if len(data) < RESOURCE_PACK_MIN_COMPRESSED_SIZE:
		return RESOURCE_PACK_CODEC_STORED, data

	compressed = zlib.compress(data, compress_level)
	max_kept_size = len(data) - len(data) * min_gain_percent // 100

	if len(compressed) >= max_kept_size:
		return RESOURCE_PACK_CODEC_STORED, data

	return RESOURCE_PACK_CODEC_DEFLATE, compressed


def write_resource_pack(archive_path: str | Path, entries: Sequence[tuple[str, str | Path]], compress_level: int, min_gain_percent: int, *, hash_bytes: Callable[..., int] = fnv1a_64) -> None:
	"""Write a full base pack with physical and decoded-content identities."""
	assert 0 <= compress_level <= 9, 'Resource pack compression level is out of the zlib range'
	assert 0 <= min_gain_percent <= 100, 'Resource pack minimum compression gain is not a percentage'
	sorted_entries = sorted((name.replace('\\', '/'), path) for name, path in entries)
	for ordinal, (name, _) in enumerate(sorted_entries):
		assert name and all(part not in ('', '.', '..') for part in name.split('/')) and ':' not in name and '\0' not in name, 'Invalid resource path: ' + name
		assert ordinal == 0 or sorted_entries[ordinal - 1][0] != name, 'Resource pack holds the same path twice: ' + name

	index_records: list[tuple[str, int, int, int, int, int]] = []
	body_hash = FNV_OFFSET
	content_hash = hash_bytes(struct.pack('<I', len(sorted_entries)))
	with open(archive_path, 'wb') as dst:
		dst.write(bytes(RESOURCE_PACK_HEADER_SIZE))
		for arcname, file_path in sorted_entries:
			raw = Path(file_path).read_bytes()
			file_hash = hash_bytes(raw)
			codec, blob = encode_resource_pack_blob(raw, compress_level, min_gain_percent)
			index_records.append((arcname, dst.tell(), len(blob), len(raw), codec, file_hash))
			path_bytes = arcname.encode('utf-8')
			content_hash = hash_bytes(struct.pack('<IQQ', len(path_bytes), len(raw), file_hash), content_hash)
			content_hash = hash_bytes(path_bytes, content_hash)
			body_hash = hash_bytes(blob, body_hash)
			dst.write(blob)

		index_offset = dst.tell()
		pool_offset = len(index_records) * RESOURCE_PACK_ENTRY_SIZE
		index = bytearray()
		pool = bytearray()
		for arcname, data_offset, stored_size, decoded_size, codec, file_hash in index_records:
			path_bytes = arcname.encode('utf-8')
			index += struct.pack('<IIQQQIIQ', pool_offset + len(pool), len(path_bytes), data_offset, stored_size, decoded_size, codec, 0, file_hash)
			pool += path_bytes
		index += pool
		index_codec, stored_index = encode_resource_pack_blob(bytes(index), compress_level, min_gain_percent)
		body_hash = hash_bytes(stored_index, body_hash)
		dst.write(stored_index)
		header = bytearray(RESOURCE_PACK_HEADER_SIZE)
		struct.pack_into('<IHH', header, 0, RESOURCE_PACK_MAGIC, RESOURCE_PACK_VERSION_MAJOR, RESOURCE_PACK_VERSION_MINOR)
		struct.pack_into('<Q', header, 8, body_hash)
		struct.pack_into('<QQQ', header, 16, index_offset, len(stored_index), len(index))
		struct.pack_into('<II', header, 40, index_codec, len(index_records))
		struct.pack_into('<QQ', header, 48, RESOURCE_PACK_HEADER_SIZE, index_offset - RESOURCE_PACK_HEADER_SIZE)
		struct.pack_into('<Q', header, 64, content_hash)
		struct.pack_into('<Q', header, 72, hash_bytes(bytes(header[:72])))
		dst.seek(0)
		dst.write(header)


def validate_resource_pack(archive_path: str | Path, expected_entries: Sequence[str], *, hash_bytes: Callable[..., int] = fnv1a_64) -> None:
	"""Validate a completed base pack before it is published or accepted from the archive cache."""
	archive_name = str(archive_path)
	try:
		file_size = os.path.getsize(archive_path)
		assert file_size >= RESOURCE_PACK_HEADER_SIZE, 'header is truncated'

		with open(archive_path, 'rb') as archive:
			header = archive.read(RESOURCE_PACK_HEADER_SIZE)
			magic, version_major, version_minor = struct.unpack_from('<IHH', header, 0)
			pack_hash = struct.unpack_from('<Q', header, 8)[0]
			index_offset, index_stored_size, index_decoded_size = struct.unpack_from('<QQQ', header, 16)
			index_codec, entry_count = struct.unpack_from('<II', header, 40)
			data_offset, data_size = struct.unpack_from('<QQ', header, 48)
			content_hash = struct.unpack_from('<Q', header, 64)[0]
			header_hash = struct.unpack_from('<Q', header, 72)[0]

			assert magic == RESOURCE_PACK_MAGIC, 'magic is invalid'
			assert (version_major, version_minor) == (RESOURCE_PACK_VERSION_MAJOR, RESOURCE_PACK_VERSION_MINOR), 'version is unsupported'
			assert hash_bytes(header[:72]) == header_hash, 'header checksum mismatch'
			assert data_offset == RESOURCE_PACK_HEADER_SIZE, 'data offset is invalid'
			assert index_offset == data_offset + data_size, 'data extent is invalid'
			assert index_offset + index_stored_size == file_size, 'catalog extent is invalid'

			archive.seek(RESOURCE_PACK_HEADER_SIZE)
			actual_pack_hash = FNV_OFFSET
			while True:
				chunk = archive.read(RESOURCE_ARCHIVE_HASH_CHUNK_BYTES)
				if not chunk:
					break
				actual_pack_hash = hash_bytes(chunk, actual_pack_hash)
			assert actual_pack_hash == pack_hash, 'pack checksum mismatch'

			archive.seek(index_offset)
			stored_index = archive.read(index_stored_size)
			if index_codec == RESOURCE_PACK_CODEC_STORED:
				index = stored_index
			elif index_codec == RESOURCE_PACK_CODEC_DEFLATE:
				index = zlib.decompress(stored_index)
			else:
				raise AssertionError('catalog codec is invalid')

			assert len(index) == index_decoded_size, 'decoded catalog size mismatch'
			records_size = entry_count * RESOURCE_PACK_ENTRY_SIZE
			assert records_size <= len(index), 'catalog records are truncated'
			actual_entries: list[str] = []
			actual_content_hash = hash_bytes(struct.pack('<I', entry_count))

			for ordinal in range(entry_count):
				path_offset, path_length, blob_offset, stored_size, decoded_size, codec, source, file_hash = struct.unpack_from(
					'<IIQQQIIQ', index, ordinal * RESOURCE_PACK_ENTRY_SIZE)
				assert source == 0, 'base catalog entry has a non-base source'
				assert codec in (RESOURCE_PACK_CODEC_STORED, RESOURCE_PACK_CODEC_DEFLATE), 'entry codec is invalid'
				assert records_size <= path_offset <= len(index), 'entry path offset is invalid'
				assert path_length <= len(index) - path_offset, 'entry path extent is invalid'
				assert data_offset <= blob_offset <= index_offset, 'entry data offset is invalid'
				assert stored_size <= index_offset - blob_offset, 'entry data extent is invalid'
				path_bytes = index[path_offset:path_offset + path_length]
				path = path_bytes.decode('utf-8')
				assert path and all(part not in ('', '.', '..') for part in path.split('/')) and ':' not in path and '\\' not in path and '\0' not in path, 'entry path is invalid'
				assert not actual_entries or actual_entries[-1] < path, 'entry paths are not strictly sorted'
				actual_entries.append(path)
				actual_content_hash = hash_bytes(struct.pack('<IQQ', path_length, decoded_size, file_hash), actual_content_hash)
				actual_content_hash = hash_bytes(path_bytes, actual_content_hash)
				assert codec != RESOURCE_PACK_CODEC_STORED or stored_size == decoded_size, 'stored entry size mismatch: ' + path
				archive.seek(blob_offset)
				validate_resource_pack_payload(archive, stored_size, decoded_size, codec, file_hash, hash_bytes=hash_bytes)

			assert actual_entries == list(expected_entries), 'entry list mismatch'
			assert actual_content_hash == content_hash, 'content checksum mismatch'
	except (OSError, UnicodeError, struct.error, zlib.error, AssertionError) as ex:
		raise AssertionError(f'Resource pack validation failed: {archive_name}: {ex}') from ex


def validate_resource_pack_payload(archive: IO[bytes], stored_size: int, decoded_size: int, codec: int, file_hash: int, *, hash_bytes: Callable[..., int] = fnv1a_64) -> None:
	decoder = zlib.decompressobj() if codec == RESOURCE_PACK_CODEC_DEFLATE else None
	remaining = stored_size
	decoded_total = 0
	actual_hash = FNV_OFFSET
	pending = b''

	while remaining or pending:
		if not pending:
			pending = archive.read(min(remaining, RESOURCE_ARCHIVE_HASH_CHUNK_BYTES))
			assert pending, 'entry payload is truncated'
			remaining -= len(pending)

		if decoder is not None:
			decoded = decoder.decompress(pending, min(RESOURCE_ARCHIVE_HASH_CHUNK_BYTES, decoded_size - decoded_total + 1))
			pending = decoder.unconsumed_tail
			assert not decoder.unused_data, 'entry deflate stream has trailing data'
		else:
			decoded, pending = pending, b''

		decoded_total += len(decoded)
		assert decoded_total <= decoded_size, 'decoded entry exceeds its declared size'
		actual_hash = hash_bytes(decoded, actual_hash)

	assert decoder is None or decoder.eof, 'entry deflate stream is incomplete'
	assert decoded_total == decoded_size, 'decoded entry size mismatch'
	assert actual_hash == file_hash, 'entry content checksum mismatch'


def zip_entry_matches_file(
	archive: zipfile.ZipFile,
	archive_info: zipfile.ZipInfo,
	file_path: str,
	expected_mode: int | None = None,
) -> bool:
	if archive_info.file_size != os.path.getsize(file_path):
		return False
	if expected_mode is not None and (archive_info.external_attr >> 16) & 0o777 != expected_mode:
		return False

	with archive.open(archive_info) as archive_file, open(file_path, 'rb') as source_file:
		while True:
			archive_chunk = archive_file.read(1024 * 1024)
			source_chunk = source_file.read(1024 * 1024)
			if archive_chunk != source_chunk:
				return False
			if not archive_chunk:
				return True


def validate_resource_zip(archive_source: str | Path | IO[bytes], expected_entries: Sequence[str], description: str | None = None) -> None:
	archive_name = description if description is not None else str(archive_source)
	try:
		with zipfile.ZipFile(archive_source, 'r') as archive:
			actual_entries = [info.filename for info in archive.infolist()]
			assert actual_entries == list(expected_entries), f'Resource pack entry list mismatch: {archive_name}'

			for info in archive.infolist():
				try:
					with archive.open(info) as entry:
						while entry.read(1024 * 1024):
							pass
				except Exception as error:
					raise AssertionError(f'Resource pack validation failed for {archive_name}: {info.filename}: {error}') from error
	except AssertionError:
		raise
	except Exception as error:
		raise AssertionError(f'Resource pack validation failed for {archive_name}: {error}') from error


def make_zip(
	name: str | Path,
	path: str | Path,
	compress_level: int,
	mode: Literal['w', 'a'] = 'w',
	mode_overrides: Mapping[str, int] | None = None,
) -> None:
	mode_overrides = mode_overrides or {}
	with zipfile.ZipFile(name, mode, zipfile.ZIP_DEFLATED, compresslevel=compress_level) as archive:
		existing_entries = {entry.filename: entry for entry in archive.infolist()}

		for root, _, files in os.walk(path):
			for file_name in files:
				file_path = os.path.join(root, file_name)
				archive_name = os.path.relpath(file_path, path).replace(os.sep, '/')
				logical_mode = mode_overrides.get(archive_name)
				existing_entry = existing_entries.get(archive_name)
				if existing_entry is not None:
					assert zip_entry_matches_file(archive, existing_entry, file_path, logical_mode), 'Conflicting zip entry while merging package parts: ' + archive_name
					continue

				if logical_mode is None:
					archive.write(file_path, archive_name)
				else:
					assert logical_mode in PACKAGE_FILE_MODES, 'Unsupported package file mode: ' + format(logical_mode, '03o')
					info = zipfile.ZipInfo.from_file(file_path, archive_name)
					info.create_system = 3
					info.compress_type = zipfile.ZIP_DEFLATED
					info.external_attr = logical_mode << 16
					with open(file_path, 'rb') as source, archive.open(info, 'w') as destination:
						shutil.copyfileobj(source, destination)
				existing_entries[archive_name] = archive.getinfo(archive_name)


def resolve_safe_relative_path(root: Path, relative_path: str, description: str) -> Path:
	path = Path(relative_path)
	assert not path.is_absolute(), f'{description} must be relative: {relative_path}'
	assert '..' not in path.parts, f'{description} must not escape its root: {relative_path}'
	resolved_root = root.resolve()
	resolved_path = (resolved_root / path).resolve()
	assert resolved_path == resolved_root or resolved_root in resolved_path.parents, f'{description} escapes its root: {relative_path}'
	return resolved_path


def validate_package_mode_path(relative_path: str) -> None:
	assert relative_path and '\\' not in relative_path, f'Package mode path must use POSIX separators: {relative_path!r}'
	posix_path = PurePosixPath(relative_path)
	windows_path = PureWindowsPath(relative_path)
	assert not posix_path.is_absolute() and not windows_path.drive, f'Package mode path must be relative: {relative_path}'
	assert relative_path == posix_path.as_posix(), f'Package mode path is not normalized: {relative_path}'
	assert all(part not in ('', '.', '..') for part in posix_path.parts), f'Package mode path must not escape its root: {relative_path}'


def read_package_mode_manifest(package_root: Path, *, replaced_prefix: str | None = None) -> dict[str, int]:
	manifest_path = package_root / PACKAGE_MODE_MANIFEST
	if not manifest_path.is_file():
		return {}

	try:
		manifest = json.loads(manifest_path.read_text(encoding='utf-8'))
	except (OSError, json.JSONDecodeError) as error:
		raise AssertionError(f'Invalid package mode manifest {manifest_path}: {error}') from error

	assert isinstance(manifest, dict), f'Package mode manifest must be an object: {manifest_path}'
	assert manifest.get('version') == PACKAGE_MODE_MANIFEST_VERSION, f'Unsupported package mode manifest version: {manifest.get("version")!r}'
	assert set(manifest) == {'version', 'files'}, f'Package mode manifest has unknown fields: {manifest_path}'
	files = manifest.get('files')
	assert isinstance(files, dict), f'Package mode manifest files must be an object: {manifest_path}'

	modes: dict[str, int] = {}
	for relative_path, encoded_mode in files.items():
		assert isinstance(relative_path, str), f'Package mode path must be a string: {relative_path!r}'
		validate_package_mode_path(relative_path)
		assert isinstance(encoded_mode, str) and re.fullmatch(r'[0-7]{3}', encoded_mode), f'Invalid package mode for {relative_path}: {encoded_mode!r}'
		logical_mode = int(encoded_mode, 8)
		assert logical_mode in PACKAGE_FILE_MODES, f'Unsupported package mode for {relative_path}: {encoded_mode}'
		if replaced_prefix is not None and relative_path.startswith(replaced_prefix):
			continue
		file_path = resolve_safe_relative_path(package_root, relative_path, 'Package mode path')
		assert file_path.is_file(), f'Package mode path is not a file: {relative_path}'
		modes[relative_path] = logical_mode
	return modes


def write_package_mode_manifest(package_root: Path, modes: Mapping[str, int]) -> None:
	manifest_path = package_root / PACKAGE_MODE_MANIFEST
	if not modes:
		manifest_path.unlink(missing_ok=True)
		return

	for relative_path, logical_mode in modes.items():
		validate_package_mode_path(relative_path)
		assert logical_mode in PACKAGE_FILE_MODES, f'Unsupported package mode for {relative_path}: {logical_mode!r}'
		assert resolve_safe_relative_path(package_root, relative_path, 'Package mode path').is_file(), f'Package mode path is not a file: {relative_path}'

	payload = {
		'version': PACKAGE_MODE_MANIFEST_VERSION,
		'files': {relative_path: format(logical_mode, '03o') for relative_path, logical_mode in sorted(modes.items())},
	}
	with tempfile.NamedTemporaryFile('w', encoding='utf-8', dir=package_root, prefix=PACKAGE_MODE_MANIFEST + '.', suffix='.tmp', delete=False) as output:
		temporary_path = Path(output.name)
		json.dump(payload, output, indent=2)
		output.write('\n')
	try:
		os.replace(temporary_path, manifest_path)
	finally:
		temporary_path.unlink(missing_ok=True)


def iter_package_include_files(target_root: Path) -> list[Path]:
	return sorted(path for path in target_root.rglob('*') if path.is_file())


def make_package_include_zip_info(archive_name: str, file_path: Path) -> zipfile.ZipInfo:
	info = zipfile.ZipInfo(filename=archive_name, date_time=(1980, 1, 1, 0, 0, 0))
	info.create_system = 3
	info.compress_type = zipfile.ZIP_DEFLATED
	info.external_attr = stat.S_IMODE(file_path.stat().st_mode) << 16
	return info


def write_package_include_entries(
	archive: zipfile.ZipFile,
	package_root: Path,
	target_root: Path,
) -> None:
	for file_path in iter_package_include_files(target_root):
		archive_name = file_path.relative_to(package_root).as_posix()
		info = make_package_include_zip_info(archive_name, file_path)
		with file_path.open('rb') as source, archive.open(info, 'w') as destination:
			shutil.copyfileobj(source, destination)


def update_package_include_single_zip(
	archive_path: Path,
	package_root: Path,
	target_root: Path,
	compress_level: int,
) -> None:
	if not archive_path.is_file():
		log('SingleZip not present; included files remain in package root only', archive_path)
		return

	target_archive_path = target_root.relative_to(package_root).as_posix()
	target_archive_prefix = target_archive_path.rstrip('/') + '/'
	with zipfile.ZipFile(archive_path, 'r') as archive:
		has_previous_entries = any(
			info.filename == target_archive_path or info.filename.startswith(target_archive_prefix)
			for info in archive.infolist()
		)

	if not has_previous_entries:
		with zipfile.ZipFile(archive_path, 'a', zipfile.ZIP_DEFLATED, compresslevel=compress_level) as archive:
			write_package_include_entries(archive, package_root, target_root)
		return

	file_descriptor, temporary_name = tempfile.mkstemp(prefix=archive_path.name + '.', suffix='.tmp', dir=archive_path.parent)
	os.close(file_descriptor)
	temporary_path = Path(temporary_name)
	try:
		with zipfile.ZipFile(archive_path, 'r') as source_archive, zipfile.ZipFile(
			temporary_path,
			'w',
			zipfile.ZIP_DEFLATED,
			compresslevel=compress_level,
		) as target_archive:
			target_archive.comment = source_archive.comment
			for info in source_archive.infolist():
				if info.filename == target_archive_path or info.filename.startswith(target_archive_prefix):
					continue
				target_archive.writestr(info, source_archive.read(info))
			write_package_include_entries(target_archive, package_root, target_root)
		os.replace(temporary_path, archive_path)
	finally:
		if temporary_path.exists():
			temporary_path.unlink()


def include_package_files(
	input_root: Path,
	source_glob: str,
	package_root: Path,
	target_path: str,
	single_zip_path: Path,
	compress_level: int,
) -> None:
	input_root = input_root.resolve()
	package_root = package_root.resolve()
	single_zip_path = single_zip_path.resolve()
	assert input_root.is_dir(), f'Package include input root not found: {input_root}'
	assert package_root.is_dir(), f'Assembled package root not found: {package_root}'
	assert source_glob and not Path(source_glob).is_absolute(), f'Package include source glob must be relative: {source_glob}'
	assert '..' not in Path(source_glob).parts, f'Package include source glob must not escape its root: {source_glob}'
	assert target_path not in ('', '.'), 'Package include target path must name a package subdirectory'
	target_root = resolve_safe_relative_path(package_root, target_path, 'Package include target path')

	matches = sorted(
		(path for path in input_root.glob(source_glob) if path.is_file() or path.is_dir()),
		key=lambda path: path.as_posix(),
	)
	assert matches, f'Package include source glob matched no files: {source_glob}'
	for source_path in matches:
		resolved_source_path = source_path.resolve()
		assert resolved_source_path == input_root or input_root in resolved_source_path.parents, f'Package include source escapes input root: {source_path}'
		assert (
			resolved_source_path != package_root
			and resolved_source_path not in package_root.parents
			and package_root not in resolved_source_path.parents
		), f'Package include source overlaps package output: {source_path}'

	if target_root.exists():
		shutil.rmtree(target_root)
	target_root.mkdir(parents=True)

	for source_path in matches:
		destination_path = target_root / source_path.name
		if source_path.is_dir():
			shutil.copytree(source_path, destination_path, dirs_exist_ok=True)
		elif source_path.is_file():
			destination_path.parent.mkdir(parents=True, exist_ok=True)
			shutil.copy2(source_path, destination_path)

	log('Include', source_glob, '=>', target_root)
	update_package_include_single_zip(single_zip_path, package_root, target_root, compress_level)


def package_web_resources(
	output_path: Path,
	file_packager_path: Path,
	preload_files: Sequence[tuple[Path, str]],
	max_bundle_size: int = WEB_ASSET_BUNDLE_LIMIT,
) -> None:
	assert 0 < max_bundle_size <= WEB_ASSET_BUNDLE_LIMIT, 'Invalid Web asset bundle limit'
	assert preload_files, 'Web package requires preloaded files'
	bundles: list[list[tuple[Path, str]]] = [[]]
	bundle_size = 0
	seen_paths: set[str] = set()
	for source_path, virtual_path in sorted(preload_files, key=lambda entry: entry[1]):
		assert virtual_path not in seen_paths, f'Duplicate Web asset path: {virtual_path}'
		seen_paths.add(virtual_path)
		file_size = source_path.stat().st_size
		assert file_size <= max_bundle_size, f'Web asset exceeds bundle limit: {virtual_path} ({file_size} bytes)'
		if bundles[-1] and bundle_size + file_size > max_bundle_size:
			bundles.append([])
			bundle_size = 0
		bundles[-1].append((source_path, virtual_path))
		bundle_size += file_size

	with tempfile.TemporaryDirectory(prefix='web-preload-', dir=output_path) as temporary_path:
		loader_path = Path(temporary_path) / 'Resources.js'
		with loader_path.open('w', encoding='utf-8', newline='\n') as loader:
			for index, files in enumerate(bundles):
				bundle_name = f'Resources-{index}'
				bundle_loader_path = Path(temporary_path) / (bundle_name + '.js')
				arguments = [(output_path / (bundle_name + '.data')).as_posix(), '--preload']
				arguments.extend(source.as_posix().replace('@', '@@') + '@' + target.replace('@', '@@') for source, target in files)
				# Init.cmake guarantees FORCE_FILESYSTEM; --quiet acknowledges only that standalone reminder
				arguments.extend(['--js-output=' + bundle_loader_path.as_posix(), '--lz4', '--quiet'])
				response_path = Path(temporary_path) / (bundle_name + '.rsp.utf-8')
				response_path.write_text(shlex.join(arguments), encoding='utf-8')
				log('Package Web asset bundle', bundle_name, f'({len(files)} files, {sum(source.stat().st_size for source, _ in files)} bytes)')
				result = subprocess.call(
					[sys.executable or 'python3', str(file_packager_path), '@' + str(response_path)],
					env={**os.environ, 'EM_FILE_PACKAGER_MAX_CHUNK_SIZE_MB': str(WEB_ASSET_BUNDLE_LIMIT // (1024 * 1024))},
				)
				assert result == 0, f'Emscripten tools/file_packager.py failed for {bundle_name}: {result}'
				loader.write(bundle_loader_path.read_text(encoding='utf-8'))
				loader.write('\n')
		loader_path.replace(output_path / 'Resources.js')


def make_tar(
	name: str | Path,
	path: str | Path,
	mode: Literal['w', 'w:gz'],
	mode_overrides: Mapping[str, int] | None = None,
) -> None:
	mode_overrides = mode_overrides or {}
	archive_root = os.path.basename(os.fspath(path)).replace(os.sep, '/')

	def filter_member(tar_info: tarfile.TarInfo) -> tarfile.TarInfo:
		relative_name = tar_info.name.replace('\\', '/')
		if relative_name.startswith(archive_root + '/'):
			relative_name = relative_name[len(archive_root) + 1:]
		logical_mode = mode_overrides.get(relative_name)
		if logical_mode is not None:
			assert logical_mode in PACKAGE_FILE_MODES, 'Unsupported package file mode: ' + format(logical_mode, '03o')
			tar_info.mode = logical_mode
		return tar_info

	with tarfile.open(name, mode) as archive:
		archive.add(path, arcname=os.path.basename(os.fspath(path)), filter=filter_member)


def make_embedded_marker(size: int) -> bytearray:
	return bytearray([(index + 42) % 200 for index in range(size)])


@dataclass
class BinaryVariant:
	role: str = ''
	profiling: str = ''

	def log_name(self) -> str:
		return '+'.join(part for part in [self.role, self.profiling] if part)

	def output_suffix(self) -> str:
		return '_Profiling' if self.profiling else ''


@dataclass
class Packager:
	args: argparse.Namespace
	fomain: foconfig.ConfigParser
	pack_args: set[str] = field(init=False)
	output_path: str = field(init=False)
	build_tools_path: str = field(init=False)
	resources_dir: str = field(init=False)
	platform_binaries_dir: str = field(init=False)
	resource_pack_compress_level: int = field(init=False)
	resource_pack_jobs: int = field(init=False, default=1)
	resource_pack_min_compress_gain: int = field(init=False)
	bundle_compress_level: int = field(init=False)
	target_output_path: str = field(init=False)
	baking_path: str | None = field(init=False, default=None)
	embedded_data: bytes = field(init=False, default=b'')
	config_data: bytes = field(init=False, default=b'')
	target_config: foconfig.ConfigParser | None = field(init=False, default=None)
	logical_file_modes: dict[str, int] = field(init=False, default_factory=dict)
	resource_archive_paths: dict[str, str] = field(init=False, default_factory=dict)
	resource_pack_hash_library: str | None = field(init=False, default=None)
	resource_pack_hasher: resource_pack_hash.ResourcePackHasher | None = field(init=False, default=None)
	resource_usage_cache_key: tuple | None = field(init=False, default=None)
	loaded_resource_usage: resource_usage.UsageManifest | None = field(init=False, default=None)
	linked_client_payload_targets: frozenset[str] = field(init=False, default=frozenset())

	def __post_init__(self) -> None:
		validate_package_request(self.args)
		self.pack_args = set(self.args.pack.split('+'))
		self.output_path = os.path.realpath(self.args.output if self.args.output else os.getcwd()).rstrip('\\/')
		self.build_tools_path = os.path.dirname(os.path.realpath(__file__))
		# A removed or misspelled token would otherwise silently select nothing
		unknown_packs = sorted(self.pack_args - load_package_pack_names(self.build_tools_path))
		assert not unknown_packs, 'Unknown package pack token: ' + ', '.join(unknown_packs)
		self.resources_dir = self.fomain.mainSection().getStr('Common.ResourcesPath')
		self.platform_binaries_dir = self.fomain.mainSection().getStr('Common.PlatformBinariesPath')
		self.resource_pack_compress_level = self.args.resource_pack_compress_level if getattr(self.args, 'resource_pack_compress_level', None) is not None else self.fomain.mainSection().getInt('Baking.ResourcePackCompressLevel')
		self.resource_pack_jobs = self.args.resource_pack_jobs
		self.resource_pack_hash_library = resource_pack_hash.discover_library(self.args.input, getattr(self.args, 'resource_pack_hash_library', None))
		self.resource_pack_min_compress_gain = self.fomain.mainSection().getInt('Baking.ResourcePackMinCompressGain')
		self.bundle_compress_level = self.args.bundle_compress_level if getattr(self.args, 'bundle_compress_level', None) is not None else self.fomain.mainSection().getInt('Baking.BundleCompressLevel')
		self.target_output_path = self.build_target_output_path()

	def has_pack(self, name: str) -> bool:
		return name in self.pack_args

	def client_resources_dir(self) -> str:
		if self.args.target == 'Server':
			return os.path.join(self.resources_dir, CLIENT_RESOURCE_DIRECTORY)
		return self.resources_dir

	def build_target_output_path(self) -> str:
		path = os.path.join(self.output_path, self.args.devname + '-' + self.args.target)
		if self.args.target != self.args.config:
			path += '-' + self.args.config
		if self.args.platform == 'Windows':
			if self.args.binary_output_postfix and self.args.binary_output_postfix != self.args.config:
				path += '-' + self.args.binary_output_postfix
		else:
			path += '-' + self.args.platform
			if self.pack_args.intersection({'Portable', 'AppImage'}) and self.args.binary_output_postfix:
				path += '-' + self.args.binary_output_postfix
		return path

	def iter_arches(self) -> list[str]:
		arches = self.args.arch.split('+')
		if self.args.platform != 'Android':
			return arches

		normalized_arches: list[str] = []
		for arch in arches:
			canonical_arch = normalize_android_arch(arch)
			if canonical_arch not in normalized_arches:
				normalized_arches.append(canonical_arch)
		return normalized_arches

	def build_binary_entry(self, arch: str, variant: BinaryVariant) -> str:
		entry_arch = resolve_binary_entry_arch(self.args.platform, arch)
		entry = self.args.target + '-' + self.args.platform + '-' + entry_arch
		if variant.profiling == 'TotalProfiling':
			entry += '-Profiling_Total'
		elif variant.profiling == 'OnDemandProfiling':
			entry += '-Profiling_OnDemand'
		if self.has_pack('Debug'):
			entry += '-Debug'
		if self.args.binary_output_postfix:
			entry += '-' + self.args.binary_output_postfix
		return entry

	def build_output_variant_suffix(self, variant: BinaryVariant) -> str:
		return variant.output_suffix()

	def build_client_runtime_input_name(self, variant: BinaryVariant | None = None) -> str:
		role = variant.role if variant is not None else ''
		return self.args.devname + '_ClientLib' + role

	def build_client_runtime_alias_name(self, variant: BinaryVariant) -> str:
		return self.args.devname + '_Client' + variant.role

	def build_client_runtime_companion_names(self, runtime_ext: str) -> set[str]:
		# Client and ClientHeadless share one binary output directory. Package jobs can
		# therefore see a sibling runtime left by another target/job even when that
		# variant is not requested by the current pack. Treat all engine-owned client
		# runtime input/alias names as application binaries, not dependency DLLs/DSOs;
		# the selected variant is copied explicitly under its packaged output name
		runtime_variants = (BinaryVariant(), BinaryVariant(role='Headless'))
		return {
			name + runtime_ext
			for variant in runtime_variants
			for name in (self.build_client_runtime_input_name(variant), self.build_client_runtime_alias_name(variant))
		}

	def get_runtime_library_ext_for_platform(self, platform: str) -> str:
		if platform == 'Windows':
			return '.dll'
		if platform in ('Linux', 'Android'):
			return '.so'
		if platform in ('macOS', 'iOS'):
			return '.dylib'
		return ''

	def build_runtime_update_target_name(self, binary_entry_name: str) -> str | None:
		if not binary_entry_name.startswith('Client-'):
			return None
		after_client = binary_entry_name[len('Client-'):]
		# Optional trailing suffixes (-Profiling_Total/-OnDemand, -Debug, -{binary_output_postfix})
		# follow the platform/arch prefix, so pick the longest matching known (platform, arch)
		best_platform: str | None = None
		best_cxx_arch: str | None = None
		best_prefix_len = -1
		for (platform, arch_in_entry), cxx_arch in PACKAGER_TO_CXX_BINARY_TARGET_ARCH.items():
			prefix = platform + '-' + arch_in_entry
			if after_client == prefix or after_client.startswith(prefix + '-'):
				if len(prefix) > best_prefix_len:
					best_platform = platform
					best_cxx_arch = cxx_arch
					best_prefix_len = len(prefix)
		if best_platform is None or best_cxx_arch is None:
			return None
		return best_platform + '-' + best_cxx_arch

	@staticmethod
	def extract_binary_entry_postfix(binary_entry_name: str) -> str | None:
		# Mirror of build_binary_entry(): {target}-{platform}-{arch}[-Profiling_X][-Debug][-{binary_output_postfix}].
		# Returns the FO_BINARY_OUTPUT_POSTFIX segment (empty if absent), or None when the entry
		# doesn't match any known platform/arch. The server-side runtime payload packager uses
		# this to tag each PlatformBinaries/{target}/{name}.{ext} payload with its variant's
		# postfix so multiple FO_BINARY_OUTPUT_POSTFIX builds (e.g. Steam vs non-Steam) can
		# coexist under one binary_target_name and a client picks its own by PACKAGED_BUILD_NAME
		if not binary_entry_name.startswith('Client-'):
			return None
		after_client = binary_entry_name[len('Client-'):]
		best_prefix_len = -1
		for (platform, arch_in_entry), _ in PACKAGER_TO_CXX_BINARY_TARGET_ARCH.items():
			prefix = platform + '-' + arch_in_entry
			if after_client == prefix or after_client.startswith(prefix + '-'):
				if len(prefix) > best_prefix_len:
					best_prefix_len = len(prefix)
		if best_prefix_len < 0:
			return None
		remainder = after_client[best_prefix_len:]
		for opt in ('-Profiling_Total', '-Profiling_OnDemand'):
			if remainder == opt or remainder.startswith(opt + '-'):
				remainder = remainder[len(opt):]
				break
		if remainder == '-Debug' or remainder.startswith('-Debug-'):
			remainder = remainder[len('-Debug'):]
		if not remainder:
			return ''
		assert remainder.startswith('-'), 'Unexpected binary entry layout: ' + binary_entry_name
		return remainder[1:]

	def resolve_binary_input_dir(self, arch: str, variant: BinaryVariant, bin_name: str) -> str:
		return self.get_input(os.path.join('Binaries', self.build_binary_entry(arch, variant)), bin_name)

	def copy_pdb(self, bin_path: str, input_name: str, output_name: str) -> None:
		pdb_path = os.path.join(bin_path, input_name + '.pdb')
		assert os.path.isfile(pdb_path), 'PDB file not found: ' + pdb_path
		log('PDB file included')
		shutil.copy(pdb_path, os.path.join(self.target_output_path, output_name + '.pdb'))

	def strip_client_binary(self, file_path: str) -> None:
		# An ELF client carries its debug info and symbol tables inside; a PE client keeps them in a PDB the package leaves out
		if is_elf_file(file_path):
			log('Client binary stripped', file_path)
			strip_elf_symbols(file_path)

	def package_managed_client_symbols(self) -> None:
		self.package_baked_client_symbols(MANAGED_CLIENT_SYMBOLS_ENTRY, lambda relative_path: relative_path.startswith(MANAGED_CLIENT_SYMBOLS_DIRECTORY + '/'))

	def package_native_client_symbols(self) -> None:
		self.package_baked_client_symbols(NATIVE_CLIENT_SYMBOLS_ENTRY, is_native_client_symbol_resource)

	def package_baked_client_symbols(self, entry: str, is_symbol_resource: Callable[[str], bool]) -> None:
		assert self.baking_path, 'Baking path is not initialized'
		symbols_dir = os.path.join(self.target_output_path, CLIENT_SYMBOLS_DIRECTORY, entry)
		allowlists = self.get_resource_usage().packs
		for pack_name in self.get_target_resource_packs('Client'):
			for relative_path in sorted(allowlists[pack_name]):
				if not is_symbol_resource(relative_path):
					continue
				output_path = os.path.join(symbols_dir, PurePosixPath(relative_path).name)
				assert not os.path.exists(output_path), 'Two resource packs carry the same client symbols file: ' + relative_path
				os.makedirs(symbols_dir, exist_ok=True)
				shutil.copy(os.path.join(self.baking_path, pack_name, *relative_path.split('/')), output_path)
				log('Client symbols', entry, pack_name + '/' + relative_path)

	def package_client_symbols(self, entry_path: str, entry_name: str) -> None:
		symbols_dir = os.path.join(self.target_output_path, CLIENT_SYMBOLS_DIRECTORY, entry_name)
		for file_name in sorted(os.listdir(entry_path)):
			file_path = os.path.join(entry_path, file_name)
			if not os.path.isfile(file_path) or not is_client_symbol_source(file_path):
				continue
			os.makedirs(symbols_dir, exist_ok=True)
			shutil.copy(file_path, os.path.join(symbols_dir, file_name))
			log('Client symbols', entry_name, file_name)

	def copy_runtime_companions(self, bin_path: str, primary_name: str, primary_ext: str, excluded_names: set[str] | None = None) -> None:
		primary_file_name = primary_name + primary_ext
		excluded_names = excluded_names or set()

		for entry_name in sorted(os.listdir(bin_path)):
			entry_path = os.path.join(bin_path, entry_name)
			if not os.path.isfile(entry_path):
				continue
			if entry_name == primary_file_name:
				continue
			if entry_name in excluded_names:
				continue
			if os.path.splitext(entry_name)[1].lower() not in RUNTIME_COMPANION_EXTENSIONS and not re.search(r'\.so\.\d+(?:\.\d+)*$', entry_name):
				continue

			log('Runtime companion included', entry_name)
			shutil.copy(entry_path, os.path.join(self.target_output_path, entry_name))

	def package_platform_binary(self, bin_path: str, input_name: str, output_name: str, output_ext: str, excluded_companions: set[str] | None = None) -> str:
		output_file_path = os.path.join(self.target_output_path, output_name + output_ext)
		shutil.copy(os.path.join(bin_path, input_name + output_ext), output_file_path)
		if self.args.target == 'Client':
			self.strip_client_binary(output_file_path)
		self.patch_packaged_binary(output_file_path, output_name)
		self.copy_runtime_companions(bin_path, input_name, output_ext, excluded_companions)
		return output_file_path

	def package_all_client_runtime_update_payloads(self) -> None:
		copied_native_payloads: set[tuple[str, str]] = set()
		copied_resource_payloads: set[tuple[str, str]] = set()
		resource_payload_sources: dict[tuple[str, str], tuple[tuple[int, str], str]] = {}
		# A variant that never reaches PlatformBinaries leaves its players with 'update the client
		# manually' and nothing to act on, so every skip states its reason and the declared variants
		# are verified before the package is called done
		skipped_entries: list[str] = []
		client_embedded_data = self.make_embedded_data_for_target('Client')
		_, client_embedded_config_data = self.read_config_data('Client', embedded=True)
		managed_runtime_pack = self.find_managed_runtime_pack('Client')
		native_script_pack = self.find_native_script_pack('Client')
		native_payload_targets: set[str] = set()
		linked_payload_targets: set[str] = set()

		for input_dir in self.args.input:
			binaries_root = os.path.join(os.path.abspath(input_dir), 'Binaries')
			if not os.path.isdir(binaries_root):
				continue

			for entry_name in os.listdir(binaries_root):
				entry_path = os.path.join(binaries_root, entry_name)
				if not os.path.isdir(entry_path) or not entry_name.startswith('Client-'):
					continue

				request_target_name = self.build_runtime_update_target_name(entry_name)
				if request_target_name is None:
					continue

				entry_postfix = self.extract_binary_entry_postfix(entry_name)
				if entry_postfix is None:
					continue

				default_runtime_variant = BinaryVariant()
				headless_runtime_variant = BinaryVariant(role='Headless')

				build_hash_path = os.path.join(entry_path, self.args.devname + '_Client.build-hash')
				if not os.path.isfile(build_hash_path):
					build_hash_path = os.path.join(entry_path, self.build_client_runtime_input_name(default_runtime_variant) + '.build-hash')
				if not os.path.isfile(build_hash_path):
					skipped_entries.append(entry_name + ': no build hash file at ' + build_hash_path)
					log('Client platform update payload skipped', entry_name, 'no build hash file')
					continue

				with open(build_hash_path, 'r', encoding='utf-8-sig') as file:
					build_hash = file.read().strip()
				if build_hash != self.args.buildhash:
					skipped_entries.append(entry_name + ': built from ' + build_hash + ', package is ' + self.args.buildhash)
					log('Client platform update payload skipped', entry_name, 'build hash', build_hash, '!= package build hash', self.args.buildhash)
					continue

				self.package_client_symbols(entry_path, entry_name)

				# A runtime that links the client library carries it inside, so its target needs no library payload
				if read_native_script_linked_role(entry_path, Path(build_hash_path).stem) == 'Client':
					linked_payload_targets.add(request_target_name)
				else:
					native_payload_targets.add(request_target_name)

				if managed_runtime_pack is not None:
					payload_key = (request_target_name, managed_runtime_pack)
					runtime_dir = os.path.join(entry_path, MANAGED_RUNTIME_DIRECTORY)
					self.read_managed_runtime_identity(runtime_dir)
					# One updater path serves all variants, whose independent equivalent CoreLib builds may differ.
					# Prefer the least-qualified entry
					source_priority = (len(entry_name), entry_name)
					previous_source = resource_payload_sources.get(payload_key)
					if previous_source is None or source_priority < previous_source[0]:
						resource_payload_sources[payload_key] = (source_priority, runtime_dir)

				parts = request_target_name.split('-', 1)
				if len(parts) != 2:
					continue

				platform = parts[0]
				if platform not in SELF_UPDATING_CLIENT_PLATFORMS:
					continue

				runtime_ext = self.get_runtime_library_ext_for_platform(platform)
				if not runtime_ext:
					continue

				suffix = ''
				variant_entry_name = entry_name[:-(len(entry_postfix) + 1)] if entry_postfix else entry_name
				if variant_entry_name.endswith(('-Profiling_Total', '-Profiling_OnDemand', '-Profiling_Total-Debug', '-Profiling_OnDemand-Debug')):
					suffix = '_Profiling'

				# binary_output_postfix is appended to the staged payload name so two
				# binary entries that map to the same request_target_name (e.g.
				# Client-Linux-x64 vs Client-Linux-x64-Steam) do not collide. Each
				# client variant patches its own PACKAGED_BUILD_NAME to match the
				# resulting suffixed payload, so updater's remap_runtime_name picks
				# the right file
				postfix_suffix = '_' + entry_postfix if entry_postfix else ''

				variant_specs: list[tuple[str, BinaryVariant]] = []
				variant_specs.append((self.args.nicename + suffix + postfix_suffix, default_runtime_variant))
				headless_runtime_path = os.path.join(entry_path, self.build_client_runtime_input_name(headless_runtime_variant) + runtime_ext)
				if os.path.isfile(headless_runtime_path):
					variant_specs.append((self.args.nicename + suffix + '_Headless' + postfix_suffix, headless_runtime_variant))

				for output_name, runtime_variant in variant_specs:
					runtime_input_name = self.build_client_runtime_input_name(runtime_variant)
					runtime_input_path = os.path.join(entry_path, runtime_input_name + runtime_ext)
					if not os.path.isfile(runtime_input_path):
						skipped_entries.append(entry_name + ': no runtime library at ' + runtime_input_path)
						log('Client runtime update payload skipped', entry_name, 'no runtime library', runtime_input_path)
						continue

					build_hash_path = Path(entry_path) / (runtime_input_name + '.build-hash')
					if not build_hash_path.is_file() or build_hash_path.read_text(encoding='utf-8-sig').strip() != self.args.buildhash:
						continue

					payload_target_name = request_target_name
					payload_key = (payload_target_name, output_name)
					if payload_key in copied_native_payloads:
						continue

					payload_dir = os.path.join(self.target_output_path, self.platform_binaries_dir, payload_target_name)
					os.makedirs(payload_dir, exist_ok=True)
					output_path = os.path.join(payload_dir, output_name + runtime_ext)
					log('Client runtime update payload', output_path)
					shutil.copy(runtime_input_path, output_path)
					self.strip_client_binary(output_path)

					old_embedded_data = self.embedded_data
					old_config_data = self.config_data
					try:
						self.embedded_data = client_embedded_data
						self.config_data = client_embedded_config_data
						self.patch_packaged_binary(output_path, output_name)
					finally:
						self.embedded_data = old_embedded_data
						self.config_data = old_config_data

					# The PDB stays in ClientSymbols; the payload keeps its name without the build-machine path
					if platform == 'Windows':
						assert patch_pe_pdb_path(output_path, os.path.basename(output_path) + '.pdb'), 'Client runtime update payload RSDS not patched: ' + output_path

					copied_native_payloads.add(payload_key)

		mixed_targets = sorted(native_payload_targets & linked_payload_targets)
		assert not mixed_targets, 'Client variants of one target disagree on linking the native script library: ' + ', '.join(mixed_targets)
		self.linked_client_payload_targets = frozenset(linked_payload_targets)

		for (request_target_name, pack_name), (_, runtime_dir) in sorted(resource_payload_sources.items()):
			payload_dir = os.path.join(self.target_output_path, self.platform_binaries_dir, request_target_name)
			os.makedirs(payload_dir, exist_ok=True)
			output_path = os.path.join(payload_dir, pack_name + '.fores')
			log('Client managed resource payload', output_path)
			self.write_resource_pack_with_runtime(output_path, pack_name, runtime_dir, 'Client', self.native_script_payload_targets(request_target_name))
			copied_resource_payloads.add((request_target_name, pack_name))

		# Without a managed runtime beside them the libraries still need a payload of their own target
		if native_script_pack is not None and native_script_pack != managed_runtime_pack:
			for request_target_name in sorted(native_payload_targets):
				payload_dir = os.path.join(self.target_output_path, self.platform_binaries_dir, request_target_name)
				os.makedirs(payload_dir, exist_ok=True)
				output_path = os.path.join(payload_dir, native_script_pack + '.fores')
				log('Client native script payload', output_path)
				self.write_native_script_payload(output_path, native_script_pack, request_target_name)
				copied_resource_payloads.add((request_target_name, native_script_pack))

		self.verify_expected_client_runtime_payloads(
			copied_native_payloads, copied_resource_payloads, managed_runtime_pack, skipped_entries, native_script_pack)

	def native_script_payload_targets(self, request_target_name: str) -> set[str]:
		platform = request_target_name.split('-', 1)[0]
		if platform not in NATIVE_SCRIPT_DYNAMIC_PLATFORMS or request_target_name in self.linked_client_payload_targets:
			return set()
		return {request_target_name}

	def write_native_script_payload(self, archive_path: str, pack_name: str, request_target_name: str) -> None:
		assert self.baking_path, 'Baking path is not initialized'
		pack_base = os.path.join(self.baking_path, pack_name)
		files = self.collect_resource_files(pack_name, 'Client', self.native_script_payload_targets(request_target_name))
		entries = [(self.resource_entry_name(file_path, pack_base), file_path) for file_path in files]
		self.write_target_resource_pack_entries(archive_path, entries, 'Client')

	def find_native_script_pack(self, target: Literal['Client', 'Server']) -> str | None:
		assert self.baking_path, 'Baking path is not initialized'
		role_dir = NATIVE_SCRIPT_ROLE_DIRECTORY_PREFIX + target.lower()
		native_packs = [
			pack_name
			for pack_name in self.get_target_resource_packs(target)
			if os.path.isdir(os.path.join(self.baking_path, pack_name, *role_dir.split('/')))
		]
		assert len(native_packs) <= 1, f'Native script libraries must belong to exactly one {target.lower()} resource pack'
		return native_packs[0] if native_packs else None

	@staticmethod
	def staged_payload_satisfies(copied_payloads: set[tuple[str, str]], target_name: str, output_name: str) -> bool:
		return (target_name, output_name) in copied_payloads

	def verify_expected_client_runtime_payloads(
		self,
		copied_native_payloads: set[tuple[str, str]],
		copied_resource_payloads: set[tuple[str, str]],
		managed_runtime_pack: str | None,
		skipped_entries: list[str],
		native_script_pack: str | None = None,
	) -> None:
		# The server package declares which client variants it distributes. Without this check a variant
		# that was not built, or was built from another commit, is dropped in silence and the first
		# report comes from a player told to update the client by hand
		for expectation in getattr(self.args, 'expect_client_runtime', ()) or ():
			parts = expectation.split(':')
			assert len(parts) in (2, 3), 'Expected client runtime must be Platform:arch[:postfix], got: ' + expectation
			platform, arch = parts[0], parts[1]
			postfix = parts[2] if len(parts) == 3 else ''

			entry_arch = resolve_binary_entry_arch(platform, arch)
			binary_entry = 'Client-' + platform + '-' + entry_arch + ('-' + postfix if postfix else '')
			target_name = self.build_runtime_update_target_name(binary_entry)
			assert target_name is not None, 'Expected client runtime names an unknown platform/arch: ' + expectation

			if native_script_pack is not None and target_name not in self.linked_client_payload_targets and (target_name, native_script_pack) not in copied_resource_payloads:
				reasons = self.describe_missing_client_payloads(copied_resource_payloads, skipped_entries)
				raise AssertionError(
					'Client native script payload missing from the server package: expected '
					+ native_script_pack + '.fores under PlatformBinaries/' + target_name
					+ ' (from ' + binary_entry + '). This client would find no native script library of its own target. Skipped entries: '
					+ reasons)

			if managed_runtime_pack is not None and (target_name, managed_runtime_pack) not in copied_resource_payloads:
				reasons = self.describe_missing_client_payloads(copied_resource_payloads, skipped_entries)
				raise AssertionError(
					'Client managed resource payload missing from the server package: expected '
					+ managed_runtime_pack + '.fores under PlatformBinaries/' + target_name
					+ ' (from ' + binary_entry + '). This client would receive managed class libraries for another platform. Skipped entries: '
					+ reasons)

			if platform not in SELF_UPDATING_CLIENT_PLATFORMS:
				continue

			output_name = self.args.nicename + ('_' + postfix if postfix else '')
			if self.staged_payload_satisfies(copied_native_payloads, target_name, output_name):
				continue

			reasons = self.describe_missing_client_payloads(copied_native_payloads, skipped_entries)
			raise AssertionError(
				'Client runtime payload missing from the server package: expected ' + output_name + ' under PlatformBinaries/' + target_name
				+ ' (from ' + binary_entry + '). Clients of this variant would be told to update manually. Skipped entries: ' + reasons)

	@staticmethod
	def describe_missing_client_payloads(copied_payloads: set[tuple[str, str]], skipped_entries: list[str]) -> str:
		if skipped_entries:
			return '; '.join(skipped_entries)
		if copied_payloads:
			return 'staged ' + ', '.join(sorted(target + '/' + name for target, name in copied_payloads))
		return 'no client binaries directory was found for it'

	def select_platform_packager(self) -> Callable[[], None]:
		if self.args.platform == 'Windows':
			return self.package_windows
		if self.args.platform == 'Linux':
			return self.package_linux
		if self.args.platform == 'Web':
			return self.package_web
		if self.args.platform == 'Android':
			return self.package_android
		if self.args.platform == 'macOS':
			return self.package_macos
		if self.args.platform == 'iOS':
			return self.package_ios
		raise AssertionError('Unknown build target')

	def prepare_output(self) -> None:
		log('Output to', self.target_output_path)
		if os.path.isdir(self.target_output_path):
			for entry_name in os.listdir(self.target_output_path):
				entry_path = os.path.join(self.target_output_path, entry_name)
				if os.path.isdir(entry_path) and not os.path.islink(entry_path):
					shutil.rmtree(entry_path, True)
				else:
					try:
						os.remove(entry_path)
					except FileNotFoundError:
						pass
		else:
			shutil.rmtree(self.target_output_path, True)
			if os.path.isfile(self.target_output_path):
				os.remove(self.target_output_path)
		if os.path.isfile(self.target_output_path + '.zip'):
			os.remove(self.target_output_path + '.zip')
		os.makedirs(self.target_output_path, exist_ok=True)

	def cleanup_output(self) -> None:
		if self.target_output_path:
			shutil.rmtree(self.target_output_path, True)
			if self.has_pack('Zip'):
				archive_path = self.target_output_path + '.zip'
				try:
					os.remove(archive_path)
				except FileNotFoundError:
					pass
				except OSError as error:
					log('Failed to clean package zip after packaging error:', archive_path, error)
		for path in getattr(self, 'portable_artifacts', []):
			try:
				Path(path).unlink(missing_ok=True)
			except OSError as error:
				log('Failed to clean portable package artifact after packaging error:', path, error)

	def record_logical_file_mode(self, file_path: str | Path, logical_mode: int) -> None:
		assert logical_mode in PACKAGE_FILE_MODES, 'Unsupported package file mode: ' + format(logical_mode, '03o')
		relative_path = Path(file_path).resolve().relative_to(Path(self.target_output_path).resolve()).as_posix()
		validate_package_mode_path(relative_path)
		if not hasattr(self, 'logical_file_modes'):
			self.logical_file_modes = {}
		self.logical_file_modes[relative_path] = logical_mode

	def persist_logical_file_modes(self) -> None:
		package_root = Path(self.output_path)
		target_root = Path(self.target_output_path)
		target_prefix = target_root.resolve().relative_to(package_root.resolve()).as_posix().rstrip('/') + '/'
		replaced_prefix = target_prefix if self.pack_args.intersection({'Portable', 'AppImage'}) else None
		all_modes = {
			path: mode
			for path, mode in read_package_mode_manifest(package_root, replaced_prefix=replaced_prefix).items()
			if not path.startswith(target_prefix)
		}

		logical_file_modes = getattr(self, 'logical_file_modes', {})
		if self.has_pack('Raw'):
			all_modes.update({target_prefix + path: mode for path, mode in logical_file_modes.items()})
		if self.has_pack('Root'):
			all_modes.update(logical_file_modes)

		write_package_mode_manifest(package_root, all_modes)

	def has_input(self, subdir: str, input_type: str) -> bool:
		return any(os.path.isfile(os.path.join(os.path.abspath(input_dir), subdir, input_type + '.build-hash')) for input_dir in self.args.input)

	def get_input(self, subdir: str, input_type: str) -> str:
		for input_dir in self.args.input:
			abs_dir = os.path.join(os.path.abspath(input_dir), subdir)
			if os.path.isdir(abs_dir):
				build_hash_path = os.path.join(abs_dir, input_type + '.build-hash')
				if not os.path.isfile(build_hash_path):
					continue
				with open(build_hash_path, 'r', encoding='utf-8-sig') as file:
					build_hash = file.read().strip()
				assert build_hash == self.args.buildhash, 'Build hash file ' + build_hash_path + ' has wrong hash'
				return abs_dir
		raise AssertionError('Input dir ' + subdir + ' not found for ' + input_type)

	def get_target_resource_packs(self, target: str) -> list[str]:
		resource_entries: list[str] = []
		for res_pack in self.fomain.getSections('ResourcePack'):
			server_only = res_pack.getBool('ServerOnly', False)
			client_only = res_pack.getBool('ClientOnly', False)
			mapper_only = res_pack.getBool('MapperOnly', False)
			if target == 'Server' and not client_only and not mapper_only:
				resource_entries.append(res_pack.getStr('Name'))
			if target == 'Client' and not server_only and not mapper_only:
				resource_entries.append(res_pack.getStr('Name'))
		return resource_entries

	def filter_resource_file(self, target: str, file_path: str) -> bool:
		if not os.path.isfile(file_path):
			return False
		resource_path = os.path.relpath(file_path, self.baking_path) if self.baking_path else file_path
		return resource_path_matches_target(target, resource_path)

	def get_resource_usage(self) -> resource_usage.UsageManifest:
		assert self.baking_path, 'Baking path is not initialized'
		cache_key = resource_usage.usage_cache_key(self.baking_path, self.args.buildhash)
		cached = getattr(self, 'loaded_resource_usage', None)

		if cached is not None and getattr(self, 'resource_usage_cache_key', None) == cache_key:
			return cached

		usage = resource_usage.load_usage_manifest(self.baking_path, self.args.buildhash)
		self.resource_usage_cache_key = cache_key
		self.loaded_resource_usage = usage
		return usage

	def collect_on_demand_files(self, pack_name: str) -> list[str]:
		assert self.baking_path, 'Baking path is not initialized'
		pack_root = os.path.join(self.baking_path, pack_name)
		files = [os.path.join(pack_root, *relative_path.split('/'))
			for relative_path in sorted(self.get_resource_usage().on_demand.get(pack_name, ()))]
		for file_path in files:
			assert self.filter_resource_file('Client', file_path), 'On-demand resource is not a client one: ' + file_path
		return files

	def collect_resource_files(self, pack_name: str, target: str, native_targets: set[str] | None = None) -> list[str]:
		assert self.baking_path, 'Baking path is not initialized'
		usage = self.get_resource_usage()
		used_paths = usage.packs.get(pack_name)
		assert used_paths is not None, 'Resource pack is not listed in the resource usage manifest: ' + pack_name
		if target == 'Client':
			used_paths -= usage.on_demand.get(pack_name, frozenset())
		pack_root = os.path.join(self.baking_path, pack_name)
		selected_config_relative_path: str | None = None

		if pack_name == METADATA_PACK_NAME:
			selected_config_name, _ = self.read_config_data(target)
			selected_config_relative_path = PurePosixPath(selected_config_name.replace(os.sep, '/')).as_posix()
			assert selected_config_relative_path in used_paths, (
				'Selected config is not listed in the resource usage manifest: ' + pack_name + '/' + selected_config_relative_path)

		selected_paths = sorted(used_paths)
		if selected_config_relative_path is not None:
			# Every baked profile is listed as used; Metadata ships only the package-selected full config
			selected_paths = [
				relative_path for relative_path in selected_paths
				if relative_path == selected_config_relative_path or not PurePosixPath(relative_path).suffix.startswith('.fomain-')
			]

		selected_paths = [relative_path for relative_path in selected_paths if not is_client_symbol_path(relative_path)]

		files = [os.path.join(pack_root, *relative_path.split('/')) for relative_path in selected_paths]
		files = [file_path for file_path in files if self.filter_resource_file(target, file_path)]
		files = self.select_native_script_libraries(pack_root, files, native_targets)

		# A client proves by the digests that a payload it already holds belongs to this very build
		if target == 'Client' and pack_name == METADATA_PACK_NAME and usage.on_demand:
			files.append(self.get_on_demand_file(ON_DEMAND_DIGESTS_NAME))
		return files

	def resource_entry_name(self, file_path: str, pack_root: str) -> str:
		assert self.baking_path, 'Baking path is not initialized'
		# The digests lie beside the packs, since no baker of a pack produces them
		if file_path == os.path.join(self.baking_path, ON_DEMAND_DIGESTS_NAME):
			return ON_DEMAND_DIGESTS_NAME
		return os.path.relpath(file_path, pack_root).replace(os.sep, '/')

	def get_on_demand_file(self, name: str) -> str:
		assert self.baking_path, 'Baking path is not initialized'
		file_path = os.path.join(self.baking_path, name)
		assert os.path.isfile(file_path), 'On-demand resource file is not baked: ' + file_path
		return file_path

	def native_script_targets(self) -> set[str]:
		return native_script_target_names(self.args.platform, (resolve_binary_entry_arch(self.args.platform, arch) for arch in self.iter_arches()))

	def linked_native_script_libraries(self) -> set[tuple[str, str]]:
		"""(Role directory, library target) pairs the package binaries link, whose baked libraries the package leaves out."""
		linked_libraries: set[tuple[str, str]] = set()
		binary_name = self.args.devname + '_' + self.args.target

		for arch in self.iter_arches():
			binary_entry = os.path.join('Binaries', self.build_binary_entry(arch, BinaryVariant()))
			if not self.has_input(binary_entry, binary_name):
				continue

			role = read_native_script_linked_role(self.get_input(binary_entry, binary_name), binary_name)
			if role is not None:
				role_dir = NATIVE_SCRIPT_ROLE_DIRECTORY_PREFIX + role.lower()
				linked_libraries.update((role_dir, target) for target in native_script_target_names(self.args.platform, (resolve_binary_entry_arch(self.args.platform, arch),)))

		return linked_libraries

	def select_native_script_libraries(self, pack_root: str, files: Sequence[str], native_targets: set[str] | None) -> list[str]:
		# A role loads the one library of its target; a bake without libraries of a role leaves nothing to check
		selected_files: list[str] = []
		role_targets: dict[str, list[str]] = {}
		linked_libraries: set[tuple[str, str]] = set()

		for file_path in files:
			relative_path = os.path.relpath(file_path, pack_root).replace(os.sep, '/')
			library_target = native_script_library_target(relative_path)
			if library_target is None:
				selected_files.append(file_path)
				continue

			# Only a pack with libraries needs the platform of the package, and a role its binaries link loads none
			if native_targets is None:
				native_targets = self.native_script_targets()
				linked_libraries = self.linked_native_script_libraries()
			role_dir = PurePosixPath(relative_path).parent.as_posix()
			targets = role_targets.setdefault(role_dir, [])
			if library_target in native_targets and (role_dir, library_target) not in linked_libraries:
				selected_files.append(file_path)
				targets.append(library_target)

		for role_dir, targets in sorted(role_targets.items()):
			for native_target in sorted(native_targets or ()):
				if (role_dir, native_target) in linked_libraries:
					continue
				count = targets.count(native_target)
				assert count == 1, (
					f'{role_dir} holds {count} native script libraries for {native_target}, the package needs exactly one: '
					'bake on that target or add the library its build produced')

		return selected_files

	def stage_client_native_script_libraries(self, entries: Sequence[tuple[str, str]], staging_dir: str) -> list[tuple[str, str]]:
		# A player gets the library without its symbols and without the build-machine path of its PDB, as the client binaries
		staged_entries: list[tuple[str, str]] = []

		for arcname, file_path in entries:
			if native_script_library_target(arcname) is None:
				staged_entries.append((arcname, file_path))
				continue

			library_name = PurePosixPath(arcname).name
			staged_path = os.path.join(staging_dir, library_name)
			shutil.copy(file_path, staged_path)
			self.strip_client_binary(staged_path)
			if PurePosixPath(library_name).suffix.lower() == '.dll':
				assert patch_pe_pdb_path(staged_path, PurePosixPath(library_name).stem + '.pdb'), 'Native script client library RSDS not patched: ' + file_path
				# The pack seals the bytes, so the signing hook of the package binaries signs the library first
				self.sign_binary(staged_path)
			staged_entries.append((arcname, staged_path))

		return staged_entries

	def write_target_resource_pack_entries(self, archive_path: str, entries: Sequence[tuple[str, str]], target: str) -> None:
		if target != 'Client' or all(native_script_library_target(arcname) is None for arcname, _ in entries):
			self.write_resource_pack_entries(archive_path, entries)
			return

		with tempfile.TemporaryDirectory() as staging_dir:
			self.write_resource_pack_entries(archive_path, self.stage_client_native_script_libraries(entries, staging_dir))

	def make_embedded_data_for_target(self, target: str) -> bytes:
		assert self.baking_path, 'Baking path is not initialized'
		for pack_name in self.get_target_resource_packs(target):
			if pack_name == EMBEDDED_PACK_NAME:
				files = self.collect_resource_files(pack_name, target)
				return self.make_embedded_pack(files, os.path.join(self.baking_path, pack_name))
		raise AssertionError('Embedded resource pack not found for ' + target)

	def read_config_data(self, target: str, embedded: bool = False) -> tuple[str, bytes]:
		assert self.baking_path, 'Baking path is not initialized'
		config_suffix = 'client' if target == 'Client' else 'server'
		config_name = (self.args.config if self.args.config else '(Root)') + '.fomain-'
		if embedded:
			config_name += 'embedded-'
		config_name += config_suffix
		config_path = os.path.join(self.baking_path, METADATA_PACK_NAME, config_name)
		assert os.path.isfile(config_path), 'Config file not found'
		with open(config_path, 'r', encoding='utf-8-sig') as file:
			config_data = file.read()
		if embedded:
			lines = config_data.split('\n')
			for index, line in enumerate(lines):
				if line.startswith('['):
					break
				if line.startswith('Common.ResourcesPath='):
					lines.insert(0, lines.pop(index))
					break
			config_data = '\n'.join(lines)
		return config_name, config_data.encode('utf-8')

	def write_resource_pack_files(self, archive_path: str, base_path: str, files: Sequence[str]) -> None:
		entries = sorted((os.path.relpath(file_path, base_path).replace(os.sep, '/'), file_path) for file_path in files)
		self.write_resource_pack_entries(archive_path, entries)

	def resource_archive_cache_key(self, entries: Sequence[tuple[str, str]]) -> str:
		digest = hashlib.sha256()
		digest.update(struct.pack(
			'<III', RESOURCE_ARCHIVE_CACHE_FORMAT, self.resource_pack_compress_level, self.resource_pack_min_compress_gain))

		for arcname, file_path in entries:
			name = arcname.encode('utf-8')
			digest.update(struct.pack('<QQ', len(name), os.path.getsize(file_path)))
			digest.update(name)

			with open(file_path, 'rb') as source:
				for chunk in iter(lambda: source.read(RESOURCE_ARCHIVE_HASH_CHUNK_BYTES), b''):
					digest.update(chunk)

		return digest.hexdigest()

	def run_resource_archive_cache_helper(self, action: str, key: str, archive_path: str) -> int | None:
		if getattr(self, 'resource_archive_cache_unavailable', False):
			return None

		helper = os.environ.get(RESOURCE_ARCHIVE_CACHE_HELPER_ENV)

		if not helper:
			return None

		assert os.path.isfile(helper), RESOURCE_ARCHIVE_CACHE_HELPER_ENV + ' is not a file: ' + helper
		status = subprocess.run(
			[sys.executable, helper, action, '--key', key, '--archive', archive_path], check=False).returncode

		if status == RESOURCE_ARCHIVE_CACHE_UNAVAILABLE:
			self.resource_archive_cache_unavailable = True

		return status

	def restore_resource_archive(self, archive_path: str, key: str, entry_names: Sequence[str]) -> bool:
		local_archives = getattr(self, 'resource_archive_paths', {})
		local_path = local_archives.get(key)

		if local_path is not None and os.path.isfile(local_path):
			if os.path.normcase(os.path.realpath(local_path)) != os.path.normcase(os.path.realpath(archive_path)):
				shutil.copy2(local_path, archive_path)

			validate_resource_pack(archive_path, entry_names, **self.resource_pack_hash_options())
			log('Resource archive local hit', key)
			return True

		status = self.run_resource_archive_cache_helper('restore', key, archive_path)

		if status is None or status in (RESOURCE_ARCHIVE_CACHE_MISS, RESOURCE_ARCHIVE_CACHE_UNAVAILABLE):
			return False

		assert status == 0, 'Resource archive cache restore failed with exit code ' + str(status)
		validate_resource_pack(archive_path, entry_names, **self.resource_pack_hash_options())
		log('Resource archive cache hit', key)
		return True

	def resource_pack_hash_options(self) -> dict[str, Callable[..., int]]:
		if self.resource_pack_hash_library is None:
			return {}

		if self.resource_pack_hasher is None:
			self.resource_pack_hasher = resource_pack_hash.ResourcePackHasher(self.resource_pack_hash_library)
			log('Resource archive native hash', self.resource_pack_hash_library)

		return {'hash_bytes': self.resource_pack_hasher.hash_bytes}

	def remember_resource_archive(self, archive_path: str, key: str) -> None:
		if not hasattr(self, 'resource_archive_paths'):
			self.resource_archive_paths = {}

		archive_identity = os.path.normcase(os.path.realpath(archive_path))
		self.resource_archive_paths = {
			cached_key: cached_path
			for cached_key, cached_path in self.resource_archive_paths.items()
			if os.path.normcase(os.path.realpath(cached_path)) != archive_identity
		}
		self.resource_archive_paths[key] = archive_path

	def write_resource_pack_entries(self, archive_path: str, entries: Sequence[tuple[str, str]]) -> None:
		entries = sorted(entries)
		entry_names = [arcname for arcname, _ in entries]
		assert len(entry_names) == len(set(entry_names)), 'Duplicate resource pack entry in ' + archive_path
		cache_key = self.resource_archive_cache_key(entries)

		if self.restore_resource_archive(archive_path, cache_key, entry_names):
			self.remember_resource_archive(archive_path, cache_key)
			return

		try:
			write_resource_pack(
				archive_path, entries, self.resource_pack_compress_level, self.resource_pack_min_compress_gain, **self.resource_pack_hash_options())
			validate_resource_pack(archive_path, entry_names, **self.resource_pack_hash_options())
		except Exception:
			self.run_resource_archive_cache_helper('release', cache_key, archive_path)
			raise

		status = self.run_resource_archive_cache_helper('store', cache_key, archive_path)
		assert status in (None, 0), 'Resource archive cache store failed with exit code ' + str(status)
		self.remember_resource_archive(archive_path, cache_key)

	def find_managed_runtime_pack(self, target: Literal['Client', 'Server']) -> str | None:
		assert self.baking_path, 'Baking path is not initialized'
		managed_packs = [
			pack_name
			for pack_name in self.get_target_resource_packs(target)
			if os.path.isdir(os.path.join(self.baking_path, pack_name, MANAGED_RUNTIME_DIRECTORY))
		]
		assert len(managed_packs) <= 1, f'Managed runtime payload must belong to exactly one {target.lower()} resource pack'
		if not managed_packs:
			return None

		self.read_managed_runtime_identity(os.path.join(self.baking_path, managed_packs[0], MANAGED_RUNTIME_DIRECTORY))
		return managed_packs[0]

	@staticmethod
	def read_managed_runtime_identity(runtime_dir: str) -> bytes:
		manifest_path = os.path.join(runtime_dir, MANAGED_RUNTIME_MANIFEST)
		corelib_path = os.path.join(runtime_dir, MANAGED_CORELIB_RELATIVE_PATH)
		assert os.path.isfile(manifest_path), 'Managed runtime manifest not found: ' + manifest_path
		assert os.path.isfile(corelib_path), 'Managed System.Private.CoreLib.dll not found: ' + corelib_path
		with open(manifest_path, 'rb') as manifest_file:
			identity = manifest_file.read()
		assert identity, 'Managed runtime manifest is empty: ' + manifest_path
		return identity

	def write_resource_pack_with_runtime(
		self,
		archive_path: str,
		pack_name: str,
		runtime_dir: str,
		target: Literal['Client', 'Server'],
		native_targets: set[str] | None = None,
	) -> None:
		assert self.baking_path, 'Baking path is not initialized'
		self.read_managed_runtime_identity(runtime_dir)

		pack_base = os.path.join(self.baking_path, pack_name)
		baked_runtime_base = os.path.realpath(os.path.join(pack_base, MANAGED_RUNTIME_DIRECTORY))
		entries = [
			(self.resource_entry_name(file_path, pack_base), file_path)
			for file_path in self.collect_resource_files(pack_name, target, native_targets)
			if os.path.commonpath((baked_runtime_base, os.path.realpath(file_path))) != baked_runtime_base
		]

		# The selection runs over this target's own class libraries, whose references may differ from the baker host's
		pack_assemblies = [
			managed_runtime_payload.read_assembly_identity_file(Path(file_path))
			for arcname, file_path in entries
			if arcname.startswith(MANAGED_ASSEMBLIES_DIRECTORY + '/') and arcname.endswith('.dll')
		]
		runtime_files, runtime_manifest = managed_runtime_payload.select_payload(Path(runtime_dir), pack_assemblies)
		entries.extend(
			(MANAGED_RUNTIME_DIRECTORY + '/' + relative_path.as_posix(), os.path.join(runtime_dir, *relative_path.parts))
			for relative_path in runtime_files
		)

		with tempfile.TemporaryDirectory() as manifest_dir:
			manifest_path = os.path.join(manifest_dir, MANAGED_RUNTIME_MANIFEST)
			with open(manifest_path, 'w', encoding='utf-8', newline='\n') as manifest_file:
				manifest_file.write(runtime_manifest)
			entries.append((MANAGED_RUNTIME_DIRECTORY + '/' + MANAGED_RUNTIME_MANIFEST, manifest_path))
			self.write_target_resource_pack_entries(archive_path, entries, target)

	def package_target_managed_runtime_resources(self, target: Literal['Client', 'Server']) -> None:
		managed_runtime_pack = self.find_managed_runtime_pack(target)
		if managed_runtime_pack is None:
			return

		packaged_identity: bytes | None = None
		packaged_runtime_dir: str | None = None
		for arch in self.iter_arches():
			binary_entry = self.build_binary_entry(arch, BinaryVariant())
			bin_path = self.get_input(os.path.join('Binaries', binary_entry), self.args.devname + '_' + target)
			runtime_dir = os.path.join(bin_path, MANAGED_RUNTIME_DIRECTORY)
			runtime_identity = self.read_managed_runtime_identity(runtime_dir)
			assert packaged_identity is None or packaged_identity == runtime_identity, (
				f'{target} package architectures carry different managed runtime payloads')
			packaged_identity = runtime_identity
			packaged_runtime_dir = runtime_dir

		assert packaged_runtime_dir is not None, f'{target} package has no managed runtime source architecture'
		archive_path = os.path.join(self.target_output_path, self.resources_dir, managed_runtime_pack + '.fores')
		log(f'Replace baked managed runtime with {target.lower()} platform payload', archive_path)
		self.write_resource_pack_with_runtime(
			archive_path,
			managed_runtime_pack,
			packaged_runtime_dir,
			target,
		)

	def write_stable_zip_entry(self, archive: zipfile.ZipFile, file_path: str, arcname: str) -> None:
		info = zipfile.ZipInfo(filename=arcname, date_time=(1980, 1, 1, 0, 0, 0))
		info.create_system = 3
		info.compress_type = zipfile.ZIP_DEFLATED
		info.external_attr = 0o644 << 16
		with open(file_path, 'rb') as src, archive.open(info, 'w') as dst:
			shutil.copyfileobj(src, dst)

	def make_embedded_pack(self, files: Sequence[str], base_path: str) -> bytes:
		embedded_buffer = io.BytesIO()
		zip_entries = [os.path.relpath(file_path, base_path).replace(os.sep, '/') for file_path in files]
		with zipfile.ZipFile(embedded_buffer, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=self.bundle_compress_level) as archive:
			for arcname, file_path in zip(zip_entries, files):
				self.write_stable_zip_entry(archive, file_path, arcname)
		data = embedded_buffer.getvalue()
		validate_resource_zip(io.BytesIO(data), zip_entries, 'embedded resource pack')
		return struct.pack('I', len(data)) + data

	def ensure_resource_dirs(self) -> None:
		if self.args.target == 'Server':
			os.makedirs(os.path.join(self.target_output_path, self.resources_dir), exist_ok=True)
			os.makedirs(os.path.join(self.target_output_path, self.client_resources_dir()), exist_ok=True)
		elif self.args.target == 'Client':
			os.makedirs(os.path.join(self.target_output_path, self.resources_dir), exist_ok=True)

	def package_resource_pack(self, pack_name: str, files: Sequence[str], base_res_name: str) -> None:
		assert self.baking_path, 'Baking path is not initialized'
		base_path = os.path.join(self.baking_path, pack_name)
		archive_name = pack_name + '.fores'
		archive_path = os.path.join(self.target_output_path, base_res_name, archive_name)
		log('Make pack', pack_name, '=>', archive_name, '(' + str(len(files)) + ')')

		entries = [(self.resource_entry_name(file_path, base_path), file_path) for file_path in files]
		if any(native_script_library_target(arcname) is not None for arcname, _ in entries):
			# Libraries reach only the packs of the package target, the generic client packs of a server leave them out
			self.write_target_resource_pack_entries(archive_path, entries, self.args.target)
			return
		self.write_resource_pack_entries(archive_path, entries)

	def package_resource_packs(self, packs: Sequence[tuple[str, Sequence[str], str]]) -> None:
		if self.resource_pack_jobs == 1 or len(packs) < 2:
			for pack_name, files, base_res_name in packs:
				self.package_resource_pack(pack_name, files, base_res_name)
			return

		parents = list(range(len(packs)))
		aliases: dict[tuple[str, str], int] = {}

		def find_group(index: int) -> int:
			while parents[index] != index:
				index = parents[index]
			return index

		for index, (pack_name, _, base_res_name) in enumerate(packs):
			archive_path = os.path.join(self.target_output_path, base_res_name, pack_name + '.fores')
			identity = os.path.normcase(os.path.realpath(archive_path))
			for alias in (('pack', os.path.normcase(pack_name)), ('destination', identity)):
				if alias in aliases:
					parents[find_group(index)] = find_group(aliases[alias])
				else:
					aliases[alias] = index

		groups: dict[int, list[tuple[str, Sequence[str], str]]] = {}
		for index, pack in enumerate(packs):
			groups.setdefault(find_group(index), []).append(pack)

		worker_count = min(self.resource_pack_jobs, len(groups))
		batches: list[list[tuple[str, Sequence[str], str]]] = [[] for _ in range(worker_count)]
		batch_bytes = [0] * worker_count
		weighted_groups = [(sum(os.path.getsize(path) for _, files, _ in group for path in files), group)
			for group in groups.values()]
		for group_bytes, group in sorted(weighted_groups, key=lambda entry: entry[0], reverse=True):
			worker_index = min(range(worker_count), key=lambda index: (batch_bytes[index], len(batches[index])))
			batches[worker_index].extend(group)
			batch_bytes[worker_index] += group_bytes

		# Sharing a worker preserves local archive reuse and prevents concurrent writes to one destination
		worker_packager = copy.copy(self)
		worker_packager.resource_archive_paths = {}
		worker_packager.resource_pack_hasher = None
		with ProcessPoolExecutor(max_workers=worker_count, mp_context=multiprocessing.get_context('spawn')) as executor:
			futures = [executor.submit(package_resource_pack_batch, worker_packager, batch) for batch in batches]
			for future in futures:
				archive_paths, cache_unavailable = future.result()
				for key, archive_path in archive_paths.items():
					self.remember_resource_archive(archive_path, key)
				if cache_unavailable:
					self.resource_archive_cache_unavailable = True

	def load_config_data(self) -> None:
		# Binaries carry the embedded profile while package options keep the full selected profile
		config_name, full_config_data = self.read_config_data(self.args.target)
		embedded_config_name, self.config_data = self.read_config_data(self.args.target, embedded=True)
		self.target_config = load_config_from_data(full_config_data)
		self.resources_dir = self.target_config.mainSection().getStr('Common.ResourcesPath', '')
		log('Config', config_name)
		log('Embedded config', embedded_config_name)
		log('Embedded config length', len(self.config_data))

	def get_effective_config_section(self) -> foconfig.ConfigSection:
		return self.target_config.mainSection() if self.target_config else self.fomain.mainSection()

	def prepare_resources(self) -> None:
		bake_output = self.fomain.mainSection().getStr('Baking.BakeOutput')
		self.baking_path = self.get_input(bake_output, 'Resources')
		log('Baking input', self.baking_path)
		self.load_config_data()

		self.ensure_resource_dirs()
		packs: list[tuple[str, Sequence[str], str]] = []

		for pack_name in self.get_target_resource_packs(self.args.target):
			files = self.collect_resource_files(pack_name, self.args.target)
			if pack_name == EMBEDDED_PACK_NAME:
				log('Make pack', pack_name, '=>', 'embed to executable', '(' + str(len(files)) + ')')
				self.embedded_data = self.make_embedded_pack(files, os.path.join(self.baking_path, pack_name))
			else:
				packs.append((pack_name, files, self.resources_dir))

		if self.args.target == 'Server':
			client_resources_dir = self.client_resources_dir()
			for pack_name in self.get_target_resource_packs('Client'):
				if pack_name == EMBEDDED_PACK_NAME:
					continue
				# Every client takes its native script library from the payload of its own target under PlatformBinaries
				files = self.collect_resource_files(pack_name, 'Client', native_targets=set())
				packs.append((pack_name, files, client_resources_dir))

			packs.extend(self.prepare_on_demand_resources())
			self.package_managed_client_symbols()
			self.package_native_client_symbols()

		self.package_resource_packs(packs)
		log('Embedded data length', len(self.embedded_data))

	def prepare_on_demand_resources(self) -> list[tuple[str, Sequence[str], str]]:
		"""Lay out what the server delivers itself, outside the client packs its updater offers for download."""
		on_demand = self.get_resource_usage().on_demand
		if not on_demand:
			return []

		client_packs = [pack_name for pack_name in self.get_target_resource_packs('Client') if pack_name != EMBEDDED_PACK_NAME]
		foreign_packs = sorted(set(on_demand) - set(client_packs))
		assert not foreign_packs, 'On-demand resources belong to a pack clients do not install: ' + ', '.join(foreign_packs)

		on_demand_dir = os.path.join(self.resources_dir, ON_DEMAND_RESOURCE_DIRECTORY)
		output_dir = os.path.join(self.target_output_path, on_demand_dir)
		os.makedirs(output_dir, exist_ok=True)
		shutil.copy(self.get_on_demand_file(ON_DEMAND_INDEX_NAME), os.path.join(output_dir, ON_DEMAND_INDEX_NAME))
		return [(pack_name, self.collect_on_demand_files(pack_name), on_demand_dir) for pack_name in client_packs if pack_name in on_demand]

	def patch_embedded(self, file_path: str) -> None:
		assert self.embedded_data, 'Embedded data is not prepared'
		with open(file_path, 'rb') as file:
			content = file.read()
		pos = content.find(make_embedded_marker(10000))
		assert pos != -1, 'Space for embedded data not found'
		embedded_capacity = 0
		while content[pos:pos + 5000] == make_embedded_marker(embedded_capacity + 5000)[embedded_capacity:embedded_capacity + 5000]:
			embedded_capacity += 5000
			pos += 5000
		assert embedded_capacity >= 10000, embedded_capacity
		patch_data(file_path, make_embedded_marker(embedded_capacity), self.embedded_data, embedded_capacity)

	def patch_config(self, file_path: str) -> None:
		assert self.config_data, 'Embedded config is not prepared'
		with open(file_path, 'rb') as file:
			content = file.read()
		patch_data(file_path, INTERNAL_CONFIG_MARKER, self.config_data, find_internal_config_capacity(content))

	def patch_packaged_build_name(self, file_path: str, build_name: str) -> None:
		name_bytes = build_name.encode('utf-8')
		assert len(name_bytes) + 1 <= PACKAGED_BUILD_NAME_CAPACITY, f'Packaged build name too long ({len(name_bytes)} bytes, cap {PACKAGED_BUILD_NAME_CAPACITY - 1}): {build_name}'
		patch_data(file_path, PACKAGED_BUILD_NAME_MARKER, name_bytes + b'\x00' * (PACKAGED_BUILD_NAME_CAPACITY - len(name_bytes)), PACKAGED_BUILD_NAME_CAPACITY)

	def patch_packaged_binary(self, file_path: str, build_name: str) -> None:
		if self.has_pack('NoRes'):
			return
		self.patch_embedded(file_path)
		self.patch_config(file_path)
		self.patch_packaged_build_name(file_path, build_name)

	def iter_windows_variants(self) -> list[BinaryVariant]:
		bin_roles = ['']
		if self.has_pack('Headless'):
			bin_roles.append('Headless')
		if self.has_pack('Service'):
			bin_roles.append('Service')

		profiling_variants = ['']
		if self.has_pack('TotalProfiling'):
			profiling_variants.append('TotalProfiling')
		if self.has_pack('OnDemandProfiling'):
			profiling_variants.append('OnDemandProfiling')

		return [
			BinaryVariant(bin_role, profiling_variant)
			for bin_role in bin_roles
			for profiling_variant in profiling_variants
		]

	def iter_linux_variants(self) -> list[BinaryVariant]:
		bin_roles = ['']
		if self.has_pack('Headless'):
			bin_roles.append('Headless')
		if self.has_pack('Daemon'):
			bin_roles.append('Daemon')

		profiling_variants = ['']
		if self.has_pack('TotalProfiling'):
			profiling_variants.append('TotalProfiling')
		if self.has_pack('OnDemandProfiling'):
			profiling_variants.append('OnDemandProfiling')

		return [
			BinaryVariant(bin_role, profiling_variant)
			for bin_role in bin_roles
			for profiling_variant in profiling_variants
		]

	def package_windows(self) -> None:
		if self.args.target == 'Server' and not self.has_pack('NoRes'):
			self.package_all_client_runtime_update_payloads()

		client_runtime_companions = self.build_client_runtime_companion_names('.dll') if self.args.target == 'Client' else set()

		for arch in self.iter_arches():
			# Mirror of the suffix appended to server-side payloads in
			# package_all_client_runtime_update_payloads: tagging the client output
			# name keeps PACKAGED_BUILD_NAME aligned with what the server stages
			# under PlatformBinaries/<target>/<name>.dll for this variant
			binary_output_postfix = self.args.binary_output_postfix
			client_postfix_suffix = '_' + binary_output_postfix if binary_output_postfix else ''
			for variant in self.iter_windows_variants():
				is_lib = self.has_pack('Lib')
				bin_name = self.args.devname + '_' + self.args.target + variant.role + ('Lib' if is_lib else '')
				log('Setup', arch, bin_name, variant.log_name())

				bin_out_name = bin_name + self.build_output_variant_suffix(variant) if self.args.target != 'Client' else self.args.nicename + ('_' + variant.role if variant.role else '') + self.build_output_variant_suffix(variant) + client_postfix_suffix
				bin_path = self.resolve_binary_input_dir(arch, variant, bin_name)
				bin_ext = '.dll' if is_lib else '.exe'
				log('Binary input', bin_path)

				excluded_companions = set(client_runtime_companions)

				# A client ships without PDBs, which the server package keeps in ClientSymbols; its binaries still name
				# their PDB, without the build-machine path
				if self.args.target == 'Client' and not is_lib:
					runtime_input_name = self.build_client_runtime_input_name(variant)
					runtime_out_name = bin_out_name
					runtime_dll_path = self.package_platform_binary(bin_path, runtime_input_name, runtime_out_name, '.dll', excluded_companions=excluded_companions)
					assert patch_pe_pdb_path(runtime_dll_path, os.path.basename(runtime_dll_path) + '.pdb'), 'Runtime DLL RSDS not patched (no CodeView entry or path too short): ' + runtime_dll_path

				main_binary_path = self.package_platform_binary(bin_path, bin_name, bin_out_name, bin_ext, excluded_companions)
				if self.args.target != 'Client':
					self.copy_pdb(bin_path, bin_name, bin_out_name)
				if bin_ext == '.exe':
					# Point the exe at a sibling `<name>.pdb` (renamed from the build's `<bin_name>.pdb`) instead of the
					# build-machine CodeView path
					assert patch_pe_pdb_path(main_binary_path, bin_out_name + '.pdb'), 'Host exe RSDS not patched: ' + main_binary_path

	def package_linux(self) -> None:
		if self.args.target == 'Server' and not self.has_pack('NoRes'):
			self.package_all_client_runtime_update_payloads()

		if self.pack_args.intersection({'Portable', 'AppImage'}):
			self.package_linux_portable()
			return

		all_linux_variants = self.iter_linux_variants()
		cross_variant_excluded = self.build_client_runtime_companion_names('.so') if self.args.target == 'Client' else set()

		# Mirrors the postfix tagging in package_all_client_runtime_update_payloads
		# so the Linux client's PACKAGED_BUILD_NAME matches the server-staged payload
		# for this binary_output_postfix variant
		client_postfix_suffix = '_' + self.args.binary_output_postfix if self.args.target == 'Client' and self.args.binary_output_postfix else ''

		for arch in self.iter_arches():
			for variant in all_linux_variants:
				bin_name = self.args.devname + '_' + self.args.target + variant.role
				if self.args.target == 'Client':
					bin_out_name_base = self.args.nicename + ('_' + variant.role if variant.role else '')
				else:
					bin_out_name_base = bin_name
				bin_out_name = bin_out_name_base + self.build_output_variant_suffix(variant) + client_postfix_suffix
				log('Setup', arch, bin_name, variant.log_name())
				bin_path = self.resolve_binary_input_dir(arch, variant, bin_name)
				log('Binary input', bin_path)

				excluded_companions: set[str] = set(cross_variant_excluded)

				if self.args.target == 'Client':
					runtime_input_name = self.build_client_runtime_input_name(variant)
					runtime_out_name = bin_out_name
					self.package_platform_binary(bin_path, runtime_input_name, runtime_out_name, '.so', excluded_companions=excluded_companions)

				output_file_path = self.package_platform_binary(bin_path, bin_name, bin_out_name, '', excluded_companions)

				self.record_logical_file_mode(output_file_path, 0o755)
				st = os.stat(output_file_path)
				os.chmod(output_file_path, st.st_mode | stat.S_IEXEC)

	def package_linux_portable(self) -> None:
		target = Path(self.target_output_path)
		tools_cache_arg = getattr(self.args, 'linux_portable_tools', '')
		tools_cache = Path(tools_cache_arg) if tools_cache_arg else Path(os.environ.get('XDG_CACHE_HOME', str(Path.home() / '.cache'))) / 'fonline/portable-tools'
		cross_variant_excluded = self.build_client_runtime_companion_names('.so') if self.args.target == 'Client' else set()
		client_postfix = '_' + self.args.binary_output_postfix if self.args.target == 'Client' and self.args.binary_output_postfix else ''
		tools_by_arch = {}
		self.portable_artifacts = []
		with tempfile.TemporaryDirectory(prefix=target.name + '.portable-', dir=target.parent) as work_name:
			work = Path(work_name)
			bundles = work / 'bundles'
			bundles.mkdir()
			images = work / 'images'
			images.mkdir()
			for arch in self.iter_arches():
				if arch not in tools_by_arch:
					tools_by_arch[arch] = linux_portable.resolve_tools(tools_cache, arch, appimage=self.has_pack('AppImage'))
				tools = tools_by_arch[arch]
				for index, variant in enumerate(self.iter_linux_variants()):
					stage = work / f'input-{arch}-{index}'
					shutil.copytree(target, stage)
					bin_name = self.args.devname + '_' + self.args.target + variant.role
					base_name = self.args.nicename + ('_' + variant.role if variant.role else '') if self.args.target == 'Client' else bin_name
					bin_out_name = base_name + self.build_output_variant_suffix(variant) + client_postfix
					bin_path = self.resolve_binary_input_dir(arch, variant, bin_name)
					previous_modes = self.logical_file_modes
					try:
						self.target_output_path = str(stage)
						self.logical_file_modes = {}
						if self.args.target == 'Client':
							self.package_platform_binary(bin_path, self.build_client_runtime_input_name(variant), bin_out_name, '.so',
								excluded_companions=cross_variant_excluded)
						main_path = self.package_platform_binary(bin_path, bin_name, bin_out_name, '', excluded_companions=cross_variant_excluded)
						Path(main_path).chmod(0o755)
					finally:
						self.target_output_path = str(target)
						self.logical_file_modes = previous_modes
					extra_names = list(getattr(self.args, 'linux_extra_library', []))
					extra_names.extend(linux_portable.sdl_dynamic_libraries([
						path for path in stage.iterdir() if linux_portable.is_elf(path)]))
					if (Path(bin_path) / MANAGED_RUNTIME_DIRECTORY).is_dir():
						extra_names.extend(['libssl.so.3', 'libcrypto.so.3'])
					extra_libraries = []
					if extra_names:
						info = linux_portable.inspect_elf(Path(main_path))
						extra_libraries = [linux_portable.find_system_library(name, bits=info.bits, machine=info.machine) for name in dict.fromkeys(extra_names)]
					variant_name = bin_out_name + ('-' + variant.profiling if variant.profiling else '') + '-' + arch
					destination = bundles / (variant_name + '.AppDir')
					identity = {
						'name': self.args.nicename, 'version': self.resolve_game_version(),
						'target': self.args.target, 'role': variant.role, 'profiling': variant.profiling,
						'architecture': arch, 'postfix': self.args.binary_output_postfix,
						'preserve_cwd': '1' if self.has_pack('NoRes') else '0',
						'ca_setting': getattr(self.args, 'linux_ca_setting', ''),
						'packaged_name': bin_out_name,
						'build_hash': getattr(self.args, 'buildhash', ''),
					}
					linux_portable.prepare_portable(stage, destination, bin_out_name, appimage=self.has_pack('AppImage'),
						tools=tools, extra_libraries=extra_libraries, identity=identity,
						ca_bundle=getattr(self.args, 'linux_ca_bundle', None))
					if self.has_pack('AppImage'):
						linux_portable.make_appimage(destination, images / (target.name + '-' + variant_name + '.AppImage'),
							tools=tools, architecture=arch)
					shutil.rmtree(stage)
			shutil.rmtree(target)
			bundles.rename(target)
			for image in images.iterdir():
				final_path = Path(self.output_path) / image.name
				image.replace(final_path)
				self.portable_artifacts.append(str(final_path))
		self.logical_file_modes = {}
		for path in target.rglob('*'):
			if path.is_file():
				self.record_logical_file_mode(path, 0o755 if path.name == 'AppRun' or path.stat().st_mode & 0o111 else 0o644)

	def package_web(self) -> None:
		assert self.args.arch == 'wasm'
		assert not self.has_pack('NoRes'), 'Web package requires resources'

		bin_name = self.args.devname + '_' + self.args.target
		bin_out_name = bin_name
		log('Setup', bin_name)
		bin_entry = self.args.target + '-' + self.args.platform + '-' + self.args.arch + ('-Debug' if self.has_pack('Debug') else '')
		bin_path = self.get_input(os.path.join('Binaries', bin_entry), bin_name)
		log('Binary input', bin_path)

		shutil.copy(os.path.join(bin_path, bin_name + '.js'), os.path.join(self.target_output_path, bin_out_name + '.js'))
		wasm_output_path = os.path.join(self.target_output_path, bin_out_name + '.wasm')
		shutil.copy(os.path.join(bin_path, bin_name + '.wasm'), wasm_output_path)

		self.patch_embedded(wasm_output_path)
		self.patch_config(wasm_output_path)
		self.patch_packaged_build_name(wasm_output_path, bin_out_name)

		web_loading_image = self.fomain.mainSection().getStr('Web.LoadingImage', '')
		web_background_color = self.fomain.mainSection().getStr('Web.BackgroundColor', 'rgb(0, 0, 0)')
		if not web_background_color:
			web_background_color = 'rgb(0, 0, 0)'
		web_loading_image_out = ''
		web_loading_image_style = 'display:none;'
		if web_loading_image:
			web_loading_image_path = (Path(self.args.maincfg).resolve().parent / web_loading_image).resolve()
			assert web_loading_image_path.is_file(), f'Web loading image not found: {web_loading_image_path}'
			web_loading_image_out = 'web-loading-image' + web_loading_image_path.suffix.lower()
			web_loading_image_style = ''
			shutil.copy(web_loading_image_path, os.path.join(self.target_output_path, web_loading_image_out))

		index_path = os.path.join(self.target_output_path, 'index.html')
		shutil.copy(os.path.join(self.build_tools_path, 'web', 'default-index.html'), index_path)

		if self.has_pack('WebServer'):
			shutil.copy(os.path.join(self.build_tools_path, 'web', 'simple-web-server.py'), os.path.join(self.target_output_path, 'web-server.py'))

		emsdk_root = buildtools.resolve_env().get('FO_EMSDK', '')
		assert emsdk_root, 'Workspace EMSDK is not prepared'
		file_packager_path = os.path.join(emsdk_root, 'upstream', 'emscripten', 'tools', 'file_packager.py')
		assert os.path.isfile(file_packager_path), 'No emscripten tools/file_packager.py found'

		preload_roots = [
			(Path(self.target_output_path) / self.resources_dir, self.resources_dir),
		]
		preload_files = [
			(file_path, '/' + virtual_root + '/' + file_path.relative_to(root).as_posix())
			for root, virtual_root in preload_roots
			for file_path in root.rglob('*') if file_path.is_file()
		]
		package_web_resources(Path(self.target_output_path), Path(file_packager_path), preload_files)

		shutil.rmtree(os.path.join(self.target_output_path, self.resources_dir), True)

		patch_file(index_path, '$TITLE$', self.args.nicename)
		patch_file(index_path, '$LOADING$', self.args.nicename)
		patch_file(index_path, '$BACKGROUND_COLOR$', web_background_color)
		patch_file(index_path, '$LOADING_IMAGE$', web_loading_image_out if web_loading_image_out else 'data:,')
		patch_file(index_path, '$LOADING_IMAGE_STYLE$', web_loading_image_style)
		patch_file(index_path, '$RESOURCESJS$', 'Resources.js')
		patch_file(index_path, '$MAINJS$', bin_out_name + '.js')

	def resolve_config_relative_path(self, config_path: str) -> str:
		if os.path.isabs(config_path):
			return config_path
		return os.path.normpath(os.path.join(os.path.dirname(os.path.realpath(self.args.maincfg)), config_path))

	def resolve_optional_config_relative_path(self, config_path: str) -> str:
		return self.resolve_config_relative_path(config_path) if config_path else ''

	def build_android_java_package_path(self, package_name: str) -> str:
		return os.path.join(*package_name.split('.'))

	def patch_android_activity(self, package_name: str) -> None:
		template_activity_path = os.path.join(self.target_output_path, 'app', 'src', 'main', 'java-template', ANDROID_ACTIVITY_CLASS + '.java')
		assert os.path.isfile(template_activity_path), 'Android activity template not found: ' + template_activity_path

		output_java_dir = os.path.join(self.target_output_path, 'app', 'src', 'main', 'java', self.build_android_java_package_path(package_name))
		os.makedirs(output_java_dir, exist_ok=True)

		activity_path = os.path.join(output_java_dir, ANDROID_ACTIVITY_CLASS + '.java')
		shutil.copy(template_activity_path, activity_path)
		patch_file(activity_path, '$PACKAGE$', package_name)
		patch_file(activity_path, '$RESOURCE_DIRECTORY$', json.dumps(self.resources_dir.replace('\\', '/')))

		shutil.rmtree(os.path.join(self.target_output_path, 'app', 'src', 'main', 'java-template'), True)
		log('Android activity', activity_path)

	def copy_android_java_sources(self, android_config: foconfig.ConfigSection, package_name: str) -> None:
		output_java_dir = os.path.join(self.target_output_path, 'app', 'src', 'main', 'java', self.build_android_java_package_path(package_name))
		os.makedirs(output_java_dir, exist_ok=True)

		for key, value in sorted(android_config.content.items()):
			if not key.startswith(ANDROID_JAVA_SOURCE_CONFIG_PREFIX):
				continue

			name = key[len(ANDROID_JAVA_SOURCE_CONFIG_PREFIX):].strip()
			assert name, 'Android.JavaSource.* key must include a source name'
			if not value:
				continue

			source_path = self.resolve_config_relative_path(value)
			assert os.path.isfile(source_path), 'Android Java source file not found: ' + source_path
			source_name = os.path.basename(source_path)
			assert source_name.endswith('.java'), 'Android.JavaSource.' + name + ' must point to a .java file: ' + source_path
			assert source_name != ANDROID_ACTIVITY_CLASS + '.java', 'Android.JavaSource.* must not override ' + ANDROID_ACTIVITY_CLASS + '.java'

			output_path = os.path.join(output_java_dir, source_name)
			shutil.copy(source_path, output_path)
			patch_file(output_path, '$PACKAGE$', package_name)
			patch_file(output_path, '$CONFIG$', self.args.config)
			log('Android Java source', source_path, '=>', output_path)

	def try_read_android_icon_png(self, icon_path: str) -> bytes | None:
		with open(icon_path, 'rb') as file:
			icon_data = file.read()

		return icon_data if is_png_data(icon_data) else None

	def patch_android_icon(self) -> None:
		configured_icon = self.get_effective_config_section().getStr('Android.Icon', '')
		if not configured_icon:
			return

		icon_path = self.resolve_config_relative_path(configured_icon)
		assert os.path.isfile(icon_path), 'Android icon file not found: ' + icon_path

		icon_png_data = self.try_read_android_icon_png(icon_path)
		assert icon_png_data, 'Android.Icon must point to a PNG file: ' + icon_path

		res_dir = os.path.join(self.target_output_path, 'app', 'src', 'main', 'res')

		for density_dir in ANDROID_ICON_DENSITY_DIRS:
			icon_output_dir = os.path.join(res_dir, density_dir)
			os.makedirs(icon_output_dir, exist_ok=True)
			with open(os.path.join(icon_output_dir, 'ic_launcher.png'), 'wb') as file:
				file.write(icon_png_data)

		log('Android icon', icon_path)

	def package_android(self) -> None:
		assert not self.has_pack('NoRes'), 'Android package requires resources'

		bin_name = self.args.devname + '_' + self.args.target
		log('Setup', bin_name)

		# Copy android-project template to output
		android_template = os.path.join(self.build_tools_path, 'android-project')
		shutil.copytree(android_template, self.target_output_path, dirs_exist_ok=True)

		# Copy native libraries for each ABI
		for arch in self.iter_arches():
			android_abi = resolve_android_abi(arch)
			variant = BinaryVariant()
			bin_path = self.resolve_binary_input_dir(arch, variant, bin_name)
			log('Binary input', arch, bin_path)

			jni_libs_dir = os.path.join(self.target_output_path, 'app', 'libs', android_abi)
			os.makedirs(jni_libs_dir, exist_ok=True)

			# CMake outputs libLF_Client.so, rename to libmain.so for SDLActivity
			src_so = os.path.join(bin_path, 'lib' + bin_name + '.so')
			dst_so = os.path.join(jni_libs_dir, 'libmain.so')
			shutil.copy(src_so, dst_so)
			strip_elf_symbols(dst_so)
			log('Native library', src_so, '=>', dst_so)

			# Patch the binary (embedded data, config, packaged mark)
			self.patch_packaged_binary(dst_so, bin_name)

		# Move baked resources into assets directory
		assets_dir = os.path.join(self.target_output_path, 'app', 'src', 'main', 'assets')
		os.makedirs(assets_dir, exist_ok=True)
		client_res_source = os.path.join(self.target_output_path, self.resources_dir)
		if os.path.isdir(client_res_source):
			assets_res_dir = os.path.join(assets_dir, self.resources_dir)
			shutil.move(client_res_source, assets_res_dir)
			log('Resources moved to', assets_res_dir)

		# Read Android config from the baked target config so SubConfig overrides affect APK metadata
		android_config = self.get_effective_config_section()
		package_name = android_config.getStr('Android.PackageName', 'com.fonline.app')
		version_code = android_config.getStr('Android.VersionCode', '1')
		version_name = self.args.buildhash[:8] if self.args.buildhash else '1.0'
		min_sdk = android_config.getStr('Android.MinSdk', '23')
		target_sdk = android_config.getStr('Android.TargetSdk', '35')
		compile_sdk = android_config.getStr('Android.CompileSdk', '35')
		screen_orientation = android_config.getStr('Android.ScreenOrientation', 'landscape')
		release_store_file = self.resolve_optional_config_relative_path(android_config.getStr('Android.Keystore', ''))
		release_store_password = android_config.getStr('Android.KeystorePassword', '')
		release_key_alias = android_config.getStr('Android.KeyAlias', '')
		release_key_password = android_config.getStr('Android.KeyPassword', '')
		android_env = buildtools.resolve_env()
		android_home = android_env.get('FO_ANDROID_HOME', '') or android_env.get('FO_ANDROID_SDK_ROOT', '')
		android_ndk_root = android_env.get('FO_ANDROID_NDK_ROOT', '')
		android_ndk_version = read_android_ndk_revision(android_ndk_root)

		has_release_signing = any((release_store_file, release_store_password, release_key_alias, release_key_password))
		if has_release_signing:
			assert all((release_store_file, release_store_password, release_key_alias, release_key_password)), 'Android release signing requires Android.Keystore, Android.KeystorePassword, Android.KeyAlias, and Android.KeyPassword'
			assert os.path.isfile(release_store_file), 'Android keystore file not found: ' + release_store_file
			release_store_file = Path(release_store_file).as_posix()

		abi_filters = ', '.join("'" + resolve_android_abi(arch) + "'" for arch in self.iter_arches())

		# Patch template placeholders in build.gradle
		app_build_gradle = os.path.join(self.target_output_path, 'app', 'build.gradle')
		patch_file(app_build_gradle, '$PACKAGE$', package_name)
		patch_file(app_build_gradle, '$COMPILE_SDK$', compile_sdk)
		patch_file(app_build_gradle, '$MIN_SDK$', min_sdk)
		patch_file(app_build_gradle, '$TARGET_SDK$', target_sdk)
		patch_file(app_build_gradle, '$VERSION_CODE$', version_code)
		patch_file(app_build_gradle, '$VERSION_NAME$', version_name)
		patch_file(app_build_gradle, '$ABI_FILTERS$', abi_filters)
		patch_file(app_build_gradle, '$RELEASE_STORE_FILE$', escape_groovy_string(release_store_file))
		patch_file(app_build_gradle, '$RELEASE_KEY_ALIAS$', escape_groovy_string(release_key_alias))
		patch_file(app_build_gradle, '$NDK_VERSION$', escape_groovy_string(android_ndk_version))
		patch_file(app_build_gradle, '$NDK_PATH$', escape_groovy_string(Path(android_ndk_root).as_posix() if android_ndk_root else ''))
		patch_file(app_build_gradle, '$ANDROID_GRADLE_DEPENDENCIES$', build_android_gradle_dependencies(android_config))
		patch_file(os.path.join(self.target_output_path, 'build.gradle'), '$ANDROID_GRADLE_MAVEN_REPOSITORIES$', build_android_gradle_maven_repositories(android_config))
		patch_file(os.path.join(self.target_output_path, 'app', 'proguard-rules.pro'), '$PACKAGE$', package_name)
		self.patch_android_activity(package_name)
		self.copy_android_java_sources(android_config, package_name)

		# Patch AndroidManifest.xml
		manifest_path = os.path.join(self.target_output_path, 'app', 'src', 'main', 'AndroidManifest.xml')
		patch_file(manifest_path, '$VERSION_CODE$', version_code)
		patch_file(manifest_path, '$VERSION_NAME$', version_name)
		patch_file(manifest_path, '$APP_NAME$', self.args.nicename)
		patch_file(manifest_path, '$SCREEN_ORIENTATION$', screen_orientation)
		patch_file(manifest_path, '$ANDROID_MANIFEST_META_DATA$', build_android_manifest_meta_data(android_config))

		# Patch strings.xml
		strings_path = os.path.join(self.target_output_path, 'app', 'src', 'main', 'res', 'values', 'strings.xml')
		patch_file(strings_path, '$APP_NAME$', self.args.nicename)
		self.patch_android_icon()

		if android_home:
			local_properties_path = os.path.join(self.target_output_path, 'local.properties')
			with open(local_properties_path, 'w', encoding='utf-8', newline='\n') as file:
				file.write('sdk.dir=' + Path(android_home).as_posix() + '\n')
			log('Android local.properties', local_properties_path)

		# Build APK if requested
		if self.has_pack('Apk'):
			log('Building APK...')
			gradlew_name = 'gradlew.bat' if os.name == 'nt' else 'gradlew'
			gradlew = os.path.join(self.target_output_path, gradlew_name)
			if os.name != 'nt':
				st = os.stat(gradlew)
				os.chmod(gradlew, st.st_mode | stat.S_IEXEC)

			gradle_env = os.environ.copy()
			if android_home:
				gradle_env['ANDROID_HOME'] = android_home
				gradle_env['ANDROID_SDK_ROOT'] = android_home
			if release_store_password:
				gradle_env[ANDROID_RELEASE_STORE_PASSWORD_ENV] = release_store_password
			if release_key_password:
				gradle_env[ANDROID_RELEASE_KEY_PASSWORD_ENV] = release_key_password

			gradle_user_home = os.path.join(
				os.path.dirname(self.output_path),
				'.gradle-user-home',
				os.path.basename(self.target_output_path),
			)
			os.makedirs(gradle_user_home, exist_ok=True)
			gradle_env['GRADLE_USER_HOME'] = gradle_user_home
			log('Android Gradle user home', gradle_user_home)

			build_task = 'assembleDebug' if self.has_pack('Debug') else 'assembleRelease'
			result = subprocess.call([gradlew, '--no-daemon', build_task], cwd=self.target_output_path, env=gradle_env)
			assert result == 0, 'Gradle build failed'

			build_type = 'debug' if self.has_pack('Debug') else 'release'
			apk_pattern = os.path.join(self.target_output_path, 'app', 'build', 'outputs', 'apk', build_type, '*.apk')
			apk_files = sorted(glob.glob(apk_pattern))
			assert apk_files, 'No APK file found after Gradle build'

			preferred_apk_files = [apk_file for apk_file in apk_files if not apk_file.endswith('-unsigned.apk')]
			selected_apk_file = preferred_apk_files[0] if preferred_apk_files else apk_files[0]
			assert self.has_pack('Debug') or not selected_apk_file.endswith('-unsigned.apk'), 'Release APK is unsigned'

			apk_output = os.path.join(self.output_path, os.path.basename(self.target_output_path) + '.apk')
			shutil.copy(selected_apk_file, apk_output)
			log('APK output', apk_output)

	def package_macos(self) -> None:
		assert False, 'macOS packaging is not supported in this repository state'

	def package_ios(self) -> None:
		assert False, 'iOS packaging is not supported in this repository state'

	def sign_windows_binaries(self) -> None:
		# Optional release-time code signing of the staged Windows PE artifacts: launcher exes, runtime DLLs, and
		# the client-runtime update payloads (the downloaded-and-executed DLL is what makes signing matter for
		# antivirus reputation — see the H1 finding in the project's client-AV audit). Runs before any
		# archiving/installer step so every downstream artifact (Zip/Wix/Raw) carries the signature, and after
		# all binary patching so the signature covers the final bytes. Tool-agnostic by design:
		# Packaging.CodeSigningHook is an owner-provided executable script called once per PE as `<hook> <abs-path>`;
		# the script owns the tool (osslsigncode / signtool / Azure Trusted Signing / SSL.com eSigner), the
		# certificate, the timestamp URL and any secrets (kept out of the repo and the main config). Empty hook =
		# unsigned (today's behavior). A signing failure is fatal so a release that asked to be signed never ships
		# unsigned
		if self.args.platform != 'Windows':
			return

		hook = self.code_signing_hook()
		if not hook:
			log('Code signing: skipped (Packaging.CodeSigningHook not set)')
			return

		binaries = sorted({
			str(path)
			for pattern in ('*.exe', '*.dll')
			for path in Path(self.target_output_path).rglob(pattern)
		})
		if not binaries:
			log('Code signing: no .exe/.dll found under', self.target_output_path)
			return

		log('Code signing', len(binaries), 'Windows binaries via', hook)
		for binary in binaries:
			result = subprocess.call([hook, binary])
			assert result == 0, 'Packaging.CodeSigningHook failed (exit ' + str(result) + ') for: ' + binary
		log('Code signing: done')

	def code_signing_hook(self) -> str | None:
		hook = self.resolve_optional_config_relative_path(self.fomain.mainSection().getStr('Packaging.CodeSigningHook', ''))
		if not hook:
			return None

		assert os.path.isfile(hook), 'Packaging.CodeSigningHook script not found: ' + hook
		return hook

	def sign_binary(self, binary: str) -> None:
		# A Windows client library rides inside a resource pack, where the signing of the staged package tree cannot reach it
		hook = self.code_signing_hook()
		if not hook:
			return

		log('Code signing', binary, 'via', hook)
		result = subprocess.call([hook, binary])
		assert result == 0, 'Packaging.CodeSigningHook failed (exit ' + str(result) + ') for: ' + binary

	def finalize_output(self) -> None:
		if not self.pack_args.intersection({'Portable', 'AppImage'}):
			self.finalize_output_unchecked()
			return
		# Root merges and the shared SingleZip can precede another failing artifact or metadata write.
		# Preserve the affected shared paths until the entire invocation has finalized successfully
		output = Path(self.output_path)
		names = {PACKAGE_MODE_MANIFEST}
		if self.has_pack('SingleZip'):
			names.add(output.name + '.zip')
		if self.has_pack('Root'):
			names.update(path.name for path in Path(self.target_output_path).iterdir())
		with tempfile.TemporaryDirectory(prefix='portable-rollback-', dir=output) as work:
			backup = Path(work)
			for name in names:
				path = output / name
				if path.is_dir() and not path.is_symlink():
					shutil.copytree(path, backup / name, symlinks=True)
				elif path.exists() or path.is_symlink():
					shutil.copy2(path, backup / name, follow_symlinks=False)
			try:
				self.finalize_output_unchecked()
			except Exception:
				for name in names:
					path = output / name
					if path.is_dir() and not path.is_symlink():
						shutil.rmtree(path)
					else:
						path.unlink(missing_ok=True)
					previous = backup / name
					if previous.exists() or previous.is_symlink():
						previous.replace(path)
				raise

	def finalize_output_unchecked(self) -> None:
		logical_file_modes = getattr(self, 'logical_file_modes', {})
		self.sign_windows_binaries()

		if self.has_pack('Zip'):
			log('Create zipped archive')
			if self.pack_args.intersection({'Portable', 'AppImage'}):
				self.portable_artifacts.append(self.target_output_path + '.zip')
			make_zip(self.target_output_path + '.zip', self.target_output_path, self.bundle_compress_level, mode_overrides=logical_file_modes)

		if self.has_pack('SingleZip'):
			log('Add to single zip archive')
			single_zip_path = os.path.join(self.output_path, os.path.basename(self.output_path) + '.zip')
			if self.pack_args.intersection({'Portable', 'AppImage'}):
				with tempfile.TemporaryDirectory(prefix='portable-singlezip-', dir=self.output_path) as work:
					temporary_zip = Path(work) / 'package.zip'
					if Path(single_zip_path).is_file():
						shutil.copy2(single_zip_path, temporary_zip)
					make_zip(temporary_zip, self.target_output_path, self.bundle_compress_level, 'a', logical_file_modes)
					temporary_zip.replace(single_zip_path)
			else:
				make_zip(single_zip_path, self.target_output_path, self.bundle_compress_level, 'a', logical_file_modes)

		if self.has_pack('Tar'):
			log('Create tar archive')
			if self.pack_args.intersection({'Portable', 'AppImage'}):
				self.portable_artifacts.append(self.target_output_path + '.tar')
			make_tar(self.target_output_path + '.tar', self.target_output_path, 'w', logical_file_modes)

		if self.has_pack('TarGz'):
			log('Create tar.gz archive')
			if self.pack_args.intersection({'Portable', 'AppImage'}):
				self.portable_artifacts.append(self.target_output_path + '.tar.gz')
			make_tar(self.target_output_path + '.tar.gz', self.target_output_path, 'w:gz', logical_file_modes)

		if self.has_pack('Root'):
			shutil.copytree(self.target_output_path, self.output_path, dirs_exist_ok=True)

		if self.has_pack('Wix'):
			self.make_wix_installer()

		if not self.has_pack('Raw'):
			shutil.rmtree(self.target_output_path, True)

		self.persist_logical_file_modes()

	def resolve_game_version(self) -> str:
		# Resolve Common.GameVersion to a concrete value. The main config commonly points it at a file
		# (e.g. `Common.GameVersion = $FILE{VERSION}`); foconfig keeps directives verbatim, so resolve the
		# `$FILE{...}` indirection here relative to the main config directory
		raw = self.fomain.mainSection().getStr('Common.GameVersion', '0.0.0').strip()
		file_match = re.match(r'^\$FILE\{(.+)\}$', raw)
		if file_match:
			version_path = self.resolve_config_relative_path(file_match.group(1).strip())
			assert os.path.isfile(version_path), 'Common.GameVersion $FILE not found: ' + version_path
			with open(version_path, 'r', encoding='utf-8-sig') as version_file:
				raw = version_file.read().strip()
		return raw

	def ensure_msi_toolset(self) -> str:
		# The MSI is required when the Wix pack is requested, so verify the toolset up front and fail with a
		# clear message instead of a cryptic subprocess error. The host OS decides the toolset: WiX
		# (candle/light) on Windows, GNOME wixl elsewhere — matching msicreator/createmsi.py. On
		# Debian/Ubuntu wixl ships in its own "wixl" apt package (the "msitools" package carries only
		# msiinfo/msibuild/msidiff/msiextract and does NOT include wixl)
		if os.name == 'nt':
			candidate_roots: list[Path] = []
			configured_root = os.environ.get('FO_WIX_ROOT', '')
			if configured_root:
				candidate_roots.append(Path(configured_root))
			for input_path in self.args.input:
				candidate = Path(input_path).resolve().parent / 'wix3'
				if candidate not in candidate_roots:
					candidate_roots.append(candidate)

			for candidate_root in candidate_roots:
				if all((candidate_root / (tool + '.exe')).is_file() for tool in ('candle', 'light')):
					return str(candidate_root)

			missing = [tool for tool in ('candle', 'light') if shutil.which(tool) is None]
			assert not missing, 'Wix pack requires the WiX Toolset (' + ', '.join(missing) + ' not found); run buildtools.py prepare-workspace wix'
			return ''
		else:
			wixl = shutil.which('wixl')
			assert wixl is not None, 'Wix pack requires the "wixl" toolset on PATH (install the "wixl" package, e.g. apt-get install wixl)'
			version_output = subprocess.check_output([wixl, '--version'], text=True).strip()
			version_match = re.search(r'(\d+)\.(\d+)(?:\.(\d+))?', version_output)
			assert version_match is not None, 'Unable to determine wixl version from: ' + version_output
			version = tuple(int(part or '0') for part in version_match.groups())
			assert version >= (0, 102, 0), 'Wix pack directory UI requires wixl 0.102 or newer (found %s)' % version_output
			return ''

	def make_wix_installer(self) -> None:
		# Build a Windows MSI from the just-staged client payload (self.target_output_path) and register
		# the deep-link URI scheme so site login works without the client editing the registry at
		# runtime (installer-time registration is the AV-friendly path; the runtime self-register in
		# SourceExt/DeepLink.cpp stays as the fallback for the portable/zip/Steam builds). The MSI is a
		# required artifact: a missing toolset or a generator/build error fails the package. All
		# game-specific values come from the project config, so the engine packager stays game-agnostic
		assert self.args.platform == 'Windows' and self.args.target == 'Client', 'Wix pack is only valid for the Windows Client target'

		wix_root = self.ensure_msi_toolset()

		scheme = self.fomain.mainSection().getStr('Auth.UriScheme', '').strip()
		assert scheme, 'Wix pack requires Auth.UriScheme to register the deep-link URI scheme'

		game_name = self.fomain.mainSection().getStr('Common.GameName', self.args.nicename).strip() or self.args.nicename

		upgrade_code = self.fomain.mainSection().getStr('Packaging.MsiUpgradeCode', '').strip()
		assert re.match(r'^[0-9A-Fa-f]{8}-([0-9A-Fa-f]{4}-){3}[0-9A-Fa-f]{12}$', upgrade_code), 'Wix pack requires Packaging.MsiUpgradeCode to be a stable GUID (xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx)'
		upgrade_code = upgrade_code.upper()

		version = self.resolve_game_version()
		assert re.match(r'^\d+(\.\d+){1,3}$', version), 'Wix pack requires a numeric Common.GameVersion (x.y.z[.w]), got: ' + version

		icon_path = self.resolve_optional_config_relative_path(self.fomain.mainSection().getStr('Packaging.AppIcon', ''))
		if icon_path:
			assert os.path.isfile(icon_path), 'Packaging.AppIcon file not found: ' + icon_path

		arches = self.iter_arches()
		assert len(arches) == 1, 'Wix pack requires exactly one Windows architecture per package entry'
		input_arch = buildtools.resolve_windows_binary_arch(arches[0])
		msi_arch = 32 if input_arch == 'win32' else 64
		binary_output_postfix = self.args.binary_output_postfix
		name_base = self.args.nicename + ('_' + binary_output_postfix if binary_output_postfix else '')

		exe_name = name_base + '.exe'
		command_value = '"[INSTALLDIR]%s" --DeepLinkUri "%%1"' % exe_name
		registry_entries = [
			{'root': 'HKCU', 'key': 'Software\\Classes\\%s' % scheme, 'action': 'createAndRemoveOnUninstall',
			 'name': '', 'type': 'string', 'value': 'URL:%s Protocol' % scheme, 'key_path': 'yes'},
			{'root': 'HKCU', 'key': 'Software\\Classes\\%s' % scheme, 'action': 'createAndRemoveOnUninstall',
			 'name': 'URL Protocol', 'type': 'string', 'value': '', 'key_path': 'no'},
			{'root': 'HKCU', 'key': 'Software\\Classes\\%s\\shell\\open\\command' % scheme, 'action': 'createAndRemoveOnUninstall',
			 'name': '', 'type': 'string', 'value': command_value, 'key_path': 'no'},
		]
		install_location_registry = {
			'root': 'HKCU',
			'key': 'Software\\' + self.args.nicename,
			'name': 'InstallLocation',
			'win64': 'yes' if msi_arch == 64 else 'no',
		}
		registry_entries.append({
			'root': install_location_registry['root'],
			'key': install_location_registry['key'],
			'action': 'createAndRemoveOnUninstall',
			'name': install_location_registry['name'],
			'type': 'string',
			'value': '[INSTALLDIR]',
			'key_path': 'no',
		})

		staged_dir = os.path.basename(self.target_output_path)
		work_dir = os.path.dirname(self.target_output_path)
		config: dict[str, object] = {
			'product_name': game_name,
			'manufacturer': game_name,
			'name': game_name,
			'name_base': name_base,
			'version': version,
			'comments': game_name + ' game client',
			# Named after the project rather than the game: the client resolves its writable root by the
			# project name, so a default install is that same directory instead of a neighbour of it
			'installdir': self.args.nicename,
			'license_file': '',
			'upgrade_guid': upgrade_code,
			'major_upgrade': {'AllowSameVersionUpgrades': 'yes', 'DowngradeErrorMessage': 'A newer version is already installed.'},
			'arch': msi_arch,
			'registry_entries': registry_entries,
			'install_location_registry': install_location_registry,
			'startmenu_shortcut': exe_name,
			'desktop_shortcut': exe_name,
			'parts': [{'id': 'MainProgram', 'title': game_name, 'description': 'Game client', 'staged_dir': staged_dir}],
		}
		if icon_path:
			config['addremove_icon'] = icon_path

		config_path = os.path.join(work_dir, name_base + '.wix.json')
		with open(config_path, 'w', encoding='utf-8') as config_file:
			json.dump(config, config_file)

		# Drop the installed-build marker into the staged payload so the MSI-installed client uses
		# the per-user writable data dir (cache/logs/self-update overlay) instead of the read-only
		# install dir. Added only for the MSI and removed afterwards, so the sibling Raw/Zip
		# portable artifacts (already finalized earlier in finalize_output) stay portable
		marker_path = os.path.join(self.target_output_path, 'INSTALLED')
		try:
			with open(marker_path, 'w', encoding='utf-8') as marker_file:
				marker_file.write('installed\n')

			createmsi = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'msicreator', 'createmsi.py')
			log('Wix: building MSI installer', config_path)
			# createmsi.py requires a bare json filename (no path segment) and resolves it plus the staged
			# payload relative to its working directory, so invoke it with the basename and cwd=work_dir
			command = [sys.executable, createmsi]
			if wix_root:
				command.extend(['--wix-dir', wix_root])
			command.append(os.path.basename(config_path))
			subprocess.run(command, cwd=work_dir, check=True)
			log('Wix: MSI built (registers %s:// URI scheme, Start Menu + Desktop shortcuts, installs writable-data marker)' % scheme)
		finally:
			if os.path.exists(marker_path):
				os.remove(marker_path)

	def run(self) -> None:
		log(f'Make {self.args.target} ({self.args.config}) for {self.args.platform}')
		if self.pack_args.intersection({'Portable', 'AppImage'}) and sys.platform != 'linux':
			raise RuntimeError('Portable/AppImage packaging runs in the matching Linux build/runtime environment')
		self.prepare_output()
		try:
			if not self.has_pack('NoRes'):
				self.prepare_resources()
				if self.args.target in ('Client', 'Server'):
					self.package_target_managed_runtime_resources(self.args.target)

			self.select_platform_packager()()

			self.finalize_output()
			log('Complete!')
		except Exception:
			self.cleanup_output()
			raise


def package_resource_pack_batch(packager: Packager, packs: Sequence[tuple[str, Sequence[str], str]]) -> tuple[dict[str, str], bool]:
	for pack_name, files, base_res_name in packs:
		packager.package_resource_pack(pack_name, files, base_res_name)
	return packager.resource_archive_paths, getattr(packager, 'resource_archive_cache_unavailable', False)


def main() -> None:
	if len(sys.argv) > 1 and sys.argv[1] == 'include':
		args = parse_include_args(sys.argv[2:])
		fomain = foconfig.ConfigParser()
		fomain.loadFromFile(args.maincfg)
		bundle_compress_level = fomain.mainSection().getInt('Baking.BundleCompressLevel')
		include_package_files(args.input, args.source, args.output, args.target, args.singlezip, bundle_compress_level)
		return

	args = parse_args()
	fomain = foconfig.ConfigParser()
	fomain.loadFromFile(args.maincfg)
	Packager(args, fomain).run()


if __name__ == '__main__':
	main()
