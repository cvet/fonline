"""Cover contracts of script exports, proved from the bodies behind them.

``FO_LTA_REQUIRES_COVER`` on a parameter makes the managed analyzer demand a locked entity at every script call, and
``FO_LTA_PROVIDES_COVER`` on a function lets a script use the result without locking it.  A missing mark therefore shows up
only on a running server, as an access without cover.  Here a parameter needs the mark when the body reaches the access
check with it, and a promised result must come from storage of the receiver or from another function with the promise.
"""

from __future__ import annotations

import re
from collections import defaultdict
from dataclasses import dataclass, field
from typing import Iterator, NamedTuple

from native_source_audit.common import Finding
from native_source_audit.entity_lifetime_flow import ELEMENT_ACCESS, FORWARDING_FACTORIES, FUNCTION_OBJECTS, PASS_THROUGH, THIS, Program, unwrap, walk


MISSING_COVER_MARK = "MissingRequiresCoverMark"
REDUNDANT_COVER_MARK = "RedundantRequiresCoverMark"
UNPROVEN_COVER_RESULT = "UnprovenProvidesCoverMark"
REQUIRES_COVER = "FO_LTA_REQUIRES_COVER"
PROVIDES_COVER = "FO_LTA_PROVIDES_COVER"

# `Entity::ValidateAccess()` rejects an entity that the current context does not cover; every access check ends there
ACCESS_CHECK = "ValidateAccess"
ACCESS_CHECK_OWNERS = {"Entity", "ServerEntity"}
# Static items never move and are readable without a lock
FREE_TYPES = re.compile(r"\bStaticItem\b")
ENTITY_KINDS = ("entity", "list")
SAME_ENTITY = PASS_THROUGH | ELEMENT_ACCESS | FUNCTION_OBJECTS
CONTAINER_WRITES = {"emplace_back", "push_back", "insert", "emplace"}
FACTORIES = FORWARDING_FACTORIES | {"MakeRefCounted", "MakeUnique", "MakeShared"}
MAX_HELPER_DEPTH = 4


class Reason(NamedTuple):
    line: int
    name: str


def cover_findings(program: Program, partial: bool) -> list[Finding]:
    needs = CoverNeeds(program)
    results = CoveredResults(program)
    return [*_parameter_findings(program, needs, partial), *_result_findings(program, results)]


# Parameters

class CoverNeeds:
    """For every function the parameters, and ``this``, whose cover its body relies on."""

    def __init__(self, program: Program) -> None:
        self.program = program
        self.needs: dict[str, dict[str, Reason]] = {usr: {} for usr in program.functions}
        self._facts = {usr: self._collect(function) for usr, function in program.functions.items()}
        changed = True

        while changed:
            changed = False

            for usr in program.functions:
                changed |= self._grow(usr)

    def _collect(self, function: dict) -> list[tuple[str, str, int | None, Reason]]:
        """Uses of the known entities as (root, callee, argument index or None for the receiver, reason)."""

        unit = self.program.units[function["unit"]]
        known = {name for name, _kind in function["params"]} | {THIS}
        aliases = _aliases(function, known)
        facts = []

        for call in self.program.immediate_calls(unit, function["body"], banned_too=True):
            if not call[1]:
                continue

            reason = Reason(call[6], call[2])
            receiver = _root(call[4]) if call[4] is not None else None
            places = [(None, receiver), *((index, _root(argument)) for index, argument in enumerate(call[5]))]

            for index, name in places:
                name = aliases.get(name, name)

                if name in known:
                    facts.append((name, self.program.resolve(call[1]), index, reason))

        return facts

    def _grow(self, usr: str) -> bool:
        needs = self.needs[usr]
        before = len(needs)

        for name, callee, index, reason in self._facts[usr]:
            if name not in needs and self._requires(callee, index):
                needs[name] = reason

        return len(needs) != before

    def _requires(self, callee: str, index: int | None) -> bool:
        entry = self.program.callees.get(callee, {})

        if index is None:
            return (entry.get("name") == ACCESS_CHECK and entry.get("parent") in ACCESS_CHECK_OWNERS) or THIS in self.needs.get(callee, {})

        parameters = self.program.functions[callee]["params"] if callee in self.program.functions else []
        return index < len(parameters) and parameters[index][0] in self.needs[callee]


def _root(node) -> str | None:
    """The variable an entity expression names; the properties of an object lead to the object itself."""

    node = unwrap(node, SAME_ENTITY)

    while isinstance(node, tuple) and node[0] == "call" and node[2] == "GetEntity" and node[3] == "Properties":
        node = unwrap(node[4], SAME_ENTITY)

        if isinstance(node, tuple) and node[0] == "member" and node[2] == ("var", THIS):
            return THIS

    return node[1] if isinstance(node, tuple) and node[0] == "var" else None


def _aliases(function: dict, known: set[str]) -> dict[str, str]:
    """Locals that stand for a parameter: a copy of the handle or an element of the list."""

    aliases: dict[str, str] = {}

    for node in walk(function["body"]):
        if node[0] == "range":
            source = next((item[1] for item in walk(node[3]) if item[0] == "var" and item[1] in known), None)
            aliases.update((name, source) for name in node[1] if source is not None)
        elif node[0] == "decl" and node[2] in ENTITY_KINDS and _root(node[3]) in known:
            aliases[node[1]] = _root(node[3])

    return aliases


def _parameter_findings(program: Program, needs: CoverNeeds, partial: bool) -> list[Finding]:
    findings = []

    for usr, function in program.functions.items():
        if not function["export"]:
            continue

        # The receiver of an export is covered by its default contract, and the engine itself needs no lock
        for index, (name, kind) in enumerate(function["params"][1:], start=1):
            if kind not in ENTITY_KINDS or FREE_TYPES.search(function["types"][index]):
                continue

            short = name.split("@")[0]
            reason = needs.needs[usr].get(name)
            marked = index in function["covers"]

            if reason is not None and not marked:
                message = f"{function['name']} reads {short} under its lock ({reason.name} at line {reason.line}), so the parameter needs {REQUIRES_COVER}"
                findings.append(Finding(function["path"], function["line"], "error", MISSING_COVER_MARK, message, f"{function['name']}: {short}"))
            elif reason is None and marked and not partial:
                message = f"{function['name']} never needs the lock of {short}; remove {REQUIRES_COVER}"
                findings.append(Finding(function["path"], function["line"], "error", REDUNDANT_COVER_MARK, message, f"{function['name']}: {short}"))

    return findings


# Results

@dataclass
class Scope:
    """A function whose returned values are followed; a helper of the same file takes its arguments from the caller."""

    function: dict
    values: dict[str, list] = field(default_factory=dict)
    arguments: dict[str, tuple[Scope, object]] | None = None
    depth: int = 0


class CoveredResults:
    def __init__(self, program: Program) -> None:
        self.program = program

    def unproven(self, function: dict) -> list[str]:
        """Sources of the returned entities that nothing promises to be covered."""

        scope = self._scope(function)
        return sorted(set(self._returned(scope, function["body"], set())))

    def _scope(self, function: dict, arguments: dict | None = None, depth: int = 0) -> Scope:
        values: dict[str, list] = defaultdict(list)
        unit = self.program.units[function["unit"]]
        trees = [function["body"], *(unit.lambdas[key]["body"] for key, owner in unit.owners.items() if owner is function)]

        for node in (item for tree in trees for item in walk(tree)):
            if node[0] == "decl":
                values[node[1]].append(node[3])
            elif node[0] == "range":
                for name in node[1]:
                    values[name].append(node[3])
            elif node[0] == "assign" and isinstance(node[1], tuple) and node[1][0] == "var":
                values[node[1][1]].append(node[2])
            elif node[0] == "call" and node[2] in CONTAINER_WRITES | {"operator="} and node[4] is not None:
                target = unwrap(node[4], SAME_ENTITY)

                if isinstance(target, tuple) and target[0] == "var":
                    values[target[1]].extend(node[5])

        return Scope(function, dict(values), arguments, depth)

    def _returned(self, scope: Scope, body, seen: set[tuple]) -> Iterator[str]:
        for node in walk(body):
            if node[0] == "ret" and node[1] is not None:
                yield from self._follow(scope, node[1], seen)

    def _follow(self, scope: Scope, node, seen: set[tuple]) -> Iterator[str]:
        node = unwrap(node, SAME_ENTITY)

        if isinstance(node, list):
            for item in node:
                yield from self._follow(scope, item, seen)
        elif not isinstance(node, tuple) or not node:
            return
        elif node[0] == "var":
            yield from self._follow_variable(scope, node[1], seen)
        elif node[0] == "member":
            # A field of the object itself is the storage that the promise describes
            if node[2] != ("var", THIS):
                yield from self._follow(scope, node[2], seen)
        elif node[0] == "cond":
            yield from self._follow(scope, node[2], seen)
            yield from self._follow(scope, node[3], seen)
        elif node[0] == "other":
            yield from self._follow(scope, node[1], seen)
        elif node[0] == "record":
            for _name, value in node[1]:
                yield from self._follow(scope, value, seen)
        elif node[0] == "call":
            yield from self._follow_call(scope, node, seen)

    def _follow_variable(self, scope: Scope, name: str, seen: set[tuple]) -> Iterator[str]:
        function = scope.function
        key = (function["usr"], scope.depth, name)

        if name == THIS or key in seen:
            return

        seen.add(key)

        if name in scope.values:
            yield from self._follow(scope, scope.values[name], seen)
            return

        index = next((index for index, (parameter, _kind) in enumerate(function["params"]) if parameter == name), None)

        if index is not None:
            if function["params"][index][1] not in ENTITY_KINDS or index in function["covers"] or (index == 0 and function["export"]):
                return
        elif self.program.units[function["unit"]].kinds.get(name) not in ENTITY_KINDS:
            return
        if scope.arguments is not None and name in scope.arguments:
            outer, value = scope.arguments[name]
            yield from self._follow(outer, value, seen)
            return

        yield f"{'parameter' if index is not None else 'variable'} {name.split('@')[0]}"

    def _follow_call(self, scope: Scope, call: tuple, seen: set[tuple]) -> Iterator[str]:
        usr, name, parent, receiver, arguments, kind = call[1], call[2], call[3], call[4], call[5], call[7]

        if name in FACTORIES:
            return
        if name == "operator()":
            unit = self.program.units[scope.function["unit"]]
            target = unwrap(receiver)
            keys = [target[1]] if isinstance(target, tuple) and target[0] == "lambda" else self.program.called_closures(unit, call)

            for key in keys:
                yield from self._returned(scope, unit.lambdas[key]["body"], seen)

            if keys:
                return
        if self.program.provides_cover(usr):
            yield from self._follow(scope, receiver, seen)

            for index in self.program.parameter_marks(usr, "covers"):
                yield from self._follow(scope, arguments[index] if index < len(arguments) else None, seen)

            return

        helper = self.program.functions.get(self.program.resolve(usr))

        if helper is not None and not self.program.header_declarations(helper["usr"]) and scope.depth < MAX_HELPER_DEPTH:
            values = {parameter: (scope, argument) for (parameter, _kind), argument in zip(helper["params"], arguments)}
            yield from self._returned(self._scope(helper, values, scope.depth + 1), helper["body"], seen)
            return

        # A container or a view hands out what it was built from; an accessor of the server must promise by itself
        if kind in ENTITY_KINDS and self.program.callees.get(usr, {}).get("owner") == "audited" and not self.program.callees[usr]["template"]:
            yield f"the result of {f'{parent}::{name}' if parent else name}"
            return

        yield from self._follow(scope, receiver, seen)
        yield from self._follow(scope, list(arguments), seen)


def _result_findings(program: Program, results: CoveredResults) -> list[Finding]:
    findings = []

    for usr, function in program.functions.items():
        if not program.provides_cover(usr):
            continue

        for source in results.unproven(function):
            message = f"{function['name']} promises a covered result, but {source} promises nothing; mark it {PROVIDES_COVER} if that is true"
            findings.append(Finding(function["path"], function["line"], "error", UNPROVEN_COVER_RESULT, message, f"{function['name']}: {source}"))

    return findings
