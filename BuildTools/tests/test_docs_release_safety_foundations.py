from __future__ import annotations

import json
import unittest
from pathlib import Path


ENGINE_ROOT = Path(__file__).resolve().parents[2]
OPERATIONS_GUIDE = "Docs/en/how-to/release/operations.md"
BACKUP_GUIDE = "Docs/en/how-to/release/backup-and-recovery.md"
SECURITY_GUIDE = "Docs/en/how-to/release/security-and-secrets.md"


class ReleaseSafetyFoundationsDocumentationTests(unittest.TestCase):
    def _read(self, relative_path: str) -> str:
        return (ENGINE_ROOT / relative_path).read_text(encoding="utf-8")

    def test_windows_service_registration_and_log_locations_match_the_runbook(self) -> None:
        service = self._read("Source/Applications/ServerServiceApp.cpp")
        common = self._read("Source/Common/Common.h")
        application = self._read("Source/Frontend/ApplicationInit.cpp")
        server = self._read("Source/Server/Server.cpp")
        guide = " ".join(self._read(OPERATIONS_GUIDE).split())

        self.assertIn("wstring path {wstring(L\"\\\"\").append(buf)", service)
        self.assertIn("ServerServiceStart {\"server-service-start\"}", common)
        self.assertIn('args.GetSettingValue(CommandLineSettings::ServerServiceStart).has_value()', service)
        self.assertIn('strex(" --{}", CommandLineSettings::ServerServiceStart).to_wide_char()', service)
        self.assertIn('.append(service_start_arg)', service)
        self.assertIn('logging::to_file(fs::make_writable_path(ResolveWritableRoot(args), GetExeLogFileName())', application)
        self.assertIn('fs::make_writable_path(Settings->Common.UserWritablePath, health_file_name)', server)
        self.assertIn('fs::make_path(_healthFileName)', server)

        for marker in (
            "quoted executable path, the current command line, and `--server-service-start`",
            "`--server-service-delete` removes the registration",
            "roots the log, health file, cache, resource overlay",
            "health file uses an executable-derived name below the same writable root",
        ):
            self.assertIn(marker, guide)

    def test_backup_guide_preserves_backend_and_restore_safety_boundaries(self) -> None:
        database = self._read("Source/Server/DataBase.cpp")
        sqlite = self._read("Source/Server/DataBase-SQLite.cpp")
        guide = self._read(BACKUP_GUIDE)

        for connection in (
            'options.front() == "JSON" && !storage_dir.empty()',
            'options.front() == "DbSQLite" && !storage_dir.empty()',
            'options.front() == "Mongo" && options.size() == 3',
            'options.front() == "Memory" && options.size() == 1',
        ):
            self.assertIn(connection, database)
        self.assertIn('connection_info = strvex(connection_info).trim();', database)
        self.assertIn('string_view storage_dir {static_cast<string_view>(strvex(connection_info.substr(options.front().size())).trim())};', database)
        for provider in ("DataBaseJson", "DataBaseSQLite"):
            self.assertIn(f'{provider}::Create(db_settings, storage_dir, std::move(panic_callback))', database)
        self.assertIn('Execute("PRAGMA journal_mode = WAL"', sqlite)
        self.assertIn('Execute("PRAGMA synchronous = NORMAL"', sqlite)

        for marker in (
            "plausible size/count comparison with prior recovery points",
            "empty, explicitly allowlisted destination",
            "prove the exact destination before the first write",
            "delete a successful disposable destination only through an exact-name cleanup guard",
            "Backend integrity alone cannot prove game semantics",
        ):
            self.assertIn(marker, guide)

    def test_secret_resolution_and_redaction_limits_remain_source_backed(self) -> None:
        settings = self._read("Source/Common/Settings.cpp")
        baker = self._read("Source/Tools/ConfigBaker.cpp")
        packager = self._read("BuildTools/package.py")
        guide = self._read(SECURITY_GUIDE)

        self.assertIn('"$TARGET_ENV{"', settings)
        self.assertIn('"$TARGET_FILE{"', settings)
        self.assertIn('if (is_env || is_file || (!baking_mode && (is_target_env || is_target_file))) {', settings)
        self.assertIn('ResolveSettingValue(setting_name, string(value), config_dir, _bakingMode)', settings)
        self.assertIn('string_view value {append ? string_view(setting_value).substr(1) : setting_value};', settings)
        self.assertIn('logging::write("Unknown setting {} = {}", key, value)', baker)
        self.assertIn("ANDROID_RELEASE_STORE_PASSWORD_ENV", packager)
        self.assertIn("ANDROID_RELEASE_KEY_PASSWORD_ENV", packager)
        self.assertNotIn("resolve_build_host_config_value", packager)

        self.assertIn("target-time directives are the default for runtime secrets", guide)
        self.assertIn("Repository-secret masking is not a content scanner", guide)
        self.assertIn("unique synthetic canary", guide)

    def test_canonical_and_legacy_release_safety_routes_are_explicit(self) -> None:
        manifest = json.loads(self._read("Docs/documentation-manifest.json"))
        routes = (
            (OPERATIONS_GUIDE, "release-operations", "Docs/ReleaseOperations.md", "legacy-release-operations-route"),
            (BACKUP_GUIDE, "backup-and-recovery", "Docs/BackupAndRecovery.md", "legacy-backup-and-recovery-route"),
            (SECURITY_GUIDE, "security-and-secrets", "Docs/SecurityAndSecrets.md", "legacy-security-and-secrets-route"),
        )
        for canonical_path, document_id, legacy_path, legacy_id in routes:
            canonical = manifest["documents"][canonical_path]
            legacy = manifest["documents"][legacy_path]
            self.assertEqual(canonical["id"], document_id)
            self.assertEqual(canonical["state"], "current")
            self.assertEqual(canonical["disposition"], "retain")
            self.assertEqual(canonical["classification"]["translation"], "required")
            self.assertEqual(legacy["id"], legacy_id)
            self.assertEqual(legacy["state"], "redirect")
            self.assertEqual(legacy["disposition"], "replace")
            self.assertEqual(legacy["redirect_to"], document_id)
            self.assertFalse(legacy["classification"]["human"])

            legacy_text = self._read(legacy_path)
            self.assertIn("> Legacy route.", legacy_text)
            self.assertIn(canonical_path.removeprefix("Docs/"), legacy_text)
            russian_path = canonical_path.replace("Docs/en/", "Docs/ru/").removeprefix("Docs/")
            self.assertIn(russian_path, legacy_text)

        evidence = self._read("BuildTools/ExternalProjectEvidence.json")
        for old_path in ("Docs/ReleaseOperations.md", "Docs/BackupAndRecovery.md", "Docs/SecurityAndSecrets.md"):
            self.assertNotIn(old_path, evidence)
        for canonical_path, _, _, _ in routes:
            self.assertIn(canonical_path, evidence)


if __name__ == "__main__":
    unittest.main()
