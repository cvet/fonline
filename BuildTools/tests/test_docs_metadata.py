from __future__ import annotations

import contextlib
import io
import json
import re
import struct
import sys
import tempfile
import unittest
from pathlib import Path


BUILDTOOLS_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BUILDTOOLS_DIR))
import docs_metadata  # noqa: E402


def _encode_metadata(sections: dict[str, list[list[str]]]) -> bytes:
    metadata_version = b"test-metadata-version"
    data = bytearray(
        struct.pack(
            "<IHH",
            docs_metadata.METADATA_FILE_MAGIC,
            docs_metadata.METADATA_FILE_VERSION,
            len(metadata_version),
        )
    )
    data.extend(metadata_version)
    data.extend(struct.pack("<H", len(sections)))
    for name, entries in sections.items():
        name_bytes = name.encode("utf-8")
        data.extend(struct.pack("<H", len(name_bytes)))
        data.extend(name_bytes)
        data.extend(struct.pack("<I", len(entries)))
        for entry in entries:
            data.extend(struct.pack("<I", len(entry)))
            for part in entry:
                part_bytes = part.encode("utf-8")
                data.extend(struct.pack("<H", len(part_bytes)))
                data.extend(part_bytes)
    return bytes(data)


def _write_metadata(root: Path, side: str, remote_calls: list[list[str]]) -> Path:
    path = root / f"Metadata.fometa-{side.lower()}"
    path.write_bytes(_encode_metadata({"Target": [[side]], "RemoteCall": remote_calls}))
    return path


class DocumentationMetadataTests(unittest.TestCase):
    def test_decoder_version_matches_engine_header(self) -> None:
        header = (BUILDTOOLS_DIR.parent / "Source/Common/MetadataRegistration.h").read_text(encoding="utf-8")
        match = re.search(r"constexpr uint16_t METADATA_FILE_VERSION \{(\d+)\};", header)
        self.assertIsNotNone(match)
        self.assertEqual(docs_metadata.METADATA_FILE_VERSION, int(match.group(1)))
        # Version 7 gave RemoteCall arguments their own limits, version 8 added the NativeScript section of library roles
        self.assertEqual(docs_metadata.METADATA_FILE_VERSION, 8)

    def test_paired_remote_calls_decode_to_deterministic_json_and_markdown(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            server_calls = [
                [
                    "CoverageCall",
                    "Coverage.fos",
                    "In",
                    "int32",
                    "",
                    "amount",
                    "0",
                    "string",
                    "?",
                    "note",
                    "1",
                    "MaxBytes",
                    "4096",
                    "string [ ]",
                    "",
                    "lines",
                    "3",
                    "MaxBytes",
                    "Coverage.MaxBytes",
                    "MaxCount",
                    "32",
                    "Item.MaxBytes",
                    "256",
                ],
                ["ClientCoverage", "Coverage.fos", "Out"],
            ]
            client_calls = [
                [
                    "CoverageCall",
                    "Coverage.fos",
                    "Out",
                    "int32",
                    "",
                    "amount",
                    "0",
                    "string",
                    "?",
                    "note",
                    "1",
                    "MaxBytes",
                    "4096",
                    "string [ ]",
                    "",
                    "lines",
                    "3",
                    "MaxBytes",
                    "Coverage.MaxBytes",
                    "MaxCount",
                    "32",
                    "Item.MaxBytes",
                    "256",
                ],
                ["ClientCoverage", "Coverage.fos", "In"],
            ]
            server_path = _write_metadata(root, "Server", server_calls)
            client_path = _write_metadata(root, "Client", client_calls)

            first = docs_metadata.generate_remote_call_model(root, [server_path, client_path])
            second = docs_metadata.generate_remote_call_model(root, [client_path, server_path])
            self.assertEqual(first, second)
            self.assertEqual(first["summary"]["remote_call_count"], 2)
            self.assertEqual(first["summary"]["paired_remote_call_count"], 2)

            server_call = next(symbol for symbol in first["symbols"] if symbol["target"] == "server")
            self.assertEqual(server_call["id"], "script.remote-call.server.CoverageCall")
            self.assertEqual(
                server_call["arguments"][1],
                {
                    "name": "note",
                    "type": "string?",
                    "nullable": True,
                    "limits": {"MaxBytes": 4096},
                },
            )
            self.assertEqual(
                server_call["arguments"][2]["limits"],
                {"MaxBytes": "Coverage.MaxBytes", "MaxCount": 32, "Item.MaxBytes": 256},
            )
            self.assertEqual(
                server_call["signature"],
                "remote server CoverageCall(int32 amount, [MaxBytes 4096] string? note, "
                "[MaxBytes Coverage.MaxBytes, MaxCount 32, Item.MaxBytes 256] string [ ] lines)",
            )
            self.assertNotIn("limits", server_call)
            self.assertEqual(server_call["handler_attribute"], "ServerRemoteCall")
            self.assertEqual(server_call["handler_attribute_syntax"], "[[ServerRemoteCall]]")
            self.assertEqual(server_call["script_backend"], "angelscript")
            self.assertEqual(
                server_call["handler_signature"],
                "void Coverage::CoverageCall(Player player, int32 amount, string? note, string [ ] lines)",
            )
            self.assertEqual(
                server_call["caller_surfaces"],
                ["Player.ServerCall.CoverageCall(int32 amount, string? note, string [ ] lines)"],
            )

            markdown = docs_metadata.render_remote_call_markdown(first)
            self.assertIn("script.remote-call.server.CoverageCall", markdown)
            self.assertIn("client/out, server/in", markdown)
            self.assertIn("MetadataBaker output", markdown)
            self.assertIn("[MaxBytes Coverage.MaxBytes, MaxCount 32, Item.MaxBytes 256] string [ ] lines", markdown)

    def test_managed_handler_display_does_not_fabricate_declaring_type_or_return(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            server_path = _write_metadata(
                root,
                "Server",
                [["ManagedCoverage", "cs", "In", "int32", "", "amount", "0"]],
            )
            client_path = _write_metadata(
                root,
                "Client",
                [["ManagedCoverage", "cs", "Out", "int32", "", "amount", "0"]],
            )

            model = docs_metadata.generate_remote_call_model(root, [server_path, client_path])
            symbol = model["symbols"][0]
            self.assertEqual(symbol["script_backend"], "managed-csharp")
            self.assertEqual(symbol["handler_attribute_syntax"], "[ServerRemoteCall]")
            self.assertEqual(symbol["handler_signature"], "ManagedCoverage(Player player, int32 amount)")

            markdown = docs_metadata.render_remote_call_markdown(model)
            self.assertIn("[ServerRemoteCall]", markdown)
            self.assertNotIn("cs::ManagedCoverage", markdown)

    def test_native_modules_bind_callbacks_and_send_to_the_correct_audience(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            server_path = _write_metadata(
                root,
                "Server",
                [
                    ["RequestInfo", "Probe.cppm", "In", "string", "", "label", "1", "MaxBytes", "128"],
                    ["InfoReady", "View.ixx", "Out"],
                ],
            )
            client_path = _write_metadata(
                root,
                "Client",
                [
                    ["RequestInfo", "Probe.cppm", "Out", "string", "", "label", "1", "MaxBytes", "128"],
                    ["InfoReady", "View.ixx", "In"],
                ],
            )

            model = docs_metadata.generate_remote_call_model(root, [server_path, client_path])
            client_call, server_call = model["symbols"]
            for symbol in (server_call, client_call):
                self.assertEqual(symbol["script_backend"], "native-cpp")
                self.assertEqual(symbol["handler_attribute"], "")
                self.assertEqual(symbol["handler_attribute_syntax"], "")
                self.assertEqual(symbol["handler_signature"], f"NativeApi::ModuleContext::Bind_{symbol['name']}(fn)")
            self.assertEqual(server_call["source_hint"], "Probe.cppm")
            self.assertEqual(server_call["signature"], "remote server RequestInfo([MaxBytes 128] string label)")
            self.assertEqual(
                server_call["caller_surfaces"],
                ["NativeApi::ModuleContext::Send_RequestInfo(target, label)"],
            )
            self.assertEqual(
                client_call["caller_surfaces"],
                [
                    "NativeApi::ModuleContext::Send_InfoReady(target)",
                    "NativeApi::ModuleContext::SendToObservers_InfoReady(critter)",
                ],
            )

            markdown = docs_metadata.render_remote_call_markdown(model)
            self.assertIn("NativeApi::ModuleContext::Bind_RequestInfo(fn)", markdown)
            self.assertIn("NativeApi::ModuleContext::SendToObservers_InfoReady(critter)", markdown)
            self.assertNotIn("<code></code>", markdown)
            self.assertNotIn("ServerRemoteCall", markdown)
            self.assertNotIn("Probe::RequestInfo", markdown)

    def test_native_identifier_spelling_matches_the_baker(self) -> None:
        baker = (BUILDTOOLS_DIR.parent / "Source/Tools/NativeScriptBaker.cpp").read_text(encoding="utf-8")
        keywords = baker.split("constexpr auto CPP_KEYWORDS {", 1)[1].split(";", 1)[0]
        self.assertEqual(docs_metadata.NATIVE_KEYWORDS, set(re.findall(r'"([a-z0-9_]+)"', keywords)))
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            for name, binding in (("class", "class_"), ("9Lives", "_9Lives"), ("A-é", "A___")):
                with self.subTest(name=name):
                    server = _write_metadata(root, "Server", [[name, "Probe.IXX", "In"]])
                    client = _write_metadata(root, "Client", [[name, "Probe.IXX", "Out"]])
                    symbol, = docs_metadata.generate_remote_call_model(root, [client, server])["symbols"]
                    self.assertEqual(symbol["handler_signature"], f"NativeApi::ModuleContext::Bind_{binding}(fn)")
                    self.assertEqual(symbol["caller_surfaces"], [f"NativeApi::ModuleContext::Send_{binding}(target)"])

    def test_native_hints_and_argument_limits_must_match_on_both_sides(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            payload = ["string", "", "label", "1", "MaxBytes"]
            server = _write_metadata(root, "Server", [["Probe", "Probe.cppm", "In", *payload, "12"]])
            for hint, limit in (("Probe.ixx", "12"), ("cs", "12"), ("Probe.cppm", "8")):
                with self.subTest(hint=hint, limit=limit):
                    client = _write_metadata(root, "Client", [["Probe", hint, "Out", *payload, limit]])
                    with self.assertRaisesRegex(docs_metadata.MetadataDecodeError, "differs between"):
                        docs_metadata.generate_remote_call_model(root, [server, client])

            for hint in ("Probe.cpp", "Probe.cppm.bak", "Scripts/Probe.ixx", "Probe.ixx.cs"):
                with self.subTest(hint=hint):
                    server = _write_metadata(root, "Server", [["Probe", hint, "In"]])
                    client = _write_metadata(root, "Client", [["Probe", hint, "Out"]])
                    with self.assertRaisesRegex(docs_metadata.MetadataDecodeError, "subsystem hint"):
                        docs_metadata.generate_remote_call_model(root, [server, client])

    def test_unknown_subsystem_hint_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            for hint in ("Coverage.Part.cs", "Probe.cpp"):
                with self.subTest(hint=hint):
                    server_path = _write_metadata(root, "Server", [["Legacy", hint, "In", "int32", "", "amount", "0"]])
                    with self.assertRaisesRegex(docs_metadata.MetadataDecodeError, "unsupported script extension"):
                        docs_metadata.generate_remote_call_model(root, [server_path], require_paired=False)

    def test_mismatched_or_unpaired_metadata_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            server_path = _write_metadata(
                root,
                "Server",
                [["CoverageCall", "Coverage.fos", "In", "string", "", "value", "1", "MaxBytes", "1024"]],
            )
            client_path = _write_metadata(
                root,
                "Client",
                [["CoverageCall", "Coverage.fos", "Out", "string", "", "value", "1", "MaxBytes", "512"]],
            )

            with self.assertRaisesRegex(docs_metadata.MetadataDecodeError, "differs between baked inputs"):
                docs_metadata.generate_remote_call_model(root, [server_path, client_path])
            with self.assertRaisesRegex(docs_metadata.MetadataDecodeError, "not paired"):
                docs_metadata.generate_remote_call_model(root, [server_path])

            partial = docs_metadata.generate_remote_call_model(root, [server_path], require_paired=False)
            self.assertEqual(partial["summary"]["paired_remote_call_count"], 0)

    def test_remote_call_argument_limits_are_required_and_validated(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            invalid_entries = [
                ["CoverageCall", "Coverage.fos"],
                ["CoverageCall", "Coverage.fos", "In", "Limits", "0", "0"],
                ["CoverageCall", "Coverage.fos", "In", "int32", "", "value"],
                ["CoverageCall", "Coverage.fos", "In", "string", "", "value", "many"],
                ["CoverageCall", "Coverage.fos", "In", "string", "", "value", "2", "MaxBytes", "8"],
                ["CoverageCall", "Coverage.fos", "In", "string", "", "value", "1", "MaxCollectionSize", "8"],
                ["CoverageCall", "Coverage.fos", "In", "string", "", "value", "2", "MaxBytes", "8", "MaxBytes", "9"],
                ["CoverageCall", "Coverage.fos", "In", "string", "", "value", "1", "MaxBytes", "0"],
                ["CoverageCall", "Coverage.fos", "In", "string", "", "value", "1", "MaxBytes", "-2"],
                ["CoverageCall", "Coverage.fos", "In", "string", "", "value", "1", "MaxBytes", "Coverage."],
            ]
            for entry in invalid_entries:
                with self.subTest(entry=entry):
                    path = _write_metadata(root, "Server", [entry])
                    with self.assertRaisesRegex(docs_metadata.MetadataDecodeError, "RemoteCall"):
                        docs_metadata.generate_remote_call_model(root, [path], require_paired=False)

    def test_decoder_rejects_truncation_trailing_bytes_and_invalid_utf8(self) -> None:
        valid = _encode_metadata({"Target": [["Server"]]})
        with self.assertRaisesRegex(docs_metadata.MetadataDecodeError, "Truncated metadata"):
            docs_metadata.decode_metadata(valid[:-1])
        with self.assertRaisesRegex(docs_metadata.MetadataDecodeError, "trailing bytes"):
            docs_metadata.decode_metadata(valid + b"x")

        header_size = struct.calcsize("<IHH") + len(b"test-metadata-version")
        invalid_utf8 = valid[:header_size] + struct.pack("<HH", 1, 1) + b"\xff" + struct.pack("<I", 0)
        with self.assertRaisesRegex(docs_metadata.MetadataDecodeError, "Invalid UTF-8"):
            docs_metadata.decode_metadata(invalid_utf8)

    def test_decoder_rejects_invalid_metadata_header(self) -> None:
        valid = _encode_metadata({"Target": [["Server"]]})
        with self.assertRaisesRegex(docs_metadata.MetadataDecodeError, "metadata file marker"):
            docs_metadata.decode_metadata(struct.pack("<I", 0) + valid[4:])
        with self.assertRaisesRegex(docs_metadata.MetadataDecodeError, "file version does not match"):
            docs_metadata.decode_metadata(
                valid[:4] + struct.pack("<H", docs_metadata.METADATA_FILE_VERSION + 1) + valid[6:]
            )
        # The previous value-carrying Setting layout is refused rather than decoded permissively
        with self.assertRaisesRegex(docs_metadata.MetadataDecodeError, "file version does not match"):
            docs_metadata.decode_metadata(valid[:4] + struct.pack("<H", 5) + valid[6:])
        with self.assertRaisesRegex(docs_metadata.MetadataDecodeError, "carries no version"):
            docs_metadata.decode_metadata(valid[:6] + struct.pack("<H", 0) + valid[8 + len(b"test-metadata-version") :])

    def test_write_and_check_round_trip(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            server_path = _write_metadata(
                root, "Server", [["CoverageCall", "Coverage.fos", "In"]]
            )
            client_path = _write_metadata(
                root, "Client", [["CoverageCall", "Coverage.fos", "Out"]]
            )
            args = [
                "--root",
                str(root),
                "--metadata",
                str(server_path),
                "--metadata",
                str(client_path),
            ]

            with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(docs_metadata.main([*args, "--write"]), 0)
                self.assertEqual(docs_metadata.main([*args, "--check"]), 0)
                output = root / docs_metadata.DEFAULT_JSON_OUTPUT
                model = json.loads(output.read_text(encoding="utf-8"))
                self.assertEqual(model["summary"]["remote_call_count"], 1)
                output.write_text("stale\n", encoding="utf-8")
                self.assertEqual(docs_metadata.main([*args, "--check"]), 1)


if __name__ == "__main__":
    unittest.main()
