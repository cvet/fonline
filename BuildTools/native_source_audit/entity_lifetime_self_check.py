"""A check of the audit itself: would the proofs miss the code that they rely on?

Every statement that takes or checks the lock of an entity is removed, one at a time, and so is every question that turns away
an entity that scripts or a wait may have ended; a condition about several entities loses the questions about one of them at a
time.  The proofs have to fail without it, in the function itself or in somebody who calls it.  A statement that nobody misses
guards nothing that they know of: either it is not needed, or they have become blind there.  A comment before such a statement
says why it stays; one comment is enough for several of them in a row, and one that no statement needs is a finding.

Questions to an entity that has had no chance to end are left alone, because most of them belong to the contract with
scripts: an export refuses an entity that is being destroyed and says so.  Code with the mark ``FO_LTA_TRUSTED`` is left alone
as well, because the proofs take it at its word and people read every change of it.
"""

from __future__ import annotations

from collections import defaultdict
from typing import Callable, Iterable, Iterator, NamedTuple

from native_source_audit.common import Finding, normalize_code
from native_source_audit.entity_lifetime import INVALID_SUPPRESSION, MINIMUM_REASON, UNUSED_SUPPRESSION, Analysis, function_flows, read_notes
from native_source_audit.entity_lifetime_cover import result_findings
from native_source_audit.entity_lifetime_destruction import DestructionProof
from native_source_audit.entity_lifetime_flow import ALIVE_CHECKS, Flow, Program, is_failed_assert, unwrap
from native_source_audit.entity_lifetime_locks import CAPTURE_FRESH, CHECKS, RETAIN, RETAIN_OWN, SETTLE_STEPS, SYNC_CLASSES, TAKE_GAME, TAKE_MORE, TAKE_ONLY, TAKE_WORLD
from native_source_audit.entity_lifetime_trust import is_trusted


KEEP_MARKER = "FO_LTA_KEEP:"
UNNOTICED_LOCK = "UnnoticedLockRemoval"
UNNOTICED_QUESTION = "UnnoticedCheckRemoval"
ADVICE = {
    UNNOTICED_LOCK: "the proofs hold without this lock or check; remove it, or say before it why it stays: // {marker} <reason>",
    UNNOTICED_QUESTION: "nothing behind this question about {} needs its answer; remove it, or say before it why it stays: // {marker} <reason>",
}
LOCKS = CHECKS | RETAIN | {CAPTURE_FRESH, RETAIN_OWN, TAKE_WORLD} | TAKE_GAME.keys()
NOTHING = ("seq", [])


class Place(NamedTuple):
    """Where a statement is written; the instances of a template share it."""

    rule: str
    path: str
    line: int
    function: str
    body: int  # Where its lambda starts, if it is in one
    order: int  # On the line
    entity: str  # That a question is about


class Statement(NamedTuple):
    """What the self-check removes."""

    rule: str
    holder: dict  # The function or the lambda whose body has it
    path: tuple  # The way to it there
    line: int
    rest: tuple = NOTHING  # What stays in its place
    questions: tuple[tuple, ...] = ()  # The calls that ask whether one entity has ended


def self_check(analysis: Analysis, read_lines: Callable[[str], list[str]]) -> tuple[int, list[Finding]]:
    """The number of statements that were removed, and a finding for each one that nobody would miss."""

    noticed: dict[Place, bool] = defaultdict(bool)

    for function in analysis.program.functions.values():
        statements = [] if is_trusted(analysis.program, function) else list(statements_of(analysis.program, function))

        # A run over some files knows too little about locks
        if analysis.partial or function["usr"] not in analysis.program.locks.needs:
            statements = [item for item in statements if item.rule != UNNOTICED_LOCK]
        if not statements:
            continue

        proofs = Proofs(analysis, function)
        order: dict[tuple[int, str, int], int] = defaultdict(int)

        for item in statements:
            body, entity = item.holder.get("range", (0, 0))[0], _called(item.questions[0][4]) if item.questions else ""
            place = Place(item.rule, function["path"], item.line, function["name"], body, order[id(item.holder), item.rule, item.line], entity)
            order[id(item.holder), item.rule, item.line] += 1

            if not item.questions or proofs.are_in_doubt(item.questions):
                noticed[place] = noticed[place] or proofs.miss(item)

    findings = _findings(noticed, read_lines)
    paths = {item["path"] for item in analysis.program.functions.values()}
    return len(noticed), without_kept(findings, sorted(paths), read_lines, knows_all=not analysis.partial)


def without_kept(findings: list[Finding], paths: Iterable[str], read_lines: Callable[[str], list[str]], *, knows_all: bool) -> list[Finding]:
    """What is left to report once the comments have said why some statements stay; a run over some files cannot tell that a comment is needless."""

    result = list(findings)

    for path in paths:
        unnoticed, lines = {item.line for item in findings if item.path == path}, read_lines(path)

        for note in read_notes(lines, KEEP_MARKER):
            kept, line, code = set(), note.covers, normalize_code(lines[note.line - 1])

            # One reason is enough for statements in a row
            while line in unnoticed:
                kept.add(line)
                line += 1

            if len(note.reason) < MINIMUM_REASON:
                result.append(Finding(path, note.line, "error", INVALID_SUPPRESSION, f"{KEEP_MARKER} needs a reason of at least {MINIMUM_REASON} characters", code))
            elif kept:
                result = [item for item in result if item.path != path or item.line not in kept]
            elif knows_all:
                result.append(Finding(path, note.line, "error", UNUSED_SUPPRESSION, f"{KEEP_MARKER} stands before nothing that the proofs could do without; remove the comment", code))

    return result


def _findings(noticed: dict[Place, bool], read_lines: Callable[[str], list[str]]) -> list[Finding]:
    """The code of a finding names the function, the repetition of the line in it and the line."""

    findings = []
    seen: dict[tuple[str, str, str, str], int] = defaultdict(int)

    for place in sorted(noticed):
        lines = read_lines(place.path)
        text = normalize_code(lines[place.line - 1]) if 0 < place.line <= len(lines) else ""
        repeated = place.rule, place.path, place.function, text
        seen[repeated] += 1

        if not noticed[place]:
            ordinal = f" #{seen[repeated]}" if seen[repeated] > 1 else ""
            findings.append(Finding(place.path, place.line, "error", place.rule, f"{place.function}: {ADVICE[place.rule].format(place.entity, marker=KEEP_MARKER)}", f"{place.function}{ordinal}: {text}"))

    return findings


# Statements

def statements_of(program: Program, function: dict) -> Iterator[Statement]:
    """What the self-check may remove from a function and its lambdas; a generic lambda is read in its instances."""

    unit = program.units[function["unit"]]

    # The check itself is what the others rely on, and a lock that a script asks for serves the script
    is_needed = function["name"].rsplit("::", 1)[-1] in CHECKS or function["locks_for_scripts"]

    for holder in [function, *(unit.lambdas[key] for key, owner in unit.owners.items() if owner is function and not unit.lambdas[key]["instances"])]:
        for path, node in _nodes(holder["body"], ()):
            if node[0] == "if" and node[3] is None and _leaves(node[2]):
                entities: dict[str, list[tuple]] = defaultdict(list)

                for question in _questions(node[1]):
                    entities[_called(question[4])].append(question)
                for questions in entities.values():
                    yield Statement(UNNOTICED_QUESTION, holder, path, node[4], _unasked(node, questions), tuple(questions))
            elif node[0] == "expr" and _is_lock(node[1]) and not is_needed:
                yield Statement(UNNOTICED_LOCK, holder, path, node[1][6])


def _nodes(node, path: tuple) -> Iterator[tuple[tuple, tuple]]:
    """Every node with the way to it."""

    if isinstance(node, tuple) and node and isinstance(node[0], str):
        yield path, node

    if isinstance(node, (tuple, list)):
        for index, item in enumerate(node):
            if isinstance(item, (tuple, list)):
                yield from _nodes(item, (*path, index))


def _questions(node, *, is_denied: bool = False) -> Iterator[tuple]:
    """The calls in a condition that ask whether an entity has ended; those behind a "not" ask for a living one."""

    if isinstance(node, tuple) and node and node[0] == "not":
        yield from _questions(node[1], is_denied=not is_denied)
    elif isinstance(node, tuple) and node and node[0] == "call" and node[2] in ALIVE_CHECKS:
        yield from () if is_denied else (node,)
    elif isinstance(node, (tuple, list)):
        for item in node:
            yield from _questions(item, is_denied=is_denied)


def _called(node) -> str:
    """How a condition names an entity."""

    node = unwrap(node)

    if not isinstance(node, tuple) or not node:
        return ""
    if node[0] in ("member", "call"):
        return f"{_called(node[2 if node[0] == 'member' else 4])}.{node[1 if node[0] == 'member' else 2]}"

    return node[1].split("@")[0] if node[0] == "var" else node[0]


def _unasked(node: tuple, questions: list[tuple]) -> tuple:
    """What is left of a branch that no longer asks about one of its entities."""

    condition = _answered(node[1], questions)

    if condition is True:
        return node[2]

    is_left = condition is not False and not any(item is question for _path, item in _nodes(condition, ()) for question in questions)
    return (node[0], condition, *node[2:]) if is_left else NOTHING


def _answered(node, questions: list[tuple]):
    """A condition whose questions are answered with "it lives", or its value when nothing else is left of it."""

    if any(node is question for question in questions):
        return False
    if not isinstance(node, tuple) or not node or node[0] not in ("not", "and", "or"):
        return node

    parts = [_answered(item, questions) for item in node[1:]]

    if node[0] == "not":
        return not parts[0] if isinstance(parts[0], bool) else ("not", *parts)

    # One side may settle the answer; otherwise it is up to what is left
    settles = node[0] == "or"
    left = [item for item in parts if not isinstance(item, bool)]
    return settles if any(item is settles for item in parts) else (node[0], *left) if len(left) == 2 else left[0] if left else not settles


def _is_lock(node) -> bool:
    """Whether a call checks a lock or takes one."""

    return isinstance(node, tuple) and node[0] == "call" and (node[2] in LOCKS or (node[2] in TAKE_ONLY | TAKE_MORE and node[3] in SYNC_CLASSES))


def _leaves(node) -> bool:
    """Whether a branch ends in a way back; an assertion that ends the process is none."""

    if is_failed_assert(node):
        return False

    while isinstance(node, tuple) and node[0] == "seq" and node[1]:
        node = node[1][-1]

    return isinstance(node, tuple) and (node[0] in ("ret", "continue", "break") or (node[0] == "expr" and isinstance(node[1], tuple) and node[1][0] == "throw"))


# Proofs

class Proofs:
    """What the proofs say about one function, and what they say when something is gone from it."""

    def __init__(self, analysis: Analysis, function: dict) -> None:
        self.analysis = analysis
        self.program = analysis.program
        self.function = function
        flows = function_flows(self.program, function)
        self._settled = {node for flow in flows for node in flow.asked_in_doubt}
        self._uses = _unchecked(flows)
        self._doubts: set[tuple] | None = None

    def are_in_doubt(self, questions: Iterable[tuple]) -> bool:
        """Whether an entity that one of the questions is about may have ended by then."""

        return any(id(node) in self._settled for node in questions)

    def miss(self, statement: Statement) -> bool:
        """Whether some proof fails once a statement is gone."""

        holder, destruction = statement.holder, self.analysis.destruction

        if destruction is not None and self._doubts is None:
            self._doubts = destruction.doubts(self.function)

        saved = holder["body"]
        holder["body"] = _with(saved, statement.path, statement.rest)

        try:
            if not _unchecked(function_flows(self.program, self.function)) <= self._uses:
                return True
            if destruction is not None and (destruction.doubts(self.function) - self._doubts or self._has_open_data()):
                return True

            # Whoever goes by an answer that the function no longer gives may use an ended entity then, or give something to an ending one
            return self._misleads_callers(self.program, lambda usr: _unchecked(function_flows(self.program, self.program.functions[usr]))) or (
                destruction is not None and self._misleads_callers(destruction, lambda usr: destruction.doubts(self.program.functions[usr]))
            )
        finally:
            holder["body"] = saved

    def _misleads_callers(self, proof: Program | DestructionProof, unproved: Callable[[str], set[tuple]]) -> bool:
        """Whether somebody who has another answer from the function now leaves something unproved."""

        saved = proof.save()

        try:
            callers = proof.misled_after(self.function["usr"])

            # A run over some files does not know all of them
            if self.analysis.partial and proof.save() != saved:
                return True

            found = {usr: unproved(usr) for usr in callers}
        finally:
            proof.restore(saved)

        return any(items and not items <= unproved(usr) for usr, items in found.items())

    def _has_open_data(self) -> bool:
        """Whether a lock is missing here or in whoever calls the function."""

        locks = self.program.locks

        if self.function["usr"] not in locks.needs:
            return False

        kept, promises = locks.save(), len(result_findings(self.program))

        try:
            return locks.fails_after(self.function["usr"], SETTLE_STEPS) or len(result_findings(self.program)) > promises
        finally:
            locks.restore(kept)


def _unchecked(flows: list[Flow]) -> set[tuple[str, int]]:
    return {(use.root, use.launch.line) for flow in flows for use in flow.uses}


def _with(node, path: tuple, rest: tuple):
    """A body in which something else stands at one place."""

    if not path:
        return rest

    copy = list(node)
    copy[path[0]] = _with(node[path[0]], path[1:], rest)
    return tuple(copy) if isinstance(node, tuple) else copy
