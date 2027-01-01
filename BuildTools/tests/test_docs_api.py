from __future__ import annotations

import contextlib
import hashlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path


BUILDTOOLS_DIR = Path(__file__).resolve().parents[1]
ENGINE_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(BUILDTOOLS_DIR))
import docs_api  # noqa: E402
import docs_inventory  # noqa: E402


class DocumentationApiModelTests(unittest.TestCase):
    def test_description_omits_ide_and_linter_suppressions(self) -> None:
        self.assertEqual(
            docs_api._description(
                [
                    "ReSharper disable once CppInconsistentNaming",
                    "Describes the exported method.",
                    "NOLINTNEXTLINE(readability-identifier-naming)",
                ]
            ),
            "Describes the exported method.",
        )

    def test_overload_ids_and_source_locations_are_deterministic(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            source_path = root / "Source/Scripting/TestMethods.cpp"
            source_path.parent.mkdir(parents=True)
            source_path.write_text(
                "///@ ExportEntity Game ServerEngine ClientEngine Global\n"
                "///@ ExportMethod\n"
                "FO_SCRIPT_API bool Common_Game_IsReady(ptr<BaseEngine> engine, string_view label);\n"
                "///@ ExportMethod\n"
                "FO_SCRIPT_API bool Common_Game_IsReady(ptr<BaseEngine> engine, int32_t value = 1);\n",
                encoding="utf-8",
            )

            first_model = docs_api.generate_api_model(root)
            second_model = docs_api.generate_api_model(root)

            self.assertEqual(first_model, second_model)
            methods = [symbol for symbol in first_model["symbols"] if symbol["kind"] == "method"]
            self.assertEqual(len(methods), 2)
            self.assertEqual({symbol["family_id"] for symbol in methods}, {"script.method.common.Game.IsReady"})
            self.assertEqual(len({symbol["id"] for symbol in methods}), 2)
            self.assertTrue(all("#" in symbol["id"] for symbol in methods))
            self.assertEqual({symbol["source"]["line"] for symbol in methods}, {2, 4})
            self.assertTrue(all(symbol["stability"] == "internal" for symbol in methods))
            self.assertTrue(all(symbol["runtime_sides"] == ["server", "client", "mapper"] for symbol in methods))

    def test_ref_type_member_comments_are_preserved(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            source_path = root / "Source/Common/TestRefType.h"
            source_path.parent.mkdir(parents=True)
            source_path.write_text(
                "// Script-visible mutable sample state.\n"
                "///@ ExportRefType Common RefCounted Export = Enabled, Count, Reset\n"
                "class SampleState final : public RefCounted<SampleState>\n"
                "{\n"
                "public:\n"
                "    // Reports whether the sample is enabled.\n"
                "    bool Enabled {};\n"
                "    int32_t Count {}; // Current sample count.\n"
                "\n"
                "    // Restores the initial sample state.\n"
                "    void Reset();\n"
                "};\n",
                encoding="utf-8",
            )

            model = docs_api.generate_api_model(root)
            descriptions = {
                symbol["id"]: symbol["description"]
                for symbol in model["symbols"]
            }
            self.assertEqual(
                descriptions["script.ref-type.common.SampleState"],
                "Script-visible mutable sample state.",
            )
            self.assertEqual(
                descriptions["script.ref-field.common.SampleState.Enabled"],
                "Reports whether the sample is enabled.",
            )
            self.assertEqual(
                descriptions["script.ref-field.common.SampleState.Count"],
                "Current sample count.",
            )
            self.assertEqual(
                descriptions["script.ref-method.common.SampleState.Reset"],
                "Restores the initial sample state.",
            )

    def test_lifetime_marks_are_not_taken_for_type_names(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            source_path = root / "Source/Common/TestMarkedTypes.h"
            source_path.parent.mkdir(parents=True)
            source_path.write_text(
                "///@ ExportRefType Common RefCounted Export = Count\n"
                "class FO_LTA_ENTITY_STORAGE SampleState final : public RefCounted<SampleState>\n"
                "{\n"
                "public:\n"
                "    int32_t Count {};\n"
                "};\n",
                encoding="utf-8",
            )

            symbols = {symbol["id"] for symbol in docs_api.generate_api_model(root)["symbols"]}
            self.assertLessEqual({"script.ref-type.common.SampleState", "script.ref-field.common.SampleState.Count"}, symbols)

        lines = ["class FO_LTA_ENTITY_STORAGE SampleProperties : public Base", "{", "    ///@ ExportProperty", "    int32_t Value;"]
        self.assertEqual(docs_api.codegen.find_enclosing_property_entity(["", *lines], 3), "Sample")
        self.assertEqual(docs_api.codegen.find_enclosing_class_name(["", *lines], 3), "SampleProperties")

    def test_pre_export_comments_describe_layout_fields_without_changing_the_runtime_hash(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            source_path = root / "Source/Common/TestValueType.h"
            source_path.parent.mkdir(parents=True)
            source_path.write_text(
                "// Script-visible sample pair.\n"
                "// x: Horizontal sample component.\n"
                "// y: Vertical sample component.\n"
                "///@ ExportValueType Layout = int32-x+int32-y\n"
                "struct SamplePair\n"
                "{\n"
                "    int32_t x {};\n"
                "    int32_t y {};\n"
                "};\n",
                encoding="utf-8",
            )

            model = docs_api.generate_api_model(root)
            hash_with_docs = docs_api.codegen.compatibility_hasher.hexdigest()
            descriptions = {symbol["id"]: symbol["description"] for symbol in model["symbols"]}
            self.assertEqual(descriptions["script.value-field.SamplePair.x"], "Horizontal sample component.")
            self.assertEqual(descriptions["script.value-field.SamplePair.y"], "Vertical sample component.")
            self.assertEqual(
                next(symbol for symbol in model["symbols"] if symbol["id"] == "script.value-field.SamplePair.x")["source"]["line"],
                2,
            )
            self.assertEqual(descriptions["script.value-type.SamplePair"], "Script-visible sample pair.")

            source_path.write_text(
                "// Script-visible sample pair.\n"
                "///@ ExportValueType Layout = int32-x+int32-y\n"
                "struct SamplePair\n"
                "{\n"
                "    int32_t x {};\n"
                "    int32_t y {};\n"
                "};\n",
                encoding="utf-8",
            )
            docs_api.generate_api_model(root)
            self.assertEqual(docs_api.codegen.compatibility_hasher.hexdigest(), hash_with_docs)

            source_path.write_text(
                "// Script-visible sample pair.\n"
                "// z: Unknown component.\n"
                "///@ ExportValueType Layout = int32-x+int32-y\n"
                "struct SamplePair\n"
                "{\n"
                "    int32_t x {};\n"
                "    int32_t y {};\n"
                "};\n",
                encoding="utf-8",
            )
            with contextlib.redirect_stdout(io.StringIO()), self.assertRaisesRegex(AssertionError, "Unknown layout field SamplePair.z"):
                docs_api.generate_api_model(root)

    def test_member_comments_describe_layout_fields_without_changing_the_runtime_hash(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            source_path = root / "Source/Common/TestValueType.h"
            source_path.parent.mkdir(parents=True)
            source_path.write_text(
                "// Script-visible sample pair.\n"
                "///@ ExportValueType Layout = int32-x+int32-y+int32-z\n"
                "struct SamplePair\n"
                "{\n"
                "    int32_t x {}; // Horizontal sample component.\n"
                "    // Vertical sample component,\n"
                "    // grows downwards.\n"
                "    int32_t y {};\n"
                "    int32_t z {};\n"
                "};\n",
                encoding="utf-8",
            )

            model = docs_api.generate_api_model(root)
            hash_with_members = docs_api.codegen.compatibility_hasher.hexdigest()
            descriptions = {symbol["id"]: symbol["description"] for symbol in model["symbols"]}
            self.assertEqual(descriptions["script.value-field.SamplePair.x"], "Horizontal sample component.")
            self.assertEqual(descriptions["script.value-field.SamplePair.y"], "Vertical sample component, grows downwards.")
            self.assertEqual(descriptions["script.value-field.SamplePair.z"], "")
            sources = {symbol["id"]: symbol["source"]["line"] for symbol in model["symbols"]}
            self.assertEqual(sources["script.value-field.SamplePair.x"], 5)
            self.assertEqual(sources["script.value-field.SamplePair.y"], 6)

            source_path.write_text(
                "// Script-visible sample pair.\n"
                "///@ ExportValueType Layout = int32-x+int32-y+int32-z\n"
                "struct SamplePair\n"
                "{\n"
                "    int32_t x {};\n"
                "    int32_t y {};\n"
                "    int32_t z {};\n"
                "};\n",
                encoding="utf-8",
            )
            docs_api.generate_api_model(root)
            self.assertEqual(docs_api.codegen.compatibility_hasher.hexdigest(), hash_with_members)

            source_path.write_text(
                "// x: Horizontal sample component.\n"
                "///@ ExportValueType Layout = int32-x+int32-y+int32-z\n"
                "struct SamplePair\n"
                "{\n"
                "    int32_t x {}; // Described twice.\n"
                "    int32_t y {};\n"
                "    int32_t z {};\n"
                "};\n",
                encoding="utf-8",
            )
            with contextlib.redirect_stdout(io.StringIO()), self.assertRaisesRegex(AssertionError, "Duplicate value field documentation for SamplePair.x"):
                docs_api.generate_api_model(root)

    def test_inline_enum_comments_describe_values_without_changing_the_runtime_hash(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            source_path = root / "Source/Common/TestEnum.h"
            source_path.parent.mkdir(parents=True)
            source_path.write_text(
                "// Sample operating mode.\n"
                "///@ ExportEnum\n"
                "enum class SampleMode : uint8_t\n"
                "{\n"
                "    None = 0, // No sample mode is selected.\n"
                "\n"
                "    // A standalone note is not an enum-value description.\n"
                "    Active = 1, // Sample processing is enabled.\n"
                "    Automatic, // Automatic sample processing is enabled.\n"
                "};\n",
                encoding="utf-8",
            )

            model = docs_api.generate_api_model(root)
            hash_with_docs = docs_api.codegen.compatibility_hasher.hexdigest()
            values = {
                symbol["id"]: symbol
                for symbol in model["symbols"]
                if symbol["kind"] == "enum-value"
            }
            self.assertEqual(
                values["script.enum-value.SampleMode.None"]["description"],
                "No sample mode is selected.",
            )
            self.assertEqual(
                values["script.enum-value.SampleMode.Active"]["description"],
                "Sample processing is enabled.",
            )
            self.assertEqual(values["script.enum-value.SampleMode.None"]["source"]["line"], 5)
            self.assertEqual(values["script.enum-value.SampleMode.Active"]["source"]["line"], 8)
            self.assertEqual(values["script.enum-value.SampleMode.Automatic"]["source"]["line"], 9)
            self.assertEqual(values["script.enum-value.SampleMode.Automatic"]["value"], "2")
            self.assertEqual(values["script.enum-value.SampleMode.Automatic"]["description"],
                             "Automatic sample processing is enabled.")

            source_path.write_text(
                "// Sample operating mode.\n"
                "///@ ExportEnum\n"
                "enum class SampleMode : uint8_t\n"
                "{\n"
                "    None = 0,\n"
                "    Active = 1,\n"
                "    Automatic,\n"
                "};\n",
                encoding="utf-8",
            )
            docs_api.generate_api_model(root)
            self.assertEqual(docs_api.codegen.compatibility_hasher.hexdigest(), hash_with_docs)

    def test_pre_export_field_comments_support_aliases_and_validate_labels(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            source_path = root / "Source/Common/TestAlias.h"
            source_path.parent.mkdir(parents=True)
            source_path.write_text(
                "// Script-visible alias.\n"
                "\n"
                "// value: Stored sample value.\n"
                "///@ ExportValueType Name = SampleAlias Layout = int32-value\n"
                "using NativeAlias = SomeStrongType;\n",
                encoding="utf-8",
            )
            model = docs_api.generate_api_model(root)
            value_type = next(symbol for symbol in model["symbols"] if symbol["kind"] == "value-type")
            value_field = next(symbol for symbol in model["symbols"] if symbol["kind"] == "value-field")
            self.assertEqual(value_type["description"], "Script-visible alias.")
            self.assertEqual(value_type["native_type"], "NativeAlias")
            self.assertEqual(value_field["description"], "Stored sample value.")
            self.assertEqual(value_field["source"]["line"], 3)

            for comments, message in (
                ("// value: First value.\n// value: Second value.\n", "Duplicate value field documentation"),
                ("// value: \n", "Value field documentation comment is required"),
                ("// unknown: Unknown value.\n", "Unknown layout field SampleAlias.unknown"),
            ):
                with self.subTest(comments=comments):
                    source_path.write_text(
                        comments + "///@ ExportValueType Name = SampleAlias Layout = int32-value\n"
                        "using NativeAlias = SomeStrongType;\n",
                        encoding="utf-8",
                    )
                    with contextlib.redirect_stdout(io.StringIO()), self.assertRaisesRegex(AssertionError, message):
                        docs_api.generate_api_model(root)

    def test_settings_a_command_line_hides_are_marked(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            source_path = root / "Source/Common/Settings.inc"
            source_path.parent.mkdir(parents=True)
            source_path.write_text(
                "///@ ExportSettings Common\n"
                "SETTING_GROUP(Common, virtual BaseSettings)\n"
                'SETTING(vector<string>, Common, SecretSettingTokens, "password"); // Names that mark a credential\n'
                'SETTING(string, Common, GameName, "FOnline"); // Game name\n'
                "SETTING_GROUP_END()\n"
                "\n"
                "///@ ExportSettings Server\n"
                "SETTING_GROUP(DataBase, virtual BaseSettings)\n"
                'SETTING(string, DataBase, Storage, "Memory"); // Connection string\n'
                'SETTING(string, DataBase, ReplicaPassword, ""); // Password of the replica\n'
                "SETTING_GROUP_END()\n",
                encoding="utf-8",
            )

            settings = {
                symbol["name"]: symbol
                for symbol in docs_api.generate_api_model(root)["symbols"]
                if symbol["kind"] == "setting"
            }

            self.assertEqual(
                {name: symbol["command_line_redacted_by_default"] for name, symbol in settings.items()},
                {
                    "Common.SecretSettingTokens": False,
                    "Common.GameName": False,
                    "DataBase.Storage": True,
                    "DataBase.ReplicaPassword": True,
                },
            )
            self.assertEqual(settings["DataBase.Storage"]["redaction_rule"], "always")
            self.assertEqual(
                {symbol["redaction_rule"] for name, symbol in settings.items() if name != "DataBase.Storage"},
                {"name matches a default Common.SecretSettingTokens entry"},
            )

    def test_removed_description_tags_are_not_accepted(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            source_path = root / "Source/Common/TestRemovedTag.h"
            source_path.parent.mkdir(parents=True)
            for tag in ("EnumValueDoc", "ValueFieldDoc"):
                with self.subTest(tag=tag):
                    source_path.write_text(f"///@ {tag} Sample Entry // Rejected description.\n", encoding="utf-8")
                    output = io.StringIO()
                    with contextlib.redirect_stdout(output), self.assertRaises(SystemExit) as failure:
                        docs_api.generate_api_model(root)
                    self.assertEqual(failure.exception.code, 1)
                    self.assertIn("Invalid tag " + tag, output.getvalue())

    def test_engine_model_matches_independent_source_inventory(self) -> None:
        model = docs_api.generate_api_model(ENGINE_ROOT)
        inventory = docs_inventory.generate_inventory(ENGINE_ROOT)
        counts = model["summary"]["symbols_by_kind"]

        self.assertEqual(counts["method"], inventory["script_api"]["export_method_declarations"])
        self.assertEqual(counts["setting"], inventory["settings"]["declaration_count"])
        self.assertGreater(counts["property"], 0)
        self.assertGreater(counts["event"], 0)
        self.assertEqual(
            [symbol["id"] for symbol in model["symbols"] if symbol["kind"] == "event" and not symbol["description"]],
            [],
        )
        self.assertEqual(
            [symbol["id"] for symbol in model["symbols"] if symbol["kind"] == "property" and not symbol["description"]],
            [],
        )
        for source_path in (
            "Source/Scripting/ClientCritterScriptMethods.cpp",
            "Source/Scripting/ClientEntityScriptMethods.cpp",
            "Source/Scripting/ClientGlobalScriptMethods.cpp",
            "Source/Scripting/ClientImGuiScriptMethods.cpp",
            "Source/Scripting/ClientItemScriptMethods.cpp",
            "Source/Scripting/ClientMapScriptMethods.cpp",
            "Source/Scripting/CommonGlobalScriptMethods.cpp",
            "Source/Scripting/CommonImGuiScriptMethods.cpp",
            "Source/Scripting/MapperGlobalScriptMethods.cpp",
        ):
            with self.subTest(described_method_source=source_path):
                self.assertEqual(
                    [
                        symbol["id"]
                        for symbol in model["symbols"]
                        if symbol["kind"] == "method"
                        and symbol["source"]["path"] == source_path
                        and not symbol["description"]
                    ],
                    [],
                )
        self.assertEqual(
            [symbol["id"] for symbol in model["symbols"] if symbol["kind"] == "value-type" and not symbol["description"]],
            [],
        )
        self.assertEqual(
            [symbol["id"] for symbol in model["symbols"] if symbol["kind"] == "value-field" and not symbol["description"]],
            [],
        )
        self.assertEqual(
            [symbol["id"] for symbol in model["symbols"] if symbol["kind"] == "migration-rule" and not symbol["description"]],
            [],
        )
        self.assertEqual(
            [symbol["id"] for symbol in model["symbols"] if symbol["kind"] == "entity" and not symbol["description"]],
            [],
        )
        self.assertEqual(
            [symbol["id"] for symbol in model["symbols"] if symbol["kind"] == "enum" and not symbol["description"]],
            [],
        )
        self.assertEqual(
            [
                symbol["id"]
                for symbol in model["symbols"]
                if symbol["kind"] == "enum-value" and symbol["generated"] and not symbol["description"]
            ],
            [],
        )
        imgui_values = [
            symbol
            for symbol in model["symbols"]
            if symbol["kind"] == "enum-value" and symbol["receiver"].startswith("ImGui_")
        ]
        self.assertEqual(len(imgui_values), 303)
        self.assertEqual([symbol["id"] for symbol in imgui_values if not symbol["description"]], [])
        self.assertEqual(
            sum(symbol["source"]["path"] == "Source/Common/ImGuiExt/ImGuiStuff.h" for symbol in imgui_values),
            303,
        )
        style_alpha = next(
            symbol for symbol in imgui_values if symbol["id"] == "script.enum-value.ImGui_StyleVar.Alpha"
        )
        self.assertEqual(style_alpha["description"].rstrip("."), "Global alpha applies to everything in Dear ImGui")
        self.assertEqual(style_alpha["source"]["path"], "Source/Common/ImGuiExt/ImGuiStuff.h")
        key_codes = [
            symbol
            for symbol in model["symbols"]
            if symbol["kind"] == "enum-value" and symbol["receiver"] == "KeyCode"
        ]
        self.assertEqual(len(key_codes), 105)
        self.assertEqual([symbol["id"] for symbol in key_codes if not symbol["description"]], [])
        self.assertEqual(
            sum(symbol["source"]["path"] == "Source/Frontend/Application.h" for symbol in key_codes),
            105,
        )
        self.assertEqual(
            [symbol["id"] for symbol in model["symbols"] if not symbol["description"]],
            [],
        )
        self.assertEqual(model["summary"]["missing_description_count"], 0)
        critter_property = next(
            symbol for symbol in model["symbols"] if symbol["id"] == "script.property.Critter.MapId"
        )
        critter_property_id = next(
            symbol
            for symbol in model["symbols"]
            if symbol["id"] == "script.enum-value.CritterProperty.MapId"
        )
        self.assertEqual(critter_property_id["description"], critter_property["description"])
        self.assertEqual(critter_property_id["source"], critter_property["source"])
        for kind in ("ref-type", "ref-field", "ref-method"):
            with self.subTest(described_reference_kind=kind):
                self.assertEqual(
                    [symbol["id"] for symbol in model["symbols"] if symbol["kind"] == kind and not symbol["description"]],
                    [],
                )
        self.assertTrue(all(not Path(source).is_absolute() for source in model["metadata_source_files"]))
        self.assertEqual(model["summary"]["explicit_contract_declaration_count"], 22)
        self.assertEqual(model["summary"]["explicit_contract_symbol_count"], 2559)
        restricted_move = next(
            symbol for symbol in model["symbols"]
            if symbol["id"] == "script.method.server.Critter.MoveToHex#79813a521f715ca9"
        )
        self.assertEqual(restricted_move["runtime_sides"], ["server"])
        self.assertEqual(
            restricted_move["signature"],
            "MovingContext Critter.MoveToHex(mpos hex, int32 cut, ipos16 endHexOffset, int32 maxPathLength, "
            "int32 speed, mpos[] excludedHexes, callback(bool,Critter,Item) gagCallback)",
        )
        self.assertIn("PassOwnership", restricted_move["flags"])
        direct_hold = next(
            symbol for symbol in model["symbols"]
            if symbol["id"] == "script.method.client.Critter.HoldDirectMove"
        )
        self.assertEqual(direct_hold["runtime_sides"], ["client", "mapper"])
        self.assertEqual(direct_hold["signature"], "void Critter.HoldDirectMove()")
        self.assertNotIn("ReadOnly", direct_hold["flags"])
        signatures = {symbol["id"]: symbol["signature"] for symbol in model["symbols"]}
        for side in ("client", "server"):
            self.assertIn(
                "Item[] Critter.GetItems(hstring protoId)",
                {value for key, value in signatures.items() if key.startswith(f"script.method.{side}.Critter.GetItems#")},
            )
            for event in ("OnItemInvIn", "OnItemInvOut"):
                arguments = "Critter cr, Item item" if side == "server" else "Item item"
                self.assertEqual(signatures[f"script.event.{side}.Game.{event}"], f"event Game.{event}({arguments})")
        self.assertEqual(signatures["setting.client.Model.Quality"], "string Model.Quality = Fixed")
        trigger_policy = next(
            symbol for symbol in model["symbols"]
            if symbol["id"] == "script.property.Item.TriggerPolicy"
        )
        self.assertEqual(trigger_policy["runtime_sides"], ["server"])
        self.assertIn("Persistent", trigger_policy["flags"])
        leave_group = next(
            symbol for symbol in model["symbols"]
            if symbol["id"] == "script.method.server.Critter.LeaveOffMapGroup"
        )
        self.assertEqual(leave_group["runtime_sides"], ["server"])
        self.assertEqual(model["summary"]["default_contract_symbol_count"], 0)
        self.assertEqual(
            model["summary"]["symbols_by_stability"],
            {"experimental": 2558, "internal": 1},
        )
        transfer_state = next(
            symbol for symbol in model["symbols"]
            if symbol["id"] == "script.method.server.Critter.MapTransfersLocked"
        )
        self.assertEqual(transfer_state["flags"], ["Getter"])
        self.assertEqual(transfer_state["runtime_sides"], ["server"])
        self.assertEqual(transfer_state["return"], {"type": "bool", "nullable": False})
        debugger_symbol = next(
            symbol for symbol in model["symbols"] if symbol["id"] == "script.method.common.Game.BreakIntoDebugger"
        )
        self.assertEqual(debugger_symbol["stability"], "internal")
        self.assertTrue(debugger_symbol["contract"]["explicit"])
        experimental_symbols = [symbol for symbol in model["symbols"] if symbol["stability"] == "experimental"]
        view_refresh_ids = {
            "script.method.server.Player.RefreshViewMapVisibility",
        }
        self.assertEqual(
            {symbol["id"] for symbol in experimental_symbols if symbol["since"] == "2026.1.83-dev"},
            view_refresh_ids,
        )
        persistence_id = "script.method.server.Critter.ReleaseExplicitPersistence"
        persistence_symbol = next(symbol for symbol in experimental_symbols if symbol["id"] == persistence_id)
        self.assertEqual(persistence_symbol["since"], "2026.1.271-dev")
        self.assertEqual(persistence_symbol["contract"]["selector"], persistence_id)
        self.assertIn("preserving inherited persistence", persistence_symbol["description"])
        attachment_id = "script.method.client.Critter.GetAttachedCritterIds"
        mouse_grab_id = "script.method.client.Game.SetMouseGrab"
        preview_id = "script.method.client.Game.DrawMountedCritter3d"
        fade_id = "script.method.client.Item.CompleteFade"
        top_screen_pos_id = "script.method.client.Critter.GetTopScreenPos"
        manual_scroll_property_ids = {
            "script.property.Map.ManualScroll",
            "script.property.Map.ManualScrollSpeed",
        }
        item_anim_ids = {
            "script.method.client.Item.SetAnimSpeed",
            "script.method.client.Item.SetAnimWeight",
        }
        move_destination_ids = {
            "script.method.server.Critter.ClearMoveDestinationReservation",
            "script.method.server.Critter.ReserveMoveDestination",
            "script.method.server.Map.IsMoveDestination",
        }
        departed_map_ids = {
            "script.method.client.Critter.IsOnDepartedMap",
            "script.method.client.Game.DepartedMap",
            "script.method.client.Game.HasDepartedMap",
            "script.method.client.Game.ReleaseDepartedMap",
            "script.method.client.Map.IsDeparted",
        }
        self.assertTrue(all(symbol["since"] == "2022.1.0.wip"
                            for symbol in experimental_symbols
                            if symbol["id"] not in view_refresh_ids | manual_scroll_property_ids | item_anim_ids
                            | move_destination_ids | departed_map_ids | {persistence_id, attachment_id, mouse_grab_id, preview_id, fade_id, top_screen_pos_id}))
        self.assertTrue(all(symbol["since"] == "2026.1.205-dev"
                            for symbol in experimental_symbols if symbol["id"] in item_anim_ids))
        self.assertEqual(
            {symbol["id"] for symbol in experimental_symbols if symbol["since"] == "2026.1.215-dev"},
            move_destination_ids,
        )
        self.assertEqual(
            {symbol["id"] for symbol in experimental_symbols if symbol["since"] == "2026.1.220-dev"},
            departed_map_ids,
        )
        self.assertTrue(all(symbol["contract"]["selector"] == symbol["id"]
                            for symbol in experimental_symbols if symbol["id"] in view_refresh_ids | move_destination_ids | departed_map_ids))
        fade = next(symbol for symbol in experimental_symbols if symbol["id"] == fade_id)
        self.assertEqual(fade["since"], "2026.1.279-dev")
        self.assertEqual(fade["runtime_sides"], ["client", "mapper"])
        self.assertEqual(fade["contract"]["selector"], fade_id)
        self.assertEqual(fade["signature"], "void Item.CompleteFade()")
        top_screen_pos = next(symbol for symbol in experimental_symbols if symbol["id"] == top_screen_pos_id)
        self.assertEqual(top_screen_pos["since"], "2027.1.2-dev")
        self.assertEqual(top_screen_pos["signature"], "bool Critter.GetTopScreenPos(ipos& pos)")
        preview = next(symbol for symbol in experimental_symbols if symbol["id"] == preview_id)
        self.assertEqual(preview["since"], "2026.1.246-dev")
        self.assertEqual(preview["runtime_sides"], ["client", "mapper"])
        self.assertEqual(preview["contract"]["selector"], preview_id)
        self.assertEqual(preview["signature"],
                         "void Game.DrawMountedCritter3d(uint32 instance, hstring modelName, CritterStateAnim stateAnim, "
                         "CritterActionAnim actionAnim, int32[] layers, float32[] position, ucolor color, hstring seatBone, "
                         "hstring riderModelName, CritterStateAnim riderStateAnim, CritterActionAnim riderActionAnim, int32[] riderLayers)")
        attachment_symbol = next(symbol for symbol in experimental_symbols if symbol["id"] == attachment_id)
        self.assertEqual(attachment_symbol["since"], "2026.1.120-dev")
        self.assertEqual(attachment_symbol["signature"], "ident[] Critter.GetAttachedCritterIds()")
        self.assertEqual(attachment_symbol["contract"]["selector"], attachment_id)
        mouse_grab_symbol = next(symbol for symbol in experimental_symbols if symbol["id"] == mouse_grab_id)
        self.assertEqual(mouse_grab_symbol["since"], "2026.1.176-dev")
        self.assertEqual(mouse_grab_symbol["signature"], "void Game.SetMouseGrab(bool enable)")
        self.assertEqual(mouse_grab_symbol["runtime_sides"], ["client", "mapper"])
        self.assertEqual(mouse_grab_symbol["contract"]["selector"], mouse_grab_id)
        manual_scroll_property_symbols = {symbol["id"]: symbol for symbol in experimental_symbols
                                          if symbol["id"] in manual_scroll_property_ids}
        self.assertEqual(set(manual_scroll_property_symbols), manual_scroll_property_ids)
        self.assertTrue(all(symbol["since"] == "2026.1.180-dev" and symbol["contract"]["selector"] == symbol["id"]
                            for symbol in manual_scroll_property_symbols.values()))
        self.assertEqual(manual_scroll_property_symbols["script.property.Map.ManualScroll"]["signature"],
                         "ScrollDirection Map.ManualScroll")
        self.assertEqual(manual_scroll_property_symbols["script.property.Map.ManualScrollSpeed"]["signature"],
                         "int32 Map.ManualScrollSpeed")
        allocator_id = "script.method.common.Game.GetAllocatorStatistics"
        allocator_symbol = next(symbol for symbol in experimental_symbols if symbol["id"] == allocator_id)
        self.assertEqual(allocator_symbol["contract"]["selector"], allocator_id)
        self.assertIn("empty dictionary", allocator_symbol["description"])
        self.assertIn("whole-process memory contract", allocator_symbol["contract"]["notes"])
        self.assertTrue(all(symbol["contract"]["selector"] == "scope:native-codegen"
                            for symbol in experimental_symbols
                            if symbol["id"] not in view_refresh_ids | manual_scroll_property_ids | item_anim_ids
                            | move_destination_ids | departed_map_ids | {allocator_id, attachment_id, persistence_id, mouse_grab_id, preview_id, fade_id, top_screen_pos_id}))

    def test_view_map_contract_requires_context_and_refresh(self) -> None:
        model = json.loads(
            (ENGINE_ROOT / "Docs/generated/api.json").read_text(encoding="utf-8")
        )
        methods = {
            symbol["id"]: symbol
            for symbol in model["symbols"]
            if symbol["kind"] == "method"
        }

        view_area = methods["script.method.server.Player.ViewMapArea"]
        self.assertEqual(len(view_area["arguments"]), 4)
        self.assertEqual(
            view_area["arguments"],
            [
                {
                    "name": "map",
                    "type": "Map",
                    "nullable": False,
                    "by_reference": False,
                    "default": None,
                },
                {
                    "name": "hex",
                    "type": "mpos",
                    "nullable": False,
                    "by_reference": False,
                    "default": None,
                },
                {
                    "name": "radius",
                    "type": "int32",
                    "nullable": False,
                    "by_reference": False,
                    "default": None,
                },
                {
                    "name": "context",
                    "type": "Entity?",
                    "nullable": True,
                    "by_reference": False,
                    "default": None,
                },
            ],
        )
        self.assertEqual(
            view_area["signature"],
            "void Player.ViewMapArea(Map map, mpos hex, int32 radius, Entity? context)",
        )

        refresh_id = "script.method.server.Player.RefreshViewMapVisibility"
        self.assertIn(refresh_id, methods)
        refresh = methods[refresh_id]
        self.assertEqual(len(refresh["arguments"]), 1)
        self.assertEqual(
            refresh["arguments"],
            [
                {
                    "name": "map",
                    "type": "Map",
                    "nullable": False,
                    "by_reference": False,
                    "default": None,
                },
            ],
        )
        self.assertEqual(
            refresh["signature"],
            "void Player.RefreshViewMapVisibility(Map map)",
        )
        self.assertEqual(refresh["since"], "2026.1.83-dev")

        # Removed unpublished filter/allow-list methods must not re-enter the Player surface
        self.assertEqual(
            {
                method_id
                for method_id in methods
                if method_id.startswith("script.method.server.Player.")
            },
            {
                "script.method.server.Player.Disconnect",
                "script.method.server.Player.GetControlledCritter",
                "script.method.server.Player.GetDisconnectReason",
                "script.method.server.Player.GetHost",
                "script.method.server.Player.GetPort",
                "script.method.server.Player.GetViewMapTarget",
                "script.method.server.Player.HardDisconnect",
                "script.method.server.Player.RefreshCritterMoving",
                "script.method.server.Player.RefreshViewMapVisibility",
                "script.method.server.Player.ResetViewMap",
                "script.method.server.Player.ReturnFromViewMap",
                "script.method.server.Player.SetName",
                "script.method.server.Player.SwitchCritter",
                "script.method.server.Player.UnloadMap",
                "script.method.server.Player.ViewMap",
                "script.method.server.Player.ViewMapArea",
            },
        )

    def test_scope_contract_pins_inventory_and_allows_exact_override_without_hash_changes(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            source_path = root / "Source/Scripting/TestMethods.cpp"
            source_path.parent.mkdir(parents=True)
            source_path.write_text(
                "///@ ExportEntity Game ServerEngine ClientEngine Global\n"
                "///@ ExportMethod\n"
                "FO_SCRIPT_API bool Common_Game_IsReady(ptr<BaseEngine> engine);\n"
                "///@ ExportMethod\n"
                "FO_SCRIPT_API void Common_Game_Debug(ptr<BaseEngine> engine);\n",
                encoding="utf-8",
            )

            baseline = docs_api.generate_api_model(root)
            baseline_hash = docs_api.codegen.compatibility_hasher.hexdigest()
            symbol_ids = sorted(str(symbol["id"]) for symbol in baseline["symbols"])
            inventory_sha256 = hashlib.sha256("\n".join(symbol_ids).encode("utf-8")).hexdigest()
            contract_path = root / "Source/Common/ApiContracts.inc"
            contract_path.parent.mkdir(parents=True)

            contract_path.write_text(
                "/// Reviewed scope.\n"
                f"///@ ApiContract scope:native-codegen experimental Since=0.1.0 SymbolCount={len(symbol_ids) + 1} "
                f"InventorySha256={inventory_sha256}\n",
                encoding="utf-8",
            )
            with self.assertRaisesRegex(ValueError, "SymbolCount is stale"):
                docs_api.generate_api_model(root)

            contract_path.write_text(
                "/// Reviewed scope.\n"
                f"///@ ApiContract scope:native-codegen experimental Since=0.1.0 SymbolCount={len(symbol_ids)} "
                f"InventorySha256={'0' * 64}\n",
                encoding="utf-8",
            )
            with self.assertRaisesRegex(ValueError, "InventorySha256 is stale"):
                docs_api.generate_api_model(root)

            contract_path.write_text(
                "/// Reviewed scope.\n"
                f"///@ ApiContract scope:native-codegen experimental Since=0.1.0 SymbolCount={len(symbol_ids)} "
                f"InventorySha256={inventory_sha256}\n"
                "/// Development-only override.\n"
                "///@ ApiContract script.method.common.Game.Debug internal\n",
                encoding="utf-8",
            )
            model = docs_api.generate_api_model(root)
            classified_hash = docs_api.codegen.compatibility_hasher.hexdigest()

            self.assertEqual(classified_hash, baseline_hash)
            self.assertEqual(model["scope"]["default_stability"], "experimental")
            self.assertEqual(model["summary"]["explicit_contract_declaration_count"], 2)
            self.assertEqual(model["summary"]["explicit_contract_symbol_count"], len(symbol_ids))
            self.assertEqual(model["summary"]["default_contract_symbol_count"], 0)
            self.assertEqual(
                next(symbol for symbol in model["symbols"] if symbol["id"] == "script.method.common.Game.Debug")[
                    "stability"
                ],
                "internal",
            )
            self.assertTrue(
                all(
                    symbol["stability"] == "experimental"
                    for symbol in model["symbols"]
                    if symbol["id"] != "script.method.common.Game.Debug"
                )
            )

    def test_source_contracts_apply_to_families_and_deprecated_symbols_without_hash_changes(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            source_path = root / "Source/Scripting/TestMethods.cpp"
            source_path.parent.mkdir(parents=True)
            source_path.write_text(
                "///@ ExportEntity Game ServerEngine ClientEngine Global\n"
                "///@ ExportMethod\n"
                "FO_SCRIPT_API bool Common_Game_IsReady(ptr<BaseEngine> engine, string_view label);\n"
                "///@ ExportMethod\n"
                "FO_SCRIPT_API bool Common_Game_IsReady(ptr<BaseEngine> engine, int32_t value = 1);\n"
                "///@ ExportMethod\n"
                "FO_SCRIPT_API void Common_Game_Legacy(ptr<BaseEngine> engine);\n"
                "///@ ExportMethod\n"
                "FO_SCRIPT_API void Common_Game_Current(ptr<BaseEngine> engine);\n",
                encoding="utf-8",
            )
            example_path = root / "Docs/ContractExample.md"
            example_path.parent.mkdir(parents=True)
            example_path.write_text("# Contract example\n", encoding="utf-8")

            docs_api.generate_api_model(root)
            baseline_hash = docs_api.codegen.compatibility_hasher.hexdigest()

            contract_path = root / "Source/Common/ApiContracts.inc"
            contract_path.parent.mkdir(parents=True)
            contract_path.write_text(
                "/// Family contract.\n"
                "///@ ApiContract script.method.common.Game.IsReady experimental "
                "Since=0.1.0 Example=Docs/ContractExample.md\n"
                "///@ ApiContract script.method.common.Game.Legacy deprecated "
                "DeprecatedSince=0.2.0 Replacement=script.method.common.Game.Current Removal=1.0.0\n",
                encoding="utf-8",
            )

            model = docs_api.generate_api_model(root)
            classified_hash = docs_api.codegen.compatibility_hasher.hexdigest()
            ready_methods = [
                symbol for symbol in model["symbols"] if symbol["family_id"] == "script.method.common.Game.IsReady"
            ]
            legacy_method = next(
                symbol for symbol in model["symbols"] if symbol["id"] == "script.method.common.Game.Legacy"
            )

            self.assertEqual(classified_hash, baseline_hash)
            self.assertEqual(len(ready_methods), 2)
            self.assertTrue(all(symbol["stability"] == "experimental" for symbol in ready_methods))
            self.assertTrue(all(symbol["since"] == "0.1.0" for symbol in ready_methods))
            self.assertTrue(all(symbol["contract"]["explicit"] for symbol in ready_methods))
            self.assertEqual(ready_methods[0]["examples"], ["Docs/ContractExample.md"])
            self.assertEqual(legacy_method["stability"], "deprecated")
            self.assertEqual(
                legacy_method["deprecated"],
                {
                    "since": "0.2.0",
                    "replacement": "script.method.common.Game.Current",
                    "removal": "1.0.0",
                },
            )
            self.assertEqual(model["summary"]["explicit_contract_declaration_count"], 2)
            self.assertEqual(model["summary"]["explicit_contract_symbol_count"], 3)

    def test_unknown_contract_selector_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            source_path = root / "Source/Scripting/TestMethods.cpp"
            source_path.parent.mkdir(parents=True)
            source_path.write_text(
                "///@ ExportEntity Game ServerEngine ClientEngine Global\n"
                "///@ ApiContract script.method.common.Game.Missing internal\n",
                encoding="utf-8",
            )

            with self.assertRaisesRegex(ValueError, "selector does not match"):
                docs_api.generate_api_model(root)

    def test_rendered_model_has_stable_json_format(self) -> None:
        rendered = docs_api.render_api_model(ENGINE_ROOT)
        parsed = json.loads(rendered)

        self.assertTrue(rendered.endswith("\n"))
        self.assertEqual(parsed["schema_version"], docs_api.SCHEMA_VERSION)
        self.assertEqual(parsed["generated_by"], "BuildTools/docs_api.py")
        self.assertEqual(parsed["source_parser"], "BuildTools/codegen.py")
        self.assertEqual(parsed["scope"]["default_stability"], "experimental")
        self.assertEqual(
            parsed["summary"]["symbol_count"],
            parsed["summary"]["described_symbol_count"] + parsed["summary"]["missing_description_count"],
        )


if __name__ == "__main__":
    unittest.main()
