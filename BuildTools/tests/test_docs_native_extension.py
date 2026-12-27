from __future__ import annotations

import copy
import io
import json
import re
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path


ENGINE_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ENGINE_ROOT / "BuildTools"))

import docs_native_extension  # noqa: E402
import docs_localization  # noqa: E402


def _manifest() -> dict[str, object]:
    return json.loads((ENGINE_ROOT / docs_native_extension.DEFAULT_MANIFEST).read_text(encoding="utf-8"))


def _write_fixture(root: Path, manifest: dict[str, object]) -> None:
    manifest_path = root / docs_native_extension.DEFAULT_MANIFEST
    manifest_path.parent.mkdir(parents=True, exist_ok=True)
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    translation_catalog = root / "Docs/description-translations.ru.json"
    translation_catalog.parent.mkdir(parents=True, exist_ok=True)
    translation_catalog.write_text(
        json.dumps(
            {
                "schema_version": 1,
                "source_locale": "en",
                "target_locale": "ru",
                "enforcement": "registered-translations-current",
                "domains": {},
            },
            indent=2,
        )
        + "\n",
        encoding="utf-8",
    )

    project_interface_path = root / docs_native_extension.DEFAULT_PROJECT_INTERFACE
    project_interface_path.parent.mkdir(parents=True, exist_ok=True)
    project_interface_path.write_text(
        (ENGINE_ROOT / docs_native_extension.DEFAULT_PROJECT_INTERFACE).read_text(encoding="utf-8"),
        encoding="utf-8",
    )
    codegen_path = root / manifest["registration"]["codegen_parser"]
    codegen_path.parent.mkdir(parents=True, exist_ok=True)
    codegen_path.write_text("# fixture codegen\n", encoding="utf-8")

    call_site_hooks: dict[str, list[str]] = {}
    for hook in manifest["hooks"]:
        for call_site in hook["call_sites"]:
            call_site_hooks.setdefault(call_site, []).append(hook["name"])
    for call_site, hook_names in call_site_hooks.items():
        path = root / call_site
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("\n".join(hook_names) + "\n", encoding="utf-8")


class DocumentationNativeExtensionTests(unittest.TestCase):
    def test_current_model_matches_runtime_roles_hooks_and_sources(self) -> None:
        model = docs_native_extension.generate_native_extension_model(ENGINE_ROOT)

        self.assertEqual(model["schema_version"], 1)
        self.assertEqual(model["generated_by"], "BuildTools/docs_native_extension.py")
        self.assertEqual(model["scope"]["stability"], "experimental")
        self.assertEqual(model["summary"], {
            "role_count": 6,
            "hook_count": 6,
            "binding_rule_count": 6,
            "compatibility_hashed_hook_count": 5,
            "hooks_by_role": {"BAKER": 1, "CLIENT": 1, "COMMON": 3, "SERVER": 1},
        })
        self.assertEqual([role["name"] for role in model["roles"]], ["COMMON", "SERVER", "CLIENT", "MAPPER", "BAKER", "TESTS"])
        roles = {role["name"]: role for role in model["roles"]}
        self.assertEqual(
            roles["COMMON"]["consumers"],
            ["client", "server", "mapper", "baker", "animation-viewer", "geometry-viewer", "particle-viewer", "ascompiler", "tests"],
        )
        self.assertEqual(
            roles["CLIENT"]["consumers"],
            ["client", "server", "mapper", "baker", "animation-viewer", "geometry-viewer", "particle-viewer", "ascompiler", "tests"],
        )
        self.assertEqual(
            roles["BAKER"]["consumers"],
            ["mapper", "baker", "animation-viewer", "geometry-viewer", "particle-viewer", "ascompiler", "tests"],
        )
        self.assertNotIn("EditorLib", roles["BAKER"]["description"])
        self.assertEqual(model["hooks"][0]["id"], "native-extension.hook.ApplicationInitHook")
        self.assertEqual(model["hooks"][-1]["name"], "SetupBakersHook")

        identities = [
            entry["id"]
            for key in ("roles", "hooks", "binding_rules")
            for entry in model[key]
        ]
        self.assertEqual(len(identities), len(set(identities)))

    def test_manifest_validation_rejects_duplicate_role_and_unknown_hook_role(self) -> None:
        cases = []
        duplicate_role = _manifest()
        duplicate_role["roles"][1]["name"] = duplicate_role["roles"][0]["name"]
        cases.append((duplicate_role, "duplicate native extension role identity"))

        unknown_hook_role = _manifest()
        unknown_hook_role["hooks"][0]["role"] = "EDITOR"
        cases.append((unknown_hook_role, "unknown role EDITOR"))

        for manifest, expected in cases:
            with self.subTest(expected=expected), tempfile.TemporaryDirectory() as temp_dir:
                root = Path(temp_dir)
                _write_fixture(root, manifest)
                with self.assertRaisesRegex(ValueError, expected):
                    docs_native_extension.generate_native_extension_model(root)

    def test_manifest_validation_rejects_project_role_and_call_site_drift(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            manifest = _manifest()
            _write_fixture(root, manifest)

            project_interface_path = root / docs_native_extension.DEFAULT_PROJECT_INTERFACE
            project_interface = json.loads(project_interface_path.read_text(encoding="utf-8"))
            helper = next(entry for entry in project_interface["helpers"] if entry["name"] == "AddEngineSources")
            helper["allowed_roles"].pop()
            project_interface_path.write_text(json.dumps(project_interface), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "roles differ from ProjectInterface"):
                docs_native_extension.generate_native_extension_model(root)

            _write_fixture(root, manifest)
            first_call_site = root / manifest["hooks"][0]["call_sites"][0]
            first_call_site.write_text("missing hook\n", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "call site does not reference"):
                docs_native_extension.generate_native_extension_model(root)

    def test_reference_pages_are_deterministic_escaped_and_cover_every_id(self) -> None:
        model = docs_native_extension.generate_native_extension_model(ENGINE_ROOT)
        pages = docs_native_extension.generate_reference_pages(model)

        self.assertEqual(tuple(sorted(pages)), tuple(sorted(docs_native_extension.OUTPUT_PATHS)))
        self.assertEqual(pages, docs_native_extension.generate_reference_pages(copy.deepcopy(model)))
        combined = "\n".join(pages.values())
        for key in ("roles", "hooks", "binding_rules"):
            for entry in model[key]:
                self.assertIn(entry["id"], combined)

        escaped = copy.deepcopy(model)
        escaped["binding_rules"][0]["requirement"] = "A | B {shape} <unsafe>"
        bindings = docs_native_extension.generate_reference_pages(escaped)[
            "Docs/en/reference/native-extension/bindings.md"
        ]
        self.assertIn("A &#124; B &#123;shape&#125; &lt;unsafe&gt;", bindings)

        localized = docs_native_extension.render_reference_pages(ENGINE_ROOT)
        russian_roles = localized[
            "Docs/ru/reference/native-extension/roles.md"
        ]
        self.assertIn("Авторитетный серверный код и экспорты", russian_roles)
        self.assertNotIn("Authoritative server-only code", russian_roles)
        english_roles = localized[
            "Docs/en/reference/native-extension/roles.md"
        ]
        self.assertIn(
            docs_localization.translation_metadata_line(
                "generated-native-extension-roles",
                "Docs/en/reference/native-extension/roles.md",
                docs_localization.normalized_sha256(english_roles),
            ),
            russian_roles,
        )

    def test_legacy_generated_routes_preserve_headings_and_entry_anchors(self) -> None:
        model = docs_native_extension.generate_native_extension_model(ENGINE_ROOT)
        pages = docs_native_extension.generate_reference_pages(model)

        for filename, _, _ in docs_native_extension.PAGE_DEFINITIONS:
            canonical = pages[f"Docs/en/reference/native-extension/{filename}"]
            legacy = pages[f"Docs/generated/native-extension/{filename}"]
            for heading in re.findall(r"^#{2,3} .+$", canonical, re.MULTILINE):
                self.assertIn(heading, legacy)
            for anchor in re.findall(r'<a id="([^"]+)"></a>', canonical):
                self.assertIn(f'<a id="{anchor}"></a>', legacy)
                self.assertIn(
                    f"../../en/reference/native-extension/{filename}#{anchor}",
                    legacy,
                )

    def test_manifest_owns_canonical_and_legacy_routes(self) -> None:
        documents = json.loads(
            (ENGINE_ROOT / "Docs/documentation-manifest.json").read_text(
                encoding="utf-8"
            )
        )["documents"]
        for path, document_id in (
            ("Docs/en/how-to/native-extensions.md", "native-extensions-guide"),
            (
                "Docs/en/how-to/native-extensions/project-dependencies.md",
                "project-local-dependencies",
            ),
            (
                "Docs/en/contributing/third-party/index.md",
                "third-party-maintenance",
            ),
        ):
            record = documents[path]
            self.assertEqual(
                (record["id"], record["state"], record["disposition"]),
                (document_id, "current", "retain"),
            )
        for filename, document_id, _ in docs_native_extension.PAGE_DEFINITIONS:
            canonical = documents[f"Docs/en/reference/native-extension/{filename}"]
            legacy = documents[f"Docs/generated/native-extension/{filename}"]
            self.assertEqual(
                (canonical["id"], canonical["state"], canonical["disposition"]),
                (document_id, "current", "retain"),
            )
            self.assertEqual(
                (legacy["state"], legacy["disposition"], legacy["redirect_to"]),
                ("redirect", "replace", document_id),
            )

    def test_write_check_and_stale_detection(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            _write_fixture(root, _manifest())
            output = io.StringIO()
            with redirect_stdout(output), redirect_stderr(output):
                self.assertEqual(docs_native_extension.main(["--root", str(root), "--write"]), 0)
                self.assertEqual(docs_native_extension.main(["--root", str(root), "--check"]), 0)
                stale_path = root / docs_native_extension.OUTPUT_PATHS[0]
                stale_path.write_text(stale_path.read_text(encoding="utf-8") + "stale\n", encoding="utf-8")
                self.assertEqual(docs_native_extension.main(["--root", str(root), "--check"]), 1)
            self.assertIn("missing or stale", output.getvalue())


if __name__ == "__main__":
    unittest.main()
