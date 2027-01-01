"""Proof that a place marked ``FO_LTA_NO_SCRIPTS`` never has a callback that could run scripts.

The other proofs take a call of such a function object for harmless, wherever it stands, so the mark must be true for all that
ever gets there: with the declaration, with the braces around a field, with an argument, by an assignment, or by a method of a
library that changes the place.  Every callback that comes there has to have a body here that runs no scripts and does nothing
else that others would have to know, or come from another place with the same promise.  Only references and iterators that end
with the function lead to the place, and they have the promise as well: the parser refuses every pointer, and every iterator
that somebody could keep, and a function that gets a reference has to give the same promise for its parameter.
"""

from __future__ import annotations

from typing import Iterator

from native_source_audit.common import Finding
from native_source_audit.entity_lifetime_ast import ACCESSORS, CONTAINER_WRITES, CONTAINERS, COPYING, FUNCTION_OBJECTS, ITERATOR, VIEW_CLASSES
from native_source_audit.entity_lifetime_flow import Program, Unit, library_name, unwrap, walk


QUIET_CALLBACK = "ScriptsInNoScriptsCallback"
# Methods of a library that show a part of the place or put there only what they get
METHODS = ACCESSORS | CONTAINER_WRITES | {"operator=", "operator()", "operator++", "operator--", "swap", "store", "reset", "clear", "erase", "pop_back", "pop_front", "resize", "reserve"}
# Its functions that call what is there, take it away or exchange it for something else they get, and the objects made of a copy
FUNCTIONS = {"move", "forward", "swap", "safe_call", "call_once"} | FUNCTION_OBJECTS | CONTAINERS - VIEW_CLASSES - {"owning_view"}
POSITIONS = {"operator==", "operator!=", "erase", "insert", "emplace", "emplace_hint", "try_emplace"}  # What only finds a place by an iterator


def promise_findings(program: Program) -> list[Finding]:
    """Callbacks in a place with a promise that do not keep it, and uses that hide which ones may be there."""

    found: set[Finding] = set()

    for function in program.functions.values():
        unit = program.units[function["unit"]]
        settled = _settled_copies(unit, program.trees_of(function))

        for node in walk(program.trees_of(function)):
            line = node[6] if node[0] == "call" else node[4] if node[0] == "decl" else function["line"]
            messages = list(_lost(program, unit, node)) if id(node) not in settled else []

            for place, value in _given(program, unit, node):
                reason = program.loud_callback(unit, value)
                effect = f"can run scripts ({reason}); open a WorldChangeBan inside of the callback before that" if reason else next(filter(None, map(program.locks.disturbance, program.callback_calls(unit, value))), "")
                messages.extend([f"{place} is FO_LTA_NO_SCRIPTS, but the callback given to it {effect}"] if effect else ())

            found.update(Finding(function["path"], line, "error", QUIET_CALLBACK, message) for message in messages)

    return sorted(found, key=lambda item: (item.path, item.line, item.message))


def _is_copy(node) -> bool:
    """Whether a value is an iterator made of another one, which leads to the same place."""

    return isinstance(node, tuple) and node[:1] == ("call",) and node[2] == node[3] and len(node[5]) == 1 and ITERATOR.search(node[3]) is not None


def _settled_copies(unit: Unit, trees) -> set[int]:
    """The copies of iterators that get a name with a promise, or that a function gets: what happens there tells the rest."""

    nodes = walk(trees) if unit.quiet_variables & unit.iterators else ()
    owners = (node[3:4] if node[0] == "decl" and node[1] in unit.quiet_variables else node[5] if node[0] == "call" and node[2] != node[3] else () for node in nodes)
    return {id(value) for values in owners for value in values if _is_copy(value)}


def _given(program: Program, unit: Unit, node: tuple) -> Iterator[tuple[str, tuple]]:
    """The values that a node puts into places with a promise."""

    # The name of a part has no value of its own
    if node[0] == "decl" and node[1] in unit.quiet_variables and node[1] not in unit.parts:
        yield node[1].split("@")[0], node[3]
    elif node[0] == "record":
        yield from ((name, value) for name, value in node[1] if name in node[2])
    elif node[0] == "assign":
        yield from ((place, node[2]) for place in _places(program, unit, node[1]))
    if node[0] != "call":
        return

    _kind, usr, name, _parent, target, arguments, _line, _returns = node
    yield from ((f"argument {index + 1} of {name}", arguments[index]) for index in sorted(program.quiet_parameters(usr)) if index < len(arguments))

    # What a function object gets when it is called stays outside of it
    for index, place in _changed(program, unit, node) if program.is_of_library(node) and name != "operator()" else ():
        given = {-1: target, **{item: arguments[item] for item in program.callees[usr]["functions"] if 0 <= item < len(arguments)}}
        yield from ((place, value) for item, value in given.items() if item != index and value is not None)


def _lost(program: Program, unit: Unit, node: tuple) -> Iterator[str]:
    """Uses after which nobody can tell what a place with a promise has in it."""

    if node[0] == "function" and program.quiet_parameters(node[1]):
        yield f"{program.callees[node[1]]['name']} has a parameter with FO_LTA_NO_SCRIPTS, so only a call by its name shows what the parameter gets"
    if node[0] != "call":
        return

    _kind, usr, name, _parent, target, _arguments, _line, _returns = node
    is_known, quiet = not usr or program.is_of_library(node), program.quiet_parameters(usr)
    is_promised = name == "operator=" and program.quiet_place(unit, target) != ""
    is_handed_on = is_known and _hands_on(program, usr)

    for index, place in _changed(program, unit, node):
        if not is_known and index not in quiet:
            yield f"{place} is FO_LTA_NO_SCRIPTS, but {name} may put any callback there; give its parameter the same mark"
        elif is_known and not is_promised and (name not in (METHODS if index < 0 else FUNCTIONS | POSITIONS) or (index >= 0 and is_handed_on)):
            yield f"{place} is FO_LTA_NO_SCRIPTS, and nothing tells what {_written_name(node)} puts there; write it in another way"


def _hands_on(program: Program, usr: str) -> bool:
    """Whether a function of a library builds a part of its object with a constructor of the project that may change callbacks."""

    made = program.made_inside(usr) if usr in program.callees else ()
    return any(item not in program.callees or bool(program.callees[item]["lends"]) for item in made)


def _written_name(call: tuple) -> str:
    """The name of a function as the source has it: the tree gives an insertion that only copies an element another one."""

    return next((name for name, copying in COPYING.items() if copying == call[2] and f"@F@{name}" in call[1]), library_name(call))


def _changed(program: Program, unit: Unit, node: tuple) -> Iterator[tuple[int, str]]:
    """The arguments of a call, or -1 for its object, through which places with a promise may change."""

    _kind, usr, name, _parent, target, arguments, _line, _returns = node
    callee = program.callees.get(usr, {})

    if -1 in callee.get("writes", (-1,)):
        yield from ((-1, place) for place in _places(program, unit, target))

    # Nothing tells what a function behind a pointer may do with its arguments
    for index in sorted(callee.get("lends", range(len(arguments) if name == "operator()" else 0))):
        yield from ((index, place) for place in _places(program, unit, arguments[index] if index < len(arguments) else None))


def _places(program: Program, unit: Unit, place) -> set[str]:
    """The places with a promise that an expression may name."""

    node = unwrap(place)

    if not isinstance(node, tuple) or not node:
        return set()

    sides = node[2:4] if node[0] == "cond" else node[1] if node[0] == "other" else node[1:2] if node[0] == "assign" else ()
    name = program.quiet_place(unit, node)

    if node[0] == "member" and not name:
        sides = node[2:3]
    elif node[0] == "call" and (node[2] != node[3] or _is_copy(node)) and not name and (not node[1] or program.is_of_library(node)):
        # Whatever a library gives back may lead into its object
        sides = node[4:5] if node[4] is not None else node[5][:1]

    return {name}.union(*(_places(program, unit, side) for side in sides)) - {""}
