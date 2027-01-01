"""Which calls run scripts, also those that do so only below a ban on changes of the world.

A script below a ban leaves every entity where it is and every lock with its owner, which is all that most of the proofs
ask for.  It may still write properties, stop movement and look around, so a list of neighbours or a view into the data of an
entity is not what it was before.  A callback may ask such scripts even where ``FO_LTA_NO_SCRIPTS`` promises that it runs none,
so what really gets into the places with this mark tells whether a call of them does.  A parameter that no call is seen to fill
may have any callback; a field is empty then, because a promise is good only where everybody can see who fills the place.
"""

from __future__ import annotations

import re
from collections import defaultdict
from typing import Iterable, Iterator, NamedTuple

from native_source_audit.entity_lifetime_ast import BORROWING_HANDLES, LOOKERS
from native_source_audit.entity_lifetime_flow import CLASS_NAME, Program, walk


# Among all that a call may run
SCRIPTS = ""  # The scripts themselves
DEFAULT = "="  # The callbacks of all default arguments
DESTRUCTOR = re.compile(r"@F@~(\w+)")  # In the Clang name of a function
# Those that give back their only argument and call nothing of it
SAME_THING = {"addressof", "as_const", "forward", "forward_like", "move"}


class Promised(NamedTuple):
    """A variable with ``FO_LTA_NO_SCRIPTS``, or all fields of one name with it."""

    name: str
    path: str = ""  # The unit that knows the variable


class Stirring:
    """The functions, the lambdas and the places with a promise that run scripts."""

    def __init__(self, program: Program) -> None:
        self.program = program
        self._ends: dict[str, set[str]] = defaultdict(set)  # Destructors by the names of their classes

        for usr in program.functions:
            if (end := DESTRUCTOR.search(usr)) is not None:
                self._ends[end.group(1)].add(usr)

        self.found = self._find()
        self._known: dict[int, tuple[tuple, bool]] = {}  # Calls by their identity

    def _find(self) -> set:
        """Functions, lambdas and places with a promise that run scripts, also those that do so only below a ban."""

        program, users, filled = self.program, defaultdict(set), set()

        for usr, function in program.functions.items():
            unit = program.units[function["unit"]]

            for call in program.immediate_calls(unit, function["body"], banned_too=True):
                for item in self._run_by(unit, call):
                    users[item].add(usr)

            for node in walk(program.trees_of(function)):
                for place, sources in self._callbacks_given(unit, node):
                    filled.add(place)

                    for item in sources:
                        users[item].add(place)

        for unit in program.units.values():
            for key, entry in unit.lambdas.items():
                for call in program.immediate_calls(unit, [unit.lambdas[item]["body"] for item in (key, *entry["instances"].values())], banned_too=True):
                    for item in self._run_by(unit, call):
                        users[item].add((unit.path, key))

        # A call that names a method may run any that overrides it
        for derived, bases in program.bases.items():
            users[derived].update(bases)

        found, pending = set(), [SCRIPTS, *(item for item in users if isinstance(item, Promised) and item.path and item not in filled)]

        while pending:
            item = pending.pop()

            if item not in found:
                found.add(item)
                pending.extend(users.get(item, ()))

        return found

    def _callbacks_given(self, unit, node: tuple) -> Iterator[tuple[Promised, Iterable]]:
        """Places with a promise that get a callback here, each with all that this one may run."""

        program = self.program

        if node[0] in ("decl", "range"):
            for name in unit.quiet_variables.intersection([node[1]] if node[0] == "decl" else node[1]):
                # Nothing tells what the parts of a record have
                yield Promised(name, unit.path), self._run_from(unit, node[3]) if node[0] == "range" or name not in unit.parts else [SCRIPTS]
                yield from ((place, [Promised(name, unit.path)]) for place in self._promised_in(unit, node[3]) if name in unit.renames | unit.iterators)
        elif node[0] == "record":
            yield from ((Promised(name), self._run_from(unit, value)) for name, value in node[1] if name in node[2])
        elif node[0] == "assign":
            yield from ((place, self._run_from(unit, node[2])) for place in self._promised_in(unit, node[1]))
        elif node[0] == "call":
            yield from self._callbacks_passed(unit, node)

    def _callbacks_passed(self, unit, node: tuple) -> Iterator[tuple[Promised, Iterable]]:
        """The same for a call: its parameters get what the caller has, and the caller what is put there; a library only moves what it gets."""

        program, callee, values = self.program, self.program.callees.get(node[1], {}), dict(enumerate(node[5]))
        bodies = [(unit, unit.lambdas[key]) for key in (*program.called_closures(unit, node), *program.closures_behind(unit, node))]
        bodies += [(program.units[body["unit"]], body) for item in program.reached(node[1]) for body in program.overriders(item)] if node[1] else []

        for index in program.quiet_parameters(node[1]):
            for home, body in bodies:
                if index < len(body["params"]):
                    parameter = Promised(body["params"][index][0], home.path)
                    yield parameter, self._run_from(unit, values[index]) if values.get(index) is not None else [DEFAULT]
                    yield from ((place, [parameter]) for place in self._promised_in(unit, values.get(index)) if index in callee["lends"])

        if program.is_of_library(node) and node[2] != "operator()":
            values[-1] = node[4]

            for index in {-1} & callee["writes"] | callee["lends"]:
                given = [values.get(item) for item in {-1, *callee["functions"]} - {index}]
                yield from ((place, self._run_from(unit, ("other", given))) for place in self._promised_in(unit, values.get(index)))

    @staticmethod
    def _promised_in(unit, value) -> set:
        """The places with a promise that a value names; a default argument stands in a place of no object."""

        variables = {Promised(node[1], unit.path) for node in walk(value) if node[0] == "var" and node[1] in unit.quiet_variables}
        fields = [node for node in walk(value) if node[0] == "member" and node[3]]
        return variables.union((Promised(node[1]) for node in fields), (DEFAULT for node in fields if node[2] == ("other", []) and not node[7]))

    def _run_by(self, unit, call: tuple) -> Iterator:
        """What a call may run: functions, lambdas, whatever is in a place with a promise, or scripts themselves."""

        program, usr = self.program, call[1]

        if program.is_launch(unit, call):
            yield SCRIPTS
        if usr:
            yield from (*program.reached(usr), *self.ended_by(call), *(program.found_by_name(usr) if call[2] not in SAME_THING or len(call[5]) != 1 else ()))
        if call[2] == "operator()":
            yield from ((unit.path, key) for key in (*program.called_closures(unit, call), *program.closures_behind(unit, call)))
            yield from (self._promised_in(unit, call[4]) or {SCRIPTS}) if program.is_quiet(unit, call[4]) else ()
        for item in program.handed_over(unit, call):
            yield from self._run_by(unit, item)

    def ended_by(self, call: tuple) -> Iterator[str]:
        """The destructors that a handle or a container may run when it changes, because its type names their class."""

        callee = self.program.callees.get(call[1], {})

        if callee.get("owner", "audited") != "audited" and -1 in callee["writes"] and call[2] not in LOOKERS and call[3] not in BORROWING_HANDLES:
            for name in CLASS_NAME.findall(call[1].partition("@F@")[0]):
                yield from self._ends.get(name, ())

    def _run_from(self, unit, value) -> Iterator:
        """The same for whoever calls the callbacks of a value."""

        yield from self._promised_in(unit, value)

        for item in self.program.callbacks_in(unit, value):
            keys = self.program.named_closures(unit, item)
            yield from ((unit.path, key) for key in keys)

            if item[0] == "function":
                yield from self.program.reached(item[1])
            elif not keys and item[0] in ("var", "member", "call"):
                yield SCRIPTS

    def runs(self, unit, call: tuple) -> bool:
        """Whether a call runs scripts, which may change data even where a ban stands around them."""

        known = self._known.get(id(call))

        if known is None or known[0] is not call:
            known = self._known[id(call)] = call, any(item in self.found for item in self._run_by(unit, call))

        return known[1]
