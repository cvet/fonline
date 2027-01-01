"""Tests for the entity-lifetime audit: references counted by hand, and the marks of the code that the proofs take at its word."""

from __future__ import annotations

import re
import sys
from pathlib import Path

import pytest

from test_native_source_audit_entity_lifetime import run_audit, tooling, write_tree  # noqa: F401
from test_native_source_audit_entity_locks import CONTAINERS, LOCKS_HEADER, find_by_case, with_counted_registry
from native_source_audit import entity_lifetime_trust  # The modules above put the package on the path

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
    ("counted_and_given_back", "void Job(ptr<Critter> cr) {\ncr->AddRef();\ncr->Release(); }", (f"Job: {BY_HAND}", f"Job: {BY_HAND}")),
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

PRINT = "00000000"
MARK = "FO_LTA_TRUSTED(EndedIsDetached, "
MEANING = "an entity that has ended has no holder, holds nobody and is linked to nobody"

# A function with the mark, and what is around it
FRAME = """class Entity { public: void VerifyDetached(); void MarkAsDestroyed(); void MarkAsDestroyed(int reason); int _count {}; };
@
"""
VERIFY = "void Entity::VerifyDetached() { }"
MARKED = f'{MARK}"{PRINT}") void Entity::MarkAsDestroyed()\n{{\n    VerifyDetached();\n    _count = 1;\n}}'

# Whether people have to read the function again
TEXT_CASES = [
    ("in_other_place", f"{VERIFY}\n\n{MARKED}", False),
    ("with_comment", MARKED.replace("    _count", "    // It counts\n    _count"), False),
    ("in_one_line", f'{MARK}"{PRINT}") void Entity::MarkAsDestroyed() {{ VerifyDetached(); _count = 1; }}', False),
    ("behind_its_mark", MARKED.replace(") void", ")\nvoid"), False),
    ("with_other_print", MARKED.replace(PRINT, "11111111"), False),
    ("beside_other_function", f"{MARKED}\nvoid Entity::VerifyDetached() {{ _count = 2; }}", False),
    ("with_other_function_of_that_name", f"{MARKED}\nvoid Entity::MarkAsDestroyed(int reason) {{ _count = reason; }}", False),
    ("without_call", MARKED.replace("    VerifyDetached();\n", ""), True),
    ("in_other_order", f'{MARK}"{PRINT}") void Entity::MarkAsDestroyed() {{ _count = 1; VerifyDetached(); }}', True),
    ("on_condition", MARKED.replace("    VerifyDetached", "    if (_count == 0) VerifyDetached"), True),
    ("behind_comment", MARKED.replace("VerifyDetached", "// VerifyDetached"), True),
    ("with_other_number", MARKED.replace("_count = 1", "_count = 2"), True),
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


# References that a script language counts

HAND_OVER = f"""#pragma once
#include "ServerEntity.h"
template<typename T> FO_LTA_TRUSTED(HandedReferencesComeBack, "{PRINT}") T* HandOut(refcount_ptr<T> entity) {{ return entity.release_ownership(); }}
template<typename T> FO_LTA_TRUSTED(HandedReferencesComeBack, "{PRINT}") refcount_ptr<T> TakeBack(FO_LTA_ACCEPTS_DESTROYED T* entity) {{ return refcount_ptr<T>::from_adopted_ref(entity); }}
"""
GIVING = '#include "../../Server/HandOver.h"\nstatic void Give(void* slot, ptr<Critter> cr) { *static_cast<Critter**>(slot) = HandOut(refcount_ptr<Critter> {cr}); }\n'
TAKING = '#include "../../Server/HandOver.h"\nstatic void Take(FO_LTA_ACCEPTS_DESTROYED Critter* cr) { auto back {TakeBack(cr)}; }\n'
LEAVES = ("HandCountedEntity", "ReferenceHandedOutsideBackend")


def test_only_a_backend_hands_references_over(tooling, tmp_path) -> None:  # noqa: F811
    files = {"Scripting/Runes/Give.cpp": GIVING, "Scripting/Runes/Take.cpp": TAKING, "Server/Deep/Give.cpp": GIVING.replace("Give(", "GiveHere("), "Server/Deep/Take.cpp": TAKING.replace("Take(", "TakeHere(")}
    write_tree(tmp_path, {"Essentials/Containers.h": CONTAINERS + LIBRARY, "Server/ServerEntity.h": HEADER, "Server/HandOver.h": HAND_OVER, **files})
    rows = [row for row in run_audit(tmp_path)[1] if row["rule"] in LEAVES]
    assert [(row["rule"], row["path"], row["message"].split(":")[0]) for row in rows] == [
        (LEAVES[1], "Engine/Source/Server/Deep/Give.cpp", "GiveHere"), (LEAVES[1], "Engine/Source/Server/Deep/Take.cpp", "TakeHere"),
    ]


def test_other_trusted_code_counts_nothing_by_hand(tooling, tmp_path) -> None:  # noqa: F811
    source = f'#include "ServerEntity.h"\nFO_LTA_TRUSTED(EndedIsDetached, "{PRINT}") static void Keep(ptr<Critter> cr) {{ cr->AddRef(); }}\n'
    write_tree(tmp_path, {"Essentials/Containers.h": CONTAINERS, "Server/ServerEntity.h": HEADER, "Server/Keep.cpp": source})
    assert [row["rule"] for row in run_audit(tmp_path)[1] if row["rule"] in LEAVES] == ["HandCountedEntity"]


# Trusted code

def find_unreviewed(root: Path, files: dict[str, str], *extra: str) -> list[dict[str, str]]:
    """What the audit says about the code that the proofs rely on."""

    header = '#pragma once\n#define FO_LTA_TRUSTED(assumption, print) [[clang::annotate("fo::trusted:" #assumption ":" print)]]\n'
    write_tree(root, {"Server/Entity.h": header, **{path: f'#include "Entity.h"\n{code}' for path, code in files.items()}})
    return [row for row in run_audit(root, *extra)[1] if row["rule"] == "UnreviewedTrustedCode"]


def print_of(row: dict[str, str]) -> str:
    """What the audit wants the mark to say."""

    return re.search(r'write FO_LTA_TRUSTED\(\w+, "(\w{8})"\) there', row["message"])[1]


@pytest.fixture(scope="module")
def prints(tooling, tmp_path_factory) -> dict[str, str]:  # noqa: F811
    """The print of each text of the function; every one has a file and a namespace of its own."""

    texts = [("as_it_was", MARKED), *((name, body) for name, body, _is_other in TEXT_CASES)]
    files = {f"Server/{name}.cpp": f"namespace {name}\n{{\n{FRAME.replace('@', body)}}}\n" for name, body in texts}
    rows = find_unreviewed(tmp_path_factory.mktemp("entity-prints"), files)
    result = {Path(row["path"]).stem: print_of(row) for row in rows}
    assert len(rows) == len(texts) == len(result)
    return result


@pytest.mark.parametrize("name, is_other", [(name, is_other) for name, _body, is_other in TEXT_CASES], ids=[case[0] for case in TEXT_CASES])
def test_print_of_text(prints, name: str, is_other: bool) -> None:
    assert (prints[name] != prints["as_it_was"]) == is_other


def test_changed_function_is_read_again(tooling, tmp_path, prints) -> None:  # noqa: F811
    marked = MARKED.replace(PRINT, prints["as_it_was"])

    def read(body: str) -> list[dict[str, str]]:
        return find_unreviewed(tmp_path, {"Common/Entity.cpp": FRAME.replace("@", body)})

    assert read(f"{VERIFY}\n{marked}") == []

    changed, = read(f"{VERIFY}\n{marked.replace('_count = 1', '_count = 2')}")
    assert (changed["line"], changed["code"]) == ("4", "Entity::MarkAsDestroyed")
    assert f"has changed since somebody has read it, and the proofs rely on it that {MEANING}" in changed["message"]


def test_template_has_one_mark_for_all_its_instances(tooling, tmp_path) -> None:  # noqa: F811
    def read(mark: str) -> list[dict[str, str]]:
        code = f'template<typename T>\n{MARK}"{mark}") T Verify(T value) {{\n    return value;\n}}\nint Use() {{ return Verify(1) + int(Verify(2u)); }}\n'
        return find_unreviewed(tmp_path, {"Common/Entity.cpp": code})

    row, = read(PRINT)
    assert row["line"] == "2" and read(print_of(row)) == []


def test_mark_stands_at_a_definition(tooling, tmp_path) -> None:  # noqa: F811
    row, = find_unreviewed(tmp_path, {"Common/Entity.cpp": f'{MARK}"{PRINT}") void Verify();\n'})
    assert row["message"] == "FO_LTA_TRUSTED belongs to the definition of Verify, whose text it vouches for"


def test_mark_names_an_assumption_of_the_proofs(tooling, tmp_path) -> None:  # noqa: F811
    row, = find_unreviewed(tmp_path, {"Common/Entity.cpp": f'FO_LTA_TRUSTED(AllIsWell, "{PRINT}") static void Verify() {{ }}\n'})
    assert "Verify claims to arrange AllIsWell, which is no assumption of the proofs; they know LifeGoesForward" in row["message"]


def test_class_speaks_for_its_header_and_its_source(tooling, tmp_path) -> None:  # noqa: F811
    def read(header: str, source: str) -> str:
        files = {"Server/Ban.h": f'class {MARK}"{PRINT}") Ban {{ public: int Look() {{ return {header}; }} int Count(); }};\n', "Server/Ban.cpp": f"#include \"Ban.h\"\nint Ban::Count() {{ return {source}; }}\n"}
        row, = find_unreviewed(tmp_path, {**files, "Server/Use.cpp": '#include "Ban.h"\nint Use(Ban& ban) { return ban.Look(); }\n'})
        assert (row["path"], row["code"]) == ("Engine/Source/Server/Ban.h", "Ban") and MEANING in row["message"]
        return print_of(row)

    first = read("1", "1")
    assert read("1  // The same\n", "1") == first
    assert len({first, read("2", "1"), read("1", "2")}) == 3


def test_template_needs_no_instance(tooling, tmp_path) -> None:  # noqa: F811
    # Only generated code calls some of them, and the audit does not read that
    header = f'template<typename T> {MARK}"{PRINT}") T Convert(int value)\n{{\n    return T::Make(value);\n}}\ninline int Look() {{ return 1; }}\n'
    row, = find_unreviewed(tmp_path, {"Common/Convert.h": header, "Server/Use.cpp": '#include "../Common/Convert.h"\nint Use() { return Look(); }\n'})
    assert row["line"] == "2" and "Convert has changed since" in row["message"]


def test_assumption_wants_code_that_makes_it_true(tooling, tmp_path, monkeypatch) -> None:  # noqa: F811
    monkeypatch.setattr(entity_lifetime_trust, "ASSUMPTIONS", {"EndedIsDetached": MEANING, "BanStopsChanges": "a ban stops all changes"})
    ban = f'FO_LTA_TRUSTED(BanStopsChanges, "{PRINT}") static void Ban() {{ }}\n'

    def missing(*texts: str) -> list[str]:
        find_unreviewed(tmp_path, {"Common/Entity.cpp": FRAME.replace("@", "\n".join((VERIFY, *texts)))})
        return [row["code"] for row in run_audit(tmp_path)[1] if row["rule"] == "AssumptionWithoutCode"]

    assert missing(MARKED, ban) == []
    assert missing(MARKED) == ["BanStopsChanges"]
    # A build may leave code out, and sources without a single mark are not those of the Engine
    assert missing(MARKED, f"#if 0\n{ban}\n#endif") == []
    assert missing() == []


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-q"]))
