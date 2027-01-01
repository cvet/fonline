"""What stands below the proofs: references that the code counts by hand, and functions that make true what the proofs rely on.

A counted handle gives its reference back by itself.  An atomic link and the boundary of a script language have no room for
one, so the code counts there by hand, and no proof follows such a reference.  Each place is a finding, and the baseline of
the audit keeps the reviewed ones with the reason why the reference comes back.

The proofs also rely on a few functions that arrange something for all others, such as the one that gives every script a
scope of its own for locks, and on the modules that implement locks and bans.  ``PROMISES`` names them with what they
arrange; together with the reviewed references it is all the code that the proofs take at its word.

People have read both, and only people can do it again.  So the code of a finding and the row of a function have a mark
that is made from the text of the function without comments and spaces: whoever changes the function hears of it.
"""

from __future__ import annotations

import hashlib
import re
from collections import defaultdict
from typing import Callable, Iterable, Iterator, NamedTuple

from native_source_audit.common import Finding, normalize_code
from native_source_audit.entity_lifetime_flow import Program, returned_values, walk
from native_source_audit.entity_lifetime_locks import is_followed_path


HAND_COUNTED = "HandCountedEntity"
CHANGED_PROMISE = "UnreviewedTrustedCode"
COMMENTS_AND_SPACES = re.compile(r"//[^\n]*|\s+")
LINES = {"call": 6, "decl": 4, "expr": 2, "ret": 2}  # Where a node has its line


class Promise(NamedTuple):
    path: str
    function: str  # Or nothing for a whole module, whose path then has no suffix
    mark: str
    meaning: str


ONLY_FORWARD = "an entity goes from life to its end and never back, and both questions about it tell where it is"
GAME_HELD = "the pair around an access to a property of the engine holds the Game lock"
RECEIVER_HELD = "a script calls a method of an entity, or fires one of its events, only while it holds its lock"
STAYS_ON_ITS_MAP = "no handler moves a critter that is being destroyed"
STAYS_IN_MEMORY = "a counted reference keeps its entity in memory, and the last one that goes frees it once"
SCRIPTS_KEEP_ONE = "the references of a script language keep one counted reference together, from the first of them to the last"
LEAVES_REGISTRY = "it takes the very entity that it is given out of the registry"

PROMISES = (
    Promise("Source/Common/WorldChangeBan", "", "e4d457b9", "scripts below a ban can neither change which entities exist and who holds them nor give locks away"),
    Promise("Source/Common/Entity.h", "Entity::IsDestroying", "65da1d46", ONLY_FORWARD),
    Promise("Source/Common/Entity.h", "Entity::IsDestroyed", "69ba0007", ONLY_FORWARD),
    Promise("Source/Common/Entity.h", "ValidateEntityAccess", "71446776", "it throws unless this thread holds the entity, and for an entity that has ended"),
    Promise("Source/Common/Entity.cpp", "Entity::MarkAsUnloading", "745adfdb", ONLY_FORWARD),
    Promise("Source/Common/Entity.cpp", "Entity::MarkAsDestroying", "43313bc7", ONLY_FORWARD),
    Promise("Source/Common/Entity.cpp", "Entity::MarkAsDestroyed", "3871501c", "an entity that has ended has no holder, holds nobody and is linked to nobody"),
    Promise("Source/Common/Entity.cpp", "Entity::AddRef", "cd9da309", STAYS_IN_MEMORY),
    Promise("Source/Common/Entity.cpp", "Entity::Release", "1bf90163", STAYS_IN_MEMORY),
    Promise("Source/Common/Entity.cpp", "Entity::TryAddRef", "36236fa6", STAYS_IN_MEMORY),
    Promise("Source/Common/Entity.cpp", "Entity::TryAddHeldScriptRef", "75d1f78a", SCRIPTS_KEEP_ONE),
    Promise("Source/Common/Entity.cpp", "Entity::TryReleaseSharedScriptRef", "bc5f7724", SCRIPTS_KEEP_ONE),
    Promise("Source/Common/Entity.cpp", "Entity::AddScriptRef", "b2211302", SCRIPTS_KEEP_ONE),
    Promise("Source/Common/Entity.cpp", "Entity::ReleaseScriptRef", "6282f847", SCRIPTS_KEEP_ONE),
    Promise("Source/Common/Entity.cpp", "Entity::TakeScriptRefs", "4cd4d674", SCRIPTS_KEEP_ONE),
    Promise("Source/Common/ScriptSystem.h", "ConvertArg", "c2dc3459", "no script gives an entity that has ended to a native function, unless that one accepts it"),
    Promise("Source/Server/EntitySync", "", "dda075da", "whoever holds the lock of an entity is alone with it and with everything that has no lock of its own in it, and loses that only by a wait"),
    Promise("Source/Server/ServerEntity.cpp", "ServerEntity::VerifyDetached", "0eaabde0", "an entity that has ended has no holder, holds nobody and is linked to nobody"),
    Promise("Source/Server/ServerEntity.cpp", "ServerEntity::ValidateAccess", "297d76fd", "it throws unless this thread holds the entity"),
    Promise("Source/Server/ServerEntity.cpp", "ServerEntity::RetainAccess", "f075f5f6", "it takes the own lock of an entity that is covered already"),
    Promise("Source/Server/ServerEntity.cpp", "ServerEntity::SetParent", "35da4936", "nobody gets the lock of a holder while others hold what is in it"),
    Promise("Source/Server/EntityManager.cpp", "EntityManager::AttachCustomEntityToHolder", "7b97b011", "a custom entity has the lock of its holder"),
    Promise("Source/Server/EntityManager.cpp", "EntityManager::DestroyAllEntities", "214bbe4f", "it ends every entity there is, so no list is left that could name a wrong one"),
    Promise("Source/Server/EntityManager.cpp", "EntityManager::UnregisterPlayer", "9d368301", LEAVES_REGISTRY),
    Promise("Source/Server/EntityManager.cpp", "EntityManager::UnregisterLocation", "892ea856", LEAVES_REGISTRY),
    Promise("Source/Server/EntityManager.cpp", "EntityManager::UnregisterMap", "d52e8faf", LEAVES_REGISTRY),
    Promise("Source/Server/EntityManager.cpp", "EntityManager::UnregisterCritter", "3a944e61", LEAVES_REGISTRY),
    Promise("Source/Server/EntityManager.cpp", "EntityManager::UnregisterItem", "e86114b5", LEAVES_REGISTRY),
    Promise("Source/Server/EntityManager.cpp", "EntityManager::UnregisterCustomEntity", "a89904fc", LEAVES_REGISTRY),
    Promise("Source/Server/EntityManager.cpp", "EntityManager::UnregisterEntity", "8ed92637", LEAVES_REGISTRY),
    Promise("Source/Server/Critter.cpp", "Critter::AttachPlayer", "98bb0815", "whoever holds the lock of a critter or of its player holds both"),
    Promise("Source/Server/Critter.cpp", "Critter::LockMapTransfers", "a2b3801d", STAYS_ON_ITS_MAP),
    Promise("Source/Server/CritterManager.cpp", "CritterManager::DestroyCritter", "16329378", STAYS_ON_ITS_MAP),
    Promise("Source/Server/Server.cpp", "ServerEngine::UnloadCritter", "5af6f5b7", STAYS_ON_ITS_MAP),
    Promise("Source/Server/Server.cpp", "ServerEngine::RunScriptContext", "f3604590", "every script takes and gives back locks in a scope of its own, so its caller keeps what it holds"),
    Promise("Source/Server/Server.cpp", "ServerEngine::SyncWholeWorld", "3b21a7f7", "it locks every entity of the world and the engine"),
    Promise("Source/Server/Server.cpp", "ServerEngine::ValidateAccess", "c2318f78", "it throws unless this thread holds the Game lock"),
    Promise("Source/Server/Server.cpp", "ServerEngine::LockForPropertyAccess", "a1bd7990", GAME_HELD),
    Promise("Source/Server/Server.cpp", "ServerEngine::UnlockForPropertyAccess", "a96d941d", GAME_HELD),
    Promise("Source/Server/Server.cpp", "ServerEngine::LockForPropertyAccessShared", "c179489f", GAME_HELD),
    Promise("Source/Server/Server.cpp", "ServerEngine::UnlockForPropertyAccessShared", "f0c47267", GAME_HELD),
    Promise("Source/Scripting/Managed/ManagedScriptBackend.cpp", "ResolveCoveredEntity", "77878089", RECEIVER_HELD),
    Promise("Source/Scripting/Managed/ManagedScriptBackend.cpp", "CallMethodThroughFrame", "81100499", RECEIVER_HELD),
    Promise("Source/Scripting/Managed/ManagedScriptBackend.cpp", "NativeCallMethodImpl", "2acb3320", RECEIVER_HELD),
    Promise("Source/Scripting/Managed/ManagedScriptBackend.cpp", "NativeFireEventImpl", "02f06d68", RECEIVER_HELD),
    Promise("Source/Scripting/Managed/ManagedScriptBackend.cpp", "NativeFireEventIndexed", "a7af4d8c", RECEIVER_HELD),
    Promise("Source/Scripting/Native/NativeScriptHost.cpp", "NativeScriptHost::CallMethod", "3bdb1c41", RECEIVER_HELD),
    Promise("Source/Scripting/Native/NativeScriptHost.cpp", "NativeScriptHost::FireEvent", "f108f764", RECEIVER_HELD),
    Promise("Source/Scripting/AngelScript/AngelScriptHelpers.cpp", "CheckScriptEntityReceiver", "281b502f", RECEIVER_HELD),
    Promise("Source/Scripting/AngelScript/AngelScriptHelpers.cpp", "CheckScriptEntityAccessAndNonDestroyed", "321d3609", RECEIVER_HELD),
    Promise("Source/Scripting/AngelScript/AngelScriptEntity.cpp", "Entity_MethodCall", "0d039fab", RECEIVER_HELD),
    Promise("Source/Scripting/AngelScript/AngelScriptEntity.cpp", "EntityEvent_Fire", "20687c7a", RECEIVER_HELD),
    Promise("Source/Scripting/AngelScript/AngelScriptEntity.cpp", "EntityEvent_Subscribe", "abb39033", RECEIVER_HELD),
    Promise("Source/Scripting/AngelScript/AngelScriptBackend.cpp", "ExecuteScriptDestructor", "6448022b", "the destructor of a script class changes neither the world nor the locks"),
)


def trust_findings(program: Program, read_lines: Callable[[str], list[str]]) -> list[Finding]:
    return [*_hand_counted(program, read_lines), *_changed_promises(program, read_lines)]


def _mark(functions: Iterable[dict], read_lines: Callable[[str], list[str]]) -> str:
    """What stands for the text of some functions; it does not depend on comments, spaces, the compiler and what it leaves out."""

    texts = []

    for function in sorted(functions, key=lambda item: item["line"]):
        try:
            texts.extend(read_lines(function["path"])[function["line"] - 1:function["end"]])
        except FileNotFoundError:
            # A module has lost one of its files, which changes its text like any other change
            texts.append(function["path"])

    return hashlib.sha1(COMMENTS_AND_SPACES.sub("", "\n".join(texts)).encode("utf-8")).hexdigest()[:8]


# References

def _hand_counted(program: Program, read_lines: Callable[[str], list[str]]) -> Iterator[Finding]:
    """Every place that counts a reference of an entity without a handle."""

    # The instances of a template have one text
    read: set[tuple[str, int, str]] = set()

    for function in program.functions.values():
        place = function["path"], function["line"], function["name"]
        lines = sorted(line for _node, line in _counts_by_hand(program, function)) if is_followed_path(function["path"]) and place not in read else []

        if not lines:
            continue

        read.add(place)
        text, mark = read_lines(function["path"]), _mark([function], read_lines)
        seen: dict[str, int] = defaultdict(int)

        for line in lines:
            code = normalize_code(text[line - 1]) if 0 < line <= len(text) else ""
            seen[code] += 1
            message = f"{function['name']}: no proof follows the reference that is counted by hand here; keep the entity in a counted handle or record why it stays"
            yield Finding(function["path"], line, "error", HAND_COUNTED, message, f"{function['name']}{f' #{seen[code]}' if seen[code] > 1 else ''} [{mark}]: {code}")


def _counts_by_hand(program: Program, function: dict) -> Iterator[tuple[tuple, int]]:
    """What changes the counter of an entity, or hands on a function that does, with its line."""

    trees = program.trees_of(function)
    # The script takes over what an export with this tag returns
    taken = {id(value) for value, _line in returned_values(function)} if function["gives_reference"] else set()
    found = [node for node in walk(trees) if node[0] in ("call", "function") and id(node) not in taken and program.counts_by_hand(node[1])]
    lines: dict[int, int] = {}

    # Only what is around the name of a function has a line
    for around in walk(trees) if any(node[0] == "function" for node in found) else ():
        for node in walk(around) if around[0] in LINES else ():
            lines[id(node)] = max(lines.get(id(node), 0), around[LINES[around[0]]])

    for node in found:
        yield node, node[LINES["call"]] if node[0] == "call" else lines.get(id(node), function["line"])


# Functions

def _changed_promises(program: Program, read_lines: Callable[[str], list[str]]) -> Iterator[Finding]:
    """What people have to read again, because the proofs rely on it and its text is another one."""

    bodies: dict[tuple[str, str], dict[int, dict]] = defaultdict(dict)

    for function in (*program.functions.values(), *program.templates.values()):
        bodies[function["path"], function["name"]][function["line"]] = function

    paths = {path for path, _name in bodies}

    for promise in PROMISES:
        name, wanted = promise.function or promise.path, promise.path if promise.function else promise.path + ".h"

        for path in sorted(item for item in paths if _is_at(item, wanted)):
            if promise.function:
                functions = list(bodies[path, promise.function].values())
            else:
                functions = [{"path": item, "line": 1, "end": None} for item in (path, path.removesuffix(".h") + ".cpp")]

            # A build may leave a function out, although its text is there
            if not functions and any(re.match(rf"\S.*\b{re.escape(name)}\(", line) and not line.rstrip().endswith(";") for line in read_lines(path)):
                continue

            mark = _mark(functions, read_lines)

            if not functions:
                message = f"{name} is gone, but the proofs rely on it that {promise.meaning}; write into PROMISES what does it now"
            elif mark != promise.mark:
                message = f"{name} has changed since somebody has read it, and the proofs rely on it that {promise.meaning}; if that still holds, write the mark {mark} into its row of PROMISES"
            else:
                continue

            # A row of the baseline speaks for the text that somebody has read, and for no other
            line, code = min((function["line"] for function in functions), default=1), f"{name} [{mark}]" if functions else name
            yield Finding(path, line, "error", CHANGED_PROMISE, message, code)


def is_promised(function: dict) -> bool:
    """Whether a mark stands for the text of a function, so somebody reads every change of it."""

    path, name = function["path"], function["name"]
    return any(_is_at(path, item.path) and name == item.function if item.function else _is_at(path.rpartition(".")[0], item.path) for item in PROMISES)


def _is_at(path: str, wanted: str) -> bool:
    return path == wanted or path.endswith("/" + wanted)
