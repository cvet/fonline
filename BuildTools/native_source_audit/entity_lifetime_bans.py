"""Proof that scripts which the engine runs in the middle of its own work leave the world as it is.

The other proofs take property writes and predicates for harmless: below a ``WorldChangeBan`` the server refuses to give an
entity another holder, to attach critters to each other, to change the link between a player and a critter, to change the
static items of a map, to end a life and to give locks away.  It refuses at run time, by a call of ``VerifyInactive``, and
only where somebody has written that call.  So whoever may run below a ban has to make it before anything that it reaches
changes the world: a script method, a function that runs where no tree shows the call, and a callback, since only its caller
knows when it runs.

A function has asked when every way out of it has; a change that comes after the question on every path is answered for, and
any other one goes on to the callers.  A callback belongs to the function around it only where that function calls it, or a
library function does before it returns.  Every other one is judged where it is written, whoever keeps it and however it
gets there, so nobody needs to know which callbacks an object holds.  Only a job, a thread and the main loop start on a stack
of their own, where no ban is alive.
"""

from __future__ import annotations

from collections import defaultdict, deque
from typing import Iterable, Iterator, NamedTuple

from native_source_audit.common import Finding
from native_source_audit.entity_lifetime_ast import BAN_CLASS, BORROWING_HANDLES, CONTAINERS, KEEPING_HANDLES, STATICS, UNRESOLVED
from native_source_audit.entity_lifetime_flow import (
    ALGORITHM, FACTORIES, FUNCTION_OBJECTS, LOOKERS, OBJECTS, PASS_THROUGH, RUN_AT_ONCE, SCOPE_GUARDS, Program, describe, unwrap, walk,
)


UNGUARDED_CHANGE = "WorldChangeWithoutBanCheck"
QUESTION = "VerifyInactive"
# Methods that end an entity, or give it another holder or another critter to go with
ENDS_OR_MOVES = {"SetParent", "MarkAsDestroying", "MarkAsUnloading", "MarkAsDestroyed", "AddAttachedCritter", "RemoveAttachedCritter"}
ENTITY_CLASSES = {"Entity", "ServerEntity", "Critter", UNRESOLVED}
LINK = "link"  # Source of a field that joins a player and a critter
STATIC_MAP = "StaticMap"  # Its own functions are judged where somebody calls them: a map that nobody else knows yet may be filled
STATIC_PLACES = CONTAINERS | KEEPING_HANDLES | BORROWING_HANDLES | {STATIC_MAP}
CASTS = {"cast_from_void"}  # They only tell what an address leads to, so whoever writes through the result answers for that
STARTERS = {("work_thread", "add_job"), ("WorkerPool", "Submit"), ("fo", "run_thread"), ("Application", "RunMainLoop")}
# Who has to ask before a change: the function itself, nobody below a ban of its own, or one of its callbacks by the key of the lambda
ITSELF, NOBODY, STARTED = "itself", "nobody", "started"
UNJUDGED = "unjudged"  # A callback that has no body where the question could stand
KEEPS, RUNS, STARTS = "keeps", "runs", "starts"  # What a call does with the callbacks among its arguments
ANYTHING = ("other", [])  # An expression that names no variable of the function


class Change(NamedTuple):
    line: int
    callee: str  # The function that goes on to the change, or nothing at the change itself
    name: str = ""


class BanProof:
    """For every function, the first changes of the world that it reaches before somebody has asked whether they are allowed."""

    def __init__(self, program: Program) -> None:
        self.program = program
        self.asked: set[str] = set()  # Functions that return only after the question
        self.questioned: set[str] = set()  # Functions that put it at all: one that never returns has asked nobody
        self.open: dict[str, dict[str, Change]] = {}  # By function and by who has to ask
        self.early: dict[str, dict[str, list[tuple]]] = {}  # The same for all calls and assignments that may run without the question before them
        self.named: dict[str, set[bool]] = defaultdict(set)  # Functions used as values, and whether that starts a stack of their own
        self._hidden = {usr for _path, _line, usr in program.outside}
        self._callers: dict[str, set[str]] = defaultdict(set)
        self._settle()

        # A change that was open only until its caller was known to ask must not hold on through a recursion
        self.open = {}
        self._settle()

    def _settle(self) -> None:
        queue = deque(self.program.locks.needs)
        waiting = set(queue)

        while queue:
            usr = queue.popleft()
            waiting.discard(usr)
            before = usr in self.asked, usr in self.questioned, self.is_open(usr)
            body = _Body(self, usr)

            if body.run(self.program.functions[usr]["body"], False):
                self.asked.add(usr)
            if body.has_question:
                self.questioned.add(usr)

            self.open[usr], self.early[usr] = body.changes, body.early

            if (usr in self.asked, usr in self.questioned, self.is_open(usr)) != before:
                queue.extend(self._callers[usr] - waiting)
                waiting |= self._callers[usr]

    def is_open(self, usr: str) -> bool:
        return ITSELF in self.open.get(usr, ())

    def bodies(self, usr: str, caller: str) -> list[str]:
        found = self.program.locks.bodies(usr) if usr else []

        for body in found:
            self._callers[body].add(caller)

        return found

    def must_ask(self, usr: str) -> str:
        """Who may call a function where no tree shows it, or an empty string when its callers can answer for it."""

        function = self.program.functions[usr]

        if function["export"]:
            return "a script"
        if usr in self._hidden or function["implicit"] or function["owns_this"] or function["name"].endswith("operator="):
            return "the compiler"
        if usr in self.program.taken and self.named.get(usr) != {True}:
            return "whoever has a pointer to it"

        return "a library" if self.program.locks.is_foreign(usr) else ""

    def reached_below_bans(self) -> Iterator[tuple[str, tuple]]:
        """All calls and assignments that may run below a ban, because nobody asks before them, each with its function."""

        pending = [(usr, asker) for usr in self.early for asker in self.early[usr] if asker != STARTED and (asker not in (ITSELF, NOBODY) or self.must_ask(usr))]
        seen = set(pending)

        while pending:
            usr, asker = pending.pop()

            for node in self.early[usr].get(asker, ()):
                yield usr, node

                called = {(body, who) for body in (self.program.locks.bodies(node[1]) if node[0] == "call" and node[1] else ()) for who in (ITSELF, NOBODY)}
                pending.extend(called - seen)
                seen |= called

    def path(self, change: Change) -> str:
        names, seen = [], set()

        while change.callee and change.callee not in seen:
            seen.add(change.callee)
            names.append(self.program.functions[change.callee]["name"])
            change = self.open.get(change.callee, {}).get(ITSELF, Change(0, ""))

        return " -> ".join([*names, *filter(None, [change.name])])


class _Body:
    """One body, read in the order in which it runs.

    ``asked`` tells whether the question has been put on every path that gets to a place, so it is true where none does.
    """

    def __init__(self, proof: BanProof, usr: str) -> None:
        self.proof = proof
        self.program = proof.program
        self.usr = usr
        self.function = self.program.functions[usr]
        self.unit = self.program.units[self.function["unit"]]
        self.changes: dict[str, Change] = {}
        self.early: dict[str, list[tuple]] = defaultdict(list)
        self.has_question = False
        self._asker = ITSELF
        self._receiver = KEEPS
        self._line = self.function["line"]
        self._exits: list[bool] = []  # Whether the question has been put at each return
        self._at_switch = False  # The same where the cases of a switch start
        self._results: dict[tuple[str, bool, str], bool] = {}  # Lambdas that were read, by what was known then

    def run(self, body, asked: bool) -> bool:
        """Read a whole body; the answer is whether the question has been put on every way out of it."""

        outer, self._exits = self._exits, []
        asked = self.read(body, asked) and all(self._exits)
        self._exits = outer
        return asked

    def read(self, node, asked: bool) -> bool:
        """Follow a statement or an expression; the answer is whether the question has been put after it."""

        if isinstance(node, list):
            for item in node:
                asked = self.read(item, asked)

            return asked
        if not isinstance(node, tuple) or not node:
            return asked

        asker = self._asker
        asked = self._follow(node, asked)

        # A ban lasts as long as the block, or the lone statement, that it is declared in
        if node[0] not in ("decls", "ban", "case"):
            self._asker = asker

        return asked

    def _follow(self, node: tuple, asked: bool) -> bool:
        kind = node[0]

        if kind == "call":
            return self._call(node, asked)
        if kind in ("lambda", "var", "function"):
            return self._value(node, asked)
        if kind in ("if", "cond"):
            asked = self.read(node[1], asked)
            return all([self.read(side, asked) for side in node[2:4]])
        if kind == "ret":
            self._exits.append(self.read(node[1], asked))
            return True
        if kind == "case":
            return self.read(node[1], asked and self._at_switch)
        if kind == "decl" and node[1] in self.unit.closures:
            return self.read(self._captures(node[3]), asked)

        if kind == "ban":
            self._asker = NOBODY
        elif kind in ("and", "or"):
            asked = self.read(node[1], asked)
            self.read(node[2], asked)
        elif kind == "range":
            asked = self.read(node[3], asked)
            self.read(node[4], asked)
        elif kind == "loop":
            asked = self.read([node[1], node[2]], asked)
            self.read(node[4], asked)
            self.read(node[3], asked)
        elif kind == "do":
            self.read([node[1], node[2]], asked)
        elif kind == "switch":
            asked = self.read(node[1], asked)
            outer, self._at_switch = self._at_switch, asked
            self.read(node[2], asked)
            self._at_switch = outer
        elif kind == "try":
            inside = self.read(node[1], asked)
            self.read(node[2], asked)
            asked = asked if node[2] else inside
        elif kind == "assign":
            # The right side runs first
            asked = self.read([node[2], node[1]], asked)
            self._change_data(node, asked)
        elif kind == "other":
            asked = self._in_any_order(node[1], asked)
        else:
            asked = self.read([item for item in node[1:] if isinstance(item, (tuple, list))], asked)

        return asked or kind in ("throw", "break", "continue")

    def _in_any_order(self, items: Iterable, asked: bool) -> bool:
        """Expressions whose order C++ leaves open, so that none of them can count on what another one asks."""

        return any([self.read(item, asked) for item in items]) or asked

    # Calls and callbacks

    def _call(self, node: tuple, asked: bool) -> bool:
        _kind, usr, name, parent, target, arguments, line, returns = node
        unit = self.unit
        self._line = line
        called = [unit.instance(key, usr) for key in self.program.named_closures(unit, target)] if name == "operator()" else []
        told = [unit.lambdas[key]["params"] for key in called]
        receiver = self._receiver
        self._receiver = KEEPS
        asked = self.read(self._captures(target) if called else target, asked)
        self._receiver = self._what_becomes(node, receiver)

        # What a lambda does with a callback is read there when all that its parameter stands for is known
        followed = {index for params in told for index, (param, _kind) in enumerate(params) if param in unit.closures}
        asked = self._in_any_order([self._captures(item) if index in followed else item for index, item in enumerate(arguments)], asked)
        self._receiver = receiver

        if called:
            asked = all([self._run(key, asked) for key in called])
        if name == QUESTION and parent == BAN_CLASS:
            self.has_question = True
            self._found(Change(line, "", f"{parent}::{name}"), True)
            return True
        if name in ENDS_OR_MOVES and parent in ENTITY_CLASSES:
            self._found(Change(line, "", f"{parent}::{name}"), asked)

        # The copy of a lambda is no function that anybody could read
        if returns == "function" and not name.startswith("(lambda"):
            self._hand_on(usr, "a callback from ")

        self._change_data(node, asked)
        bodies = self.proof.bodies(usr, self.usr)

        for body in bodies:
            self.has_question |= body in self.proof.questioned

            if self.proof.is_open(body) or (self._asker == NOBODY and body in self.proof.asked & self.proof.questioned):
                self._found(Change(line, body), asked)

        return asked or (bool(bodies) and all(body in self.proof.asked for body in bodies))

    def _what_becomes(self, call: tuple, receiver: str) -> str:
        """What a call does with a callback that it gets; *receiver* is the same for the call that gets its result."""

        _kind, usr, name, parent = call[:4]

        if receiver == STARTS or (parent, name) in STARTERS:
            return STARTS
        if name in PASS_THROUGH | FUNCTION_OBJECTS:
            return receiver

        is_library = self.program.callees.get(usr, {}).get("owner", "audited") != "audited"
        return RUNS if is_library and (name in RUN_AT_ONCE | SCOPE_GUARDS or ALGORITHM.match(parent) is not None) else KEEPS

    def _captures(self, value) -> list:
        """What runs where a lambda is written, whose body runs where somebody calls it."""

        value = unwrap(value)
        return self.unit.values_of(value) if isinstance(value, tuple) and value and value[0] == "lambda" else []

    def _value(self, node: tuple, asked: bool) -> bool:
        """A function as a value: whoever gets it may call it at any time, so it has to ask by itself."""

        if node[0] == "function":
            self.proof.named[node[1]].add(self._receiver == STARTS)
            self._hand_on(node[1])
            return asked

        asked = self.read(self._captures(node), asked)

        for key in self.program.named_closures(self.unit, node):
            if self._receiver == RUNS:
                self._run(key, asked)
            elif key in self.unit.lambdas:
                is_started = self._receiver == STARTS and self.unit.lambdas[key]["deferred"]
                asker, self._asker = self._asker, STARTED if is_started else key
                self._run(key, False)
                self._asker = asker

        return asked

    def _run(self, key: str, asked: bool) -> bool:
        """A lambda that runs here; the answer is whether the question has been put when it is over."""

        place = key, asked, self._asker

        if key in self.unit.lambdas and place not in self._results:
            self._results[place] = asked  # As far as a call of itself inside it is concerned
            receiver, self._receiver = self._receiver, KEEPS
            self._results[place] = all([self.run(self.unit.lambdas[item]["body"], asked) for item in (key, *self.unit.lambdas[key]["instances"].values())])
            self._receiver = receiver

        return self._results.get(place, asked)

    def _hand_on(self, usr: str, what: str = "") -> None:
        """A callback is judged by its body, so a function that gives one or is one needs a body, and no change is one by itself."""

        callee = self.program.callees.get(usr, {"parent": "", "name": ""})
        what += "::".join(filter(None, [callee["parent"], callee["name"]]))

        if self._receiver == STARTS:
            return
        if self.program.locks.is_unseen(usr):
            self.changes.setdefault(UNJUDGED, Change(self._line, "", f"{what}, whose body no file shows"))
        elif callee["name"] in ENDS_OR_MOVES and callee["parent"] in ENTITY_CLASSES:
            self.changes.setdefault(UNJUDGED, Change(self._line, "", f"{what}, which changes the world"))

    # Changes

    def _found(self, change: Change, asked: bool) -> None:
        # Below a ban of the function itself the question does not help: it always refuses
        if not asked or self._asker == NOBODY:
            self.changes.setdefault(self._asker, change)

    def _change_data(self, node: tuple, asked: bool) -> None:
        """Links and static items change without a function that is known by its name."""

        if not asked or self._asker == NOBODY:
            self.early[self._asker].append(node)

        for place in self.program.changed_by(self.unit, node):
            field = unwrap(place)

            if isinstance(field, tuple) and field and field[0] == "member" and field[7] == LINK:
                self._found(Change(field[6], "", field[1]), asked)
            elif node[0] == "call" and self._names_statics(node, place) and self._is_shared(place) and not self._answers_itself(node, place):
                is_named = isinstance(field, tuple) and field and field[0] in ("var", "member")
                self._found(Change(node[6], "", describe(place) if is_named else "a list of static items"), asked)

    def _names_statics(self, call: tuple, place) -> bool:
        """Whether a call changes a static map, or a list or a handle that leads to static items."""

        _kind, usr, name, parent, target = call[:5]

        # A literal is no place, and an object has functions of its own for its changes
        if self.function["parent"] == STATIC_MAP or name in CASTS or place is None or (place[0] == "member" and place[4] in OBJECTS):
            return False
        if place is target:
            owner = usr.partition("@F@")[0]
            # No object has a list of another type, so that one belongs to whoever runs now
            return parent in STATIC_PLACES and STATICS.search(owner) is not None and (parent not in CONTAINERS or owner in self.program.static_lists)

        return STATICS.search(usr) is not None

    def _answers_itself(self, call: tuple, place) -> bool:
        """Whether a callee is blamed for what it changes behind an argument: a reference leaves that to whoever has the object."""

        index = next((index for index, item in enumerate(call[5]) if item is place), -1)
        bodies = [self.program.functions[usr] for usr in self.proof.bodies(call[1], self.usr)] if index >= 0 else []
        return bool(bodies) and all(index < len(body["params"]) and body["params"][index][0] not in self.program.units[body["unit"]].references for body in bodies)

    def _is_shared(self, place) -> bool:
        """Whether others may know what changes: no variable of this function, and no object that it has just made."""

        name = self.program.variable_behind(self.unit, place)

        if name is None:
            # Whoever has forbidden changes before a constructor runs knows nothing about its object
            return self._asker != ITSELF or not self.program.is_new_part(self.unit, self.function, place)

        value = self._value_of(name)
        source = unwrap(value)
        found = source[2] if isinstance(source, tuple) and source and source[0] == "call" else ""

        if found in FACTORIES:
            return False
        if self.program.is_behind(self.unit, place, name):
            return value is None or self._is_shared(value)

        # An iterator and a part of something else lead on; whoever gives a list by reference answers for it
        leads_on = name in self.unit.references or name in self.unit.parts or (found in LOOKERS and place != ("var", name))
        return leads_on and value is not None and self._is_shared(value)

    def _value_of(self, name: str):
        """What a variable stands for: nothing that is known for a parameter, and anything for one that gets another value later."""

        value = None

        for node in walk(self.program.trees_of(self.function)):
            if (node[0] == "assign" and node[1] == ("var", name)) or (node[0] == "call" and node[2] == "operator=" and node[4] == ("var", name)):
                return ANYTHING
            if (node[0] == "decl" and node[1] == name) or (node[0] == "range" and name in node[1]):
                value = node[3]

        return value


def ban_findings(program: Program) -> Iterable[Finding]:
    """Changes of the world that may come below a ban, because nobody has asked before them."""

    proof = BanProof(program)

    for usr, changes in proof.open.items():
        function = program.functions[usr]
        unit = program.units[function["unit"]]

        for asker, change in changes.items():
            text = f"{function['name']} reaches {proof.path(change)}"

            if asker == NOBODY:
                yield _finding(function["path"], function["name"], change, f"{text} below a WorldChangeBan of its own; end the ban before the change")
            elif asker == UNJUDGED:
                message = f"{function['name']} hands on {change.name}; write a callback here that asks WorldChangeBan::VerifyInactive, because it may run below a ban"
                yield _finding(function["path"], function["name"], change, message)
            elif asker == ITSELF and proof.must_ask(usr):
                yield _finding(function["path"], function["name"], change, f"{text} before WorldChangeBan::VerifyInactive; ask here, because {proof.must_ask(usr)} may call it below a ban")
            elif asker in unit.lambdas and not asker.endswith("~"):
                message = f"a callback of {text} before WorldChangeBan::VerifyInactive; ask in the callback, because whoever gets it may call it below a ban"
                yield _finding(unit.lambdas[asker]["path"], function["name"], change, message)


def _finding(path: str, name: str, change: Change, message: str) -> Finding:
    return Finding(path, change.line, "error", UNGUARDED_CHANGE, message, name)
