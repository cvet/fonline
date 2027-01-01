"""Cover contracts of script exports, compared with what the lock proof has found.

``FO_LTA_REQUIRES_COVER`` on a parameter makes the managed analyzer demand a locked entity at every script call, and
``FO_LTA_PROVIDES_COVER`` on a function lets a script use the result without locking it.  A wrong mark therefore shows up
only on a running server, as an access without cover.  A parameter needs the mark when a check of its lock at run time can
be reached with it: the bodies are read once more as if these checks asked the caller instead of answering themselves.  A
promise is kept when whatever the function returns is covered at its end by locks that its caller has.  The lock proof
knows this for every function with a body, and one without a body is a finding of its own as soon as somebody calls it.

What an export returns has to stay in memory until the script has a handle of its own as well.  A counted handle does that,
and so does the lock of what holds the entity; a counted reference that goes along with a plain pointer is taken over by the
scripting backend only when the export has the tag ``PassOwnership``.  Every backend counts by itself what a list has in it,
so the tag of such an export only misleads its reader.
"""

from __future__ import annotations

from typing import Iterator

from native_source_audit.common import Finding
from native_source_audit.entity_lifetime_flow import THIS, Program, returned_values, walk
from native_source_audit.entity_lifetime_locks import CHECKS, GAME_SLOT, GIVEN, HOLDER, NOW, SAFE, Cover, LockFlow, LockProof, Need, State, add_need, is_followed_path
from native_source_audit.entity_lifetime_memory import UNHELD_ENTITY


MISSING_COVER_MARK = "MissingRequiresCoverMark"
REDUNDANT_COVER_MARK = "RedundantRequiresCoverMark"
UNPROVEN_COVER_RESULT = "UnprovenProvidesCoverMark"
REDUNDANT_TAG = "RedundantOwnershipTag"
REQUIRES_COVER = "FO_LTA_REQUIRES_COVER"
PROVIDES_COVER = "FO_LTA_PROVIDES_COVER"


def cover_findings(program: Program, partial: bool) -> list[Finding]:
    return [*_parameter_findings(program, partial), *result_findings(program), *_reference_findings(program)]


# Parameters

class AskingFlow(LockFlow):
    """A pass over one body in which a check at run time asks for the lock like any use of the data."""

    def check_access(self, node: tuple, state: State) -> State:
        self.demand(node[5][0] if node[5] else node[4], state, NOW, node[6], node[2])
        return super().check_access(node, state)


def asked_locks(proof: LockProof) -> dict[str, dict[tuple, Need]]:
    """What every function needs of its caller when nothing is checked at run time, by the parameter or a part of it."""

    program = proof.program
    known, proof.needs = proof.needs, {usr: dict(needs) for usr, needs in proof.needs.items()}
    pending = [usr for usr in known if any(node[0] == "call" and node[2] in CHECKS for node in walk(program.trees_of(program.functions[usr])))]

    while pending:
        usr = pending.pop()
        needs = dict(proof.needs[usr])

        for slot, need in AskingFlow(proof, program.functions[usr]).run().needs.items():
            add_need(needs, slot, need)

        if needs != proof.needs[usr]:
            proof.needs[usr] = needs
            pending.extend(proof.callers(usr))

    asked, proof.needs = proof.needs, known
    return asked


def _parameter_findings(program: Program, partial: bool) -> list[Finding]:
    asked = asked_locks(program.locks)
    findings = []

    for usr, function in program.functions.items():
        if not function["export"] or usr not in asked:
            continue

        # The receiver of an export is covered by its default contract
        needs = {slot[0]: need for slot, need in asked[usr].items() if slot != GAME_SLOT and slot[0] not in (THIS, 0) and need.level & ~GIVEN}
        results = program.locks.results.get(usr, {}).get("", ())
        given = {item.name[0] for item in results if item.kind in ("entry", "through") and (program.provides_cover(usr) or item.name[1].startswith(HOLDER))}

        for index, (name, _kind) in enumerate(function["params"]):
            short = name.split("@")[0]

            if index in needs and index not in function["covers"]:
                message = f"{function['name']} reads {short} under its lock ({needs[index].what} at line {needs[index].line}), so the parameter needs {REQUIRES_COVER}"
                findings.append(Finding(function["path"], function["line"], "error", MISSING_COVER_MARK, message, f"{function['name']}: {short}"))
            elif index in function["covers"] and index not in needs and index not in given and not partial:
                message = f"{function['name']} never needs the lock of {short}; remove {REQUIRES_COVER}"
                findings.append(Finding(function["path"], function["line"], "error", REDUNDANT_COVER_MARK, message, f"{function['name']}: {short}"))

    return findings


# Results

def result_findings(program: Program) -> list[Finding]:
    """Functions with the mark of a covered result whose code does not keep that."""

    findings = []

    for usr, results in program.locks.results.items():
        function = program.functions[usr]

        if not program.provides_cover(usr):
            continue

        for doubt in sorted({_doubt(function, item) for item in results.get("", ())} - {""}):
            message = f"{function['name']} promises a covered result, but {doubt}; return what a covered entity holds, or remove {PROVIDES_COVER}"
            findings.append(Finding(function["path"], function["line"], "error", UNPROVEN_COVER_RESULT, message, f"{function['name']}: {doubt}"))

    return findings


def _doubt(function: dict, item: Cover) -> str:
    """Why a cover of a result does not keep the promise, or an empty string."""

    if item.kind == "new" and function["export"]:
        return "it may be a new entity whose lock nobody has taken"
    if item.kind == "covered" or item.kind in SAFE:
        return ""
    if item.kind == "lost":
        return f"it may have lost its cover ({item.name}{f' at line {item.line}' if item.line else ''})"
    if item.kind not in ("entry", "through"):
        return f"nothing proves its cover ({item.name or 'the Game lock is free by then'})"

    base, part = item.name
    owner = "the receiver" if base == THIS else function["params"][base][0].split("@")[0]

    if item.line:
        return f"{owner} may have lost it by then ({item.cause} at line {item.line})"
    if part:
        return f"it is covered by the holder of {owner} and not by {owner}" if part.startswith("^") else f"nobody covers {owner}{part}"

    return "" if _is_covered(function, base) else f"{owner} has no {REQUIRES_COVER}"


def _is_covered(function: dict, base: str | int) -> bool:
    """Whether the caller of a function has the lock of one of its parameters by contract."""

    return base == THIS or base in function["covers"] or (base == 0 and function["export"])


def _reference_findings(program: Program) -> Iterator[Finding]:
    """Exports whose plain result may lead to an entity that is gone before the script has a handle of its own, or keep it for ever."""

    for usr, function in program.functions.items():
        if not function["export"] or not is_followed_path(function["path"]):
            continue

        for name in function["lends_outputs"]:
            message = f"{function['name']} hands entities to the script through {name}, and nothing keeps them in memory until the script has them; return them in counted handles"
            yield Finding(function["path"], function["line"], "error", UNHELD_ENTITY, message, f"{function['name']}: {name}")

        if function["idle_tag"]:
            message = f"{function['name']} has the tag PassOwnership, but a script takes over only the reference of a single pointer and counts by itself what a list has in it; remove the tag"
            yield Finding(function["path"], function["line"], "error", REDUNDANT_TAG, message, function["name"])

        returned = [(line, _is_given(program, value)) for value, line in returned_values(function) if not program.is_nothing(value)]
        wrong = min((line for line, is_given in returned if is_given != function["gives_reference"]), default=0)

        if wrong and function["gives_reference"]:
            doubt = f"the script takes over a reference that nobody has counted at line {wrong}; return release_ownership() of a counted handle there"
        elif wrong:
            doubt = f"nobody takes over the reference that it gives away at line {wrong}; give the export the tag PassOwnership"
        elif function["gives_reference"] or not function["lends_result"]:
            continue
        else:
            doubt = min({_loss(function, item) for item in program.locks.results.get(usr, {}).get("", ())} - {""}, default="")
            cure = "release_ownership() of a counted handle with the tag PassOwnership" if function["lends_result"] == "one" else "counted handles"
            given = _given_away(program, function) if doubt and function["lends_result"] == "one" else 0
            reason = f"nobody takes over the reference that leaves its handle at line {given}" if given else f"nothing keeps the entity in memory until the script has it: {doubt}"
            doubt = f"{reason}; return {cure}" if doubt else ""

        if doubt:
            yield Finding(function["path"], function["line"], "error", UNHELD_ENTITY, f"{function['name']} returns a plain pointer, but {doubt}", function["name"])


def _is_given(program: Program, value) -> bool:
    """Whether a value is a plain pointer with a counted reference that no handle has any more."""

    return isinstance(value, tuple) and value[:1] == ("call",) and (value[2] == "release_ownership" or program.gives_reference(value[1]))


def _given_away(program: Program, function: dict) -> int:
    """The first line where such a pointer comes to be the result of a function by a variable, or by another function; 0 if none does."""

    results = [value for value, _line in returned_values(function)]
    sources = list(results)

    for node in walk(program.trees_of(function)):
        if node[0] == "decl" and ("var", node[1]) in results:
            sources.append(node[3])
        elif (node[0] == "assign" and node[1] in results) or (node[0] == "call" and node[2] == "operator=" and node[4] in results):
            sources.append(node[2] if node[0] == "assign" else node[5])

    calls = [node for node in walk(sources) if node[0] == "call"]
    behind = {id(call): [value for usr in program.locks.bodies(call[1]) for value, _line in returned_values(program.functions[usr])] for call in calls if call[1]}
    return min((call[6] for call in calls if any(_is_given(program, value) for value in (call, *behind.get(id(call), ())))), default=0)


def _loss(function: dict, item: Cover) -> str:
    """Why an entity with a certain cover may leave the memory together with the function, or an empty string."""

    if item.kind == "new":
        return "it may be a new one that only this function holds"

    base, part = item.name if item.kind in ("entry", "through") else ("", "")

    # The script has a handle of whatever it has given
    if item.kind == "entry" and part in ("", "[]"):
        return ""
    # What holds a covered entity stays as well, because nobody else can move that
    if part.startswith(HOLDER) and not item.line:
        return "" if _is_covered(function, base) else f"{function['params'][base][0].split('@')[0]}, whose holder it may be, has no {REQUIRES_COVER}"

    return _doubt(function, item)
