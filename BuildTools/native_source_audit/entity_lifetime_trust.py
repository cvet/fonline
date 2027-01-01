"""What stands below the proofs: code that they take at its word, and references that the code counts by hand.

The proofs rely on a few functions that arrange something for all others, such as the one that gives every script a scope of
its own for locks, and on the modules that implement locks and bans.  Each of them says so itself: ``FO_LTA_TRUSTED`` stands
at its definition and names the assumption that it makes true, one of ``ASSUMPTIONS``.  A class with the mark speaks for its
header and its source.  People have read this code, and only people can do it again, so the mark ends with a print of the
text without comments and spaces: whoever changes the code hears of it.  An assumption that nothing makes true is a finding.

A counted handle gives its reference back by itself, and no proof follows a reference that the code counts by hand.  Only a
script language leaves no other way, because it counts its references itself, so its backend hands them over and takes them
back through two functions that arrange ``HANDED_OVER``.  Every other place is a finding.
"""

from __future__ import annotations

import hashlib
import re
from typing import Callable, Iterable, Iterator, NamedTuple

from native_source_audit.common import Finding
from native_source_audit.entity_lifetime_ast import HANDED_OVER
from native_source_audit.entity_lifetime_flow import Program, returned_values, walk
from native_source_audit.entity_lifetime_locks import is_followed_path


HAND_COUNTED = "HandCountedEntity"
HANDED_ELSEWHERE = "ReferenceHandedOutsideBackend"
UNREVIEWED = "UnreviewedTrustedCode"
UNFOUNDED = "AssumptionWithoutCode"
MARK = "FO_LTA_TRUSTED"
MARK_IN_TEXT = re.compile(rf"\b{MARK}\((\w+)[^)]*\)")
COMMENTS_AND_SPACES = re.compile(r"//[^\n]*|\s+")
BACKEND = re.compile(r"(?:^|/)Source/Scripting/\w+/[^/]+$")
LINES = {"call": 6, "decl": 4, "expr": 2, "ret": 2}  # Where a node has its line

# What the proofs take for true
ASSUMPTIONS = {
    "LifeGoesForward": "an entity goes from life to its end and never back, and both questions about it tell where it is",
    "AccessIsChecked": "it throws unless this thread holds the entity",
    "AccessAndLifeAreChecked": "it throws unless this thread holds the entity, and for an entity that has ended",
    "EndedIsDetached": "an entity that has ended has no holder, holds nobody and is linked to nobody",
    "CountKeepsMemory": "a counted reference keeps its entity in memory, and the last one that goes frees it once",
    "ScriptHandlesKeepOne": "the references of a script language keep one counted reference together, from the first of them to the last",
    HANDED_OVER: "a script language gives each reference that it was handed back once",
    "ScriptsGiveLiving": "no script gives an entity that has ended to a native function, unless that one accepts it",
    "ReceiverIsHeld": "a script calls a method of an entity, or fires one of its events, only while it holds its lock",
    "ScriptDestructorIsQuiet": "the destructor of a script class changes neither the world nor the locks",
    "BanStopsChanges": "scripts below a ban can neither change which entities exist and who holds them nor give locks away",
    "LockIsExclusive": "whoever holds the lock of an entity is alone with it and with everything that has no lock of its own in it, and loses that only by a wait",
    "RetainTakesOwnLock": "it takes the own lock of an entity that is covered already",
    "ScriptLocksAreScoped": "every script takes and gives back locks in a scope of its own, so its caller keeps what it holds",
    "WorldLockIsComplete": "it locks every entity of the world and the engine",
    "PropertyHoldsGame": "the pair around an access to a property of the engine holds the Game lock",
    "HolderIsFreeToEnter": "nobody gets the lock of a holder while others hold what is in it",
    "CustomSharesLock": "a custom entity has the lock of its holder",
    "LinkedLockTogether": "whoever holds the lock of a critter or of its player holds both",
    "DyingStaysOnMap": "no handler moves a critter that is being destroyed",
    "RegistryDropsGiven": "it takes the very entity that it is given out of the registry",
    "ShutdownEndsAll": "it ends every entity there is, so no list is left that could name a wrong one",
}


class Trusted(NamedTuple):
    """Code with the mark, and where its text is."""

    name: str
    path: str
    line: int
    assumption: str
    mark: str
    parts: tuple[tuple[str, int, int | None], ...]


def trust_findings(program: Program, read_lines: Callable[[str], list[str]]) -> list[Finding]:
    return [*_hand_counted(program), *_handed_elsewhere(program), *_unreviewed(program, read_lines), *_misplaced(program)]


def is_trusted(program: Program, function: dict) -> bool:
    """Whether a mark stands for the text of a function, so somebody reads every change of it."""

    return function["trusted"] is not None or any(_module(function["path"]) == _module(item[0]) for item in program.trusted_classes)


def _module(path: str) -> str:
    return path.rpartition(".")[0]


# References

def _hand_counted(program: Program) -> Iterator[Finding]:
    """Every place that counts a reference of an entity without a handle."""

    for function in program.functions.values():
        if not is_followed_path(function["path"]) or _arranges(function, HANDED_OVER):
            continue

        for line in sorted(line for _node, line in _counts_by_hand(program, function)):
            message = f"{function['name']}: no proof follows the reference that is counted by hand here; keep the entity in a counted handle"
            yield Finding(function["path"], line, "error", HAND_COUNTED, message)


def _counts_by_hand(program: Program, function: dict) -> Iterator[tuple[tuple, int]]:
    """What changes the counter of an entity, or hands on a function that does, with its line."""

    # The script takes over what an export with this tag returns
    taken = {id(value) for value, _line in returned_values(function)} if function["gives_reference"] else set()
    return ((node, line) for node, line in _named_functions(program, function, program.counts_by_hand) if id(node) not in taken)


def _handed_elsewhere(program: Program) -> Iterator[Finding]:
    """Only the backend of a script language knows somebody outside who gives a reference back."""

    for function in program.functions.values():
        if not is_followed_path(function["path"]) or BACKEND.search(function["path"]) or _arranges(function, HANDED_OVER):
            continue

        for _node, line in _named_functions(program, function, program.hands_over):
            yield Finding(function["path"], line, "error", HANDED_ELSEWHERE, f"{function['name']}: only the backend of a script language hands a reference over or takes one back; keep the entity in a counted handle")


def _named_functions(program: Program, function: dict, is_wanted: Callable[[str], bool]) -> Iterator[tuple[tuple, int]]:
    """The calls of some functions in the body of another one, and the places that hand them on, with their lines."""

    trees = program.trees_of(function)
    found = [node for node in walk(trees) if node[0] in ("call", "function") and is_wanted(node[1])]
    lines: dict[int, int] = {}

    # Only what is around the name of a function has a line
    for around in walk(trees) if any(node[0] == "function" for node in found) else ():
        for node in walk(around) if around[0] in LINES else ():
            lines[id(node)] = max(lines.get(id(node), 0), around[LINES[around[0]]])

    for node in found:
        yield node, node[LINES["call"]] if node[0] == "call" else lines.get(id(node), function["line"])


# Trusted code

def _arranges(function: dict, assumption: str) -> bool:
    return function["trusted"] is not None and function["trusted"][0] == assumption


def _trusted(program: Program) -> Iterator[Trusted]:
    """All code with the mark, each text once."""

    found = {}

    for function in (*program.functions.values(), *program.templates.values()):
        if function["trusted"] is not None:
            path, line, end = place = function["path"], function["line"], function["end"]

            # An instance of a template may start behind the head of it, but there is one mark for the whole text
            if (path, end) not in found or line < found[path, end].line:
                found[path, end] = Trusted(function["name"], path, line, *function["trusted"], (place,))
    for path, line, name, assumption, mark in program.trusted_classes:
        found[path, line, name] = Trusted(name, path, line, assumption, mark, tuple((f"{_module(path)}{suffix}", 1, None) for suffix in (".h", ".cpp")))

    yield from found.values()


def _unreviewed(program: Program, read_lines: Callable[[str], list[str]]) -> Iterator[Finding]:
    """What people have to read again, because the proofs rely on it and its text is another one."""

    for item in _trusted(program):
        meaning, mark = ASSUMPTIONS.get(item.assumption), _mark(item.parts, read_lines)

        if meaning is None:
            yield Finding(item.path, item.line, "error", UNREVIEWED, f"{item.name} claims to arrange {item.assumption}, which is no assumption of the proofs; they know {', '.join(ASSUMPTIONS)}", item.name)
        elif mark != item.mark:
            message = f'{item.name} has changed since somebody has read it, and the proofs rely on it that {meaning}; if that still holds, write {MARK}({item.assumption}, "{mark}") there'
            yield Finding(item.path, item.line, "error", UNREVIEWED, message, item.name)


def _misplaced(program: Program) -> Iterator[Finding]:
    """A mark vouches for a text, and a declaration has none."""

    for declarations in program.declarations.values():
        for item in declarations.values():
            if item["trusted"] is not None and not item["definition"]:
                yield Finding(item["path"], item["line"], "error", UNREVIEWED, f"{MARK} belongs to the definition of {item['name']}, whose text it vouches for", item["name"])


def unfounded_findings(named: set[str], place: str) -> list[Finding]:
    """The assumptions that no code makes true any more; sources without a single mark are not those of the Engine."""

    missing = [item for item in ASSUMPTIONS if item not in named] if named & ASSUMPTIONS.keys() else []
    return [Finding(place, 1, "error", UNFOUNDED, f"no code has the mark {MARK}({item}, ...), but the proofs rely on it that {ASSUMPTIONS[item]}; mark what arranges it now", item) for item in missing]


def named_assumptions(text: str) -> set[str]:
    """What the marks in a source name, also those that a build leaves out."""

    return set(MARK_IN_TEXT.findall(text))


def _mark(parts: Iterable[tuple[str, int, int | None]], read_lines: Callable[[str], list[str]]) -> str:
    """What stands for the text of some code; it does not depend on the mark itself, comments, spaces, the compiler and what it leaves out."""

    texts = []

    for path, line, end in parts:
        try:
            texts.extend(read_lines(path)[line - 1:end])
        except FileNotFoundError:
            # A module has lost one of its files, which changes its text like any other change
            texts.append(path)

    return hashlib.sha1(COMMENTS_AND_SPACES.sub("", MARK_IN_TEXT.sub("", "\n".join(texts))).encode("utf-8")).hexdigest()[:8]
