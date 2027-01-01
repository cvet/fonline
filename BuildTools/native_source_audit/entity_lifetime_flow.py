"""Path-sensitive part of the entity-lifetime audit over the trees of ``entity_lifetime_ast.py``.

A *launch* is a call that may run scripts: a function marked ``FO_LTA_RUNS_SCRIPTS``, a function object without
``FO_LTA_NO_SCRIPTS`` or a function of the same file that reaches one of them.  After a launch every entity the function
knows is *unchecked* until ``IsDestroyed()``/``IsDestroying()`` or a function of the same file proves it alive again.
The same goes for an entity from a *place* that no rule makes a destroyed one leave: a field without a mark, a registry,
a raw pointer of a script, or a function that returns what it found there.  The lists of holders and neighbours and the
links between entities are safe, because the holder rules empty them before an entity ends.  Engine code ends entities
without any script too: whatever a call has ended is not asked for again.  Nothing is a launch below a ``WorldChangeBan``:
the server refuses to destroy entities while one is alive.
Contracts of functions from other files come only from their declarations.
"""

from __future__ import annotations

import re
from collections import defaultdict, deque
from dataclasses import dataclass, field, replace
from functools import reduce
from heapq import heapify, heappop, heappush
from itertools import groupby
from typing import Callable, Iterable, Iterator, Mapping, NamedTuple

from native_source_audit.entity_lifetime_ast import (
    ALGORITHM, ANY_FIELD, ANYTHING, BORROWING_HANDLES, BUILDING, CONTAINER_WRITES, ELEMENT_ACCESS, EVENT_CLASS, FACTORIES, FUNCTION_OBJECTS, HANDLE_WRITES, HANDLES, KEEPING_HANDLES,
    LIBRARY_STYLE, LIST_COPY, LOOKERS, PASS_THROUGH, RAW_CAST, RUN_AT_ONCE, SCOPE_GUARDS,
)


RULED = ("owner", "near", "holder", "link", "free", "plain")  # Fields that a destroyed entity has left, and those that keep none
ORDERED_OPERATORS = {"operator<<", "operator>>", "operator[]", "operator->*"}  # Their left side is evaluated first
ASSIGNMENT = re.compile(r"^operator(?:[-+*/%&|^]|<<|>>)?=$")  # The right side of these; for all other operators nothing is promised
CHECKED_CAST = "dyn_cast"  # Its null result tells only that the entity is of another class
CAST_TARGET = re.compile(r"@F@dyn_cast<#\d?\$(?:@N@\w+)*@S@(\w+)>")
LOOP_PASSES = 64  # A loop or a recursive lambda is read again until a pass brings nothing new
ONLY_AFTER_FAILURE, ONLY_WITHOUT_FAILURE = "scope_fail", "scope_success"
BUILT = "@built"  # End of the name of a call that builds an element of a container out of its arguments
WORD = re.compile(r"\w+")
CLASS_NAME = re.compile(r"@(?:S|E|U|SA|EA|UA|S[TP]>[^@]*)@(\w+)")  # A class, a union or an enumeration in the Clang name of a function
ARGUMENT_OF_CLASS = "@of@"  # Before the class that an instance of a class template is made for
# A library compares what it keeps, and the compiler what a class has inside whose comparison is defaulted
COMPARISON = re.compile(r"(?:^|::)operator(?:==|!=|<|<=|>|>=|<=>)$")
ALIVE_CHECKS = {"IsDestroyed", "IsDestroying"}
END_OF_LIFE = "MarkAsDestroyed"
# Library functions that run their first callback exactly once, when they have found all that they need
ONCE = {"visit", "invoke", "apply", "safe_call"}
SAFE_CALL = "safe_call"  # Goes on whatever its callback throws
RETHROWS = "rethrow_exception"
ENDS_PROCESS = "report_and_exit"  # The last call on the failing side of ``FO_STRONG_ASSERT``
# What runs scripts inside the script runtimes, by the class that has it; only a ban on changes of the world makes that harmless.
# The destructors of script classes are missing here, because the backend runs every one of them below such a ban
RUNTIME_ENTRIES = {
    "": {
        "mono_custom_attrs_construct", "mono_custom_attrs_get_attr", "mono_domain_assembly_open", "mono_jit_exec", "mono_object_to_string", "mono_print_unhandled_exception", "mono_property_get_value",
        "mono_property_set_value", "mono_runtime_class_init", "mono_runtime_delegate_invoke", "mono_runtime_exec_main", "mono_runtime_invoke", "mono_runtime_invoke_array", "mono_runtime_object_init",
        "mono_runtime_run_main",
    },
    "asIScriptContext": {"Execute", "SetArgObject"},
    "asIScriptEngine": {"AssignScriptObject", "CreateScriptObject", "CreateScriptObjectCopy", "RefCastObject"},
    "asIScriptGeneric": {"SetReturnObject"},
    "asIScriptModule": {"Build", "CompileGlobalVar", "LoadByteCode", "ResetGlobalVars"},
    "asIScriptObject": {"CopyFrom"},
}
RUNTIME_CLASS = re.compile(r"^asC(?:Script)?(?=[A-Z])")  # How the class behind such an interface begins
OBJECTS = ("entity", "storage", "engine")  # Kinds of what has a lock to ask for, so a change of its data is no change of a variable
SHOWING = LOOKERS | CONTAINER_WRITES | {"erase", "operator="}  # Library functions whose result is a part of their object or first argument, or leads there
TRANSFORMS = {"vec_transform", "visit"}  # Library functions that return what their lambda does
# Library functions that put nothing new into a list which they may change; all others may fill it with whatever else they get
REMOVERS = {"clear", "erase", "erase_if", "pop_back", "pop_front", "vec_remove_unique_value", "vec_safe_remove_unique_value"}
KEEP_ELEMENTS = (LOOKERS - HANDLE_WRITES) | REMOVERS | {
    "all_of", "any_of", "cbegin", "cend", "copy_hold_ref", "count_if", "find_if", "none_of", "reserve", "reverse", "shrink_to_fit", "sort", "span", "stable_sort", "vec_exists", "vec_transform",
}
PAIR = ("first", "second")  # The parts of a pair, which belong to its container
TAKING = {"move", "exchange", "release_ownership", "take_not_null"}  # Calls that leave an owning handle without its entity
MAX_INLINE_DEPTH = 16
MAX_ROUNDS = 64
THIS = "this"


class Launch(NamedTuple):
    line: int
    name: str
    usr: str
    is_place: bool = False  # Nothing has happened to the entity here, but it comes from a place that may keep destroyed ones
    is_end: bool = False  # Not a doubt: the life of the entity is over
    loop: str = ""  # The variable of the loop that has ended this element of a list; every pass of that loop has another one
    is_quiet: bool = False  # No script has run and nobody has waited, but the call ends entities, and this may be one of them

    def gives_way(self, other: Launch) -> bool:
        """Whether another reason to doubt about the same entity is the weightier one."""

        return bool(self.loop) or (self.is_quiet and not other.is_quiet)


def operands_of(node: tuple) -> list[tuple[int, object]]:
    """What a call is made on and its arguments, each after the number of its turn; those of one turn run in any order."""

    name, operands = node[2], [node[4], *node[5]]

    if ASSIGNMENT.match(name):
        turns = [-index for index in range(len(operands))]
    elif name in ORDERED_OPERATORS:
        turns = [*range(len(operands))]
    elif name.startswith("operator") and name != "operator()":
        turns = [0] * len(operands)
    else:
        turns = [0, *[1] * len(node[5])]

    return sorted(((turn, item) for turn, item in zip(turns, operands) if item is not None), key=lambda item: item[0])


def is_unknown(launch: Launch | None) -> bool:
    """Whether nobody has known yet that an entity lives, so that nothing has made it doubtful."""

    return launch is not None and (launch.is_place or launch == ACCEPTED)


OUTPUT = "output"  # Before the number of a parameter that is a variable of the caller to write to
RESULT = "the result@"  # Name of the value of a return until all scopes around it have ended
ENTRY = Launch(0, "entry", "")
ACCEPTED = Launch(0, "FO_LTA_ACCEPTS_DESTROYED", "")


class AnalysisLimit(RuntimeError):
    """The analysis gave up before its answer was complete; an unfinished proof must not look like a finished one."""


class Use(NamedTuple):
    root: str
    launch: Launch
    line: int
    what: str
    origin: str = ""  # The place that asks, when that is a callee


@dataclass(frozen=True)
class State:
    """What one path knows about entities; a missing state (``None``) is an unreachable path."""

    unchecked: Mapping[str, Launch] = field(default_factory=dict)
    absent: frozenset[str] = frozenset()  # Known to be null here
    owned: frozenset[str] = frozenset()  # Being destroyed by this very function
    facts: Mapping[str, tuple[frozenset, frozenset]] = field(default_factory=dict)  # What a true and a false bool prove alive
    proper: frozenset[str] = frozenset()  # Variables made by a checked cast that is known to have succeeded
    same: frozenset[tuple[str, str]] = frozenset()  # Pairs of names: the first one is null, or names the entity of the second
    present: frozenset[str] = frozenset()  # Names that might be null, but are known not to be
    chosen: Mapping[int, Launch | None] = field(default_factory=dict)  # Conditional expressions, by their identity, with the doubt about the side that each has given

    def names_of(self, root: str) -> set[str]:
        """A name with all others that stand for the same entity, unless they are null."""

        return {root, *(name for name, known in self.same if known == root)} if self.same else {root}

    def akin(self, root: str) -> set[str]:
        """The same with those that the name itself stands for, for what is certain only of an entity that is there."""

        return {root, *(name for pair in self.same if root in pair for name in pair)} if self.same else {root}

    def ends_with(self, root: str) -> set[str]:
        """The names that have ended if one has: all that stand for its entity, unless they are null."""

        return set().union(*map(self.names_of, self.akin(root))) - (self.absent - {root})

    def alive_with(self, root: str) -> set[str]:
        """The names that are alive if one is: all that stand for its entity, and what one of them stands for that is certainly not null."""

        names, pending = {root}, [root] if self.same else []

        while pending:
            name = pending.pop()
            found = {first for first, known in self.same if known == name} | ({known for first, known in self.same if first == name} if name in self.present else set())
            pending.extend(found - names)
            names |= found

        return names

    def with_same(self, name: str, source: str, *, is_whole: bool) -> State:
        """A new name of an entity; one that came through a checked cast may be null although there is an entity."""

        pairs = {(name, source), *((name, known) for first, known in self.same if first == source)}

        if is_whole:
            pairs |= {(source, name), *((first, name) for first, known in self.same if known == source)}

        return replace(self, same=self.same | {pair for pair in pairs if pair[0] != pair[1]})

    def is_checked(self, root: str) -> bool:
        return root not in self.unchecked

    def checked(self, root: str | None) -> State:
        """A question to the entity has been answered: it is alive under all its names."""

        names = self.alive_with(root) & self.unchecked.keys() if root is not None else None
        return replace(self, unchecked={key: value for key, value in self.unchecked.items() if key not in names}) if names else self

    def living(self, root: str | None) -> State:
        """Something other than a question to the entity has shown that it has not ended."""

        return self.checked(root)

    def with_present(self, root: str | None) -> State:
        """A name leads to an entity here."""

        return replace(self, present=self.present | {root}) if root is not None and root not in self.present else self

    def forgotten(self, root: str) -> State:
        """A name gets another value, whatever its old one was."""

        state = replace(self, unchecked={key: value for key, value in self.unchecked.items() if key != root}) if root in self.unchecked else self

        if any(root in pair for pair in state.same):
            state = replace(state, same=frozenset(pair for pair in state.same if root not in pair))
        if any(root == name or root in proof[0] | proof[1] for name, proof in state.facts.items()):
            facts = {name: (proof[0] - {root}, proof[1] - {root}) for name, proof in state.facts.items() if name != root}
            state = replace(state, facts=facts)
        if root in state.absent or root in state.owned or root in state.present:
            state = replace(state, absent=state.absent - {root}, owned=state.owned - {root}, present=state.present - {root})
        if any(name.startswith((f"{root}.", f"{root}[]")) for name in state.owned):
            state = replace(state, owned=frozenset(name for name in state.owned if not name.startswith((f"{root}.", f"{root}[]"))))

        return replace(state, proper=state.proper - {root}) if root in state.proper else state

    def with_unchecked(self, root: str, launch: Launch) -> State:
        return replace(self, unchecked={**self.unchecked, root: launch})

    def with_absent(self, root: str) -> State:
        return replace(self.checked(root), absent=self.absent | self.names_of(root))

    def with_owned(self, root: str) -> State:
        return replace(self.checked(root), owned=self.owned | self.names_of(root))

    def after_launch(self, roots: Iterable[str], launch: Launch) -> State:
        return self.suspected(roots, launch)

    def suspected(self, roots: Iterable[str], launch: Launch) -> State:
        doubted = [root for root in roots if root not in self.absent and root not in self.owned]
        added = {root: launch for root in doubted if root not in self.unchecked or self.unchecked[root].gives_way(launch)}
        return replace(self, unchecked={**self.unchecked, **added}, facts={}, chosen={})

    def ended(self, root: str, launch: Launch) -> State:
        """The entity is over, even one that this very function has been destroying."""

        return replace(self, owned=self.owned - {root}, absent=self.absent - {root}, chosen={}).with_unchecked(root, launch)

    def merged(self, other: State) -> State:
        facts = {name: (proof[0] & other.facts[name][0], proof[1] & other.facts[name][1]) for name, proof in self.facts.items() if name in other.facts}
        ends = {root: launch for root, launch in other.unchecked.items() if (launch.is_end and not launch.loop) or (root in self.unchecked and self.unchecked[root].gives_way(launch))}
        same = {pair for pair in self.same if pair in other.same or pair[0] in other.absent} | {pair for pair in other.same if pair[0] in self.absent} if self.same or other.same else self.same
        return replace(
            self, unchecked={**other.unchecked, **self.unchecked, **ends}, absent=self.absent & other.absent, owned=self.owned & other.owned, facts=facts, proper=self.proper & other.proper,
            same=frozenset(same), present=self.present & other.present, chosen={key: doubt or other.chosen[key] for key, doubt in self.chosen.items() if key in other.chosen},
        )


@dataclass
class Protected:
    """Code that is being read while somebody around it catches exceptions."""

    depth: int  # Number of scopes around it
    state: State | None  # What whoever catches one may start with
    caught: tuple[str, ...]  # The types that are caught, or an empty string for everything
    name: str = "the try block"

    def catches(self, thrown: tuple[str, ...] | None) -> bool:
        """Whether nothing of what is thrown gets out of it."""

        return "" in self.caught or not set(thrown or ()).isdisjoint(self.caught)


class Guard(NamedTuple):
    """A lambda that runs at the end of a scope."""

    key: str
    kind: str
    bans: int
    place: object  # What was open when the guard was made: whatever came later ends before the guard runs


def join(left: State | None, right: State | None) -> State | None:
    if left is None:
        return right

    return left if right is None or left is right else left.merged(right)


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


def returned_values(function: dict) -> Iterator[tuple[object, int]]:
    """What a function returns, by every way through a conditional expression and without the handles around it, with the line."""

    for node in walk(function["body"]):
        pending = [node[1]] if node[0] == "ret" else []

        while pending:
            value = pending.pop()

            if not isinstance(value, tuple):
                yield value, node[2]
            elif value[0] == "cond":
                pending.extend(value[2:])
            elif value[0] == "call" and value[2] in PASS_THROUGH - {"release_ownership", "dyn_cast"}:
                pending.append(value[4] if value[4] is not None else value[5][0] if value[5] else None)
            else:
                yield value, node[2]


def anything(call: tuple) -> tuple:
    """A value that may be any entity: a call has put it there, and nothing tells which one."""

    return "call", "", RAW_CAST, "", None, [], call[6], "entity"


def library_name(call: tuple) -> str:
    """The name of a function; an algorithm of the library is an object with a call operator."""

    return call[3].strip("_").removesuffix("_fn").lower() if call[2] == "operator()" and call[3].endswith("_fn") else call[2]


def variable_of(root: str) -> str:
    """The variable that an element or a field belongs to."""

    return root.split(".", 1)[0].removesuffix("[]")


def is_own_member(node) -> bool:
    """Whether a member only leads to an operator of the handle itself."""

    return isinstance(node, tuple) and node[0] == "member" and node[1] in ("operator bool", "operator->")


def is_open_callback(node) -> bool:
    """Whether a function object is a field marked ``FO_LTA_ANY_THREAD``: it knows nothing about its arguments and takes the locks it needs by itself."""

    return isinstance(node, tuple) and bool(node) and node[0] == "member" and node[7] == "free"


def is_failed_assert(statement) -> bool:
    """Whether a branch is the failing side of ``FO_STRONG_ASSERT``, not one that has another check inside."""

    while isinstance(statement, tuple) and statement[0] == "seq" and len(statement[1]) == 1:
        statement = statement[1][0]

    return isinstance(statement, tuple) and statement[0] in ("try", "expr") and any(node[0] == "call" and node[2] == ENDS_PROCESS for node in walk(statement))


def callback_value(node):
    """What an initializer puts into a function object; an empty one puts nothing."""

    value = unwrap(node)
    empty = isinstance(value, tuple) and value[0] == "call" and value[2] in FUNCTION_OBJECTS and value[4] is None and not value[5]
    return None if empty else value


def is_ban(statement) -> bool:
    return isinstance(statement, tuple) and statement[0] == "decls" and ("ban",) in statement[1]


def know_types(known: dict, other: Mapping, *names) -> None:
    """Take over what another file tells about types that this one did not know as a whole."""

    for name in names:
        if name not in known or (ANYTHING in known[name] and ANYTHING not in other[name]):
            known[name] = other[name]


def rank_by_calls(functions: Iterable[str], callers: Mapping[str, Iterable[str]]) -> dict[str, int]:
    """Number functions so that a callee comes before its callers, as far as recursion allows."""

    ranks: dict[str, int] = {}
    callees: dict[str, list[str]] = defaultdict(list)
    seen: set[str] = set()
    functions = list(functions)

    for usr in functions:
        for caller in callers.get(usr, ()):
            callees[caller].append(usr)

    for start in functions:
        path = [] if start in seen else [(start, iter(callees[start]))]
        seen.add(start)

        while path:
            usr, rest = path[-1]
            callee = next((item for item in rest if item not in seen), None)

            if callee is None:
                ranks[usr] = len(ranks)
                path.pop()
            else:
                seen.add(callee)
                path.append((callee, iter(callees[callee])))

    return ranks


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
    kept: set[str] = field(default_factory=set)  # Lambdas that a callee may keep for later
    awaited: set[str] = field(default_factory=set)  # Those of them that only a thread has for whose end the function waits
    own: set[str] = field(default_factory=set)  # Those that only the object itself has, whose method creates them
    runs: dict[tuple[str, str, int], list[str]] | None = None  # Lambdas that run inside a call, by function, callee and line; nothing before the bodies of the callees have told
    ends: dict[str, list[str]] = field(default_factory=dict)  # Lambdas that the destructor of a variable runs
    fixed: set[str] = field(default_factory=set)
    snapshots: set[str] = field(default_factory=set)  # Variables with a copy of data that concerns nobody else
    loners: set[str] = field(default_factory=set)  # Handles of objects with such data, through which nobody learns of anybody else
    near: dict[str, tuple[str, ...]] = field(default_factory=dict)
    lineages: dict[str, tuple[str, ...]] = field(default_factory=dict)
    parts: dict[str, str] = field(default_factory=dict)  # Names of structured bindings with the kinds of what they hold
    borrowed: set[str] = field(default_factory=set)  # Variables and fields that stand for an object from elsewhere
    handles: set[str] = field(default_factory=set)  # Variables that lead to an object through a smart pointer
    wary: set[str] = field(default_factory=set)  # Lambdas given to a callback parameter that may get destroyed entities
    nullable: set[str] = field(default_factory=set)  # Variables whose type allows no object at all
    borrowers: set[str] = field(default_factory=set)  # Variables that name entities without a counted reference
    references: set[str] = field(default_factory=set)  # Variables that are another name of an object from elsewhere
    iterators: set[str] = field(default_factory=set)  # Variables that are iterators or views of a library, or have some inside
    views: dict[str, frozenset[str]] = field(default_factory=dict)  # Variables that lead to something which they neither own nor count, with the types of that
    view_fields: dict[str, frozenset[str]] = field(default_factory=dict)  # Names of the fields that do so
    contents: dict[str, frozenset[str]] = field(default_factory=dict)  # Those of the variables that are objects of their own, with the types of all that they have inside
    outlets: dict[str, frozenset[str]] = field(default_factory=dict)  # Variables and fields that lead to something that may be a view itself, with the types that this one leads to
    targets: dict[str, frozenset[str]] = field(default_factory=dict)  # What these lead to in one step; for a list of such ways the name ends with ``[]``
    renames: set[str] = field(default_factory=set)  # Variables that are names of something else, so that a new value goes there
    lasting: set[str] = field(default_factory=set)  # Views that outlive every call
    kept_lists: set[str] = field(default_factory=set)  # Variables that do and have a list, a text or a handle inside which may let go of its content
    changed: set[str] = field(default_factory=set)  # Variables that get another value, or lose a part of theirs, after their declaration
    assigned: set[str] = field(default_factory=set)  # Variables that an assignment replaces as a whole
    given: set[tuple[str, str, int]] = field(default_factory=set)  # Variables that a function of the project gets by reference, with its name and the number of the parameter
    addressed: set[str] = field(default_factory=set)  # Variables whose address something has, so that they may change without a word about them
    lent: set[str] = field(default_factory=set)  # Variables into which a function, or whoever has a pointer, may have put something that no assignment shows
    moved: set[str] = field(default_factory=set)  # Owning handles that something takes the entity away from
    copiers: dict[str, set[str]] = field(default_factory=dict)  # Variables with the lambdas that have a copy of them
    outer: dict[str, frozenset[str]] = field(default_factory=dict)  # Lambdas with the variables that come from outside
    made: dict[str, set[str]] = field(default_factory=dict)  # Call operators with the lambdas that they belong to
    calls: dict[int, tuple] = field(default_factory=dict)  # Expressions by their identity, each with the calls that run in it

    def instance(self, key: str, usr: str) -> str:
        """What a call runs of a generic lambda: the instance for its arguments, if there is one."""

        return self.lambdas[key]["instances"].get(usr, key)

    def later(self, function: dict, visited: set[str]) -> Iterator[str]:
        """Lambdas of a function that run when it is over: the kept ones, and those that no pass has *visited* so far."""

        for key, owner in self.owners.items():
            if owner is function and not self.lambdas[key]["instances"] and (key in self.kept or key not in visited):
                yield key

    def captured(self, key: str) -> frozenset[str]:
        """Variables of a lambda, and of those inside it, that come from outside."""

        if key in self.outer:
            return self.outer[key]

        entry = self.lambdas[key]
        own = {name for name, _kind in entry["params"]}
        used: set[str] = set()

        for node in walk(entry["body"]):
            if node[0] == "decl":
                own.add(node[1])
            elif node[0] == "range":
                own.update(node[1])
            elif node[0] == "var":
                used.add(node[1])
            elif node[0] == "lambda" and node[1] in self.lambdas:
                inside = self.captured(node[1])
                # This body reads what the captures of the other one begin with, although the tree does not show it
                used |= inside | {item[1] for name in inside for item in walk(self.captures.get(name, ())[:1]) if item[0] == "var"}

        self.outer[key] = frozenset(used - own)
        return self.outer[key]

    def calls_in(self, program: Program, node) -> list[tuple]:
        """The calls that run while an expression is evaluated, which are the same whenever it is read."""

        if not isinstance(node, (tuple, list)) or node[:1] == ("var",):
            return []

        known = self.calls.get(id(node))

        if known is None or known[0] is not node:
            known = self.calls[id(node)] = node, list(program.immediate_calls(self, node))

        return known[1]

    def values_of(self, node) -> list:
        """What a lambda computes when it is created."""

        return node[2] if len(node) > 2 else []


class Program:
    """All parsed units with the contracts read from declarations and the facts derived inside each file."""

    def __init__(self) -> None:
        self.units: dict[str, Unit] = {}
        self.functions: dict[str, dict] = {}
        self.templates: dict[str, dict] = {}  # Those that only their instances speak for, so no rule reads their bodies
        self.callees: dict[str, dict] = {}
        self.declarations: dict[str, dict[tuple, dict]] = defaultdict(dict)
        self.bases: dict[str, set[str]] = defaultdict(set)
        self.derived: dict[str, set[str]] = defaultdict(set)
        self.taken: set[str] = set()  # Functions used as values: a call through a pointer may reach them from anywhere
        self.called_by_libraries: set[str] = set()  # Methods that override one of a library
        self.effects: set[str] = set()
        self.needs_this: set[str] = set()
        self.needs_fields: set[tuple[str, tuple]] = set()  # Entities in a record parameter, or in a variable to write to, that a function uses without a question
        self.doubts: set[str] = set()  # Functions that may return a destroyed entity, because they found it in a place without a rule
        self.spoils: set[tuple[str, int]] = set()  # The same for what they leave in a variable or a list of their caller, by the parameter
        self.summaries: dict[str, tuple] = {}
        self.builders: dict[str, dict[str, int]] = {}
        self.launch_paths: dict[str, tuple[str, str]] = {}
        self.enders: set[str] = set()  # Functions that reach the end of some life
        self.ends: dict[str, tuple[frozenset, frozenset]] = {}  # What they end: arguments, and entities of these classes that they have found themselves
        self.locks = None  # The solved lock proof, which knows what data a method uses and when other threads get a turn
        self.stray_lambdas: set[tuple[str, int]] = set()  # Paths and lines of lambdas outside every function
        self.unread: set[tuple[str, int, str]] = set()  # Places that no tree shows as they are
        self.opaque_fields: set[tuple[str, int, str]] = set()  # Fields of entities that some file knows too little about
        self.clear_fields: set[tuple[str, int, str]] = set()  # Those that some file knows completely
        self.open_ways: set[tuple[str, int, str, str, int, int]] = set()  # Fields and bases of entities with what somebody finds there, and how far locks have to reach and do reach
        self.open_classes: dict[str, set[tuple[str, int, int]]] = defaultdict(set)  # The same for the classes that some file defines
        self.outside: set[tuple[str, int, str]] = set()  # Functions that run although no tree shows their call
        self.heirs: dict[str, tuple[str, ...]] = {}  # Classes with the bases whose constructors build their objects
        self.unheld_fields: set[tuple[str, int, str]] = set()  # Fields that name entities which nothing keeps in memory
        self.loose_variables: set[tuple[str, int, str]] = set()  # Variables that outlive every call and name entities with nothing to protect them
        self.links: dict[str, tuple[str, ...]] = {}  # Fields that are links, with the lineage of the entity they name
        self.engine_classes: set[str] = set()  # Classes whose values may be the engine
        self.homes: dict[str, set[tuple[str, ...]]] = defaultdict(set)  # Classes with the objects that have theirs, each by the names of its class and bases, or empty where it never ends
        self.trusted_classes: set[tuple[str, int, str, str, str]] = set()  # Those whose header and source arrange something for the proofs, with the assumption and the print
        self.static_lists: set[str] = set()  # Classes of the lists with static items that an object or a lasting variable keeps, by their Clang names
        self.loose_classes: set[str] = set()  # Those with an object that is copied and moved together with a variable, a field, a list or a lambda
        self.passing: set[tuple[str, int, str]] = set()  # Calls of methods, by place and method, on objects that no lock protects and that end nevertheless
        self.insides: dict[tuple[str, str], frozenset[str]] = {}  # Fields with data of entities, by name and key, and the types of all that they have inside
        self.entity_fields: set[str] = set()  # Names of fields with entities
        self.ranks: dict[str, int] = {}  # Callees have lower ones than their callers, so that most functions are read once
        self._readers: dict[str, set[str]] = {}  # Who relies on what is known about a function
        self.partial = False  # Whether only some of the files were read
        self._loud: dict[str, bool] = {}
        self._loud_lambdas: dict[tuple[str, str], bool] = {}
        self._constructors: dict[str, list[str]] | None = None  # By the Clang name of the class
        self._library_style: dict[str, list[str]] | None = None  # Functions with names that a library looks up, by the names of their classes
        self._found_by_name: dict[str, list[str]] = {}
        self._quiet_parameters: dict[str, frozenset[int]] = {}

    def add(self, path: str, response: dict) -> None:
        unit = Unit(path, response["lambdas"], response["captures"], response["quiet_variables"], fixed=response["fixed"], snapshots=response["snapshots"], near=response["near"])
        unit.parts, unit.borrowed, unit.handles, unit.nullable, unit.lineages = response["bindings"], response["borrowed"], response["handles"], response["nullable"], response["lineages"]
        unit.borrowers, unit.references, unit.made, unit.loners = response["borrowers"], response["references"], response["closures"], response["loners"]
        unit.iterators, unit.kept_lists = response["iterators"], response["kept_lists"]
        unit.views, unit.view_fields, unit.contents, unit.lasting = response["views"], response["view_fields"], response["contents"], response["lasting"]
        unit.outlets, unit.targets, unit.renames, unit.addressed = response["outlets"], response["targets"], response["renames"], response["addressed"]
        unit.kinds.update(unit.parts)
        unit.lent, unit.changed = {*response["exposed"]}, {*response["exposed"]}
        self.units[path] = unit
        self.taken |= response["taken"]
        self.called_by_libraries |= response["called_by_libraries"]
        self.stray_lambdas |= response["stray_lambdas"]
        self.unread |= response["unread"]
        self.opaque_fields |= response["opaque_fields"]
        self.clear_fields |= response["clear_fields"]
        self.open_ways |= response["open_ways"]
        self.outside |= response["outside"]
        self.heirs.update(response["heirs"])
        self.unheld_fields |= response["unheld_fields"]
        self.loose_variables |= response["loose_variables"]
        self.links.update(response["links"])
        self.engine_classes |= response["engine_classes"]
        self.passing |= response["passing"]
        self.loose_classes |= response["loose_classes"]
        self.trusted_classes |= response["trusted_classes"]
        self.static_lists |= response["static_lists"]

        for name, homes in response["homes"].items():
            self.homes[name] |= homes

        for key, ways in response["open_classes"].items():
            self.open_classes[key] |= ways

        know_types(self.insides, response["insides"], *response["insides"])

        for usr, function in response["functions"].items():
            # A function defined in a header is parsed by every unit that includes it
            if usr in self.functions:
                know_types(self.functions[usr], function, "view", "outlet", "reach_this")
                know_types(self.functions[usr]["reach"], function["reach"], *function["reach"])
                continue

            function["unit"] = path
            self.functions[usr] = function
            unit.functions.append(function)

        for usr, callee in response["callees"].items():
            known = self.callees.setdefault(usr, callee)
            known["runs_scripts"] |= callee["runs_scripts"]
            known["provides_cover"] |= callee["provides_cover"]
            known["holder_cover"] |= callee["holder_cover"]
            known["world_locked"] |= callee["world_locked"]
            know_types(known, callee, "view", "outlet")

            for name in ("accepts", "no_scripts", "owns", "covers", "world", "functions", "lends", "makes"):
                known[name] |= callee[name]

        for usr, declarations in response["declarations"].items():
            for item in declarations:
                self.declarations[usr][(item["path"], item["line"], item["column"])] = item

        for derived, base in response["overrides"]:
            self.bases[derived].add(base)
            self.derived[base].add(derived)

    def finish(self) -> None:
        self._drop_open_templates()
        self._link_instances()
        self._inherit_promises()
        # A pointer to a method runs whatever overrides that
        self.taken |= {item["usr"] for usr in self.taken for item in self.overriders(usr)}

        for unit in self.units.values():
            self._index_unit(unit)

        self._find_changes()

        for function in self.functions.values():
            builder = self._record_builder(function)

            if builder:
                self.builders[function["usr"]] = builder

    def _drop_open_templates(self) -> None:
        """A template that leaves calls open is judged by its instances; without any, only a library may run it, which looks for its name."""

        looked_up = {item for usr in self.callees for item in self.found_by_name(usr)} | {usr for usr, function in self.functions.items() if COMPARISON.search(function["name"]) is not None}
        self._library_style, self._found_by_name = None, {}
        left = {usr for usr, function in self.functions.items() if function["open"] and not function["speaks"] and usr not in looked_up}
        found = [usr for usr in self.functions if usr not in left]
        left -= self.taken
        found.extend(usr for usr in self.taken if self.functions.get(usr, {}).get("open"))

        # One that code calls which is no template itself has to answer for itself
        while found:
            called = left & self._callees_in(self.functions[found.pop()])
            left -= called
            found.extend(called)

        for usr in left:
            function = self.templates[usr] = self.functions.pop(usr)
            self.units[function["unit"]].functions.remove(function)

    def _link_instances(self) -> None:
        """Whatever overrides a method of a class template overrides that of each instance, which has a body of its own here."""

        for usr, function in self.functions.items():
            for derived in self.derived.get(function["pattern"], set()) if function["pattern"] else set():
                self.bases[derived].add(usr)
                self.derived[usr].add(derived)

    def _inherit_promises(self) -> None:
        """Whoever calls a method goes by the marks that it sees there, so the body of an override has to keep the promises of all that it overrides."""

        for usr in self.bases.keys() & self.functions.keys():
            function = self.functions[usr]

            for entry in (entry for item in self.ancestors(usr) for entry in self.declarations.get(item, {}).values()):
                function["accepts_this"] |= entry["accepts_this"]
                function["accepts"] |= entry["accepts"]
                function["world"] |= entry["world"]

    def _callees_in(self, function: dict) -> set[str]:
        """Clang names of all functions that a body calls, also in its lambdas."""

        lambdas = self.units[function["unit"]].lambdas
        result: set[str] = set()
        seen: set[str] = set()
        trees = [function["body"]]

        while trees:
            for node in walk(trees.pop()):
                if node[0] == "call":
                    result.add(node[1])
                elif node[0] == "lambda" and node[1] in lambdas and node[1] not in seen:
                    seen.add(node[1])
                    trees.extend(lambdas[key]["body"] for key in (node[1], *lambdas[node[1]]["instances"].values()))

        return result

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

        for node in walk([*(function["body"] for function in unit.functions), *(unit.lambdas[key]["body"] for key in unit.owners)]):
            if node[0] == "call" and node[1]:
                unit.wary.update(key for index in self.parameter_marks(node[1], "accepts") if index < len(node[5]) for key in self.named_closures(unit, node[5][index]))

            unit.changed.update(name for name in (self.variable_behind(unit, place) for place in self.changed_by(unit, node)) if name is not None)

            if node[0] == "call" and self.callees.get(node[1], {}).get("owner", "audited") == "audited":
                places = ((index, self.variable_behind(unit, node[5][index])) for index in self.callees.get(node[1], {}).get("assigns", ()) if index < len(node[5]))
                unit.given.update((name, node[1], index) for index, name in places if name is not None)
            if node[0] == "call" and node[2] in TAKING:
                unit.moved.update(filter(None, (self.taken_from(unit, node),)))
            if node[0] == "call" and node[2] not in RUN_AT_ONCE | {"operator=", "operator()"}:
                unit.lent.update(name for name in (self.variable_behind(unit, place) for place in self.changed_by(unit, node)) if name is not None)

    def _find_changes(self) -> None:
        """A function that gets a variable by reference changes it only if it writes there, or gives it to one that does."""

        for _round in range(MAX_ROUNDS):
            known = sum(len(unit.changed) for unit in self.units.values())

            for unit in self.units.values():
                unit.changed.update(name for name, usr, index in unit.given if name not in unit.changed and self.writes_to(usr, index))

            if sum(len(unit.changed) for unit in self.units.values()) == known:
                break
        else:
            raise AnalysisLimit("Which variables functions change did not settle")

        for unit in self.units.values():
            unit.lent.update(name for name, usr, index in unit.given if self.writes_to(usr, index))

            # Nobody knows any more which lambda such a variable has
            for name in unit.lent & unit.closures.keys():
                del unit.closures[name]

            for key in unit.owners:
                is_rest, named = unit.lambdas[key]["copied"]

                for name in unit.captured(key):
                    if not unit.captures.get(name) and (name.split("@")[0] in named) != is_rest:
                        unit.copiers.setdefault(name, set()).add(key)

                    for node in walk(unit.captures.get(name, ())[:1]):
                        if node[0] == "lambda" and node[1] not in unit.owners:
                            entry = unit.lambdas[node[1]]
                            self.unread.add((entry["path"], entry["line"], f"a callback that only the capture {name.split('@')[0]} names"))

    def overriders(self, usr: str) -> list[dict]:
        """The functions behind a call that have a body here: the one it names and whatever overrides it."""

        seen, queue = {self.resolve(usr)}, [self.resolve(usr)]

        while queue:
            found = self.derived.get(queue.pop(), set()) - seen
            seen |= found
            queue.extend(found)

        return [self.functions[item] for item in sorted(seen) if item in self.functions]

    def writes_to(self, usr: str, index: int) -> bool:
        """Whether a function changes what it gets through a parameter; one without a body here may do anything."""

        bodies = self.overriders(usr) if usr else []
        return not bodies or any(index >= len(function["params"]) or function["params"][index][0] in self.units[function["unit"]].changed for function in bodies)

    def changed_by(self, unit: Unit, node: tuple) -> Iterator:
        """Places that get a new value: the left side of an assignment, the object of a method that is not const, and what a callee writes to."""

        if node[0] == "assign":
            yield node[1]
        if node[0] != "call":
            return

        _kind, usr, name, parent, target, arguments, _line, _returns = node
        callee = self.callees.get(usr, {})
        is_library = callee.get("owner", "audited") != "audited"

        if is_library and name in LOOKERS - HANDLE_WRITES:
            if name == "operator[]" and target is not None and any(self._is_object(unit, item) for item in arguments):
                # A map makes an element for a key that it has not had
                yield target
            return
        if target is not None and -1 in callee.get("writes", ()) and (name in HANDLE_WRITES or (parent not in HANDLES and not self._is_object(unit, target))):
            yield target
        if not is_library or name not in BUILDING | CONTAINER_WRITES:
            # Nothing tells what a function behind a pointer does with its arguments
            places = sorted(callee.get("assigns", range(len(arguments) if name == "operator()" else 0)))
            yield from (arguments[index] for index in places if index < len(arguments) and (is_library or self.writes_to(usr, index)))

    def is_nothing(self, value) -> bool:
        """Whether a value has no part at all: null, an empty optional or a record made of empty braces."""

        if not isinstance(value, tuple) or not value or value[0] != "call":
            return value is None or value == ("other", []) or (value[:1] == ("record",) and not value[1])

        # A constructor that the project has written may put anything into its object
        callee = self.callees.get(value[1], {})
        is_plain = callee.get("owner", "audited") != "audited" or callee.get("hidden", False)
        return is_plain and value[2] == value[3] and value[4] is None and all(map(self.is_nothing, value[5]))

    @staticmethod
    def taken_from(unit: Unit, value) -> str | None:
        """The owning handle that an expression leaves without its entity."""

        while isinstance(value, tuple) and value and value[0] == "call" and value[2] in PASS_THROUGH:
            inner = value[4] if value[4] is not None and value[2] != "from_addref" else value[5][0] if value[5] else None

            if value[2] in TAKING:
                owner = unwrap(inner, PASS_THROUGH)
                return owner[1] if isinstance(owner, tuple) and owner and owner[0] == "var" and owner[1] not in unit.borrowers else None

            value = inner

        return None

    @staticmethod
    def _is_object(unit: Unit, node) -> bool:
        """Whether a value leads to an object, whose methods change nothing about the variable."""

        node = unwrap(node, PASS_THROUGH)

        if not isinstance(node, tuple) or not node:
            return False

        return node == ("var", THIS) or (unit.kinds.get(node[1]) if node[0] == "var" else node[4] if node[0] == "member" else node[7] if node[0] == "call" else "") in OBJECTS

    @staticmethod
    def is_behind(unit: Unit, place, name: str) -> bool:
        """Whether a place is only reached through a variable that is a pointer: the variable and its copies stay as they are."""

        node = unwrap(place, {"make_ptr", "make_nptr", "move", "ptr", "nptr"})
        return name in unit.handles | (unit.borrowed - unit.references) and node != ("var", name)

    @staticmethod
    def is_new_part(unit: Unit, function: dict, place) -> bool:
        """Whether a place is a field of the object that a constructor builds, and no way to something else."""

        while isinstance(place, tuple) and place and place[0] == "member" and place[1] not in unit.borrowed:
            place = place[2]

        return bool(function.get("builds")) and place == ("var", THIS)

    @staticmethod
    def variable_behind(unit: Unit, place) -> str | None:
        """The variable that changes together with a place; nothing for data of an object."""

        while isinstance(place, tuple) and place and place != ("var", THIS):
            if place[0] == "var":
                return place[1]
            if place[0] == "member":
                base = unwrap(place[2], PASS_THROUGH)
                kind = unit.kinds.get(base[1], "") if isinstance(base, tuple) and base[0] == "var" else base[4] if isinstance(base, tuple) and base[0] == "member" else ""

                if kind in OBJECTS and not is_own_member(place):
                    return None

                place = place[2]
            elif place[0] == "call" and place[2] in LOOKERS:
                place = place[4] if place[4] is not None else place[5][0] if place[5] else None
            else:
                place = place[1][0] if place[0] == "other" and len(place[1]) == 1 else None

        return None

    def _index_tree(self, unit: Unit, function: dict, tree, assigned: dict[str, list], local_calls: list[tuple], *, owned: bool = True) -> None:
        for node in walk(tree):
            if node[0] == "decl":
                unit.kinds[node[1]] = node[2]
                assigned[node[1]].append(callback_value(node[3]))
            elif node[0] == "range":
                unit.kinds.update((name, node[2]) for name in node[1] if name not in unit.parts)
            elif node[0] == "assign" and isinstance(node[1], tuple) and node[1][0] == "var":
                assigned[node[1][1]].append(callback_value(node[2]))
                unit.assigned.add(node[1][1])
            elif node[0] == "call" and node[2] == "operator=" and node[4] is not None and node[4][0] == "var" and node[5]:
                assigned[node[4][1]].append(callback_value(node[5][0]))
                unit.assigned.add(node[4][1])
            elif node[0] == "call" and node[2] == "operator()":
                local_calls.append(node)
            elif node[0] == "lambda" and node[1] in unit.lambdas and node[1] not in unit.owners:
                instances = unit.lambdas[node[1]]["instances"].values()

                for key in (node[1], *instances):
                    entry = unit.lambdas[key]
                    unit.kinds.update(entry["params"])

                    if owned:
                        unit.owners[key] = function

                    # What a generic lambda contains is read in its instances
                    self._index_tree(unit, function, entry["body"], assigned, local_calls, owned=owned and (key != node[1] or not instances))

    def _record_builder(self, function: dict) -> dict[str, int]:
        """Fields of the record a function returns, by the parameter each entity field was built from."""

        changed = self.units[function["unit"]].changed
        parameters = {name: index for index, (name, _kind) in enumerate(function["params"]) if name not in changed}
        returned = [unwrap(node[1]) for node in walk(function["body"]) if node[0] == "ret"]
        records = [value for value in returned if isinstance(value, tuple) and value[0] == "record"]

        # Another way out may leave other entities in the record, unless it gives nothing at all
        if len(records) != 1 or function["usr"] in self.derived or any(value is not records[0] and not self.is_nothing(value) for value in returned):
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

    def constructors(self, usr: str) -> list[str]:
        """What a factory such as ``make_refcounted``, or a container that builds an element in place, runs with its arguments."""

        if usr.endswith(BUILT):
            return self.constructors_of(usr.removesuffix(BUILT))

        callee = self.callees.get(usr, {})

        # A class may have a constructor from its base
        created = callee.get("inherits") or callee.get("creates")
        return self.constructors_of(created) if created else []

    def made_inside(self, usr: str) -> list[str]:
        """The constructors that a function of a library runs for a part of what it makes; where it does not show them, all that the class of that part has."""

        return [item for name in self.callees[usr]["makes"] for item in ([name] if name in self.functions else self.constructors_of(name))]

    def constructors_of(self, name: str) -> list[str]:
        """The constructors of a class by its key; the ones of its bases where it takes theirs or has none."""

        if self._constructors is None:
            self._constructors = defaultdict(list)

            for usr, function in self.functions.items():
                if function.get("builds"):
                    self._constructors[function["builds"]].append(usr)

        return [*self._constructors.get(name, ()), *(item for base in self.heirs.get(name, ()) for item in self.constructors_of(base))]

    def reached(self, usr: str) -> list[str]:
        """The functions that a call names: the callee itself, and the constructors behind a factory or a container."""

        return [self.resolve(usr), *self.constructors(usr)]

    def found_by_name(self, usr: str) -> list[str]:
        """The operators and the like of the project that a function of a library may call, because it gets their class."""

        callee = self.callees.get(usr, {})

        # A handle calls nothing of the object behind it but what counts its references
        if callee.get("owner", "audited") == "audited" or callee["parent"] in KEEPING_HANDLES | BORROWING_HANDLES:
            return []
        if self._library_style is None:
            self._library_style = defaultdict(list)

            for item, function in self.functions.items():
                if LIBRARY_STYLE.search(function["name"]) is not None:
                    # A template of the library that the project specialises for a class is found by that class
                    special = {*CLASS_NAME.findall(item.partition("@F@")[0])} - KEEPING_HANDLES - BORROWING_HANDLES

                    for name in {function["parent"], *special} if function["parent"] else set(WORD.findall(" ".join(function["types"]))):
                        self._library_style[name].append(item)
        if usr not in self._found_by_name:
            name, _mark, classes = usr.partition(ARGUMENT_OF_CLASS)
            self._found_by_name[usr] = sorted({item for known in {*CLASS_NAME.findall(name), *WORD.findall(classes)} for item in self._library_style.get(known, ())})

        return self._found_by_name[usr]

    def whole_objects(self, node: tuple, kind_of: Callable[[object], str]) -> dict[int, bool]:
        """The arguments of a call, with -1 for its object, whose data a library or the compiler reads or replaces as a whole, each with whether it may change.

        *kind_of* tells which arguments are data of an entity, because a function that wants plain bytes gets anything.
        """

        _kind, usr, name, _parent, _target, arguments, _line, _returns = node
        callee = self.callees.get(usr, {})
        is_copy = callee.get("copies", False)
        in_bytes = {index for index in callee.get("bytes", ()) if index < len(arguments) and kind_of(arguments[index]) == "storage"}
        places = {*callee.get("takes", ()), *({0} if is_copy else ()), *in_bytes}
        return {**{index: index in callee["writes"] for index in sorted(places)}, **({-1: True} if is_copy and name.startswith("operator") else {})}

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

    def gives_reference(self, usr: str) -> bool:
        """Whether a function is an export whose result brings a counted reference along that only a script takes over."""

        return self.functions.get(self.resolve(usr), {}).get("gives_reference", False)

    def counts_by_hand(self, usr: str) -> bool:
        """Whether no handle takes over or gives back a reference that a function counts."""

        return self.callees.get(usr, {}).get("counts", False) or self.gives_reference(usr)

    def hands_over(self, usr: str) -> bool:
        """Whether a function gives a counted reference to a script language or takes one back."""

        return self.callees.get(usr, {}).get("hands_over", False)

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

    def quiet_parameters(self, usr: str) -> frozenset[int]:
        """The arguments of a call that have to be callbacks without scripts, because one of the functions behind it goes by the mark of its parameter."""

        if usr not in self._quiet_parameters:
            behind = [self.functions[item]["no_scripts"] & self.callees[usr]["functions"] for item in self.constructors(usr)]
            behind.extend(function["no_scripts"] for function in (self.overriders(usr) if usr else ()))
            self._quiet_parameters[usr] = frozenset(self.parameter_marks(usr, "no_scripts").union(*behind))

        return self._quiet_parameters[usr]

    def accepts(self, usr: str, index: int) -> bool:
        pack = self.callees.get(usr, {}).get("pack")
        return index in self.parameter_marks(usr, "accepts") or (pack is not None and index >= pack)

    # Effects

    def is_of_library(self, call: tuple) -> bool:
        return self.callees.get(call[1], {}).get("owner", "audited") != "audited"

    def quiet_place(self, unit: Unit, value) -> str:
        """The name of the place with ``FO_LTA_NO_SCRIPTS`` that a value is, or is a part of; an empty string for any other one."""

        value = unwrap(value)

        while isinstance(value, tuple) and value:
            if value[0] == "member":
                return value[1] if value[3] else ""
            if value[0] == "var":
                return value[1].split("@")[0] if value[1] in unit.quiet_variables else ""
            if value[0] == "call" and value[2] in SHOWING and (not value[1] or self.is_of_library(value)):
                value = unwrap(value[4] if value[4] is not None else value[5][0] if value[5] else None)
            elif value[0] == "other" and len(value[1]) == 1:
                value = unwrap(value[1][0])
            else:
                break

        return ""

    def is_quiet(self, unit: Unit, value) -> bool:
        """Whether a function object runs no scripts because its place promises that, or because a library gives it back: whatever a library gets is judged there."""

        found = unwrap(value)
        is_kept = isinstance(found, tuple) and found[:1] == ("call",) and found[4] is None and not found[5] and self.is_of_library(found)
        return is_kept or self.quiet_place(unit, value) != ""

    def callbacks_in(self, unit: Unit, value) -> Iterator[tuple]:
        """The function objects that come with a value, each as a lambda, a function, or a place or a call that tells nothing about it; the ones with a promise are left out."""

        value = unwrap(value)

        if not isinstance(value, tuple) or not value or self.is_nothing(value) or self.is_quiet(unit, value):
            return
        if value[0] in ("cond", "other", "record"):
            parts = value[2:] if value[0] == "cond" else value[1] if value[0] == "other" else [item for name, item in value[1] if name not in value[2]]
        elif value[0] == "call" and value[4] is None and self.is_of_library(value) and -1 in self.callees[value[1]]["functions"]:
            # An object of a library has in it what it is made of
            parts = [value[5][index] for index in sorted(self.callees[value[1]]["functions"]) if 0 <= index < len(value[5])]
        else:
            yield value
            return

        for part in parts:
            yield from self.callbacks_in(unit, part)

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
                stack.extend(unit.values_of(item))

                if item[1] in unit.lambdas and item[1] not in seen and not unit.lambdas[item[1]]["deferred"]:
                    seen.add(item[1])
                    stack.extend(unit.lambdas[key]["body"] for key in (item[1], *unit.lambdas[item[1]]["instances"].values()))
                continue
            if item[0] == "call":
                yield item
                yield from self.handed_over(unit, item)

                for key in self.called_closures(unit, item) or self.closures_behind(unit, item):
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
        keys = unit.closures.get(target[1], []) if isinstance(target, tuple) and target[0] == "var" else []
        return [unit.instance(key, call[1]) for key in keys]

    def closures_behind(self, unit: Unit, call: tuple) -> list[str]:
        """The lambdas that a call runs when no variable here shows them: one from a template argument, from another function or from a variable that every thread knows."""

        if call[2] != "operator()" or not call[1] or self.is_quiet(unit, call[4]):
            return []

        keys = unit.made.get(call[1]) or unit.made.get(self.callees.get(call[1], {}).get("template", ""), ())
        return [unit.instance(key, call[1]) for key in sorted(keys) if key in unit.lambdas]

    def handed_over(self, unit: Unit, call: tuple) -> Iterator[tuple]:
        """The calls that a library algorithm makes of a function that it gets by name, or of a function object that nobody here knows."""

        is_library = not call[1] or self.callees.get(call[1], {}).get("owner", "audited") != "audited"

        if not is_library or (call[2] not in RUN_AT_ONCE and ALGORITHM.match(call[3]) is None):
            return

        pending = [*call[5]]

        while pending:
            value = unwrap(pending.pop())

            if not isinstance(value, tuple) or not value:
                continue
            if value[0] in ("cond", "other"):
                pending.extend(value[1] if value[0] == "other" else value[2:])
            elif value[0] == "function":
                yield "call", value[1], self.functions.get(self.resolve(value[1]), {}).get("name", ""), "", None, [], call[6], ""
            elif self.names_callback(unit, value):
                yield "call", "", "operator()", "function", value, [], call[6], ""

    def names_callback(self, unit: Unit, value: tuple) -> bool:
        """Whether a value is a function object, and nothing tells which lambda it has."""

        kind = unit.kinds.get(value[1]) if value[0] == "var" else value[4] if value[0] == "member" else value[7] if value[0] == "call" and value[2] not in FUNCTION_OBJECTS else ""
        return kind == "function" and not self.named_closures(unit, value)

    @staticmethod
    def named_closures(unit: Unit, value) -> list[str]:
        """Lambdas that a value stands for."""

        value = unwrap(value)

        if not isinstance(value, tuple) or value[0] not in ("lambda", "var"):
            return []

        return [value[1]] if value[0] == "lambda" else unit.closures.get(value[1], [])

    @staticmethod
    def is_lambda(node) -> bool:
        node = unwrap(node)
        return isinstance(node, tuple) and node[0] == "lambda"

    def is_function_object_launch(self, unit: Unit, call: tuple) -> bool:
        if call[2] != "operator()" or call[3] not in FUNCTION_OBJECTS:
            return False

        return not self.called_closures(unit, call) and not self.closures_behind(unit, call) and not self.is_quiet(unit, call[4])

    def is_launch(self, unit: Unit, call: tuple) -> bool:
        if self.is_function_object_launch(unit, call) or (bool(call[1]) and self.runs_scripts(call[1])):
            return True

        found = [] if self.called_closures(unit, call) else self.closures_behind(unit, call)
        return any(self.is_loud_lambda(unit, key) for key in found) or any(self.is_launch(unit, item) for item in self.handed_over(unit, call))

    def is_loud_lambda(self, unit: Unit, key: str) -> bool:
        """Whether a lambda from elsewhere runs scripts, or ends entities; whoever calls it cannot tell which ones."""

        place = unit.path, key

        if place not in self._loud_lambdas:
            self._loud_lambdas[place] = False
            self._loud_lambdas[place] = any(self.is_launch(unit, call) or self.is_end(call) for call in self.immediate_calls(unit, unit.lambdas[key]["body"]))

        return self._loud_lambdas[place]

    def runs_scripts(self, usr: str) -> bool:
        """A mark or a body that reaches a script; the marks alone are enough when only some files are read."""

        if usr not in self._loud:
            self._loud[usr] = any(item in self.effects for item in self.reached(usr)) or self.is_marked(usr)

        return self._loud[usr]

    def tree_launches(self, unit: Unit, tree) -> bool:
        return any(self.is_launch(unit, call) for call in self.immediate_calls(unit, tree))

    def loud_callback(self, unit: Unit, value) -> str:
        """What makes a value with function objects able to run scripts, or an empty string."""

        for item in self.callbacks_in(unit, value):
            keys = self.named_closures(unit, item)

            if item[0] == "function" and self.runs_scripts(item[1]):
                return self.launch_path(item[1])
            if not keys and item[0] in ("var", "member", "call"):
                return f"{item[2] if item[0] == 'call' else describe(item)} has no FO_LTA_NO_SCRIPTS"

            for call in (call for key in keys for call in self.immediate_calls(unit, unit.lambdas[key]["body"])):
                if self.is_launch(unit, call):
                    return self.launch_path(call[1]) if call[1] else describe(call[4])

        return ""

    def callback_calls(self, unit: Unit, value) -> Iterator[tuple]:
        """The calls that run when somebody calls the function objects of a value."""

        for item in self.callbacks_in(unit, value):
            if item[0] == "function":
                yield "call", item[1], self.functions.get(self.resolve(item[1]), {}).get("name", ""), "", None, [], 0, ""

            for key in self.named_closures(unit, item):
                yield from self.immediate_calls(unit, unit.lambdas[key]["body"], banned_too=True)

    def compute_effects(self) -> None:
        """Whole-program truth about who can run scripts, independent of the marks that are checked against it."""

        callers: dict[str, set[str]] = defaultdict(set)
        self.effects = {usr for usr, callee in self.callees.items() if callee["name"] in RUNTIME_ENTRIES.get(RUNTIME_CLASS.sub("asIScript", callee["parent"]), ())}
        self.enders = set()
        self.launch_paths = {}
        self._loud, self._loud_lambdas = {}, {}

        for usr, function in self.functions.items():
            unit = self.units[function["unit"]]

            for call in self.immediate_calls(unit, function["body"]):
                for callee in self.reached(call[1]) if call[1] else ():
                    callers[callee].add(usr)
                if call[2] == END_OF_LIFE:
                    self.enders.add(usr)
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

        queue = deque(self.enders)

        while queue:
            for caller in callers.get(queue.popleft(), ()):
                if caller not in self.enders:
                    self.enders.add(caller)
                    queue.append(caller)

        # The mark stands on the template, whatever instance needs it
        for usr in sorted(self.effects):
            pattern = self.functions.get(usr, {}).get("pattern")

            if pattern and pattern not in self.effects:
                self.effects.add(pattern)
                self.launch_paths[pattern] = self.launch_paths.get(usr, ("", ""))

    def launch_path(self, usr: str) -> str:
        names: list[str] = []
        usr = self.resolve(usr)
        seen: set[str] = set()

        while usr and usr not in seen and len(names) < 8:
            seen.add(usr)
            function = self.functions.get(usr) or self.callees.get(usr) or next(iter(self.declarations.get(usr, {}).values()), None)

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

            if function["entity_this"] or function["storage_this"]:
                items.append((THIS, THIS))

            function["_slots"] = items

        return [*function["_slots"], *function.get("_fields", ())]

    def find_record_fields(self) -> None:
        """Entity fields read off a record parameter, so ``IsCurrent(record)`` can prove ``record.Field`` alive."""

        for unit in self.units.values():
            for function in unit.functions:
                records = {name: index for index, (name, kind) in enumerate(function["params"]) if kind == ""}
                found = ((node[1], unwrap(node[2], PASS_THROUGH)) for node in walk(function["body"]) if node[0] == "member" and node[4] == "entity" and not is_own_member(node))
                fields = {((records[base[1]], name), f"{base[1]}.{name}") for name, base in found if isinstance(base, tuple) and base[0] == "var" and base[1] in records}
                function["_fields"] = sorted(fields, key=str)
                self.entity_fields.update(node[1] for node in walk(self.trees_of(function)) if node[0] == "member" and node[4] == "entity" and not is_own_member(node))

        for _round in range(MAX_ROUNDS):
            changed = False

            for unit in self.units.values():
                for function in unit.functions:
                    changed |= self._inherit_record_fields(unit, function)

            if not changed:
                break
        else:
            raise AnalysisLimit("The fields of records passed between functions did not settle")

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

    def trees_of(self, function: dict) -> list:
        """The body of a function and those of its lambdas."""

        unit = self.units[function["unit"]]
        return [function["body"], *(unit.lambdas[key]["body"] for key, owner in unit.owners.items() if owner is function)]

    def _index_readers(self) -> None:
        """Whoever calls a function, or one that it overrides, goes by what is known about it, and so do the functions that it overrides."""

        behind: dict[str, list[str]] = {}
        readers: dict[str, set[str]] = {usr: ({*self.ancestors(usr)} - {usr}) & self.functions.keys() for usr in self.functions}

        for usr, function in self.functions.items():
            for callee in {node[1] for node in walk(self.trees_of(function)) if node[0] == "call" and node[1]}:
                if callee not in behind:
                    behind[callee] = [body["usr"] for item in self.reached(callee) for body in self.overriders(item)]
                for body in behind[callee]:
                    readers[body].add(usr)

        self._readers, self.ranks = readers, rank_by_calls(self.functions, readers)

    def settle(self, functions: Iterable[str], step: Callable[[str], bool], what: str, start: Iterable[str] | None = None) -> None:
        """Read functions, callees first, and again whoever relies on one with a new answer, until nothing changes."""

        members = set(functions)
        waiting, steps = set(members if start is None else start), defaultdict(int)
        queue = [(self.ranks[usr], usr) for usr in waiting]
        heapify(queue)

        while queue:
            _rank, usr = heappop(queue)
            waiting.discard(usr)
            steps[usr] += 1

            if steps[usr] > MAX_ROUNDS:
                raise AnalysisLimit(f"{what} did not settle: {self.functions[usr]['name']}")
            if not step(usr):
                continue

            for reader in self._readers[usr] & members - waiting:
                waiting.add(reader)
                heappush(queue, (self.ranks[reader], reader))

    ANSWERS = ("ends", "doubts", "spoils", "summaries")  # What the callers of a function go by

    def derive(self, locks, *, partial: bool = False) -> None:
        self.locks, self.partial = locks, partial
        self._index_readers()
        self.settle(self.enders & self.functions.keys(), self._learn_ends, "Which entities functions end")
        self.settle(filter(self._may_return_entities, self.functions), self._learn_doubts, "Which functions may return destroyed entities")
        self.settle((usr for usr, function in self.functions.items() if self.slots(function)), self._learn_summary, "What functions prove about their arguments")
        self._derive_needs()

    def save(self) -> dict[str, dict | set]:
        return {name: getattr(self, name).copy() for name in self.ANSWERS}

    def restore(self, saved: dict[str, dict | set]) -> None:
        for name, answers in saved.items():
            setattr(self, name, answers)

    def misled_after(self, usr: str) -> set[str]:
        """Whoever has another answer from a function whose body has changed, or from one behind it."""

        def learn(item: str) -> bool:
            news = item in self.enders and self._learn_ends(item)
            news |= self._may_return_entities(item) and self._learn_doubts(item)
            return news | (bool(self.slots(self.functions[item])) and self._learn_summary(item))

        return self.relearn(self.functions, learn, "What functions tell about entities", usr)

    def relearn(self, functions: Iterable[str], learn: Callable[[str], bool], what: str, usr: str) -> set[str]:
        """Read a function whose body has changed, and everybody behind it; those who had another answer from one of them."""

        misled = set()

        def step(item: str) -> bool:
            news = learn(item)
            misled.update(self._readers[item] if news else ())
            return news

        self.settle(functions, step, what, [usr])
        return misled

    def flow(self, function: dict, *, silent: bool = False, unchecked: Iterable[str] = ()) -> Flow:
        """A pass over one body that also sees where a wait for a lock lets other threads destroy entities."""

        return self.locks.flow(function, silent=silent, unchecked=unchecked)

    def _learn_ends(self, usr: str) -> bool:
        known = self.ends.get(usr, (frozenset(), frozenset()))
        found = self._ends_in(self.functions[usr])
        self.ends[usr] = known[0] | found[0], known[1] | found[1]
        return self.ends[usr] != known

    def _ends_in(self, function: dict) -> tuple[frozenset, frozenset]:
        flow = self.flow(function, silent=True).run()
        slots = {name + "[]" if kind == "list" else name: index for index, (name, kind) in enumerate(function["params"]) if kind in ("entity", "list")}

        if function["entity_this"]:
            slots[THIS] = THIS

        # An argument whose end stops the function with an exception is alive after every other call
        over = {root for state in (flow.on_true, flow.on_false) if state is not None for root, launch in state.unchecked.items() if launch.is_end}
        others = {flow.lineage_of(root) for root in flow.ended if root not in slots}
        return frozenset(slot for root, slot in slots.items() if root in over), frozenset(others | flow.ended_classes)

    def ends_of(self, usr: str) -> tuple[frozenset, frozenset]:
        """The arguments that a call ends, and the classes of what else it may end."""

        found = [self.ends[item] for item in (self.locks.bodies(usr) if usr and self.ends and self.reaches_end(usr) else ()) if item in self.ends]
        return frozenset().union(*(slots for slots, _classes in found)), frozenset().union(*(classes for _slots, classes in found))

    def classes_of(self, usr: str, slot: int | str) -> set[tuple[str, ...]]:
        """The classes that the bodies behind a call give to one of its arguments."""

        classes = set()

        for function in (self.functions[item] for item in (self.locks.bodies(usr) if usr else ()) if item in self.functions):
            if slot == THIS:
                classes.add(function["lineage"])
            elif slot < len(function["params"]):
                name, kind = function["params"][slot]
                classes.add(self.units[function["unit"]].lineages.get(name + "[]" if kind == "list" else name, ()))

        return classes

    def is_end(self, call: tuple) -> bool:
        """Whether a call ends the life of an entity, by itself or somewhere below it."""

        return call[2] == END_OF_LIFE or (bool(call[1]) and self.reaches_end(call[1]))

    def tree_ends(self, unit: Unit, tree) -> bool:
        return any(self.is_end(call) for call in self.immediate_calls(unit, tree))

    def reaches_end(self, usr: str) -> bool:
        """Whether a call may end some life."""

        return any(item in self.enders for item in self.reached(usr))

    def _may_return_entities(self, usr: str) -> bool:
        """Whether a function returns entities, or puts them into variables of its caller."""

        return bool(self.functions[usr]["keeps"] or self.functions[usr]["outputs"])

    def _learn_doubts(self, usr: str) -> bool:
        function, known = self.functions[usr], len(self.doubts) + len(self.spoils)
        flow = self.flow(function, silent=True).run()
        ends = [state for state in (flow.on_true, flow.on_false) if state is not None]

        if flow.found:
            self.doubts.add(usr)
        for index in function["outputs"]:
            name = function["params"][index][0]

            if any(root in state.unchecked for state in ends for root in (name, name + "[]")):
                self.spoils.add((usr, index))

        return len(self.doubts) + len(self.spoils) != known

    def _learn_summary(self, usr: str) -> bool:
        function = self.functions[usr]
        fresh = self.flow(function, silent=True).run()
        stale = self.flow(function, silent=True, unchecked=[root for _slot, root in self.slots(function)]).run()
        summary = self.summary(function, fresh, stale)

        if self.summaries.get(usr) == summary:
            return False

        self.summaries[usr] = summary
        return True

    def summary(self, function: dict, fresh: Flow, stale: Flow) -> tuple[frozenset, ...]:
        """Which arguments are alive after a true and a false answer if they were before the call, which ones are so in any case, and which are not null then."""

        # What a parameter names after another value for it is nothing that the caller has given
        rebound = fresh.rebound | stale.rebound
        slots = [(slot, root) for slot, root in self.slots(function) if root not in rebound or (slot[0] if isinstance(slot, tuple) else slot) in function["outputs"]]
        ends = fresh.on_true, fresh.on_false, stale.on_true, stale.on_false
        return (
            *(frozenset(slot for slot, root in slots if state is None or state.is_checked(root)) for state in ends),
            *(frozenset(slot for slot, root in slots if state is None or slot == THIS or root in state.present) for state in ends[:2]),
        )

    def _derive_needs(self) -> None:
        """Methods that must not be called on a destroyed entity, or on a part of one: they use its locked data or call a method that does."""

        methods = {usr for usr, function in self.functions.items() if (function["entity_this"] or function["storage_this"]) and not function["accepts_this"]}
        self.needs_this = {usr for usr in methods if self.locks.uses_data(usr)}

        def step(usr: str) -> bool:
            if usr in self.needs_this:
                return False

            is_inherited = any(body["usr"] in self.needs_this for body in self.overriders(usr))

            if not is_inherited and not any(use.root == THIS and use.launch == ENTRY for use in self.flow(self.functions[usr], unchecked=[THIS]).run().uses):
                return False

            self.needs_this.add(usr)
            return True

        self.settle(methods - self.needs_this, step, "Which entity methods need a living entity")
        self._derive_field_needs()

    def _derive_field_needs(self) -> None:
        self.needs_fields = set()
        roots_of: dict[str, dict[str, tuple]] = {}

        for usr, function in self.functions.items():
            roots = {root: slot for slot, root in function.get("_fields", ())}
            outputs = {index: function["params"][index] for index in function["outputs"]}
            roots.update((root, (OUTPUT, index)) for index, (name, kind) in outputs.items() if kind in ("entity", "list") for root in (name, name + "[]"))

            if roots:
                roots_of[usr] = roots

        def step(usr: str) -> bool:
            roots, before = roots_of[usr], len(self.needs_fields)
            uses = self.flow(self.functions[usr], unchecked=roots).run().uses
            self.needs_fields |= {(usr, roots[use.root]) for use in uses if use.root in roots and use.launch == ENTRY}
            return len(self.needs_fields) != before

        self.settle(roots_of, step, "Which records need living entities")

    def only_writes(self, usr: str, index: int) -> bool:
        """Whether a function just puts something into a variable of its caller, whatever entity that names before."""

        if index not in self.callees.get(usr, {}).get("outputs", ()):
            return False

        bodies = self.locks.bodies(usr) or [item for item in (self.resolve(usr),) if item in self.functions]
        return bool(bodies) and not any((body, (OUTPUT, index)) in self.needs_fields for body in bodies)

    def needs_alive_this(self, usr: str) -> bool:
        resolved = self.resolve(usr)

        if self.functions.get(resolved, {}).get("accepts_this"):
            return False

        if any(body["usr"] in self.needs_this for body in self.overriders(usr)):
            return True

        # A body that no file shows may use anything; with only some files read that says nothing
        return not self.partial and self.locks.is_unseen(usr)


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
        self.summaries = program.summaries
        self.uses: list[Use] = []
        self.asked_in_doubt: set[int] = set()  # Questions to entities that may have ended meanwhile, by their nodes
        self.on_true: State | None = None
        self.on_false: State | None = None
        self.visited_lambdas: set[str] = set()
        self.rebound: set[str] = set()  # Parameters, and fields of them, that name another entity than the one that the caller gave
        self.found = False  # Whether the function may return an entity from a place that may keep destroyed ones
        self.ended: set[str] = set()  # Entities whose life the function ends on some path
        self.ended_classes: set[tuple[str, ...]] = set()  # Of the entities that its callees have found and ended, or got without a name
        self._elements: dict[str, str] = {}  # Loop variables with the elements they go through
        self._ranges: dict[str, tuple[str, ...]] = {}  # Lists without a name with the class of what a loop takes from them
        self._follows_places = program.locks is not None
        self._lambda_found: list[Launch | None] = []  # The same for each lambda that is being read
        self._closure_found: dict[tuple[str, int], Launch | None] = {}  # By the lambda and the call that runs it
        self._site = 0  # The call that runs a lambda now
        self._given: Launch | None = None  # Why the elements that an algorithm gives to a lambda may be destroyed
        self._aliases: dict[str, str] = {}
        self._casts: dict[str, str] = {}  # Aliases that went through a checked cast, with the class it asked for
        self._tracked: set[str] = {*(root for _slot, root in program.slots(function)), *(name for name, kind in function["params"] if kind == "storage")}
        self._loops: list[tuple[list, list | None, int]] = []
        self._switches: list[State | None] = []
        self._inline_returns: list | None = None
        self._inline_stack: list[str] = []
        self._guards: list[list[Guard]] = []  # Of each open scope
        self._guard_base = 0
        self._protected: list[Protected] = []
        self._leaving = 0  # Number of scopes around the guard that is being read, which no exception may leave
        self._failed: State | None = None  # The last state that an exception of a callee was read with, as long as the same scopes and handlers are around
        self._bans = 0
        self._records: dict[str, list[str]] = {}  # Callbacks kept in a field of a local record
        self._again: dict[str, Launch | None] = {}  # Parameters of lambdas that call themselves, with the launch before such a call

        state = {root: ENTRY for root in unchecked}

        if function["accepts_this"]:
            state.setdefault(THIS, ACCEPTED)

        for index, (name, kind) in enumerate(function["params"]):
            if kind == "list":
                self._tracked.update(self.entities_of([name]))

            # A script call refuses a destroyed argument, but not a destroyed element of a list
            launch = ACCEPTED if index in function["accepts"] else Launch(0, "a script call that lists it", "") if kind == "list" and function["export"] else None

            if launch is not None and kind in ("entity", "list"):
                state.update((item, launch) for item in self.entities_of([name]) if item not in state)

        # And nobody asks about the fields of an object that a script passes
        for _slot, root in function.get("_fields", ()) if function["export"] else ():
            state.setdefault(root, Launch(0, "a field of an object that a script passes", "", is_place=True))

        owned = frozenset(name for index, (name, _kind) in enumerate(function["params"]) if index in function["owns"])
        self._entry = State({root: launch for root, launch in state.items() if root not in owned}, frozenset(), owned)

    def run(self) -> Flow:
        end = self.statement(self.function["body"], self._entry)
        self.on_true, self.on_false = join(self.on_true, end), join(self.on_false, end)
        return self

    def run_deferred(self, key: str) -> Flow:
        """A lambda kept for later starts in another context: everything it captured is unchecked."""

        entry = self.unit.lambdas[key]
        launch = Launch(0, "the function that stored this callback", "")
        state = {name: ACCEPTED for name, kind in entry["params"] if kind == "entity" and self.unit.wary & {key, entry["pattern"]}}

        state.update(dict.fromkeys(self.entities_of(self.unit.captured(key)), launch))
        self._tracked = set(state)
        self.statement(entry["body"], State(state))
        return self

    # Roots

    def root(self, node) -> str | None:
        """The variable, record field or list element an expression names, after following aliases."""

        given, node = node, unwrap(node, PASS_THROUGH | LIST_COPY)

        if not isinstance(node, tuple):
            return None
        if node[0] == "var":
            name = self.resolve(node[1])

            # What is in an optional value, or behind an iterator, is an element of it
            return name + "[]" if given[0] == "call" and given[7] == "entity" and name != THIS and self._kind_of_variable(name) in ("list", "") else name
        if node[0] == "assign":
            return self.root(node[1])
        if node[0] == "member":
            base = self.root(node[2])

            if is_own_member(node):
                return base
            if node[1] in PAIR and node[4] in ("entity", "list") and base is not None and base.endswith("[]"):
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
            if base is not None and base.endswith("[]") and node[7] in ("entity", "list"):
                return base
        if node[0] == "call" and node[2] == node[3] and node[7] == "list" and node[4] is None and len(node[5]) == 1:
            # A copy of a list has the same entities
            base = self.root(node[5][0])
            return base if base is not None and self.unit.kinds.get(base) == "list" else None

        return None

    def single(self, node) -> str | None:
        """The name of the one entity that an expression stands for: with another index, or after a step, the same words lead to another element."""

        root = self.root(node)

        if root is None or not root.endswith("[]"):
            return root if root is None or not root.endswith(tuple(f".{part}" for part in PAIR)) or variable_of(root) not in self.unit.changed else None

        base = root.removesuffix("[]")
        is_one = self._kind_of_variable(base) == "" or base in self.unit.nullable
        return root if is_one and variable_of(base) not in self.unit.changed else None

    def object_root(self, node) -> str | None:
        """The name of an entity, also when the expression is the object that keeps its data."""

        node = unwrap(node, PASS_THROUGH)

        while isinstance(node, tuple) and node[0] == "member" and (node[4] == "storage" or self.is_owner_link(node)):
            node = unwrap(node[2], PASS_THROUGH)

        return self.root(node)

    def is_owner_link(self, node) -> bool:
        """Whether an expression reads which entity an object belongs to."""

        node = unwrap(node, PASS_THROUGH)
        return isinstance(node, tuple) and bool(node) and node[0] == "member" and node[7] == "owner" and node[4] == "entity" and self.kind_of(node[2]) == "storage"

    def life_of(self, node) -> str | None:
        """The name whose end is the end of an object: an entity, or the one that this part of its data belongs to."""

        while node is not None:
            root = self.object_root(node)
            node = unwrap(node, PASS_THROUGH)

            if root is not None or not isinstance(node, tuple) or not node or self.kind_of(node) != "storage" or node[0] not in ("call", "member"):
                return root

            node = node[4] if node[0] == "call" else node[2]

        return None

    def life_root(self, node) -> str | None:
        """The name of an entity; that of its owner for a part, and for what a part tells about its owner."""

        return self.life_of(node) if self.kind_of(node) == "storage" or self.is_owner_link(node) else self.root(node)

    def one_life(self, node) -> str | None:
        """The same for one certain entity only, which an element of a list is not."""

        root = self.life_root(node)
        return root if root is None or not root.endswith("[]") else self.single(node)

    def leaders(self) -> set[str]:
        """Variables that are no entity and no list, but lead to an entity, as an iterator does."""

        if "_leaders" not in self.function:
            found = (unwrap(node, PASS_THROUGH) for node in walk(self.trees()) if node[0] == "call" and node[2] in PASS_THROUGH and node[7] == "entity")
            self.function["_leaders"] = {node[1] for node in found if isinstance(node, tuple) and node and node[0] == "var" and node[1] != THIS and self._kind_of_variable(node[1]) == ""}

        return self.function["_leaders"]

    def leads_to_entity(self, name: str) -> bool:
        """Whether a variable stands for entities, or leads to some through its elements or fields."""

        if "_readers" not in self.function:
            found = (unwrap(node[2], PASS_THROUGH) for node in walk(self.trees()) if node[0] == "member" and node[4] in ("entity", "list", "storage") and not is_own_member(node))
            self.function["_readers"] = {node[1] for node in found if isinstance(node, tuple) and node and node[0] == "var"}

        return self._kind_of_variable(name) in ("entity", "list", "storage") or name in self.leaders() or name in self.function["_readers"]

    def trees(self) -> list:
        return self.program.trees_of(self.function)

    def entities_of(self, names: Iterable[str]) -> Iterator[str]:
        """The names of all entities that some variables lead to: themselves, their elements and the fields of records."""

        for name in names:
            kind = self._kind_of_variable(name)

            if kind in ("entity", "list"):
                yield name
            if kind == "list" or name in self.leaders():
                yield name + "[]"
            if kind in ("", "list"):
                yield from (f"{name}.{field_name}" for field_name in self.record_fields() if kind == "" or field_name in PAIR)

    def resolve(self, name: str) -> str:
        return self._aliases.get(name, name)

    def may_stand_for(self, name: str, source: str) -> bool:
        """Whether a name is another name of an entity for good: none of the two gets another value, and an element is an entity of its own."""

        names = {variable_of(name), variable_of(source)}
        return source != name and not source.endswith("[]") and not names & self.unit.changed and not names & self.unit.moved

    def _kind_of_variable(self, name: str) -> str:
        if name == THIS:
            return next((kind for kind in OBJECTS if self.function[f"{kind}_this"]), "")

        # An element of a list and a field of a record stand for one entity
        return "entity" if name.endswith("[]") or "." in name else self.unit.kinds.get(name, "")

    def kind_of(self, node) -> str:
        """What an expression gives, as far as declarations tell."""

        node = unwrap(node, PASS_THROUGH)

        if not isinstance(node, tuple) or not node:
            return ""
        if node[0] == "var":
            return self._kind_of_variable(node[1])
        if node[0] == "member":
            return node[4]
        if node[0] == "call":
            return node[7]
        if node[0] == "cond":
            return self.kind_of(node[2]) or self.kind_of(node[3])
        if node[0] == "assign":
            return self.kind_of(node[1])

        return self.kind_of(node[1][0]) if node[0] == "other" and len(node[1]) == 1 else ""

    def cast_of(self, node) -> str | None:
        """The class of a checked cast between an entity and this value, which may therefore be null while the entity is not."""

        while isinstance(node, tuple) and (is_own_member(node) or (node[0] == "call" and node[2] in PASS_THROUGH | LIST_COPY)):
            if node[0] == "member":
                node = node[2]
                continue
            if node[2] == CHECKED_CAST:
                target = CAST_TARGET.search(node[1])
                return target.group(1) if target is not None else ""

            node = node[4] if node[4] is not None and node[2] != "from_addref" else node[5][0] if node[5] else None

        if not isinstance(node, tuple):
            return None
        if node[0] == "member":
            return self._casts.get(f"{self.root(node[2])}.{node[1]}")

        return self._casts.get(node[1]) if node[0] == "var" else None

    def name_alias(self, name: str, source: str, value) -> None:
        """Make a variable another name of an entity."""

        self._aliases[name] = source
        cast = self.cast_of(value)

        if cast is not None:
            self._casts[name] = cast
        else:
            self._casts.pop(name, None)

    def is_entity(self, root: str) -> bool:
        return (root == THIS and self.function["entity_this"]) or root.endswith("[]") or "." in root or self.unit.kinds.get(root) == "entity"

    def ends_with_entity(self, root: str) -> bool:
        """Whether a name stands for an entity or for a part of one, which nobody may use after the end of the entity."""

        return self.is_entity(root) or self._kind_of_variable(root) == "storage"

    def use(self, state: State | None, root: str | None, line: int, what: str) -> None:
        if state is None or root is None or root not in state.unchecked or self.silent or not self.ends_with_entity(root):
            return

        item = Use(root, state.unchecked[root], line, what)

        if item not in self.uses:
            self.uses.append(item)

    # Values that may be destroyed already

    def doubt(self, value, state: State) -> Launch | None:
        """Why a value may be a destroyed entity: what is known about its name, or the place it comes from."""

        given, value = value, unwrap(value, PASS_THROUGH | LIST_COPY)

        if isinstance(value, list):
            return next(filter(None, (self.doubt(item, state) for item in value)), None)
        if not isinstance(value, tuple) or not value:
            return None

        root = self.root(given)

        if root is not None:
            return state.unchecked.get(root + "[]", state.unchecked.get(root))
        if not self._follows_places:
            return None
        if value[0] == "member":
            return self.doubt_of_field(value, state)
        if value[0] == "call":
            return self.doubt_of_result(value, state)
        if value[0] == "cond" and id(value) in state.chosen:
            return state.chosen[id(value)]
        if value[0] in ("cond", "and", "or"):
            return self.doubt(list(value[-2:]), state)

        return self.doubt([item for _name, item in value[1]] if value[0] == "record" else value[1], state) if value[0] in ("record", "other") else None

    def doubt_of_field(self, node: tuple, state: State) -> Launch | None:
        name, base, source = node[1], node[2], node[7]

        # The engine outlives every entity
        if source in RULED or node[4] == "engine":
            return None

        # A pair belongs to its container
        return self.doubt(base, state) if name in PAIR else Launch(0, f"field {name}", "", is_place=True)

    def doubt_of_result(self, node: tuple, state: State) -> Launch | None:
        _kind, usr, name, parent, target, arguments, _line, returns = node
        callee = self.program.callees.get(usr, {})
        place = Launch(0, name if name == RAW_CAST else f"the result of {f'{parent}::{name}' if parent else name}", "", is_place=True)

        if name == RAW_CAST:
            return place
        if name in FACTORIES or callee.get("holder_cover") or returns == "engine" or not callee.get("keeps", True):
            return None

        keys = self.closure_keys(target, usr) if name == "operator()" else []

        if keys:
            return next(filter(None, (self._closure_found.get((key, id(node)), place) for key in keys)), None)
        if self.is_unknown_callback(node):
            return place

        bodies = self.bodies(usr)

        if bodies:
            return place if any(body in self.program.doubts for body in bodies) else None
        if callee.get("owner") == "audited" and returns in ("entity", "list") and target is None:
            return None if self.program.provides_cover(usr) else place

        # A container, an iterator or an algorithm hands out what it got, or what its lambda has made of that
        return self.doubt([target, *arguments], state) or self.doubt_of_lambdas(node)

    def doubt_of_lambdas(self, node: tuple) -> Launch | None:
        """The same for what the lambdas in a call have returned there."""

        return next(filter(None, (self._closure_found.get((key, id(node))) for key in self.givers(node))), None)

    def givers(self, node: tuple) -> list[str]:
        """Lambdas in a call of a library function whose results may be what the function returns or puts somewhere."""

        return [key for item in node[5] for key in self.argument_keys(item)] if library_name(node) not in KEEP_ELEMENTS - TRANSFORMS else []

    def bodies(self, usr: str) -> list[str]:
        """The bodies behind a call that the lock proof has read."""

        return self.program.locks.bodies(usr) if usr and self.program.locks is not None else []

    def suspect(self, name: str, launch: Launch | None, state: State) -> State:
        """Give a variable what is suspected about its value."""

        if launch is None:
            return state

        for item in self.entities_of([name]) if self._kind_of_variable(name) == "list" else (name, name + "[]") if name in self.leaders() or name.startswith("range@") else (name,):
            self._tracked.add(item)
            state = state.with_unchecked(item, launch)

        return state

    def record_fields(self) -> list[str]:
        """Names of the fields with entities that the function, or whatever it calls, puts into records or reads from them."""

        if "_record_fields" not in self.function:
            nodes = [node for node in walk(self.trees()) if node[0] in ("member", "call")]
            found = {node[1] for node in nodes if node[0] == "member" and node[4] == "entity" and not is_own_member(node)}

            for usr in {node[1] for node in nodes if node[0] == "call"}:
                found |= self.program.builders.get(usr, {}).keys()
                found |= {name for (_index, name), _root in self.program.functions.get(usr, {}).get("_fields", ()) if name in self.program.entity_fields}

            self.function["_record_fields"] = sorted(found)

        return self.function["_record_fields"]

    # Expressions

    def visit(self, node, state: State | None) -> State | None:
        if node is None or state is None:
            return state
        if isinstance(node, list):
            for item in node:
                state = self.visit(item, state)
            return state

        kind = node[0]

        if kind in ("var", "bool", "function"):
            return state
        if kind == "lambda":
            return self.captured_values(node[1], self.visit(self.unit.values_of(node), state))
        if kind in ("and", "or", "not", "call"):
            return join(*self.condition(node, state))
        if kind == "cond":
            yes, no = self.condition(node[1], state)
            return self.chosen_from(node, self.visit(node[2], yes), self.visit(node[3], no))
        if kind == "throw":
            self.thrown(node[2], self.fail(self.visit(node[1], state), node[3]))
            return None
        if kind == "assign":
            return self.assign(node[1], node[2], state)
        if kind == "member":
            return self.visit(node[2], state)
        if kind == "record":
            return self.visit([value for _name, value in node[1]], state)

        return self.visit_apart(node[1], state)

    def chosen_from(self, node: tuple, yes: State | None, no: State | None) -> State | None:
        """Either side of a conditional expression is its value only after its own answer, so each one is judged there."""

        after = join(yes, no)
        doubts = (self.doubt(side, state) for side, state in ((node[2], yes), (node[3], no)) if state is not None)
        return replace(after, chosen={**after.chosen, id(node): next(filter(None, doubts), None)}) if after is not None else None

    def visit_apart(self, nodes: list, state: State | None) -> State | None:
        """Expressions without an order: what one of them does may be done before any of the others is read."""

        result = self.visit(nodes, state)

        for node in nodes[1:] if state is not None else ():
            if self.disturbs(node):
                result = join(result, self.visit([node, *(item for item in nodes if item is not node)], state))

        if result is None or not result.chosen or len(nodes) < 2:
            return result

        # Nobody knows whether a conditional expression has given its answer before another operand has run scripts
        late = [node for node in nodes if any(self.disturbs(item) for item in nodes if item is not node)]
        return replace(result, chosen={key: doubt for key, doubt in result.chosen.items() if key not in {id(item) for item in walk(late)}}) if late else result

    def disturbs(self, node) -> bool:
        """Whether an expression may change what is known about entities that it does not name."""

        return any(self.program.is_launch(self.unit, call) or self.program.is_end(call) for call in self.unit.calls_in(self.program, node))

    def visit_operands(self, node: tuple, state: State | None) -> State | None:
        """What a call is made on and its arguments, in their turns."""

        for _turn, items in groupby(operands_of(node), key=lambda item: item[0]):
            state = self.visit_apart([item for _turn, item in items], state)

        return state

    def captured_values(self, key: str, state: State | None) -> State | None:
        """A variable of a lambda that has an initializer gets its value when the lambda is created."""

        for name in sorted(self.unit.captured(key)) if key in self.unit.lambdas else ():
            value = self.unit.captures.get(name)

            if state is not None and value and value[0] is not None:
                state = self.bind(name, value[0], state)

        return state

    def assign(self, target, value, state: State | None) -> State | None:
        state = self.visit(value, state)

        if isinstance(target, tuple) and target[0] == "member" and isinstance(target[2], tuple) and target[2][0] == "var" and self.program.is_lambda(value):
            self._records.setdefault(target[2][1], []).extend(self.argument_keys(value))
        if state is None:
            return None
        if isinstance(target, tuple) and target[0] == "var":
            return self.bind(target[1], value, state)

        state = self.visit(target, state)
        place = self.root(target)

        if place is None:
            # Nobody has a name for the element, but the list that it belongs to has one
            name = self.program.variable_behind(self.unit, target)
            place = self.resolve(name) + "[]" if name is not None and self._kind_of_variable(self.resolve(name)) == "list" else None
        if state is not None and place is None:
            self.keep_living(target, [value], state)
        if state is None or place is None or place == THIS or self._kind_of_variable(place) not in ("", "entity", "list"):
            return state

        return self.put(place.removesuffix("[]"), [value], state) if place.endswith("[]") else self.bind(place, value, state)

    def named(self, name: str, value, state: State) -> State:
        """A new variable is another name of the entity that it is made from, as long as none of the two changes."""

        source = self.root(value)

        if self._kind_of_variable(name) in ("", "list") or source is None or not self.may_stand_for(name, source):
            return self.bind(name, value, state)

        state = self.emptied(name, state)
        self._tracked.add(name)
        self.name_alias(name, source, value)
        return state

    def bind(self, name: str, value, state: State) -> State:
        """Give a variable a new value: from now on it is known by its name as well as by the one it had."""

        if name == THIS or any(name == item or name.startswith(item + ".") for item, _kind in self.function["params"]):
            self.rebound.update((name, *(root for _slot, root in self.program.slots(self.function) if root.startswith(name + "."))))

        source, launch, known = self.root(value), self.doubt(value, state), state
        kind, taken = self._kind_of_variable(name), self.program.taken_from(self.unit, value)

        # A part of an entity, and the link from a part to its entity, are other names of one life; an object of nobody has its own
        if kind == "storage" or (kind == "entity" and self.is_owner_link(value)):
            source = self.life_of(value)
            source = source if source is not None and self.ends_with_entity(source) else None
            launch = state.unchecked.get(source) if source is not None else None

        state = self.emptied(name, state)

        if taken is not None:
            # It is null from here on, or has another value
            state = replace(state, same=frozenset(pair for pair in state.same if pair[1] != taken)) if state.same else state
        elif kind in ("entity", "storage") and source not in (None, name) and not source.endswith("[]") and self.ends_with_entity(source):
            state = state.with_same(name, source, is_whole=self.cast_of(value) is None)

        self._tracked.update(self.entities_of([name]) if kind != "storage" else [name] if source is not None else [])

        if kind == "":
            return self.fill_record(name, value, self.suspect(name, launch, state))

        state = state.with_absent(name) if source in known.absent else state
        state = state.with_owned(name) if source in known.owned else state
        return self.suspect(name, launch, state)

    def emptied(self, name: str, state: State) -> State:
        """A variable before it gets a value: nothing is known about it, its elements and its fields."""

        for item in (name, name + "[]", *sorted(item for item in {*self._tracked, *self._aliases} if item.startswith(name + "."))):
            self._aliases.pop(item, None)
            self._casts.pop(item, None)
            state = state.forgotten(item)

        return state

    def fill_record(self, name: str, value, state: State) -> State:
        """The entities in a record: its braces, its builder or another record tell them; about all others nothing is known."""

        told = self.told_fields(name, value)
        is_empty = value is not None and self.program.is_nothing(value)

        for field_name, item in told.items():
            key, source = f"{name}.{field_name}", self.root(item)
            self._tracked.add(key)

            if self.program.is_lambda(item):
                self._records.setdefault(name, []).extend(self.argument_keys(item))
            if source is not None and self.may_stand_for(name, source):
                self.name_alias(key, source, item)
            else:
                state = self.bind(key, item, state)

        for field_name in self.record_fields() if self._follows_places or is_empty else ():
            self._tracked.add(f"{name}.{field_name}")

            if is_empty:
                state = state.with_absent(f"{name}.{field_name}")
            elif field_name not in told:
                launch = self.doubt(("var", name), state) if field_name in PAIR else Launch(0, f"field {field_name}", "", is_place=True)
                state = self.suspect(f"{name}.{field_name}", launch, state)

        return state

    def told_fields(self, name: str, value) -> dict[str, object]:
        """The fields of a record with the values that an expression gives them."""

        while isinstance(value, tuple) and value and (value[0] == "call" and value[1] not in self.program.builders or value[0] == "other" and len(value[1]) == 1):
            if value[0] == "other":
                value = value[1][0]
            elif value[2] in PASS_THROUGH and value[4] is not None:
                value = value[4]
            elif (len(value[5]) == 1 and value[2] in PASS_THROUGH | {"optional"}) or self._is_copy(value):
                value = value[5][0]
            else:
                return {}

        # The old value of the variable is gone by now
        if not isinstance(value, tuple) or not value or any(node == ("var", name) for node in walk(value)):
            return {}
        if value[0] == "record":
            return {field_name if field_name != ANY_FIELD else f"{ANY_FIELD}{index}": item for index, (field_name, item) in enumerate(value[1])}
        if value[0] == "call":
            told = {field_name: value[5][index] for field_name, index in self.program.builders[value[1]].items() if index < len(value[5])}
            # What has no name may be something else by the time the function is over
            return told if not self.disturbs(value) else {field_name: item for field_name, item in told.items() if self.root(item) is not None or self.program.is_nothing(item)}
        if value[0] == "var":
            fields = ((item, f"{self.resolve(value[1])}.{item}") for item in self.record_fields())
            return {item: ("member", item, value, False, "entity", "", 0, "") for item, key in fields if key in self._tracked or key in self._aliases}

        return {}

    def _is_copy(self, call: tuple) -> bool:
        """Whether a constructor makes a copy, or wraps its only argument."""

        callee = self.program.callees.get(call[1], {})
        return call[2] == call[3] and len(call[5]) == 1 and (callee.get("owner", "audited") != "audited" or callee.get("hidden", False))

    def put(self, name: str, values: list, state: State, node: tuple | None = None) -> State:
        """A variable may name other entities as well: some of the given ones, or of those that the lambdas in a call have returned."""

        if self._kind_of_variable(name) != "list":
            return join(state, self.bind(name, values[0] if len(values) == 1 else ("other", values), state))

        return self.suspect(name, self.doubt(values, state) or (self.doubt_of_lambdas(node) if node is not None else None), state)

    def keep_living(self, place, values: list, state: State) -> None:
        """Whoever reads a field with a rule finds living entities there. All others ask, but nobody takes an ended entity out of any field."""

        place = unwrap(place, PASS_THROUGH)

        while isinstance(place, tuple) and place and place[0] == "call" and place[2] in ELEMENT_ACCESS:
            place = unwrap(place[4], PASS_THROUGH)

        if not isinstance(place, tuple) or not place or place[0] != "member" or place[7] == "plain":
            return

        what, is_believed = f"a write to the field {place[1]}", place[7] in RULED

        for value in values:
            root = self.life_root(value)

            if root is None and (is_believed or not is_unknown(self.doubt(value, state))):
                self.use_value(value, place[6], what, state)

            for item in () if root is None else self.entities_of([root]) if self._kind_of_variable(root) in ("", "list") else (root,):
                if is_believed or not is_unknown(state.unchecked.get(item)):
                    self.use(state, item, place[6], what)

    def rewritten(self, node: tuple, state: State | None) -> State | None:
        """What a call leaves in the variables that it may write to."""

        is_library = self.program.callees.get(node[1], {}).get("owner", "audited") != "audited" and node[3] not in FUNCTION_OBJECTS
        name = library_name(node)

        # With only some of the files read a missing body says nothing
        if self.program.partial and not is_library:
            return state

        for place in self.program.changed_by(self.unit, node):
            root = self.root(place) if state is not None else None
            others = [item for item in (node[4], *node[5]) if item is not None and item is not place] if is_library and name != "get_pp" else [anything(node)]

            if root is None and state is not None and is_library and name not in KEEP_ELEMENTS:
                self.keep_living(place, others, state)
            if root is None or root == THIS:
                continue

            variable = root.removesuffix("[]")
            kind = self._kind_of_variable(variable)

            if kind in ("entity", "list", "storage"):
                # The lock proof knows what the bodies leave in the variables of their callers
                if others and not self.bodies(node[1]) and not (is_library and name in KEEP_ELEMENTS and name != "operator[]"):
                    state = self.put(variable, others, state, node)
            elif kind == "" and (not is_library or name in ("swap", "exchange") or (name == "emplace" and node[3] == "optional")):
                state = self.bind(variable, ("other", node[5]) if name == "emplace" and is_library else None, state)
            elif kind == "" and variable in state.facts:
                state = state.forgotten(variable)

        return state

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
        if kind == "cond":
            yes, no = self.condition(node[1], state)
            (left_yes, left_no), (right_yes, right_no) = self.condition(node[2], yes), self.condition(node[3], no)
            after = self.chosen_from(node, join(left_yes, left_no), join(right_yes, right_no))
            doubt = {id(node): after.chosen[id(node)]} if after is not None else {}
            sides = join(left_yes, right_yes), join(left_no, right_no)
            return tuple(replace(side, chosen={**side.chosen, **doubt}) if side is not None else None for side in sides)
        if kind == "var":
            if node[1] in state.facts:
                return self.recall(node[1], state)

            return self.with_value(state, node), self.without_value(state, node)
        if kind == "call":
            if node[2] == "operator bool":
                source = node[4][2] if isinstance(node[4], tuple) and node[4][0] == "member" and node[4][1] == "operator bool" else node[4]

                # An empty result is an answer of the call that gave it
                yes, no = self.condition(source, state) if isinstance(source, tuple) and source[0] == "call" else (self.visit(node[4], state),) * 2
                return self.with_value(yes, node[4]), self.without_value(no, node[4])

            return self.call(node, state)

        state = self.visit(node, state)
        return state, state

    def with_value(self, state: State | None, node) -> State | None:
        state = state.with_present(self.single(node)) if state is not None else None
        node = unwrap(node, PASS_THROUGH)
        node = node[2] if is_own_member(node) else node
        name = node[1] if isinstance(node, tuple) and node[0] == "var" else None
        return replace(state, proper=state.proper | {name}) if state is not None and name in self._casts else state

    def without_value(self, state: State | None, node) -> State | None:
        root = self.single(node)

        # Data that belong to no entity do not end with one
        if state is not None and self.is_owner_link(node):
            return state.checked(self.object_root(node))
        if state is None or root is None or not self.is_entity(root) or self.cast_of(node) is not None:
            return state

        return state.with_absent(root)

    def recall(self, name: str, state: State) -> tuple[State, State]:
        """Apply what a remembered condition proved; a launch in between has already dropped the memory."""

        results = []

        for roots in state.facts[name]:
            result = state

            for root in roots:
                result = result.checked(root)

            results.append(result)

        return results[0], results[1]

    def call(self, node: tuple, state: State) -> tuple[State | None, State | None]:
        may_throw = node[2] not in PASS_THROUGH | ALIVE_CHECKS and self.program.callees.get(node[1], {}).get("throws", True)

        # The callee may fail before it has done anything, or when all is done; a lambda that is read right here fails where its body does
        may_throw = may_throw and not self.is_read_here(node)

        if may_throw:
            self.fail(state)

        sides = self.known_call(node, state)

        if sides is None:
            # The callee starts only after its arguments, and they may run scripts themselves
            state = self.visit_operands(node, state)
            sides = self.called(node, state) if state is not None else (None, None)
        if may_throw:
            self.fail(join(*sides))
            self.fail(self.broken_off(node, join(*sides)))

        return sides

    def broken_off(self, _node: tuple, _state: State | None) -> State | None:
        """What a call leaves that fails after a part of its work; nothing for one that has done all of it by then, or none."""

    def known_call(self, node: tuple, state: State) -> tuple[State | None, State | None] | None:
        """What follows from a call whose meaning is known without its body."""

        _kind, usr, name, _parent, target, arguments, _line, _returns = node

        if name in PASS_THROUGH and usr not in self.program.functions:
            state = self.visit_operands(node, state)
            state = self.rewritten(node, state) if name in HANDLE_WRITES else state
            return state, state
        if name == "operator=" and arguments and target is not None:
            state = self.assign(target, arguments[0], state)
            self.use_whole_objects(node, state)

            # One that the project has written may do anything else as well
            return self.called(node, state) if state is not None and self.program.overriders(usr) else (state, state)
        if name in ALIVE_CHECKS and self.object_root(target) is not None:
            state, root = self.visit(target, state), self.one_life(target)

            if state is None:
                return None, None

            state = state.with_present(root)
            alive = state.checked(root)
            self.asked_in_doubt |= {id(node)} if alive is not state else set()
            return state, alive

        keys = self.closure_keys(target, usr) if name == "operator()" else []

        if keys:
            sides = self.run_closures(keys, arguments, self.visit_operands(node, state), id(node))
            names = {self.program.variable_behind(self.unit, place) for place in self.program.changed_by(self.unit, node)}

            # Through a parameter a lambda changes only flags and numbers; a new entity for one is refused where it is written
            return tuple(self.without_answers(names, side) for side in sides)

        return None

    def without_answers(self, names: set[str | None], state: State | None) -> State | None:
        """Variables that somebody has changed, so nothing that they have remembered counts any more."""

        for name in sorted(filter(None, names)):
            state = self.bind(name, None, state) if state is not None and self._kind_of_variable(name) == "" else state

        return state

    def called(self, node: tuple, state: State) -> tuple[State | None, State | None]:
        """Any other call, once its target and arguments are evaluated."""

        _kind, usr, name, parent, target, arguments, line, _returns = node
        root = self.root(target)

        if name == ENDS_PROCESS:
            return None, None
        if name == RETHROWS:
            self.thrown(line, self.fail(state, ()))
            return None, None
        if name == "MarkAsDestroying" and root is not None:
            self.use(state, root, line, "MarkAsDestroying")
            state = state.with_owned(root) if self.single(target) is not None else state

        self.check_arguments(node, state)
        launches = self._bans == 0 and self.program.is_launch(self.unit, node)
        launch = Launch(line, describe(target) if name == "operator()" else name, usr)
        state = self.run_argument_lambdas(node, state, launch if launches else None)

        if state is None:
            return None, None

        before = state

        slots, classes = self.program.ends_of(usr) if self._bans == 0 else (frozenset(), frozenset())
        slots = frozenset({THIS}) if name == END_OF_LIFE else slots
        over, unnamed = self.given_to(slots, node)
        classes |= unnamed

        if launches:
            if name == "Fire" and parent == EVENT_CLASS:
                launch = Launch(line, f"{describe(target)}.Fire", usr)

            state = state.after_launch(self.current_roots(), launch)
        elif over or classes:
            state = self.outlived(over, classes, launch, state)

        state = self.rewritten(node, state)
        yes, no = self.apply_summary(node, state, before)
        self.ended_classes |= classes

        for item in sorted(set().union(*map(state.ends_with, over))):
            self.ended.add(item)
            yes, no = (self.end(side, item, launch) for side in (yes, no))

        if name == "operator==":
            sides = [*([] if target is None else [target]), *arguments]

            if len(sides) == 2:
                yes = self.identified(sides[0], sides[1], self.identified(sides[1], sides[0], yes))

        return yes, no

    def given_to(self, slots: frozenset, node: tuple) -> tuple[list[str], set[tuple[str, ...]]]:
        """The entities, or the elements of the lists, that a call gets in these places, and the classes of those without a name."""

        roots, classes = [], set()

        for slot in slots:
            root = self.root(node[4] if slot == THIS else node[5][slot] if slot < len(node[5]) else None)

            if root is not None:
                roots.append(root + "[]" if self.unit.kinds.get(root) == "list" else root)
            else:
                classes |= {()} if node[2] == END_OF_LIFE else self.program.classes_of(node[1], slot)

        return roots, classes

    def end(self, state: State | None, root: str, launch: Launch) -> State | None:
        """The life of an entity is over, and in the middle of a loop that goes for one of the elements as well."""

        state = state.ended(root, launch._replace(is_end=True)) if state is not None else None
        elements = self._elements.get(root)
        return state.with_unchecked(elements, launch._replace(loop=root)) if state is not None and elements is not None and elements not in state.unchecked else state

    def outlived(self, over: list[str], classes: Iterable[tuple[str, ...]], launch: Launch, state: State) -> State:
        """What a call that ends entities without a script leaves in doubt: everything that may be one of them."""

        def in_doubt(roots: Iterable[str]) -> list[str]:
            return [root for root in roots if any(self.may_be(root, lineage) for lineage in classes) or any(self.may_name(root, item) for item in over)]

        launch = launch._replace(is_quiet=True)
        self.fail(state.suspected([*in_doubt(self.current_roots()), *over], launch))
        return state.suspected(in_doubt(self.current_roots()), launch)

    def may_name(self, root: str, entity: str) -> bool:
        """Whether another root may stand for an entity as well; a list names each of its entities once."""

        own = {entity, self._elements.get(entity, entity)}
        return root not in own and root + "[]" not in own and self.may_be(root, self.lineage_of(entity))

    def lineage_of(self, root: str) -> tuple[str, ...]:
        """The class of an entity, or of what a list has, and all that it derives from; nothing when no declaration tells."""

        if root == THIS:
            return self.function["lineage"]

        known = self.unit.lineages
        return known.get(root) or known.get(root + "[]") or self._ranges.get(root.removesuffix("[]"), ())

    def may_be(self, root: str, lineage: tuple[str, ...]) -> bool:
        own = self.lineage_of(root)
        return not own or not lineage or own[0] in lineage or lineage[0] in own

    def identified(self, value, other, state: State) -> State:
        """An entity that a lookup finds at this very moment is as alive as whatever the lookup asks."""

        source = unwrap(other)
        found = isinstance(source, tuple) and source[0] == "call" and self.root(other) is None and self.program.callees.get(source[1], {}).get("owner") == "audited"
        return state.checked(self.single(value)) if found and self.doubt(other, state) is None else state

    def current_roots(self) -> set[str]:
        return {self._aliases.get(root, root) for root in self._tracked}

    def check_arguments(self, node: tuple, state: State) -> None:
        if self.silent:
            return

        _kind, usr, name, parent, target, arguments, line, _returns = node
        callee, root = self.program.callees.get(usr, {}), self.life_root(target)

        if name == "Fire" and parent == EVENT_CLASS:
            self.use(state, root, line, f"the owner of {describe(target)}")
        elif root is not None and self.program.needs_alive_this(usr):
            self.use(state, root, line, f"{parent}::{name}")
        elif target is not None and self.program.needs_alive_this(usr):
            self.use_value(target, line, f"{parent}::{name}", state)
        self.use_whole_objects(node, state)
        is_callback = name == "operator()" and parent in FUNCTION_OBJECTS

        if name.endswith("Exception") or (callee.get("owner") != "audited" and name not in FACTORIES and not is_callback):
            return
        if is_callback and (is_open_callback(unwrap(target)) or self.is_wary_callback(target)):
            return

        label = f"the callback {describe(target)}" if is_callback else name

        for index, argument in enumerate(arguments):
            item = self.life_root(argument)

            if self.is_trusting_callback(argument) and self.program.accepts(usr, index):
                self.uses.append(Use(describe(argument), ACCEPTED, line, f"argument {index + 1} of {label}"))
            if item is None and not self.program.accepts(usr, index):
                self.use_value(argument, line, f"argument {index + 1} of {label}", state)
            if item is not None and not self.program.accepts(usr, index) and not self.program.only_writes(usr, index):
                self.use(state, item + "[]" if self.unit.kinds.get(item) == "list" else item, line, f"argument {index + 1} of {label}")

            fields = [name for (place, name), _root in self.program.functions.get(usr, {}).get("_fields", ()) if place == index and (usr, (place, name)) in self.program.needs_fields]

            if item is not None:
                for name in fields:
                    self.use(state, self._aliases.get(f"{item}.{name}", f"{item}.{name}"), line, f"argument {index + 1} of {label}")
            elif fields:
                self.use_fields(argument, fields, line, f"argument {index + 1} of {label}", state)

    def use_whole_objects(self, node: tuple, state: State | None) -> None:
        """A library, or an assignment that the compiler has written, has all data of such an object in its hands."""

        _kind, _usr, name, parent, target, arguments, line, _returns = node

        for index in self.program.whole_objects(node, self.kind_of):
            if index < len(arguments):
                self.use(state, self.life_root(arguments[index] if index >= 0 else target), line, f"argument {index + 1} of {name}" if index >= 0 else f"{parent}::{name}")

    def is_wary_callback(self, value) -> bool:
        """Whether a function object is a parameter that promises to ask by itself which of its arguments are alive."""

        value = unwrap(value)
        # A pack that stands for nothing here still has a place among the marked parameters
        return isinstance(value, tuple) and value[0] == "var" and any(name == value[1] and index in self.function["accepts"] for index, (name, _kind) in enumerate(self.function["params"]))

    def is_trusting_callback(self, value) -> bool:
        """Whether a function object comes from elsewhere and expects living entities only."""

        value = unwrap(value)

        if not isinstance(value, tuple) or (value[4] if value[0] == "member" else self.unit.kinds.get(value[1]) if value[0] == "var" else "") != "function":
            return False

        return not self.program.named_closures(self.unit, value) and not self.is_wary_callback(value)

    def gives_entities(self, value) -> bool:
        """Whether a value is an entity or a list of some, also when it is what an iterator without a name leads to, or a list in braces."""

        if not isinstance(value, tuple) or not value:
            return False
        if value[0] in ("cond", "other"):
            return any(map(self.gives_entities, value[2:] if value[0] == "cond" else value[1]))

        return (value[0] == "call" and value[7] in ("entity", "list")) or self.kind_of(value) in ("entity", "list")

    def use_value(self, value, line: int, what: str, state: State) -> None:
        """A value without a name goes right into a call, or is what the call is made on."""

        returned = unwrap(value)
        launch = self.doubt(value, state) if self.gives_entities(value) else None

        if launch is not None and not self.silent:
            name = returned[1] if returned[0] == "member" else "the value" if returned[0] != "call" else returned[2] if returned[7] else f"what {returned[2]} leads to"
            item = Use(name, launch, line, what)

            if item not in self.uses:
                self.uses.append(item)

    def use_fields(self, value, names: list[str], line: int, what: str, state: State) -> None:
        """The same for the entities in a record without a name: the expression tells them, or nobody does."""

        told = self.told_fields("", value)

        for name in names:
            launch = self.doubt(told[name], state) if name in told else Launch(0, f"field {name}", "", is_place=True)
            item = Use(name, launch, line, what) if launch is not None else None

            if item is not None and item not in self.uses:
                self.uses.append(item)

    def apply_summary(self, node: tuple, state: State, before: State) -> tuple[State, State]:
        """What every body behind a call proves about its arguments."""

        bodies = self.bodies(node[1]) if self.summaries else []
        known = [self.summaries[body] for body in bodies if body in self.summaries]

        if not known or len(known) < len(bodies):
            return state, state

        summary = [frozenset.intersection(*sides) for sides in zip(*known)]
        given = {THIS: node[4], **dict(enumerate(node[5]))}
        roots = {index: self.one_life(value) for index, value in given.items()}
        slots = {index: item for index, item in roots.items() if item is not None}

        for slot in frozenset().union(*summary):
            if isinstance(slot, tuple) and roots.get(slot[0]) is not None:
                key = f"{roots[slot[0]]}.{slot[1]}"
                slots[slot] = self._aliases.get(key, key)

        results = []

        for fresh, stale, there in ((summary[0], summary[2], summary[4]), (summary[1], summary[3], summary[5])):
            result = state

            for slot in slots.keys() & there:
                result = result.with_present(slots[slot])

            for slot, item in slots.items():
                # The null of a checked cast says nothing about the entity behind it
                is_told = slot in there or isinstance(slot, tuple) or self.cast_of(given[slot]) is None

                if is_told and (slot in stale or (slot in fresh and before.is_checked(item))):
                    result = result.checked(item)

            results.append(result)

        return results[0], results[1]

    # Lambdas

    def closure_keys(self, target, usr: str) -> list[str]:
        """Lambdas that a call of ``operator()`` with this Clang name may run."""

        target = unwrap(target)

        if isinstance(target, tuple) and target[0] == "var":
            return [self.unit.instance(key, usr) for key in self.unit.closures.get(target[1], [])]
        if isinstance(target, tuple) and target[0] == "lambda":
            return [self.unit.instance(target[1], usr)]

        return []

    def is_read_here(self, node: tuple) -> bool:
        """Whether the bodies of all lambdas that a call runs are read in its place."""

        keys = self.closure_keys(node[4], node[1]) if node[2] == "operator()" else []
        return bool(keys) and all(key in self.unit.lambdas and key not in self._inline_stack for key in keys)

    def is_unknown_callback(self, node: tuple) -> bool:
        """Whether a call goes through a function object or a pointer that may lead anywhere."""

        is_open = not node[1] or node[3] in FUNCTION_OBJECTS or self.program.callees.get(node[1], {}).get("owner") == "audited"
        return node[2] == "operator()" and is_open and node[1] not in self.program.functions and not self.closure_keys(node[4], node[1])

    def argument_keys(self, argument) -> list[str]:
        value = unwrap(argument)

        if isinstance(value, tuple) and value[0] == "lambda":
            return [value[1]]
        if isinstance(value, tuple) and value[0] == "var":
            return self.unit.closures.get(value[1], []) or self._records.get(value[1], [])
        if isinstance(value, tuple) and value[0] == "record":
            return [key for _name, item in value[1] for key in self.argument_keys(item)]

        return []

    def run_closures(self, keys: list[str], arguments: list, state: State | None, site: int) -> tuple[State | None, State | None]:
        saved, self._site = self._site, site
        yes, no = None, None

        for key in keys:
            result = self.run_lambda(key, arguments, state)
            yes, no = join(yes, result[0]), join(no, result[1])

        self._site = saved
        return yes, no

    def run_lambda(self, key: str, arguments: list | None, state: State | None) -> tuple[State | None, State | None]:
        entry = self.unit.lambdas.get(key)

        if entry is None or state is None:
            return state, state
        if key in self._inline_stack:
            return (self.run_again(entry, arguments, state),) * 2
        if len(self._inline_stack) >= MAX_INLINE_DEPTH:
            raise AnalysisLimit(f"Lambdas are nested too deep in {self.function['path']}: {self.function['name']}")

        # An instance speaks for the generic lambda it comes from
        self.visited_lambdas |= {key, entry["pattern"]}

        # A lambda that calls itself is read with the arguments of those calls too, until they bring nothing new
        for _pass in range(LOOP_PASSES):
            known = self.known_again()
            result = self._run_lambda_once(key, entry, arguments, state)

            if self.known_again() == known:
                return result

        raise AnalysisLimit(f"A recursive lambda did not settle in {self.function['path']}: {self.function['name']}")

    def known_again(self) -> object:
        """What the recursive calls of lambdas have passed so far."""

        return dict(self._again)

    def run_again(self, entry: dict, arguments: list | None, state: State) -> State:
        """A lambda calls itself: its arguments are remembered for another pass, and its body may launch scripts."""

        for index, (name, kind) in enumerate(entry["params"]):
            root = self.root(arguments[index]) if kind == "entity" and arguments is not None and index < len(arguments) else None
            self._again[name] = self._again.get(name) or (state.unchecked.get(root) if root is not None else None)

        if self._bans == 0 and self.program.tree_launches(self.unit, entry["body"]):
            state = state.after_launch(self.current_roots(), Launch(0, "a recursive call", ""))
        elif self._bans == 0 and self.program.tree_ends(self.unit, entry["body"]):
            state = state.suspected(self.current_roots(), Launch(0, "a recursive call", ""))

        return state

    def _run_lambda_once(self, key: str, entry: dict, arguments: list | None, state: State) -> tuple[State | None, State | None]:
        given = self._given

        if arguments is None and self.unit.wary & {key, entry["pattern"]}:
            self._given = ACCEPTED

        for index, (name, kind) in enumerate(entry["params"]):
            state = self.enter_parameter(name, kind, arguments[index] if arguments is not None and index < len(arguments) else None, state)

        self._given = given
        saved_returns, saved_loops, saved_base, site = self._inline_returns, self._loops, self._guard_base, self._site
        self._inline_returns, self._loops, self._guard_base = [], [], len(self._guards)
        self._inline_stack.append(key)
        self._lambda_found.append(None)
        end = self.statement(entry["body"], state)
        self._site = site
        self._closure_found[key, site] = self._lambda_found.pop()
        yes, no = end, end

        for left, right in self._inline_returns:
            yes, no = join(yes, left), join(no, right)

        self._inline_stack.pop()
        self._inline_returns, self._loops, self._guard_base = saved_returns, saved_loops, saved_base
        return yes, no

    def enter_parameter(self, name: str, kind: str, argument, state: State) -> State:
        """Name the value a lambda parameter stands for; an unknown one starts as a fresh entity."""

        if name in self._again:
            # The parameter also stands for what the lambda passes to itself
            launch = self._again[name] or (self.doubt(argument, state) if argument is not None else self._given)
            self._tracked.add(name)
            return self.suspect(name, launch, self.emptied(name, state))
        if argument is not None:
            return self.named(name, argument, state)

        self._tracked.update(self.entities_of([name]))
        state = self.suspect(name, self._given, self.emptied(name, state))
        return self.fill_record(name, None, state) if self._kind_of_variable(name) == "" else state

    def run_argument_lambdas(self, node: tuple, state: State, launch: Launch | None) -> State | None:
        """Lambdas handed to a call run inside it, and what they throw leaves the call, unless that ends it."""

        if node[2] in FUNCTION_OBJECTS or node[2] in SCOPE_GUARDS:
            return state

        keys = [key for key in self.lambdas_inside(node) if not self.unit.lambdas[key]["deferred"]]

        if not keys:
            return state

        saved, self._site = (self._given, self._site), id(node)

        if node[2] == SAFE_CALL and self.program.is_of_library(node):
            result = join(*self.attempt(lambda: self.follow_callbacks(node, keys, state, launch), node, state, Protected(len(self._guards), None, ("",), SAFE_CALL), node[6]))
        else:
            result = self.follow_callbacks(node, keys, state, launch)

        self._given, self._site = saved
        return result

    def follow_callbacks(self, node: tuple, keys: list[str], state: State, launch: Launch | None) -> State | None:
        """What the lambdas in a call leave behind when nothing stops them."""

        if self.runs_once(node):
            # What only its line tells of a call may belong to another one there
            named = {*self.argument_keys(node[5][0])}
            keys = [key for key in keys if named & {key, self.unit.lambdas[key]["pattern"]}] or keys
            self.give_elements(node, state)
            entry = state if launch is None else join(state, state.after_launch(self.current_roots(), launch))
            ends = [join(*self.run_lambda(key, None, entry)) for key in keys]
            return reduce(join, ends, None if self.is_surely_callable(node[5][0]) else state)

        result: State | None = state

        # Nothing tells how often and in what order they run, and whether that is after scripts which the callee starts
        for _pass in range(LOOP_PASSES):
            known = result

            for key in keys:
                self.give_elements(node, result)
                entry = result if launch is None or result is None else join(result, result.after_launch(self.current_roots(), launch))
                result = join(result, join(*self.run_lambda(key, None, entry)))

            if _pass and result == known:
                return result

        raise AnalysisLimit(f"A callback did not settle in {self.function['path']}:{node[6]}")

    def runs_once(self, node: tuple) -> bool:
        """Whether a call runs one callback exactly once, whichever of the lambdas in the call that is."""

        if node[2] not in ONCE or not node[5] or not self.program.is_of_library(node):
            return False

        return self.is_callable(node[5][0]) and not any(self.argument_keys(item) or self.kind_of(item) == "function" for item in node[5][1:])

    def is_callable(self, value) -> bool:
        """Whether a value is a lambda or a function object itself, and no object that has such ones inside."""

        value = unwrap(value)

        if isinstance(value, tuple) and value[:1] == ("cond",):
            return all(map(self.is_callable, value[2:]))

        return isinstance(value, tuple) and (value[0] == "lambda" or (value[0] in ("var", "member", "call") and self.kind_of(value) == "function"))

    def is_surely_callable(self, value) -> bool:
        """Whether a function object cannot be empty, because it is a lambda, or was made of one and has never changed."""

        value = unwrap(value)
        return value[0] == "lambda" or (value[0] == "var" and bool(self.unit.closures.get(value[1])) and value[1] not in self.unit.changed | self.unit.moved)

    def give_elements(self, node: tuple, state: State | None) -> None:
        """An algorithm gives a lambda what it goes through; engine code gives it what the callee has checked."""

        is_library = self.program.callees.get(node[1], {}).get("owner") != "audited"
        self._given = self.doubt([item for item in (node[4], *node[5]) if not self.argument_keys(item)], state) if is_library and state is not None else None

    def lambdas_inside(self, node: tuple) -> list[str]:
        """Lambdas that a call runs, wherever it gets them from; without the bodies of all callees the ones in its arguments."""

        if self.unit.runs is not None:
            return self.unit.runs.get((self.function["usr"], node[1], node[6]), [])

        return [key for argument in node[5] for key in self.argument_keys(argument)]

    # Statements

    def statement(self, node, state: State | None) -> State | None:
        if node is None or state is None:
            return state

        bans = self._bans
        state = getattr(self, "_statement_" + node[0])(node, state)

        # A ban lasts as long as the block, or the lone statement, that it is declared in
        if node[0] not in ("decls", "ban", "case"):
            self._bans = bans

        return state

    def _statement_seq(self, node: tuple, state: State | None) -> State | None:
        self.open_block(state)

        for item in node[1]:
            if item is None:
                continue
            if item[0] == "case" and self._switches:
                state = join(state, self._switches[-1])
            if state is None and item[0] != "case":
                continue

            state = self.statement(item, state)

        state = self.close_block(len(self._guards) - 1, state)
        self._guards.pop()
        return state

    def open_block(self, _state: State | None) -> None:
        self._guards.append([])

    def close_block(self, index: int, state: State | None, *, failed: bool = False) -> State | None:
        """What is left once a scope has ended; a guard for the other outcome is read as well, because any call may fail, but has changed nothing."""

        saved, self._leaving, bans = self._leaving, len(self._guards), self._bans
        self._failed = None if self._guards[index] else self._failed

        for guard in reversed(self._guards[index]):
            state = self.back_to(guard.place, state) if state is not None else None
            self._bans = guard.bans
            after = join(*self.run_lambda(guard.key, [], state))
            state = after if guard.kind != (ONLY_WITHOUT_FAILURE if failed else ONLY_AFTER_FAILURE) else state

        self._leaving, self._bans = saved, bans
        self._failed = None if self._guards[index] else self._failed
        return state

    def here(self, _state: State) -> object:
        """What is open now, for a guard that is made here."""

    def back_to(self, _place: object, state: State) -> State:
        """What has been opened after a guard ends before the guard runs."""

        return state

    def leave(self, state: State | None, depth: int) -> State | None:
        """What is left after a jump out of all scopes but the *depth* outer ones."""

        for index in reversed(range(max(depth, self._guard_base), len(self._guards))):
            state = self.close_block(index, state)

        return state

    def fail(self, state: State | None, thrown: tuple[str, ...] | None = None) -> State | None:
        """An exception may start here: the scopes around end, and whoever catches it goes on with what is left, which is the answer when nobody does.

        Without the types of what the function itself throws it is one of a callee, which may be anything.
        """

        if state is None or (thrown is None and state is self._failed):
            return None
        if not self._protected and not any(self._guards):
            return state

        left = self._unwound(state, thrown)
        self._failed = state if thrown is None else None
        return left

    def _unwound(self, state: State | None, thrown: tuple[str, ...] | None) -> State | None:
        for index in reversed(range(self._leaving, len(self._guards))):
            state = self.close_block(index, state, failed=True)

            for block in reversed(self._protected):
                if block.depth == index:
                    block.state = join(block.state, state)

                    if block.catches(thrown):
                        return None

        return state if not self._leaving else None

    def thrown(self, _line: int, _state: State | None) -> None:
        """Called with what is left when something that the function itself throws leaves it."""

    def attempt(self, follow: Callable[[], State | None], tree, _state: State, block: Protected, line: int) -> tuple[State | None, State | None]:
        """What is left after code that an exception may stop halfway, and what whoever catches that goes on with."""

        self._protected.append(block)
        self._failed = None
        end = follow()
        self._protected.pop()
        self._failed = None
        left = block.state

        # The exception may come from any launch inside the block
        if left is not None and self.program.tree_launches(self.unit, tree):
            left = join(left, left.after_launch(self.current_roots(), Launch(line, block.name, "")))
        elif left is not None and self.program.tree_ends(self.unit, tree):
            left = join(left, left.suspected(self.current_roots(), Launch(line, block.name, "")))

        return end, self.interrupted(tree, left, block.name, line)

    def interrupted(self, _tree, state: State | None, _name: str, _line: int) -> State | None:
        """What whoever catches an exception may rely on when the code around has stopped halfway."""

        return state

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
            state = self.visit(unwrap(source[5][0]), state)

            if state is not None:
                self.guard(self.argument_keys(source[5][0]), source[2], state)

            return state
        if name in self.unit.ends and self._guards:
            self.guard(self.unit.ends[name], "", state)
        if isinstance(source, tuple) and source[0] == "lambda":
            return self.visit(source, state)
        if kind == "" and isinstance(value, tuple) and value[0] in ("and", "or", "not", "call"):
            return self._declare_fact(name, value, state)

        state = self.visit(value, state)
        return self.named(name, value, state) if state is not None else None

    def guard(self, keys: list[str], kind: str, state: State) -> None:
        self._guards[-1].extend(Guard(key, kind, self._bans, self.here(state)) for key in keys)
        self._failed = None

    def _declare_fact(self, name: str, value: tuple, state: State) -> State | None:
        """A bool that remembers a check: ``if (name)`` later proves what the condition proved."""

        yes, no = self.condition(value, state)
        known = join(yes, no)
        return self.remember(name, self.bind(name, value, known), yes, no) if known is not None else None

    def remember(self, name: str, known: State, yes: State | None, no: State | None) -> State:
        proofs = tuple(frozenset(root for root in known.unchecked if side is not None and root not in side.unchecked) for side in (yes, no))
        return replace(known, facts={**known.facts, name: proofs}) if any(proofs) and name not in self.unit.addressed else known

    def _statement_if(self, node: tuple, state: State) -> State | None:
        yes, no = self.condition(node[1], state)

        # FO_STRONG_ASSERT ends the process on the failing side, and no script may be able to lead there
        if no is not None and is_failed_assert(node[2]):
            for root in sorted(set(state.unchecked) - set(no.unchecked)):
                if not state.unchecked[root].is_quiet:
                    self.use(state, root, node[4], "FO_STRONG_ASSERT")

        return join(self.statement(node[2], yes), self.statement(node[3], no) if node[3] is not None else no)

    def _statement_ret(self, node: tuple, state: State) -> State | None:
        value, line = node[1], node[2]
        sides = self.condition(value, state)
        end = join(*sides)
        launch = self.doubt(value, end) if end is not None else None

        if self._inline_returns is not None:
            yes, no, late = self.leave_with(value, launch, sides, line, self._guard_base)
            self._lambda_found[-1] = self._lambda_found[-1] or late
            self._inline_returns.append((yes, no))
            return None

        root, is_given = self.root(value), self.gives_entities(value)

        # Whoever calls the function knows as well as it does that nothing is known about what it has found, or accepts destroyed
        if is_unknown(launch):
            self.found = True
        elif root is not None and self.is_entity(root):
            self.use(state, root, line, "return to the caller")
        elif root is not None and self.unit.kinds.get(root) == "list":
            self.use(state, root + "[]", line, "return to the caller")
        elif launch is not None and is_given and not self.silent:
            self.uses.append(Use("the result", launch, line, "return to the caller"))

        yes, no, late = self.leave_with(value, launch, sides, line, 0)

        if late is not None and launch is None and is_given and not self.silent:
            self.uses.append(Use("the result", late, line, "return to the caller"))

        self.on_true, self.on_false = join(self.on_true, yes), join(self.on_false, no)
        return None

    def leave_with(self, value, launch: Launch | None, sides: tuple, line: int, depth: int) -> tuple[State | None, State | None, Launch | None]:
        """Leave all scopes but the *depth* outer ones with a value, which whatever ends there may still harm."""

        self.returned(value, join(*sides), line)
        self._tracked.add(RESULT)
        known = [self.with_result(value, launch, side) if side is not None else None for side in (sides if sides[0] is not sides[1] else sides[:1])]
        left = [self.leave(side, depth) for side in known]
        self._tracked.discard(RESULT)
        end = join(left[0], left[-1])
        late = end.unchecked.get(RESULT) if end is not None else None
        self.finished(value, end)
        yes, no = (side.forgotten(RESULT) if side is not None else None for side in (left[0], left[-1]))
        return yes, no, late

    def with_result(self, _value, launch: Launch | None, state: State) -> State:
        state = state.forgotten(RESULT)
        return state.with_unchecked(RESULT, launch) if launch is not None else state

    def returned(self, _value, _state: State | None, _line: int) -> None:
        """Called with the value and the state of every return, inlined lambdas included."""

    def finished(self, _value, _state: State | None) -> None:
        """The same when all scopes have ended."""

    def _statement_range(self, node: tuple, state: State) -> State | None:
        _kind, names, kind, source, body, line = node
        state = self.visit(source, state)

        if state is None:
            return None

        state = self.enter_loop(node, state)
        root = self.root(source[1][0]) if source[1] else None
        origin = root if root is not None and self.unit.kinds.get(root) == "list" else f"range@{line}"
        element = root if root is not None and root.endswith("[]") else origin
        elements = element if element.endswith("[]") else element + "[]"
        entities = [name for name in names if kind == "entity" or self.unit.kinds.get(name) == "entity"]
        self._elements.update(dict.fromkeys(entities, elements))

        if origin.startswith("range@"):
            self._tracked.add(origin)
            self._ranges[origin] = self.lineage_of(entities[0]) if len(entities) == 1 else ()
            state = self.enter_range(origin, names, source, self.suspect(origin, self.doubt(source, state), state.forgotten(origin).forgotten(elements)))

        # What an earlier run of this loop has ended is over for all passes of this one
        earlier = state.unchecked.get(elements)
        state = state.with_unchecked(elements, earlier._replace(loop="")) if earlier is not None and earlier.loop in names else state
        out: State | None = state
        over: Launch | None = None

        for _pass in range(LOOP_PASSES):
            current = before = out
            left: State | None = None  # After a break no other pass follows

            for name in names:
                self._aliases.pop(name, None)

                if name in entities:
                    self._tracked.add(name)

                if current is not None:
                    current = self.enter_element(name, element, source, current)

            end, breaks = self._loop_body(body, current)
            out = join(out, end)

            for item in breaks:
                left = join(left, item)

            # Every pass has an element of its own, so what one has ended matters to the list only after the loop
            for item in (end, *breaks):
                over = over or next((item.unchecked[name] for name in names if name in item.unchecked and item.unchecked[name].is_end), None) if item is not None else over

            if out == before:
                out = join(out, left)
                out = out if over is None or out is None else self.end(out, elements, over)
                return self.keep_owned(entities, source, [end, *breaks], out) if out is not None else None

        raise AnalysisLimit(f"A loop did not settle in {self.function['path']}:{line}")

    def keep_owned(self, names: list[str], source, passes: list, state: State) -> State:
        """What every pass has begun to destroy is being destroyed as a whole list; a break leaves the rest of it as it was."""

        sides, is_broken = [side for side in passes if side is not None], len(passes) > 1

        for name in names if sides else ():
            place = self.place_of(name, source, state)
            is_owned = all(name in side.owned for side in sides) and (not is_broken or place in state.owned)
            state = replace(state, owned=state.owned - {name, place} | ({place} if is_owned else set()))

        return state

    def contents_of(self, value) -> tuple[str | None, str]:
        """The entity whose contents a call gives, and a name for them that every such call has in common."""

        value = unwrap(value, PASS_THROUGH | LIST_COPY | FUNCTION_OBJECTS)
        is_content = isinstance(value, tuple) and bool(value) and value[0] == "call" and not value[5] and self.program.provides_cover(value[1])
        holder = self.single(value[4]) if is_content else None
        return holder, f"{holder}.{value[2]}[]" if holder is not None else ""

    def place_of(self, name: str, source, state: State) -> str:
        """What the elements of a loop are called in the other loops over them.

        A list has a name, and so has what an entity holds while this function destroys it, because then nothing is added to it.
        All others have the name of the variable, which no other loop knows.
        """

        given = next(iter(source[1]), None)
        root, (holder, contents) = self.root(given), self.contents_of(given)
        return contents if holder in state.owned else f"{root if self.unit.kinds.get(root) == 'list' else name}[]"

    def enter_loop(self, _node: tuple, state: State) -> State:
        """Called once for each loop, when it knows what it will go through."""

        return state

    def enter_range(self, origin: str, _names: list, _source, state: State) -> State:
        """A loop over a value without a name goes through what the value was before the first pass."""

        return state

    def enter_element(self, name: str, element: str, source, state: State) -> State:
        is_owned = name in self._elements and self.place_of(name, source, state) in state.owned
        state = self.emptied(name, state)
        self._tracked.update(self.entities_of([name]))

        if self._kind_of_variable(name) not in ("entity", "list"):
            return self.fill_record(name, None, self.suspect(name, state.unchecked.get(element), state))

        state = self.suspect(name, self.doubt_of_element(name, element, state), state)
        return state.with_owned(name) if is_owned else state

    def doubt_of_element(self, name: str, element: str, state: State) -> Launch | None:
        """What is suspected about the next element of a loop; the ones that the loop itself has ended were others."""

        launches = (state.unchecked.get(element + "[]"), state.unchecked.get(element))
        return next((launch for launch in launches if launch is not None and launch.loop != name), None)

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

        entered: State | None = None

        for _pass in range(LOOP_PASSES):
            before, entered = entered, join(entered, current)
            current = entered

            if _pass and entered == before:
                break

            # An endless loop is left only through break, return or an exception
            current, leaving = self.condition(test, current) if test is not None else (current, None)
            out = join(out, leaving)
            end, breaks = self._loop_body(body, current)

            for item in breaks:
                out = join(out, item)
            for item in step:
                end = self.statement(item, end)

            current = end
        else:
            raise AnalysisLimit(f"A loop did not settle in {self.function['path']}:{node[5]}")

        return join(out, self.condition(test, current)[1]) if test is not None else out

    def _statement_do(self, node: tuple, state: State) -> State | None:
        _kind, body, test, line = node
        out: State | None = None
        current: State | None = state

        entered: State | None = None

        for _pass in range(LOOP_PASSES):
            before, entered = entered, join(entered, current)

            if _pass and entered == before:
                break

            end, breaks = self._loop_body(body, entered)
            current, leaving = self.condition(test[1], end) if test is not None and test[0] == "expr" else (end, end)
            out = join(out, leaving)

            for item in breaks:
                out = join(out, item)
        else:
            raise AnalysisLimit(f"A loop did not settle in {self.function['path']}:{line}")

        return out

    def _statement_break(self, _node: tuple, state: State) -> None:
        if self._loops:
            breaks, _continues, depth = self._loops[-1]
            breaks.append(self.leave(state, depth))

    def _statement_continue(self, _node: tuple, state: State) -> None:
        target = next((item for item in reversed(self._loops) if item[1] is not None), None)

        if target is not None:
            target[1].append(self.leave(state, target[2]))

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
        _kind, body, handlers, line, caught = node
        end, entry = self.attempt(lambda: self.statement(body, state), body, state, Protected(len(self._guards), None, caught), line)

        # Whoever writes a handler for a block that throws nothing gets it read as well
        for handler in handlers:
            end = join(end, self.statement(handler, entry if entry is not None else state))

        return end
