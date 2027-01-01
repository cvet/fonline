"""Tests for the self-check of the entity-lifetime audit: what the proofs would not miss is reported, and nothing else."""

from __future__ import annotations

import sys
from pathlib import Path

import pytest

from test_native_source_audit_entity_destruction import HEADER
from test_native_source_audit_entity_lifetime import run_audit, tooling, write_tree  # noqa: F401
from test_native_source_audit_entity_locks import CONTAINERS, FIND, with_counted_registry



LOCK, QUESTION = "UnnoticedLockRemoval", "UnnoticedCheckRemoval"
ASK = "if (cr->IsDestroying()) {{ return{}; }} "
TAKE = f"{FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); "
REFUSE = f"static void Refuse(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr) {{ if (cr->IsDestroying()) {{ throw 1; }} }}\n"
SOUND = "static nptr<Critter> Sound(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr) { if (cr->IsDestroying()) { return nptr<Critter> {}; } return cr; }\n"
BOTH = "if (cr->IsDestroying() || other->IsDestroying()) { return; } "
LIVING = "static nptr<Critter> Living(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr) { if (cr->IsDestroyed()) { return nptr<Critter> {}; } return cr; }\n"
KEEP = "// FO_LTA_KEEP: the job ends sooner"


def self_check(root: Path, code: str, **others: str) -> list[tuple[str, str]]:
    """The rules and the codes of what nobody would miss in a file that has no findings of its own, next to other files."""

    files = {f"Server/{name}.cpp": f'#include "ServerEntity.h"\n{text}\n' for name, text in others.items()}
    write_tree(root, {"Essentials/Containers.h": CONTAINERS, "Server/ServerEntity.h": with_counted_registry(HEADER), "Server/Code.cpp": f'#include "ServerEntity.h"\n{code}\n', **files})
    exit_code, rows = run_audit(root)
    assert (exit_code, rows) == (0, [])

    exit_code, rows = run_audit(root, "--self-check", report_name="report-self-check.tsv")
    assert exit_code == bool(rows)
    return [(row["rule"], row["code"]) for row in rows]


# Name of the case, functions of its file, and what nobody would miss there
CASES = [
    # Questions behind scripts
    ("question", f"static void Job(ptr<Critter> cr) {{ Scripts(); {ASK.format('')}cr->Move(); }}", None),
    ("question_nobody_needs", f"static int Job(ptr<Critter> cr) {{ Scripts(); {ASK.format(' 0')}return cr->GetId(); }}", QUESTION),
    ("question_before_scripts", f"static int Job(ptr<Critter> cr) {{ {ASK.format(' 0')}return cr->GetId(); }}", None),
    ("question_in_a_loop", f"static void Job(ptr<Critter> cr) {{ for (int i {{}}; i < 3; i++) {{ {ASK.format('')}cr->Move(); Scripts(); }} }}", None),
    ("question_in_a_loop_nobody_needs", f"static void Job(ptr<Critter> cr) {{ for (int i {{}}; i < 3; i++) {{ {ASK.format('')}Scripts(); }} }}", QUESTION),
    ("question_in_a_lambda", f"static void Job(ptr<Critter> cr) {{ auto body {{[cr]() {{ Scripts(); {ASK.format('')}cr->Move(); }}}}; body(); }}", None),
    ("question_in_a_lambda_nobody_needs", f"static void Job(ptr<Critter> cr) {{ auto body {{[cr]() {{ Scripts(); {ASK.format(' 0')}return cr->GetId(); }}}}; body(); }}", QUESTION),
    ("question_for_the_caller", f"static nptr<Critter> Find(ptr<Critter> cr) {{ EnsureEntitySynced(cr.get()); Scripts(); {ASK.format(' nptr<Critter> {}')}return cr; }}\n"
     "FO_SCRIPT_API void Job(ptr<Critter> self) { nptr<Critter> cr {Find(self)}; if (cr) { cr->Mount(); } }", None),
    # The question of a helper is there for whoever calls it
    ("question_in_a_helper", f"{REFUSE}static void Job(ptr<Critter> cr) {{ Scripts(); Refuse(cr); cr->Move(); }}", None),
    ("question_in_a_helper_nobody_needs", f"{REFUSE}static int Job(ptr<Critter> cr) {{ Scripts(); Refuse(cr); return cr->GetId(); }}", QUESTION),
    ("question_in_a_helper_nobody_calls", REFUSE, QUESTION),
    ("question_in_a_helper_of_a_helper", f"{REFUSE}static void Check(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr) {{ Refuse(cr); }}\nstatic void Job(ptr<Critter> cr) {{ Scripts(); Check(cr); cr->Move(); }}", None),
    ("question_behind_a_result", f"{LIVING}static void Job(ptr<Critter> cr) {{ Scripts(); nptr<Critter> living {{Living(cr)}}; if (living) {{ living->Move(); }} }}", None),
    ("question_behind_a_result_nobody_needs", f"{LIVING}static int Job(ptr<Critter> cr) {{ Scripts(); nptr<Critter> living {{Living(cr)}}; return living ? living->GetId() : 0; }}", QUESTION),
    # Whoever needs an entity that is not ending gets it from a helper as well
    ("question_behind_a_result_that_may_be_ending", f"{SOUND}FO_SCRIPT_API void Job(ptr<Critter> self) {{ EnsureEntitySynced(self.get()); Scripts(); nptr<Critter> cr {{Sound(self)}}; if (cr) {{ cr->Mount(); }} }}", None),
    ("question_behind_a_result_that_may_be_ending_nobody_needs", f"{SOUND}static int Job(ptr<Critter> cr) {{ Scripts(); nptr<Critter> sound {{Sound(cr)}}; return sound ? sound->GetId() : 0; }}", QUESTION),
    # Each entity in a condition is asked for its own reason
    ("question_about_two", f"static void Job(ptr<Critter> cr, ptr<Critter> other) {{ Scripts(); {BOTH}cr->Move(); other->Move(); }}", None),
    ("question_about_two_nobody_needs_one", f"static void Job(ptr<Critter> cr, ptr<Critter> other) {{ Scripts(); {BOTH}cr->Move(); }}", QUESTION),
    ("question_asked_twice", "static void Job(ptr<Critter> cr) { Scripts(); if (cr->IsDestroyed() || cr->IsDestroying()) { return; } cr->Move(); }", None),
    ("question_beside_something_else", "static void Job(ptr<Critter> cr) { Scripts(); if (cr->GetId() == 1 || cr->IsDestroying()) { return; } cr->Move(); }", None),
    ("question_in_two_lambdas", "static void Job(ptr<Critter> cr, ptr<Critter> other) { auto first {[cr]() { Scripts(); if (cr->IsDestroying()) { return; } cr->Move(); }}; "
     "auto second {[other]() { Scripts(); if (other->IsDestroying()) { return; } }}; first(); second(); }", QUESTION),
    # A question for a living entity turns no ended one away
    ("question_for_a_living_one", "static int Job(ptr<Critter> cr) { Scripts(); if (!cr->IsDestroying() && cr->GetId() == 1) { return 0; } return cr->GetId(); }", None),
    ("question_denied_twice", "static int Job(ptr<Critter> cr) { Scripts(); if (!(!cr->IsDestroying() && cr->GetId() != 1)) { return 0; } return cr->GetId(); }", QUESTION),
    # Locks and checks of locks
    ("lock", f"void Job(ptr<Server> server) {{ {TAKE}{ASK.format('')}cr->Move(); }}", None),
    ("lock_nobody_needs", f"int Job(ptr<Server> server) {{ nptr<Critter> cr {{server->FindCritter(1)}}; ScopedSyncContext locks {{}}; locks.Sync(cr.get()); return cr ? cr->GetId() : 0; }}", LOCK),
    ("lock_in_a_lambda_nobody_needs", f"void Job(ptr<Server> server) {{ auto body {{[server]() {{ {TAKE}}}}}; body(); }}", LOCK),
    ("check_for_the_caller", f"static void Check(FO_LTA_ACCEPTS_DESTROYED nptr<Critter> cr) {{ ValidateEntityAccess(cr.get()); }}\nvoid Job(ptr<Server> server) {{ {FIND} Check(cr.get()); {ASK.format('')}cr->Move(); }}", None),
    ("check_whether_it_lives", "static void Check(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr) { ValidateEntityAccess(cr.get()); }\nstatic void Job(ptr<Critter> cr) { Scripts(); Check(cr); cr->Move(); }", None),
    # A wait only makes the answers of a function worse
    ("lock_before_an_answer", "static nptr<Critter> Living(ptr<Critter> cr, nptr<Critter> other) { { ScopedSyncContext locks {}; locks.Sync(other); } if (cr->IsDestroyed()) { return nptr<Critter> {}; } return cr; }", LOCK),
    # Another configuration may have the callers of a function
    ("check_in_a_function_nobody_calls", "static void Job(ptr<Critter> cr) { ValidateEntityAccess(cr.get()); cr->Move(); }", None),
    ("check_in_a_function_nobody_calls_nobody_needs", "static int Job(ptr<Critter> cr) { ValidateEntityAccess(cr.get()); return cr->GetId(); }", LOCK),
    ("check_for_a_script", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Critter> Job(ptr<Server> self) { nptr<Critter> cr {self->FindCritter(1)}; if (!cr) { return nptr<Critter> {}; } ValidateEntityAccess(cr.get()); return cr; }", None),
    ("lock_of_a_script_method", "FO_SCRIPT_API void Job(ptr<Server> self, FO_LTA_ACCEPTS_DESTROYED nptr<Critter> cr) { ScopedSyncContext locks {}; locks.Sync(cr); }", LOCK),
    ("lock_that_a_script_asks_for", "FO_SCRIPT_API __attribute__((annotate(\"fo::locks_for_scripts\"))) void Job(ptr<Server> self, FO_LTA_ACCEPTS_DESTROYED nptr<Critter> cr) { ScopedSyncContext locks {}; locks.Sync(cr); }", None),
]


@pytest.mark.parametrize("name, code, expected", CASES, ids=[case[0] for case in CASES])
def test_what_nobody_would_miss(tooling, tmp_path, name: str, code: str, expected: str | None) -> None:  # noqa: F811
    assert [rule for rule, _code in self_check(tmp_path, code)] == ([expected] if expected else [])


def test_code_of_a_finding(tooling, tmp_path) -> None:  # noqa: F811
    ask = ASK.format("").strip()
    twice = f"static void Job(ptr<Critter> cr)\n{{\n    Scripts();\n    {ask}\n    Scripts();\n    {ask}\n    Scripts();\n    {ask}\n    cr->Move();\n}}"
    assert self_check(tmp_path, twice) == [(QUESTION, f"Job: {ask}"), (QUESTION, f"Job #2: {ask}")]


def test_reason_at_its_place(tooling, tmp_path) -> None:  # noqa: F811
    ask = ASK.format("").strip()

    def job(*before: str, after: str = "") -> list[tuple[str, str]]:
        lines = [item for reason in before for item in ("Scripts();", reason, ask)]
        return self_check(tmp_path, "\n".join(["static void Job(ptr<Critter> cr) {", *lines, "Scripts();", after, ask, "cr->Move(); }"]))

    assert job("", "") == [(QUESTION, f"Job: {ask}"), (QUESTION, f"Job #2: {ask}")]
    # A reason is written for one of them
    assert job(KEEP, "") == [(QUESTION, f"Job #2: {ask}")]
    assert job(KEEP, f"{KEEP}\n// and nobody waits for it") == []
    # Nobody needs a reason for what the proofs need
    assert job(KEEP, KEEP, after=KEEP) == [("UnusedLifetimeSuppression", KEEP)]
    assert job("// FO_LTA_KEEP: so", KEEP) == [("InvalidLifetimeSuppression", "// FO_LTA_KEEP: so"), (QUESTION, f"Job: {ask}")]


def test_one_reason_for_statements_in_a_row(tooling, tmp_path) -> None:  # noqa: F811
    locks = "{reason}\nValidateEntityAccess(cr.get());{gap}\nValidateEntityAccess(other.get());"
    code = "static int Job(ptr<Critter> cr, ptr<Critter> other)\n{{\n{locks}\nreturn cr->GetId() + other->GetId();\n}}"
    assert [rule for rule, _code in self_check(tmp_path, code.format(locks=locks.format(reason="", gap="")))] == [LOCK, LOCK]
    assert self_check(tmp_path, code.format(locks=locks.format(reason=KEEP, gap=""))) == []
    assert [rule for rule, _code in self_check(tmp_path, code.format(locks=locks.format(reason=KEEP, gap="\n")))] == [LOCK]


def test_message_names_the_entity(tooling, tmp_path) -> None:  # noqa: F811
    code = f"static void Job(ptr<Critter> cr, ptr<Critter> other) {{\n    Scripts();\n    {BOTH.strip()}\n    cr->Move();\n}}"
    assert self_check(tmp_path, code) == [(QUESTION, f"Job #2: {BOTH.strip()}")]
    assert [row["message"] for row in run_audit(tmp_path, "--self-check", report_name="report-self-check.tsv")[1]] == [
        "Job: nothing behind this question about other needs its answer; remove it, or say before it why it stays: // FO_LTA_KEEP: <reason>",
    ]


def test_instances_of_a_template_share_a_statement(tooling, tmp_path) -> None:  # noqa: F811
    header = "template<typename T> int Look(ptr<T> entity) { Scripts(); if (entity->IsDestroying()) { return 0; } return entity->GetSize(); }\n"
    kinds = "class Box : public ServerEntity { public: int GetSize() const { return _size; } int _size {}; };\nclass Bag : public ServerEntity { public: int GetSize() const { return 5; } };\n"
    assert self_check(tmp_path, f"{kinds}{header}int Job(ptr<Bag> bag) {{ return Look(bag); }}") == [(QUESTION, "Look: " + header[header.index("template"):].strip())]
    assert self_check(tmp_path, f"{kinds}{header}int Job(ptr<Bag> bag) {{ return Look(bag); }}\nint Work(ptr<Box> box) {{ return Look(box); }}") == []


def test_run_over_some_files_does_not_know_all_callers(tooling, tmp_path) -> None:  # noqa: F811
    found = self_check(tmp_path, f"{REFUSE}void Job(ptr<Server> server, ptr<Critter> cr) {{ Scripts(); Refuse(cr); {TAKE.replace('cr', 'other')}}}", Other="")
    assert [rule for rule, _code in found] == [QUESTION, LOCK]
    assert run_audit(tmp_path, "--self-check", "--unit-pattern", "Code", report_name="report-self-check.tsv") == (0, [])
    assert run_audit(tmp_path, "--self-check", report_name="report-self-check.tsv")[0] == 1

    # It does not take a reason for one that is out of date either
    path = tmp_path / "Engine/Source/Server/Code.cpp"
    path.write_text(path.read_text(encoding="utf-8").replace("static void Refuse", f"{KEEP}\nstatic void Refuse").replace("void Job", f"{KEEP}\nvoid Job"), encoding="utf-8")
    assert run_audit(tmp_path, "--self-check", report_name="report-self-check.tsv") == (0, [])
    assert run_audit(tmp_path, "--self-check", "--unit-pattern", "Code", report_name="report-self-check.tsv") == (0, [])


def test_functions_of_one_name_in_two_files(tooling, tmp_path) -> None:  # noqa: F811
    code = "static int Job(ptr<Critter> cr) { Scripts(); if (cr->IsDestroying()) { return 0; } return cr->GetId(); }"
    assert self_check(tmp_path, code, Other=code) == [(QUESTION, f"Job: {code}")] * 2


def test_functions_that_people_answer_for_are_left_alone(tooling, tmp_path) -> None:  # noqa: F811
    code = f"void Job(ptr<Server> server) {{ {TAKE}}}\nvoid Work(ptr<Server> server) {{ {TAKE}}}"
    assert [text.split(":")[0] for _rule, text in self_check(tmp_path, code)] == ["Job", "Work"]
    path = tmp_path / "Engine/Source/Server/Code.cpp"

    # Its print is wrong here, which is a finding of its own
    path.write_text(path.read_text(encoding="utf-8").replace("void Job", 'FO_LTA_TRUSTED(WorldLockIsComplete, "") void Job'), encoding="utf-8")
    assert [row["code"].split(":")[0] for row in run_audit(tmp_path, "--self-check", report_name="report-self-check.tsv")[1]] == ["Work"]

    path.write_text(path.read_text(encoding="utf-8").replace("void Work", 'class FO_LTA_TRUSTED(WorldLockIsComplete, "") Desk { };\nvoid Work'), encoding="utf-8")
    assert run_audit(tmp_path, "--self-check", report_name="report-self-check.tsv")[1] == []


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-q"]))
