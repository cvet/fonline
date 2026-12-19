from __future__ import annotations

import contextlib
import copy
import io
import json
import re
import shutil
import sys
import tempfile
import unittest
from pathlib import Path


BUILDTOOLS_DIR = Path(__file__).resolve().parents[1]
ENGINE_ROOT = BUILDTOOLS_DIR.parent
sys.path.insert(0, str(BUILDTOOLS_DIR))

import agent_client  # noqa: E402
import docs_agent_protocol  # noqa: E402
import docs_localization  # noqa: E402


class AgentProtocolDocumentationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.model = docs_agent_protocol.generate_agent_protocol_model(ENGINE_ROOT)

    def test_model_is_deterministic_and_source_backed(self) -> None:
        second = docs_agent_protocol.generate_agent_protocol_model(ENGINE_ROOT)

        self.assertEqual(self.model, second)
        self.assertEqual(self.model["schema_version"], 1)
        self.assertEqual(self.model["scope"]["stability"], "experimental")
        self.assertEqual(self.model["summary"]["method_count"], len(agent_client.METHODS))
        self.assertEqual(self.model["summary"]["error_code_count"], len(agent_client.ERROR_CODES))
        self.assertEqual(self.model["summary"]["scope_count"], len(agent_client.SCOPES))
        self.assertEqual(self.model["outputs"]["methods"], list(agent_client.METHODS))
        self.assertEqual(self.model["outputs"]["protocol_version"], "fonline-agent/1")
        self.assertEqual(self.model["outputs"]["max_line_bytes"], 1024 * 1024)

        identities = [entry["id"] for collection in docs_agent_protocol.COLLECTION_KINDS for entry in self.model[collection]]
        self.assertEqual(len(identities), len(set(identities)))

    def test_every_manifest_anchor_exists_in_engine_sources(self) -> None:
        for collection in docs_agent_protocol.COLLECTION_KINDS:
            for entry in self.model[collection]:
                for source in entry["source"]:
                    source_text = (ENGINE_ROOT / source["path"]).read_text(encoding="utf-8", errors="replace")

                    for anchor in source["anchors"]:
                        self.assertIn(anchor, source_text)

    def test_model_rejects_drift_from_the_client_and_the_native_host(self) -> None:
        manifest = json.loads((ENGINE_ROOT / docs_agent_protocol.DEFAULT_MANIFEST).read_text(encoding="utf-8"))

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)

            for relative in {docs_agent_protocol.HOST_HEADER, docs_agent_protocol.HOST_SOURCE, *self._source_paths(manifest)}:
                target = root / relative
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(ENGINE_ROOT / relative, target)

            def write_manifest(value: dict[str, object]) -> None:
                (root / docs_agent_protocol.DEFAULT_MANIFEST).parent.mkdir(parents=True, exist_ok=True)
                (root / docs_agent_protocol.DEFAULT_MANIFEST).write_text(json.dumps(value), encoding="utf-8")

            write_manifest(manifest)
            self.assertEqual(docs_agent_protocol.generate_agent_protocol_model(root)["contract_digest"], self.model["contract_digest"])

            stale_outputs = copy.deepcopy(manifest)
            stale_outputs["outputs"]["max_event_limit"] = 499
            write_manifest(stale_outputs)
            with self.assertRaisesRegex(ValueError, "outputs must match"):
                docs_agent_protocol.generate_agent_protocol_model(root)

            missing_method = copy.deepcopy(manifest)
            missing_method["methods"] = [entry for entry in missing_method["methods"] if entry["name"] != "events/read"]
            write_manifest(missing_method)
            with self.assertRaisesRegex(ValueError, "methods must document exactly"):
                docs_agent_protocol.generate_agent_protocol_model(root)

            broken_anchor = copy.deepcopy(manifest)
            broken_anchor["wire_rules"][0]["source"][0]["anchors"] = ["no such anchor text"]
            write_manifest(broken_anchor)
            with self.assertRaisesRegex(ValueError, "anchor is missing"):
                docs_agent_protocol.generate_agent_protocol_model(root)

            write_manifest(manifest)
            host_source = root / docs_agent_protocol.HOST_SOURCE
            host_source.write_text(
                host_source.read_text(encoding="utf-8").replace("AGENT_MAX_EVENT_LIMIT {500}", "AGENT_MAX_EVENT_LIMIT {400}"), encoding="utf-8"
            )
            with self.assertRaisesRegex(ValueError, "max_event_limit differs"):
                docs_agent_protocol.generate_agent_protocol_model(root)

    @staticmethod
    def _source_paths(manifest: dict[str, object]) -> set[str]:
        paths = set(manifest["sources"].values())  # type: ignore[union-attr]

        for collection in docs_agent_protocol.COLLECTION_KINDS:
            for entry in manifest[collection]:  # type: ignore[union-attr]
                paths.update(source["path"] for source in entry["source"])

        return paths

    def test_generated_pages_cover_protocol_security_and_boundaries(self) -> None:
        pages = docs_agent_protocol.render_reference_pages(ENGINE_ROOT)

        self.assertEqual(set(pages), set(docs_agent_protocol.OUTPUT_PATHS))
        self.assertEqual(pages, docs_agent_protocol.render_reference_pages(ENGINE_ROOT))
        self.assertIn("agent-protocol.wire.initialize-first", pages["Docs/en/reference/agent-protocol/wire.md"])
        self.assertIn("agent-protocol.method.events-read", pages["Docs/en/reference/agent-protocol/methods.md"])
        self.assertIn("agent-protocol.shape.endpoint-file", pages["Docs/en/reference/agent-protocol/methods.md"])
        self.assertIn("agent-protocol.event.app-audit", pages["Docs/en/reference/agent-protocol/scopes-events.md"])
        self.assertIn("FO_AGENT_INTERFACE_ROLES", pages["Docs/en/reference/agent-protocol/security.md"])
        self.assertIn("server.status", pages["Docs/en/reference/agent-protocol/integration-validation.md"])
        for language in ("en", "ru"):
            self.assertIn("client.render_scene", pages[f"Docs/{language}/reference/agent-protocol/integration-validation.md"])
        self.assertIn("Сгенерированный справочник Agent Protocol", pages["Docs/ru/reference/agent-protocol/index.md"])
        self.assertIn("Очередь заполнена", pages["Docs/ru/reference/agent-protocol/wire.md"])
        self.assertNotIn("Back pressure is explicit and retryable.", pages["Docs/ru/reference/agent-protocol/wire.md"])
        self.assertIn("Жизненный цикл операции", pages["Docs/ru/reference/agent-protocol/scopes-events.md"])

    def test_russian_pages_pin_english_hashes_and_preserve_commands(self) -> None:
        pages = docs_agent_protocol.render_reference_pages(ENGINE_ROOT)

        for (_, document_id, _), english_path, russian_path in zip(
            docs_agent_protocol.PAGE_DEFINITIONS, docs_agent_protocol.CANONICAL_OUTPUT_PATHS, docs_agent_protocol.RUSSIAN_OUTPUT_PATHS, strict=True
        ):
            english = pages[english_path]
            russian = pages[russian_path]
            marker = docs_localization.translation_metadata_line(document_id, english_path, docs_localization.normalized_sha256(english))

            self.assertIn(marker, russian)
            self.assertEqual(re.findall(r"```[^\n]*\n(.*?)```", english, re.DOTALL), re.findall(r"```[^\n]*\n(.*?)```", russian, re.DOTALL))

    def test_human_guides_route_the_protocol_and_the_gateway(self) -> None:
        guide = (ENGINE_ROOT / "Docs/en/how-to/agent-protocol.md").read_text(encoding="utf-8")
        gateway = (ENGINE_ROOT / "Docs/en/how-to/project/agent-mcp.md").read_text(encoding="utf-8")

        for heading in (
            "## What the Engine owns",
            "## What the project owns",
            "## Enable a host",
            "## Wire protocol",
            "## Operations and events",
            "## Security boundary",
            "## Validation",
            "## Maintenance",
        ):
            self.assertIn(heading, guide)

        for text in ("FO_AGENT_INTERFACE_ROLES", "Agent.Enabled", "Agent.Tokens", "server.status", "agent-host.md", "agent-mcp.md"):
            self.assertIn(text, guide)

        for text in ("## Connect an MCP client", "## Launch applications", "## Profiles", "## Project modules", "--allow-remote", "list_changed"):
            self.assertIn(text, gateway)

    def test_legacy_generated_routes_preserve_headings_and_entry_anchors(self) -> None:
        pages = docs_agent_protocol.generate_reference_pages(self.model)

        for filename, _, _ in docs_agent_protocol.PAGE_DEFINITIONS:
            canonical = pages[f"Docs/en/reference/agent-protocol/{filename}"]
            legacy = pages[f"Docs/generated/agent-protocol/{filename}"]

            for heading in re.findall(r"^#{2,3} .+$", canonical, re.MULTILINE):
                self.assertIn(heading, legacy)

            for anchor in re.findall(r'<a id="([^"]+)"></a>', canonical):
                self.assertIn(f'<a id="{anchor}"></a>', legacy)
                self.assertIn(f"../../en/reference/agent-protocol/{filename}#{anchor}", legacy)

    def test_manifest_owns_canonical_legacy_and_retired_routes(self) -> None:
        documents = json.loads((ENGINE_ROOT / "Docs/documentation-manifest.json").read_text(encoding="utf-8"))["documents"]
        guide = documents["Docs/en/how-to/agent-protocol.md"]
        gateway = documents["Docs/en/how-to/project/agent-mcp.md"]

        self.assertEqual((guide["id"], guide["state"], guide["disposition"]), ("agent-protocol-guide", "current", "retain"))
        self.assertEqual((gateway["id"], gateway["state"]), ("project-agent-mcp", "current"))

        for path, target in (
            ("Docs/AiControlProtocol.md", "agent-protocol-guide"),
            ("Docs/en/how-to/ai-control-protocol.md", "agent-protocol-guide"),
            ("Docs/en/how-to/project/ai-control-mcp.md", "project-agent-mcp"),
            ("Examples/AiControlSample/README.md", "agent-protocol-guide"),
            ("Docs/en/reference/ai-control-protocol/index.md", "generated-agent-protocol-index"),
            ("Docs/generated/ai-control-protocol/index.md", "generated-agent-protocol-index"),
        ):
            retired = documents[path]
            self.assertEqual((retired["state"], retired["disposition"], retired["redirect_to"]), ("redirect", "replace", target), path)

        for filename, document_id, _ in docs_agent_protocol.PAGE_DEFINITIONS:
            canonical = documents[f"Docs/en/reference/agent-protocol/{filename}"]
            legacy = documents[f"Docs/generated/agent-protocol/{filename}"]

            self.assertEqual((canonical["id"], canonical["state"], canonical["disposition"]), (document_id, "current", "retain"))
            self.assertEqual((legacy["state"], legacy["disposition"], legacy["redirect_to"]), ("redirect", "replace", document_id))

    def test_generated_outputs_are_current_and_ci_routes_the_domain(self) -> None:
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            result = docs_agent_protocol.main(["--root", str(ENGINE_ROOT), "--check"])

        self.assertEqual(result, 0)

        workflow = (ENGINE_ROOT / ".github/workflows/validate.yml").read_text(encoding="utf-8")
        manifest = json.loads((ENGINE_ROOT / "Docs/documentation-manifest.json").read_text(encoding="utf-8"))
        contract_diff = (ENGINE_ROOT / "BuildTools/docs_contract_diff.py").read_text(encoding="utf-8")
        document_ids = {document["id"] for document in manifest["documents"].values()}

        self.assertIn("BuildTools/tests/test_agent_protocol.py", workflow)
        self.assertIn("BuildTools/tests/test_docs_agent_protocol.py", workflow)
        self.assertIn("BuildTools/tests/test_agent_mcp.py", workflow)
        self.assertIn("BuildTools/docs_agent_protocol.py --check", workflow)
        self.assertNotIn("ai_control", workflow)
        self.assertIn("agent-protocol-guide", document_ids)
        self.assertIn("agent-sample-readme", document_ids)
        self.assertIn("generated-agent-protocol-index", document_ids)
        self.assertIn('"agent-protocol"', contract_diff)
        self.assertNotIn('"ai-control-protocol"', contract_diff)
        generated_paths = manifest["generated_artifacts"]["agent_protocol_reference"]["paths"]
        self.assertTrue(set(docs_agent_protocol.RUSSIAN_OUTPUT_PATHS).issubset(generated_paths))


if __name__ == "__main__":
    unittest.main()
