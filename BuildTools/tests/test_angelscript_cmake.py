from __future__ import annotations

import unittest
from pathlib import Path


ENGINE_ROOT = Path(__file__).resolve().parents[2]
ANGELSCRIPT_CMAKE = (
    ENGINE_ROOT
    / "ThirdParty"
    / "AngelScript"
    / "sdk"
    / "angelscript"
    / "projects"
    / "cmake"
    / "CMakeLists.txt"
)
THIRD_PARTY_STAGE = ENGINE_ROOT / "BuildTools" / "cmake" / "stages" / "ThirdParty.cmake"


class AngelScriptCMakeTests(unittest.TestCase):
    def test_assembler_sources_follow_discovered_compilers(self) -> None:
        source = ANGELSCRIPT_CMAKE.read_text(encoding="utf-8")

        self.assertIn("if(CMAKE_ASM_MASM_COMPILER_WORKS)", source)
        self.assertGreaterEqual(source.count("if(CMAKE_ASM_COMPILER_WORKS)"), 5)
        self.assertIn("../../source/as_callfunc_x64_msvc_asm.asm", source)
        self.assertGreaterEqual(source.count("message(FATAL_ERROR"), 6)
        self.assertNotIn("FATAL ERROR", source)
        self.assertGreaterEqual(source.count("(FOnline Patch)"), 3)

    def test_sdk_headers_reach_consumers_only_as_system_headers(self) -> None:
        sdk = ANGELSCRIPT_CMAKE.read_text(encoding="utf-8")
        stage = THIRD_PARTY_STAGE.read_text(encoding="utf-8")

        # The SDK itself exports the headers without SYSTEM, so the Engine has to drop that entry first
        self.assertIn("target_include_directories(${ANGELSCRIPT_LIBRARY_NAME} PUBLIC", sdk)

        cleared = stage.index('SetTargetProperty(AngelScriptCore INTERFACE_INCLUDE_DIRECTORIES "")')
        exported = stage.index("TargetIncludeDirectories(AngelScriptCore SYSTEM PUBLIC")
        self.assertLess(cleared, exported)
        self.assertNotIn("TargetIncludeDirectories(AngelScriptCore PUBLIC", stage)


if __name__ == "__main__":
    unittest.main()
