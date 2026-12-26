"""Tests for the entity-lifetime audit.

Every case is a small source file with its own entities; one run parses all of them with the local libclang.  The rule
tests skip with an explicit reason when libclang or its Python bindings are missing, unless FO_REQUIRE_LIBCLANG is set.
"""

from __future__ import annotations

import json
import os
import subprocess
import sys
import textwrap
from pathlib import Path

import pytest


BUILDTOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BUILDTOOLS))
from native_source_audit import cli, entity_lifetime  # noqa: E402
from native_source_audit.clang_support import ToolMissing  # noqa: E402
from native_source_audit.common import build_context  # noqa: E402


ESSENTIALS = r'''
#pragma once
template<typename T> struct ptr
{
    ptr(T* value);
    T* operator->() const;
    T& operator*() const;
    ptr<T> hold_ref() const;
    T* get() const;
};
template<typename T> struct nptr
{
    nptr();
    nptr(T* value);
    nptr(ptr<T> value);
    T* operator->() const;
    explicit operator bool() const;
    ptr<T> take_not_null() const;
};
template<typename T> struct vector
{
    T* begin() const;
    T* end() const;
    T& operator[](int index) const;
    bool empty() const;
};
template<typename F> struct function;
template<typename R, typename... Args> struct function<R(Args...)>
{
    function();
    template<typename T> function(T callable) { }
    R operator()(Args... args) const;
    explicit operator bool() const;
};
template<typename F> struct scope_exit
{
    explicit scope_exit(F callable) { }
    ~scope_exit() { }
};
template<typename T> vector<T> copy_hold_ref(const vector<T>& values);
template<typename T> T move(T value);
[[noreturn]] void report_and_exit(const char* message);
'''

ENTITIES = r'''
#pragma once
#include "Base.h"
#if defined(FO_LTA_ENABLED)
#define FO_LTA_RUNS_SCRIPTS [[clang::annotate("fo::runs_scripts")]]
#define FO_LTA_NO_SCRIPTS [[clang::annotate("fo::no_scripts")]]
#define FO_LTA_ACCEPTS_DESTROYED [[clang::annotate("fo::accepts_destroyed")]]
#define FO_LTA_OWNS_DESTRUCTION [[clang::annotate("fo::owns_destruction")]]
#define FO_LTA_NEVER_DESTROYED [[clang::annotate("fo::never_destroyed")]]
#else
#error The audit must define FO_LTA_ENABLED
#endif
#define FO_VALIDATE_ENTITY(...)
#define FO_SCRIPT_API
#define FO_DEFERRED
class Entity
{
public:
    bool IsDestroyed() const;
    bool IsDestroying() const;
    void MarkAsDestroying();
    void ValidateAccess() const;
};
// Clang gives no identity to a member of a class with a class-type template argument, which is how events are named
template<int Size> struct fixed_string
{
    consteval fixed_string(const char (&text)[Size]) { for (int i = 0; i < Size; i++) { Text[i] = text[i]; } }
    char Text[Size] {};
};
template<fixed_string Name, typename... Args> class EntityEventWrapper
{
public:
    FO_LTA_RUNS_SCRIPTS void Fire(FO_LTA_ACCEPTS_DESTROYED Args... args);
};
class Critter;
class Map : public Entity
{
public:
    void Update() { FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED); }
    void Forward() { Update(); }
    int GetSize() const;
    void SetSize(int size);
    vector<ptr<Critter>> GetCritters() const;
};
class Critter : public Entity
{
public:
    void Move() { FO_VALIDATE_ENTITY(NOT_DESTROYED); }
    nptr<Map> GetMap() const;
    EntityEventWrapper<"OnMove", int> OnMove;
};
class Engine : public Entity
{
public:
    EntityEventWrapper<"OnEvent", ptr<Critter>> OnEvent;
};
class FO_LTA_NEVER_DESTROYED Server : public Engine
{
public:
    void Tick() { FO_VALIDATE_ENTITY(NOT_DESTROYED); }
    nptr<Critter> FindCritter(int id);
};
void Quiet(ptr<Critter> cr);
void Tolerant(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr);
FO_LTA_RUNS_SCRIPTS void Scripts();
void ForEach(FO_LTA_NO_SCRIPTS const function<void(int)>& callback);
void Visit(const function<void(int)>& callback);
void Post(function<void()> callback);
const function<void(int)>& GetCallback();
class EntityDestructionBan
{
public:
    EntityDestructionBan();
    ~EntityDestructionBan();
};
struct Search
{
    FO_LTA_NO_SCRIPTS function<void(int)> Check;
};
void Find(const Search& search);
'''

# Name of the case, functions of its file, text that the only expected finding must contain (empty for a clean file)
CASES = [
    ("event", "static void Run(ptr<Engine> engine, ptr<Critter> cr) { engine->OnEvent.Fire(cr); cr->Move(); }", "cr may be destroyed"),
    ("checked", "static void Run(ptr<Engine> engine, ptr<Critter> cr) { engine->OnEvent.Fire(cr); if (cr->IsDestroyed()) { return; } cr->Move(); }", ""),
    ("checked_destroying", "static void Run(ptr<Critter> cr) { Scripts(); if (!cr->IsDestroying()) { cr->Move(); } }", ""),
    ("check_before_launch", "static void Run(ptr<Critter> cr) { if (cr->IsDestroyed()) { return; } Scripts(); cr->Move(); }", "cr may be destroyed"),
    ("constrained_parameter", "template<typename T> concept Any = true; static void Run(Any auto flag, ptr<Critter> cr) { Scripts(); cr->Move(); }", "cr may be destroyed"),
    ("one_branch", "static void Run(ptr<Critter> cr, bool flag) { if (flag) { Scripts(); } cr->Move(); }", "cr may be destroyed"),
    ("branch_that_leaves", "static void Run(ptr<Critter> cr, bool flag) { if (flag) { Scripts(); return; } cr->Move(); }", ""),
    ("properties", "static int Run(ptr<Map> map) { Scripts(); map->SetSize(1); return map->GetSize(); }", ""),
    ("method_chain", "static void Run(ptr<Map> map) { Scripts(); map->Forward(); }", "Map::Forward"),
    ("argument", "static void Run(ptr<Critter> cr) { Scripts(); Quiet(cr); }", "argument 1 of Quiet"),
    ("tolerant_argument", "static void Run(ptr<Critter> cr) { Scripts(); Tolerant(cr); }", ""),
    ("tolerant_parameter", "static void Run(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr) { cr->Move(); }", "FO_LTA_ACCEPTS_DESTROYED"),
    ("event_argument", "static void Run(ptr<Engine> engine, ptr<Critter> cr) { Scripts(); if (!engine->IsDestroyed()) { engine->OnEvent.Fire(cr); } }", ""),
    ("event_owner", "static void Run(ptr<Critter> cr) { Scripts(); cr->OnMove.Fire(1); }", "the owner of OnMove"),
    ("session_object", "static void Run(ptr<Server> server) { Scripts(); server->Tick(); }", ""),
    ("returned", "static ptr<Critter> Run(ptr<Critter> cr) { Scripts(); return cr; }", "return to the caller"),
    ("alias", "static void Run(ptr<Critter> cr) { ptr<Critter> held {cr.hold_ref()}; Scripts(); if (cr->IsDestroyed()) { return; } held->Move(); }", ""),
    ("reassigned", "static void Run(ptr<Server> server, nptr<Critter> cr) { Scripts(); cr = server->FindCritter(1); if (cr) { cr->Move(); } }", ""),
    ("null_branch", "static void Run(nptr<Critter> cr) { if (cr) { return; } Scripts(); Quiet(cr.take_not_null()); }", ""),
    ("loop", "static void Run(ptr<Map> map, int count) { for (int i = 0; i < count; i++) { map->Update(); Scripts(); } }", "map may be destroyed"),
    ("loop_checked", "static void Run(ptr<Map> map, int count) { for (int i = 0; i < count && !map->IsDestroyed(); i++) { map->Update(); Scripts(); } }", ""),
    ("range", "static void Run(ptr<Map> map) { for (ptr<Critter> cr : copy_hold_ref(map->GetCritters())) { cr->Move(); Scripts(); } }", "cr may be destroyed"),
    ("range_checked", "static void Run(ptr<Map> map) { for (ptr<Critter> cr : copy_hold_ref(map->GetCritters())) { if (cr->IsDestroyed()) { continue; } cr->Move(); Scripts(); } }", ""),
    ("list_kept", "static void Run(ptr<Map> map) { vector<ptr<Critter>> all {map->GetCritters()}; Scripts(); all[0]->Move(); }", "an element of all"),
    ("strong_assert", "static void Run(ptr<Critter> cr) { Scripts(); if (!(!cr->IsDestroyed())) { report_and_exit(\"\"); } }", "FO_STRONG_ASSERT"),
    ("catch_block", "static void Run(ptr<Critter> cr) { try { Scripts(); } catch (...) { cr->Move(); } }", "the try block"),
    ("scope_guard", "static void Run(ptr<Map> map) { scope_exit done {[&]() { map->Update(); }}; Scripts(); }", "map may be destroyed"),
    ("scope_guard_quiet", "static void Run(ptr<Map> map) { { scope_exit done {[&]() { map->Update(); }}; } Scripts(); }", ""),
    ("stored_lambda", "static void Run(ptr<Critter> cr) { Post([cr]() FO_DEFERRED { cr->Move(); }); }", "the function that stored this callback"),
    ("stored_lambda_checked", "static void Run(ptr<Critter> cr) { Post([cr]() FO_DEFERRED { if (!cr->IsDestroyed()) { cr->Move(); } }); }", ""),
    ("local_lambda", "static void Run(ptr<Critter> cr) { auto act {[&]() { Scripts(); }}; act(); cr->Move(); }", "cr may be destroyed"),
    ("local_quiet_lambda", "static void Run(ptr<Critter> cr) { auto act {[&]() { cr->Move(); }}; act(); cr->Move(); }", ""),
    ("function_object", "static void Run(ptr<Critter> cr, const function<void()>& callback) { callback(); cr->Move(); }", "cr may be destroyed"),
    ("quiet_function_object", "static void Run(ptr<Critter> cr, FO_LTA_NO_SCRIPTS const function<void()>& callback) { callback(); cr->Move(); }", ""),
    ("quiet_callback", "static void Run(ptr<Critter> cr) { ForEach([&](int) { cr->Move(); }); }", ""),
    ("loud_callback", "static void Run() { ForEach([&](int) { Scripts(); }); }", "is FO_LTA_NO_SCRIPTS"),
    ("loud_callback_allowed", "static void Run() {\n    // FO_LTA_SUPPRESS: the callee rejects destruction while it runs this callback\n"
                              "    ForEach([&](int) { Scripts(); }); }", ""),
    ("unknown_callback", "static void Run() { ForEach(GetCallback()); }", "GetCallback has no FO_LTA_NO_SCRIPTS"),
    ("ban", "static void Run(ptr<Critter> cr, const function<void()>& callback) { EntityDestructionBan ban {}; callback(); Scripts(); cr->Move(); }", ""),
    ("ban_ended", "static void Run(ptr<Critter> cr) { { EntityDestructionBan ban {}; Scripts(); } Scripts(); cr->Move(); }", "cr may be destroyed"),
    ("launch_before_ban", "static void Run(ptr<Critter> cr) { Scripts(); EntityDestructionBan ban {}; cr->Move(); }", "cr may be destroyed"),
    ("banned_callback", "static void Run() { ForEach([&](int) { EntityDestructionBan ban {}; Scripts(); }); }", ""),
    ("banned_helper", "static void Helper() { EntityDestructionBan ban {}; Scripts(); }\nstatic void Run(ptr<Critter> cr) { Helper(); cr->Move(); }", ""),
    ("member_pointer", "static void Run(ptr<Critter> cr, void (Map::*action)()) { nptr<Map> map {cr->GetMap()}; ((*map.take_not_null()).*action)(); cr->Move(); }", "cr may be destroyed"),
    ("record_callback", "static void Run(ptr<Map> map) { Search search {}; search.Check = [map](int) { map->Update(); }; Find(search); }", ""),
    ("record_callback_late", "static void Run(ptr<Map> map) { Search search {}; search.Check = [map](int) { map->Update(); }; Scripts(); Find(search); }", "map may be destroyed"),
    ("callback_parameter", "static void Run(ptr<Critter> cr) { auto apply {[](const auto& action) { action(); }}; apply([&]() { cr->Move(); }); cr->Move(); }", ""),
    ("loud_callback_parameter", "static void Run(ptr<Critter> cr) { auto apply {[](const auto& action) { action(); }}; apply([&]() { Scripts(); }); cr->Move(); }", "cr may be destroyed"),
    ("late_local_lambda", "static void Run(ptr<Critter> cr) { function<void()> act {}; act = [&]() { cr->Move(); }; act(); cr->Move(); }", ""),
    ("helper_launches", "static void Helper() { Scripts(); }\nstatic void Run(ptr<Critter> cr) { Helper(); cr->Move(); }", "Helper -> Scripts"),
    ("helper_proves", "static bool Alive(ptr<Critter> cr) { Scripts(); return !cr->IsDestroyed(); }\nstatic void Run(ptr<Critter> cr) { if (!Alive(cr)) { return; } cr->Move(); }", ""),
    ("helper_does_not_prove", "static bool Alive(ptr<Critter> cr) { bool alive {!cr->IsDestroyed()}; Scripts(); return alive; }\nstatic void Run(ptr<Critter> cr) { if (!Alive(cr)) { return; } cr->Move(); }", "cr may be destroyed"),
    ("remembered_check", "static void Run(ptr<Critter> cr) { Scripts(); bool alive {!cr->IsDestroyed()}; if (alive) { cr->Move(); } }", ""),
    ("forgotten_check", "static void Run(ptr<Critter> cr) { bool alive {!cr->IsDestroyed()}; Scripts(); if (alive) { cr->Move(); } }", "cr may be destroyed"),
    ("own_destruction", "static void Run(ptr<Critter> cr) { cr->MarkAsDestroying(); Scripts(); cr->Move(); }", ""),
    ("owned_parameter", "static void Run(FO_LTA_OWNS_DESTRUCTION ptr<Critter> cr) { Scripts(); cr->Move(); }", ""),
    ("record", "struct Pair { nptr<Critter> Cr; nptr<Map> CrMap; };\nstatic Pair Make(nptr<Critter> cr, nptr<Map> map) { return Pair {cr, map}; }\n"
               "static bool Current(const Pair& pair) { return !pair.Cr->IsDestroyed(); }\n"
               "static void Run(nptr<Critter> cr, nptr<Map> map) { Pair pair {Make(cr, map)}; Scripts(); if (!Current(pair)) { return; } cr->Move(); }", ""),
    ("record_other_field", "struct Pair { nptr<Critter> Cr; nptr<Map> CrMap; };\nstatic Pair Make(nptr<Critter> cr, nptr<Map> map) { return Pair {cr, map}; }\n"
                           "static bool Current(const Pair& pair) { return !pair.Cr->IsDestroyed(); }\n"
                           "static void Run(nptr<Critter> cr, nptr<Map> map) { Pair pair {Make(cr, map)}; Scripts(); if (!Current(pair)) { return; } map->Update(); }", "map may be destroyed"),
    ("export_list", "FO_SCRIPT_API static void Run(const vector<ptr<Critter>>& all) { for (ptr<Critter> cr : all) { cr->Move(); } }", "a script call that lists it"),
    ("suppressed", "static void Run(ptr<Critter> cr) { Scripts();\n    // FO_LTA_SUPPRESS: the handler contract forbids destruction\n    cr->Move(); }", ""),
    ("suppression_without_reason", "static void Run(ptr<Critter> cr) { Quiet(cr); // FO_LTA_SUPPRESS: ok\n}", "needs a reason"),
    ("suppression_unused", "static void Run(ptr<Critter> cr) { Quiet(cr); // FO_LTA_SUPPRESS: nothing happens here\n}", "covers no finding"),
]

COVER_HEADER = r'''
#pragma once
#include "ServerEntity.h"
#define FO_LTA_REQUIRES_COVER [[clang::annotate("fo::requires_cover")]]
#define FO_LTA_PROVIDES_COVER __attribute__((annotate("fo::provides_cover")))
inline void ValidateEntityAccess(FO_LTA_ACCEPTS_DESTROYED nptr<const Entity> entity) { if (entity) { entity->ValidateAccess(); } }
class Properties
{
public:
    Entity* GetEntity() const;
};
class ItemProperties
{
public:
    int GetCount() const { ValidateEntityAccess(_propsRef->GetEntity()); return 0; }
    ptr<Properties> _propsRef;
};
class Item : public Entity, public ItemProperties
{
public:
    Item();
    int GetId() const;
};
class StaticItem : public Entity, public ItemProperties
{
};
class Bag : public Entity
{
public:
    FO_LTA_PROVIDES_COVER vector<ptr<Item>> GetItems() const;
    FO_LTA_PROVIDES_COVER nptr<Item> GetFirst() const { return _items[0]; }
    nptr<Item> GetOwner() const;
    vector<ptr<Item>> _items {};
};
template<typename T> ptr<T> make_refcounted();
FO_LTA_PROVIDES_COVER ptr<Item> Keep(FO_LTA_REQUIRES_COVER ptr<Item> item);
'''

# The same for the cover contracts of script exports
COVER_CASES = [
    ("requires_property", "FO_SCRIPT_API int Run(ptr<Bag> self, ptr<Item> item) { return item->GetCount(); }", "needs FO_LTA_REQUIRES_COVER"),
    ("requires_check", "FO_SCRIPT_API void Run(ptr<Bag> self, ptr<Item> item) { ValidateEntityAccess(item.get()); }", "reads item under its lock"),
    ("requires_marked", "FO_SCRIPT_API int Run(ptr<Bag> self, FO_LTA_REQUIRES_COVER ptr<Item> item) { return item->GetCount(); }", ""),
    ("requires_nothing", "FO_SCRIPT_API int Run(ptr<Bag> self, ptr<Item> item) { return item->GetId(); }", ""),
    ("requires_receiver", "FO_SCRIPT_API int Run(ptr<Item> self) { return self->GetCount(); }", ""),
    ("requires_internal", "int Run(ptr<Bag> bag, ptr<Item> item) { return item->GetCount(); }", ""),
    ("requires_static_item", "FO_SCRIPT_API int Run(ptr<Bag> self, ptr<StaticItem> item) { return item->GetCount(); }", ""),
    ("requires_redundant", "FO_SCRIPT_API int Run(ptr<Bag> self, FO_LTA_REQUIRES_COVER ptr<Item> item) { return item->GetId(); }", "never needs the lock of item"),
    ("requires_helper", "static int Count(ptr<Item> item) { return item->GetCount(); }\nFO_SCRIPT_API int Run(ptr<Bag> self, ptr<Item> item) { return Count(item); }", "Count at line"),
    ("requires_element", "FO_SCRIPT_API int Run(ptr<Bag> self, vector<ptr<Item>> items) { int sum = 0; for (ptr<Item> item : items) { sum += item->GetCount(); } return sum; }", "reads items under"),
    ("requires_in_ban", "FO_SCRIPT_API int Run(ptr<Bag> self, ptr<Item> item) { EntityDestructionBan ban {}; return item->GetCount(); }", "needs FO_LTA_REQUIRES_COVER"),
    ("provides_accessor", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self) { return self->GetFirst(); }", ""),
    ("provides_unknown", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self) { return self->GetOwner(); }", "the result of Bag::GetOwner promises nothing"),
    ("provides_extern", "FO_SCRIPT_API extern FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self) { return self->GetOwner(); }", "Bag::GetOwner"),
    ("provides_element", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self) { for (ptr<Item> item : self->GetItems()) { return item; } return nptr<Item> {}; }", ""),
    ("provides_one_branch", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self, bool own) { return own ? self->GetFirst() : self->GetOwner(); }", "Bag::GetOwner"),
    ("provides_parameter", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Run(ptr<Bag> self, ptr<Item> item) { return item; }", "parameter item promises nothing"),
    ("provides_marked_parameter", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Run(ptr<Bag> self, FO_LTA_REQUIRES_COVER ptr<Item> item) { item->GetCount(); return item; }", ""),
    ("provides_new", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Run(ptr<Bag> self) { ptr<Item> item {make_refcounted<Item>()}; return Keep(item); }", ""),
    ("provides_through", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Run(ptr<Bag> self) { return Keep(self->GetOwner().take_not_null()); }", "Bag::GetOwner"),
    ("provides_helper", "static nptr<Item> Pick(ptr<Bag> bag) { return bag->GetOwner(); }\nFO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self) { return Pick(self); }", "Bag::GetOwner"),
    ("provides_lambda", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self) { return [&]() { return self->GetOwner(); }(); }", "Bag::GetOwner"),
    ("provides_method", "FO_LTA_PROVIDES_COVER nptr<Item> Run(const vector<ptr<Item>>& items) { return items[0]; }", "parameter items promises nothing"),
]

MARKS_HEADER = r'''
#pragma once
#include "ServerEntity.h"
class Marks
{
public:
    void Unmarked(int first);
    FO_LTA_RUNS_SCRIPTS void Marked();
    FO_LTA_RUNS_SCRIPTS void NoLongerNeeded();
    virtual ~Marks() = default;
    virtual void Overridden();
    FO_LTA_RUNS_SCRIPTS virtual void MarkedOverridden();
};
class Derived : public Marks
{
public:
    void Overridden() override;
    void MarkedOverridden() override;
};
'''

MARKS_SOURCE = r'''
#include "Marks.h"
void Marks::Unmarked(int first) { Scripts(); }
void Marks::Marked() { Scripts(); }
void Marks::NoLongerNeeded() { }
void Marks::Overridden() { }
void Marks::MarkedOverridden() { }
void Derived::Overridden() { Scripts(); }
void Derived::MarkedOverridden() { Scripts(); }
'''


def write_tree(root: Path, sources: dict[str, str]) -> list[str]:
    files = {"Essentials/Base.h": ESSENTIALS, "Server/ServerEntity.h": ENTITIES, **sources}
    source_root = root / "Engine" / "Source"
    commands = []

    for name, text in files.items():
        path = source_root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")

        if path.suffix == ".cpp":
            arguments = ["clang++", "-std=c++20", f"-I{source_root / 'Essentials'}", f"-I{source_root / 'Server'}", "-c", str(path), "-o", "x.o"]
            commands.append({"directory": str(root), "file": str(path), "arguments": arguments})

    (root / "compile_commands.json").write_text(json.dumps(commands), encoding="utf-8")
    return [item["file"] for item in commands]


def run_audit(root: Path, *extra: str, report_name: str = "report.tsv") -> tuple[int, list[dict[str, str]]]:
    report = root / report_name
    code = cli.run([
        "entity-lifetime", "--root", str(root), "--engine-root", str(root / "Engine"), "--compilation-database", str(root), "--require-tooling",
        "--report", str(root / "report.tsv"), *extra,
    ])
    header, *rows = report.read_text(encoding="utf-8").splitlines() if report.is_file() else [""]
    return code, [dict(zip(header.split("\t"), row.split("\t"))) for row in rows]


@pytest.fixture(scope="module")
def tooling() -> None:
    try:
        entity_lifetime.require_bindings()
        entity_lifetime.find_libclang(None)
    except ToolMissing as ex:
        if os.environ.get("FO_REQUIRE_LIBCLANG"):
            raise

        pytest.skip(str(ex))


@pytest.fixture(scope="module")
def case_findings(tooling, tmp_path_factory) -> dict[str, list[dict[str, str]]]:
    root = tmp_path_factory.mktemp("entity-lifetime")
    write_tree(root, {f"Server/{name}.cpp": f'#include "ServerEntity.h"\n{textwrap.dedent(body)}\n' for name, body, _expected in CASES})
    code, rows = run_audit(root)
    assert code == 1
    result: dict[str, list[dict[str, str]]] = {name: [] for name, _body, _expected in CASES}

    for row in rows:
        result[Path(row["path"]).stem].append(row)

    return result


@pytest.mark.parametrize("name, expected", [(name, expected) for name, _body, expected in CASES], ids=[case[0] for case in CASES])
def test_rule(case_findings, name: str, expected: str) -> None:
    messages = [row["message"] for row in case_findings[name]]

    if expected:
        assert len(messages) == 1 and expected in messages[0], messages
    else:
        assert messages == []


@pytest.fixture(scope="module")
def cover_findings(tooling, tmp_path_factory) -> dict[str, list[dict[str, str]]]:
    root = tmp_path_factory.mktemp("entity-cover")
    # Exports are visible to the whole program, so every case needs a name of its own
    sources = {f"Server/{name}.cpp": f'#include "Cover.h"\n{body.replace(" Run(", f" Run_{name}(")}\n' for name, body, _expected in COVER_CASES}
    write_tree(root, {"Server/Cover.h": COVER_HEADER, **sources})
    code, rows = run_audit(root)
    assert code == 1
    result: dict[str, list[dict[str, str]]] = {name: [] for name, _body, _expected in COVER_CASES}

    for row in rows:
        result[Path(row["path"]).stem].append(row)

    return result


@pytest.mark.parametrize("name, expected", [(name, expected) for name, _body, expected in COVER_CASES], ids=[case[0] for case in COVER_CASES])
def test_cover_rule(cover_findings, name: str, expected: str) -> None:
    messages = [row["message"] for row in cover_findings[name]]

    if expected:
        assert len(messages) == 1 and expected in messages[0], messages
    else:
        assert messages == []


def test_marks_are_checked_against_bodies(tooling, tmp_path) -> None:
    write_tree(tmp_path, {"Server/Marks.h": MARKS_HEADER, "Server/Marks.cpp": MARKS_SOURCE})
    code, rows = run_audit(tmp_path)
    assert code == 1
    assert sorted((row["rule"], row["code"]) for row in rows) == [
        ("MissingRunsScriptsMark", "Marks::Overridden"), ("MissingRunsScriptsMark", "Marks::Unmarked"),
        ("RedundantRunsScriptsMark", "Marks::NoLongerNeeded"),
    ]


def test_apply_writes_marks(tooling, tmp_path) -> None:
    write_tree(tmp_path, {"Server/Marks.h": MARKS_HEADER, "Server/Marks.cpp": MARKS_SOURCE})
    code, _rows = run_audit(tmp_path, "--mode", "apply")
    assert code == 0
    header = (tmp_path / "Engine/Source/Server/Marks.h").read_text(encoding="utf-8")
    assert "    FO_LTA_RUNS_SCRIPTS void Unmarked(int first);" in header
    assert "    void NoLongerNeeded();" in header
    assert "    FO_LTA_RUNS_SCRIPTS virtual void Overridden();" in header
    assert "    void Overridden() override;" in header
    assert run_audit(tmp_path)[0] == 0


def test_redundant_mark_is_a_note_while_a_backend_is_not_built(tooling, tmp_path) -> None:
    write_tree(tmp_path, {"Server/Marks.h": MARKS_HEADER, "Server/Marks.cpp": MARKS_SOURCE.replace("void Marks::Unmarked(int first) { Scripts(); }", "")})
    unbuilt = tmp_path / "Engine/Source/Scripting/Unbuilt/Unit.cpp"
    unbuilt.parent.mkdir(parents=True)
    unbuilt.write_text('#include "ServerEntity.h"\n', encoding="utf-8")
    assert run_audit(tmp_path, "--mode", "apply")[0] == 0
    assert "    FO_LTA_RUNS_SCRIPTS void NoLongerNeeded();" in (tmp_path / "Engine/Source/Server/Marks.h").read_text(encoding="utf-8")
    code, rows = run_audit(tmp_path)
    assert code == 0
    assert [(row["severity"], row["rule"], row["code"]) for row in rows] == [("info", "RedundantRunsScriptsMark", "Marks::NoLongerNeeded")]
    assert "unless Unbuilt needs it" in rows[0]["message"]


def test_template_marks_are_written_by_hand(tooling, tmp_path, capsys) -> None:
    header = '#pragma once\n#include "ServerEntity.h"\ntemplate<typename T> {mark}void Visit(T value) {{ Scripts(); }}\n'
    write_tree(tmp_path, {"Server/Visit.h": header.format(mark=""), "Server/Visit.cpp": '#include "Visit.h"\nstatic void Run() { Visit(1); }\n'})
    assert run_audit(tmp_path, "--mode", "apply")[0] == 2
    assert "Engine/Source/Server/Visit.h:3: Visit" in capsys.readouterr().err
    assert (tmp_path / "Engine/Source/Server/Visit.h").read_text(encoding="utf-8") == header.format(mark="")
    (tmp_path / "Engine/Source/Server/Visit.h").write_text(header.format(mark="FO_LTA_RUNS_SCRIPTS "), encoding="utf-8")
    assert run_audit(tmp_path)[0] == 0


def test_partial_run_trusts_marks(tooling, tmp_path) -> None:
    user = '#include "Marks.h"\nstatic void Run(ptr<Critter> cr, Marks& marks) { marks.Marked(); cr->Move(); }\n'
    write_tree(tmp_path, {"Server/Marks.h": MARKS_HEADER, "Server/Marks.cpp": MARKS_SOURCE, "Server/User.cpp": user})
    code, rows = run_audit(tmp_path, "--unit-pattern", "User")
    assert code == 1
    assert [row["rule"] for row in rows] == ["UncheckedEntityAfterScripts"]


def test_self_check_reports_unneeded_checks(tooling, tmp_path) -> None:
    body = """
    #include "ServerEntity.h"
    static void Needed(ptr<Critter> cr) { Scripts(); if (cr->IsDestroyed()) { return; } cr->Move(); }
    static int Unneeded(ptr<Map> map) { Scripts(); if (map->IsDestroyed()) { return 0; } return map->GetSize(); }
    """
    write_tree(tmp_path, {"Server/Checks.cpp": textwrap.dedent(body)})
    assert run_audit(tmp_path)[0] == 0
    code, rows = run_audit(tmp_path, "--self-check", report_name="report-self-check.tsv")
    assert code == 1
    assert [row["rule"] for row in rows] == ["UnnoticedCheckRemoval"]
    assert rows[0]["code"].startswith("Unneeded: ")
    baseline = tmp_path / "Engine/BuildTools/audit_baselines/entity-lifetime-self-check.tsv"
    baseline.parent.mkdir(parents=True)
    accepted = f"Source/Server/Checks.cpp\tUnnoticedCheckRemoval\t{rows[0]['code']}\tthe caller relies on the early return\n"
    baseline.write_text(f"path\trule\tcode\treason\n{accepted}", encoding="utf-8")
    assert run_audit(tmp_path, "--self-check")[0] == 0


def test_baseline_rows_of_unread_files_are_not_stale(tooling, tmp_path) -> None:
    write_tree(tmp_path, {"Server/First.cpp": '#include "ServerEntity.h"\n', "Server/Second.cpp": '#include "ServerEntity.h"\n'})
    baseline = tmp_path / "Engine/BuildTools/audit_baselines/entity-lifetime-self-check.tsv"
    baseline.parent.mkdir(parents=True)
    baseline.write_text("path\trule\tcode\treason\nSource/Server/Second.cpp\tUnnoticedCheckRemoval\tRun: check\tkept on purpose\n", encoding="utf-8")
    assert run_audit(tmp_path, "--self-check", "--unit-pattern", "First")[0] == 0
    assert run_audit(tmp_path, "--self-check")[0] == 1


def test_ordinary_findings_fail_a_self_check_run(tooling, tmp_path) -> None:
    write_tree(tmp_path, {"Server/Use.cpp": '#include "ServerEntity.h"\nstatic void Run(ptr<Critter> cr) { Scripts(); cr->Move(); }\n'})
    code, rows = run_audit(tmp_path, "--self-check")
    assert code == 1
    assert [row["rule"] for row in rows] == ["UncheckedEntityAfterScripts"]


def test_parse_error_fails(tooling, tmp_path, capsys) -> None:
    write_tree(tmp_path, {"Server/Broken.cpp": '#include "ServerEntity.h"\nstatic void Run() { Missing(); }\n'})
    assert run_audit(tmp_path)[0] == 2
    assert "Unable to parse 1 of 1 files" in capsys.readouterr().err


def test_source_without_compile_command_fails(tooling, tmp_path, capsys) -> None:
    write_tree(tmp_path, {"Server/Known.cpp": '#include "ServerEntity.h"\n'})
    (tmp_path / "Engine/Source/Server/Forgotten.cpp").write_text('#include "ServerEntity.h"\n', encoding="utf-8")
    assert run_audit(tmp_path)[0] == 2
    assert "Forgotten.cpp" in capsys.readouterr().err


def test_directory_links_do_not_hide_sources(tooling, tmp_path) -> None:
    body = '#include "ServerEntity.h"\nstatic void Run(ptr<Critter> cr) { Scripts(); cr->Move(); }\n'
    write_tree(tmp_path, {"Server/Linked.cpp": body})
    link = tmp_path / "linked"

    if os.name == "nt":
        subprocess.run(["cmd", "/c", "mklink", "/J", str(link), str(tmp_path / "Engine")], check=True, capture_output=True)
    else:
        link.symlink_to(tmp_path / "Engine", target_is_directory=True)

    database = tmp_path / "compile_commands.json"
    commands = json.loads(database.read_text(encoding="utf-8"))

    for command in commands:
        command["file"] = command["file"].replace(str(tmp_path / "Engine"), str(link))
        command["arguments"] = [item.replace(str(tmp_path / "Engine"), str(link)) for item in command["arguments"]]

    database.write_text(json.dumps(commands), encoding="utf-8")
    code, rows = run_audit(tmp_path)
    assert code == 1
    assert [(row["path"], row["rule"]) for row in rows] == [("Engine/Source/Server/Linked.cpp", "UncheckedEntityAfterScripts")]


def test_missing_tooling_skips_unless_required(tmp_path, monkeypatch, capsys) -> None:
    write_tree(tmp_path, {"Server/Known.cpp": '#include "ServerEntity.h"\n'})
    monkeypatch.setattr(entity_lifetime, "require_bindings", lambda: None)
    arguments = [
        "entity-lifetime", "--root", str(tmp_path), "--engine-root", str(tmp_path / "Engine"), "--compilation-database", str(tmp_path),
        "--libclang", str(tmp_path / "missing.so"),
    ]
    assert cli.run(arguments) == 0
    assert "skipped" in capsys.readouterr().out
    assert cli.run([*arguments, "--require-tooling"]) == 2


def test_units_are_chosen_by_what_they_can_hold(tmp_path) -> None:
    write_tree(tmp_path, {
        "Common/Entity.h": '#include "Base.h"\n', "Common/UsesEntity.cpp": '#include "Entity.h"\n', "Common/Plain.cpp": '#include "Base.h"\n',
        "Common/Generated.template.cpp": '#include "Entity.h"\n', "Server/Any.cpp": "", "Client/View.cpp": '#include "Entity.h"\n',
        "Scripting/ServerItemScriptMethods.cpp": "", "Scripting/ClientItemScriptMethods.cpp": "", "Scripting/Managed/Backend.cpp": "",
        "Applications/ServerApp.cpp": '#include "ServerEntity.h"\n', "Tests/Test_Server.cpp": '#include "ServerEntity.h"\n',
    })
    (tmp_path / "SourceExt").mkdir()
    (tmp_path / "SourceExt/Extension.cpp").write_text('#include "ServerEntity.h"\n', encoding="utf-8")
    (tmp_path / "SourceExt/Other.cpp").write_text('#include "Base.h"\n', encoding="utf-8")
    context = build_context(
        "entity-lifetime", root=tmp_path, scopes=["Engine/Source", "SourceExt"], excludes=[], baselines=[], config_path=None,
        use_engine_baseline=False, engine_root=tmp_path / "Engine",
    )
    assert sorted(path.name for path in entity_lifetime.select_units(context)) == [
        "Any.cpp", "Backend.cpp", "Extension.cpp", "ServerApp.cpp", "ServerItemScriptMethods.cpp", "UsesEntity.cpp",
    ]


def test_unbuilt_backend_is_dropped_only_as_a_whole(tmp_path) -> None:
    write_tree(tmp_path, {"Server/Any.cpp": "", "Scripting/Managed/A.cpp": "", "Scripting/Managed/B.cpp": "", "Scripting/Native/C.cpp": ""})
    context = build_context(
        "entity-lifetime", root=tmp_path, scopes=[], excludes=[], baselines=[], config_path=None, use_engine_baseline=False,
        engine_root=tmp_path / "Engine",
    )
    units = entity_lifetime.select_units(context)
    commands = {key: value for key, value in entity_lifetime.load_commands(tmp_path).items() if not key.endswith(("b.cpp", "B.cpp", "c.cpp", "C.cpp"))}
    kept, unbuilt = entity_lifetime.without_unbuilt_units(context, units, commands)
    assert sorted(path.name for path in kept) == ["A.cpp", "Any.cpp", "B.cpp"]
    assert unbuilt == ["Native"]


@pytest.mark.parametrize("platform, expected", [("win32", ["ServerServiceApp.cpp"]), ("linux", [])])
def test_foreign_application_is_not_required(tmp_path, monkeypatch, platform: str, expected: list[str]) -> None:
    write_tree(tmp_path, {"Applications/ServerServiceApp.cpp": '#include "ServerEntity.h"\n'})
    context = build_context(
        "entity-lifetime", root=tmp_path, scopes=[], excludes=[], baselines=[], config_path=None, use_engine_baseline=False,
        engine_root=tmp_path / "Engine",
    )
    units = entity_lifetime.select_units(context)
    monkeypatch.setattr(entity_lifetime.sys, "platform", platform)
    kept, unbuilt = entity_lifetime.without_unbuilt_units(context, units, {})
    assert [path.name for path in kept] == expected
    assert unbuilt == []


def test_database_command_of_the_wanted_configuration_wins(tmp_path) -> None:
    source = tmp_path / "Unit.cpp"
    entries = [
        {"directory": str(tmp_path), "file": str(source), "command": f"clang++ -DFO_CONFIG=\\\"{name}\\\" -MF x.d -o {name}/Unit.o -c {source.as_posix()}"}
        for name in ("Debug", "RelWithDebInfo", "Release")
    ]
    (tmp_path / "compile_commands.json").write_text(json.dumps(entries), encoding="utf-8")
    (command,) = entity_lifetime.load_commands(tmp_path).values()
    assert command.arguments == (f"-working-directory={tmp_path}", '-DFO_CONFIG="RelWithDebInfo"', "-w", "-DFO_LTA_ENABLED")


def test_visual_studio_projects_replace_the_database(tmp_path) -> None:
    (tmp_path / "Lib.vcxproj").write_text(textwrap.dedent("""\
        <?xml version="1.0" encoding="utf-8"?>
        <Project xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
          <ItemDefinitionGroup Condition="'$(Configuration)|$(Platform)'=='Debug|x64'"><ClCompile>
            <PreprocessorDefinitions>WRONG;%(PreprocessorDefinitions)</PreprocessorDefinitions></ClCompile></ItemDefinitionGroup>
          <ItemDefinitionGroup Condition="'$(Configuration)|$(Platform)'=='RelWithDebInfo|x64'"><ClCompile>
            <AdditionalIncludeDirectories>C:/first;C:/second;%(AdditionalIncludeDirectories)</AdditionalIncludeDirectories>
            <AdditionalOptions>%(AdditionalOptions) /external:I "C:/system"</AdditionalOptions>
            <PreprocessorDefinitions>FO_SERVER=1;%(PreprocessorDefinitions)</PreprocessorDefinitions></ClCompile></ItemDefinitionGroup>
          <ItemGroup><ClCompile Include="Unit.cpp" /></ItemGroup>
        </Project>
        """), encoding="utf-8")
    (command,) = entity_lifetime.load_commands(tmp_path).values()
    assert command.source.name == "Unit.cpp"
    assert {"--driver-mode=cl", "/IC:/first", "/IC:/second", "-imsvcC:/system", "/DFO_SERVER=1", "/DFO_LTA_ENABLED"} <= set(command.arguments)
    assert not any("WRONG" in argument for argument in command.arguments)


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-q"]))
