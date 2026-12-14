"""Native script libraries of a package target built from the project of another bake host.

A bake builds the native script libraries of its own target only. Every other package target builds the generated
project of that bake with its own toolchain (`buildtools.py native-scripts-build`), and `native-scripts-install`
adds the libraries to the baked output and its resource usage manifest, so packaging selects them as baked ones.
"""

from __future__ import annotations

import json
import os
import re
import shutil
from pathlib import Path, PurePosixPath
from typing import Any, NamedTuple

import resource_usage

# Mirror MakeNativeScriptResourceDir(), MakeClientSymbolsResourcePath() and the generated project of
# Source/Tools/NativeScriptBaker.cpp
NATIVE_SCRIPTS_DIRECTORY = 'NativeScripts'
ROLE_DIRECTORY_PREFIX = 'NativeScripts-'
CLIENT_SYMBOLS_DIRECTORY = 'ClientSymbols-server'
RUNTIME_ROLES = ('Server', 'Client', 'Mapper')
# A Baker library serves only a baker that takes staged libraries; no package carries it
BAKER_ROLE = 'Baker'
PROJECT_FILE_NAME = 'CMakeLists.txt'
# What the baker generates for each role; the project names the modules themselves in the checkout of the sources
INPUTS_FILE_NAME = 'NativeScriptInputs.txt'
ROLE_FILE_NAMES = ('NativeApi.cppm', 'NativeScriptEntry.cpp', INPUTS_FILE_NAME)
# A staged library carries the inputs key of its sources, by which a baker takes it instead of building
INPUTS_SUFFIX = '.inputs'
BUILD_OUTPUT_DIRECTORY = 'Output'
LIBRARY_EXTENSIONS = ('.dll', '.so', '.dylib')
USAGE_REASON = 'Required output of NativeScript'

_LIBRARY_TARGET_RE = re.compile(r'^add_library\(NativeScripts_(\w+) ', re.MULTILINE)
_OUTPUT_NAME_RE = re.compile(r'OUTPUT_NAME "(.+)\.(\w+)\.\$\{FO_NATIVE_SCRIPT_TARGET\}"')


class NativeScriptProject(NamedTuple):
	pack: str
	roles: tuple[str, ...]
	has_baker: bool = False


class NativeScriptLibraryFile(NamedTuple):
	resource_path: str
	source: Path


def read_project(project_dir: Path) -> NativeScriptProject:
	"""The pack, the runtime roles and whether a generated native script project builds a Baker library."""
	project_file = project_dir / PROJECT_FILE_NAME
	if not project_file.is_file():
		raise SystemExit(f'Native script project not found: {project_file}')

	text = project_file.read_text(encoding='utf-8')
	targets = _LIBRARY_TARGET_RE.findall(text)
	roles = tuple(role for role in RUNTIME_ROLES if role in targets)
	has_baker = BAKER_ROLE in targets
	packs = {match.group(1) for match in _OUTPUT_NAME_RE.finditer(text)}

	if len(packs) > 1:
		raise SystemExit(f'Native script project names more than one pack: {", ".join(sorted(packs))}')
	if (roles or has_baker) and not packs:
		raise SystemExit(f'Native script project names no library pack: {project_file}')

	return NativeScriptProject(next(iter(packs), ''), roles, has_baker)


def export_project(project_dir: Path, output_dir: Path) -> None:
	"""Copy the generated sources of a project without the build tree the bake left in it."""
	read_project(project_dir)
	files = [project_dir / PROJECT_FILE_NAME, *sorted(path for name in ROLE_FILE_NAMES for path in project_dir.glob(f'*/{name}'))]

	for source in files:
		destination = output_dir / source.relative_to(project_dir)
		destination.parent.mkdir(parents=True, exist_ok=True)
		shutil.copy2(source, destination)

	print(f'Native script project exported to {output_dir}', flush=True)


def library_extension(target: str) -> str:
	if target.startswith('Windows-'):
		return '.dll'
	if target.startswith('macOS-'):
		return '.dylib'
	return '.so'


def collect_built_libraries(build_output_dir: Path, project_dir: Path, project: NativeScriptProject, target: str) -> list[NativeScriptLibraryFile]:
	"""The resources a build of the project produced for this target, at the paths the bake would write them to."""
	extension = library_extension(target)
	files: list[NativeScriptLibraryFile] = []

	for role in project.roles:
		file_name = f'{project.pack}.{role}.{target}{extension}'
		library = build_output_dir / file_name
		if not library.is_file():
			raise SystemExit(f'Native script library was not produced: {library}')

		inputs = project_dir / role / INPUTS_FILE_NAME
		if not inputs.is_file():
			raise SystemExit(f'Native script project has no inputs key of its {role} sources: {inputs}')

		resource_path = f'{NATIVE_SCRIPTS_DIRECTORY}/{ROLE_DIRECTORY_PREFIX}{role.lower()}/{file_name}'
		files.append(NativeScriptLibraryFile(resource_path, library))
		files.append(NativeScriptLibraryFile(resource_path + INPUTS_SUFFIX, inputs))

		# A Windows client library leaves for players without symbols, so its PDB goes to the server package
		if role == 'Client' and extension == '.dll':
			pdb_name = f'{project.pack}.{role}.{target}.pdb'
			pdb = build_output_dir / pdb_name
			if not pdb.is_file():
				raise SystemExit(f'Native script client library was linked without its PDB: {pdb}')

			files.append(NativeScriptLibraryFile(f'{NATIVE_SCRIPTS_DIRECTORY}/{CLIENT_SYMBOLS_DIRECTORY}/{pdb_name}', pdb))

	return files


def stage_libraries(project: NativeScriptProject, files: list[NativeScriptLibraryFile], output_dir: Path) -> None:
	"""Lay the files out as `<output>/<Pack>/<resource path>`, the shape of the baked output."""
	for file in files:
		destination = output_dir / project.pack / Path(*PurePosixPath(file.resource_path).parts)
		destination.parent.mkdir(parents=True, exist_ok=True)
		shutil.copy2(file.source, destination)
		print(f'Native script library staged: {project.pack}/{file.resource_path}', flush=True)


def is_library_resource(relative_path: str) -> bool:
	path = PurePosixPath(relative_path)
	parts = path.parts

	if len(parts) != 3 or parts[0] != NATIVE_SCRIPTS_DIRECTORY:
		return False
	if parts[1] == CLIENT_SYMBOLS_DIRECTORY:
		return path.suffix == '.pdb'
	return parts[1] in {ROLE_DIRECTORY_PREFIX + role.lower() for role in RUNTIME_ROLES} and path.suffix in LIBRARY_EXTENSIONS


def is_inputs_key(relative_path: str) -> bool:
	return relative_path.endswith(INPUTS_SUFFIX) and is_library_resource(relative_path.removesuffix(INPUTS_SUFFIX))


def is_baker_staging(relative_path: str) -> bool:
	"""A staged Baker library or its inputs key, which only a baker that takes staged libraries reads."""
	parts = PurePosixPath(relative_path).parts
	return len(parts) == 3 and parts[0] == NATIVE_SCRIPTS_DIRECTORY and parts[1] == ROLE_DIRECTORY_PREFIX + BAKER_ROLE.lower()


def _serves_bakers_only(relative_path: str) -> bool:
	return is_inputs_key(relative_path) or is_baker_staging(relative_path)


def install_libraries(libraries_dir: Path, baking_dir: Path) -> list[str]:
	"""Copy staged libraries into the baked output and list them in its resource usage manifest."""
	manifest_path = baking_dir / resource_usage.USAGE_MANIFEST_NAME
	if not manifest_path.is_file():
		raise SystemExit(f'Resource usage manifest not found: {manifest_path}')

	manifest: dict[str, Any] = json.loads(manifest_path.read_text(encoding='utf-8-sig'))
	packs: dict[str, list[str]] = manifest['Packs']
	reasons: dict[str, list[str]] | None = manifest.get('Reasons')

	# The inputs keys and a Baker library serve bakers that take staged libraries; the baked output carries runtime
	# libraries only
	sources = sorted(path for path in libraries_dir.rglob('*') if path.is_file() and not _serves_bakers_only(path.relative_to(libraries_dir).as_posix().partition('/')[2]))

	if not sources:
		raise SystemExit(f'No native script libraries to install in {libraries_dir}')

	# Everything is checked before the first copy, so a refused file leaves the baked output untouched
	for source in sources:
		pack, _, resource_path = source.relative_to(libraries_dir).as_posix().partition('/')

		if not is_library_resource(resource_path):
			raise SystemExit(f'Not a native script library resource: {pack}/{resource_path}')
		if pack not in packs:
			raise SystemExit(f'Native script library belongs to a pack the bake did not produce: {pack}/{resource_path}')

	installed: list[str] = []

	for source in sources:
		relative = source.relative_to(libraries_dir).as_posix()
		pack, _, resource_path = relative.partition('/')
		destination = baking_dir / pack / Path(*PurePosixPath(resource_path).parts)
		destination.parent.mkdir(parents=True, exist_ok=True)
		shutil.copy2(source, destination)

		# A library of the bake host's own target is replaced: both come from the same generated sources
		if resource_path not in packs[pack]:
			packs[pack] = sorted([*packs[pack], resource_path])

		if reasons is not None:
			reasons[relative] = [USAGE_REASON]

		installed.append(relative)

	if reasons is not None:
		manifest['Reasons'] = dict(sorted(reasons.items()))

	temporary_path = manifest_path.with_name(manifest_path.name + '.tmp')
	temporary_path.write_text(json.dumps(manifest, indent=4, ensure_ascii=False) + '\n', encoding='utf-8')
	os.replace(temporary_path, manifest_path)

	for relative in installed:
		print(f'Native script library installed: {relative}', flush=True)

	return installed
