"""Resolve module-offset and metadata-token frames of a stripped build with the symbols kept for it."""
from __future__ import annotations

import json
import shutil
import struct
import subprocess
import sys
import uuid
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import symbolize_stack  # noqa: E402


PDB_GUID = uuid.UUID('7a03f254-fdcd-4624-9eda-edd6d92b911b')


def make_native_pe(guid: uuid.UUID, age: int, pdb_path: str) -> bytes:
	data = bytearray(0x400)
	data[:2] = b'MZ'
	struct.pack_into('<I', data, 0x3C, 0x40)
	data[0x40:0x44] = b'PE\0\0'
	struct.pack_into('<HH', data, 0x44, 0x8664, 1)
	struct.pack_into('<H', data, 0x40 + 20, 240)
	optional_header = 0x58
	struct.pack_into('<H', data, optional_header, 0x20B)
	struct.pack_into('<I', data, optional_header + 108, 16)
	record = b'RSDS' + guid.bytes_le + struct.pack('<I', age) + pdb_path.encode() + b'\0'
	struct.pack_into('<II', data, optional_header + 112 + 6 * 8, 0x1000, 28)
	section = optional_header + 240
	data[section:section + 8] = b'.rdata\0\0'
	struct.pack_into('<IIII', data, section + 8, 0x200, 0x1000, 0x200, 0x200)
	struct.pack_into('<IIHHIIII', data, 0x200, 0, 0, 0, 0, 2, len(record), 0x1000 + 28, 0x200 + 28)
	data[0x200 + 28:0x200 + 28 + len(record)] = record
	return bytes(data)


def make_elf_with_build_id(build_id: bytes) -> bytes:
	note = struct.pack('<III', 4, len(build_id), 3) + b'GNU\0' + build_id
	header = b'\x7fELF' + bytes([2, 1, 1]) + bytes(9)
	header += struct.pack('<HHIQQQIHHHHHH', 3, 0x3E, 1, 0, 64, 0, 0, 64, 56, 1, 64, 0, 0)
	program = struct.pack('<IIQQQQQQ', 4, 4, 120, 120, 120, len(note), len(note), 4)
	return header + program + note


def native_trace(module_id: str) -> str:
	return (
		'[04/12/26] [12:00:00] Script error\n'
		'Stack trace (most recent call first):\n'
		'- [Native] Game.dll+0x1a2b <- Catched here\n'
		'- [Native] KERNEL32.DLL+0x17374\n'
		'Modules:\n'
		f'- Game.dll {module_id}\n'
		'- KERNEL32.DLL 1C8C1E8B9F1A4E2B8C3D4E5F607182931\n'
		'Next record\n'
	)


@pytest.fixture
def native_store(tmp_path: Path) -> Path:
	symbols = tmp_path / 'ClientSymbols' / 'Client-Windows-win64'
	symbols.mkdir(parents=True)
	(symbols / 'Game.dll').write_bytes(make_native_pe(PDB_GUID, 0xC, 'D:\\build\\LF_ClientLib.pdb'))
	(symbols / 'LF_ClientLib.pdb').write_bytes(b'pdb')
	return tmp_path / 'ClientSymbols'


def test_pe_identity_is_the_codeview_guid_and_age_the_client_reports(native_store: Path) -> None:
	assert symbolize_stack.read_pe_codeview(native_store / 'Client-Windows-win64' / 'Game.dll') == (
		'7A03F254FDCD46249EDAEDD6D92B911BC', 'D:\\build\\LF_ClientLib.pdb')


def test_elf_identity_is_the_gnu_build_id(tmp_path: Path) -> None:
	image = tmp_path / 'LF_Client'
	image.write_bytes(make_elf_with_build_id(bytes(range(20))))

	assert symbolize_stack.read_elf_build_id(image) == bytes(range(20)).hex()


def test_native_frames_resolve_with_inline_chains_and_keep_the_catch_marker(native_store: Path, monkeypatch: pytest.MonkeyPatch) -> None:
	requests: list[tuple[symbolize_stack.NativeImage, list[int]]] = []

	def fake_symbolizer(symbolizer: str, image: symbolize_stack.NativeImage, addresses: list[int]) -> list[list[symbolize_stack.ResolvedFrame]]:
		requests.append((image, list(addresses)))
		return [[symbolize_stack.ResolvedFrame('Inlined', 'C:\\src\\Inline.h', 7), symbolize_stack.ResolvedFrame('fo::Owner', 'C:\\src\\Owner.cpp', 42)]]

	monkeypatch.setattr(symbolize_stack, 'run_llvm_symbolizer', fake_symbolizer)
	store = symbolize_stack.SymbolStore.scan([native_store])

	output, unresolved = symbolize_stack.symbolize_text(native_trace('7A03F254FDCD46249EDAEDD6D92B911BC'), store, 'llvm-symbolizer')

	assert requests == [(symbolize_stack.NativeImage(native_store / 'Client-Windows-win64' / 'Game.dll', native_store / 'Client-Windows-win64' / 'LF_ClientLib.pdb', True), [0x1A2B])]
	assert '- [Native] Inlined (Inline.h line 7)\n- [Native] fo::Owner (Owner.cpp line 42) <- Catched here\n- [Native] KERNEL32.DLL+0x17374\n' in output
	assert output.endswith('Next record\n')
	assert unresolved == ['KERNEL32.DLL 1C8C1E8B9F1A4E2B8C3D4E5F607182931']


def test_a_frame_of_another_build_stays_unresolved(native_store: Path, monkeypatch: pytest.MonkeyPatch) -> None:
	monkeypatch.setattr(symbolize_stack, 'run_llvm_symbolizer', lambda *args: pytest.fail('another build must not reach the symbolizer'))
	store = symbolize_stack.SymbolStore.scan([native_store])
	trace = native_trace('7A03F254FDCD46249EDAEDD6D92B911BD')

	output, unresolved = symbolize_stack.symbolize_text(trace, store, None)

	assert output == trace
	assert 'Game.dll 7A03F254FDCD46249EDAEDD6D92B911BD' in unresolved


def test_each_trace_uses_the_module_table_that_follows_it(native_store: Path, monkeypatch: pytest.MonkeyPatch) -> None:
	seen: list[int] = []

	def fake_symbolizer(symbolizer: str, image: symbolize_stack.NativeImage, addresses: list[int]) -> list[list[symbolize_stack.ResolvedFrame]]:
		seen.extend(addresses)
		return [[symbolize_stack.ResolvedFrame('fo::Resolved', '', 0)] for _ in addresses]

	monkeypatch.setattr(symbolize_stack, 'run_llvm_symbolizer', fake_symbolizer)
	store = symbolize_stack.SymbolStore.scan([native_store])
	text = native_trace('0000') + native_trace('7A03F254FDCD46249EDAEDD6D92B911BC')

	output, _ = symbolize_stack.symbolize_text(text, store, 'llvm-symbolizer')

	assert seen == [0x1A2B]
	assert output.count('- [Native] Game.dll+0x1a2b <- Catched here') == 1
	assert output.count('- [Native] fo::Resolved <- Catched here') == 1


def test_symbolizer_request_names_the_image_its_pdb_and_relative_addresses(native_store: Path, monkeypatch: pytest.MonkeyPatch) -> None:
	commands: list[list[str]] = []
	answer = '\n'.join(json.dumps(item) for item in (
		{'Address': '0x10', 'Symbol': [{'FunctionName': 'fo::Owner', 'FileName': 'Owner.cpp', 'Line': 3}]},
		{'Address': '0x20', 'Symbol': [{'FunctionName': '??', 'FileName': '', 'Line': 0}]},
	))

	def fake_run(command: list[str], **kwargs: object) -> subprocess.CompletedProcess[str]:
		commands.append(command)
		assert kwargs['input'] == '0x10\n0x20\n'
		return subprocess.CompletedProcess(command, 0, answer + '\n', '')

	monkeypatch.setattr(symbolize_stack.subprocess, 'run', fake_run)
	image = symbolize_stack.NativeImage(Path('Game.dll'), Path('Game.pdb'), True)

	chains = symbolize_stack.run_llvm_symbolizer('llvm-symbolizer', image, [0x10, 0x20])

	assert chains == [[symbolize_stack.ResolvedFrame('fo::Owner', 'Owner.cpp', 3)], []]
	assert commands == [['llvm-symbolizer', '--obj=Game.dll', '--output-style=JSON', '--inlining', '--pdb=Game.pdb', '--relative-address']]


MANAGED_PROBE_PROJECT = '''<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <OutputType>Exe</OutputType>
    <TargetFramework>net10.0</TargetFramework>
    <DebugType>portable</DebugType>
    <Deterministic>true</Deterministic>
  </PropertyGroup>
</Project>
'''

MANAGED_PROBE_SOURCE = '''using System;
using System.Diagnostics;
using System.Threading.Tasks;

namespace Probe.Space
{
    internal static class Program
    {
        private static int Main()
        {
            Console.WriteLine("MVID " + typeof(Program).Module.ModuleVersionId.ToString().ToUpperInvariant());
            try { Outer.Inner.Fail(); }
            catch (Exception ex) { Dump(ex); }
            try { RunAsync().GetAwaiter().GetResult(); }
            catch (Exception ex) { Dump(ex); }
            return 0;
        }

        private static void Dump(Exception ex)
        {
            foreach (StackFrame frame in new StackTrace(ex, true).GetFrames()) {
                if (frame.GetMethod()!.Module != typeof(Program).Module) {
                    continue;
                }
                Console.WriteLine($"FRAME 0x{frame.GetMethod()!.MetadataToken:X8} 0x{frame.GetILOffset():X} {frame.GetFileLineNumber()}");
            }
        }

        private static async Task RunAsync()
        {
            await Task.Yield();
            if (Environment.TickCount != 12345) {
                throw new InvalidOperationException("async failure");
            }
        }
    }

    internal static class Outer
    {
        internal static class Inner
        {
            internal static void Fail()
            {
                Console.WriteLine(Environment.ProcessorCount);
                throw new ArgumentException("inner failure");
            }
        }
    }
}
'''


@pytest.fixture(scope='module')
def managed_probe(tmp_path_factory: pytest.TempPathFactory) -> tuple[Path, str, list[tuple[int, int, int]]]:
	dotnet = shutil.which('dotnet')
	if dotnet is None:
		pytest.skip('dotnet SDK is required to build a script assembly with its portable PDB')
	project = tmp_path_factory.mktemp('symbolize-managed-probe')
	(project / '.editorconfig').write_text('root = true\n', encoding='utf-8')
	(project / 'Probe.csproj').write_text(MANAGED_PROBE_PROJECT, encoding='utf-8')
	(project / 'Program.cs').write_text(MANAGED_PROBE_SOURCE, encoding='utf-8')
	build = subprocess.run([dotnet, 'build', 'Probe.csproj', '--nologo', '-v:minimal', '-o', 'out', '-p:ImportDirectoryBuildProps=false',
							'-p:ImportDirectoryBuildTargets=false', '-p:UseSharedCompilation=false'], cwd=project, capture_output=True, text=True, timeout=300)
	assert build.returncode == 0, build.stdout + build.stderr
	run = subprocess.run([dotnet, str(project / 'out' / 'Probe.dll')], capture_output=True, text=True, timeout=60)
	assert run.returncode == 0, run.stdout + run.stderr

	mvid = next(line.split()[1] for line in run.stdout.splitlines() if line.startswith('MVID '))
	frames = [tuple(int(value, 0) for value in line.split()[1:]) for line in run.stdout.splitlines() if line.startswith('FRAME ')]
	symbols = project / 'ClientSymbols' / 'Managed'
	symbols.mkdir(parents=True)
	for name in ('Probe.dll', 'Probe.pdb'):
		shutil.copy(project / 'out' / name, symbols / name)
	return symbols.parent, mvid, frames


def test_script_frames_resolve_to_the_lines_the_runtime_reports(managed_probe: tuple[Path, str, list[tuple[int, int, int]]]) -> None:
	symbols, mvid, frames = managed_probe
	store = symbolize_stack.SymbolStore.scan([symbols])
	lines = ['Stack trace (most recent call first):']
	lines.extend(f'- [Script] Probe!0x{token:08X}+IL_0x{il_offset:X}' for token, il_offset, _ in frames)
	lines.extend(['Modules:', f'- Probe {mvid}', ''])

	output, unresolved = symbolize_stack.symbolize_text('\n'.join(lines), store, None)

	assert unresolved == []
	resolved = output.splitlines()[1:1 + len(frames)]
	assert resolved[0] == f'- [Script] Probe.Space.Outer/Inner.Fail (Program.cs line {frames[0][2]})'
	assert resolved[1].startswith('- [Script] Probe.Space.Program.Main (Program.cs line ')
	assert any(line.startswith('- [Script] Probe.Space.Program/<RunAsync>d__') and '.MoveNext (Program.cs line ' in line for line in resolved)
	assert [int(line.rsplit(' line ', 1)[1].rstrip(')')) for line in resolved] == [line for _, _, line in frames]


def test_script_frame_without_its_pdb_still_names_the_method(managed_probe: tuple[Path, str, list[tuple[int, int, int]]], tmp_path: Path) -> None:
	symbols, mvid, frames = managed_probe
	assembly_only = tmp_path / 'Managed'
	assembly_only.mkdir()
	shutil.copy(symbols / 'Managed' / 'Probe.dll', assembly_only / 'Probe.dll')
	store = symbolize_stack.SymbolStore.scan([assembly_only])
	token, il_offset, _ = frames[0]

	output, _ = symbolize_stack.symbolize_text(f'- [Script] Probe!0x{token:08X}+IL_0x{il_offset:X}\nModules:\n- Probe {mvid}\n', store, None)

	assert output.splitlines()[0] == '- [Script] Probe.Space.Outer/Inner.Fail'
