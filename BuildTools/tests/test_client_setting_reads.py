"""Code a player's client runs must not read settings its baked profile does not hold.

The profile of a client holds the groups of the roles Common and Client. A read of a Server or Mapper group compiles
for every application and works unpackaged, in the tests and in an embedded client: only a player gets a zero, so
nothing but this check notices it.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

import pytest


BUILDTOOLS = Path(__file__).resolve().parents[1]
SOURCE = BUILDTOOLS.parent / "Source"
sys.path.insert(0, str(BUILDTOOLS))
from native_source_audit.allocator import strip_comments_and_literals  # noqa: E402


CLIENT_CODE = ("Client/**/*", "Frontend/**/*", "Common/**/*", "Scripting/**/*", "Applications/Client*")
# Script methods of the server and of the Mapper are exported to that side alone
OTHER_SIDE_CODE = re.compile(r"Scripting/(?:Server|Mapper)\w+\.cpp")

GROUP_DECLARATION = re.compile(r"^///@ ExportSettings (\w+)\nSETTING_GROUP\((\w+),", re.MULTILINE)
CLIENT_ROLES = ("Common", "Client")

# Reads that are right although a player's client gets a zero there. The pattern is the reason: it has to match the code
# of the function, its header included, that stands before the read
GUARDED_READS = {
    ("Client/Updater.cpp", "Baking.BakeOutput"): r"Common\.Packaged \? [^;?]*$",
    ("Common/FileSystem.cpp", "Baking.BakeOutput"): r"Common\.Packaged \? [^;?]*$",
    ("Frontend/ApplicationInit.cpp", "Baking.PrebakeOnStartup"): r"if \(!settings\.Common\.Packaged && [^;]*$",
    # Called under the guard above
    ("Frontend/ApplicationInit.cpp", "Baking.BakeOutput"): r"^static void PrebakeResources\(",
    # The clients of a server without networking live in its process and take its settings
    ("Common/EngineBase.cpp", "ServerNetwork.DisableNetworking"): r"^void BaseEngine::FrameAdvance\(",
    # Only tools dress a critter from its prototype
    ("Client/CritterPreviewSprite.cpp", "Mapper.CritterLayerProperties"): r"^auto CritterPreviewSprite::GetModelLayers\(",
    # Only a server sends script patches
    ("Scripting/Managed/ManagedScriptBackend.cpp", "Baking.BakeOutput"): r"^auto ManagedScriptBackend::ReadClientScriptsImage\(",
}


def hidden_groups() -> list[str]:
    declarations = GROUP_DECLARATION.findall((SOURCE / "Common/Settings.inc").read_text(encoding="utf-8"))
    return [group for role, group in declarations if role not in CLIENT_ROLES]


def find_reads(text: str, groups: list[str]) -> list[tuple[int, str, str]]:
    """Return the line, the setting and the code of the function before each read; a bound group has no setting name."""

    code = "\n".join(strip_comments_and_literals(text))
    read = re.compile(rf"[Ss]ettings(?:\(\))?(?:->|\.)({'|'.join(groups)})\b(?:\.(\w+))?")
    reads = []

    for match in read.finditer(code):
        body = max(code.rfind("\n{\n", 0, match.start()), 0)
        function = code[max(code.rfind("\n\n", 0, body), 0):match.start()].lstrip("\n")
        setting = f"{match[1]}.{match[2]}" if match[2] else match[1]
        reads.append((code.count("\n", 0, match.start()) + 1, setting, function))

    return reads


def refuse_reads(path: str, text: str, groups: list[str], met: set[tuple[str, str]]) -> list[str]:
    refused = []

    for line, setting, function in find_reads(text, groups):
        guard = GUARDED_READS.get((path, setting))

        if guard is not None and re.search(guard, function, re.MULTILINE):
            met.add((path, setting))
        else:
            refused.append(f"{path}:{line}: {setting}")

    return refused


def test_client_code_reads_only_settings_a_client_receives() -> None:
    groups = hidden_groups()
    met: set[tuple[str, str]] = set()
    refused: list[str] = []

    for path in sorted({path for pattern in CLIENT_CODE for path in SOURCE.glob(pattern)}):
        relative = path.relative_to(SOURCE).as_posix()

        if path.suffix in (".cpp", ".h", ".inc") and not OTHER_SIDE_CODE.fullmatch(relative):
            refused += refuse_reads(relative, path.read_text(encoding="utf-8"), groups, met)

    assert not refused, "A player's client does not receive these settings:\n" + "\n".join(refused)
    assert met == GUARDED_READS.keys(), f"Guarded reads that are gone: {sorted(GUARDED_READS.keys() - met)}"


@pytest.mark.parametrize("statement, setting", [
    ("int32_t threads {_settings->Server.WorkerThreads};", "Server.WorkerThreads"),
    ("string output {GetApp()->Settings.Baking.BakeOutput};", "Baking.BakeOutput"),
    ("size_t size {_context->GetSettings()->Mapper.CritterLayerProperties.size()};", "Mapper.CritterLayerProperties"),
    ("const auto& network {settings.ServerNetwork};", "ServerNetwork"),
])
def test_every_form_of_a_read_is_refused(statement: str, setting: str) -> None:
    code = f"void Client::Probe()\n{{\n    {statement}\n}}\n"
    assert refuse_reads("Client/Client.cpp", code, hidden_groups(), set()) == [f"Client/Client.cpp:3: {setting}"]


@pytest.mark.parametrize("statement", [
    "string host {_settings->ClientNetwork.ServerHost};",
    "// Settings->Server.WorkerThreads",
    'logging::write("Settings->Server.WorkerThreads");',
])
def test_other_code_is_not_a_read(statement: str) -> None:
    assert refuse_reads("Client/Client.cpp", f"void Client::Probe()\n{{\n    {statement}\n}}\n", hidden_groups(), set()) == []


def test_a_guard_covers_its_own_read_alone() -> None:
    guarded = "    string dir {settings.Common.Packaged ? settings.Common.ResourcesPath : settings.Baking.BakeOutput};\n"
    bare = "    string output {settings.Baking.BakeOutput};\n"
    met: set[tuple[str, str]] = set()

    assert refuse_reads("Client/Updater.cpp", f"void Probe()\n{{\n{guarded}{bare}}}\n", hidden_groups(), met) == ["Client/Updater.cpp:4: Baking.BakeOutput"]
    assert met == {("Client/Updater.cpp", "Baking.BakeOutput")}
