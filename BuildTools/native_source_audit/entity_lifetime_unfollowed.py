"""What the audit cannot follow is a finding, because every proof would silently leave it out.

The proofs read the trees that the parser makes of the bodies.  Some code has no place in such a tree: statements that
jump, lock scopes that do not end with a block, fields whose type hides what they lead to.  The sources do without it.
Other code runs although no tree shows a call: destructors, constructors of fields, copies that the compiler writes,
iterators of a loop, default values, the operators that a library looks up for the classes that it gets, callbacks that
it runs whenever it likes.  Such a function must do nothing that the code around it would have to know.
"""

from __future__ import annotations

import re
from collections import defaultdict
from typing import Iterable, Iterator

from native_source_audit.common import Finding
from native_source_audit.entity_lifetime_ast import ALGORITHM, CONTAINERS, COUNTING_METHODS, FACTORIES, FUNCTION_OBJECTS, LENT, NO_FIELD, NO_LOCK, RUN_AT_ONCE, open_fields
from native_source_audit.entity_lifetime_callbacks import CONTAINER_WRITES, JOBS, ORDERED, SAME_VALUE, orders_of
from native_source_audit.entity_lifetime_flow import CLASS_NAME, COMPARISON, SCOPE_GUARDS, THIS, Program, Unit, library_name, unwrap, walk
from native_source_audit.entity_lifetime_locks import is_followed_path
from native_source_audit.entity_lifetime_memory import unheld_field


UNFOLLOWED_CODE = "UnfollowedEntityCode"
# Views that call their function while somebody goes through them, and iterators that put into a list whatever they are given
LAZY_VIEWS = {"filter", "take_while", "drop_while", "chunk_by"}
INSERTERS = {"back_inserter", "front_inserter", "inserter"}
REFERENCES = {"forward_as_tuple", "ref", "tie"}  # What leads to variables without a name that a proof could follow
# Library functions that run a callback at once, start work of its own with it, pass it on or do nothing with it, and those that tell AngelScript which functions its scripts may call
KNOWN_RUNNERS = RUN_AT_ONCE | JOBS | SCOPE_GUARDS | SAME_VALUE | CONTAINER_WRITES | CONTAINERS | FACTORIES | {"operator=", "swap", "store", "ignore_unused", "asFunctionPtr", "Convert"}
TEMPLATE_ARGUMENTS = re.compile(r"<[^<>]*>")


def unfollowed_findings(program: Program, partial: bool) -> Iterable[Finding]:
    settled = {(path, line) for path, line, _name in program.clear_fields}
    behind: dict[tuple, set[str]] = defaultdict(set)
    told = {place[2] for place in program.unheld_fields}

    # Nothing protects what an entity takes from a base without the mark
    for path, line, name, *way in sorted(program.open_ways):
        open_data = behind[path, line, f"of a base of {name}" if way[-1] == NO_LOCK else f"behind {name}"]

        for field in sorted(open_fields(program.open_classes, *way)):
            if not field.startswith(LENT):
                open_data.add(field)
            elif is_followed_path(path) and not (told | open_data) & {name, field := field.removeprefix(LENT), f"{name} ({field})"}:
                # The file that has the entity does not know what this object names
                yield unheld_field(path, line, f"{name} ({field})", "nobody counts it")

    opaque = {(path, line, name) for path, line, name in program.opaque_fields if (path, line) not in settled and not behind[path, line, f"behind {name}"]}
    opaque |= {(path, line, where.removeprefix("behind ")) for (path, line, where), fields in behind.items() if fields == {NO_FIELD}}

    places = {
        *program.unread,
        *((path, line, f"the field {name}, whose type does not tell which entities it leads to") for path, line, name in opaque),
        *((path, line, f"{min(fields - {NO_FIELD})}, data {where} with neither a lock of their own nor FO_LTA_ENTITY_STORAGE") for (path, line, where), fields in behind.items() if fields - {NO_FIELD}),
    }

    for path, line, what in sorted(places):
        if is_followed_path(path):
            # Some places know a way that is right
            yield Finding(path, line, "error", UNFOLLOWED_CODE, f"no proof can follow {what}{'' if '; ' in what else '; write it in another way'}")

    # What a function does is known only with the bodies of all that it calls
    if not partial:
        yield from _unread_bodies(program)
        yield from _hidden_calls(program)
        yield from _late_changes(program)


def _unread_bodies(program: Program) -> Iterator[Finding]:
    """Functions that get entities or give them out, although no file that the audit reads shows what they do."""

    callers: dict[str, str] = {}

    for function in program.functions.values():
        if not is_followed_path(function["path"]):
            continue

        flow = program.flow(function, silent=True)

        for node in walk(program.trees_of(function)):
            if node[0] == "call" and any(flow.kind_of(item) for item in (node, node[4], *node[5])) and (unread := program.locks.unread_body(node[1])):
                callers.setdefault(unread, function["name"])

    for usr, caller in callers.items():
        item = min((entry for entry in program.declarations[usr].values() if is_followed_path(entry["path"])), key=lambda entry: (entry["path"], entry["line"]))
        message = f"no proof can follow {item['name']}, which {caller} calls for an entity: no file that the audit reads has its body; let the audit read it, or keep entities out of it"
        yield Finding(item["path"], item["line"], "error", UNFOLLOWED_CODE, message, item["name"])


def _hidden_calls(program: Program) -> Iterator[Finding]:
    """Functions that run where nothing in the source shows it, although their callers would have to know what they do."""

    told: set[str] = set()
    found = {item for usr in program.callees for item in (*program.found_by_name(usr), *program.made_inside(usr))}

    for usr, function in program.functions.items():
        is_special = function["implicit"] or _is_special(function)
        caller = "the compiler" if is_special else "a library" if usr in found or COMPARISON.search(function["name"]) is not None else ""
        effect = program.locks.effect(usr, is_copy=is_special and _is_copy(function)) if caller and is_followed_path(function["path"]) else ""

        if effect:
            told.add(usr)
            message = f"{function['name']} {effect}, but {caller} may call it where no proof sees that"
            yield Finding(function["path"], function["line"], "error", UNFOLLOWED_CODE, message, function["name"])

    for usr, declarations in program.declarations.items():
        # Nobody has read the body of this one, but a mark tells what it does
        item = min(declarations.values(), key=lambda value: (value["path"], value["line"]))

        if usr not in program.functions and item["name"].rsplit("::", 1)[-1].startswith("~") and is_followed_path(item["path"]) and program.is_marked(usr):
            told.add(usr)
            yield Finding(item["path"], item["line"], "error", UNFOLLOWED_CODE, f"{item['name']} runs scripts, but the compiler may call it where no proof sees that", item["name"])

    for path, line, usr in sorted(program.outside):
        effect = program.locks.effect(usr) if is_followed_path(path) and program.resolve(usr) not in told else ""

        if effect:
            callee = program.callees[usr]
            name = f"{callee['parent']}::{callee['name']}" if callee["parent"] else callee["name"]
            yield Finding(path, line, "error", UNFOLLOWED_CODE, f"{name} {effect}, but it is called here where no proof sees that", name)


def _late_changes(program: Program) -> Iterator[Finding]:
    """Code that changes what a function relies on where or when nothing shows it."""

    for function in program.functions.values():
        if not is_followed_path(function["path"]):
            continue

        unit, flow = program.units[function["unit"]], program.flow(function, silent=True)

        for node in walk(program.trees_of(function)):
            if node[0] != "call":
                continue
            if program.callees.get(node[1], {}).get("owner", "audited") == "audited":
                continue
            if node[2] in SCOPE_GUARDS and node[2] == node[3] and node[5] and not flow.argument_keys(node[5][0]):
                yield _late(function, node[6], f"what a {node[2]} runs, unless it is a lambda of this function")
            if (library_name(node) in LAZY_VIEWS or "@N@views@" in node[1] or node[2].endswith("_view")) and any(flow.argument_keys(item) for item in node[5]):
                yield _late(function, node[6], f"{node[2]}, which calls a lambda only when somebody goes through the view")
            if node[2] in INSERTERS and any(flow.kind_of(item) == "list" for item in node[5]):
                yield _late(function, node[6], f"what {node[2]} puts into a list of entities")
            if node[2] in REFERENCES and any(flow.kind_of(item) in ("entity", "list") for item in node[5]):
                yield _late(function, node[6], f"what somebody writes to an entity that {node[2]} leads to")
            # What a function object does with a callback is judged where the function object is made
            if (node[2] not in KNOWN_RUNNERS or _makes_ordered(node)) and ALGORITHM.match(node[3]) is None and not (node[2] == "operator()" and node[3] in FUNCTION_OBJECTS):
                for what in filter(None, (_work_of(program, unit, item) for item in node[5])):
                    yield _late(function, node[6], f"when {node[2]} runs a callback that {what}")

            # At every use of the container
            for what in filter(None, (_work_of_order(program, unit, node[5][index]) for index in sorted(orders_of(program, node)) if index < len(node[5]))):
                yield _late(function, node[6], f"when {node[2]} runs a callback that {what}")

        for key in sorted(key for key, owner in unit.owners.items() if owner is function and key in unit.kept):
            outer = {name for name in unit.captured(key) if name != THIS and flow.leads_to_entity(name)}

            for node in walk(unit.lambdas[key]["body"]):
                for name in sorted(outer & {program.variable_behind(unit, place) for place in program.changed_by(unit, node)}):
                    yield _late(function, unit.lambdas[key]["line"], f"the change of {name.split('@')[0]} by a callback that runs later")


def _work_of(program: Program, unit: Unit, value) -> str:
    """What a callback does that the code would have to know in whose middle it runs, or an empty string."""

    source = unwrap(value)

    if isinstance(source, tuple) and program.names_callback(unit, source) and not program.is_quiet(unit, source):
        return "nobody here knows"

    for call in program.callback_calls(unit, value):
        if program.is_launch(unit, call):
            return "runs scripts"
        if done := program.locks.disturbance(call):
            return done

    return ""


def _makes_ordered(node: tuple) -> bool:
    """Whether a factory, a list or an optional makes a container in place, which keeps a callback as its order or its hash."""

    made = CLASS_NAME.findall(node[1])[:1] if node[2] in FACTORIES else CLASS_NAME.findall(node[1].partition("@F@")[0])[1:] if node[2] in CONTAINER_WRITES or "@in_place" in node[1] else ()
    return not ORDERED.isdisjoint(made)


def _work_of_order(program: Program, unit: Unit, value) -> str:
    """The same for the order or the hash of a container, which may be a mere pointer to a function."""

    is_known = all(item[0] == "function" or program.named_closures(unit, item) for item in program.callbacks_in(unit, value))
    return _work_of(program, unit, value) if is_known else "nobody here knows"


def _late(function: dict, line: int, what: str) -> Finding:
    return Finding(function["path"], line, "error", UNFOLLOWED_CODE, f"no proof can follow {what}; write it in another way", function["name"])


def _is_copy(function: dict) -> bool:
    """Whether a function makes one object from another one of its class: a tree shows whose object that is, unless a container moves its elements."""

    return bool(function["parent"]) and len(function["types"]) == 1 and _names_class(function["types"][0], function["parent"])


def _is_special(function: dict) -> bool:
    """Whether the compiler calls a function by itself: a destructor, and a constructor or an assignment that needs no other value."""

    name = function["name"].rsplit("::", 1)[-1]

    if name.startswith("~") or (name in COUNTING_METHODS and not function["types"]):
        return True

    own = function["parent"] and all(_names_class(item, function["parent"]) for item in function["types"][:1]) and len(function["types"]) <= 1
    return bool(own) and (name == "operator=" or name == function["parent"])


def _names_class(spelling: str, name: str) -> bool:
    """Whether a type is a class of this name, or a reference to one, whatever the arguments of the template are."""

    while (shorter := TEMPLATE_ARGUMENTS.sub("", spelling)) != spelling:
        spelling = shorter

    return spelling.removeprefix("const ").rstrip(" &").rsplit("::", 1)[-1] == name
