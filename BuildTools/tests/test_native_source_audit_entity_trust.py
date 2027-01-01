"""Tests for the entity-lifetime audit: references counted by hand, functions that the proofs rely on, and the baseline that keeps the reviewed ones."""

from __future__ import annotations

import re
import sys
from pathlib import Path

import pytest

from test_native_source_audit_entity_lifetime import run_audit, tooling, write_tree  # noqa: F401
from test_native_source_audit_entity_locks import CONTAINERS, LOCKS_HEADER, find_by_case, with_counted_registry
from native_source_audit import entity_lifetime_trust  # The modules above put the package on the path
from native_source_audit.entity_lifetime_trust import PROMISES, Promise


ENGINE = Path(__file__).resolve().parents[2]

# An entity counts its references itself, and handles run these methods wherever they begin and end
ACCESS = "    void ValidateAccess() const;\n"
HEADER = with_counted_registry(LOCKS_HEADER)
assert HEADER.count(ACCESS) == 1
HEADER = HEADER.replace(ACCESS, ACCESS + r'''    void AddRef() const { }
    bool TryAddRef() const { return true; }
    void Release() const { }
''')

LIBRARY = r'''
template<typename T> struct refcount_ptr
{
    refcount_ptr(ptr<T> value);
    refcount_ptr(const refcount_ptr& other);
    ~refcount_ptr();
    static refcount_ptr from_adopted_ref(T* pointer);
    T* operator->() const;
    T* get() const;
    T* release_ownership();
};
struct Shared
{
    void AddRef() const { }
    bool TryAddRef() const { return true; }
    void Release() const { }
};
'''

BY_HAND = "no proof follows the reference that is counted by hand here"
TAG = "///@ ExportMethod PassOwnership\n"
GIVE = "Critter* Job(ptr<Map> self, refcount_ptr<Critter> cr) { return cr.release_ownership(); }"

COUNT_CASES = [
    ("handle", "void Job(ptr<Critter> cr) { refcount_ptr<Critter> held {cr}; held->Move(); }", ""),
    ("counted", "void Job(ptr<Critter> cr) { cr->AddRef(); }", f"Job: {BY_HAND}"),
    ("counted_if_alive", "bool Job(ptr<Critter> cr) { return cr->TryAddRef(); }", f"Job: {BY_HAND}"),
    ("given_back", "void Job(ptr<Critter> cr) { cr->Release(); }", f"Job: {BY_HAND}"),
    ("counted_and_given_back", "void Job(ptr<Critter> cr) { cr->AddRef(); cr->Release(); }", (f"Job: {BY_HAND}", f"Job: {BY_HAND}")),
    ("engine_counted", "void Job(ptr<Server> server) { server->AddRef(); }", f"Job: {BY_HAND}"),
    ("no_entity_counted", "void Job(ptr<Shared> shared) { shared->AddRef(); if (shared->TryAddRef()) { shared->Release(); } }", ""),
    ("locks_given_back", "void Job(ptr<Critter> cr) { ScopedSyncContext locks {}; locks.Sync(cr.get()); locks.GetContext().Release(); }", ""),
    ("only_a_type", "void Job(ptr<Critter> cr) { using Nothing = decltype(cr->AddRef()); }", ""),
    ("adopted", "void Job(ptr<Critter> cr) { auto held {refcount_ptr<Critter>::from_adopted_ref(cr.get())}; }", f"Job: {BY_HAND}"),
    ("no_entity_adopted", "void Job(ptr<Shared> shared) { auto held {refcount_ptr<Shared>::from_adopted_ref(shared.get())}; }", ""),
    ("given_away", "void Job(refcount_ptr<Critter> cr) { Critter* left {cr.release_ownership()}; }", f"Job: {BY_HAND}"),
    ("no_entity_given_away", "void Job(refcount_ptr<Shared> shared) { Shared* left {shared.release_ownership()}; }", ""),
    # A script takes over what an export with the tag gives away, but nothing else that the export counts
    ("given_to_script", f"{TAG}FO_SCRIPT_API {GIVE}", ""),
    ("given_to_script_without_tag", f"///@ ExportMethod\nFO_SCRIPT_API {GIVE}", f"Job: {BY_HAND}"),
    ("tag_without_export", f"{TAG}{GIVE}", f"Job: {BY_HAND}"),
    ("counted_for_script", f"{TAG}FO_SCRIPT_API Critter* Job(ptr<Map> self, ptr<Critter> cr) {{ cr->AddRef(); return cr.get(); }}", f"Job: {BY_HAND}"),
    ("adopted_for_script", f"{TAG}FO_SCRIPT_API Critter* Job(ptr<Map> self, ptr<Critter> cr) {{ return refcount_ptr<Critter>::from_adopted_ref(cr.get()).release_ownership(); }}", f"Job: {BY_HAND}"),
    # The finding names the function that a reviewer has to look at
    ("in_lambda", "void Job(ptr<Critter> cr) { auto drop {[&]() { cr->Release(); }}; drop(); }", f"Job: {BY_HAND}"),
    ("in_capture", "void Job(ptr<Critter> cr) { auto look {[counted = cr->TryAddRef()]() { return counted; }}; look(); }", f"Job: {BY_HAND}"),
    ("in_initial_value", "static function<void(ptr<Critter>)> Drop {[](ptr<Critter> cr) { cr->Release(); }};", f"the initial value of Drop: {BY_HAND}"),
    ("in_own_method", "class Den : public ServerEntity { public: void Keep() const { AddRef(); } };\nvoid Job(ptr<Den> den) { den->Keep(); }", f"Den::Keep: {BY_HAND}"),
    ("in_destructor", "class Holder { public: explicit Holder(ptr<Critter> cr) : _cr {cr} { } ~Holder() { _cr->Release(); } ptr<Critter> _cr; };\nvoid Job(ptr<Critter> cr) { Holder holder {cr}; }",
     f"Holder::~Holder: {BY_HAND}"),
    ("in_template", "template<typename T> static void Count(T& what) { what.AddRef(); }\nvoid Job(ptr<Critter> cr) { Count(*cr); }", f"Count: {BY_HAND}"),
    ("in_template_without_entity", "template<typename T> static void CountShared(T& what) { what.AddRef(); }\nvoid Job(ptr<Shared> shared) { CountShared(*shared); }", ""),
]

# The code of one function of the table, and what is around it
FRAME = """class Entity { public: void VerifyDetached(); void MarkAsDestroyed(); void MarkAsDestroyed(int reason); int _count {}; };
@
"""
VERIFY = "void Entity::VerifyDetached() { }"
MARKED = "void Entity::MarkAsDestroyed()\n{\n    VerifyDetached();\n    _count = 1;\n}"
ENDING = Promise("Source/Common/Entity.cpp", "Entity::MarkAsDestroyed", "", "an entity ends only once")

# Whether people have to read the function again
TEXT_CASES = [
    ("in_other_place", f"{VERIFY}\n\n{MARKED}", False),
    ("with_comment", MARKED.replace("    _count", "    // It counts\n    _count"), False),
    ("in_one_line", "void Entity::MarkAsDestroyed() { VerifyDetached(); _count = 1; }", False),
    ("beside_other_function", f"{MARKED}\nvoid Entity::VerifyDetached() {{ _count = 2; }}", False),
    ("without_call", MARKED.replace("    VerifyDetached();\n", ""), True),
    ("in_other_order", "void Entity::MarkAsDestroyed() { _count = 1; VerifyDetached(); }", True),
    ("on_condition", MARKED.replace("    VerifyDetached", "    if (_count == 0) VerifyDetached"), True),
    ("behind_comment", MARKED.replace("VerifyDetached", "// VerifyDetached"), True),
    ("with_other_number", MARKED.replace("1", "2"), True),
    ("with_other_function_of_that_name", f"{MARKED}\nvoid Entity::MarkAsDestroyed(int reason) {{ _count = reason; }}", True),
]


@pytest.fixture(scope="module")
def count_rows(tooling, tmp_path_factory) -> dict[str, list[dict[str, str]]]:  # noqa: F811
    return find_by_case(tmp_path_factory.mktemp("entity-counts"), COUNT_CASES, {"HandCountedEntity"}, HEADER, LIBRARY)


@pytest.mark.parametrize("name, expected", [(name, expected) for name, _body, expected in COUNT_CASES], ids=[case[0] for case in COUNT_CASES])
def test_counting_by_hand(count_rows, name: str, expected: str | tuple[str, ...]) -> None:
    messages = [row["message"].replace(f"_{name}", "") for row in count_rows[name]]
    texts = expected if isinstance(expected, tuple) else (expected,) if expected else ()
    assert len(messages) == len(texts) and all(text in message for text, message in zip(texts, messages)), messages


def test_client_code_and_locks_count_as_they_like(tooling, tmp_path) -> None:  # noqa: F811
    paths = ("Client/Keep.h", "Server/EntitySync.h", "Server/Keep.h")
    headers = {path: f"inline void Keep{index}(ptr<Critter> cr) {{ cr->AddRef(); }}\n" for index, path in enumerate(paths)}
    uses = {f"Server/Use{index}.cpp": f'#include "ServerEntity.h"\n#include "../{path}"\n' for index, path in enumerate(paths)}
    write_tree(tmp_path, {"Essentials/Containers.h": CONTAINERS, "Server/ServerEntity.h": HEADER, **headers, **uses})
    assert [row["path"] for row in run_audit(tmp_path)[1] if row["rule"] == "HandCountedEntity"] == ["Engine/Source/Server/Keep.h"]


def find_changed(root: Path, files: dict[str, str], *extra: str) -> list[dict[str, str]]:
    """What the audit says about the code that the proofs rely on."""

    write_tree(root, {"Server/Entity.h": "#pragma once\n", **{path: f'#include "Entity.h"\n{code}' for path, code in files.items()}})
    return [row for row in run_audit(root, *extra)[1] if row["rule"] == "UnreviewedTrustedCode"]


@pytest.fixture(scope="module")
def text_marks(tooling, tmp_path_factory) -> dict[str, str]:  # noqa: F811
    """The mark that the audit asks for, for each text of the function; every one has a directory and a namespace of its own."""

    texts = [("as_it_was", MARKED), *((name, body) for name, body, _is_other in TEXT_CASES)]
    files = {f"Server/{name}/Source/Common/Entity.cpp": f"namespace {name}\n{{\n{FRAME.replace('@', body)}}}\n" for name, body in texts}

    with pytest.MonkeyPatch.context() as patch:
        patch.setattr(entity_lifetime_trust, "PROMISES", (ENDING,))
        rows = find_changed(tmp_path_factory.mktemp("entity-marks"), files)

    result = {row["path"].split("/")[3]: re.search(r"write the mark (\w{8}) into its row", row["message"])[1] for row in rows}
    assert len(rows) == len(texts) == len(result)
    return result


@pytest.mark.parametrize("name, is_other", [(name, is_other) for name, _body, is_other in TEXT_CASES], ids=[case[0] for case in TEXT_CASES])
def test_mark_of_text(text_marks, name: str, is_other: bool) -> None:
    assert (text_marks[name] != text_marks["as_it_was"]) == is_other


def test_changed_function_is_read_again(tooling, tmp_path, monkeypatch, text_marks) -> None:  # noqa: F811
    monkeypatch.setattr(entity_lifetime_trust, "PROMISES", (ENDING._replace(mark=text_marks["as_it_was"]),))

    def read(body: str) -> list[dict[str, str]]:
        return find_changed(tmp_path, {"Common/Entity.cpp": FRAME.replace("@", body)})

    assert read(f"{VERIFY}\n{MARKED}") == []

    changed, = read(f"{VERIFY}\n{MARKED.replace('1', '2')}")
    assert changed["line"] == "4" and changed["code"].startswith("Entity::MarkAsDestroyed [")
    assert "has changed since somebody has read it, and the proofs rely on it that an entity ends only once" in changed["message"]

    gone, = read(VERIFY)
    assert (gone["line"], gone["code"]) == ("1", "Entity::MarkAsDestroyed") and "Entity::MarkAsDestroyed is gone" in gone["message"]


def test_function_that_a_build_leaves_out_is_not_gone(tooling, tmp_path, monkeypatch) -> None:  # noqa: F811
    monkeypatch.setattr(entity_lifetime_trust, "PROMISES", (ENDING,))
    assert find_changed(tmp_path, {"Common/Entity.cpp": FRAME.replace("@", f"{VERIFY}\n#if 0\n{MARKED}\n#endif")}) == []

    # A declaration says nothing about what the function does
    gone, = find_changed(tmp_path, {"Common/Entity.cpp": FRAME.replace("@", f"{VERIFY}\n#if 0\n{MARKED.splitlines()[0]};\n#endif")})
    assert "Entity::MarkAsDestroyed is gone" in gone["message"]


def test_whole_module_is_read_again(tooling, tmp_path, monkeypatch) -> None:  # noqa: F811
    # Its header is read by whoever includes it, and its own file need not have a function
    promise = Promise("Source/Server/EntitySync", "", "", "whoever holds a lock is alone")
    monkeypatch.setattr(entity_lifetime_trust, "PROMISES", (promise,))

    def read(header: str, source: str) -> str:
        files = {"Server/EntitySync.h": f"inline int Look() {{ return {header}; }}\n", "Server/EntitySync.cpp": f"int Count() {{ return {source}; }}\n"}
        row, = find_changed(tmp_path, {**files, "Server/Use.cpp": '#include "EntitySync.h"\nint Use() { return Look(); }\n'})
        assert row["path"] == "Engine/Source/Server/EntitySync.h" and "whoever holds a lock is alone" in row["message"]
        return row["code"]

    first = read("1", "1")
    assert read("1  /* the same */".replace("/* the same */", "// The same\n"), "1") == first
    assert len({first, read("2", "1"), read("1", "2")}) == 3


def test_template_needs_no_instance(tooling, tmp_path, monkeypatch) -> None:  # noqa: F811
    # Only generated code calls some of them, and the audit does not read that
    monkeypatch.setattr(entity_lifetime_trust, "PROMISES", (Promise("Source/Common/Convert.h", "Convert", "", "no script gives an entity that has ended"),))
    header = "template<typename T> T Convert(int value)\n{\n    return T::Make(value);\n}\ninline int Look() { return 1; }\n"
    row, = find_changed(tmp_path, {"Common/Convert.h": header, "Server/Use.cpp": '#include "../Common/Convert.h"\nint Use() { return Look(); }\n'})
    assert row["line"] == "2" and "Convert has changed since" in row["message"]


def test_only_files_of_the_table_are_judged(tooling, tmp_path, monkeypatch) -> None:  # noqa: F811
    # The function is gone from all of them, and only the first one has to have it
    monkeypatch.setattr(entity_lifetime_trust, "PROMISES", (ENDING,))
    paths = ("Common/Entity.cpp", "Server/Entity.cpp", "Server/OldSource/Common/Entity.cpp")
    files = {path: f"static bool Verify{index}() {{ return true; }}\n" for index, path in enumerate(paths)}

    # The Engine is a part of a project or stands alone
    for root, prefix in ((tmp_path, "Engine/"), (tmp_path / "Engine", "")):
        rows = find_changed(tmp_path, {path.replace("OldSource", "Old"): code for path, code in files.items()}, "--root", str(root))
        assert [(row["path"], row["line"], row["code"]) for row in rows] == [(f"{prefix}Source/Common/Entity.cpp", "1", "Entity::MarkAsDestroyed")]


@pytest.mark.skipif(not (ENGINE / "Source").is_dir(), reason="the sources of the Engine are not here")
@pytest.mark.parametrize("promise", PROMISES, ids=[promise.function or promise.path for promise in PROMISES])
def test_row_of_table_names_what_is_there(promise: Promise) -> None:
    # A file that is gone is not judged by the audit, because it does not read all of them everywhere
    paths = [ENGINE / promise.path] if promise.function else [ENGINE / f"{promise.path}{suffix}" for suffix in (".h", ".cpp")]
    texts = [path.read_text(encoding="utf-8-sig") for path in paths]
    name = promise.function.split("::")[-1] if paths[0].suffix == ".h" else promise.function
    assert all(f"{name}(" in text for text in texts)


KEEP = '''#include "ServerEntity.h"
void Keep(ptr<Critter> cr)
{
    cr->AddRef();
    cr->Release();
}
'''


def reviewed(source: str) -> str:
    """The rows for both places of the function, as somebody has written them after reading it."""

    mark = entity_lifetime_trust._mark([{"path": "", "line": 2, "end": source.count("\n")}], lambda _path: source.splitlines())
    reasons = {"cr->AddRef();": "a library keeps it", "cr->Release();": "the library has given it back"}
    return "".join(f"Source/Server/Keep.cpp\tHandCountedEntity\tKeep [{mark}]: {code}\t{reason}\n" for code, reason in reasons.items())


def run_with_baseline(root: Path, baseline: str, sources: dict[str, str]) -> tuple[int, list[dict[str, str]]]:
    """The audit of a few files whose reviewed places stand in the baseline of the Engine."""

    rows = root / "Engine/BuildTools/audit_baselines/entity-lifetime.tsv"
    rows.parent.mkdir(parents=True, exist_ok=True)
    rows.write_text(f"path\trule\tcode\treason\n{baseline}", encoding="utf-8")
    write_tree(root, {"Essentials/Containers.h": CONTAINERS, "Server/ServerEntity.h": HEADER, **sources})
    return run_audit(root)


def test_reviewed_counts_pass(tooling, tmp_path) -> None:  # noqa: F811
    assert run_with_baseline(tmp_path, reviewed(KEEP), {"Server/Keep.cpp": KEEP}) == (0, [])


def test_every_count_wants_a_row_of_its_own(tooling, tmp_path) -> None:  # noqa: F811
    line = "    cr->AddRef();\n"
    source = KEEP.replace(line, line * 2)
    code, rows = run_with_baseline(tmp_path, reviewed(source), {"Server/Keep.cpp": source})
    assert code == 1
    assert [(row["rule"], row["line"]) for row in rows] == [("HandCountedEntity", "5")] and rows[0]["code"].startswith("Keep #2 [")


def test_changed_function_loses_its_rows(tooling, tmp_path, capsys) -> None:  # noqa: F811
    # Whoever takes one half of a pair away has to look at the other one again
    code, rows = run_with_baseline(tmp_path, reviewed(KEEP), {"Server/Keep.cpp": KEEP.replace("    cr->Release();\n", "")})
    assert code == 1
    assert sorted(row["rule"] for row in rows) == ["HandCountedEntity", "StaleBaselineEntry", "StaleBaselineEntry"]
    assert "the library has given it back" in capsys.readouterr().out


def test_reviewed_change_speaks_for_one_text(tooling, tmp_path, monkeypatch, text_marks) -> None:  # noqa: F811
    monkeypatch.setattr(entity_lifetime_trust, "PROMISES", (ENDING,))
    baseline = f"Source/Common/Entity.cpp\tUnreviewedTrustedCode\tEntity::MarkAsDestroyed [{text_marks['as_it_was']}]\tits callers ask\n"

    for body, expected in ((MARKED, (0, [])), (MARKED.replace("1", "2"), (1, ["StaleBaselineEntry", "UnreviewedTrustedCode"]))):
        exit_code, rows = run_with_baseline(tmp_path, baseline, {"Server/Entity.h": "#pragma once\n", "Common/Entity.cpp": f'#include "Entity.h"\n{FRAME.replace("@", chr(10).join((VERIFY, body)))}'})
        assert (exit_code, sorted(row["rule"] for row in rows)) == expected


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-q"]))
