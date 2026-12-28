from __future__ import annotations

import json
import re
import unittest
from pathlib import Path


ENGINE_ROOT = Path(__file__).resolve().parents[2]


class DocumentationScriptingFoundationsTests(unittest.TestCase):
    def _read(self, relative_path: str) -> str:
        return (ENGINE_ROOT / relative_path).read_text(encoding="utf-8")

    def test_scripting_guide_tracks_current_backend_owned_core_library(self) -> None:
        guide = self._read("Docs/en/explanation/scripting-runtime/index.md")
        managed_core = ENGINE_ROOT / "Source/Scripting/Managed/CoreScripts"
        self.assertGreaterEqual(len(list(managed_core.glob("*.cs"))), 10)
        self.assertFalse(
            (ENGINE_ROOT / "Source/Scripting/AngelScript/CoreScripts").exists()
        )
        self.assertIn("Source/Scripting/Managed/CoreScripts/", guide)
        self.assertIn("AngelScript high-level library was removed", guide)
        for marker in (
            "Source/Tests/Test_AngelScriptCall.cpp",
            "Source/Tests/Test_ClientDataValidation.cpp",
            "Source/Tests/Test_EntityLifecycle.cpp",
            "Source/Tests/Test_EntitySync.cpp",
            "Source/Tests/Test_MetadataBaker.cpp",
            "Source/Tests/Test_NetBuffer.cpp",
        ):
            self.assertIn(marker, guide)

    def test_native_backend_is_documented_as_implemented_in_both_locales(self) -> None:
        hooks = self._read("Source/Server/ServerHooks.h")
        sdk = self._read("Source/Scripting/Native/Sdk/NativeScriptSdk.h")
        settings = self._read("Source/Common/Settings.inc")
        setting_names = re.findall(r"^SETTING\([^,]+(?:<[^>]*>)?, NativeScript, (\w+)", settings, flags=re.MULTILINE)
        self.assertTrue(setting_names)
        self.assertIn("CritterVisibility", hooks)

        for locale in ("en", "ru"):
            guide = self._read(f"Docs/{locale}/how-to/scripting/native-cpp.md")
            for name in setting_names:
                self.assertIn(f"`NativeScript.{name}`", guide)
            for member in (
                "AddInitFunc",
                "GetModuleState",
                "MakeScriptFunc",
                "MakeGlobalScriptFunc",
                "FindScriptFunc",
                "SetPropertyGetter",
                "AddPropertySetter",
                "AddPropertyPostSetter",
                "ReadProperties",
            ):
                self.assertIn(member, sdk)
                self.assertIn(member, guide)
            self.assertIn("FO_NATIVE_SCRIPTING_STATIC_ROLES", guide)

            for page in (
                f"Docs/{locale}/index.md",
                f"Docs/{locale}/explanation/architecture/index.md",
                f"Docs/{locale}/explanation/scripting-runtime/index.md",
                f"Docs/{locale}/explanation/scripting-runtime/choosing-a-backend.md",
                f"Docs/{locale}/how-to/scripting/managed-csharp.md",
                f"Docs/{locale}/how-to/scripting/lifecycle-and-concurrency.md",
                f"Docs/{locale}/contributing/source-tree/index.md",
                "README.md" if locale == "en" else "README.ru.md",
            ):
                text = self._read(page)
                self.assertIn("native-cpp.md", text, page)
                self.assertNotRegex(text, r"(?i)native[^.\n]{0,80}placeholder", page)

    def test_method_ownership_map_matches_every_export_file(self) -> None:
        guide = self._read("Docs/en/reference/script-api/method-ownership.md")
        documented = set(
            re.findall(
                r"^### `Source/Scripting/([^`]+ScriptMethods\.cpp)`$",
                guide,
                flags=re.MULTILINE,
            )
        )
        actual = {
            path.name
            for path in (ENGINE_ROOT / "Source/Scripting").glob("*ScriptMethods.cpp")
        }
        self.assertEqual(documented, actual)
        mapper = self._read("Source/Scripting/MapperGlobalScriptMethods.cpp")
        self.assertIn("SaveMapperScreenshot", guide)
        self.assertIn("Mapper_Game_SaveMapperScreenshot", mapper)
        self.assertNotIn("RequestMapperWindowScreenshot", guide)

    def test_remote_call_validation_precedes_cover_and_dispatch(self) -> None:
        guide = self._read("Docs/en/reference/scripting/remote-calls.md")
        server = self._read("Source/Server/Server.cpp")
        validator = self._read("Source/Common/ClientDataValidation.cpp")
        process = server[server.index("void ServerEngine::Process_RemoteCall") :]

        self.assertLess(
            process.index("ValidateInboundRemoteCallData"),
            process.index("ctx->SyncEntity(player)"),
        )
        self.assertLess(
            process.index("ctx->SyncEntity(player)"),
            process.index("HandleInboundRemoteCall"),
        )
        for marker in (
            "ValidateInboundRemoteCallData()",
            "requires complete payload consumption",
            "Source/Tests/Test_ClientDataValidation.cpp",
            "Source/Tests/Test_NetBuffer.cpp",
        ):
            self.assertIn(marker, guide)
        for marker in (
            "reader.verify_end();",
            "reader.verify_payload_count",
            "Negative collection size",
        ):
            self.assertIn(marker, validator)

    def test_manifest_owns_canonical_and_legacy_routes(self) -> None:
        manifest = json.loads(
            self._read("Docs/documentation-manifest.json")
        )["documents"]
        pairs = (
            (
                "Docs/en/explanation/scripting-runtime/index.md",
                "Docs/Scripting.md",
                "scripting-runtime",
            ),
            (
                "Docs/en/how-to/scripting/lifecycle-and-concurrency.md",
                "Docs/ScriptLifecycleAndConcurrency.md",
                "script-lifecycle-concurrency",
            ),
            (
                "Docs/en/reference/scripting/remote-calls.md",
                "Docs/RemoteCalls.md",
                "remote-calls",
            ),
            (
                "Docs/en/reference/script-api/method-ownership.md",
                "Docs/ScriptMethodsMap.md",
                "script-methods-map",
            ),
        )

        for canonical_path, legacy_path, document_id in pairs:
            canonical = manifest[canonical_path]
            legacy = manifest[legacy_path]
            self.assertEqual(canonical["id"], document_id)
            self.assertEqual(canonical["state"], "current")
            self.assertEqual(canonical["disposition"], "retain")
            self.assertEqual(legacy["state"], "redirect")
            self.assertEqual(legacy["redirect_to"], document_id)
            self.assertEqual(legacy["target"], canonical_path)


if __name__ == "__main__":
    unittest.main()
