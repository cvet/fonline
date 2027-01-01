"""Findings of the lock proof."""

from __future__ import annotations

from collections import defaultdict
from typing import Iterable

from native_source_audit.common import Finding
from native_source_audit.entity_lifetime_flow import THIS, Program, walk
from native_source_audit.entity_lifetime_locks import FIRST, GAME_SLOT, GIVEN, HOLDER, KEEP, OWN, SHARED, LockProof, after, shown, split


UNPROVEN_LOCK = "UnprovenEntityLock"
REDUNDANT_CHECK = "RedundantEntityAccessCheck"
CHECK_HINT = "check it with ValidateEntityAccess right before the use"


def lock_findings(program: Program) -> list[Finding]:
    """Every use of entity data without a proved lock, and every run-time check of what is proved anyway."""

    proof = program.locks
    sensitive = proof.sensitive_names()
    findings = []
    redundant: dict[str, dict[int, Finding]] = {}

    for usr in proof.needs:
        function = program.functions[usr]
        reasons: dict[tuple[int, str, str], set[str]] = defaultdict(set)
        origins: dict[tuple[int, str, str], str] = {}
        is_open = function["export"] or usr in program.taken or bool(program.bases.get(usr))

        if function["world_locked"] and is_open:
            message = f"{function['name']}: it relies on a lock of the whole world, which a script, a pointer to it or a call of what it overrides does not bring"
            findings.append(Finding(function["path"], function["line"], "error", UNPROVEN_LOCK, message))
        if function["mutexes"] and (function["export"] or usr in program.taken or proof.is_foreign(usr) or usr in proof.called_unread or "~" in function["name"]):
            message = f"{function['name']}: it relies on {_names_of(function['mutexes'])}, which a script, a library, whoever holds a pointer to it or the end of an object does not take before the call; take a guard of it here"
            findings.append(Finding(function["path"], function["line"], "error", UNPROVEN_LOCK, message))
        if function["asserted"] and not any(node[0] == "throw" for node in walk(program.trees_of(function))):
            message = f"{function['name']}: it says that {_names_of(function['asserted'])} is held after it, but it checks nothing and never throws; check there that no other thread can have the data"
            findings.append(Finding(function["path"], function["line"], "error", UNPROVEN_LOCK, message))
        if usr in proof.replaces and usr in program.taken:
            cause, line = proof.replaces[usr]
            message = f"{function['name']}: {cause} gives away the locks of whoever calls it through a pointer"
            findings.append(Finding(function["path"], line, "error", UNPROVEN_LOCK, message))

        for gap in proof.gaps[usr]:
            place = gap.line, gap.entity, gap.what
            reasons[place].add(gap.reason)
            origins[place] = origins.get(place) or _describe_origin(proof, gap.via)

        for (line, entity, what), found in reasons.items():
            message = f"{function['name']}: {entity} is used by {what}, but it {'; or it '.join(sorted(found))}{origins[line, entity, what]}"
            findings.append(Finding(function["path"], line, "error", UNPROVEN_LOCK, message))

        for slot, need in proof.unmet(usr).items():
            caller = (
                "a script" if function["export"] else "whoever holds a pointer to this function" if usr in program.taken
                else "a library" if proof.is_foreign(usr) else "the implementation of the locks" if usr in proof.called_unread else ""
            )
            message = f"{function['name']}: {_describe_unmet(function, slot, need, caller)}{_describe_origin(proof, need.via)}"
            findings.append(Finding(function["path"], need.line, "error", UNPROVEN_LOCK, message))

        for line, name, gets_entity in proof.open_calls[usr]:
            if gets_entity or name in sensitive:
                unknown = f"what {name} does with an entity, so the lock of the entity" if gets_entity else f"whose {name} this is, so its lock"
                message = f"{function['name']}: only an instance of the template knows {unknown} cannot be proved; name the type of the value"
                findings.append(Finding(function["path"], line, "error", UNPROVEN_LOCK, message))

        useless = {}

        for line, entity in proof.checks[usr].items():
            message = f"{function['name']}: the lock of {entity} is proved here without this check; remove the check"
            useless[line] = Finding(function["path"], line, "error", REDUNDANT_CHECK, message)

        # A check of a template stays while one of its instances needs it
        known = redundant.setdefault(function["pattern"] or usr, useless)
        redundant[function["pattern"] or usr] = {line: finding for line, finding in known.items() if line in useless}

    return [*findings, *(finding for found in redundant.values() for finding in found.values())]


def _names_of(mutexes: Iterable[tuple[str, bool]]) -> str:
    return " and ".join(sorted({shown(way) for way, _is_shared in mutexes}))


def _describe_origin(proof: LockProof, via: tuple) -> str:
    """The place that uses the data itself, and the calls that lead to it from the one that the message names."""

    way = proof.way(via)

    if not way:
        return ""

    function, need = way[-1]
    through = " -> ".join(step["name"] for step, _need in way[1:-1])
    return f"; the use is {need.what} in {function['name']} at {function['path'].rsplit('/', 1)[-1]}:{need.line}{f', reached through {through}' if through else ''}"


def _describe_unmet(function: dict, slot: tuple, need, caller: str) -> str:
    if slot == GAME_SLOT and not caller:
        return f"no analyzed code calls it and could hold the Game lock, which {need.what} needs; take it with LockForPropertyAccess"
    if slot == GAME_SLOT:
        return f"{caller} may call it without the Game lock, which {need.what} needs; take it with LockForPropertyAccess"

    base, above = split(slot[1])
    entity = "the receiver" if slot[0] == THIS else function["params"][slot[0]][0].split("@")[0]
    entity = "the holder of " * (len(above) // len(HOLDER)) + entity + base

    if not need.level & ~(SHARED | GIVEN):
        return f"{caller} may call it with {entity} that nobody else knows yet, and {need.what} lets others find it; lock it before that"
    if need.level & FIRST:
        return f"{caller} may call it when {entity} is there already, but {need.what} names the first one, which stays for life; ask before that"
    if need.level & KEEP:
        return f"{need.what} uses {entity} after {after(need.cause)}, and nothing holds its lock until then; keep it with EnsureEntitySynced or check it again"
    if need.level & OWN:
        return f"{caller} may cover {entity} only through its holder, which {need.what} replaces; take a lock of its own with EnsureEntitySynced after the check"

    return f"{caller} may call it without the lock of {entity}, which {need.what} needs; {CHECK_HINT}"
