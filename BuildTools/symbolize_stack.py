#!/usr/bin/env python3
"""Resolve the stack traces a build without symbols writes, using the symbols kept for that build.

Such a build names a native frame by its module and offset (`<module>+0x<offset>`) and a script frame by its assembly,
metadata token and IL offset (`<assembly>!0x<token>+IL_0x<offset>`). The `Modules:` table after the frames gives the
build identity of every module: the CodeView GUID and age of a PE image, the GNU build id of an ELF image or the MVID
of an assembly. The symbol directories, normally the `ClientSymbols` directory of the server package, hold the
unstripped binaries with their PDBs and the script assemblies with their portable PDBs. Native frames resolve through
llvm-symbolizer, script frames through the assembly metadata and its portable PDB.
"""
from __future__ import annotations

import argparse
import json
import mmap
import os
import re
import shutil
import struct
import subprocess
import sys
import uuid
from pathlib import Path
from typing import Iterable, NamedTuple, Sequence

import managed_runtime_payload as managed


ELF_MAGIC = b'\x7fELF'
PE_DEBUG_TYPE_CODEVIEW = 2
ELF_PT_NOTE = 4
ELF_NT_GNU_BUILD_ID = 3
TABLE_NESTED_CLASS = 0x29
TABLE_DOCUMENT = 0x30
TABLE_METHOD_DEBUG_INFORMATION = 0x31
METHOD_DEF_TOKEN_TYPE = 0x06

FRAME_PATTERN = re.compile(r'^(?P<prefix>.*?- \[(?P<kind>Native|Script)\] )(?P<body>.+?)(?P<suffix> <- Catched here)?$')
NATIVE_BODY_PATTERN = re.compile(r'^(?P<module>.+)\+0x(?P<offset>[0-9A-Fa-f]+)$')
SCRIPT_BODY_PATTERN = re.compile(r'^(?P<module>[^!\s]+)!0x(?P<token>[0-9A-Fa-f]{8})(?:\+IL_0x(?P<il>[0-9A-Fa-f]+))?$')
MODULES_HEADER_PATTERN = re.compile(r'(?:^|\s)Modules:$')
MODULE_LINE_PATTERN = re.compile(r'^- (?P<module>.+) (?P<id>\S+)$')


class SymbolizeError(Exception):
	pass


class NativeImage(NamedTuple):
	path: Path
	pdb: Path | None
	relative_addresses: bool


class ManagedImage(NamedTuple):
	assembly: Path
	pdb: Path | None


class ResolvedFrame(NamedTuple):
	function: str
	file: str
	line: int


class FrameLine(NamedTuple):
	index: int
	prefix: str
	kind: str
	module: str
	address: int
	il_offset: int | None
	suffix: str


def create_parser() -> argparse.ArgumentParser:
	parser = argparse.ArgumentParser(
		prog='symbolize_stack.py',
		description='Resolve module-offset and metadata-token frames of a stack trace with the symbols of its build.')
	parser.add_argument('trace', nargs='?', type=Path,
						help='text holding one or more stack traces, such as a client log; standard input when omitted')
	parser.add_argument('--symbols', action='append', required=True, type=Path, metavar='DIRECTORY',
						help='directory searched recursively for binaries, PDBs and assemblies, such as ClientSymbols of a server package; repeatable')
	parser.add_argument('--llvm-symbolizer', metavar='PATH',
						help='llvm-symbolizer executable for native frames; found on PATH when omitted')
	return parser


def main(argv: list[str] | None = None) -> int:
	args = create_parser().parse_args(argv)
	text = args.trace.read_text(encoding='utf-8', errors='replace') if args.trace else sys.stdin.read()

	try:
		store = SymbolStore.scan(args.symbols)
		output, unresolved = symbolize_text(text, store, args.llvm_symbolizer)
	except SymbolizeError as error:
		print(f'symbolize_stack: {error}', file=sys.stderr)
		return 1

	sys.stdout.write(output)
	for module in unresolved:
		print(f'symbolize_stack: no symbols for {module}', file=sys.stderr)
	return 0


def symbolize_text(text: str, store: SymbolStore, llvm_symbolizer: str | None) -> tuple[str, list[str]]:
	"""Resolve every frame line with the module table that follows it and keep all other lines as they are."""
	lines = text.splitlines(keepends=True)
	replacements: dict[int, list[str]] = {}
	unresolved: list[str] = []
	pending: list[FrameLine] = []
	index = 0

	while index < len(lines):
		content = lines[index].rstrip('\r\n')
		frame = parse_frame_line(index, content)
		if frame is not None:
			pending.append(frame)
			index += 1
			continue

		if MODULES_HEADER_PATTERN.search(content):
			modules, index = read_module_table(lines, index + 1)
			resolve_frames(pending, modules, store, llvm_symbolizer, replacements, unresolved)
			pending = []
			continue

		index += 1

	resolve_frames(pending, {}, store, llvm_symbolizer, replacements, unresolved)

	output: list[str] = []
	for index, line in enumerate(lines):
		if index not in replacements:
			output.append(line)
			continue
		ending = line[len(line.rstrip('\r\n')):] or '\n'
		output.extend(replacement + ending for replacement in replacements[index])
	if output and not text.endswith(('\n', '\r')):
		output[-1] = output[-1].rstrip('\r\n')
	return ''.join(output), sorted(set(unresolved))


def parse_frame_line(index: int, content: str) -> FrameLine | None:
	match = FRAME_PATTERN.match(content)
	if match is None:
		return None

	body = match.group('body')
	suffix = match.group('suffix') or ''
	if match.group('kind') == 'Native':
		native = NATIVE_BODY_PATTERN.match(body)
		if native is None:
			return None
		return FrameLine(index, match.group('prefix'), 'Native', native.group('module'), int(native.group('offset'), 16), None, suffix)

	script = SCRIPT_BODY_PATTERN.match(body)
	if script is None:
		return None
	il_offset = int(script.group('il'), 16) if script.group('il') else None
	return FrameLine(index, match.group('prefix'), 'Script', script.group('module'), int(script.group('token'), 16), il_offset, suffix)


def read_module_table(lines: Sequence[str], index: int) -> tuple[dict[str, str], int]:
	modules: dict[str, str] = {}
	while index < len(lines):
		match = MODULE_LINE_PATTERN.match(lines[index].rstrip('\r\n'))
		if match is None:
			break
		modules[match.group('module')] = match.group('id')
		index += 1
	return modules, index


def resolve_frames(frames: list[FrameLine], modules: dict[str, str], store: SymbolStore, llvm_symbolizer: str | None,
				   replacements: dict[int, list[str]], unresolved: list[str]) -> None:
	native_requests: dict[NativeImage, list[FrameLine]] = {}

	for frame in frames:
		module_id = modules.get(frame.module, '?')
		if frame.kind == 'Script':
			image = store.find_managed(frame.module, module_id)
			if image is None:
				unresolved.append(f'{frame.module} {module_id}')
				continue
			resolved = resolve_managed_frame(image, frame.address, frame.il_offset)
			replacements[frame.index] = [format_frame(frame, resolved, True)]
			continue

		native_image = store.find_native(frame.module, module_id)
		if native_image is None:
			unresolved.append(f'{frame.module} {module_id}')
			continue
		native_requests.setdefault(native_image, []).append(frame)

	for native_image, image_frames in native_requests.items():
		resolved_frames = run_llvm_symbolizer(find_llvm_symbolizer(llvm_symbolizer), native_image, [frame.address for frame in image_frames])
		for frame, inline_chain in zip(image_frames, resolved_frames):
			if not inline_chain:
				unresolved.append(f'{frame.module}+{frame.address:#x}')
				continue
			# The chain lists the inlined callee first and the function that owns the address last, as a trace does
			replacements[frame.index] = [format_frame(frame, resolved, position == len(inline_chain) - 1) for position, resolved in enumerate(inline_chain)]


def format_frame(frame: FrameLine, resolved: ResolvedFrame, owner: bool) -> str:
	"""Write the frame as a build with symbols writes it; a marker after the frame stays with the function owning the address."""
	text = frame.prefix + resolved.function
	if resolved.file:
		file_name = resolved.file.replace('\\', '/').rsplit('/', 1)[-1]
		text += f' ({file_name} line {resolved.line})'
	return text + (frame.suffix if owner else '')


# ---------------------------------------------------------------------------------------------------------------
# Symbol store
# ---------------------------------------------------------------------------------------------------------------

def normalize_module_id(module_id: str) -> str:
	return module_id.replace('-', '').lower()


class SymbolStore:
	def __init__(self) -> None:
		self.native: dict[str, NativeImage] = {}
		self.native_by_name: dict[str, list[NativeImage]] = {}
		self.managed: dict[str, ManagedImage] = {}
		self.managed_by_name: dict[str, list[ManagedImage]] = {}

	@classmethod
	def scan(cls, directories: Iterable[Path]) -> SymbolStore:
		store = cls()
		for directory in directories:
			if not directory.is_dir():
				raise SymbolizeError(f'symbol directory not found: {directory}')
			for root, _, files in os.walk(directory):
				for file_name in sorted(files):
					store.add_file(Path(root) / file_name)
		return store

	def add_file(self, path: Path) -> None:
		with open(path, 'rb') as file:
			magic = file.read(4)
		if magic[:2] == b'MZ':
			self.add_pe(path)
		elif magic == ELF_MAGIC:
			self.add_elf(path)

	def add_pe(self, path: Path) -> None:
		if managed.is_managed_pe_assembly(path):
			try:
				metadata = managed.read_metadata(path.read_bytes())
			except managed.ManagedAssemblyError as error:
				raise SymbolizeError(f'unreadable assembly {path}: {error}') from error
			pdb = path.with_suffix('.pdb')
			image = ManagedImage(path, pdb if pdb.is_file() and portable_pdb_matches(path, pdb) else None)
			self.managed.setdefault(normalize_module_id(read_module_mvid(metadata)), image)
			self.managed_by_name.setdefault(path.stem.lower(), []).append(image)
			return

		codeview = read_pe_codeview(path)
		if codeview is None:
			return
		build_id, pdb_path = codeview
		pdb_candidates = [path.parent / pdb_path.replace('\\', '/').rsplit('/', 1)[-1], path.with_suffix('.pdb'), path.parent / (path.name + '.pdb')]
		pdb = next((candidate for candidate in pdb_candidates if candidate.is_file()), None)
		image = NativeImage(path, pdb, True)
		self.native.setdefault(normalize_module_id(build_id), image)
		self.native_by_name.setdefault(path.name.lower(), []).append(image)

	def add_elf(self, path: Path) -> None:
		build_id = read_elf_build_id(path)
		image = NativeImage(path, None, False)
		if build_id:
			self.native.setdefault(build_id, image)
		self.native_by_name.setdefault(path.name.lower(), []).append(image)

	def find_native(self, module: str, module_id: str) -> NativeImage | None:
		if module_id != '?':
			return self.native.get(normalize_module_id(module_id))
		# A module without a build identity is found by name only while that name stays unambiguous
		candidates = self.native_by_name.get(module.lower(), [])
		return candidates[0] if len(candidates) == 1 else None

	def find_managed(self, module: str, module_id: str) -> ManagedImage | None:
		if module_id != '?':
			return self.managed.get(normalize_module_id(module_id))
		candidates = self.managed_by_name.get(module.lower(), [])
		return candidates[0] if len(candidates) == 1 else None


# ---------------------------------------------------------------------------------------------------------------
# Native images
# ---------------------------------------------------------------------------------------------------------------

def read_pe_codeview(path: Path) -> tuple[str, str] | None:
	"""Read the build identity of a PE image, its CodeView GUID and age written as symbol stores key them, and its PDB path."""
	with open(path, 'rb') as file, mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ) as view:
		try:
			pe_offset = struct.unpack_from('<I', view, 0x3C)[0]
			if view[pe_offset:pe_offset + 4] != b'PE\0\0':
				return None
			section_count, optional_header_size = struct.unpack_from('<H', view, pe_offset + 6)[0], struct.unpack_from('<H', view, pe_offset + 20)[0]
			optional_header_offset = pe_offset + 24
			magic = struct.unpack_from('<H', view, optional_header_offset)[0]
			directories_offset = optional_header_offset + (96 if magic == 0x10B else 112)
			debug_rva, debug_size = struct.unpack_from('<II', view, directories_offset + 6 * 8)
			if debug_rva == 0:
				return None
			debug_offset = pe_rva_to_offset(view, optional_header_offset + optional_header_size, section_count, debug_rva)
			for entry in range(debug_size // 28):
				entry_offset = debug_offset + entry * 28
				debug_type, data_size, _, data_offset = struct.unpack_from('<IIII', view, entry_offset + 12)
				if debug_type != PE_DEBUG_TYPE_CODEVIEW or data_size < 24 or view[data_offset:data_offset + 4] != b'RSDS':
					continue
				data1, data2, data3 = struct.unpack_from('<IHH', view, data_offset + 4)
				data4 = bytes(view[data_offset + 12:data_offset + 20])
				age = struct.unpack_from('<I', view, data_offset + 20)[0]
				path_end = view.find(b'\0', data_offset + 24, data_offset + data_size)
				pdb_path = bytes(view[data_offset + 24:path_end if path_end >= 0 else data_offset + data_size]).decode('utf-8', errors='replace')
				return f'{data1:08X}{data2:04X}{data3:04X}{data4.hex().upper()}{age:X}', pdb_path
		except (struct.error, ValueError):
			return None
	return None


def pe_rva_to_offset(view: mmap.mmap, sections_offset: int, section_count: int, rva: int) -> int:
	for section in range(section_count):
		virtual_size, virtual_address, raw_size, raw_offset = struct.unpack_from('<IIII', view, sections_offset + section * 40 + 8)
		if virtual_address <= rva < virtual_address + max(virtual_size, raw_size):
			return raw_offset + rva - virtual_address
	raise ValueError(f'RVA {rva:#x} belongs to no section')


def read_elf_build_id(path: Path) -> str | None:
	"""Read the GNU build id from the note segments, where the stripped image keeps it as well."""
	with open(path, 'rb') as file, mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ) as view:
		try:
			is_64 = view[4] == 2
			order = '<' if view[5] == 1 else '>'
			if is_64:
				program_offset, = struct.unpack_from(order + 'Q', view, 32)
				entry_size, entry_count = struct.unpack_from(order + 'HH', view, 54)
			else:
				program_offset, = struct.unpack_from(order + 'I', view, 28)
				entry_size, entry_count = struct.unpack_from(order + 'HH', view, 42)

			for entry in range(entry_count):
				header = program_offset + entry * entry_size
				if struct.unpack_from(order + 'I', view, header)[0] != ELF_PT_NOTE:
					continue
				if is_64:
					segment_offset, = struct.unpack_from(order + 'Q', view, header + 8)
					segment_size, = struct.unpack_from(order + 'Q', view, header + 32)
					alignment, = struct.unpack_from(order + 'Q', view, header + 48)
				else:
					segment_offset, = struct.unpack_from(order + 'I', view, header + 4)
					segment_size, = struct.unpack_from(order + 'I', view, header + 16)
					alignment, = struct.unpack_from(order + 'I', view, header + 28)
				build_id = find_gnu_build_id(view, segment_offset, segment_offset + segment_size, 8 if alignment == 8 else 4, order)
				if build_id is not None:
					return build_id
		except (struct.error, IndexError):
			return None
	return None


def find_gnu_build_id(view: mmap.mmap, note: int, end: int, alignment: int, order: str) -> str | None:
	def align(value: int) -> int:
		return (value + alignment - 1) & ~(alignment - 1)

	while note + 12 <= end:
		name_size, desc_size, note_type = struct.unpack_from(order + 'III', view, note)
		name = note + 12
		desc = name + align(name_size)
		following = desc + align(desc_size)
		if following > end:
			return None
		if note_type == ELF_NT_GNU_BUILD_ID and view[name:name + name_size] == b'GNU\0':
			return bytes(view[desc:desc + desc_size]).hex()
		note = following
	return None


def find_llvm_symbolizer(explicit: str | None) -> str:
	resolved = explicit or shutil.which('llvm-symbolizer')
	if not resolved:
		raise SymbolizeError('llvm-symbolizer not found: pass --llvm-symbolizer or put it on PATH')
	return resolved


def run_llvm_symbolizer(symbolizer: str, image: NativeImage, addresses: Sequence[int]) -> list[list[ResolvedFrame]]:
	"""Resolve addresses of one image, each to its inline chain; an address without symbols resolves to an empty chain."""
	command = [symbolizer, '--obj=' + str(image.path), '--output-style=JSON', '--inlining']
	if image.pdb is not None:
		command.append('--pdb=' + str(image.pdb))
	if image.relative_addresses:
		command.append('--relative-address')
	completed = subprocess.run(command, input=''.join(f'{address:#x}\n' for address in addresses), capture_output=True, text=True, check=False)
	if completed.returncode != 0:
		raise SymbolizeError(f'llvm-symbolizer failed for {image.path}: {completed.stderr.strip()}')

	results: list[list[ResolvedFrame]] = []
	for line in completed.stdout.splitlines():
		if not line.strip():
			continue
		chain = [
			ResolvedFrame(symbol.get('FunctionName', ''), symbol.get('FileName', ''), int(symbol.get('Line', 0)))
			for symbol in json.loads(line).get('Symbol', [])
			if symbol.get('FunctionName') not in (None, '', '??')
		]
		results.append(chain)
	if len(results) != len(addresses):
		raise SymbolizeError(f'llvm-symbolizer answered {len(results)} of {len(addresses)} addresses for {image.path}')
	return results


# ---------------------------------------------------------------------------------------------------------------
# Script assemblies
# ---------------------------------------------------------------------------------------------------------------

def read_module_mvid(metadata: managed.Metadata) -> str:
	guid_size = (metadata.row_sizes[managed.TABLE_MODULE] - 2 - metadata.string_size) // 3
	mvid_index = managed.read_index(metadata.image, metadata.row_offset(managed.TABLE_MODULE, 1) + 2 + metadata.string_size, guid_size)
	return str(read_guid(metadata.image, metadata.streams['#GUID'], mvid_index))


def read_guid(image: bytes, guid_stream: tuple[int, int], index: int) -> uuid.UUID:
	heap_offset, heap_size = guid_stream
	if not 1 <= index <= heap_size // 16:
		raise SymbolizeError(f'GUID index {index} is out of its heap')
	start = heap_offset + (index - 1) * 16
	return uuid.UUID(bytes_le=bytes(image[start:start + 16]))


def portable_pdb_matches(assembly: Path, pdb: Path) -> bool:
	"""Whether the portable PDB is the one the assembly was built with: its id repeats the assembly's CodeView GUID."""
	codeview = read_pe_codeview(assembly)
	image = pdb.read_bytes()
	if codeview is None or image[:4] != b'BSJB':
		return False
	streams = managed.read_metadata_streams(image, 0)
	if '#Pdb' not in streams:
		return False
	pdb_guid = uuid.UUID(bytes_le=bytes(image[streams['#Pdb'][0]:streams['#Pdb'][0] + 16]))
	return normalize_module_id(codeview[0]).startswith(pdb_guid.hex)


def resolve_managed_frame(image: ManagedImage, token: int, il_offset: int | None) -> ResolvedFrame:
	if token >> 24 != METHOD_DEF_TOKEN_TYPE:
		raise SymbolizeError(f'token {token:#010x} of {image.assembly.name} is not a method definition')
	row = token & 0xFFFFFF
	metadata = managed.read_metadata(image.assembly.read_bytes())
	function = read_method_name(metadata, row)
	if image.pdb is None or il_offset is None:
		return ResolvedFrame(function, '', 0)
	file, line = find_sequence_point(image.pdb.read_bytes(), row, il_offset)
	return ResolvedFrame(function, file, line)


def read_method_name(metadata: managed.Metadata, method_row: int) -> str:
	# The declaring type is the last TypeDef whose method list starts at or before the method
	method_list_offset = 4 + metadata.string_size * 2 + metadata.coded_sizes['type_def_or_ref'] + metadata.coded_sizes['field_index']
	owner = None
	for type_def in range(1, metadata.rows[managed.TABLE_TYPE_DEF] + 1):
		if managed.read_index(metadata.image, metadata.row_offset(managed.TABLE_TYPE_DEF, type_def) + method_list_offset, metadata.coded_sizes['method_def_index']) > method_row:
			break
		owner = type_def
	method_name = metadata.string_at(metadata.row_offset(managed.TABLE_METHOD_DEF, method_row) + 8)
	return (read_type_name(metadata, owner) + '.' if owner is not None else '') + method_name


def read_type_name(metadata: managed.Metadata, type_def: int) -> str:
	namespace, name = metadata.type_def_name(type_def)
	enclosing = read_enclosing_types(metadata).get(type_def)
	if enclosing is not None:
		return read_type_name(metadata, enclosing) + '/' + name
	return f'{namespace}.{name}' if namespace else name


def read_enclosing_types(metadata: managed.Metadata) -> dict[int, int]:
	"""Map nested TypeDef rows to their enclosing rows from the NestedClass table, which follows the AssemblyRef table."""
	rows = metadata.rows

	def simple_index(table: int) -> int:
		return 2 if rows[table] < 0x10000 else 4

	implementation = 2 if max(rows[0x26], rows[managed.TABLE_ASSEMBLY_REF], rows[0x27]) < (1 << 14) else 4
	type_def_index = simple_index(managed.TABLE_TYPE_DEF)
	sizes_after_assembly_ref = {
		0x24: 4 + simple_index(managed.TABLE_ASSEMBLY_REF),
		0x25: 12 + simple_index(managed.TABLE_ASSEMBLY_REF),
		0x26: 4 + metadata.string_size + metadata.blob_size,
		0x27: 8 + metadata.string_size * 2 + implementation,
		0x28: 8 + metadata.string_size + implementation,
	}
	offset = metadata.table_offsets[managed.TABLE_ASSEMBLY_REF + 1]
	for table, size in sizes_after_assembly_ref.items():
		offset += rows[table] * size

	enclosing: dict[int, int] = {}
	for row in range(rows[TABLE_NESTED_CLASS]):
		row_offset = offset + row * type_def_index * 2
		nested = managed.read_index(metadata.image, row_offset, type_def_index)
		enclosing[nested] = managed.read_index(metadata.image, row_offset + type_def_index, type_def_index)
	return enclosing


def find_sequence_point(pdb: bytes, method_row: int, il_offset: int) -> tuple[str, int]:
	"""Find the source line of the last visible sequence point at or before the IL offset in a portable PDB."""
	streams = managed.read_metadata_streams(pdb, 0)
	tables_offset = streams['#~'][0]
	heap_sizes = pdb[tables_offset + 6]
	valid = struct.unpack_from('<Q', pdb, tables_offset + 8)[0]
	rows = [0] * 64
	rows_offset = tables_offset + 24
	for table in range(64):
		if valid & (1 << table):
			rows[table] = struct.unpack_from('<I', pdb, rows_offset)[0]
			rows_offset += 4
	if valid & ((1 << TABLE_DOCUMENT) - 1):
		raise SymbolizeError('portable PDB carries type system tables')
	if not 1 <= method_row <= rows[TABLE_METHOD_DEBUG_INFORMATION]:
		return '', 0

	guid_size = 4 if heap_sizes & 0x02 else 2
	blob_size = 4 if heap_sizes & 0x04 else 2
	document_index_size = 2 if rows[TABLE_DOCUMENT] < 0x10000 else 4
	document_row_size = blob_size * 2 + guid_size * 2
	method_offset = rows_offset + rows[TABLE_DOCUMENT] * document_row_size + (method_row - 1) * (document_index_size + blob_size)
	document = managed.read_index(pdb, method_offset, document_index_size)
	points_blob = managed.read_index(pdb, method_offset + document_index_size, blob_size)
	if points_blob == 0:
		return '', 0

	blob = managed.read_blob(pdb, streams['#Blob'], points_blob)
	position = managed.read_compressed_integer(blob, 0)[1]
	if document == 0:
		document, size = managed.read_compressed_integer(blob, position)
		position += size

	best: tuple[int, int] | None = None
	current_il = 0
	start_line = 0
	first_record = True
	first_visible = True
	while position < len(blob):
		delta_il, size = managed.read_compressed_integer(blob, position)
		position += size
		if not first_record and delta_il == 0:
			document, size = managed.read_compressed_integer(blob, position)
			position += size
			continue
		current_il = delta_il if first_record else current_il + delta_il
		first_record = False

		delta_lines, size = managed.read_compressed_integer(blob, position)
		position += size
		if delta_lines == 0:
			delta_columns, size = managed.read_compressed_integer(blob, position)
		else:
			delta_columns, size = read_compressed_signed_integer(blob, position)
		position += size
		if delta_lines == 0 and delta_columns == 0:
			continue

		if first_visible:
			start_line, size = managed.read_compressed_integer(blob, position)
			position += size
			position += managed.read_compressed_integer(blob, position)[1]
			first_visible = False
		else:
			line_delta, size = read_compressed_signed_integer(blob, position)
			start_line += line_delta
			position += size
			position += read_compressed_signed_integer(blob, position)[1]

		if current_il > il_offset:
			break
		best = (document, start_line)

	if best is None:
		return '', 0
	return read_document_name(pdb, streams, rows_offset, document_row_size, blob_size, best[0]), best[1]


def read_compressed_signed_integer(data: bytes, offset: int) -> tuple[int, int]:
	value, size = managed.read_compressed_integer(data, offset)
	magnitude = value >> 1
	if value & 1:
		magnitude -= {1: 0x40, 2: 0x2000, 4: 0x10000000}[size]
	return magnitude, size


def read_document_name(pdb: bytes, streams: dict[str, tuple[int, int]], documents_offset: int, row_size: int, blob_size: int, document: int) -> str:
	name_blob = managed.read_index(pdb, documents_offset + (document - 1) * row_size, blob_size)
	name = managed.read_blob(pdb, streams['#Blob'], name_blob)
	if not name:
		return ''
	separator = name[:1].decode('utf-8') if name[0] != 0 else ''
	parts: list[str] = []
	position = 1
	while position < len(name):
		part, size = managed.read_compressed_integer(name, position)
		position += size
		parts.append(managed.read_blob(pdb, streams['#Blob'], part).decode('utf-8') if part else '')
	return separator.join(parts)


if __name__ == '__main__':
	raise SystemExit(main())
