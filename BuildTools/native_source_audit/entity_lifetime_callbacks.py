"""What becomes of callbacks: whether a call that gets a lambda runs it before it returns, keeps it for later, or both.

A lambda that runs inside a call belongs to the code around it: it has the same locks, and what it does happens there.
A lambda that is kept runs when nothing of what the function knew holds any more.  Which of the two it is follows from
the bodies of the callees and never from ``FO_DEFERRED``, which is for the reader and has to tell the truth.  An object
that a function creates for itself keeps nothing longer than the function runs, so a callback in it is followed through
the methods called on it.  A function whose body no file shows, and that no table below names, may do both.
"""

from __future__ import annotations

import re
from collections import defaultdict, deque
from typing import Iterator

from native_source_audit.common import Finding
from native_source_audit.entity_lifetime_ast import ANY_FIELD, CONTAINERS, HANDLES, JOBS, READING_ALGORITHMS, is_empty_value
from native_source_audit.entity_lifetime_flow import (
    ALGORITHM, ELEMENT_ACCESS, FACTORIES, FUNCTION_OBJECTS, PASS_THROUGH, RUN_AT_ONCE, SCOPE_GUARDS, THIS, Program, Unit, library_name, unwrap, walk,
)


MISLEADING_MARK = "MisleadingDeferredMark"
RUNS, KEEPS, MAY_RUN = "runs", "keeps", "may run"
AWAITED = "awaited"  # A thread runs it, for whose end the function itself waits
HOLDS = "holds "  # Before the place in ``this`` where a method or a constructor leaves the callback
Fate = frozenset[str]
NEITHER: Fate = frozenset()
UNSEEN: Fate = frozenset({KEEPS, MAY_RUN})
OBJECT = -1  # Index of ``this`` among the parameters
MAX_PATH = 4  # Fields of fields that a place may lead through
REPEATED = "+"  # After a field that leads to the next object of the same kind, as in a linked list, any number of times
PAIR = ("first", "second")
VALUE_CLASSES = CONTAINERS | HANDLES | {"unique_ptr", "unique_del_ptr", "unique_del_nptr", "initializer_list", "reference_wrapper"}  # As good as what they are made of
# Containers that keep the callback which they get with their constructor, and ask it for the order or the equality of their elements at every use
ORDERED = {"set", "multiset", "map", "multimap", "priority_queue", "unordered_set", "unordered_map", "table"}
CONTAINER_WRITES = {
    "emplace_back", "push_back", "push_front", "emplace_front", "insert", "emplace", "emplace_hint", "insert_or_assign", "try_emplace", "push", "assign", "resize",
}
ENTRANCES = {"emplace", "emplace_hint", "insert", "insert_or_assign", "try_emplace"}  # Lead to what they have put into a container
SEARCHES = {"find", "find_if", "lower_bound", "upper_bound", "remove_if", "unique", "partition", "min_element", "max_element", "equal_range"}  # Lead into their range
ITERATORS = SEARCHES | ENTRANCES | {"load", "begin", "end", "cbegin", "cend", "rbegin", "rend", "data", "extract", "mapped", "next", "prev", "operator+", "operator-", "operator++", "operator--", "operator|"}
SAME_VALUE = PASS_THROUGH | FUNCTION_OBJECTS | ELEMENT_ACCESS | ITERATORS | {"emplace_back", "emplace_front"}
HARMLESS = {"operator==", "operator!=", "operator<", "operator<=", "operator>", "operator>=", "operator<=>", "erase"}
ELEMENT_CLASS = re.compile(r"\$((?:@[A-Z]+@\w+)*@S@(\w+))")  # The classes in the same name
SIGNATURE = re.compile(r"(?<=[#*&])F(?:(?![#*&]F)[^()])*\([^()]*\)")  # What a function object in it gets and returns; the classes there are no elements
FUNCTION_ELEMENT = re.compile(rf"@S@(?:{'|'.join(sorted(FUNCTION_OBJECTS))})\b")  # In the Clang name of a container of function objects
KEPT_FOR_LATER = JOBS | {"set_callback"}  # Those that only store it


def settle_callbacks(program: Program) -> None:
    """Tell the lambdas that run inside a call from those that run later."""

    fates = CallbackFates(program)
    fates.solve()

    for unit in program.units.values():
        unit.runs = {}

    for function, key in fates.lambdas():
        unit = program.units[function["unit"]]
        entry = unit.lambdas[key]
        question = ("lambda", function["usr"], entry["pattern"] or key)
        fate = fates.answers[question]
        trace = fates.trace(question)
        is_held = bool(held_places(fate))
        entry["held"] = held_places(fate)
        entry["givers"] = None  # The methods that give it on from the fields of its object; unknown for one that goes elsewhere at once
        entry["misleading"] = entry["deferred"] and RUNS in fate and not fate & {KEEPS, AWAITED} and not is_held

        if question[-1] == key and trace is not None:
            for callee, line in sorted(trace.runs):
                unit.runs.setdefault((function["usr"], callee, line), []).append(key)

            for name in sorted(trace.ends):
                unit.ends.setdefault(name, []).append(key)

        # A lambda that no call gets is read where the function itself calls it, or else as one that runs later
        if fate:
            entry["deferred"] = not fate & {RUNS, MAY_RUN}
        if fate & {KEEPS, AWAITED} or is_held:
            unit.kept.add(key)
        if AWAITED in fate and KEEPS not in fate and not is_held:
            unit.awaited.add(key)
        if is_held and not fate & {KEEPS, AWAITED}:
            entry["givers"] = sorted({item[1] for item in fates.later_uses(function, question[-1]) if fates.answers[item] & {KEEPS, AWAITED}})
        if entry["givers"] == []:
            unit.own.add(key)


def callback_mark_findings(program: Program) -> list[Finding]:
    """``FO_DEFERRED`` on a lambda that nobody keeps longer than the call lasts that runs it."""

    findings = []

    for function in program.functions.values():
        for key, owner in program.units[function["unit"]].owners.items():
            entry = program.units[function["unit"]].lambdas[key]

            if owner is function and entry.get("misleading"):
                message = f"{function['name']}: this callback is FO_DEFERRED, but the call that gets it runs it before it returns; remove the mark"
                findings.append(Finding(entry["path"], entry["line"], "error", MISLEADING_MARK, message, function["name"]))

    return findings


def joined(path: str, rest: str) -> str:
    """A place inside another one."""

    fields: list[str] = []

    for name in filter(None, (*path.split("."), *rest.split("."))):
        if fields and fields[-1].removesuffix(REPEATED) == name.removesuffix(REPEATED):
            fields[-1] = name.removesuffix(REPEATED) + REPEATED
        else:
            fields.append(name)

    return ".".join(fields)


def below(path: str, name: str) -> set[str]:
    """What is left of a place behind a field; nothing for one that is elsewhere in the object."""

    first, _separator, rest = path.partition(".")

    if first.removesuffix(REPEATED) not in (name, ANY_FIELD):
        return set()

    return {rest, path} if first.endswith(REPEATED) else {rest}


def way_to(function: dict, node) -> tuple[int, str] | None:
    """The parameter, or the object, from which a function comes to a field, and the fields on its way there."""

    path = ""

    while isinstance(node, tuple) and node:
        node = unwrap(node, SAME_VALUE)

        if isinstance(node, tuple) and node[0] == "member":
            path, node = joined(node[1], path), node[2]
        elif isinstance(node, tuple) and node[0] == "var":
            indexes = [index for index, param in enumerate(function["params"]) if param[0] == node[1]]
            return (OBJECT, path) if node[1] == THIS else (indexes[0], path) if indexes else None
        else:
            return None

    return None


def orders_of(program: Program, call: tuple) -> set[int]:
    """The arguments of a call that a container keeps as its order or its hash: a constructor takes them by reference, and its elements in a list or through iterators."""

    is_container = call[2] == call[3] and call[2] in ORDERED and call[1] in program.callees and not CallbackTrace._is_copy(call[1])
    return program.callees[call[1]]["functions"] & program.callees[call[1]]["reads"] if is_container else set()


def held_places(fate: Fate) -> set[str]:
    return {item.removeprefix(HOLDS) for item in fate if item.startswith(HOLDS)}


class CallbackFates:
    """Answers for lambdas and for parameters that get them; one that changes is asked for again by whoever used it.

    A question is ``('lambda', function, key)``, ``('parameter', function, index, path)`` or
    ``('lambda parameter', function, key, index, path)``; ``path`` leads through the fields of the argument, or of the
    object when the index is ``OBJECT``, to the callback.  ``('own', function, OBJECT, path)`` asks what a method does with
    a callback that leads to the very object that has it.
    """

    def __init__(self, program: Program) -> None:
        self.program = program
        self.answers: dict[tuple, Fate] = {}
        self.unseen: set[str] = set()  # Functions that got a callback and show no body
        self._homes: dict[tuple[str, str], str] = {}  # The lambda in whose body another one is created
        self._traces: dict[tuple, CallbackTrace | None] = {}
        self._bodies: dict[str, list[str]] = {}
        self._ways: dict[str, set[tuple[str, int, str]]] = {}  # By the name of a field: the functions that name it, and the way to it from their object or from a parameter
        self._methods: dict[tuple[str, ...], list[str]] = {}  # Classes, each with its bases, and the methods that an object of theirs may run
        self._users: dict[tuple, set[tuple]] = {}
        self._queue: deque[tuple] = deque()
        self._waiting: set[tuple] = set()
        self._asking: tuple | None = None

    def lambdas(self) -> Iterator[tuple[dict, str]]:
        for unit in self.program.units.values():
            for key, function in unit.owners.items():
                yield function, key

    def solve(self) -> None:
        for function, key in self.lambdas():
            unit = self.program.units[function["unit"]]

            for node in walk(unit.lambdas[key]["body"]):
                if node[0] == "lambda":
                    self._homes[function["usr"], node[1]] = key

        for function, key in self.lambdas():
            self.ask(("lambda", function["usr"], key))

        self._settle()

        # What an object has in its fields goes on in its methods
        size = 0

        while size != len(self.answers):
            size = len(self.answers)

            for function, key in self.lambdas():
                for question in self.later_uses(function, key):
                    self.ask(question)

            self._settle()

    def _settle(self) -> None:
        # An answer only grows, and the length of a place is limited, so the queue empties
        while self._queue:
            question = self._queue.popleft()
            self._waiting.discard(question)
            trace = self.trace(question)
            self._asking = question
            answer = self.answers[question] | (trace.follow() if trace is not None else NEITHER)

            if answer != self.answers[question]:
                self.answers[question] = answer

                for user in self._users[question]:
                    self._await(user)

        self._asking = None

    def later_uses(self, function: dict, key: str) -> list[tuple]:
        """What to ask about a callback that an object has in its fields: any method, also one of a base or of an heir, may give it on or put it into another field."""

        classes = function["classes_this"]
        places = held_places(self.answers["lambda", function["usr"], key]) if classes else set()
        pending, result = sorted(places), []

        if pending and classes not in self._methods:
            self._methods[classes] = [item["usr"] for item in self.program.functions.values() if item["parent"] in classes or classes[0] in item["classes_this"]]

        while pending:
            place = pending.pop()

            for usr in self._methods[classes]:
                question = ("own", usr, OBJECT, place)
                result.append(question)
                more = held_places(self.answers.get(question, NEITHER)) - places
                places |= more
                pending.extend(sorted(more))

            result.extend(self._uses_by_others(place, self._methods[classes]))

        return result

    def _uses_by_others(self, place: str, methods: list[str]) -> list[tuple]:
        """The same for whoever is no method of the object: others reach the field by a way of their own, and a part of the object has it itself."""

        if not self._ways:
            self._ways = defaultdict(set)

            for usr, function in self.program.functions.items():
                for node in walk(self.program.trees_of(function)):
                    if node[0] == "member" and (way := way_to(function, node)) is not None:
                        self._ways[node[1]].add((usr, *way))

        name = place.rpartition(".")[2].removesuffix(REPEATED)
        ways = [way for way in sorted(self._ways[name]) if way[1] != OBJECT or (way[0] not in methods and ("." in way[2] or "." in place))]
        return [("own" if way[1] == OBJECT else "parameter", *way) for way in ways]

    def ask(self, question: tuple) -> Fate:
        if question not in self.answers:
            self.answers[question] = NEITHER
            self._users[question] = set()
            self._await(question)
        if self._asking is not None:
            self._users[question].add(self._asking)

        return self.answers[question]

    def _await(self, question: tuple) -> None:
        if question not in self._waiting:
            self._waiting.add(question)
            self._queue.append(question)

    def bodies(self, usr: str) -> list[str]:
        """Every parsed body that a call may run, with the constructors behind a factory."""

        if usr not in self._bodies:
            seen = {self.program.resolve(usr), *self.program.constructors(usr)}
            queue = [*seen]

            while queue:
                for item in self.program.derived.get(queue.pop(), ()):
                    if item not in seen:
                        seen.add(item)
                        queue.append(item)

            self._bodies[usr] = sorted(item for item in seen if item in self.program.functions)

        return self._bodies[usr]

    def is_audited(self, usr: str) -> bool:
        return self.program.callees.get(usr, {}).get("owner") == "audited"

    def trace(self, question: tuple) -> CallbackTrace | None:
        if question not in self._traces:
            self._traces[question] = self._new_trace(question)

        return self._traces[question]

    def _new_trace(self, question: tuple) -> CallbackTrace | None:
        kind, usr, *rest = question
        function = self.program.functions[usr]
        unit = self.program.units[function["unit"]]

        if kind == "lambda":
            home = self._homes.get((usr, rest[0]))
            around = unit.lambdas[home] if home is not None else function
            return CallbackTrace(self, unit, function, around["body"], rest[0], "", around["params"])

        entry = unit.lambdas[rest[0]] if kind == "lambda parameter" else function
        index, path = rest[-2:]

        if index != OBJECT and not entry["params"]:
            return None

        # Whatever a pack stands for comes after the named parameters
        name = entry["params"][min(index, len(entry["params"]) - 1)][0] if index != OBJECT else THIS
        return CallbackTrace(self, unit, function, entry["body"], name, path, entry["params"], is_own=kind == "own")


class CallbackTrace:
    """Follows one callback through one body: the variables that have it, and where in the objects of this body it is.

    A place is a path of fields, empty for the callback itself.  An object that the body has created goes away with it, so
    it keeps nothing for later; what is put into ``this`` is for the caller to judge, who knows how long that object lives.
    """

    def __init__(self, fates: CallbackFates, unit: Unit, function: dict, tree, name: str, path: str, params: list, *, is_own: bool = False) -> None:
        self.fates = fates
        self.unit = unit
        self.function = function
        self.places: dict[str, set[str]] = {name: {path}}
        self.fate: Fate = NEITHER
        self.runs: set[tuple[str, int]] = set()  # Calls that run it, by callee and line
        self.ends: set[str] = set()  # Variables whose destructor runs it
        self._start = name
        self._is_own = is_own  # The callback leads to ``this``, which has it
        self._follows_this = name not in unit.lambdas  # A lambda that ``this`` has got is one that is kept, whatever happens to it there
        self._tree = tree
        self._nodes = list(self._all_nodes(tree))
        self._values = self._declared(params)
        self._later = self._given_later()
        self._named = {id(unwrap(value)): name for name, value in self._values.items()}
        self._awaited = self._variables_with("join") - self._variables_with("detach") - {THIS}

    def follow(self) -> Fate:
        self.fate = NEITHER
        self.runs, self.ends = set(), set()
        self._find_places()
        self._scan(self._tree)
        self._end_objects()
        return self.fate

    def _bodies(self, key: str) -> list:
        entry = self.unit.lambdas.get(key)
        return [entry["body"], *(self.unit.lambdas[item]["body"] for item in entry["instances"].values())] if entry is not None else []

    def _all_nodes(self, tree) -> Iterator[tuple]:
        seen: set[str] = {self._start}
        stack = [tree]

        while stack:
            for node in walk(stack.pop()):
                yield node

                if node[0] == "lambda" and node[1] not in seen:
                    seen.add(node[1])
                    stack.extend(self._bodies(node[1]))

    def _declared(self, params: list) -> dict[str, object]:
        """Variables of this body with the values they start with; nothing for a parameter, which is a value of its own."""

        result: dict[str, object] = {name: None for name, _kind in params if name != self._start}

        for node in self._nodes:
            if node[0] == "decl":
                result[node[1]] = node[3]
            elif node[0] == "range":
                result.update((name, node[3]) for name in node[1])
            elif node[0] == "lambda" and node[1] in self.unit.lambdas:
                result.update((name, None) for name, _kind in self.unit.lambdas[node[1]]["params"])

        return result

    def _given_later(self) -> dict[str, list]:
        """The values with which a pointer or an iterator of this body goes to another place; a step to the next element is none."""

        result: dict[str, list] = {}

        for node in self._nodes:
            is_iterator = node[0] == "call" and node[2] == "operator=" and bool(node[5])
            target, value = (unwrap(node[4]), node[5][0]) if is_iterator else (unwrap(node[1]), node[2]) if node[0] == "assign" else (None, None)
            names = self.unit.iterators if is_iterator else self.unit.borrowed - self.unit.references

            if isinstance(target, tuple) and target[0] == "var" and target[1] in names and all(item != target for item in walk(value)):
                result.setdefault(target[1], []).append(value)

        return result

    def _variables_with(self, method: str) -> set[str]:
        """The variables of this body for which, or for an element of which, it calls a method."""

        places = [self._place(node[4]) for node in self._nodes if node[0] == "call" and node[2] == method and node[4] is not None]
        return {place[0] for place in places if place is not None}

    # Where the callback is

    @staticmethod
    def _behind(node):
        """The value itself: not its handle, not an iterator, not the pair of a container and not the copy of a closure."""

        while True:
            node = unwrap(node, SAME_VALUE)

            if not isinstance(node, tuple):
                return node
            if node[0] == "member" and node[1] in PAIR:
                node = node[2]
            elif node[0] == "call" and node[2] == "operator()" and node[5] and _is_search(node):
                node = node[5][0]
            elif node[0] == "call" and node[2] == node[3] and node[2].startswith("(lambda") and node[5]:
                node = node[5][0]
            else:
                return node

    def paths(self, node) -> set[str]:
        """Where in a value the callback is."""

        node = self._behind(node)

        if not isinstance(node, tuple) or not node:
            return set()
        if node[0] in ("var", "lambda"):
            return self.places.get(node[1], set())
        if node[0] == "member":
            return {rest for path in self.paths(node[2]) for rest in below(path, node[1])}
        if node[0] == "cond":
            return self.paths(node[2]) | self.paths(node[3])
        if node[0] == "record":
            return {joined(name, path) for name, value in node[1] for path in self.paths(value)}
        if node[0] == "other":
            found = {path for item in node[1] for path in self.paths(item)}
            return found if len(node[1]) == 1 else self._in_some_field(found)  # A list of values looks like a record without names

        return self._built(node) if node[0] == "call" and node[2] == node[3] else set()

    @staticmethod
    def _in_some_field(paths: set[str]) -> set[str]:
        return paths | {joined(ANY_FIELD, path) for path in paths}

    def _built(self, node: tuple) -> set[str]:
        """Where a new object has the callback that its constructor got."""

        _kind, usr, name, _parent, _target, arguments, _line, _returns = node

        if self.fates.bodies(usr):
            return {place for index, argument in enumerate(arguments) for path in self.paths(argument) for place in held_places(self._receiver(node, index, path))}
        if name in VALUE_CLASSES or self._is_copy(usr):
            found = {path for argument in arguments for path in self.paths(argument)}
            return found if len(arguments) == 1 else self._in_some_field(found)

        return set()

    @staticmethod
    def _is_copy(usr: str) -> bool:
        """Whether a constructor that no body shows gets another object of its class, whatever the arguments of a template are."""

        owner, _separator, signature = usr.rpartition("@F@")
        given = signature.partition("#")[2].rstrip("#").lstrip("&1").partition(">#")[0]
        return bool(signature) and given == f"${owner.removeprefix('c:').partition('>#')[0]}"

    def _place(self, node, seen: frozenset[str] = frozenset()) -> tuple[str, str] | None:
        """The object of this body, or ``this``, that a value is a part of, and where in it; nothing for an object from elsewhere, and where it may be one of several."""

        path = ""

        while isinstance(node, tuple) and node:
            if node[0] == "other" and len(node[1]) == 1:
                node = node[1][0]
            elif node[0] == "member" and node[1] in PAIR:
                node = node[2]
            elif node[0] == "member" and node[1] not in self.unit.borrowed:
                path, node = joined(node[1], path), node[2]
            elif node[0] == "call" and node[2] in SAME_VALUE:
                value = node[4] if node[4] is not None else node[5][0] if node[5] else None
                node = self._pointee(value) if node[3] in HANDLES and node[2] != node[3] else value
            elif node[0] == "call" and node[2] == node[3] and len(node[5]) == 1 and self._is_copy(node[1]):
                node = node[5][0]
            elif node[0] == "var" and node[1] in self._values and self._leads_elsewhere(node[1]):
                values = [value for value in (self._values[node[1]], *self._later.get(node[1], ())) if node[1] not in seen and not is_empty_value(value)]
                places = {self._place(value, seen | {node[1]}) for value in values}
                place = places.pop() if len(places) == 1 else None
                is_field = node[1] in self.unit.parts and not self._is_found(node[1])
                return (place[0], joined(joined(place[1], ANY_FIELD if is_field else ""), path)) if place is not None else None
            elif node[0] == "var" and node[1] not in self.unit.borrowed and (node[1] == THIS or node[1] in self._values):
                return node[1], path
            else:
                return None

        return None

    def _leads_elsewhere(self, name: str) -> bool:
        """Whether a variable is a reference or an iterator and not an object of its own."""

        return self._is_found(name) or name in self.unit.borrowed or name in self.unit.iterators

    def _is_found(self, name: str) -> bool:
        """Whether a variable has what a search or an insertion gives, or one half of that."""

        value, seen = self._values[name], {name}

        while isinstance(value, tuple) and value:
            if value[0] == "other" and len(value[1]) == 1:
                value = value[1][0]
            elif value[0] == "var" and name in self.unit.parts and value[1] in self._values and value[1] not in seen:
                seen.add(value[1])
                value = self._values[value[1]]
            else:
                break

        return isinstance(value, tuple) and bool(value) and value[0] == "call" and (value[2] in ITERATORS or _is_search(value))

    def _pointee(self, node):
        """The variable whose address a smart pointer of this body got, or the smart pointer for whose sake the object was created."""

        name = None

        while isinstance(node, tuple) and node:
            if node[0] == "other" and len(node[1]) == 1:
                node = node[1][0]
            elif node[0] == "var" and node[1] in self.unit.handles:
                if node[1] in self.unit.borrowed or node[1] not in self._values or node == name:
                    return None

                name, node = node, self._values[node[1]]
            elif node[0] == "call" and node[2] in FACTORIES:
                return name
            elif node[0] == "call" and node[2] in PASS_THROUGH | HANDLES:
                node = node[4] if node[4] is not None else node[5][0] if node[5] else None
            else:
                return node if node[0] == "var" else None

        return None

    def _find_places(self) -> None:
        """Every place of the callback in this body: copies, captures, containers, records and objects that keep it."""

        size = -1

        while size != sum(map(len, self.places.values())):
            size = sum(map(len, self.places.values()))

            for node in self._nodes:
                if node[0] == "decl":
                    self._name(node[1], self._of_part(node[1], self.paths(node[3])))
                elif node[0] == "range":
                    for name in node[1]:
                        self._name(name, self._of_part(name, self.paths(node[3])))
                elif node[0] == "assign":
                    self._put(node[1], self.paths(node[2]))
                elif node[0] == "expr" and self._is_base(node[1]):
                    self._put(("var", THIS), self.paths(node[1]))
                elif node[0] == "call":
                    self._put_by_call(node)

            for name, captured in self.unit.captures.items():
                if captured:
                    self._name(name, self.paths(captured[0]))

    def _of_part(self, name: str, paths: set[str]) -> set[str]:
        """A name of a structured binding stands for some field of the value."""

        return paths | {rest for path in paths if path for rest in below(path, path.partition(".")[0].removesuffix(REPEATED))} if name in self.unit.parts else paths

    def _name(self, name: str, paths: set[str]) -> None:
        if paths:
            self.places.setdefault(name, set()).update(path for path in paths if path.count(".") < MAX_PATH)

    def _put(self, target, paths: set[str]) -> None:
        place = self._place(target) if paths else None

        if place is not None and (place[0] != THIS or self._follows_this):
            self._name(place[0], {joined(place[1], path) for path in paths})

    def _put_by_call(self, node: tuple) -> None:
        name, target = node[2], node[4]
        stored = list(self._stored(node))

        for place, paths in stored:
            self._put(place, paths)

        if not stored and target is not None and not self._gives_on(node) and name != node[3] and self._place(target) is not None:
            self._put(target, held_places(self._answer(node)))

    def _gives_on(self, node: tuple) -> bool:
        """Whether a call only shows the way to a value; a method of the project that is called the same does what its body says."""

        return node[2] in SAME_VALUE and not self.fates.is_audited(node[1])

    def _stored(self, node: tuple) -> Iterator[tuple[object, set[str]]]:
        """What a call that is known by its name puts where: an assignment, an exchange, an insertion into a container, or an algorithm that writes into a range."""

        name, target, arguments = node[2], node[4], node[5]
        sides = [*([] if target is None else [target]), *arguments]

        if name in ("operator=", "store", "exchange", "swap") and len(sides) > 1:
            yield sides[0], self.paths(sides[1])

            if name == "swap":
                yield sides[1], self.paths(sides[0])
        elif self._fills_container(node):
            yield target, self._given(node)
        elif self._fills_range(node):
            # Any argument of it may end up in any range that it may change
            for index in sorted(self.fates.program.callees[node[1]]["lends"]):
                yield arguments[index], {path for argument in (*arguments[:index], *arguments[index + 1:]) for path in self.paths(argument)}

    def _fills_container(self, node: tuple) -> bool:
        return node[2] in CONTAINER_WRITES and not self.fates.bodies(node[1])

    @staticmethod
    def _fills_range(node: tuple) -> bool:
        return ALGORITHM.match(node[3]) is not None and library_name(node) not in READING_ALGORITHMS | RUN_AT_ONCE

    def _given(self, node: tuple) -> set[str]:
        """What a container gets; one that builds its element from several values has them in fields of it."""

        given = node[5][1:] if node[2] == "emplace_hint" else node[5]  # The hint is a place in the container itself
        found = {path for argument in given for path in self.paths(argument)}
        return self._in_some_field(found) if "emplace" in node[2] else found

    def _is_base(self, node) -> bool:
        """Whether an expression of a constructor is what makes the part of the object that belongs to its base class."""

        return self.function["owns_this"] and isinstance(node, tuple) and node[0] == "call" and node[2] == node[3]

    # What happens to it

    def _scan(self, node) -> None:
        if isinstance(node, list):
            for item in node:
                self._scan(item)
        elif not isinstance(node, tuple) or not node:
            return
        elif node[0] == "call":
            self._call(node)
        elif node[0] == "lambda":
            self._scan(self.unit.values_of(node))
            self._inside(node[1])
        elif node[0] == "assign":
            self._keep(node[1], self.paths(node[2]))
            self._scan([node[1], node[2]])
        elif node[0] in ("ret", "throw"):
            if any(self.paths(item) for item in (node[1] if isinstance(node[1], list) else [node[1]])):
                self.fate |= {KEEPS}

            self._scan(node[1])
        elif node[0] == "expr" and self._is_base(node[1]):
            self._keep(("var", THIS), self.paths(node[1]))
            self._scan(node[1])
        else:
            for item in node[1:]:
                self._scan(item)

    def _keep(self, target, paths: set[str]) -> None:
        """The callback gets into an object: one of this body, ``this``, or one that may outlive both."""

        if not paths:
            return

        place = self._place(target)

        if place is None:
            self.fate |= {KEEPS}
        elif any(joined(place[1], path).count(".") >= MAX_PATH for path in paths):
            self.fate |= UNSEEN
        elif place[0] == THIS:
            self.fate |= {HOLDS + joined(place[1], path) for path in paths}

    def _call(self, node: tuple) -> None:
        name, target, arguments = node[2], node[4], node[5]
        stored = list(self._stored(node))
        answer = NEITHER

        for place, paths in stored:
            self._keep(place, paths)

        if name == "operator()" and "" in self.paths(target):
            answer |= {RUNS}
        if self._fills_container(node):
            is_open = any(paths for _place, paths in stored) and self._builds_objects(node)
            answer |= NEITHER if not is_open else {AWAITED} if self._waits_for(self._place(target)) else UNSEEN
        elif (not stored or self._fills_range(node)) and (name in RUN_AT_ONCE or not self._gives_on(node)):
            answer |= self._answer(node)

            # What a new object holds is followed with the object itself, or ends here with one that has no name
            if name != node[3]:
                self._keep(target, held_places(answer))
            elif id(node) not in self._named:
                answer |= self._destroyed(node, held_places(answer))

        self.fate |= {item for item in answer if not item.startswith(HOLDS)}

        if answer & {RUNS, MAY_RUN}:
            self.runs.add((node[1], node[6]))

        self._scan([target, *arguments])

    def _waits_for(self, place: tuple[str, str] | None) -> bool:
        """Whether this body waits for the thread, or for all threads, in a variable."""

        return place is not None and place[0] in self._awaited

    def _builds_objects(self, node: tuple) -> bool:
        """Whether objects in a container may run what they get where nobody sees it: in their constructor, or in a destructor of their own."""

        container, is_left = node[1].partition("@F@")[0], 1

        while is_left:
            container, is_left = SIGNATURE.subn("", container)

        has_ending = any(f"c:{place}@F@~{name}#" in self.fates.program.functions for place, name in ELEMENT_CLASS.findall(container))
        return has_ending or ("emplace" in node[2] and FUNCTION_ELEMENT.search(container) is None)

    def _answer(self, node: tuple) -> Fate:
        """What a call does with the callback in its arguments and in the object it is called on."""

        name, target, arguments = node[2], node[4], node[5]
        given = [(index, path) for index, argument in enumerate(arguments) for path in self.paths(argument)]
        fate = NEITHER.union(*(self._receiver(node, index, path) for index, path in given))

        if name == "operator()" or target is None:
            return fate

        places = [path for path in self.paths(target) if path]
        bodies = self.fates.bodies(node[1]) if places else []

        if places and not bodies and self.fates.is_audited(node[1]):
            return fate | UNSEEN
        if self._is_own and self._place(target) == (THIS, ""):
            # Every method of the object is asked for itself
            return fate

        return fate.union(*(self.fates.ask(("parameter", body, OBJECT, path)) for body in bodies for path in places))

    def _end_objects(self) -> None:
        """The destructor of an object of this body has the last chance to run what the object holds."""

        for name, value in self._values.items():
            value = unwrap(value)

            if name in self.places and isinstance(value, tuple) and value[0] == "call" and value[2] == value[3]:
                answer = self._destroyed(value, self.places[name])
                self.fate |= answer

                if answer & {RUNS, MAY_RUN}:
                    self.ends.add(name)

    def _destroyed(self, node: tuple, places: set[str]) -> Fate:
        """What the destructor of an object, given by its constructor call, does with the callback in it."""

        bodies = self.fates.bodies(f"{node[1].partition('@F@')[0]}@F@~{node[3]}#") if places else []
        answer = NEITHER.union(*(self.fates.ask(("parameter", body, OBJECT, path)) for body in bodies for path in places))
        return frozenset(item for item in answer if not item.startswith(HOLDS))

    def _inside(self, key: str) -> None:
        """The callback is used by another lambda, so it runs, or is kept, when that one is."""

        if "" in self.places.get(key, ()) or key not in self.unit.lambdas:
            return

        saved, self.fate = self.fate, NEITHER
        self._scan(self._bodies(key))
        inner, self.fate = self.fate, saved

        if inner:
            outer = self.fates.ask(("lambda", self.function["usr"], key))

            # Whoever only leads to the object finds the callback there when it runs, and has to end in time itself
            if self._is_own and not any(name in self.places for name in self.unit.captured(key) - {THIS}):
                self.fate |= inner
                return

            if RUNS in outer:
                self.fate |= inner

            self.fate |= outer - {RUNS}

    def _receiver(self, node: tuple, index: int, path: str) -> Fate:
        """What a call does with the callback in one of its arguments."""

        _kind, usr, name, parent, target, _arguments, _line, _returns = node

        if name in SCOPE_GUARDS:
            return frozenset({RUNS})
        if name in HARMLESS or (name == parent and name.startswith("(lambda")):
            return NEITHER  # The copy of a closure is the callback itself

        value = unwrap(target)
        keys = [self.unit.instance(value[1], usr)] if name == "operator()" and isinstance(value, tuple) and value[0] == "lambda" else self.fates.program.called_closures(self.unit, node)
        questions = [("lambda parameter", self.function["usr"], key, index, path) for key in keys] or [("parameter", body, index, path) for body in self.fates.bodies(usr)]

        if questions:
            return NEITHER.union(*(self.fates.ask(question) for question in questions))
        if ALGORITHM.match(parent) or name in RUN_AT_ONCE:
            return frozenset({RUNS})
        if name in KEPT_FOR_LATER:
            return frozenset({AWAITED if self._waits_for((self._named.get(id(node), ""), "")) else KEEPS})
        if not path and index in orders_of(self.fates.program, node):
            return UNSEEN
        if name == parent and (name in VALUE_CLASSES or self._is_copy(usr)):
            return NEITHER  # The new object is followed instead

        self.fates.unseen.add(f"{parent}::{name}" if parent else name)
        return UNSEEN


def _is_search(node: tuple) -> bool:
    """Whether a call of a std::ranges algorithm returns an iterator into its first argument."""

    return ALGORITHM.match(node[3]) is not None and node[3].strip("_").removesuffix("_fn").lower() in SEARCHES
