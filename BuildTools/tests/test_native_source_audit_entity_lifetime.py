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
from typing import Collection

import pytest


BUILDTOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BUILDTOOLS))
from native_source_audit import cli, entity_lifetime  # noqa: E402
from native_source_audit.clang_support import ToolMissing  # noqa: E402
from native_source_audit.common import build_context  # noqa: E402


ESSENTIALS = r'''
#pragma once
template<typename T> struct nptr;
template<typename T> struct shared_ptr;
template<typename T> struct ptr
{
    ptr(T* value);
    template<typename U> ptr(shared_ptr<U>& owner);
    T* operator->() const;
    T& operator*() const;
    ptr<T> hold_ref() const;
    T* get() const;
    template<typename U> nptr<U> dyn_cast() const;
};
template<typename T> struct nptr
{
    nptr();
    nptr(T* value);
    nptr(ptr<T> value);
    template<typename U> nptr(nptr<U> value) : nptr(value.get()) { }
    T* get() const;
    T* operator->() const;
    explicit operator bool() const;
    bool operator==(const nptr<T>& other) const;
    ptr<T> take_not_null() const;
    template<typename U> nptr<U> dyn_cast() const;
};
template<typename T> struct vector
{
    T* begin() const;
    T* end() const;
    T& operator[](int index) const;
    bool empty() const;
    void clear();
    void swap(vector& other);
    template<typename... Args> T& emplace_back(Args... args) { return *begin(); }
};
template<typename F> struct function;
template<typename R, typename... Args> struct function<R(Args...)>
{
    function();
    template<typename T> requires (!__is_same(__remove_cvref(T), function)) function(T&& callable) { }
    R operator()(Args... args) const;
    explicit operator bool() const;
};
template<typename F> struct scope_exit
{
    explicit scope_exit(F callable) noexcept { }
    ~scope_exit() { }
};
template<typename F> struct scope_fail
{
    explicit scope_fail(F callable) noexcept { }
    ~scope_fail() { }
    void release() { }
};
template<typename T> vector<T> copy_hold_ref(const vector<T>& values);
template<typename T> T move(T value);
template<typename T> ptr<T> make_refcounted();
[[noreturn]] void report_and_exit(const char* message);
template<typename T> struct Subscriber
{
    virtual ~Subscriber() = default;
    virtual void OnEvent(T value) = 0;
};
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
#define FO_LTA_BEFORE_DESTRUCTION [[clang::annotate("fo::before_destruction")]]
#define FO_LTA_ENTITY_STORAGE [[clang::annotate("fo::entity_storage")]]
#define FO_LTA_TRUSTED(assumption, print) [[clang::annotate("fo::trusted:" #assumption ":" print)]]
#else
#error The audit must define FO_LTA_ENABLED
#endif
#define FO_SCRIPT_API
#define FO_DEFERRED
class FO_LTA_ENTITY_STORAGE Entity
{
public:
    bool IsDestroyed() const noexcept { return false; }
    bool IsDestroying() const noexcept;
    void MarkAsDestroying() noexcept;
    void MarkAsDestroyed() noexcept { }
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
    void Update() { _size++; }
    void Forward() { Update(); }
    int GetKind() const { return 1; }
    int GetSize() const { return _size; }
    void SetSize(int size) { _size = size; }
    FO_LTA_ACCEPTS_DESTROYED int GetLastSize() const { return IsDestroyed() ? 0 : _size; }
    int GetSizeElsewhere() const;
    vector<ptr<Critter>> GetCritters() const;
    int _size {};
};
class Critter : public Entity
{
public:
    void Move() { _steps++; }
    nptr<Map> GetMap() const;
    int _steps {};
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
    void Tick() { _ticks++; }
    nptr<Critter> FindCritter(int id);
    int _ticks {};
};
void Quiet(ptr<Critter> cr);
void Tolerant(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr);
FO_LTA_RUNS_SCRIPTS void Scripts();
inline void ForEach(FO_LTA_NO_SCRIPTS const function<void(int)>& callback) { callback(1); }
inline thread_local function<void()> Posted {};
inline void Post(function<void()> callback) { Posted = callback; }
const function<void(int)>& GetCallback();
class WorldChangeBan
{
public:
    WorldChangeBan();
    ~WorldChangeBan();
};
struct Search
{
    FO_LTA_NO_SCRIPTS function<void(int)> Check;
};
inline void Find(const Search& search) { search.Check(1); }
'''

# Functions of this header that no test file defines: nobody knows what they do, which is what the tests want of them
UNREAD = {
    "Critter::GetMap", "Entity::IsDestroying", "Entity::MarkAsDestroying", "EntityEventWrapper::Fire", "GetCallback", "Map::GetCritters", "Map::GetSizeElsewhere",
    "Quiet", "Server::FindCritter", "Tolerant",
}

FINISH = "static void Finish(ptr<Critter> cr) { cr->MarkAsDestroyed(); }\n"
END_ALL = "for (ptr<Critter> cr : all) { cr->MarkAsDestroyed(); }"
MOVE_ALL = "for (ptr<Critter> each : all) { each->Move(); }"

# Name of the case, functions of its file, text that the only expected finding must contain (empty for a clean file)
CASES = [
    ("event", "static void Run(ptr<Engine> engine, ptr<Critter> cr) { engine->OnEvent.Fire(cr); cr->Move(); }", "cr may be destroyed"),
    ("checked", "static void Run(ptr<Engine> engine, ptr<Critter> cr) { engine->OnEvent.Fire(cr); if (cr->IsDestroyed()) { return; } cr->Move(); }", ""),
    ("checked_destroying", "static void Run(ptr<Critter> cr) { Scripts(); if (!cr->IsDestroying()) { cr->Move(); } }", ""),
    ("check_before_launch", "static void Run(ptr<Critter> cr) { if (cr->IsDestroyed()) { return; } Scripts(); cr->Move(); }", "cr may be destroyed"),
    ("constrained_parameter", "template<typename T> concept Any = true; static void Run(Any auto flag, ptr<Critter> cr) { Scripts(); cr->Move(); } static void Use(ptr<Critter> cr) { Run(1, cr); }", "cr may be destroyed"),
    ("template_that_nobody_uses", "template<typename T> static void Run(T flag, ptr<Critter> cr) { Scripts(); cr->Move(); }", ""),
    ("one_branch", "static void Run(ptr<Critter> cr, bool flag) { if (flag) { Scripts(); } cr->Move(); }", "cr may be destroyed"),
    ("branch_that_leaves", "static void Run(ptr<Critter> cr, bool flag) { if (flag) { Scripts(); return; } cr->Move(); }", ""),
    ("data", "static int Run(ptr<Map> map) { Scripts(); map->SetSize(1); return map->GetSize(); }", "Map::SetSize"),
    ("no_data", "static int Run(ptr<Map> map) { Scripts(); return map->GetKind(); }", ""),
    ("tolerant_method", "static int Run(ptr<Map> map) { Scripts(); return map->GetLastSize(); }", ""),
    ("tolerant_method_body", "class Zone : public Map { public: FO_LTA_ACCEPTS_DESTROYED void Grow() { Update(); } };", "FO_LTA_ACCEPTS_DESTROYED"),
    ("unseen_method", "static int Run(ptr<Map> map) { Scripts(); return map->GetSizeElsewhere(); }", "Map::GetSizeElsewhere"),
    ("method_chain", "static void Run(ptr<Map> map) { Scripts(); map->Forward(); }", "Map::Forward"),
    ("argument", "static void Run(ptr<Critter> cr) { Scripts(); Quiet(cr); }", "argument 1 of Quiet"),
    ("tolerant_argument", "static void Run(ptr<Critter> cr) { Scripts(); Tolerant(cr); }", ""),
    ("tolerant_parameter", "static void Run(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr) { cr->Move(); }", "FO_LTA_ACCEPTS_DESTROYED"),
    ("event_argument", "static void Run(ptr<Engine> engine, ptr<Critter> cr) { Scripts(); if (!engine->IsDestroyed()) { engine->OnEvent.Fire(cr); } }", ""),
    ("event_owner", "static void Run(ptr<Critter> cr) { Scripts(); cr->OnMove.Fire(1); }", "field OnMove"),
    ("session_object", "static void Run(ptr<Server> server) { Scripts(); server->Tick(); }", ""),
    ("returned", "static ptr<Critter> Run(ptr<Critter> cr) { Scripts(); return cr; }", "return to the caller"),
    ("alias", "static void Run(ptr<Critter> cr) { ptr<Critter> held {cr.hold_ref()}; Scripts(); if (cr->IsDestroyed()) { return; } held->Move(); }", ""),
    ("reassigned", "static void Run(ptr<Server> server, nptr<Critter> cr) { Scripts(); cr = server->FindCritter(1); if (cr) { cr->Move(); } }", ""),
    ("null_branch", "static void Run(nptr<Critter> cr) { if (cr) { return; } Scripts(); Quiet(cr.take_not_null()); }", ""),
    ("loop", "static void Run(ptr<Map> map, int count) { for (int i = 0; i < count; i++) { map->Update(); Scripts(); } }", "map may be destroyed"),
    ("loop_checked", "static void Run(ptr<Map> map, int count) { for (int i = 0; i < count && !map->IsDestroyed(); i++) { map->Update(); Scripts(); } }", ""),
    ("range", "static void Run(ptr<Map> map) { for (ptr<Critter> cr : copy_hold_ref(map->GetCritters())) { cr->Move(); Scripts(); } }", "cr may be destroyed"),
    ("range_checked", "static void Run(ptr<Map> map) { for (ptr<Critter> cr : copy_hold_ref(map->GetCritters())) { if (cr->IsDestroyed()) { continue; } cr->Move(); Scripts(); } }", ""),
    ("list_argument", "static void Take(vector<ptr<Critter>> all) { }\nstatic void Run(ptr<Map> map) { vector<ptr<Critter>> all {map->GetCritters()}; Scripts(); Take(all); }", "an element of all"),
    ("found_again", "static void Run(ptr<Server> server, ptr<Critter> cr) { Scripts(); if (server->FindCritter(1) == cr) { cr->Move(); } }", ""),
    ("found_before", "static void Run(ptr<Server> server, ptr<Critter> cr) { nptr<Critter> found {server->FindCritter(1)}; Scripts(); if (found == cr) { cr->Move(); } }", "cr may be destroyed"),
    ("list_kept", "static void Run(ptr<Map> map) { vector<ptr<Critter>> all {map->GetCritters()}; Scripts(); all[0]->Move(); }", "an element of all"),
    ("strong_assert", "static void Run(ptr<Critter> cr) { Scripts(); if (!(!cr->IsDestroyed())) { report_and_exit(\"\"); } }", "FO_STRONG_ASSERT"),
    ("catch_block", "static void Run(ptr<Critter> cr) { try { Scripts(); } catch (...) { cr->Move(); } }", "Scripts at line 2"),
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
    ("ban", "static void Run(ptr<Critter> cr, const function<void()>& callback) { WorldChangeBan ban {}; callback(); Scripts(); cr->Move(); }", ""),
    ("ban_ended", "static void Run(ptr<Critter> cr) { { WorldChangeBan ban {}; Scripts(); } Scripts(); cr->Move(); }", "cr may be destroyed"),
    ("launch_before_ban", "static void Run(ptr<Critter> cr) { Scripts(); WorldChangeBan ban {}; cr->Move(); }", "cr may be destroyed"),
    ("banned_callback", "static void Run() { ForEach([&](int) { WorldChangeBan ban {}; Scripts(); }); }", ""),
    ("banned_helper", "static void Helper() { WorldChangeBan ban {}; Scripts(); }\nstatic void Run(ptr<Critter> cr) { Helper(); cr->Move(); }", ""),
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
    ("strong_assert_of_two", "static void Run(nptr<Critter> cr) { Scripts(); if (!(cr && !cr->IsDestroyed())) { report_and_exit(\"\"); } }", "FO_STRONG_ASSERT"),
    ("access_question", "void ValidateEntityAccess(FO_LTA_ACCEPTS_DESTROYED nptr<const Entity> entity);\nstatic void Run(ptr<Critter> cr) { Scripts(); ValidateEntityAccess(cr.get()); cr->Move(); }", ""),
    ("access_question_of_lock_only", "static void Run(ptr<Critter> cr) { Scripts(); cr->ValidateAccess(); cr->Move(); }", "cr may be destroyed"),
    ("export_argument", "FO_SCRIPT_API static void Run(ptr<Critter> self, ptr<Critter> other) { other->Move(); }", ""),
    ("export_argument_of_any_kind", "///@ ExportMethod AllowDestroyedEntityArgs\nFO_SCRIPT_API static void Run(ptr<Critter> self, ptr<Critter> other) { other->Move(); }", "other"),
    # What ends a life without any script
    ("ended", "static void Run(ptr<Critter> cr) { cr->MarkAsDestroyed(); cr->Move(); }", "cr may be destroyed"),
    ("ended_by_owner", "static void Run(ptr<Critter> cr) { cr->MarkAsDestroying(); cr->Move(); cr->MarkAsDestroyed(); cr->Move(); }", "cr may be destroyed"),
    ("ended_under_ban", "static void Run(ptr<Critter> cr) { WorldChangeBan ban {}; cr->MarkAsDestroyed(); cr->Move(); }", "cr may be destroyed"),
    ("ended_in_callee", f"{FINISH}static void Run(ptr<Critter> cr) {{ cr->MarkAsDestroying(); Finish(cr); cr->Move(); }}", "cr may be destroyed"),
    ("ended_in_callee_with_scripts", "static void Finish(ptr<Critter> cr) { Scripts(); cr->MarkAsDestroyed(); }\nstatic void Run(ptr<Critter> cr) { cr->MarkAsDestroying(); Finish(cr); cr->Move(); }", "cr may be destroyed"),
    ("ended_in_callee_sometimes", "static void Finish(ptr<Critter> cr, bool now) { if (now) { cr->MarkAsDestroyed(); } }\nstatic void Run(ptr<Critter> cr) { Finish(cr, false); cr->Move(); }", "cr may be destroyed"),
    ("ended_in_callee_that_throws", "static void Finish(ptr<Critter> cr, bool now) { if (now) { cr->MarkAsDestroyed(); throw 1; } }\nstatic void Run(ptr<Critter> cr) { Finish(cr, false); cr->Move(); }", ""),
    ("ended_list_in_callee", f"static void Finish(vector<ptr<Critter>> all) {{ {END_ALL} }}\nstatic void Run(vector<ptr<Critter>> all) {{ Finish(all); {MOVE_ALL} }}", "each may be destroyed"),
    ("ended_receiver", "class Zone : public Map { public: void Close() { MarkAsDestroyed(); } void Reopen() { Close(); Update(); } };", "this may be destroyed"),
    ("ended_then_asked", f"{FINISH}static void Run(ptr<Critter> cr, ptr<Critter> other) {{ Finish(other); if (cr->IsDestroyed()) {{ return; }} cr->Move(); }}", ""),
    ("ended_then_asserted", "static void Run(ptr<Critter> cr) { cr->MarkAsDestroyed(); if (!(!cr->IsDestroyed())) { report_and_exit(\"\"); } }", "FO_STRONG_ASSERT"),
    ("ended_in_try_block", f"{FINISH}static void Run(ptr<Critter> cr) {{ try {{ Finish(cr); }} catch (...) {{ cr->Move(); }} }}", "Finish at line 3"),
    ("ended_in_guard", "static void Run(ptr<Critter> cr) { { scope_exit done {[&]() { cr->MarkAsDestroyed(); }}; } cr->Move(); }", "cr may be destroyed"),
    ("ended_after_failure", "static void Run(ptr<Critter> cr) { { scope_fail undo {[&]() { cr->MarkAsDestroyed(); }}; Quiet(cr); } cr->Move(); }", ""),
    ("used_after_failure", "static void Run(ptr<Critter> cr) { scope_fail undo {[&]() { cr->Move(); }}; Scripts(); }", "cr may be destroyed"),
    # The same entity under another name, or without any
    ("ended_as_another", "static void Run(ptr<Critter> cr, ptr<Critter> other) { other->MarkAsDestroyed(); cr->Move(); }", "cr may be destroyed"),
    ("ended_as_base", "static void Run(ptr<Critter> cr, ptr<Entity> other) { other->MarkAsDestroyed(); cr->Move(); }", "cr may be destroyed"),
    ("ended_other_class", "static void Run(ptr<Map> map, ptr<Critter> cr) { cr->MarkAsDestroyed(); map->Update(); }", ""),
    ("ended_other_list", f"static void Run(vector<ptr<Map>> all, ptr<Critter> cr) {{ cr->MarkAsDestroyed(); for (ptr<Map> map : all) {{ map->Update(); }} }}", ""),
    ("ended_other_while_destroying", "static void Run(ptr<Critter> cr, ptr<Critter> other) { cr->MarkAsDestroying(); other->MarkAsDestroyed(); cr->Move(); }", ""),
    ("ended_without_name", f"{FINISH}static void Run(ptr<Map> map, ptr<Critter> cr) {{ Finish(map->GetCritters()[0]); cr->Move(); }}", "cr may be destroyed"),
    ("ended_other_without_name", f"{FINISH}static void Run(ptr<Map> map) {{ Finish(map->GetCritters()[0]); map->Update(); }}", ""),
    ("ended_without_name_in_callee", f"{FINISH}static void Purge(ptr<Map> map) {{ Finish(map->GetCritters()[0]); }}\nstatic void Run(ptr<Map> map, ptr<Critter> cr) {{ Purge(map); cr->Move(); }}", "cr may be destroyed"),
    ("ended_found_in_callee", "static void Purge(ptr<Map> map) { for (ptr<Critter> cr : map->GetCritters()) { cr->MarkAsDestroyed(); } }\nstatic void Run(ptr<Map> map, ptr<Critter> cr) { Purge(map); map->Update(); cr->Move(); }", "cr may be destroyed"),
    # A list names each of its entities once
    ("ended_one_by_one", "static void Run(vector<ptr<Critter>> all) { for (ptr<Critter> cr : all) { cr->Move(); cr->MarkAsDestroyed(); } }", ""),
    ("ended_one_by_one_again", "static void Run(ptr<Map> map, int count) { for (int i = 0; i < count; i++) { for (ptr<Critter> cr : map->GetCritters()) { cr->Move(); cr->MarkAsDestroyed(); } } }", ""),
    ("ended_all_before_use", f"static void Run(vector<ptr<Critter>> all) {{ {END_ALL} {MOVE_ALL} }}", "each may be destroyed"),
    ("ended_in_loop_of_another", "static void Run(ptr<Critter> cr, vector<ptr<Critter>> all) { for (ptr<Critter> each : all) { cr->Move(); each->MarkAsDestroyed(); } }", "cr may be destroyed"),
    ("ended_in_other_list", f"static void Run(vector<ptr<Critter>> all, vector<ptr<Critter>> others) {{ for (ptr<Critter> cr : others) {{ cr->MarkAsDestroyed(); }} {MOVE_ALL} }}", "each may be destroyed"),
    # Places that promise nothing about what they keep
    ("field", "class Den : public Entity { public: void Feed() { if (_guest) { _guest->Move(); } } nptr<Critter> _guest {}; };", "field _guest"),
    ("field_checked", "class Cave : public Entity { public: void Feed() { nptr<Critter> cr {_guest}; if (cr && !cr->IsDestroyed()) { cr->Move(); } } nptr<Critter> _guest {}; };", ""),
    ("field_list", "class Nest : public Entity { public: void Feed() { for (ptr<Critter> cr : _guests) { cr->Move(); } } vector<ptr<Critter>> _guests {}; };", "field _guests"),
    ("field_copied", "class Barn : public Entity { public: void Feed() { vector<ptr<Critter>> all {copy_hold_ref(_guests)}; all[0]->Move(); } vector<ptr<Critter>> _guests {}; };", "field _guests"),
    ("field_handed_out", "class Hut : public Entity { public: nptr<Critter> GetGuest() const { return _guest; } nptr<Critter> _guest {}; };\nstatic void Run(ptr<Hut> den) { nptr<Critter> cr {den->GetGuest()}; if (cr) { cr->Move(); } }", "the result of Hut::GetGuest"),
    ("field_handed_out_checked", "class Camp : public Entity { public: nptr<Critter> GetGuest() const { if (_guest && _guest->IsDestroyed()) { return nptr<Critter> {}; } return _guest; } nptr<Critter> _guest {}; };\nstatic void Run(ptr<Camp> den) { nptr<Critter> cr {den->GetGuest()}; if (cr) { cr->Move(); } }", "the result of Camp::GetGuest"),
    ("field_handed_out_by_name", "class Loft : public Entity { public: nptr<Critter> GetGuest() const { nptr<Critter> cr {_guest}; if (cr && cr->IsDestroyed()) { return nptr<Critter> {}; } return cr; } nptr<Critter> _guest {}; };\n"
                                 "static void Run(ptr<Loft> den) { nptr<Critter> cr {den->GetGuest()}; if (cr) { cr->Move(); } }", ""),
    ("field_of_record", "struct Trace { nptr<Critter> Hit; };\nTrace Shoot();\nstatic void Run() { Trace trace {Shoot()}; if (trace.Hit) { trace.Hit->Move(); } }", "field Hit"),
    ("field_of_own_record", "struct Trace { nptr<Critter> Hit; };\nstatic void Run(ptr<Critter> cr) { Trace trace {cr}; if (trace.Hit) { trace.Hit->Move(); } }", ""),
    ("raw_pointer", "static void Run(void* value) { ptr<Critter> cr {reinterpret_cast<Critter*>(value)}; cr->Move(); }", "raw cast"),
    ("raw_pointer_to_session_object", "static void Run(void* value) { ptr<Server> server {reinterpret_cast<Server*>(value)}; server->Tick(); }", ""),
    ("field_handed_out_without_name", "class Bunk : public Entity { public: nptr<Critter> GetGuest() const { return _guest; } nptr<Critter> _guest {}; };\nstatic void Run(ptr<Bunk> bunk) { bunk->GetGuest()->Move(); }", "GetGuest comes from the result of Bunk::GetGuest"),
    # What callbacks get
    ("callback_gets_checked", "static void Each(const function<void(ptr<Critter>)>& callback, ptr<Critter> cr) { callback(cr); }", ""),
    ("callback_gets_unchecked", "class Shed : public Entity { public: void Each(FO_LTA_NO_SCRIPTS const function<void(ptr<Critter>)>& callback) { for (ptr<Critter> cr : _guests) { callback(cr); } } vector<ptr<Critter>> _guests {}; };\nstatic void Run(ptr<Shed> den) { den->Each([](ptr<Critter> cr) { cr->Move(); }); }", "field _guests"),
    ("callback_accepts", "class Tent : public Entity { public: void Each(FO_LTA_NO_SCRIPTS FO_LTA_ACCEPTS_DESTROYED const function<void(ptr<Critter>)>& callback) { for (ptr<Critter> cr : _guests) { callback(cr); } } vector<ptr<Critter>> _guests {}; };\n"
                         "static void Run(ptr<Tent> den) { den->Each([](ptr<Critter> cr) { cr->Move(); }); }", "cr may be destroyed"),
    ("callback_accepts_and_asks", "class Yurt : public Entity { public: void Each(FO_LTA_NO_SCRIPTS FO_LTA_ACCEPTS_DESTROYED const function<void(ptr<Critter>)>& callback) { for (ptr<Critter> cr : _guests) { callback(cr); } } vector<ptr<Critter>> _guests {}; };\n"
                                  "static void Run(ptr<Yurt> den) { den->Each([](ptr<Critter> cr) { if (!cr->IsDestroyed()) { cr->Move(); } }); }", ""),
    ("callback_passed_on", "static void Each(FO_LTA_NO_SCRIPTS FO_LTA_ACCEPTS_DESTROYED const function<void(ptr<Critter>)>& callback) { }\nstatic void Run(FO_LTA_NO_SCRIPTS const function<void(ptr<Critter>)>& callback) { Each(callback); }", "callback"),
    ("suppressed", "static void Run(ptr<Critter> cr) { Scripts();\n    // FO_LTA_SUPPRESS: the handler contract forbids destruction\n    cr->Move(); }", ""),
    ("suppression_without_reason", "static void Run(ptr<Critter> cr) { Quiet(cr); // FO_LTA_SUPPRESS: ok\n}", "needs a reason"),
    ("suppression_unused", "static void Run(ptr<Critter> cr) { Quiet(cr); // FO_LTA_SUPPRESS: nothing happens here\n}", "covers no finding"),
    ("suppression_of_other_rule", "static thread_local nptr<Critter> Kept {}; // FO_LTA_SUPPRESS: nobody looks at it after the end", "has no effect on UnheldEntityReference; change the code instead and remove it"),
]

# The names of a counted handle mean something in the folder of the library only
HANDLES = r'''
#pragma once
#include "Base.h"
template<typename T> struct refcount_ptr
{
    refcount_ptr(ptr<T> value);
    refcount_ptr(const refcount_ptr& other);
    ~refcount_ptr();
    T* get() const;
    T* release_ownership();
};
'''

COVER_HEADER = r'''
#pragma once
#include "ServerEntity.h"
#include "Handles.h"
#define FO_LTA_REQUIRES_COVER [[clang::annotate("fo::requires_cover")]]
#define FO_LTA_PROVIDES_COVER __attribute__((annotate("fo::provides_cover")))
#define FO_LTA_HOLDER_COVER __attribute__((annotate("fo::holder_cover")))
#define FO_LTA_ANY_THREAD [[clang::annotate("fo::any_thread")]]
inline void ValidateEntityAccess(FO_LTA_ACCEPTS_DESTROYED nptr<const Entity> entity) { if (entity) { entity->ValidateAccess(); } }
void EnsureFreshEntitySynced(ptr<Entity> entity);
class ScopedSyncContext
{
public:
    ScopedSyncContext();
    ~ScopedSyncContext();
    void Sync(nptr<Entity> entity);
};
class FO_LTA_ENTITY_STORAGE Properties
{
public:
    Entity* GetEntity() const { return _entity; }
    FO_LTA_ANY_THREAD FO_LTA_PROVIDES_COVER Entity* _entity {};
};
class FO_LTA_ENTITY_STORAGE ItemProperties
{
public:
    int GetCount() const { ValidateEntityAccess(_propsRef->GetEntity()); return 0; }
    FO_LTA_ANY_THREAD ptr<Properties> _propsRef;
};
class Item : public Entity, public ItemProperties
{
public:
    Item();
    int GetId() const { return 0; }
};
class FO_LTA_NEVER_DESTROYED StaticItem : public Entity, public ItemProperties
{
};
class Bag : public Entity
{
public:
    FO_LTA_PROVIDES_COVER vector<ptr<Item>> GetItems() const { return _items; }
    FO_LTA_PROVIDES_COVER nptr<Item> GetFirst() const { return _items[0]; }
    nptr<Item> GetOwner() const;
    FO_LTA_PROVIDES_COVER vector<ptr<Item>> _items {};
};
FO_LTA_PROVIDES_COVER inline ptr<Item> Keep(FO_LTA_REQUIRES_COVER ptr<Item> item) { return item; }
int CountElsewhere(ptr<Item> item);
struct Choice
{
    nptr<Item> What;
    int Count;
};
'''

COVER_UNREAD = {"Bag::GetOwner"}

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
    ("requires_elsewhere", "FO_SCRIPT_API int Run(ptr<Bag> self, ptr<Item> item) { return CountElsewhere(item); }", "CountElsewhere at line"),
    ("requires_in_callback", "FO_SCRIPT_API void Run(ptr<Bag> self, ptr<Item> item) { ForEach([item](int index) { item->GetCount(); }); }", "reads item under"),
    ("requires_in_callback_marked", "FO_SCRIPT_API void Run(ptr<Bag> self, FO_LTA_REQUIRES_COVER ptr<Item> item) { ForEach([item](int index) { item->GetCount(); }); }", ""),
    ("requires_in_record", "FO_SCRIPT_API int Run(ptr<Bag> self, const Choice& choice) { return choice.What->GetCount(); }", "reads choice under"),
    ("requires_in_record_marked", "FO_SCRIPT_API int Run(ptr<Bag> self, FO_LTA_REQUIRES_COVER const Choice& choice) { return choice.What->GetCount(); }", ""),
    ("requires_output", "static void Give(ptr<Item> item, nptr<Item>& found) { found = item; }\nFO_SCRIPT_API int Run(ptr<Bag> self, ptr<Item> item) { nptr<Item> found {}; Give(item, found); return found->GetCount(); }", "reads item under"),
    ("requires_second_list", "FO_SCRIPT_API int Run(ptr<Bag> self, vector<ptr<Item>> items) { vector<ptr<Item>> some {}; for (ptr<Item> item : items) { some.emplace_back(item); } return some[0]->GetCount(); }", "reads items under"),
    ("requires_own_lock", "FO_SCRIPT_API int Run(ptr<Bag> self, ptr<Item> item) { ScopedSyncContext locks {}; locks.Sync(item.get()); return item->IsDestroyed() ? 0 : item->GetCount(); }", ""),
    ("requires_own_lock_marked", "FO_SCRIPT_API int Run(ptr<Bag> self, FO_LTA_REQUIRES_COVER ptr<Item> item) { ScopedSyncContext locks {}; locks.Sync(item.get()); return item->IsDestroyed() ? 0 : item->GetCount(); }", "never needs the lock of item"),
    ("requires_in_ban", "FO_SCRIPT_API int Run(ptr<Bag> self, ptr<Item> item) { WorldChangeBan ban {}; return item->GetCount(); }", "needs FO_LTA_REQUIRES_COVER"),
    ("provides_accessor", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self) { return self->GetFirst(); }", ""),
    ("provides_unknown", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self) { return self->GetOwner(); }", "nothing proves its cover (the result of Bag::GetOwner)"),
    ("provides_extern", "FO_SCRIPT_API extern FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self) { return self->GetOwner(); }", "Bag::GetOwner"),
    ("provides_element", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self) { for (ptr<Item> item : self->GetItems()) { return item; } return nptr<Item> {}; }", ""),
    ("provides_one_branch", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self, bool own) { return own ? self->GetFirst() : self->GetOwner(); }", "Bag::GetOwner"),
    ("provides_parameter", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Run(ptr<Bag> self, ptr<Item> item) { return item; }", "item has no FO_LTA_REQUIRES_COVER"),
    ("provides_marked_parameter", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Run(ptr<Bag> self, FO_LTA_REQUIRES_COVER ptr<Item> item) { item->GetCount(); return item; }", ""),
    ("provides_new", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Run(ptr<Bag> self) { ptr<Item> item {make_refcounted<Item>()}; return Keep(item); }", "a new entity whose lock nobody has taken"),
    ("provides_new_locked", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Run(ptr<Bag> self) { ptr<Item> item {make_refcounted<Item>()}; EnsureFreshEntitySynced(item.get()); return Keep(item); }", ""),
    ("provides_new_in_method", "FO_LTA_PROVIDES_COVER ptr<Item> Run() { ptr<Item> item {make_refcounted<Item>()}; return item; }", ""),
    ("provides_through", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER ptr<Item> Run(ptr<Bag> self) { return Keep(self->GetOwner().take_not_null()); }", "Bag::GetOwner"),
    ("provides_helper", "static nptr<Item> Pick(ptr<Bag> bag) { return bag->GetOwner(); }\nFO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self) { return Pick(self); }", "the result of Pick"),
    ("provides_helper_of_receiver", "static nptr<Item> Pick(ptr<Bag> bag) { return bag->GetFirst(); }\nFO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self) { return Pick(self); }", ""),
    ("provides_output", "static void Pick(ptr<Bag> bag, nptr<Item>& found) { found = bag->GetOwner(); }\nFO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self) { nptr<Item> found {}; Pick(self, found); return found; }", "a value that Pick assigned"),
    ("provides_output_of_receiver", "static void Pick(ptr<Bag> bag, nptr<Item>& found) { found = bag->GetFirst(); }\nFO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self) { nptr<Item> found {}; Pick(self, found); return found; }", ""),
    ("provides_record", "static Choice Pick(ptr<Bag> bag) { return Choice {bag->GetOwner(), 1}; }\nFO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self) { Choice choice {Pick(self)}; return choice.What; }", "nothing proves its cover"),
    ("provides_list_element", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Item>> Run(ptr<Bag> self) { vector<ptr<Item>> items {self->GetItems()}; items.emplace_back(self->GetOwner().take_not_null()); return items; }", "Bag::GetOwner"),
    ("provides_checked", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self) { nptr<Item> item {self->GetOwner()}; ValidateEntityAccess(item); return item; }", ""),
    ("provides_after_scripts", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self) { nptr<Item> item {self->GetFirst()}; Scripts(); if (!item || item->IsDestroyed()) { return nptr<Item> {}; } return item; }", "it may have lost its cover (Scripts at line 2)"),
    ("provides_after_scope", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self) { nptr<Item> item {self->GetOwner()}; ScopedSyncContext locks {}; locks.Sync(item); if (!item || item->IsDestroyed()) { return nptr<Item> {}; } return item; }", "the end of the nested lock scope"),
    ("provides_neighbours", "class Herd : public Entity { public: FO_LTA_HOLDER_COVER vector<ptr<Critter>> _mates {}; };\nFO_SCRIPT_API FO_LTA_PROVIDES_COVER vector<ptr<Critter>> Run(ptr<Herd> self) { return self->_mates; }", "covered by the holder of self and not by self"),
    ("provides_neighbours_in_method", "class Flock : public Entity { public: FO_LTA_PROVIDES_COVER const vector<ptr<Critter>>& GetMates() const { return _mates; } FO_LTA_HOLDER_COVER vector<ptr<Critter>> _mates {}; };", "covered by the holder of the receiver"),
    ("provides_guest_in_method", "class Nest : public Entity { public: FO_LTA_PROVIDES_COVER nptr<Item> GetGuest() const { return _bag->GetOwner(); } FO_LTA_PROVIDES_COVER nptr<Bag> _bag {}; };", "Bag::GetOwner"),
    ("provides_without_body", "class Shop : public Entity { public: FO_LTA_PROVIDES_COVER nptr<Item> GetGuest() const; };\nstatic int Run(ptr<Shop> shop) { return shop->GetGuest()->GetId(); }", "no proof can follow Shop::GetGuest"),
    ("provides_holder_without_body", "class Stall : public Entity { public: FO_LTA_HOLDER_COVER nptr<Bag> GetPlace() const; };\nstatic bool Run(ptr<Stall> stall) { return !stall->GetPlace(); }", "no proof can follow Stall::GetPlace"),
    ("provides_lambda", "FO_SCRIPT_API FO_LTA_PROVIDES_COVER nptr<Item> Run(ptr<Bag> self) { return [&]() { return self->GetOwner(); }(); }", "Bag::GetOwner"),
    ("provides_method", "FO_LTA_PROVIDES_COVER nptr<Item> Run(const vector<ptr<Item>>& items) { return items[0]; }", "items has no FO_LTA_REQUIRES_COVER"),
]

COUNTED = "refcount_ptr<Item> item {make_refcounted<Item>()};"
TAGGED = "///@ ExportMethod PassOwnership\nFO_SCRIPT_API nptr<Item>"

# The same for what an export hands over: a plain pointer to something that stays without it, or a counted reference with the tag that takes it over
HANDOVER_CASES = [
    ("lends_held", "FO_SCRIPT_API nptr<Item> Run(ptr<Bag> self) { return self->GetFirst(); }", ""),
    ("lends_unknown", "FO_SCRIPT_API nptr<Item> Run(ptr<Bag> self) { return self->GetOwner(); }", "nothing proves its cover (the result of Bag::GetOwner)"),
    ("lends_to_native_code", "nptr<Item> Run(ptr<Bag> bag) { return bag->GetOwner(); }", ""),
    ("lends_counted_here", "FO_SCRIPT_API nptr<Item> Run(ptr<Bag> self) { refcount_ptr<Item> item {self->GetOwner().take_not_null()}; return item.get(); }", "Bag::GetOwner"),
    ("lends_in_list", "FO_SCRIPT_API vector<ptr<Item>> Run(ptr<Bag> self) { vector<ptr<Item>> items {}; items.emplace_back(self->GetOwner().take_not_null()); return items; }", "Bag::GetOwner"),
    ("lends_in_counted_list", "FO_SCRIPT_API vector<refcount_ptr<Item>> Run(ptr<Bag> self) { vector<refcount_ptr<Item>> items {};\n"
                              "items.emplace_back(self->GetOwner().take_not_null()); return items; }", ""),
    ("lends_in_counted_list_with_tag", "///@ ExportMethod PassOwnership\nFO_SCRIPT_API vector<refcount_ptr<Item>> Run(ptr<Bag> self) { vector<refcount_ptr<Item>> items {};\n"
                                       "items.emplace_back(self->GetOwner().take_not_null()); return items; }", "has the tag PassOwnership, but a script takes over only the reference of a single pointer"),
    ("lends_held_list", "FO_SCRIPT_API vector<ptr<Item>> Run(ptr<Bag> self) { return self->GetItems(); }", ""),
    ("lends_held_list_with_tag", "///@ ExportMethod PassOwnership\nFO_SCRIPT_API vector<ptr<Item>> Run(ptr<Bag> self) { return self->GetItems(); }", "counts by itself what a list has in it; remove the tag"),
    ("lends_list_of_helper", "static vector<ptr<Item>> Pick(ptr<Bag> bag) { vector<ptr<Item>> items {}; items.emplace_back(bag->GetOwner().take_not_null()); return items; }\n"
                             "FO_SCRIPT_API vector<ptr<Item>> Run(ptr<Bag> self) { return Pick(self); }", "(the result of Pick); return counted handles"),
    ("lends_one_of_helper", "static nptr<Item> Pick(ptr<Bag> bag) { return bag->GetOwner(); }\n"
                            "FO_SCRIPT_API nptr<Item> Run(ptr<Bag> self) { return Pick(self); }", "(the result of Pick); return release_ownership() of a counted handle with the tag PassOwnership"),
    ("lends_new", "FO_SCRIPT_API ptr<Item> Run(ptr<Bag> self) { ptr<Item> item {make_refcounted<Item>()}; return item; }", "a new one that only this function holds"),
    ("lends_held_beside_new", "FO_SCRIPT_API nptr<Item> Run(ptr<Bag> self) { ptr<Item> item {make_refcounted<Item>()}; item->GetId(); return self->GetFirst(); }", ""),
    ("lends_new_sometimes", "FO_SCRIPT_API nptr<Item> Run(ptr<Bag> self, bool own) { return own ? self->GetFirst() : nptr<Item> {make_refcounted<Item>()}; }", "only this function holds"),
    ("lends_new_of_helper", "static ptr<Item> Make() { return make_refcounted<Item>(); }\nFO_SCRIPT_API ptr<Item> Run(ptr<Bag> self) { return Make(); }", "only this function holds"),
    # No lock protects a static item, but it goes with the last handle that counts it as well
    ("lends_new_static_item", "class FO_LTA_NEVER_DESTROYED Pebble : public Item { };\nFO_SCRIPT_API ptr<Pebble> Run(ptr<Bag> self) { ptr<Pebble> stone {make_refcounted<Pebble>()}; return stone; }", "only this function holds"),
    ("lends_new_static_item_of_helper", "class FO_LTA_NEVER_DESTROYED Gravel : public Item { };\nstatic ptr<Gravel> Make() { return make_refcounted<Gravel>(); }\n"
                                        "FO_SCRIPT_API ptr<Gravel> Run(ptr<Bag> self) { return Make(); }", "only this function holds"),
    ("lends_held_static_item", "class FO_LTA_NEVER_DESTROYED Boulder : public Item { };\nclass Quarry : public Entity { public: vector<refcount_ptr<Boulder>> _stones {}; };\n"
                               "FO_SCRIPT_API nptr<Boulder> Run(ptr<Quarry> self) { return self->_stones[0].get(); }", ""),
    ("gives_new_static_item", "class FO_LTA_NEVER_DESTROYED Flint : public Item { };\n///@ ExportMethod PassOwnership\n"
                              "FO_SCRIPT_API ptr<Flint> Run(ptr<Bag> self) { refcount_ptr<Flint> stone {make_refcounted<Flint>()}; return stone.release_ownership(); }", ""),
    ("lends_after_scripts", "FO_SCRIPT_API nptr<Item> Run(ptr<Bag> self) { nptr<Item> item {self->GetFirst()}; Scripts();\n"
                            "if (!item || item->IsDestroyed()) { return nptr<Item> {}; } return item; }", "it may have lost its cover (Scripts at line 2)"),
    ("lends_receiver_after_scripts", "FO_SCRIPT_API nptr<Bag> Run(ptr<Bag> self) { Scripts(); if (self->IsDestroyed()) { return nptr<Bag> {}; } return self; }", ""),
    ("lends_argument", "FO_SCRIPT_API nptr<Item> Run(ptr<Bag> self, nptr<Item> item) { return item; }", ""),
    ("lends_replaced_argument", "FO_SCRIPT_API nptr<Item> Run(ptr<Bag> self, nptr<Item> item) { if (!item) { item = self->GetOwner(); } return item; }", "Bag::GetOwner"),
    ("lends_element_of_argument", "FO_SCRIPT_API nptr<Item> Run(ptr<Bag> self, vector<ptr<Item>> items) {\n"
                                  "for (ptr<Item> item : items) { if (!item->IsDestroyed()) { return item; } } return nptr<Item> {}; }", ""),
    ("lends_held_by_argument", "FO_SCRIPT_API nptr<Item> Run(ptr<Bag> self, ptr<Bag> other) { return other->GetFirst(); }", "other has no FO_LTA_REQUIRES_COVER"),
    ("lends_held_by_locked_argument", "FO_SCRIPT_API nptr<Item> Run(ptr<Bag> self, FO_LTA_REQUIRES_COVER ptr<Bag> other) { ValidateEntityAccess(other.get()); return other->GetFirst(); }", ""),
    ("lends_holder", "class Pouch : public Entity { public: FO_LTA_HOLDER_COVER refcount_ptr<Bag> _bag; };\nFO_SCRIPT_API ptr<Bag> Run(ptr<Pouch> self) { return self->_bag.get(); }", ""),
    ("gives_reference", f"{TAGGED} Run(ptr<Bag> self) {{ {COUNTED} return item.release_ownership(); }}", ""),
    ("gives_reference_without_tag", f"FO_SCRIPT_API nptr<Item> Run(ptr<Bag> self) {{ {COUNTED} return item.release_ownership(); }}", "gives away at line 2; give the export the tag PassOwnership"),
    ("gives_reference_by_name", f"FO_SCRIPT_API nptr<Item> Run(ptr<Bag> self) {{ {COUNTED}\nnptr<Item> given {{item.release_ownership()}}; return given; }}",
     "nobody takes over the reference that leaves its handle at line 3; return release_ownership() of a counted handle with the tag PassOwnership"),
    ("gives_reference_by_assignment", f"FO_SCRIPT_API nptr<Item> Run(ptr<Bag> self) {{ {COUNTED} nptr<Item> given {{}};\ngiven = item.release_ownership(); return given; }}", "leaves its handle at line 3"),
    ("gives_reference_of_helper_by_name", f"static nptr<Item> Make() {{ {COUNTED} return item.release_ownership(); }}\n"
                                          "FO_SCRIPT_API nptr<Item> Run(ptr<Bag> self) { nptr<Item> given {Make()}; return given; }", "leaves its handle at line 3"),
    ("gives_reference_with_other_tag", "///@ ExportMethod AllowDestroyedEntityArgs\n"
                                       f"FO_SCRIPT_API nptr<Item> Run(ptr<Bag> self) {{ {COUNTED} return item.release_ownership(); }}", "gives away at line 3"),
    ("gives_no_reference", f"{TAGGED} Run(ptr<Bag> self) {{ {COUNTED} return item.get(); }}", "a reference that nobody has counted at line 3"),
    ("gives_no_reference_twice", f"{TAGGED} Run(ptr<Bag> self, bool own) {{ {COUNTED}\nif (own) {{ return self->GetFirst(); }}\nreturn item.get(); }}", "a reference that nobody has counted at line 4"),
    ("gives_no_reference_at_the_end", f"{TAGGED} Run(ptr<Bag> self, bool own) {{ {COUNTED}\nif (own) {{ return item.release_ownership(); }}\nreturn item.get(); }}", "a reference that nobody has counted at line 5"),
    ("gives_held", f"{TAGGED} Run(ptr<Bag> self) {{ return self->GetFirst(); }}", "a reference that nobody has counted at line 3"),
    ("gives_reference_or_null", f"{TAGGED} Run(ptr<Bag> self, bool own) {{ {COUNTED} return own ? item.release_ownership() : nullptr; }}", ""),
    ("gives_reference_sometimes", f"{TAGGED} Run(ptr<Bag> self, bool own) {{ {COUNTED} return own ? item.release_ownership() : item.get(); }}", "nobody has counted at line 3"),
    ("gives_reference_sometimes_without_tag", f"FO_SCRIPT_API nptr<Item> Run(ptr<Bag> self, bool own) {{ {COUNTED} return own ? item.release_ownership() : nullptr; }}", "gives away at line 2"),
    ("gives_reference_at_the_end", f"{TAGGED} Run(ptr<Bag> self, bool own) {{ {COUNTED}\nif (!own) {{ return nptr<Item> {{}}; }}\nreturn item.release_ownership(); }}", ""),
    ("gives_reference_at_the_end_only", f"{TAGGED} Run(ptr<Bag> self, bool own) {{ {COUNTED}\nif (!own) {{ return self->GetFirst(); }}\n"
                                       "return item.release_ownership(); }", "nobody has counted at line 4"),
    ("gives_reference_after_lambda", f"{TAGGED} Run(ptr<Bag> self) {{ {COUNTED} auto find {{[&]() {{ return self->GetFirst(); }}}}; return find() ? nullptr : item.release_ownership(); }}", ""),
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


def without_unread(rows: list[dict[str, str]], names: Collection[str]) -> list[dict[str, str]]:
    """The findings but for those about functions that a header of the tests only declares: each of them is told once, where it stands."""

    unread = [row for row in rows if row["rule"] == "UnfollowedEntityCode" and row["code"] in names]
    assert sorted(row["code"] for row in unread) == sorted(names)
    return [row for row in rows if row not in unread]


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

    # The locks of these entities, what keeps them in memory, their destruction and the bans are the business of other test files
    for row in without_unread(rows, UNREAD):
        if row["rule"] not in ("UnprovenEntityLock", "MissingRequiresCoverMark", "UnheldEntityReference", "EntityDuringDestruction", "WorldChangeWithoutBanCheck"):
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
    sources = {f"Server/{name}.cpp": f'#include "Cover.h"\n{body.replace(" Run(", f" Run_{name}(")}\n' for name, body, _expected in COVER_CASES + HANDOVER_CASES}
    sources["Server/Elsewhere.cpp"] = '#include "Cover.h"\nint CountElsewhere(ptr<Item> item) { return item->GetCount(); }\n'
    write_tree(root, {"Essentials/Handles.h": HANDLES, "Server/Cover.h": COVER_HEADER, **sources})
    code, rows = run_audit(root)
    assert code == 1
    result: dict[str, list[dict[str, str]]] = {name: [] for name, _body, _expected in COVER_CASES + HANDOVER_CASES}
    handed_over = {name for name, _body, _expected in HANDOVER_CASES}

    # What the fields of the header keep in memory is the business of another file, and what an export hands over that of the cases about it
    for row in without_unread(rows, COVER_UNREAD):
        if row["rule"] != "UnheldEntityReference" or Path(row["path"]).stem in handed_over:
            result[Path(row["path"]).stem].append(row)

    return result


@pytest.mark.parametrize("name, expected", [(name, expected) for name, _body, expected in COVER_CASES], ids=[case[0] for case in COVER_CASES])
def test_cover_rule(cover_findings, name: str, expected: str) -> None:
    messages = [row["message"] for row in cover_findings[name]]

    if expected:
        assert len(messages) == 1 and expected in messages[0], messages
    else:
        assert messages == []


@pytest.mark.parametrize("name, expected", [(name, expected) for name, _body, expected in HANDOVER_CASES], ids=[case[0] for case in HANDOVER_CASES])
def test_handover_rule(cover_findings, name: str, expected: str) -> None:
    # Such mistakes break the rules about locks and about counting by hand as well, right code breaks none
    messages = [row["message"] for row in cover_findings[name] if not expected or row["rule"] in ("UnheldEntityReference", "RedundantOwnershipTag")]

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


def test_no_list_keeps_exceptions(tooling, tmp_path, capsys) -> None:
    source = '#include "ServerEntity.h"\nstatic void Run(ptr<Critter> cr) { Scripts(); cr->Move(); }\n'
    write_tree(tmp_path, {"Server/Use.cpp": source})
    row = "path\trule\tcode\treason\nSource/Server/Use.cpp\tUncheckedEntityAfterScripts\t*\tnobody ends it\n"

    for name in ("entity-lifetime", "entity-lifetime-self-check"):
        baseline = tmp_path / f"Engine/BuildTools/audit_baselines/{name}.tsv"
        baseline.parent.mkdir(parents=True, exist_ok=True)
        baseline.write_text(row, encoding="utf-8")

    assert [item["rule"] for item in run_audit(tmp_path)[1]] == ["UncheckedEntityAfterScripts"]

    with pytest.raises(SystemExit):
        run_audit(tmp_path, "--baseline", "own.tsv")

    (tmp_path / "audits.json").write_text(json.dumps({"schema_version": 1, "baselines": {"entity-lifetime": ["own.tsv"]}}), encoding="utf-8")
    assert run_audit(tmp_path, "--config", "audits.json")[0] == 2
    assert "this audit has no exceptions outside the code" in capsys.readouterr().err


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
        "Common/Keeper.h": "class FO_LTA_ENTITY_STORAGE Keeper {};\n", "Common/Keeper.cpp": '#include "Keeper.h"\n',
        "Common/Visitor.h": "void ForEach(function_ref<void(int)> callback);\n", "Common/Visitor.cpp": '#include "Visitor.h"\n',
        "Common/Helper.h": "void Compute(int value);\n", "Common/Helper.cpp": '#include "Helper.h"\n',
    })
    (tmp_path / "SourceExt").mkdir()
    (tmp_path / "SourceExt/Extension.cpp").write_text('#include "ServerEntity.h"\n', encoding="utf-8")
    (tmp_path / "SourceExt/Other.cpp").write_text('#include "Base.h"\n', encoding="utf-8")
    context = build_context(
        "entity-lifetime", root=tmp_path, scopes=["Engine/Source", "SourceExt"], excludes=[], baselines=[], config_path=None,
        use_engine_baseline=False, engine_root=tmp_path / "Engine",
    )
    assert sorted(path.name for path in entity_lifetime.select_units(context)) == [
        "Any.cpp", "Backend.cpp", "Extension.cpp", "Keeper.cpp", "ServerApp.cpp", "ServerItemScriptMethods.cpp", "UsesEntity.cpp", "Visitor.cpp",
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
