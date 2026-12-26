"""Path-sensitive part of the entity-lifetime audit over the trees of ``entity_lifetime_ast.py``.

A *launch* is a call that may run scripts: a function marked ``FO_LTA_RUNS_SCRIPTS``, a function object without
``FO_LTA_NO_SCRIPTS`` or a function of the same file that reaches one of them.  After a launch every entity the function
knows is *unchecked* until ``IsDestroyed()``/``IsDestroying()`` or a function of the same file proves it alive again.
Nothing is a launch below an ``EntityDestructionBan``: the server refuses to destroy entities while one is alive.
Contracts of functions from other files come only from their declarations.
"""

from __future__ import annotations

from collections import defaultdict, deque
from dataclasses import dataclass, field, replace
from typing import Iterable, Iterator, Mapping, NamedTuple


# Calls that return the same entity, or a list with the same entities, as their object or first argument
PASS_THROUGH = {
    "operator->", "operator*", "operator bool", "get", "hold_ref", "try_hold_ref", "as_ptr", "as_nptr", "cast", "dyn_cast", "from_addref",
    "forward", "make_nptr", "make_ptr", "move", "nptr", "ptr", "refcount_nptr", "refcount_ptr", "require_ptr", "require_refcount_ptr",
    "take_not_null", "release_ownership", "exchange", "value",
}
LIST_COPY = {"copy_hold_ref", "vec_transform", "reverse"}
ELEMENT_ACCESS = {"operator[]", "front", "back", "at"}
FUNCTION_OBJECTS = {"function", "copyable_function", "move_only_function", "function_ref", "fu2_function"}
SCOPE_GUARDS = {"scope_exit", "scope_fail", "scope_success"}
FORWARDING_FACTORIES = {"make_refcounted", "make_unique", "make_shared"}
ALIVE_CHECKS = {"IsDestroyed", "IsDestroying"}
EVENT_CLASS = "EntityEventWrapper"
MAX_INLINE_DEPTH = 4
MAX_ROUNDS = 12
THIS = "this"


class Launch(NamedTuple):
    line: int
    name: str
    usr: str


class Use(NamedTuple):
    root: str
    launch: Launch
    line: int
    what: str


@dataclass(frozen=True)
class State:
    """What one path knows about entities; a missing state (``None``) is an unreachable path."""

    unchecked: Mapping[str, Launch] = field(default_factory=dict)
    absent: frozenset[str] = frozenset()  # Known to be null here
    owned: frozenset[str] = frozenset()  # Being destroyed by this very function
    facts: Mapping[str, tuple[frozenset, frozenset]] = field(default_factory=dict)  # What a true and a false bool prove alive

    def checked(self, root: str | None) -> State:
        if root is None or root not in self.unchecked:
            return self
        return replace(self, unchecked={key: value for key, value in self.unchecked.items() if key != root})

    def forgotten(self, root: str) -> State:
        state = self.checked(root)

        if any(root == name or root in proof[0] | proof[1] for name, proof in state.facts.items()):
            facts = {name: (proof[0] - {root}, proof[1] - {root}) for name, proof in state.facts.items() if name != root}
            state = replace(state, facts=facts)
        if root in state.absent or root in state.owned:
            state = replace(state, absent=state.absent - {root}, owned=state.owned - {root})
        return state

    def with_unchecked(self, root: str, launch: Launch) -> State:
        return replace(self, unchecked={**self.unchecked, root: launch})

    def with_absent(self, root: str) -> State:
        return replace(self.checked(root), absent=self.absent | {root})

    def with_owned(self, root: str) -> State:
        return replace(self.checked(root), owned=self.owned | {root})

    def after_launch(self, roots: Iterable[str], launch: Launch) -> State:
        added = {root: launch for root in roots if root not in self.absent and root not in self.owned}
        return replace(self, unchecked={**added, **self.unchecked}, facts={})


def join(left: State | None, right: State | None) -> State | None:
    if left is None:
        return right
    if right is None or left is right:
        return left

    facts = {name: (proof[0] & right.facts[name][0], proof[1] & right.facts[name][1]) for name, proof in left.facts.items() if name in right.facts}
    return State({**right.unchecked, **left.unchecked}, left.absent & right.absent, left.owned & right.owned, facts)


def walk(node, *, skip_lambdas: bool = True) -> Iterator[tuple]:
    """Every tuple node below *node* in no particular order."""

    stack = [node]

    while stack:
        item = stack.pop()

        if isinstance(item, list):
            stack.extend(item)
        elif isinstance(item, tuple) and item:
            if isinstance(item[0], str):
                yield item
            stack.extend(child for child in item if isinstance(child, (tuple, list)))


def unwrap(node, names: set[str] = PASS_THROUGH | FUNCTION_OBJECTS):
    """The value behind smart-pointer accessors, moves and function-object wrappers."""

    while isinstance(node, tuple) and node[0] == "call" and node[2] in names:
        if node[4] is not None and node[2] != "from_addref":
            node = node[4]
        elif node[5]:
            node = node[5][0]
        else:
            break

    return node


def callback_value(node):
    """What an initializer puts into a function object; an empty one puts nothing."""

    value = unwrap(node)
    empty = isinstance(value, tuple) and value[0] == "call" and value[2] in FUNCTION_OBJECTS and value[4] is None and not value[5]
    return None if empty else value


def is_ban(statement) -> bool:
    return isinstance(statement, tuple) and statement[0] == "decls" and ("ban",) in statement[1]


@dataclass
class Unit:
    path: str
    lambdas: dict[str, dict]
    captures: dict[str, tuple]
    quiet_variables: set[str]
    functions: list[dict] = field(default_factory=list)
    kinds: dict[str, str] = field(default_factory=dict)
    closures: dict[str, list[str]] = field(default_factory=dict)  # Local function objects built only from lambdas
    owners: dict[str, dict] = field(default_factory=dict)  # Lambda key to the function that creates it


class Program:
    """All parsed units with the contracts read from declarations and the facts derived inside each file."""

    def __init__(self) -> None:
        self.units: dict[str, Unit] = {}
        self.functions: dict[str, dict] = {}
        self.callees: dict[str, dict] = {}
        self.declarations: dict[str, dict[tuple, dict]] = defaultdict(dict)
        self.bases: dict[str, set[str]] = defaultdict(set)
        self.derived: dict[str, set[str]] = defaultdict(set)
        self.effects: set[str] = set()
        self.needs_this: set[str] = set()
        self.summaries: dict[str, tuple] = {}
        self.builders: dict[str, dict[str, int]] = {}
        self.launch_paths: dict[str, tuple[str, str]] = {}
        self._loud: dict[str, bool] = {}

    def add(self, path: str, response: dict) -> None:
        unit = Unit(path, response["lambdas"], response["captures"], response["quiet_variables"])
        self.units[path] = unit

        for usr, function in response["functions"].items():
            # A function defined in a header is parsed by every unit that includes it
            if usr in self.functions:
                continue

            function["unit"] = path
            self.functions[usr] = function
            unit.functions.append(function)

        for usr, callee in response["callees"].items():
            known = self.callees.setdefault(usr, callee)
            known["runs_scripts"] |= callee["runs_scripts"]
            known["provides_cover"] |= callee["provides_cover"]

            for name in ("accepts", "no_scripts", "owns", "covers"):
                known[name] |= callee[name]

        for usr, declarations in response["declarations"].items():
            for item in declarations:
                self.declarations[usr][(item["path"], item["line"], item["column"])] = item

        for derived, base in response["overrides"]:
            self.bases[derived].add(base)
            self.derived[base].add(derived)

    def finish(self) -> None:
        for unit in self.units.values():
            self._index_unit(unit)

        for function in self.functions.values():
            builder = self._record_builder(function)

            if builder:
                self.builders[function["usr"]] = builder

    # Indexes

    def _index_unit(self, unit: Unit) -> None:
        assigned: dict[str, list] = defaultdict(list)
        local_calls: list[tuple] = []

        for function in unit.functions:
            unit.kinds.update(function["params"])
            self._index_tree(unit, function, function["body"], assigned, local_calls)

        for name, (_expression, kind) in ((key, value) for key, value in unit.captures.items() if value):
            unit.kinds[name] = kind

        while True:
            for name, values in assigned.items():
                keys = [value[1] for value in values if isinstance(value, tuple) and value[0] == "lambda"]

                if keys and len(keys) == len([value for value in values if value is not None]):
                    unit.closures[name] = keys
                else:
                    unit.closures.pop(name, None)

            # A callback handed to a local lambda becomes the value of its parameter, which may name new closures
            pending, local_calls = local_calls, []

            for call in pending:
                keys = self.called_closures(unit, call)

                if not keys:
                    local_calls.append(call)

                for key in keys:
                    for (name, _kind), argument in zip(unit.lambdas[key]["params"], call[5]):
                        assigned[name].append(callback_value(argument))

            if len(local_calls) == len(pending):
                break

    def _index_tree(self, unit: Unit, function: dict, tree, assigned: dict[str, list], local_calls: list[tuple]) -> None:
        for node in walk(tree):
            if node[0] == "decl":
                unit.kinds[node[1]] = node[2]
                assigned[node[1]].append(callback_value(node[3]))
            elif node[0] == "range":
                unit.kinds.update((name, node[2]) for name in node[1])
            elif node[0] == "assign" and isinstance(node[1], tuple) and node[1][0] == "var":
                assigned[node[1][1]].append(callback_value(node[2]))
            elif node[0] == "call" and node[2] == "operator=" and node[4] is not None and node[4][0] == "var" and node[5]:
                assigned[node[4][1]].append(callback_value(node[5][0]))
            elif node[0] == "call" and node[2] == "operator()":
                local_calls.append(node)
            elif node[0] == "lambda" and node[1] in unit.lambdas and node[1] not in unit.owners:
                entry = unit.lambdas[node[1]]
                unit.owners[node[1]] = function
                unit.kinds.update(entry["params"])
                self._index_tree(unit, function, entry["body"], assigned, local_calls)

    def _record_builder(self, function: dict) -> dict[str, int]:
        """Fields of the record a function returns, by the parameter each entity field was built from."""

        parameters = {name: index for index, (name, _kind) in enumerate(function["params"])}
        returned = [unwrap(node[1]) for node in walk(function["body"]) if node[0] == "ret"]
        records = [value for value in returned if isinstance(value, tuple) and value[0] == "record"]

        if len(records) != 1:
            return {}

        result = {}

        for name, value in records[0][1]:
            source = unwrap(value)

            if isinstance(source, tuple) and source[0] == "var" and source[1] in parameters:
                result[name] = parameters[source[1]]

        return result

    # Contracts

    def resolve(self, usr: str) -> str:
        """The function a call refers to: a template instantiation shares the body and marks of its template."""

        if usr in self.functions or usr in self.declarations:
            return usr

        template = self.callees.get(usr, {}).get("template")
        return template if template and (template in self.functions or template in self.declarations) else usr

    def ancestors(self, usr: str) -> Iterator[str]:
        seen, queue = {usr}, deque([usr])

        while queue:
            item = queue.popleft()
            yield item

            for base in self.bases.get(item, ()):
                if base not in seen:
                    seen.add(base)
                    queue.append(base)

    def is_marked(self, usr: str) -> bool:
        for item in self.ancestors(self.resolve(usr)):
            if self.callees.get(item, {}).get("runs_scripts") or any(entry["runs_scripts"] for entry in self.declarations.get(item, {}).values()):
                return True

        return self.callees.get(usr, {}).get("runs_scripts", False)

    def provides_cover(self, usr: str) -> bool:
        """Whether a declaration of the function or of a method it overrides promises covered results."""

        items = {usr, *self.ancestors(self.resolve(usr))}
        return any(
            self.callees.get(item, {}).get("provides_cover") or any(entry["provides_cover"] for entry in self.declarations.get(item, {}).values())
            for item in items
        )

    def is_template(self, usr: str) -> bool:
        return any(item["template"] for item in self.declarations.get(usr, {}).values())

    def header_declarations(self, usr: str) -> list[dict]:
        """Declarations other files can see; empty for a function that only its own source file knows."""

        return [item for item in self.declarations.get(usr, {}).values() if not item["path"].endswith((".cpp", ".cc", ".cxx", ".c"))]

    def parameter_marks(self, usr: str, name: str) -> set[int]:
        marks = set(self.callees.get(usr, {}).get(name, ()))
        resolved = self.resolve(usr)

        if resolved != usr:
            marks |= self.callees.get(resolved, {}).get(name, set())

        return marks

    def accepts(self, usr: str, index: int) -> bool:
        pack = self.callees.get(usr, {}).get("pack")
        return index in self.parameter_marks(usr, "accepts") or (pack is not None and index >= pack)

    # Effects

    def is_quiet(self, unit: Unit, target) -> bool:
        target = unwrap(target)

        if not isinstance(target, tuple):
            return False
        if target[0] == "member":
            return target[3]

        return target[0] == "var" and target[1] in unit.quiet_variables

    def immediate_calls(self, unit: Unit, tree, *, banned_too: bool = False) -> Iterator[tuple]:
        """Calls that run before the tree finishes and may destroy: lambdas kept for later and banned scopes are left out."""

        seen: set[str] = set()
        stack = [tree]

        while stack:
            item = stack.pop()

            if isinstance(item, list):
                stack.extend(item)
                continue
            if not isinstance(item, tuple) or not item:
                continue
            if item[0] == "lambda":
                if item[1] in unit.lambdas and item[1] not in seen and not unit.lambdas[item[1]]["deferred"]:
                    seen.add(item[1])
                    stack.append(unit.lambdas[item[1]]["body"])
                continue
            if item[0] == "call":
                yield item

                for key in self.called_closures(unit, item):
                    if key not in seen:
                        seen.add(key)
                        stack.append(unit.lambdas[key]["body"])

                stack.extend((item[4], *item[5]))
                continue
            if item[0] == "assign" and isinstance(item[1], tuple) and item[1][0] == "member" and self.is_lambda(item[2]):
                continue
            if item[0] == "seq" and not banned_too:
                stack.extend(item[1][:next((index for index, child in enumerate(item[1]) if is_ban(child)), None)])
                continue

            stack.extend(child for child in item if isinstance(child, (tuple, list)))

    @staticmethod
    def called_closures(unit: Unit, call: tuple) -> list[str]:
        """Lambdas of this file that a call through a local function object runs."""

        target = unwrap(call[4]) if call[2] == "operator()" else None
        return unit.closures.get(target[1], []) if isinstance(target, tuple) and target[0] == "var" else []

    @staticmethod
    def is_lambda(node) -> bool:
        node = unwrap(node)
        return isinstance(node, tuple) and node[0] == "lambda"

    def is_function_object_launch(self, unit: Unit, call: tuple) -> bool:
        if call[2] != "operator()" or call[3] not in FUNCTION_OBJECTS:
            return False

        return not self.called_closures(unit, call) and not self.is_quiet(unit, call[4])

    def is_launch(self, unit: Unit, call: tuple) -> bool:
        return self.is_function_object_launch(unit, call) or (bool(call[1]) and self.runs_scripts(call[1]))

    def runs_scripts(self, usr: str) -> bool:
        """A mark or a body that reaches a script; the marks alone are enough when only some files are read."""

        if usr not in self._loud:
            self._loud[usr] = self.resolve(usr) in self.effects or self.is_marked(usr)

        return self._loud[usr]

    def tree_launches(self, unit: Unit, tree) -> bool:
        return any(self.is_launch(unit, call) for call in self.immediate_calls(unit, tree))

    def loud_callback(self, unit: Unit, value) -> str:
        """What makes a callback value able to run scripts, or an empty string."""

        value = unwrap(value)

        if not isinstance(value, tuple):
            return ""

        keys = [value[1]] if value[0] == "lambda" else unit.closures.get(value[1], []) if value[0] == "var" else []

        for key in keys:
            for call in self.immediate_calls(unit, unit.lambdas[key]["body"]):
                if self.is_launch(unit, call):
                    return self.launch_path(call[1]) if call[1] else describe(call[4])

        named = value[0] in ("var", "member") or (value[0] == "call" and value[7] == "function" and value[2] not in FUNCTION_OBJECTS)

        if not keys and named and not self.is_quiet(unit, value):
            return f"{value[2] if value[0] == 'call' else describe(value)} has no FO_LTA_NO_SCRIPTS"

        return ""

    def compute_effects(self) -> None:
        """Whole-program truth about who can run scripts, independent of the marks that are checked against it."""

        callers: dict[str, set[str]] = defaultdict(set)
        self.effects = set()
        self.launch_paths = {}
        self._loud = {}

        for usr, function in self.functions.items():
            unit = self.units[function["unit"]]

            for call in self.immediate_calls(unit, function["body"]):
                if call[1]:
                    callers[self.resolve(call[1])].add(usr)
                if self.is_function_object_launch(unit, call) and usr not in self.effects:
                    self.effects.add(usr)
                    self.launch_paths[usr] = ("", describe(call[4]))

        for derived, bases in self.bases.items():
            for base in bases:
                callers[derived].add(base)

        # A function without a parsed body, or with a template body, is known only by its mark
        for usr in {*callers, *self.declarations}:
            if (usr not in self.functions or self.is_template(usr)) and usr not in self.derived and self.is_marked(usr):
                self.effects.add(usr)

        queue = deque(self.effects)

        while queue:
            item = queue.popleft()

            for caller in callers.get(item, ()):
                if caller not in self.effects:
                    self.effects.add(caller)
                    self.launch_paths[caller] = (item, "")
                    queue.append(caller)

    def launch_path(self, usr: str) -> str:
        names: list[str] = []
        usr = self.resolve(usr)
        seen: set[str] = set()

        while usr and usr not in seen and len(names) < 8:
            seen.add(usr)
            function = self.functions.get(usr) or self.callees.get(usr)

            if function is None:
                break

            names.append(function["name"])
            usr, target = self.launch_paths.get(usr, ("", ""))

            if target:
                names.append(target)
                break

        return " -> ".join(names)

    # Facts derived inside a file

    def slots(self, function: dict) -> list[tuple]:
        if "_slots" not in function:
            items: list[tuple] = [(index, name) for index, (name, kind) in enumerate(function["params"]) if kind == "entity"]

            if function["entity_this"]:
                items.append((THIS, THIS))

            function["_slots"] = items

        return [*function["_slots"], *function.get("_fields", ())]

    def find_record_fields(self) -> None:
        """Entity fields read off a record parameter, so ``IsCurrent(record)`` can prove ``record.Field`` alive."""

        for unit in self.units.values():
            for function in unit.functions:
                records = {name: index for index, (name, kind) in enumerate(function["params"]) if kind == ""}
                fields = {
                    ((records[node[2][1]], node[1]), f"{node[2][1]}.{node[1]}")
                    for node in walk(function["body"])
                    if node[0] == "member" and isinstance(node[2], tuple) and node[2][0] == "var" and node[2][1] in records
                }
                function["_fields"] = sorted(fields, key=str)

        for _round in range(MAX_ROUNDS):
            changed = False

            for unit in self.units.values():
                for function in unit.functions:
                    changed |= self._inherit_record_fields(unit, function)

            if not changed:
                break

    def _inherit_record_fields(self, unit: Unit, function: dict) -> bool:
        records = {name: index for index, (name, kind) in enumerate(function["params"]) if kind == ""}
        have = dict(function["_fields"])
        size = len(have)

        for call in self.immediate_calls(unit, function["body"]):
            callee = self.functions.get(call[1])

            if callee is None or not callee.get("_fields") or not records:
                continue

            for index, argument in enumerate(call[5]):
                source = unwrap(argument)

                if isinstance(source, tuple) and source[0] == "var" and source[1] in records:
                    for (slot, name), _root in callee["_fields"]:
                        if slot == index:
                            have[(records[source[1]], name)] = f"{source[1]}.{name}"

        function["_fields"] = sorted(have.items(), key=str)
        return len(have) != size

    def derive(self) -> None:
        self.find_record_fields()
        self._derive_summaries()
        self._derive_needs()

    def _derive_summaries(self) -> None:
        """For each function: which arguments are proven alive when it returns true and when it returns false."""

        self.summaries = {}
        interesting = [function for function in self.functions.values() if self.slots(function)]

        for _round in range(MAX_ROUNDS):
            changed = False

            for function in interesting:
                slots = self.slots(function)
                fresh = Flow(self, function, silent=True).run()
                stale = Flow(self, function, silent=True, unchecked=[root for _slot, root in slots]).run()
                summary = tuple(
                    frozenset(slot for slot, root in slots if state is None or root not in state.unchecked)
                    for state in (fresh.on_true, fresh.on_false, stale.on_true, stale.on_false)
                )

                if self.summaries.get(function["usr"]) != summary:
                    self.summaries[function["usr"]] = summary
                    changed = True

            if not changed:
                break

    def _derive_needs(self) -> None:
        """Entity methods that must not be called on a destroyed entity: by their marker or by what they call."""

        self.needs_this = {usr for usr, function in self.functions.items() if function["entity_this"] and "NOT_DESTROYED" in function["flags"]}
        candidates = [function for function in self.functions.values() if function["entity_this"] and function["usr"] not in self.needs_this]

        for _round in range(MAX_ROUNDS):
            changed = False

            for function in candidates:
                if function["usr"] in self.needs_this:
                    continue

                uses = Flow(self, function, unchecked=[THIS]).run().uses
                inherited = any(derived in self.needs_this for derived in self.derived.get(function["usr"], ()))

                if inherited or any(use.root == THIS and use.launch.line == 0 for use in uses):
                    self.needs_this.add(function["usr"])
                    changed = True

            if not changed:
                break

    def needs_alive_this(self, usr: str) -> bool:
        resolved = self.resolve(usr)
        return resolved in self.needs_this or any(derived in self.needs_this for derived in self.derived.get(resolved, ()))


def describe(node) -> str:
    node = unwrap(node)

    if isinstance(node, tuple):
        if node[0] == "var":
            return node[1].split("@")[0]
        if node[0] == "member":
            return node[1]

    return "function object"


class Flow:
    """One pass over one body. ``uses`` lists the unchecked entities that something needs alive."""

    def __init__(self, program: Program, function: dict, *, silent: bool = False, unchecked: Iterable[str] = ()) -> None:
        self.program = program
        self.function = function
        self.unit = program.units[function["unit"]]
        self.silent = silent
        self.uses: list[Use] = []
        self.on_true: State | None = None
        self.on_false: State | None = None
        self.visited_lambdas: set[str] = set()
        self._aliases: dict[str, str] = {}
        self._tracked: set[str] = {root for _slot, root in program.slots(function)}
        self._loops: list[tuple[list, list | None, int]] = []
        self._switches: list[State | None] = []
        self._inline_returns: list | None = None
        self._inline_stack: list[str] = []
        self._guards: list[list[str]] = []
        self._guard_base = 0
        self._bans = 0
        self._records: dict[str, list[str]] = {}  # Callbacks kept in a field of a local record

        entry = Launch(0, "entry", "")
        accepted = Launch(0, "FO_LTA_ACCEPTS_DESTROYED", "")
        state = {root: entry for root in unchecked}

        for index, (name, kind) in enumerate(function["params"]):
            if kind == "list":
                self._tracked.update((name, name + "[]"))

                if function["export"]:
                    state.setdefault(name, Launch(0, "a script call that lists it", ""))
                    state.setdefault(name + "[]", Launch(0, "a script call that lists it", ""))
            if kind == "entity" and index in function["accepts"]:
                state.setdefault(name, accepted)

        owned = frozenset(name for index, (name, _kind) in enumerate(function["params"]) if index in function["owns"])
        self._entry = State({root: launch for root, launch in state.items() if root not in owned}, frozenset(), owned)

    def run(self) -> Flow:
        end = self.statement(self.function["body"], self._entry)
        self.on_true, self.on_false = join(self.on_true, end), join(self.on_false, end)
        return self

    def run_deferred(self, key: str) -> Flow:
        """A lambda kept for later starts in another context: everything it captured is unchecked."""

        entry = self.unit.lambdas[key]
        own = {name for name, _kind in entry["params"]}
        launch = Launch(0, "the function that stored this callback", "")
        captured: set[str] = set()

        for node in walk(entry["body"]):
            if node[0] == "decl":
                own.add(node[1])
            elif node[0] == "range":
                own.update(node[1])
            elif node[0] == "var":
                captured.add(node[1])

        state = {}

        for name in captured - own:
            kind = self.unit.kinds.get(name, "")

            if kind == "entity" or (name == THIS and self.function["entity_this"]):
                state[name] = launch
            elif kind == "list":
                state[name] = state[name + "[]"] = launch

        self._tracked = set(state)
        self.statement(entry["body"], State(state))
        return self

    # Roots

    def root(self, node) -> str | None:
        """The variable, record field or list element an expression names, after following aliases."""

        node = unwrap(node, PASS_THROUGH | LIST_COPY)

        if not isinstance(node, tuple):
            return None
        if node[0] == "var":
            return self.resolve(node[1])
        if node[0] == "member":
            base = self.root(node[2])

            if node[1] in ("operator bool", "operator->"):
                return base
            if node[4] != "entity" or base is None or base == THIS or self.is_entity(base):
                return None

            key = f"{base}.{node[1]}"
            self._tracked.add(key)
            return self._aliases.get(key, key)
        if node[0] == "call" and node[2] in ELEMENT_ACCESS and node[4] is not None:
            base = self.root(node[4])

            if base is not None and self.unit.kinds.get(base) == "list":
                return base + "[]"

        return None

    def resolve(self, name: str) -> str:
        if name in self._aliases:
            return self._aliases[name]

        capture = self.unit.captures.get(name)

        if capture and capture[0] is not None and name not in self._tracked:
            source = self.root(capture[0])

            if source is not None and source != name:
                self._aliases[name] = source
                return source

            self._tracked.add(name)

        return name

    def is_entity(self, root: str) -> bool:
        return (root == THIS and self.function["entity_this"]) or root.endswith("[]") or "." in root or self.unit.kinds.get(root) == "entity"

    def use(self, state: State | None, root: str | None, line: int, what: str) -> None:
        if state is None or root is None or root not in state.unchecked or self.silent or not self.is_entity(root):
            return

        item = Use(root, state.unchecked[root], line, what)

        if item not in self.uses:
            self.uses.append(item)

    # Expressions

    def visit(self, node, state: State | None) -> State | None:
        if node is None or state is None:
            return state
        if isinstance(node, list):
            for item in node:
                state = self.visit(item, state)
            return state

        kind = node[0]

        if kind in ("var", "bool", "lambda"):
            return state
        if kind in ("and", "or", "not", "call"):
            return join(*self.condition(node, state))
        if kind == "cond":
            yes, no = self.condition(node[1], state)
            return join(self.visit(node[2], yes), self.visit(node[3], no))
        if kind == "throw":
            state = self.visit(node[1], state)
            self.leave(state, 0)
            return None
        if kind == "assign":
            return self.assign(node[1], node[2], state)
        if kind == "member":
            return self.visit(node[2], state)
        if kind == "record":
            return self.visit([value for _name, value in node[1]], state)

        return self.visit(node[1], state)

    def assign(self, target, value, state: State | None) -> State | None:
        state = self.visit(value, state)
        name = target[1] if isinstance(target, tuple) and target[0] == "var" else None

        if isinstance(target, tuple) and target[0] == "member" and isinstance(target[2], tuple) and target[2][0] == "var" and self.program.is_lambda(value):
            self._records.setdefault(target[2][1], []).extend(self.argument_keys(value))

        if name is None or state is None:
            return self.visit(target, state)

        return self.bind(name, value, state)

    def bind(self, name: str, value, state: State) -> State:
        """Give a variable a new value: it inherits the state of the entity it now names."""

        source = self.root(value)
        self._aliases.pop(name, None)
        state = state.forgotten(name)
        self.follow_record(name, value)

        if source is not None and source != name and source in state.unchecked:
            return state.with_unchecked(name, state.unchecked[source])

        return state

    def follow_record(self, name: str, value) -> None:
        """A record built from entities: its fields are other names of the values they came from."""

        while isinstance(value, tuple) and value[0] == "call" and value[1] not in self.program.builders:
            if value[2] not in PASS_THROUGH | {"optional", "emplace"} and value[2] != value[3]:
                return
            if not value[5]:
                return
            value = value[5][0]

        if not isinstance(value, tuple):
            return

        fields: list[tuple[str, str | None]] = []

        if value[0] == "record":
            fields = [(field_name, self.root(item)) for field_name, item in value[1]]
        elif value[0] == "call":
            builder = self.program.builders[value[1]]
            fields = [(field_name, self.root(value[5][index])) for field_name, index in builder.items() if index < len(value[5])]

        for field_name, source in fields:
            self._tracked.add(f"{name}.{field_name}")

            if source is not None:
                self._aliases[f"{name}.{field_name}"] = source

    def condition(self, node, state: State | None) -> tuple[State | None, State | None]:
        if state is None:
            return None, None
        if node is None:
            return state, state

        kind = node[0]

        if kind == "not":
            yes, no = self.condition(node[1], state)
            return no, yes
        if kind == "and":
            left_yes, left_no = self.condition(node[1], state)
            right_yes, right_no = self.condition(node[2], left_yes)
            return right_yes, join(left_no, right_no)
        if kind == "or":
            left_yes, left_no = self.condition(node[1], state)
            right_yes, right_no = self.condition(node[2], left_no)
            return join(left_yes, right_yes), right_no
        if kind == "bool":
            return (state, None) if node[1] else (None, state)
        if kind == "var":
            if node[1] in state.facts:
                return tuple(self.recall(state, roots) for roots in state.facts[node[1]])

            return state, self.without_value(state, self.root(node))
        if kind == "call":
            if node[2] == "operator bool":
                state = self.visit(node[4], state)
                return state, self.without_value(state, self.root(node[4]))

            return self.call(node, state)

        state = self.visit(node, state)
        return state, state

    def without_value(self, state: State | None, root: str | None) -> State | None:
        return state.with_absent(root) if state is not None and root is not None and self.is_entity(root) else state

    @staticmethod
    def recall(state: State, roots: frozenset[str]) -> State:
        """Apply what a remembered condition proved; a launch in between has already dropped the memory."""

        for root in roots:
            state = state.checked(root)

        return state

    def call(self, node: tuple, state: State) -> tuple[State | None, State | None]:
        _kind, usr, name, parent, target, arguments, line, _returns = node

        if name in PASS_THROUGH and usr not in self.program.functions:
            state = self.visit(arguments, self.visit(target, state))
            return state, state
        if name == "operator=" and arguments and target is not None:
            state = self.assign(target, arguments[0], state)
            return state, state

        root = self.root(target)

        if name in ALIVE_CHECKS and root is not None:
            state = self.visit(target, state)
            return state, state.checked(root) if state is not None else None
        if name == "emplace" and root is not None and arguments:
            self.follow_record(root, node)

        keys = self.closure_keys(target) if name == "operator()" else []

        if keys:
            state = self.visit(arguments, state)
            return self.run_closures(keys, arguments, state)

        state = self.visit(arguments, self.visit(target, state))

        if state is None:
            return None, None
        if name == "MarkAsDestroying" and root is not None:
            self.use(state, root, line, "MarkAsDestroying")
            state = state.with_owned(root)

        self.check_arguments(node, state, root)
        launches = self._bans == 0 and self.program.is_launch(self.unit, node)
        launch = Launch(line, describe(target) if name == "operator()" else name, usr)
        state = self.run_argument_lambdas(node, state, launch if launches else None)

        if state is None:
            return None, None

        before = state

        if launches:
            if name == "Fire" and parent == EVENT_CLASS:
                launch = Launch(line, f"{describe(target)}.Fire", usr)
            else:
                self.leave(state.after_launch(self._tracked, launch), 0)

            state = state.after_launch(self.current_roots(), launch)

        return self.apply_summary(node, state, root, before)

    def current_roots(self) -> set[str]:
        return {self._aliases.get(root, root) for root in self._tracked}

    def check_arguments(self, node: tuple, state: State, root: str | None) -> None:
        _kind, usr, name, parent, target, arguments, line, _returns = node
        callee = self.program.callees.get(usr, {})

        if name == "Fire" and parent == EVENT_CLASS and isinstance(target, tuple) and target[0] == "member":
            self.use(state, self.root(target[2]), line, f"the owner of {target[1]}")
        if root is not None and self.program.needs_alive_this(usr):
            self.use(state, root, line, f"{parent}::{name}")
        if name.endswith("Exception") or (callee.get("owner") != "audited" and name not in FORWARDING_FACTORIES):
            return

        for index, argument in enumerate(arguments):
            item = self.root(argument)

            if item is not None and not self.program.accepts(usr, index):
                self.use(state, item, line, f"argument {index + 1} of {name}")

    def apply_summary(self, node: tuple, state: State, root: str | None, before: State) -> tuple[State, State]:
        usr = node[1]
        summary = self.program.summaries.get(usr)

        if summary is None or self.program.functions[usr]["unit"] != self.unit.path:
            return state, state

        roots = {index: self.root(argument) for index, argument in enumerate(node[5])}
        slots = {index: item for index, item in roots.items() if item is not None}

        if root is not None:
            slots[THIS] = root

        for slot in frozenset().union(*summary):
            if isinstance(slot, tuple) and roots.get(slot[0]) is not None:
                key = f"{roots[slot[0]]}.{slot[1]}"
                slots[slot] = self._aliases.get(key, key)

        results = []

        for fresh, stale in ((summary[0], summary[2]), (summary[1], summary[3])):
            result = state

            for slot, item in slots.items():
                if slot in stale or (slot in fresh and item not in before.unchecked):
                    result = result.checked(item)

            results.append(result)

        return results[0], results[1]

    # Lambdas

    def closure_keys(self, target) -> list[str]:
        target = unwrap(target)

        if isinstance(target, tuple) and target[0] == "var":
            return self.unit.closures.get(target[1], [])
        if isinstance(target, tuple) and target[0] == "lambda":
            return [target[1]]

        return []

    def argument_keys(self, argument) -> list[str]:
        value = unwrap(argument)

        if isinstance(value, tuple) and value[0] == "lambda":
            return [value[1]]
        if isinstance(value, tuple) and value[0] == "var":
            return self.unit.closures.get(value[1], []) or self._records.get(value[1], [])

        return []

    def run_closures(self, keys: list[str], arguments: list, state: State | None) -> tuple[State | None, State | None]:
        yes, no = None, None

        for key in keys:
            result = self.run_lambda(key, arguments, state)
            yes, no = join(yes, result[0]), join(no, result[1])

        return yes, no

    def run_lambda(self, key: str, arguments: list | None, state: State | None) -> tuple[State | None, State | None]:
        entry = self.unit.lambdas.get(key)

        if entry is None or state is None or key in self._inline_stack or len(self._inline_stack) >= MAX_INLINE_DEPTH:
            return state, state

        self.visited_lambdas.add(key)

        for index, (name, kind) in enumerate(entry["params"]):
            self._aliases.pop(name, None)
            state = state.forgotten(name)

            if arguments is None or index >= len(arguments) or kind != "entity":
                if kind == "entity":
                    self._tracked.add(name)
                continue

            source = self.root(arguments[index])

            if source is not None and source != name:
                self._aliases[name] = source
            else:
                self._tracked.add(name)

        saved_returns, saved_loops, saved_base = self._inline_returns, self._loops, self._guard_base
        self._inline_returns, self._loops, self._guard_base = [], [], len(self._guards)
        self._inline_stack.append(key)
        end = self.statement(entry["body"], state)
        yes, no = end, end

        for left, right in self._inline_returns:
            yes, no = join(yes, left), join(no, right)

        self._inline_stack.pop()
        self._inline_returns, self._loops, self._guard_base = saved_returns, saved_loops, saved_base
        return yes, no

    def run_argument_lambdas(self, node: tuple, state: State, launch: Launch | None) -> State | None:
        """Lambdas handed to a call run inside it, any number of times and after any scripts the callee starts."""

        _kind, _usr, name, _parent, _target, arguments, _line, _returns = node

        if name in FUNCTION_OBJECTS or name in SCOPE_GUARDS:
            return state

        result: State | None = state

        for argument in arguments:
            for key in self.argument_keys(argument):
                if self.unit.lambdas[key]["deferred"]:
                    continue

                for _pass in range(2):
                    entry = result if launch is None or result is None else join(result, result.after_launch(self.current_roots(), launch))
                    after = join(*self.run_lambda(key, None, entry))
                    result = join(result, after)

        return result

    # Statements

    def statement(self, node, state: State | None) -> State | None:
        if node is None or state is None:
            return state

        return getattr(self, "_statement_" + node[0])(node, state)

    def _statement_seq(self, node: tuple, state: State | None) -> State | None:
        self._guards.append([])
        bans = self._bans

        for item in node[1]:
            if item is None:
                continue
            if item[0] == "case" and self._switches:
                state = join(state, self._switches[-1])
            if state is None and item[0] != "case":
                continue

            state = self.statement(item, state)

        for key in reversed(self._guards.pop()):
            state = join(*self.run_lambda(key, [], state))

        self._bans = bans
        return state

    def leave(self, state: State | None, depth: int) -> None:
        """Run the scope guards a jump passes on its way out; *depth* is the number of guard scopes that stay."""

        for keys in reversed(self._guards[max(depth, self._guard_base):]):
            for key in reversed(keys):
                state = join(*self.run_lambda(key, [], state))

    def _statement_decls(self, node: tuple, state: State | None) -> State | None:
        for item in node[1]:
            state = self.statement(item, state)

        return state

    def _statement_ban(self, _node: tuple, state: State) -> State:
        self._bans += 1
        return state

    def _statement_expr(self, node: tuple, state: State) -> State | None:
        return self.visit(node[1], state)

    def _statement_decl(self, node: tuple, state: State) -> State | None:
        _kind, name, kind, value, _line = node
        source = unwrap(value)

        if isinstance(source, tuple) and source[0] == "call" and source[2] in SCOPE_GUARDS and source[5] and self._guards:
            self._guards[-1].extend(self.argument_keys(source[5][0]))
            return state
        if isinstance(source, tuple) and source[0] == "lambda":
            return state
        if kind == "" and isinstance(value, tuple) and value[0] in ("and", "or", "not", "call"):
            return self._declare_fact(name, value, state)

        state = self.visit(value, state)

        if state is None:
            return None
        if kind == "":
            state = state.forgotten(name)
            self.follow_record(name, value)
            return state

        self._tracked.add(name)

        if kind == "list":
            self._tracked.add(name + "[]")
            state = self.bind(name, value, state).forgotten(name + "[]")
            return state.with_unchecked(name + "[]", state.unchecked[name]) if name in state.unchecked else state

        root = self.root(value)
        state = state.forgotten(name)

        # A declared handle is another name of the entity it was made from; an element is its own entity
        if root is not None and root != name and not root.endswith("[]"):
            self._aliases[name] = root
            return state

        self._aliases.pop(name, None)
        return state.with_unchecked(name, state.unchecked[root]) if root in state.unchecked else state

    def _declare_fact(self, name: str, value: tuple, state: State) -> State | None:
        """A bool that remembers a check: ``if (name)`` later proves what the condition proved."""

        yes, no = self.condition(value, state)
        known = join(yes, no)
        self.follow_record(name, value)

        if known is None:
            return None

        known = known.forgotten(name)
        proofs = tuple(frozenset(root for root in known.unchecked if side is not None and root not in side.unchecked) for side in (yes, no))
        return replace(known, facts={**known.facts, name: proofs}) if any(proofs) else known

    def _statement_if(self, node: tuple, state: State) -> State | None:
        yes, no = self.condition(node[1], state)

        # FO_STRONG_ASSERT ends the process on the failing side, so the entity had to be alive already
        if no is not None and any(item[0] == "call" and item[2] == "report_and_exit" for item in walk(node[2])):
            for root in set(state.unchecked) - set(no.unchecked):
                self.use(state, root, node[4], "FO_STRONG_ASSERT")

        return join(self.statement(node[2], yes), self.statement(node[3], no) if node[3] is not None else no)

    def _statement_ret(self, node: tuple, state: State) -> State | None:
        value = node[1]

        if self._inline_returns is not None:
            result = self.condition(value, state)
            self.leave(join(*result), self._guard_base)
            self._inline_returns.append(result)
            return None

        root = self.root(value)

        if root is not None and root != THIS and self.is_entity(root) and (not isinstance(value, tuple) or value[0] != "member"):
            self.use(state, root, node[2], "return to the caller")

        yes, no = self.condition(value, state)
        self.leave(join(yes, no), 0)
        self.on_true, self.on_false = join(self.on_true, yes), join(self.on_false, no)
        return None

    def _statement_range(self, node: tuple, state: State) -> State | None:
        _kind, names, kind, source, body, line = node
        state = self.visit(source, state)

        if state is None:
            return None

        root = self.root(source[1][0]) if source[1] else None
        origin = root if root is not None and self.unit.kinds.get(root) == "list" else f"range@{line}"
        element = root if root is not None and root.endswith("[]") else origin

        if origin.startswith("range@"):
            self._tracked.add(origin)
            state = state.forgotten(origin)

        out: State | None = state

        for _pass in range(2):
            current = out

            for name in names:
                self._aliases.pop(name, None)

                if kind == "entity" or self.unit.kinds.get(name) == "entity":
                    self._tracked.add(name)

                if current is not None:
                    current = current.forgotten(name)

                    if element in current.unchecked:
                        current = current.with_unchecked(name, current.unchecked[element])

            end, breaks = self._loop_body(body, current)
            out = join(out, end)

            for item in breaks:
                out = join(out, item)

        return out

    def _loop_body(self, body, state: State | None) -> tuple[State | None, list]:
        self._loops.append(([], [], len(self._guards)))
        end = self.statement(body, state)
        breaks, continues, _depth = self._loops.pop()

        for item in continues or ():
            end = join(end, item)

        return end, breaks

    def _statement_loop(self, node: tuple, state: State) -> State | None:
        _kind, head, test, step, body, _line = node
        out: State | None = None
        current: State | None = state

        for item in head:
            current = self.statement(item, current)

        for _pass in range(2):
            # An endless loop is left only through break, return or an exception
            current, leaving = self.condition(test, current) if test is not None else (current, None)
            out = join(out, leaving)
            end, breaks = self._loop_body(body, current)

            for item in breaks:
                out = join(out, item)
            for item in step:
                end = self.statement(item, end)

            current = end

        return join(out, self.condition(test, current)[1]) if test is not None else out

    def _statement_do(self, node: tuple, state: State) -> State | None:
        _kind, body, test, _line = node
        out: State | None = None
        current: State | None = state

        for _index in range(2):
            end, breaks = self._loop_body(body, current)
            current, leaving = self.condition(test[1], end) if test is not None and test[0] == "expr" else (end, end)
            out = join(out, leaving)

            for item in breaks:
                out = join(out, item)

        return out

    def _statement_break(self, _node: tuple, state: State) -> None:
        if self._loops:
            breaks, _continues, depth = self._loops[-1]
            self.leave(state, depth)
            breaks.append(state)

    def _statement_continue(self, _node: tuple, state: State) -> None:
        target = next((item for item in reversed(self._loops) if item[1] is not None), None)

        if target is not None:
            self.leave(state, target[2])
            target[1].append(state)

    def _statement_switch(self, node: tuple, state: State) -> State | None:
        start = self.visit(node[1], state)
        self._switches.append(start)
        self._loops.append(([], None, len(self._guards)))
        end = self.statement(node[2], start)
        breaks, _continues, _depth = self._loops.pop()
        self._switches.pop()

        for item in breaks:
            end = join(end, item)

        return join(end, start)

    def _statement_case(self, node: tuple, state: State | None) -> State | None:
        return self.statement(node[1], state)

    def _statement_try(self, node: tuple, state: State) -> State | None:
        _kind, body, handlers, line = node
        end = self.statement(body, state)
        entry: State | None = state

        # The exception may come from any launch inside the block
        if self.program.tree_launches(self.unit, body):
            entry = join(state, state.after_launch(self.current_roots(), Launch(line, "the try block", "")))

        for handler in handlers:
            end = join(end, self.statement(handler, entry))

        return end
