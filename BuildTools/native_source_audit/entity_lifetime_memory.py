"""Rule that whatever names an entity for longer than one call keeps the entity in memory.

The other proofs ask an entity whether it has ended, and that question needs an object to ask.  A pointer to a part of an
entity, such as its lock, its properties or one of its lists, needs that object as well.  A list of a holder or of a
neighbour loses the entity before its end, which the holder rules prove, so its mark is enough.  Every other field of an
entity, of the engine and of what they have in themselves has to count its references, and so has every callback that runs
later.  A variable that outlives every call is known to all threads, so a mutex has to guard it as well.

Only a single handle may do without a counter, in one of the forms that ``Handles`` proves: constructors alone fill it,
with the entity that its own object is a part of or with something that lives for the whole session, or it changes only
together with a counted handle of the same entity right beside it.

An object that is no entity ends as well.  A callback that runs later and only leads to one, mostly to its own ``this``,
needs a counted handle of the object beside that, unless the object has the callback in a field, is one of those that
never end, or ends the callback before any part of it goes: a step that every destructor meets joins the thread that runs
the callback, or empties the field of somebody else that keeps it.  A thread in a field alone runs on without its handle.

A client is one thread that removes its entities between two calls of scripts, so nothing of this concerns it.
"""

from __future__ import annotations

import re
from collections import defaultdict
from itertools import pairwise
from typing import Iterator, NamedTuple

from native_source_audit.common import Finding
from native_source_audit.entity_lifetime_ast import CONTAINER_WRITES, EXCLUSIVE_HANDLES, FUNCTION_OBJECTS, HANDLE_WRITES, OUTSIDE, PLAIN_DATA, THREADS, UNRESOLVED, UNWATCHED, WRITTEN
from native_source_audit.entity_lifetime_callbacks import JOBS, REPEATED, SAME_VALUE
from native_source_audit.entity_lifetime_flow import CLASS_NAME, PASS_THROUGH, THIS, Flow, Program, Unit, describe, is_failed_assert, is_own_member, unwrap, walk
from native_source_audit.entity_lifetime_locks import is_followed_path


UNHELD_ENTITY = "UnheldEntityReference"
SAME = PASS_THROUGH | {"get_no_const"}  # Calls whose result leads to the same object
COUNTED_HANDLES = {"refcount_ptr", "refcount_nptr"}
ENTITY = "Entity"  # The base class of all entities, and of prototypes and engines, which never end
NOBODY = ""  # In place of a name: nothing at all, or something without an end
# In place of the classes of an object that has others
NEVER_ENDS = ()
OF_A_CALL = (NOBODY,)  # Or of a thread
PART, CALL, ELSEWHERE = "part", "call", "elsewhere"  # Where a constructor makes an object: in the one at hand, for the time of a call, or anywhere
OF_THREADS = re.compile(rf"@S@(?:{'|'.join(sorted(THREADS))})\b")  # In the Clang name of a class: a thread, or a list of them
STARTERS = {"run_thread", "run_async", "submit_async", "try_submit_async", *THREADS}  # Functions of a library that run a callback in another thread
LOOPS = {"loop", "range", "do"}
MUTEX_GUARDS = {"scoped_lock", "unique_lock", "shared_lock", "lock_guard"}


class Lent(NamedTuple):
    """An object of a class of the project that a callback only leads to."""

    classes: tuple[str, ...]  # Its class and all bases of that, whose handles may lead to it as well
    key: str  # Which one it is of the classes with that name
    names_entity: bool  # Whether it has a handle of an entity


def memory_findings(program: Program) -> list[Finding]:
    findings, handles = [], Handles(program)

    for path, line, name in sorted({place[:3] for place in program.unheld_fields}):
        doubt = "" if is_outside(path) else handles.doubt(name)

        if doubt:
            findings.append(unheld_field(path, line, name, doubt))

    for path, line, name in sorted(program.loose_variables):
        if is_followed_path(path):
            text = f"{name} outlives every call and names an entity that any thread may replace or release; keep a refcount_ptr in it and name the mutex that guards it with FO_TSA_GUARDED_BY"
            findings.append(Finding(path, line, "error", UNHELD_ENTITY, text, name))

    for unit in program.units.values():
        for key in sorted(unit.kept):
            function, entry = unit.owners.get(key), unit.lambdas[key]

            if function is None or entry["pattern"] or is_outside(entry["path"]):
                continue

            for name, lent in sorted(entry["lent"].items()):
                owner = Lent(*lent) if isinstance(lent, tuple) else None
                is_there = key in unit.awaited or may_outlive(program, function, key, name, by_handle=owner is not None and not owner.names_entity)

                if not is_there and owner is not None and is_movable(program, function, key, name):
                    text = f"{function['name']}: this callback runs later and leads to its object by a bare {name}, but {owner.classes[0]} lets others copy or move its objects, and the callback would lead to the old one; delete its copy and move operations"
                    findings.append(Finding(entry["path"], entry["line"], "error", UNHELD_ENTITY, text, function["name"]))
                elif lent is True or not (is_there or (owner is not None and stays_there(program, function, key, name, owner))):
                    ending = "let its destructor, and a scope_fail of any constructor that gives the callback away, always empty the field that keeps it or join its thread"
                    of_object = f"a counted handle of that object as well, or {ending}; give each thread a field of its own, and refuse a joinable one before a new start"
                    cure = of_object if owner is not None else "a refcount_ptr, a copy of a plain value, or the object itself for what it has in its fields"
                    text = f"{function['name']}: this callback runs later and nothing keeps its {name} in memory; capture {cure}"
                    findings.append(Finding(entry["path"], entry["line"], "error", UNHELD_ENTITY, text, function["name"]))

    for function in program.functions.values():
        for node in walk(program.trees_of(function)) if not is_outside(function["path"]) else ():
            if node[0] == "call" and node[2] in JOBS:
                for index in sorted(program.callees.get(node[1], {}).get("borrowed", ())):
                    text = f"{function['name']}: {node[2]} uses {describe(node[5][index])} later and nothing keeps that in memory; give it a refcount_ptr, or let a lambda capture what it needs"
                    findings.append(Finding(function["path"], node[6], "error", UNHELD_ENTITY, text, function["name"]))

    return findings


def unheld_field(path: str, line: int, name: str, doubt: str) -> Finding:
    text = f"{name} names an entity and nothing keeps that entity in memory: {doubt}; make it a refcount_ptr, or mark the field if a holder rule empties it"
    return Finding(path, line, "error", UNHELD_ENTITY, text, name)


def is_outside(path: str) -> bool:
    return any(part in path for part in OUTSIDE)


def may_outlive(program: Program, function: dict, key: str, name: str, *, by_handle: bool) -> bool:
    """Whether what a callback refers to may still be there, which the audit believes: the caller has it, and gave a reference or a handle that gets no other value."""

    unit = program.units[function["unit"]]
    # A variable of an inner block, or of the callback itself, may have the name of a parameter
    places = source_of(program, function, key, name)[1] if by_handle else unit.captured(key)
    given = {given_place(node) for node in walk(program.trees_of(function))} if by_handle else set()
    return any((by_handle or item in unit.references) and item in places and item.split("@")[0] == name and ("var", item) not in given for item, _kind in function["params"])


def is_movable(program: Program, function: dict, key: str, name: str) -> bool:
    """Whether a callback leads to the object at hand, which may get another place, or whose parts another object may get; one that the callback keeps alive stays where it is."""

    return not function["pinned_this"] and not keeps_its_object(program.units[function["unit"]], key) and source_of(program, function, key, name)[0] == THIS


def keeps_its_object(unit: Unit, key: str) -> bool:
    """Whether a callback has a counted handle of the object at hand, which gets no other value."""

    return bool(unit.lambdas[key]["keepers"] - unit.changed)


def stays_there(program: Program, function: dict, key: str, name: str, owner: Lent) -> bool:
    """Whether an object is there for as long as a callback that only leads to it: it has the callback itself, or a counted handle has the object, it ends the callback in time, or everything that has such objects never ends."""

    unit = program.units[function["unit"]]
    source, handles = source_of(program, function, key, name)
    handles = handles if handles.isdisjoint(changed_variables(program, function)) else set()

    if source not in (NOBODY, THIS):
        return False

    if source == THIS and handles and keeps_its_object(unit, key):
        return True

    # A handle that changes may lead to any object of the class, also to one of a call
    is_lasting = is_endless(program, source if handles else THIS, owner.classes)
    givers = unit.lambdas[key]["givers"]
    # An object that never ends may give it on from its field, but not before it is complete
    is_held = givers is not None and not any(not is_lasting or Ending(program, program.functions[usr], None, set(), owner).is_early() for usr in givers)
    is_own = is_held and source == THIS and bool(handles) and (is_lasting or not any(is_taken(program, place.rsplit(".", 1)[-1].removesuffix(REPEATED), by_others=True) for place in unit.lambdas[key]["held"]))
    return is_own or is_taken_back(program, function, key, handles, owner, is_lasting=is_lasting)


def source_of(program: Program, function: dict, key: str, name: str) -> tuple[str, set[str]]:
    """The object of this function that a capture leads to, itself or under other names: ``this``, a variable, or nobody for one from elsewhere; with all handles that lead to it."""

    unit = program.units[function["unit"]]
    values = {node[1]: node[3] for node in walk(program.trees_of(function)) if node[0] == "decl"} | {item: value[0] for item, value in unit.captures.items() if value}
    place = THIS if name == THIS else next((item for item in sorted(unit.captured(key)) if item.split("@")[0] == name), NOBODY)
    is_handle = place != THIS
    handles = {place}

    while place != NOBODY and is_handle:
        value = values.pop(place, None)
        inner = unwrap(value, SAME)
        # The object that an owning handle leads to is no part of the variable
        is_apart = any(node[0] == "call" and node[3] in EXCLUSIVE_HANDLES and node[4] == inner for node in walk(value))
        place = inner[1] if isinstance(inner, tuple) and inner[:1] == ("var",) else NOBODY
        handles.add(place)
        place = NOBODY if is_apart else place
        is_handle = place in unit.handles | unit.borrowed

    return place, handles


def changed_variables(program: Program, function: dict) -> set[str]:
    """The variables that may lead to something else in the course of a function."""

    unit = program.units[function["unit"]]
    # A method that is called through a handle changes the object, unless it is one of the handle itself
    writes = [(node, item) for node in walk(program.trees_of(function)) for item in program.changed_by(unit, node) if isinstance(item, tuple) and item[0] == "var"]
    return {item[1] for node, item in writes if node[0] != "call" or node[4] != item or node[2] in HANDLE_WRITES} | unit.addressed


def is_taken_back(program: Program, function: dict, key: str, sources: set[str], owner: Lent, *, is_lasting: bool) -> bool:
    """Whether an object outlives a callback that it gives away: the callback is a field of it, or ends before any part of the object goes.

    A lasting object never goes, but one whose constructor fails goes at once, so its threads have to end there as well,
    and so has whatever another object would call.
    """

    def leads_there(value) -> bool:
        base = unwrap(value, SAME)
        return isinstance(base, tuple) and base[:1] == ("var",) and base[1] in sources

    def is_field(node) -> bool:
        return isinstance(node, tuple) and node[:1] == ("member",) and leads_there(node[2])

    def is_callback(value) -> bool:
        base = unwrap(value)
        return isinstance(base, tuple) and base[0] in ("lambda", "var") and base[1] in names

    def has_callback(node) -> bool:
        """Whether this puts the callback into a field, and nobody copies it or the object from there."""

        place = unwrap(node[4])
        is_own = node[3] in FUNCTION_OBJECTS and unwrap(node[5][0]) == ("lambda", key) and is_field(place)
        return is_own and not is_copied(program, place[1], owner.classes)

    def is_part(node: tuple) -> bool:
        """Whether a call gives the callback to an object of a library that is a part of the object, and goes with it."""

        return program.is_of_library(node) and is_field(node[4]) and node[4][1] not in unit.borrowed

    trees, unit, names = program.trees_of(function), program.units[function["unit"]], {key}

    while more := {node[1] for node in walk(trees) if node[0] == "decl" and node[1] not in names and is_callback(node[3])}:
        names |= more

    givers = [node for node in walk(trees) if node[0] == "call" and any(item[0] in ("lambda", "var") and item[1] in names for item in walk(node[5]))]
    starts = [node for node in givers if node[2] in {"operator=", *CONTAINER_WRITES} and is_field(unwrap(node[4])) and OF_THREADS.search(node[1].partition("@F@")[0])]
    # Whatever only wraps the callback, or makes the thread out of it, gives it to nobody else
    makers = [node for start in starts for node in walk(start[5]) if node[0] == "call" and node[2] in JOBS and program.is_of_library(node)]
    takers = [node for node in givers if not is_callback(node) and not any(node is item for item in (*starts, *makers))]
    threads = [Ending(program, function, node, set(), owner) for node in (*starts, *(node for node in takers if node[2] in STARTERS and program.is_of_library(node)))]

    others = [node for node in takers if not any(node is ending.giver for ending in threads)]

    if not all(ending.is_undone() for ending in threads):
        return False
    if any(node[2] == "operator=" and has_callback(node) for node in givers):
        return True

    # Whoever takes it along, or gets it back, may call it at any time
    around = [*(value[0] for value in unit.captures.values() if value), *(node for node in walk(trees) if node[0] in ("ret", "record"))]
    is_lent = any(item[0] in ("lambda", "var") and item[1] in names for item in walk(around))
    is_lent |= any(giver is function and item != key and item in unit.kept and not names.isdisjoint(unit.captured(item)) for item, giver in unit.owners.items())
    is_left = is_lent or not starts and not takers

    # The methods of the object have told already whether it gives on what it has in a field of its own
    is_part_of_it = not is_lent and not unit.lambdas[key]["held"] and all(map(is_part, others))

    if is_lasting and (is_part_of_it or not Ending(program, function, None, set(), owner).stages()):
        return True

    return not is_left and all(ending.is_ended() for ending in threads) and all(is_field(unwrap(node[4], SAME)) and is_forgotten(program, function, node, names, owner) for node in takers)


def is_forgotten(program: Program, function: dict, giver: tuple, names: set[str], owner: Lent) -> bool:
    """Whether nobody calls a callback any more when a part of the object goes that has given it to one of its fields.

    The class of the field keeps callbacks in fields of its own that it calls under their mutexes and nowhere else, so a
    method that empties them waits there for the end of a running one.
    """

    values = [unwrap(item) for item in giver[5]]
    indexes = [index for index, item in enumerate(values) if isinstance(item, tuple) and item[0] in ("lambda", "var") and item[1] in names]
    places = [kept_by(program, item, index) for item in program.overriders(giver[1]) for index in indexes]

    if not places or not all(places) or not all(is_called_in_place(program, *place) for item in places for place in item):
        return False

    return Ending(program, function, giver, {field for item in places for field, _mutex in item}, owner).is_ended()


class Ending:
    """Proves that an object ends a callback, which only leads to it, before any part of it goes.

    A callback has ended when somebody has waited for the thread that runs it, or when a method of the object that got it has
    emptied the fields with it.  Every destructor has to do that, also the one of an heir with a method of its own, whose
    parts go first, and so has whatever undoes a constructor that fails, because then there is no destructor.
    """

    def __init__(self, program: Program, function: dict, giver: tuple | None, kept_in: set[str], owner: Lent) -> None:
        self.program = program
        self.giver = giver  # The call that gives the callback away; none for all of the function
        self.kept_in = kept_in  # The fields in which another object keeps it; none for a thread
        self.owner = owner
        field = unwrap(giver[4], SAME) if giver else None
        self.place = ("member", field[1], ("var", THIS)) if isinstance(field, tuple) and field[0] == "member" else ()  # The field with the thread, or with the way to that object
        self.lineages = {home for homes in program.homes.values() for home in homes if owner.classes[0] in home[1:]}  # Each heir with its bases
        self.heirs = {lineage[0] for lineage in self.lineages}
        self.leading: set[str] = set()  # Functions that give the callback away, also through others
        pending = [function["usr"]]

        while pending:
            usr = pending.pop()

            if usr not in self.leading:
                self.leading.add(usr)
                # Whoever makes one more object gives away the callback of that one
                pending.extend(() if self.is_stage(usr) else program.locks.callers(usr))

    def is_stage(self, usr: str) -> bool:
        """Whether a function is a constructor or the destructor of the object, or the first value of a field."""

        function = self.program.functions[usr]
        return function["owns_this"] and function["parent"] in {self.owner.classes[0], *self.heirs}

    def gives(self, node: tuple) -> bool:
        """Whether a call gives the callback away, itself or through other functions."""

        return node is self.giver or (node[0] == "call" and any(usr in self.leading and not self.is_stage(usr) for usr in self.program.locks.bodies(node[1])))

    def is_ended(self) -> bool:
        """Whether nothing is left of the callback when the first part of the object goes, whichever class the object has."""

        functions, units = self.program.functions, self.program.units.values()
        declared = [(usr, item) for usr, places in self.program.declarations.items() for item in places.values()]
        pure = {item["class"] for _usr, item in declared if item["pure"] and "~" not in item["name"]}
        # Heirs with code that the callback may run: a method of their own, or another callback in a field of the base
        named = {item["name"].partition("::")[0] for usr, item in declared if usr in self.program.bases}
        changing = self.heirs & (named | {unit.owners[key]["parent"] for unit in units for key in unit.own if key in unit.owners})
        begun = {item["parent"] for item in self.stages()}

        # The constructor of a base would have that code run before the heir has its parts
        if any(lineage[0] in changing and not begun.isdisjoint(lineage[1:]) for lineage in self.lineages):
            return False

        # Other classes may have the same short name; a class that shows no method of its own may be anything
        heirs = {item["class_this"]: item["parent"] for item in functions.values() if item["parent"] in changing and self.owner.classes[0] in item["classes_this"][1:]}
        whole = {self.owner.key, *heirs} - pure
        ending = {item["class_this"] for item in functions.values() if item["class_this"] in whole and "~" in item["name"] and self.place and self.ends(item, item["body"], self.place)}

        # Nobody can wait for a thread that no field has
        is_gone = bool(whole) and ending == whole and changing <= {*heirs.values()}
        return is_gone and self.is_undone() and (self.is_settled() if self.kept_in else self.is_kept())

    def stages(self) -> list[dict]:
        """The constructors, the destructor and the first values that give the callback away."""

        return [self.program.functions[usr] for usr in self.leading if self.is_stage(usr)]

    def is_early(self) -> bool:
        """Whether a constructor or a first value gives the callback away, so that an object that never was complete may leave it behind."""

        return any("~" not in item["name"] for item in self.stages())

    def is_undone(self) -> bool:
        """Whether every constructor that gives the callback away ends it when it fails later on."""

        return all("~" not in item["name"] and self.is_guarded(item, item["body"]) for item in self.stages())

    def is_guarded(self, function: dict, body: tuple, seen: frozenset[str] = frozenset()) -> bool:
        """Whether a body gives the callback away behind a guard that is open until its end, or in its last statement and nothing can fail after that."""

        def is_guard(node: tuple) -> bool:
            """Whether a declaration ends the callback when something fails behind it; a guard that is named again may have been given up."""

            value = unwrap(node[3]) if node[0] == "decl" else None
            return (
                isinstance(value, tuple) and value[0] == "call" and value[2] == value[3] == "scope_fail"
                and not any(item == ("var", node[1]) for item in walk(self.program.trees_of(function)))
                and self.undoes(function, self.steps_of(function, value))
            )

        # A lambda that gives it away may run from where it stands
        is_by_lambda = any(map(self.gives, walk(self.program.trees_of(function)[1:])))

        for index, item in enumerate(body[1] if body[0] == "seq" else ()):
            if item[0] == "decls" and any(map(is_guard, item[1])):
                return True
            if any(self.gives(node) or (is_by_lambda and node[0] == "lambda") for node in walk(item)):
                return not is_by_lambda and index == len(body[1]) - 1 and self.is_safe_end(function, item, seen)

        return False

    def is_safe_end(self, function: dict, item: tuple, seen: frozenset[str]) -> bool:
        """Whether nothing can fail after the last statement of a body has given the callback away, or its handlers end the callback then."""

        if item[0] == "seq":
            return self.is_guarded(function, item, seen)
        if item[0] == "try":
            return "" in item[4] and all(self.undoes(function, handler) for handler in item[2])
        if item[0] != "expr" or item[1] is self.giver:
            # A thread that does not start runs nothing, but another object may fail when it has the callback already
            return item[0] == "expr" and not self.kept_in

        bodies = [self.program.functions[usr] for usr in self.program.locks.bodies(item[1][1]) if usr in self.leading] if item[1][0] == "call" else []
        is_known = bool(bodies) and seen.isdisjoint(body["usr"] for body in bodies) and sum(map(self.gives, walk(item))) == 1
        return is_known and all(self.is_guarded(body, body["body"], seen | {body["usr"]}) for body in bodies)

    def undoes(self, function: dict, body: tuple) -> bool:
        """Whether a body that runs when something fails ends the callback, and gives it away no more."""

        return self.ends(function, body, self.place) and not any(map(self.gives, nodes_inside(self.program.units[function["unit"]], body)))

    def steps_of(self, function: dict, call: tuple) -> tuple:
        """The body of a lambda that a call gets right there; an empty one for anything else."""

        value = unwrap(call[5][0]) if call[5] else None
        return self.program.units[function["unit"]].lambdas[value[1]]["body"] if isinstance(value, tuple) and value[0] == "lambda" else ("seq", [])

    def ends(self, function: dict, body: tuple, place: tuple, seen: frozenset[str] = frozenset()) -> bool:
        """Whether every way through a body ends what is at a place: the thread there, the callback there, or that of the object behind it."""

        for item in certain_steps(body, place):
            # Where nothing is there is nothing to end
            if item[0] == "if" and asked_place(item[1]) == (place, True) and self.ends(function, item[2], place, seen):
                return True
            if item[0] == "range" and place_of(item[3]) == place and not any(node[0] in ("break", "continue", "ret") for node in walk(item[4])) and self.ends(function, item[4], ("var", item[1][0]), seen):
                return True
            if item[0] != "expr" or not isinstance(item[1], tuple) or item[1][0] != "call":
                continue

            _kind, usr, name, _parent, target = item[1][:5]
            methods = self.program.overriders(usr) if place_of(target) == ("var", THIS) else []

            # A method that calls itself again has to go another way before it comes back
            if (
                (place_of(target) == place and self.is_end(item[1], place))
                or (name == "safe_call" and self.ends(function, self.steps_of(function, item[1]), place, seen))
                or (methods and (usr in seen or all(self.ends(method, method["body"], place, seen | {usr}) for method in methods)))
            ):
                return True

        return False

    def is_end(self, call: tuple, place: tuple) -> bool:
        """Whether a call on a place waits for the thread there, empties it of the callback, or runs a method that empties all fields with the callback."""

        if not self.kept_in:
            return call[2] == "join" and call[3] in THREADS
        if place != self.place:
            field = unwrap(call[4], SAME)
            return call[2] == "operator=" and field[0] == "member" and field[5].rsplit(" ", 1)[-1] in self.kept_in and all(map(self.program.is_nothing, call[5]))

        bodies = self.program.overriders(call[1])
        return bool(bodies) and all(self.ends(item, item["body"], ("member", name.rsplit("::", 1)[-1], ("var", THIS))) for item in bodies for name in self.kept_in)

    def namesakes(self) -> list[str]:
        """The classes among those of the object and its heirs that have a field of this name which is neither const nor marked for all threads."""

        plain = {way for ways in self.program.open_classes.values() for way, _need, _lock in ways}
        return [name for name in {*self.owner.classes, *self.heirs} if f"{PLAIN_DATA}{name}::{self.place[1]}" in plain]

    def uses(self) -> Iterator[tuple[dict, list[tuple], list[tuple]]]:
        """By function: all nodes, and those among them that name the field, unless the object there is known to be of another class."""

        names = {*self.owner.classes, *self.heirs}

        def is_other(owner: tuple, others: set[str]) -> bool:
            # The Clang name of the operator of a handle tells what the handle leads to
            return owner[1] in others if owner[0] == "var" else owner[0] == "call" and owner[2] == "operator->" and names.isdisjoint(CLASS_NAME.findall(owner[1].partition("@F@")[0]))

        for function in self.program.functions.values():
            unit = self.program.units[function["unit"]]
            # What its lambdas take along is in none of the trees
            taken = [unit.captures[name][0] for key, owner in unit.owners.items() if owner is function for name in unit.captured(key) if unit.captures.get(name)]
            nodes = list(walk([self.program.trees_of(function), taken]))
            found = [node for node in nodes if node[0] == "member" and node[1] == self.place[1]]

            if found:
                made = {node[1]: node[3][3] for node in nodes if node[0] == "decl" and isinstance(node[3], tuple) and node[3][0] == "call" and node[3][2] == node[3][3]}
                others = {name for name, parent in [*made.items(), (THIS, function["parent"])] if parent not in names}
                yield function, nodes, [node for node in found if not is_other(node[2], others)]

    def is_settled(self) -> bool:
        """Whether the field leads to the same object for good: it is const or marked for all threads, nothing but its declaration and the lists of constructors fills it, and nobody replaces the object as a whole."""

        # The parser reports any change of such a field that is neither one of a constructor nor one of a variable in its own body
        fills = [node for _function, nodes, found in self.uses() for node in nodes if node[0] == "call" and node[2] in HANDLE_WRITES and any(node[4] is item for item in found if item[2][0] != "call")]
        return not self.namesakes() and not fills and not self.is_replaced()

    def is_replaced(self) -> bool:
        """Whether an object of the class may get the fields of another one: somebody assigns one, or a library may do that, or move one, because the class says how."""

        names = {*self.owner.classes, *self.heirs}
        is_told = any(item["copies"] and item["name"].partition("::")[0] in names for places in self.program.declarations.values() for item in places.values())
        return is_told or any(item["name"] == "operator=" and item["parent"] in names for item in self.program.callees.values())

    def is_kept(self) -> bool:
        """Whether no thread loses its handle while it runs: whatever gives the field another value waits for the thread first or refuses one, or it is the only start and one constructor runs that once."""

        starts, replacing = [], []

        for function, nodes, found in self.uses():
            calls = [node for node in nodes if node[0] == "call" and node[3] in THREADS and any(node[4] is item for item in found)]
            writes = [node for node in calls if node[2] == "operator="]
            starts.extend(node for node in writes if not all(map(self.program.is_nothing, node[5])))
            replacing.extend(node for node in writes if not self.is_free(function, node))

            # Whoever detaches or moves the thread, or gets a reference to it, may do anything with it
            if len(found) != len(writes) + sum(node[2] in ("join", "joinable", "get_id") for node in calls) + sum(node[0] == "assign" and any(node[1] is item for item in found) for node in nodes):
                return False

        # A destructor may only join the thread of its own class when several of them call theirs the same
        is_one = len(self.namesakes()) < 2 and not self.is_replaced()
        return is_one and (not replacing or (len(starts) == 1 and replacing == starts and starts[0] is self.giver and self.is_given_once()))

    def is_free(self, function: dict, write: tuple) -> bool:
        """Whether the thread at a place has ended, or never was, when the place gets another value: a statement in front has waited for it, or goes no further with one.

        A place with a mutex is one that several threads change, so only what has happened below the same hold still counts.
        """

        place, is_shared = place_of(write[4]), write[4][5].startswith(UNWATCHED)

        # Another object behind the same handle has a thread of its own
        if place is None or place[2][0] != "var" or place[2][1] in changed_variables(self.program, function):
            return False

        def has(node, wanted: tuple) -> bool:
            return any(item is wanted for item in walk(node))

        def tells(test, is_there: bool) -> bool:
            """Whether a condition is false when there is a thread, or true whenever there is one."""

            word = "or" if is_there else "and"
            return asked_place(test) == (place, is_there) or (isinstance(test, tuple) and test[0] == word and any(tells(item, is_there) for item in test[1:]))

        def refuses(item: tuple) -> bool:
            return item[0] == "if" and tells(item[1], True) and leaves(item[2])

        def fills(node) -> int:
            return sum(self.gives(item) or given_place(item) == place for item in walk(node))

        def is_lone(node) -> bool:
            """Whether the write is the only change in a statement, no loop repeats it there, and the mutex stays as it is."""

            is_known = has(node, write) and fills(node) == 1 and not any(item[0] in LOOPS and has(item, write) for item in walk(node))
            return is_known and not (is_shared and any(takes_mutex(item) or lets_go(item) for item in walk(node)))

        for block in walk(self.program.trees_of(function)):
            # The condition around it has asked already
            if block[0] == "if" and any(tells(block[1], is_there) and branch is not None and is_lone(branch) for branch, is_there in zip(block[2:4], (False, True))):
                return True

            for index, item in enumerate(block[1]) if block[0] == "seq" else ():
                # What stands in front of a loop, or of another change, has run only once
                if not is_lone(item):
                    continue

                for before in reversed(block[1][:index] if item[0] != "case" else []):
                    step = before

                    while step[0] == "case":
                        step = step[1]

                    # A branch that goes back does not come to the start
                    way = [step[1], step[3]] if step[0] == "if" and leaves(step[2]) else step

                    if fills(before) or (is_shared and (any(map(lets_go, walk(way))) or (before[0] == "decls" and any(map(takes_mutex, before[1]))))):
                        break
                    # What happens in a block with a guard has a hold of its own
                    is_apart = is_shared and any(map(takes_mutex, walk(before)))

                    if not is_apart and (refuses(step) or self.ends(function, step, place)):
                        return True
                    if step is not before:
                        # Another way comes in here
                        break

        return False

    def is_given_once(self) -> bool:
        """Whether one constructor alone gives the callback away, in one step that nothing repeats, itself or through methods that nobody else calls or has the address of."""

        steps = []

        for usr in self.leading:
            body = self.program.functions[usr]["body"]
            found = [node for node in walk(self.program.trees_of(self.program.functions[usr])) if self.gives(node)]
            is_repeated = any(node[0] in LOOPS and any(item is found[0] for item in walk(node)) for node in walk(body)) if found else False

            if usr in self.program.taken or len(found) != 1 or is_repeated or not any(node is found[0] for node in walk(body)):
                return False

            steps.extend(found)

        called = {usr for node in steps for usr in self.program.locks.bodies(node[1])}
        first = [usr for usr in self.leading if usr not in called]
        return len(first) == 1 and self.is_stage(first[0])


def takes_mutex(node: tuple) -> bool:
    """Whether a declaration takes a mutex until its block ends."""

    value = unwrap(node[3]) if node[0] == "decl" else None
    return isinstance(value, tuple) and value[0] == "call" and value[2] == value[3] and value[2] in MUTEX_GUARDS


def lets_go(node: tuple) -> bool:
    """Whether a call may give a mutex away for a while, or takes one that somebody else had meanwhile."""

    return node[0] == "call" and node[3] != "weak_ptr" and node[2] in ("lock", "try_lock", "unlock", "wait", "wait_for", "wait_until")


def nodes_inside(unit: Unit, body) -> Iterator[tuple]:
    """Every node of a body and of the lambdas in it."""

    for node in walk(body):
        yield node

        if node[0] == "lambda":
            yield from nodes_inside(unit, unit.lambdas[node[1]]["body"])


def place_of(node) -> tuple | None:
    """A variable, or a field and the object that it belongs to, without the lines that tell two uses of the same one apart; nothing for any other value."""

    node = unwrap(node[1][0] if isinstance(node, tuple) and node[0] == "other" and len(node[1]) == 1 else node, SAME)

    if is_own_member(node):
        return place_of(node[2])
    if isinstance(node, tuple) and node[0] == "member":
        owner = place_of(node[2])
        return ("member", node[1], owner) if owner is not None else None

    return node if isinstance(node, tuple) and node[0] == "var" else None


def given_place(node: tuple) -> tuple | None:
    """The place that an assignment, or a method of a handle, gives another value."""

    return place_of(node[1] if node[0] == "assign" else node[4] if node[0] == "call" and node[2] in HANDLE_WRITES else None)


def asked_place(test) -> tuple[tuple | None, bool]:
    """The place that a condition asks about, and whether it is true when there is a thread, or anything at all."""

    is_there = True

    while isinstance(test, tuple) and test[0] == "not":
        test, is_there = test[1], not is_there

    is_of_thread = isinstance(test, tuple) and test[0] == "call" and test[2] == "joinable" and test[3] in THREADS
    return place_of(test[4] if is_of_thread else test), is_there


def leaves(branch: tuple) -> bool:
    """Whether nothing behind a branch runs after it."""

    last = branch

    while last[0] == "seq" and last[1]:
        last = last[1][-1]

    return last[0] == "ret" or (last[0] == "expr" and isinstance(last[1], tuple) and last[1][0] == "throw") or is_failed_assert(branch)


def kept_by(program: Program, function: dict, index: int) -> set[tuple[str, str]]:
    """The fields of its own object, each with its mutex, into which a method puts a callback that it gets; nothing if it does anything else with that."""

    if index >= len(function["params"]):
        return set()

    param = ("var", function["params"][index][0])
    nodes = list(walk(program.trees_of(function)))
    asked = [node for node in nodes if node[0] == "call" and node[2] == "operator bool" and node[4] and node[4][:3] == ("member", node[2], param)]
    given = [unwrap(node[4]) for node in nodes if node[0] == "call" and node[2] == "operator=" and node[3] in FUNCTION_OBJECTS and unwrap(node[5][0]) == param]
    unit = program.units[function["unit"]]
    is_lent = any(param[1] in unit.captured(key) for key in unit.kept) or any(node == param for node in walk([value[0] for value in unit.captures.values() if value]))
    is_kept = given and len(asked) + len(given) == sum(node == param for node in nodes) and all(place[0] == "member" and place[2] == ("var", THIS) and place[5].startswith(UNWATCHED) for place in given)
    return {(place[5].rsplit(" ", 1)[-1], place[5].removeprefix(UNWATCHED).split(" ", 1)[0]) for place in given} if is_kept and not is_lent else set()


def is_called_in_place(program: Program, name: str, mutex: str) -> bool:
    """Whether whoever takes a callback out of a field with a mutex calls it at once, or from a variable that ends before the guard of that mutex."""

    def is_field(node) -> bool:
        return isinstance(node, tuple) and node[:1] == ("member",) and (node[5].rsplit(" ", 1)[-1] == name or (node[7] == UNRESOLVED and node[1] == name.rsplit(":", 1)[-1]))

    for unit in program.units.values():
        around = [value[0] for value in unit.captures.values() if value]
        lent = {item for key in unit.kept for item in unit.captured(key)} | {node[1] for node in walk(around) if node[0] == "var"}

        # A lambda that takes it along may call it at any time
        if any(map(is_field, walk(around))):
            return False

        for item in (*unit.functions, *unit.lambdas.values()):
            nodes = list(walk(item["body"]))
            uses = sum(map(is_field, nodes))

            if not uses:
                continue

            places = [node[4][2] if node[4][:2] == ("member", node[2]) else node[4] for node in nodes if node[0] == "call" and node[4] and node[2] in ("operator()", "operator bool", "operator=")]
            taken = [node for node in guarded_variables(unit, item["body"], mutex) if is_field(unwrap(node[3]))]
            strays = [node for node in taken if node[1] in lent or sum(node[1:2] == item[1:] for item in nodes if item[0] == "var") != sum(place == ("var", node[1]) for place in places)]

            if strays or uses != sum(map(is_field, places)) + len(taken):
                return False

    return True


def guarded_variables(unit: Unit, body: tuple, mutex: str) -> Iterator[tuple]:
    """The variables that end before the guard of a mutex of the same object, unless something may open the mutex: the body names one of the two for anything else, or runs a method while the variable is there."""

    def is_guard(node: tuple) -> bool:
        value = node[3] if node[0] == "decl" else None
        return isinstance(value, tuple) and value[0] == "call" and value[2] == value[3] == "scoped_lock" and [place[1:3] for place in value[5]] == [(mutex, ("var", THIS))]

    def is_quiet(steps: list) -> bool:
        """Whether nobody gets the object as a whole, and with it the mutex."""

        parts = list(nodes_inside(unit, steps))
        return sum(node == ("var", THIS) for node in parts) == sum(node[0] == "member" and node[2] == ("var", THIS) for node in parts)

    nodes = list(nodes_inside(unit, body))
    guards = {node[1] for node in nodes if is_guard(node)}
    is_opened = len(guards) != sum(node[:2] == ("member", mutex) for node in nodes) or any(node[0] == "var" and node[1] in guards for node in nodes)
    pending = [(body, False)] if not is_opened else []

    while pending:
        node, is_guarded = pending.pop()

        if not isinstance(node, tuple) or not node:
            continue
        if node[0] == "decl" and is_guarded:
            yield node
        if node[0] == "if":
            pending.extend((item, is_guarded) for item in node[2:4])
        if node[0] not in ("seq", "decls"):
            continue

        for index, item in enumerate(node[1]):
            pending.append((item, is_guarded and (item[0] != "decls" or is_quiet(node[1][index:]))))
            is_guarded |= item[0] == "decls" and any(map(is_guard, item[1]))


def certain_steps(body: tuple, place: tuple) -> Iterator[tuple]:
    """The statements that every way through a body meets while there is something at a place, also those of a ``try``, although a failure in front of one skips it."""

    for item in body[1] if body[0] == "seq" else (body,):
        if item[0] in ("seq", "try"):
            yield from certain_steps(item if item[0] == "seq" else item[1], place)
        else:
            yield item
        # Whoever goes back because nothing is there has nothing to end
        if any(node[0] == "ret" for node in walk(item[3] if item[0] == "if" and asked_place(item[1]) == (place, False) else item)):
            return


def is_copied(program: Program, field: str, classes: tuple[str, ...]) -> bool:
    """Whether somebody takes a function object out of a field, or copies an object of the class that has it."""

    if not program.loose_classes.isdisjoint(classes) or is_taken(program, field):
        return True

    calls = (node for unit in program.units.values() for node in nodes_of(unit) if node[0] == "call")
    return any(node[3] in classes and node[2] in (node[3], "operator=") and node[5] for node in calls)


def nodes_of(unit: Unit) -> Iterator[tuple]:
    """Everything that the functions, the lambdas and the captures of a file say."""

    return walk([*(item["body"] for item in (*unit.functions, *unit.lambdas.values())), *(value[0] for value in unit.captures.values() if value)])


def is_taken(program: Program, field: str, *, by_others: bool = False) -> bool:
    """Whether somebody takes a function object out of a field, instead of calling it there, asking for it or replacing it.

    ``by_others`` leaves the methods of the object out, for whoever has asked them already what they do with their own field.
    """

    def is_own(node) -> bool:
        while isinstance(node, tuple) and node and node != ("var", THIS):
            node = unwrap(node, SAME_VALUE)
            node = node[2] if node[:1] == ("member",) else ()

        return node == ("var", THIS)

    def is_use(node) -> bool:
        return isinstance(node, tuple) and node[0] == "member" and node[1] == field and (node[4] in FUNCTION_OBJECTS or node[7] == UNRESOLVED) and not (by_others and is_own(node))

    for unit in program.units.values():
        nodes = list(nodes_of(unit))
        # A conversion has a member of its own around the field
        places = [node[4][2] if node[4][:2] == ("member", node[2]) else node[4] for node in nodes if node[0] == "call" and node[4] and node[2] in ("operator()", "operator bool", "operator=")]

        if sum(map(is_use, nodes)) > sum(map(is_use, places)):
            return True

    return False


def is_endless(program: Program, name: str, classes: tuple[str, ...]) -> bool:
    """Whether the fields and the static variables that have objects of a class lead to objects that never end and to no others."""

    pending, seen = [classes], {classes, NEVER_ENDS, OF_A_CALL}
    found = False

    while pending:
        names = pending.pop()
        homes = {home for item in names for home in program.homes.get(item, ())}
        # A record may be made in a call and go from there to its place, but an object that gives itself away stays where it is
        is_of_call = name == THIS and classes[0] in names and OF_A_CALL in program.homes.get(names[0], ())

        if is_of_call or not homes - {OF_A_CALL}:
            return False

        found |= NEVER_ENDS in homes
        pending.extend(homes - seen)
        seen |= homes

    return found


def change_of(statement: tuple) -> tuple | None:
    """The field for all threads that a statement gives another value, with the value and the class of a handle; nothing for any other statement."""

    node = statement[1] if statement[0] == "expr" and isinstance(statement[1], tuple) else ()

    if node[:1] == ("call",) and node[2] == "operator=" and len(node[5]) == 1:
        member, value, handle = node[4], node[5][0], node[3]
    elif node[:1] == ("assign",):
        member, value, handle = node[1], node[2], ""
    else:
        return None

    return (member, value, handle) if isinstance(member, tuple) and member[0] == "member" and member[5].startswith(WRITTEN) else None


class Handles:
    """Proves what the single plain handles of kept objects lead to, from every place that gives them a value.

    An object that can be neither copied nor moved stays a part of the one that has been built with it, so its handle may
    lead to that very entity.  Any other object may go elsewhere, and its handle has to lead to something without an end.
    A handle that is not right is a finding of its own, so meanwhile all others are taken for right.
    """

    def __init__(self, program: Program) -> None:
        self.program = program
        loose = {name for _path, _line, name, is_settled, _is_bound in program.unheld_fields if not is_settled}
        moving = {name for _path, _line, name, _is_settled, is_bound in program.unheld_fields if not is_bound}
        self.bound = {place[2]: place[2] not in moving for place in program.unheld_fields if place[2] not in loose}  # Whether the object of a handle stays in its place
        self.fills: dict[str, list[tuple[dict, object]]] = defaultdict(list)  # By the field: what constructors and its declaration put there
        self.changes: dict[str, list[tuple[dict, tuple]]] = defaultdict(list)  # By the field: all other places that may change it
        self.builds: dict[str, list[tuple[dict, tuple, str]]] = defaultdict(list)  # By the constructor: the calls that run it, with the place of the object
        self._inner_results: dict[str, bool] = {}

        for function in program.functions.values() if self.bound else ():
            if not is_outside(function["path"]):
                self._read(function)

    def _read(self, function: dict) -> None:
        places: dict[int, str] = {}

        # A node always comes before its parts
        for node in walk(self.program.trees_of(function)):
            if node[0] == "expr" and function["owns_this"]:
                value = node[1]

                if isinstance(value, tuple) and value[0] == "assign" and value[1][:1] == ("member",) and value[1][2] == ("var", THIS):
                    self.fills[f"{function['parent']}::{value[1][1]}"].append((function, value[2]))
                    value = value[2]

                places[id(value)] = PART
            elif node[0] == "decl":
                places[id(node[3])] = CALL
            elif node[0] == "member" and node[5].startswith(WRITTEN):
                self.changes[node[5].removeprefix(WRITTEN)].append((function, node))
            elif node[0] == "call":
                places[id(node[4])] = CALL

                for usr in self.program.reached(node[1]):
                    self.builds[usr].append((function, node, places.get(id(node), ELSEWHERE) if node[2] == node[3] else ELSEWHERE))

    def doubt(self, field: str) -> str:
        """Why a handle may lead to an entity that is gone, or an empty string."""

        if field not in self.bound:
            return "nobody counts it"
        if self.changes[field]:
            function, node = self.changes[field][0]
            return "" if self.bound[field] and self._is_paired(field) else f"{function['name']} changes it at line {node[6]} without a counted handle of the same entity right beside it"

        fills = self.fills[field]
        makers = self._constructors(field.partition("::")[0])

        # A constructor that neither mentions the field nor runs another one leaves in it what the declaration says
        if not any(function["implicit"] for function, _value in fills):
            known = {function["usr"] for function, _value in fills} | {caller["usr"] for item in makers for caller, _call, place in self.builds[item["usr"]] if place == PART}
            fills = [*fills, *((item, None) for item in makers if item["usr"] not in known)]
        if not fills:
            return "" if self.program.partial else "nobody shows what it gets"

        seen: set[tuple[str, str]] = set()

        for function, value in fills:
            for giver, line in self._strays(function, value, function["line"], self.bound[field], seen):
                what = "something else than its own entity" if self.bound[field] else "something that ends, while its object can be copied or moved"
                return f"{giver['name']} may give it {what} at line {line}"

        return ""

    def _constructors(self, name: str) -> list[dict]:
        return [item for item in self.program.functions.values() if item["owns_this"] and item["parent"] == name and not item["implicit"] and "~" not in item["name"]]

    # Handles that constructors fill

    def _strays(self, function: dict, value, line: int, is_bound: bool, seen: set[tuple[str, str]]) -> Iterator[tuple[dict, int]]:
        """Who gives a handle something that it may not lead to, with the line; what a constructor only passes on, its callers decide."""

        names = self._names(function, value)
        parameters = [name for name, _kind in function["params"]]

        if names is None or (THIS in names and not is_bound):
            yield function, line
            return

        for name in sorted(names - {THIS if is_bound else NOBODY}):
            if (function["usr"], name) in seen:
                continue

            seen.add((function["usr"], name))

            # An engine and a prototype have no end, so their parts may name nobody
            if name == NOBODY and (function["endless_this"] or function["entity_this"] or function["implicit"]):
                if not function["endless_this"]:
                    yield function, line

                continue

            index = parameters.index(name) if name != NOBODY else len(parameters)
            has_default = f"{function['usr']}@{index}@init" in self.program.functions

            for caller, call, place in self.builds[function["usr"]]:
                given = call[5][index] if index < len(call[5]) else None

                if is_bound and place == CALL:
                    continue
                if place == PART and not (given is None and has_default):
                    yield from self._strays(caller, given, call[6], is_bound, seen)
                elif is_bound or (given is None and has_default) or self._names(caller, given) != {NOBODY}:
                    yield caller, call[6]

    def _names(self, function: dict, value) -> set[str] | None:
        """Whose part a value may be, by the names of a function, or ``NOBODY``; nothing where no proof can tell."""

        value = unwrap(value, SAME)

        if is_own_member(value):
            return self._names(function, value[2])
        if self.program.is_nothing(value):
            return {NOBODY}
        if value[0] == "var":
            return self._names_of_variable(function, value[1])
        if value[0] == "cond":
            asked, *found = (self._names(function, item) for item in value[1:])
            return None if None in found else found[0] if asked == found[0] and found[1] == {NOBODY} else found[0] | found[1]
        if value[0] == "member" and value[2] == ("var", THIS):
            field = f"{function['parent']}::{value[1]}"

            if field in self.bound and not self.changes[field]:
                return {THIS if self.bound[field] else NOBODY}

            return {THIS} if value[1] in function["parts_this"] else None
        if value[0] == "call" and value[4] is not None and self._gives_part(value[1]):
            return {NOBODY} if self._is_endless(function, value) else self._names(function, value[4])

        return None

    def _names_of_variable(self, function: dict, name: str) -> set[str] | None:
        if name == THIS:
            return {THIS}
        if name in self.program.units[function["unit"]].changed:
            return None

        declaration = next((node for node in walk(self.program.trees_of(function)) if node[0] == "decl" and node[1] == name), None)
        return self._names(function, declaration[3]) if declaration is not None else {name} if name in dict(function["params"]) else None

    def _gives_part(self, usr: str) -> bool:
        """Whether a method always leads to the entity of its object, or to a part of it."""

        if usr not in self._inner_results:
            self._inner_results[usr] = False
            results = [self._names(body, node[1]) for body in self.program.overriders(usr) for node in walk(body["body"]) if node[0] == "ret"]
            self._inner_results[usr] = bool(results) and all(names == {THIS} for names in results)

        return self._inner_results[usr]

    def _is_endless(self, function: dict, call: tuple) -> bool:
        """Whether a method of entities runs on a prototype or an engine, as the type of the object tells."""

        target = unwrap(call[4], PASS_THROUGH)
        is_known = isinstance(target, tuple) and target[0] in ("var", "member", "call") and (function["path"], call[6], call[1]) not in self.program.passing
        return is_known and self.program.callees[call[1]]["parent"] == ENTITY and Flow(self.program, function, silent=True).kind_of(target) in ("", "engine")

    # Handles beside a counted one

    def _is_paired(self, field: str) -> bool:
        """Whether every change of a handle stands right beside one of a counted handle, and both get the same entity."""

        right: set[int] = set()
        beside: set[str] = set()

        for function in {function["usr"]: function for function, _node in self.changes[field]}.values():
            for block in walk(self.program.trees_of(function)):
                for pair in pairwise(block[1]) if block[0] == "seq" else ():
                    for one, other in ((change_of(first), change_of(second)) for first, second in (pair, pair[::-1])):
                        if one is None or other is None or one[0][5] != WRITTEN + field or other[2] not in COUNTED_HANDLES or one[0][2] != other[0][2]:
                            continue

                        names = self._names(function, one[1])

                        if names is not None and len(names) == 1 and self._is_counted(function, other[1], names):
                            right.update((id(one[0]), id(other[0])))
                            beside.add(other[0][5].removeprefix(WRITTEN))

        together = (field, *beside)
        is_empty = all(self.program.is_nothing(unwrap(value, SAME)) for name in together for _function, value in self.fills[name])
        return len(beside) == 1 and is_empty and all(id(node) in right for name in together for _function, node in self.changes[name])

    def _is_counted(self, function: dict, value, names: set[str]) -> bool:
        """Whether a counted handle gets the entity with this name; only the own entity needs no counter."""

        value = unwrap(value, SAME)

        if not isinstance(value, tuple) or value[0] != "cond":
            return self._names(function, value) == names

        _kind, test, same, other = value

        if isinstance(test, tuple) and test[0] == "not":
            test, same, other = test[1], other, same
        if not isinstance(test, tuple) or test[0] != "call" or test[2] != "operator==":
            return False

        sides = [self._names(function, item) for item in (test[4], *test[5])]
        return sides in ([names, {THIS}], [{THIS}, names]) and self._is_counted(function, other, names)
